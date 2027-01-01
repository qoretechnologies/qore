#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# A list or hash that a weak reference designates is a value: a holder that takes it (an assignment, a parameter, a
# list element, a hash key, an object member, a foreach variable) takes a copy of its own, so that a change made
# through the weak reference reaches only the holder that the weak reference was made from; only a local variable that
# takes one that nothing else holds keeps it, and the weak reference follows it (qore#7342)

%modern
%allow-weak-references

class O {
    public {
        auto m;
    }
}

sub take_param(list<auto> p, reference<list<auto>> rw) {
    rw = p;
}

list<auto> sub ret(list<auto> l) {
    return l;
}

list<auto> sub observe(list<auto> p, code write) {
    write();
    return p;
}

int sub observe_int(list<auto> p, code write) {
    write();
    return p[0];
}

# a parameter holds a copy of its own while the caller's list is changed through a weak reference
sub parameter_observed() {
    list<auto> src = (1, 2);
    auto wl;
    wl := src;
    list<auto> r = observe(src, sub () { wl[0] = 9; });
    wl[0] = 1;
    int i = observe_int(src, sub () { wl[0] = 7; });
    printf("parameter observed: src: %y, r: %y, i: %y\n", src, r, i);
}

# the issue's case: a local assigned the list
sub local_assignment() {
    list<auto> src = (1, 2);
    auto wl;
    wl := src;
    list<auto> b = src;
    wl[0] = 9;
    printf("local assignment: src: %y, b: %y\n", src, b);
}

# the documented limitation (David, qore#7342): a list that only holds a weakly referenced list is shared as any
# other value, and so is the list in it, so that a change through the weak reference reaches b[0] too
sub nested_target() {
    list<auto> src = ((1, 2), 3);
    auto wl;
    wl := src[0];
    list<auto> b = src;
    wl[0] = 9;
    printf("nested: src: %y, b: %y\n", src, b);
}

sub parameter() {
    list<auto> src = (1, 2);
    auto wl;
    wl := src;
    list<auto> p;
    take_param(src, \p);
    wl[0] = 9;
    printf("parameter: src: %y, p: %y\n", src, p);
}

sub list_element() {
    list<auto> src = (1, 2);
    auto wl;
    wl := src;
    list<auto> l = (src,);
    l += (src,);
    wl[0] = 9;
    printf("list element: src: %y, l: %y\n", src, l);
}

sub hash_key() {
    hash<auto> src = {"a": 1};
    auto wh;
    wh := src;
    hash<auto> h = {"k": src};
    h.k2 = src;
    wh.a = 9;
    printf("hash key: src: %y, h: %y\n", src, h);
}

sub object_member() {
    hash<auto> src = {"a": 1};
    auto wh;
    wh := src;
    O o();
    o.m = src;
    wh.a = 9;
    printf("object member: src: %y, o.m: %y\n", src, o.m);
}

sub return_value() {
    list<auto> src = (1, 2);
    auto wl;
    wl := src;
    list<auto> r = ret(src);
    wl[0] = 9;
    printf("return value: src: %y, r: %y\n", src, r);
}

sub foreach_variable() {
    list<auto> src = ((1, 2),);
    auto wl;
    wl := src[0];
    list<auto> seen;
    foreach list<auto> e in (src) {
        wl[0] = 9;
        seen = e;
    }
    printf("foreach: src: %y, seen: %y\n", src, seen);
}

# a hash member path: the hash that holds the weakly referenced one is shared, and so is the one in it (the documented
# limitation), so that the change reaches the hash assigned too
sub member_path() {
    O o();
    o.m = {"x": {"y": 1}};
    auto w;
    w := o.m.x;
    hash<auto> copy = o.m;
    w.y = 9;
    printf("member path: o.m: %y, copy: %y\n", o.m, copy);
}

hash<auto> sub make_weak_target(reference<auto> w) {
    hash<auto> h = {"a": 1};
    w := h;
    return h;
}

