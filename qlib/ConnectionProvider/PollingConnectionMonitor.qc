# -*- mode: qore; indent-tabs-mode: nil -*-
# Qore PollingConnectionMonitor class definition

/*  PollingConnectionMonitor.qc Copyright 2016 - 2026 Qore Technologies, s.r.o.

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

#! The ConnectionProvider namespace
/** All public declarations in the %ConnectionProvider module are defined in this namespace
*/
public namespace ConnectionProvider {
#! The start of a ping of a @ref ConnectionProvider::PollingConnectionMonitor "PollingConnectionMonitor": the bound of the work before its I/O
/** Given to @ref ConnectionProvider::PollingConnectionMonitor::startPollConnect() "PollingConnectionMonitor::startPollConnect()"
    (see @ref pcm_start_contract)

    @since ConnectionProvider 3.1
*/
public hashdecl PollingConnectionMonitorPingStartInfo {
    #! the time by which the start must have returned: the start of the ping plus \c timeout; @ref nothing if the ping timeout is 0 or negative, which bounds neither the start nor the I/O of a ping
    *date deadline;

    #! the ping timeout of the monitor, which bounds the start if it is positive
    date timeout;

    #! the cancellation scope of the start
    /** It belongs to the thread that runs the start; it is requested when \c deadline (if any) passes and when the monitor
        cancels the ping (when it is stopped, or the connection is removed or replaced), and is released by the
        monitor when the start returns
    */
    Qore::Thread::CancellationScope scope;
}

#! A ping task of a @ref ConnectionProvider::PollingConnectionMonitor "PollingConnectionMonitor" that was still running when a bounded stop returned
/** @since ConnectionProvider 3.1
*/
public hashdecl PollingConnectionMonitorTaskInfo {
    #! the name of the connection
    string name;

    #! where the task was
    /** - \c "start": before the I/O of the ping, in
          @ref ConnectionProvider::PollingConnectionMonitor::startPollConnect() "PollingConnectionMonitor::startPollConnect()"
        - \c "dispatch": after it, in the first step of the I/O of the ping or in the handling of its result
    */
    string phase;

    #! when the task started
    date started;
}

#! The outcome of @ref ConnectionProvider::PollingConnectionMonitor::stop(timeout) "PollingConnectionMonitor::stop(timeout)" and @ref ConnectionProvider::PollingConnectionMonitor::stopClear(timeout) "PollingConnectionMonitor::stopClear(timeout)"
/** @since ConnectionProvider 3.1
*/
public hashdecl PollingConnectionMonitorStopInfo {
    #! @ref True if every ping task of the monitor ended by the timeout, and \c io_processed is @ref True
    bool complete = True;

    #! the number of ping tasks of the monitor that had started and not ended; at least the number of \c tasks
    /** A task that the async I/O controller had not started yet is not counted: the stop takes it back, and it does
        nothing when the controller starts it (since ConnectionProvider 3.33)
    */
    int outstanding = 0;

    #! the ping tasks that were still running, ordered by connection name
    list<hash<PollingConnectionMonitorTaskInfo>> tasks = ();

    #! @ref True if the async I/O controller had processed the cancellation of the pings in their I/O by the timeout
    /** Checked only when the stop cancelled pings; the controller's wait covers every operation submitted to the
        controller of the process up to then, not only the monitor's, and fails if its I/O thread is not running
    */
    bool io_processed = True;
}

#! Class for monitoring connection supporting the polling API
/** Uses per-connection timers via the AsyncIoController timer API instead of a dedicated timer
    thread. Each connection gets its own timer that fires at the appropriate interval, dispatching
    ping operations to the thread pool via submitTask().

    Since ConnectionProvider 3.18, stopping a monitor or removing or replacing a connection cancels only
    that monitor's pings, even when other monitors on the same controller use the same connection name.

    A ping of the monitor whose start is refused (see AbstractConnection::requireSandboxAccess()) counts as a failed ping:
    the connection is marked as down until a ping succeeds.  A refused call of AbstractConnection::ping() does not
    change the connection's status.

    @since ConnectionProvider 1.7
*/
public class PollingConnectionMonitor inherits LoggerWrapper {
    public {
        #! Polling event map
        const hash<string, string> PollEventMap = {
            SOCK_POLLIN: "read",
            SOCK_POLLOUT: "write",
            SOCK_POLLIN | SOCK_POLLOUT: "read and write",
        };
    }

    private {
        #! Lock for atomic actions
        /** @anchor pcm_lock_pin
            Every method that locks this mutex pins it in a local first:
            @code
            Mutex m_pin = m;
            @endcode
            and locks and unlocks it with the local: the member can be gone when it is unlocked.

            Ping results are delivered on async I/O controller worker threads
            (@ref handlePingResult()), and the monitor can be destroyed —
            explicitly with @c delete, or by its owner dropping the last
            reference — while such a callback is running.  %Qore destroys an
            object's members only @b after its destructor returns, and entering
            a method is still allowed in that window, so the worker can be
            holding this mutex exactly when the member cleanup deletes it.
            @ref Qore::Thread::AutoLock "AutoLock" (and
            @ref Qore::Thread::Mutex::lock() "Mutex::lock()") reference only the
            lock's private data, not the @ref Qore::Thread::Mutex "Mutex"
            object, so without the pin that cleanup fires \c "LOCK-ERROR: TID N
            deleted Mutex object while TID M was holding the lock" in the
            thread destroying the monitor.

            The pin is a local-only reference: member cleanup then finds the
            object still referenced and defers its destructor until the pin goes
            out of scope, by which time the lock has been released, so the
            deferred destructor runs cleanly.  This is the same idiom used for
            \c HttpClientConnectionManager's \c pool_lock in the %HttpClientIo
            module.  It complements — and does not replace — the teardown
            drain in @ref stop(): the drain stops new work, the pin makes the
            lock outlive any callback that is already inside the object.
        */
        Mutex m();

        #! Connection cache; unique name -> connection object wrapper
        hash<string, hash<PollInfo>> cache;

        #! Autostart monitoring with first connection
        bool autostart = True;

        #! Whether monitoring is active
        bool active = False;

        #! The number of stops in progress (calls of stop(), stopClear() and their variants with a timeout)
        /** While it is not 0, start() throws an exception and add() and addOrUpdate() do not restart monitoring, so
            that a stop that waits for the ping tasks of the monitor is not left waiting for the pings of a monitoring
            that another call started meanwhile (a bounded stop that returns first must not end the stopping of the
            monitor while another stop still waits)
        */
        int stopping = 0;

        #! ping timeout duration
        date ping_timeout = DefaultPingTimeout;

        #! ping repeat duration
        date ping_repeat = DefaultPingRepeat;
    }

    public {
        #! Default ping timeout duration
        /** Public so that connection classes that cannot use the polling API can bound their own
            pings with the same value; a ping runs unattended, on a timer, in a thread that
            something else waits on, so it needs an upper bound whichever path monitors it.
        */
        const DefaultPingTimeout = 30s;

        #! Default ping repeat duration
        const DefaultPingRepeat = 1m;
    }

    private:internal {
        #! Async I/O controller for delegating socket operations
        AsyncSocketIo::AsyncSocketIoController controller;

        #! WaitGroup for tracking active/inactive state
        WaitGroup mcnt();

        #! The pings that wait for their timer or for a thread of the task pool, and the ping tasks that run
        /** Their closures hold this object, not the monitor, which can be destroyed before they run
        */
        Priv::PingWork ping_work();

        #! The ping tasks that are running, by task ID; for the cancellation of ping starts and for stop(timeout)
        hash<string, hash<PingTaskInfo>> ping_tasks();

        #! The ID of the last ping task that ran
        int ping_task_seq = 0;

        #! The last generation given to a ping or a connection entry of the monitor; see nextGen()
        int ping_gen_seq = 0;

        #! The connections whose pings in their I/O the stops in progress cancel, with the number of these stops
        /** A stop that runs while another is in progress also cancels them (the cancellation is idempotent) and
            waits for the controller to process the cancellations, so that its result describes the monitor, also
            when the other stop cancelled the pings
        */
        hash<string, int> stop_cancel_names();
    }

