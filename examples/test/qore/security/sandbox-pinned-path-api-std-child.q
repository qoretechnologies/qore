#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdDescriptorTest() in sandbox-pinned-path-api.qtest (qore#8548), started with its standard
# descriptors on /dev/null: native code (the "cppapiuser" test module) closes descriptor 1, then the code of a Program
# pins paths and opens files with the module API for pinned paths (through the debug hooks).  Neither the directory
# descriptor that a pinned path holds nor a descriptor that an open returns may keep the closed number: the file would
# become the standard output of the process.  The descriptor that gets the number is moved above 2
# (q_move_from_standard_descriptor()), which dbg_std_descriptor_move_last() records.  Writes the results to the file
# given as "<key> <value>" lines.
#
# arguments: the directory of the files, the results file, the context: "plain" (a Program without a sandbox, and no
# sandbox activated in the process: the number is left closed after a move) or "sandbox" (a sandboxed Program: the null
# device is put on the number after a move)

%modern

# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

const PinCode = '
hash<auto> sub pin(string path) {
    return call_function("dbg_pin_path", path, ("write", "create"), False, 0);
}
hash<auto> sub op(int id, string op, *hash<auto> args) {
    return call_function("dbg_pinned_path_op", id, op, args);
}
bool sub free(int id) {
    return call_function("dbg_pinned_path_free", id);
}
';

string dir = ARGV[0];
string out_path = ARGV[1];
string ctx = ARGV[2];

# the results file is opened while descriptor 1 is open, so that it does not take the number
File out();
out.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);

#! writes a result line
sub result(string k, auto v) {
    out.printf("%s %s\n", k, v);
}

# the Program is set up, and a sandbox activated, while the standard descriptors are open: the activation reopens a
# closed standard descriptor on the null device
Program p(PO_MODERN);
if (ctx == "sandbox") {
    SandboxManager manager();
    manager.setFilesystemDefaultPolicy(True);
    # the debug hooks are uncontrolled APIs
    manager.setUncontrolledApiPolicy(True);
    p.setSandboxManager(manager);
}
p.parse(PinCode, ctx);

#! returns the standard descriptor that the last move in this thread freed (-1: none), and resets the record
int sub moved_from() {
    return call_function("dbg_std_descriptor_move_last").from;
}

#! closes descriptor 1 if the null device is on it; returns its state before: "closed", "null" (the null device), or
#! "other" (another file, which is left open)
string sub close_std() {
    if (cpp_api_fd_flags(1) < 0) {
        return "closed";
    }
    hash<auto> c = cpp_api_fd_write_and_close(1, "/dev/null", "");
    if (!c.same_file) {
        return "other";
    }
    if (c.close_rc) {
        exit(2);
    }
    return "null";
}

#! opens the file of the pinned path and another file of the directory pinned and writes to them; writes the
#! descriptors that the opens returned and the standard descriptor that each one was moved from
sub open_files(string pfx, int id) {
    hash<auto> o = p.callFunction("op", id, "open", {"flags": ("O_WRONLY", "O_CREAT", "O_TRUNC"),
        "data": pfx + " data\n"});
    result(pfx + "-open", o.fd ?? ("errno " + o.errno));
    result(pfx + "-open-moved", moved_from());
    o = p.callFunction("op", id, "open", {"name": pfx + "-sibling.txt", "flags": ("O_WRONLY", "O_CREAT", "O_TRUNC"),
        "data": pfx + " sibling\n"});
    result(pfx + "-sibling", o.fd ?? ("errno " + o.errno));
    result(pfx + "-sibling-moved", moved_from());
}

#! pins the path of the target given; returns the ID of the pinned path, or NOTHING after writing the error
*int sub pin(string pfx, string target) {
    hash<auto> h = p.callFunction("pin", dir + "/" + target);
    if (exists h.errno) {
        result(pfx + "-pin", "errno " + h.errno);
        return;
    }
    result(pfx + "-pin", 0);
    return h.id;
}

# a first pin and open, made while the standard descriptors are open, so that a descriptor that the process creates
# when it first uses the API is not one that the cases count
{
    *int id = pin("warmup", "warmup.txt");
    if (exists id) {
        open_files("warmup", id);
        p.callFunction("free", id);
    }
}
# the path of the "held" case is pinned while descriptor 1 is open: only its opens can get the number
*int held = pin("held", "held.txt");
moved_from();

# native code closes descriptor 1, which the parent opened on /dev/null
result("closed", close_std());

# a path pinned while descriptor 1 is closed: its directory descriptor is the first descriptor created
{
    *int id = pin("new", "new.txt");
    result("new-pin-moved", moved_from());
    if (exists id) {
        result("new-dirfd", p.callFunction("op", id, "dirfd").fd);
        open_files("new", id);
        p.callFunction("free", id);
    }
    result("new-after", close_std());
}

# a path pinned before descriptor 1 was closed: its first open is the first descriptor created
if (exists held) {
    open_files("held", held);
    p.callFunction("free", held);
    result("held-after", close_std());
}
