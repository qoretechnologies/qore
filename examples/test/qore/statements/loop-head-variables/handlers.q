#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9916: loops in the bodies of block exit handlers, and variables that are released in another order than the one in
# which they were used first. A row prints the effects in order, as in rows.q. See loop-head-variables.qtest.
%modern
%disable-all-warnings
%no-child-restrictions
our list<string> L = ();
our auto C;
sub out(string s) { L += s; }
sub bad() { out("bad"); throw "BAD", "bad"; }
class D {
    public { string id; }
    constructor(string i) { id = i; }
    destructor() { out("~" + id); }
}
D sub mk(auto n) { out("mk" + n); return new D("d" + n); }
sub badarg() { throw "FIRST", "first", new D("arg"); }
int sub left(int n) { return n < 3 ? 1 : 0; }
string sub result(code c) {
    L = ();
    string e = "-";
    auto rv;
    try { rv = c(); } catch (hash<ExceptionInfo> ex) { e = ex.err; }
    try { remove C; } catch (hash<ExceptionInfo> ex) { e += " and " + ex.err; }
    return sprintf("%s | returns %y raises %s", (foldl $1 + " " + $2, L) ?? "nothing", rv, e);
}
# calls the code with more local and closure-bound variables on the stacks at each level
string sub deep(int level, code c) {
    if (!level) { return result(c); }
    int a = level;
    code k = int sub () { return a; };
    string rv = deep(level - 1, c);
    return k() == level ? rv : "";
}
sub run(string name, code c) {
    string first = result(c);
    for (int i = 0; i < 70; ++i) {
        string t = deep(i, c);
        if (t != first) { first += sprintf(" THEN at level %d: %s", i, t); break; }
    }
    printf("%s: %s\n", name, first);
}

