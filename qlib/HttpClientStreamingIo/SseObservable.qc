# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file SseObservable.qc SSE Observable using I/O-thread event parsing

/* SseObservable.qc Copyright 2026 Qore Technologies, s.r.o.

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
%requires DataProvider
%requires HttpClientIo
%requires HttpClientStreamingIo

HttpClientIo::HttpClientConnectionManager mgr();
SseObservable obs(mgr, "https://api.example.com", "GET", "/events");
class SsePrinter inherits DataProvider::Observer {
    update(string event_type, hash<auto> data) {
        if (event_type == EVENT_SSE_DATA) {
            printf("SSE event: %y\n", data);
        }
    }
}
obs.registerObserver(new SsePrinter());
obs.observersReady();
# ... events delivered via observer callbacks ...
obs.stopEvents();
    @endcode

    @par Example: POST with JSON body
    @code{.py}
%requires json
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

#! Waits for the events of a stream; they are given to the observers in another thread
/** The controller runs the continuePoll() methods of the operations of the whole process one at a time, so no code of
    an application runs here
*/
class SseNotifierPollOperation inherits Qore::AbstractPollOperation<auto> {
    private {
        EventNotifier notifier;
        #! Has the queued events delivered; returns True if the stream has ended
        code<bool(int)> drain;
        code<nothing(int)> done;
        #! Tells if the last idle check asked the connection for one more read
        code<bool()> read_asked;
        #! The number of the start of the stream
        int id;
        bool complete = False;
        #! If > 0, arms poll_timeout_ms so continuePoll is called even when
        #! no notifier wakeup arrives — lets drainEvents() detect
        #! dead streams via its idle-timeout check.
        int idle_timeout_ms = 0;
    }

    constructor(EventNotifier notifier, int id, code<bool(int)> drain, code<nothing(int)> done,
            code<bool()> read_asked, int idle_timeout_ms = 0) {
        self.id = id;
        self.notifier = notifier;
        self.drain = drain;
        self.done = done;
        self.read_asked = read_asked;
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

        # True if the answer to an idle check is expected soon
        bool check_soon;
        try {
            notifier.acknowledge();
            if (drain(id)) {
                complete = True;
                done(id);
                return NOTHING;
            }
            check_soon = idle_timeout_ms > 0 && read_asked();
        } catch (hash<ExceptionInfo> ex) {
            complete = True;
            done(id);
            rethrow;
        }

        hash<SocketPollInfo> rv = <SocketPollInfo>{
            "socket": notifier,
            "events": SOCK_POLLIN,
        };
        if (idle_timeout_ms > 0) {
            # Divide the idle window so drain() fires halfway through — gives
            # drainEvents() a chance to detect the boundary without
            # arming on the exact expiry and racing with an in-flight event.
            # Clamp to 1ms minimum: idle_timeout_ms == 1 would round to 0 and
            # omit poll_timeout_ms entirely, suppressing the periodic tick
            # that detects dead streams.
            int next_ms = check_soon ? min(idle_timeout_ms / 10, 1000) : idle_timeout_ms / 2;
            rv.poll_timeout_ms = next_ms > 0 ? next_ms : 1;
        }
        return rv;
    }

    abort() {
        if (!complete) {
            complete = True;
            done(id);
        }
    }

    onComplete(hash<SocketPollResultInfo> result) {
        if (!complete) {
            complete = True;
            done(id);
        }
    }
}

#! What a delivery task and its observable share, as the observable can be deleted before the task runs
class SseDeliveryTask {
    public {
        #! True if the task ended with an exception, so that it does nothing for the observable any more
        /** Read and written with the lock of the observable held
        */
        bool ended = False;
    }

    private:internal {
        #! The lock of the observable
        Mutex m;

        #! The condition that SseObservable::stopEvents() waits for
        Condition cond;
    }

    constructor(Mutex m, Condition cond) {
        self.m = m;
        self.cond = cond;
    }

    #! Tells a thread that waits for the task that it has ended
    end() {
        AutoLock al(m);
        ended = True;
        cond.broadcast();
    }
}

} # namespace Priv

