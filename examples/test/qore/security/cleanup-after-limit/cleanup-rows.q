#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cleanup of trusted code that sandboxed code calls, after a limit of the call has run out or its sandbox was
# interrupted.  Each row is a call of a sandbox in a thread of its own; it prints one line, and all lines are printed in
# the order of the rows, so that the output is the same in every execution mode and in a compiled program.
#
# Usage: cleanup-rows.q [<regular expression for the names of the rows to run>]

%modern
%no-child-restrictions

#! the limit of the calls, in milliseconds
const Limit = 200;
#! the time that another thread holds the locks: longer than the limit, much shorter than the time of the cleanups
const Held = 700;
#! the time of the cleanups after a limit
const CleanupTime = 5000;
#! how often a row runs at most if it ends too late
const Attempts = 4;
#! how often rows run again at most in the whole process: a busy machine makes a few rows late, a fault can make many
const MaxRepeats = 8;

#! what the sandboxed Program can call
const Code = "
auto sub call(code c) { return c(); }
sub loop() { while (True) {} }
sub in_exit(code c) { on_exit { usleep(1ms); c(); } while (True) {} }
sub in_exit_loop(code c) { on_exit { int i = 0; while (i < 10) { ++i; } c(); } while (True) {} }
class InDestructor {
    private { code c; }
    constructor(code c) { self.c = c; }
    destructor() { usleep(1ms); c(); }
}
sub in_destructor(code c) { InDestructor o(c); while (True) {} }
# calls without a loop that would take years
sub branch(int n, Counter made) {
    made.inc();
    if (n) { branch(n - 1, made); branch(n - 1, made); }
}
# the destructor of the builtin class calls cleanup() in the Program of the class
class Resource inherits AbstractThreadResource {
    private { code c; }
    constructor(code c) { self.c = c; set_thread_resource(self); }
    cleanup() { c(); }
}
sub in_resource(code c) { Resource o(c); delete o; }
sub in_late_exit(code c) { on_exit { usleep(300ms); c(); } }
sub in_exit_memory(code exceed, code note) {
    on_exit { list<auto> l = map strmul('y', 10000), xrange(50); note(l.size() + ' strings'); }
    exceed();
}
# keeps an object of the host at each level up to the stack limit, and runs until another limit ends it there
int sub deep(code make) {
    auto o = make();
    try {
        return deep(make) + 1;
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
        while (True) {}
    }
}
";

#! the first sandbox of the process is created and used in an exit block of the host, which began before there was any
/** The cleanup of the trusted code that it calls gets its time, and the host's block goes on as before
*/
string sub first_sandbox() {
    string rv = "not run";
    {
        on_exit {
            SandboxManager sm();
            sm.setWallTimeLimit(Limit);
            Program p(PO_NEW_STYLE | PO_NO_FILESYSTEM);
            p.parse(Code, "code");
            p.setSandboxManager(sm);
            bool cleaned = False;
            string err = "ok";
            try {
                p.callFunction("call", sub () { on_exit { usleep(1ms); cleaned = True; } while (True) {} });
            } catch (hash<ExceptionInfo> ex) {
                err = ex.err;
            }
            usleep(1ms);
            rv = sprintf("%s; %s", err, cleaned ? "cleaned" : "NOT cleaned");
        }
    }
    return rv;
}
string first = first_sandbox();

sub spin(int ms) {
    date end = now_us() + milliseconds(ms);
    while (now_us() < end) {}
}

#! a call of user code
int sub step(int i) {
    return i + 1;
}

#! makes n calls, one in the other: calls are check points of their own, and no loop or wait is reached
int sub steps(int n) {
    return n ? steps(n - 1) + 1 : 0;
}

#! calls that would take years
sub branch(int n) {
    if (n) {
        branch(n - 1);
        branch(n - 1);
    }
}

class Row {
    public {
        string name;
        #! the result, and what it must be
        string result = "not run";
    }

    private {
        SandboxManager sm();
        Program p(PO_NEW_STYLE | PO_NO_FILESYSTEM);
        #! what the host's code takes and gives back
        Mutex m();
        RWLock rw();
        Gate g();
        Queue q();
        #! what the host's code notes
        Queue notes();
        #! what exceeds the memory limit, in use until free() is called or the row ends
        list<string> data = ();
        #! runs the row
        code<auto(Row)> body;
        #! notes how long the call took
        int ms = 0;
        #! how many objects of the host the call has made (see DeepHolder)
        int made = 0;
        #! the names of the limits in the exception of the call
        *list<string> limits;
        #! True once the call has the block or the object whose cleanup is tested
        bool entered = False;
        #! True if the call has a limit of processor time
        bool cpu_limit = False;
        #! True if the call ended after its latest time
        bool late = False;
        #! how often rows ran again in this process
        static Sequence repeats();
    }
    public {
        #! how often this row ran again
        int repeated = 0;
    }

    constructor(string name, code<auto(Row)> body) {
        self.name = name;
        self.body = body;
        p.parse(Code, "sandbox");
        p.setSandboxManager(sm);
    }

