# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http3ClientPollOperationImpl.qc HTTP/3 client poll operation implementation over QUIC

/* Http3ClientPollOperationImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main namespace
public namespace HttpClientIo {

#! HTTP/3 poll operation implementation over QUIC
/** This poll operation manages an HTTP/3 client connection lifecycle:

    1. Create a UDP socket and bind it locally
    2. Perform QUIC handshake (includes TLS 1.3)
    3. Set up HTTP/3 layer (control + QPACK streams)
    4. Submit multiple concurrent HTTP/3 requests
    5. Read QUIC packets and dispatch HTTP/3 responses by stream ID

    Unlike HTTP/2 which requires separate TCP connect + SSL upgrade + preface steps,
    QUIC handles all of this in a single handshake phase.

    The C++ base class (Http3ClientPollOperationBase) provides the SocketPollOperationBase
    fast path for the AsyncIoController, implementing the continuePoll() state machine
    entirely in C++.

    @par Response Delivery
    Responses are delivered via C++ completion actions (PromiseAction for
    request/response, ChannelAction for streaming) — no closures on the I/O thread.
*/
public class Http3ClientPollOperation inherits Http3ClientPollOperationBase, HttpClientPollOperation {
    public {
        #! Maximum STREAM_ID_BLOCKED retries before signaling capacity error
        const MaxStreamBlockedRetries = 14;

        #! Maximum STREAM_ID_BLOCKED retry backoff in milliseconds
        const MaxStreamBlockedBackoffMs = 128;
    }

    private {
        #! Target URL info (kept for submitRequest header generation)
        hash<auto> h3_url_info;

        #! Logger (kept for Qore-level logging)
        *LoggerInterface h3_logger;

        #! The listeners of the streams, which are called from the controller's worker pool when the I/O thread has
        #! moved data to the queue of their stream
        HttpClientStreamListeners stream_listeners;
    }

