# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# the iterating operators given a value that is not a container, computed at run time (see
# ../iterate-non-container.qtest)

%modern

sub show(string label, auto v) {
    printf("%s: %y\n", label, v);
}

# a bool, an int, a float and a string, each computed so that compiled code holds it as a native value
sub run(int i, float f, string s) {
    bool b = (i == 1);
    show("any bool", any (b));
    show("any comparison", any (1, 2) == 1);
    show("any bool predicate", any $1, b);
    show("all bool predicate", all $1, b);
    show("first bool", first (b));
    show("count bool", count (b));
    show("map bool", map $1, b);
    show("select bool", select b, True);
    show("foldl bool", foldl $1 + $2, b);
    show("foldr bool", foldr $1 + $2, b);
    show("take bool", take 1, b);
    show("drop bool", drop 0, b);
    show("takewhile bool", takewhile True, b);
    show("takeuntil bool", takeuntil False, b);
    show("map int", map $1 * 2, i + 1);
    show("map float", map $1 * 2, f * 2);
    show("map string", map $1 + "!", s + "b");
    show("count int", count (i + 1));
    show("any float", any (f * 2));
}

run(1, 1.5, "a");

# the same at the top level
bool tb = (1 == 1);
show("top-level any bool", any (tb));
show("top-level map bool", map $1, tb);
bool r = any (1, 2) == 1;
show("top-level any comparison", r);
