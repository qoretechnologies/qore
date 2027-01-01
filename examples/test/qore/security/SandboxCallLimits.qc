# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

/*  A call of user code is a cancellation point for the limits and the interrupt of its sandbox, and cleanup code has
    one rest of calls once a limit was reported (see "Calls after an exceeded limit" in
    design/sandbox-resource-limits.md).

    Each recursion of the test has a fixed depth, so that it ends without the checks as well, and the test fails then.
*/

# The cases of the SandboxCallLimits-<n>.qtest tests: each runs one part of them, so that each takes a short time, and
# together they run every case (see addPartCase())

#! Code of the host that sandboxed code calls: each method releases the lock in a function of its own
class HostEnding {
    destructor() {
        done();
    }

    private done() {
    }
}

#! pushes a value on a queue when it is released
class ReleaseSignal {
    private {
        Queue q;
    }

    constructor(Queue q) {
        self.q = q;
    }

    destructor() {
        q.push(True);
    }
}

#! makes n + 1 calls that are only a few levels deep: a debug build needs too much of a stack of 8 MB for 1000 levels
/** No loop, which would end at the limit without using up the calls
*/
const SpendSrc = " sub spend(int n) { if (n) { int half = (n - 1) / 2; spend(half);"
    " if (n - 1 - half) { spend(n - 2 - half); } } }";

#! waits until a time limit of the calling code has ended, whatever the load of the machine is
/** A limit ends when the thread that watches the limits marks it, which can be later than its time.  That thread ends
    the limits in the order of their times, so a limit that is as long and starts later has the calling code's before it
*/
class LimitWait {
    private {
        Queue start();
        Queue ended();
    }

    private constructor(int ms) {
        # started here, as a thread that the limited code starts has the limits of that code
        background LimitWait::run(ms, start, ended);
    }

    destructor() {
        start.push(False);
    }

    #! returns code that returns when a limit of \a ms milliseconds that started before its call has ended
    static code<nothing()> get(int ms) {
        LimitWait w(ms);
        return nothing sub () { w.wait(); };
    }

    private wait() {
        string err;
        defer_thread_cancel(sub () {
            start.push(True);
            # only a fault of the library lets this wait end with an error
            err = ended.get(60s);
        });
        if (err != "SANDBOX-TIMEOUT") {
            throw "LIMIT-WAIT-ERROR", sprintf("the limit that is waited for ended with %s", err);
        }
    }

    private static run(int ms, Queue start, Queue ended) {
        SandboxManager sm();
        sm.setWallTimeLimit(ms);
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(sm);
        p.parse("sub wait(object q) { q.get(); }", "wait");
        while (start.get()) {
            try {
                p.callFunction("wait", new Queue());
            } catch (hash<ExceptionInfo> ex) {
                ended.push(ex.err);
            }
        }
    }
}

#! code of the host that starts threads after a limit or an interrupt of the code that calls it
/** The threads that are started push "ran"; the exception that ends a start is pushed by its name
*/
class HostStarter {
    private {
        #! the threads that were started
        Counter threads();
    }

    #! a thread for code of the host, whose end the starting code could wait for
    host(code<nothing()> stop, Queue q) {
        stop();
        start(q);
    }

    #! the same from a critical section
    deferred(code<nothing()> stop, Queue q) {
        stop();
        defer_thread_cancel(sub () { start(q); });
    }