    private:internal {
        #! The test hook that submitRequest() and submitRequestWithChannel() call right before they submit a request
        #! to the QUIC session (see dbgSetBeforeQuicSubmitHook(); qore#9137): not readable by subclasses
        static *code<nothing(Http3ClientPollOperation)> dbg_before_quic_submit_hook;
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that submitRequest() and submitRequestWithChannel() call right before they submit a
    #! request to the QUIC session
    /** For tests (qore#9137): the hook is process-wide (it is called by every HTTP/3 client poll operation in the
        process), so only trusted code with process control can set it, and the method exists only in a debug build
        of the library

        @param hook the hook, called with the operation in the submitting thread after the connection and the
        operation were found ready and right before the request is submitted to the QUIC session (which the I/O
        thread of the connection runs), or @ref nothing to remove it; an exception that it raises is ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetBeforeQuicSubmitHook(*code<nothing(Http3ClientPollOperation)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the before-QUIC-submit hook of HTTP/3 client poll "
            "operations", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the before-QUIC-submit hook of HTTP/3 client poll operations from "
                "a context with restricted process control";
        }
        dbg_before_quic_submit_hook = hook;
    }
    #! @endcond
%endif

    #! Submits a request to the QUIC layer, waiting briefly for stream ID credit if needed
    /** QUIC stream limits are cumulative, not just active-stream based.  A fast
        sequential caller can consume the peer's advertised stream ID credit
        before the peer's MAX_STREAMS update is processed, especially on slower
        CI runners.  Treat STREAM_ID_BLOCKED as transient backpressure first;
        only surface capacity after a bounded condition-wait retry budget.
    */
    private int submitQuicRequestWithStreamCredit(Socket sock, string method, string path,
            hash<auto> req_headers, *data body, bool streaming, int max_streams) {
        # the raw socket sends the fields as given: the caller's credentials for a proxy are left out, as an HTTP/3
        # connection always goes to the server
        *list<string> proxy_only = select keys req_headers, HTTPClient::isProxyAuthorizationHeader($1);
        if (proxy_only) {
            req_headers -= proxy_only;
        }
        # RFC 9220: an extended CONNECT request waits for the server's SETTINGS, which say whether it may be sent
        if (streaming && req_headers{":protocol"}) {
            self.waitForExtendedConnectSettings();
        }
        int retries = 0;
        while (True) {
            try {
                # the I/O thread opens the stream while this thread waits for its ID: a cancelled thread would leave
                # without it, and nothing could cancel or release the stream.  The wait is one step of the I/O thread,
                # which a cancelled thread waits for as well (the cancel of the operation).  The cancellation is not
                # deferred for a restricted caller, whose stream can stay until the connection ends
                return defer_thread_cancel(int sub () {
                    return streaming
                        ? sock.submitQuicRequestStreaming(method, path, req_headers, suppress_wake: True)
                        : sock.submitQuicRequest(method, path, req_headers, body, suppress_wake: True);
                });
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "QUIC-ERROR" && ex.desc =~ /STREAM_ID_BLOCKED/
                        && retries < MaxStreamBlockedRetries) {
                    ++retries;
                    int backoff_val = 1 << (retries - 1);
                    if (backoff_val > MaxStreamBlockedBackoffMs) {
                        backoff_val = MaxStreamBlockedBackoffMs;
                    }
                    log(LoggerLevel::DEBUG,
                        "STREAM_ID_BLOCKED retry %d/%d (backoff %dms)",
                        retries, MaxStreamBlockedRetries, backoff_val);
                    self.waitStreamCapacity(backoff_val);
                    if (!self.isReady()) {
                        throw "HTTP3-STATE-ERROR",
                            sprintf("connection closed during STREAM_ID_BLOCKED "
                                "retry (state: %y)", self.getState());
                    }
                    continue;
                }
                if (ex.err == "QUIC-ERROR" && ex.desc =~ /STREAM_ID_BLOCKED/) {
                    int captured_active = self.getActiveStreamCount();
                    if (captured_active && (!max_streams || captured_active < max_streams)) {
                        self.setQuicStreamLimit(captured_active);
                    }
                    log(LoggerLevel::DEBUG,
                        "STREAM_ID_BLOCKED after %d retries - signaling "
                        "capacity error (active: %d, quic_limit: %d)",
                        MaxStreamBlockedRetries, captured_active,
                        self.getQuicStreamLimit());
                    throw "HTTP3-CAPACITY-ERROR",
                        sprintf("QUIC stream limit reached on connection"
                            " (active_streams: %d)", captured_active);
                }
                # a request refused because the QUIC connection is closed (by its idle timer, locally or by
                # the peer) was not sent: the connection is closed now, so that a retry finds a new one
                if (ex.err == "QUIC-HTTP3-ERROR" || ex.err == "QUIC-READ-ERROR"
                        || ex.err == "QUIC-RECV-ERROR" || ex.err == "HTTP3-IDLE-CLOSE"
                        || ex.err == "HTTP3-PEER-UNRESPONSIVE"
                        || ex.err == "HTTP3-STATELESS-RESET"
                        || ex.err == "HTTP3-LOCAL-CLOSE" || ex.err == "HTTP3-PEER-CLOSE") {
                    self.setSubmitError(ex.err, ex.desc, ex.arg.typeCode() == NT_HASH ? ex.arg.ssl_alert : NOTHING);
                }
                rethrow;
            }
        }
    }

    #! Creates the poll operation for a new QUIC connection
    /** @param url_info parsed URL info with host, port, scheme
        @param connect_timeout timeout for connection establishment
        @param logger optional logger for debug output
        @param ssl_verify_mode optional SSL certificate verification mode
        @param accept_all_certs if True, accept all server certificates
        @param client_cert optional client certificate for mutual TLS (mTLS)
        @param client_pk optional client private key for mutual TLS (mTLS)
        @param connection owning HTTP client connection
        @param ssl_ca_file optional file containing trusted CA certificates
        @param ssl_ca_path optional directory containing trusted CA certificates
        @param ssl_trust_store an in-memory trust store to verify the server with instead of the CA locations (since
            %HttpClientIo 1.0, qoretechnologies/qore#7248)
        @param address_family the address family to connect in; if not set, the host name is resolved in all
        families, and the connection attempts to its addresses race (RFC 8305; see
        @ref Qore::Http3ClientPollOperationBase::constructor() "Http3ClientPollOperationBase::constructor()")
        @param avoid_families address families to try last if the host name also resolves to an address in another
        family

        Nothing that can block runs while the operation is created: the UDP socket is created unbound, and the
        operation resolves the host name and binds the socket in the family of the remote address once it is
        submitted to the I/O controller, so a connection can also be created on an async I/O thread (see
        @ref Qore::Http3ClientPollOperationBase::constructor() "Http3ClientPollOperationBase::constructor()")
        @param ssl_pinned_cert the certificate pinned for the server (since %HttpClientIo 1.0, qore#8723): the
            connection accepts the server if and only if its leaf certificate is this certificate, without verifying
            the certificate chain and the host name; see
            @ref Qore::Socket::setSslPinnedCertificate(*SSLCertificate) "Socket::setSslPinnedCertificate()"
        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given; checked at run time, when the object is created (see
        @ref httpclientio_caller_domains)
    */

