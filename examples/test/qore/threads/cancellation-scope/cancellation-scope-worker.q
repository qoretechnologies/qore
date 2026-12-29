#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# runs the cases of the cancellation scope test (issue #7941) and prints one line per case: "<case>|<result>"
# usage: cancellation-scope-worker.q
#
# Every interleaving is forced: requests are made with CancellationScope::cancel(), with a timeout of 0 (requested at
# once), with dbg_cancel_scope_fire() (the deadline as the watchdog fires it) and with Queues between the threads; no
# case depends on timing.

%modern
%no-child-restrictions

#! True in builds with the debug hooks and counters
const Counted = Option::HAVE_LIBRARY_DEBUGGING;

#! the safety limit for a wait of the main thread; the cases never reach it
const Timeout = 60s;

#! the code of the sandboxed Programs: it may not control threads (PO_NO_THREAD_CONTROL)
const SandboxedSource = "
%modern

# a cancellation point
sub cp() {
    for (int i = 0; i < 1; ++i) {
    }
}

# what the next cancellation point raises
string sub at_cp() {
    try {
        cp();
        return \"none\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.arg.typeCode() == NT_HASH ? \"/\" + ex.arg.source : \"\");
    }
}

# a scope of the current thread needs no thread control; its request is raised at the next cancellation point
string sub own_scope() {
    CancellationScope s();
    bool won = s.cancel(\"sandboxed\");
    string r = at_cp();
    bool own;
    try {
        cp();
    } catch (hash<ExceptionInfo> ex) {
        own = s.isOwn(ex);
    }
    s.release();
    return sprintf(\"%y:%s:%y:%s\", won, r, own, at_cp());
}

# a request of the scope of another thread needs thread control
string sub other_scope(CancellationScope s) {
    try {
        s.cancel(\"from the sandbox\");
        return \"requested\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a requested scope does not hide a memory limit: the limit is raised first
string sub scope_and_memory_limit() {
    CancellationScope s();
    s.cancel(\"scope\");
    string str;
    string r;
    try {
        str = strmul(\"x\", 4 * 1024 * 1024);
        cp();
        r = \"none\";
    } catch (hash<ExceptionInfo> ex) {
        r = ex.err;
    }
    remove str;
    s.release();
    return r;
}

# a requested scope does not hide a Program interrupt or a request of the host, which the host made before the
# call: they are raised first, and stay pending after the release
string sub scope_and_pending() {
    CancellationScope s();
    s.cancel(\"scope\");
    string first = at_cp();
    s.release();
    return sprintf(\"%s:%s\", first, at_cp());
}

# a scope that the sandbox keeps after its call returns
our *CancellationScope planted;
our list<CancellationScope> planted_list = ();

CancellationScope sub plant() {
    planted = new CancellationScope(1h, \"planted\");
    return planted;
}

int sub plant_many(int n) {
    try {
        for (int i = 0; i < n; ++i) {
            planted_list += new CancellationScope();
        }
    } catch (hash<ExceptionInfo> ex) {
    }
    return planted_list.size();
}

bool sub cancel_planted(string reason) {
    return planted.cancel(reason);
}

# what the code of the sandbox sees of the request of a scope of its caller
our hash<auto> seen;

sub observe() {
    seen.info = thread_cancel_info();
    try {
        cp();
    } catch (hash<ExceptionInfo> ex) {
        seen.arg = ex.arg;
        seen.desc = ex.desc;
        rethrow;
    }
}

# the scopes of a thread are capped, and their memory is charged to the sandbox
string sub many_scopes(int n) {
    list<CancellationScope> l = ();
    try {
        for (int i = 0; i < n; ++i) {
            l += new CancellationScope();
        }
        return sprintf(\"created %d\", l.size());
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s after %d\", ex.err, l.size());
    }
}
";

#! the code of a sandboxed Program whose class is imported into a Program of the host: its methods enter the
#! sandboxed Program when the host's code calls them (qore#7202)
const ForeignSandboxedSource = "
%modern

public class ScopeKeeper {
    public {
        *CancellationScope kept;
    }

    # creates a scope that the object keeps after the call returns
    CancellationScope keep() {
        kept = new CancellationScope(1s, \"kept\");
        return kept;
    }

    # requests the scope kept
    bool cancelKept(string reason) {
        return kept.cancel(reason);
    }

    # what the code itself and host code that it calls see of the request of a scope that it created
    string ownScope(code probe) {
        CancellationScope s(NOTHING, \"tenant secret\");
        s.cancel(\"tenant reason\");
        *hash<auto> own = thread_cancel_info();
        *hash<auto> host = probe();
        s.release();
        return sprintf(\"own:%y:%y,host:%y:%y\", exists own.reason, exists own.scope_id, exists host.reason,
            exists host.scope_id);
    }
}

sub export_to(Program target) {
    target.importClass(\"ScopeKeeper\");
}
";

#! the code of the host's Program that the class of ForeignSandboxedSource is imported into
const HostSource = "
%modern

sub cp() {
    for (int i = 0; i < 1; ++i) {
    }
}

string sub at_cp() {
    try {
        cp();
        return \"none\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# fire: fires the deadline of the scope as the watchdog does; missing in builds without the debug hooks
string sub planted(*code fire) {
    ScopeKeeper o();
    CancellationScope s = o.keep();
    list<string> l = ();
    l += sprintf(\"active:%y\", s.isActive());
    l += fire ? sprintf(\"fire:%y\", fire(s)) : \"fire:skipped\";
    l += \"host:\" + at_cp();
    l += sprintf(\"later-cancel:%y\", o.cancelKept(\"later\"));
    l += \"host-after:\" + at_cp();
    return l.join(\",\");
}

string sub creator() {
    ScopeKeeper o();
    return o.ownScope(*hash<auto> sub () { return thread_cancel_info(); });
}
";

# a cancellation point
sub cp() {
    for (int i = 0; i < 1; ++i) {
    }
}

#! describes a cancellation exception: "<err>/<source>/<reason>/<expired>"
string sub describe(hash<ExceptionInfo> ex) {
    if (ex.arg.typeCode() != NT_HASH) {
        return ex.err;
    }
    return sprintf("%s/%s/%s/%s", ex.err, ex.arg.source, ex.arg.reason ?? "-", ex.arg.expired ? "expired" : "requested");
}

#! what the next cancellation point raises: "none" or the described exception
string sub at_cp() {
    try {
        cp();
        return "none";
    } catch (hash<ExceptionInfo> ex) {
        return describe(ex);
    }
}

#! the exception that the next cancellation point raises, or nothing
*hash<ExceptionInfo> sub ex_at_cp() {
    try {
        cp();
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
}

#! prints the result of a case
sub out(string name, string result) {
    printf("%s|%s\n", name, result);
    flush();
}

#! runs code in a new thread and returns its result; an exception is returned as "EXCEPTION:<err>: <desc>"
auto sub in_thread(code c) {
    Queue res();
    background sub () {
        try {
            res.push({"v": c()});
        } catch (hash<ExceptionInfo> ex) {
            res.push({"v": sprintf("EXCEPTION:%s: %s", ex.err, ex.desc)});
        }
    }();
    return res.get(Timeout).v;
}

#! a request of the scope's own thread, the exception's argument and the request's stickiness
sub basic() {
    out("basic", in_thread(string sub () {
        CancellationScope s(NOTHING, "own reason");
        list<string> l = ();
        l += sprintf("active:%y", s.isActive());
        l += sprintf("requested:%y", s.isRequested());
        l += sprintf("tc-before:%y", thread_cancelled());
        l += sprintf("cancel:%y", s.cancel());
        *hash<ExceptionInfo> ex = ex_at_cp();
        l += describe(ex);
        l += sprintf("own:%y", s.isOwn(ex));
        l += sprintf("id:%y", ex.arg.scope_id == s.getId());
        l += sprintf("tid:%y", ex.arg.tid == gettid() && s.getThreadId() == gettid());
        l += sprintf("desc:%y", ex.desc =~ /thread [0-9]+ cancelled by cancellation scope [0-9]+: own reason$/);
        # an untyped hash, so that handlers of any exception can read keys of other errors' arguments (qore#8313)
        l += sprintf("untyped:%y", ex.arg.fullType() == "hash<auto>");
        # an error code that is an inline short string, and an exception without an argument
        hash<ExceptionInfo> short_ex = ex;
        short_ex.err = "E";
        l += sprintf("short:%y", s.isOwn(short_ex));
        short_ex.err = "THREAD-CANCELLED";
        remove short_ex.arg;
        l += sprintf("no-arg:%y", s.isOwn(short_ex));
        # a hash that only names the scope is not the argument of its exceptions: here a modified copy of the real
        # argument, which keeps the scope's ID
        hash<auto> forged = ex.arg;
        forged.reason = "forged";
        short_ex.arg = forged;
        l += sprintf("forged:%y:%y", forged.scope_id == s.getId(), s.isOwn(short_ex));
        # sticky until the release
        l += "again:" + at_cp();
        l += sprintf("tc:%y", thread_cancelled());
        hash<ThreadCancelInfo> info = thread_cancel_info();
        l += sprintf("info:%s:%y", info.source, info.scope_id == s.getId());
        s.release();
        l += "released:" + at_cp();
        l += sprintf("tc-after:%y", thread_cancelled());
        l += sprintf("info-after:%y", thread_cancel_info());
        l += sprintf("state:%y:%y:%y", s.isActive(), s.isRequested(), s.isExpired());
        # idempotent; a released scope takes no request
        s.release();
        l += sprintf("cancel-released:%y", s.cancel());
        l += sprintf("deadline:%y", s.getDeadline());
        return l.join(",");
    }));
}

#! what a handler of any exception sees for a cancellation, as handlers that read the HTTP status of an error do:
#! "<err>:<status_code ?? -1>:<body>:<reason>:<keys of the argument>" (qore#8313: an unknown key of a hashdecl argument
#! raised INVALID-MEMBER)
string sub generic_handler(code c) {
    try {
        c();
        return "none";
    } catch (hash<ExceptionInfo> ex) {
        int code = ex.arg.status_code ?? -1;
        *string body = ex.arg.body;
        return sprintf("%s:%d:%y:%s:%s", ex.err, code, body, ex.arg.reason ?? "-", ex.arg.keys().join("/"));
    }
}

#! a cancellation exception reaches handlers of any exception as THREAD-CANCELLED with its reason (qore#8313)
sub generic() {
    Queue to_main();
    Queue from_main();
    Queue res();
    int tid = background sub () {
        list<string> l = ();
        try {
            # an external request that cancels a blocking wait, as it cancels a blocking read of a client
            to_main.push(True);
            l += "thread:" + generic_handler(sub () { from_main.get(Timeout); });
            # the request is still pending, and thread_cancel_info() still returns a hash<ThreadCancelInfo>, with the
            # keys of the argument
            l += "info:" + thread_cancel_info().fullType() + ":" + sort(thread_cancel_info().keys()).join("/");
            clear_thread_cancel();
            # the request of a scope
            {
                CancellationScope s(NOTHING, "scope reason");
                s.cancel();
                l += "scope:" + generic_handler(\cp());
                # the request is sticky: the next exception is the scope's own exception
                l += sprintf("own:%y", s.isOwn(ex_at_cp()));
                s.release();
            }
            l += "after:" + at_cp();
            # an external request without a reason
            to_main.push(True);
            l += "noreason:" + generic_handler(sub () { from_main.get(Timeout); });
            clear_thread_cancel();
        } catch (hash<ExceptionInfo> ex) {
            l += sprintf("EXCEPTION:%s: %s", ex.err, ex.desc);
        }
        res.push(l.join(","));
    }();
    to_main.get(Timeout);
    cancel_thread(tid, "external reason");
    to_main.get(Timeout);
    cancel_thread(tid);
    out("generic handler", res.get(Timeout));
}

#! a timeout of 0 or less is a scope requested at once by its deadline
sub at_once() {
    out("at once", in_thread(string sub () {
        list<string> l = ();
        foreach auto t in ((0, -1, 0s)) {
            CancellationScope s(t);
            *hash<ExceptionInfo> ex = ex_at_cp();
            l += sprintf("%s:%y:%y", describe(ex), s.isExpired(), ex.desc =~ /deadline of 0 ms exceeded$/);
        }
        return l.join(",");
    }));
}

#! a longer function with a foreach, called twice
sub long_function() {
    out("long function", in_thread(string sub () {
        int x = 3;
        code f = string sub () {
            try {
                x = x * 3 + x % 7 + x * 5 + x % 11 + x * 13 + x % 17 + x * 19 + x % 23 + x * 29 + x % 31 + x * 37;
                x = x % 41 + x * 3 + x % 43 + x * 5 + x % 47 + x * 7 + x % 53 + x * 11 + x % 59 + x * 13 + x % 61;
                x = x % 67 + x * 3 + x % 71 + x * 5 + x % 73 + x * 7 + x % 79 + x * 11 + x % 83 + x * 13 + x % 89;
                foreach int i in ((1, 2, 3)) {
                    x += i;
                }
                return "none";
            } catch (hash<ExceptionInfo> ex) {
                return describe(ex);
            }
        };
        CancellationScope s();
        s.cancel("long");
        string r = f();
        s.release();
        return r + "," + f();
    }));
}

#! the deadline as the watchdog fires it; the first request wins
sub deadline_fire() {
    if (!Counted) {
        # firing the deadline as the watchdog does needs the debug hook of the library
        out("deadline fire", "skipped");
    } else {
        deadline_fire_hook();
    }
    # the first request wins; the watchdog's fire after it is checked with the debug hook only
    out("first wins", in_thread(string sub () {
        CancellationScope s(1h, "budget");
        list<string> l = ();
        l += sprintf("cancel:%y", s.cancel("first"));
        l += sprintf("cancel:%y", s.cancel("second"));
        if (Counted) {
            l += sprintf("fire:%y", call_function("dbg_cancel_scope_fire", s));
        }
        l += describe(ex_at_cp());
        return l.join(",");
    }));
}

#! the deadline as the watchdog fires it, with the debug hook of the library
sub deadline_fire_hook() {
    out("deadline fire", in_thread(string sub () {
        CancellationScope s(1h, "budget");
        list<string> l = ();
        l += sprintf("deadline:%y", s.getDeadline() > now_us() + 59m);
        l += sprintf("fire:%y", call_function("dbg_cancel_scope_fire", s));
        *hash<ExceptionInfo> ex = ex_at_cp();
        l += describe(ex);
        l += sprintf("desc:%y", ex.desc =~ /deadline of 3600000 ms exceeded: budget$/);
        l += sprintf("fire-again:%y", call_function("dbg_cancel_scope_fire", s));
        l += sprintf("cancel-after:%y", s.cancel("late"));
        s.release();
        l += at_cp();
        return l.join(",");
    }));
}

#! a real deadline ends a blocked wait (the watchdog thread)
sub real_deadline() {
    out("real deadline", in_thread(string sub () {
        CancellationScope s(50, "short");
        Queue q();
        try {
            q.get();
            return "not woken";
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s:%y", describe(ex), s.isOwn(ex));
        }
    }));
}

#! the overlap of Qorus #1402 without Qorus: a budget scope expires and an external request is made while
#! cancellation is deferred; \a order is the order of the two requests
string sub overlap(string order, bool own_handled_first = False) {
    Queue to_main();
    Queue from_main();
    Queue res();
    int tid = background sub () {
        hash<auto> r;
        try {
            CancellationScope budget(1h, "mount budget");
            try {
                if (own_handled_first) {
                    budget.cancel("own");
                    cp();
                } else {
                    defer_thread_cancel(sub () {
                        if (order == "scope first") {
                            budget.cancel("budget");
                        }
                        to_main.push("cancel");
                        from_main.get();
                        if (order == "external first") {
                            budget.cancel("budget");
                        }
                        # nothing is raised while deferred
                        cp();
                    });
                    cp();
                }
                r.step = "completed";
            } catch (hash<ExceptionInfo> ex) {
                if (!budget.isOwn(ex)) {
                    r.budget = "rethrown";
                    rethrow;
                }
                budget.release();
                r.budget = "own";
                if (own_handled_first) {
                    # the external request arrives after the budget handled its own
                    defer_thread_cancel(sub () {
                        to_main.push("cancel");
                        from_main.get();
                    });
                }
                throw "MOUNT-BUDGET-EXCEEDED", ex.desc;
            }
        } catch (hash<ExceptionInfo> ex) {
            r.outer = describe(ex);
            r.pending = thread_cancelled();
            r.next = at_cp();
            clear_thread_cancel();
            r.cleared = at_cp();
        }
        res.push(r);
    }();
    to_main.get(Timeout);
    cancel_thread(tid, "independent shutdown");
    from_main.push(True);
    hash<auto> r = res.get(Timeout);
    return sprintf("budget:%s,outer:%s,pending:%y,next:%s,cleared:%s", r.budget, r.outer, r.pending, r.next,
        r.cleared);
}

sub overlaps() {
    out("overlap scope first", overlap("scope first"));
    out("overlap external first", overlap("external first"));
    out("overlap own first", overlap("own first", True));
}

#! scopes nest; the outermost request is raised first; release out of LIFO order
sub nesting() {
    out("nesting", in_thread(string sub () {
        list<string> l = ();
        CancellationScope outer();
        CancellationScope inner();
        outer.cancel("outer");
        *hash<ExceptionInfo> ex = ex_at_cp();
        l += sprintf("outer:%y:%y", outer.isOwn(ex), inner.isOwn(ex));
        inner.cancel("inner");
        ex = ex_at_cp();
        l += sprintf("both:%s", ex.arg.reason);
        inner.release();
        l += "inner-released:" + at_cp();
        outer.release();
        l += "outer-released:" + at_cp();
        return l.join(",");
    }));
    out("out of order", in_thread(string sub () {
        list<string> l = ();
        CancellationScope a();
        CancellationScope b();
        CancellationScope c();
        b.release();
        c.cancel("c");
        l += at_cp();
        a.release();
        l += at_cp();
        a.cancel("a");
        l += at_cp();
        c.release();
        l += at_cp();
        CancellationScope d();
        d.cancel("d");
        l += at_cp();
        d.release();
        l += at_cp();
        return l.join(",");
    }));
    out("run", in_thread(string sub () {
        list<string> l = ();
        int id;
        try {
            CancellationScope::run(0, "run", sub () {
                cp();
            });
            l += "completed";
        } catch (hash<ExceptionInfo> ex) {
            l += describe(ex);
            id = ex.arg.scope_id;
        }
        l += at_cp();
        l += sprintf("value:%y", CancellationScope::run(NOTHING, NOTHING, int sub (int a, int b) { return a + b; },
            1, 2));
        return l.join(",");
    }));
}

#! a scope released by another thread, and release() called by another thread
sub foreign() {
    Queue to_main();
    Queue from_main();
    Queue res();
    background sub () {
        list<string> l = ();
        {
            CancellationScope s();
            s.cancel("foreign");
            to_main.push(s);
        }
        # the main thread holds the last reference; the requested scope is still active until it is released there
        defer_thread_cancel(sub () {
            from_main.get();
        });
        int walks = Counted ? call_function("dbg_get_cancel_scope_walk_count") : 0;
        l += "after-foreign-release:" + at_cp();
        if (Counted) {
            # one walk, which found the bit stale and cleared it
            l += sprintf("walks:%d", call_function("dbg_get_cancel_scope_walk_count") - walks);
            walks = call_function("dbg_get_cancel_scope_walk_count");
            cp();
            l += sprintf("walks-after:%d", call_function("dbg_get_cancel_scope_walk_count") - walks);
        } else {
            # the walks of the scopes are counted by the debug hooks of the library only
            l += "walks:skipped";
        }
        res.push(l.join(","));
    }();
    CancellationScope s = to_main.get(Timeout);
    string err;
    try {
        s.release();
        err = "released";
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    bool active = s.isActive();
    # the destructor releases the scope in this thread
    remove s;
    from_main.push(True);
    out("foreign", sprintf("release:%s,active:%y,%s", err, active, res.get(Timeout)));
}

#! a scope that outlives its thread is released when the thread ends
sub outlives_thread() {
    Queue res();
    int tid = background sub () {
        CancellationScope s();
        res.push(s);
    }();
    CancellationScope s = res.get(Timeout);
    thread_join(tid);
    out("outlives thread", sprintf("active:%y,cancel:%y,release:%s", s.isActive(), s.cancel(), (string sub () {
        try {
            s.release();
            return "ok";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    })()));
}

#! a scope leaked by a ThreadPool task is released when the task ends, and never cancels the next task
sub pool_leak() {
    ThreadPool tp(1, 1);
    Queue res();
    tp.submit(sub () {
        CancellationScope s();
        s.cancel("leaked");
        res.push(s);
    });
    CancellationScope s = res.get(Timeout);
    tp.submit(sub () {
        res.push(sprintf("%s:%y", at_cp(), thread_cancelled()));
    });
    string next = res.get(Timeout);
    # a scope leaked without a request: a later request reaches no task
    tp.submit(sub () {
        res.push(new CancellationScope());
    });
    CancellationScope s2 = res.get(Timeout);
    # the pool has one worker: the next task runs once the task that leaked the scope has ended
    tp.submit(sub () {
        res.push(True);
    });
    res.get(Timeout);
    bool won = s2.cancel("too late");
    tp.submit(sub () {
        res.push(at_cp());
    });
    string next2 = res.get(Timeout);
    tp.stop();
    out("pool leak", sprintf("active:%y,next:%s,active2:%y,cancel2:%y,next2:%s", s.isActive(), next, s2.isActive(), won,
        next2));
}

#! clear_thread_cancel() never withdraws the request of a scope; a release never withdraws an external request
sub clear_and_release() {
    out("clear vs scope", in_thread(string sub () {
        CancellationScope s();
        s.cancel("scope");
        clear_thread_cancel();
        string r = at_cp();
        s.release();
        return r + "," + at_cp();
    }));
    Queue to_main();
    Queue from_main();
    Queue res();
    int tid = background sub () {
        list<string> l = ();
        CancellationScope s();
        defer_thread_cancel(sub () {
            to_main.push(True);
            from_main.get();
        });
        s.cancel("scope");
        hash<ThreadCancelInfo> info = thread_cancel_info();
        l += "info:" + info.source;
        l += at_cp();
        s.release();
        l += at_cp();
        l += sprintf("tc:%y", thread_cancelled());
        clear_thread_cancel();
        l += at_cp();
        res.push(l.join(","));
    }();
    to_main.get(Timeout);
    cancel_thread(tid, "external");
    from_main.push(True);
    out("release vs external", res.get(Timeout));
}

#! a request of a scope is deferred like an external one; a scope released in the deferral delivers nothing
class DtorProbe {
    private {
        CancellationScope s;
        Queue res;
    }

    constructor(CancellationScope s, Queue res) {
        self.s = s;
        self.res = res;
    }

    destructor() {
        # the destructor of a trusted class runs with the request deferred
        res.push(at_cp());
    }
}

sub deferrals() {
    out("deferral", in_thread(string sub () {
        list<string> l = ();
        CancellationScope s();
        s.cancel("deferred");
        l += defer_thread_cancel(string sub () {
            return "in:" + at_cp();
        });
        l += "after:" + at_cp();
        s.release();
        CancellationScope s2();
        defer_thread_cancel(sub () {
            s2.cancel("released in deferral");
            s2.release();
        });
        l += "released:" + at_cp();
        return l.join(",");
    }));
    out("destructor deferral", in_thread(string sub () {
        Queue res();
        CancellationScope s();
        s.cancel("dtor");
        {
            DtorProbe p(s, res);
        }
        # the scope's request is pending: the result is taken with it deferred
        string in_dtor = defer_thread_cancel(string sub () { return res.get(); });
        string after = at_cp();
        s.release();
        return sprintf("in:%s,after:%s", in_dtor, after);
    }));
}

#! a wait in the destructor of a trusted class is woken only by a sandbox limit, not by the request of a scope
class WaitProbe {
    private {
        Queue res;
    }

    constructor(Queue res) {
        self.res = res;
    }

    destructor() {
        int wakes = call_function("dbg_get_cancel_wake_count");
        Queue q();
        string r;
        try {
            q.get(300);
            r = "got";
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
        res.push(sprintf("%s:%d", r, call_function("dbg_get_cancel_wake_count") - wakes));
    }
}

sub limits_only_wait() {
    if (!Counted) {
        out("limits only wait", "skipped");
        return;
    }
    Queue scope_q();
    Queue res();
    int tid = background sub () {
        CancellationScope s();
        scope_q.push(s);
        {
            WaitProbe p(res);
        }
        string after = at_cp();
        res.push(after);
    }();
    CancellationScope s = scope_q.get(Timeout);
    if (!call_function("dbg_wait_for_cancellable_wait", tid, 3600000)) {
        out("limits only wait", "not blocked");
        return;
    }
    s.cancel("in the destructor");
    string in_dtor = res.get(Timeout);
    string after = res.get(Timeout);
    out("limits only wait", sprintf("in:%s,after:%s", in_dtor, after));
}

#! the hint bit cleared while a request is made: the request made in the window is delivered
sub clear_window() {
    if (!Counted) {
        out("clear window", "skipped");
        return;
    }
    out("clear window", in_thread(string sub () {
        list<string> l = ();
        # a stale bit: a scope requested and released
        {
            CancellationScope a();
            a.cancel("stale");
        }
        CancellationScope s();
        call_function("dbg_cancel_scope_clear_window", s);
        int count = call_function("dbg_get_cancel_scope_clear_window_count");
        *hash<ExceptionInfo> ex = ex_at_cp();
        l += sprintf("window:%d", call_function("dbg_get_cancel_scope_clear_window_count") - count);
        l += describe(ex);
        l += sprintf("own:%y", s.isOwn(ex));
        s.release();
        l += at_cp();
        # the stale bit alone: cleared by the check, which makes no walk after that
        {
            CancellationScope b();
            b.cancel("stale");
        }
        cp();
        int walks = call_function("dbg_get_cancel_scope_walk_count");
        cp();
        l += sprintf("walks:%d", call_function("dbg_get_cancel_scope_walk_count") - walks);
        return l.join(",");
    }));
}

#! no walk of the scopes without a request
sub fast_path() {
    if (!Counted) {
        # the walks of the scopes are counted by the debug hooks of the library only
        out("fast path", "skipped");
        return;
    }
    out("fast path", in_thread(string sub () {
        CancellationScope s(1h);
        CancellationScope s2();
        int walks = call_function("dbg_get_cancel_scope_walk_count");
        int n = 0;
        for (int i = 0; i < 1000; ++i) {
            ++n;
        }
        return sprintf("walks:%d", call_function("dbg_get_cancel_scope_walk_count") - walks);
    }));
}

#! scopes in a sandbox: no thread control is needed for the current thread's scopes; they never hide a limit, an
#! interrupt or a request of the host; the cap and the memory charge
sub sandbox() {
    SandboxManager sm();
    Program p(PO_NO_THREAD_CONTROL | PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.parse(SandboxedSource, "sandboxed");

    out("sandbox own scope", in_thread(string sub () { return p.callFunction("own_scope"); }));

    # a scope of another thread
    Queue q();
    Queue done();
    int tid = background sub () {
        CancellationScope s();
        q.push(s);
        try {
            done.get();
        } catch (hash<ExceptionInfo> ex) {
            # the host's request of the scope
            s.release();
            done.get();
        }
    }();
    CancellationScope other = q.get(Timeout);
    out("sandbox other scope", p.callFunction("other_scope", other));
    out("host other scope", sprintf("%y", other.cancel("host")));
    remove other;
    done.push(True);
    thread_join(tid);

    # an interrupt of the sandbox, which the host code of the thread does not see
    out("sandbox interrupt", in_thread(string sub () {
        sm.requestInterrupt();
        string r = p.callFunction("scope_and_pending");
        sm.clearInterrupt();
        return r + ":" + p.callFunction("at_cp");
    }));

    # a request of the host, made while the thread defers it
    {
        Queue to_main();
        Queue from_main();
        Queue res();
        int ttid = background sub () {
            defer_thread_cancel(sub () {
                to_main.push(True);
                from_main.get();
            });
            string r;
            try {
                r = p.callFunction("scope_and_pending");
            } catch (hash<ExceptionInfo> ex) {
                r = "EXCEPTION:" + ex.err;
            }
            clear_thread_cancel();
            res.push(r + ":" + p.callFunction("at_cp"));
        }();
        to_main.get(Timeout);
        cancel_thread(ttid, "host");
        from_main.push(True);
        out("sandbox host", res.get(Timeout));
    }

    # memory limit
    SandboxManager limited();
    limited.setMemoryLimit(1024 * 1024);
    Program pm(PO_NO_THREAD_CONTROL | PO_NEW_STYLE);
    pm.setSandboxManager(limited);
    pm.parse(SandboxedSource, "limited");
    out("sandbox memory limit", in_thread(string sub () { return pm.callFunction("scope_and_memory_limit"); }));

    # the cap of the scopes of a thread
    out("sandbox cap", in_thread(string sub () { return p.callFunction("many_scopes", 1100); }));
    out("cap", in_thread(string sub () {
        list<CancellationScope> l = ();
        try {
            for (int i = 0; i < 1100; ++i) {
                l += new CancellationScope();
            }
            return "created";
        } catch (hash<ExceptionInfo> ex) {
            int n = l.size();
            # released scopes do not count
            splice l, 0, 1;
            l += new CancellationScope();
            return sprintf("%s after %d, then %d", ex.err, n, l.size());
        }
    }));

    # the memory of the scopes is charged to the sandbox
    SandboxManager small();
    small.setMemoryLimit(32 * 1024);
    Program ps(PO_NO_THREAD_CONTROL | PO_NEW_STYLE);
    ps.setSandboxManager(small);
    ps.parse(SandboxedSource, "small");
    string r = in_thread(string sub () { return ps.callFunction("many_scopes", 1000); });
    out("sandbox memory charge", r =~ /^SANDBOX-MEMORY-LIMIT after [0-9]+$/ ? "SANDBOX-MEMORY-LIMIT" : r);

    # a scope that a sandbox call creates and keeps is released when the call returns: its deadline never cancels
    # the host's code that runs on the thread after the call, and a later call cannot request it
    out("sandbox planted scope", in_thread(string sub () {
        CancellationScope s = p.callFunction("plant");
        list<string> l = ();
        l += sprintf("active:%y", s.isActive());
        # firing the deadline as the watchdog does needs the debug hook of the library; the rest runs in every build
        l += Counted ? sprintf("fire:%y", call_function("dbg_cancel_scope_fire", s)) : "fire:skipped";
        l += "host:" + at_cp();
        l += sprintf("later-cancel:%y", p.callFunction("cancel_planted", "later"));
        l += "host-after:" + at_cp();
        return l.join(",");
    }));
    # the scopes that a sandbox call keeps do not count against the scopes of the host's code on the thread
    out("sandbox planted cap", in_thread(string sub () {
        int planted = p.callFunction("plant_many", 1100);
        list<CancellationScope> l = ();
        for (int i = 0; i < 10; ++i) {
            l += new CancellationScope();
        }
        return sprintf("planted:%d,host:%d", planted, l.size());
    }));
    # code that did not create a scope sees neither its reason nor its ID; its creator still tells its own request
    out("sandbox redacted", in_thread(string sub () {
        CancellationScope s(NOTHING, "host secret");
        s.cancel("host reason");
        bool own;
        try {
            p.callFunction("observe");
        } catch (hash<ExceptionInfo> ex) {
            own = s.isOwn(ex);
        }
        s.release();
        hash<auto> seen = p.getGlobalVariable("seen");
        return sprintf("info:%s:%y:%y,arg:%s:%y:%y,desc:%y,own:%y", seen.info.source, exists seen.info.reason,
            exists seen.info.scope_id, seen.arg.source, exists seen.arg.reason, exists seen.arg.scope_id,
            seen.desc =~ /host|scope [0-9]/, own);
    }));
}

#! scopes that the methods of a sandbox's class create when the code of the host's Program that the class is imported
#! into calls them: each call is bounded as a call into the sandbox, and the sandbox is the scopes' creator (the code
#! of a sandboxed Program that runs in another Program without entering it is tested by run_unit_tests():
#! ut_cancel_scope_foreign_code())
sub foreign_sandbox() {
    SandboxManager sm();
    Program tenant(PO_NO_THREAD_CONTROL | PO_NEW_STYLE);
    tenant.setSandboxManager(sm);
    tenant.parse(ForeignSandboxedSource, "tenant");
    Program host_pgm(PO_NEW_STYLE);
    tenant.callFunction("export_to", host_pgm);
    # the host's code calls the methods in its own Program
    host_pgm.parse(HostSource, "host-program");

    # the scope that the call keeps is released when the call returns: its deadline never cancels the host's code
    # that runs on the thread after the call, and a later call cannot request it
    # firing the deadline as the watchdog does needs the debug hook of the library; without it the case runs
    # without the fire
    *code fire;
    if (Counted) {
        fire = bool sub (CancellationScope s) { return call_function("dbg_cancel_scope_fire", s); };
    }
    out("foreign sandbox planted scope", in_thread(string sub () { return host_pgm.callFunction("planted", fire); }));
    # the sandbox's code sees the reason and the ID of its own scope; the host's code that it calls does not
    out("foreign sandbox creator", in_thread(string sub () { return host_pgm.callFunction("creator"); }));
}

#! a request won but not published when the process forks is made again for the forking thread in the child
sub fork_republish() {
    if (!Counted) {
        out("fork republish", "skipped");
        return;
    }
    out("fork republish", in_thread(string sub () {
        hash<PipeInfo> pipe = File::getPipe();
        CancellationScope s();
        s.cancel("before fork");
        # as if the request had not been published yet
        call_function("dbg_cancel_scope_drop_bit");
        int pid = fork();
        if (!pid) {
            string r = at_cp();
            # the request stays pending until the release: the write to the pipe would raise it again
            s.release();
            pipe.write.write(r);
            pipe.write.close();
            exit(0);
        }
        pipe.write.close();
        string r = defer_thread_cancel(string sub () {
            string str = "";
            try {
                while (*binary b = pipe.read.readBinary(1024, Timeout)) {
                    str += b.toString();
                }
            } catch (hash<ExceptionInfo> ex) {
                # a child that hangs is ended, and the test fails instead of waiting for it
                kill(pid, SIGKILL);
                rethrow;
            }
            return str;
        });
        s.release();
        return r;
    }));
}

#! a TID that the child created with fork() abandons is released: a thread that gets it in the child is not the
#! abandoned thread, whose scopes it can neither request nor release
sub fork_tid_release() {
    if (!Counted) {
        out("fork tid release", "skipped");
        return;
    }
    Queue started();
    Queue done();
    int tid = background sub () {
        started.push(True);
        done.get();
    }();
    started.get();
    int count = call_function("dbg_get_thread_release_count", tid);
    hash<PipeInfo> pipe = File::getPipe();
    int pid = fork();
    if (!pid) {
        pipe.write.write(sprintf("%y", call_function("dbg_get_thread_release_count", tid) != count));
        pipe.write.close();
        exit(0);
    }
    pipe.write.close();
    string r = "";
    try {
        while (*binary b = pipe.read.readBinary(1024, Timeout)) {
            r += b.toString();
        }
    } catch (hash<ExceptionInfo> ex) {
        # a child that hangs is ended, and the test fails instead of waiting for it
        kill(pid, SIGKILL);
        done.push(True);
        rethrow;
    }
    done.push(True);
    thread_join(tid);
    out("fork tid release", "released:" + r);
}

basic();
generic();
at_once();
long_function();
deadline_fire();
real_deadline();
overlaps();
nesting();
foreign();
outlives_thread();
pool_leak();
clear_and_release();
deferrals();
limits_only_wait();
clear_window();
fast_path();
sandbox();
foreign_sandbox();
fork_republish();
fork_tid_release();
