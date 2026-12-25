#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# The changes that functions, methods and constructors make to top-level variables, and what they read from them

%modern

class Box {
    private {
        auto v;
        int n;
    }
    constructor(int n0) {
        n = n0;
        seen_int = n0;
    }
    int getN() {
        return n;
    }
    auto set(auto x) {
        v = x;
        seen = x;
        return v;
    }
}

class Plain {
    private {
        int n;
    }
    constructor(int n0) {
        n = n0;
    }
    int getN() {
        return n;
    }
}

int seen_int = 0;
auto! seen;
int a = 0;
int b = 0;
float f = 0.0;
bool flag = False;
string s = "";
list<auto> l = ();
hash<auto> h = {};
Plain obj(1);

int sub ident(int i) { a = i; return i; }
int sub twice(int i) { a = i * 2; return a; }
int sub count(int i) { ++b; return i; }
int sub count_two(int i) { b = i; ++b; return b; }
int sub two(int i) { a = i; b = i + 1; return i; }
int sub nested(int i) { return ident(i) + twice(i + 1); }
int sub branch(int i) { if (i > 5) { a = 100; return i; } a = 200; return -i; }
int sub cond(int i) { a = i; return i > 5 ? i : -i; }
bool sub test(int i) { a = i; return i > 5; }
bool sub set_flag(bool x) { flag = x; return x; }
float sub fident(float x) { f = x; return x; }
float sub ftwice(float x) { f = x * 2.0; return f; }
string sub sident(string x) { s = x; return x; }
string sub sadd(string x) { s = x + "!"; return s; }
int sub ssize(string x) { a = x.size(); return a; }
list<auto> sub lident(list<auto> x) { l = x; return x; }
int sub lsize(list<auto> x) { a = x.size(); return x.size(); }
hash<auto> sub hident(hash<auto> x) { h = x; return x; }
auto sub aident(auto x) { seen = x; return x; }
auto sub awrap(auto x) { return aident(x); }
int sub hkey(hash<auto> x) { a = x.k; return a; }
int sub read_a() { return a; }
int sub read_a_plus(int i) { return a + i; }
float sub read_f() { return f; }
string sub read_s() { return s; }
bool sub read_flag() { return flag; }
int sub read_l() { return l.size(); }
auto sub read_h() { return h.k; }
int sub read_obj() { return obj.getN(); }
Plain sub new_obj(int i) { obj = new Plain(i); return obj; }
nothing sub reset() { a = b = 0; f = 0.0; s = ""; flag = False; l = (); h = {}; remove seen; seen_int = 0; }

string sub state() {
    return sprintf("a=%y b=%y f=%y s=%y flag=%y l=%y h=%y seen=%y int=%y", a, b, f, s, flag, l, h, seen, seen_int);
}

sub show(string name, auto rv) {
    printf("%s: %y %s\n", name, rv, state());
    reset();
}

show("ident", ident(3));
show("twice", twice(3));
show("count", count(3));
show("count_two", count_two(3));
show("two", two(3));
show("nested", nested(3));
show("branch 1", branch(3));
show("branch 2", branch(7));
show("cond", cond(7));
show("test", test(7));
show("set_flag", set_flag(True));
show("fident", fident(1.5));
show("ftwice", ftwice(1.5));
show("sident", sident("x"));
show("sadd", sadd("x"));
show("ssize", ssize("abc"));
show("lident", lident((1, 2)));
show("lsize", lsize((1, 2, 3)));
show("hident", hident({"k": 1}));
show("aident", aident("v"));
show("awrap", awrap("w"));
show("hkey", hkey({"k": 7}));

# the result is not used
ident(4); show("ident, no result", 0);
aident(4); show("aident, no result", 0);
fident(4.5); show("fident, no result", 0);

# in loops and operators
show("map", (map ident($1), (1, 2, 3)));
show("map, aident", (map aident($1), (1, 2, 3)));
show("select", (select (1, 6, 7, 2), test($1)));
show("foldl", (foldl ident($1) + ident($2), (1, 2, 3)));
{
    int sum = 0;
    for (int i = 0; i < 10; ++i) {
        sum += ident(i) + read_a() + a;
    }
    show("for", sum);
}
{
    int sum = 0;
    foreach int i in (1..5) {
        sum += twice(i) * 10 + a;
        count_two(i);
        sum += b;
    }
    show("foreach", sum);
}
{
    int i = 0;
    while (count(i) < 5) {
        ++i;
    }
    show("while", i);
}

# a function reads what the caller changes
{
    list<auto> rv;
    a = 5; rv += read_a(); a = 6; rv += read_a(); ++a; rv += read_a_plus(1); a += 10; rv += read_a();
    f = 1.5; rv += read_f(); f += 1.0; rv += read_f();
    s = "a"; rv += read_s(); s += "b"; rv += read_s();
    flag = True; rv += read_flag(); flag = False; rv += read_flag();
    l = (1,); rv += read_l(); l += 2; rv += read_l();
    h.k = "x"; rv += read_h(); h.k = "y"; rv += read_h();
    show("reads", rv);
}
{
    list<auto> rv;
    for (int i = 0; i < 4; ++i) {
        a = i;
        rv += read_a();
        a += read_a_plus(i);
        rv += read_a();
    }
    show("reads in a loop", rv);
}

# objects
{
    Box box(9);
    show("constructor", box.getN());
    show("setter", box.set("m"));
    show("setter 2", (map box.set($1), (1, 2)));
}
printf("obj %d %d\n", obj.getN(), read_obj());
new_obj(5);
printf("obj %d %d\n", obj.getN(), read_obj());
Plain obj2(7);
int sub read_obj2() { return obj2.getN(); }
printf("obj2 %d\n", obj2.getN());
printf("obj2 %d\n", read_obj2());
