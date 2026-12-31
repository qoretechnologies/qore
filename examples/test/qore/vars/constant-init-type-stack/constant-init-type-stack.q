#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# constants whose initializer runs when there is not enough stack for a type; run by constant-init-type-stack.qtest

%modern

our int Calls = 0;

# there is not enough stack for the next n types that are made in this thread
nothing sub refuse(int n) {
%ifdef QoreDebug
    dbg_refuse_type_stack(n);
%endif
}

int sub next_call() {
    return ++Calls;
}

# the code of make() does not name the type, which use_type() makes when it runs; it cannot be made in the first call
const Source = "hashdecl Inner<T> { *T v; }
hashdecl Outer<T> { *hash<Inner<list<T>>> m; T x; }
int sub use_type<T>(T v) {
    hash<Outer<T>> h({\"x\": v});
    return h.x;
}
int sub make() {
    if (next_call() == 1) {
        refuse(100);
    }
    on_exit refuse(0);
    return call_function(\"use_type\", 5);
}
# the type of a typed hash is read from the text that serialized data has for it
int sub read_data() {
    hash<KeyValueInfo<list<int>>> h({\"key\": \"a\", \"value\": (5,)});
    binary data = Serializable::serialize(h);
    if (next_call() == 1) {
        refuse(100);
    }
    on_exit refuse(0);
    return Serializable::deserialize(data).value[0];
}
";

auto sub read(Program p) {
    try {
        return p.callFunction("get");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# prints what the parse that adds constant A gives, whose commit runs the initializer, what two reads after it give, and
# how often the initializer ran
nothing sub check(string label, string source) {
    Calls = 0;
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    map p.importFunction($1), ("next_call", "refuse");
    p.parse("int sub first() { return 1; }", "first");
    list<auto!> l = ();
    try {
        p.parse(Source + source + "auto sub get() { return A; }\n", "later");
        l += "parsed";
    } catch (hash<ExceptionInfo> ex) {
        l += ex.err;
    }
    l += map read(p), xrange(2);
    printf("%s: %y, %d\n", label, l, Calls);
}

sub main() {
    check("refused", "const A = make();\n");
    # both constants run their initializers again
    check("refused in another constant", "const B = make(); const A = B + 1;\n");
    # the initializer handles the exception: its value is that of the constant
    check("handled", "const A = f(); int sub f() { try { return make(); } catch () { return 3; } }\n");
    # any other error after it can be a consequence
    check("handled, fails", "const A = f(); int sub f() { try { return make(); } catch () { throw \"FIRST\"; } }\n");
    check("refused in serialized data", "const A = read_data();\n");
    # an initializer that fails with enough stack is not run again
    check("fails", "const A = f(); int sub f() { next_call(); make(); throw \"FIRST\"; }\n");
}

main();
