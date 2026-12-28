#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# prints when the objects that the values of switch cases hold are created and destroyed; run by
# switch-case-object-release.qtest

%modern

sub note(string text) {
    printf("%s\n", text);
}

const ObjectClass = "class K { constructor() { note(\"made\"); } destructor() { note(\"destroyed\"); } } ";

# runs the code in a Program of its own, which is deleted when the function returns
sub run(string name, string code) {
    Program p(PO_NEW_STYLE);
    p.importFunction("note");
    p.parse(code, "code");
    printf("%s: %y\n", name, p.callFunction("test"));
}

# as run(), with the class and the switch statement in two parses
sub run_twice(string name, string code) {
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    p.importFunction("note");
    p.parse(ObjectClass, "class");
    p.parse(code, "code");
    printf("%s: %y\n", name, p.callFunction("test"));
}

# as run(), with a switch statement in the top-level code
sub run_top_level(string name, string code) {
    Program p(PO_NEW_STYLE);
    p.importFunction("note");
    p.parse(code, "code");
    p.run();
    printf("%s: run\n", name);
}

# returns a function that compares its argument with the case value given
string sub get(string value) {
    return "int sub get(auto v) { switch (v) { case " + value + ": return 1; } return 0; } ";
}

const Test = "auto sub test() { return get(3); } ";

sub main() {
    hash<string, string> tests = {
        # an element of a list, or of a hash in a list
        "list": ObjectClass + get("(1, new K())") + Test,
        "hash": ObjectClass + get("(1, {\"a\": new K()})") + Test,
        "operator": ObjectClass + get("== (1, new K())") + Test,
        "method": ObjectClass + "class C { static int get(auto v) { switch (v) { case (1, new K()): return 1; } "
            "return 0; } } auto sub test() { return C::get(3); }",
        # the object of a constant
        "constant": ObjectClass + "const Value = new K(); " + get("Value")
            + "auto sub test() { return (get(3), get(Value)); }",
        "constant in a list": ObjectClass + "const Value = new K(); " + get("(1, Value)")
            + "auto sub test() { return (get(3), get((1, Value))); }",
        # an object that a variable holds too is not deleted with the objects that only constants and cases hold
        "variable": "class First { destructor() { note(\"object of a constant destroyed\"); } } "
            "const FirstObject = new First(); " + ObjectClass
            + "class S { public { static auto saved; } } K sub make() { K k(); S::saved = k; return k; } "
            + get("(1, make())") + "auto sub test() { return (get(3), S::saved.className()); }",
        # an object that a captured variable of a closure holds
        "closure": ObjectClass + "code sub make() { K k(); return string sub () { return k.className(); }; } "
            + get("(1, make())") + Test,
        # the destructor matches the case: no other object is created
        "again": "class K { constructor() { note(\"made\"); } destructor() { note(\"destroyed\"); "
            "note(sprintf(\"again: %d\", get(3))); } } " + get("(1, new K())") + Test,
    };
    foreach hash<auto> i in (tests.pairIterator()) {
        run(i.key, i.value);
        printf("%s: ended\n", i.key);
    }

    run_twice("two parses", get("(1, new K())") + Test);
    printf("two parses: ended\n");

    run_top_level("top level", ObjectClass + "switch (3) { case (1, new K()): note(\"matched\"); break; "
        "default: note(\"no match\"); }");
    printf("top level: ended\n");
}

main();
