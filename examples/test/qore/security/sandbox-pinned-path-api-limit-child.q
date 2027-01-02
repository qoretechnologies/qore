#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of descriptorLimitTest() in sandbox-pinned-path-api.qtest, started with a low limit of open
# descriptors: pins entries with the module API for pinned paths (through the debug hooks) in a sandbox that allows one
# directory, with all descriptors in use, and prints the results as "RESULT <name> <result>" lines

%modern

const PinCode = '
hash<auto> sub pin(string path) {
    return call_function("dbg_pin_path", path, ("write", "create"), False, 4);
}
';

string allowed = ARGV[0];
SandboxManager manager();
manager.setFilesystemDefaultPolicy(False);
manager.addFilesystemAllowedPath(allowed, QSEC_READ | QSEC_WRITE | QSEC_CREATE);
# the debug hooks are uncontrolled APIs
manager.setUncontrolledApiPolicy(True);
Program sandbox(PO_MODERN);
sandbox.setSandboxManager(manager);
sandbox.parse(PinCode, "sandbox");

list<string> names = ("to_outside/none", "to_outside/dir", "to_outside/loop", "none", ".");
hash<string, string> res;
# the refusals counted for each name
hash<string, int> counts;
# the directory that the link leads to, which the second policy allows
SandboxManager other();
other.setFilesystemDefaultPolicy(True);
{
    # the limit is low, so this ends soon
    list<ReadOnlyFile> files();
    try {
        while (files.size() < 4096) {
            files += new ReadOnlyFile("/dev/null");
        }
    } catch (hash<ExceptionInfo> ex) {
        res.full = ex.err;
    }
    foreach string name in (names) {
        int before = manager.getAccessRefusals().filesystem;
        on_exit counts{name} = manager.getAccessRefusals().filesystem - before;
        try {
            hash<auto> h = sandbox.callFunction("pin", allowed + DirSep + name + DirSep + "new");
            res{name} = "errno " + (h.errno ?? "none");
        } catch (hash<ExceptionInfo> ex) {
            # the text has the path as given: it must not tell more than the error code
            res{name} = ex.err + ": " + replace(ex.desc, name + DirSep, "<name>/");
        }
    }
    # the same with a policy that allows the path before it
    foreach string name in (names) {
        int before = manager.getAccessRefusals().filesystem + other.getAccessRefusals().filesystem;
        string key = "two:" + name;
        try {
            res{key} = "errno " + call_function("dbg_pin_path_managers", allowed + DirSep + name + DirSep + "new",
                (other, manager));
        } catch (hash<ExceptionInfo> ex) {
            res{key} = ex.err + ": " + replace(ex.desc, name + DirSep, "<name>/");
        }
        counts{key} = manager.getAccessRefusals().filesystem + other.getAccessRefusals().filesystem - before;
    }
}
map (res{"count:" + $1.key} = $1.value.toString()), counts.pairIterator();
map printf("RESULT %s %s\n", $1.key, $1.value), res.pairIterator();
