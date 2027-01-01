#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.

# constants that are read by a thread that an initializer started, and the class whose private access an initializer
# has; run by constant-init-threads.qtest

%modern

our int Calls = 0;
our Queue Started();
our Queue Release();
our Queue Done();
our Counter Both();
our Queue Seen();
our bool Watching = False;
our *CancellationScope ReaderScope;
our Queue Never();

int sub note() {
    ++Calls;
    return 7;
}

int sub next_call() {
    return ++Calls;
}

nothing sub started() {
    Started.push(True);
}

nothing sub wait_started() {
    Started.get(30s);
}

nothing sub wait_release() {
    Release.get(30s);
}

nothing sub finished(auto v) {
    Done.push(v);
}

# requests the scope around the read, and waits
nothing sub end_scope() {
    ReaderScope.cancel("reason");
    wait_release();
}

# waits until two threads have called it
nothing sub meet() {
    Both.dec();
    Both.waitForZero(30s);
}

# waits as meet() in the first call of each thread
nothing sub meet_once() {
    if (!get_thread_data("met")) {
        save_thread_data("met", True);
        meet();
    }
}

# returns the result of the function in the Program, or the error; "later" for an error that says that a later read can
# succeed
auto sub call(Program p, string name) {
    try {
        return p.callFunction(name);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err + (ex.desc =~ /a later read can succeed/ ? ", later" : "");
    }
}

# calls the function for restricted code
auto sub call_getter(code f) {
    return f();
}

# a sandbox that allows no access to files
SandboxManager sub no_files() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(False);
    return sm;
}

