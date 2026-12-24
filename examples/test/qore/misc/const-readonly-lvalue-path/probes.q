# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

#! Probes for qore#9952: the defining write of a typed local const whose initializer needs runtime construction.
/** A typed local const is a read-only local; when its initializer needs runtime coercion (a softlist/list
    construction) the defining write is lowered to an lvalue-path assignment rooted at the read-only local, which the
    IR verifier wrongly rejected and the IR/JIT/AOT runtime refused as a read-only violation.  The runtime allows the
    defining (initial) write of a read-only local, so each probe must produce its coerced value in every mode. */
string sub probes() {
    string out = "";
    {
        # the issue's own case: softlist<string> const + a scalar
        const softlist<string> c1 = ("a", "b");
        out += sprintf("%y;", c1 + "c");
    }
    {
        # softlist coercion of a single scalar initializer into a one-element list
        const softlist<int> c2 = 1;
        out += sprintf("%y;", c2);
    }
    {
        # softlist coercion of a single string initializer
        const softlist<string> c3 = "solo";
        out += sprintf("%y;", c3 + "tail");
    }
    {
        # declared list element type: the initializer is coerced to list<string>
        const list<string> c4 = ("a", "b");
        out += sprintf("%y;", c4 + "c");
    }
    {
        # hash + hash in a typed const initializer
        const hash<auto> h = {"a": 1} + {"b": 2};
        out += sprintf("%y;", h);
    }
    {
        # binary + binary in a typed const initializer
        const binary b = <0102> + <0304>;
        out += sprintf("%y;", b);
    }
    {
        # string + string in a typed const initializer
        const string s = "x" + "y";
        out += sprintf("%y;", s);
    }
    return out;
}