public class SseObservable inherits DataProvider::DelayedObservable, HttpClientIo::AbstractOwnedObjects {
    private:internal {
        #! Runs the observers on the threads of the application that created the observable
        AsyncSocketIo::ApplicationDelivery app_delivery;

        #! The delivery task that was submitted last; it is waiting, or it has begun
        *AsyncSocketIo::DeliveryTicket delivery_ticket;

        #! The state of this task
        *Priv::SseDeliveryTask delivery_task;

        #! True while there is a delivery task; there is only one at a time, so the events stay in their order
        bool delivery_active = False;

        #! The thread that runs the delivery task
        *int delivery_tid;

        #! True if the delivery task is to read the queue of the stream (again)
        bool drain_again = False;

        #! What the delivery task is to do before it reads the queue
        /** Data and no code, as code would be governed by the sandbox of the thread that adds it: a start operation of
            sandboxed code that the observable is lent to adds entries, too.  Keys of each entry:
            - \c start: @ref True to start the poll operation of the stream, @ref False to report its end
            - \c id: the number of the start
            - \c info: the data of @ref EVENT_SSE_CLOSED, if any
        */
        list<hash<auto>> delivery_calls = ();

        #! True if the poll operation of the last start ended, and a delivery task is to report the end
        bool poll_ended = False;

        #! The exception of an observer, which the poll operation ends with
        *hash<ExceptionInfo> delivery_error;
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

        #! Idle-timeout deadline; if no SSE data (complete events, heartbeat
        #! comments, or bytes of an event still arriving) arrives within this
        #! window, the stream is treated as dead and closed.
        #! Set \c 0 to disable idle-timeout detection.
        timeout idle_timeout_ms = 45s;

        #! If \c True, comment-only SSE messages (e.g. \c ":hb\\n\\n") are delivered to
        #! observers via @ref EVENT_SSE_HEARTBEAT; if \c False, they are silently
        #! consumed but still reset the idle-timeout deadline.
        bool emit_heartbeat = True;

        #! Monotonic microseconds of the last SSE message received (data or heartbeat)
        int last_event_us = 0;

        #! True if the last idle check asked the connection for one more read; set by the delivery of events
        /** Only the time of the next check depends on it: a delivery of an earlier start can also set it
        */
        bool idle_read_asked = False;

        #! Stop flag
        bool stop = False;

        #! Mutex for thread safety
        /** @anchor sse_lock_pin
            Every method that locks this mutex pins it in a local first:
            @code
            Mutex m_pin = m;
            @endcode

            @ref startNotifierPoll() hands \c \\scheduleDrain() and
            \c \\pollEnded() to the async I/O controller, and @ref submitDelivery()
            hands \c \\runDeliveries() to a delivery thread; a method call
            reference created inside a method holds only a @b weak reference to
            the object — so neither of them keeps this object alive.
            When the last strong reference is dropped (typically by the thread
            that owns the observable), %Qore runs the destructor and destroys
            the members only @b after it returns; entering a method is still
            allowed in that window, so another thread can be inside
            @ref notifierDone() or the \c on_exit block of
            @ref drainEvents() holding this mutex exactly when member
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

        #! The number of the start that a thread makes in @ref startStream(), by its thread ID
        /** Another start can be made meanwhile, in the same or in another thread, so it is not the last one in any
            case; see @ref getStartId()
        */
        hash<string, int> thread_starts;

        #! The numbers of the starts whose notifier poll operation is being started, by thread
        hash<string, int> poll_starts = {};

        #! The thread that delivers the events of the stream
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
        - \c idle_timeout: inactivity deadline; if no SSE data (complete events,
          heartbeat comments, or bytes of an event still arriving) arrives
          within this window, the stream is treated as dead and closed via
          @ref EVENT_SSE_CLOSED with \c reason = \c "idle-timeout"; data that has
          arrived and was not read yet counts as well, so the stream stays open
          for as long as the I/O thread of its connection does not answer. A dead
          stream is closed when that thread has answered, normally within a tenth
          of the timeout (at most 1 second) after it. Set \c 0 to disable. Default
          \c 45s.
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
        - \c delivery: an @ref AsyncSocketIo::ApplicationDelivery "ApplicationDelivery" object of the application whose
          threads call the observers; for a module that creates the observable for another application than the one
          that calls it (default: the application that creates the observable; since HttpClientStreamingIo 1.14)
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
        # not kept in the options, which a subclass or a restart can read
        auto delivery = remove self.opts.delivery;
        if (exists delivery && !(delivery instanceof AsyncSocketIo::ApplicationDelivery)) {
            throw "SSE-OBSERVABLE-OPTION-ERROR", sprintf("option \"delivery\" must be an ApplicationDelivery object; "
                "got type %y instead", delivery.fullType());
        }
        app_delivery = delivery ?? new AsyncSocketIo::ApplicationDelivery();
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

        @throw SANDBOX-ISOLATION-ERROR the sandboxes of different isolation domains govern the calling code together;
        such code cannot start threads
    */
    observersReady() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        # raises an exception if the calling code belongs to no single application: its events could not be delivered
        SandboxManager::getCallerIsolationDomain();
        int id;
        *HttpClientIo::HttpClientStreamHandle old_stream;
        *EventNotifier old_notifier;
        *code<bool()> old_cancel;
        {
            AutoLock al(m);
            stop = False;
            closed = False;
            remove start_error;
            id = ++start_id;
            # an observer can call this in the closed event: what is left of the last start does not touch this one
            old_stream = remove stream;
            remove sse_queue;
            old_notifier = remove notifier;
            old_cancel = remove startup_cancel;
            notifier_active = False;
            poll_ended = drain_again = False;
            remove delivery_error;
            stop_cond.broadcast();
        }
        if (old_cancel) {
            # the last start is in progress still: nothing else ends its request
            try {
                old_cancel();
            } catch () {
                # it has ended
            }
        }
        if (old_stream) {
            try {
                old_stream.cancel();
            } catch () {
                # it has ended
            }
        }
        if (old_notifier) {
            # the poll operation of the last start ends when it runs
            try {
                old_notifier.notify();
            } catch () {
                # it has ended
            }
        }

        if (startsStream()) {
            string thread_key = gettid().toString();
            *int outer_start;
            {
                AutoLock al(m);
                # the stream can have been started again meanwhile, by the closure that ended the last start or by
                # another thread: a request that nobody waits for is not made
                if (id != start_id) {
                    return;
                }
                startup_active = True;
                remove startup_cancel;
                outer_start = thread_starts{thread_key};
                thread_starts{thread_key} = id;
            }
            # also in a cancelled thread, which gets no lock
            on_exit {
                defer_thread_cancel(sub () {
                    AutoLock al(m_pin);
                    if (exists outer_start) {
                        thread_starts{thread_key} = outer_start;
                    } else {
                        remove thread_starts{thread_key};
                    }
                });
            }
            *code<bool()> cancel_cb;
            try {
                cancel_cb = startStream();
                bool cancel_now;
                bool already_handled;
                bool replaced;
                {
                    AutoLock al(m);
                    # If !startup_active, activateStartedStream() or
                    # startupFailed() already ran synchronously inside
                    # startup_callback() and either published the stream or
                    # already called notifyClosed(); do not double-cancel
                    # or double-notify here.
                    replaced = id != start_id;
                    already_handled = !startup_active || replaced;
                    cancel_now = !already_handled && stop;
                    if (!cancel_now && !already_handled) {
                        startup_cancel = cancel_cb;
                    } else if (cancel_now) {
                        startup_active = False;
                    }
                }
                # there was another start while this one was made: nothing else ends its request
                if ((cancel_now || replaced) && cancel_cb) {
                    code<bool()> cb = remove cancel_cb;
                    cb();
                }
                if (cancel_now) {
                    notifyClosed(NOTHING, id);
                }
            } catch (hash<ExceptionInfo> ex) {
                # the thread can be cancelled after the start: nothing else has the closure that ends it
                endFailedStart(ex, id, True, cancel_cb);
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
        # nobody stops an observable whose start failed; also in a cancelled thread, which gets no lock
        on_error {
            defer_thread_cancel(sub () {
                try {
                    new_stream.cancel();
                } catch () {
                    # the error of the start is raised
                }
            });
        }
        bool stopped;
        {
            AutoLock al(m);
            stopped = stop || id != start_id;
            if (!stopped) {
                stream = new_stream;
            }
        }
        if (stopped) {
            new_stream.cancel();
            notifyClosed(NOTHING, id);
            return;
        }

        hash<auto> sse_info;
        try {
            sse_info = new_stream.startSseStreamingWithNotifier(method, path, req_headers, body);
        } catch (hash<ExceptionInfo> ex) {
            {
                AutoLock al(m);
                stopped = stop || id != start_id;
            }
            if (!stopped) {
                rethrow;
            }
            # the stream was cancelled by stopEvents() or by another start while it was started
            notifyClosed(NOTHING, id);
            return;
        }
        {
            AutoLock al(m);
            stopped = stop || id != start_id;
            if (!stopped) {
                sse_queue = sse_info.queue;
                notifier = sse_info.notifier;
            }
        }
        if (stopped) {
            # stopEvents() or another start cancelled the stream, which it found recorded, while it was started
            notifyClosed(NOTHING, id);
            return;
        }

        startPoll(id);
    }

    #! Returns the number of the start that the calling thread makes, or that of the last start
    /** A startup operation gets it when it is started in @ref startStream(), in the same thread, and gives it to
        @ref activateStartedStream() and @ref startupFailed(), so that it cannot touch a later start, also one that was
        made in the meantime.  Outside of @ref startStream() it is the number of the last start.

        @since HttpClientStreamingIo 1.5
    */
    int getStartId() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        AutoLock al(m);
        return thread_starts{gettid().toString()} ?? start_id;
    }

    #! Activates a stream opened by an async startup operation
    /** Called by startup operations after response headers have been validated
        and the stream has been switched to SSE parsing.

        @param started_stream active stream handle
        @param started_queue Queue receiving parsed SSE events
        @param started_notifier EventNotifier signaled when events are queued
        @param id the number of the start (see @ref getStartId()); if there was another start since, the stream is
        cancelled and nothing is reported

        In a thread that serves the whole process (see
        @ref Qore::AsyncIoController::onIoExecutionPath() "AsyncIoController::onIoExecutionPath()" and
        @ref Qore::AsyncIoController::inCallback() "AsyncIoController::inCallback()"), the observers are not called
        before this method returns, but in a thread of the application; an error is then reported to them as with
        @ref startupFailed().  A startup operation can call this method there with its cancellation deferred (see
        @ref Qore::defer_thread_cancel() "defer_thread_cancel()"), as the stream must not end with the code that
        started it, so a subclass that overrides this method must not wait in it
    */
    activateStartedStream(HttpClientIo::HttpClientStreamHandle started_stream,
            Queue started_queue, EventNotifier started_notifier, *int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool stopped_before_activation;
        # also in a cancelled thread, which gets no lock: nothing else has the stream
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (!exists id) {
                id = start_id;
            } else if (id != start_id) {
                stopped_before_activation = True;
                return;
            }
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
            callObservers({"start": False, "id": id});
            return;
        }

        callObservers({"start": True, "id": id});
    }

