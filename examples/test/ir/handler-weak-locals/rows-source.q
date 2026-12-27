#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# weak (:=) and opaque (@=) assignments whose source goes away, is a member or is given back, with block exit handlers
# (qore#9848); handler-weak-locals.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of rounds

%modern
%allow-weak-references
%allow-opaque-references
%disable-all-warnings

hashdecl HD { int i = 3; hash<auto> h; }
class O {
    public { string n; hash<auto> h; auto m; list<auto> l; }
    constructor(string n1) { n = n1; }
    destructor() { printf("  ~%s\n", n); }
    string nm() { return "name " + n; }
}
class T {
    public { string n; }
    constructor(string n1) { n = n1; }
    destructor() { printf("  ~T%s\n", n); throw "DES", n; }
}
sub thr(int x) { if (x) { throw "ERR", "x"; } }
hash<auto> sub mk(int i) { return {"a": i, "t": "text " + i, "h": {"z": "nested " + i}, "l": (1, "element " + i, {"q": 1})}; }
list<auto> sub mkl(int i) { return (i, "text " + i, {"z": "nested " + i}); }
hash<HD> sub mkd() { return new hash<HD>({"h": {"z": "text"}}); }
# the handlers and the function make other values between the changes
our list<auto> kept;
sub others() { kept = (); for (int j = 0; j < 12; ++j) { push kept, mk(j); push kept, "other " + j; } }


# the source is declared in a block that ends
sub b1(int x) { hash<auto> w; { hash<auto> o = mk(1); on_exit { w := o; o.k = 1; } on_error { o.e = 1; } if (x) o.f = 1; } others(); printf("b1 %y\n", w); w.n = 1; printf("b1 %y\n", w); }
sub b2(int x) { hash<auto> w; try { hash<auto> o = mk(1); on_exit { others(); printf("b2 %y\n", w); w.z = 1; } on_error { w := o; o.e = 1; } thr(x); } catch () { } others(); printf("b2 %y\n", w); w.n = 1; printf("b2 %y\n", w); }
sub b5(int x) { hash<auto> w; on_exit { others(); printf("b5 %y\n", w); w.q = 1; printf("b5 %y\n", w); } { hash<auto> o = mk(1); on_exit { on_exit { w := o; } o.k = 1; } on_error { w := o; } thr(x); } others(); }

# a member of a hash, a list or an object as the source, which goes away
sub m1(int x) { hash<auto> o = mk(1); hash<auto> w; try { on_exit { others(); printf("m1 %y %y\n", o, w); w.d = 1; } on_error { delete o.h; } on_error { w := o.h; o.h.b = 1; } thr(x); } catch () { } w.c = 1; others(); printf("m1 %y %y\n", o, w); }
sub m2(int x) { list<auto> o = mkl(1); hash<auto> w; try { on_exit { others(); w.d = 1; printf("m2 %y %y\n", o, w); } on_error { splice o, 2, 1; } on_error { w := o[2]; o[2].b = 1; } thr(x); } catch () { } others(); printf("m2 %y %y\n", o, w); }
sub m3(int x) { O k("m3"); k.h = mk(1); hash<auto> w; try { on_exit { others(); w.d = 1; printf("m3 %y %y\n", k.h, w); } on_error { k.h = {"new": 1}; } on_error { w := k.h; k.h.b = 1; } thr(x); } catch () { } others(); printf("m3 %y %y\n", k.h, w); }
sub m4(int x) { *O k = new O("m4"); k.h = mk(1); hash<auto> w; try { on_exit { others(); w.d = 1; printf("m4 %y\n", w); } on_error { delete k; } on_error { w := k.h; k.h.b = 1; } thr(x); } catch () { } others(); printf("m4 %y\n", w); }

# an object
sub o1(int x) { *O o = new O("o1"); auto w; try { on_exit { others(); printf("o1 %y\n", w.n); } on_error { delete o; } on_error { w := o; } thr(x); } catch (hash<ExceptionInfo> ex) { printf("o1 %s\n", ex.err); } others(); try { printf("o1 %y\n", w.n); } catch (hash<ExceptionInfo> ex) { printf("o1 %s\n", ex.err); } }
sub o3(int x) { *O w; try { { O o("o3"); on_exit { w := o; } on_error { o.h.a = 1; } thr(x); } } catch () { } others(); try { printf("o3 %y\n", w.n); w.h.z = 1; } catch (hash<ExceptionInfo> ex) { printf("o3 %s\n", ex.err); } }

