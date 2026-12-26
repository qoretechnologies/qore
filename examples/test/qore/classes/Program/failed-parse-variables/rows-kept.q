#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# a failed parse takes away what it added and nothing else: the variables of earlier parses, of the parent Program and
# imported ones stay with their values. The optional argument selects a row. Prints one line for each check.

%modern
%disable-all-warnings
%allow-reparse
%no-child-restrictions

const Opt = PO_NEW_STYLE | PO_STRICT_ARGS;
const Bad = "class M { } our M g; our list<M> l; int i_fail = nosuch;";

public our int parent_var = 11;
our int import_var = 21;
class Service { public { int calls = 0; } int call() { return ++calls; } }
our Service service();
our int bad = 0;
*string only = ARGV[0];

sub check(string name, auto expected, auto got) {
    bool ok = expected === got;
    if (!ok) { ++bad; }
    printf("%s, row: %s%s\n", name, ok ? "ok" : "NOT OK: ", ok ? "" : sprintf("expected %y, got %y", expected, got));
}

string sub fails(Program p, string src) {
    try {
        p.parse(src, "failed");
        return "no error";
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}

# a variable of an earlier parse stays, with its value, also when the failed parse declares it again
sub declared_before() {
    Program p(Opt | PO_ALLOW_REPARSE);
    p.parse("class K { public { int k = 7; } } our int x; our K o; sub set() { x = 5; o = new K(); } int sub get() { return x + o.k; }", "first");
    p.callFunction("set");
    check("declared before 1", "PARSE-EXCEPTION", fails(p, "class M { } our M g; our int x; int i_fail = nosuch;"));
    check("declared before 2", 12, p.callFunction("get"));
    check("declared before 3", "PARSE-EXCEPTION", fails(p, "our int x;"));
    check("declared before 4", "PARSE-EXCEPTION", fails(p, "class M { } our M x;"));
    check("declared before 6", "PARSE-EXCEPTION", fails(p, "our string x; our string o;" + Bad));
    check("declared before 7", "PARSE-TYPE-ERROR", fails(p, "sub wrong() { x = 'a string'; }"));
    p.parse("int sub get2() { return x + o.k; } our int y;", "second");
    check("declared before 5", 12, p.callFunction("get2"));
}
# a variable of the parent Program
sub parent() {
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS);
    check("parent 1", "PARSE-EXCEPTION", fails(p, Bad + " our int parent_var;"));
    check("parent 2", "PARSE-EXCEPTION", fails(p, Bad));
    p.parse("int sub get() { return parent_var; } sub set() { parent_var = 12; } our int g;", "second");
    check("parent 3", 11, p.callFunction("get"));
    p.callFunction("set");
    check("parent 4", 12, parent_var);
    parent_var = 11;
}
# an imported variable
sub imported() {
    Program p(Opt);
    p.importGlobalVariable("import_var");
    p.importGlobalVariable("service");
    check("imported 1", "PARSE-EXCEPTION", fails(p, Bad));
    check("imported 2", "PARSE-EXCEPTION", fails(p, "class M { } our M g; our int import_var;"));
    check("imported 5", "PARSE-EXCEPTION", fails(p, "class M { } our M service; our M import_var;" + Bad));
    check("imported 6", "PARSE-EXCEPTION", fails(p, "sub f() { service.call(); import_var = 1; }" + Bad));
    p.parse("int sub get() { return import_var; } int sub serve() { return service.call(); } our string g;", "second");
    check("imported 3", 21, p.callFunction("get"));
    check("imported 4", 21, import_var);
    check("imported 7", 1, p.callFunction("serve"));
    check("imported 8", 1, service.calls);
    service.calls = 0;
}
# code runs in the Program while parses fail in it
sub running() {
    Program p(Opt | PO_ALLOW_REPARSE);
    p.parse("our int x = 0; our bool stop = False; sub init() { x = 3; } int sub value() { return x; } int sub loop(Counter started) { started.dec(); int n = 0; while (!stop) { if (x != 3) { return -1; } ++n; } return 1; } sub end() { stop = True; }", "first");
    p.callFunction("init");
    Counter c(2);
    Counter started(2);
    list<int> results = ();
    Mutex m();
    code run = sub () {
        on_exit c.dec();
        int r = p.callFunction("loop", started);
        AutoLock al(m);
        results += r;
    };
    background run();
    background run();
    started.waitForZero();
    # no code can be parsed in a Program while its code runs
    check("running 1", "PARSE-ERROR", fails(p, Bad));
    p.callFunction("end");
    c.waitForZero();
    check("running 2", (1, 1), results);
    # each parse waits for no other thread: the failed ones and the calls of the other threads alternate
    int wrong = 0;
    int refused = 0;
    Counter c1(2);
    code calls = sub () {
        on_exit c1.dec();
        for (int i = 0; i < 200; ++i) {
            try {
                if (p.callFunction("value") != 3) { ++wrong; }
            } catch (hash<ExceptionInfo> ex) {
                ++refused;
            }
        }
    };
    background calls();
    background calls();
    for (int i = 0; i < 30; ++i) {
        string e = fails(p, Bad);
        if (e !~ /^PARSE-/) { check("running 4", "PARSE-EXCEPTION", e); }
    }
    c1.waitForZero();
    check("running 5", 0, wrong);
    p.parse("int sub good() { return x; } our int g;", "second");
    check("running 3", 3, p.callFunction("good"));
}
# a pending parse that fails leaves nothing: only a commit adds its variables to the Program
sub pending_fails() {
    Program p(Opt);
    string e = "none";
    try { p.parsePending("class M { } our M g; sub bad( {", "one"); } catch (hash<ExceptionInfo> ex) { e = ex.err; }
    check("pending fails 1", "PARSE-EXCEPTION", e);
    p.parse("our int g; int sub good() { g = 4; return g; }", "two");
    check("pending fails 2", 4, p.callFunction("good"));
}
# the commit of a pending parse fails
sub commit_fails() {
    Program p(Opt);
    p.parsePending("class M { } our M g; int i_fail = nosuch;", "one");
    string e = "none";
    try { p.parseCommit(); } catch (hash<ExceptionInfo> ex) { e = ex.err; }
    check("commit fails 1", "PARSE-EXCEPTION", e);
    p.parsePending("our int g; int sub good() { g = 4; return g; }", "two");
    p.parseCommit();
    check("commit fails 2", 4, p.callFunction("good"));
}
# pending parses
sub pending() {
    Program p(Opt);
    p.parsePending("class M { } our M g;", "one");
    p.parsePending("our list<M> l; M sub f() { return new M(); }", "two");
    p.parseRollback();
    p.parsePending("class M { public { int a = 2; } } our M g; int sub good() { g = new M(); return g.a; }", "three");
    p.parseCommit();
    check("pending 1", 2, p.callFunction("good"));
    Program q(Opt);
    q.parsePending("class M { } our M g;", "one");
    q.parsePending("int i_fail = nosuch;", "two");
    string e = "none";
    try { q.parseCommit(); } catch (hash<ExceptionInfo> ex) { e = ex.err; }
    check("pending 2", "PARSE-EXCEPTION", e);
    q.parse("our int g; int sub good() { g = 4; return g; }", "three");
    check("pending 3", 4, q.callFunction("good"));
}
# old-style code: the variable of a closure of a constant, which has no declaration, stays when a later parse fails
sub closure_of_constant() {
    string src = "const C = sub () { $g = $g + 5; }; sub setg() { my code $c = C; $c(); }";
    Program p(PO_ALLOW_REPARSE);
    p.parse(src, "ok");
    p.callFunction("setg");
    check("closure 1", 5, p.getGlobalVars().g);
    check("closure 2", "PARSE-EXCEPTION", fails(p, "sub other() { my int $i = nosuch(); }"));
    p.callFunction("setg");
    check("closure 3", 10, p.getGlobalVars().g);
    check("closure 4", "PARSE-EXCEPTION", fails(p, "class M { constructor() { } } our M $h; sub other() { my int $i = nosuch(); }"));
    p.callFunction("setg");
    check("closure 5", 15, p.getGlobalVars().g);
}
# the same when an expression fails, in a Program that is parsed only once
sub closure_and_expression() {
    Program p(0);
    p.parse("const C = sub () { $g = $g + 5; }; sub setg() { my code $c = C; $c(); }", "ok");
    p.callFunction("setg");
    string e = "none";
    try {
        Expression exp(p, "nosuch()", "exp");
    } catch (hash<ExceptionInfo> ex) {
        e = ex.err;
    }
    check("closure and expression 1", "PARSE-EXCEPTION", e);
    p.callFunction("setg");
    check("closure and expression 2", 10, p.getGlobalVars().g);
}
# code with restrictions that parses twice in a Program of its own
sub restricted() {
    SandboxManager sm();
    sm.setFilesystemDefaultPolicy(False);
    Program p(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES | PO_NO_FILESYSTEM | PO_NO_PROCESS_CONTROL
        | PO_NO_THREAD_CONTROL | PO_NO_EXTERNAL_PROCESS | PO_LOCKDOWN);
    p.setSandboxManager(sm);
    p.parse("list<string> sub twice() { list<string> l = (); Program q(PO_NEW_STYLE); for (int i = 0; i < 2; ++i) { "
        "try { q.parse('class M { } our M g; int i = nosuch;', 'a'); l += 'no error'; } catch (hash<ExceptionInfo> ex) { "
        "l += ex.desc =~ /nosuch/ ? 'nosuch' : ex.err; } } q.parse('int sub good() { return 1; }', 'b'); "
        "l += sprintf('%y', q.callFunction('good')); return l; }", "outer");
    check("restricted 1", ("nosuch", "nosuch", "1"), p.callFunction("twice"));
}
# module files
sub modules() {
    string dir = (ENV.TMPDIR ?? "/tmp") + "/rows-keep-" + getpid();
    Dir d();
    d.chdir((ENV.TMPDIR ?? "/tmp"));
    d.mkdir("rows-keep-" + getpid());
    on_exit { unlink(dir + "/RowsKeepBad.qm"); unlink(dir + "/RowsKeepGood.qm"); rmdir(dir); }
    string head = "%new-style\nmodule NAME { version = \"1.0\"; desc = \"d\"; author = \"a\"; url = \"u\"; license = \"MIT\"; }\n";
    File f();
    f.open2(dir + "/RowsKeepBad.qm", O_CREAT | O_WRONLY | O_TRUNC);
    f.write(replace(head, "NAME", "RowsKeepBad") + "public namespace RowsKeep { public class MM { } public our MM gm; } public class M2 { } public our M2 g2; our int i = nosuch;\n");
    f.open2(dir + "/RowsKeepGood.qm", O_CREAT | O_WRONLY | O_TRUNC);
    f.write(replace(head, "NAME", "RowsKeepGood") + "public namespace RowsKeep { public class MM { public { int v = 6; } } public our MM gm; public sub mk() { gm = new MM(); } }\n");
    f.close();
    Program p(PO_NEW_STYLE);
    for (int i = 0; i < 2; ++i) {
        check("modules 1", True, fails(p, sprintf("%requires %s/RowsKeepBad.qm\nclass M { } our M g;", dir)) =~ /EXCEPTION|ERROR/);
    }
    p.parse(sprintf("%requires %s/RowsKeepGood.qm\nint sub good() { RowsKeep::mk(); return RowsKeep::gm.v; }", dir), "good");
    check("modules 2", 6, p.callFunction("good"));
}

hash<string, code> rows = {"declared before": \declared_before(), "parent": \parent(), "imported": \imported(), "running": \running(), "closure": \closure_of_constant(), "closure and expression": \closure_and_expression(), "pending": \pending(), "pending fails": \pending_fails(), "commit fails": \commit_fails(),
    "restricted": \restricted(), "modules": \modules()};
if (only == "names") {
    map printf("%s\n", $1), keys rows;
    exit(0);
}
foreach string n in (keys rows) {
    if (!only || (n + ", ") == only || n == only) {
        rows{n}();
    }
}
printf("%d bad\n", bad);
