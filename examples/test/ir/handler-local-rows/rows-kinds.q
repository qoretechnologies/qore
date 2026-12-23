#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# handlers of several kinds in a function that is left normally
# (qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of rounds

%modern
sub thr(int x) { if (x > 0) { throw "ERR", "x"; } }
sub a1(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_success { printf("a1 success %y\n", v.n + 1); } }
sub a2(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_success { printf("a2 success %y\n", v.n + 1); } thr(x); }
sub a3(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_exit { printf("a3 exit %y\n", v.n + 1); } on_success { printf("a3 success %y\n", v.n + 1); } thr(x); }
sub a4(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_exit { printf("a4 exit 1 %y\n", v.n + 1); } on_exit { printf("a4 exit 2 %y\n", v.n + 1); } thr(x); }
sub a5(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_exit { printf("a5 exit %y\n", v.n + 1); } on_error { printf("a5 error %y\n", v.n + 1); } thr(x); }
sub a6(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_exit { printf("a6 exit %y\n", v.n + 1); } thr(x); }
sub a7(int x) { float v = x * 1.5; float w = v + 1.0; on_exit { printf("a7 exit 1 %y\n", v + 1); } on_exit { printf("a7 exit 2 %y\n", v + 1); } thr(x); }
sub a8(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_exit { if (v.n > 9) { return; } printf("a8 exit %y\n", v.n + 1); } thr(x); }
sub a9(int x) { hash<auto> v = {"n": x, "f": x * 1.5}; int k = v.n; on_success { printf("a9 success %y\n", v.n + 1); } on_error { printf("a9 error %y\n", v.n + 1); } thr(x); }
int nn = (ARGV[0] ?? "1").toInt();
list<code> l = (\a1(), \a2(), \a3(), \a4(), \a5(), \a6(), \a7(), \a8(), \a9());
for (int i = 0; i < nn; ++i) { foreach code c in (l) { try { c(0); } catch (hash<ExceptionInfo> ex) { printf("a%d NORMAL EXIT: %s\n", $# + 1, ex.err); } } }
