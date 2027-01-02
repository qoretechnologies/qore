# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientRequestPollOperation.qc a non-blocking HTTP request that follows redirects

/* HttpClientRequestPollOperation.qc Copyright 2026 Qore Technologies, s.r.o.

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
#! Options for @ref HttpClientRequestPollOperation
/** @since HttpClientIo 1.0
*/
public hashdecl HttpClientRequestPollOptions {
    #! The goal of the operation as returned by @ref HttpClientRequestPollOperation::getGoal()
    string goal = "http-request";

    #! If @ref True, only a connection is established and no request is sent
    /** The output is then a hash with the \c url (the origin) and \c protocol keys
    */
    bool connect_only = False;

    #! If @ref True, the operation completes once the final response headers have been received
    /** The response body is not read and the stream is canceled; use for responses whose body is not needed
    */
    bool headers_only = False;

    #! If @ref True, the operation completes once the final response headers have been received, and the stream is
    #! handed over to the caller
    /** The output has no body; the body received with the headers is returned by
        @ref HttpClientRequestPollOperation::getInitialBody(), and the rest of the body is read from the stream
        returned by @ref HttpClientRequestPollOperation::getStream().  After a \c 101 response to an HTTP/1.1
        request that asked for a protocol upgrade, the connection belongs to the caller, as with
        @ref HttpClientConnectionManager::acquireAndStartStreaming(): it is closed when the stream is released (with
        the operation) unless the caller took its socket over (since HttpClientIo 1.0, qore#7500)
    */
    bool keep_stream = False;

    #! If @ref True, the request body stays open for bidirectional streaming
    /** Required for an extended \c CONNECT request (RFC 8441 / RFC 9220) with \c headers_only
    */
    bool body_streaming = False;

    #! The time to wait for the response, including all redirects; 0 means the \c request_timeout option of the
    #! connection manager
    /** The \c io_timeout option of the connection manager applies as well
    */
    timeout timeout = 0;

    #! The number of failed connection attempts retried; the \c max_request_retries option of the connection
    #! manager if not set
    *int max_connect_retries;

    #! The maximum number of redirects to follow; the \c max_redirects option of the connection manager if not set
    /** It can only lower the manager's limit: a value above the manager's \c max_redirects option is taken as that
        option, and a negative value is refused (see @ref HttpClientConnectionManager::getRequestMaxRedirects()
        "HttpClientConnectionManager::getRequestMaxRedirects()"; qore#9035)
    */
    *int max_redirects;

    #! If @ref True, redirect responses are returned instead of followed; the \c redirect_passthru option of the
    #! connection manager if not set
    *bool redirect_passthru;

    #! If @ref False, a body with a content coding (\c Content-Encoding) is returned as received; if not set, the
    #! body is decoded unless the \c encoding_passthru option of the connection manager is set
    *bool decode_content;

    #! If @ref False, a text body is returned as binary data after its content encoding is decoded
    bool decode_text = True;

    #! The encoding assumed for text response bodies whose encoding is not determined otherwise; the
    #! \c assume_encoding option of the connection manager if not set
    *string assume_encoding;

    #! Credentials for HTTP authentication; if not set, any user information in the URL
    /** The credentials are sent only to the origin of the URL; a 401 challenge is answered once for each request
        sent.  See @ref HttpUtil::HttpAuthenticator "HttpAuthenticator".
    */
    *hash<HttpClientCredentials> credentials;

    #! The cookie jar that supplies and stores the cookies of the request; if not set, the cookie jar of the
    #! connection manager
    /** @since HttpClientIo 1.0
    */
    *CookieJar cookie_jar;

    #! If @ref False, no cookies are sent or stored for the request
    /** @since HttpClientIo 1.0
    */
    bool cookies = True;

    #! The maximum size in bytes of the response body, as received and after its content encoding is decoded; if
    #! not set, the \c max_response_body_size option of the connection manager; 0 means no limit
    /** @since HttpClientIo 1.0
    */
    *int max_response_body_size;

    #! Further header names carrying credentials, compared case-insensitively, stripped on cross-origin redirects
    #! alongside the headers that carry credentials by their names (see @ref HttpUtil::HttpRedirectFollower)
    /** Merged with @ref HttpClientConnectionManagerOptions::sensitive_headers.

        @since HttpClientIo 1.0
    */
    *list<string> sensitive_headers;

    #! The request target (a path with any query), given separately from the URL of the operation
    /** If set, only the scheme, host, and port of the URL are used, and its path and query are ignored, as with
        @ref HttpClientConnectionManager::request(): the target is percent-encoded where necessary (see
        @ref HttpUtil::HttpRedirectFollower::encodeTarget() "HttpRedirectFollower::encodeTarget()"), any fragment is
        removed, as from the path of the URL, so it is never sent to the server, and a \c "/" is prepended if it does
        not start with one; it is never parsed as part of a URL, so a \c ":" or an \c "\@"
        in it (ex: <tt>/p?t=12:00&e=a\@b.example</tt>) or a target that starts with \c "//" cannot change the host
        that the request is sent to (qore#8827)

        @since HttpClientIo 1.0
    */
    *string path;

    #! Optional per-request callback receiving @ref HttpClientAttemptInfo for each physical wire attempt
    /** Invoked on the thread driving the poll operation (including async I/O controller threads) outside internal
        locks and before the operation's Future settles; must not block or perform waiting I/O.

        @since HttpClientIo 1.53
    */
    *code<nothing(hash<HttpClientAttemptInfo>)> attempt_callback;

    #! Optional initial attempt cause override (e.g. \c "auth_replay")
    /** @since HttpClientIo 1.54
    */
    *string attempt_cause;

    #! Optional sanitized reason token for @ref attempt_cause
    /** @since HttpClientIo 1.54
    */
    *string attempt_cause_reason;
}

#! The settlement of the Future of an HttpClientRequestPollOperation, made once the operation's lock is released
hashdecl HttpClientRequestSettlement {
    #! The Promise of the operation
    Promise promise;
    #! The output, if the operation completed
    auto output;
    #! The error, if the operation failed or was canceled
    *hash<ExceptionInfo> error;
}

#! Holds the settlement of the Future of an HttpClientRequestPollOperation until the method that made it passes it on
/** The operation's lock is held whenever it is set or taken.  A method that settles the Future reads it through a
    local reference, so that a settlement already made (and the Promise in it) is passed on also when another thread
    deletes the operation while the method holds the lock (qore#9101)

    @note this covers a delete after the settlement was made; a delete before it frees the Promise, which rejects the
    Future with \c PROMISE-ERROR, and the method that holds the lock raises \c OBJECT-ALREADY-DELETED at its next use
    of a member of the operation
*/
class HttpClientRequestSettlementHolder {
    private {
        *hash<HttpClientRequestSettlement> settlement;
        *list<hash<HttpClientAttemptInfo>> pending_attempts;
    }

    #! Keeps the settlement made with the operation's lock held
    set(hash<HttpClientRequestSettlement> s) {
        settlement = s;
    }

    #! Returns the settlement, if any, and clears it
    *hash<HttpClientRequestSettlement> take() {
        return remove settlement;
    }

    #! Queues an attempt record while the operation's lock is held
    addAttempt(hash<HttpClientAttemptInfo> info) {
        push pending_attempts, info;
    }

    #! Returns queued attempt records, if any, and clears them
    *list<hash<HttpClientAttemptInfo>> takeAttempts() {
        return remove pending_attempts;
    }
}

