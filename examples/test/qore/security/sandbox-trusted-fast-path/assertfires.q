#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374, issue #6942): the debug assertions of the invariant of the seen
# flag (it is set while a sandbox manager exists and once a Program is marked sandboxed) catch the invariant when it
# is broken on purpose.  The flag is cleared while a sandbox exists, without the exemption from the assertions
# (dbg_sandbox_seen_clear(False), which also forces the full checks), and the code of a sandboxed Program then
# reaches one place that relies on the invariant; a debug build aborts there.  Prints "armed" before that code runs,
# and "not caught: <result>" if it returns.  Arguments: the execution mode of the Programs, the check, and "exempt"
# to clear the flag with the exemption instead (the control: the code returns)
# - "uncontrolled API lookup": the walk of qore_thread_sandbox_allows_uncontrolled_apis() finds the manager
# - "manager lookup": find_thread_sandbox_manager_ref_intern() finds the manager (a policy check of the file system)
# - "sandboxed Program": the classification of the calling code finds a sandboxed Program with no manager of its own
#   (one that sandboxed code created)
# - "governed Program": with the fast paths answering again (dbg_sandbox_force_full_checks(False)), the fail-closed
#   rule of the policy lookups finds the Program governed (qore_policy_governed_program())

%modern
%no-child-restrictions

const hash<string, ExecMode> Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the code of the governed Program
const Source = "%modern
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
# a Program created by sandboxed code: marked sandboxed, with no manager of its own
object sub make() {
    Program c(PO_NEW_STYLE);
    c.parse(\"%modern
bool sub registration_allowed() {
    return SandboxManager::isProcessWideRegistrationAllowed();
}
\", \"made\");
    return c;
}
";

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("skip: the hooks of the fast path exist in a debug build of the library only\n");
    exit(0);
}

ExecMode mode = Modes{ARGV[0] ?? "ast"} ?? EM_AST;
string check = ARGV[1] ?? "";
bool exempt = ARGV[2] == "exempt";

SandboxManager sm();
sm.setFilesystemDefaultPolicy(True);
sm.setUncontrolledApiPolicy(True);
Program p(PO_NEW_STYLE);
p.setExecMode(mode);
p.setSandboxManager(sm);
p.parse(Source, "governed");
object made = p.callFunction("make");

#! the code that reaches each check
hash<string, code> checks = {
    "uncontrolled API lookup": auto sub () { return p.callFunction("uncontrolled_allowed"); },
    "manager lookup": auto sub () { return p.callFunction("read", get_script_path()); },
    "sandboxed Program": auto sub () { return made.callFunction("registration_allowed"); },
    "governed Program": auto sub () {
        call_function("dbg_sandbox_force_full_checks", False);
        return p.callFunction("uncontrolled_allowed");
    },
};
if (!checks{check}) {
    printf("unknown check: %y\n", check);
    exit(1);
}

# the invariant broken on purpose
call_function("dbg_sandbox_seen_clear", exempt);
printf("armed\n");
flush();
printf("not caught: %y\n", checks{check}());
