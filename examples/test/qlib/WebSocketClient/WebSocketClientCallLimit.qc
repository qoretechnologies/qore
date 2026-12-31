# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the WebSocketClientCallLimit-<n>.qtest tests (see addPartCase()): their calls run until their time
# limits, so all of them together take more than two minutes

# The time limit of the call that connects a WebSocketClient: the connection of a lent client runs for its owner, and
# the one of a client that the code owns ends within it (qoretechnologies/qore#10065)

class EchoConnection inherits WebSocketConnection {
    private {
        EchoHandler echo;
        Queue closed;
        Queue held;
        Queue release;
        Queue greeted;
    }

    #! With \a current False, the connection belongs to an earlier attempt, and nobody hears of it
    constructor(EchoHandler handler, bool current) : WebSocketConnection(handler) {
        echo = handler;
        closed = current ? handler.closed : new Queue();
        held = current ? handler.held : new Queue();
        release = handler.release;
        greeted = current ? handler.greeted : new Queue();
    }

    registered() {
        if (echo.greet) {
            send("greeting");
            greeted.push(True);
        }
    }

    gotMessage(string msg) {
        if (msg == "hold") {
            # the server does not answer the client's close frame meanwhile
            held.push(True);
            release.get(60s);
            return;
        }
        if (msg == "flood") {
            # until the connection is closed
            try {
                while (release.empty()) {
                    send("more");
                    usleep(5ms);
                }
            } catch () {
            }
            return;
        }
        send("echo " + msg);
    }

    gotMessage(binary msg) {
    }

    connectionClosed() {
        closed.push(True);
    }
}

class EchoHandler inherits WebSocketHandler {
    public {
        Queue opened();
        Queue closed();
        Queue held();
        Queue release();
        Queue refused();
        #! Gets an element when the first message of a connection was sent
        Queue greeted();
        #! True if each connection begins with a message
        bool greet = False;
        #! True if no connection is accepted
        bool refuse = False;
    }

    private {
        #! the number of the attempt, which is the path of its requests
        int attempt = 0;
        #! protects the queues and the number of the attempt
        Mutex attempt_lock();
    }

    #! Makes new queues: a late event of a connection of the attempt before goes to the old ones
    /** The server can get a request of the attempt before only after this call; its path tells it
    */
    reset() {
        AutoLock al(attempt_lock);
        ++attempt;
        opened = new Queue();
        closed = new Queue();
        held = new Queue();
        # no connection of the attempt before waits any more
        release.push(True);
        release = new Queue();
        greeted = new Queue();
        refused = new Queue();
        refuse = False;
    }

    #! Returns the path for the requests of this attempt
    string getPath() {
        return sprintf("/%d", attempt);
    }

    hash<auto> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        if (refuse && isCurrent(cx)) {
            refused.push(True);
            return {"code": 503, "body": "no connection is accepted"};
        }
        return WebSocketHandler::handleRequest(cx, hdr, b);
    }

    WebSocketConnection getConnectionImpl(hash<auto> cx, hash<auto> hdr, string cid) {
        AutoLock al(attempt_lock);
        bool current = isCurrent(cx);
        EchoConnection rv(self, current);
        if (current) {
            opened.push(rv);
        }
        return rv;
    }

    #! Returns True if the request was made in this attempt
    private bool isCurrent(hash<auto> cx) {
        return cx.url.path == attempt.toString();
    }
}

#! Keeps the messages of the client's log
class TestAppender inherits LoggerAppenderWithLayout {
    private {
        Mutex m();
        list<string> messages = ();
        Queue arrived();
    }

    constructor() : LoggerAppenderWithLayout("warnings", new LoggerLayoutPattern("%m")) {
        open();
    }

    processEventImpl(int type, auto params) {
        if (type == EVENT_LOG) {
            AutoLock al(m);
            messages += params;
            arrived.push(params);
        }
    }

    #! Waits for a message
    string waitMessage(string part) {
        while (True) {
            string msg = arrived.get(60s);
            if (msg.find(part) >= 0) {
                return msg;
            }
        }
    }

    list<string> getMessages() {
        AutoLock al(m);
        return messages;
    }
}

#! Reports the end of each connection
class ReportingClient inherits WebSocketClient {
    public {
        Queue opened();
        Queue pongs();
        Queue closings();
    }

    private {
        Mutex lck();
    }

    constructor(code cb, hash<auto> opts) : WebSocketClient(cb, opts) {
    }

    private connectionOpened(hash<auto> info) {
        opened.push(True);
    }

    private receivedPong(*data msg) {
        pongs.push(True);
    }

    private closingConnection() {
        # needs time that is left
        AutoLock al(lck);
        closings.push(getAsyncCloseCause() ?? "none");
    }
}

#! Reports the end of each connection; its events can be stopped by a call that the owner gives away
class StoppedClient inherits WebSocketClientWithSerialization {
    public {
        Queue closings();
    }

    private {
        Mutex lck();
    }

    constructor(hash<auto> opts) : WebSocketClientWithSerialization(opts) {
    }

    private closingConnection() {
        {
            AutoLock al(lck);
            closings.push(True);
        }
        WebSocketClientWithSerialization::closingConnection();
    }
}

#! A host that closes the clients that code makes in its calls
class ClosingHost {
    public {
        #! Gets an element when a client has ended
        Queue done();
        int registered = 0;
        #! Asks the client to close
        *code<nothing()> request;
    }

    hash<auto> getCapabilities() {
        return {"register_producer_close": \register()};
    }

    code register(code<nothing()> request) {
        ++registered;
        self.request = request;
        Queue q = done;
        return sub () { q.push(True); };
    }
}

#! Runs a step between the handshake and the start of the connection, and one after its early messages were taken
class EarlyClient inherits WebSocketClient {
    public {
        #! Tells the owner that the connection starts
        Queue starting();
        #! Tells the calling code to go on
        Queue go();
        #! Tells the owner that the early messages were taken
        Queue started();
    }

    constructor(code cb, hash<auto> opts) : WebSocketClient(cb, opts) {
    }

    private startAsyncIo() {
        starting.push(True);
        go.get(30s);
        WebSocketClient::startAsyncIo();
    }

