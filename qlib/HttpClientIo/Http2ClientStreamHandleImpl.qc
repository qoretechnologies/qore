# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http2ClientStreamHandleImpl.qc HTTP/2 client stream handle implementation

/* Http2ClientStreamHandleImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/2 client stream handle with streaming support
/** This class extends HttpClientStreamHandle with HTTP/2-specific streaming
    capabilities for WebSocket and SSE over HTTP/2.

    @par Streaming Usage (WebSocket/SSE)
    @code{.py}
Http2ClientStreamHandle stream = cast<Http2ClientStreamHandle>(manager.acquireStream("https://example.com"));

# Start streaming connection
stream.startStreaming("GET", "/events", {"accept": "text/event-stream"});

# Read streaming data
while (True) {
    auto data = stream.readData(30s);
    if (!exists data) {
        continue;
    }
    if (data.end_stream) {
        break;
    }
    printf("Event: %y\n", data);
}
    @endcode
*/
public class Http2ClientStreamHandle inherits HttpClientStreamHandle {
    private {
        #! Trailers that end the request body; see @ref setTrailers()
        *hash<string, string> send_trailers;

        #! Data channel for streaming mode
        *Channel data_channel;

        #! Whether this stream is in streaming mode
        bool streaming = False;

        #! Typed reference to the H2 connection (for streaming methods)
        Http2ClientConnection h2conn;

        #! Deferred end_stream sentinel: set when a channel event carries
        #! body + end_stream together, cleared on next readData() call
        bool pending_end_stream = False;

        #! Deferred body: set when a single channel event coalesces response
        #! metadata (status_code/headers) with the first body chunk (no
        #! end_stream).  Returned on the next readData() call so the payload is
        #! not lost.  Type is *data (not *binary) because streamed bodies may be
        #! strings as well as binaries.
        *data pending_body;

        #! True when the request write side remains open after startStreaming()
        bool request_body_streaming = False;

        #! True once a send ended the request write side (see isRequestSideOpenLocked()); protected by @ref lock
        bool request_end_sent = False;

        #! The reset of the stream by the server, as a send reported it; reported again by every later send
        *hash<ExceptionInfo> send_reset;
    }

    #! Destroys the handle; the session of the connection releases the records it keeps for the stream
    destructor() {
        if (stream_id) {
            try {
                h2conn.releaseStream(stream_id);
            } catch () {
                # Best-effort cleanup during teardown; the connection may already be closed
            }
        }
    }

