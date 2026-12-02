#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374): the first sandbox of the process is created while trusted
# code in another thread is held in an answer of the trusted-only fast path (argument "transition"), or with no such
# thread (argument "control"); the sandboxed code's checks and changes are then refused and attributed as without
# the fast path, and the held trusted code gets the answer for trusted code; prints its findings, one per line

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"
%requires DataProvider

#! a hang guard only, never a timing assertion
const HangGuard = 20s;

#! the code of the sandboxed Program: its checks and its changes of the types that it is given or creates
const SandboxedSource = "%modern
string sub try_it(code c) {
    try {
        c();
        return \"OK\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

class Mine {
}

hash<auto> sub run(object shared, object fld, code make_type, code trusted_check) {
    Mine mine();
    object own = make_type();
    return {
        \"isProcessWideRegistrationAllowed\": SandboxManager::isProcessWideRegistrationAllowed(),
        \"isProcessWideRegistrationAllowedFor()\": SandboxManager::isProcessWideRegistrationAllowedFor(),
        \"createsSharedObjects\": SandboxManager::createsSharedObjects(),
        \"isSandboxed\": SandboxManager::isSandboxed(),
        \"isRestricted\": SandboxManager::isRestricted(),
        \"isObjectOwnedByCaller(shared)\": SandboxManager::isObjectOwnedByCaller(shared),
        \"isFromSandboxedProgram(mine)\": SandboxManager::isFromSandboxedProgram(mine),
        \"getSandboxedProgramId(mine) is the Program's\": SandboxManager::getSandboxedProgramId(mine)
            == SandboxManager::getCallerProgramId(),
        \"checkProcessWideRegistration\": try_it(sub () {
            SandboxManager::checkProcessWideRegistration(\"register a probe\");
        }),
        \"shared type: addField\": try_it(sub () { shared.addField(fld); }),
        \"shared type: setOptions\": try_it(sub () { shared.setOptions({}); }),
        \"own type: addField\": try_it(sub () { own.addField(fld); }),
        \"own copy: addField\": try_it(sub () { object cp = shared.copy(); cp.addField(fld); }),
        \"trusted check called by sandboxed code\": trusted_check(),
    };
}
";

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("skip: the hooks of the fast path exist in a debug build of the library only\n");
    exit(0);
}

string mode = ARGV[0] ?? "transition";

# a type that trusted code creates: shared by every Program of the process
HashDataType shared("shared");
shared.addField(new QoreDataField("a", "a", StringType));
QoreDataField fld("b", "b", StringType);
code make_type = HashDataType sub () { return new HashDataType("own"); };
code trusted_check = bool sub () { return SandboxManager::isProcessWideRegistrationAllowed(); };

printf("seen at start: %y\n", call_function("dbg_sandbox_seen"));

Counter done();
Queue held();
# a failure before the resume below does not leave the held thread blocked (the resume is idempotent)
on_exit if (mode == "transition") {
    call_function("dbg_sandbox_fast_path_resume");
}
if (mode == "transition") {
    done.inc();
    background sub () {
        on_exit done.dec();
        # held in the fast path's answer of the check, after it found that no sandbox was seen
        call_function("dbg_sandbox_fast_path_arm", gettid());
        bool allowed = SandboxManager::isProcessWideRegistrationAllowed();
        held.push(allowed);
    }();
    printf("trusted check held: %y\n", call_function("dbg_sandbox_fast_path_wait_paused", 20000));
    printf("seen while held: %y\n", call_function("dbg_sandbox_seen"));
}

# the first sandbox of the process: a manager with the default policies
SandboxManager sm();
printf("seen with a manager: %y\n", call_function("dbg_sandbox_seen"));
Program p(PO_NEW_STYLE);
p.setSandboxManager(sm);
p.parse(SandboxedSource, "sandboxed");
hash<auto> counts = call_function("dbg_sandbox_check_counts");
hash<auto> r = p.callFunction("run", shared, fld, make_type, trusted_check);
hash<auto> counts_after = call_function("dbg_sandbox_check_counts");
foreach hash<auto> i in (r.pairIterator()) {
    printf("sandboxed: %s: %y\n", i.key, i.value);
}
printf("sandboxed code: fast path answers: %d\n", counts_after.fast - counts.fast);
printf("sandboxed code: full checks: %s\n", counts_after.full > counts.full ? "some" : "none");

if (mode == "transition") {
    call_function("dbg_sandbox_fast_path_resume");
    done.waitForZero(HangGuard);
    printf("held trusted check: %y\n", held.get(HangGuard));
}

# trusted code after the transition: the full checks, with the answers for trusted code
counts = call_function("dbg_sandbox_check_counts");
printf("trusted: isProcessWideRegistrationAllowed: %y\n", SandboxManager::isProcessWideRegistrationAllowed());
printf("trusted: createsSharedObjects: %y\n", SandboxManager::createsSharedObjects());
printf("trusted: shared type: addField: %y\n", (string sub () {
    try {
        shared.addField(new QoreDataField("c", "c", IntType));
        return "OK";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
})());
counts_after = call_function("dbg_sandbox_check_counts");
printf("trusted after: fast path answers: %d\n", counts_after.fast - counts.fast);
printf("trusted after: full checks: %s\n", counts_after.full > counts.full ? "some" : "none");
printf("shared type fields: %y\n", keys shared.getFields());
