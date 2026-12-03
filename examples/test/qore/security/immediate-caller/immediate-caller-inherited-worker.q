#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The worker of immediate-caller-inherited.qtest: the immediate caller (SandboxManager::getImmediateCaller()) asked by
# the code of a host Program, directly and through library code, where it runs for restricted code that started its
# thread or submitted its task (qore#8256); prints "<case>=<result>".  The argument is the execution mode of the tenant
# Programs that it creates (default: ast)

%modern
%no-child-restrictions

%requires ImmAsk
%requires ImmOther
%requires HttpClientIo

#! the code of each tenant: it runs the host's closures on a thread or in a task that it starts
const TenantCode = "%modern
auto sub t_call(code c) { return c(); }
auto sub t_thread(code c) { Queue q(); background q.push(c()); return q.get(); }
auto sub t_task(code c) {
    ThreadPool tp(1); Queue q(); tp.submit(sub () { q.push(c()); }); auto v = q.get(); tp.stop(); return v;
}
auto sub t_svc(code svc, code c) { return svc(c); }
";

#! the code of a tenant that may use the network: runs the host's closure in a callback of the asynchronous I/O
#! controller that it schedules
const TimerCode = "
auto sub t_timer(code c) { Queue q(); AsyncIoController::addTimerDelay(1ms, sub () { q.push(c()); }); return q.get(); }
";

#! a service of the host: runs the code on a thread that it starts for its caller
auto sub svc_thread(code c) {
    Queue q();
    background q.push(c());
    return q.get();
}

#! a service of the host: runs the code in a task that it submits for its caller
auto sub svc_task(code c) {
    ThreadPool tp(1);
    Queue q();
    tp.submit(sub () { q.push(c()); });
    auto v = q.get();
    tp.stop();
    return v;
}

#! the execution modes of the tenant Programs
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! a summary of an immediate caller: who it is and whether it is restricted, or "unknown"
string sub describe(*hash<auto> c, int host_id) {
    if (!c) {
        return "unknown";
    }
    string who = c.program_id == host_id ? "host" : "other";
    return sprintf("%s restricted=%y trusted_frame=%s", who, c.restricted, exists c.trusted_frame ? "yes" : "no");
}

#! the run of trusted code below an immediate caller: the number of frames below it in the run, or "none"
string sub run(*hash<auto> c) {
    if (!c) {
        return "unknown";
    }
    return exists c.trusted_frame ? sprintf("%d", c.frame - c.trusted_frame) : "none";
}

#! returns a tenant Program; \a trusting gives it a sandbox that trusts its code with uncontrolled APIs
Program sub tenant(int po, bool sandboxed, string mode, bool trusting = False) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | po, True);
    p.setExecMode(Modes{mode});
    if (sandboxed) {
        SandboxManager sm();
        if (trusting) {
            sm.setUncontrolledApiPolicy(True);
        }
        p.setSandboxManager(sm);
    }
    p.parse(TenantCode + (po & PO_NO_NETWORK ? "" : TimerCode), "tenant");
    return p;
}

string mode = ARGV[0] ?? "ast";
int host_id = SandboxManager::getCallerProgramId();

# the host's service: closures of the host Program that ask through library code and directly
code via_module = *hash<auto> sub () { return ImmAsk::ask(); };
code direct = *hash<auto> sub () { return SandboxManager::getImmediateCaller(); };
# library code that asks library code: the immediate caller is the other library's code
code via_library = *hash<auto> sub () { return ImmOther::ask_via(); };
# a grant of HttpClientCreatorProof by library code, taken by library code in its window, as a connection object's
# get() grants the proof to the client that it creates: a handover between library code (qore#7302)
string url = "http://127.0.0.1:1/";
HttpClientIo::HttpClientCreatorProof proof = ImmOther::proof(url);
ImmOther::Thing thing();
code window = bool sub () { return ImmOther::window(proof, thing, url); };

