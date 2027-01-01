#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by ExitBlockStack-<n>.qtest: exit blocks (on_exit, on_success, on_error) of functions that are called at every
# offset near the end of the stack, or of a sandbox's stack limit (the last argument, in bytes); prints one
# "form|calls|not done|done twice|errors" line for each form

%modern
%no-child-restrictions
%disable-warning non-existent-method-call

our Mutex m();
our RWLock rw();
our Gate g();
our Counter done(1);
#! the exit blocks that were registered with their work to do, and the work done
our int todo = 0;
our int work = 0;
our string log = "";

int sub deep(int n) { return deep(n + 1) + 1; }
int sub calm(int n) { return n + 1; }
sub release() { m.unlock(); ++work; }
sub log_line(string fmt) { log = vsprintf(fmt, argv); }
sub release_and_log(string name) { m.unlock(); ++work; log_line("%s: the lock %y was released", name, "m"); ++work; }

#! each form is called with less and less stack; what it takes it releases in an exit block
our hash<string, code> forms = {
    "probe": int sub () { return calm(1); },
    "on_exit": int sub () { m.lock(); ++todo; on_exit release(); return deep(1); },
    "on_exit, method": int sub () { m.lock(); ++todo; on_exit { m.unlock(); ++work; } return deep(1); },
    "on_exit, normal exit": int sub () { m.lock(); ++todo; on_exit release(); return calm(1); },
    "on_exit, no call": int sub () { m.lock(); ++todo; on_exit release(); return 1; },
    "on_error": int sub () { m.lock(); ++todo; on_error release(); return deep(1); },
    "on_success and on_error": int sub () {
        m.lock();
        ++todo;
        on_success release();
        on_error release();
        return calm(1);
    },
    "on_error and on_success": int sub () {
        m.lock();
        ++todo;
        on_error release();
        on_success release();
        return calm(1);
    },
    "other blocks first": int sub () {
        m.lock();
        ++todo;
        on_exit calm(1);
        on_error calm(2);
        on_exit release();
        return deep(1);
    },
    "on_exit twice": int sub () {
        m.lock();
        todo += 2;
        on_exit release();
        on_exit ++work;
        return deep(1);
    },
    "on_exit, with a log message": int sub () {
        m.lock();
        todo += 2;
        on_exit release_and_log("test");
        return deep(1);
    },
    # the block that runs first uses all the stack that it gets, and ends with an exception
    "after a block that fails": int sub () {
        m.lock();
        ++todo;
        on_exit release();
        on_exit deep(1);
        return calm(1);
    },
    "between blocks that fail": int sub () {
        m.lock();
        ++todo;
        on_exit deep(1);
        on_exit release();
        on_error deep(1);
        return deep(1);
    },
    # the exception that leaves the block has another name when the block that releases runs
    "rethrow with another error": int sub () {
        m.lock();
        ++todo;
        on_exit release();
        on_error rethrow "OTHER", $1.desc;
        return calm(1);
    },
    "rethrow with another error, method": int sub () {
        m.lock();
        ++todo;
        on_exit { m.unlock(); ++work; }
        on_error rethrow "OTHER", "text";
        return calm(1);
    },
    "rethrow with another error, on_error": int sub () {
        m.lock();
        ++todo;
        on_error release();
        on_success release();
        on_error rethrow "OTHER", "text";
        return calm(1);
    },
    "read-write lock": int sub () { rw.writeLock(); ++todo; on_exit { rw.writeUnlock(); ++work; } return deep(1); },
    "gate": int sub () { g.enter(); ++todo; on_exit { g.exit(); ++work; } return deep(1); },
    "two blocks": int sub () {
        m.lock();
        ++todo;
        on_exit release();
        rw.writeLock();
        ++todo;
        on_exit { rw.writeUnlock(); ++work; }
        return deep(1);
    },
    # the second block is never reached, so the first one must have checked the stack itself
    "return between two blocks": int sub () {
        m.lock();
        todo += 2;
        on_exit release_and_log("test");
        if (todo) {
            return 1;
        }
        on_exit calm(1);
        return 2;
    },
    # an on_success block does not take the check over for the blocks before other statements
    "return before on_success and on_error": int sub () {
        m.lock();
        todo += 2;
        on_exit release_and_log("test");
        if (todo) {
            return 1;
        }
        on_success calm(1);
        on_error calm(2);
        return 2;
    },
    "exception before on_success and on_error": int sub () {
        m.lock();
        todo += 2;
        on_exit release_and_log("test");
        if (todo) {
            throw "TEST";
        }
        on_success calm(1);
        on_error calm(2);
        return 2;
    },
    "block in an if statement in a block": int sub () {
        m.lock();
        ++todo;
        on_exit {
            if (todo) {
                on_exit calm(1);
                calm(1);
            }
            release();
        }
        return deep(1);
    },
    "block in a loop and a try in a block": int sub () {
        m.lock();
        ++todo;
        on_exit {
            foreach int i in (xrange(2)) {
                try {
                    on_exit calm(i);
                    calm(1);
                } catch (hash<ExceptionInfo> ex) {
                    # a refusal must not be lost here
                    rethrow;
                }
            }
            release();
        }
        return deep(1);
    },
    "block in a block": int sub () {
        m.lock();
        ++todo;
        on_exit {
            on_exit release();
            calm(1);
        }
        return deep(1);
    },
    "try in a block": int sub () {
        m.lock();
        ++todo;
        on_exit {
            try { calm(1); } catch (hash<ExceptionInfo> ex) { }
            release();
        }
        return deep(1);
    },
    "try around the function": int sub () {
        try {
            m.lock();
            ++todo;
            on_exit release();
            return deep(1);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") { rethrow; }
        }
        # the block has run when the catch block runs
        return m.lockOwner() ? 1000000 : 1;
    },
    "in a loop": int sub () {
        int rv = 0;
        for (int i = 0; i < 3; ++i) {
            m.lock();
            ++todo;
            on_exit release();
            rv = deep(i);
        }
        return rv;
    },
    "object": int sub () { Holder h(); return deep(1); },
    "object, function": int sub () { FunctionHolder h(); return deep(1); },
    "object, after a block that fails": int sub () { RunHolder h(); return deep(1); },
};

