#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# the value of += through a reference is the value that this change stored: with several threads that change one
# lvalue, every operation has a value of its own, and no change is lost (qore#9670)

%modern

const Threads = 4;
const Rounds = 3000;

class Shared {
    public {
        auto v = 0;
        int i = 1;
        float f = 1.5;
    }
}

hash<string, bool> sub add_auto(Shared s) {
    hash<string, bool> seen;
    auto x = \s.v;
    for (int i = 0; i < Rounds; ++i) {
        auto r = (x += 1);
        seen{r.toString()} = True;
    }
    return seen;
}

hash<string, bool> sub add_any(Shared s) {
    hash<string, bool> seen;
    any x = \s.v;
    for (int i = 0; i < Rounds; ++i) {
        auto r = (x += 1);
        seen{r.toString()} = True;
    }
    return seen;
}

sub contention() {
    Shared s();
    Queue q();
    Counter c(Threads);
    for (int t = 0; t < Threads; ++t) {
        code f = t % 2 ? \add_auto() : \add_any();
        background sub () {
            on_exit c.dec();
            q.push(f(s));
        }();
    }
    c.waitForZero();
    hash<auto> all;
    while (q.size()) {
        all += q.get();
    }
    printf("values: %d final: %y\n", all.size(), s.v);
}

# the value is the one that the type of the referenced lvalue converted
sub converted() {
    Shared s();
    auto i = \s.i;
    auto r = (i += 1.9);
    printf("int member: %y %y %s\n", r, s.i, r.type());
    auto f = \s.f;
    r = (f += "2");
    printf("float member: %y %y %s\n", r, s.f, r.type());
    int li = 1;
    any a = \li;
    r = (a += 1.9);
    printf("int local: %y %y %s\n", r, li, r.type());
}

contention();
converted();
