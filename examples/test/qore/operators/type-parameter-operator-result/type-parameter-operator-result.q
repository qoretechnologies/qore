#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# operators on values of a type parameter: the type of the result is known only when the code runs;
# type-parameter-operator-result.qtest runs it in every execution mode, where its output must be that of the AST
# interpreter; the argument is the number of rounds

%modern
%disable-all-warnings

hashdecl HD { int a = 1; string b = "b"; }
class O { public { int v; } constructor(int i) { v = i; } }

string sub taken(int i) { return "int"; }
string sub taken(float f) { return "float"; }
string sub taken(number n) { return "number"; }
string sub taken(string s) { return "string"; }
string sub taken(auto a) { return "other"; }

string sub show(auto v) {
    return v.typeCode() == NT_OBJECT ? "object " + v.v : sprintf("%s %y", v.fullType(), v);
}

class C<T> {
    private { *T m; }

    # the result as a condition
    string ifv(T x, T y) { if (x + y) { return "yes"; } return "no"; }
    string ifo(*T x, *T y) { if (x + y) { return "yes"; } return "no"; }
    string ifu(T x, T y) { union<T, bool> u = x; if (u + y) { return "yes"; } return "no"; }
    string ifm(T x) { m = x; if (m + m) { return "yes"; } return "no"; }
    string ifn(T x, T y) { if (!(x + y)) { return "yes"; } return "no"; }
    string ifa(T x, T y) { if ((x + y) && (y + x)) { return "yes"; } return "no"; }
    string ifr(T x, T y) { if ((x + y) || (y + x)) { return "yes"; } return "no"; }
    string ifq(T x, T y) { return (x + y) ? "yes" : "no"; }
    string ifl(T x) { list<T> l = (x, x); if (l[0] + l[1]) { return "yes"; } return "no"; }
    string ifs(T x, T y) { if (x - y) { return "yes"; } return "no"; }
    string ifp(T x) { if (x * 2) { return "yes"; } return "no"; }
    string iff(T x) { if (x * 2.5) { return "yes"; } return "no"; }
    string ife(T x, T y) { if (x == y) { return "yes"; } return "no"; }
    int whilev(T x, T y) { int i = 0; while (x + y) { if (++i > 2) { break; } } return i; }
    int dov(T x, T y) { int i = 0; do { if (++i > 2) { break; } } while (x + y); return i; }
    int forv(T x, T y) { int i = 0; for (; x + y; ++i) { if (i > 2) { break; } } return i; }
    string switchv(T x, T y) {
        switch (x + y) { case 3: return "three"; case "ab": return "ab"; default: return "other"; }
    }

    # the result as a value
    auto add(T x, T y) { return x + y; }
    auto addv(T x, T y) { auto r = x + y; return r; }
    auto sum(T x, T y) {
        auto r = x;
        for (int i = 0; i < 3; ++i) { r = r + y; if (r + x) { r = r + x; } }
        return r;
    }
    auto addi(T x) { return x + 1; }
    auto div(T x, T y) { return x / y; }
    auto divi(T x) { return x / 2; }
    auto divf(T x) { return x / 2.5; }
    auto muli(T x) { return x * 2; }
    auto mulf(T x) { return x * 2.5; }
    auto unused(T x, T y) { (x + y).typeCode(); return x; }
    # the variant of a function that takes it
    string arg(T x, T y) { return taken(x + y) + " " + taken(x + 1) + " " + taken(x * 2.5); }
    string argd(T x, T y) { return taken(x / y) + " " + taken(x / 2) + " " + taken(x / 2.5); }
    string argr(T x) { return taken(x % 3); }
    # the variant of a function that takes the value of a compound assignment
    string argpe(T x, T y) { return taken(x += y); }
    string argme(T x, T y) { return taken(x -= y); }
    string argte(T x) { return taken(x *= 2.5); }
    string argtn(T x) { return taken(x *= 2n); }
    string argde(T x) { return taken(x /= 2.5); }
    string argre(T x) { return taken(x %= 3); }
    # a variable of a type
    auto inti(T x) { int i = x + 1; return i; }
    auto floatf(T x) { float f = x * 2.5; return f; }
    T same(T x, T y) { T z = x + y; return z; }

