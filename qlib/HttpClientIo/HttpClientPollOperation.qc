# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientPollOperation.qc Abstract base for HTTP client poll operations

/* HttpClientPollOperation.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The listeners of the streams of an HTTP/2 or HTTP/3 connection
/** A listener is an object with a \c notifyIo() method, which is called when data of its stream has arrived; it can
    use the connection and register a listener in this call.  Each stream has at most one call at a time: a
    notification that arrives meanwhile makes the call again when it has returned, so that a listener that reads all
    data that is there misses none and gets it in order.

    A call that could not be made stays recorded: the next notification or registration makes it.

    The connection of a host's connection manager also carries the streams of sandboxed code, and its notifications
    arrive on the callback workers of the host.  A listener that sandboxed code registered is called on those of
    sandboxed code instead, so that a listener that takes long does not hold up the host's callbacks.

    A listener can be replaced by one of the other side during a call, or while a task waits to make one: the call that
    is left is handed over then (@ref handOver()), so that a listener of sandboxed code is never called where one of the
    host was, nor a listener of the host in the sandbox and the time of the listener that it replaced.  Only a
    notification that sandboxed code makes itself calls a listener of the host in the sandbox, as any code that it
    calls.  The listeners of all sandboxes count as one side here.

    For changes of this class: the state is changed only in \c synchronized methods without a loop, which return a
    listener that is to be called or released; no such method calls or releases one itself.
*/
class HttpClientStreamListeners {
    private {
        #! The number of released streams that are remembered; see @ref released
        const MaxReleased = 256;

        #! stream ID -> listener
        hash<string, object> listeners;

        #! stream ID -> the call that has a task run by the callback workers of the sandboxed code that registered the
        #! listener, see @ref makeSubmitter(); none for a listener of the host
        hash<string, code<nothing(code<nothing()>, bool)>> submitters;

        #! the streams with a notification that no call has served
        hash<string, bool> pending;

        #! the streams whose listener is being called; True if it is to be called again
        hash<string, bool> running;

        #! the streams that are taken for calls; True if they are taken for a listener of sandboxed code, see
        #! @ref submitters
        hash<string, bool> sides;

        #! the streams released last: a notification that was already on its way leaves nothing behind for them
        hash<string, bool> released;

        #! the call context with the most time left kept for a stream during a call
        hash<string, CallContext> kept;

        #! logger for the errors that cannot be raised
        *LoggerInterface logger;
    }

    private:internal {
        #! Submits a task without inheriting the caller's sandbox call budgets (qore#10114)
        static *code submit_task_call = HttpClientStreamListeners::initSubmitTaskCall();

        #! Registers a listener as code of the host; see @ref setForOwner()
        static *code set_for_owner_call = HttpClientStreamListeners::initSetForOwnerCall();

        #! Submits a task for a listener of the other side as code of the host; see @ref handOver()
        static *code hand_over_call = HttpClientStreamListeners::initHandOverCall();
    }

    constructor(*LoggerInterface logger) {
        self.logger = logger;
    }

    #! Sets the listener of a stream, and calls it once if data arrived before
    /** An exception that this call raises is raised here.  If the listener is to be called again after it, a task of
        the async I/O controller makes the calls.

        The owner of the listener decides which workers call it: an object that the host lends to sandboxed code, such
        as a WebSocket client, registers its listener in a call of that code, but the listener belongs to the host; see
        @ref isForOwner().  Such a registration makes no call here, so that it raises no exception of one.
    */
    set(string key, object listener) {
        if (set_for_owner_call && HttpClientStreamListeners::isForOwner(listener)) {
            # released here, not in the call
            *object replaced = set_for_owner_call(self, key, listener);
            return;
        }
        *object old = put(key, listener, SandboxManager::isSandboxed() ? makeSubmitter() : NOTHING);
        if (isPending(key)) {
            makeCalls(key, False);
        }
    }

    #! Removes the listener of a stream; a call in progress is not waited for
    drop(string key) {
        # released here, not in take()
        *object old = take(key);
    }

