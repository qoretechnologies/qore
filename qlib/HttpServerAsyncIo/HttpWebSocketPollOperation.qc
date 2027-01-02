# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpWebSocketPollOperation.qc Poll operation for WebSocket connections

/* HttpWebSocketPollOperation.qc Copyright 2024 - 2026 Qore Technologies, s.r.o.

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

#! Poll operation for WebSocket bidirectional communication
/** This poll operation manages a WebSocket connection with:
    - Frame reading (text, binary, ping, pong, close)
    - Frame writing via queue
    - Automatic ping/pong handling
    - Close handshake
    - Heartbeat via poll_timeout_ms

    The C++ base class (HttpWebSocketPollOperationBase) handles the hot path:
    - Frame decoding/encoding via WebSocketFrameCodec
    - Non-blocking socket I/O via inner poll operations
    - Auto pong, close handshake, fragment reassembly
    - Heartbeat ping when no recv activity

    This Qore wrapper adds:
    - Completion context for the HttpAsyncSocketIoController
    - Frame dispatch to WebSocketConnection via onPollComplete (worker thread)
    - Extension transform support
    - Connection lifecycle signaling via Counter

    WebSocket frames are handled according to RFC 6455.
*/
public class HttpWebSocketPollOperation inherits HttpWebSocketPollOperationBase,
        HttpConnectionPollOperationBase {
    public {
        #! State constants (for backward compatibility)
        const STATE_CONNECTED = "connected";
        const STATE_CLOSING = "closing";
        const STATE_CLOSED = "closed";
        const STATE_ERROR = "error";
    }

    private:internal {
        #! The WebSocketConnection for frame dispatch (untyped to avoid circular dependency)
        /** only this class sets it, so that no subclass can pair a connection of its own with a frame that can pass
            (qore#9079)
        */
        auto wsc;

        #! The WebSocketHandler for logging (untyped to avoid circular dependency)
        auto handler;

        #! The connection and the handler that the frames are dispatched to and whether a server module set them
        /** Set by @ref setConnection() as one value (keys \c wsc, \c handler, \c server and \c frame), so that a
            frame reads the connection, the handler and the flags that belong together; the handler can verify the
            frames of its messages only if \c server is set (see @ref HttpServer::ServerFrameMarker "ServerFrameMarker",
            qore#9079); a handler of a class that inherits AbstractHttpRequestHandler gets a server frame only if
            \c frame is set, which is decided from its class (see
            @ref HttpServer::ServerFrameMarker::needsFrame() "ServerFrameMarker::needsFrame()", qore#9323); only this
            class sets it
        */
        *hash<auto> frame_target;
    }

    private {

        #! Counter to signal when the connection closes
        *Counter done;

        #! Called with this operation once when the connection has ended, on a handler-pool thread
        /** Set by @ref setDoneCallback(); protected by @ref dispatch_mutex.  It replaces a thread that waits for
            @ref done for the life of the connection (qore#5752).
        */
        *code<nothing()> done_callback;

        #! Mutex to serialize frame-dispatch state (dispatching flag, onComplete,
        #! and the inline-drain fallback)
        /** A handler-pool drainer holds this mutex only while it takes a frame from the
            receive queue, never while user code (\c gotMessage()) runs: @ref onPollComplete()
            and @ref onComplete() run on AsyncSocketIo callback dispatcher workers and acquire
            it, so holding it across user code would park one shared callback worker per
            notification for as long as the handler runs, and a busy connection would starve
            every other connection in the process, including the accept path of every
            listener.
        */
        Mutex dispatch_mutex();

        #! True when onComplete has run — prevents new onPollComplete dispatches
        bool completed = False;

        #! The result of an @ref onComplete() call that arrived while a handler-pool drainer
        #! was running
        /** Protected by @ref dispatch_mutex.  The drainer finishes the operation with this
            result (see @ref finishCompletion()) once it has processed the remaining frames,
            so @ref onComplete() never waits for user code on a callback dispatcher worker.
        */
        *hash<SocketPollResultInfo> pending_completion;

        #! True once the done Counter has been decremented — guards against a
        #! double decrement across onComplete(), forceClose(), and setDone()
        bool done_signaled = False;

        #! True while a handler-pool drainer is running for this connection
        /** Protected by @ref dispatch_mutex.  When True, additional
            @ref onPollComplete() calls observe the flag and return without
            submitting a duplicate handler-pool task; the running drainer
            picks up any newly arrived frames before it clears the flag.  The
            flag is cleared in the same critical section in which the drainer
            finds the receive queue empty, so a frame is never left without a
            drainer.  Only one drainer runs at a time, which keeps frames in
            order and user code serialized per connection.
        */
        bool dispatching = False;

        #! The handles of work of the module cleanup that left its frames or its result to the running drainer
        /** Protected by @ref dispatch_mutex; released by the drainer once it has processed them, so that the cleanup
            at the end of the process waits for it as for the work itself (see
            @ref Qore::AsyncIoController::holdModuleCleanupWork() "AsyncIoController::holdModuleCleanupWork()",
            qore#7239)
        */
        list<int> pending_cleanup_work = ();

        #! True once the completion context has been set (see @ref setCompletionContext())
        /** Protected by @ref dispatch_mutex.  Before it is set, the frames that arrive in the upgrade window are
            processed inline (see @ref setConnection() and @ref onPollComplete()); once it is set, frames run user code
            only on handler-pool drainers, and when its controller, or the target that it was given, is gone, they are
            dropped (qore#8484)
        */
        bool completion_context_set;

        #! True if the completion context was given an async target; protected by @ref dispatch_mutex
        /** The controller always gives one (\c registerH1WebSocketConnection() takes a target), but
            @ref HttpConnectionPollOperationBase::setCompletionContext() takes an optional one: a context set without
            a target cannot lose it, and its frames are processed inline as in the upgrade window (see
            @ref onPollComplete())
        */
        bool completion_target_set;

        #! True once the connection was failed because its received frames could not be processed
        /** Protected by @ref dispatch_mutex "dispatch_mutex": the connection is failed once, with one close frame and one log entry,
            whether its frames were lost by a drainer whose task cannot run it, by a drainer that cannot be submitted
            (see @ref abortDrain()) or because its completion context is gone (see @ref onPollComplete(), qore#8484)
        */
        bool connection_failed;
    }

    private:internal {
        #! How long a drainer processes frames while other work can wait for its thread, in microseconds
        const TurnTime = 100000;

        #! After how many microseconds a drainer tries again to give its work away if the pool took none
        const TurnRetryTime = 1000000;

        #! The reason in the close frame for an exception of the code that processes a message
        const MessageFailedReason = "a message could not be processed";
    }

    #! Creates the poll operation
    /** @param sock the WebSocket socket (after upgrade handshake complete)
    */
    constructor(Socket sock) : HttpWebSocketPollOperationBase(sock) {
    }

    #! Releases the handles of work of the module cleanup that are still left to the drainer
    /** Handles are left only if the object is destroyed without the drainer taking them (qore#7239): the cleanup at
        the end of the process does not then wait for them
    */
    destructor() {
        foreach int handle in (pending_cleanup_work) {
            AsyncIoController::releaseModuleCleanupWork(handle);
        }
    }

    #! Sets the connection and handler references for frame dispatch
    /** Called from startImpl() after the WebSocketConnection is created.

        @param wsc the WebSocket connection object
        @param handler the WebSocket handler for logging and extension access
        @param server_verified whether the
        @ref HttpServer::HttpWebSocketPollOperationHandle "HttpWebSocketPollOperationHandle" that forwards the call
        verified that its own immediate caller is the library code of one of the HTTP server modules; counted only if
        the immediate caller of this method is the library code of the \c HttpServerUtil module, which defines the
        handle

        @note the code of a message runs in a server frame of the handler (see
        @ref HttpServer::ServerFrameMarker "ServerFrameMarker") whose marker can pass only if the handle calls this
        method with \a server_verified set, which it does only for a handle that a server module created, called from
        the library code of one of the HTTP server modules
        (@ref HttpServer::ServerFrameMarker::ServerModules "ServerFrameMarker::ServerModules") for the connection
        whose start the server granted; for a connection that other code sets, directly, through a handle that it
        creates or through the server's handle, the handler's save gets a marker that never passes
    */
    public setConnection(auto wsc, auto handler, bool server_verified = False) {
        # only a connection that a server module sets through the HttpServerUtil handle, which checks its own caller
        # and the server's grant, can have frames that the handler verifies (qore#9079)
        *hash<ImmediateCallerInfo> caller = SandboxManager::getImmediateCaller();
        bool server_caller = server_verified && caller && caller.library && caller.module == "HttpServerUtil";
        # whether the handler's code runs in a server frame, decided from its class once for the connection (qore#9323)
        bool frame = !(handler instanceof AbstractHttpRequestHandler)
            || ServerFrameMarker::needsFrame(cast<AbstractHttpRequestHandler>(handler));
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        AutoLock al(dispatch_mutex);
        self.wsc = wsc;
        self.handler = handler;
        frame_target = {
            "wsc": wsc,
            "handler": handler,
            "server": server_caller,
            "frame": frame,
            # not the pseudo-method, which the connection's class could replace with a method of its own
            "can_refuse": wsc.typeCode() == NT_OBJECT && has_callable_method(wsc, "refusesMessages"),
        };

        # Process any frames that arrived before the connection was set.
        # The I/O thread may dispatch onPollComplete before setConnection
        # is called; those dispatches return immediately (!wsc check).
        # Drain the queue here to handle any frames that were dropped.
        # drainInlineOrFailLocked() also wakes the controller for any echoes
        # processServerFrame() pushed to send_queue.
        drainInlineOrFailLocked();
    }

    #! Sets the completion context, after which the frames run user code only on handler-pool drainers (qore#8484)
    /** See @ref HttpConnectionPollOperationBase::setCompletionContext(); the frames that arrive before it is set (the
        upgrade window) are processed inline, those that arrive once its controller, or the target that it was given,
        is gone are dropped (see @ref onPollComplete() and @ref onComplete())
    */
    setCompletionContext(HttpAsyncSocketIoController controller, string uh, string state,
            *HttpAsyncTarget target) {
        # the objects that are replaced are released when the fields and the flags are set, and not with
        # dispatch_mutex held: see HttpConnectionPollOperationBase::setCompletionContext()
        *HttpAsyncSocketIoController old_controller;
        if (completion_controller !== controller) {
            old_controller = completion_controller;
        }
        *HttpAsyncTarget old_target;
        if (completion_target !== target) {
            old_target = completion_target;
        }
        # the fields of the context are set before the flags: a frame notification that runs in between sees the
        # controller and the target set and the flags not yet, and submits a drainer, as it does once the flags are
        # set; none sees the flags set without the fields
        HttpConnectionPollOperationBase::setCompletionContext(controller, uh, state, target);
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        {
            AutoLock al(dispatch_mutex);
            completion_context_set = True;
            completion_target_set = exists target;
        }
    }

    #! Returns @ref True if the completion context was set and its controller, or the target that it was given, is
    #! gone; the caller holds @ref dispatch_mutex
    /** A deleted object is no value for its class type (qore#7760).  The frames are then dropped, as the work of the
        handler pool is once its controller is gone (qore#8088): their user code never runs on a callback dispatcher
        worker or under @ref dispatch_mutex (qore#8484)
    */
    private bool completionContextLostLocked() {
        return completion_context_set && (!completion_controller || (completion_target_set && !completion_target));
    }

    #! Queues the close frame of the failure of the connection, whose received frames could not be processed, once
    #! per connection; the caller holds @ref dispatch_mutex
    /** The close code is 1011 (\c WSCC_InternalServerError).  The caller logs the failure and wakes the connection
        with @ref failConnection() after the lock, with \a conn, \a log_handler and \a close_err, which are set only
        when this call fails the connection.

        @param conn set to the connection to fail, if this call fails it
        @param log_handler set to the connection's handler, which logs the failure
        @param close_err set to the error of the close frame's queueing, if any
        @param reason the reason in the close frame
    */
    private failConnectionLocked(reference<auto> conn, reference<auto> log_handler,
            reference<*hash<ExceptionInfo>> close_err,
            string reason = "the received messages could not be processed") {
        if (connection_failed || !exists wsc) {
            return;
        }
        connection_failed = True;
        conn = wsc;
        log_handler = handler;
        try {
            sendClose(WSCC_InternalServerError, reason);
        } catch (hash<ExceptionInfo> ex) {
            close_err = ex;
        }
    }

    #! Sets the done counter for lifecycle signaling
    /** @param done counter to decrement when the connection closes.
        If onComplete() has already run (race between I/O completion and
        handler setup), signals immediately.
    */
    public setDone(Counter done) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        bool do_dec = False;
        {
            AutoLock al(dispatch_mutex);
            self.done = done;
            # onComplete()/forceClose() already ran before we set the counter — signal now
            if (completed && !done_signaled) {
                done_signaled = True;
                do_dec = True;
            }
        }
        if (do_dec) {
            done.dec();
        }
    }

    #! Sets the code that ends the connection once the operation has ended, in place of a thread waiting for it
    /** No thread then waits for the connection to end: a thread of the handler pool that waits for each open
        connection, and a connection whose end needs a thread of the same pool to process its close frame, deadlock
        the pool once the open connections take all its threads (qore#5752).  The code is called once, on a thread
        of the handler pool (or on a new thread if the pool does not take it), when
        @ref onComplete() has processed the remaining frames or @ref forceClose() ends the operation; if that has
        already happened, it is scheduled now.

        @param cb the code to call; it runs user code (the connection's close callbacks) and must handle the
        exceptions that it raises

        @throw PERMISSION-DENIED \a cb was created by code restricted from the \c THREAD_CONTROL domain, as it runs
        on another thread (see @ref Qore::check_thread_callable() "check_thread_callable()")
    */
    public setDoneCallback(code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        # the code runs on a thread of the handler pool or a new thread (qore#7056)
        check_thread_callable(cb, "HttpWebSocketPollOperation::setDoneCallback()");
        # also in a thread that has been cancelled, which gets no lock: nothing else ends the connection
        defer_thread_cancel(sub () { setDoneCallbackIntern(remove cb); });
    }

    #! Called by @ref setDoneCallback() with the cancellation of the thread deferred
    private:internal setDoneCallbackIntern(code<nothing()> cb) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        bool do_call = False;
        {
            AutoLock al(dispatch_mutex);
            # handed over, so that this frame keeps no reference to it while scheduleDoneCallback() hands it over
            # to the thread that runs it (qore#7986)
            done_callback = remove cb;
            if (completed && !done_signaled) {
                done_signaled = True;
                do_call = True;
            }
        }
        if (do_call) {
            scheduleDoneCallback();
        }
    }

    #! Schedules the done callback, if one is set, on a handler-pool thread, or on a new thread
    /** The caller has set @ref done_signaled.  The callback is never called in the caller's thread: it can be an
        AsyncSocketIo callback dispatcher worker, where user code must not run, or a thread that holds the locks of
        the connection's handler (@ref forceClose() from a stop of the handler).
    */
    private scheduleDoneCallback() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *code<nothing()> cb;
        *HttpAsyncSocketIoController c;
        *HttpAsyncTarget t;
        {
            AutoLock al(dispatch_mutex);
            cb = remove done_callback;
            c = completion_controller;
            t = completion_target;
        }
        if (!cb) {
            return;
        }
        # work of the module cleanup that ends the connection (the cancel of its operation) hands itself over to the
        # thread that runs the end, on the handler pool or a thread of its own (qore#7339)
        cb = AsyncIoController::wrapModuleCleanupWork(remove cb);
        if (c && t) {
            # the callback is handed over to the task that runs it, and given back only if the submission fails, so
            # that it is released in the worker, not in this thread (qore#7986)
            *code<nothing()> unsubmitted;
            try {
                c.submitToHandlerPoolOrGiveBack(t, remove cb, \unsubmitted);
                return;
            } catch () {
                # the pool is stopping or refuses the task: run it on a thread of its own
                cb = remove unsubmitted;
                if (!cb) {
                    # a task took the callback: it runs there
                    return;
                }
            }
        }
        try {
            background cb();
        } catch () {
            # no thread can be started (a thread limit): the end must still run, or the connection's listener could
            # never stop, so it runs here
            cb();
        }
    }

    #! Idempotently completes the operation so the handler thread's done Counter
    #! is released during teardown without depending on the async wake path
    /** Called from \c WebSocketHandler::WebSocketConnection::stop() ->
        signalTransportClose() on the async HTTP/1.1 path.  A server-initiated
        close relies on a \c wakeSocket() re-driving \c continuePoll(), which can be
        lost when the socket hash the controller routes on has gone stale during
        teardown; force-completing here guarantees the handler thread (blocked on
        \c done.waitForZero()) and the listener stop (blocked on \c dThreads.wait())
        are always released.  The shared @ref done_signaled guard decrements the
        counter exactly once even when the controller later runs @ref onComplete();
        setting @ref completed stops further frame dispatch and makes a later
        @ref setDone() release the counter if this races the setup window. */
    public forceClose() {
        # a cancelled thread gets no lock without the deferral
        defer_thread_cancel(sub () { forceCloseIntern(); });
    }

    #! Called by @ref forceClose() with the cancellation of the thread deferred
    private:internal forceCloseIntern() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        bool do_signal = False;
        {
            AutoLock al(dispatch_mutex);
            completed = True;
            if ((exists done || exists done_callback) && !done_signaled) {
                done_signaled = True;
                do_signal = True;
            }
        }
        if (do_signal) {
            signalDone();
        }
    }

    #! Signals the end of the connection: decrements @ref done and schedules @ref done_callback, if set
    /** The caller has set @ref done_signaled, so this runs once per operation.
    */
    private signalDone() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *Counter d;
        {
            AutoLock al(dispatch_mutex);
            d = done;
        }
        if (d) {
            d.dec();
        }
        scheduleDoneCallback();
    }

    #! Called by the AsyncSocketIo controller when frames have been pushed
    /** Hops frame processing from the AsyncSocketIo callback dispatcher worker
        onto a handler-pool thread via
        @ref HttpAsyncSocketIoController::submitToHandlerPool() so that user
        code (\c WebSocketConnection::gotMessage(),
        \c WebSocketConnection::gotRawMessage(), and any per-dispatch hooks
        installed by the target) never runs on the AsyncSocketIo callback
        dispatcher worker — that thread is reserved for short, non-blocking
        callbacks and running user code there risks deadlocks and bypasses
        the @ref HttpAsyncTarget::saveDispatchContext() /
        @ref HttpAsyncTarget::restoreDispatchContext() hooks.

        Re-entrant onPollComplete() calls while a drainer is running observe
        the @ref dispatching flag and return without waiting for the drainer:
        it holds @ref dispatch_mutex only while taking a frame, and drains
        any newly arrived frames before clearing the flag.

        If the completion context has not been wired yet (the narrow window
        between op construction and @c registerH1WebSocketConnection), this
        method falls back to an inline drain that matches the legacy
        @ref setConnection() behavior.

        Once the completion context is set, the frames run user code only on handler-pool drainers: when its
        controller, or the target that it was given, is gone, the frames are dropped, as the work of the handler pool
        is then (qore#8088), and the connection, whose messages are lost, is failed once with close code 1011, as by a
        drainer whose task cannot run it (see @ref abortDrain(), qore#8484).  A drainer that cannot be submitted (its
        controller was deleted meanwhile, or the handler pool is stopping) ends its work in the same way, here.  A
        drainer that is already running when the controller is deleted is not interrupted, as the running work of the
        handler pool is not (qore#8088): it processes the frames that arrive meanwhile on its handler-pool thread until
        the receive queue is empty.

        The callback also does its work if the thread cannot take a lock otherwise, as when the sandbox of the code
        that set the connection up was interrupted: nothing else would process the frames or fail the connection.
    */
    public onPollComplete() {
        # calls the frame callback, which is user code, if there is one
        HttpWebSocketPollOperationBase::onPollComplete();

        # the failure to log, if the connection was failed: the log method of the handler is user code
        *hash<auto> failure;
        if (defer_thread_cancel(bool sub () { return dispatchFrames(\failure); }) && !drainInline()) {
            # the completion context was set meanwhile
            defer_thread_cancel(sub () { dispatchFrames(\failure); });
        }
        if (failure) {
            logConnectionFailure(failure.log_handler, failure.errors);
            releaseConnection(\failure.conn, failure.log_handler);
        }
    }

    #! Has a drainer process the frames received, or fails the connection if none can; see @ref onPollComplete()
    /** Called with the cancellation of the thread deferred: no user code runs here but the log of @ref abortDrain()

        @param failure set if the connection was failed: the handler that logs it, the errors to log with it, and the
        connection, which the caller releases

        @return True if the caller must call @ref drainInline(), as there is no completion context yet
    */
    private:internal bool dispatchFrames(reference<*hash<auto>> failure) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *HttpAsyncSocketIoController c;
        *HttpAsyncTarget t;
        auto log_handler;
        # the connection to fail when the completion context is gone, and the error of its close frame's queueing
        auto conn;
        *hash<ExceptionInfo> close_err;
        {
            AutoLock al(dispatch_mutex);
            if (completed || !wsc) {
                return False;
            }
            if (dispatching) {
                # An already-running handlerPoolDrain() will pick up new
                # frames before it clears the dispatching flag; work of the module cleanup at the end of the process
                # hands itself over to it (qore#7239)
                int handle = AsyncIoController::holdModuleCleanupWork();
                if (handle) {
                    push pending_cleanup_work, handle;
                }
                return False;
            }
            if (completionContextLostLocked()) {
                # the controller, or the target, is gone: the frames, which run user code, are dropped, and the
                # connection, whose messages are lost, is failed once with close code 1011, as by a drainer whose task
                # cannot run it (see abortDrain()); the failure is logged and the connection woken after the lock
                # (qore#8484)
                dropReceivedFramesLocked();
                failConnectionLocked(\conn, \log_handler, \close_err);
            } else if (!completion_controller || !completion_target) {
                # Pre-completionContext fallback (and a context set without a target, see completion_target_set):
                # the caller drains inline under the mutex.  Mirrors @ref setConnection()'s upgrade-window drain.
                return True;
            } else {
                c = completion_controller;
                t = completion_target;
                log_handler = handler;
                dispatching = True;
            }
        }
        if (!c) {
            # the completion context is gone (see above)
            if (exists conn) {
                *hash<ExceptionInfo> wake_err = wakeConnection(\conn);
                failure = {
                    "log_handler": log_handler,
                    "errors": (map $1, (close_err, wake_err), exists $1),
                    # released by the caller, as the destructor of the connection is user code, too
                    "conn": conn,
                };
            }
            return False;
        }
        try {
            submitDrainer(c, t, log_handler);
        } catch (hash<ExceptionInfo> ex) {
            # the drainer cannot be submitted: its controller was deleted after the check above, or the handler pool
            # is stopping or rejected it; the frames, which run user code, never run here, on the callback dispatcher
            # worker: the drainer's work ends as when its task cannot run it (qore#8484): the claim is released, the
            # frames are dropped, and the result of an onComplete() call that arrived meanwhile finishes the
            # operation, or else the connection is failed with close code 1011
            abortDrain();
        }
        return False;
    }

    #! Processes the frames received in this thread, as there is no completion context yet; see @ref onPollComplete()
    /** @return False if the context was set meanwhile: a drainer is to process the frames then
    */
    private:internal bool drainInline() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        # a cancelled thread gets no lock without the deferral, and nothing else would process the frames; the code of
        # the messages runs outside of it
        defer_thread_cancel(sub () { dm_pin.lock(); });
        on_exit dm_pin.unlock();
        if (completed || !wsc || dispatching) {
            return True;
        }
        if (completionContextLostLocked() || (completion_controller && completion_target)) {
            return False;
        }
        drainInlineOrFailLocked();
        return True;
    }

    #! Processes the frames received in this thread and wakes the connection; the caller holds @ref dispatch_mutex
    /** Fails the connection if the thread is cancelled and frames are left
    */
    private:internal drainInlineOrFailLocked() {
        try {
            drainInlineLocked();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED" && !wsc) {
                rethrow;
            }
            # the thread was cancelled after a frame: no other thread processes the remaining ones, so the connection
            # fails and they are dropped, as by abortDrain(); its close frame also answers one of the peer that is
            # dropped.  Nothing is lost if there is no other frame, and the connection goes on
            auto failed;
            defer_thread_cancel(sub () {
                if (!hasReceivedFrames()) {
                    return;
                }
                failMessageLocked(\failed);
                dropReceivedFramesLocked();
                if (exists failed) {
                    wakeConnection(\failed);
                }
            });
            if (exists failed) {
                remove failed;
                logMessageException(handler, ex);
            }
        }
        if (wsc) {
            # also if the thread was cancelled: the data waits for the next frame otherwise
            defer_thread_cancel(sub () { wsc.notifyIo(); });
        }
    }

    #! Submits a handler-pool drainer that holds this operation until it has returned
    /** A call reference to a method does not keep its object alive, and the operation can lose its last other
        reference while a drainer is queued or running: the handler thread lets it go once the operation has
        ended (@ref forceClose() ends it without waiting for a drainer, and @ref finishCompletion() releases the
        handler thread before it reports the result), and the I/O controller lets it go when @ref onComplete()
        has handed the result to a drainer.  The drainer would then fail with \c OBJECT-ALREADY-DELETED, and the
        operation would not be finished.  So the drainer is a closure that holds a strong reference, which it
        releases when it has returned; the operation's destructor may then run on the handler-pool thread, which
        it can: it only releases what the operation holds.

        The drainer is work that ends itself (qore#7011): while it is queued, it is the only code that releases the
        @ref dispatching claim and finishes the operation with a result handed over to it, which signals the
        connection's end (its handler thread's done counter and done callback).  So it runs also when its task cannot
        run it normally (its controller was deleted, the pool canceled the task, or the target's dispatch context
        could not be saved): it then only ends its work (see @ref handlerPoolDrain()).

        @param c the controller whose handler pool runs the drainer
        @param t the async target whose dispatch hooks wrap the drainer
        @param log_handler the connection's handler, which logs an error that the release raises, if any

        @throw any exception raised by @ref HttpAsyncSocketIoController::submitToHandlerPool(); the drainer does not
        run then, and the caller has the claim still.  If an override of it raises an exception after a task took the
        drainer, this method returns normally
    */
    private submitDrainer(HttpAsyncSocketIoController c, HttpAsyncTarget t, auto log_handler) {
        *HttpWebSocketPollOperation op = self;
        # taken once, as only one thread may have the claim: by the task or, if the submission fails, here
        Priv::HttpHandlerWorkItem item(sub () {
            on_exit releaseOperation(\op, log_handler);
            op.handlerPoolDrain();
        });
        try {
            Priv::HttpHandlerHandoff::submitOfKind(c, Priv::HttpHandlerTaskKind::SelfEnding, t,
                Priv::HttpHandlerWorkItem::getRunner(item));
        } catch () {
            if (item.take()) {
                rethrow;
            }
        }
    }

    #! Releases a drainer's reference to the operation
    /** When the drainer holds the last reference, the operation is destroyed here, with the connection when the
        operation still holds it; an error of a destructor is logged with the connection's handler instead of
        escaping the handler-pool task.

        @param op the drainer's reference, which is cleared
        @param log_handler the connection's handler, if any
    */
    private static releaseOperation(reference<*HttpWebSocketPollOperation> op, auto log_handler) {
        try {
            op = NOTHING;
        } catch (hash<ExceptionInfo> ex) {
            if (log_handler) {
                try {
                    log_handler.logError("WebSocket poll operation release error: %s",
                        log_get_masked_exception_string(ex));
                } catch () {
                }
            }
        }
    }

    #! Hands this drainer's work over to a new one, as an exception ended it
    /** For example when the thread was cancelled while it processed a frame: it gets no lock any more, so it can
        neither process the other frames nor release the claim.  The new drainer runs on another thread; it keeps the
        claim, a result handed over by @ref onComplete(), and the work of the module cleanup.  Called with the
        cancellation of the thread deferred: no user code runs here.

        @param progress True if this drainer took a frame; otherwise the new one could fail in the same way without
        end, and the work is ended as when no drainer can run (see @ref abortDrain())
    */
    private:internal handOverDrain(bool progress) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *HttpAsyncSocketIoController c;
        *HttpAsyncTarget t;
        auto log_handler;
        if (progress) {
            AutoLock al(dispatch_mutex);
            c = completion_controller;
            t = completion_target;
            log_handler = handler;
        }
        if (c && t) {
            try {
                submitDrainer(c, t, log_handler);
                return;
            } catch (hash<ExceptionInfo> ex) {
                # the controller was deleted meanwhile, or the handler pool is stopping
            }
        }
        abortDrain();
    }

    #! Hands the work of this drainer over to a new one, which waits behind the other work of the handler pool
    /** A client that sends without a pause would keep the thread for good otherwise: with \c max_handler_threads, a few
        WebSockets could take all threads of the server.  The new drainer keeps the claim, so the messages keep their
        order.  Called with the cancellation of the thread deferred, as the caller must know who has the claim.

        @return True if the new drainer has the claim
    */
    private:internal bool endTurn() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *HttpAsyncSocketIoController c;
        *HttpAsyncTarget t;
        auto log_handler;
        auto conn;
        {
            AutoLock al(dispatch_mutex);
            c = completion_controller;
            t = completion_target;
            log_handler = handler;
            conn = wsc;
        }
        if (!c || !t) {
            return False;
        }
        try {
            # the answers that the handler has sent do not wait for the next turn
            conn.notifyIo();
        } catch () {
            # the connection was deleted: the next drainer finds that out
        }
        releaseConnection(\conn, log_handler);
        try {
            submitDrainer(c, t, log_handler);
            return True;
        } catch () {
            # the controller was deleted meanwhile, or the handler pool is stopping
            return False;
        }
    }

    #! Drains queued frames on a handler-pool thread
    /** Runs as the drainer that @ref submitDrainer() submits for @ref onPollComplete() or @ref onComplete(), with
        the @ref dispatching claim already taken.  Frames are taken one at a time under @ref dispatch_mutex and
        processed with the mutex released, so callback dispatcher workers never wait for user code.  The claim is
        released in the same critical section that finds the receive queue empty; if @ref onComplete() arrived in
        the meantime, this thread finishes the operation.  If the thread is cancelled, for example in the code that
        processes a frame, a new drainer processes the frames that follow (see @ref handOverDrain()).  A new drainer
        does so, too, if frames wait after \c TurnTime, so that other work gets the thread (see @ref endTurn()).

        A drainer whose task cannot run it normally runs with \c Priv::aborting_task set (qore#7011): its controller
        was deleted, the pool canceled its task, or the target's dispatch context could not be saved.  The received
        frames, which run user code, are then dropped as ordinary work of the handler pool is (qore#8088), the claim
        is released, and a result handed over to the drainer finishes the operation, without processing frames: the
        connection's end is signaled once.  Without a result, the operation has not ended: as its frames were lost,
        the connection is failed with close code 1011 (see @ref abortDrain()).
    */
    private handlerPoolDrain() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        if (Priv::aborting_task) {
            abortDrain();
            return;
        }
        # True if the connection was torn down while a frame was being processed
        bool deleted = False;
        # the connection that processed the frames, if any
        auto conn;
        # the handler of the connection, which logs an error of the connection's destructor
        auto log_handler;
        # the deferred onComplete() result, if any
        *hash<SocketPollResultInfo> result;
        bool released = False;
        # released last, once the frames and the result handed over to this drainer have been processed: work of the
        # module cleanup that handed itself over to the drainer (qore#7239)
        # the handles of the work of the module cleanup handed over to this drainer, taken when it releases its claim
        list<int> handed;
        on_exit map AsyncIoController::releaseModuleCleanupWork($1), handed;
        # True once this drainer took a frame
        bool progress = False;
        # when the turn of this thread ends, on the monotonic clock in microseconds
        int turn_end = clock_get_monotonic_us() + TurnTime;
        on_exit if (!released) {
            # an exception left the loop with the claim held, for example as the thread was cancelled; as below, the
            # drainer gives the connection up first
            releaseConnection(\conn, log_handler);
            defer_thread_cancel(sub () { handOverDrain(progress); });
        }
        while (True) {
            *hash<auto> frame;
            # a handle of work of the module cleanup left to this drainer, if any: the frame is processed as that work,
            # so that its handler can hand work over in turn; the handles are released when the drainer releases its
            # claim (qore#7339)
            int counted_handle;
            # the turn is over, and frames wait
            bool turn_over = False;
            {
                AutoLock al(dispatch_mutex);
                conn = wsc;
                log_handler = handler;
                if (!deleted && exists conn && hasReceivedFrames()) {
                    turn_over = progress && clock_get_monotonic_us() >= turn_end;
                }
                if (turn_over) {
                    # the frames, a result and the handles stay for the drainer that gets the claim
                } else if (!deleted && exists conn && hasReceivedFrames()) {
                    frame = getReceivedFrame();
                    progress = True;
                    counted_handle = pending_cleanup_work[0] ?? 0;
                }
                if (!frame && !turn_over) {
                    dispatching = False;
                    result = remove pending_completion;
                    # taken with the claim: a drainer submitted after this one gets the handles of its own
                    handed = pending_cleanup_work;
                    pending_cleanup_work = ();
                    released = True;
                    break;
                }
            }
            if (turn_over) {
                # given up first, as at the end of the operation below: the next drainer can end the operation before
                # this thread goes on
                releaseConnection(\conn, log_handler);
                defer_thread_cancel(sub () { released = endTurn(); });
                if (released) {
                    return;
                }
                # the pool takes no work, as when it stops: this thread goes on with the frames
                turn_end = clock_get_monotonic_us() + TurnRetryTime;
                continue;
            }
            try {
                if (counted_handle) {
                    AsyncIoController::runModuleCleanupWork(counted_handle, sub () { processServerFrame(frame); },
                        False);
                } else {
                    processServerFrame(frame);
                }
            } catch (hash<ExceptionInfo> ex) {
                # the connection was deleted while the frame was processed: the remaining frames and the notifyIo() are
                # skipped.  If another object was, such as the handler or one that the code of the message uses, the
                # client's close frame can be among the remaining frames, and nothing else processes and answers it;
                # without the handler, the messages before it are lost
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    if (!conn) {
                        deleted = True;
                        continue;
                    }
                    if (isDeletedObject(log_handler)) {
                        continue;
                    }
                }
                # the close frame is sent also if the thread was cancelled; the drainer that then follows skips the
                # messages that wait, and processes the client's close frame
                auto failed;
                defer_thread_cancel(sub () {
                    {
                        AutoLock al(dispatch_mutex);
                        failMessageLocked(\failed);
                    }
                    if (exists failed) {
                        try {
                            failed.notifyIo();
                        } catch (hash<ExceptionInfo> ex1) {
                            # the connection was deleted meanwhile
                            remove ex1;
                        }
                    }
                });
                releaseConnection(\failed, log_handler);
                logMessageException(log_handler, ex);
            }
        }
        if (exists result) {
            # the drainer gives the connection up before it ends the operation: the handler thread, which
            # finishCompletion() releases, then holds the last reference, so the connection's destructor runs there,
            # and its error is handled there, as when no frame arrives after the close
            releaseConnection(\conn, log_handler);
            finishCompletion(result);
            return;
        }
        # Wake the controller to send any queued data (echo responses,
        # close echoes) that processServerFrame() pushed to send_queue.
        # the application can have deleted the connection's object in the last callback, which closes the connection
        if (!deleted && conn) {
            # the data waits for the next frame otherwise, if the thread has been cancelled since the claim was released
            try {
                on_error defer_thread_cancel(sub () { conn.notifyIo(); });
                conn.notifyIo();
            } catch (hash<ExceptionInfo> ex) {
                # the connection was deleted, for example by its own code for the message: there is nothing to send
                if (ex.err != "OBJECT-ALREADY-DELETED") {
                    rethrow;
                }
            }
        }
        releaseConnection(\conn, log_handler);
    }

    #! Ends the work of a drainer whose task cannot run it (qore#7011, see @ref handlerPoolDrain()), or that cannot be
    #! submitted (qore#8484, see @ref onPollComplete() and @ref onComplete())
    /** The caller holds the @ref dispatching claim.  The claim is released and the result and the handles handed over
        to it are taken before the frames are dropped, so that they do not depend on the code that drops them.  With a
        result, the operation is finished; without one, the operation has not ended, and its frames were lost: the
        connection is failed with close code 1011 (\c WSCC_InternalServerError, which also answers a close frame of
        the peer that was dropped), as a connection of another protocol whose request cannot be dispatched is closed,
        and the connection is woken to send the close frame.  The close frame is queued in the critical section that
        releases the claim: a frame that arrives once the claim is released gets a drainer of its own, and by then no
        data frame follows the close and the server's close is the one of the failure (a close frame of the peer that
        this drainer processes is answered with it); the failure is logged and the connection woken after the lock.
        The connection is failed once (see @ref connection_failed).
    */
    private abortDrain() {
        # a cancelled thread gets no lock without the deferral; no user code but the log runs here
        defer_thread_cancel(sub () { abortDrainIntern(); });
    }

    #! Called by @ref abortDrain() with the cancellation of the thread deferred
    private:internal abortDrainIntern() {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *hash<SocketPollResultInfo> result;
        # the handles of the work of the module cleanup handed over to the claim (qore#7239), released last
        list<int> handed;
        on_exit map AsyncIoController::releaseModuleCleanupWork($1), handed;
        # the connection to fail, if the operation has not ended
        auto conn;
        auto log_handler;
        # an error of the close frame's queueing, if any
        *hash<ExceptionInfo> close_err;
        {
            AutoLock al(dispatch_mutex);
            if (!exists pending_completion && !completed) {
                # the close frame is queued before the claim is released (see above)
                failConnectionLocked(\conn, \log_handler, \close_err);
            }
            dispatching = False;
            result = remove pending_completion;
            handed = pending_cleanup_work;
            pending_cleanup_work = ();
            dropReceivedFramesLocked();
        }
        if (exists result) {
            finishCompletion(result, True);
            return;
        }
        if (exists conn) {
            failConnection(\conn, log_handler, close_err);
        }
    }

    #! Logs the failure of the connection of a drainer whose task could not process its frames, and wakes the
    #! connection to send the close frame that @ref abortDrain() queued
    /** @param conn the drainer's reference to the connection, which is released
        @param log_handler the connection's handler, which logs the failure
        @param close_err the error of the close frame's queueing, if any
    */
    private static failConnection(reference<auto> conn, auto log_handler, *hash<ExceptionInfo> close_err) {
        *hash<ExceptionInfo> wake_err = wakeConnection(\conn);
        logConnectionFailure(log_handler, (map $1, (close_err, wake_err), exists $1));
        releaseConnection(\conn, log_handler);
    }

    #! Wakes the connection to send the close frame that was queued; returns the error, if there is one
    private:internal static *hash<ExceptionInfo> wakeConnection(reference<auto> conn) {
        try {
            conn.notifyIo();
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
    }

    #! Logs that the frames of a connection could not be processed
    private:internal static logConnectionFailure(auto log_handler, *list<auto> errors) {
        if (!log_handler) {
            return;
        }
        try {
            log_handler.logError("WebSocket connection failed: its received frames could not be processed");
            map log_handler.logError("WebSocket connection failure error: %s", log_get_masked_exception_string($1)),
                errors;
        } catch () {
        }
    }

    #! Fails the connection for an exception of the code that processes a message; the caller holds @ref dispatch_mutex
    /** The close code is 1011 (\c WSCC_InternalServerError, RFC 6455 section 7.4.1), and the messages that wait are not
        processed (see @ref processServerFrame()), as after any other close of the server (qore#10424).  No close frame
        is sent if the operation has ended.

        @param conn set to the connection to wake, if this call fails it
    */
    private:internal failMessageLocked(reference<auto> conn) {
        if (completed) {
            connection_failed = True;
            return;
        }
        auto log_handler;
        *hash<ExceptionInfo> close_err;
        failConnectionLocked(\conn, \log_handler, \close_err, MessageFailedReason);
    }

    #! Returns True for an object that was deleted, and False for any other value
    private:internal static bool isDeletedObject(auto obj) {
        return exists obj && !obj;
    }

    #! Logs the exception that failed the connection, without its description, which can have data of the application
    private:internal static logMessageException(auto log_handler, hash<ExceptionInfo> ex) {
        if (!log_handler) {
            return;
        }
        try {
            log_handler.logError("WebSocket connection failed: a message could not be processed: %s: %s",
                get_ex_pos(ex), log_get_masked_exception_code(ex));
        } catch () {
            # the log does not work, or the thread was cancelled: the connection ends all the same
        }
    }

    #! Handles an exception of a method that sees a message before the connection gets it: the message is dropped
    /** @return False if the caller must raise the exception again, which ends the connection as in the code for the
        message: the connection was deleted, or a cancellation or the limit of a sandbox ends the work of the thread;
        the connection stays open otherwise
    */
    private:internal bool dropMessage(string method, hash<ExceptionInfo> ex) {
        if ((ex.err == "OBJECT-ALREADY-DELETED" && !wsc) || ex.err == "THREAD-CANCELLED"
                || ex.err == "PROGRAM-INTERRUPTED" || ex.err == "SANDBOX-TIMEOUT"
                || ex.err == "SANDBOX-MEMORY-LIMIT") {
            return False;
        }
        if (handler) {
            try {
                handler.logError("%s() error: %s", method, log_get_masked_exception_string(ex));
            } catch () {
            }
        }
        return True;
    }

    #! Drops the received frames without processing them; the caller holds @ref dispatch_mutex
    private dropReceivedFramesLocked() {
        while (hasReceivedFrames()) {
            if (!getReceivedFrame()) {
                break;
            }
        }
    }

    #! Releases a drainer's reference to the connection
    /** The handler thread holds the last reference to the connection until the operation has ended; when the
        operation ended meanwhile (for example by @ref forceClose()) and the handler thread has released its
        reference, the connection's destructor runs here, and its error is logged with the connection's handler.

        @param conn the drainer's reference, which is cleared
        @param log_handler the connection's handler, if any
    */
    private static releaseConnection(reference<auto> conn, auto log_handler) {
        try {
            conn = NOTHING;
        } catch (hash<ExceptionInfo> ex) {
            if (log_handler) {
                try {
                    log_handler.logError("WebSocket connection destructor error: %s",
                        log_get_masked_exception_string(ex));
                } catch () {
                }
            }
        }
    }

    #! Returns True if one side has started to close the connection, or if it has ended
    private:internal bool isEnding() {
        return completed || getState() != "connected";
    }

    #! Logs why a message received fails the connection, with the logError() of the handler
    /** An exception of the log is not raised: the close that follows is what ends the connection, and the
        exception has nowhere to go (qore#8981)
    */
    private:internal logMessageFailure(string msg) {
        if (!handler) {
            return;
        }
        try {
            handler.logError("%s", msg);
        } catch (hash<ExceptionInfo> ex) {
            # the close of the connection does not depend on its log
            remove ex;
        }
    }

    #! Drains queued frames inline under dispatch_mutex; caller must hold the mutex
    /** Used only by @ref setConnection() during the upgrade-handshake window and by
        @ref onPollComplete()'s pre-completionContext fallback path, where no controller is set yet.  Frames are never
        processed inline when a drainer cannot be submitted or the completion context is lost: they are dropped (see
        @ref abortDrain(), qore#8484).  Does not touch @ref dispatching — it is reserved for handler-pool drainers.
    */
    private drainInlineLocked() {
        while (hasReceivedFrames()) {
            *hash<auto> frame = getReceivedFrame();
            if (!frame) {
                break;
            }
            try {
                processServerFrame(frame);
            } catch (hash<ExceptionInfo> ex) {
                # see handlerPoolDrain()
                if (ex.err == "OBJECT-ALREADY-DELETED") {
                    if (!wsc) {
                        return;
                    }
                    if (isDeletedObject(handler)) {
                        continue;
                    }
                }
                auto failed;
                failMessageLocked(\failed);
                if (exists failed) {
                    # also if the thread was cancelled
                    defer_thread_cancel(sub () { wakeConnection(\failed); });
                    remove failed;
                }
                logMessageException(handler, ex);
            }
        }
    }

    #! Called when the poll operation completes (goal reached, error, or timeout)
    /** Sets the completed flag to prevent new onPollComplete dispatches, and then finishes the operation:
        processes any remaining frames, signals the handler thread's done counter so it can run cleanup, and
        reports the result to the controller.

        This runs on an AsyncSocketIo callback dispatcher worker, so it never waits for user code: when a
        handler-pool drainer is running (for example a \c gotMessage() that takes a long time when the peer
        disconnects), the result is handed to the drainer, which finishes the operation when it is done; when
        frames remain to be processed, a drainer is submitted to process them and finish the operation.  Once the
        completion context was set, when its controller, or the target that it was given, is gone, the remaining
        frames are dropped (qore#8484): the connection's end is signaled once, without running their user code.  When
        the drainer cannot be submitted (its controller was deleted after the check, or the handler pool is stopping),
        the remaining frames are dropped in the same way (see @ref abortDrain()).

        The operation ends also if the thread cannot take a lock otherwise, as when the sandbox of the code that set
        the connection up was interrupted: a stop of the server waits for that end.
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        # True if the remaining frames are dropped: the completion context is gone (qore#8484)
        bool drop_frames;
        if (defer_thread_cancel(bool sub () { return complete(result, \drop_frames); })) {
            finishCompletion(result, drop_frames);
        }
    }

    #! Marks the operation as completed, and hands the result over to a drainer; see @ref onComplete()
    /** Called with the cancellation of the thread deferred: no user code runs here

        @param result the result of the operation
        @param drop_frames set to @ref True if the remaining frames are to be dropped

        @return True if there is no drainer: the caller must finish the operation
    */
    private:internal bool complete(hash<SocketPollResultInfo> result, reference<bool> drop_frames) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        *HttpAsyncSocketIoController c;
        *HttpAsyncTarget t;
        auto log_handler;
        {
            AutoLock al(dispatch_mutex);
            completed = True;
            if (dispatching) {
                # the running drainer finishes the operation; work of the module cleanup at the end of the process
                # hands itself over to it (qore#7239)
                pending_completion = result;
                int handle = AsyncIoController::holdModuleCleanupWork();
                if (handle) {
                    push pending_cleanup_work, handle;
                }
                return False;
            }
            if (completionContextLostLocked()) {
                # the controller, or the target, is gone: the remaining frames, which run user code, are dropped
                # (qore#8484)
                drop_frames = True;
            } else if (wsc && completion_controller && completion_target && hasReceivedFrames()) {
                # the remaining frames run user code: process them on a handler-pool thread
                c = completion_controller;
                t = completion_target;
                log_handler = handler;
                dispatching = True;
                pending_completion = result;
            }
        }
        if (c) {
            try {
                submitDrainer(c, t, log_handler);
                return False;
            } catch (hash<ExceptionInfo> ex) {
                # the drainer cannot be submitted: its controller was deleted after the check above, or the handler
                # pool is stopping or rejected it; the remaining frames, which run user code, never run here, on the
                # callback dispatcher worker: the drainer's work ends as when its task cannot run it, and the result
                # handed over to it finishes the operation without them (qore#8484)
                abortDrain();
                return False;
            }
        }
        return True;
    }

    #! Finishes the operation after the last frame has been dispatched
    /** Processes any frames that remain, unless @p drop_frames is set (a drainer whose task cannot run, or a lost
        completion context: the frames are then dropped and never processed inline; qore#8484), clears the connection
        references, signals the handler thread's done counter exactly once across
        @ref onComplete() / @ref forceClose() / @ref setDone(), and reports the result to the controller.

        @param result the result passed to @ref onComplete()
        @param drop_frames True to drop the remaining frames instead of processing them (a drainer whose task cannot
        run it, see @ref handlerPoolDrain(), or that cannot be submitted, see @ref abortDrain(), or a completion
        context that is gone, see @ref onComplete())
    */
    private finishCompletion(hash<SocketPollResultInfo> result, bool drop_frames = False) {
        # the end of the operation, also in a thread that is cancelled, for example by the code that processes a frame
        # below: it gets no lock without the deferral, and nothing else ends the operation
        on_exit defer_thread_cancel(sub () { endOperation(result); });
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        {
            # released before the end above
            AutoLock al(dispatch_mutex);
            if (drop_frames) {
                dropReceivedFramesLocked();
            }
            # Drain any remaining frames
            if (wsc) {
                while (hasReceivedFrames()) {
                    *hash<auto> frame = getReceivedFrame();
                    if (!frame) {
                        break;
                    }
                    try {
                        processServerFrame(frame);
                    } catch (hash<ExceptionInfo> ex) {
                        # the messages that follow are not processed
                        connection_failed = True;
                        if (ex.err != "OBJECT-ALREADY-DELETED" || wsc) {
                            logMessageException(handler, ex);
                        }
                    }
                }
            }
        }
    }

    #! Ends the operation once its frames are processed or dropped; see @ref finishCompletion()
    /** Called with the cancellation of the thread deferred
    */
    private:internal endOperation(hash<SocketPollResultInfo> result) {
        # pinned for the method: see @ref httpasyncio_lock_pin
        Mutex dm_pin = dispatch_mutex;
        bool do_dec = False;
        {
            AutoLock al(dispatch_mutex);
            # Clear references to prevent further dispatch
            wsc = NOTHING;
            handler = NOTHING;
            frame_target = NOTHING;
            # Signal the handler thread to wake up and run cleanup, or schedule the done callback — exactly once
            # across onComplete()/forceClose()/setDone()/setDoneCallback()
            if ((exists done || exists done_callback) && !done_signaled) {
                done_signaled = True;
                do_dec = True;
            }
        }
        if (do_dec) {
            signalDone();
        }
        # Call base class to trigger handleConnectionResult() → handleWebSocketClose(),
        # which removes the stale connections{uh} entry and cancels the I/O operation.
        # Without this, asyncIo.stop() finds stale entries and sends unnecessary cancel
        # commands that can race with I/O thread auto-stop on ARM.
        HttpConnectionPollOperationBase::onComplete(result);
    }

    #! gotRawMessage return values (from WebSocketHandler, duplicated to avoid circular dep)
    private {
        const WSC_Process = 0;
        const WSC_Continue = 1;
        const WSC_Break = 2;
    }

    #! Calls wsc.gotRawMessage() for a control frame (ping, pong, or close) inside the handler's per-frame thread-local
    #! context, ignoring its return value and logging an exception that does not end the connection; see
    #! @ref dropMessage() (qore#9072)
    /** A frame method (see @ref processServerFrame()): only the code of this class calls it
    */
    private:internal callGotRawMessageControl(hash<WsMsgInfo> h) {
        *hash<auto> target = frame_target;
        if (isDeletedObject(target.handler)) {
            return;
        }
        auto frame_wsc = exists target.wsc ? target.wsc : wsc;
        auto frame_handler = target.handler;
        *hash<auto> tld_save;
        *ServerFrameMarker tld_marker;
        bool tld_other;
        if (frame_handler instanceof AbstractHttpRequestHandler) {
            if (target.frame) {
                tld_marker = ServerFrameMarker::enter(frame_handler, \tld_save, target.server);
            }
        } else if (exists frame_handler) {
            tld_save = call_object_method(frame_handler, "saveThreadLocalData");
            tld_other = True;
        }
        on_exit if (tld_marker) {
            cast<AbstractHttpRequestHandler>(frame_handler).restoreThreadLocalData(tld_marker, tld_save);
        } else if (tld_other) {
            call_object_method(frame_handler, "restoreThreadLocalData", tld_save);
        }
        try {
            frame_wsc.gotRawMessage(h);
        } catch (hash<ExceptionInfo> ex) {
            if (!dropMessage("gotRawMessage", ex)) {
                rethrow;
            }
        }
    }

    #! Processes a single frame from the C++ recv_queue
    private:internal processServerFrame(hash<auto> frame) {
        string frame_type = frame.type;

        # Close — queue the close echo from the Qore side (after all data
        # frames have been processed) so echo responses are delivered to the
        # peer before the close frame.  The C++ side does NOT echo
        # peer-initiated close frames — that's deferred to here.
        if (frame_type == "close") {
            int code = frame.code ?? WSCC_NoStatusRcvd;
            sendClose(frame.code ?? WSCC_NormalClosure);
            callGotRawMessageControl(<WsMsgInfo>{
                "op": WSOP_Close,
                "fin": True,
                "masked": True,
                "close": code,
                "msg": frame.reason.val() ? frame.reason : NOTHING,
            });
            return;
        }

        # Ping/pong — C++ auto-pongs; notify gotRawMessage() and ignore its return value
        if (frame_type == "ping" || frame_type == "pong") {
            callGotRawMessageControl(<WsMsgInfo>{
                "op": frame_type == "ping" ? WSOP_Ping : WSOP_Pong,
                "fin": True,
                "masked": True,
                "close": 0,
                "msg": frame.data,
            });
            return;
        }

        # the C++ operation failed the connection for a frame that is not valid (for example a text message that is
        # not valid UTF-8, or a close frame with a close code that must not be received) and sent its close frame
        # (qore#6604, qore#6755)
        if (frame_type == "error") {
            if (handler) {
                handler.logError("WebSocket connection failed with close code %d: %s", frame.code, frame.reason);
            }
            return;
        }

        # Data frames (text/binary) — apply extensions and dispatch
        if (frame_type == "text" || frame_type == "binary") {
            # the connection has failed: the messages that waited behind the one that failed it are dropped
            if (connection_failed) {
                return;
            }
            # the frame uses one connection and one handler, read with its flags, for the save, all per-frame
            # connection methods (validateRsvBits, gotRawMessage, applyIncomingExtensions, validateIncomingMessage,
            # messageReceived, gotMessage) and the restore, also when setConnection() runs meanwhile (qore#9072)
            *hash<auto> target = frame_target;
            # the handler was deleted: its messages are lost; the client's close frame is still answered
            if (isDeletedObject(target.handler)) {
                return;
            }
            auto frame_wsc = exists target.wsc ? target.wsc : wsc;
            auto frame_handler = target.handler;
            # no more messages are exchanged on the connection (qore#9874); objects of other classes have no such state;
            # refusesMessages() only reads connection state and runs before the per-frame thread-local context
            if (target.can_refuse && frame_wsc.refusesMessages()) {
                return;
            }

            # Wrap all per-frame user-code dispatch in the handler's thread-local save/restore
            # so any framework context (e.g. service thread-local data) is initialized on this
            # worker-pool thread before any overridable per-frame connection method runs (qore#9072).
            # Mirrors WebSocketHandler::WebSocketStreamProcessor::processFrames (H2/H3 path).
            # The handler's code runs in a server frame, whose marker only the server's code creates (qore#9079), if
            # its class declares the methods of the frame (qore#9323).
            *hash<auto> tld_save;
            *ServerFrameMarker tld_marker;
            # a handler of another class (one that only implements the methods) is called as before, without a marker
            bool tld_other;
            if (frame_handler instanceof AbstractHttpRequestHandler) {
                if (target.frame) {
                    tld_marker = ServerFrameMarker::enter(frame_handler, \tld_save, target.server);
                }
            } else if (exists frame_handler) {
                tld_save = call_object_method(frame_handler, "saveThreadLocalData");
                tld_other = True;
            }
            on_exit if (tld_marker) {
                cast<AbstractHttpRequestHandler>(frame_handler).restoreThreadLocalData(tld_marker, tld_save);
            } else if (tld_other) {
                call_object_method(frame_handler, "restoreThreadLocalData", tld_save);
            }

            int op = frame_type == "text" ? WSOP_Text : WSOP_Binary;

            # Build WsMsgInfo for gotRawMessage / extension processing
            hash<WsMsgInfo> h = cast<hash<WsMsgInfo>>({
                "op": op,
                "msg": frame.data,
                "masked": True,
                "fin": True,
                "rsv1": frame.rsv1 ? True : False,
                "rsv2": frame.rsv2 ? True : False,
                "rsv3": frame.rsv3 ? True : False,
            });

            # Validate RSV bits against active extensions
            if (!frame_wsc.validateRsvBits(h.rsv1, h.rsv2, h.rsv3)) {
                if (frame_handler) {
                    frame_handler.logError("invalid RSV bits: rsv1=%y rsv2=%y rsv3=%y",
                        h.rsv1, h.rsv2, h.rsv3);
                }
                sendClose(WSCC_ProtocolError);
                return;
            }

            # gotRawMessage callback — allows subclasses to inspect/filter raw frames
            int state;
            try {
                state = frame_wsc.gotRawMessage(h);
            } catch (hash<ExceptionInfo> ex) {
                if (!dropMessage("gotRawMessage", ex)) {
                    rethrow;
                }
                return;
            }
            if (state == WSC_Continue) {
                return;
            }
            if (state == WSC_Break) {
                sendClose(WSCC_NormalClosure);
                return;
            }

            # Apply incoming extension transforms
            auto msg = h.msg;
            hash<auto> ext_ctx = {
                "op": h.op,
                "rsv1": h.rsv1,
                "rsv2": h.rsv2,
                "rsv3": h.rsv3,
                "fin": True,
                # the limit applies to a decompressed message too
                "max_message_size": exists frame_handler ? call_object_method(frame_handler, "getMaxMessageSize") : 0,
            };
            try {
                call_object_method(frame_wsc, "applyIncomingExtensions", \msg, ext_ctx);
            } catch (hash<ExceptionInfo> ex) {
                # the connection object was deleted while the transform ran: this is no failure of the message;
                # an object of an extension that was deleted is one, and fails the connection with 1011
                if (ex.err == "OBJECT-ALREADY-DELETED" && !frame_wsc) {
                    rethrow;
                }
                # a text message that is not valid UTF-8 (qore#6554): RFC 6455 section 8.1
                if (ex.err == "WEBSOCKET-INVALID-PAYLOAD") {
                    logMessageFailure(sprintf("WebSocket message rejected: %s", log_get_masked_exception_desc(ex)));
                    sendClose(WSCC_InvalidData, "Invalid UTF-8 in a text message");
                    return;
                }
                if (ex.err == "WEBSOCKET-MESSAGE-TOO-BIG") {
                    logMessageFailure(sprintf("WebSocket message rejected: %s", log_get_masked_exception_desc(ex)));
                    sendClose(WSCC_MessageTooBig, "Message too big");
                    return;
                }
                # any other exception of a transform fails the connection, as the payload is the peer's: 1007 for
                # WEBSOCKET-EXTENSION-ERROR, else 1011; the exception text is only logged (qore#8981)
                logMessageFailure(sprintf("an extension failed to process a message received; closing the "
                    "connection: %s: %s", get_ex_pos(ex), log_get_masked_exception_summary(ex)));
                hash<auto> fail = ws_transform_failure(ex);
                sendClose(fail.code, fail.reason);
                return;
            }
            # a message that is not valid is dropped, and the connection stays open (qore#10429)
            try {
                call_object_method(frame_wsc, "validateIncomingMessage", \msg);
            } catch (hash<ExceptionInfo> ex) {
                if (!dropMessage("validateIncomingMessage", ex)) {
                    rethrow;
                }
                return;
            }
            # the per-message hook runs first; an exception from it is logged, and the message is dropped without
            # closing the connection
            if (exists frame_handler) {
                try {
                    call_object_method(frame_handler, "messageReceived", frame_wsc, msg);
                } catch (hash<ExceptionInfo> ex) {
                    if (!dropMessage("messageReceived", ex)) {
                        rethrow;
                    }
                    return;
                }
            }
            if (exists frame_wsc) {
                try {
                    # an exception from it propagates to the frame loop, which fails the connection (qore#10424)
                    frame_wsc.gotMessage(msg);
                } catch (hash<ExceptionInfo> ex) {
                    # the handler sent a message after the end of the connection: by the client, whose close frame is
                    # processed next, and answered, or by the server, which waits for the client's
                    if (ex.err != "WEBSOCKET-CLOSING-ERROR"
                            || !(isEnding() || (target.can_refuse && frame_wsc.isClosing()))) {
                        rethrow;
                    }
                    if (frame_handler) {
                        try {
                            frame_handler.logDebug("WebSocket message not sent, as the connection is ending: %s",
                                log_get_masked_exception_desc(ex));
                        } catch () {
                            # the end of the connection does not fail because of the log; a handler of another class
                            # can also have no such method
                        }
                    }
                }
            }
        }
    }
}

} # namespace HttpServerAsyncIo
