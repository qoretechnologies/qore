# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore AsyncSocketIoController class definition

/*  AsyncSocketIoController.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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

#! The AsyncSocketIo namespace
/** All public declarations in the %AsyncSocketIo module are defined in this namespace
*/
public namespace AsyncSocketIo {
#! I/O thread commands used internally by the async socket I/O controller
/** These commands are sent to the I/O thread via an internal command queue to control
    its behavior. They are not intended for direct use by application code.
*/
public enum IoCommand : string {
    #! Add a new operation to the I/O thread's poll set
    Add = "add",
    #! Cancel a specific operation identified by socket hash
    Cancel = "cancel",
    #! Cancel all operations belonging to a specific owner
    CancelOwner = "cancel_owner",
    #! Shut down the I/O thread
    Quit = "quit",
    #! Wake the I/O thread to force an immediate re-poll cycle
    Wake = "wake",
}

#! Class for controlling async socket I/O
/** Thin wrapper around the C++ @ref Qore::AsyncIoController class.

    This class delegates all I/O operations to the native C++ implementation while maintaining
    the same public API for backward compatibility.

    @par Single-Controller Architecture
    The process should use a single global controller instance, obtained via
    @ref getGlobalAsyncIoController(). This avoids cross-controller deadlocks that
    can occur when object destructors fire on one controller's I/O thread and cancel
    operations on a different controller. The module creates two shared process-wide
    wrappers at module initialization: trusted code receives the wrapper that holds
    the process-wide controller logger (with \c autostop=True enabled on first trusted
    access), while restricted or sandboxed code receives a second wrapper created
    without a logger that refuses \c setLogger(), so it can neither read a host logger
    nor set one (trusted code is not prevented from writing the inherited
    @ref Logger::LoggerWrapper "LoggerWrapper" member directly through Reflection or a
    subclass; if trusted code sets a logger without \c setLogger(), restricted callers
    can then read it under @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY"; see
    @ref getGlobalAsyncIoController()).

    All higher-level components (\c HttpServerAsyncIo::HttpAsyncSocketIoController,
    \c HttpClientIo::HttpClientConnectionManager) use the global controller by
    default.


    @see Qore::AsyncIoController
    @see getGlobalAsyncIoController()
*/
public class AsyncSocketIoController inherits LoggerWrapper {
    public {
        #! Polling event map
        const PollEventMap = {
            SOCK_POLLIN: "read",
            SOCK_POLLOUT: "write",
            SOCK_POLLIN | SOCK_POLLOUT: "read and write",
        };

        #! Default I/O timeout duration
        const DefaultIoOperationTimeout = 30s;
    }

    #! Creates the object with an explicit autostop flag
    /** @param autostop if @ref True "True", the I/O thread will automatically stop when all
        operations complete (after a grace period); if @ref False "False", the I/O thread runs
        until explicitly shut down; the flag is a setting of the process-wide async I/O controller, which is left
        unchanged for code that is restricted or acts for restricted code: the object then uses the process's setting
        (see @ref sandbox_process_wide_registries)
        @param logger an optional logger for diagnostic output; it is also set as the logger of the process-wide
        async I/O controller, except for code that is restricted or acts for restricted code, and for a logger that
        cannot be published (see trySetControllerLogger()): such a logger is used only by the object, and the reason
        is logged through it at debug level
    */
    constructor(bool autostop, *LoggerInterface logger) : LoggerWrapper(logger) {
        # the autostop flag of the global controller is process-wide: a setting that stores no code (issue #6836,
        # qore#7745)
        if (SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING)) {
            Qore::AsyncIoController::setAutostop(auto_stop: autostop);
        }
        if (logger) {
            setControllerLogger(logger);
        }
    }

    #! Creates the object with autostop disabled by default
    /** @param logger an optional logger for diagnostic output; it is also set as the logger of the process-wide
        async I/O controller, except for code that is restricted or acts for restricted code, and for a logger that
        cannot be published (see trySetControllerLogger()): such a logger is used only by the object, and the reason
        is logged through it at debug level
    */
    constructor(*LoggerInterface logger) : LoggerWrapper(logger) {
        if (logger) {
            setControllerLogger(logger);
        }
    }

    #! Sets the logger of the process-wide controller, unless the caller may not register it
    /** The object keeps the logger for its own messages in any case; the logger is not set for code that is restricted
        or acts for restricted code, nor for code that a sandbox governs if the logger records the provenance of a
        sandbox (qore#7745)
    */
    private:internal setControllerLogger(LoggerInterface logger) {
        *string reason = trySetControllerLogger(logger);
        if (reason) {
            LoggerWrapper::debug("the logger is not set on the global async I/O controller: %s", reason);
        }
    }

