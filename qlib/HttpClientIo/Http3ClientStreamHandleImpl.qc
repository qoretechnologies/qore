# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http3ClientStreamHandleImpl.qc HTTP/3 client stream handle implementation

/* Http3ClientStreamHandleImpl.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! HTTP/3 client stream handle with streaming support
/** This class extends HttpClientStreamHandle with HTTP/3-specific streaming
    capabilities for bidirectional streaming over HTTP/3 (e.g., gRPC bidi).

    @par Synchronous Usage
    @code{.py}
Http3ClientStreamHandle stream = cast<Http3ClientStreamHandle>(manager.acquireStream("https://example.com"));
hash<auto> response = stream.request("GET", "/api/users");
printf("Status: %d\n", response.status_code);
    @endcode

    @par Streaming Usage (Bidirectional)
    @code{.py}
Http3ClientStreamHandle stream = cast<Http3ClientStreamHandle>(manager.acquireStream("https://example.com"));

# Start streaming connection (HEADERS without END_STREAM)
stream.startStreaming("POST", "/api/stream", NOTHING, True);

# Send data incrementally
stream.sendData(binary("chunk1"));
stream.sendData(binary("chunk2"));
stream.writesDone();  # close write side

# Read response data
while (True) {
    auto chunk = stream.readData(30s);
    if (!exists chunk) {
        continue;  # timeout, retry
    }
    if (chunk.typeCode() == NT_HASH) {
        if (chunk.end_stream) {
            break;  # stream complete
        }
        if (chunk.error) {
            throw "STREAM-ERROR", sprintf("error: %y", chunk.error);
        }
    }
    printf("Received: %d bytes\n", chunk.size());
}
    @endcode
*/
public class Http3ClientStreamHandle inherits HttpClientStreamHandle {
    private {
        #! Trailers that end the request body; see @ref setTrailers()
        *hash<string, string> send_trailers;

        #! Typed reference to the H3 connection (for streaming and datagram methods)
        Http3ClientConnection h3conn;

        #! Data channel for streaming mode (body data and end_stream sentinel)
        *Channel data_channel;

        #! Whether this stream is in streaming mode
        bool streaming = False;

        #! Deferred end_stream sentinel: set when a channel event carries
        #! body + end_stream together, cleared on next readData() call
        bool pending_end_stream = False;

        #! Deferred body: set when a single channel event coalesces response
        #! metadata (status_code/headers) with the first body chunk, also if the
        #! event ends the stream.  Returned on the next readData() call, before
        #! the end of the stream.  Type is *data (not *binary) because streamed
        #! bodies may be strings as well as binaries.
        *data pending_body;

        #! True when the request write side remains open after startStreaming()
        bool request_body_streaming = False;

        #! True once a send ended the request write side (see isRequestSideOpenLocked()); protected by @ref lock
        bool request_end_sent = False;

        #! The reset of the stream by the server, as a send reported it; reported again by every later send
        *hash<ExceptionInfo> send_reset;

        #! Per-stream \c Queue for async QUIC datagram delivery (RFC 9221/9297)
        /** Lazily created on the first @ref readDatagram() call and registered with
            the QUIC session via @ref Qore::Socket::registerQuicDatagramQueue().  The
            I/O thread pushes incoming datagrams (as \c binary) to this Queue; this
            class consumes via @c Queue::get(timeout).  A @c NOTHING sentinel pushed by
            the session on close signals end-of-stream.
        */
        *Queue datagram_queue;

        #! The one-shot watch of a datagram channel's HTTP response
        *string datagram_watch;
    }

