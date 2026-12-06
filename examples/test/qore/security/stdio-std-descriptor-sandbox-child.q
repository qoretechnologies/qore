#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdio-std-descriptor-sandbox.qtest (qore#8347): the parent starts this process with its
# standard descriptors on /dev/null, and native code (the cppapiuser test module) closes one of them (0, 1 or 2, the
# third argument) once the sandbox is set up, as a module or an embedding application can (the startup of the process
# and the activation of a sandbox reopen missing standard descriptors).  Code in a given sandbox context opens
# descriptors, which would take the closed number, and calls the methods that the standard-stream guard covers on a
# File of the host whose descriptor has that number, and on Files of the host that share its open file description;
# the result of each case is written to the file given as the first argument.  The fourth argument is a directory of
# the child's own for unnamed files (File::openUnnamed(), qore#8259).

%modern
%no-child-restrictions

# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

const CaseCode = "%modern
#! returns the arguments of a method called in a case
list<auto> sub method_args(string method) {
    switch (method) {
        case \"chmod\": return (hstat(\"/dev/null\").mode & 07777,);
        case \"linkUnnamed\": return (UnnamedDir + \"/never-linked\",);
        case \"openUnnamed\": return (UnnamedDir,);
        case \"setPos\": return (0,);
        case \"chown\": return (-1, -1);
        case \"setTerminalAttributes\": return (TCSANOW, new TermIOS());
        case \"setCharset\":
        case \"setEncoding\": return (\"ISO-8859-2\",);
        case \"open\":
        case \"open2\":
        case \"startPollRead\": return (\"/dev/null\",);
    }
    return ();
}

