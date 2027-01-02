# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientStreamHandle.qc Abstract base for HTTP client stream handles

/* HttpClientStreamHandle.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Abstract base class for HTTP client stream handles
/** This class provides a convenient handle for a single HTTP stream,
    supporting both synchronous and asynchronous request patterns.

    @par Synchronous Usage
    @code{.py}
HttpClientStreamHandle stream = manager.acquireStream("https://example.com");
hash<auto> response = stream.request("GET", "/api/users");
printf("Status: %d\n", response.status_code);
    @endcode

    @par Asynchronous Usage (Future API)
    @code{.py}
HttpClientStreamHandle stream = manager.acquireStream("https://example.com");
hash<auto> result = stream.submitAsync("GET", "/api/users");
hash<auto> response = result.future.get(30s);
printf("Status: %d\n", response.status_code);
    @endcode

    @par Streaming Usage (SSE, gRPC, etc.)
    @code{.py}
%requires json
HttpClientStreamHandle stream = manager.acquireStream("https://example.com");
if (stream.supportsStreaming()) {
    string body = make_json({"jsonrpc": "2.0", "method": "message/stream", "id": 1,
        "params": {"message": {"role": "user", "parts": ({"type": "text", "text": "Hello"},)}}});
    stream.startStreaming("POST", "/events",
        {"Accept": "text/event-stream", "Content-Type": "application/json"}, False, body);
    while (True) {
        auto data = stream.readData(30s);
        if (!exists data) {
            continue;  # timeout, retry
        }
        if (data.typeCode() == NT_HASH) {
            if (data.end_stream) {
                break;  # stream complete
            }
            if (data.error) {
                throw "STREAM-ERROR", sprintf("%y", data.error);
            }
            continue;
        }
        # data is binary or string — process it
        printf("Received: %y\n", data);
    }
}
    @endcode
*/
public class HttpClientStreamHandle {
    private:internal {
        #! The connection manager that made the stream; see setManager()
        *HttpClientConnectionManager manager;
    }

    private {
        #! The connection this stream is on
        HttpClientConnection conn;

        #! Stream ID (set after request submitted)
        *int stream_id;

        #! Stream state
        HttpClientStreamState state = HttpClientStreamState::Pending;

        #! Lock for thread safety
        Mutex lock();

        #! The response when complete
        *hash<auto> response;

        #! Error info if an error occurred
        *hash<auto> error_info;

        #! Request timeout
        timeout request_timeout;

        #! The deadline of the whole request that the stream belongs to, if any, on the monotonic clock (µs); see
        #! @ref setRequestDeadline()
        *int request_deadline;

        #! True if the last wait for the connection to become ready was bounded by @ref request_deadline
        bool ready_wait_deadline_bound = False;

        #! True once a wait of the stream ended at @ref request_deadline; see @ref requestDeadlineExpired()
        bool request_deadline_expired = False;

        #! The timeout of the whole request that the stream belongs to, for error messages
        *timeout request_limit;

        #! Connect timeout configured for this stream's connection
        /** Informational: the
            @ref HttpClientIo::HttpClientConnectionManagerOptions::connect_timeout "connect_timeout option" contract is enforced by the transport
            connection's own connect-phase deadline (armed with this value at
            connection creation), which fails the connection with a
            protocol-specific error (e.g. \c QUIC-HANDSHAKE-TIMEOUT).  Readiness
            waits in this class are deliberately NOT bounded by this value —
            doing so races the transport's identical deadline and masks its
            diagnosable error with a generic timeout (see request()).
        */
        timeout connect_timeout;

        #! Logger
        *LoggerInterface logger;

        #! Called once when a request has been submitted on the stream (see setSubmittedCallback())
        *code<nothing()> submitted_callback;

        #! True if a pending stream reservation is held on the connection
        /** The stream owns the reservation that @ref HttpClientConnectionManager::acquireStream() took for it and
            releases it exactly once: after the submit of its request returns, on success or failure, or when it
            abandons the request (a failed start, an expired wait for the connection, @ref cancel(), the destructor);
            the submit of the connection releases no reservation (qore#7309).  It is set once, by
            @ref markReservationHeld() before the handle is handed out, and afterwards only cleared, always under
            @ref lock and together with the release, so that two threads (a request and @ref cancel()) cannot both
            release it; a read without the lock (@ref releaseReservationIfHeld()) can therefore only see a stale
            @ref True, which it checks again under the lock.
        */
        bool reservation_held = False;

        #! If the connection must have TLS (@ref True) or must not (@ref False), as the URL of the request says
        /** Set by the connection manager before the handle is handed out; see @ref checkTls().  Not set for a handle
            that was created without the manager.
        */
        *bool tls_required;

        #! True once the stream gave up its reservation without having submitted a request; never cleared
        /** Set where the reservation is released while the stream has no stream ID (its wait for the connection
            expired, its start failed, it was cancelled): the stream does not hold its connection any more, which can
            serve other requests (see @ref checkTlsInfoAccess(); qore#9155).  Only the code of this module marks a
            reservation held (see @ref markReservationHeld()), so nothing gives the stream a claim to its connection
            again.
        */
        bool released_unsent = False;

        #! True once the request of the last submission can have reached the server (qore#10254)
        /** The connection sets it in its submit, before anything there can fail that comes after the request was given
            to the protocol: a submission that then fails records no stream ID, but its request was sent.  Reset when
            the stream takes the next request; a request that is refused for its method, headers or body is not taken
            and changes nothing.  A single member, written by the submitting thread and read without the lock */
        bool request_sent = False;

        #! True once the request of the stream ended and its response was delivered (qore#7570)
        bool request_ended = False;

        #! The Future of the response of the request that was submitted with a Future; it is done when the request
        #! ended (qore#7570)
        *Future ended_future;

        #! True while a thread submits a request on this stream
        /** Set under @ref lock when a submission starts and cleared when it ends, whatever its result; while it is
            set, @ref cancel() leaves the reservation and the request to the submitting thread (see
            @ref endSubmission() and @ref recordSubmittedStream())
        */
        bool submitting = False;

        #! True if this stream's connection was reused from the pool (not freshly created)
        bool connection_reused = False;
        #! True if the connection was ready when the stream took it from the pool (qore#9143)
        bool connection_ready = False;
        #! True if the connection carried a request before this stream took it from the pool (qore#9143)
        bool connection_served = False;

        #! The maximum size of a response body that is returned whole, after decoding; <= 0 means no limit
        int max_response_body_size = 0;

        #! The highest maximum size of a response body that the stream uses; 0 means any (qore#10305)
        int max_response_body_size_limit = 0;

        #! The encoding assumed for text response bodies whose encoding is not determined otherwise
        string assumed_encoding = "ISO-8859-1";

        #! If a whole text response body is decoded to a string; see @ref setDecodeText()
        bool decode_text = True;

        #! If the content encoding of a whole response body is decoded; see @ref setDecodeContent()
        bool decode_content = True;

        #! The maximum time without receiving data for a request; 0 means no inactivity timeout
        timeout io_timeout = 0;

        #! True once @ref readData() returned the end of the stream; every later read raises
        #! \c HTTPCLIENT-STREAM-CLOSED, whether or not the I/O thread has closed the stream's channel yet
        #! (qore#8145); protected by @ref lock
        bool stream_end_returned = False;
    }

    private:internal {
        #! The errors of a send on a stream or connection that has ended; see @ref isStreamEndError()
        const StreamEndErrors = {
            "HTTPCLIENT-STREAM-CLOSED": True,
            "HTTPCLIENT-STATE-ERROR": True,
            "HTTP1-STATE-ERROR": True,
            "HTTP2-STREAM-RESET": True,
            "HTTP2-STREAM-REFUSED": True,
            "QUIC-STREAM-RESET": True,
        };

        #! The test hook that a read of a streamed response calls before it takes the next item from its channel (see
        #! dbgSetReadWaitHook(); qore#8145): not readable by subclasses
        static *code<nothing()> dbg_read_wait_hook;

        #! The test hook that a request calls right before it submits its request on its ready connection (see
        #! dbgSetBeforeSubmitHook(); qore#9137): not readable by subclasses
        static *code<nothing(HttpClientConnection)> dbg_before_submit_hook;

        #! The test hook that a request calls right before it checks whether its connection is ready (see
        #! dbgSetBeforeReadyCheckHook(); qore#9143): not readable by subclasses
        static *code<nothing(HttpClientConnection)> dbg_before_ready_check_hook;
    }

    #! Creates a new stream handle
    /** @param conn the connection to use for this stream
        @param request_timeout timeout for requests
        @param logger optional logger
        @param connect_timeout timeout for establishing a fresh connection
    */
    constructor(HttpClientConnection conn, timeout request_timeout = DefaultRequestTimeout,
            *LoggerInterface logger, timeout connect_timeout = DefaultConnectTimeout) {
        self.conn = conn;
        self.request_timeout = request_timeout;
        self.logger = logger;
        self.connect_timeout = connect_timeout;
    }

    #! Sets the maximum size of a response body that is returned whole, as received and as decoded
    /** @param max_size the maximum size in bytes; <= 0 means no limit

        @note
        - a value higher than the limit set with @ref limitMaxResponseBodySize(), or none, sets that limit
        - the maximum size is also that of a server-sent event if the events are parsed for a Queue (see
          @ref startSseStreaming() and @ref installSseState()); without one, an event can have 128 MiB; a larger event
          ends the stream with an \c SSE-EVENT-TOO-LARGE error item

        @see
        @ref HttpClientIo::HttpClientConnectionManagerOptions::max_response_body_size "max_response_body_size"
    */
    setMaxResponseBodySize(int max_size) {
        max_response_body_size = http_client_limit_body_size(max_size, max_response_body_size_limit);
    }

    #! Lowers the highest maximum size of a response body that the stream uses, and the current one to it
    /** A higher limit than the current one changes nothing: a limit is never raised or removed.  The limit applies to
        the bodies that the maximum size applies to, also to the one given to @ref requestWithBodyLimit().

        @param limit the limit in bytes, which must be positive

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @see @ref HttpClientConnectionManager::limitMaxResponseBodySize()

        @since HttpClientIo 1.57
    */
    limitMaxResponseBodySize(int limit) {
        max_response_body_size_limit = http_client_lower_body_size_limit(limit, max_response_body_size_limit);
        max_response_body_size = http_client_limit_body_size(max_response_body_size, max_response_body_size_limit);
    }

    #! Returns the maximum size of a response body that is returned whole, as received and as decoded
    /** @return the maximum size in bytes; <= 0 means no limit

        @see @ref setMaxResponseBodySize()
    */
    int getMaxResponseBodySize() {
        return max_response_body_size;
    }

    #! Sets the encoding assumed for text response bodies whose encoding is not determined otherwise
    /** @param encoding the assumed encoding

        @see @ref HttpClientIo::HttpClientConnectionManagerOptions::assume_encoding "assume_encoding"
    */
    setAssumedEncoding(string encoding) {
        assumed_encoding = encoding;
    }

    #! Sets whether a whole text response body is decoded to a string
    /** By default the body of a response returned by @ref request() or by the \c Future of the \c submitAsync*()
        methods is decoded by @ref normalizeResponseBody(): its content encoding is decompressed, and a text body is
        then converted to a string in its character encoding, without any byte order mark.  If text is not decoded,
        the body is returned as binary data after its content encoding is decompressed: the octets of the resource,
        which @ref decodeResponseText() can convert as the default would.

        @param decode @ref False to return response bodies as octets

        @since HttpClientIo 1.0
    */
    setDecodeText(bool decode) {
        decode_text = decode;
    }

    #! Returns @ref True if a whole text response body is decoded to a string; see @ref setDecodeText()
    /** @since HttpClientIo 1.0
    */
    bool getDecodeText() {
        return decode_text;
    }

    #! Sets the inactivity timeout of requests
    /** A request fails with \c HTTPCLIENT-TIMEOUT if no data is received on its connection for this time; see the
        \c io_timeout option of
        @ref HttpClientIo::HttpClientConnectionManagerOptions "HttpClientConnectionManagerOptions"

        @param io_timeout the inactivity timeout; 0 means no inactivity timeout

        @since HttpClientIo 1.0
    */
    setIoTimeout(timeout io_timeout) {
        self.io_timeout = io_timeout;
    }

    #! Returns the inactivity timeout of requests; 0 means no inactivity timeout
    /** @since HttpClientIo 1.0
    */
    timeout getIoTimeout() {
        return io_timeout;
    }

    #! Returns the time without data received on the connection of the stream since the given time
    /** @param since the time the wait started, on the wall clock; the time without data is never longer than the
        time since then

        @return the time in microseconds without data received on the connection

        @note The time since \a since is measured on the wall clock, which a change of the system clock affects; use
        @ref getInactiveTimeSince() with a time on the monotonic clock instead

        @since HttpClientIo 1.0
    */
    int getInactiveTime(date since) {
        return inactiveTime((now_us() - since).durationMicroseconds());
    }

    #! Returns the time without data received on the connection of the stream since the given time on the monotonic clock
    /** @param since_us the time the wait started on the monotonic clock in microseconds, as returned by
        @ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()"; the time without data is never longer than
        the time since then

        @return the time in microseconds without data received on the connection

        @since HttpClientIo 1.0
    */
    int getInactiveTimeSince(int since_us) {
        return inactiveTime(clock_get_monotonic_us() - since_us);
    }

    #! Returns the time without data received on the connection, at most the given time
    private int inactiveTime(int elapsed_us) {
        int idle_us = conn.getIdleTime();
        return idle_us < 0 || idle_us > elapsed_us ? elapsed_us : idle_us;
    }

    #! Sets whether the content encoding of a whole response body is decoded
    /** By default a body with a content coding (\c Content-Encoding) is decompressed; if not, the body is returned
        as received, as binary data; see the \c encoding_passthru option of
        @ref HttpClientIo::HttpClientConnectionManagerOptions "HttpClientConnectionManagerOptions"

        @param decode @ref False to return response bodies as received

        @since HttpClientIo 1.0
    */
    setDecodeContent(bool decode) {
        decode_content = decode;
    }

    #! Returns @ref True if the content encoding of a whole response body is decoded; see @ref setDecodeContent()
    /** @since HttpClientIo 1.0
    */
    bool getDecodeContent() {
        return decode_content;
    }

    #! Releases any unreleased stream reservation
    destructor() {
        releaseReservationIfHeld();
    }

    #! Ends a readiness wait that expired: gives up the stream's reservation and raises the error of the connect phase
    /** Readiness waits are bounded by the request's time, and the transport's own
        connect-phase deadline (armed with \c connect_timeout at connection
        creation) normally fails the connection first, making
        @ref HttpClientConnection::waitForReady() "waitForReady()" throw the
        transport error directly.  This backstop only runs when the wait itself
        expired.

        The stream's reservation is released, and the connection is not closed: the deadline belongs to the request,
        not to the connection, which keeps connecting, bounded by its own connect timeout; other requests can wait
        for it, and once it is ready, the connection manager's later requests use it (#6429, #6430).

        A transport error that the connection recorded by then is surfaced so protocol-specific connect failures
        (e.g. \c QUIC-HANDSHAKE-TIMEOUT) stay diagnosable and keep driving the connection manager's connection-error
        retry/fallback logic; otherwise the request ran out of its time in the connect phase, which is
        \c HTTPCLIENT-TIMEOUT for every protocol (#6427), and @ref requestDeadlineExpired() returns @ref True if the
        wait was bounded by the request's deadline.

        @param timeout_ms the time limit of the readiness wait, in milliseconds
        @param wait_start the start of the wait on the monotonic clock (see
        @ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()"), for the time waited that the error gives
        (qore#9143)

        @throw HTTPCLIENT-CANCELLED the stream was cancelled while it waited (see @ref cancel())
        @throw HTTPCLIENT-CONNECT-ERROR the connection failed with a transport-level
        error
        @throw SOCKET-SSL-ERROR the server certificate was refused; raised as it is (see
        @ref HttpClientConnection::waitForReady())
        @throw NETWORK-ACCESS-DENIED the @ref sandboxing "sandbox" denies the connection; raised as it is
        @throw FILESYSTEM-ACCESS-DENIED the @ref sandboxing "sandbox" denies the file of a UNIX domain socket

        @throw HTTPCLIENT-TIMEOUT no transport error was recorded; the readiness wait genuinely timed out; the
        description names the target and the time waited, and the argument has \c host, \c port, \c timeout_ms and
        \c waited_ms
    */
    private throwConnectWaitExpired(int timeout_ms, int wait_start) {
        # rounded up to milliseconds, as the limit of the wait is
        int waited_ms = (clock_get_monotonic_us() - wait_start + 999) / 1000;
        *hash<auto> err = conn.getPollOperation().getError();
        bool reserved;
        bool cancelled;
        {
            AutoLock al(lock);
            reserved = takeReservationLocked();
            cancelled = (state == HttpClientStreamState::Cancelled);
        }
        conn.releaseExpiredReservation(reserved);
        # a stream cancelled while it waited (see cancel()) reports the cancellation, as when the wait ends with the
        # connection ready
        if (cancelled) {
            throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
        }
        if (http_is_connection_error_raised_as_is(err)) {
            throw err.err, err.desc, err;
        }
        if (err) {
            throw "HTTPCLIENT-CONNECT-ERROR",
                sprintf("%s: %s", err.err ?? "UNKNOWN", err.desc ?? "unknown"), err;
        }
        if (ready_wait_deadline_bound) {
            request_deadline_expired = True;
        }
        hash<auto> h = getConnectWaitTimeout(timeout_ms, waited_ms);
        throw "HTTPCLIENT-TIMEOUT", h.desc, h.arg;
    }

