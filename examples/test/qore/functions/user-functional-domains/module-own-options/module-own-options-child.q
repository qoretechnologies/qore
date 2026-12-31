#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of module-own-options.qtest: a Program restricted from PROCESS_CONTROL and an unrestricted one
# load a test module in the order given, call its code, and call a member of it that declares PROCESS_CONTROL
# directly and at run time (qore#6874)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode of the Programs> <order: restricted-first | unrestricted-first | container | container-importer
#       | dispatch-plain-first | dispatch-debugger-first | code-load | path-<loader>-<code | directive | host>>
#       <module: name or path>
#       <namespace whose wait() and view() are called> <namespace of hand_out(), or "-">
# prints one line per Program, the restricted one first, then one for a restricted Program that loads the module
# after both

%modern
# Program::loadApplyToUserModule() is in the INJECTION domain
%allow-injection
# a Program that may use the debugger is created for the dispatch cases
%allow-debugger

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = ARGV[0];
string order = ARGV[1];
string mod = ARGV[2];
string wait_ns = ARGV[3];
string hand_ns = ARGV[4];

#! creates a Program with the given restrictions that loads the module, parses a function returning \a expr in it
#! and calls it; returns its value or the error code (a Program is parsed once, so each call has a Program of its own)
string sub try_call(int po, string expr) {
    Program p(PO_NEW_STYLE | po);
    p.setExecMode(Modes{mode});
    try {
        p.loadModule(mod);
    } catch (hash<ExceptionInfo> ex) {
        return "load:" + ex.err;
    }
    try {
        p.parse(sprintf("string sub t() { return %s; }", expr), "t");
    } catch (hash<ExceptionInfo> ex) {
        return "parse:" + ex.err;
    }
    try {
        return p.callFunction("t");
    } catch (hash<ExceptionInfo> ex) {
        return "run:" + ex.err;
    }
}

string sub run_program(string label, int po) {
    # the module is loaded by the first Program created here, the others get the loaded module
    string wait = try_call(po, sprintf("%s::wait()", wait_ns));
    if (wait =~ /^load:/) {
        return sprintf("%s: load: %s", label, wait.substr(5));
    }
    string rv = sprintf("%s: wait=%s", label, wait);
    if (hand_ns != "-") {
        # module code that ran when the module was loaded
        rv += sprintf(" loaded=%s", try_call(po, sprintf("%s::Loaded.toString()", hand_ns)));
        # the caller's own call of a member that declares the domain, bound when it is parsed
        rv += sprintf(" direct=%s", try_call(po, sprintf("%s::hand_out(0)", hand_ns)));
        # and resolved at run time
        rv += sprintf(" dynamic=%s", try_call(po, sprintf("call_function(\"%s::hand_out\", 0)", hand_ns)));
    }
    return rv;
}

