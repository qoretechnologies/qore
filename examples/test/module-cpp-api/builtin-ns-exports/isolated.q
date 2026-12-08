#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# clean-process isolated Program checks (no top-level %requires of BnsQore/BnsBin/exportprobe, so child Programs
# start with no pre-existing ExpProbe or Qore::ExpProbeQ shells): private isolation, builtin non-leakage,
# coexistence in both import orders, reexport, empty public subnamespaces, chained shells, private-only additions,
# static-namespace binary module (reflection), PO_NO_INHERIT_SYSTEM_HASHDECLS, runtime importClass/importHashDecl,
# and public thread_local rejection including scanExportedThreadLocals() (qore#8708)

%modern
%allow-injection

public class DynQClass {
    int val() {
        return 81;
    }
}

public hashdecl DynQHd {
    int v = 82;
}

#! returns the error of parsing \a code in an isolated new Program, or "parsed"
string sub parse_result(string code, int po = PO_NEW_STYLE | PO_NO_USER_API) {
    Program p(po);
    try {
        p.parse(code, "check");
        return "parsed";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! runs \a code (with a \c run() entry point) in an isolated new Program and returns its result or exception error
string sub eval_result(string code, int po = PO_NEW_STYLE | PO_NO_USER_API) {
    Program p(po);
    try {
        p.parse(code, "eval");
        return string(p.callFunction("run"));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

# --- Builtin contents of exportprobe must NEVER leak without %requires exportprobe ---
printf("builtin Qore::ExpProbeQ::f() without exportprobe: %s\n",
    parse_result("%requires BnsQore\nQore::ExpProbeQ::f();"));
printf("builtin ExpProbe::Base without exportprobe: %s\n",
    parse_result("%requires BnsBin\nnew ExpProbe::Base();"));
printf("builtin ExpProbe::BuiltinInfo without exportprobe: %s\n",
    parse_result("%requires BnsBin\nhash<ExpProbe::BuiltinInfo> h();"));
printf("builtin ExpProbe::BuiltinEnum without exportprobe: %s\n",
    parse_result("%requires BnsBin\nint x = ExpProbe::BuiltinEnum::BE_A;"));
printf("builtin ExpProbe::BUILTIN_CONST without exportprobe: %s\n",
    parse_result("%requires BnsBin\nint x = ExpProbe::BUILTIN_CONST;"));
printf("builtin ExpProbe::BuiltinSub::subf() without exportprobe: %s\n",
    parse_result("%requires BnsBin\nExpProbe::BuiltinSub::subf();"));

# --- Private user declarations in Qore, Qore::ExpProbeQ, and ExpProbe stay hidden ---
printf("private Qore::Hidden: %s\n", parse_result("%requires BnsQore\nnew Qore::Hidden();"));
printf("private Qore::QHiddenC: %s\n", parse_result("%requires BnsQore\nint x = Qore::QHiddenC;"));
printf("private Qore::qHiddenF(): %s\n", parse_result("%requires BnsQore\nQore::qHiddenF();"));
printf("private Qore::qMixed(int): %s\n", parse_result("%modern\n%requires BnsQore\nQore::qMixed(7);"));
printf("private Qore::QHiddenHd: %s\n", parse_result("%requires BnsQore\nhash<Qore::QHiddenHd> h();"));
printf("private Qore::QHiddenEnum: %s\n", parse_result("%requires BnsQore\nint x = Qore::QHiddenEnum::H;"));
printf("private Qore::QHiddenInt: %s\n", parse_result("%requires BnsQore\nQore::QHiddenInt x = 1;"));
printf("private Qore::qHiddenGv: %s\n", parse_result("%requires BnsQore\nint x = Qore::qHiddenGv;"));
printf("private Qore::HiddenNewQ::K: %s\n", parse_result("%requires BnsQore\nnew Qore::HiddenNewQ::K();"));
printf("private Qore::ExpProbeQ::hiddenG(): %s\n", parse_result("%requires BnsQore\nQore::ExpProbeQ::hiddenG();"));

printf("private ExpProbe::HiddenBin: %s\n", parse_result("%requires BnsBin\nnew ExpProbe::HiddenBin();"));
printf("private ExpProbe::HiddenBC: %s\n", parse_result("%requires BnsBin\nint x = ExpProbe::HiddenBC;"));
printf("private ExpProbe::hiddenBf(): %s\n", parse_result("%requires BnsBin\nExpProbe::hiddenBf();"));
printf("private ExpProbe::HiddenBHd: %s\n", parse_result("%requires BnsBin\nhash<ExpProbe::HiddenBHd> h();"));
printf("private ExpProbe::HiddenBEnum: %s\n", parse_result("%requires BnsBin\nint x = ExpProbe::HiddenBEnum::H1;"));
printf("private ExpProbe::HiddenBInt: %s\n", parse_result("%requires BnsBin\nExpProbe::HiddenBInt x = 1;"));
printf("private ExpProbe::hiddenBgv: %s\n", parse_result("%requires BnsBin\nint x = ExpProbe::hiddenBgv;"));
printf("private ExpProbe::HiddenNewNs::K: %s\n", parse_result("%requires BnsBin\nnew ExpProbe::HiddenNewNs::K();"));

# --- Private-only declarations in builtin namespaces (may_have_user_exports=true, hasUserExports=false) ---
printf("BnsPrivOnly hides PrivOnlyK: %s\n", parse_result("%requires BnsPrivOnly\nnew ExpProbe::PrivOnlyK();"));
printf("BnsPrivOnly hides PrivSub: %s\n", parse_result("%requires BnsPrivOnly\nnew ExpProbe::PrivSub::Inner();"));
printf("BnsPrivOnly hides Base: %s\n", parse_result("%requires BnsPrivOnly\nnew ExpProbe::Base();"));
printf("BnsPrivOnly then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsPrivOnly\n%requires exportprobe\n"
    "string sub run() { return sprintf(\"%d/%d/%d\", BnsPrivOnly::ok(), (new ExpProbe::Base()).v(), "
    "Qore::ExpProbeQ::f()); }"));

# --- Global-variable-only exports and non-reexported global imports in builtin namespaces (hasUserExports var_list) ---
printf("BnsVarOnly exports: %s\n", eval_result(
    "%modern\n%requires BnsVarOnly\n"
    "string sub run() { return sprintf(\"%d/%d\", Qore::onlyQgv, ExpProbe::onlyBgv); }"));
printf("BnsVarOnly hides hiddenOnlyQgv: %s\n",
    parse_result("%requires BnsVarOnly\nint x = Qore::hiddenOnlyQgv;"));
printf("BnsVarOnly hides hiddenOnlyBgv: %s\n",
    parse_result("%requires BnsVarOnly\nint x = ExpProbe::hiddenOnlyBgv;"));
printf("BnsVarOnly hides Base: %s\n",
    parse_result("%requires BnsVarOnly\nnew ExpProbe::Base();"));
printf("BnsVarOnly then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsVarOnly\n%requires exportprobe\n"
    "string sub run() { return sprintf(\"%d/%d/%d\", Qore::onlyQgv, ExpProbe::onlyBgv, (new ExpProbe::Base()).v()); }"));
printf("BnsVarImport readImported: %s\n", eval_result(
    "%modern\n%requires BnsVarImport\n"
    "string sub run() { return string(BnsVarImport::readImported()); }"));
printf("BnsVarImport hides imported Qore::onlyQgv: %s\n",
    parse_result("%requires BnsVarImport\nint x = Qore::onlyQgv;"));
printf("BnsVarImport hides imported ExpProbe::onlyBgv: %s\n",
    parse_result("%requires BnsVarImport\nint x = ExpProbe::onlyBgv;"));
printf("BnsVarImport hides privImpQgv: %s\n",
    parse_result("%requires BnsVarImport\nint x = Qore::privImpQgv;"));
printf("BnsVarImport hides privImpBgv: %s\n",
    parse_result("%requires BnsVarImport\nint x = ExpProbe::privImpBgv;"));
printf("BnsVarImport hides Base: %s\n",
    parse_result("%requires BnsVarImport\nnew ExpProbe::Base();"));
printf("BnsVarImport exports no ExpProbe shell: %s\n", eval_result(
    "%modern\n%requires BnsVarImport\n%requires reflection\n"
    "string sub run() { try { Reflection::Namespace::forName(\"ExpProbe\"); return \"FOUND\"; } "
    "catch (hash<ExceptionInfo> ex) { return ex.err; } }"));
printf("BnsVarImport then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsVarImport\n%requires exportprobe\n"
    "string sub run() { return sprintf(\"%d/%d\", BnsVarImport::readImported(), (new ExpProbe::Base()).v()); }"));

# --- Empty public subnamespaces in builtin namespaces (AOT deserializeNamespaces -> runtimeAdd path) ---
printf("BnsEmptySub exports empty subnamespaces: %s\n", eval_result(
    "%modern\n%requires BnsEmptySub\n%requires reflection\n"
    "string sub run() { return sprintf(\"%s/%s\", Reflection::Namespace::forName(\"Qore::EmptySub\").getPathName(), "
    "Reflection::Namespace::forName(\"ExpProbe::BuiltinSub::EmptyNestedSub\").getPathName()); }"));
printf("BnsEmptySub hides BuiltinSub::subf(): %s\n",
    parse_result("%requires BnsEmptySub\nExpProbe::BuiltinSub::subf();"));
printf("BnsEmptySub then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsEmptySub\n%requires exportprobe\n"
    "string sub run() { return string(ExpProbe::BuiltinSub::subf()); }"));

