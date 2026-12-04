# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The code that teardown-statics-at-exit.qtest parses and runs in a new Program twice: in the main script, so that the
# function-local statics of the code that it needs are first used after the module "staticpgmcode" was loaded, and in
# the destructor of an object of the static Program of that module, which runs while the static objects of the process
# are destroyed (qore#8424).  Each line uses a part of the library whose statics are tested: IR lowering and its
# validation, the verification of the instructions that make lists and hashes, closure calls and the name of their
# frames, the arguments of an overridable method bound by name (interned), arithmetic types and type matching.

%new-style
%require-types
%strict-args

class LateBase {
    int m(int a, int b = 2) {
        return a + b;
    }
}

class LateChild inherits LateBase {
    int m(int a, int b = 3) {
        return a * b;
    }
}

int sub late_run() {
    list<int> l = (1, 2, 3);
    hash<string, int> h = {"a": 1, "b": 2};
    # a closure call (its frame's name), and the containers it captures
    code c = int sub (int x) { return x + l.size() + h.size(); };
    int total = c(1);
    # an exception raised in a closure: the call stack names its frame
    code thrower = sub () { throw "LATE-ERROR", "late"; };
    try {
        thrower();
    } catch (hash<ExceptionInfo> ex) {
        total += ex.callstack.size() > 0 ? 1 : 0;
    }
    # an overridable method called with arguments bound by name (the names are interned)
    LateBase o = new LateChild();
    total += o.m(a: 2, b: 5);
    # arithmetic of values whose types are known only at run time
    auto v = l[0];
    float f = 1.5;
    total += (v + f).toInt();
    total += foldl $1 + $2, l;
    return total;
}
