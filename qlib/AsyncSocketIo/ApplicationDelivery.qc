# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file ApplicationDelivery.qc Threads that deliver events to the code of one application

/*  ApplicationDelivery.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! True on a thread of an application while it runs a delivery
thread_local *bool _application_delivery;

public namespace AsyncSocketIo {
#! Delivers the events of an event source to the code of its application, on threads that only that application uses
/** Code of an application that is called for an event (a callback or an observer) can take any time.  If it ran on
    the threads that serve the whole process, such as those of
    @ref AsyncSocketIo::AsyncSocketIoController::submitTask() "AsyncSocketIoController::submitTask()", the callbacks
    of one application could take all of them.  Therefore an event source makes an object of this class when it is
    created, and gives each delivery to it.

    All objects of one application share one thread pool.  The application is found when the object is created:
    - code that a sandbox with an isolation domain governs: the domain
      (see @ref Qore::SandboxManager::getCallerIsolationDomain() "SandboxManager::getCallerIsolationDomain()")
    - code that the sandboxes of more than one domain govern together: one pool for all such code
    - other sandboxed code: one pool for all sandboxes without a domain; give an application a domain for a pool of
      its own
    - other code: its %Program (see @ref Qore::SandboxManager::getCallerProgramId()
      "SandboxManager::getCallerProgramId()"), or one pool for all code whose %Program is not known

    A pool has at most @ref MaxThreads threads, and at most @ref MaxSandboxedThreads for sandboxed code; there is no
    limit for all applications together.  Deliveries above the limit wait and are started in the order in which they
    were submitted.  A thread without work ends after @ref IdleTime.  The pool is made with the first delivery, and
    is kept as long as the application has an object of this class or a delivery that has not ended: an application
    that deletes its event sources and makes new ones while its callbacks run gets no further threads.  The threads of
    a pool that is not used any more are ended without a wait of the code that deletes the last object: they can still
    release data of the last deliveries.  Until they have ended, the application can have a second pool, but no third.

    A delivery runs in the context of the code that submitted it, with its sandbox and its restrictions; the threads
    do not count against the thread limit of the sandbox.

    @since %AsyncSocketIo 3.10
*/
public class ApplicationDelivery {
    public {
        #! The maximum number of threads for the deliveries of an application that is not sandboxed
        const MaxThreads = 64;

        #! The maximum number of threads for the deliveries of a sandboxed application
        const MaxSandboxedThreads = 16;

        #! The time after which a thread without work ends
        const IdleTime = 5s;

        #! The time after which a delivery of several events gives its thread to a delivery that waits
        /** @see isTurnOver()
        */
        const MaxTurnTime = 100ms;
    }

    private:internal {
        #! The pool of the application
        Priv::DeliveryPool pool;
    }

    #! Creates the object for the application of the calling code
    constructor() {
        pool = Priv::DeliveryPools::open();
    }

    #! An object cannot be copied
    /** @throw COPY-ERROR always
    */
    copy() {
        # the pool counts its objects: the copy is none
        remove pool;
        throw "COPY-ERROR", "ApplicationDelivery objects cannot be copied";
    }

    #! Releases the pool of the application; does not wait for deliveries
    destructor() {
        if (pool) {
            Priv::DeliveryPools::close(pool);
        }
    }

    #! Runs a delivery on a thread of the application
    /** The delivery waits if all threads of the application are in use.

        @param task the code to run; it must be the code of a module
        @param dropped called instead of \a task if the delivery cannot begin, as the application is gone; it runs
        without the context of the application, so it must be the code of a module; not called for a delivery that was
        taken back with @ref DeliveryTicket::cancel()

        @return a ticket to take the delivery back as long as it waits

        @throw SANDBOX-ISOLATION-ERROR the sandboxes of different isolation domains govern the calling code together;
        such code cannot start threads
        @throw PERMISSION-DENIED \a task or \a dropped is the code of an application that may not control threads
    */
    DeliveryTicket submit(code<nothing()> task, code<nothing()> dropped) {
        check_thread_callable(task, "ApplicationDelivery::submit()");
        check_thread_callable(dropped, "ApplicationDelivery::submit()");
        # raises the exception if the calling code belongs to no single domain
        SandboxManager::getCallerIsolationDomain();
        DeliveryTicket ticket(pool);
        # at the end of the process, the cleanup of the modules waits for a delivery that its work submits
        Priv::DeliveryPools::submit(pool, ticket, get_call_context(), AsyncIoController::wrapModuleCleanupWork(task),
            dropped);
        return ticket;
    }

