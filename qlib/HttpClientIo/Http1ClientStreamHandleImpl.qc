# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http1ClientStreamHandleImpl.qc HTTP/1.1 client stream handle implementation

/* Http1ClientStreamHandleImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/1.1 client stream handle
/** This class extends HttpClientStreamHandle for HTTP/1.1 connections.

    HTTP/1.1 is a serial protocol — each stream handle represents a single
    request/response exchange on the connection. The connection is exclusive
    during streaming (no multiplexing).

    @par Request/Response Usage
    @code{.py}
Http1ClientStreamHandle stream = cast<Http1ClientStreamHandle>(manager.acquireStream("http://example.com"));
hash<auto> response = stream.request("GET", "/api/data");
printf("Status: %d\n", response.status_code);
    @endcode

    @par Streaming Usage (SSE)
    @code{.py}
HttpClientStreamHandle stream = manager.acquireStream("http://example.com");
stream.startStreaming("GET", "/events", {"Accept": "text/event-stream"});
while (True) {
    auto data = stream.readData(30s);
    if (!exists data) {
        continue;
    }
    if (data.typeCode() == NT_HASH && data.end_stream) {
        break;
    }
    printf("Chunk: %y\n", data);
}
    @endcode
*/
public class Http1ClientStreamHandle inherits HttpClientStreamHandle {
    private {
        #! Typed reference to the H1 connection
        Http1ClientConnection h1conn;

        #! Data channel for streaming mode
        *Channel data_channel;

        #! Whether this stream is in streaming mode
        bool streaming = False;

        #! Whether this stream uses chunked request-body streaming (sendData allowed)
        bool request_body_streaming = False;

        #! True if the streaming request asked for a protocol upgrade with an \c Upgrade header (qore#7500)
        bool upgrade_requested = False;
    }

    #! Creates a new stream handle
    constructor(Http1ClientConnection conn, timeout request_timeout = DefaultRequestTimeout,
            *LoggerInterface logger, timeout connect_timeout = DefaultConnectTimeout)
            : HttpClientStreamHandle(conn, request_timeout, logger, connect_timeout) {
        h1conn = conn;
    }