    #! runs the row; one that ends after its latest time runs again, with a sandbox of its own
    /** A call that ends late only as the machine is busy ends in time in another run; one that gets more time in each
        run fails.  Only the time may differ: a run with another error or other notes than the first one fails the row.
        The test prints which rows ran again, as a fault that shows only sometimes can end late, too.
    */
    run() {
        runOnce();
        string first_result = result;
        while (late && repeated < Attempts - 1 && Row::repeats.next() < MaxRepeats) {
            ++repeated;
            Row again(name, body);
            again.runOnce();
            result = again.result;
            late = again.late;
            if (Row::withoutTime(result) != Row::withoutTime(first_result)) {
                result = sprintf("FAILED: another result in run %d: %s; first: %s", repeated + 1, result, first_result);
                break;
            }
        }
    }

    #! returns the result of a row as if its call had ended in time
    private static string withoutTime(string result) {
        return regex_subst(result, "after [0-9]+ ms, not in [0-9]+ - [0-9]+ ms", "in time", RE_Global);
    }

    private runOnce() {
        try {
            result = body(self);
        } catch (hash<ExceptionInfo> ex) {
            result = sprintf("FAILED %s: %s", ex.err, ex.desc);
        }
    }

    SandboxManager getManager() {
        return sm;
    }

    Program getProgram() {
        return p;
    }

    #! makes it a sandbox that trusts its code
    open() {
        sm.setUncontrolledApiPolicy(True);
    }

    setLimit(string kind) {
        switch (kind) {
            case "wall": sm.setWallTimeLimit(Limit); break;
            case "cpu": sm.setCPUTimeLimit(Limit); cpu_limit = True; break;
            case "memory": sm.setMemoryLimit(4 * 1024 * 1024); break;
            case "interrupt": break;
            default: throw "UNKNOWN", kind;
        }
    }

    #! runs until the limit ends it
    exceed(string kind) {
        if (kind == "memory") {
            while (True) { data += strmul("x", 10000); }
        }
        while (True) {}
    }

    #! allocates until the sandbox uses the given number of bytes
    /** The number includes up to 256 KB that the thread has reserved and gives back at its next check: a target must be
        further above the limit that it exceeds
    */
    fill(int bytes) {
        while (sm.getMemoryUsage() < bytes) {
            data += strmul("x", 10000);
        }
    }

    #! frees the memory
    free() {
        data = ();
    }

    #! what a host does in a cleanup: takes and gives back locks, writes and wakes
    cleanup(*int spin_ms) {
        if (spin_ms) {
            spin(spin_ms);
        }
        m.lock(); m.unlock();
        rw.writeLock(); rw.writeUnlock();
        g.enter(); g.exit();
        q.push(1);
        note("cleaned");
    }

    #! makes calls for two seconds: longer than calls go on outside of a cleanup, and more of them
    calls() {
        int n = 0;
        date end = now_us() + 2s;
        while (now_us() < end || n < 5000) {
            n = step(n);
        }
        note(n >= 5000 ? "all calls" : sprintf("%d calls", n));
    }

    note(string text) {
        notes.push(text);
    }

    noteMade() {
        ++made;
    }

    #! said by the call when it has the block or the object whose cleanup is tested
    enter() {
        entered = True;
    }

    #! True if the limit ran out before that, as on a busy machine: the call has tested nothing
    bool isUntested() {
        return !entered && !notes.size();
    }

    #! makes the next call a new one, after a call that tested nothing (see isUntested())
    /** What the code of that call held must have been released before: its notes are dropped
    */
    again() {
        entered = False;
        notes.clear();
    }

    #! the limits that the exception of the call names
    string reported() {
        return limits ? limits.join(" ") : "no limit";
    }

    #! waits for the lock, which another thread never gives back while the call runs
    waitForLock() {
        m.lock();
        on_exit m.unlock();
        note("locked");
    }

    Mutex getLock() {
        return m;
    }

    Queue getQueue() {
        return q;
    }

    #! calls the host's code from the sandbox; another thread holds the locks for held_ms from the start of the call,
    #! or until its end if it is negative
    string call(code c, int held_ms = 0, *string function) {
        Counter ended();
        Queue release();
        if (held_ms) {
            Counter ready(1);
            ended.inc();
            background sub () {
                on_exit ended.dec();
                m.lock();
                rw.readLock();
                g.enter();
                on_exit { g.exit(); rw.readUnlock(); m.unlock(); }
                ready.dec();
                if (held_ms > 0) {
                    usleep(held_ms * 1000);
                } else {
                    release.get();
                }
            }();
            ready.waitForZero();
        }
        string err = "returned";
        date start = now_us();
        try {
            p.callFunction(function ?? "call", c);
        } catch (hash<ExceptionInfo> ex) {
            # a cancellation of the thread stays pending until it is cleared
            clear_thread_cancel();
            # the first exception of the chain is that of the call
            while (ex.next) {
                ex = ex.next;
            }
            err = ex.err;
            if (ex.arg.typeCode() == NT_HASH) {
                limits = keys ex.arg;
            }
        }
        ms = (now_us() - start).durationMilliseconds();
        release.push(True);
        ended.waitForZero();
        return err;
    }

    #! what the call left: the notes, and whether its locks are free
    string left() {
        list<auto> l = ();
        while (notes.size()) {
            l += notes.get();
        }
        return sprintf("%s, lock %s", l ? (foldl $1 + " " + $2, l) : "nothing", isFree() ? "free" : "HELD");
    }

    private bool isFree() {
        bool free = !m.trylock();
        if (free) {
            m.unlock();
        }
        return free;
    }

