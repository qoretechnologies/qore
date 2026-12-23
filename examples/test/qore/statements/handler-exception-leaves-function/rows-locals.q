#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# The locals of a block, and those that a handler declares, are released before the handlers of the blocks around
# them run. Prints one line per call.

%modern
%disable-all-warnings

our string got;
class D {
    private { string n; }
    constructor(string n) { self.n = n; }
    destructor() { got += "~" + n + " "; }
}
sub out(string s) { got += s + " "; }
sub thr(int p) { if (p) { throw "T"; } }
sub a1(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); thr(p); } }
sub a2(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); on_error out("err"); thr(p); } }
sub a3(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); on_exit out("in"); thr(p); } }
sub a4(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); on_exit thr(p); } }
sub a5(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); on_error out("err"); on_exit thr(p); } }
sub a6(int p) { D a("a"); on_exit { out("outer"); } on_exit { { D h("h"); on_error out("err"); on_exit thr(p); } } }
sub a7(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); { on_error out("err"); on_exit thr(p); } } }
sub a8(int p) { D a("a"); on_exit { out("outer"); } on_exit { on_error out("err"); on_exit thr(p); D h("h"); } }
sub a9(int p) { D a("a"); on_exit { out("outer"); } on_exit { D h("h"); on_error out("err"); on_exit thr(p); D i("i"); } }
sub b1(int p) { D a("a"); on_exit { out("outer"); } { D h("h"); on_error out("err"); on_exit thr(p); } }
sub b2(int p) { D a("a"); { D h("h"); on_error out("err"); on_exit thr(p); } }
sub b3(int p) { D a("a"); { D h("h"); { D i("i"); on_error out("err"); on_exit thr(p); } } }
sub b4(int p) { D a("a"); on_exit out("outer"); { D h("h"); { D i("i"); on_error out("err"); on_exit thr(p); } } }
sub b5(int p) { D a("a"); on_exit out("outer"); { D h("h"); { on_error out("err"); on_exit thr(p); } } }
sub b6(int p) { D a("a"); { D h("h"); { on_error out("err"); on_exit thr(p); } } }
sub b7(int p) { D a("a"); foreach int i in (1, 2) { D h("h" + i); on_error out("err"); on_exit thr(p); } }
list<auto> calls = (("a1", \a1()), ("a2", \a2()), ("a3", \a3()), ("a4", \a4()), ("a5", \a5()), ("a6", \a6()), ("a7", \a7()), ("a8", \a8()), ("a9", \a9()),
    ("b1", \b1()), ("b2", \b2()), ("b3", \b3()), ("b4", \b4()), ("b5", \b5()), ("b6", \b6()), ("b7", \b7()));
foreach auto h in (calls) {
    foreach int p in (0, 1) {
        got = "";
        string e = "";
        code c = h[1];
        try { c(p); } catch (hash<ExceptionInfo> ex) { e = "!" + ex.err; }
        printf("%s(%d): %s%s\n", h[0], p, got, e);
    }
}
