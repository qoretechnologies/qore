#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern
%allow-weak-references
%allow-opaque-references

# arguments that are weak references: calls in another thread, calls with no matching variant, lists of arguments that
# the program gives itself, and arguments of every other representation of a value (qore#9925); see
# weak-arguments-9925.qtest

our Queue q();

enum Color {
    Red = 1,
    Green = 2,
}

class Item {
    public {
        string name = "item";
    }

    method() {
        q.push(name);
    }

    keep(auto v) {
        q.push(v);
    }

    start(auto l) {
        map (background keep($1)), l;
    }

    int one(int v) {
        return v;
    }

    int two(int v) {
        return v;
    }

    int two(date v) {
        return 2;
    }

    static skeep(auto v) {
        q.push(v);
    }

    int hash_arg(hash<auto> v) {
        return v.size();
    }

    static int sone(int v) {
        return v;
    }

    change(auto v) {
        v.c = 1;
    }

    static schange(auto v) {
        v.c = 1;
    }
}

class Number {
    public {
        int n;
    }

    constructor(int n) {
        self.n = n;
    }
}

class Keeper {
    constructor(auto v) {
        q.push(v);
    }
}

our Item it();

auto sub same(auto v) {
    return v;
}

int sub hash_arg(hash<auto> v) {
    return v.size();
}

int sub list_arg(list<auto> v) {
    return v.size();
}

sub keep(auto v) {
    q.push(v);
}

sub keep_all(int i, auto v, auto w) {
    q.push((i, v, w));
}

sub keep_argv() {
    q.push(argv);
}

int sub one(int v) {
    return v;
}

int sub two(int v) {
    return v;
}

int sub two(date v) {
    return 2;
}

sub change(auto v) {
    v.c = 1;
}

string sub typed(object v) {
    return "object";
}

auto sub make(string kind) {
    return kind == "hash" ? {"a": 1} : kind == "list" ? (1, 2) : new Item();
}

string sub text(auto v) {
    if (v.typeCode() == NT_OBJECT) {
        return exists v ? "object " + v.name : "deleted object";
    }
    return v.typeCode() == NT_LIST ? "(" + (map text($1), v).join(", ") + ")" : sprintf("%y", v);
}

# the arguments and the receiver of a call in another thread are evaluated before the call returns: the object is
# deleted, or the list or hash is freed, right after it, mostly before the thread runs
sub background_calls(string kind, int rounds) {
    hash<string, code> forms = {
        "function": sub (auto l) { map (background keep($1)), l; },
        "more": sub (auto l) { map (background keep_all(1, $1, $1)), l; },
        "argv": sub (auto l) { map (background keep_argv($1, 2)), l; },
        "method": sub (auto l) { map (background it.keep($1)), l; },
        "self": sub (auto l) { it.start(l); },
        "static": sub (auto l) { map (background Item::skeep($1)), l; },
        "function_reference": sub (auto l) { auto f = \keep(); map (background f($1)), l; },
        "method_reference": sub (auto l) { auto f = \it.keep(); map (background f($1)), l; },
        "closure": sub (auto l) { code f = sub (auto v) { q.push(v); }; map (background f($1)), l; },
        "by_name": sub (auto l) { map (background call_function("keep", $1)), l; },
        "builtin": sub (auto l) { map (background q.push($1)), l; },
        "foreach": sub (auto l) { foreach auto x in (l) { background keep(x); } },
        "choice": sub (auto l) { map (background keep(True ? $1 : 1)), l; },
        "result": sub (auto l) { map (background keep(same($1))), l; },
        "path": sub (auto l) { hash<auto> h = {"o": it}; map (background h.o.keep($1)), l; },
        "new": sub (auto l) { map (background new Keeper($1)), l; },
        "select": sub (auto l) { list<auto> r = select l, (background keep($1)) > 0; },
        "foldl": sub (auto l) { auto r = foldl (background keep($2)), (0,) + l; },
    };
    if (kind == "object") {
        forms.receiver = sub (auto l) { map (background $1.keep("receiver")), l; };
        forms.receiver_member = sub (auto l) { map (background $1.method()), l; };
    }
    foreach hash<auto> i in (forms.pairIterator()) {
        hash<string, int> seen;
        for (int n = 0; n < rounds; ++n) {
            auto o = make(kind);
            list<auto!> l = (1,);
            l[0] := o;
            code c = i.value;
            c(l);
            remove o;
            ++seen{text(q.get())};
        }
        printf("%s background %s %y\n", kind, i.key, seen);
    }
}

