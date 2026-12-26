# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The forms of a change of a lent object that lent-member-changes.qtest (code that a borrower's Program parses) and
# lent-member-changes-host.qtest (host code that a borrower calls, also compiled by qcc) make

#! what a borrower may not store: expressions
const Values = {
    "closure": "sub () { ++n_runs; }",
    "call reference": "\\planted()",
    "method reference": "\\om.meth()",
    "object": "new Mutex()",
    "closure in a list": "(1, (2, sub () { ++n_runs; }))",
    "object in a hash": "{\"q\": {\"r\": (new Mutex(),)}}",
};

#! the forms of a change that stores V in a public member of o
const StoreOps = (
    "o.a = V", "o{\"a\"} = V", "string k = \"a\"; o{k} = V", "o.o = V", "o.a.k = V", "o.a.k.n = V", "o.a.new = V",
    "o.a.l[0] = V", "o.a.l[7] = V", "o.h.x = V", "o.h{\"x\"} = V", "o.h.sub.y = V", "o.h.new.deep.er = V", "o.l[0] = V",
    "o.l[5] = V", "o.l += V", "o.h += {\"z\": V}", "o.a += {\"z\": V}", "o.a.k += {\"z\": V}", "push o.l, V",
    "unshift o.l, V", "push o.a.l, V", "splice o.l, 0, 1, V", "extract o.l, 0, 1, V", "splice o.l, 1, 0, (V, 1)",
    "o += {\"a\": V}", "o += {\"i\": 1, \"a\": {\"b\": V}}", "reference<auto> r = \\o.a; r = V",
    "reference<auto> r = \\o.h; r.x = V", "reference<auto> r = \\o.l; push r, V", "reference<auto> r = \\o.a.k; r = V",
    "auto x; list<auto> z = (1, V); (x, o.a) = z", "foreach auto e in (\\o.l) { e = V; }", "map o.l[$1] = V, (0, 1)",
    "code c = sub () { o.a = V; }; c()", "set_ref(\\o.a, V)", "set_ref(\\o.h.sub, V)",
    "for (int i = 0; i < 40; ++i) { o.a = V; }", "o.setPublic(V)", "o.a @= V", "o.h.x @= V",
);