    #! Runs a delivery on a thread of the application without the context of the calling code
    /** For work of a module that must be done after the time limit of the application's call is over: the limits, the
        sandbox and the restrictions of the calling code don't apply to it.  Code of the application that the delivery
        calls, and the methods of its objects, run in its own sandbox with new limits, as in any call from trusted
        code.  A static method, as a method of an object that sandboxed code created is governed by that sandbox.

        @param delivery the object of the application
        @param task the code to run; it must be the code of a module
        @param dropped see @ref submit()

        @return a ticket to take the delivery back as long as it waits

        @throw PERMISSION-DENIED the calling code is sandboxed; a module calls this from a trusted build (see
        @ref Qore::SandboxManager::createTrustedBuildCall() "SandboxManager::createTrustedBuildCall()")

        @note only a sandbox is a security boundary here: code that only parse options restrict is not refused

        @since AsyncSocketIo 3.11
    */
    static DeliveryTicket submitDetached(ApplicationDelivery delivery, code<nothing()> task,
            code<nothing()> dropped) {
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "sandboxed code cannot run a delivery without its sandbox";
        }
        DeliveryTicket ticket(delivery.pool);
        Priv::DeliveryPools::submit(delivery.pool, ticket, NOTHING, AsyncIoController::wrapModuleCleanupWork(task),
            dropped);
        return ticket;
    }

    #! Returns @ref True if the calling thread runs a delivery, of whatever application
    /** Other deliveries can need such a thread, so code that would wait for another delivery or for the end of a
        callback asks this first
    */
    static bool onDeliveryThread() {
        return _application_delivery ?? False;
    }

%ifdef QoreDebug
    #! Runs code with the lock that all deliveries of the process share held (DEBUG builds only)
    /** For tests that create a child process at that moment

        @throw PERMISSION-DENIED the caller is code that a sandbox governs
    */
    static dbgWithLock(code<nothing()> c) [dom=PROCESS_CONTROL] {
        if (SandboxManager::isSandboxed()) {
            throw "PERMISSION-DENIED", "sandboxed code cannot use the test hooks of the deliveries";
        }
        Priv::DeliveryPools::dbgWithLock(c);
    }
%endif

    #! Returns @ref True if a delivery that began at the given time should give its thread to another one
    /** This is the case if @ref MaxTurnTime has passed and a delivery of the application waits.  A delivery of
        several events calls it after each event; if it returns @ref True, the delivery submits the rest as a new
        delivery, which goes to the end of the queue, and returns.

        @param start_us the start of the delivery from @ref Qore::clock_getmicros_monotonic()
        "clock_getmicros_monotonic()"
    */
    bool isTurnOver(int start_us) {
        return pool.waiting > 0 && clock_getmicros_monotonic() - start_us >= MaxTurnTime.durationMicroseconds();
    }
}

#! A delivery of @ref ApplicationDelivery
/** @since %AsyncSocketIo 3.10
*/
public class DeliveryTicket {
    private:internal {
        Priv::DeliveryPool pool;
        #! How often the delivery was asked for; the first caller has it
        /** Not protected by a lock, which a thread that a child process created with fork() doesn't have could hold
        */
        int claims = 0;
        #! The process that the delivery belongs to
        int generation = get_fork_generation();
    }

    #! Creates the ticket of a delivery to the given pool
    constructor(Priv::DeliveryPool pool) {
        self.pool = pool;
    }

    #! An object cannot be copied
    /** @throw COPY-ERROR always
    */
    copy() {
        throw "COPY-ERROR", "DeliveryTicket objects cannot be copied";
    }

    #! Takes the delivery back if it has not begun
    /** The pool calls it too when the delivery begins, so that only one of them has it

        @return @ref True if it was taken back: its code is not called; @ref False if it has begun or was taken back
        before
    */
    bool cancel() {
        # one operation: only one thread gets 0
        bool rv = !claims++;
        # a child process does not count the deliveries of its parent
        if (rv && generation == get_fork_generation()) {
            # also in a cancelled thread, which gets no lock
            defer_thread_cancel(sub () { Priv::DeliveryPools::notWaiting(pool); });
        }
        return rv;
    }
}
}