    #! Creates the object with an explicit async I/O controller and no logger
    /** @param controller the async I/O controller to use for polling and timers

        @note A controller is also a @ref Qore::Logger::LoggerInterface "LoggerInterface" (through
        @ref Logger::LoggerWrapper "LoggerWrapper"): without this variant, a controller of a subclass of
        @ref AsyncSocketIo::AsyncSocketIoController "AsyncSocketIoController" given alone matches both other
        variants imperfectly, and the variant with fewer omitted optional parameters, \c constructor(*LoggerInterface),
        would take it as the logger, as the rules of overloading in the language reference give (qore#8821)

        @since ConnectionProvider 3.1
    */
    constructor(AsyncSocketIo::AsyncSocketIoController controller) : LoggerWrapper() {
        self.controller = controller;
    }

    #! Creates the object with an explicit async I/O controller
    /** @param controller the async I/O controller to use for polling and timers
        @param logger an optional logger for the monitor

        @since ConnectionProvider 3.1
    */
    constructor(AsyncSocketIo::AsyncSocketIoController controller, *LoggerInterface logger)
            : LoggerWrapper(logger) {
        self.controller = controller;
    }

    #! Creates the object using the global async I/O controller
    /** @param logger an optional logger for the monitor
    */
    constructor(*LoggerInterface logger) : LoggerWrapper(logger) {
        self.controller = AsyncSocketIo::getGlobalAsyncIoController();
    }

    #! Stops monitoring and destroys the object
    /** As stop(): on a thread of the async I/O controller, a ping task that is running is not waited for; it ends
        without a result, and the operation of its ping is aborted
    */
    destructor() {
        ping_work.close();
        stop();
    }

    #! Returns information about the object
    hash<auto> getInfo() {
        return {
            "autostart": autostart,
            "connections": (map {
                $1.key: $1.value.ping_active ? "I/O"
                    : ($1.value.timer_id ? "timer" : "idle"),
            }, cache.pairIterator()),
            "active": active,
        };
    }

    #! Set autostart flag
    setAutostart(bool autostart = True) {
        self.autostart = autostart;
    }

    #! Get autostart flag
    bool getAutostart() {
        return autostart;
    }

    #! Starts monitoring
    /** @throw MONITOR-START-ERROR if monitoring is already active or the monitor is being stopped: a call of stop(),
        stopClear() or one of their variants with a timeout has not returned
    */
    start() {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        # messages queued by deferLog() under the lock are emitted after it is released
        on_exit flushDeferredLogs();
        m_pin.lock();
        on_exit m_pin.unlock();

        if (stopping > 0) {
            throw "MONITOR-START-ERROR", "cannot start while the monitor is being stopped";
        }
        if (active) {
            throw "MONITOR-START-ERROR", "monitor is already running";
        }

        startIntern();
    }

    #! Stops monitoring and waits without a time limit for the monitor's ping tasks to end
    /** Pings in their I/O are cancelled, and a ping that is still before its I/O (in startPollConnect()) is
        cancelled through the @ref Qore::Thread::CancellationScope "CancellationScope" of its start (see
        @ref pcm_start_contract); the method then waits for every ping task of the monitor to end, however long
        that takes.  Use stop(timeout) to bound the wait.

        A ping whose task has not started is taken back instead: it does nothing when the task starts.

        On a thread of the async I/O controller, in a callback or in a task submitted with
        @ref AsyncSocketIo::AsyncSocketIoController::submitTask() "submitTask()", the method requests the cancellation
        of the ping tasks that are running and returns without waiting for them, as they can need such a thread
        themselves; their results are discarded, as for stop(timeout).

        @since ConnectionProvider 3.33 does not wait for ping tasks on a thread of the async I/O controller
    */
    stop() {
        stopIntern(False);
    }

    #! Stops monitoring and waits for the monitor's ping tasks to end, at most until the given timeout
    /** Stops monitoring as stop() does, but waits for the ping tasks of the monitor only until the timeout from the
        call: a task that has not ended by then is reported in the result instead of being waited for.

        @param timeout_ms the longest time to wait (a @ref timeout_type "timeout" value: an integer in milliseconds
        or a relative date/time value); a value of 0 or less does not wait at all: the method stops monitoring,
        requests the cancellation of the ping tasks and reports the tasks that are still running.  Unlike the
        wait methods of @ref Qore::Thread::Counter "Counter" and @ref Qore::Thread::Condition "Condition", 0 or a
        negative value never means a wait without a time limit; call stop() without an argument for that

        @return the outcome of the stop: \c complete is @ref True if every ping task of the monitor ended by the
        timeout; otherwise \c tasks gives the tasks still running (see
        @ref ConnectionProvider::PollingConnectionMonitorStopInfo "PollingConnectionMonitorStopInfo")

        @note A task that is still running when the method returns ends on its own later, and its result is
        discarded, as monitoring has stopped; a later stop() or stop(timeout) waits for it or reports it again.
        Monitoring stays stopped while any stop is in progress: while another call of stop(), stopClear() or a
        variant with a timeout has not returned, start() throws an exception and add() and addOrUpdate() add
        connections without restarting monitoring; once every stop has returned, start() can start monitoring again
        (also while such a task is still running), and add() restarts it if \a autostart is set.  Destroying the
        monitor calls stop(), which waits for such a task without a time limit, but not on a callback worker or in a
        task of the async I/O controller.

        @note When another stop is in progress, this method neither waits for it to return nor ends it: it waits for
        the ping tasks of the monitor and for the processing of the cancellation of the pings in their I/O that
        either stop cancelled, at most until its own timeout, and its result describes them all

        @par Example:
        @code{.py}
hash<PollingConnectionMonitorStopInfo> info = monitor.stop(10s);
if (!info.complete) {
    log("ping tasks still running: %y", (map $1.name, info.tasks));
}
        @endcode

        @since ConnectionProvider 3.1
    */
    hash<PollingConnectionMonitorStopInfo> stop(timeout timeout_ms) {
        return stopIntern(False, timeout_ms);
    }

    #! Stops monitoring and clears all connections, waiting without a time limit for the monitor's ping tasks to end
    /** As stop(), and removes every connection from the monitor.  Use stopClear(timeout) to bound the wait.  As stop(),
        it does not wait for running ping tasks on a callback worker or in a task of the async I/O controller.
    */
    stopClear() {
        stopIntern(True);
    }

    #! Stops monitoring and clears all connections, waiting for the monitor's ping tasks at most until the timeout
    /** As stop(timeout), and removes every connection from the monitor.

        @param timeout_ms the longest time to wait, as for stop(timeout): a value of 0 or less does not wait at all

        @return the outcome of the stop, as for stop(timeout)

        @since ConnectionProvider 3.1
    */
    hash<PollingConnectionMonitorStopInfo> stopClear(timeout timeout_ms) {
        return stopIntern(True, timeout_ms);
    }

