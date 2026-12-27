#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9916: loops whose head declares a variable; each function has one way to leave the body, one value and one kind of
# code around the loop. A row prints the effects in order: the objects made (mk) and released (~), the handlers, the catch
# blocks, what the function returns and the exception that leaves it. See loop-head-variables.qtest.
%modern
%disable-all-warnings
%no-child-restrictions
our list<string> L = ();
our bool S = False;
our bool T = False;
our auto C;
our Mutex M();
sub out(string s) { L += s; }
sub bad() { out("bad"); throw "BAD", "bad"; }
class D {
    public { string id; bool raise; }
    constructor(string i, bool r = False) { id = i; raise = r; }
    destructor() { out("~" + id); if (raise) { throw "DTOR", id; } }
}
D sub mk(auto n, bool r = False) { if (S) { S = False; out("head raises"); throw "HEAD"; } out("mk" + n); return new D("d" + n, r); }
sub badarg() { throw "FIRST", "first", new D("arg"); }
*D sub mkn(int n) { return n < 3 ? mk(n) : NOTHING; }
int sub left(int n) { if (S) { S = False; throw "HEAD"; } return n < 3 ? 1 : 0; }
*string sub text(int n) { if (S) { S = False; throw "HEAD"; } return n < 3 ? "text of round " + n : NOTHING; }
code sub mkc(int n) { D d = mk(n); return auto sub () { return d.id; }; }
sub run(string name, code c) {
    string first;
    for (int i = 0; i < 3; ++i) {
        L = ();
        S = False;
        string e = "-";
        auto rv;
        try { rv = c(); } catch (hash<ExceptionInfo> ex) { e = ex.err; }
        try { remove C; } catch (hash<ExceptionInfo> ex) { e += " and " + ex.err; }
        string t = sprintf("%s | returns %y raises %s", (foldl $1 + " " + $2, L) ?? "nothing", rv, e);
        if (!i) { first = t; } else if (t != first) { first += " THEN " + t; }
    }
    printf("%s: %s\n", name, first);
}

