#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the values of conditions that have temporaries, in every statement and operator with a condition: floats (also those
# that are not a number, infinite and very large), large ints, numbers, strings, containers and buffers;
# condition-values.qtest runs it in every execution mode, where its output must be that of the AST interpreter; the
# argument is the number of rounds

%modern
# the @assert statements run
%enable-debug
%disable-all-warnings

# a temporary for each condition
string sub tmp(int i) { return "a string that is made when the code runs " + i; }

class Values {
    public {
        float f = 0.5;
        static float s = -0.5;
    }
    float get(string s) { return sqrt(-1.0 * s.size()); }
    float member(string s) { return s ? f : 0.0; }
    static float sget(string s) { return sqrt(-2.0 * s.size()); }
}

# the comparison of buffers gives a buffer
class Buffers<T> {
    string compare(T x, T y) {
        union<T, bool> u = x;
        union<T, bool> v = y;
        string r = (tmp(1) ? u == v : v == u) ? "yes" : "no";
        if (tmp(1) ? u == v : v == u) { r += " yes"; } else { r += " no"; }
        return r;
    }
    string same(T x, T y) {
        string r = (tmp(1) ? x == y : y == x) ? "yes" : "no";
        if (x == y) { r += " yes"; } else { r += " no"; }
        if (x != y) { r += " yes"; } else { r += " no"; }
        return r;
    }
}

float sub f_nan(string s) { return sqrt(-1.0 * s.size()); }
float sub f_nan2(string s) { return -sqrt(-1.0 * s.size()); }
float sub f_inf(string s) { return @inf@ * s.size(); }
float sub f_minus_inf(string s) { return -@inf@ * s.size(); }
float sub f_large(string s) { return -2.0e307 - s.size(); }
float sub f_small(string s) { return s ? 1e-300 : 0.0; }
float sub f_part(string s) { return s ? 0.25 : 0.0; }
float sub f_zero(string s) { return s ? 0.0 : 1.0; }
float sub f_minus_zero(string s) { return s ? -0.0 : 1.0; }
int sub i_large(string s) { return (1 << 60) + s.size(); }
int sub i_minus(string s) { return -(1 << 60) - s.size(); }
int sub i_bits(string s) { return (1 << 60) & (s.size() << 50); }
int sub i_one(string s) { return s ? 1 : 0; }
int sub i_zero(string s) { return s ? 0 : 1; }
number sub n_part(string s) { return s ? 0.25n : 0n; }
number sub n_zero(string s) { return s ? 0n : 1n; }
string sub s_text(string s) { return s + " text"; }
string sub s_zero(string s) { return s ? "0" : "1"; }
string sub s_none(string s) { return s ? "" : "1"; }
date sub d_day(string s) { return days(s.size()); }
date sub d_none(string s) { return seconds(s ? 0 : 1); }
binary sub b_some(string s) { return binary(s); }
list<auto> sub l_some(string s) { return (s, 1); }
list<auto> sub l_none(string s) { return s ? () : (1,); }
hash<auto> sub h_some(string s) { return {"a": s}; }
hash<auto> sub h_none(string s) { return s ? {} : {"a": 1}; }
bool sub o_true(string s) { return s.val(); }
bool sub o_false(string s) { return !s.val(); }
*float sub f_optional(string s) { return s ? NOTHING : 1.0; }
null sub z_null(string s) { return NULL; }

# every statement and operator with a condition
string sub conditions(code c, int i) {
    string r = "";
    if (c(tmp(i))) { r += "if "; } else { r += "else "; }
    if (!c(tmp(i))) { r += "not "; }
    if (c(tmp(i)) && tmp(i)) { r += "and "; }
    if (c(tmp(i)) || c(tmp(i))) { r += "or "; }
    r += c(tmp(i)) ? "first " : "second ";
    int n = 0;
    while (c(tmp(i))) { if (++n == 3) { break; } }
    r += "while" + n;
    n = 0;
    do { if (++n == 3) { break; } } while (c(tmp(i)));
    r += " do" + n;
    for (n = 0; c(tmp(i)); ++n) { if (n == 3) { break; } }
    return r + " for" + n;
}