    #! Returns the description and the argument of a timeout that ended the wait for the stream's connection
    /** The description names the target of the connection and the time waited, and the argument has \c host, \c port
        and \c timeout_ms; the connection manager gives the same timeout for an attempt whose connection error the
        time of the request ended (qore#7475); a host that can hold credentials is given as \c "<masked>", as in the
        connection errors (see get_masked_host())

        @param timeout_ms the time limit of the wait for the connection, in milliseconds
        @param waited_ms the time waited for the connection, in milliseconds, if known; if not, \a timeout_ms, the
        time of a wait that its limit ended (qore#9143)

        @return a hash with \c desc (the description) and \c arg (the argument), which has \c host, \c port,
        \c timeout_ms and \c waited_ms
    */
    hash<auto> getConnectWaitTimeout(int timeout_ms, *int waited_ms) {
        if (!exists waited_ms) {
            waited_ms = timeout_ms;
        }
        hash<HttpClientConnectionInfo> info = conn.getConnectionInfo();
        # a host that can hold credentials is masked, as in the connection errors (qore#8827)
        string host = get_masked_host(info.host);
        # a UNIX domain socket has no port
        string target = info.port ? sprintf("%s:%d", host, info.port) : host;
        return {
            "desc": sprintf("connection establishment timed out: the connection to %s was not established before the "
                "time of the request ran out (after a wait of %d ms)", target, waited_ms),
            "arg": {
                "host": host,
                "port": info.port,
                "timeout_ms": timeout_ms,
                "waited_ms": waited_ms,
            },
        };
    }

    #! Protocol-specific async request submission (subclasses must implement)
    /** Submits the request and returns a hash with the stream ID and a Future
        for the response. The Future is resolved by a C++ completion action on
        the I/O thread (PromiseAction for request/response, ChannelAction for
        streaming) — no user code runs on the I/O thread.

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)

        @return hash with "stream_id" (int) and "future" (Future)
    */
    abstract hash<auto> submitAsyncImpl(string method, string path, *hash<auto> headers,
        *data body);

    #! Protocol-specific async request submission with EventNotifier signaling
    /** Override in subclasses to use submitRequestWithNotifier (H1/H2) or
        registerStreamWithPromiseAndNotifier (H3).

        @return hash with "stream_id" (int) and "future" (Future)
    */
    abstract hash<auto> submitAsyncWithNotifierImpl(string method, string path,
        *hash<auto> headers, *data body, EventNotifier notifier);

    #! Returns the stream ID (NOTHING if not yet submitted)
    *int getStreamId() {
        return stream_id;
    }

    #! Returns the stream state
    HttpClientStreamState getState() {
        AutoLock al(lock);
        return state;
    }

    #! Returns True if the stream is complete or closed
    /** The last data and the end of a complete response can be unread then: a caller of @ref readData() reads until it
        gets the item with \c end_stream or \c error
    */
    bool isDone() {
        AutoLock al(lock);
        return state == HttpClientStreamState::Complete
            || state == HttpClientStreamState::Cancelled
            || state == HttpClientStreamState::Error;
    }

    #! Returns True if the stream is in error state
    bool hasError() {
        AutoLock al(lock);
        return exists error_info;
    }

    #! Returns error info if an error occurred
    *hash<auto> getError() {
        AutoLock al(lock);
        return error_info;
    }

    #! Returns the accumulated response hash (status_code, headers, trailers, protocol)
    /** Populated by concrete stream implementations as headers and completion
        events arrive. Intended for streaming callers that need header
        metadata after the item that brought it was read: @ref readData()
        returns the status and headers before any body data with HTTP/2 and
        HTTP/3, also when they arrive in the same event as the data; with
        HTTP/1.1, an item with body data does not carry header fields.

        @return response metadata hash, or NOTHING if no response info has
        been captured yet
    */
    *hash<auto> getResponse() {
        AutoLock al(lock);
        return response;
    }

    #! Decides whether a streaming \c readData() event coalesces the first
    #! response metadata with a body chunk that must be split.
    /** The HTTP/2 and HTTP/3 transports can deliver the response HEADERS and
        the first DATA frame in a single channel event when the server sends
        them in one packet (H2: one \c nghttp2 mem_recv batch; H3: the headers
        and data callbacks run in one \c read_pkt before completed streams are
        drained).  Consumers that validate the response from the @ref readData()
        return value — notably the WebSocket extended-CONNECT handshake, which
        checks the status code on the returned hash — must receive the response
        metadata as a standalone hash, not a raw body value.  When this method
        returns a value, the caller delivers the response hash (minus body and
        \c end_stream) first and defers the returned body to the next
        @ref readData() call, and the end of the stream, if the event carries
        it, to the call after that: the end is never returned before the body.

        Only the first response-bearing event qualifies: \c status_code is
        cloned into every streaming event, so the \a first_response flag (not
        the mere presence of \c status_code) distinguishes the response headers
        event from a mid-stream body chunk.

        @param rv the raw channel event hash pushed by the I/O thread
        @param first_response @ref True if no response metadata has been
        captured yet (i.e. this is the response headers event)

        @return the body value (\c string or \c binary) to deliver on the next
        @ref readData() call, or @ref nothing when the event should be delivered
        through the normal path
    */
    static *data getCoalescedDeferredBody(hash<auto> rv, bool first_response) {
        if (first_response && (rv.status_code || rv.headers) && rv.body) {
            return rv.body;
        }
        return NOTHING;
    }

    #! Appends body bytes split out by @ref getCoalescedDeferredBody() to an
    #! already-consumed initial body.
    /** If either side is binary, the result stays binary to avoid lossy string
        conversion of arbitrary streamed bytes.

        @param initial_body body already consumed by the caller, if any
        @param deferred_body body held by the stream handle for the next
               @ref readData() call

        @return the body value to pass to @ref installSseState() or
        @ref installFrameState()
    */
    static *data appendInitialBody(*data initial_body, data deferred_body) {
        if (!exists initial_body) {
            return deferred_body;
        }
        if (initial_body.typeCode() == NT_BINARY
                || deferred_body.typeCode() == NT_BINARY) {
            return binary(initial_body) + binary(deferred_body);
        }
        return initial_body + deferred_body;
    }

    #! Sets the deadline of the whole request that the stream belongs to
    /** A request made by @ref HttpClientConnectionManager is bounded by its timeout as a whole: the acquisition of
        its connection, the wait for the connection to become ready, and the wait for the response share one
        deadline (#6429).  The wait of @ref request() for the response and the waits for the connection to become
        ready (also in @ref submitAsync() and @ref startStreaming()) end at this deadline at the latest; a timeout
        error then states the request's timeout, and @ref requestDeadlineExpired() returns @ref True.  Sending data on
        a stream (@ref sendData()) is not bounded by it.

        @param deadline_us the deadline of the request on the monotonic clock, in microseconds, as returned by
        @ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()"; @ref nothing removes it
        @param limit the request's timeout, for error messages

        @since HttpClientIo 1.0
    */
    setRequestDeadline(*int deadline_us, *timeout limit) {
        request_deadline = deadline_us;
        request_limit = limit;
        # the flag belongs to the deadline
        request_deadline_expired = False;
    }

    #! Returns the deadline of the whole request that the stream belongs to, if any; see @ref setRequestDeadline()
    /** @return the deadline on the monotonic clock, in microseconds, as returned by
        @ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()", or @ref nothing

        @since HttpClientIo 1.0
    */
    *int getRequestDeadline() {
        return request_deadline;
    }

    #! Returns @ref True if a wait of the stream ended because the deadline of its request passed
    /** The connection manager does not send a request again once this is @ref True, whatever the clock says when it
        decides (#6429); see @ref setRequestDeadline()

        @since HttpClientIo 1.0
    */
    bool requestDeadlineExpired() {
        return request_deadline_expired;
    }

    #! Returns the time left until the request's deadline in milliseconds, rounded up, at least 1
    /** Rounded up, so that a wait for the returned time does not end before the deadline
    */
    private int getRequestDeadlineWaitMs() {
        int left_us = request_deadline - clock_get_monotonic_us();
        return left_us > 0 ? (left_us + 999) / 1000 : 1;
    }

    #! Returns True if a request has been submitted on this stream
    /** Also if the submission then failed, for example because the connection ended right after it: the request can
        have reached the server, and is sent again only if its method allows it.  A submission that is refused because
        of the method, the headers or the body changes nothing here (qore#10254)
    */
    bool isSubmitted() {
        return request_sent || exists stream_id;
    }

    #! Marks that a pending stream reservation is held on the connection
    /** Called by @ref HttpClientConnectionManager::acquireStream() after
        @ref HttpClientConnection::tryReserveStream() succeeds; the stream owns the reservation from then on.  It
        releases it exactly once: after the submit of its request returns, whether the submit succeeded or failed
        (a submitted request is counted as an active stream before the submit returns), when it abandons the request
        before submitting it (a failed start, an expired wait for the connection, @ref cancel()), or when the handle
        is destroyed without submitting.  The connection's submit releases no reservation (qore#7309), so a stream
        that is used again after its reservation was released (for example after a start on a connection that was
        not ready) does not release the reservation of another request.

        @param access the token of the module: reserved for the code of this module, used by
        @ref HttpClientConnectionManager::acquireStream() before the handle is returned to its user, so no other
        thread can access it yet; after that, the flag only changes from @ref True to @ref False (see
        @ref releaseReservationIfHeld())

        @throw PERMISSION-DENIED the caller is not the code of this module (a call on a handle in use would let the
        stream release a reservation that it does not hold, and give it its connection again; qore#9155)
    */
    markReservationHeld(*object access) {
        HttpClientStreamHandle::checkModuleAccess(access);
        reservation_held = True;
    }

    #! Sets if the connection must have TLS, as the URL of the request says; for the code of this module
    /** @param access the token of the module
        @param required @ref True for an \c https URL

        @throw PERMISSION-DENIED the caller is not the code of this module

        @since HttpClientIo 1.41
    */
    setTlsRequired(*object access, bool required) {
        HttpClientStreamHandle::checkModuleAccess(access);
        tls_required = required;
    }

    #! Sets the connection manager that made the stream; for the code of this module
    /** The stream holds its manager, whose destructor closes the connections, so that the connection of a stream stays
        open for it also when every other holder of the manager has released it.

        @param access the token of the module
        @param manager the connection manager

        @throw PERMISSION-DENIED the caller is not the code of this module
    */
    setManager(*object access, HttpClientConnectionManager manager) {
        HttpClientStreamHandle::checkModuleAccess(access);
        self.manager = manager;
    }

    #! Checks that the connection has TLS exactly if the URL of the request asks for it
    /** Called right before a request is submitted, whatever connection the manager gave the stream

        @throw HTTPCLIENT-TLS-MISMATCH the connection has TLS and the URL has the scheme \c http, or the other way
        round; nothing was sent

        @since HttpClientIo 1.41
    */
    private checkTls() {
        if (exists tls_required) {
            conn.checkTls(tls_required);
        }
    }

    #! Clears the reservation-held flag; for the code of this module, when it released the stream's reservation itself
    /** The stream then releases no reservation; see @ref markReservationHeld()

        @param access the token of the module

        @throw PERMISSION-DENIED the caller is not the code of this module (qore#9155)
    */
    markReservationReleased(*object access) {
        HttpClientStreamHandle::checkModuleAccess(access);
        AutoLock al(lock);
        takeReservationLocked();
    }

    #! Raises \c PERMISSION-DENIED unless the argument is the token of the module (qore#9155)
    private:internal static checkModuleAccess(*object access) {
        if (!access) {
            throw "PERMISSION-DENIED", "this method of an HTTP stream is reserved for the code of the HttpClientIo "
                "module";
        }
        HttpClientIoSocketAccess::check(access);
    }

    #! Marks that this stream's connection was reused from the pool
    /** Set by @ref HttpClientConnectionManager::acquireStream() when the
        connection was retrieved from the pool rather than freshly created.
        Used by the timeout retry logic to distinguish stale pooled connections
        (worth retrying) from fresh connections to slow/unreachable servers
        (not worth retrying).
    */
    markConnectionReused() {
        connection_reused = True;
    }

    #! Returns True if this stream's connection was reused from the pool
    bool wasConnectionReused() {
        return connection_reused;
    }

    #! Marks that this stream's connection carried a request before the stream took it from the pool
    /** Set by @ref HttpClientConnectionManager::acquireStream() (see @ref HttpClientConnection::hasCarriedRequest()):
        only such a connection can have been recycled by the server (qore#9143)

        @since HttpClientIo 1.4
    */
    markConnectionServed() {
        connection_served = True;
    }

    #! Returns True if this stream's connection carried a request before the stream took it from the pool
    /** @see @ref markConnectionServed()

        @since HttpClientIo 1.4
    */
    bool wasConnectionServed() {
        return connection_served;
    }

    #! Marks that this stream's connection was ready when the stream took it from the pool
    /** Set by @ref HttpClientConnectionManager::acquireStream(): the connection has shown that its protocol works,
        and an error of the stream is not a failure of the protocol (qore#9143)

        @since HttpClientIo 1.4
    */
    markConnectionReady() {
        connection_ready = True;
    }

    #! Returns True if this stream's connection was ready when the stream took it from the pool
    /** @see @ref markConnectionReady()

        @since HttpClientIo 1.4
    */
    bool wasConnectionReady() {
        return connection_ready;
    }

    #! Records the stream ID of a request just submitted on this stream
    /** @ref cancel() can run in another thread while the request is submitted; it finds no stream ID then, so it
        only marks the stream cancelled and leaves the request to the submitting thread.  The stream ID is therefore
        recorded under the lock that @ref cancel() takes, and if the stream was cancelled in the meantime, the
        submitting thread cancels the request with @ref cancelSubmittedRequest().

        The submitted request is counted as an active stream of the connection, so the stream's reservation is
        released here, once, under the same lock (no submit releases a reservation, qore#7309).

        @param sid the stream ID of the submitted request

        @return @ref True if the stream was cancelled while its request was submitted
    */
    private bool recordSubmittedStream(int sid) {
        bool cancelled;
        *code<nothing()> cb;
        # nobody can take the response if the thread is stopped here (qore#9806)
        on_error defer_thread_cancel(sub () { abandonSubmittedRequest(sid); });
        {
            try {
                lock.lock();
            } catch (hash<ExceptionInfo> ex) {
                lockSubmittedStream(sid);
            }
            on_exit lock.unlock();
            stream_id = sid;
            cancelled = state == HttpClientStreamState::Cancelled;
            cb = remove submitted_callback;
            # as releaseReservationIfHeldLocked(): the release takes only the leaf reservation lock of the connection
            if (reservation_held) {
                reservation_held = False;
                conn.releaseStreamReservation();
            }
        }
        # the connection carried a request, also one that was cancelled while it was submitted (qore#9143)
        conn.markRequestCarried();
        # the request is on a connection that is established (qore#7274); the callback runs outside the lock
        if (cb && !cancelled) {
            try {
                cb();
            } catch (hash<ExceptionInfo> ex) {
                if (logger) {
                    logger.error("the callback of a submitted request raised an exception: %s",
                        log_get_masked_exception_summary(ex));
                }
            }
        }
        return cancelled;
    }