    #! a thread for a value that the caller gives
    given(code<nothing()> stop, Queue q, code c) {
        stop();
        try {
            background c();
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    #! the same with the queue as the argument
    givenArg(code<nothing()> stop, Queue q, code c) {
        stop();
        try {
            background c(q);
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    #! a thread for a value that the caller gives; the queue tells if it was started
    givenStart(code<nothing()> stop, Queue q, code c) {
        stop();
        try {
            background c();
            q.push("started");
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    #! the same for a binding of the value that this code makes
    givenBound(code<nothing()> stop, Queue q, code c) {
        code bound = SandboxManager::bindCall(c);
        givenStart(stop, q, bound);
    }

    #! the same for a reference of this code to a builtin function
    givenOwn(code<nothing()> stop, Queue q) {
        givenStart(stop, q, \now());
    }

    #! as givenStart(), after code of the caller used up what is left to the caller
    spentStart(code<nothing()> stop, Queue q, code spend, code c) {
        stop();
        useUp(spend);
        givenStart(nothing sub () { }, q, c);
    }

    #! the same for a binding of the value that this code makes
    spentBound(code<nothing()> stop, Queue q, code spend, code c) {
        code bound = SandboxManager::bindCall(c);
        spentStart(stop, q, spend, bound);
    }

    #! a thread whose first call is a method that a derived class can replace; the queue gets a value when it ended
    replaced(code<nothing()> stop, Queue q) {
        stop();
        ReleaseSignal signal(q);
        background work(q, signal);
    }

    #! a thread for code of the host that calls a method that a derived class can replace
    calls(code<nothing()> stop, Queue q) {
        stop();
        background callWork(q);
    }

    #! uses up all calls and the time before the start
    exhausted(code<nothing()> stop, Queue q) {
        stop();
        try {
            endless(60);
        } catch (hash<ExceptionInfo> ex) {
        }
        try {
            endless(60);
        } catch (hash<ExceptionInfo> ex) {
        }
        # no call of a method, which would be refused itself
        try {
            background note(q);
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    #! a thread for a value that the caller gives, after code of the caller used up what is left to the caller
    spent(code<nothing()> stop, Queue q, code spend, code c) {
        stop();
        useUp(spend);
        given(nothing sub () { }, q, c);
    }

    #! the same in an exit block, which goes on after the limit
    spentInExit(code<nothing()> stop, Queue q, code spend, code c) {
        on_exit given(nothing sub () { }, q, c);
        stop();
        useUp(spend);
        while (True) {
        }
    }

    #! a thread that starts its successor, without an end of its own
    chain(code<nothing()> stop, Queue q, string kind) {
        stop();
        next(q, kind);
    }

    #! one thread for each call
    one() {
        threads.inc();
        background none();
    }

    #! as one(), and the thread tells that it runs
    one(Queue q) {
        threads.inc();
        background note(q);
    }

    #! a thread that calls as many methods of the host as it is asked to when it is told to go on
    waiting(code<nothing()> stop, Queue go, Queue q) {
        stop();
        background spendLater(go, q);
    }

    #! uses up what is left to code of the caller: before and after the first report
    /** Without a loop, which would end the calling method after a time limit
    */
    private useUp(code spend) {
        try {
            spend();
        } catch (hash<ExceptionInfo> ex) {
        }
        try {
            spend();
        } catch (hash<ExceptionInfo> ex) {
        }
    }

    note(Queue q) {
        q.push("ran");
    }

    int getCount() {
        return threads.getCount();
    }

    private start(Queue q) {
        try {
            background sub () {
                on_exit note(q);
            }();
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    private work(Queue q, ReleaseSignal signal) {
        note(q);
    }

    private callWork(Queue q) {
        note(q);
        try {
            work(q, new ReleaseSignal(new Queue()));
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    private int endless(int n) {
        return n ? endless(n - 1) + endless(n - 1) : 0;
    }

    private next(Queue q, string kind) {
        threads.inc();
        try {
            switch (kind) {
                case "call":
                    background next(q, kind);
                    break;
                case "start in a critical section":
                    defer_thread_cancel(sub () { background next(q, kind); });
                    break;
                case "all in a critical section":
                    # no call of the thread is counted
                    background defer_thread_cancel(sub () { next(q, kind); });
                    break;
            }
        } catch (hash<ExceptionInfo> ex) {
            q.push(ex.err);
        }
    }

    private none() {
    }

    private spendLater(Queue go, Queue q) {
        int calls = 0;
        on_exit q.push(calls);
        int n;
        defer_thread_cancel(sub () {
            q.push("started");
            n = go.get(60s);
        });
        spend(n, \calls);
    }

    private spend(int n, reference<int> calls) {
        ++calls;
        if (n > 1) {
            int half = (n - 1) / 2;
            if (half) {
                spend(half, \calls);
            }
            spend(n - 1 - half, \calls);
        }
    }
}

class HostLock {
    private {
        RWLock l();
        #! the calls of work() that were completed
        int works = 0;
        #! the numbers of calls that the calls of countEndless() made
        Queue endless_calls();
        #! when the numbers in endless_calls were read last, or the lock was created
        date since = now_us();
        #! the exceptions of the callbacks of useInterrupted()
        list<string> errs();
    }

    private lock() {
        l.readLock();
    }

    private unlock() {
        l.readUnlock();
    }

    #! makes n + 1 calls, as SpendSrc does
    private spend(int n) {
        if (n) {
            int half = (n - 1) / 2;
            spend(half);
            if (n - 1 - half) {
                spend(n - 2 - half);
            }
        }
    }

    #! branching recursion that does not end within any time that a test has
    private int endless(int n, reference<int> calls) {
        ++calls;
        return n ? endless(n - 1, \calls) + endless(n - 1, \calls) : 0;
    }

    use() {
        lock();
        on_exit unlock();
    }

    #! locks and unlocks in the loop of an expression, as often as sandboxed code decides
    useMany(int n, code<nothing()> c) {
        list<int> l = (map $1, xrange(1, n));
        map hold(), l;
        on_exit map release(), l;
        c();
    }

    #! cleanup in four times as many calls as sandboxed code decides
    useDeep(int n, code<nothing()> c) {
        lock();
        on_exit {
            spend(2);
            unlock();
        }
        if (n) {
            useDeep(n - 1, c);
        } else {
            c();
        }
    }

    useEndless() {
        int calls = 0;
        lock();
        on_exit unlock();
        endless(60, \calls);
    }

    #! an interrupt comes while the exit block runs, which then makes calls, as many as it is asked to or without an end
    useInterrupted(Counter running, Counter requested, code<nothing()> c, *int n) {
        lock();
        on_exit unlock();
        on_exit {
            running.dec();
            defer_thread_cancel(sub () { requested.waitForZero(); });
            # code of the sandbox has no part in the cleanup of the host
            try {
                c();
            } catch (hash<ExceptionInfo> ex) {
                errs += ex.err;
            }
            if (n) {
                countCalls(n);
            } else {
                countEndless();
            }
        }
    }

    list<string> getErrors() {
        return errs;
    }

    #! as useEndless(), without a lock: taking one raises the exception of the limit as well
    countEndless() {
        int calls = 0;
        on_exit endless_calls.push(calls);
        endless(60, \calls);
    }

    #! as countEndless(), longer than the time of the host's code after another thread met the limit
    countLate(Counter ready, Counter found, Counter ended, bool alloc) {
        on_exit ended.dec();
        ready.dec();
        defer_thread_cancel(sub () {
            found.waitForZero();
            usleep(1200ms);
        });
        if (alloc) {
            try {
                string str = strmul("x", 1000000);
            } catch () {
            }
        }
        countEndless();
    }

    #! longer than the time that the host's code has after a limit
    pause() {
        defer_thread_cancel(sub () { usleep(1200ms); });
    }

    #! makes calls in another context after the callback and the end of the time that it has then
    countLater(code<nothing()> c) {
        CallContext ctx = get_call_context();
        c();
        # this call finds the limit
        spend(0);
        pause();
        with_call_context(ctx, \countEndless());
    }

    #! pushes the number of calls that were made, at most the given one
    countCalls(int n) {
        int calls = 0;
        on_exit endless_calls.push(calls);
        map countCall(\calls), xrange(0, n);
    }

    #! calls the callback again and again, each time with 150 calls after it
    countRounds(code<nothing()> c, int rounds) {
        int calls = 0;
        on_exit endless_calls.push(calls);
        round(c, rounds, \calls);
    }

    private round(code<nothing()> c, int rounds, reference<int> calls) {
        if (rounds) {
            try { c(); } catch () { }
            countDeep(150, \calls);
            round(c, rounds - 1, \calls);
        }
    }

    private countDeep(int n, reference<int> calls) {
        ++calls;
        if (n > 1) {
            countDeep(n - 1, \calls);
        }
    }

    #! as countCalls() after the callback
    callAndCount(code<nothing()> c, int n) {
        c();
        countCalls(n);
    }

    #! uses up all its calls after the end of its time, and makes calls in another context then
    workContexts(code<nothing()> c) {
        CallContext ctx = get_call_context();
        c();
        # this call finds the interrupt
        spend(0);
        defer_thread_cancel(sub () { usleep(1200ms); });
        # no loop, which would raise the exception at once
        try { countCalls(1500); } catch () { }
        try { countCalls(1500); } catch () { }
        try { with_call_context(ctx, \countCalls(), 1500); } catch () { }
        try { with_call_context(ctx, \countCalls(), 1500); } catch () { }
    }

    private countCall(reference<int> calls) {
        ++calls;
    }

    hold() {
        lock();
    }

    #! releases what is still held
    releaseAll() {
        while (held()) {
            unlock();
        }
    }

    #! returns True if the machine is so slow that the time of the host's code can end before its cleanup in a test
    /** The time that code of the host has after a limit is one second.  Under valgrind, it is enough for about 2400
        releases; then only the calls that do not depend on the time are certain
    */
    bool isSlow() {
        # under valgrind, the time of a short run says too little about the time of the cleanup
        if (is_file("/proc/self/maps") && ReadOnlyFile::readTextFile("/proc/self/maps") =~ /vgpreload/) {
            return True;
        }
        map hold(), xrange(1, 2500);
        date start = now_us();
        map release(), xrange(1, 2500);
        return (now_us() - start).durationMilliseconds() > 300;
    }

    release() {
        unlock();
    }

    #! calls a trusted build again and again, for ten seconds unless a limit ends it before; no loop, as it would end
    builds(code build) {
        date stop = now_us() + 10s;
        map oneBuild(build, stop), xrange(1, 10000000);
    }

    private oneBuild(code build, date stop) {
        if (now_us() > stop) {
            throw "NOT-STOPPED";
        }
        build();
    }

    call(code<nothing()> c) {
        lock();
        on_exit unlock();
        c();
    }

    #! goes on after the callback with calls that code of the host has left
    work(code<nothing()> c) {
        lock();
        on_exit unlock();
        c();
        spend(900);
        ++works;
    }

    #! a cleanup critical section that is longer than the time of the host's code and makes more calls than it has
    /** @param c is called first in the section
        @param p a Program without a sandbox
    */
    workCritical(code<nothing()> c, Program p) {
        lock();
        on_exit unlock();
        defer_thread_cancel(sub () {
            c();
            # entered while the limit is exceeded
            p.callFunction("t");
            usleep(1200ms);
            endless_calls.push(0);
            map spend(1000), (1, 2, 3);
            endless_calls.push(3000);
        });
        # more calls than are left once the time of the host's code has ended
        map spend(900), (1, 2);
        ++works;
    }

    #! runs for the given time after the callback
    workWait(code<nothing()> c, int ms) {
        c();
        # this call finds an interrupt that the callback has requested
        spend(0);
        defer_thread_cancel(sub () { usleep(ms * 1000); });
        ++works;
    }

    #! pushes a number when it starts, and another one when all calls were made
    workCount() {
        endless_calls.push(1);
        spend(600);
        endless_calls.push(2);
    }

    #! calls a Program of the host with a sandbox of its own for each of the elements, as many as sandboxed code gives
    /** That sandbox governs alone, so no limit and no interrupt of the calling code is seen in that Program
    */
    forEach(Program p, int n) {
        int calls = 0;
        on_exit endless_calls.push(calls);
        map callOne(p, \calls), xrange(1, n);
    }

    private callOne(Program p, reference<int> calls) {
        ++calls;
        p.callFunction("f");
    }

    #! two levels of cleanup that do not end after the callback
    workCleanup(code<nothing()> c) {
        int outer = 0;
        int inner = 0;
        on_exit endless_calls.push(outer);
        on_exit endless(60, \outer);
        on_exit endless_calls.push(inner);
        on_exit endless(60, \inner);
        c();
        int calls = 0;
        endless(60, \calls);
    }

    #! does not end after the callback
    workEndless(code<nothing()> c) {
        lock();
        on_exit unlock();
        c();
        int calls = 0;
        endless(60, \calls);
    }

    int getWorks() {
        return works;
    }

    useLong() {
        lock();
        on_exit unlock();
        spend(1500);
    }

    int held() {
        return l.numReaders();
    }

    list<int> getEndlessCalls() {
        list<int> rv = ();
        while (!endless_calls.empty()) {
            rv += endless_calls.get();
        }
        since = now_us();
        return rv;
    }

    #! returns True if less than a second has passed since the last call of getEndlessCalls(), without \a before_ms
    /** The time of the host's code after a limit cannot have ended then

        @param before_ms the time that passed before the limit in any case
    */
    bool inTime(int before_ms) {
        return (now_us() - since).durationMilliseconds() - before_ms < 1000;
    }

    #! the number of calls of countEndless() that went on for more calls than those that each one has
    int longCalls() {
        int rv = 0;
        while (!endless_calls.empty()) {
            if (endless_calls.get() > 2000) {
                ++rv;
            }
        }
        return rv;
    }
}

#! Code of the host that keeps a lock and a connection of a pool while it calls sandboxed code back
class HostPool inherits HostLock {
    private {
        DatasourcePool pool;
    }

    constructor(DatasourcePool pool) {
        self.pool = pool;
    }

    private end(bool ok) {
        if (ok) {
            pool.commit();
        } else {
            pool.rollback();
        }
    }

    transaction(code<nothing()> c) {
        lock();
        on_exit unlock();
        pool.beginTransaction();
        on_success end(True);
        on_error end(False);
        pool.exec("insert into t values (1)");
        c();
    }
}

#! An operation whose steps never reach a goal
class HostOperation inherits AbstractPollOperation<auto> {
    private {
        EventNotifier notifier;
        Queue q;
        int steps = 0;
    }

    constructor(EventNotifier notifier, Queue q) {
        self.notifier = notifier;
        self.q = q;
    }

    string getGoal() {
        return "none";
    }

    string getState() {
        return "waiting";
    }

    bool goalReached() {
        return False;
    }

    *hash<SocketPollInfo> continuePoll() {
        if (!steps++) {
            q.push("step");
        }
        # the notifier stays signaled, so the next step follows at once
        return <SocketPollInfo>{"events": SOCK_POLLIN, "socket": notifier};
    }

    #! the exception that ended the operation, or "end"
    onComplete(auto result) {
        q.push(result.ex.err ?? "end");
    }
}

#! Its destructor calls the given code
class HostEnd {
    private {
        code end;
    }

    constructor(code end) {
        self.end = end;
    }

    destructor() {
        end();
    }
}

#! Its destructor uses up the time that the cleanups of the host have after a limit of the calling sandbox
class HostCleanupTime {
    destructor() {
        try {
            while (True) { }
        } catch () {
        }
    }
}

#! An object of the host that holds a lock until its destructor, which calls code of the host, releases it
class HostGuard {
    private {
        HostLock lock;
        Counter c;
    }

    constructor(HostLock lock, Counter c) {
        self.lock = lock;
        self.c = c;
        lock.hold();
    }

    destructor() {
        lock.release();
        c.inc();
    }
}

#! A debugger that never stops the code
class IdleDebugger inherits DebugProgram {
    nothing onAttach(ProgramControl program, reference<auto> run_state, reference<auto> run_to_statement_id) {
    }
    nothing onDetach(ProgramControl program, reference<auto> run_state, reference<auto> run_to_statement_id) {
    }
    nothing onStep(ProgramControl program, int block_statement_id, *int statement_id, *int breakpoint_id,
            reference<auto> flow, reference<auto> run_state, reference<auto> run_to_statement_id) {
    }
    nothing onFunctionEnter(ProgramControl program, int statement_id, reference<auto> run_state,
            reference<auto> run_to_statement_id) {
    }
    nothing onFunctionExit(ProgramControl program, int statement_id, reference<auto> return_value,
            reference<auto> run_state, reference<auto> run_to_statement_id) {
    }
    nothing onException(ProgramControl program, int statement_id, hash<auto> exception, reference<auto> dismiss,
            reference<auto> run_state, reference<auto> run_to_statement_id) {
    }
    nothing onExit(ProgramControl program, int statement_id, reference<auto> return_value, reference<auto> run_state,
            reference<auto> run_to_statement_id) {
    }
}

public class SandboxCallLimitsBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    private {
        const Guard = 60s;
        const WallMs = 50;
        #! code of the sandbox that reports a limit that is exceeded: a loop is a check, a call alone is not
        const Next = "sub next() { for (int i = 0; i < 2; ++i) { } }";
        const Modes = {"ast": ExecMode::EM_AST, "ir": ExecMode::EM_IR, "jit": ExecMode::EM_JIT,
            "tiered": ExecMode::EM_TIERED};

        #! an expression that parses the code in the variable "src" in a new Program
        const ParseExpr = "(C::p = new Program(PO_NEW_STYLE), C::p.importGlobalVariable(\"d\"),"
            " C::p.importGlobalVariable(\"src\"), C::p.parse(src, \"c\"), 1)";

        #! code that makes 2^n calls, with no loop and no wait
        const Forms = {
            "function": "int sub f(int n) { return n ? f(n - 1) + f(n - 1) : 0; } auto sub t(int n) { return f(n); }",
            "method": "class C { int f(int n) { return n ? f(n - 1) + f(n - 1) : 0; } }"
                "auto sub t(int n) { C c(); return c.f(n); }",
            "static method": "class C { static int f(int n) { return n ? C::f(n - 1) + C::f(n - 1) : 0; } }"
                "auto sub t(int n) { return C::f(n); }",
            "closure": "auto sub t(int n) { code c; c = int sub (int i) { return i ? c(i - 1) + c(i - 1) : 0; };"
                "return c(n); }",
            "call reference": "int sub f(int n) { code c = \\f(); return n ? c(n - 1) + c(n - 1) : 0; }"
                "auto sub t(int n) { return f(n); }",
            "one expression": "auto sub t(int n) { return call_function("
                "int sub (code c, int i) { return i ? call_function(c, c, i - 1) + call_function(c, c, i - 1) : 0; },"
                "int sub (code c, int i) { return i ? call_function(c, c, i - 1) + call_function(c, c, i - 1) : 0; },"
                "n); }",
            "map": "auto sub t(int n) { code c; c = auto sub (int i) { return i ? (map c(i - 1), (1, 2)) : 0; };"
                "return c(n); }",
            "sort": "our int d; int sub f(auto a, auto b) { if (d) { --d; on_exit ++d; sort((2, 1), \\f());"
                "sort((2, 1), \\f()); } return 0; } auto sub t(int n) { d = n; return sort((2, 1), \\f()); }",
            "constructor": "class C { constructor(int n) { if (n) { C a(n - 1); C b(n - 1); } } }"
                "auto sub t(int n) { C c(n); return 0; }",
            "destructor": "our int calls = 0; class C { private { int n; } constructor(int i) { n = i; }"
                "destructor() { ++calls; if (n) { C a(n - 1); C b(n - 1); } } }"
                "auto sub t(int n) { calls = 0; C c(n); return 0; } int sub get_calls() { return calls; }",
            "member initializers": "our int d = 0;"
                "class C { public { auto a = d ? (--d, new C() ? 1 : 0, ++d) : 0;"
                " auto b = d ? (--d, new C() ? 1 : 0, ++d) : 0; } }"
                "auto sub t(int n) { d = n; C c(); return c.a ? 1 : 0; }",
            "inherited member initializers": "our int d = 0;"
                "class B { public { auto a = d ? (--d, new C() ? 1 : 0, ++d) : 0;"
                " auto b = d ? (--d, new C() ? 1 : 0, ++d) : 0; } } class C inherits B { }"
                "auto sub t(int n) { d = n; C c(); return c.a ? 1 : 0; }",
            "transient members": "our int d = 0; our auto s; class C inherits Serializable { public {"
                " transient auto a = d ? (--d, Serializable::deserialize(s) ? 1 : 0, ++d) : 0;"
                " transient auto b = d ? (--d, Serializable::deserialize(s) ? 1 : 0, ++d) : 0; } }"
                "auto sub t(int n) { d = 0; s = (new C()).serialize(); d = n;"
                " return Serializable::deserialize(s) ? 1 : 0; }",
            "hashdecl members": "our int d = 0;"
                "hashdecl H { auto a = d ? (--d, <H>{} ? 1 : 0, ++d) : 0;"
                " auto b = d ? (--d, <H>{} ? 1 : 0, ++d) : 0; }"
                "auto sub t(int n) { d = n; hash<H> h(); return h.a ? 1 : 0; }",
            "top-level code": "auto sub t(int n) { Program p(PO_NEW_STYLE);"
                " p.parse('our int d; our auto p; if (d) { --d; p.run(); p.run(); ++d; }', 'child');"
                " p.setGlobalVarValue('p', p); on_exit p.setGlobalVarValue('p', NOTHING);"
                " p.setGlobalVarValue('d', n); p.run(); return 0; }",
            "parsing": "our int d = 0; our string src = 'class C { public { static auto p; static auto a = d ? (--d, "
                + ParseExpr + ", " + ParseExpr + ", ++d) : 0; } }'; auto sub t(int n) { d = n;"
                " Program p(PO_NEW_STYLE); p.importGlobalVariable('d'); p.importGlobalVariable('src');"
                " p.parse(src, 'c'); return 0; }",
            "expression": "our int d; our Program p(PO_NEW_STYLE); our auto e; p.parse('our int d; our auto e;', 'c');"
                " e = p.getExpression('d ? (--d, e.eval(), e.eval(), ++d) : 0', 'e'); auto sub t(int n) {"
                " p.setGlobalVarValue('e', e); on_exit p.setGlobalVarValue('e', NOTHING);"
                " p.setGlobalVarValue('d', n); e.eval(); return 0; }",
            "default value of a member": "our int d = 0; our auto m; class C { public {"
                " auto a = d ? (--d, m.getDefaultValue(), m.getDefaultValue(), ++d) : 0; } }"
                "auto sub t(int n) { m = Reflection::Class::forName('C').getNormalMember('a'); on_exit m = NOTHING;"
                " d = n; m.getDefaultValue(); return 0; }",
            "default value of a generic member": "our int d = 0; our auto m; class C<T> { public {"
                " auto a = d ? (--d, m.getDefaultValue(), m.getDefaultValue(), ++d) : 0; } }"
                "auto sub t(int n) { m = Reflection::Class::forName('C').getNormalMember('a'); on_exit m = NOTHING;"
                " d = n; m.getDefaultValue(); return 0; }",
            "default value of a hashdecl member": "our int d = 0; our auto m;"
                "hashdecl H { auto a = d ? (--d, m.getDefaultValue(), m.getDefaultValue(), ++d) : 0; }"
                "auto sub t(int n) { m = Reflection::TypedHash::forName('H').getMember('a'); on_exit m = NOTHING;"
                " d = n; m.getDefaultValue(); return 0; }",
            "on_exit": "sub f(int n) { on_exit { if (n) { f(n - 1); } } if (n) { f(n - 1); } }"
                "auto sub t(int n) { f(n); return 0; }",
            "on_error": "our int calls = 0; sub f(int n) { ++calls; on_error { if (n) { f(n - 1); } }"
                " if (n) { f(n - 1); } throw \"E\"; }"
                "auto sub t(int n) { calls = 0; try { f(n); } catch () { } return 0; }"
                "int sub get_calls() { return calls; }",
            "catch": "sub f(int n) { try { if (n) { f(n - 1); } throw \"E\"; } catch () { if (n) { f(n - 1); } } }"
                "auto sub t(int n) { f(n); return 0; }",
        };
    }

    #! adds a case to the part of the test that runs it: each <name>-<n>.qtest runs one part
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;
        foreach hash<auto> m in (Modes.pairIterator()) {
            foreach hash<auto> f in (Forms.pairIterator()) {
                addPartCase(1, sprintf("%s: %s", m.key, f.key), \formTest(), (m.value, f.key, f.value));
            }
            addPartCase(1, m.key + ": memory limit", \memoryTest(), (m.value,));
            addPartCase(1, m.key + ": the rest for cleanup code", \restTest(), (m.value,));
            addPartCase(1, m.key + ": cleanup without calls of user code always runs", \deepCleanupTest(), (m.value,));
            addPartCase(1, m.key + ": one exception has a call stack", \callStackTest(), (m.value,));
            addPartCase(1, m.key + ": the rest ends after a second", \restTimeTest(), (m.value,));
            addPartCase(1, m.key + ": a trusted build after a memory limit", \trustedBuildTest(), (m.value,));
            addPartCase(1, m.key + ": the memory of the calls after a limit", \restMemoryTest(), (m.value,));
            addPartCase(1, m.key + ": a time limit after a memory limit", \twoLimitsTest(), (m.value,));
            addPartCase(1, m.key + ": a limit that ends while a call is granted", \endedLimitTest(), (m.value,));
            addPartCase(1, m.key + ": the calls after a limit beside a budget for the cleanup", \cleanupBudgetTest(),
                (m.value,));
            addPartCase(1, m.key + ": the cleanups after the budget for the cleanup", \cleanupBudgetUsedTest(),
                (m.value,));
            addPartCase(2, m.key + ": another limit beside a budget for the cleanup", \cleanupBudgetOtherLimitTest(),
                (m.value,));
            addPartCase(2, m.key + ": destructors after the ends of two limits", \severalBudgetsTest(), (m.value,));
            addPartCase(2, m.key + ": the threads of an interrupted sandbox", \interruptedThreadsTest(), (m.value,));
            addPartCase(2, m.key + ": a caught interrupt", \caughtInterruptTest(), (m.value,));
            addPartCase(2, m.key + ": an interrupt and a memory limit", \interruptAndMemoryTest(), (m.value,));
            addPartCase(2, m.key + ": an interrupt and a sandbox of its own", \ownInterruptTest(), (m.value,));
            addPartCase(2, m.key + ": an interrupt of an enclosing sandbox", \enclosingInterruptTest(), (m.value,));
            addPartCase(2, m.key + ": a memory limit and sandboxes of its own", \ownMemoryTest(), (m.value,));
        }
        map addPartCase(2, $1.key + ": cleanup of code of the host", \hostCleanupTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": a limit that the host's code meets first", \hostFirstTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": cleanup before a limit is reported", \firstCleanupTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": tasks started before and after a limit", \taskTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": an operation of the host", \operationTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": a thread over the memory limit", \memoryThreadTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": the other threads over the memory limit", \memoryOtherThreadTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": a memory limit below the memory in use", \memoryLoweredLimitTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": a memory limit found during a call", \memoryToldInCallTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": call contexts from before an interrupt", \contextTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": time limits of its own", \ownTimeTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": steps of one context", \stepsTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": time of one context", \contextTimeTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(2, $1.key + ": running code of the host", \runningTest(), ($1.value,)),
            Modes.pairIterator();
        foreach hash<auto> m in (Modes.pairIterator()) {
            addPartCase(3, m.key + ": threads that code of the host starts", \hostThreadTest(), (m.value,));
            addPartCase(3, m.key + ": threads of the host for sandboxed code", \hostThreadCodeTest(), (m.value,));
            addPartCase(3, m.key + ": the threads of the host share what is left", \hostThreadShareTest(),
                (m.value,));
        }
        map addPartCase(3, $1.key + ": a limit after a trusted build", \afterBuildTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": contexts of code of the host", \hostContextTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": steps that end over the limit", \overStepsTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": a memory limit again", \memoryAgainTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": an object released at the stack limit", \cleanupStackTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": destructors of another sandbox after a limit", \cleanupOtherSandboxTest(),
            ($1.value,)), Modes.pairIterator();
        map addPartCase(3, $1.key + ": a timer", \timerTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": long code of the host", \hostLongTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": a limit that another sandbox hides", \hiddenLimitTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": cleanup of the host with many calls", \hostManyTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": hashes whose members are code", \hashInitCallsTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": the host's lock and pool connection", \hostPoolTest(), ($1.value,)),
            Modes.pairIterator();
        map addPartCase(3, $1.key + ": host - sandbox - host - sandbox", \hostNestedTest(), ($1.value,)),
            Modes.pairIterator();
        addPartCase(3, "a long comparison of the host's cleanup after an interrupt", \cleanupWalkTest());
        addPartCase(3, "code that runs under a debugger", \debuggerTest());
        addPartCase(3, "CPU time limit", \cpuTest());
        addPartCase(3, "a call without memory for the lookup", \lookupTest());
        map addPartCase(3, $1.key + ": work of a call without memory for its limits", \lostWorkTest(), ($1.value,)),
            Modes.pairIterator();
        addPartCase(3, "a child process", \forkTest());
        addPartCase(3, "a cleanup critical section of the host", \deferTest());
        addPartCase(3, "a sandbox in a sandbox", \nestedTest());
        addPartCase(3, "the rest ends with the call", \nextCallTest());
        addPartCase(3, "the rest belongs to the sandbox call, not to the thread", \backgroundTest());
        addPartCase(3, "code without a sandbox", \hostTest());
    }

    #! The recursion makes 2^depth calls, which take many times longer than the limit in the mode
    private static int depth(ExecMode mode) {
        return mode == ExecMode::EM_AST ? 20 : (mode == ExecMode::EM_IR ? 22 : 27);
    }

    private static Program tenant(ExecMode mode, string src, SandboxManager sm) {
        Program p(PO_NEW_STYLE);
        p.setExecMode(mode);
        p.loadModule("reflection");
        p.setSandboxManager(sm);
        p.parse(src, "tenant");
        # gives the global variables their values; without the time limit, which the compiler could exceed
        int limit = sm.getWallTimeLimit();
        sm.setWallTimeLimit(0);
        on_exit sm.setWallTimeLimit(limit);
        p.run();
        return p;
    }

    #! Checks that the call ends with the given error, on its own or chained to exceptions of the tenant's code
    /** A form that counts its calls can end without it: the destructors of a sandboxed class are skipped once a limit
        is pending, so that the call returns, and an exception hash has only the first exceptions of a long chain
    */
    private assertLimit(string err, SandboxManager sm, Program p, string func, int depth, string name) {
        list<string> errs = ();
        try {
            p.callFunction(func, depth);
        } catch (hash<ExceptionInfo> ex) {
            for (*hash<ExceptionInfo> e = ex; e; e = e.next) {
                errs += e.err;
            }
        }
        sm.clearInterrupt();
        if (p.existsFunction("get_calls")) {
            assertGt(p.callFunction("get_calls"), 1 << (depth - 1), name);
        } else {
            assertTrue(inlist(err, errs), sprintf("%s: %y", name, errs[0..4]));
        }
    }

    formTest(ExecMode mode, string name, string src) {
        {
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            auto ok = p.callFunction("t", 2);
            sm.setWallTimeLimit(WallMs);
            assertLimit("SANDBOX-TIMEOUT", sm, p, "t", depth(mode), name + ": time limit");
            # a call within the limit, on a slow machine as well
            sm.setWallTimeLimit(Guard.durationMilliseconds());
            assertEq(ok, p.callFunction("t", 2), name + ": the next call");
        }
        {
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            p.callFunction("t", 2);
            Counter running(1);
            background sub () {
                running.waitForZero(Guard);
                usleep(20ms);
                sm.requestInterrupt();
            }();
            running.dec();
            assertLimit("PROGRAM-INTERRUPTED", sm, p, "t", depth(mode), name + ": interrupt");
            p.callFunction("t", 2);
        }
    }

    memoryTest(ExecMode mode) {
        SandboxManager sm();
        sm.setMemoryLimit(16 * 1024 * 1024);
        # every call keeps memory that the calls below it do not release
        Program p = tenant(mode, "our list<auto> l = (); int sub f(int n) { l += ('x' + n,); return n ? f(n - 1)"
            "+ f(n - 1) : 0; } auto sub t(int n) { l = (); return f(n); } sub c() { l = (); }", sm);
        assertThrows("SANDBOX-MEMORY-LIMIT", \p.callFunction(), ("t", 21));
        # the memory in use is little more than the limit
        p.callFunction("c");
        assertEq(0, p.callFunction("t", 3));
        # the exceptions of cleanup code count as well: without the limit, the call would keep 2^16 of them
        p = tenant(mode, "our int calls = 0; sub f(int n, string s) { ++calls; on_exit { if (n) { f(n - 1, s + n); }"
            " throw s, s; } if (n) { f(n - 1, s + n); } } sub t(int n) { f(n, strmul('x', 200)); }"
            " int sub get_calls() { return calls; }", sm);
        assertLimit("SANDBOX-MEMORY-LIMIT", sm, p, "t", 16, "exceptions");
        # the cleanup has 1000 calls each time that the limit is exceeded, if the memory was freed in between
        p = tenant(mode, "our auto d; our int n = 0; our list<string> l = (); sub inc() { ++n; } " + Next
            + SpendSrc + " sub again(code big, int size) {"
            " try { d = big(size); next(); } catch (hash<ExceptionInfo> ex) { l += ex.desc; }"
            " spend(400); d = NOTHING; inc(); }"
            " auto sub t(code big, int size) { again(big, size); again(big, size); again(big, size); return (n, l); }"
            " auto sub far(code big, int size) { n = 0; l = (); d = big(size);"
            " try { inc(); } catch (hash<ExceptionInfo> ex) { l += ex.desc; }"
            " try { inc(); } catch (hash<ExceptionInfo> ex) { l += ex.desc; }"
            " int rv = n; d = NOTHING; return (rv, l); }", sm);
        # little more than the limit
        list<auto> rv = p.callFunction("t", getBig(sm), 16 * 1024 * 1024 + 200000);
        assertEq((3, 3), (rv[0], rv[1].size()), "a rest each time");
        map assertRegex("^for loop: the sandbox memory limit of 16777216 bytes was exceeded", $1), rv[1];
        # a use that is far over the limit leaves no calls
        rv = p.callFunction("far", getBig(sm), 32 * 1024 * 1024);
        assertEq((0, 2), (rv[0], rv[1].size()), "far over the limit");
        map assertRegex("^call: the sandbox memory limit of 16777216 bytes was exceeded", $1), rv[1];
        # code that goes on in a call context on the thread of its call has the same calls, and each takes one of them
        p = tenant(mode, "our auto d; our int n = 0; " + Next + " sub deep(int max) { ++n; int half = max / 2;"
            " if (half) { deep(half); } if (max - half > 1) { deep(max - half - 1); } }"
            " sub run() { try { deep(900); } catch () { } }"
            " int sub t(code big) { CallContext ctx = get_call_context(); d = big(16 * 1024 * 1024 + 200000);"
            " try { next(); } catch () { } with_call_context(ctx, \\run()); int rv = n; d = NOTHING; return rv; }", sm);
        assertEq(900, p.callFunction("t", getBig(sm)), "a call context on the same thread");
    }

    restTest(ExecMode mode) {
        SandboxManager sm();
        Program p = tenant(mode, "our int n = 0; our list<string> errs = (); our bool looped = False;"
            " our bool endless = False;\n"
            "sub inc() { ++n; }\n"
            # the limit is reported in a loop: the calls of the cleanup run
            "sub t() { on_exit { inc(); inc(); } while (endless) { } }\n"
            # each caught exception starts no new rest
            "sub spend(int depth) { if (depth) { inc(); spend(depth - 1); } }\n"
            "sub again(int i) { if (!i) { return; } try { spend(20); } catch (hash<ExceptionInfo> ex) {"
            " errs += ex.err; } try { spend(20); } catch (hash<ExceptionInfo> ex) { errs += ex.err; } }\n"
            "sub u() { try { while (endless) { } } catch () { } " + strmul("again(1); ", 100) + "}\n"
            "sub loop() { try { while (endless) { } } catch () { } looped = False;"
            " while (endless) { looped = True; } }\n"
            "int sub get() { return n; } list<string> sub get_errs() { return errs; }\n"
            "sub reset() { n = 0; errs = (); endless = True; }", sm);
        # the code is compiled before the limit is set: a compilation can take longer than the limit
        map p.callFunction($1), ("t", "u", "loop", "reset");
        sm.setWallTimeLimit(WallMs);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "t");
        assertEq(2, p.callFunction("get"), "the cleanup code ran once, with its calls");
        p.callFunction("reset");
        # 100 x 2 x 40 calls are more than the rest
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "u");
        int n = p.callFunction("get");
        assertGt(100, n, "some calls ran");
        assertLt(1000, n, "no more than the rest");
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "loop");
    }

    deepCleanupTest(ExecMode mode) {
        SandboxManager sm();
        # each block releases its lock, which is no call of user code, and then makes calls until the rest is used up
        Program p = tenant(mode, "our RWLock rw(); our int left = 0; our int calls = 0; our int entered = 0;"
            " our bool endless = False;"
            " sub u() { ++calls; } sub start() { calls = 0; entered = 0; endless = True; }"
            " sub f(int n) { rw.readLock(); ++left; ++entered;"
            " on_exit { rw.readUnlock(); --left; u(); u(); u(); u(); u(); }"
            " if (n) { f(n - 1); } else { while (endless) { } } }"
            " sub t(int n) { f(n); } int sub get_left() { return left; } int sub get_calls() { return calls; }"
            " int sub get_entered() { return entered; }"
            " int sub readers() { return rw.numReaders(); }", sm);
        # the code is compiled before the limit is set: a compilation can take longer than the limit
        p.callFunction("t", 1);
        int ms = WallMs;
        bool in_time;
        int entered;
        while (True) {
            sm.setWallTimeLimit(0);
            p.callFunction("start");
            sm.setWallTimeLimit(ms);
            date start = now_us();
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", 300));
            # the rest ends after 1000 calls or a second after the limit, which cannot have passed if the whole call
            # took less
            in_time = now_us() - start < milliseconds(ms) + 1s;
            # the wait for a lock raises the exception if the limit was exceeded before: there are fewer blocks then
            entered = p.callFunction("get_entered");
            if (entered) {
                break;
            }
            # again with more time, as the limit ended before the first block
            ms *= 2;
            assertLt(60000, ms, "a block is entered in time");
        }
        assertEq(0, p.callFunction("get_left"));
        assertEq(0, p.callFunction("readers"));
        int calls = p.callFunction("get_calls");
        assertGe(in_time ? min(entered * 5, 500) : 0, calls, sprintf("blocks: %d", entered));
        assertLe(1000, calls);
    }

    nextCallTest() {
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(ExecMode::EM_IR, Forms."function"
            + " sub i() { } sub w() { on_exit { i(); i(); } while (True) { } }", sm);
        for (int i = 0; i < 3; ++i) {
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", depth(ExecMode::EM_IR)));
            assertEq(0, p.callFunction("t", 5), "a call of its own, with its own limit");
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "w");
        }
    }

    backgroundTest() {
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(ExecMode::EM_IR, Forms."function"
            + " sub bg(Queue q, int n) { background sub () { try { q.push(f(n)); } catch (hash<ExceptionInfo> ex) {"
            " q.push(ex.err); } }(); while (True) { } }", sm);
        Queue q();
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("bg", q, depth(ExecMode::EM_IR)));
        assertEq("SANDBOX-TIMEOUT", q.get(Guard), "the other thread of the call");
        # this thread runs code of the host as before
        assertEq(610, fib(15));
    }

    #! the host's code made these numbers of calls, more than the 1000 that do not depend on the time
    /** On a machine so slow that its time can have ended first, at least about 1000 of them

        @param before_ms the time that passed before the limit in any case
    */
    private assertHostCalls(list<int> expected, HostLock h, string label, int before_ms = 0) {
        bool in_time = h.inTime(before_ms);
        list<int> calls = h.getEndlessCalls();
        if (in_time) {
            assertEq(expected, calls, label);
            return;
        }
        assertEq(expected.size(), calls.size(), label + ": slow");
        foreach int n in (calls) {
            assertGe(900, n, label + ": slow");
            assertLe(expected[$#], n, label + ": slow");
        }
    }

    #! Returns the exceptions of a call, first to last
    private static list<hash<ExceptionInfo>> exceptions(Program p, string func, *softlist<auto> args) {
        list<hash<ExceptionInfo>> l = ();
        try {
            p.callFunctionArgs(func, args);
        } catch (hash<ExceptionInfo> ex) {
            for (*hash<ExceptionInfo> e = ex; e; e = e.next) {
                l += e;
            }
        }
        return l;
    }

    callStackTest(ExecMode mode) {
        foreach string cleanup in ("while (True) { }", "throw 'E';", "g();", "int i = 1 / (n - n);") {
            SandboxManager sm();
            Program p = tenant(mode, "sub g() { } sub f(int n) { on_exit { g(); " + cleanup + " } if (n) { f(n - 1); }"
                " else { while (True) { } } }", sm);
            sm.setWallTimeLimit(WallMs);
            # the first report
            list<hash<ExceptionInfo>> l = exceptions(p, "f", 5);
            assertEq(("SANDBOX-TIMEOUT",), (map $1.err, l, $1.callstack), cleanup);
            sm.setWallTimeLimit(0);
            background sub () { usleep(20ms); sm.requestInterrupt(); }();
            l = exceptions(p, "f", 5);
            sm.clearInterrupt();
            assertEq(("PROGRAM-INTERRUPTED",), (map $1.err, l, $1.callstack), cleanup);
        }
        # an interrupt that the code requests of a sandbox of its own gives the exceptions no call stacks again
        {
            SandboxManager sm();
            Program p = tenant(mode, "sub t(ExecMode mode, code interrupt) { SandboxManager own();"
                " Program child(PO_NEW_STYLE); child.setExecMode(mode); child.setSandboxManager(own);"
                " child.parse('sub f(int n, code pass, code own) { on_error { throw \"E\"; } if (n) {"
                " f(n - 1, pass, own); return; } pass(); try { while (True) { } } catch () { own(); } throw \"X\"; }',"
                " 'child'); child.callFunction('f', 20, interrupt, sub () { own.requestInterrupt(); }); }", sm);
            list<hash<ExceptionInfo>> l = exceptions(p, "t", (mode, sub () { sm.requestInterrupt(); }));
            sm.clearInterrupt();
            assertGe(5, l.size());
            assertEq(0, (select l, $1.callstack).size(), "an interrupt of its own");
        }
        # nor in a Program with a sandbox that governs its code alone, inside of the interrupted one
        {
            SandboxManager outer();
            Program op = tenant(mode, "sub t(code c) { c(); }", outer);
            SandboxManager inner();
            Program ip = tenant(mode, "our int stacks = 0; our int errors = 0; sub note(hash<auto> ex) { ++errors;"
                " if (ex.callstack) { ++stacks; } } sub loop() { while (True) { } }"
                " sub t(ExecMode mode, code interrupt) { SandboxManager own(); Program child(PO_NEW_STYLE);"
                " child.setExecMode(mode); child.setSandboxManager(own);"
                " child.parse('sub f() { while (True) { } }', 'child'); interrupt(); try { loop(); } catch"
                " (hash<ExceptionInfo> ex) { note(ex); } "
                + strmul("own.clearInterrupt(); own.requestInterrupt(); try { child.callFunction('f'); } catch"
                    " (hash<ExceptionInfo> ex) { note(ex); } ", 5)
                + "} list<int> sub get() { return (errors, stacks); }", inner);
            HostLock timer();
            exceptions(op, "t", sub () {
                ip.callFunction("t", mode, sub () { outer.requestInterrupt(); });
            });
            bool in_time = timer.inTime(0);
            outer.clearInterrupt();
            list<int> counts = ip.callFunction("get");
            assertEq(1, counts[1], "a sandbox that governs alone");
            # the calls that are left have a second, too, which a slow machine can use up
            if (in_time) {
                assertEq(6, counts[0], "a sandbox that governs alone: errors");
            }
        }
        # an exception before the limit has one
        SandboxManager sm();
        sm.setWallTimeLimit(60000);
        Program p = tenant(mode, "sub t() { throw 'E'; }", sm);
        assertTrue(exists exceptions(p, "t")[0].callstack[0]);
    }

    restTimeTest(ExecMode mode) {
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        # each call takes milliseconds in builtin code
        Program p = tenant(mode, "our int n = 0; our string d = strmul('x', 4000000); sub r(int i) { ++n; SHA512(d);"
            " if (i) { r(i - 1); } } sub t() { on_exit { r(998); } while (True) { } } int sub get() { return n; }", sm);
        date start = now_us();
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "t");
        date elapsed = now_us() - start;
        int n = p.callFunction("get");
        assertGt(0, n);
        # all calls together take longer than the rest
        assertLt(999, n, sprintf("%d calls in %y", n, elapsed));
    }

    #! a trusted build, which is not charged to its caller, does not end the memory limit of the caller
    trustedBuildTest(ExecMode mode) {
        # also when the caller runs in a trusted build itself
        map trustedBuildCase(mode, $1), (False, True);
    }

    private trustedBuildCase(ExecMode mode, bool nested) {
        code run = nested
            ? SandboxManager::createTrustedBuildCall(auto sub (code<auto()> c) { return c(); })
            : auto sub (code<auto()> c) { return c(); };
        SandboxManager sm();
        sm.setMemoryLimit(16 * 1024 * 1024);
        code build = SandboxManager::createTrustedBuildCall(sub () {
            HostLock h();
            h.use();
            # a wait looks for limits as well
            usleep(1us);
        });
        # small values: a large one is refused before it is made, and the use stays below the limit.  No loop after the
        # limit, as its check would end the code
        Program p = tenant(mode, "our int n = 0; our list<auto> l = ();"
            " sub t(code build) { int k = 0; try { while (True) { l += ('x' + ++k); } } catch () { }"
            + strmul(" try { build(); } catch () { } try { r(900); } catch () { }", 20) + " }"
            " sub r(int i) { ++n; if (i) { int half = (i - 1) / 2; r(half); if (i - 1 - half) { r(i - 2 - half); } } }"
            " int sub get() { return n; }", sm);
        try {
            run(auto sub () { return p.callFunction("t", build); });
        } catch (hash<ExceptionInfo> ex) {
            assertEq("SANDBOX-MEMORY-LIMIT", ex.err);
        }
        sm.setMemoryLimit(0);
        int n = p.callFunction("get");
        assertGt(0, n);
        assertLe(1000, n);

        # the time that code of the host has after the limit does not start again with each build
        SandboxManager sm1();
        sm1.setMemoryLimit(16 * 1024 * 1024);
        Program p1 = tenant(mode, "our list<auto> l = (); sub t(object h, code build) { int k = 0;"
            " try { while (True) { l += ('x' + ++k); } } catch () { } h.builds(build); }", sm1);
        HostLock h();
        list<hash<ExceptionInfo>> l = run(auto sub () { return exceptions(p1, "t", (h, build)); });
        sm1.setMemoryLimit(0);
        assertEq("SANDBOX-MEMORY-LIMIT", l[0].err);
        assertEq((), (select l, $1.err == "NOT-STOPPED"));

        if (!nested) {
            return;
        }
        # a sandbox gets no budget for its cleanup in a build, so its code can still create objects: the calls of their
        # destructors are counted.  Without this, there are 2^17 - 1 of them
        SandboxManager sm2();
        sm2.setUncontrolledApiPolicy(True);
        Program p2 = tenant(mode, "our int n = 0; our int d = 0;"
            " class C { destructor() { ++n; if (d < 16) { ++d; on_exit --d; new C(); new C(); } } }"
            " sub t(code run) { run(sub () { try { while (True) { } } catch () { } new C(); }); }"
            " int sub get() { return n; }", sm2);
        sm2.setWallTimeLimit(WallMs);
        try {
            p2.callFunction("t", run);
        } catch (hash<ExceptionInfo> ex) {
            assertEq("SANDBOX-TIMEOUT", ex.err);
        }
        sm2.setWallTimeLimit(0);
        n = p2.callFunction("get");
        assertGt(0, n);
        assertLe(4000, n);
    }

    #! the calls that are left after a limit cannot take more memory than the limit allows
    restMemoryTest(ExecMode mode) {
        const int Limit = 32 * 1024 * 1024;
        foreach string limit in ("SANDBOX-TIMEOUT", "SANDBOX-MEMORY-LIMIT") {
            SandboxManager sm();
            Program p = tenant(mode, "our list<auto> l = (); our int n = 0; our int refused = 0;"
                " sub keep(int i) { ++n; l += (b + i); if (i) { keep(i - 1); } }"
                # not refused by a check of its size
                " our string b = strmul('x', 65000);"
                " sub big(int size) { try { l += strmul('x', size); } catch () { ++refused; } }"
                " sub t(int size) { on_exit { try { big(size); } catch () { } keep(990); }"
                + (limit == "SANDBOX-TIMEOUT" ? " while (True) { } }"
                    : " while (True) { l += strmul('x', 65000) + l.size(); } }")
                + " list<int> sub get() { return (n, refused); }", sm);
            sm.setMemoryLimit(Limit);
            if (limit == "SANDBOX-TIMEOUT") {
                sm.setWallTimeLimit(WallMs);
            }
            assertThrows(limit, \p.callFunction(), ("t", 2 * Limit));
            sm.setWallTimeLimit(0);
            int used = sm.getMemoryUsage();
            sm.setMemoryLimit(0);
            # calls end when the use is more than an eighth over the limit; the strings of the last one come on top
            assertLe(Limit + Limit / 8 + 1024 * 1024, used, limit);
            list<int> rv = p.callFunction("get");
            # the calls would take 64 MB
            assertLt(990, rv[0], limit + ": calls");
            assertGt(0, rv[0], limit + ": calls");
        }
    }

    twoLimitsTest(ExecMode mode) {
        SandboxManager sm();
        sm.setMemoryLimit(2 * 1024 * 1024);
        sm.setWallTimeLimit(2500);
        # the call frees its memory after the first limit, goes on for longer than a rest, and exceeds the second one
        Program p = tenant(mode, "our int n = 0; our list<auto> l = (); sub inc() { ++n; }"
            " our string s = strmul('x', 100000); sub fill() { int i = 0; while (True) { l += (s + ++i); } }"
            " sub t() { try { fill(); } catch (hash<ExceptionInfo> ex) { l = (); n = ex.err == 'SANDBOX-MEMORY-LIMIT'"
            " ? 100 : 0; } on_exit { inc(); inc(); } while (True) { } } int sub get() { return n; }", sm);
        list<hash<ExceptionInfo>> l = exceptions(p, "t");
        assertEq("SANDBOX-TIMEOUT", l[0].err);
        assertTrue(exists l[0].callstack[0], "the first report of the second limit");
        assertEq(102, p.callFunction("get"), "the cleanup code has its rest");
    }

    #! A budget that the cleanup of a sandbox gets after a limit gives the code that caused the limit no new calls
    cleanupBudgetTest(ExecMode mode) {
        SandboxManager sm();
        sm.setUncontrolledApiPolicy(True);
        Program p = tenant(mode, "our int n = 0; our int back = 0; our bool endless = False; sub inc() { ++n; }"
            " sub spend(int depth) { if (depth) { inc(); spend(depth - 1); } }"
            # the host calls this within the second budget: a loop goes on although the first one is used up
            " sub called() { int i = 0; while (i < 10) { ++i; } ++back; }"
            " sub again(code host) { try { spend(50); } catch () { } try { host(); } catch () { } }"
            " sub t(code host) { try { while (endless) { } } catch () { } " + strmul("again(host); ", 40) + "}"
            " list<int> sub get() { return (n, back); } sub reset() { n = back = 0; endless = True; }", sm);
        code host = sub () { p.callFunction("called"); };
        p.callFunction("t", host);
        assertEq((2000, 40), p.callFunction("get"), "without a limit");
        p.callFunction("reset");
        sm.setWallTimeLimit(WallMs);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", host));
        sm.setWallTimeLimit(0);
        list<int> l = p.callFunction("get");
        assertGe(1, l[1], "the second budget was used");
        assertGe(50, l[0], "calls after the limit");
        assertLt(1000, l[0], "one rest of calls, however often the host called the sandbox in between");
    }

    #! Once the budget for the cleanup is used up as well, all cleanups share one rest of calls, and only calls go on
    cleanupBudgetUsedTest(ExecMode mode) {
        SandboxManager sm();
        sm.setUncontrolledApiPolicy(True);
        Program p = tenant(mode, "our hash<string, int> n = {'exit': 0, 'destructor': 0}; our int ran = 0;"
            " our list<int> turns = (); our list<int> waits = (); our int late = 0; our bool endless = False;"
            " our int made = 0; our int released = 0; our list<string> refused = ();"
            " class G { constructor() { ++made; } destructor() { ++released; } }"
            " sub inc(string k) { ++n{k}; }"
            " sub calls(string k, int d) { inc(k); if (d) { calls(k, d - 1); calls(k, d - 1); } }"
            " sub loop() { int i = 0; on_exit { turns += i; } while (True) { ++i; } }"
            " sub wait() { date start = now_us(); on_exit { waits += get_duration_milliseconds(now_us() - start); }"
            " usleep(10s); ++late; }"
            " class C { destructor() { ++ran; if (!endless) { G g(); return; } try { while (True) { } } catch () { }"
            " try { G g(); } catch (hash<ExceptionInfo> ex) { refused += ex.err; }"
            " try { loop(); } catch () { } try { wait(); } catch () { }"
            " try { calls('destructor', 11); } catch () { } } }"
            " our int hran = 0;"
            " class H { destructor() { ++hran; } private { *C c0 = new C(); *C c1 = new C(); *C c2 = new C(); }"
            " end() { try { while (True) { } } catch () { } try { calls('exit', 11); } catch () { }"
            " try { calls('exit', 11); } catch () { } delete self; } }"
            " H sub make() { return new H(); } sub end(H h) { h.end(); }"
            " sub host(code c) { try { while (True) { } } catch () { } c(); }"
            " sub t() { list<C> l = (new C(), new C(), new C());"
            " on_exit { if (endless) { try { calls('exit', 11); } catch () { } } }"
            " on_exit { if (endless) { try { calls('exit', 11); } catch () { } } }"
            " while (endless) { } }"
            " hash<auto> sub get() { return {'n': n, 'ran': ran, 'turns': turns, 'waits': waits, 'late': late,"
            " 'made': made, 'released': released, 'refused': refused, 'hran': hran}; }"
            " sub reset() { ran = 0; hran = 0; endless = True; }", sm);
        p.callFunction("t");
        assertEq({"ran": 3, "made": 3, "released": 3}, p.callFunction("get"){"ran", "made", "released"},
            "without a limit");
        p.callFunction("reset");
        sm.setWallTimeLimit(WallMs);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), "t");
        sm.setWallTimeLimit(0);
        hash<auto> h = p.callFunction("get");
        assertEq(3, h.ran, "each destructor runs");
        # a destructor that runs then creates no object that needs a destructor
        assertEq({"made": 3, "released": 3}, h{"made", "released"}, "objects of the destructors");
        assertEq(("SANDBOX-TIMEOUT", "SANDBOX-TIMEOUT", "SANDBOX-TIMEOUT"), h.refused, "each of them is refused");
        # as many calls as one rest has, however many exit blocks and destructors there are: a rest for each of the two
        # budgets
        foreach string k in ("exit", "destructor") {
            assertGe(1, h.n{k}, k + ": calls after the limit");
            assertLe(1000, h.n{k}, k + ": one rest of calls");
        }
        # the first destructor has calls left for them
        assertGe(1, h.turns.size(), "a call that loops");
        assertLe(1, max(h.turns), "a call that loops ends at once");
        assertGe(1, h.waits.size(), "a call that waits");
        assertLt(5000, max(h.waits), "a call that waits ends at once");
        assertEq(0, h.late, "no wait goes on");

        # the host releases the objects, by itself and called by the sandbox: each destructor enters the Program again
        foreach bool called in ((False, True)) {
            string label = called ? "released by the host in a call of the sandbox" : "released by the host";
            *object o = p.callFunction("make");
            p.callFunction("reset");
            sm.setWallTimeLimit(WallMs);
            code release = sub () { delete o; };
            string err = "none";
            try {
                if (called) {
                    p.callFunction("host", release);
                } else {
                    release();
                }
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
            }
            sm.setWallTimeLimit(0);
            # the destructors handle the exceptions of the limit
            assertEq("none", err, label);
            h = p.callFunction("get");
            assertEq(3, h.ran, label);
            assertEq(h.made, h.released, label);
            assertEq(0, h.late, label);
        }

        # a method of an object deletes the object, so that its sandbox context is in effect already, after it used up
        # the calls that the first budget leaves
        {
            *object o = p.callFunction("make");
            p.callFunction("reset");
            sm.setWallTimeLimit(WallMs);
            try {
                p.callFunction("end", o);
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err, "deleted by a method");
            }
            sm.setWallTimeLimit(0);
            h = p.callFunction("get");
            assertEq(1, h.hran, "deleted by a method");
            assertEq(3, h.ran, "deleted by a method");
            assertEq(h.made, h.released, "deleted by a method");
        }

        # an object that was created before its Program got the sandbox
        {
            Program p0(PO_NEW_STYLE);
            p0.setExecMode(mode);
            p0.parse("our int ran = 0; public class C { destructor() { ++ran; } } our *C c = new C(); our *object h;"
                " sub give(Program q) { q.importClass('C'); } sub set(object o) { h = o; }"
                " sub calls(int d) { if (d) { calls(d - 1); calls(d - 1); } }"
                " sub t() { try { while (True) { } } catch () { } try { calls(11); } catch () { }"
                " try { calls(11); } catch () { } c = NOTHING; h = NOTHING; } int sub get() { return ran; }", "early");
            p0.run();
            # an object of the host whose class inherits the class of the sandbox
            Program q(PO_NEW_STYLE);
            q.setExecMode(mode);
            p0.callFunction("give", q);
            q.parse("class H inherits C { } H sub make() { return new H(); }", "host class");
            p0.callFunction("set", q.callFunction("make"));
            SandboxManager sm0();
            sm0.setUncontrolledApiPolicy(True);
            sm0.setWallTimeLimit(WallMs);
            p0.setSandboxManager(sm0);
            try {
                p0.callFunction("t");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err, "created before the sandbox");
            }
            sm0.setWallTimeLimit(0);
            assertEq(2, p0.callFunction("get"), "created before the sandbox");
        }
    }

    #! An object without provenance that is released at the stack limit after a time limit has its slice of the guard
    cleanupStackTest(ExecMode mode) {
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("Qore library was not built with stack protection support");
        }
        if (PlatformCPU != "x86_64" && PlatformCPU != "aarch64" && PlatformCPU != "arm64") {
            testSkip("no slice of the stack guard for destructors on " + PlatformCPU);
        }
        Program p(PO_NEW_STYLE);
        p.setExecMode(mode);
        p.parse("our int ran = 0; our bool at_end = False; class C { destructor() { ++ran; } } our hash<string, C> h;"
            " sub dive(int n, string k, bool wait) { if (n) { dive(n - 1, k, wait); return; }"
            " try { while (wait) { } } catch () { } at_end = True; remove h{k}; }"
            " hash<auto> sub get() { return {'ran': ran, 'at_end': at_end}; } sub reset() { ran = 0; at_end = False; }"
            " sub make() { map h{'k' + $1} = new C(), xrange(0, 3); }", "at the stack limit");
        p.run();
        # before the Program has the sandbox: the objects have no provenance
        p.callFunction("make");
        SandboxManager sm();
        sm.setUncontrolledApiPolicy(True);
        sm.setMaxStackSize(200000);
        p.setSandboxManager(sm);
        int low = 1;
        int high = 4096;
        while (low + 1 < high) {
            int mid = (low + high) / 2;
            try {
                # the same without the wait and without an object
                p.callFunction("dive", mid, "k9", False);
                low = mid;
            } catch (hash<ExceptionInfo> ex) {
                assertEq("STACK-LIMIT-EXCEEDED", ex.err);
                high = mid;
            }
        }
        assertGt(2, low);
        foreach int i in (xrange(0, 3)) {
            p.callFunction("reset");
            sm.setWallTimeLimit(WallMs);
            try {
                p.callFunction("dive", low - i, "k" + i, True);
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err);
            }
            sm.setWallTimeLimit(0);
            assertEq({"ran": 1, "at_end": True}, p.callFunction("get"), sprintf("%d levels below the limit", i));
        }
    }

    #! The destructors of another sandbox's classes after a limit, when the time of the cleanups is used up as well
    cleanupOtherSandboxTest(ExecMode mode) {
        string src = "class C { destructor() { try { while (True) { } } catch () { } } }"
            " sub t(code c) { { C o(); try { while (True) { } } catch () { } } c(); }";
        SandboxManager sm();
        sm.setUncontrolledApiPolicy(True);
        Program p = tenant(mode, src, sm);

        # code that can still create objects: its destructors have only the calls that are left
        SandboxManager sm1();
        sm1.setUncontrolledApiPolicy(True);
        Program other = tenant(mode, "our int n = 0; our int depth = 0; our bool wait = False;"
            " class D { destructor() { ++n; if (wait) { wait = False; try { while (True) { } } catch () { } }"
            " if (depth < 12) { ++depth; on_exit --depth; new D(); new D(); } } }"
            " sub f() { new D(); } int sub get() { return n; } sub reset() { n = 0; wait = True; }", sm1);
        other.callFunction("f");
        # 2 ** 13 - 1 objects without a limit
        assertEq(8191, other.callFunction("get"));
        other.callFunction("reset");
        sm.setWallTimeLimit(WallMs);
        try {
            p.callFunction("t", sub () { other.callFunction("f"); });
        } catch (hash<ExceptionInfo> ex) {
            assertEq("SANDBOX-TIMEOUT", ex.err);
        }
        sm.setWallTimeLimit(0);
        # the first destructor runs in the time that the cleanups have and uses it up
        assertGe(1, other.callFunction("get"));
        assertLe(4000, other.callFunction("get"));

        # code whose own time has ended: each of its objects is released normally, also in a call of a sandbox without a
        # second budget, whether its own second budget is used up or begins only then
        SandboxManager restricted();
        foreach hash<auto> i in ({"sm": sm, "p": p, "used": True},
            {"sm": restricted, "p": tenant(mode, src, restricted), "used": False}) {
            string label = i.sm.getUncontrolledApiPolicy() ? "called by an open sandbox" : "called by a restricted one";
            SandboxManager sm2();
            sm2.setUncontrolledApiPolicy(True);
            Program ended = tenant(mode, "our int n = 0; our bool end = False; class E { destructor() { ++n; } }"
                " our list<E> l = map new E(), xrange(5000);"
                " class C { destructor() { try { while (True) { } } catch () { } } }"
                " sub f(code c, bool used) { { C o(); } if (used) { C o(); } c(); end = True; l = (); }"
                " int sub get() { return n; } bool sub at_end() { return end; }", sm2);
            i.sm.setWallTimeLimit(WallMs);
            sm2.setWallTimeLimit(WallMs);
            try {
                i.p.callFunction("t", sub () {
                    ended.callFunction("f", sub () { HostCleanupTime time(); }, i.used);
                });
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err, label);
            }
            i.sm.setWallTimeLimit(0);
            sm2.setWallTimeLimit(0);
            assertTrue(ended.callFunction("at_end"), label);
            assertEq(5000, ended.callFunction("get"), label);
        }
    }

