# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# run by weak-reference-object-operand.qtest in every execution mode and as a qcc executable (qore#9641)

# Each row makes one change of a list or hash twice: held by an object member with a strong reference, and designated by
# a weak reference in the same member.  The two must give the same result, the same exception and the same content, and
# must evaluate the keys, indices and calls of the statement the same number of times in the same order.  A change
# through a weak reference holds a lock with which no object is locked, so += of an object defers itself and is made
# again with a copy of the object's members, and an object that the container holds is changed after that lock was
# released.

%modern
%allow-weak-references

hashdecl HR { *reference<int> r; int x = 0; }
hashdecl HN { *hash<auto> n; }
hashdecl HS { *reference<softint> r; }
hashdecl HX { int x = 0; int m = 0; }

class M { public { int m = 7; string s = "x"; } }
class MR { public { *reference<int> r; int x = 3; } }
class MX { public { int x = 3; } }
class P { public { int m = 1; } private { int hidden = 2; } }
class W { public { auto c; auto n; int m = 5; } }

our int calls = 0;
our string order = "";
our int bad = 0;
our int rows = 0;
our object kept;

string sub key(string k) {
    ++calls;
    order += "k";
    return k;
}

int sub idx(int i) {
    ++calls;
    order += "i";
    return i;
}

object sub opnd(object o) {
    ++calls;
    order += "o";
    return o;
}

# returns the value with objects as their class names, to a limited depth
auto sub plain(auto v, int depth = 0) {
    if (depth > 5) {
        return "...";
    }
    switch (v.typeCode()) {
        case NT_HASH:
            return map {$1.key: plain($1.value, depth + 1)}, v.pairIterator();
        case NT_LIST:
            return map plain($1, depth + 1), v;
        case NT_OBJECT:
            return "<" + v.className() + ">";
        case NT_CALLREF:
        case NT_CLOSURE:
            return "<code>";
    }
    return v;
}

# makes the change with the container held strongly or designated by a weak reference
string sub run(bool weak, code mk, code op) {
    auto cont = mk();
    W w();
    if (weak) {
        w.c := cont;
    } else {
        w.c = cont;
    }
    calls = 0;
    order = "";
    string rv;
    try {
        rv = sprintf("res=%y", plain(op(w)));
    } catch (hash<ExceptionInfo> ex) {
        rv = sprintf("ex=%s: %s", ex.err, ex.desc);
    }
    auto now = weak ? cont : w.c;
    return rv + sprintf(" calls=%s cont=%y type=%s", order, plain(now), now.fullType());
}

sub check(string name, code mk, code op, *string order) {
    ++rows;
    string strong = run(False, mk, op);
    string weak = run(True, mk, op);
    if (strong != weak) {
        ++bad;
        printf("DIFF %s\n  strong %s\n  weak   %s\n", name, strong, weak);
    } else if (order && weak.find(sprintf(" calls=%s ", order)) < 0) {
        ++bad;
        printf("CALLS %s: expected %s: %s\n", name, order, weak);
    }
}

sub is(string name, auto got, auto exp) {
    ++rows;
    if (got !== exp) {
        ++bad;
        printf("BAD %s: %y, expected %y\n", name, got, exp);
    }
}

