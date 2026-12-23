#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# fixture of sandbox-governed-store-sandbox-only.qtest: prints one line for each check.  No module is loaded and no
# Program has parse options that restrict it, so that the sandbox is the only thing that the check of a store can see

%modern
%no-child-restrictions

#! the Program that the host lends
our Program lent_program;

#! the host lends its caller its Program
Program sub host_program() {
    return lent_program;
}

Program sub lend(string label) {
    Program p(PO_NEW_STYLE);
    p.parse("our auto g; int sub f() { return 1; }", label);
    p.setSandboxManager(new SandboxManager());
    return p;
}

#! returns the error of the call, or "OK"
string sub check(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "OK";
}

sub register(string name) {
    string k = sprintf("q9790-sandbox-only-%s-%d", name, getpid());
    set_app_registry(k, lent_program);
}

Program tenant(PO_NEW_STYLE);
tenant.setSandboxManager(new SandboxManager());
tenant.importFunction("host_program");
tenant.parse("sub store() { host_program().setGlobalVarValue('g', sub () {}); }
sub store_plain() { host_program().setGlobalVarValue('g', 1); }", "tenant");

lent_program = lend("before");
tenant.callFunction("store");
printf("register after a store: %s\n", check(sub () { register("before"); }));

lent_program = lend("after");
printf("register: %s\n", check(sub () { register("after"); }));
printf("store: %s\n", check(sub () { tenant.callFunction("store"); }));
printf("stored: %y\n", exists lent_program.getGlobalVariable("g"));
printf("plain store: %s\n", check(sub () { tenant.callFunction("store_plain"); }));
printf("stored: %y\n", lent_program.getGlobalVariable("g"));
printf("store of the host: %s\n", check(sub () { lent_program.setGlobalVarValue("g", sub () {}); }));
