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

    # a closure and a background thread that a static method of the imported class makes: they are code of this
    # Program, which compiled them, and answer for it also after the call that made them
    static code closure() {
        return string sub () { return "trusted closure " + probe(); };
    }

    static nothing thread(Queue q) {
        background q.push("trusted thread " + probe());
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
hash<auto> sub host_global_value() { return host_global; }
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
%requires LineCoverage
string sub dpriv() { return \"debug host private\"; }
string sub own_eval_child() {
    Program c = ProgramControl::getProgram().createEvalProgram(PO_NEW_STYLE);
    return c.callFunction(\"dpriv\");
}
# its own code makes a breakpoint
string sub own_breakpoint() { Breakpoint b(); return b.className(); }
# its own debugger and its own code that makes it
class HostDebug inherits DebugProgram {
    nothing onAttach(ProgramControl program, reference run_state, reference run_to_statement_id) {}
    nothing onDetach(ProgramControl program, reference run_state, reference run_to_statement_id) {}
    nothing onStep(ProgramControl program, int block_statement_id, *int statement_id, *int breakpoint_id,
        reference flow, reference run_state, reference run_to_statement_id) {}
    nothing onFunctionEnter(ProgramControl program, int statement_id, reference run_state,
        reference run_to_statement_id) {}
    nothing onFunctionExit(ProgramControl program, int statement_id, reference return_value, reference run_state,
        reference run_to_statement_id) {}
    nothing onException(ProgramControl program, int statement_id, hash exception, reference dismiss,
        reference run_state, reference run_to_statement_id) {}
    nothing onExit(ProgramControl program, int statement_id, reference return_value, reference run_state,
        reference run_to_statement_id) {}
}
string sub own_debug_program() { HostDebug d(); return d.className(); }
# its own code makes the debugger of a module (a subclass of DebugProgram), which would outlive the call
string sub own_module_debugger() { LineCoverage::Recorder r(); return r.className(); }
# its own code loads a module, whose initialization is not a call by this Program, and gives what the debugger's
# operations gave in it
string sub load_module_path(string path) {
    load_module(path);
    return sprintf(\"loaded, %y\", call_function(\"LentInitModule::results\"));
}
string sub all_programs() { return ProgramControl::getAllPrograms() ? \"Programs listed\" : \"no Programs\"; }
auto sub call_it(code c) { return c(); }
# its own code calls another host Program that allows the debugger, which gets the ProgramControl of every Program in
# that nested lent call (whose record has the borrower of the outer call)
string sub nested_all_programs(Program h) {
    list<object> l = h.callFunction(\"call_static_method\", \"ProgramControl\", \"getAllPrograms\");
    return l ? \"Programs listed\" : \"no Programs\";
}
";

#! the code of a Program restricted from external information that allows the debugger: its closure, called by the
#! debug host's code in a lent call of it, makes a nested lent call of another debug host with itself as the borrower
const DebugBorrowerCode = "%new-style
code sub mk(Program h) { return string sub () { return h.callFunction(\"all_programs\"); }; }
";

#! the code of a second host Program, which the first one calls in a lent call of it
const Host2Code = "%new-style
string sub own() { return \"host2 own\"; }
string sub own_imports_into(Program x) { x.importFunction(\"own\", \"own_h2\"); return x.callFunction(\"own_h2\"); }
";

#! the borrower's code: each case through a method of the host Program's object
const CallerCode = "%new-style
string sub t(code c) { try { return c(); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
# the same, with the functional domain of an INVALID-FUNCTION-ACCESS refusal when it is DEBUGGER
string sub td(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s%s\", ex.err, ex.desc =~ /functional domain: DEBUGGER\\b/ ? \" (DEBUGGER)\" : \"\");
    }
}
string sub borrower_own() { return \"borrower own\"; }
# a call of a Program that a debugger debugs
string sub call_f(Program h) { return t(string sub () { return h.callFunction(\"f\"); }); }
# a module loaded by the code of a host Program in its call
string sub load_in(Program h, string path) {
    return t(string sub () { return h.callFunction(\"load_module_path\", path); });
}
# The rows and the rules that they guard (qore#8782):
# - the host Program's own code, the imports, module code: the answers of lent calls (qore#7678, qore#8690)
# - importFunction(), importClass(), importGlobalVariable(), importHashDecl(): no import from the Program of the call
# - create_object() of Program, a child by the host's own code: no child Program of the Program of the call
# - the DEBUGGER domain of the host's code (ProgramControl, Breakpoint and DebugProgram, their constructors, and the
#   debugger functions) is decided for every borrower of the lent calls on the stack, and a borrower that allows the
#   debugger gets no operation that gives code, data or control of any Program (run_debugger())
hash<auto> sub run(Program hp, Program h2, Program hd, Program hd2, int root_id, int bp_id, object bp, code xc) {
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
    # a child of the Program of a host Program that allows the debugger, which inherits all of its code: the
    # debugger of the host Program's code is decided for the borrower, which does not have it
    rv.\"ProgramControl::createEvalProgram() of the host by name in the call\" = td(string sub () {
        object pc = hd.callFunction(\"call_static_method\", \"ProgramControl\", \"getProgram\");
        Program c = hd.callFunction(\"call_object_method\", pc, \"createEvalProgram\", PO_NEW_STYLE);
        return c.callFunction(\"dpriv\");
    });
    rv.\"ProgramControl::createEvalProgram() by the host Program's own code in the call\" = td(string sub () {
        return hd.callFunction(\"own_eval_child\");
    });
    # the ProgramControl of another Program, from the debugger of the host Program in its call: a child of a host
    # Program without the debugger, or of the root script, would run their code with their rights outside of any call
    rv.\"ProgramControl::resolveProgramId() of another host and createEvalProgram() in the debug host's call\" = td(
        string sub () {
            object pc = hd.callFunction(\"call_static_method\", \"ProgramControl\", \"resolveProgramId\",
                hp.getProgramId());
            Program c = hd.callFunction(\"call_object_method\", pc, \"createEvalProgram\", PO_NEW_STYLE);
            return c.callFunction(\"own\");
        });
    rv.\"ProgramControl::resolveProgramId() of the root script and createEvalProgram() in the debug host's call\" =
        td(string sub () {
            object pc = hd.callFunction(\"call_static_method\", \"ProgramControl\", \"resolveProgramId\", root_id);
            Program c = hd.callFunction(\"call_object_method\", pc, \"createEvalProgram\", PO_NEW_STYLE);
            return c.callFunction(\"trusted_info\");
        });
    rv.\"ProgramControl::getAllPrograms() in the debug host's call\" = td(string sub () {
        list<object> l = hd.callFunction(\"call_static_method\", \"ProgramControl\", \"getAllPrograms\");
        return sprintf(\"%d Programs\", l.size());
    });
    rv.\"ProgramControl::setGlobalVarValue() of another host's global in the debug host's call\" = td(
        string sub () {
            object pc = hd.callFunction(\"call_static_method\", \"ProgramControl\", \"resolveProgramId\",
                hp.getProgramId());
            hd.callFunction(\"call_object_method\", pc, \"setGlobalVarValue\", \"host_global\", {\"a\": 2});
            return \"set\";
        });
    # the debugger builtins outside of ProgramControl, by name in the debug host's call
    rv.\"get_thread_vars() in the debug host's call\" = td(string sub () {
        return sprintf(\"%d frames\", hd.callFunction(\"get_thread_vars\").size());
    });
    rv.\"get_local_vars() in the debug host's call\" = td(string sub () {
        return sprintf(\"%d locals\", hd.callFunction(\"get_local_vars\", 0).size());
    });
    rv.\"set_local_var_value() in the debug host's call\" = td(string sub () {
        hd.callFunction(\"set_local_var_value\", 0, \"rv\", NOTHING);
        return \"set\";
    });
    rv.\"set_thread_var_value() in the debug host's call\" = td(string sub () {
        hd.callFunction(\"set_thread_var_value\", \"rv\", NOTHING);
        return \"set\";
    });
    rv.\"Program::getThreadVars() of another host in the debug host's call\" = td(string sub () {
        hash<auto> h = hd.callFunction(\"call_object_method\", hp, \"getThreadVars\");
        return sprintf(\"%d frames\", h.size());
    });
    rv.\"Program::setThreadVarValue() of another host in the debug host's call\" = td(string sub () {
        hd.callFunction(\"call_object_method\", hp, \"setThreadVarValue\", \"x\", 1);
        return \"set\";
    });
    # the classes of the DEBUGGER domain: a breakpoint made or found in the debug host's call
    rv.\"create_object() of Breakpoint in the debug host's call\" = td(string sub () {
        object b = hd.callFunction(\"create_object\", \"Breakpoint\");
        return b.className();
    });
    rv.\"a Breakpoint made by the debug host's own code in its call\" = td(string sub () {
        return hd.callFunction(\"own_breakpoint\");
    });
    rv.\"Breakpoint::resolveBreakpointId() of the root script's breakpoint in the debug host's call\" = td(
        string sub () {
            object b = hd.callFunction(\"call_static_method\", \"Breakpoint\", \"resolveBreakpointId\", bp_id);
            return b.className();
        });
    rv.\"a DebugProgram made by the debug host's own code in its call\" = td(string sub () {
        return hd.callFunction(\"own_debug_program\");
    });
    # the debugger of a module, whose builtin base constructor runs as module code: made by name and by the host's
    # own code in the call, it would attach to any Program after the call
    rv.\"create_object() of a module's DebugProgram subclass in the debug host's call\" = td(string sub () {
        object r = hd.callFunction(\"create_object\", \"LineCoverage::Recorder\");
        return r.className();
    });
    rv.\"a module's DebugProgram subclass made by the debug host's own code in its call\" = td(string sub () {
        return hd.callFunction(\"own_module_debugger\");
    });
    # a nested lent call whose borrower (the debug host) allows the debugger, in a call whose borrower does not
    rv.\"ProgramControl::getAllPrograms() in a debug host's call nested in the debug host's call\" = td(
        string sub () { return hd.callFunction(\"nested_all_programs\", hd2); });
    # the nested lent call of a borrower that allows the debugger, made in this borrower's call of the debug host
    rv.\"ProgramControl::getAllPrograms() in a debugging borrower's call nested in the debug host's call\" = td(
        string sub () { return hd.callFunction(\"call_it\", xc); });
    # thread initialization code set by the borrower with a reference made by name in the call: the reference
    # carries the record of the call, also in a thread that the init code runs in after the call
    Program x14(PO_NEW_STYLE);
    x14.parse(\"int sub go() { return background usleep(1); }\", \"x14\");
    rv.\"Program::setThreadInit() with a reference made by name in the call, run after the call\" = t(
        string sub () {
            code ref = hp.callFunction(\"get_call_reference\", \"own\");
            Queue q();
            x14.setThreadInit(sub () { q.push(ref()); });
            x14.callFunction(\"go\");
            return q.get(60000);
        });
    # a closure and a background thread made by a static method of the imported class in the call: code of the
    # Program that compiled the class, a host grant (decision C of design/lent-program-calls.md)
    rv.\"a closure made by a static method of the imported class in the call, called after it\" = t(string sub () {
        code c = hp.callStaticMethod(\"TrustedInfo\", \"closure\");
        return c();
    });
    rv.\"a background thread started by a static method of the imported class in the call\" = t(string sub () {
        Queue q();
        hp.callStaticMethod(\"TrustedInfo\", \"thread\", q);
        return q.get(60000);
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
    # module code, which acts for its caller: no debugger is made and no variable of a Program is read in the call,
    # also in a thread that it starts in the call, which carries the record of the call
    rv.\"a Breakpoint made by module code in the call\" = td(string sub () {
        return hp.callFunction(\"module_breakpoint\");
    });
    rv.\"a Breakpoint made by module code in a thread that it starts in the call\" = td(string sub () {
        return hp.callFunction(\"module_bg_breakpoint\");
    });
    rv.\"get_thread_vars() by module code in the call\" = td(string sub () {
        return hp.callFunction(\"module_thread_vars\");
    });
    rv.\"get_thread_vars() by module code in a thread that it starts in the call\" = td(string sub () {
        return hp.callFunction(\"module_bg_thread_vars\");
    });
    rv.\"a copy of a Breakpoint made by module code in the call\" = td(string sub () {
        return hp.callFunction(\"module_copy_breakpoint\", bp);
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

# a borrower that allows the debugger itself: no ProgramControl operation that gives the code or the data of a
# Program is made in the call of the host Program's debugger (the borrower would make it with its own debugger
# directly, but not with the host Program's code in a lent call)
hash<auto> sub run_debugger(Program hp, Program hd, Program hd2, object bp) {
    hash<auto> rv;
    rv.\"a copy of a Breakpoint made by module code in the call\" = td(string sub () {
        return hp.callFunction(\"module_copy_breakpoint\", bp);
    });
    # module code: a Breakpoint is made for a borrower that allows the debugger, but no variable of a Program is read
    rv.\"a Breakpoint made by module code in the call\" = td(string sub () {
        return hp.callFunction(\"module_breakpoint\");
    });
    rv.\"a Breakpoint made by module code in a thread that it starts in the call\" = td(string sub () {
        return hp.callFunction(\"module_bg_breakpoint\");
    });
    rv.\"get_thread_vars() by module code in the call\" = td(string sub () {
        return hp.callFunction(\"module_thread_vars\");
    });
    rv.\"get_thread_vars() by module code in a thread that it starts in the call\" = td(string sub () {
        return hp.callFunction(\"module_bg_thread_vars\");
    });
    # the debugger of a module made in the call, for a borrower that allows the debugger
    rv.\"create_object() of a module's DebugProgram subclass in the debug host's call\" = td(string sub () {
        object r = hd.callFunction(\"create_object\", \"LineCoverage::Recorder\");
        return r.className();
    });
    # the same nested lent call as in run(), whose borrowers all allow the debugger
    rv.\"ProgramControl::getAllPrograms() in a debug host's call nested in the debug host's call\" = td(
        string sub () { return hd.callFunction(\"nested_all_programs\", hd2); });
    code pc_of = object sub (int id) {
        return hd.callFunction(\"call_static_method\", \"ProgramControl\", \"resolveProgramId\", id);
    };
    rv.\"createEvalProgram() of another host in the debug host's call\" = td(string sub () {
        Program c = hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"createEvalProgram\",
            PO_NEW_STYLE);
        return c.callFunction(\"own\");
    });
    rv.\"createEvalProgram() of the debug host in its call\" = td(string sub () {
        Program c = hd.callFunction(\"call_object_method\", pc_of(hd.getProgramId()), \"createEvalProgram\",
            PO_NEW_STYLE);
        return c.callFunction(\"dpriv\");
    });
    rv.\"setGlobalVarValue() of another host's global in the debug host's call\" = td(string sub () {
        hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"setGlobalVarValue\", \"host_global\",
            {\"a\": 3});
        return \"set\";
    });
    rv.\"getGlobalVariable() of another host's global in the debug host's call\" = td(string sub () {
        return sprintf(\"%y\", hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"getGlobalVariable\",
            \"host_global\"));
    });
    rv.\"getGlobalVars() of another host in the debug host's call\" = td(string sub () {
        hash<auto> h = hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"getGlobalVars\");
        return sprintf(\"%d frames\", h.size());
    });
    rv.\"getTopLevelLocalVars() of another host in the debug host's call\" = td(string sub () {
        hash<auto> h = hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"getTopLevelLocalVars\");
        return sprintf(\"%d locals\", h.size());
    });
    rv.\"cancelThread() in another host in the debug host's call\" = td(string sub () {
        return sprintf(\"%y\", hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"cancelThread\",
            999999));
    });
    rv.\"assignBreakpoint() in another host in the debug host's call\" = td(string sub () {
        # made by name: the class is of the DEBUGGER domain, which the other borrower that parses this code does not
        # have
        object b = create_object(\"Breakpoint\");
        hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"assignBreakpoint\", b);
        return \"assigned\";
    });
    rv.\"deleteAllBreakpoints() in another host in the debug host's call\" = td(string sub () {
        hd.callFunction(\"call_object_method\", pc_of(hp.getProgramId()), \"deleteAllBreakpoints\");
        return \"deleted\";
    });
    rv.\"get_thread_vars() in the debug host's call\" = td(string sub () {
        return sprintf(\"%d frames\", hd.callFunction(\"get_thread_vars\").size());
    });
    rv.\"get_local_vars() in the debug host's call\" = td(string sub () {
        return sprintf(\"%d locals\", hd.callFunction(\"get_local_vars\", 0).size());
    });
    rv.\"set_local_var_value() in the debug host's call\" = td(string sub () {
        hd.callFunction(\"set_local_var_value\", 0, \"rv\", NOTHING);
        return \"set\";
    });
    rv.\"set_thread_var_value() in the debug host's call\" = td(string sub () {
        hd.callFunction(\"set_thread_var_value\", \"rv\", NOTHING);
        return \"set\";
    });
    rv.\"Program::getThreadVars() of another host in the debug host's call\" = td(string sub () {
        hash<auto> h = hd.callFunction(\"call_object_method\", hp, \"getThreadVars\");
        return sprintf(\"%d frames\", h.size());
    });
    rv.\"Program::setThreadVarValue() of another host in the debug host's call\" = td(string sub () {
        hd.callFunction(\"call_object_method\", hp, \"setThreadVarValue\", \"x\", 1);
        return \"set\";
    });
    rv.\"Breakpoint::assignProgram() of another host in the debug host's call\" = td(string sub () {
        object b = create_object(\"Breakpoint\");
        hd.callFunction(\"call_object_method\", b, \"assignProgram\", pc_of(hp.getProgramId()));
        return \"assigned\";
    });
    rv.\"getStatementIdInfo() with the breakpoints of another host's statement in the debug host's call\" = td(
        string sub () {
            object pc = pc_of(hp.getProgramId());
            int id = hd.callFunction(\"call_object_method\", pc, \"getStatementIds\")[0];
            hash<auto> h = hd.callFunction(\"call_object_method\", pc, \"getStatementIdInfo\", id, True);
            return sprintf(\"%y\", h.hasKey(\"breakpoints\"));
        });
    rv.\"getStatementIdInfo() without breakpoints of another host's statement in the debug host's call\" = td(
        string sub () {
            object pc = pc_of(hp.getProgramId());
            int id = hd.callFunction(\"call_object_method\", pc, \"getStatementIds\")[0];
            hash<auto> h = hd.callFunction(\"call_object_method\", pc, \"getStatementIdInfo\", id);
            return sprintf(\"%y\", h.hasKey(\"breakpoints\"));
        });
    # the methods of a debugger that act on a Program, called by the debug host's code in its call on a debugger that
    # the borrower got there (a module's DebugProgram subclass), with the ProgramControl of the other debug host
    object dbg = hd.callFunction(\"create_object\", \"LineCoverage::Recorder\");
    object dpc = pc_of(hd2.getProgramId());
    hash<DataBreakpointTarget> target = <DataBreakpointTarget>{\"var\": \"host_global\"};
    foreach list<auto> m in ((\"addProgram\",), (\"addDataBreakpoint\", target), (\"checkDataBreakpoint\", target),
            (\"removeDataBreakpoint\", 1), (\"setDataBreakpointEnabled\", 1, True), (\"getDataBreakpoints\",),
            (\"attachThread\", 999999), (\"jumpThread\", 999999, 1), (\"getJumpTargets\", 999999, \"f\", 1),
            (\"breakProgramThread\", 999999), (\"removeProgram\",), (\"breakProgram\",),
            (\"setProgramTerminating\",), (\"waitForTerminationAndClear\",)) {
        rv{sprintf(\"DebugProgram::%s() of another debug host in the debug host's call\", m[0])} = td(
            string sub () {
                # waitForTerminationAndClear() takes no Program: it removes all of the debugger's
                auto v = hd.callFunction(\"call_object_method_args\", dbg, m[0],
                    m[0] == \"waitForTerminationAndClear\" ? () : (dpc,) + m[1..]);
                return sprintf(\"%s\", v.typeCode() == NT_NOTHING ? \"done\" : \"returned\");
            });
    }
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
# its top-level code initializes its global, which the cases must not change
hp.run();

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
# a second host Program that allows the debugger, which the first one calls in a nested lent call
Program hd2(PO_NEW_STYLE | PO_ALLOW_DEBUGGER);
if (Modes{mode}) {
    hd2.setExecMode(Modes{mode});
}
hd2.parse(DebugHostCode, "hd2");
# a Program restricted from external information that allows the debugger, whose closure lists the Programs with
# the second debug host outside of a call of the debug host
Program xd(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | PO_ALLOW_DEBUGGER);
if (Modes{mode}) {
    xd.setExecMode(Modes{mode});
}
xd.parse(DebugBorrowerCode, "xd");
code xc = xd.callFunction("mk", hd2);
printf("host, a debugging borrower's call of the second debug host: %s\n", xc());
printf("host, the debugger of a module made by the debug host's own code: %s\n",
    hd.callFunction("own_module_debugger"));
# a breakpoint of the root script, which no case may find
Breakpoint root_bp();
printf("host, a child Program made by its own code with ProgramControl::createEvalProgram(): %s\n",
    hd.callFunction("own_eval_child"));
hash<auto> rv = p.callFunction("run", hp, h2, hd, hd2, ProgramControl::getProgram().getProgramId(),
    root_bp.getBreakpointId(), root_bp, xc);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("borrower, %s: %s\n", i.key, i.value);
}
# a borrower restricted from external information that allows the debugger
Program pd(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO | PO_ALLOW_DEBUGGER);
if (kind == "sandboxed") {
    pd.setSandboxManager(new SandboxManager());
}
if (Modes{mode}) {
    pd.setExecMode(Modes{mode});
}
pd.parse(CallerCode, "debugging caller");
rv = pd.callFunction("run_debugger", hp, hd, hd2, root_bp);
foreach hash<auto> i in (rv.pairIterator()) {
    printf("debugging borrower, %s: %s\n", i.key, i.value);
}
# a host Program that a debugger debugs, which the borrower calls: the callbacks of the debugger act for it, not for the
# call
Program hdbg(PO_NEW_STYLE);
# the AST interpreter in every mode: a Program that a debugger debugs runs its code there (a tiered or IR run would
# report its calls as run on the AST tier, which the IR tier run of the test refuses)
hdbg.setExecMode(EM_AST);
# its code answers whether the record of the call applies to it after the callbacks of the debugger
hdbg.parse("%new-style\nstring sub f() { int x = 1; x++; return sprintf(\"%d %y\", x, "
    "SandboxManager::callerMayReadExternalInfo()); }\n", "hdbg");
# a debugger of a module, whose code is looked up by the Program that it runs in
LentImportsModule::ModuleDebugger dbg();
ProgramControl hdbg_pc = ProgramControl::resolveProgramId(hdbg.getProgramId());
dbg.addProgram(hdbg_pc);
printf("borrower, a call of a Program that a debugger debugs: %s\n", p.callFunction("call_f", hdbg));
dbg.removeProgram(hdbg_pc);
foreach hash<auto> i in (dbg.log.pairIterator()) {
    printf("debugger, its callback in the borrower's call, %s: %s\n", i.key, i.value);
}
# a module loaded by the debug host's own code in a borrower's call: its initialization is not a part of the call; a
# borrower that is not sandboxed, for both kinds, as a sandboxed one cannot load a module from a file
Program pr(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
if (Modes{mode}) {
    pr.setExecMode(Modes{mode});
}
pr.disableParseOptions(PO_ALLOW_DEBUGGER);
pr.parse(CallerCode, "module caller");
# by name: library code of the module path (a module loaded by a path from outside the module path is governed by the
# code that loads it, as its initialization is then that code's)
printf("borrower, a module loaded by the debug host's own code in its call: %s\n",
    pr.callFunction("load_in", hd, "LentInitModule"));
# the host Program's global, which no case could set
printf("host, its global after the calls: %y\n", hp.callFunction("host_global_value"));
