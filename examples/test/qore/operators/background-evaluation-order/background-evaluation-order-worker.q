#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by background-evaluation-order.qtest: each expression reads values that a find expression or a reference in it
# changes, and prints the values that the called code gets, in the new thread or, for a call, in the same one (qore#9669)

%modern
%no-child-restrictions

our Counter c(0);
our Mutex m();
our list<string> out;
thread_local int tl = 5;

string sub str(auto v) {
    if (v instanceof Value) {
        return str(v.v);
    }
    switch (v.typeCode()) {
        case NT_LIST: return "[" + (foldl $1 + ", " + $2, (map str($1), v)) + "]";
        case NT_HASH: return "{" + (foldl $1 + ", " + $2, (map $1.key + ": " + str($1.value), v.pairIterator())) + "}";
        case NT_NOTHING: return "null";
    }
    return v.toString();
}

#! prints the values; a reference is printed as its value
sub w(string name) {
    on_exit c.dec();
    list<auto> l = map $1, argv;
    AutoLock al(m);
    push out, name + ": " + str(l);
}

#! as w() for a reference in the second value
sub wr(string name, auto a, reference<auto> r, *auto b) {
    on_exit c.dec();
    AutoLock al(m);
    push out, name + ": " + str((a, "ref " + str(r), b));
}

class Value {
    public { auto v; }
    constructor(auto v) { self.v = v; }
    auto get(auto x) { return x; }
}

class Members {
    public {
        int mem = 1;
        hash<auto> h = {"a": 1};
        list<auto> l = (1, 2, 3);
    }

    reset() { mem = 1; h = {"a": 1}; l = (1, 2, 3); }
    auto chg(auto v) { mem = 2; h.a = 2; l = (9,); return v; }
    auto inc(auto v) { ++mem; return v; }
    auto get(auto v) { return v; }
    int idx() { mem = 3; return 1; }

    run() {
        reset();
        c.inc();
        background w("member, find", mem, (find %id in (chg({"id": (7, 8)})) where (%id == 7)));
        c.waitForZero();
        reset();
        c.inc();
        background w("find, member", (find %id in (chg({"id": (7, 8)})) where (%id == 7)), mem);
        c.waitForZero();
        reset();
        c.inc();
        background w("member, find, member", mem, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), mem);
        c.waitForZero();
        reset();
        c.inc();
        background w("member twice", mem, mem, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), mem, mem);
        c.waitForZero();
        reset();
        c.inc();
        background w("member hash", h, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), h);
        c.waitForZero();
        reset();
        c.inc();
        background w("member hash element", h.a, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), h.a);
        c.waitForZero();
        reset();
        c.inc();
        background w("member list element", l[0], (find %id in (chg({"id": (7, 8)})) where (%id == 7)), l[0]);
        c.waitForZero();
        reset();
        c.inc();
        background w("member in an operator", mem + 10, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), mem * 2);
        c.waitForZero();
        reset();
        c.inc();
        background w("member in a conditional", mem == 1 ? "a" : "b", (find %id in (chg({"id": (7, 8)})) where (%id == 7)), mem == 1 ? "a" : "b");
        c.waitForZero();
        reset();
        c.inc();
        background w("member in a hash", {"x": mem, "y": (find %id in (chg({"id": (7, 8)})) where (%id == 7)), "z": mem});
        c.waitForZero();
        reset();
        c.inc();
        background w("member in a list", (mem, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), mem));
        c.waitForZero();
        reset();
        c.inc();
        background w("member in a call", get(mem), (find %id in (chg({"id": (7, 8)})) where (%id == 7)), get(mem));
        c.waitForZero();
        reset();
        c.inc();
        background w("member in a new object", (new Value(mem)).v, (find %id in (chg({"id": (7, 8)})) where (%id == 7)), (new Value(mem)).v);
        c.waitForZero();
        reset();
        c.inc();
        background w("member in a map", (map $1 + mem, (10, 20)), (find %id in (chg({"id": (7, 8)})) where (%id == 7)), (map $1 + mem, (10, 20)));
        c.waitForZero();
        reset();
        c.inc();
        background wr("member, reference", mem, \l[idx()], mem);
        c.waitForZero();
        reset();
        c.inc();
        background wr("reference to a member", mem, \mem, mem);
        c.waitForZero();
        reset();
        c.inc();
        background w("two finds", mem, (find %id in (inc({"id": (7, 8)})) where (%id == 7)), mem, (find %id in (inc({"id": (7, 8)})) where (%id == 7)), mem);
        c.waitForZero();
        reset();
        c.inc();
        background w("find in a find", mem, (find %id in ({"id": ((find %id in (inc({"id": (7, 8)})) where (%id == 7)), mem + 6)}) where (%id == 7)), mem);
        c.waitForZero();
    }
}

