#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# closures and function call references in locals that a block exit handler assigns or calls
# (qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of rounds

%modern
sub thr(int x) { if (x > 0) { throw "ERR", "x"; } }
int sub f(int x) { return x + 1; }
int sub g(int x) { return x * 100; }
string sub sf(int x) { return "f" + x; }
class S { static int m(int x) { return x + 7; } static int n(int x) { return x * 1000; } }
hashdecl P { int n; string s; }
sub c1(int x) { code v = int sub () { return 1; }; int sum = 0; for (int i = 0; i < 3; ++i) { try { on_error v = int sub () { return 10; }; thr(x); } catch () { } sum += v(); } printf("c1 %y\n", sum); }
sub c2(int x) { code v = hash<P> sub (int y) { return <P>{"n": y, "s": "z"}; }; int s = 0; for (int i = 0; i < 3; ++i) { hash<P> r = v(i); s += r.n; try { on_error v = hash<P> sub (int y) { return <P>{"n": y * 100, "s": "z"}; }; thr(x); } catch () { } } printf("c2 %y\n", s); }
sub r1(int x) { code v = \f(); int s = 0; for (int i = 0; i < 3; ++i) { try { on_error { v = \g(); } thr(x); } catch () { } s += v(i); } printf("r1 %y\n", s); }
sub r2(int x) { code v = \f(); int s = v(x); on_exit { printf("r2 %y %y\n", v(x), s); } thr(x); }
sub r3(int x) { code v = \S::m(); int s = 0; for (int i = 0; i < 3; ++i) { try { on_error { v = \S::n(); } thr(x); } catch () { } s += v(i); } printf("r3 %y\n", s); }
sub r4(int x) { code v = int sub (int y) { return y + 1; }; int s = v(x); on_exit { printf("r4 %y %y\n", v(x), s); } thr(x); }
sub r5(int x) { code v = int sub (int y) { return y + x; }; int s = 0; for (int i = 0; i < 3; ++i) { try { on_exit { v = int sub (int y) { return y * 50; }; } thr(x); } catch () { } s += v(i); } printf("r5 %y\n", s); }
sub r6(int x) { code v = int sub (int y) { return y + 1; }; int s = 0; { on_exit { v = \g(); } s = v(x); } s += v(x); printf("r6 %y\n", s); }
sub r7(int x) { code v = \f(); int s = 0; { on_exit { v = \g(); } s = v(x); } s += v(x); printf("r7 %y\n", s); }
int nn = (ARGV[0] ?? "1").toInt();
list<code> l = (\c1(), \c2(), \r1(), \r2(), \r3(), \r4(), \r5(), \r6(), \r7());
for (int i = 0; i < nn; ++i) { foreach code c in (l) { foreach int x in (0, 5) { try { c(x); } catch (hash<ExceptionInfo> ex) { string s = ""; hash<auto> e = ex; while (e) { s += e.err + ";"; e = e.next ?? {}; } printf("x=%d: %s\n", x, s); } } } }