    #! Returns the socket of the connection
    /** The socket of a connection carries the requests of every caller of its connection manager: code that a sandbox
        restricts (@ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()") gets it as the
        connection gives it (see @ref HttpClientIo::HttpClientConnection::getSocket()
        "HttpClientConnection::getSocket()"): only for a connection of its own (qore#7544)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and the connection gives it no socket
    */
    Socket getSocket() {
        if (SandboxManager::isRestricted()) {
            *HttpClientConnection conn = connection_ref;
            if (!conn) {
                throw "PERMISSION-DENIED", "code that a sandbox restricts cannot take the socket of an HTTP client "
                    "poll operation that has no connection";
            }
            return conn.getSocket();
        }
        return Http3ClientPollOperationBase::getSocket();
    }

    #! Returns the socket of the connection for the code of this module (qore#7544)
    /** @param access the token of the module's code (not exported)

        @throw PERMISSION-DENIED \a access is not the module's token
    */
    final Socket getSocketFor(object access) {
        HttpClientIoSocketAccess::check(access);
        return Http3ClientPollOperationBase::getSocket();
    }

    constructor(hash<auto> url_info, timeout connect_timeout = DefaultConnectTimeout, *LoggerInterface logger,
            *int ssl_verify_mode, bool accept_all_certs = False,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk,
            HttpClientConnection connection, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store, *int address_family,
            *list<int> avoid_families, *SSLCertificate ssl_pinned_cert) :
            Http3ClientPollOperationBase(
                Http3ClientPollOperation::createAndConfigureSocket(url_info, ssl_verify_mode, accept_all_certs, client_cert,
                    client_pk, ssl_ca_file, ssl_ca_path, ssl_trust_store, ssl_pinned_cert),
                url_info.host,
                url_info.port,
                connection,
                address_family ?? AF_UNSPEC,
                connect_timeout,
                avoid_families) {
        h3_url_info = url_info;
        h3_logger = logger;
        stream_listeners = new HttpClientStreamListeners(logger);
        # Store connection in Qore data hash for DGC cycle detection
        setConnection(connection);
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http3ClientPollOperation objects cannot be copied";
    }

    #! Handles the AsyncIoController's onComplete callback and dispatches to
    #! the owning connection so \c HttpClientConnectionManager::handleConnectionResult()
    #! can remove closed/errored connections from the pool.
    /** Required to win Qore's method resolution over the C++ no-op from
        \c AbstractPollOperation::onComplete() inherited via
        \c Http3ClientPollOperationBase → \c SocketPollOperationBase →
        \c AbstractPollOperation.

        See \c Http1ClientPollOperation::onComplete() for the full rationale.
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            conn.handleCompletion(result);
        }
    }

    #! Registers a stream for onStreamData() notifications and registers
    #! a listener to be notified when data is dispatched
    /** @param stream_id the QUIC stream ID
        @param listener an object with a notifyIo() method; see
        @ref HttpClientConnectionView::registerStreamListener()
    */
    registerStreamNotifyAndListener(int stream_id, object listener) {
        # Register in C++ for data_ready_streams signaling
        registerStreamNotify(stream_id);
        stream_listeners.set(stream_id.toString(), listener);
    }

    #! Called on a worker thread when stream data has been dispatched
    /** Dispatched by the async I/O controller after the C++ dispatch signals
        data_ready_streams. Wakes the handler for the given stream.
        @param stream_key stream identifier (string representation of stream_id)
    */
    nothing onStreamData(string stream_key) {
        stream_listeners.notify(stream_key);
    }

    #! Removes the listener of a stream that the caller is done with
    /** @param stream_id the ID of the stream

        @since HttpClientIo 1.23
    */
    removeStreamListener(int stream_id) {
        stream_listeners.drop(stream_id.toString());
    }

