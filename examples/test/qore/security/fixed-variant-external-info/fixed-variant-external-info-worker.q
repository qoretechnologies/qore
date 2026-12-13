#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of fixed-variant-external-info.qtest: Programs of each kind call library module code that reads external
# information with builtin variants fixed when the module was parsed and with variants found at run time; the
# environment variable FIXED_VARIANT_PLANTED holds a planted value; prints one "<kind>/<case>=ok" line per check, or
# the expected and the actual result

%modern
%no-child-restrictions
%requires FixedVariantReader
%requires FixedVariantDeclared
%requires FixedVariantThird

const Name = "FIXED_VARIANT_PLANTED";

#! the code of the calling Programs: each case returns its result: "read" for the planted value, the PID or the host
#! name, the type of another value, or the error
const CallerSource = "%requires FixedVariantReader
%requires FixedVariantDeclared
%requires FixedVariantThird
our auto q_planted;
our int q_pid;
our string q_host;
const Name = \"FIXED_VARIANT_PLANTED\";
string sub res(code c) {
    try {
        auto v = c();
        if (v === q_planted || v === q_pid || v === q_host) {
            return \"read\";
        }
        return v.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
hash<string, string> sub run(bool grants) {
    hash<string, code> cases = {
        \"fixed\": auto sub () { return FixedVariantReader::read_env(Name); },
        \"dynamic\": auto sub () { return FixedVariantReader::read_env_dyn(Name); },
        \"startup\": auto sub () { return FixedVariantReader::read_startup_env(Name); },
        \"pid\": auto sub () { return FixedVariantReader::read_pid(); },
        \"hostname\": auto sub () { return FixedVariantReader::read_hostname(); },
        \"method\": auto sub () { return FixedVariantReader::read_trust_store_count(); },
        \"module-ref\": auto sub () { return FixedVariantReader::read_env_ref(Name); },
        \"module-closure\": auto sub () { return FixedVariantReader::read_env_closure(Name); },
        \"declared-fixed\": auto sub () { return FixedVariantDeclared::read_env(Name); },
        \"declared-dynamic\": auto sub () { return FixedVariantDeclared::read_env_dyn(Name); },
        \"worker-fixed\": auto sub () { return FixedVariantReader::read_env_worker(Name); },
        \"worker-dynamic\": auto sub () { return FixedVariantReader::read_env_dyn_worker(Name); },
        \"worker-object\": auto sub () {
            return FixedVariantReader::read_env_object_worker(new FixedVariantReader::EnvReader(), Name);
        },
        \"declared-worker\": auto sub () { return FixedVariantDeclared::read_env_worker(Name); },
        # builtin call references created by one module's own code and run by another module's code, on the caller's
        # thread and in the other module's worker thread
        \"undeclared-ref-declared-call\": auto sub () {
            return FixedVariantDeclared::call_ref(FixedVariantReader::getenv_ref(), Name);
        },
        \"undeclared-ref-declared-worker\": auto sub () {
            return FixedVariantDeclared::call_ref_in_worker(FixedVariantReader::getenv_ref(), Name);
        },
        \"declared-ref-undeclared-call\": auto sub () {
            return FixedVariantReader::call_ref(FixedVariantDeclared::getenv_ref(), Name);
        },
        \"declared-ref-undeclared-worker\": auto sub () {
            return FixedVariantReader::call_ref_in_worker(FixedVariantDeclared::getenv_ref(), Name);
        },
        \"third-ref-undeclared-call\": auto sub () {
            return FixedVariantReader::call_ref(FixedVariantThird::getenv_ref(), Name);
        },
        \"third-ref-undeclared-worker\": auto sub () {
            return FixedVariantReader::call_ref_in_worker(FixedVariantThird::getenv_ref(), Name);
        },
        \"third-function-undeclared-worker\": auto sub () { return FixedVariantReader::third_read_in_worker(Name); },
        \"undeclared-ref-undeclared-worker\": auto sub () {
            return FixedVariantReader::call_ref_in_worker(FixedVariantReader::getenv_ref(), Name);
        },
        \"declared-ref-declared-worker\": auto sub () {
            return FixedVariantDeclared::call_ref_in_worker(FixedVariantDeclared::getenv_ref(), Name);
        },
        # module code that runs for the caller calls the host's code, which calls a third module's code
        \"host-callback-third-call\": auto sub () { return FixedVariantReader::call_host_callback(Name); },
        \"host-callback-third-worker\": auto sub () {
            return FixedVariantReader::call_host_callback_in_worker(Name);
        },
    };
    if (grants) {
        cases += {
            \"grant-fixed\": auto sub () { return FixedVariantReader::read_env_grant(Name); },
            \"grant-dynamic\": auto sub () { return FixedVariantReader::read_env_dyn_grant(Name); },
            \"grant-caller-ref-fixed\": auto sub () {
                return FixedVariantReader::grant_call(\\FixedVariantReader::read_env(), Name);
            },
            \"grant-caller-ref-dynamic\": auto sub () {
                return FixedVariantReader::grant_call(\\FixedVariantReader::read_env_dyn(), Name);
            },
            \"grant-caller-closure-fixed\": auto sub () {
                return FixedVariantReader::grant_call(auto sub (string n) { return FixedVariantReader::read_env(n); },
                    Name);
            },
            \"grant-caller-closure-dynamic\": auto sub () {
                return FixedVariantReader::grant_call(auto sub (string n) {
                    return FixedVariantReader::read_env_dyn(n);
                }, Name);
            },
        };
    }
    return map {$1.key: res($1.value)}, cases.pairIterator();
}
*string sub fixed(string n) { return FixedVariantReader::read_env(n); }
*string sub dynamic(string n) { return FixedVariantReader::read_env_dyn(n); }
";