    #! Sets a logger on the global async I/O controller if it may be set there, else returns why it was not set
    /** The objects that set the logger that they are given on the process-wide controller as well (the constructors of
        this class, and \c HttpServer) set it with this method, and use a logger that it does not set only for
        themselves.  A logger is not set:
        - if the calling code may not register a logger process-wide: code that is restricted or acts for restricted
          code, and code that a sandbox with an isolation domain governs (qore#7745)
        - if it cannot be published (frozen) as the controller's logger: a logger that reaches an object or code that
          records the provenance of a sandbox, such as an appender that restricted code created, or the restrictions
          of the code that created it, such as an appender that a %Program with restricting parse options created,
          whoever sets it (qore#8245; see @ref Qore::AsyncIoController::setLogger() "AsyncIoController::setLogger()")

        The decision is that of the setter itself: the description of the \c SANDBOX-REGISTRATION-ERROR of
        @ref Qore::AsyncIoController::setLogger() "AsyncIoController::setLogger()" is returned, and a refused
        publication marks nothing as shared.

        @param logger the logger to set

        @return @ref nothing if the logger was set on the controller, or the reason that it was not

        @throw SANDBOX-REGISTRATION-BUSY another thread holds the lock of an object that the logger reaches (the
        publication waits for no lock); the logger was not set: set a logger before other code uses it

        @since AsyncSocketIo 3.0
    */
    static *string trySetControllerLogger(LoggerInterface logger) [dom=PROCESS_CONTROL] {
        # decided without an exception for code that may not register a logger (qore#7745); the logger itself is
        # judged by the setter, which publishes it with the rules of the calling code and marks nothing if it refuses
        # it: a logger that trusted sandboxed code created in Qore::SandboxManager::callDetached() is set if it holds
        # nothing that a sandbox governs (qore#6948, qore#8245)
        if (!SandboxManager::isProcessWideRegistrationAllowedFor(NOTHING)) {
            return "the calling code may not register it process-wide";
        }
        # the setter decides whether the logger can be published: no separate check, which another thread could make
        # stale before the logger is set (qore#8245)
        try {
            Qore::AsyncIoController::setLogger(logger: logger);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "SANDBOX-REGISTRATION-ERROR") {
                return ex.desc;
            }
            rethrow;
        }
    }

    #! Returns information about the controller state
    /** @return a hash with controller state information including thread status, cache size,
        and configuration details
    */
    hash<auto> getInfo() {
        return Qore::AsyncIoController::getInfo();
    }

    #! Returns the number of operations currently in the cache
    /** Useful for testing and verifying that operations have been properly cleaned up.

        @return the number of active poll operations in the controller's cache

        @throw PERMISSION-DENIED code that is sandboxed or acts for sandboxed code cannot call this method, which
        counts the operations of every caller of the process-wide controller (see
        @ref sandbox_process_wide_registries)
    */
    int getCacheSize() {
        return Qore::AsyncIoController::getCacheSize();
    }

    #! Sets the autostop flag
    /** @param autostop if @ref True "True", the I/O thread will automatically stop when all
        operations complete (after a 2-second grace period to avoid unnecessary stop/restart cycles)

        @throw SANDBOX-REGISTRATION-ERROR code that is sandboxed or acts for sandboxed code cannot change the autostop
        flag, which is a setting of the process-wide async I/O controller (see @ref sandbox_process_wide_registries)
    */
    setAutostop(bool autostop = True) [dom=PROCESS_CONTROL] {
        Qore::AsyncIoController::setAutostop(auto_stop: autostop);
    }

    #! Returns the autostop flag
    /** @return @ref True "True" if the I/O thread will automatically stop when all operations
        complete

        @note any code can read the flag, also code that is sandboxed or acts for sandboxed code: it is a setting of
        the process-wide controller that only trusted code can change
    */
    bool getAutostop() {
        return Qore::AsyncIoController::getAutostop();
    }

    #! No-op -- the I/O thread is automatically started on first submit
    start() {
    }

    #! No-op -- stopping the global singleton is unsafe; use cancelByOwner() instead
    stop() {
    }

    #! No-op -- stopping the global singleton is unsafe; use cancelByOwner() instead
    stopClear() {
    }

    #! No-op -- provided for backward compatibility
    waitStop() {
    }

    #! Returns @ref True "True" if the I/O thread is running
    /** @return @ref True "True" if at least one I/O thread is currently active
    */
    bool running() {
        return Qore::AsyncIoController::running();
    }

    #! Waits for the I/O thread to be ready to accept operations
    /** @param to an optional timeout; if not given, waits indefinitely
        @return @ref True "True" if the I/O thread became ready within the timeout
    */
    bool waitReady(*timeout to) {
        return Qore::AsyncIoController::waitReady(timeout_ms: to);
    }

    #! Waits until the I/O thread has processed all currently submitted operations
    /** @param to an optional timeout; if not given, waits indefinitely
        @return @ref True "True" if all operations were processed within the timeout

        @throw ASYNC-IO-ERROR if called from an async I/O controller I/O thread
    */
    bool waitForProcessing(*timeout to) {
        return Qore::AsyncIoController::waitForProcessing(timeout_ms: to);
    }

    #! Submits a socket poll operation to the I/O controller
    /** @param info a hash describing the socket, poll operation, owner, and optional key/goal; a \c stateQueue
        receives the operation's state events (see @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()")
        @param replace if @ref True "True", replaces any existing operation for the same socket

        @return a @ref Qore::Thread::Queue "Queue<hash<SocketPollResultInfo>>" if the operation has a goal,
            otherwise @ref nothing

        @throw CONTROLLER-ADD-ERROR missing required \c sock, \c spop, or \c owner field in \a info
        @throw ASYNC-IO-ERROR the controller rejected the operation; see
        @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()"
    */
    *object<Queue<hash<SocketPollResultInfo>>> submit(hash<SocketPollOperationInfo> info, *bool replace) {
        if (!info.sock) {
            throw "CONTROLLER-ADD-ERROR", sprintf("Missing 'sock' value; got: %y", info);
        }
        if (!info.spop) {
            throw "CONTROLLER-ADD-ERROR", sprintf("Missing 'spop' value; got: %y", info);
        }
        if (!info.owner) {
            throw "CONTROLLER-ADD-ERROR", sprintf("Missing 'owner' value; required for proper shutdown via "
                "cancelByOwner(); got: %y", info);
        }
        return Qore::AsyncIoController::submit(operation_info: info, replace_existing: replace);
    }

    #! Waits for an @ref Qore::EventNotifier "EventNotifier" to be signaled via the I/O thread
    /** Async replacement for the pattern <tt>Socket::poll((&lt;SocketPollInfo&gt;{events:
        SOCK_POLLIN, socket: notifier},), timeout)</tt>, which blocked the caller thread on a
        raw @ref Qore::Socket::poll() "Socket::poll()" syscall.  This method submits a
        @ref NotifierPollOperation to the I/O controller and blocks on the returned
        @ref Qore::Thread::Queue "Queue" — the I/O thread does the fd wait, and the
        caller is woken via CV when the notifier becomes readable or the timeout
        elapses.

        On success the caller should invoke
        @ref Qore::EventNotifier::acknowledge() "acknowledge()" to drain the notifier's fd, matching the @c Socket::poll
        pattern the caller is replacing.

        In a debug build, if a completed wait exceeds \a to by more than two seconds, this method logs a warning.
        When timing data is available, the warning reports the interval from submission to the controller's
        deadline, when it queued the completion relative to that deadline, and how long the waiter took to resume.

        @param notifier the notifier to wait on
        @param to the maximum time to wait; a negative value means wait indefinitely
        @param queue_safety_timeout an @b explicit, opt-in upper bound on the
        Queue wait itself, independent of the controller's per-operation timeout
        \a to.  Normally @ref nothing "nothing": the controller is the authority on timing
        and pushes the completion on goal-reached, timeout, cancellation, or
        error, so a Queue-level timeout would only race with it.  Callers on
        critical, must-not-block paths (e.g. system startup) may pass a positive
        value as a belt-and-suspenders guarantee: if the controller ever fails
        to deliver a completion (a lost-completion bug), the caller is still
        freed instead of blocking forever.  When the safety timeout fires the
        (possibly orphaned) operation is canceled and @ref False is returned.
        @param started called once in the calling thread, after the wait's operation was submitted and before the
        thread waits, with code that ends the wait; an exception raised by \a started cancels the operation and is
        raised to the caller; it must not wait, as the wait's time limit runs already. Any thread can call the code
        that it is given, any number of times, also before the thread waits; the wait then returns @ref False at once,
        unless the notifier was signaled. A call after the wait has no effect. The end of the wait's operation needs a
        callback worker of the controller, so a callback that waits for the calling thread ends the wait in this way
        first (since AsyncSocketIo 3.7)

        @return @ref True if the notifier was signaled within the timeout, @ref False
        if the wait timed out (either the controller's \a to timeout or, when
        given, the explicit \a queue_safety_timeout) or was ended by the code given to \a started

        @throw ASYNC-IO-ERROR the calling thread runs the
        @ref Qore::AbstractPollOperation::continuePoll() "continuePoll()" method of a poll operation of the
        process-wide controller, or is an I/O thread of it (see
        @ref Qore::AsyncIoController::onGlobalIoExecutionPath() "AsyncIoController::onGlobalIoExecutionPath()"): the
        controller runs one such method at a time, so the wait could not end before its time limit; the operation
        returns a poll request for the notifier instead of waiting for it
    */
    bool waitForNotifier(EventNotifier notifier, timeout to = 30s, *timeout queue_safety_timeout,
            *code<nothing(code<nothing()>)> started) {
        # the wait's operation is written in Qore, and the controller runs the continuePoll() methods of such operations
        # one at a time: a wait in one of them would hold every operation of the controller until its limit (qore#9096)
        if (Qore::AsyncIoController::onGlobalIoExecutionPath()) {
            throw "ASYNC-IO-ERROR", "AsyncSocketIoController::waitForNotifier() cannot be called in the "
                "continuePoll() method of a poll operation of the process-wide async I/O controller or in one of its "
                "I/O threads, where the wait cannot end before its time limit; return a poll request for the "
                "notifier instead";
        }
        # the time of the submission, for the timing that a wait that returns long after its timeout reports (debug
        # builds of the library, qore#7694)
        int submit_us = clock_get_monotonic_us();
        NotifierPollOperation op(notifier);
        string owner = sprintf("notifier-wait-%d-%d", gettid(), clock_getmicros());
        object<Queue<hash<SocketPollResultInfo>>> q = submit(<SocketPollOperationInfo>{
            "sock": notifier,
            "spop": op,
            "owner": owner,
            "to": to,
        });
        # True once the code given to started() was called
        bool ended = False;
        if (started) {
            on_error cancelByOwner(owner);
            started(sub () {
                ended = True;
                q.push(<SocketPollResultInfo>{});
            });
        }
        # Pull the completion result (the controller pushes it on goal-reached,
        # timeout, cancellation, or error).  By default use Queue::get() with no
        # timeout — the controller is the authority on timing; an additional
        # Queue-level timeout would only race with it.
        #
        # When an explicit queue_safety_timeout is given (> 0), bound the Queue
        # wait itself as an independent backstop: if the controller never
        # delivers, cancel the orphaned op and report "not signaled" rather
        # than blocking the caller forever.  (Queue::get(0) blocks forever, so
        # a non-positive value is treated as "not given".)
        if (exists queue_safety_timeout && queue_safety_timeout > 0ms) {
            int wait_start = clock_get_monotonic_us();
            try {
                q.get(queue_safety_timeout);
            } catch (hash<ExceptionInfo> ex) {
                if (ex.err != "QUEUE-TIMEOUT") {
                    rethrow;
                }
                # the controller delivers the operation's timeout (to) long before this bound: reaching it means that a
                # completion was lost or late, which is a controller bug (qore#7694)
                log(Qore::Logger::LoggerLevel::WARN, "AsyncSocketIoController::waitForNotifier(): the safety bound of "
                    "%d ms passed after %d ms without a completion from the controller (the operation's own timeout "
                    "was %d ms; owner %y); the operation is canceled", int(queue_safety_timeout),
                    (clock_get_monotonic_us() - wait_start) / 1000, int(to), owner);
                # Controller did not deliver within the explicit safety bound:
                # cancel the (possibly orphaned) operation and treat the wait
                # as timed out / not signaled.
                cancelByOwner(owner);
                return False;
            }
        } else {
            q.get();
        }
        if (ended && !op.goalReached()) {
            cancelByOwner(owner);
            return False;
        }
%ifdef HAVE_LIBRARY_DEBUGGING
        if (to >= 0ms) {
            checkNotifierWaitTiming(owner, submit_us, int(to));
        }
%endif
        return op.goalReached();
    }

