# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ServerSentEventConnection.qc Qore handler definition for the HttpServer module for providing SSE connections

/*  ServerSentEventHandler.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! the ServerSentEventHandler namespace contains all the objects in the ServerSentEventHandler module
public namespace ServerSentEventHandler {
#! the main web socket handler class
/** connections are represented by object descended from
    @ref ServerSentEventHandler::ServerSentEventConnection "ServerSentEventConnection".
    @ref ServerSentEventHandler::ServerSentEventHandler::getConnectionImpl() returns a suitable object for each
    connection, this method can be overridden in subclasses to return a custom object for each connection if required.

    @par Sending ServerSentEvent Message to Clients
    To send a message to an HTTP client, call one of the following methods:
    - @ref ServerSentEventHandler::ServerSentEventHandler::sendOne() "ServerSentEventHandler::sendOne()": send a
      message to single connection given its connection ID
    - @ref ServerSentEventHandler::ServerSentEventHandler::sendAll() "ServerSentEventHandler::sendAll()": send a
      message to all connected clients

    ServerSentEvent connections are identified by their HTTP connection ID as passed in
    @ref ServerSentEventHandler::ServerSentEventHandler::handleRequest() "ServerSentEventHandler::handleRequest()" in
    the \c "cx.id" argument when the connection is first established.
*/
public class ServerSentEventHandler inherits HttpServer::AbstractHttpSocketHandler, Logger::LoggerWrapper {
    public {
        #! default socket send timeout
        const DefaultSocketSendTimeout = 30s;

        #! default heartbeat interval in seconds
        const DefaultHeartbeatInterval = 20;

        #! default heartbeat message; this is a short comment to be used as a heartbeat message
        const DefaultHeartbeatMsg = ":hb\n\n";

        #! known constructor options
        const Options = (
            "heartbeat",
            "heartbeat_msg",
            "logger",
            "data",
            "asyncapi",
            "asyncapi_channel",
            "asyncapi_perspective",
            "validator",
            "max_queue_size",
            "sse_max_buffer_size",
        );

        #! The errors in a message itself, which a send to all connections raises (see sendAll())
        const MessageErrors = {
            "SSE-EVENT-ERROR": True,
            "ASYNCAPI-VALIDATION-ERROR": True,
            "SCHEMA-VALIDATION-ERROR": True,
            "SCHEMA-CHECK-LIMIT-ERROR": True,
        };

        #! Response header to SSE requests
        const SseResponseHeader = {
            "Cache-Control": "no-cache",
            "Connection": "Keep-Alive",
            "Content-Type": MimeTypeSse,
        };

        #! Data serialization support
        const DataSerializationSupport = {
            "json": \ServerSentEventHandler::serializeJson(),
            "none": \ServerSentEventHandler::serializeDefault(),
        };
    }

    private {
        #! connection read-write lock
        /** Each method that uses it holds a reference to it (a local variable whose name ends in \c _pin): the members
            of a deleted handler are destroyed while another thread can still be in one of its methods, and a lock that
            is destroyed while it is held raises \c LOCK-ERROR in the thread that deletes the handler.
        */
        RWLock rwl();

        #! The value of the serialization option
        string serialization;

        #! Value serialization code
        code<string(auto)> serializer;

        #! connection hash
        hash<string, ServerSentEventConnection> ch;

        #! maximum per-connection outbound event queue size before the connection is dropped (0 = unlimited)
        int max_queue_size = 0;

        #! the bound in bytes of the data held for the client of each stream, if set (see setSseMaxBufferSize())
        *int sse_max_buffer_size;

        #! heartbeat interval in seconds
        int heartbeat = DefaultHeartbeatInterval;

        #! heartbeat message returned by the default implementation of getHeartbeatMessage()
        string heartbeat_msg = DefaultHeartbeatMsg;

        #! Optional default AsyncAPI validator assigned to new connections
        *AsyncApi::AsyncApi3Schema asyncapi_validator;

        #! Default AsyncAPI channel assigned to new connections
        *string asyncapi_channel;

        #! Optional explicit AsyncAPI perspective assigned to new connections
        *enum<AsyncApi::AsyncApiPerspective> asyncapi_perspective;
    }

    private:internal {
        #! False if the object has the getHeartbeatMessage() of this class: its fixed message needs no handler thread
        bool makes_heartbeat_msg = True;
    }