    #! Calls the listener of a stream, or records the notification until there is one
    notify(string key) {
        makeCalls(key, True);
    }

    #! Returns @ref True if library code registers a listener of the host in a call of sandboxed code
    /** That is the case in @ref HttpClientIo::AbstractOwnedObjects::makeOwned() "AbstractOwnedObjects::makeOwned()"
        of an object that the host lends: the sandbox governs the code here nevertheless, through the stream or the view
        of the connection, which were made for the call.
        - Only library code in a trusted build can set the owner
          (@ref HttpClientIo::HttpClientOwnerScope "HttpClientOwnerScope"), so no argument of a caller has a part in it;
          the code of a sandbox that is called there is a known caller
        - A listener that was made while a sandbox governed the code is never one of the host

        The side of an object is that of the code that made it, as for
        @ref HttpClientIo::AbstractOwnedObjects "AbstractOwnedObjects": a %Program that gets a sandbox after it made an
        object keeps the object's place.  The code of that %Program runs in its sandbox also when the listener calls it
    */
    private:internal static bool isForOwner(object listener) {
        return exists http_client_owner_program_id && SandboxManager::isSandboxed()
            && !exists SandboxManager::getCallerProgramId() && !SandboxManager::isGovernedObject(listener)
            && !SandboxManager::isFromSandboxedProgram(listener);
    }

    #! Sets the listener of a stream as code of the host, and returns the one before
    /** What was recorded until now is delivered by a task of the host's controller and not here: the time limit of the
        sandboxed code whose call this is must not end a call of the host's listener
    */
    private:internal static *object setForOwner(HttpClientStreamListeners me, string key, object listener) {
        *object old = me.put(key, listener);
        if (me.isPending(key) && me.begin(key) && !me.submitRest(key)) {
            me.giveBack(key, True);
        }
        return old;
    }