    #! Creates a new stream handle
    constructor(Http2ClientConnection conn, timeout request_timeout = DefaultRequestTimeout,
            *LoggerInterface logger, timeout connect_timeout = DefaultConnectTimeout)
            : HttpClientStreamHandle(conn, request_timeout, logger, connect_timeout) {
        h2conn = conn;
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http2ClientStreamHandle objects cannot be copied";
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

    #! Returns True; HTTP/2 supports streaming (WebSocket, SSE)
    bool supportsStreaming() {
        return True;
    }

    #! Starts a streaming request (for WebSocket or SSE over HTTP/2)
    /** @param method HTTP method (typically GET for SSE, or CONNECT for WebSocket)
        @param path request path
        @param headers request headers
        @param body_streaming if True, keep the request body stream open for
        bidirectional communication (e.g., WebSocket over HTTP/2); the caller must
        send data via sendData() and close the stream explicitly.  If False (default),
        the request is submitted with END_STREAM on the HEADERS frame, which is
        appropriate for response-only streaming (e.g., SSE).
        @param body one-shot request body (optional); sent with the request before
        streaming begins
        @param notifier optional EventNotifier signaled when raw response
        items are available to @ref readData()
        @param sse_install_eligible permits installing the SSE parser for a qualifying response

        @return the stream ID

        @throw HTTPCLIENT-CANCELLED the stream was cancelled during connection setup
        @throw HTTPCLIENT-NOT-READY the connection is not ready for the streaming request
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use
        @throw HTTPCLIENT-TIMEOUT if connection establishment times out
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
        {
            AutoLock al(lock);
            if (state != HttpClientStreamState::Pending) {
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("stream already in use: state=%y", state);
            }
            state = HttpClientStreamState::Open;
            submitting = True;
            request_sent = False;
            streaming = True;
            request_body_streaming = body_streaming;
            data_channel = new Channel(-1);
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        # Wait for connection to become ready if not already
        if (!conn.isReady()) {
            if (notifier) {
                {
                    AutoLock al(lock);
                    streaming = False;
                    request_body_streaming = False;
                    delete data_channel;
                }
                releaseReservationIfHeld();
                throw "HTTPCLIENT-NOT-READY",
                    "connection is not ready for async streaming request", getNotReadyArg();
            }
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            # resets the streaming state of the request when its wait for the connection ends it
            code reset = sub () {
                AutoLock al(lock);
                streaming = False;
                request_body_streaming = False;
                delete data_channel;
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
                streaming = False;
                request_body_streaming = False;
                delete data_channel;
                releaseReservationIfHeldLocked();
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "starting streaming request: %s %s", method, http_client_diagnostic_target(path));

        # test hook (a debug build of the library only; see HttpClientStreamHandle::dbgSetBeforeSubmitHook())
        callBeforeSubmitHookIfSet();
        bool cancelled;
        try {
            checkTls();
            cancelled = recordSubmittedStream(h2conn.submitRequestStreaming(method, path, headers, body,
                data_channel, body_streaming, notifier, sse_install_eligible,
                \request_sent));
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            # before the lock, which raises an interrupt again
            endFailedSubmission();
            {
                AutoLock al(lock);
                streaming = False;
                request_body_streaming = False;
                delete data_channel;
            }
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
            streaming = True;
        }
        # the submission ends with this call, whatever its result (see cancel())
        on_exit endSubmission();

        Queue queue();

        # Wait for connection to become ready if not already
        if (!conn.isReady()) {
            timeout ready_wait = getReadyWait();
            int wait_start = clock_get_monotonic_us();
            # resets the streaming state of the request when its wait for the connection ends it
            code reset = sub () {
                AutoLock al(lock);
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
                streaming = False;
                releaseReservationIfHeldLocked();
                throw "HTTPCLIENT-CANCELLED", "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "starting SSE streaming request: %s %s", method, http_client_diagnostic_target(path));

        bool cancelled;
        try {
            checkTls();
            cancelled = recordSubmittedStream(h2conn.submitRequestSse(method, path, headers, body, queue, notifier,
                \request_sent, max_response_body_size));
            @assert(stream_id >= 0);
        } catch (hash<ExceptionInfo> ex) {
            # before the lock, which raises an interrupt again
            endFailedSubmission();
            {
                AutoLock al(lock);
                streaming = False;
            }
            rethrow;
        }
        if (cancelled) {
            throwCancelledOnSubmission();
        }

        return queue;
    }

    #! Reads data from a streaming connection
    /** @param timeout_ms timeout for waiting for data

        @return the data received, NOTHING on timeout (never for a stream that has ended), or a hash with key
        "end_stream" set to True when the stream is complete, which also has the status and the headers of a response
        that ends with its headers

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode
        @throw HTTPCLIENT-STREAM-CLOSED if the stream is closed and no data is queued, including a read made after the
        end of the stream was returned while the end is still arriving (qore#8145)
    */
    auto readData(*timeout timeout_ms) {
        # no timeout blocks until data is available, as documented for HttpClientStreamHandle::readData()
        timeout wait_timeout = timeout_ms ?? -1;

        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            # the end of the stream was returned: no more is delivered, also while the I/O thread has not closed
            # the channel after the end yet (qore#8145)
            if (stream_end_returned) {
                throw "HTTPCLIENT-STREAM-CLOSED", "stream is closed";
            }
            # For Error/Cancelled, state is set before any channel write, so an
            # empty channel means no data will ever arrive
            if ((state == HttpClientStreamState::Error
                    || state == HttpClientStreamState::Cancelled)
                    && data_channel.empty()) {
                throw "HTTPCLIENT-STREAM-CLOSED", "stream is closed";
            }
            # Deliver a deferred body chunk when the previous call returned the
            # response metadata from a coalesced headers+body event.  Checked
            # before pending_end_stream so the body precedes any completion
            # signal.
            if (exists pending_body) {
                data b = pending_body;
                remove pending_body;
                return b;
            }
            # Deliver a deferred end_stream sentinel when the previous call
            # consumed a body+end_stream coalesced event: the body was
            # returned then and end_stream must surface now so streaming
            # readers see a clean completion signal.
            if (pending_end_stream) {
                pending_end_stream = False;
                stream_end_returned = True;
                return {"end_stream": True};
            }
        }
        # For Complete, state is set before end_stream is enqueued; use isClosed()
        # to detect when all data (including end_stream) has been delivered to the
        # channel — avoids a race where isDone() returns True before end_stream
        # is readable, causing premature HTTPCLIENT-STREAM-CLOSED
        if (data_channel.isClosed() && data_channel.empty()) {
            throw "HTTPCLIENT-STREAM-CLOSED", "stream is closed";
        }

        # an explicit 0 takes an item only if one is queued (a caller-intended non-blocking drain, e.g.
        # DataStreamClientIo's sendDSv1Stream polling for early server errors), as with the other HTTP reader APIs;
        # the end of the stream arriving while the read waits raises HTTPCLIENT-STREAM-CLOSED (see takeStreamItem())
        {
            *hash<auto> item = takeStreamItem(data_channel, wait_timeout, "stream is closed");
            if (!item) {
                return NOTHING;
            }
            auto rv = item.value;
            # The poll operation pushes raw output hashes to the channel.
            # Extract body data and detect end_stream/error for the caller.
            if (rv.typeCode() == NT_HASH) {
                # ChannelAction::executeError pushes {err, desc} (no nested
                # "error" key), so match on `rv.err` — the same check H3
                # uses in its readData().  Previously the code looked for
                # rv.error which never exists on cancel-pushed errors, so
                # cancel-generated hashes fell through to the
                # "unrecognized metadata" path and state stayed non-Error.
                if (rv.err) {
                    {
                        AutoLock al(lock);
                        error_info = rv;
                        state = HttpClientStreamState::Error;
                    }
                    return {"error": rv};
                }
                # Whether this is the first response-bearing event.  status_code
                # is cloned into every streaming event (it persists across body
                # chunks), so this is the only reliable way to tell the response
                # headers event from a mid-stream body chunk.
                bool first_response = !exists response;
                # State transitions (monotonically forward)
                {
                    AutoLock al(lock);
                    # a response can have a status without any header field (qore#9738)
                    if (first_response && (rv.status_code || rv.headers)) {
                        # also after a cancel, so that the status of a later event is not taken for the first one
                        response = rv;
                        if (state == HttpClientStreamState::Open) {
                            state = HttpClientStreamState::HeadersReceived;
                        }
                    }
                    if (rv.body && state < HttpClientStreamState::Complete) {
                        state = HttpClientStreamState::ReceivingBody;
                    }
                    if (rv.end_stream && state < HttpClientStreamState::Complete) {
                        state = HttpClientStreamState::Complete;
                        # Merge rather than overwrite so status_code/headers
                        # captured from an earlier headers event are not lost
                        # when the end_stream event carries no headers — this
                        # is required for extractFinalHeaders() to surface a
                        # non-NOTHING status_code and for the `status_code >=
                        # 300` error-propagation check in doSendDataStream().
                        response += rv;
                        # If body is coalesced with end_stream, return body
                        # now and defer the end_stream sentinel so the
                        # caller doesn't lose the completion signal.
                        if (rv.body) {
                            pending_end_stream = True;
                        }
                    }
                }
                # Coalesced response metadata + first body chunk (the WebSocket
                # extended-CONNECT case): deliver the response hash as a
                # standalone event so the handshake can validate the status
                # code, and defer the body to the next readData() call.  The
                # end of the stream is an event of its own here (see
                # deliverResponse() in the client poll operation); an event
                # with a body and the end is handled above and here only as a
                # safeguard.
                *data coalesced_body = getCoalescedDeferredBody(rv, first_response);
                if (exists coalesced_body) {
                    {
                        AutoLock al(lock);
                        pending_body = coalesced_body;
                    }
                    return rv - ("body", "end_stream");
                }
                # Return body data extracted from the hash
                if (rv.body) {
                    return rv.body;
                }
                # Return the end of the stream; a response without a body can end with its headers, and the status
                # and the headers are returned with the end then.  The status in a later event is the one of the
                # headers event, which was returned already
                if (rv.end_stream) {
                    return returnStreamEnd(first_response && (rv.status_code || rv.headers)
                        ? rv
                        : {"end_stream": True});
                }
                # Headers-only or other metadata — return the hash as-is
                # (callers handle unknown hashes by skipping them)
                return rv;
            }
            return rv;
        }
    }

