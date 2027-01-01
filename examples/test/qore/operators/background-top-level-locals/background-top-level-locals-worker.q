#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by background-top-level-locals.qtest: starts each expression in a new thread, from the top-level code (TOP) and
# from a function (FN), and prints the values that the called code gets, the top-level local variables that have a
# value in the new thread, and the values of the variables in the starting thread afterwards (qore#9669)

%modern
%no-child-restrictions
%allow-weak-references
class T {
    public { auto x; list<auto> l = (4, 5, 6); hash<auto> h = {"a": 1, "abc": 2}; string s = " aba "; *T o; }
    constructor(auto y) { x = y; }
    auto run(auto y) { rec("run", y); return 1; } auto get(auto y) { return y; }
    static auto srun(auto y) { rec("srun", y); return 1; }
    int w(auto y) { on_exit c.dec(); rec("T::w", y); return 1; }
    static int sw(auto y) { on_exit c.dec(); rec("T::sw", y); return 1; }
    auto cbm(auto y) { return w(y); }
}
list<int> l = (1, 2);
int i = 5; int j = 2; string s = "abc"; hash<auto> h = {"a": {"b": 3}, "k": "a"}; date d = 2026-01-01; auto au = (7, 8); auto n; float f1 = 1.5; number nm = 2.5n;
object t = new T(1); list<int> cap = (3, 4); code usecap = int sub () { return cap[0]; }; int rt = 10; reference<int> rf = \rt;
code cv = int sub () { return 11; }; code cr2 = auto sub (auto x) { return x; };
our Counter c(0); our Mutex m(); our list<auto> log;
code cb = \w(); hash<auto> ho;
# variables with no value despite their types
int gone = 5; delete gone; int unset; string sgone = "abc"; remove sgone; float fgone = 2.5; delete fgone;
sub rec(string who, auto x) {
    hash<auto> vis = {"l": l, "i": i, "j": j, "s": s, "h": h, "d": d, "au": au, "f1": f1, "nm": nm, "t": exists t ? True : NOTHING,
        "cap": cap, "rt": rt, "rf": rf, "cv": exists cv ? True : NOTHING, "cr2": exists cr2 ? True : NOTHING, "ho": exists ho ? True : NOTHING, "cb": exists cb ? True : NOTHING};
    # the value of a function reference is an address
    x = x.typeCode() == NT_HASH ? x - "cb" : x;
    AutoLock al(m); push log, sprintf("%s arg=%y sees=%y", who, x, (map $1.key, vis.pairIterator(), exists $1.value));
}
int sub w(auto x) { on_exit c.dec(); rec("w", x); return 1; }
int sub w2(auto x) { return 1; }
int sub done(auto x) { on_exit c.dec(); rec("done", x instanceof T ? "T" : x); return 1; }
auto sub f(auto x) { rec("f", x); return x; }
int sub asg(auto x) { l = (50, 60); i = 70; rec("asg", x); return x; }
int sub asgl(auto x) { push l, x; s += "q"; rec("asgl", x); return x; }
auto sub gref(reference<auto> r) { return r; }
%disable-warning unassigned-variable
int sub nest2(code f, auto x) { background w(int sub () { f(); return x[1]; }()); return 1; }
int sub nest(auto x) { background w(l[0]); return 1; }
h.cb = \w(); ho = {"o": t};
%enable-warning unassigned-variable
sub reset() { t = new T(1); t.o = new T(2); ho = {"o": t}; log = (); }
sub state(string n) { c.waitForZero(); list<string> o = sort(log); printf("%s\n  %s\n", n, foldl $1 + "\n  " + $2, o);
    printf("  after l=%y i=%y j=%y s=%y h=%y cap=%y rt=%y t=%y\n", l, i, j, s, h - "cb", cap, rt, (t.x, t.l, t.h, t.s, t.o.x)); }

# 0
reset(); c.inc();
background w(l[0]);
state("TOP 0");
sub fn0() { background w(l[0]); }
reset(); c.inc();
fn0();
state("FN 0");

# 1
reset(); c.inc();
background w(l);
state("TOP 1");
sub fn1() { background w(l); }
reset(); c.inc();
fn1();
state("FN 1");

# 2
reset(); c.inc();
background w(i + 1);
state("TOP 2");
sub fn2() { background w(i + 1); }
reset(); c.inc();
fn2();
state("FN 2");