    #! Raises the error of a connection that closed after a request was sent on it, before the request's stream was
    #! registered (qore#7011)
    /** The I/O thread found the close of the connection (the server's \c CONNECTION_CLOSE, the idle timer) between
        the submission of the request to the QUIC session and its registration: the request was sent, and it ends with
        the error of the connection's close, as a request whose stream was registered before the close does
        (\c HTTP3-PEER-CLOSE, etc), and as the registration of Http3ClientPollOperationBase's own submissions does.
        Without a recorded error, \c HTTP3-CONNECTION-CLOSED is raised.
    */
    private throwClosedDuringSubmission() {
        *hash<auto> err = self.getError();
        if (err.err) {
            throw err.err, err.desc, err.arg;
        }
        throw "HTTP3-CONNECTION-CLOSED", sprintf("the connection closed while the request was submitted (state: %y)",
            self.getState());
    }

    #! Submits a new HTTP/3 request on this connection
    /** @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers request headers
        @param body request body (optional)
        @param promise Promise to resolve with the response (pure C++ dispatch on I/O thread)
        @param max_streams maximum concurrent streams allowed on this connection
        @param streaming if True, submit without END_STREAM (for bidirectional streaming);
        the caller sends body data incrementally via sendStreamData()
        @param sent if given, set to @ref True once the request has been submitted to the QUIC session (before stream
        registration), or @ref False if submission fails before the request is sent (qore#9379)

        @return the stream ID assigned to this request

        @throw HTTP3-STATE-ERROR if the connection is not ready for requests
        @throw HTTP3-PEER-CLOSE (or another error of the connection's close) the connection closed after the request
        was sent, before its stream was registered
        @throw HTTP3-CAPACITY-ERROR if the connection is at capacity
    */
    int submitRequest(string method, string path, *hash<auto> headers, *data body,
            Promise promise, int max_streams, bool streaming = False, *reference<bool> sent) {
        sent = False;
        if (!self.isReady()) {
            throw "HTTP3-STATE-ERROR", sprintf("cannot submit request in state: %y", self.getState());
        }

        # Filter pseudo-headers — C++ layer handles them
        hash<auto> req_headers = {};
        if (headers) {
            foreach string key in (keys headers) {
                if (key[0] != ":") {
                    req_headers{key} = headers{key};
                }
            }
        }
        if (!req_headers.host) {
            # an IPv6 address literal is given in brackets (RFC 9114 section 4.3.1; qore#8645)
            req_headers.host = h3_url_info.port == 443
                ? format_url_host(h3_url_info.host)
                : sprintf("%s:%d", format_url_host(h3_url_info.host), h3_url_info.port);
        }

        # Phase 1: advisory capacity check (C++ acquires stream_lock internally)
        self.checkCapacity(max_streams);

        # Phase 2: submit to QUIC layer with STREAM_ID_BLOCKED retry.
        #
        # IMPORTANT: sock.submitQuicRequest() blocks through the async I/O
        # controller.  Holding stream_lock while waiting for controller-backed
        # submission would risk a lock-order inversion with handleReading(), so
        # submitQuicRequest() is intentionally called outside stream_lock.
        self.beginSubmit();

        Socket sock = Http3ClientPollOperationBase::getSocket();
        int stream_id;
        try {
            # test hook (a debug build of the library only; see dbgSetBeforeQuicSubmitHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_quic_submit_hook) {
                try { dbg_before_quic_submit_hook(self); } catch () {}
            }
            # see http_client_is_submit_refused()
            sent = True;
            stream_id = submitQuicRequestWithStreamCredit(sock, method, path,
                req_headers, body, streaming, max_streams);
        } catch (hash<ExceptionInfo> ex) {
            # Ensure submits_in_progress is decremented on all failure paths
            self.endSubmitFail();
            if (http_client_is_submit_refused(ex, self.getError())) {
                sent = False;
            }
            rethrow;
        }
        if (stream_id < 0) {
            # not known if the session has the request
            self.endSubmitFail();
            throw "HTTP3-STATE-ERROR", sprintf("request submission did not open a stream (stream_id=%d, state=%y)",
                stream_id, self.getState());
        }

        # Mark this stream_id as awaiting registration
        self.endSubmitOk(stream_id);

        # Phase 3: register Promise (C++ creates PromiseAction internally)
        *hash<auto> reg_result = self.registerStreamWithPromise(stream_id, promise);
        if (reg_result.need_cancel) {
            dropUnreadStream(stream_id);
            throwClosedDuringSubmission();
        }

