# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http2SseStream.qc SSE streaming over HTTP/2

/* Http2SseStream.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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
public namespace HttpServerAsyncIo {

#! SSE connection over HTTP/2 stream
/** Pushes Server-Sent Events over an HTTP/2 stream as DATA frames.  The
    stream is kept open (no END_STREAM flag) until explicitly closed,
    allowing the server to push events incrementally.

    Unlike @ref HttpSseStreamPollOperation (which keeps an explicit event
    queue for an I/O-thread poll loop to drain), this class hands each frame
    to @ref Qore::Socket::sendHttp2StreamData().  That public Socket API
    delegates HTTP/2 DATA enqueue to the async I/O controller and wakes the
    owning poll operation to flush nghttp2 pending data.

    Queueing never waits for the client: the data buffered for the stream beyond the client's flow-control window
    is bounded (see @ref setMaxBufferSize(), applied with @ref Qore::Socket::setHttp2StreamSendLimit()), and an
    event that would exceed the bound drops the client: the stream is reset with \c RST_STREAM(CANCEL), its end is
    reported, and the call that queued the event raises \c SSE-CLIENT-OVERFLOW (see
    @ref httpserverasyncio_sse_buffer).
*/
public class Http2SseStream inherits AbstractSseConnection {
    public {
        #! Formerly the timeout of the wait for the stream to drain; no longer used, as queueing never waits
        const DefaultDrainTimeout = 5s;
    }

    private {
        #! Socket the HTTP/2 session is running on
        Socket sock;

        #! The HTTP/2 stream ID for this SSE stream
        int stream_id;

        #! Optional callback to wake the async I/O controller after each write
        /** Called after @ref queueRawString() and @ref queueRawEvent() submit
            data.  The Socket API already wakes the owning async I/O
            controller after a successful enqueue; this callback is retained
            for callers that want an explicit wake hook around the higher-level
            SSE operation.

            @see @ref AsyncSocketIo::AsyncSocketIoController::wakeSocket()
        */
        *code<nothing()> wake_callback;

        #! True while the stream is open
        bool stream_open = True;

        #! True once response headers have been submitted
        bool headers_sent = False;

        #! Mutex protecting heartbeat timer state
        Mutex heartbeat_mutex();

        #! Heartbeat interval in milliseconds; 0 disables the heartbeat
        int heartbeat_ms = DefaultSseHeartbeatIntervalMs;

        #! The UTF-8 bytes of the heartbeat payload sent when the interval expires with no outbound traffic
        binary heartbeat_msg = binary(DefaultSseHeartbeatMsg);

        #! Async I/O controller timer ID for the next heartbeat
        *int heartbeat_timer_id;

        #! Generation value used to ignore canceled or superseded timer callbacks
        int heartbeat_generation = 0;

        #! Monotonic-clock microseconds of the last successful SSE DATA write
        int last_send_us = clock_get_monotonic_us();
    }

    #! Creates an SSE stream over HTTP/2 using an existing poll operation
    /** Legacy constructor; kept for compatibility with callers that already
        hold the @ref Http2PollOperation.  Prefer the socket-based constructor
        for new code.

        @param poll_op the HTTP/2 poll operation for the connection
        @param stream_id the HTTP/2 stream ID to use for SSE
    */
    constructor(Http2PollOperation poll_op, int stream_id) {
        self.sock = poll_op.getSocket();
        self.stream_id = stream_id;
    }

    #! Creates an SSE stream over HTTP/2 directly on a socket
    /** @param sock the socket the HTTP/2 session is running on
        @param stream_id the HTTP/2 stream ID to use for SSE
        @param wake_callback optional callback to wake the async I/O controller
            after each write
        @param headers_already_sent set to True if the caller already submitted
            the response headers (via @ref Qore::Socket::submitHttp2StreamingResponseHeaders());
            in that case @ref sendHeaders() must not be called again
    */
    constructor(Socket sock, int stream_id, *code<nothing()> wake_callback,
            bool headers_already_sent = False) {
        self.sock = sock;
        self.stream_id = stream_id;
        self.wake_callback = wake_callback;
        self.headers_sent = headers_already_sent;
        if (headers_sent) {
            rescheduleHeartbeatTimer();
        }
    }