# 3
reset(); c.inc();
background w(i + i * i);
state("TOP 3");
sub fn3() { background w(i + i * i); }
reset(); c.inc();
fn3();
state("FN 3");

# 4
reset(); c.inc();
background w(i < j);
state("TOP 4");
sub fn4() { background w(i < j); }
reset(); c.inc();
fn4();
state("FN 4");

# 5
reset(); c.inc();
background w(i < j ? i : j);
state("TOP 5");
sub fn5() { background w(i < j ? i : j); }
reset(); c.inc();
fn5();
state("FN 5");

# 6
reset(); c.inc();
background w(i == 5 && j > 1);
state("TOP 6");
sub fn6() { background w(i == 5 && j > 1); }
reset(); c.inc();
fn6();
state("FN 6");

# 7
reset(); c.inc();
background w(!i);
state("TOP 7");
sub fn7() { background w(!i); }
reset(); c.inc();
fn7();
state("FN 7");

# 8
reset(); c.inc();
background w(-i);
state("TOP 8");
sub fn8() { background w(-i); }
reset(); c.inc();
fn8();
state("FN 8");

# 9
reset(); c.inc();
background w(s + s);
state("TOP 9");
sub fn9() { background w(s + s); }
reset(); c.inc();
fn9();
state("FN 9");

# 10
reset(); c.inc();
background w(s + i + "-" + j);
state("TOP 10");
sub fn10() { background w(s + i + "-" + j); }
reset(); c.inc();
fn10();
state("FN 10");

# 11
reset(); c.inc();
background w(h.a.b);
state("TOP 11");
sub fn11() { background w(h.a.b); }
reset(); c.inc();
fn11();
state("FN 11");

# 12
reset(); c.inc();
background w(h{h.k});
state("TOP 12");
sub fn12() { background w(h{h.k}); }
reset(); c.inc();
fn12();
state("FN 12");

# 13
reset(); c.inc();
background w(h.k);
state("TOP 13");
sub fn13() { background w(h.k); }
reset(); c.inc();
fn13();
state("FN 13");

# 14
reset(); c.inc();
background w(h{"a", "k"});
state("TOP 14");
sub fn14() { background w(h{"a", "k"}); }
reset(); c.inc();
fn14();
state("FN 14");

# 15
reset(); c.inc();
background w(l[i - 5]);
state("TOP 15");
sub fn15() { background w(l[i - 5]); }
reset(); c.inc();
fn15();
state("FN 15");

# 16
reset(); c.inc();
background w(l[0..1]);
state("TOP 16");
sub fn16() { background w(l[0..1]); }
reset(); c.inc();
fn16();
state("FN 16");

# 17
reset(); c.inc();
background w(l[-1]);
state("TOP 17");
sub fn17() { background w(l[-1]); }
reset(); c.inc();
fn17();
state("FN 17");

# 18
reset(); c.inc();
background w(au[1] ?? i);
state("TOP 18");
sub fn18() { background w(au[1] ?? i); }
reset(); c.inc();
fn18();
state("FN 18");

# 19
reset(); c.inc();
background w(n ?? i);
state("TOP 19");
sub fn19() { background w(n ?? i); }
reset(); c.inc();
fn19();
state("FN 19");

# 20
reset(); c.inc();
background w(n ?* i);
state("TOP 20");
sub fn20() { background w(n ?* i); }
reset(); c.inc();
fn20();
state("FN 20");

# 21
reset(); c.inc();
background w((map $1 + i, l));
state("TOP 21");
sub fn21() { background w((map $1 + i, l)); }
reset(); c.inc();
fn21();
state("FN 21");

# 22
reset(); c.inc();
background w((map $1 * j, l, $1 < i));
state("TOP 22");
sub fn22() { background w((map $1 * j, l, $1 < i)); }
reset(); c.inc();
fn22();
state("FN 22");

# 23
reset(); c.inc();
background w((map {$1.toString(): i}, l));
state("TOP 23");
sub fn23() { background w((map {$1.toString(): i}, l)); }
reset(); c.inc();
fn23();
state("FN 23");

# 24
reset(); c.inc();
background w((select l, $1 < i));
state("TOP 24");
sub fn24() { background w((select l, $1 < i)); }
reset(); c.inc();
fn24();
state("FN 24");

