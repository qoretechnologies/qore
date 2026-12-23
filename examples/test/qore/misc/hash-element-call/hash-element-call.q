#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# calls x{"name"}() where the name is the name of a built-in hash method (hash-element-call.qtest, qore#9710): a hash
# calls the code that it holds under the name; any other value is called as x.name() is.  Each line gives
# "<round> <case>: <result or exception>"

%modern
%allow-weak-references

int evaluated = 0;
hash<auto> u_default = {"size": \stored()};

int sub arg(int i) {
    ++evaluated;
    return i;
}

string sub stored(*int i) {
    return exists i ? sprintf("stored %d", i) : "stored";
}

# the built-in methods of a class with a method, a private method, a static method, a member with code and methodGate()
class Methods {
    public {
        code val = string sub () { return "code of a member"; };
    }

    private {
        string s = "m";
    }

    string size() {
        return "method size " + s;
    }

    string get(int a, int b = 2) {
        return sprintf("method get %d %d", a, b);
    }

    static string lsize() {
        return "static method lsize";
    }

    private string type() {
        return "private method type";
    }

    string callPrivate(Methods other) {
        return other{"type"}() + ", " + self{"type"}();
    }
}

class Unassigned {
    public {
        hash<auto> h;
        hash<string, code> c;
    }
}

code sub r_size(auto x) {
    return \x{"size"}();
}

code sub ref_default(code x = \u_default{"size"}()) {
    return x;
}

class SubMethods inherits Methods {
    string size() {
        return "overriding " + Methods::size();
    }
}

class WithGate {
    auto methodGate(string name, ...) {
        return sprintf("gate %s %y", name, argv);
    }
}

# a class without methods of the names: its objects have the pseudo-methods of objects
class Plain {
    public {
        int a = 1;
        int b = 2;
    }
}

# a member with code; an argument of the call can remove or replace it
class MemberCode {
    public {
        auto size = string sub (auto a) { return sprintf("member %y", a); };
    }
}

# a private method and a member with code of the same name
class PrivateAndMember {
    public {
        auto size = string sub () { return "member"; };
    }

    private string size() {
        return "private method";
    }
}

class OtherClass {
    auto brace(auto x) { return x{"size"}(); }
    auto dot(auto x) { return x.size(); }
}

string sub remove_member(auto x) {
    remove x.size;
    return "removed";
}

string sub replace_member(auto x) {
    x.size = string sub (auto a) { return sprintf("replaced %y", a); };
    return "replaced";
}

class Holder {
    public {
        hash<auto> h;
        *hash<auto> weak;
        auto any;
        list<auto> l;
    }

    constructor(hash<auto> h) {
        self.h = h;
        any = h;
        l = (h, 5);
    }

    auto typed(int i) { return h{"size"}(i); }
    auto untyped(int i) { return any{"size"}(i); }
    auto element(int i) { return l[0]{"size"}(i); }
    auto element2() { return l[1]{"size"}(); }
}

hashdecl Decl {
    code<string(int)> get;
    *code size;
    int lsize = 1;
}

# receivers of declared types
auto sub t_hash(hash h) { return h{"size"}(arg(1)); }
auto sub t_hash_auto(hash<auto> h) { return h{"size"}(arg(2)); }
auto sub t_hash_opt(*hash<auto> h) { return h{"size"}(); }
auto sub t_hash_code(hash<string, code> h) { return h{"size"}(arg(3)); }
auto sub t_decl(hash<Decl> h) { return h{"get"}(arg(4)); }
auto sub t_decl_opt(hash<Decl> h) { return h{"size"}(); }
auto sub t_object(object o) { return o{"size"}(); }
auto sub t_methods(Methods o) { return o{"size"}(); }
auto sub t_methods_args(Methods o) { return o{"get"}(b: arg(5), a: arg(6)); }
auto sub t_string(string s) { return s{"size"}(); }
auto sub t_list(list<auto> l) { return l{"size"}(); }
auto sub t_int(int i) { return i{"typeCode"}(); }
# receivers without a declared type; the same calls with the dot
auto sub u_size(auto x) { return x{"size"}(); }
auto sub u_size_arg(auto x) { return x{"size"}(arg(7)); }
auto sub u_size_args(auto x) { return x{"size"}(arg(7), arg(8)); }
auto sub u_val(auto x) { return x{"val"}(); }
auto sub u_lsize(auto x) { return x{"lsize"}(); }
auto sub u_type(auto x) { return x{"type"}(); }
auto sub u_get(auto x) { return x{"get"}(arg(9)); }
auto sub u_get_named(auto x) { return x{"get"}(b: arg(10), a: arg(11)); }
auto sub u_nested(auto x) { return x.sub{"size"}(arg(12)); }
auto sub u_nested2(auto x) { return x{"sub"}{"size"}(arg(13)); }
auto sub u_keys(auto x) { return x{"keys"}(); }
auto sub u_keys_arg(auto x) { return x{"keys"}(arg(14)); }
auto sub u_other(auto x) { return x{"other"}(arg(15)); }
auto sub d_size(auto x) { return x.size(); }
auto sub d_size_arg(auto x) { return x.size(arg(7)); }
auto sub d_val(auto x) { return x.val(); }
auto sub d_lsize(auto x) { return x.lsize(); }
auto sub d_type(auto x) { return x.type(); }
auto sub d_get(auto x) { return x.get(arg(9)); }
auto sub d_keys(auto x) { return x.keys(); }

