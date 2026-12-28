#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a closure in the value of a constant whose code has a parse error; run by constant-closure-parse-error.qtest

%modern

# parses the code and returns the result of the parse and of two calls of t(), which calls the closure
list<string> sub check(string source) {
    list<string> l();
    Program p(PO_NEW_STYLE);
    try {
        p.parse(source, "code");
        l += "parsed";
    } catch (hash<ExceptionInfo> ex) {
        l += ex.err;
    }
    for (int i = 0; i < 2; ++i) {
        try {
            l += sprintf("%y", p.callFunction("t"));
        } catch (hash<ExceptionInfo> ex) {
            l += ex.err;
        }
    }
    return l;
}

sub main() {
    printf("no error: %y\n", check("const C = int sub () { return 1; }; int sub t() { return C(); }"));
    printf("error: %y\n", check("const C = int sub () { int i = \"a\"; return 1; }; int sub t() { return C(); }"));
}

main();
