#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright 2026 Qore Technologies, s.r.o.
# run by constant-initializer-module-load.qtest in every execution mode

%modern
%no-child-restrictions

%requires reflection

#! the names of the constants whose initializers have run
public class Log {
    public {
        static Queue q();
    }

    static list<string> take() {
        list<string> l = ();
        while (q.size()) {
            l += q.get();
        }
        return l;
    }
}

public sub note(string name) {
    Log::q.push(name);
}

#! the functions of the Programs; the module is in the directory given as the argument of the script
string sub functions() {
    string load = sprintf("load_module('%s/ConstInitMany.qm');", ARGV[0]);
    return "auto sub mk(string name, bool load) { if (load) { " + load + " } note(name); return (name, 1); } "
        "int sub fail() { " + load + " throw 'INIT-ERROR', 'text'; } ";
}

#! the constants of one namespace; an initializer at each position loads a module that adds many constants to it
sub constants() {
    int bad = 0;
    foreach int count in (1, 2, 3, 5, 8, 17) {
        for (int at = 0; at < count; ++at) {
            string src = functions();
            string use = "";
            list<string> expected = ();
            for (int i = 0; i < count; ++i) {
                src += sprintf("const C%d = mk('C%d', %s); ", i, i, i == at ? "True" : "False");
                use += (use ? " + " : "") + sprintf("C%d[1]", i);
                expected += "C" + i;
            }
            Program p(PO_NEW_STYLE);
            p.parse(src + "int sub sum() { return " + use + "; }", "src");
            if (Log::take() != expected || p.callFunction("sum") != count) {
                ++bad;
            }
            if (Log::take()) {
                ++bad;
            }
        }
    }
    printf("constants: %d wrong\n", bad);
}

#! namespaces with one constant each; the initializer at each position loads a module that adds many namespaces
sub namespaces() {
    int bad = 0;
    for (int at = 0; at < 24; ++at) {
        string src = functions();
        hash<string, bool> expected = {};
        for (int i = 0; i < 24; ++i) {
            src += sprintf("namespace Own%d { const C = mk('N%d', %s); } ", i, i, i == at ? "True" : "False");
            expected{"N" + i} = True;
        }
        Program p(PO_NEW_STYLE);
        p.parse(src, "src");
        list<string> l = Log::take();
        if (l.size() != 24 || (map True, l, !expected{$1})) {
            ++bad;
        }
    }
    printf("namespaces: %d wrong\n", bad);
}

#! the initializer at each position loads modules whose initialization fails and one that can be loaded
sub failedLoads() {
    int bad = 0;
    string load = "";
    foreach string m in ("ConstInitFails", "ConstInitMany", "ConstInitFails2") {
        load += sprintf("try { load_module('%s/%s.qm'); } catch (hash<ExceptionInfo> ex) { note('failed load'); } ", ARGV[0], m);
    }
    for (int at = 0; at < 12; ++at) {
        string src = "auto sub mk(string name, bool load) { if (load) { " + load + " } note(name); return (name, 1); } ";
        for (int i = 0; i < 12; ++i) {
            src += sprintf("namespace Own%d { const C = mk('N%d', %s); } const C%d = mk('C%d', False); ", i, i,
                i == at ? "True" : "False", i, i);
        }
        Program p(PO_NEW_STYLE);
        p.parse(src, "src");
        hash<string, int> n = {};
        map n{$1} += 1, Log::take();
        if (n.size() != 25 || n."failed load" != 2 || (map True, n.pairIterator(), $1.key != "failed load"
            && $1.value != 1)) {
            ++bad;
        }
    }
    printf("failed loads: %d wrong\n", bad);
}

#! the constants of the module that are computed have their values in the Program whose initializer loads the module
sub computed() {
    Program p(PO_NEW_STYLE);
    p.parse("%requires reflection\nconst A = load(); const B = get_random_bytes(2).size(); int sub load() { load_module('"
        + ARGV[0] + "/ConstInitComputed.qm'); return 1; } auto sub get(string n) { return "
        "Reflection::Constant::forName(n).getValue(); } auto sub getMember() { return get('ComputedObject').v; }", "src");
    printf("computed: %y, object %y\n", (map p.callFunction("get", $1), ("Computed", "ComputedList", "ComputedNs::V",
        "ComputedRef", "A", "B")), p.callFunction("getMember"));
}

#! the Program whose initializers call moreCode() and undoCode(); set only by reparse()
class Reparse {
    public {
        static *Program p;
        static list<string> steps = ();
        static int count = 0;
        static bool undone = False;
    }
}

#! parses other code into the Program that is being initialized; the initializers of this code have names of their own
sub moreCode(*string step, *int code) {
    int n = code ?? ++Reparse::count;
    int run = ++Reparse::count;
    string src = "";
    for (int i = 0; i < 200; ++i) {
        src += sprintf("const X%d_%d = mk('x%d_%d'); namespace XN%d_%d { const V = mk('v%d_%d'); } ", n, i, run, i, n, i, run, i);
    }
    for (int i = 0; i < 12; ++i) {
        src += sprintf("namespace Own%d { const X%d = mk('ox%d_%d'); const Y%d = mk('oy%d_%d'); } ", i, n, run, i, n, run, i);
    }
    try {
        switch (step ?? Reparse::steps[0]) {
            case "bad": src += "const Y = nosuch;";
            case "good": Reparse::p.parse(src, "more" + run); break;
            default: Reparse::p.parsePending(src, "more" + run); break;
        }
    } catch (hash<ExceptionInfo> ex) {
        note(ex.err);
    }
    if (!step && Reparse::steps[0] == "bad" && Reparse::steps[1]) {
        moreCode("good");
    }
}

