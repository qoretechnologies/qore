#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# callables whose signature names a class that an object of the class keeps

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
class K { static C make() { return new C(); } }
C sub get_object() { return new C(); }
auto sub get_closure() { return C sub () { return new C(); }; }
auto sub get_method() { return \\K::make(); }
";

sub kept() {
    Program p = get_program(Src);
    auto obj = p.callFunction("get_object");
    auto known = p.callFunction("get_closure");
    printf("Program exists: %y\n", takes_none(known));
    delete p;
    printf("type known: %y %y\n", takes_none(known), takes_code(known));

    p = get_program(Src);
    obj = p.callFunction("get_object");
    auto c = p.callFunction("get_closure");
    auto m = p.callFunction("get_method");
    delete p;
    printf("type not known: %y %y\n", takes_none(c), takes_code(c));
    printf("static method: %y %y\n", takes_none(m), takes_code(m));
    printf("object: %d\n", obj.i);
}

kept();
