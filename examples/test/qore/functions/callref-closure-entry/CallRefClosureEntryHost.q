#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls of closures and function references across Programs through their call-reference entries (qore#5578 A2): a
# script compiled with qcc calls the closures of CallRefClosureEntryModule compiled with qcc into a .qmod, whose
# Program has module lifetime, and its own references to the module's functions, through their entries (a reference
# that the module's code made has another creator context than the script's code, so it takes the generic call path), after entering the module's Program as for
# a direct call of another module's function; the module's code calls its own closures through their entries; the
# script's closures and references, which belong to a Program without module lifetime, and the closures of other
# Programs (also a deleted one) take the generic call path, as do closures that record sandbox provenance and
# sandbox-bound closures.  The results, exceptions and call stacks must be those of the module loaded from its source
# with the AST interpreter.
#
# Prints a line for each case.  With the argument "report" (debug builds), it prints after each case whether its calls
# took a call-reference entry ("native") or not ("generic") instead.

%modern
%no-child-restrictions
%requires CallRefClosureEntryModule

const N = 200;

bool report = ARGV[0] == "report";

int sub host_step(int value) {
    return (value * 33 + 17) & 65535;
}

code<int(int)> sub host_adder(int k) {
    return int sub (int v) { return (v * 33 + k) & 65535; };
}

int sub host_loop(code<int(int)> f, int n, int seed) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        seed = f(seed);
        sum += seed;
    }
    return sum;
}

auto sub host_call(code f, int x) {
    return f(x);
}

string sub stack_of(hash<ExceptionInfo> ex) {
    list<string> l = ();
    foreach hash<auto> frame in (ex.callstack) {
        if (frame.function == "<anonymous closure>" || frame.function =~ /^(host|mod)_/) {
            push l, frame.function;
        }
    }
    return l.join(" <- ");
}

int native_calls_before = 0;

sub run_case(string name, code c) {
    if (Option::HAVE_LIBRARY_DEBUGGING && report) {
        native_calls_before = call_function("dbg_function_reference_native_calls");
    }
    string result;
    try {
        result = c();
    } catch (hash<ExceptionInfo> ex) {
        result = sprintf("unexpected %s: %s", ex.err, ex.desc);
    }
    if (Option::HAVE_LIBRARY_DEBUGGING && report) {
        int native = call_function("dbg_function_reference_native_calls") - native_calls_before;
        printf("%s: %s\n", name, native ? "native" : "generic");
    } else {
        printf("%s: %s\n", name, result);
    }
}

run_case("module's closure called by the script", string sub () {
    return sprintf("%d", host_loop(mod_adder(19), N, 7));
});
run_case("module's closure without captured variables called by the script", string sub () {
    return sprintf("%d", host_loop(mod_plain(), N, 7));
});
run_case("module's function reference called by the script", string sub () {
    return sprintf("%d", host_loop(mod_ref(), N, 7));
});
# a reference that the script makes to the module's function (the reference's creator is the caller's code)
run_case("script's reference to the module's function", string sub () {
    return sprintf("%d", host_loop(\mod_pub_step(), N, 7));
});
run_case("module's closure called by the module", string sub () { return sprintf("%d", mod_loop_closure(N, 7)); });
run_case("module's closure given back to the module", string sub () {
    return sprintf("%d", mod_apply(mod_adder(11), N, 7));
});
run_case("script's closure called by the module", string sub () {
    return sprintf("%d", mod_apply(host_adder(13), N, 7));
});
run_case("script's function reference called by the module", string sub () {
    return sprintf("%d", mod_apply(\host_step(), N, 7));
});
run_case("module's closure exception", string sub () {
    try {
        host_call(mod_divider(10), 0);
        return "no exception";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " at " + stack_of(ex);
    }
});
run_case("module's closure created in another thread", string sub () {
    Queue q();
    background sub () { q.push(mod_adder(23)); }();
    code<int(int)> f = q.get();
    return sprintf("%d", host_loop(f, N, 7));
});
run_case("module's closure called in another thread", string sub () {
    code<int(int)> f = mod_adder(29);
    Queue q();
    background sub () { q.push(host_loop(f, N, 7)); }();
    return sprintf("%d", q.get());
});
run_case("another Program", string sub () {
    Program p(PO_NEW_STYLE);
    p.loadModule("CallRefClosureEntryModule");
    p.parse("int sub t(int n) { return mod_loop_closure(n, 7) + mod_apply(mod_adder(3), n, 9); }", "child");
    return sprintf("%d", p.callFunction("t", N));
});
run_case("another Program's closure", string sub () {
    Program p(PO_NEW_STYLE);
    p.parse("code<int(int)> sub mk(int k) { return int sub (int v) { return (v * 33 + k) & 65535; }; }", "child");
    code<int(int)> f = p.callFunction("mk", 31);
    return sprintf("%d", host_loop(f, N, 7));
});
run_case("deleted Program's closure", string sub () {
    code<int(int)> f;
    {
        Program p(PO_NEW_STYLE);
        p.parse("code<int(int)> sub mk(int k) { return int sub (int v) { return (v * 33 + k) & 65535; }; }",
            "child");
        f = p.callFunction("mk", 37);
        int before = host_call(f, 7);
        delete p;
        try {
            return sprintf("%d %y", before, host_call(f, 7));
        } catch (hash<ExceptionInfo> ex) {
            return sprintf("%d %s", before, ex.err);
        }
    }
});

