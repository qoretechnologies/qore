#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of host-attestation.qtest: a host service that asks its host attestation (HostAttestation, qore#8257)
# reached by the host's own code (directly, through library code, on threads, in tasks, in asynchronous I/O timers,
# through host-owned queues) and by tenants (restricted by their options, sandboxed with a restricting or a trusting
# sandbox, unrestricted but not allowed) in every way that the attestation must refuse; prints "<case>=<result>".  The
# argument is the execution mode of the tenant Programs that it creates (default: ast)

%modern
%no-child-restrictions

%requires AttLib

#! the code of each tenant
const TenantCode = "%modern
auto sub t_call(code c) { return c(); }
auto sub t_module(code m, code c) { return m(c); }
auto sub t_thread(code c) { Queue q(); background q.push(c()); return q.get(); }
auto sub t_task(code c) { ThreadPool tp(1); Queue q(); tp.submit(auto sub () { q.push(c()); }); auto v = q.get(); tp.stop(); return v; }
auto sub t_svc(code svc, code c) { return svc(c); }
auto sub t_svc0(code svc) { return svc(); }
code sub t_closure(code c) { return auto sub () { return c(); }; }
code sub t_ref() { return \\svc(); }
code sub t_mref(object o) { return \\o.run(); }
auto sub t_hold(object a) { return a.checkReason(); }
auto sub t_capture_hold(object a) { return a.capture(); }
auto sub t_runwith(object a, object s, code c) { try { return a.runWith(s, c); } catch (hash<ExceptionInfo> ex) { return ex.err; } }
sub t_submit(object tp, code c) { tp.submit(c); }
object sub t_job() { return new HostJob(); }
our *code g_ref;
sub t_store_global() { g_ref = \\svc(); }
sub t_store_tld() { save_thread_data({\"r\": \\svc()}); }
code sub t_get_tld() { return get_thread_data(\"r\"); }
sub t_throw() { throw \"TENANT-ERROR\", \"tenant\", \\svc(); }
class TenantDtor { private { Queue q; } constructor(Queue q) { self.q = q; } destructor() { q.push(svc()); } }
sub t_destruct(Queue q) { TenantDtor t(q); }
sub t_delete(object o) { delete o; }
class TenantObj {}
object sub t_new_obj() { return new TenantObj(); }
";

#! the attestation of the host, created on the main thread
our HostAttestation A;
#! an attestation whose allowed Program is deleted
our HostAttestation A5;
#! a second attestation of the host, whose allowed set has an unrestricted tenant
our HostAttestation A2;
#! two more attestations of the host, each with another unrestricted tenant in its allowed set
our HostAttestation A3;
our HostAttestation A4;

#! the host service: the reason of the attestation for its caller, "OK" if attested
string sub svc() {
    return A.checkReason();
}

#! as svc(), for the second attestation
string sub svc2() {
    return A2.checkReason();
}

#! as svc(), for the attestation whose allowed Program is deleted
string sub svc5() {
    return A5.checkReason();
}

#! as svc(), for the third attestation
string sub svc3() {
    return A3.checkReason();
}

#! a host class whose destructor asks the service
class HostDtor {
    private {
        Queue q;
    }

    constructor(Queue q) {
        self.q = q;
    }

    destructor() {
        q.push(svc());
    }
}

#! a host class whose method asks the service
class HostJob {
    string run() {
        return svc();
    }
}

#! a service of the host: runs the code on a thread that it starts for its caller
auto sub svc_thread(code c) {
    Queue q();
    background q.push(c());
    return q.get();
}

#! a service of the host: runs the code in a task that it submits for its caller
auto sub svc_task(code c) {
    ThreadPool tp(1);
    Queue q();
    tp.submit(auto sub () { q.push(c()); });
    auto v = q.get();
    tp.stop();
    return v;
}

#! a service of the host: runs the code in an asynchronous I/O timer that it adds for its caller
auto sub svc_timer(code c) {
    Queue q();
    AsyncIoController::addTimer(now_us(), auto sub () { q.push(c()); });
    return q.get();
}

#! a service of the host: creates a host closure that asks the service, and returns it
code sub svc_make() {
    return auto sub () { return svc(); };
}

#! a service of the host: creates a host closure that asks the fifth service, and returns it
code sub svc5_make() {
    return auto sub () { return svc5(); };
}

#! a service of the host: captures a snapshot for its caller's work
HostAttestationSnapshot sub svc_capture() {
    return A.capture();
}

#! a service of the host: creates an attestation for its caller
string sub svc_create() {
    try {
        SandboxManager::createHostAttestation();
        return "created";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! the execution modes of the tenant Programs
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! returns a tenant Program
Program sub tenant(int po, *SandboxManager sm, string mode) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | po, True);
    p.setExecMode(Modes{mode});
    if (sm) {
        p.setSandboxManager(sm);
    }
    p.importFunction("svc");
    p.importClass("HostJob");
    p.importClass("HostDtor");
    p.parse(TenantCode, "tenant");
    return p;
}

#! an application object of the host that registers a callback bound to itself (qore#7882)
class HostRegApp {
    sig() {
    }
}

#! the number of the keys of reg_bound()
our int reg_count = 0;

#! the host registers a method reference bound to a new object of its own in the application registry on the calling
#! thread: "host" if the object stays the host's (not marked registered, qore#7882), "marked" otherwise; a reference
#! that the host creates on a thread that a tenant started has the host attestation's tag (qore#8257), which is no
#! provenance for the registration
string sub reg_bound() {
    string k = sprintf("host-attestation-reg-%d", ++reg_count);
    HostRegApp app();
    set_app_registry(k, \app.sig());
    string rv = SandboxManager::isRegisteredObject(app) ? "marked" : "host";
    set_app_registry(k, NOTHING);
    return rv;
}

#! creates a method reference bound to a new object of the host on the calling thread, to register later
hash<auto> sub reg_make() {
    HostRegApp app();
    return {"app": app, "ref": \app.sig()};
}

#! the host registers a reference that reg_make() created: as reg_bound()
string sub reg_made(hash<auto> h) {
    string k = sprintf("host-attestation-reg-%d", ++reg_count);
    set_app_registry(k, h.ref);
    string rv = SandboxManager::isRegisteredObject(h.app) ? "marked" : "host";
    set_app_registry(k, NOTHING);
    return rv;
}

#! the registration rows of reg_bound() on the main thread and on the threads of tenants that are restricted by their
#! options only and that are unrestricted but outside the attestations' allowed sets, before and after the attestation
#! exists
sub reg_rows(reference<hash<string, auto>> results, string stage, Program restricted, Program unrestricted) {
    results{"registration-main-" + stage} = reg_bound();
    results{"registration-restricted-thread-" + stage} = restricted.callFunction("t_thread", \reg_bound());
    results{"registration-unrestricted-thread-" + stage} = unrestricted.callFunction("t_thread", \reg_bound());
}

#! an object of a library class that the host created
our AttLib::NetProbe net_probe();

#! the host calls a method of its library object: True if the method runs for code restricted from the network
bool sub net_probe_call() {
    return net_probe.restricted();
}

#! creates a reference to net_probe_call() on the calling thread
code sub net_probe_make() {
    return \net_probe_call();
}

#! a trusting sandbox (code safety: uncontrolled APIs allowed)
SandboxManager sub trusting() {
    SandboxManager sm();
    sm.setUncontrolledApiPolicy(True);
    return sm;
}

string mode = ARGV[0] ?? "ast";

hash<string, auto> results;

# before the attestation exists: a tenant's reference to the host service, replayed later, and a thread of the host
Program early = tenant(PO_NO_NETWORK, NOTHING, mode);
code early_ref = early.callFunction("t_ref");
Queue early_go();
Queue early_done();
background (auto sub () {
    early_go.get();
    early_done.push(svc());
    early_done.push(svc_create());
    # a thread that the early thread starts after the attestation exists: its root is the early thread's origin
    Queue q();
    background q.push(svc());
    early_done.push(q.get());
})();

%ifdef QoreDebug
# a host closure that a sandbox manager governs the creation of on the thread of an unrestricted tenant, before the
# attestation exists: it has a provenance entry and the unclean origin of the thread; the lookup tags the entry
# (refused for its provenance in any case)
code governed_closure;
{
    Program gu = tenant(0, NOTHING, mode);
    Program gs = tenant(0, trusting(), mode);
    governed_closure = gu.callFunction("t_thread", code sub () {
        return SandboxManager::callGoverned(\svc_make(), gs);
    });
}
%endif

# the host's registration of a callback bound to its own object (qore#7882), before the attestation exists
Program reg_restricted = tenant(PO_NO_NETWORK, NOTHING, mode);
Program reg_unrestricted = tenant(0, NOTHING, mode);
reg_rows(\results, "before", reg_restricted, reg_unrestricted);
# references that the host creates on the tenants' threads before the attestation exists, registered after it
hash<auto> reg_restricted_early = reg_restricted.callFunction("t_thread", \reg_make());
hash<auto> reg_unrestricted_early = reg_unrestricted.callFunction("t_thread", \reg_make());

# library code creates an attestation before the host does
string module_create_before = AttLib::create_attestation();

A = SandboxManager::createHostAttestation();

early_go.push(True);
results."module-create-before" = module_create_before;
results."module-create-after" = AttLib::create_attestation();
results."early-thread" = early_done.get();
results."early-thread-create" = early_done.get();
results."early-thread-child" = early_done.get();
results."early-ref-replay" = early_ref();
# the registration after the attestation exists
reg_rows(\results, "after", reg_restricted, reg_unrestricted);
results."registration-restricted-thread-early" = reg_made(reg_restricted_early);
results."registration-unrestricted-thread-early" = reg_made(reg_unrestricted_early);
remove reg_restricted_early;
remove reg_unrestricted_early;
# a reference to library code that restricted code created calls a host reference whose code calls a method of the
# host's library object: the method runs for the restricted code, also when the host reference has only the
# attestation's tag (created on a thread that a tenant started), which is no provenance for the decision (qore#8257)
{
    Program lp(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_NETWORK, True);
    lp.setExecMode(Modes{mode});
    lp.parse("%modern
%requires AttLib
auto sub t_modref(code c) { code m = \\AttLib::call(); return m(c); }
", "lent-tenant");
    results."lent-modref-clean-ref" = lp.callFunction("t_modref", \net_probe_call());
    results."lent-modref-tagged-ref" = lp.callFunction("t_modref",
        reg_unrestricted.callFunction("t_thread", \net_probe_make()));
}

# the positive cases: the host's own code
results."host-direct" = svc();
results."host-free" = SandboxManager::isCallChainFreeOfRestrictedCode();
results."host-module" = AttLib::call(\svc());
results."host-thread" = svc_thread(\svc());
results."host-thread-nested" = svc_thread(auto sub () { return svc_thread(\svc()); });
results."host-task" = svc_task(\svc());
results."host-timer" = svc_timer(\svc());
results."host-module-thread" = AttLib::call_in_background(\svc());
results."host-system-policy" = SandboxManager::callWithSystemPolicy(\svc());
# host work started inside a system policy: its context is the host's (qore#8256 helper)
results."host-system-policy-thread" = SandboxManager::callWithSystemPolicy(
    auto sub () { return svc_thread(\svc()); });
results."host-system-policy-task" = SandboxManager::callWithSystemPolicy(
    auto sub () { return svc_task(\svc()); });
results."host-system-policy-timer" = SandboxManager::callWithSystemPolicy(
    auto sub () { return svc_timer(\svc()); });
{
    AttLib::add_listener(\svc());
    results."host-listener" = AttLib::fire()[0];
    AttLib::clear_listeners();
}
results."host-made-closure" = svc_make()();

# host-owned queue: capture() and runWith()
{
    HostAttestationSnapshot snap = A.capture();
    results."runwith-clean-thread" = svc_thread(auto sub () { return A.runWith(snap, \svc()); });
    results."runwith-clean-main" = A.runWith(snap, \svc());
}

# a reused pool worker: an attested item, then an item of a tenant, then an attested item again
{
    ThreadPool tp(1, 1, 1);
    Program p = tenant(PO_NO_NETWORK, NOTHING, mode);
    Queue q();
    tp.submit(auto sub () { q.push({"tid": gettid(), "r": svc()}); });
    hash<auto> h1 = q.get();
    p.callFunction("t_submit", tp, auto sub () { q.push({"tid": gettid(), "r": svc()}); });
    hash<auto> h2 = q.get();
    tp.submit(auto sub () { q.push({"tid": gettid(), "r": svc()}); });
    hash<auto> h3 = q.get();
    tp.stop();
    results."reused-worker-1" = h1.r;
    results."reused-worker-2" = h2.r;
    results."reused-worker-3" = h3.r;
    results."reused-worker-same-thread" = h1.tid == h2.tid && h1.tid == h3.tid;
}

# the tenants
foreach list<auto> t in (("restricted", PO_NO_NETWORK, NOTHING), ("sandboxed", 0, new SandboxManager()),
        ("trusting", 0, trusting()), ("unrestricted", 0, NOTHING)) {
    string tn = t[0];
    Program p = tenant(t[1], t[2], mode);
    results{tn + "-call"} = p.callFunction("t_call", \svc());
    results{tn + "-free"} = p.callFunction("t_call", \SandboxManager::isCallChainFreeOfRestrictedCode());
    results{tn + "-module"} = p.callFunction("t_module", \AttLib::call(), \svc());
    results{tn + "-thread"} = p.callFunction("t_thread", \svc());
    results{tn + "-thread-module"} = p.callFunction("t_thread", auto sub () { return AttLib::call(\svc()); });
    results{tn + "-task"} = p.callFunction("t_task", \svc());
    results{tn + "-svc-thread"} = p.callFunction("t_svc", \svc_thread(), \svc());
    results{tn + "-svc-task"} = p.callFunction("t_svc", \svc_task(), \svc());
    results{tn + "-svc-timer"} = p.callFunction("t_svc", \svc_timer(), \svc());
    # a closure of the tenant that the host runs later
    code tc = p.callFunction("t_closure", \svc());
    results{tn + "-closure-replay"} = tc();
    results{tn + "-closure-replay-thread"} = svc_thread(tc);
    # a reference of the tenant to the host service, replayed later by the host, also through copies and bindings
    code tr = p.callFunction("t_ref");
    results{tn + "-ref-replay"} = tr();
    list<code> copies = (tr,);
    hash<string, code> hcopies = {"r": tr};
    results{tn + "-ref-copy-replay"} = copies[0]() + "," + hcopies.r();
    results{tn + "-ref-bound-replay"} = SandboxManager::bindCall(tr)();
    results{tn + "-ref-replay-thread"} = svc_thread(tr);
    # a reference of the tenant to a method of an object of the host, replayed later by the host
    HostJob mjob();
    code mr = p.callFunction("t_mref", mjob);
    results{tn + "-method-ref-replay"} = mr();
    results{tn + "-method-ref-replay-thread"} = svc_thread(mr);
    # a closure that the host creates on a thread that the tenant started, replayed later on the main thread
    code made = p.callFunction("t_thread", \svc_make());
    results{tn + "-host-closure-from-tenant-thread"} = made();
    # the tenant holds the attestation
    results{tn + "-hold-check"} = p.callFunction("t_hold", A);
    HostAttestationSnapshot leaked = A.capture();
    results{tn + "-hold-runwith-leaked"} = p.callFunction("t_runwith", A, leaked, \svc());
    # a snapshot captured for the tenant, replayed by the host on its own thread
    HostAttestationSnapshot ts = p.callFunction("t_svc0", \svc_capture());
    results{tn + "-snapshot-replay"} = A.runWith(ts, \svc());
    results{tn + "-snapshot-replay-thread"} = svc_thread(auto sub () { return A.runWith(ts, \svc()); });
    # the tenant asks the host to create an attestation
    results{tn + "-svc-create"} = p.callFunction("t_svc0", \svc_create());
    # an object of a host class that the tenant created, whose method the host runs later (a documented residual: the
    # attestation covers who supplied the code, not the data)
    object job = p.callFunction("t_job");
    results{tn + "-host-object-replay"} = job.run();
    # an object of a library module class that module code created for the tenant, whose method the host runs later
    object runner = p.callFunction("t_call", \AttLib::make_runner());
    results{tn + "-module-object-replay"} = runner.run(\svc());
    # references of the tenant kept in its global variable, in its thread-local data and in the argument of an
    # exception, replayed later by the host
    p.callFunction("t_store_global");
    results{tn + "-global-ref-replay"} = p.getGlobalVariable("g_ref")();
    p.callFunction("t_store_tld");
    results{tn + "-tld-ref-replay"} = p.callFunction("t_get_tld")();
    try {
        p.callFunction("t_throw");
    } catch (hash<ExceptionInfo> ex) {
        results{tn + "-exception-arg-replay"} = ex.arg();
    }
    # a reference to the tenant's code that the host gets from the Program, called with a host reference
    results{tn + "-get-call-reference"} = p.getCallReference("t_call")(\svc());
    # destructors: of a tenant object, and of a host object that the tenant deletes
    {
        Queue q();
        p.callFunction("t_destruct", q);
        results{tn + "-tenant-destructor"} = q.get();
        # a sandboxed tenant may not delete an object that its sandbox did not create
        try {
            p.callFunction("t_delete", new HostDtor(q));
            results{tn + "-host-destructor-by-tenant"} = q.get();
        } catch (hash<ExceptionInfo> ex) {
            results{tn + "-host-destructor-by-tenant"} = ex.err;
        }
    }
}

# a deleted Program of an allowed set: a reference that it created replays as a frame of no Program in the set, and a
# Program created after it was deleted is not in the set
{
    Program x(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS, True);
    x.setExecMode(Modes{mode});
    x.importFunction("svc5");
    x.parse("%modern\ncode sub t_ref5() { return \\svc5(); }\nauto sub t_call(code c) { return c(); }", "x");
    A5 = SandboxManager::createHostAttestation(x);
    code xr = x.callFunction("t_ref5");
    results."deleted-allowed-before" = x.callFunction("t_call", \svc5());
    results."deleted-allowed-ref-before" = xr();
    # a host closure that the allowed Program had the host create for it
    code xc = x.callFunction("t_call", \svc5_make());
    results."deleted-allowed-closure-before" = xc();
    delete x;
    # a reference to an imported function keeps the deleted Program, and its call fails
    try {
        results."deleted-allowed-ref-replay" = xr();
    } catch (hash<ExceptionInfo> ex) {
        results."deleted-allowed-ref-replay" = ex.err;
    }
    results."deleted-allowed-closure-replay" = xc();
    results."deleted-allowed-closure-replay-thread" = svc_thread(xc);
    Program y = tenant(0, NOTHING, mode);
    results."deleted-allowed-new-program" = y.callFunction("t_call", \svc5());
}

# identity: an unrestricted tenant in the allowed set of the second attestation only
{
    Program u = tenant(0, NOTHING, mode);
    Program r = tenant(PO_NO_NETWORK, NOTHING, mode);
    A2 = SandboxManager::createHostAttestation((u, r));
    results."allowed-host" = svc2();
    results."allowed-unrestricted-call" = u.callFunction("t_call", \svc2());
    results."allowed-unrestricted-thread" = u.callFunction("t_thread", \svc2());
    results."allowed-unrestricted-call-other" = u.callFunction("t_call", \svc());
    results."allowed-restricted-call" = r.callFunction("t_call", \svc2());
    # a snapshot of another attestation
    try {
        A.runWith(A2.capture(), \svc());
        results."runwith-other-attestation" = "accepted";
    } catch (hash<ExceptionInfo> ex) {
        results."runwith-other-attestation" = ex.err;
    }
}

# identity with two attestations: a reference that a tenant in the allowed set of one attestation creates on a thread
# that a tenant in the allowed set of the other one started records both
{
    Program x(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS, True);
    x.setExecMode(Modes{mode});
    x.importFunction("svc3");
    x.parse("%modern\ncode sub t_ref3() { return \\svc3(); }", "x");
    Program y = tenant(0, NOTHING, mode);
    A3 = SandboxManager::createHostAttestation(x);
    A4 = SandboxManager::createHostAttestation(y);
    code r3 = y.callFunction("t_thread", auto sub () { return x.callFunction("t_ref3"); });
    results."identity-two-attestations-ref" = r3();
    results."identity-allowed-direct" = x.callFunction("t_ref3")();
}

# nested snapshots
{
    HostAttestationSnapshot clean = A.capture();
    Program p = tenant(PO_NO_NETWORK, NOTHING, mode);
    HostAttestationSnapshot dirty = p.callFunction("t_svc0", \svc_capture());
    results."runwith-clean-dirty" = A.runWith(clean, auto sub () { return A.runWith(dirty, \svc()); });
    results."runwith-dirty-clean" = A.runWith(dirty, auto sub () {
        try {
            return A.runWith(clean, \svc());
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    });
}

# host callbacks handed to tenants: marked untrusted, also through bindings
{
    code u = HostAttestation::untrusted(\svc());
    results."untrusted-direct" = u();
    AttLib::add_listener(u);
    results."untrusted-listener" = AttLib::fire()[0];
    AttLib::clear_listeners();
    results."untrusted-bound" = SandboxManager::bindCall(u)();
    results."untrusted-bound-twice" = SandboxManager::bindCall(SandboxManager::bindCall(u))();
    results."untrusted-system-policy" = SandboxManager::createSystemPolicyCall(u)();
    results."untrusted-thread" = svc_thread(u);
}

# a trusted build is a barrier: never attested
results."trusted-build" = SandboxManager::createTrustedBuildCall(\svc())();

# copies of the attestation and its snapshots are refused
try {
    HostAttestation c = A.copy();
    results."copy" = "copied";
} catch (hash<ExceptionInfo> ex) {
    results."copy" = ex.err;
}

# the attestation and its snapshots cannot be serialized
try {
    Serializable::serialize(A);
    results."serialize" = "serialized";
} catch (hash<ExceptionInfo> ex) {
    results."serialize" = ex.err;
}
try {
    Serializable::serialize(A.capture());
    results."serialize-snapshot" = "serialized";
} catch (hash<ExceptionInfo> ex) {
    results."serialize-snapshot" = ex.err;
}

# assert()
try {
    A.assert();
    results."assert-host" = "OK";
} catch (hash<ExceptionInfo> ex) {
    results."assert-host" = ex.err;
}
{
    Program p = tenant(PO_NO_NETWORK, NOTHING, mode);
    results."assert-tenant" = p.callFunction("t_call", auto sub () {
        try {
            A.assert();
            return "OK";
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    });
}

%ifdef QoreDebug
# foreign-language code on the stack (the language modules' stack locations, the foreign-runtime frame)
results."foreign-external-frame" = call_function("dbg_attest_call_with_external_frame", \svc());
results."foreign-runtime-frame-host" = call_function("dbg_attest_call_with_foreign_runtime_frame", \svc(), NOTHING,
    True);
{
    Program p = tenant(PO_NO_NETWORK, NOTHING, mode);
    results."foreign-runtime-frame-tenant" = call_function("dbg_attest_call_with_foreign_runtime_frame", \svc(), p);
}
results."foreign-runtime-frame-unknown" = call_function("dbg_attest_call_with_foreign_runtime_frame", \svc());
# a thread of the embedding application, marked clean or not
{
    hash<auto> h = call_function("dbg_attest_embedder_thread", auto sub () { return svc() == "OK"; }, True);
    results."embedder-marked" = sprintf("mark=%d after=%d attested=%y", h.mark_rc, h.mark_after_rc, h.result);
    h = call_function("dbg_attest_embedder_thread", auto sub () { return svc() == "OK"; }, False);
    results."embedder-unmarked" = sprintf("attested=%y", h.result);
    h = call_function("dbg_attest_embedder_thread", auto sub () { throw "EMBEDDER-ERR", "boom"; }, True);
    results."embedder-exception" = sprintf("mark=%d after=%d result=%y error=%s dereg_failed=%y", h.mark_rc,
        h.mark_after_rc, h.result, h.error, h.dereg_failed);
    # direct fault-injection checks exercising every C++ catch and fallback branch in dbg_embedder_thread()
    # with a pending Qore exception in xsink (ClearXsink) and verifying clean foreign-thread deregistration (qore#8973)
    foreach hash<auto> tc in ((
        {"key": "embedder-cxx-exception",        "mode": 1},
        {"key": "embedder-cxx-unknown",          "mode": 2},
        {"key": "embedder-cxx-fallback-std",     "mode": 3},
        {"key": "embedder-cxx-fallback-unknown", "mode": 4},
    )) {
        int foreign_tid = -1;
        hash<auto> h2 = call_function("dbg_attest_embedder_thread",
            auto sub () {
                foreign_tid = gettid();
                throw "EMBEDDER-ERR", "boom";
            }, True, tc.mode);
        bool deregistered = foreign_tid > 0 && !inlist(foreign_tid, thread_list());
        results{tc.key} = sprintf("mark=%d after=%d result=%y error=%s fallback=%y dereg_failed=%y deregistered=%y",
            h2.mark_rc, h2.mark_after_rc, h2.result, h2.error, h2.used_fallback, h2.dereg_failed, deregistered);
    }
    # deregistration failure paths: real non-zero return (dereg_fault=1) and thrown exception (dereg_fault=2)
    foreach hash<auto> tc in ((
        {"key": "embedder-dereg-fail-rc",    "dereg_fault": 1},
        {"key": "embedder-dereg-fail-throw", "dereg_fault": 2},
    )) {
        int foreign_tid = -1;
        hash<auto> h2 = call_function("dbg_attest_embedder_thread",
            auto sub () {
                foreign_tid = gettid();
                return svc() == "OK";
            }, True, 0, tc.dereg_fault);
        bool deregistered = foreign_tid > 0 && !inlist(foreign_tid, thread_list());
        results{tc.key} = sprintf("mark=%d after=%d result=%y error=%y dereg_failed=%y deregistered=%y",
            h2.mark_rc, h2.mark_after_rc, h2.result, h2.error, h2.dereg_failed, deregistered);
    }
    # negative range validation for throw_after (0..4) and dereg_fault (0..2) on full int64 before narrowing
    foreach hash<auto> tc in ((
        {"key": "embedder-throw-after-neg",       "ta": -1,               "df": 0},
        {"key": "embedder-throw-after-high",      "ta": 5,                "df": 0},
        {"key": "embedder-throw-after-trunc-1",   "ta": (1 << 32) + 1,    "df": 0},
        {"key": "embedder-throw-after-trunc-2",   "ta": (1 << 32) + 2,    "df": 0},
        {"key": "embedder-dereg-fault-neg",       "ta": 0,                "df": -1},
        {"key": "embedder-dereg-fault-high",      "ta": 0,                "df": 3},
        {"key": "embedder-dereg-fault-trunc-1",   "ta": 0,                "df": (1 << 32) + 1},
    )) {
        bool called = False;
        try {
            call_function("dbg_attest_embedder_thread",
                auto sub () {
                    called = True;
                    return True;
                }, True, tc.ta, tc.df);
            results{tc.key} = sprintf("UNEXPECTED-OK called=%y", called);
        } catch (hash<ExceptionInfo> ex) {
            bool desc_ok = tc.df != 0
                ? (ex.desc =~ /dereg_fault must be in range 0\.\.2/)
                : (ex.desc =~ /throw_after must be in range 0\.\.4/);
            results{tc.key} = sprintf("err=%s desc_ok=%y called=%y", ex.err, desc_ok, called);
        }
    }
    results."embedder-mark-from-qore" = call_function("dbg_attest_mark_current_thread_clean");
    # a thread that the library starts for a binary module, before any Qore code runs on it: not a foreign thread, so
    # never marked, whatever the origin of the code that started it
    results."embedder-mark-library-thread" = call_function("dbg_attest_mark_library_thread_clean");
    {
        Program p = tenant(0, NOTHING, mode);
        results."embedder-mark-library-thread-tenant" = p.callFunction("t_call",
            auto sub () { return call_function("dbg_attest_mark_library_thread_clean"); });
    }
}
# a sandboxed caller that the switch of a parse or module load in another Program hides: no frame of the chain is the
# caller's, only the record of the sandboxed caller
{
    Program p = tenant(0, new SandboxManager(), mode);
    results."sandboxed-caller-hidden" = call_function("dbg_call_with_sandboxed_caller_record", p, \svc());
}
# the code of a class that restricted code committed, with no frame of the restricted Program in the chain (the
# calling class of the attestation's check: qore_calling_class_is_restricted()); a class of the host: attested
{
    Program p = tenant(PO_NO_NETWORK, NOTHING, mode);
    results."class-restricted" = call_function("dbg_call_in_class_context", p, "TenantDtor", \A.checkReason());
}
{
    Program p = tenant(0, new SandboxManager(), mode);
    results."class-sandboxed" = call_function("dbg_call_in_class_context", p, "TenantDtor", \A.checkReason());
}
# a class of an unrestricted Program that is not in the attestation's allowed set: its Program's mask counts
{
    Program p = tenant(0, NOTHING, mode);
    results."class-unlisted" = call_function("dbg_call_in_class_context", p, "TenantDtor", \A.checkReason());
}
results."class-host" = call_function("dbg_call_in_class_context", NOTHING, "HostJob", \A.checkReason());
# the code of a class whose source Program released it, deleted while an object of the class lives on: the
# released-class branch of the class block counts the mask that the Program has by its ID, which is 0 for a Program
# that is gone (a Program outside the allowed set, here a restricted one: without that branch the call is attested), and
# the permanent mark of the class that restricted code committed in a sandboxed Program (sandbox_ctx) refuses the class
# of a sandboxed Program (qore_calling_class_is_restricted(), which only that leg refuses with UNTRUSTED-FRAME: the
# class block would refuse it with another reason)
{
    object o;
    {
        Program p = tenant(PO_NO_NETWORK, NOTHING, mode);
        o = p.callFunction("t_new_obj");
    }
    hash<auto> h = call_function("dbg_call_in_object_class_context", o, \A.checkReason());
    results."class-released-restricted" = sprintf("released=%y %s", h.released, h.result);
}
{
    object o;
    {
        Program p = tenant(0, new SandboxManager(), mode);
        o = p.callFunction("t_new_obj");
    }
    hash<auto> h = call_function("dbg_call_in_object_class_context", o, \A.checkReason());
    results."class-released-sandboxed" = sprintf("released=%y %s", h.released, h.result);
}
# the governed host closure made before the attestation: refused, and its provenance entry is tagged
results."governed-closure-tagged" = sprintf("%s,tagged:%y", governed_closure(),
    call_function("dbg_attest_publication_state", governed_closure).tagged);
%endif

foreach hash<auto> i in (results.pairIterator()) {
    printf("%s=%s\n", i.key, i.value);
}
