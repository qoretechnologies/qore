#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the child of exception-host-path-scrub.qtest whose host stores errors on a Queue and a Future before any Program
# restricted from external information exists, and then gives them to restricted code (qore#9181); args: <sandbox root>
# <host file>; prints a line "<mode>\t<queue err>\t<queue desc>\t<promise err>\t<promise desc>\t<promise arg>" per
# execution mode

%modern
%no-child-restrictions

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

const Source = "%modern
hash<ExceptionInfo> sub catch_queue(Queue q) {
    try {
        q.get();
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
    throw \"NO-ERROR\";
}
hash<ExceptionInfo> sub catch_future(Future f) {
    try {
        f.get();
    } catch (hash<ExceptionInfo> ex) {
        return ex;
    }
    throw \"NO-ERROR\";
}
";

string root = ARGV[0];
string host_file = ARGV[1];

# the errors of the host, stored before any Program is restricted from external information
Queue q();
q.setError("EARLY-QUEUE-ERROR", "cannot open " + host_file);
Promise pr();
pr.setError("EARLY-PROMISE-ERROR", "cannot open " + host_file, host_file);
Future f = pr.getFuture();

SandboxManager sm();
sm.setFilesystemSandboxRoot(root);
foreach hash<auto> m in (Modes.pairIterator()) {
    Program p(PO_MODERN | PO_NO_CHILD_PO_RESTRICTIONS | PO_NO_EXTERNAL_INFO);
    p.setSandboxManager(sm);
    p.setExecMode(m.value);
    p.parse(Source, "early-borrower");
    hash<ExceptionInfo> qex = p.callFunction("catch_queue", q);
    hash<ExceptionInfo> fex = p.callFunction("catch_future", f);
    printf("%s\t%s\t%s\t%s\t%s\t%s\n", m.key, qex.err, qex.desc, fex.err, fex.desc, fex.arg);
}
