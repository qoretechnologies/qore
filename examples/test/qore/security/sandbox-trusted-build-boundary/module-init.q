#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child process of sandbox-trusted-build-boundary.qtest: sandboxed code calls the host, which loads a library module
# (found in QORE_MODULE_DIR, as only such a module is library code); prints the results of the operations that the
# initialization of the module does with an object made for the sandboxed code

# usage: module-init.q <initFromMethod|initFromStatic> <method of Tenant>

%modern
%requires TrustedBuildBoundary
%include ./Tenant.qc

%exec-class ModuleInitChild

class ModuleInitChild {
    constructor() {
        Tenant t("init");
        Pool pool = t.make("Pool");
        Queue gate();
        t.holdThreads(gate);
        on_exit {
            # one for the thread and one for the task, if any
            gate.push(True);
            gate.push(True);
            pool.stopWait();
        }
        hash<auto> h = call_object_method(t, ARGV[1], ARGV[0], pool, ("owner check", "submit"), gate);
        printf("%s\n", (map sprintf("%s: %s", $1.key, $1.value), h.pairIterator()).join(", "));
    }
}