    #! what the objects of a call at the stack limit left
    string leftDeep() {
        int cleaned = 0;
        while (notes.size()) {
            notes.get();
            ++cleaned;
        }
        return sprintf("%s, lock %s", made > 10 && cleaned == made ? "all" : sprintf("%d of %d", cleaned, made),
            isFree() ? "free" : "HELD");
    }

    #! says if the call ended between the two times
    /** A limit of processor time says nothing about how long the call takes on a loaded machine, so such a call has no
        latest time; its loops have no other end than the limit.

        The latest time of the other calls is at least just before the end of the next cleanup time: a call that wrongly
        gets one (more) ends after it, and a right one has room on a loaded machine.  A row where a wrong call ends
        earlier has its own latest time ("exact").  The row runs again if the call ended after it (see run()).
    */
    string took(int from, int to, bool exact = False) {
        if (!exact) {
            to = max(to, (from < CleanupTime - 500 ? CleanupTime : 2 * CleanupTime) - 100);
        }
        late = !cpu_limit && ms >= to;
        return ms >= from && !late
            ? "in time"
            : sprintf("after %d ms, not in %d - %d ms", ms, from, to);
    }
}

#! a trusted class with a cleanup in its destructor
class Holder {
    private { code c; }

    constructor(code c) {
        self.c = c;
    }

    destructor() {
        c();
    }
}

#! a trusted class whose objects the sandbox keeps up to its stack limit
class DeepHolder {
    private { Row r; }

    constructor(Row r) {
        self.r = r;
        r.noteMade();
    }

    destructor() {
        r.cleanup();
    }
}

#! a trusted class with a thread, whose end its destructor waits for
class ThreadOwner {
    private {
        Queue stop();
        WaitGroup running();
        Row r;
    }

    #! starts the thread, which works for this many milliseconds more when it is told to stop
    constructor(Row r, int work) {
        self.r = r;
        running.add();
        on_error running.done();
        # a static method: a closure in the background would hold the object, and the destructor would not run
        background ThreadOwner::work(stop, running, r, work);
    }

    destructor() {
        stop.push(True);
        running.wait();
        r.note("cleaned");
    }

    private static work(Queue stop, WaitGroup running, Row r, int work) {
        on_exit running.done();
        # nothing is reported from the thread if a limit ends it
        try {
            stop.get();
            if (work) {
                spin(work);
                r.note("ended");
            }
        } catch (hash<ExceptionInfo> ex) {}
    }
}

# the forms of a cleanup in the host's code; "over" is what ends the body of the block

sub on_exit_exception(Row r, string kind) {
    on_exit r.cleanup();
    r.enter();
    r.exceed(kind);
}

sub on_error_exception(Row r, string kind) {
    on_error r.cleanup();
    r.enter();
    r.exceed(kind);
}

sub destructor_exception(Row r, string kind) {
    Holder h(sub () { r.cleanup(); });
    r.enter();
    r.exceed(kind);
}

# the block is left normally, and the limit runs out in its exit block
sub on_exit_normal(Row r, string kind) {
    int i = 1;
    on_exit { r.cleanup(300); ++i; }
    r.enter();
    ++i;
}

sub on_success_normal(Row r, string kind) {
    int i = 1;
    on_success { r.cleanup(300); ++i; }
    r.enter();
    ++i;
}

int sub on_exit_return(Row r, string kind) {
    on_exit { r.cleanup(300); }
    r.enter();
    return 1;
}

sub on_exit_break(Row r, string kind) {
    while (True) {
        on_exit { r.cleanup(300); }
        r.enter();
        break;
    }
}

sub on_exit_nested(Row r, string kind) {
    on_exit {
        on_exit { r.cleanup(300); }
        r.note("outer");
    }
    r.enter();
}

const Forms = {
    "on_exit, exception": \on_exit_exception(),
    "on_error, exception": \on_error_exception(),
    "destructor, exception": \destructor_exception(),
    "on_exit, left normally": \on_exit_normal(),
    "on_success, left normally": \on_success_normal(),
    "on_exit, return": \on_exit_return(),
    "on_exit, break": \on_exit_break(),
    "on_exit in on_exit": \on_exit_nested(),
};

# the ways out of an exit block after which ordinary code must have no time left

sub leave_exception() {
    try {
        on_exit throw "OUT";
        int i = 1;
        ++i;
    } catch (hash<ExceptionInfo> ex) {}
}

sub leave_success_exception() {
    try {
        on_success { on_exit throw "OUT"; int i = 1; ++i; }
        int i = 1;
        ++i;
    } catch (hash<ExceptionInfo> ex) {}
}

sub leave_loop() {
    foreach int i in (xrange(1, 3)) {
        on_exit { int j = i; ++j; }
        if (i == 1) {
            continue;
        }
        if (i == 2) {
            break;
        }
    }
}

int sub leave_return() {
    foreach int i in (1, 2) {
        on_exit { int j = i; ++j; }
        on_exit { on_exit { int j = i; ++j; } if (i) { ++i; } }
        return i;
    }
    return 0;
}

sub leave_function_exception() {
    on_exit { int i = 1; ++i; throw "OUT"; }
    int i = 1;
    ++i;
}

list<Row> rows = ();
sub add(string name, code<auto(Row)> body) {
    if (!ARGV[0] || regex(name, ARGV[0])) {
        rows += new Row(name, body);
    }
}

