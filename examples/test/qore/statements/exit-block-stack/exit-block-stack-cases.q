#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by ExitBlockStack-<n>.qtest: prints one "case|result|expected result" line for each case and "end||" last; the
# argument is the half of the cases to run (1 or 2), all are run without it.  With a debug build of the library, it also
# prints "tier: <ast, ir or native>: <name>" for the functions with exit blocks in Programs of their own

%modern
%no-child-restrictions

our Mutex m();
our Counter done(1);
our list<Mutex> locks = map new Mutex(), xrange(0, 40);
our int work = 0;
our int calls = 0;
our string log = "";

int sub deep(int n) { return deep(n + 1) + 1; }
int sub calm(int n) { return n + 1; }
int sub levels(int n) { return n ? levels(n - 1) + 1 : 0; }
int sub down(int d, code w) { return d ? down(d - 1, w) + 1 : w(); }

sub result(string name, auto actual, auto expected) {
    printf("%s|%s|%s\n", name, string(actual), string(expected));
    flush();
}

#! prints how a function of another Program ran: from the AST, from its IR or as native code
sub tier(string name, code f) {
%ifdef QoreDebug
    printf("tier: %s: %s\n", dbg_jit_drop_native_code(f) ? "native"
        : (dbg_ir_guard_profile_type_count(f) == -1 ? "ast" : "ir"), name);
    flush();
%endif
}

list<string> sub chain(hash<ExceptionInfo> ex) {
    list<string> rv = ();
    *hash<ExceptionInfo> e = ex;
    while (e) { rv += e.err + ": " + e.desc; e = e.next; }
    return rv;
}

#! checks that at most eight exceptions are kept, and that one more gives the number of the others
sub few_exceptions(string name, list<string> l) {
    result(name + ": exceptions", l.size() >= 2 && l.size() <= 9, True);
    result(name + ": exceptions left out", (select l, $1 =~
        /^STACK-LIMIT-EXCEEDED: the stack size limit was exceeded [0-9]+ more times? in exit blocks/).size(), 1);
    result(name + ": the last gives their number", l.last() =~ /was exceeded [0-9]+ more times? in exit blocks/, True);
}

# nine exceptions of the stack limit
sub nine() {
    on_exit deep(1);
    on_exit deep(2);
    on_exit deep(3);
    on_exit deep(4);
    on_exit deep(5);
    on_exit deep(6);
    on_exit deep(7);
    on_exit deep(8);
    deep(0);
}
sub nine_after_normal_end() { on_exit nine(); calm(1); }
sub nine_after_exception() { on_exit nine(); throw "ORIGINAL", "x"; }
sub nine_rethrown() { try { nine(); } catch (hash<ExceptionInfo> ex) { rethrow; } }
sub nine_rethrown_in_block() { on_error rethrow; nine(); }
# the rethrown chains and one of another block after them
sub rethrown_twice() { on_exit nine_rethrown_in_block(); on_exit nine_rethrown(); nine(); }
sub nine_twice() { on_exit nine_after_exception(); on_exit nine_after_exception(); throw "FIRST", "x"; }

#! checks that the first exceptions are kept, and that one more, the last, gives the number of all that are not
sub check_chain(string name, code f, string others, int count) {
    list<string> l = ();
    try { f(); } catch (hash<ExceptionInfo> ex) { l = chain(ex); }
    result(name + ": others", (map $1, l, $1 !~ /^STACK-LIMIT-EXCEEDED/).join(","), others);
    result(name + ": the first is kept", l[0] !~ /more times? in exit blocks/, True);
    result(name + ": one number", (select l, $1 =~ /more times? in exit blocks/).size(), 1);
    result(name + ": it is the last", l.last() =~ /more times? in exit blocks/, True);
    result(name + ": all are counted", (select l, $1 =~ /^STACK-LIMIT-EXCEEDED/).size() - 1
        + ((l.last() =~ x/exceeded ([0-9]+) more/)[0] ?? "0").toInt(), count);
}

sub chains() {
    check_chain("nine after a normal end", \nine_after_normal_end(), "", 9);
    check_chain("nine after an exception", \nine_after_exception(), "ORIGINAL: x", 9);
    check_chain("nine twice", \nine_twice(), "FIRST: x,ORIGINAL: x,ORIGINAL: x", 18);
    check_chain("nine rethrown", \nine_rethrown(), "", 9);
    check_chain("nine rethrown in a block", \nine_rethrown_in_block(), "", 9);
    check_chain("nine and nine rethrown twice", \rethrown_twice(), "", 27);
}