# --- Chained extension of imported builtin shell without requiring exportprobe ---
printf("BnsBinChain exports: %s\n", eval_result(
    "%modern\n%requires BnsBinChain\n"
    "string sub run() { return sprintf(\"%d/%d\", (new ExpProbe::K3()).z(), ExpProbe::CHAIN_C); }"));
printf("BnsBinChain hides BnsBin::K2: %s\n", parse_result("%requires BnsBinChain\nnew ExpProbe::K2();"));
printf("BnsBinChain hides Base: %s\n", parse_result("%requires BnsBinChain\nnew ExpProbe::Base();"));
printf("BnsBinChain then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsBinChain\n%requires exportprobe\n"
    "string sub run() { return sprintf(\"%d/%d/%d/%d\", (new ExpProbe::K3()).z(), ExpProbe::CHAIN_C, "
    "(new ExpProbe::Base()).v(), ExpProbe::BuiltinSub::subf()); }"));
printf("BnsBinChain then BnsBinChainDup conflict: %s\n",
    parse_result("%requires BnsBinChain\n%requires BnsBinChainDup\nint x = ExpProbe::CHAIN_C;"));
printf("BnsBinChainDup then BnsBinChain conflict: %s\n",
    parse_result("%requires BnsBinChainDup\n%requires BnsBinChain\nint x = ExpProbe::CHAIN_C;"));

