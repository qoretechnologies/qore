#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# block exit handlers that give something back (a lock, a counter, a saved value) and change or read a local on the way;
# each row prints what its caller finds afterwards
# (qore#9848, qore#9875); handler-local-rows.qtest runs it in every execution mode, where its output must be that of the
# AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

our Mutex m();
our Gate g();
our RWLock rw();
our int used = 0;
our int runs = 0;
our hash<auto> tldx = {"group": "old", "sandboxed": True};
thread_local hash<auto> tl;
hashdecl H { int n = 0; *string s; bool done = False; }
class D { public { string n; } constructor(string n1) { n = n1; } destructor() { printf("  ~%s\n", n); } }
sub thr(int x) { if (x) { throw "ERR", "x"; } }
auto sub val(int x) { return x; }
auto sub obj(string s) { return new D(s); }
hash<H> sub mk(int x) { return <H>{"n": x}; }
hash<auto> sub save() { return {"group": tldx.group, "sandboxed": tldx.sandboxed}; }

sub l1(int x) { hash<auto> v = {"n": x}; m.lock(); on_exit { v.n = 9; m.unlock(); ++runs; } thr(x); }
sub l2(int x) { hash<H> v = <H>{"n": x}; m.lock(); on_exit { v.done = True; m.unlock(); ++runs; } thr(x); }
sub l3(int x) { hash<H> v = mk(x); m.lock(); on_error { v.done = True; } on_exit { m.unlock(); ++runs; } thr(x); }
sub l4(int x) { list<int> v = (x, 1); g.enter(); on_exit { v[1] = 2; g.exit(); runs += v[1]; } thr(x); }
sub l5(int x) { auto v = val(x); rw.writeLock(); on_exit { v = val(7); rw.writeUnlock(); runs += v; } thr(x); }
sub l6(int x) { AutoLock al(m); hash<auto> v; on_error { v.err = 1; ++runs; } thr(x); }
sub l7(int x) { hash<auto> v = {"n": x}; m.lock(); on_exit { m.unlock(); ++runs; } { on_exit { v.n += 1; ++runs; } on_error { v.e = 1; ++runs; } thr(x); } }
sub l8(int x) { hash<auto> v = {"n": x}; m.lock(); on_exit { v.n = 1; { on_exit { v.m = v.n + 1; m.unlock(); runs += v.m; } } } thr(x); }
sub l9(int x) { hash<auto> v = {"n": x}; m.lock(); on_exit { v.n = 5; m.unlock(); ++runs; if (v.n == 5) { return; } ++runs; } thr(x); }
sub l10(int x) { hash<auto> v = {"n": x}; m.lock(); on_exit { m.unlock(); ++runs; } on_error { v.n = 3; if (v.n == 3) { throw "ERR2", "y"; } } thr(x); }
sub l11(int x) { int n = x + 1; used += n; m.lock(); on_exit { used -= n; m.unlock(); ++runs; } thr(x); }
sub l12(int x) { hash<auto> v = {"n": x + 1}; used += v.n; on_exit { used -= v.n; ++runs; } thr(x); }
sub l13(int x) { hash<auto> v; v.n = x + 1; used += v.n; on_exit { used -= v.n; v.n = 0; ++runs; } thr(x); }
sub l14(int x) { string s = "k" + x; m.lock(); on_exit { s += "!"; m.unlock(); runs += s.size(); } thr(x); }
sub l15(int x) { hash<auto> v = {"n": x}; m.lock(); on_success { v.n = 1; m.unlock(); ++runs; } on_error { v.n = 2; m.unlock(); runs += 2; } thr(x); }
# saved values
sub s1(int x) { hash<auto> old = save(); tldx.group = "new"; on_exit { tldx.group = old.group; ++runs; } thr(x); }
sub s2(int x) { string old = tldx.group; tldx.group = "new"; on_exit { tldx.group = old; ++runs; } thr(x); }
sub s3(int x) { *string old = tldx.group; bool sb = tldx.sandboxed; tldx.group = "new"; tldx.sandboxed = False; on_exit { tldx.group = old; tldx.sandboxed = sb; ++runs; } thr(x); }
sub s4(int x) { auto old = tldx.group; tldx.group = "new"; on_exit { tldx.group = old; old = NOTHING; ++runs; } thr(x); }
sub s5(int x) { hash<auto> old = tldx; tldx = {"group": "new"}; on_exit { old.restored = 1; tldx = old - "restored"; ++runs; } thr(x); }
sub s6(int x) { *hash<auto> old = tl.ctx; tl.ctx = {"a": x}; on_exit { if (old) { tl.ctx = old; } else { delete tl.ctx; } ++runs; } thr(x); }
sub s7(int x) { bool sb = tldx.sandboxed; if (sb) { ++used; } tldx.sandboxed = False; on_exit { tldx.sandboxed = sb; --used; ++runs; } thr(x); }
sub s8(int x) { hash<auto> old = {"group": tldx.group, "extra": 1}; tldx.group = "new"; on_exit { old.extra = 2; tldx.group = old.group; ++runs; } thr(x); }
sub s9(int x) { int n = used; ++used; on_exit { used = n; ++runs; } on_error { n += 0; } thr(x); }
# objects in locals that a handler assigns
sub o1(int x) { auto v = obj("a"); m.lock(); on_exit { v = obj("b"); m.unlock(); ++runs; } thr(x); }
sub o2(int x) { D v("c"); m.lock(); on_exit { v = new D("d"); m.unlock(); ++runs; } thr(x); }
sub o3(int x) { hash<auto> v = {"o": new D("e")}; on_error { v.o = new D("f"); ++runs; } thr(x); }
sub o4(int x) { auto v; on_error { v = obj("g"); ++runs; } on_exit { runs += v ? 10 : 20; } thr(x); }
# the function goes on
sub c1(int x) { hash<auto> v = {"n": x}; try { m.lock(); on_exit { v.n = 9; m.unlock(); ++runs; } thr(x); } catch () { } used = v.n; }
sub c2(int x) { auto v = val(x); { m.lock(); on_exit { v = val(8); m.unlock(); ++runs; } on_error { ++runs; } } used = v; thr(x); }
sub c3(int x) { hash<auto> v; for (int i = 0; i < 3; ++i) { try { m.lock(); on_exit { v{i} = i; m.unlock(); ++runs; } thr(x); } catch () { continue; } } used = v.size(); }
int sub c4a(int x) { hash<auto> v = {"n": x}; m.lock(); on_exit { v.n = 9; m.unlock(); ++runs; } thr(x); return v.n; }
sub c4(int x) { used = c4a(x); }
sub t1(int x) { Counter c(1); background sub () { on_exit c.dec(); hash<auto> v = {"n": x}; m.lock(); on_exit { v.n = 9; m.unlock(); runs += v.n; } if (x) { thread_exit; } }(); c.waitForZero(); }
class K {
    private { int cnt = 0; hash<auto> saved; }
    k1(int x) { hash<auto> v = {"n": x + 1}; cnt += v.n; on_exit { cnt -= v.n; v.n = 0; ++runs; } thr(x); }
    k2(int x) { hash<H> v = <H>{"n": x}; m.lock(); on_exit { v.done = True; saved = v; m.unlock(); ++runs; } thr(x); }
    static k3(int x) { hash<auto> v; m.lock(); on_exit { v.a.b = 1; m.unlock(); runs += v.a.b; } thr(x); }
    int count() { return cnt + (saved.done ? 100 : 0); }
}
K k();
hash<string, code> f = {
    "l1": \l1(), "l2": \l2(), "l3": \l3(), "l4": \l4(), "l5": \l5(), "l6": \l6(), "l7": \l7(), "l8": \l8(), "l9": \l9(), "l10": \l10(),
    "l11": \l11(), "l12": \l12(), "l13": \l13(), "l14": \l14(), "l15": \l15(), "s1": \s1(), "s2": \s2(), "s3": \s3(), "s4": \s4(), "s5": \s5(),
    "s6": \s6(), "s7": \s7(), "s8": \s8(), "s9": \s9(), "o1": \o1(), "o2": \o2(), "o3": \o3(), "o4": \o4(), "c1": \c1(), "c2": \c2(), "c3": \c3(),
    "c4": \c4(), "t1": \t1(), "k1": \k.k1(), "k2": \k.k2(), "k3": \K::k3(),
};
int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach hash<auto> e in (f.pairIterator()) {
        foreach int x in (0, 5) {
            used = runs = 0;
            tldx = {"group": "old", "sandboxed": True};
            string err = "none";
            code c = e.value;
            try { c(x); } catch (hash<ExceptionInfo> ex) { hash<auto> h = ex; err = ""; while (h) { err += h.err + ";"; h = h.next ?? {}; } }
            bool held = m.trylock() != 0;
            if (held) { m = new Mutex(); } else { m.unlock(); }
            bool gate = g.tryEnter() != 0;
            if (gate) { g = new Gate(); } else { g.exit(); }
            bool wl = rw.writeLockOwner() ? True : False;
            if (rw.tryWriteLock()) { rw = new RWLock(); wl = True; } else { rw.writeUnlock(); }
            printf("%s(%d): %s used %d runs %d lock %s gate %s rw %s old %y %y tl %y cnt %d\n", e.key, x, err, used, runs, held ? "HELD" : "free",
                gate ? "HELD" : "free", wl ? "HELD" : "free", tldx.group, tldx.sandboxed, tl.ctx, k.count());
        }
    }
}
