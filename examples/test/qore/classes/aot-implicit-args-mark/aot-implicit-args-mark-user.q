#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The program of aot-implicit-args-mark.qtest (qore#8601, qore#8613) that loads AotImplicitArgsMark, from source or
# compiled with qcc -m, and calls its variants and closures from source: prints what aot-implicit-args-mark-child.q
# prints

%modern

%requires AotImplicitArgsMark

auto sub bca(...) { return (new ImplicitBca()).value; }
auto sub body(...) { return (new ImplicitBody()).value; }

sub out(string k, auto v) {
    printf("%s=%y\n", k, v);
}

sub main() {
    out("mark-own", call_function("dbg_user_variant_reads_implicit_args", "own"));
    out("mark-plainf", call_function("dbg_user_variant_reads_implicit_args", "plainf"));
    out("mark-meth", call_function("dbg_user_variant_reads_implicit_args", "meth", "M"));
    out("mark-bca", call_function("dbg_user_variant_reads_implicit_args", "constructor", "ImplicitBca"));
    out("mark-body", call_function("dbg_user_variant_reads_implicit_args", "constructor", "ImplicitBody"));
    out("mark-plain", call_function("dbg_user_variant_reads_implicit_args", "constructor", "Plain"));
    M m();
    int c0 = call_function("dbg_direct_user_constructor_calls");
    auto vbca = bca(9);
    int c1 = call_function("dbg_direct_user_constructor_calls");
    auto vbody = body(8);
    int c2 = call_function("dbg_direct_user_constructor_calls");
    Plain p();
    int c3 = call_function("dbg_direct_user_constructor_calls");
    out("direct-bca", c1 - c0);
    out("direct-body", c2 - c1);
    out("direct-plain", c3 - c2);
    out("value-bca", vbca);
    out("value-body", vbody);
    out("value-plain", p.value);
    out("value-own", own(7));
    out("value-plainf", plainf(7));
    out("value-meth", m.meth(6));
    ClosureMaker maker();
    foreach hash<auto> i in (closures(maker).pairIterator()) {
        out("mark-cl-" + i.key, call_function("dbg_closure_reads_implicit_args", i.value));
        out("value-cl-" + i.key, i.value(7, 6));
    }
    code clv = closures(maker).varargs;
    out("value-cl-map", (map clv($1 * 2), (1, 2)));
}

main();