# --- Isolation: BnsNone exports nothing into builtin namespaces and allows later exportprobe load ---
printf("Qore::QK without BnsQore: %s\n", parse_result("%requires BnsNone\nnew Qore::QK();"));
printf("ExpProbe::K2 without BnsBin: %s\n", parse_result("%requires BnsNone\nnew ExpProbe::K2();"));
printf("ExpProbe::Base with only BnsNone: %s\n", parse_result("%requires BnsNone\nnew ExpProbe::Base();"));
printf("Qore::ExpProbeQ::f() with only BnsNone: %s\n", parse_result("%requires BnsNone\nQore::ExpProbeQ::f();"));
printf("BnsNone then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsNone\n%requires exportprobe\n"
    "string sub run() { hash<ExpProbe::BuiltinInfo> h(); return sprintf(\"%d/%d/%d/%d/%d/%d\", "
    "(new ExpProbe::Base()).v(), Qore::ExpProbeQ::f(), h.x, ExpProbe::BUILTIN_CONST, "
    "ExpProbe::BuiltinEnum::BE_A, ExpProbe::BuiltinSub::subf()); }"));

# --- Coexistence with exportprobe in BOTH import orders (clean Program, no pre-existing shells) ---
printf("exportprobe then BnsQore+BnsBin: %s\n", eval_result(
    "%modern\n%requires exportprobe\n%requires BnsQore\n%requires BnsBin\n"
    "string sub run() { hash<ExpProbe::BuiltinInfo> bi(); hash<Qore::QHd> qh(); hash<ExpProbe::BHd> bh(); "
    "return sprintf(\"%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d\", (new ExpProbe::Base()).v(), Qore::ExpProbeQ::f(), "
    "bi.x, ExpProbe::BUILTIN_CONST, ExpProbe::BuiltinEnum::BE_A, ExpProbe::BuiltinSub::subf(), "
    "ExpProbe::BuiltinSub::userSubF(), (new ExpProbe::K2()).w(), Qore::ExpProbeQ::g(), (new Qore::QK()).v(), "
    "qh.a, bh.x, Qore::QEnum::B, ExpProbe::BEnum::E2); }"));
printf("BnsQore+BnsBin then exportprobe: %s\n", eval_result(
    "%modern\n%requires BnsQore\n%requires BnsBin\n%requires exportprobe\n"
    "string sub run() { hash<ExpProbe::BuiltinInfo> bi(); hash<Qore::QHd> qh(); hash<ExpProbe::BHd> bh(); "
    "return sprintf(\"%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d/%d\", (new ExpProbe::Base()).v(), Qore::ExpProbeQ::f(), "
    "bi.x, ExpProbe::BUILTIN_CONST, ExpProbe::BuiltinEnum::BE_A, ExpProbe::BuiltinSub::subf(), "
    "ExpProbe::BuiltinSub::userSubF(), (new ExpProbe::K2()).w(), Qore::ExpProbeQ::g(), (new Qore::QK()).v(), "
    "qh.a, bh.x, Qore::QEnum::B, ExpProbe::BEnum::E2); }"));

