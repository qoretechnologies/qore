#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# the remove operator on a local variable itself (qore#7791): the value, the variable left without one, the release of
# the value and the destructor order, in every execution mode and in qcc executables; remove-local.expected has the
# output of the AST interpreter

%modern
%allow-weak-references

class D {
    public {
        string name;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        printf("  ~%s\n", name);
    }
}

#! raises its exception when it is destroyed
class Bad {
    destructor() {
        throw "BAD-DESTRUCTOR", "bad";
    }
}

class Holder {
    string takeName(*D d) {
        printf("  takeName %s\n", d ? d.name : "<nothing>");
        return d ? d.name : "<nothing>";
    }
}

string sub take(*D d) {
    printf("  take %s\n", d ? d.name : "<nothing>");
    return d ? d.name : "<nothing>";
}

int sub take_hash(*hash<auto> h) {
    return h ? h.size() : -1;
}

string sub take_two(*D a, *D b) {
    return sprintf("%s/%s", a ? a.name : "<nothing>", b ? b.name : "<nothing>");
}

string sub thrower(*D d) {
    printf("  thrower %s\n", d ? d.name : "<nothing>");
    throw "THROWER", d ? d.name : "<nothing>";
}

*D sub throw_d() {
    throw "THROW-D", "throw_d";
}

#! removes an untyped parameter, which can be a reference
auto sub remove_untyped_param(auto v) {
    return remove v;
}

#! removes a reference parameter
auto sub remove_ref_param(reference<auto> r) {
    return remove r;
}

#! removes a typed parameter
*hash<auto> sub remove_hash_param(hash<auto> h) {
    auto r = remove h;
    printf("  param after remove: %y\n", h);
    return r;
}

sub untyped() {
    print("untyped:\n");
    auto a = {"a": 1};
    auto r = remove a;
    printf("  r: %y a: %y\n", r, a);
    auto o = new D("u1");
    printf("  before remove o\n");
    remove o;
    printf("  after remove o: %y\n", o);
    auto n;
    printf("  never assigned: %y\n", remove n);
}

sub typed() {
    print("typed:\n");
    hash<auto> h = {"a": 1, "b": 2};
    auto r = remove h;
    printf("  r: %y h: %y is nothing: %y\n", r, h, h === NOTHING);
    list<auto> l = (1, 2);
    printf("  list: %y after: %y\n", remove l, l);
    string s = "str";
    printf("  string: %y after: %y\n", remove s, s);
    D d("t1");
    printf("  before remove d\n");
    remove d;
    printf("  after remove d: %y\n", d);
    *D od = new D("t2");
    auto rod = remove od;
    printf("  removed *D: %s od: %y\n", rod.name, od);
    remove rod;
    printf("  after remove rod\n");
    # assigned again after the remove
    h = {"c": 3};
    printf("  reassigned: %y\n", h);
}

sub scalars() {
    print("scalars:\n");
    int i = 5;
    auto ri = remove i;
    printf("  int: %y after: %y\n", ri, i);
    float f = 1.5;
    auto rf = remove f;
    printf("  float: %y after: %y\n", rf, f);
    bool b = True;
    auto rb = remove b;
    printf("  bool: %y after: %y\n", rb, b);
    number n = 2.5n;
    printf("  number: %y after: %y\n", remove n, n);
    softint si = "7";
    printf("  softint: %y after: %y\n", remove si, si);
    *int oi = 3;
    printf("  *int: %y after: %y\n", remove oi, oi);
    *float ofl = 2.5;
    printf("  *float: %y after: %y\n", remove ofl, ofl);
    *bool ob = True;
    printf("  *bool: %y after: %y\n", remove ob, ob);
    *int oi2 = 4;
    auto roi2 = remove oi2;
    printf("  *int statement: %y after: %y plus: %y\n", roi2, oi2, oi2 + 1);
    int sum = 0;
    for (int j = 0; j < 3; ++j) {
        int k = j * 10;
        sum += remove k;
        printf("  loop k after: %y\n", k);
    }
    printf("  int loop sum: %d\n", sum);
}

