#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# destructors where the stack size limit of a sandbox is exceeded; run by sandbox-destructor.qtest

%modern

# the code runs in a sandbox with a stack size limit; each case of "run" takes a lock, which a destructor releases, at
# each of the last levels of a recursion before the limit
const Code = "
%modern
const ChainSize = 40;
class S {
    public {
        static Mutex m();
        static int depth = 0;
        static int max_depth = 0;
        static int calls = 0;
        static bool made = False;
    }
}
our bool started;
int sub calm(int n) { return n + 1; }
sub unlock() { S::m.unlock(); }
class Guard { constructor() { S::m.lock(); } destructor() { S::m.unlock(); } }
class GuardFunction { constructor() { S::m.lock(); } destructor() { unlock(); } }
class GuardExit { constructor() { S::m.lock(); } destructor() { on_exit S::m.unlock(); } }
# a member of a member: the inner destructor runs after the outer one
class GuardMember { private { Guard g(); } destructor() { calm(1); } }
int sub w_probe() { started = True; return 1; }
int sub w_autolock() { started = True; AutoLock al(S::m); return calm(1); }
int sub w_guard() { started = True; Guard g(); return calm(1); }
int sub w_function() { started = True; GuardFunction g(); return calm(1); }
int sub w_exit() { started = True; GuardExit g(); return calm(1); }
int sub w_member() { started = True; GuardMember g(); return calm(1); }
int sub w_host() { started = True; HostGuard g(); return calm(1); }
int sub w_host_function() { started = True; HostGuardFunction g(); return calm(1); }

# each destructor makes an object of its own class and drops it
class Nested {
    destructor() {
        ++S::calls;
        if (++S::depth > S::max_depth) { S::max_depth = S::depth; }
        on_exit --S::depth;
        # the block ends before the exit block runs
        { Nested n(); }
    }
}
int sub w_nested() {
    started = True;
    S::depth = S::max_depth = S::calls = 0;
    S::made = False;
    { Nested n(); S::made = True; }
    return 1;
}

# a list of objects: each destructor drops the next one; from a depth on, the deletions are postponed
class Link {
    public { *Link next; }
    destructor() {
        ++S::calls;
        on_exit ++S::depth;
        remove next;
    }
}
int sub w_chain() {
    *Link l;
    for (int i = 0; i < ChainSize; ++i) {
        Link n();
        n.next = remove l;
        l = remove n;
    }
    started = True;
    S::depth = S::calls = 0;
    remove l;
    return 1;
}