# the same with calls that the compiler knows
list<string> sub known(int i) {
    list<string> r = ();
    Values v();
    if (f_nan(tmp(i))) { push r, "nan"; }
    if (f_large(tmp(i))) { push r, "large"; }
    if (f_minus_inf(tmp(i)) && f_inf(tmp(i))) { push r, "infinite"; }
    if (f_zero(tmp(i)) || f_minus_zero(tmp(i))) { push r, "zero"; }
    if (f_small(tmp(i))) { push r, "small"; }
    if (i_large(tmp(i))) { push r, "large int"; }
    if (i_bits(tmp(i))) { push r, "bits"; }
    if (v.get(tmp(i))) { push r, "method"; }
    if (v.member(tmp(i))) { push r, "member"; }
    if (Values::sget(tmp(i))) { push r, "static method"; }
    if (sqrt(-1.0 * tmp(i).size())) { push r, "builtin"; }
    if (f_optional(tmp(i))) { push r, "optional"; }
    if (z_null(tmp(i))) { push r, "null"; }
    code c = float sub (string s) { return sqrt(-1.0 * s.size()); };
    if (c(tmp(i))) { push r, "closure"; }
    int n = 0;
    while (f_nan(tmp(i))) { if (++n == 3) { break; } }
    do { if (++n == 6) { break; } } while (f_nan(tmp(i)));
    for (; f_large(tmp(i)); ++n) { if (n == 9) { break; } }
    push r, "loops " + n;
    push r, f_nan(tmp(i)) ? "first" : "second";
    @assert(f_nan(tmp(i)));
    @assert(i_large(tmp(i)));
    switch (f_large(tmp(i))) { case 1: push r, "one"; break; default: push r, "default"; }
    switch (f_part(tmp(i))) { case 0.25: push r, "part"; break; default: push r, "default"; }
    switch (i_large(tmp(i))) { case 1: push r, "one"; break; default: push r, "default"; }
    # the value of a member, an element and a key of a temporary
    if ((f_nan(tmp(i)), f_large(tmp(i)))[0]) { push r, "element"; }
    if ({"a": f_nan(tmp(i))}.a) { push r, "key"; }
    return r;
}

# the same with a float in a local variable, which native code keeps as a plain float
string sub local(float f0) {
    float f = f0;
    string r = "";
    if (f) { r += "if "; } else { r += "else "; }
    if (!f) { r += "not "; }
    if (f && True) { r += "and "; }
    if (f || False) { r += "or "; }
    r += f ? "first " : "second ";
    int n = 0;
    while (f) { if (++n == 3) { break; } }
    r += "while" + n;
    n = 0;
    do { if (++n == 3) { break; } } while (f);
    r += " do" + n;
    for (n = 0; f; ++n) { if (n == 3) { break; } }
    r += " for" + n;
    try {
        @assert(f);
        r += " assert";
    } catch (hash<ExceptionInfo> ex) {
        r += " " + ex.err;
    }
    bool b = f && True;
    softbool s = f;
    r += sprintf(" %y %y %y %y %y", b, !f, s, f.toBool(), boolean(f));
    # a value that is computed in the condition
    r += f * 2.0 ? " product" : " no product";
    r += (f ?* 1.0) == 1.0 ? " default" : " itself";
    list<float> l = (f, 1.0);
    r += sprintf(" map %d select %d", (map $1, l, $1).size(), (select l, $1).size());
    # variables of other types, a key and an element
    *float o = f0;
    if (o) { r += " optional"; }
    auto a = f0;
    if (a) { r += " auto"; }
    hash<auto> h = {"a": f0};
    if (h.a) { r += " key"; }
    if (l[0]) { r += " element"; }
    return r;
}

int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach hash<auto> h in ({
        "nan": \f_nan(), "minus nan": \f_nan2(), "infinite": \f_inf(), "minus infinite": \f_minus_inf(),
        "large": \f_large(), "small": \f_small(), "part": \f_part(), "zero": \f_zero(), "minus zero": \f_minus_zero(),
        "large int": \i_large(), "minus large int": \i_minus(), "bits": \i_bits(), "one": \i_one(),
        "int zero": \i_zero(), "number": \n_part(), "number zero": \n_zero(), "text": \s_text(), "text 0": \s_zero(),
        "no text": \s_none(), "date": \d_day(), "no date": \d_none(), "binary": \b_some(), "list": \l_some(),
        "empty list": \l_none(), "hash": \h_some(), "empty hash": \h_none(), "true": \o_true(), "false": \o_false(),
        "optional": \f_optional(), "null": \z_null(),
    }.pairIterator()) {
        printf("%s: %s\n", h.key, conditions(h.value, i));
    }
    printf("known: %y\n", known(i));
    foreach hash<auto> h in ({
        "nan": f_nan("a"), "minus nan": f_nan2("a"), "infinite": f_inf("a"), "minus infinite": f_minus_inf("a"),
        "large": f_large("a"), "small": f_small("a"), "part": f_part("a"), "zero": f_zero("a"),
        "minus zero": f_minus_zero("a"),
    }.pairIterator()) {
        printf("local %s: %s\n", h.key, local(h.value));
    }
    Buffers<buffer<int64>> b();
    printf("buffers: %s, %s\n", b.compare(new buffer<int64>((1, 2, i)), new buffer<int64>((1, 2, i))),
        b.same(new buffer<int64>((1, 2, i)), new buffer<int64>((1, 2, i))));
}