sub add_forms(string kind, string form, code c, int held) {
    add(sprintf("%s: %s, lock %s", kind, form, held ? "held" : "free"), string sub (Row r) {
        r.setLimit(kind);
        string err;
        # a call whose limit ran out too early is made again; the row fails if this happens each time
        int calls = 0;
        do {
            err = r.call(sub () { c(r, kind); }, held);
        } while (r.isUntested() && ++calls < 10);
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 4000));
    });
}

# the time ends: a lock that is never given back, a loop that never ends
sub add_ends(string kind) {
    add(kind + ": lock never given back", string sub (Row r) {
        r.setLimit(kind);
        string err = r.call(sub () { on_exit r.waitForLock(); r.exceed(kind); }, -1);
        return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 4000));
    });
    add(kind + ": destructor, lock never given back", string sub (Row r) {
        r.setLimit(kind);
        string err = r.call(sub () { Holder h(sub () { r.waitForLock(); }); r.exceed(kind); }, -1);
        return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 4000));
    });
    add(kind + ": a loop without an end in the cleanup", string sub (Row r) {
        r.setLimit(kind);
        string err = r.call(sub () { on_exit { r.note("begun"); while (True) {} } r.exceed(kind); });
        return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 4000));
    });
}

foreach string kind in ("wall", "cpu", "memory") {
    foreach hash<auto> i in (Forms.pairIterator()) {
        # a memory limit is exceeded by the body only
        if (kind == "memory" && i.key !~ /exception/) {
            continue;
        }
        add_forms(kind, i.key, i.value, 0);
        add_forms(kind, i.key, i.value, Held);
    }
    # no time bound after a memory limit
    if (kind != "memory") {
        add_ends(kind);
    }
}

# the calls of a cleanup are granted while it has time, like its loops and waits
sub add_calls(string kind, string form, code c) {
    add(kind + ": many calls in the cleanup, " + form, string sub (Row r) {
        r.setLimit(kind);
        code call = sub () { c(r, kind); };
        string err = kind == "interrupt" ? interrupt(r, call) : r.call(call);
        return sprintf("%s; %s; %s", err, r.left(), r.took(2000, CleanupTime + 4000));
    });
}
sub calls_on_exit(Row r, string kind) {
    on_exit r.calls();
    r.exceed(kind);
}
sub calls_destructor(Row r, string kind) {
    Holder h(sub () { r.calls(); });
    r.exceed(kind);
}
foreach string kind in ("wall", "cpu", "memory", "interrupt") {
    add_calls(kind, "on_exit", \calls_on_exit());
    add_calls(kind, "destructor", \calls_destructor());
}

# the limit is found in the cleanup first, and stays pending: the calls after it end as if there had been no cleanup
sub add_calls_after(string kind) {
    add(kind + ": calls after a cleanup that was left normally", string sub (Row r) {
        r.setLimit(kind);
        code call = sub () {
            on_exit_normal(r, kind);
            branch(60);
            r.note("NO END");
        };
        string err = kind == "interrupt" ? interrupt(r, call) : r.call(call);
        return sprintf("%s; %s; %s", err, r.left(), r.took(Limit, 4000));
    });
}
map add_calls_after($1), ("wall", "interrupt");

# code of the sandbox gets the calls that it has outside of a cleanup, and the cleanup goes on after it
sub add_sandbox_calls(string kind) {
    add(kind + ": calls of the sandbox's code in the cleanup", string sub (Row r) {
        r.setLimit(kind);
        Counter made();
        code call = sub () {
            on_exit {
                # calls of the cleanup itself take nothing from those of the sandbox's code
                map step($1), xrange(1100);
                try {
                    r.getProgram().callFunction("branch", 60, made);
                } catch (hash<ExceptionInfo> ex) {
                    r.note(ex.err);
                }
                r.calls();
            }
            r.exceed(kind);
        };
        string err = kind == "interrupt" ? interrupt(r, call) : r.call(call);
        int n = made.getCount();
        return sprintf("%s; %s; %s; %s", err, r.left(), n >= 100 && n <= 1000 ? "at most 1000" : sprintf("%d calls", n),
            r.took(2000, CleanupTime + 4000));
    });
}
map add_sandbox_calls($1), ("wall", "memory", "interrupt");

# after the time, a cleanup further out has the calls of the code of the host
sub add_outer_calls(string kind) {
    add(kind + ": calls of an outer cleanup after the time", string sub (Row r) {
        r.setLimit(kind);
        code call = sub () {
            on_exit { r.note("begun"); branch(60); r.note("NO END"); }
            on_exit r.note(sprintf("%d calls", steps(200)));
            on_exit while (True) {}
            r.exceed(kind);
        };
        string err = kind == "interrupt" ? interrupt(r, call) : r.call(call);
        return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 4000));
    });
}
map add_outer_calls($1), ("wall", "interrupt");

