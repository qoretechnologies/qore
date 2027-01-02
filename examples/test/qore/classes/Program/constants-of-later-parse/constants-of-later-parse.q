#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# the commit of a later parse of a Program initializes the constants and static class variables of the code that it
# adds, each once; run by constants-of-later-parse.qtest

%modern

# the initializers that have run
our list<string> Log;
# the Program that parse_more() parses code in
our *Program Target;

string sub note(string name) {
    Log += name;
    return name;
}

nothing sub fail(string name) {
    Log += name;
    throw "FAILS", name;
}

# parses other code in the Program whose parse is committed
string sub parse_more(string source) {
    string rv = do_parse(cast<Program>(Target), source);
    Log += "more: " + rv;
    return rv;
}

# as parse_more(), and calls a function of the other code
string sub parse_and_call(string source, string name) {
    string rv = parse_more(source);
    Log += "call: " + call(cast<Program>(Target), name);
    return rv;
}

# as parse_more(), with the code of a Program that must not read files
string sub parse_restricted(string source) {
    Program p(PO_NEW_STYLE);
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(False);
    p.setSandboxManager(sm);
    p.parse("string sub parse_in(Program p, string source) { try { p.parse(source, 'restricted'); return 'parsed'; } "
        "catch (hash<ExceptionInfo> ex) { return ex.err; } }", "restricted");
    string rv = p.callFunction("parse_in", Target, source);
    Log += "restricted: " + rv;
    return rv;
}

# adds other code to the Program whose parse is committed and drops it again
string sub drop_more(string source) {
    Target.parsePending(source, "dropped");
    Target.parseRollback();
    Log += "dropped";
    return "dropped";
}

# leaves other code pending in the Program whose parse is committed
nothing sub leave_pending(string source) {
    Target.parsePending(source, "pending");
}

# the thread whose initializers are cancelled when they call check_thread(), or 0; the request stays set, and a thread
# that has one before it parses does not parse at all
our int CancelledTid = 0;
# gets a value when such an initializer waits
our Queue Waiting();
our Queue Never();

# waits for the cancellation of the thread if it is that one
nothing sub check_thread() {
    if (gettid() == CancelledTid) {
        Waiting.push(True);
        Never.get();
    }
}

Program sub get_program() {
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    map p.importFunction($1), ("note", "fail", "parse_more", "parse_and_call", "parse_restricted", "drop_more",
        "leave_pending", "check_thread");
    p.parse("const First = note(\"First\"); int sub one() { return 1; }", "first");
    Log = ();
    Target = p;
    return p;
}

string sub do_parse(Program p, string source) {
    try {
        p.parse(source, "code");
        return "parsed";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + ": " + ex.desc;
    }
}