# 25
reset(); c.inc();
background w((foldl $1 + $2 + i, l));
state("TOP 25");
sub fn25() { background w((foldl $1 + $2 + i, l)); }
reset(); c.inc();
fn25();
state("FN 25");

# 26
reset(); c.inc();
background w((foldr $1 + $2, l));
state("TOP 26");
sub fn26() { background w((foldr $1 + $2, l)); }
reset(); c.inc();
fn26();
state("FN 26");

# 27
reset(); c.inc();
background w((map (map $1 + i, l), l));
state("TOP 27");
sub fn27() { background w((map (map $1 + i, l), l)); }
reset(); c.inc();
fn27();
state("FN 27");

# 28
reset(); c.inc();
background w((map l[$1 - 1], l));
state("TOP 28");
sub fn28() { background w((map l[$1 - 1], l)); }
reset(); c.inc();
fn28();
state("FN 28");

# 29
reset(); c.inc();
background w((map h.a.b, l));
state("TOP 29");
sub fn29() { background w((map h.a.b, l)); }
reset(); c.inc();
fn29();
state("FN 29");

# 30
reset(); c.inc();
background w((map s.size(), l));
state("TOP 30");
sub fn30() { background w((map s.size(), l)); }
reset(); c.inc();
fn30();
state("FN 30");

# 31
reset(); c.inc();
background w((map l.size(), l));
state("TOP 31");
sub fn31() { background w((map l.size(), l)); }
reset(); c.inc();
fn31();
state("FN 31");

# 32
reset(); c.inc();
background w(new hash<string, int>({"q": i}));
state("TOP 32");
sub fn32() { background w(new hash<string, int>({"q": i})); }
reset(); c.inc();
fn32();
state("FN 32");

# 33
reset(); c.inc();
background w(new list<int>(i));
state("TOP 33");
sub fn33() { background w(new list<int>(i)); }
reset(); c.inc();
fn33();
state("FN 33");

# 34
reset(); c.inc();
background w((new T(i)).x);
state("TOP 34");
sub fn34() { background w((new T(i)).x); }
reset(); c.inc();
fn34();
state("FN 34");

# 35
reset(); c.inc();
background w({"z": i, "y": (l[1], s)});
state("TOP 35");
sub fn35() { background w({"z": i, "y": (l[1], s)}); }
reset(); c.inc();
fn35();
state("FN 35");

# 36
reset(); c.inc();
background w({s: i});
state("TOP 36");
sub fn36() { background w({s: i}); }
reset(); c.inc();
fn36();
state("FN 36");

# 37
reset(); c.inc();
background w((i, j, s));
state("TOP 37");
sub fn37() { background w((i, j, s)); }
reset(); c.inc();
fn37();
state("FN 37");

# 38
reset(); c.inc();
background w({"p": 1} + h);
state("TOP 38");
sub fn38() { background w({"p": 1} + h); }
reset(); c.inc();
fn38();
state("FN 38");

# 39
reset(); c.inc();
background w(l + i);
state("TOP 39");
sub fn39() { background w(l + i); }
reset(); c.inc();
fn39();
state("FN 39");

# 40
reset(); c.inc();
background w(l + l);
state("TOP 40");
sub fn40() { background w(l + l); }
reset(); c.inc();
fn40();
state("FN 40");

# 41
reset(); c.inc();
background w(exists h.a && l[0] == 1);
state("TOP 41");
sub fn41() { background w(exists h.a && l[0] == 1); }
reset(); c.inc();
fn41();
state("FN 41");

# 42
reset(); c.inc();
background w(s =~ /b/);
state("TOP 42");
sub fn42() { background w(s =~ /b/); }
reset(); c.inc();
fn42();
state("FN 42");

# 43
reset(); c.inc();
background w((s =~ x/(b)/));
state("TOP 43");
sub fn43() { background w((s =~ x/(b)/)); }
reset(); c.inc();
fn43();
state("FN 43");

# 44
reset(); c.inc();
background w(s =~ /c$/ || i);
state("TOP 44");
sub fn44() { background w(s =~ /c$/ || i); }
reset(); c.inc();
fn44();
state("FN 44");

# 45
reset(); c.inc();
background w(l.size());
state("TOP 45");
sub fn45() { background w(l.size()); }
reset(); c.inc();
fn45();
state("FN 45");