        return stream_id;
    }

    #! Submits a new HTTP/3 request with Promise + EventNotifier for poll-based delivery
    /** Like submitRequest() but uses registerStreamWithPromiseAndNotifier() so that
        the I/O thread signals @a notifier when the response arrives, allowing the
        caller's continuePoll() to call Future::get() non-blockingly.

        @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers request headers
        @param body request body (optional)
        @param promise Promise to resolve with the response
        @param notifier EventNotifier to signal after the Promise is resolved
        @param max_streams maximum concurrent streams allowed on this connection
        @param sent if given, set to @ref True once the request has been submitted to the QUIC session (before stream
        registration), or @ref False if submission fails before the request is sent (qore#9379)

        @return the stream ID assigned to this request

        @throw HTTP3-STATE-ERROR if the connection is not ready for requests
        @throw HTTP3-PEER-CLOSE (or another error of the connection's close) the connection closed after the request
        was sent, before its stream was registered
        @throw HTTP3-CAPACITY-ERROR if the connection is at capacity
    */
    int submitRequestWithNotifier(string method, string path, *hash<auto> headers, *data body,
            Promise promise, EventNotifier notifier, int max_streams, *reference<bool> sent) {
        sent = False;
        if (!self.isReady()) {
            throw "HTTP3-STATE-ERROR", sprintf("cannot submit request in state: %y", self.getState());
        }

        # Filter pseudo-headers — C++ layer handles them
        hash<auto> req_headers = {};
        if (headers) {
            foreach string key in (keys headers) {
                if (key[0] != ":") {
                    req_headers{key} = headers{key};
                }
            }
        }
        if (!req_headers.host) {
            # an IPv6 address literal is given in brackets (RFC 9114 section 4.3.1; qore#8645)
            req_headers.host = h3_url_info.port == 443
                ? format_url_host(h3_url_info.host)
                : sprintf("%s:%d", format_url_host(h3_url_info.host), h3_url_info.port);
        }

        self.checkCapacity(max_streams);
        self.beginSubmit();

        Socket sock = Http3ClientPollOperationBase::getSocket();
        int stream_id;
        try {
            # see http_client_is_submit_refused()
            sent = True;
            stream_id = submitQuicRequestWithStreamCredit(sock, method, path,
                req_headers, body, False, max_streams);
        } catch (hash<ExceptionInfo> ex) {
            # Ensure submits_in_progress is decremented on all failure paths
            self.endSubmitFail();
            if (http_client_is_submit_refused(ex, self.getError())) {
                sent = False;
            }
            rethrow;
        }
        if (stream_id < 0) {
            # not known if the session has the request
            self.endSubmitFail();
            throw "HTTP3-STATE-ERROR", sprintf("request submission did not open a stream (stream_id=%d, state=%y)",
                stream_id, self.getState());
        }

        self.endSubmitOk(stream_id);

        # Phase 3: register CompositeAction (PromiseAction + EventNotifierAction)
        *hash<auto> reg_result = self.registerStreamWithPromiseAndNotifier(stream_id, promise, notifier);
        if (reg_result.need_cancel) {
            dropUnreadStream(stream_id);
            throwClosedDuringSubmission();
        }

        return stream_id;
    }

    #! Submits a streaming request with Channel-based response delivery
    /** @param method HTTP method
        @param path request path
        @param headers request headers
        @param body request body (optional)
        @param channel Channel for response chunks
        @param max_streams maximum concurrent streams
        @param streaming if True, bidirectional streaming mode
        @param notifier optional EventNotifier signaled after channel updates
        @return the stream ID
        @param sse_install_eligible permits installing the SSE parser for a qualifying response
        @param sent if given, set to @ref True once the request has been submitted to the QUIC session (before stream
        registration), or @ref False if submission fails before the request is sent (qore#9379)

        @throw HTTP3-STATE-ERROR the connection is not ready or the request did not open a stream
    */
    int submitRequestWithChannel(string method, string path, *hash<auto> headers, *data body,
            Channel channel, int max_streams, bool streaming = False,
            *EventNotifier notifier, bool sse_install_eligible = False, *reference<bool> sent) {
        sent = False;
        if (!self.isReady()) {
            throw "HTTP3-STATE-ERROR", sprintf("cannot submit request in state: %y", self.getState());
        }

        # Filter pseudo-headers (keep :protocol for RFC 9220 extended CONNECT)
        hash<auto> req_headers = {};
        *string protocol;
        if (headers) {
            foreach string key in (keys headers) {
                if (key == ":protocol") {
                    protocol = headers{key};
                } else if (key[0] != ":") {
                    req_headers{key} = headers{key};
                }
            }
        }
        if (!req_headers.host) {
            # an IPv6 address literal is given in brackets (RFC 9114 section 4.3.1; qore#8645)
            req_headers.host = h3_url_info.port == 443
                ? format_url_host(h3_url_info.host)
                : sprintf("%s:%d", format_url_host(h3_url_info.host), h3_url_info.port);
        }

        # Pass :protocol through for RFC 9220 extended CONNECT
        if (protocol) {
            req_headers.":protocol" = protocol;
        }

        self.checkCapacity(max_streams);
        self.beginSubmit();

        Socket sock = Http3ClientPollOperationBase::getSocket();
        int stream_id;
        try {
            # test hook (a debug build of the library only; see dbgSetBeforeQuicSubmitHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_quic_submit_hook) {
                try { dbg_before_quic_submit_hook(self); } catch () {}
            }
            # see http_client_is_submit_refused()
            sent = True;
            stream_id = submitQuicRequestWithStreamCredit(sock, method, path,
                req_headers, body, streaming, max_streams);
        } catch (hash<ExceptionInfo> ex) {
            # Ensure submits_in_progress is decremented on all failure paths
            self.endSubmitFail();
            if (http_client_is_submit_refused(ex, self.getError())) {
                sent = False;
            }
            rethrow;
        }
        if (stream_id < 0) {
            # not known if the session has the request
            self.endSubmitFail();
            throw "HTTP3-STATE-ERROR", sprintf("request submission did not open a stream (stream_id=%d, state=%y)",
                stream_id, self.getState());
        }

        self.endSubmitOk(stream_id);

        # Register Channel as the completion action
        *hash<auto> reg_result = self.registerStreamWithChannel(stream_id, channel, notifier,
            sse_install_eligible);
        if (reg_result.need_cancel) {
            dropUnreadStream(stream_id);
            throwClosedDuringSubmission();
        }

        return stream_id;
    }

    #! Submits an SSE request with Queue-based parsed event delivery
    /** Like submitRequestWithChannel() but registers an SseAction that parses SSE
        events on the I/O thread and pushes parsed SseMessageInfo hashes to a Queue.

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param queue Queue for parsed SSE event delivery
        @param max_streams maximum concurrent streams
        @param notifier optional EventNotifier signaled after queue updates
        @param sent if given, set to @ref True once the request has been submitted to the QUIC session (before stream
        registration), or @ref False if submission fails before the request is sent (qore#9379)
        @param max_event_size the maximum size of an event in bytes; <= 0 means 128 MiB (qore#10305)

        @return the stream ID

        @throw HTTP3-STATE-ERROR the connection is not ready or the request did not open a stream
    */
    int submitRequestWithQueue(string method, string path, *hash<auto> headers, *data body,
            Queue queue, int max_streams, *EventNotifier notifier, *reference<bool> sent,
            int max_event_size = 0) {
        sent = False;
        if (!self.isReady()) {
            throw "HTTP3-STATE-ERROR", sprintf("cannot submit request in state: %y", self.getState());
        }

        # Filter pseudo-headers (keep :protocol for RFC 9220 extended CONNECT)
        hash<auto> req_headers = {};
        *string protocol;
        if (headers) {
            foreach string key in (keys headers) {
                if (key == ":protocol") {
                    protocol = headers{key};
                } else if (key[0] != ":") {
                    req_headers{key} = headers{key};
                }
            }
        }
        if (!req_headers.host) {
            # an IPv6 address literal is given in brackets (RFC 9114 section 4.3.1; qore#8645)
            req_headers.host = h3_url_info.port == 443
                ? format_url_host(h3_url_info.host)
                : sprintf("%s:%d", format_url_host(h3_url_info.host), h3_url_info.port);
        }

        # Pass :protocol through for RFC 9220 extended CONNECT
        if (protocol) {
            req_headers.":protocol" = protocol;
        }

        self.checkCapacity(max_streams);
        self.beginSubmit();

        Socket sock = Http3ClientPollOperationBase::getSocket();
        int stream_id;
        try {
            # see http_client_is_submit_refused()
            sent = True;
            stream_id = submitQuicRequestWithStreamCredit(sock, method, path,
                req_headers, body, False, max_streams);
        } catch (hash<ExceptionInfo> ex) {
            # Ensure submits_in_progress is decremented on all failure paths
            self.endSubmitFail();
            if (http_client_is_submit_refused(ex, self.getError())) {
                sent = False;
            }
            rethrow;
        }
        if (stream_id < 0) {
            # not known if the session has the request
            self.endSubmitFail();
            throw "HTTP3-STATE-ERROR", sprintf("request submission did not open a stream (stream_id=%d, state=%y)",
                stream_id, self.getState());
        }

        self.endSubmitOk(stream_id);

        # Register Queue as the SSE completion action
        *hash<auto> reg_result = self.registerStreamWithQueue(stream_id, queue, notifier, max_event_size);
        if (reg_result.need_cancel) {
            dropUnreadStream(stream_id);
            throwClosedDuringSubmission();
        }

        # Buffered responses that arrived during the submit-to-registration
        # window are replayed through SseAction by registerStreamWithQueue().

        return stream_id;
    }

    #! Sends data on a streaming HTTP/3 request
    /** @param stream_id the stream ID to send data on
        @param data the data to send (can be NOTHING to send END_STREAM only)
        @param end_stream if True, signals end of stream

        @return 0 on success, 1 if buffer full (backpressure), -1 on error

        @throw HTTP3-CONNECTION-CLOSED if the connection is closed: its QUIC session ended, whether or not the I/O
        thread has recorded the end yet, or the connection was closed
        @throw HTTP3-STATE-ERROR if the connection is not ready yet
    */
    int sendStreamData(int stream_id, *data data, bool end_stream = False) {
        if (!self.isReady()) {
            # a session that ended is reported as a closed connection also once the I/O thread has recorded its end
            # and closed the operation, as it is before (by the check of the session below): a send that waited for
            # the stream's send buffer and was woken by the end of the session raised either error, depending on
            # whether the I/O thread had run in between
            if (self.isClosed()) {
                throw "HTTP3-CONNECTION-CLOSED", "QUIC connection is closed", self.getError();
            }
            throw "HTTP3-STATE-ERROR", sprintf("cannot send data in state: %y", self.getState());
        }

        Socket sock = Http3ClientPollOperationBase::getSocket();
        # Check if the underlying QUIC session is dead (CONNECTION_CLOSE received,
        # idle timeout, or draining period) before attempting to send
        if (sock.isQuicSessionClosed()) {
            throw "HTTP3-CONNECTION-CLOSED", "QUIC connection is closed", self.getError();
        }

        log(LoggerLevel::DEBUG, "sending %d bytes on stream %d (end_stream=%y)",
            data ? data.size() : 0, stream_id, end_stream);

        try {
            return sock.sendQuicClientStreamData(stream_id, data, end_stream);
        } catch (hash<ExceptionInfo> ex) {
            if ((ex.err == "QUIC-ERROR" && ex.desc == "no active QUIC session on this socket")
                    || ex.err == "SOCKET-CLOSED") {
                throw "HTTP3-CONNECTION-CLOSED", "QUIC connection is closed", self.getError();
            }
            rethrow;
        }
    }

    #! Cancels a pending request
    /** The stream is reset also if the calling thread is cancelled or a sandbox limit of its code is over
    */
    cancelRequest(int stream_id) {
        *hash<ExceptionInfo> err;
        # True until the stream is known to have ended
        bool open = True;
        {
            # also if the end of the request raises an exception here: the stream is not found a second time
            on_exit if (open) {
                err = resetStream(stream_id);
            }
            # cancelStream notifies the action with executeError (pure C++)
            open = self.cancelStream(stream_id);
        }
        if (!open) {
            log(LoggerLevel::DEBUG, "cancel ignored: stream %d not found (already completed)",
                stream_id);
            return;
        }
        if (err) {
            log(LoggerLevel::DEBUG, "cancel stream %d failed: %s", stream_id, log_get_masked_exception_summary(err));
        }
        log(LoggerLevel::DEBUG, "cancelled request: stream_id=%d", stream_id);
    }

    #! Resets and releases a stream that no caller gets, as the operation no longer reads its connection
    private:internal dropUnreadStream(int stream_id) {
        *hash<ExceptionInfo> err = resetStream(stream_id);
        if (self.getSessionId()) {
            self.releaseStream(stream_id);
        }
        if (err) {
            try {
                log(LoggerLevel::DEBUG, "cancel stream %d failed: %s", stream_id,
                    log_get_masked_exception_summary(err));
            } catch (hash<ExceptionInfo> ex) {
                # the caller raises the error of the connection, which an exception of a logger must not replace
            }
        }
    }

    #! Resets a stream; returns the exception if that fails
    /** The I/O thread takes the reset, and the call waits for it: a wait that a cancellation or a sandbox limit ended
        would take the reset back, and the server would never learn that the stream has ended.  Both are deferred; the
        wait does not depend on the server.  In the step of a poll operation the call does not wait.  Only the reset is
        made here, no log call: nothing could stop the code of a logger meanwhile.
    */
    private:internal *hash<ExceptionInfo> resetStream(int stream_id) {
        *hash<ExceptionInfo> err;
        defer_thread_cancel(sub () {
            try {
                int sid = self.getSessionId();
                if (sid) {
                    # also releases the records of the stream's resets (qore#9829); the datagrams that arrived before
                    # can be read until the caller releases the stream
                    Http3ClientPollOperationBase::getSocket().cancelQuicStream(sid, stream_id);
                }
            } catch (hash<ExceptionInfo> ex) {
                err = ex;
            }
        });
        return err;
    }

    #! Requests a QUIC connection migration to a new network path
    /** The I/O thread runs the migration in its next read cycle; wake the socket on the controller and wait for the
        result with @ref Qore::Http3ClientPollOperationBase::waitForMigration() "waitForMigration()"; see
        @ref Http3ClientConnection::migrate()

        @return the ID of the request

        @throw HTTP3-STATE-ERROR the connection is not ready yet
        @throw HTTP3-CONNECTION-CLOSED the connection is closed (its QUIC session ended, whether or not the I/O thread
        has recorded the end yet)

    */
    int migrate() {
        if (!self.isReady()) {
            # a closed operation is reported as closed, as requestMigration() reports a session that ended
            if (self.isClosed()) {
                throw "HTTP3-CONNECTION-CLOSED", "QUIC connection is closed", self.getError();
            }
            throw "HTTP3-STATE-ERROR", sprintf("cannot migrate in state: %y", self.getState());
        }

        log(LoggerLevel::DEBUG, "requesting QUIC connection migration");
        return self.requestMigration();
    }

    #! Internal: creates and configures the UDP socket of a QUIC connection
    /** Called from the constructor initializer list before the C++ base constructor.  The socket is not bound: the
        operation binds it once the remote address is resolved (see the constructor).
    */
    private static Socket createAndConfigureSocket(hash<auto> url_info, *int ssl_verify_mode, bool accept_all_certs,
            *SSLCertificate client_cert, *SSLPrivateKey client_pk, *string ssl_ca_file, *string ssl_ca_path,
            *SSLTrustStore ssl_trust_store, *SSLCertificate ssl_pinned_cert) {
        # the caller check of the operation, which this method runs first (qore#6981)
        HttpClientCallerExemption::check(ssl_ca_file, ssl_ca_path);
        Socket sock = http_client_tls_socket(url_info, client_cert, client_pk);

        # Apply SSL verification settings before connect
        if (accept_all_certs) {
            sock.setSslVerifyMode(SSL_VERIFY_NONE);
        } else if (exists ssl_verify_mode) {
            sock.setSslVerifyMode(ssl_verify_mode);
        }

        if (ssl_ca_file || ssl_ca_path) {
            sock.setSslCaLocations(ssl_ca_file, ssl_ca_path);
        }

        # an in-memory trust store, which takes precedence over the CA locations (qoretechnologies/qore#7248)
        if (ssl_trust_store) {
            sock.setSslTrustStore(ssl_trust_store);
        }

        # the certificate pinned for the server, which the QUIC handshake checks instead of the certificate chain and
        # the host name (qore#8723)
        if (ssl_pinned_cert) {
            sock.setSslPinnedCertificate(ssl_pinned_cert);
        }

        return sock;
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (h3_logger) {
            call_function_args(\h3_logger.log(), (level, "Http3ClientPollOperation: " + fmt) + argv);
        }
    }
}

} # namespace HttpClientIo