    list<string> all(T x, T y) {
        list<string> l = ();
        foreach string f in (("ifv", "ifo", "ifu", "ifn", "ifa", "ifr", "ifq", "ifs", "ife", "whilev", "dov", "forv",
                "switchv", "add", "addv", "sum", "unused", "arg", "same",
                "div", "argd", "argpe", "argme")) {
            push l, run(f, (x, y));
        }
        foreach string f in (("ifm", "ifl", "ifp", "iff", "addi", "muli", "mulf", "inti", "floatf", "divi", "divf",
                "argr", "argte", "argtn", "argde", "argre")) {
            push l, run(f, (x,));
        }
        return l;
    }

    private string run(string f, list<auto> args) {
        try {
            return f + " " + show(call_object_method_args(self, f, args));
        } catch (hash<ExceptionInfo> ex) {
            return f + " " + ex.err;
        }
    }
}

# the same with a type parameter of a function
string sub fifv<T>(T x, T y) { if (x + y) { return "yes"; } return "no"; }
int sub fwhilev<T>(T x, T y) { int i = 0; while (x + y) { if (++i > 2) { break; } } return i; }
auto sub fadd<T>(T x, T y) { return x + y; }
string sub fall<T>(T x, T y) { return sprintf("%s %d %s", fifv(x, y), fwhilev(x, y), show(fadd(x, y))); }

# the value of a compound assignment to an untyped variable, to one that can have no value, and to unions with number
# or date
string sub untyped(auto x) { auto y = x; return taken(x *= 2.5) + " " + taken(y /= 2.5); }
string sub ornothing(*number x) { *number y = x; return taken(x *= 2.5) + " " + taken(y /= 2.5); }
string sub unions(number x, date d) {
    union<number, float> u = x;
    union<number, float> v = x;
    union<date, float> w = d;
    return taken(u *= 2.5) + " " + taken(v /= 2.5) + " " + taken(w *= 2.5);
}

int rounds = (ARGV[0] ?? "1").toInt();
# not a constant, so that the values are made when the code runs
string t = "text " + ARGV.typeCode();
for (int i = 0; i < rounds; ++i) {
    list<hash<auto>> h = (
        {"n": "int", "l": (new C<int>()).all(1, 2)},
        {"n": "large int", "l": (new C<int>()).all(1 << 60, 5)},
        {"n": "zero", "l": (new C<int>()).all(1, -1)},
        {"n": "float", "l": (new C<float>()).all(1.5, 2.5)},
        {"n": "number", "l": (new C<number>()).all(1234567.5n, 2n)},
        {"n": "string", "l": (new C<string>()).all("a", "b")},
        {"n": "long string", "l": (new C<string>()).all("a string that is longer " + t, "another string " + t)},
        {"n": "empty string", "l": (new C<string>()).all("", "")},
        {"n": "date", "l": (new C<date>()).all(2026-12-23Z, 1D)},
        {"n": "binary", "l": (new C<binary>()).all(<0102030405060708090a>, <0b0c>)},
        {"n": "list", "l": (new C<list<auto>>()).all((1, t), (2, {"a": t}))},
        {"n": "list<int>", "l": (new C<list<int>>()).all((1, 2), (3, 4))},
        {"n": "empty list", "l": (new C<list<auto>>()).all((), ())},
        {"n": "hash", "l": (new C<hash<auto>>()).all({"a": t}, {"b": 1})},
        {"n": "hashdecl", "l": (new C<hash<HD>>()).all(new hash<HD>({"b": t}), new hash<HD>({"a": 2}))},
        {"n": "object", "l": (new C<O>()).all(new O(1), new O(2))},
    );
    foreach hash<auto> e in (h) {
        printf("%s:\n%s", e.n, foldl $1 + $2, (map "  " + $1 + "\n", e.l));
    }
    printf("functions: %y\n", (fall(1, 2), fall("a " + t, "b"), fall((1, t), (2, 3)), fall({"a": t}, {"b": t}),
        fall(1.5n, 2n)));
    printf("untyped: %s, %s; or nothing: %s\n", untyped(3n), untyped(3), ornothing(3n));
    printf("unions: %s\n", unions(3n, 2D));
}
