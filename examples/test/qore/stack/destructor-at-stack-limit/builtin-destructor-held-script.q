#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by BuiltinDestructorHeld.qc: the stack limit is reached while an object of a builtin class holds a lock, by the
# code itself, or by code without a sandbox that it calls.  The lock is looked at when the exception was caught, and by
# another thread while the thread is in its next task; arguments: the stack size limit of the sandbox and the class

%modern

const LockClasses = ("AutoLock", "AutoReadLock", "AutoWriteLock", "AutoGate");

# without %modern, the code would be interpreted from the AST in every execution mode
const HolderCode = "
%modern
our bool started;
int sub burn(int levels) { return burn(levels + 1) + 1; }
# the calls below use up the stack while the lock is held: its object is released when the exception leaves the block
int sub hold_lock(Mutex m) { AutoLock l(m); started = True; return burn(0); }
int sub hold_read(RWLock rw) { AutoReadLock l(rw); started = True; return burn(0); }
int sub hold_write(RWLock rw) { AutoWriteLock l(rw); started = True; return burn(0); }
int sub hold_gate(Gate g) { AutoGate l(g); started = True; return burn(0); }
bool sub take_started() { return remove started ?? False; }
";

const Code = HolderCode + "
class L {
    public {
        static Mutex m();
        static RWLock rw();
        static Gate g();
        # the limit that is expected to strike is that of the sandbox
        static bool sandbox;
    }
}
# returns True if the lock of the class is held
bool sub is_held(string cls) {
    switch (cls) {
        case 'AutoLock': return L::m.lockOwner();
        case 'AutoReadLock': return L::rw.numReaders() > 0;
        case 'AutoWriteLock': return L::rw.writeLockOwner();
    }
    return L::g.numInside() > 0;
}
# releases a lock that was kept
nothing sub release_held(string cls) {
    if (!is_held(cls)) { return; }
    switch (cls) {
        case 'AutoLock': L::m.unlock(); return;
        case 'AutoReadLock': L::rw.readUnlock(); return;
        case 'AutoWriteLock': L::rw.writeUnlock(); return;
    }
    L::g.exit();
}
# returns True if this thread can take the lock without waiting
bool sub can_take(string cls) {
    switch (cls) {
        case 'AutoLock':
            if (L::m.trylock()) { return False; }
            L::m.unlock();
            return True;
        case 'AutoReadLock':
        case 'AutoWriteLock':
            if (L::rw.tryWriteLock()) { return False; }
            L::rw.writeUnlock();
            return True;
    }
    if (L::g.tryEnter() < 0) { return False; }
    L::g.exit();
    return True;
}
int sub down(int levels, string cls, bool in_host) {
    if (levels) { return down(levels - 1, cls, in_host) + 1; }
    if (in_host) { return host_hold(cls, L::m, L::rw, L::g); }
    switch (cls) {
        case 'probe': started = True; return 1;
        case 'AutoLock': return hold_lock(L::m);
        case 'AutoReadLock': return hold_read(L::rw);
        case 'AutoWriteLock': return hold_write(L::rw);
    }
    return hold_gate(L::g);
}
# returns True if the last call was made and got the lock
bool sub down_at(int levels, string cls, bool in_host) {
    started = False;
    try {
        down(levels, cls, in_host);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
        # the exception tells the limit of a sandbox
        if (L::sandbox != exists ex.arg.max_stack_size) { throw 'WRONG-LIMIT', sprintf('%y', ex.arg); }
    }
    return take_started() || (in_host && host_started());
}
# the functions that hold the lock are called at the last levels for the first time: a function that is not compiled
# yet uses the stack in another way.  Returns the number of calls in which the limit was reached while the lock was
# held, and if the last one kept it: nothing releases the lock then
list<int> sub hold_at_limit(string cls, bool in_host) {
    int lo = 0;
    int hi = 32;
    while (down_at(hi, 'probe', False)) { lo = hi; hi *= 2; }
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (down_at(mid, 'probe', False)) { lo = mid; } else { hi = mid; }
    }
    int calls = 0;
    # a call into another Program uses more stack: it is reached some levels before the last one
    for (int d = lo; d >= 0 && calls < 6; --d) {
        if (down_at(d, cls, in_host)) { ++calls; }
        if (is_held(cls)) { return (calls, 1); }
    }
    return (calls, 0);
}
# another start position
list<int> sub start_at(int n, string cls, bool in_host, int a, int b) {
    if (!n) { return hold_at_limit(cls, in_host); }
    string y = sprintf('%d', a * b);
    list<int> l = start_at(n - 1, cls, in_host, b, a);
    return y.val() ? l : (0, 0);
}
list<int> sub test(string cls, bool in_host, bool sandbox, int start) {
    L::sandbox = sandbox;
    return start_at(start, cls, in_host, 1, 2);
}
";

