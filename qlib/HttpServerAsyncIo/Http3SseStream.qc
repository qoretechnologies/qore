# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Http3SseStream.qc SSE streaming over HTTP/3

/* Http3SseStream.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! SSE connection over HTTP/3 stream
/** This class manages a Server-Sent Events stream over an HTTP/3/QUIC connection.
    Uses the QUIC streaming API (submitQuicResponseStreaming / submitQuicStreamData)
    to enqueue SSE DATA through the async I/O controller on an HTTP/3 stream.

    The stream is kept open (no END_STREAM flag) until explicitly closed,
    allowing the server to send events incrementally.

    Queueing never waits for the client: the data staged for the stream beyond the client's flow-control credit is
    bounded (see @ref setMaxBufferSize(), applied with @ref Qore::Socket::setQuicStreamSendLimit()), and an event
    that would exceed the bound drops the client (see @ref httpserverasyncio_sse_buffer).

    @since Qore 3.0
*/
public class Http3SseStream inherits AbstractSseConnection {
    private {
        #! The socket for the QUIC connection
        Socket sock;

        #! The QUIC session ID
        int session_id;

        #! The HTTP/3 stream ID for this SSE stream
        int stream_id;

        #! Optional callback to wake the I/O thread after submitting data
        /** Called after each @ref Qore::Socket::submitQuicStreamData() call so the I/O thread
            processes the queued data immediately rather than waiting for the next
            timer or socket event.

            @see @ref AsyncSocketIo::AsyncSocketIoController::wakeSocket()
        */
        *code<nothing()> wake_callback;

        #! Queue of events to send
        Queue event_queue();

        #! True if the stream is open
        bool stream_open = True;

        #! True if response headers have been sent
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

    #! Creates an SSE stream over HTTP/3
    /** @param sock the socket for the QUIC connection
        @param session_id the QUIC session ID
        @param stream_id the HTTP/3 stream ID to use for SSE
        @param wake_callback optional callback to wake the I/O thread after data submission
        @param headers_already_sent set to True if the caller already submitted
            the response headers (via @ref Qore::Socket::submitQuicResponseStreaming());
            in that case @ref sendHeaders() must not be called again
    */
    constructor(Socket sock, int session_id, int stream_id, *code<nothing()> wake_callback,
            bool headers_already_sent = False) {
        self.sock = sock;
        self.session_id = session_id;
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
        return "http3";
    }

    queueEvent(*string event_type, string data, *string id, *int retry) {
        queueRawEvent({
            "type": event_type,
            "data": data,
            "id": id,
            "retry": retry,
        });
    }

    queueRawEvent(hash<auto> event) {
        queueRawString(Http2SseStream::formatSseEvent(event));
    }

    #! Pushes a pre-formatted SSE text frame onto the HTTP/3 stream
    /** Safe to call from any thread; never waits for the client.

        @param str the pre-formatted SSE frame text; it is sent in UTF-8, the encoding of an event stream (see
        @ref SseEventFormat::toUtf8())

        @throw SSE-EVENT-ERROR the frame cannot be converted to UTF-8; nothing is sent, and the stream stays open
        @throw SSE-CLOSED the stream is closed
        @throw SSE-CLIENT-OVERFLOW the frame would take the data staged for the client over its bound (see
        @ref setMaxBufferSize()); the frame is not queued, and the client has been dropped (the stream is reset with
        \c H3_REQUEST_CANCELLED)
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
        the async I/O controller, and each heartbeat wakes the HTTP/3 connection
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

    #! Hands data to the stream; returns @ref False if it would take the staged data over the stream's bound
    private bool sendRawStringIntern(binary data) {
        if (sock.submitQuicStreamData(session_id, stream_id, data, False) == 1) {
            return False;
        }
        if (wake_callback) {
            wake_callback();
        }
        return True;
    }

    #! Sets the bound of the data staged for the stream in the QUIC session
    private applyMaxBufferSize(int size) {
        try {
            sock.setQuicStreamSendLimit(session_id, stream_id, size);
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

    int getQueueSize() {
        return event_queue.size();
    }

    close() {
        # the end of the stream is reported however it ends (see setEndCallback()), and first: the teardown below
        # can release the last reference to this object
        notifyEnded();
        if (!markStreamClosed()) {
            return;
        }
        # close() is a teardown path: swallow QUIC transport errors
        # (stream/session already gone, GOAWAY in flight, etc.) so
        # cleanup callers don't have to wrap every close in try/catch.
        # stream_open has already been flipped, so isOpen() / isDisconnected()
        # report the closed state regardless of whether END_STREAM lands.
        try {
            sock.submitQuicStreamData(session_id, stream_id, NOTHING, True);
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
        # abort() is a teardown path: same rationale as close().
        try {
            sock.cancelQuicStream(session_id, stream_id);
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    #! Returns the payload bytes of the stream that the client has acknowledged, or -1 if the stream is gone (qore#7280)
    /** See @ref Qore::Socket::getQuicStreamAckedBytes() "Socket::getQuicStreamAckedBytes()"
    */
    private int getSendTakenBytes() {
        return sock.getQuicStreamAckedBytes(session_id, stream_id);
    }

    #! Checks the minimum rate of the stream's connection; returns @ref True if the stream must end for it (qore#7280)
    /** See @ref Qore::Socket::checkQuicStreamSendRate() "Socket::checkQuicStreamSendRate()"
    */
    private bool checkConnectionSendRate(bool waiting, int min_rate, int window_ms) {
        return sock.checkQuicStreamSendRate(session_id, stream_id, waiting, min_rate, window_ms);
    }

    #! Returns the minimum rate of the stream's connection in bytes per second, or 0 if it has none (qore#7280)
    /** See @ref Qore::Socket::getQuicSendMinRate() "Socket::getQuicSendMinRate()"
    */
    private int getConnectionSendMinRate() {
        return sock.getQuicSendMinRate(session_id);
    }

    #! Returns the check interval of the minimum rate of the stream's connection in milliseconds, or -1 if none
    /** See @ref Qore::Socket::getQuicSendRateCheckInterval() "Socket::getQuicSendRateCheckInterval()"
    */
    private int getConnectionSendRateCheckInterval() {
        return sock.getQuicSendRateCheckInterval(session_id);
    }

    #! Returns the QUIC session ID
    int getSessionId() {
        return session_id;
    }

    #! Returns the HTTP/3 stream ID
    int getStreamId() {
        return stream_id;
    }

    #! Returns the wake callback
    *code<nothing()> getWakeCallback() {
        return wake_callback;
    }

    #! Returns the underlying socket
    Socket getSocket() {
        return sock;
    }

    #! Sends response headers to start the SSE stream
    /** This must be called before sending any events.
        Sends a 200 response with Content-Type: text/event-stream via deferred body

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

        # Start streaming response (deferred body, no END_STREAM)
        sock.submitQuicResponseStreaming(session_id, stream_id, 200, headers);
        headers_sent = True;
        if (wake_callback) {
            wake_callback();
        }
        noteSseDataSent();
    }

    #! Sends an SSE event on the HTTP/3 stream
    /** Formats and sends the event immediately; never waits for the client.

        @param event hash with optional keys: type, data, id, retry

        @throw SSE-CLOSED the stream is closed
        @throw SSE-CLIENT-OVERFLOW the event would take the data staged for the client over its bound; the client has
        been dropped
    */
    sendEvent(hash<auto> event) {
        if (!isStreamOpen()) {
            throw "SSE-CLOSED", "SSE stream is closed";
        }
        if (!headers_sent) {
            sendHeaders();
        }
        queueRawEvent(event);
    }

    #! Gets the next event from the queue (for sending)
    /** @return event hash or NOTHING if queue is empty
    */
    *hash<auto> getNextEvent() {
        try {
            return event_queue.get(0ms);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "QUEUE-TIMEOUT") {
                return NOTHING;
            }
            rethrow;
        }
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
