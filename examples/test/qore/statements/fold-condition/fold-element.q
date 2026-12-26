#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a fold as a condition whose value is an element of its list: the fold of one element, or of a value that is not a
# list, is that element or value, whatever the type of the expression of the fold is; every expression here has the type
# bool; fold-condition.qtest runs it in every execution mode, where its output must be that of the AST interpreter; the
# argument is the number of rounds

%modern
%disable-all-warnings

const Kinds = ("text", "empty text", "large int", "float", "number", "list", "empty list", "hash", "buffer", "date",
    "binary", "object", "true", "false", "nothing");

# a value of each kind, made when the code runs
auto sub make(string kind, int i) {
    switch (kind) {
        case "text": return "a text that is made when the code runs " + i;
        case "empty text": return ("a text that is made when the code runs " + i).substr(0, 0);
        case "large int": return (1 << 60) + i;
        case "float": return i + 0.5;
        case "number": return 1.5n + i;
        case "list": return ("an element " + i, 1);
        case "empty list": return ();
        case "hash": return {"a": "a value " + i};
        case "buffer": return new buffer<int64>((1, 2, i));
        case "date": return 2026-01-01 + i;
        case "binary": return binary("the bytes " + i);
        case "object": return new Mutex();
        case "true": return True;
        case "false": return False;
        case "nothing": return;
    }
    throw "KIND-ERROR", kind;
}

bool sub same(auto a, auto b) {
    return a == b;
}

# the expression of the fold
string sub expressions(string k, int i) {
    string r = "";
    if (foldl $1 && $2, (map make(k, $1), (i,))) { r += "and "; }
    if (foldl $1 || $2, (map make(k, $1), (i,))) { r += "or "; }
    if (foldl $1 == $2, (map make(k, $1), (i,))) { r += "equal "; }
    if (foldl $1 != $2, (map make(k, $1), (i,))) { r += "differ "; }
    if (foldl $1 < $2, (map make(k, $1), (i,))) { r += "less "; }
    if (foldl $1 >= $2, (map make(k, $1), (i,))) { r += "not-less "; }
    if (foldl $1 === $2, (map make(k, $1), (i,))) { r += "identical "; }
    if (foldl $1 !== $2, (map make(k, $1), (i,))) { r += "not-identical "; }
    if (foldl $1 =~ /x/, (map make(k, $1), (i,))) { r += "match "; }
    if (foldl $1 !~ /x/, (map make(k, $1), (i,))) { r += "no-match "; }
    if (foldl !$1, (map make(k, $1), (i,))) { r += "not "; }
    if (foldl exists $1, (map make(k, $1), (i,))) { r += "exists "; }
    if (foldl $1 instanceof Mutex, (map make(k, $1), (i,))) { r += "class "; }
    if (foldl $1.typeCode() == NT_INT, (map make(k, $1), (i,))) { r += "type "; }
    if (foldl same($1, $2), (map make(k, $1), (i,))) { r += "call "; }
    if (foldl True, (map make(k, $1), (i,))) { r += "constant "; }
    if (foldl ($2 ? $1 == $2 : $2 == $1), (map make(k, $1), (i,))) { r += "choice "; }
    return r;
}

