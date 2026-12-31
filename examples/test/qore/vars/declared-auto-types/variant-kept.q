#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a call with an element of a variable of an auto type, after the element got another type than the parser saw last, of
# a method with one variant of its own and an inherited one, and of a function with two variants.  The parser finds the
# variant that takes an integer: the inherited one of the method and the first one of the function.  This variant takes
# the later value too, so the call keeps it.  In the rows "by value" the parser does not narrow the type of the
# variable: the variant is found by the value, which gives the other one.  See ../declared-auto-types.qtest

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

string sub loop_list_by_value() {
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

string sub loop_list_try_by_value() {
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

string sub loop_function_by_value() {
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

row("variant kept", \loop_list());
row("by value", \loop_list_by_value());
row("variant kept, try", \loop_list_try());
row("by value, try", \loop_list_try_by_value());
row("function, variant kept", \loop_function());
row("function, by value", \loop_function_by_value());