# the sandbox: a Program with a sandbox manager that loads the module, closures handed between it and the script, a
# closure that the module's code makes for the sandboxed Program (it records the sandbox's provenance, so it takes the
# generic call path), closures called in Programs with parse restrictions, and a sandbox-bound closure (excluded by its
# class); the closures' bodies are context-independent and observe no restriction, so the results are the same in
# every case, but the paths must be those of the report
SandboxManager manager();
Program sandboxed(PO_NEW_STYLE);
sandboxed.setSandboxManager(manager);
sandboxed.loadModule("CallRefClosureEntryModule");
sandboxed.parse("int sub sb_loop(int n) { return mod_loop_closure(n, 7) + mod_apply(mod_adder(3), n, 9); }
int sub sb_apply(code<int(int)> f, int n) { return mod_apply(f, n, 7); }
code<int(int)> sub sb_closure() { return mod_adder(41); }
code<int(int)> sub sb_own_closure() { return int sub (int v) { return v + 1; }; }", "sandboxed");
run_case("sandboxed Program's module calls", string sub () {
    return sprintf("%d", sandboxed.callFunction("sb_loop", N));
});
run_case("script's module closure called in the sandboxed Program", string sub () {
    return sprintf("%d", sandboxed.callFunction("sb_apply", mod_adder(43), N));
});
run_case("sandboxed Program's module closure called by the script", string sub () {
    return sprintf("%d", host_loop(sandboxed.callFunction("sb_closure"), N, 7));
});
run_case("sandboxed Program's own closure called by the module", string sub () {
    return sprintf("%d", mod_apply(sandboxed.callFunction("sb_own_closure"), N, 7));
});
run_case("sandbox-bound module closure", string sub () {
    return sprintf("%d", host_loop(SandboxManager::bindCall(mod_adder(47)), N, 7));
});
Program restricted(PO_NEW_STYLE | PO_NO_FILESYSTEM);
restricted.setSandboxManager(manager);
restricted.loadModule("CallRefClosureEntryModule");
restricted.parse("int sub r_apply(code<int(int)> f, int n) { return mod_apply(f, n, 7); }", "restricted");
run_case("script's module closure called in a Program with parse restrictions", string sub () {
    return sprintf("%d", restricted.callFunction("r_apply", mod_adder(53), N));
});
Program restricted_threads(PO_NEW_STYLE | PO_NO_THREAD_CONTROL);
restricted_threads.setSandboxManager(manager);
restricted_threads.loadModule("CallRefClosureEntryModule");
restricted_threads.parse("int sub t_apply(code<int(int)> f, int n) { return mod_apply(f, n, 7); }",
    "restricted_threads");
run_case("script's module closure called in a Program without thread control", string sub () {
    return sprintf("%d", restricted_threads.callFunction("t_apply", mod_adder(59), N));
});
