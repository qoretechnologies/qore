#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the reads of parameters bound on the runtime stack (functions with reference parameters, calls through call
# references and with default arguments); the IR interpreter fills their slots when the frame starts (qore#8274)

%modern

our int g = 1;
our list<string> log = ();

class D {
    public {
        int v;
    }
    constructor(int v) {
        self.v = v;
    }
    destructor() {
        log += "D" + v + " destroyed";
    }
}

class C {
    public {
        int base = 10;
    }

    int m(reference<int> r, int a) {
        r += a;
        return r + base;
    }

    static int s(reference<int> r, int a) {
        int b = r;
        r = b * a;
        return r + b;
    }
}

# the global that a reference parameter refers to is written by a callee between two reads
int sub bump() {
    ++g;
    return 0;
}

int sub read_twice(reference<int> r) {
    int a = r;
    bump();
    return a * 100 + r;
}

# an untyped reference parameter read, written through and read again
auto sub untyped(reference r, auto v) {
    auto before = r;
    r = v;
    return sprintf("%y -> %y", before, r);
}

# a plain parameter of a function with a reference parameter, read, assigned and read again
int sub plain(reference<int> r, int a) {
    int x = a + a;
    a = x * 3;
    r = a;
    return a + x;
}

# a hash parameter changed in the callee: the caller's hash is not
hash<auto> sub hash_param(reference<int> r, hash<auto> h) {
    h.added = r;
    ++r;
    return h;
}

# a list parameter pushed to and read
int sub list_param(reference<int> r, list<auto> l) {
    push l, r;
    r = l.size();
    return l.size();
}

# a closure that captures a parameter
code sub capture(reference<int> r, int a) {
    r += a;
    return int sub (int b) { return a * b + r; };
}

# recursion: each frame reads its own parameters
int sub fact(reference<int> calls, int n) {
    ++calls;
    return n <= 1 ? 1 : n * fact(\calls, n - 1);
}

# a parameter with a default value
int sub dflt(reference<int> r, int a = 5) {
    return r + a;
}

# the reference parameter written in a loop and read in every iteration
int sub loop(reference<int> r, int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        r += i;
        t += r;
    }
    return t;
}

# an on_exit handler reads and writes the parameters
int sub handler(reference<int> r, int a) {
    on_exit {
        r = r * 10 + a;
    }
    return r + a;
}

# an object parameter deleted in the callee: its destructor runs at the delete, before the callee returns
int sub delete_param(reference<int> r, object o) {
    r = o.v;
    delete o;
    log += "after delete";
    return r;
}

# an object parameter assigned another value: the destructor of the first runs at the assignment
int sub reassign_param(reference<int> r, D o) {
    int v = o.v;
    o = new D(v + 1);
    log += "after reassign";
    r = o.v;
    return v;
}

# a parameter read in a callee that raises an exception after the read
int sub throws(reference<int> r, int a) {
    int b = r + a;
    r = b;
    if (b > 5) {
        throw "ERR", sprintf("b: %d r: %d", b, r);
    }
    return b;
}

# a reference parameter given on to another function with a reference parameter
int sub inner(reference<int> r, int a) {
    r += a;
    return r;
}
int sub outer(reference<int> r, int a) {
    int b = r;
    int c = inner(\r, a);
    return b * 1000 + c * 10 + r;
}

int sub main_calls() {
    # read through a reference to a global changed by a callee
    g = 3;
    printf("read_twice: %d g: %d\n", read_twice(\g), g);

    # a reference to a local
    int x = 7;
    printf("untyped: %s x: %y\n", untyped(\x, 9), x);
    string s = "a";
    printf("untyped string: %s s: %y\n", untyped(\s, "b"), s);
    printf("plain: %d x: %d\n", plain(\x, 4), x);

    hash<auto> h = {"a": 1};
    int hc = 2;
    printf("hash_param: %y h: %y hc: %d\n", hash_param(\hc, h), h, hc);

    list<auto> l = (1, 2);
    int lc = 5;
    printf("list_param: %d l: %y lc: %d\n", list_param(\lc, l), l, lc);

    int cv = 1;
    code c = capture(\cv, 4);
    printf("capture: %d cv: %d\n", c(3), cv);

    int calls = 0;
    printf("fact: %d calls: %d\n", fact(\calls, 6), calls);

    int dv = 2;
    printf("dflt: %d %d\n", dflt(\dv), dflt(\dv, 1));

    int lv = 1;
    printf("loop: %d lv: %d\n", loop(\lv, 5), lv);

    int hv = 2;
    printf("handler: %d hv: %d\n", handler(\hv, 3), hv);

    int dp = 0;
    log = ();
    printf("delete_param: %d dp: %d log: %y\n", delete_param(\dp, new D(4)), dp, log);

    int rp = 0;
    log = ();
    int rv = reassign_param(\rp, new D(8));
    printf("reassign_param: %d rp: %d log: %y\n", rv, rp, log);

    int tv = 1;
    try {
        printf("throws: %d\n", throws(\tv, 2));
        throws(\tv, 3);
    } catch (hash<ExceptionInfo> ex) {
        printf("throws: %s: %s tv: %d\n", ex.err, ex.desc, tv);
    }

    int ov = 4;
    printf("outer: %d ov: %d\n", outer(\ov, 3), ov);

    # methods and static methods
    C o();
    int mv = 1;
    printf("method: %d %d mv: %d\n", o.m(\mv, 2), o.m(\mv, 3), mv);
    int sv = 3;
    printf("static: %d sv: %d\n", C::s(\sv, 4), sv);

    # calls through call references bind their parameters on the runtime stack
    code rt = \read_twice();
    g = 5;
    printf("call reference: %d g: %d\n", rt(\g), g);
    code pl = \plain();
    int pv = 0;
    printf("call reference plain: %d pv: %d\n", pl(\pv, 2), pv);
    code df = \dflt();
    printf("call reference dflt: %d\n", df(\dv));
    return 0;
}

# the same calls repeated, so that the call sites take their inline paths after their first calls
int sub repeat() {
    int t = 0;
    for (int i = 0; i < 50; ++i) {
        int x = i;
        t += plain(\x, i) + x;
        int y = i;
        t += loop(\y, 3) + y;
        g = i;
        t += read_twice(\g) + g;
        t += dflt(\y);
    }
    return t;
}

# threads call the functions on locals of their own
int sub threads() {
    Counter cnt();
    list<int> res = (0, 0, 0, 0);
    for (int n = 0; n < 4; ++n) {
        int tn = n;
        cnt.inc();
        background sub () {
            on_exit cnt.dec();
            int t = 0;
            for (int i = 0; i < 200; ++i) {
                int x = i + tn;
                t += plain(\x, tn) + x;
                int y = tn;
                t += loop(\y, 4) + y;
            }
            res[tn] = t;
        }();
    }
    cnt.waitForZero();
    return foldl $1 + $2, res;
}

main_calls();
printf("repeat: %d\n", repeat());
printf("threads: %d\n", threads());