    #! Sets trailers that end the request body of a streaming-send request
    /** The trailers are sent when @ref sendData() is called with \c end_stream = \c True: after the data given,
        in a HEADERS frame that ends the request stream.  Each call replaces any previously-set trailers.

        @param trailers map of trailer header name to value; pass \c NOTHING to clear

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode, or the request body is not streamed
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a trailer field name is not an HTTP token, a field cannot be in a
        trailer section (it frames or routes the message, is specific to the connection, or is processed before the
        content), also given as a variant of its name, or a value contains a control character other than horizontal tab
        (see @ref httpclientio_request_headers); the trailers set before are kept

        @since HttpClientIo 1.0
    */
    setTrailers(*hash<string, string> trailers) {
        check_http_request_trailers(trailers);
        AutoLock al(lock);
        if (!streaming) {
            throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
        }
        if (!request_body_streaming) {
            throw "HTTPCLIENT-STATE-ERROR",
                "trailers require body_streaming=True";
        }
        send_trailers = trailers;
    }

    #! Waits until the data sent on the stream has been handed to the transport
    /** @see HttpClientStreamHandle::waitSendFlushed()
    */
    int waitSendFlushed(timeout timeout_ms) {
        int sid;
        {
            AutoLock al(lock);
            if (!stream_id) {
                return 0;
            }
            sid = stream_id;
        }
        return HttpClientIoSocketAccess::socketOf(h2conn.getPollOperation()).waitForHttp2StreamFlushed(sid, timeout_ms) == 1 ? 1 : 0;
    }

