# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ServerSentEventClientIo.qc SSE client using RestClientIo for async I/O

/*  ServerSentEventClientIo.qc Copyright 2026 Qore Technologies, s.r.o.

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


#! the ServerSentEventClient namespace contains all the definitions in the ServerSentEventClient module
public namespace ServerSentEventClient {

#! SSE client using asynchronous I/O across HTTP/1.x, HTTP/2, and HTTP/3
/** This class provides the same Observable-based API as @ref ServerSentEventClient; the event stream is opened with
    @ref restclientiointro "RestClientIo", which validates the response and decodes any
    content encoding.

    @par Example:
    @code{.py}
%requires DataProvider
class EventPrinter inherits DataProvider::Observer {
    update(string event_type, hash<auto> payload) {
        if (event_type == EVENT_SSE_DATA) {
            printf("SSE event: %y\n", payload);
        }
    }
}

ServerSentEventClientIo sse({
    "url": "https://example.com/events",
});
sse.registerObserver(new EventPrinter());
sse.connect();
# ... wait for events ...
sse.disconnect();
    @endcode

    @par Events
    - @ref EVENT_SSE_CONNECTED "EVENT_SSE_CONNECTED": raised when the event stream has been opened, also after a reconnect
    - @ref EVENT_SSE_DATA "EVENT_SSE_DATA": raised for each event received; the data is deserialized according to the serialization
      option
    - @ref EVENT_SSE_CLOSED "EVENT_SSE_CLOSED": raised when the event stream ends, including when it is stopped with
      @ref ServerSentEventClient::ServerSentEventClientIo::disconnect() "disconnect()"

    @note The event loop runs in a background thread.  Event callbacks are invoked from
    that thread.  This class is thread-safe for connect/disconnect/reconnect calls; the event thread holds the
    object only by a weak reference, so dropping its last reference destroys it, and its destructor stops the thread.
*/
#! The stop and reconnect flags of a client's run and the state of its event thread, which the event thread shares
/** Each connect() makes a run with a state of its own, so that the close request of a run stops only that run, also
    when the host makes it after the run has ended and a new run has been started (qore#8815)
*/
class SseIoRunState {
    public {
        bool stop = False;
        bool do_reconnect = False;

        #! The reader of the run's open event stream; the close request cancels it
        *HttpClientStreamingIo::SseStreamReader reader;

        #! The cancellation scope of an open of the run's event stream in progress; the close request cancels it
        *CancellationScope scope;

        #! True from just before the event thread is started until it terminates
        /** Set by ServerSentEventClientIo::connect() before the thread is started and cleared by the thread itself
            when it terminates, so a thread that terminates before the call that started it returns cannot leave a
            stale record.  Kept here, with the client's lock, so that the thread clears it also while the client is
            destroyed, when it cannot call the client (a method call on an object whose destructor runs in another
            thread is refused): the destructor waits for it (qore#7509).  The thread clears it once it has released
            the client, so that the reference of the caller of a disconnect() that waited for the thread can be the
            last one (qore#9683)
        */
        bool thread_active = False;

        #! True once the event thread has decided to terminate: it opens no stream again
        bool ending = False;

        #! The TID of the event thread; set and cleared by the event thread itself
        /** Kept until the thread has released the client: the client's destructor can run in the event thread, which
            must not wait for itself
        */
        *int tid;
    }

    #! The close request of the run: stops its event thread and ends an open of its event stream in progress at once;
    #! must be called with the client's lock held
    signalUnlocked() {
        stop = True;
        if (reader) {
            reader.cancel();
        }
        if (scope) {
            # CancellationScope::cancel() returns False (never throws) for an already-released scope
            scope.cancel("the client was closed by its host");
        }
    }
}

#! What the event thread of a client holds: the client only by a weak reference, and the objects it waits on
class SseIoThreadRef {
    public {
        #! the client (a weak reference)
        auto client;
        Mutex m;
        Condition stop_cond;
        SseIoRunState state;
        #! the run of the producer close contract that the thread belongs to (qore#8815)
        ProducerClose::ProducerCloseRun run;
        #! True until the thread runs, or could not be started (see claim())
        bool pending = True;
    }

    constructor(ServerSentEventClientIo client, Mutex m, Condition stop_cond, SseIoRunState state,
            ProducerClose::ProducerCloseRun run) {
        self.client := client;
        self.m = m;
        self.stop_cond = stop_cond;
        self.state = state;
        self.run = run;
    }

    #! Ends the thread's records if it never ran
    /** The \c start_thread code of the client's user can return without running the thread's code, now or later, or the
        thread that is to run it can end before it does; the code is then released, and this object with it, so that
        disconnect() does not wait for the thread forever (qore#9683)
    */
    destructor() {
        defer_thread_cancel(sub () {
            if (!claim()) {
                return;
            }
            on_exit {
                run.finish();
                run.threadNotStarted();
            }
            ServerSentEventClientIo::eventThreadNotRun(self);
        });
    }

    #! Returns True to the first caller only: the thread, or the code that ends the records of a thread that does not run
    bool claim() {
        bool rv = False;
        defer_thread_cancel(sub () {
            AutoLock al(m);
            rv = pending;
            pending = False;
        });
        return rv;
    }

    #! Returns the client
    /** @throw OBJECT-ALREADY-DELETED the client has been destroyed: the weak reference has no value then, which could not
        be assigned to a variable of the client's type (qore#9683)
    */
    ServerSentEventClientIo getClient() {
        *ServerSentEventClientIo rv = client;
        if (!rv) {
            throw "OBJECT-ALREADY-DELETED", "the server-sent event client has been destroyed";
        }
        return rv;
    }
}

