#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# runs RsaM::all() from a sandboxed caller Program (qore#8682, qore#8704)
# args: <caller kind: "restricted" (a sandbox and restrictive parse options) or "sandboxed" (a sandbox only)>
#       <execution mode of the caller Program or "default">

%modern
%requires reflection
%requires RsaB
%requires RsaM

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

const CallerOptions = {
    # restrictive parse options make the module calls of the caller set the module call state
    "restricted": PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION | PO_NO_EXTERNAL_INFO,
    # with a sandbox only, the module calls of the caller set no module Program (qore#8704)
    "sandboxed": PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS,
};

string kind = shift ARGV;
string mode = shift ARGV;
if (!exists CallerOptions{kind}) {
    throw "CALLER-KIND-ERROR", sprintf("unknown caller kind %y; expecting one of %y", kind, keys CallerOptions);
}
%ifdef QoreDebug
code raw_dbg_builtin = \dbg_caller_app_id();
%else
code raw_dbg_builtin = int sub () { return -2; };
%endif
code cap_builtin = SandboxManager::createSystemPolicyCall(raw_dbg_builtin);
code cap_module = SandboxManager::createSystemPolicyCall(\RsaB::app());
*Reflection::Function host_dbg = Option::HAVE_LIBRARY_DEBUGGING
    # debug-builtin-guard: guarded by Option::HAVE_LIBRARY_DEBUGGING
    ? Reflection::Function::forName("dbg_caller_app_id") : NOTHING;
code top_b_ref = \RsaB::app();
code top_host_dbg_ref = host_dbg ? \host_dbg.call() : int sub () { return -2; };
code cap_refl_builtin = SandboxManager::createSystemPolicyCall(top_host_dbg_ref);

hash<string, int> sub host_direct_sp(code sp2_app_ref, *code b_app_ref) {
    hash<string, int> res = {
        "builtin": SandboxManager::callWithSystemPolicy(raw_dbg_builtin),
        "module": SandboxManager::callWithSystemPolicy(top_b_ref),
        "refl": SandboxManager::callWithSystemPolicy(top_host_dbg_ref),
        "sp2": SandboxManager::callWithSystemPolicy(sp2_app_ref),
    };
    if (b_app_ref) {
        res.b_refl = SandboxManager::callWithSystemPolicy(b_app_ref);
    }
    return res;
}

