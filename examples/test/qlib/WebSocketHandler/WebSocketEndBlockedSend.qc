# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The end of a WebSocket connection over HTTP/2 or HTTP/3 doesn't wait for a blocked send.  A client takes none of the
# data, so a send on its connection waits for it, in the thread that processes the client's messages, in another one, or
# in the one that sets the connection up, and holds the lock that orders the connection's frames.  The connection then
# ends: the server drops it, or the client ends it with a close frame, an invalid frame or the end of its stream, or it
# is idle for too long.  The send returns and the connection ends at once, long before the send timeout.
# The server has one handler thread, which the end of a connection runs on, so that another client can connect only if
# the end doesn't wait.  A client that closed the connection gets the message sent before and the answer to its close
# frame when it reads again.  The connection also tells how much data waits for its client.
#
# The HTTP/2 client is written with raw frames: its stream window has no room until it reads.  For HTTP/3, a debug hook
# holds the data of the stream back.
#
# The WebSocketEndBlockedSend-<n>.qtest tests run one part of the cases each, as together they take more than two
# minutes in a debug build, and together they run every case (see addPartCase()).

#! more than the 1 MiB limit of a stream's send buffer: the second message finds the buffer full
const Payload = 3 * 1024 * 1024;

#! the send timeout of the handler: a send that is not ended waits for this time, much longer than the test does
const SendTimeout = 60s;

#! a hang guard only: what the test waits for takes milliseconds once the end doesn't wait for the blocked send
/** the longest wait is the one for the reset of a stream after the default time: at most two times 5 seconds
*/
const HangGuard = 20s;

#! the PING that the heartbeat with the message "hb" sends
const HeartbeatPing = <89026862>;

#! Returns a serialized HTTP/2 frame
binary sub h2_frame(int type, int flags, int sid, binary payload) {
    return parse_hex_string(sprintf("%06x%02x%02x%08x", payload.size(), type, flags, sid)) + payload;
}

#! Returns one byte
binary sub b1(int b) {
    return parse_hex_string(sprintf("%02x", b));
}

#! A stream of an HTTP/2 connection that tells when a send has found its send buffer full
class WatchedHttp2Stream inherits AsyncSocketIo::Http2StreamContext {
    private {
        Queue waiting;
        Queue refused;
        Queue aborted;
        Queue ping_errors;
    }

    constructor(BlockedHandler handler, AsyncSocketIo::Http2StreamContext ctx)
            : AsyncSocketIo::Http2StreamContext(ctx.sock, ctx.stream_id, ctx.data_queue, ctx.uses_frame_state,
                ctx.wake_callback) {
        waiting = handler.waiting;
        refused = handler.refused;
        aborted = handler.aborted;
        ping_errors = handler.ping_errors;
    }

    #! tells the error that a send gets that had to wait for the connection's send lock
    abort() {
        Http2StreamContext::abort();
        try {
            # a text message
            sendDataWithTimeout(<810178>, 0);
            aborted.push("sent");
        } catch (hash<ExceptionInfo> ex) {
            aborted.push(ex.err);
        }
    }

    #! called once for each send that has to wait for the client, before it does
    /** Without a check of the client's rate, the send waits until it is woken up: a check would end each wait after a
        short time, and the send would find the end of the connection then
    */
    private int getSendRateCheckMs() {
        waiting.push(True);
        return -1;
    }

    #! called for each PING
    bool trySendData(binary data, bool end_stream = False) {
        if (!ping_errors.empty()) {
            throw ping_errors.get(), "the stream ended before the PING was sent";
        }
        bool rv = Http2StreamContext::trySendData(data, end_stream);
        if (!rv) {
            refused.push(True);
        }
        return rv;
    }
}

#! A stream of an HTTP/3 connection that tells when a send has found its send buffer full
class WatchedHttp3Stream inherits AsyncSocketIo::Http3StreamContext {
    private {
        Queue waiting;
    }

    constructor(Queue waiting, AsyncSocketIo::Http3StreamContext ctx)
            : AsyncSocketIo::Http3StreamContext(ctx.sock, ctx.session_id, ctx.stream_id, ctx.wake_callback,
                ctx.data_queue, ctx.uses_frame_state) {
        self.waiting = waiting;
    }

    #! called once for each send that has to wait for the client, before it does
    /** Without a check of the client's rate, the send waits until it is woken up: a check would end each wait after a
        short time, and the send would find the end of the connection then
    */
    private int getSendRateCheckMs() {
        waiting.push(True);
        return -1;
    }
}

#! Sends two large messages when the client asks for it: the second one waits for the client
class BlockedConnection inherits WebSocketConnection {
    public {
        #! gets the result of the send that has to wait
        Queue results();
        #! gets an entry when the connection has ended
        Queue ended();
        #! counted down when the connection has ended
        Counter open(1);
        #! the bytes that waited after the messages sent while the connection was set up
        int setup_bytes = 0;
    }

    private {
        BlockedHandler test_handler;
        *int session_id;
        int stream_id;
        #! sends the large messages while the connection is set up
        bool in_setup;
    }

    constructor(BlockedHandler handler, *int session_id, *int stream_id, bool in_setup)
            : WebSocketConnection(handler) {
        test_handler = handler;
        self.session_id = session_id;
        self.stream_id = stream_id ?? -1;
        self.in_setup = in_setup;
    }

    setStreamContext(*AsyncSocketIo::AbstractStreamContext ctx) {
        if (ctx instanceof AsyncSocketIo::Http2StreamContext) {
            ctx = new WatchedHttp2Stream(test_handler, cast<AsyncSocketIo::Http2StreamContext>(ctx));
        } else if (ctx instanceof AsyncSocketIo::Http3StreamContext) {
            ctx = new WatchedHttp3Stream(test_handler.waiting, cast<AsyncSocketIo::Http3StreamContext>(ctx));
        }
        WebSocketConnection::setStreamContext(ctx);
    }

    registered() {
        test_handler.registered.push(self);
        if (in_setup) {
            # the messages are kept until the connection is set up, and then sent by the thread that sets it up
            holdData();
            map send(binary(strmul($1, Payload))), ("a", "b");
            setup_bytes = getOutboundQueueBytes();
        }
    }

    gotMessage(string msg) {
        switch (msg) {
            case "ping":
                send("pong");
                break;

            case "busy":
                test_handler.waiting.push(True);
                test_handler.release.get(HangGuard);
                send("done");
                break;

            case "block":
                sendBlocked();
                break;

            case "block-in-thread":
                background sendBlockedInThread();
                break;

            case "queue":
                # the message waits in the stream's send buffer, and the send returns
                holdData();
                send(binary(strmul("a", Payload)));
                results.push("sent");
                break;

            case "forward":
                # an error would end this connection
                test_handler.target.send(binary(strmul("b", Payload)));
                send("forwarded");
                break;

            case "fail":
                throw "TEST-ERROR", "an error of the handler";
        }
    }

