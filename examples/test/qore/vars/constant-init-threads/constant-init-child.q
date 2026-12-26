#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a constant of a script that a child Program reads first; compiled by constant-init-threads.qtest

%modern

public const Declared = call_function("origin");

string sub origin() {
    return "declaring";
}

sub main() {
    Program c(PO_NEW_STYLE);
    c.parse("string sub origin() { return \"reader\"; } auto sub go() { return Declared; }", "child");
    printf("child: %y\n", (c.callFunction("go"), Declared));
    delete c;
}

main();
