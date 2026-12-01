#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374): each way of creating a sandbox manager, and each way of
# sandboxing a Program, sets the flag that disables the trusted-only fast path; the ways that need a sandbox first are
# checked after the flag is cleared (a debug hook for tests only).  Argument: the way, or "cleared" for all of
# those; the directory of the user module FastPathUserMod.qm as the second argument.  Prints
# "<way>: <flag before> -> <flag after>"

%modern
%no-child-restrictions
%prepend-module-path "${SCRIPT_DIR}/../../../../../qlib"

string way = ARGV[0];
*string mod_dir = ARGV[1];

bool sub seen() {
    return call_function("dbg_sandbox_seen");
}

#! returns a sandboxed Program with a manager that allows its code to use the given module directory
Program sub sandboxed(*string src) {
    SandboxManager sm();
    if (mod_dir) {
        sm.addFilesystemAllowedPath(mod_dir, QSEC_READ);
    }
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    if (src) {
        p.parse(src, "sandboxed");
    }
    return p;
}

#! the ways that create the first sandbox manager of the process: no clear needed
hash<string, code> fresh = {
    "constructor": sub () { SandboxManager sm(); },
    "createLockdown": sub () { SandboxManager::createLockdown(); },
    "createWebSafe": sub () { SandboxManager::createWebSafe(); },
    "filesystem confinement": sub () {
        SandboxManager::callWithFilesystemRoot(realpath(get_script_dir()), QSEC_READ, sub () {});
    },
};

#! the ways that need a sandbox first: each is checked after the flag is cleared; each returns the code that sandboxes
#! the Program, which runs after the clear
hash<string, code> after_clear = {
    "copy": code sub () {
        SandboxManager sm();
        return sub () { sm.copy(); };
    },
    "setSandboxManager": code sub () {
        SandboxManager sm();
        Program p(PO_NEW_STYLE);
        return sub () { p.setSandboxManager(sm); };
    },
    "Program created by sandboxed code": code sub () {
        Program p = sandboxed("%modern\nsub make() { Program c(PO_NEW_STYLE); }\n");
        return sub () { p.callFunction("make"); };
    },
    "parse by sandboxed code": code sub () {
        Program p = sandboxed("%modern\nsub parse_into(object t) { t.parse(\"int sub x() { return 1; }\", \"x\"); }\n");
        Program t(PO_NEW_STYLE);
        return sub () { p.callFunction("parse_into", t); };
    },
    "user module loaded by a sandboxed Program": code sub () {
        Program p = sandboxed();
        return sub () { p.loadModule(mod_dir + "/FastPathUserMod.qm"); };
    },
};

list<string> ways = way == "cleared" ? keys after_clear : (way,);
foreach string w in (ways) {
    if (fresh{w}) {
        bool before = seen();
        fresh{w}();
        printf("%s: %y -> %y\n", w, before, seen());
        continue;
    }
    code sandbox = after_clear{w}();
    # with the flag cleared, the fast path would answer for trusted code also for the sandboxed code that exists: the
    # checks run in full while the way runs, as they do whenever the flag is set
    call_function("dbg_sandbox_seen_clear");
    call_function("dbg_sandbox_force_full_checks", True);
    bool before = seen();
    try {
        sandbox();
        printf("%s: %y -> %y\n", w, before, seen());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %y -> %y (%s: %s)\n", w, before, seen(), ex.err, ex.desc);
    }
    call_function("dbg_sandbox_force_full_checks", False);
}
