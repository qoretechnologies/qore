#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# the parse of a child Program initializes the constants that it declares, whatever constants the parent has, and none
# that it inherits; run by constant-init-child-program.qtest

%modern

# this script has no constants of its own, as each parent below has its own number of them
our list<string> Log;

# the initializers: each logs its name
string sub note(string name) {
    Log += name;
    return name;
}

nothing sub fail(string name) {
    Log += name;
    throw "FAILS", name;
}

# the thread whose initializers are cancelled when they call check_thread(), or 0; the request stays set, and a thread
# that has one before it parses does not parse at all
our int CancelledTid = 0;
# gets a value when such an initializer waits
our Queue Waiting();
our Queue Never();

# called first by the initializers of the constants that parse_unread() parses: waits for the cancellation of the
# thread that parses them
nothing sub check_thread() {
    if (gettid() == CancelledTid) {
        Waiting.push(True);
        Never.get();
    }
}

# returns a parent Program with the given constants and a function that creates a child
Program sub get_parent(string constants, int po = 0) {
    Program p(PO_NEW_STYLE | po);
    p.importFunction("note");
    p.importFunction("fail");
    p.importFunction("check_thread");
    p.parse(constants + " Program sub child(int po = 0) { return new Program(PO_NEW_STYLE | po); }", "parent");
    return p;
}

Program sub get_child(Program parent, int po = 0) {
    Program c = parent.callFunction("child", po);
    c.importFunction("note");
    c.importFunction("fail");
    return c;
}

# parses the code in a thread that is cancelled in the first initializer: the initializer of each constant ends with the
# error of the thread, which is not that of the constant, so the constants have no values, and their first read runs the
# initializers
nothing sub parse_unread(Program p, string source) {
    Queue result();
    code parser = sub () {
        CancelledTid = gettid();
        try {
            p.parse(source, "later");
            result.push("parsed");
        } catch (hash<ExceptionInfo> ex) {
            result.push(ex.err);
        }
    };
    int tid = background parser();
    Waiting.get(60s);
    cancel_thread(tid, "constant initializer test");
    string err = result.get(60s);
    # not in the thread: it would be after its result, when the next call can have set the ID of its own thread
    CancelledTid = 0;
    Waiting.clear();
    if (err != "THREAD-CANCELLED") {
        throw "TEST-ERROR", err;
    }
}

