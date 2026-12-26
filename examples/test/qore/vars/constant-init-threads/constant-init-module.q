#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# loads the module ConstantInitClass, source or compiled, from the path in the first argument with a method of a
# Program, so that the class of the loading code is another one, and loads the module ConstantInitFails, whose path is
# the second argument, twice; run by constant-init-threads.qtest

%modern

sub main() {
    Program p(PO_NEW_STYLE);
    p.loadModule(ARGV[0]);
    p.parse("auto sub get() { return cic_values(); }", "code");
    printf("module: %y\n", p.callFunction("get"));

    # the second load fails as the first one did
    list<string> errors;
    for (int i = 0; i < 2; ++i) {
        try {
            p.loadModule(ARGV[1]);
        } catch (hash<ExceptionInfo> ex) {
            errors += ex.err + ": " + ex.desc;
        }
    }
    printf("module that fails, loaded twice: %y, %y\n", (map $1 =~ /initializer failed/, errors),
        errors[0] == errors[1]);
}

main();
