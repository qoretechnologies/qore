#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Loops whose head declares a variable that no statement assigns in the run: the assignment is in a part of the condition
# that is not evaluated, or the body leaves the loop before it. The end of the loop has no variable to release then, and
# the other variables of the function keep their values. See loop-head-variables.qtest.
%modern
%disable-all-warnings
%no-child-restrictions
our list<string> L = ();
our auto C;
sub out(string s) { L += s; }
class D {
    public { string id; }
    constructor(string i) { id = i; }
    destructor() { out("~" + id); }
}
D sub mk(auto n) { out("mk" + n); return new D("d" + n); }
bool sub first(int n) { return n < 1; }
int sub num(int n) { out("num" + n); return n + 20; }
string sub text(int n) { out("text" + n); return "text" + n; }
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

auto sub u1() { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (int v = num(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u2() { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (string v = text(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u3() { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (D v = mk(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u4() { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (int v = num(n)); out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u5() { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (string v = text(n)); out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u6() { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (D v = mk(n)); out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u7() { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (int v = num(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u8() { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (string v = text(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u9() { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (D v = mk(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); }
auto sub u10() { on_exit { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (int v = num(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u11() { on_exit { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (string v = text(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u12() { on_exit { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (D v = mk(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u13() { on_exit { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (int v = num(n)); out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u14() { on_exit { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (string v = text(n)); out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u15() { on_exit { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (D v = mk(n)); out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u16() { on_exit { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (int v = num(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u17() { on_exit { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (string v = text(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u18() { on_exit { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (D v = mk(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); }
auto sub u19() { on_error { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (int v = num(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u20() { on_error { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (string v = text(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u21() { on_error { int n = 0; int w = 7; string s = "s" + n; while (n < 1 || (D v = mk(n))) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u22() { on_error { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (int v = num(n)); out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u23() { on_error { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (string v = text(n)); out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u24() { on_error { int n = 0; int w = 7; string s = "s" + n; do { int b = n; ++n; out("b" + b); break; } while (D v = mk(n)); out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u25() { on_error { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (int v = num(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u26() { on_error { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (string v = text(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u27() { on_error { int n = 0; int w = 7; string s = "s" + n; for (int i = 5; first(n) || (D v = mk(n)); ++i) { int b = n; ++n; out("b" + b); break; } out("w" + w + s); int z = w + n; out("z" + z); } out("main"); throw "MAIN"; }
auto sub u28() { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (int v = num(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } }
auto sub u29() { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (string v = text(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } }
auto sub u30() { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (D v = mk(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } }
auto sub u31() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (int v = num(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } } out("main"); }
auto sub u32() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (string v = text(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } } out("main"); }
auto sub u33() { on_exit { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (D v = mk(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } } out("main"); }
auto sub u34() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (int v = num(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } } out("main"); throw "MAIN"; }
auto sub u35() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (string v = text(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } } out("main"); throw "MAIN"; }
auto sub u36() { on_error { for (int r = 0; r < 2; ++r) { D a("a" + r); int n = r; int w = 7 + r; while (n < 1 || (D v = mk(n))) { int b = n; ++n; out("b" + b); if (n > r) { break; } } out("w" + w); } } out("main"); throw "MAIN"; }
auto sub u37() { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (int v = num(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); }
auto sub u38() { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (string v = text(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); }
auto sub u39() { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (D v = mk(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); }
auto sub u40() { on_exit { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (int v = num(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); } out("main"); }
auto sub u41() { on_exit { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (string v = text(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); } out("main"); }
auto sub u42() { on_exit { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (D v = mk(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); } out("main"); }
auto sub u43() { on_error { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (int v = num(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); } out("main"); throw "MAIN"; }
auto sub u44() { on_error { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (string v = text(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); } out("main"); throw "MAIN"; }
auto sub u45() { on_error { int n = 0; int w = 7; code k = int sub () { return w; }; while (n < 1 || (D v = mk(n)) && (C = auto sub () { return v; })) { int b = n; ++n; out("b" + b); break; } out("w" + k()); } out("main"); throw "MAIN"; }

run("function, while, int", \u1());
run("function, while, string", \u2());
run("function, while, object", \u3());
run("function, do, int", \u4());
run("function, do, string", \u5());
run("function, do, object", \u6());
run("function, for, int", \u7());
run("function, for, string", \u8());
run("function, for, object", \u9());
run("on_exit, while, int", \u10());
run("on_exit, while, string", \u11());
run("on_exit, while, object", \u12());
run("on_exit, do, int", \u13());
run("on_exit, do, string", \u14());
run("on_exit, do, object", \u15());
run("on_exit, for, int", \u16());
run("on_exit, for, string", \u17());
run("on_exit, for, object", \u18());
run("on_error, while, int", \u19());
run("on_error, while, string", \u20());
run("on_error, while, object", \u21());
run("on_error, do, int", \u22());
run("on_error, do, string", \u23());
run("on_error, do, object", \u24());
run("on_error, for, int", \u25());
run("on_error, for, string", \u26());
run("on_error, for, object", \u27());
run("function, again with the assignment, int", \u28());
run("function, again with the assignment, string", \u29());
run("function, again with the assignment, object", \u30());
run("on_exit, again with the assignment, int", \u31());
run("on_exit, again with the assignment, string", \u32());
run("on_exit, again with the assignment, object", \u33());
run("on_error, again with the assignment, int", \u34());
run("on_error, again with the assignment, string", \u35());
run("on_error, again with the assignment, object", \u36());
run("function, captured, int", \u37());
run("function, captured, string", \u38());
run("function, captured, object", \u39());
run("on_exit, captured, int", \u40());
run("on_exit, captured, string", \u41());
run("on_exit, captured, object", \u42());
run("on_error, captured, int", \u43());
run("on_error, captured, string", \u44());
run("on_error, captured, object", \u45());
