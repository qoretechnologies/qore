#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# the parameters of type hash<auto> and list<auto> (and their or-nothing types) take every hash or list as it is,
# which the fast path of parameters accepts now (qore#7936); a hash or list freed under a weak reference is no value
# for them (qore#7760), other values are refused as before; softlist<auto>, hash<auto!>, list<auto!> and unions with
# such members keep the full acceptance (conversions, the union's exact member); in every mode, through calls of one
# and of two parameters, a method and a closure; see ../param-auto-container-accept.qtest

%modern
%allow-weak-references
%no-child-restrictions

hashdecl HD {
    int a = 1;
}

class C {
    static string h(hash<auto> h) {
        return sprintf("%s %y", h.fullType(), h);
    }

    string l(list<auto> l) {
        return sprintf("%s %y", l.fullType(), l);
    }
}

string sub desc(auto v) {
    return exists v ? sprintf("%s %y", v.fullType(), v) : "no value";
}

string sub ph(hash<auto> h) {
    return desc(h);
}

string sub pnh(*hash<auto> h) {
    return desc(h);
}

string sub pl(list<auto> l) {
    return desc(l);
}

string sub pnl(*list<auto> l) {
    return desc(l);
}

string sub psl(softlist<auto> l) {
    return desc(l);
}

string sub pnsl(*softlist<auto> l) {
    return desc(l);
}

string sub pnnh(hash<auto!> h) {
    return desc(h);
}

string sub pnnl(list<auto!> l) {
    return desc(l);
}

# a union whose first member converts a plain hash, and a member of auto! values
string sub puh(union<hash<string, int>, hash<auto!>> h) {
    return desc(h);
}

string sub pul(union<list<int>, list<auto!>> l) {
    return desc(l);
}

# a parameter of the fast path with another one before it
string sub p2h(int i, hash<auto> h) {
    return sprintf("%d %s", i, desc(h));
}

string sub p2l(int i, list<auto> l) {
    return sprintf("%d %s", i, desc(l));
}

#! runs a call; prints its result or the error that it raised
sub call(string label, code c) {
    try {
        printf("%s: %s\n", label, c());
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", label, ex.err);
    }
}

sub test_values(string kind, auto h, auto l) {
    printf("== %s\n", kind);
    call("hash<auto>", string sub () { return ph(h); });
    call("*hash<auto>", string sub () { return pnh(h); });
    call("int, hash<auto>", string sub () { return p2h(1, h); });
    call("static method hash<auto>", string sub () { return C::h(h); });
    call("hash<auto!>", string sub () { return pnnh(h); });
    call("union<hash<string, int>, hash<auto!>>", string sub () { return puh(h); });
    code ch = string sub (hash<auto> x) { return desc(x); };
    call("closure hash<auto>", string sub () { return ch(h); });
    call("list<auto>", string sub () { return pl(l); });
    call("*list<auto>", string sub () { return pnl(l); });
    call("softlist<auto>", string sub () { return psl(l); });
    call("*softlist<auto>", string sub () { return pnsl(l); });
    call("int, list<auto>", string sub () { return p2l(1, l); });
    call("list<auto!>", string sub () { return pnnl(l); });
    call("union<list<int>, list<auto!>>", string sub () { return pul(l); });
    C c();
    call("method list<auto>", string sub () { return c.l(l); });
    code cl = string sub (list<auto> x) { return desc(x); };
    call("closure list<auto>", string sub () { return cl(l); });
}

sub test_containers(string kind) {
    hash<auto> wh;
    list<auto> wl;
    hash<string, int> hs = {"a": 1};
    list<int> ls = (1, 2);
    wh := hs;
    wl := ls;
    if (kind == "freed") {
        remove hs;
        remove ls;
    }
    test_values(kind + " typed", wh, wl);
}

test_values("plain", {"a": 1, "b": "x"}, (1, "two"));
test_values("typed", cast<hash<string, int>>({"a": 1}), cast<list<int>>((1, 2)));
test_values("hashdecl", <HD>{}, (<HD>{},));
test_values("empty", {}, ());
test_containers("live");
test_containers("freed");
test_values("no value", NOTHING, NOTHING);
test_values("scalar", 1, "x");
test_values("swapped", (1, 2), {"a": 1});
test_values("object", new C(), new C());
