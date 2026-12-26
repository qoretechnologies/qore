#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# reads the constant of the module in this Program and in two others; run by aot-constant-conversion.qtest

%modern

%requires AotConstantConversion

string sub other() {
    Program p(PO_MODERN);
    p.loadModule("AotConstantConversion");
    p.parse("string sub get() { return sprintf(\"%y, %s\", AotConstantConversion::Items, "
        "AotConstantConversion::Items[1].fullType()); }", "other");
    return p.callFunction("get");
}

printf("script: %y %s\n", AotConstantConversion::Items, AotConstantConversion::Items[1].fullType());
printf("other: %s\n", other());
printf("other again: %s\n", other());
printf("module: %s\n", AotConstantConversion::report());