string sub result(code c) {
    evaluated = 0;
    string rv;
    try {
        rv = regex_subst(sprintf("%y", c()), "0x[0-9a-f]+", "0x", RE_Global);
    } catch (hash<ExceptionInfo> ex) {
        rv = sprintf("%s: %s", ex.err, ex.desc.split("\n")[0]);
    }
    return evaluated ? sprintf("%s (arguments evaluated: %d)", rv, evaluated) : rv;
}

# the call with braces gives the same as the call with the dot
sub same(int round, string label, code braces, code dot) {
    string b = result(braces);
    string d = result(dot);
    printf("%d %s: %s%s\n", round, label, b, b == d ? "" : " DIFFERS FROM " + d);
}

sub show(int round, string label, code c) {
    printf("%d %s: %s\n", round, label, result(c));
}

sub run(int round) {
    hash<auto> h = {
        "size": \stored(), "get": \stored(), "keys": \stored(), "other": \stored(), "val": 5, "lsize": "text",
        "type": NOTHING, "sub": {"size": \stored()},
    };
    hash<string, code> hc = {"size": \stored()};
    hash<Decl> hd = <Decl>{"get": string sub (int i) { return sprintf("decl %d", i); }};

    # the code of a hash
    show(round, "hash", auto sub () { return t_hash(h); });
    show(round, "hash<auto>", auto sub () { return t_hash_auto(h); });
    show(round, "*hash<auto>", auto sub () { return t_hash_opt(h); });
    show(round, "hash<string, code>", auto sub () { return t_hash_code(hc); });
    show(round, "hashdecl", auto sub () { return t_decl(hd); });
    show(round, "hashdecl without code", auto sub () { return t_decl_opt(hd); });
    show(round, "untyped", auto sub () { return u_size_arg(h); });
    show(round, "untyped, two arguments", auto sub () { return u_size_args(h); });
    show(round, "untyped, keys", auto sub () { return u_keys_arg(h); });
    show(round, "untyped, named arguments", auto sub () { return u_get_named({"get": string sub (int a, int b) {
        return sprintf("code a=%d b=%d", a, b);
    }}); });
    show(round, "nested", auto sub () { return u_nested(h); });
    show(round, "nested with braces", auto sub () { return u_nested2(h); });
    show(round, "another name", auto sub () { return u_other(h); });
    show(round, "hash literal", auto sub () { return {"size": \stored()}{"size"}(arg(16)); });
    Holder o(h);
    show(round, "member, typed", auto sub () { return o.typed(17); });
    show(round, "member, untyped", auto sub () { return o.untyped(18); });
    show(round, "list element", auto sub () { return o.element(19); });
    show(round, "int list element", auto sub () { return o.element2(); });

    # a weak reference to a hash
    o.weak := h;
    show(round, "weak reference", auto sub () { return o.weak{"size"}(20); });
    show(round, "weak reference, untyped", auto sub () { return u_size_arg(o.weak); });
    show(round, "weak reference, no code", auto sub () { return o.weak{"empty"}(); });
    show(round, "weak reference, built-in method", auto sub () { return o.weak.size(); });
    show(round, "weak reference, another name", auto sub () { return o.weak.other(21); });
    show(round, "weak reference, method reference", auto sub () { code c = \o.weak.size(); return c(); });
    show(round, "weak reference, reference to code", auto sub () { code c = \o.weak.other(); return c(22); });
    {
        hash<auto> tmp = {"size": \stored()};
        o.weak := tmp;
        remove tmp;
    }
    show(round, "weak reference to a freed hash", auto sub () { return o.weak{"size"}(); });

    # a hash without code under the name
    hash<auto> n = {"a": 1, "x": "s"};
    show(round, "no key", auto sub () { return t_hash_auto(n); });
    show(round, "no key, untyped", auto sub () { return u_size_arg(n); });
    show(round, "int", auto sub () { return u_val(h); });
    show(round, "string", auto sub () { return u_lsize(h); });
    show(round, "no value", auto sub () { return u_type(h); });
    show(round, "no key, keys", auto sub () { return u_keys(n); });
    show(round, "no key, another name", auto sub () { return u_other(n); });

    # objects: the methods of the class, a member with code, methodGate(), the pseudo-methods of objects
    Methods m();
    SubMethods sm();
    show(round, "object parameter", auto sub () { return t_object(m); });
    show(round, "class parameter", auto sub () { return t_methods(sm); });
    show(round, "class parameter, named arguments", auto sub () { return t_methods_args(m); });
    show(round, "private method in the class", auto sub () { return m.callPrivate(sm); });
    foreach hash<auto> i in ({"Methods": m, "SubMethods": sm, "WithGate": new WithGate(), "Plain": new Plain()}
        .pairIterator()) {
        auto v = i.value;
        same(round, i.key + " size", auto sub () { return u_size(v); }, auto sub () { return d_size(v); });
        same(round, i.key + " size with an argument", auto sub () { return u_size_arg(v); },
            auto sub () { return d_size_arg(v); });
        same(round, i.key + " val", auto sub () { return u_val(v); }, auto sub () { return d_val(v); });
        same(round, i.key + " lsize", auto sub () { return u_lsize(v); }, auto sub () { return d_lsize(v); });
        same(round, i.key + " type", auto sub () { return u_type(v); }, auto sub () { return d_type(v); });
        same(round, i.key + " get", auto sub () { return u_get(v); }, auto sub () { return d_get(v); });
        # x.get(b: ...) is refused when parsing, as the type of x is not known
        show(round, i.key + " get named", auto sub () { return u_get_named(v); });
        same(round, i.key + " keys", auto sub () { return u_keys(v); }, auto sub () { return d_keys(v); });
    }
    {
        Methods gone();
        delete gone;
        same(round, "deleted object", auto sub () { return u_size_arg(gone); },
            auto sub () { return d_size_arg(gone); });
    }
    {
        hash<auto!> wo = {"o": NOTHING};
        wo.o := m;
        same(round, "weak reference to an object", auto sub () { return wo.o{"size"}(); },
            auto sub () { return wo.o.size(); });
        Methods gone();
        wo.o := gone;
        delete gone;
        same(round, "weak reference to a deleted object", auto sub () { return wo.o{"size"}(arg(23)); },
            auto sub () { return wo.o.size(arg(23)); });
    }

    # the code of a member is found before the arguments are evaluated
    show(round, "member with code removed by an argument", auto sub () {
        auto x = new MemberCode();
        return x{"size"}(remove_member(x));
    });
    show(round, "member with code replaced by an argument", auto sub () {
        auto x = new MemberCode();
        return x{"size"}(replace_member(x));
    });
    # a private method is refused in the code of another class, also with a member with code of the name
    {
        PrivateAndMember pm();
        OtherClass oc();
        same(round, "private method and member", auto sub () { return oc.brace(pm); },
            auto sub () { return oc.dot(pm); });
        show(round, "private method and member, error", auto sub () { return oc.brace(pm); });
    }

    # weak references to a hash that an operator or a method returns
    {
        hash<auto> r = {"size": \stored(), "b": 1};
        hash<auto!> w = {"a": NOTHING, "b": NOTHING, "c": NOTHING, "d": NOTHING};
        w.a := r;
        w.b := r;
        w.c := r;
        w.d := r;
        show(round, "weak reference, removed", auto sub () { return (remove w.a){"size"}(24); });
        show(round, "weak reference, removed, dot", auto sub () { return (remove w.b).size(); });
        show(round, "weak reference, removed, reference", auto sub () { return (\(remove w.c){"size"}())(25); });
        show(round, "weak reference, value of a hash", auto sub () { return w.lastValue(){"size"}(26); });
        show(round, "weak reference, value of a hash, reference",
            auto sub () { return (\w.lastValue(){"size"}())(27); });
        list<auto!> l = (NOTHING, NOTHING);
        l[0] := r;
        l[1] := r;
        show(round, "weak reference, shift", auto sub () { return (shift l){"size"}(28); });
        show(round, "weak reference, shift, reference", auto sub () { return (\(shift l){"size"}())(29); });
    }

    # a declared hash without a value has no code; the same value of an unknown type is called as with the dot
    {
        Unassigned x();
        hash<auto> l;
        hash<string, code> lc;
        show(round, "declared member without a value", auto sub () { return x.h{"size"}(); });
        show(round, "declared member with code without a value", auto sub () { return x.c{"size"}(); });
        show(round, "declared local without a value", auto sub () { return l{"size"}(); });
        show(round, "declared local with code without a value", auto sub () { return lc{"size"}(); });
        show(round, "declared member without a value, dot", auto sub () { return x.h.size(); });
        show(round, "unknown type without a value", auto sub () { return u_size(x.h); });
    }

    # references
    {
        hash<auto> r = {"size": \stored(), "get": \Methods::lsize(), "keys": 1};
        hash<Decl> rd = <Decl>{"size": \stored()};
        hash<auto!> wr = {"o": NOTHING};
        wr.o := r;
        show(round, "reference, dot", auto sub () { return (\r.size())(); });
        show(round, "reference", auto sub () { return (\r{"size"}())(5); });
        show(round, "reference, static method", auto sub () { return (\r{"get"}())(); });
        show(round, "reference, hashdecl", auto sub () { return (\rd{"size"}())(6); });
        show(round, "reference, untyped", auto sub () { return r_size(r)(7); });
        show(round, "reference, weak reference", auto sub () { return (\wr.o{"size"}())(8); });
        show(round, "reference, not code", auto sub () { return \r{"keys"}(); });
        show(round, "reference, no key", auto sub () { return \r{"values"}(); });
        show(round, "reference, no key, untyped", auto sub () { return r_size({"a": 1}); });
        hash<auto> z = {"zz": \stored()};
        show(round, "reference, another name", auto sub () { return (\z{"zz"}())(9); });
        show(round, "reference, object", auto sub () { return r_size(m)(); });
        show(round, "reference, string", auto sub () { return r_size("abc")(); });
        show(round, "reference, no value", auto sub () { return r_size(NOTHING)(); });
        code kept = \r{"size"}();
        r.size = \Methods::lsize();
        show(round, "reference, key assigned later", auto sub () { return kept(); });
        show(round, "reference, default argument", auto sub () { return ref_default()(4); });

        # the code can be a closure or a call reference: the reference has the type of either
        int add = 5;
        hash<auto> rc = {"size": int sub (int i) { return add + i; }, "get": \stored()};
        hash<string, code> rcc = {"size": int sub (int i) { return add * i; }};
        show(round, "reference to a closure", auto sub () { return (\rc{"size"}())(1); });
        show(round, "reference to a closure, untyped", auto sub () { return r_size(rc)(2); });
        show(round, "reference to a closure, code hash", auto sub () { return (\rcc{"size"}())(3); });
        show(round, "reference to a closure, closure variable", auto sub () {
            closure c = \rc{"size"}();
            return c(4);
        });
        show(round, "reference to a closure, callref variable", auto sub () {
            callref c = \rc{"size"}();
            return c(4);
        });
        show(round, "reference to a call reference, callref variable", auto sub () {
            callref c = \rc{"get"}();
            return c(4);
        });
        show(round, "reference to a closure, auto variable", auto sub () {
            auto c = \rc{"size"}();
            int i = c(5);
            c = \rc{"get"}();
            return sprintf("%d %s", i, c(6));
        });
        show(round, "reference to a closure, hash", auto sub () {
            auto x = {"f": \rc{"size"}()};
            return x.f(7);
        });
        show(round, "reference to a closure, hash of both", auto sub () {
            auto x = {"f": \rc{"size"}(), "g": \rc{"get"}(), "h": \stored()};
            return sprintf("%d %s %s", x.f(8), x.g(9), x.h(10));
        });
        show(round, "reference to a closure, list", auto sub () {
            auto l = (\rc{"size"}(), \rc{"get"}());
            return sprintf("%d %s", l[0](11), l[1](12));
        });
        # the closure lives after the hash
        show(round, "reference to a closure, kept", auto sub () {
            code c;
            {
                string s = "kept";
                hash<auto> k = {"size": string sub () { return s + "!"; }};
                c = \k{"size"}();
                delete k;
            }
            return c();
        });

        # a variable of a declared hash type without a value has no code, as in a call
        hash<auto> nv;
        hash<string, code> nvc;
        *hash<auto> nvo;
        Unassigned u();
        show(round, "reference, declared hash, no value", auto sub () { return \nv{"size"}(); });
        show(round, "reference, declared code hash, no value", auto sub () { return \nvc{"size"}(); });
        show(round, "reference, member, no value", auto sub () { return \u.h{"size"}(); });
        same(round, "reference, *hash, no value", auto sub () { return (\nvo{"size"}())(); },
            auto sub () { return nvo{"size"}(); });

        # the type is also a declared one after a variable of an auto type in the same expression
        show(round, "reference, no value, assigned", auto sub () { auto c = 1; c = \nv{"size"}(); return c; });
        show(round, "reference, no value, in a list", auto sub () { auto c = 1; return (c, \nv{"size"}()); });
        show(round, "reference, no value, argument", auto sub () { auto c = 1; return second(c, \nv{"size"}()); });
        show(round, "call, no value, assigned", auto sub () { auto c = 1; c = nv{"size"}(); return c; });
        show(round, "call, no value, in a list", auto sub () { auto c = 1; return (c, nv{"size"}()); });
        show(round, "call, no value, argument", auto sub () { auto c = 1; return second(c, nv{"size"}()); });
        show(round, "call, no value, operand", auto sub () { auto c = 1; return c + nv{"size"}(); });
    }

    # values that are neither
    show(round, "string parameter", auto sub () { return t_string("abc"); });
    show(round, "list parameter", auto sub () { return t_list((1, 2, 3)); });
    show(round, "int parameter", auto sub () { return t_int(1); });
    show(round, "*hash<auto> without a value", auto sub () { return t_hash_opt(NOTHING); });
    foreach auto v in ("abcd", (1, 2), 1.5, 2n, True, <0102>, 2026-01-01, NOTHING, NULL, \stored()) {
        string type = v.type();
        same(round, type + " size", auto sub () { return u_size(v); }, auto sub () { return d_size(v); });
        same(round, type + " type", auto sub () { return u_type(v); }, auto sub () { return d_type(v); });
        same(round, type + " keys", auto sub () { return u_keys(v); }, auto sub () { return d_keys(v); });
    }
}

