#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The program of aot-implicit-args-mark.qtest (qore#8601, qore#8613), run from source and compiled with qcc: user
# variants and closures that read the implicit arguments of their own call (a function, a method, a constructor whose
# base class arguments read them, one whose body reads them, and closures) and ones that read none; prints the mark of
# each variant and closure (dbg_user_variant_reads_implicit_args(), dbg_closure_reads_implicit_args()), how many
# constructor calls took the direct path (dbg_direct_user_constructor_calls()) and the values that they return, as
# "<key>=<value>" lines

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

#! returns closures that read the implicit arguments of their own call and one that reads none (qore#8613); the
#! object closure is made by the given object, which the caller keeps
hash<string, code> sub closures(ClosureMaker maker) {
    int base = 3;
    return {
        "varargs": auto sub (...) { return $1; },
        "typed": auto sub (int a) { return $1; },
        "capture": auto sub (int a) { return base + $1; },
        "nested": auto sub (...) { code c = auto sub (...) { return $1; }; return c($2); },
        "object": maker.get(),
        "plain": auto sub (int a, int b) { return a + b; },
        # closures that qcc writes as expressions (a member initializer, a default argument value), not in the slots of
        # the code that creates them
        "member": maker.member_cl,
        "default-arg": default_closure(),
    };
}

#! returns its argument, whose default value is a closure that reads the implicit arguments of its own call
code sub default_closure(code c = auto sub (...) { return $1; }) {
    return c;
}

#! creates an object closure that reads the implicit arguments of its own call
class ClosureMaker {
    public {
        int offset = 10;
        #! a member initializer that is a closure reading the implicit arguments of its own call
        code member_cl = auto sub (...) { return $1 * 3; };
    }
    code get() {
        return auto sub (...) { return offset + $1; };
    }
}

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