# the error of a call with no matching variant names the type of the value, and a deleted object is no value for a
# function that takes one
sub errors(string kind, bool gone) {
    hash<string, code> forms = {
        "one": auto sub (auto l) { return map one($1), l; },
        "two": auto sub (auto l) { return map two($1), l; },
        "method": auto sub (auto l) { return map it.one($1), l; },
        "method_two": auto sub (auto l) { return map it.two($1), l; },
        "static": auto sub (auto l) { return map Item::sone($1), l; },
        "new": auto sub (auto l) { return map new Number($1).n, l; },
        "hash_arg": auto sub (auto l) { return map hash_arg($1), l; },
        "list_arg": auto sub (auto l) { return map list_arg($1), l; },
        "method_hash_arg": auto sub (auto l) { return map it.hash_arg($1), l; },
        "function_reference": auto sub (auto l) { auto f = \one(); return map f($1), l; },
        "string": auto sub (auto l) { return map string($1), l; },
        "int": auto sub (auto l) { return map int($1), l; },
        "float": auto sub (auto l) { return map float($1), l; },
        "strlen": auto sub (auto l) { return map strlen($1), l; },
        "length": auto sub (auto l) { return map length($1), l; },
        "abs": auto sub (auto l) { return map abs($1), l; },
        "trim": auto sub (auto l) { return map trim($1), l; },
        "type": auto sub (auto l) { return map type($1), l; },
        "typename": auto sub (auto l) { return map typename($1), l; },
    };
    foreach hash<auto> i in (forms.pairIterator()) {
        auto o = make(kind);
        list<auto!> l = (1,);
        l[0] := o;
        if (gone) {
            remove o;
        }
        string r;
        try {
            code c = i.value;
            r = sprintf("%y", c(l));
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err + " " + ex.desc.split("\n")[0];
        }
        printf("%s%s %s %s\n", kind, gone ? " gone" : "", i.key, r);
    }
}

# a list of arguments that the program gives itself is not evaluated, whether the call is its only owner or not: a
# change is one of the container, and a weak reference is no object for a parameter with this type
sub given_lists() {
    hash<string, code> forms = {
        "function": sub (auto l) { call_function_args("change", l); },
        "function_temporary": sub (auto l) { call_function_args("change", l + ()); },
        "reference": sub (auto l) { call_function_args(\change(), l); },
        "reference_temporary": sub (auto l) { call_function_args(\change(), l + ()); },
        "method": sub (auto l) { call_object_method_args(it, "change", l); },
        "method_temporary": sub (auto l) { call_object_method_args(it, "change", l + ()); },
        "static": sub (auto l) { call_static_method_args("Item", "schange", l); },
        "static_temporary": sub (auto l) { call_static_method_args("Item", "schange", l + ()); },
    };
    foreach hash<auto> i in (forms.pairIterator()) {
        hash<auto> h = {"a": 1};
        list<auto!> l = (1,);
        l[0] := h;
        code c = i.value;
        c(l);
        printf("given %s %y\n", i.key, h);
    }
    Item o();
    list<auto!> l = (1,);
    l[0] := o;
    foreach bool temporary in ((False, True)) {
        string r;
        try {
            r = temporary ? call_function_args("typed", l + ()) : call_function_args("typed", l);
        } catch (hash<ExceptionInfo> ex) {
            r = ex.err;
        }
        printf("given typed%s %s\n", temporary ? "_temporary" : "", r);
    }
}

auto sub all_args() {
    return argv;
}

# an argument of any other representation of a value is given as it is: values in the value itself and in a node, an
# object, a hash and a list, and an opaque reference to each of them
sub representations() {
    Item o();
    hash<auto> h = {"a": 1};
    list<auto> k = (1, "b");
    # the first three are given with an opaque reference
    list<auto> l = (o, h, k, 7, 9000000000000000000, 1.5, True, NULL, "ab", "a text that needs a node", 1.5n,
        2026-12-24, <abcd>, o, h, k);
    auto f = \same();
    code c = auto sub (auto v) { return v; };
    for (int i = 0; i < l.size(); ++i) {
        list<auto!> one = (1,);
        switch (i) {
            case 0: one[0] @= o; break;
            case 1: one[0] @= h; break;
            case 2: one[0] @= k; break;
            default: one[0] = l[i];
        }
        printf("value %d %s %s %s %s %s\n", i, text((map same($1), one)[0]), text((map all_args($1, "x", $1), one)[0]),
            text((map f($1), one)[0]), text((map c($1), one)[0]), text((map call_function("same", $1), one)[0]));
        map (background keep($1)), one;
        printf("value %d background %s\n", i, text(q.get()));
    }
    list<Color> colors = (Color::Red, Color::Green);
    printf("enum %y %y %y\n", (map same($1), colors), (map all_args($1, $1), colors), same(Color::Red));
    map (background keep($1)), colors;
    printf("enum background %d\n", q.get().toInt() + q.get().toInt());
}

int rounds = (ARGV[0] ?? "10").toInt();
for (int i = 0; i < 2; ++i) {
    foreach string kind in (("hash", "list", "object")) {
        background_calls(kind, rounds);
        errors(kind, False);
        errors(kind, True);
    }
    given_lists();
    representations();
}