# several rounds, so that the compiled modes reach native code
for (int i = 0; i < 3; ++i) {
    run(i);
}

# in the background and in top-level code
hash<auto> top = {"size": \stored()};
auto untyped_top = top;
printf("top level: %y %y %y %y\n", top{"size"}(1), untyped_top{"size"}(2), top.size(), untyped_top.size());
Counter c(1);
string background_result;
background sub () { on_exit c.dec(); background_result = u_size_arg(top); }();
c.waitForZero();
printf("background: %y\n", background_result);
Queue q();
hash<auto> bh2 = {"size": \stored(), "b": 1, "c": 2};
hash<auto> bh = {"size": sub () { q.push("called in the background"); }};
background bh{"size"}();
printf("background operator: %y\n", q.get());
auto ubh = bh;
background ubh{"size"}();
printf("background operator, untyped: %y\n", q.get(30s));
sub push_result(Queue rq, code c) {
    rq.push(c());
}
background push_result(q, \bh2{"size"}());
printf("background reference: %y\n", q.get());
background push_result(q, \bh2.size());
printf("background reference to the method: %y\n", q.get());
auto bo = new Plain();
background bo{"size"}();
printf("default argument: %y\n", default_arg());
try {
    printf("default argument without the key: %y\n", default_arg_missing());
} catch (hash<ExceptionInfo> ex) {
    printf("default argument without the key: %s\n", ex.err);
}

auto sub second(auto first, auto value) {
    return value;
}

auto sub default_arg(auto x = u_default{"size"}(3)) {
    return x;
}

auto sub without_code() {
    return {"a": 1};
}

auto sub default_arg_missing(auto x = without_code(){"size"}()) {
    return x;
}
