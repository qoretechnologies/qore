#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# parses that fail and that declare global variables implicitly, by their first use: the variables are gone from the
# Program, and those of earlier parses stay with their values. The optional argument selects the rows whose names start
# with it. Prints one line for each row.

%modern
%disable-all-warnings
%no-child-restrictions

# makes the parse fail when its code is initialized
const Fail = " sub fail() { nosuch(); }";
const Namespace = "namespace N { const C = 1; } ";

# name: source of the parse that fails, the variables that it declares implicitly
const Sources = {
    "function": ("sub f() { $v = 1; }", ("v",)),
    "top level": ("$v = 1;", ("v",)),
    "read": ("auto sub f() { return $v; }", ("v",)),
    "method": ("class C { m() { $v = 1; } }", ("v",)),
    "closure": ("sub f() { my $c = sub () { $v = 1; }; }", ("v",)),
    "several": ("sub f() { $v = 1; $w = $v; } sub g() { $v = $x; }", ("v", "w", "x")),
    "new namespace": (Namespace + "sub f() { N::$v = 1; }", ("v", "N::v")),
};

int bad = 0;
*string only = ARGV[0];

bool sub skip(string name) {
    return only && name.find(only) != 0;
}

sub check(string name, auto expected, auto got) {
    bool ok = expected === got;
    if (!ok) { ++bad; }
    printf("%s: %s%s\n", name, ok ? "ok" : "NOT OK: ", ok ? "" : sprintf("expected %y, got %y", expected, got));
}

string sub fails(Program p, string src) {
    try {
        p.parse(src, "failed");
        return "no error";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# returns the names of the variables of the list that the Program has
string sub found(Program p, list<string> names) {
    list<string> rv = ();
    foreach string name in (names) {
        bool exists_var = False;
        p.getGlobalVariable(name, \exists_var);
        if (exists_var) { rv += name; }
    }
    return rv.join(",");
}

# the variables are gone, and the Program can parse other code
sub gone(string name, string src, list<string> names, string how, int po) {
    string n = name + ", " + how;
    if (skip(n)) { return; }
    Program p(po);
    string err = fails(p, src + Fail);
    if (err !~ /^(PARSE|UNDECLARED)-/) { check(n, "a parse error", err); return; }
    string left = found(p, names);
    if (left) { check(n, "", left); return; }
    p.parse("sub good() { }", "second");
    check(n, "", found(p, names));
}

# a variable that an earlier parse declared implicitly stays with its value
sub kept() {
    if (skip("kept")) { return; }
    Program p(PO_ALLOW_REPARSE);
    p.parse(Namespace + "sub set() { $v = 5; N::$v = 6; } auto sub get() { return $v + N::$v; }", "first");
    p.callFunction("set");
    check("kept, error", "PARSE-EXCEPTION", fails(p, "sub f() { $v = 1; N::$v = 1; $w = 1; N::$w = 1; }" + Fail));
    check("kept, value", 11, p.callFunction("get"));
    check("kept, new", "", found(p, ("w", "N::w")));
    # the variable is still found by other code
    p.parse("auto sub get2() { return $v + N::$v; }", "third");
    check("kept, later code", 11, p.callFunction("get2"));
}

# a variable that only a closure in a constant declares, which is initialized at the end of the commit, stays with its
# value after a parse that fails, a rollback and an expression that fails
sub deferred(string how, int po) {
    string n = "closure in a constant, " + how;
    if (skip(n)) { return; }
    Program p(po);
    p.parse("const X = auto sub () { $v = $v + 1; return $v; }; auto sub count() { my $c = X; return $c(); }", "first");
    check(n + ", before", 1, p.callFunction("count"));
    string err = "no error";
    try {
        switch (how) {
            case "failed parse": p.parse("sub f() { $w = 1; }" + Fail, "failed"); break;
            case "rollback": p.parsePending("sub f() { $w = 1; }", "pending"); p.parseRollback(); err = "none"; break;
            default: Expression e(p, "nosuch()", "failed"); break;
        }
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    check(n + ", error", how == "rollback" ? "none" : "PARSE-EXCEPTION", err);
    check(n + ", value", 2, p.callFunction("count"));
    check(n + ", found", "v", found(p, ("v", "w")));
}

# a variable that must be declared is an error in each parse
sub undeclared() {
    if (skip("undeclared")) { return; }
    Program p(PO_ALLOW_REPARSE | PO_REQUIRE_OUR);
    check("undeclared, first", "UNDECLARED-GLOBAL-VARIABLE", fails(p, "sub f() { $v = 1; }"));
    check("undeclared, second", "UNDECLARED-GLOBAL-VARIABLE", fails(p, "sub f() { $v = 1; }"));
}

foreach hash<auto> i in (Sources.pairIterator()) {
    gone(i.key, i.value[0], i.value[1], "reparse", PO_ALLOW_REPARSE);
    gone(i.key, i.value[0], i.value[1], "once", 0);
}
kept();
deferred("failed parse", PO_ALLOW_REPARSE);
deferred("rollback", PO_ALLOW_REPARSE);
deferred("failed expression", PO_ALLOW_REPARSE);
deferred("failed expression without another parse", 0);
undeclared();
printf("%d bad\n", bad);
