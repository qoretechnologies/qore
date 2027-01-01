#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# == and != when a buffer is found through a reference<int>, a reference<float> or a reference<bool>, a variable or a
# class member: the elements are compared, as without a declared type, and the result is a buffer.  A row stands beside
# its twin ("... twin"), the same code with the type reference<auto>.  The call of a function that returns a reference
# gives the reference itself, not the buffer that it names, and the result is a bool.  See
# ../reference-operators.qtest

%modern

our auto GlobalValue;

# the type of a result and its elements
string sub show(auto v) {
    if (v.typeCode() == NT_BOOLEAN) {
        return sprintf("bool:%s ", v ? "T" : "F");
    }
    string rv = v.fullType() + ":";
    foreach auto e in (v.toList()) {
        rv += e ? "T" : "F";
    }
    return rv + " ";
}

string sub compare_int(reference<int> r) {
    GlobalValue = new buffer<int64>((1, 2, 3));
    return show(r == 2) + show(2 == r) + show(r != 2) + show(2 != r);
}

string sub variable_int() {
    GlobalValue = 1;
    return compare_int(\GlobalValue);
}

class MemberInt {
    public {
        reference<int> r;
    }

    constructor(reference<int> x) {
        r = \x;
    }

    string compare() {
        GlobalValue = new buffer<int64>((1, 2, 3));
        return show(r == 2) + show(2 != r);
    }
}

string sub member_int() {
    GlobalValue = 1;
    MemberInt m(\GlobalValue);
    return m.compare() + show(m.r == 2) + show(2 != m.r);
}

string sub compare_int_twin(reference<auto> r) {
    GlobalValue = new buffer<int64>((1, 2, 3));
    return show(r == 2) + show(2 == r) + show(r != 2) + show(2 != r);
}

string sub variable_int_twin() {
    GlobalValue = 1;
    return compare_int_twin(\GlobalValue);
}

class MemberIntTwin {
    public {
        reference<auto> r;
    }

    constructor(reference<auto> x) {
        r = \x;
    }

    string compare() {
        GlobalValue = new buffer<int64>((1, 2, 3));
        return show(r == 2) + show(2 != r);
    }
}

string sub member_int_twin() {
    GlobalValue = 1;
    MemberIntTwin m(\GlobalValue);
    return m.compare() + show(m.r == 2) + show(2 != m.r);
}

# returns a reference; the variable holds an int then
reference<int> sub get_reference() {
    return \GlobalValue;
}

# puts a buffer behind the reference and returns the other operand
int sub two() {
    GlobalValue = new buffer<int64>((1, 2, 3));
    return 2;
}

string sub call_int() {
    GlobalValue = 1;
    string rv = show(get_reference() == two());
    GlobalValue = 1;
    return rv + show(get_reference() != two());
}

string sub compare_float(reference<float> r) {
    GlobalValue = new buffer<float64>((1.5, 2.5));
    return show(r == 2.5) + show(2.5 == r) + show(r != 2.5) + show(2.5 != r);
}

string sub variable_float() {
    GlobalValue = 1.5;
    return compare_float(\GlobalValue);
}

class MemberFloat {
    public {
        reference<float> r;
    }

    constructor(reference<float> x) {
        r = \x;
    }

    string compare() {
        GlobalValue = new buffer<float64>((1.5, 2.5));
        return show(r == 2.5) + show(2.5 != r);
    }
}

string sub member_float() {
    GlobalValue = 1.5;
    MemberFloat m(\GlobalValue);
    return m.compare() + show(m.r == 2.5) + show(2.5 != m.r);
}

string sub compare_float_twin(reference<auto> r) {
    GlobalValue = new buffer<float64>((1.5, 2.5));
    return show(r == 2.5) + show(2.5 == r) + show(r != 2.5) + show(2.5 != r);
}

string sub variable_float_twin() {
    GlobalValue = 1.5;
    return compare_float_twin(\GlobalValue);
}

class MemberFloatTwin {
    public {
        reference<auto> r;
    }

    constructor(reference<auto> x) {
        r = \x;
    }

    string compare() {
        GlobalValue = new buffer<float64>((1.5, 2.5));
        return show(r == 2.5) + show(2.5 != r);
    }
}

string sub member_float_twin() {
    GlobalValue = 1.5;
    MemberFloatTwin m(\GlobalValue);
    return m.compare() + show(m.r == 2.5) + show(2.5 != m.r);
}

string sub compare_bool(reference<bool> r) {
    GlobalValue = new buffer<bool>((True, False));
    return show(r == True) + show(True == r) + show(r != True) + show(True != r);
}

string sub variable_bool() {
    GlobalValue = True;
    return compare_bool(\GlobalValue);
}

class MemberBool {
    public {
        reference<bool> r;
    }

    constructor(reference<bool> x) {
        r = \x;
    }

    string compare() {
        GlobalValue = new buffer<bool>((True, False));
        return show(r == True) + show(True != r);
    }
}

string sub member_bool() {
    GlobalValue = True;
    MemberBool m(\GlobalValue);
    return m.compare() + show(m.r == True) + show(True != m.r);
}

string sub compare_bool_twin(reference<auto> r) {
    GlobalValue = new buffer<bool>((True, False));
    return show(r == True) + show(True == r) + show(r != True) + show(True != r);
}

string sub variable_bool_twin() {
    GlobalValue = True;
    return compare_bool_twin(\GlobalValue);
}

class MemberBoolTwin {
    public {
        reference<auto> r;
    }

    constructor(reference<auto> x) {
        r = \x;
    }

    string compare() {
        GlobalValue = new buffer<bool>((True, False));
        return show(r == True) + show(True != r);
    }
}

string sub member_bool_twin() {
    GlobalValue = True;
    MemberBoolTwin m(\GlobalValue);
    return m.compare() + show(m.r == True) + show(True != m.r);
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

row("int: variable", \variable_int());
row("int: class member", \member_int());
row("int: variable, twin", \variable_int_twin());
row("int: class member, twin", \member_int_twin());
row("int: call", \call_int());
row("float: variable", \variable_float());
row("float: class member", \member_float());
row("float: variable, twin", \variable_float_twin());
row("float: class member, twin", \member_float_twin());
row("bool: variable", \variable_bool());
row("bool: class member", \member_bool());
row("bool: variable, twin", \variable_bool_twin());
row("bool: class member, twin", \member_bool_twin());