int sub down(int pads, int levels, string what) {
    if (pads) { return pad(pads - 1, levels, what, 1, 'x') + 1; }
    if (levels) { return down(0, levels - 1, what) + 1; }
    switch (what) {
        case 'probe': return w_probe();
        case 'AutoLock': return w_autolock();
        case 'guard': return w_guard();
        case 'guard, function': return w_function();
        case 'guard, exit block': return w_exit();
        case 'guard in a member': return w_member();
        case 'host guard': return w_host();
        case 'host guard, function': return w_host_function();
        case 'noted guard': return w_noted();
        case 'nested': return w_nested();
        case 'chain': return w_chain();
    }
    throw 'NO-CASE', what;
}
# has another frame size than down(), so that the calls end at other positions
int sub pad(int pads, int levels, string what, int a, string s) {
    int r = (pads ? pad(pads - 1, levels, what, a + 1, s) : down(0, levels, what)) + a + s.size();
    return r;
}
bool sub one(int pads, int levels, string what) {
    started = False;
    try {
        down(pads, levels, what);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
    }
    return started;
}
# the most levels at which the function at the end can be called
int sub last(int pads) {
    int lo = 0;
    int hi = 32;
    while (one(pads, hi, 'probe')) { lo = hi; hi *= 2; }
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (one(pads, mid, 'probe')) { lo = mid; } else { hi = mid; }
    }
    return lo;
}
string sub run(string what, int pads) {
    int tried = 0;
    int lost = 0;
    for (int p = 0; p < pads; ++p) {
        int top = last(p);
        for (int d = top; d >= 0 && top - d < 30; --d) {
            if (!one(p, d, what)) { continue; }
            ++tried;
            if (S::m.lockOwner()) { ++lost; S::m.unlock(); }
            if (host_held()) { ++lost; }
        }
    }
    return sprintf('tried=%d lost=%d', tried, lost);
}
# the last level at which the object can be made: its constructor needs more stack than the probe.  The counts are those
# of this call: from another function, the calls start at another position
int sub last_nested() {
    int d = last(0);
    while (d > 0) {
        one(0, d, 'nested');
        if (S::made) { break; }
        --d;
    }
    return d;
}
# the number of destructors in each other that run from the start of the call, and from the last level
string sub nested() {
    one(0, 0, 'nested');
    int whole = S::max_depth;
    int whole_calls = S::calls;
    last_nested();
    return sprintf('whole=%d whole_calls=%d at_limit=%d calls=%d', whole, whole_calls, S::max_depth, S::calls);
}
# drops one object after the other at the last level: returns the least and the most depth
string sub repeated(int count) {
    # a few levels less, as the calls start at another position here
    int level = last_nested();
    level = level > 4 ? level - 4 : 0;
    *int min;
    int max = 0;
    for (int i = 0; i < count; ++i) {
        one(0, level, 'nested');
        if (!exists min || S::max_depth < min) { min = S::max_depth; }
        if (S::max_depth > max) { max = S::max_depth; }
    }
    return sprintf('min=%d max=%d', min, max);
}
# drops the list at each level: at the last ones, the first destructor reaches the limit; at others, one whose deletion
# is postponed.  A deletion beyond the limit is postponed at once, so that each destructor runs with the same stack
string sub chain() {
    int all = 0;
    int partial = 0;
    int lost = 0;
    for (int d = last(0); d >= 0; --d) {
        if (!one(0, d, 'chain')) { continue; }
        # the destructors that started, and those whose exit block ran
        if (!S::calls || S::calls != S::depth) { ++lost; }
        if (S::calls == ChainSize) { ++all; } else { ++partial; }
    }
    return sprintf('all=%d partial=%d lost=%d', all, partial, lost);
}

