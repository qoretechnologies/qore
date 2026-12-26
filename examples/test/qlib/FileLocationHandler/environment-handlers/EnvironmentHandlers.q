#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by EnvironmentHandlers.qtest with the handler modules in QORE_FILE_LOCATION_HANDLERS.
#
# The first argument tells what happens to the first caller, whose use of a location loads the handler modules, between
# the loading of the first and the second one: "nothing", "interrupt" (its sandbox is interrupted) or "cancel" (its
# thread is cancelled).  With "refused", for which the parse define RefusedModules is set, the modules are found only
# through a module path that this program adds, so that they are read with the access of the caller, which the sandboxes
# do not have.  The output tells what each of the later callers gets.

%modern
%exec-class Main

%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"

%ifdef RefusedModules
%append-module-path "${SCRIPT_DIR}"
%endif

%requires FileLocationHandler

class Main {
    private {
        const Location = "env-test://x";
        const Source = "
%modern
%requires FileLocationHandler
string sub get_text(string location) {
    return FileLocationHandler::getTextFileFromLocation(location);
}
auto sub run(code c) {
    return c();
}
";
    }

    constructor() {
        bool refused = ARGV[0] == "refused";
        hash<auto> first = makeTenant("first");
        hash<auto> second = makeTenant("second");

        Queue tid();
        Queue result();
        background sub () {
            tid.push(gettid());
            string rv = get(string sub () { return first.pgm.callFunction("get_text", Location); });
            # also in a cancelled thread
            defer_thread_cancel(sub () {
                result.push(rv);
            });
        }();
        int first_tid = tid.get(60s);
        load_module("EnvironmentHandlersSync");
        Counter go = call_static_method("EnvironmentHandlersSync", "getGo");
        {
            on_exit go.dec();
            Counter reached = call_static_method("EnvironmentHandlersSync", "getReached");
            # the first caller cannot load the handler modules with "refused"
            if (!refused && reached.waitForZero(60s)) {
                throw "TEST-ERROR", "the handler modules are not loaded";
            }
            switch (ARGV[0]) {
                case "interrupt": first.sm.requestInterrupt(); break;
                case "cancel": cancel_thread(first_tid); break;
            }
        }
        string rv = result.get(60s);
        # where the first caller ends is not part of the test, but that it gets the text if nothing happens to it is
        printf("the first caller: %s\n", ARGV[0] == "nothing" || refused ? rv : "ended");

        printf("another sandbox: %s\n", get(string sub () { return second.pgm.callFunction("get_text", Location); }));
        code build = SandboxManager::createTrustedBuildCall(string sub () {
            return FileLocationHandler::getTextFileFromLocation(Location);
        });
        printf("a trusted build: %s\n", get(string sub () { return second.pgm.callFunction("run", build); }));
        printf("the host: %s\n", get(string sub () { return FileLocationHandler::getTextFileFromLocation(Location); }));
        printf("another sandbox then: %s\n", get(string sub () {
            return second.pgm.callFunction("get_text", Location);
        }));
    }

    private string get(code<string()> c) {
        try {
            return c();
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }

    private hash<auto> makeTenant(string name) {
        Program p(PO_NEW_STYLE);
        p.parse(Source, name);
        SandboxManager sm();
        sm.setIsolationDomain(name);
        p.setSandboxManager(sm);
        return {"pgm": p, "sm": sm};
    }
}
