#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

%requires reflection

# a script of type-retirement-last-release.qtest: runs one of its rows, in which a type built on a declaration of a
# deleted Program is left when the last value of the declaration is released, and prints what was counted

#! the point of dbg_type_retirement_hold_arm() in the release of a reference that can be the last one
const ReleaseLast = 10;

#! the timeout of a wait in milliseconds; reached only if the test fails
const WaitMs = 120000;

#! the source of each Program; value() returns the value that is released, empty() an empty list whose type is
#! built on the declaration
const Sources = {
    "class": "%modern
class Base { public { int b = 1; } }
auto sub value() { return new Base(); }
auto sub empty() { list<Base> l = (); return l; }
",
    "hashdecl": "%modern
hashdecl Base { int b = 1; }
auto sub value() { return <Base>{}; }
auto sub empty() { list<hash<Base>> l = (); return l; }
",
    "enum": "%modern
enum Level { One = 1, Two = 2 }
auto sub value() { return Level::One; }
auto sub empty() { list<Level> l = (); return l; }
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

#! puts the value and the empty list into a queue of their own; their Program is deleted
nothing sub make_values(string source, Queue values, Queue lists) {
    Program p(PO_NEW_STYLE);
    p.parse(source, "built-on");
    values.push(p.callFunction("value"));
    lists.push(p.callFunction("empty"));
    call_function("dbg_wait_bg_compile_idle");
    delete p;
}

#! makes a Type object of the type of the value, which references the declaration, and releases it
nothing sub make_type(auto v) {
    Type t = Type::getType(v);
}

#! makes and releases a Type object of the type of the list, which stays in the queue
nothing sub reference_declaration(Queue lists) {
    auto l = lists.get(WaitMs);
    make_type(l);
    lists.push(l);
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
/** @param kind the kind of the declaration
    @param hold True: the second thread is held in its release while this one makes and releases the Type object; False:
    this one does so after the release
*/
nothing sub run_row(string kind, bool hold) {
    free_declarations();
    int live = call_function("dbg_live_type_declarations");
    int retired = call_function("dbg_retired_type_declarations");
    call_function("dbg_type_retirement_decided_twice");

    Queue values();
    Queue lists();
    make_values(Sources{kind}, values, lists);
    int made = call_function("dbg_live_type_declarations") - live;

    Counter go(1);
    int tid = background release_value(go, values);
    if (hold) {
        if (!call_function("dbg_type_retirement_hold_arm", ReleaseLast, tid)) {
            stop(8, "the hold is not known");
        }
    }
    go.dec();
    # the declarations retired when the Type object has been released
    int between;
    if (hold) {
        if (!call_function("dbg_type_retirement_hold_wait", ReleaseLast, WaitMs)) {
            stop(8, "the second thread was not held");
        }
        reference_declaration(lists);
        between = call_function("dbg_retired_type_declarations") - retired;
        call_function("dbg_type_retirement_hold_release", ReleaseLast, 0);
        thread_join(tid);
    } else {
        thread_join(tid);
        reference_declaration(lists);
        between = call_function("dbg_retired_type_declarations") - retired;
    }
    # the declarations retired when both threads have released what they had
    int after = call_function("dbg_retired_type_declarations") - retired;

    int twice = call_function("dbg_type_retirement_decided_twice");
    if (twice) {
        stop(9, sprintf("%s: declarations decided twice: %d", kind, twice));
    }
    # the list is released: nothing uses the type built on the declaration anymore
    lists.get(WaitMs);
    free_declarations();
    printf("%s: declarations: %d, retired: %d, then: %d, decided twice: %d, left: %d\n", kind, made, between, after,
        twice, call_function("dbg_live_type_declarations") - live);
}

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("a debug build is required\n");
    flush();
    exit(7);
}
run_row(ARGV[0], ARGV[1] == "held");
