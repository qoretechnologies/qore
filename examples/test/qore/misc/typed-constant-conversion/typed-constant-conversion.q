#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# constants with a declared type that names a hashdecl with an initializer that is code; run by
# typed-constant-conversion.qtest

%modern

our list<string> Log;

int sub note() {
    Log += "note";
    return 7;
}

int sub later() {
    return 3;
}

hashdecl Code {
    int x = later() + 1;
    int y = 1;
}

hashdecl Outer {
    list<hash<Code>> l;
}

class Holder {
    public {
        const Own = Conv[0].x + 1;
        const list<hash<Code>> OwnList = ({"y": 5},);
    }
}

# constants of this script: the value is that of the declared type in every mode and compiled
const list<hash<Code>> Conv = ({"y": 2}, {"x": 9});
const hash<string, hash<Code>> ConvHash = {"a": {"y": 3}};
const list<hash<Outer>> ConvNested = ({"l": ({"y": 4},)},);
const list<hash<Code>> ConvEmpty = ();
const Copy = Conv;

# parses the code in a Program that has note() and returns the calls of note() in the parse and the result
string sub check(string source) {
    Log = ();
    Program p(PO_NEW_STYLE);
    p.importFunction("note");
    string rv;
    try {
        p.parse(source, "code");
        rv = "parsed";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    rv += sprintf(", %d", Log.size());
    if (rv =~ /^parsed/ && p.existsFunction("get")) {
        rv += sprintf(", %y", p.callFunction("get"));
        rv += sprintf(", %d", Log.size());
    }
    return rv;
}

const Decl = "hashdecl H { int x = note(); int y = 1; } ";
# an error that is found after the constants have been initialized
const Refused = " sub bad() { no_such_function(); }";
# declarations of the constant C
const Kinds = {
    "list": "const list<hash<H>> C = ({\"y\": 2}, {\"y\": 3});",
    "or nothing": "const *list<hash<H>> C = ({\"y\": 2},);",
    "soft list": "const softlist<hash<H>> C = ({\"y\": 2},);",
    "hash": "const hash<string, hash<H>> C = {\"a\": {\"y\": 2}};",
    "nested": "const list<list<hash<H>>> C = (({\"y\": 2},),);",
    "parent": "hashdecl S inherits H { int z = 2; } const list<hash<S>> C = ({\"y\": 2},);",
    "member": "hashdecl M { list<hash<H>> l; } const list<hash<M>> C = ({\"l\": ({\"y\": 2},)},);",
    "all members": "const list<hash<H>> C = ({\"x\": 1, \"y\": 2},);",
    "no elements": "const list<hash<H>> C = ();",
};

sub main() {
    printf("own: %y %y %y %y %y\n", Conv, ConvHash, ConvNested, ConvEmpty, Copy);
    printf("class: %y %y\n", Holder::Own, Holder::OwnList);
    printf("types: %s %s %s\n", Conv.fullType(), Conv[0].fullType(), ConvNested[0].l[0].fullType());

    foreach hash<auto> i in (Kinds.pairIterator()) {
        printf("%s: %s\n", i.key, check(Decl + i.value + " auto sub get() { return C; }"));
        # a refused parse does not run the initializer
        printf("%s, refused: %s\n", i.key, check(Decl + i.value + Refused));
    }
    # the constant before the hashdecl, and a constant of a class
    printf("reversed: %s\n", check(Kinds.list + Decl + "auto sub get() { return C; }"));
    printf("class constant: %s\n", check(Decl + "class K { public { " + Kinds.list + " } } auto sub get() { "
        "return K::C; }"));
    # each constant that uses the value uses the one that was converted
    printf("used: %s\n", check("const D = C; const N = C[0].x + 1; " + Decl + Kinds.list
        + " auto sub get() { return (N, D[1].x); }"));
    # the errors of the conversion are errors of the parse
    printf("unknown key: %s\n", check(Decl + "const list<hash<H>> C = ({\"no\": 2},);"));
    printf("wrong type: %s\n", check(Decl + "const list<hash<H>> C = ({\"y\": \"a\"},);"));
    printf("initializer fails: %s\n", check("int sub f() { throw \"FAILS\"; } hashdecl H { int x = f(); int y = 1; } "
        + Kinds.list));
    # a hash is not converted to the hashdecl type itself
    printf("empty hash: %s\n", check(Decl + "const hash<H> C = {};"));
    printf("hash with a member: %s\n", check(Decl + "const hash<H> C = {\"y\": 2};"));
    # the value of an enum member cannot use the constant, as the conversion runs user code
    printf("enum: %s\n", check(Decl + Kinds.list + " enum E { A = C[0].y }"));
    printf("enum, no elements: %s\n", check(Decl + Kinds."no elements" + " enum E { A = C.size() } int sub get() { "
        "return E::A; }"));
    # initializers that are values are converted by the parse, and an enum member can use the constant
    printf("enum, values: %s\n", check("hashdecl H { int x = 1; int y = 1; } " + Kinds.list
        + " enum E { A = C[0].y } int sub get() { return E::A; }"));
}

main();