auto sub f1() { int n = 0; while (D v = mk(n)) { ++n; throw "BODY", "x"; } out("after"); }
auto sub f2() { int n = 0; try { while (D v = mk(n)) { ++n; throw "BODY", "x"; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f3() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; throw "BODY", "x"; } out("after"); }
auto sub f4() { int n = 0; D a("a"); while (D v = mk(n)) { ++n; throw "BODY", "x"; } on_exit out("late"); out("after"); }
auto sub f5() { int n = 0; try { bad(); } catch () { while (D v = mk(n)) { ++n; throw "BODY", "x"; } out("after"); } }
auto sub f6() { int n = 0; on_exit { int n = 0; while (D v = mk(n)) { ++n; throw "BODY", "x"; } } out("main"); }
auto sub f7() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } if (++n > 1) { throw "BODY"; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f8() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } if (++n > 1) { throw "BODY"; } } out("after"); }
auto sub f9() { int n = 0; while (D v = mk(n)) { ++n; return; } out("after"); }
auto sub f10() { int n = 0; try { while (D v = mk(n)) { ++n; return; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f11() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; return; } out("after"); }
auto sub f12() { int n = 0; D a("a"); while (D v = mk(n)) { ++n; return; } on_exit out("late"); out("after"); }
auto sub f13() { int n = 0; try { bad(); } catch () { while (D v = mk(n)) { ++n; return; } out("after"); } }
auto sub f14() { int n = 0; on_exit { int n = 0; while (D v = mk(n)) { ++n; return; } } out("main"); }
auto sub f15() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } if (++n > 1) { return n; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f16() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } if (++n > 1) { return n; } } out("after"); }
auto sub f17() { int n = 0; try { while (D v = mk(n)) { ++n; break; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f18() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; break; } out("after"); }
auto sub f19() { int n = 0; try { while (D v = mk(n)) { if (++n < 3) { continue; } break; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f20() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (++n < 3) { continue; } break; } out("after"); }
auto sub f21() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } ++n; out("round"); } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f22() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } ++n; out("round"); } out("after"); }
auto sub f23() { int n = 0; try { while (D v = mk(n)) { ++n; bad(); } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f24() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; bad(); } out("after"); }
auto sub f25() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } if (++n > 1) { S = True; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f26() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } if (++n > 1) { S = True; } } out("after"); }
auto sub f27() { int n = 0; try { while (D v = mk(n)) { try { ++n; return; } catch () { out("inner catch"); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f28() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { try { ++n; return; } catch () { out("inner catch"); } } out("after"); }
auto sub f29() { int n = 0; try { while (D v = mk(n)) { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f30() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } out("after"); }
auto sub f31() { int n = 0; try { while (D v = mk(n)) { try { ++n; bad(); } catch () { rethrow; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f32() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { try { ++n; bad(); } catch () { rethrow; } } out("after"); }
auto sub f33() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f34() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } out("after"); }
auto sub f35() { int n = 0; try { while (D v = mk(n)) { ++n; if (T) { thread_exit; } bad(); } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f36() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; if (T) { thread_exit; } bad(); } out("after"); }
auto sub f37() { int n = 0; while (D v = mk(n)) { ++n; while (D x = mk(n + 10)) { bad(); } } out("after"); }
auto sub f38() { int n = 0; try { while (D v = mk(n)) { ++n; while (D x = mk(n + 10)) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f39() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; while (D x = mk(n + 10)) { bad(); } } out("after"); }
auto sub f40() { int n = 0; D a("a"); while (D v = mk(n)) { ++n; while (D x = mk(n + 10)) { bad(); } } on_exit out("late"); out("after"); }
auto sub f41() { int n = 0; try { bad(); } catch () { while (D v = mk(n)) { ++n; while (D x = mk(n + 10)) { bad(); } } out("after"); } }
auto sub f42() { int n = 0; on_exit { int n = 0; while (D v = mk(n)) { ++n; while (D x = mk(n + 10)) { bad(); } } } out("main"); }
auto sub f43() { int n = 0; try { while (D v = mk(n)) { ++n; { while (D v = mk(n + 10)) { return; } } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f44() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; { while (D v = mk(n + 10)) { return; } } } out("after"); }
auto sub f45() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } ++n; while (D x = mk(n + 10)) { break; } if (n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f46() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } ++n; while (D x = mk(n + 10)) { break; } if (n > 1) { bad(); } } out("after"); }
auto sub f47() { int n = 0; try { while (D v = mk(n)) { ++n; foreach int i in (1, 2) { if (i == 2) { throw "IN-FOREACH"; } } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f48() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; foreach int i in (1, 2) { if (i == 2) { throw "IN-FOREACH"; } } } out("after"); }
auto sub f49() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } ++n; C = auto sub () { return v; }; if (n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f50() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } ++n; C = auto sub () { return v; }; if (n > 1) { bad(); } } out("after"); }
auto sub f51() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } D b("b" + n); if (++n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f52() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } D b("b" + n); if (++n > 1) { bad(); } } out("after"); }
auto sub f53() { int n = 0; try { while (D v = mk(n)) { if (n > 3) { break; } ++n; v = mk("new"); if (n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f54() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { if (n > 3) { break; } ++n; v = mk("new"); if (n > 1) { bad(); } } out("after"); }
auto sub f55() { int n = 0; do { ++n; throw "BODY", "x"; } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f56() { int n = 0; try { do { ++n; throw "BODY", "x"; } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f57() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; throw "BODY", "x"; } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f58() { int n = 0; D a("a"); do { ++n; throw "BODY", "x"; } while ((D v = mk(n)) && n < 4); on_exit out("late"); out("after"); }
auto sub f59() { int n = 0; try { bad(); } catch () { do { ++n; throw "BODY", "x"; } while ((D v = mk(n)) && n < 4); out("after"); } }
auto sub f60() { int n = 0; on_exit { int n = 0; do { ++n; throw "BODY", "x"; } while ((D v = mk(n)) && n < 4); } out("main"); }
auto sub f61() { int n = 0; try { do { if (n > 3) { break; } if (++n > 1) { throw "BODY"; } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f62() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } if (++n > 1) { throw "BODY"; } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f63() { int n = 0; do { ++n; return; } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f64() { int n = 0; try { do { ++n; return; } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f65() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; return; } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f66() { int n = 0; D a("a"); do { ++n; return; } while ((D v = mk(n)) && n < 4); on_exit out("late"); out("after"); }
auto sub f67() { int n = 0; try { bad(); } catch () { do { ++n; return; } while ((D v = mk(n)) && n < 4); out("after"); } }
auto sub f68() { int n = 0; on_exit { int n = 0; do { ++n; return; } while ((D v = mk(n)) && n < 4); } out("main"); }
auto sub f69() { int n = 0; try { do { if (n > 3) { break; } if (++n > 1) { return n; } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f70() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } if (++n > 1) { return n; } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f71() { int n = 0; try { do { ++n; break; } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f72() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; break; } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f73() { int n = 0; try { do { if (++n < 3) { continue; } break; } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f74() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (++n < 3) { continue; } break; } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f75() { int n = 0; try { do { if (n > 3) { break; } ++n; out("round"); } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f76() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } ++n; out("round"); } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f77() { int n = 0; try { do { ++n; bad(); } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f78() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; bad(); } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f79() { int n = 0; try { do { if (n > 3) { break; } if (++n > 1) { S = True; } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f80() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } if (++n > 1) { S = True; } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f81() { int n = 0; try { do { try { ++n; return; } catch () { out("inner catch"); } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f82() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { try { ++n; return; } catch () { out("inner catch"); } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f83() { int n = 0; try { do { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f84() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f85() { int n = 0; try { do { try { ++n; bad(); } catch () { rethrow; } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f86() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { try { ++n; bad(); } catch () { rethrow; } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f87() { int n = 0; try { do { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f88() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f89() { int n = 0; try { do { ++n; if (T) { thread_exit; } bad(); } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f90() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; if (T) { thread_exit; } bad(); } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f91() { int n = 0; do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f92() { int n = 0; try { do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f93() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f94() { int n = 0; D a("a"); do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n)) && n < 4); on_exit out("late"); out("after"); }
auto sub f95() { int n = 0; try { bad(); } catch () { do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); } }
auto sub f96() { int n = 0; on_exit { int n = 0; do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n)) && n < 4); } out("main"); }
auto sub f97() { int n = 0; try { do { if (n > 3) { break; } ++n; while (D x = mk(n + 10)) { break; } if (n > 1) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f98() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } ++n; while (D x = mk(n + 10)) { break; } if (n > 1) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f99() { int n = 0; try { do { ++n; foreach int i in (1, 2) { if (i == 2) { throw "IN-FOREACH"; } } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f100() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; foreach int i in (1, 2) { if (i == 2) { throw "IN-FOREACH"; } } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f101() { int n = 0; try { do { if (n > 3) { break; } D b("b" + n); if (++n > 1) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f102() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { if (n > 3) { break; } D b("b" + n); if (++n > 1) { bad(); } } while ((D v = mk(n)) && n < 4); out("after"); }
auto sub f103() { int n = 0; try { while (D v = mk(n, True)) { ++n; throw "BODY", "x"; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f104() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { ++n; throw "BODY", "x"; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f105() { int n = 0; try { while (D v = mk(n, True)) { ++n; return; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f106() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { ++n; return; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f107() { int n = 0; try { while (D v = mk(n, True)) { ++n; break; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f108() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { ++n; break; } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f109() { int n = 0; try { while (D v = mk(n, True)) { if (n > 3) { break; } ++n; out("round"); } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f110() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { if (n > 3) { break; } ++n; out("round"); } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f111() { int n = 0; try { while (D v = mk(n, True)) { if (n > 3) { break; } if (++n > 1) { S = True; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f112() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { if (n > 3) { break; } if (++n > 1) { S = True; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f113() { int n = 0; try { while (D v = mk(n, True)) { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f114() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f115() { int n = 0; try { while (D v = mk(n, True)) { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f116() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f117() { int n = 0; try { while (D v = mk(n, True)) { ++n; while (D x = mk(n + 10)) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f118() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); while (D v = mk(n, True)) { ++n; while (D x = mk(n + 10)) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f119() { int n = 0; try { do { ++n; throw "BODY", "x"; } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f120() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { ++n; throw "BODY", "x"; } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f121() { int n = 0; try { do { ++n; return; } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f122() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { ++n; return; } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f123() { int n = 0; try { do { ++n; break; } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f124() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { ++n; break; } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f125() { int n = 0; try { do { if (n > 3) { break; } ++n; out("round"); } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f126() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { if (n > 3) { break; } ++n; out("round"); } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f127() { int n = 0; try { do { if (n > 3) { break; } if (++n > 1) { S = True; } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f128() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { if (n > 3) { break; } if (++n > 1) { S = True; } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f129() { int n = 0; try { do { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f130() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { try { ++n; bad(); } catch () { throw "FROM-CATCH"; } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f131() { int n = 0; try { do { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f132() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { if (n > 3) { break; } on_exit out("body exit"); on_error out("body error"); if (++n > 1) { bad(); } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f133() { int n = 0; try { do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f134() { int n = 0; on_exit out("exit"); try { on_exit out("try exit"); do { ++n; while (D x = mk(n + 10)) { bad(); } } while ((D v = mk(n, True)) && n < 4); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } }
auto sub f135() { int n = 0; for (int j = 0; j < 2; ++j) { try { n = 0; while (hash<auto> v = {"o": mk(n)}) { if (n > 3) { break; } ++n; C = auto sub () { return v; }; if (n > 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } } }
auto sub f136() { int n = 0; for (int j = 0; j < 2; ++j) { try { n = 0; do { if (n > 3) { break; } ++n; while (D x = mk(n + 10)) { break; } if (n > 1) { bad(); } } while ((hash<auto> v = {"o": mk(n)}) && n < 4); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } } }
auto sub f137() { int n = 0; for (int j = 0; j < 2; ++j) { try { n = 0; while (int v = left(n)) { if (n > 3) { break; } if (++n > 1) { throw "BODY"; } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } } }
auto sub f138() { int n = 0; for (int j = 0; j < 2; ++j) { try { n = 0; while (int v = left(n)) { if (n > 3) { break; } ++n; while (D x = mk(n + 10)) { break; } if (n > 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } } }
auto sub f139() { int n = 0; for (int j = 0; j < 2; ++j) { try { n = 0; while (int v = left(n)) { if (n > 3) { break; } ++n; v = 1; if (n > 1) { bad(); } } } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } } }
auto sub f140() { int n = 0; for (int j = 0; j < 2; ++j) { try { n = 0; do { if (n > 3) { break; } if (++n > 1) { return n; } } while ((int v = left(n)) && n < 4); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } } }

# a catch block without locals, handlers or a throw of its own is left before the variable of the loop is released: the
# variable of the catch block and the argument of the exception go first
auto sub f141() { int n = 0; try { while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f142() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); while (D v = mk(n)) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } out("after"); }
auto sub f143() { int n = 0; try { do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f144() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); do { ++n; if (n > 1) { try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } } while (D v = mk(n)); out("after"); }
auto sub f145() { int n = 0; try { for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } out("after"); } catch (hash<ExceptionInfo> ex) { out("catch " + ex.err); } out("end"); }
auto sub f146() { int n = 0; on_exit out("exit"); on_error out("error"); on_success out("success"); for (D v = mk(n); n < 3; ) { ++n; try { badarg(); } catch (hash<ExceptionInfo> ex) { bad(); } } out("after"); }
# loops that are never reached, whose variable a closure captures
auto sub f147() { int n = 0; out("before"); on_exit out("exit"); if (n == 0) { return 1; while (D v = mk(n)) { ++n; C = auto sub () { return v.id; }; } } return 2; }
auto sub f148() { int n = 0; out("before"); on_exit out("exit"); if (n == 0) { return 1; do { ++n; } while ((D v = mk(n)) && (C = auto sub () { return v.id; })); } return 2; }
auto sub f149() { int n = 0; out("before"); on_exit out("exit"); if (n == 0) { return 1; for (D v = mk(n); n < 3; ) { ++n; C = auto sub () { return v.id; }; } } return 2; }
run("while, object, throw, alone", \f1());
run("while, object, throw, try", \f2());
run("while, object, throw, handlers", \f3());
run("while, object, throw, late handler", \f4());
run("while, object, throw, in catch", \f5());
run("while, object, throw, in handler", \f6());
run("while, object, throw 2nd, try", \f7());
run("while, object, throw 2nd, handlers", \f8());
run("while, object, return, alone", \f9());
run("while, object, return, try", \f10());
run("while, object, return, handlers", \f11());
run("while, object, return, late handler", \f12());
run("while, object, return, in catch", \f13());
run("while, object, return, in handler", \f14());
run("while, object, return value, try", \f15());
run("while, object, return value, handlers", \f16());
run("while, object, break, try", \f17());
run("while, object, break, handlers", \f18());
run("while, object, continue, try", \f19());
run("while, object, continue, handlers", \f20());
run("while, object, normal, try", \f21());
run("while, object, normal, handlers", \f22());
run("while, object, call throws, try", \f23());
run("while, object, call throws, handlers", \f24());
run("while, object, head throws, try", \f25());
run("while, object, head throws, handlers", \f26());
run("while, object, return in try, try", \f27());
run("while, object, return in try, handlers", \f28());
run("while, object, throw in catch, try", \f29());
run("while, object, throw in catch, handlers", \f30());
run("while, object, rethrow, try", \f31());
run("while, object, rethrow, handlers", \f32());
run("while, object, inner handlers, try", \f33());
run("while, object, inner handlers, handlers", \f34());
run("while, object, thread_exit, try", \f35());
run("while, object, thread_exit, handlers", \f36());
run("while, object, nested, alone", \f37());
run("while, object, nested, try", \f38());
run("while, object, nested, handlers", \f39());
run("while, object, nested, late handler", \f40());
run("while, object, nested, in catch", \f41());
run("while, object, nested, in handler", \f42());
run("while, object, nested same name, try", \f43());
run("while, object, nested same name, handlers", \f44());
run("while, object, nested break, try", \f45());
run("while, object, nested break, handlers", \f46());
run("while, object, foreach inside, try", \f47());
run("while, object, foreach inside, handlers", \f48());
run("while, object, closure, try", \f49());
run("while, object, closure, handlers", \f50());
run("while, object, own object, try", \f51());
run("while, object, own object, handlers", \f52());
run("while, object, cleared, try", \f53());
run("while, object, cleared, handlers", \f54());
run("do, object, throw, alone", \f55());
run("do, object, throw, try", \f56());
run("do, object, throw, handlers", \f57());
run("do, object, throw, late handler", \f58());
run("do, object, throw, in catch", \f59());
run("do, object, throw, in handler", \f60());
run("do, object, throw 2nd, try", \f61());
run("do, object, throw 2nd, handlers", \f62());
run("do, object, return, alone", \f63());
run("do, object, return, try", \f64());
run("do, object, return, handlers", \f65());
run("do, object, return, late handler", \f66());
run("do, object, return, in catch", \f67());
run("do, object, return, in handler", \f68());
run("do, object, return value, try", \f69());
run("do, object, return value, handlers", \f70());
run("do, object, break, try", \f71());
run("do, object, break, handlers", \f72());
run("do, object, continue, try", \f73());
run("do, object, continue, handlers", \f74());
run("do, object, normal, try", \f75());
run("do, object, normal, handlers", \f76());
run("do, object, call throws, try", \f77());
run("do, object, call throws, handlers", \f78());
run("do, object, head throws, try", \f79());
run("do, object, head throws, handlers", \f80());
run("do, object, return in try, try", \f81());
run("do, object, return in try, handlers", \f82());
run("do, object, throw in catch, try", \f83());
run("do, object, throw in catch, handlers", \f84());
run("do, object, rethrow, try", \f85());
run("do, object, rethrow, handlers", \f86());
run("do, object, inner handlers, try", \f87());
run("do, object, inner handlers, handlers", \f88());
run("do, object, thread_exit, try", \f89());
run("do, object, thread_exit, handlers", \f90());
run("do, object, nested, alone", \f91());
run("do, object, nested, try", \f92());
run("do, object, nested, handlers", \f93());
run("do, object, nested, late handler", \f94());
run("do, object, nested, in catch", \f95());
run("do, object, nested, in handler", \f96());
run("do, object, nested break, try", \f97());
run("do, object, nested break, handlers", \f98());
run("do, object, foreach inside, try", \f99());
run("do, object, foreach inside, handlers", \f100());
run("do, object, own object, try", \f101());
run("do, object, own object, handlers", \f102());
run("while, raising, throw, try", \f103());
run("while, raising, throw, try handlers", \f104());
run("while, raising, return, try", \f105());
run("while, raising, return, try handlers", \f106());
run("while, raising, break, try", \f107());
run("while, raising, break, try handlers", \f108());
run("while, raising, normal, try", \f109());
run("while, raising, normal, try handlers", \f110());
run("while, raising, head throws, try", \f111());
run("while, raising, head throws, try handlers", \f112());
run("while, raising, throw in catch, try", \f113());
run("while, raising, throw in catch, try handlers", \f114());
run("while, raising, inner handlers, try", \f115());
run("while, raising, inner handlers, try handlers", \f116());
run("while, raising, nested, try", \f117());
run("while, raising, nested, try handlers", \f118());
run("do, raising, throw, try", \f119());
run("do, raising, throw, try handlers", \f120());
run("do, raising, return, try", \f121());
run("do, raising, return, try handlers", \f122());
run("do, raising, break, try", \f123());
run("do, raising, break, try handlers", \f124());
run("do, raising, normal, try", \f125());
run("do, raising, normal, try handlers", \f126());
run("do, raising, head throws, try", \f127());
run("do, raising, head throws, try handlers", \f128());
run("do, raising, throw in catch, try", \f129());
run("do, raising, throw in catch, try handlers", \f130());
run("do, raising, inner handlers, try", \f131());
run("do, raising, inner handlers, try handlers", \f132());
run("do, raising, nested, try", \f133());
run("do, raising, nested, try handlers", \f134());
run("while, hash, closure, in loop", \f135());
run("do, hash, nested break, in loop", \f136());
run("while, int, throw 2nd, in loop", \f137());
run("while, int, nested break, in loop", \f138());
run("while, int, cleared, in loop", \f139());
run("do, int, return value, in loop", \f140());
run("while, object, call raises in catch, try", \f141());
run("while, object, call raises in catch, handlers", \f142());
run("do, object, call raises in catch, try", \f143());
run("do, object, call raises in catch, handlers", \f144());
run("for, object, call raises in catch, try", \f145());
run("for, object, call raises in catch, handlers", \f146());
run("while, object, unreachable, closure", \f147());
run("do, object, unreachable, closure", \f148());
run("for, object, unreachable, closure", \f149());