# a catch block whose only statement raises, in a loop whose head declares an object
auto sub h1() { on_exit { int n = 0; D a("a"); try { while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h2() { on_exit { int n = 0; D a("a"); while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } out("main"); }
auto sub h3() { on_exit { int n = 0; D a("a"); try { do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h4() { on_exit { int n = 0; D a("a"); do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); } out("main"); }
auto sub h5() { on_exit { int n = 0; D a("a"); try { for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h6() { on_exit { int n = 0; D a("a"); for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } out("main"); }
auto sub h7() { on_error { int n = 0; D a("a"); try { while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); throw "MAIN"; }
auto sub h8() { on_error { int n = 0; D a("a"); while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } out("main"); throw "MAIN"; }
auto sub h9() { on_error { int n = 0; D a("a"); try { do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); throw "MAIN"; }
auto sub h10() { on_error { int n = 0; D a("a"); do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); } out("main"); throw "MAIN"; }
auto sub h11() { on_error { int n = 0; D a("a"); try { for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); throw "MAIN"; }
auto sub h12() { on_error { int n = 0; D a("a"); for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } out("main"); throw "MAIN"; }
auto sub h13() { on_success { int n = 0; D a("a"); try { while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h14() { on_success { int n = 0; D a("a"); while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } out("main"); }
auto sub h15() { on_success { int n = 0; D a("a"); try { do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h16() { on_success { int n = 0; D a("a"); do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); } out("main"); }
auto sub h17() { on_success { int n = 0; D a("a"); try { for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h18() { on_success { int n = 0; D a("a"); for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } out("main"); }
# the head declares a variable that cannot hold an object: the loop is left in every round of a loop that goes on
auto sub h19() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h20() { on_exit { D a("a"); { D b("b"); for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { return; } } } out("after"); } out("main"); }
auto sub h21() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); try { for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h22() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { for (string i = "x"; i.size() < 4; i += "x") { out(i); if (i.size() == 2) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h23() { on_exit { D a("a"); { D b("b"); for (string i = "x"; i.size() < 4; i += "x") { out(i); if (i.size() == 2) { return; } } } out("after"); } out("main"); }
auto sub h24() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); try { for (string i = "x"; i.size() < 4; i += "x") { out(i); if (i.size() == 2) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h25() { on_exit { for (int r = 0; r < 2; ++r) { int n = 0; D a("a" + r); string s = "s" + r; try { while (int v = left(n)) { out("v" + v); if (++n > 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h26() { on_exit { int n = 0; D a("a"); { D b("b"); while (int v = left(n)) { out("v" + v); if (++n > 1) { return; } } } out("after"); } out("main"); }
auto sub h27() { on_exit { for (int r = 0; r < 2; ++r) { int n = 0; D a("a" + r); try { while (int v = left(n)) { out("v" + v); if (++n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h28() { on_exit { for (int r = 0; r < 2; ++r) { int n = 0; D a("a" + r); string s = "s" + r; try { do { ++n; if (n > 2) { bad(); } } while (int v = left(n)); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h29() { on_exit { int n = 0; D a("a"); { D b("b"); do { ++n; if (n > 2) { return; } } while (int v = left(n)); } out("after"); } out("main"); }
auto sub h30() { on_exit { for (int r = 0; r < 2; ++r) { int n = 0; D a("a" + r); try { do { ++n; if (n > 2) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (int v = left(n)); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h31() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h32() { on_exit { D a("a"); { D b("b"); foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { return; } } } out("after"); } out("main"); }
auto sub h33() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); try { foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h34() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { foreach auto i in ((1, "b", 3.0)) { out("i" + i); if (i == "b") { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h35() { on_exit { D a("a"); { D b("b"); foreach auto i in ((1, "b", 3.0)) { out("i" + i); if (i == "b") { return; } } } out("after"); } out("main"); }
auto sub h36() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); try { foreach auto i in ((1, "b", 3.0)) { out("i" + i); if (i == "b") { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h37() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); throw "MAIN"; }
auto sub h38() { on_error { D a("a"); { D b("b"); for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { return; } } } out("after"); } out("main"); throw "MAIN"; }
auto sub h39() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); try { for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); throw "MAIN"; }
auto sub h40() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); throw "MAIN"; }
auto sub h41() { on_error { D a("a"); { D b("b"); foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { return; } } } out("after"); } out("main"); throw "MAIN"; }
auto sub h42() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); try { foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); throw "MAIN"; }
auto sub h43() { on_success { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h44() { on_success { D a("a"); { D b("b"); for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { return; } } } out("after"); } out("main"); }
auto sub h45() { on_success { for (int r = 0; r < 2; ++r) { D a("a" + r); try { for (int i = 0; i < 3; ++i) { out("i" + i); if (i == 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
auto sub h46() { on_success { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; try { foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out(s); } } out("main"); }
auto sub h47() { on_success { D a("a"); { D b("b"); foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { return; } } } out("after"); } out("main"); }
auto sub h48() { on_success { for (int r = 0; r < 2; ++r) { D a("a" + r); try { foreach int i in (1, 2, 3) { out("i" + i); if (i == 2) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("r" + r); } } out("main"); }
# a variable of the head that the body uses first, after a variable of its own
auto sub h49() { on_exit { int n = 0; while (n < 1 || (int v = left(n))) { D b("b" + n); v = n + 10; ++n; out("v" + v); if (n > 1) { break; } } out("end"); } out("main"); }
auto sub h50() { on_exit { int n = 0; while (n < 1 || (string v = "s" + n)) { D b("b" + n); v = "t" + n; ++n; out(v); if (n > 1) { break; } } out("end"); } out("main"); }
auto sub h51() { on_exit { int n = 0; while (n < 1 || (list<auto> v = (n, n))) { D b("b" + n); v = (n, "x"); ++n; out(sprintf("%y", v)); if (n > 1) { break; } } out("end"); } out("main"); }
auto sub h52() { on_exit { int n = 0; while (n < 1 || (D v = mk(n))) { D b("b" + n); v = mk(n + 10); ++n; out(v.id); if (n > 1) { break; } } out("end"); } out("main"); }
auto sub h53() { on_exit { int n = 0; try { while (n < 1 || (D v = mk(n))) { D b("b" + n); v = mk(n + 10); ++n; bad(); } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); }
auto sub h54() { on_error { int n = 0; while (n < 1 || (int v = left(n))) { D b("b" + n); v = n + 10; ++n; out("v" + v); if (n > 1) { break; } } out("end"); } out("main"); throw "MAIN"; }
auto sub h55() { on_error { int n = 0; while (n < 1 || (string v = "s" + n)) { D b("b" + n); v = "t" + n; ++n; out(v); if (n > 1) { break; } } out("end"); } out("main"); throw "MAIN"; }
auto sub h56() { on_error { int n = 0; while (n < 1 || (list<auto> v = (n, n))) { D b("b" + n); v = (n, "x"); ++n; out(sprintf("%y", v)); if (n > 1) { break; } } out("end"); } out("main"); throw "MAIN"; }
auto sub h57() { on_error { int n = 0; while (n < 1 || (D v = mk(n))) { D b("b" + n); v = mk(n + 10); ++n; out(v.id); if (n > 1) { break; } } out("end"); } out("main"); throw "MAIN"; }
auto sub h58() { on_error { int n = 0; try { while (n < 1 || (D v = mk(n))) { D b("b" + n); v = mk(n + 10); ++n; bad(); } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); } out("main"); throw "MAIN"; }
auto sub h59() { int n = 0; while (n < 1 || (int v = left(n))) { D b("b" + n); v = n + 10; ++n; out("v" + v); if (n > 1) { break; } } out("end"); }
auto sub h60() { int n = 0; while (n < 1 || (string v = "s" + n)) { D b("b" + n); v = "t" + n; ++n; out(v); if (n > 1) { break; } } out("end"); }
auto sub h61() { int n = 0; while (n < 1 || (list<auto> v = (n, n))) { D b("b" + n); v = (n, "x"); ++n; out(sprintf("%y", v)); if (n > 1) { break; } } out("end"); }
auto sub h62() { int n = 0; while (n < 1 || (D v = mk(n))) { D b("b" + n); v = mk(n + 10); ++n; out(v.id); if (n > 1) { break; } } out("end"); }
auto sub h63() { int n = 0; try { while (n < 1 || (D v = mk(n))) { D b("b" + n); v = mk(n + 10); ++n; bad(); } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
# closure-bound variables, which are on a stack of their own
auto sub h64() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; code c = string sub () { return a.id + s; }; try { for (int i = 0; i < 3; ++i) { C = int sub () { return i; }; out("i" + C()); if (i == 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } remove C; out(c()); } } out("main"); }
auto sub h65() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; code c = string sub () { return a.id + s; }; try { foreach int i in (1, 2, 3) { C = int sub () { return i; }; out("i" + C()); if (i == 2) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } remove C; out(c()); } } out("main"); }
auto sub h66() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; code c = string sub () { return a.id + s; }; try { int n = 0; while (D v = mk(n)) { C = string sub () { return v.id; }; ++n; out(C()); if (n > 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } remove C; out(c()); } } out("main"); }
auto sub h67() { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; code c = string sub () { return a.id + s; }; try { for (int i = 0; i < 3; ++i) { C = int sub () { return i; }; out("i" + C()); if (i == 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } remove C; out(c()); } }
auto sub h68() { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; code c = string sub () { return a.id + s; }; try { foreach int i in (1, 2, 3) { C = int sub () { return i; }; out("i" + C()); if (i == 2) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } remove C; out(c()); } }
auto sub h69() { for (int r = 0; r < 2; ++r) { D a("a" + r); string s = "s" + r; code c = string sub () { return a.id + s; }; try { int n = 0; while (D v = mk(n)) { C = string sub () { return v.id; }; ++n; out(C()); if (n > 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } remove C; out(c()); } }

run("on_exit, while, object, call raises in catch, try", \h1());
run("on_exit, while, object, call raises in catch, alone", \h2());
run("on_exit, do, object, call raises in catch, try", \h3());
run("on_exit, do, object, call raises in catch, alone", \h4());
run("on_exit, for, object, call raises in catch, try", \h5());
run("on_exit, for, object, call raises in catch, alone", \h6());
run("on_error, while, object, call raises in catch, try", \h7());
run("on_error, while, object, call raises in catch, alone", \h8());
run("on_error, do, object, call raises in catch, try", \h9());
run("on_error, do, object, call raises in catch, alone", \h10());
run("on_error, for, object, call raises in catch, try", \h11());
run("on_error, for, object, call raises in catch, alone", \h12());
run("on_success, while, object, call raises in catch, try", \h13());
run("on_success, while, object, call raises in catch, alone", \h14());
run("on_success, do, object, call raises in catch, try", \h15());
run("on_success, do, object, call raises in catch, alone", \h16());
run("on_success, for, object, call raises in catch, try", \h17());
run("on_success, for, object, call raises in catch, alone", \h18());
run("on_exit, for, int, raises, twice", \h19());
run("on_exit, for, int, returns", \h20());
run("on_exit, for, int, raises in catch, twice", \h21());
run("on_exit, for, string, raises, twice", \h22());
run("on_exit, for, string, returns", \h23());
run("on_exit, for, string, raises in catch, twice", \h24());
run("on_exit, while, int, raises, twice", \h25());
run("on_exit, while, int, returns", \h26());
run("on_exit, while, int, raises in catch, twice", \h27());
run("on_exit, do, int, raises, twice", \h28());
run("on_exit, do, int, returns", \h29());
run("on_exit, do, int, raises in catch, twice", \h30());
run("on_exit, foreach, int, raises, twice", \h31());
run("on_exit, foreach, int, returns", \h32());
run("on_exit, foreach, int, raises in catch, twice", \h33());
run("on_exit, foreach, auto, raises, twice", \h34());
run("on_exit, foreach, auto, returns", \h35());
run("on_exit, foreach, auto, raises in catch, twice", \h36());
run("on_error, for, int, raises, twice", \h37());
run("on_error, for, int, returns", \h38());
run("on_error, for, int, raises in catch, twice", \h39());
run("on_error, foreach, int, raises, twice", \h40());
run("on_error, foreach, int, returns", \h41());
run("on_error, foreach, int, raises in catch, twice", \h42());
run("on_success, for, int, raises, twice", \h43());
run("on_success, for, int, returns", \h44());
run("on_success, for, int, raises in catch, twice", \h45());
run("on_success, foreach, int, raises, twice", \h46());
run("on_success, foreach, int, returns", \h47());
run("on_success, foreach, int, raises in catch, twice", \h48());
run("on_exit, late, int", \h49());
run("on_exit, late, string", \h50());
run("on_exit, late, list", \h51());
run("on_exit, late, object", \h52());
run("on_exit, late, object, raises", \h53());
run("on_error, late, int", \h54());
run("on_error, late, string", \h55());
run("on_error, late, list", \h56());
run("on_error, late, object", \h57());
run("on_error, late, object, raises", \h58());
run("function, late, int", \h59());
run("function, late, string", \h60());
run("function, late, list", \h61());
run("function, late, object", \h62());
run("function, late, object, raises", \h63());
run("on_exit, for, int, closure, raises, twice", \h64());
run("on_exit, foreach, int, closure, raises, twice", \h65());
run("on_exit, while, object, closure, raises, twice", \h66());
run("function, for, int, closure, raises, twice", \h67());
run("function, foreach, int, closure, raises, twice", \h68());
run("function, while, object, closure, raises, twice", \h69());

# in a thread of its own, whose stacks start empty
sub run_thread(string name, code c) {
    Queue q();
    background sub () { q.push(result(c)); q.push(deep(70, c)); }();
    string first = q.get();
    string second = q.get();
    printf("%s: %s\n", name, second == first ? first : first + " THEN " + second);
}
run_thread("thread, on_exit, while, object, call raises in catch, try", \h1());
run_thread("thread, on_exit, late, object, raises", \h53());
run_thread("thread, on_exit, for, int, closure, raises, twice", \h64());
run_thread("thread, on_exit, foreach, int, closure, raises, twice", \h65());
