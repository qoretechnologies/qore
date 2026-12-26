#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# run by sandbox-module-visibility.qtest with the modules of its directory as library modules: prints the error that
# each caller gets when a library module that it loads, or the child module of one, requires a module whose
# initialization failed for the host

%modern
%no-child-restrictions

string sub get_load_error(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
    return "no exception";
}

Program sub get_program(bool sandboxed) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
    p.parse("sub load(string mod) { load_module(mod); } "
        "string sub warn(string mod) { return load_module_warn(mod).desc ?? 'no warning'; }", "child");
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    return p;
}

get_load_error(sub () { load_module("SmvInitFail"); });
printf("library=%y\n", get_module_hash().SmvInitFail.library);
Program tenant = get_program(True);
printf("sandboxed=%s\n", get_load_error(sub () { tenant.callFunction("load", "SmvNeedsFail"); }));
printf("child=%s\n", tenant.callFunction("warn", "SmvParent"));
Program other = get_program(False);
printf("host=%s\n", get_load_error(sub () { other.callFunction("load", "SmvNeedsFail"); }));
