#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Direct calls of user functions whose arguments have no type known to parsing (the implicit argument of map, select
# and foldl over an untyped list or an iterator, an auto local), which the IR interpreter makes with the function's
# only variant when the arguments have the types of its parameters (qore#9525): the results, exceptions and call
# stacks of every case must be those of the AST interpreter.
#
# Prints a line for each case.  With the argument "report" (debug builds), it prints instead, for the cases that count
# them, how many calls the interpreter made with the function's only variant (dbg_ir_runtime_typed_calls()) and how
# many calls bound their arguments to the parameter slots of the callee (dbg_ir_direct_param_calls()), which only a
# call whose callee runs inline does.

%modern
%no-child-restrictions

const N = 10;

enum Color { Red = 1, Green = 2 }

#! a native leaf
int sub g(int x) { return x + 1; }
#! runs inline (not a leaf)
int sub h(int x) { int y = x * 2; return y + 1; }
int sub g2(int a, string b) { return a + b.size(); }
float sub fg(float f) { return f * 2.0; }
string sub sg(string s) { return s + "!"; }
bool sub bg(bool b) { return !b; }
number sub ng(number n) { return n + 1n; }
date sub dg(date d) { return d + 1D; }
binary sub binf(binary b) { return b + <01>; }
int sub thrower(int x) {
    if (x == 3) {
        throw "MAP-CALL-ERROR", sprintf("x=%d", x);
    }
    return x;
}
int sub incr(reference<int> r, int x) { return r += x; }
T sub tg<T>(T x) { return x; }
softint sub sig(softint x) { return x + 1; }
*int sub og(*int x) { return x ? x + 1 : -1; }
int sub defg(int x, int y = 10) { return x + y; }
synchronized int sub syncg(int x) { return x + 1; }
int sub argvg(int x) { return x + argv.size(); }
#! the parameter takes the base value of an enum value
string sub etype(int x) { return sprintf("%s %y", x.fullType(), x); }

class C {
    static int sg(int x) { return x + 1; }
    int mg(int x) { return x + 1; }
}

#! the description of an exception: its name, its description and the functions of its call stack in this file
string sub describe(hash<ExceptionInfo> ex) {
    list<string> fns = map $1.function, ex.callstack, $1.file =~ /MapDirectCall/;
    return sprintf("%s: %s (at %s line %d) %y", ex.err, ex.desc, ex.file =~ /MapDirectCall/ ? "fixture" : "other",
        ex.line, fns);
}

#! runs \a c and returns its value or the description of its exception
string sub run(code c) {
    try {
        return sprintf("%y", c());
    } catch (hash<ExceptionInfo> ex) {
        return describe(ex);
    }
}

list sub ulist() { list l = (1, 2, 3, 4); return l; }

auto sub map_untyped(list l) { return map g($1), l; }
auto sub map_typed(list<int> l) { return map g($1), l; }
auto sub map_nonleaf(list l) { return map h($1), l; }
# the bounds are in a list, so that the call of the function itself binds no parameter directly
auto sub map_xrange(list bounds) { return map g($1), xrange(bounds[0], bounds[1]); }
auto sub map_iterator(list l) { return map g($1), l.iterator(); }
auto sub map_select(list l) { return map g($1), l, $1 > 2; }
auto sub foldl_untyped(list l) { return foldl $1 + g($2), l; }
auto sub hash_map(list l) { return map {$1.toString(): g($1)}, l; }
auto sub select_untyped(list l) { return select l, g($1) > 3; }
auto sub nested(list l) { return map (map g($1) + $1, l), l; }
auto sub loop_auto(list l) { int s = 0; foreach auto i in (l) { s += g(i); } return s; }
auto sub two_args(list l) { return map g2($1, "ab"), l; }
auto sub floats(list l) { return map fg($1), l; }
auto sub strings(list l) { return map sg($1), l; }
auto sub bools(list l) { return map bg($1), l; }
auto sub numbers(list l) { return map ng($1), l; }
auto sub dates(list l) { return map dg($1).format("YYYY-MM-DD"), l; }
auto sub binaries(list l) { return map binf($1), l; }
auto sub throws(list l) { return map thrower($1), l; }
auto sub throws_caught(list l) {
    try {
        return map thrower($1), l;
    } catch (hash<ExceptionInfo> ex) {
        return "caught " + describe(ex);
    }
}
auto sub by_ref(list l) { int total = 0; list r = map incr(\total, $1), l; return (r, total); }
auto sub lvalue_arg(list l) { auto x; list r = map g(x = $1), l; return (r, x); }
auto sub post_inc(list l) { auto x = l[0]; list r = map g(x++), l; return (r, x); }
auto sub closure(list l) {
    auto base = 100;
    code c = auto sub (auto v) { return g(v) + base; };
    return map c($1), l;
}
auto sub closure_capture(list l) {
    auto captured = l[0];
    return map (auto sub () { return g(captured) + $1; })(), l;
}
auto sub generic(list l) { return map tg($1), l; }
auto sub soft(list l) { return map sig($1), l; }
auto sub or_nothing(list l) { return map og($1), l; }
auto sub default_arg(list l) { return map defg($1), l; }
auto sub synchronized_call(list l) { return map syncg($1), l; }
#! callees that change their parameters in place: the caller's values (list elements, auto locals) must not change
string sub smod(string s) { s += "!"; splice s, 0, 1, "<"; return s; }
binary sub bmod(binary b) { b += <ff>; return b; }
number sub nmod(number n) { n += 1n; return n; }
int sub imod(int x) { x += 5; return x; }
auto sub in_place(list s, list b, list n, list i) {
    return ((map smod($1), s), (map bmod($1), b), (map nmod($1), n), (map imod($1), i), s, b, n, i);
}
auto sub in_place_auto() {
    auto s = "ab"; auto b = <01>; auto n = 2n; auto i = 7;
    list r = (smod(s), bmod(b), nmod(n), imod(i));
    return (r, s, b, n, i);
}
auto sub argv_call(list l) { return map argvg($1), l; }
auto sub enum_call(list l) { return map etype($1), l; }
auto sub static_method(list l) { return map C::sg($1), l; }
auto sub method(list l) { C c(); return map c.mg($1), l; }
auto sub in_background(list l) { Counter cnt(1); auto r; background sub () { r = map g($1), l; cnt.dec(); }(); cnt.waitForZero(); return r; }

