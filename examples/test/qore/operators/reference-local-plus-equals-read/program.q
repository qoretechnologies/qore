#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

%modern
%allow-weak-references

# += on an untyped local that holds a reference reads the referenced lvalue only as part of its change: a read before the
# change calls memberGate() (qore#9670)

hashdecl ContainerInfo {
    int i;
}

class GatedMembers {
    public {
        int calls = 0;
        auto value;
    }

    auto memberGate(string m) {
        ++calls;
        return NOTHING;
    }
}

# outside a try block: the exception ends the function
sub plain(reference<auto> r, auto v) {
    auto l = \r;
    l += v;
}

sub direct(GatedMembers g, auto v) {
    auto l = \g.missing;
    l += v;
}

string sub inTry(GatedMembers g, auto v) {
    auto l = \g.missing;
    try {
        l += v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

# a parameter that is given the reference
string sub param(auto l, auto v) {
    try {
        l += v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

# the second += finds the reference in the local's cache
string sub twice(GatedMembers g, auto v) {
    auto l = \g.missing;
    string rv;
    for (int i = 0; i < 2; ++i) {
        try {
            l += v;
            rv += "none ";
        } catch (hash<ExceptionInfo> ex) {
            rv += ex.err + " ";
        }
    }
    return rv;
}

# the local holds a value in one round and a reference in the other
list<auto> sub mixed(GatedMembers g) {
    list<auto> rv = ();
    foreach bool ref in (False, True, False) {
        auto l = 10;
        if (ref) {
            l = \g.value;
        }
        l += 5;
        rv += l;
    }
    return rv;
}

string sub gone() {
    GatedMembers g();
    auto l = \g.value;
    delete g;
    try {
        l += 1;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

# a local of type any
string sub viaAny(GatedMembers g, auto v) {
    any l = \g.missing;
    try {
        l += v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

string sub anyParam(any l, auto v) {
    try {
        l += v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

# the value of += is the value that the operation leaves: the destructor of the value that it replaces changes the
# lvalue after the operation
our auto target;

class Changer {
    destructor() {
        target = "changed by the destructor";
    }
}

auto sub autoValue() {
    target = {"a": new Changer(), "z": 1};
    auto l = \target;
    return l += {"a": 1};
}

auto sub autoValueTry() {
    target = {"a": new Changer(), "z": 1};
    auto l = \target;
    try {
        auto v = (l += {"a": 1});
        return v;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

auto sub anyValue() {
    target = {"a": new Changer(), "z": 1};
    any l = \target;
    any v = (l += {"a": 1});
    return v;
}

# the value of += on a local that holds no reference is independent of the local
list<auto> sub ownValues() {
    auto h = {"a": 2};
    auto hv = (h += {"b": 2});
    hv.c = 3;
    auto l = (1,);
    auto lv = (l += 2);
    lv += 3;
    auto s = "a";
    auto sv = (s += "b");
    sv += "c";
    auto n;
    auto nv = (n += (1, 2));
    nv += 3;
    any y = {"a": 2};
    any yv = (y += {"b": 2});
    yv.c = 3;
    y += {"d": 4};
    return (h, hv, l, lv, s, sv, n, nv, y, yv);
}

# a reference to a variable that holds a weak reference: the container that it designates is changed
list<auto> sub throughWeak() {
    list<auto> ls = (1, 2);
    auto wl := ls;
    any r = \wl;
    r += 6;
    hash<auto> hs = {"a": 1, "z": "x"};
    auto wh := hs;
    auto r2 = \wh;
    r2 += {"b": 2};
    return (ls, wl, hs, wh);
}

# a local of type auto!
list<auto> sub strippedAuto() {
    auto t = {"a": 1, "z": "x"};
    auto! l = \t;
    auto v = (l += {"b": 2});
    auto! own = (1, "a");
    own += 2;
    auto w = (own += 3);
    return (t, v, own, w);
}

# in the code of on_exit, on_error and catch blocks
list<auto> sub inHandlers() {
    auto a = (1, "a");
    auto b = (1, "a");
    auto c = (1, "a");
    any rb = \b;
    try {
        auto ra = \a;
        on_exit ra += "exit";
        on_error rb += "error";
        throw "TEST";
    } catch () {
        auto rc = \c;
        rc += "catch";
    }
    return (a, b, c);
}

# a destructor that raises an exception while the value is assigned
class Thrower {
    destructor() {
        throw "DESTRUCTOR-ERROR", "raised";
    }
}

string sub throwing() {
    auto t = {"a": new Thrower(), "z": 1};
    auto l = \t;
    auto v = "unchanged";
    try {
        v = (l += {"a": 1});
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %y, %y", ex.err, t, v);
    }
    return sprintf("no exception: %y, %y", t, v);
}

# the types of the values of += and of the local: a local of type any holds a value without its complex type
list<string> sub types() {
    any a = <ContainerInfo>{"i": 1};
    any av = (a += {"i": 2});
    any b = <ContainerInfo>{"i": 1};
    b += {"i": 2};
    any c = cast<list<int>>((1, 2));
    any cv = (c += 3);
    auto d = <ContainerInfo>{"i": 1};
    auto dv = (d += {"i": 2});
    return (a.fullType(), av.fullType(), b.fullType(), c.fullType(), cv.fullType(), d.fullType(), dv.fullType());
}

# += on a local with no value or NULL: the value of the operation has the type of the value that the local holds then;
# any and auto! locals hold the operand without its complex type, an auto local keeps it
list<string> sub typesNoValue(auto o, auto start) {
    any a = start;
    auto! b = start;
    auto c = start;
    any av = (a += o);
    auto! bv = (b += o);
    auto cv = (c += o);
    return (av.fullType(), (a = start, a += o)[1].fullType(), a.fullType(), bv.fullType(),
        (b = start, b += o)[1].fullType(), b.fullType(), cv.fullType(), (c = start, c += o)[1].fullType(),
        c.fullType());
}

# += with no value on an lvalue that is NULL leaves it, and NULL is the value of the operation
list<auto> sub nullLeft(auto l, auto r) {
    any y = l;
    auto t = l;
    auto ref = \t;
    hash<auto> h = {"x": l, "z": 1};
    return ((l += r), (y += r), (ref += r), (h.x += r), l, y, t, h.x);
}

foreach auto v in (2, 1.5, "x", (1, 2), {"a": 1}, <0a>, 2n) {
    GatedMembers g();
    string err = "no exception";
    try {
        direct(g, v);
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    printf("direct %s: %s, %d calls\n", v.type(), err, g.calls);
    g = new GatedMembers();
    printf("try %s: %s, %d calls\n", v.type(), inTry(g, v), g.calls);
    g = new GatedMembers();
    printf("param %s: %s, %d calls\n", v.type(), param(\g.missing, v), g.calls);
    g = new GatedMembers();
    printf("twice %s: %s, %d calls\n", v.type(), twice(g, v), g.calls);

    g = new GatedMembers();
    printf("any %s: %s, %d calls\n", v.type(), viaAny(g, v), g.calls);
    g = new GatedMembers();
    printf("any param %s: %s, %d calls\n", v.type(), anyParam(\g.missing, v), g.calls);

    # the change is made once, on the referenced lvalue
    plain(\g.value, v);
    plain(\g.value, v);
    printf("value %s: %y, %d calls\n", v.type(), g.value, g.calls);
}

GatedMembers g();
g.value = 1;
printf("mixed: %y, %y\n", mixed(g), g.value);
printf("gone: %s\n", gone());

printf("auto value: %y, %y\n", autoValue(), target);
printf("auto value in try: %y, %y\n", autoValueTry(), target);
printf("any value: %y, %y\n", anyValue(), target);
printf("own values: %y\n", ownValues());
printf("through weak: %y\n", throughWeak());
printf("auto!: %y\n", strippedAuto());
printf("handlers: %y\n", inHandlers());
printf("throwing: %s\n", throwing());
printf("types: %y\n", types());
foreach auto o in (<ContainerInfo>{"i": 1}, cast<list<int>>((1, 2)), cast<hash<string, int>>({"i": 1})) {
    printf("types, no value: %y\n", typesNoValue(o, NOTHING));
    printf("types, NULL: %y\n", typesNoValue(o, NULL));
}
printf("NULL and nothing: %y\n", nullLeft(NULL, NOTHING));
printf("NULL and NULL: %y\n", nullLeft(NULL, NULL));
printf("nothing and nothing: %y\n", nullLeft(NOTHING, NOTHING));

# top-level code, which the JIT compiles
auto top = \g.missing;
int before = g.calls;
try {
    top += 1;
} catch (hash<ExceptionInfo> ex) {
    printf("top: %s, %d calls\n", ex.err, g.calls - before);
}
target = {"a": new Changer(), "z": 1};
auto top_target = \target;
auto top_value = (top_target += {"a": 1});
printf("top value: %y, %y\n", top_value, target);

# the operand is the variable itself: it is kept until the operation has used it, also an int that does not fit in an
# inline value, which each read of the variable makes anew
sub own_operand_auto(auto start, int rounds) {
    auto x = start;
    auto y = (x += 1);
    auto z = (x += x);
    printf("own operand, auto: %y %y %y\n", x, y, z);
    while (rounds--) {
        z = (x += x);
    }
    printf("own operand, in a loop: %y %y\n", x, z);
}

sub own_operand_any(any start, bool own) {
    any x = start;
    any y = (x += 1);
    any z = (x += own ? x : 1);
    printf("own operand, any: %y %y %y\n", x, y, z);
}

sub own_operand_twice(auto start) {
    auto x = start;
    auto y = (x += x) + (x += x);
    auto z = x + (x += 1) + x;
    try {
        y = (x += x);
        throw "TEST";
    } catch (hash<ExceptionInfo> ex) {
        z = (x += x);
    }
    printf("own operand, twice: %y %y %y\n", x, y, z);
}

for (int i = 0; i < 2; ++i) {
    foreach auto start in ((1, 140737488355327, -140737488355328, 4611686018427387904, 1.5, 2.5n)) {
        own_operand_auto(start, 3);
        own_operand_any(start, True);
        own_operand_any(start, False);
        own_operand_twice(start);
    }
}
