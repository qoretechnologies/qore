#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdio-std-descriptor-refill.qtest (qore#8347): the parent starts this process with its standard
# descriptors on /dev/null.  The child sets up a Program and the descriptors that the process creates when it first
# uses sockets, pipes and files; then native code (the cppapiuser test module) closes some of the standard descriptors,
# and a sandbox manager is given to the Program.  Arguments: the file that the results are written to, the context,
# and the standard descriptors to close ("0", "1", "2" or "all").  The code of the Program then opens a socket, a pipe
# and a file; the descriptors that it and the host get, and the state of the closed standard descriptors, are written
# to the results file as "<case> <key> <value>" lines.
#
# Contexts:
# - restricting, isolation: a manager that the standard-stream rule restricts
# - trusted: a manager that the rule allows
# - none: no manager (no sandbox is activated)
# - failure: the activation while reopening a standard descriptor fails (debug builds), then again without the failure

%modern
%no-child-restrictions

# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

const CaseCode = "%modern
#! opens a descriptor with the given API and returns the object that holds it, or the error code
auto sub open_case(string api) {
    try {
        switch (api) {
            case \"socket\": {
                Socket s();
                if (s.bind(\"127.0.0.1:0\")) {
                    return \"BIND-ERROR\";
                }
                return s;
            }
            case \"pipe\": return File::getPipe();
            case \"file\": {
                File f();
                f.open2(\"/dev/null\", O_RDONLY);
                return f;
            }
        }
        return \"UNKNOWN-API\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

string out_path = ARGV[0];
string run_ctx = ARGV[1];
list<int> closed = ARGV[2] == "all" ? (0, 1, 2) : (ARGV[2].toInt(),);

list<string> lines;

#! returns a new manager for the context
SandboxManager sub new_manager() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    switch (run_ctx) {
        case "isolation":
            sm.setUncontrolledApiPolicy(True);
            sm.setIsolationDomain("i8347r");
            break;
        case "trusted":
            sm.setUncontrolledApiPolicy(True);
            break;
    }
    return sm;
}

#! returns the descriptors that an object returned by open_case() holds (space-separated), or the error code
string sub descriptors(auto held) {
    switch (held.typeCode()) {
        case NT_STRING: return held;
        case NT_HASH: return sprintf("%d %d", held.read.getPollableDescriptor(), held.write.getPollableDescriptor());
    }
    if (held instanceof Socket) {
        return cpp_api_socket_descriptor(held).toString();
    }
    return held.getPollableDescriptor().toString();
}

# the manager and the Program are set up before the descriptors are closed: the activation is giving the manager to
# the Program
*SandboxManager sm = run_ctx == "none" ? NOTHING : new_manager();
Program p(PO_NO_CHILD_PO_RESTRICTIONS);
p.parse(CaseCode, "cases");

# the descriptors that the process creates when it first uses sockets, pipes and files (the async I/O controller's)
# are created before the standard descriptors are closed, so that the cases get the closed numbers if they are free
list<auto> held;
foreach string api in (("socket", "pipe", "file")) {
    held += p.callFunction("open_case", api);
}
held = ();

# native code closes the standard descriptors, which the parent opened on /dev/null
foreach int fd in (closed) {
    hash<auto> c = cpp_api_fd_write_and_close(fd, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
}

try {
    if (run_ctx == "failure") {
        # the activation while the null device cannot be opened is refused, and the Program has no manager
        try {
            call_function("dbg_standard_refill_fail", sub () {
                p.setSandboxManager(sm);
            });
            lines += "activation qore done";
        } catch (hash<ExceptionInfo> ex) {
            lines += sprintf("activation qore %s", ex.err);
        }
        lines += sprintf("activation manager %s", exists p.getSandboxManager() ? "set" : "none");
        # the same with the C++ API
        hash<auto> h = call_function("dbg_standard_refill_fail_set_manager");
        lines += sprintf("activation cpp %s", h.threw ? "threw" : "done");
        lines += sprintf("activation cpp-sandboxed %y", h.sandboxed);
        # the closed descriptors are still closed: the lowest one is the next descriptor of the host
        {
            File f();
            f.open2("/dev/null", O_RDONLY);
            lines += sprintf("activation still-closed %y", f.getPollableDescriptor() == closed[0]);
        }
    }
    if (sm) {
        p.setSandboxManager(sm);
    }

    # the code of the Program opens a socket first, as the lowest closed descriptor is the next one given out
    foreach string api in (("socket", "pipe", "file")) {
        auto v = p.callFunction("open_case", api);
        held += v;
        lines += sprintf("pgm %s %s", api, descriptors(v));
    }

    # the host's next descriptor
    {
        File f();
        f.open2("/dev/null", O_RDONLY);
        lines += sprintf("host file %d", f.getPollableDescriptor());
    }

    # a refilled descriptor is inherited by the programs that the process starts, as the standard descriptors are
    if (sm) {
        foreach int fd in (closed) {
            lines += sprintf("inherited %d %d", fd, system(sprintf("sh -c 'true %s&%d'", fd ? ">" : "<", fd)));
        }
    }
} catch (hash<ExceptionInfo> ex) {
    lines += sprintf("error - %s:%s", ex.err, ex.desc);
}

# the results file is opened before the refilled descriptors are checked, which closes them
File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
if (sm) {
    # a refilled descriptor is open on the null device
    foreach int fd in (closed) {
        hash<auto> c = cpp_api_fd_write_and_close(fd, "/dev/null", "");
        lines += sprintf("null %d %y", fd, c.same_file && !c.close_rc);
    }
}
f.write(join("\n", lines) + "\n");
f.close();
