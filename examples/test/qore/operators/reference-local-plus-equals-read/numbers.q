#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# the value of += on untyped locals that hold a number, NOTHING, or a value of another simple type; run by
# ../reference-local-plus-equals-read.qtest

%modern

const MaxInt = 9223372036854775807;
#! the greatest and the smallest int that a value holds without a node, and their neighbors, are among these
const InlineEdge = 140737488355327;

enum Color {
    Red = 1,
    Green = 2,
}

string sub show(auto v) {
    return sprintf("%s:%y", v.typeCode() == NT_NOTHING ? "NOTHING" : v.type(), v);
}

#! each value is added to one local that is kept; the value of the operation is used
list<string> sub add_kept_auto(auto start, list<auto> values) {
    list<string> rv();
    auto x = start;
    for (int i = 0; i < values.size(); ++i) {
        try {
            auto y = (x += values[i]);
            rv += show(y) + "=" + show(x);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + "=" + show(x);
        }
    }
    return rv;
}

list<string> sub add_kept_any(any start, list<auto> values) {
    list<string> rv();
    any x = start;
    for (int i = 0; i < values.size(); ++i) {
        try {
            any y = (x += values[i]);
            rv += show(y) + "=" + show(x);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + "=" + show(x);
        }
    }
    return rv;
}

#! the local is made anew in each round
list<string> sub add_new(auto start, list<auto> values) {
    list<string> rv();
    for (int i = 0; i < values.size(); ++i) {
        auto x = start;
        try {
            auto y = (x += values[i]);
            rv += show(y) + "=" + show(x);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + "=" + show(x);
        }
    }
    return rv;
}

#! a closure changes the local between two operations, so that it is shared
list<string> sub add_closure(auto start, list<auto> values) {
    list<string> rv();
    auto x = start;
    code c = sub (auto v) { x += v; };
    for (int i = 0; i < values.size(); ++i) {
        try {
            c(1);
            auto y = (x += values[i]);
            rv += show(y) + "=" + show(x);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + "=" + show(x);
        }
    }
    return rv;
}

#! recursion: each call has a local of its own
auto sub add_recurse(int depth, auto v) {
    auto x = depth;
    auto y = (x += v);
    if (depth) {
        y += add_recurse(depth - 1, v);
    }
    x += v;
    return (x += y);
}

#! the value of the operation is an operand of the same operation
auto sub add_nested(auto a, auto b) {
    auto x = a;
    auto y = b;
    x += (y += (x += b));
    y += (x += (x += y));
    return (x, y);
}

#! the value that the local had, and the value of an earlier operation, are not changed by the next one
auto sub add_shared(auto start, auto v) {
    auto x = start;
    auto before = x;
    auto first = (x += v);
    auto second = (x += v);
    auto twice = (x += x);
    return (start, before, first, second, twice, x);
}

#! a top-level local that a function changes
our auto t;
list<string> sub add_top(auto start, list<auto> values) {
    list<string> rv();
    t = start;
    for (int i = 0; i < values.size(); ++i) {
        try {
            auto y = (t += values[i]);
            rv += show(y) + "=" + show(t);
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + "=" + show(t);
        }
    }
    return rv;
}

list<auto> starts = (0, 1, -1, InlineEdge, -InlineEdge - 1, MaxInt, -MaxInt - 1, 1.5, -0.0, 1e308, 2.5n, NOTHING, NULL,
    True, "s", 5s, Color::Green);
list<auto> values = (1, -1, InlineEdge, MaxInt, 0.5, 1e308, 1.5n, True, NOTHING, NULL, "7", 2s, Color::Red);

# the second round runs the compiled forms of the functions
for (int round = 0; round < 2; ++round) {
    foreach auto start in (starts) {
        hash<auto> h = {
            "auto": add_kept_auto(start, values),
            "any": add_kept_any(start, values),
            "new": add_new(start, values),
            "closure": add_closure(start, values),
            "top": add_top(start, values),
            # numbers only, then in the other order: the type of the local changes between two rounds
            "numbers": add_kept_auto(start, (1, 2, 0.5, 3, 1.5n, 4)),
            "shared": (map show($1), add_shared(start, start)),
            "nested": (map show($1), add_nested(start, 3)),
        };
        printf("%d %s\n", round, show(start));
        foreach hash<auto> i in (h.pairIterator()) {
            printf("  %s: %y\n", i.key, i.value);
        }
    }
    foreach auto v in ((1, 0.5, InlineEdge, 1n)) {
        printf("%d recursion %s: %s\n", round, show(v), show(add_recurse(4, v)));
    }
}
