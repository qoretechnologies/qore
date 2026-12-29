#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the cases of weak-read-change.qtest (qore#10134)

%modern
%allow-weak-references

our string trace;
our hash<auto> global_weak;
our hash<auto> global_source;

class Tracked {
    private {
        string name;
    }

    constructor(string n) {
        name = n;
    }

    destructor() {
        trace += "~" + name;
    }

    int value() {
        return 1;
    }
}

int sub mark(string s) {
    trace += s;
    return 1;
}

int sub set_a(reference<auto> h, int v) {
    h.a = v;
    return v;
}

string sub res(int n, auto v, auto h) {
    return sprintf("%d %y %y", n, v, h);
}

# a read of a local variable that holds a weak reference: the change is made in place

string sub plain() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = v.a + (h.a = 5);
    return res(n, v, h);
}

string sub list_index() {
    list<auto> h = (1,);
    list<auto> v := h;
    int n = v[0] + (h[0] = 5);
    return res(n, v, h);
}

string sub typed_list() {
    list<int> h = (1,);
    list<int> v := h;
    int n = v[0] + (h[0] = 5);
    return res(n, v, h);
}

string sub nested() {
    hash<auto> h = {"a": {"b": 1}};
    hash<auto> v := h;
    int n = v.a.b + (h.a.b = 5);
    return res(n, v, h);
}

string sub loop_typed() {
    hash<auto> h = {"a": 1};
    list<auto> l();
    l[0] := h;
    string rv;
    foreach hash<auto> v in (l) {
        int n = v.a + (h.a = 5);
        rv = res(n, v, h);
    }
    return rv;
}

string sub loop_untyped() {
    hash<auto> h = {"a": 1};
    list<auto> l();
    l[0] := h;
    string rv;
    foreach auto v in (l) {
        int n = v.a + (h.a = 5);
        rv = res(n, v, h);
    }
    return rv;
}

string sub loop_list() {
    list<auto> h = (1,);
    list<auto> l();
    l[0] := h;
    string rv;
    foreach list<auto> v in (l) {
        int n = v[0] + (h[0] = 5);
        rv = res(n, v, h);
    }
    return rv;
}

string sub loop_size() {
    hash<auto> h = {"a": 1};
    list<auto> l();
    l[0] := h;
    string rv;
    foreach hash<auto> v in (l) {
        int n = v.size() + (h.a = 5);
        rv = res(n, v, h);
    }
    return rv;
}

string sub loop_reference() {
    hash<auto> h = {"a": 1};
    list<auto> l();
    l[0] := h;
    string rv;
    foreach hash<auto> v in (l) {
        int n = v.a + set_a(\h, 5);
        rv = res(n, v, h);
    }
    return rv;
}

string sub reference_call() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = v.a + set_a(\h, 5);
    return res(n, v, h);
}

string sub size_call() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = v.size() + (h.a = 5);
    return res(n, v, h);
}

string sub first_value() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = v.firstValue() + (h.a = 5);
    return res(n, v, h);
}

string sub keys_operator() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = (keys v).size() + (h.a = 5);
    return res(n, v, h);
}

string sub slice() {
    list<auto> h = (1, 2);
    list<auto> v := h;
    int n = v[0..0].size() + (h[0] = 5);
    return res(n, v, h);
}

string sub exists_operator() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = (exists v.a ? 1 : 0) + (h.a = 5);
    return res(n, v, h);
}

string sub logical_and() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    bool b = v.a && (h.a = 5);
    return res(b ? 1 : 0, v, h);
}

string sub in_try() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = 0;
    try {
        n = v.a + (h.a = 5);
    } catch (hash<ExceptionInfo> ex) {
        n = -1;
    }
    return res(n, v, h);
}

string sub two_reads() {
    hash<auto> h = {"a": 1, "b": 2};
    hash<auto> v := h;
    int n = v.a + v.b + (h.a = 5) + v.a;
    return res(n, v, h);
}

string sub weak_captured() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    code c = auto sub () { return v; };
    int n = v.a + (h.a = 5);
    c();
    return res(n, v, h);
}

# a read of a variable of the enclosing code in a closure
string sub in_closure() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    code c = string sub () {
        int n = v.a + (h.a = 5);
        return res(n, v, h);
    };
    return c();
}

string sub keys_in_try() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    int n = 0;
    try {
        n = (keys v).size() + (h.a = 5);
    } catch (hash<ExceptionInfo> ex) {
        n = -1;
    }
    return res(n, v, h);
}

string sub slice_in_try() {
    list<auto> h = (1, 2);
    list<auto> v := h;
    int n = 0;
    try {
        n = v[0..0].size() + (h[0] = 5);
    } catch (hash<ExceptionInfo> ex) {
        n = -1;
    }
    return res(n, v, h);
}

string sub untyped_in_try() {
    auto h = {"a": 1};
    auto v := h;
    string k = "a";
    int n = 0;
    try {
        n = v{k} + (h.a = 5);
    } catch (hash<ExceptionInfo> ex) {
        n = -1;
    }
    return res(n, v, h);
}

