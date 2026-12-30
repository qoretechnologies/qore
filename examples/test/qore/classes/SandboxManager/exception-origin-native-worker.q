#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# worker of exception-origin-compiled.qtest: errors of Programs whose own code is made native, and of a module

%modern
%no-child-restrictions

%exec-class NativeWorker

#! the host's code
class Host {
    public {
        const Trace = SandboxManager::createExceptionOriginCall(\Host::trace());
    }

    #! the fixed callback: the whole call stack
    static string trace(hash<ExceptionInfo> ex) {
        return sprintf("%s:%d%s", basename(ex.file), ex.line, (foldl $1 + $2,
            (map sprintf(" < %s %s:%d", $1.function, basename($1.file), $1.line), ex.callstack)) ?? "");
    }

    static fail() {
        throw "HOST", "own"; # @THROW
    }

    static string ask(code c) {
        try {
            c();
        } catch () {
            return Trace();
        }
        return "no error";
    }
}

class NativeWorker {
    constructor() {
        # the same code in a restricted Program and in one that is not
        foreach bool restricted in (True, False) {
            foreach hash<auto> m in ({"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED}.pairIterator()) {
                Program p(PO_NEW_STYLE);
                p.setExecMode(m.value);
                p.importClass("Host");
                SandboxManager sm();
                if (restricted) {
                    sm.setIsolationDomain("tenant-1");
                    p.setSandboxManager(sm);
                }
                p.loadModule("ExceptionOriginNative");
                # its source has the name of this file
                p.parse("%modern
sub fail() { throw 'HOST', 'own'; }
sub nested(int i) { if (i) { nested(i - 1); return; } fail(); }
string sub own() { return Host::ask(sub () { nested(2); }); }
string sub module() { return Host::ask(sub () { module_nested(2); }); }
string sub moduleCall() { return Host::ask(sub () { module_call(sub () { nested(1); }); }); }
string sub moduleHost() { return Host::ask(sub () { module_call(sub () { Host::fail(); }); }); }
", "exception-origin-native-worker.q");
                foreach string f in ("own", "module", "moduleCall", "moduleHost") {
                    printf("%s %s %s: %s\n", restricted ? "restricted" : "free", f, m.key, p.callFunction(f));
                }
            }
        }
    }
}