# returns the result of the function or its error
auto sub call(Program p, string name) {
    try {
        return p.callFunction(name);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# returns the initializers that have run since the last call
list<string> sub take() {
    list<string> l = Log;
    Log = ();
    return l;
}

sub main() {
    # a constant outside of a namespace, in a new namespace and in a class, and a static class variable
    {
        Program p = get_program();
        printf("later parse: %s, %y\n", do_parse(p, "const A = note(\"A\"); namespace N { const B = note(\"B\"); } "
            "auto sub get() { return (First, A, N::B); }"), take());
        printf("values: %y, %y\n", call(p, "get"), take());
        # the third parse adds to the same namespace, and runs only its own initializers
        printf("third parse: %s, %y\n", do_parse(p, "namespace N { const C = note(\"C\"); } "
            "auto sub get_c() { return (N::B, N::C); }"), take());
        printf("values: %y, %y\n", call(p, "get_c"), take());
        printf("class: %s, %y\n", do_parse(p, "class K { public { const D = note(\"D\"); static string s = "
            "note(\"s\"); } } auto sub get_k() { return (K::D, K::s); }"), take());
        printf("values: %y, %y\n", call(p, "get_k"), take());
    }
    # the parse reports the error; the reads raise it, and a later parse does not report it again
    {
        Program p = get_program();
        printf("fails: %s, %y\n", do_parse(p, "const A = fail(\"A\"); const B = note(\"B\"); "
            "auto sub get() { return A; } auto sub get_b() { return B; }"), take());
        printf("reads: %y, %y, %y\n", call(p, "get"), call(p, "get_b"), take());
        printf("after the failure: %s, %y\n", do_parse(p, "const C = note(\"C\");"), take());
    }
    # an initializer parses other code in the Program: the outer parse initializes it, after its own constants
    {
        Program p = get_program();
        printf("inner parse: %s, %y\n", do_parse(p, "const A = parse_more('const X = note(\"X\"); "
            "class XK { public { const V = note(\"V\"); static string s = note(\"s\"); } } "
            "auto sub get_x() { return (X, XK::V, XK::s); }'); const B = note(\"B\");"), take());
        printf("values: %y, %y\n", call(p, "get_x"), take());
    }
    # the outer parse reports the error of the inner one's constant, once
    {
        Program p = get_program();
        printf("inner parse, fails: %s, %y\n", do_parse(p, "const A = parse_more('const X = fail(\"X\"); "
            "auto sub get_x() { return X; }'); const B = note(\"B\");"), take());
        printf("reads: %y, %y\n", call(p, "get_x"), take());
        printf("after the failure: %s, %y\n", do_parse(p, "const C = note(\"C\");"), take());
    }
    # code of the inner parse that the initializer calls reads the constant earlier: the read runs its initializer
    {
        Program p = get_program();
        printf("inner parse, read: %s, %y\n", do_parse(p, "const A = parse_and_call('const X = note(\"X\"); "
            "auto sub get_x() { return X; }', 'get_x'); const B = note(\"B\");"), take());
        printf("values: %y, %y\n", call(p, "get_x"), take());
    }
    # the read raises the error, and the outer parse reports it
    {
        Program p = get_program();
        printf("inner parse, failed read: %s, %y\n", do_parse(p, "const A = parse_and_call('const X = fail(\"X\"); "
            "auto sub get_x() { return X; }', 'get_x'); const B = note(\"B\");"), take());
        printf("reads: %y, %y\n", call(p, "get_x"), take());
    }
    # a static class variable of the inner parse fails
    {
        Program p = get_program();
        printf("inner static variable, fails: %s, %y\n", do_parse(p, "const A = parse_more('class XK { public { "
            "static auto s = fail(\"s\"); } }'); const B = note(\"B\");"), take());
        printf("after the failure: %s, %y\n", do_parse(p, "const C = note(\"C\");"), take());
    }
    # the initializer of a static class variable parses other code
    {
        Program p = get_program();
        printf("parse in a static variable: %s, %y\n", do_parse(p, "class K { public { const D = note(\"D\"); "
            "static string s = parse_more('const X = note(\"X\"); auto sub get_x() { return X; }'); } }"), take());
        printf("values: %y, %y\n", call(p, "get_x"), take());
    }
    # an initializer drops the code that it has added: the constants of the outer parse after it are initialized
    {
        Program p = get_program();
        printf("dropped code: %s, %y\n", do_parse(p, "const A = drop_more('const X = note(\"X\");'); "
            "const B = note(\"B\"); auto sub get() { return (A, B); }"), take());
        printf("values: %y, %y\n", call(p, "get"), take());
    }
    # the code that restricted code parses in an initializer keeps its restrictions when the outer parse initializes it
    foreach string func in ("parse_more", "parse_restricted") {
        Program p = get_program();
        string rv = do_parse(p, sprintf("const A = %s('const X = read(); string sub read() { "
            "ReadOnlyFile f(\"/etc/hosts\"); return note(\"X\"); }'); const B = note(\"B\");", func));
        # only the error code: the description names the file
        printf("%s: %s, %y\n", func, (rv =~ x/^([-A-Z]+|parsed)/)[0], take());
    }
    # a value that an initializer returns after it has handled a refusal is the value of the constant, whoever reads it
    foreach string func in ("parse_more", "parse_restricted") {
        Program p = get_program();
        do_parse(p, sprintf("const A = %s('const X = read(); string sub read() { "
            "try { ReadOnlyFile f(\"/etc/hosts\"); return \"read\"; } "
            "catch (hash<ExceptionInfo> ex) { return ex.err; } } auto sub get_x() { return X; }');", func));
        printf("%s, handled: %y\n", func, call(p, "get_x"));
        take();
    }
    # code that an initializer leaves pending is initialized by the commit of that code
    {
        Program p = get_program();
        printf("pending: %s, %y\n", do_parse(p, "const A = more(); string sub more() { leave_pending("
            "'const X = note(\"X\"); class XK { public { const V = note(\"V\"); } } "
            "auto sub get_x() { return (X, XK::V); }'); return note(\"A\"); } namespace N { const B = note(\"B\"); }"),
            take());
        p.parseCommit();
        printf("committed: %y\n", take());
        printf("values: %y, %y\n", call(p, "get_x"), take());
    }
    # the same for classes in a namespace that the outer parse initializes later, and in a new one
    {
        Program p = get_program();
        printf("pending in namespaces: %s, %y\n", do_parse(p, "const A = more(); string sub more() { leave_pending("
            "'namespace N { class NK { public { const V = note(\"V\"); static string s = note(\"s\"); int i = 1; } } } "
            "namespace P { class PK { public { const W = note(\"W\"); } } } "
            "auto sub get_x() { return (N::NK::V, N::NK::s, P::PK::W); }'); return note(\"A\"); } "
            "namespace N { const B = note(\"B\"); }"), take());
        p.parseCommit();
        # the order of the namespaces is not defined
        printf("committed: %y\n", sort(take()));
        printf("values: %y, %y\n", call(p, "get_x"), take());
    }
    # an initializer that was interrupted is run by the next read, not by the next parse
    {
        Program p = get_program();
        Queue result();
        code parser = sub () {
            CancelledTid = gettid();
            on_exit CancelledTid = 0;
            result.push(do_parse(p, "const A = f(); string sub f() { check_thread(); return note(\"A\"); } "
                "auto sub get() { return A; }"));
        };
        int tid = background parser();
        Waiting.get(60s);
        cancel_thread(tid, "test");
        string rv = result.get(60s);
        printf("cancelled: %y, %y\n", rv =~ /^THREAD-CANCELLED/, take());
        printf("next parse: %s, %y\n", do_parse(p, "const C = note(\"C\");"), take());
        printf("read: %y, %y\n", call(p, "get"), take());
    }
    # a child Program that was created before does not have the constant, and its parse runs only its own initializers
    {
        Program p = get_program();
        p.parse("public const U = note(\"U\"); Program sub child() { return new Program(PO_NEW_STYLE | "
            "PO_ALLOW_REPARSE); }", "code");
        Program c = p.callFunction("child");
        c.importFunction("note");
        take();
        printf("child: %s, %y\n", do_parse(c, "const A = note(\"A\");"), take());
        printf("parent: %s, %y\n", do_parse(p, "public const W = note(\"W\");"), take());
        printf("child, later parse: %s, %y\n", do_parse(c, "const B = note(\"B\"); "
            "auto sub get() { return (U, A, B); }"), take());
        printf("values: %y, %y\n", call(c, "get"), take());
        delete c;
    }
    Target = NOTHING;
}

main();
