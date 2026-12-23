#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# An exception of a destructor at the end of a statement or a block leaves the function as well. Prints one line
# per call.

%modern
%disable-all-warnings

our string got;
sub out(string s) { got += s + " "; }
class D {
    private { string n; }
    constructor(string n) { self.n = n; }
    destructor() { got += "~" + n + " "; throw "D" + n; }
}
# the exception's own argument is released when the catch block ends
sub a1() { on_exit out("outer"); try { throw "X", "d", new D("x"); } catch () { out("c"); } on_exit out("late"); out("after"); }
sub a2() { on_exit out("outer"); try { throw "X", "d", new D("x"); } catch (hash<ExceptionInfo> ex) { out("c"); } on_exit out("late"); out("after"); }
# implicit arguments
sub a3() { on_exit out("outer"); auto l = map $1.typeCode(), (new D("x"),); on_exit out("late"); out("after"); }
sub a4() { on_exit out("outer"); auto l = foldl 1, (new D("x"), new D("y")); on_exit out("late"); out("after"); }
sub a5() { on_exit out("outer"); auto l = select (new D("x"), new D("y")), False; on_exit out("late"); out("after"); }
# context
sub a6() { on_exit out("outer"); context ({"a": (new D("x"),)}) { out("b"); } on_exit out("late"); out("after"); }
# foreach
sub a7() { on_exit out("outer"); foreach auto d in ((new D("x"), new D("y"))) { out("b"); } on_exit out("late"); out("after"); }
sub a8() { on_exit out("outer"); auto l = (new D("x"),); foreach auto d in (\l) { d = 1; out("b"); } on_exit out("late"); out("after"); }
# the locals of a block
sub a9() { on_exit out("outer"); { D d("x"); out("b"); } on_exit out("late"); out("after"); }
sub b1() { on_exit out("outer"); { D d("x"); on_exit out("in"); on_error out("err"); } on_exit out("late"); out("after"); }
sub b2() { on_exit out("outer"); { on_exit { D d("x"); } on_error out("err"); } on_exit out("late"); out("after"); }
# a statement's temporaries
sub b3() { on_exit out("outer"); (new D("x")).className(); on_exit out("late"); out("after"); }
list<auto> calls = (("a1", \a1()), ("a2", \a2()), ("a3", \a3()), ("a4", \a4()), ("a5", \a5()), ("a6", \a6()), ("a7", \a7()), ("a8", \a8()),
    ("a9", \a9()), ("b1", \b1()), ("b2", \b2()), ("b3", \b3()));
foreach auto h in (calls) {
    got = "";
    string e = "";
    code c = h[1];
    try { c(); } catch (hash<ExceptionInfo> ex) { *hash<ExceptionInfo> x = ex; while (x) { e += "!" + x.err; x = x.next; } }
    printf("%s: %s%s\n", h[0], got, e);
}