# the limit is found in the cleanup first, which goes on; the other threads of the call end meanwhile
sub add_other_thread(string name, int limit, code c) {
    add("memory: " + name, string sub (Row r) {
        r.getManager().setMemoryLimit(limit);
        string err = r.call(sub () {
            Counter ready(1);
            Counter ended(1);
            background sub () {
                on_exit ended.dec();
                try {
                    ready.dec();
                    while (True) {}
                } catch (hash<ExceptionInfo> ex) {
                    r.note(ex.err);
                }
            }();
            ready.waitForZero();
            c(r, ended);
        });
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 15000));
    });
}
sub wait_other(Row r, Counter ended) {
    r.note(ended.waitForZero(20s) ? "STILL RUNNING" : "ended");
}
sub exceed_in_cleanup(Row r, Counter ended) {
    int i = 1;
    on_exit { r.fill(4900000); wait_other(r, ended); }
    ++i;
}
# the inner limit first, then in the same cleanup the outer one, which is the thread's
sub exceed_two_in_cleanup(Row r, Counter ended) {
    Row inner("inner", string sub (Row i) { return ""; });
    inner.setLimit("memory");
    inner.getProgram().callFunction("call", sub () {
        int i = 1;
        on_exit {
            r.fill(4500000);
            usleep(1ms);
            r.fill(5000000);
            wait_other(r, ended);
        }
        ++i;
    });
}
add_other_thread("another thread of the call ends while the cleanup goes on", 4 * 1024 * 1024,
    \exceed_in_cleanup());
add_other_thread("a thread of the outer call ends while the cleanup of the inner one goes on", 4600000,
    \exceed_two_in_cleanup());

# the limit that ended the call is the one that is reported, also when the sandbox's other limit (in milliseconds) and
# the time of the cleanups end after it, in the cleanup
sub add_first_limit(string kind, int other) {
    add(kind + " first, the other limit in the cleanup", string sub (Row r) {
        r.setLimit(kind);
        SandboxManager sm = r.getManager();
        if (kind == "wall") {
            sm.setCPUTimeLimit(other);
        } else {
            sm.setWallTimeLimit(other);
        }
        string err = r.call(sub () { on_exit { r.note("begun"); while (True) {} } r.exceed(kind); });
        return sprintf("%s, %s; %s; %s", err, r.reported(), r.left(), r.took(CleanupTime, CleanupTime + 4000));
    });
}
add_first_limit("wall", 1000);
add_first_limit("cpu", 3000);

add("two cleanups share the time", string sub (Row r) {
    r.setLimit("wall");
    string err = r.call(sub () {
        on_exit { r.note("second"); usleep(4s); r.note("FULL TIME"); }
        on_exit { usleep(3s); r.note("first"); }
        r.exceed("wall");
    });
    return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 1500));
});

add("a thread of the call shares the time", string sub (Row r) {
    r.setLimit("wall");
    Counter c(1);
    string err = r.call(sub () {
        background sub () {
            on_exit c.dec();
            try {
                on_exit { usleep(4s); r.note("FULL TIME"); }
                # the thread sees the limit when the first cleanup has used 3 seconds; the wait ends also if that
                # cleanup does not run, so that the program ends and the row fails
                defer_thread_cancel(sub () { r.getQueue().get(20s); });
                r.exceed("wall");
            } catch (hash<ExceptionInfo> ex) {}
        }();
        on_exit { usleep(3s); r.note("first"); r.getQueue().push(1); c.waitForZero(); r.note("second"); }
        r.exceed("wall");
    });
    return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime - 500, CleanupTime + 1500));
});

add("the sandbox's own exit block gets nothing", string sub (Row r) {
    r.setLimit("wall");
    string err = r.call(sub () { r.note("RUN"); }, 0, "in_exit");
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
});

# without a call before the check, as each call of the sandbox's code takes the mark of a cleanup away
add("a loop in the sandbox's own exit block gets nothing", string sub (Row r) {
    r.setLimit("wall");
    string err = r.call(sub () { r.note("RUN"); }, 0, "in_exit_loop");
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
});

add("the sandbox's own destructor gets nothing", string sub (Row r) {
    r.setLimit("wall");
    string err = r.call(sub () { r.note("RUN"); }, 0, "in_destructor");
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
});

sub add_sandbox_code(string form) {
    add("code of the sandbox that the host's " + form + " calls gets nothing", string sub (Row r) {
        r.setLimit("wall");
        code cleanup = sub () {
            try {
                r.getProgram().callFunction("loop");
            } catch (hash<ExceptionInfo> ex) {
                r.note(ex.err);
            }
            r.cleanup();
        };
        string err = r.call(sub () {
            if (form == "destructor") {
                Holder h(cleanup);
                r.exceed("wall");
            }
            on_exit cleanup();
            r.exceed("wall");
        });
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
    });
}
map add_sandbox_code($1), ("exit block", "destructor");

