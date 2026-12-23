# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SseObservable.qc SSE Observable using I/O-thread event parsing

/** SseObservable.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Main namespace for the HttpClientStreamingIo module
public namespace HttpClientStreamingIo {

#! SSE Observable using I/O-thread event parsing via SseAction
/** This class provides a push-based SSE event stream using the Observer pattern.
    SSE events are parsed on the I/O thread (via C++ SseAction) and delivered to
    observers as parsed SseMessageInfo hashes — zero thread hops for parsing.

    The EventNotifier is polled by the AsyncIoController; when it fires, the
    Queue populated by the I/O thread is drained without blocking and observers
    are notified.

    @par Example: Observing SSE events
    @code{.py}
%requires HttpClientIo
%requires HttpClientStreamingIo

HttpClientIo::HttpClientConnectionManager mgr();
SseObservable obs(mgr, "https://api.example.com", "GET", "/events");
obs.registerObserver(sub (string event_type, auto data) {
    if (event_type == EVENT_SSE_DATA) {
        printf("SSE event: %y\n", data);
    }
});
obs.observersReady();
# ... events delivered via observer callbacks ...
obs.stopEvents();
    @endcode

    @par Example: POST with JSON body
    @code{.py}
SseObservable obs(mgr, "https://api.example.com", "POST", "/stream",
    {"Content-Type": "application/json"},
    make_json({"prompt": "Hello"}),
    {"serialization": "json"});
obs.registerObserver(my_observer);
obs.observersReady();
    @endcode

    @par Object lifetime
    The notifier poll operation submitted to the async I/O controller holds only
    weak call references to this object, so the controller does not extend the
    object's lifetime: dropping the last reference tears the object down while
    the I/O thread may still be running the stream, and the stream is then closed
    from the I/O thread when it notices that the observable is gone.  That is safe
    (see @ref sse_lock_pin), but the teardown point is not under the caller's
    control; call @ref HttpClientStreamingIo::SseObservable::stopEvents() "stopEvents()"
    when the stream is no longer needed so the stream is cancelled and the poll
    operation completes deterministically first.
*/

namespace Priv {

class SseNotifierPollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        EventNotifier notifier;
        code<bool()> drain;
        code<nothing()> done;
        bool complete = False;
        #! If > 0, arms poll_timeout_ms so continuePoll is called even when
        #! no notifier wakeup arrives — lets drainNotifierEvents() detect
        #! dead streams via its idle-timeout check.
        int idle_timeout_ms = 0;
    }

    constructor(EventNotifier notifier, code<bool()> drain, code<nothing()> done,
            int idle_timeout_ms = 0) {
        self.notifier = notifier;
        self.drain = drain;
        self.done = done;
        self.idle_timeout_ms = idle_timeout_ms;
    }

    string getGoal() {
        return "sse-events";
    }

    string getState() {
        return complete ? "complete" : "waiting";
    }

    bool goalReached() {
        return complete;
    }

    *hash<SocketPollInfo> continuePoll() {
        if (complete) {
            return NOTHING;
        }

        try {
            notifier.acknowledge();
            if (drain()) {
                complete = True;
                done();
                return NOTHING;
            }
        } catch (hash<ExceptionInfo> ex) {
            complete = True;
            done();
            rethrow;
        }

        hash<SocketPollInfo> rv = <SocketPollInfo>{
            "socket": notifier,
            "events": SOCK_POLLIN,
        };
        if (idle_timeout_ms > 0) {
            # Divide the idle window so drain() fires halfway through — gives
            # drainNotifierEvents() a chance to detect the boundary without
            # arming on the exact expiry and racing with an in-flight event.
            # Clamp to 1ms minimum: idle_timeout_ms == 1 would round to 0 and
            # omit poll_timeout_ms entirely, suppressing the periodic tick
            # that detects dead streams.
            int half = idle_timeout_ms / 2;
            rv.poll_timeout_ms = half > 0 ? half : 1;
        }
        return rv;
    }

    abort() {
        if (!complete) {
            complete = True;
            done();
        }
    }

    onComplete(hash<SocketPollResultInfo> result) {
        if (!complete) {
            complete = True;
            done();
        }
    }
}

} # namespace Priv