    #! Abandons a submitted request whose submission was stopped by an exception, such as \c PROGRAM-INTERRUPTED
    /** The reservation is released, and the request is cancelled, as its caller gets no stream to read the response
        from; otherwise the request would use the connection until the server answers (qore#9806)

        @param sid the stream ID of the submitted request
    */
    private:internal abandonSubmittedRequest(int sid) {
        {
            AutoLock al(lock);
            stream_id = sid;
            state = HttpClientStreamState::Cancelled;
            releaseReservationIfHeldLocked();
        }
        cancelSubmittedRequest();
    }

    #! Takes @ref lock for @ref recordSubmittedStream() in a thread that has been cancelled
    /** Such a thread gets no lock, but the stream must know its request, as its destructor releases what the connection
        keeps for it.  The cancellation is therefore deferred for the lock; it is not deferred for a restricted caller,
        whose request is dropped here instead.

        @throw THREAD-CANCELLED the lock cannot be taken; the request has been cancelled
    */
    private lockSubmittedStream(int sid) {
        try {
            defer_thread_cancel(sub () {
                lock.lock();
            });
        } catch (hash<ExceptionInfo> ex) {
            dropUnrecordedRequest(sid);
            rethrow;
        }
    }

    #! Cancels a submitted request whose stream ID this stream does not have
    private dropUnrecordedRequest(int sid) {
        try {
            conn.cancelRequest(sid);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "cancel stream %d failed: %s", sid, log_get_masked_exception_summary(ex));
        }
    }

    #! Sets the code that is called once when a request has been submitted on the stream
    /** A request can be submitted only on a connection that is established (connected, and with the TLS handshake
        made for HTTPS), so the call tells that a connection of the stream's connection manager was made
        successfully; it does not tell whether the request succeeds.  The code is called once, in the thread that
        submitted the request, outside of any lock of the stream; an exception that it raises is logged and ignored.
        It is not called for a request that was cancelled while it was submitted.

        @param cb the code to call, or @ref nothing to remove it

        @note Internal API: used by @ref HttpClientConnectionManager::setFirstConnectionCallback()

        @since HttpClientIo 1.0
    */
    setSubmittedCallback(*code<nothing()> cb) {
        AutoLock al(lock);
        submitted_callback = cb;
    }

    #! Ends a submission started on this stream
    /** Called when a submission ends, whatever its result.  A submission that recorded no stream ID (it failed, was
        refused, or its wait for the connection ended) returns the stream to @ref HttpClientStreamState::Pending
        "Pending", so that it can be used again; this is done in the same critical section that ends the submission,
        so that another request cannot take the stream before the submission has ended (qore#7309).  A stream
        cancelled during such a submission stays cancelled, and its reservation is released here, as @ref cancel() left
        it to the submitting thread.

        This is the cleanup of the submission: it runs with a pending cancellation of the thread deferred, as a
        submission that a cancellation ends (in its wait for the connection, qore#8883) must leave the stream usable
    */
    private endSubmission() {
        defer_thread_cancel(sub () { endSubmissionIntern(); });
    }

    #! Ends a submission started on this stream, see endSubmission()
    /** Not visible to subclasses: defer_thread_cancel() calls it, and an override in a subclass in a restricted
        Program could not be called there
    */
    private:internal endSubmissionIntern() {
        bool release;
        {
            AutoLock al(lock);
            submitting = False;
            if (!exists stream_id) {
                if (state == HttpClientStreamState::Open) {
                    state = HttpClientStreamState::Pending;
                } else if (state == HttpClientStreamState::Cancelled) {
                    release = takeReservationLocked();
                }
            }
        }
        if (release) {
            conn.releaseStreamReservation();
        }
    }

    #! Cancels a request whose stream was cancelled while the request was submitted
    /** @see recordSubmittedStream()
    */
    private cancelSubmittedRequest() {
        log(LoggerLevel::DEBUG, "cancelling stream %d, which was cancelled while its request was submitted",
            stream_id);
        try {
            conn.cancelRequest(stream_id);
        } catch (hash<ExceptionInfo> ex) {
            # a cancel that does not reach the peer leaves it streaming into a stream nobody is reading
            log(LoggerLevel::WARN, "cancel stream %d failed: %s", stream_id, log_get_masked_exception_summary(ex));
        }
    }

    #! Raises \c HTTPCLIENT-CANCELLED for a streaming request whose stream was cancelled while it was submitted
    /** The request is cancelled first; see @ref recordSubmittedStream().

        @throw HTTPCLIENT-CANCELLED always
    */
    private throwCancelledOnSubmission() {
        cancelSubmittedRequest();
        throw "HTTPCLIENT-CANCELLED", "stream was cancelled while its request was submitted";
    }

    #! Releases the stream reservation if one is held
    /** Releases the reservation once, after the submit of a request (on success or failure) and on every path that
        abandons the request (timeout, cancel, error), so \c pending_stream_count is freed promptly even if the handle
        is retained by the caller; a later call releases nothing (qore#7309)

        @note must not be called with @ref lock held; see @ref releaseReservationIfHeldLocked()
    */
    private releaseReservationIfHeld() {
        # the flag only changes from True to False once the handle is in use (see markReservationHeld()), so a
        # reservation that is not held needs no lock: the release after the submit and the one of the destructor are
        # on the path of every request
        if (reservation_held) {
            # a stream that is stopped by an interrupt or a sandbox limit gets here with an exception, and the lock
            # would raise it again: the reservation would then be lost for every user of the connection (qore#9806)
            defer_thread_cancel(sub () { releaseReservationIntern(); });
        }
    }

    #! Ends a submission that raises an exception: releases the reservation, and cancels the request if it was submitted
    /** The caller gets no stream to read the response from, for example when it is interrupted right after the submit,
        and the request would use the connection until the server answers (qore#9806)
    */
    private endFailedSubmission() {
        releaseReservationIfHeld();
        if (exists stream_id) {
            cancel();
        }
    }

    #! Releases the stream reservation if one is held; see @ref releaseReservationIfHeld()
    private:internal releaseReservationIntern() {
        AutoLock al(lock);
        releaseReservationIfHeldLocked();
    }

    #! Releases the stream reservation if one is held; the caller holds @ref lock
    /** As @ref releaseReservationIfHeld(); the release takes only the reservation lock of the C++ connection, a leaf
        lock
    */
    private releaseReservationIfHeldLocked() {
        if (takeReservationLocked()) {
            conn.releaseStreamReservation();
        }
    }

    #! Takes the stream's reservation for a release: returns @ref True if it was held and clears it; the caller holds
    #! @ref lock
    private:internal bool takeReservationLocked() {
        bool held = reservation_held;
        reservation_held = False;
        # a stream that gives up its reservation before it submitted a request does not hold its connection any more
        if (held && !exists stream_id) {
            released_unsent = True;
        }
        return held;
    }

    #! Raises \c HTTPCLIENT-NOT-READY for a failed notifier-mode submission when the connection takes no request
    /** Nothing is raised for a request that was submitted before the submission failed (see @ref isSubmitted()): it can
        have reached the server, and the caller must not take it for one that was not sent (qore#10254).

        If the connection can take no request any more, the request failed because the connection is not
        ready, and callers acquire another connection, as they do for a connection that is still connecting.  An
        HTTP/3 connection whose peer sent GOAWAY, for example, refuses every new stream from the moment the
        GOAWAY is read, before the I/O thread marks the connection draining.  The poll operation records a
        refusal at once, while the connection's own state is updated later on the I/O thread, so both are
        checked.

        Returns if the request was sent or the connection can still take requests; the caller then rethrows the
        original exception.

        @param ex the exception that the submission raised; its code and description are given in the argument
        of the \c HTTPCLIENT-NOT-READY exception (see @ref getNotReadyArg())

        @throw HTTPCLIENT-NOT-READY the connection takes no request
    */
    private checkSubmissionRefused(hash<ExceptionInfo> ex) {
        if (isSubmitted()) {
            return;
        }
        HttpClientPollOperation op = conn.getPollOperation();
        if (conn.isReady() && !op.isClosed() && !op.hasError()) {
            return;
        }
        throw "HTTPCLIENT-NOT-READY", sprintf("the connection refused the request: %s: %s", ex.err, ex.desc),
            getNotReadyArg(ex);
    }

    #! Returns the argument of an \c HTTPCLIENT-NOT-READY exception of this stream
    /** The argument gives:
        - \c connection_ended: @ref True if the connection was ready when this stream took it from the pool and
          takes no request any more (it is draining after a GOAWAY, it is closed, or its I/O failed); @ref False if it
          is busy or still connecting
        - \c connection_reused: @ref True if the connection had been used before this stream took it (see
          @ref wasConnectionReused())
        - \c connection_served: @ref True if the connection carried a request before this stream took it (see
          @ref wasConnectionServed()); only such a connection can have been recycled by the server
        - \c err and \c desc: the code and description of the exception that the submission raised, if any

        A caller that acquires a connection again for the request bounds these attempts when the connection ended
        (qore#9143); see @ref HttpClientIo::MaxRecycledResends

        @param ex the exception that the submission raised, if any
    */
    private hash<auto> getNotReadyArg(*hash<ExceptionInfo> ex) {
        hash<auto> rv = {};
        rv.connection_ended = connection_ready
            && (conn.getConnectionState() != HttpClientConnectionState::Ready || conn.getPollOperation().hasError());
        rv.connection_reused = wasConnectionReused();
        rv.connection_served = connection_served;
        if (ex) {
            rv.err = ex.err;
            rv.desc = ex.desc;
        }
        return rv;
    }

    #! Sets trailers that end the request body of a streaming-send request
    /** Implemented for HTTP/1.1 (chunked-transfer trailers), HTTP/2, and HTTP/3; the trailers are sent when
        \c sendData() is called with \c end_stream = \c True

        @param trailers map of trailer header name to value; pass \c NOTHING to clear

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED the protocol of the stream does not support request trailers
        @throw HTTPCLIENT-STATE-ERROR the request body of an HTTP/1.1 stream has ended

        @since HttpClientIo 1.0
    */
    setTrailers(*hash<string, string> trailers) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED", sprintf("request trailers are not supported for %s streams",
            conn.getProtocol());
    }

    #! Returns the underlying connection
    /** Code that a sandbox restricts and whose %Program does not own the connection manager gets the connection of its
        request only as a view (see getConnectionView()): the pool gives the connection to the manager's other requests,
        which the code must not act on (qore#7570)

        @note The stream handle keeps its connection manager, the connection does not: the connection is closed when the
        manager is deleted (see @ref HttpClientConnectionManager), unless its socket was taken over (see
        @ref HttpClientConnection::getSocket())

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the connection manager;
        use getConnectionView()
    */
    HttpClientConnection getConnection() {
        if (HttpClientIoSocketAccess::callerIsRestrictedNonOwner(conn)) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot take the connection of a request of a "
                "connection manager that it does not own; use getConnectionView()";
        }
        return conn;
    }

    #! Returns a view of the underlying connection that is valid while the request of this stream is active
    /** For code that a sandbox restricts and whose %Program does not own the connection manager, the view refuses its
        calls once the request has ended, because the pool then gives the connection to other requests; for other
        code it is never ended (see @ref HttpClientConnectionView) (qore#7570)

        @since HttpClientIo 1.0
    */
    HttpClientConnectionView getConnectionView() {
        return HttpClientIoSocketAccess::newView(conn, self,
            HttpClientIoSocketAccess::callerIsRestrictedNonOwner(conn), SandboxManager::getCallerProgramId());
    }

    #! Waits for the connection of a stream whose request has not been started to become ready
    /** The wait of @ref startStreaming() and the other request methods for the connection, made before the request is
        started: with the time of the request (see @ref setRequestDeadline()) and the same errors, so that a caller can
        act on the connection once it is established (for example read its TLS exporter value with
        @ref getTlsExporter()) and before its request is sent; the request method then finds the connection ready.

        @throw HTTPCLIENT-STATE-ERROR the request of the stream was started already
        @throw HTTPCLIENT-CANCELLED the stream was cancelled while it waited (see @ref cancel())
        @throw HTTPCLIENT-TIMEOUT the connection was not established in the time of the request; the stream's
        reservation is released, as by @ref startStreaming()
        @throw HTTPCLIENT-CONNECT-ERROR the connection failed with a transport-level error, as for
        @ref startStreaming()

        @since HttpClientIo 1.2 (qore#9155)
    */
    waitForConnection() {
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR", sprintf("the request of the stream was started already: state=%y",
                    state);
            }
        }
        if (!conn.isReady()) {
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            if (!conn.waitForReady(timeout_ms: ready_wait)) {
                throwConnectWaitExpired(ready_wait, wait_start);
            }
        }
        AutoLock al(lock);
        if (state != HttpClientStreamState::Pending) {
            throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
        }
    }

    #! Returns @ref True if the connection of the stream is secured with TLS (an HTTP/3 connection always is)
    /** A read-only accessor of the connection of the stream's own request (qore#9155)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection manager, and
        the stream does not hold its connection for its own request (see @ref checkTlsInfoAccess())

        @since HttpClientIo 1.2
    */
    bool isSecure() {
        return readTlsInfo(auto sub () { return getStreamSocketIntern().isSecure(); });
    }

    #! Returns the name of the TLS cipher of the connection of the stream, or @ref nothing for a plain connection
    /** A read-only accessor of the connection of the stream's own request (qore#9155)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection manager, and
        the stream does not hold its connection for its own request (see @ref checkTlsInfoAccess())

        @since HttpClientIo 1.2
    */
    *string getSSLCipherName() {
        return readTlsInfo(auto sub () { return getStreamSocketIntern().getSSLCipherName(); });
    }

    #! Returns the TLS protocol version of the connection of the stream, or @ref nothing for a plain connection
    /** A read-only accessor of the connection of the stream's own request (qore#9155)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection manager, and
        the stream does not hold its connection for its own request (see @ref checkTlsInfoAccess())

        @since HttpClientIo 1.2
    */
    *string getSSLCipherVersion() {
        return readTlsInfo(auto sub () { return getStreamSocketIntern().getSSLCipherVersion(); });
    }

    #! Returns an exporter value of the TLS connection (or of the QUIC session) of the stream (RFC 5705, RFC 8446)
    /** @par Example:
        @code{.py}
# the tls-exporter channel binding of RFC 9266: an empty context
stream.waitForConnection();
binary cb = stream.getTlsExporter("EXPORTER-Channel-Binding", 32, binary());
        @endcode

        The value that the server derives from its end of the same connection: see
        @ref Qore::Socket::getTlsExporter() "Socket::getTlsExporter()" for HTTP/1.1 and HTTP/2, and
        @ref Qore::Socket::getQuicTlsExporter() "Socket::getQuicTlsExporter()" for HTTP/3, whose value is that of the
        QUIC session of the connection.  The value belongs to the connection, not to the stream: on an HTTP/2 or HTTP/3
        connection that the connection manager shares, the holder of a stream reads the value of a connection that
        also carries the requests of other callers, which have the same value.  A pooled connection of any protocol,
        HTTP/1.1 included, also goes back to the pool once the stream's request has ended, and serves the manager's
        later requests, including those of the code that owns the manager, with the same value: the value is not
        private to the stream's request.  The connection must be established (see @ref waitForConnection()).  A
        read-only accessor of the connection of the stream's own request (qore#9155).

        @param label the label of the value; see @ref Qore::Socket::getTlsExporter() "Socket::getTlsExporter()"
        @param length the length of the value in bytes, from 1 to 1024
        @param ctx an optional context; RFC 9266 channel binding uses an empty context (\c binary())

        @return the exporter value, \a length bytes long

        @throw TLS-EXPORTER-ARG-ERROR invalid \a label, \a length or \a ctx
        @throw TLS-EXPORTER-ERROR the connection has no TLS (a plain connection), its handshake is not complete, or
        its QUIC session is not open; any other reason that the methods of the socket give
        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection manager, and
        the stream does not hold its connection for its own request (see @ref checkTlsInfoAccess())

        @since HttpClientIo 1.2
    */
    binary getTlsExporter(string label, int length, *binary ctx) {
        return readTlsInfo(auto sub () { return getStreamSocketIntern().getTlsExporter(label, length, ctx); });
    }

    #! Closes the connection of a stream whose request was not started, and cancels the stream (qore#9155)
    /** @par Example:
        @code{.py}
stream.waitForConnection();
if (!checkBinding(stream.getTlsExporter("EXPORTER-Channel-Binding", 32, binary()))) {
    # the connection is not used for any request
    stream.abandonConnection("the channel binding of the connection was refused");
    throw "BINDING-ERROR", "...";
}
        @endcode

        For a caller that decides, once the connection is established (see @ref waitForConnection()), not to send its
        request on it.  The connection is closed, also for the other streams of an HTTP/2 or HTTP/3 connection; its
        connection manager records the close with \a reason (the \c recent_closes of
        @ref HttpClientConnectionManager::getStats()), and gives the connection to no other request: it is marked
        closed before anything of its close that can fail.  The stream is cancelled first, in the same hold of its lock
        as the checks of this method, and keeps its reservation until the connection is closed: a concurrent
        @ref cancel() or expiry of its wait for the connection releases nothing, and the connection serves no other
        request before it is closed; the reservation is released then, also if the close raised an error.

        @param reason why the connection is closed, for the record of its close

        @throw HTTPCLIENT-STATE-ERROR the request of the stream was started, or the stream was cancelled
        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection manager, and
        the stream does not hold its connection (see @ref checkTlsInfoAccess())

        @since HttpClientIo 1.2
    */
    abandonConnection(string reason) {
        bool restricted = HttpClientIoSocketAccess::callerIsRestrictedNonOwner(conn);
        # the check and the end of the stream's claim to its connection are made in one hold of the lock that every
        # release of the reservation takes: the stream is cancelled, and keeps its reservation until the connection is
        # closed, so that a concurrent cancel() or expiry finds the stream cancelled and releases nothing, and the
        # connection serves no other request meanwhile; only the connection's own lock and its manager's are taken
        # after, without this lock
        bool held;
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending || submitting) {
                throw "HTTPCLIENT-STATE-ERROR", sprintf("the request of the stream was started, or the stream was "
                    "cancelled: state=%y", state);
            }
            if (restricted && (released_unsent || request_ended)) {
                throw "PERMISSION-DENIED", "this HTTP stream does not hold its connection for its own request (it "
                    "released the connection before a request was sent): code that a sandbox restricts closes the "
                    "pooled connection of a connection manager that it does not own only for its own request";
            }
            state = HttpClientStreamState::Cancelled;
            held = takeReservationLocked();
        }
        # the reservation is released once the connection is closed, also if the close raised an error
        on_exit {
            if (held) {
                conn.releaseStreamReservation();
            }
        }
        HttpClientIoSocketAccess::closeWithReason(conn, reason);
    }

    #! Refuses the TLS accessors of the stream to restricted code that does not own the connection manager when the
    #! stream does not hold its connection for its own request (qore#9155)
    /** The stream holds its connection while it holds the reservation that the connection manager took for it (from
        @ref HttpClientConnectionManager::acquireStream() until its request is submitted), and while its request is
        active.  Once its request has ended (or it was cancelled), or once it released its reservation without
        submitting a request (its wait for the connection expired, see @ref waitForConnection(), its start failed, or
        it was cancelled), the connection can serve other requests, whose connection restricted code does not reach;
        this is recorded for good, also if the stream is used for a request later.

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the connection manager, and
        the stream does not hold its connection
    */
    private final checkTlsInfoAccess() {
        checkOwnConnection("reads the TLS information of");
    }

    #! Returns a value of the TLS information of the stream's connection, read with @ref checkTlsInfoAccess() before
    #! and after (qore#9155)
    /** The marks that end the stream's claim to its connection are never cleared, so a stream that holds its
        connection after the read held it during the read: a value that a concurrent release of the reservation (an
        expiry or a cancel() in another thread) made the value of a connection of other requests is not returned

        @param read the code that reads the value
    */
    private final auto readTlsInfo(code read) {
        checkTlsInfoAccess();
        auto rv = read();
        checkTlsInfoAccess();
        return rv;
    }

    #! Raises \c PERMISSION-DENIED for restricted code that does not own the connection manager when the stream does
    #! not hold its connection for its own request; see @ref checkTlsInfoAccess() (qore#9155)
    /** @param what what the code does with the connection, for the error
    */
    private:internal checkOwnConnection(string what) {
        if (!HttpClientIoSocketAccess::callerIsRestrictedNonOwner(conn)) {
            return;
        }
        bool released;
        {
            AutoLock al(lock);
            released = released_unsent;
        }
        if (released || HttpClientIoSocketAccess::streamEnded(self)) {
            throw "PERMISSION-DENIED", sprintf("this HTTP stream does not hold its connection for its own request (its "
                "request ended, or it released the connection before a request was sent): code that a sandbox "
                "restricts %s the pooled connection of a connection manager that it does not own only for its own "
                "request", what);
        }
    }

    #! Returns the socket of the stream's connection for the read-only accessors of this class; never given out
    private:internal Socket getStreamSocketIntern() {
        return HttpClientIoSocketAccess::socketOf(conn.getPollOperation());
    }

    #! Returns @ref True if the stream gave up the reservation of its connection before it sent a request (qore#9155)
    /** Set for good when the stream released its reservation without a stream ID (its wait for the connection expired,
        its start failed, it was cancelled or abandoned its connection): the connection may serve other requests
        from then on, which the code of the stream does not reach (see @ref checkTlsInfoAccess() and
        @ref HttpClientConnectionView::isActive())

        @param access the token of the module (see HttpClientIoSocketAccess)
    */
    final bool releasedUnsentFor(object access) {
        HttpClientIoSocketAccess::check(access);
        AutoLock al(lock);
        return released_unsent;
    }

    #! Returns @ref True if the request of the stream has ended: it is done, or its response was delivered (qore#7570)
    /** The state of the stream is updated by the calls that read it, so a request that returned its response through
        its Future (@ref HttpClientRequestPollOperation) is marked ended by that operation

        @param access the token of the module (see HttpClientIoSocketAccess)
    */
    final bool isEndedFor(object access) {
        HttpClientIoSocketAccess::check(access);
        *Future f;
        {
            AutoLock al(lock);
            if (request_ended || state == HttpClientStreamState::Complete
                    || state == HttpClientStreamState::Cancelled || state == HttpClientStreamState::Error) {
                return True;
            }
            f = ended_future;
        }
        return f && f.isDone();
    }

    #! Records that the request of the stream has ended (qore#7570)
    /** @param access the token of the module (see HttpClientIoSocketAccess)
    */
    final markEndedFor(object access) {
        HttpClientIoSocketAccess::check(access);
        AutoLock al(lock);
        request_ended = True;
    }

    #! Returns the underlying connection for the code of this module, which acts for the stream itself (qore#7570)
    final HttpClientConnection getConnectionFor(object access) {
        HttpClientIoSocketAccess::check(access);
        return conn;
    }

    #! Returns the time to wait for the connection of the stream to become ready
    /** The request timeout if set; without a request timeout (0 means no deadline), the connection's own connect
        deadline ends the wait, and the wait is bounded by twice the connect timeout
    */
    private timeout getConnectWait() {
        return request_timeout > 0 ? request_timeout : connect_timeout * 2;
    }

    #! Returns the time to wait for the connection of the stream to become ready
    /** As @ref getConnectWait(), and at most the time left until the deadline of the whole request, if any (see
        @ref setRequestDeadline()); at least 1 ms, so that a wait whose deadline has passed returns at once
    */
    private timeout getReadyWait() {
        timeout wait = getConnectWait();
        ready_wait_deadline_bound = False;
        if (request_deadline) {
            int remaining = getRequestDeadlineWaitMs();
            if (!wait || remaining <= wait) {
                wait = remaining;
                ready_wait_deadline_bound = True;
            }
        }
        return wait;
    }

    #! Waits for the response of a request
    /** @param f the Future of the response
        @param end_us the overall deadline, if any, on the monotonic clock in microseconds
        @param wait_timeout the overall timeout, for the error message
        @param submitted the time the request was submitted, on the monotonic clock in microseconds
        @param deadline_bound @ref True if \a end_us is the deadline of the stream's request; its expiry then sets
        @ref request_deadline_expired

        @return the response

        @throw HTTPCLIENT-TIMEOUT the response was not received before the deadline, or no data was received on the
        connection for the inactivity timeout; the stream is canceled
    */
    private auto waitForResponse(Future f, *int end_us, timeout wait_timeout, int submitted,
            bool deadline_bound = False) {
        while (True) {
            # the wait is bounded by the deadline and by the inactivity timeout, if any; 0 waits indefinitely; as in
            # getResponseWaitUs(), inline: this is the path of every synchronous request
            int wait_us = 0;
            if (end_us) {
                wait_us = end_us - clock_get_monotonic_us();
                if (wait_us <= 0) {
                    # a response wait that ended at the request's deadline (#6429); not an inactivity timeout
                    if (deadline_bound) {
                        request_deadline_expired = True;
                    }
                    string detail = HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(self);
                    HttpClientIoSocketAccess::retireTimedOutStream(self);
                    cancel();
                    throw "HTTPCLIENT-TIMEOUT", sprintf("request timed out after %d ms%s", wait_timeout, detail);
                }
            }
            if (io_timeout > 0) {
                int io_us = io_timeout * 1000 - getInactiveTimeSince(submitted);
                if (io_us <= 0) {
                    string detail = HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(self);
                    HttpClientIoSocketAccess::retireTimedOutStream(self);
                    cancel();
                    throw "HTTPCLIENT-TIMEOUT", sprintf("no data received for %d ms (io_timeout)%s", io_timeout,
                        detail);
                }
                if (!wait_us || io_us < wait_us) {
                    wait_us = io_us;
                }
            }
            try {
                # rounded up, at least 1ms: a timeout of 0 means an infinite wait
                return f.get(wait_us ? (wait_us + 999) / 1000 : 0);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "FUTURE-TIMEOUT") {
                    rethrow;
                }
            }
        }
    }

    #! Returns the time for the next wait for the response of a request, in microseconds; 0 means no limit
    /** The wait is bounded by the deadline and by the inactivity timeout, if any, as in @ref waitForResponse(), which
        makes the same computation inline

        @param end_us the overall deadline, if any, on the monotonic clock in microseconds
        @param wait_timeout the overall timeout, for the error message
        @param submitted the time the request was submitted, on the monotonic clock in microseconds
        @param deadline_bound @ref True if \a end_us is the deadline of the stream's request; its expiry then sets
        @ref request_deadline_expired

        @throw HTTPCLIENT-TIMEOUT the deadline has passed, or no data was received on the connection for the
        inactivity timeout; the stream is canceled
    */
    private int getResponseWaitUs(*int end_us, timeout wait_timeout, int submitted, bool deadline_bound) {
        int wait_us = 0;
        if (end_us) {
            wait_us = end_us - clock_get_monotonic_us();
            if (wait_us <= 0) {
                # a response wait that ended at the request's deadline (#6429); not an inactivity timeout
                if (deadline_bound) {
                    request_deadline_expired = True;
                }
                string detail = HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(self);
                HttpClientIoSocketAccess::retireTimedOutStream(self);
                cancel();
                throw "HTTPCLIENT-TIMEOUT", sprintf("request timed out after %d ms%s", wait_timeout, detail);
            }
        }
        if (io_timeout > 0) {
            int io_us = io_timeout * 1000 - getInactiveTimeSince(submitted);
            if (io_us <= 0) {
                string detail = HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(self);
                HttpClientIoSocketAccess::retireTimedOutStream(self);
                cancel();
                throw "HTTPCLIENT-TIMEOUT", sprintf("no data received for %d ms (io_timeout)%s", io_timeout, detail);
            }
            if (!wait_us || io_us < wait_us) {
                wait_us = io_us;
            }
        }
        return wait_us;
    }

    #! Performs a synchronous request and returns the response
    /** @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param timeout_ms request timeout (uses default if not specified)

        @return the response hash with status_code, headers, body

        @throw HTTPCLIENT-REQUEST-ERROR if the request fails; the description gives the error of the request, and the
        argument is that of the error (such as the start of an invalid status line of the response)
        @throw HTTPCLIENT-CANCELLED the stream was cancelled (see @ref cancel()), also while the request waited for its
        connection to become ready, when the wait ended with the connection ready or expired; the stream's reservation
        is kept until the wait ends (a connection error that ends the wait is raised as it is)
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-STATE-ERROR the stream is in use (another request was made on it) or has ended; a stream whose
        request was not submitted (its wait for the connection expired, or its submit failed) can be used again
        @throw HTTPCLIENT-TIMEOUT if the request times out, also while it waits for its connection to become ready
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the maximum response body size, as
        received or as decoded
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream keeps its reservation and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream

        @note Other requests can wait for the same connection while it connects (see
        @ref HttpClientConnectionManager::acquireStream()), each with its own timeout: a request whose time runs out
        gives up only its own stream, and the connection is not closed: it keeps connecting, bounded by its connect
        timeout, and once ready, it is used by later requests. After submission, an HTTP/2 response timeout
        retires the connection from the pool. Other active streams can finish on that connection (qore#7053).
    */
    hash<auto> request(string method, string path, *hash<auto> headers, *data body,
            *timeout timeout_ms) {
        conn.checkRequestBody(method, headers, body);
        # 0 means no overall deadline
        timeout wait_timeout = timeout_ms ?? request_timeout;
        # the waits of this call are on the monotonic clock, so that a step of the wall clock cannot end them early or
        # late
        *int end_time = wait_timeout > 0 ? clock_get_monotonic_us() + wait_timeout * 1000 : NOTHING;
        # the deadline of the whole request, if earlier, ends the waits; the error then states the request's timeout
        # (#6429)
        bool deadline_bound = False;
        if (request_deadline) {
            if (!end_time || request_deadline <= end_time) {
                end_time = request_deadline;
                deadline_bound = True;
                if (request_limit) {
                    wait_timeout = request_limit;
                }
            }
        }

        # the stream is in use from now on, also while it waits for its connection: a cancel leaves the reservation to
        # this thread (see cancel()), and another request on the stream is refused (qore#7309)
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR", sprintf("cannot submit request in state: %y", state);
            }
            state = HttpClientStreamState::Open;
            submitting = True;
            request_sent = False;
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        # test hook (a debug build of the library only; see dbgSetBeforeReadyCheckHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_ready_check_hook) {
            try {
                dbg_before_ready_check_hook(conn);
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "the before-ready-check test hook raised an exception: %s",
                    log_get_masked_exception_string(ex));
            }
        }
        # Wait for connection to become ready
        if (!conn.isReady()) {
            log(LoggerLevel::DEBUG, "request waits for its connection: %s %s",
                method, http_client_diagnostic_target(path));
            # The connect_timeout contract is enforced by the transport itself:
            # every protocol connection arms its own connect-phase deadline with
            # connect_timeout at creation (e.g. the QUIC handshake deadline that
            # raises QUIC-HANDSHAKE-TIMEOUT in continuePoll()), closes itself,
            # and waitForReady() then throws HTTPCLIENT-CONNECT-ERROR carrying
            # the transport error.  This wait must therefore be bounded only by
            # the overall request budget: bounding it by connect_timeout races
            # the transport's identical deadline, and winning that race aborts
            # the poll op before it can generate its diagnosable error --
            # protocol-specific connect failures would be masked by a generic
            # timeout and the connection manager's connection-error
            # retry/fallback logic would never fire.
            # without an overall deadline, the transport's own connect deadline ends the wait
            # rounded up to milliseconds, so that the wait does not end before the deadline
            int remaining_ms = end_time
                ? (end_time - clock_get_monotonic_us() + 999) / 1000
                : connect_timeout * 2;
            ready_wait_deadline_bound = deadline_bound;
            int wait_start = clock_get_monotonic_us();
            # a connection error ends the wait with an exception; the stream can be used again (see endSubmission()),
            # and its reservation stays with it
            if (remaining_ms <= 0 || !conn.waitForReady(timeout_ms: remaining_ms)) {
                # the stream can be used again; its reservation is released, and the connection keeps connecting for
                # other waiters (#6429, #6430)
                throwConnectWaitExpired(remaining_ms > 0 ? remaining_ms : 0, wait_start);
            }

            # Check stream state — cancel may have fired during connection wait; without a wait, a cancel made from
            # now on is one made while the request is submitted, which recordSubmittedStream() reports
            {
                AutoLock al(lock);
                if (state != HttpClientStreamState::Open) {
                    releaseReservationIfHeldLocked();
                    throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
                }
            }
        }

        # Submit request — returns {stream_id, future}
        # The Future is resolved by C++ PromiseAction on the I/O thread
        # (pure C++, no user code on I/O thread)
        # test hook (a debug build of the library only; see dbgSetBeforeSubmitHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_submit_hook) {
            callBeforeSubmitHook();
        }
        hash<auto> submit_result;
        try {
            checkTls();
            submit_result = conn.submitRequest(method, path, headers, body, False, \request_sent);
        } catch (hash<ExceptionInfo> ex) {
            # the connection's submit releases no reservation, also when it fails (qore#7309)
            releaseReservationIfHeld();
            rethrow;
        }
        # the submitted request is counted as an active stream of the connection: recordSubmittedStream() releases
        # the stream's reservation once (qore#7309)
        bool cancelled = recordSubmittedStream(submit_result.stream_id);
        Future f = submit_result.future;
        if (cancelled) {
            # the Future is rejected with the protocol's cancellation error, raised below as HTTPCLIENT-CANCELLED
            cancelSubmittedRequest();
        }

        try {
            auto rv = waitForResponse(f, end_time, wait_timeout, clock_get_monotonic_us(), deadline_bound);
            {
                AutoLock al(lock);
                state = HttpClientStreamState::Complete;
                response = rv;
            }
            return normalizeResponseBody(rv ?? {}, max_response_body_size, assumed_encoding, decode_text,
                decode_content);
        } catch (hash<ExceptionInfo> ex) {
            # the response of a caller that is stopped has no reader: the request is cancelled, as it would use the
            # connection until the server answers (qore#9806)
            if (HttpClientHandOutStopErrors{ex.err}) {
                cancel();
                rethrow;
            }
            # a cancelled request is rejected with the cancellation error of the connection's protocol
            # (HTTP1-CANCELLED etc), which is raised as HTTPCLIENT-CANCELLED
            if (ex.err =~ /^HTTP(CLIENT|[123])-CANCELLED$/) {
                throw "HTTPCLIENT-CANCELLED", "request was cancelled";
            }
            if (isRequestErrorRaisedAsIs(ex)) {
                rethrow;
            }
            # the argument of the error, such as the start of an invalid status line (qore#7485), is kept
            throw "HTTPCLIENT-REQUEST-ERROR", sprintf("%s: %s", ex.err, ex.desc), ex.arg;
        }
    }

    #! Returns @ref True if the error of a submitted request is raised as it is, @ref False if it is raised as
    #! \c HTTPCLIENT-REQUEST-ERROR
    private bool isRequestErrorRaisedAsIs(hash<ExceptionInfo> ex) {
        # Let connection errors and the errors of requests that the server refused propagate unwrapped so the
        # connection manager can detect, evict dead connections, and send the request again
        if (HttpClientIo::HttpClientConnectionManager::isConnectionErrorStatic(ex.err)
                || HttpClientIo::HttpClientConnectionManager::isRefusedRequestErrorStatic(ex.err)) {
            return True;
        }
        # a request that was not written on a connection taken from the pool (data that the server sent as it
        # closed the idle connection, such as a 408) is sent again by the connection manager (qore#7345); on a
        # connection created for the request, the same error is wrapped as before
        if (connection_reused && HttpClientIo::HttpClientConnectionManager::isUnsentRequestErrorStatic(ex)) {
            return True;
        }
        # response body decoding errors are reported with the same error as by the futures and HttpBodyDecompressor
        return ex.err == "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE" || ex.err == "ENCODING-ERROR";
    }

    #! Performs a request whose response body is limited as it is received, and returns the response
    /** As @ref request(), but the response is received as a stream (see @ref startStreaming() and @ref readData()),
        as a poll operation receives it (see @ref HttpClientRequestPollOperation): the octets of the body as received
        (before a content coding is decoded) are limited by \a max_body as they arrive, and the maximum response body
        size of the connection (the \c max_response_body_size option of the connection manager), which limits a body
        that is received whole, does not apply.  The body is then decoded as by @ref request(), and the decoded body is
        limited by \a max_body as well.

        @ref HttpClientConnectionManager::request() makes a request with a \c max_response_body_size option of its own
        this way in the \c continuePoll() of a poll operation, where the poll operation that makes it elsewhere could
        not run until the \c continuePoll() returns (qore#8896).

        @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param timeout_ms request timeout (uses default if not specified)
        @param max_body the maximum size of the response body, as received and as decoded; 0 means no limit; a value
        higher than the limit set with @ref limitMaxResponseBodySize(), or none, is lowered to that limit
        @param discarded if given, called with the response headers (the hash returned by @ref getResponse()) when the
        first octets of the body arrive; @ref True means that the caller discards the body (a redirect that is
        followed, for example): the body is then neither limited nor returned

        @return the response hash with status_code, headers, body

        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds \a max_body, as received or as decoded;
        a response that is not received to its end when the request fails is canceled
        @throw HTTPCLIENT-REQUEST-ERROR if the request fails; the description gives the error of the request, and the
        argument is that of the error
        @throw HTTPCLIENT-CANCELLED the stream was cancelled (see @ref cancel())
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-STATE-ERROR the stream is in use (another request was made on it) or has ended
        @throw HTTPCLIENT-TIMEOUT if the request times out, also while it waits for its connection to become ready
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw THREAD-CANCELLED the thread was cancelled while it waited for its connection to become ready
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready

        @since HttpClientIo 1.0
    */
    hash<auto> requestWithBodyLimit(string method, string path, *hash<auto> headers, *data body,
            *timeout timeout_ms, int max_body, *code discarded) {
        max_body = http_client_limit_body_size(max_body, max_response_body_size_limit);
        # the waits of this call are bounded as those of request()
        timeout wait_timeout = timeout_ms ?? request_timeout;
        *int end_time = wait_timeout > 0 ? clock_get_monotonic_us() + wait_timeout * 1000 : NOTHING;
        bool deadline_bound = False;
        if (request_deadline) {
            if (!end_time || request_deadline <= end_time) {
                end_time = request_deadline;
                deadline_bound = True;
                if (request_limit) {
                    wait_timeout = request_limit;
                }
            }
        }

        startStreaming(method, path, headers, False, body);
        int submitted = clock_get_monotonic_us();
        bool limited = max_body > 0;
        # True once the caller decided whether it keeps the body
        bool decided = !discarded;
        bool keep = True;
        list<binary> chunks = ();
        int size = 0;
        try {
            while (True) {
                int wait_us = getResponseWaitUs(end_time, wait_timeout, submitted, deadline_bound);
                # rounded up, at least 1ms; no timeout waits indefinitely
                auto item = readData(wait_us ? (wait_us + 999) / 1000 : NOTHING);
                if (!exists item) {
                    # the wait ended without data; the deadline is checked again
                    continue;
                }
                bool end = False;
                *data chunk;
                if (item.typeCode() == NT_HASH) {
                    if (item.error) {
                        throw item.error.err ?? "HTTPCLIENT-RECEIVE-ERROR", item.error.desc ?? sprintf("%y", item.error),
                            item.error;
                    }
                    chunk = item.body;
                    end = item.end_stream.toBool();
                } else {
                    chunk = item;
                }
                if (chunk) {
                    if (!decided) {
                        decided = True;
                        keep = !discarded(getResponse() ?? {});
                    }
                    if (keep) {
                        binary bin = chunk.typeCode() == NT_BINARY ? chunk : binary(chunk);
                        size += bin.size();
                        if (limited && size > max_body) {
                            # the stream is canceled below
                            throw "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", sprintf("the response body exceeds the "
                                "maximum response body size of %d bytes", max_body);
                        }
                        chunks += bin;
                    }
                }
                if (end) {
                    break;
                }
            }
            hash<auto> rv = (getResponse() ?? {}) - ("body", "end_stream");
            if (chunks) {
                binary bin;
                map bin += $1, chunks;
                rv.body = bin;
            }
            return normalizeResponseBody(rv, max_body, assumed_encoding, decode_text, decode_content);
        } catch (hash<ExceptionInfo> ex) {
            # a response that is not received to its end is canceled, as a poll operation cancels it; the error of the
            # request is raised, not one of the cancellation
            if (!isDone()) {
                try {
                    cancel();
                } catch (hash<ExceptionInfo> cancel_ex) {
                }
            }
            # the cancellation of the stream is reported with the cancellation error of the connection's protocol
            if (ex.err =~ /^HTTP(CLIENT|[123])-CANCELLED$/) {
                throw "HTTPCLIENT-CANCELLED", "request was cancelled";
            }
            if (isRequestErrorRaisedAsIs(ex)) {
                rethrow;
            }
            throw "HTTPCLIENT-REQUEST-ERROR", sprintf("%s: %s", ex.err, ex.desc), ex.arg;
        }
    }

    #! Submits a request and returns a Future for the raw response
    /** Like \c request() but non-blocking: the Future resolves when the response
        arrives. The I/O is driven by the controller's event loop.

        @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)

        @return a Future that resolves to the raw response hash

        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TIMEOUT if the connection establishment times out
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream keeps its reservation and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream

        @note The caller must keep the returned Future alive (or call \c get())
        to receive the response. The stream handle is kept alive internally
        until the response is received.
    */
    Future requestAsync(string method, string path, *hash<auto> headers, *data body) {
        hash<auto> result = submitAsync(method, path, headers, body);
        return result.future;
    }

    #! Submits an async request and returns a Future for the response
    /** @return hash with "stream_id" (int) and "future" (Future)
        @throw HTTPCLIENT-CANCELLED the stream was cancelled during connection setup
        @throw HTTPCLIENT-STATE-ERROR the stream is already in use
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream keeps its reservation and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream
    */
    hash<auto> submitAsync(string method, string path, *hash<auto> headers, *data body) {
        conn.checkRequestBody(method, headers, body);
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("stream already in use: state=%y", state);
            }
            state = HttpClientStreamState::Open;
            submitting = True;
            request_sent = False;
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        # Wait for connection to become ready if not already.  The
        # connect_timeout contract is enforced by the transport's own
        # connect-phase deadline (see request()); bounding this wait by
        # connect_timeout instead would race that identical deadline and
        # mask its diagnosable error with a generic timeout.
        if (!conn.isReady()) {
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            if (!conn.waitForReady(timeout_ms: ready_wait)) {
                throwConnectWaitExpired(ready_wait, wait_start);
            }
        }

        # Re-check state after readiness wait — cancel() may have run concurrently
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Open) {
                releaseReservationIfHeldLocked();
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "submitting async request: %s %s", method, http_client_diagnostic_target(path));

        # test hook (a debug build of the library only; see dbgSetBeforeSubmitHook())
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_submit_hook) {
            callBeforeSubmitHook();
        }
        hash<auto> result;
        bool cancelled;
        try {
            checkTls();
            result = submitAsyncImpl(method, path, headers, body);
            # recordSubmittedStream() releases the reservation once after the submit, which releases none (qore#7309)
            cancelled = recordSubmittedStream(result.stream_id);
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            endFailedSubmission();
            rethrow;
        }

        if (cancelled) {
            # the Future is rejected with a cancellation error
            cancelSubmittedRequest();
        }
        return decodeResultFuture(result);
    }

    #! Submits an async request and signals an EventNotifier on completion
    /** Like submitAsync() but uses a CompositeAction (PromiseAction + EventNotifierAction)
        so the I/O thread signals @a notifier when the response arrives.  The caller's
        continuePoll() can then call Future::get() non-blockingly — no background thread.

        @param method HTTP method (GET, POST, etc.)
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param notifier EventNotifier to signal on response completion

        @return hash with "stream_id" (int) and "future" (Future)

        @throw HTTPCLIENT-CANCELLED the stream was cancelled during connection setup
        @throw HTTPCLIENT-STATE-ERROR the stream is already in use
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-NOT-READY the connection is not ready, or it refused the request because it takes no
        request any more (for example after the server's GOAWAY); nothing was sent, and the caller acquires
        another connection; the argument says whether the connection ended (see @ref getNotReadyArg())
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
    */
    hash<auto> submitAsyncWithNotifier(string method, string path, *hash<auto> headers,
            *data body, EventNotifier notifier) {
        conn.checkRequestBody(method, headers, body);
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("stream already in use: state=%y", state);
            }
            state = HttpClientStreamState::Open;
            submitting = True;
            request_sent = False;
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        # The caller must ensure the connection is ready before calling this method.
        # submitAsyncWithNotifier() must never block (waitForReady() would deadlock
        # if called from the async I/O thread, since the I/O thread drives the
        # connection to READY).  If the connection is not ready, throw immediately.
        if (!conn.isReady()) {
            releaseReservationIfHeld();
            throw "HTTPCLIENT-NOT-READY",
                "connection is not ready for async request; "
                "caller must ensure readiness via SPS_CONNECTING before calling submitAsyncWithNotifier()",
                getNotReadyArg();
        }

        # Re-check state
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Open) {
                releaseReservationIfHeldLocked();
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "submitting async request with notifier: %s %s",
            method, http_client_diagnostic_target(path));

        # test hook (a debug build of the library only; see dbgSetBeforeSubmitHook())
        callBeforeSubmitHookIfSet();
        hash<auto> result;
        bool cancelled;
        try {
            checkTls();
            result = submitAsyncWithNotifierImpl(method, path, headers, body, notifier);
            # recordSubmittedStream() releases the reservation once after the submit, which releases none (qore#7309)
            cancelled = recordSubmittedStream(result.stream_id);
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            endFailedSubmission();
            checkSubmissionRefused(ex);
            rethrow;
        }

        if (cancelled) {
            # the Future is rejected with a cancellation error
            cancelSubmittedRequest();
        }
        return decodeResultFuture(result);
    }

    #! Submits an asynchronous request without blocking on connection establishment
    /** If the connection is not ready, throws HTTPCLIENT-STATE-ERROR.
        Use waitForReady() first if needed, or use submitAsync() which blocks.

        @return hash with "stream_id" (int) and "future" (Future)

        @note This method never blocks. The Future is resolved by a C++ PromiseAction
        on the I/O thread (pure C++, no user code on I/O thread).

        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
    */
    hash<auto> submitAsyncNonBlocking(string method, string path, *hash<auto> headers, *data body) {
        conn.checkRequestBody(method, headers, body);
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("stream already in use: state=%y", state);
            }
            state = HttpClientStreamState::Open;
            submitting = True;
            request_sent = False;
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        if (!conn.isReady()) {
            releaseReservationIfHeld();
            throw "HTTPCLIENT-STATE-ERROR", "connection not ready; use submitAsync() or waitForReady()";
        }

        log(LoggerLevel::DEBUG, "submitting async request (non-blocking): %s %s",
            method, http_client_diagnostic_target(path));
        hash<auto> result;
        bool cancelled;
        try {
            checkTls();
            result = submitAsyncImpl(method, path, headers, body);
            # recordSubmittedStream() releases the reservation once after the submit, which releases none (qore#7309)
            cancelled = recordSubmittedStream(result.stream_id);
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            endFailedSubmission();
            rethrow;
        }
        if (cancelled) {
            # the Future is rejected with a cancellation error
            cancelSubmittedRequest();
        }
        return decodeResultFuture(result);
    }

    #! Submits an asynchronous request with a QUIC datagram atomically
    /** Queues both the HTTP request and a QUIC datagram before waking the
        I/O controller, ensuring both are sent in the same write cycle.

        This avoids a race condition where the I/O controller processes the
        request HEADERS before the datagram is queued, causing the server to
        time out waiting for the datagram.

        @param method HTTP method (typically "POST")
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param datagram the datagram payload to send

        @return the stream ID assigned to this request

        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use
        @throw HTTPCLIENT-TIMEOUT if connection establishment timed out
        @throw HTTPCLIENT-CANCELLED if the stream was cancelled during connection setup
        @throw QUIC-DATAGRAM-NOT-SUPPORTED if the protocol does not support datagrams
        @throw QUIC-DATAGRAM-BUFFER-FULL if too many datagrams wait to be sent on the connection; the request is
        given up as well
        @throw QUIC-STREAM-CLOSED if the connection is closed
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream keeps its reservation and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream
    */
    hash<auto> submitAsyncWithDatagram(string method, string path, *hash<auto> headers, *data body,
            binary datagram) {
        conn.checkRequestBody(method, headers, body);
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("stream already in use: state=%y", state);
            }
            state = HttpClientStreamState::Open;
            submitting = True;
            request_sent = False;
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        # Wait for connection to become ready if not already.  The
        # connect_timeout contract is enforced by the transport's own
        # connect-phase deadline (see request()); bounding this wait by
        # connect_timeout instead would race that identical deadline and
        # mask its diagnosable error with a generic timeout.
        if (!conn.isReady()) {
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            if (!conn.waitForReady(timeout_ms: ready_wait)) {
                throwConnectWaitExpired(ready_wait, wait_start);
            }
        }

        # Re-check state after readiness wait — cancel() may have run concurrently
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Open) {
                releaseReservationIfHeldLocked();
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "submitting async request with datagram: %s %s",
            method, http_client_diagnostic_target(path));

        hash<auto> result;
        bool cancelled;
        try {
            checkTls();
            result = submitAsyncWithDatagramImpl(method, path, headers, body, datagram);
            # recordSubmittedStream() releases the reservation once after the submit, which releases none
            # (qore#7309); a datagram refused after the request was submitted is released once in the handler below
            cancelled = recordSubmittedStream(result.stream_id);
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            endFailedSubmission();
            rethrow;
        }

        if (cancelled) {
            # the Future is rejected with a cancellation error
            cancelSubmittedRequest();
        }
        return decodeResultFuture(result);
    }

    #! Protocol-specific async request + datagram submission (subclasses override)
    /** Default implementation throws — only HTTP/3 supports QUIC datagrams.

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param datagram the datagram payload to send

        @return the stream ID assigned to this request

        @throw QUIC-DATAGRAM-NOT-SUPPORTED if the protocol does not support datagrams

        @see submitAsyncWithDatagram() for the public wrapper with state management
    */
    private hash<auto> submitAsyncWithDatagramImpl(string method, string path, *hash<auto> headers,
            *data body, binary datagram) {
        throw "QUIC-DATAGRAM-NOT-SUPPORTED",
            "QUIC datagrams are only supported over HTTP/3; this stream uses "
            + conn.getProtocol();
    }

    #! Cancels the request
    /** @note Safe to call from any thread, including a poll operation's \c continuePoll()
        running on an async I/O controller worker.  Off the I/O thread the protocol-level reset is queued for it,
        and the controller's next cycle writes it to the wire; with HTTP/3 the call also waits until the I/O thread
        has taken the reset, unless the calling thread runs a \c continuePoll() for the controller.

        A cancellation of the calling thread does not stop this method: it is often called when an exception, such as
        \c THREAD-CANCELLED, ends the use of the stream, and the peer must get the reset then as well (qore#9738).
        Outside a step, the call waits until the I/O thread has taken the reset of an HTTP/2 or HTTP/3 stream, also
        past the time limit of code that a sandbox governs; this does not depend on the server
    */
    cancel() {
        defer_thread_cancel(sub () {
            cancelStreamIntern();
        });
    }

    #! Cancels the request; see @ref cancel()
    private:internal cancelStreamIntern() {
        *int sid;
        bool left_to_submitter;
        bool release;
        {
            AutoLock al(lock);
            if (state == HttpClientStreamState::Cancelled || state == HttpClientStreamState::Error) {
                return;
            }
            if (state == HttpClientStreamState::Complete) {
                # a complete response whose request write side is still open (an extended CONNECT tunnel or a
                # streamed request that the server answered whole) leaves the stream half-open: it is reset, as it
                # would otherwise take one of the server's concurrent streams for the life of the connection
                # (qore#7443); the response stays readable
                if (!exists stream_id || !isRequestSideOpenLocked()) {
                    return;
                }
                sid = stream_id;
            } else {
                # a stream whose request is being submitted, and has no stream ID yet, is left to the submitting
                # thread
                left_to_submitter = submitting && !exists stream_id;
                state = HttpClientStreamState::Cancelled;
                sid = stream_id;
                # the reservation of a stream that was never submitted is taken here, under the lock, so that it is
                # released once (qore#7309)
                if (!left_to_submitter && !exists sid) {
                    release = takeReservationLocked();
                }
            }
        }

        if (left_to_submitter) {
            # the submitting thread finds the stream cancelled: it releases the reservation if it has not sent the
            # request yet, and otherwise cancels the request once it has its stream ID (see recordSubmittedStream())
            return;
        }
        # Release reservation if the stream was never submitted
        if (!exists sid) {
            if (release) {
                conn.releaseStreamReservation();
            }
        } else {
            log(LoggerLevel::DEBUG, "cancelling stream %d", sid);
            try {
                conn.cancelRequest(sid);
            } catch (hash<ExceptionInfo> ex) {
                # a cancel that does not reach the peer leaves it streaming into a stream
                # nobody is reading; report it rather than hiding it at DEBUG
                log(LoggerLevel::WARN, "cancel stream %d failed: %s", sid, log_get_masked_exception_summary(ex));
            }
        }
        # Note: cancelRequest() above rejects the Promise in the poll operation,
        # which resolves the Future with a cancellation error.
    }

    #! Returns an EventNotifier that fires when the connection becomes ready (or closes)
    /** If the underlying connection is already ready (or in a terminal state), returns
        \c NOTHING — the caller can proceed immediately without polling.

        Otherwise, registers an EventNotifier with the connection's C++ priv via
        \c AbstractHttpPollConnection::registerReadyNotifier().  When the I/O thread
        transitions the connection to READY or CLOSED, it signals the notifier.
        The caller should poll the notifier FD for \c SOCK_POLLIN and check
        \c conn.isReady() when it fires to determine whether to proceed or raise an error.

        @return an EventNotifier to poll, or NOTHING if already decided

    */
    *EventNotifier getConnectionReadyNotifier() {
        if (conn.isReady()) {
            return NOTHING;
        }
        EventNotifier notifier();
        # registerReadyNotifier returns True if queued (CONNECTING), False if already decided
        if (!conn.registerReadyNotifier(notifier: notifier)) {
            # State transitioned (READY/DRAINING/CLOSED) between isReady() and registration
            return NOTHING;
        }
        return notifier;
    }

    #! Internal: returns the result of an async submission with a future that decodes the response
    private hash<auto> decodeResultFuture(hash<auto> result) {
        if (result.future) {
            AutoLock al(lock);
            ended_future = result.future;
        }
        if (result.future) {
            result.future = new DecodingResponseFuture(result.future, max_response_body_size, assumed_encoding,
                decode_text, decode_content);
        }
        return result;
    }

    public {
        #! Maximum number of stacked content codings decoded for a single response body (matches curl's limit of 5)
        const MaxContentCodings = 5;
    }

    #! Decodes the content encodings of a response body and converts it to a string for text types
    /** A body with a \c Content-Encoding header is decoded first per RFC 9110 section 8.4: all listed compression
        codings (\c gzip, \c deflate, \c bzip2, \c br, or \c zstd, and the \c x- aliases, whether in one field line
        or in repeated field lines) are decoded in reverse order.  \c identity and a charset given as a coding are
        skipped during decompression; any unknown or non-token coding, or a chain of more than
        @ref MaxContentCodings codings, raises \c ENCODING-ERROR unless \a decode_content is @ref False.  Each
        decompression stage is limited to \a max_size; the \c Content-Encoding header is left in the response.

        Then, unless \a decode_text is @ref False, the body is decoded by @ref decodeResponseText(): a text body
        becomes a string in its character encoding and any other body stays binary.  The connections of this module
        return bodies as received, so the rules are applied here, once.

        @param resp the response
        @param max_size the maximum size of the body, as received and as decoded; <= 0 means no limit
        @param assumed_encoding the encoding assumed for text whose encoding is not determined otherwise
        @param decode_text if @ref False, the body is returned as binary data after its content encoding is
        decompressed: the octets of the resource
        @param decode_content if @ref False, a body with a content coding is returned as received, as binary data,
        and its text is not decoded

        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the decoded body exceeds \a max_size
        @throw ENCODING-ERROR the \c Content-Encoding header names an unsupported or malformed content coding, or
        stacks more than @ref MaxContentCodings codings
        @throw INVALID-ENCODING the body is text of a structured type (JSON, YAML, XML, ...) that is not valid in its
        encoding (see @ref decodeResponseText())
    */
    static hash<auto> normalizeResponseBody(hash<auto> resp, int max_size = 0,
            string assumed_encoding = "ISO-8859-1", bool decode_text = True, bool decode_content = True) {
        if (resp.body) {
            # the connection stops a body that exceeds its own maximum, which can be higher (qore#10305)
            if (max_size > 0 && resp.body.size() > max_size) {
                throw "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", sprintf("the response body exceeds the maximum response "
                    "body size of %d bytes", max_size);
            }
            bool has_unsupported = False;
            *string unsupported_coding;
            bool too_many = False;
            list<string> codings = parseContentCodings(resp.headers."content-encoding", \has_unsupported,
                \unsupported_coding, \too_many);
            if ((codings || has_unsupported || too_many) && !decode_content) {
                # the body is returned as received
                *string ct = getResponseContentType(resp);
                resp.content_type = ct ? mime_get_base_type(ct) : NOTHING;
                if (resp.body.typeCode() != NT_BINARY) {
                    resp.body = binary(resp.body);
                }
                return resp;
            }
            if (too_many) {
                throw "ENCODING-ERROR", sprintf("Content-Encoding exceeds maximum of %d codings", MaxContentCodings);
            }
            if (has_unsupported) {
                throw "ENCODING-ERROR", sprintf("unsupported Content-Encoding: %y", unsupported_coding);
            }
            if (codings) {
                binary body = resp.body.typeCode() == NT_BINARY ? resp.body : binary(resp.body);
                int limit = max_size > 0 ? max_size : 0;
                try {
                    # RFC 9110 section 8.4: codings are listed in the order applied, so decode in reverse order
                    for (int i = codings.size() - 1; i >= 0; --i) {
                        switch (codings[i]) {
                            case "gzip": body = gunzip_to_binary(body, limit); break;
                            case "deflate": body = uncompress_to_binary(body, limit); break;
                            case "bzip2": body = bunzip2_to_binary(body, limit); break;
                            case "br": body = unbrotli_to_binary(body, limit); break;
                            case "zstd": body = unzstd_to_binary(body, limit); break;
                        }
                    }
                    resp.body = body;
                } catch (hash<ExceptionInfo> ex) {
                    if (ex.err == "DECOMPRESSION-LIMIT-EXCEEDED") {
                        throw "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", sprintf("the decoded response body exceeds "
                            "the maximum response body size of %d bytes", max_size);
                    }
                    rethrow;
                }
            }
        }
        *string ct = getResponseContentType(resp);
        # expose the bare MIME type so downstream consumers don't each re-strip parameters
        resp.content_type = ct ? mime_get_base_type(ct) : NOTHING;
        return decode_text ? decodeResponseText(resp, assumed_encoding) : resp;
    }

    #! Converts a binary text response body to a string in its character encoding
    /** The body is decoded by the rules shared by all HTTP clients (see
        @ref Qore::decode_http_body() "decode_http_body()"): a text body becomes a string in its character encoding, without any byte order mark,
        and any other body stays binary.  A character encoding sent as the content encoding of the body is its
        charset, as with @ref Qore::HTTPClient "HTTPClient".

        @param resp the response, whose body has no content encoding left to decompress; see
        @ref normalizeResponseBody()
        @param assumed_encoding the encoding assumed for text whose encoding is not determined otherwise
        @param encoding_errors what text that is not valid in its encoding gives (see
        @ref Qore::decode_http_body() "decode_http_body()"): by default (\c "latin1"), the rule of the HTTP clients
        for a response body; \c "keep" gives it without a check, for a caller that checks it itself

        @return the response with the body decoded

        @throw INVALID-ENCODING the body is text of a structured type that is not valid in its encoding (or any text
        that is not, with \a encoding_errors \c "raise")

        @par Example:
        @code{.py}
# keep the octets of the resource and decode the text as well
stream.setDecodeText(False);
hash<auto> resp = stream.request("GET", "/doc.xml");
binary octets = resp.body;
data text = HttpClientStreamHandle::decodeResponseText(resp).body;
        @endcode

        @since HttpClientIo 1.0
    */
    static hash<auto> decodeResponseText(hash<auto> resp, string assumed_encoding = "ISO-8859-1",
            string encoding_errors = "latin1") {
        if (resp.body.typeCode() == NT_BINARY && resp.body) {
            *string body_ct = getResponseContentType(resp);
            # a character encoding misused as a content encoding is the charset of the body, as with HTTPClient
            *string charset = getCharsetContentCoding(resp.headers."content-encoding");
            if (charset && (!body_ct || body_ct !~ /;\s*charset\s*=/i)) {
                body_ct = (body_ct ?? "text/plain") + "; charset=" + charset;
            }
            # by default the rule of the HTTP clients for a response body (qore#6604)
            resp.body = decode_http_body(body_ct, resp.body, assumed_encoding, encoding_errors);
        }
        return resp;
    }

    #! Internal: returns the Content-Type of a response; a header sent more than once arrives as a list, and the
    #! last value is used
    private static *string getResponseContentType(hash<auto> resp) {
        auto ct = resp.headers."content-type";
        if (ct.typeCode() == NT_LIST) {
            ct = ct.last();
        }
        return ct.typeCode() == NT_STRING ? ct : NOTHING;
    }

    #! Internal: returns a character encoding sent as a coding of a Content-Encoding value, if any
    /** Some servers send the character encoding of the body in the \c Content-Encoding header; a value starting
        with \c "iso" or \c "utf-" is a character encoding, as with @ref Qore::HTTPClient "HTTPClient"
    */
    private static *string getCharsetContentCoding(auto content_encoding) {
        foreach string elem in (http_get_list_field_elements({"content-encoding": content_encoding},
                "content-encoding")) {
            if (elem =~ /^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/ && elem =~ /^(iso|utf-)/i) {
                return elem;
            }
        }
    }

    #! Internal: parses all content codings from a \c Content-Encoding header value (single string or list of lines)
    /** Each field line is split independently via @ref HttpUtil::http_get_list_field_elements() so an unterminated
        quoted string on one line cannot swallow codings on a later line. Per RFC 9110 section 8.4, a content-coding
        is an HTTP token (no parameters or quotes); any non-token element is reported as unsupported.
    */
    private static list<string> parseContentCodings(auto content_encoding, reference<bool> has_unsupported,
            reference<*string> unsupported_coding, reference<bool> too_many) {
        list<string> codings = ();
        foreach string elem in (http_get_list_field_elements({"content-encoding": content_encoding},
                "content-encoding")) {
            # RFC 9110 section 8.4: content-coding = token (no parameters, quotes, or whitespace)
            if (elem !~ /^[!#$%&'*+\-.^_`|~0-9A-Za-z]+$/) {
                has_unsupported = True;
                unsupported_coding = elem;
                return codings;
            }
            string lwr = elem.lwr();
            switch (lwr) {
                case "gzip":
                case "x-gzip":
                    push codings, "gzip";
                    break;
                case "deflate":
                case "x-deflate":
                    push codings, "deflate";
                    break;
                case "bzip2":
                case "x-bzip2":
                    push codings, "bzip2";
                    break;
                case "br":
                    push codings, "br";
                    break;
                case "zstd":
                    push codings, "zstd";
                    break;
                case "identity":
                    break;
                default:
                    if (elem =~ /^(iso|utf-)/i) {
                        break;
                    }
                    has_unsupported = True;
                    unsupported_coding = elem;
                    return codings;
            }
            if (codings.size() > MaxContentCodings) {
                too_many = True;
                return codings;
            }
        }
        return codings;
    }

    #! Returns all compression codings of a \c Content-Encoding header in header order (order applied)
    /** @param content_encoding the value of the \c Content-Encoding header; a list if the header was sent more than
        once
        @param allow_unsupported if @ref True, return any supported codings parsed so far without throwing on
        unsupported codings or chain-length limits (used for pass-through / truthiness checks)

        @return a list of normalized compression codings (\c gzip, \c deflate, \c bzip2, \c br, \c zstd) in the order
        applied; callers must decode in reverse order (RFC 9110 section 8.4)

        @throw ENCODING-ERROR an unsupported or malformed content coding was listed, or more than
        @ref MaxContentCodings codings were stacked (when \a allow_unsupported is @ref False)

        @since HttpClientIo 1.0
    */
    static list<string> getContentCodings(auto content_encoding, bool allow_unsupported = False) {
        bool has_unsupported = False;
        *string unsupported_coding;
        bool too_many = False;
        list<string> codings = parseContentCodings(content_encoding, \has_unsupported, \unsupported_coding, \too_many);
        if (!allow_unsupported) {
            if (too_many) {
                throw "ENCODING-ERROR", sprintf("Content-Encoding exceeds maximum of %d codings", MaxContentCodings);
            }
            if (has_unsupported) {
                throw "ENCODING-ERROR", sprintf("unsupported Content-Encoding: %y", unsupported_coding);
            }
        }
        return codings;
    }

    #! Returns the first supported compression coding of a \c Content-Encoding value, if any
    /** @param content_encoding the value of the \c Content-Encoding header; a list if the header was sent more than
        once

        @return \c gzip, \c deflate, \c bzip2, \c br, or \c zstd (an \c x- alias is returned without its
        prefix), or @ref nothing if the body is not to be decoded: no coding, \c identity, a charset given as a
        coding, or an unknown coding

        @since HttpClientIo 1.0
    */
    static *string getContentCoding(auto content_encoding) {
        list<string> codings = getContentCodings(content_encoding, True);
        return codings ? codings[0] : NOTHING;
    }

    #! Starts a streaming request on this stream handle
    /** Opens an HTTP stream for incremental data delivery. For response-only streaming
        (e.g., SSE), set \c body_streaming to \c False (default); the request is sent with
        END_STREAM and the server streams back data. For bidirectional streaming (e.g., gRPC,
        WebSocket), set \c body_streaming to \c True.

        If \c notifier is provided, protocol implementations must not block waiting for connection
        readiness. In this mode implementations throw \c HTTPCLIENT-NOT-READY when the connection
        cannot submit the request immediately; callers can retry after the notifier-driven async
        state machine reports readiness. If \c notifier is omitted, implementations use the normal
        blocking readiness behavior.

        @param method HTTP method (e.g., "GET", "POST", "CONNECT")
        @param path request path
        @param headers request headers (optional)
        @param body_streaming if \c True, keep the request body stream open for bidirectional
        communication; if \c False (default), submit with END_STREAM for response-only streaming
        @param body one-shot request body (optional); sent with the request before streaming
        begins — use for patterns like POST with JSON body + streaming SSE response
        @param notifier optional EventNotifier signaled when raw response
        items are available to @ref readData()
        @param sse_install_eligible if \c True, the protocol implementation retains the underlying
        completion action across \c end_stream so a later @ref installSseState() call can drain
        buffered body bytes; opt in only when the caller intends to call @ref installSseState()
        after the response completes (e.g., the Negotiate SSE observable startup path), since
        retention costs memory until the action is consumed or the connection closes

        @return the stream ID

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not support streaming
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TIMEOUT if connection establishment times out
        @throw HTTPCLIENT-NOT-READY if \c notifier is provided and the connection is not ready for
        request submission
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream is not started and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream

        @see readData(), sendData(), writesDone()
    */
    int startStreaming(string method, string path, *hash<auto> headers,
            bool body_streaming = False, *data body, *EventNotifier notifier,
            bool sse_install_eligible = False) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "streaming is not supported by " + conn.getProtocol();
    }

    #! Reads data from a streaming connection
    /** Returns the next chunk of data from the stream. The return value depends on the stream
        state:
        - \c binary or \c string: actual body data
        - \c hash with \c "status_code" and \c "headers": the response headers; with HTTP/2 and HTTP/3 they are
          delivered when they arrive, before any body data, also while the server sends no data and keeps the stream
          open (ex: a server that answers an interactive stream with its status and waits for the client), and also
          when the headers, the data and the end of the stream arrive together: the hash has no \c "body" key then,
          and the data and the end are returned by the following calls; see also @ref getResponse()
        - \c hash with \c "end_stream": \c True: signals that the stream is complete; with HTTP/2 and HTTP/3, a response
          without data that ends with its headers is returned as one hash with \c "end_stream", \c "status_code", and
          \c "headers"
        - \c hash with \c "error": stream error information: a hash with \c err (the error code) and \c desc (the
          description)
        - any other \c hash: an item of the stream that carries no data, such as an empty body chunk (an empty
          \c "body"); it is not the end of the stream, and a reader that does not use it reads on
        - \c NOTHING: timeout (no data within \c timeout_ms); never returned for a stream that has ended

        A read after the end of the stream (\c end_stream or an error) was returned raises
        \c HTTPCLIENT-STREAM-CLOSED, also when it is made while the end of the stream is still arriving.

        A stream ends with either the \c "end_stream" hash or the \c "error" hash, after the data received before
        it; the \c "error" hash tells a truncated stream from a complete one (with HTTP/2 also for an extended
        CONNECT tunnel): \c HTTP2-STREAM-RESET (the server reset the HTTP/2 stream with \c RST_STREAM before
        \c END_STREAM, whatever the error code, or with an error code other than \c NO_ERROR before the end of the
        stream was delivered; \c RST_STREAM(NO_ERROR) after \c END_STREAM leaves the stream complete, RFC 9113
        section 8.1), \c HTTP2-STREAM-REFUSED (the server refused the stream, also with a \c GOAWAY frame whose last
        stream ID excludes it), \c QUIC-STREAM-RESET (the server reset the HTTP/3 stream, whatever the error code,
        before its \c FIN), \c HTTP3-REQUEST-REJECTED (the server reset the HTTP/3 stream with
        \c H3_REQUEST_REJECTED), or an error of the connection.

        @note When the server resets an HTTP/3 stream whose client side is still open (an extended CONNECT tunnel, or
        a request started with \c body_streaming = \c True) before its \c FIN, also with \c RESET_STREAM alone
        (without \c STOP_SENDING), the client resets its side of the stream with the server's error code (RFC 9114
        section 4.1.1), so that the stream closes and its reader gets the reset; nothing is sent on the stream after
        that: after a reset with \c H3_NO_ERROR, a \c FIN (writesDone()) is a no-op and data raises
        \c HTTPCLIENT-STREAM-CLOSED; after one with another error code, every send raises \c QUIC-STREAM-RESET

        @param timeout_ms timeout for waiting for data; if not specified, blocks indefinitely

        @return data chunk, end-of-stream sentinel, error hash, or NOTHING on timeout

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not support streaming
        @throw HTTPCLIENT-STREAM-CLOSED if the stream has already been closed: its end was returned, or it ended
        with an error or was cancelled and no more data is queued


        @see startStreaming()
    */
    auto readData(*timeout timeout_ms) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "streaming is not supported by " + conn.getProtocol();
    }

    #! True while the request write side of a streamed request is open (see cancel()); False by default
    /** @note the caller must hold @ref lock
    */
    private bool isRequestSideOpenLocked() {
        return False;
    }

    #! Sends data on a streaming connection
    /** Sends data on the write side of a bidirectional stream. Only meaningful when
        \c startStreaming() was called with \c body_streaming = \c True.

        @note Safe to call from any thread, including a poll operation's \c continuePoll()
        running on an async I/O controller worker (for example while delivering application
        events).  Off the I/O thread the payload is only queued and the controller is woken;
        the controller's next cycle writes it to the wire.

        @param data the data to send (string or binary)
        @param end_stream if \c True, signals end of the write side (half-close)

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not support streaming
        @throw HTTPCLIENT-STATE-ERROR if the stream is not in streaming mode
        @throw HTTPCLIENT-STREAM-CLOSED on an established HTTP/2 or HTTP/3 request stream if its connection
        closed before or during the send (with any recorded connection error in \c ex.arg); an empty send with
        \a end_stream set is a no-op on a closed connection

        @see startStreaming(), writesDone()
    */
    sendData(data data, bool end_stream = False) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "streaming is not supported by " + conn.getProtocol();
    }

    #! Waits until the data sent on the stream with sendData() has been sent
    /** Data sent on an HTTP/2 or HTTP/3 stream is buffered until flow control lets it be sent; this waits until the
        stream has no data buffered (with HTTP/2, until it was written to the connection; with HTTP/3, until the peer
        acknowledged it), or the stream is gone, or the timeout expires, for example before the
        connection is closed, so that the data queued last (such as a WebSocket close frame) is not dropped.  For a
        protocol that buffers no stream data, it returns at once.

        Must not be called on the async I/O controller's I/O thread, nor in the \c continuePoll() of a poll operation
        that the controller runs, which raise \c SOCKET-SYNC-ON-IO-THREAD-ERROR.

        @param timeout_ms the maximum time to wait

        @return 0 if the stream has no data buffered to be sent (or the stream is gone), 1 if the wait timed out

        @since HttpClientIo 1.0
    */
    int waitSendFlushed(timeout timeout_ms) {
        return 0;
    }

    #! Returns @ref True if the error of a send means that the stream or its connection has ended
    /** The server's answer, or the error that ended the stream, then tells why the data was not sent.  After any other
        error of @ref sendData() the stream is still open and the request is not complete: @ref cancel() aborts it,
        while @ref writesDone() would make the server take the data sent until then for the whole request.

        @param err the error code of the exception

        @return @ref True if the stream or its connection has ended

        @since HttpClientIo 1.10
    */
    static bool isStreamEndError(string err) {
        return StreamEndErrors{err} ?? False;
    }

    #! Closes the write side of a streaming connection
    /** Convenience method that sends an empty payload with \c end_stream = \c True.
        Override if the protocol has a dedicated half-close mechanism.


        @see sendData()
    */
    writesDone() {
        sendData(binary(), True);
    }

    #! Returns trailers from the completed response
    /** @return the trailer fields with lower-case names, the values of a repeated field joined with commas; or
        @ref nothing if the response has none or its end has not been read yet
    */
    *hash<string, string> getTrailers() {
        AutoLock al(lock);
        if (!response.trailers) {
            return NOTHING;
        }
        hash<string, string> rv = {};
        foreach hash<auto> i in (response.trailers.pairIterator()) {
            if (i.value.typeCode() == NT_LIST) {
                rv{i.key} = i.value ? (foldl $1 + ", " + $2, (map string($1), i.value)) : "";
            } else {
                rv{i.key} = string(i.value);
            }
        }
        return rv;
    }

    #! Returns True if this stream handle supports streaming
    /** @return \c True if \c startStreaming(), \c readData(), and \c sendData() are available

    */
    bool supportsStreaming() {
        return False;
    }

    #! Installs a WebSocket frame-state decoder for this CONNECT tunnel stream
    /** Attaches a WebSocket frame decoder to the stream's ChannelAction, which
        until then pushes raw response hashes into the handle's \c data_channel;
        from then on, the action decodes WebSocket frames from the data in pure
        C++ and pushes typed frame hashes to @a msg_queue instead.  After this call,
        @ref readData() is no longer valid on this handle; the caller reads
        WebSocket messages from @a msg_queue directly.

        Concrete implementations drain any residual body bytes already in the
        Channel and hand them to the new frame state so the frame decoder
        sees a contiguous byte stream.  They also hand over any body bytes the
        handle itself is holding back: @ref readData() splits a coalesced
        headers+body event so the extended-CONNECT handshake can validate the
        response, and defers that body to the next read — a read the WebSocket
        client never makes, because it installs the frame state instead.

        The end of the stream is signaled in @a msg_queue once, after the messages received before it: a stream
        that the server ended (HTTP/2 \c END_STREAM, also when the server then resets the stream with
        \c RST_STREAM(NO_ERROR), or the \c FIN of an HTTP/3 stream) pushes \c NOTHING alone; a stream that ended
        otherwise pushes an untyped hash with the keys \c err and \c desc and no \c type, and then \c NOTHING:
        \c HTTP2-STREAM-RESET, \c HTTP2-STREAM-REFUSED, \c QUIC-STREAM-RESET, \c HTTP3-REQUEST-REJECTED or an error
        of the connection, as for @ref readData() (also for an HTTP/3 stream that the server reset with
        \c RESET_STREAM alone while its client side is open; see @ref readData()).  A stream queue registration of the
        same Queue on an HTTP/2 connection (\c registerStreamQueue()) adds no end of its own; when the connection
        fails, it adds a hash with \c error and \c end_stream set before the frame state's error.

        @param msg_queue Queue that will receive typed frame hashes
        @param initial_body optional body bytes already consumed by the caller,
               fed to the decoder ahead of everything still buffered
        @param max_message_size maximum incoming message size in bytes (0 uses the 16 MiB default)

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not
               support frame-state streaming (H1 uses a dedicated C++ codec)

    */
    installFrameState(Queue msg_queue, *data initial_body, int max_message_size = 0) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "frame-state streaming is not supported by " + conn.getProtocol();
    }

    #! Records on the stream's frame state that the application sends its WebSocket close frame itself
    /** The frame state (see installFrameState()) then sends no close frame of its own when it fails the connection
        later with an error (an endpoint sends one close frame, RFC 6455 section 5.5.1).

        @return 0 if the stream has no frame state, 1 if the close is recorded (the caller sends its close frame), 2
        if the frame state sent a close frame before (the caller sends none); this implementation always returns 0

        @since HttpClientIo 1.0
    */
    int markFrameStateCloseSent() {
        return 0;
    }

    #! Installs an SSE event parser for this streaming response
    /** Swaps a stream started with @ref startStreaming() from raw response
        delivery through @ref readData() to I/O-thread SSE parsing.  Concrete
        implementations drain any residual body bytes already queued for
        @ref readData() and feed them into the parser before returning.

        The parser pushes the events to \a queue and ends it as @ref startSseStreaming() does: with \c NOTHING
        alone for a complete stream, and with an error item (a hash with \c err and \c desc) before \c NOTHING for a
        stream that ended otherwise, also when the stream ended before the parser was installed.

        @param queue Queue that will receive parsed SSE event hashes
        @param notifier optional EventNotifier signaled after queue updates
        @param initial_body optional body bytes already consumed before
        installing the parser

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not
               support SSE parser installation

    */
    installSseState(Queue queue, *EventNotifier notifier, *data initial_body) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "SSE parser installation is not supported by " + conn.getProtocol();
    }

    #! Installs a decoder of the AWS binary event stream for this streaming response
    /** Swaps a stream started with @ref startStreaming() from raw response delivery through @ref readData() to the
        decoding of the AWS binary event stream (\c application/vnd.amazon.eventstream) on the I/O thread, as
        @ref installSseState() does for server-sent events: concrete implementations drain any body bytes already
        queued for @ref readData() and feed them to the decoder before returning.

        The decoder pushes each frame to \a queue as an untyped hash with the keys of
        AwsEventStream::AwsEventStreamFrame, \c headers (the decoded header values by name) and \c payload (binary),
        as AwsEventStream::AwsEventStreamDecoder::nextFrame() decodes them (\c cast<hash<AwsEventStreamFrame>>() gives
        the typed frame), after checking the
        prelude and message CRCs and the size limits of the protocol; a malformed frame or a CRC mismatch pushes a
        hash with \c err (\c AWS-EVENT-STREAM-FORMAT-ERROR or \c AWS-EVENT-STREAM-CRC-ERROR) and \c desc, then
        \c NOTHING, and the rest of the stream is discarded; the end of the stream pushes \c NOTHING, after an error
        if it ended inside a frame; a stream that did not end completely (reset by the server, or ended by the close
        of its connection) pushes an error item before \c NOTHING, as with @ref startSseStreaming().  \a notifier is
        signaled after queue updates.  Pass \c sse_install_eligible = \c True to @ref startStreaming() if the decoder
        may be installed after the response has ended.

        @param queue Queue that will receive the decoded frames
        @param notifier optional EventNotifier signaled after queue updates
        @param initial_body optional body bytes already consumed before installing the decoder

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not support the installation of a decoder

        @since HttpClientIo 1.0 (qore#7247)
    */
    installEventStreamState(Queue queue, *EventNotifier notifier, *data initial_body) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "AWS event-stream decoder installation is not supported by " + conn.getProtocol();
    }

    #! Starts an SSE streaming request with I/O-thread event parsing
    /** Creates a Queue and submits an SSE request where the I/O thread parses
        SSE events at double-newline boundaries and pushes parsed SseMessageInfo
        hashes to the Queue.  The caller reads parsed events from the Queue via
        Queue::get().

        This method returns a Queue because the I/O thread handles all SSE parsing
        — no additional SseStreamReader is needed.

        The end of the stream is signaled in the Queue as follows (see also @ref installSseState()):
        - a stream that the server ended completely pushes \c NOTHING alone: HTTP/2 \c END_STREAM (also when the
          server then resets the stream with \c RST_STREAM(NO_ERROR), as RFC 9113 section 8.1 allows), the end of an
          HTTP/3 stream (\c FIN), the last chunk of a chunked HTTP/1.1 response, the end of a body with a
          \c Content-Length, or the close of the connection that ends an HTTP/1.1 response that has neither (RFC 9112
          section 6.3)
        - a stream that ended otherwise pushes an error item, an untyped hash with the keys \c err (the error code)
          and \c desc (the description), and then \c NOTHING; the events received before the error precede it.
          This tells a truncated stream from a complete one: \c HTTP2-STREAM-RESET (the server reset the HTTP/2
          stream with \c RST_STREAM, whatever the error code, before \c END_STREAM), \c HTTP2-STREAM-REFUSED (the
          server refused the stream, also with a \c GOAWAY frame whose last stream ID excludes it),
          \c QUIC-STREAM-RESET (the server reset the HTTP/3 stream, whatever the error code, before its \c FIN),
          \c HTTP2-CONNECTION-CLOSED (the HTTP/2
          connection was closed before the stream ended, also after a \c GOAWAY frame), \c SOCKET-CLOSED (the
          HTTP/1.1 connection was closed before the end of a chunked or \c Content-Length body), another error of
          the connection, or \c SSE-EVENT-TOO-LARGE (an event exceeded the maximum event size)

        A consumer reads the Queue until \c NOTHING and checks each hash for an \c err key, ex:
        @code{.py}
%requires Mime
Queue q = stream.startSseStreaming("GET", "/events", {"Accept": MimeTypeSse});
while (exists (auto item = q.get())) {
    if (item.err) {
        throw item.err, item.desc;
    }
    # item is an event (SseMessageInfo)
}
        @endcode

        @param method HTTP method (e.g., "GET", "POST")
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param notifier optional EventNotifier signaled after parsed events,
               errors, or the end sentinel are pushed to the Queue

        @return the Queue that will receive parsed SSE events

        @throw HTTPCLIENT-STREAMING-NOT-SUPPORTED if the protocol does not support SSE streaming
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TIMEOUT if connection establishment times out
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream is not started and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream
    */
    Queue startSseStreaming(string method, string path, *hash<auto> headers, *data body,
            *EventNotifier notifier) {
        throw "HTTPCLIENT-STREAMING-NOT-SUPPORTED",
            "SSE streaming is not supported by " + conn.getProtocol();
    }

    #! Starts an SSE streaming request with notifier wakeups for queued events
    /** @return a hash with \c queue and \c notifier keys

        @see startSseStreaming()
    */
    hash<auto> startSseStreamingWithNotifier(string method, string path, *hash<auto> headers, *data body) {
        EventNotifier notifier();
        Queue queue = startSseStreaming(method, path, headers, body, notifier);
        return {
            "queue": queue,
            "notifier": notifier,
        };
    }

    #! Returns the monotonic timestamp (in microseconds) of the last non-empty data received on this stream, or 0
    /** Same monotonic clock as @ref Qore::clock_get_monotonic_us().  Updated as data arrives on the stream,
        including partial SSE events or partial WebSocket messages before a complete item is queued.
    */
    int getLastDataUs() {
        return 0;
    }

    #! Returns @ref True if the stream had no data to read for the idle period (qore#10349)
    /** Data that has arrived and was not read yet, because the I/O thread of the connection is late, does not count as
        idle time: if this can only be told after one more read, the method requests that in the I/O thread of the
        connection and returns @ref False; call it again after a short time.  Does not wait.

        The base class goes by the time of @ref getLastDataUs() alone.

        @param since_us the monotonic time in microseconds of the last activity known to the caller (same clock as
        @ref Qore::clock_get_monotonic_us()); a later time of the last data of the stream takes its place
        @param idle_us the idle period in microseconds

        @since HttpClientIo 1.44
    */
    bool isIdle(int since_us, int idle_us) {
        return clock_get_monotonic_us() - max(since_us, getLastDataUs()) >= idle_us;
    }

    #! Send a QUIC DATAGRAM frame on this stream's datagram channel (RFC 9221/9297)
    /** @param data the datagram payload to send

        @throw QUIC-DATAGRAM-NOT-SUPPORTED if the protocol does not support QUIC datagrams
        (e.g., HTTP/2)
        @throw QUIC-DATAGRAM-SIZE-ERROR if the datagram is larger than getMaxDatagramSize()
        @throw QUIC-DATAGRAM-BUFFER-FULL if too many datagrams wait to be sent on the connection (see
        @ref Qore::Socket::submitQuicDatagram() "Socket::submitQuicDatagram()"); the datagram is not sent, and
        the sender leaves it out, as a datagram can be lost anyway
        @throw QUIC-STREAM-CLOSED if the connection is closed
    */
    sendDatagram(binary data) {
        throw "QUIC-DATAGRAM-NOT-SUPPORTED",
            "QUIC datagrams are only supported over HTTP/3; this stream uses "
            + conn.getProtocol();
    }

    #! Read the next incoming QUIC datagram on this stream's channel (RFC 9221/9297)
    /** Up to 1024 datagrams and 1 MiB that have not been read are kept from the first call on; further ones are
        dropped, as the network can drop them.  Before the first call, up to 4096 datagrams and 4 MiB are kept for all
        streams of the connection together, of which the first call takes as many as those limits allow.  Datagrams can
        be read after the response has ended.

        @param timeout_ms read timeout

        @return the datagram payload, or NOTHING on timeout

        @throw QUIC-DATAGRAM-NOT-SUPPORTED if the protocol does not support QUIC datagrams
    */
    *binary readDatagram(timeout timeout_ms = 30s) {
        throw "QUIC-DATAGRAM-NOT-SUPPORTED",
            "QUIC datagrams are only supported over HTTP/3; this stream uses "
            + conn.getProtocol();
    }

    #! Check if the remote peer supports QUIC datagrams on this connection
    /** @return True if datagrams are supported, False otherwise
    */
    bool isDatagramSupported() {
        return False;
    }

    #! Get the maximum datagram payload size for this connection
    /** @return maximum payload size in bytes, or 0 if datagrams not supported
    */
    int getMaxDatagramSize() {
        return 0;
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that a read of a streamed response calls before it takes the next item from its channel
    /** For tests (qore#8145): the hook is process-wide (it is called by @ref readData() of every HTTP/1.1, HTTP/2 and
        HTTP/3 stream in the process), so only trusted code with process control can set it, and the method exists
        only in a debug build of the library

        @param hook the hook, called in the reading thread after the read found that the stream has not ended and
        right before it takes the next item from the channel of the stream (or waits for one), or @ref nothing to
        remove it; an exception that it raises is logged and ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetReadWaitHook(*code<nothing()> hook) [dom=PROCESS_CONTROL] {
        # the method's functional domain refuses a caller restricted from process control; restricted Programs load
        # this module, so it does not call Program::getCallerCapabilityMask(), which is of that domain itself
        SandboxManager::checkProcessWideRegistrationOf("set the read-wait hook of HTTP client streams", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the read-wait hook of HTTP client streams from a context with "
                "restricted process control";
        }
        dbg_read_wait_hook = hook;
    }

    #! Sets the test hook that a request calls right before it submits its request on its connection
    /** For tests (qore#9137): the hook is process-wide (it is called by @ref request(), @ref submitAsync() and
        @ref startStreaming() of every stream in the process), so only trusted code with process control can set it,
        and the method exists only in a debug build of the library

        @param hook the hook, called with the connection of the request in the requesting thread after the connection
        was found ready and right before the request is submitted on it, or @ref nothing to remove it; an exception
        that it raises is logged and ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetBeforeSubmitHook(*code<nothing(HttpClientConnection)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the before-submit hook of HTTP client streams", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the before-submit hook of HTTP client streams from a context with "
                "restricted process control";
        }
        dbg_before_submit_hook = hook;
    }

    #! Sets the test hook that a request calls right before it checks whether its connection is ready
    /** For tests (qore#9143): the hook is process-wide (it is called by @ref request() of every stream in the
        process), so only trusted code with process control can set it, and the method exists only in a debug build of
        the library

        @param hook the hook, called with the connection of the request in the requesting thread after the request
        took the connection from its manager and right before it checks whether the connection is ready, or
        @ref nothing to remove it; an exception that it raises is logged and ignored

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetBeforeReadyCheckHook(*code<nothing(HttpClientConnection)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the before-ready-check hook of HTTP client streams",
            hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the before-ready-check hook of HTTP client streams from a context "
                "with restricted process control";
        }
        dbg_before_ready_check_hook = hook;
    }
    #! @endcond
%endif

    #! Takes the next item of a streamed response from the channel that the I/O thread fills (qore#8145)
    /** The I/O thread delivers the end of a stream (\c end_stream or an error) as an item of the channel and closes
        the channel after it, so a channel that is closed and empty belongs to a stream that has ended.
        @ref Qore::Thread::Channel::recv() "Channel::recv()" returns @ref nothing for such a channel, also when the
        channel is closed while it waits, as does @ref Qore::Thread::Channel::tryRecv() "Channel::tryRecv()";
        this method tells that apart from a timeout, so that a read made while the end of the stream is still
        arriving raises \c HTTPCLIENT-STREAM-CLOSED like a read made after it.

        @param ch the channel of the stream
        @param wait_timeout the longest wait for an item; 0 takes an item only if one is queued (for
        @ref Qore::Thread::Channel::recv() "Channel::recv()", 0 would mean an unlimited wait), and a negative value
        waits without limit
        @param closed_desc the description of the \c HTTPCLIENT-STREAM-CLOSED exception

        @return a hash with the item under key \c value, or @ref nothing if no item arrived in the time given

        @throw HTTPCLIENT-STREAM-CLOSED the channel is closed and empty: the stream has ended
    */
    private *hash<auto> takeStreamItem(Channel ch, timeout wait_timeout, string closed_desc) {
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_read_wait_hook) {
            callReadWaitHook();
        }
        if (wait_timeout == 0ms) {
            *hash<auto> tr = ch.tryRecv();
            if (exists tr) {
                return {"value": tr.value};
            }
        } else {
            try {
                auto v = ch.recv(wait_timeout);
                # nothing is also the result of a channel that is closed and empty, including one that was closed
                # while recv() waited; the I/O thread queues no such item, and no item is queued after the close
                if (exists v || !ch.isClosed() || !ch.empty()) {
                    return {"value": v};
                }
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err == "CHANNEL-TIMEOUT") {
                    return NOTHING;
                }
                rethrow;
            }
        }
        # a channel that is closed and empty belongs to a stream that has ended; one that is only empty (tryRecv()
        # found nothing) has no item yet
        if (ch.isClosed() && ch.empty()) {
            throw "HTTPCLIENT-STREAM-CLOSED", closed_desc;
        }
        return NOTHING;
    }

    #! Records that @ref readData() returns the end of the stream, and returns the value it returns (qore#8145)
    /** @note the caller must not hold @ref lock
    */
    private hash<auto> returnStreamEnd(hash<auto> end) {
        AutoLock al(lock);
        stream_end_returned = True;
        return end;
    }

    #! Calls the read-wait test hook, if any (a debug build of the library only; see dbgSetReadWaitHook())
    /** An exception of the hook is logged and ignored
    */
    private callReadWaitHook() {
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_read_wait_hook) {
            try {
                dbg_read_wait_hook();
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "the read-wait test hook raised an exception: %s",
                    log_get_masked_exception_string(ex));
            }
        }
    }

    #! Calls the before-submit test hook if one is set (a debug build of the library only; see dbgSetBeforeSubmitHook())
    /** For the streaming submits of the protocol handles, which cannot read the hook (qore#9143)
    */
    private callBeforeSubmitHookIfSet() {
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_submit_hook) {
            callBeforeSubmitHook();
        }
    }

    #! Calls the before-submit test hook, if any (a debug build of the library only; see dbgSetBeforeSubmitHook())
    /** An exception of the hook is logged and ignored
    */
    private callBeforeSubmitHook() {
        try {
            dbg_before_submit_hook(conn);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::ERROR, "the before-submit test hook raised an exception: %s",
                log_get_masked_exception_string(ex));
        }
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (logger) {
            string prefix = exists stream_id
                ? sprintf("HttpClientStreamHandle[%d/%s]: ", stream_id, conn.getProtocol())
                : sprintf("HttpClientStreamHandle[%s]: ", conn.getProtocol());
            call_function_args(\logger.log(), (level, prefix + fmt) + argv);
        }
    }
}

