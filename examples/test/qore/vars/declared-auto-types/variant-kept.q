#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a call with an element of a variable of an auto type, in a loop where the element gets another type after the call, of
# a method with one variant of its own and an inherited one, and of a function with two variants.  The variant that takes
# an integer accepts the later value too, but the call is not fixed to it: the type of a variable declared "list<auto>"
# is not inferred from an assignment that another one in the loop can follow, so the variant is found by the value, as
# with "list<auto!>", whose type is never inferred.  See ../declared-auto-types.qtest

%modern

class Base {
    string take(*softint v) {
        return sprintf("inherited %s:%y ", v.type(), v);
    }
}

class Derived inherits Base {
    string take(string v) {
        return sprintf("own %s:%y ", v.type(), v);
    }
}

string sub take(*softint v) {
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
        l = ("5", "6");
    }
    return rv;
}

string sub loop_list_not_inferred() {
    Derived o();
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += o.take(l[0]);
        l = ("5", "6");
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
        l = ("5", "6");
    }
    return rv;
}

string sub loop_list_try_not_inferred() {
    Derived o();
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        try {
            rv += o.take(l[0]);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
        l = ("5", "6");
    }
    return rv;
}

# the same call of a function with two variants
string sub loop_function() {
    list<auto> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += take(l[0]);
        l = ("5", "6");
    }
    return rv;
}

string sub loop_function_not_inferred() {
    list<auto!> l = (1, 2);
    string rv = "";
    for (int i = 0; i < 2; ++i) {
        rv += take(l[0]);
        l = ("5", "6");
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

row("list<auto>", \loop_list());
row("list<auto!>", \loop_list_not_inferred());
row("list<auto>, try", \loop_list_try());
row("list<auto!>, try", \loop_list_try_not_inferred());
row("function, list<auto>", \loop_function());
row("function, list<auto!>", \loop_function_not_inferred());
