#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (c) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# the worker of small-stack-parse.qtest: parses and runs code in a thread with the stack size given (in KB; 0 for the
# default thread stack size) in the execution mode given, and prints the outcome of each case as "<case>: <outcome>",
# where the outcome is "ok: <result>" or "<error>: <description>"; prints "STATUS: done" at the end
# usage: small-stack-parse-worker.q <ast|ir|jit|tiered> <stack size in KB>

%modern

const Modes = {
    "ast": EM_AST,
    "ir": EM_IR,
    "jit": EM_JIT,
    "tiered": EM_TIERED,
};

#! the code of the issue (qore#8032), with the sort() function
const SmallCode = "int sub f(int x) { return x + 1; } list<int> sub g() { return sort((3, 1, 2)); }\n"
    "string sub run() { return sprintf(\"%d %y\", f(1), g()); }\n";

#! code with a class hierarchy, a hashdecl, a closure, a regular expression and formatting
const ClassCode = "hashdecl Pair { int a; int b; }\n"
    "class Base { int value() { return 1; } }\n"
    "class Derived inherits Base { int value() { return Base::value() + 1; } }\n"
    "string sub run() {\n"
    "    Derived d();\n"
    "    hash<Pair> p = <Pair>{\"a\": 1, \"b\": 2};\n"
    "    code c = int sub (int x) { return x * 2; };\n"
    "    *list<*string> m = (\"key=value\" =~ x/(\\w+)=(\\w+)/);\n"
    "    return sprintf(\"%d %d %d %s\", d.value(), p.a + p.b, c(3), m[1]);\n"
    "}\n";

#! the nesting depth of the deeply nested code of each kind: the parser accepts it (up to 1000 nested syntax elements;
#! a call and a block are two each), a small stack does not hold it
const DeepDepth = {
    "add": 900,
    "call": 450,
    "block": 450,
};

#! runaway recursion
const RecursionCode = "int sub r(int n) { return r(n + 1) + 1; }\nstring sub run() { return sprintf(\"%d\", r(0)); }\n";

string mode_name = ARGV[0];
our ExecMode mode = Modes{mode_name};
int kb = ARGV[1].toInt();
string script_dir = get_script_dir();

#! the code that requires a module from source with a class hierarchy, which requires Util
string module_code = sprintf("%%requires %s/SmallStackParseMod.qm\n"
    "string sub run() { SmallStackParseMod::Derived d(); return sprintf(\"%%d %%s %%d\", d.value(), d.size(), "
    "SmallStackParseMod::sum(<SmallStackParseMod::Pair>{\"a\": 1, \"b\": 2})); }\n", script_dir);

#! returns code with a run() function whose body is nested to the given depth
string sub deep_code(string kind, int n) {
    switch (kind) {
        case "add": return "string sub run() { int x = 1; return sprintf(\"%d\", " + strmul("x + ", n) + "x); }\n";
        case "call": return "int sub id(int x) { return x; }\nstring sub run() { return sprintf(\"%d\", "
            + strmul("id(", n) + "1" + strmul(")", n) + "); }\n";
        case "block": return "string sub run() { " + strmul("{ ", n) + "return \"1\";" + strmul(" }", n) + " }\n";
    }
    throw "UNKNOWN-KIND", kind;
}

#! parses the code in a new Program and runs its run() function; returns the outcome
string sub parse_run(string name, string code) {
    try {
        Program p(PO_NEW_STYLE | PO_REQUIRE_TYPES | PO_STRICT_ARGS | PO_STRONG_ENCAPSULATION);
        p.setExecMode(mode);
        p.parse(code, name);
        return "ok: " + p.callFunction("run");
    } catch (hash<ExceptionInfo> ex) {
        # the first line of the description only: the outcomes are printed one per line
        return ex.err + ": " + ex.desc.split("\n")[0];
    }
}

if (kb) {
    try {
        set_default_thread_stack_size(kb * 1024);
    } catch (hash<ExceptionInfo> ex) {
        printf("SET-SIZE: %s: %s\n", ex.err, ex.desc);
        printf("STATUS: done\n");
        exit(0);
    }
}

# the outcomes are printed by the main thread, as a small stack may not hold the formatting of all of them; the
# thread is joined, as a stack only a little larger than the stack guard may not hold the push of its outcomes, nor
# the handling of its exception, which then ends the thread (reported on stderr)
Queue q();
int tid = background sub () {
    hash<auto> h;
    try {
        h.STACK = get_stack_size() / 1024;
        h.SMALL = parse_run("small", SmallCode);
        h.CLASS = parse_run("class", ClassCode);
        h.MODULE = parse_run("module", module_code);
        foreach string kind in (("add", "call", "block")) {
            h{"DEEP-" + kind.upr()} = parse_run(kind, deep_code(kind, DeepDepth{kind}));
        }
        h.RECURSION = parse_run("recursion", RecursionCode);
        # the failures left the thread able to parse and run code
        h.AFTER = parse_run("after", SmallCode);
    } catch (hash<ExceptionInfo> ex) {
        h.ERROR = ex.err + ": " + ex.desc;
    }
    q.push(h);
}();
thread_join(tid);
hash<auto> h = q.size() ? q.get() : {"THREAD": "ended without its outcomes"};
map printf("%s: %s\n", $1.key, $1.value), h.pairIterator();
printf("STATUS: done\n");

