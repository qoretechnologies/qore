# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpSseStreamPollOperation.qc Poll operation for SSE streaming

/* HttpSseStreamPollOperation.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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

#! Poll operation for Server-Sent Events streaming
/** This poll operation manages an SSE (Server-Sent Events) connection by:
    - Waiting for queued events with an EventNotifier
    - Providing a thread-safe queue for sending events
    - Sending queued events when the socket is writable

    SSE connections are persistent and unidirectional (server to client).
    The client receives events in the text/event-stream format.

    With a minimum send rate (see @ref setSendMinRate(); the HTTP server sets the rate of its listener, see
    @ref httpserverasyncio_sse_send_rate), a send that waits for a client that takes the data more slowly ends the
    stream: the client is dropped, as for any other failed send.
*/
public class HttpSseStreamPollOperation inherits HttpConnectionPollOperationBase {
    public {
        #! State constants
        const STATE_STREAMING = "streaming";
        #! Producer signalled end-of-stream; drain queued events, then complete
        /** Set by @ref close().  In this state @ref continuePoll() keeps
            flushing the @ref event_channel and any partially-written
            @ref pending_data; once both are empty, the operation transitions
            to @ref STATE_DISCONNECTED and the controller closes the socket
            from the disconnect handler.  This avoids
            a race in the H1 response-header dispatch path where calling
            @ref abort() before the I/O controller has issued
            @c startPollSendHttpResponse would race ahead and leave the
            controller calling into a closed socket — see
            @ref close() for the full rationale.
        */
        const STATE_DRAINING = "draining";
        const STATE_DISCONNECTED = "disconnected";
        const STATE_ERROR = "error";

    }

    private {
        #! Protects poll-operation state shared by producer threads and controller workers
        Mutex m();

        #! The SSE socket
        Socket sock;

        #! Current state
        string state = STATE_STREAMING;

        #! Channel of events to send
        Channel event_channel(-1);

        #! Notifier signaled when events are queued
        EventNotifier notifier();

        #! The error of the send that ended the stream, if any
        /** A send that fails ends the stream (its state is then @ref STATE_DISCONNECTED) and keeps the error here; it
            is reported in the \c error_info key of @ref getOutput()
        */
        *hash<ExceptionInfo> error_info;

        #! The UTF-8 bytes of the data being written (partial write support)
        /** An event stream is always UTF-8: the data is converted when it is queued (see
            @ref SseEventFormat::toUtf8()), and its bytes are sent as they are, whatever the encoding of the socket
            (which Socket::readHTTPHeader() sets to the encoding of the text of each request that it reads: its
            \c Content-Type charset, or ISO-8859-1, the default of HTTP), so that no conversion can fail in the I/O
            thread (qore#8793)
        */
        *binary pending_data;

        #! Active non-blocking send operation for pending_data
        *AbstractPollOperation send_op;

        #! Heartbeat interval in milliseconds; 0 disables the heartbeat
        int heartbeat_ms = DefaultSseHeartbeatIntervalMs;

        #! The UTF-8 bytes of the heartbeat payload sent when the interval expires with no outbound traffic
        binary heartbeat_msg = binary(DefaultSseHeartbeatMsg);

        #! The callback that returns the message of each heartbeat, set with @ref setHeartbeatMessageCallback()
        *code<string()> heartbeat_msg_callback;

        #! Set when the stream has ended and @ref heartbeat_msg_callback was released, which a later call of
        #! @ref setHeartbeatMessageCallback() does not set again (the callback can refer to the object that holds
        #! this operation, and so keep it alive: see @ref AbstractSseConnection::setHeartbeatMessageCallback())
        bool heartbeat_cb_released = False;

        #! Monotonic-clock microseconds of the last successful send (or construction)
        int last_send_us = clock_get_monotonic_us();

        #! Internal: microseconds added to the monotonic clock when a pass of @ref continuePoll() reads it; always 0
        /** A test of the operation advances it in a pass, so that the clock passes at a chosen point of the pass
            without the test waiting for it; user code must not change it
        */
        int clock_offset_us = 0;

        #! Optional callback retained for API compatibility
        /** SSE queue wakeups are driven by @ref notifier.  This callback is no
            longer needed for normal operation, but the setter remains so older
            callers can keep wiring it without changing behavior.
        */
        *code<nothing()> wake_callback;

        #! Callback run by the HTTP server when this SSE stream is disconnected
        *code<nothing()> close_callback;

        #! Maximum time producer/control threads may wait for the stream state lock
        const StateLockTimeoutMs = 5000;

        #! Protects the accounting of the queued data; never held while waiting for anything
        Mutex qm();

        #! Bytes queued but not yet written to the socket (the event being written counts until it is written)
        int queued_bytes = 0;

        #! The bytes of @ref pending_data counted in @ref queued_bytes (0 for a heartbeat)
        int pending_counted = 0;

        #! The bound of the queued data set with @ref setMaxBufferSize(), if any
        *int max_buffer_size;

        #! The callback that logs a warning when the client is dropped
        *code<nothing(string)> warning_callback;

        #! Set when the client was dropped because its queued data would have exceeded the bound
        bool overflowed = False;

        #! Set when the producer ended the stream with @ref close(): data that is queued later is refused, as on an
        #! HTTP/2 or HTTP/3 stream, so that a source that goes on sending cannot keep the stream open (qore#9937); set
        #! with @ref qm held, so that no data is queued after it; it is never reset, and @ref continuePoll() reads it
        #! without this lock
        bool producer_closed = False;

        #! The measurement of the minimum rate of the stream, if any, unless it is the floor's (qore#7280)
        /** The rate set with @ref setSendMinRate() if it is stricter than the floor, or the floor before the stream's
            first measurement, or a floor made stricter after it; a change of that rate replaces it, so that a lowered
            rate applies at once: it is never the only measurement of the floor that the stream had at its first
            measurement (see @ref send_rate_floor).  A check that allows for the client's progress in steps of its TCP
            receive window (see
            @ref Qore::SendRateMonitor::enableProgressSteps() "SendRateMonitor::enableProgressSteps()")
        */
        *SendRateMonitor send_rate;

        #! The measurement of the floor (the listener's rate), made at the stream's first measurement and never
        #! replaced (qore#7280)
        /** A floor set with @ref setSendMinRateFloor() is measured from the stream's first measurement to its end,
            whatever the rate set with @ref setSendMinRate() is and however often it changes, so that no change of the
            rate gives a client that takes less than the floor a new credit.  It is made at the first measurement with
            the floor of that time, which for a poll operation that the HTTP server makes is the listener's floor or a
            stricter one (see @ref setSendMinRateFloor()); a floor made stricter later is measured by @ref send_rate.
        */
        *SendRateMonitor send_rate_floor;

        #! True once @ref setSendMinRate() was called, also with a rate of 0
        bool send_rate_set = False;

        #! The minimum rate that the handler set with @ref setSendMinRate(), in bytes per second
        int send_min_rate_req = 0;

        #! The window of the minimum rate that the handler set
        timeout send_min_rate_req_window = 0;

        #! The floor of the minimum rate set with @ref setSendMinRateFloor() (the listener's), in bytes per second
        int send_min_rate_floor = 0;

        #! The window of the floor of the minimum rate
        timeout send_min_rate_floor_window = 0;

        #! The payload bytes of the sends that have ended
        int send_bytes_done = 0;

        #! True if the current send has waited for the client
        bool send_waited = False;

        #! The time of the last sample of the client's progress, in milliseconds of the monotonic clock
        int send_rate_sample_ms = 0;

        #! The shortest time between two samples of the client's progress from sends that did not wait, in ms
        /** A send that does not wait is the path of every event: it is sampled only now and then, to learn how much
            the client's buffers hold
        */
        const SendRateSampleMs = 100;
    }