    #! Cancels the heartbeat timer of a stream that is destroyed
    /** The callback of the timer calls a method of this object without holding it, so that a timer that is still
        armed when the last reference to the stream is released (a stream that is dropped without being closed, as when
        the setup of its connection fails) would run on the deleted object and raise \c OBJECT-ALREADY-DELETED
        (qore#8915); the end of the stream cancels the timer as well (see @ref close() and @ref abort())
    */
    destructor() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        stream_open = False;
        cancelHeartbeatTimerLocked();
    }

    string getProtocol() {
        return "http2";
    }

    #! Queues a structured SSE event for sending
    /** @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, or the retry value is not a
        non-negative integer; nothing is queued (see @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat")
    */
    queueEvent(*string event_type, string data, *string id, *int retry) {
        queueRawEvent({
            "type": event_type,
            "data": data,
            "id": id,
            "retry": retry,
        });
    }

    #! Queues a raw SSE event hash for sending
    /** @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, or the retry value is not a
        non-negative integer; nothing is queued (see @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat")
    */
    queueRawEvent(hash<auto> event) {
        queueRawString(formatSseEvent(event));
    }

    #! Pushes a pre-formatted SSE text frame onto the HTTP/2 stream
    /** Writes the frame as one or more HTTP/2 DATA frames.  Safe to call from
        any thread; never waits for the client, and wakes the I/O controller
        after every submission.

        @param str the pre-formatted SSE frame text; it is sent in UTF-8, the encoding of an event stream (see
        @ref SseEventFormat::toUtf8())

        @throw SSE-EVENT-ERROR the frame cannot be converted to UTF-8; nothing is sent, and the stream stays open
        @throw SSE-CLOSED the stream is closed
        @throw SSE-CLIENT-OVERFLOW the frame would take the data buffered for the client over its bound (see
        @ref setMaxBufferSize()); the frame is not queued, and the client has been dropped
    */
    queueRawString(string str) {
        # an event stream is always UTF-8: the bytes of the frame in UTF-8 are sent as they are (qore#8793); a UTF-8
        # string, the usual case, is not given to SseEventFormat::toUtf8(), whose call costs more than the copy
        binary data = str.encoding() == "UTF-8" ? binary(str) : SseEventFormat::toUtf8(str);
        if (!isStreamOpen()) {
            throw "SSE-CLOSED", "SSE stream is closed";
        }
        bool queued;
        try {
            queued = sendRawStringIntern(data);
        } catch (hash<ExceptionInfo> ex) {
            if (!markStreamClosed()) {
                # the stream was closed after the check above
                throw "SSE-CLOSED", "SSE stream is closed";
            }
            rethrow;
        }
        if (!queued) {
            if (!isStreamOpen()) {
                # the stream was closed after the check above: what it has is still sent
                throw "SSE-CLOSED", "SSE stream is closed";
            }
            dropOverflowingClient(data.size());
        }
        # the data waits for the client until the client has taken it (qore#7280)
        noteSendSubmitted(data.size());
        noteSseDataSent();
    }

    #! Configures the SSE heartbeat for this stream
    /** The heartbeat is an SSE comment frame sent only after the stream has had
        no outbound SSE DATA traffic for \a interval_ms.  Timers are driven by
        the async I/O controller, and each heartbeat wakes the HTTP/2 connection
        so queued DATA frames are flushed promptly.

        @param interval_ms heartbeat interval in milliseconds; 0 disables the heartbeat
        @param msg raw bytes to send (must already be SSE-framed, e.g. \c ":hb\\n\\n"); sent in UTF-8

        @throw SSE-EVENT-ERROR the message cannot be converted to UTF-8; see @ref SseEventFormat::toUtf8()
    */
    setHeartbeat(int interval_ms, string msg = DefaultSseHeartbeatMsg) {
        binary bytes = SseEventFormat::toUtf8(msg);
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        heartbeat_ms = interval_ms;
        heartbeat_msg = bytes;
        last_send_us = clock_get_monotonic_us();
        rescheduleHeartbeatTimerLocked();
    }

    #! Hands data to the stream; returns @ref False if it would take the buffered data over the stream's bound
    private bool sendRawStringIntern(binary data) {
        try {
            sock.sendHttp2StreamData(stream_id, data, False);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "HTTP2-FLOW-CONTROL") {
                return False;
            }
            rethrow;
        }
        if (wake_callback) {
            wake_callback();
        }
        return True;
    }

    #! Sets the bound of the data buffered for the stream in the HTTP/2 session
    private applyMaxBufferSize(int size) {
        try {
            sock.setHttp2StreamSendLimit(stream_id, size);
        } catch (hash<ExceptionInfo> ex) {
            # the stream has already ended: its next send reports it
        }
    }

    bool isOpen() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        return stream_open && sock.isOpen();
    }

    bool isDisconnected() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        return !stream_open || !sock.isOpen();
    }

    #! Returns 0 — events are handed to the controller immediately, with no adapter queue
    int getQueueSize() {
        return 0;
    }

    close() {
        # the end of the stream is reported however it ends (see setEndCallback()), and first: the teardown below
        # can release the last reference to this object
        notifyEnded();
        if (!markStreamClosed()) {
            return;
        }
        # close() is a teardown path: swallow HTTP/2 transport errors
        # (stream already reset, session gone, GOAWAY in flight, etc.) so
        # cleanup callers don't have to wrap every close in try/catch.
        # stream_open has already been flipped, so isOpen() / isDisconnected()
        # report the closed state regardless of whether END_STREAM lands.
        try {
            sock.sendHttp2StreamData(stream_id, NOTHING, True);
            if (wake_callback) {
                wake_callback();
            }
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    abort() {
        notifyEnded();
        markStreamClosed();
        # the connection ends the wait of a reset stream for the minimum rate
        stopSendRateChecks();
        # abort() is a teardown path: same rationale as close(); Socket::resetHttp2Stream() wakes the I/O thread itself
        try {
            sock.resetHttp2Stream(stream_id);
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Returns the payload bytes of the stream that the connection has taken, or -1 if the stream is gone (qore#7280)
    /** The client's flow control takes the data from the stream's buffer; see
        @ref Qore::Socket::getHttp2StreamTakenBytes() "Socket::getHttp2StreamTakenBytes()"
    */
    private int getSendTakenBytes() {
        return sock.getHttp2StreamTakenBytes(stream_id);
    }

    #! Checks the minimum rate of the stream's connection; returns @ref True if the stream must end for it (qore#7280)
    /** See @ref Qore::Socket::checkHttp2StreamSendRate() "Socket::checkHttp2StreamSendRate()"
    */
    private bool checkConnectionSendRate(bool waiting, int min_rate, int window_ms) {
        return sock.checkHttp2StreamSendRate(stream_id, waiting, min_rate, window_ms);
    }

    #! Returns the minimum rate of the stream's connection in bytes per second, or 0 if it has none (qore#7280)
    /** See @ref Qore::Socket::getHttp2SendMinRate() "Socket::getHttp2SendMinRate()"
    */
    private int getConnectionSendMinRate() {
        return sock.getHttp2SendMinRate();
    }

    #! Returns the check interval of the minimum rate of the stream's connection in milliseconds, or -1 if none
    /** See @ref Qore::Socket::getHttp2SendRateCheckInterval() "Socket::getHttp2SendRateCheckInterval()"
    */
    private int getConnectionSendRateCheckInterval() {
        return sock.getHttp2SendRateCheckInterval();
    }

    #! Returns the HTTP/2 stream ID
    int getStreamId() {
        return stream_id;
    }

    #! Returns the underlying socket
    Socket getSocket() {
        return sock;
    }

    #! Submits the response headers that start the SSE stream
    /** Must not be called if the constructor was invoked with
        \c headers_already_sent = True.

        @param extra_headers additional response headers to include alongside
            \c Content-Type: text/event-stream

        @throw SSE-HEADERS-SENT the response headers have already been sent
    */
    sendHeaders(*hash<auto> extra_headers) {
        if (headers_sent) {
            throw "SSE-HEADERS-SENT", "SSE headers already sent";
        }
        # the headers are set in an "auto!" local: a caller's literal may be narrowed (e.g. hash<string, int> for
        # {"X-Count": 1}), and adding the content-type header would throw
        hash<auto!> headers = extra_headers ?? {};
        headers."content-type" = "text/event-stream";
        headers."cache-control" = "no-cache";
        sock.submitHttp2StreamingResponseHeaders(stream_id, 200, headers);
        headers_sent = True;
        if (wake_callback) {
            wake_callback();
        }
        noteSseDataSent();
    }

    #! Formats an SSE event according to the spec
    /** @param event hash with optional keys: type, data, id, retry
        @return formatted SSE event string

        @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, or the retry value is not a
        non-negative integer; see @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat"
    */
    static string formatSseEvent(hash<auto> event) {
        return SseEventFormat::formatEvent(event);
    }

    private bool isStreamOpen() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        return stream_open;
    }

    private bool markStreamClosed() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        {
            AutoLock al(heartbeat_mutex);
            if (!stream_open) {
                return False;
            }
            stream_open = False;
            cancelHeartbeatTimerLocked();
        }
        # without the lock of the heartbeat: the callback refers to the object that can hold this stream, and a server
        # that still holds this stream after its end (until its client closes it) would keep the object
        releaseHeartbeatMessageCallback();
        return True;
    }

    private noteSseDataSent() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        last_send_us = clock_get_monotonic_us();
        rescheduleHeartbeatTimerLocked();
    }

    private rescheduleHeartbeatTimer() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        AutoLock al(heartbeat_mutex);
        rescheduleHeartbeatTimerLocked();
    }

    private rescheduleHeartbeatTimerLocked() {
        cancelHeartbeatTimerLocked();
        if (heartbeat_ms <= 0 || !stream_open || !headers_sent) {
            return;
        }
        int elapsed_ms = (clock_get_monotonic_us() - last_send_us) / 1000;
        int delay_ms = heartbeat_ms - elapsed_ms;
        if (delay_ms < 1) {
            delay_ms = 1;
        }
        int generation = heartbeat_generation;
        try {
            # the static API: no controller wrapper per frame (issue #6836)
            heartbeat_timer_id = Qore::AsyncIoController::addTimerDelay(milliseconds(delay_ms),
                heartbeatCallback(\handleHeartbeatTimer(), generation));
        } catch (hash<ExceptionInfo> ex) {
            # at the end of the process, the work of the module cleanup cannot add timers after its deadline (see
            # @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()"): the stream goes on without its
            # heartbeat comments (qore#7027)
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR") {
                rethrow;
            }
        }
    }

    private cancelHeartbeatTimerLocked() {
        ++heartbeat_generation;
        if (heartbeat_timer_id) {
            try {
                # the static API: no controller wrapper per frame (issue #6836)
                Qore::AsyncIoController::cancelTimer(timer_id: heartbeat_timer_id);
            } catch (hash<ExceptionInfo> ex) {
            }
            remove heartbeat_timer_id;
        }
    }

    #! Calls the weak method reference from outside the stream's object scope
    private static code<nothing()> heartbeatCallback(code callback, int generation) {
        return sub () {
            bool entered = False;
            try {
                callback(generation, \entered);
            } catch (hash<ExceptionInfo> ex) {
                # A timer can already be claimed by a worker when it is canceled. Preserve exceptions from a running
                # handler.
                if (entered || ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        };
    }

    private handleHeartbeatTimer(int generation, reference<bool> entered) {
        entered = True;
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex hbm_pin = heartbeat_mutex;
        binary msg;
        int interval_ms;
        int sent_us;
        {
            AutoLock al(heartbeat_mutex);
            if (!stream_open || !headers_sent || heartbeat_ms <= 0
                    || generation != heartbeat_generation) {
                return;
            }
            remove heartbeat_timer_id;
            int elapsed_ms = (clock_get_monotonic_us() - last_send_us) / 1000;
            if (elapsed_ms < heartbeat_ms) {
                rescheduleHeartbeatTimerLocked();
                return;
            }
            msg = heartbeat_msg;
            interval_ms = heartbeat_ms;
            sent_us = last_send_us;
        }

        # a handler that generates the message does so on a handler thread, which sends it
        if (*int next_ms = startHeartbeatMessage(msg, interval_ms)) {
            AutoLock al(heartbeat_mutex);
            # the handler thread can have sent the message already: the next heartbeat is due after the interval then
            if (generation == heartbeat_generation && last_send_us == sent_us) {
                last_send_us = clock_get_monotonic_us() - (interval_ms - next_ms) * 1000;
            }
            rescheduleHeartbeatTimerLocked();
            return;
        }

        try {
            if (!sendRawStringIntern(msg)) {
                # a client that does not take even the heartbeat is dropped; no caller gets the error
                try {
                    dropOverflowingClient(msg.size());
                } catch (hash<ExceptionInfo> ex) {
                }
                return;
            }
            noteSseDataSent();
        } catch (hash<ExceptionInfo> ex) {
            markStreamClosed();
            return;
        }
        # the heartbeat waits for the client until the client has taken it (qore#7280)
        noteSendSubmitted(msg.size());
    }
}

} # namespace HttpServerAsyncIo
