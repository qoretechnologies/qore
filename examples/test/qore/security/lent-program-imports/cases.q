#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints the answers of a function and a class that a host Program imported from a trusted Program (this script's
# Program) when code restricted from external information calls the host Program through its Program object, a lent
# Program call (qore#8782): the imports are host grants and answer for the Program that compiled them, while the host
# Program's own code answers as the borrower in the same call
# args: <sandboxed|restricted> <execution mode of the Programs or "default">

%modern
# a host Program that allows the debugger is created (ProgramControl::createEvalProgram())
%allow-debugger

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
# what the host Program's own code can be imported from it: a class, a global variable and a hashdecl
class HostClass { static string s() { return \"own-class \" + probe(); } }
our hash<auto> host_global = {\"a\": 1};
hashdecl HostHash { string a = \"x\"; }
# its own code imports its own function into another Program and calls it there
string sub own_imports_into(Program x) { x.importFunction(\"own\", \"own_h\"); return x.callFunction(\"own_h\"); }
# a public function, which a child Program inherits
public string sub pub_own() { return \"pub \" + probe(); }
# a class that is not public, which a public typedef of the root namespace names, and a public enum: a child Program
# inherits them also with PO_NO_USER_API
class HiddenInfo { string info() { return \"hidden \" + probe(); } }
public typedef HiddenInfoType = HiddenInfo;
public enum HostEnum { A = \"host-enum\" }
# its own code makes a child Program, which would inherit its public code, also with PO_NO_USER_API
string sub own_makes_child() { Program c(PO_NEW_STYLE); return c.callFunction(\"pub_own\"); }
string sub own_makes_child_no_user_api() {
    Program c(PO_NEW_STYLE | PO_NO_USER_API);
    try { return c.callFunction(\"pub_own\"); } catch (hash<ExceptionInfo> ex) { return \"child \" + ex.err; }
}
# its own code calls another host Program, which imports its own function into a Program of the borrower: a lent call
# of that Program in the call of this one
string sub nested_import(Program h2, Program x) { return h2.callFunction(\"own_imports_into\", x); }
";

#! the code of a host Program that allows the debugger: ProgramControl::createEvalProgram() makes a child of it that
#! inherits all of its code
const DebugHostCode = "%new-style
string sub dpriv() { return \"debug host private\"; }
string sub own_eval_child() {
    Program c = ProgramControl::getProgram().createEvalProgram(PO_NEW_STYLE);
    return c.callFunction(\"dpriv\");
}
";

#! the code of a second host Program, which the first one calls in a lent call of it
const Host2Code = "%new-style
string sub own() { return \"host2 own\"; }
string sub own_imports_into(Program x) { x.importFunction(\"own\", \"own_h2\"); return x.callFunction(\"own_h2\"); }
";

#! the borrower's code: each case through a method of the host Program's object
const CallerCode = "%new-style
string sub t(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
string sub borrower_own() { return \"borrower own\"; }
hash<auto> sub run(Program hp, Program h2, Program hd) {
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
    # an object of a class that the host Program imported, made by name in the call
    rv.\"create_object() of the imported class in the call\" = t(string sub () {
        object o = hp.callFunction(\"create_object\", \"TrustedInfo\");
        return o.info();
    });
    # imports from the host Program into a Program of the borrower, made in the call (qore#8782): each would give the
    # borrower the host Program's own code, answering for it outside of the call
    Program x1(PO_NEW_STYLE);
    rv.\"importFunction() of the host's function by name in the call\" = t(string sub () {
        hp.callFunction(\"call_object_method\", x1, \"importFunction\", \"own\", \"own2\");
        return x1.callFunction(\"own2\");
    });
    Program x2(PO_NEW_STYLE);
    rv.\"importFunction() with one argument by name in the call\" = t(string sub () {
        hp.callFunction(\"call_object_method\", x2, \"importFunction\", \"own\");
        return x2.callFunction(\"own\");
    });
    Program x3(PO_NEW_STYLE);
    rv.\"importFunction() through call_function_args() in the call\" = t(string sub () {
        hp.callFunction(\"call_function_args\", \"call_object_method\", (x3, \"importFunction\", \"own\", \"own3\"));
        return x3.callFunction(\"own3\");
    });
    Program x4(PO_NEW_STYLE);
    rv.\"importFunction() through a reference from get_call_reference() in the call, called after it\" = t(
        string sub () {
            code ref = hp.callFunction(\"get_call_reference\", \"call_object_method\");
            ref(x4, \"importFunction\", \"own\", \"own4\");
            return x4.callFunction(\"own4\");
        });
    Program x5(PO_NEW_STYLE);
    rv.\"importFunction() through a reference from Program::getCallReference()\" = t(string sub () {
        hp.getCallReference(\"call_object_method\")(x5, \"importFunction\", \"own\", \"own5\");
        return x5.callFunction(\"own5\");
    });
    Program x6(PO_NEW_STYLE);
    rv.\"importFunction() by the host Program's own code in the call\" = t(string sub () {
        return hp.callFunction(\"own_imports_into\", x6);
    });
    Program x7(PO_NEW_STYLE);
    rv.\"importClass() of the host's class by name in the call\" = t(string sub () {
        hp.callFunction(\"call_object_method\", x7, \"importClass\", \"HostClass\", \"HC2\");
        return x7.callStaticMethod(\"HC2\", \"s\");
    });
    Program x8(PO_NEW_STYLE);
    rv.\"importGlobalVariable() of the host's global by name in the call\" = t(string sub () {
        hp.callFunction(\"call_object_method\", x8, \"importGlobalVariable\", \"host_global\");
        return \"imported\";
    });
    Program x9(PO_NEW_STYLE);
    rv.\"importGlobalVariable() under another name by name in the call\" = t(string sub () {
        hp.callFunction(\"call_object_method\", x9, \"importGlobalVariable\", \"host_global\", \"hg2\");
        return \"imported\";
    });
    Program x10(PO_NEW_STYLE);
    rv.\"importHashDecl() of the host's hashdecl by name in the call\" = t(string sub () {
        hp.callFunction(\"call_object_method\", x10, \"importHashDecl\", \"HostHash\");
        return \"imported\";
    });
    # a child Program of the host Program, made in the call (qore#8782): it would inherit the host Program's public
    # code, which would answer for it outside of the call
    rv.\"create_object() of a child Program in the call\" = t(string sub () {
        Program c = hp.callFunction(\"create_object\", \"Program\", PO_NEW_STYLE);
        return c.callFunction(\"pub_own\");
    });
    rv.\"create_object() of a child Program with ParseOptions in the call\" = t(string sub () {
        Program c = hp.callFunction(\"create_object\", \"Program\", new ParseOptions(PO_NEW_STYLE));
        return c.callFunction(\"pub_own\");
    });
    rv.\"a child Program made by the host Program's own code in the call\" = t(string sub () {
        return hp.callFunction(\"own_makes_child\");
    });
    # a child with PO_NO_USER_API still inherits the typedefs and the enums of the host Program's root namespace: a
    # typedef can name a class that is not public, whose methods would answer for the host Program outside of the
    # call
    rv.\"create_object() of a child Program with PO_NO_USER_API that uses a typedef of the host in the call\" = t(
        string sub () {
            Program c = hp.callFunction(\"create_object\", \"Program\", PO_NEW_STYLE | PO_NO_USER_API);
            c.parse(\"string sub f() { HiddenInfoType i(); return i.info() + \\\" \\\" + HostEnum::A; }\", \"c\");
            return c.callFunction(\"f\");
        });
    rv.\"create_object() of a child Program with PO_NO_USER_API in the call\" = t(string sub () {
        Program c = hp.callFunction(\"create_object\", \"Program\", PO_NEW_STYLE | PO_NO_USER_API);
        try { return c.callFunction(\"pub_own\"); } catch (hash<ExceptionInfo> ex) { return \"child \" + ex.err; }
    });
    rv.\"a child Program with PO_NO_USER_API made by the host Program's own code in the call\" = t(string sub () {
        return hp.callFunction(\"own_makes_child_no_user_api\");
    });
    # an independent Program, which has no parent, is allowed
    rv.\"create_object() of an independent Program in the call\" = t(string sub () {
        Program c = hp.callFunction(\"create_object\", \"Program\", PO_NEW_STYLE, True);
        try { return c.callFunction(\"pub_own\"); } catch (hash<ExceptionInfo> ex) { return \"child \" + ex.err; }
    });
    # a child of the Program of a host Program that allows the debugger, which inherits all of its code
    rv.\"ProgramControl::createEvalProgram() of the host by name in the call\" = t(string sub () {
        object pc = hd.callFunction(\"call_static_method\", \"ProgramControl\", \"getProgram\");
        Program c = hd.callFunction(\"call_object_method\", pc, \"createEvalProgram\", PO_NEW_STYLE);
        return c.callFunction(\"dpriv\");
    });
    rv.\"ProgramControl::createEvalProgram() by the host Program's own code in the call\" = t(string sub () {
        return hd.callFunction(\"own_eval_child\");
    });
    # the borrower itself has no debugger, so it cannot make such a child outside of the call either
    rv.\"the borrower's own ProgramControl\" = t(string sub () {
        try {
            object pc = call_static_method(\"ProgramControl\", \"getProgram\");
            return pc.className();
        } catch (hash<ExceptionInfo> ex) {
            return sprintf(\"%s%s\", ex.err, ex.desc =~ /\\bDEBUGGER\\b/ ? \" (DEBUGGER)\" : \"\");
        }
    });
    # module code imports from its module's Program, which is not the Program of the call
    Program x12(PO_NEW_STYLE);
    rv.\"importFunction() by module code from its own Program in the call\" = t(string sub () {
        return hp.callFunction(\"module_imports_into\", x12);
    });
    # the host Program's code calls another host Program, which imports its own function in that nested lent call
    Program x13(PO_NEW_STYLE);
    rv.\"importFunction() by another host Program's code in a lent call of it in the call\" = t(string sub () {
        return hp.callFunction(\"nested_import\", h2, x13);
    });
    # the borrower's own import from its own Program is not a lent call
    Program x11(PO_NEW_STYLE);
    rv.\"importFunction() of the borrower's own function\" = t(string sub () {
        x11.importFunction(\"borrower_own\");
        return x11.callFunction(\"borrower_own\");
    });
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
# of the Programs that run the cases, only the debug host below allows the debugger (%allow-debugger of this script
# is inherited)
hp.disableParseOptions(PO_ALLOW_DEBUGGER);
hp.parse(HostCode, "hp");

Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
if (kind == "sandboxed") {
    p.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    p.setExecMode(Modes{mode});
}
# the borrower does not have the debugger
p.disableParseOptions(PO_ALLOW_DEBUGGER);
p.parse(CallerCode, "caller");

# the host's own calls: no lent call
printf("host, the host Program's own code: %s\n", hp.callFunction("own"));
printf("host, the imported function: %s\n", hp.callFunction("trusted_info"));
printf("host, the function imported from a module: %s\n", hp.callFunction("module_info"));
# the host Program's own import into another Program, not in a lent call: a host grant
Program hx(PO_NEW_STYLE);
printf("host, its own function imported by its own code: %s\n", hp.callFunction("own_imports_into", hx));
# the host Program's own children, not in a lent call
printf("host, a child Program made by its own code: %s\n", hp.callFunction("own_makes_child"));
Program h2(PO_NEW_STYLE);
if (Modes{mode}) {
    h2.setExecMode(Modes{mode});
}
h2.disableParseOptions(PO_ALLOW_DEBUGGER);
h2.parse(Host2Code, "h2");
Program hd(PO_NEW_STYLE | PO_ALLOW_DEBUGGER);
if (Modes{mode}) {
    hd.setExecMode(Modes{mode});
}
hd.parse(DebugHostCode, "hd");
printf("host, a child Program made by its own code with ProgramControl::createEvalProgram(): %s\n",
    hd.callFunction("own_eval_child"));
hash<auto> rv = p.callFunction("run", hp, h2, hd);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("borrower, %s: %s\n", i.key, i.value);
}