    #! Stops monitoring, optionally clearing the connections, and waits for the ping tasks
    /** @param clear if the connections are removed
        @param timeout_ms the longest time to wait; @ref nothing to wait without a time limit; 0 or less: no wait

        @return the outcome of the stop; with no timeout, every task has ended, unless the calling thread is one of the
        async I/O controller that does not wait for them (see onSharedThread())
    */
    private:internal hash<PollingConnectionMonitorStopInfo> stopIntern(bool clear, *int timeout_ms) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        # the monotonic deadline, if the wait is bounded
        *int deadline_us;
        if (exists timeout_ms) {
            deadline_us = clock_getmicros_monotonic() + timeout_ms * 1000;
        }
        int count;
        # the connections whose pings in their I/O this stop cancels
        list<string> cancel_ping_names;
        # and those that it cancels again, as another stop in progress cancelled them
        list<string> cancel_again_names;
        list<CancellationScope> start_scopes;
        # if this stop ended monitoring
        bool was_active;
        # if this stop is counted in "stopping"
        bool counted;
        # the stop ends, however the method ends (also with an exception, such as the cancellation of the calling
        # thread, which is deferred while the lock is taken): monitoring has ended, and this stop no longer keeps it
        # stopped
        on_exit defer_thread_cancel(sub () {
            # this stop is no longer counted before monitoring is marked as ended, so that a thread that waitStop()
            # wakes can start monitoring again
            if (counted) {
                AutoLock al(m);
                --stopping;
                foreach string name in (cancel_ping_names) {
                    if (!--stop_cancel_names{name}) {
                        remove stop_cancel_names{name};
                    }
                }
            }
            if (was_active) {
                mcnt.done();
            }
        });
        {
            AutoLock al(m);
            # counted first, so that monitoring is not restarted until this stop returns, whatever happens below
            ++stopping;
            counted = True;
            count = cache.size();
            if (active) {
                active = False;
                was_active = True;
            }
            # the pings that the other stops in progress cancel
            cancel_again_names = keys stop_cancel_names;
            foreach string name in (keys cache) {
                cancelPingTimer(name);
                if (cache{name}.ping_active) {
                    cache{name}.ping_active = False;
                    # listed for the stops that run while this one is in progress, until the exit handler above
                    ++stop_cancel_names{name};
                    cancel_ping_names += name;
                }
            }
            # every ping start of the monitor is cancelled, also one of a connection removed or replaced meanwhile
            start_scopes = takeStartScopes();
            if (clear) {
                remove cache;
            }
        }
        # Cancel outside the lock to avoid deadlock with callbacks
        cancelStartScopes(start_scopes);
        foreach string name in (cancel_ping_names) {
            controller.cancelByOwner(getPingOwner(name));
        }
        # cancelled again here, so that the controller's wait below covers them also if the other stop has not
        # cancelled them yet (no ping of the monitor is submitted to the controller while a stop is in progress)
        if (cancel_again_names) {
            hash<string, bool> own_names = (map {$1: True}, cancel_ping_names) ?? {};
            foreach string name in (cancel_again_names) {
                if (!own_names{name}) {
                    controller.cancelByOwner(getPingOwner(name));
                }
            }
        }
        hash<PollingConnectionMonitorStopInfo> rv();
        if (!exists deadline_us) {
            if (was_active || cancel_ping_names || cancel_again_names) {
                controller.waitForProcessing();
            }
        } else if (cancel_ping_names || cancel_again_names) {
            # a bounded stop waits for the controller only when pings were cancelled (the wait covers every
            # operation submitted to the controller up to now; it has no time limit with a timeout of 0)
            int wait_ms = remainingMs(deadline_us);
            rv.io_processed = wait_ms > 0 ? controller.waitForProcessing(wait_ms) : False;
        }
        # Wait for all running ping tasks to complete
        if (!exists deadline_us) {
            # not on a thread that the tasks can need: they run in the task pool, and the start of a ping can wait for
            # callbacks; with all such threads waiting here, none of the tasks would end
            if (!onSharedThread()) {
                ping_work.waitEnd();
            }
        } else {
            # (the counter's wait has no time limit with a timeout of 0 or less)
            int wait_ms = remainingMs(deadline_us);
            if (wait_ms > 0) {
                ping_work.waitEnd(wait_ms);
            }
            # the tasks and the count are read together under the lock: a task leaves the list before it leaves
            # the count, so the count is at least the number of tasks listed
            AutoLock al(m);
            rv.outstanding = ping_work.getRunning();
            foreach hash<PingTaskInfo> task in (ping_tasks.values()) {
                rv.tasks += <PollingConnectionMonitorTaskInfo>{
                    "name": task.name,
                    "phase": task.phase,
                    "started": task.started,
                };
            }
            # ordered by connection name, then by start time
            if (rv.tasks.size() > 1) {
                rv.tasks = sort(rv.tasks, int sub (hash<PollingConnectionMonitorTaskInfo> l,
                        hash<PollingConnectionMonitorTaskInfo> r) {
                    return (l.name <=> r.name) ?: (l.started <=> r.started);
                });
            }
            rv.complete = !rv.outstanding && rv.io_processed;
        }
        if (clear) {
            log(LoggerLevel::INFO, "removed all connections (%d connection%s removed)", count,
                count == 1 ? "" : "s");
        }
        return rv;
    }

    #! Returns @ref True on a thread that other work of the async I/O controller can need
    private:internal static bool onSharedThread() {
        return Qore::AsyncIoController::onCallbackWorker() || Qore::AsyncIoController::onTaskWorker();
    }

    #! Cancels the timer of the next ping of a connection, if any; called with the lock held
    /** An entry has a timer from the time its next ping is scheduled until the task of the ping takes the lock.  The
        ping is taken back first, so it is not made even if its timer has fired and its task waits for a thread of
        the task pool, which can be the thread that calls this method
    */
    private:internal cancelPingTimer(string name) {
        *int timer_id = cache{name}.timer_id;
        if (timer_id) {
            # an entry with a timer has the generation that its ping was scheduled with
            ping_work.takeBack(cache{name}.ping_gen);
            delete cache{name}.timer_id;
            controller.cancelTimer(timer_id);
        }
    }

    #! Returns the milliseconds left until the given monotonic deadline, rounded up; 0 if it has passed
    private:internal static int remainingMs(int deadline_us) {
        int us = deadline_us - clock_getmicros_monotonic();
        return us > 0 ? (us + 999) / 1000 : 0;
    }

    #! Removes and returns the cancellation scopes of the monitor's ping starts; called with the lock held
    /** @param name the connection whose ping starts are returned; @ref nothing for all of them

        @return the scopes, which are no longer listed: each is requested once
    */
    private:internal list<CancellationScope> takeStartScopes(*string name) {
        list<CancellationScope> rv();
        foreach string id in (keys ping_tasks) {
            if (ping_tasks{id}.scope && (!exists name || ping_tasks{id}.name == name)) {
                rv += remove ping_tasks{id}.scope;
            }
        }
        return rv;
    }

    #! Requests the cancellation scopes of ping starts; called without the lock held
    /** A scope that has been released meanwhile, because its start ended, ignores the request.  An error (the
        calling code may not control threads) is logged: such a start still ends by the ping timeout.
    */
    private:internal cancelStartScopes(list<CancellationScope> scopes) {
        foreach CancellationScope scope in (scopes) {
            try {
                scope.cancel("the polling connection monitor cancelled the ping before its I/O");
            } catch (hash<ExceptionInfo> ex) {
                log(LoggerLevel::WARN, "cannot cancel the start of a ping in TID %d; it ends by the ping timeout: "
                    "%s", scope.getThreadId(), log_get_masked_exception_summary(ex));
            }
        }
    }

    #! Waits for monitoring to stop if active
    waitStop() {
        mcnt.wait();
    }

    #! Returns @ref True if monitoring is active
    bool running() {
        return mcnt.getCount() > 0;
    }