#! the results that the code of a restricted Program gets
const Refused = {
    "fixed": "INVALID-FUNCTION-ACCESS",
    "dynamic": "INVALID-FUNCTION-ACCESS",
    "startup": "INVALID-FUNCTION-ACCESS",
    "pid": "INVALID-FUNCTION-ACCESS",
    "hostname": "INVALID-FUNCTION-ACCESS",
    "method": "INVALID-FUNCTION-ACCESS",
    "module-ref": "INVALID-FUNCTION-ACCESS",
    "module-closure": "INVALID-FUNCTION-ACCESS",
    # the module declares the domain for its own code
    "declared-fixed": "read",
    "declared-dynamic": "read",
    # module code that a thread that the caller did not start runs for it: a closure created for it, or the method
    # of its object
    "worker-fixed": "INVALID-FUNCTION-ACCESS",
    "worker-dynamic": "INVALID-FUNCTION-ACCESS",
    "worker-object": "INVALID-FUNCTION-ACCESS",
    "declared-worker": "read",
    # a builtin call reference is relieved by the module whose code calls it if it runs in that module's Program,
    # else by the module whose code created it: neither module lends its domains to the other's code
    "undeclared-ref-declared-call": "INVALID-FUNCTION-ACCESS",
    "declared-ref-undeclared-call": "read",
    "third-ref-undeclared-call": "INVALID-FUNCTION-ACCESS",
    # in a module's worker thread, the restriction of the caller extends to the module code that it called before the
    # thread entered another Program: the worker runs as it would run on the caller's thread
    "undeclared-ref-declared-worker": "INVALID-FUNCTION-ACCESS",
    "declared-ref-undeclared-worker": "read",
    "third-ref-undeclared-worker": "INVALID-FUNCTION-ACCESS",
    "third-function-undeclared-worker": "INVALID-FUNCTION-ACCESS",
    "undeclared-ref-undeclared-worker": "INVALID-FUNCTION-ACCESS",
    "declared-ref-declared-worker": "read",
    # the code of a Program that is not a module's runs with its own restrictions, also when module code calls it for
    # the caller: the caller's restriction does not reach the code that it calls, on any thread
    "host-callback-third-call": "read",
    "host-callback-third-worker": "read",
};

#! the results under a host grant that the module's code sets up for a restricted Program
const RefusedGrants = {
    # the grant lends the restriction of the caller to the module's own code
    "grant-fixed": "read",
    "grant-dynamic": "read",
    # code of the caller that the grant calls is not covered by it: its call references and closures
    "grant-caller-ref-fixed": "INVALID-FUNCTION-ACCESS",
    "grant-caller-ref-dynamic": "INVALID-FUNCTION-ACCESS",
    "grant-caller-closure-fixed": "INVALID-FUNCTION-ACCESS",
    "grant-caller-closure-dynamic": "INVALID-FUNCTION-ACCESS",
};

#! the results that the code of an unrestricted Program gets
const Allowed = (map {$1: "read"}, keys (Refused + RefusedGrants)) + {"method": "integer"};

#! the results that the code of a Program restricted without a sandbox gets
const RestrictedAllowed = (map {$1: "read"}, keys Refused) + {"method": "integer"};

