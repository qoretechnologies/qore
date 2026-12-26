#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of elevated-call-arguments-compiled.qtest: prints what the arguments, the default values and the code of
# elevated calls may do, called by sandboxed code; the argument is a file that the sandbox does not allow to be read

%modern
%no-child-restrictions

%exec-class ElevatedCallArgumentsWorker

our string input_path;
our list<string> events;

string sub probe(string name) {
    string rv;
    try {
        ReadOnlyFile f(input_path);
        rv = "allowed";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err == "FILESYSTEM-ACCESS-DENIED" ? "refused" : ex.err;
    }
    events += name + " " + rv;
    return rv;
}

hashdecl Record {
    string value = probe("initializer");
    int id = 0;
}

int sub count_records(list<hash<Record>> l) {
    probe("body");
    return l.size();
}

int sub with_default(list<hash<Record>> l, string s = probe("default")) {
    probe("body");
    return l.size();
}

int sub overloaded(list<hash<Record>> l) {
    probe("body");
    return l.size();
}

int sub overloaded(int i) {
    probe("body");
    return -1;
}

int sub count_all<T>(list<T> l) {
    probe("body");
    return l.size();
}

int sub change_reference(reference<list<hash<Record>>> r) {
    probe("body");
    r += <Record>{"value": "x", "id": 2};
    return r.size();
}

class Api {
    int method(list<hash<Record>> l) {
        probe("body");
        return l.size();
    }

    static int staticMethod(list<hash<Record>> l) {
        probe("body");
        return l.size();
    }

    code getClosure() {
        return int sub (list<hash<Record>> l) {
            probe("body");
            return l.size() + self.getZero();
        };
    }

    int getZero() {
        return 0;
    }
}

class ElevatedCallArgumentsWorker {
    public {
        const Tenant = "%modern
auto sub call(code c) { return c(({'id': 1},)); }
auto sub call_named(code c) { return c(l: ({'id': 1},)); }
auto sub call_function_with(code c) { return call_function(c, ({'id': 1},)); }
auto sub call_host(code host, code c) { return host(c, ({'id': 1},)); }
class TenantIterator inherits AbstractIterator {
    public { int next_calls = 0; }
    bool next() { return ++next_calls == 1; }
    bool valid() { return next_calls == 1; }
    auto getValue() { return ({'id': 1},); }
}
auto sub call_iterator(code c) { TenantIterator i(); return c(i) * 10 + i.next_calls; }
auto sub call_builtin_iterator(code c) { return c((({'id': 1},),).iterator()); }
auto sub call_reference(code c) { auto l = ({'id': 1},); return c(\\l); }
";
    }

    private {
        Program tenant(PO_NEW_STYLE);
    }

    constructor() {
        input_path = ARGV[0];
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(False);
        tenant.setSandboxManager(sm);
        tenant.parse(Tenant, "tenant");
        Api api();
        hash<string, code> callbacks = {
            "function": \count_records(),
            "default value": \with_default(),
            "overload": \overloaded(),
            "generic function": \count_all(),
            "method": \api.method(),
            "static method": \Api::staticMethod(),
            "closure": int sub (list<hash<Record>> l) { probe("body"); return l.size(); },
            "closure of an object": api.getClosure(),
        };
        code host = auto sub (code c, auto arg) { return c(arg); };
        foreach hash<auto> i in (callbacks.pairIterator()) {
            hash<string, code> operations = {
                "system policy": SandboxManager::createSystemPolicyCall(i.value),
                "trusted build": SandboxManager::createTrustedBuildCall(i.value),
            };
            foreach hash<auto> op in (operations.pairIterator()) {
                foreach string how in ("call", "call_named", "call_function_with") {
                    run(sprintf("%s: %s: %s", i.key, op.key, how), how, (op.value,));
                }
                run(sprintf("%s: %s: call_host", i.key, op.key), "call_host", (host, op.value));
            }
            code c = i.value;
            run(i.key + ": callWithSystemPolicy(): call", "call", (auto sub (auto arg) {
                return SandboxManager::callWithSystemPolicy(c, (arg,));
            },));
        }
        run("reference: system policy", "call_reference",
            (SandboxManager::createSystemPolicyCall(\change_reference()),));
        run("reference: trusted build", "call_reference",
            (SandboxManager::createTrustedBuildCall(\change_reference()),));
        # the list parameter of a closure makes a list of an iterator
        code c = int sub (list<list<hash<Record>>> l) { probe("body"); return l.size(); };
        foreach string how in ("call_iterator", "call_builtin_iterator") {
            run(how + ": system policy", how, (SandboxManager::createSystemPolicyCall(c),));
            run(how + ": trusted build", how, (SandboxManager::createTrustedBuildCall(c),));
            run(how + ": callWithSystemPolicy()", how, (auto sub (auto arg) {
                return SandboxManager::callWithSystemPolicy(c, (arg,));
            },));
        }
    }

    #! repeats the call, as the caches of call sites are used after the first one
    private run(string label, string func, list<auto> args) {
        hash<string, bool> results;
        for (int i = 0; i < 20; ++i) {
            events = ();
            auto rv = tenant.callFunctionArgs(func, args);
            results{sprintf("%y: %s", rv, foldl $1 + ", " + $2, events)} = True;
        }
        printf("%s: %s\n", label, foldl $1 + " | " + $2, keys results);
    }
}
