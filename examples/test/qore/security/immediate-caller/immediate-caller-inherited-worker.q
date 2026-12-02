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

#! the code of each tenant: it runs the host's closures on a thread or in a task that it starts
const TenantCode = "%modern
auto sub t_call(code c) { return c(); }
auto sub t_thread(code c) { Queue q(); background q.push(c()); return q.get(); }
auto sub t_task(code c) { ThreadPool tp(1); Queue q(); tp.submit(sub () { q.push(c()); }); auto v = q.get(); tp.stop(); return v; }
auto sub t_svc(code svc, code c) { return svc(c); }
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

#! returns a tenant Program
Program sub tenant(int po, bool sandboxed, string mode) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | po, True);
    p.setExecMode(Modes{mode});
    if (sandboxed) {
        p.setSandboxManager(new SandboxManager());
    }
    p.parse(TenantCode, "tenant");
    return p;
}

string mode = ARGV[0] ?? "ast";
int host_id = SandboxManager::getCallerProgramId();

# the host's service: closures of the host Program that ask through library code and directly
code via_module = *hash<auto> sub () { return ImmAsk::ask(); };
code direct = *hash<auto> sub () { return SandboxManager::getImmediateCaller(); };

hash<string, string> results;
# controls: the host's own code, also on a thread that it starts itself
results."host-module" = describe(via_module(), host_id);
results."host-direct" = describe(direct(), host_id);
{
    Queue q();
    background q.push(via_module());
    results."host-thread-module" = describe(q.get(), host_id);
}

foreach list<auto> t in (("sandboxed", 0, True), ("restricted", PO_NO_NETWORK, False), ("unrestricted", 0, False)) {
    Program p = tenant(t[1], t[2], mode);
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
}

foreach hash<auto> i in (results.pairIterator()) {
    printf("%s=%s\n", i.key, i.value);
}