# calls itself; the last call can drop an object whose destructor does the same
int sub dive(int levels, bool drop) {
    ++S::calls;
    if (levels) { return dive(levels - 1, drop) + 1; }
    if (drop) { Diver d(); }
    return 1;
}
class Diver { destructor() { dive(1000000, False); } }
# reaches the limit in destructors, and gives the host the stack limits that are in force
class Limits {
    destructor() {
        try {
            dive(1000000, False);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
        }
        note_limit('destructor');
    }
}
object sub make_limits() { return new Limits(); }
# the destructor that runs before that of the host's class reaches the limit; the host drops the object
class LimitsWithBase inherits HostGuard { destructor() { dive_from(1000000, False); } }
object sub make_limits_with_base() { return new LimitsWithBase(); }
# the destructors of the sandbox's class and of the host's base class both reach the limit
class DerivedLimits inherits HostLimits {
    destructor() {
        note_limit('inner');
        dive_from(1000000, False);
        note_limit('destructor');
    }
}
int sub limits_parts() {
    { DerivedLimits l(); }
    return 1;
}
int sub dive_limits(int levels) {
    if (levels) { return dive_limits(levels - 1) + 1; }
    Limits l();
    return 1;
}
# reaches the limit in a destructor, and in another one that runs in it
class NestedLimits {
    destructor() {
        dive_from(1000000, False);
        { Limits l(); }
    }
}
# releases the lock a few calls further down, so that it needs more stack than the function that drops the object
int sub unlock_below(int levels) {
    if (levels) { return unlock_below(levels - 1) + 1; }
    S::m.unlock();
    note_limit('destructor');
    return 1;
}
class NotedGuard { constructor() { S::m.lock(); } destructor() { unlock_below(3); } }
int sub w_noted() { started = True; NotedGuard g(); return calm(1); }
string sub limits_guard() {
    note_limit('inner');
    return run('noted guard', 1);
}
int sub limits_nested() {
    note_limit('inner');
    { NestedLimits n(); }
    return 1;
}
# in a thread that the code of the sandbox starts
int sub limits_thread() {
    Queue q();
    background sub () {
        on_exit { q.push(1); }
        limits();
    }();
    return q.get();
}
# for the host, which drops the object
object sub make_guard(bool exit_block) { return exit_block ? new GuardExit() : new Guard(); }
sub export_guards(Program p) {
    p.importClass('Guard');
    p.importClass('GuardExit');
}
sub export_limits(Program p) { p.importFunction('limits'); }
bool sub release_lock() {
    if (!S::m.lockOwner()) { return False; }
    S::m.unlock();
    return True;
}
int sub limits() {
    note_limit('inner');
    # few levels: the first calls of a function are interpreted, also in jit mode, and use much more stack
    return dive_limits(3);
}
# as dive_limits(), but the object is dropped in an exit block, which runs beyond the limit itself at the last levels
int sub dive_exit(int levels) {
    if (levels) { return dive_exit(levels - 1) + 1; }
    started = True;
    on_exit {
        note_limit('exit block');
        Limits l();
    }
    return calm(1);
}
int sub limits_exit() {
    note_limit('inner');
    int rv = 0;
    int hi = 32;
    int lo = 0;
    while (exit_at(hi)) { lo = hi; hi *= 2; }
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (exit_at(mid)) { lo = mid; } else { hi = mid; }
    }
    for (int d = lo; d >= 0 && lo - d < 10; --d) {
        if (exit_at(d)) { ++rv; }
    }
    return rv;
}
bool sub exit_at(int levels) {
    started = False;
    try {
        dive_exit(levels);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
    }
    return started;
}
# never ends by itself; the slice is in use
class Endless {
    destructor() {
        dive_from(1000000, False);
        note_limit('endless');
        S::depth = 1;
        while (True) { ++S::calls; }
    }
}
int sub dive_endless(int levels) {
    if (levels) { return dive_endless(levels - 1) + 1; }
    Endless e();
    return 1;
}
int sub endless() {
    note_limit('inner');
    S::depth = 0;
    return dive_endless(3);
}
# the last reference to an object of a builtin class, which is dropped at the last levels of a recursion: its destructor
# is called with less stack left than the function that drops it
our *AutoLock builtin_lock;
int sub drop_builtin(int levels) {
    if (levels) { return drop_builtin(levels - 1) + 1; }
    started = True;
    remove builtin_lock;
    return 1;
}
bool sub drop_builtin_at(int levels) {
    started = False;
    try {
        drop_builtin(levels);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
    }
    return started;
}
string sub builtin() {
    int lo = 0;
    int hi = 32;
    while (drop_builtin_at(hi)) { lo = hi; hi *= 2; }
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (drop_builtin_at(mid)) { lo = mid; } else { hi = mid; }
    }
    int tried = 0;
    int lost = 0;
    for (int d = lo; d >= 0 && lo - d < 10; --d) {
        builtin_lock = new AutoLock(S::m);
        if (drop_builtin_at(d)) {
            ++tried;
            if (S::m.lockOwner()) { ++lost; }
        }
        # not dropped at a level that was not reached
        remove builtin_lock;
        if (S::m.lockOwner()) { S::m.unlock(); }
    }
    return sprintf('tried=%d lost=%d', tried, lost);
}
# drops the object at the end of the slice of a destructor
class BuiltinDropper {
    public { static string result; }
    destructor() {
        # the first call that fails gives the slice, which holds until this destructor returns
        dive_from(1000000, False);
        BuiltinDropper::result = builtin();
    }
}
string sub builtin_in_destructor() {
    BuiltinDropper::result = 'tried=0 lost=0';
    { BuiltinDropper b(); }
    return BuiltinDropper::result;
}
# each level adds the exceptions of its exit blocks to the one that ends the recursion
int sub plain(int n) { return plain(n + 1) + 1; }
int sub dive_blocks(int n) {
    " + strmul("on_exit plain(1); ", 100) + "
    return dive_blocks(n + 1) + 1;
}
int sub raise_many() { return dive_blocks(1); }
# the number of levels that the calls reach in all
int sub dive_from(int levels, bool drop) {
    S::calls = 0;
    try {
        dive(levels, drop);
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != 'STACK-LIMIT-EXCEEDED') { rethrow; }
    }
    return S::calls;
}
int sub dive_plain() {
    dive_from(10, True);
    return dive_from(1000000, False);
}
# the levels without and with a destructor at the last ones, both measured from this function: with a stack size limit
# of 128 KB or less, it is interpreted also in the native modes, as there is never enough stack to compile it, and its
# calls start deeper than those of a function that was compiled
hash<auto> sub dive_destructor() {
    int top = dive_plain();
    int max = 0;
    for (int i = 1; i < 30 && i < top; ++i) {
        int n = dive_from(top - i, True);
        if (n > max) { max = n; }
    }
    return {'plain': top, 'destructor': max};
}
";

