#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374): a thread that runs the code of a trusted Program P is held in
# an answer of the trusted-only fast path while the main thread creates the first sandbox manager of the process and
# attaches it to P, so that the code that the held thread runs becomes governed; the held answer is the one for
# trusted code (it was made before), the thread's next checks find its code sandboxed and restricted, and an answer
# that the thread kept with the restriction epoch before the hold can no longer be kept; prints its findings, one per
# line

%modern
%no-child-restrictions

#! a hang guard only, never a timing assertion
const HangGuard = 20s;

#! the code of P: its thread runs the checks before, across and after the hold
const ProgramSource = "%modern
class Made {
}

hash<auto> sub held_checks() {
    Made o();
    hash<auto> rv = {};
    # an answer kept with the restriction epoch before the hold
    int kept_epoch = -1;
    rv.\"before: isFromRestrictedProgram\" = SandboxManager::isFromRestrictedProgram(o, \\kept_epoch);
    rv.\"before: epoch kept\" = kept_epoch > 0;
    rv.\"before: isProcessWideRegistrationAllowed\" = SandboxManager::isProcessWideRegistrationAllowed();
    # held in the fast path's answer of the next check, after it found that no sandbox was seen
    call_function(\"dbg_sandbox_fast_path_arm\", gettid());
    rv.\"held: isProcessWideRegistrationAllowed\" = SandboxManager::isProcessWideRegistrationAllowed();
    # the thread's next checks run after the Program was sandboxed
    rv.\"after: isProcessWideRegistrationAllowed\" = SandboxManager::isProcessWideRegistrationAllowed();
    rv.\"after: createsSharedObjects\" = SandboxManager::createsSharedObjects();
    rv.\"after: isSandboxed\" = SandboxManager::isSandboxed();
    rv.\"after: isRestricted\" = SandboxManager::isRestricted();
    try {
        SandboxManager::checkProcessWideRegistration(\"register a probe\");
        rv.\"after: checkProcessWideRegistration\" = \"OK\";
    } catch (hash<ExceptionInfo> ex) {
        rv.\"after: checkProcessWideRegistration\" = ex.err;
    }
    # the answer kept before the hold is no longer valid: the epoch changed, and the check refuses the object
    rv.\"after: kept epoch still current\" = SandboxManager::getRestrictionEpoch() == kept_epoch;
    int epoch = -1;
    rv.\"after: isFromRestrictedProgram\" = SandboxManager::isFromRestrictedProgram(o, \\epoch);
    rv.\"after: answer kept\" = epoch != 0;
    return rv;
}
";

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("skip: the hooks of the fast path exist in a debug build of the library only\n");
    exit(0);
}

printf("seen at start: %y\n", call_function("dbg_sandbox_seen"));

# P: a trusted Program, no sandbox
Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);
p.parse(ProgramSource, "p");

Queue result();
Counter done(1);
# a failure before the resume below does not leave the held thread blocked (the resume is idempotent)
on_exit {
    call_function("dbg_sandbox_fast_path_resume");
}
background sub () {
    on_exit done.dec();
    try {
        result.push({"rv": p.callFunction("held_checks")});
    } catch (hash<ExceptionInfo> ex) {
        result.push({"ex": ex.err + ": " + ex.desc});
    }
}();
printf("trusted check held: %y\n", call_function("dbg_sandbox_fast_path_wait_paused", 20000));
printf("seen while held: %y\n", call_function("dbg_sandbox_seen"));

# the first sandbox of the process, attached to the Program whose code the held thread runs
SandboxManager sm();
p.setSandboxManager(sm);
printf("seen with P sandboxed: %y\n", call_function("dbg_sandbox_seen"));
call_function("dbg_sandbox_fast_path_resume");
done.waitForZero(HangGuard);
hash<auto> r = result.get(HangGuard);
if (r.ex) {
    printf("EXCEPTION: %s\n", r.ex);
} else {
    foreach hash<auto> i in (r.rv.pairIterator()) {
        printf("%s: %y\n", i.key, i.value);
    }
}
