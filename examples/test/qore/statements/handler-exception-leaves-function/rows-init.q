#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# The variable that a for, while or if statement declares, in a block with handlers: it is released when the
# statement ends, before the handlers of the blocks around it run, also when the statement raises an exception or the
# destructor of the variable does. Prints one line per call.

%modern
%disable-all-warnings

our string got;

class D {
    private { string n; int raise; }
    constructor(string n, int raise = 0) { self.n = n; self.raise = raise; }
    destructor() { got += "~" + n + " "; thr(raise == 2, "D" + n); }
    *D none() { return; }
}

sub out(string s) { got += s + " "; }
sub thr(softint p, string e = "T") { if (p) { throw e; } }

# p: 0: nothing raises; 1: the body raises; 2: the destructor of the variable raises
sub f1(int p) { on_exit out("o"); for (D d("d", p); True;) { thr(p == 1); break; } on_exit out("late"); out("e"); }
sub f2(int p) { on_exit out("o"); { on_exit out("i"); for (D d("d", p); True;) { thr(p == 1); break; } } on_exit out("late"); out("e"); }
sub f3(int p) { on_exit out("o"); { on_error out("er"); on_exit { for (D d("d", p); True;) { thr(p == 1); break; } } } on_exit out("late"); out("e"); }
sub f4(int p) { on_exit out("o"); for (D d("d", p); True;) { on_error out("err"); on_exit thr(p == 1); break; } on_exit out("late"); out("e"); }
sub f5(int p) { on_exit out("o"); for (D d("d", p); True;) { on_exit out("i"); thr(p == 1); return; } }
sub f6(int p) { on_exit out("o"); for (D a("a"), D b("b", p); True;) { thr(p == 1); break; } on_exit out("late"); out("e"); }
sub f7(int p) { on_exit out("o"); int i = 0; for (D d("d", p); i < 2; ++i) { thr(p == 1); } on_exit out("late"); out("e"); }
sub f8(int p) { on_exit out("o"); try { on_exit out("t"); for (D d("d", p); True;) { thr(p == 1); break; } on_exit out("late"); } catch (hash<ExceptionInfo> ex) { out("c" + ex.err); } out("e"); }
sub f9(int p) { for (D d("d", p); True;) { thr(p == 1); break; } on_exit out("late"); out("e"); }
sub g1(int p) { on_exit out("o"); D y("y"); for (hash<auto> h = {"d": new D("d", p)}; True;) { thr(p == 1); break; } on_exit out("late"); out("e"); }
sub g2(int p) { on_exit out("o"); for (auto d = new D("d", p); True;) { for (D k("k", p); True;) { thr(p == 1); break; } break; } on_exit out("late"); out("e"); }
sub g3(int p) { on_exit out("o"); for (D d("d", p); True;) { D k("k"); thr(p == 1); break; } on_exit out("late"); out("e"); }
int sub g4(int p) { on_exit out("o"); for (D d("d", p); True;) { thr(p == 1); return 3; } return 4; }
sub g5(int p) { foreach int i in (1, 2) { on_exit out("o" + i); for (D d("d", p); True;) { thr(p == 1); break; } } on_exit out("late"); out("e"); }
sub g6(int p) { on_exit out("o"); int s = 0; for (int i = 0; i < 3; ++i) { s += i; thr(p == 1 && i == 2); } on_exit out("late"); out("e" + s); }
# while and do; not with p 1, as the variable of a while statement is released with the locals of the function if the body
# raises, and not a return in the body for the same reason
sub w1(int p) { on_exit out("o"); while (D d("d", p)) { thr(p == 1); break; } on_exit out("late"); out("e"); }
sub w2(int p) { on_exit out("o"); int i = 0; while (*D d = (i < 1 ? new D("d" + i, p) : NOTHING)) { ++i; thr(p == 1); } on_exit out("late"); out("e"); }
sub w3(int p) { on_exit out("o"); { on_exit out("i"); while (D d("d", p)) { thr(p == 1); break; } } on_exit out("late"); out("e"); }
sub w4(int p) { on_exit out("o"); do { D k("k", p); thr(p == 1); } while (False); on_exit out("late"); out("e"); }
sub w6(int p) { on_exit out("o"); try { on_exit out("t"); while (D d("d", p)) { thr(p == 1); break; } on_exit out("late"); } catch (hash<ExceptionInfo> ex) { out("c" + ex.err); } out("e"); }
sub w7(int p) { on_exit out("o"); int i = 0; do { ++i; } while ((*D d = new D("d" + i, i == 2 ? p : 0)) && i < 2); on_exit out("late"); out("e"); }
sub w8(int p) { on_exit out("o"); { on_exit out("i"); do { out("b"); } while (*D d = (p == 1 ? NOTHING : (new D("d", p)).none())); } on_exit out("late"); out("e"); }
# if
sub i1(int p) { on_exit out("o"); if (D d("d", p)) { thr(p == 1); } on_exit out("late"); out("e"); }
sub i2(int p) { on_exit out("o"); if (*D d = NOTHING) { } else { D k("k", p); thr(p == 1); } on_exit out("late"); out("e"); }

list<auto> calls = (
    ("f1", \f1()), ("f2", \f2()), ("f3", \f3()), ("f4", \f4()), ("f5", \f5()), ("f6", \f6()), ("f7", \f7()), ("f8", \f8()),
    ("f9", \f9()), ("g1", \g1()), ("g2", \g2()), ("g3", \g3()), ("g4", \g4()), ("g5", \g5()), ("g6", \g6()),
    ("w1", \w1()), ("w2", \w2()), ("w3", \w3()), ("w4", \w4()), ("w6", \w6()), ("w7", \w7()), ("w8", \w8()),
    ("i1", \i1()), ("i2", \i2()),
);
foreach auto h in (calls) {
    foreach int p in (0, 1, 2) {
        if (p == 1 && h[0] =~ /^w[1236]/) {
            continue;
        }
        got = "";
        string e = "";
        auto v;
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