    #! Creates the trusted capability for @ref handOver()
    private:internal static *code initHandOverCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \HttpClientStreamListeners::handOverIntern());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Submits the task as code of the host; see @ref handOver()
    private:internal static bool handOverIntern(HttpClientStreamListeners me, string key) {
        return me.submitRest(key);
    }

    #! Has the call that is left made by a task of the side that the listener belongs to now
    /** Nothing of sandboxed code whose calls end here goes with a listener of the host: neither its sandbox nor its
        time limit, which can be over already, nor the call context that was kept for it.  A listener of sandboxed code
        gets no new time by replacing another one: its task has what is left of the call of the sandbox that ends here,
        or of the one that made the notification.  Only a notification without a time limit gives it a new one.

        @return as with @ref submitRest()
    */
    private bool handOver(string key) {
        if (isForSandbox(key)) {
            return submitRest(key, takeKept(key));
        }
        if (!hand_over_call || !SandboxManager::isSandboxed()) {
            return submitRest(key);
        }
        return defer_thread_cancel(hand_over_call, self, key);
    }

    #! Gives a stream back, or hands over the call that was not made if the listener belongs to the other side now
    /** @param key the stream ID
        @param unserved if @ref True, a call that was to be made was not made
    */
    private giveBack(string key, bool unserved) {
        if (leave(key, unserved) && !handOver(key)) {
            # no task can be submitted: the call stays recorded
            leave(key, True, True);
        }
    }

    #! Creates the trusted capability for @ref setForOwner()
    private:internal static *code initSetForOwnerCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \HttpClientStreamListeners::setForOwner());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Returns the call that has a task run by the callback workers of the calling code, which is sandboxed
    /** The sandbox that governs the calling code governs the closure as well, also when the host calls it later: the
        timer that it adds is one of the sandbox, whose callbacks have workers of their own (see
        @ref Qore::AsyncIoController::setMaxCallbackWorkers() "AsyncIoController::setMaxCallbackWorkers()").  For the
        same reason, this is no static method: what one of a module creates does not belong to the calling code.

        With @ref True as its second argument, the closure makes the call itself, in the sandbox: for a task that
        replaces a refused timer, see @ref HttpClientStreamTask
    */
    private code<nothing(code<nothing()>, bool)> makeSubmitter() {
        return nothing sub (code<nothing()> task, bool direct) {
            if (direct) {
                task();
            } else {
                Qore::AsyncIoController::addTimerDelay(0ms, task);
            }
        };
    }

    #! Calls the listener of a stream as long as notifications arrive during the call
    /** @param key the stream ID
        @param repeat if @ref False, only one call is made here, and a task makes the others
        @param begun if @ref True, the stream was already taken for the calls; see @ref submitRest()
        @param entered optional guard counter owned by @ref submitTaskIntern(); decremented once @ref resume()
            transfers stream ownership to this call's @c on_exit handler
    */
    private makeCalls(string key, bool repeat, bool begun = False, *Counter entered) {
        *object listener;
        bool called = False;
        *CallContext next_ctx;
        # True if the listener belongs to the other side than the calls here
        bool moved = False;
        # the stream is given back in any case; a call that is left after the loop is made by a task: only one call is
        # to be made here, an exception was raised, the thread has been cancelled, or a kept notification's call context
        # has more time left than the current call's time budget.  It stays recorded if no task can be submitted, or if
        # this is a task that has made no call.  A listener of the other side is never called here.  If entered is
        # still non-zero, submitTaskIntern()'s on_exit owns giveBack(key, True).
        on_exit {
            if (listener && (!entered || !entered.getCount())
                    && (called || begun || !(moved ? handOver(key) : submitRest(key, next_ctx)))) {
                giveBack(key, !called);
            }
        }
        if (begun) {
            listener = resume(key, entered, \moved);
            if (moved) {
                begun = False;
                return;
            }
        } else {
            listener = begin(key);
            if (listener && isForSandbox(key) && !SandboxManager::isSandboxed()) {
                # a callback worker of the host: the listener of sandboxed code is called by one of that code
                moved = True;
                return;
            }
        }
        if (!listener) {
            # the loop would raise the exception of a time limit that is over also with nothing to do
            return;
        }
        while (listener) {
            # referenced during the call: another listener can be registered in it
            *object current = listener;
            called = True;
            begun = False;
            try {
                if (entered && entered.getCount()) {
                    entered.dec();
                }
                current.notifyIo();
            } catch (hash<ExceptionInfo> ex) {
                if (entered && entered.getCount()) {
                    # Failed before ownership transferred to makeCalls(); let submitTaskIntern()'s on_exit handle it
                    rethrow;
                }
                # the notifications that arrived meanwhile are not lost
                listener = next(key, \next_ctx, \moved);
                called = False;
                rethrow;
            }
            listener = next(key, \next_ctx, \moved);
            called = False;
            if (!repeat || moved) {
                break;
            }
            if (listener && next_ctx) {
                CallContext cur_ctx = get_call_context();
                if (exists cur_ctx.timeLimitRemainingUs() && isBetterContext(next_ctx, cur_ctx)) {
                    break;
                }
            }
            remove next_ctx;
        }
    }

    #! Creates the trusted capability used to submit follow-up listener tasks without inheriting caller time budgets
    private:internal static *code initSubmitTaskCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                \HttpClientStreamListeners::submitTaskIntern());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Submits the task to the async I/O controller; runs outside any caller time budget when called through
    #! @ref submit_task_call, applying @p ctx so the follow-up runs in the kept notification's context
    /** With @p submitter, the callback workers of the sandboxed code that registered the listener run the task, and
        @ref HttpClientStreamTask gives the stream back if it does not begin the calls
    */
    private:internal static bool submitTaskIntern(HttpClientStreamListeners me, string key, code run,
            *CallContext ctx, Counter entered, *code<nothing(code<nothing()>, bool)> submitter) {
        *HttpClientStreamTaskGuard guard;
        if (!submitter) {
            try {
                guard = new HttpClientStreamTaskGuard(me, key, run, ctx, entered);
            } catch (hash<ExceptionInfo> ex) {
                # the caller still has the stream
                return False;
            }
        }
        code<nothing()> task = nothing sub () {
            try {
                on_exit if (!submitter && entered.getCount()) {
                    *CallContext better = me.takeBetterKept(key, ctx);
                    if (!better || !HttpClientStreamListeners::submitTaskIntern(me, key, run, better, entered)) {
                        me.giveBack(key, True);
                    }
                    # only now: each call here can be refused, this assignment cannot
                    guard.done = True;
                }
                if (ctx) {
                    # as if the kept notification had made the call: under its sandbox and in its time
                    with_call_context(ctx, run);
                } else {
                    run();
                }
            } catch (hash<ExceptionInfo> ex) {
                if (!me.logger) {
                    # the controller reports it
                    rethrow;
                }
                me.logError(key, log_get_masked_exception_summary(ex));
            }
        };
        if (submitter) {
            # a task that replaces the timer makes the calls in the sandbox as well
            HttpClientStreamTask timer(me, key, nothing sub () {
                submitter(run, True);
            }, entered);
            try {
                submitter(nothing sub () {
                    # the timer's closure holds it
                    timer.use();
                    task();
                }, False);
                return True;
            } catch (hash<ExceptionInfo> ex) {
                # there is no timer: the caller still has the stream
                timer.disarm();
                return False;
            }
        }
        bool given_back = False;
        try {
            Qore::AsyncIoController::submitTask(task: task, cancel_callback: sub () {
                me.giveBack(key, True);
                given_back = True;
                guard.done = True;
            });
            return True;
        } catch (hash<ExceptionInfo> ex) {
            # the controller is stopping, or it cannot start a thread for the task
            guard.done = True;
            return given_back;
        }
    }

    #! Has a task of the host's controller make the calls that a dropped timer was to make, or gives the stream back
    /** For @ref HttpClientStreamTask: runs in the thread that drops the timer, outside of the sandbox and of the time
        budget that ended it
    */
    static replaceTimer(HttpClientStreamListeners me, string key, code run, Counter entered) {
        code submit = submit_task_call ?? \HttpClientStreamListeners::submitTaskIntern();
        bool submitted = False;
        on_exit if (!submitted) {
            me.giveBack(key, True);
        }
        submitted = defer_thread_cancel(submit, me, key, run, NOTHING, entered);
    }

    #! Gives the stream of a task back that was refused before it called the listener
    /** For @ref HttpClientStreamTaskGuard: runs in the thread that drops the task
    */
    static taskRefused(HttpClientStreamListeners me, string key, code run, *CallContext ctx, Counter entered) {
        {
            bool submitted = False;
            on_exit if (!submitted) {
                me.giveBack(key, True);
            }
            if (*CallContext better = me.takeBetterKept(key, ctx)) {
                code submit = submit_task_call ?? \HttpClientStreamListeners::submitTaskIntern();
                submitted = defer_thread_cancel(submit, me, key, run, better, entered);
            }
        }
        # after the stream was given back, as with the error of a task that began
        me.logError(key, "TASK-REFUSED: the task was refused or ended before it called the listener, as its sandbox was "
            "stopped or has no time left; the notification stays recorded");
    }

    #! Submits a task that makes the calls that are left; it takes over the stream from the caller
    /** @return @ref True if the task was submitted or gave the stream back; @ref False if the caller still has it
    */
    private bool submitRest(string key, *CallContext ctx) {
        bool sandboxed = SandboxManager::isSandboxed();
        # the task keeps this object
        HttpClientStreamListeners me = self;
        Counter entered(1);
        code<nothing()> run = sub () {
            me.makeCalls(key, True, True, entered);
        };
        if (sandboxed && ctx && submit_task_call) {
            try {
                # Bind the governing sandbox without inheriting the current call's time budget; the task runs
                # bound inside ctx (the kept notification's call context), so the notifier's own sandbox and
                # time limit govern the follow-up
                code bound = defer_thread_cancel(\SandboxManager::bindCall(), run);
                return defer_thread_cancel(submit_task_call, me, key, bound, ctx, entered);
            } catch (hash<ExceptionInfo> ex) {
                return False;
            }
        }
        *code<nothing(code<nothing()>, bool)> submitter = sandboxed ? NOTHING : takeSubmitter(key);
        if (submitter && ctx && submit_task_call && exists ctx.timeLimitRemainingUs()) {
            # the call is left from a notification that sandboxed code made in a limited time: the task makes it in the
            # sandbox of the listener and in that time
            code<nothing()> governed = nothing sub () {
                submitter(run, True);
            };
            return defer_thread_cancel(submit_task_call, me, key, governed, ctx, entered);
        }
        # after a notification of sandboxed code, the task keeps to the time that is left for that code: a timer that is
        # refused as this time has passed must not be replaced by a task of the host
        return defer_thread_cancel(\HttpClientStreamListeners::submitTaskIntern(), me, key, run, NOTHING, entered,
            submitter);
    }

    #! Returns @ref True if @p candidate has more time left than @p current (no time limit beats any timed context)
    private static bool isBetterContext(CallContext candidate, CallContext current) {
        *int cur_rem = current.timeLimitRemainingUs();
        if (!exists cur_rem) {
            return False;
        }
        *int cand_rem = candidate.timeLimitRemainingUs();
        if (!exists cand_rem) {
            return True;
        }
        return cand_rem > cur_rem;
    }

    #! Logs an exception that a listener raised in a task; the caller masks it
    private logError(string key, string masked_error) {
        if (logger) {
            logger.log(LoggerLevel::ERROR, "listener of stream %s: %s", key, masked_error);
        }
    }

    #! Sets the listener of a stream and returns the one before
    private synchronized *object put(string key, object listener, *code<nothing(code<nothing()>, bool)> submitter) {
        *object old = remove listeners{key};
        listeners{key} = listener;
        if (submitter) {
            submitters{key} = submitter;
        } else {
            remove submitters{key};
        }
        remove released{key};
        return old;
    }

    #! Removes all that is recorded for a stream, except for a call in progress, and returns its listener
    private synchronized *object take(string key) {
        remove pending{key};
        remove kept{key};
        remove submitters{key};
        released{key} = True;
        if (released.size() > MaxReleased) {
            remove released{released.firstKey()};
        }
        return remove listeners{key};
    }

    #! Takes a stream for the side of its listener and returns the call that runs a task there
    /** @see @ref makeSubmitter()
    */
    private synchronized *code<nothing(code<nothing()>, bool)> takeSubmitter(string key) {
        sides{key} = exists submitters{key};
        return submitters{key};
    }

    #! Returns @ref True if the stream is taken for a listener of sandboxed code
    private synchronized bool isForSandbox(string key) {
        return sides{key} ?? False;
    }

    #! Returns @ref True if the listener of a stream that is taken belongs to the other side now; call it locked
    private bool hasMoved(string key) {
        return (exists listeners{key}) && ((exists submitters{key}) != (sides{key} ?? False));
    }

    #! Keeps a stream that is taken for the other side
    /** The kept call context stays for a listener of sandboxed code, see @ref takeKept(); the calls of one of the host
        do not use it
    */
    private setMoved(string key) {
        running{key} = False;
        sides{key} = exists submitters{key};
    }

    private synchronized bool isPending(string key) {
        return pending{key} ?? False;
    }

    #! Takes a stream for a call; without a listener, or during a call, the notification is recorded
    private synchronized *object begin(string key) {
        if (exists running{key}) {
            if (!released{key}) {
                running{key} = True;
                CallContext cand = get_call_context();
                *CallContext cur = kept{key};
                if (!cur || isBetterContext(cand, cur)) {
                    kept{key} = cand;
                }
            }
            return;
        }
        *object listener = listeners{key};
        if (!listener) {
            if (!released{key}) {
                pending{key} = True;
            }
            return;
        }
        remove pending{key};
        remove kept{key};
        running{key} = False;
        sides{key} = exists submitters{key};
        return listener;
    }

    #! Returns the listener for a call of a stream that is already taken, or gives the stream back if it has none
    /** When @p entered is given (a follow-up task starting), @c running{key} and @c kept{key} are left intact so a
        better notification that arrived between submission and task start is not lost if this task's call hits its
        limit (at most one extra call if the call succeeds).

        If the listener belongs to the other side now, @p moved is set, and the caller has the stream for handOver().
    */
    private synchronized *object resume(string key, *Counter entered, reference<bool> moved) {
        *object listener = listeners{key};
        if (!listener) {
            leave(key, True);
            if (entered) {
                entered.dec();
            }
            return;
        }
        if (hasMoved(key)) {
            moved = True;
            setMoved(key);
            if (entered) {
                entered.dec();
            }
            return listener;
        }
        if (!entered) {
            running{key} = False;
            remove kept{key};
        }
        return listener;
    }

    #! Takes the call context that is kept for a stream
    private synchronized *CallContext takeKept(string key) {
        return remove kept{key};
    }

    #! Takes a kept notification's context that arrived before a follow-up task started if it has more time left
    #! than @p cur, keeping stream ownership for immediate resubmission
    private synchronized *CallContext takeBetterKept(string key, *CallContext cur) {
        if (!cur || !listeners{key} || released{key} || hasMoved(key)) {
            return;
        }
        *CallContext cand = kept{key};
        if (cand && isBetterContext(cand, cur)) {
            remove kept{key};
            running{key} = False;
            return cand;
        }
    }

    #! Ends a call; returns the listener if it is to be called again, and gives the stream back otherwise
    private synchronized *object next(string key, reference<*CallContext> out_ctx, reference<bool> moved) {
        if (running{key}) {
            *CallContext k = kept{key};
            *object listener = resume(key, NOTHING, \moved);
            if (listener && !moved) {
                out_ctx = k;
            }
            return listener;
        }
        remove kept{key};
        remove running{key};
        remove sides{key};
    }

    #! Gives a stream back; see @ref giveBack()
    /** @param key the stream ID
        @param unserved if @ref True, a call that was to be made was not made
        @param always if @ref True, the stream is given back in any case

        @return @ref True if a call is left and the listener belongs to the other side now: the caller still has the
        stream, for @ref handOver()
    */
    private synchronized bool leave(string key, bool unserved, bool always = False) {
        if ((running{key} || unserved) && !released{key}) {
            if (!always && (exists running{key}) && hasMoved(key)) {
                setMoved(key);
                return True;
            }
            pending{key} = True;
        }
        remove kept{key};
        remove running{key};
        remove sides{key};
        return False;
    }
}

