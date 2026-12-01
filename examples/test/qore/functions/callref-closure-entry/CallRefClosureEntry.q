#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls of closures through their call-reference entries (qore#5578 A2): in a program compiled with qcc, a call of a
# closure whose target is not known at the call calls the call-reference entry of the closure's native fast entry
# (qore_rt_call_ref_<r>_<a>_v1(), qore_rt_call_ref_boxed_v1()) when the closure and the call allow it, and the generic
# call path otherwise; the result, exceptions and call stacks of every case must be those of the AST interpreter.  The
# cases use closures without captured variables, with captured read-only int, float and bool variables (which the
# runtime reads when the call is made, for a closure body without calls), captured variables written by another
# closure, by the code that created the closure and emptied with delete between calls, closures whose bodies make
# calls, nested closures, closures created in methods, static methods and other threads, closures that raise
# exceptions (also in try blocks), wrong argument types and arities, named arguments and optional results.
#
# Prints a line for each case.  With the argument "report" (debug builds), it prints after each case whether its calls
# took a call-reference entry ("native", dbg_function_reference_native_calls()) or not ("generic") instead.

%modern
%no-child-restrictions

const N = 200;

const StackFunctions = {
    "<anonymous closure>": True, "call_int": True, "catch_div": True, "loop_int": True, "deep_closure": True,
};

bool report = ARGV[0] == "report";

# a function whose native fast entry is context-independent: a closure body that calls it makes a call
int sub helper_step(int v) {
    return (v * 2) & 65535;
}

int sub loop_int(code<int(int)> f, int n, int seed) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        seed = f(seed);
        sum += seed;
    }
    return sum;
}

float sub loop_float(code<float(float)> f, int n, float seed) {
    float v = seed;
    float sum = 0.0;
    for (int i = 0; i < n; ++i) {
        v = f(v);
        sum += v;
    }
    return sum;
}

int sub loop_bool(code<bool(bool)> f, int n) {
    bool b = False;
    int trues = 0;
    for (int i = 0; i < n; ++i) {
        b = f(b);
        if (b) {
            ++trues;
        }
    }
    return trues;
}

auto sub call0(code f) {
    return f();
}

auto sub call1(code f, auto x) {
    return f(x);
}

auto sub call_int(code f, int x) {
    return f(x);
}

int sub call_typed(code<int(int)> f, int x) {
    return f(x);
}

auto sub call2(code f, auto a, auto b) {
    return f(a, b);
}

auto sub call_named(code f) {
    return f(v: 7);
}

# calls in a try block, the invoke form of the call
int sub catch_div(code<int(int)> f, int n) {
    int caught = 0;
    int sum = 0;
    for (int i = -n; i < n; ++i) {
        try {
            sum += f(i);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DIVISION-BY-ZERO") {
                ++caught;
            }
        }
    }
    return sum * 10 + caught;
}

code<int(int)> sub make_plain() {
    return int sub (int v) { return (v * 33 + 17) & 65535; };
}

code<int(int)> sub make_captured(int inc) {
    return int sub (int v) { return (v * 33 + inc) & 65535; };
}

code<float(float)> sub make_fcaptured(float k) {
    return float sub (float v) { return k - v; };
}

code<bool(bool)> sub make_bcaptured(bool flip) {
    return bool sub (bool b) { return flip ? !b : b; };
}

code sub make_multi(int a, float f, bool b) {
    return int sub (int x, int y) { return b ? x * a + int(f) + y : y - x; };
}

# captured variables of one kind that the body uses in another order than their declaration: the entry takes them in
# the compiler's order, which the runtime maps by name to the closure's variables
code<int(int)> sub make_order(int first, int second, int third) {
    return int sub (int x) { return third * 10000 + second * 100 + first * 10 + x; };
}

# captured variables of different kinds that the body uses in another order than their declaration
code<int(int)> sub make_mixed_order(float f, bool b) {
    return int sub (int x) { return b ? int(f) + x : x; };
}

