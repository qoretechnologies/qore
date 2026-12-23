#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The fixture of replaced-element-release.qtest: see there; prints one line per check, or per check of the given
# container ("list" or "hash")

%modern
%allow-weak-references

#! the container that the destructor changes, through a weak reference
our auto target;
#! what the destructor read
our auto seen;

our list<auto> gl;
our hash<auto> gh;

#! an element whose destructor uses the container that it was in
class Element {
    private {
        string how;
    }

    constructor(string how) {
        self.how = how;
    }

    destructor() {
        bool list = target.typeCode() == NT_LIST;
        switch (how) {
            # the new value is in place
            case "read":
                seen = list ? target[0] : target.a;
                break;
            case "shorten":
                if (list) {
                    splice target, 1;
                } else {
                    remove target.b;
                }
                break;
            case "empty":
                if (list) {
                    splice target, 0;
                } else {
                    # the keys are listed before the hash changes
                    list<string> names = keys target;
                    map remove target{$1}, names;
                }
                break;
            # the storage of the container is allocated again
            case "grow":
                for (int i = 0; i < 1000; ++i) {
                    if (list) {
                        push target, "g" + i;
                    } else {
                        target{"g" + i} = i;
                    }
                }
                break;
            case "remove":
                if (list) {
                    extract target, 0, 1;
                } else {
                    remove target.a;
                }
                break;
            case "assign":
                if (list) {
                    target[0] = "from the destructor";
                } else {
                    target.a = "from the destructor";
                }
                break;
            case "size":
                seen = target.size();
                break;
            case "raise":
                throw "ELEMENT", "destructor";
        }
    }
}

const Hows = ("read", "shorten", "empty", "grow", "remove", "assign");

class Holder {
    public {
        list<auto> l;
        hash<auto> h;
    }
}

hashdecl Decl {
    auto a;
    auto b;
}

#! a value that is not held inline
string sub value() {
    return "a new value that is long enough";
}

string sub show(auto c) {
    if (c.typeCode() == NT_LIST) {
        return sprintf("%d %y %y", c.size(), c[0], c[1]);
    }
    return sprintf("%d %y %y", c.size(), c.a, c.b);
}

# each function makes a container, stores over the element, and returns what the store gave and what the container holds

string sub l_unused(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    l[0] = value();
    return show(l);
}

string sub l_result(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    auto x = (l[0] = value());
    return sprintf("%y / %s", x, show(l));
}

string sub l_index(string how, int i) {
    list<auto> l = (new Element(how), "b");
    target := l;
    auto x = (l[i] = value());
    return sprintf("%y / %s", x, show(l));
}

string sub l_untyped(string how) {
    auto l = (new Element(how), "b");
    target := l;
    auto x = (l[0] = value());
    return sprintf("%y / %s", x, show(l));
}

string sub l_typed(string how) {
    list<*object<Element>> l = (new Element(how), NOTHING);
    target := l;
    auto x = (l[0] = NOTHING);
    return sprintf("%y / %s", x, show(l));
}

string sub l_nested(string how) {
    list<auto> l = ((new Element(how), "b"), 1);
    target := l[0];
    auto x = (l[0][0] = value());
    return sprintf("%y / %s", x, show(l[0]));
}

string sub l_member(string how) {
    Holder o();
    o.l = (new Element(how), "b");
    target := o.l;
    auto x = (o.l[0] = value());
    return sprintf("%y / %s", x, show(o.l));
}

string sub l_global(string how) {
    gl = (new Element(how), "b");
    target := gl;
    auto x = (gl[0] = value());
    return sprintf("%y / %s", x, show(gl));
}

string sub l_closure(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    code<auto()> f = auto sub () { return (l[0] = value()); };
    auto x = f();
    return sprintf("%y / %s", x, show(l));
}

string sub l_remove(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    remove l[0];
    return show(l);
}

string sub l_delete(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    delete l[0];
    return show(l);
}

string sub l_splice(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    splice l, 0, 1, (value(), "s");
    return show(l);
}

string sub l_extract(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    {
        auto x = extract l, 0, 1, (value(), "s");
        remove x;
    }
    return show(l);
}

string sub l_shift(string how) {
    list<auto> l = (new Element(how), "b");
    target := l;
    shift l;
    return show(l);
}

string sub h_unused(string how) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    h.a = value();
    return show(h);
}

string sub h_result(string how) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    auto x = (h.a = value());
    return sprintf("%y / %s", x, show(h));
}

string sub h_key(string how, string k) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    h{k} = value();
    string s = show(h);
    return s;
}

string sub h_key_result(string how, string k) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    auto x = (h{k} = value());
    return sprintf("%y / %s", x, show(h));
}

string sub h_untyped(string how) {
    auto h = {"a": new Element(how), "b": "b"};
    target := h;
    auto x = (h.a = value());
    return sprintf("%y / %s", x, show(h));
}

string sub h_typed(string how) {
    hash<string, *object<Element>> h = {"a": new Element(how), "b": NOTHING};
    target := h;
    auto x = (h.a = NOTHING);
    return sprintf("%y / %s", x, show(h));
}

string sub h_hashdecl(string how) {
    hash<Decl> h = <Decl>{"a": new Element(how), "b": "b"};
    target := h;
    auto x = (h.a = value());
    return sprintf("%y / %s", x, show(h));
}