#! the number of failures: compiled code can report one call that fails several times, from the same call stack
int sub failures(hash<ExceptionInfo> ex) {
    hash<string, bool> rv();
    *hash<ExceptionInfo> e = ex;
    while (e) { rv{e.err + e.desc + e.callstack.size()} = True; e = e.next; }
    return rv.size();
}

#! the greatest depth at which the code can be called
int sub max_depth(code w) {
    int lo = 0;
    int hi = 200000;
    # Double the probe until it brackets the limit, then bisect. Starting at 100000
    # repeatedly overflows small stacks before the search reaches a depth that fits.
    int d = 512;
    while (lo < hi) {
        try {
            down(d, w);
            lo = d;
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "STACK-LIMIT-EXCEEDED") { rethrow; }
            hi = d - 1;
        }
        d = lo && lo * 2 < hi ? lo * 2 : (lo + hi + 1) / 2;
    }
    return lo;
}

int sub all_blocks() {
    ++calls;
    on_exit log += "x";
    on_error log += "e";
    on_success log += "s";
    return 1;
}

int sub all_blocks_other_order() {
    ++calls;
    on_success log += "s";
    on_exit log += "x";
    on_error log += "e";
    return 1;
}

int sub blocks_in_loop() {
    int rv = 0;
    for (int i = 0; i < 2; ++i) {
        ++calls;
        on_exit log += "x";
        on_error log += "e";
        on_success log += "s";
        ++rv;
    }
    return rv;
}

int sub blocks_in_block() {
    int rv = 0;
    {
        ++calls;
        on_exit log += "x";
        on_error log += "e";
        on_success log += "s";
        ++rv;
    }
    log += ".";
    return rv;
}

#! with a statement between them, each block asks for the stack that it needs, the first one before the statement runs
int sub statement_between() {
    ++calls;
    on_exit log += "a";
    log += ".";
    on_exit log += "b";
    calm(1);
    return 1;
}

#! a registration that fails runs the on_exit and on_error blocks once in the usual order, and no on_success block
sub registration(string name, code f, string normal, string refused) {
    int count = 0;
    hash<string, bool> logs();
    # in the default execution mode the code can be compiled between the measurement and the calls
    for (int round = 0; round < 5 && !count; ++round) {
        int d = max_depth(int sub () { return calm(1); });
        count = registration_calls(d, f, normal, refused, \logs);
    }
    result(name + ": refused", count > 0, True);
    result(name + ": blocks", (keys logs).join("; "), "");
}

#! calls the function at each depth near the greatest one and returns the number of refused registrations
int sub registration_calls(int d, code f, string normal, string refused, reference<hash<string, bool>> logs) {
    int count = 0;
    for (int i = -1; i < 60 && i <= d; ++i) {
        calls = 0;
        log = "";
        try {
            down(d - i, f);
            if (log != normal) { logs{"normal: " + log} = True; }
        } catch (hash<ExceptionInfo> ex) {
            # the function was not called
            if (!calls) { continue; }
            if (chain(ex)[0] !~ /^STACK-LIMIT-EXCEEDED: .*exit block/) { logs{chain(ex)[0]} = True; }
            if (log != refused) { logs{"refused: " + log} = True; }
            ++count;
        }
    }
    return count;
}

#! the block that is registered first runs last: after one that uses the rest of the stack
int sub after_deep_block() {
    ++calls;
    on_exit log += "u";
    on_exit deep(1);
    return 1;
}

#! after one that uses the rest of the stack, when the function itself fails
int sub after_deep_block_failed() {
    ++calls;
    on_exit log += "u";
    on_error deep(1);
    return deep(1);
}

#! after one that raises an exception
int sub after_raising_block() {
    ++calls;
    on_exit log += "u";
    on_exit throw "BLOCK";
    return 1;
}

#! after three others, each of which uses the rest of the stack
int sub after_deep_blocks() {
    ++calls;
    on_exit log += "u";
    on_exit deep(1);
    on_exit deep(1);
    on_error deep(1);
    return deep(1);
}

