#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by builtin-destructor-limit.qtest: objects of builtin classes that hold a lock, released at the last levels of a
# recursion that uses the stack up; argument: the stack size limit of the sandbox

%modern

# the code runs in a sandbox with a stack size limit, and in a Program without one, where the thread's limit applies;
# without %modern, it would be interpreted from the AST in every execution mode
const Code = "
%modern
class L {
    public {
        static Mutex m();
        static RWLock rw();
        static Gate g();
    }
}
our bool started;
our *object helper;
our bool own_ran;
# a class written in Qore: its destructor is refused where there is not enough stack within the limit
class Own { destructor() { own_ran = True; } }
object sub make_helper(string cls) {
    switch (cls) {
        case 'AutoLock': return new AutoLock(L::m);
        case 'AutoLock of the caller': return host_lock(L::m);
        case 'AutoReadLock': return new AutoReadLock(L::rw);
        case 'AutoWriteLock': return new AutoWriteLock(L::rw);
    }
    return new AutoGate(L::g);
}
bool sub is_held(string cls) {
    switch (cls) {
        case 'AutoLock':
        case 'AutoLock of the caller': return L::m.lockOwner();
        case 'AutoReadLock': return L::rw.numReaders() > 0;
        case 'AutoWriteLock': return L::rw.writeLockOwner();
    }
    return L::g.numInside() > 0;
}
# returns True if the lock of the class is held, and releases it
bool sub release_held(string cls) {
    if (!is_held(cls)) { return False; }
    switch (cls) {
        case 'AutoLock':
        case 'AutoLock of the caller': L::m.unlock(); break;
        case 'AutoReadLock': L::rw.readUnlock(); break;
        case 'AutoWriteLock': L::rw.writeUnlock(); break;
        default: L::g.exit(); break;
    }
    return True;
}
# the destructor is called with less stack left than the function that drops the last reference
int sub drop(int levels) {
    if (levels) { return drop(levels - 1) + 1; }
    started = True;
    remove helper;
    return 1;
}
# returns True if the last level was reached
bool sub drop_at(int levels) {
    started = False;
    try {
        drop(levels);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
    }
    return started;
}
# the results of all start positions
class R {
    public {
        static int levels;
        static int taken;
        static int tried;
        static int lost;
        static int refused;
    }
}
int sub measure(string cls) {
    int lo = 0;
    int hi = 32;
    while (drop_at(hi)) { lo = hi; hi *= 2; }
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (drop_at(mid)) { lo = mid; } else { hi = mid; }
    }
    for (int d = lo; d >= 0 && lo - d < 10; --d) {
        ++R::levels;
        helper = make_helper(cls);
        if (is_held(cls)) { ++R::taken; }
        if (drop_at(d)) {
            ++R::tried;
            if (release_held(cls)) { ++R::lost; }
        }
        # not dropped at a level that was not reached
        remove helper;
        release_held(cls);
        # shows that the level is at the limit
        own_ran = False;
        helper = new Own();
        if (drop_at(d) && !own_ran) { ++R::refused; }
        remove helper;
    }
    return lo;
}
# another start position: this function has another frame than the one that is called until the stack ends
int sub start_at(int n, string cls, int a, int b, int c) {
    if (!n) { return measure(cls); }
    int x = a + b * c;
    string y = sprintf('%d', x);
    return start_at(n - 1, cls, b, c, a) + y.size();
}
# at least 4 start positions, and more until one of them ends where a destructor written in Qore is refused
string sub test(string cls, int max = 32) {
    R::levels = R::taken = R::tried = R::lost = R::refused = 0;
    int n = 0;
    while (n < 4 || (n < max && !R::refused)) { start_at(n++, cls, 1, 2, 3); }
    return sprintf('starts=%d levels=%d taken=%d tried=%d lost=%d refused=%d', n, R::levels, R::taken, R::tried,
        R::lost, R::refused);
}
int sub dive(int levels) { return dive(levels + 1) + 1; }
# releases the objects in a destructor that has used up what it has beyond the limit
class Dropper {
    private { string cls; }
    public { static string result; }
    constructor(string cls) { self.cls = cls; }
    destructor() {
        try {
            dive(0);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
        }
        Dropper::result = test(cls);
    }
}
string sub test_in_destructor(string cls) {
    Dropper::result = 'not run';
    { Dropper d(cls); }
    return Dropper::result;
}
";

const OuterCode = "
%modern
string sub call_inner(string cls) { return inner(cls); }
";

#! an object of this Program, which the code of the other ones releases
AutoLock sub host_lock(Mutex m) {
    return new AutoLock(m);
}

#! the Program that is called by the code of the other sandbox
class InnerSandbox {
    public {
        static *Program p;
    }
}

string sub inner(string cls) {
    return InnerSandbox::p.callFunction("test", cls);
}

Program sub get_program(string code, *int limit) {
    Program p(PO_NEW_STYLE);
    if (limit) {
        SandboxManager sm();
        sm.setMaxStackSize(limit);
        p.setSandboxManager(sm);
    }
    p.importFunction("inner");
    p.importFunction("host_lock");
    p.parse(code, "code");
    return p;
}

#! Runs the code in a thread with a stack of 1 MB
sub run_thread(code<nothing()> f) {
    Queue q();
    background sub () {
        on_exit {
            q.push(1);
        }
        f();
    }();
    q.get();
}

int limit = (shift ARGV).toInt();
set_default_thread_stack_size(1024 * 1024);
run_thread(sub () {
    Program sandbox = get_program(Code, limit);
    Program plain = get_program(Code);
    # the limit of the outer sandbox is in force in the inner one
    Program outer = get_program(OuterCode, limit);
    InnerSandbox::p = get_program(Code, limit * 2);
    foreach string cls in (("AutoLock", "AutoReadLock", "AutoWriteLock", "AutoGate", "AutoLock of the caller")) {
        # no destructor is refused here, nor in the thread below, where one has a slice of the stack beyond the limit
        printf("%s, sandbox: %s\n", cls, sandbox.callFunction("test", cls, 4));
        printf("%s, destructor in a sandbox: %s\n", cls, sandbox.callFunction("test_in_destructor", cls));
        printf("%s, sandbox in another one: %s\n", cls, outer.callFunction("call_inner", cls));
        printf("%s, thread: %s\n", cls, plain.callFunction("test", cls, 4));
        printf("%s, destructor in a thread: %s\n", cls, plain.callFunction("test_in_destructor", cls));
    }
    remove InnerSandbox::p;
});
printf("DONE\n");
