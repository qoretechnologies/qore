#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# the calls of runtime-matched-call-args.qtest (qore#8056): calls whose variant is matched at run time (an argument's
# type is not known to be the type of the parameter when the call is parsed), whose argument list the IR interpreter
# and native code take from the thread's spare lists, give the same results and release their arguments in the same
# order in every execution mode

%modern

# the destructions, in order
list<string> log = ();

class R {
    public {
        string name;
        int v = 1;
    }

    constructor(string name) {
        self.name = name;
    }

    destructor() {
        log += name;
    }
}

#! makes calls whose variant is matched at run time while it is destroyed: while an argument of such a call is released
class Nested inherits R {
    constructor(string name) : R(name) {
    }

    destructor() {
        list<R> l = (new R(name + "-n0"), new R(name + "-n1"));
        log += sprintf("%s: nested %d", name, take_r(l[0]) + take_r(l[1]));
    }
}

int sub take_r(R r) {
    return r.v;
}

string sub take_str(string s) {
    return s + "!";
}

int sub take_int(int i) {
    return i * 2;
}

# an overloaded function: the variant is chosen by the type of the argument at run time
string sub ov(int i) {
    return sprintf("int %d", i);
}
string sub ov(string s) {
    return sprintf("string %s", s);
}
string sub ov(R r) {
    return sprintf("R %s", r.name);
}

# keeps the arguments of its call that follow its parameters
*list<auto> saved;
sub keep_argv(R r, ...) {
    saved = argv;
}

# keeps all the arguments of its call
sub keep_all(...) {
    saved = argv;
}

# returns a closure that keeps the arguments of its call that follow its parameter
code sub capture_argv(R r, ...) {
    list<auto> a = argv;
    return string sub () { return a[0].name; };
}

# a list whose element types are not known when calls are parsed
list<auto> sub get_untyped_list() {
    return ("not an R",);
}

int sub raise_r(R r) {
    throw "TEST-ERROR", r.name;
}

# a parameter with a default value that the call does not give
int sub with_default(R r, int k = 2) {
    return r.v * k;
}

hash<auto> sub modify_hash(hash<auto> h) {
    h.changed = 1;
    return h;
}

int sub recurse(R r, int n) {
    if (!n) {
        return r.v;
    }
    list<R> l = (new R(sprintf("rec-%d", n)),);
    return recurse(l[0], n - 1) + r.v;
}

int sub many(R a0, R a1, R a2, R a3, R a4, R a5, R a6, R a7, R a8, R a9, R a10, R a11, R a12, R a13, R a14, R a15,
        R a16) {
    return a0.v + a16.v;
}

#! makes a call of 17 arguments matched at run time while it is destroyed: while the larger spare argument list of the
#! thread is taken by the call that releases it
class NestedMany inherits R {
    constructor(string name) : R(name) {
    }

    destructor() {
        list<R> l = map new R(sprintf("%s-%d", name, $1)), xrange(17);
        log += sprintf("%s: nested many %d", name, many(l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7], l[8], l[9],
            l[10], l[11], l[12], l[13], l[14], l[15], l[16]));
    }
}

# returns an object as *R: a call that it gives an argument to is matched at run time
*R sub make_nested_many(string name) {
    return new NestedMany(name);
}