#! the code of a sandbox that calls the code of another one
const OuterCode = "
%modern
auto sub call_inner(string f) { note_limit('outer'); return inner(f); }
int sub dive(int levels) { return levels ? dive(levels - 1) + 1 : 1; }
int sub use_up() {
    try { return dive(1000000); } catch (hash<ExceptionInfo> ex) { return 0; }
}
# drops an object that the code of the other sandbox created
int sub drop_inner() {
    note_limit('outer');
    { object l = inner('make_limits'); }
    note_limit('after');
    return use_up();
}
# the code of the other sandbox exceeds its limit in many exit blocks: after so many failures, the exit block of the
# destructor has a limit that is nearer than that of the sandbox, and the destructor gets its slice in the block
class AfterBlock {
    destructor() {
        try {
            on_exit {
                note_limit('of the block');
                use_up();
                note_limit('in the block');
            }
            inner('raise_many');
        } catch (hash<ExceptionInfo> ex) {
            note_limit('after the block');
        }
    }
}
sub after_block() {
    note_limit('outer');
    AfterBlock a();
}
";

#! the code of a sandbox that creates a Program with a sandbox of its own
const CreatorCode = "
%modern
Program sub create(string code, int limit) {
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    sm.setMaxStackSize(limit);
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.importClass('HostGuard');
    p.importClass('HostGuardFunction');
    p.importClass('HostLimits');
    p.importFunction('host_held');
    p.importFunction('note_limit');
    p.parse(code, 'created');
    return p;
}
HostCaller sub make_caller() { return new HostCaller(); }
# a Program without a sandbox of its own that calls a function of the other one
Program sub create_caller(Program created) {
    Program p(PO_NEW_STYLE);
    created.callFunction('export_limits', p);
    p.importFunction('note_limit');
    p.parse('%modern\nint sub call_limits() { note_limit(\"outer\"); return limits(); }', 'caller');
    return p;
}
int sub create_and_call(string code, int limit) {
    note_limit('outer');
    Program p = create(code, limit);
    return p.callFunction('limits');
}
";

class HostState {
    public {
        static Mutex m();
    }
}

sub host_unlock() {
    HostState::m.unlock();
}

class HostGuard {
    constructor() {
        HostState::m.lock();
    }

    destructor() {
        HostState::m.unlock();
    }
}

class HostGuardFunction {
    constructor() {
        HostState::m.lock();
    }

    destructor() {
        host_unlock();
    }
}