class Unlocked {
    destructor() {
        ++calls;
        on_exit log += "u";
        on_exit deep(1);
        calm(1);
    }
}

#! in a destructor, which has a slice of the stack of its own near its end
int sub in_destructor() {
    {
        Unlocked u();
    }
    return 1;
}

#! the block of a lock runs exactly once in each call of the function, from the greatest depth on
sub once(string name, code f) {
    int count = 0;
    hash<string, bool> logs();
    int d = max_depth(int sub () { return calm(1); });
    for (int i = -1; i < 120 && i <= d; ++i) {
        calls = 0;
        log = "";
        try { down(d - i, f); } catch (hash<ExceptionInfo> ex) { }
        if (calls) {
            ++count;
            if (log != "u") { logs{sprintf("%d calls: %s", calls, log)} = True; }
        }
    }
    result(name + ": called", count > 0, True);
    result(name + ": block", (keys logs).join("; "), "");
}

sub raise() {
    on_exit deep(1);
    throw "ORIGINAL", "first";
}

#! the original exception stays the first
sub original() {
    try { raise(); } catch (hash<ExceptionInfo> ex) {
        list<string> l = chain(ex);
        result("the original exception", l[0], "ORIGINAL: first");
        result("the exception of the block", l[1] =~ /^STACK-LIMIT-EXCEEDED/, True);
        result("the number of exceptions", failures(ex), 2);
    }
}

#! each level's block recurses again
int sub doubling(int n) {
    ++calls;
    on_exit doubling(n + 1);
    return doubling(n + 1);
}

#! the same in a function that rethrows the exception, which leaves the chain behind
int sub doubling_rethrow(int n) {
    ++calls;
    on_exit doubling_rethrow(n + 1);
    try {
        return doubling_rethrow(n + 1);
    } catch (hash<ExceptionInfo> ex) {
        rethrow;
    }
}

#! the same with another text
int sub doubling_rethrow_as(int n) {
    ++calls;
    on_exit doubling_rethrow_as(n + 1);
    try {
        return doubling_rethrow_as(n + 1);
    } catch (hash<ExceptionInfo> ex) {
        rethrow "OTHER", ex.desc;
    }
}

#! the same with a block in a handler, which rethrows the exception
int sub doubling_rethrow_in_block(int n) {
    ++calls;
    on_error {
        on_exit doubling_rethrow_in_block(n + 1);
        rethrow;
    }
    return doubling_rethrow_in_block(n + 1);
}

sub bounded_rethrow() {
    hash<string, code> forms = {
        "rethrow": \doubling_rethrow(),
        "rethrow with another error": \doubling_rethrow_as(),
        "rethrow in a block": \doubling_rethrow_in_block(),
    };
    # each rethrow copies the call stack: a smaller stack keeps the time short
    int size = get_default_thread_stack_size();
    set_default_thread_stack_size(524288);
    on_exit set_default_thread_stack_size(size);
    foreach hash<auto> i in (forms.pairIterator()) {
        calls = 0;
        string err = "";
        code f = i.value;
        Counter ended(1);
        background sub () {
            on_exit ended.dec();
            try { f(0); } catch (hash<ExceptionInfo> ex) { err = ex.err; }
        }();
        ended.waitForZero();
        result("recursive blocks, " + i.key + ": exception", err,
            i.key =~ /another/ ? "OTHER" : "STACK-LIMIT-EXCEEDED");
        result("recursive blocks, " + i.key + ": calls", calls > 100 && calls < 20000, True);
    }
}

#! blocks that recurse over the whole stack end after a bounded number of calls
sub bounded() {
    calls = 0;
    try { doubling(0); } catch (hash<ExceptionInfo> ex) {
        result("recursive blocks: first exception", chain(ex)[0] =~ /^STACK-LIMIT-EXCEEDED/, True);
        few_exceptions("recursive blocks", chain(ex));
    }
    # the number doubles with each level without a bound, and grows with the square of the stack size if each level has
    # a bound of its own
    result("recursive blocks: calls", calls > 100 && calls < 100000, True);
}

