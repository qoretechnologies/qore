#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a call with an element of a variable of an auto type, after the element got another type than the parser saw last, of
# a method with one variant of its own and an inherited one, and of a function with two variants.  The parser finds the
# variant that takes an integer, which refuses the later value, so the call runs the other one.  Each row stands beside
# its twin with a type that the parser does not narrow.  See ../declared-auto-types.qtest

%modern

class Base {
    string take(*int v) {
        return sprintf("inherited %s:%y ", v.type(), v);
    }
}

class Derived inherits Base {
    string take(string v) {
        return sprintf("own %s:%y ", v.type(), v);
    }
}

string sub take(*int v) {
    return sprintf("first %s:%y ", v.type(), v);
}

string sub take(string v) {
    return sprintf("second %s:%y ", v.type(), v);
}

string sub loop_list() {
    Derived o();
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += o.take(l[0]);
        l = ("a", "b");
    }
    return rv;
}

string sub loop_list_twin() {
    Derived o();
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += o.take(l[0]);
        l = ("a", "b");
    }
    return rv;
}

# the same call where an exception goes to a handler of the function
string sub loop_list_try() {
    Derived o();
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += o.take(l[0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = ("a", "b");
    }
    return rv;
}

string sub loop_list_try_twin() {
    Derived o();
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += o.take(l[0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = ("a", "b");
    }
    return rv;
}

# the same call of a function with two variants
string sub loop_function() {
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += take(l[0]);
        l = ("a", "b");
    }
    return rv;
}

string sub loop_function_twin() {
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += take(l[0]);
        l = ("a", "b");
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

row("variant refuses", \loop_list());
row("variant refuses, twin", \loop_list_twin());
row("variant refuses, try", \loop_list_try());
row("variant refuses, try, twin", \loop_list_try_twin());
row("function, variant refuses", \loop_function());
row("function, variant refuses, twin", \loop_function_twin());
