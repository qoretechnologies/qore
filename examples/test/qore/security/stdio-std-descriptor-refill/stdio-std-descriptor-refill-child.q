#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of the StdioStdDescriptorRefill-<n>.qtest tests (qore#8347): the parent starts this process with
# its standard descriptors on /dev/null.  The child sets up a Program and the descriptors that the process creates when it first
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
# - none-held: as none, but another thread of the host holds a file on the lowest of the closed standard descriptors
#   (which is not closed before) while the code of the Program opens its descriptors, as a descriptor that another
#   thread of the process opens can for a moment; the thread closes it afterwards (qore#8593)
# - cpp, cpp-xsink: as restricting, with the C++ API variants (debug builds)
# - failure: the activation while reopening a standard descriptor fails, with the Qore API and both C++ API variants,
#   then again without the failure (debug builds)
# - branch-race, branch-restart, branch-restart-taken, branch-eintr, branch-setfd, branch-gone, branch-gone-taken: no
#   activation; the reopening runs alone with a debug plan of a concurrent change of the descriptor table or of a fault
#   (debug builds)
# - unauthorized: the code of a sandboxed Program tries to replace the manager of another Program, which is refused
# - transient: another thread of the host puts a file on the standard descriptor (which is not closed before), holds
#   it across the activation of a restricting manager and closes it afterwards; the code of the Program then creates
#   one descriptor with the API given as the fourth argument, or the host creates a socket ("host-socket")
#   (qore#8533)

%modern
%no-child-restrictions

# the "cppapiuser" test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

# the longest wait for a reply of the other thread of the transient and none-held contexts, which then failed
const HeldReplyTimeout = 60s;

