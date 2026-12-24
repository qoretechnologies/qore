#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# objects in locals that a block exit handler uses
# (qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of rounds

%modern
class P1 { private { int n; } constructor(int n) { self.n = n; } int getN() { return n; } }
final class P2 { private { int n; int m; } constructor(int a, int b) { n = a; m = b; } int getN() { return n; } int getM() { return m; } }
class P3 { private { int n; } constructor(int n) { self.n = n; } int getN() { return n; } setN(int i) { n = i; } destructor() { printf("  d%d\n", n); } }
final class P4 { private:internal { string s; } constructor(string s) { self.s = s; } string getS() { return s; } }
sub thr(int x) { if (x > 0) { throw "ERR", "x"; } }
sub o1(int x) { P1 v(x); int k = v.getN(); on_exit { printf("o1 %y\n", v.getN() + k); } thr(x); }
sub o2(int x) { P2 v(x, x + 1); int k = v.getN(); on_exit { printf("o2 %y\n", v.getM() + k); } thr(x); }
sub o3(int x) { P2 v(x, x + 1); int k = v.getN(); on_error { printf("o3 %y\n", v.getM() + k); } on_exit { printf("o3 e %y\n", v.getN()); } thr(x); }
sub o4(int x) { P3 v(x); int k = v.getN(); on_exit { v.setN(k + 5); } thr(x); }
sub o5(int x) { P2 v(x, x + 1); int s = 0; for (int i = 0; i < 3; ++i) { try { on_error { v = new P2(v.getN() + 10, 1); } thr(x); } catch () { } s += v.getN(); } printf("o5 %y\n", s); }
sub o6(int x) { P4 v("a" + x); int k = v.getS().size(); on_exit { printf("o6 %y\n", v.getS()); } thr(x); }
sub o7(int x) { P3 v(x); int s = 0; for (int i = 0; i < 3; ++i) { try { on_error { v = new P3(v.getN() + 10); } thr(x); } catch () { } s += v.getN(); } printf("o7 %y\n", s); }
sub o8(int x) { P1 v(x); on_exit { printf("o8 %y\n", v.getN()); } thr(v.getN()); }
sub o9(int x) { P2 v = new P2(x, x + 1); int k = v.getN() + v.getM(); { on_exit { v = new P2(k, 77); } k = v.getM(); } printf("o9 %y %y\n", v.getN(), v.getM()); thr(x); }
int nn = (ARGV[0] ?? "1").toInt();
list<code> l = (\o1(), \o2(), \o3(), \o4(), \o5(), \o6(), \o7(), \o8(), \o9());
for (int i = 0; i < nn; ++i) { foreach code c in (l) { foreach int x in (0, 5) { try { c(x); } catch (hash<ExceptionInfo> ex) { string s = ""; hash<auto> e = ex; while (e) { s += e.err + ";"; e = e.next ?? {}; } printf("x=%d: %s\n", x, s); } } } }
