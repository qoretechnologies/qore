#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# parses that fail, each with a declaration of another kind, and a good parse after them in the same Program: nothing that
# a failed parse added is left. The optional argument selects a source. Prints one line for each source and way.

%modern
%disable-all-warnings
%allow-reparse

const Fail = " int i_fail = nosuch;";
const Second = "int sub good() { return 1; }";
const Opt = PO_NEW_STYLE | PO_STRICT_ARGS;

# name: source of the parse that fails
const Sources = {
    "class": "class M { } our M g;",
    "class or nothing": "class M { } our *M g;",
    "hashdecl": "hashdecl H { int a = 1; } our hash<H> g;",
    "enum": "enum E { A = 1 } our E g;",
    "list": "class M { } our list<M> g;",
    "hash": "class M { } our hash<string, M> g;",
    "nested": "class M { } our hash<string, list<M>> g;",
    "list of hashdecl": "hashdecl H { int a = 1; } our list<hash<H>> g;",
    "softlist": "class M { } our softlist<M> g;",
    "code": "class M { } our code<M (int)> g;",
    "reference": "class M { } our reference<M> g;",
    "typedef": "class M { } typedef MT = M; our MT g;",
    "typedef list": "class M { } typedef MT = list<M>; our MT g;",
    "auto list": "our list<auto> g;",
    "int": "our int g;",
    "value": "class M { } our M g = new M();",
    "constructor": "class M { } our M g();",
    "public": "public class M { } public our M g;",
    "namespace block": "namespace N { class M { } our M g; }",
    "namespace path": "namespace N { class M { } } our N::M g;",
    "thread_local": "class M { } thread_local M g;",
    "two": "class M { } class K { } our M g; our K h; our M j;",
    "constant": "class M { } const X = new M();",
    "constant list": "class M { } const X = (new M(), new M());",
    "constant enum": "enum E { A = 1 } const X = E::A;",
    "function": "class M { } M sub f(M m) { return m; }",
    "function default": "class M { } sub f(*M m, int i = 2) { }",
    "member": "class M { } class C { public { M m; list<M> l; } }",
    "static": "class M { } class C { public { static M m; static list<M> l; } }",
    "static value": "class M { } class C { public { static M m = new M(); } }",
    "base": "class M { } class C inherits M { }",
    "hashdecl member": "hashdecl H { int a = 1; } hashdecl H2 { hash<H> h; list<hash<H>> l; }",
    "method": "class M { } class C { M f(M m) { return m; } static M s() { return new M(); } }",
    "closure": "class M { } our code g = sub (M m) { };",
    "top-level local": "class M { } M loc = new M();",
    "overload": "class M { } int sub old(M m) { return 2; }",
    "overload hashdecl": "hashdecl H { int a = 1; } int sub old(hash<H> h) { return 2; } our hash<H> g;",
    "uses old": "class M inherits OldC { } our M g; our OldC g2; our hash<OldH> g3;",
    "wrong type": "class M { } our M g; our Nosuch h;",
};

int bad = 0;
*string only = ARGV[0];

sub check(string name, bool ok, string text) {
    if (!ok) { ++bad; }
    printf("%s: %s%s\n", name, ok ? "ok" : "NOT OK: ", ok ? "" : text);
}

string sub try_parse(Program p, string src, string label) {
    try {
        p.parse(src, label);
        return "";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# the same sources: how they are parsed
sub row(string name, string src, string how) {
    string n = name + ", " + how;
    if (only && n.find(only) != 0) { return; }
    int po = Opt;
    if (how == "reparse") { po |= PO_ALLOW_REPARSE; }
    if (how == "locked") { po |= PO_LOCKDOWN; }
    if (how == "old style") { po = 0; }
    # a Program is parsed again after a good parse only with this option
    if (how == "committed" || name =~ /old|overload/) { po |= PO_ALLOW_REPARSE; }
    Program p(po);
    string first = "class OldC { } hashdecl OldH { int a = 1; } int sub old() { return 1; } int sub old(int i) { return i; }";
    if (how == "committed" || name =~ /old|overload/) {
        string e = try_parse(p, first, "committed");
        if (e) { check(n, False, "committed: " + e); return; }
    }
    int times = how == "three times" ? 3 : 1;
    for (int i = 0; i < times; ++i) {
        if (how == "pending" && name !~ /^overload/) {
            try {
                p.parsePending(src, "pending");
                p.parseRollback();
            } catch (hash<ExceptionInfo> ex) {
                check(n, False, "pending: " + ex.err);
                return;
            }
        } else if (how == "pending commit") {
            try {
                p.parsePending(src, "pending");
                p.parsePending(Fail, "pending2");
                p.parseCommit();
                check(n, False, "the commit did not fail");
                return;
            } catch (hash<ExceptionInfo> ex) {
            }
        } else if (how == "syntax") {
            if (!try_parse(p, src + " sub bad( {", "failed")) { check(n, False, "no error"); return; }
        } else {
            string e = try_parse(p, src + Fail, "failed");
            if (!e) { check(n, False, "no error"); return; }
        }
    }
    if (how == "again") {
        # the same declarations are possible now
        string e = try_parse(p, src + " int sub good() { return 1; }", "again");
        if (name == "wrong type" || name == "overload" || name == "overload hashdecl") { e = try_parse(p, Second, "second"); }
        if (e) { check(n, False, "again: " + e); return; }
    } else if (how == "lookup") {
        # no code finds the variables of the failed parse any more, by name or by path
        foreach string g in (("g", "::g", "N::g", "h", "j")) {
            foreach string src1 in (("auto sub x() { return " + g + "; }", "sub x() { " + g + " = 1; }", "sub x() { delete " + g + "; }")) {
                string e = try_parse(p, src1, "lookup");
                if (e !~ /^PARSE/ && e !~ /^UNDECLARED/) { check(n, False, "lookup of " + g + ": " + (e ? e : "no error")); return; }
            }
        }
        string e = try_parse(p, Second, "second");
        if (e) { check(n, False, "second: " + e); return; }
        if (p.getGlobalVariable("g") || p.getGlobalVariable("N::g")) { check(n, False, "the variable is found at run time"); return; }
    } else if (how == "other type") {
        string e = try_parse(p, "class Other { public { int o = 3; } } our Other g; int sub good() { g = new Other(); return g.o - 2; }", "second");
        if (e) { check(n, False, "second: " + e); return; }
    } else {
        string e = try_parse(p, Second, "second");
        if (e) { check(n, False, "second: " + e); return; }
    }
    auto v;
    try {
        v = p.callFunction("good");
        if (how == "committed") { v += p.callFunction("old") - 1; }
        *list<auto> vars = p.getGlobalVars().keys();
    } catch (hash<ExceptionInfo> ex) {
        check(n, False, "run: " + ex.err);
        return;
    }
    check(n, v == 1, sprintf("good() returns %y", v));
}

if (only == "names") {
    map printf("%s\n", $1), keys Sources;
    exit(0);
}
foreach hash<auto> i in (Sources.pairIterator()) {
    foreach string how in (("once", "three times", "again", "reparse", "committed", "locked", "old style", "syntax", "pending", "pending commit", "other type", "lookup")) {
        row(i.key, i.value, how);
    }
}
printf("%d bad\n", bad);