    #! Create the object optionally with the given @ref HttpServer::AbstractAuthenticator "AbstractAuthenticator"
    /** @param auth the authentication object to use to authenticate connections (see
        @ref HttpServer::AbstractAuthenticator "AbstractAuthenticator"); if no
        @ref HttpServer::AbstractAuthenticator "AbstractAuthenticator" object is passed, then by default no
        authentication will be required
        @param opts options for the object with the following optional keys:
        - \c heartbeat: a non-negative integer value giving seconds for the heartbeat interval for the server
          connection; \c 0 disables heartbeats (default: 20 seconds)
        - \c heartbeat_msg: a string giving the event stream text sent as a heartbeat: one or more comment lines
          (lines that start with \c ":") followed by an empty line that ends the heartbeat, with any line ending of an
          event stream (<tt>"\n"</tt>, <tt>"\r"</tt> or <tt>"\r\n"</tt>), ex: <tt>":hb\n\n"</tt> (the default) or
          <tt>":one\n:two\n\n"</tt>; a heartbeat is a comment so that it is never dispatched as an event to a client
          and does not join the field lines of the next event; it is converted to UTF-8, the encoding of an event
          stream, when the handler is created (since %ServerSentEventHandler 1.2)
        - \c logger: a LoggerInterface object for logging
        - \c asyncapi: a string URL or file path to an AsyncAPI schema to load for automatic message validation
          on all new connections
        - \c validator: an @ref AsyncApi::AsyncApi3Schema "AsyncApi3Schema" object to use for automatic message
          validation on all new connections; this takes precedence over \c asyncapi
        - \c asyncapi_channel: the AsyncAPI channel name to use with \c asyncapi or \c validator; required when
          either validation option is configured
        - \c asyncapi_perspective: optional AsyncAPI perspective (\c "client" or \c "server", see
          @ref asyncapi_perspective); overrides the document's \c x-qore-perspective mark when set (since
          %ServerSentEventHandler 1.9)
        - \c max_queue_size: the maximum number of events queued for a connection by this handler before the client
          is dropped; \c 0 (the default) means no limit (see @ref setMaxQueueSize()); has no effect on HTTP/2, where
          the events are bounded in bytes only (see \c sse_max_buffer_size)
        - \c sse_max_buffer_size: the bound in bytes of the data held for the client of each stream of this handler;
          overrides the \c sse_max_buffer_size option of the listener (see @ref setSseMaxBufferSize())

        @throw SERVERSENTEVENTHANDLER-OPTION-ERROR unknown or invalid option, or a \c heartbeat_msg that cannot be
        converted to UTF-8 or is not one or more comment lines followed by an empty line (an empty string, a line
        that is not a comment, or a message without the empty line that ends it)
    */
    constructor(*HttpServer::AbstractAuthenticator auth, *hash<auto> opts)
            : HttpServer::AbstractHttpSocketHandler(auth) {
        constructorInit(opts);
    }

    #! Create the object optionally with the given optiond
    constructor(hash<auto> opts) : HttpServer::AbstractHttpSocketHandler() {
        constructorInit(opts);
    }

    #! returns the connection heartbeat interval as a number of seconds
    /** @return the connection heartbeat interval as a number of seconds
    */
    int getHeartbeat(ServerSentEventConnection conn) {
        return heartbeat;
    }

