#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the program of caller-creation-compiled.qtest, which runs it in each execution mode and compiled with qcc: it prints
# what the call references and closures that its code creates give to each caller

# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions

%exec-class CallerCreationWorker

#! has an overload of its own of the builtin method, beside which it inherits the builtin variant
class OverloadDir inherits Dir {
    string openFile(bool unused) {
        return "overload";
    }
}

#! creates and calls references and closures in the methods of an object, which a tenant owns
class Runner {
    code make(object x, string how) {
        switch (how) {
            case "new": return object sub (string name, int flags) { return new Dir(); };
            case "closure": return object sub (string name, int flags) { return x.openFile(name, flags); };
            case "reference": return \x.openFile();
            case "reference by name": return x.getCallReference("openFile");
        }
        throw "TEST-ERROR", how;
    }

    object call(code c, string name) {
        return c(name, O_RDONLY);
    }
}

#! creates a reference or a closure in a function
code sub make_code(object x, string how) {
    switch (how) {
        case "new": return object sub (string name, int flags) { return new Dir(); };
        case "closure": return object sub (string name, int flags) { return x.openFile(name, flags); };
        case "reference": return \x.openFile();
        case "reference by name": return x.getCallReference("openFile");
    }
    throw "TEST-ERROR", how;
}

#! calls a reference or a closure in a function
object sub call_code(code c, string name) {
    return c(name, O_RDONLY);
}

class CallerCreationWorker {
    public {
        const TenantSource = "%modern
Runner sub new_runner() {
    return new Runner();
}

object sub call_code(code c, string name) {
    return c(name, O_RDONLY);
}

object sub call_runner(Runner r, code c, string name) {
    return r.call(c, name);
}

bool sub owns(object o) {
    return SandboxManager::isObjectOwnedByCaller(o);
}

sub del(object o) {
    delete o;
}
";
    }

    constructor() {
        # the directory and the file that the methods open
        string path = ARGV[0];
        string name = ARGV[1];
        Program a = tenant();
        Program b = tenant();
        Runner runner_a = a.callFunction("new_runner");
        Runner runner_b = b.callFunction("new_runner");
        hash<string, code> callers = {
            "trusted": object sub (code c) { return call_code(c, name); },
            "A": object sub (code c) { return a.callFunction("call_code", c, name); },
            "B": object sub (code c) { return b.callFunction("call_code", c, name); },
            "trusted in a method of A's object": object sub (code c) { return runner_a.call(c, name); },
            "B in a method of B's object": object sub (code c) {
                return b.callFunction("call_runner", runner_b, c, name);
            },
        };
        foreach string cls in ("Dir", "OverloadDir") {
            Dir x = cls == "Dir" ? new Dir() : new OverloadDir();
            x.chdir(path);
            foreach string how in ("new", "closure", "reference", "reference by name") {
                # the object whose method creates the last one is deleted before the calls
                Runner deleted = a.callFunction("new_runner");
                hash<string, code> codes = {
                    "trusted": make_code(x, how),
                    "method of A's object": runner_a.make(x, how),
                    "method of A's deleted object": deleted.make(x, how),
                };
                a.callFunction("del", deleted);
                foreach hash<auto> creator in (codes.pairIterator()) {
                    foreach hash<auto> caller in (callers.pairIterator()) {
                        object o = caller.value(creator.value);
                        printf("%s: %s: created by %s, called by %s: %s\n", cls, how, creator.key, caller.key,
                            state(o, a, b));
                    }
                }
            }
        }
    }

    #! returns if a sandbox governs the object, and the tenants that own it
    private static string state(object o, Program a, Program b) {
        *string owners = a.callFunction("owns", o) ? "A" : NOTHING;
        if (b.callFunction("owns", o)) {
            owners = owners ? "A+B" : "B";
        }
        return sprintf("%s, owner %s", SandboxManager::isGovernedObject(o) ? "governed" : "not governed",
            owners ?? "none");
    }

    private static Program tenant() {
        Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
        p.importClass("Runner");
        SandboxManager sm();
        sm.setEnforcementLevel(QSEL_TENANT_ISOLATION);
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
        p.parse(TenantSource, "tenant");
        p.run();
        return p;
    }
}
