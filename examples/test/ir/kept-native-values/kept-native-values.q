#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# ints and floats that a statement computes, with a temporary of its own, and stores in a local variable, hash or list,
# and that a later statement reads: kept-native-values.qtest runs it in every execution mode, where its output must be
# that of the AST interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

hashdecl HI { int a = 1; int b = 2; }
hashdecl HF { float a = 1.0; }

string sub tmp(int i) { return "a string that is made when the code runs " + (i % 10); }
int sub mask(string s) { return s ? (1 << 60) | 0xffff : 0; }
int sub one(int b, string s) { return b + 5; }
float sub part(float x, string s) { return x * 1.5; }
auto sub idt(auto v) { return v; }

# other values are made between the statements
our list<auto> kept;
sub other() { kept = (map (1 << 60) + $1, (1, 2, 3, 4, 5, 6)) + (map $1 * 1.5, (1, 2, 3, 4, 5, 6)); }

# ints
int sub i_hash(int b, int i) {
    hash<string, int> h = {"a": b & mask(tmp(i)), "b": 1};
    h.a = b & mask(tmp(i));
    return h.a;
}
int sub i_hash_later(int b, int i) { hash<string, int> h = {"a": 1}; h.a = b & mask(tmp(i)); other(); return h.a; }
int sub i_or(int b, int i) { hash<string, int> h = {"a": 1}; h.a = b | mask(tmp(i)); other(); return h.a; }
int sub i_xor(int b, int i) { hash<string, int> h = {"a": 1}; h.a = b ^ mask(tmp(i)); other(); return h.a; }
int sub i_shift(int b, int i) { hash<string, int> h = {"a": 1}; h.a = tmp(i).size() << 50; other(); return h.a; }
int sub i_plus(int b, int i) { hash<string, int> h = {"a": 1}; h.a = b + mask(tmp(i)); other(); return h.a; }
int sub i_times(int b, int i) { hash<string, int> h = {"a": 1}; h.a = (b >> 4) * tmp(i).size(); other(); return h.a; }
int sub i_minus(int b, int i) { hash<string, int> h = {"a": 1}; h.a = -(b + tmp(i).size()); other(); return h.a; }
int sub i_call(int b, int i) { hash<string, int> h = {"a": 1}; h.a = one(b, tmp(i)); other(); return h.a; }
int sub i_small(int b, int i) { hash<string, int> h = {"a": 1}; h.a = 7 & mask(tmp(i)); other(); return h.a; }
int sub i_plus_equals(int b, int i) { hash<string, int> h = {"a": 1}; h.a += b & mask(tmp(i)); other(); return h.a; }
int sub i_untyped(int b, int i) { hash<auto> h = {"a": 1}; h.a = b & mask(tmp(i)); other(); return h.a; }
int sub i_auto(int b, int i) { auto h = {"a": 1, "b": 2}; h.a = b & mask(tmp(i)); other(); return h.a; }
int sub i_hashdecl(int b, int i) { hash<HI> h = <HI>{"a": 3}; h.a = b & mask(tmp(i)); other(); return h.a; }
int sub i_list(int b, int i) { list<int> l = (1, 2); l[0] = b & mask(tmp(i)); other(); return l[0]; }
int sub i_list_last(int b, int i) { list<int> l = (1, 2); l[1] = b & mask(tmp(i)); other(); return l[1] - l[0]; }
int sub i_loop(int b, int i) {
    hash<string, int> h = {"a": 1};
    int s = 0;
    for (int j = 0; j < 3; ++j) { h.a = b & mask(tmp(i)); s ^= h.a; other(); }
    return s + h.a;
}
int sub i_if(int b, int i) {
    hash<string, int> h = {"a": 1};
    if (i % 2) { h.a = b & mask(tmp(i)); } else { h.a = b | mask(tmp(i)); } other();
    return h.a & 0xfff;
}
int sub i_try(int b, int i) {
    hash<string, int> h = {"a": 1};
    try { h.a = b & mask(tmp(i)); other(); } catch () { } return h.a;
}
int sub i_exit(int b, int i) {
    hash<string, int> h = {"a": 1};
    { on_exit other(); h.a = b & mask(tmp(i)); }
    return h.a;
}
int sub i_two(int b, int i) {
    hash<string, int> h = {"a": 1, "b": 2};
    h.a = b & mask(tmp(i));
    h.b = h.a;
    h.a = 5;
    other();
    return h.b + h.a;
}
int sub i_condition(int b, int i) {
    hash<string, int> h = {"a": 1};
    h.a = b & mask(tmp(i));
    if (h.a) { other(); return h.a; } return 0;
}
auto sub i_argument(int b, int i) { hash<string, int> h = {"a": 1}; h.a = b & mask(tmp(i)); other(); return idt(h.a); }
auto sub i_member(int b, int i) {
    hash<string, int> h = {"a": 1};
    h.a = b & mask(tmp(i));
    other();
    return (h.a, {"k": h.a});
}
int sub i_local(int b, int i) { int v = 1; v = b & mask(tmp(i)); other(); return v; }