# returns the result of get() in the Program, or the error
auto sub read(Program p) {
    try {
        return p.callFunction("get");
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# calls the function, from the given Program if there is one, and returns all that the exception says: whether an
# exception follows it, and whether its call stack names the initializer's function
string sub read_error(code f, *Program c) {
    try {
        return sprintf("%y", c ? c.callFunction("go", f) : f());
    } catch (hash<ExceptionInfo> ex) {
        return sprintf("%s: %s, %s:%d, arg %y, next %y, f %y", ex.err, ex.desc, ex.file, ex.line, ex.arg,
            exists ex.next, exists (select ex.callstack, $1.function =~ /^f\b/)[0]);
    }
}

# the thread whose initializers are cancelled when they call check_thread(), or 0; the request stays set, and a thread
# that has one before it parses does not parse at all
our int CancelledTid = 0;
# gets a value when such an initializer waits
our Queue Waiting();

# called first by the initializers of the constants that parse_unread() parses: waits for the cancellation of the
# thread that parses them
nothing sub check_thread() {
    if (gettid() == CancelledTid) {
        Waiting.push(True);
        Never.get();
    }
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

# returns a Program with constants of a later parse that have no values yet
Program sub later_program(string source) {
    Calls = 0;
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    map p.importFunction($1), ("next_call", "meet_once", "started", "wait_release", "end_scope",
        "check_thread");
    p.parse("int sub first() { return 1; }", "first");
    parse_unread(p, source);
    return p;
}

# returns True while the destructors of the values are checked
bool sub watching() {
    return Watching;
}

nothing sub seen(auto v) {
    Seen.push(v);
}

# two threads read a constant for the first time that has no value after the parse; returns what each one got, in
# the order in which they finished, and what a later read gets
list<auto> sub check_later(string source) {
    Calls = 0;
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
    map p.importFunction($1), ("next_call", "meet", "wait_release", "watching", "seen", "check_thread");
    p.parse("int sub first() { return 1; }", "first");
    parse_unread(p, source);
    Counter ready(2);
    code reader = sub () {
        ready.dec();
        ready.waitForZero(30s);
        try {
            Done.push(p.callFunction("get"));
        } catch (hash<ExceptionInfo> ex) {
            Done.push(ex.err);
        }
    };
    background reader();
    background reader();
    list<auto!> rv = ();
    rv += Done.get(60s);
    Release.push(True);
    rv += Done.get(60s);
    Release.clear();
    rv += p.callFunction("get");
    Watching = False;
    return rv;
}

# parses the code and returns the result of the parse, the result of the thread that is released after it, if any, the
# values of the constants and the number of calls of note()
string sub check(string source, bool release = False) {
    Calls = 0;
    Program p(PO_NEW_STYLE);
    map p.importFunction($1), ("note", "started", "wait_started", "wait_release", "finished");
    string rv;
    try {
        p.parse(source, "code");
        rv = "parsed";
    } catch (hash<ExceptionInfo> ex) {
        rv = ex.err;
    }
    if (release) {
        Release.push(True);
        rv += sprintf(", %y", Done.get(30s));
    }
    try {
        rv += sprintf(", %y", p.callFunction("get"));
    } catch (hash<ExceptionInfo> ex) {
        rv += ", " + ex.err;
    }
    return rv + sprintf(", %d", Calls);
}

# a class of this script with a constant that needs the private access of the class, and a constant outside the class
# whose initializer reads it
class Own {
    private {
        int i = 5;
    }

    static Own make() {
        return new Own();
    }

    const Value = make().i;
}

int sub own_value() {
    return Own::Value;
}

const FromOutside = own_value();

const Reader = "nothing sub reader(Queue q) { try { q.push(%s); } catch (hash<ExceptionInfo> ex) { q.push(ex.err); } } "
    "auto sub start() { Queue q(); background reader(q); return q.get(30s); } ";

sub main() {
    printf("this script: %y\n", (Own::Value, FromOutside));
    # the initializer itself
    printf("own thread: %s\n", check("const A = f(); auto sub f() { note(); try { return A; } "
        "catch (hash<ExceptionInfo> ex) { return ex.err; } } auto sub get() { return A; }"));
    # a thread that the initializer waits for
    printf("other thread: %s\n", check(sprintf(Reader, "A") + "const A = f(); auto sub f() { note(); return start(); } "
        "auto sub get() { return A; }"));
    # the thread reads it through the initializers of two other constants, which fail and run again in the commit
    printf("other thread, nested: %s\n", check(sprintf(Reader, "C") + "const A = start(); const B = g(); "
        "const C = h(); auto sub g() { note(); return A; } auto sub h() { note(); return B; } "
        "auto sub get() { return (A, B, C); }"));
    # the thread is the first one to read another constant, and runs its initializer
    printf("first read: %s\n", check(sprintf(Reader, "B") + "const A = start(); const B = note(); "
        "auto sub get() { return (A, B); }"));
    printf("first read, converted: %s\n", check(sprintf(Reader, "B") + "hashdecl H { int x = note(); int y = 1; } "
        "const A = start(); const list<hash<H>> B = ({\"y\": 2},); "
        "auto sub get() { return (A[0].x, B[0].x, B.fullType()); }"));
    # an initializer has the private access of the class that declares the constant, also if code outside the class
    # reads the constant first
    printf("own class: %s\n", check("class K { private { int i = 5; } static K make() { return new K(); } "
        "const A = outside(); const B = make().i; } int sub outside() { return K::B; } "
        "auto sub get() { return (K::A, K::B); }"));
    # and the initializer of a constant outside a class has none, also if a method of the class reads it first
    printf("no class: %s\n", check("class K { private { int i = 5; } static int look() { return B; } "
        "const A = look(); } auto sub make() { return new K(); } const B = make().i; "
        "auto sub get() { return 1; }"));
    # the commit of the parse does not wait for an initializer that another thread runs
    printf("commit: %s\n", check("const A = first(); const B = second(); "
        "int sub first() { background reader(); wait_started(); return 1; } "
        "int sub second() { note(); started(); wait_release(); return 2; } "
        "nothing sub reader() { try { finished(B); } catch (hash<ExceptionInfo> ex) { finished(ex.err); } } "
        "auto sub get() { return (A, B); }", True));
    # the constant of a class that a later parse adds is initialized with the access of the class
    {
        Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
        p.parse("int sub first() { return 1; }", "first");
        p.parse("class K { private { int i = 5; } static K make() { return new K(); } const B = make().i; } "
            "auto sub get() { return K::B; }", "later");
        printf("later parse, own class: %y\n", p.callFunction("get"));
    }
    # after the load, each of two threads that read a constant for the first time at the same time gets the value
    {
        Both.inc();
        Both.inc();
        list<auto> l = check_later("const A = f(); hash<auto> sub f() { check_thread(); int i = next_call(); meet(); "
            "return {\"v\": i}; } auto sub get() { return A; }");
        printf("later parse, two threads: %y, %d\n", l[0].v == l[1].v && l[1].v == l[2].v && l[0].v > 0, Calls);
    }
    # the initializer fails in one of them, while the other one still runs it
    {
        Both.inc();
        Both.inc();
        list<auto> l = check_later("const A = f(); int sub f() { check_thread(); int i = next_call(); meet(); "
            "if (i == 1) { throw \"FIRST\"; } wait_release(); return i; } auto sub get() { return A; }");
        printf("later parse, one fails: %y, %d\n", l, Calls);
    }
    # the value that is not used is released when the constant can be read: its destructor reads the constant
    {
        Both.inc();
        Both.inc();
        Watching = True;
        list<auto> l = check_later("class X { public { int i; } constructor(int n) { i = n; } "
            "destructor() { if (watching()) { "
            "try { seen(A.i); } catch (hash<ExceptionInfo> ex) { seen(ex.err); } } } } "
            "const A = f(); X sub f() { check_thread(); int i = next_call(); meet(); "
            "return new X(i); } "
            "auto sub get() { return A.i; }");
        printf("later parse, destructor: %y, %d, %d\n", l[0] == l[1] && l[1] == l[2] && Seen.get(30s) == l[0], Calls,
            Seen.size());
    }
    # two constants whose initializers read each other, each read first by a thread of its own: no thread waits for the
    # other one, and each gets the error of its own cycle
    {
        Both.inc();
        Both.inc();
        Program p = later_program("const A = f(); const B = g(); auto sub f() { check_thread(); meet_once(); "
            "return B; } auto sub g() { check_thread(); meet_once(); return A; } "
            "auto sub get() { return next_call() == 1 ? A : B; }");
        code reader = sub () { Done.push(read(p)); };
        background reader();
        background reader();
        printf("later parse, cycle: %y\n", (Done.get(60s), Done.get(60s)));
    }
    # an initializer that raises an exception runs once
    {
        Program p = later_program("const A = f(); int sub f() { check_thread(); next_call(); throw \"FIRST\"; } "
            "auto sub get() { return A; }");
        printf("later parse, fails: %y, %d\n", (read(p), read(p)), Calls);
    }
    # each read raises the same error at the same place, also in other threads
    {
        Program p = later_program("const A = f();\nint sub f() {\n    check_thread(); next_call();\n"
            "    throw \"FIRST\", \"text\";\n}\n"
            "auto sub get() { return A; }");
        list<hash<auto>> l;
        code reader = sub () {
            try {
                p.callFunction("get");
                Done.push({});
            } catch (hash<ExceptionInfo> ex) {
                Done.push(ex{"err", "desc", "file", "line"});
            }
        };
        reader();
        l += Done.get(60s);
        background reader();
        background reader();
        l += Done.get(60s);
        l += Done.get(60s);
        printf("later parse, same error: %y, %d, %y, %d\n", l[0].err, l[0].line, l[0] == l[1] && l[1] == l[2], Calls);
    }
    # the parse reports the error; a later read raises it as well, also if another initializer caught it first
    printf("fails: %s\n", check("const A = f(); int sub f() { note(); throw \"FIRST\"; } "
        "auto sub get() { return A; }"));
    printf("fails, caught: %s\n", check("const A = g(); const B = f(); int sub f() { note(); throw \"FIRST\"; } "
        "auto sub g() { try { return B; } catch (hash<ExceptionInfo> ex) { return ex.err; } } "
        "auto sub get() { return A; }"));
    # the thread that runs the initializer is cancelled: this is an error of the thread and not of the constant, and the
    # next read runs the initializer again
    {
        Program p = later_program("const A = f(); int sub f() { check_thread(); int i = next_call(); "
            "if (i == 1) { started(); wait_release(); } return i; } auto sub get() { return A; }");
        code reader = sub () { Done.push(read(p)); };
        int tid = background reader();
        wait_started();
        cancel_thread(tid, "constant initializer test");
        printf("later parse, cancelled: %y, %d\n", (Done.get(60s), read(p), read(p)), Calls);
    }
    # the first read comes from the code of a restricted Program that calls a function of the declaring one: the
    # initializer runs with the parse options of its declaration
    {
        Program p = later_program("const A = f(); bool sub f() { check_thread(); next_call(); "
            "return is_dir(\"/\"); } "
            "auto sub get_a() { return A; } auto sub get() { Program r(PO_NEW_STYLE | PO_NO_FILESYSTEM); "
            "r.importFunction(\"get_a\"); r.parse(\"auto sub go() { return get_a(); }\", \"restricted\"); "
            "return (r.callFunction(\"go\"), A); }");
        printf("later parse, restricted reader: %y, %d\n", read(p), Calls);
    }
    # a child Program that inherited the constant reads it first: names are looked up in the declaring Program
    {
        Program p = later_program("public const A = call_function(\"origin\") + next_call(); "
            "string sub origin() { check_thread(); return \"declaring\"; } auto sub get() { return A; } "
            "Program sub child() { Program c(PO_NEW_STYLE); c.parse(\"string sub origin() { return \\\"reader\\\"; } "
            "auto sub go() { return A; }\", \"child\"); return c; }");
        Program c = p.callFunction("child");
        printf("child reads first: %y, %d\n", (call(c, "go"), read(p)), Calls);
        delete c;
    }
    # restricted code of another Program does not initialize the constant, which stays as it is for other code; the
    # restrictions of the declaring Program apply, also if they were set after the constant was parsed; each child
    # Program is deleted before the declaring one
    {
        string open = "auto sub open_file() { File f(); f.open2(\"/etc/hosts\"); return True; } ";
        string source = "public const A = f(); bool sub f() { check_thread(); return open_file(); } " + open
            + "auto sub get() { return A; } "
            "Program sub child(string code, int po = 0) { Program c(PO_NEW_STYLE | po); c.parse(code, \"child\"); "
            "return c; }";
        string child = "auto sub go() { return A; } ";
        string child_open = child + replace(open, "open_file", "open_own");
        Program p = later_program(source);
        Program c = p.callFunction("child", child_open);
        c.setSandboxManager(no_files());
        printf("restricted child reads first: %y\n", (call(c, "go"), read(p), call(c, "go"), call(c, "open_own")));
        delete c;

        p = later_program(source);
        c = p.callFunction("child", child, PO_NO_FILESYSTEM);
        printf("child with a parse option reads first: %y\n", (call(c, "go"), read(p), call(c, "go")));
        delete c;

        p = later_program(source);
        c = p.callFunction("child", child_open);
        p.setSandboxManager(no_files());
        printf("restricted declaring Program: %y\n", (call(c, "go"), read(p), call(c, "open_own")));
        delete c;

        p = later_program(source);
        p.setSandboxManager(no_files());
        printf("restricted, same Program: %y\n", read(p));

        # the failure of its own initializer is the failure of the constant
        p = later_program("const A = f(); int sub f() { check_thread(); next_call(); throw \"FIRST\"; } "
            "auto sub get() { return A; }");
        p.setSandboxManager(no_files());
        printf("restricted, same Program, fails: %y, %d\n", (read(p), read(p)), Calls);

        auto first;
        # restricted code of another Program is not given the error of the initializer
        p = later_program("public const A = f(); int sub f() { check_thread(); next_call(); "
            "throw \"FIRST\", \"text\"; } "
            "auto sub get() { return A; } "
            "Program sub child(string code, int po = 0) { Program c(PO_NEW_STYLE | po); c.parse(code, \"child\"); "
            "return c; }");
        c = p.callFunction("child", child, PO_NO_FILESYSTEM);
        Program open_child = p.callFunction("child", child);
        printf("failed, read by children: %y, %d\n", (read(p), call(c, "go"), call(open_child, "go"), read(p)), Calls);
        delete c;
        delete open_child;

        # also while a parse of the declaring Program is committed; the parse itself reports the error
        Calls = 0;
        p = new Program(PO_NEW_STYLE);
        p.importFunction("next_call");
        try {
            p.parse("const A = f(); const B = by_child(); int sub f() { next_call(); throw \"FIRST\", \"text\"; } "
                "auto sub get() { return A; } auto sub get_b() { return B; } "
                "auto sub by_child() { Program r(PO_NEW_STYLE | PO_NO_FILESYSTEM); r.importFunction(\"get\"); "
                "r.parse(\"auto sub go() { try { return get(); } catch (hash<ExceptionInfo> ex) { "
                "return ex.err; } }\", \"restricted\"); return r.callFunction(\"go\"); }", "code");
            first = "parsed";
        } catch (hash<ExceptionInfo> ex) {
            first = ex.err;
        }
        printf("failed, read by restricted code during the commit: %y, %d\n", (first, read(p), call(p, "get_b")),
            Calls);

        # a function of the declaring Program that restricted code calls: a refusal is not the value of the constant
        p = later_program(source + " code sub getter() { return \\get(); }");
        c = new Program(PO_NEW_STYLE);
        c.importFunction("call_getter");
        c.setSandboxManager(no_files());
        c.parse("auto sub go(code f) { return call_getter(f); }", "reader");
        code f = p.callFunction("getter");
        try {
            first = c.callFunction("go", f);
        } catch (hash<ExceptionInfo> ex) {
            first = ex.err;
        }
        printf("restricted caller of the declaring Program: %y\n", (first, read(p)));

        # nor does it get the error of the initializer, which runs again until other code has read the constant
        string failing = "const A = f();\nint sub f() { check_thread(); next_call(); "
            "on_exit throw \"SECOND\", \"text\", 43; throw \"%s\", \"text\", 42; }\n"
            "auto sub get() { return A; }\ncode sub getter() { return \\get(); }";
        p = later_program(sprintf(failing, "FIRST"));
        f = p.callFunction("getter");
        printf("restricted caller, fails:\n");
        map printf("  %s\n", read_error(f, $1 ? c : NOTHING)), (True, True, False, True, False);
        printf("  %d\n", Calls);

        # an error with the code of one of the thread keeps only the code, and the failure is not kept
        p = later_program(sprintf(failing, "THREAD-CANCELLED"));
        f = p.callFunction("getter");
        printf("restricted caller, code of a thread error:\n");
        map printf("  %s\n", read_error(f, $1 ? c : NOTHING)), (True, False, True);
        printf("  %d\n", Calls);

        # the thread is cancelled while it runs the initializer for restricted code
        p = later_program("const A = f();\nint sub f() { check_thread(); int i = next_call(); "
            "if (i == 1) { started(); wait_release(); } return i; }\n"
            "auto sub get() { return A; }\ncode sub getter() { return \\get(); }");
        f = p.callFunction("getter");
        code reader = sub () { Done.push(read_error(f, c)); };
        int tid = background reader();
        wait_started();
        cancel_thread(tid, "constant initializer test");
        printf("restricted caller, cancelled:\n  %s\n  %y, %d\n", Done.get(60s), read(p), Calls);

        # the same with the request of a cancellation scope around the read, which its owner still recognizes; the
        # argument says nothing else, and another scope does not take the request for its own
        p = later_program("const A = f();\nint sub f() { check_thread(); "
            "if (next_call() == 1) { end_scope(); } return 2; }\n"
            "auto sub get() { return A; }\ncode sub getter() { return \\get(); }");
        f = p.callFunction("getter");
        ReaderScope = new CancellationScope();
        {
            CancellationScope other();
            hash<ExceptionInfo> info;
            try {
                c.callFunction("go", f);
            } catch (hash<ExceptionInfo> ex) {
                info = ex;
            }
            bool own = ReaderScope.isOwn(info);
            bool others = other.isOwn(info);
            ReaderScope.release();
            printf("restricted caller, cancellation scope:\n  %s: %s, own %y, other scope %y, source %y, reason %y, "
                "ID %y, next %y\n  %y, %d\n", info.err, info.desc, own, others, info.arg.source, info.arg.reason,
                info.arg.scope_id, exists info.next, read(p), Calls);
        }

        # the initializer ends the thread and raises an exception as well: the thread ends
        p = later_program("const A = f();\nint sub f() { check_thread(); if (next_call() == 1) { on_exit thread_exit; "
            "throw \"FIRST\"; } return 2; }\nauto sub get() { return A; }\ncode sub getter() { return \\get(); }");
        f = p.callFunction("getter");
        reader = sub () {
            on_exit Done.push("ended");
            Done.push(read_error(f, c));
        };
        background reader();
        printf("restricted caller, thread_exit: %y, %y, %d\n", Done.get(60s), read(p), Calls);

        # a call reference that restricted code created, called by other code
        p = later_program(source + " nothing sub give(Program c) { c.importFunction(\"get\"); }");
        c = new Program(PO_NEW_STYLE);
        p.callFunction("give", c);
        c.setSandboxManager(no_files());
        c.parse("code sub ref() { return \\get(); }", "reader");
        f = c.callFunction("ref");
        try {
            first = f();
        } catch (hash<ExceptionInfo> ex) {
            first = ex.err;
        }
        printf("restricted call reference: %y\n", (first, read(p)));

        # a call reference of the restricted declaring Program: whose restriction it records is not known for certain
        string once = "const A = f(); int sub f() { check_thread(); int i = next_call(); "
            "if (i == 1) { throw \"FIRST\"; } return i; } "
            "auto sub get() { return A; } code sub ref() { return \\get(); }";
        p = later_program(once);
        p.setSandboxManager(no_files());
        f = p.callFunction("ref");
        try {
            first = f();
        } catch (hash<ExceptionInfo> ex) {
            first = ex.err;
        }
        printf("call reference of a restricted Program, fails once: %y, %d\n", (first, read(p)), Calls);

        # constants of a restricted child whose initializers read the constant are not initialized either, until it is:
        # the parse reports that, and the reads run the initializers again
        p = later_program(source);
        c = p.callFunction("child", child, PO_NO_FILESYSTEM | PO_ALLOW_REPARSE);
        try {
            c.parse("const B = own_b(); const D = own_d(); auto sub own_b() { return A; } "
                "auto sub own_d() { return B; } auto sub go_d() { return (D, B); }", "later");
            first = "parsed";
        } catch (hash<ExceptionInfo> ex) {
            first = ex.err;
        }
        printf("nested in a restricted child: %y\n", (first, call(c, "go_d"), read(p), call(c, "go_d")));
        delete c;
    }
    # while the declaring Program is parsed in another thread, a child Program gets the values that are complete, and an
    # error for a constant that has none yet
    {
        Calls = 0;
        Program p(PO_NEW_STYLE);
        map p.importFunction($1), ("next_call", "finished", "wait_release");
        code parse = sub () {
            p.parse("public const E = next_call(); public const X = g(); public const A = next_call(); int sub g() { "
                "Program c(PO_NEW_STYLE); c.parse(\"auto sub go_e() { return E; } auto sub go() { return A; }\", "
                "\"child\"); finished(c); wait_release(); return 1; }", "code");
            Done.push(True);
        };
        background parse();
        Program c = Done.get(60s);
        list<auto> l = (call(c, "go_e"), call(c, "go"));
        Release.push(True);
        Done.get(60s);
        printf("child, declaring Program is parsed: %y, %d\n", l + call(c, "go"), Calls);
        delete c;
    }
    # many first reads without any order between the threads
    {
        int same = 0;
        for (int i = 0; i < 200; ++i) {
            list<auto> l = check_later("const A = f(); hash<auto> sub f() { check_thread(); "
                "return {\"v\": next_call()}; } "
                "auto sub get() { return A; }");
            if (l[0].v > 0 && l[0].v == l[1].v && l[1].v == l[2].v && Calls <= 2) {
                ++same;
            }
        }
        printf("later parse, rounds: %d\n", same);
    }
}

main();
