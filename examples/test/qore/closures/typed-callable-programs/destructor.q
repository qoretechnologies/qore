#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# an overloaded function given for a typed callable type in a destructor of an object that a global variable holds

%modern
%no-child-restrictions

const Src = "
class C { public { int i = 1; } }
int sub overloaded(C c) { return c.i; }
int sub overloaded(int i) { return i; }
string sub take(code<int(int)> c) { return sprintf(\"accepted %d\", c(3)); }
class Holder {
    destructor() {
        auto r = \\overloaded();
        printf(\"destructor: %s\\n\", take(r));
    }
}
our Holder holder;
sub init() { holder = new Holder(); }
";

sub destroy() {
    Program p(PO_NEW_STYLE);
    p.parse(Src, "source");
    p.callFunction("init");
    printf("before\n");
    delete p;
    printf("after\n");
}

destroy();
