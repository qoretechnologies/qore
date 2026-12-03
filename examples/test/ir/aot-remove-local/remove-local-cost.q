#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# functions that remove body locals (qore#7791): their native code moves the value out of the local's storage, and
# the functions keep their native fast entries; aot-remove-local.qtest checks the native code that the JIT and qcc
# make for them

%modern

class D {
    public {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }
}

int sub take_hash(*hash<auto> h) {
    return h ? h.size() : -1;
}

string sub take_object(*D d) {
    return d ? d.name : "<nothing>";
}

#! a remove statement of a typed body local
int sub remove_stmt(int n) {
    int s = 0;
    for (int i = 0; i < n; ++i) {
        hash<auto> h = {"a": i};
        s += h.a;
        remove h;
    }
    return s;
}

#! a removed typed body local given to a call
int sub remove_arg(int n) {
    int s = 0;
    for (int i = 0; i < n; ++i) {
        hash<auto> h = {"a": i, "b": i};
        s += take_hash(remove h);
    }
    return s;
}

#! a removed body local of an object type given to a call
string sub remove_object_arg(string name) {
    D d(name);
    return take_object(remove d);
}

#! a removed untyped body local, as a value
auto sub remove_untyped(int i) {
    auto v = {"i": i};
    auto r = remove v;
    return r.i + (v ? 1 : 0);
}

#! removed locals of nested blocks of a function whose root block declares no locals
string sub remove_nested(int i) {
    if (i > 0) {
        string s = sprintf("s%d", i);
        auto r = remove s;
        return r + (s ?? "-");
    }
    if (True) {
        hash<auto> h = {"i": i};
        return sprintf("%d", take_hash(remove h));
    }
}

printf("%d %d %s %d %s\n", remove_stmt(4), remove_arg(4), remove_object_arg("o"), remove_untyped(3),
    remove_nested(2));