# 46
reset(); c.inc();
background w(s.size());
state("TOP 46");
sub fn46() { background w(s.size()); }
reset(); c.inc();
fn46();
state("FN 46");

# 47
reset(); c.inc();
background w(s.upr());
state("TOP 47");
sub fn47() { background w(s.upr()); }
reset(); c.inc();
fn47();
state("FN 47");

# 48
reset(); c.inc();
background w(elements l);
state("TOP 48");
sub fn48() { background w(elements l); }
reset(); c.inc();
fn48();
state("FN 48");

# 49
reset(); c.inc();
background w(keys h);
state("TOP 49");
sub fn49() { background w(keys h); }
reset(); c.inc();
fn49();
state("FN 49");

# 50
reset(); c.inc();
background w(t instanceof T);
state("TOP 50");
sub fn50() { background w(t instanceof T); }
reset(); c.inc();
fn50();
state("FN 50");

# 51
reset(); c.inc();
background w(cast<list<int>>(l));
state("TOP 51");
sub fn51() { background w(cast<list<int>>(l)); }
reset(); c.inc();
fn51();
state("FN 51");

# 52
reset(); c.inc();
background w(cast<T>(t).x);
state("TOP 52");
sub fn52() { background w(cast<T>(t).x); }
reset(); c.inc();
fn52();
state("FN 52");

# 53
reset(); c.inc();
background w(cap[0]);
state("TOP 53");
sub fn53() { background w(cap[0]); }
reset(); c.inc();
fn53();
state("FN 53");

# 54
reset(); c.inc();
background w(cap);
state("TOP 54");
sub fn54() { background w(cap); }
reset(); c.inc();
fn54();
state("FN 54");

# 55
reset(); c.inc();
background w(rf + 1);
state("TOP 55");
sub fn55() { background w(rf + 1); }
reset(); c.inc();
fn55();
state("FN 55");

# 56
reset(); c.inc();
background w(rf);
state("TOP 56");
sub fn56() { background w(rf); }
reset(); c.inc();
fn56();
state("FN 56");

# 57
reset(); c.inc();
background w(sprintf("%d %s", i, s));
state("TOP 57");
sub fn57() { background w(sprintf("%d %s", i, s)); }
reset(); c.inc();
fn57();
state("FN 57");

# 58
reset(); c.inc();
background w(cv());
state("TOP 58");
sub fn58() { background w(cv()); }
reset(); c.inc();
fn58();
state("FN 58");

# 59
reset(); c.inc();
background w(cr2(i + 1));
state("TOP 59");
sub fn59() { background w(cr2(i + 1)); }
reset(); c.inc();
fn59();
state("FN 59");

# 60
reset(); c.inc();
background w(d + 1D);
state("TOP 60");
sub fn60() { background w(d + 1D); }
reset(); c.inc();
fn60();
state("FN 60");

# 61
reset(); c.inc();
background w(f1 * 2);
state("TOP 61");
sub fn61() { background w(f1 * 2); }
reset(); c.inc();
fn61();
state("FN 61");

# 62
reset(); c.inc();
background w(f1 * i);
state("TOP 62");
sub fn62() { background w(f1 * i); }
reset(); c.inc();
fn62();
state("FN 62");

# 63
reset(); c.inc();
background w(nm + i);
state("TOP 63");
sub fn63() { background w(nm + i); }
reset(); c.inc();
fn63();
state("FN 63");

# 64
reset(); c.inc();
background w(nm);
state("TOP 64");
sub fn64() { background w(nm); }
reset(); c.inc();
fn64();
state("FN 64");

# 65
reset(); c.inc();
background w(i | 8);
state("TOP 65");
sub fn65() { background w(i | 8); }
reset(); c.inc();
fn65();
state("FN 65");

# 66
reset(); c.inc();
background w(i & 4);
state("TOP 66");
sub fn66() { background w(i & 4); }
reset(); c.inc();
fn66();
state("FN 66");

# 67
reset(); c.inc();
background w(i << j);
state("TOP 67");
sub fn67() { background w(i << j); }
reset(); c.inc();
fn67();
state("FN 67");

# 68
reset(); c.inc();
background w(i % 3);
state("TOP 68");
sub fn68() { background w(i % 3); }
reset(); c.inc();
fn68();
state("FN 68");

