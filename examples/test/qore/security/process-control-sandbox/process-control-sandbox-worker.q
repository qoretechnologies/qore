#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the worker of process-control-sandbox.qtest: calls one process-control builtin in a sandbox context and prints
# "ALLOWED <result>" or "REFUSED <error>" (qore#7871); a builtin that ends the process (exit(), abort()) ends the worker
# when it is allowed
# usage: process-control-sandbox-worker.q <context> <builtin>
#   context: governed (the code of a Program with trusted parse options and a restricting sandbox),
#            call-governed (host code run with SandboxManager::callGoverned() for such a Program),
#            trusted (as governed, with a trusting sandbox), trusted-call-governed (as call-governed, with a trusting
#            sandbox)

%modern
%no-child-restrictions

const Calls = {
    "kill": "kill(pid, 0)",
    "exit": "exit(42)",
    "abort": "abort()",
    # the child of an allowed fork() ends at once
    "fork": "fork() ?: exit(0)",
    "setuid": "setuid(getuid())",
    "seteuid": "seteuid(geteuid())",
    "setgid": "setgid(getgid())",
    "setegid": "setegid(getegid())",
    "setgroups": "setgroups(())",
    "setsid": "setsid()",
    "close_all_fd": "close_all_fd()",
    # an option that is not declared: an error that would end the process
    "getopt": "GetOpt::parseExit({\"x\": \"x\"}, \\opts)",
};

# the same calls in host code (call-governed contexts)
const HostCalls = {
    "kill": int sub (int pid) { return kill(pid, 0); },
    "exit": sub (int pid) { exit(42); },
    "abort": sub (int pid) { abort(); },
    "fork": int sub (int pid) { return fork() ?: exit(0); },
    "setuid": int sub (int pid) { return setuid(getuid()); },
    "seteuid": int sub (int pid) { return seteuid(geteuid()); },
    "setgid": int sub (int pid) { return setgid(getgid()); },
    "setegid": int sub (int pid) { return setegid(getegid()); },
    "setgroups": sub (int pid) { setgroups(()); },
    "setsid": int sub (int pid) { return setsid(); },
    "close_all_fd": sub (int pid) { close_all_fd(); },
    "getopt": hash<auto> sub (int pid) { list<string> opts = ("--not-an-option",); return GetOpt::parseExit({"x": "x"}, \opts); },
};

string ctx = shift ARGV;
string builtin = shift ARGV;
*string call = Calls{builtin};
if (!call) {
    throw "WORKER-ERROR", sprintf("unknown builtin %y", builtin);
}
bool trusting = ctx =~ /^trusted/;
# the contexts in which the code of the Program or host code acting for it calls the builtin
const Contexts = ("governed", "call-governed", "trusted", "trusted-call-governed", "closure", "thread", "child",
    "capability", "barrier", "flag-only");
if (!Contexts.contains(ctx)) {
    throw "WORKER-ERROR", sprintf("unknown context %y", ctx);
}
if ((ctx == "closure" || ctx == "thread" || ctx == "child" || ctx == "flag-only") && builtin != "kill") {
    throw "WORKER-ERROR", sprintf("context %y calls kill() only", ctx);
}

SandboxManager sm();
# a trusting sandbox governs trusted code: it allows uncontrolled APIs (SandboxManager::setUncontrolledApiPolicy());
# the default refuses them, which makes the code that the sandbox governs restricted
sm.setUncontrolledApiPolicy(trusting);
sm.setFilesystemDefaultPolicy(True);
sm.setNetworkDefaultPolicy(True);

# trusted parse options: the functional domains of process control are not restricted when the code is parsed
Program pgm(PO_NEW_STYLE);
# a Program restricted by its flag alone (qore#7737) has no manager: it is made so after its code is parsed
if (ctx != "flag-only") {
    pgm.setSandboxManager(sm);
}
# the code of the Program calls the builtin; the code that it creates calls kill(): a closure that host code calls
# later, a thread that it starts and a Program that it creates; and it calls a capability that host code lent it
pgm.parse(sprintf("auto sub call(int pid) { list<string> opts = (\"--not-an-option\",); return %s; }", call) + "
code sub make_closure(int pid) { return auto sub () { return kill(pid, 0); }; }
string sub in_thread(int pid) {
    Queue q();
    background sub () {
        try {
            q.push(sprintf(\"ALLOWED %y\", kill(pid, 0)));
        } catch (hash<ExceptionInfo> ex) {
            q.push(\"REFUSED \" + ex.err);
        }
    }();
    return q.get();
}
auto sub in_child(int pid) {
    Program child(PO_NEW_STYLE);
    child.parse(\"auto sub c(int pid) { return kill(pid, 0); }\", \"child\");
    return child.callFunction(\"c\", pid);
}
auto sub call_capability(code cap) { return cap(); }
", "process-control-call");
if (ctx == "flag-only") {
    # sandboxed by its flag, without a manager: restricted, as its sandbox cannot be told trusted (debug builds; the
    # test skips the context in other builds)
    if (!Option::HAVE_LIBRARY_DEBUGGING) {
        throw "WORKER-ERROR", "the flag-only context needs a debug build of the library";
    }
    call_function("dbg_make_program_flag_only", pgm);
}

int pid = getpid();
try {
    auto rv;
    switch (ctx) {
        case /call-governed$/:
            # host code that runs for the Program, governed by its sandbox
            rv = SandboxManager::callGoverned(HostCalls{builtin}, pgm, pid);
            break;
        case "closure":
            # a closure that the Program's code created, called by host code with no sandbox on the stack
            rv = pgm.callFunction("make_closure", pid)();
            break;
        case "thread":
            # a thread that the Program's code started: it prints its own result
            print(pgm.callFunction("in_thread", pid) + "\n");
            return;
        case "child":
            rv = pgm.callFunction("in_child", pid);
            break;
        case "capability":
            # a system-policy capability of host code, lent to the Program and called by its code
            rv = pgm.callFunction("call_capability", SandboxManager::createSystemPolicyCall(auto sub () {
                return HostCalls{builtin}(pid);
            }));
            break;
        case "barrier":
            # host code run for the Program with SandboxManager::callGoverned() establishes a policy barrier
            rv = SandboxManager::callGoverned(auto sub () {
                return SandboxManager::callWithSystemPolicy(auto sub () { return HostCalls{builtin}(pid); });
            }, pgm);
            break;
        default:
            rv = pgm.callFunction("call", pid);
            break;
    }
    printf("ALLOWED %y\n", rv);
} catch (hash<ExceptionInfo> ex) {
    printf("REFUSED %s\n", ex.err);
}
