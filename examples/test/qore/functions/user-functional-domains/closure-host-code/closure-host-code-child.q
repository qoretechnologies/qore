#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of closure-host-code.qtest: the host's code that library module code calls for a restricted
# caller, directly and through the call references and closures that the module creates for it (qore#9229)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode of the caller's Program> <caller: unrestricted, restricted, sandboxed or tenant>
# prints one line for each case: its name and the value that it returned or the exception that it raised

%modern

%requires Q9229HostMod

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the cases of the caller's code: the API of the module that each calls
const Cases = {
    # the host's code that the module calls directly
    "direct": "call_direct",
    # the host's code that a closure that the module created calls
    "closure": "call_closure",
    # the host's code that a call reference that the module created reaches
    "ref": "call_ref",
    # the host's code that a closure created in such a closure calls
    "nested": "call_nested_closure",
    # the body of the module's closure: still restricted
    "closure_body": "closure_body",
    # the body of the module's closure after the host's code returned: still restricted
    "closure_after_host": "closure_after_host",
    # the host's code that a call reference reaches that a builtin creates when the module calls it through
    # reflection, which is not the module's own code
    "refl_ref": "call_refl_ref",
};

#! the host's code that registers: it uses the domain that the caller is restricted from, through module code that
#! declares it, and through builtin code
string sub host_work() {
    thread_yield();
    return Q9229HostMod::reg();
}

#! the host's callback: whether the host's own code is denied the domain, and the result of its registration
Q9229HostMod::set_host_cb(string sub () {
    bool denied = SandboxManager::isCallerDomainDeniedAtEntry(DOM_PROCESS_CONTROL);
    string res;
    try {
        res = host_work();
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err;
    }
    return sprintf("host denied=%y %s", denied, res);
});

#! the host's callback that calls the module's closure kept as "reg", which the module created for the caller: whether
#! the host's own code is denied the domain, and the result of the kept closure, whose body is the caller's
Q9229HostMod::set_host_kept_cb(string sub () {
    bool denied = SandboxManager::isCallerDomainDeniedAtEntry(DOM_PROCESS_CONTROL);
    string res;
    try {
        res = Q9229HostMod::get_kept("reg")();
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err;
    }
    return sprintf("host denied=%y kept_reg: %s", denied, res);
});

string mode = shift ARGV;
string caller = shift ARGV;

Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | (caller == "unrestricted" ? 0 : PO_NO_PROCESS_CONTROL));
p.setExecMode(Modes{mode});
if (caller == "sandboxed") {
    # a sandbox that the host trusts
    SandboxManager sm();
    sm.setEnforcementLevel(QSEL_CODE_SAFETY);
    p.setSandboxManager(sm);
} else if (caller == "tenant") {
    p.setSandboxManager(new SandboxManager());
}

# a module that the caller loads by its path, which is not library code: only the callers that may read the file
# system (a sandbox refuses the path)
bool path_module = caller == "restricted" || caller == "unrestricted";

string code = "%requires Q9229HostMod
" + (path_module ? "%requires " + realpath(get_script_dir()) + "/pathmod/Q9229PathMod.qm\n" : "") + "
string sub result(hash<ExceptionInfo> ex) {
    return ex.err + \": \" + ex.desc;
}
# the restricted Program's own code, which module code calls back
string sub own() {
    return Q9229HostMod::call_reg();
}
list<string> sub run() {
    list<string> l = ();
";
foreach hash<auto> i in (Cases.pairIterator()) {
    code += sprintf("    try { l += %y + \": \" + Q9229HostMod::%s(); } catch (hash<ExceptionInfo> ex) { l += %y + \": \" "
        "+ result(ex); }\n", i.key, i.value, i.key);
}
code += "    # the restricted Program's own code that module code calls back, directly and through its closure
    try { l += \"own_direct: \" + Q9229HostMod::cb_direct(\\own()); } catch (hash<ExceptionInfo> ex) {
        l += \"own_direct: \" + result(ex); }
    try { l += \"own_closure: \" + Q9229HostMod::cb_closure(\\own()); } catch (hash<ExceptionInfo> ex) {
        l += \"own_closure: \" + result(ex); }
    # a call reference to the module's code that this code created: its restrictions count for the code that it
    # reaches, also the host's
    try { l += \"caller_ref: \" + Q9229HostMod::cb_direct(\\Q9229HostMod::call_direct()); }
    catch (hash<ExceptionInfo> ex) { l += \"caller_ref: \" + result(ex); }
    # the module creates closures for this code that the host calls itself
    Q9229HostMod::keep();
    # the host's code that a closure that the module created calls, which calls the module's closure that was kept
    # for this code: the host's code decides for itself, while the kept closure's body, whose frame is applied after
    # the host's code was entered, is still restricted
    try { l += \"closure_host_kept_reg: \" + Q9229HostMod::call_closure_host_kept(); }
    catch (hash<ExceptionInfo> ex) { l += \"closure_host_kept_reg: \" + result(ex); }
";
if (path_module) {
    code += "    # the host's code that the library module's code calls for a module that this code loaded by its
    # path: directly, and through a closure of that module, which is this code's own: its restrictions count for the
    # host's code
    try { l += \"pathmod_direct: \" + Q9229PathMod::call_direct(); }
    catch (hash<ExceptionInfo> ex) { l += \"pathmod_direct: \" + result(ex); }
    try { l += \"pathmod_closure: \" + Q9229PathMod::call_closure(); }
    catch (hash<ExceptionInfo> ex) { l += \"pathmod_closure: \" + result(ex); }
";
}
code += "    return l;
}
";
p.parse(code, "caller");
map printf("%s\n", $1), p.callFunction("run");

# the host's own code calls the module's closures that were created for the caller: the body of the one that calls
# the API is still the caller's, also when the host's code that another one calls calls it, and so is the body of the
# one that calls the API of another library module, while the host's code that the others call decides for itself
foreach string name in ("reg", "host", "host_kept_reg", "othermod") {
    string res;
    try {
        res = Q9229HostMod::get_kept(name)();
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err + ": " + ex.desc;
    }
    printf("kept_%s: %s\n", name, res);
}
