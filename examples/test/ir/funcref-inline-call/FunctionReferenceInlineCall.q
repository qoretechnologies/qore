#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Calls through references to user functions that the IR interpreter runs as direct calls of the functions
# (qore#9524): the results, exceptions, call stacks, recursion and stack overflow of every case must be those of the
# AST interpreter.
#
# Prints a line for each case.  With the argument "report" (debug builds), it prints instead, for the cases that count
# them, how many calls took the runtime's fast call of a function reference (dbg_function_reference_fast_calls()) and
# how many calls bound their arguments to the parameter slots of the callee (dbg_ir_direct_param_calls()), which only
# a call that the interpreter runs as a direct call does, how many descriptors of such calls the interpreter filled
# (dbg_ir_funcref_descriptor_fills()), and how many of them derived the state of the call from the callee's IR, as they
# found no template of it to copy (dbg_ir_funcref_descriptor_derivations()).

%modern
%no-child-restrictions

const N = 10;

bool report = ARGV[0] == "report";

int sub add1(int a) {
    return a + 1;
}

float sub halve(float x) {
    return x / 2.0;
}

int sub slen(string s) {
    return s.size();
}

list<auto> sub untyped(auto a) {
    return (a, a);
}

# not a leaf: a local variable and a method call
int sub plain(int a, string s) {
    int b = a + s.size();
    return b;
}

int sub defarg(int a, int b = 2) {
    return a + b;
}

int sub thrower(int a) {
    throw "FUNCREF-INLINE-ERROR", sprintf("a=%d", a), a;
}

int sub nested_thrower(int a) {
    code f = \thrower();
    return f(a + 1);
}

string sub frames(list<auto> stack) {
    return (map sprintf("%s:%d:%s", $1.function, $1.line, $1.type), stack).join(" ");
}

string sub stack_here(int a) {
    return sprintf("%d %s", a, frames(get_thread_call_stack()));
}

int sub fact(int n) {
    code f = \fact();
    return n <= 1 ? 1 : n * f(n - 1);
}

int sub deep(int n) {
    code f = \deep();
    return f(n + 1);
}

string sub r1() {
    return "r1";
}

string sub r2() {
    return "r2";
}

string sub r3() {
    return "r3";
}

string sub r4() {
    return "r4";
}

string sub r5() {
    return "r5";
}

string sub q1() {
    return "q1";
}

string sub q2() {
    return "q2";
}

string sub q3() {
    return "q3";
}

# the references that four_refs() calls through
code Q1 = \q1();
code Q2 = \q2();
code Q3 = \q3();

# the callee calls through references to as many functions, with itself, as the interpreter keeps descriptors for,
# so all of the calls run inline once the descriptors are filled
int sub four_refs(int k) {
    string s = Q1() + Q2() + Q3();
    return s.size() + k;
}

int sub loop_four_refs(int n) {
    code f = \four_refs();
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += f(i);
    }
    return sum;
}

# the references that many_refs() calls through
code R1 = \r1();
code R2 = \r2();
code R3 = \r3();
code R4 = \r4();
code R5 = \r5();

# the callee calls through references to more functions than the interpreter keeps descriptors for while it runs, then
# returns a value of its own return type; its parameters are bound in its slots when it runs inline, which the report
# counts (dbg_ir_direct_param_calls()); of the calls that it makes in turn through references to more functions than
# there are descriptors, those that find every descriptor marked or in use are made without one
int sub many_refs(int k, string t) {
    string s = R1() + R2() + R3() + R4() + R5() + t;
    return s.size() + k;
}

int sub apply(code f, int v) {
    return f(v);
}

int sub loop_ref(code f, int n) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += f(i, "xy");
    }
    return sum;
}

int sub loop_direct(int n) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += plain(i, "xy");
    }
    return sum;
}

string sub err(hash<ExceptionInfo> ex) {
    return sprintf("%s: %s", ex.err, ex.desc);
}

const OtherCode = "
int sub other(int a, string s) {
    int b = a * 3 + s.size();
    return b;
}
int sub other_thrower(int a) {
    throw \"OTHER-ERROR\", sprintf(\"a=%d\", a);
}
";

# a call through a reference that another thread makes, and one that the expression of the background operator makes
sub push_twice(Queue q, int v) {
    q.push(v * 2);
}

int sub thread_loop_ref(code f, int n) {
    Queue q();
    background q.push(loop_ref(f, n));
    return q.get();
}

int sub background_ref(code f, int v) {
    Queue q();
    background f(q, v);
    return q.get();
}

int sub loop_many_refs(int n) {
    code f = \many_refs();
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        sum += f(i, "x");
    }
    return sum;
}

# a reference that sandboxed code made to a function of this Program: its creator context is not this one, so its
# calls take the generic call path, which applies the sandbox's policy to them (the file cannot be read)
string denied_path = sprintf("%s%sqore-funcref-inline-%d-%d", ENV.TMPDIR ?? "/tmp", DirSep, getpid(),
    now_us().getEpochSeconds() * 1000000 + now_us().microseconds());
{
    File file();
    file.open2(denied_path, O_CREAT | O_WRONLY | O_TRUNC);
    file.write("secret\n");
}
on_exit unlink(denied_path);

