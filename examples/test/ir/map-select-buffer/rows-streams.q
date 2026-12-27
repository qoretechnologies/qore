#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# take, drop, takewhile and takeuntil over a buffer give a list of its elements with their type, and iterate gives an
# iterator of them, whatever the declared type of the source; map-select-buffer.qtest runs it in every execution mode,
# where the output must be that of the AST interpreter

%modern

buffer<int64> sub ti() { return new buffer<int64>((5, 6, 7, 8)); }
*buffer<int64> sub oi() { return new buffer<int64>((5, 6, 7, 8)); }
auto sub au() { return new buffer<int64>((5, 6, 7, 8)); }
union<buffer<int64>, list<int>> sub ub() { return new buffer<int64>((5, 6, 7, 8)); }
union<buffer<int64>, list<int>> sub ul() { return (5, 6, 7, 8); }
union<buffer<int64>, string> sub us() { return "abcd"; }
buffer<string> sub ts() { return new buffer<string>(("a", "b", "c")); }
buffer<float64> sub tf() { return new buffer<float64>((1.5, 2.5)); }
buffer<*int64> sub tn() { return new buffer<*int64>((5, NOTHING, 7)); }
buffer<bool> sub tb() { return new buffer<bool>((True, False)); }

auto sub take_int() { buffer<int64> b = ti(); return take 2, b; }
auto sub take_call() { return take 2, ti(); }
auto sub take_optional() { *buffer<int64> b = oi(); return take 2, b; }
auto sub take_nothing() { *buffer<int64> b; return take 2, b; }
auto sub take_untyped() { auto b = au(); return take 2, b; }
auto sub take_string() { buffer<string> b = ts(); return take 2, b; }
auto sub take_float() { buffer<float64> b = tf(); return take 1, b; }
auto sub take_bool() { buffer<bool> b = tb(); return take 1, b; }
auto sub take_nullable() { buffer<*int64> b = tn(); return take 2, b; }
auto sub take_none_optional() { *buffer<int64> b = oi(); return take 0, b; }
auto sub take_union_buffer() { union<buffer<int64>, list<int>> b = ub(); return take 2, b; }
auto sub take_union_list() { union<buffer<int64>, list<int>> b = ul(); return take 2, b; }
auto sub take_union_string() { union<buffer<int64>, string> b = us(); return take 2, b; }
auto sub take_none() { buffer<int64> b = ti(); return take 0, b; }
auto sub drop_int() { buffer<int64> b = ti(); return drop 1, b; }
auto sub drop_optional() { *buffer<int64> b = oi(); return drop 1, b; }
auto sub drop_all() { buffer<int64> b = ti(); return drop 9, b; }
auto sub drop_all_string() { buffer<string> b = ts(); return drop 9, b; }
auto sub takewhile_int() { buffer<int64> b = ti(); return takewhile $1 < 7, b; }
auto sub takewhile_string() { buffer<string> b = ts(); return takewhile $1 != "c", b; }
auto sub takeuntil_int() { buffer<int64> b = ti(); return takeuntil $1 > 6, b; }
auto sub takeuntil_optional() { *buffer<int64> b = oi(); return takeuntil $1 > 6, b; }
auto sub take_take() { buffer<int64> b = ti(); return take 1, (drop 1, b); }
auto sub typed_target() { buffer<int64> b = ti(); list<int> l = take 2, b; return l; }
auto sub first_target() { buffer<int64> b = ti(); int x = first $1 > 5, b; return x; }
auto sub map_take() { buffer<int64> b = ti(); return map $1, (take 2, b); }
auto sub map_take_optional() { *buffer<int64> b = oi(); return map $1, (take 2, b); }
auto sub iterate_nothing() { *buffer<int64> b; return map $1, (iterate b); }
auto sub iterate_int() {
    buffer<int64> b = ti();
    list<auto> l = ();
    foreach auto x in (iterate b) {
        l += x;
    }
    return l;
}
auto sub iterate_string() { buffer<string> b = ts(); return map $1 + "!", (iterate b); }

list<string> names = ("take_int", "take_call", "take_optional", "take_nothing", "take_untyped", "take_string",
    "take_float", "take_bool", "take_nullable", "take_none_optional", "take_union_buffer", "take_union_list",
    "take_union_string", "take_none", "drop_int", "drop_optional", "drop_all", "drop_all_string", "takewhile_int",
    "takewhile_string", "takeuntil_int", "takeuntil_optional", "take_take", "typed_target", "first_target",
    "map_take", "map_take_optional", "iterate_nothing", "iterate_int", "iterate_string");

for (int r = 0; r < (ARGV[0] ?? "1").toInt(); ++r) {
    foreach string name in (names) {
        try {
            auto v = call_function(name);
            printf("%s: %s %y\n", name, v.fullType(), v);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s\n", name, ex.err);
        }
    }
}
