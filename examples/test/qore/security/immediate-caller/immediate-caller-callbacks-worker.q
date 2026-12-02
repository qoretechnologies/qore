#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of immediate-caller-inherited.qtest for the callbacks that restricted code registers: the immediate
# caller (SandboxManager::getImmediateCaller()) asked by the code of a host Program, directly and through library code,
# in a signal handler and in the completion callback of a poll operation that a tenant registered (qore#8256); prints
# "<case>=<result>".  It runs with signal handling (without -b); the argument is the execution mode of the tenant
# Programs that it creates (default: ast)

%modern
%no-child-restrictions

%requires ImmAsk
%requires ImmOther

#! the code of each tenant: it runs the host's closures in a signal handler and in a poll operation's completion
#! callback that it registers; each is triggered at once (a signal to the process itself, a socket of the host with
#! data ready)
const TenantCode = "%modern
auto sub t_signal(code c) {
    Queue q();
    set_signal_handler(SIGUSR2, sub (softint sig) { q.push(c()); });
    on_exit remove_signal_handler(SIGUSR2);
    kill(getpid(), SIGUSR2);
    return q.get();
}
auto sub t_poll(code c, Socket s) {
    Queue q();
    DelegatingPollOperation op(s.startPollRecvString(1), sub (hash<SocketPollResultInfo> r) { q.push(c()); });
    AsyncIoController::submit(<SocketPollOperationInfo>{\"sock\": s, \"spop\": op, \"owner\": \"tenant\"});
    return q.get();
}
";

#! the execution modes of the tenant Programs
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! a summary of an immediate caller: who it is, whether it is restricted and the run of trusted code below it, or
#! "unknown"; or the error that refused the callback's registration
string sub describe(auto c, int host_id) {
    if (c.typeCode() == NT_STRING) {
        return "refused: " + c;
    }
    if (!c) {
        return "unknown";
    }
    string who = c.program_id == host_id ? "host" : "other";
    return sprintf("%s restricted=%y run=%s", who, c.restricted,
        exists c.trusted_frame ? sprintf("%d", c.frame - c.trusted_frame) : "none");
}

#! returns a tenant Program; \a trusting gives it a sandbox that trusts its code with uncontrolled APIs
Program sub tenant(bool sandboxed, string mode, bool trusting = False) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS, True);
    p.setExecMode(Modes{mode});
    if (sandboxed) {
        SandboxManager sm();
        if (trusting) {
            sm.setUncontrolledApiPolicy(True);
        }
        p.setSandboxManager(sm);
    }
    p.parse(TenantCode, "tenant");
    return p;
}

#! has the tenant register the callback \a cb, which runs \a c, and triggers it
auto sub trigger(Program p, string cb, code c) {
    if (cb == "signal") {
        # sandboxed code (the sandboxed and the trusting tenants) cannot set a signal handler (a process-wide registry):
        # the tenant's handler then never runs
        try {
            return p.callFunction("t_signal", c);
        } catch (hash<ExceptionInfo> ex) {
            return ex.err;
        }
    }
    # a connected socket with data to read
    Socket l();
    l.bind("127.0.0.1:0");
    l.listen();
    Socket s();
    s.connect("127.0.0.1:" + l.getSocketInfo().port);
    Socket a = l.accept();
    a.send("x");
    return p.callFunction("t_poll", c, s);
}

string mode = ARGV[0] ?? "ast";
int host_id = SandboxManager::getCallerProgramId();

# the host's closures: they ask through library code, directly, and through library code that asks library code
code via_module = *hash<auto> sub () { return ImmAsk::ask(); };
code direct = *hash<auto> sub () { return SandboxManager::getImmediateCaller(); };
code via_library = *hash<auto> sub () { return ImmOther::ask_via(); };

hash<string, string> results;
# name, sandboxed, sandbox trusts its code with uncontrolled APIs
foreach list<auto> t in (("sandboxed", True, False), ("trusting", True, True), ("unrestricted", False, False)) {
    Program p = tenant(t[1], mode, t[2]);
    string tn = t[0];
    foreach string cb in ("poll", "signal") {
        if (cb == "signal" && !Option::HAVE_SIGNAL_HANDLING) {
            continue;
        }
        results{tn + "-" + cb + "-module"} = describe(trigger(p, cb, via_module), host_id);
        results{tn + "-" + cb + "-direct"} = describe(trigger(p, cb, direct), host_id);
        results{tn + "-" + cb + "-library"} = describe(trigger(p, cb, via_library), host_id);
    }
}

foreach hash<auto> i in (results.pairIterator()) {
    printf("%s=%s\n", i.key, i.value);
}