#! Returns True if the lock of the host was not released, and releases it
bool sub host_held() {
    if (HostState::m.lockOwner()) {
        HostState::m.unlock();
        return True;
    }
    return False;
}

#! the furthest stack limits that were in force, as distances from the start of the thread's stack
class StackLimits {
    public {
        static hash<string, int> seen;
    }
}

#! Notes the stack limit in force; in a debug build of the library only
sub note_limit(string what) {
%ifdef QoreDebug
    int limit = dbg_stack_limit();
    if (limit > (StackLimits::seen{what} ?? 0)) {
        StackLimits::seen{what} = limit;
    }
%endif
}

#! reaches the limit in the destructor of a class of the host
class HostLimits {
    destructor() {
        note_limit("host inner");
        try {
            HostLimits::dive(1000000);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") {
                rethrow;
            }
        }
        note_limit("host destructor");
    }

    private static int dive(int levels) {
        return levels ? HostLimits::dive(levels - 1) + 1 : 1;
    }
}

#! calls a Program in a method of an object that the code of a sandbox created
class HostCaller {
    int call(Program p) {
        note_limit("outer");
        return p.callFunction("limits");
    }
}

#! drops an object that the code of a sandbox created, or that is of a class of it, at the last levels of a recursion of
#! the host
class HostDropper {
    public {
        static *object obj;
        static bool started;
    }

    static int drop(int levels) {
        if (levels) {
            return HostDropper::drop(levels - 1) + 1;
        }
        HostDropper::started = True;
        remove HostDropper::obj;
        return 1;
    }

    static bool dropAt(int levels) {
        HostDropper::started = False;
        try {
            HostDropper::drop(levels);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") {
                rethrow;
            }
        }
        return HostDropper::started;
    }

    static string run(Program p, bool exit_block, *Program maker) {
        int lo = 0;
        int hi = 32;
        while (HostDropper::dropAt(hi)) {
            lo = hi;
            hi *= 2;
        }
        while (hi - lo > 1) {
            int mid = (lo + hi) / 2;
            if (HostDropper::dropAt(mid)) {
                lo = mid;
            } else {
                hi = mid;
            }
        }
        int tried = 0;
        int lost = 0;
        for (int d = lo; d >= 0 && lo - d < 30; --d) {
            HostDropper::obj = (maker ?? p).callFunction("make_guard", exit_block);
            if (HostDropper::dropAt(d)) {
                ++tried;
                if (p.callFunction("release_lock")) {
                    ++lost;
                }
            }
            # not dropped at a level that was not reached
            remove HostDropper::obj;
        }
        return sprintf("tried=%d lost=%d", tried, lost);
    }
}

#! the sandbox that is called in another one
class InnerSandbox {
    public {
        static *Program p;
    }
}

auto sub inner(string f) {
    return InnerSandbox::p.callFunction(f);
}

#! calls the code of a sandbox in its destructor
class SandboxCaller {
    public {
        static int result;
    }

    destructor() {
        SandboxCaller::result = inner("dive_plain");
    }
}

#! reaches the stack limit in the code of a sandbox that has no stack size limit, and calls one that has one then
class TwoCalls {
    public {
        static *Program first;
        static *Program second;
        static hash<string, int> limits;
    }

    destructor() {
        TwoCalls::limits.start = stack_limit();
        TwoCalls::first.callFunction("dive_from", 1000000, False);
        TwoCalls::limits.first = stack_limit();
        TwoCalls::second.callFunction("dive_from", 0, False);
        TwoCalls::limits.second = stack_limit();
        TwoCalls::first.callFunction("dive_from", 1000000, False);
        TwoCalls::limits.again = stack_limit();
    }
}

#! Returns the stack limit in force, as the distance from the start of the thread's stack; 0 without a debug build
int sub stack_limit() {
%ifdef QoreDebug
    return dbg_stack_limit();
%else
    return 0;
%endif
}

