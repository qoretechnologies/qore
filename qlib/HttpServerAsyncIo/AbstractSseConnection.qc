# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file AbstractSseConnection.qc Abstract SSE connection interface

/* AbstractSseConnection.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.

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

#! Abstract interface for Server-Sent Events connections
/** This abstract class provides a protocol-agnostic interface for SSE connections,
    supporting HTTP/1.x, HTTP/2, and HTTP/3 transports transparently.

    Implementations:
    - @ref HttpSseStreamPollOperation for HTTP/1.x
    - @ref Http2SseStream for HTTP/2
    - @ref Http3SseStream for HTTP/3

*/
public class AbstractSseConnection {
    private:internal {
        #! Calls the heartbeat message callback on a handler thread; set when the server serves the stream
        *Priv::SseHeartbeatRunner heartbeat_runner;
    }

    private:internal {
        #! Callback run once when the transport reports that the peer is gone
        *code<nothing()> peer_close_callback;

        #! Set once the client has been dropped for exceeding the bound (the warning is logged once)
        bool overflow_dropped = False;

        #! Set when @ref notifyPeerClosed() has already run the callback
        bool peer_close_fired = False;

        #! Set when @ref notifyPeerClosed() itself has claimed the peer-close callback (not a dropped client)
        /** The close notifier calls it after it has removed itself from the poll operation, so the server-end
            callback is not needed then (qore#8903)
        */
        bool peer_close_notified = False;

        #! Protects the peer-close callback slot
        Mutex peer_close_mutex();

        #! The bound of the data held for the client set with @ref setMaxBufferSize(), if any
        *int max_buffer_size;

        #! The callback that logs a warning, set with @ref setWarningCallback()
        *code<nothing(string)> warning_callback;

        #! Callback run once when the stream has ended, whichever side ended it; see @ref setEndCallback()
        *code<nothing()> end_callback;

        #! Set when @ref notifyEnded() has already run the end callback
        bool end_fired = False;

        #! Callback run once when the server ends the stream itself; see @ref setServerEndCallback()
        *code<nothing()> server_end_callback;

        #! The callback that returns the heartbeat message, set with @ref setHeartbeatMessageCallback()
        *code<string()> heartbeat_msg_callback;

        #! Set when the stream has ended and @ref heartbeat_msg_callback was released, which a later call of
        #! @ref setHeartbeatMessageCallback() does not set again
        bool heartbeat_cb_released = False;

        #! Protects the state of the minimum send rate (qore#7280); never held while a method of the socket runs
        Mutex send_rate_mutex();

        #! The minimum rate set with @ref setSendMinRate(), in bytes per second; 0: no check
        int send_min_rate = 0;

        #! The window of the minimum rate in milliseconds
        int send_min_rate_window_ms = 0;

        #! The longest time between two checks of the minimum rate while data waits for the client, in milliseconds
        int send_rate_check_ms = 0;

        #! True once @ref setSendMinRate() was called, also with a rate of 0
        bool send_rate_set = False;

        #! The minimum rate that the handler set with @ref setSendMinRate(), in bytes per second
        int send_min_rate_req = 0;

        #! The window of the minimum rate that the handler set, in milliseconds
        int send_min_rate_req_window_ms = 0;

        #! The floor of the minimum rate set with @ref setSendMinRateFloor() (the listener's), in bytes per second
        int send_min_rate_floor = 0;

        #! The window of the floor of the minimum rate in milliseconds
        int send_min_rate_floor_window_ms = 0;

        #! The payload bytes handed to the transport for the stream
        int send_submitted = 0;

        #! The payload bytes handed to the transport before the next check was armed, which the next check compares the
        #! client's count with
        /** Only data handed to the transport at least one check interval before a check, and still not taken, counts
            as waiting for the client: data in flight for less than that (on HTTP/3, until the client's
            acknowledgement arrives, about one round trip) does not, so that a client that takes small events at once
            is never charged for them (qore#7280)
        */
        int send_rate_mark = 0;

        #! The check interval of the connection's rate in milliseconds, which governs the checks when it is set, or -1
        int send_rate_conn_check_ms = -1;

        #! The async I/O controller timer of the next check of the minimum rate, if any
        *int send_rate_timer_id;

        #! Generation value used to ignore canceled or superseded timer callbacks of the minimum rate
        int send_rate_generation = 0;

        #! True while the connection's minimum rate counts a wait of this stream for its client
        bool send_rate_waiting = False;

        #! True once the checks of the minimum rate have ended: the stream was aborted or dropped, or is gone
        bool send_rate_ended = False;
    }

    #! Raises an exception: a stream cannot be copied
    /** A copy would have the timers and the callbacks of the original

        @throw COPY-ERROR always

        @since HttpServerAsyncIo 1.27
    */
    copy() {
        throw "COPY-ERROR", "this object cannot be copied";
    }

    #! Reports the end of the stream if it has not been reported (see @ref setEndCallback())
    /** A stream object that is destroyed can no longer be used, so its destruction is its end; this covers a stream
        whose last reference is released before its end was reported, such as while it is being closed.  The
        server-end callback is not run then: it refers to the close notifier, which refers to this object, so it can
        only be pending here when the notifier is being destroyed with it
    */
    destructor() {
        # the timer of the minimum rate calls a method of this object without holding it
        stopSendRateChecks();
        # released after the lock: it holds the close notifier
        *code<nothing()> server_end_cb;
        {
            # pinned for the block: see @ref httpasyncio_lock_pin
            Mutex pcm_pin = peer_close_mutex;
            AutoLock al(peer_close_mutex);
            server_end_cb = remove server_end_callback;
        }
        notifyEnded();
    }

