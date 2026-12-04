#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Worker of sandbox-trusted-fast-path.qtest (qore#7374): each way of creating a sandbox manager, and each way of
# sandboxing a Program, sets the flag that disables the trusted-only fast path; the ways that need a sandbox first are
# checked after the flag is cleared (a debug hook for tests only, which also forces the full checks), and debug
# counters show whether the way created a manager or marked a Program sandboxed with setSandboxedFlag() itself.  Argument: the way, or "cleared" for all of
# those; the directory of the user module FastPathUserMod.qm as the second argument.  Prints
# "<way>: <flag before> -> <flag after> (manager created: yes|no, Program marked: yes|no)"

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
    # the copy of a manager is a new manager: the constructor again
    "copy (a new manager)": code sub () {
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

#! returns what set the flag while the code ran: a manager created, a Program marked sandboxed by
#! qore_program_private::setSandboxedFlag() (debug counters)
string sub setters(code c) {
    hash<auto> before = call_function("dbg_sandbox_setter_counts");
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        printf("EXCEPTION: %s: %s\n", ex.err, ex.desc);
    }
    hash<auto> after = call_function("dbg_sandbox_setter_counts");
    return sprintf("manager created: %s, Program marked: %s", after.managers > before.managers ? "yes" : "no",
        after.marks > before.marks ? "yes" : "no");
}

if (!Option::HAVE_LIBRARY_DEBUGGING) {
    printf("skip: the hooks of the fast path exist in a debug build of the library only\n");
    exit(0);
}

list<string> ways = way == "cleared" ? keys after_clear : (way,);
# the first Program sandboxed in the process also creates the manager that denies everything to code whose policy
# cannot be resolved, once (qore#8286): a Program is sandboxed before the ways are checked, so that the counters show
# what each way itself does
if (way == "cleared") {
    sandboxed();
}
foreach string w in (ways) {
    if (fresh{w}) {
        bool before = seen();
        string set = setters(fresh{w});
        printf("%s: %y -> %y (%s)\n", w, before, seen(), set);
        continue;
    }
    code sandbox = after_clear{w}();
    # the clear also makes the checks run in full from now on, so that the sandboxed code that exists is still
    # classified as such while the flag is clear, as it is whenever the flag is set
    call_function("dbg_sandbox_seen_clear");
    bool before = seen();
    string set = setters(sandbox);
    printf("%s: %y -> %y (%s)\n", w, before, seen(), set);
}
