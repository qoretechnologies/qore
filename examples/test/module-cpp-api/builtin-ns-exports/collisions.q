#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# clean-process addModuleNamespace collision and builtin-function overload rejection checks (no top-level
# BnsBin/ExpProbe in parent Program; qore#8708)

%modern
%no-child-restrictions

#! loads \a mod into a fresh Program after parsing \a preamble and returns "loaded" or the exception error code
string sub load_after_parse(string preamble, string mod) {
    Program p(PO_NEW_STYLE | PO_NO_USER_API);
    p.parse(preamble, "pre");
    try {
        p.loadModule(mod);
        return "loaded";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# Loading a module that attempts to add a private user overload to a binary module's builtin function must be
# rejected at parse time and leave exportprobe's shared QoreFunction untouched.
{
    Program p(PO_NEW_STYLE | PO_NO_USER_API);
    string res = "loaded";
    try {
        p.loadModule(get_script_dir() + "/BnsPrivOverload.qm");
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err;
    }
    printf("private overload of builtin Qore::ExpProbeQ::f: %s\n", res);

    Program p_iso(PO_NEW_STYLE | PO_NO_USER_API);
    string iso_res = "parsed";
    try {
        p_iso.parse("%modern\n%requires exportprobe\nQore::ExpProbeQ::f(7);", "iso-check");
    } catch (hash<ExceptionInfo> ex) {
        iso_res = ex.err;
    }
    Program p_ok(PO_NEW_STYLE | PO_NO_USER_API);
    p_ok.parse("%modern\n%requires exportprobe\nint sub run() { return Qore::ExpProbeQ::f(); }", "ok-check");
    printf("exportprobe isolated after BnsPrivOverload: %s/%d\n", iso_res, p_ok.callFunction("run"));
}

# A rejected overload parse on a shared public user function (PO_ALLOW_REPARSE + child Program) must preserve
# has_pub / has_user_pub so subsequent child Programs still inherit both namespaced and top-level functions.
{
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    p.parse("%modern\npublic namespace Qore { public int sub reparse_keep() { return 41; } }\n"
        "public int sub reparse_top() { return 42; }\n"
        "Program sub make_child() { return new Program(PO_NEW_STYLE); }", "reparse-p1");
    Program child1 = p.callFunction("make_child");
    child1.parse("%modern\nstring sub run() { return sprintf(\"%d/%d\", Qore::reparse_keep(), reparse_top()); }",
        "reparse-c1");
    string c1_res = child1.callFunction("run");

    string err_ns = "parsed";
    try {
        p.parse("%modern\npublic namespace Qore { int sub reparse_keep(int x) { return x; } }", "reparse-p2-ns");
    } catch (hash<ExceptionInfo> ex) {
        err_ns = ex.err;
    }
    string err_top = "parsed";
    try {
        p.parse("%modern\nint sub reparse_top(int x) { return x; }", "reparse-p2-top");
    } catch (hash<ExceptionInfo> ex) {
        err_top = ex.err;
    }

    Program child2 = p.callFunction("make_child");
    child2.parse("%modern\nstring sub run() { return sprintf(\"%d/%d\", Qore::reparse_keep(), reparse_top()); }",
        "reparse-c2");
    string c2_res = child2.callFunction("run");
    printf("shared public function preserved after rejected overload: %s %s %s %s\n", c1_res, err_ns, err_top, c2_res);
}

printf("user namespace ExpProbe collides with exportprobe: %s\n",
    load_after_parse("%modern\npublic namespace ExpProbe { public const X = 1; }", "exportprobe"));
printf("user enum ExpProbe collides with exportprobe: %s\n",
    load_after_parse("%modern\npublic enum ExpProbe : int { A = 1 }", "exportprobe"));
printf("module enum BnsEnumCollide collides with exportprobe: %s\n",
    load_after_parse("%modern\n%requires BnsEnumCollide", "exportprobe"));
printf("shell member class Base collides with exportprobe: %s\n",
    load_after_parse("%modern\n%requires BnsBin\npublic namespace ExpProbe { public class Base {} }", "exportprobe"));
printf("shell member const BUILTIN_CONST collides with exportprobe: %s\n",
    load_after_parse("%modern\n%requires BnsBin\npublic namespace ExpProbe { public const BUILTIN_CONST = 999; }",
        "exportprobe"));
printf("shell user subnamespace BuiltinSub collides with exportprobe: %s\n",
    load_after_parse("%modern\n%requires BnsBinChain\npublic namespace ExpProbe { public namespace BuiltinSub {} }",
        "exportprobe"));
printf("nested shell member func BuiltinSub::subf collides with exportprobe: %s\n",
    load_after_parse("%modern\n%requires BnsBin\npublic namespace ExpProbe { public namespace BuiltinSub { public int sub subf() { return 0; } } }",
        "exportprobe"));
printf("shell cross-kind class BuiltinInfo collides with builtin hashdecl: %s\n",
    load_after_parse("%modern\n%requires BnsBin\npublic namespace ExpProbe { public class BuiltinInfo {} }",
        "exportprobe"));
printf("shell cross-kind class BuiltinEnum collides with builtin enum: %s\n",
    load_after_parse("%modern\n%requires BnsBin\npublic namespace ExpProbe { public class BuiltinEnum {} }",
        "exportprobe"));
printf("shell member func Qore::ExpProbeQ::f collides with exportprobe: %s\n",
    load_after_parse("%modern\n%requires BnsQore\npublic namespace Qore { public namespace ExpProbeQ { public int sub f() { return 0; } } }",
        "exportprobe"));