public class SseObservable inherits DataProvider::DelayedObservable {
    private:internal {
        #! The maximum number of queued events delivered in one run of the async I/O controller thread
        /** A stream that queues events faster than its observers handle them then lets the thread serve its other
            operations between the runs, instead of keeping it until the stream ends
        */
        const MaxEventsPerDrain = 64;
    }

    private {
        #! Connection manager
        HttpClientIo::HttpClientConnectionManager mgr;

        #! SSE endpoint URL
        string url;

        #! HTTP method
        string method;

        #! Request path
        string path;

        #! Request headers
        *hash<auto> headers;

        #! Request body
        *data body;

        #! Options
        hash<auto> opts;

        #! Data serialization: "json" or "none"
        string serialization = "none";

        #! Idle-timeout deadline; if no SSE traffic (events or heartbeat comments)
        #! arrives within this window, the stream is treated as dead and closed.
        #! Set \c 0 to disable idle-timeout detection.
        timeout idle_timeout_ms = 45s;

        #! If \c True, comment-only SSE messages (e.g. \c ":hb\\n\\n") are delivered to
        #! observers via @ref EVENT_SSE_HEARTBEAT; if \c False, they are silently
        #! consumed but still reset the idle-timeout deadline.
        bool emit_heartbeat = True;

        #! Epoch microseconds of the last SSE message received (data or heartbeat)
        int last_event_us = 0;

        #! Stop flag
        bool stop = False;

        #! Mutex for thread safety
        /** @anchor sse_lock_pin
            Every method that locks this mutex pins it in a local first:
            @code
            Mutex m_pin = m;
            @endcode

            @ref startNotifierPoll() hands \c \\drainNotifierEvents() and
            \c \\notifierDone() to the async I/O controller, and a method call
            reference created inside a method holds only a @b weak reference to
            the object — so the controller does @b not keep this object alive.
            When the last strong reference is dropped (typically by the thread
            that owns the observable), %Qore runs the destructor and destroys
            the members only @b after it returns; entering a method is still
            allowed in that window, so the I/O thread can be inside
            @ref notifierDone() or the \c on_exit block of
            @ref drainNotifierEvents() holding this mutex exactly when member
            cleanup deletes it.  @ref Qore::Thread::AutoLock "AutoLock"
            references only the lock's private data, not the
            @ref Qore::Thread::Mutex "Mutex" object, so without the pin that
            cleanup fires \c "LOCK-ERROR: TID N deleted Mutex object while TID
            M was holding the lock" in the dropping thread.

            The pin is a local-only reference: member cleanup then finds the
            object still referenced and defers its destructor until the pin
            goes out of scope, by which time the
            @ref Qore::Thread::AutoLock "AutoLock" has released the lock, so
            the deferred destructor runs cleanly.  This is the same idiom used
            for @ref HttpClientIo::HttpClientConnectionManager "HttpClientConnectionManager"'s
            \c pool_lock.
        */
        Mutex m();

        #! Signals notifier poll operation state changes
        Condition stop_cond();

        #! The stream handle (for cancellation)
        *HttpClientIo::HttpClientStreamHandle stream;

        #! The SSE event Queue (populated by SseAction on I/O thread)
        *Queue sse_queue;

        #! EventNotifier signaled when SSE queue entries are available
        *EventNotifier notifier;

        #! True while the notifier poll operation is active
        bool notifier_active = False;

        #! Optional async startup callback for clients that need to validate
        #! response headers before installing the SSE parser.
        *code<auto(SseObservable)> startup_callback;

        #! Optional cancellation closure returned by the startup callback
        *code<bool()> startup_cancel;

        #! True while async startup is active
        bool startup_active = False;

        #! The data of @ref EVENT_SSE_CLOSED if the start failed when its stream was recorded already
        *hash<auto> start_error;

        #! The number of the last start: an observer can start the stream again when it hears of the end of a start
        int start_id = 0;

        #! Notifier delivery worker thread ID
        *int tid;

        #! True after EVENT_SSE_CLOSED has been delivered
        bool closed = False;

        #! Async I/O controller key for the notifier poll operation
        *string poll_key;

        #! Optional AsyncAPI validator
        *AsyncApi::AsyncApi3Schema asyncapi_validator;

        #! AsyncAPI channel name for validation
        *string asyncapi_channel;
    }