#! A Future that supports cancellation of the underlying HTTP stream
/** Wraps a raw protocol Future with a reference to the stream handle, enabling
    callers to cancel an in-flight HTTP request via @ref cancel().

    When @ref cancel() is called, the stream handle's
    @ref HttpClientStreamHandle::cancel() "cancel()" method is invoked, which
    sends a protocol-level cancellation (e.g., RST_STREAM for HTTP/2, STOP_SENDING
    for HTTP/3) and rejects the internal Promise so that any thread blocked on
    @ref get() receives a \c HTTPCLIENT-CANCELLED exception.

    @par Example
    @code{.py}
HttpCancellableFuture f = mgr.requestAsync("https://api.example.com", "POST", "/v1/chat", hdr, body);
# ... later, if the request should be cancelled:
f.cancel();
    @endcode

*/
public class HttpCancellableFuture inherits Future<auto> {
    private {
        #! The raw protocol Future from submitAsync()
        Future real_future;

        #! The stream handle for I/O-level cancellation
        *HttpClientStreamHandle stream_handle;

        #! Optional cancellation closure for composite async operations
        *code<bool()> cancel_func;
    }

    #! Creates a new HttpCancellableFuture
    /** @param real_future the raw protocol Future
        @param stream_handle the stream handle to cancel on cancel()
    */
    constructor(Future real_future, HttpClientStreamHandle stream_handle) {
        self.real_future = real_future;
        self.stream_handle = stream_handle;
    }