%ifdef HAVE_LIBRARY_DEBUGGING
    #! Reports the timing of a wait for a notifier that returned long after its operation's timeout (debug builds only)
    /** The controller records, for the operation of the wait, the deadline that it armed for the operation's timeout
        and the time at which it pushed the operation's completion (dbg_get_async_io_completion_timing(), called by
        name; qore#7694).
        With the time at which the wait returned, they tell a completion that the controller enqueued late (the push
        is long after the armed deadline) from a waiter that was resumed late (the push is on time, the return is
        not), and an operation whose deadline was not armed at the time that it should have been (the armed deadline
        is long after the submission plus the timeout).  All times are on the monotonic clock of the controller

        @param owner the owner that the operation was submitted with
        @param submit_us the time at which the wait submitted the operation
        @param to the operation's timeout in milliseconds
    */
    private:internal checkNotifierWaitTiming(string owner, int submit_us, int to) {
        int return_us = clock_get_monotonic_us();
        # a wait that returns more than 2 s after its timeout is late: a notifier that is signaled returns at once
        int late_ms = (return_us - submit_us) / 1000 - to;
        if (late_ms <= 2000) {
            return;
        }
        # the builtin is registered only in a debug build of the library and belongs to a functional domain that a Program
        # with PO_NO_UNCONTROLLED_APIS does not have, so that a direct call would keep such a Program from loading this
        # module (and a release build from parsing it): it is called by name, in this block that a release build does
        # not parse, and a Program that is not allowed to call it just reports the wait without the timing
        *hash<auto> t;
        try {
            t = call_function("dbg_get_async_io_completion_timing", owner);
        } catch (hash<ExceptionInfo> ex) {
            log(Qore::Logger::LoggerLevel::WARN, "AsyncSocketIoController::waitForNotifier(): a wait with a timeout of "
                "%d ms returned %d ms after its timeout (owner %y); the timing of the controller is not available "
                "(%s)", to, late_ms, owner, log_get_masked_exception_code(ex));
            return;
        }
        if (!t) {
            log(Qore::Logger::LoggerLevel::WARN, "AsyncSocketIoController::waitForNotifier(): a wait with a timeout of "
                "%d ms returned %d ms after its timeout (owner %y); the controller has no timing for the operation",
                to, late_ms, owner);
            return;
        }
        log(Qore::Logger::LoggerLevel::WARN, "AsyncSocketIoController::waitForNotifier(): a wait with a timeout of "
            "%d ms returned %d ms after its timeout (owner %y); the controller armed the deadline %d ms after the "
            "submission and pushed the completion %s, and the waiter returned %d ms after the push",
            to, late_ms, owner, t.armed_deadline_us ? (t.armed_deadline_us - submit_us) / 1000 : -1,
            t.enqueued_us ? sprintf("%d ms after the armed deadline", (t.enqueued_us - t.armed_deadline_us) / 1000)
                : "never",
            t.enqueued_us ? (return_us - t.enqueued_us) / 1000 : -1);
    }