#! the same with functions that call each other: a few, and more than are told apart
sub bounded_functions() {
    foreach int size in ((3, 24)) {
        Program p(PO_NEW_STYLE);
        # without %modern, the code would be interpreted from the AST in every execution mode
        string source = "%modern\nour int calls = 0;\n";
        for (int i = 0; i < size; ++i) {
            source += sprintf("int sub f%d(int n) { ++calls; on_exit f%d(n + 1); return f%d(n + 1); }\n", i,
                (i + 1) % size, (i + 2) % size);
        }
        p.parse(source + "int sub get() { return calls; }\ncode sub get_code() { return \\f0(); }\n", "functions");
        string err;
        try { p.callFunction("f0", 0); } catch (hash<ExceptionInfo> ex) { err = ex.err; }
        result(sprintf("%d functions that call each other: exception", size), err, "STACK-LIMIT-EXCEEDED");
        int n = p.callFunction("get");
        # the number grows with the stack size, and with its square if each level has a bound of its own (368,000 with a
        # stack of 1 MB in ast); more calls fit if the functions are compiled to native code while they recurse
        result(sprintf("%d functions that call each other: calls", size), n > 100 && n < 60000, True);
        tier(sprintf("%d functions that call each other", size), p.callFunction("get_code"));
    }
}

#! a block far above the failure has the stack that it needs
int sub roomy() {
    on_exit work = levels(100);
    return deep(1);
}

sub room() {
    work = 0;
    try { roomy(); } catch (hash<ExceptionInfo> ex) {
        result("a block with many calls: exceptions", failures(ex), 1);
    }
    result("a block with many calls", work, 100);
}

#! blocks at each level that use up the stack
int sub failing_levels(int n) {
    ++calls;
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    on_exit deep(1);
    return failing_levels(n + 1) + 1;
}

#! a clean-up that calls a function and has a block of its own
sub outer_cleanup() {
    on_exit { log += "x"; }
    log += levels(1) ? "b" : "-";
}

#! the block of the first function can still call a function with an exit block after blocks have failed at every level
int sub first_level() {
    on_exit outer_cleanup();
    return failing_levels(0);
}

/** This is run before any other case: the first run starts in the interpreter and goes on in native code in jit and
    tiered mode, where each statement still counts as one.  A thread with a smaller stack runs it: each block at each
    level goes down to the end of the stack, so the time grows with the square of the size.  It has the size of the
    threads of refused_after(), which can get its stack again: they must all have the same size
*/
sub after_many_failures() {
    int size = get_default_thread_stack_size();
    set_default_thread_stack_size(262144);
    on_exit set_default_thread_stack_size(size);
    foreach int run in ((1, 2, 3)) {
        log = "";
        calls = 0;
        string err = "";
        Counter ended(1);
        background sub () {
            on_exit ended.dec();
            try { first_level(); } catch (hash<ExceptionInfo> ex) { err = ex.err; }
        }();
        ended.waitForZero();
        result(sprintf("after many failures: error, run %d", run), err, "STACK-LIMIT-EXCEEDED");
        # eight blocks fail at each level: more than the number after which a block gets less than the whole reserve
        result(sprintf("after many failures: more than 100, run %d", run), calls * 8 > 100, True);
        result(sprintf("after many failures: the block of the first function, run %d", run), log, "bx");
    }
}

our bool use_up = False;

#! its block uses up the stack that it gets, or calls a function with an exit block
int sub first_level_twice() {
    on_exit {
        if (use_up) { deep(1); }
        outer_cleanup();
    }
    return failing_levels(0);
}

#! a block that used up the reserve after an exception has it again after the next one
sub after_handled_failures() {
    int size = get_default_thread_stack_size();
    set_default_thread_stack_size(262144);
    on_exit set_default_thread_stack_size(size);
    list<string> logs;
    Counter ended(1);
    background sub () {
        on_exit ended.dec();
        foreach bool b in ((True, False)) {
            use_up = b;
            log = "";
            try { first_level_twice(); } catch (hash<ExceptionInfo> ex) { }
            logs += log;
        }
    }();
    ended.waitForZero();
    result("after handled failures: the block that uses up the stack", logs[0], "");
    result("after handled failures: the same block after the next exception", logs[1], "bx");
}