#! the code without a sandbox that the code of the other Programs calls
class Host {
    public {
        static *Program p;
    }

    #! code that has not run yet
    static renew() {
        Program p(PO_NEW_STYLE);
        p.parse(HolderCode, "host");
        Host::p = p;
    }
}

int sub host_hold(string cls, Mutex m, RWLock rw, Gate g) {
    switch (cls) {
        case "AutoLock": return Host::p.callFunction("hold_lock", m);
        case "AutoReadLock": return Host::p.callFunction("hold_read", rw);
        case "AutoWriteLock": return Host::p.callFunction("hold_write", rw);
    }
    return Host::p.callFunction("hold_gate", g);
}

bool sub host_started() {
    return Host::p.callFunction("take_started");
}

#! Returns a Program with a sandbox if a limit is given; 0: the sandbox has no stack size limit
Program sub get_program(*int limit) {
    Program p(PO_NEW_STYLE);
    if (exists limit) {
        SandboxManager sm();
        if (limit) {
            sm.setMaxStackSize(limit);
        }
        p.setSandboxManager(sm);
    }
    p.importFunction("host_hold");
    p.importFunction("host_started");
    p.parse(Code, "code");
    return p;
}

#! A thread with a stack of 1 MB that does one task after the other; it does no clean-up between them
class Worker {
    public {
        Queue tasks();
        Counter done(1);
    }

    constructor() {
        background sub () {
            on_exit {
                done.dec();
            }
            while (*code<nothing()> task = tasks.get()) {
                try {
                    task();
                } catch (hash<ExceptionInfo> ex) {
                    # the output is not what the test expects then
                    printf("%s: %s\n", ex.err, ex.desc);
                    exit(1);
                }
            }
        }();
    }

    submit(code<nothing()> task) {
        tasks.push(task);
    }

    #! Ends the thread after its tasks
    stop() {
        tasks.push(NOTHING);
        done.waitForZero();
    }
}

#! Runs the calls with each of the Programs on one thread, and prints the results
/** @param limits the sandbox limits: NOTHING: no sandbox; 0: the sandbox has no stack size limit
    @param moved the start position is another one for each Program
*/
sub test(string cls, bool in_host, string name, softlist<*int> limits, bool moved) {
    Worker worker();
    on_exit {
        worker.stop();
    }
    int calls = 0;
    int kept = 0;
    int kept_later = 0;
    foreach *int limit in (limits) {
        Host::renew();
        Program p = get_program(limit);
        Queue result();
        Queue next_task();
        Queue go();
        int start = moved ? $# : 0;
        worker.submit(sub () {
            try {
                result.push(p.callFunction("test", cls, in_host, limit.val(), start));
            } catch (hash<ExceptionInfo> ex) {
                result.push(ex.err + ": " + ex.desc);
            }
        });
        worker.submit(sub () {
            next_task.push(True);
            go.get();
            on_exit {
                next_task.push(True);
            }
            # the objects are deleted without a lock
            p.callFunction("release_held", cls);
        });
        on_exit {
            # the last use of the Program by the other thread
            go.push(True);
            next_task.get();
        }
        auto l = result.get();
        next_task.get();
        if (l.typeCode() != NT_LIST) {
            throw "TEST-ERROR", l;
        }
        calls += l[0];
        kept += l[1];
        # the thread is in its next task, until it gets a value from "go"
        if (!p.callFunction("can_take", cls)) {
            ++kept_later;
        }
    }
    printf("%s, %s, %s: calls=%d kept=%d kept_later=%d\n", cls, in_host ? "called code" : "own code", name,
        calls, kept, kept_later);
}

int limit = (shift ARGV).toInt();
string cls = shift ARGV;
if (!inlist(cls, LockClasses)) {
    throw "TEST-ERROR", sprintf("unknown class %y", cls);
}
set_default_thread_stack_size(1024 * 1024);
# in steps that are less than the range in which a destructor would be refused, over more than one level
list<int> sandbox_limits = map limit + $1 * 56, xrange(26);
foreach bool in_host in ((False, True)) {
    test(cls, in_host, "limit of a sandbox", sandbox_limits, False);
    test(cls, in_host, "limit of the thread", (map NOTHING, xrange(4)), True);
    test(cls, in_host, "limit of the thread in a sandbox", (map 0, xrange(4)), True);
}
printf("DONE\n");