sub run() {
    # temporaries read from a list: each is released when its call returns
    {
        list<R> l = (new R("t0"), new R("t1"));
        int t = 0;
        for (int i = 0; i < 4; ++i) {
            t += take_r(l[i % 2]);
        }
        printf("objects: %d\n", t);
    }
    log += "after objects";

    # values that need no reference count, and strings
    {
        list<int> li = (1, 2, 3);
        list<string> ls = ("a" + 1, "b" + 2);
        int t = 0;
        string s;
        for (int i = 0; i < 6; ++i) {
            t += take_int(li[i % 3]);
            s += take_str(ls[i % 2]);
        }
        printf("ints: %d strings: %s\n", t, s);
    }

    # the variant of an overloaded function is chosen at run time
    {
        list<auto> l = (1, "two", new R("ov"));
        foreach auto v in (l) {
            printf("%s\n", ov(v));
        }
    }
    log += "after overloads";

    # the called code keeps the argument list: it is not reused by later calls, and keeps its value
    {
        list<R> l = (new R("kept"), new R("other"));
        keep_argv(l[1], l[0]);
        take_r(l[1]);
        take_r(l[1]);
        printf("kept argv: %s %d\n", saved[0].name, saved.size());
        l = ();
        log += "list released";
        saved = NOTHING;
        log += "saved released";
        l = (new R("all0"), new R("all1"));
        keep_all(l[0], l[1]);
        take_r(l[1]);
        printf("kept all: %s %s %d\n", saved[0].name, saved[1].name, saved.size());
        l = ();
        log += "all list released";
        saved = NOTHING;
        log += "all saved released";
    }

    # a closure keeps the argument list of the call that created it
    {
        list<R> l = (new R("captured"), new R("first"));
        *code c = capture_argv(l[1], l[0]);
        l = ();
        take_r((new R("between"),)[0]);
        printf("closure: %s\n", c());
        c = NOTHING;
        log += "closure released";
    }

    # an argument's destructor makes calls of the same kind while the argument is released
    {
        list<R> l = (new Nested("nested"),);
        take_r(l[0]);
        l = ();
        log += "after nested";
    }

    # the called code raises an exception: the argument is released, and later calls work
    for (int i = 0; i < 2; ++i) {
        list<R> l = (new R(sprintf("raise-%d", i)),);
        try {
            raise_r(l[0]);
        } catch (hash<ExceptionInfo> ex) {
            printf("caught: %s: %s\n", ex.err, ex.desc);
        }
    }
    log += "after exceptions";

    # an argument that the parameter does not accept: the exception is the AST interpreter's
    {
        list<R> l = (new R("only"),);
        try {
            take_r(l[5]);
        } catch (hash<ExceptionInfo> ex) {
            printf("type error: %s\n", ex.err);
        }
        list<auto> la = get_untyped_list();
        try {
            take_r(la[0]);
        } catch (hash<ExceptionInfo> ex) {
            printf("type error: %s\n", ex.err);
        }
    }

    # a builtin function that returns the list of the arguments of its call: the list is kept, and not reused by later
    # calls
    {
        list<R> l = (new R("listed0"), new R("listed1"));
        list<auto> kept = list(l[0], l[1]);
        take_r(l[1]);
        take_r(l[0]);
        printf("builtin kept: %s %s %d\n", kept[0].name, kept[1].name, kept.size());
        l = ();
        log += "builtin list released";
        kept = ();
        log += "builtin kept released";
    }

    # a parameter with a default value
    {
        list<R> l = (new R("default"),);
        printf("default: %d\n", with_default(l[0]));
    }

    # the called code changes its parameter: the caller's value is unchanged
    {
        list<hash<auto>> l = ({"a": 1},);
        hash<auto> h = modify_hash(l[0]);
        printf("hash: %y %y\n", l[0], h);
    }

    # recursion: each level takes a list of its own
    {
        list<R> l = (new R("rec-top"),);
        printf("recursion: %d\n", recurse(l[0], 20));
    }
    log += "after recursion";

    # more arguments than a small spare list holds: the calls after the first reuse the thread's larger spare list
    {
        list<R> l = map new R(sprintf("m%d", $1)), xrange(17);
        int t = 0;
        for (int i = 0; i < 3; ++i) {
            t += many(l[0], l[1], l[2], l[3], l[4], l[5], l[6], l[7], l[8], l[9], l[10], l[11], l[12], l[13], l[14],
                l[15], l[16]);
        }
        printf("many: %d\n", t);
        # the argument list of the call holds the only reference to the first argument, whose destructor makes a call
        # of as many arguments while the list is released
        printf("many nested: %d\n", many(make_nested_many("nm"), l[1], l[2], l[3], l[4], l[5], l[6], l[7], l[8],
            l[9], l[10], l[11], l[12], l[13], l[14], l[15], l[16]));
    }
    log += "after many";
}

run();
printf("%Y\n", log);

# threads: each takes lists of its own; the counts are checked, as the order of destructions between threads is not
# deterministic
Counter c();
list<int> totals = ();
Mutex m();
for (int t = 0; t < 4; ++t) {
    c.inc();
    background sub () {
        on_exit c.dec();
        list<R> l = (new R("x"), new R("y"));
        int sum = 0;
        for (int i = 0; i < 200; ++i) {
            sum += take_r(l[i % 2]) + take_int((1, 2)[i % 2]);
        }
        m.lock();
        on_exit m.unlock();
        totals += sum;
    }();
}
c.waitForZero();
printf("threads: %y\n", sort(totals));
