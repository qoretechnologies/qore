#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# number locals that a handler changes on a normal exit of a block, after which the function goes on
# (qore#9848, qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the
# AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

sub thr(int x) { if (x) { throw "ERR", "x"; } }
sub k1(int x) { int v = 3; int a = v + 1; { on_exit v += 10; on_error printf("not run\n"); } printf("k1 %d %d\n", a, v); }
sub k2(int x) { int v = 3; int a = v + 1; { on_exit v = v * 2; on_success v += 1; on_error printf("k2 error\n"); } int b = v; v = 7; printf("k2 %d %d %d\n", a, b, v); }
sub k3(int x) { int v = 3; int a = v + 1; { on_success v += 10; on_error printf("not run\n"); v = 5; a += v; } printf("k3 %d %d\n", a, v); }
sub k4(int x) { float v = 1.5; float a = v * 2.0; { on_exit v = 9.5; on_error printf("not run\n"); v = 2.5; } printf("k4 %y %y\n", a, v); }
sub k5(int x) { bool v = True; int a = v ? 1 : 0; { on_exit v = !v; on_error printf("not run\n"); } printf("k5 %d %y\n", a, v); }
sub k6(int x) { int v = 0; int s = 0; for (int i = 0; i < 3; ++i) { v = i * 2; s += v; { on_exit v += 100; on_error printf("not run\n"); } s += v; } printf("k6 %d %d\n", s, v); }
sub k7(int x) { int v = 1; int s = 0; for (int i = 0; i < 3; ++i) { s = s * 10 + v; on_exit v += 1; on_error printf("not run\n"); } printf("k7 %d %d\n", s, v); }
sub k8(int x) { int v = 1; int a = v + 1; v = 5; int b = v + 1; on_error printf("k8 %d %d %d\n", a, b, v); v = 9; int c = v + 1; thr(c); }
sub k9(int x) { int v = 0; while (v < 20) { v = v + 3; } int a = v; on_exit printf("k9 %d %d\n", a, v); on_error printf("k9 error %d\n", v); thr(x); }
sub k10(int x) { int v = 4; int a = v; { on_exit { if (a > 100) { return; } v = 6; } on_error printf("not run\n"); } int b = v + a; { on_exit v = 8; on_error printf("not run\n"); } printf("k10 %d %d %d\n", a, b, v); }
int sub k11(int x) { int v = 4; int a = v; on_exit v = 6; on_error printf("not run\n"); return v + a; }
sub k12(int x) { int v = 4; int a = v; switch (a) { case 4: { on_exit v = 6; on_error printf("not run\n"); break; } default: v = 1; } printf("k12 %d %d\n", a, v); }
# two handlers of a block that use a computed local each: the one that does not run must not change what the other reads
sub k13(int x) { int a = x + 1; int b = a * 3; auto q; auto r; try { on_error r = b; on_exit q = a; thr(x); } catch (hash<ExceptionInfo> ex) { } printf("k13 %y %y\n", q, r); }
auto sub k14(int x) { int a = x + 1; int b = a * 3; auto q; auto r; { on_error { r = b; } on_exit { q = a; } } return q; }
int nn = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < nn; ++i) {
    foreach int x in (0, 5) {
        foreach code c in ((\k1(), \k2(), \k3(), \k4(), \k5(), \k6(), \k7(), \k8(), \k9(), \k10(), \k12(), \k13())) {
            try { c(x); } catch (hash<ExceptionInfo> ex) { printf("%s %s\n", ex.err, ex.next.err ?? ""); }
        }
        printf("k11 %d\n", k11(x));
        printf("k14 %y\n", k14(x));
    }
}
