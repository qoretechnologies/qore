#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# map and select over a source whose type is a reference to a type parameter, and a map over an optional source whose
# body gives an object that a member or a variable holds; map-reference-sources.qtest runs it in every execution mode

%modern
%disable-all-warnings

our int calls = 0;
our list<string> events = ();
class Pair {
    public { int n; }
    constructor(int n) { self.n = n; }
}
class Items inherits AbstractIterator {
    private { int i = 0; }

    bool next() { if (++i > 2) { i = 0; } return i > 0; }
    auto getValue() { return i; }
    bool valid() { return i > 0; }
}
class Item {
    public { string name; *Item other; }
    constructor(string name, *Item other) { self.name = name; self.other = other; }
    destructor() { events += "~" + name; }
}
auto sub act(auto v) { ++calls; return v.typeCode() == NT_INT ? v + 1 : v; }
bool sub yes(auto v) { ++calls; return True; }
nothing sub fail() { throw "FAILED"; }
string sub name(*Item i, auto ignored) { return i ? i.name : "none"; }
auto sub failing(auto v) { throw "FAILED"; return v; }

# sources of a type that is a reference to a type parameter
class Box<T> {
    auto mapped(reference<T> x) { return map act($1), x; }
    auto statement(reference<T> x) { map act($1), x; return calls; }
    auto condition(reference<T> x) { return map act($1), x, yes($1); }
    auto selected(reference<T> x) { return select x, yes($1); }
    auto chained(reference<T> x) { return map act($1), (map act($1), x); }
    auto folded(reference<T> x) { return foldl $1 + $2, (map act($1), x); }
    auto optional(reference<*T> x) { return map act($1), x; }
    auto optional_statement(reference<*T> x) { map act($1), x; return calls; }
    auto optional_selected(reference<*T> x) { return select x, yes($1); }
    auto optional_reference(*reference<T> x) { return map act($1), x; }
    auto local(reference<T> x) { reference<T> y = \x; return map act($1), y; }
}
class Either<A, B> {
    auto mapped(reference<union<A, B>> x) { return map act($1), x; }
    auto statement(reference<union<A, B>> x) { map act($1), x; return calls; }
    auto selected(reference<union<A, B>> x) { return select x, yes($1); }
}

string sub text(auto v) {
    switch (v.typeCode()) {
        case NT_OBJECT: return "<" + v.className() + ">";
        case NT_LIST: return "[" + (foldl $1 + " " + $2, (map text($1), v)) + "]";
    }
    return sprintf("%y", v);
}
sub show(string name, code c) {
    string r;
    for (int i = 0; i < 3; ++i) {
        calls = 0;
        events = ();
        try {
            r = text(c());
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
    }
    printf("%s: %s, %d calls%s\n", name, r, calls, (map " " + $1, events).join(""));
}

list<string> methods = ("mapped", "statement", "condition", "selected", "chained", "folded", "optional",
    "optional_statement", "optional_selected", "optional_reference", "local");
foreach string m in (methods) {
    show(m + ", list", auto sub () {
        *list<int> l = (1, 2, 3); Box<list<int>> b(); return call_object_method(b, m, \l);
    });
    show(m + ", empty list", auto sub () {
        *list<int> l = (); Box<list<int>> b(); return call_object_method(b, m, \l);
    });
    show(m + ", int", auto sub () {
        *int l = 5; Box<int> b(); return call_object_method(b, m, \l);
    });
    show(m + ", no value", auto sub () {
        *int l; Box<int> b(); return call_object_method(b, m, \l);
    });
    show(m + ", iterator", auto sub () {
        *Items l = new Items(); Box<Items> b(); return call_object_method(b, m, \l);
    });
    show(m + ", object", auto sub () {
        *Pair l = new Pair(1); Box<Pair> b(); return call_object_method(b, m, \l);
    });
}
foreach string m in (("mapped", "statement", "selected")) {
    show(m + ", union with a list", auto sub () {
        *union<list<int>, string> l = (1, 2, 3); Either<list<int>, string> b(); return call_object_method(b, m, \l);
    });
    show(m + ", union with a string", auto sub () {
        *union<list<int>, string> l = "a"; Either<list<int>, string> b(); return call_object_method(b, m, \l);
    });
    show(m + ", union without a value", auto sub () {
        *union<list<int>, string> l; Either<list<int>, string> b(); return call_object_method(b, m, \l);
    });
}

# the body gives an object that a member or a variable holds, over a source that may have no value
string sub member(*int x) { Item h("a", new Item("b")); return name((map h.other, x), 0); }
string sub variable(*int x) { Item h("a"); return name((map h, x), 0); }
string sub element(*int x) { list<Item> l = (new Item("a"), new Item("b")); return name((map l[1], x), 0); }
string sub created(*int x) { return name((map new Item("a"), x), 0); }
string sub assigned(*int x) { Item h("a", new Item("b")); auto v = map h.other, x; remove h.other; return name(v, 0); }
auto sub returned(*int x) { Item h("a", new Item("b")); return map h.other, x; }
auto sub other(Item i) { ++calls; return i.other; }
sub unused(*int x) { Item h("a", new Item("b")); map other(h), x; }
string sub member_throw(*int x) { Item h("a", new Item("b")); return name((map h.other, x), fail()); }
string sub variable_throw(*int x) { Item h("a"); return name((map h, x), fail()); }
string sub created_throw(*int x) { return name((map new Item("a"), x), fail()); }
string sub body_throw(*int x) { Item h("a", new Item("b")); return name((map failing(h.other), x), 0); }
string sub in_try(*int x) {
    Item h("a", new Item("b"));
    try {
        return name((map h.other, x), fail());
    } catch () {
        events += "caught";
    }
    return "end";
}
# the body gives the source itself
*string sub get_string(*int x) { return x ? "a string that is not stored inline " + x : NOTHING; }
*hash<string, Item> sub get_hash(*int x) { return x ? {"i": new Item("a")} : NOTHING; }
auto sub same_string(*int x) { return map $1, get_string(x); }
int sub same_hash(*int x) { auto v = map $1, get_hash(x); return v.size(); }
auto sub same_string_throw(*int x) { return pair((map $1, get_string(x)), fail()); }
auto sub same_hash_throw(*int x) { return pair((map $1, get_hash(x)), fail()); }
auto sub pair(auto a, auto b) { return a; }
hash<string, code> objects = {
    "member": \member(), "variable": \variable(), "element": \element(), "created": \created(),
    "assigned": \assigned(), "returned": \returned(), "unused": \unused(), "member, throw": \member_throw(),
    "variable, throw": \variable_throw(), "created, throw": \created_throw(), "throw in the body": \body_throw(),
    "throw in a try block": \in_try(), "same string": \same_string(), "same hash": \same_hash(),
    "same string, throw": \same_string_throw(), "same hash, throw": \same_hash_throw(),
};
foreach hash<auto> i in (objects.pairIterator()) {
    show(i.key + ", value", auto sub () { return i.value(5); });
    show(i.key + ", no value", auto sub () { return i.value(NOTHING); });
}
