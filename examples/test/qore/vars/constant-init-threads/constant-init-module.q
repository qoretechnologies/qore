#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# loads the module ConstantInitClass, source or compiled, from the path in the first argument with a method of a
# Program, so that the class of the loading code is another one; run by constant-init-threads.qtest

%modern

sub main() {
    Program p(PO_NEW_STYLE);
    p.loadModule(ARGV[0]);
    p.parse("auto sub get() { return cic_values(); }", "code");
    printf("module: %y\n", p.callFunction("get"));
}

main();
