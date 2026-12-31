#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints one line for each use of a reference to an element with a negative index (see reference-negative-index.qtest)

%modern

class Holder {
    public {
        list<auto> l = (1, 2, 3);
        hash<auto> h = {"a": (4, 5, 6)};
    }

    nothing change() {
        reference<auto> r = \self.l[-1];
        r = 30;
        reference<auto> r1 = \h.a[-2];
        r1 += 45;
    }
}

list<int> our_list = (1, 2, 3);

nothing sub set_ref(reference<auto> r, auto v) {
    r = v;
}

auto sub get_ref(reference<auto> r) {
    return r;
}

nothing sub show(string label, code c) {
    try {
        printf("%s: %y\n", label, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", label, ex.err);
    }
}

list<auto> sub write() {
    auto l = (1, 2, 3);
    reference<auto> r = \l[-1];
    r = 9;
    return (l, r);
}

list<auto> sub read() {
    auto l = (1, 2, 3);
    reference<auto> r = \l[-3];
    return (r, get_ref(\l[-2]), l);
}

list<auto> sub variable_index() {
    auto l = (1, 2, 3);
    int i = -2;
    reference<auto> r = \l[i];
    # the index is the one that the variable had when the reference was made
    i = 0;
    r = 20;
    return l;
}

list<int> sub typed() {
    list<int> l = (1, 2, 3);
    reference<int> r = \l[-1];
    r += 5;
    ++r;
    return l;
}

list<auto> sub argument() {
    auto l = (1, 2, 3);
    set_ref(\l[-1], 7);
    return l;
}

hash<auto> sub in_hash() {
    auto h = {"a": (1, 2, 3)};
    reference<auto> r = \h.a[-1];
    r = 9;
    return h;
}

list<auto> sub hash_in_list() {
    auto l = ({"a": 1}, {"a": 2});
    reference<auto> r = \l[-1].a;
    r = 7;
    return l;
}

list<auto> sub nested() {
    auto l = ((1, 2), (3, 4));
    reference<auto> r = \l[-2][-1];
    r = 8;
    return l;
}

list<auto> sub loop() {
    auto l = ((1, 2), (3, 4));
    foreach auto r in (\l[-1]) {
        r *= 10;
    }
    return l;
}

list<auto> sub background_lvalue() {
    auto l = (1, 2, 3);
    Counter c(1);
    background sub (reference<auto> r) {
        on_exit c.dec();
        r = 6;
    }(\l[-1]);
    c.waitForZero();
    return l;
}

list<auto> sub members() {
    Holder o();
    o.change();
    reference<auto> r = \o.l[-3];
    r = 10;
    return (o.l, o.h);
}

list<auto> sub global() {
    reference<int> r = \our_list[-1];
    r = 9;
    return our_list;
}

list<auto> sub after_push() {
    auto l = (1, 2, 3);
    reference<auto> r = \l[-1];
    push l, 4;
    # the index is counted from the end when the reference is used
    r = 9;
    return (l, r);
}

list<auto> sub before_start() {
    auto l = (1, 2, 3);
    reference<auto> r = \l[-4];
    r = 9;
    return l;
}

list<auto> sub positive() {
    auto l = (1, 2, 3);
    reference<auto> r = \l[1];
    r = 9;
    reference<auto> r1 = \l[3];
    r1 = 5;
    return l;
}

show("write", \write());
show("read", \read());
show("variable index", \variable_index());
show("typed", \typed());
show("argument", \argument());
show("in a hash", \in_hash());
show("hash in a list", \hash_in_list());
show("nested", \nested());
show("loop", \loop());
show("background", \background_lvalue());
show("members", \members());
show("global", \global());
show("after a push", \after_push());
show("before the start", \before_start());
show("positive", \positive());