    #! Adds a connection to be monitored
    /** @param conn the connection to be monitored; must support the connection polling API
        @param other a free-form hash to be stored alongside the connection
        @param start_pending wait until the next cycle to poll

        @throw MONITOR-CONNECTION-ERROR the connection does not support the connection polling API
        @throw MONITOR-ADD-ERROR a different connection with this name is already being monitored
    */
    add(AbstractConnection conn, *hash<auto> other, *bool start_pending) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        string name = conn.getName();
        if (!conn.supportsPollingApi()) {
            throw "MONITOR-CONNECTION-ERROR", sprintf("Connection %y does not support the polling API and cannot be "
                "added to the polling connection monitor", name);
        }
        # messages queued by deferLog() under the lock are emitted after it is released
        on_exit flushDeferredLogs();
        m_pin.lock();
        on_exit m_pin.unlock();
        if (*hash<PollInfo> info = cache{name}) {
            # if the connection has already been added, then ignore
            if (info.conn == conn) {
                return;
            }
            # otherwise throw an exception
            throw "MONITOR-ADD-ERROR", sprintf("Connection %y with URL %y cannot be added, as connection %y with "
                "URL %y is already being monitored; update the connection if this definition should replace the "
                "existing one", name, http_mask_url(conn.getSafeUrl()), name, http_mask_url(info.conn.getSafeUrl()));
        }
        addOrUpdateIntern(conn, other, start_pending);
    }

    #! Adds or updates an existing connection that is already being monitored
    /** @param conn the connection to be monitored; must support the connection polling API
        @param other a free-form hash to be stored alongside the connection
        @param start_pending wait until the next cycle to poll

        @throw MONITOR-CONNECTION-ERROR the connection does not support the connection polling API

        @note The pings of a connection that is replaced are cancelled, and the new connection is stored, also when
        the calling thread is cancelled (@ref Qore::cancel_thread() "cancel_thread()") during the call: the
        cancellation is raised after the connection has been stored
    */
    addOrUpdate(AbstractConnection conn, *hash<auto> other, *bool start_pending) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        string name = conn.getName();
        if (!conn.supportsPollingApi()) {
            throw "MONITOR-CONNECTION-ERROR", sprintf("Connection %y does not support the polling API and cannot be "
                "added to the polling connection monitor", name);
        }
        # messages queued by deferLog() under the lock are emitted after the replacement, outside the deferral: a log
        # appender can do I/O, which must remain cancellable
        on_exit flushDeferredLogs();
        # once the pings of the entry that is replaced have been made stale, the entry must be replaced, or the
        # connection would no longer be pinged: the replacement runs with the cancellation of the thread deferred (the
        # waits for m and the cancellation of the pings are cancellation points); a cancellation is raised by the
        # first cancellation point after it
        defer_thread_cancel(\replaceEntry(), conn, other, start_pending);
    }

    #! Adds the entry of a connection or replaces the entry of the same name; called with the cancellation of the thread deferred, without the lock held
    /** The entry is replaced while the lock is held, when it has neither a timer nor an active ping: a ping that is
        active on the entry that is replaced is made stale and cancelled outside the lock (as the cancellation can
        call back into the monitor), and the entry is checked again, as a ping can become active on it meanwhile (by
        a call of start(), whose timer is due at once, or by another call of addOrUpdate())

        @param conn the connection to be monitored
        @param other a free-form hash to be stored alongside the connection
        @param start_pending wait until the next cycle to poll
    */
    private:internal replaceEntry(AbstractConnection conn, *hash<auto> other, *bool start_pending) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        string name = conn.getName();
        # the messages queued by deferLog() under the lock are emitted by the caller, after the deferral
        while (True) {
            # the starts of the pings that are cancelled
            list<CancellationScope> start_scopes;
            {
                # not lock(), which can be a method of a subclass's own class and could not be cancelled here
                AutoLock al(m_pin);
                *hash<PollInfo> info = cache{name};
                if (info) {
                    # if the connection has already been added, then ignore
                    if (info.conn == conn) {
                        return;
                    }
                    # cancel existing timer
                    cancelPingTimer(name);
                    # every ping of the entry is stale from now on: the end of a ping while the lock is released
                    # below, such as its result or its abandonment after an exception, must not handle its outcome
                    # or schedule a ping for the entry that is replaced
                    cache{name}.ping_gen = nextGen();
                }
                if (!info.ping_active) {
                    addOrUpdateIntern(conn, other, start_pending);
                    return;
                }
                # the ping is cancelled outside the lock, and the entry is checked again
                cache{name}.ping_active = False;
                start_scopes = takeStartScopes(name);
            }
            # Cancel outside the lock to avoid deadlock with callbacks
            cancelStartScopes(start_scopes);
            controller.cancelByOwner(getPingOwner(name));
        }
    }

    #! Removes the given connection
    /** @param name the connection to be removed

        @return @ref True if the connection was removed, @ref False if no such connection is being monitored

        @note Stops monitoring if the last connection is removed and the \a autostart flag is enabled

        @see removeConnectionEx()
    */
    bool removeConnection(string name) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        bool rv;
        bool need_cancel;
        list<CancellationScope> start_scopes;

        {
            m_pin.lock();
            on_exit m_pin.unlock();
            if (cache{name}) {
                cancelPingTimer(name);
                need_cancel = cache{name}.ping_active;
                if (need_cancel) {
                    start_scopes = takeStartScopes(name);
                }
                remove cache{name};
                rv = True;
                if (autostart && !cache && active) {
                    active = False;
                    mcnt.done();
                }
            } else {
                rv = False;
            }
        }
        # Cancel outside the lock to avoid deadlock with callbacks
        if (need_cancel) {
            cancelStartScopes(start_scopes);
            controller.cancelByOwner(getPingOwner(name));
        }
        return rv;
    }

    #! Removes the given connection
    /** @param name the connection to be removed

        @throw MONITOR-REMOVE-ERROR thrown if the named connection is not being monitored

        @see removeConnection()
    */
    removeConnectionEx(string name) {
        if (!removeConnection(name)) {
            throw "MONITOR-REMOVE-ERROR", sprintf("no connection %y is being monitored", name);
        }
    }

    #! Removes the given connection without canceling in-flight pings
    /** @param name the connection to be removed

        @return @ref True if monitoring was stopped due to removing the last connection

        Unlike removeConnection(), this method does not cancel in-flight ping operations via the
        controller.  This is useful during shutdown sequences where the caller holds locks and cannot
        afford to wait for cancellation.

        @see removeConnection()
    */
    *bool removeConnectionNoWait(string name) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        m_pin.lock();
        on_exit m_pin.unlock();
        if (cache{name}) {
            cancelPingTimer(name);
            remove cache{name};
            if (autostart && !cache && active) {
                active = False;
                mcnt.done();
                return True;
            }
        }
    }

    #! Adds or updates an existing connection that is already being monitored; called with the lock held
    /** @param conn the connection to be monitored; must support the connection polling API
        @param other a free-form hash to be stored alongside the connection
        @param start_pending wait until the next cycle to poll

        The entry that it replaces, if any, has neither a timer nor an active ping (see replaceEntry())
    */
    private addOrUpdateIntern(AbstractConnection conn, *hash<auto> other, *bool start_pending) {
        string name = conn.getName();
        cache{name} = <PollInfo>{
            "conn": conn,
            "other": other,
            # never the generation of a ping of an entry that this one replaces, or of an entry of the same name
            # that was removed: its late outcome must not be taken for one of this entry (qore#8920)
            "ping_gen": nextGen(),
        };
        # monitoring is not restarted while a stop is in progress
        if (stopping == 0) {
            if (autostart && !active) {
                startIntern();
            }
            if (active) {
                scheduleNextPing(name, start_pending ? ping_repeat : 0s);
            }
        }
    }

    #! Starts monitoring for all cached connections
    private startIntern() {
        active = True;
        mcnt.add();
        on_error {
            active = False;
            mcnt.done();
        }
        date now = now_us();
        foreach string name in (keys cache) {
            if (!cache{name}.timer_id && !cache{name}.ping_active) {
                # Calculate delay based on last ping time
                date delay = 0s;
                if (cache{name}.start) {
                    date next_due = cache{name}.start + ping_repeat;
                    if (next_due > now) {
                        delay = next_due - now;
                    }
                }
                scheduleNextPing(name, delay);
            }
        }
    }

    #! Schedules a timer that will submit a ping for the named connection after the given delay
    /** @param name the connection name
        @param delay how long to wait before firing the ping
    */
    private scheduleNextPing(string name, date delay) {
        if (!cache{name} || !active) {
            return;
        }
        # Cancel existing timer if any
        cancelPingTimer(name);
        string conn_name = name;
        int gen = cache{name}.ping_gen = nextGen();
        # the closures below hold these, not the monitor, which can be destroyed before they run
        Priv::PingWork work = ping_work;
        AsyncSocketIo::AsyncSocketIoController ctrl = controller;
        work.add(gen);
        # Create closures here (not nested inside the timer callback) to avoid
        # ThreadClosureVariableStack lookup failures on the I/O thread — nested
        # closures cannot resolve outer-scope closure variables across threads.
        code<nothing()> task = sub () {
            if (!work.begin(gen)) {
                # taken back meanwhile
                return;
            }
            on_exit work.end();
            try {
                submitPing(conn_name, gen);
            } catch (hash<ExceptionInfo> ex) {
                # the monitor was destroyed by a thread that does not wait for this task
                if (!PollingConnectionMonitor::endedWithMonitor(work, ex)) {
                    rethrow;
                }
            }
        };
        code<nothing()> cancel_cb = sub () {
            work.takeBack(gen);
        };
        try {
            # the timer's cancel callback takes the ping back when the module cleanup cancels the timer at the end of
            # the process, as its callback never runs then (qore#7116)
            cache{name}.timer_id = controller.addTimerDelay(delay, sub () {
                if (!work.isWaiting(gen)) {
                    return;
                }
                try {
                    ctrl.submitTask(task, cancel_cb);
                } catch (hash<ExceptionInfo> ex) {
                    # the sandbox of the monitor has too many waiting tasks: the ping is made later; the new timer
                    # takes the place of this one, so that it is not refused
                    if (ex.err == "SANDBOX-QUEUE-LIMIT") {
                        # the ping is taken back also if the monitor is destroyed meanwhile
                        work.takeBack(gen);
                        try {
                            postponePing(conn_name, gen, ex);
                        } catch (hash<ExceptionInfo> ex1) {
                            if (!PollingConnectionMonitor::endedWithMonitor(work, ex1)) {
                                rethrow;
                            }
                        }
                        return;
                    }
                    # at the end of the process, the module cleanup can refuse the task, whose cancel callback has
                    # taken the ping back then (qore#7116); any other refusal (the controller's pool stopped, for
                    # example) runs no cancel callback, so remove the refused generation from Priv::PingWork::waiting
                    # here rather than retaining it until the next cancelPingTimer() (stop() checks only running
                    # tasks via getRunning(), not waiting)
                    if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR") {
                        work.takeBack(gen);
                        rethrow;
                    }
                }
            # (no owner: the timer's callback is not tracked per owner, as before)
            }, "", cancel_cb);
        } catch (hash<ExceptionInfo> ex) {
            work.takeBack(gen);
            # at the end of the process, the work of the module cleanup cannot add timers after its deadline (see
            # @ref Qore::AsyncIoController::submit() "AsyncIoController::submit()"): the connection is not polled
            # again (qore#7027)
            if (ex.err != "ASYNC-IO-SHUTDOWN-ERROR") {
                rethrow;
            }
            # the monitor lock is held: emitted when it is released
            deferLog(LoggerLevel::DEBUG, sprintf("ping of connection %y not scheduled at the end of the process: "
                "%s", name, log_get_masked_exception_summary(ex)));
        }
    }

    #! Starts and submits a ping operation to the async I/O controller
    private submitPing(string name, int gen) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        # held here, as the monitor can be destroyed by a thread that does not wait for this task (see stop())
        Priv::PingWork work = ping_work;
        # Step 1: check eligibility and capture the connection reference under the lock,
        # then release the lock BEFORE calling startPollConnect().
        #
        # Rationale: startPollConnect() can block until the ping timeout (see @ref pcm_start_contract): an override
        # can open the connection in the context of the code that owns it and wait for it, and the operation of a
        # connection can load a schema when it is created.  If m were held during that wait, every
        # DelegatingPollOperation::onComplete() callback would queue a worker thread that immediately blocks on m in
        # handlePingResult(), exhausting the async I/O controller's callback worker pool and starving all new HTTP
        # request dispatches.
        #
        # We set ping_active = True before releasing the lock so that no concurrent submitPing() for the same
        # connection can start while we are outside the lock.  It is reset on every path: by the handling of the
        # outcome of the ping, by the monitor when it cancels the ping, or by abandonPing() when an exception ends
        # this method first, such as a cancellation of the thread raised at one of its cancellation points (the waits
        # for m, for example; qore#8892).
        *AbstractConnection conn;
        # the ID of this task in ping_tasks
        string task_id;
        # the cancellation scope that bounds the start of the ping (see @ref pcm_start_contract)
        *CancellationScope scope;
        # the error creating it
        *hash<ExceptionInfo> scope_ex;
        # the ping timeout that bounds the start, and the start of the ping
        date start_timeout;
        date ping_start;
        # done with the cancellation of the thread deferred: a cancellation raised by the wait for m would end the task
        # of the timer before the ping starts, leaving the ID of the timer that fired set, and no ping would be
        # scheduled again (qore#8892); a cancellation is raised by the first cancellation point of the ping instead,
        # which is handled as below; a closure, as a reference to a method of a builtin class has no Program, and its
        # deferral is refused for a sandboxed caller that may not control threads.  With an AutoLock, as a subclass can
        # set a lock of its own class, whose lock() would be code that cannot be cancelled here
        bool current;
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (!cache{name} || !active || cache{name}.ping_gen != gen || cache{name}.ping_active) {
                return;
            }
            current = True;
            delete cache{name}.timer_id;
            # Mark as active before releasing the lock to prevent concurrent submits
            cache{name}.ping_active = True;
            cache{name}.start = now_us();
            conn = cache{name}.conn;
            start_timeout = ping_timeout;
            ping_start = cache{name}.start;
            # the task is listed while it runs, with the scope of its start while the start runs, so that the
            # monitor can cancel the start and a bounded stop can report the task
            task_id = (++ping_task_seq).toString();
            ping_tasks{task_id} = <PingTaskInfo>{
                "name": name,
                "started": ping_start,
            };
            try {
                # a ping timeout of 0 or less disables the timeout (as for the I/O of the ping): the start can then
                # only be cancelled
                scope = new CancellationScope(start_timeout > 0s ? start_timeout : NOTHING,
                    sprintf("the start of the ping of connection %y exceeded the ping timeout of %y", name,
                        start_timeout));
                ping_tasks{task_id}.scope = scope;
            } catch (hash<ExceptionInfo> ex) {
                # handled as a ping that could not be started, below
                scope_ex = ex;
            }
        });
        if (!current) {
            return;
        }
        # the task is no longer listed however it ends (a cancellation of the thread is deferred while the lock is
        # taken)
        on_exit defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            remove ping_tasks{task_id};
        });
        # the operation of the ping
        AbstractPollOperation spop;
        # the generation under which the ping is current: that of its start, then that of its submission
        int cur_gen = gen;
        # set once the outcome of the ping has been handled, or the ping has been dropped or given to the controller
        bool settled;
        # an exception before then, such as a cancellation of the thread at one of its cancellation points (the waits
        # for m, the steps of the ping, the handlers), would leave the ping active and the connection without pings
        # (qore#8892): the ping ends without a result and the next one is scheduled (registered before the handlers
        # that hold m, so it runs after them)
        on_error if (!settled) {
            hash<ExceptionInfo> ping_ex = $1;
            # aborted first, by a static method: a call of a method of the monitor is refused once it is destroyed
            *hash<ExceptionInfo> abort_ex;
            if (spop) {
                defer_thread_cancel(sub () {
                    abort_ex = PollingConnectionMonitor::abortOperation(spop);
                });
            }
            try {
                defer_thread_cancel(\abandonPing(), name, cur_gen, exists spop, abort_ex, ping_ex);
            } catch (hash<ExceptionInfo> ex) {
                if (!PollingConnectionMonitor::endedWithMonitor(work, ex)) {
                    rethrow;
                }
            }
        }
        # m is NOT held here — startPollConnect() may block for async ping ops

        try {
            if (scope_ex) {
                throw scope_ex.err, scope_ex.desc, scope_ex.arg;
            }
            {
                # released when the start returns, however it returns (never a cancellation point): its request is
                # never raised after the start
                on_exit scope.release();
                spop = startPollConnect(name, conn, <PollingConnectionMonitorPingStartInfo>{
                    "deadline": start_timeout > 0s ? ping_start + start_timeout : NOTHING,
                    "timeout": start_timeout,
                    "scope": scope,
                });
            }
            # a start that returns after the monitor cancelled the ping (it was stopped, or the connection was
            # removed or replaced) has no I/O: its operation is aborted, and the task ends
            if (!startEnded(task_id, name, gen)) {
                settled = True;
                *hash<ExceptionInfo> abort_ex = PollingConnectionMonitor::abortOperation(spop);
                logDroppedPing(name, abort_ex);
                return;
            }
            log(LoggerLevel::DEBUG, "%y: starting connect ping to %y; poll state: %y", name,
                http_mask_url(conn.getSafeUrl()), spop.getState());
        } catch (hash<ExceptionInfo> ex) {
            # a start that ran past the ping timeout is a ping that timed out, whatever the exception that ended it
            if (scope && scope.isExpired()) {
                ex = <ExceptionInfo>{
                    "err": "PING-START-TIMEOUT",
                    "desc": sprintf("the start of the ping did not return within the ping timeout of %y: %s: %s",
                        start_timeout, ex.err, ex.desc),
                    "arg": ex.arg,
                };
            }
            on_exit flushDeferredLogs();
            m_pin.lock();
            on_exit m_pin.unlock();
            if (ping_tasks{task_id}) {
                ping_tasks{task_id}.phase = "dispatch";
                remove ping_tasks{task_id}.scope;
            }
            if (!cache{name} || cache{name}.ping_gen != gen || !cache{name}.ping_active) {
                settled = True;
                return;  # stale or superseded
            }
            cache{name}.ping_active = False;
            # issue #7236: a ping that could not be started is a check that failed, as in the continuePoll() error
            # path below, so the connection does not read as never checked
            cache{name}.conn.last_check = now_us();
            deferLog(LoggerLevel::ERROR, sprintf("%y: error handling ping start: %s", name,
                http_get_masked_exception_string(ex)));
            failedToStartPing(name, ex);
            if (active) {
                scheduleNextPing(name, ping_repeat);
            }
            settled = True;
            return;
        }

        *hash<SocketPollInfo> poll_info;
        try {
            poll_info = spop.continuePoll();
        } catch (hash<ExceptionInfo> ex) {
            # set if the monitor cancelled the ping during the step: its operation is aborted after the lock is
            # released (this handler is registered first, so it runs last)
            bool dropped = False;
            on_exit if (dropped) {
                *hash<ExceptionInfo> abort_ex = PollingConnectionMonitor::abortOperation(spop);
                logDroppedPing(name, abort_ex);
            }
            on_exit flushDeferredLogs();
            m_pin.lock();
            on_exit m_pin.unlock();
            if (!cache{name} || cache{name}.ping_gen != gen || !cache{name}.ping_active) {
                dropped = True;
                settled = True;
                return;  # stale or superseded
            }
            cache{name}.ping_active = False;
            cache{name}.conn.last_check = now_us();
            cache{name}.spop = spop;
            # the deadline of the operation can pass before this first step, when this thread does not run for its
            # duration: a timeout, as when the controller's steps raise it (handlePingResult(), qore#6973)
            if (ex.err == "SOCKET-TIMEOUT") {
                handlePingTimeout(name, now_us() - cache{name}.start);
            } else {
                handlePingFailed(name, now_us() - cache{name}.start, ex);
            }
            if (active) {
                scheduleNextPing(name, ping_repeat);
            }
            settled = True;
            return;
        }

        # Step 2: re-acquire lock to finalise submission
        # set if the monitor cancelled the ping during its first step: its operation, which is not given to the
        # controller, is aborted after the lock is released (this handler is registered first, so it runs last)
        bool dropped = False;
        on_exit if (dropped) {
            *hash<ExceptionInfo> abort_ex = PollingConnectionMonitor::abortOperation(spop);
            logDroppedPing(name, abort_ex);
        }
        on_exit flushDeferredLogs();
        m_pin.lock();
        on_exit m_pin.unlock();
        if (!cache{name} || !active || cache{name}.ping_gen != gen || !cache{name}.ping_active) {
            # Stale: the connection was removed, replaced or added again, or the monitor was
            # stopped, while we were outside the lock.  An entry that replaces this ping's
            # entry, or that is added after it was removed, never has this ping's gen (the
            # generations are unique in the monitor: qore#8920); a stop clears ping_active,
            # and a start after it schedules a ping of a new gen.
            dropped = True;
            settled = True;
            return;
        }

        cache{name}.spop = spop;
        # cache{name}.start was already set before the first lock release

        if (!poll_info) {
            # Completed immediately (e.g. RestClientIoPingPollOperation: result already ready)
            cache{name}.ping_active = False;
            cache{name}.conn.last_check = cache{name}.start;
            if (spop.goalReached()) {
                handlePingSuccess(name, now_us() - cache{name}.start, cache{name}.conn.up);
            } else {
                hash<ExceptionInfo> ex = <ExceptionInfo>{
                    "err": "PING-FAILED",
                    "desc": sprintf("ping operation ended in state %y without reaching goal",
                        spop.getState()),
                };
                handlePingFailed(name, now_us() - cache{name}.start, ex);
            }
            if (active) {
                scheduleNextPing(name, ping_repeat);
            }
            settled = True;
            return;
        }

        # Submit to controller — do NOT pass poll_info; the controller must call
        # continuePoll() itself on the first cycle to register the socket in EventLoop.
        # Passing poll_info would cause the controller to skip the first continuePoll
        # (it assumes the socket is already registered when poll_info is set).
        #
        # Design note: submit() is safe to call while holding `m` — it never invokes
        # callbacks inline (stores in cache, notifies I/O thread). Lock ordering is
        # PCM.m -> controller.m (never reverse), so no deadlock is possible.
        # ping_active is already True (set before the first lock release).
        int submit_gen = cur_gen = cache{name}.ping_gen = nextGen();
        string conn_name = name;
        auto wrapped_spop = new DelegatingPollOperation(spop,
            sub (hash<SocketPollResultInfo> result) {
                try {
                    handlePingResult(conn_name, submit_gen, result);
                } catch (hash<ExceptionInfo> ex) {
                    # the result of a ping that the destruction of the monitor cancelled
                    if (!PollingConnectionMonitor::endedWithMonitor(work, ex)) {
                        rethrow;
                    }
                }
            });
        controller.submit(<SocketPollOperationInfo>{
            "sock": poll_info.socket,
            "spop": wrapped_spop,
            "to": ping_timeout,
            "owner": getPingOwner(name),
        });
        # the outcome of the ping is handled by handlePingResult()
        settled = True;
    }

    #! Connection names are unique within a monitor, while the async I/O controller is shared across monitors
    private:internal string getPingOwner(string name) {
        return sprintf("pcm:%s:%s", get_object_unique_hash(self), name);
    }

    #! Thread-local key under which ping-handler log messages are queued while <tt>m</tt> is held
    const DeferredLogKey = "Qore::ConnectionProvider::PollingConnectionMonitor::deferred-logs";

    #! Queues a log message to be emitted after the monitor lock <tt>m</tt> is released
    /** The ping handlers run while <tt>m</tt> is held; emitting a log inline routes through
        the Logger (and any global log-limiter), which would serialise the monitor
        lock behind logging and, under load, stall every concurrent ping callback.
        Queued messages are emitted by flushDeferredLogs() after <tt>m</tt> is unlocked. */
    private deferLog(auto level, string msg) {
        *list<auto> q = get_thread_data(DeferredLogKey);
        q += {"level": level, "msg": msg};
        save_thread_data(DeferredLogKey, q);
    }

    #! Emits and clears any messages queued by deferLog() on the current thread
    /** Must be called only after the monitor lock <tt>m</tt> has been released. */
    private flushDeferredLogs() {
        *list<auto> q = get_thread_data(DeferredLogKey);
        if (!q) {
            return;
        }
        delete_thread_data(DeferredLogKey);
        foreach hash<auto> e in (q) {
            log(e.level, "%s", e.msg);
        }
    }

    #! Handles the result of a ping operation from the async I/O controller
    /** Runs in the controller's I/O thread.

        Design note: this callback acquires <tt>m</tt> while running on the I/O thread.
        Contention is bounded by ping_repeat intervals and the critical section is
        short. Lock ordering is PCM.m -> controller.m (controller callbacks are
        delivered without holding the controller lock), so no deadlock is possible.
        Log messages produced by the ping handlers are queued via deferLog() and
        emitted by flushDeferredLogs() only after <tt>m</tt> is released, so logging
        contention can never serialise the monitor lock.
    */
    private handlePingResult(string name, int gen, hash<SocketPollResultInfo> result) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        on_exit flushDeferredLogs();
        # set once the result has been handled
        bool settled;
        # an exception before then, such as a cancellation of the worker thread at the wait for m, would leave the
        # ping active and the connection without pings (qore#8892): the ping ends without a result and the next one
        # is scheduled (this handler runs after m has been released)
        on_error if (!settled) {
            defer_thread_cancel(\abandonPing(), name, gen, False, NOTHING, $1);
        }
        m_pin.lock();
        on_exit m_pin.unlock();
        if (!cache{name} || cache{name}.ping_gen != gen) {
            settled = True;
            return;  # connection removed or replaced; stale result
        }

        date delta = now_us() - cache{name}.start;
        cache{name}.ping_active = False;
        cache{name}.conn.last_check = cache{name}.start;

        if (result.canceled) {
            releasePollOperation(name);
            cache{name}.start = now_us();
            settled = True;
            return;
        }

        # Ensure spop is set for handler methods that access cache{name}.spop.getState()
        if (!cache{name}.spop) {
            cache{name}.spop = result.spop;
        }

        if (result.ex) {
            if (result.ex.err == "SOCKET-TIMEOUT") {
                # Delegate to virtual handlePingTimeout() so subclasses can observe timeouts
                handlePingTimeout(name, delta);
            } else {
                # handlePingFailed cleans up spop and sets start
                handlePingFailed(name, delta, result.ex);
            }
        } else if (result.spop.goalReached()) {
            # handlePingSuccess cleans up spop and sets start
            handlePingSuccess(name, delta, cache{name}.conn.up);
        } else {
            # poll operation ended without reaching goal and without exception
            hash<ExceptionInfo> ex = <ExceptionInfo>{
                "err": "PING-FAILED",
                "desc": sprintf("ping operation ended in state %y without reaching goal",
                    result.spop.getState()),
            };
            # handlePingFailed cleans up spop and sets start
            handlePingFailed(name, delta, ex);
        }

        # Schedule next ping if still active
        if (active && cache{name}) {
            scheduleNextPing(name, ping_repeat);
        }
        settled = True;
    }

    #! Returns a new generation for a ping or a connection entry; called with the lock held
    /** The generations are unique in the monitor, not only in the entry of a connection: an entry that replaces
        another one, or that is added after an entry of the same name was removed, never has the generation of a
        ping of the earlier entry, whose late outcome is then always stale (qore#8920)
    */
    private:internal int nextGen() {
        return ++ping_gen_seq;
    }

    #! Marks the start of a ping task as ended: called without the lock held, after its scope has been released
    /** @param task_id the ID of the task
        @param name the connection name
        @param gen the generation of the ping

        @return @ref True if the ping is still current: monitoring is active and the monitor has not cancelled the
        ping (by a stop, or by removing or replacing the connection)
    */
    private:internal bool startEnded(string task_id, string name, int gen) {
        AutoLock al(m);
        if (ping_tasks{task_id}) {
            ping_tasks{task_id}.phase = "dispatch";
            remove ping_tasks{task_id}.scope;
        }
        return cache{name} && active && cache{name}.ping_gen == gen && cache{name}.ping_active;
    }

    #! Ends a ping that an exception ended before its outcome was handled; called with the cancellation of the thread deferred, without the lock held
    /** An exception raised between the start of a ping and the handling of its outcome, such as a cancellation of the
        thread that runs it (@ref Qore::cancel_thread() "cancel_thread()" or an interrupt of its program) at one of
        its cancellation points, would otherwise leave the ping active, and the monitor would never ping the
        connection again (qore#8892).  If the ping is still current, it ends without a result and the next ping is
        scheduled.

        @param name the connection name
        @param gen the generation under which the ping is current
        @param aborted if the ping had an operation that was not given to the controller, which the caller aborted
        @param abort_ex the error of this abort, if any
        @param ex the exception that ended the ping
    */
    private:internal abandonPing(string name, int gen, bool aborted, *hash<ExceptionInfo> abort_ex,
            hash<ExceptionInfo> ex) {
        {
            AutoLock al(m);
            if (cache{name} && cache{name}.ping_gen == gen) {
                cache{name}.ping_active = False;
                releasePollOperation(name);
                deferLog(LoggerLevel::INFO, sprintf("%y: the ping ended without a result: %s", name,
                    log_get_masked_exception_summary(ex)));
                if (active) {
                    scheduleNextPing(name, ping_repeat);
                }
            }
        }
        if (aborted) {
            logDroppedPing(name, abort_ex);
        }
        # emitted here, as the handlers of the caller that flush its messages have run
        flushDeferredLogs();
    }

    #! Schedules the next ping of a connection whose ping was refused as its sandbox has too many waiting tasks
    /** Called by the timer of the ping, without the lock held

        @param name the connection name
        @param gen the generation of the refused ping
        @param ex the refusal
    */
    private:internal postponePing(string name, int gen, hash<ExceptionInfo> ex) {
        # Pin @c m across this method: see @ref pcm_lock_pin
        Mutex m_pin = m;
        # also in a cancelled thread, which gets no lock: the connection would never be polled again
        defer_thread_cancel(sub () {
            AutoLock al(m_pin);
            if (cache{name} && active && cache{name}.ping_gen == gen && !cache{name}.ping_active) {
                deferLog(LoggerLevel::WARN, sprintf("%y: the ping is postponed: %s", name,
                    log_get_masked_exception_summary(ex)));
                # the timer that fired
                delete cache{name}.timer_id;
                scheduleNextPing(name, ping_repeat);
            }
        });
        flushDeferredLogs();
    }

    #! Logs that the operation of a ping was aborted, which was never given to the async I/O controller; called without the lock held
    /** The caller aborts the operation first, with abortOperation(): nothing else aborts it, and a thread that does not
        wait for the task can destroy the monitor at any time, after which every call of a method of the object is
        refused.

        @param name the connection name
        @param ex the error of the abort, if any
    */
    private:internal logDroppedPing(string name, *hash<ExceptionInfo> ex) {
        log(LoggerLevel::DEBUG, "%y: the ping was cancelled while it started; its operation was aborted", name);
        if (ex) {
            log(LoggerLevel::INFO, "%y: error aborting the operation of a cancelled ping: %s", name,
                http_get_masked_exception_string(ex));
        }
    }

    #! Returns @ref True if the exception ended the work of a ping because its monitor was destroyed meanwhile
    /** Messages that the ping queued with deferLog() and that were not logged are lost then: the async I/O controller
        clears the thread data after each task and callback, so no other monitor logs them.

        @param work the ping work of the monitor
        @param ex the exception
    */
    private:internal static bool endedWithMonitor(Priv::PingWork work, hash<ExceptionInfo> ex) {
        return ex.err == "OBJECT-ALREADY-DELETED" && work.isClosed();
    }

    #! Aborts an operation that was not given to the async I/O controller; returns the error of the abort, if any
    private:internal static *hash<ExceptionInfo> abortOperation(AbstractPollOperation spop) {
        try {
            spop.abort();
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
    }

    #! Starts the ping of a connection: returns the poll operation that connects to it
    /** Called for each ping, in the thread that submits it, without the monitor's lock held, with the bound of the
        start; the default implementation calls startPollConnect(string, AbstractConnection), which subclasses
        written before this variant override.

        @anchor pcm_start_contract
        <b>The start of a ping</b>

        The start of a ping is the work that the monitor does before the I/O of the ping, which the async I/O
        controller runs with the ping timeout of the monitor: it runs this method in a task of the controller's
        thread pool, in a @ref Qore::Thread::CancellationScope "CancellationScope" of its own (\c info.scope):
        - the scope is requested when \c info.deadline passes (the start of the ping plus the ping timeout of the
          monitor, \c info.timeout), and when the monitor cancels the ping: when it is stopped (stop(),
          stopClear() and their variants with a timeout) or the connection is removed (removeConnection()) or
          replaced (addOrUpdate()); every cancellation point of the thread then raises \c THREAD-CANCELLED, which
          ends the start; with a ping timeout of 0 or less, which disables the timeout of the ping, the scope has
          no deadline (\c info.deadline is @ref nothing) and is requested only by the monitor
        - the scope is released when this method returns, however it returns

        The start and the I/O of a ping are each bounded by the ping timeout, so a ping ends at most about twice
        the ping timeout after it started.

        An override must therefore:
        - do its blocking work with cancellation points (as the waits of %Qore's thread primitives, sockets and
          sleeps all are; see @ref Qore::cancel_thread() "cancel_thread()"), and give a time limit of its own to
          I/O that it does not wait for in %Qore code (such as a connect timeout no later than \c info.deadline),
          so that it returns soon after the scope is requested
        - not catch the \c THREAD-CANCELLED exception of the scope
          (@ref Qore::Thread::CancellationScope::isOwn() "CancellationScope::isOwn()") to continue, nor release
          the scope: either would leave the start without a bound, which @ref stop(timeout) "stop(timeout)" then
          reports as a task still running in the \c "start" phase
        - not start threads whose work it waits for, as the scope does not cover them

        A start that ends with an exception is handled as a ping that could not be started (see
        failedToStartPing()), unless the monitor cancelled it, which ends the ping without a result; a start that
        ran past its deadline is handled so with a \c PING-START-TIMEOUT exception, whatever exception ended it.  A
        start that returns an operation after the monitor cancelled the ping (or after monitoring stopped) ends the
        ping without a result too: the monitor runs none of the operation's I/O and calls its
        @ref Qore::AbstractPollOperation::abort() "abort()".  A ping that the monitor cancels after its start
        returned, while the monitor runs the first step of its I/O (\c continuePoll()) and before it gives the
        operation to the async I/O controller, is aborted so after that step.  A cancellation of the thread that runs
        the ping (@ref Qore::cancel_thread() "cancel_thread()", or an interrupt of its program), or another exception
        that ends the ping before its outcome is handled, ends the ping without a result: its operation is aborted if
        it was not given to the async I/O controller, and the next ping of the connection is scheduled.

        @param name the name of the connection in the monitor
        @param conn the connection to ping
        @param info the bound of the start

        @return the poll operation of the ping

        @since ConnectionProvider 3.1
    */
    private AbstractPollOperation startPollConnect(string name, AbstractConnection conn,
            hash<PollingConnectionMonitorPingStartInfo> info) {
        return startPollConnect(name, conn);
    }

    #! Starts the ping of a connection: returns the poll operation that connects to it
    /** Called by the default implementation of
        startPollConnect(string, AbstractConnection, hash<PollingConnectionMonitorPingStartInfo>), in the thread that
        submits the ping, without the monitor's lock held, and in the cancellation scope of the start (see
        @ref pcm_start_contract); the default implementation calls
        @ref AbstractConnection::startPollConnect() "startPollConnect()" on the connection.

        A subclass can override this method to decide how the connection is opened, for example to open it in the
        context of the code that owns the connection; the operation is created in that context, and the monitor
        handles its result as for any other ping.  An exception thrown here is handled as a ping that could not
        be started (see failedToStartPing()).  An override that needs the deadline of the start overrides
        startPollConnect(string, AbstractConnection, hash<PollingConnectionMonitorPingStartInfo>) instead.

        @param name the name of the connection in the monitor
        @param conn the connection to ping

        @return the poll operation of the ping

        @since ConnectionProvider 3.1
    */
    private AbstractPollOperation startPollConnect(string name, AbstractConnection conn) {
        # the connection can be of a class of a sandboxed Program, or one that a sandbox governed the creation of: it
        # gets the logger of the monitor only in a RestrictedLogger (qore#9606)
        return conn.startPollConnect(Logger::LoggerWrapper::getLoggerForObject(getLogger(), conn));
    }

    #! Could not start ping; called with the connection's \c last_check set to the time of the failure
    private failedToStartPing(string name, hash<ExceptionInfo> ex) {
        # error already logged
        try {
            cache{name}.conn.handlePingFailed(0s, ex);
        } catch (hash<ExceptionInfo> pex) {
            if (pex.err == "PERMISSION-DENIED") {
                deferLog(LoggerLevel::WARN, sprintf("%y: skipping connection state update on start failure: %s",
                    name, log_get_masked_exception_summary(pex)));
            } else {
                rethrow;
            }
        }
    }

    #! Handles a successful ping
    private handlePingSuccess(string name, date delta, *bool oldok) {
        deferLog(LoggerLevel::INFO, sprintf("%y (poll state %y was up: %y): successful ping (duration: %y)",
            name, cache{name}.spop.getState(), oldok ?? False, delta));
        on_exit {
            releasePollOperation(name);
            cache{name}.start = now_us();
        }
        try {
            cache{name}.conn.handlePingSuccess(delta);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "PERMISSION-DENIED") {
                deferLog(LoggerLevel::WARN, sprintf("%y: skipping connection state update: %s",
                    name, log_get_masked_exception_summary(ex)));
            } else {
                rethrow;
            }
        }
    }

    #! Handles a failed ping
    private handlePingFailed(string name, date delta, hash<ExceptionInfo> ex) {
        AbstractConnection c = cache{name}.conn;
        deferLog(LoggerLevel::ERROR, sprintf("%y (poll state %y was up: %y): error in ping (duration: %y): %s",
            name, cache{name}.spop.getState(), c.up, delta, http_get_masked_exception_string(ex)));
        on_exit {
            releasePollOperation(name);
            cache{name}.start = now_us();
        }
        try {
            c.handlePingFailed(delta, ex);
        } catch (hash<ExceptionInfo> pex) {
            if (pex.err == "PERMISSION-DENIED") {
                deferLog(LoggerLevel::WARN, sprintf("%y: skipping connection state update: %s",
                    name, log_get_masked_exception_summary(pex)));
            } else {
                rethrow;
            }
        }
    }

    #! Handles a poll timeout
    private handlePingTimeout(string name, date delta) {
        if (cache{name}.spop) {
            handlePingTimeoutIntern(name, delta);
        }
        releasePollOperation(name);
        cache{name}.start = now_us();
    }

    #! Drops this monitor's reference to the ping poll operation for the given connection
    /** The poll operation is submitted to the async I/O controller wrapped in a
        @ref Qore::DelegatingPollOperation "DelegatingPollOperation", and the controller keeps its own
        reference to the wrapper (and through it to this operation) until it has finished with the
        submission.  \c delete would run the operation's destructor immediately, while the controller
        can still dispatch to it: a \c cancelByOwner() racing the completion then delegates
        @ref Qore::AbstractPollOperation::abort() "abort()" into a destroyed object, which surfaces as
        \c OBJECT-ALREADY-DELETED from the controller's worker loop and leaves the abort unperformed.

        Dropping the reference instead lets the object be destroyed once the controller has released
        the wrapper, which is the same rule the REST ping operation follows for its own OAuth2
        sub-operation.
    */
    private releasePollOperation(string name) {
        remove cache{name}.spop;
    }

    #! Handles a ping timeout
    private handlePingTimeoutIntern(string name, date delta) {
        AbstractConnection c = cache{name}.conn;
        string err = sprintf("(poll state %s): %s connection ping timed out after: %y",
            cache{name}.spop.getState(), c.getType(), delta);
        try {
            c.handlePingFailed(delta, err);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "PERMISSION-DENIED") {
                deferLog(LoggerLevel::WARN, sprintf("%y: skipping connection state update on timeout: %s",
                    name, log_get_masked_exception_summary(ex)));
            } else {
                rethrow;
            }
        }
        deferLog(LoggerLevel::ERROR, sprintf("%y %s; restarting poll", name, err));
    }
}
}

