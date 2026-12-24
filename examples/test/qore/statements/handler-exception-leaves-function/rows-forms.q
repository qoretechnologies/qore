#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# An exception that the handlers of a block raise when the block ends normally leaves the function: the handlers of the
# blocks around it run, in reverse order, and no handler that was not reached does. Prints one line per call.

%modern
%disable-all-warnings

our string got;

class D {
    private { string n; }
    constructor(string n) { self.n = n; }
    destructor() { got += "~" + n + " "; }
}

sub out(string s) { got += s + " "; }
sub thr(softint p, string e = "T") { if (p) { throw e; } }

# the outer handler was skipped
sub s1(int p) { on_exit out("outer"); { on_error out("err"); on_exit thr(p); } out("after"); }
sub s2(int p) { on_exit out("outer"); { on_error out("err"); on_exit { throw "T"; } } out("after"); }
sub s3(int p) { on_exit out("1"); on_error out("2"); on_success out("3"); { on_error out("err"); on_exit thr(p); } on_exit out("4"); }
sub s4(int p) { on_exit out("outer"); on_exit { on_error out("err"); on_exit thr(p); } out("body"); }
sub s5(int p) { on_exit out("outer"); on_success { on_error out("err"); on_exit thr(p); } out("body"); }
sub s6(int p) { on_exit out("1"); { on_exit out("2"); { on_exit out("3"); { on_error out("err"); on_exit thr(p); } out("a3"); } out("a2"); } out("a1"); }
# a handler that was not reached ran
sub n1(int p) { { on_exit thr(p); on_error out("err"); } on_exit out("late"); out("after"); }
sub n2(int p) { { on_exit thr(p); on_error out("err"); } on_error out("late"); on_success out("late2"); out("after"); }
sub n3(int p) { on_exit out("early"); { on_exit thr(p); on_error out("err"); } on_exit out("late"); }
# more than one exception: the chain
sub c1(int p) { on_exit { out("outer"); thr(p, "U"); } { on_error out("err"); on_exit thr(p); } }
sub c2(int p) { on_exit { out("outer"); thr(p, "V"); } { on_error { out("err"); thr(p, "U"); } on_exit thr(p); } }
sub c3(int p) { on_error { out($1.err); } { on_error { out($1.err); thr(p, "U"); } on_exit thr(p); } }
sub c4(int p) { on_error { out("re"); rethrow; } { on_error { out("err"); rethrow; } on_exit thr(p); } }
# values
int sub r1(int p) { on_exit out("outer"); { on_error out("err"); on_exit thr(p); } return 1; }
int sub r2(int p) { on_exit out("outer"); { on_error out("err"); on_exit thr(p); return 2; } }
# the locals of the block and of the function
sub l1(int p) { D a("a"); on_exit out("outer"); { D b("b"); on_error out("err"); on_exit thr(p); D c("c"); } out("after"); }
sub l2(int p) { D a("a"); { D b("b"); on_error out("err"); on_exit thr(p); } D late("late"); on_exit out("late"); }
sub l3(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); on_error out("err"); on_exit thr(p); } }
# loops and other statements that are open
sub f1(int p) { on_exit out("outer"); foreach int i in (1, 2, 3) { on_error out("err" + i); on_exit thr(p && i == 2); } out("after"); }
sub f2(int p) { on_exit out("outer"); foreach D d in ((new D("x"), new D("y"))) { on_exit out("body"); { on_error out("err"); on_exit thr(p); } } out("after"); }
sub f3(int p) { on_exit out("outer"); for (int i = 0; i < 3; ++i) { on_error out("err" + i); on_exit thr(p && i == 1); if (i == 1) { continue; } out("i" + i); } out("after"); }
sub f4(int p) { on_exit out("outer"); while (True) { on_error out("err"); on_exit thr(p); break; } out("after"); }
sub f5(int p) { on_exit out("outer"); list<int> l = (1, 2); foreach int i in (\l) { i += 1; { on_error out("err"); on_exit thr(p); } } out("after" + l[0]); }
sub f6(int p) { on_exit out("outer"); hash<auto> h = {"a": (1, 2)}; context (h) { on_exit out("body" + %a); { on_error out("err"); on_exit thr(p); } } out("after"); }
sub f7(int p) { on_exit out("outer"); switch (p) { default: { on_error out("err"); on_exit thr(p); } } out("after"); }
sub f8(int p) { on_exit out("outer"); do { on_error out("err"); on_exit thr(p); } while (False); if (p || !p) { on_exit out("if"); } }
# with a try statement
sub t1(int p) { on_exit out("outer"); try { on_exit out("try"); { on_error out("err"); on_exit thr(p); } out("a"); } catch (hash<ExceptionInfo> ex) { out("caught" + ex.err); } out("after"); }
sub t2(int p) { on_exit out("outer"); try { thr(1, "X"); } catch (hash<ExceptionInfo> ex) { on_exit out("catch"); { on_error out("err"); on_exit thr(p); } out("a" + ex.err); } out("after"); }
# through functions, closures and methods
sub g0(int p) { on_exit out("in"); { on_error out("err"); on_exit thr(p); } out("ain"); }
sub g1(int p) { on_exit out("outer"); g0(p); out("after"); }
sub g2(int p) { on_exit out("outer"); { on_error out("err1"); on_exit g0(p); } out("after"); }
sub g3(int p) { on_exit out("outer"); code c = sub () { on_exit out("in"); { on_error out("err"); on_exit thr(p); } out("ain"); }; c(); out("after"); }
class M {
    m(int p) { on_exit out("outer"); { on_error out("err"); on_exit thr(p); } out("after"); }
    static sm(int p) { on_exit out("outer"); { on_error out("err"); on_exit thr(p); } out("after"); }
}
sub g4(int p) { M o(); on_exit out("o"); o.m(p); }
sub g5(int p) { M::sm(p); }
# a handler that ends its thread
sub e0(int p) { on_exit out("outer"); on_error out("never"); { on_error out("err"); on_exit { if (p) { thread_exit; } } } out("after"); }
sub e1(int p) { Counter c(1); background sub () { on_exit c.dec(); e0(p); out("end"); }(); c.waitForZero(); }

list<auto> calls = (
    ("s1", \s1()), ("s2", \s2()), ("s3", \s3()), ("s4", \s4()), ("s5", \s5()), ("s6", \s6()),
    ("n1", \n1()), ("n2", \n2()), ("n3", \n3()),
    ("c1", \c1()), ("c2", \c2()), ("c3", \c3()), ("c4", \c4()),
    ("r1", \r1()), ("r2", \r2()),
    ("l1", \l1()), ("l2", \l2()), ("l3", \l3()),
    ("f1", \f1()), ("f2", \f2()), ("f3", \f3()), ("f4", \f4()), ("f5", \f5()), ("f6", \f6()), ("f7", \f7()), ("f8", \f8()),
    ("t1", \t1()), ("t2", \t2()),
    ("g1", \g1()), ("g2", \g2()), ("g3", \g3()), ("g4", \g4()), ("g5", \g5()),
    ("e1", \e1()),
);

int count = ARGV[0] ? ARGV[0].toInt() : 1;
for (int i = 0; i < count; ++i) {
    foreach auto h in (calls) {
        foreach int p in (0, 1) {
            got = "";
            auto v;
            string e = "";
            code c = h[1];
            try {
                v = c(p);
            } catch (hash<ExceptionInfo> ex) {
                *hash<ExceptionInfo> x = ex;
                while (x) {
                    e += "!" + x.err;
                    x = x.next;
                }
            }
            printf("%s(%d): %s%s %y\n", h[0], p, got, e, v);
        }
    }
}
