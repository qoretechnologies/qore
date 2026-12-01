%modern
%no-child-restrictions
%disable-warning unreferenced-variable
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the check at the start of every iteration of a loop statement sees every kind of request, and makes no lookup of the
# thread's sandbox manager while no interrupt is requested of any manager: a cancellation and a sandbox interrupt that
# another thread requests, the wall time limit of a sandbox call that the watchdog thread expires, a memory limit that
# the loop exceeds itself, and the request of a cancellation scope; active cancellation scopes without a request make
# the checks walk no scopes

#! the kinds of loop statements
const Kinds = ("while", "do-while", "for", "foreach");

#! the iterations of a loop that must end
const Iterations = 1000;

#! True if the library counts the sandbox manager lookups of cancellation checks (debug builds)
const Counted = Option::HAVE_LIBRARY_DEBUGGING;

#! how long a loop that a request must stop may take to report it; a request reaches it at once
const StopTimeout = 20s;

#! the code of the sandboxed Program: it calls the loops of this script, which its sandbox governs then
const SandboxCode = "%modern
auto sub call(code c, softlist<auto> args) {
    return call_function_args(c, args);
}
";

#! runs a loop statement of the given kind for \a n iterations, or until it is stopped if \a n is 0
/** @param started if given, decremented in the first iteration
*/
int sub spin(string kind, int n, *Counter started) {
    int i = 0;
    switch (kind) {
        case "while":
            while (!n || i < n) {
                if (++i == 1 && started) {
                    started.dec();
                }
            }
            break;
        case "do-while":
            do {
                if (++i == 1 && started) {
                    started.dec();
                }
            } while (!n || i < n);
            break;
        case "for":
            for (int j = 0; !n || j < n; ++j) {
                if (++i == 1 && started) {
                    started.dec();
                }
            }
            break;
        case "foreach":
            foreach int j in (xrange(0, n ? n : MAXINT)) {
                if (++i == 1 && started) {
                    started.dec();
                }
            }
            break;
    }
    return i;
}

#! runs a loop statement of the given kind that grows a string by 1 KB in each of its 10000 iterations
/** The memory limit of the sandbox stops it after about 1000 iterations
*/
int sub grow(string kind) {
    string s;
    string chunk = strmul("0123456789", 100);
    int n = 10000;
    int i = 0;
    switch (kind) {
        case "while":
            while (i < n) {
                s += chunk;
                ++i;
            }
            break;
        case "do-while":
            do {
                s += chunk;
                ++i;
            } while (i < n);
            break;
        case "for":
            for (int j = 0; j < n; ++j) {
                s += chunk;
                ++i;
            }
            break;
        case "foreach":
            foreach int j in (xrange(0, n)) {
                s += chunk;
                ++i;
            }
            break;
    }
    return i + s.size();
}

#! returns the result of a call that is stopped: the exception and the loop that raised it
string sub stopped(hash<ExceptionInfo> ex) {
    *list<*string> l = ex.desc =~ x/([a-z-]+ loop)/;
    return l ? sprintf("%s: %s", ex.err, l[0]) : ex.err;
}

#! returns a Program governed by the given sandbox manager
Program sub sandboxed(SandboxManager sm) {
    Program p(PO_NO_CHILD_PO_RESTRICTIONS);
    p.setSandboxManager(sm);
    p.parse(SandboxCode, "sandboxed");
    return p;
}

#! runs a loop in a background thread until it is stopped by \a stop, which is called once the loop has started
string sub run_stopped(code loop, code stop) {
    Queue res();
    Counter started(1);
    int tid = background sub () {
        try {
            loop(started);
            res.push("no error");
        } catch (hash<ExceptionInfo> ex) {
            # a cancellation stays pending; the rest of the thread must not be cancelled
            clear_thread_cancel();
            res.push(stopped(ex));
        }
    }();
    started.waitForZero();
    stop(tid);
    string r;
    try {
        r = res.get(StopTimeout);
    } catch (hash<ExceptionInfo> ex) {
        # the request did not reach the loop: it is stopped by cancelling its thread, which it reports instead, or
        # the process ends if that does not reach it either
        cancel_thread(tid, "not stopped");
        try {
            res.get(StopTimeout);
        } catch (hash<ExceptionInfo> ex1) {
            printf("not stopped, also not by a cancellation of its thread\n");
            exit(1);
        }
        r = "not stopped";
    }
    thread_join(tid);
    return r;
}

#! runs a loop that ends in the current thread and returns its result and whether its checks looked up the sandbox
#! manager: each check must look it up while an interrupt is requested, and none may while none is
string sub run_counted(code loop, bool lookups) {
    int start = Counted ? call_function("dbg_get_cancel_sandbox_lookup_count") : 0;
    int rv = loop();
    int count = Counted ? call_function("dbg_get_cancel_sandbox_lookup_count") - start : 0;
    bool ok = !Counted || (lookups ? count >= Iterations : !count);
    return sprintf("ok %d %s%s", rv, lookups ? "lookup" : "no-lookup", ok ? "" : sprintf(" (%d lookups)", count));
}

