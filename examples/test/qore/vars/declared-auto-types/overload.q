#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a function with several variants that is called with an element of a variable of an auto type, after the element got
# another type than the parser saw last (qore#9916): the call runs the variant that takes the value.  Each row stands
# beside its twin with a type that the parser does not narrow.  See ../declared-auto-types.qtest

%modern

string sub variant(int i) {
    return "int ";
}

string sub variant(string s) {
    return "string ";
}

string sub loop_list() {
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += variant(l[0]);
        l = ("a", "b");
    }
    return rv;
}

string sub loop_list_twin() {
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += variant(l[0]);
        l = ("a", "b");
    }
    return rv;
}

string sub closure_hash() {
    hash<auto> h = {};
    code change = sub () { h = {"a": "x"}; };
    h = {"a": 1};
    string rv = variant(h.a);
    change();
    return rv + variant(h.a);
}

string sub closure_hash_twin() {
    hash<auto!> h = {};
    code change = sub () { h = {"a": "x"}; };
    h = {"a": 1};
    string rv = variant(h.a);
    change();
    return rv + variant(h.a);
}

# runs a row three times, so that its later calls run as native code in the jit mode
sub row(string label, code c) {
    string first = c();
    for (int i = 1; i < 3; ++i) {
        string again = c();
        if (again != first) {
            printf("%s: CALL %d DIFFERS: %s\n", label, i + 1, trim(again));
        }
    }
    printf("%s: %s\n", label, trim(first));
}

row("loop, list", \loop_list());
row("loop, list, twin", \loop_list_twin());
row("closure, hash", \closure_hash());
row("closure, hash, twin", \closure_hash_twin());
