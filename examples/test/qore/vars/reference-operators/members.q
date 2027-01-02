#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# += -= ++ -- on the int member of a hashdecl behind a reference, when the variable that the reference names has got a
# hash with a value of another type since the reference was made: the operators do integer arithmetic.  That hash is a
# hash<string, float> and keeps its type, so the member left in it at the end is a float.  The row stands beside its
# twin, the same code with the type reference<auto>, where the value decides.  "class member": a member of a class that
# is declared reference<int> itself.  See ../reference-operators.qtest

%modern

our auto GlobalValue;

hashdecl IntMember {
    int n;
}

string sub show(auto v) {
    return sprintf("%s:%.1f ", v.type(), v.toFloat());
}

# a member behind the reference
string sub change_member(reference<hash<IntMember>> r) {
    r.n += 1;
    string rv = show(GlobalValue.n);
    GlobalValue = {"n": 3.5};
    rv += show(r.n += 1);
    rv += show(r.n -= 1);
    rv += show(++r.n);
    rv += show(r.n++);
    rv += show(--r.n);
    rv += show(r.n--);
    return rv + show(GlobalValue.n);
}

string sub member() {
    GlobalValue = <IntMember>{"n": 3};
    return change_member(\GlobalValue);
}

# a member behind the reference
string sub change_member_twin(reference<auto> r) {
    r.n += 1;
    string rv = show(GlobalValue.n);
    GlobalValue = {"n": 3.5};
    rv += show(r.n += 1);
    rv += show(r.n -= 1);
    rv += show(++r.n);
    rv += show(r.n++);
    rv += show(--r.n);
    rv += show(r.n--);
    return rv + show(GlobalValue.n);
}

string sub member_twin() {
    GlobalValue = <IntMember>{"n": 3};
    return change_member_twin(\GlobalValue);
}

# a class member of the type reference<int>
class ReferenceMember {
    public {
        reference<int> r;
    }

    constructor(reference<int> x) {
        r = \x;
    }

    string change() {
        GlobalValue = 3.5;
        string rv = show(r == 3) + show(3 != r);
        rv += show(r += 1);
        GlobalValue = 3.5;
        rv += show(++r);
        rv += show(r--);
        return rv + show(GlobalValue);
    }
}

string sub class_member() {
    GlobalValue = 3;
    ReferenceMember m(\GlobalValue);
    return m.change();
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

row("member", \member());
row("member, twin", \member_twin());
row("class member", \class_member());