    private runInitialDrain(WscConnection c) {
        WebSocketClient::runInitialDrain(c);
        started.push(True);
    }
}

class WebSocketClientCallLimitBase inherits QUnit::Test {
    private {
        const Code = "%modern
nothing sub connect(object client) { client.connect(); }
nothing sub reconnect(object client) { client.reconnect(); }
nothing sub call(code f) { f(); }
nothing sub spin() { while (True) { usleep(20ms); } }
";
        #! Code with a client of its own
        const OwnCode = Code + "
class OwnClient inherits WebSocketClient {
    private {
        Queue closings;
        *int released_left_us;
        *int release_us;
        *WebSocketClient::WscConnection last;
    }
    constructor(hash<auto> opts, code cb, Queue closings) : WebSocketClient(cb, opts) { self.closings = closings; }
    private closingConnection() {
        # a loop needs time that is left
        for (int i = 0; i < 10; ++i) {
        }
        closings.push(getAsyncCloseCause() ?? 'none');
    }
    # called when the close handshake is over, before the report
    private releaseClaimedConnection(hash<WscAsyncIoResources> res) {
        int start = clock_get_monotonic_us();
        WebSocketClient::releaseClaimedConnection(res);
        release_us = clock_get_monotonic_us() - start;
        released_left_us = get_call_context().timeLimitRemainingUs();
    }
    *int getReleaseUs() { return release_us; }
    *int getReleasedLeftUs() { return released_left_us; }
    private runInitialDrain(WebSocketClient::WscConnection c) {
        last = c;
        remove released_left_us;
        remove release_us;
        WebSocketClient::runInitialDrain(c);
    }
    private deliverPendingMessages(WebSocketClient::WscConnection c) {
        WebSocketClient::deliverPendingMessages(c);
    }
    # delivers after the time limit what is left of the first connection
    bool endLate() {
        *WebSocketClient::WscConnection c = remove last;
        if (!c) {
            return False;
        }
        deliverPendingMessages(c);
        return True;
    }
}
our *OwnClient own;
object sub make(hash<auto> opts, code cb, Queue closings) {
    own = new OwnClient(opts, cb, closings);
    own.connect();
    return own;
}
bool sub use_again() {
    own.connect();
    bool rv = own.isOpen();
    own.disconnect();
    return rv;
}
nothing sub disconnect() { own.disconnect(); }
nothing sub connect_again() { own.connect(); }
OwnClient sub create(hash<auto> opts, code cb, Queue closings) {
    own = new OwnClient(opts, cb, closings);
    return own;
}
# uses up the time of the call after the close handshake
class LateClient inherits OwnClient {
    public { bool late = False; }
    constructor(hash<auto> opts, code cb, Queue closings) : OwnClient(opts, cb, closings) {}
    private releaseClaimedConnection(hash<WscAsyncIoResources> res) {
        OwnClient::releaseClaimedConnection(res);
        while (late) {
            usleep(1ms);
        }
    }
}
object sub make_late(hash<auto> opts, code cb, Queue closings) {
    own = new LateClient(opts, cb, closings);
    own.connect();
    return own;
}
bool sub reconnect_own(bool late) {
    cast<LateClient>(own).late = late;
    return own.reconnect();
}
# connects again whenever a connection has ended
class ChainClient inherits OwnClient {
    public { int tries = 0; }
    constructor(hash<auto> opts, code cb, Queue closings) : OwnClient(opts, cb, closings) {}
    private closingConnection() {
        OwnClient::closingConnection();
        # connect() is refused at once with less time
        if (get_call_context().timeLimitRemainingUs() >= 10000) {
            ++tries;
        }
        connect();
    }
}
int sub get_tries() { return cast<ChainClient>(own).tries; }
object sub make_chain(hash<auto> opts, code cb, Queue closings) {
    own = new ChainClient(opts, cb, closings);
    own.connect();
    return own;
}
# the end of its connection takes longer than the call has time
class SlowClient inherits OwnClient {
    private {
        bool slow = True;
        *Queue entered;
        *Queue deliveries;
    }
    constructor(hash<auto> opts, code cb, Queue closings) : OwnClient(opts, cb, closings) {}
    setFast() { slow = False; }
    setEntered(Queue entered) { self.entered = entered; }
    setDeliveries(Queue deliveries) { self.deliveries = deliveries; }
    private deliverPendingMessages(WebSocketClient::WscConnection c) {
        if (deliveries) { deliveries.push(True); }
        OwnClient::deliverPendingMessages(c);
    }
    private explicitDisconnect() {
        if (entered) { entered.push(True); }
        while (slow) { usleep(20ms); }
    }
}
object sub make_slow(hash<auto> opts, code cb, Queue closings) {
    own = new SlowClient(opts, cb, closings);
    own.connect();
    return own;
}
object sub make_and_burn(hash<auto> opts, code cb, Queue closings) {
    own = new SlowClient(opts, cb, closings);
    own.connect();
    while (True) {}
    return own;
}
# its closing callback takes longer than the call has time
class StuckClient inherits OwnClient {
    constructor(hash<auto> opts, code cb, Queue closings) : OwnClient(opts, cb, closings) {}
    private closingConnection() {
        OwnClient::closingConnection();
        while (True) { usleep(20ms); }
    }
}
# its logger does not return, or fails, when the end of the connection or a failed close frame is logged
class EndAppender inherits LoggerAppenderWithLayout {
    private { bool fails; }
    constructor(bool fails) : LoggerAppenderWithLayout('end', new LoggerLayoutPattern('%m')) {
        self.fails = fails;
        open();
    }
    processEventImpl(int type, auto params) {
        if (type != EVENT_LOG || params.toString() !~ /Disconnected websocket|cannot send the close frame/) {
            return;
        }
        if (fails) {
            throw 'LOGGER-ERROR', 'the logger fails';
        }
        while (True) { usleep(20ms); }
    }
}
# a method of the client that it overrides does not return, or fails, when the connection ends
class OverridingClient inherits OwnClient {
    private { string how; bool armed = False; int captures = 0; }
    constructor(hash<auto> opts, code cb, Queue closings, string how) : OwnClient(opts, cb, closings) {
        self.how = how;
    }
    arm() { armed = True; }
    private sendClose(int code, *string txtmsg) {
        if (armed && how == 'failing close') {
            throw 'CLOSE-ERROR', 'the close frame fails';
        }
        OwnClient::sendClose(code, txtmsg);
    }
    private clearTid() {
        while (armed && how == 'clearTid') { usleep(20ms); }
        OwnClient::clearTid();
    }
    private captureCloseInfoUnlocked(reference<hash<WebSocketClient::WscAsyncIoResources>> res, bool latest) {
        # the second time after the close handshake
        while (armed && how == 'captureCloseInfo' && captures++) { usleep(20ms); }
        OwnClient::captureCloseInfoUnlocked(\\res, latest);
    }
}
object sub make_stuck(hash<auto> opts, code cb, Queue closings, string how) {
    if (how == 'clearTid' || how == 'captureCloseInfo' || how == 'failing close') {
        OverridingClient client(opts, cb, closings, how);
        if (how == 'failing close') {
            Logger l('end', LoggerLevel::getLevelDebug());
            l.addAppender(new EndAppender(True));
            client.setLogger(l);
        }
        own = client;
        own.connect();
        client.arm();
        return own;
    }
    if (how =~ /logger/) {
        own = new OwnClient(opts, cb, closings);
        Logger l('end', LoggerLevel::getLevelInfo());
        l.addAppender(new EndAppender(how == 'failing logger'));
        own.setLogger(l);
    } else {
        own = new StuckClient(opts, cb, closings);
    }
    own.connect();
    return own;
}
OwnClient sub get_own() { return own; }
nothing sub forget() { remove own; }
bool sub end_late() { return own.endLate(); }
hash<auto> connect_info;
nothing sub poll_connect() { connect_info = own.startPollConnect().getOutput(); }
nothing sub start_loop() { own.startEventLoop(connect_info); }
nothing sub connect_async(Queue ready) { own.connectAsync(NOTHING, ready); ready.get(); }
nothing sub report_deliveries(Queue deliveries) { cast<SlowClient>(own).setDeliveries(deliveries); }
nothing sub report_end(Queue entered) { cast<SlowClient>(own).setEntered(entered); }
# connects when hardly any time is left
nothing sub connect_late(int left_us) {
    while (get_call_context().timeLimitRemainingUs() > left_us) {}
    own.connect();
}
nothing sub set_fast() { cast<SlowClient>(own).setFast(); }
";
        const Connections = {
            "HTTP/1.1": {"tls": False},
            "HTTP/2": {"tls": True, "http_version": "2.0"},
            "HTTP/3": {"tls": True, "http_version": "3.0"},
        };

        #! The time limit of the calls in milliseconds in the first attempt of a case
        const FirstLimit = 3000;

        #! The number of attempts, each one with twice the time of the one before
        const Attempts = 4;

        #! The exception of an attempt in which the sandboxed code did not get its time from a busy machine
        const Late = "LATE";

        #! The time in microseconds that is enough for a report also on a busy machine
        const ReportTimeUs = 300000;

        #! The time limit of the calls in milliseconds
        int limit = FirstLimit;
        #! When the last call of code with a limit began, in microseconds
        int call_start;
        HttpServer server;
        EchoHandler echo();
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string url;
        string tls_url;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "a request of an attempt that was too late is not taken for one of the next attempt",
            \lateRequestTest());
        foreach string proto in (keys Connections) {
            addPartCase(1, proto + ": the connection of a lent client goes on after the limit of the call",
                \lentTest(), proto);
            addPartCase(1, proto + ": the first messages of a lent client are delivered for its owner", \earlyTest(),
                proto);
            addPartCase(1, proto + ": the connection of a client that the code owns ends with the limit of the call",
                \ownTest(), proto);
            addPartCase(1, proto + ": the end is reported if the limit ends while a permitted stop waits",
                \stopTest(), proto);
            addPartCase(2, proto + ": the end is reported if the limit ends while the code's own disconnect() waits",
                \ownDisconnectTest(), proto);
            addPartCase(2, proto + ": a reconnect() whose time ends does not stop the next one",
                \lateReconnectTest(), proto);
            addPartCase(2, proto + ": the end is reported within the time of the call only", \slowTest(), proto);
            addPartCase(2, proto + ": no delivery is started again after the time of the call", \floodTest(), proto);
            addPartCase(3, proto + ": the host does not wait for a closing callback that takes too long", \stuckTest(),
                proto);
            addPartCase(3, proto + ": automatic reconnects end with the limit of the call", \reconnectTest(), proto);
            addPartCase(2, proto + ": connections that the closing callback makes end with the limit of the first call",
                \chainTest(), proto);
            addPartCase(3, proto + ": the connection of a client that the code owns goes on without a limit",
                \noLimitTest(), proto);
            addPartCase(3, proto + ": the call that connected counts for each way to connect",
                \otherConnectsTest(), proto);
            addPartCase(1, proto + ": the network policy of the calling code holds for a lent client", \policyTest(),
                proto);
        }
        addPartCase(3, "a CPU time limit does not end a connection that does not use the time", \cpuLimitTest());
        addPartCase(3, "a connection is closed if the CPU time is used up", \cpuUsedTest());
        addPartCase(3, "a connection is closed after its limit if the sandbox was interrupted then", \interruptTest());
        addPartCase(3, "no connection is made in the last moment of the call", \lateConnectTest());
        addPartCase(3, "a client is deleted while its connection ends", \deleteTest());
        addPartCase(3, "a client that code of the host connects in the call of sandboxed code goes on",
            \hostCallTest());
        addPartCase(3, "a client of sandboxed code that other sandboxed code connects", \otherSandboxTest());
        addPartCase(3, "sandboxed code can't run a delivery without its sandbox", \detachedTest());
        set_return_value(main());
    }

    #! Adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Each case is run by runCase()
    addTestCase(string name, code call, *softlist<auto> args, *softlist<string> depends) {
        QUnit::Test::addTestCase(name, \runCase(), (call, args), depends);
    }

    #! Runs a case, again with more time if the machine was too busy for the limits of the attempt
    /** The end of a connection is reported within the time of the call only, so that nothing is reported if the thread
        that would report it runs too late; if nothing is reported at all, the last attempt fails
    */
    private runCase(code call, *softlist<auto> args) {
        limit = FirstLimit;
        for (int i = 1; True; ++i) {
            try {
                call_function_args(call, args);
                return;
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != Late || i == Attempts) {
                    rethrow;
                }
                # never without a trace: a fault that comes only sometimes looks like this too
                printf("attempt %d with a limit of %d ms was too late, once more: %s\n", i, limit, ex.desc);
            }
            limit *= 2;
            setUp();
        }
    }

    #! Ends the attempt if something that must be done before a limit was not done
    private checkTime(bool done) {
        if (!done) {
            throw Late, sprintf("not done in the time of a call with a limit of %d ms", limit);
        }
    }

    #! Calls code whose limit must not end the call
    private auto callInTime(Program p, string func, ...) {
        call_start = clock_get_monotonic_us();
        try {
            return p.callFunctionArgs(func, argv);
        } catch (hash<ExceptionInfo> ex) {
            checkTime(ex.err != "SANDBOX-TIMEOUT");
            rethrow;
        }
    }

    #! Runs a step that needs the connection of the last call before it ends with the limit of this call
    private inTime(code step, *softlist<auto> args) {
        try {
            call_function_args(step, args);
        } catch (hash<ExceptionInfo> ex) {
            # the connection ends when a quarter of the time is left
            checkTime(ex.err !~ /^(WEBSOCKET-|QUEUE-TIMEOUT)/
                || clock_get_monotonic_us() - call_start < limit * 500);
            rethrow;
        }
    }

    #! Returns what a closing callback of limited code reported after a call that returned in time
    /** The callback runs with the call's limit, so on a busy machine it can be dropped if its thread runs after the
        call's time is over; if more than @ref ReportTimeUs remained when the connection was released, raises
        \c NOT-REPORTED (not retried) so a real loss is never hidden, otherwise ends the attempt through checkTime()
        so runCase() retries with more time and only the last attempt fails.
    */
    private auto getClosing(WebSocketClient client, Queue q, timeout wait = 30s) {
        try {
            return q.get(wait);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "QUEUE-TIMEOUT") {
                *int left_us = call_object_method(client, "getReleasedLeftUs");
                if (left_us && left_us > ReportTimeUs) {
                    throw "NOT-REPORTED", sprintf("the connection was closed %d ms before the limit of the call "
                        "without a report", left_us / 1000);
                }
                checkTime(False);
            }
            rethrow;
        }
    }

    #! Returns what the closing callback of limited code reports
    /** The connection must have ended with a report if the call had time left for it after the close handshake;
        without this time, the report was left out as the machine was too busy

        @param client the client, made by OwnCode
        @param q what the callback reports
        @param start when the call began whose limit ends the connection, if it is not the last one
    */
    private auto getEnd(WebSocketClient client, Queue q, *int start) {
        int limit_end = (start ?? call_start) + limit * 1000;
        while (True) {
            # no event tells that the callback was left out: the connection is closed then
            bool open = client.isOpen();
            int now = clock_get_monotonic_us();
            try {
                return q.get(open ? 50ms : 10s);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "QUEUE-TIMEOUT") {
                    rethrow;
                }
            }
            if (!open) {
                *int left_us = call_object_method(client, "getReleasedLeftUs");
                if (left_us && left_us > ReportTimeUs) {
                    throw "NOT-REPORTED", sprintf("the connection was closed %d ms before the limit of the call "
                        "without a report", left_us / 1000);
                }
                *int release_us = call_object_method(client, "getReleaseUs");
                throw Late, sprintf("no time was left for the report with a limit of %d ms; the release took %s",
                    limit, exists release_us ? sprintf("%d ms", release_us / 1000) : "too long");
            }
            if (now > limit_end + 60000000) {
                throw "STILL-OPEN", "the connection did not end with the limit of the call";
            }
        }
    }

    globalSetUp() {
        server = new HttpServer(<HttpServerOptionInfo>{});
        server.setDefaultHandler("echo", echo);
        url = sprintf("ws://127.0.0.1:%d",
            server.addListener(<HttpListenerOptionInfo>{"service": 0, "node": "127.0.0.1"}).port);
        tls_url = sprintf("wss://127.0.0.1:%d", server.addListener(<HttpListenerOptionInfo>{
            "service": 0,
            "node": "127.0.0.1",
            "cert": new SSLCertificate(TestCertificates::CertPem),
            "key": new SSLPrivateKey(TestCertificates::KeyPem),
        }).port);
    }

    globalTearDown() {
        # no connection waits for a row that failed
        echo.release.push(True);
        delete server;
    }

    setUp() {
        echo.reset();
    }

    lentTest(string name) {
        Queue messages();
        Queue sandboxed();
        # the first PING is due after the limit of the call
        ReportingClient client(sub (*data msg) {
            sandboxed.push(SandboxManager::isSandboxed());
            messages.push(msg);
        }, getOptions(name) + {"reconnect": True, "heartbeat": limit + 1000});
        Program p = getProgram(getSandbox(limit));
        callInTime(p, "connect", client);
        checkProtocol(name, client);
        EchoConnection conn = echo.opened.get(30s);
        # the limit of this call ends after the one of the call that connected
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        client.pongs.get(60s);
        checkEcho(client, messages, "the connection goes on");
        assertEq(0, client.closings.size());
        assertFalse(sandboxed.get(30s), "the owner's callback runs with the rights of the owner");
        # the owner's option holds as well
        client.opened.clear();
        conn.stop(WSCC_GoingAway);
        client.opened.get(60s);
        checkEcho(client, messages, "the client connects again for its owner");
        client.disconnect();
        assertFalse(client.isOpen());
    }

    #! The server gets the request of an attempt that was too late only when the next attempt has begun
    lateRequestTest() {
        hash<auto> opts = getOptions("HTTP/1.1");
        echo.reset();
        Queue messages();
        code cb = sub (*data msg) { messages.push(msg); };
        WebSocketClient late(cb, opts);
        late.connect();
        on_exit late.disconnect();
        # the server answers the handshake before it makes the connection: the echo tells that this is done
        checkEcho(late, messages, "the server has the late connection");
        assertEq(0, echo.opened.size());
        WebSocketClient client(cb, getOptions("HTTP/1.1"));
        client.connect();
        on_exit client.disconnect();
        checkEcho(client, messages, "the server has the connection of the next attempt");
        assertEq(1, echo.opened.size());
    }

    #! The messages that arrive with the handshake are delivered while the call of the borrower runs
    /** With HTTP/2 and HTTP/3, the calling code and a thread of the controller can both take them; which one is first
        cannot be told in advance, so several connections are made
    */
    earlyTest(string name) {
        for (int i = 0; i < (Connections{name}.http_version ? 5 : 1); ++i) {
            checkEarlyMessage(name, 0);
        }
        # the callback goes on after the limit of the calling code
        checkEarlyMessage(name, limit);
    }

    private checkEarlyMessage(string name, int call_limit) {
        echo.greet = True;
        on_exit echo.greet = False;
        Queue messages();
        Queue sandboxed();
        int start = clock_get_monotonic_us();
        EarlyClient client(sub (*data msg) {
            if (msg) {
                if (call_limit && msg == "greeting") {
                    usleep(max(start + (call_limit + 500) * 1000 - clock_get_monotonic_us(), 1));
                    # a loop needs time that is left
                    for (int i = 0; i < 10; ++i) {
                    }
                }
                sandboxed.push(SandboxManager::isSandboxed());
                messages.push(msg);
            }
        }, getOptions(name));
        Queue errors();
        Program p = getProgram(getSandbox(call_limit));
        Counter done(1);
        background sub () {
            on_exit done.dec();
            try {
                start = clock_get_monotonic_us();
                p.callFunction("connect", client);
            } catch (hash<ExceptionInfo> ex) {
                errors.push(ex);
            }
        }();
        on_exit done.waitForZero();
        # the time of the call can be over before the client has started
        on_error {
            done.waitForZero();
            checkConnectError(errors, call_limit);
        }
        # many tasks of the controller give the calling code a better chance to be the first
        Counter gate(1);
        {
            on_exit gate.dec();
            {
                on_exit client.go.push(True);
                client.starting.get(30s);
                echo.greeted.get(30s);
                # there is no event for the arrival of the message at a connection that was not started
                usleep(500ms);
                for (int i = 0; i < 64; ++i) {
                    Qore::AsyncIoController::submitTask(task: sub () { gate.waitForZero(60s); });
                }
            }
            client.started.get(30s);
        }
        done.waitForZero();
        checkConnectError(errors, call_limit);
        checkProtocol(name, client);
        assertEq("greeting", messages.get(30s));
        assertFalse(sandboxed.get(30s), "the owner's callback runs with the rights of the owner");
        checkEcho(client, messages, "the connection goes on");
        client.disconnect();
    }

    private checkConnectError(Queue errors, int call_limit) {
        if (*hash<ExceptionInfo> ex = errors.tryGet().value) {
            checkTime(!call_limit || ex.err != "SANDBOX-TIMEOUT");
            throw ex.err, ex.desc;
        }
    }

    ownTest(string name) {
        Queue messages();
        Queue closings();
        SandboxManager sm = getSandbox(limit);
        Program p = getProgram(sm, "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make", getOptions(name) + {"reconnect": True},
            sub (*data msg) { messages.push(msg); }, closings);
        # waits for the end of the connection before the Program of its class goes
        on_exit delete client;
        checkProtocol(name, client);
        inTime(\checkEcho(), (client, messages, "the connection goes on after the call"));
        assertEq(WebSocketClient::CallLimitCause, getEnd(client, closings), "the end is reported");
        assertFalse(client.isOpen());
        assertFalse(client.isReconnecting(), "no reconnect is made");
        hash<ExceptionInfo> ex = getError(\client.send(), "x");
        assertEq("WEBSOCKET-NOT-CONNECTED-ERROR", ex.err, ex.desc);
        # the next connection is made again if it is lost, as the option says
        echo.opened.clear();
        callInTime(p, "connect_again");
        cast<EchoConnection>(echo.opened.get(30s)).stop(WSCC_GoingAway);
        inTime(\echo.opened.get(), 30s);
        assertNeq(WebSocketClient::CallLimitCause, getClosing(client, closings, 30s));
        assertEq(WebSocketClient::CallLimitCause, getEnd(client, closings), "the end of the connection made again");
        client.disconnect();
        callInTime(p, "disconnect");
        # the next connection has the time of its own call, and no end is left after it was closed
        assertTrue(callInTime(p, "use_again"));
        assertNeq(WebSocketClient::CallLimitCause, getClosing(client, closings, 60s));
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        assertEq(0, closings.size(), "each connection ends once");
        # a connection that was replaced does not end the new one
        callInTime(p, "connect_again");
        assertEq(WebSocketClient::CallLimitCause, getEnd(client, closings), "the end of another connection");
        assertFalse(client.isOpen());
        assertEq(0, closings.size());
    }

    stopTest(string name) {
        StoppedClient client(getOptions(name));
        TestAppender appender();
        Logger logger("test", LoggerLevel::getLevelWarn());
        logger.addAppender(appender);
        client.setLogger(logger);
        SandboxManager sm = getSandbox(limit);
        Program p = getProgram(sm);
        callInTime(p, "connect", client);
        checkProtocol(name, client);
        code<nothing()> stop = client.getStopCall();
        client.send("hold");
        assertTrue(echo.held.get(30s));
        {
            on_exit echo.release.push(True);
            sm.setWallTimeLimit(limit / 3);
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("call", stop));
            client.closings.get(30s);
        }
        assertFalse(client.isOpen());
        # an HTTP/2 or HTTP/3 stream that ends before the server has answered is logged as well
        assertEq((), (select appender.getMessages(), $1 =~ /callback|connection manager|SANDBOX/));
        client.connect();
        assertTrue(client.isOpen(), "the owner connects");
        client.disconnect();
        client.closings.get(30s);
        assertEq(0, client.closings.size(), "each connection ends once");
    }

    ownDisconnectTest(string name) {
        Queue messages();
        Queue closings();
        SandboxManager sm = getSandbox(limit);
        Program p = getProgram(sm, "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make", getOptions(name), sub (*data msg) { messages.push(msg); },
            closings);
        # waits for the end of the connection before the Program of its class goes
        on_exit delete client;
        client.send("hold");
        assertTrue(echo.held.get(30s));
        {
            on_exit echo.release.push(True);
            sm.setWallTimeLimit(limit / 3);
            # does not wait for the server's close frame until the time is over
            callInTime(p, "disconnect");
            checkTime(closings.size() > 0);
            assertEq(1, closings.size());
            closings.get();
        }
        assertFalse(client.isOpen());
        sm.setWallTimeLimit(limit);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        assertEq(0, closings.size(), "the connection ends once");
    }

    #! The time of reconnect() ends after the close handshake, before the reconnect is started
    /** It can't end while reconnect() waits for the server's close frame: that wait ends before the time of the call
    */
    lateReconnectTest(string name) {
        SandboxManager sm = getSandbox(limit);
        Program p = getProgram(sm, "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make_late", getOptions(name), sub (*data msg) {}, new Queue());
        # waits for the end of the connection before the Program of its class goes
        on_exit delete client;
        echo.opened.get(30s);
        sm.setWallTimeLimit(limit / 3);
        hash<ExceptionInfo> ex = getError(\p.callFunction(), ("reconnect_own", True));
        assertEq("SANDBOX-TIMEOUT", ex.err, ex.desc);
        assertFalse(client.isOpen());
        assertFalse(client.isReconnecting());
        assertEq(0, echo.opened.size());
        sm.setWallTimeLimit(limit);
        assertTrue(callInTime(p, "reconnect_own", False));
        assertTrue(exists echo.opened.get(30s), "the next call connects");
    }

    slowTest(string name) {
        Queue closings();
        Program p = getProgram(getSandbox(limit), "WebSocketClient", OwnCode);
        ClosingHost host();
        WebSocketClient client;
        {
            ThreadCapabilityScope scope(host.getCapabilities());
            client = callInTime(p, "make_slow", getOptions(name) + {"reconnect": True}, sub (*data msg) {},
                closings);
        }
        on_exit {
            p.callFunction("set_fast");
            delete client;
        }
        assertEq(1, host.registered);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        waitClosed(client);
        assertTrue(echo.closed.get(60s), "the server sees the end");
        assertTrue(host.done.get(60s), "the host does not wait for a client whose time is over");
        assertEq(0, closings.size(), "no code runs after its time");
        host.request();
        assertTrue(callInTime(p, "end_late"));
        assertEq(0, closings.size(), "a late delivery does not take the connection");
        echo.opened.get(30s);
        assertEq(0, echo.opened.size(), "no reconnect is made");
        assertFalse(client.isReconnecting());
        hash<ExceptionInfo> ex = getError(\client.send(), "x");
        assertEq("WEBSOCKET-NOT-CONNECTED-ERROR", ex.err, ex.desc);
        ex = getError(\client.send(), <00>);
        assertEq("WEBSOCKET-NOT-CONNECTED-ERROR", ex.err, ex.desc);
        ex = getError(\client.ping());
        assertEq("WEBSOCKET-NOT-CONNECTED-ERROR", ex.err, ex.desc);
        # the next calls can end it and connect again
        p.callFunction("set_fast");
        callInTime(p, "disconnect");
        assertNeq(WebSocketClient::CallLimitCause, getClosing(client, closings, 30s));
        assertTrue(callInTime(p, "use_again"));
        getClosing(client, closings, 30s);
        assertEq(0, closings.size());
    }

    #! The time ends while the closing callback runs: after the limit, disconnect() or a lost connection
    /** Also while the application's logger or a method that its class overrides runs, and with a logger that fails
    */
    stuckTest(string name) {
        foreach string how in (("limit", "disconnect", "server", "logger", "failing logger", "clearTid",
                "captureCloseInfo", "failing close")) {
            echo.reset();
            Queue closings();
            ClosingHost host();
            Program p = getProgram(getSandbox(limit), "WebSocketClient", OwnCode);
            WebSocketClient client;
            {
                ThreadCapabilityScope scope(host.getCapabilities());
                # the end is reported in time with a logger that fails, so a reconnect would be made
                client = callInTime(p, "make_stuck", getOptions(name) + {"reconnect": how != "failing logger"},
                    sub (*data msg) {}, closings, how);
            }
            on_exit delete client;
            switch (how) {
                case "disconnect":
                    try {
                        p.callFunction("disconnect");
                    } catch (hash<ExceptionInfo> ex) {
                        assertEq("SANDBOX-TIMEOUT", ex.err, ex.desc);
                    }
                    break;
                case "server":
                case "logger":
                case "failing logger":
                    cast<EchoConnection>(echo.opened.get(30s)).stop(WSCC_GoingAway);
                    break;
            }
            # a logger or an override that does not return leaves no time for the closing callback
            bool reported = how != "logger" && how != "clearTid" && how != "captureCloseInfo";
            if (reported) {
                getEnd(client, closings);
            }
            # the call that connected is over after this one
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
            host.request();
            try {
                host.done.get(30s);
            } catch (hash<ExceptionInfo> ex) {
                fail(sprintf("%s: the host waits for the client: %s", how, ex.err));
            }
            assertFalse(client.isOpen(), how);
            # for a client that would not reconnect, isReconnecting() tells only that it is not connected any more
            if (how != "disconnect" && how != "failing logger") {
                waitNoReconnect(client, how);
            }
            # getEnd() has taken the report
            assertEq(0, closings.size(), how);
        }
    }

    #! The server ends the connection and accepts no other one until the time is over
    reconnectTest(string name) {
        Queue closings();
        Program p = getProgram(getSandbox(limit), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make", getOptions(name) + {"reconnect": True}, sub (*data msg) {},
            closings);
        on_exit delete client;
        echo.refuse = True;
        cast<EchoConnection>(echo.opened.get(30s)).stop(WSCC_GoingAway);
        inTime(\echo.refused.get(), 30s);
        assertTrue(client.isReconnecting() || clock_get_monotonic_us() - call_start > limit * 750);
        checkReconnectsEnd(p, client);
        # another call can reconnect
        echo.refused.clear();
        callInTime(p, "reconnect", client);
        inTime(\echo.refused.get(), 30s);
        assertTrue(client.isReconnecting() || clock_get_monotonic_us() - call_start > limit * 750);
        checkReconnectsEnd(p, client);
        echo.refuse = False;
        callInTime(p, "reconnect", client);
        inTime(\echo.opened.get(), 60s);
    }

    #! Uses up the time of the call: no reconnect is made after it
    private checkReconnectsEnd(Program p, WebSocketClient client) {
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        waitNoReconnect(client, "no reconnect is made after the time of the call");
    }

    #! Waits until the client does not reconnect any more
    private waitNoReconnect(WebSocketClient client, string what) {
        # no event tells that the thread that reconnects, or that ended the connection, has ended
        int end = clock_get_monotonic_us() + 60000000;
        while (client.isReconnecting() && clock_get_monotonic_us() < end) {
            usleep(20ms);
        }
        assertFalse(client.isReconnecting(), what);
    }

    #! The server sends without a pause while the end of the connection takes too long
    floodTest(string name) {
        Queue closings();
        Queue deliveries();
        Program p = getProgram(getSandbox(limit), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make_slow", getOptions(name), sub (*data msg) {}, closings);
        on_exit {
            p.callFunction("set_fast");
            delete client;
        }
        p.callFunction("report_deliveries", deliveries);
        on_exit echo.release.push(True);
        inTime(\client.send(), "flood");
        assertTrue(deliveries.get(30s));
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        waitClosed(client);
        deliveries.clear();
        # the limit of this call ends after two seconds
        assertThrows("SANDBOX-TIMEOUT", \getProgram(getSandbox(2000)).callFunction(), "spin");
        assertLe(5, deliveries.size(), "no delivery is started again and again");
        assertEq(0, closings.size(), "no code runs after its time");
    }

    chainTest(string name) {
        Queue closings();
        # the second connection has the last second of the time
        Program p = getProgram(getSandbox(limit + 2000), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make_chain", getOptions(name), sub (*data msg) {}, closings);
        # the limit of this call ends after the one of the first
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        waitClosed(client);
        int count = closings.size();
        assertGe(1, count);
        assertEq((), (select closings.iterator(), $1 != WebSocketClient::CallLimitCause));
        checkTime(echo.opened.size() > 1);
        assertGe(2, echo.opened.size(), "the callback connected again");
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        assertEq(count, closings.size(), "no callback runs any more");
        # the server can see a connection that was begun within the time later than the end of the call
        assertLe(p.callFunction("get_tries") + 1, echo.opened.size(), "each callback makes one connection at most");
        delete client;
    }

    noLimitTest(string name) {
        Queue messages();
        Queue closings();
        Program p = getProgram(getSandbox(0), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make", getOptions(name), sub (*data msg) { messages.push(msg); },
            closings);
        on_exit delete client;
        checkEcho(client, messages, "the connection is open");
        Program other = getProgram(getSandbox(limit));
        assertThrows("SANDBOX-TIMEOUT", \other.callFunction(), "spin");
        checkEcho(client, messages, "the connection goes on");
        assertEq(0, closings.size());
        callInTime(p, "disconnect");
        assertNeq(WebSocketClient::CallLimitCause, closings.get(30s));
        assertFalse(client.isOpen());
    }

    cpuLimitTest() {
        Queue messages();
        Queue closings();
        SandboxManager sm = getSandbox(0);
        sm.setCPUTimeLimit(limit);
        Program p = getProgram(sm, "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make", getOptions("HTTP/1.1"),
            sub (*data msg) { messages.push(msg); }, closings);
        on_exit delete client;
        Program other = getProgram(getSandbox(limit + 1000));
        assertThrows("SANDBOX-TIMEOUT", \other.callFunction(), "spin");
        checkEcho(client, messages, "the connection goes on");
        assertEq(0, closings.size());
    }

    cpuUsedTest() {
        Queue closings();
        SandboxManager sm = getSandbox(0);
        sm.setCPUTimeLimit(2000);
        Program p = getProgram(sm, "WebSocketClient", OwnCode);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("make_and_burn", getOptions("HTTP/1.1"),
            sub (*data msg) {}, closings));
        WebSocketClient client = p.callFunction("get_own");
        on_exit {
            p.callFunction("set_fast");
            delete client;
        }
        assertFalse(client.isOpen(), "without any event");
        assertTrue(echo.closed.get(60s), "the server sees the end");
        assertEq(0, closings.size(), "no code runs after its time");
    }

    #! A connection is refused if it would end at once
    lateConnectTest() {
        Queue closings();
        Program p = getProgram(getSandbox(500), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "create", getOptions("HTTP/1.1"), sub (*data msg) {}, closings);
        on_exit delete client;
        hash<ExceptionInfo> ex;
        # on a busy machine, the time can be over before the call of connect()
        for (int i = 0; i < 50; ++i) {
            ex = getError(\p.callFunction(), ("connect_late", WebSocketClient::MinConnectTimeUs - 1000));
            if (ex.desc =~ /nearly over/) {
                break;
            }
        }
        assertEq("SANDBOX-TIMEOUT", ex.err);
        assertRegex("nearly over", ex.desc);
        assertEq((0, 0), (echo.opened.size(), closings.size()));
    }

    #! The client is deleted while its connection is being ended
    deleteTest() {
        Queue closings();
        Queue entered();
        Program p = getProgram(getSandbox(limit), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make_slow", getOptions("HTTP/1.1"), sub (*data msg) {}, closings);
        p.callFunction("report_end", entered);
        assertTrue(getEnd(client, entered));
        p.callFunction("forget");
        delete client;
        assertTrue(echo.closed.get(60s), "the server sees the end");
        assertLe(1, closings.size());
        delete p;
    }

    interruptTest() {
        Queue closings();
        SandboxManager sm = getSandbox(limit);
        Program p = getProgram(sm, "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "make", getOptions("HTTP/1.1"), sub (*data msg) {}, closings);
        on_exit delete client;
        sm.requestInterrupt();
        Program other = getProgram(getSandbox(limit));
        assertThrows("SANDBOX-TIMEOUT", \other.callFunction(), "spin");
        sm.clearInterrupt();
        assertFalse(client.isOpen(), "also if no timer could end it");
        hash<ExceptionInfo> ex = getError(\client.send(), "x");
        assertEq("WEBSOCKET-NOT-CONNECTED-ERROR", ex.err, ex.desc);
        client.disconnect();
        assertTrue(echo.closed.get(60s), "the server sees the end");
    }

    otherConnectsTest(string name) {
        Queue closings();
        Queue ready();
        Program p = getProgram(getSandbox(limit), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "create", getOptions(name), sub (*data msg) {}, closings);
        on_exit delete client;
        callInTime(p, "connect_async", ready);
        assertEq(WebSocketClient::CallLimitCause, getEnd(client, closings), "connectAsync()");
        # the call that connected has less time than the one that starts the event loop
        callInTime(p, "poll_connect");
        int connect_start = call_start;
        int start = clock_get_monotonic_us();
        assertThrows("SANDBOX-TIMEOUT", \getProgram(getSandbox(1000)).callFunction(), "spin");
        callInTime(p, "start_loop");
        assertEq(WebSocketClient::CallLimitCause, getEnd(client, closings, connect_start), "startPollConnect()");
        # one second later without the time of the first call
        checkTime(clock_get_monotonic_us() - start < limit * 1000 + 500000);
    }

    hostCallTest() {
        Queue messages();
        ReportingClient client(sub (*data msg) { messages.push(msg); }, getOptions("HTTP/1.1"));
        Program p = getProgram(getSandbox(limit));
        callInTime(p, "call", sub () { client.connect(); });
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "spin");
        checkEcho(client, messages, "the connection goes on");
        assertEq(0, client.closings.size());
        client.disconnect();
    }

    otherSandboxTest() {
        Queue messages();
        Queue closings();
        Program p = getProgram(getSandbox(0), "WebSocketClient", OwnCode);
        WebSocketClient client = callInTime(p, "create", getOptions("HTTP/1.1"),
            sub (*data msg) { messages.push(msg); }, closings);
        on_exit delete client;
        Program other = getProgram(getSandbox(limit));
        callInTime(other, "connect", client);
        checkEcho(client, messages, "the connection is open");
        assertEq(WebSocketClient::CallLimitCause, getEnd(client, closings), "it ends with the limit of the call");
        assertFalse(client.isOpen());
    }

    policyTest(string name) {
        Queue messages();
        ReportingClient client(sub (*data msg) { messages.push(msg); }, getOptions(name));
        Program p = getProgram(getSandbox(limit, "127.0.0.2/32"));
        hash<ExceptionInfo> ex = getError(\p.callFunction(), ("connect", client));
        assertEq("NETWORK-ACCESS-DENIED", ex.err, ex.desc);
        client.connect();
        checkProtocol(name, client);
        echo.opened.get(30s);
        # with a connection of the owner, which the code may not end
        foreach string func in (("connect", "reconnect")) {
            ex = getError(\p.callFunction(), (func, client));
            assertEq("PERMISSION-DENIED", ex.err, ex.desc);
            checkEcho(client, messages, "the owner's connection stays");
        }
        client.disconnect();
        # the attempts that the code starts are made with its rights
        TestAppender appender();
        Logger logger("test", LoggerLevel::getLevelAll());
        logger.addAppender(appender);
        client.setLogger(logger);
        callInTime(p, "reconnect", client);
        assertRegex("denied by security policy", appender.waitMessage("NETWORK-ACCESS-DENIED"));
        client.disconnect();
        assertFalse(client.isOpen());
        assertEq(0, echo.opened.size(), "no connection was made for the calling code");
    }

    detachedTest() {
        Program p = getProgram(getSandbox(limit), "AsyncSocketIo", "%modern
nothing sub run(code<nothing()> task) {
    AsyncSocketIo::ApplicationDelivery delivery();
    AsyncSocketIo::ApplicationDelivery::submitDetached(delivery, task, sub () {});
}
nothing sub run_with(AsyncSocketIo::ApplicationDelivery delivery, code<nothing()> task) {
    AsyncSocketIo::ApplicationDelivery::submitDetached(delivery, task, sub () {});
}
");
        Queue q();
        code<nothing()> task = sub () { q.push(True); };
        assertThrows("PERMISSION-DENIED", \p.callFunction(), ("run", task));
        AsyncSocketIo::ApplicationDelivery delivery();
        assertThrows("PERMISSION-DENIED", \p.callFunction(), ("run_with", delivery, task));
        AsyncSocketIo::ApplicationDelivery::submitDetached(delivery, task, sub () {});
        assertTrue(q.get(30s), "the host runs a delivery");
        assertEq(0, q.size());
    }

    private hash<auto> getOptions(string name) {
        hash<auto> info = Connections{name};
        hash<auto> opts = {
            "url": (info.tls ? tls_url : url) + echo.getPath(),
            "ssl_verify_cert": False,
            "timeout": 60s,
        };
        if (info.http_version) {
            opts.http_version = info.http_version;
        }
        return opts;
    }

    private SandboxManager getSandbox(int limit, string network = "127.0.0.1/32") {
        SandboxManager sm();
        sm.addNetworkAllowedIPRange(network);
        sm.setWallTimeLimit(limit);
        return sm;
    }

    private Program getProgram(SandboxManager sm, *string mod, string code_str = Code) {
        Program p(PO_NEW_STYLE);
        if (mod) {
            p.loadModule(mod);
            p.loadModule("Logger");
        }
        p.setSandboxManager(sm);
        p.parse(code_str, "borrower");
        return p;
    }

    private checkProtocol(string name, WebSocketClient client) {
        assertEq((name == "HTTP/2", name == "HTTP/3"), (client.isHttp2(), client.isHttp3()), name);
    }

    private checkEcho(WebSocketClient client, Queue messages, string text) {
        string msg = get_random_string(8);
        client.send(msg);
        *data answer;
        while (!exists (answer = messages.get(30s))) {
        }
        assertEq("echo " + msg, answer, text);
    }

    #! Waits until a connection is closed that no callback reports: there is no event to wait for
    private waitClosed(WebSocketClient client) {
        int end = clock_get_monotonic_us() + 60000000;
        while (client.isOpen()) {
            assertLt(end, clock_get_monotonic_us(), "the connection is closed");
            usleep(20ms);
        }
    }

    private hash<ExceptionInfo> getError(code func, *softlist<auto> args) {
        try {
            call_function_args(func, args);
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
        fail("no exception");
    }
}
