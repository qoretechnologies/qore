# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# The same calls run in a program and in a compiled module (qore#9756).

class Parent {
    static string reply(int n, string fmt, ...) { return "format"; }
    static string reply(int n, *data body, *hash<auto> hdr) { return "data"; }
    string method(int n, string fmt, ...) { return "parent"; }
    string method(int n, *data body, *hash<auto> hdr) { return "other"; }
    static string pick(string s) { return "string"; }
    static string byRef(reference<string> s) { return "ref"; }
    private static string hidden(string s) { return "private"; }
}

class Child inherits Parent {
    static string reply(int n, auto body, *hash<auto> hdr) { return "body"; }
    string method(int n, auto body, *hash<auto> hdr) { return "method"; }
    static string pick(int n) { return "int"; }
    static string byRef(auto v) { return "value"; }
    static string hidden(auto v) { return "visible"; }
    string inside(string s) {
        return method(1, "x" + s) + "/" + self.method(1, "x" + s) + "/" + reply(1, "x" + s);
    }
}

class Second {
    static string reply(int n, string s) { return "second"; }
}

class Multi inherits Parent, Second {
    static string reply(int n, auto body, *hash<auto> hdr) { return "multi"; }
}

class AbstractBase {
    abstract string method(int n, string s);
}

class Concrete inherits AbstractBase {
    string method(int n, string s) { return "concrete"; }
}

class BuiltinChild inherits Queue<string> {
    push(auto value) { }
    int check(string s) {
        push("x" + s);
        return size();
    }
}

class Construct {
    public { string result; }
    constructor(string s) { result = "string"; }
    constructor(auto v) { result = "auto"; }
}

class SubConstruct inherits Construct {
    constructor(string s) : Construct("x" + s) { }
}

string sub fn(string s) { return "string"; }
string sub fn(auto v) { return "auto"; }

public class Check {
    static run(string s) {
        Child c();
        code f = \Child::reply();
        code m = \c.method();
        printf("static %s %s %s %s\n", Child::reply(1, "x" + s), Child::reply(1, s[0..0]),
            Child::reply(1, s), Child::reply(1, "x" + s, {"k": 1}));
        printf("instance %s %s\n", c.inside(s), c.method(1, "x" + s));
        printf("references %s %s %s\n", f(1, "x" + s), m(1, "x" + s), Child::byRef(\s));
        printf("parents %s %s %s %s %d\n", Child::pick("x" + s), Child::hidden("x" + s),
            Multi::reply(1, "x" + s), (new Concrete()).method(1, "x" + s), (new BuiltinChild()).check(s));
        printf("constructors %s %s function %s\n", (new Construct("x" + s)).result,
            (new SubConstruct(s)).result, fn("x" + s));
    }
}