# a sandbox that trusts its code: after a time limit, its own cleanups have the second budget of qore#9788 and no more,
# with all that they call; a cleanup of the host has its time, wherever it runs
sub add_open(string kind) {
    add(kind + ", open sandbox: a loop of the host that the sandbox's destructor calls ends with the second budget",
        string sub (Row r) {
            r.open();
            r.setLimit(kind);
            string err = r.call(sub () { r.note("begun"); r.exceed(kind); }, 0, "in_destructor");
            return sprintf("%s; %s; %s", err, r.left(), r.took(2 * Limit, 3000));
        });
    add(kind + ", open sandbox: its method that a builtin class's destructor calls ends with the second budget",
        string sub (Row r) {
            r.open();
            r.setLimit(kind);
            string err = r.call(sub () { r.note("begun"); r.exceed(kind); }, 0, "in_resource");
            return sprintf("%s; %s; %s", err, r.left(), r.took(Limit, 3000));
        });
    foreach string form in ("destructor", "exit block") {
        add(sprintf("%s, open sandbox: the host's %s below the sandbox's destructor finishes", kind, form),
            string sub (Row r) {
                r.open();
                r.setLimit(kind);
                string err = r.call(sub () {
                    if (form == "destructor") {
                        Holder h(sub () { r.cleanup(300); });
                        r.exceed(kind);
                    }
                    on_exit r.cleanup(300);
                    r.exceed(kind);
                }, 2 * Held, "in_destructor");
                return sprintf("%s; %s; %s", err, r.left(), r.took(2 * Limit, 4000));
            });
    }
    foreach string function in ("in_exit", "in_exit_loop") {
        add(sprintf("%s, open sandbox: its own exit block gets nothing (%s)", kind, function), string sub (Row r) {
            r.open();
            r.setLimit(kind);
            string err = r.call(sub () { r.note("RUN"); }, 0, function);
            return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
        });
    }
    add(kind + ", open sandbox: the host's cleanup has its time", string sub (Row r) {
        r.open();
        r.setLimit(kind);
        string err = r.call(sub () { on_exit r.cleanup(300); r.exceed(kind); }, 2 * Held);
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 4000));
    });
    add(kind + ", open sandbox: its code that the host's cleanup calls ends with the second budget",
        string sub (Row r) {
            r.open();
            r.setLimit(kind);
            string err = r.call(sub () {
                on_exit {
                    try {
                        r.getProgram().callFunction("loop");
                    } catch (hash<ExceptionInfo> ex) {
                        r.note(ex.err);
                    }
                    r.cleanup(300);
                }
                r.exceed(kind);
            }, 2 * Held);
            return sprintf("%s; %s; %s", err, r.left(), r.took(2 * Limit, 4000));
        });
}
map add_open($1), ("wall", "cpu");

add("memory, open sandbox: its own exit block uses a little memory", string sub (Row r) {
    r.open();
    r.setLimit("memory");
    string err;
    try {
        r.getProgram().callFunction("in_exit_memory", sub () { r.exceed("memory"); }, sub (string text) {
            r.note(text);
        });
        err = "returned";
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s; %s", err, r.left());
});

add("an open sandbox under the limit of another one: its exit block has the time", string sub (Row r) {
    r.setLimit("wall");
    Row inner("inner", string sub (Row i) { return ""; });
    inner.open();
    string err = r.call(sub () {
        inner.getProgram().callFunction("in_late_exit", sub () { r.cleanup(); });
        r.exceed("wall");
    }, Held);
    return sprintf("%s; %s; %s", err, r.left(), r.took(300, 3000));
});

add("the outer one of two sandboxes has the limit", string sub (Row r) {
    r.setLimit("wall");
    Row inner("inner", string sub (Row i) { return ""; });
    string err = r.call(sub () {
        on_exit r.note("outer");
        inner.getProgram().callFunction("call", sub () { on_exit r.cleanup(); r.exceed("wall"); });
    }, Held);
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 3000));
});

add("the inner one of two sandboxes has the limit", string sub (Row r) {
    Row inner("inner", string sub (Row i) { return ""; });
    inner.setLimit("wall");
    string err = r.call(sub () {
        try {
            inner.getProgram().callFunction("call", sub () { on_exit r.cleanup(); r.exceed("wall"); });
        } catch (hash<ExceptionInfo> ex) {
            r.note(ex.err);
        }
        usleep(100ms);
        r.note("goes on");
    }, Held);
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 3000));
});

add("the next call has its whole limit", string sub (Row r) {
    code next_call = sub () { spin(100); r.note("next"); };
    # the code is compiled before the limit is set: the other rows compile at the same time, so a call that compiles
    # can wait for longer than the limit before it runs
    r.call(next_call);
    r.left();
    # with room for a loaded machine
    int limit = 1000;
    r.getManager().setWallTimeLimit(limit);
    string err = r.call(sub () { on_exit r.cleanup(); r.exceed("wall"); }, limit + 500);
    err += " " + r.call(next_call);
    err += " " + r.call(sub () { r.exceed("wall"); });
    return sprintf("%s; %s; %s", err, r.left(), r.took(limit, 2000));
});

add("the time of the inner sandbox's limit ends, that of the outer one's does not", string sub (Row r) {
    # the inner limit runs out first and its time is used up while the outer one, which ran out later, has time left
    r.getManager().setWallTimeLimit(3000);
    Row inner("inner", string sub (Row i) { return ""; });
    inner.setLimit("wall");
    string err = r.call(sub () {
        inner.getProgram().callFunction("call", sub () { on_exit r.waitForLock(); r.exceed("wall"); });
    }, -1);
    return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 2900, True));
});

sub add_started(string form) {
    add("a " + form + " that the cleanup starts has no time of its own", string sub (Row r) {
        r.setLimit("wall");
        bool started = False;
        # the task has ended; one that is refused before its first statement, as its thread ran too late on a busy
        # machine, has no exit block that says so: its end is noted where its exception arrives
        Queue over();
        ThreadPool pool(2);
        on_exit { pool.stop(); pool.stopWait(); }
        pool.setTaskErrorCallback(bool sub (code task, auto data, hash<ExceptionInfo> ex) {
            over.push(True);
            # an exception of a task that ran is reported, and the test fails
            return !started && ex.err == "SANDBOX-TIMEOUT";
        });
        code work = sub () {
            on_exit over.push(True);
            started = True;
            try {
                while (True) {}
            } catch (hash<ExceptionInfo> ex) {}
        };
        string err = r.call(sub () {
            Holder h(sub () {
                try {
                    if (form == "thread") {
                        # its start takes the first calls of the thread: one that was started runs its first statement
                        thread_join(background work());
                    } else {
                        pool.submit(work);
                        over.get();
                    }
                } catch (hash<ExceptionInfo> ex) {
                    # a thread that cannot be started any more is right, too
                }
                r.cleanup();
            });
            r.exceed("wall");
        });
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 3000));
    });
}
map add_started($1), ("thread", "pool task");

