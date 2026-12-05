#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The child process of stdio-std-descriptor-internal.qtest (qore#8540): the parent starts this process with its
# standard descriptors on /dev/null.  Native code (the cppapiuser test module) closes standard descriptor 1, and the
# library then creates one of its own descriptors, which would take the lowest free number; the descriptors that the
# case got, and what descriptor 1 is afterwards, are written to the results file as "<key> <value>" lines.
# Arguments: the results file, the case, and the directory that the case may use.  The process has no other thread
# that creates descriptors while a case runs (signal handling is disabled with -b, and only "cares" and "heal-socket"
# use the async I/O controller, whose descriptors are created before descriptor 1 is closed), so the lowest free
# number is the closed one.  The socket of a QUIC connection migration is checked by
# stdio-std-descriptor-internal-quic.q.
#
# Cases:
# - wakeup: the cancellation wakeup channel of a new thread
# - notifier: an EventNotifier (eventfd, kqueue or pipe)
# - event-loop: an event loop of the async I/O controller and its io_uring, if any (debug builds)
# - backquote: the pipe that the output of a command is read from; with the read end on descriptor 1 the command
#   would get no output, as the descriptor actions of the child closed its standard output
# - tz, policy-pin, module: the descriptors that the library opens and closes again while it loads a time zone,
#   checks a path for a sandbox policy, and loads a module (debug builds: the record of the last move)
# - enabler: another thread holds an EventNotifier across the activation of a sandbox and destroys it afterwards
# - heal: descriptor 1 is closed after the activation of a sandbox; the next descriptor that the library creates for
#   itself is moved, and the null device is put on descriptor 1 again
# - heal-socket: as heal, with a socket that the code of the sandboxed Program creates
# - cares: the socket of a name lookup, with a sandbox activated (debug builds: a local DNS server)
# - module-api: a socket of a module moved with q_move_from_standard_descriptor()
# - module-api-fail: the move fails when no descriptor above 2 can be created, and closes the descriptor

%modern
%no-child-restrictions

%requires ../../DnsTestServer.qm
# the cppapiuser test module is built into the build tree and is not installed; the parent's module path has it
%requires cppapiuser