    #! True if this test runs under valgrind
    private static bool underValgrind() {
        return is_file("/proc/self/maps") && ReadOnlyFile::readTextFile("/proc/self/maps") =~ /valgrind|vgpreload/;
    }

    #! code that runs within the second budget exceeds another limit for a moment, which gives the host no new calls
    cleanupBudgetOtherLimitTest(ExecMode mode) {
        foreach string other in ("time", "memory") {
            SandboxManager sm();
            sm.setUncontrolledApiPolicy(True);
            Program p = tenant(mode, "our int n = 0; our SandboxManager own(); our Program child(PO_NEW_STYLE);"
                " sub init(ExecMode mode) { own.setWallTimeLimit(100); child.setExecMode(mode);"
                " child.setSandboxManager(own); child.parse('sub f() { while (True) { } }', 'child'); }"
                " sub time() { try { child.callFunction('f'); } catch (hash<ExceptionInfo> ex) {"
                " n += ex.err == 'SANDBOX-TIMEOUT' ? 1 : 0; } }"
                " sub memory() { usleep(100ms); try { string str = strmul('x', 3670016); list<auto> l = (); int i = 0;"
                " while (True) { l += ('x' + ++i); } } catch (hash<ExceptionInfo> ex) {"
                " n += ex.err == 'SANDBOX-MEMORY-LIMIT' ? 1 : 0; } }"
                " sub t(object h, code c) { try { while (True) { } } catch () { } h.countRounds(c, 20); }"
                " int sub get() { return n; }", sm);
            p.callFunction("init", mode);
            if (other == "memory") {
                sm.setMemoryLimit(4 * 1024 * 1024);
            }
            # the second budget has to last for all rounds; valgrind needs more than two seconds for one round
            sm.setWallTimeLimit(underValgrind() ? 15000 : 2500);
            HostLock h();
            string func = other;
            code<nothing()> c = sub () { p.callFunction(func); };
            string err = "none";
            try {
                p.callFunction("t", h, c);
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
            }
            sm.setWallTimeLimit(0);
            sm.setMemoryLimit(0);
            assertGe(1, p.callFunction("get"), other + ": the other limit was exceeded");
            int calls = h.getEndlessCalls()[0];
            # the calls of the first second are not limited; each round takes at least 100 ms
            assertGe(150, calls, other);
            assertLe(11 * 150 + 1000, calls, other + ": one rest of calls after the first second");
            assertEq("SANDBOX-TIMEOUT", err, other);
        }
    }

