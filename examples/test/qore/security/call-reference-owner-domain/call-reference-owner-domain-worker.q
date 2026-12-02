#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the worker of call-reference-owner-domain.qtest (qore#8053): a call reference to a builtin method of a class that a
# Program owns is decided as a direct call of the method, against the options of that Program and those of the
# caller, whatever code calls it: code that is not module code, module code, or builtin code that module code calls;
# takes the execution mode of the Programs that it creates as its argument and prints one "<case>=ok" line per check,
# or "<case>=<the difference>"

%modern
%enable-all-warnings
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}"
%requires restrictedbuiltinprobe
%requires CallRefDomainCaller

const Refused = "INVALID-FUNCTION-ACCESS";

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the Programs that own the class of the objects
const OwnerSource = "
object sub mk() { return RestrictedBuiltinProbe::make(); }
sub add_static() { RestrictedBuiltinProbe::addStatic(\"OwnedStatic\"); }
code sub sruntime_ref(string m) { return get_call_reference(\"RestrictedBuiltinProbe::OwnedStatic::\" + m); }
";

#! the code of the Programs that call a call reference that another Program created, and that create references
const CallerSource = "
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
auto sub run_builtin(code c) {
    try {
        return call_function_args(c);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
code sub ref(object o) { return \\o.fsTouch(); }
code sub ref_touch(object o) { return \\o.touch(); }
";

#! the code of a Program restricted from the filesystem domain that creates a reference to a builtin function of it
const RestrictedFunctionSource = "
code sub fref() { return get_call_reference(\"getcwd\"); }
";

ExecMode mode = Modes{ARGV[0] ?? ""} ?? EM_AST;

list<string> results;

sub check(string name, auto expected, auto actual) {
    push results, name + "=" + (expected === actual ? "ok" : sprintf("expected %y, got %y", expected, actual));
}

#! calls the code that it is given in code that is not module code
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

Program sub program(int po, string source, string label) {
    Program p(PO_MODERN | po);
    p.setExecMode(mode);
    p.parse(source, label);
    return p;
}

# a Program restricted from the filesystem domain and one without restrictions that own the classes of the objects
Program restricted_owner = program(PO_NO_FILESYSTEM, OwnerSource, "owner-restricted");
Program owner = program(0, OwnerSource, "owner");
object m = restricted_owner.callFunction("mk");
object ma = owner.callFunction("mk");

# a method of the filesystem domain of a class of the restricted Program: refused for every caller
check("direct", Refused, run(auto sub () { return m.fsTouch(); }));
check("ref", Refused, run(\m.fsTouch()));
check("ref-builtin-caller", Refused, run(auto sub () { return call_function_args(\m.fsTouch()); }));
check("runtime-ref", Refused, run(m.getCallReference("fsTouch")));
check("module-direct", Refused, CallRefDomainCaller::direct(m, "fsTouch"));
check("module-ref", Refused, CallRefDomainCaller::call(\m.fsTouch()));
check("module-ref-builtin-caller", Refused, CallRefDomainCaller::callBuiltin(\m.fsTouch()));
check("module-runtime-ref", Refused, CallRefDomainCaller::call(m.getCallReference("fsTouch")));
check("module-closure", Refused, CallRefDomainCaller::call(auto sub () { return m.fsTouch(); }));
check("module-created-ref", Refused, run(CallRefDomainCaller::ref(m, "fsTouch")));
check("module-created-ref-module-caller", Refused, CallRefDomainCaller::call(CallRefDomainCaller::ref(m,
    "fsTouch")));
check("module-created-ref-builtin-caller", Refused, CallRefDomainCaller::callBuiltin(CallRefDomainCaller::ref(m,
    "fsTouch")));
check("module-created-runtime-ref", Refused, CallRefDomainCaller::call(CallRefDomainCaller::runtimeRef(m,
    "fsTouch")));

check("module-builtin-method-call", Refused, CallRefDomainCaller::callMethod(m, "fsTouch"));
check("module-background-call", Refused, CallRefDomainCaller::callInBackground(m, "fsTouch"));

# code of a Program restricted from the domain that calls module code that calls the method of an object of a class
# that the Program owns: the module code may not do it for the restricted code
{
    Program r = program(PO_NO_FILESYSTEM, "%requires CallRefDomainCaller\n" + OwnerSource + "
auto sub via_module_direct() { return CallRefDomainCaller::direct(mk(), \"fsTouch\"); }
auto sub via_module_ref() { object o = mk(); return CallRefDomainCaller::call(\\o.fsTouch()); }
auto sub via_module_method() { return CallRefDomainCaller::callMethod(mk(), \"fsTouch\"); }
auto sub via_module_background() { return CallRefDomainCaller::callInBackground(mk(), \"fsTouch\"); }
auto sub via_module_allowed() { return CallRefDomainCaller::direct(mk(), \"touch\"); }
", "restricted-module-caller");
    check("restricted-via-module-direct", Refused, r.callFunction("via_module_direct"));
    check("restricted-via-module-ref", Refused, r.callFunction("via_module_ref"));
    check("restricted-via-module-method", Refused, r.callFunction("via_module_method"));
    check("restricted-via-module-background", Refused, r.callFunction("via_module_background"));
    check("restricted-via-module-allowed-domain", True, r.callFunction("via_module_allowed"));
}

# a method of the uncontrolled API domain, which the restricted Program allows: allowed for every caller
check("allowed-domain-direct", True, run(auto sub () { return m.touch(); }));
check("allowed-domain-ref", True, run(\m.touch()));
check("allowed-domain-module-direct", True, CallRefDomainCaller::direct(m, "touch"));
check("allowed-domain-module-ref", True, CallRefDomainCaller::call(\m.touch()));
check("allowed-domain-module-ref-builtin-caller", True, CallRefDomainCaller::callBuiltin(\m.touch()));
check("allowed-domain-module-created-ref", True, CallRefDomainCaller::call(CallRefDomainCaller::ref(m, "touch")));

# the method of a class of a Program without restrictions: allowed for every caller
check("unrestricted-direct", True, run(auto sub () { return ma.fsTouch(); }));
check("unrestricted-ref", True, run(\ma.fsTouch()));
check("unrestricted-module-direct", True, CallRefDomainCaller::direct(ma, "fsTouch"));
check("unrestricted-module-ref", True, CallRefDomainCaller::call(\ma.fsTouch()));
check("unrestricted-module-ref-builtin-caller", True, CallRefDomainCaller::callBuiltin(\ma.fsTouch()));
check("unrestricted-module-created-ref", True, CallRefDomainCaller::call(CallRefDomainCaller::ref(ma, "fsTouch")));
check("unrestricted-module-builtin-method-call", True, CallRefDomainCaller::callMethod(ma, "fsTouch"));
check("unrestricted-module-background-call", True, CallRefDomainCaller::callInBackground(ma, "fsTouch"));

# a reference created in one Program and called in another, and passed on to module code
{
    Program creator = program(0, CallerSource, "creator");
    Program caller = program(0, CallerSource, "caller");
    code r = creator.callFunction("ref", m);
    check("cross-program-ref", Refused, caller.callFunction("run", r));
    check("cross-program-ref-builtin-caller", Refused, caller.callFunction("run_builtin", r));
    check("cross-program-ref-module-caller", Refused, CallRefDomainCaller::call(r));
    check("cross-program-module-created-ref", Refused, caller.callFunction("run",
        CallRefDomainCaller::ref(m, "fsTouch")));
    check("cross-program-allowed-domain-ref", True, caller.callFunction("run", creator.callFunction("ref_touch", m)));
    check("cross-program-allowed-domain-module-caller", True,
        CallRefDomainCaller::call(creator.callFunction("ref_touch", m)));
    check("cross-program-unrestricted-ref", True, caller.callFunction("run", creator.callFunction("ref", ma)));
    check("cross-program-unrestricted-module-caller", True,
        CallRefDomainCaller::call(creator.callFunction("ref", ma)));
}

# static methods of a class that each owner Program adds to its namespace and so owns, called through references
# that it gives to other code: Program::getCallReference(), and a reference that its code creates
{
    Program caller = program(0, CallerSource, "static-caller");
    foreach hash<auto> i in ({"name": "static", "pgm": restricted_owner, "fs": Refused},
            {"name": "unrestricted-static", "pgm": owner, "fs": True}) {
        string n = i.name;
        Program p = i.pgm;
        p.callFunction("add_static");
        code r = p.getCallReference("RestrictedBuiltinProbe::OwnedStatic::fsTouch");
        code rr = p.callFunction("sruntime_ref", "fsTouch");
        check(n + "-ref", i.fs, run(r));
        check(n + "-ref-builtin-caller", i.fs, run(auto sub () { return call_function_args(r); }));
        check(n + "-module-ref", i.fs, CallRefDomainCaller::call(r));
        check(n + "-module-ref-builtin-caller", i.fs, CallRefDomainCaller::callBuiltin(r));
        check(n + "-cross-program-ref", i.fs, caller.callFunction("run", r));
        check(n + "-runtime-ref", i.fs, run(rr));
        check(n + "-module-runtime-ref", i.fs, CallRefDomainCaller::call(rr));
        check(n + "-module-runtime-ref-builtin-caller", i.fs, CallRefDomainCaller::callBuiltin(rr));
        # the uncontrolled API domain, which both Programs allow
        code t = p.getCallReference("RestrictedBuiltinProbe::OwnedStatic::touch");
        check(n + "-allowed-domain-ref", True, run(t));
        check(n + "-allowed-domain-module-ref", True, CallRefDomainCaller::call(t));
        check(n + "-allowed-domain-module-runtime-ref", True,
            CallRefDomainCaller::call(p.callFunction("sruntime_ref", "touch")));
    }
}

# a builtin function of the filesystem domain: a reference that a Program restricted from it created is refused, one
# that code without the restriction created is allowed, for every caller
{
    Program r = program(PO_NO_FILESYSTEM, RestrictedFunctionSource, "function-restricted");
    code f = r.callFunction("fref");
    check("function-restricted-ref", Refused, run(f));
    check("function-restricted-module-ref", Refused, CallRefDomainCaller::call(f));
    check("function-restricted-module-ref-builtin-caller", Refused, CallRefDomainCaller::callBuiltin(f));
    *string cwd = getcwd();
    check("function-module-ref", cwd, CallRefDomainCaller::call(\getcwd()));
    check("function-module-ref-builtin-caller", cwd, CallRefDomainCaller::callBuiltin(\getcwd()));
}

map printf("%s\n", $1), results;