    #! Creates an SSE Observable
    /** @param mgr the HttpClientConnectionManager for connection pooling
        @param url the SSE endpoint URL; a login in it is sent with every request, unless \a headers has an
        \c Authorization field, in any case (since HttpClientStreamingIo 1.5)
        @param method HTTP method (e.g., "GET", "POST")
        @param path request path
        @param headers request headers (optional)
        @param body request body (optional)
        @param opts options:
        - \c serialization: "json" or "none" (default: "none") — deserialize event data
        - \c timeout: legacy alias for \c idle_timeout when \c idle_timeout is
          not provided
        - \c idle_timeout: inactivity deadline; if no SSE traffic (events or
          heartbeat comments) arrives within this window, the stream is treated
          as dead and closed via @ref EVENT_SSE_CLOSED with
          \c reason = \c "idle-timeout". Set \c 0 to disable. Default \c 45s.
        - \c emit_heartbeat: if \c True (default), deliver comment-only SSE
          messages (e.g. \c ":hb\\n\\n") to observers via
          @ref EVENT_SSE_HEARTBEAT; if \c False, consume them silently while
          still using them to reset the idle-timeout deadline.
        - \c asyncapi: a string URL or file path to an AsyncAPI schema to load for automatic validation of
          deserialized event data
        - \c validator: an @ref AsyncApi::AsyncApi3Schema "AsyncApi3Schema" object to use for automatic
          validation of deserialized event data; this takes precedence over \c asyncapi
        - \c asyncapi_channel: the AsyncAPI channel name to use with \c asyncapi or \c validator; required when
          either validation option is configured
    */
    constructor(HttpClientIo::HttpClientConnectionManager mgr, string url,
            string method, string path, *hash<auto> headers, *data body,
            *hash<auto> opts) {
        self.mgr = mgr;
        self.url = url;
        self.method = method;
        self.path = path;
        self.headers = headers;
        self.body = body;
        self.opts = opts ?? {};
        if (self.opts.serialization) {
            serialization = self.opts.serialization;
        }
        if (self.opts.timeout && !(exists self.opts.idle_timeout)) {
            idle_timeout_ms = self.opts.timeout;
        }
        if (exists self.opts.idle_timeout) {
            idle_timeout_ms = self.opts.idle_timeout;
        }
        if (exists self.opts.emit_heartbeat) {
            emit_heartbeat = self.opts.emit_heartbeat;
        }
        if (exists self.opts.startup_callback) {
            startup_callback = self.opts.startup_callback;
        }
        configureAsyncApiOptions(self.opts);
    }

    #! Sets an AsyncAPI validator for received SSE event data
    /** @param validator the AsyncAPI schema validator
        @param channel the channel name to use for validation

        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the observable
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
    /** @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the observable
    */
    clearAsyncApiValidator() {
        SandboxManager::checkObjectOwnedByCaller(self, "change the AsyncAPI validator of");
        remove asyncapi_validator;
        remove asyncapi_channel;
    }

    #! Returns @ref True if @ref startStream() starts the stream
    /** @since HttpClientStreamingIo 1.3
    */
    private bool startsStream() {
        return exists startup_callback;
    }

    #! Starts the stream for a client that checks the response headers before the events are read
    /** A subclass overrides it together with @ref startsStream().  It is a method and not a closure of the subclass's
        library: a closure counts as code of whoever a sandbox restricted when it was created, and not as that of the
        library, for the checks of who calls (qore#9992)

        @return a closure that cancels the start, if it can be canceled

        @since HttpClientStreamingIo 1.3
    */
    private *code<bool()> startStream() {
        return startup_callback(self);
    }

