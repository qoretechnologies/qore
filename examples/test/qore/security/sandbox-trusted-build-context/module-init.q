#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Child process of sandbox-trusted-build-context.qtest: the first load of a library module (found in QORE_MODULE_DIR, as
# only such a module is library code), whose initialization has a service made, itself or through a module that is not
# library code; prints what the requests of the code that loaded it reach

# usage: module-init.q <way of Caller> <way of Host::make()>

%modern
%requires Util
%requires RecordedContext
%include ./Caller.qc

%exec-class ModuleInitChild

class ModuleInitChild {
    constructor() {
        try {
            run();
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", ex.err, ex.desc);
            # not a normal end, which would wait for the threads of what was made before the error
            exit(1);
        }
    }

    private run() {
        # the module that is not library code is loaded for the caller, whose sandbox governs the load
        string outside = normalize_dir(get_script_dir()) + "-outside";
        Caller caller(NOTHING, outside);
        Host host();
        Host::outside = outside + "/RecordedContextOutside.qm";
        hash<Things> things = caller.call(ARGV[0], hash<Things> sub () { return host.make(ARGV[1]); });
        on_exit {
            Host::stop(things);
        }
        if (ARGV[1] == "module in a module" && get_module_hash().RecordedContextOutside.library) {
            throw "LIBRARY-MODULE";
        }
        hash<auto> h = caller.reachesAll(things);
        printf("%s\n", (map sprintf("%s: %s", $1.key, $1.value ? "reached" : "not reached"), h.pairIterator())
            .join(", "));
    }
}
