#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# callables whose signature names a declaration of their Program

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
class Sink<T> { public { *T v; } }
hashdecl H { int i = 1; }
enum E { A = 1, B = 2 }
C sub made() { return new C(); }
T sub generic<T>(T v, *C c) { return v; }
C sub all_named() { return new C(); }
C sub all_named(int i) { return new C(); }
int sub one_named(C c) { return c.i; }
int sub one_named(int i) { return i; }
auto sub get_class() { return C sub () { return new C(); }; }
auto sub get_hashdecl() { return hash<H> sub () { return new hash<H>(); }; }
auto sub get_enum() { return E sub () { return E::A; }; }
auto sub get_wildcard() { return Sink<? super C> sub () { return new Sink<C>(); }; }
auto sub get_union() { return union<int, code<C()>> sub () { return 1; }; }
auto sub get_function() { return \\made(); }
auto sub get_by_name() { return get_call_reference('made'); }
auto sub get_generic() { return \\generic(); }
auto sub get_all_named() { return \\all_named(); }
auto sub get_one_named() { return \\one_named(); }
sub export_to(Program p) { p.importFunction('made'); }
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

const Getters = ("get_class", "get_hashdecl", "get_enum", "get_wildcard", "get_union", "get_function", "get_by_name");

sub unknown_types() {
    foreach string getter in (Getters) {
        Program p = get_program(Src);
        auto c = p.callFunction(getter);
        delete p;
        printf("%s: %y %y\n", getter, takes_none(c), takes_code(c));
    }
}

sub functions() {
    Program p = get_program(Src);
    auto g = p.callFunction("get_generic");
    auto a = p.callFunction("get_all_named");
    auto o = p.callFunction("get_one_named");
    delete p;
    printf("generic: %y %y\n", takes_int(g), takes_code(g));
    printf("every variant: %y %y\n", takes_none(a), takes_code(a));
    printf("one variant: %y %y\n", takes_int(o), takes_code(o));
}

sub imported() {
    Program p = get_program(Src);
    Program importing(PO_NEW_STYLE);
    p.callFunction("export_to", importing);
    importing.parse("auto sub get_function() { return \\made(); }", "importing");
    auto c = importing.callFunction("get_function");
    delete p;
    printf("imported: %y %y\n", takes_none(c), takes_code(c));
}

sub containers() {
    Program p = get_program(Src);
    auto c = p.callFunction("get_class");
    auto d = p.callFunction("get_class");
    delete p;
    auto l = (c,);
    auto h = {"a": d};
    printf("list: %s\n", l.fullType());
    printf("hash: %s\n", h.fullType());
}

# the type is known before the Program is deleted, and only the callable is left
sub known_type() {
    Program p = get_program(Src);
    auto c = p.callFunction("get_class");
    printf("known: %y\n", takes_none(c));
    delete p;
    printf("known, deleted: %y %y\n", takes_none(c), takes_string(c));
}

# the Program goes out of scope
sub scope() {
    auto c = get_from_scope("get_class");
    printf("scope: %y %y %s\n", takes_none(c), takes_code(c), call_error(c));
}

unknown_types();
functions();
imported();
containers();
known_type();
scope();
