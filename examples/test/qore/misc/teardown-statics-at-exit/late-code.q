# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The code that teardown-statics-at-exit.qtest parses and runs in a new Program twice: in the main script, so that the
# function-local statics of the code that it needs are first used after the module "staticpgmcode" was loaded, and in
# the destructor of an object of the static Program of that module, which runs while the static objects of the process
# are destroyed (qore#8424).  Each line uses a part of the library whose statics are tested: IR lowering and its
# validation, the verification of the instructions that make lists and hashes, closure calls and the name of their
# frames, the arguments of an overridable method bound by name (interned), arithmetic types and type matching; and
# the objects at namespace scope and the function-local statics of the rest of the library (qore#8450): the builtin
# types and the caches of complex types, the lines of a stream, the text of a system error.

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
    # complex types made at run time (the caches of complex types) and the builtin types that they are made of
    hash<string, list<int>> hl = {"x": l};
    *softlist<string> sl = "a";
    list<hash<string, int>> lh = (h,);
    total += hl.x.size() + sl.size() + lh[0].size();
    total += (hl.type() == "hash" && sl.type() == "list") ? 1 : 0;
    # the lines of a stream (the empty line terminator)
    InputStreamLineIterator it(new BinaryInputStream(binary("a\nbc\n")));
    while (it.next()) {
        total += it.getValue().size();
    }
    # the text of a system error
    try {
        ReadOnlyFile f("/nonexistent-qore-8450/file");
    } catch (hash<ExceptionInfo> ex) {
        total += ex.desc ? 1 : 0;
    }
    return total;
}