public class ServerSentEventClientIo inherits Logger::LoggerWrapper, ConnectionProvider::OptionHelper,
        DataProvider::DelayedObservable {

    private:internal {
        #! The closure that closes the REST client, taken when the client was created (qore#9608)
        /** The destructor closes the REST client with it: the destructor runs as the code that releases the client,
            which can be the code of another %Program than the code that created it (the host that releases a client
            that a sandbox created), for which @ref RestClientIo::RestClientIo::close() "RestClientIo::close()" would
            be refused.  Not set if the code that created the client may not close the REST client: one that a
            connection of another %Program created for it, whose connection manager is that %Program's (see
            @ref HttpClientIo::HttpClientCreatorProof "HttpClientCreatorProof"); that manager is closed when the REST
            client is released
        */
        *code<nothing()> rest_closer;

        #! The identity of the object that the constructor created (qore#9608)
        /** The destructor disconnects the client and closes its REST client only for this object: a copy has the
            members of the original, also this one, but another identity, so
            the destructor of a copy never disconnects the original or closes its REST
            client
        */
        *string holder_id;

        #! The identity of the object whose connect() started the current run (qore#9608)
        /** The destructor of a copy stops a run that the copy started itself, but no run of the original
        */
        *string run_holder;
    }

    private {
        #! Protects the connection state
        Mutex m();

        #! Signaled when the event thread terminates and to interrupt a reconnect delay
        Condition stop_cond();

        #! Serializes connect() and disconnect() calls
        Mutex op_lock();

        #! The REST client used to open the event stream
        RestClientIo::RestClientIo rest;

        #! URL for SSE connection
        string url;

        #! Additional headers for the SSE request
        *hash<auto> connect_headers;

        #! I/O timeout for opening the stream and for SSE event reading
        timeout timeout_ms = ServerSentEventClient::DefaultTimeout;

        #! Stop and reconnect flags and the state of the event thread of the current run, shared with the event thread
        SseIoRunState run_state();

        #! The producer close contract of the client (qore#8815)
        ProducerClose::ProducerCloseControl close_ctl;

        #! The current run of the producer close contract, if any
        *ProducerClose::ProducerCloseRun close_run;

        #! The state of the current run, published before close_ctl.open() so disconnect() never misses a registered run
        #! (qore#8815)
        *SseIoRunState close_state;

        #! Number of non-in-run disconnect() calls in progress waiting for op_lock; protected by \c m (qore#8815)
        int disconnect_pending = 0;

        #! True if an event stream is open
        bool connected = False;

        #! Reconnect flag
        bool reconnect_flag = False;


        #! Reconnect delay
        timeout reconnect_delay = ServerSentEventClient::ReconnectDelay;

        #! Max reconnect retries; negative = infinite
        int max_reconnect_retries = ServerSentEventClient::MaxReconnectRetries;

        #! Number of connections made
        int num_connects = 0;

        #! Unique connection ID of the current event stream; -1 when not connected
        int cid = -1;

        #! Data serialization: "json" or "none"
        string serialization = "none";

        #! Last event ID for reconnection
        *string last_event_id;

        #! Callable to yield thread execution (for sandboxed environments)
        *code<nothing()> yield;

        #! Callable to start a new thread (for sandboxed environments)
        *code<int(code<nothing()>)> start_thread;

        #! HTTP method for the SSE request (default: GET)
        string method = "GET";

        #! Request body for non-GET requests
        auto request_body;

        #! Optional AsyncAPI validator
        *AsyncApi::AsyncApi3Schema asyncapi_validator;

        #! AsyncAPI channel name for validation
        *string asyncapi_channel;

        #! Connection sequence
        static Sequence seq();

        #! the test hook that the event thread calls after a reopen, before its connected event (see
        #! dbgSetReopenHook())
        static *code<nothing()> dbg_reopen_hook;

        #! the test hook that the event thread calls when it has reported its end (see dbgSetThreadEndHook())
        static *code<nothing()> dbg_thread_end_hook;

        #! the test hook called at connect/disconnect race points (see dbgSetConnectHook())
        static *code<nothing(string)> dbg_connect_hook;
    }

    public {
        #! Options passed through to the REST client
        const RestClientOptions = (
            "http_version", "max_redirects", "redirect_passthru", "proxy", "ssl_cert_path",
            "ssl_cert_data", "ssl_key_path", "ssl_key_data", "ssl_key_password", "max_response_body_size",
            "sensitive_headers", "redacted_headers", "redacted_value_headers",
        );
    }

    #! Creates the SSE client
    /** @param opts constructor options:
        - \c url: (required) the SSE endpoint URL; \c sse:// and \c sses:// URLs are converted to \c http:// and
          \c https:// URLs
        - \c connect_timeout: connection timeout (default: 30s)
        - \c timeout: I/O timeout for opening the event stream and for SSE event reading (default: 15s)
        - \c reconnect: if True, auto-reconnect on connection loss (default: False)
        - \c reconnect_delay: delay between reconnect attempts (default: 2s)
        - \c max_reconnect_retries: max retries; negative = infinite (default: -1)
        - \c serialization or \c data: "json" or "none" (default: "none")
        - \c headers: headers to send in the request
        - \c token and \c token_type: an authorization token sent in the \c Authorization header
        - \c username and \c password: credentials for HTTP basic authentication, if not given in the URL
        - \c last_event_id: the ID sent in the \c Last-Event-ID header
        - \c method and \c body: the HTTP method and request body (default: \c GET without a body)
        - \c http_version, \c proxy, \c max_redirects, \c redirect_passthru, \c ssl_verify_cert, \c ssl_cert_path,
          \c ssl_cert_data, \c ssl_key_path, \c ssl_key_data, \c ssl_key_password, \c max_response_body_size:
          HTTP options of the REST client; \c ssl_verify_cert must be a \c bool, an \c int or a string that is a
          boolean value (see @ref HttpClientIo::http_client_bool_option() "http_client_bool_option()")
        - the other TLS client options of @ref HttpClientIo::HttpClientTlsOptions "HttpClientTlsOptions" (such as
          \c ssl_ca_file, \c ssl_ca_path, \c ssl_trust_store and \c ssl_pinned_cert), checked with
          @ref HttpClientIo::http_client_tls_client_options() "http_client_tls_client_options()" (qore#9124)
        - \c logger: a logger
        - \c yield: callable to yield thread execution (for sandboxed environments); the event thread holds it while it
          reads events, so a closure that refers to the client (one created in a method of a subclass, for example)
          keeps the client alive after its owner drops its last reference
        - \c start_thread: callable to start a new thread (for sandboxed environments)
        - \c asyncapi: a string URL or file path to an AsyncAPI schema to load for automatic validation of
          deserialized event data
        - \c validator: an @ref AsyncApi::AsyncApi3Schema "AsyncApi3Schema" object to use for automatic
          validation of deserialized event data; this takes precedence over \c asyncapi
        - \c asyncapi_channel: the AsyncAPI channel name to use with \c asyncapi or \c validator; required when
          either validation option is configured
        - \c sensitive_headers: a list of names of further headers whose values are credentials, matched without
          regard to case; passed through to the underlying @ref RestClientIo::RestClientIo "RestClientIo" so their
          values are stripped on cross-origin redirects and redacted in diagnostics (since %ServerSentEventClient 1.3)
        - \c redacted_headers: a list of names of further headers whose values are redacted in reported request
          headers and error diagnostics, matched without regard to case, without changing which headers are sent on
          the wire (since %ServerSentEventClient 1.3)
        - \c redacted_value_headers: a list of names of further headers whose credential-derived request values are
          scrubbed wherever echoed in exception messages, arguments, response headers, response bodies, and error
          logs, without redacting response keys of the same name or changing which headers are sent on the wire
          (since %ServerSentEventClient 1.3)

        @throw SSE-ERROR missing or invalid option
        @throw PARSE-URL-ERROR the \c url option cannot be parsed, or has an ambiguous authority in the strict reading
        (see @ref url_parse_modes)
    */
    constructor(hash<auto> opts) {
        holder_id = get_object_unique_hash(self);
        url = getString(opts, "url");
        if (!url.val()) {
            throw "SSE-ERROR", "missing 'url' option";
        }
        # Normalize sse:// and sses:// schemes
        url =~ s/^sse:/http:/;
        url =~ s/^sses:/https:/;

        logger = opts.logger;

        if (exists opts.timeout) {
            timeout_ms = opts.timeout;
        }
        if (opts.reconnect) {
            reconnect_flag = True;
        }
        if (exists opts.reconnect_delay) {
            reconnect_delay = opts.reconnect_delay;
        }
        if (exists opts.max_reconnect_retries) {
            max_reconnect_retries = opts.max_reconnect_retries;
        }
        if (opts.serialization || opts.data) {
            serialization = opts.serialization ?? opts.data;
            if (!ServerSentEventClient::DataSerializationSupport{serialization}) {
                throw "SSE-ERROR", sprintf("unsupported serialization %y; valid values: %y",
                    serialization, keys ServerSentEventClient::DataSerializationSupport);
            }
        }
        yield = opts.yield;
        # without the option, the capability of the code that the host runs, if any (qorus#867)
        start_thread = exists opts.start_thread ? opts.start_thread : get_thread_capability("start_thread");
        # the host's registration of producers, if any, as for the start_thread capability (qore#8815)
        close_ctl = new ProducerClose::ProducerCloseControl();

        if (exists opts.last_event_id) {
            last_event_id = opts.last_event_id.toString();
        }

        hash<UrlInfo> url_info = parse_url(url);
        connect_headers = {} + (opts.headers ?? {});
        if (opts.token.val() && !connect_headers.Authorization) {
            connect_headers.Authorization = sprintf("%s %s", opts.token_type ?? "Bearer", opts.token);
        } else if (!connect_headers.Authorization) {
            # the user information of a URL is percent-decoded (RFC 3986 section 3.2.1; qore#9200)
            *string username = decode_url_userinfo(url_info.username);
            *string password = decode_url_userinfo(url_info.password, True);
            if ((!username.val() || !password.val()) && opts.username.val() && opts.password.val()) {
                username = opts.username;
                password = opts.password;
            }
            if (username.val() && password.val()) {
                connect_headers.Authorization = "Basic " + (username + ":" + password).toBase64();
            }
        }

        configureAsyncApiOptions(opts);

        # set HTTP method option, if any
        if (opts.method) {
            method = opts.method.upr();
        }

        # set request body option, if any
        if (exists opts.body) {
            if (method == "GET") {
                throw "SSE-ERROR", "'body' option cannot be used with GET method";
            }
            request_body = opts.body;
        }

        # the credentials are sent in the Authorization header built above; strip userinfo via parse_url()
        string rest_url = RestClientIo::RestClientIo::stripUrlUserInfo(url);
        hash<auto> rest_opts = {
            "url": rest_url,
            "timeout": timeout_ms,
            "connect_timeout": opts.connect_timeout ?? 30s,
            "logger": opts.logger,
        };
        # without ssl_verify_cert, the process-wide TLS verification mode applies (qore#8721)
        # the value must be a boolean value (qore#8875)
        if (exists opts.ssl_verify_cert) {
            rest_opts.ssl_verify_mode = HttpClientIo::http_client_bool_option("ssl_verify_cert", opts.ssl_verify_cert,
                "SSE-ERROR") ? SSL_VERIFY_PEER : SSL_VERIFY_NONE;
        }
        foreach string key in (RestClientOptions) {
            if (exists opts{key}) {
                rest_opts{key} = opts{key};
            }
        }
        # all the TLS client options of the caller, checked: also the CA locations, the trust store and the pinned
        # certificate (qore#9124); ssl_verify_cert is given above as ssl_verify_mode
        rest_opts += HttpClientIo::http_client_tls_client_options(opts - "ssl_verify_cert", True, "SSE-ERROR");
        rest = new RestClientIo::RestClientIo(rest_opts);
        # taken by the code that created the REST client, if it may close it (qore#9608)
        try {
            rest_closer = rest.getCloser();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
        }
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that the event thread calls after it reopened the event stream and before it raises the
    #! connected event; a debug build of the library only
    /** For tests of the close contract (qore#8815): a close request made in the hook arrives between a reopen and its
        connected event.  The hook is process-wide (it is called by the event threads of every client in the process),
        so only trusted code with process control can set it, and the method exists only in a debug build of the
        library

        @param hook the hook, called in the event thread, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted with @ref Qore::PO_NO_PROCESS_CONTROL
    */
    static dbgSetReopenHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the reopen hook of server-sent event clients", hook);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the reopen hook of server-sent event clients from a context with "
                "restricted process control";
        }
        dbg_reopen_hook = hook;
    }

    #! Sets the test hook called at connect/disconnect race points; a debug build of the library only
    /** For tests of the close contract (qore#8815): holds connect() after registration and signals when disconnect()
        reaches op_lock.  Process-wide, with the restrictions of dbgSetReopenHook()

        @param hook the hook, called with a stage name, or @ref nothing to remove it
    */
    static dbgSetConnectHook(*code<nothing(string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the connect hook of server-sent event clients", hook);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the connect hook of server-sent event clients from a context with "
                "restricted process control";
        }
        dbg_connect_hook = hook;
    }

    #! Sets the test hook that an event thread calls when it has reported its end; a debug build of the library only
    /** For tests of the release of a client after disconnect() (qore#9683): holds the event thread after disconnect()
        can return.  Process-wide, with the restrictions of dbgSetReopenHook()

        @param hook the hook, or @ref nothing to remove it
    */
    static dbgSetThreadEndHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the thread end hook of server-sent event clients", hook);
        if ((Program::getCallerCapabilityMask() & PO_NO_PROCESS_CONTROL)
                || SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the thread end hook of server-sent event clients from a context "
                "with restricted process control";
        }
        dbg_thread_end_hook = hook;
    }
    #! @endcond