# 69
reset(); c.inc();
background w(i / 2);
state("TOP 69");
sub fn69() { background w(i / 2); }
reset(); c.inc();
fn69();
state("FN 69");

# 70
reset(); c.inc();
background w(i <=> j);
state("TOP 70");
sub fn70() { background w(i <=> j); }
reset(); c.inc();
fn70();
state("FN 70");

# 71
reset(); c.inc();
background w(s < s);
state("TOP 71");
sub fn71() { background w(s < s); }
reset(); c.inc();
fn71();
state("FN 71");

# 72
reset(); c.inc();
background w(i != j);
state("TOP 72");
sub fn72() { background w(i != j); }
reset(); c.inc();
fn72();
state("FN 72");

# 73
reset(); c.inc();
background w(i >= j);
state("TOP 73");
sub fn73() { background w(i >= j); }
reset(); c.inc();
fn73();
state("FN 73");

# 74
reset(); c.inc();
background w(h.a.b + l[0]);
state("TOP 74");
sub fn74() { background w(h.a.b + l[0]); }
reset(); c.inc();
fn74();
state("FN 74");

# 75
reset(); c.inc();
background w(inlist(i, l));
state("TOP 75");
sub fn75() { background w(inlist(i, l)); }
reset(); c.inc();
fn75();
state("FN 75");

# 76
reset(); c.inc();
background w(t.x);
state("TOP 76");
sub fn76() { background w(t.x); }
reset(); c.inc();
fn76();
state("FN 76");

# 77
reset(); c.inc();
background w(t.x + i);
state("TOP 77");
sub fn77() { background w(t.x + i); }
reset(); c.inc();
fn77();
state("FN 77");

# 78
reset(); c.inc();
background w(t.get(i));
state("TOP 78");
sub fn78() { background w(t.get(i)); }
reset(); c.inc();
fn78();
state("FN 78");

# 79
reset(); c.inc();
background w(t.l[0]);
state("TOP 79");
sub fn79() { background w(t.l[0]); }
reset(); c.inc();
fn79();
state("FN 79");

# 80
reset(); c.inc();
background w(t.h.a);
state("TOP 80");
sub fn80() { background w(t.h.a); }
reset(); c.inc();
fn80();
state("FN 80");

# 81
reset(); c.inc();
background done(t.run(i + 1));
state("TOP 81");
sub fn81() { background done(t.run(i + 1)); }
reset(); c.inc();
fn81();
state("FN 81");

# 82
reset(); c.inc();
background done(f(l[0]));
state("TOP 82");
sub fn82() { background done(f(l[0])); }
reset(); c.inc();
fn82();
state("FN 82");

# 83
reset(); c.inc();
background done(f(f(i + 1)));
state("TOP 83");
sub fn83() { background done(f(f(i + 1))); }
reset(); c.inc();
fn83();
state("FN 83");

# 84
reset(); c.inc();
background done(T::srun(l[1]));
state("TOP 84");
sub fn84() { background done(T::srun(l[1])); }
reset(); c.inc();
fn84();
state("FN 84");

# 85
reset(); c.inc();
background t.w(l[0]);
state("TOP 85");
sub fn85() { background t.w(l[0]); }
reset(); c.inc();
fn85();
state("FN 85");

# 86
reset(); c.inc();
background t.w(i);
state("TOP 86");
sub fn86() { background t.w(i); }
reset(); c.inc();
fn86();
state("FN 86");

# 87
reset(); c.inc();
background t.w(t.x + 1);
state("TOP 87");
sub fn87() { background t.w(t.x + 1); }
reset(); c.inc();
fn87();
state("FN 87");

# 88
reset(); c.inc();
background h.cb(l[0]);
state("TOP 88");
sub fn88() { background h.cb(l[0]); }
reset(); c.inc();
fn88();
state("FN 88");

# 89
reset(); c.inc();
background ho.o.w(i + 1);
state("TOP 89");
sub fn89() { background ho.o.w(i + 1); }
reset(); c.inc();
fn89();
state("FN 89");

# 90
reset(); c.inc();
background T::sw(l[0]);
state("TOP 90");
sub fn90() { background T::sw(l[0]); }
reset(); c.inc();
fn90();
state("FN 90");