string sub read_probe(string path) {
    try {
        ReadOnlyFile f(path);
        return "read:" + trim(f.read(-1));
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

int sub loop_probe(code f, int n) {
    int reads = 0;
    for (int i = 0; i < n; ++i) {
        if (f(denied_path) =~ /^read:/) {
            ++reads;
        }
    }
    return reads;
}

SandboxManager manager();
manager.addFilesystemDeniedPath(denied_path);
Program sandboxed(PO_NEW_STYLE);
sandboxed.setSandboxManager(manager);
sandboxed.importFunction("read_probe");
sandboxed.parse("%modern
code sub mk_ref() { return \\read_probe(); }
", "sandboxed");

Program other_pgm(get_parse_options());
other_pgm.parse(OtherCode, "other");

string sub run_cases() {
    list<string> out;
    code f;

    f = \add1();
    push out, sprintf("int: %y %y", f(41), add1(41));
    f = \halve();
    push out, sprintf("float: %y %y", f(2.5), halve(2.5));
    f = \slen();
    push out, sprintf("string: %y %y", f("abc"), slen("abc"));
    string s = "ab";
    # a temporary argument that the call gives to the callee: the runtime's fast call makes it, not the interpreter
    push out, sprintf("string, temporary given to the call (not inline): %y %y", f(s + "cd"), slen(s + "cd"));
    f = \untyped();
    push out, sprintf("untyped: %y %y", f({"a": 1}), untyped({"a": 1}));
    push out, sprintf("untyped list: %y", f((1, "two")));
    f = \plain();
    push out, sprintf("non-leaf: %y %y", f(3, "xyz"), plain(3, "xyz"));
    code<int(int)> typed = \add1();
    push out, sprintf("code<int(int)>: %y", typed(1));
    push out, sprintf("code parameter: %y", apply(\add1(), 9));
    push out, sprintf("map: %y", (map f($1, "a"), (1, 2, 3)));
    f = \defarg();
    push out, sprintf("default: %y %y", f(1), f(1, 5));
    # declined by the runtime's fast call: the generic call path
    f = \abs();
    push out, sprintf("builtin: %y %y", f(-3), abs(-3));

    f = \add1();
    try {
        push out, sprintf("excess: %y", f(1, 2));
    } catch (hash<ExceptionInfo> ex) {
        push out, sprintf("excess: %s", err(ex));
    }
    try {
        push out, sprintf("missing: %y", f());
    } catch (hash<ExceptionInfo> ex) {
        push out, sprintf("missing: %s", err(ex));
    }
    auto bad = "x";
    string ref_err;
    try {
        f(bad);
    } catch (hash<ExceptionInfo> ex) {
        ref_err = err(ex);
    }
    string direct_err;
    try {
        add1(bad);
    } catch (hash<ExceptionInfo> ex) {
        direct_err = err(ex);
    }
    push out, sprintf("wrong type: %s; direct: %s", ref_err, direct_err);

    f = \thrower();
    try {
        f(7);
    } catch (hash<ExceptionInfo> ex) {
        push out, sprintf("exception: %s arg %y; stack %s", err(ex), ex.arg, frames(ex.callstack));
    }
    f = \nested_thrower();
    try {
        f(7);
    } catch (hash<ExceptionInfo> ex) {
        push out, sprintf("nested exception: %s; stack %s", err(ex), frames(ex.callstack));
    }
    f = \stack_here();
    push out, sprintf("call stack: %s", f(5));

    f = \fact();
    push out, sprintf("recursion: %y", f(10));
    f = \deep();
    try {
        f(0);
        push out, "stack overflow: none";
    } catch (hash<ExceptionInfo> ex) {
        push out, sprintf("stack overflow: %s", ex.err);
    }

    f = \four_refs();
    push out, sprintf("four references: %y %y", f(1), loop_four_refs(3));

    f = \many_refs();
    push out, sprintf("many references: %y", f(0, ""));
    push out, sprintf("many references again: %y", f(1, "x"));

    f = other_pgm.getCallReference("other");
    push out, sprintf("other Program: %y", f(5, "ab"));
    f = other_pgm.getCallReference("other_thrower");
    try {
        f(3);
    } catch (hash<ExceptionInfo> ex) {
        push out, sprintf("other Program exception: %s; stack %s", err(ex), frames(ex.callstack));
    }
    push out, sprintf("other thread: %y %y", thread_loop_ref(\plain(), N), loop_direct(N));
    push out, sprintf("background: %y", background_ref(\push_twice(), 7));
    push out, sprintf("sandboxed creator: %y; direct: %y", sandboxed.callFunction("mk_ref")(denied_path),
        read_probe(denied_path));
    push out, sprintf("six references in turn: %y", loop_cycle(Cycle6, 3));
    push out, sprintf("eight references in turn: %y", loop_cycle(Cycle8, 3));
    push out, sprintf("class context: %y", loop_class_context(3));
    return out.join("\n") + "\n";
}

# functions called in turn through references, more of them than the interpreter keeps the descriptors of their calls
# for, so that the calls fill the descriptors again and again: a descriptor filled for a function after its first call
# copies the state of the call from the template of the function's IR instead of deriving it again (qore#9524); the
# c* functions run as native leaves, the d* functions with their IR inline
int sub c1(int a) { return a + 1; }
int sub c2(int a) { return a + 2; }
int sub c3(int a) { return a + 3; }
int sub c4(int a) { return a + 4; }
int sub c5(int a) { return a + 5; }
int sub c6(int a) { return a + 6; }

int sub d1(int a) { string s = "d1"; s += "x"; return s.size() + a; }
int sub d2(int a) { string s = "d2"; s += "xx"; return s.size() + a; }
int sub d3(int a) { string s = "d3"; s += "xxx"; return s.size() + a; }
int sub d4(int a) { string s = "d4"; s += "xxxx"; return s.size() + a; }
int sub d5(int a) { string s = "d5"; s += "xxxxx"; return s.size() + a; }
int sub d6(int a) { string s = "d6"; s += "xxxxxx"; return s.size() + a; }
int sub d7(int a) { string s = "d7"; s += "xxxxxxx"; return s.size() + a; }
int sub d8(int a) { string s = "d8"; s += "xxxxxxxx"; return s.size() + a; }

const Cycle6 = (\c1(), \c2(), \c3(), \c4(), \c5(), \c6());
const Cycle8 = (\d1(), \d2(), \d3(), \d4(), \d5(), \d6(), \d7(), \d8());

int sub loop_cycle(list<code> refs, int n) {
    int sum = 0;
    for (int i = 0; i < n; ++i) {
        foreach code f in (refs) {
            sum += f(i);
        }
    }
    return sum;
}

# a plain function that a method calls through a reference: it runs without the method's class context, so it cannot
# call the class's private static method (METHOD-IS-PRIVATE); the descriptor of the first call derives the state of the
# call, which says that the call switches the context, and a descriptor filled again after the calls through the
# references of Cycle6 evict it copies it from the template of the function's IR (qore#9524)
auto sub call_private_static() {
    return call_static_method("ClassContext", "priv");
}

class ClassContext {
    private static int priv() {
        return 42;
    }

    auto callRef(code f) {
        auto v = f();
        return v;
    }
}

code CallPrivateStatic = \call_private_static();

#! returns the result of \a n calls of call_private_static() through a reference from a method of ClassContext, each
#! followed by calls through references to more functions than the interpreter keeps descriptors for
list<string> sub loop_class_context(int n) {
    ClassContext c();
    list<string> out = ();
    for (int i = 0; i < n; ++i) {
        try {
            push out, sprintf("%y", c.callRef(CallPrivateStatic));
        } catch (hash<ExceptionInfo> ex) {
            push out, ex.err;
        }
        loop_cycle(Cycle6, 1);
    }
    return out;
}

#! the counts of a debug build of the library: the calls through references made by the runtime's fast call, the
#! calls that bound their arguments to the parameter slots of the callee, the descriptors of calls through references
#! that the interpreter filled, and those of them that derived the state of the call
list<int> sub counts() {
    return (call_function("dbg_function_reference_fast_calls"), call_function("dbg_ir_direct_param_calls"),
        call_function("dbg_ir_funcref_descriptor_fills"), call_function("dbg_ir_funcref_descriptor_derivations"));
}

#! returns the counts of \a n iterations of \a loop less those of none, so that the calls that the measurement
#! itself makes are not counted, after a warm-up run
string sub measure(string name, code loop, int n) {
    list<auto> d = ();
    # a first run of each call site, so that both runs below find the call sites in the same state
    loop(1);
    foreach int iterations in ((n, 0)) {
        list<int> before = counts();
        loop(iterations);
        list<int> after = counts();
        push d, (map after[$1] - before[$1], xrange(after.size()));
    }
    return sprintf("%s: fast %d direct %d fills %d derived %d\n", name, d[0][0] - d[1][0], d[0][1] - d[1][1],
        d[0][2] - d[1][2], d[0][3] - d[1][3]);
}

string sub run_report() {
    code f = \plain();
    code g = other_pgm.getCallReference("other");
    code s = sandboxed.callFunction("mk_ref");
    return measure("reference", sub (int n) { loop_ref(f, n); }, N)
        + measure("direct", sub (int n) { loop_direct(n); }, N)
        + measure("other Program", sub (int n) { loop_ref(g, n); }, N)
        + measure("four references", sub (int n) { loop_four_refs(n); }, N)
        + measure("many references", sub (int n) { loop_many_refs(n); }, N)
        + measure("other thread", sub (int n) { thread_loop_ref(f, n); }, N)
        + measure("sandboxed creator", sub (int n) { loop_probe(s, n); }, N)
        + measure("six references in turn", sub (int n) { loop_cycle(Cycle6, n); }, N)
        + measure("eight references in turn", sub (int n) { loop_cycle(Cycle8, n); }, N)
        + measure("class context", sub (int n) { loop_class_context(n); }, N);
}

if (report) {
    # the report reads the counts of a debug build of the library
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        print(run_report());
    }
} else {
    print(run_cases());
}
