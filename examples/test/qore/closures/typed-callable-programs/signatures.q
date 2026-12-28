#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# callables of another Program and typed callable types, with the types of the signatures known to both Programs

%modern
%no-child-restrictions

# returns whether a variable of each type takes the callable
bool sub takes_none(auto c) {
    try {
        code<nothing()> v = c;
        return exists v;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}
bool sub takes_int(auto c) {
    try {
        code<int(int)> v = c;
        return exists v;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}
bool sub takes_string(auto c) {
    try {
        code<string(string)> v = c;
        return exists v;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}
bool sub takes_code(auto c) {
    try {
        code v = c;
        return exists v;
    } catch (hash<ExceptionInfo> ex) {
        return False;
    }
}

Program sub get_program(string src) {
    Program p(PO_NEW_STYLE);
    p.parse(src, "source");
    return p;
}

const Src = "
class C { public { int i = 1; } }
int sub int_func(int i) { return i; }
T sub generic<T>(T v, *C c) { return v; }
int sub overloaded(C c) { return c.i; }
int sub overloaded(int i) { return i; }
auto sub get_closure() { return int sub (int i) { return i; }; }
auto sub get_function() { return \\int_func(); }
auto sub get_generic() { return \\generic(); }
auto sub get_overloaded() { return \\overloaded(); }
auto sub get_builtin() { return Mutex sub () { return new Mutex(); }; }
";

# returns a callable whose Program has gone out of scope
auto sub get_from_scope(string getter) {
    Program p = get_program(Src);
    return p.callFunction(getter);
}

# returns the error code of a call
string sub call_error(auto c) {
    try {
        c();
        return "none";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a signature without a declaration of the Program
sub plain() {
    Program p = get_program(Src);
    auto c = p.callFunction("get_closure");
    auto f = p.callFunction("get_function");
    auto b = p.callFunction("get_builtin");
    delete p;
    printf("closure: %y %y %y\n", takes_int(c), takes_string(c), takes_code(c));
    printf("function: %y %y %y\n", takes_int(f), takes_string(f), takes_code(f));
    printf("builtin class: %y %y %y\n", takes_none(b), takes_int(b), takes_code(b));
}

# a generic and an overloaded function of a Program that exists
sub functions() {
    Program p = get_program(Src);
    auto g = p.callFunction("get_generic");
    auto o = p.callFunction("get_overloaded");
    # the second time, the type of each signature is known
    for (int i = 0; i < 2; ++i) {
        printf("generic %d: %y %y\n", i, takes_int(g), takes_string(g));
        printf("overloaded %d: %y %y\n", i, takes_int(o), takes_string(o));
    }
}

# the same signature once the Program has gone out of scope
sub scope() {
    auto c = get_from_scope("get_closure");
    printf("scope: %y %y %y %s\n", takes_int(c), takes_string(c), takes_code(c), call_error(c));
}

plain();
functions();
scope();
