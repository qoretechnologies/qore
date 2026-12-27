#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Loops that run again in the same call after an exception, a break, a return or their end: the variables of the head
# are new each time, so that a variable without a start value has no value, and a closure keeps the variable of the
# run that created it. A row prints the values in order, then those that the closures return, and what the function
# returns or raises. See loop-head-variables.qtest.
%modern
%disable-all-warnings
%no-child-restrictions
our list<string> L = ();
sub out(string s) { L += s; }
sub bad() { out("bad"); throw "BAD", "bad"; }
class D {
    public { string id; }
    constructor(string i) { id = i; }
}
our auto V;
# the last reference to the old list is released after the write-back: its element then removes the new list, so that only
# the variable of the loop holds the object of class X
class K {
    public { string id; }
    constructor(string i) { id = i; }
    destructor() { out("~" + id); remove V; }
}
class X {
    public { string id; bool raise; }
    constructor(string i, bool r) { id = i; raise = r; }
    destructor() { out("~" + id); if (raise) { throw "DESTRUCTOR"; } }
}
string sub val(auto v) { return sprintf("%y", v); }
bool sub test(int n) { if (n % 3 == 0) { bad(); } return True; }
int sub step(int n) { if (n % 3 == 0) { bad(); } return 1; }
bool sub keep(reference<list<code>> l, int i, code c) { l += c; return True; }
sub add(reference<int> i) { i += 5; }
sub run(string name, code c) {
    string first;
    for (int i = 0; i < 3; ++i) {
        L = ();
        string e = "-";
        auto rv;
        try { rv = c(); } catch (hash<ExceptionInfo> ex) { e = ex.err; }
        string t = sprintf("%s | returns %y raises %s", (foldl $1 + " " + $2, L) ?? "nothing", rv, e);
        if (!i) { first = t; } else if (t != first) { first += " THEN " + t; }
    }
    printf("%s: %s\n", name, first);
}

