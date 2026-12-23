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
    # qore#9765: a string result can be bound even when the parent accepts NOTHING.
    string expressions(string s, int i, bool c) {
        return reply(i, "x" + i) + "/" + method(i, "a" + s + "b") + "/" + self.method(i, s[99..99])
            + "/" + Child::reply(i, c ? "x" + s : s);
    }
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

class AccessBase {
    static string restricted(int n) { return "base"; }
    static string plain(auto v) { return "base"; }
    static string defaulted(auto v) { return "base"; }
    static string internalCall(auto v) { return "base"; }
    string instance(auto v) { return "base"; }
}

class AccessChild inherits AccessBase {
    private static string restricted(string s) { return "own"; }
    private static string plain(string s) { return "own"; }
    private static string defaulted(string s, string tail = "default") { return tail; }
    private:internal static string internalCall(string s) { return "internal"; }
    private string instance(string s) { return "own"; }

    static string fromStatic(string s) {
        return plain("x" + s) + "/" + defaulted("x" + s) + "/" + internalCall("x" + s);
    }

    string fromMethod(string s) {
        code f = string sub () { return plain("x" + s); };
        string first = AccessChild::internalCall("x" + s);
        string second = internalCall("y" + s);
        code after = string sub () { return internalCall("z" + s); };
        return first + "/" + second + "/" + after() + "/" + AccessChild::plain("x" + s) + "/" + defaulted("x" + s) + "/" + AccessChild::internalCall("x" + s)
            + "/" + instance("x" + s) + "/" + f();
    }
}

class AccessGrandchild inherits AccessChild {
    string fromSubclass(string s) {
        return plain("x" + s) + "/" + internalCall("x" + s);
    }
}

class FirstBase {
    static string which(string s) { return "first"; }
}

class OtherBase {
    static string which(auto v) { return "other"; }
}

class TwoBases inherits private FirstBase, OtherBase {
    static string which(int i) { return "int"; }
    static string test(string s) { return which("x" + s); }
}

string sub outside(auto v) {
    try {
        return AccessChild::restricted(v);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " " + ex.desc;
    }
}

class ClosureBase {
    static string access(*auto v, ...) { return "base"; }
}

class ClosureChild inherits ClosureBase {
    private:internal static string access() { return "own"; }
    static code exported() {
        return string sub () {
            code nested = string sub () { return ClosureChild::access(); };
            return nested();
        };
    }
    static string invoke(code c) { return c(); }
    static string direct() {
        code nested = string sub () { return ClosureChild::access(); };
        return nested();
    }
}

class Outsider {
    static string test() {
        code nested = string sub () { return ClosureChild::access(); };
        return nested() + "/" + ClosureChild::invoke(nested);
    }
}

string sub fromOutside() {
    code nested = string sub () { return ClosureChild::access(); };
    code exported = ClosureChild::exported();
    return nested() + "/" + exported();
}

class PrivatePath inherits private:internal ClosureBase {
    static string access(int i) { return "own"; }
    static string nested() {
        code outer = string sub () {
            code inner = string sub () { return PrivatePath::access(); };
            return inner();
        };
        return outer();
    }
}

class DefaultBase {
    static string value(*int i) { return "base"; }
}

class DefaultChild inherits DefaultBase {
    private:internal static string value() { return "own"; }
    string read(string s = DefaultChild::value()) { return s; }
}

# Base constructor arguments are restored outside the method body.
class Fallback {
    static string value(*int i) { return "base"; }
}

class Receiver {
    public { string arg; }
    constructor(string s) { arg = s; }
}

class Direct inherits Fallback, Receiver {
    private:internal static string value() { return "own"; }
    public const Test = Direct::value();
    public { string member = Direct::value(); static string shared = Direct::value(); }
    constructor() : Receiver(Direct::value()) {}
}

class Middle inherits Fallback {
}

class Indirect inherits Middle, Receiver {
    private:internal static string value() { return "indirect"; }
    constructor() : Receiver(Indirect::value()) {}
}

class ViaClosure inherits Fallback, Receiver {
    private:internal static string value() { return "closure"; }
    constructor() : Receiver((string sub () { return ViaClosure::value(); })()) {}
}

hashdecl Init {
    string item = Direct::value();
}



class ValueKind {
    static string kind(string s) { return "string"; }
    static string kind(list<auto> l) { return "list"; }
    static string kind(int i) { return "int"; }
    static string kind(nothing n) { return "nothing"; }

    # On the second iteration the string variable is absent, so s + i gives an int.
    static string removed(string s, bool c) {
        string result = "";
        for (int i = 0; i < 2; ++i) {
            result += kind(s + i) + "/" + kind("x" + s) + "/" + kind(c ? "x" + s : s) + "/";
            remove s;
        }
        return result;
    }

    static string check(string s, *string opt, auto v, list<auto> l) {
        return kind("x" + l) + "/" + kind(l + "x") + "/" + kind("x" + v) + "/" + kind(exists opt ? "x" + s : opt)
            + "/" + kind(s[99..99]);
    }
}

public class Check {
    static string foreign(auto v) {
        try {
            return AccessChild::restricted(v);
        } catch (hash<ExceptionInfo> ex) {
            return ex.err + " " + ex.desc;
        }
    }

    static run(string s) {
        AccessGrandchild g();
        printf("access %s %s %s %s %s\n", AccessChild::fromStatic(s), g.fromMethod(s), g.fromSubclass(s),
            AccessChild::plain("x" + s), TwoBases::test(s));
        printf("errors %s / %s\n", foreign(s), outside(s));
        printf("closures %s %s %s %s\n", PrivatePath::nested(), ClosureChild::direct(), Outsider::test(),
            fromOutside());
        printf("default %s\n", (new DefaultChild()).read());
        Direct d();
        hash<Init> h();
        printf("init %s %s %s %s %s %s %s\n", d.arg, (new Indirect()).arg, (new ViaClosure()).arg,
            d.member, Direct::shared, Direct::Test, h.item);
        Child c();
        code f = \Child::reply();
        code m = \c.method();
        printf("static %s %s %s %s\n", Child::reply(1, "x" + s), Child::reply(1, s[0..0]),
            Child::reply(1, s), Child::reply(1, "x" + s, {"k": 1}));
        printf("instance %s %s\n", c.inside(s), c.method(1, "x" + s));
        printf("expressions %s %s\n", c.expressions(s, 1, True), c.expressions("", 2, False));
        printf("values %s %s\n", ValueKind::check(s, NOTHING, (1,), (1,)), ValueKind::check(s, s, s, (1,)));
        printf("removed %s\n", ValueKind::removed(s, False));
        printf("references %s %s %s\n", f(1, "x" + s), m(1, "x" + s), Child::byRef(\s));
        printf("parents %s %s %s %s %d\n", Child::pick("x" + s), Child::hidden("x" + s),
            Multi::reply(1, "x" + s), (new Concrete()).method(1, "x" + s), (new BuiltinChild()).check(s));
        printf("constructors %s %s function %s\n", (new Construct("x" + s)).result,
            (new SubConstruct(s)).result, fn("x" + s));
    }
}