#! a call of an overloaded function of a child Program, whose variants are both parsed before the code is committed:
#! the call is matched at run time
string sub overloaded() {
    Program p(PO_NEW_STYLE);
    p.parsePending("int sub lg(int x) { return x + 1; } list sub lmap(list l) { return map lg($1), l; }", "ov-1");
    p.parsePending("string sub lg(string x) { return x + \"?\"; }", "ov-2");
    p.parseCommit();
    return run(auto sub () { return p.callFunction("lmap", (1, "a", 2)); });
}

string sub run_cases() {
    string out;
    list ul = ulist();
    list mixed = (1, "2", 3.0, NOTHING, Color::Green);
    list empty = ();
    out += "untyped: " + run(auto sub () { return map_untyped(ul); }) + "\n";
    out += "typed: " + run(auto sub () { return map_typed(cast<list<int>>(ul)); }) + "\n";
    out += "non-leaf: " + run(auto sub () { return map_nonleaf(ul); }) + "\n";
    out += "xrange: " + run(auto sub () { return map_xrange((1, 5)); }) + "\n";
    out += "iterator: " + run(auto sub () { return map_iterator(ul); }) + "\n";
    out += "map select: " + run(auto sub () { return map_select(ul); }) + "\n";
    out += "foldl: " + run(auto sub () { return foldl_untyped(ul); }) + "\n";
    out += "hash map: " + run(auto sub () { return hash_map(ul); }) + "\n";
    out += "select: " + run(auto sub () { return select_untyped(ul); }) + "\n";
    out += "nested: " + run(auto sub () { return nested(ul); }) + "\n";
    out += "foreach auto: " + run(auto sub () { return loop_auto(ul); }) + "\n";
    out += "empty: " + run(auto sub () { return map_untyped(empty); }) + "\n";
    out += "empty xrange: " + run(auto sub () { return map_xrange((1, 1)); }) + "\n";
    out += "two arguments: " + run(auto sub () { return two_args(ul); }) + "\n";
    out += "floats: " + run(auto sub () { return floats((1.5, 2.25)); }) + "\n";
    out += "int to float: " + run(auto sub () { return floats((1, 2)); }) + "\n";
    out += "strings: " + run(auto sub () { return strings(("a", "b")); }) + "\n";
    out += "bools: " + run(auto sub () { return bools((True, False)); }) + "\n";
    out += "numbers: " + run(auto sub () { return numbers((1.5n, 2n)); }) + "\n";
    out += "dates: " + run(auto sub () { return dates((2026-01-01, 2026-12-31)); }) + "\n";
    out += "binaries: " + run(auto sub () { return binaries((<00>, <ff>)); }) + "\n";
    foreach auto v in (mixed) {
        out += sprintf("mixed %y: ", v) + run(auto sub () { return map_untyped((v,)); }) + "\n";
    }
    out += "mixed list: " + run(auto sub () { return map_untyped(mixed); }) + "\n";
    out += "throws: " + run(auto sub () { return throws(ul); }) + "\n";
    out += "throws caught: " + run(auto sub () { return throws_caught(ul); }) + "\n";
    out += "by reference: " + run(auto sub () { return by_ref(ul); }) + "\n";
    out += "lvalue argument: " + run(auto sub () { return lvalue_arg(ul); }) + "\n";
    out += "post-increment argument: " + run(auto sub () { return post_inc(ul); }) + "\n";
    out += "closure: " + run(auto sub () { return closure(ul); }) + "\n";
    out += "closure capture: " + run(auto sub () { return closure_capture(ul); }) + "\n";
    out += "generic: " + run(auto sub () { return generic(ul); }) + "\n";
    out += "softint: " + run(auto sub () { return soft(("1", 2)); }) + "\n";
    out += "or nothing: " + run(auto sub () { return or_nothing((1, NOTHING)); }) + "\n";
    out += "default argument: " + run(auto sub () { return default_arg(ul); }) + "\n";
    out += "synchronized: " + run(auto sub () { return synchronized_call(ul); }) + "\n";
    out += "in place: " + run(auto sub () { return in_place(("ab", "cd"), (<00>,), (1.5n,), ul); }) + "\n";
    out += "in place auto: " + run(auto sub () { return in_place_auto(); }) + "\n";
    out += "implicit arguments: " + run(auto sub () { return argv_call(ul); }) + "\n";
    out += "enum: " + run(auto sub () { return enum_call((Color::Red, 2, Color::Green)); }) + "\n";
    out += "static method: " + run(auto sub () { return static_method(ul); }) + "\n";
    out += "method: " + run(auto sub () { return method(ul); }) + "\n";
    out += "background: " + run(auto sub () { return in_background(ul); }) + "\n";
    out += "overloaded: " + overloaded() + "\n";
    return out;
}