# the source of the fold
string sub sources(string k, int i) {
    string r = "";
    auto l = (make(k, i),);
    if (foldl $1 && $2, l) { r += "variable "; }
    if (foldl $1 && $2, (make(k, i),)) { r += "literal "; }
    if (foldr $1 && $2, (map make(k, $1), (i,))) { r += "right "; }
    if (foldl $1 && $2, (map make(k, $1), (i,)).iterator()) { r += "iterator "; }
    if (foldl $1 && $2, (select (make(k, i), 1), $# == 0)) { r += "select "; }
    if (foldl $1 && $2, make(k, i)) { r += "no-list "; }
    if (foldl $1 && $2, (map (foldl $1 && $2, (make(k, $1),)), (i,))) { r += "fold "; }
    if (foldl $1 && $2, (map make(k, $1), (i, i))) { r += "two "; }
    if (foldl $1 && $2, (select l, False)) { r += "none "; }
    return r;
}

# the statement or the operator with the condition
string sub places(string k, int i) {
    string r = "";
    int n = 0;
    while (foldl $1 && $2, (map make(k, $1), (i,))) { if (++n == 3) { break; } }
    r += "while" + n;
    n = 0;
    do { if (++n == 3) { break; } } while (foldl $1 && $2, (map make(k, $1), (i,)));
    r += " do" + n;
    for (n = 0; foldl $1 && $2, (map make(k, $1), (i,)); ++n) { if (n == 3) { break; } }
    r += " for" + n + " ";
    r += (foldl $1 && $2, (map make(k, $1), (i,))) ? "yes " : "no ";
    if (!(foldl $1 && $2, (map make(k, $1), (i,)))) { r += "not "; }
    if ((foldl $1 && $2, (map make(k, $1), (i,))) && make("text", i)) { r += "and "; }
    if (make("text", i) && (foldl $1 && $2, (map make(k, $1), (i,)))) { r += "and-right "; }
    if ((foldl $1 && $2, (map make(k, $1), (i,))) || make("empty text", i)) { r += "or "; }
    if (make("text", i) ? (foldl $1 && $2, (map make(k, $1), (i,))) : False) { r += "branch "; }
    if (make("empty text", i) ? True : (foldl $1 && $2, (map make(k, $1), (i,)))) { r += "other-branch "; }
    if ((foldl $1 && $2, (map make(k, $1), (i,))) ?? False) { r += "coalesced "; }
    if (NOTHING ?? (foldl $1 && $2, (map make(k, $1), (i,)))) { r += "coalesced-right "; }
    if ((foldl $1 && $2, (map make(k, $1), (i,))) ?* False) { r += "value "; }
    auto v;
    if (v = (foldl $1 && $2, (map make(k, $1), (i,)))) { r += "assigned "; }
    if (boolean(foldl $1 && $2, (map make(k, $1), (i,)))) { r += "converted "; }
    r += (select (1, 2), (foldl $1 && $2, (map make(k, $1), (i,)))).size();
    r += (map $1, (1, 2), (foldl $1 && $2, (map make(k, $1), (i,)))).size();
    r += (map {"k" + $1: $1}, (1, 2), (foldl $1 && $2, (map make(k, $1), (i,)))).size();
    return r;
}

# the value of a fold given on by another expression that has its type: a select or a map of a single value, ?:
string sub given(string k, int i) {
    string r = "";
    if (select (foldl $1 == $2, (map make(k, $1), (i,))), True) { r += "select "; }
    if (select (foldr $1 && $2, (map make(k, $1), (i,))), True) { r += "right "; }
    if (select (select (foldl $1 == $2, (map make(k, $1), (i,))), True), True) { r += "twice "; }
    if (select (make("text", i) ? (foldl $1 == $2, (map make(k, $1), (i,))) : False), True) { r += "choice "; }
    if (make("text", i) ? (select (foldl $1 == $2, (map make(k, $1), (i,))), True) : False) { r += "branch "; }
    if (select (foldl $1 == $2, (map make(k, $1), (i,))), make("empty text", i)) { r += "nothing "; }
    if (map (foldl $1 == $2, (map make(k, $1), (i,))), 1) { r += "map "; }
    if (!(select (foldl $1 == $2, (map make(k, $1), (i,))), True)) { r += "not "; }
    int n = 0;
    while (select (foldl $1 == $2, (map make(k, $1), (i,))), True) { if (++n == 3) { break; } }
    r += "while" + n;
    n = 0;
    do { if (++n == 3) { break; } } while (select (foldl $1 == $2, (map make(k, $1), (i,))), True);
    r += " do" + n;
    for (n = 0; select (foldl $1 == $2, (map make(k, $1), (i,))), True; ++n) { if (n == 3) { break; } }
    r += " for" + n;
    return r + ((select (foldl $1 == $2, (map make(k, $1), (i,))), True) ? " yes" : " no");
}

# comparisons of operands with the type int or float, which the code compares as ints or floats, when the value of an
# operand is another one: the element of the fold
string sub numbers(string k, int i) {
    string r = "";
    if ((foldl 1, (map make(k, $1), (i,))) < 3) { r += "less "; }
    if ((foldl 1, (map make(k, $1), (i,))) >= 1) { r += "not-less "; }
    if (0 == (foldr 1, (map make(k, $1), (i,)))) { r += "zero "; }
    if ((foldl 1.5, (map make(k, $1), (i,))) > 0.5) { r += "float "; }
    if (0.5 != (foldl 1.5, (map make(k, $1), (i,)))) { r += "differ "; }
    if ((select (foldl 1, (map make(k, $1), (i,))), True) <= 2) { r += "select "; }
    if ((foldl 1, (map make(k, $1), (i,))) + 1 > 1) { r += "sum "; }
    if ((foldl 1, (map make(k, $1), (i,))) < make("text", i).size()) { r += "call "; }
    int n = 0;
    while (n < (foldl 1, (map make(k, $1), (i,)))) { if (++n == 3) { break; } }
    r += "while" + n;
    for (n = 0; n <= (foldl 1, (map make(k, $1), (i,))); ++n) { if (n == 3) { break; } }
    r += " for" + n;
    return r + ((foldl 1, (map make(k, $1), (i,))) > 0 ? " yes" : " no");
}

int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach string kind in (Kinds) {
        foreach code c in ((\expressions(), \sources(), \places(), \given(), \numbers())) {
            string r;
            try { r = c(kind, i); } catch (hash<ExceptionInfo> ex) { r = ex.err; }
            printf("%s: %s\n", kind, r);
        }
    }
}