#! containers and strings changed in place before and after the remove
sub containers() {
    print("containers:\n");
    for (int i = 0; i < 3; ++i) {
        list<int> l = ();
        l += i;
        l += i + 1;
        printf("  list: %y\n", remove l);
        l += 9;
        printf("  list after: %y\n", l);
        string s = "a";
        s += sprintf("%d", i);
        printf("  string: %y\n", remove s);
        s += "z";
        printf("  string after: %y\n", s);
        hash<auto> h = {"k": i};
        h.x = 1;
        printf("  hash: %y\n", remove h);
        h.y = 2;
        printf("  hash after: %y\n", h);
        auto u = (i, "s");
        u += "u";
        printf("  untyped list: %y\n", remove u);
        u += "v";
        printf("  untyped after: %y\n", u);
    }
}

sub call_args() {
    print("call args:\n");
    D e("c1");
    printf("  call: %s\n", take(remove e));
    printf("  after call e: %y\n", e);
    D e2("c2");
    Holder holder();
    printf("  method: %s\n", holder.takeName(remove e2));
    printf("  after method e2: %y\n", e2);
    D a("c3");
    D b("c4");
    printf("  two: %s\n", take_two(remove a, remove b));
    D same("c5");
    printf("  same local twice: %s\n", take_two(same, remove same));
    printf("  after same: %y\n", same);
    hash<auto> h = {"x": 1};
    printf("  hash arg: %d after: %y\n", take_hash(remove h), h);
    auto u = new D("c6");
    printf("  untyped arg: %s\n", take(remove u));
    printf("  closure call: %s\n", (string sub (*D x) { return x ? x.name : "<nothing>"; })(remove u));
    D c7("c7");
    code c = \take();
    printf("  call reference: %s\n", c(remove c7));
    list<string> names = map take($1), (remove a, new D("c8"));
    printf("  map: %y\n", names);
    D c9("c9");
    printf("  expression: %s\n", (remove c9).name);
    printf("  end of call args\n");
}

sub loops() {
    print("loops:\n");
    int s = 0;
    for (int i = 0; i < 3; ++i) {
        hash<auto> h = {"i": i, "j": i};
        s += take_hash(remove h);
        printf("  iteration %d h: %y\n", i, h);
    }
    printf("  sum: %d\n", s);
    *D x;
    for (int i = 0; i < 3; ++i) {
        x = new D(sprintf("L%d", i));
        printf("  removing %s\n", x.name);
        remove x;
        printf("  removed: %y\n", x);
    }
    D y("W0");
    int n = 0;
    while (n < 3) {
        printf("  while %d: %s\n", n, take(remove y));
        y = new D(sprintf("W%d", ++n));
    }
    printf("  end loop y: %s\n", y.name);
    foreach hash<auto> e in (({"a": 1}, {"b": 2})) {
        auto v = remove e;
        printf("  foreach element: %y e: %y\n", v, e);
    }
    foreach D fd in ((new D("F0"), new D("F1"))) {
        printf("  foreach object: %s\n", take(remove fd));
    }
    printf("  end of loops\n");
}

