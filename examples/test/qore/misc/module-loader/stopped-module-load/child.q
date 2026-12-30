# -*- mode: qore; indent-tabs-mode: nil -*-
# one case of stopped-module-load.qtest: child.q <case> [<argument>]

# Copyright 2026 Qore Technologies, s.r.o.

%modern

%no-child-restrictions
%requires StopLoadSync

our string what = ARGV[0];
our *string arg = ARGV[1];
our string cb = "no error";

#! loads a module and returns what the caller of the load sees until its next cancellation point
string sub load(string mod, *Program p) {
    try {
        if (p) {
            p.callFunction("load", mod);
        } else {
            load_module(mod);
            # a cancellation point of the caller
            for (int i = 0; i < 2; ++i) {
            }
        }
        return "loaded";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! returns a new Program that loads modules, with the given sandbox, if any, and additional code
Program sub get_loader(*SandboxManager sm, string code = "") {
    Program p(PO_NEW_STYLE);
    if (sm) {
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(code + "public sub load(string mod) { load_module(mod); for (int i = 0; i < 2; ++i) { } }", "loader");
    return p;
}

#! prints what later loads in another thread, in this thread and in a new Program give, and the state of the module
sub show(string mod) {
    Queue q();
    background sub () { q.push(load(mod)); }();
    printf("later: %s, %s, %s\n", q.get(), load(mod), load(mod, get_loader()));
    printf("init: started %d, ended %d, failed %y\n", Sync::started{mod} ?? 0, Sync::ended{mod} ?? 0,
        get_module_hash(){mod}.init_failed ?? False);
}

#! runs code in a new thread, which can be stopped, and returns the result
string sub in_thread(code<string()> f) {
    Queue q();
    background sub () {
        string rv = f();
        clear_thread_cancel();
        q.push(rv);
    }();
    return q.get();
}

switch (what) {
    # the first load is stopped, or meets a limit of its caller, while the init closure runs
    case "stop": {
        *SandboxManager sm;
        *Program p;
        if (arg == "late-error") {
            Sync::work = arg;
            # in a Program of its own: loads into the same Program wait for its parse lock
            p = get_loader();
            # a second run of the closure must be counted, not wait
            Sync::go.push(True);
        } else if (arg != "none" && arg != "cancel") {
            sm = new SandboxManager();
            switch (arg) {
                case "wall": sm.setWallTimeLimit(400); Sync::work = "sleep"; break;
                case "cpu": sm.setCPUTimeLimit(200); Sync::work = "cpu"; break;
                case "memory": sm.setMemoryLimit(10000000); Sync::work = "memory"; break;
                case "stack": sm.setMaxStackSize(400000); Sync::work = "stack"; break;
            }
            p = get_loader(sm);
        }
        Queue tid();
        Queue result();
        background sub () {
            tid.push(gettid());
            string rv = load("StopLoadModule", p);
            # for a load that fails before the init closure starts
            Sync::entered.push(False);
            clear_thread_cancel();
            result.push(rv);
        }();
        int t = tid.get();
        Sync::entered.get();
        # another thread asks for the module while it is initialized
        Queue waiter();
        background sub () { waiter.push(load("StopLoadModule")); }();
        switch (arg) {
            case "cancel": cancel_thread(t, "stopped"); break;
            case "interrupt": sm.requestInterrupt(); break;
        }
        Sync::go.push(True);
        printf("first: %s\n", result.get());
        string rv = waiter.get();
        if (arg == "late-error" && (rv == "STOP-LOAD-FAILURE" || rv == "LOAD-MODULE-ERROR")) {
            # the exception of the closure with a source module, the error of a later load with a compiled one
            rv = "refused";
        }
        printf("waiting thread: %s\n", rv);
        show("StopLoadModule");
        break;
    }

    # an init closure that fails by itself
    case "error":
        Sync::work = "error";
        Sync::go.push(True);
        printf("first: %s\n", load("StopLoadModule"));
        show("StopLoadModule");
        break;

    # sandboxed code that an init closure calls keeps the limits of its own sandbox, and is stopped with the load
    case "callback": {
        SandboxManager sm();
        sm.setWallTimeLimit(300);
        Program p(PO_NEW_STYLE);
        p.setSandboxManager(sm);
        p.parse("public sub run() { int i = 0; while (True) { ++i; } }", "endless");
        Sync::work = "callback";
            Sync::callback = sub () {
            if (arg == "stop") {
                Sync::stop();
            }
            try {
                p.callFunction("run");
            } catch (hash<ExceptionInfo> ex) {
                cb = ex.err;
            }
        };
        Sync::go.push(True);
        printf("first: %s\n", in_thread(string sub () { return load("StopLoadModule"); }));
        printf("callback: %s\n", cb);
        show("StopLoadModule");
        break;
    }

    # code of the sandbox that loads the module, called by the init closure, has the limits of that sandbox
    case "same": {
        SandboxManager sm();
        if (arg == "memory") {
            sm.setMemoryLimit(10000000);
        } else {
            sm.setMaxStackSize(400000);
        }
        Program p = get_loader(sm, "int sub recurse(int n) { return n ? recurse(n - 1) + 1 : 0; }\n"
            "public int sub memory() { string s = strmul(\"x\", 20000000); for (int i = 0; i < 2; ++i) { } "
            "return s.size(); }\n"
            "public int sub stack() { return recurse(2000); }\n");
        Sync::work = "callback";
        code callback = sub () {
            try {
                p.callFunction(arg);
            } catch (hash<ExceptionInfo> ex) {
                cb = ex.err;
            }
        };
        # called by the init closure, by a trusted build that it runs, or by that of a module that it loads
        Sync::callback = ARGV[2] == "build" ? SandboxManager::createTrustedBuildCall(callback) : callback;
        string mod = ARGV[2] == "nested" ? "StopLoadNested" : "StopLoadModule";
        Sync::go.push(True);
        printf("first: %s\n", in_thread(string sub () { return load(mod, p); }));
        printf("callback: %s\n", cb);
        show("StopLoadModule");
        break;
    }

    # a CPU time limit of the sandbox that loads the module, reached in another sandbox that the init closure calls,
    # ends the code there and, after the closure, the load
    case "loader": {
        SandboxManager sm();
        if (arg == "period") {
            sm.setCPUPeriodLimit(100, 5000);
        } else {
            sm.setCPUTimeLimit(100);
        }
        Program p = get_loader(sm);
        SandboxManager other();
        # only so that the case ends if the loader's limit does not hold
        other.setWallTimeLimit(30000);
        Program callee(PO_NEW_STYLE);
        callee.setSandboxManager(other);
        callee.parse("public sub run() { int i = 0; while (True) { ++i; } }", "callee");
        Sync::work = "callback";
        Sync::callback = sub () {
            try {
                callee.callFunction("run");
            } catch (hash<ExceptionInfo> ex) {
                cb = ex.err;
            }
        };
        Sync::go.push(True);
        printf("first: %s\n", in_thread(string sub () { return load("StopLoadModule", p); }));
        printf("callback: %s\n", cb);
        show("StopLoadModule");
        break;
    }

%ifdef QoreDebug
    # a load whose own limits cannot be enforced fails before the init closure starts
    case "lost": {
        SandboxManager sm();
        sm.setMemoryLimit(10000000);
        Program p = get_loader(sm);
        # for the first load that runs the closure
        Sync::go.push(True);
        dbg_sandbox_fail_next_budgets(1);
        printf("first: %s\n", load("StopLoadModule", p));
        show("StopLoadModule");
        break;
    }
%endif

    # a thread that the init closure starts is not a part of the loader's call
    case "thread": {
        SandboxManager sm();
        if (arg != "leave") {
            # the closure waits longer than this; a load that must succeed has no time limit
            sm.setWallTimeLimit(400);
        }
        sm.setMemoryLimit(10000000);
        Sync::work = "thread-" + arg;
        Sync::go.push(True);
        printf("first: %s\n", in_thread(string sub () { return load("StopLoadModule", get_loader(sm)); }));
        printf("thread: %s\n", Sync::thread_result.get());
        show("StopLoadModule");
        break;
    }

    # the destructor of a variable of the init closure is a part of the initialization
    case "destructor": {
        SandboxManager sm();
        sm.setMemoryLimit(10000000);
        Sync::work = "destructor";
        Sync::go.push(True);
        printf("first: %s\n", in_thread(string sub () { return load("StopLoadModule", get_loader(sm)); }));
        printf("destroyed: %d\n", Sync::destroyed);
        show("StopLoadModule");
        break;
    }

    # a module that sandboxed code chose outside the module path is governed by the limits of its sandbox
    case "tenant": {
        SandboxManager sm();
        if (ARGV[2] == "memory") {
            sm.setMemoryLimit(10000000);
        } else {
            sm.setWallTimeLimit(300);
        }
        printf("first: %s\n", in_thread(string sub () { return load(arg, get_loader(sm)); }));
        break;
    }
}