#! the same if 12 statements in three functions that call each other fail: fewer than are told apart
sub after_failures_of_many() {
    Program p(PO_NEW_STYLE);
    string source = "%modern\nour string log = '';\nint sub deep(int n) { return deep(n + 1) + 1; }\n"
        "sub release() { on_exit log += 'x'; log += 'b'; }\n";
    for (int i = 0; i < 3; ++i) {
        source += sprintf("int sub f%d(int n) { on_exit deep(1); on_exit deep(1); on_exit deep(1); on_exit deep(1); "
            "return f%d(n + 1) + 1; }\n", i, (i + 1) % 3);
    }
    p.parse(source + "int sub first() { on_exit release(); return f0(0); }\nstring sub get() { return log; }\n"
        "code sub get_code() { return \\f0(); }\n",
        "many");
    try { p.callFunction("first"); } catch (hash<ExceptionInfo> ex) {
        result("after failures of 12 statements: error", ex.err, "STACK-LIMIT-EXCEEDED");
    }
    result("after failures of 12 statements: the block of the first function", p.callFunction("get"), "bx");
    tier("failures of 12 statements", p.callFunction("get_code"));
}

#! a block that is registered in each pass of a loop
sub loop() {
    work = 0;
    for (int i = 0; i < 1000; ++i) {
        on_exit ++work;
        calm(i);
    }
    result("a block in a loop", work, 1000);
}

#! the start function of a thread, and a closure
sub starts() {
    Queue q();
    background sub () {
        on_exit q.push("released");
        deep(1);
    }();
    result("the block of a thread", q.get(), "released");
    code c = int sub () {
        on_exit work = -1;
        return deep(1);
    };
    try { c(); } catch (hash<ExceptionInfo> ex) { }
    result("the block of a closure", work, -1);
}

class Released {
    public { code c; }
    constructor(code c) { self.c = c; }
    destructor() { on_exit c(); calm(1); }
}

#! a global variable of a Program that ends, and a call of another Program in a block
sub programs() {
    work = 0;
    {
        Program p(PO_NEW_STYLE | PO_STRICT_ARGS);
        p.importClass("Released");
        p.importFunction("deep");
        p.parse("%modern\nour Released r; sub set(code c) { r = new Released(c); } int sub fail(code c) { on_exit c(); "
            "return deep(1); } code sub get_code() { return \\fail(); }", "p");
        p.callFunction("set", sub () { ++work; });
        try {
            p.callFunction("fail", sub () { on_exit work += 10; deep(1); });
        } catch (hash<ExceptionInfo> ex) {
            result("blocks of two Programs: exceptions", failures(ex), 2);
        }
        result("blocks of two Programs", work, 10);
        tier("blocks of two Programs", p.callFunction("get_code"));
    }
    result("the end of a Program", work, 11);
}

Program sub sandbox(int limit, int ms = 0) {
    SandboxManager sm();
    if (limit) { sm.setMaxStackSize(limit); }
    if (ms) { sm.setWallTimeLimit(ms); }
    # the call into the inner sandbox
    sm.setUncontrolledApiPolicy(True);
    Program p(PO_NO_CHILD_PO_RESTRICTIONS);
    p.setSandboxManager(sm);
    return p;
}

int sub count_calls() { ++work; return count_calls() + 1; }
int sub counting_block() { ++calls; on_exit count_calls(); return 1; }

#! the smallest number of calls that an exit block can make near the end of the stack
int sub least_calls() {
    int rv = -1;
    int d = max_depth(int sub () { return calm(1); });
    for (int i = -1; i < 60 && i <= d; ++i) {
        calls = work = 0;
        try { down(d - i, \counting_block()); } catch (hash<ExceptionInfo> ex) { }
        if (calls && (rv < 0 || work < rv)) { rv = work; }
    }
    return rv;
}

int sub deep_block() {
    on_exit deep(1);
    return 1;
}

#! returns the errors at the limit of a sandbox that do not name it: each failure does, also one within a block's step
int sub unnamed_limits() {
    int rv = 0;
    int refused = 0;
    int d = max_depth(int sub () { return calm(1); });
    for (int i = -1; i < 40 && i <= d; ++i) {
        try { down(d - i, \deep_block()); } catch (hash<ExceptionInfo> ex) {
            *hash<ExceptionInfo> e = ex;
            while (e) {
                ++refused;
                if (e.arg.max_stack_size !== 196608 || e.desc !~ /sandbox/) { ++rv; }
                e = e.next;
            }
        }
    }
    return refused ? rv : -1;
}