    #! True while the request write side of a streamed request is open: it was not ended by a send (qore#7443)
    /** @note the caller must hold @ref lock
    */
    private bool isRequestSideOpenLocked() {
        return request_body_streaming && !request_end_sent;
    }

    #! Sends data on a streaming connection
    /** The request can be sent whatever has been read of the response: a server can send its complete response
        before the request is complete and keep reading the request (RFC 9113 section 8.1), and a send reports a close
        or a reset of the stream by the server in the same way before and after the response is read.

        @param data the data to send
        @param end_stream if True, signals end of stream; an empty half-close (no data and \a end_stream \c True) of
        a stream that the server closed without an error, or that was cancelled, is a no-op (half-close is
        idempotent)

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode, the stream was not started or was cancelled, it is not
        yet established, or its request body is not streamed
        @throw HTTPCLIENT-STREAM-CLOSED if the connection is closed (whether at entry or while sending, with any
        recorded connection error in \c ex.arg), or if the server has already closed the stream, for example with
        \c RST_STREAM(NO_ERROR) after sending its complete response before the
        request was complete (RFC 9113 section 8.1); the response can still be
        read with @ref readData()
        @throw HTTP2-STREAM-RESET if the server reset the stream with an error; every later send raises it again
        @throw HTTP2-STREAM-REFUSED if the server refused the stream without processing it (\c REFUSED_STREAM);
        every later send raises it again
        @throw HTTP2-FLOW-CONTROL if the stream's send buffer did not drain in time: when the server has not granted
        the flow-control credit for the data buffered, the send waits for it for the request timeout (twice the
        connect timeout without one); the data was not sent

        @note only a send that raises \c HTTP2-FLOW-CONTROL can be made again; after any other error, such as a
        cancellation of the thread, it is not known whether the data was sent: call @ref cancel() then

        @note a send waits while the stream's send buffer is full, so it must not be called on the I/O thread of the
        async I/O controller, nor in the \c continuePoll() of a poll operation that the controller runs (for example
        a \c WebSocketSendPollOperation), which raise \c SOCKET-SYNC-ON-IO-THREAD-ERROR then
    */
    sendData(data data, bool end_stream = False) {
        int sid;
        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            # a reset is reported again by every later send
            if (send_reset) {
                throw send_reset.err, send_reset.desc, send_reset.arg;
            }
            # a stream that was not started or that the caller cancelled takes no data
            if (state == HttpClientStreamState::Pending || state == HttpClientStreamState::Cancelled) {
                if (end_stream && data.empty()) {
                    # Half-close on an already-closed stream is a no-op;
                    # the send side is already effectively closed
                    return;
                }
                throw "HTTPCLIENT-STATE-ERROR",
                    sprintf("cannot send data in state: %y", state);
            }
            # what has been read of the response does not decide whether the request can still be sent: a server can
            # send its complete response before the request is complete and keep reading the request, and the
            # session reports a close or a reset of the stream to the sender before and after the response is read,
            # so a send has the same result whether or when another thread read the response
            if (!stream_id) {
                throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
            }
            if (!request_body_streaming) {
                if (end_stream && data.empty()) {
                    return;
                }
                throw "HTTPCLIENT-STATE-ERROR",
                    "cannot send data: request write side is closed";
            }
            sid = stream_id;
        }
        # a send that ends the request write side ends it (see isRequestSideOpenLocked())
        # a cancellation of the thread meanwhile does not make a complete send fail (qore#9738)
        on_success if (end_stream) {
            defer_thread_cancel(sub () { recordRequestEnd(); });
        }

