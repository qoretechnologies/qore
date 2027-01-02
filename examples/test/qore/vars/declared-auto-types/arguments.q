#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a list and a hash of an auto type that are given to a parameter with an element type, after a loop gave the variable
# a value with another element type than the parser saw last (qore#9916): the call refuses the value.  No closure
# captures the variable and no reference names it, as the parser then keeps its declared type (qore#10450).  Each row
# stands beside its twin, a variable declared as auto whose values have a type that the parser does not know.  See
# ../declared-auto-types.qtest

%modern

string sub int_list(list<int> v) {
    return v[0].type();
}

string sub int_hash(hash<string, int> v) {
    return v.a.type();
}

# a value of a type that the parser does not know
auto sub any(auto v) {
    return v;
}

string sub loop_list() {
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += int_list(l) + " ";
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = ("a", "b");
    }
    return rv;
}

string sub loop_list_twin() {
    auto l = any((1, 2));
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += int_list(l) + " ";
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = any(("a", "b"));
    }
    return rv;
}

string sub loop_hash() {
    hash<auto> h = {"a": 1};
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += int_hash(h) + " ";
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        h = {"a": "x"};
    }
    return rv;
}

string sub loop_hash_twin() {
    auto h = any({"a": 1});
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += int_hash(h) + " ";
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        h = any({"a": "x"});
    }
    return rv;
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
row("loop, hash", \loop_hash());
row("loop, hash, twin", \loop_hash_twin());