#! The stream of a listener that a timer of sandboxed code is to call; see @ref HttpClientStreamListeners
/** The timer's closure alone holds it.  A timer that does not begin the calls has no other way to tell this: it was
    dropped when its sandbox ended, or it was refused when it was due, for example as the time limit of its sandbox had
    passed while it waited for a worker.  The stream would stay taken, and no notification would be delivered any more

    Its replacement is a task of the controller's task pool, not of the host's callback workers.  It makes the calls
    inside the sandbox and with its limits, and sandboxed code can submit such tasks itself, so that a sandbox whose
    workers are all busy does not move the calls to its listeners to the host
*/
class HttpClientStreamTask {
    private {
        HttpClientStreamListeners listeners;
        string key;
        code run;
        #! not zero until the calls have begun, which take over the stream
        Counter entered;
        bool armed = True;
    }

    constructor(HttpClientStreamListeners listeners, string key, code run, Counter entered) {
        self.listeners = listeners;
        self.key = key;
        self.run = run;
        self.entered = entered;
    }

    destructor() {
        if (armed && entered.getCount()) {
            HttpClientStreamListeners::replaceTimer(listeners, key, run, entered);
        }
    }

    #! Called by the closure, which holds the object by this
    use() {
    }

    #! There is no timer: the stream stays with the caller
    disarm() {
        armed = False;
    }
}

