#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

# a script of type-retirement-last-release.qtest: runs one of its rows, which releases the values of the declarations
# of a deleted Program in a second thread and in this one, and prints what was counted

#! the point of dbg_type_retirement_hold_arm() in the release of a reference that can be the last one
const ReleaseLast = 10;

#! the timeout of a wait in milliseconds; reached only if the test fails
const WaitMs = 120000;

# a Program that is created here has copies of these declarations of its own; in a qcc executable, they are made from
# compiled declarations
public hashdecl CopiedBase { int b = 1; }
public hashdecl CopiedSub inherits CopiedBase { int s = 2; }

#! the source of each Program; first() and second() return the values that are released
const Sources = {
    "class": "%modern
class Base { public { int b = 1; } }
class Sub inherits Base { public { *Base other; } }
auto sub first() { return new Base(); }
auto sub second() { return new Sub(); }
",
    "hashdecl": "%modern
hashdecl Base { int b = 1; }
hashdecl Sub inherits Base { *hash<Base> other; }
auto sub first() { return <Base>{}; }
auto sub second() { return <Sub>{}; }
",
    "copied hashdecl": "%modern
auto sub first() { return <CopiedBase>{}; }
auto sub second() { return <CopiedSub>{}; }
",
    "enum": "%modern
enum Level { One = 1, Two = 2 }
auto sub first() { return Level::One; }
auto sub second() { return NOTHING; }
",
};

#! frees the declarations that are not used anymore
/** a declaration that keeps others is freed before them, a type by the scan after the one that finds it
*/
nothing sub free_declarations() {
    for (int i = 0; i < 6; ++i) {
        call_function("dbg_type_retirement_free");
    }
}

#! puts each of the two values into a queue of its own; their Program is deleted
/** no list or hash holds a value: it would make a type of the values' declarations
*/
nothing sub make_values(string source, Queue first, Queue second) {
    Program p(PO_NEW_STYLE);
    p.parse(source, "last-release");
    first.push(p.callFunction("first"));
    second.push(p.callFunction("second"));
    call_function("dbg_wait_bg_compile_idle");
    delete p;
}

#! releases the only value of the queue when it is told to
nothing sub release_value(Counter go, Queue values) {
    go.waitForZero(WaitMs);
    values.get(WaitMs);
}

#! ends the process: what was found makes the state of the declarations unknown
nothing sub stop(int rc, string text) {
    printf("%s\n", text);
    flush();
    exit(rc);
}

#! runs a row
/** @param kind the kind of the declarations
    @param hold True: the second thread is held in its release while this one releases the other value; False: the two
    threads release one after the other
*/
nothing sub run_row(string kind, bool hold) {
    free_declarations();
    int live = call_function("dbg_live_type_declarations");
    call_function("dbg_type_retirement_decided_twice");

    Queue first();
    Queue second();
    make_values(Sources{kind}, first, second);
    int made = call_function("dbg_live_type_declarations") - live;

    Counter go(1);
    int tid = background release_value(go, first);
    if (hold) {
        if (!call_function("dbg_type_retirement_hold_arm", ReleaseLast, tid)) {
            stop(8, "the hold is not known");
        }
    }
    go.dec();
    # the declarations left between the two releases
    int between;
    if (hold) {
        if (!call_function("dbg_type_retirement_hold_wait", ReleaseLast, WaitMs)) {
            stop(8, "the second thread was not held");
        }
        second.get(WaitMs);
        between = call_function("dbg_live_type_declarations") - live;
        call_function("dbg_type_retirement_hold_release", ReleaseLast, 0);
        thread_join(tid);
    } else {
        thread_join(tid);
        between = call_function("dbg_live_type_declarations") - live;
        second.get(WaitMs);
    }

    int twice = call_function("dbg_type_retirement_decided_twice");
    if (twice) {
        stop(9, sprintf("%s: declarations decided twice: %d", kind, twice));
    }
    free_declarations();
    printf("%s: declarations: %d, between: %d, decided twice: %d, left: %d\n", kind, made, between, twice,
        call_function("dbg_live_type_declarations") - live);
}

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("a debug build is required\n");
    flush();
    exit(7);
}
run_row(ARGV[0], ARGV[1] == "held");
