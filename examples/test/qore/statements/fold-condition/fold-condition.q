#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the value of foldl and foldr as a condition, when their expression is a comparison: the comparison of buffers gives a
# buffer, that of other values a bool; fold-condition.qtest runs it in every execution mode, where its output must be
# that of the AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

string sub tmp(int i) { return "a string that is made when the code runs " + i; }

# every statement and operator with a condition: l is a list, a the value that its elements are compared with
string sub conditions(auto l, auto a, int i) {
    string r = "";
    if (foldl $1 == a, l) { r += "left "; } else { r += "not-left "; }
    if (foldr $1 == a, l) { r += "right "; } else { r += "not-right "; }
    if (foldl $1 == $2, l) { r += "both "; } else { r += "not-both "; }
    if (foldl $1 != a, l) { r += "differ "; } else { r += "not-differ "; }
    if (foldl (tmp(i) ? $1 == a : a == $1), l) { r += "choice "; } else { r += "not-choice "; }
    if (!(foldl $1 == a, l)) { r += "not "; }
    if ((foldl $1 == a, l) && tmp(i)) { r += "and "; }
    if ((foldl $1 == a, l) || tmp(i) == "") { r += "or "; }
    r += (foldr $1 == a, l) ? "first " : "second ";
    int n = 0;
    while (foldl $1 == a, l) { if (++n == 3) { break; } }
    r += "while" + n;
    n = 0;
    do { if (++n == 3) { break; } } while (foldr $1 == a, l);
    r += " do" + n;
    for (n = 0; foldl $1 == a, l; ++n) { if (n == 3) { break; } }
    return r + " for" + n;
}

# as a value
string sub value(auto l, auto a) {
    auto v = foldl $1 == a, l;
    return v.typeCode() == NT_BOOLEAN ? "bool " + v : v.typeCode() == NT_BUFFER ? "buffer" : v.fullType();
}

buffer<int64> sub buf(int i) { return new buffer<int64>((1, 2, i)); }

int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    list<hash<auto>> cases = (
        {"n": "buffers", "l": (buf(3), buf(3)), "a": buf(3)},
        {"n": "one buffer", "l": (buf(3),), "a": buf(3)},
        {"n": "ints", "l": (1, 2), "a": 1},
        {"n": "equal ints", "l": (1, 1, 1), "a": 1},
        {"n": "large ints", "l": ((1 << 60) + i, (1 << 60) + i), "a": (1 << 60) + i},
        {"n": "floats", "l": (1.5, 2.5), "a": 1.5},
        {"n": "strings", "l": (tmp(i), tmp(i)), "a": tmp(i)},
        {"n": "lists", "l": ((1, i), (1, i)), "a": (1, i)},
        {"n": "hashes", "l": ({"a": tmp(i)}, {"a": tmp(i)}), "a": {"a": tmp(i)}},
    );
    foreach hash<auto> c in (cases) {
        printf("%s: %s; %s\n", c.n, conditions(c.l, c.a, i), value(c.l, c.a));
    }
}