# a handler deletes, replaces or moves the source
sub g1(int x) { hash<auto> o = mk(1); hash<auto> w; try { on_exit { others(); w.d = 1; printf("g1 %y %y\n", o, w); } on_error { delete o; } on_error { w := o; } thr(x); } catch () { } others(); printf("g1 %y %y\n", o, w); w.e = 1; }
sub g2(int x) { hash<auto> o = mk(1); hash<auto> w; w := o; try { on_exit { o = mk(2); others(); w.d = 1; printf("g2 %y %y\n", o, w); } on_error { w.b = 1; } thr(x); } catch () { } others(); printf("g2 %y %y\n", o, w); w.e = 1; }
sub g3(int x) { hash<auto> o = mk(1); hash<auto> w; hash<auto> z; try { on_exit { others(); w.d = 1; printf("g3 %y %y %y\n", o, w, z); } on_error { z = remove o; z.r = 1; } on_error { w := o; } thr(x); } catch () { } others(); delete z; printf("g3 %y %y\n", o, w); w.e = 1; }
hash<auto> sub g6a(int x) { hash<auto> o = mk(1); hash<auto> w; on_exit { others(); w.d = 1; printf("g6 %y %y\n", o, w); } on_exit { w := o; o.q = 1; } if (x) return o; return w; }
sub g6(int x) { hash<auto> r = g6a(x); others(); r.k = 1; printf("g6 %y\n", r); }

# two weak locals of one source, and a weak local of a weak local
sub w1(int x) { hash<auto> o = mk(1); hash<auto> w; hash<auto> v; try { on_exit { others(); w.d = 1; v.d2 = 1; printf("w1 %y %y %y\n", o, w, v); } on_error { v := w; } on_error { w := o; } thr(x); } catch () { } delete o; others(); w.x = 1; v.x = 1; printf("w1 %y %y\n", w, v); }
sub w3(int x) { hash<auto> o = mk(1); hash<auto> w; try { on_exit { auto t = w; w := t; w.k = 1; printf("w3 %y %y\n", o, w); } on_error { o := w; } on_error { w := o; } thr(x); } catch () { } others(); printf("w3 %y %y\n", o, w); }

# the destructor of a value of the source raises
sub d1(int x) { hash<auto> o = {"o": new T("d1")}; hash<auto> w; try { on_exit { others(); printf("d1 %y\n", w.size()); } on_error { o = {"n": new T("d1b")}; } on_error { w := o; } thr(x); } catch (hash<ExceptionInfo> ex) { printf("d1 %s\n", ex.err); } others(); printf("d1 %d %d\n", o.size(), w.size()); }

# parameters
sub p1a(hash<auto> p, hash<auto> w, int x) { try { on_exit { others(); w.d = 1; printf("p1 %y %y\n", p, w); } on_error { delete p; } on_error { w := p; } thr(x); } catch () { } others(); printf("p1 %y %y\n", p, w); }
sub p1(int x) { p1a(mk(1), mk(2), x); hash<auto> a = mk(3); hash<auto> b; b := a; p1a(a, b, x); p1a(b, a, x); printf("p1c %y %y\n", a, b); }

# weak members of objects, hashes and lists
sub mem1(int x) { O k("k"); hash<auto> o = {"a": 1}; try { on_error k.m := o; thr(x); } catch () { } o.b = 2; printf("mem1 %y %y\n", o, k.m); }
sub mem2(int x) { O k("k"); hash<auto> o = {"a": 1}; k.m := o; try { on_exit { o.c = 3; k.m.d = 4; printf("mem2 %y %y\n", o, k.m); } on_error { o.e = 1; } thr(x); } catch () { } o.b = 2; printf("mem2 %y %y\n", o, k.m); }
sub mem3(int x) { hash<auto> k; hash<auto> o = {"a": 1}; k.m := o; try { on_exit { o.c = 3; k.m.d = 4; printf("mem3 %y %y\n", o, k.m); } on_error { o.e = 1; } thr(x); } catch () { } o.b = 2; printf("mem3 %y %y\n", o, k.m); }
sub mem7(int x) { list<auto> k; hash<auto> o = {"a": 1}; k[1] := o; try { on_exit { o.c = 3; k[0] = {"q": 1}; printf("mem7 %y %y\n", o, k); } on_error { k[2] := o; } thr(x); } catch () { } o.b = 2; printf("mem7 %y %y\n", o, k); }

