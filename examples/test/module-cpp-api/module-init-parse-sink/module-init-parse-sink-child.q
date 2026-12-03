#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child of module-init-parse-sink.qtest: a Program created at run time calls the code of a library module that
# loads a binary module, whose initialization creates an object construction expression in the library module's
# Program, which the library's loader parsed before (issue #7928).  ARGV[0]: the execution mode of the Program.

%modern

%requires ParseSinkLib

Program p(PO_NEW_STYLE);
p.setExecMode({"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED}{ARGV[0]});
p.parse("%requires ParseSinkLib
string sub run() {
    try {
        return parse_sink_lib_load(\"parsesinkprobe\");
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s: %s\", ex.err, ex.desc);
    }
}", "module-init-parse-sink-child");
printf("%s\n", p.callFunction("run"));