string sub h_nested(string how) {
    hash<auto> h = {"x": {"a": new Element(how), "b": "b"}};
    target := h.x;
    auto x = (h.x.a = value());
    return sprintf("%y / %s", x, show(h.x));
}

string sub h_member(string how) {
    Holder o();
    o.h = {"a": new Element(how), "b": "b"};
    target := o.h;
    auto x = (o.h.a = value());
    return sprintf("%y / %s", x, show(o.h));
}

string sub h_global(string how) {
    gh = {"a": new Element(how), "b": "b"};
    target := gh;
    auto x = (gh.a = value());
    return sprintf("%y / %s", x, show(gh));
}

string sub h_closure(string how) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    code<auto()> f = auto sub () { return (h.a = value()); };
    auto x = f();
    return sprintf("%y / %s", x, show(h));
}

string sub h_remove(string how) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    remove h.a;
    return show(h);
}

string sub h_delete(string how) {
    hash<auto> h = {"a": new Element(how), "b": "b"};
    target := h;
    delete h.a;
    return show(h);
}

# the destructor of the value replaced raises an exception: the store stays

string sub l_raise() {
    list<auto> l = (new Element("raise"), "b");
    target := l;
    string err = "none";
    try {
        l[0] = value();
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s / %s", err, show(l));
}

string sub l_raise_result() {
    list<auto> l = (new Element("raise"), "b");
    target := l;
    string err = "none";
    auto x = "not assigned";
    try {
        x = (l[0] = value());
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s %y / %s", err, x, show(l));
}

string sub h_raise() {
    hash<auto> h = {"a": new Element("raise"), "b": "b"};
    target := h;
    string err = "none";
    try {
        h.a = value();
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s / %s", err, show(h));
}

string sub h_raise_result() {
    hash<auto> h = {"a": new Element("raise"), "b": "b"};
    target := h;
    string err = "none";
    auto x = "not assigned";
    try {
        x = (h.a = value());
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s %y / %s", err, x, show(h));
}

string sub h_raise_key(string k) {
    hash<auto> h = {"a": new Element("raise"), "b": "b"};
    target := h;
    string err = "none";
    auto x = "not assigned";
    try {
        x = (h{k} = value());
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s %y / %s", err, x, show(h));
}

# the container refuses the new value: its destructor finds the container as it was

string sub l_refused() {
    list<*string> l = ("old value of the element", "b");
    target := l;
    string err = "none";
    try {
        l[0] = cast<auto>(new Element("read"));
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s / %s", err, show(l));
}

string sub l_gap() {
    list<object<Element>> l = (new Element("none"),);
    target := l;
    string err = "none";
    try {
        l[3] = new Element("size");
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s / %d", err, l.size());
}

string sub h_refused() {
    hash<string, *string> h = {"a": "old value of the key", "b": "b"};
    target := h;
    string err = "none";
    try {
        h.a = cast<auto>(new Element("read"));
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s / %s", err, show(h));
}

string sub h_refused_new_key(string k) {
    hash<string, *string> h = {"a": "old value of the key", "b": "b"};
    target := h;
    string err = "none";
    auto x = "not assigned";
    try {
        x = (h{k} = cast<auto>(new Element("size")));
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    return sprintf("%s %y / %s", err, x, show(h));
}

sub once(string name, code<string()> f) {
    seen = NOTHING;
    string rv = f();
    printf("%s: %s read %y\n", name, rv, seen);
}

sub run(string name, code<string(string)> f) {
    foreach string how in (Hows) {
        seen = NOTHING;
        string rv;
        # a typed container refuses some of the changes of the destructor
        try {
            rv = f(how);
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
        printf("%s %s: %s%s\n", name, how, rv, how == "read" ? sprintf(" read %y", seen) : "");
    }
}

sub main() {
    *string only = ARGV[0];
    if (!only || only == "list") {
        run("list unused", \l_unused());
        run("list result", \l_result());
        run("list index", string sub (string how) { return l_index(how, 0); });
        run("list untyped", \l_untyped());
        run("list typed", \l_typed());
        run("list nested", \l_nested());
        run("list member", \l_member());
        run("list global", \l_global());
        run("list closure", \l_closure());
        run("list remove", \l_remove());
        run("list delete", \l_delete());
        run("list splice", \l_splice());
        run("list extract", \l_extract());
        run("list shift", \l_shift());
        once("list raise", \l_raise());
        once("list raise result", \l_raise_result());
        once("list refused", \l_refused());
        once("list gap", \l_gap());
    }
    if (!only || only == "hash") {
        run("hash unused", \h_unused());
        run("hash result", \h_result());
        run("hash key", string sub (string how) { return h_key(how, "a"); });
        run("hash key result", string sub (string how) { return h_key_result(how, "a"); });
        run("hash untyped", \h_untyped());
        run("hash typed", \h_typed());
        run("hash hashdecl", \h_hashdecl());
        run("hash nested", \h_nested());
        run("hash member", \h_member());
        run("hash global", \h_global());
        run("hash closure", \h_closure());
        run("hash remove", \h_remove());
        run("hash delete", \h_delete());
        once("hash raise", \h_raise());
        once("hash raise result", \h_raise_result());
        once("hash raise key", string sub () { return h_raise_key("a"); });
        once("hash refused", \h_refused());
        once("hash refused new key", string sub () { return h_refused_new_key("n"); });
    }
}

main();