#! returns a new File of the caller, open on /dev/null
File sub own_file() {
    File f();
    f.open2(\"/dev/null\", O_RDONLY);
    return f;
}

#! calls a method on a File that the host made and returns the error code of its exception, or \"done\"
string sub run_case(string method, File given) {
    try {
        switch (method) {
            # the File is redirected onto a File of the caller
            case \"redirect\": given.redirect(own_file()); break;
            # a File of the caller is redirected onto the File
            case \"target\": own_file().redirect(given); break;
            # the File is redirected onto itself
            case \"self\": given.redirect(given); break;
            case \"FilePollOperation\": new FilePollOperation(given, \"/dev/null\", True); break;
            default: call_object_method_args(given, method, method_args(method)); break;
        }
        return \"done\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! opens a descriptor in the caller's code with the given API and returns what holds it, or the error code of its
#! exception
auto sub open_case(string api) {
    try {
        switch (api) {
            case \"open\": {
                File f();
                f.open(\"/dev/null\");
                return f;
            }
            case \"open2\": {
                File f();
                f.open2(\"/dev/null\");
                return f;
            }
            case \"startPollRead\": {
                File f();
                return (f, f.startPollRead(\"/dev/null\"));
            }
            case \"FilePollOperation\": {
                File f();
                return (f, new FilePollOperation(f, \"/dev/null\", True));
            }
            case \"getPipe\": return File::getPipe();
            # a regular file, which std_descriptor_holder() tells from the null device by its identity
            case \"open2-file\": {
                File f();
                f.open2(UnnamedDir + \"/case-file\", O_CREAT | O_WRONLY | O_TRUNC);
                return f;
            }
            case \"openUnnamed\": {
                File f();
                f.openUnnamed(UnnamedDir, 0600, O_RDWR);
                return f;
            }
            # the unnamed file is linked through the descriptor that it was opened with
            case \"linkUnnamed\": {
                File f();
                f.openUnnamed(UnnamedDir, 0600, O_RDWR);
                f.write(\"8347\");
                f.linkUnnamed(UnnamedDir + \"/linked\");
                return f;
            }
            case \"FileInputStream\": return new FileInputStream(\"/dev/null\");
            case \"FileOutputStream\": return new FileOutputStream(\"/dev/null\", True);
        }
        return \"UNKNOWN-API\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

#! the methods that act on the open file description, the file or the terminal of the descriptor
const DescriptionMethods = ("setPos", "lock", "lockBlocking", "chown", "chmod", "linkUnnamed",
    "setTerminalAttributes");

#! the methods that close or replace the object's own descriptor
const DescriptorMethods = ("open", "open2", "openUnnamed", "close", "redirect", "startPollRead",
    "FilePollOperation");

#! the methods that act only on the object
const ObjectMethods = ("setCharset", "setEncoding", "setEncodingErrors", "setEventQueue");

#! the APIs that open a descriptor
const OpenApis = ("open", "open2", "startPollRead", "FilePollOperation", "getPipe", "FileInputStream",
    "FileOutputStream");

#! the APIs that open an unnamed file; reported apart, as the file system of the directory may not support them
const UnnamedApis = ("openUnnamed", "linkUnnamed");

string out_path = ARGV[0];
string run_ctx = ARGV[1];
int closed_fd = ARGV[2].toInt();
string unnamed_dir = ARGV[3];

# a manager for the context
*SandboxManager sm;
switch (run_ctx) {
    case "none":
        break;
    # a trusted (allow-all) manager
    case "trusted":
    # an isolation domain without a filesystem restriction
    case "isolation": {
        sm = new SandboxManager();
        sm.setFilesystemDefaultPolicy(True);
        sm.setNetworkDefaultPolicy(True);
        sm.setUncontrolledApiPolicy(True);
        if (run_ctx == "isolation") {
            sm.setIsolationDomain("i8347");
        }
        break;
    }
    # a restricting manager; "policy" runs each case in a system-policy capability of the host
    case "restricting":
    case "policy": {
        sm = new SandboxManager();
        sm.setFilesystemDefaultPolicy(True);
        break;
    }
    default:
        exit(1);
}

Program p(PO_NO_CHILD_PO_RESTRICTIONS);
if (sm) {
    p.setSandboxManager(sm);
}
# with "policy", the sandboxed code runs each case through the capability that it is given
string case_code = sprintf("%%modern\nconst UnnamedDir = %y;\n", unnamed_dir) + CaseCode;
p.parse(case_code + (run_ctx == "policy"
    ? "auto sub run(code cap, string func, string arg, *File given) {
        return cap(func, arg, given);
    }"
    : ""), "cases");

# the same cases in code that no sandbox governs, for the capability
Program host(PO_NO_CHILD_PO_RESTRICTIONS);
host.parse(case_code, "cases");
code cap = SandboxManager::createSystemPolicyCall(auto sub (string func, string arg, *File given) {
    return given ? host.callFunction(func, arg, given) : host.callFunction(func, arg);
});

# the descriptors that the async I/O controller creates for itself when it is first used are created before the
# standard descriptor is closed: once a sandbox was activated, a descriptor of the library that is created on a closed
# standard number is moved and the null device is put on the number (qore#8540), which would hide what the cases do
{
    File f();
    AbstractPollOperation op = f.startPollRead("/dev/null");
    Queue q = AsyncIoController::submit(<SocketPollOperationInfo>{"sock": f, "spop": op, "owner": "warm-up"});
    q.get();
}

# native code closes the standard descriptor, which the parent opened on /dev/null, once the sandbox is set up: a
# standard descriptor that is closed when a sandbox manager is given to a Program is reopened on the null device
# (stdio-std-descriptor-refill.qtest)
{
    hash<auto> c = cpp_api_fd_write_and_close(closed_fd, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
}

#! returns the result of a case in the context
auto sub run(string func, string arg, *File given) {
    if (run_ctx == "policy") {
        return p.callFunction("run", cap, func, arg, given);
    }
    return given ? p.callFunction(func, arg, given) : p.callFunction(func, arg);
}

#! returns a new File of the host, open on /dev/null
File sub host_file() {
    File f();
    f.open2("/dev/null", O_RDWR);
    return f;
}

#! classifies what holds a descriptor number by its identity (qore#8540): reusable by the tests whose children check
#! which descriptor takes a closed standard descriptor number
/** Another thread of a process can hold a free descriptor number for a moment with a file that the C library opens for
    itself (glibc reads /sys/devices/system/cpu/online at a new thread's first allocation, and
    /proc/sys/vm/overcommit_memory when the heap of a thread is shrunk, for example), so the number that an open gets is
    not determined by the descriptors of the code alone.  What holds the number tells them apart:
    - \c "free": nothing (the holder of a moment ago has closed it)
    - \c "case": a descriptor of the kind that the cases of this test create: the null device, a pipe, or a file in
      the directory of the unnamed files (one linked there, or one not linked anywhere on that file system)
    - \c "transient": a regular file elsewhere, as the C library's own files are
    - \c "other": anything else (a directory, a socket, another device): a descriptor that the library or a case
      created and that the number must not keep, as the C library's own files are none of these

    @param fd the descriptor number
    @param case_dir the directory in which the cases create their unnamed files
*/
string sub std_descriptor_holder(int fd, string case_dir) {
    *hash<auto> st = cpp_api_fd_stat(fd);
    if (!st) {
        return "free";
    }
    switch (st.type) {
        case "char": {
            hash<StatInfo> null_info = hstat("/dev/null");
            return (st.dev == null_info.dev && st.inode == null_info.inode) ? "case" : "other";
        }
        case "fifo":
            return "case";
        case "regular": {
            hash<StatInfo> dir_info = hstat(case_dir);
            if (st.dev == dir_info.dev) {
                if (!st.nlink) {
                    return "case";
                }
                foreach string name in (glob(case_dir + "/*")) {
                    *hash<StatInfo> fi = hlstat(name);
                    if (fi && fi.inode == st.inode && fi.dev == st.dev) {
                        return "case";
                    }
                }
            }
            return "transient";
        }
    }
    return "other";
}

#! returns a File of the host whose descriptor has the number of the closed standard descriptor, or nothing if
#! another thread held the free number with a file of its own when the File was opened
/** A case that created a descriptor of the library while the number was free (the descriptor with which the policy of
    a sandbox checks a path, for example) had the null device put on it (qore#8540): native code closes it again.

    A File can only be given a number by an open, which takes the lowest free one; another thread of the process can
    hold the number at that moment with a file of the C library (see std_descriptor_holder()), which is not a failure of
    the setup, while any other holder (a case's descriptor that keeps the number) is an error.
*/
*File sub std_fd_file() {
    reclose();
    File f = host_file();
    if (f.getPollableDescriptor() != closed_fd) {
        string holder = std_descriptor_holder(closed_fd, unnamed_dir);
        if (holder == "free" || holder == "transient") {
            return;
        }
        throw "SETUP-ERROR", sprintf("the File of the host has descriptor %d, not %d, which holds a descriptor of "
            "kind %y", f.getPollableDescriptor(), closed_fd, holder);
    }
    return f;
}

#! returns a File of the host that was redirected onto the File whose descriptor is the standard descriptor, or nothing
#! (see std_fd_file())
*File sub joined_std_fd() {
    *File h = std_fd_file();
    if (!h) {
        return;
    }
    File g = host_file();
    g.redirect(h);
    return g;
}

#! returns a File of the host that the File whose descriptor is the standard descriptor was redirected onto, or nothing
#! (see std_fd_file())
*File sub replaced_std_fd() {
    *File h = std_fd_file();
    if (!h) {
        return;
    }
    File x = host_file();
    h.redirect(x);
    return x;
}

#! runs a case on a File of the host (see std_fd_file()); "SETUP-RACE" if no such File could be made
string sub run_std_case(string m, *File given) {
    return given ? run("run_case", m, given) : "SETUP-RACE";
}

#! returns "free" if the closed standard descriptor is free (an open of the host takes it), "null" if the null device
#! was put on it again as a standard descriptor (inherited by the programs that the process starts: not close-on-exec,
#! as no File of a case is; qore#8540), which native code then closes again, "transient" if another thread held the
#! free number with a file of the C library when the host opened its File, or none holds it any more (see
#! std_descriptor_holder()), "taken" if a descriptor of the kind that the cases create holds it, else "other" (a
#! directory, a socket or another device: an error in every context)
string sub probe() {
    if (reclose()) {
        return "null";
    }
    File f = host_file();
    if (f.getPollableDescriptor() == closed_fd) {
        return "free";
    }
    string holder = std_descriptor_holder(closed_fd, unnamed_dir);
    switch (holder) {
        case "free":
        case "transient":
            return "transient";
        case "case":
            return "taken";
    }
    return "other";
}

#! closes the standard descriptor again if the null device was put on it as a standard descriptor (not close-on-exec,
#! as no File of the cases is; qore#8540); returns True if it did
bool sub reclose() {
    int flags = cpp_api_fd_flags(closed_fd);
    if (flags >= 0 && !(flags & 1)) {
        hash<auto> c = cpp_api_fd_write_and_close(closed_fd, "/dev/null", "");
        return c.same_file && !c.close_rc;
    }
    return False;
}

#! returns the number of moves of descriptors off the closed standard descriptor number in the process (debug
#! builds; qore#8540)
*int sub moves() {
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        return call_function("dbg_std_descriptor_move_counts")[closed_fd];
    }
}

list<string> lines;
try {
    # the descriptors opened by the code of the context, and the moves of descriptors off the closed number meanwhile
    # (debug builds): the null device is put on the number only after a move (qore#8540)
    foreach string api in (OpenApis) {
        *int before = moves();
        auto held = run("open_case", api);
        lines += sprintf("own %s %s", api, held.typeCode() == NT_STRING ? held : probe());
        if (exists before) {
            lines += sprintf("own-moves %s %d", api, moves() - before);
        }
        remove held;
    }
    # restricted code opens a file without the null device that the move of a policy pin's descriptor would put on the
    # closed number first (debug builds): the file then gets the free number, which the rule for the descriptors of
    # restricted code moves (qore#8347)
    if (Option::HAVE_LIBRARY_DEBUGGING && sm && run_ctx != "trusted") {
        auto held;
        {
            bool prev = call_function("dbg_std_heal_off", True);
            on_exit call_function("dbg_std_heal_off", prev);
            held = run("open_case", "open2-file");
        }
        lines += sprintf("ownfile open2-file %s", held.typeCode() == NT_STRING ? held : probe());
        remove held;
    }
    foreach string api in (UnnamedApis) {
        *int before = moves();
        auto held = run("open_case", api);
        lines += sprintf("unnamed %s %s", api, held.typeCode() == NT_STRING ? held : probe());
        if (exists before) {
            lines += sprintf("unnamed-moves %s %d", api, moves() - before);
        }
        remove held;
    }
    # the data written before the link is at the path
    {
        string linked = unnamed_dir + "/linked";
        lines += sprintf("linked - %s", is_file(linked) ? ReadOnlyFile::readTextFile(linked) : "missing");
    }
    lines += sprintf("setup - %s", probe());

    foreach string m in (DescriptionMethods + DescriptorMethods + ObjectMethods + ("target", "self")) {
        lines += sprintf("fd %s %s", m, run_std_case(m, std_fd_file()));
    }
    foreach string m in (DescriptionMethods + ("close", "open2")) {
        lines += sprintf("joined %s %s", m, run_std_case(m, joined_std_fd()));
        lines += sprintf("replaced %s %s", m, run_std_case(m, replaced_std_fd()));
    }
    # what std_descriptor_holder() makes of descriptors of known kinds, after the cases (the descriptors of the host
    # take the closed number)
    reclose();
    lines += sprintf("holder closed %s", std_descriptor_holder(closed_fd, unnamed_dir));
    {
        File n = host_file();
        lines += sprintf("holder null %s", std_descriptor_holder(n.getPollableDescriptor(), unnamed_dir));
        hash<auto> pipe = File::getPipe();
        lines += sprintf("holder pipe %s", std_descriptor_holder(pipe.read.getPollableDescriptor(), unnamed_dir));
        # a regular file outside the directory of the unnamed files, as the C library's own files are
        File s();
        s.open2(get_script_path(), O_RDONLY);
        lines += sprintf("holder elsewhere %s", std_descriptor_holder(s.getPollableDescriptor(), unnamed_dir));
        # a socket, which no C library file is
        Socket sock();
        sock.bind("127.0.0.1:0");
        lines += sprintf("holder socket %s", std_descriptor_holder(cpp_api_socket_descriptor(sock), unnamed_dir));
        try {
            File u();
            u.openUnnamed(unnamed_dir, 0600, O_RDWR);
            lines += sprintf("holder unnamed %s", std_descriptor_holder(u.getPollableDescriptor(), unnamed_dir));
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err != "UNNAMED-FILE-UNSUPPORTED") {
                rethrow;
            }
        }
    }
} catch (hash<ExceptionInfo> ex) {
    lines += sprintf("error - %s", ex.err);
}

File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
f.write(join("\n", lines) + "\n");
f.close();