    #! sets the heartbeat interval as a number of seconds
    /** @param seconds the heartbeat interval as a number of seconds
    */
    setHeartbeat(softint seconds) {
        if (seconds < 0) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option \"heartbeat\" value %y is not a "
                "non-negative integer giving the number of seconds in the heartbeat interval", seconds);
        }
        heartbeat = seconds;
        logDebug("Set heartbeat to %d second%s", heartbeat, heartbeat == 1 ? "" : "s");
    }

    #! sets the heartbeat interval as a number of seconds
    /** @param seconds the heartbeat interval as a number of seconds
    */
    setHeartbeat(date seconds) {
        int secs = seconds.durationSeconds();
        if (secs < 0) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option \"heartbeat\" value %y is not a "
                "non-negative integer giving the number of seconds in the heartbeat interval", seconds);
        }
        heartbeat = secs;
        logDebug("Set heartbeat to %d second%s", heartbeat, heartbeat == 1 ? "" : "s");
    }

    #! sets the maximum per-connection outbound event queue size before a slow client is dropped (0 = unlimited)
    /** The limit has no effect on HTTP/2, where the events are bounded in bytes only (see @ref setSseMaxBufferSize()).

        @param size the maximum number of queued events; \c 0 disables the limit

        @throw SERVERSENTEVENTHANDLER-OPTION-ERROR the value is negative

        @since %ServerSentEventHandler 1.2
    */
    setMaxQueueSize(softint size) {
        if (size < 0) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("max_queue_size value %y is not a non-negative "
                "integer", size);
        }
        max_queue_size = size;
    }

    #! returns the maximum per-connection outbound event queue size (0 = unlimited)
    /** @since %ServerSentEventHandler 1.2
    */
    int getMaxQueueSize() {
        return max_queue_size;
    }

    #! sets the bound in bytes of the data held for the client of each new stream of this handler
    /** The bound overrides the \c sse_max_buffer_size option of the listener for the streams set up after the call.
        Queueing an event that would take the data held for a client over the bound drops the client; a send to that
        connection alone (@ref sendOne(), @ref ServerSentEventConnection::send()) then raises
        \c SSE-CLIENT-OVERFLOW, and @ref sendAll() continues with the other connections; see
        @ref httpserverasyncio_sse_buffer.

        @param size the bound in bytes; must be > 0

        @throw SERVERSENTEVENTHANDLER-OPTION-ERROR the value is not positive

        @since %ServerSentEventHandler 1.2
    */
    setSseMaxBufferSize(softint size) {
        if (size <= 0) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("sse_max_buffer_size value %y is not a positive "
                "integer", size);
        }
        sse_max_buffer_size = size;
    }

    #! returns the bound in bytes of the data held for the client of each stream set with this handler, if any
    /** @return the bound, or @ref nothing if the handler sets none (the listener's \c sse_max_buffer_size applies)

        @since %ServerSentEventHandler 1.2
    */
    *int getSseMaxBufferSize() {
        return sse_max_buffer_size;
    }

    #! called by the HTTP server to handle incoming HTTP requests
    /** To accept a dedicated connection; make sure the return value hash's \c "code" key is 101 (i.e.
        \c "Switching Protocols") and the \c "close" key is not @ref False "False"

        @param cx call context hash; see @ref httpserverutil_request_context for details; note that \c id is the
        unique HTTP connection ID; this ID is also used to identify the HTTP client connection in
        @ref ServerSentEventHandler::ServerSentEventHandler::sendOne() "ServerSentEventHandler::sendOne()"
        @param hdr incoming header hash; all keys will be converted to lower-case, additionally the following keys
        will be present:
        - \c method: the HTTP method received (ie \c "GET", \c "POST", etc)
        - \c path: the HTTP path given in the request after URL decoding the resource path; the query string remains
          percent-encoded until parsed
        - \c http_version: the HTTP version number in the request (e.g. \c "1.1"; note that SSE
          requires HTTP/1.1 or later — HTTP/1.0 does not support the persistent connections needed
          for SSE streaming)
        @param b message body, if any

        @return a hash representing the response to the client as follows; to accept a dedicated connection; make sure
        the \c "code" is 101 (ie \c "Switching Protocols") or the \c Content-Type headers is set to
        \c text/event-stream, and the \c "close" key is not @ref False "False":
        - \c "code": the HTTP return code (see @ref HttpServer::HttpCodes) (101 \c "Switching Protocols" to accept the
          dedicated connection, in which case the start() method will be called)
        - \c "body": the message body to return in the response
        - \c "hdr": (optional) set this key to a hash of extra header information to be returned with the response

        ServerSentEvent connections are identified by their HTTP connection ID as passed in \c "cx.id"
    */
    hash<HttpResponseInfo> handleRequest(hash<auto> cx, hash<auto> hdr, *data b) {
        #logDebug("SSE request: cx: %Y", cx);
        #logDebug("SSE request: hdr: %Y", hdr);
        return <HttpResponseInfo>{
            "code": 200,
            "hdr": SseResponseHeader,
        };
    }

    #! get list of socket connection ids
    /**
    */
    *list<string> getConnectionIds() {
        RWLock rwl_pin = rwl;
        rwl_pin.readLock();
        on_exit rwl_pin.readUnlock();
        return keys ch;
    }

    #! Removes a registered connection and runs connection-close hooks
    /** Called by async HTTP server teardown when the transport has detected that
        the peer closed the SSE stream.

        The connection-close hooks run with the cancellation of the calling thread deferred (see
        @ref Qore::defer_thread_cancel() "defer_thread_cancel()").

        @param cid the SSE connection ID
    */
    deregisterConnection(softstring cid) {
        # a cancelled thread gets no lock: without the deferral the connection would stay in the handler (qore#10106)
        defer_thread_cancel(sub () {
            deregisterConnectionDeferred(cid);
        });
    }

    #! Removes a connection for deregisterConnection(), with the cancellation of the thread deferred
    private:internal deregisterConnectionDeferred(string cid) {
        *ServerSentEventConnection conn;
        {
            RWLock rwl_pin = rwl;
            rwl_pin.writeLock();
            on_exit rwl_pin.writeUnlock();
            conn = removeConnectionLocked(cid);
        }
        if (!conn) {
            return;
        }

        try {
            conn.connectionClosed();
        } catch (hash<ExceptionInfo> ex) {
            logError("Exception closing ServerSentEvent connection %y: %s", cid, log_get_masked_exception_string(ex));
        }
        try {
            deregisterConnectionImpl(conn);
        } catch (hash<ExceptionInfo> ex) {
            logError("Exception deregistering ServerSentEvent connection %y: %s", cid,
                log_get_masked_exception_string(ex));
        }
        # the heartbeat message callback of the stream refers to the connection, and the stream can still be held by
        # the server (a multiplexed stream, until its client closes it): the callback is released here, so that the
        # connection is not kept alive by the stream of a connection that is no longer registered
        try {
            *HttpServerAsyncIo::AbstractSseConnection sse = conn.getAsyncSseConnection();
            if (sse) {
                sse.setHeartbeatMessageCallback();
            }
        } catch (hash<ExceptionInfo> ex) {
            logError("Exception releasing the heartbeat message callback of ServerSentEvent connection %y: %s", cid,
                log_get_masked_exception_string(ex));
        }
    }

    #! Legacy synchronous SSE handler entry point (no longer used)
    /** The HttpServer no longer uses synchronous dedicated handlers. SSE connections
        are managed by the async I/O controller via @ref setupAsyncSseConnection().

        @throw SSE-SYNC-NOT-SUPPORTED on every call

        @since ServerSentEventHandler 1.1 (throws; was synchronous in earlier versions)
    */
    bool startImpl(softstring lid, hash<auto> cx, hash<auto> hdr, Qore::Socket sock) {
        throw "SSE-SYNC-NOT-SUPPORTED", "synchronous SSE handling is no longer supported; "
            "use setupAsyncSseConnection() instead";
    }

    #! Sets up an async SSE connection for the given socket
    /** Creates the connection object, registers it, wires it to an HttpSseStreamPollOperation,
        and calls the registered/connectionRegisteredImpl hooks.

        The HTTP server does not call this method for a handler that gets the socket of its request (see
        @ref HttpServer::AbstractHttpRequestHandler::needsHandlerSocketView()), which gets no connection socket:
        it calls @ref setupAsyncSseConnectionForRequest() instead.

        @param sock the socket for the SSE connection
        @param cx call context hash; the HTTP server sets \c sse_max_buffer_size in it to the bound of the listener,
        which applies to the stream unless the handler sets its own (see @ref setSseMaxBufferSize())
        @param hdr incoming request headers
        @param cid connection ID (typically cx.id)

        @return the poll operation for the async I/O controller to manage

        @since ServerSentEventHandler 1.1
    */
    HttpServerAsyncIo::HttpSseStreamPollOperation setupAsyncSseConnection(Socket sock, hash<auto> cx,
            hash<auto> hdr, string cid) {
        logDebug("ServerSentEventHandler::setupAsyncSseConnection() cid: %y", cid);

        # Create the poll operation for the async I/O controller
        HttpServerAsyncIo::HttpSseStreamPollOperation poll_op(sock);
        poll_op.setHeartbeat(heartbeat * 1000, heartbeat_msg);
        # the bound is applied before the connection is registered, so that it applies to every event
        *int bound = sse_max_buffer_size ?? cx.sse_max_buffer_size;
        if (bound) {
            poll_op.setMaxBufferSize(bound);
        }
        poll_op.setWarningCallback(getSseWarningCallback(cid));

        # Create and register the connection
        ServerSentEventConnection conn = newConnection(sock, cx, hdr, cid);
        conn.setAsyncPollOp(poll_op);
        poll_op.setHeartbeatMessageCallback(makes_heartbeat_msg ? getHeartbeatMessageCallback(conn) : NOTHING);

        registerAndInvokeHooks(conn, cid, hdr);

        return poll_op;
    }

    #! Sets up the async SSE connection of an HTTP/1.x request whose handler gets the socket of its request
    /** The HTTP server calls this method instead of @ref setupAsyncSseConnection() for a handler that gets the socket
        of its request (see @ref HttpServer::AbstractHttpRequestHandler::needsHandlerSocketView()): the server makes
        the stream's poll operation from the connection's socket itself and keeps it, so that neither the handler,
        its connection object nor its event source gets the connection's socket.  The method applies the handler's
        heartbeat and buffer bound to the stream, creates the connection with the socket of the request (whose
        methods give the connection's information only) and registers it.

        The method is final, so that a subclass cannot change how the connection is set up; a handler customizes its
        connection with @ref getConnectionImpl() and @ref connectionRegisteredImpl() as with
        @ref setupAsyncSseConnection().

        @param sock the socket of the request, which the connection object gets
        @param cx call context hash; the HTTP server sets \c sse_max_buffer_size in it to the bound of the listener,
        which applies to the stream unless the handler sets its own (see @ref setSseMaxBufferSize())
        @param hdr incoming request headers
        @param cid connection ID (typically cx.id)
        @param sse_conn the stream, made by the server; it gives no poll operation
        (see @ref HttpServerAsyncIo::Http1SseConnection::getPollOperation())

        @since %ServerSentEventHandler 1.2
    */
    final nothing setupAsyncSseConnectionForRequest(Socket sock, hash<auto> cx, hash<auto> hdr, string cid,
            HttpServerAsyncIo::Http1SseConnection sse_conn) {
        logDebug("ServerSentEventHandler::setupAsyncSseConnectionForRequest() cid: %y", cid);

        sse_conn.setHeartbeat(heartbeat * 1000, heartbeat_msg);
        configureSseStream(sse_conn, cx, cid);

        ServerSentEventConnection conn = newConnection(sock, cx, hdr, cid);
        conn.setAsyncSseConnection(sse_conn);
        sse_conn.setHeartbeatMessageCallback(makes_heartbeat_msg ? getHeartbeatMessageCallback(conn) : NOTHING);

        registerAndInvokeHooks(conn, cid, hdr);
    }

    #! Sets up an async SSE connection on an HTTP/2 stream
    /** Creates the connection object, registers it, and wires it to an
        @ref HttpServerAsyncIo::Http2SseStream that writes DATA frames on the
        given stream.

        The caller is responsible for having already submitted the response
        headers via @ref Qore::Socket::submitHttp2StreamingResponseHeaders()
        before invoking this method (so that the SSE stream is open and
        headers don't get submitted twice).

        @param sock the socket the HTTP/2 session is running on
        @param cx call context hash; the HTTP server sets \c sse_max_buffer_size in it to the bound of the listener,
        which applies to the stream unless the handler sets its own (see @ref setSseMaxBufferSize())
        @param hdr incoming request headers
        @param cid connection ID (typically cx.id + stream ID)
        @param stream_id the HTTP/2 stream ID reserved for this SSE response
        @param wake_callback closure that wakes the async I/O controller after
            each event is written (so the nghttp2 session flushes promptly)

        @return the SSE stream adapter wired to the connection

        @since %ServerSentEventHandler 1.2
    */
    HttpServerAsyncIo::Http2SseStream setupAsyncSseConnectionHttp2(Socket sock, hash<auto> cx,
            hash<auto> hdr, string cid, int stream_id, *code<nothing()> wake_callback) {
        logDebug("ServerSentEventHandler::setupAsyncSseConnectionHttp2() cid: %y stream: %d",
            cid, stream_id);

        HttpServerAsyncIo::Http2SseStream sse_stream(sock, stream_id, wake_callback, True);
        sse_stream.setHeartbeat(heartbeat * 1000, heartbeat_msg);
        configureSseStream(sse_stream, cx, cid);

        ServerSentEventConnection conn = newConnection(sock, cx, hdr, cid);
        conn.setAsyncSseConnection(sse_stream);
        sse_stream.setHeartbeatMessageCallback(makes_heartbeat_msg ? getHeartbeatMessageCallback(conn) : NOTHING);

        registerAndInvokeHooks(conn, cid, hdr);

        return sse_stream;
    }

    #! Sets up an async SSE connection on an HTTP/3 stream
    /** Creates the connection object, registers it, and wires it to an
        @ref HttpServerAsyncIo::Http3SseStream that writes DATA on the given
        QUIC stream.

        The caller is responsible for having already submitted the response
        headers via @ref Qore::Socket::submitQuicResponseStreaming() before
        invoking this method.

        @param sock the socket the QUIC session is running on
        @param cx call context hash; the HTTP server sets \c sse_max_buffer_size in it to the bound of the listener,
        which applies to the stream unless the handler sets its own (see @ref setSseMaxBufferSize())
        @param hdr incoming request headers
        @param cid connection ID (typically cx.id + stream ID)
        @param session_id the QUIC session ID
        @param stream_id the HTTP/3 stream ID reserved for this SSE response
        @param wake_callback closure that wakes the async I/O controller after
            each event is written

        @return the SSE stream adapter wired to the connection

        @since %ServerSentEventHandler 1.2
    */
    HttpServerAsyncIo::Http3SseStream setupAsyncSseConnectionHttp3(Socket sock, hash<auto> cx,
            hash<auto> hdr, string cid, int session_id, int stream_id,
            *code<nothing()> wake_callback) {
        logDebug("ServerSentEventHandler::setupAsyncSseConnectionHttp3() cid: %y session: %d stream: %d",
            cid, session_id, stream_id);

        HttpServerAsyncIo::Http3SseStream sse_stream(sock, session_id, stream_id, wake_callback, True);
        sse_stream.setHeartbeat(heartbeat * 1000, heartbeat_msg);
        configureSseStream(sse_stream, cx, cid);

        ServerSentEventConnection conn = newConnection(sock, cx, hdr, cid);
        conn.setAsyncSseConnection(sse_stream);
        sse_stream.setHeartbeatMessageCallback(makes_heartbeat_msg ? getHeartbeatMessageCallback(conn) : NOTHING);

        registerAndInvokeHooks(conn, cid, hdr);

        return sse_stream;
    }

    #! Applies the handler's buffer bound and warning log to a multiplexed SSE stream
    private configureSseStream(HttpServerAsyncIo::AbstractSseConnection sse_stream, hash<auto> cx, string cid) {
        # the bound is applied before the connection is registered, so that it applies to every event
        *int bound = sse_max_buffer_size ?? cx.sse_max_buffer_size;
        if (bound) {
            sse_stream.setMaxBufferSize(bound);
        }
        sse_stream.setWarningCallback(getSseWarningCallback(cid));
    }

    #! Returns the callback that logs the warning of a stream whose client is dropped
    private code<nothing(string)> getSseWarningCallback(string cid) {
        return sub (string msg) {
            logWarn("SSE connection %y: %s", cid, msg);
        };
    }

    #! Registers a new connection and invokes replay/registered/registeredImpl hooks
    /** Internal helper shared by all three \c setupAsyncSseConnection*() variants.
    */
    private registerAndInvokeHooks(ServerSentEventConnection conn, string cid, hash<auto> hdr) {
        if (asyncapi_validator && asyncapi_channel && !conn.getAsyncApiValidator()) {
            conn.setAsyncApiValidator(asyncapi_validator, asyncapi_channel, asyncapi_perspective);
        }

        {
            RWLock rwl_pin = rwl;
            rwl_pin.writeLock();
            on_exit rwl_pin.writeUnlock();
            registerNewConnectionIntern(cid, conn);
        }

        if (http_get_field(hdr, "last-event-id").val()) {
            replayEventsSince(conn, http_get_field(hdr, "last-event-id"));
        }

        try {
            conn.registered();
        } catch (hash<ExceptionInfo> ex) {
            logError("Exception registering ServerSentEvent connection: %s", log_get_masked_exception_string(ex));
            # a cancelled thread gets no lock: without the deferral the connection would stay in the handler
            defer_thread_cancel(sub () {
                RWLock rwl_pin = rwl;
                rwl_pin.writeLock();
                on_exit rwl_pin.writeUnlock();
                removeConnectionLocked(cid);
            });
            rethrow;
        }
        connectionRegisteredImpl(conn);
    }

    #! Encode a message for sending
    /** @param msg the message to encode; the data is serialized with the handler's serialization, and a line break
        (CRLF, CR or LF) in a comment or in the serialized data starts another line of the field

        @return the message in the event stream format, terminated by the blank line that dispatches it; a message
        with no fields is an empty comment

        @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, which an event stream cannot
        carry, or the retry value is negative; see @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat"
    */
    string encodeMessage(hash<SseMessageInfo> msg) {
        string str = "";
        foreach hash<auto> i in (msg.pairIterator()) {
            switch (i.key) {
                case "data":
                    str += SseEventFormat::formatMultiLineField("data", serializer(i.value));
                    break;
                case "comment":
                    str += SseEventFormat::formatMultiLineField("", i.value);
                    break;
                case "retry":
                    str += SseEventFormat::formatRetry(i.value);
                    break;
                default:
                    # an ID given with no value is written as an empty ID, which resets the client's last event ID
                    str += SseEventFormat::formatLineField(i.key, i.value ?? "");
                    break;
            }
        }
        return (str.val() ? str : ":\n") + "\n";
    }

    #! JSON value serialization
    static string serializeJson(auto v) {
        return make_json(v);
    }

    #! Default value serialization
    static string serializeDefault(auto v) {
        string str;
        switch (v.typeCode()) {
            case NT_STRING:
                str = v;
                break;
            default:
                str = sprintf("%y", v);
        }
        str =~ s/\n/\\n/g;
        str =~ s/\r/\\r/g;
        return str;
    }

    #! Creates the connection object for a new SSE stream and checks its class
    private:internal ServerSentEventConnection newConnection(Socket sock, hash<auto> cx, hash<auto> hdr,
            string cid) {
        # subclasses override createConnectionIntern() as well
        ServerSentEventConnection rv = createConnectionIntern(sock, cx, hdr, cid);
        HttpServer::AbstractHttpSocketHandlerInterface::checkConnectionClass(self, rv, "SSE-HANDLER-ERROR");
        return rv;
    }

    #! Creates the connection object for a new SSE stream
    /** Internal seam called by all three \c setupAsyncSseConnection*() variants; the
        default implementation simply delegates to @ref getConnectionImpl().

        A handler that must produce a specific connection type for certain requests —
        one whose behavior the handler itself depends on, rather than one a subclass is
        free to replace — overrides this method instead of @ref getConnectionImpl(), so
        that a subclass customizing the documented factory hook cannot displace it.

        @param sock the socket for the SSE connection
        @param cx call context hash
        @param hdr incoming request headers
        @param cid connection ID

        @return the connection object to register
    */
    private ServerSentEventConnection createConnectionIntern(Socket sock, hash<auto> cx,
            hash<auto> hdr, string cid) {
        return getConnectionImpl(sock, cx, hdr, cid);
    }

    #! Called when a connection is established; the default implementation creates a ServerSentEventConnection object
    /** The class of the object can be of a restricted %Program only if the class of this handler is as well (see
        @ref HttpServer::AbstractHttpSocketHandlerInterface::checkConnectionClass()
        "AbstractHttpSocketHandlerInterface::checkConnectionClass()"): otherwise the stream is ended with
        \c SSE-HANDLER-ERROR.  A handler does not pass itself, \a sock, \a cx or \a hdr to code of a restricted
        %Program.
    */
    ServerSentEventConnection getConnectionImpl(Socket sock, hash<auto> cx, hash<auto> hdr, string cid) {
        return new ServerSentEventConnection(self, sock, cx, hdr, cid);
    }

    #! Called when the connection is registered; the default implementation does nothing
    connectionRegisteredImpl(ServerSentEventConnection conn) {
        # override in child classes
    }

    #! Called when the connection terminates; the default implementation does nothing
    deregisterConnectionImpl(ServerSentEventConnection conn) {
        # override in child classes
    }

    #! sends a message to all connected clients
    /** @param msg the data to send

        Messages are automatically encoded with @ref WebSocketUtil::ws_encode_message() before sending

        No exception is raised for the state of one connection: a client whose data would exceed its bound is
        dropped (see @ref setSseMaxBufferSize()), a connection whose stream has ended is deregistered, and the message
        is sent to the other connections.  An error in the message itself (\c SSE-EVENT-ERROR or an AsyncAPI
        validation error) is still raised.  The close hooks of a connection dropped here
        (@ref ServerSentEventConnection::connectionClosed() "connectionClosed()", @ref deregisterConnectionImpl())
        run on the calling thread.
    */
    sendAll(hash<SseMessageInfo> msg) {
        bool debug = isEnabledFor(LoggerLevel::DEBUG);
        list<ServerSentEventConnection> conns();
        list<string> ids();
        {
            RWLock rwl_pin = rwl;
            rwl_pin.readLock();
            on_exit rwl_pin.readUnlock();
            foreach hash<auto> h in (ch.pairIterator()) {
                if (debug) {
                    ids += h.key;
                }
                conns += h.value;
            }
        }

        # push the data on all connection channels, dropping any client whose outbound queue is over the limit; the
        # state of one connection never stops the send to the others
        foreach ServerSentEventConnection conn in (conns) {
            try {
                if (dropIfOverflowing(conn)) {
                    continue;
                }
                conn.send(msg);
            } catch (hash<ExceptionInfo> ex) {
                # an error in the message itself is raised for every connection; anything else that leaves the stream
                # closed is the state of this connection's stream
                if (MessageErrors{ex.err} || (ex.err != HttpServerAsyncIo::SseClientOverflowErr
                        && ex.err != "SSE-STREAM-LOCK-TIMEOUT"
                        && !AsyncSocketIo::AbstractStreamContext::isStreamEndError(ex) && isStreamOpenSafe(conn))) {
                    rethrow;
                }
                logDebug("SSE connection %y dropped from a send to all connections: %s", conn.cid,
                    log_get_masked_exception_summary(ex));
                # a stream that nothing has ended yet (its state could not be read) is stopped, so that its client
                # does not keep an open stream that gets no more events
                if (ex.err != HttpServerAsyncIo::SseClientOverflowErr && ex.err != "SSE-CLOSED") {
                    try {
                        conn.stop();
                    } catch (hash<ExceptionInfo> ex1) {
                        logError("error stopping SSE connection %y: %s", conn.cid,
                            log_get_masked_exception_string(ex1));
                    }
                }
                # deregistered by the end of its stream when the server reports it; a connection whose stream has no
                # such report is deregistered here (a connection already deregistered is ignored)
                deregisterConnection(conn.cid);
            }
        }
        if (debug) {
            logDebug("SSE sent to connections: %y", ids);
        }
    }

    #! Returns @ref True if the stream of the connection is open; @ref False if it is closed or its state cannot be read
    private static bool isStreamOpenSafe(ServerSentEventConnection conn) {
        try {
            return conn.isStreamOpen();
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
    }

    #! Drops a connection whose outbound queue has exceeded \c max_queue_size (a slow or non-reading client)
    /** Enforces the per-connection outbound backpressure limit: a client that does not read fast enough would
        otherwise grow the server's outbound queue without bound.  Returns @ref True if the connection was dropped
        (the caller must then skip sending to it).  The stream is aborted; the async I/O controller tears the
        connection down and deregisters it.

        @since %ServerSentEventHandler 1.2
    */
    private bool dropIfOverflowing(ServerSentEventConnection conn) {
        if (!max_queue_size || conn.getQueueSize() < max_queue_size) {
            return False;
        }
        logWarn("SSE connection %y outbound queue reached the limit (%d events); dropping the slow client to "
            "protect server memory", conn.cid, max_queue_size);
        try {
            # abort the stream (closes the client connection) and deregister it (removes it from the connection map
            # and runs the close hooks) so the slow client cannot continue to consume server memory
            conn.stop();
        } catch (hash<ExceptionInfo> ex) {
            logError("error stopping overflowing SSE connection %y: %s", conn.cid, log_get_masked_exception_string(ex));
        }
        # NOTE: must NOT be called while holding the connection lock (deregisterConnection() takes the write lock)
        deregisterConnection(conn.cid);
        return True;
    }

    #! sends a message to the given connection ID
    /** ServerSentEvent connections are identified by their HTTP connection ID as passed in
        @ref ServerSentEventHandler::ServerSentEventHandler::handleRequest() "ServerSentEventHandler::handleRequest()"
        in the \c "cx.id" argument when the connection is first established.

        Messages are automatically encoded with @ref WebSocketUtil::ws_encode_message() before sending

        @throw SERVERSENTEVENT-CONNECTION-ERROR the connection does not exist
        @throw SSE-CLIENT-OVERFLOW the message would take the data held for the client over its bound (see
        @ref setSseMaxBufferSize()); the message is not sent, and the client has been dropped and deregistered (its
        close hooks run on the calling thread)
    */
    sendOne(softstring id, hash<SseMessageInfo> msg) {
        ServerSentEventConnection conn;
        {
            RWLock rwl_pin = rwl;
            rwl_pin.readLock();
            on_exit rwl_pin.readUnlock();

            if (!exists ch{id})
                throw "SERVERSENTEVENT-CONNECTION-ERROR", sprintf("connection %y does not exist (valid "
                    "connections: %y)", id, keys ch);
            conn = ch{id};
        }
        #logDebug("sending data to connection: %y", id);
        # drop the client instead of sending if its outbound queue is over the limit (done outside the connection
        # lock because the drop path takes the write lock)
        if (dropIfOverflowing(conn)) {
            return;
        }
        conn.send(msg);
    }

    #! stop given connection ID
    stopOne(softstring id) {
        RWLock rwl_pin = rwl;
        rwl_pin.readLock();
        on_exit rwl_pin.readUnlock();

        if (!exists ch{id})
            throw "SERVERSENTEVENT-CONNECTION-ERROR", sprintf("connection %y does not exist (valid connections: %y)",
                id, keys ch);
        #logDebug("stopping connection: %y", id);
        ch{id}.stop();
    }

    #! Log to the logger
    logInfo(string fmt, ...) {
        logArgs(LoggerLevel::INFO, fmt, argv);
    }

    #! Log to the logger
    logError(string fmt, ...) {
        logArgs(LoggerLevel::ERROR, fmt, argv);
    }

    #! Log to the logger
    logWarn(string fmt, ...) {
        logArgs(LoggerLevel::WARN, fmt, argv);
    }

    #! Log to the logger
    logDebug(string fmt, ...) {
        logArgs(LoggerLevel::DEBUG, fmt, argv);
    }

    #! Returns the heartbeat message to send to the given connection
    /** A subclass can override this method to generate the heartbeat messages of a connection, ex: a JSON-RPC
        request in a \c data event, as the heartbeat of an MCP server.  It is called for each heartbeat of each
        connection on every transport (HTTP/1.x, HTTP/2 and HTTP/3), when the heartbeat interval (see
        @ref setHeartbeat()) has passed with no event sent, on a thread of the handler pool of the server, with no
        lock of the stream held; it can therefore use the connection.  Only one call runs at a time for a connection:
        if it does not return in time, or no handler thread is free, the message of the \c heartbeat_msg option is sent
        (see @ref HttpServerAsyncIo::AbstractSseConnection::setHeartbeatMessageCallback()).

        The message is sent as it is returned, in UTF-8 (a message in another encoding is converted): it is any text
        of an event stream, and is not required to be a comment as the \c heartbeat_msg option is, so that the
        subclass is responsible for returning a complete event (a message that does not end with an empty line joins
        the next event).  An empty string skips that heartbeat (nothing is sent, and no warning is logged), as in release
        2.2.1.  If the method raises an exception or returns text that cannot be converted to UTF-8, the heartbeat
        does not end the connection: a warning is logged and the message of the \c heartbeat_msg option (":hb\\n\\n"
        by default) is sent instead.

        @param conn the connection that the heartbeat is sent to
        @return the heartbeat message to send; the default implementation returns the message of the \c heartbeat_msg
        option

        @note the \c heartbeat_msg option is checked when the handler is created; a message that this method returns
        is not, as it was not in release 2.2.1, where this method was already the hook for the message
    */
    private string getHeartbeatMessage(ServerSentEventConnection conn) {
        return heartbeat_msg;
    }

    #! Returns the callback of a stream that calls getHeartbeatMessage() for a heartbeat of the given connection
    /** The callback holds the connection, which holds its stream, which holds the callback: a reference cycle that
        Qore's garbage collection does not release while something outside it holds the stream, as the server does
        with a multiplexed stream that has ended until its client closes it.  The cycle is broken, deterministically,
        by the release of the callback when the stream ends (see
        @ref HttpServerAsyncIo::AbstractSseConnection::setHeartbeatMessageCallback()) and when the connection is
        deregistered (see @ref deregisterConnection()); the test SseHeartbeatMessageOverride.qtest checks that the
        connection is destroyed after each way that a connection can end
    */
    private code<string()> getHeartbeatMessageCallback(ServerSentEventConnection conn) {
        return string sub () {
            return self.getHeartbeatMessage(conn);
        };
    }

    #! Called while holding the write lock to register the new connection
    private registerNewConnectionIntern(string cid, ServerSentEventConnection conn) {
        ch{cid} = conn;
    }

    #! Called when a connection is removed from the connection map
    private *ServerSentEventConnection removeConnectionLocked(string cid) {
        return remove ch{cid};
    }

    #! Resend all events since the given event
    private replayEventsSince(ServerSentEventConnection conn, auto id) {
        # override in child classes
    }

    #! Common constructor initialization
    private constructorInit(*hash<auto> opts) {
        try {
            makes_heartbeat_msg = !Class::getClass(self).findNormalMethod("getHeartbeatMessage").method.getClass()
                .isEqual(Class::forName("ServerSentEventHandler::ServerSentEventHandler"));
        } catch (hash<ExceptionInfo> ex) {
            # the method is called then
        }
        *string asyncapi_url;
        foreach hash<auto> h in (opts.pairIterator()) {
            switch (h.key) {
                case "heartbeat": {
                    if (!h.value.intp()) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y value %s cannot be converted "
                            "to an integer giving the number of seconds in the heartbeat interval", h.key,
                                DataProvider::AbstractDataProvider::getErrorValue(h.value));
                    }
                    setHeartbeat(h.value);
                    break;
                }
                case "heartbeat_msg": {
                    if (h.value.typeCode() != NT_STRING) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y has type %y; expecting "
                            "\"string\"", h.key, h.value.fullType());
                    }
                    # an event stream is always UTF-8: the message is converted here, so that one that cannot be
                    # converted is an error of the handler, not of each stream that sends it (qore#8793)
                    string hb_msg;
                    try {
                        hb_msg = h.value.encoding() == "UTF-8"
                            ? h.value
                            : convert_encoding(h.value, "UTF-8");
                    } catch (hash<ExceptionInfo> ex) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y value in encoding %y cannot "
                            "be converted to UTF-8, the encoding of an event stream: %s: %s", h.key,
                            h.value.encoding(), ex.err, ex.desc);
                    }
                    # the message is sent as it is between the events of the stream, so it must not be able to change
                    # them: one or more comment lines and the empty line that ends them; text without the empty line
                    # makes a comment of the first line of the next event, and a line that is not a comment is
                    # dispatched to the clients as an event with every heartbeat (qore#8793). A line ends with LF, CR
                    # or CRLF, the last of which is one line end
                    if (!(hb_msg =~ /\A(?::[^\r\n]*(?>\r\n|\r|\n))+(?>\r\n|\r|\n)\z/)) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y value %y is not one or more "
                            "event stream comment lines (lines that start with \":\") followed by an empty line that "
                            "ends the message, ex: \":hb\\n\\n\"", h.key, hb_msg);
                    }
                    heartbeat_msg = hb_msg;
                    break;
                }
                case "logger": {
                    if (!(h.value instanceof LoggerInterface)) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y has type %y; expecting "
                            "\"LoggerInterface\"", h.key, h.value.fullType());
                    }
                    logger = h.value;
                    break;
                }
                case "data": {
                    *code<string(auto)> c = DataSerializationSupport{h.value};
                    if (!c) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y has type %y; expecting "
                            "\"LoggerInterface\"", h.key, h.value.fullType());
                    }
                    serialization = h.value;
                    serializer = c;
                    break;
                }
                case "asyncapi": {
                    if (h.value.typeCode() != NT_STRING || !h.value.val()) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y has type %y and value %s; "
                            "expecting a non-empty string URL or file path", h.key, h.value.fullType(),
                                DataProvider::AbstractDataProvider::getErrorValue(h.value));
                    }
                    asyncapi_url = h.value;
                    break;
                }
                case "validator": {
                    if (!(h.value instanceof AsyncApi::AsyncApi3Schema)) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y has type %y; expecting "
                            "\"AsyncApi::AsyncApi3Schema\"", h.key, h.value.fullType());
                    }
                    asyncapi_validator = h.value;
                    break;
                }
                case "asyncapi_channel": {
                    if (h.value.typeCode() != NT_STRING || !h.value.val()) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y has type %y and value %s; "
                            "expecting a non-empty string channel name", h.key, h.value.fullType(),
                                DataProvider::AbstractDataProvider::getErrorValue(h.value));
                    }
                    asyncapi_channel = h.value;
                    break;
                }
                case "asyncapi_perspective": {
                    asyncapi_perspective = AsyncApi::AsyncApi3Schema::parsePerspective(h.value,
                        "SERVERSENTEVENTHANDLER-OPTION-ERROR", h.key);
                    break;
                }
                case "max_queue_size": {
                    if (!h.value.intp() || h.value.toInt() < 0) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y value %s is not a "
                            "non-negative integer giving the maximum per-connection outbound event queue size "
                            "(0 = unlimited)", h.key, DataProvider::AbstractDataProvider::getErrorValue(h.value));
                    }
                    max_queue_size = h.value.toInt();
                    break;
                }
                case "sse_max_buffer_size": {
                    if (!h.value.intp() || h.value.toInt() <= 0) {
                        throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %y value %s is not a positive "
                            "integer giving the bound in bytes of the data held for the client of each stream",
                            h.key, DataProvider::AbstractDataProvider::getErrorValue(h.value));
                    }
                    sse_max_buffer_size = h.value.toInt();
                    break;
                }
                default:
                    throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", sprintf("option %s is unknown; known options: %y",
                        DataProvider::AbstractDataProvider::getErrorName(h.key), Options);
            }
        }
        if (!asyncapi_validator && asyncapi_url) {
            asyncapi_validator = AsyncApi::AsyncApi3Loader::fromUrl(asyncapi_url);
        }
        if (asyncapi_validator && !asyncapi_channel) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", "option \"asyncapi_channel\" is required when "
                "\"asyncapi\" or \"validator\" is configured";
        }
        if (!asyncapi_validator && asyncapi_channel) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", "option \"asyncapi_channel\" requires \"asyncapi\" or "
                "\"validator\"";
        }
        if (!asyncapi_validator && exists asyncapi_perspective) {
            throw "SERVERSENTEVENTHANDLER-OPTION-ERROR", "option \"asyncapi_perspective\" requires \"asyncapi\" or "
                "\"validator\"";
        }
        if (!serializer) {
            serialization = DataSerializationSupport.firstKey();
            serializer = DataSerializationSupport.firstValue();
        }
    }

}

}
