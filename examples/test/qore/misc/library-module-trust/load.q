# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# fixture of library-module-trust.qtest (qore#6874, qore#8287): a Program with the given parse option imports a
# module and runs it; arguments:
# - the module (a name, or a path for a module that is not library code)
# - its namespace
# - the parse option of the importing Program (a constant name, or NONE)
# - the order: "first" (the restricted Program loads the module first), "trusted-first" (the unrestricted script
#   loads it first) or "runtime" (the restricted Program loads it at run time with load_module())
# - optionally the function of the namespace to call (default: run)
# - optionally "sandbox": the Program has a SandboxManager
# a module is loaded once in a process, so each case runs in a process of its own

%modern
%no-child-restrictions

sub main() {
    string mod = ARGV[0];
    string ns = ARGV[1];
    int po = {
        "PO_NO_FILESYSTEM": PO_NO_FILESYSTEM,
        "PO_NO_NETWORK": PO_NO_NETWORK,
        "PO_NO_DATABASE": PO_NO_DATABASE,
        "PO_NO_CLASS_DEFS": PO_NO_CLASS_DEFS,
        "NONE": 0,
    }{ARGV[2]};
    string order = ARGV[3];
    string func = ARGV[4] ?? "run";
    if (order == "trusted-first") {
        load_module(mod);
    }
    Program p(PO_NEW_STYLE | po);
    *SandboxManager sm;
    if (ARGV[5] == "sandbox") {
        sm = new SandboxManager();
        p.setSandboxManager(sm);
    }
    try {
        if (order == "runtime") {
            p.parse(sprintf("string sub f() { load_module(%y); return call_function(%y); }", mod, ns + "::" + func),
                "load");
        } else {
            p.parse(sprintf("%%requires %s\nstring sub f() { return %s::%s(); }", mod, ns, func), "load");
        }
        printf("result: %s\n", p.callFunction("f"));
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", ex.err, ex.desc);
    }
    printf("loaded: %y\n", exists get_module_hash(){ns});
}

main();