#! A non-blocking HTTP request with an @ref HttpClientConnectionManager that follows redirects
/** Supports HTTP/1.1, HTTP/2, and HTTP/3 as negotiated by the connection manager.  No blocking I/O is performed on
    the calling thread: connection readiness is waited for with the connection manager's event notifiers, and the
    response is read from the stream as it arrives, so the operation can be driven by
    @ref Qore::Socket::poll() "Socket::poll()" in a loop (see @ref Qore::AbstractPollOperation), or started in the
    background with @ref startAsync(), which returns a Future for the response.  The Future is settled after the
    operation released its lock, and the method that settles it uses the operation no more after that, so the caller
    can delete the operation as soon as the Future returns without a lock error (qore#9101).

    The request follows redirects like @ref HttpClientConnectionManager::request(), with the rules of
    @ref HttpUtil::HttpRedirectFollower "HttpRedirectFollower": the cookie jar of the connection manager supplies the
    cookies for each target and stores the cookies of each response, and a redirect to another origin is sent on a
    connection to that origin.

    The output is a @ref HttpClientResponseInfo hash with the \c effective_url and \c redirects keys set; the body is
    decoded according to its content encoding and character set by the rules of
    @ref HttpClientStreamHandle::normalizeResponseBody().  A body larger than the \c max_response_body_size option of
    the connection manager fails the request with \c HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE as soon as the limit is
    exceeded.

    Subclasses can build another output from the response by reimplementing @ref buildOutput(), and report errors
    with other error codes by reimplementing @ref translateError(); a subclass can change the \c method,
    \c headers, \c body, and \c opts members in its constructor, before the operation is started.

    @par Example:
    @code{.py}
HttpClientConnectionManager mgr();
HttpClientRequestPollOperation op(mgr, "https://example.com/docs");
while (!op.goalReached()) {
    *hash<SocketPollInfo> info = op.continuePoll();
    if (info) {
        Socket::poll((info,), 30000);
    }
}
hash<HttpClientResponseInfo> resp = op.getOutput();
    @endcode

    @since HttpClientIo 1.0
*/
public class HttpClientRequestPollOperation inherits Qore::AbstractPollOperation<auto> {
    public {
        #! Waiting for a connection
        const ST_CONNECTING = "connecting";
        #! Waiting for the response
        const ST_RECEIVING = "receiving";
        #! Complete
        const ST_COMPLETE = "complete";
        #! Aborted or failed
        const ST_ABORTED = "aborted";

        #! The maximum time in milliseconds between two wakes of the operation while waiting for an event
        const PollTimeoutMs = 1000;
    }

    private {
        #! The connection manager
        HttpClientConnectionManager mgr;
        #! The options
        hash<HttpClientRequestPollOptions> opts;
        #! The URL of the request
        string url;
        #! The method of the first request; a subclass can change it before the operation is started
        string method;
        #! The request target of the first request
        string path;
        #! The headers of the first request; a subclass can change them before the operation is started
        hash<auto> headers = {};
        #! The body of the first request; a subclass can change it before the operation is started
        *data body;
        #! Follows redirects and holds the next request; created with the first request when the operation starts
        *HttpRedirectFollower rf;
        #! Answers the authentication challenges of the origin of the request, if the request has credentials
        *HttpAuthenticator auth;
        #! The authentication state of the current request; see HttpClientConnectionManager::prepareRequestHeaders()
        hash<auto> auth_state;
        #! True if the current response is an authentication challenge that is answered
        bool auth_retry = False;
        #! True once a proxy authentication challenge for a CONNECT request was answered
        bool proxy_connect_answered = False;
        #! True once an HTTP2-ALPN-ERROR fallback to HTTP/1.1 has been performed in auto mode
        bool alpn_h1_fallback_done = False;
        #! the error of the last attempt that was retried or resent, with the errors of the attempts before it in its
        #! \c last_attempt_error keys, which the error that ends the request reports (qore#6849, qore#9114)
        *hash<auto> retried_error;
        #! the error that the operation was ended with before it was complete, for its Future; see @ref endRequest()
        *hash<ExceptionInfo> end_error;
        #! The deadline for the response, if any, as a wall-clock date: only for subclasses that set it (deprecated)
        /** The operation keeps its deadline on the monotonic clock (@ref deadline_us), so that a change of the system
            clock does not end the request early or late (#6455).  A subclass that sets this member, as subclasses of
            earlier versions did, still sets the deadline: the date is converted to the monotonic clock when the
            operation next reads its deadline (see @ref getDeadlineUs()).  Use @ref setDeadlineTimeout() instead.
            The class no longer sets this member: a subclass that reads it gets @ref nothing and must use
            @ref getDeadlineUs() to read the deadline.
        */
        *date deadline;
        #! The deadline for the response, if any, on the monotonic clock in microseconds (@ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()")
        *int deadline_us;
        #! The time the current request was sent, for the inactivity timeout, on the monotonic clock in microseconds
        *int sent_us;

        #! The current state
        string state = ST_CONNECTING;
        #! The connection handed back by the last acquisition step
        *HttpClientConnection tracked;
        #! the wait for connections that the starter's sandbox cannot decide on yet, if the last step gave one
        *HttpClientUndecidedWait undecided;
        #! Failed connection attempts
        int failures = 0;
        #! The decisions to send the request again after a transport error; see HttpClientConnectionManager
        hash<HttpClientResendInfo> resend();
        #! The connection readiness notifier
        *EventNotifier conn_notifier;
        #! True if @ref conn_notifier was signaled by this object
        bool self_signaled = False;
        #! The response notifier
        EventNotifier io_notifier();
        #! The current stream
        *HttpClientStreamHandle stream;
        #! The response headers of the current request
        *hash<auto> response;
        #! The body received for the current request
        list<binary> body_chunks = ();
        #! The size of the body received for the current request
        int body_size = 0;
        #! True if the current response is a redirect to follow
        bool redirecting = False;

        #! An earlier hop or attempt submitted the request, even if the current connection fails.
        bool previous_submission = False;
        #! True if the whole response was received when the stream was handed over
        bool stream_complete = False;

        #! The output
        auto output;
        #! True once the output is available
        bool done = False;

        #! The Promise resolved with the output when the operation was started with @ref startAsync()
        *Promise promise;
        #! True once @ref promise was resolved or rejected
        bool promise_done = False;
        #! The settlement of @ref promise that the method that made it passes on once it released the lock
        /** A method that settles the Future reads it through a local reference (\c s_pin), like the lock
        */
        HttpClientRequestSettlementHolder settlement();

        #! Serializes the caller, async I/O controller workers, and cancellation
        /** A method that the async I/O controller calls, or that settles the Future, locks it through a local
            reference (\c m_pin), so that an operation deleted in another thread while the method holds the lock does
            not destroy the lock with it (\c LOCK-ERROR)
        */
        Mutex m();
    }

    # not for subclasses: it decides what the request may do (see HttpClientRequestScope)
    private:internal {
        #! Whom the request is made for; see HttpClientOwnerIdentity::getStarter() (qore#9992)
        /** An I/O thread acts for this code only once it started the operation with @ref startAsync() */
        *HttpClientOwnerIdentity starter;

        #! The code that made the operation, and so chose its request
        HttpClientOwnerIdentity maker();

        #! @ref True during the first step of startAsync(), which ends when the request is sent (qore#9992)
        bool starting = False;

        #! Optional per-request physical attempt callback captured at construction (qore#9838)
        *code<nothing(hash<HttpClientAttemptInfo>)> attempt_cb;
        #! Cause of the current physical attempt
        string attempt_cause = "first";
        #! Sanitized reason token for @ref attempt_cause
        *string attempt_cause_reason;
        #! Monotonic start timestamp (us) of the current physical attempt
        int attempt_start_us = 0;
        #! True once the current physical attempt has been queued for emission
        bool attempt_reported = False;
    }

