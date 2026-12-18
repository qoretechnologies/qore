#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The program of aot-implicit-args-mark.qtest (qore#8601), run from source and compiled with qcc: user variants that
# read the implicit arguments of their own call (a function, a method, a constructor whose base class arguments read
# them and one whose body reads them) and variants that read none; prints the mark of each variant
# (dbg_user_variant_reads_implicit_args()), how many constructor calls took the direct path
# (dbg_direct_user_constructor_calls()) and the values that the variants return, as "<key>=<value>" lines

%modern

class Base {
    public { auto value; }
    constructor(auto v) { value = v; }
}

#! the base class arguments read the implicit arguments of the constructor's call
class ImplicitBca inherits Base {
    constructor() : Base($1) {}
}

#! the body reads the implicit arguments of the constructor's call
class ImplicitBody {
    public { auto value; }
    constructor() { value = $1; }
}

#! reads no implicit arguments
class Plain {
    public { auto value = 1; }
    constructor() {}
}

class M {
    auto meth(...) { return $1; }
}

auto sub own(...) { return $1; }
auto sub plainf(...) { return 1; }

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
}

main();