#! The stream of a listener that a task is to call; see @ref HttpClientStreamListeners
/** The task's closure holds it.  A task that is refused when it is called, as the sandbox that governs it was stopped
    or had no time left while the task waited for a thread, runs none of its statements, and its cancel callback is not
    called either; the calls that give the stream back in the task or in the callback can be refused as well.  The
    stream would stay taken, and no notification would be delivered any more
*/
class HttpClientStreamTaskGuard {
    public {
        #! @ref True if the stream was given back, went to another task or stays with the caller
        bool done = False;
    }

    private {
        HttpClientStreamListeners listeners;
        string key;
        code run;
        *CallContext ctx;
        #! not zero until the calls have begun, which take over the stream
        Counter entered;
    }

    constructor(HttpClientStreamListeners listeners, string key, code run, *CallContext ctx, Counter entered) {
        self.listeners = listeners;
        self.key = key;
        self.run = run;
        self.ctx = ctx;
        self.entered = entered;
    }

    destructor() {
        if (!done && entered.getCount()) {
            HttpClientStreamListeners::taskRefused(listeners, key, run, ctx, entered);
        }
    }
}

#! Abstract base class for HTTP client poll operations
/** This class provides the common interface and shared concrete methods for
    HTTP/1.1, HTTP/2, and HTTP/3 client poll operations.

    The poll operation manages the lifecycle of a client connection:
    connecting, reading frames/packets, and dispatching responses via
    Promises (request/response) or Channels (streaming).

    @note The inherited AbstractPollOperation methods (continuePoll, abort, getGoal,
    goalReached, getState) are implemented by concrete subclasses directly.
*/
public class HttpClientPollOperation inherits AbstractPollOperation<auto> {
    public {
        #! Connecting state
        const STATE_CONNECTING = "connecting";
        #! Reading frames/packets state
        const STATE_READING = "reading";
        #! Waiting for socket readability
        const STATE_WAIT_READ = "wait_read";
        #! Connection closed
        const STATE_CLOSED = "closed";

        #! Maximum consecutive empty reads before closing
        const MAX_EMPTY_READS = 100;
    }

