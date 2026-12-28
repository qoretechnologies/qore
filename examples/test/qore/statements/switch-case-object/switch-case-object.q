#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# prints the results of switch statements, and of parses of case values that name non-static methods; run by
# switch-case-object.qtest

%modern

%requires ./SwitchCaseObject.qm

class Child inherits ScoBase {
    # in the class: static methods of the parent class and of the module's class
    string in_class(auto v) {
        switch (v) {
            case (0, one()): return "one";
            case (0, ScoBase::add(1)): return "three";
            case ScoTwo: return "two";
            case (0, 1 + ScoBase::add(1)): return "four";
        }
        return "none";
    }

    static string in_static(auto v) {
        switch (v) {
            case (0, ScoBase::one()): return "one";
        }
        return "none";
    }
}

string sub outside(auto v) {
    switch (v) {
        case (0, ScoBase::one()): return "one";
        case ScoTwo: return "two";
    }
    return "none";
}

# returns the result of the parse of a case value that creates a closure, which is not called
string sub check_closure(string value) {
    # with PO_REQUIRE_OUR, an unknown variable is a parse error
    Program p(PO_NEW_STYLE | PO_REQUIRE_OUR);
    try {
        p.parse(replace(ClosureClass, "VALUE", value), "code");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "parsed";
}

# returns the result of the parse of a case value in the body given; no object is current while the code is parsed
string sub check(string body, string value) {
    Program p(PO_NEW_STYLE);
    try {
        p.parse(replace(body, "VALUE", value), "code");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /without an object/ ? ", no object"
            : (ex.desc =~ /needs run-time evaluation/ ? ", needs evaluation" : ""));
    }
    return "parsed";
}

# parses a case value in a method and returns the text of the error if the parse gives the text expected
string sub check_text(string value, string expected) {
    Program p(PO_NEW_STYLE);
    try {
        p.parse(replace(Classes, "VALUE", value), "code");
    } catch (hash<ExceptionInfo> ex) {
        return ex.desc.find(expected) >= 0 ? expected : ex.desc;
    }
    return "parsed";
}

const Statement = "switch (v) { case VALUE: return 1; } return 0;";
const Classes = "class B { int b() { return 1; } } class K inherits B { int m() { return 7; } "
    "int n(int i) { return i; } int t(auto v) { " + Statement + " } }";
const Outside = "class B { int b() { return 1; } } class K inherits B { int m() { return 7; } } "
    "int sub t(auto v) { " + Statement + " }";

const ErrorText = "cannot %s non-static method '%s' in an expression that is evaluated without an object, such as the "
    "value of a switch case";

const ClosureClass = "class B { int b() { return 1; } } class K inherits B { private { int x = 1; } "
    "int m() { return 7; } static int s() { return 2; } int t(auto v, int other) { " + Statement + " } }";

sub main() {
    Child c();
    list<auto> values = ((0, 1), 2, (0, 3), (0, 4), 5);
    printf("in the class: %y\n", (map c.in_class($1), values));
    printf("in a static method: %y\n", (map Child::in_static($1), values));
    printf("outside: %y\n", (map outside($1), values));
    printf("in a module: %y\n", (map c.in_module($1), (1, 2)));

    # a call or a reference as the case value or in an operator expression or a hash
    foreach string value in ("m()", "K::m()", "1 + m()", "{\"a\": m()}", "== m()", "< 1 + m()", "\\m()", "\\K::m()",
            "== \\m()") {
        printf("%s: %s\n", value, check(Classes, value));
    }
    # as an element of a list: a call of a method of the object or of its parent class, also in a longer expression
    foreach string value in ("(1, m())", "(1, K::m())", "(1, b())", "(1, B::b())", "(1, copy())", "(1, 1 + m())",
            "(1, n(m()))", "(1, abs(m()))", "(1, {\"a\": m()})", "== (1, m())", "< (1, m())") {
        printf("%s: %s\n", value, check(Classes, value));
    }
    # a reference to a method
    foreach string value in ("(1, \\m())", "(1, \\K::m())", "(1, \\b())", "(1, \\B::b())", "== (1, \\m())") {
        printf("%s: %s\n", value, check(Classes, value));
    }
    # the text of the error for a call and for a reference
    printf("call: %s\n", check_text("(1, m())", sprintf(ErrorText, "call", "m")));
    printf("reference: %s\n", check_text("(1, \\b())", sprintf(ErrorText, "take a reference to", "b")));
    # a call of a static method as the case value itself, not as an element of a list
    printf("static method: %s\n", check("class S { static int s() { return 7; } } int sub t(auto v) { " + Statement
        + " }", "S::s()"));
    # there is no method of an object outside of the class
    foreach string value in ("(1, K::m())", "(1, \\K::m())") {
        printf("outside, %s: %s\n", value, check(Outside, value));
    }
    # with the class in the code of another one that does not inherit it
    printf("other class, (1, K::m()): %s\n", check("class K { int m() { return 7; } } class O { int t(auto v) { "
        + Statement + " } }", "(1, K::m())"));
    # the code of a closure in a case value has no object, and sees no variable of the method; it can call static
    # methods
    foreach string value in ("x", "self", "self.x", "m()", "K::m()", "b()", "\\m()", "\\K::m()", "other",
            "(int sub () { return x; })", "s()", "K::s()", "(int sub () { return s(); })", "1") {
        printf("closure with %s: %s\n", value, check_closure("(1, auto sub () { return " + value + "; })"));
    }
}

main();