# 91
reset(); c.inc();
background cb(l[0]);
state("TOP 91");
sub fn91() { background cb(l[0]); }
reset(); c.inc();
fn91();
state("FN 91");

# 92
reset(); c.inc();
background cb(i);
state("TOP 92");
sub fn92() { background cb(i); }
reset(); c.inc();
fn92();
state("FN 92");

# 93
reset(); c.inc();
background t.cbm(i + 1);
state("TOP 93");
sub fn93() { background t.cbm(i + 1); }
reset(); c.inc();
fn93();
state("FN 93");

# 94
reset(); c.inc();
background (\t.w())(i + 1);
state("TOP 94");
sub fn94() { background (\t.w())(i + 1); }
reset(); c.inc();
fn94();
state("FN 94");

# 95
reset(); c.inc();
background (\w())(i + 1);
state("TOP 95");
sub fn95() { background (\w())(i + 1); }
reset(); c.inc();
fn95();
state("FN 95");

# 96
reset(); c.inc();
background {"a": w(i)};
state("TOP 96");
sub fn96() { background {"a": w(i)}; }
reset(); c.inc();
fn96();
state("FN 96");

# 97
reset(); c.inc();
background (True ? w(i) : l);
state("TOP 97");
sub fn97() { background (True ? w(i) : l); }
reset(); c.inc();
fn97();
state("FN 97");

# 98
reset(); c.inc();
background (map w($1 + i), l[0]);
state("TOP 98");
sub fn98() { background (map w($1 + i), l[0]); }
reset(); c.inc();
fn98();
state("FN 98");

# 99
reset(); c.inc();
background done(t.x = i);
state("TOP 99");
sub fn99() { background done(t.x = i); }
reset(); c.inc();
fn99();
state("FN 99");

# 100
reset(); c.inc();
background done(t.x += i);
state("TOP 100");
sub fn100() { background done(t.x += i); }
reset(); c.inc();
fn100();
state("FN 100");

# 101
reset(); c.inc();
background done(t.x++);
state("TOP 101");
sub fn101() { background done(t.x++); }
reset(); c.inc();
fn101();
state("FN 101");

# 102
reset(); c.inc();
background done(++t.x);
state("TOP 102");
sub fn102() { background done(++t.x); }
reset(); c.inc();
fn102();
state("FN 102");

# 103
reset(); c.inc();
background done(t.l += i);
state("TOP 103");
sub fn103() { background done(t.l += i); }
reset(); c.inc();
fn103();
state("FN 103");

# 104
reset(); c.inc();
background done((push t.l, i));
state("TOP 104");
sub fn104() { background done((push t.l, i)); }
reset(); c.inc();
fn104();
state("FN 104");

# 105
reset(); c.inc();
background done(t.h.z = i);
state("TOP 105");
sub fn105() { background done(t.h.z = i); }
reset(); c.inc();
fn105();
state("FN 105");

# 106
reset(); c.inc();
background done(t.h{s} = l[0]);
state("TOP 106");
sub fn106() { background done(t.h{s} = l[0]); }
reset(); c.inc();
fn106();
state("FN 106");

# 107
reset(); c.inc();
background done(t.h{s} += i);
state("TOP 107");
sub fn107() { background done(t.h{s} += i); }
reset(); c.inc();
fn107();
state("FN 107");

# 108
reset(); c.inc();
background done(t.l[i - 5] = j);
state("TOP 108");
sub fn108() { background done(t.l[i - 5] = j); }
reset(); c.inc();
fn108();
state("FN 108");

# 109
reset(); c.inc();
background done(t.l[0] += i);
state("TOP 109");
sub fn109() { background done(t.l[0] += i); }
reset(); c.inc();
fn109();
state("FN 109");

# 110
reset(); c.inc();
background done(remove t.h.a);
state("TOP 110");
sub fn110() { background done(remove t.h.a); }
reset(); c.inc();
fn110();
state("FN 110");

# 111
reset(); c.inc();
background done((delete t.h.a));
state("TOP 111");
sub fn111() { background done((delete t.h.a)); }
reset(); c.inc();
fn111();
state("FN 111");

# 112
reset(); c.inc();
background done((splice t.l, 0, 1));
state("TOP 112");
sub fn112() { background done((splice t.l, 0, 1)); }
reset(); c.inc();
fn112();
state("FN 112");

