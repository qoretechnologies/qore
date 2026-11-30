#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-governed.qtest, run with this directory in the module path, so that
# PcrCompiler and PcrNestInit are library code: code restricted from external processes calls, through module code, a
# loader that a trusted (governed) sandbox governs, which loads PcrNestInit; its initialization loads a module by its
# path that runs an external process; prints the result of that nested load

%modern
%no-child-restrictions
# loaded first by this unrestricted code
%requires PcrCompiler

SandboxManager sm();
sm.setFilesystemDefaultPolicy(True);
sm.setNetworkDefaultPolicy(True);
sm.setUncontrolledApiPolicy(True);
Program loader(PO_NEW_STYLE);
loader.setSandboxManager(sm);
loader.parse("%modern
string sub load(string name) {
    try {
        load_module(name);
        return 'loaded';
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
", "loader");

Program restricted(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
restricted.parse("%modern
%requires PcrCompiler
string sub load_through_module(code load, string name) {
    return PcrCompiler::call(string sub () { return load(name); });
}
", "restricted");

printf("load: %s\n", restricted.callFunction("load_through_module", loader.getCallReference("load"), "PcrNestInit"));
load_module("PcrNestInit");
printf("nested: %s\n", call_function("PcrNestInit::get_result"));