    #! Creates a new HttpCancellableFuture with a custom cancellation handler
    /** @param real_future the raw protocol Future
        @param cancel_func closure that cancels the in-flight operation
    */
    constructor(Future real_future, code<bool()> cancel_func) {
        self.real_future = real_future;
        self.cancel_func = cancel_func;
    }

    #! Blocks the calling thread until the result is available or an error occurs
    /** @param timeout_ms timeout; 0 means wait indefinitely
        @return the value set by the associated Promise
    */
    auto get(timeout timeout_ms = 0) {
        return real_future.get(timeout_ms);
    }

    #! Returns True if the Future has been resolved or rejected
    bool isDone() {
        return real_future.isDone();
    }

    #! Returns True if the Future has been rejected with an error
    bool isError() {
        return real_future.isError();
    }

    #! Cancels the in-flight HTTP request
    /** Calls @ref HttpClientStreamHandle::cancel() to send a protocol-level
        cancellation and reject the internal Promise. Any thread blocked on
        @ref get() will receive a \c HTTPCLIENT-CANCELLED exception.

        @return True if the cancellation was initiated, False if already complete
    */
    bool cancel() {
        if (real_future.isDone()) {
            return False;
        }
        if (cancel_func) {
            return cancel_func();
        }
        if (stream_handle) {
            stream_handle.cancel();
            return True;
        }
        return False;
    }
}


