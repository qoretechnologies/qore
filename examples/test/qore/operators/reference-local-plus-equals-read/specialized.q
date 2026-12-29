#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# += on untyped locals whose value native code knows to be an int or a float, so that it makes the operation without the
# generic one, in each kind of block; and += on locals that are also the variable of a foreach statement, which changes
# a container or string in place; run by ../reference-local-plus-equals-read.qtest

%modern
%allow-weak-references

our auto weak;

string sub show(auto v) {
    return sprintf("%s:%y", v.typeCode() == NT_NOTHING ? "NOTHING" : v.type(), v);
}

int sub four() {
    return 4;
}

#! blocks of their own: the value of the operation is not used, or used once or twice
list<string> sub nested() {
    list<string> rv();
    {
        auto x = 5;
        x += 3;
        rv += show(x);
    }
    {
        any x = 5;
        x += 3;
        rv += show(x);
    }
    {
        auto! x = 5;
        x += 3;
        rv += show(x);
    }
    {
        auto x = 1.5;
        x += 0.25;
        rv += show(x);
    }
    {
        any x = 1.5;
        auto y = (x += 0.25);
        rv += show(y) + "=" + show(x);
    }
    {
        auto x = 5;
        auto y = (x += 3);
        rv += show(y) + "=" + show(x);
    }
    {
        any x = 9223372036854775807;
        any y = (x += 1);
        rv += show(y) + "=" + show(x);
    }
    {
        auto x = 5;
        x += x;
        x += x;
        rv += show(x);
    }
    {
        auto x = four();
        x += four();
        auto y = (x += x);
        rv += show(y) + "=" + show(x);
    }
    {
        auto x = 5;
        x += 0.5;
        rv += show(x);
    }
    {
        auto x = 0.5;
        x += 5;
        rv += show(x);
    }
    return rv;
}

#! the operation is an invoke in a try block, and in a catch block in one
list<string> sub in_try(bool fail) {
    list<string> rv();
    try {
        auto x = 5;
        x += 3;
        any z = 0.5;
        auto y = (z += 1.5);
        rv += show(x) + "=" + show(y) + "=" + show(z);
        if (fail) {
            throw "TEST";
        }
        x += 4;
        rv += show(x);
    } catch (hash<ExceptionInfo> ex) {
        any x = 7;
        x += 3;
        rv += ex.err + "=" + show(x);
        try {
            auto z = 7;
            auto y = (z += four());
            rv += show(y) + "=" + show(z);
            throw "TEST-2";
        } catch (hash<ExceptionInfo> ex2) {
            auto z = 2.5;
            z += z;
            rv += ex2.err + "=" + show(z);
        }
    }
    return rv;
}

list<string> sub in_on_exit() {
    list<string> rv();
    {
        on_exit {
            auto x = 5;
            x += 3;
            any z = 5;
            auto y = (z += 0.5);
            rv += show(x) + "=" + show(y) + "=" + show(z);
        }
    }
    try {
        on_error {
            any x = 1.5;
            x += 1.5;
            rv += show(x);
        }
        throw "TEST";
    } catch () {
    }
    return rv;
}

#! the type of the value is known in a part of the code only
list<string> sub in_loop(int n) {
    list<string> rv();
    for (int i = 0; i < n; ++i) {
        auto x = i;
        x += 3;
        auto y = (x += i);
        if (i % 2) {
            x = "s";
        }
        x += 1;
        rv += show(y) + "=" + show(x);
    }
    return rv;
}

#! a local that a closure or a reference can change has the generic operation
list<string> sub changed_elsewhere() {
    list<string> rv();
    {
        auto x = 5;
        code c = sub () { x += 0.5; };
        x += 3;
        c();
        rv += show(x += 1);
    }
    {
        auto x = 5;
        reference r = \x;
        r += 2;
        x += 3;
        rv += show(r) + "=" + show(x);
    }
    {
        auto v = 1;
        auto x = 5;
        x += 3;
        x = \v;
        x += 3;
        rv += show(v) + "=" + show(x);
    }
    return rv;
}

#! the container that a weak reference designates is the one that the local holds: += changed it in place
string sub in_place(auto x) {
    return sprintf("%y %y", x == weak, weak);
}

/*  "x" is also the variable of a foreach statement, which can hold its elements weakly, and "weak" designates the
    container that it holds: it has the added values only if += does not change a copy
*/
sub foreach_auto() {
    auto x = (1, "x");
    weak := x;
    for (int i = 0; i < 3; ++i) {
        x += i;
    }
    printf("  auto list: %s\n", in_place(x));
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

sub foreach_any() {
    any x = (1, "x");
    weak := x;
    int t;
    for (int i = 0; i < 3; ++i) {
        t += (x += i).size();
    }
    printf("  any list, value used: %s %d\n", in_place(x), t);
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

sub foreach_hash() {
    any x = {"a": 1, "b": "x"};
    weak := x;
    for (int i = 0; i < 3; ++i) {
        x += {"k" + i: i};
    }
    printf("  any hash: %s\n", in_place(x));
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

sub foreach_try() {
    auto x = (1, "x");
    weak := x;
    try {
        for (int i = 0; i < 3; ++i) {
            x += i;
        }
        on_exit {
            x += "exit";
        }
        throw "TEST";
    } catch (hash<ExceptionInfo> ex) {
        x += ex.err;
    }
    printf("  try: %s\n", in_place(x));
    foreach x in ((1, "a")) {
        printf("  %s\n", show(x));
    }
}

#! strings and binary values, and a value that another variable holds, too, which is copied
sub foreach_others() {
    any x = "a";
    any before = x;
    for (int i = 0; i < 3; ++i) {
        x += "b";
    }
    printf("  string: %y %y\n", before, x);
    x = <0102>;
    before = x;
    x += <03>;
    printf("  binary: %y %y\n", before, x);
    x = (1, "x");
    before = x;
    x += 2;
    printf("  shared list: %y %y\n", before, x);
    foreach x in ((1, "a")) {
        x += 1;
        printf("  %s\n", show(x));
    }
}

# the second and third rounds run the compiled forms of the functions
for (int round = 0; round < 3; ++round) {
    printf("round %d\n", round);
    printf("  nested: %y\n", nested());
    printf("  try: %y\n", in_try(False));
    printf("  catch: %y\n", in_try(True));
    printf("  on_exit: %y\n", in_on_exit());
    printf("  loop: %y\n", in_loop(4));
    printf("  changed elsewhere: %y\n", changed_elsewhere());
    foreach_auto();
    foreach_any();
    foreach_hash();
    foreach_try();
    foreach_others();
}
