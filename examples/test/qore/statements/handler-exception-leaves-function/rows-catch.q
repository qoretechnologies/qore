#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# A catch block that is left by a return, a break or a continue while the destructor of the exception's argument raises,
# and a return in a handler with a handler registered before it that raises. Prints one line per call.

%modern
%disable-all-warnings

our string got;
our Mutex m();

class D {
    private { string n; int raise; }
    constructor(string n, int raise = 0) { self.n = n; self.raise = raise; }
    destructor() { got += "~" + n + " "; thr(raise, "D" + n); }
}

sub out(string s) { got += s + " "; }
sub thr(softint p, string e = "T") { if (p) { throw e; } }

# a catch block is left: the handlers of the blocks around it run, and none that was not reached
string sub a1(int p) { on_exit out("o"); try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { return "r"; } return "z"; }
string sub a2(int p) { on_exit out("o"); try { throw "X", "d", new D("a", p); } catch () { return "r"; } return "z"; }
sub a3(int p) { on_exit out("o"); { on_exit out("i"); try { throw "X", "d", new D("a", p); } catch () { return; } } out("e"); }
sub a4(int p) { foreach int i in (1, 2) { on_exit out("o" + i); try { throw "X", "d", new D("a", p); } catch () { break; } } out("e"); }
sub a5(int p) { foreach int i in (1, 2) { on_exit out("o" + i); try { throw "X", "d", new D("a", p); } catch () { continue; } } out("e"); }
sub a6(int p) { foreach int i in (1, 2) { try { throw "X", "d", new D("a", p); } catch () { continue; } } on_exit out("late"); out("e"); }
sub a7(int p) { while (True) { try { throw "X", "d", new D("a", p); } catch () { break; } } on_exit out("late"); out("e"); }
sub a8(int p) { on_exit out("o"); while (True) { try { throw "X", "d", new D("a", p); } catch () { break; } } on_exit out("late"); out("e"); }
sub a9(int p) { on_exit out("o"); { D b("b"); on_exit out("i"); try { throw "X", "d", new D("a", p); } catch () { try { throw "Y", "d", new D("c", p); } catch () { return; } } } }
# a lock
int sub l1(int p) { m.lock(); on_exit m.unlock(); try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { return 1; } return 2; }
int sub l2(int p) { foreach int i in (1, 2) { m.lock(); on_exit m.unlock(); try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { continue; } } return 2; }
int sub l3(int p) { while (True) { m.lock(); on_exit m.unlock(); try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { break; } } return 2; }
int sub l4(int p) { m.lock(); on_exit m.unlock(); for (D d("d", p); True;) { return 1; } return 2; }
int sub l5(int p) { m.lock(); on_exit m.unlock(); for (D d("d", p); True;) { break; } return 2; }
int sub l6(int p) { m.lock(); on_exit m.unlock(); int i = 0; while (*D d = (i ? NOTHING : new D("d", p))) { ++i; break; } return 2; }
# a try statement around it takes the exception
sub t1(int p) { on_exit out("o"); try { try { throw "X", "d", new D("a", p); } catch () { out("c"); } on_exit out("late"); } catch (hash<ExceptionInfo> ex) { out("C" + ex.err); } out("e"); }
sub t2(int p) { on_exit out("o"); try { try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { out("c"); } on_exit out("late"); } catch (hash<ExceptionInfo> ex) { out("C" + ex.err); } out("e"); }
sub t3(int p) { on_exit out("o"); try { try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { return; } } catch (hash<ExceptionInfo> ex) { out("C" + ex.err); } out("e"); }
sub t4(int p) { on_exit out("o"); D k("k"); on_exit { try { throw "X", "d", new D("a", p); } catch (hash<ExceptionInfo> ex) { out("c"); } out("after"); } }