const CaseCode = "%modern
#! creates a socket and returns it, or the error code
auto sub socket_case() {
    try {
        Socket s();
        if (s.bind(\"127.0.0.1:0\")) {
            return \"BIND-ERROR\";
        }
        return s;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

#! checks a path under the sandbox's filesystem policy
auto sub stat_case(string path) {
    try {
        return hstat(path).type;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
";

string out_path = ARGV[0];
string run_case = ARGV[1];
string dir = ARGV[2];

list<string> lines;
# the objects that hold the descriptors of the case until the results are written
list<auto> held;

#! ends the process if the library is not a debug build; the parent skips these cases without one
sub need_debug_build() {
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        File sf();
        sf.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
        sf.write("skip no-debug-build\n");
        exit(0);
    }
}

#! the number of moves of descriptors off descriptor 1 in the process when it was closed (debug builds)
*int moves_at_close;

#! closes standard descriptor 1, as native code of the host could; the parent opened it on /dev/null
sub close_stdout() {
    hash<auto> c = cpp_api_fd_write_and_close(1, "/dev/null", "");
    if (!c.same_file || c.close_rc) {
        exit(2);
    }
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        moves_at_close = call_function("dbg_std_descriptor_move_counts")[1];
    }
}

#! returns "null" if descriptor 1 is open on the null device, "closed" if it is closed, otherwise "other"
string sub stdout_is() {
    if (cpp_api_fd_flags(1) < 0) {
        return "closed";
    }
    hash<StatInfo> null_info = hstat("/dev/null");
    *hash<auto> h = cpp_api_fd_stat(1);
    return (h && h.dev == null_info.dev && h.inode == null_info.inode) ? "null" : "other";
}

#! returns a manager that restricts the code of a Program, with a filesystem policy that has a path, so that every
#! path that the code uses is checked and pinned
SandboxManager sub new_manager() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(True);
    sm.setNetworkDefaultPolicy(True);
    sm.addFilesystemDeniedPath(dir + "/denied");
    return sm;
}

#! returns the last move of a standard descriptor in this thread as result lines (debug builds)
list<string> sub move_record() {
    hash<auto> h = call_function("dbg_std_descriptor_move_last");
    return (
        sprintf("move-count %d", h.count),
        sprintf("move-from %d", h.from),
        sprintf("move-to %d", h.to),
    );
}

#! returns the descriptors among 0 .. \a max that are sockets connected to \a port on the loopback address
list<int> sub peers_of(int port, int max) {
    return select range(0, max), (cpp_api_fd_socket_ports($1).peer ?? -1) == port;
}

try {
    switch (run_case) {
        case "wakeup": {
            close_stdout();
            Queue q();
            background sub () {
                try {
                    q.push(cpp_api_wakeup_fd());
                } catch (hash<ExceptionInfo> ex) {
                    q.push(sprintf("%s: %s", ex.err, ex.desc));
                }
            }();
            lines += sprintf("fds %s", q.get());
            break;
        }

        case "notifier": {
            close_stdout();
            EventNotifier n();
            held += n;
            lines += sprintf("fds %d", n.fd());
            break;
        }

        case "event-loop": {
            need_debug_build();
            close_stdout();
            list<int> fds = call_function("dbg_internal_descriptors", "event-loop");
            lines += sprintf("fds %s", foldl $1 + " " + $2, (map $1.toString(), fds));
            break;
        }

        case "backquote": {
            close_stdout();
            string output = `printf x`;
            lines += sprintf("output %y", output);
            break;
        }

        case "tz": {
            need_debug_build();
            close_stdout();
            # a region that the process has not loaded yet
            TimeZone tz("Pacific/Chatham");
            held += tz;
            lines += move_record();
            break;
        }

        case "policy-pin": {
            need_debug_build();
            Program p(PO_NO_CHILD_PO_RESTRICTIONS);
            p.parse(CaseCode, "cases");
            p.setSandboxManager(new_manager());
            close_stdout();
            lines += sprintf("stat %s", p.callFunction("stat_case", dir));
            lines += move_record();
            break;
        }

        case "module": {
            need_debug_build();
            string path = dir + "/StdInternalTestModule.qm";
            {
                File f();
                f.open2(path, O_CREAT | O_WRONLY | O_TRUNC);
                f.write("%modern\nmodule StdInternalTestModule {\n    version = \"1.0\";\n    desc = \"test\";\n"
                    "    author = \"test\";\n    url = \"http://qore.org\";\n}\n"
                    "public namespace StdInternalTestModule {\n    public const X = 1;\n}\n");
            }
            close_stdout();
            load_module(path);
            lines += move_record();
            break;
        }

        case "enabler": {
            SandboxManager sm = new_manager();
            Program p(PO_NO_CHILD_PO_RESTRICTIONS);
            p.parse(CaseCode, "cases");
            close_stdout();
            # another thread creates a descriptor of the library, which would take descriptor 1, and holds it across
            # the activation; it destroys it with the sandbox active
            Queue to_thread();
            Queue from_thread();
            background sub () {
                try {
                    EventNotifier n();
                    from_thread.push(n.fd());
                    to_thread.get();
                    delete n;
                    from_thread.push("closed");
                } catch (hash<ExceptionInfo> ex) {
                    from_thread.push(sprintf("%s: %s", ex.err, ex.desc));
                }
            }();
            lines += sprintf("fds %s", from_thread.get());
            p.setSandboxManager(sm);
            to_thread.push(True);
            lines += sprintf("holder %s", from_thread.get());
            break;
        }

        case "heal": {
            SandboxManager sm = new_manager();
            Program p(PO_NO_CHILD_PO_RESTRICTIONS);
            p.parse(CaseCode, "cases");
            p.setSandboxManager(sm);
            close_stdout();
            EventNotifier n();
            held += n;
            lines += sprintf("fds %d", n.fd());
            break;
        }

        case "heal-socket": {
            SandboxManager sm = new_manager();
            Program p(PO_NO_CHILD_PO_RESTRICTIONS);
            p.parse(CaseCode, "cases");
            p.setSandboxManager(sm);
            close_stdout();
            auto v = p.callFunction("socket_case");
            held += v;
            lines += sprintf("fds %s", v instanceof Socket ? cpp_api_socket_descriptor(v).toString() : v);
            break;
        }

        case "cares": {
            need_debug_build();
            # the server receives the query and never answers; the lookup is aborted once the socket was checked
            Socket dns();
            dns.bindINET("127.0.0.1", "0", False, AF_INET, SOCK_DGRAM);
            held += dns;
            int dns_port = dns.getSocketInfo().port;
            string servers = call_function("dbg_cares_set_servers", "127.0.0.1:" + dns_port);
            hash<auto> opts = call_function("dbg_cares_set_query_options", {"tries": 1, "timeout_ms": 60000});
            Program p(PO_NO_CHILD_PO_RESTRICTIONS);
            p.parse(CaseCode, "cases");
            p.setSandboxManager(new_manager());
            # the async I/O controller's descriptors are created before descriptor 1 is closed
            {
                Socket s();
                s.bind("127.0.0.1:0");
            }
            close_stdout();
            Socket s();
            held += s;
            Queue done = AsyncIoController::submit(<SocketPollOperationInfo>{
                "sock": s,
                "spop": s.startPollConnect("std-internal.qore-test.:80"),
                "owner": "stdio-std-descriptor-internal",
                "to": 60s,
            });
            if (!dns.isDataAvailable(30s)) {
                lines += "error - no-query";
            } else {
                # the resolver's socket is connected to the server, and is open until the lookup ends
                lines += sprintf("fds %s", foldl $1 + " " + $2, (map $1.toString(), peers_of(dns_port, 1024)));
            }
            s.close();
            done.get(30s);
            call_function("dbg_cares_set_query_options", opts);
            call_function("dbg_cares_set_servers", servers);
            break;
        }

        case "module-api": {
            close_stdout();
            hash<auto> r = call_function("cpp_api_std_move", "socket");
            lines += sprintf("fds %d", r.fd);
            lines += sprintf("rc %d", r.rc);
            break;
        }

        case "module-api-fail": {
            close_stdout();
            hash<auto> r = call_function("cpp_api_std_move", "fail");
            lines += sprintf("rc %d", r.rc);
            lines += sprintf("errno %s", r.err);
            lines += sprintf("original %s", r.original_open ? "open" : "closed");
            break;
        }

        default:
            lines += sprintf("error - unknown case %y", run_case);
            break;
    }
    lines += sprintf("stdout %s", stdout_is());
    if (Option::HAVE_LIBRARY_DEBUGGING && exists moves_at_close) {
        lines += sprintf("moves %d", call_function("dbg_std_descriptor_move_counts")[1] - moves_at_close);
    }
} catch (hash<ExceptionInfo> ex) {
    lines += sprintf("error - %s:%s", ex.err, ex.desc);
}

# the results file is opened last: it would take a free standard descriptor
{
    File f();
    f.open2(out_path, O_CREAT | O_WRONLY | O_TRUNC);
    f.write(join("\n", lines) + "\n");
}
held = ();
