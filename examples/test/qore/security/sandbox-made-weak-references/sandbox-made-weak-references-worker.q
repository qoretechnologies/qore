#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

%modern
%no-child-restrictions
%allow-weak-references

#! The checks of sandbox-made-weak-references.qtest (qore#9599): prints a line "<check>=<result>" for each

#! a host object with one of the members of Rec, to merge into it
class Part {
    public {
        auto v;
    }
}

#! a host object
class Rec {
    public {
        auto v;
        auto u;
    }
}

#! the value that the code of the sandbox gives to the host
our auto g_value;

#! the object that the code of the sandbox changes and reads
our Rec g_rec;

#! a weak reference of the host to a list that the member of the object holds
our auto g_link;

sub host_store(auto v) {
    # assigned without a copy, so that the weak references of the value are the ones that the caller made
    g_value = v;
}

#! host code that makes a weak reference from the values of its caller
sub host_link(reference<auto> h) {
    h.w := h.l;
}

#! host code that makes a weak reference to a list of the host for its caller
sub host_link_own() {
    hash<auto> h = {"n": 2, "x": "y"};
    h.w := g_rec.u;
    g_value = h;
}

#! host code that makes a weak reference to a list that the member holds for its caller
sub host_link_member() {
    hash<auto> h = {"n": 2, "x": "y"};
    h.w := g_link;
    g_value = h;
}

#! host code that reads the value of its caller, and registers nothing
int sub host_sum(hash<auto> h) {
    return h.w[0] + h.w.size();
}

const Src = "
%modern
our auto own;
hash<auto> sub value() { return {'n': 1, 'x': 'y', 'l': (1, 's'), 'h': {'a': 1, 'b': 's'}}; }
sub to_list() { hash<auto> h = value(); h.w := h.l; host_store(h); }
sub to_hash() { hash<auto> h = value(); h.w := h.h; host_store(h); }
sub nested() { hash<auto> h = value(); h.w := h.l; host_store((1, {'deep': h, 'l': h.l})); }
sub host_made() { hash<auto> h = value(); host_link(\\h); host_store(h); }
sub local_first() { hash<auto> h = value(); list<auto> w := h.l; h.w := w; host_store(h); }
sub no_weak() { host_store(value()); }
sub dead() { hash<auto> h = value(); h.w := h.l; remove h.l; host_store(h); }
sub link_own() { host_link_own(); }
sub link_member() { host_link_member(); }
int sub uses() {
    hash<auto> h = value();
    h.w := h.l;
    own = h;
    h.w += 3;
    int rv = host_sum(h);
    own = 0;
    return rv;
}
";

const Modes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

Program sub tenant(string kind) {
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_ALLOW_WEAK_REFERENCES);
    # a Program that is created at run time has an execution mode of its own
    if (ENV.WEAK_TEST_MODE) {
        p.setExecMode(Modes{ENV.WEAK_TEST_MODE});
    }
    SandboxManager sm();
    switch (kind) {
        case "isolated": sm.setIsolationDomain("tenant-1"); break;
        case "trusted": sm.setUncontrolledApiPolicy(True); break;
    }
    p.setSandboxManager(sm);
    p.importFunction("host_store");
    p.importFunction("host_link");
    p.importFunction("host_link_own");
    p.importFunction("host_link_member");
    p.importFunction("host_sum");
    p.parse(Src, kind);
    return p;
}

#! returns the result of a call of host code: "accepted", or the reason of the refusal
string sub result(code c) {
    try {
        c();
    } catch (hash<ExceptionInfo> ex) {
        return ex.err == "SANDBOX-REGISTRATION-ERROR"
            ? (ex.desc =~ /weak reference to a hash or a list that code that a sandbox governs made/
                ? "sandbox" : "refused: " + ex.desc)
            : sprintf("%s: %s", ex.err, ex.desc);
    }
    return "accepted";
}

string sub reg(auto v) {
    return result(sub () { SandboxManager::checkProcessWideRegistrationOf("q9599", v); });
}

#! returns the value that the given function of the sandbox gives to the host
auto sub made(string func, string kind = "plain") {
    remove g_value;
    tenant(kind).callFunction(func);
    return g_value;
}

#! registers a new object that holds the value
string sub reg_value(auto v) {
    Rec r();
    r.v = v;
    return reg(r);
}

sub row(string name, string value) {
    printf("%s=%s\n", name, value);
}

# the weak reference is refused wherever the value holds it, though the value holds the list or hash as well
sub made_rows() {
    foreach string kind in ("plain", "isolated", "trusted") {
        foreach string func in ("to_list", "to_hash", "nested", "host_made", "local_first", "no_weak", "dead") {
            row(sprintf("%s/%s", kind, func), reg_value(made(func, kind)));
        }
        row(kind + "/uses", tenant(kind).callFunction("uses").toString());
    }
}