#! a count of a debug build of the library, or -1 if the library has no such count
int sub count(string name) {
    return exists_function(name) ? call_function(name) : -1;
}

#! the counts of a debug build of the library: the calls made with the function's only variant, the calls evaluated
#! as native leaves and the calls that bound their arguments to the parameter slots of the callee
list<int> sub counts() {
    return (count("dbg_ir_runtime_typed_calls"), count("dbg_ir_native_leaf_calls"), count("dbg_ir_direct_param_calls"));
}

#! returns the counts of a run of \a c less those of an empty run, after a warm-up run
string sub measure(string name, code c) {
    list<auto> d = ();
    # a first run of each call site, so that both runs below find the call sites in the same state
    c(True);
    foreach bool really in ((True, False)) {
        list<int> before = counts();
        c(really);
        list<int> after = counts();
        push d, (map after[$1] - before[$1], xrange(after.size()));
    }
    # a count that the library does not have is reported as -1
    list<int> now = counts();
    list<int> r = map now[$1] < 0 ? -1 : d[0][$1] - d[1][$1], xrange(3);
    return sprintf("%s: typed %d leaf %d direct %d\n", name, r[0], r[1], r[2]);
}

string sub run_report() {
    list ul = ();
    for (int i = 1; i <= N; ++i) {
        push ul, i;
    }
    list mixed = map $1 % 2 ? $1 : $1.toString(), ul;
    Program p(PO_NEW_STYLE);
    p.parsePending("int sub lg(int x) { return x + 1; } list sub lmap(list l) { return map lg($1), l; }", "ov-1");
    p.parsePending("string sub lg(string x) { return x + \"?\"; }", "ov-2");
    p.parseCommit();
    return measure("untyped", sub (bool r) { if (r) { map_untyped(ul); } })
        + measure("typed", sub (bool r) { if (r) { map_typed(cast<list<int>>(ul)); } })
        + measure("non-leaf", sub (bool r) { if (r) { map_nonleaf(ul); } })
        + measure("xrange", sub (bool r) { if (r) { map_xrange((1, N + 1)); } })
        + measure("iterator", sub (bool r) { if (r) { map_iterator(ul); } })
        + measure("map select", sub (bool r) { if (r) { map_select(ul); } })
        + measure("foldl", sub (bool r) { if (r) { foldl_untyped(ul); } })
        + measure("hash map", sub (bool r) { if (r) { hash_map(ul); } })
        + measure("select", sub (bool r) { if (r) { select_untyped(ul); } })
        + measure("nested", sub (bool r) { if (r) { nested(ul); } })
        + measure("foreach auto", sub (bool r) { if (r) { loop_auto(ul); } })
        + measure("two arguments", sub (bool r) { if (r) { two_args(ul); } })
        + measure("empty", sub (bool r) { if (r) { map_untyped(()); } })
        + measure("mixed", sub (bool r) { if (r) { try { map_untyped(mixed); } catch () {} } })
        + measure("throws", sub (bool r) { if (r) { try { throws(ul); } catch () {} } })
        + measure("generic", sub (bool r) { if (r) { generic(ul); } })
        + measure("softint", sub (bool r) { if (r) { soft(ul); } })
        + measure("default argument", sub (bool r) { if (r) { default_arg(ul); } })
        + measure("synchronized", sub (bool r) { if (r) { synchronized_call(ul); } })
        + measure("in place", sub (bool r) { if (r) { in_place(("ab", "cd"), (<00>,), (1.5n,), ul); } })
        + measure("in place auto", sub (bool r) { if (r) { in_place_auto(); } })
        + measure("implicit arguments", sub (bool r) { if (r) { argv_call(ul); } })
        + measure("enum", sub (bool r) { if (r) { enum_call((Color::Red, 2, Color::Green)); } })
        + measure("by reference", sub (bool r) { if (r) { by_ref(ul); } })
        + measure("overloaded", sub (bool r) { if (r) { p.callFunction("lmap", ul); } });
}

bool report = ARGV[0] == "report";
if (report) {
    # the report reads the counts of a debug build of the library
    if (Option::HAVE_LIBRARY_DEBUGGING) {
        print(run_report());
    }
} else {
    print(run_cases());
}
