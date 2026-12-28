#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# += on an untyped local that is also the variable of a foreach statement and that holds a large list or string alone
# changes it in place: no memory can be allocated for a copy while the operation runs (qore#9670); for a debug library;
# run by ../reference-local-plus-equals-read.qtest

%modern

const Elements = 20000;
#! only the storage of a list or string of that size fails
const Bytes = 100000;

sub arm(int n) {
    # debug-builtin-guard: the test skips without library debugging
    call_function("dbg_fail_allocation", n, Bytes);
}

string sub show(auto x) {
    return sprintf("%y", x);
}

#! returns a list whose storage has room for more elements after the first +=
list<auto> sub make() {
    return (map $1, xrange(1, Elements)) + "x";
}

sub auto_list() {
    auto x = make();
    x += 0;
    string result = "in place";
    arm(1);
    try {
        x += 1;
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    arm(0);
    printf("  auto list: %s %d\n", result, x.size());
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

sub any_list() {
    any x = make();
    x += 0;
    string result = "in place";
    arm(1);
    try {
        x += 1;
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    arm(0);
    printf("  any list: %s %d\n", result, x.size());
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

sub any_list_used() {
    any x = make();
    x += 0;
    string result = "in place";
    int n;
    arm(1);
    try {
        n = (x += 1).size();
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    arm(0);
    printf("  any list, value used: %s %d %d\n", result, x.size(), n);
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

sub any_string() {
    any x = strmul("x", 200000);
    x += "y";
    string result = "in place";
    arm(1);
    try {
        x += "z";
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    arm(0);
    printf("  any string: %s %d\n", result, x.size());
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

#! the counterproof: a list that another variable holds, too, is copied, which fails
sub shared_list() {
    any x = make();
    x += 0;
    any other = x;
    string result = "in place";
    arm(1);
    try {
        x += 1;
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    arm(0);
    printf("  shared list: %s %d %d\n", result, x.size(), other.size());
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

# the second and third rounds run the compiled forms of the functions
for (int round = 0; round < 3; ++round) {
    printf("round %d\n", round);
    auto_list();
    any_list();
    any_list_used();
    any_string();
    shared_list();
}