sub exceptions() {
    print("exceptions:\n");
    D d("x1");
    try {
        thrower(remove d);
    } catch (hash<ExceptionInfo> ex) {
        printf("  caught %s: %s d: %y\n", ex.err, ex.desc, d);
    }
    D d2("x2");
    try {
        printf("  never printed %s\n", take_two(remove d2, throw_d()));
    } catch (hash<ExceptionInfo> ex) {
        printf("  caught %s: %s d2: %y\n", ex.err, ex.desc, d2);
    }
    Bad bad();
    try {
        remove bad;
        printf("  never printed\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("  caught %s bad: %y\n", ex.err, bad);
    }
    auto bad2 = new Bad();
    try {
        auto r = remove bad2;
        printf("  removed bad2: %y\n", r.className());
    } catch (hash<ExceptionInfo> ex) {
        printf("  caught %s bad2: %y\n", ex.err, bad2);
    }
    for (int i = 0; i < 2; ++i) {
        D l(sprintf("x3-%d", i));
        try {
            thrower(remove l);
        } catch (hash<ExceptionInfo> ex) {
            printf("  caught %s: %s l: %y\n", ex.err, ex.desc, l);
        }
    }
    printf("  end of exceptions\n");
}

sub weak() {
    print("weak:\n");
    hash<auto> h = {"a": 1};
    hash<auto> w := h;
    auto r = remove w;
    printf("  hash: %y w: %y h: %y\n", r, w, h);
    D o("w1");
    D wo := o;
    remove wo;
    printf("  object weak removed: wo: %y o: %s\n", wo, o.name);
    D wo2 := o;
    auto r2 = remove wo2;
    printf("  object weak value: %s wo2: %y\n", r2.name, wo2);
    remove r2;
    printf("  after remove r2: %s\n", o.name);
    remove o;
    printf("  after remove o\n");
    list<auto> l = (1, 2);
    list<auto> wl := l;
    printf("  list weak: %y wl: %y l: %y\n", remove wl, wl, l);
}

sub references() {
    print("references:\n");
    hash<auto> h = {"a": 1, "b": 2};
    printf("  untyped param ref: %y h: %y\n", remove_untyped_param(\h.a), h);
    printf("  ref param: %y h: %y\n", remove_ref_param(\h.b), h);
    hash<auto> h2 = {"k": "v"};
    printf("  untyped param value: %y h2: %y\n", remove_untyped_param(h2), h2);
    printf("  typed param: %y h2: %y\n", remove_hash_param(h2), h2);
    hash<auto> h3 = {"c": 3, "d": 4};
    reference<auto> rc = \h3.c;
    printf("  local reference: %y h3: %y\n", remove rc, h3);
    auto ar = \h3.d;
    printf("  untyped local reference: %y h3: %y\n", remove ar, h3);
}

sub closures() {
    print("closures:\n");
    hash<auto> c = {"a": 1};
    code f = auto sub () { return c; };
    auto r = remove c;
    printf("  captured before: %y closure: %y\n", r, f());
    hash<auto> c2 = {"b": 2};
    auto r2 = remove c2;
    code g = auto sub () { return c2; };
    printf("  captured after: %y closure: %y\n", r2, g());
    D cd("cl1");
    code k = string sub () { return cd ? cd.name : "<nothing>"; };
    printf("  captured object: %s\n", take(remove cd));
    printf("  closure after: %s\n", k());
    hash<auto> c3 = {"x": 1};
    code set = sub () { c3 = {"y": 2}; };
    set();
    printf("  set in closure, removed: %y after: %y\n", remove c3, c3);
}

int sub take_size(hash<auto> h) {
    return h.size();
}

int sub one() {
    return 1;
}

string sub pair(string a, string b) {
    return a + b;
}

#! reads of a removed local of a type that does not accept NOTHING in the next iteration of a loop: the read gives
#! NOTHING to a parameter that does not accept it, a call of NOTHING, the size of NOTHING
sub reads_after_remove() {
    print("reads after remove:\n");
    hash<auto> h = {"a": 1};
    code c = \one();
    string s = pair("left", "right");
    for (int i = 0; i < 2; ++i) {
        try {
            printf("  hash param: %y\n", take_size(h));
        } catch (hash<ExceptionInfo> ex) {
            printf("  hash param: %s\n", ex.err);
        }
        try {
            printf("  call: %y\n", c());
        } catch (hash<ExceptionInfo> ex) {
            printf("  call: %s\n", ex.err);
        }
        printf("  string size: %y\n", s.size());
        remove h;
        remove c;
        remove s;
    }
}

#! a call through a removed code local, outside a try block
sub call_removed_code() {
    code c = \one();
    remove c;
    printf("  never printed: %y\n", c());
}

#! a function whose root block declares no locals: a removed string local of a nested block
sub nested_block_string() {
    if (True) {
        string s = "abc";
        auto r = remove s;
        printf("  nested string: %y %y\n", r, s);
    }
    if (True) {
        hash<auto> h = {"n": 1};
        printf("  nested hash: %y %y\n", remove h, h);
    }
}

sub no_root_locals() {
    print("no root locals:\n");
    nested_block_string();
    try {
        call_removed_code();
    } catch (hash<ExceptionInfo> ex) {
        printf("  call outside try: %s\n", ex.err);
    }
}

untyped();
typed();
scalars();
containers();
call_args();
loops();
exceptions();
weak();
references();
closures();
reads_after_remove();
no_root_locals();
print("done\n");
