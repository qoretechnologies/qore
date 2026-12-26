#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# closures in the values of constants that code of another Program calls while the constants are initialized; run by
# deferred-closure-program.qtest

%modern

string sub who() {
    return "caller";
}

# calls the closure in this Program
auto sub run(code c) {
    return c();
}

auto sub run_named(code c) {
    return c(arg: "x");
}

# parses the code in a Program of its own and returns the result of its get()
string sub check(string source) {
    Program p(PO_NEW_STYLE);
    p.importFunction("run");
    p.importFunction("run_named");
    try {
        p.parse(source, "code");
    } catch (hash<ExceptionInfo> ex) {
        return "refused";
    }
    return sprintf("%y", p.callFunction("get"));
}

sub main() {
    # both Programs have the function
    printf("function: %s\n", check("string sub who() { return 'own'; }
const C = run(string sub () { return who(); });
auto sub get() { return C; }"));
    # only the Program of the closure has the names
    printf("own function: %s\n", check("string sub only_here() { return 'own'; }
const C = run(string sub () { return only_here(); });
auto sub get() { return C; }"));
    printf("own class: %s\n", check("class Here { public { string v = 'own'; } }
const C = run(string sub () { Here h(); return h.v; });
auto sub get() { return C; }"));
    printf("own constant: %s\n", check("const Other = 'own';
const C = run(string sub () { return Other; });
auto sub get() { return C; }"));
    printf("default value: %s\n", check("string sub who() { return 'own'; }
const C = run(string sub (string v = who()) { return v; });
auto sub get() { return C; }"));
    printf("named argument: %s\n", check("string sub who() { return 'own'; }
const C = run_named(string sub (string arg) { return arg + who(); });
auto sub get() { return C; }"));
    # an error in the closure is an error of the parse of its Program
    printf("unknown function: %s\n", check("const C = run(string sub () { return not_there(); });
auto sub get() { return C; }"));
    # this Program is unchanged
    printf("caller: %s\n", run(string sub () { return who(); }));
}

main();
