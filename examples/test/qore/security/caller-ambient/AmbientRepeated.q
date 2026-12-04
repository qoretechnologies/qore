#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of caller-ambient-repeated.qtest (qore#8154): the host's lent object is called from Programs of each kind of
# calling code in every execution mode, again and again, so that the call is made through each of the paths that the
# execution modes take as the method gets hot: the AST interpreter, the IR interpreter's inline method call, the fast
# dispatch of the JIT runtime and native code; prints one line per result: the key, "=", and the value (%y)

%modern
%no-child-restrictions
%requires AmbientProbe

const Source = "%modern
%requires AmbientProbe
string sub lent(AmbientProbe::Lent l) {
    return l.probe();
}
bool sub lent_restricted(AmbientProbe::Lent l) {
    return l.callerRestricted();
}
string sub lent_barrier(AmbientProbe::Lent l) {
    return l.barrierProbe();
}
";

# the kinds of calling code: their parse options and whether a sandbox governs them
const Kinds = {
    "unrestricted": {"po": 0, "sandboxed": False},
    "no_external_info": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": False},
    # lockdown, except that it may use the module that the host loaded
    "lockdown": {"po": PO_LOCKDOWN & ~PO_NO_MODULES, "sandboxed": False},
    "other_restriction": {"po": PO_NO_NETWORK | PO_NO_PROCESS_CONTROL, "sandboxed": False},
    "sandboxed": {"po": 0, "sandboxed": True},
    "sandboxed_no_external_info": {"po": PO_NO_EXTERNAL_INFO, "sandboxed": True},
};

const Rounds = 10;

# one lent object, which every Program of every round calls: its methods have cached code from the second call on
AmbientProbe::Lent lent_object();

hash<string, auto> sub run(string kind, hash<auto> k, Qore::ExecMode mode) {
    Program p(PO_NEW_STYLE | k.po);
    # runtime-created Programs do not take the execution mode of the process
    p.setExecMode(mode);
    if (k.sandboxed) {
        # a sandbox that allows everything: it governs the code without restricting it
        SandboxManager sm();
        sm.setNetworkDefaultPolicy(True);
        p.setSandboxManager(sm);
    }
    p.parse(Source, kind);
    hash<string, auto> h;
    h.lent = p.callFunction("lent", lent_object);
    h.lent_restricted = p.callFunction("lent_restricted", lent_object);
    h.lent_barrier = p.callFunction("lent_barrier", lent_object);
    return h;
}

foreach hash<auto> m in ({"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED}.pairIterator()) {
    for (int round = 0; round < Rounds; ++round) {
        foreach hash<auto> i in (Kinds.pairIterator()) {
            foreach hash<auto> r in (run(i.key, i.value, m.value).pairIterator()) {
                printf("%s_%d_%s_%s=%y\n", m.key, round, i.key, r.key, r.value);
            }
        }
    }
}
