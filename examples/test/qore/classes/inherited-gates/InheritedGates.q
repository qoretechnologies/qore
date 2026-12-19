#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! the user-defined gates of a class are inherited by its subclasses (qore#9375); see inherited-gates.qtest
%modern

#! a class with a public member list and the three gates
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

    #! reads an undeclared member through self in the class that declares the gate
    auto readSelf() {
        return self.undeclared_a;
    }
}

#! inherits all three gates
class B inherits A {
    #! reads an undeclared member through self in the subclass: checked at parse time against the inherited gate
    auto readSelfInSubclass() {
        return self.undeclared_b;
    }

    #! calls a method that the class does not have through self: the inherited methodGate()
    auto callSelfInSubclass() {
        return self.noSuchMethod(3);
    }
}

#! inherits them through B
class Deep inherits B {
}

#! declares its own memberGate() and inherits the other gates
class Over inherits A {
    auto memberGate(string k) {
        return "Over::memberGate:" + k;
    }
}

#! inherits the memberGate() of Over, which overrides that of A
class OverChild inherits Over {
}

class G1 {
    public {
    }

    auto memberGate(string k) {
        return "G1::memberGate:" + k;
    }
}

class G2 {
    public {
    }

    auto memberGate(string k) {
        return "G2::memberGate:" + k;
    }

    auto methodGate(string m, ...) {
        return "G2::methodGate:" + m;
    }
}

class NoGate {
    public {
    }
}

#! the first parent class in declaration order gives the gate
class M12 inherits G1, G2 {
}

class M21 inherits G2, G1 {
}

#! a parent class that has no gate is skipped
class MN inherits NoGate, G1 {
}

#! a private gate is inherited
class PrivGate {
    public {
    }

    private auto memberGate(string k) {
        return "PrivGate::memberGate:" + k;
    }
}

class PrivSub inherits PrivGate {
    #! the private gate is called for a read in the class hierarchy
    auto readSelf() {
        return self.x;
    }
}

#! a private:internal gate is used by its own class only
class InternalGate {
    public {
    }

    private:internal auto memberGate(string k) {
        return "InternalGate::memberGate:" + k;
    }

    private:internal auto methodGate(string m, ...) {
        return "InternalGate::methodGate:" + m;
    }

    auto readSelf() {
        return self.x;
    }
}

class InternalSub inherits InternalGate {
}

#! a private:internal gate that hides the gate of a parent class in its own class only: subclasses find the gate of
#! the parent class, as they would find any other method of the name
class InternalOverGate inherits G1 {
    private:internal auto memberGate(string k) {
        return "InternalOverGate::memberGate:" + k;
    }
}

class InternalOverSub inherits InternalOverGate {
}

#! a class inherited with private:internal gives its gates to the class that inherits it, not to its subclasses
class EdgeB inherits private:internal G1 {
}

class EdgeC inherits EdgeB {
}

#! a final gate is inherited
class FinalGate {
    public {
    }

    final auto memberGate(string k) {
        return "FinalGate::memberGate:" + k;
    }
}

class FinalSub inherits FinalGate {
}

#! reads a member by its name at run time, as library code does
auto sub get(object o, string k) {
    return o{k};
}

#! prints the result of a read or the exception that it raises
sub show(string label, code c) {
    try {
        printf("%s: %y\n", label, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", label, ex.err, ex.desc);
    }
}

#! prints the parse error of the code, if any
sub show_parse(string label, string code) {
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS);
    try {
        p.parse(code, label);
        printf("%s: parsed\n", label);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s: %s\n", label, ex.err, ex.desc);
    }
}

# the issue (qore#9375): reads at run time
show("A dynamic", auto sub () { return get(new A(), "x"); });
show("B dynamic", auto sub () { return get(new B(), "x"); });
show("Deep dynamic", auto sub () { return get(new Deep(), "x"); });

# reads with a literal member name, checked at parse time
show("A literal", auto sub () { return (new A()).x; });
show("B literal", auto sub () { return (new B()).x; });
B b();
show("B typed literal", auto sub () { return b.x; });
show("Deep literal", auto sub () { return (new Deep()).x; });