    #! each existing object is destroyed when two limits of its sandboxes have ended, and the end is certain
    severalBudgetsTest(ExecMode mode) {
        # the deletion of a Program and a destructor of the host in it have limits of one sandbox
        {
            SandboxManager sm();
            sm.setUncontrolledApiPolicy(True);
            Program p(PO_NEW_STYLE);
            p.setExecMode(mode);
            p.setSandboxManager(sm);
            p.importClass("HostEnd");
            p.parse("our list<auto> ends; class E { private { Counter c; } constructor(Counter c) { self.c = c; }"
                " destructor() { c.inc(); } }"
                " sub init(code first, code second) { ends = (new HostEnd(first), new HostEnd(second)); }"
                " list<auto> sub make(Counter c, int n) { return map new E(c), xrange(n); }", "tenant");
            Counter destroyed();
            list<auto> objects = p.callFunction("make", destroyed, 5000);
            *object one = p.callFunction("make", destroyed, 1)[0];
            Queue order();
            code<nothing()> short1 = LimitWait::get(WallMs);
            code<nothing()> short2 = LimitWait::get(WallMs);
            code<nothing()> long1 = LimitWait::get(10 * WallMs);
            code first = sub () {
                order.push("first");
                sm.setWallTimeLimit(WallMs);
            };
            code second = sub () {
                order.push("second");
                # the limit of this destructor ends, then the time for its cleanup, then the limit of the deletion
                short1();
                delete one;
                short2();
                long1();
                objects = ();
                order.push("released");
            };
            p.callFunction("init", first, second);
            sm.setWallTimeLimit(10 * WallMs);
            try {
                delete p;
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err);
            }
            sm.setWallTimeLimit(0);
            assertEq(("first", "second", "released"), (map order.get(Guard), xrange(3)));
            assertEq(5001, destroyed.getCount(), "one sandbox");
        }