    #! Returns @ref True "True" once the end of the stream has been reported, whichever side ended it
    /** @return @ref True "True" once the stream has ended (see @ref setEndCallback()), @ref False "False" while it is
        open

        @since HttpServerAsyncIo 1.0
    */
    bool hasEnded() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        return end_fired;
    }

    #! Sets the callback run once when the server ends the stream itself with @ref close() or @ref abort()
    /** A multiplexed transport (HTTP/2, HTTP/3) reports to the stream's close notifier only an end of the stream
        that the peer causes (see @ref SseStreamCloseNotifier); the async I/O controller sets this callback so that
        a stream that the server ends is torn down by the notifier too, which runs the peer-close callback (see
        @ref setPeerCloseCallback()) that deregisters the connection from its handler, as on the HTTP/1.x path,
        where the end of the stream is the end of its socket (qore#8903).

        The callback is not run for an end that @ref notifyPeerClosed() reports, which the close notifier calls when
        it tears the stream down.  It is run for a client dropped for exceeding its bound, whose peer-close callback is
        run on the thread that drops it: the notifier then removes itself from the poll operation.

        @param cb the callback; called at most once; if the stream has already ended, it is called at once on this
        thread

        @note the callback runs on the thread that ends the stream, and can run with locks of that thread held (for
        example the lock of the SSE handler that stops the connection): it must not run user code there or wait,
        but hand its work over to another thread

        @since HttpServerAsyncIo 1.0
    */
    setServerEndCallback(*code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        {
            AutoLock al(peer_close_mutex);
            if (!end_fired) {
                server_end_callback = cb;
                return;
            }
            if (peer_close_notified) {
                # the end was reported by notifyPeerClosed(), which the close notifier calls when it tears the stream
                # down
                return;
            }
        }
        # the end reported before the callback was set is delivered now
        if (cb) {
            cb();
        }
    }

    #! Returns the underlying transport protocol
    /** @return "http1" for HTTP/1.x chunked transfer, "http2" for HTTP/2 stream
    */
    abstract string getProtocol();

    #! Sets the callback run when the transport detects that the peer disconnected
    /** Multiplexed transports (HTTP/2, HTTP/3) do not close the socket when a
        single response stream dies, so an SSE stream on such a transport learns
        about the peer only from an explicit notification.  The HTTP server sets
        this callback to deregister the connection from its handler, mirroring
        @ref HttpSseStreamPollOperation::setCloseCallback() on the HTTP/1.x path.

        On HTTP/2 and HTTP/3, a stream that the server ends itself with @ref close() or @ref abort() is torn down
        by the close notifier as well, which runs this callback on the handler pool (see
        @ref setServerEndCallback(), qore#8903).

        @param cb the callback; called at most once; if the stream has already ended (for example when its client
        was dropped while the connection was being set up), it is called at once on this thread

        @note the callback runs on the thread that reports the end of the stream: a worker thread for an end that
        the transport reports or that the server causes, or the thread that queued the event for a client dropped
        for exceeding its bound
    */
    setPeerCloseCallback(*code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        {
            AutoLock al(peer_close_mutex);
            if (!peer_close_fired) {
                peer_close_callback = cb;
                return;
            }
        }
        # the end reported before the callback was set is delivered now
        if (cb) {
            cb();
        }
    }

    #! Marks the stream closed and runs the peer-close callback exactly once
    /** Called by the transport-close notification path.  Idempotent: repeated
        calls (a stream reset followed by the connection close, for instance) run
        the callback only the first time.
    */
    notifyPeerClosed() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        *code<nothing()> cb;
        bool ended;
        {
            AutoLock al(peer_close_mutex);
            if (peer_close_fired) {
                return;
            }
            peer_close_fired = True;
            peer_close_notified = True;
            # the callback runs once, and is not kept: it can refer to objects that refer to this stream
            cb = remove peer_close_callback;
            ended = end_fired;
        }
        # close the stream first so any concurrent send fails fast instead of writing into a dead transport; a stream
        # that has already ended is not closed: the code that ended it tears it down, and a server that resets the
        # stream (abort()) must not have it ended normally by a close() that runs first (qore#8903)
        if (!ended) {
            try {
                close();
            } catch (hash<ExceptionInfo> ex) {
                # teardown path: the transport is already gone
            }
        }
        # the end is reported also for a subclass whose close() does not report it, and before the callback, which
        # can release the last reference to this object
        notifyEnded();
        if (cb) {
            cb();
        }
    }

    #! Sets the callback run once when the stream has ended, whichever side ended it
    /** Unlike the peer-close callback (see @ref setPeerCloseCallback()), which reports only an end that the
        transport detects, this callback also reports a stream that the server ends itself with @ref close() or
        @ref abort(); the HTTP server uses it to report the end of the stream to the async target of the request
        that set it up (see @ref HttpAsyncTarget::onPersistentRequestEnd()).

        @param cb the callback; called at most once; if the stream has already ended, it is called at once on this
        thread

        @note the callback runs on the thread that ends the stream or reports its end, and can run with locks of that
        thread held; it must not run user code there
    */
    setEndCallback(*code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        {
            AutoLock al(peer_close_mutex);
            if (!end_fired) {
                end_callback = cb;
                return;
            }
        }
        # the end reported before the callback was set is delivered now
        if (cb) {
            cb();
        }
    }

    #! Runs the end callback exactly once; called when the stream has ended (see @ref setEndCallback())
    /** The transports call it from @ref close() and @ref abort(), and @ref notifyPeerClosed() and the destructor call
        it; repeated calls have no effect.  A subclass that implements a transport must call it at the start of its
        @ref close() and @ref abort() (before anything that can release the last reference to the object), or a
        stream that the server ends is reported only when its peer's close is detected or the object is destroyed.
    */
    private notifyEnded() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        *code<nothing()> cb;
        *code<nothing()> server_end_cb;
        {
            AutoLock al(peer_close_mutex);
            if (end_fired) {
                return;
            }
            end_fired = True;
            # the callbacks run once, and are not kept: they can refer to objects that refer to this stream
            cb = remove end_callback;
            server_end_cb = remove server_end_callback;
            # an end that notifyPeerClosed() reports is torn down by the close notifier that calls it; the end of a
            # client dropped for exceeding its bound (dropOverflowingClient()) still needs the notifier, which removes
            # itself from the poll operation
            if (peer_close_notified) {
                remove server_end_cb;
            }
        }
        # close(), abort() and the destructor never raise an exception because of the report of the end
        if (cb) {
            try {
                cb();
            } catch () {
            }
        }
        if (server_end_cb) {
            try {
                server_end_cb();
            } catch () {
            }
        }
        # the stream does not need the heartbeat message callback any more, and the object that it refers to can hold
        # this stream
        releaseHeartbeatMessageCallback();
    }

    #! Sets the bound of the data held for the client of the stream
    /** The data held for the client is the data queued but not yet written to the socket (HTTP/1.x), or buffered for
        the stream beyond what the client's flow-control window has accepted (HTTP/2 and HTTP/3).  Queueing an event
        that would take it over the bound, when it is not the only data held, drops the client and raises
        \c SSE-CLIENT-OVERFLOW; see @ref httpserverasyncio_sse_buffer.

        @param size the bound in bytes; must be > 0

        @throw SSE-OPTION-ERROR the size is not positive

        @see @ref HttpServerAsyncIo::DefaultSseMaxBufferSize "DefaultSseMaxBufferSize"
    */
    setMaxBufferSize(int size) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        if (size <= 0) {
            throw "SSE-OPTION-ERROR", sprintf("the SSE buffer bound must be > 0; got %d", size);
        }
        applyMaxBufferSize(size);
        AutoLock al(peer_close_mutex);
        max_buffer_size = size;
    }

    #! Returns the bound of the data held for the client of the stream, in bytes
    /** @return the bound set with @ref setMaxBufferSize(), or
        @ref HttpServerAsyncIo::DefaultSseMaxBufferSize "DefaultSseMaxBufferSize" if none was set
    */
    int getMaxBufferSize() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        return max_buffer_size ?? DefaultSseMaxBufferSize;
    }

    #! Returns @ref True if a bound was set with @ref setMaxBufferSize()
    bool hasMaxBufferSize() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        return exists max_buffer_size;
    }

    #! Sets the minimum average rate at which the client must take the data held for it while the data waits for it
    /** On HTTP/2 and HTTP/3, the rate is the connection's: it is measured across all the streams of the connection
        while one of them waits for the client (see
        @ref Qore::Socket::checkHttp2StreamSendRate() "Socket::checkHttp2StreamSendRate()" and
        @ref Qore::Socket::checkQuicStreamSendRate() "Socket::checkQuicStreamSendRate()"), with this precedence (see
        @ref httpserverasyncio_sse_send_rate):
        - a listener rate that is not set or is 0 means that the connection has no rate: the stream's own rate
          applies, so a rate that a handler sets is never disabled by a listener without one
        - when both exist, the connection's rate governs: the listener's rate is a floor, which a lower stream rate
          or a stream rate of 0 does not lower or disable (qore#7280)
        - a stream rate of 0 exempts the stream only on a connection without a rate; the HTTP server sets the
          listener's rate as the floor of every stream (see @ref setSendMinRateFloor())

        The stream waits for its client while data handed to the transport at least one check interval before has not
        been taken by the client's flow control (HTTP/2) or acknowledged by the client (HTTP/3): data in flight for
        less time (such as the round trip of an acknowledgement) does not count, and a stream with nothing to send is
        never below the rate.  While it has data in flight, the stream checks the rate every check interval (the window
        of the connection's rate, or of its own, divided by 16) on a timer of the async I/O controller.  A client found
        below the rate is dropped: a warning with the rate that decided (the connection's) is logged through the
        warning callback (see @ref setWarningCallback()), the stream is reset, and its end is reported as for a client
        dropped for its bound.

        On HTTP/1.x, the rate is the stream's own; see
        @ref HttpServerAsyncIo::HttpSseStreamPollOperation::setSendMinRate()
        "HttpSseStreamPollOperation::setSendMinRate()".

        A floor set with @ref setSendMinRateFloor() (the HTTP server sets the rate of its listener as the floor of
        every stream) is not lowered: a rate that is lower than the floor, or a rate of 0, gives the floor, and only a
        higher rate in a window that is not longer replaces it (qore#7280).

        @param min_rate the minimum rate in bytes per second; 0 set explicitly exempts the stream from the check if it
        has no floor
        @param window the window of the minimum rate; must be positive with a non-zero \a min_rate

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate

        @note the HTTP server sets the minimum rate of its listener as the floor of every stream

        @since HttpServerAsyncIo 1.3
    */
    setSendMinRate(int min_rate, timeout window) {
        if (min_rate) {
            # validates the arguments
            SendRateMonitor rate(min_rate, window);
        }
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        {
            AutoLock al(send_rate_mutex);
            send_min_rate_req = min_rate;
            send_min_rate_req_window_ms = min_rate ? window : 0;
            send_rate_set = True;
        }
        applySendMinRate();
    }

    #! Sets the floor of the minimum rate of the stream, which a rate set with @ref setSendMinRate() does not lower
    /** The HTTP server sets the minimum rate of its listener (the \c stream_send_min_rate and
        \c stream_send_min_rate_window listener options) as the floor of every SSE stream, so that the handler of a
        stream cannot exempt it from the listener's rate or set a lower one (qore#7280).  The floor is only made
        stricter: it takes the higher of the two rates and the shorter of the two windows, so that no call, before or
        after the server's, can lower its rate or lengthen its window.  The rate set with @ref setSendMinRate() is the
        rate of the stream only if it is higher than the floor in a window that is not longer, else the floor is.  A
        call that leaves the rate and window of the stream as they are changes nothing: it does not restart the
        measurement.

        The floor holds for the server's own stream classes (@ref Http2SseStream, @ref Http3SseStream and
        @ref Http1SseConnection); a stream object that a socket handler makes itself, of a class of its own, can
        override how its rate is checked.

        @param min_rate the floor in bytes per second; 0 changes nothing
        @param window the window of the floor; must be positive with a non-zero \a min_rate

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate

        @since HttpServerAsyncIo 1.3
    */
    setSendMinRateFloor(int min_rate, timeout window) {
        if (min_rate) {
            # validates the arguments
            SendRateMonitor rate(min_rate, window);
        }
        {
            # pinned for the block: see @ref httpasyncio_lock_pin
            Mutex srm_pin = send_rate_mutex;
            AutoLock al(send_rate_mutex);
            if (!min_rate) {
                return;
            }
            int window_ms = window;
            if (send_min_rate_floor) {
                # only stricter on each term
                if (min_rate < send_min_rate_floor) {
                    min_rate = send_min_rate_floor;
                }
                if (window_ms > send_min_rate_floor_window_ms) {
                    window_ms = send_min_rate_floor_window_ms;
                }
                if (min_rate == send_min_rate_floor && window_ms == send_min_rate_floor_window_ms) {
                    return;
                }
            }
            send_min_rate_floor = min_rate;
            send_min_rate_floor_window_ms = window_ms;
        }
        applySendMinRate();
    }

    #! Makes the rate that the handler set the rate of the stream if it is stricter than the floor on both terms, else
    #! the floor
    /** A rate replaces the floor only if it is higher in a window that is not longer, so that a handler cannot weaken
        the floor with a long window; a call that leaves the rate and window as they are changes nothing, so that it
        cannot postpone a check (qore#7280)
    */
    private:internal applySendMinRate() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        # True if a wait that the connection counts must end, as the check is disabled
        bool end_wait;
        # the error of the timer of the checks, if any
        *string arm_error;
        {
            AutoLock al(send_rate_mutex);
            int min_rate = send_min_rate_req;
            int window_ms = send_min_rate_req_window_ms;
            if (send_min_rate_floor && (min_rate <= send_min_rate_floor
                    || window_ms > send_min_rate_floor_window_ms)) {
                min_rate = send_min_rate_floor;
                window_ms = send_min_rate_floor_window_ms;
            }
            if (min_rate == send_min_rate && window_ms == send_min_rate_window_ms) {
                return;
            }
            # 0 while the rate is disabled, as the member that keeps it; the arguments were validated when they were
            # set, so this gives the check interval that the connection's measurement uses
            int check_ms = min_rate ? (new SendRateMonitor(min_rate, window_ms)).getCheckInterval() : 0;
            end_wait = !min_rate && send_rate_waiting;
            send_min_rate = min_rate;
            send_min_rate_window_ms = window_ms;
            send_rate_check_ms = check_ms;
            # data handed to the transport before is checked as well
            if (min_rate && send_submitted) {
                arm_error = armSendRateTimerLocked();
            }
        }
        if (end_wait) {
            endSendRateWait();
        }
        if (arm_error) {
            warn(arm_error);
        }
    }

    #! Returns the minimum rate of the stream in bytes per second, or 0 if there is none
    /** The rate set with @ref setSendMinRate() if it is higher than the floor set with @ref setSendMinRateFloor() in
        a window that is not longer, else the floor.  On a connection with a rate of its own (the listener's), the
        connection's rate is the rate that is enforced; this rate sets how often the stream is checked.

        @since HttpServerAsyncIo 1.3
    */
    int getSendMinRate() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        AutoLock al(send_rate_mutex);
        return send_min_rate;
    }

    #! Returns the window of the minimum rate in milliseconds, or 0 if there is no minimum rate
    /** @since HttpServerAsyncIo 1.3
    */
    int getSendMinRateWindow() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        AutoLock al(send_rate_mutex);
        return send_min_rate_window_ms;
    }

    #! Returns @ref True if @ref setSendMinRate() was called, also with a rate of 0
    /** @since HttpServerAsyncIo 1.3
    */
    bool hasSendMinRate() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        AutoLock al(send_rate_mutex);
        return send_rate_set;
    }

    #! Sets the callback that logs a warning when the client of the stream is dropped
    /** @param cb the callback, called with the message; exceptions that it raises are ignored
    */
    setWarningCallback(*code<nothing(string)> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        warning_callback = cb;
    }

    #! Returns @ref True if a warning callback was set with @ref setWarningCallback()
    bool hasWarningCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        return exists warning_callback;
    }

    #! Queues an SSE event for sending
    /** @param event_type the event type (optional)
        @param data the event data
        @param id the event ID (optional)
        @param retry retry interval in ms (optional)

        @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, or the retry value is not a
        non-negative integer; nothing is queued (see @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat")
        @throw SSE-CLIENT-OVERFLOW the event would take the data held for the client over its bound (see
        @ref setMaxBufferSize()); the event is not queued, and the client has been dropped
    */
    abstract queueEvent(*string event_type, string data, *string id, *int retry);

    #! Queues a raw SSE message
    /** @param event hash with optional keys: type, data, id, retry

        @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, or the retry value is not a
        non-negative integer; nothing is queued (see @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat")
        @throw SSE-CLIENT-OVERFLOW the event would take the data held for the client over its bound (see
        @ref setMaxBufferSize()); the event is not queued, and the client has been dropped
    */
    abstract queueRawEvent(hash<auto> event);

    #! Queues a pre-formatted SSE text frame for sending
    /** The string must already be formatted per the SSE spec (e.g., from
        \c ServerSentEventHandler::encodeMessage()).  Used by
        \c ServerSentEventConnection::sendEncoded() to deliver events across
        all HTTP protocol versions through a uniform write path.  It never waits for the client.

        @param data the pre-formatted SSE frame text; it is sent in UTF-8, the encoding of an event stream (see
        @ref SseEventFormat::toUtf8())

        @throw SSE-EVENT-ERROR the frame is not in UTF-8 and cannot be converted to it; nothing is queued, and the
        stream stays open
        @throw SSE-CLIENT-OVERFLOW the frame would take the data held for the client over its bound (see
        @ref setMaxBufferSize()); the frame is not queued, and the client has been dropped
    */
    abstract queueRawString(string data);

    #! Configures the SSE heartbeat for this connection
    /** A heartbeat is a comment-only SSE frame sent automatically when the
        stream has had no outbound traffic for \a interval_ms; this prevents
        proxies and load balancers from dropping idle connections.  Heartbeats
        are enabled by default; pass \a interval_ms = \c 0 to opt out.

        @param interval_ms heartbeat interval in milliseconds; 0 disables the heartbeat
        @param msg raw bytes to send (must already be SSE-framed, e.g. \c ":hb\\n\\n")
    */
    abstract setHeartbeat(int interval_ms, string msg = DefaultSseHeartbeatMsg);

    #! Sets the callback that returns the message of each heartbeat of this connection
    /** When the callback is set, it is called for each heartbeat, when the interval of @ref setHeartbeat() has
        passed with no outbound traffic, and the message it returns is sent instead of the message given to
        @ref setHeartbeat().  The message is sent as the callback returns it (it is not required to be a comment), in
        UTF-8.  A callback that returns an empty message skips that heartbeat, as in release 2.2.1: nothing is sent, and
        no warning is logged.  A callback that raises an exception, or returns a message that cannot be converted to
        UTF-8, does not stop the stream: a warning is logged (see @ref setWarningCallback()) and the message given to
        @ref setHeartbeat() is sent.

        The callback is called on a thread of the handler pool of the server, without any lock of the stream held, so
        that it can use the connection; with HTTP/2 and HTTP/3 the call needs a free place among the handler threads
        of the connection (see @ref httpserverasyncio_connection_threads).  Its message is sent when it returns, also if
        events were sent meanwhile.  Only one call runs at a time for a stream.  A heartbeat waits for its call for half
        of the interval, and one second at most: if the call has not returned then, the message given to
        @ref setHeartbeat() is sent, and again for each heartbeat until the call returns; if no handler thread has taken
        the call, the callback is not called for this heartbeat.  The server calls the callback
        only for a stream that it serves, so not before the handler's setup of the stream has returned.

        The callback is released when the stream ends, whichever side ends it: a callback that refers to the object
        that holds the stream (the usual case: the connection of a handler) forms a reference cycle with the stream, and
        a stream that the server still holds after its end (a multiplexed stream whose client has not closed it yet)
        would keep the cycle, and the object, alive.  A callback that is set after the stream has ended is not kept.

        @param cb the callback; no value removes it, and the message given to @ref setHeartbeat() is used again

        @since %HttpServerAsyncIo 1.0
    */
    setHeartbeatMessageCallback(*code<string()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        # the callback that is replaced is released outside the lock (at the end of the method)
        *code<string()> old;
        AutoLock al(peer_close_mutex);
        if (!heartbeat_cb_released) {
            old = heartbeat_msg_callback;
            heartbeat_msg_callback = cb;
        }
    }

    #! Sets the object that calls the heartbeat message callback on a handler thread; called by the I/O controller
    /** Final, and with an argument that only this module can make, so that no handler can have the callback called on
        another thread
    */
    final setHeartbeatRunner(Priv::SseHeartbeatRunner runner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        if (!heartbeat_cb_released) {
            heartbeat_runner = runner;
        }
    }

    #! Returns the heartbeat message callback, or no value if none is set or the stream has ended
    private:internal *code<string()> getHeartbeatMessageCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        AutoLock al(peer_close_mutex);
        return heartbeat_msg_callback;
    }

    #! Releases the heartbeat message callback, which the stream does not need after its end
    /** The callback is released outside the lock, as releasing it can destroy objects that use the stream.  It is
        called by the end of the stream (see @ref notifyEnded()) and by a transport that closes its stream without
        reporting its end; it is called without any lock of the transport held.
    */
    private releaseHeartbeatMessageCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        *code<string()> cb;
        *Priv::SseHeartbeatRunner runner;
        {
            AutoLock al(peer_close_mutex);
            heartbeat_cb_released = True;
            cb = remove heartbeat_msg_callback;
            runner = remove heartbeat_runner;
        }
        # both are released here, outside the lock (the end of the method)
    }

    #! Has the callback set with @ref setHeartbeatMessageCallback(), if any, make and send the message of a heartbeat
    /** The callback is never called in the calling thread, which all connections of the process share.

        @param fixed the message given to @ref setHeartbeat(), which is sent if the callback fails
        @param interval_ms the heartbeat interval

        @return the number of milliseconds after which the caller calls this method again if no data was sent
        meanwhile: a handler thread sends the message with @ref queueRawString(); or no value if the caller must send
        \a fixed: no callback is set, its last call has not ended, or there is no handler thread for it
    */
    private *int startHeartbeatMessage(binary fixed, int interval_ms) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        *Priv::SseHeartbeatRunner runner;
        *code<nothing(string)> wcb;
        {
            AutoLock al(peer_close_mutex);
            if (!heartbeat_msg_callback || !heartbeat_runner) {
                return;
            }
            runner = heartbeat_runner;
            wcb = warning_callback;
        }
        return runner.start(interval_ms, *code<string()> sub () { return getHeartbeatMessageCallback(); }, wcb, fixed,
            sub (string msg) { queueRawString(msg); });
    }

    #! Returns True if the connection is still open
    abstract bool isOpen();

    #! Returns True if the client disconnected
    abstract bool isDisconnected();

    #! Returns the number of queued events
    abstract int getQueueSize();

    #! Closes the SSE connection
    abstract close();

    #! Aborts the connection immediately
    abstract abort();

    #! Applies the bound of the data held for the client to the transport; called by @ref setMaxBufferSize()
    /** The default implementation does nothing.
    */
    private applyMaxBufferSize(int size) {
    }

    #! Drops the client of a stream whose data would exceed its bound, and raises \c SSE-CLIENT-OVERFLOW
    /** Logs a warning through the warning callback, aborts the stream, and reports its end on the calling thread
        (the peer-close callback, which it claims before the abort, so that a notification that the abort causes on
        another thread does not report it first); used by the multiplexed transports, whose streams learn about their
        end only from an explicit notification.

        @param len the size of the data that could not be queued

        @throw SSE-CLIENT-OVERFLOW always
    */
    private dropOverflowingClient(int len) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        string msg = sprintf("%s SSE stream: queueing %d bytes would take the data held for the client over its "
            "bound of %d bytes; dropping the client", getProtocol(), len, getMaxBufferSize());
        bool first;
        {
            AutoLock al(peer_close_mutex);
            first = !overflow_dropped;
            overflow_dropped = True;
        }
        # concurrent producers can all find the stream over its bound; the drop is logged once
        if (first) {
            warn(msg);
        }
        # the end of the stream is reported here, on the thread that queued the data, and the client has been dropped
        # and deregistered when the exception is raised
        endDroppedClient();
        throw SseClientOverflowErr, msg;
    }

    #! Returns @ref False if the stream or its session is gone from the transport, after an error of a check of its
    #! rate; @ref True otherwise, so that any other error ends the stream (fail closed, qore#7280)
    /** The transport gives -1 for a stream or session that is gone, and an HTTP/2 socket raises \c HTTP2-ERROR when
        its session is no longer active
    */
    private:internal bool isSendStreamLive() {
        try {
            return getSendTakenBytes() >= 0;
        } catch (hash<ExceptionInfo> ex) {
            return ex.err != "HTTP2-ERROR";
        }
    }

    #! Aborts the stream of a dropped client and reports its end on the calling thread
    /** The peer-close callback is claimed before the stream is aborted, so that a notification of the transport, which
        the abort can cause on another thread, finds it claimed
    */
    private:internal endDroppedClient() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        *code<nothing()> cb;
        {
            AutoLock al(peer_close_mutex);
            if (!peer_close_fired) {
                peer_close_fired = True;
                cb = remove peer_close_callback;
            }
        }
        try {
            abort();
        } catch (hash<ExceptionInfo> ex) {
            # the stream has already ended
        }
        if (cb) {
            try {
                cb();
            } catch (hash<ExceptionInfo> ex) {
                # the end of the stream is reported; an exception that the callback raises is logged
                warn(sprintf("%s SSE stream: the peer-close callback of the dropped client raised %s",
                    getProtocol(), log_get_masked_exception_summary(ex)));
            }
        }
    }

    #! Records data handed to the transport, and starts the checks of the minimum send rate if they are not running
    /** Called by the multiplexed transports (HTTP/2 and HTTP/3) after the transport took data for the stream; the
        first check is made one check interval later, so that a client that takes the data at once costs no check

        @param len the size of the data in bytes
    */
    private noteSendSubmitted(int len) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        # the error of the timer of the checks, if any: the data has been handed to the transport, so it is logged,
        # not raised
        *string arm_error;
        {
            AutoLock al(send_rate_mutex);
            # counted also without a minimum rate, so that a rate set later compares the same counts
            send_submitted += len;
            if (send_min_rate) {
                arm_error = armSendRateTimerLocked();
            }
        }
        if (arm_error) {
            warn(arm_error);
        }
    }

    #! Ends the checks of the minimum send rate of the stream; called when the stream is aborted or destroyed
    /** The connection ends the wait of a stream that closes or is reset (see
        @ref Qore::Socket::checkHttp2StreamSendRate() "Socket::checkHttp2StreamSendRate()")
    */
    private stopSendRateChecks() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        AutoLock al(send_rate_mutex);
        send_rate_ended = True;
        ++send_rate_generation;
        if (send_rate_timer_id) {
            try {
                cancelSendRateTimer(send_rate_timer_id);
            } catch (hash<ExceptionInfo> ex) {
            }
            remove send_rate_timer_id;
        }
    }

    #! Returns the payload bytes of the stream that the client has taken so far, or -1 if not known
    /** The multiplexed transports (HTTP/2 and HTTP/3) override it; the default implementation returns -1, which ends
        the checks of the minimum rate
    */
    private int getSendTakenBytes() {
        return -1;
    }

    #! Checks the minimum rate of the stream's connection; returns @ref True if the stream must end for it
    /** The multiplexed transports (HTTP/2 and HTTP/3) override it; the default implementation returns @ref False

        @param waiting @ref True while the stream waits for its client, @ref False once it does not
        @param min_rate the minimum rate of the stream, which applies if the connection has none yet
        @param window_ms the window of the minimum rate in milliseconds
    */
    private bool checkConnectionSendRate(bool waiting, int min_rate, int window_ms) {
        return False;
    }

    #! Returns the minimum rate of the stream's connection in bytes per second, or 0 if it has none
    /** The multiplexed transports (HTTP/2 and HTTP/3) override it; the default implementation returns 0

        @since HttpServerAsyncIo 1.3
    */
    private int getConnectionSendMinRate() {
        return 0;
    }

    #! Returns the check interval of the minimum rate of the stream's connection in milliseconds, or -1 if none
    /** The multiplexed transports (HTTP/2 and HTTP/3) override it; the default implementation returns -1

        @since HttpServerAsyncIo 1.3
    */
    private int getConnectionSendRateCheckInterval() {
        return -1;
    }

    #! Makes one check of the minimum send rate; called on a timer of the async I/O controller
    /** The stream waits for its client while data handed to the transport before the check was armed (at least one
        check interval ago) has not been taken; data handed to it since then is in flight, not waiting.  A stream
        that waits is counted by its connection and checked again after the check interval, as is a stream with data
        in flight; one with nothing in flight is checked again when data is handed to the transport next.  A client
        found below the rate is dropped.
    */
    private checkSendRate() {
        int submitted;
        int mark;
        int min_rate;
        int window_ms;
        bool was_waiting;
        {
            # pinned for the block: see @ref httpasyncio_lock_pin
            Mutex srm_pin = send_rate_mutex;
            AutoLock al(send_rate_mutex);
            if (send_rate_ended || !send_min_rate) {
                return;
            }
            submitted = send_submitted;
            mark = send_rate_mark;
            min_rate = send_min_rate;
            window_ms = send_min_rate_window_ms;
            was_waiting = send_rate_waiting;
        }
        int taken;
        bool waiting;
        bool below;
        # the check interval of the connection's rate, which governs the next check
        int conn_check_ms = -1;
        try {
            taken = getSendTakenBytes();
            if (taken < 0) {
                # the stream or its session is gone: nothing more is measured; the transport reports the end
                stopSendRateChecks();
                return;
            }
            # the stream waits for its client while the client has not taken the data handed to the transport at
            # least one check interval ago (qore#7280)
            waiting = taken < mark;
            # a stream that neither waits nor waited has nothing to check: an idle stream is never charged
            if (waiting || was_waiting) {
                below = checkConnectionSendRate(waiting, min_rate, window_ms);
            }
        } catch (hash<ExceptionInfo> ex) {
            stopSendRateChecks();
            # an error because the stream or its session is gone is reported by the transport; any other error ends
            # the stream, which must not go on without the checks of its rate (fail closed, qore#7280)
            if (isOpen() && isSendStreamLive()) {
                warn(sprintf("%s SSE stream: the check of the minimum send rate failed: %s; dropping the client",
                    getProtocol(), log_get_masked_exception_summary(ex)));
                endDroppedClient();
            }
            return;
        }
        if (below) {
            dropSlowClient(min_rate);
            return;
        }
        if (taken < submitted) {
            try {
                conn_check_ms = getConnectionSendRateCheckInterval();
            } catch (hash<ExceptionInfo> ex) {
                # the session is gone: the next check finds the stream gone
            }
        }
        # the error of the timer of the checks, if any
        *string arm_error;
        # True if the wait that this check reported must end: the check was disabled or ended meanwhile
        bool end_wait;
        {
            # pinned for the block: see @ref httpasyncio_lock_pin
            Mutex srm_pin = send_rate_mutex;
            AutoLock al(send_rate_mutex);
            if (waiting && (send_rate_ended || !send_min_rate)) {
                # setSendMinRate(0) or the end of the checks ran while the connection was told of the wait, and found
                # no wait to end: it is ended here, so that the stream does not stay counted as waiting (qore#7280)
                end_wait = True;
            } else {
                send_rate_waiting = waiting;
                if (conn_check_ms > 0) {
                    send_rate_conn_check_ms = conn_check_ms;
                }
                # data that waits or is in flight is checked again after the check interval
                if (taken < send_submitted) {
                    arm_error = armSendRateTimerLocked();
                }
            }
        }
        if (end_wait) {
            endSendRateWait();
        }
        if (arm_error) {
            warn(arm_error);
        }
    }

    #! Ends a wait of the stream that the connection counts, without a verdict; used when the check is disabled
    private endSendRateWait() {
        try {
            checkConnectionSendRate(False, 0, 0);
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone, which ends the wait
        }
        # pinned for the block: see @ref httpasyncio_lock_pin
        Mutex srm_pin = send_rate_mutex;
        AutoLock al(send_rate_mutex);
        send_rate_waiting = False;
    }

    #! Drops a client that took less than the minimum rate of its connection
    /** The rate in the warning is the connection's, which governs, or the stream's if the connection's is not known

        @param min_rate the minimum rate of the stream
    */
    private dropSlowClient(int min_rate) {
        stopSendRateChecks();
        int rate = min_rate;
        try {
            int conn_rate = getConnectionSendMinRate();
            if (conn_rate > 0) {
                rate = conn_rate;
            }
        } catch (hash<ExceptionInfo> ex) {
            # the stream or its session is gone
        }
        warn(sprintf("%s SSE stream: the client took less than the minimum rate of %d bytes/s on its connection; "
            "dropping the client", getProtocol(), rate));
        endDroppedClient();
    }

    #! Arms the timer of the next check of the minimum send rate, unless one is armed; called with the lock held
    /** The data handed to the transport until now is what the check compares the client's count with
        (\c send_rate_mark): it is at least one check interval old when the check runs

        @return an error to log after the lock is released, if the timer could not be added: the stream then goes on
        without the checks of its rate; never raised, as the data has been handed to the transport when it is called
    */
    private:internal *string armSendRateTimerLocked() {
        if (send_rate_timer_id || send_rate_ended || send_rate_check_ms <= 0) {
            return;
        }
        send_rate_mark = send_submitted;
        # the connection's rate governs, with its check interval, when it has one
        int delay_ms = send_rate_conn_check_ms > 0 ? send_rate_conn_check_ms : send_rate_check_ms;
        try {
            send_rate_timer_id = addSendRateTimer(delay_ms, send_rate_generation);
        } catch (hash<ExceptionInfo> ex) {
            # at the end of the process, the work of the module cleanup cannot add timers after its deadline (see
            # @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()"): the stream goes on without the
            # checks of its rate, as without its heartbeat comments (qore#7027)
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR") {
                return sprintf("%s SSE stream: the check of the minimum send rate could not be scheduled: %s; the "
                    "stream goes on without it", getProtocol(), log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Adds the async I/O controller timer of the next check of the minimum send rate; returns its ID
    /** Called with the lock held; the timer calls \c handleSendRateTimer() with \a generation

        @param delay_ms the delay of the check in milliseconds
        @param generation the generation of the timer

        @since HttpServerAsyncIo 1.3
    */
    private int addSendRateTimer(int delay_ms, int generation) {
        # the static API: no controller wrapper per stream (issue #6836)
        return Qore::AsyncIoController::addTimerDelay(milliseconds(delay_ms),
            AbstractSseConnection::sendRateTimerCallback(\handleSendRateTimer(), generation));
    }

    #! Cancels the async I/O controller timer of a check of the minimum send rate
    /** Called with the lock held; does not wait for a check that is running

        @param timer_id the ID of the timer

        @since HttpServerAsyncIo 1.3
    */
    private cancelSendRateTimer(int timer_id) {
        # the static API: no controller wrapper per stream (issue #6836)
        Qore::AsyncIoController::cancelTimer(timer_id: timer_id);
    }

    #! Calls the weak method reference from outside the stream's object scope
    private static code<nothing()> sendRateTimerCallback(code callback, int generation) {
        return sub () {
            bool entered = False;
            try {
                callback(generation, \entered);
            } catch (hash<ExceptionInfo> ex) {
                # A timer can already be claimed by a worker when it is canceled; exceptions of a running check are
                # preserved
                if (entered || ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        };
    }

    #! Runs a check of the minimum send rate from its timer
    private handleSendRateTimer(int generation, reference<bool> entered) {
        entered = True;
        {
            # pinned for the block: see @ref httpasyncio_lock_pin
            Mutex srm_pin = send_rate_mutex;
            AutoLock al(send_rate_mutex);
            if (send_rate_ended || generation != send_rate_generation) {
                return;
            }
            remove send_rate_timer_id;
        }
        checkSendRate();
    }

    #! Logs a warning through the warning callback, if any
    private warn(string msg) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex pcm_pin = peer_close_mutex;
        *code<nothing(string)> cb;
        {
            AutoLock al(peer_close_mutex);
            cb = warning_callback;
        }
        if (cb) {
            try {
                cb(msg);
            } catch (hash<ExceptionInfo> ex) {
                # logging must not change the outcome
            }
        }
    }
}

#! Stream listener that tears down a multiplexed SSE stream when its peer goes away
/** HTTP/2 and HTTP/3 multiplex many streams onto one transport, so neither a
    socket close nor a failed write reports the death of a single SSE response
    stream: the client can reset just that stream and keep using the connection,
    and a peer that vanishes entirely takes the connection down without the SSE
    stream ever being told.  Under HTTP/1.x the socket *is* the stream, which is
    why @ref HttpSseStreamPollOperation needs none of this.

    An SSE response stream also registers no inbound Queue — the request is
    complete and nothing further arrives from the peer — so it never sees the
    \c NOTHING sentinel that reports teardown to a CONNECT tunnel.  This class
    closes that gap: it registers as a stream listener on the connection's poll
    operation, and on every wakeup asks the transport whether the stream is
    actually dead.  When it is, the stream is deregistered from the poll
    operation (so the listener map stays bounded) and
    @ref AbstractSseConnection::notifyPeerClosed() runs the SSE handler's
    deregistration exactly once.

    @note \c notifyIo() runs on an async I/O controller worker thread, and also inline on the registering handler
    thread:
    @ref HttpServerAsyncIo::Http2PollOperation::registerStreamListener() "Http2PollOperation::registerStreamListener()"
    always calls it once, and
    @ref Qore::Http3ServerPollOperation::registerStreamListener() "Http3ServerPollOperation::registerStreamListener()"
    calls it when something has happened on the stream before.  It never runs on the I/O thread.
*/
public class SseStreamCloseNotifier {
    private {
        #! The SSE stream to tear down
        AbstractSseConnection sse;

        #! Returns True when the transport reports the stream as dead
        code<bool()> closed_check;

        #! Removes this listener from the owning poll operation
        *code<nothing()> deregister;
    }

    #! Creates the notifier
    /** @param sse the SSE stream to tear down when the peer disconnects
        @param closed_check returns @ref True when the transport reports that the
            stream can no longer carry data to the peer
        @param deregister removes this listener from the owning poll operation
    */
    constructor(AbstractSseConnection sse, code<bool()> closed_check,
            *code<nothing()> deregister) {
        self.sse = sse;
        self.closed_check = closed_check;
        self.deregister = deregister;
    }

    #! Called by the poll operation when something happened on the stream, and when the server ended the stream
    /** Ignores wakeups while the stream is still live; an SSE response stream
        never receives inbound data, so the only meaningful event is teardown.

        A stream that the server ended itself (@ref AbstractSseConnection::hasEnded()) is torn down as one that the
        transport reports dead: the transport reports only an end that the peer causes, and the async I/O controller
        calls this method on its handler pool when the server ends the stream (see
        @ref AbstractSseConnection::setServerEndCallback(), qore#8903).
    */
    nothing notifyIo() {
        if (!sse.hasEnded() && !closed_check()) {
            return;
        }
        reportEnd();
    }

    #! Removes the registration of the stream and reports its end: the peer closed it, or the server ended it
    /** Called by @ref notifyIo() when the transport reports the stream dead, and by the stream when the server ended
        it (see @ref AbstractSseConnection::setServerEndCallback()), for which the transport reports nothing.

        The end is reported (see @ref AbstractSseConnection::notifyPeerClosed()), which deregisters the connection of
        the stream, also if the removal of the registration raises an exception, which is then raised to the caller
        (the async I/O controller logs it)
    */
    nothing reportEnd() {
        on_exit sse.notifyPeerClosed();
        if (deregister) {
            deregister();
        }
    }
}

#! HTTP/1.x SSE connection wrapper
/** Wraps HttpSseStreamPollOperation to implement AbstractSseConnection interface.
    This allows existing HTTP/1.x SSE code to work with the unified interface.

*/
public class Http1SseConnection inherits AbstractSseConnection {
    private:internal {
        #! the poll operation of the stream, which holds the connection's socket; internal, so that a subclass (of
        #! any code) cannot take it from an object that gives no poll operation (qore#7376)
        HttpSseStreamPollOperation poll_op;
        #! True if the server keeps the poll operation, which the object then does not give (qore#7376)
        bool server_held;
    }

    #! Creates wrapper around an HTTP/1.x SSE poll operation
    /** @param poll_op the poll operation of the stream
        @param server_held @ref True "True" if the server keeps the poll operation, which holds the connection's
        socket: @ref getPollOperation() then returns no value, so that the code that gets the object (the handler of
        a request that gets the socket of its request, and its event source; see
        @ref HttpServer::AbstractHttpRequestHandler::needsHandlerSocketView()) cannot get the connection's socket
        through it
    */
    constructor(HttpSseStreamPollOperation poll_op, bool server_held = False) {
        self.poll_op = poll_op;
        self.server_held = server_held;
    }

    string getProtocol() {
        return "http1";
    }

    queueEvent(*string event_type, string data, *string id, *int retry) {
        poll_op.queueEvent(event_type, data, id, retry);
    }

    queueRawEvent(hash<auto> event) {
        poll_op.queueRawEvent(event);
    }

    queueRawString(string data) {
        poll_op.queueRawString(data);
    }

    setHeartbeat(int interval_ms, string msg = DefaultSseHeartbeatMsg) {
        poll_op.setHeartbeat(interval_ms, msg);
    }

    setHeartbeatMessageCallback(*code<string()> cb) {
        poll_op.setHeartbeatMessageCallback(cb);
    }

    bool isOpen() {
        return !poll_op.isDisconnected() && poll_op.getState() == HttpSseStreamPollOperation::STATE_STREAMING;
    }

    bool isDisconnected() {
        return poll_op.isDisconnected();
    }

    int getQueueSize() {
        return poll_op.getQueueSize();
    }

    close() {
        poll_op.close();
    }

    abort() {
        poll_op.abort();
    }

    #! Sets the bound of the data queued for the client; see @ref HttpSseStreamPollOperation::setMaxBufferSize()
    setMaxBufferSize(int size) {
        poll_op.setMaxBufferSize(size);
    }

    int getMaxBufferSize() {
        return poll_op.getMaxBufferSize();
    }

    bool hasMaxBufferSize() {
        return poll_op.hasMaxBufferSize();
    }

    setWarningCallback(*code<nothing(string)> cb) {
        poll_op.setWarningCallback(cb);
    }

    bool hasWarningCallback() {
        return poll_op.hasWarningCallback();
    }

    #! Sets the minimum rate of the stream; see @ref HttpSseStreamPollOperation::setSendMinRate()
    /** @since HttpServerAsyncIo 1.3
    */
    setSendMinRate(int min_rate, timeout window) {
        poll_op.setSendMinRate(min_rate, window);
    }

    #! Sets the floor of the minimum rate of the stream; see @ref HttpSseStreamPollOperation::setSendMinRateFloor()
    /** @since HttpServerAsyncIo 1.3
    */
    setSendMinRateFloor(int min_rate, timeout window) {
        poll_op.setSendMinRateFloor(min_rate, window);
    }

    #! Returns the minimum rate of the stream in bytes per second, or 0 if there is none
    /** @since HttpServerAsyncIo 1.3
    */
    int getSendMinRate() {
        return poll_op.getSendMinRate();
    }

    #! Returns the window of the minimum rate in milliseconds, or 0 if there is no minimum rate
    /** @since HttpServerAsyncIo 1.3
    */
    int getSendMinRateWindow() {
        return poll_op.getSendMinRateWindow();
    }

    #! Returns @ref True if a minimum rate was set, also a rate of 0
    /** @since HttpServerAsyncIo 1.3
    */
    bool hasSendMinRate() {
        return poll_op.hasSendMinRate();
    }

    #! Returns the underlying poll operation for direct access if needed
    /** @return the poll operation, or no value if the server keeps it (see the \a server_held argument of
        @ref constructor())
    */
    *HttpSseStreamPollOperation getPollOperation() {
        return server_held ? NOTHING : poll_op;
    }
}

} # namespace HttpServerAsyncIo