#! A future that decodes the content encoding of a response when it is resolved
/** The response is decoded on the caller's thread, once; see HttpClientStreamHandle::normalizeResponseBody().
*/
class DecodingResponseFuture inherits Future<auto> {
    private {
        Future real_future;
        int max_size;
        string assumed_encoding;
        bool decode_text;
        bool decode_content;
        Mutex m();
        bool decoded;
        auto rv;
    }

    constructor(Future real_future, int max_size, string assumed_encoding, bool decode_text = True,
            bool decode_content = True) {
        self.real_future = real_future;
        self.max_size = max_size;
        self.assumed_encoding = assumed_encoding;
        self.decode_text = decode_text;
        self.decode_content = decode_content;
    }

    #! Blocks until the response is available, then decodes and returns it
    /** @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the decoded body exceeds the maximum response body size
    */
    auto get(timeout timeout_ms = 0) {
        auto resp = real_future.get(timeout_ms);
        AutoLock al(m);
        if (!decoded) {
            rv = resp.typeCode() == NT_HASH
                ? HttpClientStreamHandle::normalizeResponseBody(resp, max_size, assumed_encoding, decode_text,
                    decode_content)
                : resp;
            decoded = True;
        }
        return rv;
    }

    bool isDone() {
        return real_future.isDone();
    }

    bool isError() {
        return real_future.isError();
    }

    bool cancel() {
        return real_future.cancel();
    }
}

} # namespace HttpClientIo
