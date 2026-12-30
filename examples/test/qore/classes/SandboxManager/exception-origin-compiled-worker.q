#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# worker of exception-origin-compiled.qtest: prints what an exception origin capability of compiled code gives

%modern
%no-child-restrictions

%exec-class Worker

#! fails in a closure that it makes and calls itself, which compiled code calls directly outside of methods
int sub fail_local(int n) {
    code<int(int)> c = int sub (int i) {
        return 12 / (3 - i); # @LOCAL
    };
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += c(i);
    }
    return sum;
}

#! the host's code, whose capability is made when the class's constants are initialized
class Host {
    public {
        const Origin = SandboxManager::createExceptionOriginCall(\Host::judge());
        const Trace = SandboxManager::createExceptionOriginCall(\Host::trace());
    }

    #! the fixed callback: the places of the error and of its rethrows
    static string judge(hash<ExceptionInfo> ex) {
        return sprintf("%s: %s at %s:%d%s", ex.err, ex.desc, basename(ex.file), ex.line,
            (foldl $1 + $2, (map sprintf(" again %s:%d", basename($1.file), $1.line), ex.callstack,
                $1.typecode == CT_Rethrow)) ?? "");
    }

    #! a fixed callback that gives the whole call stack
    /** A closure made in a method is named with its class by interpreted code and without it by native code, so the
        names of closures are given without it; everything else is given as it is
    */
    static string trace(hash<ExceptionInfo> ex) {
        return sprintf("%s:%d%s", basename(ex.file), ex.line, (foldl $1 + $2,
            (map sprintf(" < %s %s:%d", regex_subst($1.function, "^Host::(?=<anonymous closure>$)", ""),
                basename($1.file), $1.line), ex.callstack)) ?? "");
    }

    static fail() {
        throw "HOST", "own"; # @THROW
    }

    static failAgain() {
        try {
            Host::fail();
        } catch (hash<ExceptionInfo> ex) {
            rethrow ex.err, "again"; # @RETHROW
        }
    }

    #! fails in a closure, in a call that a closure makes, in a call by reference and in nested calls
    static failIn(string how) {
        code c;
        switch (how) {
            case "closure": c = sub () { throw "HOST", "own"; }; break; # @CLOSURE
            case "closureCall": c = sub () { Host::fail(); }; break;
            case "reference": c = \Host::fail(); break;
            default: c = \Host::nested(); break;
        }
        c();
    }

    static failLocal() {
        printf("not reached: %d\n", fail_local(10));
    }

    static nested(int i = 3) {
        if (i) {
            Host::nested(i - 1);
        }
        Host::fail();
    }

    #! runs the code given in a closure and in a call by reference of its own
    static run(code c) {
        code own = sub () { c(); };
        call_function(own);
    }

    #! asks in its own catch block, while restricted code is on the stack
    static string ask(code c) {
        try {
            c();
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%s; caught at %s:%d", Origin(), ex.file, ex.line);
        }
        return "no error";
    }

    #! gives the whole call stack of the error in its own catch block
    static string askTrace(code c) {
        try {
            c();
        } catch () {
            return Trace();
        }
        return "no error";
    }

    #! errors through several frames, in turn of the host and of the code given, in the same frames
    static string inTurn(code c, int times = 3) {
        list<string> rv = ();
        code own = sub () { Host::nested(); };
        for (int i = 0; i < times; ++i) {
            rv += Host::askTrace(sub () { Host::pass(own); });
            rv += Host::askTrace(sub () { Host::pass(c); });
        }
        # each turn gives the same, whatever the call before it left
        for (int i = 2; i < rv.size(); ++i) {
            if (rv[i] != rv[i % 2]) {
                return sprintf("turn %d: %s is not %s", i, rv[i], rv[i % 2]);
            }
        }
        return rv[0] + " | " + rv[1];
    }

    #! makes the call given through several frames
    static pass(code c, int i = 3) {
        if (i) {
            Host::pass(c, i - 1);
            return;
        }
        c();
    }

    #! gives the capability away, which the host must not do
    static code leak() {
        return Origin;
    }
}

class Worker {
    constructor() {
        foreach hash<auto> m in ({"ast": EM_AST, "ir": EM_IR}.pairIterator()) {
            Program p(PO_NEW_STYLE);
            p.setExecMode(m.value);
            p.importClass("Host");
            SandboxManager sm();
            sm.setIsolationDomain("tenant-1");
            p.setSandboxManager(sm);
            # its source has the name of this file
            p.parse("%modern
string sub own() { return Host::ask(sub () { Host::fail(); }); }
string sub again() { return Host::ask(sub () { Host::failAgain(); }); }
string sub shaped() { return Host::ask(sub () { throw 'HOST', 'own'; }); }
string sub shapedAgain() {
    return Host::ask(sub () { try { Host::fail(); } catch () { rethrow 'HOST', 'shaped'; } });
}
string sub closure() { return Host::ask(sub () { Host::failIn('closure'); }); }
string sub closureCall() { return Host::ask(sub () { Host::failIn('closureCall'); }); }
string sub reference() { return Host::ask(sub () { Host::failIn('reference'); }); }
string sub nested() { return Host::ask(sub () { Host::failIn('nested'); }); }
string sub shapedInHost() { return Host::ask(sub () { Host::run(sub () { throw 'HOST', 'own'; }); }); }
string sub local() { return Host::ask(sub () { Host::failLocal(); }); }
string sub through() { return Host::askTrace(sub () { Host::pass(sub () { Host::nested(); }); }); }
string sub shapedThrough() {
    return Host::askTrace(sub () { Host::pass(sub () { throw 'HOST', 'own'; }); });
}
string sub inAndOut() {
    return Host::askTrace(sub () { Host::run(sub () { Host::run(sub () { Host::fail(); }); }); });
}
string sub inTurn() { return Host::inTurn(sub () { throw 'HOST', 'own'; }); }
string sub leaked() {
    code c = Host::leak();
    try { throw 'A', 'b'; } catch () { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
}
", "exception-origin-compiled-worker.q");
            foreach string f in ("own", "again", "shaped", "shapedAgain", "closure", "closureCall", "reference",
                    "nested", "local", "shapedInHost", "through", "inAndOut", "inTurn", "leaked") {
                printf("%s %s: %s\n", m.key, f, p.callFunction(f));
            }
            printf("%s threads: %s\n", m.key, inThreads(p));
        }
    }

    #! errors of the host in one thread and of restricted code in another, at the same time in the same functions
    private string inThreads(Program p) {
        hash<auto> alone = runInThreads(p, ("through",)) + runInThreads(p, ("shapedThrough",));
        hash<auto> together = runInThreads(p, ("through", "shapedThrough"));
        return sprintf("%s: %y", together == alone ? "the same as alone" : sprintf("not the same: %y", together),
            alone);
    }

    #! runs each function many times in a thread of its own; returns the different answers of each
    private hash<auto> runInThreads(Program p, list<string> functions) {
        Queue q();
        Counter ready(functions.size());
        code run = sub (string f) {
            hash<string, bool> seen = {};
            on_exit q.push({f: seen.keys()});
            ready.dec();
            # all threads are running from here on
            ready.waitForZero();
            for (int i = 0; i < 200; ++i) {
                seen{p.callFunction(f)} = True;
            }
        };
        # one call site for all, so that the stacks do not tell which threads were started
        map (background run($1)), functions;
        hash<auto> rv = {};
        for (int i = 0; i < functions.size(); ++i) {
            rv += q.get();
        }
        # in a fixed order
        return map {$1: rv{$1}}, functions;
    }
}
