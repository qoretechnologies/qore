#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# counts the calls that bind their arguments to the parameter slots of the callee (direct parameters, qore#8300) with
# the debug builtin dbg_ir_direct_param_calls(): run in the IR interpreter, each case prints whether its calls took
# direct parameters; a release build, which has no debug builtins, prints "skipped"

%modern

class C {
    public {
        int k = 1;
    }
    int m(int a) {
        int b = a + k;
        return b;
    }
    static int s(int a) {
        int b = a * 2;
        return b;
    }
}

# direct parameters: typed parameters given values of their types, an auto parameter
int sub plain(int a, string s) {
    int b = a + s.size();
    return b;
}

auto sub untyped(auto a) {
    auto b = a;
    return b;
}

# not direct: argv users, a reference parameter, a default argument, a parameter captured by a closure, a reference to
# a parameter
auto sub argv_user(int a) {
    return sprintf("%d %y", a, argv);
}

auto sub implicit_user(int a) {
    return sprintf("%d %y", a, $1);
}

int sub ref_param(reference<int> r) {
    int b = r + 1;
    return b;
}

int sub default_arg(int a, int b = 2) {
    int c = a + b;
    return c;
}

int sub captured(int a) {
    # the closure is not called: its calls are not the case's
    code c = int sub () { return a; };
    return a + 1;
}

sub bump(reference<int> r) {
    ++r;
}

int sub ref_to_param(int a) {
    bump(\a);
    return a;
}

# not direct for a call whose argument needs a conversion (a float parameter given an int) or a check of its type
float sub to_float(float f) {
    float r = f;
    return r;
}

const N = 50;

#! the direct parameter calls made so far (debug builds), -1 in a release build
/** it reads argv, so that its own calls do not take direct parameters
*/
int sub count() {
    if (argv) {
        throw "UNEXPECTED-ARGS";
    }
%ifdef QoreDebug
    return dbg_ir_direct_param_calls();
%else
    return -1;
%endif
}

#! prints whether the N calls of a case took direct parameters: "all", "none" or the count
/** \a n is the number of direct parameter calls made by the case's function; the call of that function, which has no
    parameter, can take direct parameters too, so one call more than the case's calls, or one call when none of them
    took them, can be counted
*/
sub report(string name, int n) {
    if (n < 0) {
        printf("%s: skipped\n", name);
        return;
    }
    printf("%s: %s\n", name, n >= N ? "all" : (n <= 1 ? "none" : sprintf("%d of %d", n, N)));
}

# each case makes its N calls in a function of its own (calls in a closure are another path)
sub case_plain() {
    for (int i = 0; i < N; ++i) {
        plain(i, "ab");
    }
}

sub case_untyped() {
    for (int i = 0; i < N; ++i) {
        untyped(i);
    }
}

sub case_method(C o) {
    for (int i = 0; i < N; ++i) {
        o.m(i);
    }
}

sub case_static_method() {
    for (int i = 0; i < N; ++i) {
        C::s(i);
    }
}

sub case_argv_user() {
    for (int i = 0; i < N; ++i) {
        argv_user(i);
    }
}

sub case_implicit_user() {
    for (int i = 0; i < N; ++i) {
        implicit_user(i);
    }
}

sub case_ref_param() {
    int v = 1;
    for (int i = 0; i < N; ++i) {
        ref_param(\v);
    }
}

sub case_default_arg() {
    for (int i = 0; i < N; ++i) {
        default_arg(i);
    }
}

sub case_captured() {
    for (int i = 0; i < N; ++i) {
        captured(i);
    }
}

sub case_ref_to_param() {
    for (int i = 0; i < N; ++i) {
        ref_to_param(i);
    }
}

sub case_conversion() {
    auto i3 = 3;
    for (int i = 0; i < N; ++i) {
        to_float(i3);
    }
}

sub run() {
    C o();
    int b = count();
    case_plain();
    report("plain", count() - b);
    b = count();
    case_untyped();
    report("untyped", count() - b);
    b = count();
    case_method(o);
    report("method", count() - b);
    b = count();
    case_static_method();
    report("static method", count() - b);
    b = count();
    case_argv_user();
    report("argv user", count() - b);
    b = count();
    case_implicit_user();
    report("implicit argument user", count() - b);
    b = count();
    case_ref_param();
    report("reference parameter", count() - b);
    b = count();
    case_default_arg();
    report("default argument", count() - b);
    b = count();
    case_captured();
    report("captured parameter", count() - b);
    b = count();
    case_ref_to_param();
    report("reference to a parameter", count() - b);
    b = count();
    case_conversion();
    report("conversion", count() - b);
}

run();
