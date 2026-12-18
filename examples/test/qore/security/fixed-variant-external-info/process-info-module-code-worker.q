#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of process-info-module-code.qtest: Programs of each kind call library module code that reads and writes
# the process-information variables of its Program (ENV, ARGV, QORE_ARGV); the environment variable
# FIXED_VARIANT_PLANTED holds a planted value; prints one "<kind>/<case>=ok" line per check, or the expected and the
# actual result

%modern
%no-child-restrictions
%requires ProcessInfoReader
%requires ProcessInfoDeclared
%requires FixedVariantReader

const Name = "FIXED_VARIANT_PLANTED";

#! the code of the calling Programs: each case returns its result: "read" for the planted value, a string that the
#! module's code returns, the type of another value, or the error
const CallerSource = "%requires ProcessInfoReader
%requires ProcessInfoDeclared
%requires FixedVariantReader
our auto q_planted;
const Name = \"FIXED_VARIANT_PLANTED\";
string sub res(code c) {
    try {
        auto v = c();
        if (v === q_planted) {
            return \"read\";
        }
        return v.typeCode() == NT_STRING ? v : v.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
hash<string, string> sub run(bool grants) {
    hash<string, code> cases = {
        \"env\": auto sub () { return ProcessInfoReader::env_read(Name); },
        \"info-size\": auto sub () { return ProcessInfoReader::info_size(); },
        \"env-write\": auto sub () { return ProcessInfoReader::env_write(); },
        \"argv-write\": auto sub () { return ProcessInfoReader::argv_write(); },
        \"env-remove-key\": auto sub () { return ProcessInfoReader::env_remove_key(); },
        \"argv-remove-var\": auto sub () { return ProcessInfoReader::argv_remove_var(); },
        \"env-reference\": auto sub () { return ProcessInfoReader::env_reference(); },
        \"env-untyped-reference\": auto sub () { return ProcessInfoReader::env_untyped_reference(); },
        \"env-reference-write\": auto sub () { return ProcessInfoReader::env_reference_write(); },
        \"declared-env\": auto sub () { return ProcessInfoDeclared::env_read(Name); },
        \"declared-env-write\": auto sub () { return ProcessInfoDeclared::env_write(); },
        \"worker-env\": auto sub () { return FixedVariantReader::read_env_var_worker(Name); },
        # the Program's own code writes its own variables and reads back what it wrote
        \"own-env\": auto sub () {
            ENV.FIXED_VARIANT_OWN = \"own\";
            on_exit remove ENV.FIXED_VARIANT_OWN;
            return ENV.FIXED_VARIANT_OWN;
        },
        \"own-argv\": auto sub () {
            *list<string> old = ARGV;
            on_exit ARGV = old;
            ARGV = (\"own\",);
            return ARGV[0];
        },
    };
    if (grants) {
        cases += {
            \"grant-env\": auto sub () { return ProcessInfoReader::env_grant(Name); },
            \"grant-caller-ref-env\": auto sub () {
                return ProcessInfoReader::grant_call(\\ProcessInfoReader::env_read(), Name);
            },
            \"grant-caller-closure-env\": auto sub () {
                return ProcessInfoReader::grant_call(auto sub (string n) { return ProcessInfoReader::env_read(n); },
                    Name);
            },
        };
    }
    return map {$1.key: res($1.value)}, cases.pairIterator();
}
*string sub env(string n) { return ProcessInfoReader::env_read(n); }
";

#! the results that the code of a restricted Program gets
const Refused = {
    # read as in a Program restricted from external information
    "env": "nothing",
    "info-size": "ENV:empty QORE_ARGV:empty",
    "env-write": "SANDBOX-ACCESS-ERROR",
    "argv-write": "SANDBOX-ACCESS-ERROR",
    "env-remove-key": "SANDBOX-ACCESS-ERROR",
    "argv-remove-var": "SANDBOX-ACCESS-ERROR",
    "env-reference": "SANDBOX-ACCESS-ERROR",
    # read through an untyped reference as directly; written through it as directly
    "env-untyped-reference": "empty",
    "env-reference-write": "SANDBOX-ACCESS-ERROR",
    # the module declares the domain for its own code
    "declared-env": "read",
    "declared-env-write": "written",
    # module code that a thread that the caller did not start runs for it: a closure created for it
    "worker-env": "nothing",
    # the variables of a Program restricted from external information hold what its own code assigned to them
    "own-env": "own",
    "own-argv": "own",
};

#! the results under a host grant that the module's code sets up for a restricted Program
const RefusedGrants = {
    # the grant lends the restriction of the caller to the module's own code
    "grant-env": "read",
    # code of the caller that the grant calls is not covered by it: its call references and closures
    "grant-caller-ref-env": "nothing",
    "grant-caller-closure-env": "nothing",
};

#! the results that the code of an unrestricted Program gets
const Allowed = {
    "env": "read",
    "info-size": "ENV:set QORE_ARGV:set",
    "env-write": "written",
    "argv-write": "written",
    "env-remove-key": "removed",
    "argv-remove-var": "removed",
    "env-reference": "set",
    "env-untyped-reference": "set",
    "env-reference-write": "written",
    "declared-env": "read",
    "declared-env-write": "written",
    "worker-env": "read",
    "own-env": "own",
    "own-argv": "own",
    "grant-env": "read",
    "grant-caller-ref-env": "read",
    "grant-caller-closure-env": "read",
};

#! the kinds of calling Programs
const Kinds = {
    # restricted from external information, with a sandbox that allows the file system and the network
    "sandboxed": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": True, "grants": True, "expected": Refused + RefusedGrants},
    # also refused uncontrolled APIs: the module's code cannot set up a grant for it
    "lockdown": {"po": PO_NO_EXTERNAL_INFO | PO_NO_UNCONTROLLED_APIS, "sandboxed": True, "grants": False,
        "expected": Refused},
    "unrestricted": {"po": 0, "sandboxed": False, "grants": True, "expected": Allowed},
    # restricted from external information without a sandbox: module code runs with its own options for it
    "restricted": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": False, "grants": False,
        "expected": Allowed - keys RefusedGrants},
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
    p.parse(CallerSource, "process-info-module-code-caller");
    # live-provider-optin: reads the test's own planted variable; no credential
    p.setGlobalVarValue("q_planted", ENV{Name});
    return p;
}

string sub res(code c) {
    try {
        auto v = c();
        # live-provider-optin: reads the test's own planted variable; no credential
        return v === ENV{Name} ? "read" : v.type();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the worker thread of FixedVariantReader, which no caller starts
FixedVariantReader::start_worker();
on_exit FixedVariantReader::stop_worker();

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
        check(kind.key + "/grant-nested-env", kind.value.expected.env == "read" ? "read" : "nothing",
            res(auto sub () { return ProcessInfoReader::grant_program(p, "env", Name); }));
    }
}

# the host's own calls
check("host/env", "read", res(auto sub () { return ProcessInfoReader::env_read(Name); }));
check("host/env-reference", "string", res(auto sub () { return ProcessInfoReader::env_reference(); }));

map printf("%s\n", $1), results;
