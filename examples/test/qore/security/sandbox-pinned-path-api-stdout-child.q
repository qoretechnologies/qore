#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdoutPipeTest() and stdoutFileTest() in sandbox-pinned-path-api.qtest (qore#8548), started
# with its output a pipe or a file: pins /dev/stdout with the module API for pinned paths (through the debug hooks)
# without a sandbox, resolving the link at the path and not, and in a sandbox that allows every file, makes the
# operations with it and prints the results as "RESULT <key>=<value>" lines; the data written through the pinned path
# are "DATA <case>" lines, appended so that they do not overwrite the output in a file

%modern

const PinCode = '
hash<auto> sub pin(string path, list<string> mode, bool resolve) {
    return call_function("dbg_pin_path", path, mode, resolve, 0);
}
hash<auto> sub op(int id, string op, *hash<auto> args) {
    return call_function("dbg_pinned_path_op", id, op, args);
}
bool sub free(int id) {
    return call_function("dbg_pinned_path_free", id);
}
';

#! prints a result; the output is flushed so that it is not mixed with the data written through the pinned path
sub result(string k, auto v) {
    printf("RESULT %s=%s\n", k, v);
    flush();
}

#! pins /dev/stdout in the Program given and makes the operations with it
sub try_pin(Program p, string pfx, bool resolve) {
    hash<auto> h;
    try {
        h = p.callFunction("pin", "/dev/stdout", ("write",), resolve);
    } catch (hash<ExceptionInfo> ex) {
        result(pfx + "-pin", ex.err);
        return;
    }
    if (exists h.errno) {
        result(pfx + "-pin", "errno " + h.errno);
        return;
    }
    result(pfx + "-pin", 0);
    int id = h.id;
    on_exit p.callFunction("free", id);
    result(pfx + "-dirfd", p.callFunction("op", id, "dirfd").rc);
    result(pfx + "-leaf", p.callFunction("op", id, "leaf").leaf);
    hash<auto> s = p.callFunction("op", id, "stat");
    result(pfx + "-stat", s.type ?? ("errno " + s.errno));
    try {
        result(pfx + "-access", p.callFunction("op", id, "access", {"amode": ("W_OK",)}).rc);
    } catch (hash<ExceptionInfo> ex) {
        result(pfx + "-access", ex.err);
    }
    # an O_NOFOLLOW of the caller is kept: /dev/stdout is a link
    try {
        hash<auto> o = p.callFunction("op", id, "open", {"flags": ("O_WRONLY", "O_NOFOLLOW")});
        result(pfx + "-nofollow", o.errno ?? o.rc);
    } catch (hash<ExceptionInfo> ex) {
        result(pfx + "-nofollow", ex.err);
    }
    try {
        hash<auto> o = p.callFunction("op", id, "open", {"flags": ("O_WRONLY", "O_APPEND"),
            "data": "DATA " + pfx + "\n"});
        result(pfx + "-open", o.errno ?? o.rc);
    } catch (hash<ExceptionInfo> ex) {
        result(pfx + "-open", ex.err);
    }
}

Program plain(PO_MODERN);
plain.parse(PinCode, "plain");
try_pin(plain, "resolve", True);
try_pin(plain, "link", False);

SandboxManager manager();
manager.setFilesystemDefaultPolicy(True);
# the debug hooks are uncontrolled APIs
manager.setUncontrolledApiPolicy(True);
Program sandbox(PO_MODERN);
sandbox.setSandboxManager(manager);
sandbox.parse(PinCode, "sandbox");
try_pin(sandbox, "sandbox-resolve", True);
try_pin(sandbox, "sandbox-link", False);