auto sub a1() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; i < 3; ++i) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a2() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (float i; i < 3.0; i += 1.5) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a3() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (bool i; n < 9; i = !i) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a4() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (string i; n < 9; i += "x") { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a5() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (*int i; n < 9; i = n * 10) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a6() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (auto i; n < 9; i = n * 10) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a7() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; n < 9; ++i) { for (string s; n < 9; s += "x") { out(val(i)); out(val(s)); if (++n % 2 == 0) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a8() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; test(++n); ++i) { out(val(i)); } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a9() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; n < 9; i += step(++n)) { out(val(i)); } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a10() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; n < 9; ++i) { out(val(i)); if (++n % 2 == 0) { try { bad(); } catch (hash<ExceptionInfo> e) { bad(); } } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a11() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; n < 9; ++i) { on_exit out("exit"); int k = n; out(val(i)); if (++n % 2 == 0) { bad(); } out("k" + k); } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a12() { int n = 0; for (int r = 0; r < 3; ++r) { try { on_error out("error"); for (int i; i < 3; ++i) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a13() { on_exit { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; i < 3; ++i) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } } out("main"); }
auto sub a14() { on_error { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; i < 3; ++i) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } } out("main"); throw "MAIN"; }
auto sub a15() { int n = 0; try { bad(); } catch () { for (int r = 0; r < 3; ++r) { try { for (int i; i < 3; ++i) { out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } } }
auto sub a16() { int n = 0; for (int r = 0; r < 3; ++r) { for (int i; i < 3; ++i) { out(val(i)); if (++n % 5 == 0) { break; } } } }
auto sub a17() { int n = 0; for (int i; i < 3; ++i) { out(val(i)); if (++n == 2) { bad(); } } }
auto sub a18() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { for (int i = r * 10; i < 99; ++i) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a19() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { for (string i = "r" + r; n < 9; i += "x") { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a20() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { for (int i; n < 9; ++i) { out(val(i)); l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a21() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { for (D i = new D("d" + r); n < 9; ) { l += auto sub () { return i.id; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a22() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { for (int i = r * 10; i < 99; ++i) { l += auto sub () { return ++i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a23() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { while (int i = r * 10 + n + 1) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a24() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { while (*string i = "s" + n) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a25() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { do { if (++n % 2 == 0) { bad(); } } while (keep(\l, int i = r * 10 + n, auto sub () { return i; })); } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a26() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a27() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<string> v = ("a" + r, "b" + r); foreach string i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a28() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { auto v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach auto i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a29() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach softint i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a30() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { foreach int i in (xrange(r * 10, r * 10 + 3)) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a31() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (select v, $1 > 0) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a32() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (map $1 + 1, v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a33() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { hash<auto> h = {"a" + r: 1, "b" + r: 2}; foreach string i in (keys h) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a34() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<D> v = (new D("d" + r), new D("e" + r)); foreach D i in (v) { l += auto sub () { return i.id; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a35() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (\v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a36() { on_exit { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } } out("main"); }
auto sub a37() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { on_error out("error"); list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } }
auto sub a38() { on_error { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { for (int i = r * 10; i < 99; ++i) { l += auto sub () { return i; }; if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } foreach code c in (l) { out(val(c())); } } out("main"); throw "MAIN"; }
auto sub a39() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { for (int i = r * 10; i < r * 10 + 3; ++i) { l += auto sub () { return i; }; if (++n % 5 == 0) { break; } } } foreach code c in (l) { out(val(c())); } }
auto sub a40() { int n = 0; for (int r = 0; r < 3; ++r) { try { for (int i; n < 9; ++i) { add(\i); out(val(i)); if (++n % 2 == 0) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a41() { int n = 0; for (int r = 0; r < 3; ++r) { try { on_exit { if (r < 2) { bad(); } } for (int i; i < 9; ++i) { out(val(i)); if (++n % 2 == 0) { return r; } } } catch (hash<ExceptionInfo> ex) { out("catch");  } } }
auto sub a42() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { on_exit { if (r < 2) { bad(); } } for (int i = r * 10; i < 99; ++i) { l += auto sub () { return i; }; if (++n % 2 == 0) { return r; } } } catch (hash<ExceptionInfo> ex) { out("catch"); foreach code c in (l) { out(val(c())); } } } }
auto sub a43() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { on_exit { if (r < 2) { bad(); } } list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (v) { l += auto sub () { return i; }; if (++n % 2 == 0) { return r; } } } catch (hash<ExceptionInfo> ex) { out("catch"); foreach code c in (l) { out(val(c())); } } } }
auto sub a44() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { on_exit { if (r < 2) { bad(); } } list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach int i in (\v) { l += auto sub () { return i; }; if (++n % 2 == 0) { return r; } } } catch (hash<ExceptionInfo> ex) { out("catch"); foreach code c in (l) { out(val(c())); } } } }
auto sub a45() { on_exit { int n = 0; for (int r = 0; r < 3; ++r) { try { on_exit { if (r < 2) { bad(); } } for (int i; i < 9; ++i) { out(val(i)); if (++n % 2 == 0) { return r; } } } catch (hash<ExceptionInfo> ex) { out("catch");  } } } out("main"); }
auto sub a46() { int n = 0; for (int r = 0; r < 3; ++r) { try { on_exit { for (int i; i < 9; ++i) { out(val(i)); if (++n % 2 == 0) { return r; } } } bad(); } catch (hash<ExceptionInfo> ex) { out("catch"); } } }
auto sub a47() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach auto i in (\v) { l += auto sub () { return i; }; if (r < 2) { i = "x" + r; }  } } catch (hash<ExceptionInfo> ex) { out(ex.err);  } } foreach code c in (l) { out(val(c())); } }
auto sub a48() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach auto i in (\v) { l += auto sub () { return i; }; if (r < 2) { i = "x" + r; } if (++n % 2 == 0) { break; } } } catch (hash<ExceptionInfo> ex) { out(ex.err);  } } foreach code c in (l) { out(val(c())); } }
auto sub a49() { int n = 0; list<code> l = (); for (int r = 0; r < 3; ++r) { try { list<int> v = (r * 10 + 1, r * 10 + 2, r * 10 + 3); foreach auto i in (\v) { l += auto sub () { return i; }; if (r < 2) { i = "x" + r; } if (++n % 2 == 0) { return r; } } } catch (hash<ExceptionInfo> ex) { out(ex.err); foreach code c in (l) { out(val(c())); } } } }
auto sub a50() { on_exit { remove V; } for (int r = 0; r < 3; ++r) { try { V = (new K("k" + r),); foreach auto i in (\V) { i = new X("x" + r, r < 2); } out("end"); } catch (hash<ExceptionInfo> ex) { out(ex.err); } } }

run("no start value, int", \a1());
run("no start value, float", \a2());
run("no start value, bool", \a3());
run("no start value, string", \a4());
run("no start value, *int", \a5());
run("no start value, auto", \a6());
run("no start value, a loop in a loop", \a7());
run("no start value, raises in the condition", \a8());
run("no start value, raises in the iterator", \a9());
run("no start value, raises in a catch block", \a10());
run("no start value, a handler in the body", \a11());
run("no start value, a block with a handler around it", \a12());
run("no start value, on_exit", \a13());
run("no start value, on_error", \a14());
run("no start value, catch block", \a15());
run("no start value, break and end of the loop", \a16());
run("no start value, no exception handler", \a17());
run("captured, for, int", \a18());
run("captured, for, string", \a19());
run("captured, for, no start value", \a20());
run("captured, for, object", \a21());
run("captured and changed, for, int", \a22());
run("captured, while, int", \a23());
run("captured, while, string", \a24());
run("captured, do, int", \a25());
run("captured, foreach, list of int", \a26());
run("captured, foreach, list of string", \a27());
run("captured, foreach, auto", \a28());
run("captured, foreach, softint", \a29());
run("captured, foreach, range", \a30());
run("captured, foreach, select", \a31());
run("captured, foreach, map", \a32());
run("captured, foreach, keys", \a33());
run("captured, foreach, object", \a34());
run("captured, foreach, reference", \a35());
run("captured, foreach, list of int, on_exit", \a36());
run("captured, foreach, list of int, a block with a handler around it", \a37());
run("captured, for, int, on_error", \a38());
run("captured, for, int, break and end of the loop", \a39());
run("reference taken, for, int", \a40());
run("return that an exception ends, no start value, int", \a41());
run("return that an exception ends, captured, for, int", \a42());
run("return that an exception ends, captured, foreach, list of int", \a43());
run("return that an exception ends, captured, foreach, reference", \a44());
run("return that an exception ends, no start value, int, on_exit", \a45());
run("return in a handler that runs again, no start value, int", \a46());
run("write-back refused, captured, foreach, reference", \a47());
run("write-back refused after a break, captured, foreach, reference", \a48());
run("write-back refused after a return, captured, foreach, reference", \a49());
run("exception of a destructor at the end, foreach, reference", \a50());