        # the deletion of a Program has only a memory limit, and the host sets a time limit while it runs
        {
            SandboxManager sm();
            sm.setUncontrolledApiPolicy(True);
            Program p(PO_NEW_STYLE);
            p.setExecMode(mode);
            p.setSandboxManager(sm);
            p.importClass("HostEnd");
            p.parse("our list<auto> ends; class E { private { Counter c; } constructor(Counter c) { self.c = c; }"
                " destructor() { c.inc(); } }"
                " class W { private { Counter c; code wait; } constructor(Counter c, code wait) { self.c = c;"
                " self.wait = wait; } destructor() { c.inc(); wait(); } }"
                " object sub waiter(Counter c, code wait) { return new W(c, wait); }"
                " sub init(code first, code second, code third) {"
                " ends = (new HostEnd(first), new HostEnd(second), new HostEnd(third)); }"
                " list<auto> sub make(Counter c, int n) { return map new E(c), xrange(n); }", "tenant");
            Counter destroyed();
            list<auto> objects = p.callFunction("make", destroyed, 5000);
            list<auto> others = p.callFunction("make", destroyed, 5000);
            list<auto> last = p.callFunction("make", destroyed, 5000);
            Queue order();
            code<nothing()> short1 = LimitWait::get(4 * WallMs);
            code<nothing()> short2 = LimitWait::get(4 * WallMs);
            *object one = p.callFunction("waiter", destroyed, short1);
            p.callFunction("init", sub () {
                order.push("first");
                sm.setWallTimeLimit(4 * WallMs);
            }, sub () {
                order.push("second");
                # the limit of this destructor ends in that of a sandboxed object, and so the deletion is over as well
                try {
                    delete one;
                } catch () {
                }
                # starts the time for the cleanup, which ends then
                objects = ();
                short2();
                # both have ended: each destructor runs, without being counted
                others = ();
                order.push("released");
            }, sub () {
                last = ();
                order.push("third");
            });
            sm.setMemoryLimit(64 * 1024 * 1024);
            try {
                delete p;
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err);
            }
            sm.setWallTimeLimit(0);
            sm.setMemoryLimit(0);
            assertEq(("first", "second", "released", "third"), (map order.get(Guard), xrange(4)));
            assertEq(15001, destroyed.getCount(), "a time limit that is set while the deletion runs");
        }

        # the code of a Program that sandboxed code created is governed by both sandboxes
        {
            SandboxManager outer();
            outer.setUncontrolledApiPolicy(True);
            SandboxManager inner();
            inner.setUncontrolledApiPolicy(True);
            Program p = tenant(mode, "our *Program child; sub init(ExecMode mode, SandboxManager sm, string src) {"
                " child = new Program(PO_NEW_STYLE); child.setExecMode(mode); child.setSandboxManager(sm);"
                " child.parse(src, 'child'); child.run(); }"
                " sub make(Counter c) { child.callFunction('make', c); }"
                " sub t(Counter c) { child.callFunction('t', c); }"
                " int sub made() { return child.callFunction('get'); }", outer);
            p.callFunction("init", mode, inner, "our int made = 0; class E { private { Counter c; }"
                " constructor(Counter c) { self.c = c; ++made; } destructor() { c.inc(); } }"
                " int sub get() { return made; }"
                " our list<auto> l; sub make(Counter c) { l = map new E(c), xrange(5000); }"
                " sub t(Counter c) { try { while (True) { } } catch () { } try { E e(c); } catch () { } l = ();"
                " try { E e(c); } catch () { } }");
            Counter destroyed();
            p.callFunction("make", destroyed);
            outer.setWallTimeLimit(5 * WallMs);
            inner.setWallTimeLimit(5 * WallMs);
            try {
                p.callFunction("t", destroyed);
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-TIMEOUT", ex.err);
            }
            outer.setWallTimeLimit(0);
            inner.setWallTimeLimit(0);
            int made = p.callFunction("made");
            assertGe(5000, made);
            assertEq(made, destroyed.getCount(), "two sandboxes");
        }
    }

    interruptedThreadsTest(ExecMode mode) {
        SandboxManager sm();
        Program p = tenant(mode, "sub put(Queue q) { q.push(1); } sub t(Counter c, Queue q) { on_exit { put(q);"
            " put(q); } c.dec(); while (True) { } }"
            " sub all(Counter c, Queue q) { on_exit { " + strmul("put(q); ", 2000)
            + "} c.dec(); while (True) { } }", sm);
        Counter running(2);
        Queue calls();
        Queue results();
        code<nothing()> run = sub () {
            results.push(exceptions(p, "t", (running, calls)));
        };
        background run();
        background run();
        running.waitForZero(Guard);
        sm.requestInterrupt();
        for (int i = 0; i < 2; ++i) {
            list<auto> l = results.get(Guard);
            assertEq("PROGRAM-INTERRUPTED", l[0].err);
            assertTrue(exists l[0].callstack[0], "the first report in the thread");
        }
        assertEq(4, calls.size(), "the cleanup code of each thread has a rest");
        # a thread that starts after the interrupt has nothing to clean up
        background sub () {
            Counter c(1);
            for (int i = 0; i < 3; ++i) {
                results.push(exceptions(p, "t", (c, calls))[0].err);
            }
        }();
        for (int i = 0; i < 3; ++i) {
            assertEq("PROGRAM-INTERRUPTED", results.get(Guard));
        }
        assertEq(4, calls.size());
        # only its first report has a call stack
        background sub () {
            map results.push(exists exceptions(p, "put", calls)[0].callstack[0]), xrange(3);
        }();
        assertEq((True, False, False), (map results.get(Guard), xrange(3)));
        sm.clearInterrupt();
        p.callFunction("put", calls);
        assertEq(5, calls.size());

        # the threads do not share the calls: each has all of them
        running.inc();
        running.inc();
        list<Queue> used = (new Queue(), new Queue());
        foreach Queue q in (used) {
            background sub (Queue mine) { results.push(exceptions(p, "all", (running, mine))); }(q);
        }
        running.waitForZero(Guard);
        HostLock timer();
        sm.requestInterrupt();
        map results.get(Guard), xrange(2);
        bool in_time = timer.inTime(0);
        sm.clearInterrupt();
        # 1000 calls, and the threads together would have as many; on a slow machine, the second of the rest can end
        # first
        int least = in_time ? 600 : 0;
        foreach Queue q in (used) {
            assertGt(least, q.size());
            assertLt(1010, q.size());
        }
    }

    #! a Program whose code calls a method of the host's object with code that ends the calling code's time or sandbox
    private static Program starterTenant(ExecMode mode, SandboxManager sm) {
        Program p(PO_NEW_STYLE);
        p.setExecMode(mode);
        p.setSandboxManager(sm);
        p.importClass("HostStarter");
        p.importClass("ReleaseSignal");
        p.parse("class Derived inherits HostStarter { private work(Queue q, ReleaseSignal signal) {"
            " q.push('sandboxed'); } }"
            " sub t(object h, string m, code stop, Queue q) { call_object_method(h, m, stop, q); }"
            " sub own(code stop, Queue q) { stop(); try { background sub () { q.push('ran'); }(); }"
            " catch (hash<ExceptionInfo> ex) { q.push(ex.err); } }"
            " sub given(object h, string kind, code stop, Queue q) { code c = kind == 'closure'"
            " ? sub () { q.push('sandboxed'); } : (kind == 'method' ? \\h.note() : \\f()); if (kind == 'method') {"
            " h.givenArg(stop, q, c); } else { h.given(stop, q, c); } }"
            + SpendSrc + " sub spent(object h, string m, code stop, Queue q) {"
            " call_object_method(h, m, stop, q, sub () { spend(3000); }, sub () { q.push('sandboxed'); }); }"
            " sub f() { } object sub derived() { return new Derived(); }"
            # a reference to a builtin function that the sandboxed code makes, also bound by the host, or the host's own
            " sub builtin(object h, string kind, code stop, Queue q) { if (kind == 'own') { h.givenOwn(stop, q); }"
            " else if (kind == 'bound') { h.givenBound(stop, q, \\now()); } else { h.givenStart(stop, q, \\now()); } }"
            " sub spentBuiltin(object h, string kind, code stop, Queue q) { code use = sub () { spend(3000); };"
            " if (kind == 'bound') { h.spentBound(stop, q, use, \\now()); }"
            " else { h.spentStart(stop, q, use, \\now()); } }"
            # after the memory limit, whose memory stays in use while code of the host runs
            " sub memory(object h, code stop, Queue q) { list<auto> l = (); int i = 0;"
            " try { while (True) { l += ('x' + ++i); } } catch () { } h.host(stop, q); }"
            " sub manyMemory(object h, Queue q) { list<auto> l = (); int i = 0;"
            " try { while (True) { l += ('x' + ++i); } } catch () { } "
            + strmul("try { h.one(q); } catch () { } ", 3000) + "}"
            " sub many(object h, code stop) { stop(); " + strmul("try { h.one(); } catch () { } ", 3000) + "}"
            " sub chain(object h, code stop, Queue q, string kind) { h.chain(stop, q, kind); }"
            " sub waiting(object h, code stop, Queue go, Queue q) { h.waiting(stop, go, q); }"
            " sub inner(Program ip, object h, string m, code stop, Queue q) {"
            " ip.callFunction('t', h, m, stop, q); }", "tenant");
        return p;
    }

    #! what a call left on the queue, in the order in which it was pushed; the exception of the call does not matter
    private static list<auto> started(Program p, string func, list<auto> args, Queue q, int n = 1) {
        try {
            p.callFunctionArgs(func, args);
        } catch (hash<ExceptionInfo> ex) {
        }
        return map q.get(Guard), xrange(n);
    }

    hostThreadTest(ExecMode mode) {
        foreach string limit in ("interrupt", "time", "enclosing") {
            string err = limit == "time" ? "SANDBOX-TIMEOUT" : "PROGRAM-INTERRUPTED";
            SandboxManager sm();
            Program p = starterTenant(mode, sm);
            Program ip = starterTenant(mode, new SandboxManager());
            code<nothing()> stop = sub () { sm.requestInterrupt(); };
            if (limit == "time") {
                stop = LimitWait::get(WallMs);
                sm.setWallTimeLimit(WallMs);
            }
            foreach hash<auto> i in ({"host": "ran", "deferred": "ran", "exhausted": err}.pairIterator()) {
                Queue q();
                HostStarter h();
                list<auto> l = limit == "enclosing"
                    ? started(p, "inner", (ip, h, i.key, stop, q), q)
                    : started(p, "t", (h, i.key, stop, q), q);
                sm.clearInterrupt();
                assertEq((i.value,), l, limit + ": " + i.key);
                assertEq(0, q.size(), limit + ": " + i.key);
            }
            Queue q();
            assertEq((err,), started(p, "own", (stop, q), q), limit + ": started by sandboxed code");
            sm.clearInterrupt();
            assertEq(0, q.size(), limit);
        }
        # sandboxed code in a thread after a time limit: its first call is taken from what is left to this code, and
        # no thread is started if nothing is left
        foreach hash<auto> i in ({
            "given": "sandboxed",
            "spent": "SANDBOX-TIMEOUT",
            "spentInExit": "SANDBOX-TIMEOUT",
        }.pairIterator()) {
            SandboxManager sm();
            Program p = starterTenant(mode, sm);
            code<nothing()> stop = LimitWait::get(WallMs);
            sm.setWallTimeLimit(WallMs);
            Queue q();
            HostStarter h();
            list<auto> l = i.key == "given"
                ? started(p, "given", (h, "closure", stop, q), q)
                : started(p, "spent", (h, i.key, stop, q), q);
            assertEq((i.value,), l, "time: " + i.key);
            assertEq(0, q.size(), "time: " + i.key);
        }
        # code of the host starts a thread after a memory limit
        {
            SandboxManager sm();
            Program p = starterTenant(mode, sm);
            sm.setMemoryLimit(16 * 1024 * 1024);
            Queue q();
            assertEq(("ran",), started(p, "memory", (new HostStarter(), nothing sub () { }, q), q), "memory");
            assertEq(0, q.size(), "memory");
            HostStarter h();
            # at least one of the threads runs
            assertEq(("ran",), started(p, "manyMemory", (h, q), q), "memory: threads started one after the other");
            sm.setMemoryLimit(0);
            assertLe(2000, h.getCount(), "memory: threads started one after the other");
        }
    }

    hostThreadCodeTest(ExecMode mode) {
        SandboxManager sm();
        Program p = starterTenant(mode, sm);
        code<nothing()> stop = sub () { sm.requestInterrupt(); };
        # code that sandboxed code wrote, or a call of the host's code that it chose
        foreach string kind in ("closure", "method", "function") {
            Queue q();
            assertEq(("PROGRAM-INTERRUPTED",), started(p, "given", (new HostStarter(), kind, stop, q), q), kind);
            sm.clearInterrupt();
            assertEq(0, q.size(), kind);
        }
        # a reference to a builtin function: the call enters the sandboxed Program that made it, also behind a binding
        # of the host; the host's own reference to the same function starts
        foreach hash<auto> i in ({
            "made": "PROGRAM-INTERRUPTED",
            "bound": "PROGRAM-INTERRUPTED",
            "own": "started",
        }.pairIterator()) {
            Queue q();
            assertEq((i.value,), started(p, "builtin", (new HostStarter(), i.key, stop, q), q), "builtin: " + i.key);
            sm.clearInterrupt();
            assertEq(0, q.size(), "builtin: " + i.key);
        }
        # the same after a time limit: the start takes a call from what is left to the sandboxed code, and is refused
        # once the sandboxed code has used it up; the host's own reference starts
        foreach hash<auto> i in ({
            "made": "SANDBOX-TIMEOUT",
            "bound": "SANDBOX-TIMEOUT",
            "own": "started",
            "made, not used up": "started",
        }.pairIterator()) {
            SandboxManager tsm();
            Program tp = starterTenant(mode, tsm);
            code<nothing()> ended = LimitWait::get(WallMs);
            tsm.setWallTimeLimit(WallMs);
            Queue q();
            list<auto> l = i.key == "made" || i.key == "bound"
                ? started(tp, "spentBuiltin", (new HostStarter(), i.key, ended, q), q)
                : started(tp, "builtin", (new HostStarter(), i.key == "own" ? "own" : "made", ended, q), q);
            assertEq((i.value,), l, "time: builtin: " + i.key);
            assertEq(0, q.size(), "time: builtin: " + i.key);
        }
        # a method of a derived class: known only in the thread, which ends without having called it
        object h = p.callFunction("derived");
        {
            Queue q();
            assertEq((True,), started(p, "t", (h, "replaced", stop, q), q), "a method of a derived class");
            sm.clearInterrupt();
            assertEq(0, q.size());
        }
        # the method of the host runs, the one that it calls does not
        {
            Queue q();
            assertEq(("ran", "PROGRAM-INTERRUPTED"), started(p, "t", (h, "calls", stop, q), q, 2), "called back");
            sm.clearInterrupt();
            assertEq(0, q.size());
        }
        # without an interrupt, all of them run
        {
            Queue q();
            assertEq(("sandboxed", True), started(p, "t", (h, "replaced", sub () { }, q), q, 2));
        }
    }

    hostThreadShareTest(ExecMode mode) {
        SandboxManager sm();
        Program p = starterTenant(mode, sm);
        code<nothing()> stop = sub () { sm.requestInterrupt(); };
        # each call of the host's code is one of the sandboxed code, also if it starts a thread
        {
            HostStarter h();
            Queue q();
            started(p, "many", (h, stop), q, 0);
            sm.clearInterrupt();
            assertGe(1, h.getCount());
            # the calls that are left before and after the first report
            assertLe(2000, h.getCount(), "threads started one after the other");
        }
        # a thread that starts its successor, which goes on when the starting thread has ended: it would not end if a
        # thread got calls or time of its own
        foreach string kind in ("call", "start in a critical section", "all in a critical section") {
            HostStarter h();
            Queue q();
            assertEq(("PROGRAM-INTERRUPTED",), started(p, "chain", (h, stop, q, kind), q), kind);
            sm.clearInterrupt();
            assertGe(90, h.getCount(), kind);
        }
        # the same after a time limit
        foreach string kind in ("call", "start in a critical section", "all in a critical section") {
            SandboxManager tsm();
            Program tp = starterTenant(mode, tsm);
            code<nothing()> ended = LimitWait::get(WallMs);
            tsm.setWallTimeLimit(WallMs);
            HostStarter h();
            Queue q();
            assertEq(("SANDBOX-TIMEOUT",), started(tp, "chain", (h, ended, q, kind), q), "time: " + kind);
            tsm.setWallTimeLimit(0);
            # the thread that the host's code started and at least one that this thread started or tried to start
            assertGe(2, h.getCount(), "time: " + kind);
        }
        # what a thread shares belongs to one interrupt: after a later one it is a thread that ran before, and takes
        # nothing from the threads that are started then
        {
            HostStarter h();
            Queue go();
            Queue q();
            assertEq(("started",), started(p, "waiting", (h, stop, go, q), q));
            sm.clearInterrupt();
            Queue go2();
            Queue q2();
            assertEq(("started",), started(p, "waiting", (h, stop, go2, q2), q2));
            go.push(5000);
            assertLe(1000, q.get(Guard), "the thread from before the interrupt");
            go2.push(100);
            assertEq(100, q2.get(Guard), "the thread from after the interrupt");
            sm.clearInterrupt();
        }
    }

    caughtInterruptTest(ExecMode mode) {
        SandboxManager sm();
        Program p = tenant(mode, "our int n = 0; sub inc() { ++n; } sub t(Counter c) { c.dec();"
            " try { while (True) { } } catch () { } " + strmul("try { r(100); } catch () { } ", 30) + "}"
            " sub r(int i) { inc(); if (i) { r(i - 1); } } int sub get() { return n; }"
            # the host clears the interrupt while the cleanup code runs
            " sub u(Counter c, code clear) { c.dec(); try { while (True) { } } catch () { } r(10); clear();"
            + strmul(" r(100);", 30) + " }", sm);
        Counter running(1);
        background sub () { running.waitForZero(Guard); sm.requestInterrupt(); }();
        exceptions(p, "t", running);
        sm.clearInterrupt();
        int n = p.callFunction("get");
        # 30 x 202 calls would run without a limit
        assertGt(100, n);
        assertLt(1000, n);
        running.inc();
        background sub () { running.waitForZero(Guard); sm.requestInterrupt(); }();
        p.callFunction("u", running, sub () { sm.clearInterrupt(); });
        assertEq(n + 11 + 30 * 101, p.callFunction("get"), "no limit is left after the interrupt");
    }

    interruptAndMemoryTest(ExecMode mode) {
        # the use goes over the memory limit and back again in each call, which starts the rest of that limit anew
        SandboxManager sm();
        sm.setMemoryLimit(16 * 1024 * 1024);
        Program p = tenant(mode, "our string keep = strmul('x', 12000000); our string b = strmul('y', 2500000);"
            " our *string extra; our int n = 0; sub inc() { ++n; }"
            " sub f(int i) { ++n; extra = NOTHING; try { inc(); } catch () { } extra = b + b;"
            " try { inc(); } catch () { } if (i) { try { f(i - 1); } catch () { } try { f(i - 1); } catch () { } } }"
            " sub t(Counter c) { c.dec(); try { while (True) { } } catch () { } try { f(12); } catch () { }"
            " extra = NOTHING; } int sub get() { return n; }", sm);
        Counter running(1);
        background sub () { running.waitForZero(Guard); sm.requestInterrupt(); }();
        exceptions(p, "t", running);
        sm.clearInterrupt();
        # 3 x 2^13 calls would run without a common limit
        int n = p.callFunction("get");
        assertLe(1000, n);
        assertGt(0, n);
    }

    enclosingInterruptTest(ExecMode mode) {
        # the code of a Program with a sandbox of its own, called by the code of another sandbox: an interrupt of that
        # one ends it as well, and the calls that are left are counted as for an interrupt of its own sandbox
        string inner_src = Next + " our int n = 0; sub f(int i) { ++n; if (i) { try { f(i - 1); } catch () { }"
            " try { f(i - 1); } catch () { } } } sub t(Counter c) { c.dec(); try { while (True) { } } catch () { }"
            " try { f(13); } catch () { } } int sub get() { return n; }"
            " sub u(object h, code pass) { h.work(sub () { pass(); }); next(); }";
        string outer_src = "sub t(code c) { c(); for (int i = 0; i < 2; ++i) { } }"
            " sub u(code c, object h, code pass) { c(h, pass); }";
        foreach string first in ("the outer one", "both", "the inner one first") {
            string who = first;
            SandboxManager inner();
            Program ip = tenant(mode, inner_src, inner);
            SandboxManager outer();
            Program op = tenant(mode, outer_src, outer);
            Counter running(1);
            Counter requested(1);
            background sub () {
                on_exit requested.dec();
                running.waitForZero(Guard);
                if (who == "the inner one first") {
                    inner.requestInterrupt();
                }
                outer.requestInterrupt();
                if (who == "both") {
                    inner.requestInterrupt();
                }
            }();
            HostLock timer();
            list<hash<ExceptionInfo>> l = exceptions(op, "t", sub () {
                ip.callFunction("t", running);
                # the calls that are left can be used up before the outer sandbox is interrupted
                requested.waitForZero(Guard);
            });
            bool in_time = timer.inTime(0);
            assertEq("PROGRAM-INTERRUPTED", l[0].err, who);
            requested.waitForZero(Guard);
            inner.clearInterrupt();
            int n = ip.callFunction("get");
            # 2 ** 14 calls would run without a limit
            # the calls that are left have a second, too, which a slow machine can use up
            if (in_time) {
                assertGt(100, n, who + ": some calls ran");
            }
            assertLe(1000, n, who);
            # another caller of the inner Program has no limit while the outer sandbox is interrupted
            ip.callFunction("f", 11);
            assertEq(n + 4095, ip.callFunction("get"), who + ": another caller");
            # no limit is left once the interrupt is cleared
            outer.clearInterrupt();
            op.callFunction("t", sub () { ip.callFunction("f", 11); });
            assertEq(n + 8190, ip.callFunction("get"), who + ": after the interrupt");
        }

        # code of the host that the inner code calls goes on
        SandboxManager inner();
        Program ip = tenant(mode, inner_src, inner);
        SandboxManager outer();
        Program op = tenant(mode, outer_src, outer);
        HostLock h();
        list<hash<ExceptionInfo>> l = exceptions(op, "u", (sub (object lock, code pass) {
            ip.callFunction("u", lock, pass);
        }, h, sub () { outer.requestInterrupt(); }));
        outer.clearInterrupt();
        assertEq({"held": 0, "works": 1}, {"held": h.held(), "works": h.getWorks()}, "the code of the host goes on");
        assertEq("PROGRAM-INTERRUPTED", l[0].err, "the next call of the inner code reports the interrupt");
    }

    ownInterruptTest(ExecMode mode) {
        # sandboxed code interrupts a sandbox of its own again and again, which starts the rest of that one anew; the
        # order in which the sandboxes are found depends on their addresses, so there are several, some of them in
        # the memory of objects that were created before the sandbox of the code
        list<SandboxManager> before = map new SandboxManager(), xrange(0, 3);
        SandboxManager sm();
        remove before;
        Program p = tenant(mode, "our list<SandboxManager> managers = (); our list<Program> children = ();"
            " sub init(ExecMode mode, string src) { SandboxManager m(); managers += m; Program c(PO_NEW_STYLE);"
            " c.setExecMode(mode); c.setSandboxManager(m); c.parse(src, 'child'); c.run(); children += c; }"
            " sub t(int i, Counter running) { SandboxManager m = managers[i]; children[i].callFunction('t', running,"
            " sub () { m.clearInterrupt(); m.requestInterrupt(); }); }"
            " int sub get(int i) { managers[i].clearInterrupt(); return children[i].callFunction('get'); }", sm);
        for (int i = 0; i < 8; ++i) {
            p.callFunction("init", mode, "our int n = 0; sub f(int i, code again) { if (!(++n % 200)) {"
                " try { again(); } catch () { } } if (i) { try { f(i - 1, again); } catch () { }"
                " try { f(i - 1, again); } catch () { } } }"
                " sub t(Counter c, code again) { c.dec(); try { while (True) { } } catch () { }"
                " try { f(13, again); } catch () { } } int sub get() { return n; }");
            Counter running(1);
            background sub () { running.waitForZero(Guard); sm.requestInterrupt(); }();
            HostLock timer();
            exceptions(p, "t", (i, running));
            bool in_time = timer.inTime(0);
            sm.clearInterrupt();
            int n = p.callFunction("get", i);
            if (in_time) {
                assertGt(100, n, "some calls ran");
            }
            assertLe(1000, n);
        }
    }

    ownMemoryTest(ExecMode mode) {
        # each call of a sandbox of its own that exceeds a memory limit has a rest of its own, but the memory limit of
        # the sandboxed code that makes the calls is exceeded as well
        SandboxManager sm();
        sm.setMemoryLimit(32 * 1024 * 1024);
        SandboxManager own();
        own.setMemoryLimit(1024 * 1024);
        Program child = tenant(mode, "our int n = 0; our list<auto> l = (); sub f(int i) { ++n; if (i) { f(i - 1); } }"
            " sub t(string s) { l = (s + 'a', s + 'b', s + 'c'); try { f(1); } catch () { }"
            " try { f(400); } catch () { } l = (); } int sub get() { return n; }", own);
        Program p = tenant(mode, "our list<auto> l = (); sub t(code c) { int i = 0;"
            " try { while (True) { l += ('x' + ++i); } } catch () { }"
            + strmul(" try { c(); } catch () { }", 20) + " l = (); }", sm);
        string s = strmul("x", 400000);
        exceptions(p, "t", sub () { child.callFunction("t", s); });
        # 20 x 401 calls would run without a common limit
        assertLe(1000, child.callFunction("get"));
        # alone, each call has its rest: 2 calls that do not report the limit, and 401 calls
        for (int i = 0; i < 3; ++i) {
            int n = child.callFunction("get");
            child.callFunction("t", s);
            assertEq(n + 403, child.callFunction("get"));
        }
    }

    hostManyTest(ExecMode mode) {
        foreach string limit in ("time", "interrupt") {
            SandboxManager sm();
            Program p = tenant(mode, "sub t(object h, string m, int n, Counter running, bool go = True) {"
                " call_object_method(h, m, n, sub () { running.dec(); while (go) { } }); }", sm);
            HostLock h();
            bool slow = h.isSlow();
            foreach hash<auto> c in ({"useMany": 2500, "useDeep": 400}.pairIterator()) {
                int before_ms = 0;
                if (limit == "time") {
                    # the limit is exceeded in the callback, also on a slow machine
                    Counter once(1);
                    date start = now_us();
                    p.callFunction("t", h, c.key, c.value, once, False);
                    before_ms = WallMs + 10 * (now_us() - start).durationMilliseconds();
                    sm.setWallTimeLimit(before_ms);
                }
                on_exit sm.setWallTimeLimit(0);
                # the code of the host has everything to release when the interrupt comes
                Counter running(1);
                if (limit == "interrupt") {
                    background sub () { running.waitForZero(Guard); sm.requestInterrupt(); }();
                }
                HostLock timer();
                assertThrows(limit == "time" ? "SANDBOX-TIMEOUT" : "PROGRAM-INTERRUPTED", \p.callFunction(),
                    ("t", h, c.key, c.value, running));
                bool in_time = timer.inTime(before_ms);
                sm.clearInterrupt();
                if (slow || !in_time) {
                    # 1000 calls: two for each lock of useMany(), four for each level of useDeep()
                    assertLe(c.key == "useMany" ? 2000 : 160, h.held(), limit + ": " + c.key + ": slow");
                    h.releaseAll();
                } else {
                    assertEq(0, h.held(), limit + ": " + c.key);
                }
            }
        }
        # an interrupt that comes during the exit block: its calls are made, but not for any time
        foreach *int n in ((2500, NOTHING)) {
            SandboxManager sm();
            Program p = tenant(mode, "our int n = 0; sub t(object h, Counter running, Counter requested, *int calls) {"
                " h.useInterrupted(running, requested, sub () { ++n; while (True) { } }, calls); while (True) { } }"
                " int sub get() { return n; }", sm);
            HostLock h();
            Counter running(1);
            Counter requested(1);
            background sub () {
                on_exit requested.dec();
                running.waitForZero(Guard);
                sm.requestInterrupt();
            }();
            assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), ("t", h, running, requested, n));
            sm.clearInterrupt();
            string desc = "interrupted exit block: " + (n ?? "endless");
            assertEq(0, h.held(), desc);
            assertEq(("PROGRAM-INTERRUPTED",), h.getErrors(), desc);
            assertLe(1, p.callFunction("get"), desc);
            int calls = h.getEndlessCalls()[0] ?? 0;
            if (n) {
                assertEq(n, calls, desc);
            } else {
                assertGt(0, calls, desc);
            }
        }
        # the code of the host ends some time after the limit
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(mode, "sub t(object h) { h.useEndless(); }", sm);
        HostLock h();
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", h));
        assertEq(0, h.held(), "endless");
        # the sandboxed code cannot start the time of the host's code anew: not by calling it again, nor in a new
        # thread, nor from a sandbox of its own
        foreach string limit in ("time", "interrupt", "memory") {
            SandboxManager sm1();
            HostLock h1();
            Program p1 = tenant(mode, "our auto d; our SandboxManager own(); our Program child(PO_NEW_STYLE);"
                " sub init(ExecMode mode) { child.setExecMode(mode); child.setSandboxManager(own);"
                " child.parse('sub t(object h) { h.countEndless(); }', 'child'); }"
                " sub again(object h) { own.clearInterrupt(); own.requestInterrupt(); own.clearInterrupt();"
                " child.callFunction('t', h); }"
                " sub t(Counter c, object h, *code big) { c.dec(); try { if (big) {"
                " d = big(16 * 1024 * 1024 + 200000); } else { while (True) { } } }"
                " catch () { } try { h.countEndless(); } catch () { }"
                + strmul(" try { h.countEndless(); } catch () { } try { background h.countEndless(); } catch () { }"
                " try { again(h); } catch () { }", 3) + " }", sm1);
            p1.callFunction("init", mode);
            if (limit == "time") {
                sm1.setWallTimeLimit(WallMs);
            } else if (limit == "memory") {
                sm1.setMemoryLimit(16 * 1024 * 1024);
            }
            Counter running(1);
            if (limit == "interrupt") {
                background sub () { running.waitForZero(Guard); sm1.requestInterrupt(); }();
            }
            exceptions(p1, "t", (running, h1, limit == "memory" ? getBig(sm1) : NOTHING));
            # the threads end before the Program is deleted
            delete p1;
            sm1.clearInterrupt();
            # how many calls the time is enough for depends on the machine and on the other threads
            list<int> calls = h1.getEndlessCalls();
            assertGt(0, calls[0], limit + ": the code of the host made calls");
            assertLe(1, (select calls, $1 > 2000).size(), limit + ": the time of the host's code");
            assertEq(0, h1.held(), limit + ": all threads");
        }
        # a thread that ran before the limit and meets it later, also without an allocation of its own: the time after a
        # limit ends for all threads together, and each thread that ran before an interrupt has the time at most once
        foreach list<auto> i in (("time", 0, False), ("interrupt", 1, False), ("memory", 0, True),
                ("memory", 0, False)) {
            string limit = i[0];
            SandboxManager sm1();
            HostLock h1();
            Program p1 = tenant(mode, "our auto d; sub next() { }"
                " sub t(Counter c, object h, *code big, Counter ready, Counter found, Counter ended, bool alloc) {"
                " background h.countLate(ready, found, ended, alloc); on_exit found.dec();"
                " ready.waitForZero(); c.dec();"
                " try { if (big) { d = big(16 * 1024 * 1024 + 200000); } else { while (True) { } } } catch () { }"
                " try { next(); } catch () { } }", sm1);
            if (limit == "time") {
                sm1.setWallTimeLimit(WallMs);
            } else if (limit == "memory") {
                sm1.setMemoryLimit(16 * 1024 * 1024);
            }
            Counter running(1);
            if (limit == "interrupt") {
                background sub () { running.waitForZero(Guard); sm1.requestInterrupt(); }();
            }
            Counter ready(1);
            Counter found(1);
            Counter ended(1);
            exceptions(p1, "t", (running, h1, limit == "memory" ? getBig(sm1) : NOTHING, ready, found, ended,
                i[2]));
            # the Program keeps its memory until the thread has met the limit
            assertEq(0, ended.waitForZero(Guard), sprintf("%s, allocation %y", limit, i[2]));
            delete p1;
            sm1.clearInterrupt();
            assertLe(i[1], h1.longCalls(), sprintf("%s, allocation %y: the time of a thread that ran before", limit,
                i[2]));
        }
    }

    hostCleanupTest(ExecMode mode) {
        foreach string kind in ("time", "interrupt") {
            string limit = kind;
            SandboxManager sm();
            if (limit == "time") {
                sm.setWallTimeLimit(WallMs);
            }
            Program p = tenant(mode, SpendSrc
                + " sub stop() { try { while (True) { } } catch () { } }"
                # the code that the host calls back uses up the calls
                " sub back(object h) { h.call(sub () { stop(); spend(2000); }); }"
                # the code uses up its calls but for a few, and calls the host
                " sub last(object h, int n) { stop(); spend(n); h.use(); }"
                " sub long(object h) { stop(); h.useLong(); }"
                # the last reference to an object of the host is released without a call
                " sub first(Queue q, code over) { auto o = q.get(); over(); o = NOTHING; }"
                " sub release(Queue q, code over) { auto o = q.get(); over(); stop();"
                " try { spend(2000); } catch () { } }", sm);
            auto run = sub (string func, *softlist<auto> args) {
                Counter running(1);
                if (limit == "interrupt" && !inlist(func, ("first", "release"))) {
                    background sub () { running.waitForZero(Guard); usleep(5ms); sm.requestInterrupt(); }();
                }
                running.dec();
                # an exception or none, depending on what is left
                try {
                    p.callFunctionArgs(func, args);
                } catch (hash<ExceptionInfo> ex) {
                    assertTrue(inlist(ex.err, ("SANDBOX-TIMEOUT", "PROGRAM-INTERRUPTED")), ex.err);
                }
                sm.clearInterrupt();
            };
            HostLock h();
            run("back", h);
            assertEq(0, h.held(), limit + ": callback");
            for (int n = 985; n < 1003; ++n) {
                run("last", (h, n));
                assertEq(0, h.held(), sprintf("%s: after %d calls", limit, n));
            }
            run("long", h);
            assertEq(0, h.held(), limit + ": more calls than are left");
            Counter released();
            Queue q();
            # the limit is exceeded once the code has the object, also on a slow machine
            int ms = WallMs;
            code over = sub () { sm.requestInterrupt(); };
            if (limit == "time") {
                sm.setWallTimeLimit(0);
                q.push(True);
                date start = now_us();
                p.callFunction("first", q, sub () { });
                ms += 10 * (now_us() - start).durationMilliseconds();
                sm.setWallTimeLimit(ms);
                over = LimitWait::get(ms);
            }
            # runs the code with an object, again with more time if the limit ended before the code took the object
            auto take = sub (string func) {
                q.push(new HostGuard(h, released));
                run(func, (q, over));
                while (q.size()) {
                    assertEq("time", limit, func + ": the object is taken");
                    ms *= 2;
                    assertLt(60000, ms, func + ": the object is taken in time");
                    sm.setWallTimeLimit(ms);
                    over = LimitWait::get(ms);
                    run(func, (q, over));
                }
            };
            take("release");
            assertEq(1, released.getCount(), limit + ": destructor");
            assertEq(0, h.held(), limit + ": lock released by a destructor");
            # the destructor is the first code that runs after the limit
            take("first");
            assertEq(2, released.getCount(), limit + ": destructor first");
            assertEq(0, h.held(), limit + ": lock released by a destructor first");
        }
    }

    #! returns code of the host that gives sandboxed code a string with which it exceeds its memory limit of 16 MiB
    /** Sandboxed code cannot make a large string itself when it would exceed the limit: the operation is refused.  The
        lower limit is noticed when it is set, and again when memory is allocated after the change
    */
    private static code getBig(SandboxManager sm) {
        return string sub (int size) {
            sm.setMemoryLimit(256 * 1024 * 1024);
            string rv = strmul("x", size);
            sm.setMemoryLimit(16 * 1024 * 1024);
            list<int> l = (map $1, xrange(1, 100000));
            return rv;
        };
    }

    #! a limit is exceeded in a callback that returns: the next call is the one of the host that releases the lock
    hostFirstTest(ExecMode mode) {
        string src = Next + " sub t(object h, code pass) { h.work(sub () { pass(); }); next(); }";
        {
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            # the limit is exceeded in the callback, also on a slow machine
            date start = now_us();
            HostLock first();
            p.callFunction("t", first, sub () { });
            int ms = WallMs + 10 * (now_us() - start).durationMilliseconds();
            sm.setWallTimeLimit(ms);
            checkHostFirst("SANDBOX-TIMEOUT", p, LimitWait::get(ms));
        }
        {
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            checkHostFirst("PROGRAM-INTERRUPTED", p, sub () { sm.requestInterrupt(); });
            sm.clearInterrupt();
        }
        # an interrupt of another sandbox, pending for longer than the time of the host's code, does not start that time
        {
            SandboxManager other();
            Program other_pgm = tenant(mode, Next + " sub t() { next(); }", other);
            other.requestInterrupt();
            on_exit other.clearInterrupt();
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            checkHostFirst("PROGRAM-INTERRUPTED", p, sub () { usleep(1200ms); sm.requestInterrupt(); });
            sm.clearInterrupt();
            assertThrows("PROGRAM-INTERRUPTED", \other_pgm.callFunction(), "t");
        }
        # the sandboxed code interrupts a sandbox of its own, over and over
        {
            SandboxManager sm();
            Program p = tenant(mode, "sub init(ExecMode mode, object h) { SandboxManager own();"
                " Program child(PO_NEW_STYLE); child.setExecMode(mode); child.setSandboxManager(own);"
                " child.parse('sub t(object h, code pass) { h.work(sub () { pass(); }); }', 'child');"
                " foreach int i in (xrange(3)) { child.callFunction('t', h, sub () { own.requestInterrupt(); });"
                " own.clearInterrupt(); } }", sm);
            HostLock h();
            p.callFunction("init", mode, h);
            assertEq({"held": 0, "works": 3}, {"held": h.held(), "works": h.getWorks()}, "a sandbox of its own");
        }
        # the time of the host's code ends without a report as well
        {
            SandboxManager sm();
            Program p = tenant(mode, "sub t(object h, code pass) { h.workEndless(sub () { pass(); }); }", sm);
            HostLock h();
            assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), ("t", h, sub () { sm.requestInterrupt(); }));
            assertEq(0, h.held(), "endless");
            sm.clearInterrupt();
        }
        # the time and the calls for the cleanup are given once, not to each level of it: while the time lasts, the
        # calls of the cleanup are not counted
        {
            SandboxManager sm();
            Program p = tenant(mode, "sub t(object h, code pass) { h.workCleanup(sub () { pass(); }); }", sm);
            HostLock h();
            date start = now_us();
            assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), ("t", h, sub () { sm.requestInterrupt(); }));
            sm.clearInterrupt();
            int ms = (now_us() - start).durationMilliseconds();
            list<int> calls = h.getEndlessCalls();
            assertGt(1000, calls[0], "calls of the inner cleanup");
            assertEq(0, calls[1], "calls of the outer cleanup");
            assertGe(4900, ms, "the inner cleanup has its time");
            # the cleanup has its last calls after its time, which take long on a slow machine; that the outer cleanup
            # made no call says there that it had no time
            if (!h.isSlow()) {
                assertLt(9000, ms, "there is no second time");
            }
        }
        # a memory limit, which the callback exceeds with its last operation
        {
            SandboxManager sm();
            sm.setMemoryLimit(16 * 1024 * 1024);
            Program p = tenant(mode, "our auto d; " + Next + " sub t(object h, code big) {"
                " h.work(sub () { d = big(16 * 1024 * 1024 + 200000); }); next(); } sub c() { d = NOTHING; }", sm);
            checkHostFirst("SANDBOX-MEMORY-LIMIT", p, getBig(sm));
            sm.setMemoryLimit(0);
            p.callFunction("c");
        }
    }

    #! the first call after a limit is exceeded is the one that releases a lock: it is made, whoever makes it
    firstCleanupTest(ExecMode mode) {
        hash<string, string> forms = {
            "on_exit": "h.hold(); on_exit h.release(); pass();",
            "function": "h.hold(); on_exit unlock(h); pass();",
            "no handler": "h.hold(); pass(); h.release();",
            "nested": "h.hold(); on_exit { on_exit unlock(h); h.work(sub () { }); } pass();",
        };
        foreach string err in ("PROGRAM-INTERRUPTED", "SANDBOX-TIMEOUT", "SANDBOX-MEMORY-LIMIT") {
            foreach hash<auto> form in (forms.pairIterator()) {
                string desc = err + ": " + form.key;
                SandboxManager sm();
                Program p = tenant(mode, "our auto d; " + Next + " sub unlock(object h) { h.release(); }"
                    " sub t(object h, code pass) { " + form.value + " }"
                    " sub t2(object h, code pass) { t(h, pass); next(); }", sm);
                code pass;
                switch (err) {
                    case "PROGRAM-INTERRUPTED":
                        pass = sub () { sm.requestInterrupt(); };
                        break;
                    case "SANDBOX-TIMEOUT":
                        sm.setWallTimeLimit(WallMs);
                        pass = LimitWait::get(WallMs);
                        break;
                    default:
                        sm.setMemoryLimit(16 * 1024 * 1024);
                        pass = sub () { p.setGlobalVarValue("d", getBig(sm)(16 * 1024 * 1024 + 200000)); };
                        break;
                }
                HostLock h();
                assertThrows(err, \p.callFunction(), ("t2", h, pass), desc);
                assertEq(0, h.held(), desc);
                sm.clearInterrupt();
            }
        }
    }

    #! the cancel and error callbacks of the host's pool are cleanup of the host
    /** They have calls of their own, also when the task got none, and also longer after a time limit than the time that
        the code of the host has; those of the sandboxed code have none.  An endless one ends: at once after its 1000
        calls if that time is over, otherwise with it; for an interrupt the time starts when the thread finds it

        @param slow_start with a time limit: the worker needs longer than the limit before it calls the task, so that
        the time of the worker's own call of the Program has ended as well; this gives the task no calls
    */
    private poolCallbackTest(ExecMode mode, string limit, bool cancel, bool endless = False,
            bool slow_start = False) {
        HostLock h();
        SandboxManager sm();
        code pass = sub () { sm.requestInterrupt(); };
        if (limit == "time") {
            sm.setWallTimeLimit(WallMs);
            pass = LimitWait::get(WallMs);
        }
        Program p = tenant(mode, "our int calls = 0; sub f() { ++calls; } sub t(ThreadPool pool, code pass) {"
            " pass(); try { while (True) { } } catch () { } pool.submit(sub () { f(); }, sub () { f(); }); }",
            sm);
        if (slow_start) {
            p.setThreadInit(LimitWait::get(WallMs));
        }
        ThreadPool pool(1);
        Queue errors();
        Queue canceled();
        pool.setTaskCancelCallback(sub (code task, auto data) {
            on_exit canceled.push(True);
            endless ? h.countEndless() : h.countCalls(500);
        });
        pool.setTaskErrorCallback(*bool sub (code task, auto data, hash<ExceptionInfo> ex) {
            errors.push(ex.err);
            endless ? h.countEndless() : h.countCalls(500);
            return True;
        });
        Queue busy();
        Queue gate();
        pool.submit(sub () {
            busy.push(True);
            gate.get(Guard);
            # the only worker deletes the pool while the other task is queued
            if (cancel) {
                delete pool;
            }
        });
        busy.get(Guard);
        string err = limit == "time" ? "SANDBOX-TIMEOUT" : "PROGRAM-INTERRUPTED";
        try {
            p.callFunction("t", pool, pass);
        } catch (hash<ExceptionInfo> ex) {
            assertEq(err, ex.err);
        }
        # longer than the time that the code of the sandbox and of the host has after a limit
        h.pause();
        gate.push(True);
        if (cancel) {
            canceled.get(Guard);
        } else {
            pool.stopWait();
            assertEq(err, errors.get(Guard));
        }
        list<int> calls = h.getEndlessCalls();
        if (endless) {
            assertEq(1, calls.size(), limit);
            assertGe(900, calls[0], sprintf("%s, canceled: %y, endless", limit, cancel));
            if (limit == "time") {
                assertLe(1100, calls[0], sprintf("%s, canceled: %y, endless", limit, cancel));
            }
        } else {
            assertEq((500,), calls, sprintf("%s, canceled: %y", limit, cancel));
        }
        assertEq(0, errors.size(), limit);
        sm.clearInterrupt();
        assertEq(0, p.getGlobalVariable("calls"), sprintf("%s, slow start: %y", limit, slow_start));
    }

    #! a task that was submitted before an interrupt runs until it is reported; tasks do not get more calls by tasks
    taskTest(ExecMode mode) {
        const int Many = 20000;
        const string Src = "sub start(ThreadPool pool, Queue q) { pool.submit(sub () { try { q.push('entered');"
            " while (True) { } } catch (hash<ExceptionInfo> ex) { q.push(ex.err); } }); }"
            " sub f(ThreadPool pool, Counter c, int many) { c.inc(); if (c.getCount() < many) {"
            " pool.submit(sub () { f(pool, c, many); }); pool.submit(sub () { f(pool, c, many); }); } }"
            " sub t(ThreadPool pool, Counter c, int many, code pass) { pass(); f(pool, c, many); }";
        {
            SandboxManager sm();
            Program p = tenant(mode, Src, sm);
            ThreadPool pool(1);
            Queue gate();
            Queue busy();
            pool.submit(sub () { busy.push(True); gate.get(Guard); });
            busy.get(Guard);
            Queue q();
            p.callFunction("start", pool, q);
            sm.requestInterrupt();
            gate.push(True);
            assertEq("entered", q.get(Guard), "submitted before the interrupt");
            assertEq("PROGRAM-INTERRUPTED", q.get(Guard));
            pool.stopWait();
            sm.clearInterrupt();
        }
        # a task that is started after the interrupt does not run, also on a thread that is older
        {
            SandboxManager sm();
            Program p = tenant(mode, "sub t(ThreadPool pool, Queue q, code pass) { pass();"
                " pool.submit(sub () { q.push('ran'); }); }", sm);
            ThreadPool pool(1);
            Queue q();
            pool.submit(sub () { q.push("host"); });
            assertEq("host", q.get(Guard));
            p.callFunction("t", pool, q, sub () { sm.requestInterrupt(); });
            pool.stopWait();
            sm.clearInterrupt();
            assertEq(0, q.size(), "started after the interrupt");
        }
        # what the code of one sandbox did on a thread of a pool does not count for that of another one: its cleanup has
        # the time of the host's code
        {
            ThreadPool pool(1);
            HostLock h();
            string src = "sub t(ThreadPool pool, code c) { on_exit pool.submit(c); while (True) { } }"
                " sub t2(ThreadPool pool, object h, Queue q) { pool.submit(sub () {"
                " try { while (True) { } } catch () { } try { h.countCalls(1100); } catch () { }"
                " q.push(True); }); while (True) { } }";
            SandboxManager sm();
            sm.setWallTimeLimit(WallMs);
            Program p = tenant(mode, src, sm);
            Queue q();
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t2", pool, h, q));
            q.get(Guard);
            assertHostCalls((1100,), h, "the first sandbox", WallMs);
            # longer than the time of the host's code
            usleep(1100ms);
            SandboxManager sm2();
            sm2.setWallTimeLimit(WallMs);
            Program p2 = tenant(mode, src, sm2);
            assertThrows("SANDBOX-TIMEOUT", \p2.callFunction(), ("t", pool, sub () { h.countCalls(1100); }));
            pool.stopWait();
            assertHostCalls((1100,), h, "the second sandbox", 1100 + WallMs);
        }
        foreach string err in ("PROGRAM-INTERRUPTED", "SANDBOX-TIMEOUT", "SANDBOX-ERROR") {
            SandboxManager sm();
            code pass = sub () { };
            if (err == "PROGRAM-INTERRUPTED") {
                pass = sub () { sm.requestInterrupt(); };
            } else {
                sm.setWallTimeLimit(WallMs);
                if (err == "SANDBOX-TIMEOUT") {
                    pass = LimitWait::get(WallMs);
                } else if (!Option::HAVE_LIBRARY_DEBUGGING) {
                    continue;
                }
            }
            Program p = tenant(mode, Src, sm);
            ThreadPool pool(4);
            Counter c();
            try {
                if (err == "SANDBOX-ERROR") {
                    # the limits of the call cannot be enforced
                    # debug-builtin-guard: the case is skipped above without Option::HAVE_LIBRARY_DEBUGGING
                    call_function("dbg_sandbox_fail_next_budgets", 1);
                }
                on_exit if (err == "SANDBOX-ERROR") {
                    # debug-builtin-guard: the case is skipped above without Option::HAVE_LIBRARY_DEBUGGING
                    call_function("dbg_sandbox_fail_next_budgets", 0);
                }
                p.callFunction("t", pool, c, Many, pass);
            } catch (hash<ExceptionInfo> ex) {
                assertEq(err, ex.err);
            }
            pool.stopWait();
            sm.clearInterrupt();
            # before and after the report, and those that ran before the limit was found
            assertLe(2010, c.getCount(), err);
        }
        # the task that raises the exception, and then the one that is canceled
        foreach bool cancel in (False, True) {
            map poolCallbackTest(mode, $1, cancel), ("interrupt", "time");
            # they end as well
            map poolCallbackTest(mode, $1, cancel, True), ("interrupt", "time");
        }
        poolCallbackTest(mode, "time", False, False, True);
        # each task that is code of the host is a call that the sandboxed code pays for, as when it calls it itself
        foreach string limit in ("time", "stack", "memory", "interrupt") {
            SandboxManager sm();
            code big = sub () { };
            if (limit == "time") {
                sm.setWallTimeLimit(WallMs);
            } else if (limit == "stack") {
                # each thread applies the stack limit as well
                sm.setWallTimeLimit(WallMs);
                sm.setMaxStackSize(1024 * 1024);
            } else if (limit == "memory") {
                sm.setMemoryLimit(16 * 1024 * 1024);
                big = getBig(sm);
            }
            Program p = tenant(mode, "our auto x; our bool submitted = False;"
                " sub t(ThreadPool pool, code c, code stop) { x = stop();"
                " try { while (True) { } } catch () { }"
                # an operator over at least 100 elements raises the exception for the limit
                " map (map pool.submit(c), xrange(0, 50)), xrange(0, 60); submitted = True; }", sm);
            ThreadPool pool(4);
            # the tasks that are refused raise the exception for the limit
            Counter refused();
            pool.setTaskErrorCallback(*bool sub (code task, auto data, hash<ExceptionInfo> ex) {
                refused.inc();
                return True;
            });
            Counter c();
            code stop = sub () { };
            if (limit == "memory") {
                stop = string sub () { return big(16 * 1024 * 1024 + 200000); };
            } else if (limit == "interrupt") {
                stop = sub () { sm.requestInterrupt(); };
            }
            HostLock timer();
            exceptions(p, "t", (pool, sub () { c.inc(); }, stop));
            pool.stopWait();
            bool in_time = timer.inTime(limit == "time" || limit == "stack" ? WallMs : 0);
            sm.clearInterrupt();
            assertTrue(p.getGlobalVariable("submitted"), limit + ": 3000 tasks of the host");
            assertLe(1010, c.getCount(), limit + ": tasks of the host");
            assertEq(3000, c.getCount() + refused.getCount(), limit + ": tasks of the host that ran or were refused");
            # on a slow machine, the second of the rest can end before the first task runs
            if (limit != "interrupt" && in_time) {
                assertGt(0, c.getCount(), limit + ": tasks of the host");
            }
        }
        # a cancel callback that sandboxed code can choose is paid for in the same way
        foreach string limit in ("none", "time", "interrupt") {
            map chosenCallbackTest(mode, limit, $1), ("task", "pool", "callback", "setter");
        }
    }

    #! a callback of the host that sandboxed code chose for the canceled tasks is paid for by that code
    /** @param mode the execution mode
        @param limit "time" or "interrupt"; "none": without a limit, the callback is called for each task
        @param chosen "task": the sandboxed code submits it with each task to a pool of the host; "pool": it sets it for
        a pool that it created; "callback": as "pool", where the Program got its sandbox after it had created the pool;
        "setter": it sets it for a pool of the host with a call reference that the host lends to it
    */
    private chosenCallbackTest(ExecMode mode, string limit, string chosen) {
        string label = sprintf("%s, chosen with the %s", limit, chosen);
        SandboxManager sm();
        code stop = sub () { sm.requestInterrupt(); };
        string src = "our bool submitted = False; ThreadPool sub make() { return new ThreadPool(1); }"
            " sub set(ThreadPool pool, code c) { pool.setTaskCancelCallback(c); }"
            " sub call(code setter, code c) { setter(c); }"
            " sub t(ThreadPool pool, *code c, code stop) { try { stop(); while (True) { } } catch () { }"
            " map (map pool.submit(sub () { }, c), xrange(0, 50)), xrange(0, 60); submitted = True; }";
        Program p;
        ThreadPool pool;
        if (chosen == "callback") {
            p = new Program(PO_NEW_STYLE);
            p.setExecMode(mode);
            p.parse(src, "tenant");
            p.run();
            pool = p.callFunction("make");
            p.setSandboxManager(sm);
        } else {
            p = tenant(mode, src, sm);
            pool = chosen == "pool" ? p.callFunction("make") : new ThreadPool(1);
        }
        Counter c();
        # the last task is one of the host, which tells when the pool has released its tasks
        code count = sub (code task, auto data) {
            if (!(data instanceof ReleaseSignal)) {
                c.inc();
            }
        };
        switch (chosen) {
            case "pool":
            case "callback":
                p.callFunction("set", pool, count);
                break;
            case "setter":
                p.callFunction("call", \pool.setTaskCancelCallback(), count);
                break;
        }
        switch (limit) {
            case "time":
                sm.setWallTimeLimit(WallMs);
                stop = sub () { };
                break;
            case "none":
                stop = sub () { throw "NO-LIMIT"; };
                break;
        }
        Queue busy();
        Queue gate();
        pool.submit(sub () {
            # the task has the sandbox of a pool that sandboxed code created
            defer_thread_cancel(sub () {
                busy.push(True);
                gate.get(Guard);
                # the only worker deletes the pool while the tasks are queued
                delete pool;
            });
        });
        busy.get(Guard);
        HostLock timer();
        exceptions(p, "t", (pool, chosen == "task" ? sub () { c.inc(); } : NOTHING, stop));
        # the pool releases the data of its last task after the callbacks of all tasks
        Queue last();
        pool.submit(sub () { }, NOTHING, new ReleaseSignal(last));
        gate.push(True);
        last.get(Guard);
        bool in_time = timer.inTime(limit == "time" ? WallMs : 0);
        int calls = c.getCount();
        sm.clearInterrupt();
        assertTrue(p.getGlobalVariable("submitted"), label + ": 3000 tasks");
        if (limit == "none") {
            assertEq(3000, calls, label);
        } else if (limit == "interrupt") {
            # the tasks were submitted after the interrupt was requested, so there is nothing to clean up for them
            assertEq(0, calls, label);
        } else {
            # on a slow machine, the second of the rest can end before the first callback runs
            if (in_time) {
                assertGt(0, calls, label);
            }
            assertLe(1010, calls, label);
        }
    }

    #! an operation of the host that sandboxed code started ends after an interrupt, and the host's code cleans up
    operationTest(ExecMode mode) {
        SandboxManager sm();
        Program p = tenant(mode, "sub t(code start, code over) { start(); over(); }", sm);
        Queue q();
        EventNotifier n();
        n.notify();
        HostOperation op(n, q);
        on_exit AsyncIoController::cancelByKey("sandbox-call-limits");
        exceptions(p, "t", (sub () {
            AsyncIoController::submit(<SocketPollOperationInfo>{
                "sock": n,
                "spop": op,
                "key": "sandbox-call-limits",
                "owner": "sandbox-call-limits",
                "to": -1,
            });
            assertEq("step", q.get(Guard));
        }, sub () { sm.requestInterrupt(); }));
        assertEq("PROGRAM-INTERRUPTED", q.get(Guard));
        sm.clearInterrupt();
    }

    #! the threads of a sandbox that allocate nothing end also when the limit was set before it is exceeded
    /** the thread that exceeds it tells them: at its next check point, or when it leaves the sandbox without one
    */
    memoryOtherThreadTest(ExecMode mode) {
        # more than the limit without a check point: a loop would end with the memory that the threads have reserved,
        # and the memory in use would be below the limit again
        string fill = strmul("kept += s + 'a'; ", 300);
        hash<string, string> ways = {
            "check point": fill + "while (True) { }",
            "end of the call": fill,
        };
        foreach hash<auto> way in (ways.pairIterator()) {
            SandboxManager sm();
            sm.setMemoryLimit(4 * 1024 * 1024);
            # strings that are too small for a check of the limit before they are created
            Program p = tenant(mode, "our list<string> kept = (); our string s = strmul('x', 20000);"
                " sub loop(Counter running) { running.dec(); while (True) { } }"
                " sub fill() { " + way.value + " }", sm);
            Counter running(2);
            Queue errors();
            for (int i = 0; i < 2; ++i) {
                background sub () {
                    try {
                        p.callFunction("loop", running);
                        errors.push("no exception");
                    } catch (hash<ExceptionInfo> ex) {
                        errors.push(ex.err);
                    }
                }();
            }
            assertEq(0, running.waitForZero(Guard), way.key);
            # the call itself can end before a check point
            try {
                p.callFunction("fill");
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-MEMORY-LIMIT", ex.err, way.key);
            }
            assertGt(sm.getMemoryLimit(), sm.getMemoryUsage(), way.key);
            try {
                for (int i = 0; i < 2; ++i) {
                    assertEq("SANDBOX-MEMORY-LIMIT", errors.get(Guard), way.key);
                }
            } catch (hash<ExceptionInfo> ex) {
                # ends the threads that were not told
                sm.requestInterrupt();
                rethrow;
            }
        }
    }

    #! threads that allocate nothing end when the limit is set below the memory in use while they run
    memoryLoweredLimitTest(ExecMode mode) {
        SandboxManager sm();
        # memory is counted only with a limit
        sm.setMemoryLimit(256 * 1024 * 1024);
        Program p = tenant(mode, "our list<string> kept = ();"
            " sub loop(Counter running) { running.dec(); while (True) { } }"
            " sub fill() { for (int i = 0; i < 400; ++i) { kept += strmul('x', 20000) + i; } }", sm);
        p.callFunction("fill");
        assertGt(4 * 1024 * 1024, sm.getMemoryUsage());
        Counter running(2);
        Queue errors();
        for (int i = 0; i < 2; ++i) {
            background sub () {
                try {
                    p.callFunction("loop", running);
                    errors.push("no exception");
                } catch (hash<ExceptionInfo> ex) {
                    errors.push(ex.err);
                }
            }();
        }
        assertEq(0, running.waitForZero(Guard));
        sm.setMemoryLimit(4 * 1024 * 1024);
        try {
            for (int i = 0; i < 2; ++i) {
                assertEq("SANDBOX-MEMORY-LIMIT", errors.get(Guard));
            }
        } catch (hash<ExceptionInfo> ex) {
            # ends the threads that were not told
            sm.requestInterrupt();
            rethrow;
        }
    }

    #! the other threads of a sandbox end while the thread that exceeds the memory limit is still in its call
    /** it waits there in code of the host for the exceptions of the others: they are told when the limit is found, not
        only when the call ends
    */
    memoryToldInCallTest(ExecMode mode) {
        foreach string way in ("host", "caught", "nested", "time") {
            SandboxManager sm();
            # exceeded by less than 1 MB: code that is far over the limit has no calls left
            sm.setMemoryLimit(4 * 1024 * 1024);
            Program p = tenant(mode, "our list<string> kept = (); our string s = strmul('x', 20000);"
                " sub loop(Counter running) { running.dec(); while (True) { } }"
                " sub fill() { " + strmul("kept += s + 'a'; ", 230) + " while (True) { } }"
                " sub host(code c) { c(); }"
                " sub caught(code c) { try { fill(); } catch (hash<ExceptionInfo> ex) { c(); } }"
                " sub timed(code c) { try { while (True) { } } catch () { } c(); }", sm);
            # ends the threads that were not told
            on_exit sm.requestInterrupt();
            Counter running(2);
            Queue errors();
            for (int i = 0; i < 2; ++i) {
                background sub () {
                    try {
                        p.callFunction("loop", running);
                        errors.push("no exception");
                    } catch (hash<ExceptionInfo> ex) {
                        errors.push(ex.err);
                    }
                }();
            }
            assertEq(0, running.waitForZero(Guard), way);
            list<string> told = ();
            code<nothing()> wait = sub () {
                defer_thread_cancel(sub () {
                    for (int i = 0; i < 2; ++i) {
                        told += errors.get(Guard);
                    }
                });
            };
            # the code of the host is charged to the call that it runs in; strmul() would check the limit first
            list<string> kept = ();
            string piece = strmul("x", 20000);
            code<nothing()> fill = sub () {
                defer_thread_cancel(sub () {
                    for (int i = 0; i < 230; ++i) {
                        kept += piece + i;
                    }
                });
                # the limit is found when a function is called after the critical section
                fib(3);
                wait();
            };
            try {
                switch (way) {
                    case "host":
                        p.callFunction("host", fill);
                        break;
                    case "caught":
                        p.callFunction("caught", wait);
                        break;
                    case "nested": {
                        # the limit of the inner sandbox is exceeded as well; the other threads are not in it
                        SandboxManager inner();
                        inner.setMemoryLimit(2 * 1024 * 1024);
                        Program ip = tenant(mode, "sub host(code c) { c(); }", inner);
                        p.callFunction("host", sub () { ip.callFunction("host", fill); });
                        break;
                    }
                    case "time":
                        # the time limit of this call only, which is found first
                        sm.setWallTimeLimit(WallMs);
                        p.callFunction("timed", fill);
                        break;
                }
            } catch (hash<ExceptionInfo> ex) {
                assertEq(way == "time" ? "SANDBOX-TIMEOUT" : "SANDBOX-MEMORY-LIMIT", ex.err, way);
            }
            assertEq(("SANDBOX-MEMORY-LIMIT", "SANDBOX-MEMORY-LIMIT"), told, way);
        }
    }

    #! a thread that is started while the memory limit is exceeded has a rest as well, not more
    memoryThreadTest(ExecMode mode) {
        SandboxManager sm();
        sm.setMemoryLimit(16 * 1024 * 1024);
        Program p = tenant(mode, "our list<auto> l = (); our int n = 0; our *Counter done;"
            " sub f(int d) { ++n; if (d) { f(d - 1); f(d - 1); } }"
            " sub g() { on_exit done.dec(); try { f(13); } catch () { } }"
            " sub t(Counter c) { done = c; int i = 0; try { while (True) { l += ('x' + ++i); } } catch () { }"
            " background g(); }"
            " int sub get() { return n; }", sm);
        # an object of the host: a wait for an object of the sandbox is a call in it, which has its limits
        Counter done(1);
        exceptions(p, "t", (done,));
        assertEq(0, done.waitForZero(Guard));
        sm.setMemoryLimit(0);
        int calls = p.callFunction("get");
        assertLe(2000, calls);
        assertGt(0, calls);
    }

    #! a context that was captured before an interrupt gives no calls to a thread that is started after it
    contextTest(ExecMode mode) {
        SandboxManager sm();
        Program p = tenant(mode, "our CallContext c0; our CallContext c1; our CallContext c2; our auto x;"
            " our int left = 20; our Counter calls; our Queue ready;"
            " sub prep(Counter c, Queue q) { calls = c; ready = q; c0 = get_call_context();"
            " background (x = with_call_context(c0, \\l1())); }"
            " sub l1() { background (c1 = get_call_context()); while (!exists c1) { usleep(1ms); }"
            " background (x = with_call_context(c1, \\l2())); }"
            " sub l2() { background (c2 = get_call_context()); while (!exists c2) { usleep(1ms); } ready.push(True); }"
            " sub f(int i) { calls.inc(); if (i) { try { f(i - 1); } catch () { } try { f(i - 1); } catch () { } } }"
            # a start that is refused is an exception in the starting code
            " sub chain() { if (left-- > 0) { try { background (x = with_call_context(c2, \\chain())); } catch () { } }"
            " try { f(13); } catch () { } }"
            " sub t(code pass) { pass(); try { background (x = with_call_context(c2, \\chain())); } catch () { }"
            " try { f(13); } catch () { } }", sm);
        Counter calls();
        Queue ready();
        p.callFunction("prep", calls, ready);
        ready.get(Guard);
        exceptions(p, "t", sub () { sm.requestInterrupt(); });
        # the threads end before the Program is deleted
        delete p;
        sm.clearInterrupt();
        # only the thread that ran before the interrupt has calls; each new one would have as many
        assertGt(100, calls.getCount());
        assertLe(2000, calls.getCount());
    }

    #! a time limit of a sandbox of its own that sandboxed code exceeds again and again gives it no calls
    ownTimeTest(ExecMode mode) {
        foreach string limit in ("PROGRAM-INTERRUPTED", "SANDBOX-MEMORY-LIMIT") {
            SandboxManager sm();
            code pass = sub () { };
            if (limit == "PROGRAM-INTERRUPTED") {
                pass = sub () { sm.requestInterrupt(); };
            } else {
                sm.setMemoryLimit(32 * 1024 * 1024);
            }
            Program p = tenant(mode, "our SandboxManager own(); our Program child(PO_NEW_STYLE); our list<auto> l = ();"
                " sub init(ExecMode mode) { own.setWallTimeLimit(2); child.setExecMode(mode);"
                " child.setSandboxManager(own); child.parse('sub f(int i, Counter c) { c.inc();"
                " if (i) { try { f(i - 1, c); } catch () { } try { f(i - 1, c); } catch () { } } }"
                " sub t(Counter c) { try { while (True) { } } catch () { } f(13, c); }', 'child'); }"
                " sub t(Counter c, code pass) { pass();"
                + (limit == "SANDBOX-MEMORY-LIMIT" ? " int i = 0; try { while (True) { l += ('x' + ++i); } }"
                    " catch () { }" : "")
                + strmul(" try { child.callFunction('t', c); } catch () { }", 20) + " l = (); }", sm);
            p.callFunction("init", mode);
            Counter c();
            exceptions(p, "t", (c, pass));
            sm.clearInterrupt();
            assertGt(0, c.getCount(), limit);
            assertLe(2000, c.getCount(), limit);
        }
    }

    #! each run of work under one context that exceeds a memory limit has the time of the host's code
    /** The runs release their memory after their last call, so that no check finds it before they end
    */
    stepsTest(ExecMode mode) {
        foreach string second in ("the same thread", "another thread", "the thread's own code") {
            SandboxManager sm();
            sm.setMemoryLimit(16 * 1024 * 1024);
            Program p = tenant(mode, "our list<auto> l = (); our CallContext ctx; sub g() { }"
                " sub capture() { ctx = get_call_context(); }"
                " sub step(object h) { try { int i = 0; while (True) { l += ('x' + ++i); } } catch () { }"
                " try { h.countCalls(1100); } catch () { } l = (); }"
                " sub run(object h) { with_call_context(ctx, sub () { step(h); }); }"
                " sub own(object h) { step(h); with_call_context(ctx, \\g()); usleep(1100ms); step(h); }", sm);
            HostLock h();
            p.callFunction("capture");
            if (second == "the thread's own code") {
                p.callFunction("own", h);
                assertHostCalls((1100, 1100), h, second, 1100);
                continue;
            }
            p.callFunction("run", h);
            assertHostCalls((1100,), h, second + ": first run");
            # longer than the time of the host's code
            usleep(1100ms);
            if (second == "another thread") {
                Queue q();
                background sub () {
                    on_exit q.push(True);
                    p.callFunction("run", h);
                }();
                q.get(Guard);
            } else {
                p.callFunction("run", h);
            }
            assertHostCalls((1100,), h, second + ": second run", 1100);
        }
    }

    #! work under a context does not give the time of the host's code again while the limit is still exceeded
    contextTimeTest(ExecMode mode) {
        foreach string way in ("a later run", "work of the code of the host that goes on") {
            SandboxManager sm();
            sm.setMemoryLimit(4 * 1024 * 1024);
            # the memory is kept, and exceeds the limit by less than 1 MB: there are no calls left far over it
            Program p = tenant(mode, "our list<string> kept = (); our string s = strmul('x', 20000);"
                " our CallContext ctx; sub capture() { ctx = get_call_context(); } sub g() { }"
                " sub fill() { try { " + strmul("kept += s + 'a'; ", 230) + " g(); } catch () { } }"
                " sub first(object h) { with_call_context(ctx, sub () { fill(); h.countEndless(); }); }"
                " sub later(object h) { with_call_context(ctx, sub () { h.countEndless(); }); }"
                " sub own(object h) { h.countLater(\\fill()); }", sm);
            HostLock h();
            p.callFunction("capture");
            if (way == "a later run") {
                assertEq("SANDBOX-MEMORY-LIMIT", exceptions(p, "first", (h,))[0].err, way);
                h.getEndlessCalls();
                h.pause();
                exceptions(p, "later", (h,));
            } else {
                exceptions(p, "own", (h,));
            }
            list<int> calls = h.getEndlessCalls();
            assertEq(1, calls.size(), way);
            # its own calls and those for its cleanup
            assertLe(2000, calls[0], way);
        }
    }

    #! code of the host that runs when a limit is exceeded has calls of its own, whatever finds the limit
    runningTest(ExecMode mode) {
        # uses up all calls of the sandboxed code
        const string Spend = strmul(" try { spend(900); } catch () { }", 4);
        foreach string err in ("PROGRAM-INTERRUPTED", "SANDBOX-TIMEOUT", "SANDBOX-MEMORY-LIMIT") {
            SandboxManager sm();
            # the limit is found first in a Program of a sandbox whose interrupt the thread knows already
            Program p = tenant(mode, "our auto d; our SandboxManager own(); our Program child(PO_NEW_STYLE);"
                + SpendSrc +
                " sub init(ExecMode mode) { child.setExecMode(mode); child.setSandboxManager(own);"
                " child.parse('sub g() { } sub x(code pass) { pass(); try { g(); } catch () { } }', 'child'); }"
                " sub t(object h, code pass) { own.requestInterrupt(); try { child.callFunction('g'); } catch () { }"
                " h.call(sub () { try { child.callFunction('x', pass); } catch () { }" + Spend + " }); }", sm);
            p.callFunction("init", mode);
            code pass;
            switch (err) {
                case "PROGRAM-INTERRUPTED":
                    pass = sub () { sm.requestInterrupt(); };
                    break;
                case "SANDBOX-TIMEOUT":
                    sm.setWallTimeLimit(WallMs);
                    pass = LimitWait::get(WallMs);
                    break;
                default:
                    sm.setMemoryLimit(16 * 1024 * 1024);
                    pass = sub () { p.setGlobalVarValue("d", getBig(sm)(16 * 1024 * 1024 + 200000)); };
                    break;
            }
            HostLock h();
            exceptions(p, "t", (h, pass));
            assertEq(0, h.held(), err);
            sm.clearInterrupt();
        }
        # a limit and an interrupt are pending, and the destructor of a trusted class makes the first call
        {
            SandboxManager sm();
            sm.setWallTimeLimit(WallMs);
            Program p = tenant(mode, SpendSrc +
                " sub t(object h, code make, code pass) { h.call(sub () { auto o = make(); pass(); o = 1;"
                + Spend + " }); }", sm);
            HostLock h();
            code wait = LimitWait::get(WallMs);
            exceptions(p, "t", (h, object sub () { return new HostEnding(); }, sub () {
                wait();
                sm.requestInterrupt();
            }));
            assertEq(0, h.held(), "destructor");
            sm.clearInterrupt();
        }
        # code of the host uses up all its calls for an interrupt, and the next interrupt comes while it still runs
        {
            SandboxManager sm();
            Program p = tenant(mode, "sub t(Counter running, code c) { on_exit c(); running.dec(); while (True) { } }",
                sm);
            Program h(PO_NEW_STYLE);
            h.setExecMode(mode);
            string many = strmul("one(); ", 1100);
            # the calls of the first second, the call that reports the interrupt, and then the calls for the cleanup
            string spend = "try { " + many + " wait(); one(); } catch () { ++errs; }"
                " n = 0; try { " + many + " } catch () { ++errs; }";
            h.parse("our int n = 0; our int errs = 0; sub one() { ++n; } int sub get() { return n; }"
                " int sub get_errs() { return errs; }"
                " sub many(code wait, SandboxManager sm) { " + spend
                + " sm.clearInterrupt(); one(); sm.requestInterrupt(); " + spend + " }", "host");
            h.run();
            Counter running(1);
            background sub () { running.waitForZero(Guard); sm.requestInterrupt(); }();
            exceptions(p, "t", (running, sub () {
                # the manager's methods are no calls of user code
                h.callFunction("many", sub () { defer_thread_cancel(sub () { usleep(1100ms); }); }, sm);
            }));
            sm.clearInterrupt();
            assertEq(4, h.callFunction("get_errs"), "both interrupts");
            assertEq(1000, h.callFunction("get"), "the calls for the cleanup after the next interrupt");
        }
    }

    #! a trusted build does not end a limit of the code that calls it, and its own limits end with it
    afterBuildTest(ExecMode mode) {
        code build = SandboxManager::createTrustedBuildCall(sub () {
            HostLock h();
            h.use();
        });
        # a loop that calls it ends at the limit
        {
            SandboxManager sm();
            sm.setMemoryLimit(2 * 1024 * 1024);
            Program p = tenant(mode, "our int n = 0; sub t(code build, string s) { list<auto> l = ();"
                " while (n < 30000) { ++n; l += (s + n); build(); } } int sub get() { return n; }", sm);
            assertThrows("SANDBOX-MEMORY-LIMIT", \p.callFunction(), ("t", build, strmul("x", 200)));
            sm.setMemoryLimit(0);
            # the values alone take twice the limit
            assertLt(20000, p.callFunction("get"));
        }
        # the calls after it are counted, also those that allocate nothing
        {
            SandboxManager sm();
            sm.setMemoryLimit(2 * 1024 * 1024);
            Program p = tenant(mode, "our int n = 0; our int d = 0; our list<auto> l = (); our code b;"
                " sub f() { ++n; try { b(); } catch () { } if (d < 13) { ++d; try { f(); } catch () { }"
                " try { f(); } catch () { } --d; } }"
                " sub t(code build) { b = build; int i = 0; try { while (True) { l += ('x' + ++i); } } catch () { }"
                " f(); } int sub get() { return n; }", sm);
            try {
                p.callFunction("t", build);
            } catch (hash<ExceptionInfo> ex) {
                assertEq("SANDBOX-MEMORY-LIMIT", ex.err);
            }
            sm.setMemoryLimit(0);
            int n = p.callFunction("get");
            assertGt(0, n);
            assertLe(1000, n);
        }
        # the time of the host's code after a limit that only the build exceeded is not that of a later limit
        {
            SandboxManager inner();
            inner.setWallTimeLimit(WallMs);
            Program ip = tenant(mode, "sub t() { while (True) { } }", inner);
            code timed = SandboxManager::createTrustedBuildCall(sub () {
                try {
                    ip.callFunction("t");
                } catch () {
                }
            });
            SandboxManager sm();
            sm.setWallTimeLimit(2000);
            Program p = tenant(mode, "sub t(object h, code build) { build();"
                " h.callAndCount(sub () { try { while (True) { } } catch () { } }, 1100); }", sm);
            HostLock h();
            exceptions(p, "t", (h, timed));
            assertHostCalls((1100,), h, "a limit of the build", 2000);
        }
    }

    #! contexts that code of the host applies on its own thread give it no calls
    hostContextTest(ExecMode mode) {
        SandboxManager sm();
        Program p = tenant(mode, "sub t(object h, code pass) { h.workContexts(sub () { pass(); }); }", sm);
        HostLock h();
        list<hash<ExceptionInfo>> l = exceptions(p, "t", (h, sub () { sm.requestInterrupt(); }));
        sm.clearInterrupt();
        map assertEq("PROGRAM-INTERRUPTED", $1.err, $1.desc), l;
        int n = 0;
        map n += $1, h.getEndlessCalls();
        assertGt(0, n);
        # those that it has before the exception and those of its cleanup
        assertLe(2000, n);
    }

    #! runs under one context that end with the limit exceeded, and memory that is released between them
    overStepsTest(ExecMode mode) {
        SandboxManager sm();
        sm.setMemoryLimit(16 * 1024 * 1024);
        Program p = tenant(mode, "our list<auto> l = (); our CallContext ctx;"
            " sub capture() { ctx = get_call_context(); }"
            " sub fill(object h) { try { int i = 0; while (True) { l += ('x' + ++i); } } catch () { } count(h); }"
            " sub count(object h) { try { h.countCalls(1100); } catch () { } }"
            " sub run(object h) { with_call_context(ctx, sub () { fill(h); }); }"
            " sub again(object h) { with_call_context(ctx, sub () { count(h); }); }", sm);
        HostLock h();
        p.callFunction("capture");
        exceptions(p, "run", (h,));
        assertHostCalls((1100,), h, "first run");
        p.setGlobalVarValue("l", ());
        # longer than the time of the host's code
        usleep(1100ms);
        exceptions(p, "run", (h,));
        assertHostCalls((1100,), h, "second run", 1100);
        exceptions(p, "again", (h,));
        assertHostCalls((1100,), h, "a run that starts with the limit exceeded");
        p.setGlobalVarValue("l", ());
    }

    #! a memory limit that is exceeded again is like one that is exceeded first, also when no call was made between
    memoryAgainTest(ExecMode mode) {
        SandboxManager sm();
        sm.setMemoryLimit(16 * 1024 * 1024);
        # the memory is released when the callback ends: the limit is not exceeded any more when its Program is left
        Program p = tenant(mode, "our list<auto> l = (); sub unlock(object h) { h.release(); }"
            " sub fill() { list<auto> x = (); int i = 0; while (True) { x += ('x' + ++i); } }"
            " sub t(object h) { try { h.call(sub () { fill(); }); } catch () { }"
            # longer than the time of the cleanup
            " usleep(1100ms); h.hold(); on_exit { unlock(h); h.countCalls(1100); }"
            " int i = 0; while (True) { l += ('x' + ++i); } }", sm);
        HostLock h();
        list<hash<ExceptionInfo>> l = exceptions(p, "t", (h,));
        sm.setMemoryLimit(0);
        assertEq("SANDBOX-MEMORY-LIMIT", l[0].err);
        assertTrue(exists l[0].callstack[0], "the first report of the second time");
        assertEq(0, h.held());
        assertHostCalls((1100,), h, "the cleanup after the second time", 1100);
    }

    #! an asynchronous operation that sandboxed code starts shares the calls that are left
    timerTest(ExecMode mode) {
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(mode, "sub f(int i, Counter c) { c.inc(); if (i) { try { f(i - 1, c); } catch () { }"
            " try { f(i - 1, c); } catch () { } } }"
            " sub t(Queue q, Counter c) { AsyncIoController::addTimer(now_us(), sub () { on_exit q.push('end');"
            " try { while (True) { } } catch () { } f(13, c); }); while (True) { } }"
            " sub late(Queue q, code pass) { pass();"
            " AsyncIoController::addTimer(now_us(), sub () { q.push('ran'); }); }",
            sm);
        Queue q();
        # the timer is added before the limit is exceeded, also on a slow machine
        sm.setWallTimeLimit(0);
        date start = now_us();
        p.callFunction("late", q, sub () { });
        assertEq("ran", q.get(Guard));
        sm.setWallTimeLimit(WallMs + 10 * (now_us() - start).durationMilliseconds());
        Counter c();
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", q, c));
        assertEq("end", q.get(Guard));
        assertGt(0, c.getCount());
        assertLe(2000, c.getCount());
        sm.setWallTimeLimit(0);
        exceptions(p, "late", (q, sub () { sm.requestInterrupt(); }));
        # a timer of the host that is due later runs after it
        Queue host();
        AsyncIoController::addTimer(now_us() + 50ms, sub () { host.push(True); });
        host.get(Guard);
        sm.clearInterrupt();
        assertEq(0, q.size(), "started after the interrupt");
    }

    #! a call that has found a limit is granted if another thread ends the limit before the call is counted
    endedLimitTest(ExecMode mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("no debug build");
        }
        on_exit call_function("dbg_sandbox_end_next_rests", 0);
        string src = "our auto d; our int n = 0; " + Next + " sub ok() { ++n; }"
            " sub t(code pass) { d = pass(); ok(); next(); } int sub get() { return n; }"
            " sub reset() { n = 0; d = NOTHING; }";
        # the first call that finds a limit exceeded, which is the next one of the sandboxed code after "pass", is also
        # the one that finds the limit ended; asked for before the call, as no sandbox allows the debugging function
        code arm = sub () { call_function("dbg_sandbox_end_next_rests", 1); };
        auto run = *string sub (Program p, code pass) {
            try {
                p.callFunction("t", pass);
            } catch (hash<ExceptionInfo> ex) {
                return ex.err;
            }
        };
        {
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            # the limit is exceeded in the callback, also on a slow machine
            date start = now_us();
            p.callFunction("t", sub () { });
            int ms = WallMs + 10 * (now_us() - start).durationMilliseconds();
            p.callFunction("reset");
            sm.setWallTimeLimit(ms);
            arm();
            *string err = run(p, LimitWait::get(ms));
            sm.setWallTimeLimit(0);
            assertEq(("SANDBOX-TIMEOUT", 1), (err, p.callFunction("get")), "time limit");
        }
        {
            SandboxManager sm();
            sm.setMemoryLimit(16 * 1024 * 1024);
            Program p = tenant(mode, src, sm);
            code big = getBig(sm);
            arm();
            *string err = run(p, string sub () { return big(16 * 1024 * 1024 + 200000); });
            sm.setMemoryLimit(0);
            assertEq(("SANDBOX-MEMORY-LIMIT", 1), (err, p.callFunction("get")), "memory limit");
            p.callFunction("reset");
        }
        # the interrupts of two sandboxes, one in the other: that of one of them is cleared, the other one is pending
        {
            SandboxManager sm();
            Program p = tenant(mode, src, sm);
            SandboxManager outer();
            Program op = tenant(mode, "sub t(code c) { c(); }", outer);
            *string err;
            arm();
            try {
                op.callFunction("t", sub () {
                    err = run(p, sub () {
                        sm.requestInterrupt();
                        outer.requestInterrupt();
                    });
                });
            } catch (hash<ExceptionInfo> ex) {
                # the code of the outer sandbox can end with its interrupt
                assertEq("PROGRAM-INTERRUPTED", ex.err);
            }
            sm.clearInterrupt();
            outer.clearInterrupt();
            assertEq(("PROGRAM-INTERRUPTED", 1), (err, p.callFunction("get")), "interrupt");
        }
    }

    #! a call is refused if there is no memory to look up the sandboxes that govern it
    lookupTest() {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("no debug build");
        }
        SandboxManager sm();
        Program p = tenant(ExecMode::EM_IR, "our int n = 0; sub t() { ++n; } int sub get() { return n; }", sm);
        on_exit call_function("dbg_sandbox_fail_next_lookups", 0);
        sm.requestInterrupt();
        # no call of user code of the test between: it would look up its sandboxes, too
        *string err;
        call_function("dbg_sandbox_fail_next_lookups", 1);
        try {
            p.callFunction("t");
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        assertEq("SANDBOX-ERROR", err);
        p.callFunction("t");
        # the exception that is raised without a lookup has no call stack
        call_function("dbg_sandbox_fail_next_lookups", 0);
        sm.clearInterrupt();
        assertEq(1, p.callFunction("get"));
    }

    #! the calls that are left to a call whose limits cannot be enforced are shared with the work that it starts
    /** they are neither given to each task or operation again nor to each step of an operation; such code cannot run a
        loop, so the calls are written out
    */
    lostWorkTest(ExecMode mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("no debug build");
        }
        # the calls that a sandboxed call has left, and the few with which the work starts
        const int Most = 1020;
        {
            SandboxManager sm();
            sm.setWallTimeLimit(Guard.durationMilliseconds());
            Program p = tenant(mode, "sub g(Counter c) { c.inc(); }"
                " sub work(Counter c) { try { " + strmul("g(c); ", 1500) + " } catch () { } }"
                " sub t(ThreadPool pool, Counter c) { try { while (True) { } } catch () { } "
                + strmul("pool.submit(sub () { work(c); }); ", 6) + " work(c); }", sm);
            ThreadPool pool(4);
            Counter c();
            assertEq((), lostCall(p, "t", pool, c), "tasks");
            pool.stopWait();
            assertGt(0, c.getCount(), "tasks");
            assertLe(Most, c.getCount(), "tasks");
        }
        {
            SandboxManager sm();
            sm.setWallTimeLimit(Guard.durationMilliseconds());
            Program p = tenant(mode, "sub g(Counter c) { c.inc(); }"
                " class Op inherits AbstractPollOperation<auto> {"
                " private { EventNotifier n; Counter c; Counter steps; }"
                " constructor(EventNotifier n, Counter c, Counter steps) {"
                " self.n = n; self.c = c; self.steps = steps; }"
                " string getGoal() { return 'none'; } string getState() { return 'waiting'; }"
                " bool goalReached() { return False; } auto getOutput() { return NOTHING; }"
                " *hash<SocketPollInfo> continuePoll() { steps.inc(); " + strmul("g(c); ", 40)
                + " if (steps.getCount() < 100) { return <SocketPollInfo>{'events': SOCK_POLLIN, 'socket': n}; } } }"
                " sub t(EventNotifier n, Counter c, Counter steps, Queue results) {"
                " try { while (True) { } } catch () { }"
                " results.push(AsyncIoController::submit(<SocketPollOperationInfo>{'sock': n,"
                " 'spop': new Op(n, c, steps), 'key': 'sandbox-lost-work', 'owner': 'sandbox-lost-work',"
                " 'to': -1})); }", sm);
            on_exit AsyncIoController::cancelByKey("sandbox-lost-work");
            # it stays signaled, so the next step follows at once; how many steps have calls depends on what else holds
            # the operation meanwhile
            EventNotifier n();
            n.notify();
            Counter c();
            Counter steps();
            Queue results();
            assertEq((), lostCall(p, "t", n, c, steps, results), "operation");
            hash<SocketPollResultInfo> result = cast<Queue>(results.get(Guard)).get(Guard);
            assertEq("SANDBOX-ERROR", result.ex.err, "operation");
            assertGt(0, c.getCount(), "operation");
            assertLe(Most, c.getCount(), "operation");
        }
    }

    #! Makes a call whose limits cannot be recorded, and returns the errors that it raises
    private static list<string> lostCall(Program p, string func) {
        # debug-builtin-guard: the caller skips without Option::HAVE_LIBRARY_DEBUGGING
        call_function("dbg_sandbox_fail_next_budgets", 1);
        on_exit {
            # debug-builtin-guard: the caller skips without Option::HAVE_LIBRARY_DEBUGGING
            call_function("dbg_sandbox_fail_next_budgets", 0);
        }
        return cast<list<string>>(map $1.err, exceptions(p, func, argv));
    }

    #! an interrupt that is pending when a process forks holds in the child process as well
    forkTest() {
        if (!Option::HAVE_FORK) {
            testSkip("fork() is not available");
        }
        SandboxManager sm();
        Program p = tenant(ExecMode::EM_IR, "our int n = 0; sub f(int i) { ++n; if (i) { try { f(i - 1); } catch () { }"
            " try { f(i - 1); } catch () { } } } sub t() { try { while (True) { } } catch () { } f(13); }"
            " int sub get() { return n; }", sm);
        sm.requestInterrupt();
        exceptions(p, "t");
        hash<PipeInfo> result = File::getPipe();
        int pid = fork();
        if (!pid) {
            # the calls of this thread are used up
            exceptions(p, "t");
            sm.clearInterrupt();
            result.write.write(string(p.callFunction("get")));
            Qore::exit(0);
        }
        result.write.close();
        bool ready = result.read.isDataAvailable(Guard);
        if (!ready) {
            kill(pid, SIGKILL);
        }
        assertTrue(ready, "the child process ended");
        int n = result.read.readBinary(100).toString().toInt();
        assertGt(0, n);
        assertLe(2000, n);
        sm.clearInterrupt();
        assertLe(2000, p.callFunction("get"));
    }

    hostLongTest(ExecMode mode) {
        # a cleanup critical section completes, and the time of the host's code starts after it
        {
            SandboxManager sm();
            Program p = tenant(mode, Next + " sub t(object h, code pass, Program host) {"
                " h.workCritical(sub () { pass(); }, host); next(); }", sm);
            Program host(PO_NEW_STYLE);
            host.setExecMode(mode);
            host.parse("sub t() { }", "host");
            HostLock h();
            assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), ("t", h, sub () { sm.requestInterrupt(); }, host));
            assertEq({"held": 0, "works": 1, "calls": (0, 3000)},
                {"held": h.held(), "works": h.getWorks(), "calls": h.getEndlessCalls()}, "critical section");
            sm.clearInterrupt();
        }
        # each call of the host's code has calls of its own, also when the time of that code is over already, as the
        # sandboxed code reports the interrupt later than the host's code finds it
        {
            SandboxManager sm();
            Program p = tenant(mode, Next + " sub t(object h, code pass) { h.workWait(sub () { pass(); }, 700);"
                " try { next(); } catch () { } h.workWait(sub () { }, 400);"
                " try { h.workCount(); } catch () { } try { h.workCount(); } catch () { } h.workCount(); }", sm);
            HostLock h();
            try {
                p.callFunction("t", h, sub () { sm.requestInterrupt(); });
            } catch (hash<ExceptionInfo> ex) {
                assertEq("PROGRAM-INTERRUPTED", ex.err);
            }
            sm.clearInterrupt();
            # a call can be refused on a slow machine, but one that was made is completed
            list<int> calls = h.getEndlessCalls();
            assertEq((select calls, $1 == 1).size(), (select calls, $1 == 2).size(), "calls that started");
        }
        # a call must be granted by the interrupt and by the memory limit: freeing the memory gives no new calls,
        # neither before nor after the interrupt is reported
        {
            SandboxManager sm();
            sm.setMemoryLimit(16 * 1024 * 1024);
            Program p = tenant(mode, "our int n = 0; our auto d; " + Next + " sub deep(int max) { ++n;"
                " int half = max / 2; if (half) { deep(half); } if (max - half > 1) { deep(max - half - 1); } }"
                " list<auto> sub t(code pass, code big) { d = big(16 * 1024 * 1024 + 200000);"
                " try { next(); } catch () { } pass(); try { deep(900); } catch () { } d = NOTHING;"
                " try { deep(900); } catch () { } int before = n; try { next(); } catch () { }"
                " try { deep(900); } catch () { } try { deep(900); } catch () { } return (before, n - before); }", sm);
            list<int> calls = p.callFunction("t", sub () { sm.requestInterrupt(); }, getBig(sm));
            sm.clearInterrupt();
            assertLe(1000, calls[0], "calls after an interrupt and a memory limit");
            assertGe(100, calls[0]);
            assertLe(1000, calls[1], "calls after the report");
            # what was used before the report does not reduce them
            assertGe(100, calls[1], "calls after the report");
        }
    }

    #! what is pending for sandboxed code stays pending while other Programs, which it does not govern, run
    hiddenLimitTest(ExecMode mode) {
        # the thread finds the limit in work(), and the time of the host's code is over when forEach() is called, before
        # that of the sandboxed code, which starts when the limit is reported
        const string Src = "our auto d; " + Next +
            " sub reported(object h, code pass) { h.workWait(sub () { pass(); }, 700); try { next(); } catch () { } }"
            " sub each(object h, code pass, Program b) { reported(h, pass); h.workWait(sub () { }, 400);"
            " h.forEach(b, 20000); }"
            " sub direct(code pass, Program host) { pass(); try { next(); } catch () { }"
            " map host.callFunction('t'), xrange(1, 20000); }"
            " sub first(code pass, Program host) { pass(); map host.callFunction('t'), xrange(1, 20000); }";
        Program host(PO_NEW_STYLE);
        host.setExecMode(mode);
        host.parse("our int n = 0; sub t() { ++n; } int sub get() { int c = n; n = 0; return c; }", "host");
        host.run();
        SandboxManager own();
        Program b = tenant(mode, "sub f() { }", own);
        foreach string err in ("PROGRAM-INTERRUPTED", "SANDBOX-TIMEOUT", "SANDBOX-MEMORY-LIMIT") {
            foreach string f in ("each", "direct", "first") {
                SandboxManager sm();
                Program p = tenant(mode, Src, sm);
                code pass;
                switch (err) {
                    case "PROGRAM-INTERRUPTED":
                        pass = sub () { sm.requestInterrupt(); };
                        break;
                    case "SANDBOX-TIMEOUT":
                        sm.setWallTimeLimit(WallMs);
                        pass = LimitWait::get(WallMs);
                        break;
                    default:
                        sm.setMemoryLimit(16 * 1024 * 1024);
                        pass = sub () { p.setGlobalVarValue("d", getBig(sm)(16 * 1024 * 1024 + 200000)); };
                        break;
                }
                HostLock h();
                list<auto> args = f == "each" ? (h, pass, b) : (pass, host);
                string desc = f + ": " + err;
                date start = now_us();
                assertThrows(err, \p.callFunction(), (f,) + args, desc);
                # less than the time of the sandboxed code: its calls are made
                bool fast = now_us() - start < 1500ms;
                if (f == "each") {
                    # the calls that code of the host has, and those of its cleanup after the exception
                    int calls = h.getEndlessCalls()[0] ?? 0;
                    assertLe(2000, calls, desc);
                    if (fast) {
                        assertGt(0, calls, desc);
                    }
                } else {
                    int calls = host.callFunction("get");
                    # before the report, or after it
                    assertLe(1000, calls, desc);
                    if (fast) {
                        assertGt(0, calls, desc);
                    }
                }
                sm.clearInterrupt();
                p.callFunction("next");
            }
        }
    }

    private checkHostFirst(string err, Program p, code pass) {
        HostLock h();
        *hash<ExceptionInfo> ex;
        try {
            p.callFunction("t", h, pass);
        } catch (hash<ExceptionInfo> ex0) {
            ex = ex0;
        }
        assertEq(0, h.held(), err + ": the lock is released");
        assertEq(1, h.getWorks(), err + ": the code of the host has gone on");
        assertEq(err, ex.err, "the next call of the sandboxed code reports the limit");
        assertGt(0, ex.callstack.size(), err + ": with a call stack");
    }

    #! an exit block of the host has its time for the cleanup after an interrupt: a comparison in it ends after that
    cleanupWalkTest() {
        # returns a list of the given number of values that holds a million lists for each of them
        code build = list<auto> sub (int size) {
            auto rv = (1, 2);
            int levels = 3;
            while (levels--) {
                rv = (map rv, xrange(100));
            }
            return map rv, xrange(size);
        };
        # equal, but not the same lists, so that all of them are compared
        list<auto> a;
        list<auto> b;
        # enough for a time that can be measured
        int size = 1;
        int ms;
        while (True) {
            a = build(size);
            b = build(size);
            # the shortest of three times, so that a pause of the machine does not make the lists too small
            ms = min(map compareTime(a, b), xrange(3));
            if (ms >= 200 || size >= 64) {
                break;
            }
            size *= 2;
        }
        # about 20 s on this machine, four times the time that the cleanup has
        size = size * (20s).durationMilliseconds() / max(ms, 1) + 1;
        a = build(size);
        b = build(size);
        assertGt(1, size, "the size of the lists is not limited by the speed of the machine");

        SandboxManager sm();
        Program p = tenant(ExecMode::EM_IR, "sub t(code c) { c(); }", sm);
        Queue marks();
        date start = now_us();
        assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), ("t", sub () {
            on_exit {
                marks.push("begun");
                marks.push(a == b);
            }
            sm.requestInterrupt();
        }));
        date time = now_us() - start;
        sm.clearInterrupt();
        assertEq(1, marks.size(), "the comparison has not returned");
        assertEq("begun", marks.get(Guard));
        assertGt(4s, time, "the cleanup has its time");
        assertLt(12s, time);
    }

    #! returns the time of a comparison in milliseconds
    private static int compareTime(list<auto> a, list<auto> b) {
        date start = now_us();
        if (a != b) {
            throw "COMPARE-ERROR", "the lists are not equal";
        }
        return (now_us() - start).durationMilliseconds();
    }

    #! hashes whose member initializers are code, their own or those of a parent, are calls after a limit, not parts of
    #! a nested value
    hashInitCallsTest(ExecMode mode) {
        foreach string decl in ("H", "K", "C") {
            SandboxManager sm();
            Program p = tenant(mode, "our int made = 0; int sub one() { return 1; } hashdecl H { int i = one(); }"
                " hashdecl K inherits H { int j; } hashdecl P { int j; } hashdecl C inherits P { int i = one(); }"
                " sub make(int n) { hash<" + decl + "> h(); made += h.i; if (n) { make(n - 1); } }"
                " sub t(code c) { c(); make(99); } int sub take() { on_exit made = 0; return made; }", sm);
            # compiled before the time after the interrupt begins
            p.callFunction("make", 99);
            assertEq(100, p.callFunction("take"), decl);
            HostLock timer();
            try {
                p.callFunction("t", sub () { sm.requestInterrupt(); });
            } catch (hash<ExceptionInfo> ex) {
                assertEq("PROGRAM-INTERRUPTED", ex.err, decl);
            }
            bool in_time = timer.inTime(0);
            sm.clearInterrupt();
            int made = p.callFunction("take");
            if (in_time) {
                assertEq(100, made, decl);
            } else {
                assertLe(100, made, decl + ": slow");
            }
        }
    }

    hostPoolTest(ExecMode mode) {
%ifdef NoSqlite3
        testSkip("the sqlite3 module is not available");
%else
        TmpDir tmp("qore-call-limits-");
        DatasourcePool pool("sqlite3:@" + tmp.path + DirSep + "pool.db{min=1,max=1}");
        pool.exec("create table t (id int)");
        pool.commit();
        HostPool h(pool);
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(mode, SpendSrc
            + " sub t(object h) { h.transaction(sub () { try { while (True) { } } catch () { } spend(2000); }); }", sm);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", h));
        assertEq(0, h.held(), "lock");
        assertFalse(pool.inTransaction(), "transaction of this thread");
        # the only connection of the pool is free for another thread, and the transaction was rolled back
        Queue q();
        background sub () {
            try {
                on_exit pool.rollback();
                q.push(pool.selectRow("select count(*) as n from t").n);
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err);
            }
        }();
        assertEq(0, q.get(Guard));