    #! an HTTP/3 client gets no more data; an HTTP/2 client grants no credit for it
    holdData() {
        if (session_id) {
            # debug-builtin-guard: the HTTP/3 test cases call checkHooks()
            # the last argument: also after the stream has ended
            call_function("dbg_quic_hold_stream_data", session_id, stream_id, False, True);
        }
    }

    #! the message that waits is discarded; the next one fails, and its error ends the thread's work as that of any
    #! handler
    private sendBlocked() {
        holdData();
        send(binary(strmul("a", Payload)));
        send(binary(strmul("b", Payload)));
        try {
            send("next");
            results.push("sent");
        } catch (hash<ExceptionInfo> ex) {
            results.push(ex.err);
            rethrow;
        }
    }

    #! returns when no thread sends a message
    waitForSend() {
        enableDirectSend();
    }

    private sendBlockedInThread() {
        try {
            sendBlocked();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "WEBSOCKET-CLOSING-ERROR") {
                rethrow;
            }
        }
    }

    connectionClosed() {
        ended.push({"forced": isForceStopped(), "code": getCloseCode()});
    }
}

class BlockedHandler inherits WebSocketHandler {
    public {
        #! gets each connection when it is registered
        Queue registered();
        #! gets a value when a send on an HTTP/2 or HTTP/3 stream has to wait; it holds the connection's send lock
        Queue waiting();
        #! gets a value when a PING on an HTTP/2 stream is not sent, as the stream's send buffer is full
        Queue refused();
        #! gets the error of a send on an HTTP/2 stream that was just reset
        Queue aborted();
        #! the error that the next PING on an HTTP/2 stream raises
        Queue ping_errors();
        #! lets a busy handler go on
        Queue release();
        #! the connection that another one forwards a message to
        *BlockedConnection target;
        #! gets the listener of each HTTP/2 or HTTP/3 stream
        Queue listeners();
        #! gets a value when an HTTP/2 or HTTP/3 connection is set up: nothing uses it until its client sends data
        Queue started();
        #! gets a value when the handler has ended a connection
        Queue removed();
        #! the idle timeout of new connections in seconds
        int test_idle_timeout = 0;
        #! how long the server waits for the client's close frame
        date test_close_timeout = 500ms;
        #! the time in which the client of an ended connection must take some of the data left; nothing: the option
        *date test_end_timeout = 500ms;
        #! gets the time of the option each time that it is used for a connection
        Queue used_timeouts();
        #! an error is raised instead
        bool end_timeout_error = False;
    }

    constructor(Logger logger, *hash<auto> opts) : WebSocketHandler(NOTHING, {"logger": logger} + opts) {
    }

    #! keeps the stream's listener, which has the timer of the idle timeout
    bool start(softstring lid, hash<auto> cx, hash<auto> hdr, Socket s) {
        *code reg = cx."header-info".register_stream_listener;
        if (reg) {
            cx."header-info".register_stream_listener = nothing sub (object listener) {
                listeners.push(listener);
                reg(listener);
            };
        }
        on_exit if (reg) {
            started.push(True);
        }
        return WebSocketHandler::start(lid, cx, hdr, s);
    }

    private finishConnection(WebSocketConnection wsc, string cid) {
        on_exit removed.push(cid);
        WebSocketHandler::finishConnection(wsc, cid);
    }

    date getSendTimeout() {
        return SendTimeout;
    }

    int getIdleTimeout() {
        return test_idle_timeout;
    }

    date getCloseTimeout() {
        return test_close_timeout;
    }

    private date getEndedStreamTimeout() {
        if (!exists test_end_timeout) {
            date rv = WebSocketHandler::getEndedStreamTimeout();
            used_timeouts.push(rv);
            return rv;
        }
        if (end_timeout_error) {
            throw "TEST-ERROR", "no time";
        }
        return test_end_timeout;
    }

    date getTestEndedStreamTimeout() {
        return getEndedStreamTimeout();
    }

    WebSocketConnection getConnectionImpl(hash<auto> cx, hash<auto> hdr, string cid) {
        return new BlockedConnection(self, cx."header-info".session_id, cx."header-info".stream_id,
            hdr.path =~ /setup/);
    }

    clear() {
        map $1.clear(), (registered, waiting, refused, aborted, ping_errors, release, listeners,
            started, removed, used_timeouts);
        test_idle_timeout = 0;
        test_close_timeout = 500ms;
        test_end_timeout = 500ms;
        end_timeout_error = False;
    }
}

#! A WebSocket client on an HTTP/2 stream that takes only the answer to one ping until readAll() is called
class RawH2Client {
    private {
        Socket s();
    }

    constructor(int port, bool in_setup) {
        s.connect(sprintf("127.0.0.1:%d", port), HangGuard);
        # SETTINGS_INITIAL_WINDOW_SIZE (0x4): the server can send the answer to one ping on the stream, and no more
        binary settings = h2_frame(4, 0, 0, in_setup ? <000400000000> : <000400000006>);
        string path = in_setup ? "/setup" : "/";
        # an extended CONNECT for a WebSocket (RFC 8441); literals without indexing, no Huffman coding
        binary block = <02> + b1(7) + binary("CONNECT")
            + <00> + b1(9) + binary(":protocol") + b1(9) + binary("websocket")
            + <86>
            + <04> + b1(path.size()) + binary(path)
            + <01> + b1(9) + binary("127.0.0.1")
            + <00> + b1(21) + binary("sec-websocket-version") + b1(2) + binary("13");
        s.send(binary("PRI * HTTP/2.0\r\n\r\nSM\r\n\r\n") + settings + h2_frame(1, 0x4, 1, block));
        while (True) {
            hash<auto> f = readFrame();
            if (f.type == 3) {
                throw "RAW-H2-ERROR", sprintf("the server reset the WebSocket stream before it opened: %y", f.payload);
            }
            if (f.type == 1) {
                break;
            }
        }
        if (!in_setup) {
            # once the answer is here, the connection sends its messages directly
            sendText("ping");
            hash<auto> f = readFrame();
            if (f.type || f.payload != <8104706f6e67>) {
                throw "RAW-H2-ERROR", sprintf("unexpected answer: %y", f);
            }
        }
    }

    destructor() {
        s.close();
    }

    #! sends bytes on the stream
    sendData(binary data, bool end_stream = False) {
        s.send(h2_frame(0, end_stream ? 0x1 : 0, 1, data));
    }

    #! sends a masked text message (the mask key is 0)
    sendText(string msg) {
        sendData(<81> + b1(0x80 | msg.size()) + <00000000> + binary(msg));
    }

