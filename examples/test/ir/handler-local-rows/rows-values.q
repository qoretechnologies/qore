#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# values that the compiler keeps out of the storage of a local that a block exit handler uses
# (qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of rounds

%modern
hashdecl P { int n; string s; }
sub thr(int x) { if (x > 0) { throw "ERR", "x"; } }
hash<P> sub mkp(int x) { return <P>{"n": x, "s": "s" + x}; }
hash<auto> sub mkh(int x) { return {"n": x, "m": x + 1}; }
hash<string, int> sub mkt(int x) { return {"n": x, "m": x + 1}; }
list<int> sub mkl(int x) { return (x, x + 1); }
string sub mks(int x) { return "str-" + x; }
string sub mks2(string a, int x) { return a + "-" + x; }
sub p1(int x) { hash<P> v = mkp(x); int k = v.n; on_exit printf("p1 %y %y\n", v.n, k); thr(x); }
sub p2(int x) { hash<auto> v = mkh(x); int k = v.n; on_exit printf("p2 %y %y\n", v.n, k); thr(x); }
sub p3(int x) { hash<string, int> v = mkt(x); int k = v.n; on_error printf("p3 %y %y\n", v.n, k); thr(x); }
sub p4(int x) { list<int> v = mkl(x); int k = v[0]; on_exit printf("p4 %y %y\n", v[0], k); thr(x); }
sub p5(int x) { hash<P> v = mkp(x); int k = v.n; on_success printf("p5 %y %y\n", v.n, k); thr(x); }
sub p6(int x) { hash<P> v = x > 3 ? mkp(x) : mkp(x + 1); int k = v.n; on_exit printf("p6 %y %y\n", v.n, k); thr(x); }
sub p7(int x) { hash<P> v = mkp(x); on_exit printf("p7 %y\n", v.s); thr(x); }
sub p8(int x) { hash<P> v = mkp(x); int k = v.n; { on_exit printf("p8 %y %y\n", v, k); thr(x); } }
sub s1(int x) { string v = mks(x); int k = v.size(); on_exit printf("s1 %y %y\n", v, k); thr(x); }
sub s2(int x) { string v = mks(x); int k = v.size(); on_error printf("s2 %y %y\n", v, k); thr(x); }
sub s3(int x) { string v = mks2("ab", x); bool k = v == "ab-5"; on_exit printf("s3 %y %y\n", v, k); thr(x); }
sub s4(int x) { string v = mks(x); on_exit printf("s4 %y\n", v); thr(x); }
sub s5(int x) { string v = mks(x); int k = v.find("-"); on_exit printf("s5 %y %y\n", v, k); thr(x); }
sub i1(int x) { int v = 1; try { on_error v = 2; thr(x); } catch (hash<ExceptionInfo> ex) { } printf("i1 %y\n", v); }
sub i2(int x) { int v = 1; int sum = 0; for (int i = 0; i < 3; ++i) { try { on_error v += 1; thr(x); } catch (hash<ExceptionInfo> ex) { } sum += v; } printf("i2 %y %y\n", v, sum); }
sub i3(int x) { int v = 1; int sum = 0; for (int i = 0; i < 3; ++i) { sum += v; try { on_exit v += 1; thr(x); } catch (hash<ExceptionInfo> ex) { } sum += v; } printf("i3 %y %y\n", v, sum); }
sub i4(int x) { float v = 1.5; float sum = 0.0; for (int i = 0; i < 3; ++i) { try { on_exit v *= 2.0; thr(x); } catch () { } sum += v; } printf("i4 %y %y\n", v, sum); }
sub i5(int x) { bool v = False; int c = 0; while (!v && c < 5) { ++c; try { on_error v = True; thr(x); } catch () { } } printf("i5 %y %y\n", v, c); }
sub i6(int x) { int v = x * 2; on_exit printf("i6 %y\n", v); int k = v + 1; thr(k); }
sub i7(int x) { int v = x; v = v + 3; int w = v * 2; on_error printf("i7 %y %y\n", v, w); v = w + 1; thr(v); }
sub i8(int x) { int v = 0; foreach int i in (1, 2, 3) { v = i; on_error printf("i8 %y\n", v); if (i == 2) { thr(x); } } }
sub i9(int x) { string v = "a"; for (int i = 0; i < 3; ++i) { try { on_error v += "b"; thr(x); } catch () { } } printf("i9 %y\n", v); }
sub h1(int x) { hash<auto> v = {"n": x}; int s = 0; for (int i = 0; i < 3; ++i) { try { on_error v.n += 1; thr(x); } catch () { } s += v.n; } printf("h1 %y %y\n", v.n, s); }
sub h2(int x) { hash<auto> v = {"n": 1}; int s = 0; for (int i = 0; i < 3; ++i) { try { on_error v = {"n": v.n + 1}; thr(x); } catch () { } s += v.n; } printf("h2 %y %y\n", v.n, s); }
sub h3(int x) { hash<string, string> v = {"n": "a"}; int s = 0; for (int i = 0; i < 3; ++i) { try { on_error v = {"n": v.n + "bc"}; thr(x); } catch () { } s += v.n.size(); } printf("h3 %y %y\n", v.n, s); }
sub h4(int x) { list<string> v = ("a", "b"); int s = 0; for (int i = 0; i < 3; ++i) { try { on_error v = ("x", "y", "zz"); thr(x); } catch () { } s += v.size(); } printf("h4 %y %y\n", v, s); }
sub h5(int x) { hash<P> v = mkp(x); int s = 0; for (int i = 0; i < 3; ++i) { try { on_error v = mkp(v.n + 1); thr(x); } catch () { } s += v.n; } printf("h5 %y %y\n", v.n, s); }
int nn = ARGV[0] ? ARGV[0].toInt() : 1;
for (int i = 0; i < nn; ++i) {
    foreach int x in (0, 5) {
        printf("x=%d\n", x);
        try { p1(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p1: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p2(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p2: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p3(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p3: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p4(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p4: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p5(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p5: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p6(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p6: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p7(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p7: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { p8(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("p8: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { s1(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("s1: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { s2(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("s2: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { s3(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("s3: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { s4(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("s4: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { s5(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("s5: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i1(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i1: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i2(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i2: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i3(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i3: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i4(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i4: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i5(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i5: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i6(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i6: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i7(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i7: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i8(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i8: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { i9(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("i9: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { h1(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("h1: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { h2(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("h2: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { h3(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("h3: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { h4(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("h4: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
        try { h5(x); } catch (hash<ExceptionInfo> ex) { hash<auto> e = ex; while (e) { if (e.err != "ERR") { printf("h5: %s: %s\n", e.err, e.desc); } e = e.next ?? {}; } }
    }
}