%endif

    #! Cancels the operation with the given Socket's unique hash as the key
    /** @param sock the socket whose operation should be canceled
        @return @ref True "True" if an operation was found and canceled
    */
    bool cancel(Socket sock) {
        return Qore::AsyncIoController::cancel(io_object: sock);
    }

    #! Cancels the operation and closes the socket
    /** Use this when the controller manages the socket lifecycle -- cancels the poll
        operation, then shuts down and closes the socket in C++ (no Qore round-trip).

        @param sock the socket whose operation should be canceled and then closed
        @return @ref True "True" if an operation was found and canceled

        @since Qore 3.0
    */
    bool cancelAndClose(Socket sock) {
        return Qore::AsyncIoController::cancelAndClose(io_object: sock);
    }

    #! Wakes the I/O thread for a specific socket with pending data
    /** @param sock the I/O object whose operation needs re-polling
    */
    wakeSocket(AbstractPollableIoObjectBase sock) {
        Qore::AsyncIoController::wakeSocket(io_object: sock);
    }

    #! Cancels any operation in progress for the given Socket; throws if not found
    /** @param sock the socket whose operation should be canceled

        @return @ref True "True" (always, since an exception is thrown if no operation is found)

        @throw CONTROLLER-CANCEL-ERROR no operation is in progress for the given socket
    */
    bool cancelEx(Socket sock) {
        if (!cancel(sock)) {
            throw "CONTROLLER-CANCEL-ERROR", sprintf("Socket %y has no operation in progress",
                get_object_unique_hash(sock));
        }
        return True;
    }

    #! Cancels the operation with the given custom key
    /** @param key the custom key assigned to the operation via \c SocketPollOperationInfo.key
        @return @ref True "True" if an operation was found and canceled
    */
    bool cancelByKey(string key) {
        return Qore::AsyncIoController::cancelByKey(key: key);
    }

    #! Cancels all operations belonging to a specific owner
    /** @param owner the owner identifier used when the operations were submitted
        @return the number of operations that were canceled
    */
    int cancelByOwner(string owner) {
        return Qore::AsyncIoController::cancelByOwner(owner: owner);
    }

    #! Waits for all pending onComplete/abort callbacks to be processed
    /** Call after cancelByOwner() to ensure all cancelled operation callbacks have been
        delivered before stopping thread pools or destroying resources that the callbacks
        may reference.
    */
    flushCallbacks() {
        Qore::AsyncIoController::flushCallbacks();
    }

    #! Waits for the callbacks of the host, and for those of sandboxed code with one of the given owners
    /** For the end of an object of the host: a callback of a sandbox that has nothing to do with the object and can
        take any time is not waited for; see
        @ref Qore::AsyncIoController::flushHostCallbacks() "AsyncIoController::flushHostCallbacks()"

        @param owners the owner identifiers of the operations and timers of the object

        @since %AsyncSocketIo 3.11
    */
    flushHostCallbacks(*softlist<string> owners) {
        Qore::AsyncIoController::flushHostCallbacks(owners: owners);
    }

    #! Waits for in-flight callbacks tagged with @a owner to drain
    /** Narrowed-scope companion to @ref flushCallbacks() that only waits for callbacks
        whose operations were submitted with the matching @a owner.  Safe to call from
        a per-owner teardown path (e.g. a connection manager's destructor) where the
        global flush would deadlock on unrelated long-running work on the shared
        controller.

        Marks the owner as shutting down for the duration of the wait: any callback
        picked up by a worker while the mark is set is silently discarded.  The mark
        is cleared before return so later submits by a new object reusing the owner
        string are unaffected.

        @param owner the owner identifier to wait for
    */
    flushCallbacksByOwner(string owner) {
        Qore::AsyncIoController::flushCallbacksByOwner(owner: owner);
    }

    #! Sets the logger for the controller
    /** @param logger the logger to use for diagnostic output, or @ref nothing to disable logging

        @throw SANDBOX-REGISTRATION-ERROR code that is restricted or acts for restricted code cannot set or clear the
        logger, which is also the logger of the process-wide async I/O controller (see
        @ref sandbox_process_wide_registries); code that a sandbox governs cannot set a logger that records the
        provenance of a sandbox (create it in Qore::SandboxManager::callDetached())
        @throw SANDBOX-REGISTRATION-BUSY the logger could not be frozen (see
        @ref Qore::AsyncIoController::setLogger() "AsyncIoController::setLogger()"), as a lock of an object that it
        reaches is held by another thread; neither logger was changed
        @throw SANDBOX-REGISTRATION-ERROR the logger cannot be published: it reaches an object or code that records the
        provenance of a sandbox (such as an appender that restricted code created) or the restrictions of the code
        that created it (such as an appender that a %Program with restricting parse options created), whoever sets
        it; neither logger was changed
        @throw ASYNC-CONTROLLER-LOGGER-ERROR the object is the process-wide wrapper that
        @ref getGlobalAsyncIoController() gives restricted callers, which is created without a logger and refuses
        \c setLogger() (restricted callers can neither read a host logger from it nor set a logger on it; trusted
        code is not prevented from writing the inherited @ref Logger::LoggerWrapper "LoggerWrapper" member directly
        through Reflection or a subclass, and if trusted code sets a logger without \c setLogger(), restricted
        callers can then read it under @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY")

        @note the logger's own configuration is frozen when it is first set (see
        @ref Qore::AsyncIoController::setLogger() "AsyncIoController::setLogger()"): the logger and the appenders,
        layouts and filters that it reaches then; code that is restricted or acts for restricted code and is given them
        can log through them, but cannot change, copy, serialize or delete them.  Set a logger before other code uses
        it
    */
    setLogger(*LoggerInterface logger) [dom=PROCESS_CONTROL] {
        # the calling code is checked before the logger is changed: the logger of the global controller is
        # process-wide (qore#7745); the logger itself is checked by its publication below, which marks nothing as
        # shared if it is refused (a registration of the logger here would mark its graph first: qore#8245)
        SandboxManager::checkProcessWideRegistrationOf("set the logger of the async I/O controller", NOTHING);
        # restricted code may read the members of the wrapper that it gets, so setLogger() refuses to attach a
        # logger to it (qore#8816)
        if (self == GlobalAsyncIoControllerHolder::restricted_controller) {
            throw "ASYNC-CONTROLLER-LOGGER-ERROR", "the process-wide async I/O controller wrapper of restricted "
                "callers cannot have a logger";
        }
        # the logger is published (frozen) as the logger of the global controller before this object keeps it, so
        # that a refused publication leaves both loggers as they were (qore#8245)
        Qore::AsyncIoController::setLogger(logger: logger);
        LoggerWrapper::setLogger(logger);
    }

    # process-wide registry getter (qore#8245)
    #! Returns the logger that the methods of LoggerWrapper log through and change the level of
    /** The process-wide wrapper (see @ref getGlobalAsyncIoController()) has no logger for code that is sandboxed or
        acts for sandboxed code, which therefore can neither log through the logger that trusted code set nor change
        its level (issue #7666)
    */
    private *LoggerInterface getLogger() {
        if (SandboxManager::isSharedObject(self) && !SandboxManager::isProcessWideRegistrationAllowed()) {
            return;
        }
        return LoggerWrapper::getLogger();
    }

    #! Returns @ref True if the passed logger is the logger used to log, @ref False if not
    /** For code that is sandboxed or acts for sandboxed code, the process-wide wrapper has no logger (issue #7666);
        such code can only compare a logger that it already holds, through the base class method, but it can neither
        get, use nor change the logger
    */
    bool isLogger(LoggerInterface logger) {
        if (SandboxManager::isSharedObject(self) && !SandboxManager::isProcessWideRegistrationAllowed()) {
            return False;
        }
        return LoggerWrapper::isLogger(logger);
    }

    #! A copy of the process-wide wrapper that code that is sandboxed or acts for sandboxed code makes has no logger
    /** The copy is not shared, so it would otherwise give its caller the logger that trusted code set on the
        process-wide wrapper (issue #7666).  The class clears the member itself: the copy keeps the provenance of the
        process-wide wrapper and is not the caller's (see @ref sandbox_object_ownership), so the setter, which
        accepts only the owner of the object, would refuse it
    */
    copy(AsyncSocketIoController old) {
        if (SandboxManager::isSharedObject(old) && !SandboxManager::isProcessWideRegistrationAllowed()) {
            # LoggerWrapper's logger member is private:hierarchy, so the subclass resets it directly
            self.logger = NOTHING;
        }
    }

    #! Sets the maximum number of callback and task worker threads
    /** Controls concurrency for callbacks dispatched off the I/O thread and for
        @ref submitTask() work.  The default value of \c 0 auto-sizes to
        \c hardware_concurrency() * 4 capped at 512, with a fallback of 4.

        This setting takes effect when the underlying worker pool is next created.

        @param max_workers maximum worker count; \c 0 means automatic sizing

        @throw SANDBOX-REGISTRATION-ERROR code that is sandboxed or acts for sandboxed code cannot change the maximum
        number of workers, which is a setting of the process-wide async I/O controller (see
        @ref sandbox_process_wide_registries)
    */
    setMaxCallbackWorkers(int max_workers = 0) [dom=PROCESS_CONTROL] {
        Qore::AsyncIoController::setMaxCallbackWorkers(max_workers: max_workers);
    }

    #! Submits a task to the controller's callback thread pool for execution
    /** This is a convenience method for running arbitrary code on the thread pool without
        associating it with a socket poll operation.

        @param task the closure or call reference to execute on a thread pool worker
        @param cancel an optional closure or call reference to call if the task is canceled
        (e.g., during controller shutdown), or if the end of the process refuses it, in which case it is called in
        the calling thread before the \c ASYNC-IO-SHUTDOWN-ERROR exception is raised

        @throw INVALID-FUNCTION-ACCESS a caller that may not control threads passed code that is not its own module's;
        see @ref Qore::AsyncIoController::submitTask() "AsyncIoController::submitTask()"
    */
    submitTask(code<nothing()> task, *code<nothing()> cancel) {
        Qore::AsyncIoController::submitTask(task: task, cancel_callback: cancel);
    }

    #! Adds a timer that fires at the given deadline
    /** When the deadline is reached, the runtime automatically dispatches \a callback to
        a worker thread in the async-I/O controller's dispatcher pool — the closure is
        @b not invoked on the I/O thread, so it is free to block, acquire locks, or perform
        Qore-level I/O.

        For non-callable \c user_data (numbers, strings, hashes, …) see
        @ref Qore::AsyncIoController::setTimerCallback() "AsyncIoController::setTimerCallback()";
        when installed, that single callback receives a
        @ref Qore::TimerEventInfo "hash<TimerEventInfo>" for each fire.  With no callback installed, non-callable
        \c user_data is silently dropped.

        @param deadline the absolute time when the timer should fire
        @param callback the closure to call when the timer fires

        @return the unique timer ID that can be passed to cancelTimer() to cancel the timer

        @par Module Code and Restricted Callers
        For a caller that may not control threads (a plugin of a host application, for example, may have
        @ref Qore::PO_NO_THREAD_CONTROL "PO_NO_THREAD_CONTROL"), only code of a %Program that may is accepted: a
        module's own closures and methods qualify, while the caller's own closure, or a method that a class of the
        caller overrides, is refused with \c INVALID-FUNCTION-ACCESS, whose description gives the reason, for example
        <em>the callback's Program does not allow thread control (PO_NO_THREAD_CONTROL)</em>; see
        @ref Qore::AsyncIoController::addTimer() "AsyncIoController::addTimer()"

        @throw INVALID-FUNCTION-ACCESS a caller that may not control threads passed code that is not its own module's
    */
    int addTimer(date deadline, code<nothing()> callback) {
        return Qore::AsyncIoController::addTimer(deadline, callback);
    }

    #! Adds an owner-tagged timer that fires at the given deadline
    /** Identical to @ref addTimer "addTimer(date, code)" but tags the timer's callback dispatch with \a owner so a
        teardown path can deterministically discard still-queued callbacks of the owner and drain any callback that
        has already been claimed by a worker or is in progress via @ref flushCallbacksByOwner() (in addition to
        cancelling timers that have not yet started executing with @ref cancelTimer()).  Use this for
        watchdog/heartbeat timers whose callback closes over an object that may be destroyed while the timer is in
        flight.

        @param deadline the absolute time when the timer should fire
        @param callback the closure to call when the timer fires
        @param owner the owner identifier to tag the callback dispatch with (so it is drainable via
        @ref flushCallbacksByOwner())

        @return the unique timer ID that can be passed to cancelTimer() to cancel the timer

        @par Module Code and Restricted Callers
        For a caller that may not control threads (a plugin of a host application, for example, may have
        @ref Qore::PO_NO_THREAD_CONTROL "PO_NO_THREAD_CONTROL"), only code of a %Program that may is accepted: a
        module's own closures and methods qualify, while the caller's own closure, or a method that a class of the
        caller overrides, is refused with \c INVALID-FUNCTION-ACCESS, whose description gives the reason, for example
        <em>the callback's Program does not allow thread control (PO_NO_THREAD_CONTROL)</em>; see
        @ref Qore::AsyncIoController::addTimer() "AsyncIoController::addTimer()"

        @param cancel_callback optional code run when the module cleanup cancels the timer at the end of the process;
        see @ref Qore::AsyncIoController::addTimer() "AsyncIoController::addTimer()"

        @throw INVALID-FUNCTION-ACCESS a caller that may not control threads passed code that is not its own module's
    */
    int addTimer(date deadline, code<nothing()> callback, string owner, *code<nothing()> cancel_callback) {
        return Qore::AsyncIoController::addTimer(deadline, callback, owner, cancel_callback);
    }

    #! Adds a timer that fires after the given delay, measured on the monotonic clock
    /** As @ref addTimer "addTimer(date, code)", but the timer fires when \a delay has passed since the call: a step
        of the system clock does not move it, as it moves a timer added for @ref Qore::now_us() "now_us()" plus an
        interval; use it for heartbeat, idle, retry and timeout timers

        @par Example:
        @code{.py}
int timer_id = controller.addTimerDelay(1s, sub () { checkConnection(); });
        @endcode

        @param delay the time after which the timer fires; zero or a negative value fires it at once
        @param callback the closure to call when the timer fires

        @return the unique timer ID that can be passed to cancelTimer() to cancel the timer

        @par Module Code and Restricted Callers
        As for @ref addTimer "addTimer(date, code)"; see
        @ref Qore::AsyncIoController::addTimerDelay() "AsyncIoController::addTimerDelay()"

        @throw INVALID-FUNCTION-ACCESS a caller that may not control threads passed code that is not its own module's

        @since AsyncSocketIo 3.0
    */
    int addTimerDelay(timeout delay, code<nothing()> callback) {
        return Qore::AsyncIoController::addTimerDelay(delay, callback);
    }

    #! Adds an owner-tagged timer that fires after the given delay, measured on the monotonic clock
    /** As @ref addTimerDelay "addTimerDelay(timeout, code)", with the callback dispatch tagged with \a owner as with
        @ref addTimer "addTimer(date, code, string)"

        @param delay the time after which the timer fires; zero or a negative value fires it at once
        @param callback the closure to call when the timer fires
        @param owner the owner identifier to tag the callback dispatch with (so it is drainable via
        @ref flushCallbacksByOwner())

        @return the unique timer ID that can be passed to cancelTimer() to cancel the timer

        @param cancel_callback optional code run when the module cleanup cancels the timer at the end of the process;
        see @ref Qore::AsyncIoController::addTimer() "AsyncIoController::addTimer()"

        @throw INVALID-FUNCTION-ACCESS a caller that may not control threads passed code that is not its own module's

        @since AsyncSocketIo 3.0
    */
    int addTimerDelay(timeout delay, code<nothing()> callback, string owner, *code<nothing()> cancel_callback) {
        return Qore::AsyncIoController::addTimerDelay(delay, callback, owner, cancel_callback);
    }

    #! Cancels a pending or dispatched-but-not-yet-started timer
    /** @param timer_id the timer ID returned by addTimer()
        @return @ref True "True" if the timer was found and canceled — either before it fired or after it fired while
        its callback was still queued or not yet claimed by a callback worker (in which case its callback will not
        run); @ref False "False" if the timer was not found, had already been claimed by a callback worker to run, or
        cannot be canceled by the caller (see
        @ref Qore::AsyncIoController::cancelTimer() "AsyncIoController::cancelTimer()")
    */
    bool cancelTimer(int timer_id) {
        return Qore::AsyncIoController::cancelTimer(timer_id: timer_id);
    }

}

