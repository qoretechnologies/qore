#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# worker of exception-origin-compiled.qtest: errors in a module that a module with fewer rights calls

%modern
%no-child-restrictions

%requires ExceptionOriginNarrow

%exec-class ModulesWorker

class ModulesWorker {
    public {
        const Trace = SandboxManager::createExceptionOriginCall(\ModulesWorker::trace());
    }

    constructor() {
        foreach hash<auto> i in ({"reference": \narrow_reference(), "closure": \narrow_closure()}.pairIterator()) {
            try {
                i.value();
                printf("%s: no error\n", i.key);
            } catch () {
                printf("%s: %s\n", i.key, Trace());
            }
        }
    }

    static string trace(hash<ExceptionInfo> ex) {
        return sprintf("%s %s:%d%s", ex.err, basename(ex.file), ex.line, (foldl $1 + $2,
            (map sprintf(" < %s %s:%d", $1.function, basename($1.file), $1.line), ex.callstack)) ?? "");
    }
}