    #! Destructor — unregisters the datagram queue if one was registered
    /** The session of the connection also releases the records it keeps for the stream
    */
    destructor() {
        if (datagram_watch) {
            try {
                Qore::AsyncIoController::cancelByOwner(owner: datagram_watch);
            } catch () {
                # The controller may already have stopped.
            }
        }
        if (exists datagram_queue && exists stream_id) {
            *int sid = h3conn.getSessionId();
            if (sid) {
                try {
                    (HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation())).unregisterQuicDatagramQueue(sid, stream_id);
                } catch () {
                    # Best-effort cleanup during teardown; session may already be gone
                }
            }
        }
        if (exists stream_id) {
            try {
                h3conn.releaseStream(stream_id);
            } catch () {
                # Best-effort cleanup during teardown; the connection may already be closed
            }
        }
    }

    #! Creates a new stream handle
    constructor(HttpClientConnection conn, timeout request_timeout = DefaultRequestTimeout,
            *LoggerInterface logger, timeout connect_timeout = DefaultConnectTimeout)
            : HttpClientStreamHandle(conn, request_timeout, logger, connect_timeout) {
        h3conn = cast<Http3ClientConnection>(conn);
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "Http3ClientStreamHandle objects cannot be copied";
    }

    #! Returns @ref True: an HTTP/3 connection is always secured with TLS 1.3 (QUIC)
    /** @throw PERMISSION-DENIED see @ref HttpClientStreamHandle::isSecure()

        @since HttpClientIo 1.2 (qore#9155)
    */
    bool isSecure() {
        return readTlsInfo(auto sub () { return True; });
    }

    #! Returns the name of the TLS cipher of the QUIC session of the connection
    /** @throw PERMISSION-DENIED see @ref HttpClientStreamHandle::getSSLCipherName()
        @throw TLS-EXPORTER-ERROR the QUIC session of the connection is not open

        @since HttpClientIo 1.2 (qore#9155)
    */
    *string getSSLCipherName() {
        return readTlsInfo(auto sub () {
            return getQuicSocketIntern().getQuicSSLCipherName(getQuicSessionIdIntern());
        });
    }

    #! Returns the TLS protocol version of the QUIC session of the connection
    /** @throw PERMISSION-DENIED see @ref HttpClientStreamHandle::getSSLCipherVersion()
        @throw TLS-EXPORTER-ERROR the QUIC session of the connection is not open

        @since HttpClientIo 1.2 (qore#9155)
    */
    *string getSSLCipherVersion() {
        return readTlsInfo(auto sub () {
            return getQuicSocketIntern().getQuicSSLCipherVersion(getQuicSessionIdIntern());
        });
    }

    #! Returns an exporter value of the QUIC session of the connection
    /** As @ref Qore::Socket::getQuicTlsExporter() "Socket::getQuicTlsExporter()" gives it for the session; see
        @ref HttpClientStreamHandle::getTlsExporter()

        @throw TLS-EXPORTER-ERROR the QUIC session of the connection is not open, or its handshake is not complete
        @throw PERMISSION-DENIED see @ref HttpClientStreamHandle::getTlsExporter()

        @since HttpClientIo 1.2 (qore#9155)
    */
    binary getTlsExporter(string label, int length, *binary ctx) {
        return readTlsInfo(auto sub () {
            return getQuicSocketIntern().getQuicTlsExporter(getQuicSessionIdIntern(), label, length, ctx);
        });
    }

    #! Returns the socket of the connection for the read-only accessors of this class; never given out
    private:internal Socket getQuicSocketIntern() {
        return HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation());
    }

    #! Returns the ID of the QUIC session of the connection
    /** @throw TLS-EXPORTER-ERROR the connection has no open QUIC session
    */
    private:internal int getQuicSessionIdIntern() {
        int sid = h3conn.getSessionId();
        if (sid <= 0) {
            throw "TLS-EXPORTER-ERROR", "the QUIC session of the HTTP/3 connection of the stream is not open";
        }
        return sid;
    }

    #! Protocol-specific async request submission — returns {stream_id, future}
    /** The Future is resolved by a C++ PromiseAction on the I/O thread.
        No user code runs on the I/O thread.
    */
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

    #! Cancels a submitted request whose stream ID this stream does not have, and releases its records
    /** @see HttpClientStreamHandle::dropUnrecordedRequest()
    */
    private dropUnrecordedRequest(int sid) {
        HttpClientStreamHandle::dropUnrecordedRequest(sid);
        try {
            # the destructor cannot do this without the stream ID
            h3conn.releaseStream(sid);
        } catch () {
            # best-effort cleanup; the connection may already be closed
        }
    }

    #! Protocol-specific async request + datagram submission for HTTP/3
    /** Queues both the HTTP/3 request (with suppress_wake) and a QUIC datagram
        before issuing a single wake, ensuring both are written in the same
        QUIC packet batch.

        @param method HTTP method
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param datagram the datagram payload to send

        @return the stream ID assigned to this request

        @see HttpClientStreamHandle::submitAsyncWithDatagram() for the public
        wrapper with state management

        @throw HTTPCLIENT-STATE-ERROR the QUIC session has not been established
    */
    private hash<auto> submitAsyncWithDatagramImpl(string method, string path, *hash<auto> headers,
            *data body, binary datagram) {
        # Submit the HTTP/3 request without waking the I/O controller
        hash<auto> result = conn.submitRequest(method, path, headers, body, True, \request_sent);
        int sid = result.stream_id;

        # Queue the datagram (both request and datagram are now pending)
        int qsid = h3conn.getSessionId();
        if (!qsid) {
            dropUnrecordedRequest(sid);
            throw "HTTPCLIENT-STATE-ERROR", "QUIC session not yet established";
        }
        try {
            (HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation())).submitQuicDatagram(qsid, sid, datagram);
        } catch (hash<ExceptionInfo> ex) {
            dropUnrecordedRequest(sid);
            rethrow;
        }

        # Single wake for both request and datagram
        conn.notifyPendingData();

        return result;
    }

    #! Returns True because HTTP/3 supports streaming requests
    /** @return True
    */
    bool supportsStreaming() {
        return True;
    }

    #! Starts a streaming request (for bidirectional streaming over HTTP/3)
    /** @param method HTTP method (typically POST for bidi streaming)
        @param path request path
        @param headers request headers
        @param body_streaming if True, keep the request body stream open for
        bidirectional communication (e.g., gRPC bidi streaming); the caller must
        send data via sendData() and close the stream explicitly.  If False (default),
        the request is submitted with END_STREAM on the HEADERS frame, which is
        appropriate for response-only streaming (e.g., SSE).
        @param body one-shot request body (optional)
        @param notifier optional EventNotifier signaled when raw response
        items are available to @ref readData()
        @param sse_install_eligible permits installing the SSE parser for a qualifying response

        @return the stream ID

        @throw HTTPCLIENT-CANCELLED the stream was cancelled during connection setup
        @throw HTTPCLIENT-NOT-READY the connection is not ready for the streaming request
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use
        @throw HTTPCLIENT-TIMEOUT if connection establishment timed out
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
                throw "HTTPCLIENT-CANCELLED",
                    "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "starting streaming request: %s %s", method, http_client_diagnostic_target(path));

        # test hook (a debug build of the library only; see HttpClientStreamHandle::dbgSetBeforeSubmitHook())
        callBeforeSubmitHookIfSet();
        bool cancelled;
        try {
            # Submit the streaming request — register the data_channel as the
            # completion action so each response chunk is pushed to it via
            # ChannelAction::trySend (pure C++ on I/O thread)
            checkTls();
            cancelled = recordSubmittedStream(h3conn.submitRequestStreamingWithChannel(method, path, headers,
                body, data_channel, body_streaming, notifier, sse_install_eligible,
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
                throw "HTTPCLIENT-CANCELLED",
                    "stream was cancelled during connection setup";
            }
        }

        log(LoggerLevel::DEBUG, "starting SSE streaming request: %s %s", method, http_client_diagnostic_target(path));

        bool cancelled;
        try {
            checkTls();
            cancelled = recordSubmittedStream(h3conn.submitRequestSse(method, path, headers, body, queue, notifier,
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

    #! Waits until the peer has acknowledged the data sent on the stream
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
        return HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation()).waitForQuicClientStreamFlushed(sid, timeout_ms) == 1 ? 1 : 0;
    }

    #! True while the request write side of a streamed request is open: it was not ended by a send (qore#7443)
    /** @note the caller must hold @ref lock
    */
    private bool isRequestSideOpenLocked() {
        return request_body_streaming && !request_end_sent;
    }

    #! Sends data on a streaming connection
    /** The request can be sent whatever has been read of the response: a server can send its complete response
        before the request is complete and keep reading the request (RFC 9114 section 4.1), and a send reports a stop,
        a close or a reset of the stream by the server in the same way before and after the response is read.

        @param data the data to send
        @param end_stream if True, signals end of stream; an empty half-close (no data and \a end_stream \c True) of
        a stream that the server stopped reading or closed without an error, or that was cancelled, is a no-op
        (half-close is idempotent)

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode, the stream was not started or was cancelled, it is not
        yet established, or its request body is not streamed
        @throw HTTPCLIENT-STREAM-CLOSED if the connection is closed (whether at entry or while sending, with any
        recorded connection error in \c ex.arg), or if the server has stopped reading the stream or closed it without
        an error, for example with \c STOP_SENDING(H3_NO_ERROR) after sending its complete
        response before the request was complete (RFC 9114 section 4.1.2); the
        response can still be read with @ref readData()
        @throw QUIC-STREAM-RESET if the server reset the stream or stopped reading it with an error; every later send
        raises it again
        @throw HTTP3-FLOW-CONTROL if the stream's send buffer did not drain in time: when the server has not granted
        the flow-control credit for the data staged, the send waits for it for the request timeout (twice the connect
        timeout without one); the data was not sent

        @note only a send that raises \c HTTP3-FLOW-CONTROL can be made again; after any other error, such as a
        cancellation of the thread, it is not known whether the data was sent: call @ref cancel() then

        @note a send waits while the stream's send buffer is full, so it must not be called on the I/O thread of the
        async I/O controller, nor in the \c continuePoll() of a poll operation that the controller runs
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
            if (!exists stream_id) {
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
        # checks.  The underlying H3 connection may have been closed while the
        # stream handle's state is still Open.  Catching this here (and
        # translating HTTP3-CONNECTION-CLOSED in the catch block below)
        # produces a consistent HTTPCLIENT-STREAM-CLOSED regardless of whether
        # the I/O thread has recorded the close yet (qore#9387).  A draining
        # connection (the server sent GOAWAY) still completes the streams in
        # progress (RFC 9114 section 5.2), so their requests can still be sent.
        if (h3conn.isClosed()) {
            if (end_stream && data.empty()) {
                return;
            }
            throw "HTTPCLIENT-STREAM-CLOSED",
                sprintf("cannot send data: H3 connection closed (state: %y)",
                    h3conn.getConnectionState()),
                h3conn.getPollOperation().getError();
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
                    h3conn.sendStreamData(sid, data, False, getConnectWait());
                }
                # the trailers are sent and removed as one step for a cancellation of the thread: they cannot be sent
                # twice (qore#9738)
                sending_trailers = True;
                defer_thread_cancel(sub () {
                    h3conn.sendTrailers(sid, trailers);
                    recordRequestEnd();
                });
                return;
            }
            # a half-close on a stream the server has already closed is a no-op in sendStreamData()
            h3conn.sendStreamData(sid, data, end_stream, getConnectWait());
        } catch (hash<ExceptionInfo> ex) {
            # data that was not sent leaves the trailers to the send that is made again, also if the thread was
            # stopped while it waited to send it (qore#9738)
            if (trailers && ex.err != "HTTP3-FLOW-CONTROL"
                    && (sending_trailers || !HttpClientHandOutStopErrors{ex.err})) {
                defer_thread_cancel(sub () { removeTrailers(); });
            }
            if (ex.err == "HTTP3-CONNECTION-CLOSED") {
                if (end_stream && data.empty()) {
                    return;
                }
                throw "HTTPCLIENT-STREAM-CLOSED", sprintf("cannot send data: %s", ex.desc), ex.arg;
            }
            if (ex.err == "QUIC-STREAM-CLOSED") {
                throw "HTTPCLIENT-STREAM-CLOSED", sprintf("cannot send data: stream %d was closed by the server",
                    sid);
            }
            if (ex.err == "QUIC-STREAM-RESET") {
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

    #! Closes the write side of a streaming connection
    /** Sends an empty DATA frame with END_STREAM to signal that no more data
        will be sent. Equivalent to \c sendData(binary(), True).

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode
    */
    writesDone() {
        sendData(binary(), True);
    }

    #! Reads data from a streaming connection
    /** Reads the next chunk of data from this streaming HTTP/3 request.

        The return value follows the same convention as the HTTP/2 streaming
        API for unified handling:
        - \c binary or \c string: body data chunk
        - \c hash with \c end_stream key: stream is complete
        - \c hash with \c error key: stream error
        - any other \c hash: an item of the stream without data, such as the response headers or an empty body
          chunk; it is not the end of the stream
        - \c NOTHING: timeout (no data within \a timeout_ms)

        Blocks deterministically until data arrives from the server via the
        internal channel (same pattern as HTTP/2 streaming).

        @param timeout_ms timeout for waiting for data

        @return data chunk, end_stream sentinel hash, error hash, or NOTHING on timeout (never for a stream that has
        ended)

        @throw HTTPCLIENT-STATE-ERROR if not in streaming mode
        @throw HTTPCLIENT-STREAM-CLOSED if the stream is in error/cancelled state
        and no more data is available, or its end was returned, also while the end is still arriving (qore#8145)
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
            # NOTE: do NOT check Complete state here — the C++ ChannelAction
            # may have set Complete before all data is delivered to the channel.
            # Completion is detected by takeStreamItem() below: the channel is
            # closed after the end of the stream, and a closed and empty channel
            # raises HTTPCLIENT-STREAM-CLOSED.
        }

        # Read from the channel — the ChannelAction pushes response chunks
        # directly from the I/O thread via trySend (pure C++).
        #
        # an explicit 0 takes an item only if one is queued (a caller-intended non-blocking drain, e.g.
        # DataStreamClientIo's sendDSv1Stream polling for early server errors), as with the other HTTP reader APIs
        {
            *hash<auto> item = takeStreamItem(data_channel, wait_timeout, "stream is closed");
            if (!item) {
                return NOTHING;
            }
            auto rv = item.value;
            # ChannelAction pushes the full response hash from the I/O thread.
            # Extract body data for the streaming API, and detect end_stream.
            if (rv.typeCode() == NT_HASH) {
                if (rv.err) {
                    # Error response from ChannelAction::executeError
                    {
                        AutoLock al(lock);
                        state = HttpClientStreamState::Error;
                    }
                    return {"error": rv};
                }
                # Whether this is the first response-bearing event.  status_code
                # is cloned into every streaming event (it persists across body
                # chunks), so this is the only reliable way to tell the response
                # headers event from a mid-stream body chunk.
                bool first_response = !exists response;
                # The status and headers of an event that also carries the first body data, with or without the end of
                # the stream, are returned first, the data by the next call and the end after the data
                *data coalesced_body = getCoalescedDeferredBody(rv, first_response);
                # Capture response metadata (status_code, headers, protocol)
                # for getResponse() — H2 does this in its own readData, and
                # DataStreamClientIo calls getResponse() to recover headers
                # that arrive coalesced with body bytes. Do NOT merge into
                # the response on end_stream events — H3 end_stream events
                # carry no headers and merging wedges response delivery.
                if ((rv.status_code || rv.headers) && !exists response) {
                    AutoLock al(lock);
                    response = rv;
                }
                if (rv.end_stream) {
                    AutoLock al(lock);
                    state = HttpClientStreamState::Complete;
                    # Preserve trailers from the terminal event without overwriting headers/status_code (qore#9721)
                    if (rv.trailers) {
                        response.trailers = rv.trailers;
                    }
                    # If body is coalesced with end_stream, the end_stream
                    # sentinel is deferred until the body has been returned —
                    # otherwise the caller never sees the completion signal
                    # and blocks forever on the next readData().
                    if (rv.body) {
                        pending_end_stream = True;
                    }
                    # deferred together with the end, so that no read returns the end before the data
                    if (exists coalesced_body) {
                        pending_body = coalesced_body;
                    }
                } else if (exists coalesced_body) {
                    AutoLock al(lock);
                    pending_body = coalesced_body;
                }
                # For initial response headers (no body) — return the full hash
                # so callers can inspect the response (CONNECT 200, etc.)
                if ((rv.status_code || rv.headers) && !rv.body) {
                    # a response without a body can end with its headers
                    return rv.end_stream ? returnStreamEnd(rv) : rv;
                }
                # Coalesced response metadata + first body chunk: deliver the
                # response hash as a standalone event, so that a caller can
                # validate the status code before it gets data (ex: the
                # WebSocket extended-CONNECT handshake); neither the data nor
                # the end of the stream, which follow, is in the hash
                if (exists coalesced_body) {
                    return rv - ("body", "end_stream");
                }
                # Return body data if present
                if (rv.body) {
                    return rv.body;
                }
                # only the real end of the stream is returned as the end_stream sentinel; any other item without
                # data, status or headers is returned as it is, as with HTTP/1.1 and HTTP/2, and the stream goes on
                # (qore#8179); the client poll operation sends no such item today (its items carry the status and
                # the headers, and an empty body has no "body" key, see SocketQuicClientPollOperation::getOutput())
                if (rv.end_stream) {
                    return returnStreamEnd({"end_stream": True});
                }
                return rv;
            }
            return rv;
        }
    }

    #! Send a QUIC DATAGRAM frame on this stream's datagram channel (RFC 9221/9297)
    sendDatagram(binary data) {
        if (!exists stream_id) {
            throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
        }
        int sid = h3conn.getSessionId();
        if (!sid) {
            throw "HTTPCLIENT-STATE-ERROR", "QUIC session not yet established";
        }
        (HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation())).submitQuicDatagram(sid, stream_id, data);
        # Wake the I/O controller so the datagram is written promptly
        conn.notifyPendingData();
    }

    #! Opens an HTTP/3 datagram channel and wakes a datagram reader if the request is refused
    /** Like @ref HttpClientStreamHandle::submitAsyncWithNotifier() with an empty body. The caller must first
        wait for the connection to be ready. If the response status is not 200, @ref readDatagram() returns
        @ref nothing after queued messages so the caller can inspect the response. A successful response leaves
        the queue open for datagrams arriving after the end of the stream.

        @param method HTTP method
        @param path request path
        @param headers request headers
        @return the future of the HTTP response
        @throw HTTPCLIENT-NOT-READY the connection is not ready or no longer takes requests
        @throw HTTPCLIENT-STATE-ERROR the stream is already in use or the QUIC session is unavailable
        @since HttpClientIo 1.47
    */
    Future submitDatagramChannel(string method, string path, hash<auto> headers) {
        EventNotifier notifier();
        hash<auto> result = submitAsyncWithNotifier(method, path, headers, binary(), notifier);
        on_error cancel();
        registerDatagramQueue();
        # The watch owns only the queue and the raw future. In particular it cannot keep this handle
        # alive or decode the response on the controller's callback worker.
        datagram_watch = "http3-datagram:" + get_object_unique_hash(self);
        Qore::AsyncIoController::submit(<SocketPollOperationInfo>{
            "sock": notifier,
            "spop": new DatagramResponseWatch(notifier, ended_future, datagram_queue),
            "owner": datagram_watch,
            "to": -1,
            "has_on_complete": True,
        });
        return result.future;
    }

    #! A registered queue remains readable after the session has ended
    private registerDatagramQueue() {
        if (datagram_queue) {
            return;
        }
        if (!exists stream_id) {
            throw "HTTPCLIENT-STATE-ERROR", "stream not yet established";
        }
        int sid = h3conn.getSessionId();
        if (!sid) {
            throw "HTTPCLIENT-STATE-ERROR", "QUIC session not yet established";
        }
        Queue q(-1);
        HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation()).registerQuicDatagramQueue(sid, stream_id, q);
        datagram_queue = q;
    }

    #! Read the next incoming QUIC datagram on this stream's channel (RFC 9221/9297)
    /** Blocks up to @a timeout_ms for a datagram on a per-stream \c Queue
        populated by the I/O thread.  No handler-thread socket I/O, no C++-level
        condition-variable wait across the Qore/C++ boundary — matches the
        \c Channel-based pattern used for HTTP/3 stream body data.

        The Queue is registered on submission of a datagram channel or on the first read; it stays registered
        for the lifetime of this stream handle and is unregistered by the destructor.

        The Queue holds up to 1024 datagrams and 1 MiB that have not been read; further ones are dropped.  Before the
        first call, up to 4096 datagrams and 4 MiB are kept for all streams of the connection together, of which the
        Queue takes as many as it has room for.  Datagrams can be read after the response has ended.

        @param timeout_ms maximum wait time (default 30 seconds)
        @return the datagram payload as binary data, or @ref nothing on timeout or
        when the QUIC session has closed (the session pushes a @c NOTHING sentinel).
    */
    *binary readDatagram(timeout timeout_ms = 30s) {
        registerDatagramQueue();
        try {
            auto v = datagram_queue.get(timeout_ms);
            # NOTHING sentinel from session-close; everything else is the datagram
            # payload (BinaryNode).
            return v instanceof binary ? v : NOTHING;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "QUEUE-TIMEOUT") {
                return NOTHING;
            }
            rethrow;
        }
    }

    #! Check if the remote peer supports QUIC datagrams on this connection
    bool isDatagramSupported() {
        int sid = h3conn.getSessionId();
        if (!sid) {
            return False;
        }
        return HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation()).isQuicDatagramSupported(sid);
    }

    #! Get the maximum datagram payload size for this connection
    int getMaxDatagramSize() {
        if (!exists stream_id) {
            return 0;
        }
        int sid = h3conn.getSessionId();
        if (!sid) {
            return 0;
        }
        return HttpClientIoSocketAccess::socketOf(h3conn.getPollOperation()).getQuicMaxDatagramSize(sid, stream_id);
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
        return h3conn.markFrameStateCloseSent(sid);
    }

    #! Installs a WebSocket frame-state decoder for this H3 CONNECT stream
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
            h3conn.installFrameState(sid, msg_queue, install_body, max_message_size);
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
                h3conn.installEventStreamState(sid, queue, notifier, install_body);
            } else {
                h3conn.installSseState(sid, queue, notifier, install_body, max_response_body_size);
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
        return exists sid ? h3conn.getStreamLastDataUs(sid) : 0;
    }

    #! @see HttpClientStreamHandle::isIdle()
    bool isIdle(int since_us, int idle_us) {
        *int sid;
        {
            AutoLock al(lock);
            sid = stream_id;
        }
        return exists sid
            ? h3conn.isStreamIdle(sid, since_us, idle_us)
            : HttpClientStreamHandle::isIdle(since_us, idle_us);
    }
}

#! Wakes a datagram reader on refusal or cancellation, after already queued datagrams
class DatagramResponseWatch inherits AsyncSocketIo::NotifierPollOperation {
    private {
        Future response;
        Queue messages;
    }

    constructor(EventNotifier notifier, Future response, Queue messages)
            : AsyncSocketIo::NotifierPollOperation(notifier) {
        self.response = response;
        self.messages = messages;
    }

    nothing onComplete(hash<SocketPollResultInfo> result) {
        if (!response.isDone() || response.isError() || response.get().status_code != 200) {
            messages.push(NOTHING);
        }
    }
}

} # namespace HttpClientIo