string sub untyped_index_in_try() {
    auto h = (1, 2);
    auto v := h;
    int i = 0;
    int n = 0;
    try {
        n = v[i] + (h[0] = 5);
    } catch (hash<ExceptionInfo> ex) {
        n = -1;
    }
    return res(n, v, h);
}

string sub loop_keys() {
    hash<auto> h = {"a": 1};
    list<auto> l();
    l[0] := h;
    string rv;
    foreach auto v in (l) {
        int n = (keys v).size() + (h.a = 5);
        rv = res(n, v, h);
    }
    return rv;
}

string sub source_captured() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    code c = int sub () { h.a = 5; return 5; };
    int n = v.a + c();
    return res(n, v, h);
}

string sub source_global() {
    global_source = {"a": 1};
    hash<auto> v := global_source;
    int n = v.a + (global_source.a = 5);
    return res(n, v, global_source);
}

# the reads that hold the list or the hash to the end of the statement (see the documentation of the operator): the
# weak reference is empty after the change

string sub held_reference() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    reference<auto> r = \v;
    int n = r.a + (h.a = 5);
    return res(n, v, h);
}

string sub held_global() {
    hash<auto> h = {"a": 1};
    global_weak := h;
    int n = global_weak.a + (h.a = 5);
    return res(n, global_weak, h);
}

string sub held_element() {
    hash<auto> h = {"a": 1};
    list<auto> l();
    l[0] := h;
    int n = l[0].a + (h.a = 5);
    return res(n, l[0], h);
}

string sub held_operand() {
    hash<auto> h = {"a": 1};
    hash<auto> v := h;
    hash<auto> s = v + {"b": (h.a = 5)};
    return res(s.a + s.b, v, h);
}

# a variable that is also assigned with := and holds the value itself: the value lives as long as without :=

string sub own_value() {
    trace = "";
    hash<auto!> h = {"o": 1};
    hash<auto!> v := h;
    v = {"o": new Tracked("a")};
    int n = v.o.value() + mark("m") + (v = {}).size() + mark("n");
    return sprintf("%d %s", n, trace);
}

string sub own_value_captured() {
    trace = "";
    hash<auto!> h = {"o": 1};
    hash<auto!> v := h;
    v = {"o": new Tracked("a")};
    code c = int sub () { v = {}; return 1; };
    int n = v.o.value() + c() + mark("m");
    return sprintf("%d %s", n, trace);
}

string sub own_value_replaced() {
    trace = "";
    hash<auto!> h = {"o": 1};
    hash<auto!> v := h;
    v = {"a": 1, "o": new Tracked("a")};
    code c = int sub () { v = {}; return 1; };
    int n = v.a + c() + mark("m");
    return sprintf("%d %s", n, trace);
}

string sub own_value_replaced_in_try() {
    trace = "";
    hash<auto!> h = {"o": 1};
    hash<auto!> v := h;
    v = {"a": 1, "o": new Tracked("a")};
    code c = int sub () { v = {}; return 1; };
    int n;
    try {
        n = v.a + c() + mark("m");
    } catch (hash<ExceptionInfo> ex) {
        n = -1;
    }
    return sprintf("%d %s", n, trace);
}

string sub own_value_reference() {
    trace = "";
    hash<auto!> h = {"o": 1};
    hash<auto!> v := h;
    v = {"o": new Tracked("a")};
    int n = v.o.value() + set_a(\v, 5) + mark("m");
    v = {};
    return sprintf("%d %s", n, trace);
}

sub run(string name, code c) {
    printf("%s: %s\n", name, c());
}

for (int i = 0; i < 3; ++i) {
    run("plain", \plain());
    run("list index", \list_index());
    run("typed list", \typed_list());
    run("nested", \nested());
    run("loop typed", \loop_typed());
    run("loop untyped", \loop_untyped());
    run("loop list", \loop_list());
    run("loop size", \loop_size());
    run("loop reference", \loop_reference());
    run("reference call", \reference_call());
    run("size", \size_call());
    run("first value", \first_value());
    run("keys", \keys_operator());
    run("slice", \slice());
    run("exists", \exists_operator());
    run("and", \logical_and());
    run("try", \in_try());
    run("two reads", \two_reads());
    run("weak captured", \weak_captured());
    run("in closure", \in_closure());
    run("keys in try", \keys_in_try());
    run("slice in try", \slice_in_try());
    run("untyped in try", \untyped_in_try());
    run("untyped index in try", \untyped_index_in_try());
    run("loop keys", \loop_keys());
    run("source captured", \source_captured());
    run("source global", \source_global());
    run("held reference", \held_reference());
    run("held global", \held_global());
    run("held element", \held_element());
    run("held operand", \held_operand());
    run("own value", \own_value());
    run("own value captured", \own_value_captured());
    run("own value replaced", \own_value_replaced());
    run("own value replaced in try", \own_value_replaced_in_try());
    run("own value reference", \own_value_reference());
    # the same in top-level code
    {
        hash<auto> h = {"a": 1};
        hash<auto> v := h;
        int n = v.a + (h.a = 5);
        printf("top level: %s\n", res(n, v, h));
    }
}
