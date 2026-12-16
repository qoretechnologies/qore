#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! %broken-gate-inheritance keeps user-defined gates uninherited (qore#9375); see inherited-gates.qtest
%new-style
%require-types
%strict-args
%broken-gate-inheritance

class A {
    public {
        int y = 1;
    }

    auto memberGate(string k) {
        return "A::memberGate:" + k;
    }

    auto methodGate(string m, ...) {
        return sprintf("A::methodGate:%s:%y", m, argv);
    }

    memberNotification(string k) {
        printf("A::memberNotification: %s.%s\n", get_class_name(self), k);
    }
}

#! inherits no gate
class B inherits A {
}

#! declares its own memberGate()
class Own inherits A {
    auto memberGate(string k) {
        return "Own::memberGate:" + k;
    }
}

#! another class with a gate, whose subclass inherits none either
class G1 {
    public {
    }

    auto memberGate(string k) {
        return "G1::memberGate:" + k;
    }
}

class M inherits G1 {
}

auto sub get(object o, string k) {
    return o{k};
}

sub show(string label, code c) {
    try {
        printf("%s: %y\n", label, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", label, ex.err, ex.desc);
    }
}

sub show_parse(string label, string code) {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    try {
        p.parse("%broken-gate-inheritance\n" + code, label);
        printf("%s: parsed\n", label);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", label, ex.err, ex.desc);
    }
}

show("A dynamic", auto sub () { return get(new A(), "x"); });
show("B dynamic", auto sub () { return get(new B(), "x"); });
show("Own dynamic", auto sub () { return get(new Own(), "x"); });
show("M dynamic", auto sub () { return get(new M(), "x"); });
show("A methodGate", auto sub () { return call_object_method(new A(), "foo", 1); });
show("B methodGate", auto sub () { return call_object_method(new B(), "foo", 1); });
printf("A write\n");
A a();
a.y = 2;
printf("B write\n");
B b();
b.y = 2;
printf("B written: %y\n", b.y);

show_parse("literal read in a subclass", "class P { public { int y; } auto memberGate(string k) { return k; } }\n"
    "class C inherits P {}\nauto sub f() { return (new C()).x; }\n");
show_parse("self read in a subclass", "class P { public { int y; } auto memberGate(string k) { return k; } }\n"
    "class C inherits P { auto f() { return self.x; } }\n");
show_parse("final gate", "class P { final auto memberGate(string k) { return k; } }\n");
show_parse("@override gate", "class P { auto memberGate(string k) { return k; } }\n"
    "class C inherits P { @override auto memberGate(string k) { return k; } }\n");