#! rolls a pending parse back once, and can parse other code then: with new names, or with the names of the code before
sub undoCode() {
    if (Reparse::undone) {
        return;
    }
    Reparse::undone = True;
    int n = Reparse::count - 1;
    Reparse::p.parseRollback();
    switch (Reparse::steps[1]) {
        case "new": moreCode("good"); break;
        case "same names": moreCode("good", n); break;
        case "pending": moreCode("pending"); break;
    }
}

#! with PO_ALLOW_REPARSE, the initializers of a Program can parse other code into it, also code that fails, and can roll
#! back what another initializer has parsed: the initializers of the Program run once each, and none runs twice
sub reparse() {
    foreach list<string> steps in ((("good",), ("bad",), ("bad", "good"), ("pending",), ("pending", "new"),
        ("pending", "same names"), ("pending", "pending"))) {
        Reparse::steps = steps;
        Reparse::undone = False;
        Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE);
        Reparse::p = p;
        on_exit Reparse::p = NOTHING;
        map p.importFunction($1), ("moreCode", "undoCode");
        string src = "auto sub mk(string name) { note(name); return (name, 1); } auto sub more(string name) { moreCode(); "
            "return mk(name); } auto sub undo(string name) { undoCode(); return mk(name); } ";
        for (int i = 0; i < 12; ++i) {
            src += sprintf("namespace Own%d { const C = %s('N%d'); const D = mk('D%d'); } const C%d = %s('C%d'); ", i,
                steps[0] == "pending" ? "undo" : "mk", i, i, i, i == 4 ? "more" : "mk", i);
        }
        p.parse(src, "src");
        hash<string, int> n = {};
        map n{$1} += 1, Log::take();
        printf("reparse %y: %d wrong, %d twice\n", steps, elements (map $1, 0 .. 11, n{"C" + $1} != 1
            || n{"N" + $1} != 1 || n{"D" + $1} != 1), elements (map $1, n.pairIterator(), $1.value > 1
            && $1.key != "PARSE-EXCEPTION"));
        if (steps[1] == "pending") {
            p.parseRollback();
        }
    }
}

#! drops the last reference to the Program that is being initialized, or deletes the Program
sub dropProgram(bool del) {
    if (del) {
        delete Reparse::p;
    } else {
        remove Reparse::p;
    }
}

#! an initializer can drop or delete its Program: the others run all the same, and the objects of the constants are
#! destroyed once each, after the initialization
sub dropped() {
    foreach bool del in (False, True) {
        Reparse::p = new Program(PO_NEW_STYLE);
        Reparse::p.importFunction("dropProgram");
        string src = "class O { public { string n; } constructor(string name) { n = name; note('+'); } destructor() { "
            "note('-'); } } O sub mk(string name) { return new O(name); } O sub drop(string name, bool del) { "
            "dropProgram(del); return mk(name); } ";
        for (int i = 0; i < 6; ++i) {
            src += sprintf("const C%d = %s; namespace N%d { const D = mk('D%d'); } ", i,
                i == 2 ? sprintf("drop('C%d', %y)", i, del) : sprintf("mk('C%d')", i), i, i);
        }
        Reparse::p.parse(src, "src");
        remove Reparse::p;
        printf("%s: %s\n", del ? "deleted" : "dropped", Log::take().join(""));
    }
}

#! leaves a parse pending that adds constants to the namespace of the constant that is being initialized
sub pendingCode() {
    Reparse::p.parsePending("namespace Own { public const X1 = 1; public const X2 = 1; public const X3 = 1; }", "more");
}

#! constants that a rollback removes after the initialization are not counted as initialized any more: the initializer of
#! a constant that is added later runs once, when it is first read; the commit of a child Program does not run it
sub count() {
    Program p(PO_NEW_STYLE | PO_ALLOW_REPARSE | PO_NO_CHILD_PO_RESTRICTIONS);
    Reparse::p = p;
    on_exit Reparse::p = NOTHING;
    p.importFunction("pendingCode");
    p.parse("public auto sub mk(string n) { note(n); return (n, 1); } auto sub more() { pendingCode(); return mk('C'); } "
        "public namespace Own { public const C = more(); } sub child() { Program c(PO_NEW_STYLE); "
        "c.parse('const K = 1;', 'child'); }", "src");
    p.parseRollback();
    p.parse("public namespace Own { public const Z = mk('Z'); } auto sub getZ() { return Own::Z; }", "later");
    p.callFunction("child");
    list<string> log = Log::take();
    printf("count, before the read: %y\n", log);
    printf("read: %y, %y\n", p.callFunction("getZ"), p.callFunction("getZ"));
    log += Log::take();
    printf("count: %y\n", log);
}

#! an initializer that fails after the module was loaded, and one that fails after it
sub failures() {
    foreach string src in (
        "const A = mk('A', True); const B = fail(); const C = mk('C', False);",
        "const A = fail(); const B = mk('B', False);",
    ) {
        Program p(PO_NEW_STYLE);
        try {
            p.parse(functions() + src, "src");
            printf("no error\n");
        } catch (hash<ExceptionInfo> ex) {
            printf("%s: %s; run: %y\n", ex.err, ex.desc, Log::take());
        }
    }
}

constants();
namespaces();
failedLoads();
computed();
reparse();
count();
dropped();
failures();
