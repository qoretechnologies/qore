#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374, issue #6942): the invariant of the seen flag (it is set while a
# sandbox manager exists), on which the trusted-only fast path and the fail-closed policy lookups rest.  The code of a
# Program calls an uncontrolled API, asks whether it may use uncontrolled APIs and reads a file:
# - while the invariant holds and no sandbox exists, the answers of the fast path are those of the full checks
# - with sandboxes and the flag set, the full checks answer: a sandbox that refuses uncontrolled APIs refuses them, and
#   a policy that cannot be resolved (dbg_sandbox_drop_policy()) refuses them and denies the file
# - with the invariant broken on purpose (debug builds only: the flag is cleared while the sandboxes exist and the full
#   checks are no longer forced), the fast path answers for the governed code, and the policy lookups fail closed:
#   every check of the governed code is refused, as the fast path reports that it found no manager
# prints its findings, one per line.  Argument: the execution mode of the Programs

%modern
%no-child-restrictions

const hash<string, ExecMode> Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the code of the governed Programs
const Source = "%modern
# a call of a builtin of the uncontrolled-API functional domain
string sub call_uncontrolled() {
    try {
        SandboxManager::isGoverned();
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# whether the code may use uncontrolled APIs (qore_sandbox_allows_uncontrolled_apis())
string sub uncontrolled_allowed() {
    return SandboxManager::isUncontrolledApiAllowed() ? \"ok\" : \"denied\";
}
# a policy check of the file system
string sub read(string path) {
    try {
        ReadOnlyFile::readTextFile(path);
        return \"ok\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

#! a trusted Program: no sandbox
Program sub trusted(ExecMode mode) {
    Program p(PO_NEW_STYLE);
    p.setExecMode(mode);
    p.parse(Source, "trusted");
    return p;
}

#! prints the answers of the code of a trusted Program
sub check_trusted(string label, Program p, string path) {
    printf("%s: trusted: call: %s\n", label, p.callFunction("call_uncontrolled"));
    printf("%s: trusted: allowed: %s\n", label, p.callFunction("uncontrolled_allowed"));
    printf("%s: trusted: read: %s\n", label, p.callFunction("read", path));
}

#! a governed Program whose sandbox allows the file system and allows or refuses uncontrolled APIs
Program sub governed(ExecMode mode, bool uncontrolled) {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setUncontrolledApiPolicy(uncontrolled);
    Program p(PO_NEW_STYLE);
    p.setExecMode(mode);
    p.setSandboxManager(sm);
    p.parse(Source, "governed");
    return p;
}

#! prints the answers of the code of the Programs, with the policy resolved and with the policy dropped
sub check(string label, Program allowing, Program refusing, string path) {
    printf("%s: allowing: call: %s\n", label, allowing.callFunction("call_uncontrolled"));
    printf("%s: allowing: allowed: %s\n", label, allowing.callFunction("uncontrolled_allowed"));
    printf("%s: allowing: read: %s\n", label, allowing.callFunction("read", path));
    printf("%s: refusing: call: %s\n", label, refusing.callFunction("call_uncontrolled"));
    printf("%s: refusing: allowed: %s\n", label, refusing.callFunction("uncontrolled_allowed"));
    hash<string, string> dropped = call_function("dbg_sandbox_drop_policy", auto sub () {
        return {
            "call": allowing.callFunction("call_uncontrolled"),
            "allowed": allowing.callFunction("uncontrolled_allowed"),
            "read": allowing.callFunction("read", path),
        };
    });
    foreach hash<auto> i in (dropped.pairIterator()) {
        printf("%s: allowing, policy dropped: %s: %s\n", label, i.key, i.value);
    }
}

ExecMode mode = Modes{ARGV[0] ?? "ast"} ?? EM_AST;
# the file that the governed code reads: this worker
string path = get_script_path();

# no sandbox yet: the fast path answers, then the full checks (forced) give the same answers
Program tp = trusted(mode);
printf("seen without sandboxes: %y\n", call_function("dbg_sandbox_seen"));
check_trusted("fast path", tp, path);
call_function("dbg_sandbox_force_full_checks", True);
check_trusted("full checks", tp, path);
call_function("dbg_sandbox_force_full_checks", False);
printf("seen after the trusted checks: %y\n", call_function("dbg_sandbox_seen"));

Program allowing = governed(mode, True);
Program refusing = governed(mode, False);
printf("seen with sandboxes: %y\n", call_function("dbg_sandbox_seen"));
check("flag set", allowing, refusing, path);

# the invariant broken on purpose: the flag is cleared while the sandboxes exist, and the full checks are no longer
# forced, so that the fast path answers for the governed code
call_function("dbg_sandbox_seen_clear");
call_function("dbg_sandbox_force_full_checks", False);
printf("seen when broken: %y\n", call_function("dbg_sandbox_seen"));
check("broken", allowing, refusing, path);
