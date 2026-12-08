# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The child of DataProviderSandboxFactoryLoad.qtest's moduleLoadRoutesRefusedTest() (qore#9062): every public route
# of the DataProvider, ProviderIndexUtil and ConnectionProvider modules that loads a module for its caller is called
# by sandboxed code of every kind, and the modules loaded by each call are recorded; then trusted code makes the same
# calls as a control.  The test appends this file to the parse directives and sandboxHarnessHelper()

#! the sandbox kinds
const Kinds = (
    "default",
    "uncontrolled",
    "code-safety",
    "sandbox+po-no-proc",
    "sandbox+po-no-modules",
    "system-policy-cap",
    "call-with-system-policy",
    "sandbox-provenance",
    "background-thread",
);

#! the probes: "code" for sandboxed code, "dyn" instead of it for code restricted from PROCESS_CONTROL (which may not
#! parse a direct call of a PROCESS_CONTROL method), and "cap" for the host's closure that a capability runs
list<hash<auto>> probes = (
    # qore#9062 B1: one public call loaded any module for a sandbox
    {
        "name": "tryLoadModule",
        "code": "return ProviderIndexUtil::tryLoadModule('SbxIdxFixtureMod');",
        "dyn": "return call_static_method('ProviderIndexUtil::ProviderIndexUtil', 'tryLoadModule', "
            "'SbxIdxFixtureMod');",
        "cap": auto sub () { return ProviderIndexUtil::tryLoadModule("SbxIdxFixtureMod"); },
    },
    # B1: the bulk load of every factory module
    {
        "name": "tryLoadModule-bulk",
        "code": "hash<string, int> rv = {'loaded': 0, 'refused': 0, 'other': 0}; "
            "foreach string m in (DataProvider::FactoryModuleList) { "
            "try { ++rv{ProviderIndexUtil::tryLoadModule(m) ? 'loaded' : 'other'}; } "
            "catch (hash<ExceptionInfo> ex) { "
            "++rv{ex.err == 'PROVIDER-INDEX-REGISTRATION-DENIED' ? 'refused' : 'other'}; } } return rv;",
        "dyn": "hash<string, int> rv = {'loaded': 0, 'refused': 0, 'other': 0}; "
            "foreach string m in (DataProvider::FactoryModuleList) { "
            "try { ++rv{call_static_method('ProviderIndexUtil::ProviderIndexUtil', 'tryLoadModule', m) "
            "? 'loaded' : 'other'}; } "
            "catch (hash<ExceptionInfo> ex) { "
            "++rv{ex.err == 'INVALID-FUNCTION-ACCESS' ? 'refused' : 'other'}; } } return rv;",
        "cap": auto sub () {
            hash<string, int> rv = {"loaded": 0, "refused": 0, "other": 0};
            foreach string m in (DataProvider::FactoryModuleList) {
                try {
                    ++rv{ProviderIndexUtil::tryLoadModule(m) ? "loaded" : "other"};
                } catch (hash<ExceptionInfo> ex) {
                    ++rv{ex.err == "PROVIDER-INDEX-REGISTRATION-DENIED" ? "refused" : "other"};
                }
            }
            return rv;
        },
    },
);

list<hash<auto>> rows = ();
foreach string kind in (Kinds) {
    foreach hash<auto> probe in (probes) {
        list<string> before = sort(keys get_module_hash());
        string code_str = (kind == "sandbox+po-no-proc" && probe.dyn) ? probe.dyn : probe.code;
        hash<auto> res = invokeInSandbox(kind, code_str, probe.cap);
        list<string> after = sort(keys get_module_hash());
        rows += {
            "kind": kind,
            "probe": probe.name,
            "new_mods": (map $1, after, !inlist($1, before)) ?? (),
            "res": res,
        };
    }
}

# the controls: trusted code loads the module on demand, as before qore#9062
hash<auto> controls;
{
    bool before = get_module_hash().hasKey("SbxIdxFixtureMod");
    bool loaded = ProviderIndexUtil::tryLoadModule("SbxIdxFixtureMod");
    controls.tryLoadModule = {
        "before": before,
        "rv": loaded,
        "after": get_module_hash().hasKey("SbxIdxFixtureMod"),
    };
}

printf("%s\n", make_json({"rows": rows, "factory_modules": DataProvider::FactoryModuleList.size(),
    "controls": controls}));