        # Check connection state (lock-free atomic read) AFTER the stream-level
        # checks.  The underlying H2 connection may have been closed (TCP
        # reset) while the stream handle's state is still Open.  Catching this
        # here (and translating HTTP2-CONNECTION-CLOSED in the catch block
        # below) produces a consistent HTTPCLIENT-STREAM-CLOSED regardless of
        # whether the I/O thread has recorded the close yet (qore#9387).  A
        # draining connection (the server sent GOAWAY) still completes the
        # streams in progress (RFC 9113 section 6.8), so their requests can
        # still be sent.
        if (h2conn.isClosed()) {
            if (end_stream && data.empty()) {
                return;
            }
            throw "HTTPCLIENT-STREAM-CLOSED",
                sprintf("cannot send data: H2 connection closed (state: %y)",
                    h2conn.getConnectionState()),
                h2conn.getPollOperation().getError();
        }

        # trailers end the request body in place of an empty end-of-stream DATA frame
        *hash<string, string> trailers;
        if (end_stream) {
            AutoLock al(lock);
            # they stay recorded until they are sent: a cancelled thread cannot take the lock to record them again
            trailers = send_trailers;
        }
        log(LoggerLevel::DEBUG, "sending data on stream %d (end_stream=%y)", sid, end_stream);
        bool sending_trailers;
        try {
            if (trailers) {
                if (data) {
                    h2conn.sendStreamData(sid, data, False, getConnectWait());
                }
                # the trailers are sent and removed as one step for a cancellation of the thread: they cannot be sent
                # twice (qore#9738)
                sending_trailers = True;
                defer_thread_cancel(sub () {
                    h2conn.sendTrailers(sid, trailers);
                    recordRequestEnd();
                });
                return;
            }
            # a half-close on a stream the server has already closed is a no-op in sendStreamData()
            h2conn.sendStreamData(sid, data, end_stream, getConnectWait());
        } catch (hash<ExceptionInfo> ex) {
            # data that was not sent leaves the trailers to the send that is made again, also if the thread was
            # stopped while it waited to send it (qore#9738)
            if (trailers && ex.err != "HTTP2-FLOW-CONTROL"
                    && (sending_trailers || !HttpClientHandOutStopErrors{ex.err})) {
                defer_thread_cancel(sub () { removeTrailers(); });
            }
            if (ex.err == "HTTP2-CONNECTION-CLOSED") {
                if (end_stream && data.empty()) {
                    return;
                }
                throw "HTTPCLIENT-STREAM-CLOSED", sprintf("cannot send data: %s", ex.desc), ex.arg;
            }
            if (ex.err == "HTTP2-STREAM-CLOSED") {
                throw "HTTPCLIENT-STREAM-CLOSED", sprintf("cannot send data: stream %d was closed by the server",
                    sid);
            }
            if (ex.err == "HTTP2-STREAM-RESET" || ex.err == "HTTP2-STREAM-REFUSED") {
                AutoLock al(lock);
                send_reset = ex;
            }
            rethrow;
        }
    }

    #! Records that the request write side ended with its trailers, if any (see isRequestSideOpenLocked())
    private:internal recordRequestEnd() {
        AutoLock al(lock);
        request_end_sent = True;
        remove send_trailers;
    }

    #! Removes the trailers that the next send would end the request with
    private:internal removeTrailers() {
        AutoLock al(lock);
        remove send_trailers;
    }

    #! Records on the stream's frame state that the application sends its WebSocket close frame itself
    /** See @ref HttpClientStreamHandle::markFrameStateCloseSent()
    */
    int markFrameStateCloseSent() {
        int sid;
        {
            AutoLock al(lock);
            if (!streaming || !exists stream_id) {
                return 0;
            }
            sid = stream_id;
        }
        return h2conn.markFrameStateCloseSent(sid);
    }

    #! Installs a WebSocket frame-state decoder for this H2 CONNECT stream
    /** After this call, WS DATA chunks are decoded in pure C++ and pushed
        as typed frame hashes to @a msg_queue; raw response hashes no
        longer flow through \c data_channel.

        The install is handled entirely on the C++ side: the existing
        ChannelAction for this stream grows a frame-state decoder, and a
        per-action mutex serialises the install with any in-flight
        I/O-thread execute() calls.  The install atomically drains any
        items already buffered in the channel into the decoder before
        publishing the frame state, so no transport bytes can be lost to a
        drain-vs-swap race.

        Body bytes this handle is holding back for the next @ref readData()
        call are handed over too: when the response headers and the first
        tunnel bytes arrive in one event, @ref readData() returns the response
        hash without the body and defers the body — and the WebSocket client
        installs the frame state instead of reading again, so those bytes
        would otherwise be dropped.  They are fed to the decoder after
        @a initial_body and ahead of anything still buffered on the Channel,
        which is the order they arrived in.

        @param msg_queue Queue that will receive typed frame hashes
        @param initial_body optional body bytes already consumed by the caller
        @param max_message_size maximum incoming message size in bytes (0 uses the 16 MiB default)

        @throw HTTPCLIENT-STATE-ERROR if the stream is not in streaming mode
        @throw HTTPCLIENT-STREAM-CLOSED if the stream is already closed

    */
    installFrameState(Queue msg_queue, *data initial_body, int max_message_size = 0) {
        int sid;
        *data install_body = initial_body;
        bool restore_pending_body = False;
        *data restore_body;
        bool restore_pending_end_stream = False;
        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            if (!exists stream_id) {
                throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
            }
            sid = stream_id;
            if (exists pending_body) {
                restore_pending_body = True;
                restore_body = pending_body;
                install_body = appendInitialBody(install_body, pending_body);
                remove pending_body;
            }
            restore_pending_end_stream = pending_end_stream;
            # After installation, stream completion is owned by the C++ frame
            # state; do not replay a readData()-synthesized end marker.
            pending_end_stream = False;
        }

        try {
            h2conn.installFrameState(sid, msg_queue, install_body, max_message_size);
        } catch (hash<ExceptionInfo> ex) {
            AutoLock al(lock);
            if (restore_pending_body && !exists pending_body) {
                pending_body = restore_body;
            }
            pending_end_stream = restore_pending_end_stream;
            rethrow;
        }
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
        *data install_body = initial_body;
        bool restore_pending_body = False;
        *data restore_body;
        bool restore_pending_end_stream = False;
        {
            AutoLock al(lock);
            if (!streaming) {
                throw "HTTPCLIENT-STATE-ERROR", "not in streaming mode";
            }
            if (!exists stream_id) {
                throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
            }
            sid = stream_id;
            if (exists pending_body) {
                restore_pending_body = True;
                restore_body = pending_body;
                install_body = appendInitialBody(install_body, pending_body);
                remove pending_body;
            }
            restore_pending_end_stream = pending_end_stream;
            # After installation, stream completion is owned by the C++ SSE
            # action; do not replay a readData()-synthesized end marker.
            pending_end_stream = False;
        }

        try {
            if (event_stream) {
                h2conn.installEventStreamState(sid, queue, notifier, install_body);
            } else {
                h2conn.installSseState(sid, queue, notifier, install_body, max_response_body_size);
            }
        } catch (hash<ExceptionInfo> ex) {
            AutoLock al(lock);
            if (restore_pending_body && !exists pending_body) {
                pending_body = restore_body;
            }
            pending_end_stream = restore_pending_end_stream;
            rethrow;
        }
    }

    #! @see HttpClientStreamHandle::getLastDataUs()
    int getLastDataUs() {
        *int sid;
        {
            AutoLock al(lock);
            sid = stream_id;
        }
        return exists sid ? h2conn.getStreamLastDataUs(sid) : 0;
    }

    #! @see HttpClientStreamHandle::isIdle()
    bool isIdle(int since_us, int idle_us) {
        *int sid;
        {
            AutoLock al(lock);
            sid = stream_id;
        }
        return exists sid
            ? h2conn.isStreamIdle(sid, since_us, idle_us)
            : HttpClientStreamHandle::isIdle(since_us, idle_us);
    }

}

} # namespace HttpClientIo