#! releases in its destructor
class Holder {
    constructor() { m.lock(); ++todo; }
    destructor() { on_exit { m.unlock(); ++work; } calm(1); }
}

#! releases in the block of its destructor that runs after one that fails
class RunHolder {
    constructor() { m.lock(); ++todo; }
    destructor() {
        on_exit { m.unlock(); ++work; }
        on_exit deep(1);
        calm(1);
    }
}

#! releases in a function that its destructor calls
class FunctionHolder {
    constructor() { m.lock(); ++todo; }
    destructor() { finish(); }
}
sub finish() { on_exit { m.unlock(); ++work; } calm(1); }

# frames of different sizes, so that the end of the stack is met at many offsets
int sub down(int p, int d, code w) {
    if (p) { return pad(p - 1, d, w, 1, "x") + 1; }
    if (d) { return down(0, d - 1, w) + 1; }
    return w();
}
int sub pad(int p, int d, code w, int a, string s) {
    return (p ? pad(p - 1, d, w, a + 1, s) : down(0, d, w)) + a + s.size();
}

int sub held() {
    int rv = 0;
    if (m.lockOwner()) { m.unlock(); ++rv; }
    if (rw.writeLockOwner()) { rw.writeUnlock(); ++rv; }
    if (g.numInside() > 0) { g.exit(); ++rv; }
    return rv;
}

#! the greatest depth at which the form can be called with the padding
int sub max_depth(int p) {
    int lo = 0;
    int hi = 200000;
    # Double the probe until it brackets the limit, then bisect. Starting at 100000
    # repeatedly overflows small stacks before the search reaches a depth that fits.
    int d = 512;
    while (lo < hi) {
        try {
            down(p, d, forms.probe);
            lo = d;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") { rethrow; }
            hi = d - 1;
        }
        d = lo && lo * 2 < hi ? lo * 2 : (lo + hi + 1) / 2;
    }
    return lo;
}

sub run_forms(int pads, int levels) {
    list<int> depths = map max_depth($1), xrange(0, pads);
    foreach hash<auto> f in (forms.pairIterator()) {
        if (f.key == "probe") { continue; }
        int calls = 0;
        int not_done = 0;
        int twice = 0;
        hash<string, int> errs();
        foreach int d in (depths) {
            int p = $#;
            # the levels at the end of the stack, and one far from it
            foreach int i in ((map $1 - 1, xrange(0, levels)) + (d / 2,)) {
                if (d - i < 0) { continue; }
                todo = work = 0;
                try {
                    down(p, d - i, f.value);
                } catch (hash<ExceptionInfo> ex) {
                    *hash<ExceptionInfo> e = ex;
                    while (e) { ++errs{e.err}; e = e.next; }
                }
                ++calls;
                if (work > todo) { ++twice; }
                if (held() || work < todo) { ++not_done; }
            }
        }
        printf("%s|%d|%d|%d|%s\n", f.key, calls, not_done, twice, (keys errs).join(","));
        flush();
    }
}

#! calls the code in a sandbox with the stack limit
sub governed(int limit, code f, list<auto> args) {
    SandboxManager sm();
    sm.setMaxStackSize(limit);
    sm.setUncontrolledApiPolicy(True);
    Program p(PO_NO_CHILD_PO_RESTRICTIONS);
    p.setSandboxManager(sm);
    SandboxManager::callGoverned(f, p, args);
}

sub main() {
    on_exit done.dec();
    int pads = (ARGV[1] ?? "8").toInt();
    int levels = (ARGV[2] ?? "40").toInt();
    int limit = (ARGV[3] ?? "0").toInt();
    if (!limit) {
        run_forms(pads, levels);
        return;
    }
    # with the stack limit of a sandbox, and of one outside it, if given
    code f = sub () { governed(limit, \run_forms(), (pads, levels)); };
    if (int outer = (ARGV[4] ?? "0").toInt()) {
        governed(outer, f, ());
    } else {
        f();
    }
}

if (int size = (ARGV[0] ?? "262144").toInt()) {
    set_default_thread_stack_size(size);
}
background main();
done.waitForZero();
