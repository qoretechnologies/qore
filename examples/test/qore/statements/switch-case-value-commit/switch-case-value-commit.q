#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# switch cases that use a constant whose value is computed when the parse is committed; run by
# switch-case-value-commit.qtest

%modern

our list<string> Log;

int sub note() {
    Log += "note";
    return 7;
}

string sub name() {
    Log += "name";
    return "a longer name";
}

enum Color : int { Red = 1, Green = 2, Blue = 3, }

Color sub blue() {
    return Color::Blue;
}

int sub zero() {
    return 0;
}

const Num = note();
const Str = name();
const Col = blue();
const Zero = zero();

# switch statements of this script: they match the values of the constants in every mode and compiled
string sub plain(auto v) {
    switch (v) {
        case 1: return "one";
        case Num: return "num";
        case Num + 1: return "next";
        case Str: return "str";
        case Col: return "col";
        default: return "none";
    }
}

string sub typed_int(int v) {
    switch (v) {
        case 1: return "one";
        case Num: return "num";
        case Num + 1: return "next";
    }
    return "none";
}

string sub typed_string(string v) {
    switch (v) {
        case "one": return "one";
        case Str: return "str";
        case Str + "!": return "next";
    }
    return "none";
}

string sub operators(auto v) {
    switch (v) {
        case < Zero: return "negative";
        case == Num: return "num";
        case >= Num + 3: return "large";
        case > Num: return "larger";
        case <= Num: return "small";
    }
    return "none";
}

string sub color(Color v) {
    switch (v) {
        case Color::Red: return "red";
        case Color::Green: return "green";
        case Col: return "col";
    }
    return "none";
}

# a class of this script that is imported in the Programs of the checks and parses code in them
class Box {
    private {
        int i = 7;
    }

    static nothing parse_in(Program p, string source) {
        p.parse(source, "code");
    }
}

