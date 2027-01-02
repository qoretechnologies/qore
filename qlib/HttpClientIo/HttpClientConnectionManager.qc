# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file HttpClientConnectionManager.qc Unified connection pool with protocol auto-selection

/* HttpClientConnectionManager.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! Internal: async happy-eyeballs race state (module-private; not a public API)
/** Holds the in-flight H3/H2 (and, after an ALPN refusal of HTTP/2, H1)
    candidates and phase for a single brand-new pool key while the race of
    @ref HttpClientConnectionManager::acquireConnectionAsync() runs.

    Exactly one @ref AsyncRace exists per pool key at a time (serialized by the
    manager's @c async_race_lock).  The caller that starts the race takes its first step; from then on the manager
    drives the race to its end on callback workers of its I/O controller, and the callers only wait for it
    (@ref waiters; qore#8913).  The race ends on a win (its winner is pooled), when no candidate connected or its bound
    passed, when it is abandoned (@c abandonAsyncHEByKey()), or when the manager is closed; its outcome is then
    recorded on each candidate and every waiter is notified.
*/
class AsyncRace {
    public {
        #! The HTTP/3 (QUIC) candidate (always present once the race starts)
        Http3ClientConnection h3conn;

        #! The HTTP/2 (TCP/TLS) candidate (created when the race enters "race")
        *Http2ClientConnection h2conn;

        #! The HTTP/1.1 (TCP/TLS) candidate, started as soon as the server refused HTTP/2 via ALPN
        *Http1ClientConnection h1conn;

        #! Controller stagger-timer id (NOTHING once fired/cancelled)
        *int stagger_timer_id;

        #! Controller race recheck timer id (NOTHING once fired/cancelled)
        *int race_recheck_timer_id;

        #! Race phase: "stagger" (H3-only head start) or "race" (H3 + H2)
        string phase = "stagger";

        #! When the race started (diagnostics)
        date started;

        #! Parsed URL info used to build the H2 candidate
        hash<auto> url_info;

        #! The endpoint key of the pool (see getEndpointKey())
        string key;

        #! Set by the stagger-timer callback when the head-start elapsed
        bool stagger_fired = False;

        #! The notifier of the race: registered on every candidate, and signaled by the race's timers
        /** The manager's watch of the race (@ref HttpClientRaceWatchOperation) polls it; each signal takes a step of
            the race
        */
        EventNotifier race_notifier();

        #! The notifiers of the callers that wait for the race; each is notified once, when the race ends
        list<EventNotifier> waiters = ();

        #! The bound of the race on the monotonic clock in microseconds
        /** The connect timeout plus @ref HttpClientConnectionManager::AsyncQueueSafetyGraceMs from the start of the
            race, or from the start of its HTTP/1.1 candidate
        */
        int race_deadline;

        #! @ref True while the manager drives the race: it is watched, and counted in the manager's in-flight calls
        bool driven = False;

        #! The sequence number of the race's last watch
        int watch_seq = 0;

        #! The sequence number of the last watch whose step ran (by its completion or by its safety timer)
        int stepped_seq = 0;

        #! The safety timer of the race's last watch, if armed
        *int safety_timer;

        #! The claim of the creation of the key that this race took, if any (released on teardown)
        int creating_claim = 0;

        #! Starts the later candidates with the policy of the code that started the race, if it has one (qore#9806)
        /** See HttpClientConnectionManager::newRaceCall()
        */
        *code race_call;
    }
}

#! A request that waits for a place of the limit of connections per host held by creations in progress; module-private
/** See HttpClientConnectionManager::single_waiters (qore#8933).  Its state changes only under the write lock of the
    manager's pool and the lock of the object, so that the manager reads it under either; the request waits under the
    lock of the object only, with none of the manager's locks held.
*/
class HttpClientSlotWaiter {
    public {
        #! The request waits
        const Waiting = 0;
        #! A creation that ended gave the request its place of the limit, counted for the request from then on
        const Granted = 1;
        #! The request was woken to check the pool again: no creation is left, or the manager is shutting down
        const Released = 2;
    }

    private:internal {
        Mutex m();
        Condition cond();
        int state = Waiting;
    }

    #! Sets the state of a waiting request and wakes it; the caller holds the write lock of the manager's pool
    settle(int state) {
        AutoLock al(m);
        @assert(self.state == Waiting);
        self.state = state;
        cond.signal();
    }

    #! Returns the state; the caller holds the write lock of the manager's pool
    int getState() {
        AutoLock al(m);
        return state;
    }

    #! Waits until the request is settled or the time runs out
    /** @param timeout_ms the bound of the wait; 0 or less for none

        @return the state: @ref Waiting if the time ran out
    */
    int wait(int timeout_ms) {
        AutoLock al(m);
        if (timeout_ms <= 0) {
            while (state == Waiting) {
                cond.wait(m);
            }
            return state;
        }
        int end_us = clock_get_monotonic_us() + timeout_ms * 1000;
        while (state == Waiting) {
            int left_us = end_us - clock_get_monotonic_us();
            if (left_us <= 0 || cond.wait(m, (left_us + 999) / 1000) == ETIMEDOUT) {
                break;
            }
        }
        return state;
    }
}

#! The wait of a request at the limit of connections for connections that its sandbox cannot decide on; module-private
/** The connections are still being made for code under another sandbox, so their addresses are not known yet (see
    HttpClientConnectionManager::reserveAtLimitLocked(); qore#10221).  The notifier is signaled when one of them is made
    or has failed; the request then scans the pool again.  The request uses the connections for nothing else, so they
    are given to nobody.
*/
class HttpClientUndecidedWait {
    public {
        #! Signaled when the wait ends
        EventNotifier notifier();
    }

    private:internal {
        list<HttpClientConnection> conns;
    }

    #! Registers the notifier with each of the connections, of which there is at least one
    constructor(list<HttpClientConnection> conns) {
        @assert(conns);
        self.conns = conns;
        foreach HttpClientConnection conn in (conns) {
            if (!conn.registerReadyNotifier(notifier)) {
                # settled meanwhile
                notifier.notify();
                break;
            }
        }
    }

    #! Returns True while all of the connections are still being made
    bool isPending() {
        foreach HttpClientConnection conn in (conns) {
            if (conn.getConnectionState() != HttpClientConnectionState::Connecting) {
                return False;
            }
        }
        return True;
    }

    #! Returns the protocol of the first connection
    string getProtocol() {
        return conns[0].getProtocol();
    }
}

#! The masking logger of a connection manager (see HttpClientConnectionManager::addLogMask())
/** The manager changes its logger and masks when its own caller checks allow it: a registration ID copies or removes a
    mask with no caller check (HttpClientConnectionManager::copyLogMask(), HttpClientConnectionManager::removeLogMask()),
    so these changes do not depend on the caller as those of MaskingLoggerWrapper do.  The connections, streams and poll
    operations of the manager keep the object, so the setters require the key that the manager created it with, which
    only the manager has.
*/
class HttpClientLogMasker inherits Logger::MaskingLoggerWrapper {
    private:internal {
        #! The key that the setters require
        string key;
    }

    #! Creates the object with the key that its setters require
    constructor(string key) : Logger::MaskingLoggerWrapper() {
        self.key = key;
    }

    #! Refuses: the logger of the object is set only by the manager (setLoggerIntern())
    /** @throw HTTP-CLIENT-LOG-MASK-ERROR always
    */
    setLogger(*LoggerInterface logger) {
        throw "HTTP-CLIENT-LOG-MASK-ERROR", "the masking logger of a connection manager is changed only by the "
            "manager";
    }

    #! Refuses: the masks of the object are set only by the manager (setMasksIntern())
    /** @throw HTTP-CLIENT-LOG-MASK-ERROR always
    */
    setMasks(*list<code<string(string)>> masks) {
        throw "HTTP-CLIENT-LOG-MASK-ERROR", "the masking logger of a connection manager is changed only by the "
            "manager";
    }

    #! Sets the logger, without a caller check, if @a key is the key of the object
    setLoggerIntern(string key, *LoggerInterface logger) {
        checkKey(key);
        self.logger = logger;
    }

    #! Returns the logger, without a caller check, if @a key is the key of the object
    *LoggerInterface getLoggerIntern(string key) {
        checkKey(key);
        return self.logger;
    }

    #! Sets the masks, without a caller check, if @a key is the key of the object
    setMasksIntern(string key, *list<code<string(string)>> masks) {
        checkKey(key);
        replaceMasks(masks);
    }

    #! Throws an exception if @a key is not the key of the object
    private:internal checkKey(string key) {
        if (key != self.key) {
            throw "HTTP-CLIENT-LOG-MASK-ERROR", "the masking logger of a connection manager is changed only by the "
                "manager";
        }
    }
}

#! The number of the counted calls of each connection manager that the current thread is inside of
/** Kept by HttpClientInFlightCalls::enter() and HttpClientInFlightCalls::leave() under the key of the manager's
    counter, so that the drain of HttpClientConnectionManager::closeAll() does not wait for the calls that its own
    thread is inside of (qore#8913); module-private
*/
thread_local *hash<string, int> http_client_manager_thread_calls;

#! The number of the deferred-log sections that the current thread is inside of; module-private
/** See HttpClientDeferredLog (qore#8913).  It is declared before http_client_manager_deferred_logs, so that the
    variables of a Program are destroyed in this order (in the order of their declaration): once the list cannot be
    assigned, neither can the depth, so a section is never entered again after its list could not be cleared, and
    the messages of that list are not passed on twice (see HttpClientDeferredLog::deliverPending())
*/
thread_local *int http_client_manager_deferred_log_depth;

#! The logger calls that the current thread made in its deferred-log sections, in their order; module-private
/** See HttpClientDeferredLog (qore#8913)
*/
thread_local *list<hash<HttpClientDeferredLogCall>> http_client_manager_deferred_logs;

#! The manager that setLogger() gives a logger on this thread without the check of its caller; module-private
/** The unique hash of the manager, set only by the closure of HttpClientConnectionManager::getLoggerChangePass() while
    it runs the logger change of a client that created the manager for itself, and taken by
    HttpClientConnectionManager::setLogger() for its own call (qore#9655)
*/
thread_local *string http_client_manager_logger_pass;

#! @ref True while the thread makes a request with the \c hide_target option; module-private
/** See HttpClientRequestOptions::hide_target; set only by HttpClientConnectionManager::requestHiddenIntern(), and read
    by http_client_diagnostic_target()
*/
thread_local *bool http_client_target_hidden;

#! The reason recorded for a connection that the checkout scan of getConnection() evicts; module-private
const CheckoutEvictionReason = "it was evicted at checkout (closed, failed, idle or too old)";

#! The exceptions of a direct logger call on the path of a connection that is handed out that end the acquisition;
#! module-private
/** A cancellation of the thread, an interrupt of its %Program, or a limit of its sandbox, raised by the logger for a
    message that the manager logs at once (not deferred: the delivery of deferred messages discards every exception of
    the logger, see HttpClientDeferredLog) while it records, closes or logs around a connection whose stream it reserved
    for its caller: the reservation is released and the error is raised, as the caller was told to stop; any other
    exception of the logger there is reported, and the connection is handed out (qore#9128)
*/
const HttpClientHandOutStopErrors = {
    "THREAD-CANCELLED": True,
    "PROGRAM-INTERRUPTED": True,
    "SANDBOX-TIMEOUT": True,
    "SANDBOX-MEMORY-LIMIT": True,
};

#! A logger call deferred until the current thread leaves its deferred-log sections; module-private
hashdecl HttpClientDeferredLogCall {
    #! The object called: the masking logger of a connection manager
    LoggerInterface logger;
    #! The method called
    string method;
    #! The arguments of the call
    list<auto> args = ();
}

#! The deferred-log sections of a thread, in which the logging of a connection manager is deferred; module-private
/** A connection manager holds its locks (its manager locks: the lock of its pool, of its races, of its creation claims,
    ...) in deferred-log sections: it takes them with lock(), readLock() or writeLock() and releases them with unlock(),
    readUnlock() or writeUnlock() in an \c on_exit block, and the steps of its races (async races, and the races that
    went on in the background) run in a section of their own (enter() and leave()).  The messages that the manager, its
    connections and its streams log in a section are kept, in their order, and passed to the manager's logger when the
    thread leaves its outermost section, after the lock is released, or before the thread waits on a Condition in the
    section (wait()).  So the code of the logger (its appenders and filters, the log masks of the manager) never runs
    under a lock of the manager, and can call the manager, including closeAll(), or delete it (qore#8913).

    The messages are passed on in \c on_exit blocks, not in destructors, so that a cancellation of the thread ends a
    logger that blocks as anywhere else, except in the cleanups that the manager runs with the cancellation of the
    thread deferred.  The level methods of the logger (as \c isEnabledFor()) are called at once.  Every exception that
    the logger raises for a deferred message is discarded, as the work that logged the message has been done by then,
    and the delivery is not a cancellation point itself: an exception raised in its place would replace the result of
    the work (a connection taken from the pool with a stream reserved for its caller) and leak it.  A cancellation of
    the thread, an interrupt of its Program or a limit of its sandbox that the logger raises stays pending, and is
    raised at the next cancellation point of the thread, which the manager's own code handles; a message after it for
    which the logger reaches a cancellation point of its own is lost, as the logger raises it again there.  A deferred
    message is passed on later than it was logged, so its event has the time of its delivery, and the messages of two
    sections of different threads can reach the logger in another order than they were logged.

    The state of a thread is kept in thread-local variables.  When they can no longer be assigned (\c DESTRUCTOR-ERROR:
    the thread is ending, or the variables of the Program were destroyed, as when a connection manager is deleted in the
    cleanup of the modules at the end of the process), the thread enters no section and logs at once.  The messages that
    it kept before are passed on once: when it leaves its outermost section, or, if a section cannot be left, then (if
    they can be taken; possibly under a lock of the manager); they are dropped if neither the section can be left nor
    their list cleared.
*/
class HttpClientDeferredLog {
    #! Enters a deferred-log section of the current thread
    /** Enters none if the thread-local variables of the thread can no longer be assigned (see the class)
    */
    static enter() {
        try {
            http_client_manager_deferred_log_depth = (http_client_manager_deferred_log_depth ?? 0) + 1;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
        }
    }

    #! Leaves a deferred-log section of the current thread; passes the deferred messages on when it was the outermost
    /** Raises no exception of the logger (see deliverPending())
    */
    static leave() {
        # no section was entered when the variables of the thread could no longer be assigned
        if (!http_client_manager_deferred_log_depth) {
            return;
        }
        try {
            if (--http_client_manager_deferred_log_depth > 0) {
                return;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
            # the section cannot be left; the thread logs at once from now on (see add()); the messages kept before
            # are passed on now, also if an outer section is still entered, if they can be taken: the depth stays,
            # so a list that cannot be cleared would be passed on again at every later leave()
            HttpClientDeferredLog::deliverPending(True);
            return;
        }
        HttpClientDeferredLog::deliverPending();
    }

    #! Returns @ref True if the current thread is inside a deferred-log section
    static bool active() {
        return http_client_manager_deferred_log_depth > 0;
    }

    #! Keeps a logger call of the current thread until it leaves its outermost deferred-log section
    /** @return @ref False if the call cannot be kept, as the variables of the thread can no longer be assigned: the
        caller makes it at once
    */
    static bool add(LoggerInterface logger, string method, list<auto> args) {
        try {
            push http_client_manager_deferred_logs, <HttpClientDeferredLogCall>{
                "logger": logger,
                "method": method,
                "args": args,
            };
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
            return False;
        }
        return True;
    }

    #! Locks @a m and enters a section; returns @a m, which the caller keeps for unlock()
    /** The caller releases the lock with \c on_exit HttpClientDeferredLog::unlock() on the value returned, so that a
        manager deleted while the lock is held does not keep the lock from being released
    */
    static Mutex lock(Mutex m) {
        m.lock();
        HttpClientDeferredLog::enter();
        return m;
    }

    #! Unlocks @a m and leaves the section that lock() entered, which passes the deferred messages on
    static unlock(Mutex m) {
        on_exit HttpClientDeferredLog::leave();
        m.unlock();
    }

    #! Takes the read lock of @a rwl and enters a section; returns @a rwl, which the caller keeps for readUnlock()
    static RWLock readLock(RWLock rwl) {
        rwl.readLock();
        HttpClientDeferredLog::enter();
        return rwl;
    }

    #! Releases the read lock of @a rwl and leaves the section that readLock() entered
    static readUnlock(RWLock rwl) {
        on_exit HttpClientDeferredLog::leave();
        rwl.readUnlock();
    }

    #! Takes the write lock of @a rwl and enters a section; returns @a rwl, which the caller keeps for writeUnlock()
    static RWLock writeLock(RWLock rwl) {
        rwl.writeLock();
        HttpClientDeferredLog::enter();
        return rwl;
    }

    #! Releases the write lock of @a rwl and leaves the section that writeLock() entered
    static writeUnlock(RWLock rwl) {
        on_exit HttpClientDeferredLog::leave();
        rwl.writeUnlock();
    }

    #! Waits on @a cond with @a m held in a section of lock(), as Condition::wait()
    /** When the section is the outermost one of the thread and messages were deferred in it, they are passed on with
        @a m released first, so that the messages logged before a wait are not held for its time: @a m is taken again
        (with the cancellation of the thread deferred, as the caller's \c on_exit releases it) and, if @a waiting
        returns @ref False then, the call returns 0 without waiting, as for a wakeup; the caller checks its state
        again after every return, as after any Condition wait

        @return 0 or \c ETIMEDOUT as Condition::wait()

        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT or SANDBOX-MEMORY-LIMIT from the wait, as from
            Condition::wait(), also one that the logger raised for a message passed on before it
    */
    static int wait(Condition cond, Mutex m, timeout timeout_ms, code waiting) {
        if (http_client_manager_deferred_log_depth == 1 && http_client_manager_deferred_logs
            && HttpClientDeferredLog::setDepth(0)) {
            m.unlock();
            on_exit {
                HttpClientDeferredLog::setDepth(1);
                defer_thread_cancel(sub () { m.lock(); });
            }
            HttpClientDeferredLog::deliverPending();
        }
        if (!waiting()) {
            return 0;
        }
        return cond.wait(m, timeout_ms);
    }

    #! Sets the depth of the sections of the current thread; returns @ref False if it cannot be assigned
    private static bool setDepth(int depth) {
        try {
            http_client_manager_deferred_log_depth = depth;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
            return False;
        }
        return True;
    }

    #! Passes the messages deferred by the current thread on; called with no section of the thread open, or, with
    #! @p only_if_taken, when a section cannot be left
    /** The messages are taken before they are passed on, so that the messages that the logger's own calls of the
        manager log are passed on in the logger's calls of their own

        Every exception of the logger is discarded, and the delivery is no cancellation point (\c map, not a loop
        statement): a pending cancellation, interrupt or sandbox limit is raised at the next cancellation point of the
        thread (see the class)

        @param only_if_taken @ref True to pass nothing on if the list cannot be cleared (\c DESTRUCTOR-ERROR): its
        messages are dropped then
    */
    private static deliverPending(bool only_if_taken = False) {
        *list<hash<HttpClientDeferredLogCall>> calls;
        try {
            calls = remove http_client_manager_deferred_logs;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
            if (only_if_taken) {
                return;
            }
            # the list cannot be cleared: the calls are made, and no later call is kept (the depth is zero and cannot
            # be raised again, as it is destroyed before the list: see http_client_manager_deferred_log_depth)
            calls = http_client_manager_deferred_logs;
        }
        # an expression, not a loop statement, so that the delivery is no cancellation point
        map HttpClientDeferredLog::deliverOne($1), calls;
    }

    #! Passes a deferred logger call on; discards every exception of the logger
    /** The work that logged the message has been done; a cancellation, an interrupt or a sandbox limit that the logger
        raises stays pending for the next cancellation point of the thread (see the class)
    */
    private static deliverOne(hash<HttpClientDeferredLogCall> call) {
        try {
            call_object_method_args(call.logger, call.method, call.args);
        } catch () {
        }
    }
}

#! The logger that a connection manager, its connections and its streams log into; module-private
/** It passes every logging call to the manager's masking logger (HttpClientLogMasker), at once, or, in a deferred-log
    section of the thread, when the thread leaves its outermost section (see HttpClientDeferredLog; qore#8913).  The
    level methods are passed on at once.
*/
class HttpClientDeferringLogger inherits Logger::LoggerWrapper {
    #! Creates the object for the masking logger of a manager
    constructor(HttpClientLogMasker masker) : Logger::LoggerWrapper(masker) {
    }

    #! Refuses: the logger of the object is the masking logger of its manager
    /** @throw HTTP-CLIENT-LOG-MASK-ERROR always
    */
    setLogger(*LoggerInterface logger) {
        throw "HTTP-CLIENT-LOG-MASK-ERROR", "the logger of a connection manager is changed only by the manager";
    }

    #! Logs a message using the provided logging level
    log(Qore::Logger::LoggerLevel level, string message, ...) {
        send("log", (level, message) + argv);
    }

    #! Logs a message using the provided logging level
    log(int level, string message, ...) {
        send("log", (level, message) + argv);
    }

    #! Logs a message using the provided logging level
    log(string level, string message, ...) {
        send("log", (level, message) + argv);
    }

    #! Logs a message using the provided logging level
    logArgs(Qore::Logger::LoggerLevel level, string message, *softlist<auto> args) {
        send("logArgs", (level, message, args));
    }

    #! Logs a message using the provided logging level
    logArgs(int level, string message, *softlist<auto> args) {
        send("logArgs", (level, message, args));
    }

    #! Logs a message using the provided logging level
    logArgs(string level, string message, *softlist<auto> args) {
        send("logArgs", (level, message, args));
    }

    #! Logs a message as it is, with no formatting
    logPreformatted(Qore::Logger::LoggerLevel level, string message) {
        send("logPreformatted", (level, message));
    }

    #! Logs a message as it is, with no formatting
    logPreformatted(int level, string message) {
        send("logPreformatted", (level, message));
    }

    #! Logs a message as it is, with no formatting
    logPreformatted(string level, string message) {
        send("logPreformatted", (level, message));
    }

    #! Logs an event
    logEvent(Logger::LoggerEvent event) {
        send("logEvent", (event,));
    }

    #! Logs a message at the \c TRACE level
    trace(string message, ...) {
        send("trace", (message,) + argv);
    }

    #! Logs a message at the \c DEBUG level
    debug(string message, ...) {
        send("debug", (message,) + argv);
    }

    #! Logs a message at the \c DETAIL level
    detail(string message, ...) {
        send("detail", (message,) + argv);
    }

    #! Logs a message at the \c INFO level
    info(string message, ...) {
        send("info", (message,) + argv);
    }

    #! Logs a message at the \c WARN level
    warn(string message, ...) {
        send("warn", (message,) + argv);
    }

    #! Logs a message at the \c ERROR level
    error(string message, ...) {
        send("error", (message,) + argv);
    }

    #! Logs a message at the \c FATAL level
    fatal(string message, ...) {
        send("fatal", (message,) + argv);
    }

    #! Logs a message at the \c ERROR level if the assertion fails
    assertLog(bool assertion, string message, ...) {
        if (!assertion) {
            send("assertLog", (assertion, message) + argv);
        }
    }

    #! Logs a variable at the \c TRACE level
    traceVar(string var_name, auto value) {
        send("traceVar", (var_name, value));
    }

    #! Logs a variable at the \c DEBUG level
    debugVar(string var_name, auto value) {
        send("debugVar", (var_name, value));
    }

    #! Passes the call on now, or keeps it until the thread leaves its outermost deferred-log section
    private:internal send(string method, list<auto> args) {
        if (HttpClientDeferredLog::active() && HttpClientDeferredLog::add(logger, method, args)) {
            return;
        }
        call_object_method_args(logger, method, args);
    }
}

#! The waits of requests that a callback worker ends, which a closing manager can end itself; module-private
/** The wait for a candidate of a connection race, and the wait of a request with a limit of its own for its poll
    operation: their end is delivered by a callback worker of the I/O controller, so a callback worker that closes the
    manager, and waits for its requests to leave it, ends their waits first
*/
class HttpClientRaceWaits {
    private:internal {
        Mutex m();
        #! wait ID -> the code that ends the wait
        hash<string, code<nothing()>> waits = {};
        int wait_id = 0;
        #! @ref True once endAll() was called: every later wait ends at once
        bool ended = False;
    }

    #! Adds a wait; ends it at once after endAll()
    /** @return the ID for end()
    */
    string add(code<nothing()> end_wait) {
        return defer_thread_cancel(string sub () {
            string id;
            {
                AutoLock al(m);
                id = (++wait_id).toString();
                if (!ended) {
                    waits{id} = end_wait;
                    return id;
                }
            }
            end_wait();
            return id;
        });
    }

    #! Removes a wait that is over
    end(string id) {
        defer_thread_cancel(sub () {
            AutoLock al(m);
            remove waits{id};
        });
    }

    #! Ends all waits, and those that are added from now on
    endAll() {
        defer_thread_cancel(sub () {
            hash<string, code<nothing()>> current = {};
            {
                AutoLock al(m);
                ended = True;
                current = waits;
                waits = {};
            }
            map $1(), current.iterator();
        });
    }
}

#! The calls and other work in flight in a connection manager, which its closeAll() drains; module-private
/** A count like a Qore::Thread::Counter's, which a thread can also wait for to fall to the number of the calls that it
    is itself inside of (waitForOthers()): those calls cannot end while it waits, and they stay counted, so that
    another thread that waits for the count to reach zero (a concurrent closeAll() or destructor) goes on waiting
    until they have ended (qore#8913).

    A call of the current thread is counted with enter() and ended with leave() in the same thread; work that one
    thread starts and another ends is counted with inc() and ended with dec().  As with a Counter, these are not
    cancellation points: their lock is taken with the cancellation of the thread deferred, so that a count is never
    lost to a cancellation, an interrupt or a sandbox limit of the thread (a callback worker whose cancellation is
    pending ends the count of its step); only the waits are.
*/
class HttpClientInFlightCalls {
    private:internal {
        #! The source of the keys of the counters
        static Sequence key_seq();

        #! The key of this counter in http_client_manager_thread_calls
        string key = key_seq.next().toString();

        Mutex m();
        Condition cond();
        int count = 0;
        #! The number of the threads waiting for the count to fall
        int waiting = 0;
        #! The watches of races whose step has not begun; the count of each belongs to the step (see armWatch())
        hash<string, bool> watches;
        #! The source of the IDs of the watches
        int watch_id = 0;
        #! @ref True once dropWatches() was called: the manager closes, and no watch is armed anymore
        bool watches_closed = False;
    }

    #! Counts work that another thread may end with dec()
    /** @return the count after the increment
    */
    int inc() {
        return defer_thread_cancel(\incIntern());
    }

    #! Ends work counted with inc() or enter()
    /** @return the count after the decrement

        @throw COUNTER-ERROR the count is already zero
    */
    int dec() {
        return defer_thread_cancel(\decIntern());
    }

    #! Counts a call of the current thread; paired with leave() in the same thread
    /** @return this object: the caller keeps it in a local variable and calls leave() on it, so that the call is
        ended even if the manager is deleted in the call
    */
    HttpClientInFlightCalls enter() {
        defer_thread_cancel(\enterIntern());
        return self;
    }

    #! Ends a call of the current thread that enter() counted, or work that adopt() made one
    leave() {
        defer_thread_cancel(\leaveIntern());
    }

    #! Makes work counted with inc() a call of the current thread, which leave() ends
    /** The step of a race that a callback worker takes is counted from the time that its watch was armed; while the
        worker takes it, a closeAll() that its logger or other user code calls in the worker does not wait for it
        (waitForOthers(); qore#8913)

        @return this object: the caller keeps it in a local variable and calls leave() on it
    */
    HttpClientInFlightCalls adopt() {
        defer_thread_cancel(\adoptIntern());
        return self;
    }

    #! Gives work counted with inc() to the step of a watch of a race (qore#9091)
    /** The step, which the completion of the watch or its safety timer calls, takes the count over with takeWatch().
        The async I/O controller drops the watches without completing them when this module's %Program is deleted, at
        the exit of the process.  The teardown of a manager that runs then therefore takes back the counts of the steps
        that have not begun with dropWatches(), and does not wait for them.

        @return the ID of the watch

        @throw HTTPCLIENT-SHUTDOWN the manager is closing and dropped its watches; the count stays the caller's
    */
    string armWatch() {
        return defer_thread_cancel(\armWatchIntern());
    }

    #! Takes over the count of a watch; called before anything of the manager is used
    /** @param id the ID of the watch

        @return @ref True if the caller has the count now; @ref False if it was taken over or dropped before: the
        caller has nothing to do then, and the manager may have been deleted
    */
    bool takeWatch(string id) {
        return defer_thread_cancel(\takeWatchIntern(), id);
    }

    #! Ends the counts of all watches whose step has not begun; their steps do nothing, and no watch is armed anymore
    /** @return a hash with the IDs of the watches dropped as keys, or nothing if there were none
    */
    *hash<string, bool> dropWatches() {
        return defer_thread_cancel(\dropWatchesIntern());
    }

    #! Returns the count
    int getCount() {
        return defer_thread_cancel(\getCountIntern());
    }

    #! Returns the number of the threads waiting for the count to fall (for tests)
    int countWaiting() {
        m.lock();
        on_exit m.unlock();
        return waiting;
    }

    #! Waits for the count to reach zero
    /** @param timeout_ms the most to wait; zero or negative: no limit

        @return 0 when the count is zero, or @ref Qore::Err::ETIMEDOUT "ETIMEDOUT" if the timeout expired first
    */
    int waitForZero(timeout timeout_ms = 0) {
        return waitForCountAtMost(0, timeout_ms);
    }

    #! Waits for the calls and the work that the current thread is not inside of to end
    /** The calls of the current thread (enter()) stay counted while it waits.

        @param timeout_ms the most to wait; zero or negative: no limit

        @return 0 when they have ended, or @ref Qore::Err::ETIMEDOUT "ETIMEDOUT" if the timeout expired first
    */
    int waitForOthers(timeout timeout_ms = 0) {
        return waitForCountAtMost(http_client_manager_thread_calls{key} ?? 0, timeout_ms);
    }

    #! Increments the count; called with the cancellation of the thread deferred
    private:internal int incIntern() {
        m.lock();
        on_exit m.unlock();
        return ++count;
    }

    #! Decrements the count and wakes the waiting threads; called with the cancellation of the thread deferred
    private:internal int decIntern() {
        m.lock();
        on_exit m.unlock();
        if (!count) {
            throw "COUNTER-ERROR", "the in-flight count of the connection manager is already zero";
        }
        if (waiting) {
            cond.broadcast();
        }
        return --count;
    }

    #! Registers a watch; called with the cancellation of the thread deferred
    private:internal string armWatchIntern() {
        m.lock();
        on_exit m.unlock();
        if (watches_closed) {
            throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
        }
        @assert(count > watches.size());
        string id = (++watch_id).toString();
        watches{id} = True;
        return id;
    }

    #! Takes over the count of a watch; called with the cancellation of the thread deferred
    private:internal bool takeWatchIntern(string id) {
        m.lock();
        on_exit m.unlock();
        return remove watches{id} ?? False;
    }

    #! Ends the counts of the registered watches; called with the cancellation of the thread deferred
    private:internal *hash<string, bool> dropWatchesIntern() {
        m.lock();
        on_exit m.unlock();
        watches_closed = True;
        if (!watches) {
            return;
        }
        hash<string, bool> dropped = remove watches;
        count -= dropped.size();
        if (waiting) {
            cond.broadcast();
        }
        return dropped;
    }

    #! Counts a call of the current thread; called with the cancellation of the thread deferred
    private:internal enterIntern() {
        incIntern();
        adoptIntern();
    }

    #! Ends a call of the current thread; called with the cancellation of the thread deferred
    private:internal leaveIntern() {
        disownIntern();
        decIntern();
    }

    #! Makes counted work a call of the current thread; called with the cancellation of the thread deferred
    /** Records nothing if the thread-local variables of the thread can no longer be assigned (\c DESTRUCTOR-ERROR:
        the thread is ending, or the variables of the Program were destroyed, as in the cleanup of the modules at the
        end of the process): the call stays counted, and waitForOthers() of the thread waits for it as for another
        thread's, at most until its timeout
    */
    private:internal adoptIntern() {
        try {
            http_client_manager_thread_calls{key} = (http_client_manager_thread_calls{key} ?? 0) + 1;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
        }
    }

    #! Ends a call of the current thread, leaving its work counted; called with the cancellation of the thread deferred
    /** Changes nothing if the thread-local variables of the thread can no longer be assigned (see adoptIntern())
    */
    private:internal disownIntern() {
        try {
            if (http_client_manager_thread_calls{key} > 1) {
                --http_client_manager_thread_calls{key};
            } else if (exists http_client_manager_thread_calls{key}) {
                remove http_client_manager_thread_calls{key};
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
        }
    }

    #! Returns the count; called with the cancellation of the thread deferred
    private:internal int getCountIntern() {
        m.lock();
        on_exit m.unlock();
        return count;
    }

    #! Waits for the count to fall to at most @p n; a cancellation point
    private:internal int waitForCountAtMost(int n, timeout timeout_ms) {
        # monotonic: a step of the wall clock does not lengthen or end the wait
        int deadline_us = timeout_ms > 0 ? clock_get_monotonic_us() + timeout_ms * 1000 : 0;
        m.lock();
        on_exit m.unlock();
        ++waiting;
        on_exit --waiting;
        while (count > n) {
            if (!deadline_us) {
                cond.wait(m);
                continue;
            }
            int left_us = deadline_us - clock_get_monotonic_us();
            if (left_us <= 0) {
                return ETIMEDOUT;
            }
            # rounded up to a whole millisecond, so that the wait never ends before the deadline
            cond.wait(m, (left_us + 999) / 1000);
        }
        return 0;
    }
}

#! Unified connection pool manager with protocol auto-selection
/** This class manages a pool of HTTP/1.1, HTTP/2, and HTTP/3 connections, providing:

    - <b>Protocol auto-selection</b>: race HTTP/3 and HTTP/2 with happy eyeballs for HTTPS,
      preferring HTTP/3 when available; when the server refuses HTTP/2 via ALPN, HTTP/1.1 is started at once and
      raced against HTTP/3
    - <b>Connection pooling</b>: Reuse connections across requests
    - <b>Load balancing</b>: Distribute streams across connections
    - <b>Automatic connection creation</b>: Create new connections as needed
    - <b>Idle timeout handling</b>: Close idle connections
    - <b>GOAWAY handling</b>: Graceful connection shutdown
    - <b>Connection migration</b>: QUIC connection migration for HTTP/3

    @par Lifetime
    The connections of a manager are closed when the manager is deleted, which is when its last holder releases it.
    Its holders are the code that has a reference to it, the calls that run in it, the
    @ref HttpClientStreamHandle "stream handles" that it returned and the operations of its requests; a connection does
    not hold it.  A request that goes on is therefore not ended by the release of the manager: the manager is deleted
    when the last stream handle or operation is released.@n@n
    The connections are closed in the thread that releases the last holder, which waits for the calls and callbacks
    of the manager as @ref closeAll() does.  Code that keeps only an @ref HttpClientConnection and needs it open must
    keep the manager, or the stream handle, as well.  A connection that other code took over stays open, and that code
    closes it: one whose socket the caller of an upgrade request took over (see @ref acquireAndStartStreaming()), and,
    with every protocol, one that code restricted by a sandbox took out of the pool with
    @ref HttpClientConnection::getSocket() "HttpClientConnection::getSocket()".@n@n
    When a connection ends after its manager was deleted, the manager's logger gets no message about it.

    @par Basic Usage (auto protocol selection)
    @code{.py}
%requires HttpClientIo

HttpClientConnectionManager manager();
hash<auto> resp = manager.request(
    "https://example.com", "GET", "/api/resource");
printf("Status: %d, Protocol: %s\n", resp.status_code, resp.protocol);
    @endcode

    @par Forced Protocol Selection
    @code{.py}
# Force HTTP/2 only
auto mgr_h2 = new HttpClientConnectionManager(<HttpClientConnectionManagerOptions>{"protocol": "h2"});

# Force HTTP/3 only (HTTPS required)
auto mgr_h3 = new HttpClientConnectionManager(<HttpClientConnectionManagerOptions>{"protocol": "h3"});
    @endcode

    @par Sandboxing
    A connection is checked against the @ref sandboxing "network sandbox" of the code that opens it.  The pool
    hands an open connection to later requests only if the network sandbox of the code making the request allows
    where the connection leads, checked as a new connection would be, with the sandbox as it is configured then;
    otherwise the request makes its own connection, which its sandbox decides on, and if no further connection can
    be opened (see \c max_connections_per_host), the request fails with the sandbox's \c NETWORK-ACCESS-DENIED.  Where a
    connection leads that is still being made for code under another sandbox is not known yet: a request that can open
    no further connection waits until one such connection is made or has failed, and is decided then (see
    \c max_connections_per_host).
    The connection of a persistent session is checked the same way, and the request fails with
    \c NETWORK-ACCESS-DENIED if the sandbox does not allow it.  A connection through an HTTP proxy leads to the
    proxy and to the destination that the proxy connects to; a sandbox must allow both.  The destination of a proxy
    connection made by code without a sandbox is not resolved by the client, so that connection is not handed to
    sandboxed code.

    @par Shared Global Controller
    All managers share the process-wide AsyncSocketIo global controller singleton
    (via @ref AsyncSocketIo::getGlobalAsyncIoController()). The controller uses
    \c autostop=True, so its I/O thread starts when the first poll operation is
    submitted and stops when all operations complete. This single-controller
    architecture eliminates cross-controller deadlocks that can occur when object
    destructors fire on one controller's I/O thread and cancel operations on
    another controller.

    @par Logger
    The class inherits @ref Logger::LoggerOwnerDelegation "LoggerOwnerDelegation", so that the logger that the
    manager had before a logger change that fails is known, and whether the host gave it: @ref setLogger() makes its
    change as a @ref Logger::LoggerWrapper "LoggerWrapper" does (see
    @ref Logger::LoggerOwnerDelegation::enterLoggerChange() "LoggerOwnerDelegation::enterLoggerChange()").  The manager
    gets back that logger when the client whose change gave it the logger of the change gets back its own, if it still
    has the logger of the change and the calling code may give it that logger, with the checks of @ref setLogger() (see
    @ref Logger::LoggerWrapper::setLoggerAndGiveTo() "LoggerWrapper::setLoggerAndGiveTo()"; qore#9623).  After a failed
    change through a client of another owner, a shared connection manager can keep the logger of that change until
    its logger is set again.
*/
public class HttpClientConnectionManager inherits HttpClientConnectionManagerBase, Logger::LoggerOwnerDelegation {
    private {
        #! The errors of @ref migrateAll() that are errors of the caller, not of the connection being migrated
        /** They end @ref migrateAll(); any other error of a migration drains its connection
        */
        const MigrateAllCallerErrors = {
            "SOCKET-SYNC-ON-IO-THREAD-ERROR": True,
            "THREAD-CANCELLED": True,
            "PROGRAM-INTERRUPTED": True,
        };
    }

    public {
        #! Interval before re-probing HTTP/3 for hosts that fell back to HTTP/2
        const H3_REPROBE_INTERVAL = 5m;

        #! How long an address family in which an HTTP/3 connection failed without reaching a server is tried last
        const H3FamilyFailureTtl = 5m;

        #! Errors of HTTP/3 connections that never reached a server, when raised before the QUIC handshake completed
        /** A send failure (\c QUIC-SEND-ERROR, as for an IPv6 address with no route) is one only during the
            handshake: on an established connection, the server was reached in that family
        */
        const H3UnreachedErrors = {
            "QUIC-CONNECT-REFUSED": True,
            "QUIC-HANDSHAKE-TIMEOUT": True,
            "QUIC-SEND-ERROR": True,
        };

        #! Interval before re-probing HTTP/3 + HTTP/2 for hosts that fell back to HTTP/1.1
        /** A cached \c "h1" records that the server refused HTTP/2 via ALPN
            <i>and</i> that HTTP/3 did not win the race against HTTP/1.1, which is
            started as soon as HTTP/2 is refused (see @ref heStartH1Leg()).  The
            refusal is a property of the remote endpoint, not of the request, so it is
            cached — but it must not be permanent: a server that later enables
            ALPN (or an HTTP/3 path that later becomes reachable) has to be
            discovered again, so the happy-eyeballs race is re-run after this
            interval, as it is for a cached \c "h2" after @ref H3_REPROBE_INTERVAL.
        */
        const H1_REPROBE_INTERVAL = 5m;

        #! Maximum number of entries in the protocol cache before eviction
        const MAX_PROTOCOL_CACHE_SIZE = 1000;

        #! Maximum retry count for connection and capacity errors in request() and submitRequestAsync()
        const MaxRequestRetries = DefaultMaxRequestRetries;

        #! Grace added to \c connect_timeout for the explicit Queue-level safety
        #! bound passed to AsyncSocketIoController::waitForNotifier()
        /** Belt-and-suspenders against a lost I/O-controller completion: the
            controller's own per-operation timeout (<= \c connect_timeout)
            always fires first in healthy operation, so this only ever trips
            if the controller is genuinely stuck — preventing a happy-eyeballs
            connect from stranding a caller (e.g. system startup) forever.
        */
        const AsyncQueueSafetyGraceMs = 30000;

        #! a wait of a happy-eyeballs race that takes this much longer than asked is logged (qore#7694)
        const HappyEyeballsLateWaitMs = 2000;

        #! Race-phase recheck interval for async happy eyeballs
        /** Once H2 has joined the race, this bounds how long the nonblocking
            caller can wait before re-reading both candidates' authoritative
            state.  The connection notifiers remain the primary wakeup path; the
            timer mirrors the synchronous path's bounded race wait and covers an
            outcome of a candidate that is not signaled.
        */
        const AsyncHappyEyeballsRaceRecheckMs = 250;
    }

    private:internal {
        #! The key of @ref log_masker, which its setters require (set in initManager())
        string log_masker_key;

        #! Masks what the manager, its connections and its streams log with the registered log masks
        /** Its logger is the logger given to the manager.  The connections and streams keep it, so that a logger set
            later and every mask registered later apply to them too.  Created in initManager() with its key: an
            initializer of a private:internal member that reads another one sees no value in an object of a subclass.
        */
        HttpClientLogMasker log_masker;

        #! Passes what the manager, its connections and its streams log to @ref log_masker
        /** In a deferred-log section of the thread (a lock of the manager is held, or a step of an async race runs),
            what is logged is passed on when the thread leaves the section or waits in it, so that the code of the
            logger never runs under a lock of the manager (see HttpClientDeferredLog; qore#8913).  Created in
            initManager().
        */
        HttpClientDeferringLogger log_front;

        #! The log masks registered with the manager, by their registration IDs (see @ref addLogMask())
        hash<string, code<string(string)>> log_masks = {};

        #! Serializes changes of the logger and of the log masks
        Mutex log_lock();

        #! Serializes the declarations of further sensitive header names (see @ref addSensitiveHeaders())
        Mutex sensitive_lock();
    }

    private {
        #! Options for this manager
        hash<HttpClientConnectionManagerOptions> opts;

        #! Connection pool: pool key (see getPoolKey()) -> list of connections
        hash<string, list<HttpClientConnection>> pool;

        #! Lock for thread-safe access to pool
        /** @anchor pool_lock_pin
            Every public method that might be called concurrently with
            the destructor (e.g. from a background thread retaining a
            reference to the manager) must declare a local variable

            @code
            RWLock pool_lock_pin = pool_lock;
            @endcode

            at its entry.  The local holds a QoreObject reference on the
            RWLock wrapper, so if another thread runs @c delete @c mgr
            concurrently the wrapper's refcount stays >0 and its
            QoreObject destructor is deferred.  Without this pin, member
            cleanup in @c delete derefs the wrapper to 0 → its Qore
            destructor calls @c AbstractSmartLock::destructor, which
            fires @c LOCK-ERROR if any thread still holds the
            underlying lock (lib/QC_RWLock.qpp).

            The pin is a local-only ref: once the method returns, it
            drops out of scope and the wrapper is destroyed cleanly —
            by which time any @c AutoReadLock / @c AutoWriteLock in the
            method body has already released the lock, so the deferred
            @c destructor() call finds the lock free and exits without
            error.
        */
        RWLock pool_lock();

        #! AsyncSocketIoController for async operations
        AsyncSocketIo::AsyncSocketIoController controller;

        #! The logger that the manager, its connections and its streams log into: @ref log_front with a logger
        /** See @ref setLogger() and @ref addLogMask().
        */
        *LoggerInterface logger;

        #! Parsed proxy info (host, port, protocol, ssl)
        *hash<auto> proxy_info;

        #! Answers the authentication challenges of the proxy, if the proxy URL has credentials
        *HttpAuthenticator proxy_auth;

        #! The Proxy-Authorization value sent with the last CONNECT request for each pool key
        hash<string, string> connect_auth = {};

        #! Authenticators for server credentials, keyed by origin and user name
        hash<string, HttpAuthenticator> authenticators = {};

        #! Protects @ref authenticators and @ref connect_auth
        Mutex auth_lock();

        #! Shutdown flag
        bool shutdown = False;

        #! Stable AsyncIoController owner id for this manager instance.
        /** Do not use self.uniqueHash() directly for controller ownership:
            object identity strings can be reused after destruction, while the
            controller intentionally retains recent cancel tombstones for a
            short race window.  A monotonic suffix makes owner reuse impossible
            inside the process.
        */
        string owner_id;

        #! Process-local manager id counter used in @ref owner_id.
        static int next_manager_id = 0;

        #! Timestamp of the last idle-connection cleanup, used by @ref maybeCleanupIdle().
        /** Without periodic cleanup, idle connections accumulate in the pool indefinitely;
            each entry keeps a socket / TLS / HTTP2 / HTTP3 session graph alive, causing
            unbounded memory growth under connection churn.  Cleanup is run opportunistically
            from user-facing entry points (e.g. @ref acquireStream()) on the calling thread —
            this avoids both the async-I/O-thread restriction and the ref-cycle that would
            arise from a background thread capturing @c self.
        */
        int last_cleanup_mono_us = clock_get_monotonic_us();

        #! Mutex + condition to serialize connection creation per pool key
        /** Only the creations of connections that can take more than one request (HTTP/2, HTTP/3 and the
            happy-eyeballs race) are serialized: the requests that wait for one take streams of its connection.  A
            request that creates an HTTP/1.1 connection takes the only stream of it, so the requests that need an
            HTTP/1.1 connection create theirs at the same time; they only wait for a claim that is held (see
            @ref single_creations; qore#8933).
        */
        Mutex create_mutex();
        Condition create_cond();
        #! The claims of the creation of a connection per pool key: the serial of the claim that owns it
        /** A claim is released only by its owner (see @ref releaseCreationLocked()): a waiter can take the creation
            over from a stalled creator, and the stalled creator must not release the new claim when it ends
        */
        hash<string, int> creating;

        #! The number of HTTP/1.1 connections per pool key that synchronous requests are creating (qore#8933)
        /** Counted only with a \c max_connections_per_host limit: each creation holds a place of the limit from the
            check of the limit until its connection is pooled (it is counted as a pooled connection from then on) or
            its creation ends without a pooled connection, so that the requests that create connections at the same
            time start no more creations than the pool has room for (see @ref atSingleCreationLimitLocked()).
            Protected by @ref pool_lock.
        */
        hash<string, int> single_creations;

        #! The requests per pool key that wait for a place of the limit held by @ref single_creations (qore#8933)
        /** In the order of their arrival.  A creation that ends without a pooled connection gives its place to the
            first of them (@ref grantSingleSlotsLocked()), which then creates its connection; when no creation is left
            the others are woken to take a pooled connection or get the error of a full pool.  A request that finds
            requests waiting queues behind them.  Protected by @ref pool_lock.
        */
        hash<string, list<HttpClientSlotWaiter>> single_waiters;

        #! The serial of the last claim of @ref creating
        int creation_serial = 0;

        #! Happy-eyeballs races that a request's deadline cut off and that go on in the background (#6429)
        /** Keyed by the serial of the creation claim that the race took over (one entry per race, also when two
            races for one key run at once); each value has the pool \c key and the candidates (\c h3conn,
            \c h2conn, \c h1conn).  The race's claim of @ref creating stays held until the race ends, so later
            requests wait for its winner.  Protected by @ref create_mutex; @ref closeAll() closes the candidates of
            every race.
        */
        hash<string, hash<auto>> bg_races;

        #! Protocol cache: pool key -> "h1", "h2", or "h3"
        /** \c "h3" is set only by a ready, winning H3 candidate;
            \c "h2" after an H3 fallback or a winning H2 candidate; \c "h1" only
            when the endpoint gave a definitive negative for HTTP/2 over TLS
            (@ref isDefinitiveH2AlpnRefusal()): by the I/O thread when the HTTP/2
            connection is refused, by a request that saw the refusal before it
            goes on with HTTP/1.1, and by a winning H1 candidate, which the race
            starts at that refusal (see @ref heStartH1Leg()); a winning H3 candidate
            replaces it.
        */
        hash<string, string> protocol_cache;

        #! Alt-Svc alt port map: pool key of the origin -> alt_port
        /** Populated by checkAltSvc() when the server advertises an h3
            alternative on a port different from the origin TCP port.
            prepareH3Probe() rewrites Http3ClientConnection's url_info.port
            to alt_port so the QUIC handshake targets the advertised UDP
            port, not the origin TCP port.  Absent entry means alt_port
            equals origin port (the common case).
        */
        hash<string, int> alt_svc_port_map;

        #! Last H3 probe times: endpoint key -> time on the monotonic clock in microseconds
        hash<string, int> h3_probe_times;

        #! Address families that HTTP/3 connections failed to reach: endpoint key -> family -> expiry time
        /** A host name can resolve to addresses of both families while the server only receives QUIC datagrams on
            one of them; each HTTP/3 connection races its attempts in both families (RFC 8305), and a family in which
            a connection failed without reaching a server is tried last by new HTTP/3 connections to the origin until
            the entry expires (see @ref H3FamilyFailureTtl); the expiry times are on the monotonic clock in
            microseconds
        */
        hash<string, hash<string, int>> h3_failed_families;

        #! Last HTTP/1.1 fallback times: endpoint key -> time on the monotonic clock in microseconds
        /** Written by @ref cacheProtocol() whenever \c "h1" is cached; read by
            @ref resolveProtocol() to re-run the happy-eyeballs race after
            @ref H1_REPROBE_INTERVAL.
        */
        hash<string, int> h1_probe_times;

        #! Cookie jar for automatic Set-Cookie / Cookie header handling
        /** Created when enable_cookies is True (default).  Shared across all
            pooled connections — cookies set by one request are sent with
            subsequent matching requests regardless of which connection is used.
        */
        *CookieJar cookie_jar;

        #! In-flight async happy-eyeballs races: endpoint key -> AsyncRace
        /** Populated by @ref acquireConnectionAsync() / @ref startAsyncHE() for
            non-blocking callers (the request poll operations, the connection-monitor ping op).  At most one
            race per key.  The manager drives each race to its end (see @ref heStepAsyncRace()), whether or not a
            caller still waits for it, and removes it then: on a win, on a connect error or when its bound passed,
            when it is abandoned, or when the manager is closed — no blocked thread, no leaked socket, timer or
            creation claim (qore#8913).
        */
        hash<string, AsyncRace> async_races;

        #! heBeginAsyncRaceStep(): the watch was stepped already
        const AsyncRaceStepStale = 0;
        #! heBeginAsyncRaceStep(): the step of the watch, and the race has ended
        const AsyncRaceStepEnded = 1;
        #! heBeginAsyncRaceStep(): the step of the watch, and the race is in flight (the lock of the races is held)
        const AsyncRaceStepCurrent = 2;

        #! Serializes access to @ref async_races and per-race fields
        /** Held only for short map/field operations — never across connection
            construction, @c controller.submit(), or @c pool_lock — so the lock
            order is always @c async_race_lock then @c pool_lock (the sync path
            never touches @c async_race_lock).
        */
        Mutex async_race_lock();

        #! Persistent-session connection pin (session-scoped): the leased connection, or NOTHING
        /** While set (via @ref pinConnection()), @ref getConnection() returns this connection for
            every request/stream to the SAME pool key (scheme, host and port), bypassing the pool scan — so a
            connection-scoped persistent transaction (HTTP/1.1) stays on the one leased socket
            instead of scattering across pooled connections.  It is set for the lifetime of the
            session (not per request), so it works regardless of which thread issues a request —
            the async/multi-threaded request paths do not all run @ref getConnection() on the
            caller's thread.  This manager is per remote connection, so the pin only affects that
            connection's own traffic. */
        *HttpClientConnection pinned_conn;

        #! Serializes access to @ref pinned_conn
        Mutex pin_lock();

        #! Counts user threads currently executing inside a public entry point.
        /** @anchor in_flight_drain
            Teardown-coordination barrier.  The @ref pool_lock_pin idiom defers
            destruction of the @c pool_lock @b RWLock while a concurrent caller
            holds it, but it does @b not protect the plain @c Mutex members
            (@ref create_mutex, @ref async_race_lock, @ref pin_lock): a
            @c delete on this manager from another thread destroys those
            mutexes as soon as the destructor returns, and if an in-flight
            caller is still inside @ref getPinnedConnection() /
            @ref getConnection() (e.g. re-entering the retry path after
            @ref closeAll() cancelled its request) it is holding one of them,
            producing @c "LOCK-ERROR: TID N deleted Mutex object while TID M
            was holding the lock".

            Every public entry point that may run concurrently with the
            destructor increments this counter on entry and decrements it on
            exit (via @c on_exit).  @ref closeAll() cancels all in-flight
            requests (so blocked callers wake and unwind terminally — the
            shutdown gate in @ref getConnection() throws the non-retryable
            @c HTTPCLIENT-SHUTDOWN) and then waits here for the count to reach
            zero before the object's mutex members are destroyed, so no caller
            is inside the manager when teardown completes.

            The calls that the thread of @ref closeAll() is itself inside of
            (user code that a call of the manager runs in its own thread, the
            first-connection callback or an appender of the manager's logger
            for example, that closes the manager), and the step of a race that
            a callback worker takes (HttpClientInFlightCalls::adopt()), cannot
            end while it waits:
            the drain waits only for the others
            (HttpClientInFlightCalls::waitForOthers()), and they stay counted,
            so that a concurrent closeAll() or destructor in another thread
            still waits for them.  Each call keeps the counter in a local
            variable to end its count, so that a call in which the manager is
            deleted still ends it.  A drain that an interruption of the thread
            ends (the time limit of a sandbox) is run again by the destructor
            with the cancellation of the thread deferred (qore#8913).
        */
        HttpClientInFlightCalls in_flight();

        #! Counts the race steps on callback workers that have done their work and pass their log messages on
        /** Such a step uses nothing of the manager anymore, but the code of the logger runs in it, which can wait for
            anything.  closeAll() waits for it after the calls in @ref in_flight, but not on a callback worker: two
            workers whose loggers close each other's managers would wait for each other
        */
        HttpClientInFlightCalls step_messages();

        #! The waits of requests in connection races, which closeAll() ends on a callback worker
        HttpClientRaceWaits race_waits();
    }

    private:internal {
        #! The highest maximum size of a response body that the manager uses; 0 means any (qore#10305)
        /** \c opts.max_response_body_size is never higher; both are changed with @ref body_size_lock held
        */
        int body_size_limit = 0;

        #! Protects the changes of @ref body_size_limit and \c opts.max_response_body_size
        Mutex body_size_lock();

        #! The connections closed most recently, with why: see recordClose() and getStats() (qore#7443)
        list<hash<auto>> recent_closes = ();

        #! Protects @ref recent_closes
        Mutex recent_closes_lock();

        #! The test hook called when an attempt of a request fails, before the time of the request is
        #! checked (see dbgSetAttemptFailedHook(); qore#7475)
        static *code<nothing(hash<ExceptionInfo>, *int)> dbg_attempt_failed_hook;

        #! The test hook called at the entry of acquireStreamUntil(), before the acquisition deadline is
        #! checked (see dbgSetBeforeAcquireHook(); qore#8309)
        static *code<nothing(string, *int)> dbg_before_acquire_hook;

        #! The test hook called right after claimCreationLocked() claims creating{key}, or after the scan of the pool
        #! of a request that creates an HTTP/1.1 connection, which takes no claim (see dbgSetCreationClaimedHook();
        #! qore#8309, qore#8933)
        static *code<nothing(string)> dbg_creation_claimed_hook;

        #! The test hook called at the points of the creation of an HTTP/1.1 connection by a request and of its wait
        #! for a place of the limit of connections per host (see dbgSetSingleCreationHook(); qore#8933)
        static *code<nothing(string, string)> dbg_single_creation_hook;

        #! The bound of the wait for a place of the limit of connections per host, in milliseconds, in place of the one
        #! that the connect timeout gives (see dbgSetSingleSlotWaitMs(); qore#8933)
        static *int dbg_single_slot_wait_ms;

        #! The test hook called at the points of a step of an async happy-eyeballs race where a failure ends the race
        #! (see dbgSetAsyncRaceStepHook(); qore#8891)
        static *code<nothing(string, string)> dbg_async_race_step_hook;

        #! The test hook called when the close of a connection is recorded, before the connection is closed (see
        #! dbgSetCloseRecordedHook())
        static *code<nothing(hash<auto>)> dbg_close_recorded_hook;

        #! The code called once when the first request is submitted on a connection (see setFirstConnectionCallback())
        *code<nothing()> first_connection_callback;

        #! Serializes the first connection callback
        Mutex first_connection_lock();

        #! Credentials for target TLS handshakes, omitted from the subclass-visible options
        transient *hash<HttpClientOriginTlsCredentials> origin_tls_credentials;

        #! Canonical origins fixed by the credential owner
        hash<string, bool> client_credential_origins;

        #! Lock for manager id allocation.
        static Mutex manager_id_lock();

        #! Set when the code that created the manager passed its caller check (qore#6981)
        /** Only a manager whose creator passed checkCreator() grants its connections the exemption of its own
            creations (see HttpClientCallerExemption)
        */
        bool creator_checked;

        #! The proof that the manager was created with for code that could not create one itself (qore#7262)
        /** The manager then creates connections only to the origins that the proof allows: the target of the client
            that its trusted creator gave
        */
        *HttpClientCreatorProof bound_proof;

        #! The proof that a manager that trusted code created was given, which binds it for restricted code (qore#7295)
        /** A manager that trusted code creates with the proof of its client (a RestClientIo creates its manager when it
            is created) is the creator's: trusted code that uses it is not bound.  Restricted code that the client is
            lent to uses it with the exemption of its creator (see checkConnectionCreation()), and is bound to what
            the proof is bound to, as the borrower of a manager that is created for it (bound_proof): the client's
            target, its proxy and its CA locations. A client that is given a shared manager takes no proof: the
            manager is bound for its borrower only if it was created with a proof itself (qore#10332)
        */
        *HttpClientCreatorProof lent_proof;

        #! The callback of @ref owner_call and of the calls of @ref newRaceCall()
        /** Made when the module is initialized: a reference that is made while restricted code uses the manager belongs
            to that code, and no such call can be created with it
        */
        static code owner_step = \HttpClientConnectionManager::runOwnerStep();

        #! Runs a step that makes something that the manager keeps as the manager's own code (qore#9806)
        /** What a thread makes while a sandboxed caller uses the manager belongs to that caller: its sandbox governs
            the methods of an object and the code of a closure for good, so a connection of the pool that the request
            of such a caller opened would end for everybody when the sandbox of that caller is interrupted.  The
            manager makes what it keeps in this call instead (see @ref ownerStep()); the network and filesystem policy
            of the caller still applies, so that a connection is not made to an address that the caller may not
            connect to.  Nothing if the module was initialized for restricted code, which cannot make the call
        */
        static *code owner_call = HttpClientConnectionManager::initOwnerCall();

        #! True if code that no sandbox governs created the manager: only then its steps run in @ref owner_call
        /** The steps of any other manager run as the code that uses it.  What the manager makes belongs to the sandbox
            of its owner then as long as only that sandbox uses the manager; this includes a trusted (governed)
            sandbox, whose interrupts and limits apply as well.  If the owner shares such a manager with another
            sandbox, a connection belongs to the sandbox whose request opened it, and ends for both when that sandbox
            is interrupted
        */
        bool host_owned = !SandboxManager::isSandboxed();

        #! The ID of the Program whose code owns the manager, if known (qore#7544)
        /** The creator of the manager, or the code that took the proof that it was created with: the code of that
            Program takes the sockets of the manager's connections, which other code that the manager is lent to and
            that a sandbox restricts does not (see @ref HttpClientIo::HttpClientConnection::getSocket()
            "HttpClientConnection::getSocket()")
        */
        *int owner_pgm_id;
    }

    #! Creates a new connection manager with the given options
    /** @param opts configuration options including protocol selection

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given (qore#6981)
        @throw SENSITIVE-HEADER-ERROR a name of the \c sensitive_headers option is empty or contains a control
        character
        @throw HTTPCLIENT-OPTION-ERROR the \c proxy_url option cannot be parsed, has no host or another scheme than
        \c http or \c https, or has a user name or password that cannot be percent-decoded or sent (see
        @ref Util::decode_url_userinfo() "decode_url_userinfo()"); the error does not give the credentials
    */
    constructor(*hash<HttpClientConnectionManagerOptions> opts) {
        HttpClientConnectionManager::checkCreator(opts);
        owner_pgm_id = HttpClientOwnerIdentity::getCurrentProgramId();
        initManager(opts);
    }

    #! Creates a new connection manager for a client whose creator passed the caller check (qore#7262)
    /** A client that creates its manager lazily (when it connects or reconnects, or again when it is closed) gives the
        proof that it took with @ref HttpClientIo::HttpClientCreatorProof::get() "HttpClientCreatorProof::get()" when
        it was created, so the code that created the client decides, not the code that uses it

        @param opts configuration options including protocol selection
        @param proof the proof of the code that created the client

        @throw PERMISSION-DENIED the proof was not issued by @ref HttpClientIo::HttpClientCreatorProof
        "HttpClientCreatorProof", or CA certificate locations are given and the code that took the proof was
        restricted from the \c FILESYSTEM functional domain

        @since HttpClientIo 1.0
    */
    constructor(*hash<HttpClientConnectionManagerOptions> opts, HttpClientCreatorProof proof) {
        if (!HttpClientCreatorProof::genuine(proof)) {
            throw "PERMISSION-DENIED", "the HTTP client creator proof given was not issued by HttpClientCreatorProof";
        }
        # code that could create a manager itself does not need the proof: the manager is the one that it would create
        try {
            HttpClientConnectionManager::checkCreator(opts);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "PERMISSION-DENIED") {
                rethrow;
            }
            if (!proof.allowsCaLocations(opts.ssl_ca_file, opts.ssl_ca_path)) {
                throw "PERMISSION-DENIED", "the code that created the HTTP client did not give these CA certificate "
                    "locations, or could not give a connection manager any, as it was restricted from the FILESYSTEM "
                    "functional domain";
            }
            # the manager creates connections only to the target that the proof is bound to
            bound_proof = proof;
        }
        if (!bound_proof) {
            # the manager is the creator's: its creator is not bound, but a restricted borrower of the client is
            lent_proof = proof;
        }
        # the manager is the code's that took the proof: the client's creator (qore#7544)
        owner_pgm_id = proof.getOwnerProgramId();
        initManager(opts);
    }

    #! Initializes the manager once its creator was checked
    private:internal initManager(*hash<HttpClientConnectionManagerOptions> opts) {
        creator_checked = True;
        log_masker_key = get_random_bytes(16).toHex();
        log_masker = new HttpClientLogMasker(log_masker_key);
        log_front = new HttpClientDeferringLogger(log_masker);
        self.opts = opts ?? <HttpClientConnectionManagerOptions>{};
        # the declared names are checked as with addSensitiveHeaders()
        foreach string h in (self.opts.sensitive_headers) {
            HttpClientConnectionManager::checkSensitiveHeaderName(h);
        }
        # CA certificates, in any form, verify server certificates: they imply verification unless a verification mode
        # is given, so that they are not ignored with the process-wide mode TlsVerifyMode::Tolerant
        # (qoretechnologies/qore#7248)
        if ((self.opts.ssl_trust_store || self.opts.ssl_ca_file || self.opts.ssl_ca_path)
            && !exists self.opts.ssl_verify_mode) {
            self.opts.ssl_verify_mode = SSL_VERIFY_PEER;
        }
        # the pinned certificate is given as an SSLCertificate object or in PEM format, as it is passed in option
        # hashes, also from other processes; it is kept as an object (qore#8723)
        if (exists self.opts.ssl_pinned_cert) {
            self.opts.ssl_pinned_cert = http_client_ssl_pinned_cert(self.opts.ssl_pinned_cert);
        }
        # the masks that the creator registers with the new manager (qore#8810); not kept in the options
        *hash<string, code<string(string)>> initial_masks = remove self.opts.log_masks;
        if (initial_masks) {
            foreach hash<auto> i in (initial_masks.pairIterator()) {
                # the ID is the proof of the registration: it must be random (see addLogMask())
                if (i.key !~ /^[0-9a-f]{32}$/) {
                    throw "HTTP-CLIENT-LOG-MASK-ERROR", "the ID of an initial log mask registration must have 32 "
                        "hexadecimal digits";
                }
                log_masks{i.key} = i.value;
            }
            log_masker.setMasksIntern(log_masker_key, log_masks.values());
        }
        if (self.opts.logger) {
            log_masker.setLoggerIntern(log_masker_key, self.opts.logger);
            self.logger = log_front;
        }
        origin_tls_credentials = remove self.opts.origin_tls_credentials;
        if (origin_tls_credentials) {
            foreach string url in ((origin_tls_credentials.url,) + (origin_tls_credentials.additional_origins ?? ())) {
                hash<UrlInfo> target = parseCredentialOrigin(url);
                client_credential_origins{tlsOriginKey(target)} = True;
            }
        }
        if (!HttpClientProtocolMap.hasKey(self.opts.protocol)) {
            throw "HTTPCLIENT-OPTION-ERROR",
                sprintf("invalid protocol %y: must be one of %y",
                    self.opts.protocol, keys HttpClientProtocolMap);
        }
        if (self.opts.max_connections_per_host < 0) {
            throw "HTTPCLIENT-OPTION-ERROR",
                sprintf("max_connections_per_host must be >= 0 (0 = unlimited), got %d",
                    self.opts.max_connections_per_host);
        }
        if (self.opts.max_streams_per_connection < 0) {
            throw "HTTPCLIENT-OPTION-ERROR",
                sprintf("max_streams_per_connection must be >= 0 (0 = unlimited), got %d",
                    self.opts.max_streams_per_connection);
        }
        if (self.opts.protocol == "h3" && !self.opts.enable_http3) {
            throw "HTTPCLIENT-OPTION-ERROR", "protocol \"h3\" cannot be used when HTTP/3 is disabled with "
                "enable_http3 = False";
        }
        if (self.opts.max_request_retries < 0) {
            throw "HTTPCLIENT-OPTION-ERROR",
                sprintf("max_request_retries must be >= 0 (0 = disabled), got %d",
                self.opts.max_request_retries);
        }
        {
            Mutex al = HttpClientDeferredLog::lock(manager_id_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            owner_id = sprintf("HttpClientConnectionManager:%d:%s",
                ++next_manager_id, get_object_unique_hash(self));
        }

        # Parse proxy URL if provided
        if (self.opts.proxy_url.val()) {
            hash<auto> purl = HttpClientConnectionManager::parseProxyUrl(self.opts.proxy_url);
            proxy_info = purl{("host", "port", "protocol", "ssl")};
            # credentials in the proxy URL are sent to the proxy with Basic authentication (RFC 7617), or with
            # Digest authentication (RFC 7616) after a Digest challenge; a user name and password in a URL are
            # percent-encoded and decoded with the rules of HTTPClient (qore#9200)
            if (purl.username.val()) {
                # an error is raised with the code of the other errors of the option
                proxy_auth = new HttpAuthenticator(
                    decode_url_userinfo(purl.username, False, "HTTPCLIENT-OPTION-ERROR"),
                    decode_url_userinfo(purl.password, True, "HTTPCLIENT-OPTION-ERROR") ?? "", True);
            }
        }

        # Use the process-wide global controller by default; all managers share
        # a single I/O thread for efficient async operation
        controller = AsyncSocketIo::getGlobalAsyncIoController();

        # Create cookie jar if enabled (default: True)
        if (self.opts.enable_cookies) {
            cookie_jar = new CookieJar();
        }

        log(LoggerLevel::DEBUG, "connection manager created: protocol=%s max_conn=%d max_streams=%d "
            "max_retries=%d idle=%d cookies=%y",
            self.opts.protocol,
            self.opts.max_connections_per_host,
            self.opts.max_streams_per_connection,
            self.opts.max_request_retries,
            self.opts.idle_timeout / 1s,
            self.opts.enable_cookies);
    }

    #! Internal: opportunistically runs @ref cleanupIdleConnections() if enough time
    #! has passed since the last run.
    /** Called from user-facing entry points (e.g. @ref acquireStream()) so cleanup
        happens naturally on activity — no dedicated cleanup thread or timer is needed.
        Cleanup interval is 1/3 of @c idle_timeout (clamped to [5s, 60s]).

        Runs synchronously on the calling thread — never touches the async-I/O thread.
        Qore code is forbidden on that thread, and a background-thread-based scheduler
        would create a ref cycle through the captured @c self that prevents the
        manager's destructor from running.

        The last-cleanup-time update is best-effort under races: two threads that
        happen to both pass the time check may both call @ref cleanupIdleConnections(),
        which is harmless because it takes @c pool_lock and the second caller finds
        everything already cleaned up.
    */
    private:internal maybeCleanupIdle() {
        if (shutdown) {
            return;
        }
        date interval = milliseconds(opts.idle_timeout / 3);
        if (interval < 5s) {
            interval = 5s;
        } else if (interval > 60s) {
            interval = 60s;
        }
        # monotonic, not wall clock: a backward system time step would otherwise suppress the
        # cleanup tick until the wall clock caught up again — see isConnectionAlive()
        int now_mono_us = clock_get_monotonic_us();
        if ((now_mono_us - last_cleanup_mono_us) < interval.durationMicroseconds()) {
            return;
        }
        # Update the timestamp BEFORE doing the work so concurrent callers skip;
        # worst-case benign race produces two serial cleanups.
        last_cleanup_mono_us = now_mono_us;
        try {
            cleanupIdleConnectionsIntern();
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "cleanupIdleConnections error: %s",
                log_get_masked_exception_summary(ex));
        }
    }

    #! Copying is not supported
    private copy() {
        throw "COPY-ERROR", "HttpClientConnectionManager objects cannot be copied";
    }

    #! Refuses a manager to code restricted from the functional domains of its connections (qore#6981)
    /** A manager creates its connections with the exemption of its own creations (see HttpClientCallerExemption), so
        the code that creates it decides: code restricted from \c NETWORK cannot create one, nor can code restricted
        from \c FILESYSTEM create one with CA certificate locations, which its connections read

        @throw PERMISSION-DENIED the calling code is restricted from the \c NETWORK functional domain, or from
        \c FILESYSTEM and CA certificate locations are given
    */
    private:internal static checkCreator(*hash<HttpClientConnectionManagerOptions> opts) {
        if (SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            throw "PERMISSION-DENIED", "the calling code may not create an HTTP client connection manager, as it is "
                "restricted from the NETWORK functional domain";
        }
        if ((opts.ssl_ca_file || opts.ssl_ca_path) && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
            throw "PERMISSION-DENIED", "the calling code may not give an HTTP client connection manager CA "
                "certificate locations, as it is restricted from the FILESYSTEM functional domain";
        }
    }

    #! Creates the call in which the manager makes what it keeps; see @ref owner_call
    /** @return the call, or nothing if it cannot be created, as the module is initialized for restricted code: what
        the manager makes for a caller then belongs to that caller
    */
    private:internal static *code initOwnerCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall",
                owner_step, True);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    #! Runs a step that makes or submits something that the manager keeps, so that it belongs to the manager's owner
    /** The step runs in the thread of the caller, but nothing of the caller's sandbox governs it except for its
        network and filesystem policy (see @ref owner_call; qore#9806).  The step completes once it has begun: an
        interrupt, a cancellation or a limit of the caller is raised after it.  A step must therefore not wait, and
        must not keep anything that the caller gave the manager other than plain data.  The arguments are evaluated by
        the caller; the options of the manager are read in the step.

        The connections, their submission, the pool and the watches of the races must be made here: requests of other
        callers fail otherwise.  The timers of the races are added here, so only a step can cancel them for every caller
        (see @ref cancelOwnTimer()).  The other objects (the notifiers, the waiters for a slot, the authenticators and
        the async races) are made here as a rule for all that the manager keeps, although no failure is known if a
        caller makes them.

        @param step the step; see @ref runOwnerStep()
        @param args the arguments of the step

        @return the result of the step
    */
    private:internal auto ownerStep(string step, *softlist<auto> args) {
        if (needsOwnerCall()) {
            return defer_thread_cancel(owner_call, self, step, args);
        }
        return runStep(step, args);
    }

    #! Cancels a timer of a race, if it has not fired
    /** The timers are added in steps of @ref ownerStep(), so they belong to the owner of the manager: the controller
        refuses their cancellation by the code of a sandboxed caller, and they are cancelled in such a step as well
    */
    private:internal cancelOwnTimer(int timer_id) {
        try {
            ownerStep("cancel-timer", timer_id);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "cancelTimer error: %s", log_get_masked_exception_summary(ex));
        }
    }

    #! Returns True if a step of @ref ownerStep() must run in @ref owner_call for the calling code
    /** The steps that create, pool and submit a connection are called directly if not, without the list of their
        arguments.

        @return @ref True if the manager is the host's and a sandbox governs the calling code, also a trusted
        (governed) one
    */
    private:internal bool needsOwnerCall() {
        return host_owned && owner_call && SandboxManager::isSandboxed();
    }

    #! Creates the call for the steps of a race of protocols that run after the call of the request that starts it
    /** The later candidates of the race are started on a callback worker, where no caller's policy applies: the call
        keeps the network and filesystem policy of the calling code, so that they are not made to an address either
        that this code may not connect to.

        It is created for every race of the host's manager: the policy of a caller also applies to code that no sandbox
        governs, in a trusted build that keeps this policy.

        @return the call for @ref raceStep(), or nothing if the manager belongs to a sandbox
    */
    private:internal *code newRaceCall() {
        if (host_owned && owner_call) {
            return owner_call(self, "race-call");
        }
    }

    #! Runs a step that starts a candidate of a race of protocols; see @ref newRaceCall() and @ref ownerStep()
    private:internal auto raceStep(*code race_call, string step, *softlist<auto> args) {
        return race_call ? race_call(self, step, args) : ownerStep(step, args);
    }

    #! The callback of @ref owner_call "owner_call": runs a step of a manager; see @ref runStep()
    private:internal static auto runOwnerStep(HttpClientConnectionManager mgr, string step, *list<auto> args) {
        return mgr.runStep(step, args);
    }

    #! The steps that make or submit what the manager keeps; called by @ref ownerStep() and @ref raceStep() only
    /** This is a method of the manager, as what a static method of a module makes does not belong to the sandbox that
        governs the calling code: a manager of a sandbox would not own its connections.

        @param step the name of the step
        @param args the arguments of the step
    */
    private:internal auto runStep(string step, *list<auto> args) {
        switch (step) {
            case "h1-connection":
                return makeHttp1Connection(args[0], args[1], args[2]);
            case "h2-connection":
                return makeHttp2Connection(args[0], args[1], args[2], args[3]);
            case "h3-connection":
                return makeHttp3Connection(args[0], args[1], args[2]);
            case "submit":
                return submitConnectionToControllerIntern(args[0], args[1], args[2]);
            case "pool":
                return addToPoolLocked(args[0], args[1]);
            case "notifier":
                return new EventNotifier();
            case "slot-waiter":
                return new HttpClientSlotWaiter();
            case "authenticator":
                return new HttpAuthenticator(args[0], args[1]);
            case "async-race":
                return new AsyncRace();
            case "race-call": {
                *code race_call = HttpClientConnectionManager::initOwnerCall();
                # without the call, the later candidates would be started without the policy of the caller
                if (!race_call) {
                    throw "HTTPCLIENT-INTERNAL-ERROR", "the policy of the calling code cannot be kept for the later "
                        "candidates of a race of protocols";
                }
                return race_call;
            }
            case "race-h2":
                return startRaceH2(args[0]);
            case "race-h1":
                return startRaceH1(args[0]);
            case "background-race-h1":
                return heStartH1Leg(args[0], args[1]);
            case "stagger-timer":
                return armAsyncRaceStaggerTimerIntern(args[0], args[1]);
            case "recheck-timer":
                return armAsyncRaceRecheckTimerIntern(args[0]);
            case "cancel-timer":
                return controller.cancelTimer(args[0]);
            case "watch-async-race":
                return heWatchAsyncRaceIntern(args[0]);
            case "watch-background-race":
                return heWatchBackgroundRaceIntern(args[0], args[1], args[2]);
        }
        throw "HTTPCLIENT-INTERNAL-ERROR", sprintf("unknown step %y of a connection manager", step);
    }

    #! Checks that the manager may create a connection, before it is created with an exemption (qore#6981)
    /** @throw PERMISSION-DENIED the creator of the manager did not pass its caller check
    */
    private:internal checkConnectionCreation(hash<auto> url_info, *hash<auto> proxy_info) {
        if (!creator_checked) {
            throw "PERMISSION-DENIED", "the HTTP client connection manager was not created by code that passed its "
                "caller check, so it does not create connections";
        }
        # a manager created with a proof for restricted code creates connections only with what the proof is bound
        # to: the client's target, its proxy and its CA locations, also if they were changed since (qore#7262); so does
        # the manager that trusted code created for a client that it lent to restricted code (qore#7295)
        *HttpClientCreatorProof binding = getBindingProof();
        if (binding) {
            checkBoundOrigin(url_info, binding);
            if (!binding.allowsProxy(proxy_info)) {
                throw "PERMISSION-DENIED", "the HTTP client connection manager was created for a client whose "
                    "target was given by trusted code; it does not create connections through another proxy than "
                    "the client's, or without the client's proxy";
            }
            if (!binding.allowsCaLocations(opts.ssl_ca_file, opts.ssl_ca_path)) {
                throw "PERMISSION-DENIED", "the HTTP client connection manager was created for a client whose "
                    "target was given by trusted code; it does not create connections with other CA certificate "
                    "locations";
            }
        }
    }

    #! Destructor - closes all connections, except those whose socket was taken over (see @ref closeAll())
    /** It runs in the thread that releases the last holder of the manager.  A connection whose socket the caller of an
        upgrade request took over belongs to that caller, and one that code restricted by a sandbox took out of the pool
        (see @ref HttpClientConnection::isTaken()) to that code.

        An interruption of the thread (the time limit of a sandbox whose code deletes the manager) can end the teardown
        of closeAll() early, in its drain for example: the destructor then completes it with the cancellation of the
        thread deferred, so that, as after a closeAll(), no counted call of another thread is inside the manager
        (unless the drain timed out) and no callback of the manager runs when its members are destroyed.  The drain of
        the completion waits at most its ceiling (the connect timeout, if positive, plus 5 seconds), by which a time
        limit of the sandbox can be exceeded; the interruption is raised at the next cancellation point after the
        destructor (qore#8913).  The teardown is run again after any exception of its first run (the exception is not
        logged): the second run repeats the log messages of the teardown and can wait for its drain again.
    */
    destructor() {
        try {
            closeAllIntern(True);
        } catch () {
            try {
                defer_thread_cancel(sub () { closeAllIntern(True); });
            } catch () {
                # Destructors must not propagate exceptions
            }
        }
    }

    #! Returns the AsyncSocketIoController
    /** The controller is shared by every caller of the manager, and its methods cancel the operations of any of them,
        so it is given only to code that no sandbox restricts or that owns the manager (qore#7828); code that only
        needs to run a poll operation of its own uses @ref submitPollOperation()

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
    */
    AsyncSocketIo::AsyncSocketIoController getController() {
        checkStateCaller();
        return controller;
    }

    #! Submits a poll operation to the manager's async I/O controller
    /** The operation runs on the I/O thread of the manager, as the requests of its callers do; the caller gets no
        handle on the controller, so it cannot cancel the operations of other callers.  Open to every caller (qore#7828)

        @param info the operation, as for @ref AsyncSocketIo::AsyncSocketIoController::submit(); an operation does not
        replace another, and its owner and key may not begin with \c "HttpClientConnectionManager:", the names of the
        owners and the keys of the connections of the managers

        @return the queue that receives the result of the operation, if the operation asks for one

        @throw PERMISSION-DENIED the owner or the key of the operation is one of a connection manager: the manager waits
        for the callbacks of its own owner when it closes its connections, so another operation must not have it

        @since HttpClientIo 1.0
    */
    *object<Queue<hash<SocketPollResultInfo>>> submitPollOperation(hash<SocketPollOperationInfo> info) {
        if (info.owner =~ /^HttpClientConnectionManager:/ || info.key =~ /^HttpClientConnectionManager:/) {
            throw "PERMISSION-DENIED", "the owner and the key of an operation that is submitted to the I/O controller of "
                "a connection manager may not be those of a connection manager";
        }
        return controller.submit(info);
    }

    #! Returns the in-memory trust store that server certificates are verified against, if any
    /** The object gives out no certificate; see @ref Qore::SSLTrustStore "SSLTrustStore"

        @since %HttpClientIo 1.0 (qoretechnologies/qore#7248)
    */
    *SSLTrustStore getSslTrustStore() {
        return opts.ssl_trust_store;
    }

    #! Returns the certificate pinned for the servers, if any
    /** @return the certificate given with the
        @ref HttpClientIo::HttpClientConnectionManagerOptions::ssl_pinned_cert "ssl_pinned_cert" option, or
        @ref nothing if no certificate is pinned; a client that shares the manager and gives a pin of its own checks
        that it is this one, as the connections check the servers with the pin of the manager

        @since %HttpClientIo 1.0 (qore#8723)
    */
    *SSLCertificate getSslPinnedCertificate() {
        return opts.ssl_pinned_cert;
    }

    #! Returns the TLS options of the manager, which select how the servers are verified
    /** @return the options that are set of \c ssl_verify_mode, \c accept_all_certs (only if @ref True "True"),
        \c ssl_ca_file, \c ssl_ca_path, \c ssl_trust_store and \c ssl_pinned_cert (see
        @ref HttpClientIo::HttpClientConnectionManagerOptions "HttpClientConnectionManagerOptions"); no private key is
        given out, and a trust store gives out no certificate (see @ref Qore::SSLTrustStore "SSLTrustStore")

        @since %HttpClientIo 1.0 (qore#8723)
    */
    hash<auto> getTlsOptions() {
        hash<auto> rv = {};
        if (exists opts.ssl_verify_mode) {
            rv.ssl_verify_mode = opts.ssl_verify_mode;
        }
        if (opts.accept_all_certs) {
            rv.accept_all_certs = True;
        }
        foreach string opt in (("ssl_ca_file", "ssl_ca_path", "ssl_trust_store", "ssl_pinned_cert")) {
            if (exists opts{opt}) {
                rv{opt} = opts{opt};
            }
        }
        return rv;
    }

    #! Returns a new connection manager with the options of this manager and the given TLS options
    /** For the clients of a server that the TLS options of this manager are not for, such as a server whose
        certificate is not the one that this manager pins (\c ssl_pinned_cert): the new manager has the options of
        this manager (the protocol, the timeouts, the connection and stream limits, the retry, redirect, body, encoding
        and cookie settings, and the proxy with its credentials), with their current values, its current logger (see
        @ref setLogger()) with the log masks that are registered with this manager (see @ref addLogMask()), and its
        owner, except:
        - its TLS options (\c ssl_verify_mode, \c accept_all_certs, \c ssl_ca_file, \c ssl_ca_path,
          \c ssl_trust_store and \c ssl_pinned_cert), which are replaced by those of \a tls_opts
        - the client credentials bound to the origins of this manager's client (the \c origin_tls_credentials
          option), which are not given to another server

        The client certificate and key of this manager (\c client_cert and \c client_pk), which are given to every
        server that the manager connects to, are given to the servers of the new manager too.

        The new manager has its own connections and cookie jar.  It is bound to the target of this manager's client for
        the code that this manager is lent to, as this manager is.  Only the code that may change the state of this
        manager may copy it (see @ref closeAll()), and only while this manager is not bound to the target of its
        client for it: the copy would have its secrets for other servers.

        @param tls_opts the TLS options of the new manager, as taken by
        @ref HttpClientIo::http_client_tls_manager_options() "http_client_tls_manager_options()" (\c ssl_verify_cert
        is accepted for \c ssl_verify_mode), all of which are applied, also \c ssl_pinned_cert; other keys are
        ignored

        @return the new connection manager

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own this manager; or this
        manager is bound to the target of its client for the calling code; or the calling code may not create a
        connection manager (see @ref constructor(*hash<HttpClientConnectionManagerOptions>) "constructor()")
        @throw HTTPCLIENT-OPTION-ERROR the value of \c ssl_pinned_cert in \a tls_opts is not a certificate

        @since %HttpClientIo 1.0 (qore#8723)
    */
    HttpClientConnectionManager copyWithTlsOptions(hash<auto> tls_opts) {
        return copyIntern(tls_opts, False);
    }

    #! Returns a new connection manager for the requests of this manager's client to another origin
    /** As @ref copyWithTlsOptions(), for the requests of the client of this manager to another origin than the one
        that the TLS options of this manager are given for, such as an OAuth2 token endpoint: a verification opt-out,
        a pinned certificate and a client certificate apply only to the origin that they are given for (see
        @ref hasOriginBoundTlsOptions(); qore#9124), so the new manager:
        - verifies the server (\c SSL_VERIFY_PEER), whatever the process-wide TLS verification mode and the opt-outs
          of this manager and of \a tls_opts, and has no pinned certificate
        - has the trust options of this manager (\c ssl_ca_file, \c ssl_ca_path and \c ssl_trust_store), which those
          of \a tls_opts, such as the trust options that \c RestClient::rest_tls_options_for_url() gives another
          origin, replace
        - has the client credentials bound to the origins of this manager's client (the \c origin_tls_credentials
          option), which are presented only to those origins and refuse a request to another origin, as by this
          manager
        - does not have the client certificate and key of the options of this manager (\c client_cert and
          \c client_pk)

        @param tls_opts the TLS options of the new manager, as for @ref copyWithTlsOptions()

        @return the new connection manager

        @throw PERMISSION-DENIED as for @ref copyWithTlsOptions()
        @throw HTTPCLIENT-OPTION-ERROR as for @ref copyWithTlsOptions()

        @since %HttpClientIo 1.0 (qore#9124)
    */
    HttpClientConnectionManager copyForOtherOrigin(hash<auto> tls_opts) {
        return copyIntern(tls_opts, True);
    }

    #! Returns a new connection manager with other TLS options; see copyWithTlsOptions() and copyForOtherOrigin()
    private:internal HttpClientConnectionManager copyIntern(hash<auto> tls_opts, bool other_origin) {
        # a manager that is bound to the target of its client for the calling code creates connections only to that
        # target, which a copy for other servers would not be
        if (getBindingProof()) {
            throw "PERMISSION-DENIED", "a connection manager that was created for a client whose target was given by "
                "trusted code cannot be copied by the code that it was lent to";
        }
        checkStateCaller("copy");
        hash<HttpClientConnectionManagerOptions> new_opts = opts;
        remove new_opts.ssl_verify_mode;
        new_opts.accept_all_certs = False;
        if (!other_origin) {
            remove new_opts.ssl_ca_file;
            remove new_opts.ssl_ca_path;
            remove new_opts.ssl_trust_store;
        }
        remove new_opts.ssl_pinned_cert;
        remove new_opts.logger;
        if (other_origin) {
            # the client certificate of the options applies only to the origin of this manager's client (qore#9124)
            remove new_opts.client_cert;
            remove new_opts.client_pk;
        }
        new_opts += http_client_tls_manager_options(tls_opts);
        if (other_origin) {
            # the server of another origin is verified, whatever the process-wide mode and the opt-outs of this
            # manager and of the TLS options given, which apply only to the origin of this manager's client; a pin
            # applies only to its own origin as well (qore#9124)
            new_opts.ssl_verify_mode = (new_opts.ssl_verify_mode ?? 0) | SSL_VERIFY_PEER;
            new_opts.accept_all_certs = False;
            remove new_opts.ssl_pinned_cert;
        }
        list<code<string(string)>> masks;
        {
            # the current logger and masks, which setLogger() and addLogMask() change after the manager was created
            Mutex al = HttpClientDeferredLog::lock(log_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            *LoggerInterface current_logger = log_masker.getLoggerIntern(log_masker_key);
            if (current_logger) {
                new_opts.logger = current_logger;
            }
            masks = log_masks.values() ?? ();
        }
        HttpClientConnectionManager rv(new_opts);
        if (body_size_limit) {
            rv.limitMaxResponseBodySize(body_size_limit);
        }
        # the copy is the owner's, and is bound to the target of the client for the code that the manager is lent to,
        # as the manager is
        rv.owner_pgm_id = owner_pgm_id;
        rv.lent_proof = lent_proof;
        if (other_origin && origin_tls_credentials) {
            # the credentials bound to origins, which govern those origins themselves
            rv.origin_tls_credentials = origin_tls_credentials;
            rv.client_credential_origins = client_credential_origins;
        }
        foreach code<string(string)> mask in (masks) {
            rv.addLogMaskIntern(mask);
        }
        return rv;
    }

    #! Returns the cookie jar (NOTHING if cookies are disabled)
    /** The jar's cookies are sent with the requests of every caller of the manager: code that a sandbox restricts and
        that does not own the manager gets a copy of the jar, so that it reads the cookies but cannot change the jar
        that the manager uses (see @ref storeResponseCookies(), which refuses such code)

        @param proof the proof of the client that the host's connection created for the calling code, which gets the
        manager's own jar when the manager is the host's (see HttpClientCreatorProof)

        @return the CookieJar instance (for code that a sandbox restricts and that does not own the manager, a copy of
        it), or NOTHING if \c enable_cookies is False
    */
    *CookieJar getCookieJar(*HttpClientCreatorProof proof) {
        if (!cookie_jar || isStateCaller(proof)) {
            return cookie_jar;
        }
        return cookie_jar.copy();
    }

    #! Leases an exclusive connection for a persistent (connection-scoped) session
    /** The returned connection is marked leased: the pool reuse scan skips it so no other
        request borrows it, and requests belonging to the session reach it via the session
        pin (@ref pinConnection()).  This is required for the connection-scoped persistent
        transaction protocol on HTTP/1.1, where the server binds a session to one physical
        connection and reads subsequent requests off that same socket.

        The caller MUST eventually call @ref releaseConnection() to return the connection to the
        pool (clean) or close it (errored).

        @param url the target URL (only scheme, host, and port are used)
        @param non_blocking retained plumbing only (see @ref acquireStream())

        @return the leased connection

        @note The connection does not hold the manager, whose deletion closes it: keep the manager until the
        connection was released

        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL (an internal error)
        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7570):
        the session of a lease is pinned (see pinConnection()), which such code cannot do

        @since HttpClientIo 1.0
    */
    HttpClientConnection leaseConnection(string url, *bool non_blocking) {
        checkLeaseCaller();
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        maybeCleanupIdle();

        hash<UrlInfo> url_info = parseRequestUrl(url);

        bool from_pool = False;
        bool unreserved = False;
        HttpClientConnection conn = getConnection(url_info, \from_pool, non_blocking, \unreserved);
        bool leased_set = False;
        bool released_res = unreserved;
        on_error {
            defer_thread_cancel(sub () {
                if (leased_set) {
                    conn.setLeased(False);
                }
                if (!released_res) {
                    conn.releaseStreamReservation();
                }
            });
        }
        conn.checkTls(url_info.protocol == "https");
        # Exclude the connection from the pool reuse rotation for the session's lifetime.  The
        # stream reservation held by getConnection() blocks concurrent reuse until leased is set
        # (an HTTP/1.1 connection has exactly one stream slot), so there is no reuse window.
        conn.setLeased(True);
        leased_set = True;
        conn.setAllowGetBody(opts.allow_get_body);
        # a reservation that getConnection() did not take is not released (#6193)
        if (!released_res) {
            released_res = True;
            conn.releaseStreamReservation();
        }
        log(LoggerLevel::DEBUG, "leased %s connection %d to %s:%d for a persistent session",
            conn.getProtocol(), conn.getConnectionId(), http_client_msg_host(url_info.host), url_info.port);
        return conn;
    }

    #! Releases a connection previously obtained from @ref leaseConnection()
    /** @param conn the leased connection
        @param discard if @ref True the connection is closed and evicted from the pool (use on
        error — a failed persistent op can leave the socket in an indeterminate state, and closing
        is the deterministic signal for the server to roll back and tear down the transaction); if
        @ref False (the default) the connection is returned to the pool for reuse

        @since HttpClientIo 1.0
    */
    releaseConnection(HttpClientConnection conn, *bool discard) {
        checkLeaseCaller();
        releaseConnectionIntern(conn, discard);
    }

    #! Releases a leased connection; see releaseConnection(), whose caller check is made by the caller
    private:internal releaseConnectionIntern(HttpClientConnection conn, *bool discard) {
        *hash<auto> close_entry;
        # nothing is logged before the state is changed, so that a logger that always raises an exception or a pending
        # cancellation of the thread cannot leave a leased connection wedged in the pool; what the connection logs while
        # it is closed is passed on after the deferral
        {
            HttpClientDeferredLog::enter();
            on_exit HttpClientDeferredLog::leave();
            defer_thread_cancel(sub () {
                close_entry = releaseConnectionStateIntern(conn, discard);
            });
        }
        logReleasedConnectionIntern(conn, discard, close_entry);
    }

    #! Releases a leased connection without logging; called with interrupts deferred, in a deferred-log section
    /** The caller leaves the section and logs the release with logReleasedConnectionIntern() after the deferral, in
        which the code of a logger would run past an interrupt or a limit of its sandbox

        @param conn the leased connection
        @param discard @ref True to remove the connection from the pool and close it

        @return the record of the close, if the connection was closed and this could be recorded
    */
    private:internal *hash<auto> releaseConnectionStateIntern(HttpClientConnection conn, *bool discard) {
        on_exit conn.setLeased(False);
        if (!discard) {
            return;
        }
        *string key = conn.getPoolKey();
        if (key) {
            removeConnectionFromPool(key, conn);
        }
        *hash<auto> close_entry;
        try {
            close_entry = recordClose(conn, "the leased connection was discarded");
        } catch (hash<ExceptionInfo> ex) {
        }
        try {
            conn.close();
        } catch (hash<ExceptionInfo> ex) {
        }
        return close_entry;
    }

    #! Logs the release of a leased connection
    /** @param conn the connection
        @param discard @ref True if the connection was closed
        @param close_entry the value returned by releaseConnectionStateIntern()
    */
    private:internal logReleasedConnectionIntern(HttpClientConnection conn, *bool discard, *hash<auto> close_entry) {
        if (close_entry) {
            logRecordedClose(close_entry);
        }
        if (discard) {
            log(LoggerLevel::DEBUG, "discarding leased %s connection %d",
                conn.getProtocol(), conn.getConnectionId());
        } else {
            log(LoggerLevel::DEBUG, "released leased %s connection %d back to the pool",
                conn.getProtocol(), conn.getConnectionId());
        }
    }

    #! Pins a leased connection for the lifetime of a persistent session
    /** While pinned, @ref getConnection() returns this connection for every request/stream to the
        same scheme, host and port, so the requests ride the leased socket instead of pooled ones.  Set once
        when the session opens and cleared with @ref unpinConnection() when it closes; it is
        session-scoped (not per request) so it works no matter which thread issues a request.  This
        manager is per remote connection, so the pin only affects that connection's own traffic.

        The pin carries every request of the manager, so code that a sandbox restricts and whose %Program does not
        own the manager cannot set it, and a connection that restricted code took out of the pool is never pinned
        (qore#7544).

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager, or
        restricted code took the connection

        @since HttpClientIo 1.0
    */
    pinConnection(HttpClientConnection conn) {
        checkPinCaller();
        if (conn.isTaken()) {
            throw "PERMISSION-DENIED", "a connection that code that a sandbox restricts took out of the pool cannot be "
                "pinned";
        }
        Mutex al = HttpClientDeferredLog::lock(pin_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        pinned_conn = conn;
    }

    #! Clears the persistent-session connection pin
    /** @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7544)

        @since HttpClientIo 1.0
    */
    unpinConnection() {
        checkPinCaller();
        unpinConnectionIntern();
    }

    #! Returns a closure that ends the persistent session of a pinned leased connection, for the code that may now
    /** The closure clears the pin (as unpinConnection() does) and releases the connection (as releaseConnection()
        does, with its argument as \a discard).  The caller is checked when the closure is returned, as
        unpinConnection() and releaseConnection() check it, and not when it is called: the session that leased and
        pinned the connection takes the closure when it is opened, so that its destructor ends it whoever's code
        releases the session, also the host that releases a session that a sandbox opened, whose code the checks
        would refuse (qore#9608).

        It is given only to code that may unpin and release the connection when it asks for it, so it gives that code
        no right that it does not have; it must not be given to other code.

        @param conn the leased connection of the session

        @return a closure that ends the session of \a conn: it clears the pin and releases the connection, closing it
        if its argument is @ref True; it raises no exception of the logger

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager

        @since HttpClientIo 1.8
    */
    code<nothing(*bool)> getSessionCloser(HttpClientConnection conn) {
        checkPinCaller();
        checkLeaseCaller();
        return sub (*bool discard) {
            *hash<auto> close_entry;
            # logged after the deferral, also what the connection logs while it is closed, so that an interrupt or a
            # limit of its sandbox stops the code of a logger as anywhere else
            {
                HttpClientDeferredLog::enter();
                on_exit HttpClientDeferredLog::leave();
                defer_thread_cancel(sub () {
                    close_entry = endSessionIntern(conn, discard);
                });
            }
            # The session has ended: an exception of the logger is not the result of the call that ends it, and an
            # interrupt or a limit is raised again at the next cancellation point
            try {
                logReleasedConnectionIntern(conn, discard, close_entry);
            } catch (hash<ExceptionInfo> ex) {
            }
        };
    }

    #! Ends the session of a leased connection; called with interrupts deferred, in a deferred-log section
    /** A cancellation of the thread would be raised again by the first lock, and an interrupt or a limit of its sandbox
        too, for code that the sandbox governs or once the time for cleanups is used up: the connection would stay
        pinned and leased, and every later request would be sent on it.  The pin of another connection stays.  The pin
        is cleared and the connection is released in one deferral: nothing stops the thread between the two

        @param conn the leased connection
        @param discard @ref True to close the connection

        @return the record of the close; see releaseConnectionStateIntern()
    */
    private:internal *hash<auto> endSessionIntern(HttpClientConnection conn, *bool discard) {
        {
            Mutex al = HttpClientDeferredLog::lock(pin_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            if (pinned_conn === conn) {
                remove pinned_conn;
            }
        }
        return releaseConnectionStateIntern(conn, discard);
    }

    #! Clears the persistent-session connection pin; see unpinConnection(), whose caller check is made by the caller
    private:internal unpinConnectionIntern() {
        Mutex al = HttpClientDeferredLog::lock(pin_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        remove pinned_conn;
    }

    #! Raises an exception if restricted code that does not own the manager leases or releases a connection (qore#7570)
    /** A leased connection is the manager's: the session that uses it is pinned (see pinConnection()), which restricted
        code that does not own the manager cannot do, and releasing it closes it or gives it back to the pool, which the
        host's requests use, so the code gets no connection to lease and may release none

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
    */
    private:internal checkLeaseCaller() {
        bool restricted;
        try {
            restricted = SandboxManager::isRestricted();
        } catch (hash<ExceptionInfo> ex) {
            restricted = True;
        }
        if (!restricted) {
            return;
        }
        *int caller = SandboxManager::getCallerProgramId();
        if (!exists caller || !exists owner_pgm_id || caller != owner_pgm_id) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot lease or release a connection of a "
                "connection manager that it does not own";
        }
    }

    #! Raises an exception if restricted code that does not own the manager changes the state of its connections (qore#7828)
    /** The connections, the races and the I/O controller of a manager serve the requests of every caller of it:
        restricted code that does not own the manager may not close them, clean them up, migrate them, tear down a race of
        another caller or take the controller, which would fail the requests of the other callers (see
        checkAcquireCaller()).  Read-only information (getConnectionInfo(), getStats()) stays open.

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
    */
    private:internal checkStateCaller(string what = "change the state of the connections of",
                                      *HttpClientCreatorProof proof) {
        if (!isStateCaller(proof)) {
            throw "PERMISSION-DENIED", sprintf("code that a sandbox restricts cannot %s a connection manager that it does "
                "not own", what);
        }
    }

    #! Returns @ref True if the calling code may change the state that the callers of the manager share (qore#7828)
    /** @return @ref True if the calling code is not restricted by a sandbox, owns the manager, or gives the proof of
        the manager's owner, or if a sandbox governed the creation of the manager and code that no sandbox restricts
        called it through library code only (see calledByTrustedCode()); see checkStateCaller()
    */
    private:internal bool isStateCaller(*HttpClientCreatorProof proof) {
        bool restricted;
        try {
            restricted = SandboxManager::isRestricted();
        } catch (hash<ExceptionInfo> ex) {
            restricted = True;
        }
        if (!restricted || isOwnerCaller(proof)) {
            return True;
        }
        # the code of a manager that a sandbox created runs governed by that sandbox, so isRestricted() is True also
        # for trusted code that calls it (such as the host that sets the logger of a client that a sandbox created, or
        # that releases the last reference to it), whose Program is not the owner's: the code that called the manager
        # through library code only decides, without the provenance of the manager and of the objects that called it
        # for that code (qore#9623); not in isOwnerCaller(), whose callers allow the owner only (qore#9686)
        return SandboxManager::isGovernedObject(self) && HttpClientConnectionManager::calledByTrustedCode();
    }

    #! Returns @ref True if the calling code owns the manager or gives the proof of the manager's owner
    private:internal bool isOwnerCaller(*HttpClientCreatorProof proof) {
        # the proof that the host's connection or client holds is given by the module code that creates and watches the
        # client for the code that the connection is lent to; that code cannot take it, and a proof is the host's only
        # if its owner is the manager's (qore#7262)
        if (proof && exists owner_pgm_id && HttpClientCreatorProof::genuine(proof)
            && proof.getOwnerProgramId() == owner_pgm_id) {
            return True;
        }
        *int caller = SandboxManager::getCallerProgramId();
        return exists caller && exists owner_pgm_id && caller == owner_pgm_id;
    }

    #! Returns @ref True if code that no sandbox restricts called the running code through library module code only
    /** The walk of @ref Qore::SandboxManager::getImmediateCallerPast() "SandboxManager::getImmediateCallerPast()"
        passes the frames of each library module that it reaches, until it reaches other code: the code of a %Program
        that is not restricted, for which it returns @ref True; restricted code, code whose caller is unknown, or
        library code that is not the code of a registered module end it with @ref False, as does an error of the walk
        (qore#9623)
    */
    private:internal static bool calledByTrustedCode() {
        list<string> modules = ();
        while (True) {
            *hash<ImmediateCallerInfo> caller;
            try {
                caller = modules
                    ? SandboxManager::getImmediateCallerPast(modules)
                    : SandboxManager::getImmediateCaller();
            } catch (hash<ExceptionInfo> ex) {
                # the caller cannot be determined: fails closed
                return False;
            }
            if (!caller || caller.restricted) {
                return False;
            }
            if (!caller.library) {
                return True;
            }
            # a module whose frames were passed already cannot be the caller; fails closed
            if (!exists caller.module || inlist(caller.module, modules)) {
                return False;
            }
            modules += caller.module;
        }
    }

    #! Raises an exception if the cookie jar is the manager's own and the calling code is restricted and does not own the manager
    /** A client that shares the cookie jar of its manager (see
        @ref RestClientIo::RestClientIo::storeClientCookies() "RestClientIo::storeClientCookies()") asks before its
        caller stores cookies in the jar, which the requests of every caller of the manager send; a jar of another kind
        is not checked

        @param jar the cookie jar

        @throw PERMISSION-DENIED the jar is the manager's, and the calling code is restricted by a sandbox and does
        not own the manager (qore#7837)

        @since HttpClientIo 1.0
    */
    checkCookieJar(*CookieJar jar) {
        if (isOwnJar(jar)) {
            checkStateCaller("store cookies in the jar of");
        }
    }

    #! Returns a cookie jar of a client for the calling code: a copy of it for a non-owner if it is the manager's own
    /** A client that shares the cookie jar of its manager (see
        @ref RestClientIo::RestClientIo::getCookieJar() "RestClientIo::getCookieJar()") gives its caller the jar that
        this method returns: the cookies of the manager's jar are sent with the requests of every caller of the
        manager, so code that a sandbox restricts and that does not own the manager reads them in a copy and cannot
        change the jar (as checkCookieJar() refuses it to store cookies in it); a jar of another kind is returned as
        it is

        @param jar the cookie jar

        @return \a jar, or a copy of it if it is the manager's own jar and the calling code is restricted by a sandbox
        and does not own the manager

        @since HttpClientIo 1.3
    */
    *CookieJar getCallerCookieJar(*CookieJar jar) {
        if (!isOwnJar(jar) || isStateCaller()) {
            return jar;
        }
        return jar.copy();
    }

    #! Returns @ref True if the cookie jar is the manager's own, which holds the cookies of the host (qore#7837)
    private:internal bool isOwnJar(*CookieJar jar) {
        return jar && cookie_jar && get_object_unique_hash(jar) == get_object_unique_hash(cookie_jar);
    }

    #! Raises an exception if restricted code that does not own the manager asks for a pooled connection (qore#7813)
    /** A pooled connection serves the requests of every caller of the manager: restricted code that does not own the
        manager is not given it, as it could close it or lease it while a request of the host uses it (see
        checkLeaseCaller())

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
    */
    private:internal checkAcquireCaller() {
        bool restricted;
        try {
            restricted = SandboxManager::isRestricted();
        } catch (hash<ExceptionInfo> ex) {
            restricted = True;
        }
        if (!restricted) {
            return;
        }
        *int caller = SandboxManager::getCallerProgramId();
        if (!exists caller || !exists owner_pgm_id || caller != owner_pgm_id) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot acquire a pooled connection of a "
                "connection manager that it does not own";
        }
    }

    #! Raises an exception if restricted code that does not own the manager changes its pin (qore#7544)
    private:internal checkPinCaller() {
        bool restricted;
        try {
            restricted = SandboxManager::isRestricted();
        } catch (hash<ExceptionInfo> ex) {
            restricted = True;
        }
        if (!restricted) {
            return;
        }
        *int caller = SandboxManager::getCallerProgramId();
        if (!exists caller || !exists owner_pgm_id || caller != owner_pgm_id) {
            throw "PERMISSION-DENIED", "code that a sandbox restricts cannot change the pinned connection of a "
                "connection manager that it does not own";
        }
    }

    #! Returns the pinned persistent-session connection, or @ref nothing
    private *HttpClientConnection getPinnedConnection() {
        Mutex al = HttpClientDeferredLog::lock(pin_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        return pinned_conn;
    }

    #! Acquires a stream handle for the given URL
    /** The \c url parameter is used only for connection pooling (host:port extraction
        and protocol selection). The URL's path component is \b not used for requests —
        callers must pass the full request path to
        @ref request(), @ref acquireAndStartStreaming(), or
        @ref HttpClientStreamHandle::request() "stream.request()".

        The requests of the stream are sent with the header fields as given: a login in the URL is not added; use
        @ref addUrlLogin() to add it.

        @param url the target URL (e.g., \c "https://example.com"); only the scheme,
        host, and port are used for connection management
        @param non_blocking retained plumbing only — superseded by the dedicated
        @ref acquireConnectionAsync() entry, which is the cancelable,
        non-blocking happy-eyeballs path for poll-op callers (connection-monitor
        ping / pre-warm).  This parameter no longer alters connection
        establishment; @ref acquireStream() always uses the synchronous request
        path.  Kept optional so existing @c acquireStream(url) callers are
        unaffected.
        @param timeout_ms the most time to wait for a connection: for the happy-eyeballs race of the \c "auto"
        protocol and for a connection that another request is creating; if it runs out, \c HTTPCLIENT-TIMEOUT is
        raised; also for the wait of sandboxed code for connections made for code under another sandbox (see
        \c max_connections_per_host).  Each connection's own connect phase is bounded by the \c connect_timeout option,
        also when the wait for it ends first: a happy-eyeballs race that the timeout cuts off goes on in the background,
        and its winner is pooled for later requests.  Without a value, or with a value of 0 or less, the waits are
        bounded by the \c connect_timeout option only.  A connection that is still connecting can be returned: the
        stream's request waits for it with its own timeout (see
        @ref HttpClientStreamHandle::request() "request()").

        @note The requests of the connection manager (@ref request(), @ref submitRequestAsync(),
        @ref acquireAndStartStreaming(), @ref requestAsync()) acquire their streams internally, not through this
        method, so a subclass that overrides it does not intercept them

        @return a stream handle ready for submitting requests

        @throw HTTPCLIENT-URL-ERROR if the URL is invalid
        @throw HTTPCLIENT-CAPACITY-ERROR if no connection can be acquired
        @throw HTTPCLIENT-TIMEOUT \a timeout_ms ran out before a connection was acquired (since HttpClientIo 1.0)
        @throw HTTPCLIENT-NOT-READY called in the continuePoll() of a poll operation (see
        @ref Qore::AsyncIoController::onIoExecutionPath() "AsyncIoController::onIoExecutionPath()") when a connection
        would have to be waited for: the happy-eyeballs race of a new connection of the \c "auto" protocol, a new
        \c "auto" HTTP/2 connection without HTTP/3 (for example through an HTTP proxy or with \c enable_http3 disabled,
        which waits for the TLS/ALPN handshake to fall back to HTTP/1.1), a connection that another request is
        creating, or connections that the sandbox of the caller cannot decide on yet; acquire a connection with @ref
        acquireConnectionAsync() and call it again
    */
    HttpClientStreamHandle acquireStream(string url, *bool non_blocking, *timeout timeout_ms,
            *reference<bool> expired_before_wait) {
        return acquireStreamUntil(url, non_blocking,
            timeout_ms > 0 ? clock_get_monotonic_us() + timeout_ms * 1000 : NOTHING,
            \expired_before_wait);
    }

    #! Acquires a stream handle for the current target of a redirect chain
    /** As @ref acquireStream() with the target of the redirect state, for a client that follows redirects itself:
        the server of a target of another origin than that of the original request is verified whatever the opt-out
        of this manager (see @ref verifiesRedirectTarget(); qore#9124); other targets are acquired with
        @ref acquireStream()

        @param rf the redirect state of the request
        @param timeout_ms the most time to wait for a connection; see @ref acquireStream()

        @return a stream handle ready for submitting requests

        @throw HTTPCLIENT-CONNECT-ERROR the server of a target of another origin was not verified (with the error of
        the TLS handshake), as well as the errors of @ref acquireStream()

        @since HttpClientIo 1.0
    */
    HttpClientStreamHandle acquireRedirectStream(HttpRedirectFollower rf, *timeout timeout_ms) {
        if (verifiesRedirectTarget(rf)) {
            return acquireStreamUntil(rf.getOrigin(), NOTHING,
                timeout_ms > 0 ? clock_get_monotonic_us() + timeout_ms * 1000 : NOTHING, NOTHING, True);
        }
        return acquireStream(rf.getOrigin(), NOTHING, timeout_ms);
    }

    #! Acquires a stream handle for the given URL by a deadline
    /** @param url the target URL
        @param non_blocking retained plumbing only (see @ref acquireStream())
        @param deadline the time by which the connection must be acquired, if any, on the monotonic clock in
        microseconds (@ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()"); see @ref acquireStream()

        @return a stream handle ready for submitting requests

        @throw HTTPCLIENT-TIMEOUT the deadline passed before a connection was acquired, also when the acquisition would
        need no wait (an idle pooled connection, or the pinned connection of a session; qore#8559)
    */
    private HttpClientStreamHandle acquireStreamUntil(string url, *bool non_blocking, *int deadline,
            *reference<bool> expired_before_wait, *bool verify_tls) {
        if (exists expired_before_wait) {
            expired_before_wait = False;
        }
        # test hook (a debug build of the library only): before the acquisition deadline is checked (qore#8309)
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_before_acquire_hook) {
            callBeforeAcquireHook(url, deadline);
        }
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        # Opportunistically evict idle connections on request entry so the pool
        # doesn't grow unboundedly under churn.  Throttled to at most once per
        # cleanup-interval window; see maybeCleanupIdle().
        maybeCleanupIdle();

        # a target whose server is verified whatever the opt-out of this manager has connections of its own
        hash<auto> url_info = parseAcquisitionUrl(url, verify_tls);

        # no attempt starts once the deadline has passed (qore#8559): getConnection() checks it only before a wait, so
        # an acquisition that needs none (the pinned connection of a session, or an idle pooled connection with a free
        # stream) would otherwise start a request after the deadline
        if (deadline) {
            getAcquireWaitMs(deadline, getPoolKey(url_info), False, \expired_before_wait);
        }

        bool from_pool = False;
        # set if no stream of the connection was reserved: a new connection whose connect failed or that is closing
        # (see HttpClientConnection::isClosing(); an HTTP/3 connection whose QUIC session ended is closed before it is
        # returned, qore#9137); its request raises the connection's error, and no reservation is marked or released
        # (#6193; see getConnection())
        bool unreserved;
        HttpClientConnection conn = getConnection(url_info, \from_pool, non_blocking, \unreserved, deadline,
            \expired_before_wait);

        # Create protocol-appropriate stream handle; release the reservation
        # if the constructor throws to avoid leaking a pending slot
        HttpClientStreamHandle stream;
        try {
            if (conn instanceof Http1ClientConnection) {
                stream = new Http1ClientStreamHandle(cast<Http1ClientConnection>(conn),
                    opts.request_timeout, logger, opts.connect_timeout);
            } else if (conn instanceof Http2ClientConnection) {
                stream = new Http2ClientStreamHandle(cast<Http2ClientConnection>(conn),
                    opts.request_timeout, logger, opts.connect_timeout);
            } else {
                stream = new Http3ClientStreamHandle(conn, opts.request_timeout, logger,
                    opts.connect_timeout);
            }
        } catch () {
            if (!unreserved) {
                defer_thread_cancel(sub () { conn.releaseStreamReservation(); });
            }
            rethrow;
        }
        if (!unreserved) {
            HttpClientIoSocketAccess::markReservationHeld(stream);
        }
        # the connection does not hold the manager, whose destructor closes it
        HttpClientIoSocketAccess::setManager(stream, self);
        # checked again before a request is submitted, whatever connection was found
        HttpClientIoSocketAccess::setTlsRequired(stream, url_info.protocol == "https");
        conn.setAllowGetBody(opts.allow_get_body);
        limitConnectionBodySize(conn);
        if (body_size_limit) {
            stream.limitMaxResponseBodySize(body_size_limit);
        }
        stream.setMaxResponseBodySize(opts.max_response_body_size);
        stream.setAssumedEncoding(opts.assume_encoding);
        stream.setDecodeContent(!opts.encoding_passthru);
        stream.setIoTimeout(opts.io_timeout);
        if (from_pool) {
            stream.markConnectionReused();
            # a pooled connection that is ready has shown that its protocol works (qore#9143)
            if (conn.isReady()) {
                stream.markConnectionReady();
            }
            # a connection that served requests can be recycled by the server; one that only connected (the
            # connection that a poll operation connects before it takes a stream from the pool) cannot (qore#9143)
            if (conn.hasCarriedRequest()) {
                stream.markConnectionServed();
            }
        }
        # the first request submitted on a connection tells the code waiting for the first connection (qore#7274)
        if (first_connection_callback) {
            stream.setSubmittedCallback(\notifyFirstConnection());
        }
        return stream;
    }

    #! Sets the code that is called once, when the first request is submitted on a connection of this manager
    /** A request can be submitted only on a connection that is established: connected, and with the TLS handshake
        made for HTTPS.  The code is therefore called once a connection of the manager was made successfully, whatever
        the request's result; a connection that cannot be made (a closed port, a refused certificate) never calls it.
        It is called once, in the thread that submitted the request, and is then removed; an exception that it raises
        is logged and ignored.  @ref ConnectionProvider::AbstractConnection::getAsync() "AbstractConnection::getAsync()"
        sets it to mark its connection up when the client that it created was first connected (qore#7274).

        @param cb the code to call, or @ref nothing to remove the code set before

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
        @throw SANDBOX-OBJECT-ACCESS-ERROR the caller is sandboxed and its sandbox did not create the manager

        @since HttpClientIo 1.0
    */
    setFirstConnectionCallback(*code<nothing()> cb, *HttpClientCreatorProof proof) {
        checkStateCaller("set the first connection callback of", proof);
        # the code runs in the thread of any user of the manager, so a sandbox that allows uncontrolled APIs does not
        # let its code set it either (qore#9686)
        if (!isOwnerCaller(proof)) {
            SandboxManager::checkObjectOwnedByCaller(self, "set the first connection callback of");
        }
        Mutex al = HttpClientDeferredLog::lock(first_connection_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        first_connection_callback = cb;
    }

    #! Calls the first connection callback once, if it is still set
    private:internal notifyFirstConnection() {
        *code<nothing()> cb;
        {
            Mutex al = HttpClientDeferredLog::lock(first_connection_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            cb = remove first_connection_callback;
        }
        if (cb) {
            cb();
        }
    }

    #! Ensures a connection to the given URL is being established, returning an EventNotifier
    /** Acquires a stream handle (initiating TCP/TLS connection if needed) and returns an
        EventNotifier that fires when the connection becomes ready or closes.  The stream
        handle is immediately released after getting the notifier, so it does not hold a
        concurrent stream slot.

        Use this to pre-warm a connection asynchronously while performing other work (e.g.,
        an OAuth2 token refresh).  The returned notifier can be polled in a state-machine
        continuePoll() to detect connection readiness without blocking.

        @param url the target URL (only scheme, host, and port are used)

        @return an EventNotifier to poll for readiness, or NOTHING if the connection is
        already ready; for sandboxed code, it can also be signaled for a connection of other code that the caller may
        not use (see @ref acquireConnectionAsync())

        @throw HTTPCLIENT-CAPACITY-ERROR as acquireConnectionAsync() (qore#8964)
    */
    *EventNotifier ensureConnectionAsync(string url) {
        # Delegate to the V2 cancelable non-blocking entry so pre-warm uses the
        # same real H3/H2 happy-eyeballs race as the connection-monitor ping op
        # (and shares its per-key race state).  Never blocks the caller.
        # the connection is not given to the caller, so the check of acquireConnectionAsync() does not apply
        *HttpClientConnection conn_out;
        *HttpClientUndecidedWait undecided_out;
        return acquireConnectionAsyncIntern(url, \conn_out, \undecided_out);
    }

    #! Acquires a stream and starts streaming with automatic retry on stale connections
    /** If the server closed the connection between acquisition and streaming start
        (a race inherent in pooled HTTP/1.1 connections), this method retries with a
        fresh connection up to \c HttpClientConnectionManagerOptions::max_request_retries times.

        The request is sent with the header fields as given: a login in the URL is not added; use @ref addUrlLogin() to
        add it.

        @param url the target URL; only scheme, host, and port are used for connection
        management — the URL's path is \b not prepended to \c path
        @param method HTTP method (e.g., "POST")
        @param path the full request path to send (must include any base path from the URL)
        @param headers request headers (optional)
        @param body_streaming if True, the request body is sent with
        @ref HttpClientStreamHandle::sendData() "sendData()" while the response is read (with chunked transfer encoding over HTTP/1.1)
        @param body request body (optional)
        @param deadline_us a deadline for the start of the request on the monotonic clock, in microseconds, as returned
        by @ref Qore::clock_get_monotonic_us() "clock_get_monotonic_us()", which applies if it is earlier than the end
        of the \c request_timeout option: for a request that is part of a longer operation with a time limit of its own
        (since HttpClientIo 1.0, qore#6850)
        @param connection_ready an optional callback that each attempt calls in the calling thread with its stream once
        the connection of the attempt is established (see @ref HttpClientStreamHandle::waitForConnection()) and
        before its request is sent: it can read the connection with the stream's read-only accessors (for example
        @ref HttpClientStreamHandle::getTlsExporter() "getTlsExporter()" for a channel binding) and returns header
        fields that are added to the request of that attempt, replacing a field of the same name in any case; an
        exception that it raises ends the request at once, unchanged and without a retry, and the connection of the
        attempt is closed (see @ref HttpClientStreamHandle::abandonConnection()), so that no other request uses a
        connection that the callback refused, unless the callback ended the stream itself (with
        @ref HttpClientStreamHandle::abandonConnection() "abandonConnection()" or
        @ref HttpClientStreamHandle::cancel() "cancel()"); the whole connection is closed: on an HTTP/2 or HTTP/3
        connection that the manager shares, this also ends the other requests on it.  The callback must not start or
        submit the request on the stream itself (with @ref HttpClientStreamHandle::startStreaming() "startStreaming()",
        @ref HttpClientStreamHandle::submitAsync() "submitAsync()" or another request method): the manager starts it
        once the callback returns.  If the callback does, the manager's start of the attempt raises
        \c HTTPCLIENT-STATE-ERROR, which is handled as the error of the attempt: the request can be sent again, on the
        same shared HTTP/2 or HTTP/3 connection or on another one (an idempotent request, for example), so that the
        server can get it twice, and the stream that the callback started is not returned, nor is its response; a
        callback that cancels the stream and returns without an exception ends the attempt in the same way, and the
        request can be retried with the callback called again (since HttpClientIo 1.2, qore#9155)

        @return the stream handle ready for reading

        @throw HTTPCLIENT-CONNECT-ERROR if the connection cannot be established
        @throw HTTPCLIENT-TIMEOUT the request was not started within the \c request_timeout option (or by
        \a deadline_us), which bounds the acquisition of the connection and the wait for it to become ready, over all
        attempts; no attempt starts once it has run out.
        A connection that was not established in that time is named with its target and the time waited (\c host,
        \c port and \c timeout_ms in the argument), and a timeout of a request that retried a connection error
        gives that error (\c last_attempt_error in the argument).  An attempt that fails with an error that would
        be retried when the time of the request has run out (also as it runs out) ends the request with this timeout
        too, with the error of that attempt (\c last_attempt_error), whichever of the two the attempt saw first
        (see throwAttemptTimeout())
        @note Any other error that ends the request after an earlier attempt was sent again (for example a refused
        connection after an HTTP/3 connection that closed) gives the error of that attempt in the same way: its
        description ends with <tt>"; the attempt before failed with <err>: <desc>"</tt>, and its argument has
        \c last_attempt_error (qore#9114)

        @note If the request times out on a pooled connection, the connection is
        evicted and the request is retried once on a fresh connection, handling
        stale connections transparently.
        @note An HTTP/1.1 request that asks for a protocol upgrade with an \c Upgrade header and is answered with a
        \c 101 response ends with it: @ref HttpClientStreamHandle::readData() "readData()" returns the \c 101 response
        header and then the end of the stream at once (since HttpClientIo 1.0, qore#7487), as the response has no
        content.  The connection, whose data is no longer HTTP, then belongs to the caller: the manager never gives it
        to another request, and the caller takes its socket over with \c getConnection().getSocket() (see
        @ref HttpClientStreamHandle::getConnection() and @ref HttpClientConnection::getSocket()) to use the new
        protocol, as the WebSocketClient module does, and ends it with \c getConnection().close() (see
        @ref HttpClientConnection::close()), which closes the socket.  The deletion of the manager leaves a connection
        whose socket was taken over open; @ref closeAll() closes it.  A stream handle that is released before its
        caller took the socket over closes the connection, which the manager then removes from its pool (since
        HttpClientIo 1.0, qore#7500), as does one released before the response to a request that asked for an
        upgrade has arrived.  A request body streamed with \a body_streaming
        that is not complete when the \c 101 response arrives must still be completed (RFC 9110 section 7.8), with
        @ref HttpClientStreamHandle::sendData() "sendData()": the data given before the response is sent before the
        end of the stream is delivered, and @ref HttpClientStreamHandle::sendData() "sendData()" writes the rest of
        the body, also after the end of the stream, to the socket in the calling thread (since HttpClientIo 1.0,
        qore#7503); the caller completes the body before it sends any data of the new protocol on the socket it takes
        over.  @ref HttpClientStreamHandle::sendData() "sendData()" raises \c HTTPCLIENT-STATE-ERROR for data given
        after the end of the body, as it does after a \c 101 response with which the body was complete or could not
        be completed.  The requests that return the response instead of the
        stream (@ref request(), @ref requestAsync(), @ref openStream()) close the connection after a \c 101 response.
        @throw HTTPCLIENT-STATE-ERROR the connection that the request took ended before the request was submitted on it
        (it is draining after a GOAWAY, or closed) and the request has no resend left (\c max_request_retries is 0, or
        its retries and the @ref HttpClientIo::MaxRecycledResends uncounted resends are used up); the request was not
        sent (\c request_sent is @ref False in the argument).  A timeout of the request raises \c HTTPCLIENT-TIMEOUT
        instead (qore#9143)
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
    */
    HttpClientStreamHandle acquireAndStartStreaming(string url, string method, string path,
            *hash<auto> headers, bool body_streaming = False, *data body, *int deadline_us,
            *code<*hash<auto>(HttpClientStreamHandle)> connection_ready) {
        return acquireAndStartStreamingIntern(url, method, path, headers, body_streaming, body, deadline_us, False,
            connection_ready);
    }

    #! Acquires a stream for the current target of a redirect chain and starts streaming
    /** As @ref acquireAndStartStreaming() with the target, the method and the body of the redirect state, for a client
        that follows redirects itself: the server of a target of another origin than that of the original request
        is verified whatever the opt-out of this manager (see @ref verifiesRedirectTarget(); qore#9124); other
        targets are acquired with @ref acquireAndStartStreaming()

        @param rf the redirect state of the request
        @param headers the request headers, as prepared for the target
        @param body_streaming see @ref acquireAndStartStreaming()
        @param deadline_us see @ref acquireAndStartStreaming()

        @return the stream handle with the request started

        @throw HTTPCLIENT-CONNECT-ERROR the server of a target of another origin was not verified (also with the
        error of the TLS handshake), as well as the errors of @ref acquireAndStartStreaming()

        @since HttpClientIo 1.0
    */
    HttpClientStreamHandle acquireAndStartRedirectStreaming(HttpRedirectFollower rf, *hash<auto> headers,
            bool body_streaming = False, *int deadline_us) {
        if (verifiesRedirectTarget(rf)) {
            return acquireAndStartStreamingIntern(rf.getOrigin(), rf.getMethod(), rf.getPath(), headers,
                body_streaming, rf.getBody(), deadline_us, True);
        }
        return acquireAndStartStreaming(rf.getOrigin(), rf.getMethod(), rf.getPath(), headers, body_streaming,
            rf.getBody(), deadline_us);
    }

    #! Returns the header fields with the fields of @a extra added, each replacing a field of the same name in any case
    /** @param headers the header fields
        @param extra the fields to add

        @return the header fields with the fields of @a extra

        @since HttpClientIo 1.2 (qore#9155)
    */
    static *hash<auto> mergeHeaderFields(*hash<auto> headers, *hash<auto> extra) {
        if (!extra) {
            return headers;
        }
        if (!headers) {
            return extra;
        }
        hash<string, bool> names = map {$1.lwr(): True}, keys extra;
        hash<auto> rv = {};
        foreach hash<auto> i in (headers.pairIterator()) {
            if (!names{i.key.lwr()}) {
                rv{i.key} = i.value;
            }
        }
        return rv + extra;
    }

    #! Checks request header fields as every request of this module checks them before anything is sent
    /** A field that frames the message or is specific to the connection is refused unless it says what the client
        does itself, as are names that are not HTTP tokens and values that are not sent as text; see
        @ref httpclientio_request_headers.  For a caller that builds fields to add to a request (for example the
        fields of a callback, see @ref acquireAndStartStreaming()) and reports a refused one as its own error, before
        the request is made.

        @param headers the request header fields, for a request without a body
        @param http1 @ref True for an HTTP/1.1 connection (or one whose protocol is not known yet), @ref False for an
        HTTP/2 or HTTP/3 connection, over which \c Upgrade is refused too

        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a field is refused; the error names a field that is an HTTP token, never
        its value

        @since HttpClientIo 1.2 (qore#9155)
    */
    static checkRequestHeaderFields(*hash<auto> headers, bool http1) {
        check_http_request_headers(headers, http1);
    }

    #! The body of acquireAndStartStreaming(); with @a verify_tls, the server is verified whatever the opt-out of
    #! this manager (qore#9124)
    private:internal HttpClientStreamHandle acquireAndStartStreamingIntern(string url, string method, string path,
            *hash<auto> headers, bool body_streaming, *data body, *int deadline_us, bool verify_tls,
            *code<*hash<auto>(HttpClientStreamHandle)> connection_ready) {
        checkRequestBody(method, headers, body, body_streaming);
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        int retries = 0;
        # the attempts sent again after a recycled pooled connection, which do not count (qore#9143)
        int recycled_retries = 0;
        int max_retries = opts.max_request_retries;
        bool timeout_retried = False;
        bool h3_close_retried = False;
        bool alpn_fallback_done = False;
        # the connection error of the last attempt that was retried, which decides how a timeout of the request is
        # reported (qore#6849, qore#7475, qore#8309); attempt_history holds what the final error reports (qore#9114)
        *hash<ExceptionInfo> retried_error;
        *HttpClientStreamHandle retried_stream;
        # the errors of the earlier attempts of the request, the latest first, which its final error reports
        # (qore#9114); unlike retried_error, it is kept when a stale pooled connection is retried
        *hash<ExceptionInfo> attempt_history;
        # the request_timeout option bounds the start of the request as a whole (#6429): the acquisition of each
        # attempt's connection and the wait for it to become ready share one deadline, and no attempt starts once it
        # has passed; an acquisition that it ends raises HTTPCLIENT-TIMEOUT, which is final
        *int request_deadline = opts.request_timeout > 0
            ? clock_get_monotonic_us() + opts.request_timeout * 1000
            : NOTHING;
        # the caller's deadline, if earlier (qore#6850); the stream's timeout errors then state the time left
        *timeout request_limit = opts.request_timeout;
        if (deadline_us && (!request_deadline || deadline_us < request_deadline)) {
            request_limit = max(0, deadline_us - clock_get_monotonic_us()) / 1000;
            request_deadline = deadline_us;
        }
        while (True) {
            HttpClientStreamHandle stream;
            bool expired_before_wait = False;
            try {
                stream = acquireStreamUntil(url, NOTHING, request_deadline, \expired_before_wait, verify_tls);
            } catch (hash<ExceptionInfo> ex) {
                # an acquisition that the request's deadline ended after a retried attempt gives its error; if the
                # deadline passed before this acquisition started waiting, report it the same way as when the deadline
                # expired right after the previous attempt failed (qore#8309)
                if (retried_error && ex.err == "HTTPCLIENT-TIMEOUT") {
                    if (expired_before_wait) {
                        throwExpiredAttemptTimeout(url, retried_stream, request_limit ?? 0, attempt_history);
                    }
                    # a timeout that names earlier attempts of its own keeps them (qore#9114)
                    hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                    rethrow chained.err, chained.desc, chained.arg;
                }
                # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                if (attempt_history) {
                    hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                    rethrow chained.err, chained.desc, chained.arg;
                }
                rethrow;
            }
            stream.setRequestDeadline(request_deadline, request_limit);
            # True if the connection_ready callback raised the error of the attempt, which ends the request unchanged
            bool ready_cb_failed;
            try {
                *hash<auto> attempt_headers = headers;
                if (connection_ready) {
                    # the errors of the wait are those of startStreaming(), and are retried as those are
                    stream.waitForConnection();
                    *hash<auto> extra;
                    try {
                        extra = connection_ready(stream);
                    } catch (hash<ExceptionInfo> ex) {
                        ready_cb_failed = True;
                        # the connection that the callback refused serves no request: it is closed, not pooled; a
                        # callback that ended the stream itself (with abandonConnection() or cancel()) has given up the
                        # connection already, which may serve other requests then
                        if (stream.getState() == HttpClientStreamState::Pending) {
                            try {
                                stream.abandonConnection(sprintf("the connection_ready callback raised an exception: "
                                    "%s", ex.err));
                            } catch (hash<ExceptionInfo> ex1) {
                                log(LoggerLevel::DEBUG, "closing the connection of a failed connection_ready "
                                    "callback: %s", log_get_masked_exception_summary(ex1));
                            }
                        }
                        rethrow;
                    }
                    attempt_headers = HttpClientConnectionManager::mergeHeaderFields(attempt_headers, extra);
                }
                try {
                    stream.startStreaming(method, path, attempt_headers, body_streaming, body);
                } catch (hash<ExceptionInfo> ex) {
                    hash<ExceptionInfo> full = withStreamConnectionError(stream, ex);
                    rethrow full.err, full.desc, full.arg;
                }
                return stream;
            } catch (hash<ExceptionInfo> ex) {
                if (ready_cb_failed) {
                    rethrow;
                }
                # test hook (a debug build of the library only): the attempt failed, before the time of the request is
                # checked (see dbgSetAttemptFailedHook())
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_attempt_failed_hook) {
                    callAttemptFailedHook(ex, request_deadline);
                }
                # no retry starts once the request's time has run out; a deadline says nothing about the protocol;
                # the stream's flag decides, not the clock: a wait can end up to a clock tick before the deadline
                if (stream.requestDeadlineExpired()
                        || (request_deadline && clock_get_monotonic_us() >= request_deadline)) {
                    if (retried_error && ex.err == "HTTPCLIENT-TIMEOUT") {
                        # a timeout that names earlier attempts of its own keeps them (qore#9114)
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    # an error that would be retried if the request had time left is the timeout of the request:
                    # the time of the request ended it, also when the attempt's own connect timeout ended the wait
                    # for the connection at the same time (qore#7475)
                    if (wouldRetryAttempt(method, stream, ex, retries, max_retries, h3_close_retried, False, False,
                            recycled_retries, alpn_fallback_done)) {
                        throwExpiredAttemptTimeout(url, stream, request_limit ?? 0,
                            withRetriedError(ex, attempt_history));
                    }
                    # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                    if (attempt_history) {
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    rethrow;
                }
                # An ALPN refusal on a pooled connecting H2 connection in auto mode falls back to HTTP/1.1 once
                # without using up max_request_retries (qore#10094)
                if (handleUncountedAlpnFallback(url, stream, ex, \alpn_fallback_done)) {
                    retried_error = ex;
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    continue;
                }
                # HTTP3-CONNECTION-CLOSED and HTTP3-READ-ERROR retry only ONCE:
                # the Gmail/Google idle-close pattern needs one retry on a fresh
                # connection, but if the fresh connection ALSO fails the server
                # is truly down — burning MaxRequestRetries × connect_timeout
                # turns a single dead-server failure into a 45s+ hang.
                # an attempt that failed only because the server ended an established pooled connection does
                # not use up the retries, up to MaxRecycledResends times (qore#9143; see isUncountedResend())
                bool recycled = isUncountedResend(stream, ex, recycled_retries);
                if (isHttp3ConnectionCloseError(ex.err)) {
                    if ((recycled || (!h3_close_retried && retries < max_retries))
                            && canRetryRequest(method, stream, ex)) {
                        if (recycled) {
                            ++recycled_retries;
                        } else {
                            h3_close_retried = True;
                            ++retries;
                        }
                        evictDeadConnections(url);
                        log(LoggerLevel::DEBUG, "streaming %s, retrying%s on a fresh connection (%d/%d)",
                            log_get_masked_exception_code(ex),
                            recycled ? " (a recycled pooled connection, not counted)" : " once", retries,
                            max_retries);
                        retried_error = ex;
                        # the error of every earlier attempt is kept: the request names the first cause (qore#9114)
                        attempt_history = withRetriedError(ex, attempt_history);
                        retried_stream = stream;
                        continue;
                    }
                    # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                    if (attempt_history) {
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    rethrow;
                }
                if ((isConnectionError(ex.err) || isUnsentOnPooledConnection(ex, stream))
                        && (recycled || retries < max_retries) && canRetryRequest(method, stream, ex)) {
                    if (recycled) {
                        ++recycled_retries;
                    } else {
                        ++retries;
                    }
                    # Publish an ALPN refusal before the retry, as in request() (#9979).
                    {
                        # also if the logger throws in the call: the failed connection must leave the pool
                        on_exit evictDeadConnections(url);
                        if (ex.arg.typeCode() == NT_HASH && isDefinitiveH2AlpnRefusal(ex.arg)) {
                            handleProtocolFallback(url, ex.err, ex.arg, stream);
                        }
                    }
                    log(LoggerLevel::DEBUG, "streaming connection error %s, retrying%s (%d/%d)",
                        log_get_masked_exception_code(ex),
                        recycled ? " (a recycled pooled connection, not counted)" : "", retries,
                        max_retries);
                    retried_error = ex;
                    # the error of every earlier attempt is kept: the request names the first cause (qore#9114)
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    continue;
                }
                # Only retry timeout on reused pooled connections (stale connection) on which the request was
                # submitted: a connection that never became ready is not stale (#6429)
                if (ex.err == "HTTPCLIENT-TIMEOUT"
                        && stream.wasConnectionReused() && stream.isSubmitted() && !timeout_retried
                        && retries < max_retries && canRetryRequest(method, stream)) {
                    timeout_retried = True;
                    ++retries;
                    HttpClientConnection timed_out_conn = HttpClientIoSocketAccess::connectionOf(stream);
                    closeTimedOutConnection(timed_out_conn);
                    evictDeadConnections(url);
                    log(LoggerLevel::DEBUG, "streaming timed out on pooled %s connection %d, "
                        "evicting stale connection and retrying (%d/%d)",
                        timed_out_conn.getProtocol(), timed_out_conn.getConnectionId(),
                        retries, max_retries);
                    # the attempt before was not a connection error, but the request names it (qore#9114)
                    remove retried_error;
                    remove retried_stream;
                    attempt_history = withRetriedError(ex, attempt_history);
                    continue;
                }
                # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                if (attempt_history) {
                    hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                    rethrow chained.err, chained.desc, chained.arg;
                }
                rethrow;
            }
        }
    }

    #! Submits an async request and returns a Future for the response
    /** The request is sent once, on the returned stream; a redirect response is returned and not followed.  Use
        @ref requestAsync() to follow redirects.

        The request is sent with the header fields as given: a login in the URL is not added; use @ref addUrlLogin() to
        add it.

        @param url the target URL; only scheme, host, and port are used for connection
        management — the URL's path is \b not prepended to \c path
        @param method HTTP method
        @param path the full request path to send (must include any base path from the URL)
        @param headers request headers (optional)
        @param body request body (optional)
        @param decode_text if @ref False, the response body is returned as binary data after its content encoding is
        decompressed: the octets of the resource, including any byte order mark; by default a text body is decoded to
        a string; see @ref HttpClientStreamHandle::setDecodeText()

        @return a hash with "stream" (HttpClientStreamHandle, for cancellation) and
        "future" (Future, resolves to the response hash)

        @throw HTTPCLIENT-URL-ERROR if the URL is invalid or missing a host
        @throw HTTPCLIENT-SHUTDOWN if the connection manager is shutting down
        @throw HTTPCLIENT-CAPACITY-ERROR if no connection can be acquired after retries
        @throw HTTPCLIENT-TIMEOUT if the connection establishment times out: the \c request_timeout option bounds
        the acquisition of the connection and the wait for it to become ready, over all attempts; no attempt starts
        once it has run out, and a timeout of the acquisition is not retried and causes no protocol fallback.
        A connection that was not established in that time is named with its target and the time waited (\c host,
        \c port and \c timeout_ms in the argument), and a timeout of a request that retried a connection error
        gives that error (\c last_attempt_error in the argument).  An attempt that fails with an error that would
        be retried when the time of the request has run out (also as it runs out) ends the request with this timeout
        too, with the error of that attempt (\c last_attempt_error), whichever of the two the attempt saw first
        (see throwAttemptTimeout())
        @note Any other error that ends the request after an earlier attempt was sent again (for example a refused
        connection after an HTTP/3 connection that closed) gives the error of that attempt in the same way: its
        description ends with <tt>"; the attempt before failed with <err>: <desc>"</tt>, and its argument has
        \c last_attempt_error (qore#9114)
        @throw HTTPCLIENT-STATE-ERROR if the stream is already in use

        @throw HTTPCLIENT-STATE-ERROR the connection that the request took ended before the request was submitted on it
        (it is draining after a GOAWAY, or closed) and the request has no resend left (\c max_request_retries is 0, or
        its retries and the @ref HttpClientIo::MaxRecycledResends uncounted resends are used up); the request was not
        sent (\c request_sent is @ref False in the argument).  A timeout of the request raises \c HTTPCLIENT-TIMEOUT
        instead (qore#9143)
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
    */
    hash<auto> submitRequestAsync(string url, string method, string path,
            *hash<auto> headers, *data body, bool decode_text = True) {
        checkRequestBody(method, headers, body);
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        # Inject cookies from jar into request headers; the response body is decoded by the Future
        headers = addDefaultHeaders(addCookieHeadersIntern(url, path, headers));

        int retries = 0;
        # the attempts sent again after a recycled pooled connection, which do not count (qore#9143)
        int recycled_retries = 0;
        int max_retries = opts.max_request_retries;
        bool h3_close_retried = False;
        bool alpn_fallback_done = False;
        # the connection error of the last attempt that was retried, which decides how a timeout of the request is
        # reported (qore#6849, qore#7475, qore#8309); attempt_history holds what the final error reports (qore#9114)
        *hash<ExceptionInfo> retried_error;
        *HttpClientStreamHandle retried_stream;
        # the errors of the earlier attempts of the request, the latest first, which its final error reports
        # (qore#9114); unlike retried_error, it is kept when a stale pooled connection is retried
        *hash<ExceptionInfo> attempt_history;
        # the request_timeout option bounds the submission of the request as a whole (#6429): the acquisition of each
        # attempt's connection and the wait for it to become ready share one deadline, and no attempt starts once it
        # has passed; an acquisition that it ends raises HTTPCLIENT-TIMEOUT, which is final
        *int request_deadline = opts.request_timeout > 0
            ? clock_get_monotonic_us() + opts.request_timeout * 1000
            : NOTHING;
        while (True) {
            *HttpClientStreamHandle stream;
            bool expired_before_wait = False;
            try {
                stream = acquireStreamUntil(url, NOTHING, request_deadline, \expired_before_wait);
                stream.setRequestDeadline(request_deadline, opts.request_timeout);
                stream.setDecodeText(decode_text);
                hash<auto> result;
                try {
                    result = stream.submitAsync(method, path, headers, body);
                } catch (hash<ExceptionInfo> ex) {
                    hash<ExceptionInfo> full = withStreamConnectionError(stream, ex);
                    rethrow full.err, full.desc, full.arg;
                }
                # Wrap the Future so Set-Cookie extraction happens when
                # the caller resolves it — no extra threads
                if (cookie_jar) {
                    hash<UrlInfo> url_info = parseRequestUrl(url);
                    result.future = new CookieExtractingFuture(result.future,
                        cookie_jar, url_info.host, path,
                        url_info.protocol == "https");
                }
                return {
                    "stream": stream,
                    "future": result.future,
                };
            } catch (hash<ExceptionInfo> ex) {
                # test hook (a debug build of the library only; see dbgSetAttemptFailedHook())
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_attempt_failed_hook) {
                    callAttemptFailedHook(ex, request_deadline);
                }
                # NOTE: no manual reservation release needed here — submitAsync()
                # calls releaseReservationIfHeld() on all pre-submit failure paths
                # (waitForReady timeout, cancel, submitAsyncImpl exception), and
                # the destructor is a final safety net
                # no retry starts once the request's time has run out, and an acquisition that the deadline ended is
                # final: a deadline says nothing about the protocol, so there is no fallback either (#6429)
                # the stream's flag decides, not the clock: a wait can end up to a clock tick before the deadline
                if ((ex.err == "HTTPCLIENT-TIMEOUT" && (!stream || stream.requestDeadlineExpired()))
                        || (request_deadline && clock_get_monotonic_us() >= request_deadline)) {
                    if (retried_error && ex.err == "HTTPCLIENT-TIMEOUT") {
                        if (!stream && expired_before_wait) {
                            throwExpiredAttemptTimeout(url, retried_stream, opts.request_timeout, attempt_history);
                        }
                        # a timeout that names earlier attempts of its own keeps them (qore#9114)
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    # an error of the attempt that would be retried if the request had time left (also a connection
                    # error of the acquisition, and a connection at capacity) is the timeout of the request (qore#7475)
                    if (wouldRetryAttempt(method, stream, ex, retries, max_retries, h3_close_retried, True, False,
                            recycled_retries, alpn_fallback_done)) {
                        throwExpiredAttemptTimeout(url, stream, opts.request_timeout,
                            withRetriedError(ex, attempt_history));
                    }
                    # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                    if (attempt_history) {
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    rethrow;
                }
                # An ALPN refusal on a pooled connecting H2 connection in auto mode falls back to HTTP/1.1 once
                # without using up max_request_retries (qore#10094)
                if (handleUncountedAlpnFallback(url, stream, ex, \alpn_fallback_done)) {
                    retried_error = ex;
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    continue;
                }
                # an attempt that failed only because the server ended an established pooled connection does
                # not use up the retries, up to MaxRecycledResends times (qore#9143; see isUncountedResend())
                bool recycled = isUncountedResend(stream, ex, recycled_retries);
                if (isHttp3ConnectionCloseError(ex.err)) {
                    if ((recycled || (!h3_close_retried && retries < max_retries))
                            && canRetryRequest(method, stream, ex)) {
                        if (recycled) {
                            ++recycled_retries;
                        } else {
                            h3_close_retried = True;
                            ++retries;
                        }
                        evictDeadConnections(url);
                        log(LoggerLevel::DEBUG, "async %s, retrying%s on a fresh connection (%d/%d)",
                            log_get_masked_exception_code(ex),
                            recycled ? " (a recycled pooled connection, not counted)" : " once", retries,
                            max_retries);
                        retried_error = ex;
                        # the error of every earlier attempt is kept: the request names the first cause (qore#9114)
                        attempt_history = withRetriedError(ex, attempt_history);
                        retried_stream = stream;
                        continue;
                    }
                    # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                    if (attempt_history) {
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    rethrow;
                }
                if ((isCapacityError(ex.err) || isConnectionError(ex.err) || isUnsentOnPooledConnection(ex, stream))
                        && (recycled || retries < max_retries) && canRetryRequest(method, stream, ex)) {
                    if (recycled) {
                        ++recycled_retries;
                    } else {
                        ++retries;
                    }
                    if (isConnectionError(ex.err) || isUnsentOnPooledConnection(ex, stream)) {
                        # h2c failure on plain HTTP → fall back to h1 for this host
                        {
                            # also if the logger throws in the call: the failed connection must leave the pool
                            on_exit evictDeadConnections(url);
                            handleProtocolFallback(url, ex.err, ex.arg, stream);
                        }
                        log(LoggerLevel::DEBUG, "connection error %s, evicting and retrying%s (%d/%d)",
                            log_get_masked_exception_code(ex),
                            recycled ? " (a recycled pooled connection, not counted)" : "", retries,
                            max_retries);
                    } else {
                        log(LoggerLevel::DEBUG, "capacity error %s (retry %d/%d)",
                            log_get_masked_exception_code(ex), retries, max_retries);
                    }
                    retried_error = ex;
                    # the error of every earlier attempt is kept: the request names the first cause (qore#9114)
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    continue;
                }
                # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                if (attempt_history) {
                    hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                    rethrow chained.err, chained.desc, chained.arg;
                }
                rethrow;
            }
        }
    }

    #! Sends a request in the background and returns a cancellable Future for the response
    /** The request is made with a @ref HttpClientRequestPollOperation started on the async I/O controller of the
        manager, so no I/O is performed on the calling thread.  Redirects are followed and cookies are handled as
        with @ref request(); the response has the \c effective_url and \c redirects keys.  Canceling the Future
        cancels the request at the protocol level.

        @param url the target URL; only scheme, host, and port are used for connection
        management — the URL's path is \b not prepended to \c path
        @param method HTTP method
        @param path the full request path to send (must include any base path from the URL); it is percent-encoded
        where necessary, and any fragment is removed, so it is never sent to the server (see
        @ref HttpUtil::HttpRedirectFollower::encodeTarget() "HttpRedirectFollower::encodeTarget()")
        @param headers request headers (optional)
        @param body request body (optional)
        @param decode_text if @ref False, the response body is returned as binary data after its content encoding is
        decompressed: the octets of the resource, including any byte order mark; by default a text body is decoded to
        a string; see @ref HttpClientStreamHandle::setDecodeText()

        @param options options of the request; see @ref HttpClientRequestOptions

        @return a @ref HttpCancellableFuture that resolves to the @ref HttpClientResponseInfo hash of the final
        response and supports cancel(); errors of the request, including \c HTTPCLIENT-TIMEOUT when the response
        is not received within the \c request_timeout option, and the redirect errors documented for
        @ref request(), are raised by its \c get() method; a timeout while connecting after a retried connection
        attempt gives the error of that attempt (\c last_attempt_error in its argument, with the origin as \c url),
        and any other error that ends a request that was sent again gives the error of the attempt that was sent
        again in its description and as \c last_attempt_error (qore#9114)

        @note the returned future is rejected with \c HTTPCLIENT-STATE-ERROR when the connection that the request took
        ended before the request was submitted on it (it is draining after a GOAWAY, or closed) and the request has no
        resend left (\c max_request_retries is 0, or its retries and the @ref HttpClientIo::MaxRecycledResends
        uncounted resends are used up); the request was not sent (\c request_sent is @ref False in the argument).  A
        timeout of the request rejects it with \c HTTPCLIENT-TIMEOUT instead (qore#9143)
        @throw HTTPCLIENT-URL-ERROR if the URL is invalid or missing a host
        @throw HTTPCLIENT-PROXY-ERROR if the URL addresses a UNIX domain socket and a proxy is configured
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-OPTION-ERROR the \c max_redirects option of the request is negative, or the \c hide_target
        option is set

        @note Unlike @ref submitRequestAsync(), which sends a single request on a stream that it returns, this
        method follows redirects, up to the \c max_redirects option of the request (see
        @ref HttpClientRequestOptions) and of this manager, so the request can be sent on more than one stream

        @note If this manager was created with a proof (see @ref HttpClientCreatorProof) by code that a sandbox
        restricts, a request of that code to another origin than that of the proof makes no further connection on an
        I/O thread: a redirect to such an origin, also to that of the request itself, the answer to a login challenge
        and the repeat after a lost connection fail with \c PERMISSION-DENIED.  The server can have processed the first
        request then, so a request that must not be made twice must not be repeated after this error.  If no connection
        is ready when the request starts, it can fail with this error before it is sent.  @ref request() has none of
        these limits.
    */
    HttpCancellableFuture requestAsync(string url, string method, string path,
            *hash<auto> headers, *data body, bool decode_text = True, *hash<HttpClientRequestOptions> options) {
        if (options.hide_target) {
            # the messages of the request are logged on other threads too
            throw "HTTPCLIENT-OPTION-ERROR", "the \"hide_target\" option is supported only by request()";
        }
        checkNotSendOnce(options);
        checkRequestBody(method, headers, body);
        hash<UrlInfo> url_info = parseRequestUrl(url);
        # the origin and the request target are given separately: a target joined to the origin and parsed with it
        # could have a ':' and an '@' read as user information and the text after the '@' as the host (qore#8827)
        HttpClientRequestPollOperation op(self, HttpRedirectFollower::getOriginUrl(url_info), method, headers, body,
                <HttpClientRequestPollOptions>{
            "path": path,
            "goal": sprintf("%s %s", method, http_client_diagnostic_target(path)),
            "decode_text": decode_text,
            "credentials": options.credentials ?? getUrlCredentials(url),
            "cookie_jar": options.cookie_jar,
            "cookies": options.cookies ?? True,
            "max_response_body_size": options.max_response_body_size,
            "sensitive_headers": options.sensitive_headers,
            # the limit of the request, capped at this manager's; a negative one is refused (qore#9035)
            "max_redirects": exists options.max_redirects ? getRequestMaxRedirects(options.max_redirects) : NOTHING,
            "redirect_passthru": options.redirect_passthru,
            "attempt_callback": options.attempt_callback,
            "attempt_cause": options.attempt_cause,
            "attempt_cause_reason": options.attempt_cause_reason,
        });
        return op.startAsync();
    }

    #! Performs a synchronous request
    /** @param url the target URL; only scheme, host, and port are used for connection
        management — the URL's path is \b not prepended to \c path; a \c socket= URL with a URL-encoded
        absolute path addresses a server on a UNIX domain socket (see @ref httpclientio_usage)
        @param method HTTP method
        @param path the full request path to send (must include any base path from the URL); it is percent-encoded
        where necessary, and any fragment is removed, so it is never sent to the server (see
        @ref HttpUtil::HttpRedirectFollower::encodeTarget() "HttpRedirectFollower::encodeTarget()")
        @param headers request headers (optional)
        @param body request body (optional)
        @param timeout_ms request timeout (optional; the \c request_timeout option by default): it bounds the whole
        request: the acquisition of its connection (the happy-eyeballs race of the \c "auto" protocol, and the wait
        for a connection that another request is creating), the wait for the connection to become ready, the wait for
        the response, and every attempt to send the request again; no attempt starts once it has run out, and the
        request then raises \c HTTPCLIENT-TIMEOUT
        @param decode_text if @ref False, the response body is returned as binary data after its content encoding is
        decompressed: the octets of the resource, including any byte order mark; by default a text body is decoded to
        a string; see @ref HttpClientStreamHandle::setDecodeText()
        @param options options of the request: credentials for HTTP authentication, and the cookie jar used; see
        @ref HttpClientRequestOptions.  Without credentials, any user information in the URL is used.  The
        credentials in the proxy URL answer a 407 challenge of the proxy the same way.  An \c Authorization header
        given in \a headers is sent instead.

        @return the response hash

        @note Stale connection detection uses two levels:
        - \b Instant: dead connections (FIN/RST from server) are detected by the async
          I/O thread via epoll/kqueue + \c recv(MSG_PEEK) and marked as closed before
          the pool scan returns them.  No timeout needed — detection is immediate.
        - \b Inactivity: for "half-open" connections (server went silent — no FIN/RST), a
          request on a reused pooled connection that fails on the \c io_timeout option (no data
          received) is sent again once on a fresh connection, within the request's remaining time.
          The request's timeout is a hard deadline: a request is never sent again once it has run
          out, so without \c io_timeout (or \c tcp_user_timeout / TCP keepalive at the TCP level) a
          half-open connection ends the request with \c HTTPCLIENT-TIMEOUT.  Timeouts on freshly
          created connections, or on connections that never became ready, are not retried.

        @throw HTTPCLIENT-TIMEOUT if the request times out (after retry for pooled connections), also while its
        connection is acquired.
        A connection that was not established in that time is named with its target and the time waited (\c host,
        \c port and \c timeout_ms in the argument), and a timeout of a request that retried a connection error
        gives that error (\c last_attempt_error in the argument).  An attempt that fails with an error that would
        be retried when the time of the request has run out (also as it runs out) ends the request with this timeout
        too, with the error of that attempt (\c last_attempt_error), whichever of the two the attempt saw first
        (see throwAttemptTimeout())
        @note Any other error that ends the request after an earlier attempt was sent again (for example a refused
        connection after an HTTP/3 connection that closed) gives the error of that attempt in the same way: its
        description ends with <tt>"; the attempt before failed with <err>: <desc>"</tt>, and its argument has
        \c last_attempt_error (qore#9114)
        @throw HTTPCLIENT-REQUEST-ERROR if the request fails due to a protocol or transport error
        @throw HTTPCLIENT-STATE-ERROR the connection that the request took ended before the request was submitted on it
        (it is draining after a GOAWAY, or closed) and the request has no resend left (\c max_request_retries is 0, or
        its retries and the @ref HttpClientIo::MaxRecycledResends uncounted resends are used up); the request was not
        sent (\c request_sent is @ref False in the argument).  A timeout of the request raises \c HTTPCLIENT-TIMEOUT
        instead (qore#9143)
        @throw HTTPCLIENT-URL-ERROR if the URL is invalid or missing a host, or if it addresses a UNIX domain
        socket with TLS or with a forced HTTP/2 or HTTP/3 protocol
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL if the URL has a scheme other than \c http or \c https
        @throw HTTPCLIENT-PROXY-ERROR if the URL addresses a UNIX domain socket and a proxy is configured
        @throw HTTPCLIENT-SHUTDOWN if the connection manager is shutting down
        @throw HTTPCLIENT-CAPACITY-ERROR if no connection can be acquired after retries
        @throw HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED if a redirect would exceed the maximum number of redirects
        @throw HTTP-CLIENT-REDIRECT-ERROR if a redirect cannot be followed: the response has no \c Location value
        or more than one, or the location has no host or an invalid host, or names a UNIX domain socket and the
        request is not on one
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL if a redirect location has a scheme other than \c http or \c https
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body or enables request-body streaming
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw HTTPCLIENT-TLS-MISMATCH the connection does not match the scheme of the URL of the request; nothing was
        sent (an internal error)
        @throw HTTPCLIENT-NOT-READY called in the continuePoll() of a poll operation (see
        @ref Qore::AsyncIoController::onIoExecutionPath() "AsyncIoController::onIoExecutionPath()") when its
        connection would have to be waited for (see the note below)

        @note In the continuePoll() of a poll operation, a request is made on a connection of the pool or on one that
        can be created without a wait: a request for an \c https origin with the \c "auto" protocol and no pooled
        connection (which needs the happy-eyeballs race of HTTP/3 and TLS, or—when HTTP/3 is not raced, such as
        through an HTTP proxy or with \c enable_http3 disabled—waits for the HTTP/2 TLS/ALPN handshake), or one that
        would wait for a connection that another request is creating, fails at once with \c HTTPCLIENT-NOT-READY
        instead of waiting until its timeout, as the wait could not end before the continuePoll() returns (qore#8896);
        acquire a connection with @ref acquireConnectionAsync() and return to the controller, or make the request with
        @ref requestAsync() and take its result once the continuePoll() has returned
    */
    hash<auto> request(string url, string method, string path, *hash<auto> headers,
            *data body, *timeout timeout_ms, bool decode_text = True, *hash<HttpClientRequestOptions> options) {
        if (options.hide_target) {
            return requestHiddenIntern(url, method, path, headers, body, timeout_ms, decode_text, options);
        }
        bool send_once = options.send_once ?? False;
        remove options.send_once;
        # True once the server has answered the request
        bool answered = False;
        on_error {
            if (send_once && (answered || !hasRequestSent($1.arg))) {
                rethrow $1.err, $1.desc, withRequestSent($1.arg, answered);
            }
        }
        checkRequestBody(method, headers, body);
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();

        *code<nothing(hash<HttpClientAttemptInfo>)> attempt_cb = options.attempt_callback;

        # a request with a limit of its own is made with a poll operation, which limits the body as it arrives; in the
        # continuePoll() of a poll operation, where the wait for another poll operation of the controller would only end
        # with its timeout, it is made here, and its body is received as a stream and limited in the same way: the
        # octets received, as they arrive, without the limit of the connection, which applies to a body received
        # whole (qore#8896); so is a request with the hide_target option, whose messages are made on this thread only,
        # and one with the send_once option, as the poll operation repeats requests by its own rules (qore#10488)
        if (exists options.max_response_body_size && !http_client_target_hidden && !send_once
                && !AsyncIoController::onIoExecutionPath()) {
            hash<UrlInfo> url_info = parseRequestUrl(url);
            # the origin and the request target are given separately, as in requestAsync() (qore#8827)
            HttpClientRequestPollOperation op(self, HttpRedirectFollower::getOriginUrl(url_info), method, headers,
                    body, <HttpClientRequestPollOptions>{
                "path": path,
                "goal": sprintf("%s %s", method, http_client_diagnostic_target(path)),
                "timeout": timeout_ms ?? 0,
                "decode_text": decode_text,
                "credentials": options.credentials ?? getUrlCredentials(url),
                "cookie_jar": options.cookie_jar,
                "cookies": options.cookies ?? True,
                "max_response_body_size": options.max_response_body_size,
                "sensitive_headers": options.sensitive_headers,
                "max_redirects": exists options.max_redirects ? getRequestMaxRedirects(options.max_redirects) : NOTHING,
                "redirect_passthru": options.redirect_passthru,
                "attempt_callback": attempt_cb,
                "attempt_cause": options.attempt_cause,
                "attempt_cause_reason": options.attempt_cause_reason,
            });
            HttpCancellableFuture f = op.startAsync();
            # the operation needs a callback worker for its connection: a closeAll() on such a worker, which waits for
            # this call to end, cancels it.  The manager can be deleted when the wait is over
            HttpClientRaceWaits waits = race_waits;
            bool closed = False;
            string wait_id = waits.add(sub () {
                closed = True;
                try {
                    f.cancel();
                } catch () {
                    # the request has ended, and its operation is gone; the other waits are ended all the same
                }
            });
            on_exit waits.end(wait_id);
            try {
                # the operation raises its own timeout error
                return f.get();
            } catch (hash<ExceptionInfo> ex) {
                if (closed && ex.err == "HTTPCLIENT-CANCELLED") {
                    throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
                }
                rethrow;
            }
        }
        HttpRedirectFollower rf = newRedirectFollower(url, path, method, headers, body, options.sensitive_headers,
            options.max_redirects, send_once ? True : options.redirect_passthru);
        *HttpAuthenticator auth = getRequestAuthenticatorIntern(url, options.credentials);
        hash<auto> auth_state = newRequestState(options);
        # the body of a redirect that is followed is discarded, and not limited, as by the poll operation
        *code discarded = exists options.max_response_body_size
            ? bool sub (hash<auto> response) { return rf.isFollowed(response.status_code ?? 0); }
            : NOTHING;
        # A failure of the next hop cannot prove that the original write was never sent.
        on_error {
            if (answered && !isIdempotentMethod(method)) {
                rethrow $1.err, $1.desc, afterSubmission($1.err, $1.arg);
            }
        }
        string next_cause = options.attempt_cause ?? "first";
        *string next_cause_reason = options.attempt_cause_reason;
        while (True) {
            # the server of a target of another origin is verified whatever the opt-out of this manager (qore#9124)
            hash<auto> resp = requestIntern(rf.getOrigin(), rf.getMethod(), rf.getPath(),
                prepareRequestHeadersIntern(rf, auth, \auth_state), rf.getBody(), timeout_ms, decode_text,
                options.max_response_body_size, discarded, verifiesRedirectTarget(rf),
                attempt_cb, next_cause, next_cause_reason, send_once);
            answered = True;
            string request_url = rf.getRequestUrl();

            # Process Set-Cookie before checking redirect
            storeStateCookiesIntern(auth_state, rf, resp.headers);

            # authentication challenges are answered once for each request, unless it may be sent only once
            if (!send_once && processAuthChallengeIntern(resp.status_code, resp.headers, auth, \auth_state)) {
                if (attempt_cb) {
                    next_cause = "auth_replay";
                    next_cause_reason = sprintf("http_%d", resp.status_code ?? 401);
                }
                continue;
            }

            # Follow redirects (RFC 9110 section 15.4)
            if (rf.isFollowed(resp.status_code)) {
                logRedirect(rf, resp.status_code, resp.headers);
                rf.follow(resp.status_code, resp.status_message, resp.headers);
                if (attempt_cb) {
                    next_cause = "redirect";
                    next_cause_reason = sprintf("http_%d", resp.status_code);
                }
                continue;
            }

            # Expose the effective (post-redirect) URL that produced this response, without user information,
            # so callers can resolve relative references against the final location like a browser
            resp.effective_url = request_url;
            if (list<hash<HttpRedirectInfo>> redirects = rf.getRedirects()) {
                resp.redirects = redirects;
            }
            return resp;
        }
    }

    #! Makes a request with the \c hide_target option (see HttpClientRequestOptions::hide_target)
    private:internal hash<auto> requestHiddenIntern(string url, string method, string path, *hash<auto> headers,
            *data body, *timeout timeout_ms, bool decode_text, hash<HttpClientRequestOptions> options) {
        *bool prev = http_client_target_hidden;
        on_exit http_client_target_hidden = prev;
        http_client_target_hidden = True;
        remove options.hide_target;
        # the method of this class: an override in a subclass has called it already
        return HttpClientConnectionManager::request(url, method, path, headers, body, timeout_ms, decode_text, options);
    }

    #! Sends a request and returns the response with a body that is read as it is received
    /** Redirects are followed as with @ref request(), unless the \c redirect_passthru option is set; the response
        status and headers of the final response are available when this method returns, and its body is read with
        @ref HttpClientResponseStream::read(), so a body of any size can be processed without being held in memory.

        @param url the URL to retrieve; the path and query of the URL are the request target
        @param headers request headers, if any; for example a \c Range header to retrieve part of a resource
        @param stream_opts options for the request; see @ref HttpClientOpenStreamOptions

        @return the response stream

        @throw HTTPCLIENT-TIMEOUT the response headers were not received within the timeout
        @throw HTTPCLIENT-URL-ERROR the URL is invalid
        @throw HTTP-CLIENT-MAXIMUM-REDIRECTS-EXCEEDED a redirect would exceed the maximum number of redirects
        @throw HTTP-CLIENT-REDIRECT-ERROR a redirect cannot be followed; see @ref request()
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL a redirect location has a scheme other than \c http or \c https
        @throw HTTPCLIENT-RECEIVE-ERROR the response could not be received
        @throw HTTPCLIENT-REQUEST-BODY-ERROR a GET request specifies a body
        @throw HTTPCLIENT-REQUEST-HEADER-ERROR a header field is refused (see @ref httpclientio_request_headers)
        @throw ENCODING-ERROR the response's \c Content-Encoding header names an unsupported or malformed coding, or
        stacks more than @ref HttpClientStreamHandle::MaxContentCodings codings (when \c decode is @ref True)

        @par Example:
        @code{.py}
HttpClientResponseStream stream = mgr.openStream("https://example.com/file.iso", {"Range": "bytes=1000-"});
        @endcode

        @since HttpClientIo 1.0
    */
    HttpClientResponseStream openStream(string url, *hash<auto> headers, *hash<HttpClientOpenStreamOptions> stream_opts) {
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();

        hash<HttpClientOpenStreamOptions> o = stream_opts ?? <HttpClientOpenStreamOptions>{};
        checkRequestBody(o.method, headers, o.body);
        timeout wait = o.timeout ?? opts.request_timeout;
        hash<UrlInfo> info = parseRequestUrl(url);
        string path = encodeRequestTarget((info.path ?? "/") + (exists info.query ? "?" + info.query : ""));
        if (path !~ /^\//) {
            path = "/" + path;
        }
        HttpRedirectFollower rf = newRedirectFollower(url, path, o.method, headers, o.body, o.sensitive_headers);
        *HttpAuthenticator auth = getRequestAuthenticatorIntern(url, o.credentials);
        hash<auto> auth_state = newRequestState(<HttpClientRequestOptions>{
            "cookie_jar": o.cookie_jar,
            "cookies": o.cookies,
        });
        on_error {
            if (rf.getRedirects() && !isIdempotentMethod(o.method)) {
                rethrow $1.err, $1.desc, afterSubmission($1.err, $1.arg);
            }
        }
        while (True) {
            # the server of a target of another origin is verified whatever the opt-out of this manager (qore#9124)
            HttpClientStreamHandle sh = acquireAndStartRedirectStreaming(rf,
                prepareRequestHeadersIntern(rf, auth, \auth_state, o.decode));
            # the stream is cancelled if the response cannot be returned
            bool keep = False;
            on_exit if (!keep) {
                sh.cancel();
            }

            # the response headers; body data can arrive with them; the wait is limited by the timeout and by the
            # io_timeout option, and 0 means no limit
            list<binary> pending = ();
            bool ended = False;
            *hash<auto> resp;
            # on the monotonic clock, so that a change of the system clock does not end the wait early or late
            int sent = clock_get_monotonic_us();
            *int header_deadline = wait > 0 ? sent + wait * 1000 : NOTHING;
            while (!(resp = sh.getResponse()).status_code) {
                *timeout slice;
                if (header_deadline) {
                    int left_us = header_deadline - clock_get_monotonic_us();
                    slice = left_us > 0 ? (left_us + 999) / 1000 : 0;
                    if (slice <= 0) {
                        HttpClientIoSocketAccess::retireTimedOutStream(sh);
                        throw "HTTPCLIENT-TIMEOUT", sprintf("no response received from %y within %d ms",
                            http_client_diagnostic_target(rf.getRequestUrl()), wait);
                    }
                }
                if (opts.io_timeout > 0) {
                    int io_ms = opts.io_timeout - sh.getInactiveTimeSince(sent) / 1000;
                    if (io_ms <= 0) {
                        HttpClientIoSocketAccess::retireTimedOutStream(sh);
                        throw "HTTPCLIENT-TIMEOUT", sprintf("no data received from %y for %d ms (io_timeout)",
                            http_client_diagnostic_target(rf.getRequestUrl()), opts.io_timeout);
                    }
                    if (!exists slice || io_ms < slice) {
                        slice = io_ms;
                    }
                }
                auto d = sh.readData(slice);
                if (!exists d) {
                    # the limits are checked again
                    continue;
                }
                if (d.typeCode() == NT_HASH) {
                    if (d.error) {
                        throw "HTTPCLIENT-RECEIVE-ERROR", sprintf("error receiving the response from %y: %s: %s",
                            http_client_diagnostic_target(rf.getRequestUrl()), d.error.err ?? "ERROR",
                            d.error.desc ?? "unknown error"), d.error;
                    }
                    if (d.end_stream) {
                        ended = True;
                        resp = sh.getResponse();
                        if (!resp.status_code) {
                            throw "HTTPCLIENT-RECEIVE-ERROR", sprintf("the response from %y ended without a status "
                                "code", http_client_diagnostic_target(rf.getRequestUrl()));
                        }
                        break;
                    }
                    continue;
                }
                pending += d.typeCode() == NT_BINARY ? d : binary(d);
            }
            string request_url = rf.getRequestUrl();
            storeStateCookiesIntern(auth_state, rf, resp.headers);

            # authentication challenges are answered once for each request; the body of the challenge response is
            # discarded
            if (processAuthChallengeIntern(resp.status_code, resp.headers, auth, \auth_state)) {
                continue;
            }

            # Follow redirects (RFC 9110 section 15.4); the body of the redirect response is discarded
            if (rf.isFollowed(resp.status_code)) {
                logRedirect(rf, resp.status_code, resp.headers);
                rf.follow(resp.status_code, resp.status_message, resp.headers);
                continue;
            }
            # a 101 response, to a request that asked for a protocol upgrade, has no content: the end of the stream,
            # which follows it at once, is read, and the connection, which is no longer HTTP, is closed, as the
            # response stream gives no way to use it (qore#7487)
            if (resp.status_code == 101) {
                while (!ended) {
                    auto d = sh.readData(wait > 0 ? wait : NOTHING);
                    if (!exists d) {
                        throw "HTTPCLIENT-TIMEOUT", sprintf("the end of the 101 response from %y was not received "
                            "within %d ms", http_client_diagnostic_target(request_url), wait);
                    }
                    if (d.typeCode() == NT_HASH && (d.end_stream || d.error)) {
                        ended = True;
                    }
                }
                try {
                    HttpClientConnection sh_conn = HttpClientIoSocketAccess::connectionOf(sh);
                    sh_conn.cancelRequest(sh.getStreamId());
                } catch (hash<ExceptionInfo> ex) {
                    # the connection is already closed
                }
            }
            HttpClientResponseStream stream = new HttpClientResponseStream(sh, resp, request_url,
                rf.getRedirects(), pending, ended, o.decode);
            keep = True;
            return stream;
        }
    }

    #! Returns the authenticator for credentials for the origin of a URL
    /** Authenticators are kept for each origin and user name, so that a Digest challenge answered for one request
        authenticates the following requests to the origin without another challenge; see
        @ref HttpUtil::HttpAuthenticator "HttpAuthenticator".  The authenticator that the manager keeps answers the
        challenges of the requests of every caller of the manager: code that a sandbox restricts and that does not own
        the manager gets a copy of it, so that it cannot change the challenge state that the manager uses for the
        requests of other callers, as for getProxyAuthenticator(); the requests that the module makes for such code use
        the manager's own

        @param url the URL; only the scheme, host, and port are used
        @param credentials the credentials

        @return the authenticator (for code that a sandbox restricts and that does not own the manager, a copy of it)

        @throw HTTP-CLIENT-URL-ERROR the URL is invalid or has no host

        @since HttpClientIo 1.0
    */
    HttpAuthenticator getAuthenticator(string url, hash<HttpClientCredentials> credentials) {
        HttpAuthenticator auth = getAuthenticatorIntern(url, credentials);
        return isStateCaller() ? auth : auth.copy();
    }

    #! The body of getAuthenticator(): returns the authenticator that the manager keeps, for its own requests
    private:internal HttpAuthenticator getAuthenticatorIntern(string url, hash<HttpClientCredentials> credentials) {
        string key = HttpRedirectFollower::getOriginKey(HttpRedirectFollower::parseOrigin(url)) + "\n"
            + credentials.username;
        Mutex al = HttpClientDeferredLog::lock(auth_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        *HttpAuthenticator auth = authenticators{key};
        if (!auth || !auth.hasCredentials(credentials.username, credentials.password)) {
            auth = authenticators{key} = ownerStep("authenticator", (credentials.username, credentials.password));
        }
        return auth;
    }

    #! Returns the authenticator for the credentials in the proxy URL, if any
    /** The authenticator answers the proxy challenges of the requests of every caller of the manager: code that a
        sandbox restricts and that does not own the manager gets a copy of it, so that it reads the credentials but
        cannot change the challenge state that the manager uses (see processProxyConnectFailure(), which refuses such
        code)

        @return the authenticator (for code that a sandbox restricts and that does not own the manager, a copy of it),
        or NOTHING if the proxy URL has no credentials

        @since HttpClientIo 1.0
    */
    *HttpAuthenticator getProxyAuthenticator() {
        if (!proxy_auth || isStateCaller()) {
            return proxy_auth;
        }
        return proxy_auth.copy();
    }

    #! Processes the error of a connection that failed because the proxy refused the \c CONNECT request
    /** A proxy that requires authentication answers a \c CONNECT request with a 407 response and a challenge; the
        challenge is processed with the credentials in the proxy URL, so that the next connection answers it.

        @param url the URL of the request whose connection failed
        @param err the error of the connection (see @ref HttpClientPollOperation::getError())

        @return @ref True if a new connection can answer the challenge; @ref False if the error is not an
        authentication challenge of the proxy, the proxy URL has no credentials, or the credentials were rejected

        @since HttpClientIo 1.0
    */
    bool processProxyConnectFailure(string url, *hash<auto> err) {
        checkStateCaller("change the proxy authentication of");
        return processProxyConnectFailureIntern(url, err);
    }

    #! Processes the proxy challenge for the code of this module, which acts for the request that it makes (qore#7830)
    /** The public method, processProxyConnectFailure(), refuses code that a sandbox restricts and that does not own the
        manager, as it changes the state of the proxy authentication that all callers share.  Reserved for the code of
        this module (see HttpClientIoSocketAccess::processProxyConnectFailure())

        @param access the token of the module
        @param url the URL of the request
        @param err the error of the connection

        @return as processProxyConnectFailure()

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final bool processProxyConnectFailureFor(object access, string url, *hash<auto> err) {
        HttpClientIoSocketAccess::check(access);
        return processProxyConnectFailureIntern(url, err);
    }

    #! The body of processProxyConnectFailure(), for the callers that were checked
    private:internal bool processProxyConnectFailureIntern(string url, *hash<auto> err) {
        if (!proxy_auth || err.status_code != 407) {
            return False;
        }
        *string sent;
        {
            Mutex al = HttpClientDeferredLog::lock(auth_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            sent = connect_auth{getEndpointKey(parseRequestUrl(url))};
        }
        return proxy_auth.processChallenge(err.headers, sent);
    }

    #! Returns the proxy information for a new connection to the given target, with the credentials for the proxy
    private *hash<auto> getConnectionProxyInfo(hash<auto> url_info) {
        if (!proxy_info || !proxy_auth) {
            return proxy_info;
        }
        string authorization;
        if (url_info.protocol == "https") {
            # the CONNECT request line has the target as sent by the connection: an IPv6 address literal in
            # brackets (qore#8645)
            authorization = proxy_auth.getAuthorization("CONNECT", sprintf("%s:%d", format_url_host(url_info.host),
                url_info.port));
            Mutex al = HttpClientDeferredLog::lock(auth_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            connect_auth{getEndpointKey(url_info)} = authorization;
        } else {
            # plain HTTP requests through the proxy carry Digest credentials in each request; see
            # prepareRequestHeaders()
            authorization = proxy_auth.getBasicCredentials();
        }
        return proxy_info + {"authorization": authorization};
    }

    #! Returns the header fields with the login in the user information of a URL added, if there is one
    /** For the requests that are sent with the header fields as given: those of @ref acquireStream(),
        @ref acquireAndStartStreaming() and @ref submitRequestAsync().  @ref request(), @ref requestAsync() and
        @ref openStream() add the same login themselves.

        A field \c Authorization with the user name and the password of the URL, percent-decoded, in the \c Basic
        scheme is added, unless the header fields have an \c Authorization field, in any case.  A URL with only a user
        name gives a login with an empty password, and one with only a password gives none, as with @ref request().

        Returns the header fields with the login of the URL for a request to that URL.

        @par Example:
        @code{.py}
HttpClientStreamHandle stream = mgr.acquireAndStartStreaming(url, "GET", "/events",
    HttpClientConnectionManager::addUrlLogin(url, {"Accept": MimeTypeSse}));
        @endcode

        @param url the URL of the request
        @param headers the header fields of the request

        @return the header fields to send

        @throw HTTP-CLIENT-URL-ERROR the user name or the password of the URL cannot be decoded (see
        @ref Util::decode_url_userinfo() "decode_url_userinfo()")

        @since HttpClientIo 1.29
    */
    static hash<auto> addUrlLogin(string url, *hash<auto> headers) {
        # the caller's header fields may be narrowed to one value type
        hash<auto!> rv = headers ?? {};
        if (!(select keys rv, $1.lwr() == "authorization")
                && (*hash<HttpClientCredentials> login = getUrlCredentials(url))) {
            rv.Authorization = HttpAuthenticator::getBasicAuthorization(login.username, login.password);
        }
        return rv;
    }

    #! Returns the credentials in the user information of a URL, if any
    private static *hash<HttpClientCredentials> getUrlCredentials(string url) {
        hash<UrlInfo> info;
        try {
            info = parse_url(url);
        } catch (hash<ExceptionInfo> ex) {
            # the URL is validated by the request
            return;
        }
        if (info.username.val()) {
            # the user information of a URL is percent-decoded with the rules of HTTPClient (qore#9200)
            return <HttpClientCredentials>{
                "username": decode_url_userinfo(info.username),
                "password": decode_url_userinfo(info.password, True) ?? "",
            };
        }
    }

    #! Returns the authenticator for a request: for the given credentials, else for the user information in the URL
    /** Code that a sandbox restricts and that does not own the manager gets a copy of the authenticator that the
        manager keeps, as from getAuthenticator(); the requests that the module makes for such code use the manager's
        own (see HttpClientIoSocketAccess::getRequestAuthenticator())

        @param url the URL of the request
        @param credentials the credentials of the request, if any

        @return the authenticator (for code that a sandbox restricts and that does not own the manager, a copy of it),
        or @ref nothing if the request has no credentials

        @since HttpClientIo 1.0
    */
    *HttpAuthenticator getRequestAuthenticator(string url, *hash<HttpClientCredentials> credentials) {
        *HttpAuthenticator auth = getRequestAuthenticatorIntern(url, credentials);
        return (!auth || isStateCaller()) ? auth : auth.copy();
    }

    #! Returns the authenticator that the manager keeps for a request, for the code of this module (qore#7837)
    /** Reserved for the code of this module, which acts for the request that it makes (see
        HttpClientIoSocketAccess::getRequestAuthenticator())

        @param access the token of the module
        @param url the URL of the request
        @param credentials the credentials of the request, if any

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.3
    */
    final *HttpAuthenticator getRequestAuthenticatorFor(object access, string url,
            *hash<HttpClientCredentials> credentials) {
        HttpClientIoSocketAccess::check(access);
        return getRequestAuthenticatorIntern(url, credentials);
    }

    #! The body of getRequestAuthenticator(): returns the authenticator that the manager keeps
    private:internal *HttpAuthenticator getRequestAuthenticatorIntern(string url,
            *hash<HttpClientCredentials> credentials) {
        if (!credentials) {
            credentials = getUrlCredentials(url);
        }
        if (credentials) {
            return getAuthenticatorIntern(url, credentials);
        }
    }

    #! Returns the headers of the next request of a redirect chain, with cookies and credentials
    /** Used by clients that send requests with the lower-level APIs of the manager, so that they send cookies and
        credentials like @ref request(); see @ref processAuthChallenge()

        @param rf the redirect state of the request
        @param auth the authenticator for the origin of the original request, if any; see
        @ref getRequestAuthenticator()
        @param auth_state the state of the request, initially returned by @ref newRequestState(); updated with the
        credentials sent
        @param decoded @ref True if the response body is decoded; see @ref addDefaultHeaders()

        @return the request headers to send

        @since HttpClientIo 1.0
    */
    hash<auto> prepareRequestHeaders(HttpRedirectFollower rf, *HttpAuthenticator auth,
            reference<hash<auto>> auth_state, bool decoded = True) {
        return prepareRequestHeadersIntern(rf, auth, \auth_state, decoded);
    }

    #! Returns the headers of the next request for the code of this module, which acts for the request that it makes (qore#7837)
    /** Reserved for the code of this module (see HttpClientIoSocketAccess::prepareRequestHeaders())

        @param access the token of the module

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final hash<auto> prepareRequestHeadersFor(object access, HttpRedirectFollower rf, *HttpAuthenticator auth,
            reference<hash<auto>> auth_state, bool decoded = True) {
        HttpClientIoSocketAccess::check(access);
        return prepareRequestHeadersIntern(rf, auth, \auth_state, decoded);
    }

    #! The body of prepareRequestHeaders()
    private:internal hash<auto> prepareRequestHeadersIntern(HttpRedirectFollower rf, *HttpAuthenticator auth,
            reference<hash<auto>> auth_state, bool decoded = True) {
        string origin = rf.getOrigin();
        string path = rf.getPath();
        hash<auto> hdr = addDefaultHeaders(auth_state.cookies ?? True
            ? addCookieHeadersIntern(origin, path, rf.getHeaders(), auth_state.cookie_jar)
            : rf.getHeaders(), decoded);
        remove auth_state.sent;
        remove auth_state.sent_proxy;
        # credentials are sent only to the origin of the original request, and never instead of the caller's
        if (auth && rf.isOriginalOrigin() && !(select keys hdr, $1 =~ /^authorization$/i)) {
            auth_state.sent = hdr.Authorization = auth.getAuthorization(rf.getMethod(), path, rf.getBody());
        }
        if (proxy_auth) {
            hash<UrlInfo> info = parseRequestUrl(origin);
            if (info.protocol == "http" && !isUnixSocketTarget(info)
                    && !(select keys hdr, HTTPClient::isProxyAuthorizationHeader($1))) {
                if (proxy_auth.hasDigestChallenge()) {
                    # the request target of a request through a proxy is the absolute URL
                    # (an IPv6 address literal in brackets; qore#8645)
                    string target = sprintf("http://%s%s%s", format_url_host(info.host),
                        info.port == 80 ? "" : ":" + info.port, path);
                    auth_state.sent_proxy = hdr."Proxy-Authorization" = proxy_auth.getAuthorization(rf.getMethod(),
                        target, rf.getBody());
                } else {
                    # the connection sends Basic credentials
                    auth_state.sent_proxy = proxy_auth.getBasicCredentials();
                }
            }
        }
        return hdr;
    }

    #! Processes an authentication challenge (401 or 407) of a response
    /** A challenge of the server (401) is answered with the credentials of the request, and a challenge of the proxy
        (407) with the credentials in the proxy URL; each is answered once for each request of a redirect chain.

        @param status_code the status code of the response
        @param resp_headers the response headers with lower-case names
        @param auth the authenticator for the origin of the original request, if any
        @param auth_state the authentication state of the request, as updated by @ref prepareRequestHeaders()

        @return @ref True if the request should be sent again, with the headers returned by
        @ref prepareRequestHeaders(), to answer the challenge

        @since HttpClientIo 1.0
    */
    bool processAuthChallenge(int status_code, *hash<auto> resp_headers, *HttpAuthenticator auth,
            reference<hash<auto>> auth_state) {
        if (proxy_auth) {
            checkStateCaller("answer the proxy challenges of");
        }
        return processAuthChallengeIntern(status_code, resp_headers, auth, \auth_state);
    }

    #! Processes an authentication challenge for the code of this module, which acts for the request that it makes (qore#7837)
    /** Reserved for the code of this module (see HttpClientIoSocketAccess::processAuthChallenge())

        @param access the token of the module

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final bool processAuthChallengeFor(object access, int status_code, *hash<auto> resp_headers,
            *HttpAuthenticator auth, reference<hash<auto>> auth_state) {
        HttpClientIoSocketAccess::check(access);
        return processAuthChallengeIntern(status_code, resp_headers, auth, \auth_state);
    }

    #! The body of processAuthChallenge(), for the callers that were checked
    private:internal bool processAuthChallengeIntern(int status_code, *hash<auto> resp_headers,
            *HttpAuthenticator auth, reference<hash<auto>> auth_state) {
        if (status_code == 401 && auth && auth_state.sent && !auth_state.answered
                && auth.processChallenge(resp_headers, auth_state.sent)) {
            auth_state.answered = True;
            return True;
        }
        if (status_code == 407 && proxy_auth && auth_state.sent_proxy && !auth_state.proxy_answered
                && proxy_auth.processChallenge(resp_headers, auth_state.sent_proxy)) {
            auth_state.proxy_answered = True;
            return True;
        }
        # the next request of a redirect chain can answer its own challenge
        if (status_code != 401 && status_code != 407) {
            remove auth_state.answered;
            remove auth_state.proxy_answered;
        }
        return False;
    }

    #! Returns the redirect state of a request
    /** @param url the URL of the request
        @param path the request target
        @param method the HTTP method
        @param headers the request headers
        @param body the request body
        @param max_redirects the maximum number of redirects of the request, if not that of this manager

        @throw HTTPCLIENT-URL-ERROR the URL is invalid or has no host
    */
    private HttpRedirectFollower newRedirectFollower(string url, string path, string method, *hash<auto> headers,
            *data body, *softlist<string> sensitive_headers, *int max_redirects, *bool redirect_passthru) {
        # the URL is validated with the errors of this module before the follower parses it
        parseRequestUrl(url);
        return getRedirectFollower(url, path, method, headers, body, sensitive_headers, max_redirects,
            redirect_passthru);
    }

    #! Logs a redirect that is about to be followed
    private logRedirect(HttpRedirectFollower rf, int status_code, *hash<auto> resp_headers) {
        # the location is given with any password and the values of its sensitive query parameters masked
        log(LoggerLevel::DEBUG, "redirect %d/%d: %d -> %s", rf.getRedirects().size() + 1, rf.getMaxRedirects(),
            status_code, http_client_diagnostic_target(get_masked_url(resp_headers.location.toString())));
    }

    #! Returns request headers with the default headers of the manager added
    /** The \c User-Agent header, and for a response body that is decoded the \c Accept-Encoding header, are added
        from the \c user_agent and \c accept_encoding options unless the headers have them, in any case

        @param headers the request headers
        @param decoded @ref True if the response body is decoded by the manager, so that a compressed response can be
        accepted

        @return the request headers with the default headers

        @since HttpClientIo 1.0
    */
    hash<auto> addDefaultHeaders(*hash<auto> headers, bool decoded = True) {
        # the headers are set in an "auto!" local: a caller's literal may be narrowed (e.g. hash<string, int> for
        # {"X-Count": 1}), and adding a string header would throw
        hash<auto!> rv = headers ?? {};
        if (opts.user_agent.val() && !(select keys rv, $1 =~ /^user-agent$/i)) {
            rv."User-Agent" = opts.user_agent;
        }
        if (decoded && opts.accept_encoding.val() && !(select keys rv, $1 =~ /^accept-encoding$/i)) {
            rv."Accept-Encoding" = opts.accept_encoding;
        }
        return rv;
    }

    #! Returns request headers with the cookies from the cookie jar for the given target added
    /** If cookie handling is disabled or the jar holds no cookies for the target, the headers are returned
        unchanged.  Cookies from the jar are appended to a \c Cookie header already in \a headers, which is found
        case-insensitively, so a request never has more than one \c Cookie header (RFC 6265 section 5.4).

        @param url the URL of the target; the scheme and host are used
        @param path the request target
        @param headers the request headers
        @param jar the cookie jar to use; if not given, the cookie jar of the manager

        @return the request headers with any cookies from the jar

        @since HttpClientIo 1.0
    */
    hash<auto> addCookieHeaders(string url, string path, *hash<auto> headers, *CookieJar jar) {
        return addCookieHeadersIntern(url, path, headers, jar);
    }

    #! The body of addCookieHeaders()
    private:internal hash<auto> addCookieHeadersIntern(string url, string path, *hash<auto> headers, *CookieJar jar) {
        # the headers are set in an "auto!" local: a caller's literal may be narrowed (e.g. hash<string, int> for
        # {"X-Count": 1}), and adding the Cookie header would throw
        hash<auto!> req_headers = headers ?? {};
        jar = jar ?? cookie_jar;
        if (!jar) {
            return req_headers;
        }
        hash<UrlInfo> url_info = parseRequestUrl(url);
        *string cookie_hdr = jar.getCookieHeader(url_info.host, path, url_info.protocol == "https");
        if (!cookie_hdr) {
            return req_headers;
        }
        *string key = (select keys req_headers, $1 =~ /^cookie$/i)[0];
        if (key && req_headers{key}.val()) {
            req_headers{key} += "; " + cookie_hdr;
        } else {
            req_headers{key ?? "Cookie"} = cookie_hdr;
        }
        return req_headers;
    }

    #! Stores the cookies set by a response in the cookie jar
    /** Does nothing if cookie handling is disabled.

        @param url the URL of the request that received the response; the scheme and host are used
        @param path the request target of the request that received the response
        @param resp_headers the response headers with lower-case names
        @param jar the cookie jar to use; if not given, the cookie jar of the manager

        @since HttpClientIo 1.0
    */
    storeResponseCookies(string url, string path, *hash<auto> resp_headers, *CookieJar jar,
            *HttpClientCreatorProof proof) {
        if (isOwnJar(jar ?? cookie_jar)) {
            checkStateCaller("store cookies in the jar of", proof);
        }
        storeResponseCookiesIntern(url, path, resp_headers, jar);
    }

    #! The body of storeResponseCookies(), for the callers that were checked
    private:internal storeResponseCookiesIntern(string url, string path, *hash<auto> resp_headers, *CookieJar jar) {
        jar = jar ?? cookie_jar;
        if (jar && resp_headers) {
            # without a caller, the origin counts that the starter of the request decided before it was sent
            hash<UrlInfo> url_info = isDecidedOrigin(url) ? parseRequestUrlIntern(url) : parseRequestUrl(url);
            jar.processResponseHeaders(url_info.host, path, url_info.protocol == "https", resp_headers);
        }
    }

    #! Returns the initial state of a request for @ref prepareRequestHeaders() and @ref processAuthChallenge()
    /** @param options the options of the request; the \c cookie_jar and \c cookies options are used

        @return the state of the request

        @throw HTTPCLIENT-OPTION-ERROR the \c hide_target or the \c send_once option is set, which only @ref request()
        takes

        @since HttpClientIo 1.0
    */
    hash<auto> newRequestState(*hash<HttpClientRequestOptions> options) {
        if (options.hide_target) {
            throw "HTTPCLIENT-OPTION-ERROR", "the \"hide_target\" option is supported only by request()";
        }
        checkNotSendOnce(options);
        # the state holds values of any type; a hash literal would be typed by its values
        hash<auto> rv();
        rv.cookie_jar = options.cookie_jar;
        rv.cookies = options.cookies ?? True;
        return rv;
    }

    #! Refuses the \c send_once option where the request could be sent again (qore#10488)
    private:internal static checkNotSendOnce(*hash<HttpClientRequestOptions> options) {
        if (options.send_once) {
            throw "HTTPCLIENT-OPTION-ERROR", "the \"send_once\" option is supported only by request()";
        }
    }

    #! Stores the cookies of a response in the cookie jar of a request, unless the request uses no cookies
    /** @param state the state of the request; see @ref newRequestState()
        @param rf the redirect state of the request
        @param resp_headers the response headers with lower-case names

        @since HttpClientIo 1.0
    */
    storeStateCookies(hash<auto> state, HttpRedirectFollower rf, *hash<auto> resp_headers) {
        if ((state.cookies ?? True) && isOwnJar(state.cookie_jar ?? cookie_jar)) {
            checkStateCaller("store cookies in the jar of");
        }
        storeStateCookiesIntern(state, rf, resp_headers);
    }

    #! Stores the cookies of a response for the code of this module, which acts for the request that it makes (qore#7837)
    /** Reserved for the code of this module (see HttpClientIoSocketAccess::storeStateCookies())

        @param access the token of the module

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final storeStateCookiesFor(object access, hash<auto> state, HttpRedirectFollower rf, *hash<auto> resp_headers) {
        HttpClientIoSocketAccess::check(access);
        storeStateCookiesIntern(state, rf, resp_headers);
    }

    #! The body of storeStateCookies(), for the callers that were checked
    private:internal storeStateCookiesIntern(hash<auto> state, HttpRedirectFollower rf, *hash<auto> resp_headers) {
        if (state.cookies ?? True) {
            storeResponseCookiesIntern(rf.getOrigin(), rf.getPath(), resp_headers, state.cookie_jar);
        }
    }

    #! Returns @ref True if the given response status code is a redirect that is followed automatically
    /** The redirects followed are 301, 302, 303, 307, and 308 (RFC 9110 section 15.4); 300 (no single target),
        304 (not a redirect), 305 (deprecated for security reasons), and 306 (unused) are returned to the caller

        @param status_code the HTTP response status code

        @return @ref True if the status code is a redirect that is followed automatically

        @since HttpClientIo 1.0
    */
    static bool isFollowedRedirectStatus(int status_code) {
        return HttpRedirectFollower::isFollowedStatus(status_code);
    }

    #! Percent-encodes octets that cannot appear in an HTTP request target
    /** Percent-encoded octets and URI delimiters are kept exactly as given, so an encoded delimiter is never
        decoded
    */
    private static string encodeRequestTarget(string target) {
        return HttpRedirectFollower::encodeTarget(target);
    }

    #! Performs a single HTTP request with connection retry (no redirect following)
    /** @param max_body the maximum size of the response body of this request, if given: the response is then received
        as a stream, and its body is limited as it arrives (see @ref HttpClientStreamHandle::requestWithBodyLimit());
        otherwise the \c max_response_body_size option limits it
        @param discarded with \a max_body: a closure that returns @ref True for a response whose body the caller
        discards (see @ref HttpClientStreamHandle::requestWithBodyLimit())
        @param send_once if @ref True, the request is not sent again once it may have reached the server, and the
        argument of an error says with \c request_sent if it may have; see HttpClientRequestOptions::send_once
    */
    private hash<auto> requestIntern(string url, string method, string path,
            *hash<auto> headers, *data body, *timeout timeout_ms, bool decode_text, *int max_body,
            *code discarded, *bool verify_tls,
            *code<nothing(hash<HttpClientAttemptInfo>)> attempt_cb,
            string attempt_cause = "first", *string attempt_cause_reason, bool send_once = False) {
        int max_retries = opts.max_request_retries;
        # the decisions to send the request again; see resendRequest()
        hash<HttpClientResendInfo> resend();
        bool timeout_retried = False;
        bool proxy_connect_retried = False;
        bool alpn_fallback_done = False;
        string iter_cause = attempt_cause;
        *string iter_cause_reason = attempt_cause_reason;
        *hash<auto> attempt_ep = attempt_cb ? http_client_extract_attempt_endpoint(url) : NOTHING;
        # the connection error of the last attempt that was resent, which decides how a timeout of the request is
        # reported (qore#6849, qore#7475, qore#8309); attempt_history holds what the final error reports (qore#9114)
        *hash<ExceptionInfo> retried_error;
        *HttpClientStreamHandle retried_stream;
        # the errors of the earlier attempts of the request, the latest first, which its final error reports
        # (qore#9114); unlike retried_error, it is kept when a stale pooled connection is retried
        *hash<ExceptionInfo> attempt_history;
        # The request's timeout bounds the whole request (#6429): the acquisition of each attempt's connection, the
        # wait for it to become ready, the wait for the response, and the decision to send the request again share one
        # deadline; no attempt starts once it has passed.  Without a request timeout there is no deadline (see the
        # io_timeout option).
        timeout request_limit = timeout_ms ?? opts.request_timeout;
        *int request_deadline = request_limit > 0 ? clock_get_monotonic_us() + request_limit * 1000 : NOTHING;
        bool previous_submission = False;
        # with send_once: if the request may have reached the server; only an error that says that nothing was written
        # proves the opposite once it was submitted, not the server's word that it did not process it (qore#10488)
        bool maybe_sent = False;
        on_error {
            if (send_once) {
                rethrow $1.err, $1.desc, withRequestSent($1.arg, maybe_sent);
            }
            if (previous_submission && !isIdempotentMethod(method)) {
                rethrow $1.err, $1.desc, afterSubmission($1.err, $1.arg);
            }
        }
        while (True) {
            *HttpClientStreamHandle stream;
            int attempt_start_us = attempt_cb ? clock_get_monotonic_us() : 0;
            bool attempt_reported = False;
            # A refusal on its own is repeatable. After resubmission, conservatively retain
            # the first submission even if it ended with an explicit stream refusal.
            bool retrying = False;
            on_exit {
                if (retrying && stream && stream.isSubmitted()) {
                    previous_submission = True;
                }
            }
            bool expired_before_wait = False;
            # only an error of the transport itself proves that nothing was written
            bool unsent = False;
            try {
                # the acquisition of the connection is bounded by the request's deadline: the happy-eyeballs race,
                # the wait for a connection that another request is creating
                stream = acquireStreamUntil(url, NOTHING, request_deadline, \expired_before_wait, verify_tls);
                stream.setRequestDeadline(request_deadline, request_limit);
                # every attempt, including a resend after a stale connection was detected, waits until the request's
                # deadline (the stream ends its waits there); reused pooled connections are not given a shorter
                # time: a slow response is not a dead connection.  Stale connections are detected at the
                # TCP/protocol layer (RST, GOAWAY, connection-reset errors) or by the io_timeout option.
                log(LoggerLevel::DEBUG, "requestIntern %s %s: reused=%y timeout_retried=%y remaining=%dms",
                    method, http_client_diagnostic_target(path), stream.wasConnectionReused(), timeout_retried,
                    request_deadline ? (request_deadline - clock_get_monotonic_us()) / 1000 : -1);
                stream.setDecodeText(decode_text);
                # a request with a limit of its own receives its body as a poll operation does: limited as it arrives,
                # without the limit of the connection, which applies to a body received whole (qore#8896)
                hash<auto> resp;
                try {
                    resp = exists max_body
                        ? stream.requestWithBodyLimit(method, path, headers, body, timeout_ms, max_body, discarded)
                        : stream.request(method, path, headers, body, timeout_ms);
                } catch (hash<ExceptionInfo> ex) {
                    unsent = isUnsentRequestErrorStatic(ex);
                    hash<ExceptionInfo> full = withStreamConnectionError(stream, ex);
                    rethrow full.err, full.desc, full.arg;
                }
                if (attempt_cb && !attempt_reported) {
                    attempt_reported = True;
                    int dur_ms = max(0, (clock_get_monotonic_us() - attempt_start_us) / 1000);
                    http_client_emit_attempt(attempt_cb, <HttpClientAttemptInfo>{
                        "host": attempt_ep.host,
                        "port": attempt_ep.port,
                        "http_status": resp.status_code,
                        "send_state": "completely_sent",
                        "duration_ms": dur_ms,
                        "cause": iter_cause,
                        "cause_reason": iter_cause_reason,
                    });
                }
                checkAltSvc(url, resp);
                return resp;
            } catch (hash<ExceptionInfo> ex) {
                # set before anything else here can raise an error
                maybe_sent = stream && stream.isSubmitted() && !unsent;
                if (attempt_cb && !attempt_reported) {
                    attempt_reported = True;
                    int dur_ms = max(0, (clock_get_monotonic_us() - attempt_start_us) / 1000);
                    *int observed_status;
                    if (stream) {
                        *hash<auto> sr = stream.getResponse();
                        if (sr && sr.status_code) {
                            observed_status = sr.status_code.toInt();
                        }
                    }
                    if (!exists observed_status && ex.arg.typeCode() == NT_HASH && ex.arg.status_code) {
                        observed_status = ex.arg.status_code.toInt();
                    }
                    http_client_emit_attempt(attempt_cb, <HttpClientAttemptInfo>{
                        "host": attempt_ep.host,
                        "port": attempt_ep.port,
                        "http_status": observed_status,
                        "send_state": exists observed_status
                            ? "completely_sent"
                            : http_client_classify_failed_send_state(stream, ex),
                        "error_code": ex.err,
                        "duration_ms": dur_ms,
                        "cause": iter_cause,
                        "cause_reason": iter_cause_reason,
                    });
                }
                # test hook (a debug build of the library only; see dbgSetAttemptFailedHook())
                if (Option::HAVE_LIBRARY_DEBUGGING && dbg_attempt_failed_hook) {
                    callAttemptFailedHook(ex, request_deadline);
                }
                if (send_once && maybe_sent) {
                    hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                    rethrow chained.err, chained.desc, chained.arg;
                }
                # A pinned persistent-session request must never retry on a fresh or evicted
                # connection — that would break the connection-scoped transaction affinity and
                # start a second transaction on another socket.  Surface the error so the caller
                # discards the leased connection (which makes the server roll back and tear down).
                if (getPinnedConnection()) {
                    rethrow;
                }
                # no retry or resend starts once the request's time has run out (#6429); the stream's flag decides,
                # not only the clock: a wait can end up to a clock tick before the deadline
                if ((stream && stream.requestDeadlineExpired())
                        || (request_deadline && clock_get_monotonic_us() >= request_deadline)) {
                    if (retried_error && ex.err == "HTTPCLIENT-TIMEOUT") {
                        if (!stream && expired_before_wait) {
                            throwExpiredAttemptTimeout(url, retried_stream, request_limit ?? 0, attempt_history);
                        }
                        # a timeout that names earlier attempts of its own keeps them (qore#9114)
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    # an error of the attempt that resendRequest() would send the request again for if it had time
                    # left is the timeout of the request (qore#7475)
                    if (wouldRetryAttempt(method, stream, ex, resend.retries, opts.max_request_retries,
                            resend.h3_close_retried, True, True, resend.recycled, alpn_fallback_done)) {
                        throwExpiredAttemptTimeout(url, stream, request_limit ?? 0,
                            withRetriedError(ex, attempt_history));
                    }
                    # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                    if (attempt_history) {
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    rethrow;
                }
                # Handle HTTPCLIENT-TIMEOUT before the generic isConnectionError
                # retry.  HTTPCLIENT-TIMEOUT is in isConnectionError() for the
                # benefit of acquireAndStartStreaming / submitRequestAsync where
                # timeouts are connection-establishment errors that legitimately
                # warrant full retry.  But in requestIntern(), the timeout may
                # come from Future.get() (a *request* timeout on an established
                # connection).  Letting isConnectionError catch it here causes
                # up to MaxRequestRetries full-timeout retries against a dead
                # server (e.g. 3 × 10s = 30s+), when the correct behavior is:
                # only retry once on a reused pooled connection (stale detection),
                # never on a fresh connection (genuinely unreachable).  A connection that never became ready (the
                # request was not submitted on it) is not a stale connection: other requests may be waiting for it
                # too, and its connect is bounded by connect_timeout (#6429).
                if (ex.err == "HTTPCLIENT-TIMEOUT") {
                    if (stream && stream.wasConnectionReused() && stream.isSubmitted() && !timeout_retried
                            && resend.retries < max_retries && canRetryRequest(method, stream)) {
                        timeout_retried = True;
                        ++resend.retries;
                        HttpClientConnection timed_out_conn = HttpClientIoSocketAccess::connectionOf(stream);
                        closeTimedOutConnection(timed_out_conn);
                        evictDeadConnections(url);
                        log(LoggerLevel::DEBUG, "request timed out on pooled %s connection %d (%s), "
                            "evicting stale connection and retrying within the remaining %s (%d/%d)",
                            timed_out_conn.getProtocol(), timed_out_conn.getConnectionId(),
                                log_get_masked_exception_desc(ex),
                            request_deadline
                                ? sprintf("%d ms", (request_deadline - clock_get_monotonic_us()) / 1000)
                                : "time (no deadline)",
                            resend.retries, max_retries);
                        # the attempt before was not a connection error, but the request names it (qore#9114)
                        remove retried_error;
                        remove retried_stream;
                        attempt_history = withRetriedError(ex, attempt_history);
                        iter_cause = "retry";
                        iter_cause_reason = "stale_timeout";
                        retrying = True;
                        continue;
                    }
                    # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                    if (attempt_history) {
                        hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                        rethrow chained.err, chained.desc, chained.arg;
                    }
                    rethrow;
                }
                # a proxy that refused the CONNECT request with an authentication challenge is answered once with a
                # new connection
                if (ex.err == "HTTPCLIENT-CONNECT-ERROR" && !proxy_connect_retried
                        && processProxyConnectFailureIntern(url, ex.arg)) {
                    proxy_connect_retried = True;
                    evictDeadConnections(url);
                    log(LoggerLevel::DEBUG, "answering the authentication challenge of the proxy for %s",
                        http_client_diagnostic_target(get_masked_url(url)));
                    retried_error = ex;
                    # the error of every earlier attempt is kept: the request names the first cause (qore#9114)
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    iter_cause = "auth_replay";
                    iter_cause_reason = "proxy_auth";
                    retrying = True;
                    continue;
                }
                # An ALPN refusal on a pooled connecting H2 connection in auto mode falls back to HTTP/1.1 once
                # without using up max_request_retries (qore#10094)
                if (handleUncountedAlpnFallback(url, stream, ex, \alpn_fallback_done)) {
                    retried_error = ex;
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    iter_cause = "retry";
                    iter_cause_reason = "alpn_fallback";
                    retrying = True;
                    continue;
                }
                if (resendRequest(url, method, stream, ex, \resend)) {
                    retried_error = ex;
                    # the error of every earlier attempt is kept: the request names the first cause (qore#9114)
                    attempt_history = withRetriedError(ex, attempt_history);
                    retried_stream = stream;
                    iter_cause = "retry";
                    iter_cause_reason = "transport_retry";
                    retrying = True;
                    continue;
                }
                # an attempt that failed after a retried one names the error that the retry was for (qore#9114)
                if (attempt_history) {
                    hash<ExceptionInfo> chained = withRetriedError(ex, attempt_history);
                    rethrow chained.err, chained.desc, chained.arg;
                }
                rethrow;
            }
        }
    }

    #! Returns connection pool statistics
    /** @return a hash with the following keys:
        - \c total_connections (int): total number of pooled connections across all hosts
        - \c total_usable_connections (int): total number of pooled connections that can accept new streams
        - \c total_active_streams (int): total number of active streams across all connections
        - \c hosts (int): number of distinct pool keys (scheme, host and port) in the pool
        - \c per_host (hash<string, hash<auto>>): per-host breakdown keyed by the pool key (\c "host:port" for \c http
          URLs, \c "host:port|tls" for \c https URLs, and \c "host:port|tls|verified" for the connections of the
          targets of redirects to another origin, which verify the server whatever the opt-out of the manager, see
          getPoolKey()), where
          each value is a hash with:
          - \c connections (int): number of connections to that host
          - \c usable_connections (int): number of connections to that host that can accept new streams
          - \c active_streams (int): total active streams on those connections
          - \c draining (int): number of connections in GOAWAY/draining state
        - \c protocol (string): configured protocol selection ("auto", "h1", "h2", or "h3")
        - \c recent_closes (list<hash<auto>>): the connections closed most recently, with why (see
          @ref getRecentCloses(); qore#7443)
    */
    hash<auto> getStats() {
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        RWLock al = HttpClientDeferredLog::readLock(pool_lock);
        on_exit HttpClientDeferredLog::readUnlock(al);

        int total_connections = 0;
        int total_usable_connections = 0;
        int total_active_streams = 0;
        hash<auto> per_host = {};

        foreach string key in (keys pool) {
            list<HttpClientConnection> conns = pool{key};
            int host_connections = conns.size();
            int host_usable_connections = 0;
            int host_streams = 0;
            int host_draining = 0;
            foreach HttpClientConnection conn in (conns) {
                host_streams += conn.getActiveStreamCount();
                if (conn.isDraining()) {
                    ++host_draining;
                } else if (!conn.isClosed() && isConnectionAlive(conn)) {
                    ++host_usable_connections;
                }
            }
            total_connections += host_connections;
            total_usable_connections += host_usable_connections;
            total_active_streams += host_streams;
            per_host{key} = {
                "connections": host_connections,
                "usable_connections": host_usable_connections,
                "active_streams": host_streams,
                "draining": host_draining,
            };
        }

        return {
            "total_connections": total_connections,
            "total_usable_connections": total_usable_connections,
            "total_active_streams": total_active_streams,
            "hosts": per_host.size(),
            "per_host": per_host,
            "protocol": opts.protocol,
            # the connections closed most recently, with why and the streams active on them (qore#7443)
            "recent_closes": getRecentCloses(),
        };
    }

    #! Returns the connections closed most recently, oldest first, with why (qore#7443)
    /** @return a list of hashes with the keys \c connection_id, \c protocol, \c reason (why it was closed, see
        @ref HttpClientConnection::setCloseReason()), \c active_streams (the streams active on it when it was closed)
        and \c closed (when); at most the last 16 connections are kept

        @since HttpClientIo 1.0
    */
    list<hash<auto>> getRecentCloses() {
        Mutex al = HttpClientDeferredLog::lock(recent_closes_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        return recent_closes;
    }

    #! Returns per-connection info for currently-pooled connections, including the negotiated protocol
    /** Unlike @ref getStats(), which reports aggregate pool counters and the
        <i>configured</i> protocol mode (@ref HttpClientConnectionManagerOptions::protocol),
        this method returns one @ref HttpClientConnectionInfo hash for each
        currently-pooled connection, each carrying the <i>negotiated</i> @c protocol
        (\c "h1", \c "h2", or \c "h3") for that specific connection along with its
        host, port, state, active-stream count, and TLS flag.

        @param url if provided, only connections for this URL's scheme, host and
        port are returned; the scheme defaults to \c "https" and the port to the scheme
        default (443/80) when absent, matching connection routing.  If omitted,
        connections to every pooled host are returned.

        @return a list of @ref HttpClientConnectionInfo hashes; empty if no
        matching connection is currently pooled (for example before the first
        request, or for a host that has never been contacted)

        @throw HTTPCLIENT-URL-ERROR the \a url argument is not a valid URL or is missing a host

        @note A connection still in the @ref HttpClientConnectionState::Connecting
        state reports the protocol it is negotiating; the value is authoritative
        once the connection reaches @ref HttpClientConnectionState::Ready.

        @par Example
        @code{.py}
# report the negotiated protocol of every live pooled connection
foreach hash<HttpClientConnectionInfo> info in (manager.getConnectionInfo()) {
    printf("%s:%d -> %s (%d active streams)\n", info.host, info.port,
        info.protocol, info.active_streams);
}
        @endcode

        @see @ref getStats() for aggregate pool statistics
    */
    list<hash<HttpClientConnectionInfo>> getConnectionInfo(*string url) {
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        # the connections of both pools of the origin: those with the options of the manager, and those that verify the
        # server whatever its opt-out, of the targets of redirects to another origin (qore#9124)
        *hash<string, bool> filter_keys;
        if (exists url) {
            filter_keys = map {$1: True}, getOriginPoolKeys(parseRequestUrl(url));
        }

        # Snapshot the matching connections under the pool lock, then build the
        # info list after releasing it: HttpClientConnection::getConnectionInfo()
        # takes the connection's own lock, so we must not hold pool_lock across
        # that call (avoids any pool_lock -> connection-lock nesting).
        list<HttpClientConnection> conns = ();
        {
            # Pin @c pool_lock across this block: see @ref pool_lock_pin.
            RWLock pool_lock_pin = pool_lock;
            RWLock al = HttpClientDeferredLog::readLock(pool_lock);
            on_exit HttpClientDeferredLog::readUnlock(al);
            foreach string key in (keys pool) {
                if (filter_keys && !filter_keys{key}) {
                    continue;
                }
                conns += pool{key};
            }
        }

        list<hash<HttpClientConnectionInfo>> rv = ();
        foreach HttpClientConnection conn in (conns) {
            rv += conn.getConnectionInfo();
        }
        return rv;
    }

    #! Closes all connections
    /** Waits for the calls of other threads that are inside the manager to end (at most the connect timeout plus 5
        seconds).

        User code that the manager runs can call it, also when the manager runs it in a call of its own or in the step
        of a race that it drives on a callback worker of the I/O controller:
        - the first-connection callback (setFirstConnectionCallback())
        - the logger of the manager (its appenders and filters, and the log masks of the manager): the manager calls
          it with none of its locks held, also for a message that the manager, a connection or a stream logs under a
          lock of the manager or in the step of a race; such a message is passed to the logger, on the thread that
          logged it, when the lock is released or the step is done (see @ref setLogger(); qore#8913)

        Called in a call of the manager or in a step of a race, on the same thread, it does not wait for that call or
        step, which goes on with the manager shut down; a closeAll() or destructor in another thread still waits for
        it.  If that user code deletes the manager, the call or step that runs it ends with an
        \c OBJECT-ALREADY-DELETED exception when it next uses the manager (qore#8913).  The completion callback of an
        asynchronous request runs on a callback worker outside the call that started the request: closeAll() there
        waits for the calls of other threads as anywhere else.

        A callback worker of the I/O controller that calls it, or that releases the last reference to the manager, does
        not wait for other work that needs a callback worker: the steps of races that have not begun are dropped, as
        the races have ended, and the messages that a step passes to the logger on another worker are not waited for.
        A task of the I/O controller (@ref Qore::AsyncIoController::submitTask() "AsyncIoController::submitTask()") that
        calls it, and a manager that is deleted with the modules at the end of the process, do not wait for the steps of
        races that have not begun either.
        Release a manager in a callback only if none of the following waits for that callback, as the callback worker
        then waits for the full time above, and other callbacks can be delayed:
        - a call of the manager in another thread whose first-connection callback or logger waits for a callback
        - a call of the manager in another thread that waits for a lock that the callback holds
        - a call of another manager, on another callback worker, that closes this one

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7828):
        the manager's connections serve the requests of all of its callers
    */
    closeAll() {
        checkStateCaller();
        closeAllIntern();
    }

    #! Returns a closure that closes all connections as closeAll() does, for the code that may close them now
    /** The caller is checked when the closure is returned, as closeAll() checks it, and not when it is called: code
        that takes over a manager (or a client that owns one) and closes it when it is destroyed takes the closure
        when it takes the manager, so that the destructor closes it whoever's code releases the object (qore#9608).
        A destructor runs as the code that releases the object, which can be the code of another %Program than the
        code that created the object, but with the provenance of the object: when the host releases an object that a
        sandbox created, the code is restricted by the sandbox and is not the owner of the manager, so closeAll() would
        be refused.

        The closure closes this manager only, and can be called any number of times.  It is given only to code that
        may close the manager when it asks for it (its owner, or the code that gives the proof of its owner), which
        can close the manager itself then, so it gives that code no right that it does not have; it must not be given
        to other code.  Unlike closeAll(), which takes no proof, the closure can be taken with the proof of the
        manager's owner: that proof is only held by code of the owner (such as a client that the owner's code
        created, see HttpClientCreatorProof), which closes the manager when its last client is released.

        @param proof the proof of the manager's owner, as for the other methods that take it; see checkStateCaller()

        @return a closure that closes all connections of the manager, as closeAll() does, without a caller check

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the manager, and gives no
        proof of its owner

        @since HttpClientIo 1.8
    */
    code<nothing()> getCloser(*HttpClientCreatorProof proof) {
        checkStateCaller("close the connections of", proof);
        return sub () {
            closeAllIntern();
        };
    }

    #! Returns a closure that runs a logger change in which setLogger() of this manager makes no check of its caller
    /** The caller is checked when the closure is returned, as setLogger() and addLogMask() check it: a client that
        creates the manager for itself takes the closure when it creates the manager, so that whoever may change the
        client also gives its logger to the manager that the client alone holds (the code of another %Program of the
        same @ref Qore::SandboxManager "SandboxManager", for example), with every other check of the logger change (see
        @ref Logger::LoggerWrapper::setLoggerOf() "LoggerWrapper::setLoggerOf()").  When the closure is called, the
        calling code must own the manager (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()"), which the
        code of every %Program of the sandbox that created it does, so that code that gets the client later (by a
        transfer to another sandbox, for example) cannot use the pass for a manager that another owner keeps.

        The closure is called with the code of the change, which it calls; while that code runs, setLogger() of this
        manager, also when it is called for the return of the manager's logger after a failed change (see
        @ref Logger::LoggerOwnerDelegation::setLoggerForDelegation() "LoggerOwnerDelegation::setLoggerForDelegation()"),
        makes no check of its caller; the other checks of the change are made.  The pass is given only to this
        manager, only on the thread that calls the closure, and only while the closure runs, also if the code raises an
        exception or the thread is cancelled; setLogger() takes it for its own call, so that the code that the call
        runs cannot use it.

        @param proof the proof that the manager was created with, if any

        @return a closure that calls the code that it is given with the pass of this manager; it raises
        \c SANDBOX-OBJECT-ACCESS-ERROR if the code that calls it is sandboxed or acts for sandboxed code and does not
        own the manager

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to take the closure
        of a connection manager that its sandbox did not create

        @since %HttpClientIo 1.16
    */
    final code<nothing(code<nothing()>)> getLoggerChangePass(*HttpClientCreatorProof proof) {
        checkStateCaller("set the logger of", proof);
        SandboxManager::checkObjectOwnedByCaller(self, "set the logger of");
        string id = get_object_unique_hash(self);
        return sub (code<nothing()> change) {
            # the code that uses the pass must own the manager
            SandboxManager::checkObjectOwnedByCaller(self, "set the logger of");
            *string prev = http_client_manager_logger_pass;
            # restored however the change ends (see HttpClientConnectionManager::setLoggerPassIntern())
            on_exit HttpClientConnectionManager::setLoggerPassIntern(prev);
            HttpClientConnectionManager::setLoggerPassIntern(id);
            change();
        };
    }

    #! Returns a closure that registers a mask as addLogMask() does, for the code that may register one now
    /** The caller is checked when the closure is returned, as addLogMask() checks it: a client that creates the
        manager for itself takes the closure when it creates the manager, so that whoever may change the client also
        registers the client's mask with the manager that the client alone holds (the code of another %Program of the
        same @ref Qore::SandboxManager "SandboxManager", for example).  When the closure is called, the calling code
        must own the manager (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()"), which the
        code of every %Program of the sandbox that created it does, so that code that gets the client later (by a
        transfer to another sandbox, for example) cannot register a mask with a manager that another owner keeps and
        that logs the requests of its copies of the client.

        The closure registers masks with this manager only, and can be called any number of times; each registration
        is removed with @ref removeLogMask().  It is given only to code that may register a mask when it asks for it,
        so it gives that code no right that it does not have; it must not be given to other code.

        @param proof the proof of the manager's owner, as for the other methods that take it; see checkStateCaller()

        @return a closure that registers a mask with the manager, as addLogMask() does, without the check of the code
        that created the manager, and returns the ID of the registration; it raises \c SANDBOX-OBJECT-ACCESS-ERROR if
        the code that calls it is sandboxed or acts for sandboxed code and does not own the manager

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox, does not own the manager, and gives no
        proof of its owner
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code asked for the closure of a
        connection manager that its sandbox did not create

        @since %HttpClientIo 1.16
    */
    final code<string(code<string(string)>)> getLogMaskAdder(*HttpClientCreatorProof proof) {
        checkStateCaller("register a log mask with", proof);
        SandboxManager::checkObjectOwnedByCaller(self, "register a log mask with");
        return string sub (code<string(string)> mask) {
            # the code that registers the mask must own the manager
            SandboxManager::checkObjectOwnedByCaller(self, "register a log mask with");
            return addLogMaskIntern(mask);
        };
    }

    #! Closes all connections; the manager closes its own, whoever's code runs (see closeAll())
    /** @param deleted @ref True if the manager is being deleted: a connection whose socket was taken over stays open
    */
    private:internal closeAllIntern(bool deleted = False) {
        # the messages are passed on at the end, so that no error of the logger ends the teardown early
        HttpClientDeferredLog::enter();
        on_exit HttpClientDeferredLog::leave();

        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            shutdown = True;
            # the requests that wait for a place of the limit of connections per host see the shutdown (qore#8933)
            releaseAllSlotWaitersLocked();
        }

        # Tear down any in-flight async happy-eyeballs races: cancel the race
        # timers (their closures retain a self-ref until cancelled, which would
        # otherwise defer this manager's destruction), close
        # the not-yet-pooled H3/H2/H1 candidates so the cancelByOwner() barrier
        # below has nothing left to leak, release their creation claims, drop their counts in in_flight and notify
        # their waiters, which see the shutdown (qore#8913).  The watch of a race completes when its notifier is
        # signaled (or when cancelByOwner() below cancels it), and its step finds the race ended; each watch is counted
        # in in_flight until its step has run, so the drain below waits for it, also for a watch submitted after
        # cancelByOwner().  The drain comes before the callback barrier: the barrier discards the callbacks of the
        # manager's owner that complete while it waits, so a watch that completed then would never get its step.
        {
            Mutex al = HttpClientDeferredLog::lock(async_race_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            foreach string race_key in (keys async_races) {
                abandonAsyncRaceLocked(race_key, <ExceptionInfo>{
                    "err": "HTTPCLIENT-SHUTDOWN",
                    "desc": "connection manager is shutting down",
                });
            }
        }

        # close the candidates of the synchronous races that go on in the background (#6429): closing a candidate
        # signals the race's notifier at once (setClosed() notifies the ready notifiers), so the watch of each race
        # completes, and its step, on a callback worker, sees the shutdown and ends the race.  The in_flight drain
        # below waits for every race to end (a step that re-submitted its watch before the shutdown was seen is
        # waited for by the drain only, not by the callback barrier), so the drain does not depend on a race's own
        # bound, which can be longer than its ceiling once an HTTP/1.1 candidate started.  The safety timers of the
        # watches are cancelled.  The candidates are closed outside the lock.
        {
            list<hash<auto>> races;
            {
                Mutex al = HttpClientDeferredLog::lock(create_mutex);
                on_exit HttpClientDeferredLog::unlock(al);
                # The creators can no longer publish a usable connection. Wake their waiters before draining
                # in-flight calls, including waiters without a deadline.
                remove creating;
                create_cond.broadcast();
                races = (map bg_races{$1}, keys bg_races) ?? ();
            }
            foreach hash<auto> race in (races) {
                if (race.safety_timer) {
                    cancelOwnTimer(race.safety_timer);
                }
                heCloseLegs(race.h3conn, race.h2conn, race.h1conn);
            }
        }

        try {
            controller.cancelByOwner(owner: owner_id);
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "closeAll: cancelByOwner error: %s", log_get_masked_exception_summary(ex));
        }

        # a test hook point: the manager's operations are cancelled, and closeAll() waits for its in-flight calls next;
        # an exception of the hook is raised to the caller of closeAll(), as one of the drain is (a cancellation of the
        # thread in the hook stays pending, and the drain raises it)
        callAsyncRaceStepHook("", "closing");

        # Drain in-flight user-thread callers before this object's Mutex members
        # are destroyed.  The @ref pool_lock_pin idiom protects only the
        # @c pool_lock RWLock; the plain Mutex members (@ref create_mutex,
        # @ref async_race_lock, @ref pin_lock) have no such lifetime guard, so a
        # caller still inside a public entry point when @c delete finishes would
        # be holding one of them, producing "LOCK-ERROR: TID N deleted Mutex
        # object while TID M was holding the lock".  cancelByOwner() above
        # rejected any blocked request Future, so callers parked in
        # stream.request() have woken and are unwinding out of the manager; a
        # retry hits the shutdown gate in getConnection() and exits terminally
        # (HTTPCLIENT-SHUTDOWN is not retryable — see isConnectionError()).  This
        # barrier waits for them all to leave before teardown continues.  See
        # @ref in_flight_drain.
        #
        # It comes before the callback barrier below: the barrier discards every callback of the manager's owner that
        # an operation completes while it waits (AsyncIoController::flushCallbacksByOwner()), and the watch of an
        # async race that a waiting caller submits after cancelByOwner() above completes on a callback, whose step
        # releases the watch's count in in_flight.  Before the barrier, the step runs; in the barrier, it would be
        # discarded, and the count never released (qore#8913).  Every call counted in in_flight has ended when the
        # barrier begins, except the calls of the calling thread (see below) and unless the drain timed out, so the
        # callbacks that it waits for or discards are no other counted call's.
        #
        # The timeout is only a safety ceiling: the drain is guaranteed to
        # complete because every blocked caller was cancelled and every retry
        # fails fast under shutdown.  If it ever fires it means a caller did not
        # observe the cancellation — logged rather than hung on.
        #
        # A drain that a cancellation or an interruption of the calling thread ends raises it to the caller of
        # closeAll() before the barrier and before the pool is closed: the manager is shut down, and nothing that the
        # drain waits for is lost, so a later closeAll() or the destructor, which runs closeAllIntern() again, drains,
        # waits in the barrier and closes the pool then.  The destructor completes its own interrupted teardown in this
        # way at once, with the cancellation of the thread deferred (see destructor()).
        #
        # The calls of the manager that the calling thread is inside of (user code that a call runs in its own thread,
        # the first-connection callback or an appender of the manager's logger for example, that closes or deletes the
        # manager), and the step of a race that the calling callback worker takes (HttpClientInFlightCalls::adopt()),
        # cannot end while it waits here; the logger is called with no lock of the manager held (HttpClientDeferredLog),
        # so the teardown takes its locks as in any other thread (qore#8913).  The drain waits
        # only for the others.  They stay counted, so that a closeAll() or the destructor in another thread goes on
        # waiting for them; a call in which the manager is deleted ends its count on its own local reference to the
        # counter (qore#8913).  Two threads that each close the manager in a call of their own wait for each other's
        # call until the ceiling.
        #
        # The ceiling is positive whatever the connect timeout is (a connect timeout of zero or less waits without a
        # limit), so that the drain of the destructor's deferred retry, which the time limit of a sandbox cannot end,
        # is bounded (qore#8913).
        #
        # When this module's Program is deleted, at the end of the process, the controller cancels the Program's
        # operations and releases them without calling their onComplete(), and the release of one of them can delete the
        # manager here.  The steps of the watches of the races never run then, and the drain does not wait for them
        # (qore#9091); the races were ended above.  The same holds from the time that the Programs of all modules are
        # closed to other threads, before the first module's data is deleted: a watch that completes by itself then has
        # no step, as its callback worker cannot enter this module's Program, and the manager can be deleted with the
        # data of the module that holds it, before this module's Program is deleted.
        #
        # The steps of the watches need a callback worker.  A callback worker that closes the manager therefore does not
        # wait for a step that has not begun: if it is the only worker, or if all workers close managers, the step
        # cannot run before the wait ends.  The step has nothing left to do, as the races were ended above.  A step that
        # has begun on another worker is waited for until its work is done; it waits for nothing itself.
        # A thread of the controller's task pool does not wait for a step that has not begun either: the end of the
        # process does not wait for its task before it closes the Programs of the modules, so the step may never run.
        #
        # A request that waits for the candidates of its race, or for the poll operation of a request with a limit of its
        # own, is woken by a callback worker as well, so its wait is ended here; it leaves the manager then.
        bool on_worker = AsyncIoController::onCallbackWorker();
        if (on_worker || AsyncIoController::onTaskWorker() || AsyncIoController::callbacksDiscarded()) {
            dropRaceWatches();
            race_waits.endAll();
        }
        int drain_timeout_ms = (opts.connect_timeout > 0 ? opts.connect_timeout : 0) + 5000;
        callAsyncRaceStepHook("", "draining");
        # both waits share the limit; at least 1 ms is left for the second one, as zero means no limit
        int drain_deadline = clock_get_monotonic_us() + drain_timeout_ms * 1000;
        if (in_flight.waitForOthers(drain_timeout_ms) || (!on_worker
                && step_messages.waitForOthers(max(1, ceilMs(drain_deadline - clock_get_monotonic_us()))))) {
            log(LoggerLevel::WARN, "closeAll: timed out after %d ms waiting for %d "
                "in-flight caller(s) to drain; proceeding with teardown",
                drain_timeout_ms, in_flight.getCount() + step_messages.getCount());
        }

        # Barrier: wait for every dispatcher worker running a callback tagged
        # with this manager's owner id to exit before returning.
        # handleConnectionResult() — invoked from those callbacks — acquires
        # pool_lock on a worker; without this barrier, a worker triggered by
        # an in-flight stream error (e.g. H1 mid-stream cancel from a
        # stream.cancel() above this destructor) can still be inside the
        # write lock when the destructor destroys it, producing
        # "LOCK-ERROR: TID N deleted RWLock while TID M was holding the lock".
        # Per-owner (not global) so a manager destructor doesn't block on
        # unrelated long-running callbacks on the shared controller.
        controller.flushCallbacksByOwner(owner: owner_id);

        # Copy the pool and release the lock before closing connections
        hash<string, list<HttpClientConnection>> pool_copy;
        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            if (pool) {
                pool_copy = pool;
                remove pool;
            }
        }
        list<HttpClientConnection> to_close = ();
        foreach string key in (keys pool_copy) {
            to_close += pool_copy{key};
        }
        if (deleted) {
            # the release of the manager leaves a connection whose socket was taken over to the code that took it
            to_close = select to_close, !$1.isTakenOver();
        }
        closeRecorded(to_close, "the connections of the manager were closed");

        # Final callback barrier: conn.close() above synchronously cancels
        # the in-flight poll ops, which queue terminal onComplete callbacks
        # on the AsyncIoController.  Call flushCallbacksByOwner again so
        # those callbacks finish before our destructor returns.  The
        # underlying per-owner accounting counts callbacks at enqueue
        # time (not pop time), so this call waits for every callback
        # queued by the cancellations above, not just those already
        # picked up by a worker.
        controller.flushCallbacksByOwner(owner: owner_id);
        # the teardown is complete here: an exception of a test hook at this point is raised from a complete teardown
        # (the destructor then runs the teardown again)
        callAsyncRaceStepHook("", "closed");
    }

    #! Ends the watches of races whose step has not begun, with the races that go on in the background (qore#9091)
    /** Called by closeAllIntern() when it has closed the candidates of the races.  A request whose time ran out can hand
        its race over to the background after that; as the dropped step would have done, the candidates of the races are
        closed here too
    */
    private:internal dropRaceWatches() {
        # the watches that are dropped have no step, which would remove their races; see heEndBackgroundRace()
        *hash<string, bool> dropped = in_flight.dropWatches();
        if (!dropped) {
            return;
        }
        list<hash<auto>> races = ();
        {
            Mutex al = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(al);
            foreach string claim in (keys bg_races) {
                if (bg_races{claim}.watch && dropped{bg_races{claim}.watch}) {
                    races += remove bg_races{claim};
                }
            }
        }
        # outside the lock, as in closeAllIntern(); closing a closed candidate does nothing
        foreach hash<auto> race in (races) {
            if (race.safety_timer) {
                cancelOwnTimer(race.safety_timer);
            }
            heCloseLegs(race.h3conn, race.h2conn, race.h1conn);
        }
    }

    #! Returns the description of a timeout of a request that retried a connection error before it
    /** The timeout of the request ended the attempt that followed: the error of the earlier attempt, which the
        timeout's description does not give, names the cause (qore#6849)

        @param desc the description of the timeout
        @param retried_error the error of the attempt before the one that the timeout ended

        @return the description of the timeout with the error of the earlier attempt, as the requests of the
        connection manager give it: <tt>"<desc>; the attempt before failed with <err>: <desc>"</tt>

        @since HttpClientIo 1.0 (public for callers that retry connections themselves, qore#6850)
    */
    static string getRetriedTimeoutDesc(string desc, hash<ExceptionInfo> retried_error) {
        return sprintf("%s; the attempt before failed with %s: %s", desc, retried_error.err, retried_error.desc);
    }

    #! Strips any chained "; the attempt before failed with ..." suffix to compare the head attempt's own description
    private static string stripAttemptChain(string desc) {
        int i = desc.find("; the attempt before failed with ");
        return i >= 0 ? desc.substr(0, i) : desc;
    }

    #! Returns an error of an attempt with the error of the attempt that was retried before it
    /** The error of the attempt that was retried names the cause that the request was sent again for: the
        description of \a ex gets <tt>"; the attempt before failed with <err>: <desc>"</tt>
        (getRetriedTimeoutDesc()), and its argument \c last_attempt_error (getRetriedTimeoutArg()).  An error that
        names an earlier attempt already (for example a timeout of a connection whose own attempts were retried)
        keeps it: the error of the retried attempt is given to the earliest attempt that it names, so that the
        \c last_attempt_error keys lead from the last attempt to the first one

        @param ex the error of the attempt
        @param retried_error the error of the attempt that was retried before it, if any

        @return \a ex with the error of the retried attempt, or \a ex as it is if no attempt was retried

        @since HttpClientIo 1.1 (qore#9114)
    */
    static hash<ExceptionInfo> withRetriedError(hash<ExceptionInfo> ex, *hash<ExceptionInfo> retried_error) {
        if (!retried_error) {
            return ex;
        }
        # Do not nest identical consecutive errors of repeated attempts; keep distinct earlier attempts (qore#9656)
        string ex_base = stripAttemptChain(ex.desc);
        while (retried_error && ex.err == retried_error.err
                && ex_base == stripAttemptChain(retried_error.desc)) {
            if (retried_error.arg.typeCode() == NT_HASH
                    && retried_error.arg.last_attempt_error.typeCode() == NT_HASH) {
                hash<auto> earlier = retried_error.arg.last_attempt_error;
                retried_error = <ExceptionInfo>{
                    "err": earlier.err,
                    "desc": earlier.desc,
                    "arg": earlier.arg,
                };
            } else {
                return ex;
            }
        }
        hash<ExceptionInfo> rv = ex;
        rv.desc = getRetriedTimeoutDesc(ex.desc, retried_error);
        rv.arg = addRetriedError(ex.arg, retried_error);
        return rv;
    }

    #! Returns an error of an HTTP/3 connection with the error of the TCP connection that had failed before it
    /** In a happy-eyeballs race that HTTP/3 won, the error of an HTTP/2 connection that had failed is not reported.
        When the HTTP/3 connection then ends before it served a request, this error is the reason that no other
        protocol was used, so the error of the request names it: the description of \a ex gets
        <tt>"; the TCP connection of its protocol race had failed with <err>: <desc>"</tt>, and its argument
        \c failed_leg_error with the keys \c err, \c desc and \c arg.

        @param ex the error of the HTTP/3 connection, or of the request on it
        @param leg_error the error of the TCP connection, if any; see
        @ref HttpClientConnection::getFailedLegError()

        @return \a ex with the error of the TCP connection, or \a ex as it is without one

        @since HttpClientIo 1.28 (qore#9096)
    */
    static hash<ExceptionInfo> withFailedLegError(hash<ExceptionInfo> ex, *hash<auto> leg_error) {
        if (!leg_error.err) {
            return ex;
        }
        hash<ExceptionInfo> rv = ex;
        rv.desc = sprintf("%s; the TCP connection of its protocol race had failed with %s: %s", ex.desc, leg_error.err,
            leg_error.desc ?? "unknown");
        # an argument that is not a hash is the caller's to interpret, and stays as it is
        if (!exists ex.arg || ex.arg.typeCode() == NT_HASH) {
            # a copy that takes any key (the argument can be a typed hash)
            hash<auto> arg = {};
            if (exists ex.arg) {
                arg += ex.arg;
            }
            arg.failed_leg_error = leg_error{"err", "desc", "arg"};
            rv.arg = arg;
        }
        return rv;
    }

    #! Returns the error of a connection's poll operation as withFailedLegError() does
    /** @param conn_error the error hash of the poll operation of the connection that failed, if any
        @param leg_error the error of the TCP connection, if any

        @return \a conn_error with the error of the TCP connection in its description and argument

        @since HttpClientIo 1.28 (qore#9096)
    */
    static *hash<auto> addFailedLegError(*hash<auto> conn_error, *hash<auto> leg_error) {
        if (!conn_error.err || !leg_error.err) {
            return conn_error;
        }
        hash<ExceptionInfo> full = withFailedLegError(<ExceptionInfo>{
            "err": conn_error.err,
            "desc": conn_error.desc ?? "unknown",
            "arg": conn_error.arg,
        }, leg_error);
        # a copy that takes any key (the error can be a typed hash)
        hash<auto> rv = {} + conn_error;
        rv.desc = full.desc;
        rv.arg = full.arg;
        return rv;
    }

    #! Internal: returns the error of a request with what its connection knows, if the connection never served one
    /** The error is given as withFailedLegError() does.  The server's refusal of the client's certificate is
        \c HTTPCLIENT-CONNECT-ERROR with the error of the connection as its argument, as when it arrives before the
        connection is ready: with TLS 1.3 and QUIC it can arrive at any time after the client's handshake, also when
        the request is sent already (qore#9096)
    */
    private static hash<ExceptionInfo> withStreamConnectionError(HttpClientStreamHandle stream,
            hash<ExceptionInfo> ex) {
        HttpClientConnection conn = HttpClientIoSocketAccess::connectionOf(stream);
        if (stream.wasConnectionServed()
                || (conn.getConnectionState() == HttpClientConnectionState::Ready
                    && !conn.getPollOperation().hasError()
                    && !http_is_client_certificate_refusal(ex))) {
            return ex;
        }
        hash<ExceptionInfo> rv = ex;
        if (ex.err != "HTTPCLIENT-CONNECT-ERROR" && ex.err != "HTTPCLIENT-TIMEOUT"
                && (http_is_client_certificate_refusal(ex) || isConnectionErrorStatic(ex.err))) {
            *hash<auto> refusal = http_is_client_certificate_refusal(ex)
                ? ex{"err", "desc", "arg"}
                : conn.getPollOperation().getError();
            if (http_is_client_certificate_refusal(refusal)) {
                rv.err = "HTTPCLIENT-CONNECT-ERROR";
                rv.desc = sprintf("connection closed: %s: %s", refusal.err, refusal.desc ?? "unknown");
                # a copy that takes any key (the error can be a typed hash)
                hash<auto> arg = {} + refusal;
                if (ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("request_sent")) {
                    arg.request_sent = ex.arg.request_sent;
                }
                rv.arg = arg;
            }
        }
        return withFailedLegError(rv, conn.getFailedLegError());
    }

    #! Returns the argument of an error with the error of a retried attempt at the end of its chain of attempts
    /** @param arg the argument of the error
        @param retried_error the error of the attempt that was retried before the earliest attempt that \a arg names

        @return \a arg with the error of the retried attempt as the \c last_attempt_error of the earliest attempt
        that it names (qore#9114)
    */
    private static hash<auto> addRetriedError(auto arg, hash<ExceptionInfo> retried_error) {
        if (arg.typeCode() == NT_HASH && arg.last_attempt_error.typeCode() == NT_HASH) {
            # a copy that takes any key (the argument can be a typed hash)
            hash<auto> rv = {} + arg;
            hash<auto> earlier = arg.last_attempt_error;
            rv.last_attempt_error = {
                "err": earlier.err,
                "desc": earlier.desc,
                "arg": addRetriedError(earlier.arg, retried_error),
            };
            return rv;
        }
        return getRetriedTimeoutArg(arg, retried_error);
    }

%ifdef QoreDebug
    #! @cond nodoc
    #! Sets the test hook that the request loops call when an attempt fails; a debug build of the library only
    /** For tests: the hook is process-wide (it is called for the requests of every manager in the process), so only
        trusted code with process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the error of the attempt and the deadline of the request (on the monotonic
        clock, in microseconds; none if it has none) in the thread of the request, before the time of the request is
        checked, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it; code that a sandbox governs
        registers only values that record no sandbox provenance and run no code of a sandboxed Program (create them in
        Qore::SandboxManager::callDetached())
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetAttemptFailedHook(*code<nothing(hash<ExceptionInfo>, *int)> hook) [dom=PROCESS_CONTROL] {
        # the method's functional domain refuses a caller restricted from process control; restricted Programs load
        # this module, so it does not call Program::getCallerCapabilityMask(), which is of that domain itself
        SandboxManager::checkProcessWideRegistrationOf("set the attempt-failed hook of HTTP client connection "
            "managers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the attempt-failed hook of HTTP client connection managers from a "
                "context with restricted process control";
        }
        dbg_attempt_failed_hook = hook;
    }

    #! Sets the test hook called at the entry of acquireStreamUntil(); a debug build of the library only (qore#8309)
    /** For tests: the hook is process-wide (called for every manager in the process), so only trusted code with
        process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the target URL and the acquisition deadline (on the monotonic clock, in
        microseconds; none if none) in the calling thread before the deadline is checked, or @ref nothing to remove it

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetBeforeAcquireHook(*code<nothing(string, *int)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the before-acquire hook of HTTP client connection "
            "managers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the before-acquire hook of HTTP client connection managers from a "
                "context with restricted process control";
        }
        dbg_before_acquire_hook = hook;
    }

    #! Sets the test hook called after claimCreationLocked() claims creating{key}; debug build only (qore#8309)
    /** The hook is also called by a request that creates an HTTP/1.1 connection, which takes no claim, after its scan
        of the pool found no connection and before the checkout (qore#8933)
    */
    static dbgSetCreationClaimedHook(*code<nothing(string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the creation-claimed hook of HTTP client connection "
            "managers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the creation-claimed hook of HTTP client connection managers from "
                "a context with restricted process control";
        }
        dbg_creation_claimed_hook = hook;
    }

    #! Sets the test hook called in the creation of an HTTP/1.1 connection by a request; a debug build of the library
    #! only (qore#8933)
    /** For tests: the hook is process-wide (called for every manager in the process), so only trusted code with
        process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the pool key and the point in the thread of the request, with none of the
        manager's locks held, or @ref nothing to remove it: \c "create" (the request holds its place of the limit of
        connections per host, if the manager has one, and is about to create its connection; an exception of the
        hook ends the creation with that error, as an error of the creation of the connection does), \c "wait"
        (the request is queued for a place of the limit held by the creations in progress, and is about to wait for
        it; an exception of the hook ends the request with that error, and the request leaves the queue) and
        \c "timed-out" (the bound of the request's wait for a place ran out, and the request is still in the queue,
        where a creation that ends can still give it a place until it leaves the queue under the lock of the pool; an
        exception of the hook ends the request with that error, and the request leaves the queue)

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetSingleCreationHook(*code<nothing(string, string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the single-creation hook of HTTP client connection "
            "managers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the single-creation hook of HTTP client connection managers from a "
                "context with restricted process control";
        }
        dbg_single_creation_hook = hook;
    }

    #! Sets the bound of the wait of a request for a place of the limit of connections per host; a debug build of
    #! the library only (qore#8933)
    /** For tests: the bound is process-wide (it applies to every manager in the process), so only trusted code with
        process control can set it, and the method exists only in a debug build of the library

        @param ms the bound in milliseconds, in place of the one that the connect timeout gives (the connect timeout
        and @ref AsyncQueueSafetyGraceMs), or @ref nothing for that one; the deadline of a request still bounds its
        wait

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetSingleSlotWaitMs(*int ms) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the bound of the wait for a place of the limit of "
            "connections per host of HTTP client connection managers", ms);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the single-slot wait bound of HTTP client connection managers from "
                "a context with restricted process control";
        }
        dbg_single_slot_wait_ms = ms;
    }

    #! Sets the test hook called in a step of an async happy-eyeballs race; a debug build of the library only
    #! (qore#8891)
    /** For tests: the hook is process-wide (called for every manager in the process), so only trusted code with
        process control can set it, and the method exists only in a debug build of the library

        @param hook the hook, called with the pool key and the point of the step in the thread of the step, with the
        lock of the async races held, or @ref nothing to remove it: \c "claim" (startAsyncHE(): the race and its HTTP/3
        candidate are registered, before the lock of the creation claims), \c "single" (startSingleConnectionAsync():
        the connection is created, before the lock of the pool), \c "handed" (startSingleConnectionAsync(): the
        connection that the caller gets is chosen, and the new connection is pooled or closed, before the caller's
        notifier is made; qore#8964), \c "step" (the start of a step that the manager takes,
        on a callback worker of its I/O controller, see heStepAsyncRace(); qore#8913), \c "commit" (before the winner
        is committed), \c "finish" (before the winner is pooled), \c "pooled" (the winner is pooled, with the lock of
        the pool held); the first step of a race runs in the thread of the caller that starts it, the others on a
        callback worker; a cancellation of the thread in the hook stays pending, while any other exception fails the
        step there (at \c "ended" and \c "stepped" the step's work is done, or there was none: the exception only
        goes to the callback worker of the I/O controller, and a cancellation stays pending into it).  These points
        are called without the lock of the async races: \c "scanned" (acquireConnectionAsync(): the pool was scanned
        and no connection could be given, before the lock of the async races; qore#8896), \c "watch"
        (heWatchAsyncRaceIntern(): a watch of the race is
        counted in the in-flight calls and not yet submitted to the I/O controller),
        \c "ended" (the step of a watch that finds the race ended, before it releases the watch's count in the
        in-flight calls), \c "stepped" (the step of a watch has run, and armed the next watch if the race goes
        on, before it releases the watch's count in the in-flight calls), \c "closing" (closeAll(), with an empty
        key: the manager's operations are cancelled, before it waits for its in-flight calls and its callbacks),
        \c "draining" (closeAll(), with an empty key, just before its drain waits for the in-flight calls of other
        threads) and \c "closed" (closeAll(), with an empty key: the teardown is complete, after its last callback
        barrier)

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetAsyncRaceStepHook(*code<nothing(string, string)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the async race step hook of HTTP client connection "
            "managers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the async race step hook of HTTP client connection managers from a "
                "context with restricted process control";
        }
        dbg_async_race_step_hook = hook;
    }

    #! Sets the test hook called when the close of a connection is recorded; a debug build of the library only
    /** For tests: the hook is process-wide (called for every manager in the process), so only trusted code with
        process control can set it, and the method exists only in a debug build of the library

        A connection's own message about its close comes only after the close, which waits for the connection's I/O
        thread: a test that holds that thread releases it in this hook.

        @param hook the hook, called by closeRecorded() with the entry of the close (see @ref getStats()) in the thread
        that closes the connection, with cancellation deferred, after the close is recorded and before the connection
        is closed, or @ref nothing to remove it; an exception that it raises is ignored, as nothing may be logged
        before the close

        @note The caller of closeRecorded() can hold a lock of the manager, so the hook must not call the manager

        @throw SANDBOX-REGISTRATION-ERROR the caller is restricted code or acts for it
        @throw PERMISSION-DENIED the caller is restricted from process control by a sandbox; a caller restricted with
        @ref Qore::PO_NO_PROCESS_CONTROL cannot call the method (its functional domain)
    */
    static dbgSetCloseRecordedHook(*code<nothing(hash<auto>)> hook) [dom=PROCESS_CONTROL] {
        SandboxManager::checkProcessWideRegistrationOf("set the close-recorded hook of HTTP client connection "
            "managers", hook);
        if (SandboxManager::isCallerRestricted(DOM_PROCESS_CONTROL)) {
            throw "PERMISSION-DENIED", "cannot set the close-recorded hook of HTTP client connection managers from a "
                "context with restricted process control";
        }
        dbg_close_recorded_hook = hook;
    }
    #! @endcond
%endif

    #! Returns @ref True if the error of an attempt would be retried if the request had time left (qore#7475)
    /** The same rules as the retries of the request loops: a connection error, or an error of a request that was not
        sent on a pooled connection, while retries are left and the request can be retried; an HTTP/3 close error only
        once; with \a capacity, also a connection at capacity (submitRequestAsync(), request()); with \a refused, also
        a request that the server refused without processing it (request(), see resendRequest()); \a recycled_count
        is the number of resends of the request that were not counted (see isUncountedResend())

        A timeout (\c HTTPCLIENT-TIMEOUT) is never such an error: the loops handle it themselves.
    */
    private bool wouldRetryAttempt(string method, *HttpClientStreamHandle stream, hash<ExceptionInfo> ex,
            int retries, int max_retries, bool h3_close_retried, bool capacity = False, bool refused = False,
            int recycled_count = 0, bool alpn_fallback_done = False) {
        if (ex.err == "HTTPCLIENT-TIMEOUT") {
            return False;
        }
        if (!alpn_fallback_done && opts.protocol == "auto" && isDefinitiveH2AlpnRefusalException(ex)
                && !(stream && stream.wasConnectionReady())) {
            return True;
        }
        if (max_retries <= 0) {
            return False;
        }
        # a recycled pooled connection does not use up the retries, up to MaxRecycledResends times (qore#9143)
        bool recycled = isUncountedResend(stream, ex, recycled_count);
        if (!recycled && retries >= max_retries) {
            return False;
        }
        if (refused && isRefusedRequestErrorStatic(ex.err)) {
            return True;
        }
        if (isHttp3ConnectionCloseError(ex.err)) {
            return (recycled || !h3_close_retried) && canRetryRequest(method, stream, ex);
        }
        return (isConnectionError(ex.err) || isUnsentOnPooledConnection(ex, stream)
            || (capacity && isCapacityError(ex.err))) && canRetryRequest(method, stream, ex);
    }

    #! Raises the timeout of a request whose time ran out when an attempt failed with an error that is retried
    /** See throwAttemptTimeout(); the description is that of the wait for the stream's connection if the attempt's
        connection was not ready (see HttpClientStreamHandle::getConnectWaitTimeout()), that of the acquisition of a
        connection if the attempt acquired none, and that of a request that its time ended otherwise (qore#7475)

        @param url the URL of the request
        @param stream the stream of the attempt, if it acquired one
        @param waited_ms the time of the request, in milliseconds
        @param ex the error of the attempt

        @throw HTTPCLIENT-TIMEOUT always
    */
    private throwExpiredAttemptTimeout(string url, *HttpClientStreamHandle stream, int waited_ms,
            hash<ExceptionInfo> ex) {
        if (stream && !stream.isSubmitted() && (isConnectionError(ex.err) || isHttp3ConnectionCloseError(ex.err))) {
            hash<auto> to = stream.getConnectWaitTimeout(waited_ms);
            throwAttemptTimeout(to.desc, to.arg, ex);
        }
        string key = getPoolKey(parseRequestUrl(url));
        if (!stream) {
            throwAttemptTimeout(sprintf("no connection to %s was acquired within the request's time: the time ran out "
                "when an attempt failed", http_client_msg_key(key)), NOTHING, ex);
        }
        # an attempt that sent the request (a refused request, a failed read of an idempotent one) is ended by the time
        # as well
        throwAttemptTimeout(sprintf("the request to %s was ended by its time: the time ran out when an attempt "
            "failed", http_client_msg_key(key)), NOTHING, ex);
    }

    #! Calls the test hook of the failed attempts, if any (a debug build of the library only; qore#7475)
    /** An exception of the hook is logged; it does not replace the error of the attempt
    */
    private callAttemptFailedHook(hash<ExceptionInfo> ex, *int request_deadline) {
        try {
            dbg_attempt_failed_hook(ex, request_deadline);
        } catch (hash<ExceptionInfo> hex) {
            log(LoggerLevel::ERROR, "the attempt-failed test hook raised an exception: %s",
                log_get_masked_exception_string(hex));
        }
    }

    #! Calls the test hook at the entry of acquireStreamUntil(), if any (a debug build of the library only; qore#8309)
    private callBeforeAcquireHook(string url, *int deadline) {
        try {
            dbg_before_acquire_hook(url, deadline);
        } catch (hash<ExceptionInfo> hex) {
            log(LoggerLevel::ERROR, "the before-acquire test hook raised an exception: %s",
                log_get_masked_exception_string(hex));
        }
    }

    #! Calls the creation-claimed test hook, if any (a debug build of the library only; qore#8309)
    private callCreationClaimedHook(string key) {
        try {
            dbg_creation_claimed_hook(key);
        } catch (hash<ExceptionInfo> hex) {
            log(LoggerLevel::ERROR, "the creation-claimed test hook raised an exception: %s",
                log_get_masked_exception_string(hex));
        }
    }

    #! Calls the async race step test hook, if any (a debug build of the library only; qore#8891)
    /** A cancellation of the thread in the hook stays pending and is raised by the next cancellation point of the
        step, as one delivered there would be; any other exception of the hook fails the step at the point (at
        \c "ended" and \c "stepped" the step's work is done, or there was none: the exception only goes to the
        callback worker, and a cancellation, which no later cancellation point of the step raises, stays pending
        into it)
    */
    private callAsyncRaceStepHook(string key, string point) {
        if (!Option::HAVE_LIBRARY_DEBUGGING || !dbg_async_race_step_hook) {
            return;
        }
        try {
            dbg_async_race_step_hook(key, point);
        } catch (hash<ExceptionInfo> hex) {
            if (hex.err != "THREAD-CANCELLED") {
                rethrow;
            }
        }
    }

    #! Raises the timeout of a request whose time ran out when an attempt failed with an error that is retried
    /** An attempt that fails with a connection error when the time of the request has run out, or as it runs out
        (the attempt's connect timeout and the request's deadline can end the wait for the connection at the same
        time), is not retried: the time of the request ended the request, which raises \c HTTPCLIENT-TIMEOUT with the
        error of that attempt, as a timeout that ends the attempt after a retried one does, whichever of the two
        times the attempt saw first (qore#7475)

        @param desc the description of the timeout
        @param arg the argument of the timeout
        @param attempt_error the error of the attempt

        @throw HTTPCLIENT-TIMEOUT always; the description ends with the error of the attempt (see
        getRetriedTimeoutDesc()), and the argument has \c last_attempt_error (see getRetriedTimeoutArg())

        @since HttpClientIo 1.0 (public for callers that retry connections themselves)
    */
    static throwAttemptTimeout(string desc, auto arg, hash<ExceptionInfo> attempt_error) {
        throw "HTTPCLIENT-TIMEOUT", getRetriedTimeoutDesc(desc, attempt_error),
            getRetriedTimeoutArg(arg, attempt_error);
    }

    #! Returns the argument of a timeout of a request that retried a connection error before it
    /** The argument of the timeout (a hash, or \c original_arg with any other value) with \c last_attempt_error:
        the \c err, \c desc and \c arg of the error of the earlier attempt (qore#6849)

        @param arg the argument of the timeout
        @param retried_error the error of the attempt before the one that the timeout ended

        @return the argument of the timeout with \c last_attempt_error, as the requests of the connection manager give
        it

        @since HttpClientIo 1.0 (public for callers that retry connections themselves, qore#6850)
    */
    static hash<auto> getRetriedTimeoutArg(auto arg, hash<ExceptionInfo> retried_error) {
        # a copy that takes any key (the argument can be a typed hash); an argument that is not a hash is kept
        hash<auto> rv = {};
        if (arg.typeCode() == NT_HASH) {
            rv += arg;
        } else if (exists arg) {
            rv.original_arg = arg;
        }
        rv.last_attempt_error = {
            "err": retried_error.err,
            "desc": retried_error.desc,
            "arg": retried_error.arg,
        };
        return rv;
    }

    #! Removes idle connections older than the idle timeout
    /** @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7828)
    */
    cleanupIdleConnections() {
        checkStateCaller();
        cleanupIdleConnectionsIntern();
    }

    #! Closes the connections that are not in use, without shutting the manager down
    /** Unlike @ref closeAll(), which shuts the manager down for good, the manager can be used afterwards: the next
        requests open new connections.  A connection that is leased or that has requests in progress is not closed;
        it is closed when it is idle, by @ref cleanupIdleConnections() or by the next call of this method.

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager

        @since %HttpClientIo 1.0 (qore#8723)
    */
    closeIdleConnections() {
        checkStateCaller("close the connections of");
        cleanupIdleConnectionsIntern(True);
    }

    #! Removes idle connections older than the idle timeout, or all idle connections with @a all; the manager does
    #! so for its own, whoever's code runs
    private:internal cleanupIdleConnectionsIntern(bool all = False) {
        # monotonic, not wall clock — see isConnectionAlive() for why
        int now_mono_us = clock_get_monotonic_us();
        int idle_limit_us = opts.idle_timeout * 1000;

        list<HttpClientConnection> to_close = ();
        # what was taken out of the pool belongs to nobody: it is closed however the block below is left
        on_exit closeRecorded(to_close, all
            ? "the idle connections of the manager were closed"
            : "it was idle for longer than the idle timeout");
        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            foreach string key in (keys pool) {
                list<HttpClientConnection> conns = pool{key};
                list<HttpClientConnection> keep = ();

                foreach HttpClientConnection conn in (conns) {
                    if (conn.isClosed()) {
                        log(LoggerLevel::DEBUG, "removing closed connection to %s", http_client_msg_key(key));
                        continue;
                    }
                    # a leased connection is its session's, and a reserved one its request's: neither is closed
                    # for its idle time here; the write lock excludes new reservations (#6194)
                    if (!conn.isLeased() && conn.getOutstandingStreamCount() == 0
                            && (all || (now_mono_us - conn.getLastActivityMonotonicUs()) > idle_limit_us)) {
                        log(LoggerLevel::DEBUG, "closing idle connection to %s", http_client_msg_key(key));
                        push to_close, conn;
                        continue;
                    }
                    push keep, conn;
                }

                if (keep.size() > 0) {
                    pool{key} = keep;
                } else {
                    remove pool{key};
                }
            }
        }
    }

    #! Migrates all ready HTTP/3 connections to new network paths
    /** Call this when the local network changes (for example, a new interface or address): each ready HTTP/3
        connection is migrated with @ref Http3ClientConnection::migrate(), one after the other, each waiting up to
        \a migration_timeout for the migration to start.  A connection that cannot be migrated is drained: the requests
        in progress on it finish, and new requests get a new connection.  Connections of other protocols are not
        changed.

        @par Example:
        @code{.py}
int migrated = mgr.migrateAll(5s);
printf("%d connection(s) migrated\n", migrated);
        @endcode

        @param migration_timeout the maximum time that each migration waits to start, including the wait for a
        spare connection ID (see @ref Http3ClientConnection::migrate()); if no value is given, each connection's
        connect timeout is used; a value <= 0 means no timeout

        @return the number of connections migrated

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7828)
        @throw SOCKET-SYNC-ON-IO-THREAD-ERROR called on an async I/O thread, which drives the connections and so could
        never see the result of a migration
        @throw THREAD-CANCELLED the thread was cancelled; the connections not migrated yet are not changed
        @throw PROGRAM-INTERRUPTED the program was interrupted; the connections not migrated yet are not changed
    */
    int migrateAll(*timeout migration_timeout) {
        checkStateCaller();
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        list<hash<auto>> to_migrate = ();
        {
            RWLock al = HttpClientDeferredLog::readLock(pool_lock);
            on_exit HttpClientDeferredLog::readUnlock(al);
            foreach string key in (keys pool) {
                foreach HttpClientConnection conn in (pool{key}) {
                    if (conn.isReady()) {
                        push to_migrate, {"key": key, "conn": conn};
                    }
                }
            }
        }

        int migrated = 0;
        foreach hash<auto> item in (to_migrate) {
            try {
                if (item.conn.migrate(migration_timeout)) {
                    ++migrated;
                    log(LoggerLevel::DEBUG, "migrated connection %d to %s",
                        item.conn.getConnectionId(), http_client_msg_key(item.key));
                }
            } catch (hash<ExceptionInfo> ex) {
                # errors of the caller, not of the connection, end the call: the other connections are not drained
                if (MigrateAllCallerErrors{ex.err}) {
                    rethrow;
                }
                log(LoggerLevel::ERROR, "migration failed for connection %d to %s: %s",
                    item.conn.getConnectionId(), http_client_msg_key(item.key), log_get_masked_exception_summary(ex));
                # a connection that cannot be migrated is drained, so new requests get a new connection
                try {
                    item.conn.setDraining();
                } catch () {
                }
            }
        }

        log(LoggerLevel::DEBUG, "migrateAll: %d/%d connections migrated", migrated, to_migrate.size());
        return migrated;
    }

    #! Returns @ref True if the parsed URL names a UNIX domain socket
    /** A \c socket= host (e.g. <tt>http://socket=%2Ftmp%2Fapp.sock</tt>) is decoded by
        @ref Qore::parse_url() "parse_url()" to the socket path and has no port; this is also how
        @ref Qore::HTTPClient "HTTPClient" identifies a UNIX domain socket target.

        @param url_info the parsed URL

        @return @ref True if \a url_info names a UNIX domain socket
    */
    static bool isUnixSocketTarget(hash<auto> url_info) {
        return !url_info.port && url_info.host =~ /^\//;
    }

    #! Returns the scheme that a request to the parsed URL is made with
    /** A URL without a scheme is requested over \c https, except a UNIX domain socket target (see
        isUnixSocketTarget()), which is requested over \c http; this is the scheme that the request methods of the
        manager use, so that code that gives a client of a URL its TLS options can tell whether the connection uses
        TLS

        @param url_info the parsed URL (see @ref Qore::parse_url() "parse_url()")

        @return the scheme of the URL, or the scheme that a request to a URL without one is made with

        @since %HttpClientIo 1.0 (qore#9007)
    */
    static string getRequestScheme(hash<auto> url_info) {
        if (url_info.protocol) {
            return url_info.protocol;
        }
        return isUnixSocketTarget(url_info) ? "http" : "https";
    }

    #! Returns the \c proxy option of a client, if it is set
    /** For code that makes a request of its own with the options of a client before the client is created

        @param opts the options of the client

        @return the URL of the proxy, or @ref nothing if there is none or it is empty

        @throw HTTPCLIENT-OPTION-ERROR the \c proxy option is not a string

        @since %HttpClientIo 1.53
    */
    static *string getProxyOption(*hash<auto> opts) {
        if (!exists opts.proxy) {
            return NOTHING;
        }
        if (opts.proxy.typeCode() != NT_STRING) {
            throw "HTTPCLIENT-OPTION-ERROR", sprintf("option 'proxy' must be a string; got type %y",
                opts.proxy.type());
        }
        return opts.proxy.val() ? opts.proxy : NOTHING;
    }

    #! Parses the URL of an HTTP proxy as the \c proxy_url option of a connection manager
    /** For code that has to know where the connections of a manager with this proxy go before it creates one, for
        example to check the access of a caller

        @param proxy_url the URL of the proxy; one without a scheme is reached with plain HTTP

        @return a hash with the following keys:
        - \c host (\c string): the host of the proxy
        - \c port (\c int): the port of the proxy; if the URL has none, 443 for an \c https URL and 80 otherwise
        - \c protocol (\c string): \c "http" or \c "https"
        - \c ssl (\c bool): @ref True "True" if the proxy is reached with TLS
        - \c username (\c *string): the user name in the URL as it is written, percent-encoded
        - \c password (\c *string): the password in the URL as it is written, percent-encoded

        @throw HTTPCLIENT-OPTION-ERROR the URL cannot be parsed, has no host or another scheme than \c http or \c https;
        the URL is not shown in the error, as it can have credentials

        @since %HttpClientIo 1.53
    */
    static hash<auto> parseProxyUrl(string proxy_url) {
        hash<auto> purl;
        try {
            purl = parse_url(proxy_url);
        } catch (hash<ExceptionInfo> ex) {
            # the URL is not given in the error, since it can contain the password for the proxy
            throw "HTTPCLIENT-OPTION-ERROR", "the proxy URL cannot be parsed";
        }
        # a host that starts with a '#' or a '?' is the fragment or the query that the compatibility reading takes
        # for the host after an empty authority (ex: "http://#x"): it is no host, as for HTTPClient (qore#9707)
        if (!purl.host || !trim(purl.host).val() || purl.host =~ /^[#?]/) {
            # the URL is not given in the error, since a malformed or undecrypted value can contain secrets
            # (qore#9707)
            throw "HTTPCLIENT-OPTION-ERROR", "the proxy URL has no host";
        }
        # a proxy host with a raw '\' or ASCII control character is refused, also when parse_url() keeps it (a
        # string without a scheme, a port or user information)
        if (purl.host =~ /[\\\x00-\x1f\x7f]/) {
            throw "HTTPCLIENT-OPTION-ERROR", "the proxy URL has an invalid character in the host: '\\' and "
                "control characters are not allowed";
        }
        # an HTTP proxy is reached with plain HTTP or with TLS (an HTTPS proxy); the URL is not shown in the error
        # since a malformed or undecrypted value can contain secrets (qore#9707)
        if (purl.protocol && purl.protocol != "http" && purl.protocol != "https") {
            throw "HTTPCLIENT-OPTION-ERROR",
                "the proxy URL has an unsupported scheme; expecting \"http\" or \"https\"";
        }
        bool proxy_ssl = (purl.protocol == "https");
        return {
            "host": purl.host,
            "port": purl.port ?? (proxy_ssl ? 443 : 80),
            "protocol": purl.protocol ?? "http",
            "ssl": proxy_ssl,
            "username": purl.username,
            "password": purl.password,
        };
    }

    # Include the scheme for UNIX socket origins too.
    private:internal static string tlsOriginKey(hash<UrlInfo> target) {
        return target.protocol + "|" + HttpRedirectFollower::getOriginKey(target);
    }

    #! Returns the parsed origin of a URL that TLS credentials are bound to, or that is checked against them
    /** The origins of TLS credentials are new in %Qore 3.0, and are read with the strict URL reading in every
        @ref url_parse_modes "URL parse mode", as the C++ @ref Qore::HTTPClient "HTTPClient" reads them.  A URL with
        user information after a raw \c "#" (ex: \c "https://a.example#@b.example") is refused by
        @ref Qore::parse_url() "parse_url()" in every URL parse mode.  A URL that the URL parse mode of the caller reads
        with another origin than the strict reading, or that only the compatibility reading accepts, is refused, as a
        request reads its URL in that mode, so that a check of the strict reading cannot pass for a request that goes
        to another host (qore#8827, qore#9640)

        @throw HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR the URL parse mode of the caller reads the URL with another origin
        than the strict reading
        @throw HTTP-CLIENT-URL-ERROR the URL is invalid or has no host (the message gives no form of the URL)
    */
    private:internal static hash<UrlInfo> parseCredentialOrigin(string url) {
        hash<UrlInfo> rv = HttpRedirectFollower::parseOrigin(url, QURL_MODE_STRICT);
        if (tlsOriginKey(HttpRedirectFollower::parseOrigin(url)) != tlsOriginKey(rv)) {
            # the URL is not given: it can hold credentials
            throw "HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "ambiguous credential origin host: the URL parse mode of the "
                "caller reads another origin than the strict URL reading";
        }
        return rv;
    }

    #! Reports whether another client using this transport must share its TLS origin policy
    bool hasBoundTlsCredentials() {
        return exists origin_tls_credentials;
    }

    #! Applies the connection's credential policy to a REST client copy sharing this transport
    nothing checkTlsCredentialCopy(string url) {
        if (origin_tls_credentials.file_backed && SandboxManager::isLentToRestricted(DOM_FILESYSTEM)) {
            throw "ILLEGAL-FILESYSTEM-ACCESS", "copying a REST client with TLS credential paths requires filesystem access";
        }
        HttpClientConnectionManager::checkTlsCredentialOrigin(url);
    }

    #! Checks that the URL can be used with this manager's connection-owned TLS credentials
    /** The URL is read as the origins of the credentials are (see parseCredentialOrigin())

        @throw HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR the URL is not on an origin that the credentials are bound to, or
        the URL parse mode of the caller reads it with another origin than the strict reading
        @throw HTTP-CLIENT-URL-ERROR the URL is invalid or has no host
    */
    nothing checkTlsCredentialOrigin(string url) {
        if (origin_tls_credentials) {
            hash<UrlInfo> target = parseCredentialOrigin(url);
            if (!client_credential_origins.hasKey(tlsOriginKey(target))) {
                throw "HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "TLS credentials are bound to the configured origins";
            }
        }
    }

    #! Parses a request URL and applies the default scheme and port
    /** A UNIX domain socket target keeps port 0 and defaults to \c http; plain HTTP/1.1 is the only transport
        available for it.

        @param url the request URL

        @return the parsed URL

        @throw HTTPCLIENT-URL-ERROR the URL is invalid or has no host, or requests TLS to a UNIX domain socket
        @throw HTTP-CLIENT-UNKNOWN-PROTOCOL the URL has a scheme other than \c http or \c https
        @throw HTTPCLIENT-PROXY-ERROR a UNIX domain socket target was requested with a proxy configured
    */
    private hash<UrlInfo> parseRequestUrl(string url) {
        hash<UrlInfo> url_info = parseRequestUrlIntern(url);
        checkBoundOrigin(url_info, getBindingProof());
        return url_info;
    }

    #! Returns the origin of a URL if the calling code is not bound to a target, otherwise @ref nothing
    /** Used by @ref HttpClientOwnerIdentity::decideOrigin().  A URL that is refused has no origin: the request raises
        the error

        This method is final, so that a decision always names the origin of the URL of the request and the check of the
        calling code is always made: no subclass can have another origin decided.

        @param url the URL

        @return the origin (see @ref HttpClientCreatorProof::getOriginKey()), or @ref nothing also if the manager binds
        nobody, as no decision is needed then

        @since %HttpClientIo 1.53
    */
    final *string getUnboundOrigin(string url) {
        if (!lent_proof || getBindingProof()) {
            return;
        }
        try {
            return HttpClientConnectionManager::getUrlOriginKey(parseRequestUrlIntern(url));
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "HTTPCLIENT-URL-ERROR" && ex.err != "HTTP-CLIENT-UNKNOWN-PROTOCOL"
                && ex.err != "HTTPCLIENT-PROXY-ERROR" && ex.err != "HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR") {
                rethrow;
            }
        }
    }

    #! Returns @ref True if a thread without a caller continues a request whose starter decided the origin of the URL
    private:internal bool isDecidedOrigin(string url) {
        return lent_proof && http_client_request_starter && !http_client_request_limit
            && !exists SandboxManager::getCallerProgramId()
            && http_client_request_starter.isDecidedOrigin(self,
                HttpClientConnectionManager::getUrlOriginKey(parseRequestUrlIntern(url)));
    }

    #! Returns the canonical form of the origin of a parsed URL
    private:internal static string getUrlOriginKey(hash<UrlInfo> url_info) {
        return HttpClientCreatorProof::getOriginKey(url_info.protocol == "https", url_info.host ?? "",
            url_info.port ?? 0);
    }

    #! The body of @ref parseRequestUrl(), without the check of the target that binds the calling code
    private:internal hash<UrlInfo> parseRequestUrlIntern(string url) {
        HttpClientConnectionManager::checkTlsCredentialOrigin(url);
        hash<UrlInfo> url_info;
        try {
            url_info = parse_url(url);
        } catch (hash<ExceptionInfo> ex) {
            # the message of parse_url() only: a URL that it refuses is not given in any form, as the credentials in it
            # cannot be found reliably (qore#8959)
            throw "HTTPCLIENT-URL-ERROR", sprintf("invalid URL: %s", ex.desc);
        }
        if (!url_info.host) {
            throw "HTTPCLIENT-URL-ERROR", sprintf("invalid URL: %y (missing host)",
                http_client_diagnostic_target(get_masked_url(url)));
        }
        # a URL without a scheme takes the scheme of getRequestScheme(), which code that gives a client its TLS
        # options uses to tell whether the connection uses TLS (qore#9007)
        url_info.protocol = getRequestScheme(url_info);
        # a host that would be looked up or connected to is refused with a raw '\' or ASCII control character, also
        # when parse_url() keeps it (a string without a scheme, a port or user information, such as "a\b"); the
        # path of a UNIX domain socket is not a host
        if (!isUnixSocketTarget(url_info) && url_info.host =~ /[\\\x00-\x1f\x7f]/) {
            throw "HTTPCLIENT-URL-ERROR", "invalid URL: URL has an invalid character in the host: '\\' and control "
                "characters are not allowed";
        }
        if (isUnixSocketTarget(url_info)) {
            if (url_info.protocol != "http") {
                # only the socket path is reported: the URL can carry credentials
                throw "HTTPCLIENT-URL-ERROR", sprintf("UNIX domain socket %y: TLS is not supported over UNIX "
                    "domain sockets; use an http://socket= URL", url_info.host);
            }
            if (proxy_info) {
                throw "HTTPCLIENT-PROXY-ERROR", sprintf("UNIX domain socket %y: requests to UNIX domain "
                    "sockets cannot use a proxy", url_info.host);
            }
            # connections take an integer port; 0 marks the UNIX domain socket target
            url_info.port = 0;
            return url_info;
        }
        if (url_info.protocol != "http" && url_info.protocol != "https") {
            # only the scheme is reported, and only if it is one: the URL can carry credentials (qore#8912)
            throw "HTTP-CLIENT-UNKNOWN-PROTOCOL", sprintf("URL scheme %y is not supported; expecting \"http\" or "
                "\"https\"", get_masked_url_scheme(url_info.protocol));
        }
        if (!url_info.port) {
            url_info.port = url_info.protocol == "https" ? 443 : 80;
        }
        return url_info;
    }

    #! Returns the proof that binds the calling code, if any (qore#7262, qore#7295)
    /** The proof of a manager that was created for restricted code binds every caller; the proof that trusted code gave
        the manager of its client binds only restricted callers, so trusted code that uses the manager is not
        bound
    */
    private:internal *HttpClientCreatorProof getBindingProof() {
        if (bound_proof) {
            return bound_proof;
        }
        # the borrower counts also when it calls through the method of a lent object, whose capability frame lends
        # nothing here (qore#7052): a restricted borrower is always bound to the proof (fail closed)
        if (!lent_proof) {
            return NOTHING;
        }
        # restricted code had a part in the request that the caller, or the thread, continues (qore#9992)
        if (http_client_request_limit || SandboxManager::isLentToRestricted(DOM_NETWORK)) {
            return lent_proof;
        }
        # code that a sandbox governs and that is not the owner is a restricted borrower too (qore#7862); an I/O thread
        # has no caller: a request that it continues is one of the code that started it (qore#9992)
        if (SandboxManager::isRestricted()) {
            *int caller = SandboxManager::getCallerProgramId()
                ?? (http_client_request_manager === self ? http_client_request_program_id : NOTHING);
            if (!exists caller || caller != owner_pgm_id) {
                return lent_proof;
            }
        }
        return NOTHING;
    }

    #! Refuses the target of a request that library code makes with another manager in a limited step (qore#9992)
    /** Library code calls this before it makes a client of its own for a part of a request of this manager's client,
        such as the token request before it: the client can have another manager, which the limit does not bind.  The
        target is also checked in a thread that has no caller, such as one that renews the login for an asynchronous
        request (qore#10156): it is refused if a request with this manager would be refused there

        @param request_url the URL of the request

        @throw PERMISSION-DENIED the calling thread is in a call of
        @ref HttpClientIo::HttpClientOwnerIdentity::callLimited() "HttpClientOwnerIdentity::callLimited()" that limits
        it, or in a thread without a caller that goes on with a request of restricted code, and the URL is on another
        origin than the client that this manager belongs to

        Where the target is checked, the errors of an invalid URL are raised as for a request with this manager.

        @since HttpClientIo 1.26
    */
    checkLimitedTarget(string request_url) {
        if (http_client_request_limit || !exists SandboxManager::getCallerProgramId()) {
            parseRequestUrl(request_url);
        }
    }

    #! Refuses a request target that a manager bound to its client's target does not allow (qore#7262)
    /** Checked for every request, also one that a pooled connection serves (the pool key has the host, the port and
        TLS), and again when a connection is created
    */
    private:internal checkBoundOrigin(hash<auto> url_info, *HttpClientCreatorProof binding) {
        if (binding && !binding.allowsOrigin(url_info.protocol == "https", url_info.host ?? "", url_info.port ?? 0)) {
            throw "PERMISSION-DENIED", sprintf("the HTTP client connection manager was created for a client whose "
                "target was given by trusted code; it does not create connections to %s://%s:%d",
                get_masked_url_scheme(url_info.protocol) ?? "", http_client_msg_host(url_info.host ?? ""),
                url_info.port ?? 0);
        }
    }



    #! Returns the connection pool key for a URL parsed by @ref parseRequestUrl()
    /** The connections with TLS have the suffix \c "|tls": a request with an \c https URL never uses a connection that
        was made for an \c http URL with the same host and port, nor the other way round.

        The connections of a target whose server is verified whatever the opt-out of the manager (the target of a
        redirect to another origin, see @ref verifiesRedirectTarget()) have a key of their own, with the further suffix
        \c "|verified", so that they are never shared with the connections that the opt-out applies to (qore#9124)

        @param url_info the parsed URL; the protocol and the port must be set in it: a URL without a scheme gives the
        key of a connection without TLS

        @return the pool key: \c host:port, or \c path:0 for a UNIX domain socket, with the suffix \c "|tls" for an
        \c https URL, followed by \c "|verified" for a target whose server is verified whatever the opt-out of the
        manager
    */
    static string getPoolKey(hash<auto> url_info) {
        return HttpClientConnectionManager::getEndpointKey(url_info)
            + (HttpClientConnectionManager::verifiesTls(url_info) ? "|verified" : "");
    }

    #! Returns the pool keys of both pools of the origin of a parsed URL (qore#9124)
    /** The connections with the options of this manager, and those that verify the server whatever its opt-out (see
        @ref getPoolKey())
    */
    private:internal static list<string> getOriginPoolKeys(hash<auto> url_info) {
        string key = HttpClientConnectionManager::getEndpointKey(url_info);
        return (key, key + "|verified");
    }

    #! Returns the key of the endpoint of a parsed URL: \c host:port, or \c path:0 for a UNIX domain socket
    /** With the suffix \c "|tls" for an \c https URL
    */
    private:internal static string getEndpointKey(hash<auto> url_info) {
        return sprintf("%s:%d%s", url_info.host, url_info.port, url_info.protocol == "https" ? "|tls" : "");
    }

    #! Returns @ref True if the connections of a parsed URL verify the server whatever the opt-out of the manager
    private:internal static bool verifiesTls(hash<auto> url_info) {
        # a parsed URL is a hash<UrlInfo>, which has no such key, unless the key was added by parseAcquisitionUrl()
        return url_info.hasKey("verify_tls") && url_info{"verify_tls"};
    }

    #! Parses the URL of a connection acquisition (qore#9124)
    /** @param url the URL
        @param verify_tls @ref True if the server of an \c https URL is verified whatever the opt-out of this manager

        @return the parsed URL (see @ref parseRequestUrl()), with the key \c verify_tls set for an \c https URL whose
        server is verified whatever the opt-out of this manager
    */
    private:internal hash<auto> parseAcquisitionUrl(string url, *bool verify_tls) {
        hash<UrlInfo> url_info = parseRequestUrl(url);
        if (verify_tls && url_info.protocol == "https" && hasOriginBoundTlsOptions()) {
            return url_info + {"verify_tls": True};
        }
        return url_info;
    }

    #! Returns @ref True if the options of this manager turn off the verification of the server's TLS certificate
    /** The options turn it off with \c accept_all_certs, or with an \c ssl_verify_mode without
        @ref Qore::SSL_VERIFY_PEER "SSL_VERIFY_PEER"; a manager without \c ssl_verify_mode follows the process-wide
        TLS verification mode (see set_global_tls_verify_mode()), which is not an opt-out of the manager

        @return @ref True if the options of this manager turn off the verification of the server's TLS certificate

        @since HttpClientIo 1.0 (qore#9124)
    */
    bool hasTlsVerificationOptOut() {
        return opts.accept_all_certs || (exists opts.ssl_verify_mode && !(opts.ssl_verify_mode & SSL_VERIFY_PEER));
    }

    #! Returns @ref True if this manager presents a client certificate or key to every server that it connects to
    /** These are the \c client_cert and \c client_pk options, not the credentials bound to origins with
        \c origin_tls_credentials, which are presented to their origins only

        @return @ref True if this manager has a client certificate or key of its own

        @since HttpClientIo 1.0 (qore#9124)
    */
    bool hasClientCertificate() {
        return exists opts.client_cert || exists opts.client_pk;
    }

    #! Returns the URL of the proxy that this manager connects through, if any
    /** For the modules whose clients share the manager and make a request to another server than their own, such as a
        token request, which takes the way to the network that the client's own requests take

        Code that holds the manager, also restricted code that it is lent to, can read the URL with any login in it (see
        @ref sandbox_lent_ownership).

        @return the \c proxy_url option of the manager, or @ref nothing if it connects without a proxy

        @since %HttpClientIo 1.53
    */
    *string getProxyUrl() {
        return opts.proxy_url.val() ? opts.proxy_url : NOTHING;
    }

    #! Returns @ref True if this manager does not connect through the given proxy
    /** The result does not tell which proxy it uses; see @ref getProxyUrl() for its URL

        @param proxy_url the URL of the proxy, or @ref nothing for no proxy

        @return @ref True if this manager connects through another proxy, or through one if \a proxy_url is not given,
        or without a proxy if it is

        @since HttpClientIo 1.13 (qore#9741)
    */
    bool hasOtherProxy(*string proxy_url) {
        return (opts.proxy_url ?? "") != (proxy_url ?? "");
    }

    #! Returns @ref True if this manager connects through a proxy on another host
    /** The result does not tell which proxy it is; see @ref getProxyUrl() for its URL

        @see @ref HttpUtil::HttpRedirectFollower::isRemoteProxy() "HttpRedirectFollower::isRemoteProxy()"

        @since HttpClientIo 1.26
    */
    bool hasRemoteProxy() {
        return HttpUtil::HttpRedirectFollower::isRemoteProxy(opts.proxy_url);
    }

    #! Returns @ref True if this manager has TLS options that apply only to the origin that they are given for
    /** These are a verification opt-out (see @ref hasTlsVerificationOptOut()), a pinned certificate
        (\c ssl_pinned_cert) and a client certificate or key (\c client_cert, \c client_pk) of the options of the
        manager (not the credentials bound to origins with \c origin_tls_credentials, which govern the origins
        themselves)

        @return @ref True if this manager has TLS options that apply only to the origin that they are given for

        @since HttpClientIo 1.0 (qore#9124)
    */
    bool hasOriginBoundTlsOptions() {
        return hasTlsVerificationOptOut() || exists opts.ssl_pinned_cert || exists opts.client_cert
            || exists opts.client_pk;
    }

    #! Returns @ref True if the server of the current target of a redirect chain is verified whatever the opt-out of
    #! this manager
    /** The verification opt-out, the pinned certificate and the client certificate of this manager (see
        @ref hasOriginBoundTlsOptions()) apply to the origin of the original request of a redirect chain only: the
        connection to a target of another origin (scheme, host and port), to which the server of the original request
        redirected the request, verifies the server's TLS certificate with the trust options of this manager
        (\c ssl_ca_file, \c ssl_ca_path and \c ssl_trust_store, or the system's CA certificates), without the pin,
        and presents no client certificate of the options of the manager (the credentials bound to origins with
        \c origin_tls_credentials govern the origins themselves); a server that cannot be verified fails the request
        with the error of its TLS handshake, before anything is sent to it (qore#9124).  Such a connection is not
        shared with the connections that these options apply to (see @ref getPoolKey()); a request whose original
        target is of that origin keeps them, as does a redirect to the origin of the original request

        @param rf the redirect state of the request

        @return @ref True if the server of the current target of the redirect chain is verified whatever the opt-out
        of this manager

        @since HttpClientIo 1.0 (qore#9124)
    */
    bool verifiesRedirectTarget(HttpRedirectFollower rf) {
        return !rf.isOriginalOrigin() && hasOriginBoundTlsOptions();
    }

    #! Returns the TLS verification mode of a new connection to a parsed URL
    private:internal *int getConnectionVerifyMode(hash<auto> url_info) {
        if (HttpClientConnectionManager::verifiesTls(url_info)) {
            # the opt-out does not apply: the server is verified (qore#9124)
            return (opts.ssl_verify_mode ?? 0) | SSL_VERIFY_PEER;
        }
        return opts.ssl_verify_mode;
    }

    #! Returns the pinned certificate of a new connection to a parsed URL
    private:internal *SSLCertificate getConnectionPinnedCert(hash<auto> url_info) {
        # the pin applies only to the origins of the requests that the options apply to (qore#9124)
        return HttpClientConnectionManager::verifiesTls(url_info) ? NOTHING : opts.ssl_pinned_cert;
    }

    #! Returns the client certificate of a new connection to a parsed URL
    private:internal *SSLCertificate getConnectionClientCert(hash<auto> url_info) {
        # the client certificate of the options is not presented to the target of a redirect to another origin
        # (qore#9124)
        return origin_tls_credentials.cert
            ?? (HttpClientConnectionManager::verifiesTls(url_info) ? NOTHING : opts.client_cert);
    }

    #! Returns the client key of a new connection to a parsed URL
    private:internal *SSLPrivateKey getConnectionClientKey(hash<auto> url_info) {
        return origin_tls_credentials.key
            ?? (HttpClientConnectionManager::verifiesTls(url_info) ? NOTHING : opts.client_pk);
    }

    #! Returns the accept_all_certs setting of a new connection to a parsed URL
    private:internal bool getConnectionAcceptAll(hash<auto> url_info) {
        # the opt-out does not apply to a target whose server is verified (qore#9124)
        return opts.accept_all_certs && !HttpClientConnectionManager::verifiesTls(url_info);
    }

    #! Internal: resolves the protocol to use for a given URL
    /** In auto mode: HTTPS with no proxy uses a happy-eyeballs race between
        HTTP/3 and HTTP/2, giving HTTP/3 a head start.  Plain HTTP uses
        HTTP/1.1 unless HTTP/2 is explicitly requested.
        The protocol cache persists negotiation results to avoid repeated probes.

        HTTP/1.1 is selected here for HTTPS only from a cached @c "h1": the race
        starts it only when the endpoint refuses HTTP/2 via ALPN (see
        @ref heStartH1Leg()), and records @c "h1" when it wins.
        That entry expires after @ref H1_REPROBE_INTERVAL so the race is re-run
        rather than pinning the host to HTTP/1.1 permanently.

        A UNIX domain socket target always uses HTTP/1.1.

        @param url_info parsed URL info
        @param key the pool key
        @param quiet @ref True not to log the re-probes, for a check of the protocol that is resolved again before a
        connection is created (see createsSingleStreamConnectionLocked())

        @return "h1", "h2", "h3", or "happy-eyeballs"

        @throw HTTPCLIENT-URL-ERROR HTTP/2 or HTTP/3 is forced for a UNIX domain socket target
    */
    private string resolveProtocol(hash<auto> url_info, string key, bool quiet = False) {
        if (isUnixSocketTarget(url_info)) {
            if (opts.protocol == "h2" || opts.protocol == "h3") {
                throw "HTTPCLIENT-URL-ERROR", sprintf("UNIX domain socket %y: protocol %y is not supported over "
                    "UNIX domain sockets; only HTTP/1.1 is available", url_info.host, opts.protocol);
            }
            return "h1";
        }
        if (opts.protocol == "h1") {
            return "h1";
        }
        if (opts.protocol == "h2") {
            # an HTTP proxy forwards plaintext requests as HTTP/1.1 requests with absolute URLs; cleartext HTTP/2
            # (h2c) cannot be sent through it
            if (proxy_info && url_info.protocol != "https") {
                return "h1";
            }
            return "h2";
        }
        if (opts.protocol == "h3") {
            if (url_info.protocol != "https") {
                throw "HTTPCLIENT-URL-ERROR",
                    "HTTP/3 requires HTTPS (URL scheme must be https://)";
            }
            if (proxy_info) {
                throw "HTTPCLIENT-PROXY-ERROR",
                    "HTTP/3 (QUIC) cannot tunnel through HTTP proxies; use protocol "
                    "\"auto\" or \"h2\" with a proxy";
            }
            return "h3";
        }

        # Auto mode
        if (url_info.protocol != "https") {
            # For plain HTTP, default to HTTP/1.1 — h2c (HTTP/2 prior knowledge)
            # requires the server to support it, and most HTTP/1.1 servers will
            # reject the HTTP/2 preface.  ALPN negotiation (which reliably detects
            # HTTP/2 support) is only available over TLS.  Users who know their
            # server supports h2c can explicitly set protocol: "h2".
            return "h1";
        }

        # The cache records negotiation results, never Alt-Svc advertisements.
        # A fresh connection still races when H3 previously won: network changes
        # can make QUIC unreachable even while TCP remains available.
        if (protocol_cache.hasKey(key)) {
            string cached = protocol_cache{key};
            if (cached == "h1") {
                # This endpoint has already told us it speaks neither H3 nor H2.
                # Honor that until H1_REPROBE_INTERVAL elapses, then re-run the
                # full race so a server that has since enabled ALPN (or a
                # now-reachable QUIC path) is rediscovered.
                if (h1_probe_times.hasKey(key)
                        && (clock_get_monotonic_us() - h1_probe_times{key})
                            < H1_REPROBE_INTERVAL.durationMicroseconds()) {
                    return "h1";
                }
                if (!quiet) {
                    log(LoggerLevel::DEBUG, "re-probing HTTP/3 + HTTP/2 for %s after the HTTP/1.1 "
                        "fallback interval elapsed", http_client_msg_key(key));
                }
                # QUIC cannot tunnel through HTTP proxies — probe H2 only there
                return canUseHttp3() ? "happy-eyeballs" : "h2";
            }
            if (cached == "h3") {
                # QUIC cannot tunnel through HTTP proxies — downgrade to H2
                if (!canUseHttp3()) {
                    return "h2";
                }
                return "happy-eyeballs";
            }
            # Cached as "h2" after a race or H3 fallback — re-probe both protocols
            # after H3_REPROBE_INTERVAL without delaying TCP behind a QUIC timeout
            if (canUseHttp3() && h3_probe_times.hasKey(key)) {
                int elapsed_us = clock_get_monotonic_us() - h3_probe_times{key};
                if (elapsed_us >= H3_REPROBE_INTERVAL.durationMicroseconds()) {
                    if (!quiet) {
                        log(LoggerLevel::DEBUG, "re-probing HTTP/3 + HTTP/2 for %s after %y elapsed",
                            http_client_msg_key(key), microseconds(elapsed_us));
                    }
                    return "happy-eyeballs";
                }
            }
            return "h2";
        }

        # No cache and no proxy: happy eyeballs — try H3 + H2 in parallel
        if (canUseHttp3()) {
            return "happy-eyeballs";
        }
        # Proxy or HTTP/3 disabled: H3 (QUIC) can't tunnel through proxies, use H2 with a fallback to HTTP/1.1
        return "h2";
    }

    #! Returns @ref True if HTTP/3 can be used in auto mode: it is enabled and no proxy is configured
    private bool canUseHttp3() {
        return !proxy_info && opts.enable_http3;
    }

    #! Internal: raises \c HTTPCLIENT-NOT-READY if the calling thread runs a poll operation, where no wait can be made
    /** The async I/O controller runs the continuePoll() methods of the poll operations written in %Qore one at a time
        (see @ref Qore::AsyncIoController::onIoExecutionPath() "AsyncIoController::onIoExecutionPath()"): a wait of the
        synchronous happy-eyeballs race, for a notifier on the controller, made in one completes only at its safety
        bound, after the request's deadline, and a wait for a connection that another request is creating holds every
        poll operation of the process (qore#8896).  A poll operation acquires a stream there when its connection
        closed after the non-blocking acquisition (@ref acquireConnectionAsync()) gave it, as an HTTP/3 connection
        does when the server refuses the client certificate after the handshake; the error makes it acquire a
        connection again with @ref acquireConnectionAsync(), as when a connection refuses a request.

        @param key the endpoint key of the pool
        @param what the wait that is not made, for the description

        @throw HTTPCLIENT-NOT-READY the calling thread runs the continuePoll() of a poll operation
    */
    private static checkWaitAllowed(string key, string what) {
        if (AsyncIoController::onIoExecutionPath()) {
            throw "HTTPCLIENT-NOT-READY", sprintf("no connection to %s is ready, and %s cannot be waited for in a "
                "poll operation; acquire a connection with acquireConnectionAsync() and retry",
                http_client_msg_key(key), what);
        }
    }

    #! Internal: gets or creates a connection for the given URL info
    /** @param url_info parsed target URL, including host and port
        @param from_pool set to True when an existing connection is reused
        @param non_blocking retained plumbing only (see @ref acquireStream());
        no longer alters connection establishment — the cancelable non-blocking
        happy-eyeballs path is @ref acquireConnectionAsync().
        @param unreserved set to True if a stream of the connection was not reserved for the caller: only a new
        connection whose connect failed, or that is closing (see HttpClientConnection::isClosing(); an HTTP/3
        connection whose QUIC session ended is closed before it is returned), before its
        reservation (see below); the caller then neither marks nor releases a reservation
        @param deadline the time by which the connection must be acquired, if any, on the monotonic clock in
        microseconds: it bounds the wait for a connection that another request is creating and the happy-eyeballs
        race, and no connection is created once it has passed (#6429)

        @return the connection; a stream of it is reserved for the caller unless \a unreserved is set

        @throw HTTPCLIENT-TIMEOUT \a deadline passed before a connection was acquired

        @par Invariant of a failed reservation (#6193)
        A new connection is added to the pool and reserved under the pool's write lock, so no other request can have
        reserved it first; its reservation fails only if the connection is closed (its connect failed) or closing
        (see HttpClientConnection::isClosing(): draining, or an HTTP/3 connection whose QUIC session the server
        closed after the handshake, which is marked closed once the error of the close is recorded), and then no
        request can reserve it later either.  An HTTP/3 connection whose QUIC session closed is closed here (the close
        waits for its I/O thread, which records the error of the close first, qore#9137).  The connection is returned
        anyway, so that the request raises the connection's own error (a sandbox denial, a refused connect, a proxy
        error, the server's close), and the closed connection is evicted by the next pool scan.  A session that ends
        after the reservation, before the request is submitted, is handled by the submit (see
        Http3ClientConnection::raiseIfEndedOnSubmit()).

        @par The limit of connections per host (qore#8960)
        \c max_connections_per_host counts the open connections of the pool that can take requests (neither closed
        nor draining, see countOpenPooledLocked()).  It is checked before a connection is created and again when the
        new connection is added to the pool, as the lock of the pool is not held while it is created: other
        connections can be pooled meanwhile, for example the winner of a happy-eyeballs race that went on in the
        background (its claim taken over by a waiter whose wait timed out), the winner of an async race or the
        connection of an async caller (startSingleConnectionAsync(), which does not wait for the claim; qore#8964).
        A new connection that finds the pool full is closed before it carries a request, and the request starts again
        from the pool, where it takes a pooled connection or gets the error of a full pool; it is never handed out
        outside the pool, where nothing would close it.

        @par Concurrent creations of HTTP/1.1 connections (qore#8933)
        A request that creates an HTTP/1.1 connection takes no claim of the creation, as its connection takes only its
        own request, so it does not wait for the other requests that create HTTP/1.1 connections; it waits only for a
        claim that is held, as other requests do (see @ref creating).  With a limit, it holds a place of the limit
        while it creates the connection (see @ref single_creations), and a request that finds the places held by such
        creations waits for one (see @ref single_waiters and waitForSingleSlot()).
    */
    private HttpClientConnection getConnection(hash<auto> url_info, reference<bool> from_pool,
            *bool non_blocking, *reference<bool> unreserved, *int deadline,
            *reference<bool> expired_before_wait) {
        string key = getPoolKey(url_info);

        # Persistent-session pin: if a leased connection is pinned for this manager's remote, use it
        # for every request/stream to that origin (bypassing the pool scan) so a connection-scoped
        # transaction stays on the one leased socket; see pinConnection() / leaseConnection().
        *HttpClientConnection pinned = getPinnedConnection();
        if (pinned && pinned.getPoolKey() == key) {
            # the session's connection can be used only by code whose network sandbox allows it
            pinned.checkSandboxUse();
            if (!pinned.tryReserveStream()) {
                throw "HTTPCLIENT-CAPACITY-ERROR",
                    sprintf("no free stream slot on the pinned persistent connection %d to %s",
                        pinned.getConnectionId(), http_client_msg_key(key));
            }
            from_pool = True;
            # an error of the logger is handled as one after the acquisition of a connection that is handed out (see
            # logHandOut(); qore#9128)
            if (logger) {
                logHandOut(pinned, "using pinned persistent %s connection %d for %s", http_client_msg_key(key));
            }
            return pinned;
        }

        # the request takes a pooled connection that can take it; only a request that finds none sets up the waits,
        # the claim and the place of the limit of the creation of a connection, in createOrWaitForConnection(), so
        # that the frame of the call that hands out a pooled connection holds none of their locals (qore#8933)
        bool single;
        *HttpClientConnection live_conn = scanPool(url_info, key, \single);
        if (live_conn) {
            from_pool = True;
            return live_conn;
        }
        return createOrWaitForConnection(url_info, key, single, \from_pool, \unreserved, deadline,
            \expired_before_wait);
    }

    #! Scans the pool for a connection that can take a request, and reserves a stream of it
    /** Dead connections that the scan finds are evicted after the pool's read lock is released (the eviction takes
        the write lock), which keeps stale entries from accumulating in the pool

        @param url_info the parsed URL of the request
        @param key the pool key of the request's origin
        @param single set to @ref True if no connection is found and the request creates an HTTP/1.1 connection (see
        createsSingleStreamConnectionLocked()), @ref False otherwise

        @return the connection with a stream reserved for the request, or nothing if none can take it

        @throw HTTPCLIENT-SHUTDOWN the manager is shutting down

        @since HttpClientIo 1.0
    */
    private *HttpClientConnection scanPool(hash<auto> url_info, string key, reference<bool> single) {
        single = False;
        list<HttpClientConnection> dead_conns = ();
        *HttpClientConnection live_conn;
        {
            RWLock al = HttpClientDeferredLog::readLock(pool_lock);
            # an interrupt can be raised when the lock is released (qore#9806)
            on_error releaseUnhandedReservation(live_conn);
            # the unlock passes the messages logged under the lock on, and raises no exception of the logger
            on_exit HttpClientDeferredLog::readUnlock(al);
            if (shutdown) {
                throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
            }
            # the decision that acquireConnectionAsync() makes too, so that a poll operation is never given a
            # connection that this scan does not use (qore#8896); a stream of the connection is reserved
            live_conn = pickPooledConnectionLocked(key, \dead_conns, True);
            if (!live_conn) {
                single = createsSingleStreamConnectionLocked(url_info, key);
            }
        }
        # Evict dead connections outside the read lock (evictConnections
        # acquires a write lock — doing it under the read lock would deadlock)
        if (dead_conns) {
            # a connection that another request reserved since it was found idle for too long is kept: it
            # is not closed under that request (#6194); with a connection found, an error of the eviction is
            # handled as one after the acquisition of a connection that is handed out (qore#9128)
            evictFirstScanDeadConnections(key, dead_conns, live_conn);
        }
        # the pooled path makes no try frame of its own: see logHandOut() (qore#9128)
        if (live_conn && logger) {
            logHandOut(live_conn, "reusing %s connection %d to %s", http_client_msg_key(key));
        }
        return live_conn;
    }

    #! Checks the pool out for a request that creates a connection, under the pool's lock
    /** Split from createOrWaitForConnection(), whose AOT code was too large (qore#9336); the references are the
        variables of the request (see there)

        @return a connection that the request takes from the pool (\a from_pool is set), or @ref nothing if it
        creates one (with \a protocol), goes back for the claim (\a need_claim), waits for a place of the limit
        (\a slot_waiter) or waits for connections that its sandbox cannot decide on yet (\a undecided)
    */
    private:internal *HttpClientConnection checkoutForCreationIntern(hash<auto> url_info, string key, *int claim,
            bool slot_wait_expired, reference<bool> slot, reference<string> protocol,
            reference<list<HttpClientConnection>> checkout_evictions, reference<bool> need_claim,
            reference<*HttpClientSlotWaiter> slot_waiter, reference<*list<HttpClientConnection>> undecided,
            reference<bool> from_pool) {
        # the connections that the checkout scan takes out of the pool belong to nobody from then on: they are
        # recorded and closed when this method is left, on every path (also when the scan returns a reusable
        # connection or the connection reserved at the limit, or with an error), after the pool's lock is
        # released, as these statements run in reverse order: the unlock (which raises no exception of the
        # logger) first (qore#9128).  With an error of the block, the error comes first.  A connection that
        # the scan returns is handed out unless the cleanup raises a cancellation, an interrupt or a sandbox
        # limit (see finishCheckoutEvictions()), which releases its stream reservation first
        *HttpClientConnection handed_out;
        on_error closeEvictedConnections((remove checkout_evictions) ?? (), CheckoutEvictionReason);
        on_success finishCheckoutEvictions(\checkout_evictions, handed_out);
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        if (shutdown) {
            throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
        }

        # Resolve protocol under WriteLock to ensure thread-safe access to
        # protocol_cache
        protocol = resolveProtocol(url_info, key);

        # Evict dead connections
        if (pool.hasKey(key)) {
            list<HttpClientConnection> live = ();
            *HttpClientConnection reusable;
            # an interrupt can end the scan after a stream was reserved (qore#9806)
            on_error releaseUnhandedReservation(reusable);
            foreach HttpClientConnection conn in (pool{key}) {
                if (isConnectionEvictableAtCheckout(conn)) {
                    push checkout_evictions, conn;
                    log(LoggerLevel::DEBUG, "evicting unavailable connection %d to %s at checkout",
                        conn.getConnectionId(), http_client_msg_key(key));
                } else {
                    push live, conn;
                    # as in the scan above: a leased connection belongs to its session, and a connection
                    # is handed only to code whose network sandbox allows it
                    if (!reusable && !conn.isDraining() && !conn.isLeased() && conn.sandboxAllowsUse()
                        && conn.tryReserveStream()) {
                        reusable = conn;
                    }
                }
            }
            if (live.size() != pool{key}.size()) {
                if (live) {
                    pool{key} = live;
                } else {
                    remove pool{key};
                }
            }
            if (reusable) {
                from_pool = True;
                handed_out = reusable;
                return reusable;
            }
        }

        # a request that took no claim for an HTTP/1.1 connection goes back for the claim when the protocol
        # of the origin changed since its scan (qore#8933)
        if (!claim && protocol != "h1") {
            if (slot) {
                slot = False;
                releaseSingleSlotLocked(key);
            }
            need_claim = True;
        } else if (protocol == "h1" && opts.max_connections_per_host) {
            # Check capacity (but don't create connection under lock): the request takes a place of the limit
            # for its HTTP/1.1 connection, unless it holds one, which a creation that ended gave it while it
            # waited (qore#8933)
            if (!slot) {
                # the places that a pooled connection that closed freed go to the requests that wait first:
                # requests are left waiting only at the limit, so a request that finds requests waiting queues
                # behind them
                grantSingleSlotsLocked(key);
                if (!atSingleCreationLimitLocked(key)) {
                    single_creations{key} = (single_creations{key} ?? 0) + 1;
                    slot = True;
                } else if (single_creations{key} && !slot_wait_expired && opts.connect_timeout) {
                    # the places are held by creations in progress, one of which can end without a connection:
                    # the request waits for a place, behind the requests that wait already (a request waits
                    # only while a creation is in progress: the last one to end wakes the requests that wait)
                    slot_waiter = ownerStep("slot-waiter");
                    if (single_waiters{key}) {
                        push single_waiters{key}, slot_waiter;
                    } else {
                        single_waiters{key} = (slot_waiter,);
                    }
                } else if (*HttpClientConnection best = reserveAtLimitLocked(key, \undecided,
                        single_creations{key} ?? 0)) {
                    from_pool = True;
                    handed_out = best;
                    return best;
                } else if (!undecided) {
                    # a connection closed after it was counted: its place is free
                    single_creations{key} = (single_creations{key} ?? 0) + 1;
                    slot = True;
                }
            }
        } else if (atConnectionLimitLocked(key)) {
            # Check capacity (but don't create connection under lock)
            # Skip cap when max_connections_per_host == 0 (unlimited); the limit counts the open connections
            # that can take requests, as every check of it does (see atConnectionLimitLocked(); qore#8960)
            if (*HttpClientConnection best = reserveAtLimitLocked(key, \undecided)) {
                from_pool = True;
                handed_out = best;
                return best;
            }
        }
    }

    #! Pools the connection that a request created, under the pool's lock, and reserves its first stream
    /** Split from createOrWaitForConnection(), whose AOT code was too large (qore#9336); \a slot, \a pooled,
        \a session_ended and \a unreserved are the variables of the request (see there)

        @return @ref True if the connection was pooled and its first stream reserved for the request
    */
    private:internal bool poolNewConnectionIntern(HttpClientConnection conn, string key, reference<bool> slot,
            reference<bool> pooled, reference<bool> session_ended, *reference<bool> unreserved) {
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        if (shutdown) {
            closeRecorded((conn,), "the manager is shutting down");
            throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
        }

        # The capacity was checked before the connection was created, without the lock held while it was
        # created: other connections can have been pooled since, for example the winner of a happy-eyeballs
        # race that went on in the background, whose claim this request took over when its wait timed out
        # (qore#8956), the winner of an async race, or the connection of an async caller, which does not wait
        # for the claim (qore#8964), so the limit is checked again here (qore#8960).  When the pool is full,
        # the new connection, which carries no request yet, is closed, and the request starts again from the
        # pool: it takes a pooled connection that can take it, or gets the error of a full pool, as a request
        # that finds the pool full before it creates a connection does.  The new connection is not handed to
        # the request outside the pool: such a connection would be closed by neither closeAll() nor the pool's
        # eviction and idle cleanup, would not be counted in getStats(), and could not be released to the pool
        # after a lease.
        # The place of the limit that the request held for its HTTP/1.1 connection ends here: the connection
        # is counted as a pooled one if it is pooled, and the place is free if not; the places that are free
        # then are given to the requests that wait for one (qore#8933).
        bool had_slot = slot;
        if (slot) {
            slot = False;
            dropSingleSlotLocked(key);
        }
        # runs before the unlock (on_exit statements run in reverse order), whichever way the block is left
        on_exit if (had_slot) {
            grantSingleSlotsLocked(key);
        }
        if (!atConnectionLimitLocked(key)) {
            # if this fails, the connection is not in the pool, and the caller closes it
            pooled = poolConnectionLocked(key, conn);

            # Reserve a stream slot for the creator thread under the same lock
            # so the pool-scan path (holding only the read lock) cannot grab the
            # sole available slot between pool insertion and reservation
            if (!conn.tryReserveStream()) {
                # see the invariant of a failed reservation above (#6193): the connection accepts no
                # reservation, so no other request has or can get one
                @assert(conn.isClosing());
                unreserved = True;
                # a connection that is closing but neither closed nor draining is an HTTP/3 connection whose
                # QUIC session has ended, which its I/O thread finds before it records the session's error and
                # marks the connection closed: a server that closes the session right after the handshake (an
                # mTLS server that refuses a client without a certificate) leaves the connection ready and
                # open for that time; it is closed below, outside the pool's lock (qore#9137); an HTTP/1 or
                # HTTP/2 connection is closing only when closed or draining, which it can become between
                # two reads of its state, so the state is read once, and only for an HTTP/3 connection
                if (conn instanceof Http3ClientConnection) {
                    int cs = conn.getConnectionState();
                    session_ended = cs != HttpClientConnectionState::Closed
                        && cs != HttpClientConnectionState::Draining;
                }
            }
            if (!session_ended) {
                return True;
            }
        }
        return False;
    }

    #! Adds a new connection to the pool and submits it as the manager's own code, under the pool's lock
    /** If this fails, for example because the cancellation of the thread is pending, the connection is taken out of the
        pool again: a connection that was not submitted would let the next request wait for its connect timeout.  No
        other request can have taken it, as the pool's lock is held.  The cancellation is deferred for this, as the
        pending one would be raised again before the connection is taken out.

        @return always @ref True; the caller of a call that fails must close the connection
    */
    private:internal bool poolConnectionLocked(string key, HttpClientConnection conn) {
        on_error {
            defer_thread_cancel(sub () { takeFromPoolLocked(key, conn); });
        }
        if (needsOwnerCall()) {
            ownerStep("pool", (key, conn));
        } else {
            addToPoolLocked(key, conn);
        }
        return True;
    }

    #! Takes a connection out of the pool, if it is there, under the pool's lock
    private:internal takeFromPoolLocked(string key, HttpClientConnection conn) {
        list<HttpClientConnection> keep = ();
        foreach HttpClientConnection pooled_conn in (pool{key}) {
            if (pooled_conn !== conn) {
                push keep, pooled_conn;
            }
        }
        if (keep) {
            pool{key} = keep;
        } else {
            remove pool{key};
        }
    }

    #! Adds a new connection to the pool and submits it, under the pool's lock; a step of @ref ownerStep()
    /** In one step, so that an interrupt of the caller cannot leave a connection in the pool that was not submitted
        (qore#9806)
    */
    private:internal addToPoolLocked(string key, HttpClientConnection conn) {
        if (!pool.hasKey(key)) {
            pool{key} = ();
        }
        push pool{key}, conn;
        conn.setControllerRef(controller);
        # no other step begins here: no sandbox governs the code of a step that runs as the owner's
        submitConnectionToController(key, conn);
    }

    #! Creates the connection of a request that found no pooled connection that can take it, or waits for one
    /** Called by getConnection() after its first scan of the pool; the loop scans the pool again after each wait and
        each claim that ends (see getConnection() for the claim, the limit of connections per host and the places of
        the limit of HTTP/1.1 creations)

        @param url_info the parsed URL of the request
        @param key the pool key of the request's origin
        @param single the result of the first scan: @ref True if the request creates an HTTP/1.1 connection (see
        createsSingleStreamConnectionLocked())
        @param from_pool set to @ref True if a pooled connection is returned
        @param unreserved set to @ref True if the new connection refused its first reservation (see getConnection())
        @param deadline the request's deadline on the monotonic clock in microseconds, if any
        @param expired_before_wait set to @ref True if the deadline ran out before a wait (see getAcquireWaitMs())

        @return the connection, with a stream reserved for the request (see getConnection())

        @since HttpClientIo 1.0
    */
    private HttpClientConnection createOrWaitForConnection(hash<auto> url_info, string key, bool single,
            reference<bool> from_pool, *reference<bool> unreserved, *int deadline,
            *reference<bool> expired_before_wait) {
        # False for the first iteration, whose scan of the pool getConnection() made
        bool scan = False;
        # Tracks whether this acquisition has waited for a concurrent creator (qore#8309)
        bool waited = False;
        int waited_claim = 0;
        int wait_start_us = 0;
        # Set while this request holds a place of the limit of connections per host for the HTTP/1.1 connection that
        # it creates: taken in the checkout below, or given to it by a creation that ended without a connection while
        # it waited (qore#8933).  The place is counted in single_creations until the connection is pooled; a request
        # that leaves without pooling it gives it back, with the cancellation of the thread deferred (see
        # releaseSingleSlot()), which gives it to the first request that waits for one.
        bool slot = False;
        # set when the wait for a place ran out its bound: the request then takes a pooled connection or gets the
        # error of a full pool, as at the limit
        bool slot_wait_expired = False;
        on_exit if (slot) {
            releaseSingleSlot(key);
        }
        # the connections of a full pool that are still being made for code under another sandbox, and the end of the
        # wait for such connections on the monotonic clock in microseconds, set when the first wait starts (qore#10221)
        *list<HttpClientConnection> undecided;
        *int undecided_until;
        while (True) {
            # made here, and not where the connection was found, as the claim of that iteration is released by now
            if (undecided) {
                waitForUndecidedConnections(key, remove undecided, \undecided_until, deadline, waited,
                    \expired_before_wait);
                waited = True;
            }
            # the first scan of the pool was made by getConnection(); each further iteration scans it again
            if (scan) {
                *HttpClientConnection live_conn = scanPool(url_info, key, \single);
                if (live_conn) {
                    from_pool = True;
                    return live_conn;
                }
            } else {
                scan = True;
            }

            # Serialize connection creation per key to avoid redundant QUIC handshakes.
            # Without this, N threads all finding no reusable connection would each create
            # their own, flooding the server with N handshakes when 1 suffices.
            # An HTTP/1.1 connection takes one request, which its creator's is, so a request that creates one takes
            # no claim: the requests that need one create them at the same time, within the limit of connections per
            # host (see the checkout below; qore#8933).  Such a request still waits for a claim that is held (a
            # happy-eyeballs race or the creation of an HTTP/2 or HTTP/3 connection, whose connection it can share, or
            # an async caller's), as other requests do, and takes it over when its wait times out; when the claim
            # ends, it scans the pool again and claims nothing.
            # A positive connect timeout gives the creator the same grace as its own connection wait.
            # Zero takes over immediately. A negative timeout leaves the claim with its creator.
            # It is bounded by the caller's deadline as well, which raises HTTPCLIENT-TIMEOUT (#6429).
            # A happy-eyeballs race that goes on in the background owns the claim from then on, and releases it when
            # it ends; otherwise the claim is released when this block is left, if it is still this caller's (a
            # waiter can have taken the creation over).  The release is set up before the claim is taken, so that no
            # cancellation point lies between them, and it runs with the cancellation of the thread deferred (see
            # releaseCreation()), so that a cancellation cannot skip it (qore#8891).
            int claim;
            bool handed_over = False;
            on_exit {
                if (claim && !handed_over) {
                    releaseCreation(key, claim);
                }
            }
            # a place of the limit is not held while the request waits for a claim: a request that was given one gives
            # it back (see the checkout below)
            if (slot && !single) {
                slot = False;
                releaseSingleSlot(key);
            }
            bool rescan = False;
            {
                Mutex al = HttpClientDeferredLog::lock(create_mutex);
                on_exit HttpClientDeferredLog::unlock(al);
                # A request that creates an HTTP/1.1 connection waits only for a claim that is held, and claims a
                # creation only when it takes a claim over; one that holds a place of the limit, which it was given
                # while it waited for one, creates its connection without a wait
                if (!single || (!slot && creating{key})) {
                    # A release of the claim of another key wakes the waiters of every key (they share the condition):
                    # such a wakeup makes the request wait again for the same claim, without a scan of the pool; only
                    # the end of the claim that it waits for, or its takeover, makes it scan the pool again (qore#8933)
                    while (True) {
                        *int owner_claim = creating{key};
                        if (!owner_claim) {
                            # the claim is looked for under this lock before the loop and after each wakeup, so only a
                            # request that creates a connection that can take more than one request gets here
                            @assert(!single);
                            break;
                        }
                        int wait_ms = opts.connect_timeout;
                        if (wait_ms > 0) {
                            # Other keys broadcast on the same condition. Keep the start of this claim's wait
                            # across wakeups so they cannot extend its bound.
                            int now_us = clock_get_monotonic_us();
                            if (waited_claim != owner_claim) {
                                waited_claim = owner_claim;
                                wait_start_us = now_us;
                            }
                            wait_ms = min(wait_ms, MAXINT - AsyncQueueSafetyGraceMs) + AsyncQueueSafetyGraceMs;
                            wait_ms = max(0, wait_ms - (now_us - wait_start_us) / 1000);
                        }
                        bool deadline_bound = False;
                        if (deadline) {
                            int remaining = getAcquireWaitMs(deadline, key, waited, \expired_before_wait);
                            if (wait_ms < 0 || remaining <= wait_ms) {
                                wait_ms = remaining;
                                deadline_bound = True;
                            }
                        }
                        # Condition::wait uses zero for an unlimited wait, while a zero connect timeout takes over.
                        int rc = ETIMEDOUT;
                        if (wait_ms != 0) {
                            checkWaitAllowed(key, "the connection that another request is creating");
                            log(LoggerLevel::DEBUG,
                                "waiting for the connection that another request is creating for %s",
                                http_client_msg_key(key));
                            waited = True;
                            rc = HttpClientDeferredLog::wait(create_cond, al, wait_ms,
                                bool sub () { return creating{key} == owner_claim; });
                        }
                        if (rc == ETIMEDOUT && deadline_bound) {
                            throwAcquireTimeout(key, "another request is creating the connection");
                        }
                        if (creating{key} != owner_claim) {
                            # The creator finished or another waiter already took over. Check the pool and new claim.
                            rescan = True;
                            break;
                        }
                        if (rc != ETIMEDOUT) {
                            # woken by the release of another key's claim: the same claim is waited for again
                            continue;
                        }
                        log(LoggerLevel::DEBUG, "creation wait timed out for %s, taking over",
                            http_client_msg_key(key));
                        break;
                    }
                    if (!rescan) {
                        claim = claimCreationLocked(key);
                    }
                }
            }
            if (rescan) {
                continue;
            }
            # the hook is called between the scan of the pool and the checkout below also for a request that creates
            # an HTTP/1.1 connection, which takes no claim
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_creation_claimed_hook) {
                callCreationClaimedHook(key);
            }

            # We are the designated creator for this key.
            # Resolve protocol and check capacity under the write lock, then release
            # it before creating the connection.
            string protocol;
            list<HttpClientConnection> checkout_evictions = ();
            # set when the request goes back for the claim, and to the request's place in the queue of the requests
            # that wait for a place of the limit (qore#8933)
            bool need_claim = False;
            *HttpClientSlotWaiter slot_waiter;
            # a request that leaves with an error while it is queued (also from the cleanup of the checkout below, or
            # in its wait) leaves the queue, and gives back a place that it was given meanwhile; it runs with the
            # cancellation of the thread deferred (see leaveSlotQueue())
            on_error if (slot_waiter) {
                leaveSlotQueue(key, slot_waiter);
            }
            {
                *HttpClientConnection checked_out = checkoutForCreationIntern(url_info, key, claim,
                    slot_wait_expired, \slot, \protocol, \checkout_evictions, \need_claim, \slot_waiter,
                    \undecided, \from_pool);
                if (checked_out) {
                    return checked_out;
                }
            }
            if (need_claim || undecided) {
                continue;
            }
            if (slot_waiter) {
                # the place that the request is given is its own from the return (see the on_error above for an error)
                slot = waitForSingleSlot(key, slot_waiter, deadline, waited, \expired_before_wait,
                    \slot_wait_expired);
                waited = True;
                continue;
            }

            # no connection is created for a request whose time has run out (#6429)
            if (deadline) {
                getAcquireWaitMs(deadline, key, waited, \expired_before_wait);
            }

            # Create connection outside the write lock so constructor-side setup cannot
            # stall unrelated pool operations.
            HttpClientConnection conn;
            if (protocol == "happy-eyeballs") {
                checkWaitAllowed(key, "the happy-eyeballs race of HTTP/3 and HTTP/2");
                # Synchronous request path: the blocking H3/H2 happy-eyeballs
                # race (byte-identical to its pre-stopgap behavior).  The
                # cancelable non-blocking happy-eyeballs race for poll-op
                # callers (connection-monitor ping / pre-warm) is the dedicated
                # acquireConnectionAsync() entry — the @c non_blocking parameter
                # here is retained plumbing only and no longer alters this
                # branch (the option-2 stopgap's single-H2 line was superseded
                # by the real async race).
                conn = createConnectionHappyEyeballs(url_info, key, deadline, claim, \handed_over);
            } else if (protocol == "h2" && opts.protocol == "auto" && url_info.protocol == "https") {
                checkWaitAllowed(key, "the HTTP/2 connection with HTTP/1.1 fallback");
                conn = createConnectionAutoH2(url_info, key, deadline);
            } else {
                if (protocol == "h1" && Option::HAVE_LIBRARY_DEBUGGING && dbg_single_creation_hook) {
                    dbg_single_creation_hook(key, "create");
                }
                conn = createConnection(url_info, key, protocol);
            }

            # a new connection that a failure leaves outside the pool, also with a cancellation in the wait for the
            # pool's lock, is closed: it belongs to nobody (as in startSingleConnectionAsync(); qore#8960)
            bool pooled;
            on_error if (!pooled && !conn.isClosed()) {
                closeOutsidePool(conn, "its creation failed");
            }
            # set if the new connection refused its first reservation while it was neither closed nor draining: an
            # HTTP/3 connection whose QUIC session ended (see below; qore#9137)
            bool session_ended;
            if (poolNewConnectionIntern(conn, key, \slot, \pooled, \session_ended, \unreserved)) {
                return conn;
            }
            if (session_ended) {
                # the close waits for the connection's I/O thread, which records the session's error first, so the
                # request raises the connection's own error (the server's), as with a connection that was closed
                # before its reservation (#6193), and not the error of a submit on an ended session; the pool drops
                # the closed connection at its next checkout
                {
                    on_exit closeRecorded((conn,), "its QUIC session ended before its first stream was reserved");
                    # logged before the close, which reads the connection's active streams under the lock that the
                    # I/O thread holds while it records the session's error
                    log(LoggerLevel::DEBUG, "the QUIC session of %s connection %d ended before its first stream was "
                        "reserved; closing it", conn.getProtocol(), conn.getConnectionId());
                }
                @assert(conn.isClosed());
                return conn;
            }
            closeOutsidePool(conn, sprintf("the pool of %s was full when it was created (max_connections_per_host "
                "%d), so its request went back to the pool", http_client_msg_key(key), opts.max_connections_per_host));
            # the end of this iteration releases the request's claim (see above), and the next one scans the pool
        }
    }

    #! Internal: records an H3 probe and applies the advertised UDP port
    /** The origin URL remains unchanged for the H2 candidate and pool key.
        @param url_info parsed origin URL
        @param key the endpoint key of the origin
        @return the URL info for the H3 candidate
    */
    private hash<auto> prepareH3Probe(hash<auto> url_info, string key) {
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        h3_probe_times{key} = clock_get_monotonic_us();
        # (a manager bound to the target of a lent client keeps its port for the callers that the binding governs, see
        # HttpClientCreatorProof and getBindingProof())
        if (!origin_tls_credentials && !getBindingProof() && alt_svc_port_map.hasKey(key)) {
            url_info.port = alt_svc_port_map{key};
        }
        return url_info;
    }

    #! Internal: returns the address families to try last for a new HTTP/3 connection to the given origin
    /** These are the families in which an HTTP/3 connection to the origin recently failed without reaching a server
        (see @ref recordH3FamilyFailure()).  The connection races its attempts to the resolved addresses of the host
        (RFC 8305), and the attempts in these families come after the others (see
        @ref Qore::Http3ClientPollOperationBase::constructor() "Http3ClientPollOperationBase::constructor()"); the
        host name is resolved by the connection's poll operation, so nothing is resolved here, and a connection can
        be created on an async I/O thread.  Expired entries are removed.

        @param key the origin pool key

        @return the address families to try last, or @ref NOTHING if there are none
    */
    private *list<int> getH3AvoidedFamilies(string key) {
        int now = clock_get_monotonic_us();
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        # A connection is closed, and the request waiting for it woken, before its failure is processed by
        # handleConnectionResult(), which records the family and only then removes the connection from the pool; a
        # failed connection still in the pool is recorded here, so that a new connection, such as the retry of that
        # request, does not depend on the order of the two
        foreach HttpClientConnection conn in (pool{key}) {
            if (conn.getProtocol() == "h3" && (conn.isClosed() || conn.getPollOperation().hasError())) {
                recordH3FamilyFailureLocked(key, conn, conn.getPollOperation().getError().err, now);
            }
        }
        if (!h3_failed_families{key}) {
            return;
        }
        h3_failed_families{key} = map {$1.key: $1.value}, h3_failed_families{key}.pairIterator(), $1.value > now;
        if (!h3_failed_families{key}) {
            remove h3_failed_families{key};
            return;
        }
        return map $1.toInt(), keys h3_failed_families{key};
    }

    #! Internal: records that an HTTP/3 connection failed without reaching a server
    /** @param key the origin pool key
        @param conn the connection
        @param err the error code of the failure
    */
    private recordH3FamilyFailure(string key, HttpClientConnection conn, *string err) {
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        recordH3FamilyFailureLocked(key, conn, err, clock_get_monotonic_us());
    }

    #! Internal: records that an HTTP/3 connection failed without reaching a server; @ref pool_lock must be held
    /** A connection whose QUIC handshake completed reached the server, whatever its error (see
        @ref H3UnreachedErrors), so its family is not recorded

        @param key the origin pool key
        @param conn the connection
        @param err the error code of the failure
        @param now the current time on the monotonic clock in microseconds
    */
    private recordH3FamilyFailureLocked(string key, HttpClientConnection conn, *string err, int now) {
        if (conn.getProtocol() != "h3" || !H3UnreachedErrors{err}) {
            return;
        }
        Http3ClientConnection h3conn = cast<Http3ClientConnection>(conn);
        # a connection whose QUIC handshake completed reached the server, also if it failed while it set up HTTP/3
        # (issue #5944)
        if (h3conn.isHandshakeComplete()) {
            return;
        }
        *int family = h3conn.getAddressFamily();
        if (!family) {
            return;
        }
        log(LoggerLevel::DEBUG, "%s: HTTP/3 connection %d in address family %d failed without reaching a server "
            "(%s); trying it last for new connections", http_client_msg_key(key), conn.getConnectionId(), family, err);
        h3_failed_families{key}{family} = now + H3FamilyFailureTtl.durationMicroseconds();
    }

    #! Marks the individual credentials that belong only to the target TLS handshake
    private:internal hash<auto> getTlsTarget(hash<auto> url_info) {
        if (!origin_tls_credentials) {
            return url_info;
        }
        hash<UrlInfo> target = <UrlInfo>{"protocol": url_info.protocol, "host": url_info.host, "port": url_info.port};
        if (!client_credential_origins.hasKey(tlsOriginKey(target))) {
            throw "HTTP-CLIENT-CREDENTIAL-ORIGIN-ERROR", "TLS credentials are bound to the configured origins";
        }
        return url_info + {"bound_tls_cert": exists origin_tls_credentials.cert,
            "bound_tls_key": exists origin_tls_credentials.key};
    }

    #! Internal: creates an HTTP/1.1 connection for a request, which belongs to the owner of the manager
    /** The caller evaluates everything that can run code of the manager's creator, such as the proxy authorization, so
        that no such code runs in the step.  The connection belongs to the owner of the manager, whoever's request
        needs it (see @ref ownerStep(); qore#9806)
    */
    private:internal Http1ClientConnection newHttp1Connection(hash<auto> url_info, *hash<auto> proxy_info) {
        hash<auto> target = getTlsTarget(url_info);
        checkConnectionCreation(url_info, proxy_info);
        return needsOwnerCall() ? ownerStep("h1-connection", (target, url_info, proxy_info))
            : makeHttp1Connection(target, url_info, proxy_info);
    }

    #! Internal: creates an HTTP/2 connection for a request; see newHttp1Connection()
    private:internal Http2ClientConnection newHttp2Connection(hash<auto> url_info, *hash<auto> proxy_info,
            bool offer_http11) {
        hash<auto> target = getTlsTarget(url_info);
        checkConnectionCreation(url_info, proxy_info);
        return needsOwnerCall() ? ownerStep("h2-connection", (target, url_info, proxy_info, offer_http11))
            : makeHttp2Connection(target, url_info, proxy_info, offer_http11);
    }

    #! Internal: creates an HTTP/3 connection for a request; see newHttp1Connection()
    private:internal Http3ClientConnection newHttp3Connection(hash<auto> url_info, *list<int> avoid_families) {
        hash<auto> target = getTlsTarget(url_info);
        checkConnectionCreation(url_info);
        return needsOwnerCall() ? ownerStep("h3-connection", (target, url_info, avoid_families))
            : makeHttp3Connection(target, url_info, avoid_families);
    }

    #! Internal: creates an HTTP/1.1 connection with the exemption of the manager's own creations (qore#6981)
    /** Called by newHttp1Connection(), which makes the checks, directly or as a step of @ref ownerStep().  The TLS
        options of the connection are read by methods before the exemption is held, so that no other code runs with it;
        see HttpClientCallerExemption
    */
    private:internal Http1ClientConnection makeHttp1Connection(hash<auto> target, hash<auto> url_info,
            *hash<auto> proxy_info) {
        *int verify_mode = getConnectionVerifyMode(url_info);
        bool accept_all = getConnectionAcceptAll(url_info);
        *SSLCertificate cert = getConnectionClientCert(url_info);
        *SSLPrivateKey key = getConnectionClientKey(url_info);
        *SSLCertificate pinned_cert = getConnectionPinnedCert(url_info);
        HttpClientCallerExemption exemption(owner_pgm_id);
        return new Http1ClientConnection(target, opts.connect_timeout, logger, 1, verify_mode, accept_all, proxy_info,
            cert, key, opts.ssl_ca_file, opts.ssl_ca_path, opts.ssl_trust_store, pinned_cert);
    }

    #! Internal: creates an HTTP/2 connection with the exemption of the manager's own creations (qore#6981)
    /** See makeHttp1Connection()
    */
    private:internal Http2ClientConnection makeHttp2Connection(hash<auto> target, hash<auto> url_info,
            *hash<auto> proxy_info, bool offer_http11) {
        *int verify_mode = getConnectionVerifyMode(url_info);
        bool accept_all = getConnectionAcceptAll(url_info);
        *SSLCertificate cert = getConnectionClientCert(url_info);
        *SSLPrivateKey key = getConnectionClientKey(url_info);
        *SSLCertificate pinned_cert = getConnectionPinnedCert(url_info);
        HttpClientCallerExemption exemption(owner_pgm_id);
        return new Http2ClientConnection(target, opts.connect_timeout, logger, opts.max_streams_per_connection,
            verify_mode, accept_all, proxy_info, cert, key, opts.ssl_ca_file, opts.ssl_ca_path, opts.ssl_trust_store,
            offer_http11, pinned_cert);
    }

    #! Internal: creates an HTTP/3 connection with the exemption of the manager's own creations (qore#6981)
    /** See makeHttp1Connection()
    */
    private:internal Http3ClientConnection makeHttp3Connection(hash<auto> target, hash<auto> url_info,
            *list<int> avoid_families) {
        *int verify_mode = getConnectionVerifyMode(url_info);
        bool accept_all = getConnectionAcceptAll(url_info);
        *SSLCertificate cert = getConnectionClientCert(url_info);
        *SSLPrivateKey key = getConnectionClientKey(url_info);
        *SSLCertificate pinned_cert = getConnectionPinnedCert(url_info);
        HttpClientCallerExemption exemption(owner_pgm_id);
        return new Http3ClientConnection(target, opts.connect_timeout, logger, opts.max_streams_per_connection,
            verify_mode, accept_all, cert, key, opts.ssl_ca_file, opts.ssl_ca_path, opts.ssl_trust_store, NOTHING,
            avoid_families, pinned_cert);
    }

    #! Internal: creates a connection for an explicitly selected or cached protocol
    /** Automatic H3 connections use the happy-eyeballs race. Constructing an
        H3 poll operation alone does not prove that QUIC can complete a handshake.
    */
    private HttpClientConnection createConnection(hash<auto> url_info, string key, string protocol) {
        if (protocol == "h1") {
            log(LoggerLevel::DEBUG, "creating new HTTP/1.1 connection to %s%s", http_client_msg_key(key),
                proxy_info ? sprintf(" via proxy %s:%d", http_client_msg_host(proxy_info.host), proxy_info.port) : "");
            HttpClientConnection conn = newHttp1Connection(url_info, getConnectionProxyInfo(url_info));
            applyTcpUserTimeout(conn);
            return conn;
        }

        if (protocol == "h3") {
            hash<auto> h3_url_info = prepareH3Probe(url_info, key);
            return newHttp3Connection(h3_url_info, getH3AvoidedFamilies(key));
        }

        # Create H2 connection
        log(LoggerLevel::DEBUG, "creating new HTTP/2 connection to %s%s", http_client_msg_key(key),
            proxy_info ? sprintf(" via proxy %s:%d", http_client_msg_host(proxy_info.host), proxy_info.port) : "");
        HttpClientConnection h2 = newHttp2Connection(url_info, getConnectionProxyInfo(url_info),
            opts.protocol == "auto");
        applyTcpUserTimeout(h2);
        return h2;
    }

    #! Internal: apply the configured TCP_USER_TIMEOUT to a connection's socket
    /** Called immediately after construction so the value is in place before
        the I/O thread fires confirmConnected.  No effect on UDP (H3) or
        platforms without \c TCP_USER_TIMEOUT.
    */
    private applyTcpUserTimeout(HttpClientConnection conn) {
        # Qore's timeout type is an int representing milliseconds; pass it
        # directly to setUserTimeout(int).
        if (opts.tcp_user_timeout > 0) {
            try {
                (HttpClientIoSocketAccess::socketOf(conn.getPollOperation())).setUserTimeout(opts.tcp_user_timeout);
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::DEBUG,
                    "TCP_USER_TIMEOUT could not be applied: %s",
                    log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Internal: happy-eyeballs winner selection (H3-preferred), pure / no side effects
    /** Returns the connection that has reached a usable READY state, preferring
        HTTP/3 over HTTP/2 over HTTP/1.1 (the happy-eyeballs preference order).  Returns
        @ref NOTHING if no candidate is ready yet.

        @note Pure: reads only the authoritative C++ connection state
        (@c AbstractHttpPollConnection::isReady()).  It performs no logging,
        caching, closing, or pool mutation — the caller commits the result via
        @ref heCommitWinner().  Shared by the synchronous happy-eyeballs race
        and the async race coordinator so winner semantics are identical.

        @param h3conn the HTTP/3 candidate
        @param h2conn the HTTP/2 candidate (\c NOTHING during the H3-only stagger)
        @param h1conn the HTTP/1.1 candidate (\c NOTHING unless HTTP/2 was refused via ALPN; see
        @ref heStartH1Leg())

        @return the ready connection (H3 preferred), or NOTHING if undecided
    */
    private *HttpClientConnection hePickReady(Http3ClientConnection h3conn,
            *Http2ClientConnection h2conn, *Http1ClientConnection h1conn) {
        if (h3conn.isReady()) {
            return h3conn;
        }
        if (h2conn && h2conn.isReady()) {
            return h2conn;
        }
        if (h1conn && h1conn.isReady()) {
            return h1conn;
        }
        return NOTHING;
    }

    #! Internal: commits a happy-eyeballs winner — close losers, cache protocol, log
    /** Mirrors the synchronous race's commit points (former inline blocks at the
        H3-within-stagger / H3-won / H2-won decision sites).  The losers (every
        other candidate that exists) are closed first so they are never
        pool-inserted, then the winning protocol is cached under @c pool_lock.

        An HTTP/1.1 winner is cached as @c "h1" also when the HTTP/3 candidate was
        still connecting: HTTP/1.1 is started only after the endpoint refused
        HTTP/2 via ALPN, and HTTP/3 lost the race to it as it loses to HTTP/2 when
        @c "h2" is cached; both are re-raced after their re-probe intervals
        (@ref H1_REPROBE_INTERVAL, @ref H3_REPROBE_INTERVAL).

        @param winner the connection that won the race (H3, H2 or H1)
        @param h3conn the HTTP/3 candidate from the race
        @param h2conn the HTTP/2 candidate (\c NOTHING during the H3-only stagger)
        @param h1conn the HTTP/1.1 candidate (\c NOTHING unless HTTP/2 was refused via ALPN)
        @param key the endpoint key of the pool

        @note Shared by the synchronous race and the async race coordinator so
        the winner/cache/close semantics are byte-identical between paths.
    */
    private heCommitWinner(HttpClientConnection winner, Http3ClientConnection h3conn,
            *Http2ClientConnection h2conn, *Http1ClientConnection h1conn, string key) {
        # the messages are passed on at the end, so that no error of the logger leaves a loser open or loses the winner
        HttpClientDeferredLog::enter();
        on_exit HttpClientDeferredLog::leave();
        string proto = winner.getProtocol();
        if (proto == "h1") {
            log(LoggerLevel::DEBUG, "happy eyeballs: h1 won for %s after HTTP/2 was refused via ALPN (HTTP/3 %s)",
                http_client_msg_key(key), heSettled(h3conn) ? "failed" : "still connecting");
        } else {
            log(LoggerLevel::DEBUG, "happy eyeballs: %s won for %s", proto, http_client_msg_key(key));
        }
        # the race succeeded, so nothing reports the error of a TCP candidate that failed before HTTP/3 won: it is kept
        # for the error of a request on a winner that ends before it served one (qore#9096); read before the losers
        # are closed, which records an error as well
        if (proto == "h3") {
            foreach *HttpClientConnection conn in ((h1conn, h2conn)) {
                if (conn && heSettled(conn) && (*hash<auto> leg_err = conn.getPollOperation().getError())) {
                    HttpClientIoSocketAccess::setFailedLegError(winner, leg_err);
                    break;
                }
            }
        }
        # Close the losers before the winner is pool-inserted.  H3 is the only
        # candidate during the stagger phase, so there is no loser to close then.
        list<HttpClientConnection> losers = ();
        foreach *HttpClientConnection conn in ((h3conn, h2conn, h1conn)) {
            if (conn && conn !== winner) {
                push losers, conn;
            }
        }
        closeRecorded(losers, "it lost the protocol race (happy eyeballs)");
        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            cacheProtocol(key, proto);
        }
    }

    #! Internal: closes the given candidates of a happy-eyeballs race, ignoring errors
    /** @param h3conn the HTTP/3 candidate, if any
        @param h2conn the HTTP/2 candidate, if any
        @param h1conn the HTTP/1.1 candidate, if any
    */
    private static heCloseLegs(*Http3ClientConnection h3conn, *Http2ClientConnection h2conn,
            *Http1ClientConnection h1conn) {
        # a cleanup, also of a race that a cancellation ended: it completes with a pending cancellation of the thread
        # deferred, as the loop and the locks of the connections are cancellation points, and a candidate left open
        # would otherwise stay connected outside the pool (qore#8891)
        defer_thread_cancel(\HttpClientConnectionManager::heCloseLegsIntern(), h3conn, h2conn, h1conn);
    }

    #! Internal: closes the given candidates of a happy-eyeballs race; see @ref heCloseLegs()
    private static heCloseLegsIntern(*Http3ClientConnection h3conn, *Http2ClientConnection h2conn,
            *Http1ClientConnection h1conn) {
        foreach *HttpClientConnection conn in ((h3conn, h2conn, h1conn)) {
            if (conn) {
                # a static method: the reason is the connection's own, not the manager's history
                try { conn.setCloseReason("its protocol race (happy eyeballs) was abandoned"); } catch () {}
                try { conn.close(); } catch () {}
            }
        }
    }

    #! Internal: True if a race candidate has an outcome: it is no longer connecting
    /** @param conn the candidate

        @return @ref True if the connection is ready, draining or closed
    */
    private static bool heSettled(HttpClientConnection conn) {
        return conn.getConnectionState() != HttpClientConnectionState::Connecting;
    }

    #! Internal: True if an H2 leg error is a definitive refusal of HTTP/2 over TLS
    /** Only @c HTTP2-ALPN-ERROR qualifies.  It is raised after both the TCP
        connection and the TLS handshake have succeeded, when the server either
        selected a protocol other than @c "h2" or did not negotiate ALPN at all
        — a statement about the endpoint itself, and the only H2 error that
        justifies remembering "this host cannot do HTTP/2".

        Every other H2 error is about <i>this attempt</i>, not about the
        endpoint's capabilities: @c HTTP2-ABORT is what a deliberately closed
        connection reports (including the losing leg of a happy-eyeballs race
        that H3 just won), and @c HTTP2-EMPTY-READ, @c HTTP2-CONNECTION-CLOSED
        and the generic @c HTTPCLIENT-CONNECT-ERROR can all be transient.
        Treating those as capability signals would pin a perfectly good
        HTTP/3 or HTTP/2 host to HTTP/1.1 — which is why this predicate is
        deliberately narrower than @ref isH2cIncompatible().

        Pure (no I/O, no side effects) and static so the decision rule can be
        unit-tested directly.

        @param h2_err the H2 leg's poll-operation error hash (may be @ref NOTHING)

        @return @ref True only for a definitive ALPN refusal
    */
    static bool isDefinitiveH2AlpnRefusal(*hash<auto> h2_err) {
        return h2_err.err == "HTTP2-ALPN-ERROR";
    }

    #! Returns @ref True if @a ex is a definitive refusal of HTTP/2 via ALPN (qore#10094)
    static bool isDefinitiveH2AlpnRefusalException(hash<ExceptionInfo> ex) {
        return ex.err == "HTTP2-ALPN-ERROR"
            || (ex.err == "HTTPCLIENT-CONNECT-ERROR" && ex.arg.typeCode() == NT_HASH
                && isDefinitiveH2AlpnRefusal(ex.arg));
    }

    #! Internal: handles a single uncounted HTTP/1.1 fallback after an ALPN refusal in auto mode (qore#10094)
    private bool handleUncountedAlpnFallback(string url, *HttpClientStreamHandle stream, hash<ExceptionInfo> ex,
            reference<bool> alpn_fallback_done) {
        if (alpn_fallback_done || opts.protocol != "auto" || !isDefinitiveH2AlpnRefusalException(ex)
                || (stream && stream.wasConnectionReady())) {
            return False;
        }
        alpn_fallback_done = True;
        {
            # also if the logger throws in the call: the failed connection must leave the pool
            on_exit evictDeadConnections(url);
            handleProtocolFallback(url, ex.err, ex.arg, stream);
        }
        log(LoggerLevel::DEBUG, "%s refused HTTP/2 via ALPN, falling back to HTTP/1.1 without using a retry",
            http_client_diagnostic_target(get_masked_url(url)));
        return True;
    }

    #! Internal: connects HTTP/2 in auto mode (proxy, HTTP/3 disabled, or cached h2) and falls back to HTTP/1.1 on ALPN refusal
    /** Ensures @ref acquireStream() and requests with \c max_request_retries set to 0 fall back to HTTP/1.1
        through a proxy (or whenever HTTP/3 is not raced) just as the happy-eyeballs path does, without consuming
        a retry (qore#10094).
    */
    private HttpClientConnection createConnectionAutoH2(hash<auto> url_info, string key, *int deadline) {
        Http2ClientConnection h2conn = cast<Http2ClientConnection>(createConnection(url_info, key, "h2"));
        bool returned_h2 = False;
        on_error {
            if (!returned_h2) {
                heCloseLegs(NOTHING, h2conn);
            }
        }
        h2conn.setControllerRef(controller);
        h2conn.setManagerContext(self, key);
        submitConnectionToController(key, h2conn);

        EventNotifier h2_notifier = ownerStep("notifier");
        h2conn.registerReadyNotifier(notifier: h2_notifier);

        int race_deadline = clock_get_monotonic_us() + (opts.connect_timeout + AsyncQueueSafetyGraceMs) * 1000;
        while (True) {
            if (h2conn.isReady()) {
                {
                    RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                    on_exit HttpClientDeferredLog::writeUnlock(al);
                    if (!protocol_cache.hasKey(key) || protocol_cache{key} != "h2") {
                        cacheProtocol(key, "h2");
                    }
                }
                returned_h2 = True;
                return h2conn;
            }
            if (heH2RefusedViaAlpn(h2conn)) {
                heCloseLegs(NOTHING, h2conn);
                {
                    RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                    on_exit HttpClientDeferredLog::writeUnlock(al);
                    cacheProtocol(key, "h1");
                }
                log(LoggerLevel::DEBUG, "%s refused HTTP/2 via ALPN, falling back to HTTP/1.1",
                    http_client_msg_key(key));
                return createConnection(url_info, key, "h1");
            }
            if (heSettled(h2conn)) {
                # as in heRunRace(): a state can have changed after it was read above
                if (h2conn.isReady() || heH2RefusedViaAlpn(h2conn)) {
                    continue;
                }
                if (h2conn.getConnectionState() == HttpClientConnectionState::Draining) {
                    heCloseLegs(NOTHING, h2conn);
                    throw "HTTPCLIENT-STATE-ERROR", sprintf("connection %d to %s is draining (the server ended it "
                        "with GOAWAY) before the request could use it; the request was not sent",
                        h2conn.getConnectionId(), http_client_msg_key(key)), {"request_sent": False};
                }
                *hash<auto> h2_err = heSettledLegError(h2conn, h2conn.getPollOperation().getError(), "H2",
                    "HTTP2-CLOSED");
                heCloseLegs(NOTHING, h2conn);
                if (http_is_terminal_connection_error(h2_err)) {
                    throw h2_err.err, h2_err.desc, h2_err;
                }
                throw "HTTPCLIENT-CONNECT-ERROR", sprintf("%s: %s", h2_err.err ?? "UNKNOWN",
                    h2_err.desc ?? "unknown"), h2_err;
            }
            int now = clock_get_monotonic_us();
            if (deadline && now >= deadline) {
                heCloseLegs(NOTHING, h2conn);
                throwAcquireTimeout(key, "the HTTP/2 connection did not connect in time");
            }
            if (now >= race_deadline) {
                heCloseLegs(NOTHING, h2conn);
                throw "HTTPCLIENT-TIMEOUT", sprintf("timed out connecting to %s", http_client_msg_key(key));
            }
            if (shutdown) {
                heCloseLegs(NOTHING, h2conn);
                throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
            }
            int remaining = ceilMs(race_deadline - now);
            if (deadline) {
                remaining = min(remaining, ceilMs(deadline - now));
            }
            waitForCandidates(h2_notifier, remaining, remaining + AsyncQueueSafetyGraceMs);
            h2_notifier.acknowledge();
        }
    }

    #! Internal: True if the HTTP/2 candidate of a race ended with a definitive refusal of HTTP/2 via ALPN
    /** Then the endpoint speaks HTTP/1.1 over TLS, which the race starts at once (see @ref heStartH1Leg()).

        @param h2conn the HTTP/2 candidate

        @return @ref True if the candidate is no longer connecting and its error is a definitive ALPN refusal (see
        @ref isDefinitiveH2AlpnRefusal())
    */
    private static bool heH2RefusedViaAlpn(Http2ClientConnection h2conn) {
        return heSettled(h2conn) && isDefinitiveH2AlpnRefusal(h2conn.getPollOperation().getError());
    }

    #! Internal: starts the HTTP/1.1 candidate of a happy-eyeballs race once the endpoint refused HTTP/2 via ALPN
    /** Some HTTPS servers complete the TLS handshake but select HTTP/1.1 or no protocol at all with ALPN (some
        Amazon S3 endpoints and Salesforce's OAuth2 token endpoint, for example), so HTTP/1.1 is the only protocol
        they speak over TCP.
        The race starts it as soon as the HTTP/2 candidate reports that refusal (see @ref heH2RefusedViaAlpn()),
        without waiting for the HTTP/3 candidate, whose handshake may only end with its connect timeout when the
        network drops UDP datagrams silently, and races it against HTTP/3: the first candidate that connects wins
        (RFC 8305 section 5: the next attempt is started as soon as the previous one fails).

        The connection is submitted to the I/O controller here, as the other candidates are; the caller registers
        its readiness notifier.

        @param url_info parsed URL info of the target
        @param key the endpoint key of the pool

        @return the new HTTP/1.1 candidate, connecting
    */
    private Http1ClientConnection heStartH1Leg(hash<auto> url_info, string key) {
        log(LoggerLevel::DEBUG, "happy eyeballs: %s refused HTTP/2 via ALPN; starting HTTP/1.1 alongside HTTP/3",
            http_client_msg_key(key));
        Http1ClientConnection h1conn = cast<Http1ClientConnection>(createConnection(url_info, key, "h1"));
        try {
            h1conn.setControllerRef(controller);
            h1conn.setManagerContext(self, key);
            submitConnectionToController(key, h1conn);
        } catch (hash<ExceptionInfo> ex) {
            closeRecorded((h1conn,), sprintf("it could not be submitted to the I/O controller: %s",
                log_get_masked_exception_summary(ex)));
            rethrow;
        }
        return h1conn;
    }

    #! Internal: builds the happy-eyeballs connect-error description from the errors of the race's legs
    /** Pure formatter (no I/O, no side effects) so the message construction can
        be unit-tested directly and shared by every happy-eyeballs terminal-error
        site.

        Happy eyeballs races H3 (QUIC/UDP) and H2 (TCP/TLS) in parallel, and H1
        (TCP/TLS) once the server refused HTTP/2 via ALPN; when the
        terminal error path is reached no leg has become ready, so
        the message must report every underlying reason.  Reporting only one — the
        historical @code h2_err.desc ?? h3_err.desc @endcode — made a
        total-endpoint outage look like a QUIC-specific problem whenever the H2
        leg's error hash carried no @c desc: the message fell through to the
        H3/QUIC handshake-timeout text and silently hid that TCP had also been
        tried and had also failed.

        Each present leg contributes a labelled reason (its @c desc, falling back
        to its @c err, then to a placeholder).  A leg whose error is
        @ref NOTHING — e.g. a still-pending candidate when the race's wait bound
        expired, or an H1 leg that was never started — is omitted rather than
        reported as a spurious failure.

        @param h3_err the H3/QUIC poll-op error (may be @ref NOTHING)
        @param h2_err the H2/TCP poll-op error (may be @ref NOTHING)
        @param key the endpoint key of the pool
        @param h1_err the H1/TCP poll-op error (may be @ref NOTHING)

        @return a user-friendly @code could not connect to <key>[: <reasons>] @endcode
        string, where \c reasons is the "; "-joined set of present, labelled legs
    */
    static string heBuildConnectErrorDesc(*hash<auto> h3_err, *hash<auto> h2_err, string key,
            *hash<auto> h1_err) {
        list<string> reasons = ();
        if (h3_err) {
            reasons += sprintf("H3/QUIC: %s", h3_err.desc ?? h3_err.err ?? "no error reported");
        }
        if (h2_err) {
            reasons += sprintf("H2/TCP: %s", h2_err.desc ?? h2_err.err ?? "no error reported");
        }
        if (h1_err) {
            reasons += sprintf("H1/TCP: %s", h1_err.desc ?? h1_err.err ?? "no error reported");
        }
        string desc = sprintf("could not connect to %s", http_client_msg_key(key));
        if (reasons) {
            desc += ": " + reasons.join("; ");
        }
        return desc;
    }

    #! Internal: returns the error of a race candidate, or a stand-in for a candidate that settled without one
    /** A candidate that is no longer connecting has an error: when it has none, the connection left the connecting
        state without recording why (issue #6970), which is a defect of the connection.  It is reported with the
        reason "closed without an error", and in a debug build it is also an assertion failure
        (\c ASSERTION-ERROR), so that the defect is not hidden; a test that makes a candidate report no error with
        the debug hook dbg_http3_client_hide_error() is exempt.

        @param conn the candidate
        @param err the candidate's error, if it has one
        @param what the name of the protocol, for the assertion
        @param code the error code of the stand-in

        @return the candidate's error, or the stand-in if it settled without one; NOTHING if it is still connecting
    */
    private static *hash<auto> heSettledLegError(HttpClientConnection conn, *hash<auto> err, string what,
            string code) {
        if (err || !heSettled(conn)) {
            return err;
        }
        @debug {
            if (!(what == "H3" && Option::HAVE_LIBRARY_DEBUGGING
                    && call_function("dbg_http3_client_error_hidden"))) {
                @assert(False);
            }
        }
        return {"err": code, "desc": "closed without an error"};
    }

    #! Internal: builds and throws the happy-eyeballs connect error, closing every candidate
    /** Exact behavior of the synchronous race's terminal error path: collect the
        underlying poll-op errors of the candidates, close them, and throw a
        user-friendly error.  It is reached when no candidate connected:
        the race does not end on one candidate's failure but waits for the other
        ones' own outcomes, so the most specific error of all is reported.  If the
        TCP attempt (H1 if it was started, else H2) reported \c SOCKET-CONNECT-ERROR, the underlying error is
        propagated (it is deliberately NOT in @ref isConnectionError(), so the
        request retry loop does not retry it); otherwise
        \c HTTPCLIENT-CONNECT-ERROR is thrown.

        The description reports every failed leg (not just one), so a message can
        no longer surface the H3/QUIC handshake timeout while silently hiding that
        the TCP attempts also failed.

        A denial of the @ref sandboxing "sandbox" or a refused server certificate is
        reported as it is, as for a connection that is not raced (see
        @ref HttpClientConnection::waitForReady()), whatever the other protocols'
        failures, so that it is neither retried nor hidden: a denial if any protocol
        was denied, else a certificate refusal; the error of a TCP connection (HTTP/1.1, then HTTP/2) if more than
        one protocol was refused.

        @param h3conn the HTTP/3 candidate (closed here)
        @param h2conn the HTTP/2 candidate (closed here)
        @param h1conn the HTTP/1.1 candidate, if HTTP/2 was refused via ALPN (closed here)
        @param key the endpoint key of the pool

        @throw NETWORK-ACCESS-DENIED the sandbox denied a protocol's connection; the argument is the connection's
        error
        @throw FILESYSTEM-ACCESS-DENIED the sandbox denied the file of a protocol's UNIX domain socket
        @throw SOCKET-SSL-ERROR a protocol refused the server certificate; the error of a TCP connection if more than
        one refused it; the argument is the connection's error, with \c ssl_verify_error in its \c arg key
        @throw SOCKET-CONNECT-ERROR the TCP connection of HTTP/1.1 or HTTP/2 was refused and no other protocol
        connected either
        @throw HTTPCLIENT-CONNECT-ERROR no protocol connected, or the server refused the client's certificate (the
        argument is the connection's error then, with \c ssl_alert in its \c arg key); otherwise, the argument has the
        \c err and \c desc of the error of the HTTP/1.1 connection, else of the HTTP/2 connection, else of the HTTP/3
        connection: the first one that reported an error, as for a connection that is not raced
    */
    private heThrowConnectError(Http3ClientConnection h3conn, Http2ClientConnection h2conn,
            *Http1ClientConnection h1conn, string key) {
        *hash<auto> h3_err = h3conn.getPollOperation().getError();
        *hash<auto> h2_err = h2conn.getPollOperation().getError();
        *hash<auto> h1_err = h1conn ? h1conn.getPollOperation().getError() : NOTHING;
        # a leg that is no longer connecting has an error: one that settled without it (closed before it
        # connected, for example) is reported as such, instead of being left out of the description as if it was
        # still pending (issue #6970); read before the legs are closed, which settles them
        h3_err = heSettledLegError(h3conn, h3_err, "H3", "HTTP3-CLOSED");
        h2_err = heSettledLegError(h2conn, h2_err, "H2", "HTTP2-CLOSED");
        if (h1conn) {
            h1_err = heSettledLegError(h1conn, h1_err, "H1", "HTTP1-CLOSED");
        }
        heCloseLegs(h3conn, h2conn, h1conn);

        # a sandbox denial or a refused certificate is never retried and never hidden behind another protocol's
        # failure
        foreach *hash<auto> err in ((h1_err, h2_err, h3_err)) {
            if (http_is_sandbox_denial(err)) {
                throw err.err, err.desc, err;
            }
        }
        foreach *hash<auto> err in ((h1_err, h2_err, h3_err)) {
            if (http_is_certificate_refusal(err) || http_is_client_certificate_refusal(err)) {
                http_throw_terminal_connection_error(err);
            }
        }

        # Build a user-friendly error message reporting every leg's underlying
        # failure reason (see heBuildConnectErrorDesc()).  Reporting only one
        # (the historical "h2_err.desc ?? h3_err.desc") made a total-endpoint
        # outage look like a QUIC-specific problem whenever the H2 (TCP) leg's
        # error carried no "desc" — the message then showed only the H3/QUIC
        # handshake-timeout text even though TCP had been tried and had also
        # failed.  Surfacing all of them makes it clear the happy-eyeballs race
        # attempted (and lost) every protocol.
        string desc = heBuildConnectErrorDesc(h3_err, h2_err, key, h1_err);

        # If a TCP attempt reported SOCKET-CONNECT-ERROR, the port is
        # refused at the kernel level (ECONNREFUSED or similar), and HTTP/3 has
        # failed as well — retrying via the outer isConnectionError loop would
        # just repeat them.  Propagate the underlying SOCKET-CONNECT-ERROR, which
        # is NOT in isConnectionError(), so the retry loop does not retry it.  An
        # H1 leg is only started after HTTP/2's TCP connection and TLS handshake
        # succeeded, so at most one of the two reports it.
        foreach *hash<auto> err in ((h1_err, h2_err)) {
            if (err.err == "SOCKET-CONNECT-ERROR") {
                throw err.err, desc;
            }
        }

        throw "HTTPCLIENT-CONNECT-ERROR", desc, h1_err ?? h2_err ?? h3_err;
    }

    #! Internal: happy eyeballs parallel H3 + H2 connection race
    /** Tries H3 (QUIC/UDP) and H2 (TCP/TLS) in parallel. H3 starts first;
        if it doesn't connect within the stagger delay, H2 starts alongside.
        If the server refuses HTTP/2 via ALPN, H1 (TCP/TLS) is started at once and
        races against H3 (see @ref heStartH1Leg()).
        The first connection to become ready wins; the losers are cancelled.  The
        race ends early only on a success: when one candidate fails, the other
        ones' own outcomes, bounded by their own connect timeouts, are awaited, so a
        server that receives one protocol only is reached, and the most specific
        error of all is reported when none connects (see
        @ref heThrowConnectError()).  Every candidate that does not win is closed,
        also when the race ends with an exception.

        @param url_info parsed URL info
        @param key the endpoint key of the pool
        @param deadline the time by which the race must end for the caller, if any, on the monotonic clock in
        microseconds (#6429); when it passes first, the race goes on in the background, bounded by the candidates'
        connect timeouts, and its winner is pooled for later requests (see @ref heHandOverRace()), and
        \c HTTPCLIENT-TIMEOUT is raised
        @param claim the caller's claim of the creation of the key (see @ref creating), which a race that goes on in
        the background takes over
        @param handed_over set to @ref True if the race went on in the background, which then owns \a claim
        @return the winning connection (H3, H2 or H1)

        @throw HTTPCLIENT-SHUTDOWN the connection manager is shutting down
        @throw HTTPCLIENT-TIMEOUT \a deadline passed before a candidate connected
    */
    private HttpClientConnection createConnectionHappyEyeballs(hash<auto> url_info, string key, *int deadline,
            int claim = 0, *reference<bool> handed_over) {
        # Stagger delay: H3 gets a head start before H2 begins
        int HappyEyeballsStaggerMs = 100;

        log(LoggerLevel::DEBUG, "happy eyeballs: starting H3 + H2 race for %s", http_client_msg_key(key));

        # the timings of the waits of the race, for the argument of a timeout (qore#7694)
        int race_start_us = clock_get_monotonic_us();
        list<hash<auto>> stages = ();

        hash<auto> h3_url_info = prepareH3Probe(url_info, key);

        # Create H3 connection (non-blocking — constructor sets up QUIC poll op)
        *Http3ClientConnection h3conn;
        try {
            h3conn = newHttp3Connection(h3_url_info, getH3AvoidedFamilies(key));
            h3conn.setControllerRef(controller);
            h3conn.setManagerContext(self, key);
            submitConnectionToController(key, h3conn);
        } catch (hash<ExceptionInfo> ex) {
            # a connection that was created but could not be submitted is not left open, also if the logger throws
            heCloseLegs(h3conn);
            log(LoggerLevel::DEBUG, "happy eyeballs: H3 creation for %s failed (%s), using H2",
                http_client_msg_key(key), log_get_masked_exception_summary(ex));
            # H3 not available — just return H2
            {
                RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                on_exit HttpClientDeferredLog::writeUnlock(al);
                cacheProtocol(key, "h2");
            }
            return createConnection(url_info, key, "h2");
        }

        # The other candidates, once started; every candidate that does not win is closed, also when an exception
        # ends the race (the winner is returned, and heThrowConnectError() closes them all before it throws), unless
        # the race was handed over to the background
        *Http2ClientConnection h2conn;
        *Http1ClientConnection h1conn;
        handed_over = False;
        on_error {
            if (!handed_over) {
                heCloseLegs(h3conn, h2conn, h1conn);
            }
        }

        # Wait for H3 with stagger timeout using poll on the connection's notifier
        EventNotifier h3_notifier = ownerStep("notifier");
        bool h3_queued = h3conn.registerReadyNotifier(notifier: h3_notifier);
        if (!h3_queued) {
            # Already decided (ready or failed)
            *HttpClientConnection w = hePickReady(h3conn);
            if (w) {
                heCommitWinner(w, h3conn, NOTHING, NOTHING, key);
                return w;
            }
            # H3 failed immediately — fall through to start H2
        } else {
            # Drive the stagger wait via the I/O controller — no handler-thread
            # Socket::poll() syscall.  The NotifierPollOperation submits a
            # SOCK_POLLIN watch on the notifier's fd; the I/O thread wakes us via
            # the returned Queue on signal or timeout.  waitForNotifier returns
            # False on timeout; in either case we still acknowledge() to drain
            # the fd (matches the former Socket::poll pattern) and then check
            # isReady() for the authoritative state.
            #
            # Pass an explicit Queue-level safety bound (connect_timeout + 30s
            # grace) so a lost controller completion can never strand this
            # call on a critical path forever; the controller's own per-op
            # timeout (<= connect_timeout) always wins in healthy operation.
            # The stagger is bounded by the caller's deadline as well (#6429); when it has passed, HTTP/2 is still
            # started, so that the race handed over to the background races both protocols.
            int stagger_ms = HappyEyeballsStaggerMs;
            if (deadline) {
                stagger_ms = min(stagger_ms, ceilMs(deadline - clock_get_monotonic_us()));
            }
            int wait_start_us = clock_get_monotonic_us();
            bool signaled = waitForCandidates(h3_notifier, stagger_ms,
                opts.connect_timeout + AsyncQueueSafetyGraceMs);
            heNoteWait(\stages, key, "h3-stagger", stagger_ms, wait_start_us, race_start_us, signaled);
            h3_notifier.acknowledge();
            *HttpClientConnection w = hePickReady(h3conn);
            if (w) {
                heCommitWinner(w, h3conn, NOTHING, NOTHING, key);
                return w;
            }
        }

        # closeAll() can have ended the wait: no candidate is started for a manager that is closed
        if (shutdown) {
            throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
        }

        # H3 didn't connect yet — start H2 in parallel
        log(LoggerLevel::DEBUG, "happy eyeballs: starting H2 for %s (H3 still pending)", http_client_msg_key(key));
        h2conn = newHttp2Connection(url_info, getConnectionProxyInfo(url_info), opts.protocol == "auto");
        applyTcpUserTimeout(h2conn);
        h2conn.setControllerRef(controller);
        h2conn.setManagerContext(self, key);
        submitConnectionToController(key, h2conn);

        # Race: register the notifier on every candidate; it is signaled when any of them settles
        EventNotifier race_notifier = ownerStep("notifier");
        h3conn.registerReadyNotifier(notifier: race_notifier);
        h2conn.registerReadyNotifier(notifier: race_notifier);

        # The race ends early only on a success.  When one candidate fails, the other ones' own outcomes are awaited:
        # a server can receive one protocol only (HTTP/3 only, with nothing accepting TCP connections, for example),
        # and a certificate refusal or a sandbox denial of another candidate must not be hidden behind a plain
        # connection error (see heThrowConnectError()).  Each candidate is bounded by its own connect timeout; the
        # wait is bounded too, in case an outcome is not signaled.
        int race_deadline = clock_get_monotonic_us() + (opts.connect_timeout + AsyncQueueSafetyGraceMs) * 1000;
        bool expired = False;
        *HttpClientConnection w = heRunRace(url_info, key, h3conn, h2conn, \h1conn, race_notifier, \race_deadline,
            deadline, \expired, claim, \stages, race_start_us);
        if (w) {
            return w;
        }
        if (expired) {
            # the deadline belongs to the request, not to the connection: the race goes on in the background, and
            # its winner is pooled for later requests (#6429)
            log(LoggerLevel::DEBUG, "happy eyeballs: the request's time for %s ran out in the race; the race goes on "
                "in the background", http_client_msg_key(key));
            # the background race owns the claim from here on, whether or not it could be watched
            handed_over = True;
            # while HTTP/3 still connects, the error of the TCP connection of the race is the reason that no other
            # protocol was used (qore#9096); read before the race is handed over, as its end closes the losers, which
            # records an error as well
            *hash<auto> leg_error = heGetTcpError(h2conn, h1conn);
            heHandOverRace(url_info, key, h3conn, h2conn, h1conn, race_notifier, race_deadline, claim);
            log(LoggerLevel::DEBUG, "happy eyeballs: handed the race for %s over to the background",
                http_client_msg_key(key));
            throwAcquireTimeout(key, "no protocol connected in the happy-eyeballs race", {
                "stages": stages,
                "total_ms": (clock_get_monotonic_us() - race_start_us) / 1000,
            }, leg_error);
        }

        # No candidate connected: collect error details, clean up all of them, and throw
        heThrowConnectError(h3conn, h2conn, h1conn, key);
    }

    #! Internal: waits for a candidate of a race to settle, unless closeAll() on a callback worker ends the wait
    /** @param notifier the notifier that the candidates signal
        @param timeout_ms the most to wait in milliseconds
        @param safety_ms see AsyncSocketIo::AsyncSocketIoController::waitForNotifier()

        @return @ref True if the notifier was signaled
    */
    private bool waitForCandidates(EventNotifier notifier, int timeout_ms, int safety_ms) {
        # the manager can be deleted when the wait is over
        HttpClientRaceWaits waits = race_waits;
        *string id;
        on_exit if (id) {
            waits.end(id);
        }
        return controller.waitForNotifier(notifier, timeout_ms, safety_ms, sub (code<nothing()> end_wait) {
            id = waits.add(end_wait);
        });
    }

    #! Internal: records the timing of one wait of a happy-eyeballs race, and logs a wait that overran (qore#7694)
    /** The controller delivers the timeout of the wait's operation at once; a wait that took much longer than asked
        means that the controller delivered it late, or that its safety bound ended the wait (the controller logs that
        too).  The timings are in the argument of the timeout that the race may end with.

        @param stages the timings of the waits of the race
        @param key the endpoint key of the pool
        @param stage the name of the wait
        @param asked_ms the time the wait was asked to take in milliseconds
        @param wait_start_us the start of the wait on the monotonic clock in microseconds
        @param race_start_us the start of the race on the monotonic clock in microseconds
        @param signaled the result of the wait (@ref True if the notifier was signaled in time)
    */
    private heNoteWait(reference<list<hash<auto>>> stages, string key, string stage, int asked_ms, int wait_start_us,
            int race_start_us, bool signaled) {
        int now = clock_get_monotonic_us();
        int took_ms = (now - wait_start_us) / 1000;
        stages += {
            "stage": stage,
            "start_ms": (wait_start_us - race_start_us) / 1000,
            "asked_ms": asked_ms,
            "took_ms": took_ms,
            "signaled": signaled,
        };
        if (took_ms > asked_ms + HappyEyeballsLateWaitMs) {
            log(LoggerLevel::WARN, "happy eyeballs: the %s wait for %s took %d ms, %d ms were asked: the I/O "
                "controller delivered the timeout late", stage, http_client_msg_key(key), took_ms, asked_ms);
        }
    }

    #! Internal: runs a synchronous happy-eyeballs race until a candidate wins, all of them settle, or a bound passes
    /** @param url_info parsed URL info
        @param key the endpoint key of the pool
        @param h3conn the HTTP/3 candidate
        @param h2conn the HTTP/2 candidate
        @param h1conn the HTTP/1.1 candidate, started here when the server refuses HTTP/2 via ALPN
        @param race_notifier signaled when a candidate settles
        @param race_deadline the bound of the race on the monotonic clock in microseconds; extended when the HTTP/1.1
        candidate starts
        @param deadline the caller's deadline on the monotonic clock in microseconds, if any
        @param expired set to @ref True if \a deadline passed before an outcome
        @param claim the creation claim of the race, which identifies it in @ref bg_races if it goes on in the
        background
        @param stages the timings of the waits of the race, to which each wait is added (see heNoteWait())
        @param race_start_us the start of the race on the monotonic clock in microseconds

        @return the committed winner, or @ref nothing if no candidate won (all of them settled, the race's bound
        passed, the caller's deadline passed, or the manager is shutting down)
    */
    private *HttpClientConnection heRunRace(hash<auto> url_info, string key, Http3ClientConnection h3conn,
            Http2ClientConnection h2conn, reference<*Http1ClientConnection> h1conn, EventNotifier race_notifier,
            reference<int> race_deadline, *int deadline, reference<bool> expired, int claim,
            reference<list<hash<auto>>> stages, int race_start_us) {
        while (True) {
            *HttpClientConnection w = hePickReady(h3conn, h2conn, h1conn);
            if (w) {
                heCommitWinner(w, h3conn, h2conn, h1conn, key);
                return w;
            }
            # The server refused HTTP/2 via ALPN, so it speaks HTTP/1.1 over TCP: HTTP/1.1 is started at once and
            # raced against HTTP/3, instead of waiting for HTTP/3's outcome first, which takes its connect timeout
            # when the network drops UDP datagrams silently
            if (!h1conn && heH2RefusedViaAlpn(h2conn)) {
                h1conn = heStartH1Leg(url_info, key);
                h1conn.registerReadyNotifier(notifier: race_notifier);
                heNoteBackgroundH1Leg(claim, h1conn);
                # the new candidate is bounded by its own connect timeout
                race_deadline = clock_get_monotonic_us() + (opts.connect_timeout + AsyncQueueSafetyGraceMs) * 1000;
                # its state is read before the next wait, so an outcome it reached already is not missed
                continue;
            }
            if (heSettled(h3conn) && heSettled(h2conn) && (!h1conn || heSettled(h1conn))) {
                # a state can have changed after it was read above: a candidate that became ready is the winner, and
                # HTTP/1.1 is started if the server refused HTTP/2 via ALPN since then
                if (hePickReady(h3conn, h2conn, h1conn) || (!h1conn && heH2RefusedViaAlpn(h2conn))) {
                    continue;
                }
                return;
            }
            int now = clock_get_monotonic_us();
            # the caller's deadline ends the caller's part of the race (#6429)
            if (deadline && now >= deadline) {
                expired = True;
                return;
            }
            if (now >= race_deadline) {
                log(LoggerLevel::DEBUG, "happy eyeballs: no outcome of the race for %s in time",
                    http_client_msg_key(key));
                return;
            }
            if (shutdown) {
                return;
            }
            int remaining = ceilMs(race_deadline - now);
            if (deadline) {
                remaining = min(remaining, ceilMs(deadline - now));
            }
            # Async wait via the I/O controller (replaces a handler-thread
            # Socket::poll syscall).  See the h3_notifier path above; the
            # explicit Queue-level safety bound is the same belt-and-suspenders
            # guard against a lost controller completion.
            int wait_start_us = clock_get_monotonic_us();
            bool signaled = waitForCandidates(race_notifier, remaining, remaining + AsyncQueueSafetyGraceMs);
            heNoteWait(\stages, key, "race", remaining, wait_start_us, race_start_us, signaled);
            race_notifier.acknowledge();
        }
    }

    #! Internal: hands a synchronous happy-eyeballs race whose caller's deadline passed over to the I/O controller
    /** No thread is started (the module does no thread control): the race's notifier is watched by an operation on
        the async I/O controller (@ref HttpClientRaceWatchOperation), whose completion callback, on a callback worker
        of the controller, takes one step of the race (@ref heStepBackgroundRace()) and watches the notifier again
        until the race ends.  The race keeps the caller's claim of the key's creation (see @ref bg_races) until it
        ends; it is counted in @ref in_flight, so that @ref closeAll() waits for it, and @ref closeAll() closes its
        candidates, which signals the notifier, so that the race ends at once.

        The caller no longer releases the claim once it has handed the race over, so the handover runs with a pending
        cancellation of the thread deferred: a cancellation raised by its locks would leave the claim to a race that
        was never registered, and nothing would release it (qore#8891).  The handover does not wait for the network.
    */
    private heHandOverRace(hash<auto> url_info, string key, Http3ClientConnection h3conn, Http2ClientConnection h2conn,
            *Http1ClientConnection h1conn, EventNotifier race_notifier, int race_deadline, int claim) {
        defer_thread_cancel(\heHandOverRaceIntern(), url_info, key, h3conn, h2conn, h1conn, race_notifier,
            race_deadline, claim);
    }

    #! Internal: hands a race over to the I/O controller; see @ref heHandOverRace()
    private heHandOverRaceIntern(hash<auto> url_info, string key, Http3ClientConnection h3conn,
            Http2ClientConnection h2conn, *Http1ClientConnection h1conn, EventNotifier race_notifier,
            int race_deadline, int claim) {
        {
            Mutex al = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(al);
            bg_races{claim} = {
                "key": key,
                "url_info": url_info,
                "h3conn": h3conn,
                "h2conn": h2conn,
                "h1conn": h1conn,
                "race_notifier": race_notifier,
                "race_deadline": race_deadline,
            };
        }
        # the watch is counted itself; this count keeps the manager until the race is handed over or ended here
        HttpClientInFlightCalls handover = in_flight.enter();
        on_exit handover.leave();
        try {
            if (*code race_call = newRaceCall()) {
                Mutex al = HttpClientDeferredLog::lock(create_mutex);
                on_exit HttpClientDeferredLog::unlock(al);
                bg_races{claim}.race_call = race_call;
            }
            heWatchBackgroundRace(claim, race_notifier, race_deadline);
        } catch (hash<ExceptionInfo> ex) {
            # the race cannot be watched: it ends here
            heCloseLegs(h3conn, h2conn, h1conn);
            heEndBackgroundRace(key, claim);
            log(LoggerLevel::DEBUG, "happy eyeballs: the race for %s could not go on in the background: %s",
                http_client_msg_key(key), log_get_masked_exception_summary(ex));
        }
    }

    #! Internal: watches the notifier of a race that goes on in the background until it is signaled or the race's bound
    /** The completion callback runs on a callback worker of the controller, not on its I/O thread; it is counted for
        the manager's owner id.  A safety timer, the race's bound plus @ref AsyncQueueSafetyGraceMs later, steps the
        race if the controller ever fails to deliver the watch's completion (a lost completion), as the bound of the
        queue wait guarded the thread-based race; the controller's poll operations have no bound of their own beyond
        the operation's timeout.  Each watch has a sequence number, so that a race is stepped once per watch, by
        whichever of the completion and the timer comes first.

        The watch is counted in @ref in_flight "in_flight": the count belongs to the step of the watch, or is dropped with it
        (dropRaceWatches()).  The caller has a count of its own, as it uses the manager also when the next step has
        begun or the watch was dropped.  An exception means that there is no watch, and the caller ends the race.

        @param claim the race's claim (its key in @ref bg_races)
        @param race_notifier the race's notifier
        @param race_deadline the race's bound on the monotonic clock in microseconds
    */
    private heWatchBackgroundRace(int claim, EventNotifier race_notifier, int race_deadline) {
        # with the cancellation of the thread deferred, so that it is not raised after the watch was submitted
        defer_thread_cancel(sub () {
            ownerStep("watch-background-race", (claim, race_notifier, race_deadline));
        });
    }

    #! Internal: watches the notifier of a background race as the manager's own code; see heWatchBackgroundRace()
    private:internal heWatchBackgroundRaceIntern(int claim, EventNotifier race_notifier, int race_deadline) {
        # the steps use the counter first, which is not deleted with the manager
        HttpClientInFlightCalls calls = in_flight;
        int seq;
        string watch;
        {
            Mutex al = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(al);
            if (!bg_races{claim}) {
                return;
            }
            # the count of the watch is its step's from here on (qore#9091); the caller keeps its own
            calls.inc();
            on_error calls.dec();
            watch = calls.armWatch();
            seq = ++bg_races{claim}.watch_seq;
            bg_races{claim}.watch = watch;
        }
        try {
            heSubmitBackgroundRaceWatch(calls, watch, claim, seq, race_notifier, race_deadline);
        } catch (hash<ExceptionInfo> ex) {
            # a watch that fails has no step, which would release its count; the caller ends the race
            if (calls.takeWatch(watch)) {
                calls.dec();
                rethrow;
            }
            # the step of the watch has the count already and goes on with the race, or the closing manager dropped the
            # watch with its count: the caller must not end the race (qore#9091), so
            # an error of the logger, or of a manager that was deleted meanwhile, must not reach it either
            try {
                log(LoggerLevel::DEBUG, "happy eyeballs: an error after the watch of a race in the background ended: "
                    "%s", log_get_masked_exception_summary(ex));
            } catch () {
            }
        }
    }

    #! Internal: submits an armed watch of a background race and its safety timer; see heWatchBackgroundRaceIntern()
    /** @param calls the counter of the manager's in-flight calls
        @param watch the ID of the watch (HttpClientInFlightCalls::armWatch())
        @param claim the race's claim
        @param seq the sequence number of the watch
        @param race_notifier the race's notifier
        @param race_deadline the race's bound on the monotonic clock in microseconds
    */
    private:internal heSubmitBackgroundRaceWatch(HttpClientInFlightCalls calls, string watch, int claim, int seq,
            EventNotifier race_notifier, int race_deadline) {
        int wait_ms = ceilMs(race_deadline - clock_get_monotonic_us());
        HttpClientRaceWatchOperation op(race_notifier, sub () {
            if (calls.takeWatch(watch)) {
                heStepBackgroundRace(claim, seq, False);
            }
        });
        controller.submit(<SocketPollOperationInfo>{
            "sock": race_notifier,
            "spop": op,
            "owner": owner_id,
            "to": wait_ms,
            "has_on_complete": True,
        });
        int timer_id;
        try {
            timer_id = controller.addTimerDelay(wait_ms + AsyncQueueSafetyGraceMs, sub () {
                HttpClientRaceWatchOperation::runStep(sub () {
                    if (calls.takeWatch(watch)) {
                        heStepBackgroundRace(claim, seq, True);
                    }
                });
            }, owner_id);
        } catch (hash<ExceptionInfo> ex) {
            # at the end of the process, the work of the module cleanup cannot add timers after its deadline (see
            # @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()"); the watch operation submitted
            # above is canceled then, and its onComplete() takes the step of the race, which the safety timer only
            # backs up (qore#7027); if the sandbox of the manager has too many timers, the watch operation takes the
            # step at its timeout as well
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR" && ex.err != "SANDBOX-QUEUE-LIMIT") {
                rethrow;
            }
            log(LoggerLevel::DEBUG, "background race safety timer not armed: %s",
                log_get_masked_exception_summary(ex));
            return;
        }
        bool stale;
        {
            Mutex al = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(al);
            # the watch may have completed already
            stale = !bg_races{claim} || bg_races{claim}.watch_seq != seq || bg_races{claim}.stepped_seq == seq;
            if (!stale) {
                bg_races{claim}.safety_timer = timer_id;
            }
        }
        if (stale) {
            controller.cancelTimer(timer_id);
        }
    }

    #! Internal: takes a step of a happy-eyeballs race that goes on in the background (#6429)
    /** Called by the completion of the race's watch (see @ref heWatchBackgroundRace()), on a callback worker of the
        I/O controller; it does not block.  The winner is committed (the losers are closed and its protocol cached,
        as in a normal race) and pooled for later requests, which reserve its streams as usual, unless the pool of the
        origin already holds \c max_connections_per_host open connections, in which case it is closed (see
        @ref poolRaceWinnerLocked(); qore#8956); when every candidate
        settled without connecting, or the race's bound passed, heThrowConnectError() applies the cache rules of a
        failed race and closes the candidates, and the error is logged.  Otherwise the notifier is watched again.
        When the race ends, it releases its claim of the key's creation (if it is still its own).  The step has the
        count of its watch in @ref in_flight until its end, also when it watched the notifier again: the next watch is
        counted itself, and a closeAll() on another callback worker can drop it while this step uses the manager.

        @param claim the race's claim (its key in @ref bg_races)
        @param seq the sequence number of the watch whose completion (or safety timer) calls the step
        @param from_timer @ref True if the watch's safety timer calls the step
    */
    private heStepBackgroundRace(int claim, int seq, bool from_timer) {
        # the watch's count is a call of this thread while the step runs, so that a closeAll() that the logger (or
        # other user code) calls in the step does not wait for the step (qore#8913); adopt() raises no exception.  It is
        # taken over before anything else, and released however the step ends: a count that stays makes a closeAll()
        # wait for its whole time limit
        HttpClientInFlightCalls race_call = in_flight.adopt();
        HttpClientInFlightCalls messages = step_messages;
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        *hash<auto> race;
        bool ended = True;
        # the step is a deferred-log section, left (on_exit blocks run in reverse order) after the race is ended and its
        # count released: the messages are passed on when the step uses nothing of the manager anymore, so an exception
        # of the logger does not stop the race or close the connection that it pooled, and a closeAll() that the logger
        # calls does not wait for the step (see HttpClientDeferredLog)
        HttpClientDeferredLog::enter();
        on_exit {
            on_exit messages.leave();
            HttpClientDeferredLog::leave();
        }
        on_exit {
            # counted before the count of the step is released, so that a closeAll() misses neither
            messages.enter();
            # the count is released also if the race cannot be ended (user code in the step deleted the manager), and
            # before the messages are passed on: a closeAll() that the logger calls on a user's thread waits for the step
            # of the next watch, if any, which ends the race, instead of discarding it in its callback barrier
            on_exit race_call.leave();
            if (ended && race) {
                heEndBackgroundRace(race.key, claim);
            }
        }
        *int safety_timer;
        {
            Mutex al = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(al);
            *hash<auto> current = bg_races{claim};
            # one step per watch: the completion of the watch or its safety timer, whichever comes first
            if (!current || current.watch_seq != seq || current.stepped_seq == seq) {
                return;
            }
            bg_races{claim}.stepped_seq = seq;
            safety_timer = remove bg_races{claim}.safety_timer;
            race = current;
        }
        string key = race.key;
        *Http3ClientConnection h3conn = race.h3conn;
        *Http2ClientConnection h2conn = race.h2conn;
        *Http1ClientConnection h1conn = race.h1conn;
        if (!h3conn || !h2conn) {
            # a candidate was deleted: the objects of the race are released together with the manager
            heCloseLegs(h3conn, h2conn, h1conn);
            return;
        }
        EventNotifier race_notifier = race.race_notifier;
        int race_deadline = race.race_deadline;
        try {
            if (from_timer) {
                log(LoggerLevel::WARN, "happy eyeballs: the watch of the race for %s that went on in the background "
                    "did not complete in time; stepping the race", http_client_msg_key(key));
            } else if (safety_timer) {
                cancelOwnTimer(safety_timer);
            }
            race_notifier.acknowledge();
            while (True) {
                if (shutdown) {
                    heCloseLegs(h3conn, h2conn, h1conn);
                    return;
                }
                *HttpClientConnection w = hePickReady(h3conn, h2conn, h1conn);
                if (w) {
                    heCommitWinner(w, h3conn, h2conn, h1conn, key);
                    bool pooled;
                    {
                        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                        on_exit HttpClientDeferredLog::writeUnlock(al);
                        if (shutdown) {
                            try { w.close(); } catch () {}
                            return;
                        }
                        # no caller waits for the winner: it is pooled only within the pool's limit (qore#8956)
                        pooled = poolRaceWinnerLocked(key, w);
                    }
                    if (pooled) {
                        log(LoggerLevel::DEBUG, "happy eyeballs: pooled %s connection %d, the winner of the race for "
                            "%s that went on in the background", w.getProtocol(), w.getConnectionId(),
                            http_client_msg_key(key));
                    } else {
                        closeUnpooledRaceWinner(key, w);
                    }
                    return;
                }
                # as in heRunRace(): HTTP/1.1 starts at once when the server refuses HTTP/2 via ALPN
                if (!h1conn && heH2RefusedViaAlpn(h2conn)) {
                    h1conn = raceStep(race.race_call, "background-race-h1", (race.url_info, key));
                    h1conn.registerReadyNotifier(notifier: race_notifier);
                    race_deadline = clock_get_monotonic_us() + (opts.connect_timeout + AsyncQueueSafetyGraceMs) * 1000;
                    {
                        Mutex al = HttpClientDeferredLog::lock(create_mutex);
                        on_exit HttpClientDeferredLog::unlock(al);
                        if (bg_races{claim}) {
                            bg_races{claim}.h1conn = h1conn;
                            bg_races{claim}.race_deadline = race_deadline;
                        }
                    }
                    continue;
                }
                if (heSettled(h3conn) && heSettled(h2conn) && (!h1conn || heSettled(h1conn))) {
                    # as in heRunRace(): a state can have changed after it was read above
                    if (hePickReady(h3conn, h2conn, h1conn) || (!h1conn && heH2RefusedViaAlpn(h2conn))) {
                        continue;
                    }
                    break;
                }
                if (clock_get_monotonic_us() >= race_deadline) {
                    log(LoggerLevel::DEBUG, "happy eyeballs: no outcome of the race for %s in time",
                        http_client_msg_key(key));
                    break;
                }
                heWatchBackgroundRace(claim, race_notifier, race_deadline);
                ended = False;
                return;
            }
            heThrowConnectError(h3conn, h2conn, h1conn, key);
        } catch (hash<ExceptionInfo> ex) {
            heCloseLegs(h3conn, h2conn, h1conn);
            log(LoggerLevel::DEBUG, "happy eyeballs: the race for %s that went on in the background failed: %s",
                http_client_msg_key(key), log_get_masked_exception_summary(ex));
        }
    }

    #! Internal: records the HTTP/1.1 candidate of a race that goes on in the background, so that closeAll() closes it
    private heNoteBackgroundH1Leg(int claim, Http1ClientConnection h1conn) {
        Mutex al = HttpClientDeferredLog::lock(create_mutex);
        on_exit HttpClientDeferredLog::unlock(al);
        if (bg_races{claim}) {
            bg_races{claim}.h1conn = h1conn;
        }
    }

    #! Internal: ends a happy-eyeballs race that went on in the background: releases its claim of the key's creation
    /** The claim is released only if it is still the race's: a waiter can have taken the creation over
    */
    private heEndBackgroundRace(string key, int claim) {
        # a cleanup: it completes with a pending cancellation of the thread deferred (see releaseCreation())
        defer_thread_cancel(\heEndBackgroundRaceIntern(), key, claim);
    }

    #! Internal: ends a happy-eyeballs race that went on in the background; see @ref heEndBackgroundRace()
    private heEndBackgroundRaceIntern(string key, int claim) {
        Mutex al = HttpClientDeferredLog::lock(create_mutex);
        on_exit HttpClientDeferredLog::unlock(al);
        remove bg_races{claim};
        releaseCreationLocked(key, claim);
    }

    #! Internal: releases a claim of the creation of a connection for the key, if it is still the claim of the key
    /** The release is the cleanup of a creation, which also runs when a cancellation of the thread (or an interrupt of
        its program) ends the creation: it runs with the cancellation deferred, as the lock that it takes is a
        cancellation point, which raises a pending cancellation again, and the claim would then stay held, and every
        later request for the key would wait for a creation that nobody makes (qore#8891).  The cancellation is raised
        at the next cancellation point after the release.

        @param key the pool key
        @param claim the serial of the claim, as returned by @ref claimCreationLocked()
    */
    private releaseCreation(string key, int claim) {
        defer_thread_cancel(\releaseCreationIntern(), key, claim);
    }

    #! Internal: releases a claim of the creation of a connection for the key; see @ref releaseCreation()
    private releaseCreationIntern(string key, int claim) {
        Mutex al = HttpClientDeferredLog::lock(create_mutex);
        on_exit HttpClientDeferredLog::unlock(al);
        releaseCreationLocked(key, claim);
    }

    #! Internal: claims the creation of a connection for the key; @ref create_mutex must be held
    /** @return the serial of the claim, which releases it (see @ref releaseCreationLocked())
    */
    private int claimCreationLocked(string key) {
        int claim = ++creation_serial;
        creating{key} = claim;
        return claim;
    }

    #! Internal: releases a claim of the creation of a connection for the key; @ref create_mutex must be held
    /** Only the owner of the current claim releases it: a claim that a waiter took over is not released by the
        stalled creator that held the previous one
    */
    private releaseCreationLocked(string key, int claim) {
        if (creating{key} == claim) {
            remove creating{key};
            create_cond.broadcast();
        }
    }

    #! Internal: returns @ref True if a request that finds no pooled connection for a key creates an HTTP/1.1 one
    /** Such a request takes no claim of the creation (see @ref creating; qore#8933).  The protocol is resolved
        again under the write lock of the pool before the connection is created; an error of the resolution is raised
        there, so it gives @ref False here.

        @note Caller holds pool_lock.
    */
    private bool createsSingleStreamConnectionLocked(hash<auto> url_info, string key) {
        try {
            return resolveProtocol(url_info, key, True) == "h1";
        } catch (hash<ExceptionInfo> ex) {
            return False;
        }
    }

    #! Internal: gives back the place of the limit that a request held for its HTTP/1.1 connection
    /** The place goes to the first request that waits for one (see @ref grantSingleSlotsLocked()).  The release is
        the cleanup of a creation, which also runs when a cancellation of the thread (or an interrupt of its program)
        ends the creation: it runs with the cancellation deferred, as the lock that it takes is a cancellation point
        (as in releaseCreation(); qore#8933).

        @param key the pool key
    */
    private releaseSingleSlot(string key) {
        defer_thread_cancel(\releaseSingleSlotIntern(), key);
    }

    #! Internal: gives back a place of the limit; see @ref releaseSingleSlot()
    private releaseSingleSlotIntern(string key) {
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        releaseSingleSlotLocked(key);
    }

    #! Internal: gives back a place of the limit and gives the free places to the requests that wait for one
    /** @note Caller holds pool_lock for writing.
    */
    private releaseSingleSlotLocked(string key) {
        dropSingleSlotLocked(key);
        grantSingleSlotsLocked(key);
    }

    #! Internal: drops a place of the limit from the count of the creations in progress
    /** @note Caller holds pool_lock for writing.
    */
    private dropSingleSlotLocked(string key) {
        @assert(single_creations{key} > 0);
        if (!--single_creations{key}) {
            remove single_creations{key};
        }
    }

    #! Internal: gives the free places of the limit to the requests that wait for one, in the order of their arrival
    /** Each place is counted for the request that it is given to (in @ref single_creations), which is woken and
        creates its connection; a request that arrives meanwhile finds the place taken.  When no creation is left in
        progress, the requests that still wait are woken: none of them could get a place from a creation, so each
        takes a pooled connection or gets the error of a full pool (qore#8933).  The requests are woken with the
        cancellation of the thread deferred, as the lock of a request is a cancellation point and a request that is
        not woken would wait for a place that nobody gives.

        @note Caller holds pool_lock for writing.
    */
    private grantSingleSlotsLocked(string key) {
        if (single_waiters{key}) {
            defer_thread_cancel(\grantSingleSlotsIntern(), key);
        }
    }

    #! Internal: gives the free places of the limit to the requests that wait for one; see grantSingleSlotsLocked()
    private grantSingleSlotsIntern(string key) {
        while (single_waiters{key} && !atSingleCreationLimitLocked(key)) {
            HttpClientSlotWaiter w = shift single_waiters{key};
            single_creations{key} = (single_creations{key} ?? 0) + 1;
            w.settle(HttpClientSlotWaiter::Granted);
        }
        if (!single_creations{key} && single_waiters{key}) {
            map $1.settle(HttpClientSlotWaiter::Released), single_waiters{key};
            single_waiters{key} = ();
        }
        if (!single_waiters{key}) {
            remove single_waiters{key};
        }
    }

    #! Internal: wakes every request that waits for a place of the limit, for the shutdown of the manager
    /** @note Caller holds pool_lock for writing.
    */
    private releaseAllSlotWaitersLocked() {
        if (single_waiters) {
            defer_thread_cancel(sub () {
                foreach string key in (keys single_waiters) {
                    map $1.settle(HttpClientSlotWaiter::Released), single_waiters{key};
                }
                single_waiters = {};
            });
        }
    }

    #! Internal: waits for a place of the limit of connections per host for the HTTP/1.1 connection of a request
    /** The request was queued in @ref single_waiters under the write lock of the pool, as the places of the limit
        are held by the creations in progress (qore#8933).  The wait is bounded as the wait for a claim of the
        creation: by the connect timeout and @ref AsyncQueueSafetyGraceMs (none for a negative connect timeout), and by
        the deadline of the request.  The bound is that of this wait: a request that queues again, after it was woken
        with no creation left in progress, waits again for up to that time, behind the requests that wait then; only
        its deadline bounds its waits together.

        @param key the pool key
        @param w the request's place in the queue
        @param deadline the deadline of the request, if any, on the monotonic clock in microseconds
        @param waited whether this acquisition has already waited (see getAcquireWaitMs())
        @param expired_before_wait see getAcquireWaitMs()
        @param slot_wait_expired set to @ref True if the connect timeout ended the wait: the request then takes a
        pooled connection or gets the error of a full pool, without another wait

        @return @ref True if the request was given a place, which it holds from then on; @ref False if it was woken
        to scan the pool again (no creation is left in progress, the manager is shutting down) or the connect timeout
        ended the wait, and it left the queue

        @throw HTTPCLIENT-TIMEOUT the deadline of the request passed
        @throw HTTPCLIENT-NOT-READY the calling thread runs a poll operation, where no wait can be made

        With an error, the caller makes the request leave the queue (leaveSlotQueue()), which gives back a place that
        it was given meanwhile.
    */
    private bool waitForSingleSlot(string key, HttpClientSlotWaiter w, *int deadline, bool waited,
            reference<bool> expired_before_wait, reference<bool> slot_wait_expired) {
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_single_creation_hook) {
            dbg_single_creation_hook(key, "wait");
        }
        int wait_ms = opts.connect_timeout;
        if (wait_ms > 0) {
            wait_ms = min(wait_ms, MAXINT - AsyncQueueSafetyGraceMs) + AsyncQueueSafetyGraceMs;
        }
        if (Option::HAVE_LIBRARY_DEBUGGING && dbg_single_slot_wait_ms) {
            wait_ms = dbg_single_slot_wait_ms;
        }
        bool deadline_bound = False;
        if (deadline) {
            int remaining = getAcquireWaitMs(deadline, key, waited, \expired_before_wait);
            if (wait_ms < 0 || remaining <= wait_ms) {
                wait_ms = remaining;
                deadline_bound = True;
            }
        }
        checkWaitAllowed(key, "a place of the limit of connections per host that other requests hold");
        log(LoggerLevel::DEBUG, "waiting for a place of the limit of connections to %s that the connections that "
            "other requests are creating hold", http_client_msg_key(key));
        int state = w.wait(wait_ms > 0 ? wait_ms : 0);
        if (state == HttpClientSlotWaiter::Waiting) {
            # the time ran out; the request can be given a place, or woken, until it leaves the queue under the lock
            if (Option::HAVE_LIBRARY_DEBUGGING && dbg_single_creation_hook) {
                dbg_single_creation_hook(key, "timed-out");
            }
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            state = removeSlotWaiterLocked(key, w);
            if (state == HttpClientSlotWaiter::Waiting) {
                if (deadline_bound) {
                    throwAcquireTimeout(key, "the connections that other requests are creating hold the places of "
                        "the limit of connections per host");
                }
                slot_wait_expired = True;
            }
        }
        return state == HttpClientSlotWaiter::Granted;
    }

    #! Internal: waits until one of the connections that are made for code under another sandbox is made or has failed
    /** The pool of the key is full, and the sandbox of the calling code can only decide on the connections when their
        addresses are known (see reserveAtLimitLocked()); the caller then scans the pool again, where a connection that
        failed leaves a place for a new one (qore#10221).  The waits of a request for such connections are bounded
        together by the connect timeout, with the grace that the wait for the connection of another request has, and by
        the deadline of the request.

        @param key the pool key
        @param conns the connections
        @param until the end of the waits on the monotonic clock in microseconds, set by the first one; not set with a
        negative connect timeout, which has no limit
        @param deadline the deadline of the request, if any, on the monotonic clock in microseconds
        @param waited whether this acquisition has already waited (see getAcquireWaitMs())
        @param expired_before_wait see getAcquireWaitMs()

        @throw HTTPCLIENT-TIMEOUT the deadline of the request passed, or the bound of the connect timeout had passed and
        the pool, scanned again after it, still gives the caller nothing but such connections
        @throw HTTPCLIENT-NOT-READY the calling thread runs a poll operation, where no wait can be made
    */
    private waitForUndecidedConnections(string key, list<HttpClientConnection> conns, reference<*int> until,
            *int deadline, bool waited, *reference<bool> expired_before_wait) {
        int wait_ms = -1;
        int now = clock_get_monotonic_us();
        if (until) {
            if (now >= until) {
                throw "HTTPCLIENT-TIMEOUT", sprintf("no connection to %s was acquired: the limit of connections per "
                    "host is reached, and the connections that are being made for code under another sandbox were not "
                    "made within the connect timeout", http_client_msg_key(key));
            }
        } else if (opts.connect_timeout > 0) {
            until = now + (min(opts.connect_timeout, MAXINT / 2000 - AsyncQueueSafetyGraceMs)
                + AsyncQueueSafetyGraceMs) * 1000;
        }
        if (until) {
            wait_ms = ceilMs(until - now);
        }
        if (deadline) {
            int remaining = getAcquireWaitMs(deadline, key, waited, \expired_before_wait);
            if (wait_ms < 0 || remaining < wait_ms) {
                wait_ms = remaining;
            }
        }
        checkWaitAllowed(key, "a connection that is still being made for code under another sandbox");
        log(LoggerLevel::DEBUG, "waiting for %d connection(s) to %s still being made for code under another sandbox "
            "(at connection limit)", conns.size(), http_client_msg_key(key));
        HttpClientUndecidedWait w(conns);
        # ends the wait's operation on the controller when the wait is left early, by a cancellation for example
        on_error w.notifier.notify();
        if (!controller.waitForNotifier(w.notifier, wait_ms, wait_ms > 0 ? wait_ms + AsyncQueueSafetyGraceMs : NOTHING)
                && deadline && clock_get_monotonic_us() >= deadline) {
            throwAcquireTimeout(key, "the limit of connections per host is reached, and its connections are still "
                "being made for code under another sandbox");
        }
    }

    #! Internal: leaves the queue of the requests that wait for a place of the limit, at the end of a wait with an error
    /** A place that the request was given meanwhile is given back; a request that is no longer in the queue (it left
        it when its time ran out, or it was woken) leaves nothing.  It runs with the cancellation of the thread
        deferred, as the lock that it takes is a cancellation point (see releaseSingleSlot()).
    */
    private leaveSlotQueue(string key, HttpClientSlotWaiter w) {
        defer_thread_cancel(\leaveSlotQueueIntern(), key, w);
    }

    #! Internal: leaves the queue of the requests that wait for a place of the limit; see leaveSlotQueue()
    private leaveSlotQueueIntern(string key, HttpClientSlotWaiter w) {
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        if (removeSlotWaiterLocked(key, w) == HttpClientSlotWaiter::Granted) {
            releaseSingleSlotLocked(key);
        }
    }

    #! Internal: takes a request out of the queue of the requests that wait for a place of the limit, if it waits
    /** @return the state of the request: a request that was given a place or woken is no longer in the queue

        @note Caller holds pool_lock for writing.
    */
    private int removeSlotWaiterLocked(string key, HttpClientSlotWaiter w) {
        int state = w.getState();
        if (state == HttpClientSlotWaiter::Waiting) {
            *list<HttpClientSlotWaiter> l = single_waiters{key};
            for (int i = 0; i < l.size(); ++i) {
                if (l[i] == w) {
                    splice l, i, 1;
                    break;
                }
            }
            if (l) {
                single_waiters{key} = l;
            } else {
                remove single_waiters{key};
            }
        }
        return state;
    }

    #! Acquires a connection for the given URL without ever blocking the caller
    /** The cancelable, non-blocking counterpart of the synchronous
        @ref acquireStream() path, intended for poll-op callers (e.g. the
        connection-monitor ping op) that must never park a thread establishing
        a connection.  Unlike the @c non_blocking stopgap (which skipped the
        race entirely and used a single H2 connection), this restores a real
        H3/H2 happy-eyeballs race for brand-new keys while keeping every call
        non-blocking.  As in the synchronous race, HTTP/1.1 is
        started as soon as the server refuses HTTP/2 via ALPN and raced against
        HTTP/3 (see @ref heStartH1Leg()).

        Re-entrant: the caller polls the returned @ref Qore::EventNotifier under
        its own cancelable controller submission and, when it fires, calls this
        method again.

        The call that starts a race takes its first step (an HTTP/3 candidate that is ready at once wins with no further
        wait); from then on the manager drives the race to its end on callback workers of its I/O controller, and each
        call made while the race runs only waits for it: the notifier returned is signaled once, when the race ends
        (qore#8913).  The race ends when a candidate connected (the winner is pooled, as a race that goes on in the
        background after a synchronous request's deadline pools its winner, so that a slow link still gets a connection,
        unless the pool of the origin already holds \c max_connections_per_host open connections, in which case the
        winner is closed), when every candidate failed or the race's bound passed (the connect timeout plus a grace
        period), when it is abandoned (@ref abandonAsyncHEForUrl()) or when the manager is closed.  Its outcome is then
        recorded on each candidate, so that a caller that tracks the connection given in \a conn_out tells a candidate
        that lost the race (@ref HttpClientConnection::lostRace() "lostRace()"), which is not a failed connection
        attempt, from a race that failed (@ref HttpClientConnection::getRaceError() "getRaceError()").  A caller that
        stops waiting (its operation is cancelled or times out, a cancellation is raised in its call, or it drops the
        notifier) leaves nothing behind: the race still ends within its bound and releases its candidates and its claim
        of the creation of the origin's connection; @ref abandonAsyncHEForUrl() is not needed for this, it only ends a
        race early, for every caller that waits for it.

        A failure of the first step, also with a cancellation of the calling thread, ends the race: its candidates are
        closed (except a winner that the step already pooled) and its claim is released.  A call made again with the
        candidate of a race that failed in \a conn_out raises the race's error once, for every caller that waited for
        the race; \a conn_out is cleared then, so that a call made after it starts a new race.

        @param url the target URL (only scheme, host, and port are used)
        @param conn_out the connection that the caller tracks, if any (a candidate of a race that failed raises the
        race's error); set to the connection the caller should track for failure detection (the H3 candidate while a
        race is in progress, or the resolved/pooled connection); not set, although a notifier is returned, if the
        caller waits for connections that its sandbox cannot decide on yet, as they are still being made for code under
        another sandbox and \c max_connections_per_host allows no other one (qore#10221).  The notifier is then signaled
        when one of them is made or has failed; the caller calls again only then, as each call registers another
        notifier

        @return an @ref Qore::EventNotifier to poll for readiness, or
        @ref NOTHING if a usable connection is already available (caller should
        proceed immediately)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7813): the
        connection given in \a conn_out is the pooled connection that the manager's other callers use, which such code
        could close or lease while a request of the host uses it; a request that such code makes with the manager
        (@ref requestAsync()) does not need this method
        @throw HTTPCLIENT-URL-ERROR the URL is invalid
        @throw HTTPCLIENT-SHUTDOWN the manager is shutting down
        @throw HTTPCLIENT-CAPACITY-ERROR the pool of the origin holds \c max_connections_per_host open connections, and
        none of them can take a request (qore#8964); checked before a connection is created, also before a race
        (qore#8896)
        @throw SOCKET-CONNECT-ERROR the TCP connection of HTTP/2 or HTTP/1.1 was refused and no other protocol
        connected either (identical to the synchronous race), when the first step ends the race or \a conn_out is a
        candidate of a race that failed
        @throw SOCKET-SSL-ERROR a protocol refused the server certificate (see @ref heThrowConnectError()), as above
        @throw NETWORK-ACCESS-DENIED the sandbox denied a protocol's connection (see @ref heThrowConnectError()), as
        above
        @throw HTTPCLIENT-CONNECT-ERROR no protocol connected, or the race was abandoned or a step of the manager
        failed, as above

        @note A pooled connection is given only if the caller's @ref acquireStream() can use it: not one leased for a
        session (unless it is the pinned one) and not one without a free stream (qore#8896)

        @note Winner / error / cache semantics are identical to the synchronous
        race (both paths share @ref hePickReady() / @ref heCommitWinner() /
        @ref heThrowConnectError()); a race that the manager ends gives these errors with
        @ref HttpClientConnection::getRaceError() "getRaceError()" of the connection in \a conn_out.

    */
    *EventNotifier acquireConnectionAsync(string url, reference<*HttpClientConnection> conn_out) {
        checkAcquireCaller();
        *HttpClientUndecidedWait undecided_out;
        return acquireConnectionAsyncIntern(url, \conn_out, \undecided_out);
    }

    #! Advances the acquisition of a connection like acquireConnectionAsync(), and gives its state, not the connection
    /** The code that waits for a connection to be established and counts the attempts that fail needs the state of the
        connection only (see @ref HttpClientConnectionStatus): this method gives it to every caller, also to code that a
        sandbox restricts and that does not own the manager, which acquireConnectionAsync() refuses (qore#7813)

        @note Like ensureConnectionAsync() and the requests that the module makes, this method does not call
        acquireConnectionAsync(): a subclass of the manager that overrides acquireConnectionAsync() does not see these
        calls

        @param url the target URL (only scheme, host, and port are used)
        @param status_out the state of the connection that the caller tracks, if any (the state of a candidate of a
        race that failed raises the race's error and is cleared, as \a conn_out of acquireConnectionAsync()); set to
        the state of the connection that the caller should track for failure detection (see acquireConnectionAsync()
        for \a conn_out), or that of the wait for connections that the caller's sandbox cannot decide on yet (see
        @ref HttpClientConnectionStatus)

        @return as acquireConnectionAsync()

        @throw HTTPCLIENT-URL-ERROR the URL is invalid
        @throw HTTPCLIENT-SHUTDOWN the manager is shutting down
        @throw HTTPCLIENT-CAPACITY-ERROR as acquireConnectionAsync()
        @throw SOCKET-CONNECT-ERROR the TCP connection of HTTP/2 or HTTP/1.1 was refused and no other protocol
        connected either
        @throw SOCKET-SSL-ERROR a protocol refused the server certificate
        @throw NETWORK-ACCESS-DENIED the sandbox denied a protocol's connection
        @throw HTTPCLIENT-CONNECT-ERROR no protocol connected
        @throw HTTPCLIENT-CAPACITY-ERROR no open connection of the origin can take a request and the
        \c max_connections_per_host option allows no other one (see acquireConnectionAsync())

        @since HttpClientIo 1.0
    */
    *EventNotifier acquireConnectionStatusAsync(string url, reference<*HttpClientConnectionStatus> status_out) {
        return acquireConnectionStatusAsyncIntern(url, \status_out, False);
    }

    #! Advances the non-blocking connection acquisition for the current target of a redirect chain
    /** As @ref acquireConnectionStatusAsync() with the target of the redirect state, for a client that follows
        redirects itself: the server of a target of another origin than that of the original request is verified
        whatever the opt-out of this manager (see @ref verifiesRedirectTarget(); qore#9124)

        @param rf the redirect state of the request
        @param status_out set as by @ref acquireConnectionStatusAsync()

        @return as @ref acquireConnectionStatusAsync()

        @since HttpClientIo 1.0
    */
    *EventNotifier acquireRedirectConnectionStatusAsync(HttpRedirectFollower rf,
            reference<*HttpClientConnectionStatus> status_out) {
        return acquireConnectionStatusAsyncIntern(rf.getOrigin(), \status_out, verifiesRedirectTarget(rf));
    }

    #! The body of acquireConnectionStatusAsync(); with @a verify_tls, the server is verified whatever the opt-out of
    #! this manager (qore#9124)
    private:internal *EventNotifier acquireConnectionStatusAsyncIntern(string url,
            reference<*HttpClientConnectionStatus> status_out, bool verify_tls) {
        # the state of a candidate of a race that failed gives the race's error, as in acquireConnectionAsyncIntern()
        if (status_out) {
            if (*hash<ExceptionInfo> race_err = status_out.getRaceError()) {
                remove status_out;
                throw race_err.err, race_err.desc, race_err.arg;
            }
        }
        *HttpClientConnection conn;
        *HttpClientUndecidedWait undecided;
        *EventNotifier rv = acquireConnectionAsyncIntern(url, \conn, \undecided, verify_tls);
        status_out = conn || undecided ? HttpClientIoSocketAccess::newStatus(conn, undecided) : NOTHING;
        return rv;
    }

    #! Acquires a connection step for the code of this module, which acts for the request that it makes (qore#7813)
    /** The public method, acquireConnectionAsync(), refuses code that a sandbox restricts and that does not own the
        manager, as it gives the pooled connection, which the code of this module uses for the request that a restricted
        caller makes with the manager (@ref requestAsync(), for example).  Reserved for the code of this module (see
        HttpClientIoSocketAccess::acquireConnectionAsync())

        @param access the token of the module
        @param url the target URL (only scheme, host, and port are used)
        @param conn_out set as by acquireConnectionAsync()
        @param undecided_out set to the wait if the caller waits for connections that its sandbox cannot decide on yet;
        the caller acquires a connection again only when it is no longer pending

        @param verify_tls whether to require verification for the redirect target
        @param alpn_h1_fallback the request has already seen HTTP/2 refused via ALPN in auto mode

        @return as acquireConnectionAsync()

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final *EventNotifier acquireConnectionAsyncFor(object access, string url,
            reference<*HttpClientConnection> conn_out, reference<*HttpClientUndecidedWait> undecided_out,
            *bool verify_tls, bool alpn_h1_fallback = False) {
        HttpClientIoSocketAccess::check(access);
        return acquireConnectionAsyncIntern(url, \conn_out, \undecided_out, verify_tls, alpn_h1_fallback);
    }

    #! The body of acquireConnectionAsync(), for the callers that were checked
    private:internal *EventNotifier acquireConnectionAsyncIntern(string url,
            reference<*HttpClientConnection> conn_out, reference<*HttpClientUndecidedWait> undecided_out,
            *bool verify_tls, bool alpn_h1_fallback = False) {
        # a caller that calls again with the connection that it tracked, a candidate of a race that failed, gets the
        # race's error, whichever caller started the race; the connection is cleared, so a caller that tries again
        # starts a new race (qore#8913)
        if (conn_out) {
            if (*hash<ExceptionInfo> race_err = conn_out.getRaceError()) {
                remove conn_out;
                throw race_err.err, race_err.desc, race_err.arg;
            }
        }
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        maybeCleanupIdle();

        # a target whose server is verified whatever the opt-out of this manager has connections of its own
        hash<auto> url_info = parseAcquisitionUrl(url, verify_tls);
        string key = getPoolKey(url_info);

        # the pinned connection of a persistent session, read once before any lock is taken, so that pin_lock is never
        # taken with another lock held; both scans of the pool use it (see findAsyncReusableLocked())
        *HttpClientConnection pinned = getPinnedConnection();

        # Pool-reuse fast path (read lock, mirrors getConnection's first scan).
        # No stream is reserved here: the caller holds no StreamHandle and will
        # acquire its own stream later via the normal request path.
        {
            *HttpClientConnection reuse;
            list<HttpClientConnection> dead_conns = ();
            {
                RWLock al = HttpClientDeferredLog::readLock(pool_lock);
                on_exit HttpClientDeferredLog::readUnlock(al);
                if (shutdown) {
                    throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
                }
                reuse = findAsyncReusableLocked(key, pinned, \dead_conns);
            }
            # dead connections are evicted outside the read lock, as in getConnection()'s first scan, so that they do
            # not count against max_connections_per_host when a connection is created below (qore#8964); also when a
            # reusable connection is returned, as the scan adds every dead connection that it finds, also after the one
            # returned (see pickPooledConnectionLocked(); qore#8896)
            if (dead_conns) {
                evictConnections(key, dead_conns, True);
            }
            if (reuse) {
                conn_out = reuse;
                return getAsyncReadyNotifier(reuse);
            }
        }

        # a test holds the caller here, after the scan and before the serialized section, while another caller
        # pools a connection (qore#8896)
        callAsyncRaceStepHook(key, "scanned");

        # Race section: serialized by async_race_lock.  Lock order is always
        # async_race_lock -> {pool_lock | create_mutex} (never the reverse; the
        # sync path never takes async_race_lock), so this cannot deadlock.
        # the race that the manager drives from this call on, whose watch is armed once the lock is released
        *AsyncRace driven_race;
        *EventNotifier rv;
        {
            Mutex arl = HttpClientDeferredLog::lock(async_race_lock);
            on_exit HttpClientDeferredLog::unlock(arl);

            if (*AsyncRace race = async_races{key}) {
                # Brand-new-key race already in flight, driven by the manager: the caller waits for its end (qore#8913)
                return joinAsyncRaceLocked(race, \conn_out);
            }

            # The first step of a race that fails, also with a cancellation of the thread (the locks of the claims and
            # of the commit of a winner are cancellation points), ends the race: it could otherwise be left
            # half-advanced, with its losers closed and its winner not pooled.  No other caller waits for the race yet,
            # as the lock of the races is held from its start.  Idempotent: a race that the step already ended
            # (heAsyncTerminal(), heStartAsyncLeg(), finishAsyncRace() once its winner is pooled or at shutdown), or a
            # call that started none, leaves nothing to end (qore#8891)
            on_error defer_thread_cancel(\abandonAsyncRaceLocked(), key);

            string protocol;
            *HttpClientConnection found;
            *list<HttpClientConnection> undecided;
            {
                RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                on_exit HttpClientDeferredLog::writeUnlock(al);
                if (shutdown) {
                    throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
                }
                if (alpn_h1_fallback) {
                    # record the refusal before the request goes on, as handleProtocolFallback() does for the other
                    # requests: the completion callback of the refused connection can come after the response
                    if (protocol_cache{key} != "h1") {
                        cacheProtocol(key, "h1");
                    }
                    protocol = "h1";
                } else {
                    protocol = resolveProtocol(url_info, key);
                }
                # a race is not started for a full pool, as a connection is not created for one in
                # startSingleConnectionAsync(): the caller gets the pooled connection that can take a request or the
                # error of a full pool, as a synchronous request would; a race whose winner the full pool refuses would
                # be started again on every step of a poll operation until its deadline (qore#8896)
                if (protocol == "happy-eyeballs") {
                    # a dead connection that the fast path did not see is left to the next scan
                    list<HttpClientConnection> dead_conns = ();
                    found = findAsyncReusableLocked(key, pinned, \dead_conns)
                        ?? takeAtLimitForAsyncLocked(key, \undecided);
                }
            }
            if (undecided) {
                remove conn_out;
                return getUndecidedNotifier(key, undecided, \undecided_out);
            }
            if (found) {
                conn_out = found;
                return getAsyncReadyNotifier(found);
            }

            if (protocol != "happy-eyeballs") {
                # Cached / forced protocol — single non-blocking connection
                return startSingleConnectionAsync(url_info, key, protocol, pinned, \conn_out, \undecided_out);
            }
            rv = startAsyncHE(url_info, key, pinned, \conn_out, \undecided_out, \driven_race);
        }
        if (driven_race) {
            # the watch is armed without the lock, which its completion takes (it never raises an error: a race that
            # cannot be watched ends with the error, which the caller sees as the race's outcome)
            heWatchAsyncRace(driven_race);
        }
        return rv;
    }

    #! Internal: picks the pooled connection of a key that a request can use: the one decision of getConnection() and acquireConnectionAsync()
    /** The synchronous scan of getConnection() and the async scans of acquireConnectionAsync() (see
        @ref findAsyncReusableLocked()) share this decision, so that the connection that an async caller is given is
        one that its acquireStream() uses: a poll operation that is given a connection that acquireStream() refuses
        is given it again on every step until its deadline, as acquireStream() raises \c HTTPCLIENT-NOT-READY rather
        than wait in a continuePoll() (qore#8896).

        A connection that getConnection() evicts at checkout (closed, draining without streams, see
        @ref isConnectionEvictableAtCheckout(); or, if it is neither draining nor leased, failed, with a closed socket,
        idle-expired or past \c max_age, see @ref isConnectionAlive()) is added to \a dead_conns, also after the
        connection returned was found, so that the caller evicts all of them; a draining connection takes no new
        request, a connection leased for a persistent session is the session's (#6194; the pinned connection is
        handled by the callers before the scan), and a connection is handed only to code whose network sandbox allows
        it.  Of the others, the first with a free stream is returned.

        @param key the pool key
        @param dead_conns the connections that getConnection() evicts at checkout, added to; the caller evicts them
        once it has released the pool's lock (see @ref evictConnections())
        @param reserve @ref True to reserve a stream of the connection returned (@ref HttpClientConnection::tryReserveStream()),
        as a synchronous request does; @ref False for a pure query (@ref HttpClientConnection::hasFreeStream()), as an
        async caller holds no StreamHandle

        @return the connection, or @ref nothing if the pool holds none that a request can use

        @note Caller holds pool_lock (read or write).
    */
    private *HttpClientConnection pickPooledConnectionLocked(string key,
            reference<list<HttpClientConnection>> dead_conns, bool reserve) {
        *HttpClientConnection found;
        # an interrupt can end the scan after a stream was reserved (qore#9806)
        on_error if (reserve) {
            releaseUnhandedReservation(found);
        }
        foreach HttpClientConnection conn in (pool{key}) {
            if (isConnectionEvictableAtCheckout(conn)) {
                push dead_conns, conn;
                continue;
            }
            if (conn.isDraining() || conn.isLeased()) {
                continue;
            }
            if (!isConnectionAlive(conn)) {
                push dead_conns, conn;
                continue;
            }
            if (found || !conn.sandboxAllowsUse()) {
                continue;
            }
            if (reserve ? conn.tryReserveStream() : conn.hasFreeStream()) {
                found = conn;
            }
        }
        return found;
    }

    #! Cancels and tears down any in-flight async happy-eyeballs race for a URL
    /** Idempotent, and safe to call when no race exists.  An optional early teardown: the manager drives every async
        race (see @ref acquireConnectionAsync()) to its end, within the race's bound, whether or not a caller still
        waits for it, so a caller that stops waiting does not need to call this method (qore#8913).  It ends the race at
        once for every caller that waits for it: the candidates are closed, the timers cancelled, the claim of the
        creation of the origin's connection released, and every waiter is notified and sees the race failed
        (@ref HttpClientConnection::getRaceError() "getRaceError()" of its candidate gives
        \c HTTPCLIENT-CONNECT-ERROR).

        @param url the target URL (only scheme, host, and port are used)

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7828):
        the race is shared by every caller that connects to the URL
    */
    abandonAsyncHEForUrl(string url) {
        checkStateCaller();
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller so the destructor drains us: see @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        hash<UrlInfo> url_info;
        try {
            url_info = parseRequestUrl(url);
        } catch (hash<ExceptionInfo> ex) {
            return;
        }
        # the races of both pools of the origin (qore#9124)
        foreach string key in (getOriginPoolKeys(url_info)) {
            abandonAsyncHEByKey(key);
        }
    }

    #! Cancels and tears down any in-flight async happy-eyeballs race for a pool key
    /** As @ref abandonAsyncHEForUrl(), for a pool key (see getPoolKey()): idempotent, and safe to call when no race
        exists.
        Cancels the race's timers, closes every in-flight candidate (none is pooled until the race resolves), notifies
        the race's waiters and drops the race state.

        @param key the pool key of the race

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager (qore#7828):
        the race is shared by every caller that connects to the origin
    */
    abandonAsyncHEByKey(string key) {
        checkStateCaller();
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # Register as an in-flight caller, so that closeAll() and the destructor wait for this call, which takes
        # async_race_lock and can end a race (dropping the race's own count) before it returns: see
        # @ref in_flight_drain.
        HttpClientInFlightCalls in_flight_call = in_flight.enter();
        on_exit in_flight_call.leave();
        # a cleanup: it completes with a pending cancellation of the thread deferred, as its lock is a cancellation
        # point, so that the race's candidates are closed and its claim of the creation is released (qore#8891)
        defer_thread_cancel(\abandonAsyncHEByKeyIntern(), key);
    }

    #! Internal: tears down any in-flight async happy-eyeballs race for a key; see @ref abandonAsyncHEByKey()
    private abandonAsyncHEByKeyIntern(string key) {
        # The wait for the lock cannot be interrupted by a cancellation (it runs deferred), but it is bounded and cannot
        # deadlock: the holders of async_race_lock are the first step of a race and the calls that join one
        # (acquireConnectionAsyncIntern()), the steps that the manager takes (heStepAsyncRace(), on callback workers,
        # which submit the watches of the races without the lock), the race timers' callbacks, isUnresolvedRaceLeg()
        # and closeAllIntern().  Holding it, they take only pool_lock and create_mutex, whose holders never take
        # async_race_lock nor wait on the network (a waiter on create_cond
        # releases create_mutex), create and submit connections (the host is resolved by the connection's poll
        # operation, not here), close connections (which waits only for the calls in progress on the connection, short
        # and non-blocking, and for the connection's I/O thread to cancel and close its operation; the manager's code
        # runs on callback workers, never on an I/O thread), add and cancel timers (which wait for no callback) and
        # notify notifiers.  None waits on the network or on the caller of a race, and no code of another party runs
        # then: what is logged under the lock (log(), as below) is passed to the application's logger after the lock
        # is released (see HttpClientDeferredLog; qore#8913).
        Mutex al = HttpClientDeferredLog::lock(async_race_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        if (!async_races.hasKey(key)) {
            return;
        }
        log(LoggerLevel::DEBUG, "happy eyeballs (async): abandoning race for %s", http_client_msg_key(key));
        abandonAsyncRaceLocked(key);
    }

    #! Internal: tears down the in-flight async happy-eyeballs race of a key; see @ref abandonAsyncHEByKey()
    /** The error is recorded as the outcome of each candidate (see @ref HttpClientConnection::getRaceError()), for
        the callers that wait for the race, which are notified when the race is removed (qore#8913)

        @param key the pool key
        @param err the error that ended the race; if not given, the race was abandoned

        @note Caller holds async_race_lock.
    */
    private abandonAsyncRaceLocked(string key, *hash<ExceptionInfo> err) {
        if (!async_races.hasKey(key)) {
            return;
        }
        AsyncRace race = async_races{key};
        on_exit removeAsyncRaceLocked(key);
        heSetAsyncRaceOutcome(race, NOTHING, err ?? <ExceptionInfo>{
            "err": "HTTPCLIENT-CONNECT-ERROR",
            "desc": sprintf("the happy-eyeballs race for %s was abandoned before a protocol connected",
                http_client_msg_key(key)),
        });
        heAbandonTimers(race);
        heCloseLegs(race.h3conn, race.h2conn, race.h1conn);
    }

    #! Internal: records the outcome of an async happy-eyeballs race on each of its candidates (qore#8913)
    /** Recorded with the lock of the races held, before the race is removed from them, so that a caller that sees
        that its candidate is no longer an unresolved race leg (isUnresolvedRaceLeg() takes the lock) sees the outcome
        too

        @param race the race
        @param winner the candidate that won the race and was pooled, if any; it has no outcome
        @param err the error of the race if it failed; the other candidates lost the race otherwise

        @note Caller holds async_race_lock.
    */
    private static heSetAsyncRaceOutcome(AsyncRace race, *HttpClientConnection winner, *hash<ExceptionInfo> err) {
        foreach *HttpClientConnection conn in ((race.h3conn, race.h2conn, race.h1conn)) {
            if (conn && conn !== winner) {
                HttpClientIoSocketAccess::setRaceOutcome(conn, err);
            }
        }
    }

    #! Internal: makes the caller a waiter of an in-flight async happy-eyeballs race (qore#8913)
    /** The manager drives the race; the caller's notifier is signaled once, when the race ends, and the caller tracks
        the race's HTTP/3 candidate, whose outcome tells it whether the race failed (see
        @ref HttpClientConnection::getRaceError()), or another candidate won (see
        @ref HttpClientConnection::lostRace()), unless the HTTP/3 candidate won itself

        @param race the race
        @param conn_out set to the race's HTTP/3 candidate

        @return the caller's notifier

        @note Caller holds async_race_lock.
    */
    private EventNotifier joinAsyncRaceLocked(AsyncRace race, reference<*HttpClientConnection> conn_out) {
        EventNotifier n = ownerStep("notifier");
        push race.waiters, n;
        conn_out = race.h3conn;
        return n;
    }

    #! Internal: starts a single non-blocking connection (cached/forced protocol)
    /** Mirrors the synchronous @ref getConnection() (a creation claim, a check of the pool and of
        \c max_connections_per_host before the connection is created and again when it is pooled, pool-insert +
        submit) minus the held stream reservation (the async caller holds no StreamHandle) and minus any wait: the call
        never blocks (qore#8964).  It is called when the pooled fast path of @ref acquireConnectionAsync() found no
        connection that the caller can use; the pool is checked again with the lock of the races held, so a
        connection that another async caller pooled while this one waited for the lock is used, and a full pool gives
        its pooled connection (see @ref reserveAtLimitLocked()) or its error, with no connection created.

        The creation of the key is claimed when no other request claims it, so that a synchronous request that
        starts meanwhile waits for this connection (on @ref create_cond) and takes it from the pool instead of
        creating its own (a synchronous request that creates an HTTP/1.1 connection waits for the claim too, but takes
        none of its own; qore#8933); the claim is released when the call ends.  When another request holds the claim (a
        synchronous request that creates a connection, or a happy-eyeballs race that went on in the background), the
        call does not wait for it, as it cannot block: the limit is checked again under the pool's lock when the new
        connection is pooled, whichever connection is pooled first.  If the other connection was pooled first and
        filled the pool, the new connection, which carries no request, is closed (@ref closeOutsidePool()), and the
        caller is given the pooled connection that can take a request, as a synchronous request at the limit would be
        (see @ref reserveAtLimitLocked()), or gets the error of a full pool; if the new connection was pooled first,
        the second check of the synchronous request closes the request's own connection instead (qore#8960).

        @param url_info the parsed URL
        @param key the pool key
        @param protocol the protocol of the connection
        @param pinned the pinned connection of a persistent session, if any, read before the lock of the races (see
        @ref findAsyncReusableLocked())
        @param conn_out set to the connection that the caller tracks: the new connection, or the pooled connection
        that the caller is given when the pool is full
        @param undecided_out set to the wait for the connections of a full pool that the sandbox of the calling code
        cannot decide on yet, if any (see @ref getUndecidedNotifier())

        @return the caller's notifier, or @ref nothing if the connection is ready

        @throw HTTPCLIENT-SHUTDOWN the manager is shutting down
        @throw HTTPCLIENT-CAPACITY-ERROR the pool of the origin holds \c max_connections_per_host open connections and
        none can take a request
        @throw NETWORK-ACCESS-DENIED the pool of the origin is full, and the sandbox of the calling code allows the use
        of none of its connections

        @note Caller holds async_race_lock.
    */
    private *EventNotifier startSingleConnectionAsync(hash<auto> url_info, string key,
            string protocol, *HttpClientConnection pinned, reference<*HttpClientConnection> conn_out,
            reference<*HttpClientUndecidedWait> undecided_out) {
        # the claim is released when the call ends, with the cancellation of the thread deferred (see
        # releaseCreation()); the release is set up before the claim is taken, so that no cancellation point lies
        # between them (as in getConnection())
        int claim;
        on_exit if (claim) {
            releaseCreation(key, claim);
        }
        {
            Mutex cl = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(cl);
            if (!creating{key}) {
                claim = claimCreationLocked(key);
            }
        }

        # The pool is checked again with the lock of the races held, before a connection is created: a connection
        # that another caller pooled since the fast path scanned the pool (another async caller, which this call
        # waited for on the lock of the races, or a synchronous request) is used, and a full pool gives its pooled
        # connection or its error, as in getConnection(), so that no connection is created then (qore#8964)
        {
            *HttpClientConnection found;
            *list<HttpClientConnection> undecided;
            {
                RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                on_exit HttpClientDeferredLog::writeUnlock(al);
                if (shutdown) {
                    throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
                }
                # a dead connection that the fast path did not see is left to the next scan
                list<HttpClientConnection> dead_conns = ();
                found = findAsyncReusableLocked(key, pinned, \dead_conns)
                    ?? takeAtLimitForAsyncLocked(key, \undecided);
            }
            if (undecided) {
                remove conn_out;
                return getUndecidedNotifier(key, undecided, \undecided_out);
            }
            if (found) {
                conn_out = found;
                return getAsyncReadyNotifier(found);
            }
        }

        # the new connection keeps its own variable: the caller can be given a pooled connection instead, which the
        # error handling below must never close
        HttpClientConnection new_conn = createConnection(url_info, key, protocol);
        # a connection that a failure leaves outside the pool, also with a cancellation in the wait for the pool's lock,
        # is closed: it belongs to nobody (one that the shutdown closed keeps its reason; qore#8891); one that the full
        # pool leaves outside it, also when no pooled connection can take a request, is closed with that reason
        bool pooled;
        string unpooled_reason = "its creation failed";
        on_error if (!pooled && !new_conn.isClosed()) {
            closeOutsidePool(new_conn, unpooled_reason);
        }
        callAsyncRaceStepHook(key, "single");
        *HttpClientConnection pooled_conn;
        *list<HttpClientConnection> undecided_conns;
        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            if (shutdown) {
                closeRecorded((new_conn,), "the manager is shutting down");
                throw "HTTPCLIENT-SHUTDOWN", "connection manager is shutting down";
            }
            # the lock of the pool was not held while the connection was created: another request, or the winner of a
            # race, can have filled the pool meanwhile (qore#8964); the reason is that of the close of a connection that
            # is not pooled from here on
            unpooled_reason = sprintf("the pool of %s was full when it was created for an async caller "
                "(max_connections_per_host %d)", http_client_msg_key(key), opts.max_connections_per_host);
            pooled_conn = takeAtLimitForAsyncLocked(key, \undecided_conns);
            if (!pooled_conn && !undecided_conns) {
                # the reason of the close of a connection that could not be pooled and submitted (see
                # poolConnectionLocked()); if this fails, the connection is not in the pool, and is closed above
                unpooled_reason = "its I/O operation could not be submitted to the I/O controller";
                pooled = poolConnectionLocked(key, new_conn);
                # Reserve+release under the same lock so the pool-scan path can't
                # grab the sole slot mid-insert (mirrors the sync tail); released
                # immediately because the async caller holds no StreamHandle —
                # net-zero, like ensureConnectionAsync().
                if (new_conn.tryReserveStream()) {
                    new_conn.releaseStreamReservation();
                }
            }
        }
        if (pooled_conn || undecided_conns) {
            closeOutsidePool(new_conn, unpooled_reason);
        }
        if (undecided_conns) {
            remove conn_out;
            return getUndecidedNotifier(key, undecided_conns, \undecided_out);
        }
        HttpClientConnection conn = pooled_conn ?? new_conn;
        conn_out = conn;
        # the caller has its connection: a failure from here on (the notifier) closes no connection, as the new one is
        # pooled or closed already
        callAsyncRaceStepHook(key, "handed");
        return getAsyncReadyNotifier(conn);
    }

    #! Internal: returns a pooled connection that an async caller can use, if any (qore#8964)
    /** The pinned connection of a persistent session to the key (see @ref pinConnection()) is preferred to every other
        connection of the pool if it is open, neither draining nor dead (see @ref isConnectionAlive()) and the network
        sandbox of the caller allows its use, as getConnection() uses it before it scans the pool.  Otherwise the
        connection is chosen as getConnection() chooses it (@ref pickPooledConnectionLocked(), qore#8896), without a
        stream reserved: the async caller holds no StreamHandle.

        @param key the pool key
        @param pinned the pinned connection of a persistent session, if any (see @ref getPinnedConnection(), read by
        acquireConnectionAsyncIntern() before it takes any lock, so that pin_lock is never taken with another lock
        held; a pin set or cleared since then applies from the next call)
        @param dead_conns the connections that getConnection() evicts at checkout, which the caller evicts once it has
        released the pool's lock (see @ref evictConnections())

        @return the connection, or @ref nothing if the pool holds none that the caller can use

        @note Caller holds pool_lock.
    */
    private *HttpClientConnection findAsyncReusableLocked(string key, *HttpClientConnection pinned,
            reference<list<HttpClientConnection>> dead_conns) {
        # the pinned connection first, as in getConnection()
        if (pinned && pinned.getPoolKey() == key && !pinned.isClosed() && !pinned.isDraining()
                && isConnectionAlive(pinned) && pinned.sandboxAllowsUse()) {
            return pinned;
        }
        return pickPooledConnectionLocked(key, \dead_conns, False);
    }

    #! Internal: gives an async caller a pooled connection of a full pool (qore#8964)
    /** @param key the pool key
        @param undecided set to the connections that the sandbox of the calling code cannot decide on yet (see
        @ref reserveAtLimitLocked()): the caller is given a notifier for them (see @ref getUndecidedNotifier()), and
        never one of the connections

        @return @ref nothing if the pool of the key holds fewer than \c max_connections_per_host open connections that
        can take requests (see @ref atConnectionLimitLocked()) or \a undecided is set, otherwise the pooled connection
        that can take a request (see @ref reserveAtLimitLocked()); its stream is not kept reserved, as the async caller
        holds no StreamHandle

        @throw HTTPCLIENT-CAPACITY-ERROR the pool is full and no pooled connection can take a request
        @throw NETWORK-ACCESS-DENIED the pool is full, and the sandbox of the calling code allows the use of none of
        its connections

        @note Caller holds pool_lock for writing.
    */
    private *HttpClientConnection takeAtLimitForAsyncLocked(string key,
            reference<*list<HttpClientConnection>> undecided) {
        if (!atConnectionLimitLocked(key)) {
            return;
        }
        *HttpClientConnection conn = reserveAtLimitLocked(key, \undecided);
        if (conn) {
            conn.releaseStreamReservation();
        }
        return conn;
    }

    #! Internal: returns the notifier with which an async caller waits for a connection to become ready
    /** @return @ref nothing if the connection is ready, or settled already (closed or failed), otherwise a notifier
        that the connection signals when it settles
    */
    private static *EventNotifier getAsyncReadyNotifier(HttpClientConnection conn) {
        if (conn.isReady()) {
            return;
        }
        EventNotifier n();
        if (!conn.registerReadyNotifier(n)) {
            return;
        }
        return n;
    }

    #! Internal: returns the notifier with which an async caller waits for connections that its sandbox cannot decide on
    /** The connections are still being made for code under another sandbox (see @ref reserveAtLimitLocked()); the
        caller acquires a connection again when the notifier is signaled (qore#10221)

        @param key the pool key
        @param conns the connections
        @param undecided_out set to the wait, which tells the caller whether it is still pending: it does not acquire a
        connection again before that, as each acquisition registers a notifier with the connections

        @return the notifier, which is signaled already if one of the connections settled meanwhile
    */
    private EventNotifier getUndecidedNotifier(string key, list<HttpClientConnection> conns,
            reference<*HttpClientUndecidedWait> undecided_out) {
        log(LoggerLevel::DEBUG, "an async caller waits for %d connection(s) to %s still being made for code under "
            "another sandbox (at connection limit)", conns.size(), http_client_msg_key(key));
        HttpClientUndecidedWait w(conns);
        undecided_out = w;
        return w.notifier;
    }

    #! Internal: starts a non-blocking H3/H2 happy-eyeballs race for a new key
    /** Creates and submits the H3 candidate, registers the race, arms the
        stagger timer, then takes the race's first step (@ref heAdvanceAsyncRace(), so an instantly-settled H3
        resolves with no extra wake).  A race that the first step does not end is driven by the manager from then on:
        the caller becomes its first waiter, and the race is returned in \a driven_race, whose watch the caller arms
        with @ref heWatchAsyncRace() once it has released the lock of the races (qore#8913).

        @param url_info the parsed URL
        @param key the pool key
        @param pinned the pinned connection of a persistent session, if any, for the single connection that replaces a
        race whose HTTP/3 candidate cannot be created (see @ref startSingleConnectionAsync())
        @param conn_out set to the connection that the caller tracks (see @ref acquireConnectionAsync())
        @param undecided_out see @ref startSingleConnectionAsync()
        @param driven_race set to the race if the manager drives it from now on

        @return the caller's notifier, or @ref nothing if the race's winner is pooled already

        @note Caller holds async_race_lock.
    */
    private *EventNotifier startAsyncHE(hash<auto> url_info, string key, *HttpClientConnection pinned,
            reference<*HttpClientConnection> conn_out, reference<*HttpClientUndecidedWait> undecided_out,
            reference<*AsyncRace> driven_race) {
        log(LoggerLevel::DEBUG, "happy eyeballs (async): starting H3 + H2 race for %s", http_client_msg_key(key));
        hash<auto> h3_url_info = prepareH3Probe(url_info, key);

        *Http3ClientConnection h3conn;
        try {
            h3conn = newHttp3Connection(h3_url_info, getH3AvoidedFamilies(key));
            h3conn.setControllerRef(controller);
            h3conn.setManagerContext(self, key);
            submitConnectionToController(key, h3conn);
        } catch (hash<ExceptionInfo> ex) {
            # a connection that was created but could not be submitted is not left open, also if the logger throws
            heCloseLegs(h3conn);
            log(LoggerLevel::DEBUG,
                "happy eyeballs (async): H3 creation for %s failed (%s), using H2",
                http_client_msg_key(key), log_get_masked_exception_summary(ex));
            {
                RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                on_exit HttpClientDeferredLog::writeUnlock(al);
                cacheProtocol(key, "h2");
            }
            return startSingleConnectionAsync(url_info, key, "h2", pinned, \conn_out, \undecided_out);
        }

        # the race belongs to the manager, which goes on driving it if the caller is interrupted (qore#9806)
        AsyncRace race = ownerStep("async-race");
        race.race_call = newRaceCall();
        race.h3conn = h3conn;
        race.phase = "stagger";
        race.started = now_us();
        race.url_info = url_info;
        race.key = key;
        # the bound of the race, as in a synchronous race: each candidate is bounded by its own connect timeout, and
        # the bound covers an outcome that is not signaled
        race.race_deadline = clock_get_monotonic_us() + (opts.connect_timeout + AsyncQueueSafetyGraceMs) * 1000;
        # the race owns its HTTP/3 candidate from here on: it is registered before the lock of the claims, a
        # cancellation point, so that a failure from here on ends it with its candidate closed (see
        # acquireConnectionAsyncIntern(); qore#8891)
        async_races{key} = race;
        callAsyncRaceStepHook(key, "claim");
        # Coordinate with the sync per-key creating{} gate so a concurrent sync
        # getConnection() for the same brand-new key waits on create_cond and
        # then reuses our pooled winner instead of starting a duplicate race.
        {
            Mutex cl = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(cl);
            if (!creating{key}) {
                race.creating_claim = claimCreationLocked(key);
            }
        }
        # the candidate signals the race's notifier when it settles; one that has settled already is read by the step
        race.h3conn.registerReadyNotifier(notifier: race.race_notifier);

        # Stagger: H3 gets a head start before H2 begins.  The timer signals the
        # race's notifier, so that the next step starts H2 even if H3 never
        # settles.  The callback runs on a controller worker thread.
        int HappyEyeballsStaggerMs = 100;
        ownerStep("stagger-timer", (race, HappyEyeballsStaggerMs));

        # Immediate authoritative check (H3 may have settled already).
        bool ended;
        *HttpClientConnection w = heAdvanceAsyncRace(race, \ended);
        if (ended) {
            if (w) {
                conn_out = w;
                return NOTHING;
            }
            # the winner was not pooled, as the pool of the origin is full: the HTTP/3 candidate lost the race (or was
            # the winner), and the caller, when it acquires the connection again, gets a pooled one
            conn_out = race.h3conn;
            EventNotifier n = ownerStep("notifier");
            n.notify();
            return n;
        }
        # the manager drives the race from here on, and the caller waits for its end (qore#8913)
        EventNotifier n = joinAsyncRaceLocked(race, \conn_out);
        in_flight.inc();
        race.driven = True;
        driven_race = race;
        return n;
    }

    #! Internal: arms the stagger timer of an async race; a step of @ref ownerStep()
    /** @note Caller holds async_race_lock. */
    private:internal armAsyncRaceStaggerTimerIntern(AsyncRace race, int stagger_ms) {
        string key = race.key;
        race.stagger_timer_id = controller.addTimerDelay(
            milliseconds(stagger_ms),
            sub () {
                Mutex al = HttpClientDeferredLog::lock(async_race_lock);
                on_exit HttpClientDeferredLog::unlock(al);
                if (async_races{key} !== race) {
                    return;
                }
                race.stagger_fired = True;
                race.race_notifier.notify();
            });
    }

    #! Internal: takes a step of an async happy-eyeballs race
    /** Re-entrant and authoritative: re-reads connection state on every call
        (the notifier is only a wakeup).  Resolves the winner, starts HTTP/1.1
        as soon as HTTP/2 is refused via ALPN, ends the race when no candidate
        is connecting any more, or transitions stagger->race.

        @param race the race
        @param ended set to @ref True if the step ended the race with a winner (which is returned if it was pooled)

        @return the winner, if the step ended the race and the winner was pooled

        @throw HTTPCLIENT-CONNECT-ERROR, SOCKET-CONNECT-ERROR, SOCKET-SSL-ERROR, NETWORK-ACCESS-DENIED no candidate
        connected (see heAsyncTerminal()); the race was ended with the error

        @note Caller holds async_race_lock.
    */
    private *HttpClientConnection heAdvanceAsyncRace(AsyncRace race, reference<bool> ended) {
        ended = False;
        while (True) {
            if (race.phase == "stagger") {
                int h3_state = race.h3conn.getConnectionState();
                if (h3_state == HttpClientConnectionState::Ready) {
                    return heWinAsyncRace(race, race.h3conn, \ended);
                }
                if (h3_state != HttpClientConnectionState::Connecting || race.stagger_fired) {
                    # H3 head start over (settled-closed or stagger elapsed) —
                    # start H2 alongside and enter the race phase
                    heStartAsyncLeg(race, "h2");
                    heAbandonTimers(race);
                    race.phase = "race";
                    # fall through to race handling below
                } else {
                    # the stagger timer or the HTTP/3 candidate signals the race's notifier
                    return;
                }
            }

            # phase == "race"
            Http2ClientConnection h2 = race.h2conn;
            *Http1ClientConnection h1 = race.h1conn;
            int h3_state = race.h3conn.getConnectionState();
            int h2_state = h2.getConnectionState();
            *int h1_state = h1 ? h1.getConnectionState() : NOTHING;
            # the winner in the order of preference: H3, H2, H1
            *HttpClientConnection w;
            if (h3_state == HttpClientConnectionState::Ready) {
                w = race.h3conn;
            } else if (h2_state == HttpClientConnectionState::Ready) {
                w = h2;
            } else if (h1 && h1_state == HttpClientConnectionState::Ready) {
                w = h1;
            }
            if (w) {
                return heWinAsyncRace(race, w, \ended);
            }
            # the server refused HTTP/2 via ALPN: HTTP/1.1 is started at once and raced against HTTP/3 (see
            # createConnectionHappyEyeballs())
            if (!h1 && heH2RefusedViaAlpn(h2)) {
                heStartAsyncLeg(race, "h1");
                # the new candidate is bounded by its own connect timeout
                race.race_deadline = clock_get_monotonic_us()
                    + (opts.connect_timeout + AsyncQueueSafetyGraceMs) * 1000;
                # its state is read before the step ends, so an outcome it reached already is not missed
                continue;
            }
            # the race ends early only on a success: a failed candidate waits for the other ones' own outcomes (see
            # createConnectionHappyEyeballs())
            if (h3_state != HttpClientConnectionState::Connecting
                    && h2_state != HttpClientConnectionState::Connecting
                    && (!h1 || h1_state != HttpClientConnectionState::Connecting)) {
                heAsyncTerminal(race);
                # not reached: heAsyncTerminal() always throws
                @assert(False);
                return;
            }
            # every candidate still connecting signals the race's notifier when it settles
            armAsyncRaceRecheckTimer(race);
            return;
        }
    }

    #! Internal: commits and pools the winner of an async race, which ends the race
    /** @param race the race
        @param w the winner
        @param ended set to @ref True

        @return the winner, if it was pooled

        @note Caller holds async_race_lock.
    */
    private *HttpClientConnection heWinAsyncRace(AsyncRace race, HttpClientConnection w, reference<bool> ended) {
        heAbandonTimers(race);
        callAsyncRaceStepHook(race.key, "commit");
        # the outcome of the losers is recorded before heCommitWinner() closes them (qore#8922)
        heSetAsyncRaceOutcome(race, w, NOTHING);
        heCommitWinner(w, race.h3conn, race.h2conn, race.h1conn, race.key);
        bool pooled = finishAsyncRace(race, w);
        ended = True;
        return pooled ? w : NOTHING;
    }

    #! Internal: arms the watch of an async happy-eyeballs race that the manager drives (qore#8913)
    /** The race's notifier, which its candidates and its timers signal, is watched by an operation of the async I/O
        controller (@ref HttpClientRaceWatchOperation), as a synchronous race that goes on in the background is
        (@ref heWatchBackgroundRace()): its completion takes the next step of the race (@ref heStepAsyncRace()) on a
        callback worker of the controller, counted for the manager's owner id.  Each watch is counted in @ref in_flight
        from before it is submitted until its step has run, so that @ref closeAll() and the destructor wait for the step
        even when the watch is submitted after @ref closeAll() cancelled the manager's operations: its drain of the
        in-flight calls comes before its callback barrier, so the completion of the watch is delivered and its step
        runs (as the count of a synchronous race that goes on in the background is kept across each watch that it
        submits again).
        A safety timer, the race's bound plus @ref AsyncQueueSafetyGraceMs later, takes the step if the controller
        ever fails to deliver the watch's completion; each watch has a sequence number, so that the race is stepped
        once per watch.

        Called without the lock of the races, which the completion of a watch takes: the watch is submitted and its
        timer added outside it.  It runs with a cancellation of the thread deferred (it does not wait for the network),
        so that a race that the manager drives is always watched; a race that cannot be watched ends here, with the
        error, for every caller that waits for it.

        @param race the race
    */
    private heWatchAsyncRace(AsyncRace race) {
        try {
            defer_thread_cancel(sub () { ownerStep("watch-async-race", (race,)); });
        } catch (hash<ExceptionInfo> ex) {
            log(LoggerLevel::DEBUG, "happy eyeballs (async): the race for %s cannot be watched: %s",
                http_client_msg_key(race.key), log_get_masked_exception_summary(ex));
            defer_thread_cancel(\heFailAsyncRace(), race, heAsyncRaceError(race.key, ex));
        }
    }

    #! Internal: arms the watch of an async race; see @ref heWatchAsyncRace()
    private:internal heWatchAsyncRaceIntern(AsyncRace race) {
        int seq;
        int wait_ms;
        string watch;
        {
            Mutex al = HttpClientDeferredLog::lock(async_race_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            # a race that has ended has nothing to watch
            if (async_races{race.key} !== race) {
                return;
            }
            seq = ++race.watch_seq;
            wait_ms = max(1, ceilMs(race.race_deadline - clock_get_monotonic_us()));
            # the watch is counted in the in-flight calls from here until its step runs (heStepAsyncRace()), also when
            # the race ends before it is submitted: closeAll() and the destructor then wait for the step, which runs
            # on a callback worker before the callback barrier of closeAll(), also for a watch submitted after
            # closeAll() cancelled the manager's operations
            in_flight.inc();
            on_error in_flight.dec();
            watch = in_flight.armWatch();
        }
        # the steps use the counter first, which is not deleted with the manager
        HttpClientInFlightCalls calls = in_flight;
        bool submitted;
        # a watch that is not submitted has no step, which would release its count
        on_error if (!submitted && calls.takeWatch(watch)) {
            calls.dec();
        }
        callAsyncRaceStepHook(race.key, "watch");
        HttpClientRaceWatchOperation op(race.race_notifier, sub () {
            if (calls.takeWatch(watch)) {
                heStepAsyncRace(race, seq, False);
            }
        });
        controller.submit(<SocketPollOperationInfo>{
            "sock": race.race_notifier,
            "spop": op,
            "owner": owner_id,
            "to": wait_ms,
            "has_on_complete": True,
        });
        submitted = True;
        int timer_id;
        try {
            timer_id = controller.addTimerDelay(wait_ms + AsyncQueueSafetyGraceMs, sub () {
                HttpClientRaceWatchOperation::runStep(sub () {
                    if (calls.takeWatch(watch)) {
                        heStepAsyncRace(race, seq, True);
                    }
                });
            }, owner_id);
        } catch (hash<ExceptionInfo> ex) {
            # at the end of the process, the work of the module cleanup cannot add timers after its deadline; the
            # watch submitted above is canceled then, and its onComplete() takes the step (see
            # heWatchBackgroundRace()); if the sandbox of the manager has too many timers, the watch takes the step at
            # its timeout as well
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR" && ex.err != "SANDBOX-QUEUE-LIMIT") {
                rethrow;
            }
            log(LoggerLevel::DEBUG, "async race safety timer not armed: %s",
                log_get_masked_exception_summary(ex));
            return;
        }
        bool stale;
        {
            Mutex al = HttpClientDeferredLog::lock(async_race_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            # the watch may have completed already, or the race ended
            stale = race.watch_seq != seq || race.stepped_seq == seq || async_races{race.key} !== race;
            if (!stale) {
                race.safety_timer = timer_id;
            }
        }
        if (stale) {
            controller.cancelTimer(timer_id);
        }
    }

    #! Internal: ends an async race that the manager drives with the given error, if it is still in flight
    /** @param race the race
        @param err the error, which every caller that waits for the race sees
    */
    private heFailAsyncRace(AsyncRace race, hash<ExceptionInfo> err) {
        Mutex al = HttpClientDeferredLog::lock(async_race_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        if (async_races{race.key} === race) {
            abandonAsyncRaceLocked(race.key, err);
        }
    }

    #! Internal: returns the error that the waiters of an async race see when a step of the race fails (qore#8913)
    /** A cancellation or an interruption of the thread of a step that the manager takes, on a callback worker, is not
        the waiters' own: they see a connection error, with it as the argument

        @param key the pool key
        @param ex the error of the step

        @return the error of the race
    */
    private static hash<ExceptionInfo> heAsyncRaceError(string key, hash<ExceptionInfo> ex) {
        if (ex.err == "THREAD-CANCELLED" || ex.err == "PROGRAM-INTERRUPTED") {
            return <ExceptionInfo>{
                "err": "HTTPCLIENT-CONNECT-ERROR",
                "desc": sprintf("the happy-eyeballs race for %s was ended by %s: %s", http_client_msg_key(key),
                    ex.err, ex.desc),
                "arg": ex,
            };
        }
        return ex;
    }

    #! Internal: takes a step of an async happy-eyeballs race that the manager drives (qore#8913)
    /** Called by the completion of the race's watch (see @ref heWatchAsyncRace()), or by its safety timer, on a
        callback worker of the I/O controller; it does not block.  The step is the race's own: it runs whether or not
        a caller still waits for the race, so a caller that stops waiting (its operation is cancelled or times out,
        a cancellation is raised in its call, or it drops its notifier) leaves nothing behind.  A winner is committed
        and pooled (closed if the pool of the origin is full), a race in which every candidate failed or whose bound
        passed fails, and a failure of the step, also a cancellation of its thread, ends the race (its candidates are
        closed, except a winner that the step already pooled); the race's claim of the creation is released then, and
        every waiter is notified.  Otherwise the race's notifier is watched again.

        The lock of the races is taken with a cancellation of the thread deferred, so that the step's bookkeeping
        always runs.

        @param race the race
        @param seq the sequence number of the watch whose completion (or safety timer) calls the step
        @param from_timer @ref True if the watch's safety timer calls the step
    */
    private heStepAsyncRace(AsyncRace race, int seq, bool from_timer) {
        # the watch's count is a call of this thread while the step runs, so that a closeAll() that the logger (or
        # other user code) calls in the step does not wait for the step (qore#8913); taken over before anything else,
        # and released however the step ends: see heStepBackgroundRace()
        HttpClientInFlightCalls step_call = in_flight.adopt();
        HttpClientInFlightCalls messages = step_messages;
        # Pin @c pool_lock across this method: see @ref pool_lock_pin.
        RWLock pool_lock_pin = pool_lock;
        # the step is a deferred-log section: what it logs, also under the lock of the races, is logged when it is
        # done, after it armed the next watch, so that the code of the logger does not run under the lock and does not
        # stop the race (see HttpClientDeferredLog; qore#8913)
        HttpClientDeferredLog::enter();
        on_exit {
            # the step of the watch releases the watch's count in the in-flight calls when it is done, after it armed
            # the next watch, which is counted itself (see heWatchAsyncRaceIntern()).  Its messages are passed on after
            # that, and counted before the step's count is released, so that a closeAll() in another thread misses
            # neither and returns only after the messages were passed on, unless that thread is a callback worker
            messages.enter();
            on_exit messages.leave();
            step_call.leave();
            HttpClientDeferredLog::leave();
        }
        int begin = defer_thread_cancel(\heBeginAsyncRaceStep(), race, seq, from_timer);
        if (begin == AsyncRaceStepStale) {
            return;
        }
        if (begin == AsyncRaceStepEnded) {
            callAsyncRaceStepHook(race.key, "ended");
            return;
        }
        bool watch;
        {
            on_exit async_race_lock.unlock();
            watch = heStepAsyncRaceLocked(race);
        }
        if (watch) {
            heWatchAsyncRace(race);
        }
        callAsyncRaceStepHook(race.key, "stepped");
    }

    #! Internal: takes the lock of the races for a step of an async race; see @ref heStepAsyncRace()
    /** @return @ref AsyncRaceStepCurrent with the lock held if the step is the one of the race's current watch and the
        race is in flight; @ref AsyncRaceStepEnded without the lock if it is the step of the watch and the race has
        ended; @ref AsyncRaceStepStale without the lock if the watch was stepped already (by its completion or its
        safety timer, whichever came first)
    */
    private int heBeginAsyncRaceStep(AsyncRace race, int seq, bool from_timer) {
        async_race_lock.lock();
        bool current;
        on_exit if (!current) {
            async_race_lock.unlock();
        }
        # one step per watch: the completion of the watch or its safety timer, whichever comes first
        if (race.watch_seq != seq || race.stepped_seq == seq) {
            return AsyncRaceStepStale;
        }
        race.stepped_seq = seq;
        *int safety_timer = remove race.safety_timer;
        if (from_timer) {
            log(LoggerLevel::WARN, "happy eyeballs (async): the watch of the race for %s did not complete in time; "
                "stepping the race", http_client_msg_key(race.key));
        } else if (safety_timer) {
            cancelOwnTimer(safety_timer);
        }
        # a race that ended (won, failed, abandoned or closed) has nothing left to step
        current = async_races{race.key} === race;
        return current ? AsyncRaceStepCurrent : AsyncRaceStepEnded;
    }

    #! Internal: the body of a step of an async race that the manager drives; see @ref heStepAsyncRace()
    /** @return @ref True if the race goes on and is to be watched again

        @note Caller holds async_race_lock.
    */
    private bool heStepAsyncRaceLocked(AsyncRace race) {
        string key = race.key;
        try {
            callAsyncRaceStepHook(key, "step");
            # the candidates' states are read after the notifier is acknowledged, so a signal that follows is not lost
            race.race_notifier.acknowledge();
            bool ended;
            heAdvanceAsyncRace(race, \ended);
            if (ended) {
                return False;
            }
            if (clock_get_monotonic_us() >= race.race_deadline) {
                log(LoggerLevel::DEBUG, "happy eyeballs (async): no outcome of the race for %s in time",
                    http_client_msg_key(key));
                heAsyncTerminal(race);
            }
            return True;
        } catch (hash<ExceptionInfo> ex) {
            # a race that failed was ended with its error (heAsyncTerminal(), heStartAsyncLeg()); any other failure of
            # the step, also a cancellation of its thread, ends it here (idempotent)
            defer_thread_cancel(\abandonAsyncRaceLocked(), key, heAsyncRaceError(key, ex));
            log(LoggerLevel::DEBUG, "happy eyeballs (async): the race for %s ended with %s",
                http_client_msg_key(key), log_get_masked_exception_summary(ex));
            return False;
        }
    }

    #! Internal: async race terminal path — no candidate connected, or the race's bound passed, so the race fails
    /** The async counterpart of the synchronous race's terminal site: every
        candidate has lost (including an HTTP/1.1 candidate started after an ALPN
        refusal of HTTP/2), or the race's bound passed, so the candidates are closed, the error is recorded as the
        outcome of each of them (qore#8913), the race state is dropped and the error is thrown.

        @param race the in-flight race state

        @throw HTTPCLIENT-CONNECT-ERROR no protocol connected
        @throw SOCKET-CONNECT-ERROR the TCP connection of HTTP/2 or HTTP/1.1 was refused and no other protocol
        connected either
        @throw SOCKET-SSL-ERROR a protocol refused the server certificate (see @ref heThrowConnectError())
        @throw NETWORK-ACCESS-DENIED the sandbox denied a protocol's connection (see @ref heThrowConnectError())

        @note Caller holds async_race_lock.
    */
    private heAsyncTerminal(AsyncRace race) {
        try {
            if (!race.h2conn) {
                # the bound passed in the head start of HTTP/3 (not reached in practice: the bound is far longer)
                heCloseLegs(race.h3conn);
                throw "HTTPCLIENT-CONNECT-ERROR", sprintf("no protocol connected to %s in time",
                    http_client_msg_key(race.key));
            }
            heThrowConnectError(race.h3conn, race.h2conn, race.h1conn, race.key);
        } catch (hash<ExceptionInfo> ex) {
            heSetAsyncRaceOutcome(race, NOTHING, ex);
            removeAsyncRaceLocked(race.key);
            rethrow;
        }
    }

    #! Internal: starts another candidate of an async race; if it cannot be started, the race ends with the error
    /** Unlike the synchronous race, whose candidates are local to the call, the async race owns its state, so a
        candidate that cannot be created or submitted ends the race here: every candidate already started is closed
        and the race state is dropped (which clears the per-key creating gate), and the error is rethrown.

        @param race the in-flight race state
        @param protocol the protocol of the candidate: \c "h2" (@ref startRaceH2()) or \c "h1"
        (@ref startRaceH1())

        @note Caller holds async_race_lock.
    */
    private heStartAsyncLeg(AsyncRace race, string protocol) {
        @assert(protocol == "h2" || protocol == "h1");
        try {
            raceStep(race.race_call, "race-" + protocol, (race,));
        } catch (hash<ExceptionInfo> ex) {
            # a cleanup: it completes with a pending cancellation of the thread deferred, so that the race's claim of
            # the creation is released (qore#8891); the waiters see the error (qore#8913)
            defer_thread_cancel(\abandonAsyncRaceLocked(), race.key, heAsyncRaceError(race.key, ex));
            rethrow;
        }
    }

    #! Internal: creates + submits the H2 candidate when the race phase begins
    /** @note Caller holds async_race_lock. */
    private startRaceH2(AsyncRace race) {
        log(LoggerLevel::DEBUG,
            "happy eyeballs (async): starting H2 for %s (H3 still pending)", http_client_msg_key(race.key));
        Http2ClientConnection h2conn = newHttp2Connection(race.url_info, getConnectionProxyInfo(race.url_info),
            False);
        # the race owns the candidate as soon as it exists, so that it is closed if it cannot be submitted
        race.h2conn = h2conn;
        applyTcpUserTimeout(h2conn);
        h2conn.setControllerRef(controller);
        h2conn.setManagerContext(self, race.key);
        submitConnectionToController(race.key, h2conn);
        # the candidate signals the race's notifier when it settles; one that has settled already is read by the step
        h2conn.registerReadyNotifier(notifier: race.race_notifier);
    }

    #! Internal: creates + submits the H1 candidate when the server refused HTTP/2 via ALPN (see @ref heStartH1Leg())
    /** @note Caller holds async_race_lock. */
    private startRaceH1(AsyncRace race) {
        race.h1conn = heStartH1Leg(race.url_info, race.key);
        # the candidate signals the race's notifier when it settles; one that has settled already is read by the step
        race.h1conn.registerReadyNotifier(notifier: race.race_notifier);
    }

    #! Internal: arms a bounded race-phase recheck timer
    /** The timer is deliberately separate from connection readiness
        notifiers.  It signals the race's notifier so that the next step
        re-reads both candidates' state even if an outcome
        is not signaled.  @note Caller holds async_race_lock.
    */
    private armAsyncRaceRecheckTimer(AsyncRace race) {
        heAbandonRaceRecheckTimer(race);
        ownerStep("recheck-timer", (race,));
    }

    #! Internal: arms the recheck timer of an async race; a step of @ref ownerStep()
    /** @note Caller holds async_race_lock. */
    private:internal armAsyncRaceRecheckTimerIntern(AsyncRace race) {
        string key = race.key;
        race.race_recheck_timer_id = controller.addTimerDelay(
            milliseconds(AsyncHappyEyeballsRaceRecheckMs),
            sub () {
                Mutex al = HttpClientDeferredLog::lock(async_race_lock);
                on_exit HttpClientDeferredLog::unlock(al);
                if (async_races{key} !== race) {
                    return;
                }
                remove race.race_recheck_timer_id;
                race.race_notifier.notify();
            });
    }

    #! Internal: cancels a race's timers if still armed (idempotent)
    /** @note Caller holds async_race_lock. */
    private heAbandonTimers(AsyncRace race) {
        if (race.stagger_timer_id) {
            cancelOwnTimer(race.stagger_timer_id);
            remove race.stagger_timer_id;
        }
        heAbandonRaceRecheckTimer(race);
    }

    #! Internal: cancels a race-phase recheck timer if still armed (idempotent)
    /** @note Caller holds async_race_lock. */
    private heAbandonRaceRecheckTimer(AsyncRace race) {
        if (race.race_recheck_timer_id) {
            cancelOwnTimer(race.race_recheck_timer_id);
            remove race.race_recheck_timer_id;
        }
    }

    #! Internal: pool-inserts the race winner and drops the race state
    /** Mirrors the synchronous getConnection() tail (pool-insert + re-submit +
        reserve/release stream).  The loser was already closed by
        @ref heCommitWinner(); the winner was already submitted during the race
        (re-submitting the same controller key is idempotent, matching the sync
        path).  The submission sets the winner's idle timeout, as for every pooled connection.

        The winner of a race that the manager drove can have no caller waiting for it any more: it is pooled for later
        requests, as the winner of a synchronous race that went on in the background is, but only if the pool of the
        origin has room: when it already holds \c max_connections_per_host open connections (connections that a
        synchronous request created while the race ran, for example), the winner is closed, and its outcome is that
        it lost the race, as the waiters get one of the pooled connections (qore#8913).

        @param race the race
        @param winner the winner

        @return @ref True if the winner was pooled

        @note Caller holds async_race_lock.
    */
    private bool finishAsyncRace(AsyncRace race, HttpClientConnection winner) {
        string key = race.key;
        callAsyncRaceStepHook(key, "finish");
        # once the winner is pooled, other callers can take it as soon as the pool's lock is released: a failure from
        # then on ends the race without closing it (the teardown of the step then finds no race; qore#8891); False until
        # then, also when the full pool refuses the winner, as the return value of the method
        bool pooled = False;
        on_error if (pooled) {
            removeAsyncRaceLocked(key);
        }
        bool full;
        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            if (shutdown) {
                try { winner.close(); } catch () {}
                hash<ExceptionInfo> err = <ExceptionInfo>{
                    "err": "HTTPCLIENT-SHUTDOWN",
                    "desc": "connection manager is shutting down",
                };
                heSetAsyncRaceOutcome(race, NOTHING, err);
                removeAsyncRaceLocked(key);
                throw err.err, err.desc;
            }
            if (!poolRaceWinnerLocked(key, winner)) {
                full = True;
            } else {
                pooled = True;
                callAsyncRaceStepHook(key, "pooled");
                if (winner.tryReserveStream()) {
                    winner.releaseStreamReservation();
                }
            }
        }
        if (full) {
            HttpClientIoSocketAccess::setRaceOutcome(winner, NOTHING);
            closeUnpooledRaceWinner(key, winner);
        }
        removeAsyncRaceLocked(key);
        return pooled;
    }

    #! Internal: adds the winner of a happy-eyeballs race that no caller waits for to the pool, if it has room
    /** The winner of a synchronous race that went on in the background (@ref heStepBackgroundRace()) and that of an
        async race that the manager drove (@ref finishAsyncRace()) can have no caller waiting for them any more: they
        are pooled for later requests only while the pool of the origin holds fewer than \c max_connections_per_host
        open connections (see @ref countOpenPooledLocked(); connections that requests created while the race ran, for
        example), so that a race never takes the pool of its origin beyond the limit (qore#8913, qore#8956).  The
        winner is pooled and submitted to the I/O controller in one step (see @ref poolConnectionLocked()), so that a
        winner whose submission fails is not left in the pool (where requests would wait for it, as the controller never
        polls it): the exception is raised to the caller, whose error handling closes the winner; the caller closes a
        winner that the full pool refused with
        @ref closeUnpooledRaceWinner() once it has released the pool's lock.

        @param key the pool key
        @param winner the committed winner of the race

        @return @ref True if the winner was added to the pool, @ref False if the pool is full

        @note Caller holds pool_lock for writing.
    */
    private bool poolRaceWinnerLocked(string key, HttpClientConnection winner) {
        if (atConnectionLimitLocked(key)) {
            return False;
        }
        # pooled and submitted in one step under the same lock, as a new connection is: a winner whose submission fails
        # is taken out of the pool again, where requests would wait for it, as the controller never polls it; the
        # caller's error handling closes it
        return poolConnectionLocked(key, winner);
    }

    #! Internal: closes the winner of a happy-eyeballs race that was not pooled, as the pool of its origin was full
    /** See @ref poolRaceWinnerLocked(); the close is recorded with its reason (see @ref getStats()), with the
        cancellation of the thread deferred (see @ref closeOutsidePool())

        @param key the pool key
        @param winner the committed winner of the race

        @note Called without pool_lock.
    */
    private closeUnpooledRaceWinner(string key, HttpClientConnection winner) {
        closeOutsidePool(winner, sprintf("the pool of %s was full when it won its protocol race (happy eyeballs)",
            http_client_msg_key(key)));
    }

    #! Internal: records and closes the connections that the checkout scan of getConnection() evicted, when it succeeds
    /** Called without pool_lock when the scan's block is left without an error (qore#9128); the connections are taken
        from \a conns, so that the block's error handler, which runs if this raises, does not close them again.  When the
        scan returns a connection (with a stream reserved for the caller), an error of the cleanup (of the logger: the
        connections are closed and recorded in any case, see @ref closeEvictedConnections()) does not fail the call
        unless it is a cancellation, an interrupt or a sandbox limit (see @ref HttpClientHandOutStopErrors), which
        releases the reservation and is raised as it is; any other error is reported (see
        @ref reportHandOutCleanupError()), and the connection is handed out.  When the scan returns nothing (a
        connection is created next), an error of the cleanup is raised, as before.

        @param conns the connections that the scan evicted, which nothing else owns; emptied
        @param handed_out the connection that the scan returns, with a stream reserved for the caller, if any

        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT or SANDBOX-MEMORY-LIMIT the logger raised it for
        a message of the cleanup; the reservation on \a handed_out was released
    */
    private finishCheckoutEvictions(reference<list<HttpClientConnection>> conns, *HttpClientConnection handed_out) {
        list<HttpClientConnection> evicted = (remove conns) ?? ();
        if (!handed_out) {
            closeEvictedConnections(evicted, CheckoutEvictionReason);
            return;
        }
        try {
            closeEvictedConnections(evicted, CheckoutEvictionReason);
        } catch (hash<ExceptionInfo> ex) {
            # a stop error releases the reservation and is raised as it is (see HttpClientHandOutStopErrors)
            if (HttpClientHandOutStopErrors{ex.err}) {
                releaseUnhandedReservation(handed_out);
                rethrow;
            }
            reportHandOutCleanupError(handed_out, ex, "the log of a connection evicted at checkout");
        }
    }

    #! Internal: evicts the dead connections that getConnection()'s first scan found (qore#9128)
    /** Called only when the scan found dead connections, so that the pooled path makes no try frame.  Without a
        connection found, an error of the eviction is raised; with one, a stop error (see
        @ref HttpClientHandOutStopErrors) releases the reservation and is raised as it is, and any other error is
        reported (see @ref reportHandOutCleanupError())

        @param key the pool key
        @param dead_conns the dead connections that the scan found
        @param live_conn the connection that the scan found, with a stream reserved for the caller, if any

        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT or SANDBOX-MEMORY-LIMIT the logger raised it; the
        reservation on \a live_conn was released
    */
    private evictFirstScanDeadConnections(string key, list<HttpClientConnection> dead_conns,
            *HttpClientConnection live_conn) {
        try {
            evictConnections(key, dead_conns, True);
        } catch (hash<ExceptionInfo> ex) {
            if (!live_conn) {
                rethrow;
            }
            # a stop error releases the reservation and is raised as it is (see HttpClientHandOutStopErrors)
            if (HttpClientHandOutStopErrors{ex.err}) {
                releaseUnhandedReservation(live_conn);
                rethrow;
            }
            reportHandOutCleanupError(live_conn, ex, "the eviction of a dead connection");
        }
    }

    #! Internal: logs a connection that getConnection() hands out with a stream reserved for its caller (qore#9128)
    /** Called only with a logger, which is asked first whether it logs at \c DEBUG, so that nothing is formatted or
        passed on when it does not (and the pooled path makes no try frame of its own); an error of the logger, a
        direct call (not deferred), is handled as in @ref evictFirstScanDeadConnections(): a stop error releases the
        reservation and is raised as it is, and any other error is reported

        @param conn the connection that is handed out
        @param fmt the format of the message, with the connection's protocol, its ID and the pool key as its arguments
        @param key the pool key

        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT or SANDBOX-MEMORY-LIMIT the logger raised it; the
        reservation on \a conn was released
    */
    private logHandOut(HttpClientConnection conn, string fmt, string key) {
        try {
            if (logger.isEnabledFor(LoggerLevel::DEBUG)) {
                log(LoggerLevel::DEBUG, fmt, conn.getProtocol(), conn.getConnectionId(), key);
            }
        } catch (hash<ExceptionInfo> ex) {
            # a stop error releases the reservation and is raised as it is (see HttpClientHandOutStopErrors)
            if (HttpClientHandOutStopErrors{ex.err}) {
                releaseUnhandedReservation(conn);
                rethrow;
            }
            reportHandOutCleanupError(conn, ex, "the log of its acquisition");
        }
    }

    #! Internal: reports an error after the acquisition of a connection that is handed out (qore#9128)
    /** Called for an error that is not a stop error (see @ref HttpClientHandOutStopErrors; the callers raise those
        themselves, as they are, after they released the reservation): it does not fail the acquisition; it is reported
        to the manager's logger at \c ERROR, and the connection is handed out.  A stop error that the logger raises for
        the report releases the stream reserved on the connection and is raised as it is; any other error of the report
        is ignored.

        @param conn the connection that is handed out, with a stream reserved for the caller
        @param ex the error
        @param what what failed, for the report

        @throw THREAD-CANCELLED, PROGRAM-INTERRUPTED, SANDBOX-TIMEOUT or SANDBOX-MEMORY-LIMIT the logger raised one for
        the report; the reservation was released
    */
    private reportHandOutCleanupError(HttpClientConnection conn, hash<ExceptionInfo> ex, string what) {
        try {
            log(LoggerLevel::ERROR, "%s failed; connection %d is used: %s", what, conn.getConnectionId(),
                log_get_masked_exception_summary(ex));
        } catch (hash<ExceptionInfo> lex) {
            if (HttpClientHandOutStopErrors{lex.err}) {
                releaseUnhandedReservation(conn);
                rethrow;
            }
        }
    }

    #! Internal: releases the stream reserved on a connection that is not handed out, as its acquisition failed
    /** Called where an acquisition of getConnection() raises a stop error after it reserved a stream (qore#9128); an
        error of the release is ignored, as the acquisition's error is raised
    */
    private static releaseUnhandedReservation(*HttpClientConnection conn) {
        if (conn) {
            try {
                conn.releaseStreamReservation();
            } catch (hash<ExceptionInfo> ex) {
            }
        }
    }

    #! Internal: records and closes connections that were taken out of the pool, every one of them
    /** Called without pool_lock by the code that took the connections out of the pool: the checkout scan of
        getConnection() when its block is left, on every path, and the evictions (@ref evictConnections(),
        @ref evictDeadConnections()) (qore#9128).  Every connection is recorded and closed first, with the cancellation
        of the thread deferred over the whole loop (a loop statement is a cancellation point of its own, so a
        cancellation deferred only in each iteration would end the loop before the next one); the record calls no
        logger.  Then each close is logged: an error of the logger ends the logging and is raised as it is, with every
        connection closed and recorded.

        @param conns the connections, which nothing else owns
        @param reason why they are closed (see @ref recordClose())
        @param log_dead @ref True to log each one as a dead connection that is evicted
    */
    private closeEvictedConnections(list<HttpClientConnection> conns, string reason, bool log_dead = False) {
        closeRecorded(conns, reason, log_dead);
    }

    #! Internal: records and closes connections, every one of them, and logs it after that
    /** The one way to close connections with a reason: @ref recordClose() itself does not log, so that no message, and
        so no error of the logger, comes between the record and the close.  Everything is recorded and closed with the
        cancellation of the thread deferred (a loop statement is a cancellation point of its own, so a cancellation
        deferred only in each iteration would end the loop before the next one).  Then each close is logged: an error
        of the logger, also an interrupt or a sandbox limit, ends the logging and is raised as it is, with every
        connection closed and recorded.  Under a lock of the manager, or in another section of
        @ref HttpClientDeferredLog, the messages are passed on when the section ends.

        HttpClientConnection::close() logs a message of its own once the connection is closed: an error of the logger
        at that message is taken for an error of the close, so it is added to the log of the close and not raised.

        @param conns the connections
        @param reason why they are closed (see @ref recordClose())
        @param log_dead @ref True to log each one as a dead connection that is evicted
    */
    private closeRecorded(list<HttpClientConnection> conns, string reason, bool log_dead = False) {
        list<hash<auto>> entries = ();
        defer_thread_cancel(sub () {
            foreach HttpClientConnection conn in (conns) {
                # an unexpected error of the record leaves no connection open: the connection is closed, without the
                # log of its close
                *hash<auto> entry;
                try {
                    entry = recordClose(conn, reason);
                    if (Option::HAVE_LIBRARY_DEBUGGING && dbg_close_recorded_hook) {
                        dbg_close_recorded_hook(entry);
                    }
                } catch (hash<ExceptionInfo> ex) {
                }
                *string error;
                try {
                    conn.close();
                } catch (hash<ExceptionInfo> ex) {
                    error = log_get_masked_exception_summary(ex);
                }
                if (entry) {
                    push entries, entry + {"close_error": error};
                }
            }
        });
        foreach hash<auto> entry in (entries) {
            if (log_dead) {
                log(LoggerLevel::DEBUG, "evicting dead %s connection %d", entry.protocol, entry.connection_id);
            }
            logRecordedClose(entry);
        }
    }

    #! Internal: records the close of a connection that is not in the pool and closes it, with cancellation deferred
    /** The record takes a lock, a cancellation point: with the cancellation of the thread deferred
        (defer_thread_cancel()), a pending cancellation cannot leave the connection open with nobody to close it,
        whatever the error handling of the caller; the cancellation is raised at the next cancellation point after it
        (qore#8960)

        @param conn the connection, which nothing else owns
        @param reason why it is closed (see @ref recordClose())

        @note Called without pool_lock.
    */
    private closeOutsidePool(HttpClientConnection conn, string reason) {
        closeRecorded((conn,), reason);
    }

    #! Internal: returns @ref True if the pool of a key holds \c max_connections_per_host open connections
    /** Every check of the limit counts the same connections: the open connections that can take requests (see
        @ref countOpenPooledLocked(); qore#8960).  @note Caller holds pool_lock.
    */
    private bool atConnectionLimitLocked(string key) {
        int max = opts.max_connections_per_host;
        return max && countOpenPooledLocked(key) >= max;
    }

    #! Internal: returns @ref True if a request may not start the creation of an HTTP/1.1 connection for a key
    /** The open connections of the pool that can take requests (see @ref atConnectionLimitLocked()) and the HTTP/1.1
        connections that requests are creating (see @ref single_creations) fill \c max_connections_per_host, so that
        the requests that create HTTP/1.1 connections at the same time start no more creations than the pool has room
        for (qore#8933).  The pool itself is checked with @ref atConnectionLimitLocked() when a connection is added
        to it, as for every other connection.

        @note Caller holds pool_lock.
    */
    private bool atSingleCreationLimitLocked(string key) {
        int max = opts.max_connections_per_host;
        return max && countOpenPooledLocked(key) + (single_creations{key} ?? 0) >= max;
    }

    #! Internal: reserves a stream of the pooled connection with the fewest streams, for a request at the limit
    /** Called when the pool of the key holds \c max_connections_per_host open connections (see
        @ref atConnectionLimitLocked()), so that no connection can be created: a closed or draining connection takes no
        request, a leased connection belongs to its session, and a connection is handed only to code whose network
        sandbox allows it; of the others, one with the fewest active streams is picked.  The synchronous requests
        (@ref getConnection()) and the async callers (@ref takeAtLimitForAsyncLocked()) share it (qore#8964).

        The sandbox of the calling code cannot decide on a connection that is still being made for code under another
        sandbox, as its address is not known yet: if no other connection can take the request, the caller is given all
        such connections in \a undecided, waits until one of them is made or has failed, and scans the pool again
        (qore#10221).  An established connection that the sandbox does not allow stays refused, and with a connect
        timeout of 0, which makes no wait, one that is still being made is refused as well.

        @param key the pool key
        @param undecided set to the connections to wait for, if any; no stream of them is reserved, and the caller uses
        them for nothing but the wait
        @param creating the number of connections being created that take places of the limit

        @return the connection, with a stream reserved for the caller, or @ref nothing if \a undecided is set, or if a
        connection closed since the caller found the limit reached, so that there is a place for a new one: the I/O
        thread closes a connection without the pool's lock

        @throw HTTPCLIENT-CAPACITY-ERROR no pooled connection can take a request
        @throw NETWORK-ACCESS-DENIED no pooled connection can take a request, and the sandbox of the calling code
        allows the use of none of the open ones (the denial of the first)

        @note Caller holds pool_lock for writing.
    */
    private *HttpClientConnection reserveAtLimitLocked(string key, reference<*list<HttpClientConnection>> undecided,
            int creating = 0) {
        list<HttpClientConnection> candidates;
        *HttpClientConnection sandbox_refused;
        list<HttpClientConnection> being_made = ();
        int min_streams = MAXINT;
        foreach HttpClientConnection conn in (pool{key}) {
            if (conn.isClosed() || conn.isDraining() || conn.isLeased()) {
                continue;
            }
            # read before the sandbox decides: the address is recorded before the connection reports that it is ready,
            # so the refusal of a connection that was ready is final
            bool settled = conn.isReady();
            if (!conn.sandboxAllowsUse()) {
                # with a connect timeout of 0, the request does not wait
                if (!settled && opts.connect_timeout) {
                    push being_made, conn;
                } else if (!sandbox_refused) {
                    sandbox_refused = conn;
                }
                continue;
            }
            int streams = conn.getActiveStreamCount();
            if (streams < min_streams) {
                min_streams = streams;
                candidates = (conn,);
            } else if (streams == min_streams) {
                push candidates, conn;
            }
        }
        if (candidates) {
            HttpClientConnection best = candidates.size() == 1
                ? candidates[0]
                : candidates[rand() % candidates.size()];
            if (best.tryReserveStream()) {
                log(LoggerLevel::DEBUG, "using %s connection %d with %d streams to %s (at connection limit)",
                    best.getProtocol(), best.getConnectionId(), min_streams, http_client_msg_key(key));
                return best;
            }
        }
        if (being_made) {
            undecided = being_made;
            return;
        }
        if (!candidates && sandbox_refused) {
            # no further connection can be opened, and the sandbox does not allow the open ones: raise its denial
            sandbox_refused.checkSandboxUse();
        }
        int open = countOpenPooledLocked(key);
        if (open + creating < opts.max_connections_per_host) {
            return;
        }
        throw "HTTPCLIENT-CAPACITY-ERROR", sprintf("all %d connections to %s have reached the concurrent stream limit",
            open, http_client_msg_key(key));
    }

    #! Internal: returns the number of open connections in the pool of a key that can take new requests
    /** Closed and draining connections are not counted: a draining connection takes no new request, and the pool's
        cleanup removes it.  Every check of \c max_connections_per_host counts these (qore#8960).
        @note Caller holds pool_lock.
    */
    private int countOpenPooledLocked(string key) {
        int rv = 0;
        foreach HttpClientConnection conn in (pool{key}) {
            if (!conn.isClosed() && !conn.isDraining()) {
                ++rv;
            }
        }
        return rv;
    }

    #! Internal: removes a race from the map + clears the sync creating gate
    /** Idempotent.  Cancels any remaining timers and, if this race set
        the per-key @c creating flag, clears it and broadcasts @c create_cond so
        a waiting sync getConnection() wakes and reuses the pooled winner; then notifies the race's waiters and drops
        its count in @ref in_flight.  The outcome of the race is recorded on its candidates before.
        @note Caller holds async_race_lock.  Does not close connections.
    */
    private removeAsyncRaceLocked(string key) {
        if (!async_races.hasKey(key)) {
            return;
        }
        AsyncRace race = remove async_races{key};
        # a cleanup: it completes with a pending cancellation of the thread deferred, so that the race's claim is
        # released (see releaseCreation())
        defer_thread_cancel(\endAsyncRace(), key, race);
    }

    #! Internal: ends a race removed from the map; see removeAsyncRaceLocked()
    /** Its timers are cancelled, its claim is released, the race's own count in @ref in_flight is dropped (the race's
        watch completes at once, as its notifier is signaled; the watch keeps a count of its own until its step, which
        finds the race ended, has run: see heWatchAsyncRaceIntern()), and its waiters are notified, in this order, so
        that a waiter that wakes finds the race's work done
    */
    private endAsyncRace(string key, AsyncRace race) {
        on_exit {
            # the callers that wait for the race see its end (one that deleted its notifier no longer waits)
            foreach auto n in (race.waiters) {
                try { n.notify(); } catch () {}
            }
            race.waiters = ();
        }
        on_exit if (race.driven) {
            race.driven = False;
            try { race.race_notifier.notify(); } catch () {}
            in_flight.dec();
        }
        on_exit if (race.creating_claim) {
            Mutex cl = HttpClientDeferredLog::lock(create_mutex);
            on_exit HttpClientDeferredLog::unlock(cl);
            releaseCreationLocked(key, race.creating_claim);
        }
        heAbandonTimers(race);
        if (*int safety_timer = remove race.safety_timer) {
            cancelOwnTimer(safety_timer);
        }
    }

    #! Returns @ref True if the given connection is a leg of an unresolved happy-eyeballs race
    /** A happy-eyeballs race connects over HTTP/3 and HTTP/2 in parallel, and over HTTP/1.1 once the server
        refused HTTP/2 via ALPN, and keeps whichever connects first.  While the race is unresolved any candidate
        may close without that saying anything about the endpoint: an HTTP/3 leg failing against a host that
        simply does not serve HTTP/3 is the expected outcome, and the race goes on to win over HTTP/2.

        A caller that tracks connect failures — the connection-monitor ping operation, for one — must not
        count such a leg as a failed connection attempt, or an \c "auto" connection to any host without
        HTTP/3 fails its ping instead of falling back: the manager drives the race to its end, and the caller waits
        for it (see @ref acquireConnectionAsync()).  Once the race has ended, the outcome of the leg says whether it
        lost the race (@ref HttpClientConnection::lostRace() "lostRace()"), which is not a failed attempt either, or
        the race failed (@ref HttpClientConnection::getRaceError() "getRaceError()"); the outcome is recorded before
        the race leaves the races in flight, so a caller that reads it after this method returned @ref False for the
        leg sees it (qore#8913).

        @param candidate the connection to test, if any

        @return @ref True if a race is still in flight and \a candidate is one of its candidates

        @since HttpClientIo 1.0
    */
    bool isUnresolvedRaceLeg(*HttpClientConnection candidate) {
        if (!candidate) {
            return False;
        }
        Mutex al = HttpClientDeferredLog::lock(async_race_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        foreach AsyncRace race in (async_races.iterator()) {
            if (race.h3conn === candidate || (race.h2conn && race.h2conn === candidate)
                    || (race.h1conn && race.h1conn === candidate)) {
                return True;
            }
        }
        return False;
    }

    #! Returns the error of a TCP connection that failed in a protocol race that still goes on
    /** While the race goes on over HTTP/3, a TCP connection of it that failed is not reported, as HTTP/3 can still win.
        A request that ends at its time limit meanwhile has no other reason to give: for example, a server with an
        untrusted certificate behind a firewall that drops UDP packets lets the HTTP/3 connection wait until the end
        (qore#9096).

        @param candidate a candidate of the race, if any

        @return the error of the HTTP/1.1 connection of the race if it has one, or else of its HTTP/2 connection, or
        @ref nothing if \a candidate is in no race that goes on, or this connection did not fail; a refusal of HTTP/2
        via ALPN is not returned, as HTTP/1.1 is tried after it

        @see withFailedLegError()

        @since HttpClientIo 1.28
    */
    *hash<auto> getUnresolvedRaceError(*HttpClientConnection candidate) {
        if (!candidate) {
            return;
        }
        # the error is read with the lock held: the end of the race closes the losers, which records an error as well
        Mutex al = HttpClientDeferredLog::lock(async_race_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        foreach AsyncRace race in (async_races.iterator()) {
            if (race.h3conn === candidate || (race.h2conn && race.h2conn === candidate)
                    || (race.h1conn && race.h1conn === candidate)) {
                return heGetTcpError(race.h2conn, race.h1conn);
            }
        }
    }

    #! Internal: returns the error of the TCP connections of a protocol race
    /** @param h2conn the HTTP/2 candidate, if any
        @param h1conn the HTTP/1.1 candidate, if any

        @return the error of the HTTP/1.1 candidate if there is one, or else of the HTTP/2 candidate, or @ref nothing
        if it did not fail.  The refusal of HTTP/2 via ALPN is not returned: HTTP/1.1 is tried after it, so it is not
        the reason that no TCP connection could be used
    */
    private static *hash<auto> heGetTcpError(*HttpClientConnection h2conn, *HttpClientConnection h1conn) {
        *HttpClientConnection conn = h1conn ?? h2conn;
        if (conn && heSettled(conn)) {
            *hash<auto> err = conn.getPollOperation().getError();
            if (!isDefinitiveH2AlpnRefusal(err)) {
                return err;
            }
        }
    }

    #! Internal: submits a connection poll operation to the controller
    /** @param key the endpoint key of the pool
        @param conn the connection to submit
        @param initial if True, log the initial submission (suppressed on re-submit to reduce noise)
    */
    private submitConnectionToController(string key, HttpClientConnection conn,
            bool initial = True) {
        if (needsOwnerCall()) {
            ownerStep("submit", (key, conn, initial));
        } else {
            submitConnectionToControllerIntern(key, conn, initial);
        }
    }

    #! Sets the maximum size of the response bodies that the poll operation of a connection receives whole
    private:internal static setConnectionBodySize(HttpClientPollOperation op, int max_size) {
        if (op instanceof Http1ClientPollOperation) {
            cast<Http1ClientPollOperation>(op).setMaxResponseBodySize(max_size);
        } else if (op instanceof Http2ClientPollOperation) {
            cast<Http2ClientPollOperation>(op).setMaxResponseBodySize(max_size);
        } else if (op instanceof Http3ClientPollOperation) {
            cast<Http3ClientPollOperation>(op).setMaxResponseBodySize(max_size);
        }
    }

    #! Applies the maximum size of a response body to a connection that a request takes, if a limit lowered it
    /** The connection can be older than the limit: its poll operation got the maximum size when it was submitted.  Done
        for each request, so that no connection is missed that was being made when the limit was set (qore#10305)
    */
    private:internal limitConnectionBodySize(HttpClientConnection conn) {
        if (body_size_limit) {
            setConnectionBodySize(conn.getPollOperation(), opts.max_response_body_size);
        }
    }

    #! Internal: submits a connection to the controller as the manager's own code; see submitConnectionToController()
    /** The operation runs for the manager, whoever's request opened the connection (qore#9806)
    */
    private:internal submitConnectionToControllerIntern(string key, HttpClientConnection conn, bool initial) {
        HttpClientPollOperation op = conn.getPollOperation();
        # the socket of the poll operation, the object that HttpClientConnection::getSocket() returns as well, which
        # a caller takes over with it after a 101 response (qore#7500)
        Socket sock = HttpClientIoSocketAccess::socketOf(conn.getPollOperation());
        string controller_key = sprintf("%s:conn:%d", owner_id, conn.getConnectionId());

        if (initial) {
            log(LoggerLevel::DEBUG, "submitting %s connection %d to controller for %s",
                conn.getProtocol(), conn.getConnectionId(), http_client_msg_key(key));
            # Set manager context once — connection_ref is already set in the
            # connection impl constructor via poll_op.setConnection(self)
            conn.setManagerContext(self, key);

            # Install the proactive idle timeout for H1/H2 connections (nginx
            # upstream keepalive_timeout model).  H3 relies on ngtcp2's built-in
            # idle timer negotiated via QUIC max_idle_timeout transport
            # parameter, so skip it there.
            # NOTE: Qore's "timeout" type is an int representing milliseconds;
            # pass it directly to the poll op's setIdleTimeout(int) method.
            if (op instanceof Http1ClientPollOperation) {
                cast<Http1ClientPollOperation>(op).setIdleTimeout(opts.idle_timeout);
            } else if (op instanceof Http2ClientPollOperation) {
                cast<Http2ClientPollOperation>(op).setIdleTimeout(opts.idle_timeout);
                # Set keepalive ping at half the idle timeout so dead connections
                # are detected before the idle timer fires and evicts them.
                cast<Http2ClientPollOperation>(op).setPingInterval(opts.idle_timeout / 2);
            }

            # a response body that is returned whole is limited as it is received
            if (opts.max_response_body_size > 0) {
                setConnectionBodySize(op, opts.max_response_body_size);
            }

            # response bodies are returned as received, as HTTP/3 bodies are: the stream handle decodes text by the
            # rules shared by all HTTP clients, unless the request needs the octets of the body (see
            # HttpClientStreamHandle::setDecodeText())
            if (op instanceof Http1ClientPollOperation) {
                cast<Http1ClientPollOperation>(op).setDecodeBody(False);
            } else if (op instanceof Http2ClientPollOperation) {
                cast<Http2ClientPollOperation>(op).setDecodeBody(False);
            }
        }

        # Use no timeout (-1) for the controller operation.  The H1/H2/H3
        # poll operations are long-lived (they handle multiple request/response
        # cycles on a single connection).  The connect timeout is handled
        # internally by the poll operation's connect state, and request timeouts
        # are handled by FutureImpl::get() in HttpClientStreamHandle::request().
        # Using connect_timeout here caused the controller to kill the operation
        # after connect_timeout seconds, even though it was in the middle of a
        # request/response cycle with a longer timeout.
        #
        # has_on_complete=True: HttpClientPollOperation inherits onComplete()
        # from the Qore-level base class, but the C++/Qore multiple-inheritance
        # resolution in AsyncIoController::submit() (lib/AsyncIoControllerPriv.cpp
        # lines 710-727) may return the AbstractPollOperation no-op from the
        # wrong parent.  Force dispatch explicitly so HttpClientPollOperation::
        # onComplete() fires and handleConnectionResult() removes idle-closed,
        # errored, and proactively-timed-out connections from the pool.
        controller.submit(info: <SocketPollOperationInfo>{
            "sock": sock,
            "spop": op,
            "key": controller_key,
            "owner": owner_id,
            "to": -1,
            "has_on_complete": True,
        });
    }

    #! Internal: handles connection result from poll operation completion
    /** A connection that ended is closed and leaves the pool in any case: also if the time of the sandboxed code that
        made the manager is over, or if its sandbox was stopped.  Such code gets no lock any more, so the end of a
        connection is processed with the cancellation of the thread deferred.  A connection that did not end stays in
        the pool, and is closed only if its I/O operation cannot go on.  Code of a trusted sandbox (see
        @ref SandboxManager::setUncontrolledApiPolicy()) that is called here, such as a logger, is not ended by a limit
        or an interruption either until the end is processed; see defer_thread_cancel()
    */
    handleConnectionResult(string key, HttpClientConnection conn,
            hash<SocketPollResultInfo> result) {
        HttpClientIoSocketAccess::setManagerHasResult(conn);
        if (result.canceled) {
            log(LoggerLevel::DEBUG, "connection %d canceled", conn.getConnectionId());
            return;
        }

        if (result.ex) {
            defer_thread_cancel(sub () { handleConnectionError(key, conn, result.ex); });
            return;
        }

        bool ended;
        # set if the connection drains; it takes the lock of the connection, so it is not asked for again below
        *int outstanding_streams;
        defer_thread_cancel(sub () { ended = handleConnectionEnd(key, conn, \outstanding_streams); });
        if (ended) {
            return;
        }

        try {
            conn.getPollOperation().continueReading();
        } catch (hash<ExceptionInfo> ex) {
            defer_thread_cancel(sub () {
                endConnection(key, conn, "could not go on reading", "continueReading error", ex);
            });
            return;
        }
        # Re-submit with initial=False to suppress redundant log line; a connection that cannot be submitted again is
        # closed and leaves the pool, so that no request waits for a connection that the controller never polls
        try {
            submitConnectionToController(key, conn, False);
        } catch (hash<ExceptionInfo> ex) {
            defer_thread_cancel(sub () {
                endConnection(key, conn, "could not be submitted again", "could not be submitted again", ex);
            });
            return;
        }
        if (exists outstanding_streams) {
            log(LoggerLevel::DEBUG,
                "connection %d is draining (GOAWAY received, outstanding=%d)",
                conn.getConnectionId(), outstanding_streams);
        }
    }

    #! Internal: closes and removes a connection whose poll operation raised an exception
    private:internal handleConnectionError(string key, HttpClientConnection conn, hash<ExceptionInfo> ex) {
        on_exit {
            try {
                conn.close();
            } catch (hash<ExceptionInfo> close_ex) {
                try {
                    log(LoggerLevel::DEBUG, "connection %d close after error: %s",
                        conn.getConnectionId(), log_get_masked_exception_summary(close_ex));
                } catch () {}
            }
            removeConnectionFromPool(key, conn);
        }
        # everything that later requests need is remembered before the first message is logged: an error of the
        # logger must not make the next request repeat the attempt that failed
        hash<auto> close_entry = recordClose(conn, sprintf("its I/O operation failed: %s",
            log_get_masked_exception_summary(ex)));
        bool h1_fallback = conn.getProtocol() == "h2" && isDefinitiveH2AlpnRefusal(ex);
        # Cache the h1 fallback only on a definitive refusal of HTTP/2 by
        # the endpoint; see isDefinitiveH2AlpnRefusal() for why the broader
        # isH2cIncompatible() set must not be used here (this callback runs
        # on the I/O thread and cannot see the sibling H3 candidate)
        if (h1_fallback) {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            cacheProtocol(key, "h1");
        }
        # logs its message after the family is remembered
        recordH3FamilyFailure(key, conn, ex.err);
        logRecordedClose(close_entry);
        if (h1_fallback) {
            log(LoggerLevel::DEBUG, "%s refused HTTP/2 via ALPN, caching h1 fallback", http_client_msg_key(key));
        }
        log(LoggerLevel::ERROR, "connection %d error: %s",
            conn.getConnectionId(), log_get_masked_exception_summary(ex));
    }

    #! Internal: updates the state of a connection, and closes and removes it if it ended
    /** @param key the key of the connection in the pool
        @param conn the connection
        @param outstanding_streams set to the number of streams in progress if the connection drains

        @return @ref True if the connection ended
    */
    private:internal bool handleConnectionEnd(string key, HttpClientConnection conn,
            reference<*int> outstanding_streams) {
        try {
            conn.handlePollResult();
        } catch (hash<ExceptionInfo> ex) {
            endConnection(key, conn, "could not be processed", "state update error", ex);
            return True;
        }

        if (conn.getPollOperation().isClosed() || conn.getPollOperation().hasError()) {
            handleConnectionClosed(key, conn);
            return True;
        }

        if (!conn.isDraining()) {
            return False;
        }
        outstanding_streams = conn.getOutstandingStreamCount();
        if (outstanding_streams) {
            return False;
        }
        on_exit removeConnectionFromPool(key, conn);
        closeRecorded((conn,), "the server sent GOAWAY, and its streams completed");
        log(LoggerLevel::DEBUG,
            "connection %d drained after GOAWAY; removing from pool",
            conn.getConnectionId());
        return True;
    }

    #! Internal: closes and removes a connection whose poll operation closed
    private:internal handleConnectionClosed(string key, HttpClientConnection conn) {
        on_exit {
            # Close the connection to notify pending streams — their
            # Promises are rejected so threads in f.get() wake up
            # instead of waiting until request_timeout
            try { conn.close(); } catch () {}
            removeConnectionFromPool(key, conn);
        }
        # Cache the h1 fallback only on a definitive ALPN refusal; see handleConnectionError()
        *hash<auto> op_err = conn.getPollOperation().getError();
        # remembered before the first message is logged, as above
        hash<auto> close_entry = recordClose(conn, op_err
            ? sprintf("its I/O operation closed: %s", log_get_masked_exception_summary(op_err))
            : "its I/O operation closed");
        bool h1_fallback = conn.getProtocol() == "h2" && isDefinitiveH2AlpnRefusal(op_err);
        if (h1_fallback) {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            cacheProtocol(key, "h1");
        }
        recordH3FamilyFailure(key, conn, op_err.err);
        logRecordedClose(close_entry);
        if (h1_fallback) {
            log(LoggerLevel::DEBUG, "%s refused HTTP/2 via ALPN, caching h1 fallback", http_client_msg_key(key));
        }
        log(LoggerLevel::DEBUG, "connection %d closed", conn.getConnectionId());
    }

    #! Internal: closes and removes a connection that cannot go on
    private:internal endConnection(string key, HttpClientConnection conn, string reason, string msg,
            hash<ExceptionInfo> ex) {
        on_exit removeConnectionFromPool(key, conn);
        # the reason is logged and given by getStats(): its description is masked as in the log message
        closeRecorded((conn,), sprintf("its I/O operation %s: %s", reason, log_get_masked_exception_summary(ex)));
        log(LoggerLevel::ERROR, "connection %d %s: %s", conn.getConnectionId(), msg,
            log_get_masked_exception_summary(ex));
    }

    #! Internal: removes a connection from the pool
    /** When a connection ends, this method is called with the cancellation of the thread deferred, so that it removes
        the connection also if the time of the code that made the manager is over.  Restricted code never runs in this
        way: an override in a class of such code can leave the connection in the pool of its own manager then.
    */
    private removeConnectionFromPool(string key, HttpClientConnection conn) {
        RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
        on_exit HttpClientDeferredLog::writeUnlock(al);
        if (!pool.hasKey(key)) {
            return;
        }
        list<HttpClientConnection> conns = pool{key};
        list<HttpClientConnection> keep = ();
        foreach HttpClientConnection c in (conns) {
            if (c.getConnectionId() != conn.getConnectionId()) {
                push keep, c;
            }
        }
        if (keep.size() > 0) {
            pool{key} = keep;
        } else {
            remove pool{key};
        }
    }

    #! Decides whether a request that failed is sent again, and prepares the connection pool for the next attempt
    /** Every API that sends requests makes this decision: @ref request(), @ref HttpClientRequestPollOperation (and so
        @ref requestAsync()), and the request operations of the RestClientIo module.  A request is sent again, on a
        connection acquired anew:
        - whatever its method, if the server refused it without processing it (see
          @ref isRefusedRequestErrorStatic()), if it was not submitted, or if it was never written because the
          server closed the pooled HTTP/1.1 connection just before (see @ref isUnsentRequestErrorStatic()), also
          when the server's data came before the first request on a connection taken from the pool
        - once, if its HTTP/3 connection closed or failed to read, and it was not submitted, its method is idempotent
          (RFC 9110 section 9.2.2), or it was never written (see @ref isUnsentRequestErrorStatic())
        - if its connection failed or was at capacity, and it was not submitted, or its method is idempotent

        All of them are bounded by the \c max_request_retries option, except that an attempt that failed only because
        the server ended the pooled connection that the attempt took does not use it up, up to
        @ref HttpClientIo::MaxRecycledResends times for the request (see @ref isUncountedResend()).  A request that is
        pinned to a persistent
        session is never sent again, and a timeout (\c HTTPCLIENT-TIMEOUT) is never a reason to send a request again
        here: the deadline of a poll operation is the caller's, and @ref request() handles the timeout of an attempt
        on a reused connection itself.

        @param url the URL of the request; only scheme, host, and port are used
        @param method the request method
        @param stream the stream of the failed attempt, if one was acquired
        @param ex the error that ended the attempt
        @param state the decisions made for the request so far; updated when the request is sent again

        @return @ref True if the request is to be sent again, @ref False if the error ends the request

        @since HttpClientIo 1.0
    */
    bool resendRequest(string url, string method, *HttpClientStreamHandle stream, hash<ExceptionInfo> ex,
            reference<hash<HttpClientResendInfo>> state) {
        # a pinned persistent-session request must never be sent on another connection: that would break the
        # connection-scoped transaction affinity
        if (getPinnedConnection()) {
            return False;
        }
        # HTTPCLIENT-TIMEOUT is also a connection error (see isConnectionErrorStatic()), but a request's deadline
        # is never a reason to send it again
        if (ex.err == "HTTPCLIENT-TIMEOUT") {
            return False;
        }
        int max_retries = opts.max_request_retries;
        # an attempt that failed only because the server ended an established pooled connection does not use up the
        # retries, up to MaxRecycledResends times (qore#9143; see isUncountedResend())
        bool recycled = isUncountedResend(stream, ex, state.recycled);
        if (!recycled && state.retries >= max_retries) {
            return False;
        }
        string counted = recycled ? " (a recycled pooled connection, not counted)" : "";
        if (isRefusedRequestErrorStatic(ex.err)) {
            countResend(\state, recycled);
            evictDeadConnections(url);
            log(LoggerLevel::DEBUG, "the server did not process the request (%s); sending it again%s (%d/%d)",
                log_get_masked_exception_code(ex), counted, state.retries, max_retries);
            return True;
        }
        # HTTP3-CONNECTION-CLOSED / HTTP3-READ-ERROR are retried once only — see acquireAndStartStreaming for the
        # rationale
        if (isHttp3ConnectionCloseError(ex.err)) {
            if ((state.h3_close_retried && !recycled) || !canRetryRequest(method, stream, ex)) {
                return False;
            }
            if (!recycled) {
                state.h3_close_retried = True;
            }
            countResend(\state, recycled);
            evictDeadConnections(url);
            log(LoggerLevel::DEBUG, "%s; sending the request again%s on a fresh connection (%d/%d)",
                log_get_masked_exception_code(ex),
                recycled ? counted : " once", state.retries, max_retries);
            return True;
        }
        if ((isCapacityError(ex.err) || isConnectionError(ex.err) || isUnsentOnPooledConnection(ex, stream))
                && canRetryRequest(method, stream, ex)) {
            countResend(\state, recycled);
            if (isConnectionError(ex.err) || isUnsentOnPooledConnection(ex, stream)) {
                # h2c failure on plain HTTP → fall back to h1 for this host
                {
                    # also if the logger throws in the call: the failed connection must leave the pool
                    on_exit evictDeadConnections(url);
                    handleProtocolFallback(url, ex.err, ex.arg, stream);
                }
                log(LoggerLevel::DEBUG, "connection error %s, evicting and retrying%s (%d/%d)",
                    log_get_masked_exception_code(ex), counted,
                    state.retries, max_retries);
            } else {
                log(LoggerLevel::DEBUG, "capacity error %s (retry %d/%d)", log_get_masked_exception_code(ex),
                    state.retries, max_retries);
            }
            return True;
        }
        return False;
    }

    #! Counts an attempt that is sent again: in the retries, or for a recycled pooled connection, apart (qore#9143)
    private static countResend(reference<hash<HttpClientResendInfo>> state, bool recycled) {
        if (recycled) {
            ++state.recycled;
        } else {
            ++state.retries;
        }
    }

    #! Returns @ref True if a failed attempt is sent again without using up the retries (qore#9143)
    /** That is, if the attempt failed only because the server ended the pooled connection that it took (see
        @ref isRecycledConnectionFailure()), the \c max_request_retries option is not 0, and the request was not sent
        again so @ref HttpClientIo::MaxRecycledResends times already.  Past that bound, such an attempt counts as any
        other, so that the attempts of a request are bounded whatever the server does.

        @param stream the stream of the failed attempt, if one was acquired
        @param ex the error of the attempt
        @param recycled_count the number of times the request was already sent again without counting
    */
    private bool isUncountedResend(*HttpClientStreamHandle stream, hash<ExceptionInfo> ex, int recycled_count) {
        return opts.max_request_retries > 0 && recycled_count < MaxRecycledResends
            && isRecycledConnectionFailure(stream, ex);
    }

    #! Returns @ref True if an attempt failed only because the server ended a pooled connection that was established
    /** The attempt took a connection from the pool that was ready (it had connected and answered with its protocol)
        and that carried a request before (see @ref HttpClientStreamHandle::wasConnectionServed(); a connection that
        only connected, as the one that @ref HttpClientRequestPollOperation connects before it takes a stream for its
        request, was not recycled by the server),
        the connection no longer takes requests (it is draining after a GOAWAY, it is closed, or its I/O failed), and
        the attempt failed with an error that sends a request again (a connection error, a refused or unsent request,
        the end of an HTTP/3 connection), not with a timeout or a capacity limit.  A server ends such a connection at
        any time (a GOAWAY after a number of requests, an HTTP/3 session that it closes), and a client that shares the
        pool with others can take it a moment before: that the server recycled it says nothing about the request or
        the server.  Such an attempt is sent again without using up the \c max_request_retries option (nor the single
        resend after the end of an HTTP/3 connection), up to a bound (see @ref isUncountedResend()).

        A request that the server refused on a connection that still takes requests (a stream reset with
        REFUSED_STREAM or H3_REQUEST_REJECTED, which a server sends for a request that it does not process now) is not
        such a failure: the server, not the end of the connection, refused it, and it counts as any other.

        @param stream the stream of the failed attempt, if one was acquired
        @param ex the error of the attempt
    */
    private bool isRecycledConnectionFailure(*HttpClientStreamHandle stream, hash<ExceptionInfo> ex) {
        return stream && stream.wasConnectionServed() && stream.wasConnectionReady()
            && ex.err != "HTTPCLIENT-TIMEOUT" && !isCapacityError(ex.err)
            && (isRefusedRequestErrorStatic(ex.err) || isConnectionError(ex.err)
                || isHttp3ConnectionCloseError(ex.err) || isUnsentRequestErrorStatic(ex))
            && connectionEnded(HttpClientIoSocketAccess::connectionOf(stream));
    }

    #! Returns @ref True if the connection takes no more requests: it is draining or closed, or its I/O failed
    private static bool connectionEnded(HttpClientConnection conn) {
        return conn.getConnectionState() != HttpClientConnectionState::Ready || conn.getPollOperation().hasError();
    }

    #! Returns @ref True for the errors of a request that the server refused without processing it
    /** \c HTTP2-STREAM-REFUSED is a stream closed with REFUSED_STREAM (RFC 9113 section 8.7), which nghttp2 also uses
        for a stream that the server's GOAWAY excludes; \c HTTP3-REQUEST-REJECTED is a stream reset with
        H3_REQUEST_REJECTED (RFC 9114 section 4.1.1).  Such a request can be sent again on another connection whatever
        its method.

        @param err the error code
        @return @ref True if the error means that the server did not process the request

        @since HttpClientIo 1.0
    */
    static bool isRefusedRequestErrorStatic(string err) {
        # the only place that names both codes: SendOnce.qtest (checkOneRefusal()) finds this line by its text
        return err == "HTTP2-STREAM-REFUSED" || err == "HTTP3-REQUEST-REJECTED";
    }

    #! Internal: checks if an error indicates a capacity limit
    private bool isCapacityError(string err) {
        return err == "HTTP1-CAPACITY-ERROR"
            || err == "HTTP2-CAPACITY-ERROR"
            || err == "HTTP3-CAPACITY-ERROR"
            || err == "HTTPCLIENT-CAPACITY-ERROR";
    }

    #! Records that a previous attempt or a previous hop already submitted the request (qore#10441)
    /** Only override evidence that could make a later failure look like a refused or unsent request.
        Leave application exceptions, including typed response arguments, as the caller received them.

        @param err the error code of the later attempt
        @param arg the exception argument of the later attempt
        @return the original argument or a copy with the submission evidence, preserving non-hash
        arguments under \c original_arg

        @since %HttpClientIo 1.51
    */
    static auto afterSubmission(string err, auto arg) {
        if (!inlist(err, ("SOCKET-CONNECT-ERROR", "HTTPCLIENT-CONNECT-ERROR", "HTTP-CLIENT-CONNECT-ERROR"))
                && !isRefusedRequestErrorStatic(err)
                && !(arg.typeCode() == NT_HASH && arg.hasKey("request_sent") && arg.request_sent === False)) {
            return arg;
        }
        return withRequestSent(arg, True);
    }

    #! Returns the argument of an exception with \c request_sent set
    private:internal static hash<auto!> withRequestSent(auto arg, bool sent) {
        hash<auto!> rv = arg.typeCode() == NT_HASH ? {} + arg : {};
        if (arg.typeCode() != NT_HASH) {
            rv.original_arg = arg;
        }
        rv.request_sent = sent;
        return rv;
    }

    #! Returns @ref True if the argument of an exception says whether the request was sent
    private:internal static bool hasRequestSent(auto arg) {
        return arg.typeCode() == NT_HASH && arg.hasKey("request_sent");
    }

    #! Internal: checks if a method can be retried after request submission
    private bool isIdempotentMethod(string method) {
        return isIdempotentMethodStatic(method);
    }

    #! Returns whether the method alone permits another submission
    /** @param method the HTTP method
        @return @ref True for the idempotent methods of RFC 9110
        @since %HttpClientIo 1.51
    */
    static bool isIdempotentMethodStatic(string method) {
        string m = toupper(method);
        return m == "GET"
            || m == "HEAD"
            || m == "PUT"
            || m == "DELETE"
            || m == "OPTIONS"
            || m == "TRACE";
    }

    #! Internal: checks if the failure happened before request submission
    /** Before stream submission, the failure is connection-only: no request
        has been put on the wire, so retrying is safe for any HTTP method.
    */
    private bool isConnectionOnlyFailure(*HttpClientStreamHandle stream) {
        return !(stream && stream.isSubmitted());
    }

    #! Internal: checks if a failed request may be retried safely
    /** Connection-only failures can be retried for any method.  After stream
        submission, only idempotent methods are retried automatically (RFC 9110
        section 9.2.2), unless the request was provably never written (see
        @ref isUnsentRequestErrorStatic()) or the server explicitly refused it
        without processing it (see @ref isRefusedRequestErrorStatic()).  No
        connection-level close error — including @c HTTP3-IDLE-CLOSE, which can
        fire after the server has acknowledged and started processing the
        request without answering — proves that a submitted request was not
        processed, so none of them widens retries beyond idempotent methods.

        @param method the request method
        @param stream the failed stream handle, if any
        @param ex the error that failed the request, when the caller has one; omitted by callers that retry before
        any error classification
    */
    private bool canRetryRequest(string method, *HttpClientStreamHandle stream,
            *hash<ExceptionInfo> ex) {
        # A refused TCP connect (ECONNREFUSED) is not retried immediately: nothing can have changed between
        # back-to-back attempts (qore#9656)
        if (ex && http_is_refused_connect_error(ex)) {
            return False;
        }
        # the server would refuse the client's certificate, or its absence, again (qore#9096)
        if (isClientCertificateRefusal(stream, ex)) {
            return False;
        }
        # A definitive refusal of HTTP/2 via ALPN is final when the protocol is fixed (not "auto") (qore#10094)
        if (ex && opts.protocol != "auto" && isDefinitiveH2AlpnRefusalException(ex)) {
            return False;
        }
        *string err = ex.err;
        return isConnectionOnlyFailure(stream) || isIdempotentMethod(method)
            || (err.val() && isRefusedRequestErrorStatic(err))
            || (ex && isUnsentRequestErrorStatic(ex));
    }

    #! Internal: checks if a request failed because the server refused the client's certificate (qore#9096)
    /** With TLS 1.3 and QUIC the refusal arrives after the client's handshake is complete, so it can fail a request
        that was sent already; the error of the request does not have the argument of the connection's error then, so
        the connection of the stream is checked too.

        @param stream the failed stream handle, if any
        @param ex the error that failed the request, if the caller has one
    */
    private bool isClientCertificateRefusal(*HttpClientStreamHandle stream, *hash<ExceptionInfo> ex) {
        if (http_is_client_certificate_refusal(ex)
            || (ex.arg.typeCode() == NT_HASH && http_is_client_certificate_refusal(ex.arg))) {
            return True;
        }
        return stream && http_is_client_certificate_refusal(
            HttpClientIoSocketAccess::connectionOf(stream).getPollOperation().getError());
    }

    #! Returns @ref True if the error of a request says that the request was never written
    /** The check that precedes the send of a request on an HTTP/1.1 keep-alive connection finds that the server
        closed the connection (or sent the response with which it closed it, such as a 408) and does not write the
        request; the error (\c HTTP1-CONNECTION-CLOSED) then has \c request_sent set to @ref False in its argument.
        The error of a send that could not be started (the socket was closed before it, for example) has it too
        (qore#8969).  Nothing reached the server, so the request can be sent again on a new connection whatever its method
        (qore#7278).

        @param ex the error of a request

        @return @ref True if the error says that the request was never written

        @since HttpClientIo 1.0
    */
    static bool isUnsentRequestErrorStatic(hash<ExceptionInfo> ex) {
        return ex.arg.typeCode() == NT_HASH && ex.arg.hasKey("request_sent") && ex.arg.request_sent === False;
    }

    #! Internal: True if a request taken to a pooled connection was never written because of what the server did
    /** Data that the server sent before the first request on a connection taken from the pool (a connection that
        finished connecting after its request gave up, for example) is how the server closed the idle connection,
        such as a 408 (\c HTTP1-UNEXPECTED-DATA with \c request_sent set to @ref False): nothing reached the
        server, and the request is sent again on a new connection like after any other connection error (qore#7345).
        On a connection created for the request, the same data is a protocol problem of the server, and the error
        ends the request.

        @param ex the error of the request
        @param stream the failed stream handle, if any
    */
    private bool isUnsentOnPooledConnection(hash<ExceptionInfo> ex, *HttpClientStreamHandle stream) {
        return stream && stream.wasConnectionReused() && isUnsentRequestErrorStatic(ex);
    }

    #! Internal: checks if an error indicates a dead connection
    private bool isConnectionError(string err) {
        return isConnectionErrorStatic(err);
    }

    #! Internal: checks if an HTTP/3 peer-close/read error should use the one-shot retry path
    private bool isHttp3ConnectionCloseError(string err) {
        return err == "HTTP3-CONNECTION-CLOSED"  # legacy umbrella, still emitted from some sites
            || err == "HTTP3-IDLE-CLOSE"          # local idle timer expired
            || err == "HTTP3-PEER-UNRESPONSIVE"   # the peer did not acknowledge a request (qore#6930)
            || err == "HTTP3-STATELESS-RESET"     # the server has no state for the connection (qore#6931)
            || err == "HTTP3-LOCAL-CLOSE"         # we sent CONNECTION_CLOSE
            || err == "HTTP3-PEER-CLOSE"          # peer sent CONNECTION_CLOSE
            || err == "HTTP3-READ-ERROR";
    }

    #! Returns @ref True if the given connection error ends a request instead of being retried
    /** A denial of the @ref sandboxing "sandbox" (\c NETWORK-ACCESS-DENIED, \c FILESYSTEM-ACCESS-DENIED) or a
        server certificate refused by the verification (\c SOCKET-SSL-ERROR with \c ssl_verify_error in its exception
        argument) would be denied or refused again, and so would a client certificate, or a client without one, that
        the server refused with a TLS alert (the number of the alert is in \c ssl_alert of the exception argument):
        HttpClientIo does not retry the connection.  It raises a denial and a refused server certificate as they are,
        with the connection's error as the exception argument, and the server's refusal of the client's certificate as
        \c HTTPCLIENT-CONNECT-ERROR with the connection's error as the exception argument.  A client that drives its
        own connection attempts must do the same.

        @param err the error of a connection (see @ref HttpClientIo::HttpClientPollOperation::getError())

        @return @ref True if the error is a sandbox denial or a certificate refusal

        @since HttpClientIo 1.0
    */
    static bool isTerminalConnectionError(*hash<auto> err) {
        return http_is_terminal_connection_error(err);
    }

    #! Static version of isConnectionError() for use by other classes
    static bool isConnectionErrorStatic(string err) {
        return err == "QUIC-HTTP3-ERROR"
            || err == "QUIC-READ-ERROR"
            || err == "QUIC-RECV-ERROR"
            || err == "QUIC-SEND-ERROR"
            || err == "HTTP3-CONNECT-ERROR"
            || err == "HTTP3-CONNECTION-CLOSED"  # legacy umbrella; still emitted from some sites
            || err == "HTTP3-IDLE-CLOSE"          # local idle timer expired
            || err == "HTTP3-PEER-UNRESPONSIVE"   # the peer did not acknowledge a request (qore#6930)
            || err == "HTTP3-STATELESS-RESET"     # the server has no state for the connection (qore#6931)
            || err == "HTTP3-LOCAL-CLOSE"         # we sent CONNECTION_CLOSE
            || err == "HTTP3-PEER-CLOSE"          # peer sent CONNECTION_CLOSE
            || err == "HTTP3-READ-ERROR"
            || err == "HTTP3-STATE-ERROR"
            || err == "HTTP3-ABORT"
            || err == "HTTP3-EMPTY-READ"
            || err == "HTTP2-EMPTY-READ"
            || err == "HTTP2-CONNECTION-CLOSED"
            || err == "HTTP2-PROTOCOL-ERROR"
            || err == "HTTP2-CONNECT-ERROR"
            || err == "HTTP2-CONNECT-TIMEOUT"    # connect_timeout expired in the connect phase
            || err == "HTTP2-ALPN-ERROR"
            || err == "HTTP2-ABORT"
            || err == "HTTP2-STATE-ERROR"
            || err == "HTTP2-ERROR"
            || err == "HTTP1-CONNECT-ERROR"
            || err == "HTTP1-CONNECT-TIMEOUT"    # connect_timeout expired in the connect phase
            || err == "HTTP1-CONNECTION-CLOSED"
            || err == "HTTP1-IDLE-TIMEOUT"
            || err == "HTTP1-STATE-ERROR"
            || err == "HTTP1-SSL-ERROR"
            || err == "HTTP1-ABORT"
            || err == "HTTP1-SEND-ERROR"
            || err == "HTTP1-RECV-ERROR"
            || err == "HTTP2-IDLE-TIMEOUT"
            || err == "HTTPCLIENT-STATE-ERROR"
            || err == "HTTPCLIENT-CONNECT-ERROR"
            || err == "SOCKET-SEND-ERROR"
            || err == "SOCKET-RECV-ERROR"
            || err == "SOCKET-CLOSED"
            # Timeout on a reused keep-alive connection: the server may have
            # closed the connection between requests (TCP FIN race).  Retry on
            # a fresh connection — same as curl's Curl_retry_request() logic.
            || err == "HTTPCLIENT-TIMEOUT";
    }

    #! Internal: checks if an error indicates an h2c protocol incompatibility
    /** Returns True if the error suggests the server doesn't support HTTP/2
        prior knowledge (h2c) on a plain HTTP connection.
    */
    private bool isH2cIncompatible(string err) {
        return err == "HTTP2-EMPTY-READ"
            || err == "HTTP2-CONNECTION-CLOSED"
            || err == "HTTP2-CONNECT-ERROR"
            || err == "HTTP2-ALPN-ERROR"
            || err == "HTTP2-ABORT"
            || err == "HTTP2-ERROR"
            || err == "HTTPCLIENT-CONNECT-ERROR";
    }

    #! Internal: checks the @c Alt-Svc response header for HTTP/3 advertisement
    /** When a server response includes an @c alt-svc header with an @c h3= entry,
        this method records the advertised UDP port for the next eligible
        happy-eyeballs race. Only a ready race winner can select HTTP/3; an
        advertisement cannot replace a negotiated protocol or drain connections.

        The advertised host defaults to the origin host when empty; the advertised
        port is parsed from the header value (e.g. @c h3=\":443\").

        @note Acquires pool_lock (write).  Must be called on a user thread only.
        Called from request(); the answers of asynchronous requests are not checked.

        @param url the origin URL (used for host/port defaults when Alt-Svc omits them)
        @param resp the response hash (checked for @c alt-svc header)
    */
    private checkAltSvc(string url, hash<auto> resp) {
        # Skip during shutdown — see evictDeadConnections() for rationale.
        if (shutdown) {
            return;
        }
        # Only applicable to HTTPS in auto mode without a proxy
        if (opts.protocol != "auto") {
            return;
        }
        # QUIC cannot tunnel through HTTP proxies — ignore Alt-Svc when proxied or when HTTP/3 is disabled
        if (!canUseHttp3()) {
            return;
        }
        # HTTP/2 headers are lowercase; HTTP/1.1 headers preserve case — check both.
        # Check for the header before parse_url() to avoid the parse on the common
        # case where no Alt-Svc header is present.
        # NOTE: multiple Alt-Svc headers are collected into a list by Qore's HTTP
        # parser — join them with commas per RFC 7838 §3.
        auto alt_svc_raw = resp.headers."alt-svc" ?? resp.headers."Alt-Svc";
        *string alt_svc = alt_svc_raw.typeCode() == NT_LIST
            ? (foldl $1 + ", " + $2, alt_svc_raw)
            : alt_svc_raw;
        if (!alt_svc) {
            return;
        }
        hash<UrlInfo> url_info = parse_url(url);
        if (url_info.protocol != "https") {
            return;
        }
        if (!url_info.port) {
            url_info.port = 443;
        }
        # Normalize the origin host: parse_url() strips brackets from IPv6
        # (e.g. "[::1]" → "::1"), so the pool key uses the bare form.
        string origin_host = url_info.host;
        # Parse comma-separated Alt-Svc alternatives, e.g.:
        #   h3=":443"; ma=2592000, h3-29=":443"; ma=2592000
        # RFC 7838 §3: alt-authority = [host] ":" port
        # Per RFC 7838 §2.1, the alt-authority host MUST be within the origin's
        # authority scope.  We only honour Alt-Svc when the advertised host is
        # empty (same origin) or matches the origin host — cross-host alternatives
        # are ignored to prevent cache-poisoning and connection-pool confusion.
        foreach string entry in (alt_svc.split(",")) {
            entry = trim(entry);
            # Match h3="[host]:port" — host may be empty, a hostname, an IPv4
            # address, or a bracketed IPv6 address (e.g. h3="[::1]:443")
            *list<*string> m = (entry =~ x/^h3="(\[[^\]]*\]|[^":]*):(\d+)"/);
            if (!m) {
                continue;
            }
            # Empty host means same as origin host (RFC 7838 §2.1)
            # Normalize: strip brackets from IPv6 alt-authority to match
            # parse_url()'s bracket-stripping behavior (e.g. "[::1]" → "::1")
            string alt_host;
            if (!m[0].val()) {
                alt_host = origin_host;
            } else {
                alt_host = m[0];
                if (alt_host.size() > 2 && alt_host[0] == "[") {
                    alt_host = alt_host.substr(1, alt_host.size() - 2);
                }
            }
            int alt_port = int(m[1]);
            if (alt_port < 1 || alt_port > 65535) {
                continue;
            }
            # Only honour same-origin Alt-Svc (host match or empty host)
            if (alt_host != origin_host) {
                log(LoggerLevel::DEBUG,
                    "Alt-Svc: ignoring cross-origin h3 alternative %s:%d (origin %s)",
                    http_client_msg_host(alt_host), alt_port, http_client_msg_host(origin_host));
                continue;
            }
            # Cache key MUST be the origin (host and origin_port), not the Alt-Svc
            # alternative port.  getConnection() / getProtocol() look up by
            # (url_info.host, url_info.port) = origin port; a cache keyed by
            # alt_port would never match a subsequent request to the origin.
            # When alt_port != origin_port we also record alt_port separately
            # so both happy-eyeballs paths can rewrite the H3 target.
            string key = getEndpointKey(url_info);
            log(LoggerLevel::DEBUG,
                "Alt-Svc: H3 advertised for origin %s via alt-port %d",
                http_client_msg_key(key), alt_port);
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            if (alt_port != url_info.port) {
                alt_svc_port_map{key} = alt_port;
            } else {
                # Alt-Svc port equals origin port — no rewrite needed;
                # remove any stale entry in case it was set by a prior
                # Alt-Svc response pointing elsewhere.
                remove alt_svc_port_map{key};
            }
            # An advertisement does not establish QUIC reachability. Keep the
            # negotiated cache, probe cooldown, and usable pooled connections.
            # The next eligible race will try the advertised UDP port.
            return;
        }
    }

    #! Internal: handles protocol fallback after a connection error
    /** For plain HTTP connections where h2c fails, caches "h1" so subsequent
        connections use HTTP/1.1 directly.  For HTTPS connections, falls back
        from H3 to H2 on any H3-specific error or on a generic connection error
        while a previous H3 winner is cached, and from H2 to H1
        when the endpoint definitively refused HTTP/2 via ALPN.

        Runs on the user thread from the request retry loops, before the retry
        re-resolves the protocol, so the fallback decision is ordered with
        respect to the retry rather than racing the I/O thread's connection
        completion callback.

        @param url the request URL
        @param err the error code raised by the failed attempt
        @param err_arg the exception argument, carrying the underlying
        poll-operation error hash for @c HTTPCLIENT-CONNECT-ERROR (see
        @ref HttpClientConnection::waitForReady()); the argument of another
        error can have any type (ex: the \c errno of a request refused before
        it was sent), and it is then not used
        @param stream the stream of the failed attempt, if any

        @note A connection that was ready when the request took it from the pool, or an error that says that the
        request was not sent (\c request_sent set to @ref False in its argument, as when the connection ended after it
        was found ready), shows that the protocol works: a server ends working connections to recycle them (an
        HTTP/2 or HTTP/3 \c GOAWAY, the close of a QUIC session; nginx does so after 1000 requests by default), and
        the request is sent again on a new connection of the same protocol, which is not changed (qore#9143)
    */
    private handleProtocolFallback(string url, string err, auto err_arg, *HttpClientStreamHandle stream) {
        # Skip during shutdown — see evictDeadConnections() for rationale.
        if (shutdown) {
            return;
        }
        # the recycle of a working connection is not a failure of its protocol (qore#9143)
        if ((stream && stream.wasConnectionReady())
                || (err_arg.typeCode() == NT_HASH && err_arg.request_sent === False)) {
            log(LoggerLevel::DEBUG, "%s: the connection worked; the protocol is kept", err);
            return;
        }
        hash<UrlInfo> url_info = parseRequestUrl(url);
        # the protocol is cached for the pool of the failed connection: a connection that verifies the server whatever
        # the opt-out of the manager is in a pool of its own (qore#9124)
        *string key;
        if (stream) {
            try {
                key = stream.getConnection().getPoolKey();
            } catch (hash<ExceptionInfo> ex) {
                # the connection of a manager that restricted code does not own: the key of the URL
            }
        }
        key = key ?? getPoolKey(url_info);

        if (url_info.protocol != "https" && isH2cIncompatible(err)) {
            # Plain HTTP: h2c failed → server doesn't support HTTP/2 prior knowledge
            # logged after the change, which the next request needs also if the logger throws
            {
                RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                on_exit HttpClientDeferredLog::writeUnlock(al);
                cacheProtocol(key, "h1");
            }
            log(LoggerLevel::DEBUG, "h2c failed for %s (%s), falling back to HTTP/1.1", http_client_msg_key(key), err);
        } else if (url_info.protocol == "https") {
            bool is_h3_err = err == "HTTP3-CONNECT-ERROR" || err == "HTTP3-STATE-ERROR"
                || err == "HTTP3-ABORT" || err == "QUIC-HTTP3-ERROR"
                || err == "QUIC-SEND-ERROR" || err == "QUIC-READ-ERROR"
                || err == "QUIC-RECV-ERROR";
            # HTTPCLIENT-CONNECT-ERROR is raised when the connection closes with an
            # error while waiting for readiness (waitForReady()).
            # HTTPCLIENT-TIMEOUT is raised when the QUIC handshake starts but
            # never completes (waitForReady() expires).
            # When H3 is currently cached (from a previous race winner), either
            # error means the QUIC connection failed — fall back to H2.
            # Use a read lock to check the cache first to avoid the write-lock
            # overhead on the common (H2, non-H3) path.
            bool is_h3_conn_err = False;
            if (!is_h3_err
                    && (err == "HTTPCLIENT-CONNECT-ERROR" || err == "HTTPCLIENT-TIMEOUT")) {
                RWLock al = HttpClientDeferredLog::readLock(pool_lock);
                on_exit HttpClientDeferredLog::readUnlock(al);
                is_h3_conn_err = protocol_cache{key} == "h3";
            }
            if (is_h3_err || is_h3_conn_err) {
                # HTTPS: H3 failed → fall back to H2
                {
                    RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                    on_exit HttpClientDeferredLog::writeUnlock(al);
                    cacheProtocol(key, "h2");
                }
                log(LoggerLevel::DEBUG, "H3 failed for %s (%s), falling back to HTTP/2", http_client_msg_key(key), err);
            } else if (opts.protocol == "auto" && err_arg.typeCode() == NT_HASH
                    && isDefinitiveH2AlpnRefusal(err_arg)) {
                # HTTPS: the endpoint completed the TLS handshake but refused
                # HTTP/2 via ALPN.  This is only reached on the non-race paths
                # (a cached "h2" after an H3 fallback, or an H2 connection made
                # through a proxy), so H3 has already been tried and lost;
                # HTTP/1.1 is the only protocol left.  The happy-eyeballs race
                # handles the same case itself by starting HTTP/1.1 at once (see
                # heStartH1Leg()).
                #
                # Not applied when a protocol was explicitly configured: an
                # explicit "h2" must fail loudly rather than silently downgrade.
                {
                    RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
                    on_exit HttpClientDeferredLog::writeUnlock(al);
                    cacheProtocol(key, "h1");
                }
                log(LoggerLevel::DEBUG, "%s refused HTTP/2 via ALPN, falling back to HTTP/1.1",
                    http_client_msg_key(key));
            }
        }
    }

    #! Internal: checks if a connection is alive at the transport level
    /** Verifies that the poll operation hasn't detected any errors, the
        underlying socket is open once the connection has left CONNECTING, and
        the idle window has not expired.

        Liveness detection is owned by the async I/O thread.  When a server
        sends FIN/RST, the I/O thread sees the POLLIN/POLLHUP via its
        epoll/kqueue loop and the H1 poll op's \c handleIdle issues a
        \c recv(MSG_PEEK) to confirm; on EOF, the op is marked closed and
        \c op.isClosed() returns True here.  This method does NOT do its own
        \c poll(0) on the fd: that would reach past the async I/O ownership
        model and race the I/O thread for the same kernel state without
        material benefit (the I/O thread learns of the same event microseconds
        later, and the conn-mgr's first-byte retry covers the race window —
        the same trade-off curl makes via \c Curl_retry_request).

        @note Called under pool_lock read lock — must not block or acquire pool_lock
    */
    private bool isConnectionAlive(HttpClientConnection conn) {
        HttpClientPollOperation op = conn.getPollOperation();
        if (op.isClosed() || op.hasError()) {
            log(LoggerLevel::DEBUG, "connection %d poll operation is %s",
                conn.getConnectionId(), op.isClosed() ? "closed" : "errored");
            return False;
        }
        if (conn.getConnectionState() == HttpClientConnectionState::Connecting) {
            return True;
        }
        # the socket of the poll operation: HttpClientConnection::getSocket() takes the socket of a connection whose
        # protocol is switched over from its stream (qore#7500)
        if (!HttpClientIoSocketAccess::socketOf(conn.getPollOperation()).isOpen()) {
            log(LoggerLevel::DEBUG, "connection %d socket is closed",
                conn.getConnectionId());
            return False;
        }

        # Stream-state-sensitive eviction checks (idle-age + max-age).
        # Both gated on getActiveStreamCount() == 0:
        #  - last_activity is not updated continuously mid-stream, so a
        #    long-running stream can have a stale last_activity and would
        #    be falsely judged idle.
        #  - max-age eviction would interrupt in-flight streams; never
        #    evict a connection that's actively serving requests — the
        #    next checkout after the stream completes will catch it.
        # Pure stored-state reads — no syscall, no I/O thread coupling.
        #
        # Ages come from clock_get_monotonic_us(), never from now_us().  A wall-clock
        # step (NTP correction, VM resume, manual set) is not hypothetical on a CI or
        # cloud host, and deriving the age from it is wrong in both directions: a
        # backward step makes an idle- or max-age-expired connection look young enough
        # to hand back out (so a TTL the caller asked for is silently not enforced),
        # and a forward step evicts the entire pool at once.  The monotonic clock never
        # goes backwards, so the subtraction is always real elapsed time.
        #
        # opts.idle_timeout / opts.max_age are `timeout` values, i.e. milliseconds, so
        # they are scaled to microseconds here to match the monotonic clock.  The
        # comparison stays strict (age > limit), as the previous date-cutoff form was.
        if (conn.getOutstandingStreamCount() == 0) {
            int now_mono_us = clock_get_monotonic_us();
            # Strict idle-age check.  maybeCleanupIdle() runs only every
            # idle_timeout/3 (clamped), so a connection slightly past
            # idle_timeout can slip through.  Reject it here at checkout
            # so reuse decisions are race-free against the cleanup tick.
            if (opts.idle_timeout > 0) {
                int idle_us = now_mono_us - conn.getLastActivityMonotonicUs();
                if (idle_us > opts.idle_timeout * 1000) {
                    # WARN: pool churn driven by idle-age — operationally
                    # relevant signal for "why is the manager opening so
                    # many fresh connections?"  Tune idle_timeout up if
                    # this fires more often than expected.
                    log(LoggerLevel::WARN,
                        "evicting connection %d at checkout: exceeded "
                        "idle_timeout (%y since last activity)",
                        conn.getConnectionId(), microseconds(idle_us));
                    return False;
                }
            }
            # Born-at TTL (curl CURLOPT_MAXAGE_CONN).  Bounds the age of a
            # pooled connection so middlebox-expired sessions are refreshed
            # proactively.
            if (opts.max_age > 0) {
                int age_us = now_mono_us - conn.getCreationMonotonicUs();
                if (age_us > opts.max_age * 1000) {
                    # WARN: pool churn driven by max_age (born-at TTL).
                    # See above — operationally relevant signal.
                    log(LoggerLevel::WARN,
                        "evicting connection %d at checkout: exceeded "
                        "max_age (%y since creation)",
                        conn.getConnectionId(), microseconds(age_us));
                    return False;
                }
            }
        }

        return True;
    }

    #! Internal: returns the time left until the deadline of a connection acquisition, in milliseconds
    /** @param deadline the deadline on the monotonic clock in microseconds
        @param key the endpoint key of the pool, for the error message
        @param waited whether this acquisition has already waited for a concurrent creator (qore#8309)
        @param expired_before_wait if given, set to @ref True when the deadline expired before any wait started

        @return the time left, rounded up, at least 1 ms

        @throw HTTPCLIENT-TIMEOUT the deadline has passed
    */
    private static int getAcquireWaitMs(int deadline, string key, bool waited = False,
            *reference<bool> expired_before_wait) {
        int remaining_us = deadline - clock_get_monotonic_us();
        if (remaining_us <= 0) {
            if (exists expired_before_wait) {
                expired_before_wait = !waited;
            }
            throwAcquireTimeout(key, "the request's time ran out before the wait");
        }
        return ceilMs(remaining_us);
    }

    #! Internal: converts microseconds to milliseconds, rounded up, at least 1
    /** Rounded up, so that a wait for the returned time does not end before a deadline that is this far away
    */
    private static int ceilMs(int us) {
        return us > 0 ? (us + 999) / 1000 : 1;
    }

    #! Internal: raises the error of a connection acquisition whose deadline passed (#6429)
    /** @param key the endpoint key of the pool
        @param reason what the acquisition was waiting for
        @param arg the argument of the exception, if any
        @param leg_error the error of a TCP connection of the protocol race that goes on, if any; see
        withFailedLegError()

        @throw HTTPCLIENT-TIMEOUT always
    */
    private static throwAcquireTimeout(string key, string reason, *hash<auto> arg, *hash<auto> leg_error) {
        hash<ExceptionInfo> ex = HttpClientConnectionManager::withFailedLegError(<ExceptionInfo>{
            "err": "HTTPCLIENT-TIMEOUT",
            "desc": sprintf("no connection to %s was acquired within the request's time: %s",
                http_client_msg_key(key), reason),
            "arg": arg,
        }, leg_error);
        throw ex.err, ex.desc, ex.arg;
    }

    #! The number of closed connections kept for getStats() (see recordClose())
    const RecentCloseMax = 16;

    #! Internal: records why a connection is closed, before it is (qore#7443)
    /** The connection keeps the first reason recorded (see HttpClientConnection::setCloseReason()); the manager keeps
        the connections closed most recently, with their reasons and the streams that were active on them, for
        @ref getStats(), as a closed connection leaves the pool.  Only called where a connection is closed.

        The close is not logged here, as the logger can raise an error: the caller closes the connection first and logs
        the entry returned then (see @ref closeRecorded(), which does it all, and @ref logRecordedClose(); qore#9128)

        @param conn the connection that is closed
        @param reason why it is closed

        @return the entry of the close
    */
    private hash<auto> recordClose(HttpClientConnection conn, string reason) {
        conn.setCloseReason(reason);
        hash<auto> entry = {
            "connection_id": conn.getConnectionId(),
            "protocol": conn.getProtocol(),
            "reason": conn.getCloseReason(),
            "active_streams": conn.getActiveStreamCount(),
            "closed": now_us(),
        };
        # the close is recorded before it is logged, so that a logger that raises an error does not leave it out of
        # the record (qore#9128)
        {
            Mutex al = HttpClientDeferredLog::lock(recent_closes_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            # a connection is recorded once
            bool recorded = False;
            foreach hash<auto> e in (recent_closes) {
                if (e.connection_id == entry.connection_id) {
                    recorded = True;
                    break;
                }
            }
            if (!recorded) {
                push recent_closes, entry;
                if (recent_closes.size() > RecentCloseMax) {
                    splice recent_closes, 0, 1;
                }
            }
        }
        return entry;
    }

    #! Internal: logs the close of a connection that recordClose() recorded
    private logRecordedClose(hash<auto> entry) {
        log(LoggerLevel::DEBUG, "closing %s connection %d with %d active stream(s): %s", entry.protocol,
            entry.connection_id, entry.active_streams, entry.reason);
        if (entry.close_error) {
            log(LoggerLevel::DEBUG, "error closing %s connection %d: %s", entry.protocol, entry.connection_id,
                entry.close_error);
        }
    }

    #! Records why a connection is closed and closes it, for the code of this module (qore#9137)
    /** Reserved for the code of this module (see HttpClientIoSocketAccess::closeRecorded()); see @ref closeRecorded()

        @param access the token of the module
        @param conn the connection that is closed
        @param reason why it is closed

        @throw PERMISSION-DENIED the object is not the token

        @since HttpClientIo 1.0
    */
    final closeRecordedFor(object access, HttpClientConnection conn, string reason) {
        HttpClientIoSocketAccess::check(access);
        closeRecorded((conn,), reason);
    }

    #! Internal: closes the stale connection of a request that timed out on it, before the request is sent again
    /** Only called for a reused connection on which the request was submitted, so the connection was ready

        @param conn the connection of the request that timed out
    */
    private closeTimedOutConnection(HttpClientConnection conn) {
        # The HTTP/2 stream has already retired its connection. Let the other streams finish.
        if (conn.isDraining() && conn.getProtocol() == "h2") {
            return;
        }
        closeRecorded((conn,), "a request timed out on the reused connection");
    }

    #! Internal: checks if a connection can be evicted synchronously at checkout
    /** Draining connections must not accept new streams.  Once they have no
        active streams or pending stream reservations, keeping them in the pool
        only creates a race with the async I/O completion callback: a
        replacement connection can be added before the callback removes the
        idle draining entry.  Evict such connections here; leave draining
        connections with outstanding work for the async completion path.

        @note Called under pool_lock read/write lock — must not block or acquire pool_lock
    */
    private bool isConnectionEvictableAtCheckout(HttpClientConnection conn) {
        return conn.isClosed()
            || (conn.isDraining() && conn.getOutstandingStreamCount() == 0);
    }

    #! Internal: evicts specific connections from the pool and closes them
    /** @param key the endpoint key of the pool
        @param conns list of connections to evict
        @param keep_reserved True to keep a connection that is open and has a reserved or active stream: reservations
        are taken under the read lock, which this write lock excludes, so a connection that a scan found idle and
        another request reserved since is not closed under that request (#6194)
    */
    private evictConnections(string key, list<HttpClientConnection> conns, *bool keep_reserved) {
        {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            if (keep_reserved) {
                conns = select conns, $1.isClosed() || $1.getPollOperation().hasError()
                    || $1.getOutstandingStreamCount() == 0;
            }
            # an HTTP/3 connection that failed without reaching a server records its address family before it leaves
            # the pool, as in evictDeadConnections(): the creation that follows the eviction (getConnection(),
            # acquireConnectionAsync()) would otherwise not see it in the pool (see getH3AvoidedFamilies()) and connect
            # in the same family again (qore#8896)
            int now = clock_get_monotonic_us();
            foreach HttpClientConnection c in (conns) {
                if (c.getProtocol() == "h3" && (c.isClosed() || c.getPollOperation().hasError())) {
                    recordH3FamilyFailureLocked(key, c, c.getPollOperation().getError().err, now);
                }
            }
            if (pool.hasKey(key)) {
                # Build a set of connection IDs to evict for O(1) lookup
                hash<string, bool> evict_ids;
                foreach HttpClientConnection c in (conns) {
                    evict_ids{string(c.getConnectionId())} = True;
                }
                list<HttpClientConnection> live = ();
                foreach HttpClientConnection c in (pool{key}) {
                    if (!evict_ids{string(c.getConnectionId())}) {
                        push live, c;
                    }
                }
                if (live) {
                    pool{key} = live;
                } else {
                    remove pool{key};
                }
            }
        }
        closeEvictedConnections(conns, "it was evicted as dead (closed or failed)", True);
    }

    #! Internal: evicts dead connections for the given URL
    private evictDeadConnections(string url) {
        # Fast-fail during shutdown — the caller's public-method
        # pool_lock_pin keeps pool_lock alive, but the pool itself has
        # already been removed in closeAll(), so there is no useful
        # work to do.
        if (shutdown) {
            return;
        }
        # the same keys getConnection() pools the connections under, including the default port: those of both pools of
        # the origin, as the URL does not say whether the request verified the server whatever the opt-out of the
        # manager (qore#9124)
        list<HttpClientConnection> to_close = ();
        foreach string key in (getOriginPoolKeys(parseRequestUrl(url))) {
            RWLock al = HttpClientDeferredLog::writeLock(pool_lock);
            on_exit HttpClientDeferredLog::writeUnlock(al);
            if (!pool.hasKey(key)) {
                continue;
            }
            int now = clock_get_monotonic_us();
            list<HttpClientConnection> live = ();
            foreach HttpClientConnection conn in (pool{key}) {
                # Evict only definitively unavailable connections — not those
                # that are merely at capacity (which would drop in-flight streams).
                bool dead = isConnectionEvictableAtCheckout(conn);
                if (!dead) {
                    HttpClientPollOperation op = conn.getPollOperation();
                    dead = op.isClosed() || op.hasError();
                }
                if (dead) {
                    # an HTTP/3 connection that failed without reaching a server records its address family before
                    # it leaves the pool: the retry of a request that it failed can evict it before
                    # handleConnectionResult() has processed its failure, and would then connect in the same family
                    # again
                    if (conn.getProtocol() == "h3") {
                        recordH3FamilyFailureLocked(key, conn, conn.getPollOperation().getError().err, now);
                    }
                    push to_close, conn;
                } else {
                    push live, conn;
                }
            }
            if (live) {
                pool{key} = live;
            } else {
                remove pool{key};
            }
        }
        closeEvictedConnections(to_close, "it was evicted as dead (closed or failed)", True);
    }

    #! Internal: caches the protocol for an endpoint key, evicting oldest entries if full
    /** @note Called under pool_lock write lock
    */
    private cacheProtocol(string key, string protocol) {
        protocol_cache{key} = protocol;
        if (protocol == "h1") {
            # stamp the fallback so resolveProtocol() can re-probe H3 + H2 after
            # H1_REPROBE_INTERVAL instead of pinning the host to HTTP/1.1 forever
            h1_probe_times{key} = clock_get_monotonic_us();
        } else {
            remove h1_probe_times{key};
        }
        if (protocol_cache.size() > MAX_PROTOCOL_CACHE_SIZE) {
            # Evict oldest entries (Qore hashes maintain insertion order);
            # collect only the keys to evict (not the full key list) to avoid
            # allocating a 1000-element list when evicting 1-2 entries
            int to_evict = protocol_cache.size() - MAX_PROTOCOL_CACHE_SIZE;
            list<string> evict_keys;
            HashIterator it(protocol_cache);
            while (it.next() && evict_keys.size() < to_evict) {
                push evict_keys, it.getKey();
            }
            foreach string evict_key in (evict_keys) {
                remove protocol_cache{evict_key};
                remove h3_probe_times{evict_key};
                remove h1_probe_times{evict_key};
                remove alt_svc_port_map{evict_key};
            }
        }
    }

    #! Sets the logger for this connection manager
    /** @note a connection that the manager created while it had no logger does not log, also after a logger is set:
        without a logger, the manager gives its connections none, so that they do not format messages that nothing
        logs; the connections created after the logger is set log into it (through the masks of the manager, see
        @ref addLogMask())

        @note the manager does not call the logger with one of its locks held (except as below), so that the logger can
        call the manager, including @ref closeAll(), or delete it: a message that the manager, a connection or a stream
        logs under a lock of the manager or in the step of a race is passed to the logger later, on the thread that
        logged it, when the lock is released, before the thread waits for another request's connection, or when the step
        is done; its log event then has the time at which it is passed on.  Every exception that the logger raises for
        such a message is discarded, as the work that logged it has been done; a cancellation of the thread, an
        interrupt of its Program or a limit of its sandbox stays pending and is raised at the next cancellation point of
        the thread (a message after it for which the logger reaches a cancellation point is lost).  The level methods
        of the logger are called at once, and a thread whose thread-local variables can no longer be assigned (a
        thread that is ending, or the cleanup of the modules at the end of the process) logs at once (qore#8913)

        @note after a failed logger change of a client, see the class description for the logger that a shared manager
        has

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to change the logger
        of a connection manager that its sandbox did not create (see
        @ref Qore::SandboxManager::checkObjectOwnedByCaller() "SandboxManager::checkObjectOwnedByCaller()")
    */
    setLogger(*LoggerInterface logger) {
        # the logger change of a client that created the manager for itself, which may change the client, passes for
        # this manager only (see getLoggerChangePass()); the pass is taken for this call, so that no other code that
        # this call runs can use it, and given back when it returns, for a later call of the same change (such as the
        # return of the manager's logger after a failed change)
        bool passed = takeLoggerPass();
        on_exit if (passed) {
            giveLoggerPassBack();
        }
        # restricted code that does not own the manager cannot reconfigure it (qore#7830)
        if (!passed) {
            checkStateCaller("set the logger of");
        }
        # the manager can be shared by the clients of several owners (issue 6842); also the setLoggerOf() call of
        # trusted code that gives a manager that it created for sandboxed code the host's logger (qore#9623); the
        # change is made with no other change of the manager's logger at the same time and records the logger that the
        # owner or the host gives it, so that the manager gets it back after a failed change (see
        # Logger::LoggerOwnerDelegation::enterLoggerChange()); the Gate of the change is entered before log_lock, and
        # after the Gate of a client whose change gives the manager its logger
        Logger::LoggerOwnerDelegation::enterLoggerChange(self, logger);
        on_exit Logger::LoggerOwnerDelegation::exitLoggerChange(self);
        Mutex al = HttpClientDeferredLog::lock(log_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        # the connections and streams that have the masking logger log into the new logger, masked
        log_masker.setLoggerIntern(log_masker_key, logger);
        self.logger = logger ? log_front : NOTHING;
    }

    #! Returns the logger of the manager (see Logger::LoggerOwnerDelegation::getLoggerForDelegation())
    private *LoggerInterface getLoggerForDelegation() {
        return log_masker.getLoggerIntern(log_masker_key);
    }

    #! Takes the pass of the logger change of the client that created this manager, if it is set for this manager
    /** @return @ref True if the pass was set for this manager; it is then cleared until giveLoggerPassBack()
    */
    private:internal bool takeLoggerPass() {
        if (exists http_client_manager_logger_pass
            && http_client_manager_logger_pass == get_object_unique_hash(self)) {
            HttpClientConnectionManager::setLoggerPassIntern();
            return True;
        }
        return False;
    }

    #! Gives back the pass that takeLoggerPass() took
    private:internal giveLoggerPassBack() {
        HttpClientConnectionManager::setLoggerPassIntern(get_object_unique_hash(self));
    }

    #! Sets or clears the pass of the logger change of the thread (see getLoggerChangePass()); raises nothing
    /** An assignment of a value of its type to a thread-local variable of the module raises an error only when the
        thread has no thread-local data of the module's %Program (\c PROGRAM-THREAD-LOCAL-ERROR) or that data is
        being released (\c DESTRUCTOR-ERROR): the variable, and the pass in it, then go with that data, and no code of
        the thread can read it again; such an error is not raised, as this is called in \c on_exit statements.  Any
        other error is not expected; it is raised, as the pass might then stay set
    */
    private:internal static setLoggerPassIntern(*string id) {
        try {
            http_client_manager_logger_pass = id;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "PROGRAM-THREAD-LOCAL-ERROR" && ex.err != "DESTRUCTOR-ERROR") {
                rethrow;
            }
        }
    }

    #! Gives the manager back a logger that it had, with the checks of setLogger() (see
    #! Logger::LoggerOwnerDelegation::setLoggerForDelegation())
    private setLoggerForDelegation(*LoggerInterface logger) {
        setLogger(logger);
    }

    #! Removes the logger of the manager without any check (see
    #! Logger::LoggerOwnerDelegation::dropLoggerForDelegation())
    private dropLoggerForDelegation() {
        # without the lock, which the caller may not be able to take (see
        # Logger::LoggerOwnerDelegation::dropLoggerForDelegation())
        log_masker.setLoggerIntern(log_masker_key, NOTHING);
        remove self.logger;
    }

    #! Registers a mask that the manager applies to everything that it, its connections and its streams log
    /** The mask applies to every message logged after it is registered, whatever the logger of the manager is and
        whenever it is set (see @ref setLogger()), through a @ref Logger::MaskingLoggerWrapper "MaskingLoggerWrapper":
        it masks the formatted message and the description and argument of a logged exception.  With several masks, a
        message is masked by all of them, in the order of their registration.  The REST clients of the
        @ref restclientiointro "RestClientIo" module register their URL path masks with their manager.

        This method, @ref copyLogMask() and @ref removeLogMask() are final: a client gives its mask to the manager that
        the code that creates the client chooses, and a subclass of the manager cannot get the mask by overriding them
        (qoretechnologies/qore#8810).

        @param mask a callback that receives a text and returns it with what must not be logged masked; a callback
        that raises an exception fails closed (\c "<masked>")

        @return the ID of the registration, for @ref removeLogMask() and @ref copyLogMask(); the ID is random, and
        only the code that has it can remove or copy the registration

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to register a mask
        with a connection manager that its sandbox did not create (a mask receives everything that the manager logs)

        @since HttpClientIo 1.0
    */
    final string addLogMask(code<string(string)> mask) {
        # restricted code that does not own the manager cannot reconfigure it (qore#7830)
        checkStateCaller("register a log mask with");
        # a mask receives every message that the manager logs, also for other clients (issue 6842)
        SandboxManager::checkObjectOwnedByCaller(self, "register a log mask with");
        return addLogMaskIntern(mask);
    }

    #! Registers a mask as @ref addLogMask() does, also for trusted code that calls through a client that holds the
    #! proof of the manager's creator
    /** A client that creates a connection manager for itself in a call that a sandbox governs (such as a client that
        the host creates in a callback of sandboxed code) is governed by that sandbox, as is the manager, so the code of
        the client acts for sandboxed code in @ref addLogMask(), which then refuses the registration also when the host
        changes the client (qore#10247).  This method registers the mask without the owner check of the object when
        all of these hold:
        - \a proof is a genuine proof of the owner of this manager (see
          @ref HttpClientIo::HttpClientCreatorProof "HttpClientCreatorProof"), such as the one that the manager was
          created with
        - the manager is not of a class of a sandboxed %Program
        - code that no sandbox restricts called this method through the code of library modules only

        Otherwise it raises what @ref addLogMask() raises.  The holder of the proof gives it only for a client that is
        the host's own: the manager cannot tell host code that acts for sandboxed code from other host code.

        @param mask a callback that receives a text and returns it with what must not be logged masked
        @param proof the proof of the owner of the manager

        @return the ID of the registration, for @ref removeLogMask() and @ref copyLogMask()

        @throw PERMISSION-DENIED the calling code is restricted by a sandbox and does not own the manager
        @throw SANDBOX-OBJECT-ACCESS-ERROR code that is sandboxed or acts for sandboxed code tried to register a mask
        with a connection manager that its sandbox did not create

        @since HttpClientIo 1.58
    */
    final string addLogMaskForCreator(code<string(string)> mask, HttpClientCreatorProof proof) {
        if (exists owner_pgm_id && HttpClientCreatorProof::genuine(proof)
            && proof.getOwnerProgramId() == owner_pgm_id && !SandboxManager::isFromSandboxedProgram(self)
            && HttpClientConnectionManager::calledByTrustedCode()) {
            return addLogMaskIntern(mask);
        }
        return addLogMask(mask);
    }

    #! Registers a mask again, for another holder
    /** Lets a copy of a client mask as the client does with no caller check: the ID of the registration proves that
        the mask was registered by code allowed to.

        @param id the ID of a registration of the mask (see @ref addLogMask())

        @return the ID of the new registration, which is removed independently of @a id

        @throw HTTP-CLIENT-LOG-MASK-ERROR @a id is not the ID of a registration with the manager

        @since HttpClientIo 1.0
    */
    final string copyLogMask(string id) {
        *code<string(string)> mask;
        {
            Mutex al = HttpClientDeferredLog::lock(log_lock);
            on_exit HttpClientDeferredLog::unlock(al);
            mask = log_masks{id};
        }
        if (!mask) {
            throw "HTTP-CLIENT-LOG-MASK-ERROR", "the log mask registration is not known";
        }
        return addLogMaskIntern(mask);
    }

    #! Removes a mask registered with @ref addLogMask() or @ref copyLogMask()
    /** The ID of the registration proves that the caller holds it, so there is no caller check.

        The registration is removed also on a thread that is cancelled, such as in an \c on_error block or a
        destructor that a cancellation of the thread runs: the removal runs with the cancellation of the thread
        deferred (see @ref Qore::defer_thread_cancel() "defer_thread_cancel()"), which stays requested; the removal
        runs no code that a subclass or a caller gives.  The mask is released after the deferral, outside the lock of
        the masks: if the registration held its last reference, the objects that it captured are destroyed then
        (qore#9668).

        @param id the ID of the registration

        @return @ref True if the registration was removed, @ref False if it was not known

        @since HttpClientIo 1.0
    */
    final bool removeLogMask(string id) {
        # a closure of the module, which defer_thread_cancel() accepts for any caller; the mask that it returns is
        # released when this method returns, after the deferral and the lock (qore#9668)
        *code removed = defer_thread_cancel(*code sub () {
            return removeLogMaskIntern(id);
        });
        return exists removed;
    }

    #! Removes a mask registration (see removeLogMask()); returns the mask, or @ref nothing "NOTHING" if the
    #! registration is not known
    private:internal *code removeLogMaskIntern(string id) {
        Mutex al = HttpClientDeferredLog::lock(log_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        if (!log_masks.hasKey(id)) {
            return;
        }
        *code removed = remove log_masks{id};
        log_masker.setMasksIntern(log_masker_key, log_masks.values());
        return removed;
    }

    #! Registers a mask
    private:internal string addLogMaskIntern(code<string(string)> mask) {
        string id = get_random_bytes(16).toHex();
        Mutex al = HttpClientDeferredLog::lock(log_lock);
        on_exit HttpClientDeferredLog::unlock(al);
        log_masks{id} = mask;
        log_masker.setMasksIntern(log_masker_key, log_masks.values());
        return id;
    }

    #! Sets the default connection timeout for NEW connections
    /** Existing pooled connections are not affected; only future connect attempts
        (including H3 setup after a stale-connection close) observe the new value.

        @param ct the new connect timeout (see @ref HttpClientConnectionManagerOptions::connect_timeout)

    */
    setConnectTimeout(timeout ct) {
        checkStateCaller("set the connect timeout of");
        opts.connect_timeout = ct;
    }

    #! Returns the default connection timeout in milliseconds
    timeout getConnectTimeout() {
        return opts.connect_timeout;
    }

    #! Sets the default request timeout applied when the caller does not pass one
    /** Per-request overrides passed to @ref request() still take precedence.

        @param rt the new default request timeout (must be positive)

    */
    setRequestTimeout(timeout rt) {
        checkStateCaller("set the request timeout of");
        opts.request_timeout = rt;
    }

    #! Returns the default request timeout in milliseconds
    timeout getRequestTimeout() {
        return opts.request_timeout;
    }

    #! Returns the maximum number of retries for retryable connection and capacity errors
    /** @return the \c max_request_retries option; @c 0 means that requests are not retried
    */
    int getMaxRequestRetries() {
        return opts.max_request_retries;
    }

    #! Returns the inactivity timeout of requests; 0 means no inactivity timeout
    /** @return the \c io_timeout option

        @since HttpClientIo 1.0
    */
    timeout getIoTimeout() {
        return opts.io_timeout;
    }

    #! Returns the character encoding assumed for text response bodies whose encoding is not determined otherwise
    /** @return the \c assume_encoding option

        @since HttpClientIo 1.0
    */
    string getAssumeEncoding() {
        return opts.assume_encoding;
    }

    #! Returns @ref True if response bodies with a content coding are returned as received
    /** @return the \c encoding_passthru option

        @since HttpClientIo 1.0
    */
    bool getEncodingPassthru() {
        return opts.encoding_passthru;
    }

    #! Returns @ref True if HTTP/3 can be used
    /** @return the \c enable_http3 option

        @since HttpClientIo 1.0
    */
    bool getEnableHttp3() {
        return opts.enable_http3;
    }

    #! Returns the maximum size of a response body that is returned whole; 0 means no limit
    /** @return the \c max_response_body_size option

        @since HttpClientIo 1.0
    */
    int getMaxResponseBodySize() {
        return opts.max_response_body_size;
    }

    #! Lowers the highest maximum size of a response body that the manager uses, and the current one to it
    /** After this call, the \c max_response_body_size option of a request (see @ref HttpClientRequestOptions) with a
        higher value, or with 0 (no limit), gives the limit set here; a \c max_response_body_size option of the manager
        that is higher, or not set, is lowered at once.  The limit applies to each request made after the call, also on
        connections that are open already.  A limit is only ever lowered: a call with a higher value than the current
        limit changes nothing, and there is no way to raise or remove a limit.

        The code that made a manager can use this to keep its bound when it gives the manager, or a client that uses it,
        to other code.  Every code that has the manager can lower the limit, for all users of the manager.

        A copy of the manager (see @ref copyWithTlsOptions()) has its limit too.

        @param limit the limit in bytes, which must be positive

        @par Example:
        @code{.py}
# response bodies of at most 10 MiB, whatever a request asks for
mgr.limitMaxResponseBodySize(10 * 1024 * 1024);
        @endcode

        @throw HTTPCLIENT-OPTION-ERROR \a limit is not positive

        @see @ref getMaxResponseBodySizeLimit()

        @since HttpClientIo 1.57
    */
    limitMaxResponseBodySize(int limit) {
        AutoLock al(body_size_lock);
        int new_limit = http_client_lower_body_size_limit(limit, body_size_limit);
        # the maximum first: a request that sees the limit finds a maximum that is not higher
        opts.max_response_body_size = http_client_limit_body_size(opts.max_response_body_size, new_limit);
        body_size_limit = new_limit;
    }

    #! Returns the highest maximum size of a response body that the manager uses; 0 means any
    /** @return the limit set with @ref limitMaxResponseBodySize(), or 0

        @since HttpClientIo 1.57
    */
    int getMaxResponseBodySizeLimit() {
        return body_size_limit;
    }

    #! Returns @ref True if GET requests can have a body
    /** @return the \c allow_get_body option

        @since HttpClientIo 1.0
    */
    bool getAllowGetBody() {
        return opts.allow_get_body;
    }

    #! Checks the framing of a request before a connection is chosen
    /** Rejects a GET request body unless the \c allow_get_body option is set, and the header fields that no protocol
        allows; the connection checks the fields again for its protocol (see @ref httpclientio_request_headers)
    */
    private checkRequestBody(string method, *hash<auto> headers, *data body, bool body_streaming = False) {
        check_http_request_headers(headers, True, body, body_streaming);
        if (!opts.allow_get_body) {
            check_http_request_body(method, body, body_streaming);
        }
    }

    #! Returns the maximum number of redirects that requests follow
    /** @return the \c max_redirects option

        @since HttpClientIo 1.0
    */
    int getMaxRedirects() {
        return opts.max_redirects;
    }

    #! Returns @ref True if redirect responses are returned to the caller instead of being followed
    /** @return the \c redirect_passthru option

        @since HttpClientIo 1.0
    */
    bool getRedirectPassthru() {
        return opts.redirect_passthru;
    }

    #! Returns the additional sensitive header names configured on this manager, if any
    /** @return the names given with the \c sensitive_headers option and with @ref addSensitiveHeaders()

        @since HttpClientIo 1.0
    */
    *list<string> getSensitiveHeaders() {
        return opts.sensitive_headers;
    }

    #! Declares further header names as carrying credentials for every request of the manager
    /** Like the names given with the \c sensitive_headers option, the names are stripped on a redirect to another
        origin (and restored on a return to the origin) in every request of the manager that follows redirects
        (@ref request(), @ref requestAsync(), @ref openStream(), the @ref HttpClientRequestPollOperation "poll
        operations" and the followers that @ref getRedirectFollower() returns), whoever issues the request; a request
        that has already started keeps the names that applied when it started.  A REST client of the
        @ref restclientiointro "RestClientIo" module declares its sensitive headers only with a manager that it
        created, or that the client it was copied from with
        @ref RestClientIo::RestClientIo::copyWithUrl() "copyWithUrl()" created; a manager that is given to it, and
        so can be shared with other clients, is not changed, as the names of a client apply only to that client.
        Code that sends requests with a shared manager directly gives the names of the client with each request,
        with the \c sensitive_headers request option
        (@ref HttpClientRequestOptions) and the client's @ref RestClientIo::RestClientIo::getSensitiveHeaders()
        "getSensitiveHeaders()".

        Names can only be added: a declaration makes the manager send less to another origin, never more, so there is
        no caller check.  \c Proxy-Authorization is never stripped, as it is meant for the proxy; the connection
        sends it only to a proxy (see @ref Qore::HTTPClient "HTTPClient").

        @param names the header names; matched without regard to case

        @throw SENSITIVE-HEADER-ERROR a name is not a non-empty string, or it contains a control character (as
        with @ref Qore::HTTPClient::addSensitiveHeaders() "HTTPClient::addSensitiveHeaders()"); no name is declared
        then

        @since HttpClientIo 1.0
    */
    addSensitiveHeaders(softlist<auto> names) {
        # every name is checked before any is declared
        hash<string, bool> add = map {$1: True}, HttpClientConnectionManager::checkSensitiveHeaderNames(names);
        if (!add) {
            return;
        }
        AutoLock al(sensitive_lock);
        hash<string, bool> cur = {};
        foreach string h in (opts.sensitive_headers) {
            cur{h.lwr()} = True;
        }
        if (!(add - keys cur)) {
            return;
        }
        # a new list is assigned in one step, so a request that reads the names sees the old or the new list
        opts.sensitive_headers = keys (cur + add);
    }

    #! Checks sensitive header names before they are declared
    /** The names are checked as the \c sensitive_headers option and @ref addSensitiveHeaders() of a manager check
        them, and as @ref Qore::HTTPClient::addSensitiveHeaders() "HTTPClient::addSensitiveHeaders()" does, so that
        code that takes the names in an option of its own rejects them when they are given, not only when a
        connection manager is created from them

        @param names the header names

        @return the names, each in lower case, without duplicates and without \c Proxy-Authorization, which is
        never stripped

        @throw SENSITIVE-HEADER-ERROR a name is not a non-empty string, or it contains a control character

        @since HttpClientIo 1.0
    */
    static list<string> checkSensitiveHeaderNames(softlist<auto> names) {
        hash<string, bool> rv = {};
        foreach auto h in (names) {
            HttpClientConnectionManager::checkSensitiveHeaderName(h);
            string lh = h.lwr();
            if (lh != "proxy-authorization") {
                rv{lh} = True;
            }
        }
        return keys rv;
    }

    #! Checks a sensitive header name of the \c sensitive_headers option or of @ref addSensitiveHeaders()
    /** @throw SENSITIVE-HEADER-ERROR the name is not a non-empty string, or it contains a control character
    */
    private:internal static checkSensitiveHeaderName(auto h) {
        if (h.typeCode() != NT_STRING) {
            throw "SENSITIVE-HEADER-ERROR", sprintf("a sensitive header name must be a non-empty string; got type %y",
                h.type());
        }
        if (!h.val()) {
            throw "SENSITIVE-HEADER-ERROR", "a sensitive header name must be a non-empty string; got an empty string";
        }
        # a header name never contains a control character such as CR or LF (RFC 9110 section 5.1)
        if (h =~ /[[:cntrl:]]/) {
            throw "SENSITIVE-HEADER-ERROR", "a sensitive header name must not contain control characters";
        }
    }

    #! Returns a redirect follower for a request with the redirect options of this manager
    /** Used by clients that send requests with the lower-level APIs of the manager and follow redirects
        themselves, so that they follow them with the same rules and limits as @ref request()

        @param url the URL of the request; only the scheme, host, and port are used
        @param path the request target
        @param method the HTTP method
        @param headers the request headers as sent
        @param body the request body as sent
        @param sensitive_headers optional additional sensitive header names for this request, merged with the
        manager's \c sensitive_headers option
        @param max_redirects the maximum number of redirects of the request, if it is lower than the
        \c max_redirects option of this manager (ex: 0 for a request that must not follow redirects, such as a token
        request); see @ref getRequestMaxRedirects()

        @return a redirect follower for the request; the URLs in its errors are given with their password and the
        values of their sensitive query parameters masked

        @throw HTTP-CLIENT-URL-ERROR the URL is invalid or has no host
        @throw HTTPCLIENT-OPTION-ERROR \a max_redirects is negative

        @since HttpClientIo 1.0
    */
    HttpRedirectFollower getRedirectFollower(string url, string path, string method, *hash<auto> headers,
            *data body, *softlist<string> sensitive_headers, *int max_redirects, *bool redirect_passthru) {
        *list<string> merged = opts.sensitive_headers;
        if (sensitive_headers) {
            list<string> all = merged ?? ();
            all += sensitive_headers;
            merged = all;
        }
        HttpRedirectFollower rf(url, path, method, headers, body, getRequestMaxRedirects(max_redirects),
            redirect_passthru ?? opts.redirect_passthru, merged);
        # the URLs in its errors are given with their sensitive query values masked
        rf.setDiagnosticMask(\http_client_diagnostic_target());
        return rf;
    }

    #! Returns the redirect limit of a request
    /** @param max_redirects the limit of the request, if any

        @return the \c max_redirects option of this manager without \a max_redirects, else the lower of the two: a
        request can follow fewer redirects than the manager allows, never more (qore#9035)

        @throw HTTPCLIENT-OPTION-ERROR \a max_redirects is negative
    */
    int getRequestMaxRedirects(*int max_redirects) {
        if (!exists max_redirects) {
            return opts.max_redirects;
        }
        if (max_redirects < 0) {
            throw "HTTPCLIENT-OPTION-ERROR", sprintf("max_redirects must be >= 0, got %d", max_redirects);
        }
        return max_redirects < opts.max_redirects ? max_redirects : opts.max_redirects;
    }

    #! Returns the configured protocol mode (@c "auto", @c "h1", @c "h2", @c "h3")
    string getProtocolMode() {
        return opts.protocol;
    }

    #! Internal: logging helper
    private log(int level, string fmt) {
        if (logger) {
            call_function_args(\logger.log(), (level, "HttpClientConnectionManager: " + fmt) + argv);
        }
    }
}

#! Future subclass that extracts Set-Cookie headers when the caller resolves it
/** Overrides \c get() to process cookies from the response headers before
    returning.  No extra threads — cookie extraction happens synchronously
    on the caller's thread when they call \c get().
*/
class CookieExtractingFuture inherits Future<auto> {
    private {
        Future real_future;
        CookieJar jar;
        string host;
        string path;
        bool is_secure;
    }

    constructor(Future real_future, CookieJar jar, string host, string path,
            bool is_secure) {
        self.real_future = real_future;
        self.jar = jar;
        self.host = host;
        self.path = path;
        self.is_secure = is_secure;
    }

    #! Blocks until the response is available, then extracts cookies and returns it
    auto get(timeout timeout_ms = 0) {
        auto rv = real_future.get(timeout_ms);
        if (rv.typeCode() == NT_HASH && rv.headers) {
            jar.processResponseHeaders(host, path, is_secure, rv.headers);
        }
        return rv;
    }

    bool isDone() {
        return real_future.isDone();
    }

    bool isError() {
        return real_future.isError();
    }

    bool cancel() {
        return real_future.cancel();
    }
}

#! Watches the notifier of a happy-eyeballs race that the manager drives, and steps the race on completion
/** The completion is delivered on a callback worker of the async I/O controller (not on its I/O thread), where the
    race's step runs: a synchronous race that went on in the background (see
    @ref HttpClientConnectionManager::heHandOverRace()), or an async race (see
    @ref HttpClientConnectionManager::heWatchAsyncRace(); qore#8913).  The step is a closure of the manager,
    which does not keep the manager alive.
*/
class HttpClientRaceWatchOperation inherits AsyncSocketIo::NotifierPollOperation {
    private {
        #! the step of the race, called on completion
        code<nothing()> step;
    }

    constructor(EventNotifier notifier, code<nothing()> step) : AsyncSocketIo::NotifierPollOperation(notifier) {
        self.step = step;
    }

    #! Steps the race, whatever the outcome of the watch (signaled, timed out or canceled)
    nothing onComplete(hash<SocketPollResultInfo> result) {
        runStep(step);
    }

    #! Runs a step of a race: a call on a manager that was deleted (its closeAll() ended the race) is ignored
    /** Any other exception is raised to the controller's callback dispatcher, which reports it through the
        controller's logger, or on stderr without one (see @ref Qore::AsyncIoController), whether or not the manager
        still exists
    */
    static runStep(code<nothing()> step) {
        try {
            step();
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "OBJECT-ALREADY-DELETED") {
                return;
            }
            rethrow;
        }
    }
}

} # namespace HttpClientIo