hash<string, string> results;
# controls: the host's own code, also on a thread that it starts itself
results."host-module" = describe(via_module(), host_id);
results."host-direct" = describe(direct(), host_id);
{
    Queue q();
    background q.push(via_module());
    results."host-thread-module" = describe(q.get(), host_id);
}

results."host-window" = sprintf("%y", window());

# name, parse options, sandboxed, sandbox trusts its code with uncontrolled APIs
foreach list<auto> t in (("sandboxed", 0, True, False), ("trusting", 0, True, True),
        ("restricted", PO_NO_NETWORK, False, False), ("unrestricted", 0, False, False)) {
    Program p = tenant(t[1], t[2], mode, t[3]);
    string tn = t[0];
    # the tenant calls the host's closure: the closure's code (the host's) is the immediate caller of the library code
    results{tn + "-call-module"} = describe(p.callFunction("t_call", via_module), host_id);
    results{tn + "-call-direct"} = describe(p.callFunction("t_call", direct), host_id);
    # the tenant runs the host's closure on a thread that it starts
    results{tn + "-thread-module"} = describe(p.callFunction("t_thread", via_module), host_id);
    results{tn + "-thread-direct"} = describe(p.callFunction("t_thread", direct), host_id);
    # the tenant runs the host's closure in a task that it submits
    results{tn + "-task-module"} = describe(p.callFunction("t_task", via_module), host_id);
    results{tn + "-task-direct"} = describe(p.callFunction("t_task", direct), host_id);
    # the tenant calls a service of the host that runs the host's closure on a thread or in a task that it starts
    results{tn + "-svc-thread-module"} = describe(p.callFunction("t_svc", \svc_thread(), via_module), host_id);
    results{tn + "-svc-thread-direct"} = describe(p.callFunction("t_svc", \svc_thread(), direct), host_id);
    results{tn + "-svc-task-module"} = describe(p.callFunction("t_svc", \svc_task(), via_module), host_id);
    results{tn + "-svc-task-direct"} = describe(p.callFunction("t_svc", \svc_task(), direct), host_id);
    # library code whose immediate caller is library code: the same on the tenant's threads and tasks as in its calls
    results{tn + "-call-library"} = describe(p.callFunction("t_call", via_library), host_id);
    results{tn + "-thread-library"} = describe(p.callFunction("t_thread", via_library), host_id);
    results{tn + "-task-library"} = describe(p.callFunction("t_task", via_library), host_id);
    # the handover of a proof between library code works on the tenant's threads and tasks as in its calls
    results{tn + "-call-window"} = sprintf("%y", p.callFunction("t_call", window));
    results{tn + "-thread-window"} = sprintf("%y", p.callFunction("t_thread", window));
    results{tn + "-task-window"} = sprintf("%y", p.callFunction("t_task", window));
    # and in a callback of the asynchronous I/O controller that the tenant scheduled (a tenant restricted from the
    # network cannot schedule one)
    if (!(t[1] & PO_NO_NETWORK)) {
        results{tn + "-timer-window"} = sprintf("%y", p.callFunction("t_timer", window));
        results{tn + "-timer-module"} = describe(p.callFunction("t_timer", via_module), host_id);
    }
    # the run of trusted code below library code whose immediate caller is library code: in the tenant's call, it
    # takes in the host's closure, which is not restricted there; on the tenant's threads and tasks, where the host's
    # closure is restricted, it ends at the library code (qore#8256)
    results{tn + "-call-library-run"} = run(p.callFunction("t_call", via_library));
    results{tn + "-thread-library-run"} = run(p.callFunction("t_thread", via_library));
    results{tn + "-task-library-run"} = run(p.callFunction("t_task", via_library));
    if (!(t[1] & PO_NO_NETWORK)) {
        results{tn + "-timer-library-run"} = run(p.callFunction("t_timer", via_library));
    }
}

foreach hash<auto> i in (results.pairIterator()) {
    printf("%s=%s\n", i.key, i.value);
}