    private:internal {
        #! Calls the heartbeat message callback on a handler thread; set when the HTTP server serves the stream
        *Priv::SseHeartbeatRunner heartbeat_runner;

        #! Set by a pass of continuePoll() that gives a heartbeat to a handler thread: the milliseconds until the next
        #! look
        /** Used by the thread that runs the pass only
        */
        *int next_heartbeat_ms;
    }

    #! Creates the poll operation
    /** @param sock the socket for the SSE connection (response already sent)
    */
    constructor(Socket sock) {
        self.sock = sock;
    }

    #! Configures the SSE heartbeat
    /** The async I/O controller wakes the operation via \c poll_timeout_ms when the
        interval elapses with no outbound traffic; the operation then sends
        \a msg (typically a \c ":hb\\n\\n" comment) to keep proxies and load
        balancers from dropping the idle connection.  Heartbeats are enabled
        by default; call this method with \a interval_ms set to \c 0 to opt out.

        @param interval_ms heartbeat interval in milliseconds; 0 disables the heartbeat
        @param msg raw bytes to send (must already be SSE-framed, e.g. \c ":hb\\n\\n"); sent in UTF-8

        @throw SSE-EVENT-ERROR the message cannot be converted to UTF-8; see @ref SseEventFormat::toUtf8()
    */
    setHeartbeat(int interval_ms, string msg = DefaultSseHeartbeatMsg) {
        binary bytes = SseEventFormat::toUtf8(msg);
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("setHeartbeat");
        on_exit m_pin.unlock();
        heartbeat_ms = interval_ms;
        heartbeat_msg = bytes;
    }

    #! Sets the callback that returns the message of each heartbeat
    /** See @ref AbstractSseConnection::setHeartbeatMessageCallback(), which has the same meaning.  An operation that
        the HTTP server does not serve calls the callback in the thread that calls @ref continuePoll(), outside the
        state lock of the operation.

        @param cb the callback; no value removes it, and the message given to @ref setHeartbeat() is used again
    */
    setHeartbeatMessageCallback(*code<string()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        # the callback that is replaced is released outside the lock
        *code<string()> old;
        {
            lockState("setHeartbeatMessageCallback");
            on_exit m_pin.unlock();
            if (!heartbeat_cb_released) {
                old = heartbeat_msg_callback;
                heartbeat_msg_callback = cb;
            }
        }
    }