%endif

    #! Code that a sandbox restricts cannot copy a client
    /** A copy shares the REST client of the original and could outlive the original; code that a sandbox does not
        restrict copies a client.  The copy has its own locks and run state, and no run: its connect() and
        disconnect() neither stop nor wait for a run of the original, and the original's neither stop nor wait for
        one of the copy; the copy registers its runs with the host that the original registers its runs with.  The
        destructor of a copy neither disconnects the original nor closes its
        REST client; it stops only a run that the copy's own connect() started.  The release of the original closes
        the REST client that it shares with its copies: the event stream of a copy's run ends, and a copy that
        reconnects fails to reconnect until it is disconnected or released (qoretechnologies/qore#9608)

        @throw COPY-ERROR the running code is restricted by a sandbox (see
        @ref Qore::SandboxManager::isRestricted() "SandboxManager::isRestricted()"), as is any code in a method of an
        object that such code created, so that the host cannot copy such an object either
    */
    copy() {
        if (SandboxManager::isRestricted()) {
            throw "COPY-ERROR", sprintf("a %s cannot be copied in code that a sandbox restricts", self.className());
        }
        # the copy's runs are its own: a shared op_lock would have its destructor wait for, or fail in, a connect()
        # of the original in progress, and a shared run state would have its connect() and disconnect() stop the
        # original's run; the run state's mutex and condition go with it; the copy keeps close_ctl, which opens a new
        # run for each connect(), so its runs are registered with the original's host
        m = new Mutex();
        stop_cond = new Condition();
        op_lock = new Mutex();
        run_state = new SseIoRunState();
        # the original's run, its state and its event thread: the copy's disconnect() would close them
        remove close_run;
        remove close_state;
        # defensive: the original's identity never matches the copy's
        remove run_holder;
        # disconnect() calls of the original waiting for its lock: they would refuse every connect() of the copy
        disconnect_pending = 0;
        connected = False;
        cid = -1;
    }

    #! Destroys the client
    /** The event thread is stopped and the REST client is closed, whoever's code releases the client: also the host
        that releases a client that a sandbox created; the destructor of a copy stops only a run that the copy's own
        connect() started, and closes nothing of the original (qoretechnologies/qore#9608)
    */
    destructor() {
        if (get_object_unique_hash(self) != holder_id) {
            # a copy stops the run that it started itself
            if (run_holder == get_object_unique_hash(self)) {
                disconnect();
            }
            return;
        }
        # the REST client is closed also if disconnecting raises an error
        on_exit if (rest_closer) {
            rest_closer();
        }
        disconnect();
    }

    #! Sets or clears the logger
    /** The logger is also given to the REST client of this client, if the calling code may give it that logger (see
        @ref Logger::LoggerWrapper::setLoggerAndGiveTo() "LoggerWrapper::setLoggerAndGiveTo()"): code that this client
        was lent to by a connection (see @ref Logger::LoggerOwnerDelegation "LoggerOwnerDelegation") changes the logger
        of this client, and the REST client, which was not lent to it, keeps its logger; the change is all or nothing
        (qore#9623)

        @param logger the logger, if any

        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a client that its sandbox did not create and that was not lent to it
    */
    setLogger(*LoggerInterface logger) {
        Logger::LoggerWrapper::setLoggerAndGiveTo(logger, (rest,));
    }

    #! Connects to the SSE endpoint and starts the event loop in a background thread
    /** The event stream is opened in the calling thread, so errors opening it are raised by this method.  If an
        event thread is already running, it is stopped before the new connection is made.

        @param opts optional connection options:
        - \c hdr: headers for the SSE request, replacing the headers given in the constructor
        - \c method: the HTTP method
        - \c body: the request body

        Each connect is a run of the producer close contract (see @ref serversenteventclient_close): it is registered
        with the host, if any, before the event stream is opened

        @throw SSE-ERROR the server returned an error response or a response that is not an event stream; the method
        was called from an event callback of the client (it would wait for its own event thread), or the client was
        closed while it was connecting: the host's close request or disconnect() was made before or during the open
        of the event stream, which it ends at once (the error of the ended open is the exception's argument)
        @throw HTTPCLIENT-CONNECT-ERROR the connection cannot be established
        @throw LOCK-ERROR (with Qorus; any exception of the host's registration) the host is closing and refuses the
        run
    */
    connect(*hash<auto> opts) {
        checkNotInRun("connect");
        AutoLock al(op_lock);
        stopEventThread();

        if (opts.hdr) {
            connect_headers = opts.hdr;
        }
        if (opts.method) {
            method = opts.method.upr();
        }
        if (exists opts.body) {
            request_body = opts.body;
        }

        # the run has a state of its own; publish close_state before close_ctl.open() so any disconnect() landing
        # during or right after registration signals this run's state and is never lost (qore#8815 s6).
        # If a non-in-run disconnect() is already waiting for op_lock, it has already signaled close_state under m
        # before waiting: refuse the connect here so it does not publish a new unsignaled close_state, register a run,
        # and block disconnect() on op_lock for up to timeout_ms while openStream() waits on the server (qore#8815 s7)
        SseIoRunState state();
        {
            AutoLock al1(m);
            if (disconnect_pending) {
                throw "SSE-ERROR", sprintf("the client for %y was closed while it was connecting", mask_diagnostic_url(getSafeUrl()));
            }
            close_state = state;
            remove close_run;
        }
        on_error {
            # these handlers are not interrupted by a cancellation of the calling thread
            defer_thread_cancel(sub () {
                AutoLock al1(m);
                # op_lock is held across connect(), so no other connect() can have replaced close_state
                remove close_state;
            });
        }
        # registered with the host before the stream is opened, so that a host that is closing refuses it with its own
        # error, and nothing is connected (qore#8815)
        ProducerClose::ProducerCloseRun run = close_ctl.open(ServerSentEventClientIo::closeRequestFactory(state, m,
            stop_cond));
        # the run's event thread is counted before the stream is opened: the run then completes only after the
        # thread has ended, or, if it is not started, below
        bool counted = False;
        # a run that starts no thread is completed when this method fails, also if the calling thread is cancelled
        on_error {
            if (counted) {
                run.threadNotStarted();
            }
            run.finish();
        }
        counted = run.threadStarted();
        if (!counted) {
            throw "SSE-ERROR", sprintf("the client for %y was closed while it was connecting", mask_diagnostic_url(getSafeUrl()));
        }
        # test hook (a debug build of the library only): after registration, before publishing close_run (see
        # dbgSetConnectHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_connect_hook) {
            call_function(dbg_connect_hook, "after-register");
        }
        # check whether disconnect() or the host stopped the run meanwhile before publishing close_run
        {
            AutoLock al1(m);
            if (state.stop) {
                throw "SSE-ERROR", sprintf("the client for %y was closed while it was connecting", mask_diagnostic_url(getSafeUrl()));
            }
            close_run = run;
        }

        HttpClientStreamingIo::SseStreamReader reader = openStreamInRun(state, False);
        on_error defer_thread_cancel(\reader.cancel());

        {
            AutoLock al1(m);
            # the host's request made while the stream was opened stops the connect
            if (state.stop) {
                throw "SSE-ERROR", sprintf("the client for %y was closed while it was connecting", mask_diagnostic_url(getSafeUrl()));
            }
            run_state = state;
            run_holder = get_object_unique_hash(self);
            setConnectedUnlocked(reader);
            # the event thread is accounted for before it is started: it can run to completion before the call
            # that starts it returns, so it cannot be recorded afterwards
            run_state.thread_active = True;
        }

        int new_tid;
        *SseIoThreadRef ref;
        try {
            # the connection is reported before the event thread is started, which raises the stream's events:
            # raised after it, the connected event could follow the first data event; it is a callback of the run,
            # so that disconnect() called from it does not wait for this thread
            if (!run.enter()) {
                throw "SSE-ERROR", sprintf("the client for %y was closed while it was connecting", mask_diagnostic_url(getSafeUrl()));
            }
            {
                on_exit run.leave();
                notifyObservers(EVENT_SSE_CONNECTED, {});
            }

            # the thread holds the client only by a weak reference, so that the client's destructor runs, and stops
            # it, when the owner drops its last reference
            ref = new SseIoThreadRef(self, m, stop_cond, run_state, run);
            code<nothing()> fn = ServerSentEventClientIo::makeEventThreadClosure(ref, reader);
            new_tid = start_thread ? start_thread(fn) : background fn();
        } catch (hash<ExceptionInfo> ex) {
            # the event thread was not started; its code can still be held, and does nothing if it is run later
            # not interrupted by a cancellation of the calling thread: a disconnect() would wait for the thread forever
            defer_thread_cancel(sub () {
                bool running = ref && !ref.claim();
                AutoLock al1(m);
                if (running) {
                    # the start_thread code raised the error with the thread running: the thread ends its own records
                    counted = False;
                    run_state.stop = True;
                } else {
                    run_state.thread_active = False;
                }
                remove run_state.reader;
                connected = False;
                cid = -1;
                stop_cond.broadcast();
            });
            rethrow;
        }

        # the thread ends its own count, also if an exception is raised below
        counted = False;

        self.logDebug("SSE I/O thread started: TID %d", new_tid);
    }

    #! Disconnects from the SSE endpoint and stops the event loop
    /** The event stream is canceled and the call blocks until the background event thread terminates and has released
        the client, so that the client is destroyed as soon as the caller releases the last other reference; when called
        from the event thread itself or from an event callback of the client in another thread (the connected event
        raised by @ref connect()), the thread is only told to stop.  Clears the reconnect flag to prevent
        automatic reconnection.

        The current run of the producer close contract is closed (see @ref serversenteventclient_close): no data
        event is raised after this call
    */
    disconnect() {
        *ProducerClose::ProducerCloseRun run;
        bool in_run;
        {
            AutoLock al(m);
            reconnect_flag = False;
            run = close_run;
            # the run's state: an open of its event stream in progress (a connect() in another thread) ends at once,
            # so that the wait for the connect below does not wait for the server
            if (close_state) {
                close_state.signalUnlocked();
                stop_cond.broadcast();
            }
            if ((run_state.tid && run_state.tid == gettid()) || (run && run.inRun())) {
                requestStopUnlocked();
                in_run = True;
            } else {
                ++disconnect_pending;
            }
        }
        # also in a cancelled thread, which gets no lock
        on_exit if (!in_run) {
            defer_thread_cancel(sub () {
                AutoLock al(m);
                --disconnect_pending;
            });
        }
        # the close request runs outside of the lock: the run's completion can call the host, which can release the
        # client
        if (run) {
            run.requestClose();
        }
        if (in_run) {
            return;
        }
        # test hook (a debug build of the library only): after signaling under m, before waiting on op_lock (see
        # dbgSetConnectHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_connect_hook) {
            call_function(dbg_connect_hook, "disconnect-before-op-lock");
        }
        AutoLock al(op_lock);
        stopEventThread();
    }

    #! Initiates a reconnection to the server immediately
    /** Also sets the reconnect flag, so the client reconnects when the stream is closed

        @return @ref True if the reconnect was started, @ref False if the event thread is not running
    */
    bool reconnect() {
        AutoLock al(m);
        if (!run_state.thread_active || run_state.ending) {
            return False;
        }
        reconnect_flag = True;
        if (!run_state.stop && !run_state.do_reconnect) {
            run_state.do_reconnect = True;
            if (run_state.reader) {
                run_state.reader.cancel();
            }
            stop_cond.broadcast();
        }
        return True;
    }

    #! Called when all observers have been added to the object
    /** Satisfies the @ref DataProvider::DelayedObservable "DelayedObservable"
        contract; starts the background event loop by calling @ref connect()
        with no extra headers.  Callers that need to supply per-request
        headers or an alternate method/body should invoke @ref connect()
        themselves and skip this method.

        @throw SSE-ERROR the server returned an error response or a response that is not an event stream
    */
    observersReady() {
        connect();
    }

    #! Called to stop generating events — disconnects the SSE connection
    stopEvents() {
        disconnect();
    }

    #! Returns True if an event stream is open
    /** @return \c True if an event stream is open
    */
    bool isOpen() {
        AutoLock al(m);
        return connected;
    }

    #! Returns True if the event thread is running but no event stream is open, because it is being reopened
    bool isReconnecting() {
        AutoLock al(m);
        return run_state.thread_active && !run_state.ending && !connected;
    }

    #! Returns the reconnect flag
    /** @return \c True if auto-reconnection is enabled
    */
    bool getReconnect() {
        return reconnect_flag;
    }

    #! Returns the data serialization value (\c "none", \c "json")
    string getSerialization() {
        return serialization;
    }

    #! Returns the ID of the last event received with an ID, or the ID given in the constructor
    *string getLastEventId() {
        AutoLock al(m);
        return last_event_id;
    }

    #! Returns information about the current connection
    /** @return a hash with the following keys:
        - \c cid: the unique ID of the current event stream; -1 if not connected
        - \c num_connects: how many times the client has connected to the server
        - \c connected: @ref True if an event stream is open
    */
    hash<auto> getConnectionInfo() {
        AutoLock al(m);
        return {
            "cid": cid,
            "num_connects": num_connects,
            "connected": connected,
        };
    }

    #! Returns the SSE endpoint URL
    /** @return the URL passed to the constructor (with \c sse:// normalized to \c http://)
    */
    string getUrl() {
        return url;
    }

    #! Returns the URL without any password
    string getSafeUrl() {
        return rest.getSafeUrl();
    }

    #! Sets an AsyncAPI validator for received SSE event data
    /** @param validator the AsyncAPI schema validator
        @param channel the channel name to use for validation

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the client
    */
    setAsyncApiValidator(AsyncApi::AsyncApi3Schema validator, string channel) {
        SandboxManager::checkObjectOwnedByCaller(self, "change the AsyncAPI validator of");
        asyncapi_validator = validator;
        asyncapi_channel = channel;
    }

    #! Returns the current AsyncAPI validator, if any
    *AsyncApi::AsyncApi3Schema getAsyncApiValidator() {
        return asyncapi_validator;
    }

    #! Returns the current AsyncAPI channel name, if any
    *string getAsyncApiChannel() {
        return asyncapi_channel;
    }

    #! Clears the AsyncAPI validator
    /** @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the client
    */
    clearAsyncApiValidator() {
        SandboxManager::checkObjectOwnedByCaller(self, "change the AsyncAPI validator of");
        remove asyncapi_validator;
        remove asyncapi_channel;
    }

    #! Stops the event thread and waits for it to terminate; must be called with @ref op_lock held
    private stopEventThread() {
        AutoLock al(m);
        if (run_state.thread_active) {
            requestStopUnlocked();
            while (run_state.thread_active) {
                stop_cond.wait(m);
            }
        }
    }

    #! Tells the event thread to stop and cancels any active reader or in-flight open; must be called with @ref m held
    private requestStopUnlocked() {
        run_state.signalUnlocked();
        stop_cond.broadcast();
    }

    #! Raises an exception if the calling thread is the event thread or is in an event callback of the current run
    /** @throw SSE-ERROR the calling thread would wait for itself
    */
    private checkNotInRun(string method) {
        AutoLock al(m);
        if ((run_state.tid && run_state.tid == gettid()) || (close_run && close_run.inRun())) {
            throw "SSE-ERROR", sprintf("%s::%s() cannot be called from an event callback of the client: it waits for "
                "the client's event thread to terminate", self.className(), method);
        }
    }

    #! Returns the code that makes the close request of a run (qore#8815)
    /** The request is the client's code, which the host calls: it stops the run's event thread without waiting, and
        refers to the run's state only, never to the client
    */
    private static code<code<nothing()>(ProducerClose::ProducerCloseRun)> closeRequestFactory(SseIoRunState state,
            Mutex m, Condition stop_cond) {
        return code<nothing()> sub (ProducerClose::ProducerCloseRun run) {
            return sub () {
                run.requestClose(sub () {
                    AutoLock al(m);
                    # the run's own state: a run started after this one is not stopped; an open of the event stream
                    # in progress ends at once
                    state.signalUnlocked();
                    stop_cond.broadcast();
                });
            };
        };
    }

    #! Records an open event stream; must be called with @ref m held
    private setConnectedUnlocked(HttpClientStreamingIo::SseStreamReader reader) {
        run_state.reader = reader;
        connected = True;
        ++num_connects;
        cid = seq.next();
    }

    #! Opens the event stream for a run: the run's close request ends the open at once (qore#8815)
    /** @param state the run's state
        @param reconnecting True for a reopen of the event thread

        @throw SSE-ERROR the run is closing (also when its close request ended the open), or an error of the open
    */
    private HttpClientStreamingIo::SseStreamReader openStreamInRun(SseIoRunState state, bool reconnecting) {
        string closed_desc = sprintf("the client for %y was closed while it was %s", mask_diagnostic_url(getSafeUrl()),
            reconnecting ? "reconnecting" : "connecting");
        CancellationScope scope();
        # released before anything else is done, m included: its request is raised at every cancellation point (a
        # lock too) until then; a close request made after the release finds it released
        on_exit {
            scope.release();
            defer_thread_cancel(sub () {
                AutoLock al(m);
                if (state.scope == scope) {
                    remove state.scope;
                }
            });
        }
        {
            AutoLock al(m);
            if (state.stop) {
                throw "SSE-ERROR", closed_desc;
            }
            state.scope = scope;
        }
        try {
            return openStream();
        } catch (hash<ExceptionInfo> ex) {
            scope.release();
            bool closing;
            {
                AutoLock al(m);
                closing = state.stop;
            }
            if (closing) {
                throw "SSE-ERROR", closed_desc, ex;
            }
            rethrow;
        }
    }

    #! Opens the event stream
    /** @return the reader of the event stream

        @throw SSE-ERROR the server returned an error response or a response that is not an event stream
    */
    private HttpClientStreamingIo::SseStreamReader openStream() {
        hash<auto> headers = {
            "Accept": MimeTypeSse,
        } + (connect_headers ?? {});
        {
            AutoLock al(m);
            if (last_event_id) {
                headers."Last-Event-ID" = last_event_id;
            }
        }

        # serialize body for non-GET methods
        *data send_body;
        if (exists request_body) {
            if (serialization == "json" && request_body.typeCode() != NT_STRING) {
                send_body = make_json(request_body);
            } else {
                send_body = request_body;
            }
            if (serialization == "json" && !headers."Content-Type") {
                headers."Content-Type" = MimeTypeJson;
            }
        }

        try {
            return rest.restSseReaderWithTimeout(method, "", headers, send_body, timeout_ms);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "REST-RESPONSE-ERROR" && ex.arg.typeCode() == NT_HASH && ex.arg.status_code) {
                # the exception can be logged: the URL, the text and the response in the argument are masked
                # (qore#9192)
                if (ex.arg.status_code >= 300) {
                    throw "SSE-ERROR", sprintf("HTTP server at URL %y returned status code %d to our request; "
                        "expecting 200 OK", http_mask_url(getSafeUrl()), ex.arg.status_code), http_mask_value(ex.arg);
                }
                throw "SSE-ERROR", sprintf("HTTP server at URL %y did not return an event stream: %s",
                    http_mask_url(getSafeUrl()), log_get_masked_exception_desc(ex)), http_mask_value(ex.arg);
            }
            rethrow;
        }
    }

    #! the code of the event thread: a closure of a static method, which refers to the client only through \a ref
    private static code<nothing()> makeEventThreadClosure(SseIoThreadRef ref,
            HttpClientStreamingIo::SseStreamReader reader) {
        return sub () {
            ServerSentEventClientIo::eventThread(ref, reader);
        };
    }

    #! Ends the records of an event thread whose code was released without having been run (qore#9683)
    /** Internal: called by the destructor of SseIoThreadRef

        @param ref the client (a weak reference) and the objects that the thread would have waited on
    */
    static eventThreadNotRun(SseIoThreadRef ref) {
        # reported last, as in eventThread()
        on_exit {
            AutoLock al(ref.m);
            ref.state.thread_active = False;
            ref.stop_cond.broadcast();
        }
        *HttpClientStreamingIo::SseStreamReader reader;
        {
            AutoLock al(ref.m);
            reader = ref.state.reader;
        }
        # nothing reads the stream
        if (reader) {
            reader.cancel();
        }
        try {
            ServerSentEventClientIo c = ref.getClient();
            c.eventThreadEnding();
        } catch (hash<ExceptionInfo> ex) {
            # the client is being destroyed, or has been
            if (ex.err != "OBJECT-ALREADY-DELETED") {
                rethrow;
            }
        }
    }

    #! The event thread
    /** Holds the client only by a weak reference, and takes a strong one for each short step: the client's
        destructor runs when its owner drops its last reference, and stops the thread (disconnect()); if the last
        reference is the thread's own, the destructor runs in the thread after a step and only tells it to stop.  The
        thread reads the events and waits for the reconnect delay without the client; it holds the client while it
        opens a stream again (the connect and the response headers), so a client whose last reference is dropped
        meanwhile is destroyed in the event thread when the step ends.

        @param ref the client (a weak reference) and the objects that the thread waits on
        @param reader the reader of the event stream opened by @ref connect()
    */
    private static eventThread(SseIoThreadRef ref, HttpClientStreamingIo::SseStreamReader reader) {
        if (!ref.claim()) {
            # the start of the thread failed, or the start_thread code has run the code before
            return;
        }
        # the run completes once this thread has ended: it is the run's only thread (qore#8815)
        on_exit {
            ref.run.finish();
            ref.run.threadEnded();
        }
        # the end of the thread is reported last, also after an error, when the thread holds no reference to the client:
        # a disconnect() that waits for the thread returns then, and its caller can release the last reference
        # (qore#9683)
        on_exit ServerSentEventClientIo::eventThreadEnded(ref);
        ref.run.threadRunning();
        # recorded before any event is raised: a disconnect() from an observer is then recognized as made from the
        # event thread, also before the call that started the thread has returned
        {
            AutoLock al(ref.m);
            ref.state.tid = gettid();
        }
        on_exit {
            try {
                ServerSentEventClientIo c = ref.getClient();
                c.eventThreadEnding();
            } catch (hash<ExceptionInfo> ex) {
                # the client is being destroyed, or has been
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }

        while (True) {
            try {
                ServerSentEventClientIo::readEvents(ref, reader);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    reader.cancel();
                    return;
                }
                if (!ServerSentEventClientIo::threadLogError(ref, "SSE stream error: %s",
                        log_get_masked_exception_summary(ex))) {
                    reader.cancel();
                    return;
                }
            }
            # the reader is canceled if it has not ended, for example after a stream error
            reader.cancel();
            try {
                ServerSentEventClientIo c = ref.getClient();
                c.streamClosed();
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    return;
                }
                rethrow;
            }

            *HttpClientStreamingIo::SseStreamReader new_reader = ServerSentEventClientIo::reopenStream(ref);
            if (!new_reader) {
                return;
            }
            reader = new_reader;
            # test hook (a debug build of the library only): after a reopen, before its connected event (see
            # dbgSetReopenHook())
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_reopen_hook) {
                call_function(dbg_reopen_hook);
            }
            # a callback of the run, as the connected event of connect(): not raised once the run is closing; the
            # canceled stream then ends at once
            if (!ref.run.enter()) {
                reader.cancel();
                continue;
            }
            try {
                on_exit ref.run.leave();
                ServerSentEventClientIo c = ref.getClient();
                c.notifyObservers(EVENT_SSE_CONNECTED, {});
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    reader.cancel();
                    return;
                }
                rethrow;
            }
        }
    }

    #! logs an error with the client, unless it has been destroyed; returns False if it has
    private static bool threadLogError(SseIoThreadRef ref, string fmt, ...) {
        try {
            ServerSentEventClientIo c = ref.getClient();
            c.logError("%s", vsprintf(fmt, argv));
            return True;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED") {
                return False;
            }
            rethrow;
        }
    }

    #! Reads events from the stream until it ends or the event thread is told to stop or reconnect
    /** The read waits without the client; each event is dispatched with a strong reference

        @throw OBJECT-ALREADY-DELETED the client has been destroyed
    */
    private static readEvents(SseIoThreadRef ref, HttpClientStreamingIo::SseStreamReader reader) {
        while (True) {
            *hash<auto> step;
            {
                ServerSentEventClientIo c = ref.getClient();
                step = c.readStep();
            }
            if (!step) {
                return;
            }

            *hash<SseMessageInfo> evt = reader.readEvent(step.timeout);
            if (!evt) {
                if (reader.isDone()) {
                    return;
                }
                # Timeout — yield and retry
                if (step.yield) {
                    call_function(step.yield);
                }
                continue;
            }

            ServerSentEventClientIo c = ref.getClient();
            c.dispatchEvent(evt, ref.run);
        }
    }

    #! Reopens the event stream if the client reconnects
    /** Waits for the reconnect delay without the client

        @return the reader of the new event stream, or @ref nothing if the event thread is to terminate
    */
    private static *HttpClientStreamingIo::SseStreamReader reopenStream(SseIoThreadRef ref) {
        int reconnect_attempts = 0;
        while (True) {
            *hash<auto> decision;
            try {
                ServerSentEventClientIo c = ref.getClient();
                decision = c.reconnectDecision(\reconnect_attempts);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    return;
                }
                rethrow;
            }
            if (!decision) {
                return;
            }
            if (!decision.immediate) {
                # the reconnect delay, interrupted by disconnect() and reconnect(); a delay <= 0 waits until then
                AutoLock al(ref.m);
                if (!ref.state.stop && !ref.state.do_reconnect) {
                    ref.stop_cond.wait(ref.m, decision.delay);
                }
                if (ref.state.stop) {
                    return;
                }
                ref.state.do_reconnect = False;
            }

            *hash<auto> rv;
            try {
                ServerSentEventClientIo c = ref.getClient();
                rv = c.reopenStep(ref.state);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    return;
                }
                rethrow;
            }
            # an empty hash is a retry
            if (!exists rv) {
                return;
            }
            if (rv.reader) {
                return rv.reader;
            }
        }
    }

    #! Records the end of the event thread in the state that it shares with the client, and wakes the waiting threads
    /** Called when the thread holds no reference to the client: a thread that waits for the end releases the client
        then, and a reference still held by the event thread would destroy the client later, in the event thread
        (qore#9683).  The client can also be being destroyed (its destructor waits for the thread in disconnect()), or
        have been: the thread cannot call it then (qore#7509).

        Not interrupted by a cancellation of the thread, which would leave the waiting threads waiting forever
    */
    private static eventThreadEnded(SseIoThreadRef ref) {
        defer_thread_cancel(sub () {
            AutoLock al(ref.m);
            ref.state.thread_active = False;
            remove ref.state.tid;
            ref.stop_cond.broadcast();
        });
        # test hook (a debug build of the library only): the end has been reported, the thread still runs (see
        # dbgSetThreadEndHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_thread_end_hook) {
            call_function(dbg_thread_end_hook);
        }
    }

    #! Clears the connection state of the client when its event thread terminates; called by the event thread
    /** The end of the thread is reported afterwards, once the thread has released the client (see eventThreadEnded())
    */
    private eventThreadEnding() {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            run_state.ending = True;
            remove run_state.reader;
            connected = False;
            cid = -1;
        });
        logDebug("SSE I/O thread TID %d terminating", gettid());
    }

    #! returns the timeout and yield code of the next read, or @ref nothing if the thread stops reading
    private *hash<auto> readStep() {
        AutoLock al(m);
        if (run_state.stop || run_state.do_reconnect) {
            return;
        }
        return {"timeout": timeout_ms, "yield": yield};
    }

    #! records, deserializes, validates and raises an event that was read
    /** The event is not raised once the run is closing (qore#8815)
    */
    private dispatchEvent(hash<SseMessageInfo> evt, ProducerClose::ProducerCloseRun run) {
        # Track last event ID for reconnection
        if (evt.id.val()) {
            AutoLock al(m);
            last_event_id = string(evt.id);
        }

        # Deserialize and dispatch
        try {
            if (evt.data.val()) {
                evt.data = deserializeData(evt.data);
            }
            if (evt.id =~ /^[0-9]+$/) {
                evt.id = evt.id.toInt();
            }
            validateIncomingEvent(evt);
        } catch (hash<ExceptionInfo> ex) {
            logError("Error processing SSE event: %s", http_get_masked_exception_string(ex));
            return;
        }

        if (!run.enter()) {
            return;
        }
        on_exit run.leave();
        notifyObservers(EVENT_SSE_DATA, evt);
    }

    #! records that the event stream has ended and raises the closed event
    /** The closed event is raised also when the run is closing, so that an observer learns that the stream has ended;
        the run's event thread raises it, so the run completes only after it has returned (qore#8815)
    */
    private streamClosed() {
        {
            AutoLock al(m);
            remove run_state.reader;
            connected = False;
            cid = -1;
        }
        notifyObservers(EVENT_SSE_CLOSED, {});
    }

    #! decides whether and when to reconnect
    /** @param reconnect_attempts the reconnect attempts of this reopen

        @return @ref nothing if the thread terminates, else \c immediate: @ref True to reconnect at once, or \c delay:
        the reconnect delay in milliseconds
    */
    private *hash<auto> reconnectDecision(reference<int> reconnect_attempts) {
        AutoLock al(m);
        if (run_state.stop || !reconnect_flag) {
            return;
        }
        if (run_state.do_reconnect) {
            # an immediate reconnect requested with reconnect()
            run_state.do_reconnect = False;
            return {"immediate": True};
        }
        # Check retry limit (negative = infinite)
        ++reconnect_attempts;
        if (max_reconnect_retries >= 0 && reconnect_attempts > max_reconnect_retries) {
            logInfo("SSE max reconnect retries (%d) exceeded; giving up", max_reconnect_retries);
            return;
        }
        logInfo("SSE connection lost; reconnecting in %y (attempt %d/%s)", reconnect_delay, reconnect_attempts,
            max_reconnect_retries < 0 ? "inf" : string(max_reconnect_retries));
        return {"immediate": False, "delay": reconnect_delay};
    }

    #! reopens the event stream
    /** @return \c reader: the reader of the new stream; or an empty hash to retry; or @ref nothing if the thread
        terminates
    */
    private *hash<auto> reopenStep(SseIoRunState state) {
        HttpClientStreamingIo::SseStreamReader reader;
        try {
            reader = openStreamInRun(state, True);
        } catch (hash<ExceptionInfo> ex) {
            logInfo("SSE reconnect failed: %s", log_get_masked_exception_summary(ex));
            # the run is closing: the thread terminates
            AutoLock al(m);
            return state.stop ? NOTHING : {};
        }

        AutoLock al(m);
        if (state.stop) {
            reader.cancel();
            return;
        }
        setConnectedUnlocked(reader);
        logDebug("SSE reconnected (connection %d)", num_connects);
        return {"reader": reader};
    }

    #! Deserializes SSE event data based on the serialization setting
    private auto deserializeData(string buf) {
        if (serialization == "json") {
            return parse_json(buf, json_peer_parse_options());
        }
        return buf;
    }

    private configureAsyncApiOptions(hash<auto> opts) {
        *string asyncapi_url;
        if (exists opts.validator) {
            if (!(opts.validator instanceof AsyncApi::AsyncApi3Schema)) {
                throw "SSE-ERROR", sprintf("option 'validator' has type %y; expecting AsyncApi::AsyncApi3Schema",
                    opts.validator.fullType());
            }
            asyncapi_validator = opts.validator;
        }
        if (exists opts.asyncapi) {
            if (opts.asyncapi.typeCode() != NT_STRING || !opts.asyncapi.val()) {
                throw "SSE-ERROR", sprintf("option 'asyncapi' has type %y and value %y; expecting a non-empty "
                    "string URL or file path", opts.asyncapi.fullType(), opts.asyncapi);
            }
            asyncapi_url = opts.asyncapi;
        }
        if (exists opts.asyncapi_channel) {
            if (opts.asyncapi_channel.typeCode() != NT_STRING || !opts.asyncapi_channel.val()) {
                throw "SSE-ERROR", sprintf("option 'asyncapi_channel' has type %y and value %y; expecting a "
                    "non-empty string channel name", opts.asyncapi_channel.fullType(), opts.asyncapi_channel);
            }
            asyncapi_channel = opts.asyncapi_channel;
        }
        if (!asyncapi_validator && asyncapi_url) {
            asyncapi_validator = EnvReferenceProof::readGranted(asyncapi_url, auto sub (string location) {
                return AsyncApi::AsyncApi3Loader::fromUrl(location);
            });
        }
        if (asyncapi_validator && !asyncapi_channel) {
            throw "SSE-ERROR", "option 'asyncapi_channel' is required when 'asyncapi' or 'validator' is configured";
        }
        if (!asyncapi_validator && asyncapi_channel) {
            throw "SSE-ERROR", "option 'asyncapi_channel' requires 'asyncapi' or 'validator'";
        }
    }

    private validateIncomingEvent(hash<auto> event) {
        if (asyncapi_validator && asyncapi_channel) {
            auto payload = exists event.data ? event.data : NOTHING;
            asyncapi_validator.validateClientIncomingMessage(asyncapi_channel, \payload, getAsyncApiHeaders(event));
            if (exists event.data) {
                event.data = payload;
            }
        }
    }

    private static hash<auto> getAsyncApiHeaders(hash<auto> event) {
        # an event with none of these fields has an empty header hash
        hash<auto> headers = {};
        foreach string key in (("event", "id", "retry", "comment")) {
            if (exists event{key}) {
                headers{key} = event{key};
            }
        }
        return headers;
    }

    #! Emit a DEBUG-level log entry via the wrapped logger, if any
    private logDebug(string fmt, ...) {
        logArgs(LoggerLevel::LevelDebug, fmt, argv);
    }

    #! Emit an INFO-level log entry via the wrapped logger, if any
    private logInfo(string fmt, ...) {
        logArgs(LoggerLevel::LevelInfo, fmt, argv);
    }

    #! Emit an ERROR-level log entry via the wrapped logger, if any
    private logError(string fmt, ...) {
        logArgs(LoggerLevel::LevelError, fmt, argv);
    }
}

} # namespace ServerSentEventClient