# the source is a member that stays
sub src1(int x) { hash<auto> o = {"a": {"z": 1}}; hash<auto> w; try { on_exit { o.a.c = 3; printf("src1 %y %y\n", o, w); } on_error { w := o.a; } thr(x); } catch () { } o.a.b = 2; printf("src1 %y %y\n", o, w); }
sub src2(int x) { O o("s"); o.h = {"z": 1}; hash<auto> w; try { on_exit { o.h.c = 3; printf("src2 %y %y\n", o.h, w); } on_error { w := o.h; } thr(x); } catch () { } o.h.b = 2; printf("src2 %y %y\n", o.h, w); }

# declared types
sub t1(int x) { hash<HD> o = mkd(); hash<HD> w = mkd(); try { on_exit { o.i = 5; w.h.k = 1; printf("t1 %y %y %s\n", o, w, w.fullType()); } on_error { w := o; } thr(x); } catch () { } o.i++; printf("t1 %y %y\n", o, w); }
sub t4(int x) { list<hash<HD>> o = (mkd(), mkd()); *hash<HD> w; try { on_exit { o[1].i = 9; printf("t4 %y %y\n", o, w); } on_error { w := o[1]; } thr(x); } catch () { } o[1].i++; splice o, 1, 1; printf("t4 %y %y %s\n", o, w, o.fullType()); }

# a softlist variable, the variable of a loop with weak elements, and an assignment in an expression
sub s1(int x) { list<auto> o = mkl(1); softlist<auto> w; try { w := o; on_exit { o = mkl(2); others(); w[0] = 8; printf("s1 %y %y\n", o, w); } on_error { w[1] = 1; } thr(x); } catch () { } others(); printf("s1 %y %y\n", o, w); }
sub f1(int x) { hash<auto> o = mk(1); list<auto> l; l[0] := o; try { foreach auto e in (l) { on_exit { o = mk(2); others(); e.k = 1; printf("f1 %y %y\n", e, l); } on_error { e.b = 1; } thr(x); } } catch () { } others(); printf("f1 %y %y\n", o, l); }
sub e5(int x) { hash<auto> o = mk(1); hash<auto> w; hash<auto> v; try { on_exit { delete o; others(); w.k = 1; v.k = 1; printf("e5 %y %y\n", w, v); } on_error { v := w := o; w.b = 1; } thr(x); } catch () { } others(); v.j = 1; w.j = 1; printf("e5 %y %y %y\n", o, w, v); }

# a value that is returned past the handlers
auto sub v3(int x) { hash<auto> o = mk(1); hash<auto> w; w := o.h; on_exit { w.k = 1; o = mk(3); others(); } if (x) return w; return w.z; }
auto sub v6(int x) { hash<auto> o = mk(1); hash<auto> w; w := o; on_exit { on_exit { delete o; others(); } w.d = w.h; } if (x) return o.t; return map $1, w.l; }
auto sub v7(int x) { *O o = new O("v7"); *O w; w := o; on_exit { delete o; others(); } if (x) return w.nm(); return w.n; }
auto sub vd(int x) { hash<auto> o = mk(1); hash<auto> w; hash<auto> v; try { on_exit { v := w; o = mk(2); others(); } on_error { w := o; } thr(x); return w; } catch () { others(); return (v, w, o); } }

list<code> tests = (
    \b1(), \b2(), \b5(), \m1(), \m2(), \m3(), \m4(), \o1(), \o3(), \g1(),
    \g2(), \g3(), \g6(), \w1(), \w3(), \d1(), \p1(), \mem1(), \mem2(), \mem3(),
    \mem7(), \src1(), \src2(), \t1(), \t4(), \s1(), \f1(), \e5(), \v3(), \v6(),
    \v7(), \vd(),
);
int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach int x in (0, 5) {
        foreach code c in (tests) {
            try {
                auto v = c(x);
                others();
                if (exists v) {
                    printf("%d(%d) returns %y\n", $#, x, v.typeCode() == NT_OBJECT ? "object " + v.n : v);
                }
            } catch (hash<ExceptionInfo> ex) {
                printf("%d(%d): %s%s\n", $#, x, ex.err, ex.next ? " and " + ex.next.err : "");
            }
        }
    }
}
kept = ();