# 113
reset(); c.inc();
background done((extract t.l, 0, 1));
state("TOP 113");
sub fn113() { background done((extract t.l, 0, 1)); }
reset(); c.inc();
fn113();
state("FN 113");

# 114
reset(); c.inc();
background done((trim t.s));
state("TOP 114");
sub fn114() { background done((trim t.s)); }
reset(); c.inc();
fn114();
state("FN 114");

# 115
reset(); c.inc();
background done((t.s =~ s/a/b/));
state("TOP 115");
sub fn115() { background done((t.s =~ s/a/b/)); }
reset(); c.inc();
fn115();
state("FN 115");

# 116
reset(); c.inc();
background done((t.s =~ tr/a/b/));
state("TOP 116");
sub fn116() { background done((t.s =~ tr/a/b/)); }
reset(); c.inc();
fn116();
state("FN 116");

# 117
reset(); c.inc();
background done(pop t.l);
state("TOP 117");
sub fn117() { background done(pop t.l); }
reset(); c.inc();
fn117();
state("FN 117");

# 118
reset(); c.inc();
background done(shift t.l);
state("TOP 118");
sub fn118() { background done(shift t.l); }
reset(); c.inc();
fn118();
state("FN 118");

# 119
reset(); c.inc();
background done((unshift t.l, i));
state("TOP 119");
sub fn119() { background done((unshift t.l, i)); }
reset(); c.inc();
fn119();
state("FN 119");

# 120
reset(); c.inc();
background done(t.x -= i);
state("TOP 120");
sub fn120() { background done(t.x -= i); }
reset(); c.inc();
fn120();
state("FN 120");

# 121
reset(); c.inc();
background done(t.x *= i);
state("TOP 121");
sub fn121() { background done(t.x *= i); }
reset(); c.inc();
fn121();
state("FN 121");

# 122
reset(); c.inc();
background done(t{"x"} = i);
state("TOP 122");
sub fn122() { background done(t{"x"} = i); }
reset(); c.inc();
fn122();
state("FN 122");

# 123
reset(); c.inc();
background done(t.o.x = i);
state("TOP 123");
sub fn123() { background done(t.o.x = i); }
reset(); c.inc();
fn123();
state("FN 123");

# 124
reset(); c.inc();
background done(t.o.x += l[0]);
state("TOP 124");
sub fn124() { background done(t.o.x += l[0]); }
reset(); c.inc();
fn124();
state("FN 124");

# 125
reset(); c.inc();
background nest(l[0]);
state("TOP 125");
sub fn125() { background nest(l[0]); }
reset(); c.inc();
fn125();
state("FN 125");

# 126
reset(); c.inc();
background w2(background w(l[0]));
state("TOP 126");
sub fn126() { background w2(background w(l[0])); }
reset(); c.inc();
fn126();
state("FN 126");

# 127
reset(); c.inc();
background w2(background w(i));
state("TOP 127");
sub fn127() { background w2(background w(i)); }
reset(); c.inc();
fn127();
state("FN 127");

# 128
reset(); c.inc();
background w(asg(i + 1));
state("TOP 128");
sub fn128() { background w(asg(i + 1)); }
reset(); c.inc();
fn128();
state("FN 128");

# 129
reset(); c.inc();
background w(asgl(l[0]));
state("TOP 129");
sub fn129() { background w(asgl(l[0])); }
reset(); c.inc();
fn129();
state("FN 129");

# 130
reset(); c.inc();
background done(new T(i));
state("TOP 130");
sub fn130() { background done(new T(i)); }
reset(); c.inc();
fn130();
state("FN 130");

# 131
reset(); c.inc();
background w((map $1.x, t));
state("TOP 131");
sub fn131() { background w((map $1.x, t)); }
reset(); c.inc();
fn131();
state("FN 131");

# 132
reset(); c.inc();
background w(int sub (int z) { return z + i; }(l[0]));
state("TOP 132");
sub fn132() { background w(int sub (int z) { return z + i; }(l[0])); }
reset(); c.inc();
fn132();
state("FN 132");

# 133
reset(); c.inc();
background w(gref(\l[0]));
state("TOP 133");
sub fn133() { background w(gref(\l[0])); }
reset(); c.inc();
fn133();
state("FN 133");

