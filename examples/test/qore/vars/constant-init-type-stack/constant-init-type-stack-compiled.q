#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# a constant of a compiled script whose initializer runs at its first read; compiled by constant-init-type-stack.qtest

%modern

our int Calls = 0;

# there is not enough stack for the next n types that are made in this thread
nothing sub refuse(int n) {
%ifdef QoreDebug
    dbg_refuse_type_stack(n);
%endif
}

hashdecl Inner<T> { *T v; }
hashdecl Outer<T> { *hash<Inner<list<T>>> m; T x; }
int sub use_type<T>(T v) {
    hash<Outer<T>> h({"x": v});
    return h.x;
}

# the code of make() does not name the type, which use_type() makes when it runs; it cannot be made in the first call of
# the compiled script (the variable is not set for qcc, which runs the initializer as well)
int sub make() {
    if (++Calls == 1 && ENV.CONSTANT_INIT_REFUSE) {
        refuse(100);
    }
    on_exit refuse(0);
    return call_function("use_type", 5);
}

public const A = make();

# an error for another reason than the stack is returned with its text
auto sub read() {
    try {
        return A;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + (ex.desc =~ /: there is not enough stack left in this thread for the types of the code$/
            ? "no stack" : ex.desc);
    }
}

sub main() {
    list<auto> l = map read(), xrange(3);
    printf("compiled constant: %y, %d\n", l, Calls);
}

main();