sub locals() {
    int loc = 5;
    int k = 3;
    float fl = 1.5;
    *int none;
    int lost = 4;
    hash<auto> lh = {"a": 1};
    Value o(1);
    reference<int> ref = \loc;
    code cf = auto sub () { loc = 6; fl = 2.5; none = 3; delete lost; lh.a = 2; o = new Value(2); return {"id": (7, 8)}; };
    code reset = sub () { loc = 5; fl = 1.5; delete none; lost = 4; lh = {"a": 1}; o = new Value(1); };
    reset();
    c.inc();
    background w("local, find", loc, (find %id in (cf()) where (%id == 7)), loc);
    c.waitForZero();
    reset();
    c.inc();
    background w("find, local", (find %id in (cf()) where (%id == 7)), loc);
    c.waitForZero();
    reset();
    c.inc();
    background w("local in an operator", loc + 1, (find %id in (cf()) where (%id == 7)), loc + 1);
    c.waitForZero();
    reset();
    c.inc();
    background w("float local", fl + 0.5, (find %id in (cf()) where (%id == 7)), fl + 0.5);
    c.waitForZero();
    reset();
    c.inc();
    background w("local without a value", none, (find %id in (cf()) where (%id == 7)), none);
    c.waitForZero();
    reset();
    c.inc();
    background w("local loses its value", lost, (find %id in (cf()) where (%id == 7)), lost);
    c.waitForZero();
    reset();
    c.inc();
    background w("hash local", lh.a, (find %id in (cf()) where (%id == 7)), lh.a);
    c.waitForZero();
    reset();
    c.inc();
    background w("local of a method call", o.get(loc), (find %id in (cf()) where (%id == 7)), o.get(loc));
    c.waitForZero();
    reset();
    c.inc();
    background w("object local", o.v, (find %id in (cf()) where (%id == 7)), o.v);
    c.waitForZero();
    reset();
    c.inc();
    background w("local in a map", (map $1 + loc, (10, 20)), (find %id in (cf()) where (%id == 7)), (map $1 + loc, (10, 20)));
    c.waitForZero();
    reset();
    c.inc();
    background w("reference local", ref, (find %id in (cf()) where (%id == 7)), ref);
    c.waitForZero();
    reset();
    c.inc();
    background w("implicit argument", $1, (find %id in (cf()) where (%id == 7)), $1, $2);
    c.waitForZero();
    reset();
    c.inc();
    background w("two locals", loc, k, (find %id in (cf()) where (%id == 7)), k, loc);
    c.waitForZero();
}

int top = 5;
code tf = auto sub () { top = 6; tl = 6; return {"id": (7, 8)}; };

top = 5;
tl = 5;
c.inc();
background w("top-level, find", top, (find %id in (tf()) where (%id == 7)), top);
c.waitForZero();
top = 5;
tl = 5;
c.inc();
background w("find, top-level", (find %id in (tf()) where (%id == 7)), top);
c.waitForZero();
top = 5;
tl = 5;
c.inc();
background w("top-level in an operator", top + 1, (find %id in (tf()) where (%id == 7)), top + 1);
c.waitForZero();
top = 5;
tl = 5;
c.inc();
background w("thread-local", tl, (find %id in (tf()) where (%id == 7)), tl);
c.waitForZero();