    #! Starts the notifier poll operation of the given start, unless there was another start since
    private:internal startPoll(int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        string t = gettid().toString();
        {
            AutoLock al(m);
            if (id != start_id) {
                # the other start ended the stream
                return;
            }
            poll_starts{t} = id;
        }
        startNotifierPoll();
    }

    #! Reports async startup failure
    /** @param ex startup exception information
        @param id the number of the start (see @ref getStartId()); if there was another start since, nothing is done
    */
    startupFailed(hash<ExceptionInfo> ex, *int id) {
        endFailedStart(ex, id);
    }

    #! Ends a start that failed, also in a cancelled thread, which gets no lock
    /** The stream of the start is ended as well, as nobody stops an observable whose start failed: the one recorded
        already, or the one that the startup operation records later (see activateStartedStream()).  The observers hear
        of one end, after the events delivered before it: if events are being delivered, the notifier poll operation
        reports it.

        @param ex the error of the start
        @param id the number of the start
        @param in_start True if observersReady() failed, False if the startup operation did
        @param cancel_cb the closure that cancels the startup operation, if any
    */
    private endFailedStart(hash<ExceptionInfo> ex, *int id, bool in_start = False, *code<bool()> cancel_cb) {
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
                if (!exists id) {
                    id = start_id;
                }
                if (id == start_id) {
                    # stopEvents() reports the end if it stopped the operation
                    report = in_start || !stop;
                    started_stream = stream;
                    if (started_stream || (in_start && startup_active)) {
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
            callObservers({"start": False, "id": id, "info": info});
        }
    }

    #! Does what calls the observers: starts the poll operation of the stream, or reports the end of a start
    /** In a thread that serves the whole process, a delivery task does it, unless the application makes the start in
        that thread itself

        @param call see @ref delivery_calls
    */
    private:internal callObservers(hash<auto> call) {
        if (!AsyncIoController::onIoExecutionPath() && (!AsyncIoController::inCallback() || inStart())) {
            runCall(call);
            return;
        }
        addDeliveryCall(call);
    }

    #! Does an entry of @ref delivery_calls
    private:internal runCall(hash<auto> call) {
        if (call.start) {
            startPoll(call.id);
        } else {
            notifyClosed(call.info, call.id);
        }
    }

    #! Does an entry of @ref delivery_calls in a delivery task, where nobody gets an exception
    private:internal runDeliveryCall(hash<auto> call) {
        try {
            runCall(call);
        } catch (hash<ExceptionInfo> ex) {
            if (call.start) {
                startupFailed(ex, call.id);
            }
        }
    }

    #! Returns True if the calling thread makes a start
    private:internal bool inStart() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool rv;
        # also in a cancelled thread, which gets no lock
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            rv = thread_starts.hasKey(gettid().toString());
        });
        return rv;
    }

    #! Adds an entry to @ref delivery_calls
    private:internal addDeliveryCall(hash<auto> call) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool submitted;
        # also in a cancelled thread, which gets no lock
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            push delivery_calls, call;
            submitted = submitDelivery();
        });
        if (!submitted) {
            dropDeliveries();
        }
    }

    #! Makes the delivery task and the poll operation of the stream, as code of the owner of this object
    /** They serve the observers of the owner, also when sandboxed code that this object is lent to starts the stream:
        in its sandbox they would end with it, and have its limits.  An observer of sandboxed code is governed by the
        sandbox of that code in any case.

        @param what \c "delivery", with the lock held, or \c "poll" and the number of the start, without it

        @throw SSE-OBSERVABLE-ERROR \a what is another name
    */
    private nothing makeOwned(string what) {
        if (what == "delivery") {
            code<nothing()> run = \runDeliveries();
            code<nothing()> dropped = \dropDeliveries();
            Priv::SseDeliveryTask task(m, stop_cond);
            delivery_ticket = app_delivery.submit(sub () { SseObservable::runTask(task, run); },
                sub () { SseObservable::runTask(task, dropped); });
            delivery_task = task;
            return;
        }
        if (what !~ /^poll[0-9]+$/) {
            throw "SSE-OBSERVABLE-ERROR", sprintf("cannot make unknown object %y", what);
        }
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        int id = what.substr(4).toInt();
        *EventNotifier own_notifier;
        *string key;
        {
            AutoLock al(m);
            if (id == start_id) {
                own_notifier = notifier;
                key = poll_key;
            }
        }
        if (!own_notifier) {
            # there was another start since, which ended the stream
            return;
        }
        Priv::SseNotifierPollOperation poll_op(own_notifier, id, \scheduleDrain(), \pollEnded(),
            \isIdleReadAsked(), idle_timeout_ms);
        AsyncSocketIo::getGlobalAsyncIoController().submit(<SocketPollOperationInfo>{
            "sock": own_notifier,
            "spop": poll_op,
            "owner": get_object_unique_hash(self),
            "key": key,
            "has_on_complete": True,
            # SSE streams are long-lived; use idle_timeout_ms and
            # poll_timeout_ms for inactivity detection instead of the
            # controller's absolute operation timeout.  -1s is the
            # codebase convention for "no timeout" (see e.g.
            # HttpAsyncSocketIoController accept submissions).
            "to": -1s,
        }, True);
    }

    #! Submits a delivery task if there is none; called with the lock held
    /** @return False if the application cannot have one
    */
    private:internal bool submitDelivery(bool again = False) {
        # a task that ended with an exception before it began does nothing any more: another one takes its place
        if (delivery_active && !delivery_task.ended && !again) {
            return True;
        }
        try {
            # as code of the owner of this object: sandboxed code can be calling
            makeForOwner("delivery");
            delivery_active = True;
            return True;
        } catch (hash<ExceptionInfo> ex) {
            # there is no task: the caller ends the stream, or goes on if it is a task that wanted to give
            # way to others
            return False;
        }
    }

    #! Runs a method of an observable that can be gone, or in a thread that can be cancelled
    /** @param task is told if the method raises an exception: stopEvents() must not wait for it in a destructor, when
            the method cannot run any more
        @param method the method to run
    */
    private:internal static runTask(Priv::SseDeliveryTask task, code<nothing()> method) {
        try {
            method();
        } catch (hash<ExceptionInfo> ex) {
            # also in a cancelled thread, which gets no lock
            defer_thread_cancel(\task.end());
            if (ex.err != "OBJECT-ALREADY-DELETED" && ex.err != "THREAD-CANCELLED") {
                rethrow;
            }
        }
    }

    #! The delivery task: calls the observers until nothing is left to do
    private:internal runDeliveries() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        int start_us = clock_getmicros_monotonic();
        # a cancelled thread leaves the loop: another task does the rest
        on_error {
            bool refused;
            defer_thread_cancel(sub () {
                AutoLock al(m_pin);
                if (delivery_tid == gettid()) {
                    remove delivery_tid;
                    delivery_active = False;
                    if (delivery_calls || (drain_again && notifier_active)) {
                        refused = !submitDelivery();
                    }
                    stop_cond.broadcast();
                }
            });
            if (refused) {
                dropDeliveries();
            }
        }
        while (True) {
            *hash<auto> call;
            *int id;
            bool ended;
            # also in a cancelled thread, which gets no lock
            defer_thread_cancel(sub () {
                AutoLock al(m_pin);
                delivery_tid = gettid();
                bool work = delivery_calls || (drain_again && notifier_active);
                if (work && app_delivery.isTurnOver(start_us)) {
                    # the deliveries of other streams of the application come first
                    ended = submitDelivery(True);
                    if (ended) {
                        remove delivery_tid;
                        return;
                    }
                    # there can be no other task: this one has another turn
                    start_us = clock_getmicros_monotonic();
                }
                if (delivery_calls) {
                    call = shift delivery_calls;
                } else if (drain_again && notifier_active) {
                    drain_again = False;
                    id = start_id;
                } else {
                    delivery_active = False;
                    remove delivery_tid;
                    ended = True;
                    stop_cond.broadcast();
                }
            });
            if (ended) {
                return;
            }
            if (call) {
                runDeliveryCall(call);
                continue;
            }
            try {
                if (drainEvents(id, start_us)) {
                    finishNotifier(id);
                    continue;
                }
            } catch (hash<ExceptionInfo> ex) {
                # also if the thread was cancelled before the events were read; nothing is reported twice
                endStream(id, ex);
                continue;
            }
            bool aborted;
            defer_thread_cancel(sub () {
                AutoLock al(m_pin);
                # not if the rest of the events waits for the next turn
                aborted = poll_ended && !drain_again && id == start_id;
            });
            if (aborted) {
                # the operation was ended from outside, and nobody reported it
                endStream(id);
            }
        }
    }

    #! Cancels the stream of a start, reports its end, and releases it, also if an observer raises an exception
    /** @param id the number of the start of the stream
        @param error the exception that the poll operation of the stream ends with
    */
    private:internal endStream(int id, *hash<ExceptionInfo> error) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        on_exit {
            defer_thread_cancel(sub () {
                AutoLock al(m_pin);
                # an observer can have started the stream again
                if (error && id == start_id) {
                    delivery_error = error;
                }
            });
            finishNotifier(id);
        }
        *HttpClientIo::HttpClientStreamHandle own_stream;
        # also in a cancelled thread, which gets no lock
        defer_thread_cancel(sub () {
            {
                AutoLock al(m_pin);
                if (id == start_id) {
                    own_stream = stream;
                }
            }
            if (own_stream) {
                try {
                    own_stream.cancel();
                } catch () {
                    # it has ended
                }
            }
        });
        notifyClosed(NOTHING, id);
    }

    #! Ends the stream without a report: the application is gone, or there can be no delivery
    private:internal dropDeliveries() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        *HttpClientIo::HttpClientStreamHandle own_stream;
        # released without the lock
        list<hash<auto>> calls;
        int id;
        # also in a cancelled thread, which gets no lock
        defer_thread_cancel(sub () {
            {
                AutoLock al(m_pin);
                delivery_active = False;
                calls = delivery_calls;
                delivery_calls = ();
                stop = True;
                id = start_id;
                own_stream = stream;
                stop_cond.broadcast();
            }
            if (own_stream) {
                try {
                    own_stream.cancel();
                } catch () {
                    # it has ended
                }
            }
        });
        finishNotifier(id);
    }

    #! Has the queued events of a stream delivered; called by its poll operation
    /** @param id the number of the start of the stream

        @return True if the stream has ended
    */
    private bool scheduleDrain(int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        *HttpClientIo::HttpClientStreamHandle own_stream;
        *hash<ExceptionInfo> error;
        {
            AutoLock al(m);
            if (id != start_id) {
                return True;
            }
            if (!notifier_active) {
                error = remove delivery_error;
            } else {
                drain_again = True;
                if (submitDelivery()) {
                    return False;
                }
                own_stream = stream;
            }
        }
        if (error) {
            throw error.err, error.desc, error.arg;
        }
        if (own_stream) {
            own_stream.cancel();
        }
        return True;
    }

    #! Called when the poll operation of a stream has ended
    private:internal pollEnded(int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool wait_for_task;
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (id == start_id && notifier_active) {
                # ended from outside: a delivery task reports the end after the events, and releases the stream
                poll_ended = drain_again = True;
                wait_for_task = submitDelivery();
            }
        });
        if (!wait_for_task) {
            finishNotifier(id);
        }
    }

    #! Releases the stream of a start once, and ends its poll operation
    private:internal finishNotifier(int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        *EventNotifier own_notifier;
        bool finish;
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (id == start_id && notifier_active) {
                finish = True;
                own_notifier = notifier;
            }
        });
        if (!finish) {
            return;
        }
        notifierDone(id);
        if (own_notifier) {
            try {
                own_notifier.notify();
            } catch () {
                # the poll operation has ended
            }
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
        *int id;
        {
            AutoLock al(m);
            id = remove poll_starts{gettid().toString()};
            stopped_before = stop;
        }
        if (!exists id || id != start_id) {
            # there was another start since, which ended the stream
            return;
        }
        if (stopped_before) {
            notifyClosed(NOTHING, id);
            return;
        }
        bool stopped_reentrantly;
        *HttpClientIo::HttpClientStreamHandle own_stream;
        *EventNotifier own_notifier;
        try {
            notifyObservers(EVENT_SSE_CONNECTED, getConnectedInfo());

            {
                AutoLock al(m);
                stopped_reentrantly = stop || id != start_id;
                if (!stopped_reentrantly) {
                    notifier_active = True;
                    remove tid;
                    # the poll operation of the last start can be in progress still
                    poll_key = sprintf("HttpClientStreamingIo::SseObservable:%s:%d", get_object_unique_hash(self),
                        id);
                    own_stream = stream;
                    own_notifier = notifier;
                }
            }
            if (!stopped_reentrantly) {
                # Prime the idle-timeout deadline so the first drain pass has a
                # reference point; reset on every received event inside the drain.
                last_event_us = clock_get_monotonic_us();
                makeForOwner("poll" + id);
                # The server can queue an immediate SSE event before this poll
                # operation is installed. Kick the notifier once so any pre-submit
                # queue contents are drained promptly instead of waiting for another
                # event or stream close.
                own_notifier.notify();
            }
        } catch (hash<ExceptionInfo> ex) {
            # the observers can have heard of the stream, so they also hear of its end, for example if this thread was
            # cancelled while they were called.  The state is also reset in a cancelled thread, which gets no lock; use
            # the activating thread's own reference to the stream, which the I/O thread may already have removed from
            # the object (qore#9841)
            defer_thread_cancel(sub () {
                {
                    AutoLock al(m);
                    if (id == start_id) {
                        notifier_active = False;
                        own_stream = own_stream ?? stream;
                    }
                    stop_cond.broadcast();
                }
                if (own_stream) {
                    own_stream.cancel();
                }
            });
            # the error of the start is raised, and not one of an observer that hears of the end, such as that of a
            # new start that the observer makes there
            try {
                notifyClosed({"reason": "startup-error", "error": ex}, id);
            } catch () {
            }
            rethrow;
        }
        if (stopped_reentrantly) {
            # stopEvents() or observersReady() was called reentrantly from the connected observer
            notifyClosed(NOTHING, id);
        }
    }

    #! Stops the SSE event stream
    /** Returns when the stream has ended, or when an observer or another thread started it again meanwhile; the later
        start goes on then

        If no observer is being called, the end is reported in the calling thread: it does not wait for a thread of
        the application

        @note
        - if an observer of this stream is being called in another thread, this method waits for it; observers of two
          streams that stop each other's stream therefore wait for each other without end
        - in a class that calls this method in its destructor, a thread that releases the last reference to the object
          waits as well while an observer blocks, also if it is an I/O thread that serves other connections; stop the
          events before the last reference is released if an observer can block for long
    */
    stopEvents() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        *HttpClientIo::HttpClientStreamHandle local_stream;
        *code<bool()> local_startup_cancel;
        # the start that is stopped: this method does not touch a later one
        int id;

        {
            AutoLock al(m);
            stop = True;
            id = start_id;
            local_stream = stream;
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

        # True if this thread ends the stream
        bool end_here;
        # True if this thread has the place of the delivery task meanwhile
        bool own_task;
        bool notify_without_wait;
        # what a delivery task that has not begun was to do
        list<hash<auto>> calls = ();
        # a cancelled wait does not lose them
        on_error if (calls) {
            defer_thread_cancel(sub () {
                foreach hash<auto> call in (calls) {
                    runDeliveryCall(call);
                }
            });
        }
        {
            AutoLock al(m);
            while (True) {
                if (id != start_id) {
                    return;
                }
                if (delivery_active && (delivery_task.ended || (!delivery_tid && delivery_ticket.cancel()))) {
                    # the task has not begun, or it could not go on, as this object is being deleted: this thread does
                    # its work
                    delivery_active = False;
                    remove delivery_tid;
                    calls += delivery_calls;
                    delivery_calls = ();
                }
                if (!notifier_active) {
                    # no wait for a thread that calls the observers for the start itself, as it can be this one
                    if (tid && tid != gettid()) {
                        stop_cond.wait(m);
                        continue;
                    }
                    notify_without_wait = local_stream || local_startup_cancel;
                    break;
                }
                if (!delivery_active) {
                    delivery_active = own_task = end_here = True;
                    remove delivery_task;
                    delivery_tid = tid = gettid();
                    break;
                }
                if (delivery_tid == gettid()) {
                    if (tid == gettid()) {
                        # called by an observer: the stream ends when it returns
                        drain_again = True;
                        return;
                    }
                    # an observer started the stream again and stops it
                    end_here = True;
                    break;
                }
                stop_cond.wait(m);
            }
        }
        # each reports an end; the first one that belongs to this start counts
        while (*hash<auto> call = shift calls) {
            runDeliveryCall(call);
        }
        if (end_here) {
            on_exit if (own_task) {
                bool refused;
                defer_thread_cancel(sub () {
                    AutoLock al(m_pin);
                    if (tid == gettid()) {
                        remove tid;
                    }
                    remove delivery_tid;
                    delivery_active = False;
                    # what was added meanwhile, for a later start
                    if (delivery_calls || (drain_again && notifier_active)) {
                        refused = !submitDelivery();
                    }
                    stop_cond.broadcast();
                });
                if (refused) {
                    # also if the sandboxes of different domains govern the calling code together: the later start,
                    # whose events nobody could deliver, ends then
                    dropDeliveries();
                }
            }
            on_exit finishNotifier(id);
            notifyClosed(NOTHING, id);
        } else if (notify_without_wait) {
            notifyClosed(NOTHING, id);
        }
    }

    #! Returns True if the stream is stopped
    bool isStopped() {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        AutoLock al(m);
        return stop;
    }

    #! Returns True if the last idle check asked the connection for one more read, so that the next one follows soon
    private bool isIdleReadAsked() {
        return idle_read_asked;
    }

    #! Ends the stream if nothing was received within the idle time; called when the queue has no event
    /** The stream also counts an event that is still arriving in chunks as activity (qore#10188), and data that its
        connection has not read yet (qore#10349).

        @param id the number of the start of the stream
        @param own_stream the stream of this start
        @param own_notifier the notifier of the poll operation of this start

        @return True if the stream has ended, and the end was reported
    */
    private:internal bool endIfIdle(int id, *HttpClientIo::HttpClientStreamHandle own_stream,
            *EventNotifier own_notifier) {
        if (idle_timeout_ms <= 0 || last_event_us <= 0
            || (clock_get_monotonic_us() - last_event_us) / 1000 < idle_timeout_ms) {
            idle_read_asked = False;
            return False;
        }
        int idle_us = idle_timeout_ms * 1000;
        if (!own_stream || own_stream.isIdle(last_event_us, idle_us)) {
            # through notifyClosed() so the @ref closed guard is set;
            # a direct notifyObservers() call here would leave the
            # guard clear and let a later teardown deliver a second
            # EVENT_SSE_CLOSED for the same stream
            notifyClosed({"reason": "idle-timeout"}, id);
            return True;
        }
        # the connection may have been asked for one more read
        bool asked = (clock_get_monotonic_us() - own_stream.getLastDataUs()) >= idle_us;
        # the poll operation took the result of the check before this one, as it does not wait for this
        # thread: it is told once that the next check follows soon
        bool wake = asked && !idle_read_asked;
        idle_read_asked = asked;
        if (wake && own_notifier) {
            try {
                own_notifier.notify();
            } catch () {
                # the poll operation has ended, so there is no next check
            }
        }
        return False;
    }

    #! Delivers the queued SSE events; called by the delivery task
    /** Reads parsed SSE events from the Queue without blocking, optionally
        deserializes JSON, and notifies observers.

        Also resets the @ref last_event_us deadline on every received item so
        the SseNotifierPollOperation's idle-timeout tick can detect dead
        streams and close the loop when \c idle_timeout_ms > 0.

        An observer can start the stream again in any event; the state is that of the new start then, and this
        method returns without touching it.

        @param id the number of the start of the stream
        @param start_us the start of the delivery task, see AsyncSocketIo::ApplicationDelivery::isTurnOver()

        @return True if the stream has ended
    */
    private bool drainEvents(int id, int start_us) {
        # Pin @c m across this method: see @ref sse_lock_pin.  This is the hot path
        # for the failure the pin prevents — the delivery task reaches this
        # method through a weak call reference, so the object can be torn down
        # by its owner thread while this method is running.
        Mutex m_pin = m;
        *HttpClientIo::HttpClientStreamHandle own_stream;
        *Queue own_queue;
        *EventNotifier own_notifier;
        bool restarted;
        # also in a cancelled thread, which gets no lock: the end is reported below
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (id != start_id) {
                restarted = True;
                return;
            }
            tid = gettid();
            own_stream = stream;
            own_queue = sse_queue;
            own_notifier = notifier;
        });
        if (restarted) {
            return True;
        }
        # Runs on every invocation (wakeup AND timeout tick); track whether
        # the caller is terminating so we cancel the stream only then.
        # Returning True ends the poll operation — we must release the
        # stream at that point.  Returning False keeps the poll op in the
        # waiting state and the stream handle must stay live.
        bool terminate = False;
        on_exit {
            if (terminate && own_stream) {
                try {
                    own_stream.cancel();
                } catch (hash<ExceptionInfo> ex) {
                    # Already cancelled or stream gone — fine
                }
            }
            # also in a cancelled thread, which gets no lock: stopEvents() waits until the thread is removed
            if (self) {
                defer_thread_cancel(sub () {
                    AutoLock al(m);
                    if (tid == gettid()) {
                        remove tid;
                    }
                    stop_cond.broadcast();
                });
            }
        }
        on_error {
            terminate = True;
            notifyClosed(NOTHING, id);
        }

        while (True) {
            bool stopped;
            {
                AutoLock al(m);
                stopped = stop || id != start_id;
            }
            if (stopped) {
                notifyClosed(NOTHING, id);
                terminate = True;
                return True;
            }

            # the deliveries of other streams of the application that wait for a thread come before the rest
            if (app_delivery.isTurnOver(start_us) && !own_queue.empty()) {
                AutoLock al(m);
                drain_again = True;
                return False;
            }

            auto item = own_queue.tryGet();
            if (!exists item) {
                # Nothing queued — check idle-timeout before returning to
                # the notifier wait
                terminate = endIfIdle(id, own_stream, own_notifier);
                return terminate;
            }

            auto evt = item.value;
            # Reset idle deadline on any received event (including errors)
            last_event_us = clock_get_monotonic_us();

            # NOTHING sentinel means stream ended
            if (!exists evt) {
                notifyClosed(NOTHING, id);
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
                }, id);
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
                    "reason": ex.err == "SCHEMA-VALIDATION-ERROR" || ex.err == "SCHEMA-CHECK-LIMIT-ERROR"
                        ? "validation-error" : "deserialize-error",
                    "error": ex,
                    "event": evt_hash,
                }, id);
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

    #! Reports the end of the stream once, also in a thread that is to end
    /** A thread that was cancelled, or whose sandboxed code was interrupted or reached a limit, gets no lock and ends
        at the first wait, so the observers are then called with the cancellation deferred.  In any other thread they
        are called as usual: a cancellation made while an observer waits ends the wait

        @param data the data of the event
        @param id the number of the start whose end is reported, if it is not the last one in any case
    */
    private notifyClosed(*hash<auto> data, *int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        bool do_notify = False;
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (!closed && (!exists id || id == start_id)) {
                closed = True;
                do_notify = True;
                data = data ?? start_error;
            }
        });
        if (!do_notify) {
            return;
        }
        code<nothing()> notify = sub () { notifyObservers(EVENT_SSE_CLOSED, data ?? {}); };
        # taking a lock raises the error of any request to end: thread_cancelled() knows only the one for the thread,
        # not one for a Program or a sandbox limit
        bool ends = False;
        try {
            AutoLock al(m_pin);
        } catch () {
            ends = True;
        }
        if (ends) {
            defer_thread_cancel(notify);
        } else {
            notify();
        }
    }

    private notifierDone(int id) {
        # Pin @c m across this method: see @ref sse_lock_pin
        Mutex m_pin = m;
        # also in a cancelled thread, which gets no lock: stopEvents() waits for it
        defer_thread_cancel(sub () {
            AutoLock al(m);
            if (id == start_id) {
                notifier_active = False;
                remove tid;
                remove stream;
                remove sse_queue;
                remove notifier;
                remove poll_key;
            }
            stop_cond.broadcast();
        });
    }

    #! Deserializes SSE event data based on the serialization setting
    private auto deserializeData(string buf) {
        if (serialization == "json") {
            return parse_json(buf, json_peer_parse_options());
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
            asyncapi_validator.validateClientIncomingMessage(asyncapi_channel, \payload, getAsyncApiHeaders(event));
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