# a container that nothing else holds is moved into the local variable that takes it: it keeps its identity, and the
# weak reference follows it; the list that extract returns holds a copy of the element that it removes, as a list
# element always takes a copy (see share_points_of_moves()), so the weak reference to the element designates the
# element removed, which nothing holds then
sub moves() {
    hash<auto> h = {"a": 1};
    auto w;
    w := h;
    hash<auto> r = remove h;
    r.b = 2;
    printf("move remove: w: %y\n", w);

    list<auto> l = ({"x": 1}, 2);
    auto wl;
    wl := l[0];
    hash<auto> s = shift l;
    s.y = 2;
    printf("move shift: wl: %y\n", wl);

    list<auto> l2 = (1, {"x": 1});
    auto wl2;
    wl2 := l2[1];
    hash<auto> p = pop l2;
    p.y = 2;
    printf("move pop: wl2: %y\n", wl2);

    list<auto> l3 = ((1, 2), 3);
    auto wl3;
    wl3 := l3[0];
    list<auto> e = extract l3, 0, 1;
    e[0][0] = 9;
    printf("move extract: wl3: %y\n", wl3);

    auto wf;
    hash<auto> made = make_weak_target(\wf);
    made.b = 2;
    printf("move call result: wf: %y\n", wf);
}

# a copy-on-write copy of a container that holds a weakly designated one shares it, as any copy of a container does
# (4b): the weak reference keeps designating the container that both holders hold
sub copy_on_write() {
    list<auto> src = ((1, 2), 3);
    auto wl;
    wl := src[0];
    list<auto> b = src;
    src[1] = 4;
    wl[0] = 9;
    printf("copy on write: src: %y, b: %y\n", src, b);
    hash<auto> hsrc = {"x": {"y": 1}};
    auto wh;
    wh := hsrc.x;
    hash<auto> hb = hsrc;
    hsrc.z = {"q": 2};
    wh.y = 9;
    printf("copy on write hash: hsrc: %y, hb: %y\n", hsrc, hb);
}

# a container that push, map, select and += store in a list (the runtime helpers of native code grow the list with an
# exception sink, qore#7466)
sub list_growth() {
    list<int> src = (1, 2);
    auto wl;
    wl := src;
    list<auto> l = ();
    push l, src;
    list<auto> m = map src, (1,);
    list<auto> s = select (src,), True;
    list<auto> p = ();
    p += (src,);
    hash<auto> hsrc = {"a": 1};
    auto wh;
    wh := hsrc;
    list<auto> hl = ();
    push hl, hsrc;
    wl[0] = 9;
    wh.a = 9;
    printf("list growth: push: %y, map: %y, select: %y, +=: %y, hash push: %y\n", l, m, s, p, hl);
}

our auto gw;
our hash<auto> gstore;

hash<auto> sub mk() {
    hash<auto> h = {"a": 1};
    gw := h;
    return h;
}

our auto gwl;
our auto gplace;

list<auto> sub mkl() {
    list<auto> l = (1,);
    gwl := l;
    return l;
}

auto sub pass_through(auto v) {
    return v;
}

class PassThrough {
    auto get(auto v) {
        return v;
    }

    static auto getStatic(auto v) {
        return v;
    }
}

hash<auto> sub param_observe(hash<auto> p) {
    p.b = 2;
    return p;
}

