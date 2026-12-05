#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# A worker of host-attestation.qtest for the other ways in which code reaches a host service (qore#8257): an
# asynchronous I/O operation's completion, code of a tenant that runs in another Program (qore#7202), module
# initialization, a call site that could not be recorded, the destructor of an object in a cycle, a debugger's
# callbacks, a library module that creates a Program from a tenant's code, and a child process; prints sorted
# "<case>=<result>" lines.  The arguments are the execution mode of the tenant Programs (default: ast) and
# "no-debugger" to leave out the debugger's case

%modern
%no-child-restrictions
%allow-debugger

%requires AttLib
%requires FsUtil

#! the code of each tenant
const TenantCode = "%modern
auto sub t_call(code c) { return c(); }
code sub t_closure(code c) { return auto sub () { return c(); }; }
sub t_timer(Queue q) { AsyncIoController::addTimer(now_us(), sub () { q.push(True); }); }
sub t_poll(Socket s, code cb, string owner) {
    PollPipeline read(s);
    read.addRecvExact(1);
    DelegatingPollOperation op(read, cb);
    AsyncIoController::submit(<SocketPollOperationInfo>{\"sock\": s, \"spop\": op, \"owner\": owner, \"to\": 30s});
}
sub t_export(Program target) { target.importClass(\"TenantClass\"); }
class TenantClass {
    auto viaHost(code c) { return c(); }
    auto direct(object a) { return a.checkReason(); }
    code closure(code c) { return auto sub () { return c(); }; }
}
our *object g_obj;
sub t_keep(object o) { g_obj = o; }
sub t_drop() { remove g_obj; }
auto sub t_debugged() { return 1; }
";

#! the attestation of the host
our HostAttestation A;

#! the host service: the reason of the attestation for its caller, "OK" if attested
string sub svc() {
    return A.checkReason();
}

#! a service of the host: returns a host closure for the completion of an asynchronous I/O operation
code sub svc_poll_callback(Queue q) {
    return sub (hash<SocketPollResultInfo> r) { q.push(r.ex ? r.ex.err : run(\svc())); };
}

#! a host class in a cycle whose destructor asks the service
class HostCycle {
    public {
        *HostCycle other;
        Queue q;
    }

    constructor(Queue q) {
        self.q = q;
    }

    destructor() {
        q.push(run(\svc()));
    }
}

#! a debugger of the host whose callback asks the service
class HostDebugger inherits DebugProgram {
    public {
        *string seen;
    }

    onAttach(ProgramControl pgm, reference rs, reference rts) {
        rs = DebugStep;
    }

    onDetach(ProgramControl pgm, reference rs, reference rts) {
    }

    onStep(ProgramControl pgm, int blk, *int sid, *int bid, reference flow, reference rs, reference rts) {
        record();
        rs = DebugStep;
    }

    onFunctionEnter(ProgramControl pgm, int sid, reference rs, reference rts) {
        record();
        rs = DebugStep;
    }

    private record() {
        if (!seen) {
            seen = run(\svc());
        }
    }

    onFunctionExit(ProgramControl pgm, int sid, reference rv, reference rs, reference rts) {
    }

    onException(ProgramControl pgm, int sid, hash<auto> ex, reference dismiss, reference rs, reference rts) {
    }

    onExit(ProgramControl pgm, int sid, reference rv, reference rs, reference rts) {
    }
}

#! the execution modes of the tenant Programs
const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

string mode = ARGV[0] ?? "ast";

#! returns a tenant Program
Program sub tenant(int po, *SandboxManager sm) {
    Program p(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS | po, True);
    p.setExecMode(Modes{mode});
    if (sm) {
        p.setSandboxManager(sm);
    }
    p.importFunction("svc");
    p.importClass("HostCycle");
    p.parse(TenantCode, "tenant");
    return p;
}

#! returns a connected pair of sockets whose client has one byte to read
hash<auto> sub socket_pair() {
    Socket listener();
    listener.bindINET("127.0.0.1", 0, True, AF_INET);
    listener.listen();
    Socket client();
    client.connect("127.0.0.1:" + listener.getSocketInfo().port, 30s);
    Socket peer = listener.accept(30s);
    listener.close();
    peer.send("x");
    return {"client": client, "peer": peer};
}

#! runs the code and returns its result, or the error that it raised
auto sub run(code c) {
    try {
        return c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

hash<string, auto> results;

# a restricted tenant (its options deny file system access, so it may do network I/O)
Program r = tenant(PO_NO_FILESYSTEM);
# a sandboxed tenant
Program s = tenant(0, new SandboxManager());

# the tenant is the first to start the asynchronous I/O controller (with a timer of its own): the host's timer that
# follows, once the attestation exists, runs with the host's origin
{
    Queue q();
    r.callFunction("t_timer", q);
    q.get();
}

A = SandboxManager::createHostAttestation();

results."asyncio-host-timer-after-tenant" = run(auto sub () {
    Queue q();
    AsyncIoController::addTimer(now_us(), sub () { q.push(run(\svc())); });
    return q.get();
});

string owner = sprintf("host-attestation-paths-%d", getpid());
on_exit AsyncIoController::cancelByOwner(owner);

# an asynchronous I/O operation: the host's own, and the tenant's with a host closure as its completion
results."asyncio-io-host" = run(auto sub () {
    hash<auto> sp = socket_pair();
    on_exit { sp.client.close(); sp.peer.close(); }
    Queue q();
    PollPipeline read(sp.client);
    read.addRecvExact(1);
    DelegatingPollOperation op(read, svc_poll_callback(q));
    AsyncIoController::submit(<SocketPollOperationInfo>{"sock": sp.client, "spop": op, "owner": owner, "to": 30s});
    return q.get();
});
results."asyncio-io-tenant" = run(auto sub () {
    hash<auto> sp = socket_pair();
    on_exit { sp.client.close(); sp.peer.close(); }
    Queue q();
    r.callFunction("t_poll", sp.client, svc_poll_callback(q), owner);
    return q.get();
});

# code of a tenant that runs in another Program (qore#7202): a Program of the host imports the tenant's class, and the
# host calls the methods of an object that it creates there
foreach hash<auto> i in ({"restricted": r, "sandboxed": s}.pairIterator()) {
    Program hp(PO_NEW_STYLE, True);
    hp.setExecMode(Modes{mode});
    i.value.callFunction("t_export", hp);
    hp.parse("%modern\nobject sub make() { return new TenantClass(); }", "host-program");
    object o = hp.callFunction("make");
    results{i.key + "-foreign-code-host-call"} = run(auto sub () { return o.viaHost(\svc()); });
    results{i.key + "-foreign-code-direct"} = run(auto sub () { return o.direct(A); });
    code c = o.closure(\svc());
    results{i.key + "-foreign-code-closure-replay"} = run(c);
}

# module initialization: library code that fires the host's listener while a module is initialized
{
    AttLib::add_listener(sub () { results."module-init-listener" = svc(); });
    on_exit AttLib::clear_listeners();
    TmpDir tmp("host-attestation-paths-");
    string dir = tmp.path;
    File f();
    f.open2(dir + DirSep + "AttInit.qm", O_CREAT | O_WRONLY | O_TRUNC);
    f.write("%modern\n%requires AttLib\nmodule AttInit { version = \"1.0\"; desc = \"init\"; author = \"Qore Technologies, s.r.o.\"; url = \"https://qore.org\"; license = \"MIT\"; init = sub () { AttLib::fire(); }; }\n");
    f.close();
    load_module(dir + DirSep + "AttInit.qm");
}

# a library module that creates a Program from code that a tenant supplies, and runs it with the host's reference
results."module-program-from-tenant-code" = run(auto sub () {
    return AttLib::run_program("%modern\nauto sub run(code c) { return c(); }", \svc());
});

# the destructor of a host object in a cycle, collected when the tenant releases the last reference from outside the
# cycle, and when the host does
if (HAVE_DETERMINISTIC_GC) {
    foreach hash<auto> i in ({"restricted": r, "sandboxed": s}.pairIterator()) {
        Queue q();
        {
            HostCycle h(q);
            h.other = new HostCycle(q);
            h.other.other = h;
            i.value.callFunction("t_keep", h);
        }
        i.value.callFunction("t_drop");
        results{i.key + "-cycle-destructor"} = q.get() + "," + q.get();
    }
    Queue q();
    {
        HostCycle h(q);
        h.other = new HostCycle(q);
        h.other.other = h;
    }
    results."host-cycle-destructor" = q.get() + "," + q.get();
} else {
    results."restricted-cycle-destructor" = "UNTRUSTED-FRAME,UNTRUSTED-FRAME";
    results."sandboxed-cycle-destructor" = "UNTRUSTED-FRAME,UNTRUSTED-FRAME";
    results."host-cycle-destructor" = "OK,OK";
}

# a debugger of the host whose callback runs on the tenant's call (not in a run that must stay on the IR tier, as a
# debugged Program runs on the AST interpreter)
if (ARGV[1] != "no-debugger") {
    Program d = tenant(PO_NO_FILESYSTEM | PO_ALLOW_DEBUGGER);
    HostDebugger dbg();
    dbg.addProgram(d.getProgram());
    d.callFunction("t_debugged");
    dbg.removeProgram(d.getProgram());
    results."debugger-callback" = dbg.seen ?? "none";
}

%ifdef QoreDebug
# a call of a sandboxed tenant's closure whose call site could not be recorded
{
    code c = s.callFunction("t_closure", \svc());
    call_function("dbg_fail_next_call_site_records", 100);
    on_exit call_function("dbg_fail_next_call_site_records", 0);
    results."call-site-lost" = run(c);
}
# the host's code in a module initialization barrier, and in one that could not be recorded
results."module-init-barrier" = call_function("dbg_module_init_barrier_call", \svc()).result;
{
    call_function("dbg_fail_next_module_init_barrier_records", 1);
    on_exit call_function("dbg_fail_next_module_init_barrier_records", 0);
    results."module-init-barrier-unrecorded" = call_function("dbg_module_init_barrier_call", \svc()).result;
}
%else
results."call-site-lost" = "BROKEN-NESTING";
results."module-init-barrier" = "BARRIER";
results."module-init-barrier-unrecorded" = "BARRIER";
%endif

# a child process: the host's main thread in the child
if (Option::HAVE_FORK) {
    hash<PipeInfo> p = File::getPipe();
    int pid = fork();
    if (!pid) {
        p.write.write(svc());
        p.write.close();
        exit(0);
    }
    p.write.close();
    # the child closes its end of the pipe when it exits: read to the end
    results."fork-child" = p.read.read(-1) ?? "none";
} else {
    results."fork-child" = "OK";
}

# sorted, as the lines are compared
foreach string line in (sort(map sprintf("%s=%s", $1.key, $1.value), results.pairIterator())) {
    printf("%s\n", line);
}