    #! Called when all observers have been added — starts the SSE stream
    /** Acquires a stream, calls startSseStreamingWithNotifier(), and submits
        the notifier poll operation to the AsyncIoController.
    */
    observersReady() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        int id;
        {
            AutoLock al(m);
            stop = False;
            closed = False;
            remove start_error;
            id = ++start_id;
        }

        if (startsStream()) {
            {
                AutoLock al(m);
                startup_active = True;
                remove startup_cancel;
            }
            *code<bool()> cancel_cb;
            try {
                cancel_cb = startStream();
                bool cancel_now;
                bool already_handled;
                {
                    AutoLock al(m);
                    # If !startup_active, activateStartedStream() or
                    # startupFailed() already ran synchronously inside
                    # startup_callback() and either published the stream or
                    # already called notifyClosed(); do not double-cancel
                    # or double-notify here.
                    already_handled = !startup_active;
                    cancel_now = !already_handled && stop;
                    if (!cancel_now && !already_handled) {
                        startup_cancel = cancel_cb;
                    } else if (cancel_now) {
                        startup_active = False;
                    }
                }
                if (cancel_now) {
                    if (cancel_cb) {
                        code<bool()> cb = remove cancel_cb;
                        cb();
                    }
                    notifyClosed();
                }
            } catch (hash<ExceptionInfo> ex) {
                # the thread can be cancelled after the start: nothing else has the closure that ends it
                endFailedStart(ex, id, cancel_cb);
                rethrow;
            }
            return;
        }

        # the login of the URL is sent each time the stream is opened (qore#9841);
        # a login that cannot be decoded is reported before a connection is opened
        hash<auto> req_headers = HttpClientIo::HttpClientConnectionManager::addUrlLogin(url, {
            "Accept": "text/event-stream",
        } + (headers ?? {}));

        # stopEvents() can run in another thread at any time: it cancels the stream it finds recorded, so the stream
        # is recorded under the lock it takes, and it is not started if the observable was stopped first
        HttpClientIo::HttpClientStreamHandle new_stream = mgr.acquireStream(url);
        bool stopped;
        {
            AutoLock al(m);
            stopped = stop;
            if (!stopped) {
                stream = new_stream;
            }
        }
        if (stopped) {
            new_stream.cancel();
            notifyClosed();
            return;
        }

        hash<auto> sse_info;
        try {
            sse_info = new_stream.startSseStreamingWithNotifier(method, path, req_headers, body);
        } catch (hash<ExceptionInfo> ex) {
            {
                AutoLock al(m);
                stopped = stop;
            }
            if (!stopped) {
                rethrow;
            }
            # the stream was cancelled by stopEvents() while it was started
            notifyClosed();
            return;
        }
        {
            AutoLock al(m);
            stopped = stop;
            if (!stopped) {
                sse_queue = sse_info.queue;
                notifier = sse_info.notifier;
            }
        }
        if (stopped) {
            # stopEvents() cancelled the stream, which it found recorded, while it was started
            notifyClosed();
            return;
        }