#! a block gets stack beyond the limit of the innermost sandbox, but not beyond the limit outside it
sub sandboxes() {
    int far = SandboxManager::callGoverned(\least_calls(), sandbox(196608));
    Program inner = sandbox(196608);
    int near = SandboxManager::callGoverned(int sub () {
        return SandboxManager::callGoverned(\least_calls(), inner);
    }, sandbox(200704));
    result("a sandbox: calls of a block", far > 0, True);
    result("a sandbox: errors without its limit", SandboxManager::callGoverned(\unnamed_limits(), sandbox(196608)), 0);
    result("a sandbox with an outer limit just above: calls of a block", near >= 0 && near < far, True);
    # an inner sandbox that has no stack size limit of its own to go beyond
    Program timed = sandbox(0, 600000);
    result("a sandbox with a time limit in one with a stack limit: calls of a block", SandboxManager::callGoverned(
        int sub () { return SandboxManager::callGoverned(\least_calls(), timed); }, sandbox(196608)) < far, True);
    outer_limits_behind_the_threads_own();
    # the block of a lock, with the limit of a sandbox
    SandboxManager::callGoverned(sub () {
        once("in a sandbox", \all_blocks_once());
        once("in a sandbox, after a block without an end", \after_deep_block());
    }, sandbox(196608));
}

#! the limit of an outer sandbox is not exceeded if the thread's own limit is reached before it, either
sub outer_limits_behind_the_threads_own() {
    Queue q();
    int old = get_default_thread_stack_size();
    set_default_thread_stack_size(262144);
    background sub () {
        on_exit q.push(NOTHING);
        int free = least_calls();
        int less = 0;
        int more = 0;
        Program large = sandbox(10485760);
        Program timed = sandbox(0, 600000);
        for (int kb = 140; kb < 200; kb += 4) {
            list<int> l = map SandboxManager::callGoverned(int sub (Program p) {
                return SandboxManager::callGoverned(\least_calls(), p);
            }, sandbox(kb * 1024), $1), (large, timed);
            if (l[0] < free) { ++less; }
            # both have only what the outer sandbox's limit leaves
            if (abs(l[0] - l[1]) > 1) { ++more; }
        }
        result("outer limits that leave a block less", less > 0, True);
        result("outer limits that a block goes beyond", more, 0);
    }();
    set_default_thread_stack_size(old);
    q.get();
}

int sub all_blocks_once() {
    ++calls;
    on_exit log += "u";
    return 1;
}

sub throw_short(softint n, string code = "T") { if (n) { throw code; } }

#! a function with an exit block, which a block calls
sub with_block() {
    on_exit log += "i";
    calm(1);
    log += "w";
}

#! an exit block in the body of another one
int sub block_in_body() {
    on_exit {
        log += "o";
        on_exit log += "i";
        calm(1);
        log += "w";
    }
    ++calls;
    return 1;
}

#! an exit block that calls a function with one
int sub block_in_call() {
    on_exit {
        log += "o";
        with_block();
    }
    ++calls;
    return 1;
}

#! an exit block that calls a function with one through another function, which uses some of the stack
int sub block_in_deeper_call() {
    on_exit {
        log += "o";
        between();
    }
    ++calls;
    return 1;
}

sub between() {
    int before = log.size();
    with_block();
    log += log.size() > before ? "" : "?";
}

#! an exit block that calls a function whose exit block calls another one with an exit block
int sub block_in_two_calls() {
    on_exit {
        log += "o";
        middle();
        log += "w";
    }
    ++calls;
    return 1;
}

sub middle() {
    on_exit {
        log += "m";
        with_block();
        log += "e";
    }
    calm(1);
}

#! the inner block runs in any case, and at a normal exit the block does all of its work, also what a function does that
#! it calls; where the block runs because the stack is used up, only a block in its own body is never refused
sub nested(string name, code f, string refused_ok, string ok = "owi") {
    int normal = 0;
    int refused = 0;
    hash<string, bool> logs();
    int d = max_depth(int sub () { return calm(1); });
    for (int i = -1; i < 400 && i <= d; ++i) {
        calls = 0;
        log = "";
        try { down(d - i, f); } catch (hash<ExceptionInfo> ex) { }
        if (calls) {
            ++normal;
            if (log != ok) { logs{"normal: " + log} = True; }
        } else if (log.val()) {
            ++refused;
            if (!inlist(log, refused_ok.split(","))) { logs{"refused: " + log} = True; }
        }
    }
    result(name + ": normal exits", normal > 0, True);
    result(name + ": refused", refused > 0, True);
    result(name + ": blocks", (keys logs).join("; "), "");
}

