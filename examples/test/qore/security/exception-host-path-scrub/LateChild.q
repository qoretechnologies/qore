#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the child of exception-host-path-scrub.qtest that loads LateRaiser as a library module (its directory is in
# QORE_MODULE_DIR) only from restricted code (qore#9181); args: <sandbox root> <host file>; prints a line
# "<mode>\t<err>\t<desc>\t<arg>\t<check err>\t<check desc>" per execution mode

%modern
%no-child-restrictions

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

const Source = "%modern
%requires LateRaiser
hash<ExceptionInfo> sub catch_late(string desc) {
    try {
        LateRaiser::raise_text(desc, desc);
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
    throw \"NO-ERROR\";
}
hash<ExceptionInfo> sub catch_late_check(string path) {
    try {
        LateRaiser::check_path(path);
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
    throw \"NO-ERROR\";
}
";

string root = ARGV[0];
string host_file = ARGV[1];
SandboxManager sm();
sm.setFilesystemSandboxRoot(root);
foreach hash<auto> m in (Modes.pairIterator()) {
    Program p(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_EXTERNAL_INFO);
    p.setSandboxManager(sm);
    p.setExecMode(m.value);
    p.parse(Source, "late-borrower");
    hash<ExceptionInfo> ex = p.callFunction("catch_late", "cannot open " + host_file);
    hash<ExceptionInfo> cex = p.callFunction("catch_late_check", host_file);
    printf("%s\t%s\t%s\t%s\t%s\t%s\n", m.key, ex.err, ex.desc, ex.arg, cex.err, cex.desc);
}
