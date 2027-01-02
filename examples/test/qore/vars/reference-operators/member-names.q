#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# += -= ++ -- and == on a class member that is declared reference<int> and read by its bare name in the class, when the
# lvalue that the reference names has got a value of another type since the reference was made: the operators convert
# the value and do integer arithmetic.  The row "... twin" has -= ++ and -- with the type reference<auto>, where the
# value decides.  Then the same with the other ways to name such a reference: an inherited member, a member in a closure,
# a static member and a global variable.  A member read through self is the reference itself for == and "/".
# See ../reference-operators.qtest

%modern

our auto GlobalValue = 3;

# made while the variable holds an int
our reference<int> GlobalReference = \GlobalValue;

string sub show(auto v) {
    return sprintf("%s:%.2f ", v.type(), v.toFloat());
}

# each statement starts with the value 3.5 behind the reference
class IntMember {
    public {
        reference<int> r;
    }

    constructor(reference<int> x) {
        r = \x;
    }

    string change() {
        GlobalValue = 3.5;
        string rv = show(r -= 1);
        GlobalValue = 3.5;
        rv += show(r++);
        rv += show(GlobalValue);
        GlobalValue = 3.5;
        rv += show(--r);
        return rv + show(GlobalValue);
    }
}

class AutoMember {
    public {
        reference<auto> r;
    }

    constructor(reference<auto> x) {
        r = \x;
    }

    string change() {
        GlobalValue = 3.5;
        string rv = show(r -= 1);
        GlobalValue = 3.5;
        rv += show(r++);
        rv += show(GlobalValue);
        GlobalValue = 3.5;
        rv += show(--r);
        return rv + show(GlobalValue);
    }
}

string sub int_change() {
    GlobalValue = 3;
    IntMember m(\GlobalValue);
    return m.change();
}

string sub int_change_twin() {
    GlobalValue = 3;
    AutoMember m(\GlobalValue);
    return m.change();
}

# an int behind a reference<float>
class FloatMember {
    public {
        reference<float> r;
    }

    constructor(reference<float> x) {
        r = \x;
    }

    string compute() {
        GlobalValue = 3;
        return show(r / 2) + show(r == 3) + show(r == 3.0) + show(r < 3.5);
    }

    string change() {
        GlobalValue = 3;
        return show(r += 1) + show(GlobalValue);
    }
}

string sub float_compute() {
    GlobalValue = 3.0;
    FloatMember m(\GlobalValue);
    return m.compute();
}

string sub float_change() {
    GlobalValue = 3.0;
    FloatMember m(\GlobalValue);
    return m.change();
}

# the same on a reference in a local variable
string sub float_local(reference<float> r) {
    GlobalValue = 3;
    return show(r += 1) + show(GlobalValue);
}

string sub float_change_local() {
    GlobalValue = 3.0;
    return float_local(\GlobalValue);
}

# an int behind a reference<bool>
class BoolMember {
    public {
        reference<bool> r;
    }

    constructor(reference<bool> x) {
        r = \x;
    }

    string compute() {
        GlobalValue = 3;
        return show(r == True) + show(True != r) + show(r == False);
    }
}

string sub bool_compute() {
    GlobalValue = True;
    BoolMember m(\GlobalValue);
    return m.compute();
}

# the member of a parent class by its bare name
class InheritedMember inherits IntMember {
    constructor(reference<int> x) : IntMember(\x) {
    }

    string inherited() {
        GlobalValue = 3.5;
        return show(r == 3) + show(r += 1);
    }
}

string sub inherited_member() {
    GlobalValue = 3;
    InheritedMember m(\GlobalValue);
    return m.inherited();
}

# the member by its bare name in a closure, and through self
class OtherPlaces {
    public {
        reference<int> r;
    }

    constructor(reference<int> x) {
        r = \x;
    }

    string closure() {
        GlobalValue = 3.5;
        code f = string sub () {
            return show(r == 3) + show(r += 1);
        };
        return f();
    }

    # == and "/" take the reference itself, += changes the lvalue that it names
    string throughSelf() {
        GlobalValue = 3.5;
        string rv = show(self.r == 3) + show(self.r / 2);
        return rv + show(self.r += 1);
    }
}

string sub closure_member() {
    GlobalValue = 3;
    OtherPlaces m(\GlobalValue);
    return m.closure();
}

string sub self_member() {
    GlobalValue = 3;
    OtherPlaces m(\GlobalValue);
    return m.throughSelf();
}

# a static member by its bare name and with the name of its class; it is assigned once, as a reference that is assigned
# again to the lvalue that it names is refused
class StaticMember {
    public {
        static reference<int> s;
    }

    static set(reference<int> x) {
        s = \x;
    }

    static string bareName() {
        GlobalValue = 3.5;
        return show(s == 3) + show(s += 1);
    }
}

string sub static_member() {
    return StaticMember::bareName();
}

string sub static_member_scoped() {
    GlobalValue = 3.5;
    return show(StaticMember::s == 3) + show(StaticMember::s += 1);
}

string sub global_reference() {
    GlobalValue = 3.5;
    string rv = show(GlobalReference == 3) + show(GlobalReference / 2);
    return rv + show(GlobalReference += 1);
}

# runs a row three times: with QORE_IR_THRESHOLD=1 and QORE_JIT_THRESHOLD=1, its later calls run as native code in the
# jit mode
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

row("int, changes", \int_change());
row("int, changes, twin", \int_change_twin());
row("float, / and comparisons", \float_compute());
row("float, r += 1", \float_change());
row("float, r += 1, local", \float_change_local());
row("bool", \bool_compute());
row("inherited", \inherited_member());
row("closure", \closure_member());
row("self.r", \self_member());
GlobalValue = 3;
StaticMember::set(\GlobalValue);
row("static, bare name", \static_member());
row("static, with the class", \static_member_scoped());
row("global reference", \global_reference());