    #! Closes the connection of a request that asked for a protocol upgrade unless its socket was taken over
    /** After a \c 101 response, the connection belongs to the caller of the request, who takes its socket over with
        @ref HttpClientConnection::getSocket() "getConnection().getSocket()" or closes it with
        @ref HttpClientConnection::close() "getConnection().close()"; when the stream handle is released without
        either, the connection is closed and the connection manager removes it from its pool, which would otherwise
        keep it with an active stream (qore#7500).  The connection of a request that asked for an upgrade and whose
        response has not been received yet is closed as well, as nobody can take it over.
    */
    destructor() {
        if (!upgrade_requested || !exists stream_id) {
            return;
        }
        try {
            h1conn.closeUnclaimedUpgrade(stream_id);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::WARN, "closing the connection of upgrade stream %d failed: %s", stream_id,
                log_get_masked_exception_summary(ex));
        }
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http1ClientStreamHandle objects cannot be copied";
    }

    #! Returns True — HTTP/1.1 supports streaming via chunked transfer encoding
    bool supportsStreaming() {
        return True;
    }

    #! Starts a streaming request on this HTTP/1.1 connection
    /** The connection is exclusive during streaming — no other requests can be submitted
        until the stream completes.

        @param method HTTP method (e.g., "GET", "POST")
        @param path request path
        @param headers request headers (optional)
        @param body_streaming if \c True, the request body is sent using
            \c "Transfer-Encoding: chunked" and chunks are pushed
            incrementally via @ref sendData() / @ref writesDone().
            Use this for protocols like DataStream that send a chunked
            request body.  When \c True, @a body should be empty.

            HTTP/1.1 chunked streaming is full-duplex: the response header
            and body are read and delivered concurrently with the still-open
            chunked request body, so a server can reply while the request
            body is still being sent.  Callers may interleave @ref sendData()
            and @ref readData() freely — including reading a mid-request reply
            before @ref writesDone() (the read-your-writes pattern used by
            protocols like DataStream / RemoteSqlSession).
        @param body request body (only used when \c body_streaming = \c False)
        @param notifier optional EventNotifier signaled when raw response
            items are available to @ref readData()
        @param sse_install_eligible permits installing the SSE parser for a qualifying response

        @return the stream ID

        @throw HTTPCLIENT-CANCELLED the stream was cancelled during connection setup
        @throw HTTPCLIENT-NOT-READY the connection is not ready for the streaming request
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use, or
            if both \c body_streaming = \c True and a non-empty @a body
            were supplied
        @throw HTTPCLIENT-TIMEOUT if connection establishment times out

        @since %Qore 3.0 (the \c body_streaming = \c True path was added in
            this release; previously the method threw \c HTTP1-STREAMING-ERROR
            on \c sendData())
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream is not started and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream
    */
    int startStreaming(string method, string path, *hash<auto> headers,
            bool body_streaming = False, *data body, *EventNotifier notifier,
            bool sse_install_eligible = False) {
        conn.checkRequestBody(method, headers, body, body_streaming);
        if (body_streaming && body && body.size() > 0) {
            throw "HTTPCLIENT-STATE-ERROR",
                "body_streaming=True is incompatible with a non-empty body; "
                "send body bytes via sendData() instead";
        }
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

        # Create unbounded channel for data delivery
        data_channel = new Channel(-1);
        streaming = True;
        request_body_streaming = body_streaming;

        # Wait for connection to become ready
        if (!conn.isReady()) {
            if (notifier) {
                releaseReservationIfHeld();
                streaming = False;
                request_body_streaming = False;
                remove data_channel;
                throw "HTTPCLIENT-NOT-READY",
                    "connection is not ready for async streaming request", getNotReadyArg();
            }
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            # resets the streaming state of the request when its wait for the connection ends it
            code reset = sub () {
                streaming = False;
                request_body_streaming = False;
                remove data_channel;
            };
            bool ready;
            try {
                ready = conn.waitForReady(timeout_ms: ready_wait);
            } catch () {
                # the wait raises the error of a closed connection, or a cancellation of the thread or an
                # interrupt of its program, which leaves the connection connecting and the stream usable again
                # (see endSubmission()); the state is reset with the request deferred (qore#8883)
                defer_thread_cancel(reset);
                rethrow;
            }
            if (!ready) {
                reset();
                # the reservation is released; the connection keeps connecting for other waiters (#6429, #6430)
                throwConnectWaitExpired(ready_wait, wait_start);
            }
        }

        # Re-check state after readiness wait — cancel() may have run concurrently
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Open) {
                releaseReservationIfHeldLocked();
                streaming = False;
                request_body_streaming = False;
                remove data_channel;
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "starting streaming request: %s %s (body_streaming=%y)",
            method, http_client_diagnostic_target(path), body_streaming);

        # test hook (a debug build of the library only; see HttpClientStreamHandle::dbgSetBeforeSubmitHook())
        callBeforeSubmitHookIfSet();
        bool cancelled;
        try {
            checkTls();
            cancelled = recordSubmittedStream(h1conn.submitRequestStreaming(method, path, headers, body,
                data_channel, True, body_streaming, notifier, sse_install_eligible,
                \request_sent));
            @assert(stream_id >= 0);
            # the connection of a request that asked for an upgrade is closed when the handle is released, unless
            # the caller takes its socket over (qore#7500)
            upgrade_requested = Http1ClientConnection::hasUpgradeHeader(headers);
        } catch (hash<ExceptionInfo> ex) {
            endFailedSubmission();
            streaming = False;
            request_body_streaming = False;
            remove data_channel;
            if (notifier) {
                checkSubmissionRefused(ex);
            }
            rethrow;
        }
        if (cancelled) {
            throwCancelledOnSubmission();
        }

        return stream_id;
    }

    #! Starts an SSE streaming request with I/O-thread event parsing
    /** @see HttpClientStreamHandle::startSseStreaming() for full documentation
        @throw HTTPCLIENT-CANCELLED the stream was cancelled during connection setup
        @throw HTTPCLIENT-STATE-ERROR the stream is already in use
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw THREAD-CANCELLED the thread was cancelled (with @ref Qore::cancel_thread() "cancel_thread()" or by the
        request of a @ref Qore::Thread::CancellationScope "CancellationScope") while it waited for its connection to
        become ready; the wait is a cancellation point, and the stream is not started and can be used again
        @throw PROGRAM-INTERRUPTED the program was interrupted while it waited for its connection to become ready, with
        the same result for the stream
    */
    Queue startSseStreaming(string method, string path, *hash<auto> headers, *data body,
            *EventNotifier notifier) {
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

        Queue queue();
        streaming = True;

        # Wait for connection to become ready
        if (!conn.isReady()) {
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            # resets the streaming state of the request when its wait for the connection ends it
            code reset = sub () {
                streaming = False;
            };
            bool ready;
            try {
                ready = conn.waitForReady(timeout_ms: ready_wait);
            } catch () {
                # the wait raises the error of a closed connection, or a cancellation of the thread or an
                # interrupt of its program, which leaves the connection connecting and the stream usable again
                # (see endSubmission()); the state is reset with the request deferred (qore#8883)
                defer_thread_cancel(reset);
                rethrow;
            }
            if (!ready) {
                reset();
                # the reservation is released; the connection keeps connecting for other waiters (#6429, #6430)
                throwConnectWaitExpired(ready_wait, wait_start);
            }
        }

        # Re-check state after readiness wait — cancel() may have run concurrently
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Open) {
                releaseReservationIfHeldLocked();
                streaming = False;
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "starting SSE streaming request: %s %s", method, http_client_diagnostic_target(path));

        bool cancelled;
        try {
            checkTls();
            cancelled = recordSubmittedStream(h1conn.submitRequestSse(method, path, headers, body, queue, notifier,
                \request_sent, max_response_body_size));
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            endFailedSubmission();
            streaming = False;
            rethrow;
        }
        if (cancelled) {
            throwCancelledOnSubmission();
        }

        return queue;
    }

    #! Installs an SSE parser on an existing streaming request
    /** @see HttpClientStreamHandle::installSseState() for full documentation
    */
    installSseState(Queue queue, *EventNotifier notifier, *data initial_body) {
        installQueueStateIntern(queue, notifier, initial_body, False);
    }

    #! Installs a decoder of the AWS binary event stream on an existing streaming request
    /** @see HttpClientStreamHandle::installEventStreamState() for full documentation
    */
    installEventStreamState(Queue queue, *EventNotifier notifier, *data initial_body) {
        installQueueStateIntern(queue, notifier, initial_body, True);
    }

    #! Installs the SSE parser or the decoder of the AWS binary event stream (qore#7247)
    private installQueueStateIntern(Queue queue, *EventNotifier notifier, *data initial_body, bool event_stream) {
        int sid;
        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            if (!exists stream_id) {
                throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
            }
            sid = stream_id;
        }

        if (event_stream) {
            h1conn.installEventStreamState(sid, queue, notifier, initial_body);
        } else {
            h1conn.installSseState(sid, queue, notifier, initial_body, max_response_body_size);
        }
    }

    #! @see HttpClientStreamHandle::getLastDataUs()
    int getLastDataUs() {
        *int sid;
        {
            AutoLock al(lock);
            sid = stream_id;
        }
        return exists sid ? h1conn.getStreamLastDataUs(sid) : 0;
    }

    #! @see HttpClientStreamHandle::isIdle()
    bool isIdle(int since_us, int idle_us) {
        *int sid;
        {
            AutoLock al(lock);
            sid = stream_id;
        }
        return exists sid
            ? h1conn.isStreamIdle(sid, since_us, idle_us)
            : HttpClientStreamHandle::isIdle(since_us, idle_us);
    }

    #! Reads data from the streaming connection
    /** @param timeout_ms timeout for waiting for data

        @return data chunk (binary), end-of-stream sentinel hash, or NOTHING on timeout (never for a stream that has
        ended)

        @throw HTTPCLIENT-STATE-ERROR the stream is not in streaming mode or has no data channel
        @throw HTTPCLIENT-STREAM-CLOSED if the stream has been closed, including a read made after the end of the
        stream was returned while the end is still arriving (qore#8145)
    */
    auto readData(*timeout timeout_ms) {
        timeout wait_timeout = timeout_ms ?? -1;
        if (!streaming || !data_channel) {
            throw "HTTPCLIENT-STATE-ERROR", "stream is not in streaming mode";
        }

        # Check for terminal state with empty channel
        {
            AutoLock al(lock);
            # the end of the stream was returned: no more is delivered, also while the I/O thread has not closed
            # the channel after the end yet (qore#8145)
            if (stream_end_returned) {
                throw "HTTPCLIENT-STREAM-CLOSED", sprintf("stream %d has been closed", stream_id);
            }
            if ((state == HttpClientStreamState::Error
                    || state == HttpClientStreamState::Cancelled)
                    && data_channel.empty()) {
                throw "HTTPCLIENT-STREAM-CLOSED",
                    sprintf("stream %d is in terminal state: %y", stream_id, state);
            }
        }

        if (data_channel.isClosed() && data_channel.empty()) {
            throw "HTTPCLIENT-STREAM-CLOSED",
                sprintf("stream %d has been closed", stream_id);
        }

        # A caller that passes 0 explicitly wants a non-blocking peek (matching the other HTTP reader APIs where 0
        # means "return NOTHING if no data is pending"), so that drain loops (e.g. DataStreamClientIo.sendDSv1Stream)
        # don't hang; the end of the stream arriving while the read waits raises HTTPCLIENT-STREAM-CLOSED (see
        # takeStreamItem())
        {
            *hash<auto> item = takeStreamItem(data_channel, wait_timeout,
                sprintf("stream %d has been closed", stream_id));
            if (!item) {
                return NOTHING;
            }
            auto rv = item.value;
            # The poll operation pushes raw output hashes to the channel.
            # Extract body data and detect end_stream/error for the caller.
            if (rv.typeCode() == NT_HASH) {
                # ChannelAction::executeError() pushes {err, desc} for an error that ends the stream, including a
                # cancellation; the H2 and H3 stream handles report it the same way
                if (rv.err) {
                    {
                        AutoLock al(lock);
                        error_info = rv;
                        state = HttpClientStreamState::Error;
                    }
                    return {"error": rv};
                }
                # State transitions (monotonically forward)
                {
                    AutoLock al(lock);
                    # a response can have a status without any header field (qore#9738)
                    if ((rv.status_code || rv.headers) && state == HttpClientStreamState::Open) {
                        state = HttpClientStreamState::HeadersReceived;
                        response = rv;
                    }
                    if (rv.body && state != HttpClientStreamState::Complete) {
                        state = HttpClientStreamState::ReceivingBody;
                    }
                    if (rv.end_stream) {
                        state = HttpClientStreamState::Complete;
                        # the trailer fields of a chunked response come with its end (qore#10016)
                        if (rv.trailers) {
                            response.trailers = rv.trailers;
                        }
                    }
                }
                # Return body data extracted from the hash
                if (rv.body) {
                    return rv.body;
                }
                # Return end_stream sentinel
                if (rv.end_stream) {
                    return returnStreamEnd({"end_stream": True});
                }
                # Headers-only or other metadata — return the hash as-is
                return rv;
            }
            return rv;
        }
    }

    #! Sends a request-body chunk on a streaming HTTP/1.1 request
    /** Requires the stream to have been started with
        @ref startStreaming() and \c body_streaming = \c True (which sends
        the request headers with \c "Transfer-Encoding: chunked" and
        leaves the request body open).  Each call appends one chunk;
        passing \c end_stream = \c True writes the final \c "0\\r\\n"
        terminator (and any trailers set via @ref setTrailers via the
        connection) and transitions the connection to response reading.

        Half-close (\c end_stream = \c True with empty data) on an
        already-closed stream is a no-op.

        A server can answer a request that asked for a protocol upgrade with \c 101 before it has read the whole
        request body, which the client must still complete (RFC 9110 section 7.8): the data given before the
        response is sent before the end of the response stream is delivered, and this method then writes the rest
        of the body, also after the end of the stream, to the socket in the calling thread, each write bounded by the
        \c io_timeout option of the connection manager, or else its \c request_timeout option; the body must be
        complete before the data of the new protocol is sent on the socket taken over (since HttpClientIo 1.0,
        qore#7503).

        @param data the chunk to send (string or binary)
        @param end_stream if \c True, signal end-of-request-body

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode, the
            stream is not in a valid send state, the stream wasn't
            started with \c body_streaming = \c True, or the stream has
            no assigned ID yet; data is given after the end of the request body, or after a \c 101 response with
            which the request body was complete or could not be completed
        @throw HTTPCLIENT-STREAM-CLOSED if the underlying H1 connection
            has been closed

        @since %Qore 3.0
    */
    sendData(data data, bool end_stream = False) {
        int sid;
        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            # the stream of a request answered with 101 ends with the response header, and the request body is
            # completed after it (qore#7503)
            if (state != HttpClientStreamState::Open
                    && state != HttpClientStreamState::HeadersReceived
                    && state != HttpClientStreamState::ReceivingBody
                    && (state != HttpClientStreamState::Complete || response.status_code != 101)) {
                if (end_stream && data.empty()) {
                    # half-close on already-closed stream is a no-op
                    return;
                }
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("cannot send data in state: %y", state);
            }
            if (!stream_id) {
                throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
            }
            if (!request_body_streaming) {
                if (end_stream && data.empty()) {
                    return;
                }
                throw "HTTPCLIENT-STATE-ERROR",
                    "cannot send data: stream was not started with "
                    "body_streaming=True";
            }
            sid = stream_id;
        }

        # Check connection state AFTER stream-level checks — the H1
        # connection may have been closed (TCP reset, FIN) while the
        # stream handle's state is still Open.  Catching it here gives
        # a clean HTTPCLIENT-STREAM-CLOSED instead of an opaque
        # HTTP1-STATE-ERROR from sendStreamData().
        if (!h1conn.isReady()) {
            if (end_stream && data.empty()) {
                return;
            }
            throw "HTTPCLIENT-STREAM-CLOSED",
                sprintf("cannot send data: H1 connection closed (state: %y)",
                    h1conn.getConnectionState());
        }

        log(LoggerLevel::DEBUG, "sending data on H1 stream %d (end_stream=%y)",
            sid, end_stream);
        # a write of the request body in this thread after a 101 response is bounded by the I/O timeout, or else by
        # the request timeout (qore#7503)
        timeout write_timeout = io_timeout > 0 ? io_timeout : (request_timeout > 0 ? request_timeout : -1);
        h1conn.sendStreamData(sid, data, end_stream, write_timeout);
    }

    #! Sets HTTP/1.1 chunked-transfer trailers for a streaming-send request
    /** Trailers are emitted after the final \c "0\\r\\n" terminator when
        @ref sendData() is called with \c end_stream = \c True.  Each call
        replaces any previously-set trailers.

        @param trailers map of trailer header name to value; pass \c NOTHING
            to clear

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode, if the stream has no assigned ID yet, if the
        request body has ended, or if the connection carries another request already
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a trailer field name is not an HTTP token, a field cannot be in a
        trailer section (it frames or routes the message, is specific to the connection, or is processed before the
        content), also given as a variant of its name, or a value contains a control character other than horizontal tab
        (see @ref httpclientio_request_headers); the trailers set before are kept

        @since %Qore 3.0
    */
    setTrailers(*hash<string, string> trailers) {
        check_http_request_trailers(trailers);
        int sid;
        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            if (!request_body_streaming) {
                throw "HTTPCLIENT-STATE-ERROR",
                    "trailers require body_streaming=True";
            }
            if (!stream_id) {
                throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
            }
            sid = stream_id;
        }
        h1conn.setTrailers(trailers, sid);
    }

    #! Protocol-specific async request submission — returns {stream_id, future}
    hash<auto> submitAsyncImpl(string method, string path, *hash<auto> headers,
            *data body) {
        return conn.submitRequest(method, path, headers, body, False, \request_sent);
    }

    #! Protocol-specific async submission with EventNotifier signaling
    hash<auto> submitAsyncWithNotifierImpl(string method, string path, *hash<auto> headers,
            *data body, EventNotifier notifier) {
        return conn.submitRequestWithNotifier(method, path, headers, body, notifier,
            \request_sent);
    }

}

} # namespace HttpClientIo