# parses the code and returns the result and the initializers that the parse ran
string sub do_parse(Program p, string source) {
    Log = ();
    string rv;
    try {
        p.parse(source, "child");
        rv = "parsed";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    return sprintf("%s, %y", rv, Log);
}

# as do_parse(), and also the values and the initializers that ran in all
string sub check(Program p, string source) {
    string rv = do_parse(p, source);
    return sprintf("%s, %y, %y", rv, p.callFunction("get"), Log);
}

# calls the function and returns the result or the error, and the initializers that ran since the last parse
string sub do_read(Program p, string func) {
    string rv;
    try {
        rv = sprintf("%y", p.callFunction(func));
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    return sprintf("%s, %y", rv, Log);
}

sub main() {
    string three = "const A = note(\"A\"); const B = note(\"B\"); const C = note(\"C\"); "
        "auto sub get() { return (A, B, C); }";

    # the constants of the parent; the private ones are not copied to the child
    hash<string, string> parents = {
        "no constants": "",
        "one private": "const P1 = note(\"P1\");",
        "one private value": "const P1 = 1;",
        "several private": "const P1 = note(\"P1\"); const P2 = 2; const P3 = 3; const P4 = 4;",
        "one public": "public const U1 = note(\"U1\");",
        "public between private": "const P1 = 1; public const U1 = 1; const P2 = 2; public const U2 = note(\"U2\"); "
            "const P3 = 3;",
        "public first and last": "public const U1 = 1; const P1 = 1; const P2 = 2; public const U2 = 2;",
    };
    foreach hash<auto> i in (parents.pairIterator()) {
        printf("%s: %s\n", i.key, check(get_child(get_parent(i.value)), three));
    }

    # the child uses the public constants of the parent
    printf("parent's constants used: %s\n", check(get_child(get_parent("const P1 = 1; public const U1 = \"u1\"; "
        "const P2 = 2;")), "const A = note(U1 + \"-A\"); const B = note(A + \"-B\"); "
        "auto sub get() { return (U1, A, B); }"));

    # a public namespace of the parent to which the child adds constants
    printf("namespace: %s\n", check(get_child(get_parent("public namespace N { const P1 = 1; public const U1 = 1; "
        "const P2 = 2; }")), "namespace N { const A = note(\"A\"); const B = note(\"B\"); } "
        "auto sub get() { return (N::A, N::B); }"));

    # the constants of a class of the child
    printf("class: %s\n", check(get_child(get_parent("const P1 = 1; const P2 = 2;")),
        "class K { public { const A = note(\"A\"); const B = note(\"B\"); } } const C = note(\"C\"); "
        "auto sub get() { return (K::A, K::B, C); }"));

    # the parse reports the error of an initializer
    foreach string constants in ("", "const P1 = 1;", "const P1 = 1; const P2 = 2;") {
        printf("error: %s\n", do_parse(get_child(get_parent(constants)), "const A = fail(\"A\");"));
    }

    # the commit runs every initializer, and the parse reports the error whichever of the constants fails
    foreach string constants in ("", "const P1 = 1;", "const P1 = 1; const P2 = 2;",
        "const P1 = 1; const P2 = 2; const P3 = 3;") {
        foreach string name in ("A", "B", "C") {
            string source = "";
            foreach string constant in ("A", "B", "C") {
                source += sprintf("const %s = %s(\"%s\"); ", constant, constant == name ? "fail" : "note", constant);
            }
            printf("%s fails: %s\n", name, do_parse(get_child(get_parent(constants)), source));
        }
    }

    # also in a namespace that the child shares with the parent, in a class, and if a function uses the constant
    printf("fails in a namespace: %s\n", do_parse(get_child(get_parent("public namespace N { const P1 = 1; "
        "const P2 = 2; }")), "namespace N { const A = note(\"A\"); const B = fail(\"B\"); }"));
    printf("fails in a class: %s\n", do_parse(get_child(get_parent("const P1 = 1; const P2 = 2;")),
        "class K { public { const A = note(\"A\"); const B = fail(\"B\"); } }"));
    printf("fails, used: %s\n", do_parse(get_child(get_parent("const P1 = 1; const P2 = 2;")),
        "auto sub get() { return A; } const A = fail(\"A\");"));

    # code parsed in two parts: the commit runs the initializers of both
    foreach string func in ("note", "fail") {
        Program c = get_child(get_parent("const P1 = 1; const P2 = 2;"));
        Log = ();
        c.parsePending("const A = note(\"A\");", "part 1");
        c.parsePending(sprintf("const B = %s(\"B\");", func), "part 2");
        printf("two parts, %s, before the commit: %y\n", func, Log);
        string rv;
        try {
            c.parseCommit();
            rv = "committed";
        } catch (hash<ExceptionInfo> ex) {
            rv = ex.err;
        }
        printf("two parts, %s: %s, %y\n", func, rv, Log);
    }

    # constants that the parent gets after it has created the child
    {
        Program p = get_parent("const P1 = 1; const P2 = 2;", PO_ALLOW_REPARSE);
        Program c = get_child(p);
        Program c1 = get_child(p);
        p.parse("const P3 = 3; public const U3 = 3; const P4 = 4;", "later");
        printf("changed parent: %s\n", check(c, three));
        printf("changed parent, error: %s\n", do_parse(c1, "const A = fail(\"A\");"));
    }

    # the commit of a later parse initializes its constants, as in any other Program
    {
        Program c = get_child(get_parent("const P1 = 1; const P2 = 2;"), PO_ALLOW_REPARSE);
        printf("first parse: %s\n", check(c, three));
        printf("later parse: %s\n", do_parse(c, "const D = note(\"D\"); auto sub get_d() { return D; }"));
        printf("later parse, read: %y, %y, %y\n", c.callFunction("get_d"), c.callFunction("get"), Log);
        printf("later parse, fails: %s\n", do_parse(c, "const E = fail(\"E\"); auto sub get_e() { return E; }"));
        printf("later parse, fails, read: %s\n", do_read(c, "get_e"));
    }

    # a public constant of the parent that has no value yet: the parse of the child does not run its initializer, and
    # the first read does, once
    foreach string constants in ("", "const P1 = 1;", "const P1 = 1; const P2 = 2;") {
        Program p = get_parent(constants, PO_ALLOW_REPARSE);
        parse_unread(p, "public const U = mk(\"U\"); public class X { public { const V = mk(\"V\"); } } "
            "string sub mk(string n) { check_thread(); return note(n); }");
        Program c = get_child(p);
        printf("not initialized in the parent: %s\n", check(c, "const A = note(\"A\"); auto sub get() { return A; } "
            "auto sub get_u() { return (U, X::V); }"));
        printf("not initialized in the parent, read: %y, %y, %y\n", c.callFunction("get_u"), c.callFunction("get_u"),
            Log);
    }

    # the same with an initializer that fails: its error is that of the read, not of the parse of the child
    foreach string constants in ("", "const P1 = 1;", "const P1 = 1; const P2 = 2;") {
        Program p = get_parent(constants, PO_ALLOW_REPARSE);
        parse_unread(p, "public const U = mk(\"U\"); nothing sub mk(string n) { check_thread(); fail(n); }");
        Program c = get_child(p);
        printf("fails in the parent: %s\n", check(c, "const A = note(\"A\"); auto sub get() { return A; } "
            "auto sub get_u() { return U; }"));
        printf("fails in the parent, read: %s\n", do_read(c, "get_u"));
        # and the parse of another child, after the failure
        printf("failed in the parent: %s\n", check(get_child(p), "const A = note(\"A\"); "
            "auto sub get() { return A; }"));
    }

    # the same with a constant of a public class, which the child shares with its parent
    {
        Program p = get_parent("const P1 = 1;", PO_ALLOW_REPARSE);
        parse_unread(p, "public class X { public { const V = mk(\"V\"); } } auto sub get_v() { return X::V; } "
            "nothing sub mk(string n) { check_thread(); fail(n); }");
        Program c = get_child(p);
        printf("class fails in the parent: %s\n", check(c, "const A = note(\"A\"); auto sub get() { return A; } "
            "auto sub get_x() { return X::V; }"));
        printf("class fails in the parent, read: %s\n", do_read(c, "get_x"));
        printf("class fails in the parent, read there: %s\n", do_read(p, "get_v"));
        printf("class failed in the parent: %s\n", check(get_child(p), "const A = note(\"A\"); "
            "auto sub get() { return A; }"));
    }

    # a child of a child: neither has the private constants of the Program that created it
    {
        Program c = get_child(get_parent("const P1 = 1; public const U1 = 1; const P2 = 2;"));
        printf("child with a child: %s\n", check(c, three + " public const V = note(\"V\"); "
            "Program sub child(int po = 0) { return new Program(PO_NEW_STYLE | po); }"));
        printf("child of a child: %s\n", check(get_child(c), "const A = note(\"a\"); const B = note(\"b\"); "
            "const C = note(\"c\"); const D = note(\"d\"); auto sub get() { return (A, B, C, D, U1, V); }"));
    }
}

main();