# parses the code from a method of Box in a Program that has Box; returns the result as check() does
string sub check_from_method(string source) {
    Program p(PO_NEW_STYLE);
    p.importClass("Box");
    string rv;
    try {
        Box::parse_in(p, source);
        rv = "parsed";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    try {
        rv += sprintf(", %y", p.callFunction("get"));
    } catch (hash<ExceptionInfo> ex) {
        rv += ", " + ex.err;
    }
    return rv;
}

# parses the code in a Program that has note() and name() and returns the number of their calls in the parse, the
# result of get(), and the number of calls after it
string sub check(string source, *string get_error) {
    Log = ();
    Program p(PO_NEW_STYLE);
    p.importFunction("note");
    p.importFunction("name");
    string rv;
    try {
        p.parse(source, "code");
        rv = "parsed";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    rv += sprintf(", %d", Log.size());
    if (get_error || rv =~ /^parsed/) {
        try {
            rv += sprintf(", %y", p.callFunction("get"));
        } catch (hash<ExceptionInfo> ex) {
            rv += ", " + ex.err;
        }
        rv += sprintf(", %d", Log.size());
    }
    return rv;
}

string sub warning(string source) {
    Program p(PO_NEW_STYLE);
    *hash<ExceptionInfo> w = p.parse(source, "code", WARN_NONEXHAUSTIVE_SWITCH);
    return w ? sprintf("%s: %s", w.err, (w.desc =~ x/\(([^)]*)\)/)[0]) : "none";
}

const Num0 = "const C = note(); ";
const Enum0 = "enum E : int { A = 1, B = 2, D = 3, } E sub pick() { return E::B; } const C = pick(); ";
# an error that is found after the switch statements have been initialized
const Refused = " sub bad() { no_such_function(); }";
# a class with a case that needs the private access of its own class
const OwnClass = "class K { private { int i = 7; } static K make() { return new K(); } "
    "static int t(auto v) { switch (v) { case (1, make().i): return 1; } return 0; } } "
    "auto sub get() { return (K::t((1, 7)), K::t(8)); }";
# the same access in a case outside of a class
const NoClass = "auto sub box() { return new Box(); } int sub t(auto v) { switch (v) { case (1, box().i): return 1; } "
    "return 0; } auto sub get() { return t((1, 7)); }";
const Kinds = {
    "plain": Num0 + "int sub t(auto v) { switch (v) { case C: return 1; } return 0; } "
        "auto sub get() { return (t(7), t(8)); }",
    "operator": Num0 + "int sub t(auto v) { switch (v) { case > C: return 1; } return 0; } "
        "auto sub get() { return (t(7), t(8)); }",
    "string": "const C = name(); int sub t(auto v) { switch (v) { case C: return 1; } return 0; } "
        "auto sub get() { return (t(\"a longer name\"), t(\"a\")); }",
    "expression": Num0 + "int sub t(auto v) { switch (v) { case C + 1: return 1; } return 0; } "
        "auto sub get() { return (t(7), t(8)); }",
    "converted": "hashdecl H { int x = note(); int y = 1; } const list<hash<H>> C = ({\"y\": 2},); "
        "int sub t(auto v) { switch (v) { case C[0].x: return 1; } return 0; } "
        "auto sub get() { return (t(7), t(8)); }",
    # a cast to a hashdecl with a member that the value does not set: its initial value is computed with the case value
    "cast": "hashdecl H { int x = note(); int y = 1; } int sub t(auto v) { switch (v) { "
        "case (1, cast<hash<H>>({\"y\": 2}).x): return 1; } return 0; } "
        "auto sub get() { return (t((1, 7)), t(8)); }",
    "method": Num0 + "class K { static int t(auto v) { switch (v) { case C: return 1; } return 0; } } "
        "auto sub get() { return (K::t(7), K::t(8)); }",
    "closure": "const F = int sub (auto v) { switch (v) { case C: return 1; } return 0; }; " + Num0
        + "auto sub get() { code f = F; return (f(7), f(8)); }",
    # a static method, a constant of another class and of the class itself, and a member of an enum
    "static method": "class S { static int s() { return note(); } } int sub t(auto v) { switch (v) { "
        "case (1, S::s()): return 1; } return 0; } auto sub get() { return (t((1, 7)), t(8)); }",
    "class constants": "enum E : int { A = 1, B = 2, } class K { const C = note(); } class O { const D = 8; "
        "static int t(auto v) { switch (v) { case K::C: return 1; case D: return 2; case E::A: return 3; } "
        "return 0; } } "
        "auto sub get() { return (O::t(7), O::t(8), O::t(E::A), O::t(9)); }",
    # the initializer of a constant runs the switch before the commit computes the case values
    "initializer": "const A = t(7); " + Num0 + "int sub t(auto v) { switch (v) { case C: return 1; } return 0; } "
        "auto sub get() { return (A, t(8)); }",
    # a case with an operator whose expression runs code: it is evaluated once, also if the initializer
    # of a constant runs the switch before the commit computes the case values
    "once": "const A = u(); "
        "int sub t(auto v) { switch (v) { case == (1, note()): return 1; } return 0; } "
        "int sub u() { return t((1, 7)) + t(8) + t((1, 7)); } auto sub get() { return (A, t((1, 7))); }",
    "threads": "const A = both(); " + Num0
        + "int sub t(auto v) { switch (v) { case C + 1: return 1; } return 0; } "
        "auto sub both() { int c = C; Queue q(); code f = sub () { q.push(t(c + 1)); }; "
        "background f(); background f(); return (q.get(30s), q.get(30s)); } "
        "auto sub get() { return (A, t(7)); }",
};

sub main() {
    printf("plain: %y\n", map plain($1), (1, 7, 8, "a longer name", Color::Blue, 9));
    printf("int: %y\n", map typed_int($1), (1, 7, 8, 9));
    printf("string: %y\n", map typed_string($1), ("one", "a longer name", "a longer name!", "a"));
    printf("operators: %y\n", map operators($1), (-1, 7, 8, 10, 6));
    printf("enum: %y\n", map color($1), (Color::Red, Color::Green, Color::Blue));

    foreach hash<auto> i in (Kinds.pairIterator()) {
        printf("%s: %s\n", i.key, check(i.value));
        # the same code with a parse error in another function
        printf("%s, refused: %s\n", i.key, check(i.value + Refused));
    }
    printf("enum member: %s\n", check(Enum0 + "int sub t(auto v) { switch (v) { case C: return 1; } return 0; } "
        "auto sub get() { return (t(E::B), t(E::A)); }"));

    # the errors are errors of the parse, the code is committed, and a case without a value raises its error again
    printf("error: %s\n", check("int sub f() { return 0; } const C = f(); int sub t(auto v) { switch (v) { "
        "case 10 / C: return 1; } return 0; } auto sub get() { return t(1); }", "get"));
    # the error of a constant is an error of the parse; each read of the constant raises it again, also for the case
    printf("constant fails: %s\n", check("int sub f() { throw \"FAILS\"; } const C = f(); int sub t(auto v) { "
        "switch (v) { case C: return 1; } return 0; } auto sub get() { return (t(7), t(NOTHING)); }", "get"));
    # a case has the access of the class that it is in, not that of the code that parses it
    printf("own class: %s\n", check(OwnClass));
    printf("own class, parsed by another one: %s\n", check_from_method(OwnClass));
    printf("no class, parsed by a class: %s\n", check_from_method(NoClass));
    # a constant value can match a case whose value is computed later: this is no missing return statement
    printf("constant switch value: %s\n", check(Num0 + "int sub t() { switch (7) { case C: return 1; } } "
        "auto sub get() { return t(); }"));
    printf("duplicate: %s\n", check(Num0 + "int sub t(auto v) { switch (v) { case 7: return 1; case C: return 2; } "
        "return 0; } auto sub get() { return t(7); }", "get"));
    printf("two duplicates: %s\n", check(Num0 + "int sub t(auto v) { switch (v) { case C: return 1; "
        "case C + 0: return 2; } return 0; } auto sub get() { return t(7); }", "get"));
    printf("operators, no duplicate: %s\n", check(Num0 + "int sub t(auto v) { switch (v) { case C: return 1; "
        "case == C: return 2; } return 0; } auto sub get() { return t(7); }"));

    # the next parse computes the values of its own cases
    {
        Log = ();
        Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
        p.importFunction("note");
        try {
            p.parse(Kinds.plain + Refused, "code");
        } catch (hash<ExceptionInfo> ex) {
            printf("rollback: %s, %d\n", ex.err, Log.size());
        }
        p.parse(Kinds.operator, "code");
        printf("next parse: %y, %d\n", p.callFunction("get"), Log.size());
    }

    # the warning for the members of an enum that no case handles
    printf("warning: %s\n", warning(Enum0 + "sub t(E v) { switch (v) { case E::A: break; case C: break; } }"));
    printf("no warning: %s\n", warning(Enum0 + "sub t(E v) { switch (v) { case E::A: break; case C: break; "
        "case E::D: break; } }"));
    printf("disabled: %s\n", warning(Enum0 + "\n%disable-warning non-exhaustive-switch\n"
        "sub t(E v) { switch (v) { case C: break; } }\n%enable-warning non-exhaustive-switch\n"));
}

main();
