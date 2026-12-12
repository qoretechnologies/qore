#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
# the restricted worker of call-ref-nested-arg-domain-check.qtest: a sandboxed caller restricted from external
# information calls builtin call references that a module that declares the domain created, whose arguments are calls
# through other call references (qore#9013); each call through a reference is checked with its own reference's
# creator: the module's references are relieved by the module's decision, the caller's are not; the first argument is
# the execution mode of the caller's Program; prints one "<case>: <outcome>" line per case
#
# the module's directory must be in QORE_MODULE_DIR: a module found through a script's own module path does not get
# the domains that it declares

%modern
%no-child-restrictions
%requires NestedArgRelief

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

const CallerCode = "%modern
%requires NestedArgRelief

string sub outcome(code c) {
    try {
        auto v = c();
        return v.type();
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s: %s\", ex.err, ex.desc =~ /getpwuid/ ? \"getpwuid\" : (ex.desc =~ /getuid/ ? \"getuid\"
            : ex.desc));
    }
}

int sub h(int i) {
    return i;
}

# the module's reference with a call through the caller's reference to its own function as its argument
string sub mod_ref_caller_arg() {
    code f = NestedArgRelief::pw_ref();
    code r = \\h();
    return outcome(auto sub () { return f(r(0)); });
}

# the same with nested calls through the caller's reference
string sub mod_ref_nested_caller_args() {
    code f = NestedArgRelief::pw_ref();
    code r = \\h();
    return outcome(auto sub () { return f(r(r(0))); });
}

# the module's reference with a call through the module's reference to its own function as its argument
string sub mod_ref_mod_arg() {
    code f = NestedArgRelief::pw_ref();
    code g = NestedArgRelief::id_ref();
    return outcome(auto sub () { return f(g(0)); });
}

# the module's reference with a call through another reference of the module to a builtin of the domain as its
# argument
string sub mod_ref_mod_builtin_arg() {
    code f = NestedArgRelief::pw_ref();
    code u = NestedArgRelief::uid_ref();
    return outcome(auto sub () { return f(u() * 0); });
}

# the caller's reference (resolved at run time, as a direct reference is refused when it is parsed) to a builtin of
# the domain in the argument of the module's reference: refused, as the
# argument is not the module's call
string sub caller_builtin_arg_of_mod_ref() {
    code f = NestedArgRelief::pw_ref();
    code u = get_call_reference(\"Qore::getuid\");
    return outcome(auto sub () { return f(u()); });
}

# the caller's reference to a builtin of the domain with a call through the module's reference as its argument:
# refused
string sub caller_ref_mod_arg() {
    code f = get_call_reference(\"Qore::getpwuid\");
    code g = NestedArgRelief::id_ref();
    return outcome(auto sub () { return f(g(0)); });
}
";

const Cases = ("mod_ref_caller_arg", "mod_ref_nested_caller_args", "mod_ref_mod_arg", "mod_ref_mod_builtin_arg",
    "caller_builtin_arg_of_mod_ref", "caller_ref_mod_arg");

*string mode = ARGV[0];
Program p(PO_NEW_STYLE | PO_NO_EXTERNAL_INFO);
SandboxManager mgr();
p.setSandboxManager(mgr);
if (mode && Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse(CallerCode, "caller");
foreach string f in (Cases) {
    printf("%s: %s\n", f, p.callFunction(f));
}
