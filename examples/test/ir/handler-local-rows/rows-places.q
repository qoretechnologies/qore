#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a row or more for each place where the compiler removes, moves or reuses the stores and loads of a local, with a handler
# that uses the local (qore#9875, the table in design/native-block-exit-handlers.md); handler-local-rows.qtest runs it in
# every execution mode, where its output must be that of the AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

hashdecl HD { int n = 1; string s = "s"; }
int sub thr(int i) { if (i) { throw "E", "e"; } return i; }
hash<HD> sub mkhd(int i) { return <HD>{"n": i, "s": "x" + i}; }
hash<string, int> sub mkh(int i) { return {"n": i, "m": i + 1}; }
string sub mks(int i) { return "str" + i; }
string sub mks2(string a, int i) { return a + "-" + i; }
class M { hash<HD> mk(int i) { return <HD>{"n": i, "s": "m" + i}; } int get(int i) { return i; } }
# a load reused after the try statement, no call between
sub a3(int p) { int n = p; int m = n + 1; if (p > 1) { try { on_error n = 50; throw "E"; } catch () { } } int k = n + 1; printf("a3 %d %d\n", m, k); }
sub b3(int p) { int n = p; int m = n * 2; try { on_error n = 50; if (p) { throw "E"; } } catch () { } printf("b3 %d %d\n", m, n * 2); }
sub c3(int p) { float n = p * 1.5; float m = n * 2.0; try { on_error n = 50.0; if (p) { throw "E"; } } catch () { } printf("c3 %y %y\n", m, n * 2.0); }
sub d3(int p) { bool n = p > 1; int m = n ? 1 : 0; try { on_error n = !n; if (p) { throw "E"; } } catch () { } printf("d3 %d %d\n", m, n ? 1 : 0); }
sub e3(int p) { int n = p; int m = n + 1; try { on_error n = 50; if (p) { throw "E"; } } catch () { m += n + 1; } printf("e3 %d\n", m); }
# a load in a loop whose handler changes the local
sub a4(int p) { int n = p; int s = 0; for (int i = 0; i < 4; ++i) { s += n * 3; try { on_error n = n + 10; if (p) { throw "E"; } } catch () { } } printf("a4 %d\n", s); }
sub b4(int p) { int n = p; int s = 0; int i = 0; while (i < 6) { ++i; if (i % 2) { s += n * 3; continue; } try { on_error n = n + 10; throw "E"; } catch () { } } printf("b4 %d\n", s); }
sub c4(int p) { int n = p; int s = 0; int i = 0; while (True) { ++i; if (i > 6) { break; } if (i & 1) { s += n; continue; } try { on_error n = 7; throw "E"; } catch () { } } printf("c4 %d\n", s); }
# a push or an append after a handler took the value
sub a5(int p) { list<int> l = (); list<int> k = (); push l, 1; push l, 2; try { on_error k = l; throw "E"; } catch () { } push l, 3; printf("a5 %y %y\n", k, l); }
sub a6(int p) { string s = ""; string k = ""; s += "a"; s += "b"; try { on_error k = s; throw "E"; } catch () { } s += "c"; printf("a6 %y %y\n", k, s); }
# a closure in a local, whose result is projected
sub a8(int p) { code c = hash<HD> sub (int i) { return <HD>{"n": i, "s": "c"}; }; int s = c(p).n; try { on_error c = hash<HD> sub (int i) { return <HD>{"n": i * 100, "s": "d"}; }; if (p) { throw "E"; } } catch () { } printf("a8 %d %d\n", s, c(p).n); }
sub b8(int p) { code c = hash<HD> sub (int i) { return <HD>{"n": i, "s": "c"}; }; int s = 0; for (int i = 0; i < 3; ++i) { hash<HD> r = c(i + 1); s += r.n; try { on_error c = hash<HD> sub (int j) { return <HD>{"n": j * 100, "s": "d"}; }; if (p) { throw "E"; } } catch () { } } printf("b8 %d\n", s); }
# the result of a method or closure call in a local
sub a9(int p) { M m(); hash<HD> v = m.mk(p); int k = v.n; on_error printf("a9 %y %d\n", v.n, k); thr(p); }
sub b9(int p) { code c = hash<HD> sub (int i) { return <HD>{"n": i, "s": "c" + i}; }; hash<HD> v = c(p); int k = v.n; on_error printf("b9 %y %y %d\n", v.n, v.s, k); thr(p); }
sub c9(int p) { code c = hash<string, int> sub (int i) { return {"n": i, "m": 2}; }; hash<string, int> v = c(p); int k = v.n; on_error printf("c9 %y %d\n", v.n, k); thr(p); }
# the result of a function call
sub a10(int p) { hash<string, int> v = mkh(p); int k = v.n; on_error printf("a10 %y %d\n", v.m, k); thr(p); }
sub b10(int p) { hash<HD> v = mkhd(p); int k = v.n; on_exit printf("b10 %y %d\n", v.n, k); thr(p); }
# the result of a conditional of calls
sub a11(int p) { hash<HD> v = p > 3 ? mkhd(p) : mkhd(p + 1); int k = v.n; on_exit printf("a11 %y %d\n", v.n, k); thr(p); }
sub b11(int p) { hash<string, int> v = p > 3 ? mkh(p) : mkh(p + 1); int k = v.n; on_exit printf("b11 %y %d\n", v.n, k); thr(p); }
sub c11(int p) { hash<HD> v = p > 3 ? <HD>{"n": p} : <HD>{"n": 1}; int k = v.n; on_exit printf("c11 %y %d\n", v.n, k); thr(p); }
# a string from a call and its only use
sub a12(int p) { string s = mks(p); int k = s.size(); on_exit printf("a12 %y %d\n", s, k); thr(p); }
sub b12(int p) { string s = mks2("ab", p); bool k = s == "ab-5"; on_exit printf("b12 %y %y\n", s, k); thr(p); }
sub c12(int p) { string s = "ab" + p; int k = s.size(); on_exit printf("c12 %y %d\n", s, k); thr(p); }
sub d12(int p) { string s = mks(p); bool k = s.startsWith("st"); on_error printf("d12 %y %y\n", s, k); thr(p); }
sub e12(int p) { string s = mks(p); int k = s.length(); on_error printf("e12 %y %d\n", s, k); thr(p); }
sub f12(int p) { string s = p.toString(); int k = s.size(); on_error printf("f12 %y %d\n", s, k); thr(p); }
sub g12(int p) { string s = mks(p); int k = s.toInt(); on_error printf("g12 %y %d\n", s, k); thr(p); }
sub h12(int p) { string s = mks(p); try { on_error s = "longer one"; if (p) { throw "E"; } } catch () { } printf("h12 %d\n", s.size()); }
int reps = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < reps; ++i) {
    foreach code c in ((\a3(), \b3(), \c3(), \d3(), \e3(), \a4(), \b4(), \c4(), \a5(), \a6(), \a8(), \b8(), \a9(), \b9(), \c9(), \a10(), \b10(), \a11(), \b11(), \c11(), \a12(), \b12(), \c12(), \d12(), \e12(), \f12(), \g12(), \h12())) {
        try { c(5); } catch (hash<ExceptionInfo> ex) { if (ex.next) { printf("fn %d: %s\n", $#, ex.next.err); } }
    }
}