# a Program container that the host restricts and gives a module keeps its restrictions: the module inherits no other
# Program's options, but has the container's own
# a library module that calls the call references that its callers create: a call reference to a builtin that only a
# Program allowed to use the debugger may use runs with that permission of its creator, whichever Program loaded the
# module first
if (order =~ /^dispatch-/) {
    list<string> labels = order == "dispatch-plain-first" ? ("plain", "debugger") : ("debugger", "plain");
    foreach string label in (labels) {
        Program p(PO_NEW_STYLE | (label == "debugger" ? PO_ALLOW_DEBUGGER : 0));
        p.setExecMode(Modes{mode});
        p.loadModule(mod);
        string code = label == "debugger"
            ? "string sub t() { Program q(PO_NEW_STYLE); int id = q.getProgramId(); "
                "return " + wait_ns + "::call(\\ProgramControl::resolveProgramId(), id).getProgramId() == id "
                "? \"resolved\" : \"other\"; }"
            : "string sub t() { return " + wait_ns + "::call(string sub () { return \"called\"; }); }";
        try {
            p.parse(code, label);
            printf("%s: %s\n", label, p.callFunction("t"));
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", label, ex.err);
        }
    }
} else if (order == "qunit-injected") {
    # a library module's member that reads a file that its caller names declares FILESYSTEM: code restricted from the
    # file system cannot create such an object (QUnit's DependencyInjectedTest)
    Program p(PO_NEW_STYLE | PO_NO_FILESYSTEM);
    p.setExecMode(Modes{mode});
    try {
        p.parse("%requires QUnit\nclass T inherits QUnit::DependencyInjectedTest { "
            "constructor() : DependencyInjectedTest(\"t\", \"1.0\", ()) {} "
            "private performInjectionsImpl() {} private string getScriptPathImpl() { return \"/x\"; } }", "qunit");
        printf("qunit-injected: parsed\n");
    } catch (hash<ExceptionInfo> ex) {
        # the constructor's FILESYSTEM domain refuses it, not anything else
        printf("qunit-injected: %s%s\n", ex.err, ex.desc =~ /DependencyInjectedTest.*FILESYSTEM/ ? " FILESYSTEM" : "");
    }
} else if (order == "code-load") {
    # the restricted Program's own code loads the module (by name or by path), not the host
    Program p(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL);
    p.setExecMode(Modes{mode});
    p.parse("string sub t(string m, string ns) { load_module(m); return call_function(ns + \"::wait\"); }", "code");
    try {
        printf("code-load: %s\n", p.callFunction("t", mod, wait_ns));
    } catch (hash<ExceptionInfo> ex) {
        printf("code-load: %s\n", ex.err);
    }
} else if (order =~ /^path-/) {
    # a module loaded by the path or name given: by code in a Program that is sandboxed, that a sandbox that trusts its
    # code governs ("governed"), or that only parse options restrict ("options"), or that is sandboxed and allowed no
    # access to files ("closed"); in its own code, in a parse directive of its source, or by the host into that
    # Program.  Then the host loads the module by its name for itself
    (*string kind, *string how) = (order =~ x/^path-([a-z]+)-([a-z]+)$/);
    Program p(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL);
    p.setExecMode(Modes{mode});
    if (kind != "options") {
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(kind != "closed");
        sm.setNetworkDefaultPolicy(True);
        if (kind == "governed") {
            sm.setUncontrolledApiPolicy(True);
        }
        p.setSandboxManager(sm);
    }
    string view = "string sub v(string ns) { return call_function(ns + \"::view\"); }";
    try {
        switch (how) {
            case "code":
                p.parse("sub l(string m) { load_module(m); } " + view, "code");
                p.callFunction("l", mod);
                break;
            case "directive":
                p.parse("%requires " + mod + "\n" + view, "code");
                break;
            case "host":
                p.loadModule(mod);
                p.parse(view, "code");
                break;
        }
        printf("load: %s\n", p.callFunction("v", wait_ns));
    } catch (hash<ExceptionInfo> ex) {
        # the refusal of a file that the module search does not load says what to do instead
        printf("load: %s%s\n", ex.err, ex.desc =~ /load the module by its name '[^']+', or give the file another name/
            ? " with advice" : "");
    }
    Program h(PO_NEW_STYLE);
    h.setExecMode(Modes{mode});
    try {
        h.loadModule(hand_ns);
        h.parse(view, "host");
        printf("host: %s\n", h.callFunction("v", hand_ns));
    } catch (hash<ExceptionInfo> ex) {
        printf("host: %s\n", ex.err);
    }
} else if (order == "container-importer") {
    # a Program container given with Program::loadUserModuleWithProgram(): the module keeps the previous rule, with the
    # options of the importing Program
    Program imp(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL);
    Program c(PO_NEW_STYLE);
    try {
        imp.loadUserModuleWithProgram(mod, c);
        printf("container-importer: loaded\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("container-importer: load: %s\n", ex.err);
    }
} else if (order == "container") {
    Program c(PO_NEW_STYLE | PO_NO_PROCESS_CONTROL);
    try {
        c.loadApplyToUserModule(mod);
        printf("container: loaded\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("container: load: %s\n", ex.err);
    }
} else {
    hash<string, string> out;
    if (order == "restricted-first") {
        out.restricted = run_program("restricted", PO_NO_PROCESS_CONTROL);
        out.unrestricted = run_program("unrestricted", 0);
    } else {
        out.unrestricted = run_program("unrestricted", 0);
        out.restricted = run_program("restricted", PO_NO_PROCESS_CONTROL);
    }
    out.after = run_program("restricted-after", PO_NO_PROCESS_CONTROL);
    printf("%s\n%s\n%s\n", out.restricted, out.unrestricted, out.after);
}
