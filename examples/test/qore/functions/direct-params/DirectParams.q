#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# calls whose arguments the IR interpreter binds to the parameter slots of the callee (direct parameters, qore#8300),
# and the calls that bind them on the runtime stack instead: argv users, reference parameters, default arguments,
# closure-captured parameters, references to a parameter, arguments that need a conversion or a type check, references
# and weak references given to untyped parameters; the output is the AST interpreter's in every execution mode

%modern
%allow-weak-references

our list<string> log = ();

class D {
    public {
        string n;
    }
    constructor(string n) {
        self.n = n;
    }
    destructor() {
        log += "D " + n + " destroyed";
    }
}

class C {
    public {
        int k = 100;
    }

    int m(int x) {
        return x + k;
    }

    int pm_caller(int x) {
        return pm(x) * 2;
    }

    private int pm(int x) {
        int y = x + k;
        return y;
    }

    static int s(int a, int b) {
        int c = a * b;
        return c;
    }

    static string sv(string a, float f) {
        string r = a + "/" + f;
        return r;
    }
}

# plain typed parameters
int sub add(int a, int b) {
    int c = a + b;
    return c;
}

string sub cat(string a, string b, bool upper) {
    string r = a + b;
    return upper ? r.upr() : r;
}

float sub half(float f) {
    float r = f / 2;
    return r;
}

# a parameter assigned in the callee: the caller's variable keeps its value
int sub assign_param(int a) {
    a += 5;
    a *= 2;
    return a;
}

# containers: a change in the callee copies the container (the caller's is unchanged)
list<int> sub push_list(list<int> l) {
    l += 99;
    return l;
}

hash<auto> sub set_key(hash<auto> h) {
    h.added = 2;
    return h;
}

# untyped parameters
auto sub untyped(auto a, auto b) {
    auto c = a;
    if (b.typeCode() == NT_INT) {
        return c + b;
    }
    return sprintf("%y+%y", c, b);
}

# an auto parameter given a reference: the assignment writes through it
sub write_through(auto a) {
    a = 42;
}

# a parameter that takes a conversion (float from int, softint from string, *int from NOTHING)
float sub to_float(float f) {
    float r = f + 0.5;
    return r;
}

int sub soft(softint i) {
    int r = i + 1;
    return r;
}

string sub opt(*int i) {
    string r = sprintf("%y", i);
    return r;
}

# argv users
auto sub use_argv(int a) {
    return sprintf("%d %y", a, argv);
}

auto sub use_implicit(int a) {
    return sprintf("%d %y", a, $1);
}

# a default argument
int sub with_default(int a, int b = 7) {
    int c = a * b;
    return c;
}

# a parameter captured by a closure
int sub captured(int a) {
    code c = int sub () { return a + 1; };
    a += 10;
    return c();
}

# a reference to a parameter given to another function
sub incr(reference<int> r) {
    r += 3;
}

int sub ref_to_param(int a) {
    incr(\a);
    return a;
}

# a reference parameter
int sub ref_param(reference<int> r, int b) {
    r += b;
    int c = r;
    return c;
}

# overloaded variants
string sub ov(int i) {
    string r = "int " + i;
    return r;
}

string sub ov(string s) {
    string r = "string " + s;
    return r;
}

# recursion
int sub fib(int n) {
    if (n < 2) {
        return n;
    }
    int a = fib(n - 1);
    return a + fib(n - 2);
}

int sub depth(int n) {
    if (!n) {
        return 0;
    }
    int r = depth(n - 1);
    return r + 1;
}

# an exception raised in the callee, and the parameter's value at the throw
int sub thrower(int a) {
    int b = a * 2;
    if (b > 10) {
        throw "TOO-BIG", sprintf("%d", b);
    }
    return b;
}

# an object given to an auto parameter: its destructor runs after the call, when its last reference goes
string sub takes(auto o, int marker) {
    log += sprintf("in takes %s %d", o.n, marker);
    string r = o.n;
    return r;
}

# a typed object parameter (bound on the runtime stack)
string sub takes_typed(D o) {
    log += "in takes_typed " + o.n;
    string r = o.n;
    return r;
}

# on_exit and catch blocks that read a parameter
string sub handlers(int a) {
    on_exit log += sprintf("handlers on_exit a=%d", a);
    try {
        if (a > 1) {
            throw "ERR", sprintf("%d", a);
        }
    } catch (hash<ExceptionInfo> ex) {
        log += sprintf("handlers catch a=%d %s", a, ex.desc);
    }
    string r = "handlers " + a;
    return r;
}

# a temporary object in an auto parameter, an object returned and an on_exit block that throws: the releases with an
# exception pending (#6039)
D sub release_order(auto o) {
    on_exit {
        log += "release_order on_exit " + o.n;
        throw "ON-EXIT", o.n;
    }
    return new D("returned");
}

# a parameter reassigned after a body local: the order of their destructors at an exception, at a return with a
# returned object, and with an on_exit block that throws
sub reassign_throw(auto o) {
    auto l = new D("rl");
    o = new D("ro2");
    throw "X";
}

D sub reassign_return(auto o) {
    auto l = new D("gl");
    o = new D("go2");
    return new D("gret");
}

