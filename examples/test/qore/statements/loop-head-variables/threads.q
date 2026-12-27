#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# qore#9916: threads that are cancelled while they wait in the head of a loop, or that end in the body of a loop whose head
# holds a lock; and if statements with a variable in their head. See loop-head-variables.qtest.
%modern
%disable-all-warnings
%no-child-restrictions
our list<string> L = ();

sub out(string s) { L += s; }
class D {
    public { string id; }
    constructor(string i) { id = i; }
    destructor() { out("~" + id); }
}
string sub state(Mutex m) { if (m.trylock()) { return "HELD"; } m.unlock(); return "free"; }
D sub mk(auto n) { return new D("d" + n); }
class Src {
    public { Queue q(); int n = 0; Counter waiting(1); Counter ended(1); }
    # the second call waits until the thread is cancelled
    D next() { if (n++) { waiting.dec(); q.get(); } return mk(n); }
}
sub show(string n) { printf("%s: %s\n", n, (foldl $1 + " " + $2, L) ?? ""); L = (); }
# a thread that waits in the call in the head of the loop is cancelled
sub cancelled(Src s, int form) {
    on_exit s.ended.dec();
    on_exit out("exit");
    try {
        if (form == 0) { while (D v = s.next()) { out("body"); } }
        else if (form == 1) { do { out("body"); } while (D v = s.next()); }
        else if (form == 2) { while (*hash<auto> v = {"o": s.next()}) { out("body"); } }
        else { for (D v = s.next(); ; v = s.next()) { out("body"); } }
        out("after");
    } catch (hash<ExceptionInfo> ex) {
        out("catch " + ex.err);
    }
    out("end");
}
for (int r = 0; r < 3; ++r) {
    foreach int form in (0, 1, 2, 3) {
        Src s();
        int tid = background cancelled(s, form);
        s.waiting.waitForZero();
        cancel_thread(tid, "test");
        s.ended.waitForZero();
        show("cancelled " + form);
    }
}
# a lock is free again, whatever ends the thread
sub locked(Mutex m, int form) {
    on_exit out("exit " + state(m));
    if (form == 0) { while (AutoLock l(m)) { thread_exit; } }
    else if (form == 1) { while (AutoLock l(m)) { while (D v = mk(1)) { throw "X"; } } }
    else if (form == 2) { try { while (AutoLock l(m)) { throw "X"; } } catch () { out(state(m)); } }
    else if (form == 3) { int n = 0; do { if (n++) { thread_exit; } } while (AutoLock l(m)); }
    else { for (AutoLock l(m); ; ) { thread_exit; } }
}
for (int r = 0; r < 3; ++r) {
    foreach int form in (0, 1, 2, 3, 4) {
        Mutex m();
        Counter c(1);
        background sub () { on_exit c.dec(); try { locked(m, form); } catch (hash<ExceptionInfo> ex) { out("thread " + ex.err); } }();
        c.waitForZero();
        out(state(m));
        show("lock " + form);
    }
}
# an if statement with a variable in its head
sub ifs(int n) { if (D v = mk(n)) { if (n > 1) { throw "X"; } out("if"); } out("after"); }
sub ifelse(int n) { if (*D v = n > 5 ? mk(n) : NOTHING) { out("if"); } else { if (n > 1) { throw "X"; } } out("after"); }
sub ifret(int n) { on_exit out("exit"); if (D v = mk(n)) { return; } }

sub iftry(int n) { try { if (D v = mk(n)) { throw "X"; } } catch () { out("catch"); } out("end"); }

for (int r = 0; r < 3; ++r) {
    foreach hash<auto> i in ({"if": \ifs(), "ifelse": \ifelse(), "ifret": \ifret(), "iftry": \iftry()}.pairIterator()) {
        foreach int n in (1, 2) {
            try { i.value(n); } catch (hash<ExceptionInfo> ex) { out("raises " + ex.err); }
            show(i.key + " " + n);
        }
    }
}
