#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# map and select over buffers and other single values in expressions of every kind; map-select-buffer.qtest runs it in
# every execution mode, where the output, the type of each value or the error, must be that of the AST interpreter

%modern
%disable-all-warnings

buffer<int64> sub ti() { return new buffer<int64>((5, 6, 7)); }
*buffer<int64> sub oi() { return new buffer<int64>((5, 6, 7)); }
buffer<float64> sub tf() { return new buffer<float64>((1.5, 2.5)); }
buffer<int64> sub te() { return new buffer<int64>(); }
auto sub au() { return new buffer<int64>((5, 6, 7)); }
auto sub no() { }

# the type of a value, with the number of elements of a buffer or a list
string sub d(auto x) {
    return x.type() + (x.type() == "buffer" || x.typeCode() == NT_LIST ? "[" + x.size() + "]" : "");
}
string sub a_opt(*buffer<int64> x) { return d(x); }
string sub a_dec(buffer<int64> x) { return d(x); }
string sub a_int(int x) { return "INT " + d(x); }
string sub a_list(*list<auto> x) { return d(x); }
*buffer<int64> sub r_opt() { return select oi(), True; }
buffer<int64> sub r_dec() { return map $1, ti(), True; }
*buffer<int64> sub r_pred() { return select oi(), $1.type() == "integer"; }

class C {
    public {
        *buffer<int64> m;
        hash<string, buffer<int64>> h;
    }
}

hash<string, code> f = {
    "arg_opt_select": string sub () { return a_opt((select oi(), True)); },
    "arg_dec_select": string sub () { return a_dec((select ti(), True)); },
    "arg_opt_mapcond": string sub () { return a_opt((map $1, oi(), True)); },
    "arg_opt_chain": string sub () { return a_opt((map $1, (select oi(), True))); },
    "arg_untyped_opt": string sub () { return a_opt((select au(), True)); },
    "arg_untyped_int": string sub () { return a_int((select au(), True)); },
    "arg_untyped_list": string sub () { return a_list((select au(), True)); },
    "return_opt": string sub () { return d(r_opt()); },
    "return_dec": string sub () { return d(r_dec()); },
    "return_pred": string sub () { return d(r_pred()); },
    "local_opt": string sub () { *buffer<int64> x = select oi(), True; return d(x); },
    "local_dec": string sub () { buffer<int64> x = select ti(), True; return d(x); },
    "local_size": string sub () { buffer<int64> x = select ti(), True; return "" + x.size(); },
    "local_plus": string sub () { buffer<int64> x = select ti(), True; return d(x + 1); },
    "local_index": string sub () { buffer<int64> x = map $1, ti(), True; return d(x[1]); },
    "member": string sub () { C c(); c.m = select oi(), True; return d(c.m); },
    "element": string sub () { C c(); c.h.a = select ti(), True; return d(c.h.a); },
    "float_select": string sub () { return d((select tf(), True)); },
    "float_mapcond": string sub () { return d((map $1 * 2, tf(), True)); },
    "float_untyped": string sub () { auto b = tf(); return d((map $1 * 2, b)); },
    "empty_select": string sub () { return d((select te(), True)); },
    "empty_mapcond": string sub () { return d((map $1, te(), True)); },
    "empty_untyped": string sub () { auto b = te(); return d((map $1, b)); },
    "empty_pred": string sub () { return d((select te(), $1.size() == 0)); },
    "nothing_select": string sub () { return d((select no(), True)); },
    "nothing_map": string sub () { return d((map $1, no(), True)); },
    "scalar_select": string sub () { auto b = 5; return d((select b, $1 > 3)); },
    "scalar_select_no": string sub () { auto b = 5; return d((select b, $1 > 7)); },
    "list_untyped": string sub () { auto b = (1, 2, 3); return d((select b, $1 > 1)) + d((map $1, b, $1 > 2)); },
    "list_of_buffers": string sub () {
        auto b = (ti(), te());
        return d((select b, $1.size())) + d((select b, True)[0]);
    },
    "iterator_of_buffers": string sub () {
        ListIterator i((ti(), te()));
        ListIterator j((ti(), te()));
        return d((select i, $1.size())) + d((map $1.size(), j));
    },
    "hash_untyped": string sub () { auto b = {"a": 1}; return d((select b, True)) + d((map $1.a, b)); },
    "string_untyped": string sub () { auto b = "abc"; return d((select b, True)) + d((map $1.size(), b)); },
    "object_untyped": string sub () { auto b = new C(); return d((select b, True)) + d((map $1, b)); },
    "iterator_untyped": string sub () { auto b = new ListIterator((1, 2, 3)); return d((select b, $1 > 1)); },
    "hash_iterator": string sub () {
        auto b = {"a": 1, "b": 2}.pairIterator();
        return d((map $1.value, b, $1.value > 1));
    },
    "reused_source": string sub () { auto b = ti(); auto x = select b, True; b[0] = 9; return d(x) + x[0] + b[0]; },
    "reused_list": string sub () { auto b = (1, 2, 3); auto x = select b, True; b[0] = 9; return d(x) + x[0] + b[0]; },
    "changed_in_body": string sub () {
        auto b = (1, 2, 3);
        int n;
        auto x = map ++n, b, (b[2] = 7) == 7;
        return d(x) + b[2];
    },
    "first_chain": string sub () { auto b = ti(); return d((first True, (map $1, b))); },
    "take_chain": string sub () { auto b = ti(); return d((map $1, (take 2, b))); },
    "fold_direct": string sub () { auto b = ti(); return d((foldl $1 + $2, b)) + d((foldr $1 - $2, b)); },
    "fold_chain": string sub () { auto b = ti(); return d((foldl $1 + $2, (map $1 + 1, b))); },
    "throw_in_body": string sub () {
        auto b = ti();
        int n;
        try { map (++n && throw_it()), b; }
        catch (hash<ExceptionInfo> ex) { return ex.err + n; } return "none";
    },
    "index": string sub () { auto b = ti(); int n = 0; map n += $# + 1, b; return "" + n; },
    "nested": string sub () {
        auto b = ti();
        auto k = (1, 2);
        return d((map (select b, True), k)) + d((map (map $1, b), k)[0]);
    },
};
int sub throw_it() { throw "E"; }
foreach hash<auto> i in (f.pairIterator()) {
    string r;
    try {
        code c = i.value;
        r = c();
    } catch (hash<ExceptionInfo> ex) {
        r = ex.err;
    }
    printf("%s: %s\n", i.key, r);
}
