#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# a program of loop-size-hoist.qtest (qore#9879) that runs with --enable-debug: loops that read the size of a local
# string that a debug or assertion statement changes

%modern

# assertion, condition
string sub f1() {
    string o = "assertion, condition:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        @assert((s += "k") != "");
    }
    return o;
}

# debug statement, expression
string sub f2() {
    string o = "debug statement, expression:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        @debug(s += "k");
    }
    return o;
}

# debug statement, block
string sub f3() {
    string o = "debug statement, block:";
    string s = "abc";
    for (int q = 0; q < 3; ++q) {
        o += " " + s.size();
        @debug { s += "k"; }
    }
    return o;
}

list<code> rows = (\f1(), \f2(), \f3(),);

int rounds = ARGV[0] ? ARGV[0].toInt() : 1;
# the functions become hot in the rounds; the output of a round that differs from the first one is printed too
hash<string, string> first;
for (int i = 0; i < rounds; ++i) {
    foreach code c in (rows) {
        string s = c();
        string k = "row " + $#;
        if (first{k} !== s) {
            printf("%s\n", s);
            first{k} = s;
        }
    }
}