    #! Sets the object that calls the heartbeat message callback on a handler thread; called by the I/O controller
    /** Final, and with an argument that only this module can make, so that no handler can have the callback called on
        another thread
    */
    final setHeartbeatRunner(Priv::SseHeartbeatRunner runner) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("setHeartbeatRunner");
        on_exit m_pin.unlock();
        if (!heartbeat_cb_released) {
            heartbeat_runner = runner;
        }
    }

    #! Returns the heartbeat message callback, or no value if none is set or the stream does not take a heartbeat
    private:internal *code<string()> getHeartbeatMessageCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getHeartbeatMessageCallback");
        on_exit m_pin.unlock();
        return state == STATE_STREAMING ? heartbeat_msg_callback : NOTHING;
    }

    #! Sends the message that the heartbeat message callback returned on a handler thread
    private:internal sendHeartbeatMessage(string msg) {
        # a stream that is draining ends when its queue is sent
        if (getState() == STATE_STREAMING) {
            queueIntern(msg);
        }
    }

    #! Sets the wake callback used to notify the I/O controller after queuing data
    /** The HTTP server framework calls this after \c ServerSentEventHandler::setupAsyncSseConnection()
        returns.  Wakeups are now provided by the EventNotifier registered in
        @ref continuePoll(); this method is retained for source compatibility.

        @param cb the wake callback
    */
    setWakeCallback(*code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("setWakeCallback");
        on_exit m_pin.unlock();
        wake_callback = cb;
    }

    #! Sets the callback invoked when the stream has ended
    /** The callback is called exactly once when the stream has ended for any reason: by the async I/O controller, on a
        thread of its handler pool, for a disconnect by the client, the end of a stream that the producer closed, a
        connection error, or the removal of the listener or a stop of the controller (see @ref takeCloseCallback());
        or, for a client dropped because its data would exceed its bound, on the thread that queued the data, before
        \c SSE-CLIENT-OVERFLOW is raised.
    */
    setCloseCallback(*code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("setCloseCallback");
        on_exit m_pin.unlock();
        close_callback = cb;
    }

    #! Returns the callback invoked when the stream is disconnected
    *code<nothing()> getCloseCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getCloseCallback");
        on_exit m_pin.unlock();
        return close_callback;
    }

    #! Returns the callback invoked when the stream has ended and clears it, so that it is called at most once
    /** The async I/O controller takes the callback on every path that ends the stream: a disconnect, a connection
        error, and the removal of the listener or a stop of the controller; a stream whose client is dropped for its
        bound takes it itself, before it ends, and runs it on the thread that queued the data.
    */
    *code<nothing()> takeCloseCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        # the callback that gives the heartbeat message is released as well, outside the lock (at the end of the
        # method): the stream has ended, and the callback can refer to the object that holds this operation
        *code<string()> hb_cb;
        *Priv::SseHeartbeatRunner hb_runner;
        *code<nothing()> rv;
        {
            lockState("takeCloseCallback");
            on_exit m_pin.unlock();
            heartbeat_cb_released = True;
            hb_cb = remove heartbeat_msg_callback;
            hb_runner = remove heartbeat_runner;
            rv = remove close_callback;
        }
        return rv;
    }

    #! Returns the goal of the operation
    string getGoal() {
        return "sse_stream";
    }

    #! Returns the current state
    string getState() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getState");
        on_exit m_pin.unlock();
        return state;
    }

    #! Returns True when the operation is complete (disconnected or error)
    /** @ref STATE_DRAINING is intentionally NOT terminal: the operation is
        still pulling from the event_channel and writing to the socket.
        Returning True here would cause the controller to stop polling us
        before we drain the queued events.
    */
    bool goalReached() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("goalReached");
        on_exit m_pin.unlock();
        return state == STATE_DISCONNECTED || state == STATE_ERROR;
    }

    #! Continues the poll operation
    /** @return poll info for the next poll() call, or NOTHING if complete
    */
    *hash<SocketPollInfo> continuePoll() {
        # the heartbeat message callback of a handler runs user code: it runs here, outside the state lock, so that
        # it can use the connection
        # the clock is read once for the pass: the same time decides that the heartbeat is due, here, and that it is
        # due below, where the message that was generated here is sent; a clock read for each decision let the
        # heartbeat become due between them, and the message of the stream was sent in place of the generated one
        int now_us = clock_get_monotonic_us() + clock_offset_us;
        remove next_heartbeat_ms;
        *binary generated_heartbeat = generateHeartbeatMessage(now_us);

        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        AutoLock al(m);

        # @ref STATE_DRAINING is also live: the producer has signalled
        # end-of-stream but we still need to flush queued events.
        if (state != STATE_STREAMING && state != STATE_DRAINING) {
            return NOTHING;
        }

        # Check if socket is still open
        if (!sock.isOpen()) {
            state = STATE_DISCONNECTED;
            return NOTHING;
        }

        notifier.acknowledge();

        # A client-side close makes the H1 socket readable.  Monitor it as an
        # extra fd while the main wait remains on the EventNotifier, and use a
        # non-blocking idle probe to turn EOF/fatal read-side errors into prompt
        # SSE deregistration instead of waiting for a heartbeat or later write.
        if (checkPeerClosed()) {
            return NOTHING;
        }

        # Send queued data through Socket::startPollSend(), keeping all socket
        # I/O in the async poll state machine.
        while (True) {
            if (pending_data) {
                *hash<SocketPollInfo> info = continueSend();
                # Only a terminal state (a failed or aborted send sets
                # @ref STATE_DISCONNECTED / @ref STATE_ERROR) ends the operation
                # here.  @ref STATE_DRAINING is still live: we must finish this
                # send and then keep draining the @ref event_channel so a frame
                # queued behind the in-flight one (e.g. the SSE "data: [DONE]"
                # terminator) is delivered before close, not abandoned.
                if (state != STATE_STREAMING && state != STATE_DRAINING) {
                    return NOTHING;
                }
                if (info) {
                    # the send waits for the client: checked after the attempt to send, so that a late wakeup is not
                    # charged to a client that has made room (qore#7280)
                    return checkSendWait(info);
                }
                continue;
            }

            auto result = event_channel.tryRecv();
            if (!exists result) {
                break;
            }

            # the UTF-8 bytes of a formatted frame (see queueIntern())
            pending_data = result.value;
            pending_counted = pending_data.size();
        }

        # Graceful end-of-stream: producer signalled close() and we have
        # now flushed the queue and any partial pending_data.  Do not call
        # Socket::close() here: continuePoll() is still in-flight in the
        # async controller, and sync close/cancel would wait for this same
        # worker to return.  The controller closes the socket from
        # handleSseDisconnect() after this result is delivered.
        if (state == STATE_STREAMING && producer_closed) {
            # close() did not get the state lock; no data was queued after it, but some can have been since the check
            # of the queue above: the next pass sends it
            state = STATE_DRAINING;
            notifier.notify();
        } else if (state == STATE_DRAINING) {
            state = STATE_DISCONNECTED;
            return NOTHING;
        }

        # No data to send — send a heartbeat inline if the interval has
        # elapsed, otherwise arm poll_timeout_ms so the controller wakes us
        # when the next heartbeat tick is due.  If no heartbeat is
        # configured, wait for the notifier to signal us from queueEvent()
        # / queueRaw*().
        if (heartbeat_ms > 0) {
            # data sent in this pass was sent after now_us: the time since the last send is then at least not negative,
            # or the next heartbeat would be late by the time that the pass took
            int elapsed_ms = (now_us - last_send_us) / 1000;
            if (elapsed_ms < 0) {
                elapsed_ms = 0;
            }
            if (elapsed_ms >= heartbeat_ms) {
                if (exists generated_heartbeat && generated_heartbeat.empty()) {
                    # an empty message is a heartbeat that is not sent, as in release 2.2.1: the next one is due
                    # after the interval; if a handler thread makes the message, this looks earlier if it has done so
                    int next_ms = min(next_heartbeat_ms ?? heartbeat_ms, heartbeat_ms);
                    last_send_us = now_us - (heartbeat_ms - next_ms) * 1000;
                    return getIdlePollInfo(next_ms);
                }
                pending_data = generated_heartbeat ?? heartbeat_msg;
                *hash<SocketPollInfo> info = continueSend();
                if (state == STATE_DISCONNECTED || state == STATE_ERROR) {
                    return NOTHING;
                }
                if (info) {
                    return checkSendWait(info);
                }
                return getIdlePollInfo(heartbeat_ms);
            }
            return getIdlePollInfo(heartbeat_ms - elapsed_ms);
        }
        return getIdlePollInfo();
    }

    #! Calls the heartbeat message callback if a heartbeat is due now, and returns the message it gives
    /** @param now_us the time of this pass of @ref continuePoll(), from the monotonic clock in microseconds, which
        also decides there whether the heartbeat is due (the time of the last send never decreases, so a heartbeat that
        is due there was due here)

        If the HTTP server serves the stream, the callback is called on a handler thread, which queues its message.

        @return the UTF-8 bytes of the message; an empty binary if the callback gave an empty message (that heartbeat is
        not sent) or a handler thread sends the message; or no value if there is no callback, no heartbeat is due (the
        stream is not streaming, has data to send, or has had traffic within the interval), the callback gave no usable
        message, or no handler thread calls it (the message of @ref setHeartbeat() is sent then)
    */
    private *binary generateHeartbeatMessage(int now_us) {
        # a pass in which no heartbeat is due, the usual one, takes no lock: the members are read as they are and
        # checked again below, with the lock, when a heartbeat seems due
        if (!heartbeat_msg_callback || heartbeat_ms <= 0 || (now_us - last_send_us) / 1000 < heartbeat_ms) {
            return;
        }
        *code<string()> cb;
        *Priv::SseHeartbeatRunner runner;
        binary fixed;
        int interval_ms;
        {
            # pinned for the method: see @ref httpasyncio_lock_pin
            Mutex m_pin = m;
            AutoLock al(m);
            # no heartbeat is sent to a stream that is draining: it ends when its queue is sent
            if (!heartbeat_msg_callback || heartbeat_ms <= 0 || pending_data || state != STATE_STREAMING
                    || (now_us - last_send_us) / 1000 < heartbeat_ms) {
                return;
            }
            cb = heartbeat_msg_callback;
            runner = heartbeat_runner;
            fixed = heartbeat_msg;
            interval_ms = heartbeat_ms;
        }
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        *code<nothing(string)> wcb;
        {
            AutoLock al(qm);
            wcb = warning_callback;
        }
        if (runner) {
            # this thread is shared by all connections of the process
            next_heartbeat_ms = runner.start(interval_ms,
                *code<string()> sub () { return getHeartbeatMessageCallback(); }, wcb, fixed,
                sub (string msg) { sendHeartbeatMessage(msg); });
            return next_heartbeat_ms ? binary() : NOTHING;
        }
        return SseEventFormat::callHeartbeatMessageCallback(cb, wcb);
    }

    #! Continues the active non-blocking send operation
    /** @return poll info when the socket must wait for writability, or NOTHING
        when pending_data was fully sent or the stream was disconnected
    */
    private *hash<SocketPollInfo> continueSend() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        try {
            if (!send_op) {
                # the bytes are sent as they are: the encoding of the socket does not apply (qore#8793)
                send_op = sock.startPollSend(pending_data);
            }

            *hash<SocketPollInfo> info = send_op.continuePoll();
            if (info) {
                return info;
            }
            if (!send_op.goalReached()) {
                state = STATE_DISCONNECTED;
                remove send_op;
                return NOTHING;
            }

            remove send_op;
            send_bytes_done += pending_data.size();
            remove pending_data;
            if (pending_counted) {
                AutoLock al(qm);
                queued_bytes -= pending_counted;
                pending_counted = 0;
            }
            last_send_us = clock_get_monotonic_us();
            # the time until the next send is not time waiting for the client; a wait that used up the client's credit
            # between two checks is decided here, so that no verdict is left for a later send (qore#7280)
            if (send_rate || send_rate_floor) {
                endSendWait();
            }
            return NOTHING;
        } catch (hash<ExceptionInfo> ex) {
            # the stream ends; the reason is kept (see getOutput()), and an error that is not the end of the
            # connection (the client went away) is logged, so that a stream never ends silently (qore#8793)
            error_info = ex;
            state = STATE_DISCONNECTED;
            remove send_op;
            if (!ex.err.startsWith("SOCKET-")) {
                logSendError(ex);
            }
            return NOTHING;
        }
    }

    #! Logs an error that ended the stream through the warning callback, if any
    private logSendError(hash<ExceptionInfo> ex) {
        logWarning(sprintf("http1 SSE stream: sending data failed; the stream is closed: %s",
            log_get_masked_exception_summary(ex)));
    }

    #! Logs a warning through the warning callback, if any
    private logWarning(string msg) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        *code<nothing(string)> cb;
        {
            AutoLock al(qm);
            cb = warning_callback;
        }
        if (cb) {
            try {
                cb(msg);
            } catch (hash<ExceptionInfo> ex1) {
                # logging must not change the outcome
            }
        }
    }

    #! Sets the minimum average rate at which the client must take the data while a send waits for it
    /** Only the time that a send waits for the client counts, and only the bytes that the client takes in that time
        (the bytes that it acknowledges, see @ref Qore::Socket::getUnacknowledgedSendBytes()
        "Socket::getUnacknowledgedSendBytes()"): a stream with nothing to send is never below the rate.  The
        measurement is kept across the sends of the stream, so that a client cannot start it again with each event.
        A sender sees a slow reader's progress only in steps of its TCP receive window, so the rate is a credit (see
        @ref Qore::SendRateMonitor::enableProgressSteps() "SendRateMonitor::enableProgressSteps()"): each byte that the
        client takes buys the time that it takes at the minimum rate, and waiting uses it up; the credit holds at
        least one window.  A client that runs out of credit while a send waits for it is dropped: the stream ends
        with a \c SOCKET-TIMEOUT error (see the \c error_info key of @ref getOutput()), and a warning is logged
        through the warning callback (see @ref setWarningCallback()).

        A floor set with @ref setSendMinRateFloor() (the HTTP server sets the rate of its listener as the floor of
        every stream) is not lowered: a rate that is lower than the floor, or a rate of 0, gives the floor, and only a
        higher rate in a window that is not longer replaces it (qore#7280).

        A change of the rate does not give a client that takes less than the floor that the stream had at its first
        measurement a new credit: that floor is measured on its own from then to the end of the stream, and a change
        of the rate replaces only the measurement of a stricter rate (also of a floor made stricter later), so a rate
        that is lowered applies at once.

        @param min_rate the minimum rate in bytes per second; 0 disables the check if the stream has no floor
        @param window the window of the minimum rate; must be positive with a non-zero \a min_rate

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate

        @note the HTTP server sets the minimum rate of its listener (the \c stream_send_min_rate and
        \c stream_send_min_rate_window listener options) as the floor of every stream

        @since HttpServerAsyncIo 1.3
    */
    setSendMinRate(int min_rate, timeout window) {
        if (min_rate) {
            # validates the arguments
            SendRateMonitor rate(min_rate, window);
        }
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("setSendMinRate");
        on_exit m_pin.unlock();
        send_min_rate_req = min_rate;
        send_min_rate_req_window = min_rate ? window : 0;
        send_rate_set = True;
        applySendMinRateLocked();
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

        The floor that the stream has at its first measurement is measured to its end.  For a handler that a sandbox
        restricts, or one that serves a request of sandboxed code, the HTTP server makes the poll operation itself and
        sets the listener's floor before the stream can send, so that a floor set by the handler before the server's
        only makes it stricter.  A handler that makes its own poll operation is trusted code: it can set a weaker
        floor and start the stream's first measurement with it before the server sets the listener's (as it can bound
        or end its stream in any other way).

        @param min_rate the floor in bytes per second; 0 changes nothing
        @param window the window of the floor; must be positive with a non-zero \a min_rate

        @throw SEND-RATE-ERROR \a min_rate is negative, or \a window is not positive with a non-zero \a min_rate

        @since HttpServerAsyncIo 1.3
    */
    final setSendMinRateFloor(int min_rate, timeout window) {
        if (min_rate) {
            # validates the arguments
            SendRateMonitor rate(min_rate, window);
        }
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("setSendMinRateFloor");
        on_exit m_pin.unlock();
        if (!min_rate) {
            return;
        }
        if (send_min_rate_floor) {
            # only stricter on each term
            if (min_rate < send_min_rate_floor) {
                min_rate = send_min_rate_floor;
            }
            if (window > send_min_rate_floor_window) {
                window = send_min_rate_floor_window;
            }
            if (min_rate == send_min_rate_floor && window == send_min_rate_floor_window) {
                return;
            }
        }
        send_min_rate_floor = min_rate;
        send_min_rate_floor_window = window;
        applySendMinRateLocked();
    }

    #! Makes the rate that the handler set the rate of the stream if it is stricter than the floor on both terms, else
    #! the floor; called with the state lock held
    /** A rate replaces the floor only if it is higher in a window that is not longer, so that a handler cannot weaken
        the floor with a long window.  Once the floor's own measurement runs (@ref send_rate_floor), @ref send_rate
        measures only a rate that is stricter than the floor that it measures; a call that leaves the rate and window
        as they are keeps that measurement, and a call that changes them replaces it, which leaves the floor's
        measurement as it is, so that no sequence of changes of the rate gives a client that takes less than the
        floor a new credit (qore#7280)
    */
    private:internal applySendMinRateLocked() {
        int min_rate = send_min_rate_req;
        int window = send_min_rate_req_window;
        if (send_min_rate_floor && (min_rate <= send_min_rate_floor || window > send_min_rate_floor_window)) {
            min_rate = send_min_rate_floor;
            window = send_min_rate_floor_window;
        }
        if (send_rate_floor && min_rate == send_rate_floor.getMinRate() && window == send_rate_floor.getWindow()) {
            # the floor's measurement measures it
            remove send_rate;
            return;
        }
        if (min_rate == (send_rate ? send_rate.getMinRate() : 0)
                && (!min_rate || window == send_rate.getWindow())) {
            return;
        }
        # no rate disables the check if there is no floor
        send_rate = min_rate ? newSendRateMonitor(min_rate, window) : NOTHING;
    }

    #! Returns a new measurement of the minimum rate of the stream; the arguments were validated when they were set
    private:internal SendRateMonitor newSendRateMonitor(int min_rate, timeout window) {
        SendRateMonitor rate(min_rate, window);
        # TCP shows a slow reader's progress only in steps of its receive window; the operation wakes at least every
        # check interval while a send waits, so a longer time between two checks is its own delay
        rate.enableProgressSteps();
        rate.setMaxWaitCharge(2 * rate.getCheckInterval());
        return rate;
    }

    #! Makes the floor's own measurement at the stream's first measurement, if the stream has a floor; called with
    #! the state lock held
    /** For a poll operation that the HTTP server makes, the server sets the listener's rate as the floor before it
        hands the operation to the async I/O controller, which alone measures it, so a floor set before the server's,
        which the server's makes stricter, is never the one measured; a handler that makes its own poll operation can
        start its first measurement itself (see @ref setSendMinRateFloor()) (qore#7280)
    */
    private:internal startFloorMeasurementLocked() {
        if (send_min_rate_floor && !send_rate_floor) {
            send_rate_floor = newSendRateMonitor(send_min_rate_floor, send_min_rate_floor_window);
            # the stream's measurement so far, of the same floor before any measurement, is no longer needed
            applySendMinRateLocked();
        }
    }

    #! Updates a measurement of the stream, if set, and ends the stream if the client is below its rate; called with
    #! the state lock held
    /** @return True if the client was below the rate, which ended the stream
    */
    private:internal bool belowRateLocked(*SendRateMonitor rate, int progress, bool waiting, int now) {
        if (rate && rate.update(progress, waiting, now)) {
            endBelowRate(rate.getMinRate());
            return True;
        }
        return False;
    }

    #! Returns the minimum rate of the stream in bytes per second, or 0 if there is none
    /** The higher of the rate set with @ref setSendMinRate() and the floor set with @ref setSendMinRateFloor()

        @since HttpServerAsyncIo 1.3
    */
    int getSendMinRate() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getSendMinRate");
        on_exit m_pin.unlock();
        *SendRateMonitor rate = send_rate ?? send_rate_floor;
        return rate ? rate.getMinRate() : 0;
    }

    #! Returns the window of the minimum rate in milliseconds, or 0 if there is no minimum rate
    /** @since HttpServerAsyncIo 1.3
    */
    int getSendMinRateWindow() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getSendMinRateWindow");
        on_exit m_pin.unlock();
        *SendRateMonitor rate = send_rate ?? send_rate_floor;
        return rate ? rate.getWindow() : 0;
    }

    #! Returns @ref True if @ref setSendMinRate() was called, also with a rate of 0
    /** @since HttpServerAsyncIo 1.3
    */
    bool hasSendMinRate() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("hasSendMinRate");
        on_exit m_pin.unlock();
        return send_rate_set;
    }

    #! Checks a send that waits for the client against the minimum rate; called with the state lock held
    /** @param info the poll info of the send's wait for the socket

        @return the poll info to wait with, which wakes the operation at least every check interval of the rate so
        that a client that does not read at all is found, or no value if the client was found below the rate, which
        ended the stream
    */
    private *hash<SocketPollInfo> checkSendWait(hash<SocketPollInfo> info) {
        if (!send_rate && !send_rate_floor) {
            return info;
        }
        send_waited = True;
        int now = getSendRateNowMs();
        send_rate_sample_ms = now;
        startFloorMeasurementLocked();
        # the progress is read once, for both measurements; the stream's own measurement, when set beside the floor's,
        # has the higher rate and the shorter window (see applySendMinRateLocked()), so it is checked first and gives
        # its rate for a client that is below both in the same check
        int progress = getSendProgress();
        if (belowRateLocked(send_rate, progress, True, now) || belowRateLocked(send_rate_floor, progress, True, now)) {
            return NOTHING;
        }
        # the shortest check interval of the measurements; at least one is set
        int check_ms = (send_rate_floor ?? send_rate).getCheckInterval();
        if (send_rate && send_rate.getCheckInterval() < check_ms) {
            check_ms = send_rate.getCheckInterval();
        }
        # a timeout of 0 or less continues the operation at once, and is kept
        if (!exists info.poll_timeout_ms || info.poll_timeout_ms > check_ms) {
            info.poll_timeout_ms = check_ms;
        }
        return info;
    }

    #! Records the end of a send for the minimum rate; called with the state lock held, with a minimum rate set
    private endSendWait() {
        int now = getSendRateNowMs();
        bool waited = send_waited;
        send_waited = False;
        # a send that did not wait is sampled only now and then
        if (!waited && (now - send_rate_sample_ms) < SendRateSampleMs) {
            return;
        }
        send_rate_sample_ms = now;
        startFloorMeasurementLocked();
        # the progress is read once, for both measurements; the stricter one first (as in checkSendWait())
        int progress = getSendProgress();
        if (!belowRateLocked(send_rate, progress, False, now)) {
            belowRateLocked(send_rate_floor, progress, False, now);
        }
    }

    #! Ends the stream of a client that took less than the minimum rate; called with the state lock held
    /** @param min_rate the minimum rate that the client did not reach
    */
    private endBelowRate(int min_rate) {
        string msg = sprintf("the client took less than the minimum rate of %d bytes/s", min_rate);
        try {
            throw "SOCKET-TIMEOUT", msg;
        } catch (hash<ExceptionInfo> ex) {
            error_info = ex;
        }
        state = STATE_DISCONNECTED;
        # the send is abandoned: the controller closes the connection when the operation ends
        remove send_op;
        logWarning(sprintf("http1 SSE stream: %s; dropping the client", msg));
    }

    #! Returns the payload bytes that the client has acknowledged so far, as far as the system tells
    /** The bytes written by the sends of the stream, less those in the socket's send buffer that the client has not
        acknowledged
    */
    private int getSendProgress() {
        int written = send_bytes_done;
        if (send_op instanceof SocketPollOperation) {
            int op_sent = cast<SocketPollOperation>(send_op).getBytesSent();
            if (op_sent > 0) {
                written += op_sent;
            }
        }
        int rv = written - sock.getUnacknowledgedSendBytes();
        return rv > 0 ? rv : 0;
    }

    #! Returns the time of the monotonic clock in milliseconds, for the minimum rate
    private int getSendRateNowMs() {
        return clock_get_monotonic_us() / 1000;
    }

    #! Queues an SSE event for sending
    /** @param event_type the event type (optional)
        @param data the event data
        @param id the event ID (optional)
        @param retry retry interval in ms (optional)

        @throw SSE-EVENT-ERROR the event cannot be written; see @ref queueRawEvent()
        @throw SSE-CLIENT-OVERFLOW the event would take the queued data over its bound; see @ref queueRawString()
        @throw SSE-CLOSED the stream was ended with @ref close(), or the client was dropped because its queued data
        would have exceeded the bound
    */
    queueEvent(*string event_type, string data, *string id, *int retry) {
        queueRawEvent({
            "type": event_type,
            "data": data,
            "id": id,
            "retry": retry,
        });
    }

    #! Queues a raw SSE message
    /** The event is formatted when it is queued, so that an event that cannot be written raises an exception in the
        caller instead of failing in the I/O thread.

        @param event hash with optional keys: type, data, id, retry

        @throw SSE-EVENT-ERROR the event type or ID contains a NUL, CR or LF character, the retry value is not a
        non-negative integer, or the event cannot be converted to UTF-8; see
        @ref HttpServerAsyncIo::SseEventFormat "SseEventFormat"
        @throw SSE-CLIENT-OVERFLOW the event would take the queued data over its bound; see @ref queueRawString()
        @throw SSE-CLOSED the stream was ended with @ref close(), or the client was dropped because its queued data
        would have exceeded the bound
    */
    queueRawEvent(hash<auto> event) {
        queueIntern(formatSseEvent(event));
    }

    #! Queues a pre-formatted SSE string for sending
    /** Never waits for the client.  The data queued but not yet written to the socket is bounded (see
        @ref setMaxBufferSize()); data that would take it over the bound, when it is not the only data queued, drops
        the client: a warning is logged through the warning callback, the connection is closed, the end of the
        stream is reported through the close callback, and \c SSE-CLIENT-OVERFLOW is raised.

        @param data already-formatted SSE text (e.g., from ServerSentEventHandler::encodeMessage()); it is sent in
        UTF-8, the encoding of an event stream, whatever the encoding of the socket

        @throw SSE-EVENT-ERROR the data cannot be converted to UTF-8; it is not queued, and the stream stays open (see
        @ref SseEventFormat::toUtf8())
        @throw SSE-CLIENT-OVERFLOW the data would take the queued data over its bound; it is not queued, and the
        client has been dropped
        @throw SSE-CLOSED the stream was ended with @ref close(), or the client was dropped because its queued data
        would have exceeded the bound
    */
    queueRawString(string data) {
        queueIntern(data);
    }

    #! Sets the bound of the data queued for the client but not yet written to the socket
    /** @param size the bound in bytes; must be > 0

        @throw SSE-OPTION-ERROR the size is not positive

        @see @ref HttpServerAsyncIo::DefaultSseMaxBufferSize "DefaultSseMaxBufferSize"
    */
    setMaxBufferSize(int size) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        if (size <= 0) {
            throw "SSE-OPTION-ERROR", sprintf("the SSE buffer bound must be > 0; got %d", size);
        }
        AutoLock al(qm);
        max_buffer_size = size;
    }

    #! Returns the bound of the data queued for the client, in bytes
    /** @return the bound set with @ref setMaxBufferSize(), or
        @ref HttpServerAsyncIo::DefaultSseMaxBufferSize "DefaultSseMaxBufferSize" if none was set
    */
    int getMaxBufferSize() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        AutoLock al(qm);
        return max_buffer_size ?? DefaultSseMaxBufferSize;
    }

    #! Returns @ref True if a bound was set with @ref setMaxBufferSize()
    bool hasMaxBufferSize() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        AutoLock al(qm);
        return exists max_buffer_size;
    }

    #! Returns the number of bytes queued for the client but not yet written to the socket
    int getQueuedBytes() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        AutoLock al(qm);
        return queued_bytes;
    }

    #! Sets the callback that logs a warning when the client is dropped
    /** @param cb the callback, called with the message; exceptions that it raises are ignored
    */
    setWarningCallback(*code<nothing(string)> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        AutoLock al(qm);
        warning_callback = cb;
    }

    #! Returns @ref True if a warning callback was set with @ref setWarningCallback()
    bool hasWarningCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex qm_pin = qm;
        AutoLock al(qm);
        return exists warning_callback;
    }

    #! Queues data unless it would take the queued data over the bound, in which case the client is dropped
    private queueIntern(string str) {
        # the bytes of the frame in UTF-8, which are queued and sent as they are (qore#8793); a UTF-8 string, the usual
        # case, is not given to SseEventFormat::toUtf8(), whose call costs more than the copy
        binary data = str.encoding() == "UTF-8" ? binary(str) : SseEventFormat::toUtf8(str);
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        Mutex qm_pin = qm;
        int len = data.size();
        *code<nothing(string)> cb;
        int limit;
        {
            AutoLock al(qm);
            if (overflowed) {
                throw "SSE-CLOSED", "SSE stream is closed: the client was dropped when its queued data would have "
                    "exceeded the bound";
            }
            if (producer_closed) {
                throw "SSE-CLOSED", "SSE stream is closed";
            }
            limit = max_buffer_size ?? DefaultSseMaxBufferSize;
            if (!queued_bytes || (queued_bytes + len) <= limit) {
                queued_bytes += len;
                event_channel.send(data);
                notifier.notify();
                return;
            }
            overflowed = True;
            cb = warning_callback;
        }
        # a stream that has already ended (the client went away, or it was aborted) is not dropped for its bound: it
        # is closed; a stream that another thread ends now (see close()) still has a client, which is dropped
        bool ended;
        try {
            string st = getState();
            ended = st == STATE_DISCONNECTED || st == STATE_ERROR;
        } catch (hash<ExceptionInfo> ex) {
            # the state lock could not be taken: the stream is dropped below
        }
        if (ended) {
            throw "SSE-CLOSED", "SSE stream is closed";
        }
        string msg = sprintf("http1 SSE stream: queueing %d bytes would take the data queued for the client over its "
            "bound of %d bytes; dropping the client", len, limit);
        if (cb) {
            try {
                cb(msg);
            } catch (hash<ExceptionInfo> ex) {
                # logging must not change the outcome
            }
        }
        # the end of the stream is reported here, on the thread that queued the data, before the stream is aborted: the
        # callback is taken first, so that the controller, which ends the operation once the socket is closed, finds
        # none, and the client has been dropped and deregistered when the exception is raised (a callback run by the
        # controller could still be running then)
        *code<nothing()> end_cb;
        # released at the end of the method, outside the lock, as in abort()
        *code<string()> hb_cb;
        *Priv::SseHeartbeatRunner hb_runner;
        try {
            # the callback is taken and the stream ended in one locked section (as abort() does)
            lockState("queueIntern");
            on_exit m_pin.unlock();
            end_cb = remove close_callback;
            heartbeat_cb_released = True;
            hb_cb = remove heartbeat_msg_callback;
            hb_runner = remove heartbeat_runner;
            state = STATE_DISCONNECTED;
            notifier.notify();
        } catch (hash<ExceptionInfo> ex) {
            # the state lock could not be taken: the controller reports the end
        }
        # the socket is closed even if the state lock could not be taken, so that the client is dropped in any case
        try {
            sock.close();
        } catch () {
        }
        if (end_cb) {
            try {
                end_cb();
            } catch (hash<ExceptionInfo> ex) {
                # the end of the stream is reported; the exception raised is the overflow, and this one is logged
                if (cb) {
                    try {
                        cb(sprintf("http1 SSE stream: the close callback of the dropped client raised %s",
                            log_get_masked_exception_summary(ex)));
                    } catch () {
                    }
                }
            }
        }
        throw SseClientOverflowErr, msg;
    }

    private hash<SocketPollInfo> getIdlePollInfo(*int poll_timeout_ms) {
        hash<SocketPollInfo> rv = <SocketPollInfo>{
            "events": SOCK_POLLIN,
            "socket": notifier,
            "extra_fds": (
                <ExtraPollFdInfo>{
                    "pollable": sock,
                    "events": SOCK_POLLIN,
                },
            ),
        };
        if (exists poll_timeout_ms) {
            rv.poll_timeout_ms = poll_timeout_ms;
        }
        return rv;
    }

    private bool checkPeerClosed() {
        try {
            if (sock.checkIdleDataForAsyncPoll() != 0) {
                state = STATE_DISCONNECTED;
                return True;
            }
        } catch (hash<ExceptionInfo> ex) {
            state = STATE_DISCONNECTED;
            return True;
        }
        return False;
    }

    #! Formats an SSE event according to the spec
    private string formatSseEvent(hash<auto> event) {
        return SseEventFormat::formatEvent(event);
    }

    #! Returns the socket
    Socket getSocket() {
        return sock;
    }

    #! Returns the output of the operation
    auto getOutput() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getOutput");
        on_exit m_pin.unlock();
        return {
            "sock": sock,
            "state": state,
            "disconnected": state == STATE_DISCONNECTED,
            "error": state == STATE_ERROR,
            "error_info": error_info,
        };
    }

    #! Returns True if the client disconnected
    bool isDisconnected() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("isDisconnected");
        on_exit m_pin.unlock();
        return state == STATE_DISCONNECTED;
    }

    #! Returns the number of queued events
    int getQueueSize() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        lockState("getQueueSize");
        on_exit m_pin.unlock();
        return event_channel.size();
    }

    #! Initiates a graceful end-of-stream: drain queued events, then finish
    /** Use this when the SSE producer has finished emitting events and
        wants the stream to end cleanly.  Sets @ref state to
        @ref STATE_DRAINING and notifies @ref continuePoll(); the next
        poll cycle flushes any queued or partially-written data and
        only then finishes the poll operation so the controller can close the
        socket after the in-flight poll worker has returned.

        Why a separate method from @ref abort(): the H1 SSE handoff
        spawns a producer thread (see
        @c WebAppHandler::startSseDrainer in qorus) that begins pulling
        chunks immediately after @c setupAsyncSseConnection() returns —
        before the I/O controller has issued
        @c startPollSendHttpResponse() to write the response headers.
        For fast producers (qonsole's slash-form @c /list, for example),
        the producer can drain its queue and signal end-of-stream
        before the controller has even started the response.  Using
        @ref abort() in that path immediately closes the socket and
        the controller sees @c SOCKET-NOT-OPEN when it tries to write
        the headers.  @ref close() defers the socket close until
        @ref continuePoll() runs (which it cannot until the response
        headers are out and the SSE state machine is installed),
        eliminating that race.

        Events that are queued after the call are refused with \c SSE-CLOSED (qore#9937).  The call never waits for
        a thread that works on the stream; the stream ends when that thread goes on.

        Idempotent against itself; @ref abort() called after
        @ref close() still wins (transitions to @ref STATE_DISCONNECTED
        and closes the socket immediately for error paths).

        @since %Qore 3.0
    */
    close() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        Mutex qm_pin = qm;
        # before the state changes: data that was queued is still sent, and no more is taken
        {
            AutoLock al(qm);
            producer_closed = True;
        }
        # the state lock is not waited for: a stop of the server ends its streams one after another, and a thread of the
        # controller can hold the lock of each one.  The next pass of continuePoll() then ends the stream
        if (m_pin.trylock()) {
            notifier.notify();
            return;
        }
        on_exit m_pin.unlock();
        if (state == STATE_STREAMING) {
            state = STATE_DRAINING;
            notifier.notify();
        }
    }

    #! Aborts the operation and closes the connection
    abort() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex m_pin = m;
        # released outside the lock (at the end of the method), as in takeCloseCallback()
        *code<string()> hb_cb;
        *Priv::SseHeartbeatRunner hb_runner;
        {
            lockState("abort");
            on_exit m_pin.unlock();
            state = STATE_DISCONNECTED;
            heartbeat_cb_released = True;
            hb_cb = remove heartbeat_msg_callback;
            hb_runner = remove heartbeat_runner;
            notifier.notify();
        }
        try {
            sock.close();
        } catch () {
            # Ignore close errors
        }
    }

    #! Takes the state lock; the caller pins it and releases it through its pin (see @ref httpasyncio_lock_pin)
    private lockState(string caller) {
        if (m.lock(StateLockTimeoutMs)) {
            throw "SSE-STREAM-LOCK-TIMEOUT", sprintf(
                "timed out after %d ms waiting for SSE stream state lock in %s(); "
                "the async I/O controller worker may be blocked in continuePoll()",
                StateLockTimeoutMs, caller);
        }
    }
}

} # namespace HttpServerAsyncIo