# process-wide registry getter (qore#8245)
#! Returns the global async I/O controller singleton
/** The two shared Qore wrappers are created when the module is initialized; the underlying C++ singleton
    is created and managed by libqore (with \c autostop=True enabled when trusted code first calls this
    function).

    All async I/O components should use this singleton rather than creating their
    own controller instances. This single-controller architecture eliminates
    cross-controller deadlocks.

    The function returns one of two process-wide wrappers, which the module creates when it is initialized and
    marks as shared by every %Program (see @ref Qore::SandboxManager::shareObject() "SandboxManager::shareObject()";
    issue #8816); neither is allocated or transferred per call:
    - trusted code gets the wrapper whose logger (see @ref AsyncSocketIoController::setLogger()) it sets, which is
      also the logger of the process-wide controller
    - code that is sandboxed or acts for sandboxed code gets a second wrapper created without a logger:
      setLogger() raises \c SANDBOX-REGISTRATION-ERROR for such code and \c ASYNC-CONTROLLER-LOGGER-ERROR for
      trusted code on this wrapper, so restricted callers can neither read a host logger from it (also not in
      the private members of the wrapper through a subclass, which the shared-object rules do not refuse under
      @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY") nor set a logger on it (trusted code is not prevented from
      writing the inherited @ref Logger::LoggerWrapper "LoggerWrapper" member directly through Reflection or a
      subclass; if trusted code sets a logger without \c setLogger(), restricted callers can then read it under
      @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY")

    Such code calls the methods that pass operations to the controller (see @ref sandbox_process_wide_registries);
    as the wrapper is shared, it can neither write its members (also through a subclass or with Reflection), nor
    delete or serialize it (\c SHARED-OBJECT-ERROR).  If trusted code gives its own wrapper to such code, the logging
    and level methods of the wrapper see no logger for it and @ref AsyncSocketIoController::isLogger() "isLogger()"
    returns @ref False "False" for it, but its private members are then not hidden from it under
    @ref Qore::QSEL_CODE_SAFETY "QSEL_CODE_SAFETY".

    @return the process-wide AsyncSocketIoController singleton

    @throw SANDBOX-ACCESS-ERROR code that is sandboxed or acts for sandboxed code called the function while the
    wrapper of restricted callers is not marked as shared (the module was initialized by code that may not mark
    objects as shared); the wrapper is then not given to such code, as nothing would keep one restricted caller from
    changing it for the others

    @see AsyncSocketIoController
*/
public synchronized AsyncSocketIoController sub getGlobalAsyncIoController() {
    # the controller is created when the module is initialized, for no caller (issue #6996)
    if (!SandboxManager::isProcessWideRegistrationAllowed()) {
        # restricted code gets the loggerless wrapper, as it can read the private members of the wrapper
        # under code safety, and only while it is shared: the shared-object rules keep such code from changing it
        # (issues #6836, #7666, #8816)
        AsyncSocketIoController restricted = GlobalAsyncIoControllerHolder::restricted_controller;
        if (!SandboxManager::isSharedObject(restricted)) {
            throw "SANDBOX-ACCESS-ERROR", "the process-wide async I/O controller is not shared with sandboxed code: "
                "it was not created by trusted code";
        }
        return restricted;
    }
    if (!globalController) {
        globalController = GlobalAsyncIoControllerHolder::controller;
    }
    # autostop is enabled when the wrapper is first returned to trusted code, as when it was created here: a
    # process-wide setting that restricted code does not change
    if (!globalAutostopSet) {
        Qore::AsyncIoController::setAutostop(auto_stop: True);
        globalAutostopSet = True;
    }
    return globalController;
}