    #! returns the next frame that is not SETTINGS or PING, which are acknowledged
    hash<auto> readFrame() {
        while (True) {
            if (!s.isDataAvailable(HangGuard)) {
                throw "RAW-H2-ERROR", "no frame received";
            }
            binary hdr = s.recvBinary(9, HangGuard);
            int len = (hdr[0] << 16) | (hdr[1] << 8) | hdr[2];
            hash<auto> f = {
                "type": hdr[3],
                "flags": hdr[4],
                "payload": len ? s.recvBinary(len, HangGuard) : binary(),
            };
            if (f.type == 4 || f.type == 6) {
                if (!(f.flags & 0x1)) {
                    s.send(h2_frame(f.type, 0x1, 0, f.type == 6 ? f.payload : binary()));
                }
                continue;
            }
            return f;
        }
    }

    #! grants credit for a number of bytes
    grant(int bytes) {
        binary credit = parse_hex_string(sprintf("%08x", bytes));
        s.send(h2_frame(8, 0, 0, credit) + h2_frame(8, 0, 1, credit));
    }

    #! reads the given number of bytes of the stream's data
    binary readBytes(int bytes) {
        binary rv = binary();
        while (rv.size() < bytes) {
            hash<auto> f = readFrame();
            if (f.type) {
                throw "RAW-H2-ERROR", sprintf("unexpected frame: %y", f);
            }
            rv += f.payload;
        }
        return rv;
    }

    #! resets the stream
    reset() {
        # CANCEL (0x8)
        s.send(h2_frame(3, 0, 1, <00000008>));
    }

    #! grants credit for all the data, and reads the stream until the server ends it
    /** @return \c data: the data received, \c reset: the error code if the stream was reset
    */
    hash<auto> readAll() {
        grant(Payload * 4);
        return readToEnd();
    }

    #! reads the stream until the server ends it, without granting any credit
    hash<auto> readToEnd() {
        hash<auto> rv = {"data": binary()};
        while (True) {
            hash<auto> f = readFrame();
            if (f.type == 3) {
                rv.reset = f.payload;
                return rv;
            }
            if (f.type == 0) {
                rv.data += f.payload;
                if (f.flags & 0x1) {
                    return rv;
                }
            }
        }
    }
}

class WebSocketEndBlockedSendBase inherits QUnit::Test {
    private {
        #! the part of the cases that is run
        int part;
        HttpServer server;
        BlockedHandler handler;
        int port;
        int h2c_port;

        #! the ends of a connection by an HTTP/2 client: a name and the bytes sent
        const ClientEnds = {
            # a masked close frame with the code 1000
            "a close frame": <88820000000003e8>,
            # a reserved opcode
            "an invalid frame": <838000000000>,
            "the end of its stream": binary(),
        };
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        foreach hash<auto> i in ({
            "block": "the thread that processes the messages",
            "block-in-thread": "another thread",
            "setup": "the thread that sets the connection up",
        }.pairIterator()) {
            string msg = i.key;
            string place = i.value;
            addPartCase(1, sprintf("HTTP/2: a forced end with a blocked send in %s", place), \testForcedH2(), msg);
            map addPartCase(1, sprintf("HTTP/2: the client ends the connection with %s, with a blocked send in %s", $1,
                place), \testClientEndH2(), (msg, $1)), keys ClientEnds;
            addPartCase(1, sprintf("HTTP/2: the client sends a close frame and reads nothing, with a blocked send in "
                "%s", place), \testClientCloseUnreadH2(), msg);
            addPartCase(1, sprintf("HTTP/2: the client resets the stream, with a blocked send in %s", place),
                \testClientResetH2(), msg);
            # the heartbeat and the idle timeout have one timer
            map addPartCase(1, sprintf("HTTP/2: an idle connection ends with a blocked send in %s, with the heartbeat "
                "%s", place, $1 ? "on" : "off"), \testIdleH2(), (msg, $1)), (0, 1);
            addPartCase(2, sprintf("HTTP/3: an idle connection ends with a blocked send in %s", place), \testIdleH3(),
                msg);
            addPartCase(2, sprintf("HTTP/3: a forced end with a blocked send in %s", place), \testForcedH3(), msg);
            addPartCase(2, sprintf("HTTP/3: the client closes the connection with a blocked send in %s", place),
                \testClientCloseH3(), msg);
        }
        addPartCase(2, "HTTP/2: a client that answers PINGs is not idle while a handler is busy", \testBusyH2());
        map addPartCase(2, "HTTP/2: the client's close code is kept while a handler is busy: " + $1,
            \testCloseBusyH2(), $1),
            ("the stream stays open", "the client resets the stream");
        addPartCase(2, "HTTP/2: the client's close code is kept if a PING finds the stream ended", \testPingEndedH2());
        addPartCase(2, "HTTP/2: a client that reads a long message slowly is not gone", \testReadingH2());
        map addPartCase(2, sprintf("HTTP/2: the heartbeat ends the connection of a client that is gone, with a blocked "
            "send in %s", $1.value), \testGoneH2(), $1.key), {
                "block": "the thread that processes the messages",
                "setup": "the thread that sets the connection up",
            }.pairIterator();
        addPartCase(2, "HTTP/3: the heartbeat ends the connection of a client that is gone, with a blocked send",
            \testGoneH3());
        map addPartCase(2, "HTTP/2: a client that reads gets the message sent before and the close frame: " + $1,
            \testCloseReadingH2(), $1), ("an idle connection", "an invalid message");
        map addPartCase(2, sprintf("HTTP/2: a message forwarded to a connection that ends: %s", $1),
            \testForwardH2(), $1), ("a forced end", "a close frame of its client");
        map addPartCase(2, sprintf("HTTP/2: a cancelled thread %s with a blocked send",
            $1 ? "drops a connection" : "clears the stream processor of a connection"), \testCancelledH2(), $1), (1, 0);
        addPartCase(2, "HTTP/2: the idle timeout applies while the connection is set up", \testIdleSetupH2());
        addPartCase(2, "HTTP/2: the server ends the connection for an invalid message, with a blocked send in another "
            "thread", \testInvalidMessageH2());
        addPartCase(2, "HTTP/2: the handler fails with an error, with a blocked send in another thread",
            \testHandlerErrorH2());
        addPartCase(2, "HTTP/3: the handler fails with an error, with a blocked send in another thread",
            \testHandlerErrorH3());
        addPartCase(3, "HTTP/2: a forced end with a message that waits in the send buffer", \testForcedQueuedH2());
        addPartCase(3, "HTTP/3: a forced end with a message that waits in the send buffer", \testForcedQueuedH3());
        addPartCase(3, "HTTP/2: an idle client that reads a part of the data and stops", \testPartlyReadH2());
        addPartCase(3, "HTTP/2: a client that reads slowly after the end gets all the data", \testSlowReaderH2());
        addPartCase(3, "HTTP/2: an idle connection ends with a message that waits in the send buffer",
            \testIdleQueuedH2());
        addPartCase(3, "HTTP/3: an idle connection ends with a message that waits in the send buffer",
            \testIdleQueuedH3());
        map addPartCase(3, sprintf("HTTP/2: a client that reads gets the data and the close frame with a close timeout "
            "of %d ms", get_duration_milliseconds($1)), \testCloseTimeoutH2(), $1), (0s, 1ms);
        addPartCase(3, "HTTP/2: the stream of a client that reads nothing is reset after its handler was deleted",
            \testDeletedHandlerH2());
        map addPartCase(3, sprintf("HTTP/2: the stream of a client that reads nothing is reset after the default time "
            "if the handler gives %s", exists $1 ? sprintf("%y", $1) : "an error"), \testNoTimeH2(), $1),
            (NOTHING, 0s, 500us, -1s);
        addPartCase(3, "the time to watch the stream of an ended connection", \testEndedTimeoutOption());
        addPartCase(3, "HTTP/2: the stream of a client that reads nothing is reset after the time that was set",
            \testEndedTimeoutH2());
        addPartCase(3, "HTTP/2: a broadcast that waits for a client goes on when the client's connection ends",
            \testBroadcastH2());
        addPartCase(3, "HTTP/2: the data that waits for the client is counted", \testCountH2());
        addPartCase(3, "HTTP/2: the messages sent while the connection is set up are counted", \testCountSetupH2());
        addPartCase(3, "HTTP/2: the data that waits is counted after the handler was deleted",
            \testCountDeletedHandlerH2());
        addPartCase(3, "the frames of a connection without a transport are counted and polled", \testCountPolled());
        addPartCase(3, "HTTP/3: the data that waits for the client is counted", \testCountH3());
        set_return_value(main());
    }

