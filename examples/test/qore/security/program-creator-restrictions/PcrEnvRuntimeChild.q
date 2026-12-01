#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a check of program-creator-restrictions-modules.qtest, run with this directory in the module path: restricted code
# sets QORE_CONNECTION_PROVIDERS to the name of a module that is found only in a directory that this Program adds to
# the module path at run time (../program-creator-restrictions-runtime/, not library code), and has
# ConnectionProvider look a name up; ARGV[0] is "tenant-first" if the restricted code is the first to load
# ConnectionProvider, "host-first" if this Program loads it first, after the variable is set; prints whether the
# module was loaded

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../program-creator-restrictions-runtime"

Program r(PO_NEW_STYLE | PO_NO_EXTERNAL_PROCESS);
r.parse("%modern
nothing sub set_providers(string v) {
    setenv('QORE_CONNECTION_PROVIDERS', v);
}
nothing sub lookup() {
    load_module('ConnectionProvider');
    try {
        call_function('ConnectionProvider::get_connection', 'pcr-none');
    } catch (hash<ExceptionInfo> ex) {
    }
}
", "restricted");

r.callFunction("set_providers", "PcrCpRuntime");
if (ARGV[0] == "host-first") {
    load_module("ConnectionProvider");
}
r.callFunction("lookup");
printf("%s: %y\n", ARGV[0], exists get_module_hash().PcrCpRuntime);