# a container that nothing else holds keeps its identity only when a local variable takes it; any other share point
# copies a weakly designated container, also when nothing else holds it (David 2c, qore#7342): the weak reference
# then designates the temporary, which the statement releases
sub share_points_of_moves() {
    hash<auto> local = mk();
    local.b = 2;
    printf("move into a local: %y\n", gw);

    # a typed local converts the value it is given, and keeps it when nothing else holds it; also when only read
    hash<auto> read_only = mk();
    printf("move into a typed local that is only read: %y, %y\n", gw, read_only);

    hash<auto> later;
    later = mk();
    later.b = 2;
    printf("move into a typed local assigned after its declaration: %y\n", gw);

    # += on a local without a value assigns the value added, which a local takes as from an assignment
    auto ax;
    ax += mk();
    ax.b = 2;
    printf("move by += into an empty local: %y\n", gw);

    auto al;
    al += mkl();
    al[0] = 9;
    printf("move of a list by += into an empty local: %y\n", gwl);

    # the same in a try block, where the operation can raise an exception that the block handles
    try {
        auto tx;
        tx += mk();
        tx.b = 2;
        printf("move by += into an empty local in a try block: %y\n", gw);
    } catch (hash<ExceptionInfo> ex) {
        printf("move by += in a try block: %s\n", ex.err);
    }

    # += on NULL assigns the value added as well
    auto nx = NULL;
    nx += mk();
    nx.b = 2;
    printf("move by += into a local holding NULL: %y\n", gw);

    # a variable declared with a type is converted to it by +=, which copies the container
    *hash<auto> tyx;
    tyx += mk();
    tyx.b = 2;
    printf("copy by += into an empty typed local: %y\n", gw);

    # the temporary of each iteration is moved into the variable of that iteration
    list<auto> ws = ();
    for (int i = 0; i < 2; ++i) {
        auto lx;
        lx += mk();
        lx.i = i;
        ws += gw;
    }
    printf("move by += in a loop: %y\n", ws);

    list<auto> l = (mk(),);
    l[0].b = 2;
    printf("move into a list element: %y\n", gw);

    hash<auto> hl = {"k": mk()};
    hl.k.b = 2;
    printf("move into a hash key: %y\n", gw);

    gstore = mk();
    gstore.b = 2;
    printf("move into a global: %y\n", gw);

    hash<auto> cv;
    code c = sub () { cv = mk(); cv.b = 2; };
    c();
    printf("move into a closure variable: %y\n", gw);

    param_observe(mk());
    printf("move into a parameter: %y\n", gw);

    # the parameter takes a copy also when the function only returns it
    auto px = pass_through(mk());
    px.b = 2;
    printf("move into an untyped parameter that the function returns: %y\n", gw);

    PassThrough pt();
    auto mx = pt.get(mk());
    mx.b = 2;
    printf("move into an untyped parameter that a method returns: %y\n", gw);

    auto sx = PassThrough::getStatic(mk());
    sx.b = 2;
    printf("move into an untyped parameter that a static method returns: %y\n", gw);
}

# A weak reference still designates the sole owner's container after an untyped local mutates it (#7421).
sub untyped_plus_equals() {
    list<auto> l = (1,);
    auto wl;
    wl := l;
    auto al = remove l;
    al += 5;
    printf("list += scalar: %y, %y\n", wl, al);
    auto lr = (al += (6, 7));
    printf("list += list: %y, %y, %y\n", wl, al, lr);

    hash<auto> h = {"a": 1};
    auto wh;
    wh := h;
    auto ah = remove h;
    ah += {"b": 2};
    printf("hash += hash: %y, %y\n", wh, ah);
    auto hr = (ah += {"a": 3});
    printf("hash += existing key: %y, %y, %y\n", wh, ah, hr);
}

# += with an untyped parameter
sub add_to(auto p, auto v) {
    p += v;
}

our auto plus_equals_global;

# A += through a reference that an untyped parameter or local holds changes the referenced container in place, which
# a weak reference to it still designates (#7421)
sub reference_plus_equals() {
    auto l = (1, 2);
    auto wl;
    wl := l;
    add_to(\l, 3);
    printf("param ref list: %y, %y\n", l, wl);

    hash<auto> h = {"a": 1};
    auto wh;
    wh := h;
    add_to(\h, {"b": 2});
    printf("param ref hash: %y, %y\n", h, wh);

    auto z = (1, 2);
    auto wz;
    wz := z;
    auto r = \z;
    r += 3;
    printf("local ref list: %y, %y\n", z, wz);

    plus_equals_global = (1, 2);
    auto wg;
    wg := plus_equals_global;
    add_to(\plus_equals_global, 3);
    printf("param ref global: %y, %y\n", plus_equals_global, wg);

    O o();
    o.m = (1, 2);
    auto wm;
    wm := o.m;
    add_to(\o.m, 3);
    printf("param ref member: %y, %y\n", o.m, wm);
}

# An assignment of a weakly designated container that the variable holds already, with another holder, is a share
# point (qore#7342): only the store of the result of a += that changed it in place gives it back (#7421)
sub self_assignment() {
    auto a = (1, 2);
    auto w;
    w := a;
    auto b = a;
    a = b;
    printf("self assignment: %y, %y\n", a, w);
    a += 3;
    printf("self assignment +=: %y, %y\n", a, w);

    auto c = (1, 2);
    auto wc;
    wc := c;
    c = c ?? ();
    printf("self assignment of the sole holder: %y, %y\n", c, wc);
    c += 3;
    printf("self assignment of the sole holder +=: %y, %y\n", c, wc);
}

string sub no_key() {
    throw "NO-KEY";
}

