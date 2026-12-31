#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a function stored in a hash is called through the variable that holds the hash itself and is also assigned weakly,
# and changes the hash; a call without an argument takes no reference to the hash, so that it is changed in place and a
# weak reference to it has the change, too; a call with an argument, also a constant, holds the hash, so that the change
# makes a copy; weak-local-direct-values.qtest runs it

%modern
%allow-weak-references
%disable-all-warnings

const ListArg = (1, 2);

hash<auto!> other = {"b": 0};
hash<auto!> w = {"b": 1};

sub store(auto arg) {
    w.b += 1;
}

if (ARGV[0].toInt() < 0) {
    w := other;
}
w.f = \store();

auto x;

x := w;
w.f();
printf("no argument: %y %y\n", w.b, x.b);
x := w;
w.f(1);
printf("an integer: %y %y\n", w.b, x.b);
x := w;
w.f("s");
printf("a string: %y %y\n", w.b, x.b);
x := w;
w.f(2026-01-01);
printf("a date: %y %y\n", w.b, x.b);
x := w;
w.f(ListArg);
printf("a constant list: %y %y\n", w.b, x.b);
x := w;
w.f();
printf("no argument again: %y %y\n", w.b, x.b);
