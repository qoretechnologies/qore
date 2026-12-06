#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# A worker of host-attestation.qtest for a first creation of a host attestation that fails after the process has
# started to compute the origins of captures (qore#8257): a debug hook makes the creation fail at that stage, as an
# allocation failure would; the host then creates the attestation again, which must succeed and attest it, while a
# tenant outside the allowed set still cannot create one.  Prints "<case>=<result>"; a debug build only (the hook).
# The argument is the execution mode of the tenant Program (default: ast)

%modern
%no-child-restrictions

#! the code of the tenant
const TenantCode = "%modern
string sub t_create() { try { SandboxManager::createHostAttestation(); return \"created\"; } catch (hash<ExceptionInfo> ex) { return ex.err + (ex.desc =~ /NOT-OWNER/ ? \":NOT-OWNER\" : \"\"); } }
";

#! the attestation of the host
our *HostAttestation A;

#! the host service: the reason of the attestation for its caller, "OK" if attested
string sub svc() {
    return A.checkReason();
}

#! creates the attestation of the host; returns "created" or the error
string sub create() {
    try {
        A = SandboxManager::createHostAttestation();
        return "created";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! the execution modes of the tenant Program
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = ARGV[0] ?? "ast";

#! the tenant: unrestricted, outside the allowed set of the attestation
Program u(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS, True);
u.setExecMode(Modes{mode});
u.parse(TenantCode, "tenant");

%ifdef QoreDebug
# the first creation fails once the owner is published and captures compute origins (QACS_USED_SET = 3)
call_function("dbg_attest_set_creation_hook", 3, sub () {
    throw "TEST-CREATION-FAILURE";
});
printf("first-creation=%s\n", create());
printf("first-creation-object=%y\n", exists A);
# the captures compute origins from now on, also though no attestation object exists
printf("used-after-failure=%y\n", call_function("dbg_attest_publication_state", sub () {}).used);
# the host creates it again: the index that failed attests its owner
printf("retry=%s\n", create());
printf("retry-check=%s\n", svc());
# a tenant outside the allowed set still cannot create one
printf("tenant-create=%s\n", u.callFunction("t_create"));
%endif