    private {
        #! Current state
        string state = STATE_CONNECTING;

        #! Current poll operation (connect, ssl, or multiplex)
        AbstractPollOperation current_op;

        #! Number of active streams
        int active_stream_count = 0;

        #! Lock for stream state access
        Mutex stream_lock();

        #! Error info if an error occurred
        *hash<auto> error_info;

        #! Counter for consecutive empty reads
        int empty_read_count = 0;

        #! Flag set when a response is dispatched during continuePoll()
        bool response_dispatched = False;

        #! Target URL info
        hash<auto> url_info;

        #! Connect timeout
        timeout connect_timeout;

        #! Logger
        *LoggerInterface logger;

        #! Reference to the owning connection (for ready/completion dispatch)
        *HttpClientConnection connection_ref;
    }

    #! Sets the owning connection reference
    /** @param conn the connection that owns this poll operation
        @note Must be called during construction, before any continuePoll(); only the subclass that implements the
        connection's protocol sets it (qore#7544)
    */
    private setConnection(HttpClientConnection conn) {
        connection_ref = conn;
    }

    #! Releases the reference to the owning connection, once the connection is closed (#6286)
    /** The connection holds this operation and the operation holds the connection; the cycle is broken here, so that
        neither outlives the connection's close and keeps the Program of the module alive.  A completion delivered
        after the close finds no connection, which a closed connection does not need.

        @param token the module's token: only the connection clears it, when it is closed, so that other code that
        holds the operation cannot cut the connection's requests off from it (qore#7544)
        @param conn the connection that is closed: the reference is released only if it is this operation's

        @throw PERMISSION-DENIED \a token is not the module's token

        @since HttpClientIo 1.0
    */
    final clearConnection(object token, HttpClientConnection conn) {
        HttpClientIoSocketAccess::check(token);
        # only the connection of this operation releases it, not another connection that returns this operation as
        # its own (qore#7544)
        if (connection_ref !== conn) {
            return;
        }
        # an assignment, not "remove": the assignment invalidates the recursive-reference set that the connection and
        # this operation form, while a removal of the member leaves it stale, so that the operation, which the
        # connection still references, is collected as if the cycle still stood
        connection_ref = NOTHING;
    }