# values of a top-level local variable that only the variable holds when they are read: the find expression, or the
# index of a reference, replaces them; each is also read by a call in the same thread
string ts;
list<auto> tlist;
hash<auto> th;
Value to;
list<int> rl = (1, 2, 3);
sub reset_top() {
    top = 5;
    tl = 5;
    ts = "a".toString() + top;
    tlist = (top, 1);
    th = {"a": top};
    to = new Value(top);
}
tf = auto sub () {
    ++top;
    ++tl;
    ts += "b";
    tlist = (top, 2);
    th = {"a": top};
    to = new Value(top);
    return {"id": (7, 8)};
};
int sub idx() {
    tf();
    return 1;
}

reset_top();
c.inc();
background w("top-level string", ts, (find %id in (tf()) where (%id == 7)), ts);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level string, reference", ts, \rl[idx()], ts);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level string", ts, (find %id in (tf()) where (%id == 7)), ts);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level string, reference", ts, \rl[idx()], ts);
c.waitForZero();
reset_top();
c.inc();
background w("top-level list", tlist, (find %id in (tf()) where (%id == 7)), tlist);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level list, reference", tlist, \rl[idx()], tlist);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level list", tlist, (find %id in (tf()) where (%id == 7)), tlist);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level list, reference", tlist, \rl[idx()], tlist);
c.waitForZero();
reset_top();
c.inc();
background w("top-level hash", th, (find %id in (tf()) where (%id == 7)), th);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level hash, reference", th, \rl[idx()], th);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level hash", th, (find %id in (tf()) where (%id == 7)), th);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level hash, reference", th, \rl[idx()], th);
c.waitForZero();
reset_top();
c.inc();
background w("top-level object", to, (find %id in (tf()) where (%id == 7)), to);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level object, reference", to, \rl[idx()], to);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level object", to, (find %id in (tf()) where (%id == 7)), to);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level object, reference", to, \rl[idx()], to);
c.waitForZero();
reset_top();
c.inc();
background w("top-level list element", tlist[1], (find %id in (tf()) where (%id == 7)), tlist[1]);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level list element, reference", tlist[1], \rl[idx()], tlist[1]);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level list element", tlist[1], (find %id in (tf()) where (%id == 7)), tlist[1]);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level list element, reference", tlist[1], \rl[idx()], tlist[1]);
c.waitForZero();
reset_top();
c.inc();
background w("top-level hash element", th.a, (find %id in (tf()) where (%id == 7)), th.a);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level hash element, reference", th.a, \rl[idx()], th.a);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level hash element", th.a, (find %id in (tf()) where (%id == 7)), th.a);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level hash element, reference", th.a, \rl[idx()], th.a);
c.waitForZero();
reset_top();
c.inc();
background w("top-level int", top, (find %id in (tf()) where (%id == 7)), top);
c.waitForZero();
reset_top();
c.inc();
background wr("top-level int, reference", top, \rl[idx()], top);
c.waitForZero();
reset_top();
c.inc();
w("call, top-level int", top, (find %id in (tf()) where (%id == 7)), top);
c.waitForZero();
reset_top();
c.inc();
wr("call, top-level int, reference", top, \rl[idx()], top);
c.waitForZero();
reset_top();
c.inc();
background w("top-level list in a list", (tlist, (find %id in (tf()) where (%id == 7)), tlist), tlist);
c.waitForZero();

# values that a named function called in the find expression or in the index of a reference changes in place
string ps;
list<auto> pl;
hash<auto> ph;
list<int> prl = (1, 2, 3);
sub reset_named() {
    ps = "a".toString() + 1;
    pl = (1, 2);
    ph = {"a": 1, "l": (1, 2), "s": "x"};
}
int sub chgp(int k) {
    ps += string(k);
    pl[0] += k;
    ph.a += k;
    ph.l += k;
    ph.s = "c" + k;
    return k;
}
int sub chgp_twice() {
    chgp(4);
    hash<auto> other = {"a": 1, "l": (1, 2), "s": "x"};
    chgp(1);
    return other.a;
}