sub add_way(string way, code c) {
    add("no time after an exit block that was left by " + way, string sub (Row r) {
        r.setLimit("wall");
        string err = r.call(sub () {
            map c(), xrange(5);
            r.exceed("wall");
        });
        return sprintf("%s; %s; %s", err, r.left(), r.took(Limit, 2500));
    });
}
map add_way($1.key, $1.value), {
    "an exception": \leave_exception(),
    "an exception in on_success": \leave_success_exception(),
    "continue and break": \leave_loop(),
    "return": \leave_return(),
    "an exception out of the function": sub () {
        try {
            leave_function_exception();
        } catch (hash<ExceptionInfo> ex) {}
    },
}.pairIterator();

add("a cleanup uses a little memory after a memory limit", string sub (Row r) {
    r.setLimit("memory");
    string err = r.call(sub () {
        on_exit {
            list<string> l = map strmul("y", 10000), xrange(50);
            r.note(sprintf("%d strings", l.size()));
        }
        r.exceed("memory");
    });
    return sprintf("%s; %s", err, r.left());
});

add("a cleanup cannot use much memory after a memory limit", string sub (Row r) {
    r.setLimit("memory");
    string err = r.call(sub () {
        list<string> l = ();
        on_exit {
            try {
                while (True) { l += strmul("y", 10000); }
            } catch (hash<ExceptionInfo> ex) {
                r.note(ex.err);
            }
            r.note(l.size() > 50 && l.size() < 200 ? "about 1 MB" : sprintf("%d strings", l.size()));
        }
        r.exceed("memory");
    });
    return sprintf("%s; %s", err, r.left());
});

add("a second cleanup after the memory was freed", string sub (Row r) {
    r.setLimit("memory");
    string err = r.call(sub () {
        for (int i = 0; i < 3; ++i) {
            try {
                on_exit {
                    list<string> l = map strmul("y", 10000), xrange(50);
                    r.note(sprintf("%d strings", l.size()));
                    r.free();
                }
                r.exceed("memory");
            } catch (hash<ExceptionInfo> ex) {
                r.note(ex.err);
            }
        }
    });
    return sprintf("%s; %s", err, r.left());
});

add("a second cleanup after a higher memory limit", string sub (Row r) {
    # the megabyte counts from the memory in use when the cleanup begins, not from that of an earlier cleanup
    r.setLimit("memory");
    string err = r.call(sub () {
        foreach int mb in (4, 8) {
            r.getManager().setMemoryLimit(mb * 1024 * 1024);
            try {
                on_exit {
                    list<string> l = map strmul("y", 10000), xrange(50);
                    r.note(sprintf("%d strings", l.size()));
                    r.free();
                }
                r.exceed("memory");
            } catch (hash<ExceptionInfo> ex) {
                r.note(ex.err);
            }
        }
    });
    return sprintf("%s; %s", err, r.left());
});

# an interrupt: requested when the call has run for the time of the limit
string sub interrupt(Row r, code c, int held = 0) {
    Counter done(1);
    background sub () {
        on_exit done.dec();
        usleep(Limit * 1000);
        r.getManager().requestInterrupt();
    }();
    string err = r.call(c, held);
    done.waitForZero();
    r.getManager().clearInterrupt();
    return err;
}

sub add_interrupt(string form, code c, int held) {
    add(sprintf("interrupt: %s, lock %s", form, held ? "held" : "free"), string sub (Row r) {
        string err = interrupt(r, sub () { c(r, "interrupt"); }, held);
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 4000));
    });
}
foreach hash<auto> i in (Forms.pairIterator()) {
    add_interrupt(i.key, i.value, 0);
    add_interrupt(i.key, i.value, Held);
}

add("interrupt: lock never given back", string sub (Row r) {
    string err = interrupt(r, sub () { on_exit r.waitForLock(); r.exceed("interrupt"); }, -1);
    return sprintf("%s; %s; %s", err, r.left(), r.took(CleanupTime, CleanupTime + 4000));
});

add("interrupt: the next one gives the time again", string sub (Row r) {
    string err = interrupt(r, sub () { on_exit r.waitForLock(); r.exceed("interrupt"); }, -1);
    err += " " + interrupt(r, sub () { on_exit r.cleanup(); r.exceed("interrupt"); }, Held);
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 4000));
});

add("interrupt: the sandbox's own exit block gets nothing", string sub (Row r) {
    Counter done(1);
    background sub () {
        on_exit done.dec();
        usleep(Limit * 1000);
        r.getManager().requestInterrupt();
    }();
    string err = r.call(sub () { r.note("RUN"); }, 0, "in_exit");
    done.waitForZero();
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
});