# reads through self
show("A self", auto sub () { return (new A()).readSelf(); });
show("B self", auto sub () { return b.readSelfInSubclass(); });

# declared members are not read through the gate
show("B declared", auto sub () { return b.y; });

# methodGate()
show("B methodGate", auto sub () { return b.foo(1, "two"); });
show("B methodGate dynamic", auto sub () { return call_object_method(b, "bar", 2); });
show("B methodGate self", auto sub () { return b.callSelfInSubclass(); });
show("Deep methodGate", auto sub () { return (new Deep()).baz(); });

# memberNotification() is called for a write from outside the class
printf("B write\n");
b.y = 2;
Deep deep();
printf("Deep write\n");
deep.y = 3;

# an override in the subclass, and the subclass of the class that overrides
show("Over", auto sub () { return get(new Over(), "x"); });
show("Over methodGate", auto sub () { return (new Over()).m(); });
show("OverChild", auto sub () { return get(new OverChild(), "x"); });
printf("Over write\n");
Over over();
over.y = 4;

# multiple inheritance
show("M12", auto sub () { return get(new M12(), "x"); });
show("M12 methodGate", auto sub () { return call_object_method(new M12(), "m"); });
show("M21", auto sub () { return get(new M21(), "x"); });
show("MN", auto sub () { return get(new MN(), "x"); });

# access
show("PrivGate", auto sub () { return get(new PrivGate(), "x"); });
show("PrivSub", auto sub () { return get(new PrivSub(), "x"); });
show("PrivSub self", auto sub () { return (new PrivSub()).readSelf(); });
show("InternalGate", auto sub () { return get(new InternalGate(), "x"); });
show("InternalGate methodGate", auto sub () { return call_object_method(new InternalGate(), "m"); });
show("InternalGate self", auto sub () { return (new InternalGate()).readSelf(); });
show("InternalSub", auto sub () { return get(new InternalSub(), "x"); });
show("InternalSub self", auto sub () { return (new InternalSub()).readSelf(); });
show("InternalSub methodGate", auto sub () { return call_object_method(new InternalSub(), "m"); });
show("InternalOverGate", auto sub () { return get(new InternalOverGate(), "x"); });
show("InternalOverSub", auto sub () { return get(new InternalOverSub(), "x"); });
show("EdgeB", auto sub () { return get(new EdgeB(), "x"); });
show("EdgeC", auto sub () { return get(new EdgeC(), "x"); });
show("FinalSub", auto sub () { return get(new FinalSub(), "x"); });

# parse-time checks
show_parse("literal read in a subclass", "class P { public { int y; } auto memberGate(string k) { return k; } }\n"
    "class C inherits P {}\nauto sub f() { return (new C()).x; }\n");
show_parse("self read in a subclass", "class P { public { int y; } auto memberGate(string k) { return k; } }\n"
    "class C inherits P { auto f() { return self.x; } }\n");
show_parse("literal read through private:internal gate", "class P { public { int y; } "
    "private:internal auto memberGate(string k) { return k; } }\n"
    "class C inherits P {}\nauto sub f() { return (new C()).x; }\n");
show_parse("final gate replaced", "class P { final auto memberGate(string k) { return k; } }\n"
    "class C inherits P { auto memberGate(string k) { return k; } }\n");
show_parse("final methodGate replaced", "class P { final auto methodGate(string m) { return m; } }\n"
    "class Q inherits P {}\nclass C inherits Q { auto methodGate(string m) { return m; } }\n");
show_parse("private:internal final gate replaced", "class P { private:internal final auto memberGate(string k) "
    "{ return k; } }\nclass C inherits P { auto memberGate(string k) { return k; } }\n");
show_parse("final gate", "class P { final auto memberGate(string k) { return k; } }\nclass C inherits P {}\n");
show_parse("@override gate", "class P { auto memberGate(string k) { return k; } }\n"
    "class C inherits P { @override auto memberGate(string k) { return k; } }\n");
