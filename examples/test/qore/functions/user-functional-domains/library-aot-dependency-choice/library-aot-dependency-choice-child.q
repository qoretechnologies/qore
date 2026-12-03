#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# the child process of library-aot-dependency-choice.qtest: a restricted Program loads a library AOT module first, then
# an unrestricted Program uses it (qore#6874)

# Copyright (C) 2026 Qore Technologies, s.r.o.

# args: <exec mode of the Programs> <case> <fixture directory>
# prints one line per Program, the restricted one first

%modern

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = ARGV[0];
string tcase = ARGV[1];
string dir = ARGV[2];

#! parses \a src in a new Program with the given options and script path and returns what its function f() returns,
#! or the error code
string sub run(int po, *string script_path, string src) {
    Program p(PO_NEW_STYLE | po);
    p.setExecMode(Modes{mode});
    if (script_path) {
        p.setScriptPath(script_path);
    }
    try {
        p.parse(src, "t");
        return p.callFunction("f");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

switch (tcase) {
    case "relative-path": {
        # restricted code whose script is in a directory of its own, which holds modules with the file names that the
        # library module requires by relative paths
        printf("restricted: %s\n", run(PO_NO_FILESYSTEM, dir + "/tenant/t.q",
            "%requires RelTop\nstring sub f() { return RelTop::t(); }"));
        printf("unrestricted: %s\n", run(0, dir + "/t.q", "%requires RelTop\nstring sub f() { return RelTop::t(); }"));
        break;
    }
    case "relative-path-trusted-first": {
        # trusted code whose script is in another directory, which does not hold the modules, loads it first
        printf("unrestricted: %s\n", run(0, dir + "/t.q", "%requires RelTop\nstring sub f() { return RelTop::t(); }"));
        break;
    }
    case "tenant-module-path":
    case "tenant-module-path-no-uncontrolled": {
        # restricted code that added a directory of its own to its module path, which holds a module with the name of
        # a module that the library module's dependency requires; restricted from uncontrolled APIs too, it cannot have
        # the dependency, which is not library code, loaded for the library module
        int po = PO_NO_PROCESS_CONTROL;
        if (tcase == "tenant-module-path-no-uncontrolled") {
            po |= PO_NO_UNCONTROLLED_APIS;
        }
        printf("restricted: %s\n", run(po, NOTHING, "%prepend-module-path " + dir
            + "/tenant\n%requires PathTop\nstring sub f() { return PathTop::t(); }"));
        printf("unrestricted: %s\n", run(0, NOTHING, "%requires PathTop\nstring sub f() { return PathTop::t(); }"));
        break;
    }
    case "sandboxed-first":
    case "sandboxed-first-uncontrolled": {
        # a Program with a sandbox that refuses the file system loads the library module first: a sandbox that refuses
        # uncontrolled APIs cannot have the dependency, which is not library code, loaded for the library module; one
        # that allows them can, and the dependency's code, which reads a file, is governed by the sandbox of the code
        # that calls it, not by that of the Program that loaded it first
        SandboxManager sm();
        sm.setFilesystemDefaultPolicy(False);
        if (tcase == "sandboxed-first-uncontrolled") {
            sm.setUncontrolledApiPolicy(True);
        }
        Program p(PO_NEW_STYLE);
        p.setExecMode(Modes{mode});
        p.setSandboxManager(sm);
        string rv;
        try {
            p.parse("%requires SbTop\nstring sub f() { return SbTop::t(); }", "t");
            rv = p.callFunction("f");
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
        printf("sandboxed: %s\n", rv);
        printf("unrestricted: %s\n", run(0, NOTHING, "%requires SbTop\nstring sub f() { return SbTop::t(); }"));
        break;
    }
    default:
        throw "UNKNOWN-CASE", tcase;
}