#! Holds the process-wide controller wrappers, which are created for every caller, not for the caller that needs
#! them first (issue #6996): one for trusted callers and one created without a logger (refusing setLogger()) for
#! restricted callers (issue #8816)
/** An object that library code creates while it serves a restricted caller runs its code for that caller (its
    provenance): the process-wide controller is shared by every caller, so it is created when the module is
    initialized, which is not a call by any caller; the constructor used changes no process-wide setting.  It is
    marked as shared by every Program (see @ref Qore::SandboxManager::shareObject() "SandboxManager::shareObject()"),
    so that code that is sandboxed or acts for sandboxed code cannot change its state (its logger) if it obtains it
    (issue #7666)
*/
class GlobalAsyncIoControllerHolder {
    public {
        #! the process-wide controller wrapper of trusted callers
        static AsyncSocketIoController controller = GlobalAsyncIoControllerHolder::create();

        #! the process-wide controller wrapper of restricted callers, created without a logger and refusing
        #! setLogger() (issue #8816)
        static AsyncSocketIoController restricted_controller = GlobalAsyncIoControllerHolder::create();
    }

    #! Creates the process-wide controller and marks it as shared when trusted code creates it
    private:internal static AsyncSocketIoController create() {
        AsyncSocketIoController ctrl();
        if (SandboxManager::createsSharedObjects()) {
            # this class's code vouches for no member of the controller, which is not of this class: a check of a
            # published value that reaches it reads all of its members (qore#8992)
            SandboxManager::shareObject(ctrl, False);
        }
        return ctrl;
    }
}

our *AsyncSocketIoController globalController;
#! True once getGlobalAsyncIoController() enabled autostop for trusted code
our bool globalAutostopSet;
}