# a return in a handler, and a handler before it raises: the locals of the block are released before the outer handlers run
auto sub r1(int p) { on_exit out("o"); { on_exit thr(p); D x("x"); on_exit { return 7; } } }
auto sub r2(int p) { on_exit out("o"); { on_exit out("m"); { on_exit thr(p); D x("x"); on_exit { return 7; } } } }
auto sub r3(int p) { on_exit out("o"); D y("y"); { on_exit out("m"); D z("z"); { on_exit thr(p); D x("x"); on_exit { return 7; } } } }
auto sub r4(int p) { on_exit out("o"); foreach int i in (1, 2) { on_exit out("m"); { on_exit thr(p); D x("x"); on_exit { return 7; } } } }
auto sub r5(int p) { on_exit out("o"); foreach D i in ((new D("i1"), new D("i2"))) { on_exit out("m"); { on_exit thr(p); D x("x"); on_exit { return 7; } } } }
auto sub r6(int p) { on_exit out("o"); context ({"a": (1, 2)}) { on_exit out("m"); { on_exit thr(p); D x("x"); on_exit { return 7; } } } }
auto sub r7(int p) { on_exit out("o"); try { on_exit out("m"); { on_exit thr(p); D x("x"); on_exit { return 7; } } } catch (hash<ExceptionInfo> ex) { out("c"); } return 1; }
auto sub r8(int p) { on_exit out("o"); on_exit { try { return 7; } catch () { } } on_exit { on_exit thr(p); on_error out("err"); } return 1; }
auto sub r9(int p) { on_exit out("o"); { on_exit thr(p); on_error out("err"); on_exit { D h("h"); return new D("r7"); } D b("b"); } on_exit out("late"); return 1; }
auto sub s1(int p) { on_exit out("o"); { on_exit thr(p); D x("x", p); on_exit { return 7; } } }
auto sub s2(int p) { on_exit out("o"); { on_exit thr(p); on_exit { return 7; } } out("e"); }
auto sub s3(int p) { on_exit out("o"); { on_exit { return 8; } on_exit thr(p); D x("x"); on_exit { return 7; } } }
auto sub s4(int p) { on_exit out("o"); { on_exit thr(p); D x("x"); on_exit { if (p) { return 7; } } on_exit { return 6; } } }
# more handlers that return than the compiler lowers inline
auto sub s5(int p) {
    on_exit out("o");
    {
        on_exit thr(p);
        D x("x");
        on_exit { if (p > 5) { return 1; } }
        on_exit { if (p > 6) { return 2; } }
        on_exit { if (p > 7) { return 3; } }
        on_exit { if (p > 8) { return 4; } }
        on_exit { if (p > 9) { return 5; } }
        on_exit { if (p > 10) { return 6; } }
        on_exit { return 7; }
    }
    return 8;
}

list<auto> calls = (
    ("a1", \a1()), ("a2", \a2()), ("a3", \a3()), ("a4", \a4()), ("a5", \a5()), ("a6", \a6()), ("a7", \a7()), ("a8", \a8()),
    ("a9", \a9()), ("l1", \l1()), ("l2", \l2()), ("l3", \l3()), ("l4", \l4()), ("l5", \l5()), ("l6", \l6()),
    ("t1", \t1()), ("t2", \t2()), ("t3", \t3()), ("t4", \t4()),
    ("r1", \r1()), ("r2", \r2()), ("r3", \r3()), ("r4", \r4()), ("r5", \r5()), ("r6", \r6()), ("r7", \r7()), ("r8", \r8()),
    ("r9", \r9()), ("s1", \s1()), ("s2", \s2()), ("s3", \s3()), ("s4", \s4()), ("s5", \s5()),
);
foreach auto h in (calls) {
    foreach int p in (0, 1) {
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
        string type = v.typeCode() == NT_OBJECT ? "object" : sprintf("%y", v);
        delete v;
        string lock = m.trylock() ? "STILL HELD" : "free";
        m.unlock();
        printf("%s(%d): %s%s %s, lock %s\n", h[0], p, got, e, type, lock);
    }
}