code<int()> sub make_zero(int k) {
    return int sub () { return k * 2; };
}

code<int(int)> sub make_wide() {
    return int sub (int v) { return ((v * 33 + 17) & 65535) | 1125899906842624; };
}

code<float(float)> sub make_tagged() {
    return float sub (float v) { return -9.0e307 - v; };
}

# a body with a call: it has an entry without captured variables
code<int(int)> sub make_calling() {
    return int sub (int v) { return helper_step(v) + 1; };
}

# a body with a call and a captured variable: no entry (the generic path reads the captured variable at its use)
code<int(int)> sub make_calling_captured(int k) {
    return int sub (int v) { return helper_step(v) + k; };
}

code<int(int)> sub make_divider(int k) {
    return int sub (int v) { return k / v; };
}

# a body that loops while it reads a captured variable: no entry, as the variable is read at each use (a write
# that the loop waits for must be seen)
code<int(int)> sub make_poller(bool stop) {
    return int sub (int limit) {
        int n = 0;
        while (!stop && n < limit) {
            ++n;
        }
        return n;
    };
}

# the same loop without a captured variable
code<int(int)> sub make_counter() {
    return int sub (int limit) {
        int n = 0;
        while (n < limit) {
            ++n;
        }
        return n;
    };
}

# a closure with a NaN-boxed parameter that a call gives a temporary for (an object argument takes the generic call
# path, as in execClosureDirect_t(): closureDirectArgsNeedNoBinding())
code sub make_boxed_param() {
    return int sub (*object o, int n) { return n + 1; };
}

# a closure with a string parameter that a call gives a temporary for: the call takes the entry, and the temporary is
# released in the frame of the call
code sub make_string_param() {
    return int sub (string s, int n) { return n + 2; };
}

# logs the destruction of its objects
class Tracker {
    private {
        Queue log;
        string name;
    }

    constructor(Queue log, string name) {
        self.log = log;
        self.name = name;
    }

    destructor() {
        log.push("destroyed " + name);
    }
}

code<int(int)> sub make_twice(int k) {
    return int sub (int v) { return v + k - k; };
}

code sub make_optional() {
    return *int sub (int v) { return v > 5 ? v : NOTHING; };
}

# a closure whose captured variable another closure writes
hash<auto> sub make_pair() {
    int k = 1;
    return {
        "get": int sub (int v) { return v * 3 + k; },
        "set": sub (int n) { k = n; },
        "unset": sub () { delete k; },
    };
}

# the code that created the closure writes its captured variable between calls
int sub creator_writes(int n) {
    int k = 5;
    code<int(int)> f = int sub (int v) { return v * k; };
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += call_typed(f, i);
        k = i;
    }
    return sum;
}

# the captured variable is emptied with delete between calls: the generic path reads it as the closure's code does
string sub deleted_capture() {
    int k = 3;
    code<int(int)> f = int sub (int v) { return v + k; };
    list<string> l = ();
    push l, sprintf("%d", call_typed(f, 1));
    delete k;
    try {
        push l, sprintf("%y", call_typed(f, 1));
    } catch (hash<ExceptionInfo> ex) {
        push l, ex.err;
    }
    k = 10;
    push l, sprintf("%d", call_typed(f, 1));
    return l.join(" ");
}

code<code<int(int)>(int)> sub make_nested() {
    return code<int(int)> sub (int k) { return int sub (int v) { return (v + k) & 65535; }; };
}

class Holder {
    private {
        int base = 4;
    }

    code<int(int)> getMember() {
        return int sub (int v) { return v + base; };
    }

    code<int(int)> getPlain() {
        return int sub (int v) { return v + 1; };
    }

    static code<int(int)> getStatic() {
        return int sub (int v) { return v + 2; };
    }
}

int sub deep_closure(code<int(int)> f, int x) {
    return call_int(f, x) + 1;
}