const CaseCode = "%modern
#! opens a descriptor with the given API and returns the object that holds it, or the error code
auto sub open_case(string api) {
    try {
        switch (api) {
            case \"socket\": {
                Socket s();
                # kept, so that a descriptor that a refused bind created stays open and is seen
                Kept += s;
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

#! the sockets created by the cases
list<auto> Kept;

#! returns a listening socket for the \"accept\", \"poll-accept\" and \"connect\" cases of the transient context
Socket sub transient_listener() {
    Socket s();
    s.bind(\"127.0.0.1:0\");
    s.listen();
    return s;
}

#! creates a descriptor with the given API in the transient context and returns the object that holds it, or the
#! error code
auto sub transient_case(string api, *Socket listener, string dir, *code<nothing()> on_poll_wait) {
    try {
        switch (api) {
            case \"socket\": return open_case(api);
            case \"udp-socket\": {
                Socket s();
                Kept += s;
                s.bindINET(\"127.0.0.1\", 0, False, AF_INET, SOCK_DGRAM);
                return s;
            }
            case \"unix-socket\": {
                Socket s();
                Kept += s;
                s.bindUNIX(dir + \"/transient.sock\");
                return s;
            }
            case \"connect\": {
                Socket s();
                Kept += s;
                s.connect(sprintf(\"127.0.0.1:%d\", listener.getSocketInfo().port));
                return s;
            }
            case \"accept\": {
                Socket s = listener.accept();
                Kept += s;
                return s;
            }
            case \"poll-accept\":
            case \"poll-accept-late\": {
                SocketPollOperation op = listener.startPollAccept();
                bool signaled = False;
                while (*hash<SocketPollInfo> pi = op.continuePoll()) {
                    if (!signaled && on_poll_wait) {
                        signaled = True;
                        on_poll_wait();
                    }
                    if (!Socket::poll((pi,), 5s)) {
                        throw \"POLL-ACCEPT-TIMEOUT\", \"timed out waiting for poll-accept\";
                    }
                }
                Socket s = op.getOutput();
                Kept += s;
                return s;
            }
            case \"pipe\":
            case \"file\":
                return open_case(api);
        }
        return \"UNKNOWN-API\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! gives a Program a new manager and returns the error code of its exception, or \"done\"
string sub replace_manager(Program pgm) {
    try {
        pgm.setSandboxManager(new SandboxManager());
        return \"done\";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

string out_path = ARGV[0];
string run_ctx = ARGV[1];
list<int> closed = ARGV[2] == "all" ? (0, 1, 2) : (ARGV[2].toInt(),);
# the API of the transient context
*string transient_api = ARGV[3];

list<string> lines;

#! ends the process if the library is not a debug build, whose debug builtins the debug contexts call
/** The results file then has only the line \c "skip - no-debug-build"; the parent skips the test cases of these
    contexts without a debug build, so this is reached only when the child runs on its own
*/
sub need_debug_build() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        File sf();
        sf.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
        sf.write("skip - no-debug-build\n");
        exit(0);
    }
}

#! returns a new manager for the context
SandboxManager sub new_manager() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.setNetworkBindDefaultPolicy(True);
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

#! what holds standard descriptor fd after the socket v was created: "socket" if v is on it, "free" if it is free
#! (again), "null" if it is open on the null device (a descriptor of the process's own; closed here, then), else "other"
string sub std_holder(int fd, auto v) {
    if (descriptors(v) == fd.toString()) {
        return "socket";
    }
    if (cpp_api_fd_flags(fd) < 0) {
        return "free";
    }
    return cpp_api_fd_write_and_close(fd, "/dev/null", "").same_file ? "null" : "other";
}

# the manager and the Programs are set up before the descriptors are closed: the activation is giving the manager to
# a Program; the debug contexts ("cpp", "cpp-xsink", "failure" and the "branch-" contexts) need a debug build
bool branch = run_ctx =~ /^branch-/;
*SandboxManager sm = (run_ctx =~ /^none/ || branch) ? NOTHING : new_manager();
Program p(PO_NO_CHILD_PO_RESTRICTIONS);
p.parse(CaseCode, "cases");
# the Program that the C++ API gives the manager to in the failure context
*Program p2;
if (run_ctx == "failure") {
    p2 = new Program(PO_NO_CHILD_PO_RESTRICTIONS);
    p2.parse(CaseCode, "cases");
}
# in the "unauthorized" context, the Program of the cases and the Program whose manager it tries to replace are
# sandboxed while the standard descriptors are open
*Program p3;
if (run_ctx == "unauthorized") {
    p.setSandboxManager(sm);
    p3 = new Program(PO_NO_CHILD_PO_RESTRICTIONS);
    p3.setSandboxManager(new_manager());
}
# the file that another thread opens in the "branch-race", "branch-restart" and "branch-gone" contexts
string race_path = out_path + ".race";
{
    File rf();
    rf.open2(race_path, O_CREAT | O_WRONLY | O_TRUNC);
}

# the descriptors that the process creates when it first uses sockets, pipes and files (the async I/O controller's)
# are created before the standard descriptors are closed, so that the cases get the closed numbers if they are free
list<auto> held;
foreach string api in (("socket", "pipe", "file")) {
    held += p.callFunction("open_case", api);
}
held = ();

# the host's next descriptor while the standard descriptors are open
int baseline;
{
    File bf();
    bf.open2("/dev/null", O_RDONLY);
    baseline = bf.getPollableDescriptor();
}

# native code closes the standard descriptors, which the parent opened on /dev/null; in the transient context, the
# other thread puts its file on the number instead, so that the number is never free before the thread holds it: a
# free number is taken by any descriptor that another thread of the process creates at that moment, such as the files
# that the C library opens for itself (the processor count that glibc's allocator reads at a new thread's first
# allocation, for example), so the number that the thread would get by opening a file is not determined
foreach int fd in (run_ctx == "transient" ? () : (run_ctx == "none-held" ? closed[1..] : closed)) {
    hash<auto> c = cpp_api_fd_write_and_close(fd, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
}

#! returns the result of running the reopening with a plan, as result lines
list<string> sub run_branch(hash<auto> plan) {
    need_debug_build();
    hash<auto> r = call_function("dbg_standard_refill_run", plan);
    list<string> rv = (
        sprintf("branch rc %d", r.rc),
        sprintf("branch err %s", r.err ?? "-"),
        sprintf("branch inheritable-msg %y", (r.desc ?? "") =~ /inheritable/),
        sprintf("branch race-opened %d", r.race_opened_fd),
        sprintf("branch race-retaken %d", r.race_retaken_mask),
        sprintf("branch unused %d %d %d", r.getfd_eintr, r.open_eintr, r.race_fd),
        sprintf("branch gone-unused %d", r.record_gone_fd),
    );
    # a descriptor that the reopening left open above the standard descriptors would be open on the null device,
    # which no other descriptor above them is now; the number of the host's next descriptor would not show it
    # reliably, as other threads of the process (the async I/O threads, for example) open and close descriptors at any
    # time (qore#8533); a descriptor that is not open on the null device is left as it is
    list<int> left = select range(3, baseline + 64), cpp_api_fd_write_and_close($1, "/dev/null", "").same_file;
    rv += sprintf("branch next %s", left ? "left " + (foldl $1 + " " + $2, (map $1.toString(), left)) : "none");
    rv += record_lines("record", r.record);
    return rv;
}

#! returns the record of a reopening of the standard descriptors (dbg_standard_refill_last()) as result lines:
#! "<prefix> <fd> <state>", where a descriptor found open is "open-null" (on the null device) or "open-other", and a
#! descriptor in another state that has a file in the record (which only a descriptor found open has) is
#! "<state>-file"
list<string> sub record_lines(string prefix, list<hash<auto>> rec) {
    hash<StatInfo> null_info = hstat("/dev/null");
    list<string> rv;
    foreach hash<auto> h in (rec) {
        string state = h.state;
        if (state == "open") {
            state = (h.dev == null_info.dev && h.ino == null_info.inode) ? "open-null" : "open-other";
        } else if (h.dev || h.ino) {
            state += "-file";
        }
        rv += sprintf("%s %d %s", prefix, $#, state);
    }
    return rv;
}

#! returns the record of the last reopening of the standard descriptors as result lines (see record_lines()), or no
#! lines without a debug build
list<string> sub refill_record(string prefix) {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        return ();
    }
    return record_lines(prefix, call_function("dbg_standard_refill_last"));
}

try {
    switch (run_ctx) {
        # another thread takes descriptor 0 between its check and the open
        case "branch-race":
            lines += run_branch({"race_fd": 0, "race_path": race_path});
            break;
        # another thread takes descriptor 2 between its check and the open and closes descriptors 0 and 1
        case "branch-restart":
            lines += run_branch({"race_fd": 2, "race_path": race_path, "race_close_mask": 3});
            break;
        # as branch-restart, and other threads then take descriptors 0 and 1: the open gets a number above 2, and the
        # descriptors are not checked again
        case "branch-restart-taken":
            lines += run_branch({"race_fd": 2, "race_path": race_path, "race_close_mask": 3, "race_retake": 2});
            break;
        # another thread takes descriptor 2 between its check and the open and closes descriptor 0, so the descriptors
        # are checked again; on the second check, descriptor 1 is found open but cannot be identified, as when another
        # thread's descriptor on it is closed between the check and the fstat() (qore#8593)
        case "branch-gone":
            lines += run_branch({"race_fd": 2, "race_path": race_path, "race_close_mask": 1, "record_gone_fd": 1,
                "record_gone_skip": 1});
            break;
        # as branch-gone, and another thread then takes descriptor 0: the open gets a number above 2, and the
        # descriptors are not checked again
        case "branch-gone-taken":
            lines += run_branch({"race_fd": 2, "race_path": race_path, "race_close_mask": 1, "race_retake": 1,
                "record_gone_fd": 1, "record_gone_skip": 1});
            break;
        # the checks and the opens are interrupted
        case "branch-eintr":
            lines += run_branch({"getfd_eintr": 2, "open_eintr": 2});
            break;
        # close-on-exec cannot be cleared on the reopened descriptor
        case "branch-setfd":
            lines += run_branch({"setfd_fails": True});
            break;
    }

    if (run_ctx == "unauthorized") {
        # a refused replacement reopens no standard descriptor: what they are open on is reported at the end ("is"
        # lines), as a reopening would leave the null device on them
        lines += sprintf("unauthorized result %s", p.callFunction("replace_manager", p3));
    }

    if (run_ctx == "failure") {
        need_debug_build();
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
        # what each reopening found: it fails only if it finds a closed descriptor, which another thread of the
        # process can hold for a moment (qore#8593)
        lines += refill_record("refill-qore");
        # the C++ API variant that reports errors refuses it in the same way
        try {
            hash<auto> h = call_function("dbg_standard_refill_set_manager", p2, sm, "xsink", True);
            lines += sprintf("activation cpp-xsink %s", h.threw ? "threw" : "done");
        } catch (hash<ExceptionInfo> ex) {
            lines += sprintf("activation cpp-xsink %s", ex.err);
        }
        lines += sprintf("activation cpp-xsink-manager %s", exists p2.getSandboxManager() ? "set" : "none");
        lines += refill_record("refill-xsink");
        # the variant that reports no error sets the manager, and the code is also governed by the manager that
        # denies every policy access: it cannot open a socket or a file
        {
            hash<auto> h = call_function("dbg_standard_refill_set_manager", p2, sm, "void", True);
            lines += sprintf("activation cpp-void %s", h.threw ? "threw" : "done");
            lines += sprintf("activation cpp-void-manager %s", exists p2.getSandboxManager() ? "set" : "none");
            # what the failed reopening found and did: the descriptors are left closed; the host's next descriptor
            # would not show it reliably, as other threads of the process open and close descriptors at any time
            # (qore#8533)
            lines += refill_record("refill-void");
            foreach string api in (("socket", "file")) {
                auto v = p2.callFunction("open_case", api);
                held += v;
                lines += sprintf("activation cpp-void-%s %s", api, v.typeCode() == NT_STRING ? v : "opened");
            }
        }
    }
    if (run_ctx == "transient") {
        # another thread of the host puts a file on the standard descriptor in one step (dup2()), as native code can,
        # and holds it across the activation: the reopening finds the descriptor open and leaves it to the thread
        Queue to_thread();
        Queue from_thread();
        # the thread is released however this block is left, so that the child never waits for it
        on_exit {
            to_thread.push(True);
        }
        background sub () {
            # the replies still owed to the main thread
            int owed = 2;
            try {
                # the file that another thread opens in the "branch-" contexts, so that the record of the reopening
                # shows that it found the thread's descriptor
                File tf();
                tf.open2(race_path, O_RDONLY);
                int fd = cpp_api_fd_dup2(tf.getPollableDescriptor(), closed[0]);
                tf.close();
                from_thread.push(fd);
                --owed;
                # held until the sandbox is active, then closed by native code, which frees the number
                to_thread.get();
                hash<auto> c = cpp_api_fd_write_and_close(fd, race_path, "");
                from_thread.push(c.same_file && !c.close_rc ? "closed" : sprintf("not closed: %y", c));
                --owed;
            } catch (hash<ExceptionInfo> ex) {
                # every reply still owed is the error, so that each read of the main thread gets one
                while (owed-- > 0) {
                    from_thread.push(sprintf("%s: %s", ex.err, ex.desc));
                }
            }
        }();
        auto transient_fd = from_thread.get(HeldReplyTimeout);
        lines += sprintf("transient fd %s", transient_fd);
        p.setSandboxManager(sm);
        lines += refill_record("refill");
        # for eager accept cases, the accepted connection is made while the thread still holds the descriptor, so that
        # only the descriptor created by the case can take the number; for poll-accept-late, the host client connects
        # only after the first continuePoll() returns SocketPollInfo (the host socket still cannot take a standard
        # descriptor once a sandbox is active, as the host-socket case guarantees)
        *Socket listener;
        *Socket client;
        *Queue late_connect_go;
        *Queue late_connect_done;
        *code<nothing()> on_poll_wait;
        on_exit {
            if (late_connect_go) {
                late_connect_go.push(True);
                late_connect_go.push(True);
            }
        }
        if (transient_api =~ /accept|connect/) {
            listener = p.callFunction("transient_listener");
            if (transient_api == "poll-accept-late") {
                # Connect only after the first continuePoll() returns a poll request, deterministically exercising
                # multi-step poll-accept (qore#8655)
                late_connect_go = new Queue();
                late_connect_done = new Queue();
                int lport = listener.getSocketInfo().port;
                background sub () {
                    try {
                        late_connect_go.get();
                        Socket c();
                        c.connect(sprintf("127.0.0.1:%d", lport));
                        late_connect_done.push("connected");
                        # hold the client socket open until the case finishes
                        late_connect_go.get();
                    } catch (hash<ExceptionInfo> ex) {
                        late_connect_done.push(sprintf("%s: %s", ex.err, ex.desc));
                    }
                }();
                on_poll_wait = sub () {
                    late_connect_go.push(True);
                };
            } else if (transient_api =~ /accept/) {
                client = new Socket();
                client.connect(sprintf("127.0.0.1:%d", listener.getSocketInfo().port));
            }
        }
        # the thread closes its descriptor with the sandbox active
        to_thread.push(True);
        lines += sprintf("transient close %s", from_thread.get(HeldReplyTimeout));
        # the moves off descriptor 1 from now on (debug builds): once one was made, the null device is on it (qore#8540)
        *int moves_before = Option::HAVE_LIBRARY_DEBUGGING
            ? call_function("dbg_std_descriptor_move_counts")[1]
            : NOTHING;
        # "host-socket" is a socket of the host, which takes no standard descriptor number either once a sandbox was
        # activated in the process (a File of the host can: see stdio-std-descriptor-sandbox.qtest); the others are
        # created by the code of the Program; the parent's directory of the results file is the child's own
        auto v;
        switch (transient_api) {
            case "host-socket": {
                Socket s();
                s.bind("127.0.0.1:0");
                v = s;
                break;
            }
            default:
                v = p.callFunction("transient_case", transient_api, listener, dirname(out_path), on_poll_wait);
                break;
        }
        if (late_connect_done && v instanceof Socket) {
            auto cr = late_connect_done.get(5s);
            if (cr != "connected") {
                throw "POLL-ACCEPT-LATE-CLIENT-ERROR", sprintf("unexpected client connect result: %y", cr);
            }
        }
        held += v;
        lines += sprintf("pgm %s %s", transient_api, descriptors(v));
        if (Option::HAVE_LIBRARY_DEBUGGING && exists moves_before) {
            lines += sprintf("transient moves %d", call_function("dbg_std_descriptor_move_counts")[1] - moves_before);
        }
    }

    if (sm && run_ctx != "unauthorized" && run_ctx != "transient") {
        switch (run_ctx) {
            # the C++ API variants
            case "cpp":
                need_debug_build();
                call_function("dbg_standard_refill_set_manager", p, sm, "void", False);
                break;
            case "cpp-xsink":
                need_debug_build();
                call_function("dbg_standard_refill_set_manager", p, sm, "xsink", False);
                break;
            default:
                p.setSandboxManager(sm);
                break;
        }
        # what the reopening found and did (debug builds): another thread of the process can hold a descriptor on a
        # closed standard number at that moment, which is then left to it (qore#8533)
        lines += refill_record("refill");
        if (Option::HAVE_LIBRARY_DEBUGGING && run_ctx == "failure") {
            # the moves off each standard number so far: once the variant without an ExceptionSink set its manager,
            # a descriptor that the library created on a closed number was moved off it and the null device put on
            # it (qore#8540), which the reopening then found
            lines += sprintf("failure moves %s", foldl $1 + " " + $2, (map $1.toString(),
                call_function("dbg_std_descriptor_move_counts")));
        }
    }

    if (!branch && run_ctx != "unauthorized" && run_ctx != "transient") {
        # none-held: another thread of the host holds a file on the lowest closed standard descriptor while the code
        # of the Program opens its descriptors (qore#8593)
        *Queue held_to_thread;
        *Queue held_from_thread;
        # the thread is released however this block is left, so that the child never waits for it
        on_exit {
            if (held_to_thread) {
                held_to_thread.push(True);
            }
        }
        if (run_ctx == "none-held") {
            held_to_thread = new Queue();
            held_from_thread = new Queue();
            background sub () {
                # the replies still owed to the main thread
                int owed = 2;
                try {
                    File tf();
                    tf.open2(race_path, O_RDONLY);
                    int fd = cpp_api_fd_dup2(tf.getPollableDescriptor(), closed[0]);
                    tf.close();
                    held_from_thread.push(fd);
                    --owed;
                    held_to_thread.get();
                    hash<auto> c = cpp_api_fd_write_and_close(fd, race_path, "");
                    held_from_thread.push(c.same_file && !c.close_rc ? "closed" : sprintf("not closed: %y", c));
                    --owed;
                } catch (hash<ExceptionInfo> ex) {
                    # every reply still owed is the error, so that each read of the main thread gets one
                    while (owed-- > 0) {
                        held_from_thread.push(sprintf("%s: %s", ex.err, ex.desc));
                    }
                }
            }();
            lines += sprintf("held fd %s", held_from_thread.get(HeldReplyTimeout));
        }
        # the code of the Program opens a socket first, as the lowest closed descriptor is the next one given out
        foreach string api in (("socket", "pipe", "file")) {
            auto v = p.callFunction("open_case", api);
            held += v;
            lines += sprintf("pgm %s %s", api, descriptors(v));
            if (api == "socket" && run_ctx =~ /^none/) {
                # what holds the lowest closed number when the socket did not take it: a descriptor that another thread
                # of the process opens can hold it for a moment (qore#8593)
                lines += sprintf("pgm socket-lowest %s", std_holder(closed[0], v));
                # none-held: the other thread holds the lowest one, so the same for the next closed number, which
                # such a moment can hold as well
                if (run_ctx == "none-held" && closed.size() > 1) {
                    lines += sprintf("pgm socket-next %s", std_holder(closed[1], v));
                }
            }
        }
        if (held_to_thread) {
            held_to_thread.push(True);
            lines += sprintf("held close %s", held_from_thread.get(HeldReplyTimeout));
        }

        # the host's next descriptor
        File f();
        f.open2("/dev/null", O_RDONLY);
        lines += sprintf("host file %d", f.getPollableDescriptor());
    }

    # a reopened descriptor is inherited by the programs that the process starts, as the standard descriptors are:
    # open and not close-on-exec (FD_CLOEXEC is 1)
    if (sm || branch) {
        foreach int fd in (branch ? (0, 1, 2) : closed) {
            int flags = cpp_api_fd_flags(fd);
            lines += sprintf("inherited %d %y", fd, flags >= 0 && !(flags & 1));
        }
    }
} catch (hash<ExceptionInfo> ex) {
    lines += sprintf("error - %s:%s", ex.err, ex.desc);
}

# the results file is opened before the descriptors are checked, which closes them
File f();
f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
if (sm || branch) {
    # what a standard descriptor is open on: the null device, the file that another thread opened, or neither
    foreach int fd in (branch ? (0, 1, 2) : closed) {
        string what;
        if (cpp_api_fd_write_and_close(fd, race_path, "").same_file) {
            what = "race";
        } else if (cpp_api_fd_write_and_close(fd, "/dev/null", "").same_file) {
            what = "null";
        } else {
            what = "other";
        }
        lines += sprintf("is %d %s", fd, what);
    }
}
unlink(race_path);
f.write(join("\n", lines) + "\n");
f.close();