reset_named();
c.inc();
background w("string changed by a function", ps, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ps);
c.waitForZero();
reset_named();
c.inc();
w("call, string changed by a function", ps, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ps);
c.waitForZero();
reset_named();
c.inc();
background wr("string changed by a function, reference", ps, \prl[chgp(1)], ps);
c.waitForZero();
reset_named();
c.inc();
wr("call, string changed by a function, reference", ps, \prl[chgp(1)], ps);
c.waitForZero();
reset_named();
c.inc();
background w("list changed by a function", pl, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), pl);
c.waitForZero();
reset_named();
c.inc();
w("call, list changed by a function", pl, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), pl);
c.waitForZero();
reset_named();
c.inc();
background wr("list changed by a function, reference", pl, \prl[chgp(1)], pl);
c.waitForZero();
reset_named();
c.inc();
wr("call, list changed by a function, reference", pl, \prl[chgp(1)], pl);
c.waitForZero();
reset_named();
c.inc();
background w("hash element changed by a function", ph.a, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a);
c.waitForZero();
reset_named();
c.inc();
w("call, hash element changed by a function", ph.a, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a);
c.waitForZero();
reset_named();
c.inc();
background wr("hash element changed by a function, reference", ph.a, \prl[chgp(1)], ph.a);
c.waitForZero();
reset_named();
c.inc();
wr("call, hash element changed by a function, reference", ph.a, \prl[chgp(1)], ph.a);
c.waitForZero();
reset_named();
c.inc();
background w("list in a hash changed by a function", ph.l, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.l);
c.waitForZero();
reset_named();
c.inc();
w("call, list in a hash changed by a function", ph.l, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.l);
c.waitForZero();
reset_named();
c.inc();
background wr("list in a hash changed by a function, reference", ph.l, \prl[chgp(1)], ph.l);
c.waitForZero();
reset_named();
c.inc();
wr("call, list in a hash changed by a function, reference", ph.l, \prl[chgp(1)], ph.l);
c.waitForZero();
reset_named();
c.inc();
background w("values changed by a function", ph.l, (pl, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a, pl[0], ps));
c.waitForZero();
reset_named();
c.inc();
w("call, values changed by a function", ph.l, (pl, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a, pl[0], ps));
c.waitForZero();
reset_named();
c.inc();
background w("values changed twice", ph.l, ((find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a, (find %id in ({"id": (chgp(1), 4)}) where (%id == 1)), ph.s));
c.waitForZero();
reset_named();
c.inc();
w("call, values changed twice", ph.l, ((find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a, (find %id in ({"id": (chgp(1), 4)}) where (%id == 1)), ph.s));
c.waitForZero();
reset_named();
c.inc();
background wr("values changed by a function and a reference", (ph.l, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a), \prl[chgp(1)], (ph.a, ph.s));
c.waitForZero();
reset_named();
c.inc();
wr("call, values changed by a function and a reference", (ph.l, (find %id in ({"id": (chgp(4), 1)}) where (%id == 4)), ph.a), \prl[chgp(1)], (ph.a, ph.s));
c.waitForZero();
reset_named();
c.inc();
background wr("values changed twice by a reference", ph.l, \prl[chgp_twice()], (ph.a, ph.s));
c.waitForZero();
reset_named();
c.inc();
wr("call, values changed twice by a reference", ph.l, \prl[chgp_twice()], (ph.a, ph.s));
c.waitForZero();

# the variable is read in the handler of an exception that the find expression raises after the change
sub handler() {
    int loc = 5;
    code cf = auto sub () {
        loc = 6;
        throw "TEST";
    };
    int before = loc;
    try {
        c.inc();
        w("not called", loc, (find %id in (cf()) where (%id == 7)));
    } catch () {
        c.dec();
        c.inc();
        w("exception, local", before, loc);
    }
}
handler();
reset_top();
code tx = auto sub () {
    tf();
    throw "TEST";
};
try {
    c.inc();
    w("not called", top, (find %id in (tx()) where (%id == 7)));
} catch () {
    w("exception, top-level", top, ts);
}

Members members();
members.run();
locals(30, 40);
map printf("%s\n", $1), out;