sub operands() {
    code h0 = hash<auto> sub () {
        return {"a": 1, "sub": {"a": 1, "d": {"z": 1, "zs": "t"}}, "l": ({"a": 1, "as": "t"}, 2), "o": new M()};
    };
    code l0 = list<auto> sub () { return ({"a": 1, "l": ({"q": 1, "qs": "t"},)}, 2, new M()); };
    check("hash += obj", h0, auto sub (W w) { return w.c += new M(); });
    check("hash.sub += obj", h0, auto sub (W w) { return w.c.sub += new M(); });
    check("hash.sub.d += obj", h0, auto sub (W w) { return w.c.sub.d += new M(); });
    check("hash.l[0] += obj", h0, auto sub (W w) { return w.c.l[0] += new M(); });
    check("hash.new += obj", h0, auto sub (W w) { auto r = (w.c.fresh += new M()); return r; });
    check("hash.l += obj", h0, auto sub (W w) { return w.c.l += new M(); });
    check("hash.a += obj", h0, auto sub (W w) { return w.c.a += new M(); });
    check("hash.o += obj", h0, auto sub (W w) { return w.c.o += new M(); });
    check("hash.o += hash", h0, auto sub (W w) { return w.c.o += {"m": 9}; });
    check("hash.o -= key", h0, auto sub (W w) { return w.c.o -= "s"; });
    check("hash.o -= keys", h0, auto sub (W w) { return w.c.o -= ("s", "m"); });
    check("remove hash.o.s", h0, auto sub (W w) { return remove w.c.o.s; });
    check("remove hash.o.(list)", h0, auto sub (W w) { return remove w.c.o.("s", "m"); });
    check("delete hash.o.s", h0, auto sub (W w) { delete w.c.o.s; });
    check("list[0] += obj", l0, auto sub (W w) { return w.c[0] += new M(); });
    check("list[0].l[0] += obj", l0, auto sub (W w) { return w.c[0].l[0] += new M(); });
    check("list += obj", l0, auto sub (W w) { return w.c += new M(); });
    check("list[2] += obj", l0, auto sub (W w) { return w.c[2] += new M(); });
    check("list[2] -= key", l0, auto sub (W w) { return w.c[2] -= "s"; });
    check("remove list[2].s", l0, auto sub (W w) { return remove w.c[2].s; });
    check("list[2].m = 3", l0, auto sub (W w) { return w.c[2].m = 3; });
    check("operand is the holder", h0, auto sub (W w) { auto r = (w.c.sub += w); return keys r; });
    check("operand is the holder, direct", h0,
        auto sub (W w) { auto r = (w.c += w); r = keys r; remove w.c.c; return r; });
    check("deleted operand", h0, auto sub (W w) { M o(); M p = o; delete o; return w.c.sub += p; });
    check("deleted operand, direct", h0, auto sub (W w) { M o(); M p = o; delete o; return w.c += p; });
    check("private member", h0, auto sub (W w) { return w.c.sub += new P(); });
    check("key call", h0, auto sub (W w) { return w.c{key("sub")} += new M(); }, "k");
    check("two key calls", h0, auto sub (W w) { return w.c{key("sub")}{key("d")} += opnd(new M()); }, "okk");
    check("index call", l0, auto sub (W w) { return w.c[idx(0)] += opnd(new M()); }, "oi");
    check("index and key call", l0, auto sub (W w) { return w.c[idx(0)]{key("l")}[idx(0)] += opnd(new M()); }, "oiki");
    check("key increment", h0, auto sub (W w) { int i = 0; auto r = (w.c.l[i++] += new M()); return (r, i); });
    check("member as key", h0, auto sub (W w) { w.n = "sub"; return w.c{w.n} += new M(); });
    check("new typed key",
        hash<string, hash<string, auto>> sub () { return cast<hash<string, hash<string, auto>>>({}); },
        auto sub (W w) { return w.c.k += new M(); });
    check("typed values refuse",
        hash<string, hash<string, int>> sub () { return cast<hash<string, hash<string, int>>>({"k": {"a": 1}}); },
        auto sub (W w) { return w.c.k += new M(); });
    check("typed values accept",
        hash<string, hash<string, int>> sub () { return cast<hash<string, hash<string, int>>>({"k": {"a": 1}}); },
        auto sub (W w) { return w.c.k += new MX(); });
    check("softint values", hash<string, softint> sub () { return cast<hash<string, softint>>({"a": 1}); },
        auto sub (W w) { return w.c += new MX(); });
    check("hashdecl", hash<auto> sub () { return {"sub": <HX>{}}; }, auto sub (W w) { return w.c.sub += new MX(); });
    check("hashdecl refuses key", hash<auto> sub () { return {"sub": <HX>{}}; },
        auto sub (W w) { return w.c.sub += new M(); });
    check("hashdecl with reference, no reference", hash<auto> sub () { return {"sub": <HR>{}}; },
        auto sub (W w) { return w.c.sub += new MR(); });
    check("hashdecl with reference, reference", hash<auto> sub () { return {"sub": <HR>{}}; },
        auto sub (W w) { softint i = 4; MR o(); o.r = \i; w.c.sub += o; return w.c.sub.x; });
    check("hash of references, new", hash<auto> sub () { return {}; },
        auto sub (W w) { auto i = 4; w.c.r = \i; w.c.r = 5; return i; });
    check("nothing operand", h0, auto sub (W w) { return w.c.sub += NOTHING; });
    check("push list", l0, auto sub (W w) { return push w.c, new M(); });
    check("splice object", l0, auto sub (W w) { return splice w.c, 0, 1, new M(); });
    check("extract object", l0, auto sub (W w) { return extract w.c, 0, 1, new M(); });
    check("assign object", h0, auto sub (W w) { return w.c.sub = new M(); });
    # weak references to objects inside the container
    check("hash.wo += hash", h0, auto sub (W w) { M m(); kept = m; w.c.wo := m; w.c.wo += {"m": 11}; return m.m; });
    check("hash.wo -= key", h0, auto sub (W w) { M m(); kept = m; w.c.wo := m; w.c.wo -= "s"; return m.s ?? "none"; });
    check("remove hash.wo.s", h0,
        auto sub (W w) { M m(); kept = m; w.c.wo := m; auto r = remove w.c.wo.s; return (r, m.s ?? "none"); });

    # the variable itself holds the weak reference
    hash<auto> h = {"a": 1, "zs": "t"};
    auto v := h;
    v += new M();
    is("local += object", h, {"a": 1, "zs": "t", "m": 7, "s": "x"});
}