    #! Creates the operation; no I/O is performed until @ref continuePoll() or @ref startAsync() is called
    /** @param mgr the connection manager to use; the operation does not close it
        @param url the absolute URL of the request, including any path and query (unless the \c path option gives
        the request target); user information is not used
        @param method the HTTP method
        @param headers request headers
        @param body the request body, if any
        @param opts options for the operation

        @throw HTTPCLIENT-URL-ERROR the URL cannot be parsed (the message gives no form of it) or has no host
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL the URL has a scheme other than \c http or \c https
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field frames the message or is specific to the connection
        (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-OPTION-ERROR the \c max_redirects option is negative
    */
    constructor(HttpClientConnectionManager mgr, string url, string method = "GET", *hash<auto> headers,
            *data body, *hash<HttpClientRequestPollOptions> opts) {
        self.mgr = mgr;
        starter = HttpClientOwnerIdentity::getStarter(maker, self, True, False);
        self.opts = opts ?? <HttpClientRequestPollOptions>{};
        self.attempt_cb = self.opts.attempt_callback;
        if (self.attempt_cb) {
            self.attempt_cause = self.opts.attempt_cause ?? "first";
            self.attempt_cause_reason = self.opts.attempt_cause_reason;
            self.attempt_start_us = clock_get_monotonic_us();
        }
        # a negative redirect limit is refused before any I/O; the limit is capped at the manager's limit when the
        # redirect follower is created (getFollower()), so that a value that a subclass changes in the options after
        # construction is capped too; a subclass that overrides getFollower() makes its own follower, as the cap is a
        # bound for callers of the operation, not a privilege boundary against its subclasses (qore#9035)
        if (exists self.opts.max_redirects) {
            mgr.getRequestMaxRedirects(self.opts.max_redirects);
        }
        check_http_request_headers(headers, True, body, self.opts.body_streaming);
        if (!mgr.getAllowGetBody()) {
            check_http_request_body(method, body, self.opts.body_streaming);
        }
        # the URL is parsed before it is checked, so that the error for a URL that the parser refuses is the parser's,
        # which gives no form of the URL (qore#8959)
        try {
            parse_url(url);
        } catch (hash<ExceptionInfo> ex) {
            throw "HTTPCLIENT-URL-ERROR", ex.desc;
        }
        *list<*string> parts = (url =~ x/^([A-Za-z][A-Za-z0-9+.-]*):\/\/([^\/?#]*)([^#]*)/s);
        if (!parts || !parts[1].val()) {
            throw "HTTPCLIENT-URL-ERROR", sprintf("URL %y has no host", HttpClientRequestPollOperation::safeUrl(url));
        }
        string scheme = parts[0].lwr();
        if (scheme != "http" && scheme != "https") {
            throw "HTTP-CLIENT-UNKNOWN-PROTOCOL", sprintf("URL %y has unsupported scheme %y; expecting \"http\" or "
                "\"https\"", HttpClientRequestPollOperation::safeUrl(url), scheme);
        }
        try {
            HttpRedirectFollower::parseOrigin(url);
        } catch (hash<ExceptionInfo> ex) {
            throw "HTTPCLIENT-URL-ERROR", ex.desc, ex.arg;
        }
        self.url = url;
        self.method = method;
        # a target given separately is never joined to the URL and parsed with it, where a ':' and an '@' in it could
        # be read as user information and the text after the '@' as the host (qore#8827)
        # the target comes from the reading of parse_url(), which gives the server: the text after the authority is
        # not the target where the reading takes user information past it (ex: a raw '/' in a password) (qore#9640)
        path = HttpRedirectFollower::encodeTarget(exists self.opts.path
            ? self.opts.path
            : (get_http_url_reading(url).target ?? ""));
        if (path !~ /^\//) {
            path = "/" + path;
        }
        if (headers) {
            self.headers = headers;
        }
        self.body = body;
        # 0 means no overall deadline; see the io_timeout option of the connection manager
        timeout to = self.opts.timeout > 0 ? self.opts.timeout : mgr.getRequestTimeout();
        setDeadlineTimeout(to);
    }

    #! Sets the deadline of the operation to the given time from now, on the monotonic clock
    /** @param to the time from now; 0 or less removes the deadline

        @since HttpClientIo 1.0
    */
    private setDeadlineTimeout(timeout to) {
        remove deadline;
        deadline_us = to > 0 ? clock_get_monotonic_us() + to * 1000 : NOTHING;
    }

    #! Returns the deadline of the operation on the monotonic clock in microseconds, if any
    /** A deadline that a subclass set as a wall-clock date in @ref deadline (deprecated) is converted to the monotonic
        clock here, once

        @since HttpClientIo 1.0
    */
    private *int getDeadlineUs() {
        if (deadline) {
            deadline_us = clock_get_monotonic_us() + (deadline - now_us()).durationMicroseconds();
            remove deadline;
        }
        return deadline_us;
    }

    #! Returns the time left until the deadline in milliseconds, rounded up, at least 1, or @ref nothing without one
    private *int getDeadlineWaitMs() {
        *int d = getDeadlineUs();
        if (!d) {
            return;
        }
        int left_us = d - clock_get_monotonic_us();
        return left_us > 0 ? (left_us + 999) / 1000 : 1;
    }

    #! Returns the goal
    string getGoal() {
        return opts.goal;
    }

    #! Returns the state: \c "connecting", \c "receiving", \c "complete", or \c "aborted"
    string getState() {
        AutoLock al(m);
        return state;
    }

    #! Returns @ref True once the output is available
    bool goalReached() {
        AutoLock al(m);
        return done;
    }

    #! Returns the output, or @ref nothing if the operation is not complete
    /** @return a @ref HttpClientResponseInfo hash, unless a subclass builds another output; with the
        \c connect_only option, a hash with the \c url and \c protocol keys
    */
    auto getOutput() {
        AutoLock al(m);
        return output;
    }

    #! Returns the connection manager
    HttpClientConnectionManager getConnectionManager() {
        return mgr;
    }

    #! Returns the stream of the response with the \c keep_stream option, once the output is available
    /** The caller reads the rest of the response body from the stream, and cancels it if the body is not read
    */
    *HttpClientStreamHandle getStream() {
        AutoLock al(m);
        return opts.keep_stream && done ? stream : NOTHING;
    }

    #! Returns the body received with the response headers with the \c keep_stream option
    list<binary> getInitialBody() {
        AutoLock al(m);
        return opts.keep_stream ? body_chunks : ();
    }

    #! Returns @ref True if the whole response was received when the stream was handed over with the
    #! \c keep_stream option
    bool isStreamComplete() {
        AutoLock al(m);
        return stream_complete;
    }

    #! Returns the absolute URL of the current request, without user information
    string getRequestUrl() {
        AutoLock al(m);
        return getFollower().getRequestUrl();
    }

    #! Continues the operation
    /** @return a poll hash while the operation needs more I/O, @ref nothing once the output is available

        @throw HTTPCLIENT-TIMEOUT the response was not received in time; a timeout while connecting after a retried
        connection attempt gives the error of that attempt (\c last_attempt_error in its argument, with the origin as
        \c url); a timeout while HTTP/3 still connects gives the error of the TCP connection of the protocol race
        that failed (\c failed_leg_error in its argument; see
        @ref HttpClientConnectionManager::withFailedLegError())
        @note any other error that ends a request that was sent again gives the error of the attempt that was sent
        again: its description ends with <tt>"; the attempt before failed with <err>: <desc>"</tt>, and its argument
        has \c last_attempt_error (qore#9114)
        @throw HTTPCLIENT-CONNECT-ERROR the connection could not be established
        @throw SOCKET-SSL-ERROR certificate verification failed; certificate refusals are not retried
        @throw NETWORK-ACCESS-DENIED the @ref sandboxing "sandbox" denies a connection; denials are not retried
        @throw FILESYSTEM-ACCESS-DENIED the @ref sandboxing "sandbox" denies the file of a UNIX domain socket
        @throw HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED the maximum number of redirects was exceeded
        @throw HTTP-CLIENT-REDIRECT-ERROR a redirect cannot be followed
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL a redirect location has an unsupported scheme
        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the response body exceeds the \c max_response_body_size option
        of the connection manager

        @note Other errors of the transport are raised as well; subclasses can translate errors with
        @ref translateError().  When the operation was started with @ref startAsync(), errors reject the Future
        instead of being raised.
    */
    *hash<SocketPollInfo> continuePoll() {
        # restricted code that had a part in the request can have methods of its own called in every step (qore#9992)
        return HttpClientOwnerIdentity::callLimited(starter, *hash<SocketPollInfo> sub () {
            return continuePollStep();
        });
    }

    #! Continues the operation; see @ref continuePoll()
    private:internal *hash<SocketPollInfo> continuePollStep() {
        # the Future is settled last, once the lock is released, and nothing of the operation is used then: the
        # caller that it wakes can delete the operation at once (qore#9101)
        *hash<HttpClientRequestSettlement> s;
        on_exit HttpClientRequestPollOperation::settle(s);
        *code<nothing(hash<HttpClientAttemptInfo>)> cb_pin = attempt_cb;
        *list<hash<HttpClientAttemptInfo>> emit_attempts;
        on_exit if (cb_pin && emit_attempts) {
            foreach hash<HttpClientAttemptInfo> info in (emit_attempts) {
                http_client_emit_attempt(cb_pin, info);
            }
        }
        Mutex m_pin = m;
        HttpClientRequestSettlementHolder s_pin = settlement;
        m_pin.lock();
        on_exit m_pin.unlock();
        on_exit {
            emit_attempts = s_pin.takeAttempts();
            s = s_pin.take();
        }
        while (True) {
            try {
                return continuePollIntern();
            } catch (hash<ExceptionInfo> ex) {
                # a request that failed after it got a stream, before any of its response was handed over, is sent
                # again on another connection if the connection manager decides so, as for its synchronous
                # requests: for example a request that the server refused without processing it, or one that failed
                # on a connection that closed; failed connection attempts are bounded in the connecting state
                if (ex.err == "HTTPCLIENT-TIMEOUT" && !done) {
                    HttpClientIoSocketAccess::retireTimedOutStream(stream);
                }
                if (stream && !done && rf && resendAfter(ex)) {
                    queueAttemptFailureLocked(ex);
                    # the error of every earlier attempt is kept, so that the request names the first cause
                    # (qore#9114); resendRequest() forgets it, as for a new request
                    previous_submission = previous_submission || stream.isSubmitted();
                    *hash<auto> before = retried_error;
                    cancelStream();
                    attempt_cause = "retry";
                    attempt_cause_reason = "transport_retry";
                    resendRequest();
                    # a request that was sent again names the error of the attempt that it was sent again for in a
                    # later error, also a timeout of its next connection
                    retried_error = before ? HttpClientRequestPollOperation::withRetriedError(ex, before) : ex;
                    continue;
                }
                queueAttemptFailureLocked(ex);
                # an attempt that failed after a resent one names the error that the request was sent again for
                # (qore#9114)
                if (retried_error) {
                    ex = HttpClientRequestPollOperation::withRetriedError(ex, retried_error);
                }
                if (previous_submission && !HttpClientConnectionManager::isIdempotentMethodStatic(method)) {
                    ex.arg = HttpClientConnectionManager::afterSubmission(ex.err, ex.arg);
                }
                cancelStream();
                state = ST_ABORTED;
                if (promise) {
                    rejectIntern(translateError(ex));
                    return;
                }
                raiseError(ex);
            }
        }
    }

    #! Starts the operation in the background with the async I/O controller of the connection manager
    /** The call returns at the latest when the request is sent; an I/O thread processes the response.

        The request may go to another origin than that of the client of the connection manager, for example to follow a
        redirect, only if the calling code may do so and also made the operation (qore#9992)

        @return a Future for the output of the operation; canceling the Future cancels the request

        @par Example:
        @code{.py}
HttpCancellableFuture f = new HttpClientRequestPollOperation(mgr, "https://example.com/data.json").startAsync();
hash<HttpClientResponseInfo> resp = f.get(30s);
        @endcode

        @throw HTTPCLIENT-STATE-ERROR the operation has already started
    */
    HttpCancellableFuture startAsync() {
        Future f;
        {
            Mutex m_pin = m;
            AutoLock al(m_pin);
            if (promise) {
                throw "HTTPCLIENT-STATE-ERROR", sprintf("operation %y was already started", opts.goal);
            }
            starter = HttpClientOwnerIdentity::getStarter(maker, self);
            if (starter) {
                starter.decideOrigin(mgr, url);
            }
            promise = new Promise();
            f = promise.getFuture();
        }
        # nobody gets the Future if the caller is stopped here, and its request can be sent already (qore#9806)
        on_error endRequest(True, HttpClientRequestPollOperation::getCanceledError(opts.goal));
        # the first step ends when the request is sent, also if the response has already arrived: an I/O thread
        # processes it, and follows a redirect without the rights of the calling code in a sandbox, so what the
        # request may do does not depend on how fast the server answers (qore#9992)
        *hash<SocketPollInfo> info;
        {
            starting = True;
            on_exit starting = False;
            info = continuePoll();
        }
        if (info) {
            mgr.submitPollOperation(<SocketPollOperationInfo>{
                "sock": info.socket,
                "spop": self,
                # the operation raises its own timeout errors first; a negative value means no timeout
                "to": getDeadlineUs() ? getDeadlineWaitMs() + PollTimeoutMs : -1,
                "owner": "httpclient-request:" + get_object_unique_hash(self),
                "has_on_complete": True,
            });
        }
        return new HttpCancellableFuture(f, \cancel());
    }

    #! Cancels the operation
    /** A Future returned by @ref startAsync() is rejected with \c HTTPCLIENT-CANCELLED

        @return @ref True if the operation was canceled, @ref False if it was already complete
    */
    bool cancel() {
        return endRequest(True, HttpClientRequestPollOperation::getCanceledError(opts.goal));
    }

    #! Aborts the operation
    abort() {
        endRequest(False);
    }

    #! Called by an async I/O controller when the operation completes, fails, times out, or is canceled
    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (done) {
            return;
        }
        hash<ExceptionInfo> ex;
        if (result.canceled) {
            ex = HttpClientRequestPollOperation::getCanceledError(opts.goal);
        } else if (result.ex) {
            ex = result.ex;
        } else {
            string detail = HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(stream);
            ex = <ExceptionInfo>{
                "err": "HTTPCLIENT-TIMEOUT",
                "desc": sprintf("no response received for %s %s within the timeout%s", rf ? rf.getMethod() : method,
                    http_client_diagnostic_target(rf ? rf.getRequestUrl() : url), detail),
            };
            # a subclass can reimplement it: it is called without the lock and with interrupts enabled
            try {
                ex = translateError(ex);
            } catch (hash<ExceptionInfo> ex1) {
                ex = ex1;
            }
        }
        endRequest(False, ex, !result.canceled && (!result.ex || result.ex.err == "HTTPCLIENT-TIMEOUT"));
    }

    #! Returns the error of a request that was canceled
    private:internal static hash<ExceptionInfo> getCanceledError(string goal) {
        return <ExceptionInfo>{
            "err": "HTTPCLIENT-CANCELLED",
            "desc": sprintf("request %y was canceled", goal),
        };
    }

    #! Ends the operation before it is complete: cancels its request, and rejects its Future with the error given
    /** Also ends the request of a caller that is interrupted or whose thread is canceled: the operation can be ended
        because of that, and its request would otherwise keep its place on the connection until the server answers
        (qore#9806).  The operation is ended with interrupts deferred, and the stream defers them itself while it is
        canceled.  The Future is rejected with @ref rejectIntern(), which a subclass, also one in a restricted
        %Program, can reimplement, and so without interrupts deferred; if that does not end, the Future is rejected
        without the subclass, with interrupts deferred.

        @param active_only @ref True to do nothing if the operation was already ended
        @param ex the error for the Future; none to leave the Future as it is
        @param timed_out @ref True if the request ran out of its time

        @return @ref False if the operation was complete, already ended with an error for its Future, or already ended
        with \a active_only
    */
    private:internal bool endRequest(bool active_only, *hash<ExceptionInfo> ex, *bool timed_out) {
        *hash<HttpClientRequestSettlement> s;
        # the Future is settled once the lock is released; an operation that is deleted meanwhile settles it all the same
        # (qore#9101)
        on_exit HttpClientRequestPollOperation::settle(s);
        *code<nothing(hash<HttpClientAttemptInfo>)> cb_pin = attempt_cb;
        *list<hash<HttpClientAttemptInfo>> emit_attempts;
        on_exit if (cb_pin && emit_attempts) {
            foreach hash<HttpClientAttemptInfo> info in (emit_attempts) {
                http_client_emit_attempt(cb_pin, info);
            }
        }
        Mutex m_pin = m;
        HttpClientRequestSettlementHolder s_pin = settlement;
        *hash<auto> end = defer_thread_cancel(*hash<auto> sub () { return endRequestIntern(active_only, ex); });
        if (!end) {
            return False;
        }
        if (end.attempts) {
            emit_attempts = end.attempts;
        }
        on_error if (ex && !s) {
            s = defer_thread_cancel(*hash<HttpClientRequestSettlement> sub () { return rejectRequestIntern(ex); });
        }
        if (end.stream) {
            # an error, such as the interrupt of the caller, does not keep the request from being canceled
            on_exit {
                try {
                    end.stream.cancel();
                } catch (hash<ExceptionInfo> ex1) {
                }
            }
            if (timed_out) {
                try {
                    HttpClientIoSocketAccess::retireTimedOutStream(end.stream);
                } catch (hash<ExceptionInfo> ex1) {
                }
            }
        }
        if (ex) {
            m_pin.lock();
            on_exit m_pin.unlock();
            on_exit s = s_pin.take();
            rejectIntern(ex);
        }
        return True;
    }

    #! Ends the operation; see @ref endRequest()
    /** Called with interrupts deferred: it calls no method that a subclass, which can be in a restricted %Program, can
        reimplement
    */
    private:internal *hash<auto> endRequestIntern(bool active_only, *hash<ExceptionInfo> ex) {
        AutoLock al(m);
        # the first error is the one of the Future: once the state is set, the async I/O controller can complete the
        # operation before the thread that ended it rejects the Future
        if (done || end_error || (active_only && state == ST_ABORTED)) {
            return;
        }
        end_error = ex;
        state = ST_ABORTED;
        if (attempt_cb && ex) {
            queueAttemptFailureLocked(ex);
        }
        return {
            "stream": stream,
            "attempts": settlement.takeAttempts(),
        };
    }

    #! Rejects the Future without the methods of a subclass; see @ref endRequest()
    /** Called with interrupts deferred, as @ref endRequestIntern()

        @return the settlement, or @ref nothing if the Future has one already
    */
    private:internal *hash<HttpClientRequestSettlement> rejectRequestIntern(hash<ExceptionInfo> ex) {
        AutoLock al(m);
        HttpClientRequestPollOperation::rejectIntern(ex);
        return settlement.take();
    }

    #! Returns the output of the operation for a response; called with the operation's lock held
    /** The base class implementation returns \a resp

        @param resp the response, with the body decoded unless the \c headers_only or \c keep_stream option is set

        @return the output of the operation

        @note an exception raised here fails the operation
    */
    private auto buildOutput(hash<HttpClientResponseInfo> resp) {
        return resp;
    }

    #! Returns the output of a \c connect_only operation; called with the operation's lock held
    /** The base class implementation returns a hash with the \c url and \c protocol keys

        @param url the origin of the connection
        @param protocol the protocol of the connection

        @return the output of the operation
    */
    private auto buildConnectOutput(string url, *string protocol) {
        return {
            "url": url,
            "protocol": protocol,
        };
    }

    #! Raises an error of the operation
    /** The base class implementation raises the error returned by @ref translateError()

        @param ex the error
    */
    private raiseError(hash<ExceptionInfo> ex) {
        hash<ExceptionInfo> err = translateError(ex);
        throw err.err, err.desc, err.arg;
    }

    #! Returns the error reported for an error of the operation
    /** The base class implementation returns the error unchanged; subclasses can report errors with other error
        codes

        @param ex the error

        @return the error to report
    */
    private hash<ExceptionInfo> translateError(hash<ExceptionInfo> ex) {
        return ex;
    }

    #! Returns the redirect follower, creating it with the first request if necessary
    private HttpRedirectFollower getFollower() {
        if (!rf) {
            auth = HttpClientIoSocketAccess::getRequestAuthenticator(mgr, url, opts.credentials);
            auth_state = mgr.newRequestState(<HttpClientRequestOptions>{
                "cookie_jar": opts.cookie_jar,
                "cookies": opts.cookies,
            });
            *list<string> sh = mgr.getSensitiveHeaders();
            if (opts.sensitive_headers) {
                sh = sh ? sh + opts.sensitive_headers : opts.sensitive_headers;
            }
            rf = new HttpRedirectFollower(url, path, method, headers, body,
                mgr.getRequestMaxRedirects(opts.max_redirects), opts.redirect_passthru ?? mgr.getRedirectPassthru(),
                sh);
            # the URLs in its errors are given with their sensitive query values masked
            rf.setDiagnosticMask(\http_client_diagnostic_target());
        }
        return rf;
    }

    #! Returns @ref True if the connection manager decides that the failed request is sent again
    private:internal bool resendAfter(hash<ExceptionInfo> ex) {
        HttpClientRequestScope scope(mgr, starter);
        return mgr.resendRequest(rf.getOrigin(), rf.getMethod(), stream, ex, \resend);
    }

    #! Returns the headers of the next request, for the code that started the operation
    private:internal hash<auto> prepareHeaders() {
        HttpClientRequestScope scope(mgr, starter);
        return HttpClientIoSocketAccess::prepareRequestHeaders(mgr, rf, auth, \auth_state, !opts.keep_stream);
    }

    #! Continues the operation; called with the lock held
    private *hash<SocketPollInfo> continuePollIntern() {
        getFollower();
        while (True) {
            switch (state) {
                case ST_COMPLETE:
                case ST_ABORTED:
                    return;

                case ST_CONNECTING: {
                    if (conn_notifier) {
                        # one acquisition step per readiness notification: this method is also entered when no
                        # notification arrived, and a step taken then would open another connection while the
                        # first one is still connecting
                        if (!self_signaled && connectionPending()) {
                            checkDeadline();
                            return getPollInfo(conn_notifier);
                        }
                        conn_notifier.acknowledge();
                        remove conn_notifier;
                    }
                    checkConnectionFailure();
                    checkDeadline();
                    self_signaled = False;
                    string origin = rf.getOrigin();
                    # the server of a target of another origin is verified whatever the opt-out of the manager
                    # (qore#9124)
                    bool verify_tls = mgr.verifiesRedirectTarget(rf);
                    *EventNotifier notifier;
                    remove undecided;
                    {
                        HttpClientRequestScope scope(mgr, starter);
                        notifier = HttpClientIoSocketAccess::acquireConnectionAsync(mgr, origin, \tracked, \undecided,
                            verify_tls, alpn_h1_fallback_done);
                    }
                    if (!notifier && tracked && HttpClientRequestPollOperation::failed(tracked)
                        && !mgr.isUnresolvedRaceLeg(tracked)) {
                        # the connection closed synchronously; the next step counts the failure
                        notifier = new EventNotifier();
                        notifier.notify();
                    }
                    if (notifier) {
                        conn_notifier = notifier;
                        return getPollInfo(notifier);
                    }
                    if (opts.connect_only) {
                        complete(buildConnectOutput(origin, tracked ? tracked.getProtocol() : NOTHING));
                        remove tracked;
                        return;
                    }
                    string target = rf.getPath();
                    try {
                        # the operation's deadline bounds the acquisition too (#6429); checkDeadline() above raised
                        # the timeout if it has passed
                        {
                            HttpClientRequestScope scope(mgr, starter);
                            stream = mgr.acquireRedirectStream(rf, getDeadlineWaitMs());
                        }
                        # the stream's wait for its connection ends at the operation's deadline as well
                        stream.setRequestDeadline(getDeadlineUs());
                        # the cookie jar supplies the cookies for each target
                        # the body is decoded unless the stream is handed over
                        stream.startStreaming(rf.getMethod(), target, prepareHeaders(), opts.body_streaming,
                            rf.getBody(), io_notifier);
                    } catch (hash<ExceptionInfo> ex) {
                        if (ex.err == "HTTPCLIENT-NOT-READY") {
                            # the connection reported itself ready and refused the request, which was not sent; retry
                            # the acquisition
                            *HttpClientStreamHandle refused = remove stream;
                            # a connection that ended (it is draining after a GOAWAY, or closed) refused it: the
                            # connection manager decides whether the request is sent again, as for the other requests
                            # that were not sent, which bounds these attempts (qore#9143); before, they were not
                            # counted at all
                            if (refused && ex.arg.connection_ended) {
                                hash<ExceptionInfo> unsent = <ExceptionInfo>{
                                    "err": ex.arg.err ?? ex.err,
                                    "desc": ex.arg.desc ?? ex.desc,
                                    "arg": {"request_sent": False},
                                };
                                bool again;
                                {
                                    HttpClientRequestScope scope(mgr, starter);
                                    again = mgr.resendRequest(origin, rf.getMethod(), refused, unsent, \resend);
                                }
                                if (!again) {
                                    throw unsent.err, unsent.desc, unsent.arg;
                                }
                                # the connection had connected: its end is not a failed connection attempt, which
                                # the next step would count
                                remove tracked;
                            }
                            conn_notifier = new EventNotifier();
                            conn_notifier.notify();
                            self_signaled = True;
                            return getPollInfo(conn_notifier);
                        }
                        if (stream && stream.isSubmitted()) {
                            # the request was sent before its connection ended, which is therefore not a failed
                            # connection attempt; resendAfter() decides if it is sent again (qore#10254)
                            remove tracked;
                        }
                        rethrow;
                    }
                    # a used connection that closes later is not a failed connection attempt
                    remove tracked;
                    sent_us = clock_get_monotonic_us();
                    state = ST_RECEIVING;
                    continue;
                }

                case ST_RECEIVING: {
                    if (starting) {
                        return getPollInfo(io_notifier);
                    }
                    io_notifier.acknowledge();
                    while (True) {
                        auto data = stream.readData(0);
                        if (!exists data) {
                            if (!response) {
                                response = stream.getResponse();
                            }
                            bool end = stream.isDone();
                            if (response && !processHeaders(end)) {
                                return;
                            }
                            if (end) {
                                # the end of the stream was delivered together with the last body chunk
                                if (processEnd()) {
                                    return;
                                }
                                break;
                            }
                            checkDeadline();
                            return getPollInfo(io_notifier);
                        }
                        bool end = False;
                        if (data.typeCode() == NT_HASH) {
                            if (data.error) {
                                throw data.error.err ?? "HTTPCLIENT-RECEIVE-ERROR",
                                    data.error.desc ?? sprintf("%y", data.error), data.error;
                            }
                            if (!response && (data.status_code || data.headers)) {
                                response = data;
                            }
                            if (exists data.body) {
                                addBody(data.body);
                            }
                            end = data.end_stream.toBool();
                        } else {
                            addBody(data);
                        }
                        if (!response) {
                            response = stream.getResponse();
                        }
                        if (response && !processHeaders(end)) {
                            return;
                        }
                        if (end) {
                            if (processEnd()) {
                                return;
                            }
                            # a redirect was followed
                            break;
                        }
                    }
                    continue;
                }
            }
        }
    }

    #! Returns the maximum size of the response body: that of the request, at most the limit of the manager, if given
    private int getMaxBodySize() {
        return exists opts.max_response_body_size
            ? http_client_limit_body_size(opts.max_response_body_size, mgr.getMaxResponseBodySizeLimit())
            : mgr.getMaxResponseBodySize();
    }

    #! Adds a chunk of the response body
    /** The body of a redirect response is discarded

        @throw HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE the body exceeds the \c max_response_body_size option of the
        connection manager
    */
    private addBody(data chunk) {
        if (redirecting) {
            return;
        }
        binary bin = chunk.typeCode() == NT_BINARY ? chunk : binary(chunk);
        body_size += bin.size();
        # a body that is kept in memory whole is limited as it arrives
        int max_size = getMaxBodySize();
        if (max_size > 0 && !opts.keep_stream && !opts.headers_only && body_size > max_size) {
            throw "HTTP-CLIENT-RESPONSE-BODY-TOO-LARGE", sprintf("the response body from %y exceeds the maximum "
                "response body size of %d bytes", http_client_diagnostic_target(rf.getRequestUrl()), max_size);
        }
        body_chunks += bin;
    }

    #! Processes the response headers once; returns @ref False if the output is available
    /** @param end @ref True if the whole response was received
    */
    private bool processHeaders(bool end) {
        if (redirecting || response.processed) {
            return True;
        }
        response.processed = True;
        queueAttemptResponseLocked(response.status_code);
        # cookies set by a response are stored before a redirect is followed
        {
            HttpClientRequestScope scope(mgr, starter);
            HttpClientIoSocketAccess::storeStateCookies(mgr, auth_state, rf, response.headers);
        }
        # an authentication challenge is answered once for each request; the body of the response is discarded
        if (HttpClientIoSocketAccess::processAuthChallenge(mgr, response.status_code, response.headers, auth,
                \auth_state)) {
            redirecting = True;
            auth_retry = True;
            body_chunks = ();
            body_size = 0;
            return True;
        }
        if (rf.isFollowed(response.status_code)) {
            # the body of the redirect response is discarded
            redirecting = True;
            body_chunks = ();
            body_size = 0;
            return True;
        }
        if (opts.headers_only) {
            complete(buildOutput(getResponseInfo()));
            # the response body is not read
            cancelStream(True);
            endSwitchedConnection();
            return False;
        }
        if (opts.keep_stream) {
            stream_complete = end;
            complete(buildOutput(getResponseInfo()));
            return False;
        }
        return True;
    }

    #! Processes the end of a response; returns @ref True if the output is available, @ref False if a redirect is
    #! followed
    private bool processEnd() {
        if (redirecting) {
            if (auth_retry) {
                if (attempt_cb) {
                    attempt_cause = "auth_replay";
                    attempt_cause_reason = sprintf("http_%d", response.status_code ?? 401);
                }
                resendRequest();
            } else {
                if (attempt_cb) {
                    attempt_cause = "redirect";
                    attempt_cause_reason = sprintf("http_%d", response.status_code ?? 300);
                }
                followRedirect();
            }
            return False;
        }
        hash<HttpClientResponseInfo> resp = getResponseInfo();
        binary bin;
        map bin += $1, body_chunks;
        if (bin) {
            if (opts.decode_content ?? !mgr.getEncodingPassthru()) {
                resp.body = HttpClientStreamHandle::normalizeResponseBody({
                    "headers": resp.headers,
                    "body": bin,
                }, getMaxBodySize(),
                    opts.assume_encoding ?? mgr.getAssumeEncoding(),
                    opts.decode_text).body;
            } else {
                resp.body = bin;
            }
        }
        endSwitchedConnection();
        complete(buildOutput(resp));
        return True;
    }

    #! Ends the connection after a 101 response, unless the stream is handed over with the \c keep_stream option
    /** A 101 response, to a request that asked for a protocol upgrade, has no content, and the stream ends with it;
        the connection is no longer HTTP after it, and is kept for the caller of the stream (see
        @ref HttpClientConnectionManager::acquireAndStartStreaming()), which a request that returns its response
        is not: the connection is closed, as the cancellation of the request closes it (qore#7487)
    */
    private endSwitchedConnection() {
        if (response.status_code != 101 || opts.keep_stream || !stream) {
            return;
        }
        *int sid = stream.getStreamId();
        if (!exists sid) {
            return;
        }
        try {
            HttpClientConnection stream_conn = HttpClientIoSocketAccess::connectionOf(stream);
            stream_conn.cancelRequest(sid);
        } catch (hash<ExceptionInfo> ex) {
            # the connection is already closed
        }
    }

    #! Marks the request's stream as ended, unless the stream is handed over to the caller (qore#7570)
    /** The pool may give the connection to other requests from now on, so code that a sandbox restricts and that does
        not own the connection manager acts on it no more (see @ref HttpClientConnectionView)
    */
    private:internal endStream() {
        if (stream && !opts.keep_stream) {
            HttpClientIoSocketAccess::markStreamEnded(stream);
        }
    }

    #! Makes the output available
    /** Called with the operation's lock held; the Future of an operation started with @ref startAsync() is resolved
        with the output once the lock is released (see @ref settle())

        @note only valid in a call from @ref continuePoll(), @ref cancel() or @ref onComplete(), which pass the
        settlement made here on to the Future once they released the lock: called from another method, the Future is
        not settled until one of them runs
    */
    private complete(auto output) {
        endStream();
        self.output = output;
        done = True;
        state = ST_COMPLETE;
        if (promise && !promise_done) {
            promise_done = True;
            settlement.set(<HttpClientRequestSettlement>{
                "promise": promise,
                "output": output,
            });
        }
    }

    #! Rejects the Future of an operation started with @ref startAsync()
    /** Called with the operation's lock held; the Future is rejected once the lock is released (see @ref settle())

        @note only valid in a call from @ref continuePoll(), @ref cancel() or @ref onComplete(), which pass the
        settlement made here on to the Future once they released the lock: called from another method, the Future is
        not settled until one of them runs
    */
    private rejectIntern(hash<ExceptionInfo> ex) {
        endStream();
        if (promise && !promise_done) {
            promise_done = True;
            settlement.set(<HttpClientRequestSettlement>{
                "promise": promise,
                "error": ex,
            });
        }
    }

    #! Settles the Future of the operation, if a settlement was made; called once the operation's lock is released
    /** Uses nothing of the operation: the caller that the Future wakes can delete the operation at once (qore#9101)
    */
    private static settle(*hash<HttpClientRequestSettlement> s) {
        if (!s) {
            return;
        }
        if (s.error) {
            try {
                s.promise.setError(s.error.err, s.error.desc, s.error.arg);
            } catch (hash<ExceptionInfo> ex) {
                # an error that cannot be stored is replaced by the reason, as the operation ends with an error in any
                # case
                s.promise.setError(ex.err, ex.desc);
            }
        } else {
            try {
                s.promise.set(s.output);
            } catch (hash<ExceptionInfo> ex) {
                # an output that cannot be stored is replaced by the reason, as the Future is settled in any case
                s.promise.setError(ex.err, ex.desc);
            }
        }
    }

    #! Returns the response information without the body
    private hash<HttpClientResponseInfo> getResponseInfo() {
        hash<auto> hdrs = response.headers ?? {};
        auto ct = hdrs."content-type";
        hash<HttpClientResponseInfo> rv({
            "status_code": response.status_code ?? 0,
            "status_message": response.status_message,
            "http_version": response.http_version,
            "headers": hdrs,
            "headers_raw": response.headers_raw,
            "content_type": ct.typeCode() == NT_LIST ? ct[0] : ct,
            "stream_id": stream.getStreamId() ?? 0,
            "protocol": response.protocol ?? (HttpClientIoSocketAccess::connectionOf(stream)).getProtocol(),
            "effective_url": rf.getRequestUrl(),
        });
        list<hash<HttpRedirectInfo>> redirects = rf.getRedirects();
        if (redirects) {
            rv.redirects = redirects;
        }
        return rv;
    }

    #! Follows a redirect
    /** @throw HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED the maximum number of redirects was exceeded
        @throw HTTP-CLIENT-REDIRECT-ERROR the redirect cannot be followed
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL the redirect location has an unsupported scheme
    */
    private followRedirect() {
        rf.follow(response.status_code, response.status_message, response.headers ?? {});
        resendRequest();
    }

    #! Sends the current request of the redirect state again
    private resendRequest() {
        previous_submission = previous_submission || exists response;
        remove stream;
        remove response;
        body_chunks = ();
        body_size = 0;
        redirecting = False;
        auth_retry = False;
        alpn_h1_fallback_done = False;
        failures = 0;
        # a new request has no attempt before it, unless its caller records the error that it resends for
        remove retried_error;
        attempt_reported = False;
        if (attempt_cb) {
            attempt_start_us = clock_get_monotonic_us();
        }
        state = ST_CONNECTING;
    }

    #! Queues a response attempt record while @ref m is held (emitted after unlock)
    private:internal queueAttemptResponseLocked(*int status_code) {
        if (!attempt_cb || attempt_reported) {
            return;
        }
        attempt_reported = True;
        hash<auto> ep = http_client_extract_attempt_endpoint(rf ? rf.getOrigin() : url);
        int dur_ms = max(0, (clock_get_monotonic_us() - attempt_start_us) / 1000);
        settlement.addAttempt(<HttpClientAttemptInfo>{
            "host": ep.host,
            "port": ep.port,
            "http_status": status_code,
            "send_state": "completely_sent",
            "duration_ms": dur_ms,
            "cause": attempt_cause,
            "cause_reason": attempt_cause_reason,
        });
    }

    #! Queues a failed attempt record while @ref m is held (emitted after unlock)
    private:internal queueAttemptFailureLocked(hash<ExceptionInfo> ex) {
        if (!attempt_cb || attempt_reported) {
            return;
        }
        attempt_reported = True;
        hash<auto> ep = http_client_extract_attempt_endpoint(rf ? rf.getOrigin() : url);
        int dur_ms = max(0, (clock_get_monotonic_us() - attempt_start_us) / 1000);
        *int observed_status = (response && response.status_code) ? response.status_code.toInt() : NOTHING;
        settlement.addAttempt(<HttpClientAttemptInfo>{
            "host": ep.host,
            "port": ep.port,
            "http_status": observed_status,
            "send_state": exists observed_status
                ? "completely_sent"
                : http_client_classify_failed_send_state(stream, ex),
            "error_code": ex.err,
            "duration_ms": dur_ms,
            "cause": attempt_cause,
            "cause_reason": attempt_cause_reason,
        });
    }

    #! Raises \c HTTPCLIENT-TIMEOUT if the deadline has passed, or if no data was received for the request for the
    #! \c io_timeout option of the connection manager
    private checkDeadline() {
        *int d = getDeadlineUs();
        if (d && clock_get_monotonic_us() >= d) {
            string detail = state == ST_RECEIVING
                ? HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(stream) : "";
            string desc = sprintf("timed out waiting for the %s from %s%s", state == ST_CONNECTING
                ? "connection" : "response",
                opts.connect_only ? rf.getOrigin() : http_client_diagnostic_target(rf.getRequestUrl()), detail);
            hash<ExceptionInfo> ex = <ExceptionInfo>{
                "err": "HTTPCLIENT-TIMEOUT",
                "desc": desc,
            };
            # a connection that was not established after a retried attempt gives the errors of the attempts before
            # it: continuePoll(), which runs this check, adds them once to the error that ends the request, which keeps
            # the origin as url (qore#6849, qore#9114)
            if (state == ST_CONNECTING && retried_error) {
                ex.arg = {"url": rf.getOrigin()};
            }
            # while HTTP/3 still connects, the error of the TCP connection of the race is the reason that no other
            # protocol was used (qore#9096)
            if (state == ST_CONNECTING) {
                ex = HttpClientConnectionManager::withFailedLegError(ex, mgr.getUnresolvedRaceError(tracked));
            }
            throw ex.err, ex.desc, ex.arg;
        }
        timeout io_timeout = mgr.getIoTimeout();
        if (io_timeout > 0 && state == ST_RECEIVING && stream
                && stream.getInactiveTimeSince(sent_us) >= io_timeout * 1000) {
            string detail = HttpClientIoSocketAccess::closeDelimitedTimeoutSuffix(stream);
            throw "HTTPCLIENT-TIMEOUT", sprintf("no data received for %d ms from %s (io_timeout)%s", io_timeout,
                http_client_diagnostic_target(rf.getRequestUrl()), detail);
        }
    }

    #! Returns @ref True while the tracked connection is still connecting, or is a leg of an unresolved race
    /** The connection manager drives a happy-eyeballs race to its end and signals the operation's notifier then, so
        a leg of a race that is still in flight is pending whether or not it has settled itself (qore#8913).
        Connections that the starter's sandbox cannot decide on yet are pending until one of them is made or has failed
        (qore#10221).
    */
    private bool connectionPending() {
        if (undecided && undecided.isPending()) {
            return True;
        }
        if (!exists tracked) {
            return False;
        }
        if (!HttpClientRequestPollOperation::failed(tracked) && !tracked.isReady()) {
            return True;
        }
        return mgr.isUnresolvedRaceLeg(tracked);
    }

    #! Counts the tracked connection as a failed attempt if it failed before it could be used
    /** A candidate of a happy-eyeballs race that another candidate won is not a failed attempt (qore#8922), and the
        error of a race that failed is raised as it is (qore#8913)

        @throw HTTPCLIENT-CONNECT-ERROR the connection attempts failed more often than allowed, or the race of the
        connection failed with it
        @throw SOCKET-CONNECT-ERROR, SOCKET-SSL-ERROR, NETWORK-ACCESS-DENIED the race of the connection failed with it
    */
    private checkConnectionFailure() {
        *HttpClientConnection conn = remove tracked;
        if (!conn || !HttpClientRequestPollOperation::failed(conn) || mgr.isUnresolvedRaceLeg(conn)) {
            return;
        }
        # the outcome of a race is recorded before the race leaves the races in flight (see
        # HttpClientConnectionManager::isUnresolvedRaceLeg())
        if (*hash<ExceptionInfo> race_err = conn.getRaceError()) {
            throw race_err.err, race_err.desc, race_err.arg;
        }
        if (conn.lostRace()) {
            return;
        }
        *hash<auto> err = HttpClientConnectionManager::addFailedLegError(conn.getPollOperation().getError(),
            conn.getFailedLegError());
        # Certificate refusals and sandbox denials are terminal, as in HttpClientConnection::waitForReady(). A retry
        # would be refused or denied again, or replace the reason with a timeout or another connection's error.
        if (http_is_terminal_connection_error(err)) {
            http_throw_terminal_connection_error(err);
        }
        # a proxy authentication challenge of a CONNECT request is answered once with a new connection
        if (!proxy_connect_answered
                && HttpClientIoSocketAccess::processProxyConnectFailure(mgr, rf.getOrigin(), err)) {
            proxy_connect_answered = True;
            return;
        }
        # Fall back once even with no connect retries (#9757). The poll error can precede the manager's
        # completion callback, so the next acquisition must select HTTP/1.1 itself (#9979).
        # With an explicit protocol (not "auto"), a definitive refusal of HTTP/2 via ALPN is final and not
        # retried (qore#10094).
        if (HttpClientConnectionManager::isDefinitiveH2AlpnRefusal(err)) {
            if (!alpn_h1_fallback_done && mgr.getProtocolMode() == "auto") {
                alpn_h1_fallback_done = True;
                return;
            }
            throw "HTTPCLIENT-CONNECT-ERROR", sprintf("%s: %s", err.err ?? "UNKNOWN",
                err.desc ?? "unknown"), err;
        }
        if (!http_is_refused_connect_error(err)
                && ++failures <= (opts.max_connect_retries ?? mgr.getMaxRequestRetries())) {
            # the error of every earlier attempt is kept, so that the request names the first cause (qore#9114)
            retried_error = retried_error
                ? HttpClientRequestPollOperation::withRetriedError(<ExceptionInfo>{
                    "err": err.err ?? "UNKNOWN",
                    "desc": err.desc ?? "unknown",
                    "arg": err.arg,
                }, retried_error)
                : err;
            return;
        }
        throw "HTTPCLIENT-CONNECT-ERROR", sprintf("%s: %s", err.err ?? "UNKNOWN",
            err.desc ?? "unknown"), err;
    }

    #! Returns the error of the last attempt with the error of the attempt that was resent before it
    /** The error of the attempt that was resent is the cause that the request was sent again for: see
        HttpClientConnectionManager::withRetriedError() (qore#9114)

        @param ex the error of the last attempt
        @param retried_error the error of the attempt that was resent
    */
    private static hash<ExceptionInfo> withRetriedError(hash<ExceptionInfo> ex, hash<auto> retried_error) {
        return HttpClientConnectionManager::withRetriedError(ex, <ExceptionInfo>{
            "err": retried_error.err ?? "UNKNOWN",
            "desc": retried_error.desc ?? "unknown",
            "arg": retried_error.arg,
        });
    }

    #! Returns @ref True if a pending connection failed
    private static bool failed(HttpClientConnection conn) {
        return conn.isClosed() || conn.getPollOperation().hasError();
    }

    #! Cancels the current stream, unless it was handed over in the output
    /** @param force if @ref True, the stream is canceled even if the output is available
    */
    private cancelStream(*bool force) {
        if (stream && (force || !done)) {
            try {
                stream.cancel();
            } catch (hash<ExceptionInfo> ex) {
            }
        }
    }

    #! Returns poll information for the given notifier
    private hash<SocketPollInfo> getPollInfo(EventNotifier notifier) {
        int wait_ms = PollTimeoutMs;
        *int deadline_ms = getDeadlineWaitMs();
        if (deadline_ms) {
            wait_ms = min(wait_ms, deadline_ms);
        }
        return <SocketPollInfo>{
            "events": SOCK_POLLIN,
            "socket": notifier,
            "poll_timeout_ms": max(1, wait_ms),
        };
    }

    #! Returns a URL without user information and with its sensitive query values masked, for error messages
    /** User information is removed only if @ref Qore::parse_url() "parse_url()" finds some.  Otherwise the URL is
        given as @ref Qore::get_masked_url() "get_masked_url()" gives it, as an '@' after the host is not the end of
        user information; that function can mask the text before such an '@', so the result does not always show the
        host that is read (ex: <tt>ftp://[::1]/p\#a\@b</tt> is given as <tt>ftp://[:&lt;masked&gt;\@b</tt>)
    */
    private static string safeUrl(string url) {
        # a URL that is not valid in its encoding cannot be processed; it is not given, as it can hold credentials (qore#6553)
        try {
            string masked = get_masked_url(url);
            # the text of an exception of the parser is not used: it is not given in the message
            *hash<UrlInfo> h;
            try {
                h = parse_url(url);
            } catch () {
            }
            if (h && !exists h.username && !exists h.password) {
                return http_client_diagnostic_target(masked);
            }
            # any password is masked first, as the expression ends the user information at a '/', '?' or '#', which
            # a password can have (a raw '#' as before Qore 3; qore#8827)
            return http_client_diagnostic_target(regex_subst(masked, "^([^:/?#]+://)[^/?#]*@", "$1"));
        } catch () {
            return sprintf("<URL of %d bytes not valid in its encoding>", url.size());
        }
    }
}
}
