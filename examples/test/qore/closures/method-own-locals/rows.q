#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints a line for each row of rows.qc; the argument is the number of rounds

%modern
%include rows.qc

map printf("%s\n", $1), own_locals_rows((ARGV[0] ?? "1").toInt());

# a top-level local that a closure captured, read and changed by a method that the closure calls, also with background
string top = "a top-level value";
class ReadsTop { string get() { return top; } add() { top += "+"; } }
{
    ReadsTop r();
    code<string()> c = string sub () { r.add(); return r.get() + "|" + top; };
    string direct = c();
    Queue q();
    background sub () { q.push(c()); }();
    string other = q.get();
    printf("top-level local: %s\n", direct == "a top-level value+|a top-level value+"
        && other == "a top-level value++|a top-level value++" && top == "a top-level value++"
        ? "right" : sprintf("got %y, %y, %y", direct, other, top));
}
