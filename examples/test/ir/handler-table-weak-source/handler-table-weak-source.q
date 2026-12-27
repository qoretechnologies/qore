#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# weak assignments (:=) whose source is a local variable that a block exit handler uses, with the handler table
# protocol, which large functions use (qore#9917): large functions, and each form in a function of its own, for which
# handler-table-weak-source.qtest forces the protocol; the output must be that of the AST interpreter; the arguments
# are the number of calls of each function and, optionally, "large" for the large functions only; from_untyped,
# from_parameter, from_member, from_object, from_nothing, again and opaque, an assignment with @=, were right before as
# well

%modern
%allow-weak-references
%allow-opaque-references
%disable-all-warnings

class O {
    public { string n; hash<auto> h; auto m; }
    constructor(string n) { self.n = n; }
}

sub thr(int x) { if (x) { throw "ERR", "x"; } }
hash<auto> sub mk(int i) { return {"a": i, "s": "text " + i, "h": {"z": i}}; }
list<auto> sub mkl(int i) { return (i, "text " + i, {"z": i}); }

# large functions: they use the protocol without an environment variable
string sub large_hash(int x) {
    int d0 = 0; int d1 = 1; int d2 = 2; int d3 = 3; int d4 = 4; int d5 = 5; int d6 = 6; int d7 = 7; int d8 = 8;
    int d9 = 9; int d10 = 10; int d11 = 11; int d12 = 12; int d13 = 13; int d14 = 14; int d15 = 15; int d16 = 16;
    int d17 = 17; int d18 = 18; int d19 = 19;
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o;
    try {
        on_exit o = mk(2);
        on_error w.b = 1;
        on_error d0 += 1;
        on_error d1 += 1;
        on_error d2 += 1;
        on_error d3 += 1;
        on_error d4 += 1;
        on_error d5 += 1;
        on_error d6 += 1;
        on_error d7 += 1;
        on_error d8 += 1;
        on_error d9 += 1;
        thr(x);
    } catch (hash<ExceptionInfo> ex) {
    }
    return sprintf("%y %y %d", o, w, d0 + d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9 + d10 + d11 + d12 + d13 + d14
        + d15 + d16 + d17 + d18 + d19);
}

string sub large_list(int x) {
    int d0 = 0; int d1 = 1; int d2 = 2; int d3 = 3; int d4 = 4; int d5 = 5; int d6 = 6; int d7 = 7; int d8 = 8;
    int d9 = 9; int d10 = 10; int d11 = 11; int d12 = 12; int d13 = 13; int d14 = 14; int d15 = 15; int d16 = 16;
    int d17 = 17; int d18 = 18; int d19 = 19;
    list<auto> o = mkl(1);
    softlist<auto> w;
    list<auto> l = (1, "x", (1, 2), {"a": 1});
    w := o;
    l[0] := o;
    try {
        on_exit o = mkl(2);
        on_error d0 += 1;
        on_error d1 += 1;
        on_error d2 += 1;
        on_error d3 += 1;
        on_error d4 += 1;
        on_error d5 += 1;
        on_error d6 += 1;
        on_error d7 += 1;
        on_error d8 += 1;
        on_error d9 += 1;
        on_error d10 += 1;
        on_error d11 += 1;
        thr(x);
    } catch (hash<ExceptionInfo> ex) {
    }
    return sprintf("%y %y %y %d", o, w, l, d0 + d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9 + d10 + d11 + d12 + d13
        + d14 + d15 + d16 + d17 + d18 + d19);
}

# large functions whose handler leaves the source as it is: the weak reference keeps designating it
string sub large_unchanged(int x) {
    int d0 = 0; int d1 = 1; int d2 = 2; int d3 = 3; int d4 = 4; int d5 = 5; int d6 = 6; int d7 = 7; int d8 = 8;
    int d9 = 9; int d10 = 10; int d11 = 11; int d12 = 12; int d13 = 13; int d14 = 14; int d15 = 15; int d16 = 16;
    int d17 = 17; int d18 = 18; int d19 = 19;
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o;
    try {
        on_exit if (x == 5) { o = mk(2); }
        on_error d0 += 1;
        on_error d1 += 1;
        on_error d2 += 1;
        on_error d3 += 1;
        on_error d4 += 1;
        on_error d5 += 1;
        on_error d6 += 1;
        on_error d7 += 1;
        on_error d8 += 1;
        on_error d9 += 1;
        on_error d10 += 1;
        on_error d11 += 1;
        thr(x);
    } catch (hash<ExceptionInfo> ex) {
    }
    return sprintf("%y %y %d", o, w, d0 + d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9 + d10 + d11 + d12 + d13 + d14
        + d15 + d16 + d17 + d18 + d19);
}

string sub large_read(int x) {
    int d0 = 0; int d1 = 1; int d2 = 2; int d3 = 3; int d4 = 4; int d5 = 5; int d6 = 6; int d7 = 7; int d8 = 8;
    int d9 = 9; int d10 = 10; int d11 = 11; int d12 = 12; int d13 = 13; int d14 = 14; int d15 = 15; int d16 = 16;
    int d17 = 17; int d18 = 18; int d19 = 19;
    list<auto> o = mkl(1);
    list<auto> w;
    int n;
    w := o;
    try {
        on_exit n = o.size();
        on_error d0 += 1;
        on_error d1 += 1;
        on_error d2 += 1;
        on_error d3 += 1;
        on_error d4 += 1;
        on_error d5 += 1;
        on_error d6 += 1;
        on_error d7 += 1;
        on_error d8 += 1;
        on_error d9 += 1;
        on_error d10 += 1;
        on_error d11 += 1;
        thr(x);
    } catch (hash<ExceptionInfo> ex) {
    }
    return sprintf("%y %y %d %d", o, w, n, d0 + d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9 + d10 + d11 + d12 + d13 + d14
        + d15 + d16 + d17 + d18 + d19);
}