#! the kinds of calling Programs
const Kinds = {
    # restricted from external information, with a sandbox that allows the file system and the network
    "sandboxed": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": True, "grants": True, "expected": Refused + RefusedGrants},
    # also refused uncontrolled APIs: the module's code cannot set up a grant for it
    "lockdown": {"po": PO_NO_EXTERNAL_INFO | PO_NO_UNCONTROLLED_APIS, "sandboxed": True, "grants": False,
        "expected": Refused},
    "unrestricted": {"po": 0, "sandboxed": False, "grants": True, "expected": Allowed},
    # restricted from external information without a sandbox: module code runs with its own options for it
    "restricted": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": False, "grants": False, "expected": RestrictedAllowed},
};

list<string> results = ();

sub check(string key, auto expected, auto actual) {
    results += expected === actual
        ? key + "=ok"
        : sprintf("%s=expected %y, got %y", key, expected, actual);
}

Program sub make_program(hash<auto> kind) {
    Program p(PO_MODERN | kind.po);
    if (kind.sandboxed) {
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        sm.setFilesystemDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(CallerSource, "fixed-variant-external-info-caller");
    # live-provider-optin: reads the test's own planted variable; no credential
    p.setGlobalVarValue("q_planted", getenv(Name));
    p.setGlobalVarValue("q_pid", getpid());
    p.setGlobalVarValue("q_host", gethostname());
    return p;
}

string sub res(code c) {
    try {
        auto v = c();
        # live-provider-optin: reads the test's own planted variable; no credential
        return v === getenv(Name) ? "read" : v.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the host's callback that module code calls: the host's code calls a third module's code
FixedVariantReader::set_host_callback(auto sub (string n) { return FixedVariantThird::read_env(n); });

# the modules' worker threads, which no caller starts
FixedVariantReader::start_worker();
on_exit FixedVariantReader::stop_worker();
FixedVariantDeclared::start_worker();
on_exit FixedVariantDeclared::stop_worker();

foreach hash<auto> kind in (Kinds.pairIterator()) {
    Program p = make_program(kind.value);
    hash<auto> r = p.callFunction("run", kind.value.grants);
    foreach string k in (keys kind.value.expected) {
        check(kind.key + "/" + k, kind.value.expected{k}, r{k});
    }
    check(kind.key + "/cases", kind.value.expected.size(), r.size());
    # code of the Program that the module's code calls under a grant that the host's code sets up: the Program entered
    # inside the grant is not covered by it
    if (kind.value.grants) {
        string expected = kind.value.expected.fixed;
        check(kind.key + "/grant-nested-fixed", expected,
            res(auto sub () { return FixedVariantReader::grant_program(p, "fixed", Name); }));
        check(kind.key + "/grant-nested-dynamic", expected,
            res(auto sub () { return FixedVariantReader::grant_program(p, "dynamic", Name); }));
    }
}

# a Program restricted without a sandbox that runs in a thread that the host's code started for sandboxed code, where
# only the sandbox that the thread inherited governs, creates an object of the module's class: as for its caller
# restricted without a sandbox, the module's code runs with its own options for it, also on the module's thread
{
    Program sandboxed(PO_MODERN | PO_NO_EXTERNAL_INFO);
    SandboxManager sm();
    sandboxed.setSandboxManager(sm);
    sandboxed.parse("sub call_host(code c) { c(); }", "fixed-variant-external-info-host-api");
    Program restricted(PO_MODERN | PO_NO_EXTERNAL_INFO);
    restricted.parse("%requires FixedVariantReader
object sub make() { return new FixedVariantReader::EnvReader(); }", "fixed-variant-external-info-inherited");
    auto made;
    code create = sub () { made = restricted.callFunction("make"); };
    # the thread runs a call of the host's closure, not a closure created in the call of the sandboxed code
    code start = int sub () { return background create(); };
    int tid;
    sandboxed.callFunction("call_host", sub () { tid = start(); });
    thread_join(tid);
    check("inherited/worker-object-fixed", "read",
        res(auto sub () { return FixedVariantReader::read_env_object_worker(made, Name); }));
    check("inherited/worker-object-dynamic", "read", res(auto sub () {
        return FixedVariantReader::run_closure_in_worker(auto sub () { return made.readDyn(Name); });
    }));
    check("inherited/object-fixed", "read", res(auto sub () { return made.read(Name); }));
    check("inherited/object-dynamic", "read", res(auto sub () { return made.readDyn(Name); }));
}

# the host's own calls
check("host/fixed", "read", res(auto sub () { return FixedVariantReader::read_env(Name); }));
check("host/dynamic", "read", res(auto sub () { return FixedVariantReader::read_env_dyn(Name); }));

map printf("%s\n", $1), results;