# what the cleanups of Qore's own modules do: a loop with work, a wait, a lock and the wait for the end of a thread
/** With \a enters, the code of the call says when it has the object whose cleanup is tested (Row::enter()): a call
    whose limit ran out before is made again with an object of its own; the row fails if this happens each time
*/
sub add_work(string kind, string name, code<auto(Row)> prepare, int held = 0, bool enters = False) {
    add(kind + ": " + name, string sub (Row r) {
        r.setLimit(kind);
        # what is needed is made before the call, so that the limit does not govern it
        *code c = prepare(r);
        string err = kind == "interrupt" ? interrupt(r, c, held) : r.call(c, held);
        for (int calls = 1; enters && r.isUntested() && calls < 10; ++calls) {
            # the object that the call did not take goes with its code
            remove c;
            r.again();
            c = prepare(r);
            err = kind == "interrupt" ? interrupt(r, c, held) : r.call(c, held);
        }
        return sprintf("%s; %s; %s", err, r.left(), r.took(0, 4000));
    });
}

#! calls the cleanup from an exit block or a destructor after the limit
sub end_with(Row r, string kind, string form, code cleanup) {
    if (form == "destructor") {
        Holder h(cleanup);
        r.exceed(kind);
    }
    on_exit cleanup();
    r.exceed(kind);
}

foreach string kind in ("wall", "cpu", "interrupt") {
    foreach string form in ("exit block", "destructor") {
        add_work(kind, "a loop with work in the " + form, code sub (Row r) {
            return sub () {
                end_with(r, kind, form, sub () {
                    int sum = 0;
                    foreach int i in (xrange(1, 1000)) {
                        sum += i;
                    }
                    spin(300);
                    r.note(sum == 499500 ? "cleaned" : sprintf("sum %d", sum));
                });
            };
        });
        add_work(kind, "Counter::waitForZero() in the " + form, code sub (Row r) {
            Counter c(1);
            background sub () { usleep(Held * 1000); r.note("ended"); c.dec(); }();
            return sub () {
                end_with(r, kind, form, sub () { c.waitForZero(); r.note("cleaned"); });
            };
        });
        # the second half of a change of shared data is made in the cleanup
        add_work(kind, "AutoLock in the " + form, code sub (Row r) {
            hash<string, int> shared = {"first": 0, "second": 0};
            return sub () {
                shared.first = 1;
                end_with(r, kind, form, sub () {
                    {
                        AutoLock al(r.getLock());
                        shared.second = shared.first;
                    }
                    r.note(shared.second == 1 ? "both changed" : "HALF CHANGED");
                });
            };
        }, Held);
    }
    add_work(kind, "a destructor that waits for a thread of the host", code sub (Row r) {
        # the call has the only reference; if its limit runs out before it takes the object, the object goes with this
        # queue: in the queue of the row it would never go, as its thread holds the row
        Queue owner();
        owner.push(new ThreadOwner(r, 300));
        return sub () {
            ThreadOwner o = owner.get();
            r.enter();
            r.exceed(kind);
        };
    }, 0, True);
    add_work(kind, "a destructor that waits for a thread of the call", code sub (Row r) {
        return sub () {
            ThreadOwner o(r, 0);
            r.enter();
            r.exceed(kind);
        };
    }, 0, True);
}

# the time is over where the stack is used up as well: the destructors run with what they have beyond both limits
sub add_deep(string kind, int size) {
    add(sprintf("%s: destructors up to a stack limit of %d KB", kind, size), string sub (Row r) {
        r.setLimit(kind);
        r.getManager().setMaxStackSize(size * 1024);
        code make = DeepHolder sub () { return new DeepHolder(r); };
        string err;
        if (kind == "interrupt") {
            Counter done(1);
            background sub () {
                on_exit done.dec();
                usleep(Limit * 1000);
                r.getManager().requestInterrupt();
            }();
            err = r.call(make, 0, "deep");
            done.waitForZero();
        } else {
            err = r.call(make, 0, "deep");
        }
        return sprintf("%s; %s; %s", err, r.leftDeep(), r.took(0, 4000));
    });
}
foreach string kind in ("wall", "cpu", "interrupt") {
    foreach int size in (256, 260, 300) {
        add_deep(kind, size);
    }
}

add("a cancelled thread: as before", string sub (Row r) {
    Queue tid();
    Counter done(1);
    background sub () {
        on_exit done.dec();
        int t = tid.get();
        usleep(Limit * 1000);
        cancel_thread(t, "test");
    }();
    string err = r.call(sub () { on_exit r.cleanup(); tid.push(gettid()); r.exceed("wall"); });
    done.waitForZero();
    return sprintf("%s; %s; %s", err, r.left(), r.took(0, 2000));
});

# a few rows at a time: most of them wait
Queue todo();
map todo.push($1), rows;
Counter running();
for (int i = 0; i < 8; ++i) {
    running.inc();
    background sub () {
        on_exit running.dec();
        while (True) {
            Row r;
            try {
                r = todo.get(-1);
            } catch (hash<ExceptionInfo> ex) {
                # all rows are taken
                break;
            }
            r.run();
        }
    }();
}
running.waitForZero();
map printf("ran again %d times: %s\n", $1.repeated, $1.name), rows, $1.repeated;
printf("the first sandbox of the process, in an exit block of the host: %s\n", first);
map printf("%s: %s\n", $1.name, $1.result), rows;
