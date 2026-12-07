#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints the answers of a function and a class that a host Program imported from a trusted Program (this script's
# Program) when code restricted from external information calls the host Program through its Program object, a lent
# Program call (qore#8782): the imports are host grants and answer for the Program that compiled them, while the host
# Program's own code answers as the borrower in the same call
# args: <sandboxed|restricted> <execution mode of the Programs or "default">

%modern

%prepend-module-path "${SCRIPT_DIR}"
%requires LentImportsModule

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string kind = ARGV[0] ?? "restricted";
string mode = ARGV[1] ?? "default";

#! the answers of the running code to the requests of information of the host: whether the caller may read external
#! information, and the result of a function of the external-information domain
string sub probe() {
    string h;
    try {
        h = gethostname().type();
    } catch (hash<ExceptionInfo> ex) {
        h = ex.err;
    }
    return sprintf("%y %s", SandboxManager::callerMayReadExternalInfo(), h);
}

# the trusted code that the host Program imports: it runs in this Program, which compiled it
string sub trusted_info() {
    return "trusted " + probe();
}

class TrustedInfo {
    static string staticInfo() {
        return "trusted " + probe();
    }

    string info() {
        return "trusted " + probe();
    }
}

#! the host Program's own code, which may read external information
const HostCode = "%new-style
string sub probe() {
    string h;
    try {
        h = gethostname().type();
    } catch (hash<ExceptionInfo> ex) {
        h = ex.err;
    }
    return sprintf(\"%y %s\", SandboxManager::callerMayReadExternalInfo(), h);
}
string sub own() { return \"own \" + probe(); }
# its own code calls the imported function in the same call
string sub own_calls_import() { return trusted_info(); }
string sub own_import_own() { return own() + \", \" + trusted_info() + \", \" + own(); }
string sub own_calls_static() { return TrustedInfo::staticInfo(); }
string sub own_calls_method() { TrustedInfo t(); return t.info(); }
# the host Program's own code makes references to the imported function by name in the call
string sub own_ref_import() { return get_call_reference(\"trusted_info\")(); }
string sub own_calls_module_import() { return module_info(); }
string sub own_calls_module_class() { return ImportedModuleInfo::staticInfo(); }
";

#! the borrower's code: each case through a method of the host Program's object
const CallerCode = "%new-style
string sub t(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
hash<auto> sub run(Program hp) {
    hash<auto> rv;
    rv.\"the host Program's own code\" = t(string sub () { return hp.callFunction(\"own\"); });
    rv.\"the imported function, called directly\" = t(string sub () { return hp.callFunction(\"trusted_info\"); });
    rv.\"the imported function, called by the host Program's code\" = t(string sub () {
        return hp.callFunction(\"own_calls_import\");
    });
    rv.\"own code, the imported function and own code in one call\" = t(string sub () {
        return hp.callFunction(\"own_import_own\");
    });
    rv.\"a static method of the imported class, called directly\" = t(string sub () {
        return hp.callStaticMethod(\"TrustedInfo\", \"staticInfo\");
    });
    rv.\"a static method of the imported class, called by the host Program's code\" = t(string sub () {
        return hp.callFunction(\"own_calls_static\");
    });
    rv.\"a method of the imported class, called by the host Program's code\" = t(string sub () {
        return hp.callFunction(\"own_calls_method\");
    });
    rv.\"a reference to the imported function from Program::getCallReference()\" = t(string sub () {
        return hp.getCallReference(\"trusted_info\")();
    });
    rv.\"a reference to the imported function from get_call_reference() in the host Program's code\" = t(
        string sub () { return hp.callFunction(\"own_ref_import\"); });
    rv.\"a reference to the imported function from get_call_reference() called by the borrower\" = t(
        string sub () { return hp.callFunction(\"get_call_reference\", \"trusted_info\")(); });
    rv.\"a function imported from a module, called directly\" = t(string sub () {
        return hp.callFunction(\"module_info\");
    });
    rv.\"a function imported from a module, called by the host Program's code\" = t(string sub () {
        return hp.callFunction(\"own_calls_module_import\");
    });
    rv.\"a static method of a class imported from a module, called directly\" = t(string sub () {
        return hp.callStaticMethod(\"ImportedModuleInfo\", \"staticInfo\");
    });
    rv.\"a static method of a class imported from a module, called by the host Program's code\" = t(string sub () {
        return hp.callFunction(\"own_calls_module_class\");
    });
    code mref;
    rv.\"a reference to the function imported from a module from get_call_reference(), in the call\" = t(
        string sub () { mref = hp.callFunction(\"get_call_reference\", \"module_info\"); return mref(); });
    rv.\"the same reference, called after the call\" = t(string sub () { return mref(); });
    return rv;
}
";

Program hp(PO_NEW_STYLE);
if (Modes{mode}) {
    hp.setExecMode(Modes{mode});
}
hp.importFunction("trusted_info");
hp.importClass("TrustedInfo");
LentImportsModule::importInto(hp);
hp.parse(HostCode, "hp");

Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
if (kind == "sandboxed") {
    p.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse(CallerCode, "caller");

# the host's own calls: no lent call
printf("host, the host Program's own code: %s\n", hp.callFunction("own"));
printf("host, the imported function: %s\n", hp.callFunction("trusted_info"));
printf("host, the function imported from a module: %s\n", hp.callFunction("module_info"));
hash<auto> rv = p.callFunction("run", hp);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("borrower, %s: %s\n", i.key, i.value);
}