# 134
reset(); c.inc();
background w(gref(\h.a.b));
state("TOP 134");
sub fn134() { background w(gref(\h.a.b)); }
reset(); c.inc();
fn134();
state("FN 134");

# 135
reset(); c.inc();
background w((find %v in {"id": (4, 5), "v": l} where (%id == i)));
state("TOP 135");
sub fn135() { background w((find %v in {"id": (4, 5), "v": l} where (%id == i))); }
reset(); c.inc();
fn135();
state("FN 135");

# 136
reset(); c.inc();
background w(call_function(auto sub (auto x) { return x + i + j; }, l[1]));
state("TOP 136");
sub fn136() { background w(call_function(auto sub (auto x) { return x + i + j; }, l[1])); }
reset(); c.inc();
fn136();
state("FN 136");

# 137
reset(); c.inc();
background nest2(sub () { rec("inner", i); }, l);
state("TOP 137");
sub fn137() { background nest2(sub () { rec("inner", i); }, l); }
reset(); c.inc();
fn137();
state("FN 137");

# 138
reset(); c.inc();
background w((map int sub (int z) { return z * i; }($1), l));
state("TOP 138");
sub fn138() { background w((map int sub (int z) { return z * i; }($1), l)); }
reset(); c.inc();
fn138();
state("FN 138");

# 139
reset(); c.inc();
background w(({"r": gref(\i), "v": i},));
state("TOP 139");
sub fn139() { background w(({"r": gref(\i), "v": i},)); }
reset(); c.inc();
fn139();
state("FN 139");

# 140
reset(); c.inc();
background w((gone + 1, 1 + gone, gone - 1, gone * 2));
state("TOP 140");
sub fn140() { background w((gone + 1, 1 + gone, gone - 1, gone * 2)); }
reset(); c.inc();
fn140();
state("FN 140");

# 141
reset(); c.inc();
background w((gone + gone, gone - gone, gone * gone, unset + unset, unset + gone));
state("TOP 141");
sub fn141() { background w((gone + gone, gone - gone, gone * gone, unset + unset, unset + gone)); }
reset(); c.inc();
fn141();
state("FN 141");

# 142
reset(); c.inc();
background w((gone == 0, gone < 1, gone > -1, gone <=> 0, -gone, unset == 0));
state("TOP 142");
sub fn142() { background w((gone == 0, gone < 1, gone > -1, gone <=> 0, -gone, unset == 0)); }
reset(); c.inc();
fn142();
state("FN 142");

# 143
reset(); c.inc();
background w((sgone + sgone, sgone + "a", sgone == "", fgone + fgone, fgone + 1, fgone < 1.0));
state("TOP 143");
sub fn143() { background w((sgone + sgone, sgone + "a", sgone == "", fgone + fgone, fgone + 1, fgone < 1.0)); }
reset(); c.inc();
fn143();
state("FN 143");

# 144
reset(); c.inc();
background w((i + j * 2 > 8 ? f1 + f1 : f1 * 2, i / j, i % j, i << j, -i, f1 / 2, s + s + s, nm + nm));
state("TOP 144");
sub fn144() { background w((i + j * 2 > 8 ? f1 + f1 : f1 * 2, i / j, i % j, i << j, -i, f1 / 2, s + s + s, nm + nm)); }
reset(); c.inc();
fn144();
state("FN 144");

# local variables of a function with no value despite their types
%disable-warning unassigned-variable
sub own() {
    int a; float b; bool e; int g = 5; delete g; softint si; softfloat sf; softbool sb; string t1; int k = 3;
    background w((a + a, b + b, g * g, a, b, e, g, si, sf, sb, t1, k + k));
}
reset(); c.inc();
%enable-warning unassigned-variable
own();
state("OWN no value");

# a variable that a closure captures or a reference is taken to is shared through the closure or the reference
int sub call(code f) { on_exit c.dec(); f(); rec("call", 1); return 1; }
int sub set(reference<int> r, int x) { on_exit c.dec(); r = x; rec("set", x); return 1; }
code setcap = sub () { cap[0] = 99; };
reset(); c.inc();
background call(setcap);
state("SHARED closure variable");
reset(); c.inc();
background call(sub () { cap[1] = i + 90; });
state("SHARED new closure");
reset(); c.inc();
background set(\rt, i + 1);
state("SHARED reference");