#! each level's block has a block of its own
int sub nested_recursion(int n) {
    ++calls;
    on_exit {
        on_exit log = "i";
        nested_recursion(n + 1);
    }
    return nested_recursion(n + 1);
}

#! nested blocks that recurse end after a bounded number of calls, too
sub bounded_nested() {
    calls = 0;
    try { nested_recursion(0); } catch (hash<ExceptionInfo> ex) {
        few_exceptions("recursive nested blocks", chain(ex));
    }
    result("recursive nested blocks: calls", calls > 100 && calls < 200000, True);
}

#! runs an exit block that ends in the given way
int sub ended_block(int form) {
    on_exit {
        switch (form) {
            case 1: break;
            case 2: throw "T";
            case 3: return 2;
            case 4: {
                on_exit throw "T";
                break;
            }
            case 5: {
                on_error log = "";
                foreach int i in (1, 2) { on_exit { if (i == 2) { throw "T"; } } }
            }
            case 6: {
                try {
                    on_exit throw "T";
                    return 3;
                } catch (hash<ExceptionInfo> ex) {
                    log = "";
                }
            }
        }
    }
    return 1;
}

#! leaves blocks with an exit block, whose code runs, in the given way
int sub left_block(int form) {
    for (int i = 0; i < 3; ++i) {
        on_exit calm(1);
        switch (form) {
            case 7: break;
            case 8: continue;
            case 9: {
                on_success calm(1);
                return 1;
            }
            case 10: {
                code f = int sub () { on_exit { on_exit throw "T"; } return i; };
                f();
                break;
            }
            case 11: {
                on_exit { on_error calm(1); throw "T"; }
                throw "U";
            }
        }
        if (form == 7) { break; }
        if (form == 8) { continue; }
    }
    return 2;
}

#! calls a function with an exit block after an exit block has ended in the given way
int sub after_block(int form) {
    if (form) {
        try {
            if (form < 7) { ended_block(form); } else { left_block(form); }
        } catch (hash<ExceptionInfo> ex) {
        }
    }
    log = "";
    with_block();
    return 1;
}

#! the depths at which a function with an exit block is refused
hashdecl RefusedDepths {
    #! the number of these depths
    int count = 0;
    #! the greatest depth of all, and the first and the last distance from it at which the function is refused
    int depth = 0;
    int first = -1;
    int last = -1;
}

#! returns at which of the greatest depths a function with an exit block is refused after a block that ended so
/** in a new thread, so that a block that ended before in another form has no influence
*/
hash<RefusedDepths> sub refused_after(int form) {
    int size = get_default_thread_stack_size();
    set_default_thread_stack_size(262144);
    on_exit set_default_thread_stack_size(size);
    hash<RefusedDepths> rv();
    Counter done(1);
    background sub () {
        on_exit done.dec();
        int d = max_depth(int sub () { return calm(1); });
        rv.depth = d;
        for (int i = 0; i < 400 && i <= d; ++i) {
            log = "";
            try { down(d - i, int sub () { return after_block(form); }); } catch (hash<ExceptionInfo> ex) { }
            if (log == "i") {
                ++rv.count;
                if (rv.first < 0) { rv.first = i; }
                rv.last = i;
            }
        }
    }();
    done.waitForZero();
    return rv;
}

#! an exit block counts as running until it ends, however it ends: then a function needs the whole reserve again
sub ended() {
    hash<RefusedDepths> refused = refused_after(0);
    for (int round = 0; round < 10; ++round) {
        hash<RefusedDepths> before = refused;
        refused = refused_after(0);
        if (before == refused) { break; }
    }
    result("after an exit block: refused without one", refused.count > 0, True);
    for (int form = 1; form < 12; ++form) {
        hash<RefusedDepths> n;
        bool stable = False;
        # the code can be compiled during a measurement, and compiled code needs another size.  The number of depths
        # alone does not show it: the depths can move and stay as many, and a measurement in which they move then has
        # one more or one less.  A round counts if the depths without a block are the same ones before and after it,
        # and if two measurements with the block give the same depths
        for (int round = 0; round < 10 && !stable; ++round) {
            hash<RefusedDepths> before = refused;
            n = refused_after(form);
            hash<RefusedDepths> again = refused_after(form);
            refused = refused_after(0);
            stable = before == refused && n == again;
        }
        result("after an exit block: form " + form, stable ? n.count : sprintf("no stable measurement: %y", n),
            refused.count);
    }
}

