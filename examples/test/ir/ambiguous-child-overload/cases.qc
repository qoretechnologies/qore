# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

class Parent {
    string m(string v, ...) { return "parent"; }
    static string f(string v, ...) { return "parent"; }
    string take(string v, int i) { return "both"; }
}

class Child inherits Parent {
    string m(*string v) { return "child"; }
    string m(softlist<auto> v) { return "list"; }
    static string f(*string v) { return "child"; }
    static string f(softlist<auto> v) { return "list"; }
    string take(*string v) { return "one"; }
    string take(softlist<auto> v) { return "list"; }

    string inside(string v) {
        return m(v) + "/" + self.m(v) + "/" + f(v) + "/" + Parent::m(v) + "/" + Parent::f(v);
    }
}

# The search must finish the class before deciding whether to defer.
class Later inherits Parent {
    string m(*string v) { return "optional"; }
    string m(softlist<auto> v) { return "list"; }
    string m(string v) { return "exact"; }
}

class Other {
    string m(string v) { return "other"; }
}

class Multi inherits Child, Other {}

class Generic<T> inherits Parent {
    string m(*T v) { return "generic"; }
    string m(softlist<auto> v) { return "list"; }
}

class Construct {
    public { string result; }
    constructor(*string v) { result = "child"; }
    constructor(softlist<auto> v) { result = "list"; }
}

class SubConstruct inherits Construct {
    constructor(string v) : Construct(v) {}
}

public class Check {
    static run(string v, auto a) {
        Child c();
        code f = \Child::f();
        code m = \c.m();
        printf("method %s %s %s %s\n", c.m(v), Child::f(v), c.inside(v), c.m(a));
        printf("references %s %s\n", f(v), m(v));
        printf("parents %s %s %s %s\n", (new Multi()).m(v), (new Generic<string>()).m(v),
            (new SubConstruct(v)).result, c.take(v, 1));
        printf("named %s %s\n", c.m(v: v), Child::f(v: v));
        printf("exact %s\n", (new Later()).m(v));
    }
}