#! Returns a sandbox that calls the code of the other one with inner()
Program sub get_outer_program(int limit) {
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    sm.setMaxStackSize(limit);
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.importFunction("inner");
    p.importFunction("note_limit");
    p.parse(OuterCode, "outer");
    return p;
}

#! Returns a Program with a sandbox of its own that the code of another sandbox created
/** A sandbox cannot create one with a higher limit than its own, but the host can lower the creator's limit later
*/
Program sub get_created_program(int limit, int creator_limit, *int later_creator_limit) {
    Program p = get_program(creator_limit, CreatorCode);
    Program created = p.callFunction("create", Code, limit);
    if (later_creator_limit) {
        p.getSandboxManager().setMaxStackSize(later_creator_limit);
    }
    return created;
}

Program sub get_program(int limit, string code = Code) {
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    sm.setMaxStackSize(limit);
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.importClass("HostGuard");
    p.importClass("HostGuardFunction");
    p.importClass("HostLimits");
    p.importClass("HostCaller");
    p.importFunction("host_held");
    p.importFunction("note_limit");
    p.parse(code, "sandboxed");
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
int pads = (shift ARGV).toInt();
set_default_thread_stack_size(1024 * 1024);
run_thread(sub () {
    Program p = get_program(limit);
    foreach string what in (("AutoLock", "guard", "guard, function", "guard, exit block", "guard in a member",
        "host guard", "host guard, function")) {
        printf("%s: %s\n", what, p.callFunction("run", what, pads));
    }
    # both sandboxes govern the call of the host into the Program, whichever has the lower limit
    foreach hash<auto> i in ({
        "created": (limit, limit * 2),
        "created, limit of the creator": (limit * 2, limit * 2, limit),
        "created, same limit": (limit, limit),
    }.pairIterator()) {
        Program created = get_created_program(i.value[0], i.value[1], i.value[2]);
        foreach string what in (("guard", "guard, exit block", "host guard")) {
            printf("%s, %s: %s\n", i.key, what, created.callFunction("run", what, pads));
        }
        remove created;
    }
    # the host drops the objects of the sandbox at the limit of the thread
    printf("dropped by the host, guard: %s\n", HostDropper::run(p, False));
    printf("dropped by the host, guard, exit block: %s\n", HostDropper::run(p, True));
    # objects of the classes of the sandbox that the host creates itself
    {
        Program maker(PO_NEW_STYLE);
        p.callFunction("export_guards", maker);
        maker.parse("object sub make_guard(bool exit_block) {
            return exit_block ? new GuardExit() : new Guard();
        }", "maker");
        printf("created by the host, guard: %s\n", HostDropper::run(p, False, maker));
        printf("created by the host, guard, exit block: %s\n", HostDropper::run(p, True, maker));
    }
    printf("nested: %s\n", p.callFunction("nested"));
    printf("repeated: %s\n", p.callFunction("repeated", 50));
    printf("chain: %s\n", p.callFunction("chain"));

    printf("builtin: %s\n", p.callFunction("builtin"));
    printf("builtin in a destructor: %s\n", p.callFunction("builtin_in_destructor"));

    # a sandbox in another one whose limit is less than the slice of a destructor beyond its own
    Program outer = get_outer_program(limit + 20480);
    InnerSandbox::p = get_program(limit * 2);
    # the first call can start with less stack left than the others
    outer.callFunction("call_inner", "dive_plain");
    int outer_plain = outer.callFunction("call_inner", "dive_plain");
    # the limit of the other sandbox is in force
    printf("builtin in another sandbox: %s\n", outer.callFunction("call_inner", "builtin"));
    InnerSandbox::p = p;
    hash<auto> levels = outer.callFunction("call_inner", "dive_destructor");
    printf("in another sandbox: plain=%d destructor=%d outer=%d alone=%d\n", levels.plain, levels.destructor,
        outer_plain, p.callFunction("dive_destructor").destructor);
    # code of the sandbox that a destructor of the host calls: the slice is not for it
    {
        SandboxCaller sc();
    }
    printf("called by a destructor: levels=%d direct=%d\n", SandboxCaller::result, inner("dive_plain"));
%ifdef QoreDebug
    # the limits themselves: that of the other sandbox is nearer than the end of the slice, or beyond it
    foreach int distance in ((20480, 65536)) {
        outer = get_outer_program(limit + distance);
        StackLimits::seen = {};
        outer.callFunction("call_inner", "limits");
        printf("limits, %d: inner=%d destructor=%d outer=%d\n", distance, StackLimits::seen.inner,
            StackLimits::seen.destructor, StackLimits::seen.outer);
    }
    # a thread that the code starts in such a call: the limits of both calls hold in it
    foreach int distance in ((20480, 65536)) {
        outer = get_outer_program(limit + distance);
        StackLimits::seen = {};
        outer.callFunction("call_inner", "limits_thread");
        printf("limits, thread, %d: inner=%d destructor=%d\n", distance, StackLimits::seen.inner,
            StackLimits::seen.destructor);
    }
    # as before, where two sandboxes govern the call that starts the thread: both limits are of that call
    {
        Program created = get_created_program(limit, limit);
        StackLimits::seen = {};
        created.callFunction("limits_thread");
        printf("limits, thread, created: inner=%d destructor=%d\n", StackLimits::seen.inner,
            StackLimits::seen.destructor);
    }
    # an object of the sandbox that the code of another one drops: the limit of that one is as before afterwards
    InnerSandbox::p = p;
    foreach int distance in ((20480, 65536)) {
        outer = get_outer_program(limit + distance);
        StackLimits::seen = {};
        outer.callFunction("drop_inner");
        printf("limits, dropped in another sandbox, %d: destructor=%d after=%d outer=%d\n", distance,
            StackLimits::seen.destructor, StackLimits::seen.after, StackLimits::seen.outer);
    }
    # a method of the host's class calls the Program: the object is of the sandbox that created the Program
    {
        Program creator = get_program(limit + 20480, CreatorCode);
        Program created = creator.callFunction("create", Code, limit);
        HostCaller caller = creator.callFunction("make_caller");
        StackLimits::seen = {};
        caller.call(created);
        printf("limits, called by an object of the creator: inner=%d destructor=%d outer=%d\n",
            StackLimits::seen.inner, StackLimits::seen.destructor, StackLimits::seen.outer);
    }
    # the destructors of both classes of an object have the slice
    StackLimits::seen = {};
    p.callFunction("limits_parts");
    printf("limits, parts: inner=%d destructor=%d host_inner=%d host_destructor=%d\n", StackLimits::seen.inner,
        StackLimits::seen.destructor, StackLimits::seen."host inner", StackLimits::seen."host destructor");
    # the destructor that releases the lock has the slice at one of the levels
    StackLimits::seen = {};
    string guards = p.callFunction("limits_guard");
    printf("limits, guard: inner=%d destructor=%d %s\n", StackLimits::seen.inner, StackLimits::seen.destructor,
        guards);
    # the limit of the thread is reached in the destructors of the host: it is the same afterwards, whatever calls into
    # sandboxes the destructors made
    {
        TwoCalls::first = get_program(limit);
        TwoCalls::first.getSandboxManager().setMaxStackSize(0);
        TwoCalls::first.getSandboxManager().setWallTimeLimit(300000);
        TwoCalls::second = get_program(limit);
        int before = stack_limit();
        TwoCalls::limits = {};
        {
            TwoCalls t();
        }
        printf("limits, of the thread, two calls: before=%d start=%d first=%d second=%d again=%d after=%d\n", before,
            TwoCalls::limits.start, TwoCalls::limits.first, TwoCalls::limits.second, TwoCalls::limits.again,
            stack_limit());
        remove TwoCalls::first;
        remove TwoCalls::second;
    }
    # the limit of the sandbox ends between that of the thread and the end of the slice: only the calls that start
    # after the first destructor has reached the limit of the thread tighten it
    {
        StackLimits::seen = {};
        Program near = get_program(limit);
        near.callFunction("limits");
        int start = StackLimits::seen.inner - limit;
        int before = stack_limit();
        int same = 0;
        int calls = 0;
        foreach int distance in ((8192, 16384, 24576)) {
            near.getSandboxManager().setMaxStackSize(limit);
            object obj = near.callFunction("make_limits_with_base");
            near.getSandboxManager().setMaxStackSize(before - start + distance);
            remove obj;
            ++calls;
            if (stack_limit() == before) {
                ++same;
            }
        }
        printf("limits, of the thread, two destructors: calls=%d same=%d\n", calls, same);
    }
    # a destructor in one that has used up the slice
    StackLimits::seen = {};
    p.callFunction("limits_nested");
    printf("limits, nested: inner=%d destructor=%d\n", StackLimits::seen.inner, StackLimits::seen.destructor);
    # the limit of the thread is in force, and that of the sandbox ends a little beyond it
    {
        StackLimits::seen = {};
        Program near = get_program(limit);
        near.callFunction("limits");
        int start = StackLimits::seen.inner - limit;
        note_limit("thread");
        near.getSandboxManager().setMaxStackSize(StackLimits::seen.thread - start + 4096);
        int thread_limit = StackLimits::seen.thread;
        StackLimits::seen = {};
        near.callFunction("limits");
        printf("limits, near that of the thread: thread=%d inner=%d destructor=%d\n", thread_limit,
            StackLimits::seen.inner, StackLimits::seen.destructor);
    }
    # the code of a sandbox calls a Program that it created: the limit of its own call is in force, and
    # holds as that of any outer call
    StackLimits::seen = {};
    get_program(limit, CreatorCode).callFunction("create_and_call", Code, limit);
    printf("limits, called by the creator: inner=%d destructor=%d outer=%d\n", StackLimits::seen.inner,
        StackLimits::seen.destructor, StackLimits::seen.outer);
    # the host calls a Program that the sandbox created, whose code calls a function of another one with a limit of its
    # own: only the first call is one entry with that of the creator's sandbox, whose limit holds for the second one
    {
        Program creator = get_program(limit + 16384, CreatorCode);
        Program created = creator.callFunction("create", Code, limit);
        Program caller = creator.callFunction("create_caller", created);
        StackLimits::seen = {};
        caller.callFunction("call_limits");
        printf("limits, function of another created Program: inner=%d destructor=%d outer=%d\n",
            StackLimits::seen.inner, StackLimits::seen.destructor, StackLimits::seen.outer);
    }
    # a destructor that an exit block runs beyond the limit: the step of the block and the slice of the destructor
    StackLimits::seen = {};
    int calls = get_program(limit).callFunction("limits_exit");
    printf("limits, exit block: inner=%d block=%d destructor=%d calls=%d\n", StackLimits::seen.inner,
        StackLimits::seen."exit block", StackLimits::seen.destructor, calls);
    # a destructor that gets its slice in an exit block of its own, and goes on after the block
    StackLimits::seen = {};
    InnerSandbox::p = get_program(100000);
    get_outer_program(limit).callFunction("after_block");
    printf("limits, after an exit block: outer=%d start=%d block=%d destructor=%d\n", StackLimits::seen.outer,
        StackLimits::seen."of the block", StackLimits::seen."in the block", StackLimits::seen."after the block");
%endif
    # the time limit of the sandbox ends a destructor that uses the slice
    StackLimits::seen = {};
    Program timed = get_program(limit);
    timed.getSandboxManager().setWallTimeLimit(1000);
    string err = "none";
    try {
        timed.callFunction("endless");
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    printf("endless: err=%s slice=%d\n", err, (StackLimits::seen.endless ?? 0) - (StackLimits::seen.inner ?? 0));
    remove InnerSandbox::p;
});
printf("DONE\n");