# --- Reexporting exportprobe while declaring in ExpProbe ---
printf("BnsBinReexp: %s\n", eval_result(
    "%modern\n%requires BnsBinReexp\n"
    "string sub run() { return sprintf(\"%d/%d/%d\", (new ExpProbe::KReexp()).r(), (new ExpProbe::Base()).v(), "
    "ExpProbe::BuiltinSub::subf()); }"));

# --- File-scope static QoreNamespace binary module (reflection) ---
printf("BnsRefl without reflection hides Class: %s\n",
    parse_result("%requires BnsRefl\nReflection::Class::forName(\"Qore::Thread::Mutex\");"));
printf("BnsRefl exports rhelper: %s\n", eval_result(
    "%modern\n%requires BnsRefl\nstring sub run() { return string(Qore::Reflection::rhelper()); }"));
printf("BnsRefl then reflection: %s\n", eval_result(
    "%modern\n%requires BnsRefl\n%requires reflection\n"
    "string sub run() { return sprintf(\"%d/%s\", Qore::Reflection::rhelper(), "
    "Reflection::Class::forName(\"Qore::Thread::Mutex\").getName()); }"));

# --- Builtin hashdecls in Qore must not be scanned as user exports (PO_NO_INHERIT_SYSTEM_HASHDECLS) ---
{
    Program p(PO_NEW_STYLE | PO_NO_USER_API | PO_NO_INHERIT_SYSTEM_HASHDECLS);
    p.parse("%modern\npublic namespace Qore { hashdecl StatInfo { int my_field = 99; } }\n"
        "int sub own_stat() { hash<Qore::StatInfo> s(); return s.my_field; }", "no-sys-hd");
    p.loadModule("BnsQore");
    printf("PO_NO_INHERIT_SYSTEM_HASHDECLS merge: %d/%d\n", p.callFunction("own_stat"), p.callFunction("Qore::qf"));
}

# --- Runtime importClass / importHashDecl into builtin Qore namespace exported via user module ---
{
    Program mod_cls(PO_NEW_STYLE | PO_NO_USER_API);
    mod_cls.importClass("DynQClass", "Qore::DynQClass", False, CSP_SETPUB);
    Program imp_cls(PO_NEW_STYLE | PO_NO_USER_API);
    imp_cls.loadUserModuleWithProgram(get_script_dir() + "/BnsEmptyClsMod.qm", mod_cls);
    imp_cls.parse("%modern\nint sub run() { return (new Qore::DynQClass()).val(); }", "use-dyn-cls");
    printf("runtimeImportClass into Qore export: %d\n", imp_cls.callFunction("run"));

    Program mod_hd(PO_NEW_STYLE | PO_NO_USER_API);
    mod_hd.importHashDecl("DynQHd", "Qore::DynQHd");
    Program imp_hd(PO_NEW_STYLE | PO_NO_USER_API);
    imp_hd.loadUserModuleWithProgram(get_script_dir() + "/BnsEmptyHdMod.qm", mod_hd);
    imp_hd.parse("%modern\nint sub run() { hash<Qore::DynQHd> h(); return h.v; }", "use-dyn-hd");
    printf("runtimeImportHashDecl into Qore export: %d\n", imp_hd.callFunction("run"));
}

# --- Public thread_local in builtin namespace inside a module is still rejected ---
{
    Program p(PO_NEW_STYLE | PO_NO_USER_API);
    string res = "loaded";
    try {
        p.loadModule(get_script_dir() + "/BnsBadTl.qm");
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err;
    }
    printf("module public thread_local in Qore: %s\n", res);
}

# --- Direct scanExportedThreadLocals() check on builtin Qore:: via loadUserModuleWithProgram() ---
{
    Program mod_tl(PO_NEW_STYLE | PO_NO_USER_API);
    mod_tl.parsePending("%modern\npublic namespace Qore { public thread_local int qtl_direct; }", "decl-qtl");
    Program imp_tl(PO_NEW_STYLE | PO_NO_USER_API);
    string res = "loaded";
    try {
        imp_tl.loadUserModuleWithProgram(get_script_dir() + "/BnsEmptyTlMod.qm", mod_tl);
    } catch (hash<ExceptionInfo> ex) {
        res = ex.err + (ex.desc =~ /Qore::qtl_direct/ ? " (Qore::qtl_direct)" : ": " + ex.desc);
    }
    printf("scanExportedThreadLocals in Qore: %s\n", res);
}
