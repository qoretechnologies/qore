# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the SplitHandlerWeakStores-<n>.qtest tests: each runs one part of them (the execution modes of each
# program, the JIT split, the executables made by qcc), so that each takes a short time in a debug build, and together
# they run every case (see addPartCase())

#! A handler stores a local of a large function weakly, and qcc or the JIT split the function into parts
/** A part of a split function that shares a local with the others keeps a copy of its own while it runs; a local that
    the function stores with :=, @= or as the variable of a foreach loop is therefore never shared by the parts.  A
    handler (on_error, on_exit, also one in a handler) runs out of line and stores the local where it is kept, so its
    stores count as well: no part that does not hold the handler shares the local that the handler stores.  The
    handler of handler_unknown has a statement that the walk of its code does not know, so its locals are known only in
    part: no local of the function is shared by the parts then.  One more function (source_shared) has no handler: the
    source of its weak assignment is changed in place in the middle of the function and at its end, and the weak
    reference must see both changes; a part shares the source.

    In the second program, the store is in the expression of find or context, or in the lvalue of a foreach loop over a
    reference, which the JIT leaves to the AST interpreter, so that the store has no IR instruction: the local is
    neither shared by the parts nor kept in one of them.  qcc does not compile such a store, so the second program is
    run in the execution modes and in the JIT split only.

    Each function has 300 statements around the store, so that qcc splits it at its default settings; the JIT splits
    it with a lower threshold.  The output must be that of the AST interpreter in every execution mode, and the trace
    of the split shows for each function that it was split and that w is neither shared by the parts nor kept in one
    of them.
*/
class SplitHandlerWeakStoresBase inherits QUnit::Test {
    public {
        #! the handler of each function of the first program: the local w is stored by it
        const Forms = {
            "assign": "try { on_error { w := o; } thr(x); } catch () { }",
            "opaque": "try { on_error { w @= o; } thr(x); } catch () { }",
            "foreach": "list<auto> l = (); l[0] := o; try { on_error { foreach w in (l) { n += 0; } } thr(x); } "
                "catch () { }",
            "nested": "try { on_error { { on_exit { w := o; } n += 0; } } thr(x); } catch () { }",
            # the walk of the handler's code does not know a break statement: its locals are known only in part
            "unknown": "try { on_error { while (True) { break; } w := o; } thr(x); } catch () { }",
            # an extra form: the map operator is lowered to IR, with a weak store of its own
            "map": "try { on_error { list<auto> r = map (w := o), (1,); } thr(x); } catch () { }",
        };

        #! the handler of each function of the second program: the AST interpreter evaluates the store
        const AstHandlerForms = {
            # the walk of the handler's code does not know a find expression: its locals are known only in part
            "find": "try { on_error { hash<auto> q = {\"a\": (1,)}; auto r = find %a in q where (w := o); } thr(x); } "
                "catch () { }",
            # the walk of the handler's code does not know a context statement: its locals are known only in part
            "context": "try { on_error { hash<auto> q = {\"a\": (1,)}; context (q) where (w := o) { } } thr(x); } "
                "catch () { }",
        };

        #! the stores at the start of the other functions of the second program
        const AstBodyForms = {
            "find": "hash<auto> q = {\"a\": (1,)}; auto r = find %a in q where (w := o);",
            "context": "hash<auto> q = {\"a\": (1,)}; context (q) where (w := o) { }",
            "ref_foreach": "list<auto> l = ((1,),); foreach auto e in (\\l[(w := o) ? 0 : 0]) { }",
        };

        #! the functions that are not split: their handler's locals are known only in part (the walk of a handler's
        #! code knows neither a find expression nor a context statement)
        const NotSplit = {"handler_unknown": True, "ast_handler_find": True, "ast_handler_context": True};

        #! the output of the AST interpreter for the first program
        const Expected = "source 0: 0  {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "assign 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "opaque 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "foreach 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "nested 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "unknown 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "map 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "source 5: 0  {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "assign 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n"
            "opaque 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\"}\n"
            "foreach 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n"
            "nested 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n"
            "unknown 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n"
            "map 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n";

        #! the output of the AST interpreter for the second program
        const AstExpected = "ast_handler_find 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "ast_handler_context 0: 0  {a: 1, t: \"text 1\", z: 1} null\n"
            "ast_body_find 0: 0  m={a: 1, t: \"text 1\", y: 1}"
            " {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "ast_body_context 0: 0  m={a: 1, t: \"text 1\", y: 1}"
            " {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "ast_body_ref_foreach 0: 0  m={a: 1, t: \"text 1\", y: 1}"
            " {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "ast_handler_find 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n"
            "ast_handler_context 5: 0  {a: 1, t: \"text 1\", z: 1} {a: 1, t: \"text 1\", z: 1}\n"
            "ast_body_find 5: 0  m={a: 1, t: \"text 1\", y: 1}"
            " {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "ast_body_context 5: 0  m={a: 1, t: \"text 1\", y: 1}"
            " {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n"
            "ast_body_ref_foreach 5: 0  m={a: 1, t: \"text 1\", y: 1}"
            " {a: 1, t: \"text 1\", y: 1, z: 1} {a: 1, t: \"text 1\", y: 1, z: 1}\n";

        #! the environment of a run in which every function is compiled at its first call and split, with a trace of
        #! the split
        const JitSplitEnv = "QORE_JIT_SYNC_COMPILE=1 QORE_JIT_THRESHOLD=1 QORE_IR_THRESHOLD=1 "
            "QORE_JIT_SPLIT_MIN_INSTS=500 QORE_JIT_SPLIT_TARGET_INSTS=300 QORE_JIT_TIMING=1 QORE_AOT_DEBUG=1";
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        string qore_bin;
        string env;
        TmpDir dir;
        string script;
        string ast_script;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);
        dir = new TmpDir("split-handler-weak-stores-");
        script = dir.path + "/program.q";
        File f();
        f.open2(script, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(program());
        f.close();
        ast_script = dir.path + "/ast-program.q";
        f.open2(ast_script, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(astProgram());
        f.close();

        addPartCase(1, "execution modes: the first program", \modesTest(), 0);
        addPartCase(2, "execution modes: the second program", \modesTest(), 1);
        addPartCase(3, "the JIT split", \jitSplitTest());
        addPartCase(4, "executables", \aotTest());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! runs the first (\a which = 0) or the second program (\a which = 1) in every execution mode
    modesTest(int which) {
        foreach hash<auto> run in (({"script": script, "expected": Expected, "label": ""},
                {"script": ast_script, "expected": AstExpected, "label": "ast stores: "})[which],) {
            foreach string mode in (("ast", "ir", "jit", "tiered")) {
                hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s --exec-mode=%s %s",
                    env, qore_bin, mode, run.script));
                assertEq(0, r.rc, run.label + mode + ": exit status");
                assertEq(run.expected, r.stdout, run.label + mode);
            }
        }
    }

    jitSplitTest() {
        foreach hash<auto> run in ({"script": script, "expected": Expected, "label": "jit", "names": names()},
                {"script": ast_script, "expected": AstExpected, "label": "jit, ast stores", "names": astNames()}) {
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s --exec-mode=jit %s",
                env, qore_bin, run.script), NOTHING, JitSplitEnv);
            assertEq(0, r.rc, run.label + ": exit status");
            assertEq(run.expected, r.stdout, run.label);
            # every line on stderr: the "[JIT] split" lines are part of the trace (r.trace)
            string err = r.stderr_lines.join("\n");
            # the JIT names the function with the suffix that makes the name of its variant unique, or without it; every
            # function that was not split is named in one assertion
            list<auto> not_split = select run.names, !NotSplit{$1}
                && !regex(err, sprintf("\\[JIT\\] split '%s(@[0-9]+_[0-9]+)?' into", $1));
            assertEq((), not_split, run.label + ": the functions that were not split");
            checkTrace(err, run.label, run.names);
        }
    }

    #! the first program in executables made by qcc
    aotTest() {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        foreach string level in (("-O0", "-O3")) {
            string exe = dir.path + "/program" + level;
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s QORE_AOT_DEBUG=1 %s %s "
                "-o %s %s", env, qcc_bin, level, exe, script));
            assertTrue(is_file(exe), level + ": qcc compiles the program: " + r.out);
            checkTrace(r.stderr, "qcc " + level, names());
            r = ExecModeHarness::run_command(sprintf("%s %s", env, exe));
            assertEq(0, r.rc, level + ": exit status");
            assertEq(Expected, r.stdout, "qcc " + level);
            unlink(exe);
        }
    }

    #! checks the trace of the split (QORE_AOT_DEBUG) of each function in \a names
    /** Each function is split, except those in NotSplit, whose handler's locals are known only in part, so that a
        local is refused for that reason; in source_shared, a part shares o; in every other function, no part shares w
        or keeps it as its own, and a region is refused for w
    */
    private checkTrace(string err, string label, list<string> names) {
        foreach string name in (names) {
            string trace = section(err, name);
            string what = sprintf("%s: %s", label, name);
            if (NotSplit{name}) {
                assertTrue(trace.find("local of a handler whose locals are not all known crosses region boundary")
                    >= 0, what + ": a local is refused for the handler");
            } else {
                assertTrue(regex(trace, sprintf("AOT-OUTLINE-FN: '%s' outlined [1-9]", name)), what + " was split");
            }
            if (name == "source_shared") {
                assertTrue(regex(trace, "region \\[[0-9]+\\.\\.[0-9]+\\] shares 'o'"), what + ": a part shares o");
                continue;
            }
            assertFalse(regex(trace, "region \\[[0-9]+\\.\\.[0-9]+\\] (shares|contains) 'w'"),
                what + ": no part shares w or keeps it");
            if (!NotSplit{name}) {
                assertTrue(regex(trace, "AOT-OUTLINE-FN:   region \\[[0-9]+\\.\\.[0-9]+\\]: weak-assigned local "
                    "[^(]*\\('w' "), what + ": a region is refused for w");
            }
        }
    }

    #! returns the lines of the split's trace from each analysis of the function \a name to the next analysis
    private static string section(string err, string name) {
        string trace;
        bool inside = False;
        foreach string line in (err.split("\n")) {
            if (line.find("AOT-OUTLINE-FN: analyzing '") == 0) {
                inside = line.find(sprintf("AOT-OUTLINE-FN: analyzing '%s'", name)) == 0;
            }
            if (inside) {
                trace += line + "\n";
            }
        }
        return trace;
    }

    #! returns the header of the programs
    private static string header() {
        return "%modern
%allow-weak-references
%allow-opaque-references
%disable-all-warnings
our list<auto> kept;
sub others() { kept = (); for (int j = 0; j < 12; ++j) { push kept, {\"a\": j, \"t\": \"text \" + j}; } }
hash<auto> sub mk(int i) { return {\"a\": i, \"t\": \"text \" + i}; }
sub thr(int x) { if (x) { throw \"ERR\", \"x\"; } }
";
    }

    #! returns a function with a handler that stores w
    private static string handlerFunction(string name, string handler) {
        return sprintf("string sub %s(int x) {
    int n = 0; string s = \"\";
    hash<auto> o = mk(1); auto w;
%s    %s
%s    o.z = 1; others();
    return sprintf(\"%%d %%s %%y %%y\", n, s, o, w);
}
", name, fill(1000), handler, fill(3000));
    }

    #! returns a function that stores w at its start; with \a middle_read, it reads w in its middle as well, where a
    #! part of the split function names it
    private static string bodyFunction(string name, string store, *bool middle_read) {
        return sprintf("string sub %s(int x) {
    int n = 0; string s = \"\";
    hash<auto> o = mk(1); auto w;
    %s
%s    o.y = 1;
%s%s    o.z = 1; others();
    return sprintf(\"%%d %%s %%y %%y\", n, s, o, w);
}
", name, store, fill(1000), middle_read ? "    s += sprintf(\" m=%y\", w);\n" : "", fill(3000));
    }

    #! returns the first program
    private static string program() {
        string prog = header();
        foreach hash<auto> form in (Forms.pairIterator()) {
            prog += handlerFunction("handler_" + form.key, form.value);
        }
        prog += bodyFunction("source_shared", "w := o;");
        prog += "foreach int x in (0, 5) {\n    printf(\"source %d: %s\\n\", x, source_shared(x));\n";
        foreach string form in (keys Forms) {
            prog += sprintf("    printf(\"%s %%d: %%s\\n\", x, handler_%s(x));\n", form, form);
        }
        prog += "}\nkept = ();\n";
        return prog;
    }

    #! returns the second program: the AST interpreter evaluates each store
    private static string astProgram() {
        string prog = header();
        foreach hash<auto> form in (AstHandlerForms.pairIterator()) {
            prog += handlerFunction("ast_handler_" + form.key, form.value);
        }
        foreach hash<auto> form in (AstBodyForms.pairIterator()) {
            prog += bodyFunction("ast_body_" + form.key, form.value, True);
        }
        prog += "foreach int x in (0, 5) {\n";
        foreach string name in (astNames()) {
            prog += sprintf("    printf(\"%s %%d: %%s\\n\", x, %s(x));\n", name, name);
        }
        prog += "}\nkept = ();\n";
        return prog;
    }

    #! returns the names of the functions of the first program
    private static list<string> names() {
        return ("source_shared",) + (map "handler_" + $1, keys Forms);
    }

    #! returns the names of the functions of the second program
    private static list<string> astNames() {
        return (map "ast_handler_" + $1, keys AstHandlerForms) + (map "ast_body_" + $1, keys AstBodyForms);
    }

    #! returns 150 statements that change n and s for the values \a base to \a base + 149 of x
    private static string fill(int base) {
        string r;
        for (int i = 0; i < 150; ++i) {
            r += sprintf("    if (x == %d) { n += %d; s += \"f%d\"; }\n", base + i, i, i);
        }
        return r;
    }
}