# a path that crosses two containers held by weak references, the second one in a hash that the first one holds
sub two_weak() {
    hash<auto> inner = {"k": 1, "s": "s"};
    hash<auto!> n = {"a": 1};
    n.w := inner;
    hash<auto!> outer = {"n": n};
    W w();
    w.c := outer;
    w.c.n.w.k = 2;
    is("two weak: assign", inner, {"k": 2, "s": "s"});
    w.c.n.w.o = new M();
    is("two weak: assign an object", inner.o.m, 7);
    is("two weak: remove an object", (remove w.c.n.w.o).m, 7);
    w.c.n.w += {"k": 3};
    is("two weak: += hash", inner, {"k": 3, "s": "s"});
    w.c.n.w += new M();
    is("two weak: += object", inner, {"k": 3, "s": "x", "m": 7});
    is("two weak: remove", remove w.c.n.w.k, 3);
    is("two weak: removed", inner, {"s": "x", "m": 7});
    # the second weak reference designates a container that the path crossed already
    w.c.n.w := w.c.n;
    w.c.n.w.a = 4;
    is("two weak: the same container", outer.n.a, 4);
}

# changes of a deleted object through a weak reference that a weakly referenced hash holds
sub dead_object() {
    hash<auto!> h = {"a": 1};
    W w();
    w.c := h;
    M m();
    M other = m;
    w.c.wo := m;
    delete m;
    foreach code op in (
        sub () { w.c.wo += {"m": 1}; },
        sub () { w.c.wo -= "m"; },
        sub () { remove w.c.wo.m; },
        sub () { remove w.c.wo.("m", "s"); },
    ) {
        string err;
        try {
            op();
        } catch (hash<ExceptionInfo> ex) {
            err = ex.err;
        }
        is(sprintf("deleted object %d", $#), err, "OBJECT-ALREADY-DELETED");
    }
    is("deleted object: the hash", h.a, 1);

    # += of a deleted object to a member with no value stores nothing: the members are copied before the member gets a
    # hash
    hash<HN> hn();
    w.c := hn;
    string err;
    try {
        w.c.n += other;
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    is("deleted operand, new member", err, "OBJECT-ALREADY-DELETED");
    is("deleted operand, new member: the hashdecl", hn.n, NOTHING);
}

# stores of references through weak references: they release every lock and are made again after the bind (qore#7391)
sub references() {
    {
        hash<auto!> h = {"a": 1};
        W w();
        w.c := h;
        auto x = 1;
        w.c.k = \x;
        w.c.k = 5;
        is("k = ref", x, 5);
    }
    {
        hash<auto!> h = {"a": 1};
        W w();
        w.c := h;
        auto x = 1;
        w.c += {"k": \x};
        w.c.k = 6;
        is("+= hash of ref", x, 6);
    }
    {
        hash<auto!> h = {"s": cast<hash<auto!>>({"a": 1})};
        W w();
        w.c := h;
        auto x = 1;
        w.c.s += {"k": \x};
        w.c.s.k = 6;
        is("sub += hash of ref", x, 6);
    }
    {
        list<auto!> l = (1,);
        W w();
        w.c := l;
        auto x = 1;
        push w.c, \x;
        w.c[1] = 7;
        is("push ref", x, 7);
    }
    {
        list<auto!> l = (1,);
        W w();
        w.c := l;
        auto x = 1;
        unshift w.c, \x;
        w.c[0] = 7;
        is("unshift ref", x, 7);
    }
    {
        list<auto!> l = (1, 2);
        W w();
        w.c := l;
        auto x = 1;
        splice w.c, 0, 1, \x;
        w.c[0] = 8;
        is("splice ref", x, 8);
    }
    {
        list<auto!> l = (1, 2);
        W w();
        w.c := l;
        auto x = 1;
        extract w.c, 0, 1, \x;
        w.c[0] = 9;
        is("extract ref", x, 9);
    }
    {
        list<auto!> l = (1, 2);
        W w();
        w.c := l;
        auto x = 1;
        w.c += (\x,);
        w.c[2] = 4;
        is("list += refs", x, 4);
    }
    {
        hash<auto!> h = {"a": 1};
        auto v := h;
        auto x = 1;
        v += {"k": \x};
        v.k = 3;
        is("local += ref", x, 3);
    }
}

# the container that a row of typed_references() changes, and the variable that the stored references designate
our auto tc;
our auto tg;

class R { public { auto r; } }

# makes the change, which must bind the reference to a softint, and then assigns the variable through the reference
sub typed_row(string name, code mk, code op, code wr) {
    tc = mk();
    tg = "1";
    op();
    is(name + ": bound", tg, 1);
    wr();
    is(name, tg, 5);
}

object sub ref_object() {
    R r();
    r.r = \tg;
    return r;
}

sub store_through(reference<hash<string, reference<softint>>> r) {
    string k = "r";
    r{k} = \tg;
}

# stores references in containers whose element types bind them: with the lock of the changes through weak references
# held, no lock of a variable or object is taken, so that the bind is made after the lock was released; an object member
# holds the weak reference (with the lock of the object) or a local variable (with no lock)
sub typed_references() {
    code h = auto sub () { return cast<hash<string, reference<softint>>>({}); };
    code l = auto sub () { return cast<list<reference<softint>>>(()); };
    code hh = auto sub () { return cast<hash<string, hash<string, reference<softint>>>>({"i": {}}); };
    code hn = auto sub () { return cast<hash<string, hash<string, reference<softint>>>>({}); };
    code hd = auto sub () { return <HS>{}; };
    code wh = sub () { tc.r = 5; };
    code wl = sub () { tc[0] = 5; };
    code wi = sub () { tc.i.r = 5; };

    typed_row("member: key", h, sub () { W w(); w.c := tc; w.c.r = \tg; }, wh);
    typed_row("member: += hash", h, sub () { W w(); w.c := tc; w.c += {"r": \tg}; }, wh);
    typed_row("member: += object", h, sub () { W w(); w.c := tc; w.c += ref_object(); }, wh);
    typed_row("member: hashdecl += object", hd, sub () { W w(); w.c := tc; w.c += ref_object(); }, wh);
    typed_row("member: list += list", l, sub () { W w(); w.c := tc; w.c += (\tg,); }, wl);
    typed_row("member: list += reference", l, sub () { W w(); w.c := tc; w.c += \tg; }, wl);
    typed_row("member: push", l, sub () { W w(); w.c := tc; push w.c, \tg; }, wl);
    typed_row("member: unshift", l, sub () { W w(); w.c := tc; unshift w.c, \tg; }, wl);
    typed_row("member: splice", l, sub () { W w(); w.c := tc; splice w.c, 0, 0, (\tg,); }, wl);
    typed_row("member: extract", l, sub () { W w(); w.c := tc; extract w.c, 0, 0, (\tg,); }, wl);
    typed_row("member: nested += hash", hh, sub () { W w(); w.c := tc; w.c.i += {"r": \tg}; }, wi);
    typed_row("member: nested += object", hh, sub () { W w(); w.c := tc; w.c.i += ref_object(); }, wi);
    typed_row("member: new nested += object", hn, sub () { W w(); w.c := tc; w.c.i += ref_object(); }, wi);

    typed_row("local: key", h, sub () { auto v := tc; v.r = \tg; }, wh);
    typed_row("local: += hash", h, sub () { auto v := tc; v += {"r": \tg}; }, wh);
    typed_row("local: += object", h, sub () { auto v := tc; v += ref_object(); }, wh);
    typed_row("local: hashdecl += object", hd, sub () { auto v := tc; v += ref_object(); }, wh);
    typed_row("local: list += list", l, sub () { auto v := tc; v += (\tg,); }, wl);
    typed_row("local: list += reference", l, sub () { auto v := tc; v += \tg; }, wl);
    typed_row("local: push", l, sub () { auto v := tc; push v, \tg; }, wl);
    typed_row("local: unshift", l, sub () { auto v := tc; unshift v, \tg; }, wl);
    typed_row("local: splice", l, sub () { auto v := tc; splice v, 0, 0, (\tg,); }, wl);
    typed_row("local: extract", l, sub () { auto v := tc; extract v, 0, 0, (\tg,); }, wl);
    typed_row("local: nested += hash", hh, sub () { auto v := tc; v.i += {"r": \tg}; }, wi);
    typed_row("local: nested += object", hh, sub () { auto v := tc; v.i += ref_object(); }, wi);
    typed_row("local: new nested += object", hn, sub () { auto v := tc; v.i += ref_object(); }, wi);
    typed_row("local: nested = hash", hn,
        sub () { auto v := tc; hash<string, auto> x = {"r": \tg}; v.i = x; }, wi);

    # declared types, with which the other execution modes store an element in the container directly
    typed_row("typed local: key", h, sub () { hash<string, reference<softint>> v := tc; v.r = \tg; }, wh);
    typed_row("typed local: computed key", h,
        sub () { hash<string, reference<softint>> v := tc; string k = "r"; v{k} = \tg; }, wh);
    typed_row("typed local: index", l, sub () { list<reference<softint>> v := tc; v[0] = \tg; }, wl);
    typed_row("typed local: computed index", l,
        sub () { list<reference<softint>> v := tc; int i = 0; v[i] = \tg; }, wl);
    typed_row("typed local: hashdecl", hd, sub () { hash<HS> v := tc; v.r = \tg; }, wh);
    typed_row("typed local: hashdecl, computed key", hd,
        sub () { hash<HS> v := tc; string k = "r"; v{k} = \tg; }, wh);
    typed_row("typed local: nested key", hh,
        sub () { hash<string, hash<string, reference<softint>>> v := tc; string k = "r"; v.i{k} = \tg; }, wi);
    typed_row("typed local: closure", h,
        sub () { hash<string, reference<softint>> v := tc; code c = sub () { v.r = \tg; }; c(); }, wh);
    typed_row("typed local: reference", h,
        sub () {
            hash<string, reference<softint>> v := tc;
            store_through(\v);
        }, wh);
}

%ifdef QoreDebug
# += of an object to a container that a weak reference designates starts a scan for recursive references
sub scans() {
    auto count = int sub (code c) {
        int before = dbg_get_lvalue_scan_count();
        c();
        return dbg_get_lvalue_scan_count() - before;
    };
    M m();
    hash<auto!> h = {"a": 1};
    list<auto!> l = (1,);
    W wh();
    wh.c := h;
    W wl();
    wl.c := l;
    is("scan: hash += object value", count(sub () { wh.c += {"o": m}; }), 1);
    is("scan: list += object", count(sub () { wl.c += m; }), 1);
    is("scan: hash += int value", count(sub () { wh.c += {"i": 1}; }), 0);
}

scans();
%endif

operands();
two_weak();
dead_object();
references();
typed_references();
printf("rows: %d, bad: %d\n", rows, bad);