# private namespace; not exported
namespace Priv {
#! The thread pool of one application; see AsyncSocketIo::ApplicationDelivery
/** The members are changed only by @ref DeliveryPools, with its lock held
*/
class DeliveryPool {
    public {
        #! The key of the application
        string key;
        #! The maximum number of threads
        int max;
        #! Made with the first delivery
        *ThreadPool threads;
        #! True while a thread ends the threads that the application needed no more; there is one such thread at most
        bool ending = False;
        #! The number of AsyncSocketIo::ApplicationDelivery objects
        int clients = 0;
        #! The number of deliveries that have not ended
        int tasks = 0;
        #! The number of deliveries that have not begun
        int waiting = 0;
        #! The process that the threads and the deliveries belong to
        int generation = get_fork_generation();
    }

    constructor(string key, int max) {
        self.key = key;
        self.max = max;
    }

    #! Forgets the threads and the deliveries of the parent process in a child process created with fork()
    checkProcess() {
        if (generation != get_fork_generation()) {
            remove threads;
            ending = False;
            tasks = waiting = 0;
            # last: an exception before leaves the rest to the next call
            generation = get_fork_generation();
        }
    }
}

#! The thread pools of all applications
/** Every change is made by trusted code of the module through @ref trusted_call, outside of the sandbox of the
    application that calls: the threads don't count against its thread limit, and the pool doesn't end with it.  Every
    change defers the cancellation of the thread (see @ref Qore::defer_thread_cancel() "defer_thread_cancel()"), which
    includes an interruption of the application and its time limit: none of them can end a change halfway
*/
class DeliveryPools {
    private:internal {
        #! The lock of each process by its fork generation: the first one in the list; see @ref getLock()
        static hash<string, list<Mutex>> locks;
        #! The pools by the key of the application
        static hash<string, DeliveryPool> pools;
        #! The process whose cleanup of the modules has begun at its end
        /** A child process that is created meanwhile goes on: it has a generation of its own
        */
        static *int stopping;
        #! The threads that run @ref endThreads()
        static Counter enders();
        #! The process that the threads in @ref enders belong to
        static int enders_generation = get_fork_generation();
        #! Calls a method of this class outside of the caller's sandbox
        static *code trusted_call = DeliveryPools::initTrustedCall();
        #! The threads without work that a pool keeps for @ref AsyncSocketIo::ApplicationDelivery::IdleTime
        const MaxIdleThreads = 8;
        #! How long stop() goes on with the threads of deliveries that follow each other
        const MaxStopTime = 5s;
    }

    #! Returns the pool of the application of the calling code, and counts a client
    static DeliveryPool open() {
        string key;
        int max = AsyncSocketIo::ApplicationDelivery::MaxSandboxedThreads;
        try {
            *string domain = SandboxManager::getCallerIsolationDomain();
            if (domain.val()) {
                key = "domain:" + domain;
            } else if (SandboxManager::isSandboxed()) {
                key = "sandbox";
            } else {
                *int id = SandboxManager::getCallerProgramId();
                key = exists id ? "program:" + id : "host";
                max = AsyncSocketIo::ApplicationDelivery::MaxThreads;
            }
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-ISOLATION-ERROR") {
                rethrow;
            }
            # the code belongs to no single domain
            key = "mixed";
        }
        return DeliveryPools::callTrusted("open", key, max);
    }

    #! Counts a client less
    static close(DeliveryPool pool) {
        DeliveryPools::callTrusted("close", pool);
    }

    #! Counts a waiting delivery less that begins or was taken back
    static notWaiting(DeliveryPool pool) {
        DeliveryPools::callTrusted("not-waiting", pool);
    }

    #! Gives a delivery to the pool
    static submit(DeliveryPool pool, AsyncSocketIo::DeliveryTicket ticket, *CallContext ctx, code<nothing()> task,
            code<nothing()> dropped) {
        # without the capability, the thread pool gives the delivery the context of this thread
        DeliveryPools::callTrusted("submit", pool, ticket, trusted_call ? ctx : NOTHING, task, dropped);
    }