# a handler changes a key of a weak local whose container has gone, which raises an exception of its own
string sub gone_source(int x) {
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o;
    o = mk(2);
    try {
        on_error w.b = 1;
        on_exit o.e = 1;
        thr(x);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%y %s %y", o, ex.err, ex.next.err);
    }
    return sprintf("%y %y", o, w);
}

# a handler sees a hash and a list made from a literal, and calls a closure that a local holds
string sub literals(int x) {
    string r = "";
    try {
        hash<auto> h = {"a": x, "b": 2};
        list<auto> l = (x, "b");
        code c = string sub (auto v) { return sprintf("%y ", v); };
        on_error r += c(h) + c(l);
        if (x) { throw "ERR", h.a + l[0]; }
        r += c(l);
    } catch (hash<ExceptionInfo> ex) {
        r += sprintf("%s %y", ex.err, ex.desc);
    }
    return r;
}

# the target of the assignment: a local, an element, a member; a handler assigns or reads the source, o, as a whole:
# only such a local can be in the storage of the native code
string sub to_hash(int x) {
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub to_auto(int x) {
    hash<auto> o = mk(1);
    auto w;
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub to_softlist(int x) {
    list<auto> o = mkl(1);
    softlist<auto> w;
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit o = mkl(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub to_element(int x) {
    hash<auto> o = mk(1);
    list<auto!> l = (1, 2);
    l[0] := o;
    string r = sprintf("%y ", l);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, l);
}
string sub to_key(int x) {
    list<auto> o = mkl(1);
    hash<auto!> h = {"k": 1};
    h.k := o;
    h.n := o;
    string r = sprintf("%y ", h);
    try { on_exit o = mkl(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, h);
}
string sub to_member(int x) {
    hash<auto> o = mk(1);
    O k("k");
    k.m := o;
    string r = sprintf("%y ", k.m);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, k.m);
}

# the kind of the source
string sub from_untyped(int x) {
    auto o = mk(1);
    auto w;
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub from_shared(int x) {
    hash<auto> o = mk(1);
    hash<auto> c = o;
    int d = 0;
    hash<auto> w;
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit d = o.size(); thr(x); } catch () { }
    return r + sprintf("%y %y %y %y", o, w, c, d);
}
string sub from_parameter_body(hash<auto> o, int x) {
    hash<auto> w;
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub from_parameter(int x) {
    return from_parameter_body(mk(1), x);
}
string sub from_member(int x) {
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o.h;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub from_object(int x) {
    O o("o");
    auto w;
    w := o;
    string r = sprintf("%y ", w.n);
    try { on_exit o = new O("p"); thr(x); } catch () { }
    return r + sprintf("%y %y", o.n, w == o);
}
string sub from_nothing(int x) {
    *hash<auto> o;
    *hash<auto> w = {"q": 1};
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}
string sub from_block(int x) {
    hash<auto> w;
    {
        hash<auto> o = mk(1);
        w := o;
        on_exit o = mk(2);
        w.f = 1;
        thr(x);
    }
    return sprintf("%y", w.size());
}
string sub from_loop(int x) {
    hash<auto> w;
    string r = "";
    for (int i = 0; i < 3; ++i) {
        hash<auto> o = mk(i);
        w := o;
        on_exit o = mk(i + 5);
        w.f = i;
        r += sprintf("%y ", o);
        if (i == 1) { thr(x); }
    }
    return r;
}

# the assignment again, after a change and after the handlers
string sub again(int x) {
    hash<auto> o = mk(1);
    hash<auto> w;
    w := o;
    o = mk(2);
    w := o;
    string r = sprintf("%y ", w);
    try { on_exit { o = mk(3); } thr(x); } catch () { }
    w := o;
    o.g = 1;
    return r + sprintf("%y %y", o, w);
}
# the value of the assignment
string sub value(int x) {
    hash<auto> o = mk(1);
    hash<auto> w;
    auto v = (w := o);
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y %y", o, w, v);
}
# an opaque assignment holds the container
string sub opaque(int x) {
    hash<auto> o = mk(1);
    hash<auto> w;
    w @= o;
    string r = sprintf("%y ", w);
    try { on_exit o = mk(2); thr(x); } catch () { }
    return r + sprintf("%y %y", o, w);
}

list<code> forms = (\large_hash(), \large_list(), \to_hash(), \to_auto(), \to_softlist(), \to_element(), \to_key(),
    \to_member(), \from_untyped(), \from_shared(), \from_parameter(), \from_member(), \from_object(), \from_nothing(),
    \from_block(), \from_loop(), \again(), \value(), \opaque(), \large_unchanged(), \large_read(), \gone_source(),
    \literals());

int rounds = (ARGV[0] ?? "2").toInt();
# "large": only the large functions, which weak-source-native-calls.qtest calls often enough for native code
if (ARGV[1] == "large") {
    forms = (\large_hash(), \large_list(), \large_unchanged(), \large_read());
}
foreach int x in (0, 1) {
    foreach code c in (forms) {
        # each result once, with the number of calls that gave it
        hash<string, int> seen;
        for (int i = 0; i < rounds; ++i) {
            string r;
            try { r = c(x); } catch (hash<ExceptionInfo> ex) { r = ex.err; }
            seen{r} = (seen{r} ?? 0) + 1;
        }
        printf("%d %d: %y\n", x, $#, seen);
    }
}