%endif
    }

    hostNestedTest(ExecMode mode) {
        const string Src = SpendSrc
            + " sub stop() { try { while (True) { } } catch () { } }"
            " sub t(object h1, object h2) { h1.call(sub () { h2.call(sub () { stop(); spend(2000); }); }); }"
            # catches the exception and uses up what is left in the outer callback as well
            " sub u(object h1, object h2) { h1.call(sub () { try { h2.call(sub () { stop(); spend(2000); }); }"
            " catch () { } spend(2000); }); }"
            " sub outer(object h1, code c) { h1.call(sub () { try { c(); } catch () { } stop(); spend(2000); }); }"
            " sub inner(object h2) { h2.call(sub () { stop(); spend(2000); }); }";
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(mode, Src, sm);
        HostLock h1();
        HostLock h2();
        foreach string func in ("t", "u") {
            assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), (func, h1, h2));
            assertEq((0, 0), (h1.held(), h2.held()), func);
        }
        # two sandboxes
        SandboxManager sm2();
        sm2.setWallTimeLimit(WallMs);
        Program p2 = tenant(mode, Src, sm2);
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("outer", h1, sub () { p2.callFunction("inner", h2); }));
        assertEq((0, 0), (h1.held(), h2.held()), "two sandboxes");
    }

    debuggerTest() {
        foreach hash<auto> m in (Modes.pairIterator()) {
            SandboxManager sm();
            sm.setWallTimeLimit(WallMs);
            Program p = tenant(m.value, Forms."function", sm);
            IdleDebugger dbg();
            dbg.addProgram(p.getProgram());
            on_exit dbg.removeProgram(p.getProgram());
            assertLimit("SANDBOX-TIMEOUT", sm, p, "t", depth(ExecMode::EM_AST), m.key);
        }
    }

    cpuTest() {
        foreach hash<auto> m in (Modes.pairIterator()) {
            SandboxManager sm();
            sm.setCPUTimeLimit(WallMs);
            Program p = tenant(m.value, Forms."function", sm);
            assertLimit("SANDBOX-TIMEOUT", sm, p, "t", depth(m.value), m.key);
        }
    }

    deferTest() {
        SandboxManager sm();
        sm.setWallTimeLimit(WallMs);
        Program p = tenant(ExecMode::EM_IR, "sub t(code c) { on_exit { c(); } while (True) { } }", sm);
        int calls = 0;
        code<nothing()> count = sub () { ++calls; };
        assertThrows("SANDBOX-TIMEOUT", \p.callFunction(), ("t", sub () {
            defer_thread_cancel(sub () {
                for (int i = 0; i < 3000; ++i) {
                    count();
                }
            });
        }));
        assertEq(3000, calls);
    }

    nestedTest() {
        # the inner sandbox exceeds its limit; the code of the outer one goes on, and has a rest of its own later
        SandboxManager inner();
        inner.setMemoryLimit(4 * 1024 * 1024);
        Program ip = tenant(ExecMode::EM_IR, "sub t() { list<auto> l = (); int i = 0; while (True) {"
            " l += strmul('x', 1048576) + ++i; } }", inner);
        SandboxManager outer();
        outer.setMemoryLimit(256 * 1024 * 1024);
        # the inner limit is exceeded before the outer one, also on a slow machine
        outer.setWallTimeLimit((new HostLock()).isSlow() ? 60000 : 2500);
        Program op = tenant(ExecMode::EM_IR, "our int n = 0; our string err = ''; sub inc() { ++n; } sub t(code c) {"
            " try { c(); } catch (hash<ExceptionInfo> ex) { err = ex.err; } on_exit { inc(); inc(); }"
            " while (True) { } } int sub get() { return n; } string sub get_err() { return err; }", outer);
        list<hash<ExceptionInfo>> l = exceptions(op, "t", sub () { ip.callFunction("t"); });
        assertEq("SANDBOX-MEMORY-LIMIT", op.callFunction("get_err"));
        assertEq("SANDBOX-TIMEOUT", l[0].err);
        assertTrue(exists l[0].callstack[0]);
        assertEq(2, op.callFunction("get"));
    }

    private static int fib(int n) {
        return n < 2 ? n : fib(n - 1) + fib(n - 2);
    }

    hostTest() {
        # a cancelled thread that no sandbox governs can still call functions: only loops and waits report the request
        Queue q();
        Counter ready(1);
        Counter go(1);
        int tid = background sub () {
            ready.dec();
            try {
                go.waitForZero(Guard);
            } catch (hash<ExceptionInfo> ex) {
                q.push(ex.err);
            }
            q.push(fib(10));
        }();
        ready.waitForZero(Guard);
        cancel_thread(tid);
        go.dec();
        auto v = q.get(Guard);
        if (v == "THREAD-CANCELLED") {
            v = q.get(Guard);
        }
        assertEq(55, v);
        # an interrupted sandbox does not concern other code
        SandboxManager sm();
        Program p = tenant(ExecMode::EM_IR, Next + " int sub t() { next(); return 1; }", sm);
        sm.requestInterrupt();
        assertEq(55, fib(10));
        assertThrows("PROGRAM-INTERRUPTED", \p.callFunction(), "t");
        sm.clearInterrupt();
        assertEq(1, p.callFunction("t"));
    }
}