        startNotifierPoll();
    }

    #! Activates a stream opened by an async startup operation
    /** Called by startup operations after response headers have been validated
        and the stream has been switched to SSE parsing.

        @param started_stream active stream handle
        @param started_queue Queue receiving parsed SSE events
        @param started_notifier EventNotifier signaled when events are queued
    */
    activateStartedStream(HttpClientIo::HttpClientStreamHandle started_stream,
            Queue started_queue, EventNotifier started_notifier) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool stopped_before_activation;
        # also in a cancelled thread, which gets no lock: nothing else has the stream
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            startup_active = False;
            remove startup_cancel;
            stopped_before_activation = stop;
            if (!stopped_before_activation) {
                stream = started_stream;
                sse_queue = started_queue;
                notifier = started_notifier;
            }
        });

        if (stopped_before_activation) {
            started_stream.cancel();
            notifyClosed();
            return;
        }

        startNotifierPoll();
    }

    #! Reports async startup failure
    /** @param ex startup exception information
    */
    startupFailed(hash<ExceptionInfo> ex) {
        endFailedStart(ex);
    }

    #! Ends a start that failed, also in a cancelled thread, which gets no lock
    /** The stream of the start is ended as well, as nobody stops an observable whose start failed: the one recorded
        already, or the one that the startup operation records later (see activateStartedStream()).  The observers hear
        of one end, after the events delivered before it: if events are being delivered, the notifier poll operation
        reports it.

        @param ex the error of the start
        @param id the number of the start if observersReady() failed; no value if the startup operation did
        @param cancel_cb the closure that cancels the startup operation, if any
    */
    private endFailedStart(hash<ExceptionInfo> ex, *int id, *code<bool()> cancel_cb) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        hash<auto> info = {
            "reason": "startup-error",
            "error": ex,
        };
        bool report;
        defer_thread_cancel(sub () {
            *HttpClientIo::HttpClientStreamHandle started_stream;
            *EventNotifier started_notifier;
            {
                AutoLock al(m_pin);
                # not if an observer started the stream again when it heard of the end
                if (!exists id || id == start_id) {
                    # stopEvents() reports the end if it stopped the operation
                    report = exists id || !stop;
                    started_stream = stream;
                    if (started_stream || (exists id && startup_active)) {
                        stop = True;
                        start_error = info;
                    }
                    startup_active = False;
                    remove startup_cancel;
                    if (started_stream && notifier_active) {
                        report = False;
                        started_notifier = notifier;
                    }
                }
            }
            # the error of the start is reported, and not those of its end
            if (cancel_cb) {
                try {
                    cancel_cb();
                } catch () {
                }
            }
            if (started_stream) {
                try {
                    started_stream.cancel();
                } catch () {
                }
            }
            if (started_notifier) {
                try {
                    started_notifier.notify();
                } catch () {
                    # the poll operation has ended
                }
            }
        });
        if (report) {
            notifyClosed(info);
        }
    }

    #! Returns the data of the @ref EVENT_SSE_CONNECTED event: the status and the headers of the response
    private hash<auto> getConnectedInfo() {
        *HttpClientIo::HttpClientStreamHandle s;
        {
            AutoLock al(m);
            s = stream;
        }
        *hash<auto> response = s ? s.getResponse() : NOTHING;
        if (!response) {
            return {};
        }
        hash<auto> rv = {
            "status_code": response.status_code,
            "headers": response.headers ?? {},
        };
        if (exists response.status_message) {
            rv.status_message = response.status_message;
        }
        return rv;
    }

    #! Starts the notifier poll operation after the SSE stream is active
    private startNotifierPoll() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        # stopEvents() can run in another thread after the caller's check of the stop flag: it cancels the stream
        # and reports that the observable closed, so the observable then does not report that it connected
        bool stopped_before;
        {
            AutoLock al(m);
            stopped_before = stop;
        }
        if (stopped_before) {
            notifyClosed();
            return;
        }
        notifyObservers(EVENT_SSE_CONNECTED, getConnectedInfo());

        bool stopped_reentrantly;
        {
            AutoLock al(m);
            stopped_reentrantly = stop;
        }
        if (stopped_reentrantly) {
            # stopEvents() was called reentrantly from the connected observer
            notifyClosed();
            return;
        }

        # a stream that ends at once is ended by the I/O thread as soon as the poll operation is submitted:
        # notifierDone() then removes the stream and the notifier while this thread still uses them (qore#9841)
        *HttpClientIo::HttpClientStreamHandle own_stream;
        *EventNotifier own_notifier;
        {
            AutoLock al(m);
            own_stream = stream;
            own_notifier = notifier;
            notifier_active = True;
            remove tid;
            poll_key = sprintf("HttpClientStreamingIo::SseObservable:%s", get_object_unique_hash(self));
        }

        try {
            AsyncSocketIo::AsyncSocketIoController controller =
                AsyncSocketIo::getGlobalAsyncIoController();
            Priv::SseNotifierPollOperation poll_op(own_notifier, \drainNotifierEvents(),
                \notifierDone(), idle_timeout_ms);
            # Prime the idle-timeout deadline so the first drain pass has a
            # reference point; reset on every received event inside the drain.
            last_event_us = clock_getmicros();
            controller.submit(<SocketPollOperationInfo>{
                "sock": own_notifier,
                "spop": poll_op,
                "owner": get_object_unique_hash(self),
                "key": poll_key,
                "has_on_complete": True,
                # SSE streams are long-lived; use idle_timeout_ms and
                # poll_timeout_ms for inactivity detection instead of the
                # controller's absolute operation timeout.  -1s is the
                # codebase convention for "no timeout" (see e.g.
                # HttpAsyncSocketIoController accept submissions).
                "to": -1s,
            }, True);
            # The server can queue an immediate SSE event before this poll
            # operation is installed. Kick the notifier once so any pre-submit
            # queue contents are drained promptly instead of waiting for another
            # event or stream close.
            own_notifier.notify();
        } catch (hash<ExceptionInfo> ex) {
            # the state is also reset in a cancelled thread, which gets no lock; use the activating thread's own
            # reference to the stream, which the I/O thread may already have removed from the object (qore#9841)
            defer_thread_cancel(sub () {
                {
                    AutoLock al(m);
                    notifier_active = False;
                    stop_cond.broadcast();
                }
                if (own_stream) {
                    own_stream.cancel();
                }
            });
            notifyClosed();
            rethrow;
        }
    }

    #! Stops the SSE event stream
    stopEvents() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        *HttpClientIo::HttpClientStreamHandle local_stream;
        *Queue local_sse_queue;
        *EventNotifier local_notifier;
        *code<bool()> local_startup_cancel;
        bool wait_for_notifier;
        bool wake_notifier;
        bool notify_without_wait;

        {
            AutoLock al(m);
            stop = True;
            local_stream = stream;
            local_sse_queue = sse_queue;
            local_notifier = notifier;
            local_startup_cancel = startup_cancel;
            startup_active = False;
            remove startup_cancel;
        }
        if (local_stream) {
            local_stream.cancel();
        }
        if (local_startup_cancel) {
            local_startup_cancel();
        }

        {
            AutoLock al(m);
            while (tid && tid != gettid()) {
                stop_cond.wait(m);
            }
            wait_for_notifier = notifier_active && (!tid || tid != gettid());
            wake_notifier = notifier_active && !tid;
            notify_without_wait = !notifier_active
                && (local_stream || local_startup_cancel);
        }
        if (wake_notifier && local_sse_queue) {
            try {
                local_sse_queue.push();
            } catch (hash<ExceptionInfo> ex) {
            }
        }
        if (wake_notifier && local_notifier) {
            local_notifier.notify();
        }

        if (wait_for_notifier) {
            AutoLock al(m);
            while (notifier_active) {
                stop_cond.wait(m);
            }
        } else if (notify_without_wait) {
            notifyClosed();
        }
    }

    #! Returns True if the stream is stopped
    bool isStopped() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        AutoLock al(m);
        return stop;
    }

    #! Drains queued SSE events after notifier wakeup
    /** Reads parsed SSE events from the Queue without blocking, optionally
        deserializes JSON, and notifies observers.

        Also resets the @ref last_event_us deadline on every received item so
        the SseNotifierPollOperation's idle-timeout tick can detect dead
        streams and close the loop when \c idle_timeout_ms > 0.
    */
    private bool drainNotifierEvents() {
        # Pin @c m across this method: see @ref sse_lock_pin.  This is the hot path
        # for the failure the pin prevents — the poll operation reaches this
        # method through a weak call reference, so the object can be torn down
        # by its owner thread while this method is running.
        Mutex m_pin = m;
        {
            AutoLock al(m);
            tid = gettid();
        }
        # Runs on every invocation (wakeup AND timeout tick); track whether
        # the caller is terminating so we cancel the stream only then.
        # Returning True signals poll_op.complete — we must release the
        # stream at that point.  Returning False keeps the poll op in the
        # waiting state and the stream handle must stay live.
        bool terminate = False;
        on_exit {
            if (terminate && stream) {
                try {
                    stream.cancel();
                } catch (hash<ExceptionInfo> ex) {
                    # Already cancelled or stream gone — fine
                }
            }
            # also in a cancelled thread, which gets no lock: stopEvents() waits until the thread is removed
            if (self) {
                defer_thread_cancel(sub () {
                    AutoLock al(m);
                    remove tid;
                    stop_cond.broadcast();
                });
            }
        }
        on_error {
            terminate = True;
            notifyClosed();
        }

        int delivered = 0;
        while (True) {
            bool stopped;
            *EventNotifier own_notifier;
            {
                AutoLock al(m);
                stopped = stop;
                own_notifier = notifier;
            }
            if (stopped) {
                notifyClosed();
                terminate = True;
                return True;
            }

            # the controller thread serves its other operations between batches: the notifier is signaled so that
            # the poll operation runs again for the rest of the queue
            if (delivered == MaxEventsPerDrain && own_notifier && !sse_queue.empty()) {
                own_notifier.notify();
                return False;
            }

            auto item = sse_queue.tryGet();
            if (!exists item) {
                # Nothing queued — check idle-timeout before returning to
                # the notifier wait.  The poll op arms poll_timeout_ms so
                # continuePoll fires again after the interval elapses;
                # here we terminate the loop if that interval passed.
                if (idle_timeout_ms > 0 && last_event_us > 0
                        && (clock_getmicros() - last_event_us) / 1000
                            >= idle_timeout_ms) {
                    # through notifyClosed() so the @ref closed guard is set;
                    # a direct notifyObservers() call here would leave the
                    # guard clear and let a later teardown deliver a second
                    # EVENT_SSE_CLOSED for the same stream
                    notifyClosed({"reason": "idle-timeout"});
                    terminate = True;
                    return True;
                }
                return False;
            }

            ++delivered;
            auto evt = item.value;
            # Reset idle deadline on any received event (including errors)
            last_event_us = clock_getmicros();

            # NOTHING sentinel means stream ended
            if (!exists evt) {
                notifyClosed();
                terminate = True;
                return True;
            }

            if (evt.typeCode() != NT_HASH) {
                continue;
            }

            # Error hash from SseAction (plain hash<auto> with "err"/"desc" keys)
            # vs parsed SseMessageInfo hash — distinguish by hasKey("err")
            hash<auto> evt_hash = cast<hash>(evt);
            if (evt_hash.hasKey("err")) {
                notifyClosed({
                    "reason": "stream-error",
                    "error": evt_hash,
                });
                terminate = True;
                return True;
            }

            # Comment-only SSE message (heartbeat) — no data/event/id/retry
            if (evt_hash.comment.val() && !evt_hash.data.val() && !evt_hash.event.val()
                    && !evt_hash.id.val() && !evt_hash.retry.val()) {
                if (emit_heartbeat) {
                    if (!self) {
                        terminate = True;
                        return True;
                    }
                    notifyObservers(EVENT_SSE_HEARTBEAT, evt_hash);
                }
                continue;
            }

            # Parsed SseMessageInfo hash
            try {
                if (evt_hash.data.val()) {
                    evt_hash.data = deserializeData(evt_hash.data);
                }
                if (evt_hash.id =~ /^[0-9]+$/) {
                    evt_hash.id = evt_hash.id.toInt();
                }
                validateIncomingEvent(evt_hash);
            } catch (hash<ExceptionInfo> ex) {
                notifyClosed({
                    "reason": ex.err == "SCHEMA-VALIDATION-ERROR" ? "validation-error" : "deserialize-error",
                    "error": ex,
                    "event": evt_hash,
                });
                terminate = True;
                return True;
            }

            if (!self) {
                terminate = True;
                return True;
            }
            notifyObservers(EVENT_SSE_DATA, evt_hash);
        }
    }

    #! Reports the end of the stream once, also in a cancelled thread
    /** A cancelled thread gets no lock and ends at the first wait, so the observers are then called with the
        cancellation deferred.  In any other thread they are called as usual: a cancellation made while an observer
        waits ends the wait
    */
    private notifyClosed(*hash<auto> data) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool do_notify = False;
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (!closed) {
                closed = True;
                do_notify = True;
                data = data ?? start_error;
            }
        });
        if (!do_notify) {
            return;
        }
        code<nothing()> notify = sub () { notifyObservers(EVENT_SSE_CLOSED, data ?? {}); };
        if (thread_cancelled()) {
            defer_thread_cancel(notify);
        } else {
            notify();
        }
    }

    private notifierDone() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        # also in a cancelled thread, which gets no lock: stopEvents() waits for it
        defer_thread_cancel(sub () {
            AutoLock al(m);
            notifier_active = False;
            remove tid;
            remove stream;
            remove sse_queue;
            remove notifier;
            remove poll_key;
            stop_cond.broadcast();
        });
    }

    #! Deserializes SSE event data based on the serialization setting
    private auto deserializeData(string buf) {
        if (serialization == "json") {
            return parse_json(buf);
        }
        return buf;
    }

    private configureAsyncApiOptions(hash<auto> opts) {
        *string asyncapi_url;
        if (exists opts.validator) {
            if (!(opts.validator instanceof AsyncApi::AsyncApi3Schema)) {
                throw "SSE-OBSERVABLE-OPTION-ERROR", sprintf("Option \"validator\" has type %y; expecting "
                    "\"AsyncApi::AsyncApi3Schema\"", opts.validator.fullType());
            }
            asyncapi_validator = opts.validator;
        }
        if (exists opts.asyncapi) {
            if (opts.asyncapi.typeCode() != NT_STRING || !opts.asyncapi.val()) {
                throw "SSE-OBSERVABLE-OPTION-ERROR", sprintf("Option \"asyncapi\" has type %y and value %y; "
                    "expecting a non-empty string URL or file path", opts.asyncapi.fullType(), opts.asyncapi);
            }
            asyncapi_url = opts.asyncapi;
        }
        if (exists opts.asyncapi_channel) {
            if (opts.asyncapi_channel.typeCode() != NT_STRING || !opts.asyncapi_channel.val()) {
                throw "SSE-OBSERVABLE-OPTION-ERROR", sprintf("Option \"asyncapi_channel\" has type %y and value %y; "
                    "expecting a non-empty string channel name", opts.asyncapi_channel.fullType(),
                    opts.asyncapi_channel);
            }
            asyncapi_channel = opts.asyncapi_channel;
        }
        if (!asyncapi_validator && asyncapi_url) {
            asyncapi_validator = AsyncApi::AsyncApi3Loader::fromUrl(asyncapi_url);
        }
        if (asyncapi_validator && !asyncapi_channel) {
            throw "SSE-OBSERVABLE-OPTION-ERROR", "Option \"asyncapi_channel\" is required when \"asyncapi\" or "
                "\"validator\" is configured";
        }
        if (!asyncapi_validator && asyncapi_channel) {
            throw "SSE-OBSERVABLE-OPTION-ERROR", "Option \"asyncapi_channel\" requires \"asyncapi\" or "
                "\"validator\"";
        }
    }

    private validateIncomingEvent(hash<auto> event) {
        if (asyncapi_validator && asyncapi_channel) {
            auto payload = exists event.data ? event.data : NOTHING;
            asyncapi_validator.validateIncomingMessage(asyncapi_channel, \payload, getAsyncApiHeaders(event));
            if (exists event.data) {
                event.data = payload;
            }
        }
    }

    private static hash<auto> getAsyncApiHeaders(hash<auto> event) {
        hash<auto> headers;
        foreach string key in (("event", "id", "retry", "comment")) {
            if (exists event{key}) {
                headers{key} = event{key};
            }
        }
        return headers;
    }
}

} # namespace HttpClientStreamingIo
