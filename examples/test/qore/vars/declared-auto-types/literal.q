#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# hash literals with the result of a typed code reference (qore#9916): the literal has the type that the parser found,
# so each value is converted to the value type of the hash, or refused, when it is stored, and a later store takes no
# value where that type does.  Each row stands beside its twin: the call of a function that declares the type, or, for
# a value of another type, the same code in a variable of type code, which declares none.  See
# ../declared-auto-types.qtest

%modern

*int sub give(int i) {
    return i ? i : NOTHING;
}

# a value of a type that the parser does not know
auto sub any(auto v) {
    return v;
}

# the type of a hash and of its member "a"
string sub show(auto h) {
    return sprintf("%s:%s ", h.fullType(), h.a.type());
}

# the type of a list of two hashes and of the member "a" of each
string sub show_list(auto l) {
    return sprintf("%s %s %s", l.fullType(), l[0].a.type(), l[1].a.type());
}

string sub store(auto h, auto v) {
    try {
        h.a = v;
        return show(h);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " ";
    }
}

string sub literal_type() {
    code<*int(int)> c = \give();
    return show({"a": c(1)}) + show({"a": c(0)});
}

string sub literal_type_twin() {
    return show({"a": give(1)}) + show({"a": give(0)});
}

string sub later_store() {
    code<*int(int)> c = \give();
    return store({"a": c(1)}, NOTHING) + store({"a": c(1)}, "x");
}

string sub later_store_twin() {
    return store({"a": give(1)}, NOTHING) + store({"a": give(1)}, "x");
}

string sub converted() {
    code<*float(int)> c = auto sub (int i) { return any(i); };
    return show({"a": c(3)});
}

string sub converted_twin() {
    code c = auto sub (int i) { return any(i); };
    return show({"a": c(3)});
}

string sub refused() {
    code<*int(int)> c = auto sub (int i) { return any("x"); };
    try {
        return show({"a": c(1)});
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub refused_twin() {
    code c = auto sub (int i) { return any("x"); };
    try {
        return show({"a": c(1)});
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

string sub show_nested(auto h) {
    return h.fullType() + " " + h.o.fullType();
}

string sub nested() {
    code<*int(int)> c = \give();
    return show_nested({"o": {"a": c(1)}});
}

string sub nested_twin() {
    return show_nested({"o": {"a": give(1)}});
}

string sub list_of_literals() {
    code<*int(int)> c = \give();
    return show_list(({"a": c(1)}, {"a": c(0)}));
}

string sub list_of_literals_twin() {
    return show_list(({"a": give(1)}, {"a": give(0)}));
}

# the body is in parentheses: in braces it is the map operator that makes one hash
string sub map_body() {
    code<*int(int)> c = \give();
    return show_list((map ("a": c($1), "b": c($1)), (1, 0)));
}

string sub map_body_twin() {
    return show_list((map ("a": give($1), "b": give($1)), (1, 0)));
}

# runs a row three times, so that its later calls run as native code in the jit mode
sub row(string label, code c) {
    string first = c();
    for (int i = 1; i < 3; ++i) {
        string again = c();
        if (again != first) {
            printf("%s: CALL %d DIFFERS: %s\n", label, i + 1, trim(again));
        }
    }
    printf("%s: %s\n", label, trim(first));
}

row("type", \literal_type());
row("type, twin", \literal_type_twin());
row("later store", \later_store());
row("later store, twin", \later_store_twin());
row("converted", \converted());
row("converted, twin", \converted_twin());
row("refused", \refused());
row("refused, twin", \refused_twin());
row("literal in a literal", \nested());
row("literal in a literal, twin", \nested_twin());
row("list of literals", \list_of_literals());
row("list of literals, twin", \list_of_literals_twin());
row("map body", \map_body());
row("map body, twin", \map_body_twin());