    #! Ends all threads when the cleanup of the modules begins at the end of the process; waits for the deliveries
    /** A delivery that ends can submit the next one, which gets new threads: they are ended too, but not after
        MaxStopTime, as a source of events may never stop.  A delivery that has begun before is waited for without a
        limit.  A later one can raise PROGRAM-ERROR when the Programs of the modules are closed, as other work of the
        process does.

        The data of the modules is destroyed afterwards, and a destructor can still use a client: its deliveries get
        new threads, too.

        Called from the module's \c del closure during \c qore_cleanup(), which defers any pending cancellation of the
        main thread while process-end teardown runs (qore#10197).
    */
    static stop() {
        int end_us = clock_getmicros_monotonic() + MaxStopTime.durationMicroseconds();
        do {
            list<ThreadPool> l = DeliveryPools::takeThreads();
            if (!l) {
                break;
            }
            map $1.stopWait(), l;
        } while (clock_getmicros_monotonic() < end_us);
        # no new one is started any more; they use the data of the module
        DeliveryPools::getEnders().waitForZero();
    }

    #! Returns the lock of this process
    /** A thread of the parent process can hold its lock when a child is created with fork(), and that thread does not
        exist in the child: nothing would release the lock there.  The child therefore gets one of its own when it needs
        it first.  Threads that need it first at the same time agree on one without a lock: each adds one with a single
        operation, and all take the first.

        What the holder was changing is complete enough for the child: each change of a count or of the registry is a
        single operation, and the counts of the deliveries begin at 0 again (see @ref DeliveryPool::checkProcess()).  A
        client that this thread was opening or closing can still be counted; its pool then stays in the registry,
        without threads.
    */
    private:internal static Mutex getLock() {
        string key = get_fork_generation().toString();
        if (!locks{key}) {
            locks{key} += (new Mutex(),);
        }
        return locks{key}[0];
    }

%ifdef QoreDebug
    #! Runs code with the lock of the deliveries held; see AsyncSocketIo::ApplicationDelivery::dbgWithLock()
    static dbgWithLock(code<nothing()> c) {
        AutoLock al(DeliveryPools::getLock());
        c();
    }
%endif

    #! Returns the counter of the threads that run @ref endThreads() in this process
    private:internal static Counter getEnders() {
        AutoLock al(DeliveryPools::getLock());
        return DeliveryPools::getEndersIntern();
    }

    #! As @ref getEnders(); called with the lock held
    private:internal static Counter getEndersIntern() {
        if (enders_generation != get_fork_generation()) {
            enders = new Counter();
            enders_generation = get_fork_generation();
        }
        return enders;
    }

    #! Returns the threads of all pools, which get new ones with the next delivery
    /** From then on, a thread that closes the last client of an application ends the threads itself: a thread that is
        started later could run after the data of the module has been destroyed
    */
    private:internal static list<ThreadPool> takeThreads() {
        list<ThreadPool> l = ();
        AutoLock al(DeliveryPools::getLock());
        stopping = get_fork_generation();
        foreach DeliveryPool pool in (pools.iterator()) {
            pool.checkProcess();
            if (*ThreadPool threads = remove pool.threads) {
                l += threads;
            }
        }
        return l;
    }