D sub reassign_on_exit(auto o) {
    on_exit {
        log += "reassign_on_exit on_exit";
        throw "ON-EXIT";
    }
    auto l = new D("hl");
    o = new D("ho2");
    return new D("hret");
}

# auto parameters given a list and a hash that the callee changes (the caller's are unchanged)
auto sub auto_list(auto l) {
    l += 99;
    return l;
}

auto sub auto_hash(auto h) {
    h.added = 2;
    return h;
}

# the call stack inside a call with direct parameters
string sub stack_top(int a) {
    list<hash<CallStackInfo>> cs = get_thread_call_stack();
    # the first entry is get_thread_call_stack() itself
    string r = sprintf("%s:%d %s:%d %d", cs[1].function, cs[1].line, cs[2].function, cs[2].line, a);
    return r;
}

# variadic, without and with argv
int sub variadic(int a, ...) {
    int r = a + 1;
    return r;
}

auto sub variadic_argv(int a, ...) {
    return sprintf("%d %y", a, argv);
}

sub run() {
    printf("add: %d\n", add(2, 3));
    printf("cat: %s %s\n", cat("a", "b", False), cat("x", "y", True));
    printf("half: %y\n", half(5.0));
    int v = 3;
    printf("assign_param: %d v=%d\n", assign_param(v), v);
    list<int> l = (1, 2);
    printf("push_list: %y l=%y\n", push_list(l), l);
    hash<auto> h = {"a": 1};
    printf("set_key: %y h=%y\n", set_key(h), h);
    printf("untyped: %y %y\n", untyped(1, 2), untyped("a", "b"));

    int x = 1;
    write_through(\x);
    printf("write_through: x=%d\n", x);

    auto i = 4;
    printf("to_float: %y\n", to_float(i));
    auto s = "12";
    printf("soft: %y\n", soft(s));
    printf("opt: %s %s\n", opt(), opt(5));

    printf("use_argv: %s\n", use_argv(1));
    printf("use_implicit: %s\n", use_implicit(2));
    printf("with_default: %d %d\n", with_default(3), with_default(3, 2));
    printf("captured: %d\n", captured(5));
    printf("ref_to_param: %d\n", ref_to_param(5));
    int rv = 10;
    printf("ref_param: %d rv=%d\n", ref_param(\rv, 5), rv);
    printf("ov: %s %s\n", ov(1), ov("s"));
    printf("fib: %d\n", fib(20));
    printf("depth: %d\n", depth(500));

    try {
        printf("thrower: %d\n", thrower(3));
        thrower(6);
    } catch (hash<ExceptionInfo> ex) {
        printf("thrower: %s %s %s:%d\n", ex.err, ex.desc, ex.callstack[0].function, ex.callstack[0].line);
    }

    # a value of the wrong type for a typed parameter, given through an untyped variable
    auto bad = "not an int";
    try {
        add(bad, 1);
        printf("add(bad): no exception\n");
    } catch (hash<ExceptionInfo> ex) {
        printf("add(bad): %s %s:%d\n", ex.err, ex.callstack[0].function, ex.callstack[0].line);
    }

    C c();
    printf("method: %d\n", c.m(5));
    printf("private method: %d\n", c.pm_caller(1));
    printf("static: %d %s\n", C::s(6, 7), C::sv("a", 1.5));

    D d("held");
    printf("takes: %s\n", takes(d, 1));
    printf("takes temp: %s\n", takes(new D("temp"), 2));
    printf("takes_typed: %s\n", takes_typed(new D("typed")));
    log += "after takes";

    # a weak reference given to an auto parameter
    D strong("weak");
    D weak := strong;
    printf("takes weak: %s\n", takes(weak, 3));
    delete strong;
    log += "after weak";

    printf("handlers: %s %s\n", handlers(1), handlers(2));
    try {
        release_order(new D("arg"));
    } catch (hash<ExceptionInfo> ex) {
        log += "caught " + ex.err + " " + ex.desc;
    }
    log += "after release_order";
    try {
        reassign_throw(new D("rarg"));
    } catch (hash<ExceptionInfo> ex) {
        log += "caught " + ex.err;
    }
    {
        D ret = reassign_return(new D("garg"));
        log += "got " + ret.n;
    }
    try {
        reassign_on_exit(new D("harg"));
    } catch (hash<ExceptionInfo> ex) {
        log += "caught " + ex.err;
    }
    log += "after reassign";
    list<auto> al = (1, 2);
    hash<auto> ah = {"a": 1};
    printf("auto containers: %y %y %y %y\n", auto_list(al), al, auto_hash(ah), ah);

    printf("stack_top: %s\n", stack_top(9));
    printf("variadic: %d %s\n", variadic(1), variadic_argv(1));

    # calls in a loop and in background threads
    int t = 0;
    for (int j = 0; j < 1000; ++j) {
        t += add(j, 1);
    }
    printf("loop: %d\n", t);
    Counter cnt();
    list<int> results = (0, 0, 0, 0);
    for (int k = 0; k < 4; ++k) {
        cnt.inc();
        int kk = k;
        background sub () {
            on_exit cnt.dec();
            int u = 0;
            for (int j = 0; j < 500; ++j) {
                u += add(j, kk);
            }
            results[kk] = u;
        }();
    }
    cnt.waitForZero();
    printf("threads: %y\n", results);
}

run();
printf("log: %y\n", log);