#! runs a loop in active cancellation scopes (one with a deadline) that are not requested, and returns its result and
#! whether its checks walked the thread's scopes: none may
string sub run_scoped(code loop) {
    int start = Counted ? call_function("dbg_get_cancel_scope_walk_count") : 0;
    int rv;
    {
        CancellationScope deadline(1h);
        CancellationScope plain();
        rv = loop();
    }
    int count = Counted ? call_function("dbg_get_cancel_scope_walk_count") - start : 0;
    return sprintf("ok %d %s", rv, count ? sprintf("%d walks", count) : "no-walk");
}

SandboxManager sm();
Program p = sandboxed(sm);

SandboxManager timed();
timed.setWallTimeLimit(100);
Program pt = sandboxed(timed);

SandboxManager limited();
limited.setMemoryLimit(1024 * 1024);
Program pm = sandboxed(limited);

foreach string kind in (Kinds) {
    # a cancellation requested by another thread
    printf("cancel-%s -> %s\n", kind, run_stopped(sub (Counter started) { spin(kind, 0, started); },
        sub (int tid) { cancel_thread(tid, "t"); }));

    # the request of a cancellation scope, made by another thread; the scope is released when the closure exits: its
    # request is withdrawn only by its release, and the object lives on while the requesting thread still holds it, so
    # without the release, the catch block of run_stopped() would be cancelled again by the scope at its first
    # cancellation point, depending on when that thread drops its reference
    {
        Queue scopes();
        printf("scope-cancel-%s -> %s\n", kind, run_stopped(sub (Counter started) {
                CancellationScope s();
                on_exit s.release();
                scopes.push(s);
                spin(kind, 0, started);
            }, sub (int tid) { scopes.get().cancel("s"); }));
    }

    # active scopes without a request: no walk of the scopes
    printf("scoped-%s -> %s\n", kind, run_scoped(int sub () { return spin(kind, Iterations); }));

    # an interrupt of the sandbox requested by another thread
    printf("interrupt-%s -> %s\n", kind, run_stopped(
        sub (Counter started) { p.callFunction("call", \spin(), (kind, 0, started)); },
        sub (int tid) { sm.requestInterrupt(); }));
    sm.clearInterrupt();

    # a cleared interrupt does not stop the loop, and no check looks up the sandbox manager
    printf("cleared-%s -> %s\n", kind,
        run_counted(int sub () { return p.callFunction("call", \spin(), (kind, Iterations)); }, False));

    # an interrupt of another sandbox makes the checks look up the manager, which has no interrupt requested
    SandboxManager other();
    other.requestInterrupt();
    printf("other-%s -> %s\n", kind,
        run_counted(int sub () { return p.callFunction("call", \spin(), (kind, Iterations)); }, True));
    other.clearInterrupt();

    # no request: no lookup, also outside a sandbox
    printf("none-%s -> %s\n", kind, run_counted(int sub () { return spin(kind, Iterations); }, False));

    # a manager destroyed with its interrupt requested leaves none requested
    {
        SandboxManager gone();
        gone.requestInterrupt();
    }
    printf("destroyed-%s -> %s\n", kind, run_counted(int sub () { return spin(kind, Iterations); }, False));

    # the wall time limit of the call, expired by the watchdog thread
    try {
        pt.callFunction("call", \spin(), (kind, 0));
        printf("timeout-%s -> no error\n", kind);
    } catch (hash<ExceptionInfo> ex) {
        printf("timeout-%s -> %s\n", kind, stopped(ex));
    }

    # the memory limit of the sandbox, exceeded by the loop
    try {
        pm.callFunction("call", \grow(), kind);
        printf("memory-%s -> no error\n", kind);
    } catch (hash<ExceptionInfo> ex) {
        printf("memory-%s -> %s\n", kind, ex.err);
    }
}

# a clear of an interrupt made in the middle of its request (debug builds: the hook of
# dbg_sandbox_interrupt_request_window() clears it right before the request sets its bit): the count of requested
# interrupts, which a check reads first, stays at least the number of other managers with a pending interrupt, so a
# check right after the clear still sees the pending interrupt of another sandbox
{
    SandboxManager pending();
    pending.requestInterrupt();
    int count = Counted ? call_function("dbg_sandbox_interrupt_request_window") : 1;
    printf("request-window -> %s\n", count >= 1 ? "ok" : sprintf("the count of requested interrupts was %d", count));
    pending.clearInterrupt();
}
# and no interrupt is left requested afterwards
printf("after-window -> %s\n", run_counted(int sub () { return spin("while", Iterations); }, False));
