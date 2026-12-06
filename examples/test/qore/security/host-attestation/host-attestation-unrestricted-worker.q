#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# A worker of host-attestation.qtest for a process in which no restricted or sandboxed code ever exists: the only
# tenant is an unrestricted Program outside the allowed set of the host attestation (qore#8257).  Host closures and
# references are created before the attestation, while it is created (at a stage of the creation that a debug hook
# selects) and after it, on the main thread, on a thread of the host and on a thread of the tenant, and the host calls
# them after the attestation exists; prints "<case>=<result>".  The arguments are the execution mode of the tenant
# Program (default: ast) and the stage of the creation of the attestation at which the debug hook runs (default: 0)

%modern
%no-child-restrictions

#! the code of the tenant
const TenantCode = "%modern
auto sub t_thread(code c) { Queue q(); background q.push(c()); return q.get(); }
code sub t_ref() { return \\svc(); }
auto sub t_svc0(code svc) { return svc(); }
string sub t_create() { try { SandboxManager::createHostAttestation(); return \"created\"; } catch (hash<ExceptionInfo> ex) { return ex.err; } }
";

#! the attestation of the host, created on the main thread
our HostAttestation A;

#! the host service: the reason of the attestation for its caller, "OK" if attested
string sub svc() {
    return A.checkReason();
}

#! a service of the host: creates a host closure that asks the service, and returns it
code sub svc_make() {
    return auto sub () { return svc(); };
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

#! a service of the host: runs the code on a thread that it starts for its caller
auto sub svc_thread(code c) {
    Queue q();
    background q.push(c());
    return q.get();
}

#! the execution modes of the tenant Program
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = ARGV[0] ?? "ast";
int stage = int(ARGV[1] ?? 0);

#! the tenant: unrestricted, outside the allowed set of the attestation
Program u(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS, True);
u.setExecMode(Modes{mode});
u.importFunction("svc");
u.parse(TenantCode, "tenant");

hash<string, code> made;

# before the attestation exists
made."pre-u-thread-closure" = u.callFunction("t_thread", \svc_make());
made."pre-host-thread-closure" = svc_thread(\svc_make());
made."pre-main-closure" = svc_make();
made."pre-main-ref" = \svc();
made."pre-u-ref" = u.callFunction("t_ref");
# a binding of a closure made on the tenant's thread, before the attestation: the binding keeps the closure's flag
made."pre-u-thread-closure-bound" = SandboxManager::bindCall(made."pre-u-thread-closure");
# a capability of such a closure, and the same capability registered again: neither launders the closure's flag
made."pre-u-thread-closure-cap" = SandboxManager::createSystemPolicyCall(made."pre-u-thread-closure");
made."pre-u-thread-closure-cap-again" = SandboxManager::createSystemPolicyCall(made."pre-u-thread-closure-cap");

%ifdef QoreDebug
# an embedder's mark of a thread that the library started, before the first attestation, where the origin of the
# thread's root is still unknown: refused only because the thread is not foreign
int pre_mark_library_thread = call_function("dbg_attest_mark_library_thread_clean");

# the state of the publication of the attestation at the stage of the creation given: whether the lookup gives a
# closure that the tenant's thread made before the tag, the attestation mask of this Program, and whether captures
# compute origins yet; each order of the steps of the publication other than its own gives another state at a stage
*string publication_state;
# while the attestation is created: at the stage of the creation given
call_function("dbg_attest_set_creation_hook", stage, sub () {
    hash<auto> state = call_function("dbg_attest_publication_state", made."pre-u-thread-closure");
    publication_state = sprintf("tagged:%y,mask:%d,used:%y", state.tagged, state.mask, state.used);
    made."staged-u-thread-closure" = u.callFunction("t_thread", \svc_make());
    made."staged-host-thread-closure" = svc_thread(\svc_make());
    made."staged-main-closure" = svc_make();
    made."staged-u-ref" = u.callFunction("t_ref");
});
%endif

A = SandboxManager::createHostAttestation();

# after the attestation exists
made."post-u-thread-closure" = u.callFunction("t_thread", \svc_make());
made."post-host-thread-closure" = svc_thread(\svc_make());
made."post-main-closure" = svc_make();
made."post-u-ref" = u.callFunction("t_ref");

hash<string, auto> results;
%ifdef QoreDebug
results."publication-state" = publication_state ?? "none";
results."pre-embedder-mark-library-thread" = pre_mark_library_thread;
%endif
foreach hash<auto> i in (made.pairIterator()) {
    # the host calls each one on its main thread, on a thread of its own, and through a binding made now
    results{i.key} = i.value();
    results{i.key + "-host-thread"} = svc_thread(i.value);
    results{i.key + "-bound-now"} = SandboxManager::bindCall(i.value)();
}

# the cap of attestations: once one exists, the tenant creates none, directly or through a service of the host, on
# the main thread or on its own thread, and the host creates the rest up to the cap
results."cap-tenant-direct" = u.callFunction("t_create");
results."cap-tenant-svc" = u.callFunction("t_svc0", \svc_create());
results."cap-tenant-thread" = u.callFunction("t_thread", \svc_create());
results."cap-host-thread" = svc_thread(\svc_create());
{
    # the host's own creations: the last one above on its thread and the rest on the main thread
    int created = results."cap-host-thread" == "created" ? 1 : 0;
    string err;
    while (True) {
        try {
            SandboxManager::createHostAttestation();
            ++created;
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
            break;
        }
    }
    results."cap-host-created" = created;
    results."cap-host-exhausted" = err;
}

# sorted, as the lines are compared
foreach string line in (sort(map sprintf("%s=%s", $1.key, $1.value), results.pairIterator())) {
    printf("%s\n", line);
}