#! an exit block runs with an exception whose code is not a long string, or not a string
sub codes() {
    string seen = "";
    try {
        on_exit seen += "x";
        on_error seen += "e";
        throw_short(1);
    } catch (hash<ExceptionInfo> ex) {
        seen += (ex.err === "T") ? "." : "?";
    }
    foreach auto code in ("E", "a" + calls.toString(), "", 1, NOTHING, "STACK-LIMIT-EXCEEDED") {
        try {
            on_exit seen += "x";
            on_error seen += "e";
            throw code, "text";
        } catch (hash<ExceptionInfo> ex) {
            seen += (ex.err === code) ? "." : "?";
        }
    }
    result("other error codes", seen, strmul("ex.", 7));
}

#! takes a lock at each level and releases it in the level's exit block
sub cleanup(int n) {
    locks[n].lock();
    ++calls;
    on_exit {
        locks[n].unlock();
        ++work;
    }
    if (n < 40) { cleanup(n + 1); }
}

int sub cleanup_after_failure() { on_exit cleanup(0); return deep(1); }
int sub cleanup_at_exit() { on_exit cleanup(0); return calm(1); }

class Tree {
    destructor() { cleanup(0); }
}

int sub cleanup_in_destructor() {
    {
        Tree t();
    }
    return calm(1);
}

#! each lock that such a clean-up takes is released, from the greatest depth on
sub cleanups(string name, code f) {
    int taken = 0;
    int kept = 0;
    int d = max_depth(int sub () { return calm(1); });
    for (int i = -1; i < 300 && i <= d; ++i) {
        calls = work = 0;
        try { down(d - i, f); } catch (hash<ExceptionInfo> ex) { }
        taken += calls;
        kept += calls - work;
        # a lock that is still held would make the next calls fail
        foreach Mutex l in (locks) {
            if (l.lockOwner() == gettid()) { l.unlock(); }
        }
    }
    result("locks of a recursive clean-up " + name + ": taken", taken > 1000, True);
    result("locks of a recursive clean-up " + name + ": kept", kept, 0);
}

sub first_half() {
    after_many_failures();
    after_failures_of_many();
    after_handled_failures();
    registration("three blocks", \all_blocks(), "sx", "ex");
    registration("on_success first", \all_blocks_other_order(), "xs", "ex");
    registration("blocks in a loop", \blocks_in_loop(), "sxsx", "ex");
    registration("blocks in a nested block", \blocks_in_block(), "sx.", "ex");
    registration("a statement between two blocks", \statement_between(), ".ba", "a");
    once("after a block without an end", \after_deep_block());
    once("after a block without an end in a function that fails", \after_deep_block_failed());
    once("after a block that raises", \after_raising_block());
    once("after three blocks without an end", \after_deep_blocks());
    once("in a destructor", \in_destructor());
    nested("a block in a block", \block_in_body(), "owi");
    nested("a block in a function that a block calls", \block_in_call(), "owi,oi");
    nested("a block in a function that a block calls through another one", \block_in_deeper_call(), "owi,oi,o");
    nested("two levels of functions that blocks call", \block_in_two_calls(), "omwiew,omwie,omi,om,o", "omwiew");
    ended();
    codes();
}

sub second_half() {
    original();
    bounded();
    bounded_functions();
    bounded_rethrow();
    bounded_nested();
    chains();
    cleanups("in a block after a failure", \cleanup_after_failure());
    cleanups("in a block", \cleanup_at_exit());
    cleanups("in a destructor", \cleanup_in_destructor());
    room();
    loop();
    starts();
    programs();
    sandboxes();
}

sub main(int half) {
    on_exit done.dec();
    if (half != 2) { first_half(); }
    if (half != 1) { second_half(); }
    # the state of the thread is as before: a plain recursion ends with one exception
    try { deep(1); } catch (hash<ExceptionInfo> ex) { result("afterwards", failures(ex), 1); }
    result("end", "", "");
}

set_default_thread_stack_size(1048576);
background main((ARGV[0] ?? "0").toInt());
done.waitForZero();
