#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the checks of lent-module-method-inline.qtest, run with the execution mode given with --exec-mode and as its
# argument: the host lends an object of a library module's class to restricted code, which calls its methods
# repeatedly: the first call lowers the module's method (qore#5719), the later ones can call it inline; prints one line
# per result: the key, "=", and the value (%y)

%modern
%no-child-restrictions
%requires LentInlineProbe

const Source = "%modern
%requires LentInlineProbe
#! calls the lent object's methods in a loop: the first iteration's calls lower them, the later ones find them lowered
list<hash<auto>> sub lent(LentInlineProbe::Lent l, int n) {
    list<hash<auto>> rv = ();
    for (int i = 0; i < n; ++i) {
        rv += {
            \"external_info\": l.externalInfoRestricted(),
            \"network\": l.networkRestricted(),
            \"process\": l.processRestricted(),
        };
    }
    return rv;
}
#! the restrictions of the calling code outside the lent object
hash<auto> sub direct() {
    return {
        \"external_info\": LentInlineProbe::restricted(DOM_EXTERNAL_INFO),
        \"network\": LentInlineProbe::restricted(DOM_NETWORK),
        \"process\": LentInlineProbe::restricted(DOM_PROCESS_CONTROL),
    };
}
";

#! the restrictions of the calling code
const Restrictions = PO_NO_EXTERNAL_INFO | PO_NO_NETWORK | PO_NO_PROCESS_CONTROL;

#! the kinds of calling code: whether a sandbox governs them
const Kinds = {
    "restricted": False,
    "sandboxed_restricted": True,
};

#! the number of Programs of each kind
const Programs = 2;
#! the number of calls of each method in one call of lent()
const Iterations = 3;
#! the number of calls of lent() from each Program
const Calls = 2;

# the execution mode of the process (the module's Program has it) and of the calling Programs
Qore::ExecMode mode = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED}{ARGV[0]};
# the Programs of each kind, so that the methods of the first one's object are lowered when the second one calls them
for (int pi = 1; pi <= Programs; ++pi) {
    foreach hash<auto> k in (Kinds.pairIterator()) {
        Program p(PO_NEW_STYLE | Restrictions);
        # runtime-created Programs do not take the execution mode of the process
        p.setExecMode(mode);
        if (k.value) {
            # a sandbox that allows everything: it governs the code without restricting it
            SandboxManager sm();
            sm.setNetworkDefaultPolicy(True);
            p.setSandboxManager(sm);
        }
        p.parse(Source, k.key);
        string prefix = sprintf("%s_%d", k.key, pi);
        foreach hash<auto> i in (p.callFunction("direct").pairIterator()) {
            printf("%s_direct_%s=%y\n", prefix, i.key, i.value);
        }
        LentInlineProbe::Lent l();
        for (int c = 1; c <= Calls; ++c) {
            int it = 0;
            foreach hash<auto> r in (p.callFunction("lent", l, Iterations)) {
                ++it;
                foreach hash<auto> i in (r.pairIterator()) {
                    printf("%s_lent_%d_%d_%s=%y\n", prefix, c, it, i.key, i.value);
                }
            }
        }
    }
}