# private symbols
namespace Priv {
hashdecl PollInfo {
    # poll start timestamp
    date start;

    # connection
    AbstractConnection conn;

    # poll operation (set while in-flight)
    *AbstractPollOperation spop;

    # whether a ping is in progress: from its start until its outcome is handled
    bool ping_active = False;

    # the current generation of the entry (of its ping, if any), unique in the monitor, for invalidating stale
    # async results
    int ping_gen = 0;

    # active repeat timer ID
    *int timer_id;

    # other data stored alongside the connection
    *hash<auto> other;
}

# the pings of a monitor that wait for their timer or for a thread of the task pool, and its running ping tasks: whether
# a ping runs or is taken back is decided in one step, so it is counted down exactly once; no other lock is taken here,
# and a call is no cancellation point, so the count is also right on a cancelled thread
class PingWork {
    private {
        # the ping tasks that started and have not ended
        Counter running();
        # the generations of the pings that no task has started
        hash<string, bool> waiting();
        # set when the monitor is being destroyed
        bool closed = False;
    }

    # adds a ping whose timer is about to be set
    synchronized add(int gen) {
        waiting{gen} = True;
    }

    # called when the task of a ping starts; returns False if the ping was taken back: the task then does nothing
    synchronized bool begin(int gen) {
        if (!(remove waiting{gen})) {
            return False;
        }
        running.inc();
        return True;
    }

    # called when a task that began ends
    end() {
        running.dec();
    }

    synchronized bool isWaiting(int gen) {
        return waiting{gen} ?? False;
    }

    synchronized takeBack(int gen) {
        remove waiting{gen};
    }

    synchronized close() {
        closed = True;
    }

    synchronized bool isClosed() {
        return closed;
    }

    # waits for the running tasks; without a time limit if none is given; a limit must be positive
    waitEnd(*int timeout_ms) {
        if (exists timeout_ms) {
            running.waitForZero(timeout_ms);
        } else {
            running.waitForZero();
        }
    }

    int getRunning() {
        return running.getCount();
    }
}

# a ping task that is running
hashdecl PingTaskInfo {
    # the connection name
    string name;

    # "start" while in startPollConnect(), then "dispatch"
    string phase = "start";

    # when the task started
    date started;

    # the cancellation scope of the ping start, while it can be requested
    *CancellationScope scope;
}
}