# floats
float sub f_hash(float x, int i) { hash<string, float> h = {"a": 1.0}; h.a = x * tmp(i).size(); other(); return h.a; }
float sub f_minus(float x, int i) {
    hash<string, float> h = {"a": 1.0};
    h.a = -(x * tmp(i).size());
    other();
    return h.a;
}
float sub f_call(float x, int i) { hash<string, float> h = {"a": 1.0}; h.a = part(x, tmp(i)); other(); return h.a; }
float sub f_plus_equals(float x, int i) {
    hash<string, float> h = {"a": 1.0};
    h.a += x * tmp(i).size();
    other();
    return h.a;
}
float sub f_untyped(float x, int i) { hash<auto> h = {"a": 1.0}; h.a = x * tmp(i).size(); other(); return h.a; }
float sub f_hashdecl(float x, int i) { hash<HF> h = <HF>{"a": 3.0}; h.a = x * tmp(i).size(); other(); return h.a; }
float sub f_list(float x, int i) { list<float> l = (1.0, 2.0); l[1] = x * tmp(i).size(); other(); return l[1]; }
float sub f_loop(float x, int i) {
    list<float> l = (1.0, 2.0);
    float s = 0.0;
    for (int j = 0; j < 2; ++j) { l[j] = x * tmp(i).size(); s += l[j]; }
    return s;
}

# bools
bool sub b_hash(int b, int i) { hash<string, bool> h = {"a": False}; h.a = b < mask(tmp(i)) + b; other(); return h.a; }

list<code> ints = (\i_hash(), \i_hash_later(), \i_or(), \i_xor(), \i_shift(), \i_plus(), \i_times(), \i_minus(),
    \i_call(), \i_small(), \i_plus_equals(), \i_untyped(), \i_auto(), \i_hashdecl(), \i_list(), \i_list_last(),
    \i_loop(), \i_if(), \i_try(), \i_exit(), \i_two(), \i_condition(), \i_argument(), \i_member(), \i_local(),
    \b_hash());
list<code> floats = (\f_hash(), \f_minus(), \f_call(), \f_plus_equals(), \f_untyped(), \f_hashdecl(), \f_list(),
    \f_loop());

int rounds = (ARGV[0] ?? "1").toInt();
for (int i = 0; i < rounds; ++i) {
    # an int of more than 48 bits, a time in microseconds, a small int
    foreach int b in ((1 << 60) + 7, 1766522222123456, 12) {
        foreach code c in (ints) {
            auto v = c(b, i);
            other();
            printf("int %d %d: %y\n", b, $#, v);
        }
    }
    foreach float x in (1.5, -1.5e300, -7.0e305, 7.0e305) {
        foreach code c in (floats) {
            auto v = c(x, i);
            other();
            printf("float %g %d: %y\n", x, $#, v);
        }
    }
}