# += of a temporary into every other place: one without a value takes a copy of a weakly designated container, as an
# assignment does, and one with a value takes its elements; the temporary is released when the operator ends, also where
# the operation took it over (qore#10035)
sub plus_equals_places() {
    O o();
    o.m += mk();
    o.m.b = 2;
    printf("+= into a member: %y, %y\n", gw, o.m);
    o.m += mk();
    printf("+= into a member with a value: %y, %y\n", gw, o.m);

    hash<auto> h = {};
    h.k += mk();
    h.k.b = 2;
    printf("+= into a hash key: %y, %y\n", gw, h);
    string key = "d";
    h{key} += mk();
    h{key}.b = 3;
    printf("+= into an evaluated hash key: %y, %y\n", gw, h);

    list<auto> l = ();
    l[0] += mk();
    l[0].b = 2;
    printf("+= into a list element: %y, %y\n", gw, l);
    l += mkl();
    printf("+= of a list to a list: %y, %y\n", gwl, l);

    gplace = NOTHING;
    gplace += mk();
    gplace.b = 2;
    printf("+= into a global: %y, %y\n", gw, gplace);

    auto cv;
    code c = sub () { cv += mk(); cv.b = 2; };
    c();
    printf("+= into a closure variable: %y, %y\n", gw, cv);

    auto v;
    v += {"z": 0};
    v += mk();
    printf("+= into a local with a value: %y, %y\n", gw, v);

    # the value of the operation is used: the local is the one holder
    auto u;
    int n = (u += mk()).size();
    u.b = 2;
    printf("+= into an empty local, value used: %y, %d\n", gw, n);

    try {
        h.t += mk();
        h.t.b = 4;
        printf("+= into a hash key in a try block: %y, %y\n", gw, h.t);
        o.m = NOTHING;
        o.m += mk();
        printf("+= into a member in a try block: %y, %y\n", gw, o.m);
        l += mkl();
        printf("+= of a list to a list in a try block: %y, %y\n", gwl, l);
    } catch (hash<ExceptionInfo> ex) {
        printf("+= in a try block: %s\n", ex.err);
    }

    # one += that runs more than once gets a new temporary each time, also from one of two branches
    for (int i = 0; i < 3; ++i) {
        auto x;
        x += (i % 2) ? mk() : mk();
        x.i = i;
        printf("+= of a conditional value, round %d: %y, %y\n", i, gw, x);
        h.r += mk();
        printf("+= into one hash key, round %d: %y, %y\n", i, gw, h.r);
    }

    # the operand is evaluated before the key, which raises an exception: += does not run, and the temporary is released
    try {
        h{no_key()} += mk();
    } catch (hash<ExceptionInfo> ex) {
        printf("+= with a key that raises %s: %y, %y\n", ex.err, gw, h.r);
    }
}

#! runs a case by its name: each case is called by name, so that JIT and tiered execution run it as native code
#! (a call through a call reference runs on the IR tier, and is compiled only when it returns)
sub run_case(string name) {
    switch (name) {
        case "local_assignment": local_assignment(); break;
        case "nested_target": nested_target(); break;
        case "parameter": parameter(); break;
        case "parameter_observed": parameter_observed(); break;
        case "list_element": list_element(); break;
        case "hash_key": hash_key(); break;
        case "object_member": object_member(); break;
        case "return_value": return_value(); break;
        case "foreach_variable": foreach_variable(); break;
        case "member_path": member_path(); break;
        case "moves": moves(); break;
        case "untyped_plus_equals": untyped_plus_equals(); break;
        case "reference_plus_equals": reference_plus_equals(); break;
        case "self_assignment": self_assignment(); break;
        case "copy_on_write": copy_on_write(); break;
        case "share_points_of_moves": share_points_of_moves(); break;
        case "list_growth": list_growth(); break;
        case "plus_equals_places": plus_equals_places(); break;
    }
}

const CaseNames = (
    "local_assignment",
    "nested_target",
    "parameter",
    "parameter_observed",
    "list_element",
    "hash_key",
    "object_member",
    "return_value",
    "foreach_variable",
    "member_path",
    "moves",
    "copy_on_write",
    "share_points_of_moves",
    "list_growth",
    "untyped_plus_equals",
    "reference_plus_equals",
    "self_assignment",
    "plus_equals_places",
);

# a case named on the command line runs alone
*string only = ARGV[0];
foreach string n in (CaseNames) {
    if (!only || only == n) {
        try {
            run_case(n);
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s: %s\n", n, ex.err, ex.desc);
        }
    }
}
printf("done\n");