string sub stack_of(hash<ExceptionInfo> ex) {
    list<string> l = ();
    foreach hash<auto> frame in (ex.callstack) {
        if (StackFunctions{frame.function}) {
            push l, sprintf("%s:%d", frame.function, frame.line);
        }
    }
    return l.join(" <- ");
}

string sub err(hash<ExceptionInfo> ex) {
    return sprintf("%s: %s (arg %y)", ex.err, ex.desc, ex.arg);
}

int native_calls_before = 0;

sub run_case(string name, code c) {
    if (Option::HAVE_LIBRARY_DEBUGGING && report) {
        native_calls_before = call_function("dbg_function_reference_native_calls");
    }
    string result;
    try {
        result = c();
    } catch (hash<ExceptionInfo> ex) {
        result = "unexpected " + err(ex);
    }
    if (Option::HAVE_LIBRARY_DEBUGGING && report) {
        int native = call_function("dbg_function_reference_native_calls") - native_calls_before;
        printf("%s: %s\n", name, native ? "native" : "generic");
    } else {
        printf("%s: %s\n", name, result);
    }
}

# native int, float and bool arguments and results, without and with captured variables
run_case("plain", string sub () { return sprintf("%d", loop_int(make_plain(), N, 7)); });
run_case("captured int", string sub () { return sprintf("%d", loop_int(make_captured(19), N, 7)); });
run_case("captured float", string sub () { return sprintf("%.3f", loop_float(make_fcaptured(1000.5), N, 7.0)); });
run_case("captured bool", string sub () {
    return sprintf("%d %d", loop_bool(make_bcaptured(True), N), loop_bool(make_bcaptured(False), N));
});
run_case("captured values of each kind, two arguments", string sub () {
    code f = make_multi(3, 2.75, True);
    code g = make_multi(3, 2.75, False);
    int sum = 0;
    for (int i = 0; i < N; ++i) {
        sum += call2(f, i, 5) + call2(g, i, 5);
    }
    return sprintf("%d", sum);
});
run_case("captured values in another order", string sub () {
    return sprintf("%d %d", loop_int(make_order(1, 2, 3), N, 7), loop_int(make_mixed_order(2.5, True), N, 7));
});
run_case("no arguments", string sub () { return sprintf("%y", call0(make_zero(21))); });
run_case("as auto", string sub () { return sprintf("%y %y", call1(make_plain(), 7), call_int(make_captured(3), 7)); });
run_case("wide int", string sub () { return sprintf("%d", loop_int(make_wide(), N, 7)); });
run_case("tagged float", string sub () { return sprintf("%y", call1(make_tagged(), 1.0)); });
run_case("distinct environments", string sub () {
    list<code<int(int)>> l = map make_captured($1), (1, 2, 3, 4);
    int sum = 0;
    foreach code<int(int)> f in (l) {
        sum = sum * 7 + call_typed(f, 11);
    }
    return sprintf("%d", sum);
});
run_case("body with a call", string sub () { return sprintf("%d", loop_int(make_calling(), N, 7)); });
run_case("body with a call and a captured variable", string sub () {
    return sprintf("%d", loop_int(make_calling_captured(9), N, 7));
});
run_case("loop reading a captured variable", string sub () {
    return sprintf("%d %d %d", loop_int(make_poller(False), 5, 3), loop_int(make_poller(True), 5, 3),
        loop_int(make_counter(), 5, 3));
});
run_case("temporary arguments given to the call", string sub () {
    code f = make_boxed_param();
    Queue log();
    int sum = 0;
    for (int i = 0; i < 3; ++i) {
        sum += f(new Tracker(log, "t" + i), i);
        log.push("returned " + i);
    }
    sum += call2(f, NOTHING, 10);
    list<string> l = ();
    while (log.size()) {
        push l, log.get();
    }
    return sprintf("%d %s", sum, l.join(", "));
});
run_case("temporary string arguments given to the call", string sub () {
    code f = make_string_param();
    int sum = 0;
    for (int i = 0; i < N; ++i) {
        sum += f("t" + i, i);
    }
    return sprintf("%d", sum);
});
run_case("captured variable read twice", string sub () { return sprintf("%d", loop_int(make_twice(13), N, 7)); });
# captured variables written between calls
run_case("captured variable written by another closure", string sub () {
    hash<auto> p = make_pair();
    code<int(int)> get = p.get;
    code setter = p.set;
    int sum = 0;
    for (int i = 0; i < N; ++i) {
        sum += call_typed(get, i);
        setter(i * 3);
    }
    return sprintf("%d", sum);
});
run_case("captured variable written by its creator", string sub () { return sprintf("%d", creator_writes(N)); });
run_case("captured variable deleted", \deleted_capture());
run_case("captured variable deleted by another closure", string sub () {
    hash<auto> p = make_pair();
    code<int(int)> get = p.get;
    code setter = p.set;
    code remove_value = p.unset;
    list<string> l = ();
    push l, sprintf("%d", call_typed(get, 2));
    remove_value();
    try {
        push l, sprintf("%y", call_typed(get, 2));
    } catch (hash<ExceptionInfo> ex) {
        push l, ex.err;
    }
    setter(5);
    push l, sprintf("%d", call_typed(get, 2));
    return l.join(" ");
});
run_case("nested closures", string sub () {
    code<code<int(int)>(int)> outer = make_nested();
    code<int(int)> inner = outer(5);
    return sprintf("%d", loop_int(inner, N, 7));
});
run_case("closure created in a method", string sub () {
    Holder h();
    return sprintf("%d %d", loop_int(h.getMember(), N, 7), loop_int(h.getPlain(), N, 7));
});
run_case("closure created in a static method", string sub () {
    return sprintf("%d", loop_int(Holder::getStatic(), N, 7));
});
run_case("closure created in another thread", string sub () {
    Queue q();
    background sub () { q.push(make_captured(23)); }();
    code<int(int)> f = q.get();
    return sprintf("%d", loop_int(f, N, 7));
});
run_case("closure called in another thread", string sub () {
    code<int(int)> f = make_captured(29);
    Queue q();
    background sub () { q.push(loop_int(f, N, 7)); }();
    return sprintf("%d", q.get());
});
# exceptions and call stacks
run_case("native exception", string sub () {
    try {
        call_int(make_divider(10), 0);
        return "no exception";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " at " + stack_of(ex);
    }
});
run_case("nested native exception", string sub () {
    try {
        deep_closure(make_divider(10), 0);
        return "no exception";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + " at " + stack_of(ex);
    }
});
run_case("native exceptions in a try block", string sub () {
    return sprintf("%d", catch_div(make_divider(1000), N));
});
run_case("native exception in a loop", string sub () {
    int caught = 0;
    for (int i = 0; i < N; ++i) {
        try {
            loop_int(make_divider(i), 1, i % 3);
        } catch (hash<ExceptionInfo> ex) {
            if (ex.err == "DIVISION-BY-ZERO" && stack_of(ex) =~ /^<anonymous closure>:[0-9]+ <- loop_int:[0-9]+ /) {
                ++caught;
            }
        }
    }
    return sprintf("%d", caught);
});
run_case("optional result", string sub () {
    return sprintf("%y %y", call_int(make_optional(), 9), call_int(make_optional(), 3));
});
# arguments that the entries do not take
run_case("argument of another type", string sub () {
    try {
        return sprintf("%y", call1(make_plain(), "7"));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
});
run_case("float argument for an int parameter", string sub () {
    try {
        return sprintf("%y", call1(make_plain(), 7.5));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
});
run_case("too few arguments", string sub () {
    try {
        return sprintf("%y", call0(make_plain()));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
});
run_case("too many arguments", string sub () {
    try {
        return sprintf("%y", call2(make_plain(), 1, 2));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
});
run_case("named argument", string sub () {
    try {
        return sprintf("%y", call_named(make_captured(5)));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
});
