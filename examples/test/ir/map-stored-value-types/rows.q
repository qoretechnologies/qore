#!/usr/bin/env qore
# Copyright (C) 2026 Qore Technologies, s.r.o. -- SPDX-License-Identifier: MIT
%modern

# The result of map, select and hash map has the common type of the values that it holds, which are converted to the
# declared type of the expression as they are stored (see map-stored-value-types.qtest).  The method called for each
# element is declared with a type that converts; the class of the object overrides it with a method that returns any
# value, so the result holds a value of another type than the method gave.

class Source {
    softstring str(auto x) { return x; }
    softint num(auto x) { return x; }
    *softstring opt(auto x) { return x; }
}

class Given inherits Source {
    auto str(auto x) { return x; }
    auto num(auto x) { return x; }
    auto opt(auto x) { return x; }
}

auto sub map_str(Source s, auto src) { return map s.str($1), src; }
auto sub map_str_typed(Source s, list<int> src) { return map s.str($1), src; }
auto sub map_num(Source s, auto src) { return map s.num($1), src; }
auto sub map_opt(Source s, auto src) { return map s.opt($1), src; }
auto sub cond_str(Source s, auto src) { return map s.str($1), src, $1 != 1; }
auto sub cond_num(Source s, auto src) { return map s.num($1), src, $1 != 1; }
auto sub pipe_str(Source s, auto src) { return map s.str($1), (select src, $1 != 1); }
auto sub select_map(Source s, auto src) { return select (map s.str($1), src), $1 != "1"; }
auto sub hash_str(Source s, auto src) { return map {"k" + $#: s.str($1)}, src; }
auto sub hash_num(Source s, auto src) { return map {"k" + $#: s.num($1)}, src; }
auto sub hash_opt(Source s, auto src) { return map {"k" + $#: s.opt($1)}, src; }
auto sub hash_same_key(Source s, auto src) { return map {"k": s.str($1)}, src; }
auto sub hash_cond(Source s, auto src) { return map {"k" + $1: s.str($1)}, src, $1 != 7; }

# gives the result to a variable declared with the type of the values before they were converted
string sub to_int_list(auto v) {
    try {
        list<int> l = v;
        return "accepted " + l.size();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub to_string_list(auto v) {
    try {
        list<string> l = v;
        return "accepted " + l.size();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub text(auto v) {
    return v.typeCode() == NT_NOTHING ? "nothing" : sprintf("%s %s", v.type(), v);
}

sub show(string name, auto v) {
    string str;
    if (v.typeCode() == NT_HASH) {
        foreach hash<auto> h in (v.pairIterator()) {
            str += sprintf(", %s: %s", h.key, text(h.value));
        }
    } else {
        foreach auto e in (v) {
            str += ", " + text(e);
        }
    }
    printf("%s=%s%s\n", name, v.fullType(), str);
}

sub main() {
    Given s();
    for (int i = 0; i < ARGV[0].toInt(); ++i) {
        show("map", map_str(s, (5, 6)));
        show("map, typed source", map_str_typed(s, (5, 6)));
        show("map, iterator", map_str(s, (5, 6).iterator()));
        show("map, values of two types", map_str(s, (5, "a", 1.5)));
        show("map, strings", map_str(s, ("a", "b")));
        show("map, int", map_num(s, ("5", "6")));
        show("map, int, values of two types", map_num(s, ("5", 6)));
        show("map, optional", map_opt(s, (5, NOTHING)));
        show("map, optional, nothing first", map_opt(s, (NOTHING, 5)));
        show("map with a condition", cond_str(s, (1, 5, 6)));
        show("map with a condition, iterator", cond_str(s, (1, 5, 6).iterator()));
        show("map with a condition, int", cond_num(s, (1, "5", "6")));
        show("map over select", pipe_str(s, (1, 5, 6)));
        show("map over select, iterator", pipe_str(s, (1, 5, 6).iterator()));
        show("select over map", select_map(s, (1, 5, 6)));
        show("hash map", hash_str(s, (5, 6)));
        show("hash map, iterator", hash_str(s, (5, 6).iterator()));
        show("hash map, single value", hash_str(s, 5));
        show("hash map, values of two types", hash_str(s, (5, "a")));
        show("hash map, int", hash_num(s, ("5", "6")));
        show("hash map, optional", hash_opt(s, (5, NOTHING)));
        show("hash map, one key", hash_same_key(s, (5, 6)));
        show("hash map with a condition", hash_cond(s, (5, 6, 7)));
        show("hash map with a condition, iterator", hash_cond(s, (5, 6, 7).iterator()));
        show("hash map with a condition, single value", hash_cond(s, 5));
        printf("assigned to list<int>=%s\n", to_int_list(map_str(s, (5, 6))));
        printf("assigned to list<string>=%s\n", to_string_list(map_str(s, (5, 6))));
    }
}

main();