# the record stays with the weak reference
sub kept_rows() {
    {
        hash<auto> h = made("to_list");
        row("kept/merge", reg_value(h + {"k": 1}));
    }
    {
        hash<auto> h = made("to_list");
        row("kept/slice", reg_value(h{"l", "w", "n"}));
    }
    {
        hash<auto> h = made("to_list");
        h.n = 2;
        row("kept/changed", reg_value(h));
    }
    {
        # g_value has the same weak reference, so the operator writes a copy of it, which the host makes
        hash<auto> h = made("to_list");
        h.w += 3;
        row("kept/copied-list", h.l.size() + "/" + h.w.size() + "/" + reg_value(h));
    }
    {
        hash<auto> h = made("to_hash");
        h.w += {"c": 3};
        row("kept/copied-hash", h.h.size() + "/" + h.w.size() + "/" + reg_value(h));
    }
    {
        list<auto> l = (made("to_list"), 1);
        row("kept/list", reg_value(l));
    }
    {
        auto v = made("to_list");
        code c = auto sub () { return v; };
        row("kept/closure", reg(c));
    }
}

# a weak reference that host code makes from the one of the sandbox takes over the record
sub taken_rows() {
    {
        hash<auto> h = made("to_list");
        Rec r();
        r.u = h.l;
        r.v := h.w;
        row("taken/member", reg(r));
    }
    {
        hash<auto> h = made("to_list");
        # a variable of the function
        list<auto> w := h.w;
        Rec r();
        r.u = h.l;
        r.v := w;
        row("taken/local", reg(r));
    }
    {
        hash<auto> h = made("to_hash");
        softlist<auto> l = (h.h, 1);
        hash<auto> w := h.w;
        Rec r();
        r.u = h.h;
        r.v := w;
        row("taken/local-hash", l.size() + "/" + reg(r));
    }
    {
        hash<auto> h = made("to_list");
        hash<auto> n = {"l": h.l, "x": 1, "y": "s"};
        n.w := h.w;
        row("taken/element", reg_value(n));
    }
    {
        # a variable that a closure captures
        hash<auto> h = made("to_list");
        auto w;
        auto l = h.l;
        code set = sub () { w := h.w; };
        set();
        code c = list<auto> sub () { return (w, l); };
        row("taken/captured", reg(c));
    }
}

# what the host makes itself, or has read as a value, is not affected
sub host_rows() {
    {
        Rec r();
        r.v = {"l": (1, "s"), "n": 1};
        r.v.w := r.v.l;
        row("host/own", reg(r));
    }
    {
        # the list of the value of the sandbox, with a weak reference that the host makes
        hash<auto> h = made("no_weak");
        h.w := h.l;
        row("host/new", reg_value(h));
    }
    {
        # the weak reference is replaced by the list
        hash<auto> h = made("to_list");
        list<auto> l = h.w;
        h.w = l;
        row("host/read", reg_value(h));
    }
    {
        hash<auto> h = made("to_list");
        remove h.w;
        row("host/removed", reg_value(h));
    }
}

# a later write of host code
sub write_rows() {
    {
        Rec r();
        r.v = {"n": 1, "x": "y"};
        reg(r);
        row("write/member", result(sub () { r.v = made("to_list"); }) + " " + (keys r.v).join(","));
        {
            Part p();
            p.v = made("to_list");
            row("write/merge-object", result(sub () { r += p; }) + " " + (keys r.v).join(","));
            # an object is not copied when it is stored: its member holds the list that the weak reference designates
            row("write/object", result(sub () { r.v = p; }) + " " + (keys r.v).join(","));
        }
        row("write/merge", result(sub () { r += {"v": made("to_list")}; }) + " " + (keys r.v).join(","));
        hash<auto> h = made("to_list");
        r.u = h.l;
        row("write/element", result(sub () { r.v.w := h.w; }) + " " + (keys r.v).join(","));
        hash<auto> a := r.v;
        row("write/alias", result(sub () { a.m = h; }) + " " + (keys r.v).join(","));
    }
    {
        auto x = {"n": 1, "x": "y"};
        code get = auto sub () { return x; };
        code set = sub (auto v) { x = v; };
        reg(get);
        row("write/variable", result(sub () { set(made("to_list")); }) + " " + (keys x).join(","));
    }
    {
        # the member has a weak reference to the same list already: nothing new is designated
        hash<auto> h = made("to_list");
        Rec r();
        r.u = h.l;
        r.v = {"n": 1, "x": "y"};
        r.v.w := r.u;
        list<auto> l := r.u;
        string first = reg(r);
        hash<auto> n = {"n": 2, "x": "y"};
        n.w := l;
        row("write/same", first + " " + result(sub () { r.v = n; }) + " " + r.v.n);
    }
    {
        # also if the new weak reference to it was made for code of a sandbox; another member does not accept it
        g_rec = new Rec();
        g_rec.u = (1, "s");
        g_rec.v = {"n": 1, "x": "y"};
        g_rec.v.w := g_rec.u;
        string first = reg(g_rec);
        made("link_own");
        string same = result(sub () { g_rec.v = g_value; });
        row("write/same-made", first + " " + same + " " + g_rec.v.n);
        Rec r();
        r.u = g_rec.u;
        r.v = {"n": 1, "x": "y"};
        first = reg(r);
        row("write/other-made", first + " " + result(sub () { r.v = g_value; }) + " " + r.v.n);
        # nor if the change replaces the list
        g_rec = new Rec();
        g_rec.v = {"n": 1, "x": "y", "l": (1, "s")};
        g_rec.v.w := g_rec.v.l;
        g_link := g_rec.v.l;
        string dropped = reg(g_rec);
        made("link_member");
        row("write/dropped-made", dropped + " " + result(sub () { g_rec.v = g_value; }) + " " + g_rec.v.n);
    }
}

made_rows();
kept_rows();
taken_rows();
host_rows();
write_rows();