    #! adds a case that only the test of the given part runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    globalSetUp() {
        Logger logger("blocked", LoggerLevel::getLevelInfo());
        if (m_options.verbose > 2) {
            logger.addAppender(new StdoutAppender());
        }
        handler = new BlockedHandler(logger);
        # one handler thread: the end of a connection that waits keeps every other client waiting
        server = new HttpServer(<HttpServerOptionInfo>{
            "logger": logger,
            "max_handler_threads": 1,
        });
        server.setDefaultHandler("ws", handler);
        port = server.addListener(<HttpListenerOptionInfo>{
            "node": "127.0.0.1",
            "service": 0,
            "cert": new SSLCertificate(TestCertificates::CertPem),
            "key": new SSLPrivateKey(TestCertificates::KeyPem),
            "http_version": "auto",
        }).port;
        h2c_port = server.addListener(<HttpListenerOptionInfo>{
            "node": "127.0.0.1",
            "service": 0,
            "http_version": "h2c",
        }).port;
        server.waitForAsyncIo();
    }

    globalTearDown() {
        if (server) {
            server.stop();
            delete server;
        }
    }

    setUp() {
        handler.clear();
    }

    private WebSocketClient makeClient(string ver, Queue msgs, string path = "/") {
        return new WebSocketClient(sub (*data msg) {
            msgs.push(msg);
        }, {
            "url": sprintf("wss://127.0.0.1:%d%s", port, path),
            "http_version": ver,
            "ssl_verify_cert": False,
            "timeout": HangGuard,
        });
    }

    #! returns a client over HTTP/2 whose connection has a blocked send
    private RawH2Client startH2(string msg) {
        RawH2Client client(h2c_port, msg == "setup");
        if (msg != "setup") {
            client.sendText(msg);
        }
        return client;
    }

    #! returns a client over HTTP/3 whose connection has a blocked send
    private WebSocketClient startH3(string msg, Queue msgs) {
        WebSocketClient client = makeClient("3.0", msgs, msg == "setup" ? "/setup" : "/");
        client.connect();
        assertTrue(client.isHttp3(), "the connection uses HTTP/3");
        if (msg != "setup") {
            # once the answer is here, the connection sends its messages directly
            client.send("ping");
            assertEq("pong", msgs.get(HangGuard), "the connection is set up");
            client.send(msg);
        }
        return client;
    }

    #! returns the server's connection once a send on it holds the send lock and has to wait for the client
    private BlockedConnection waitForBlockedSend() {
        BlockedConnection conn = handler.registered.get(HangGuard);
        # the first message goes to the stream's send buffer; the second one finds it full
        handler.waiting.get(HangGuard);
        return conn;
    }

    #! checks that the send and the connection have ended, long before the send timeout
    private hash<auto> checkEnded(BlockedConnection conn, string msg, bool forced) {
        if (msg != "setup") {
            assertEq("WEBSOCKET-CLOSING-ERROR", conn.results.get(HangGuard),
                "a message after the blocked send is refused");
        }
        hash<auto> info = conn.ended.get(HangGuard);
        assertEq(forced, info.forced, "the connection was dropped only if the end was forced");
        return info;
    }

    #! checks that another client can connect and exchange messages
    private checkOtherClient() {
        Queue msgs();
        WebSocketClient other = makeClient("1.1", msgs);
        other.connect();
        other.send("ping");
        assertEq("pong", msgs.get(HangGuard), "another client connects and is served");
        other.disconnect();
        BlockedConnection conn = handler.registered.get(HangGuard);
        conn.ended.get(HangGuard);
    }

    testForcedH2(string msg) {
        # the stream is reset at once, and not because the client takes nothing for this time
        handler.test_end_timeout = 1h;
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        conn.forceStop();
        assertEq("WEBSOCKET-CLOSING-ERROR", handler.aborted.get(HangGuard), "another send gets the same error");
        checkEnded(conn, msg, True);
        checkOtherClient();
        # the client is told although it grants no credit
        hash<auto> end = client.readToEnd();
        # CANCEL (0x8)
        assertEq(<00000008>, end.reset, "the stream was reset");
        assertEq(0, end.data.size(), "no data was sent to a client that granted no credit");
    }

    testClientEndH2(string msg, string kind) {
        if (kind == "a close frame") {
            # the client reads later, and the stream stays until then
            handler.test_end_timeout = HangGuard;
        }
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        client.sendData(ClientEnds{kind}, !ClientEnds{kind});
        hash<auto> info = checkEnded(conn, msg, False);
        checkOtherClient();
        if (kind != "a close frame") {
            if (kind == "an invalid frame") {
                assertEq(WSCC_ProtocolError, info.code, "the close code tells the error");
            }
            assertEq(<00000008>, client.readToEnd().reset, "the stream of a client that reads nothing was reset");
            return;
        }
        assertEq(1000, info.code, "the close code is the client's");
        # the client reads again: the message sent before, the answer to its close frame, and the end of the stream
        hash<auto> end = client.readAll();
        assertFalse(exists end.reset, "the stream was not reset");
        assertEq(<880203e8>, end.data.substr(-4), "the close frame was answered");
        # a frame header with a length of 64 bits, the first message, and the close frame
        assertEq(10 + Payload + 4, end.data.size(), "the client got the message sent before, and no other");
    }

    #! the answer to the client's close frame is queued behind data that the client does not take
    testClientCloseUnreadH2(string msg) {
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        client.sendData(ClientEnds{"a close frame"});
        assertEq(1000, checkEnded(conn, msg, False).code, "the close code is the client's");
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
        checkOtherClient();
    }

    testClientResetH2(string msg) {
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        client.reset();
        if (msg != "setup") {
            assertEq("WEBSOCKET-CLOSING-ERROR", conn.results.get(HangGuard),
                "a message after the blocked send is refused");
        }
        # the thread of the send can find the reset stream first, and drop the connection
        assertEq(Type::Hash, conn.ended.get(HangGuard).type(), "the connection ended");
        checkOtherClient();
    }

    testPartlyReadH2() {
        handler.test_end_timeout = 3s;
        RawH2Client client = startH2("block");
        BlockedConnection conn = waitForBlockedSend();
        handler.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        assertEq("WEBSOCKET-CLOSING-ERROR", conn.results.get(HangGuard), "the connection ends");
        client.grant(1000);
        client.readBytes(1000);
        assertFalse(conn.ended.get(HangGuard).forced);
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset once the client took nothing more");
    }

    #! the stream is checked at least twice while the client reads a small part at a time
    testSlowReaderH2() {
        handler.test_end_timeout = 3s;
        RawH2Client client = startH2("block");
        BlockedConnection conn = waitForBlockedSend();
        client.sendData(ClientEnds{"a close frame"});
        checkEnded(conn, "block", False);
        int got = 0;
        int end_us = clock_get_monotonic_us() + 8000000;
        while (clock_get_monotonic_us() < end_us) {
            client.grant(1000);
            got += client.readBytes(1000).size();
            # the client is slow, but it takes something in each 3 seconds
            usleep(250ms);
        }
        hash<auto> end = client.readAll();
        assertFalse(exists end.reset, "the stream was not reset");
        assertEq(10 + Payload + 4, got + end.data.size(), "the client got all the data and the close frame");
    }

    testIdleQueuedH2() {
        RawH2Client client = startH2("queue");
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        handler.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        assertEq(WSCC_GoingAway, conn.ended.get(HangGuard).code);
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
        checkOtherClient();
    }

    testIdleQueuedH3() {
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        Queue msgs();
        WebSocketClient client = startH3("queue", msgs);
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        handler.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        assertEq(WSCC_GoingAway, conn.ended.get(HangGuard).code);
        # the data is still held: only the reset can reach the client
        assertEq(NOTHING, msgs.get(HangGuard), "the client was told that its connection ended");
        client.disconnect();
    }

    testCloseTimeoutH2(date timeout) {
        handler.test_close_timeout = timeout;
        # the client reads later, and the stream stays until then
        handler.test_end_timeout = HangGuard;
        RawH2Client client = startH2("block");
        BlockedConnection conn = waitForBlockedSend();
        handler.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        assertEq(WSCC_GoingAway, checkEnded(conn, "block", False).code);
        hash<auto> end = client.readAll();
        assertFalse(exists end.reset, "the stream was not reset");
        # a frame header with a length of 64 bits, the message, and the close frame with its code and reason
        assertEq(0x88, end.data[10 + Payload], "the close frame follows the message sent before the blocked one");
        assertEq(WSCC_GoingAway, (end.data[12 + Payload] << 8) | end.data[13 + Payload], "the client gets the code");
    }

    testDeletedHandlerH2() {
        BlockedHandler own(new Logger("own", LoggerLevel::getLevelInfo()));
        # long enough for the deletion below
        own.test_end_timeout = 2s;
        HttpServer own_server(<HttpServerOptionInfo>{"logger": new Logger("own", LoggerLevel::getLevelInfo())});
        on_exit {
            own_server.stop();
            delete own_server;
        }
        own_server.setDefaultHandler("ws", own);
        int own_port = own_server.addListener(<HttpListenerOptionInfo>{
            "node": "127.0.0.1",
            "service": 0,
            "http_version": "h2c",
        }).port;
        own_server.waitForAsyncIo();
        RawH2Client client(own_port, False);
        client.sendText("queue");
        BlockedConnection conn = own.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        own.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        assertEq(WSCC_GoingAway, conn.ended.get(HangGuard).code);
        assertTrue(conn.waitForEnd(now_us() + HangGuard), "the connection has ended");
        delete own;
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
    }

    testEndedTimeoutOption() {
        code<date(auto)> get = date sub (auto value) {
            BlockedHandler h(new Logger("own", LoggerLevel::getLevelInfo()),
                exists value ? {"ended_stream_timeout": value} : NOTHING);
            remove h.test_end_timeout;
            return h.getTestEndedStreamTimeout();
        };
        assertEq(5s, get(NOTHING), "the default");
        assertEq(5s, WebSocketHandler::DefaultEndedStreamTimeout);
        assertEq(2m, get(2m), "a date");
        assertEq(1500ms, get(1500), "an integer in milliseconds");
        assertThrows("WEBSOCKETHANDLER-OPTION-ERROR", "less than 1 millisecond", get, 0);
        BlockedHandler h(new Logger("own", LoggerLevel::getLevelInfo()));
        remove h.test_end_timeout;
        h.setEndedStreamTimeout(3s);
        assertEq(3s, h.getTestEndedStreamTimeout());
        h.setEndedStreamTimeout(250);
        assertEq(250ms, h.getTestEndedStreamTimeout());
        foreach auto value in (0s, 500us, -1s, 0, -1) {
            assertThrows("WEBSOCKETHANDLER-OPTION-ERROR", "less than 1 millisecond", \h.setEndedStreamTimeout(), value);
        }
        assertThrows("WEBSOCKETHANDLER-OPTION-ERROR", "is absolute", \h.setEndedStreamTimeout(), 2026-12-26);
        assertThrows("WEBSOCKETHANDLER-OPTION-ERROR", "expecting \"date\"", get, "5s");
        assertEq(250ms, h.getTestEndedStreamTimeout(), "a value that was refused changes nothing");
    }

    testEndedTimeoutH2() {
        on_exit handler.setEndedStreamTimeout(WebSocketHandler::DefaultEndedStreamTimeout);
        handler.setEndedStreamTimeout(250ms);
        remove handler.test_end_timeout;
        RawH2Client client = startH2("queue");
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        checkResetAfter(client, conn, 250ms);
        # the time until the reset does not show which value was used: it is once or twice the value
        assertEq(250ms, handler.used_timeouts.get(HangGuard), "the time that was set is used");
    }

    #! ends an idle connection, and checks that its stream is reset, but not before the given time
    private checkResetAfter(RawH2Client client, BlockedConnection conn, date min_time) {
        int start_us = clock_get_monotonic_us();
        handler.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        assertEq(WSCC_GoingAway, conn.ended.get(HangGuard).code);
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
        assertGe(get_duration_microseconds(min_time), clock_get_monotonic_us() - start_us,
            "the client had the time to take some of the data");
    }

    #! the message waits for one client, whose connection is dropped; the other one gets it
    testBroadcastH2() {
        handler.test_end_timeout = 1h;
        RawH2Client client(h2c_port, False);
        BlockedConnection conn = handler.registered.get(HangGuard);
        # fills the send buffer
        conn.send(binary(strmul("a", Payload)));
        Queue msgs();
        WebSocketClient other = makeClient("1.1", msgs);
        other.connect();
        BlockedConnection other_conn = handler.registered.get(HangGuard);
        Queue done();
        background sub () {
            try {
                handler.sendAll("all");
                done.push("sent");
            } catch (hash<ExceptionInfo> ex) {
                done.push(ex.err);
            }
        }();
        handler.waiting.get(HangGuard);
        assertEq("all", msgs.get(HangGuard), "the other client has the message");
        assertTrue(done.empty(), "the broadcast waits for the client that takes nothing");
        conn.forceStop();
        assertEq(Type::String, done.get(HangGuard).type(), "the broadcast ends, long before the send timeout");
        conn.ended.get(HangGuard);
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
        other.disconnect();
        other_conn.ended.get(HangGuard);
    }

    #! an error of the handler's method doesn't keep the stream: the default time applies
    /** a time that is not greater than 0 would leave no time between the checks
    */
    testNoTimeH2(*date to) {
        if (exists to) {
            handler.test_end_timeout = to;
        } else {
            handler.end_timeout_error = True;
        }
        RawH2Client client = startH2("queue");
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        checkResetAfter(client, conn, WebSocketHandler::DefaultEndedStreamTimeout);
    }

    testIdleH2(string msg, int heartbeat) {
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        # the connection ends once the client has sent nothing for two seconds; a PING is due before
        handler.listeners.get(HangGuard).startHeartbeat(heartbeat, "", 2);
        assertEq(WSCC_GoingAway, checkEnded(conn, msg, False).code, "the close code tells that the client was idle");
        checkOtherClient();
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
    }

    testIdleH3(string msg) {
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        Queue msgs();
        WebSocketClient client = startH3(msg, msgs);
        BlockedConnection conn = waitForBlockedSend();
        handler.listeners.get(HangGuard).startHeartbeat(1, "", 2);
        assertEq(WSCC_GoingAway, checkEnded(conn, msg, False).code, "the close code tells that the client was idle");
        checkOtherClient();
        # the data is still held: only the reset can reach the client
        assertEq(NOTHING, msgs.get(HangGuard), "the client was told that its connection ended");
        client.disconnect();
    }

    #! the client's answers arrive while the thread that reads them is in gotMessage()
    /** while a frame waits for that thread, the client counts as active: the connection stays, and no PING is due
    */
    testBusyH2() {
        RawH2Client client(h2c_port, False);
        BlockedConnection conn = handler.registered.get(HangGuard);
        client.grant(1024);
        client.sendText("busy");
        handler.waiting.get(HangGuard);
        handler.listeners.get(HangGuard).startHeartbeat(1, "hb", 4);
        answerPing(client);
        # longer than the idle timeout, and than the time after which a client that answers no PING is gone
        assertThrows("QUEUE-TIMEOUT", \conn.ended.get(), 6s);
        handler.release.push(True);
        # a PING can be sent before the first answer has arrived, but not one for each second
        int pings = 0;
        hash<auto> f = client.readFrame();
        while (!f.type && f.payload == HeartbeatPing) {
            ++pings;
            f = client.readFrame();
        }
        assertEq((0, <8104646f6e65>), (f.type, f.payload), "the message sent once the handler goes on");
        assertLt(3, pings, "no PING is due while the client's answer waits");
        # the answer has been read: the PINGs go on
        answerPing(client);
        answerPing(client);
        conn.forceStop();
        conn.ended.get(HangGuard);
    }

    #! reads a PING of the heartbeat and answers it
    private answerPing(RawH2Client client) {
        hash<auto> f = client.readFrame();
        assertEq((0, HeartbeatPing), (f.type, f.payload), "a PING");
        # a masked PONG
        client.sendData(<8a82000000006862>);
    }

    #! the timer of the heartbeat runs while the thread that reads the client's close frame is in gotMessage()
    testCloseBusyH2(string kind) {
        RawH2Client client(h2c_port, False);
        BlockedConnection conn = handler.registered.get(HangGuard);
        client.sendText("busy");
        handler.waiting.get(HangGuard);
        # a masked close frame with the code 4000
        client.sendData(<8882000000000fa0>);
        if (kind =~ /resets/) {
            client.reset();
        }
        handler.listeners.get(HangGuard).startHeartbeat(1, "hb", 2);
        # the idle timeout and the time after which a client that answers no PING is gone pass
        assertThrows("QUEUE-TIMEOUT", \conn.ended.get(), 4s);
        handler.release.push(True);
        assertEq(4000, conn.ended.get(HangGuard).code, "the close code is the client's");
        checkOtherClient();
    }

    #! the stream ends after the timer of the heartbeat has checked it, and before it sends its PING
    testPingEndedH2() {
        RawH2Client client(h2c_port, False);
        BlockedConnection conn = handler.registered.get(HangGuard);
        client.sendText("busy");
        handler.waiting.get(HangGuard);
        handler.ping_errors.push("HTTP2-STREAM-RESET");
        handler.listeners.get(HangGuard).startHeartbeat(1, "hb");
        assertThrows("QUEUE-TIMEOUT", \conn.ended.get(), 2s);
        assertTrue(handler.ping_errors.empty(), "the PING was refused");
        # a masked close frame with the code 4000
        client.sendData(<8882000000000fa0>);
        handler.release.push(True);
        assertEq(4000, conn.ended.get(HangGuard).code, "the close code is the client's");
        checkOtherClient();
    }

    #! the client sends nothing, but it takes data between two PINGs that find the send buffer full
    testReadingH2() {
        RawH2Client client = startH2("block");
        BlockedConnection conn = waitForBlockedSend();
        auto listener = handler.listeners.get(HangGuard);
        listener.startHeartbeat(1, "hb");
        # a client that takes nothing is gone after the third one
        for (int i = 0; i < 5; ++i) {
            handler.refused.get(HangGuard);
            client.grant(10000);
            client.readBytes(10000);
        }
        # the client answers no PING that is sent from here on
        listener.startHeartbeat(0, "");
        # the client reads the rest of both messages, as the socket buffers may not have room for them
        client.grant(Payload * 4);
        client.readBytes(2 * (10 + Payload) - 5 * 10000);
        assertEq("sent", conn.results.get(HangGuard), "the send that waited goes on");
        conn.forceStop();
        conn.ended.get(HangGuard);
    }

    #! the client neither reads nor answers
    testGoneH2(string msg) {
        # the stream is reset at once, and not because the client takes nothing for this time
        handler.test_end_timeout = 1h;
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        handler.listeners.get(HangGuard).startHeartbeat(1, "hb");
        checkEnded(conn, msg, False);
        checkOtherClient();
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
    }

    #! every PING finds the send buffer full, and the client takes nothing
    testGoneH3() {
        # the stream is reset at once, and not because the client takes nothing for this time
        handler.test_end_timeout = 1h;
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        Queue msgs();
        WebSocketClient client = startH3("block", msgs);
        BlockedConnection conn = waitForBlockedSend();
        handler.listeners.get(HangGuard).startHeartbeat(1, "hb");
        checkEnded(conn, "block", False);
        checkOtherClient();
        # the data is still held: only the reset can reach the client
        assertEq(NOTHING, msgs.get(HangGuard), "the client was told that its connection ended");
        client.disconnect();
    }

    #! a send waits for the client, but the client is only slow
    testCloseReadingH2(string kind) {
        handler.test_close_timeout = HangGuard;
        bool idle = kind =~ /idle/;
        # the client's messages are processed while the send waits in the other thread
        string msg = "block-in-thread";
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        if (idle) {
            handler.listeners.get(HangGuard).startHeartbeat(0, "", 1);
        } else {
            # a text message with a reserved bit that no extension defines
            client.sendData(<c18000000000>);
        }
        assertEq("WEBSOCKET-CLOSING-ERROR", conn.results.get(HangGuard),
            "a message after the blocked send is refused");
        checkOtherClient();
        client.grant(Payload * 4);
        # a frame header with a length of 64 bits, the message, and the header and the code of the close frame
        binary data = client.readBytes(10 + Payload + 4);
        int code = idle ? WSCC_GoingAway : WSCC_ProtocolError;
        assertEq(0x88, data[10 + Payload], "the close frame follows the message sent before the blocked one");
        assertEq(code, (data[12 + Payload] << 8) | data[13 + Payload], "the client gets the close code");
        # a masked close frame with the code 1000
        client.sendData(<88820000000003e8>);
        hash<auto> end = client.readToEnd();
        assertFalse(exists end.reset, "the stream was not reset");
        assertFalse(conn.ended.get(HangGuard).forced);
        assertEq(code, conn.getCloseCode());
    }

    #! the end of a connection doesn't end another one, whose handler sends a message to it
    testForwardH2(string kind) {
        RawH2Client target = startH2("queue");
        BlockedConnection tconn = handler.registered.get(HangGuard);
        assertEq("sent", tconn.results.get(HangGuard));
        handler.target = tconn;
        on_exit handler.target = NOTHING;
        Queue msgs();
        WebSocketClient client = makeClient("1.1", msgs);
        client.connect();
        client.send("ping");
        assertEq("pong", msgs.get(HangGuard));
        client.send("forward");
        handler.waiting.get(HangGuard);
        if (kind =~ /forced/) {
            tconn.forceStop();
        } else {
            target.sendData(ClientEnds{"a close frame"});
        }
        tconn.ended.get(HangGuard);
        assertEq("forwarded", msgs.get(HangGuard), "the handler of the other connection goes on");
        client.send("ping");
        assertEq("pong", msgs.get(HangGuard), "the other connection stays open");
        client.disconnect();
    }

    testCancelledH2(int forced) {
        # the stream is reset at once, and not because the client takes nothing for this time
        handler.test_end_timeout = 1h;
        RawH2Client client = startH2("block");
        BlockedConnection conn = waitForBlockedSend();
        Counter done(1);
        Queue started();
        Queue errors();
        int tid = background sub () {
            on_exit done.dec();
            try {
                on_error {
                    # the thread is cancelled from here on
                    if (forced) {
                        conn.forceStop();
                    } else {
                        conn.setStreamProcessor();
                    }
                }
                started.push(True);
                new Queue().get(HangGuard);
            } catch (hash<ExceptionInfo> ex) {
                errors.push(ex.err);
            }
        }();
        started.get(HangGuard);
        cancel_thread(tid);
        assertEq(0, done.waitForZero(HangGuard));
        assertEq("THREAD-CANCELLED", errors.get(HangGuard));
        checkEnded(conn, "block", forced.toBool());
        checkOtherClient();
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
    }

    #! the idle timeout of the handler applies from the setup on
    testIdleSetupH2() {
        handler.test_idle_timeout = 1;
        RawH2Client client(h2c_port, True);
        BlockedConnection conn = handler.registered.get(HangGuard);
        # the connection can be idle for long enough before the send waits, so nothing more is checked
        checkEnded(conn, "setup", False);
        handler.test_idle_timeout = 0;
        checkOtherClient();
    }

    #! the server finds an error in a message that the frame state accepts
    testInvalidMessageH2() {
        string msg = "block-in-thread";
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        # a text message with a reserved bit that no extension defines
        client.sendData(<c18000000000>);
        assertEq(WSCC_ProtocolError, checkEnded(conn, msg, False).code, "the close code tells the error");
        checkOtherClient();
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
    }

    #! an error of the handler ends the connection without a close handshake
    testHandlerErrorH2() {
        string msg = "block-in-thread";
        RawH2Client client = startH2(msg);
        BlockedConnection conn = waitForBlockedSend();
        client.sendText("fail");
        checkEnded(conn, msg, False);
        checkOtherClient();
        assertEq(<00000008>, client.readToEnd().reset, "the stream was reset");
    }

    testHandlerErrorH3() {
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        string msg = "block-in-thread";
        Queue msgs();
        WebSocketClient client = startH3(msg, msgs);
        BlockedConnection conn = waitForBlockedSend();
        client.send("fail");
        checkEnded(conn, msg, False);
        checkOtherClient();
        # the data is still held: only the reset can reach the client
        assertEq(NOTHING, msgs.get(HangGuard), "the client was told that its connection ended");
        client.disconnect();
    }

    #! no send waits, but the client has not taken the message
    testForcedQueuedH2() {
        RawH2Client client = startH2("queue");
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        assertEq(0, handler.waiting.size(), "no send waits");
        conn.forceStop();
        assertTrue(conn.ended.get(HangGuard).forced);
        checkOtherClient();
        hash<auto> end = client.readToEnd();
        assertEq(<00000008>, end.reset, "the stream was reset");
        assertEq(0, end.data.size(), "no data was sent to a client that granted no credit");
    }

    testForcedQueuedH3() {
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        Queue msgs();
        WebSocketClient client = startH3("queue", msgs);
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        assertEq(0, handler.waiting.size(), "no send waits");
        conn.forceStop();
        assertTrue(conn.ended.get(HangGuard).forced);
        checkOtherClient();
        # the data is still held: only the reset can reach the client
        assertEq(NOTHING, msgs.get(HangGuard), "the client was told that its connection ended");
        client.disconnect();
    }

    #! the size of the WebSocket frame of a message of 64 KiB or more: the server masks nothing
    const CountedSize = 100000;
    const CountedFrame = CountedSize + 10;

    testCountH2() {
        RawH2Client client(h2c_port, False);
        BlockedConnection conn = handler.registered.get(HangGuard);
        assertEq(0, conn.getOutboundQueueBytes(), "nothing waits");
        conn.send(binary(strmul("a", CountedSize)));
        assertEq(CountedFrame, conn.getOutboundQueueBytes(), "the client has granted no credit for the message");
        conn.send(binary(strmul("b", CountedSize)));
        assertEq(2 * CountedFrame, conn.getOutboundQueueBytes(), "both messages wait");
        assertEq(0, conn.getOutboundQueueSize(), "the stream has no queue of frames");
        # the client takes the first message and one byte of the second one
        client.grant(CountedFrame + 1);
        assertEq(CountedFrame + 1, client.readBytes(CountedFrame + 1).size());
        assertEq(CountedFrame - 1, conn.getOutboundQueueBytes(), "the rest of the second message waits");
        conn.forceStop();
        conn.ended.get(HangGuard);
        assertEq(0, conn.getOutboundQueueBytes(), "nothing waits on a connection that has ended");
    }

    testCountSetupH2() {
        RawH2Client client = startH2("setup");
        BlockedConnection conn = waitForBlockedSend();
        # a frame header with a length of 64 bits, and the message
        assertEq(2 * (10 + Payload), conn.setup_bytes, "the messages sent while the connection is set up wait");
        conn.forceStop();
        conn.ended.get(HangGuard);
        assertEq(0, conn.getOutboundQueueBytes(), "nothing waits on a connection that has ended");
    }

    testCountDeletedHandlerH2() {
        BlockedHandler own(new Logger("own", LoggerLevel::getLevelInfo()));
        HttpServer own_server(<HttpServerOptionInfo>{"logger": new Logger("own", LoggerLevel::getLevelInfo())});
        on_exit {
            own_server.stop();
            delete own_server;
        }
        own_server.setDefaultHandler("ws", own);
        int own_port = own_server.addListener(<HttpListenerOptionInfo>{
            "node": "127.0.0.1",
            "service": 0,
            "http_version": "h2c",
        }).port;
        own_server.waitForAsyncIo();
        RawH2Client client(own_port, False);
        client.sendText("queue");
        BlockedConnection conn = own.registered.get(HangGuard);
        assertEq("sent", conn.results.get(HangGuard));
        delete own;
        assertEq(10 + Payload, conn.getOutboundQueueBytes(), "the message waits");
        conn.forceStop();
        assertTrue(conn.waitForEnd(now_us() + HangGuard), "the connection has ended");
        assertEq(0, conn.getOutboundQueueBytes(), "nothing waits on a connection that has ended");
    }

    #! pollData() and pollDataImmediate() take the frames in order, and return nothing once the connection is closed
    testCountPolled() {
        BlockedConnection conn(handler, NOTHING, NOTHING, False);
        assertEq(NOTHING, conn.pollDataImmediate(), "no frame");
        assertEq(NOTHING, conn.pollData(), "no frame in the polling interval");
        map conn.send($1), ("a", "bcd", "ef");
        # each frame has a header of two bytes
        assertEq(12, conn.getOutboundQueueBytes(), "three frames wait");
        assertEq(ws_encode_message("a"), conn.pollData());
        assertEq(9, conn.getOutboundQueueBytes(), "two frames wait");
        assertEq(ws_encode_message("bcd"), conn.pollDataImmediate());
        assertEq(4, conn.getOutboundQueueBytes(), "one frame waits");
        # a frame that the socket did not take
        assertTrue(conn.queuePendingSend(<010203>));
        assertEq(7, conn.getOutboundQueueBytes(), "the frame kept for the next write is counted");
        assertEq(<010203>, conn.dequeuePendingSend());
        assertEq(4, conn.getOutboundQueueBytes(), "one frame waits");
        conn.forceStop();
        assertEq(ws_encode_message("ef"), conn.pollData(), "a frame sent before the end");
        assertEq(NOTHING, conn.pollData(), "the closed connection has no frame");
        assertEq(NOTHING, conn.pollDataImmediate());
        assertEq(0, conn.getOutboundQueueBytes(), "nothing waits");
    }

    testCountH3() {
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        Queue msgs();
        WebSocketClient client = startH3("ping", msgs);
        assertEq("pong", msgs.get(HangGuard));
        BlockedConnection conn = handler.registered.get(HangGuard);
        conn.holdData();
        # the frames of the answers can be unacknowledged still
        int before = conn.getOutboundQueueBytes();
        assertTrue(before <= 12, sprintf("only answers can wait: %d", before));
        conn.send(binary(strmul("a", CountedSize)));
        int waiting = conn.getOutboundQueueBytes();
        assertTrue(waiting >= CountedFrame && waiting <= CountedFrame + before,
            sprintf("the message waits: %d, %d before", waiting, before));
        # debug-builtin-guard: checkHooks()
        call_function("dbg_quic_release_stream_data");
        assertEq(CountedSize, msgs.get(HangGuard).size(), "the client got the message");
        client.disconnect();
        conn.ended.get(HangGuard);
        assertEq(0, conn.getOutboundQueueBytes(), "nothing waits on a connection that has ended");
    }

    private checkHooks() {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("the library is not built with debugging");
        }
    }

    testForcedH3(string msg) {
        # the stream is reset at once, and not because the client takes nothing for this time
        handler.test_end_timeout = 1h;
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        Queue msgs();
        WebSocketClient client = startH3(msg, msgs);
        BlockedConnection conn = waitForBlockedSend();
        conn.forceStop();
        checkEnded(conn, msg, True);
        checkOtherClient();
        # the data is still held: only the reset can reach the client
        assertEq(NOTHING, msgs.get(HangGuard), "the client was told that its connection ended");
        client.disconnect();
    }

    testClientCloseH3(string msg) {
        checkHooks();
        # debug-builtin-guard: checkHooks()
        on_exit call_function("dbg_quic_release_stream_data");
        # the client gets the data later, and the stream stays until then
        handler.test_end_timeout = HangGuard;
        Queue msgs();
        WebSocketClient client = startH3(msg, msgs);
        BlockedConnection conn = waitForBlockedSend();
        # the client waits for the answer to its close frame, which comes after the message held back
        Counter closing(1);
        background sub () {
            on_exit closing.dec();
            client.disconnect(WSCC_NormalClosure);
        }();
        hash<auto> info = checkEnded(conn, msg, False);
        assertEq(WSCC_NormalClosure, info.code, "the close code is the client's");
        checkOtherClient();
        # debug-builtin-guard: checkHooks()
        call_function("dbg_quic_release_stream_data");
        assertEq(0, closing.waitForZero(HangGuard), "the client closed the connection");
        assertEq(WSCC_NormalClosure, client.getCloseCode(), "the close frame was answered");
    }
}