auto sub host_unelevated_call(code c) {
    return c();
}
int host_id = raw_dbg_builtin();
if (Option::HAVE_LIBRARY_DEBUGGING) {
    int hb = cap_builtin();
    int b_id = RsaB::app();
    int hm = cap_module();
    int hr = cap_refl_builtin();
    *int hc = get_call_context().applicationId();
    if (host_id <= 0 || hb != host_id || exists hc || b_id <= 0 || b_id == host_id || hm != b_id || hr != host_id) {
        throw "PREMISE-ERROR", sprintf("expected host_id=%d, b_id=%d; got builtin=%d ctx=%y module=%d refl=%d",
            host_id, b_id, hb, hc, hm, hr);
    }
}
Program p(CallerOptions{kind});
SandboxManager mgr();
# the code of RsaB reads the application with an uncontrolled API of the debug library
mgr.setUncontrolledApiPolicy(True);
p.setSandboxManager(mgr);
if (exists Modes{mode}) {
    p.setExecMode(Modes{mode});
}
p.parse("%requires RsaM
sub t(int id, int host_id, code cap_b, code cap_m, code cap_rb) { RsaM::all(id, host_id, cap_b, cap_m, cap_rb); }
*int sub cap0(code c) { return RsaM::runCap0(c); }
hash<string, auto> sub host_mod_sp(code cb) { return RsaM::viaHostModSysPolicy(cb); }
hash<string, auto> sub host_mod_sp_thr(code cb) { return RsaM::viaHostModSysPolicyThread(cb); }
hash<string, auto> sub host_bg_mod_sp(code cb) { return RsaM::viaHostBgModSysPolicy(cb); }
hash<string, int> sub pp_mod_sp() { return RsaM::viaPpModSysPolicy(); }
hash<string, auto> sub pp_mod_sp_thr() { return RsaM::viaPpModSysPolicyThread(); }
hash<string, auto> sub outer_mod_cap(code cb) { return RsaM::viaOuterModCap(cb); }
hash<string, *string> sub refl_app_mismatch(code mod_ctx, code wcc) { return RsaM::runReflAppMismatch(mod_ctx, wcc); }
hash<string, int> sub cap2_hash(code c, code a, *code b) { return c(a, b); }
int sub cap1(code c, string a) { return RsaM::runCap1(c, a); }
int sub cap1_refl(code c, string a) { return RsaM::runCap1InRefl(c, a); }
*int sub cap0_ctx_app(code c) { return RsaM::runCap0CtxApp(c); }
*int sub gov(code cg, code f, Program g) { return RsaM::runGov(cg, f, g); }
int sub gov_refl(code cg, code f, Program g) { return RsaM::runGovInRefl(cg, f, g); }
hash<string, string> sub b_refl(int id, int host_id) { return RsaM::runBRefl(id, host_id); }", "caller");
p.callFunction("t", p.getProgramId(), host_id, cap_builtin, cap_module, cap_refl_builtin);
if (Option::HAVE_LIBRARY_DEBUGGING) {
    # host system-policy capability targeting a sandboxed Program must attribute to that target, not outer caller,
    # both directly and while reflection_app is active; a CallContext captured inside an elevated reflection call
    # must not leak the outer sandboxed caller's application ID
    Program sp2(PO_NEW_STYLE);
    SandboxManager smgr2();
    smgr2.setUncontrolledApiPolicy(True);
    sp2.setSandboxManager(smgr2);
    sp2.parse("%modern\n%requires RsaB\n", "rsa-elevated-target");
    Reflection::Function sp2_app = Reflection::Function::forName(sp2, "RsaB::app");
    # debug-builtin-guard: guarded by Option::HAVE_LIBRARY_DEBUGGING
    Reflection::Function sp2_dbg = Reflection::Function::forName(sp2, "dbg_caller_app_id");
    Reflection::Function sp2_ctx = Reflection::Function::forName(sp2, "Qore::get_call_context");
    code cap_sp_refl = SandboxManager::createSystemPolicyCall(\sp2_app.call());
    code cap_sp_dbg_refl = SandboxManager::createSystemPolicyCall(\sp2_dbg.call());
    code cap_sp_ctx = SandboxManager::createSystemPolicyCall(\sp2_ctx.call());
    code cap_sp_call = SandboxManager::createSystemPolicyCall(\sp2.callFunction());
    int sp2_id = sp2.getProgramId();
    int sr = p.callFunction("cap0", cap_sp_refl);
    int sdr = p.callFunction("cap0", cap_sp_dbg_refl);
    int sc = p.callFunction("cap1", cap_sp_call, "RsaB::app");
    int scr = p.callFunction("cap1_refl", cap_sp_call, "RsaB::app");
    # debug-builtin-guard: guarded by Option::HAVE_LIBRARY_DEBUGGING
    int sdc = p.callFunction("cap1", cap_sp_call, "dbg_caller_app_id");
    *int sctx = p.callFunction("cap0_ctx_app", cap_sp_ctx);
    Reflection::Function host_app_fn = Reflection::Function::forName("RsaB::app");
    code cap_host_refl_app = SandboxManager::createSystemPolicyCall(\host_app_fn.call());
    int sha = p.callFunction("cap0", cap_host_refl_app);
    # host system-policy capability wrapping an instance method of a module class must keep host_id (not leak outer
    # sandboxed caller's app ID via stale call_program_context)
    RsaB::C host_c();
    code cap_host_inst = SandboxManager::createSystemPolicyCall(\host_c.instApp());
    int shi = p.callFunction("cap0", cap_host_inst);
    if (sr != sp2_id || sdr != sp2_id || sc != sp2_id || scr != sp2_id || sdc != sp2_id || exists sctx
            || sha != host_id || shi != host_id) {
        throw "ELEVATED-TARGET-ERROR", sprintf("expected sp2_id=%d (ctx=NOTHING, host-refl=%d, host-inst=%d), got "
            "refl=%d dbg-refl=%d call=%d call-in-refl=%d dbg-call=%d ctx=%y host-refl-app=%d host-inst=%d "
            "(caller=%d host=%d)", sp2_id, host_id, host_id, sr, sdr, sc, scr, sdc, sctx, sha, shi,
            p.getProgramId(), host_id);
    }
    # 1) un-elevated host callback or unsandboxed helper Program pp below module RsaM's own callWithSystemPolicy()
    #    must NOT leak host_id or pp's Program ID into RsaM's callWithSystemPolicy() — stays caller's app ID on the
    #    caller thread and no-app (0 or -1 / QORE_NO_PROGRAM_ID) on a module-started background thread
    hash<string, auto> uhost = p.callFunction("host_mod_sp", \host_unelevated_call());
    hash<string, int> upp = p.callFunction("pp_mod_sp");
    hash<string, auto> uhost_t = p.callFunction("host_mod_sp_thr", \host_unelevated_call());
    hash<string, auto> uhost_bg = p.callFunction("host_bg_mod_sp", \host_unelevated_call());
    hash<string, auto> upp_t = p.callFunction("pp_mod_sp_thr");
    int caller_id = p.getProgramId();
    code is_no_app = bool sub (auto v) { return v.typeCode() == NT_INT && (v == 0 || v == -1); };
    if (uhost.builtin != caller_id || uhost.module != caller_id
            || upp.builtin != caller_id || upp.module != caller_id
            || !is_no_app(uhost_t.builtin) || !is_no_app(uhost_t.module)
            || !is_no_app(uhost_bg.builtin) || !is_no_app(uhost_bg.module)
            || !is_no_app(upp_t.builtin) || !is_no_app(upp_t.module)) {
        throw "MODULE-SYS-POLICY-LEAK-ERROR", sprintf("expected caller_id=%d (thread in {0,-1}), got uhost=%y upp=%y "
            "uhost_t=%y uhost_bg=%y upp_t=%y (host=%d)", caller_id, uhost, upp, uhost_t, uhost_bg, upp_t, host_id);
    }
    # 1b) module-owned createSystemPolicyCall(\RsaB::app() / \mod_c.instApp()) below an un-elevated host or helper
    #     Program pp must not steal that outer Program's application ID via stale call_program_context
    hash<string, auto> omc = p.callFunction("outer_mod_cap", \host_unelevated_call());
    if (!is_no_app(omc.host_thr) || !is_no_app(omc.pp_thr) || omc.pp_call != caller_id
            || !is_no_app(omc.inst_host_thr) || !is_no_app(omc.inst_pp_thr) || omc.inst_pp_call != caller_id) {
        throw "MODULE-CAP-LEAK-ERROR", sprintf("expected thread caps in {0,-1} and pp_call caps=%d, got %y (host=%d)",
            caller_id, omc, host_id);
    }
    # 2) direct SandboxManager::callWithSystemPolicy() called by trusted host itself (above the policy barrier)
    #    keeps host_id for builtin, module, and reflection calls, and sp2_id for a sandboxed target
    code sp2_app_ref = \sp2_app.call();
    *Reflection::Function b_app_fn_dh = kind == "sandboxed" ? RsaB::appFunc() : NOTHING;
    *code b_app_ref = b_app_fn_dh ? \b_app_fn_dh.call() : NOTHING;
    hash<string, int> dh = p.callFunction("cap2_hash", \host_direct_sp(), sp2_app_ref, b_app_ref);
    if (dh.builtin != host_id || dh.module != host_id || dh.refl != host_id || dh.sp2 != sp2_id
            || (kind == "sandboxed" && dh.b_refl != host_id)) {
        throw "DIRECT-SYS-POLICY-ERROR", sprintf("expected host_id=%d sp2_id=%d, got %y (caller=%d)",
            host_id, sp2_id, dh, caller_id);
    }
    hash<string, string> br = p.callFunction("b_refl", p.getProgramId(), host_id);
    if (kind == "restricted") {
        if (br.b != "REFLECTION-ACCESS-ERROR" || br.b_thread != "REFLECTION-ACCESS-ERROR") {
            throw "RESTRICTED-REFL-ERROR", sprintf("expected REFLECTION-ACCESS-ERROR for restricted caller "
                "reflecting onto RsaB, got %y", br);
        }
    } else {
        if (br.b != "caller" || br.b_thread != "none") {
            throw "SANDBOXED-B-REFL-ERROR", sprintf("expected b=caller b_thread=none, got %y", br);
        }
    }
}
if (kind == "sandboxed" && Option::HAVE_LIBRARY_DEBUGGING) {
    # sandbox-only caller (unlike "restricted", whose PO_NO_EXTERNAL_INFO is refused by reflection onto RsaB and by
    # callGovernedComposed() via qore_get_calling_code_restrictions()):
    # 1) host system-policy capability reflecting onto RsaB's module Program directly keeps host attribution
    Reflection::Function b_app_fn = RsaB::appFunc();
    Reflection::Function b_ctx_fn = RsaB::appCtxFunc();
    code cap_b_refl_app = SandboxManager::createSystemPolicyCall(\b_app_fn.call());
    code cap_b_refl_ctx = SandboxManager::createSystemPolicyCall(\b_ctx_fn.call());
    int sba = p.callFunction("cap0", cap_b_refl_app);
    *int sbc = p.callFunction("cap0", cap_b_refl_ctx);
    if (sba != host_id || sbc != host_id) {
        throw "ELEVATED-MODULE-REFL-ERROR", sprintf("expected host_id=%d, got b-refl-app=%d b-refl-ctx=%y "
            "(caller=%d)", host_id, sba, sbc, p.getProgramId());
    }
    # 2) host's createSystemPolicyCall(\SandboxManager::callGovernedComposed()) via module code (direct, reflection
    # builtin on RsaB, reflection module Qore func, and inside a reflection CallContext) keeps the governed Program's app
    Program gp(PO_NEW_STYLE);
    SandboxManager gmgr();
    gmgr.setUncontrolledApiPolicy(True);
    gp.setSandboxManager(gmgr);
    code cap_gov = SandboxManager::createSystemPolicyCall(\SandboxManager::callGovernedComposed());
    *Reflection::Function bf = RsaB::dbgFunc();
    int gid = gp.getProgramId();
    int gb = p.callFunction("gov", cap_gov, raw_dbg_builtin, gp);
    int gm = p.callFunction("gov", cap_gov, \RsaB::app(), gp);
    int gr = p.callFunction("gov", cap_gov, \bf.call(), gp);
    int gma = p.callFunction("gov", cap_gov, \b_app_fn.call(), gp);
    *int gmc = p.callFunction("gov", cap_gov, \b_ctx_fn.call(), gp);
    int grm = p.callFunction("gov_refl", cap_gov, \RsaB::app(), gp);
    if (gb != gid || gm != gid || gr != gid || gma != gid || gmc != gid || grm != gid) {
        throw "GOVERNED-APP-ERROR", sprintf("expected governed id=%d, got builtin=%d module=%d refl=%d "
            "mod-refl-app=%d mod-refl-ctx=%y in-refl=%d (caller=%d host=%d)",
            gid, gb, gm, gr, gma, gmc, grm, p.getProgramId(), host_id);
    }
    # 3) negative CallContext::coversRestrictionsOf() test: ctx_refl (reflection_app = true, sandboxed = true,
    #    app_pgm_id = 0) captured on a module-started thread via RsaM's createSystemPolicyCall(\mm_ctx.call())
    #    must be rejected when applied on the same thread via host's createSystemPolicyCall(\sp3_wcc.call())
    #    (reflection_app = false, sandboxed = true, app_pgm_id = 0, identical sp3 and sandbox) with
    #    PERMISSION-DENIED from coversRestrictionsOf()
    Program sp3(PO_MODERN);
    sp3.setSandboxManager(mgr);
    sp3.parse("%modern\n%requires RsaB\n", "rsa-refl-app-mismatch");
    code cap_mod_mm_ctx = RsaM::makeModCtxCap(sp3);
    Reflection::Function sp3_wcc = Reflection::Function::forName(sp3, "Qore::with_call_context");
    code cap_host_mm_wcc = SandboxManager::createSystemPolicyCall(\sp3_wcc.call());
    hash<string, *string> mm = p.callFunction("refl_app_mismatch", cap_mod_mm_ctx, cap_host_mm_wcc);
    if (mm.err != "PERMISSION-DENIED"
            || mm.desc != "the call context does not have all the restrictions of the running code, which cannot run work in it") {
        throw "REFL-APP-MISMATCH-ERROR", sprintf("expected PERMISSION-DENIED from coversRestrictionsOf(), got %y", mm);
    }
}