    #! Called when the poll operation completes
    /** Dispatches to the connection's handleCompletion() for deterministic
        result delivery (no closures on the worker thread).
    */
    nothing onComplete(hash<SocketPollResultInfo> result) {
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            conn.handleCompletion(result);
        }
    }

    #! Returns True if the connection is closed
    bool isClosed() {
        string s = state;
        return s == STATE_CLOSED;
    }

    #! Returns True if the connection is ready for requests
    /** Subclasses can override isReadyImpl() to add additional readiness checks
        (e.g., h2c protocol confirmation for plain HTTP).
    */
    bool isReady() {
        string s = state;
        if (s != STATE_READING && s != STATE_WAIT_READ) {
            return False;
        }
        return isReadyImpl();
    }

    #! Hook for subclass-specific readiness checks
    /** Default returns True (no additional checks). Override to add protocol-specific
        readiness conditions (e.g., h2c confirmation for plain HTTP).
    */
    private bool isReadyImpl() {
        return True;
    }


    #! Returns True if an error occurred
    bool hasError() {
        return exists error_info;
    }

    #! Returns error information if an error occurred
    *hash<auto> getError() {
        return error_info;
    }

    #! Returns the socket
    /** Implemented by the C++ base class of each protocol-specific poll operation, which keeps the socket (qore#6772)
    */
    abstract Socket getSocket();

    #! Returns the socket of the connection for the code of this module (qore#7544)
    /** @param access the token of the module's code (not exported)

        @throw PERMISSION-DENIED \a access is not the module's token

        @since HttpClientIo 1.0
    */
    abstract Socket getSocketFor(object access);

    #! Returns the time in microseconds since data was last received on the connection, or -1 if none was received
    /** Implemented by the protocol-specific poll operations

        @since HttpClientIo 1.0
    */
    int getIdleTime() {
        return -1;
    }

    #! Returns the number of active streams
    int getActiveStreamCount() {
        AutoLock al(stream_lock);
        return active_stream_count;
    }

    #! Continues reading without creating a new poll operation
    continueReading() {
        # consult the authoritative C++ state via getState(); the local
        # `state` field is initialized but never advanced for protocols
        # whose state machines live entirely in the C++ peer.
        string actual = getState();
        if (actual != STATE_WAIT_READ) {
            throw "HTTPCLIENT-STATE-ERROR", sprintf("cannot continue reading in state: %y", actual);
        }
        empty_read_count = 0;
        state = STATE_READING;
    }

    #! Cancels a pending request (subclasses must implement)
    abstract cancelRequest(int stream_id);

    #! Internal: sets error state and notifies pending streams
    private setError(string err, string desc) {
        error_info = {
            "err": err,
            "desc": desc,
        };
        state = STATE_CLOSED;
        # the description of the error of a connection can carry a credential: it is logged masked (qore#9272)
        log(LoggerLevel::ERROR, "connection error: %s: %s", err, log_mask_data(desc));
        notifyPendingStreams(error_info);
    }

    #! Internal: notifies all pending streams of an error
    /** Subclasses override to reject Promises and close Channels.
        Default is a no-op (for H3 which uses C++ actions).
    */
    private notifyPendingStreams(hash<auto> err) {
    }

    #! Internal: notifies the connection that the poll operation is ready
    /** Calls connection_ref.onConnectionReady() directly — deterministic
        virtual dispatch, no closures.
    */
    private fireReadyCallback() {
        # read once: the connection's close clears the member from another thread (#6427)
        *HttpClientConnection conn = connection_ref;
        if (conn) {
            try {
                conn.onConnectionReady();
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::ERROR, "onConnectionReady exception: %s", log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (logger) {
            call_function_args(\logger.log(), (level, "HttpClientPollOperation: " + fmt) + argv);
        }
    }
}

} # namespace HttpClientIo
