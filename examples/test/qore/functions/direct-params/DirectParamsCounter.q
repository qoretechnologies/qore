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
    code c = int sub () { return a; };
    return c();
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

#! runs a case and prints whether its N calls took direct parameters: "all", "none" or the count
/** The case's closure, which makes the N calls, is called once; its own call can take direct parameters too, so one
    call more than the case's calls, or one call when none of them took them, can be counted
*/
sub check(string name, code c) {
%ifdef QoreDebug
    int before = dbg_ir_direct_param_calls();
    c();
    int n = dbg_ir_direct_param_calls() - before;
    printf("%s: %s\n", name, n >= N ? "all" : (n <= 1 ? "none" : sprintf("%d of %d", n, N)));
%else
    printf("%s: skipped\n", name);
%endif
}

sub run() {
    C o();
    int v = 1;
    auto i3 = 3;
    check("plain", sub () { for (int i = 0; i < N; ++i) { plain(i, "ab"); } });
    check("untyped", sub () { for (int i = 0; i < N; ++i) { untyped(i); } });
    check("method", sub () { for (int i = 0; i < N; ++i) { o.m(i); } });
    check("static method", sub () { for (int i = 0; i < N; ++i) { C::s(i); } });
    check("argv user", sub () { for (int i = 0; i < N; ++i) { argv_user(i); } });
    check("implicit argument user", sub () { for (int i = 0; i < N; ++i) { implicit_user(i); } });
    check("reference parameter", sub () { for (int i = 0; i < N; ++i) { ref_param(\v); } });
    check("default argument", sub () { for (int i = 0; i < N; ++i) { default_arg(i); } });
    check("captured parameter", sub () { for (int i = 0; i < N; ++i) { captured(i); } });
    check("reference to a parameter", sub () { for (int i = 0; i < N; ++i) { ref_to_param(i); } });
    check("conversion", sub () { for (int i = 0; i < N; ++i) { to_float(i3); } });
}

run();
