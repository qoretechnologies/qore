#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# run by background-code-owner.qtest: a background thread keeps the code that it runs: the code of an Expression is
# released while a thread that it started waits, and the thread then goes on.  ARGV[0] is the execution mode of the
# Programs; the hook that counts the live Programs is called by name, as only a debug library has it

%modern
%no-child-restrictions

#! the time limit for each step, which ends at once in a normal run
const Limit = 60000;

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the functions that the code of the Expressions calls
const Lib = '
our Queue started();
our Queue hold();
our Queue results();

# called in the new thread: says that the thread runs its code, and waits until the code has been released
public int sub gate(int v) {
    started.push(v);
    return hold.get(60000) + v;
}

public nothing sub report(int a, string b, auto c) {
    results.push(sprintf("%d %s %y", a, b, c));
}

public int sub call(code c) {
    c();
    return 1;
}

public int sub fail(int v) {
    gate(v);
    throw "FAIL", "expected";
}

public code sub same(code c) {
    return c;
}

public nothing sub typed<T>(T v) {
    background report(gate(40), "generic " + v.type(), (v, v));
}

# lets one thread go on
public nothing sub release() {
    hold.push(1);
}

public int sub wait_started() {
    return started.get(60000);
}

public string sub get_result() {
    return results.get(60000);
}
';

#! each case: the code of the Expression and what its threads report, in order
const Cases = (
    {"name": "arguments", "expected": ("11 x10 [1, \"a\"]",),
        "code": "call(sub () { int i = 10; background report(gate(i), \"x\" + i, (1, \"a\")); })"},
    {"name": "captured variable", "expected": ("21 twenty {k: 20}",),
        "code": "call(sub () { int i = 20; string s = \"twenty\"; code c = int sub () { return i; }; "
            "background report(gate(c()), s, {\"k\": c()}); })"},
    {"name": "nested closure", "expected": ("31 inner [2, 4, 6]",),
        "code": "call(sub () { code c = sub (int n) { background report(gate(n), \"inner\", "
            "(map $1 * 2, (1, 2, 3))); }; c(30); })"},
    {"name": "generic function", "expected": ("41 generic string [\"g\", \"g\"]",),
        "code": "call(sub () { typed<string>(\"g\"); })"},
    {"name": "exit block", "expected": ("51 on_exit 5",),
        "code": "call(sub () { int i = 5; on_exit { background report(gate(i * 10), \"on_exit\", i); } ++i; --i; })"},
    {"name": "loop", "threads": 3, "expected": ("61 loop 0", "62 loop 1", "63 loop 2"),
        "code": "call(sub () { for (int i = 0; i < 3; ++i) { background report(gate(60 + i), \"loop\", i); } })"},
    {"name": "closure called in the thread", "expected": ("71 closure 7",),
        "code": "call(sub () { int i = 7; background (sub (int n) { report(gate(n * 10), \"closure\", n); })(i); })"},
    {"name": "background in a background expression", "threads": 2, "ordered": True,
        "expected": ("81 inner True", "81 outer True"),
        "code": "call(sub () { background report(gate(80), \"outer\", "
            "(background report(gate(80), \"inner\", True)) > 0); })"},
);

# returns the number of live Programs when no other thread runs, or 0 with a library that does not count them
int sub live_programs() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        return 0;
    }
    if (!call_function("dbg_wait_thread_counter_at_most", 0, Limit)) {
        throw "THREAD-ERROR", "a thread is still running";
    }
    return call_function("dbg_get_live_program_count");
}

Program sub get_program(ExecMode mode) {
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_STRONG_ENCAPSULATION);
    p.setExecMode(mode);
    p.parse(Lib, "lib");
    # creates the queues
    p.run();
    return p;
}

# evaluates the Expression, which is deleted on return with its code
nothing sub run_expression(Program p, string str) {
    Expression e(p, str, "expression");
    e.eval();
}

sub run_case(ExecMode mode, hash<auto> c) {
    Program p = get_program(mode);
    on_exit delete p;
    run_expression(p, c.code);
    int threads = c.threads ?? 1;
    # other code takes the memory of the code that has been deleted
    for (int i = 0; i < 50; ++i) {
        Expression e(p, sprintf("call(sub () { int i = %d; i += %d; })", i, i), "expression");
        e.eval();
    }
    # the threads of a case all start before one of them goes on, or one after the other (ordered)
    list<string> l();
    if (c.ordered) {
        for (int i = 0; i < threads; ++i) {
            p.callFunction("wait_started");
            p.callFunction("release");
            l += p.callFunction("get_result");
        }
    } else {
        map p.callFunction("wait_started"), xrange(0, threads);
        map p.callFunction("release"), xrange(0, threads);
        map l += p.callFunction("get_result"), xrange(0, threads);
    }
    printf("%s: %y\n", c.name, sort(l) == sort(c.expected) ? "ok" : l);
}

# the closure of an Expression is kept by its caller only, and released while its thread waits
sub run_closure_value(ExecMode mode) {
    Program p = get_program(mode);
    on_exit delete p;
    {
        Expression e(p, "same(sub () { int i = 90; background report(gate(i), \"value\", i); })", "expression");
        code c = e.eval();
        delete e;
        c();
    }
    p.callFunction("wait_started");
    p.callFunction("release");
    printf("closure value: %s\n", p.callFunction("get_result"));
}

# the Program is deleted while the thread, whose code has been released, waits
sub run_program_deleted(ExecMode mode) {
    Program p = get_program(mode);
    run_expression(p, Cases[0].code);
    p.callFunction("wait_started");
    # the Program cannot be called any more once its deletion has started
    Queue hold = p.getGlobalVariable("hold");
    Counter done(1);
    background sub () {
        on_exit done.dec();
        # waits for the thread
        delete p;
    }();
    hold.push(1);
    printf("program deleted: %d\n", done.waitForZero(Limit));
}

# an exception of the thread's expression
sub run_exception(ExecMode mode) {
    Program p = get_program(mode);
    on_exit delete p;
    run_expression(p, "call(sub () { background report(fail(100), \"no\", 1); })");
    p.callFunction("wait_started");
    p.callFunction("release");
    # the deletion waits for the thread, which reports its exception
}

ExecMode mode = Modes{ARGV[0]};
int live = live_programs();
map run_case(mode, $1), Cases;
run_closure_value(mode);
run_program_deleted(mode);
if (ARGV[1] == "exception") {
    run_exception(mode);
}
# the threads have released the code, and with it their Programs
printf("Programs left: %d\n", live_programs() - live);
printf("DONE\n");
