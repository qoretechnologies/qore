#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o. -- SPDX-License-Identifier: MIT
%modern

# A hash or list literal keeps the declarations that the common type of its values names while its values are evaluated,
# and releases them when it is made or left by an exception (see literal-common-type-pin.qtest).  Each row prints the
# number of types whose declarations are kept, relative to the start of the row, at the evaluation of each value and
# after it.

enum Color { Red = 1, Green = 2 }
enum Label : string { First = "a", Second = "b" }

hashdecl Rec {
    int a;
}

our int base;
our list<int> seen;

int sub pins() {
    # debug-builtin-guard: literal-common-type-pin.qtest runs this script with a debug library only
    return call_function("dbg_type_decl_pin_count");
}

nothing sub note() {
    seen += pins() - base;
}

auto sub rec(int i) { note(); return <Rec>{"a": i}; }
auto sub color(int i) { note(); return i == 2 ? Color::Green : Color::Red; }
auto sub label(int i) { note(); return i == 2 ? Label::Second : Label::First; }
auto sub num(int i) { note(); return i; }
auto sub none(int i) { note(); return NOTHING; }
# the return type strips the type of the value
hash sub untyped(int i) { note(); return rec_value(i); }
auto sub rec_value(int i) { return <Rec>{"a": i}; }
auto sub fail(int i) {
    note();
    throw "ROW-ERROR", "raised by the value";
}

#! Returns a record whose declaration only the value keeps, as the Program that declares it is deleted
auto sub gone(int i) {
    note();
    Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES);
    p.parse("hashdecl Gone { int a; } auto sub get(int i) { return <Gone>{\"a\": i}; }", "gone");
    return p.callFunction("get", i);
}

nothing sub row(string name, code c) {
    base = pins();
    seen = ();
    string result;
    try {
        result = c().fullType();
    } catch (hash<ExceptionInfo> ex) {
        result = ex.err;
    }
    printf("%s=%s, %y, after %d\n", name, result, seen, pins() - base);
}

nothing sub main() {
    string k = "k";
    string l = "l";
    row("hash, equal keys", auto sub () { return {(k): rec(1), (k): rec(2), (k): rec(3)}; });
    row("hash", auto sub () { return {(k): rec(1), (l): rec(2)}; });
    row("hash, enum values", auto sub () { return {(k): color(1), (k): color(2), (k): color(3)}; });
    row("hash, enum values of strings", auto sub () { return {(k): label(1), (k): label(2), (k): label(3)}; });
    row("hash, ints", auto sub () { return {(k): num(1), (k): num(2), (k): num(3)}; });
    row("hash, no common type", auto sub () { return {(k): rec(1), (k): num(2), (l): num(3)}; });
    row("hash, values of the type hash", auto sub () { return {(k): untyped(1), (l): untyped(2)}; });
    row("hash, exception", auto sub () { return {(k): rec(1), (k): rec(2), (k): fail(3)}; });
    row("hash, exception in a key", auto sub () { return {(k): rec(1), (k): rec(2), (fail(3)): rec(4)}; });
    row("hash in a hash", auto sub () { return {(k): rec(1), (k): {(k): rec(2), (k): rec(3)}.k}; });
    # the only value whose type names the declaration is replaced, and its Program is deleted already
    row("hash, deleted Program", auto sub () { return {(k): gone(1), (k): none(2), (k): none(3)}; });
    row("hash, deleted Program, no common type at the end",
        auto sub () { return {(k): gone(1), (k): none(2), (k): none(3), (k): num(4), (k): num(5)}; });
    row("list", auto sub () { return (rec(1), rec(2), rec(3)); });
    row("list, ints", auto sub () { return (num(1), num(2), num(3)); });
    row("list, values of the type hash", auto sub () { return (untyped(1), untyped(2), untyped(3)); });
    row("list, values of the type hash, exception", auto sub () { return (untyped(1), untyped(2), fail(3)); });
}

for (int i = 0, int rounds = (ARGV[0] ?? "1").toInt(); i < rounds; ++i) {
    main();
}
