#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# arguments that are weak references in calls of every kind (qore#9925): references to functions and methods, closures,
# calls by name, arguments in argv, background calls, and arguments given as a list value, whose weak references a
# parameter takes as they are; weak-arguments-9925.qtest runs it in every execution mode, where its output must be that
# of the AST interpreter; the argument is the number of rounds

%modern
%allow-weak-references
%disable-all-warnings

class Item {
    public {
        string name = "item";
    }

    string method(auto v) {
        return sprintf("%y %y %y", v, v, v);
    }

    static string smethod(auto v) {
        return sprintf("%y %y %y", v, v, v);
    }

    auto keep(auto v) {
        return v;
    }
}

string sub func(auto v) {
    return sprintf("%y %y %y", v, v, v);
}

string sub two(auto a, auto b) {
    return sprintf("%y %y %y %y", a, b, a, b);
}

# an argument without a parameter
string sub args_func() {
    return sprintf("%y %y %y", argv, argv[0], argv[0]);
}

string sub args_changed(...) {
    auto x = argv[0];
    if (x.typeCode() == NT_HASH) {
        x.added = 1;
    }
    return sprintf("%y %y %y", argv, argv[0], x);
}

auto sub args_kept() {
    return argv[0];
}

string sub change(auto v) {
    if (v.typeCode() == NT_HASH) {
        v.added = 1;
    }
    return sprintf("%y %y", v, v);
}

string sub weakly(auto v) {
    auto x := v;
    return sprintf("%y %y", x, x);
}

auto sub keep(auto v) {
    return v;
}

# the arguments are elements of the list
string sub element_args(string kind, auto l) {
    Item it();
    auto fref = \func();
    auto mref = \it.method();
    auto sref = \Item::smethod();
    code closure = string sub (auto v) { return sprintf("%y %y %y", v, v, v); };
    code closure_change = string sub (auto v) {
        if (v.typeCode() == NT_HASH) {
            v.added = 1;
        }
        return sprintf("%y %y %y", v, v, l);
    };
    code closure_args = string sub () { return sprintf("%y %y", argv, argv[0]); };

    list<string> r = ();
    r += "function " + (map func($1), l).join(";");
    r += "two " + (map two($1, $1), l).join(";");
    r += "named " + (map two(b: $1, a: 1), l).join(";");
    r += "argv " + (map args_func($1), l).join(";");
    r += "argv changed " + (map args_changed($1), l).join(";");
    r += sprintf("change %s %y", (map change($1), l).join(";"), l);
    r += "weakly " + (map weakly($1), l).join(";");
    r += "by name " + (map call_function("func", $1), l).join(";");
    r += "by name, list " + (map call_function_args("func", ($1,)), l).join(";");
    r += "reference, list " + (map call_function_args(fref, ($1,)), l).join(";");
    r += "function reference " + (map fref($1), l).join(";");
    r += "method reference " + (map mref($1), l).join(";");
    r += "static method reference " + (map sref($1), l).join(";");
    r += "closure " + (map closure($1), l).join(";");
    r += sprintf("closure change %s %y", (map closure_change($1), l).join(";"), l);
    r += "closure argv " + (map closure_args($1), l).join(";");
    r += "method " + (map it.method($1), l).join(";");
    r += "static method " + (map Item::smethod($1), l).join(";");
    r += "method by name " + (map call_object_method(it, "method", $1), l).join(";");
    r += "builtin " + (map sprintf("%y%y", $1, $1), l).join(";");
    {
        Queue q();
        map (background sub (auto v) { q.push(sprintf("%y %y %y", v, v, v)); }($1)), l;
        r += sprintf("background %y", sort((q.get(), q.get())));
    }
    r += sprintf("list %y", l);
    return (map kind + " " + $1, r).join("\n") + "\n";
}

# the arguments are given as a list value, whose weak references are not evaluated: a change is one of the container
string sub list_value(string kind, auto l) {
    Item it();
    auto fref = \func();
    code closure = string sub (auto v) { return sprintf("%y %y %y", v, v, v); };

    list<string> r = ();
    r += "function " + call_function_args("func", l);
    r += "function reference " + call_function_args(fref, l);
    r += "closure " + call_function_args(closure, l);
    r += "method " + call_object_method_args(it, "method", l);
    r += "static method " + call_static_method_args("Item", "smethod", l);
    r += "change " + call_function_args("change", l);
    r += sprintf("list %y", l);
    return (map kind + " value " + $1, r).join("\n") + "\n";
}

auto sub make(string kind) {
    return kind == "hash" ? {"a": 1} : kind == "list" ? (1, 2) : new Item();
}

# a value that the called code keeps is the container, which lives on without its other owners
string sub kept(string kind) {
    Item it();
    auto fref = \keep();
    code closure = auto sub (auto v) { return v; };
    auto o = make(kind);
    list<auto!> l = (1, 2);
    l[0] := o;
    auto untyped = l;
    list<auto> r = (
        (map keep($1), untyped),
        (map it.keep($1), untyped),
        (map fref($1), untyped),
        (map closure($1), untyped),
        (map args_kept($1), untyped),
        (map call_function("keep", $1), untyped),
    );
    remove o;
    return sprintf("%s kept %y\n%s list %y\n", kind, r, kind, l);
}

auto sub code_of(auto v) {
    return v.typeCode();
}

auto sub code_of_arg() {
    return argv[0].typeCode();
}

bool sub is_there(auto v) {
    return exists v;
}

string sub typed(object v) {
    return "object";
}

bool sub optional(*object v) {
    return exists v;
}

string sub by_type(int v) {
    return "int";
}

string sub by_type(object v) {
    return "object";
}

string sub by_type(*string v) {
    return "string";
}

# the object is deleted, or the list or hash is freed, before the call: the parameter holds the deleted object, which
# exists, or an empty list or hash
string sub gone(string kind) {
    Item it();
    auto fref = \code_of();
    auto mref = \it.method();
    code closure = auto sub (auto v) { return v.typeCode(); };
    auto o = make(kind);
    list<auto!> l = (1,);
    l[0] := o;
    auto untyped = l;
    remove o;
    list<code> calls = (
        auto sub () { return map code_of($1), untyped; },
        auto sub () { return map is_there($1), untyped; },
        auto sub () { return map typed($1), untyped; },
        auto sub () { return map optional($1), untyped; },
        auto sub () { return map by_type($1), untyped; },
        auto sub () { return map code_of_arg($1), untyped; },
        auto sub () { return map fref($1), untyped; },
        auto sub () { return map mref($1), untyped; },
        auto sub () { return map closure($1), untyped; },
        auto sub () { return map it.keep($1).typeCode(), untyped; },
        auto sub () { return map Item::smethod($1), untyped; },
        auto sub () { return map call_function("code_of", $1), untyped; },
        auto sub () { return map type($1), untyped; },
        auto sub () { return call_function_args("code_of", untyped); },
    );
    list<string> r = ();
    foreach code c in (calls) {
        try {
            r += sprintf("%y", c());
        } catch (hash<ExceptionInfo> ex) {
            r += ex.err;
        }
    }
    return sprintf("%s gone %s\n", kind, r.join(" "));
}

int rounds = (ARGV[0] ?? "10").toInt();
for (int i = 0; i < rounds; ++i) {
    foreach string kind in (("hash", "list", "object")) {
        auto o = make(kind);
        list<auto!> l = (1, 2);
        l[0] := o;
        list<auto!> one = (1,);
        one[0] := o;
        printf("%s%s%s%s", element_args(kind, l), list_value(kind, one), kept(kind), gone(kind));
    }
}