    #! Creates the capability; @ref nothing if the module is loaded by sandboxed code for itself
    private:internal static *code initTrustedCall() {
        try {
            return call_static_method("SandboxManager", "createTrustedBuildCall", \DeliveryPools::callIntern());
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "SANDBOX-CAPABILITY-ERROR" && ex.err != "INVALID-FUNCTION-ACCESS") {
                rethrow;
            }
        }
    }

    private:internal static auto callTrusted(string op, auto arg1, auto arg2, auto arg3, auto arg4, auto arg5) {
        code call = trusted_call ?? \DeliveryPools::callIntern();
        # the call itself is refused in a cancelled thread, or after the time limit of the application
        return defer_thread_cancel(auto sub () { return call(op, arg1, arg2, arg3, arg4, arg5); });
    }

    private:internal static auto callIntern(string op, auto arg1, auto arg2, auto arg3, auto arg4, auto arg5) {
        switch (op) {
            case "open":
                return DeliveryPools::openIntern(arg1, arg2);
            case "close":
                DeliveryPools::change(arg1, sub () { --arg1.clients; });
                break;
            case "not-waiting":
                DeliveryPools::change(arg1, sub () { --arg1.waiting; });
                break;
            case "submit":
                DeliveryPools::submitIntern(arg1, arg2, arg3, arg4, arg5);
                break;
            default:
                throw "DELIVERY-ERROR", sprintf("unknown operation %y", op);
        }
    }

    private:internal static DeliveryPool openIntern(string key, int max) {
        DeliveryPool pool;
        defer_thread_cancel(sub () {
            AutoLock al(DeliveryPools::getLock());
            pool = pools{key} ?? new DeliveryPool(key, max);
            pools{key} = pool;
            ++pool.clients;
        });
        return pool;
    }

    #! Changes the counts of a pool, and has the threads of a pool that is not used any more ended
    /** Also in a cancelled thread, which gets no lock

        The calling thread does not wait for the threads: they can still run code of the application, as the data of a
        delivery is released after the delivery has ended.  The calling thread can be one that serves the whole process
        or another application, or it can hold a lock that this code needs.  See @ref endThreads()
    */
    private:internal static change(DeliveryPool pool, code<nothing()> count) {
        # ended here, without the lock, only if no other thread can do it
        *ThreadPool unused;
        defer_thread_cancel(sub () {
            AutoLock al(DeliveryPools::getLock());
            pool.checkProcess();
            count();
            # the thread that ends the threads looks at the pool again
            if (pool.clients || pool.tasks || pool.ending) {
                return;
            }
            *ThreadPool threads = remove pool.threads;
            if (threads && (!exists stopping || stopping != get_fork_generation())) {
                Counter running = DeliveryPools::getEndersIntern();
                running.inc();
                pool.ending = True;
                try {
                    background DeliveryPools::endThreads(pool, threads, running);
                    return;
                } catch (hash<ExceptionInfo> ex) {
                    # no thread could be started
                    pool.ending = False;
                    running.dec();
                }
            }
            unused = threads;
            DeliveryPools::removePool(pool);
        });
    }

    #! Removes a pool that is not used any more from the registry; called with the lock held
    private:internal static removePool(DeliveryPool pool) {
        if (pools{pool.key} === pool) {
            remove pools{pool.key};
        }
    }

    #! Ends the threads of an application that has no client and no delivery, in a thread of its own
    /** The application can have new clients meanwhile, which get new threads.  These are ended only after the others,
        by this thread: so the application has the threads of two pools at most, however often it closes its last client
        while its code holds the old threads
    */
    private:internal static endThreads(DeliveryPool pool, ThreadPool threads, Counter running) {
        on_exit running.dec();
        on_error {
            # the next threads of the application are ended by another thread then; also if this thread was cancelled
            DeliveryPools::change(pool, sub () { pool.ending = False; });
        }
        *ThreadPool current = threads;
        remove threads;
        while (current) {
            current.stop();
            remove current;
            AutoLock al(DeliveryPools::getLock());
            if (!pool.clients && !pool.tasks) {
                current = remove pool.threads;
            }
            if (!current) {
                pool.ending = False;
                if (!pool.clients && !pool.tasks) {
                    DeliveryPools::removePool(pool);
                }
            }
        }
    }

    private:internal static submitIntern(DeliveryPool pool, AsyncSocketIo::DeliveryTicket ticket, *CallContext ctx,
            code<nothing()> task, code<nothing()> dropped) {
        defer_thread_cancel(sub () {
            AutoLock al(DeliveryPools::getLock());
            pool.checkProcess();
            ThreadPool threads = pool.threads ?? new ThreadPool(pool.max, 0, MaxIdleThreads,
                AsyncSocketIo::ApplicationDelivery::IdleTime);
            pool.threads = threads;
            # with the lock: the threads are not stopped before they have the delivery
            threads.submit(sub () { DeliveryPools::run(pool, ticket, ctx, task, dropped); });
            ++pool.tasks;
            ++pool.waiting;
        });
    }

    #! Runs a delivery; called in a thread of the pool
    private:internal static run(DeliveryPool pool, AsyncSocketIo::DeliveryTicket ticket, *CallContext ctx,
            code<nothing()> task, code<nothing()> dropped) {
        int generation = get_fork_generation();
        on_exit if (generation == get_fork_generation()) {
            # not in a child process that the delivery created: its count begins at 0
            DeliveryPools::change(pool, sub () { --pool.tasks; });
        }
        if (!ticket.cancel()) {
            # taken back before
            return;
        }
        # the thread pool clears the data of the thread after each task
        _application_delivery = True;
        bool begun = False;
        code<nothing()> body = sub () {
            begun = True;
            task();
        };
        if (!ctx) {
            body();
            return;
        }
        try {
            with_call_context(ctx, body);
        } catch (hash<ExceptionInfo> ex) {
            if (begun) {
                rethrow;
            }
            dropped();
            # if the application is gone, nobody is left to tell
            if (ex.err != "CALL-CONTEXT-ERROR") {
                rethrow;
            }
        }
    }
}
}
