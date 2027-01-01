# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the JITFunctionSplit-<n>.qtest tests: each runs one part of them, so that each takes a short time, and
# together they run every case (see addPartCase())

#! The split of a large function into bounded LLVM functions before its JIT compilation (qore#6379)
/** LLVM's code generation costs more than linearly in the size of one LLVM function, so a function of at least
    QORE_JIT_SPLIT_MIN_INSTS IR instructions is compiled as a coordinator that calls helpers of about
    QORE_JIT_SPLIT_TARGET_INSTS IR instructions each, with the outliner of qcc (qore_jit_split_function()).  The cases
    check that:
    - the largest LLVM function of a split function is bounded while the function grows, and the number of the
      functions grows with it (the trace of QORE_JIT_TIMING);
    - a function over the default threshold gives the results of the AST in every execution mode;
    - with the split forced on every function, exceptions through handlers and the call stack, try/catch/rethrow,
      early returns with the order of destructors, loops, closures, references and the locals that the parts share
      give the output of the AST; an exception in the body of a functional operator that reads its implicit
      arguments in a try block of a helper releases the current element before the operator's partial result, as
      without the split; a loop in a helper is cancelled; a debugger that attaches in a split function gets
      the steps of the statements of its helpers;
    - negative: a function over QORE_JIT_MAX_SPLIT_IR_INSTRUCTIONS, or with the split disabled, is not split;
    - the coordinator of a split function stays bounded while the function grows: the calls of its helpers use the
      table-driven release and reload of the locals that they share (qore#7994);
    - a function under the IR budget whose whole native code is over QORE_JIT_MAX_LLVM_INSTRUCTIONS is split at its
      next promotion attempt and runs natively; when its split is over the budget too, it stays on the IR tier after
      exactly one retry; with the split disabled it is not retried (qore#7994).
*/
class JITFunctionSplitBase inherits QUnit::Test {
    public {
        #! the catch blocks of the functions of testBoundedFunctions()
        const Blocks = (50, 100, 200);

        #! the largest LLVM function of the split functions of testBoundedFunctions()
        /** about 28000-35000 LLVM instructions with helpers of 1500 IR instructions; the function with 200 catch blocks
            had 272000 in one function without the split
        */
        const MaxFunction = 60000;

        #! the largest ratio of the size of the module of the function with 200 catch blocks and of the one with 100
        /** linear growth: about 1.87 */
        const MaxModuleRatio = 2.3;

        #! the largest growth of the coordinator from the function with 100 catch blocks to the one with 200 (LLVM
        #! instructions)
        /** about 200 with the table-driven release and reload of the locals that the helpers share; 7265 when each call
            of a helper released and reloaded them inline, which kept the coordinator of a function of 2000 catch blocks
            over QORE_JIT_MAX_LLVM_INSTRUCTIONS (qore#7994)
        */
        const MaxCoordinatorGrowth = 2000;

        #! the catch blocks of the function of the tests of the LLVM budget: 8125 IR instructions, under the IR budget
        const LlvmBudgetBlocks = 90;

        #! the LLVM budget of testLlvmBudget(): the whole function has about 103400 LLVM instructions, and the compile
        #! cost of its split is the one of a function of about 69400 (qore#8296); the budget is in the middle, so that
        #! the test does not depend on small changes of the native code
        const LlvmBudgetSplit = 85000;

        #! the LLVM budget of testLlvmBudgetSplitFails(): under the largest function of the split
        const LlvmBudgetTooSmall = 15000;

        #! the trace of a split: the function, its functions, the largest of them and the module (LLVM instructions)
        const SplitPattern = "^\\[JIT\\] split '([^'@]+)@[^']*' into ([0-9]+) functions \\(largest ([0-9]+) LLVM "
            "instructions; coordinator ([0-9]+); module ([0-9]+)\\)$";

        #! the environment that forces the split of every function into parts of a few statements
        const ForcedSplit = "QORE_JIT_SPLIT_MIN_INSTS=1 QORE_JIT_SPLIT_TARGET_INSTS=20";

        #! the environment that forces the split of every function into parts that hold a whole try statement with a
        #! functional operator in its try block
        const ForcedSplitTry = "QORE_JIT_SPLIT_MIN_INSTS=1 QORE_JIT_SPLIT_TARGET_INSTS=40";
    }

    private {
        string qore_bin;

        #! the part of the cases that this test runs (see addPartCase())
        int part;

        #! the directory of the child scripts
        string dir;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        dir = get_script_dir() + DirSep + "JITFunctionSplit" + DirSep;
        addPartCase(1, "the largest LLVM function of a split function is bounded", \testBoundedFunctions());
        addPartCase(1, "a function over the threshold gives the results of the AST in every mode", \testDefaultModes());
        addPartCase(1, "no part of a split is counted with more than its reference size", \testSplitPartBounds());
        addPartCase(2, "split functions give the output of the AST", \testSemantics());
        addPartCase(1, "an exception in a functional operator's body in a helper releases the element first",
            \testImplicitArgs());
        addPartCase(2, "a loop in a helper is cancelled", \testCancel());
        addPartCase(2, "a debugger gets the steps of the helpers", \testDebugger());
        addPartCase(2, "negative: a function is not split over the limit, with the split disabled, or under the IR "
            "budget", \testNotSplit());
        addPartCase(2, "a function over the handler budget is split and compiled", \testHandlerBudget());
        addPartCase(2, "a function that is split is no callee of a batch", \testBatchCallee());
        addPartCase(3, "a function whose whole native code is over the LLVM budget is split and runs natively",
            \testLlvmBudget());
        addPartCase(3, "a function clearly over the LLVM budget is split on its first promotion without a wasted "
            "whole lowering", \testLlvmBudgetPreSplit());
        addPartCase(3, "a function whose split is over the LLVM budget too stays on the IR tier without retrying",
            \testLlvmBudgetSplitFails());
        addPartCase(3, "a split is refused as soon as the parts lowered so far are over the LLVM budget",
            \testSplitRefusedEarly());
        addPartCase(3, "negative: a function over the LLVM budget is not retried with the split disabled",
            \testLlvmBudgetNoSplit());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Builds a function with \a locals locals and \a blocks try statements, some of which return early (qore#6409)
    private string getCode(int locals, int blocks, int calls) {
        string code = "%modern

int sub may_throw(int i) { if (i < 0) { throw \"NEG\", \"negative\"; } return i + 1; }
string sub fmt(int i, string s) { return sprintf(\"%s%d\", s, i); }

int sub big(int n) {
";
        for (int i = 0; i < locals; ++i) {
            switch (i % 4) {
                case 0: code += sprintf("    int i%d = n + %d;\n", i, i); break;
                case 1: code += sprintf("    string s%d = \"v%d\";\n", i, i); break;
                case 2: code += sprintf("    list<int> l%d = (%d, 2, 3);\n", i, i); break;
                default: code += sprintf("    hash<string, int> h%d = {\"k\": %d};\n", i, i);
            }
        }
        for (int b = 0; b < blocks; ++b) {
            int ii = (b * 4) % locals;
            ii -= ii % 4;
            int si = ii + 1 < locals ? ii + 1 : 1;
            int li = ii + 2 < locals ? ii + 2 : 2;
            int hi = ii + 3 < locals ? ii + 3 : 3;
            code += "    try {\n";
            code += sprintf("        i%d = may_throw(i%d - %d);\n", ii, ii, b % 7 == 3 ? 1000 : 0);
            code += sprintf("        s%d = fmt(i%d, s%d);\n", si, ii, si);
            code += sprintf("        l%d += i%d;\n", li, ii);
            code += sprintf("        h%d.k += i%d;\n", hi, ii);
            code += "    } catch (hash<ExceptionInfo> ex) {\n";
            code += sprintf("        s%d += ex.err;\n", si);
            code += sprintf("        i%d = 0;\n", ii);
            code += "    }\n";
            if (b % 5 == 4) {
                code += sprintf("    if (i%d > 1000000) { return i%d; }\n", ii, ii);
            }
        }
        code += "    int r = 0;\n";
        for (int i = 0; i < locals; ++i) {
            switch (i % 4) {
                case 0: code += sprintf("    r += i%d;\n", i); break;
                case 1: code += sprintf("    r += s%d.size();\n", i); break;
                case 2: code += sprintf("    r += l%d.size();\n", i); break;
                default: code += sprintf("    r += h%d.k;\n", i);
            }
        }
        code += sprintf("    return r;
}

int t = 0;
for (int c = 0; c < %d; ++c) {
    t += big(c);
}
printf(\"rv:%%d\\n\", t);
", calls);
        return code;
    }

    #! runs a script in an execution mode with the environment \a env and returns the result with its trace
    /** @param path the script
        @param mode the execution mode
        @param env the environment of the run
        @param check the native compilation required if not the default one: native code with jit and tiered, and none
        with ast and ir
    */
    private hash<ExecModeHarness::ModeRunResult> runScript(string path, string mode, *string env,
            *ExecModeHarness::NativeCheck check) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s --enable-debug "
            "--exec-mode=%s %s", qore_bin, mode, path), NOTHING, ExecModeHarness::TraceEnv + (env ? " " + env : ""));
        ExecModeHarness::check_loader_warnings(r);
        assertEq(0, r.rc, sprintf("%s (%s): exit status: %s", basename(path), mode, r.out));
        ExecModeHarness::check_native(r, check);
        return r;
    }

    #! writes the code to a file of the test and returns its path
    private string write(TmpDir tmp, string name, string code) {
        string path = tmp.path + DirSep + name;
        File f();
        f.open2(path, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(code);
        f.close();
        return path;
    }

    #! returns the functions of the split of the function \a name in the trace: the number of functions, the largest
    #! function and the module, in LLVM instructions; no value if it was not split
    private *hash<auto> getSplit(list<string> trace, string name) {
        foreach string line in (trace) {
            *list<*string> m = regex_extract(line, SplitPattern);
            if (m && m[0] == name) {
                return {"functions": m[1].toInt(), "largest": m[2].toInt(), "coordinator": m[3].toInt(),
                    "module": m[4].toInt()};
            }
        }
    }

    #! the largest LLVM function stays bounded while the function grows, and the functions grow with it
    testBoundedFunctions() {
        TmpDir tmp("qore-jit-split-");
        list<hash<auto>> splits = ();
        foreach int blocks in (Blocks) {
            string path = write(tmp, sprintf("big-%d.qr", blocks), getCode(100, blocks, 3));
            # the functions under the default threshold (the IR budget) are split too, as the split's shape is checked
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_JIT_SPLIT_MIN_INSTS=3000");
            *hash<auto> split = getSplit(r.trace, "big");
            assertTrue(exists split, sprintf("%d catch blocks: the function is split: %s", blocks,
                r.trace.join("\n")));
            if (!split) {
                return;
            }
            assertTrue(split.largest <= MaxFunction, sprintf("%d catch blocks: the largest function has %d LLVM "
                "instructions (at most %d)", blocks, split.largest, MaxFunction));
            splits += split + {"blocks": blocks};
        }
        for (int i = 1; i < splits.size(); ++i) {
            assertTrue(splits[i].functions > splits[i - 1].functions, sprintf("%d catch blocks: %d functions, more "
                "than %d with %d", splits[i].blocks, splits[i].functions, splits[i - 1].functions,
                splits[i - 1].blocks));
        }
        float ratio = float(splits[2].module) / splits[1].module;
        assertTrue(ratio <= MaxModuleRatio, sprintf("the module grows by %0.2f when the catch blocks double (at most "
            "%0.2f): %d -> %d", ratio, MaxModuleRatio, splits[1].module, splits[2].module));
        # the coordinator does not grow with the calls of its helpers (qore#7994)
        int growth = splits[2].coordinator - splits[1].coordinator;
        assertTrue(growth <= MaxCoordinatorGrowth, sprintf("the coordinator grows by %d LLVM instructions when the "
            "catch blocks double (at most %d): %d -> %d", growth, MaxCoordinatorGrowth, splits[1].coordinator,
            splits[2].coordinator));
    }

    #! the lines of the trace about the function \a name that match \a pattern (after the name)
    private list<string> traceLines(list<string> trace, string name, string pattern) {
        return select trace, regex($1, "'" + name + "@[^']*'" + pattern);
    }

    #! a function under the IR budget whose whole native code is over the LLVM budget is split at its next promotion
    #! attempt, and runs natively, in jit and tiered mode (qore#7994)
    testLlvmBudget() {
        TmpDir tmp("qore-jit-split-");
        # under the IR budget: not split before its native code is lowered
        string path = write(tmp, "llvm-budget.qr", getCode(100, LlvmBudgetBlocks, 30));
        string ast = runScript(path, "ast").out;
        foreach string mode in (("jit", "tiered")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, mode, "QORE_JIT_MAX_LLVM_INSTRUCTIONS="
                + LlvmBudgetSplit);
            string trace = r.trace.join("\n");
            assertEq(ast, r.out, mode + ": results");
            assertEq(1, traceLines(r.trace, "big", " is over the LLVM budget whole").size(), mode + ": released for "
                "a split once: " + trace);
            assertEq(1, traceLines(r.trace, "big", " \\([0-9]+ IR instructions; over the LLVM budget whole\\)$")
                .size(), mode + ": split at the next attempt: " + trace);
            assertTrue(exists getSplit(r.trace, "big"), mode + ": the function is split: " + trace);
            assertEq(1, traceLines(r.trace, "big", " and promoted to JIT tier").size(), mode + ": the split function "
                "runs natively: " + trace);
            assertEq(2, traceLines(r.trace, "big", " on background thread").size(), mode + ": compiled twice: "
                + trace);
        }
    }

    #! a function clearly over the default LLVM budget is split directly on its first promotion without a wasted
    #! whole-function lowering, while a smaller function that fits is not falsely split (qore#10101)
    testLlvmBudgetPreSplit() {
        TmpDir tmp("qore-jit-split-");
        code make_loop_fn = string sub (int n) {
            string code = "%modern\nclass Big {\n    int run(list<hash<auto>> l) {\n        int t = 0;\n";
            for (int i = 0; i < n; ++i) {
                code += sprintf("        foreach hash<auto> h in (l) { if (h.a > %d) { t += h.b + %d; } "
                    "else if (h.c == \"x%d\") { t -= 1; } }\n", i, i, i);
            }
            code += "        return t;\n    }\n}\n"
                "list<hash<auto>> l = map (\"a\": $1 % 50, \"b\": $1, \"c\": \"x\" + ($1 % 7)), xrange(20);\n"
                "Big b(); int total = 0; for (int i = 0; i < 3; ++i) { total += b.run(l); }\n"
                "printf(\"total=%d\\n\", total);\n";
            return code;
        };

        # 120 loops: under the IR budget (6727 IR insts), over the default 112000 LLVM budget (~156024 effective) ->
        # split directly on the first promotion (compiled once, no wasted whole attempt)
        string over_path = write(tmp, "pre-split-120.qr", make_loop_fn(120));
        string over_ast = runScript(over_path, "ast").out;
        foreach string mode in (("jit", "tiered")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(over_path, mode);
            string trace = r.trace.join("\n");
            assertEq(over_ast, r.out, mode + " (120 loops): results");
            assertEq((), traceLines(r.trace, "run", " is over the LLVM budget whole"),
                mode + " (120 loops): no wasted whole attempt: " + trace);
            assertEq(1, traceLines(r.trace, "run", " \\([0-9]+ IR instructions; estimated over the LLVM budget\\)$")
                .size(), mode + " (120 loops): split directly from pre-lowering estimate: " + trace);
            assertTrue(exists getSplit(r.trace, "run"), mode + " (120 loops): split: " + trace);
            assertEq(1, traceLines(r.trace, "run", " on background thread").size(),
                mode + " (120 loops): compiled once: " + trace);
            assertEq(1, traceLines(r.trace, "run", " and promoted to JIT tier").size(),
                mode + " (120 loops): promoted to JIT tier: " + trace);
        }

        # Negative: with QORE_JIT_MAX_LLVM_INSTRUCTIONS=0 (no LLVM budget), 120 loops is not pre-split
        {
            hash<ExecModeHarness::ModeRunResult> r = runScript(over_path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS=0");
            string trace = r.trace.join("\n");
            assertEq(over_ast, r.out, "no-budget (120 loops): results");
            assertEq((), traceLines(r.trace, "run", "estimated over the LLVM budget"),
                "no-budget (120 loops): not pre-split: " + trace);
            assertFalse(exists getSplit(r.trace, "run"), "no-budget (120 loops): compiled whole: " + trace);
            assertEq(1, traceLines(r.trace, "run", " on background thread").size(),
                "no-budget (120 loops): compiled once: " + trace);
        }

        # Negative: 80 loops fits the default 112000 budget (~98624 effective) -> must NOT be falsely split
        string fit_path = write(tmp, "pre-split-80.qr", make_loop_fn(80));
        string fit_ast = runScript(fit_path, "ast").out;
        {
            hash<ExecModeHarness::ModeRunResult> r = runScript(fit_path, "tiered");
            string trace = r.trace.join("\n");
            assertEq(fit_ast, r.out, "80 loops: results");
            assertEq((), traceLines(r.trace, "run", "estimated over the LLVM budget"),
                "80 loops: not pre-split: " + trace);
            assertFalse(exists getSplit(r.trace, "run"), "80 loops: compiled whole: " + trace);
            assertEq(1, traceLines(r.trace, "run", " on background thread").size(),
                "80 loops: compiled once: " + trace);
            assertEq(1, traceLines(r.trace, "run", " and promoted to JIT tier").size(),
                "80 loops: promoted to JIT tier: " + trace);
        }
    }

    #! a function whose split is over the LLVM budget too stays on the IR tier without retrying, though it is
    #! called many times (qore#7994, qore#10101)
    testLlvmBudgetSplitFails() {
        TmpDir tmp("qore-jit-split-");
        string path = write(tmp, "llvm-budget-fails.qr", getCode(100, LlvmBudgetBlocks, 30));
        string ast = runScript(path, "ast").out;
        foreach string mode in (("jit", "tiered")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, mode, "QORE_JIT_MAX_LLVM_INSTRUCTIONS="
                + LlvmBudgetTooSmall);
            string trace = r.trace.join("\n");
            assertEq(ast, r.out, mode + ": results");
            # clearly over 15000 before lowering: split directly on the first promotion (no wasted whole compile)
            assertEq((), traceLines(r.trace, "big", " is over the LLVM budget whole"), mode + ": no wasted whole "
                "compile: " + trace);
            assertEq(1, traceLines(r.trace, "big", " \\([0-9]+ IR instructions; estimated over the LLVM budget\\)$")
                .size(), mode + ": split directly once: " + trace);
            assertEq(1, traceLines(r.trace, "big", " on background thread").size(), mode + ": compiled once, not "
                "again: " + trace);
            assertEq((), traceLines(r.trace, "big", " and promoted to JIT tier"), mode + ": not promoted");
            assertEq(1, (select r.trace, regex($1, "^\\[JIT\\] skipped native compilation of 'big@[^']*' "
                "\\(LLVM budget exceeded; (?:at least )?[0-9]+ LLVM instructions in its split; ")).size(), mode
                + ": the split is over the budget: " + trace);
        }
    }

    #! a split whose first parts are over the LLVM budget is refused without the lowering of its other parts and
    #! without a lowering in the size reference mode, and the decision is the one of the whole split (qore#10101)
    testSplitRefusedEarly() {
        TmpDir tmp("qore-jit-split-");
        string path = write(tmp, "split-refused-early.qr", getPlainCode(1500));
        string ast = runScript(path, "ast").out;
        # the size of the whole split: the check of the sizes lowers everything in both modes; no function is within a
        # budget of 1, so nothing is compiled to native code
        hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS=1 "
            "QORE_JIT_CHECK_SIZE_REFERENCE=1", ExecModeHarness::NativeCheck::None);
        *hash<auto> whole = getRefused(r.trace);
        assertEq(False, whole.lower_bound, "the whole size is exact: " + r.trace.join("\n"));
        int size = whole.size ?? 0;
        assertGt(0, size, "the whole size is reported");
        assertEq(ast, r.out, "results with the whole size");

        # a quarter of it: refused on the way
        r = runScript(path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS=" + (size / 4));
        string trace = r.trace.join("\n");
        *hash<auto> early = getRefused(r.trace);
        assertEq(True, early.lower_bound, "refused with a lower bound: " + trace);
        assertGt(size / 4, early.size ?? 0, "the lower bound is over the budget");
        assertTrue((early.size ?? 0) <= size, "the lower bound is not over the size of the whole split");
        assertGt(0, early.done ?? 0, "the parts lowered are reported: " + trace);
        assertGt(early.done ?? 0, early.functions ?? 0, "parts are left that were not lowered: " + trace);
        assertEq((), (select r.trace, $1 =~ /size reference lowering of 'big@/), "no reference lowering: " + trace);
        assertEq((), traceLines(r.trace, "big", " and promoted to JIT tier"), "not promoted");
        assertEq(ast, r.out, "results when it is refused on the way");

        # the boundary stays that of the whole split: one under its size it is refused, at its size it compiles
        r = runScript(path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS=" + (size - 1));
        assertEq((), traceLines(r.trace, "big", " and promoted to JIT tier"), "refused one under its size");
        assertEq(ast, r.out, "results one under its size");
        r = runScript(path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS=" + size);
        assertEq(1, traceLines(r.trace, "big", " and promoted to JIT tier").size(), "compiled at its size: "
            + r.trace.join("\n"));
        assertEq(ast, r.out, "results compiled at its size");
    }

    #! no part of a split is counted with more than its size in the size reference mode, also when the cleanup tables
    #! add code to it: then the early refusal decides as the check of the whole split (qore#10101)
    testSplitPartBounds() {
        TmpDir tmp("qore-jit-split-");
        # the counters of the stats lines of the parts over all runs: the temporaries that the PHI operand budget left
        # to the calls, and the calls that a flag guards
        int cut = 0;
        int flagged = 0;
        foreach hash<auto> shape in (({"name": "plain", "code": getPlainCode(400)},
                {"name": "blocks", "code": getBlockCode(20)}, {"name": "choice", "code": getChoiceCode(160)})) {
            string path = write(tmp, "split-part-bounds-" + shape.name + ".qr", shape.code);
            string ast = runScript(path, "ast").out;
            # the default limits, and small ones of the PHI operands at the exits, which leave releases to the tables in
            # functions with few temporaries and locals as well
            foreach string limits in (("", " QORE_JIT_EXIT_CLEANUP_PHI_INPUTS=2000",
                    " QORE_JIT_EXIT_CLEANUP_PHI_INPUTS=50",
                    " QORE_JIT_EXIT_CLEANUP_PHI_INPUTS=50 QORE_JIT_CLEANUP_PHI_BUDGET=1")) {
                hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_IR_OPT_STATS=1 "
                    "QORE_JIT_CHECK_SIZE_REFERENCE=1 QORE_JIT_SPLIT_MIN_INSTS=500 QORE_JIT_SPLIT_TARGET_INSTS=300"
                    + limits, ExecModeHarness::NativeCheck::None);
                string label = shape.name + limits;
                assertEq(ast, r.stdout, label + ": results");
                *list<*string> m;
                foreach string line in (r.stderr_lines) {
                    if (!m) {
                        m = regex_extract(line, "^\\[JIT\\] split part check of 'big@[^']*': ([0-9]+) parts "
                            "counted, ([0-9]+) over their reference size$");
                    }
                    if (line =~ /^IR-OPT-LLVM: temp-exit-.* function=big@[^ ]*_outline_/) {
                        cut += (line =~ x/ cut=([0-9]+)/)[0].toInt();
                        flagged += (line =~ x/ flagged=([0-9]+)/)[0].toInt();
                    }
                }
                assertGt(0, m[0].toInt(), label + ": parts are counted: " + r.trace.join("\n"));
                assertEq("0", m[1], label + ": no part is over its reference size");
                if (shape.name == "blocks" && !limits) {
                    foreach string table in (("array-exit-cleanup", "array-iterator-cleanup")) {
                        assertGt(0, (select r.stderr_lines, $1 =~ /^IR-OPT-LLVM: .* function=big@[^ ]*_outline_/
                            && $1.find(" " + table + " ") >= 0).size(), label + ": parts have the table " + table);
                    }
                }
            }
        }
        assertGt(0, cut, "parts have temporaries that the calls release");
        assertGt(0, flagged, "parts have calls that a flag guards");
    }

    #! returns a script whose function big() has operators with temporaries in one of two branches, so that the calls
    #! that release the temporaries of the parts of its split are guarded by a flag
    private static string getChoiceCode(int stmts) {
        string code = "%modern
int sub next(int i) { return i + 1; }
int sub big(int n) {
    auto r = 0;
";
        for (int i = 0; i < stmts; ++i) {
            code += sprintf("    r += next(n + %d) + (r > %d ? string(r).size() : string(n + %d).size());\n", i, i * 7,
                i);
        }
        code += "    return r;
}
int t = 0;
for (int i = 0; i < 3; ++i) {
    t += big(i);
}
printf(\"rv:%d\\n\", t);
";
        return code;
    }

    #! returns a script whose function big() has blocks with boxed locals, one of them closure-bound, and a loop in a
    #! loop over lists, so that the parts of its split release locals and iterators with the cleanup tables: two
    #! iterators at each exit of a part are well over the budget of the inline form (QORE_JIT_CLEANUP_PHI_BUDGET)
    private static string getBlockCode(int blocks) {
        string code = "%modern
int sub next(int i) { return i + 1; }
string sub str(int i) { return string(i) + \"x\"; }
int sub big(int n) {
    auto r = 0;
";
        for (int i = 0; i < blocks; ++i) {
            code += "    if (n >= 0) {\n";
            for (int k = 0; k < 12; ++k) {
                code += sprintf("        auto s%d = str(n + %d);\n", k, k);
            }
            code += sprintf("        code f = int sub () { return s0.size() + s1.size(); };
        foreach auto e in ((s2, str(n), n)) {
            r += next(n + %d) + e.toString().size() + f();
            foreach auto c in ((str(n), e)) {
                r += next(c.toString().size());
            }
        }
", i);
            for (int k = 2; k < 12; ++k) {
                code += sprintf("        r += next(s%d.size());\n", k);
            }
            code += "    }\n";
        }
        code += "    return r;
}
int t = 0;
for (int i = 0; i < 3; ++i) {
    t += big(i);
}
printf(\"rv:%d\\n\", t);
";
        return code;
    }

    #! the refusal of the split of big() in a trace: its size, if that is a lower bound, and the functions lowered
    private static *hash<auto> getRefused(list<string> trace) {
        foreach string line in (trace) {
            *list<*string> m = regex_extract(line, "^\\[JIT\\] skipped native compilation of 'big@[^']*' \\(LLVM "
                "budget exceeded; (at least )?([0-9]+) LLVM instructions in its split; limit [0-9]+\\)"
                "(?: after ([0-9]+) counted of its ([0-9]+) functions)?");
            if (m) {
                return {
                    "lower_bound": exists m[0],
                    "size": m[1].toInt(),
                    "done": m[2].toInt(),
                    "functions": m[3].toInt(),
                };
            }
        }
    }

    #! returns a script with a function of \a stmts statements without a catch block, which is split by default
    private static string getPlainCode(int stmts) {
        string code = "%modern
int sub next(int i) { return i + 1; }
int sub big(int n) {
    auto r = 0;
";
        for (int i = 0; i < stmts; ++i) {
            code += sprintf("    r += next(n + %d) + string(r).size();\n", i);
        }
        code += "    return r;
}
int t = 0;
for (int i = 0; i < 3; ++i) {
    t += big(i);
}
printf(\"rv:%d\\n\", t);
";
        return code;
    }

    #! negative: with the split disabled, a function over the LLVM budget fails once, as before (qore#7994)
    testLlvmBudgetNoSplit() {
        TmpDir tmp("qore-jit-split-");
        string path = write(tmp, "llvm-budget-no-split.qr", getCode(100, LlvmBudgetBlocks, 30));
        string ast = runScript(path, "ast").out;
        hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS="
            + LlvmBudgetSplit + " QORE_JIT_SPLIT_MIN_INSTS=0");
        string trace = r.trace.join("\n");
        assertEq(ast, r.out, "results");
        assertEq((), traceLines(r.trace, "big", " is over the LLVM budget whole"), "not released for a split: "
            + trace);
        assertEq(1, traceLines(r.trace, "big", " on background thread").size(), "compiled once: " + trace);
        assertEq((), traceLines(r.trace, "big", " and promoted to JIT tier"), "not promoted");
    }

    #! a function over the default threshold gives the results of the AST in every execution mode
    testDefaultModes() {
        TmpDir tmp("qore-jit-split-");
        # 16197 IR instructions, over the IR budget (10000), which stays on the IR tier without the split
        string path = write(tmp, "big-200.qr", getCode(100, 200, 30));
        string ast = runScript(path, "ast").out;
        assertRegex("^rv:[0-9]+\n$", ast);
        foreach string mode in (("ir", "jit", "tiered")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, mode);
            assertEq(ast, r.out, mode);
            if (mode != "ir") {
                assertTrue(exists getSplit(r.trace, "big"), mode + ": the function is split");
            }
        }
    }

    #! the output of the forced split (\a env) of every function in JIT and tiered execution is that of the AST
    private checkForcedSplit(string script, list<string> split_functions, string env = ForcedSplit) {
        string path = dir + script;
        string ast = runScript(path, "ast", env).out;
        foreach string mode in (("ir", "jit", "tiered")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, mode, env);
            assertEq(ast, r.out, sprintf("%s (%s)", script, mode));
            if (mode != "ir") {
                foreach string name in (split_functions) {
                    assertTrue(exists getSplit(r.trace, name), sprintf("%s (%s): '%s' is split", script, mode,
                        name));
                }
            }
        }
    }

    testSemantics() {
        # the functions of the script that the forced split divides (see there)
        checkForcedSplit("split-semantics.qr", ("f_return", "f_refs", "f_locals", "f_trycatch", "g_try", "g_escape",
            "g_rec", "rec_caller"));
    }

    #! the release order of an exception in the body of a functional operator that reads its implicit arguments, in a
    #! try statement that the split puts into a helper whole (qore#6379)
    testImplicitArgs() {
        checkForcedSplit("split-implicit-args.qr", ("g_map", "g_nested"), ForcedSplitTry);
    }

    testCancel() {
        checkForcedSplit("split-cancel.qr", ("spin",));
    }

    #! the steps of the statements that a split function runs after a debugger attached are those of the IR tier
    testDebugger() {
        string path = dir + "split-debug.qr";
        hash<ExecModeHarness::ModeRunResult> ir = runScript(path, "ir", ForcedSplit);
        assertRegex("RESULT:v=1-end:3:5", ir.out);
        # the lines of the statements marked "### STEP"
        list<int> markers = ();
        foreach string line in (ReadOnlyFile::readTextFile(path).split("\n")) {
            if (line =~ /### STEP$/) {
                markers += $# + 1;
            }
        }
        assertEq(8, markers.size());
        foreach string mode in (("jit", "tiered")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, mode, ForcedSplit);
            assertEq(ir.out, r.out, mode);
            assertTrue(exists getSplit(r.trace, "stepped"), mode + ": 'stepped' is split");
            list<int> steps = map $1.toInt(), (r.out =~ x/STEPLINES:\[([0-9, ]*)\]/)[0].split(", ");
            foreach int line in (markers) {
                assertTrue(inlist(line, steps), sprintf("%s: the statement at line %d has a step", mode, line));
            }
        }
    }

    #! Builds a function with \a n try statements whose catch blocks have a local and an on_exit handler
    private string getHandlerCode(int n) {
        string code = "%modern

int sub may_throw(int i) { if (i < 0) { throw \"NEG\", \"negative\"; } return i + 1; }

int sub big(int n) {
    int r = 0;
";
        for (int i = 0; i < n; ++i) {
            code += sprintf("    try {
        r += may_throw(n - %d);
    } catch (hash<ExceptionInfo> ex) {
        int l%d = r + %d;
        on_exit { r += l%d; }
        r += 1;
    }
", i % 7 == 3 ? 1000 : 0, i, i, i);
        }
        code += "    return r;
}

int t = 0;
for (int c = 0; c < 3; ++c) {
    t += big(c);
}
printf(\"rv:%d\\n\", t);
";
        return code;
    }

    #! a function over the handler budget, which stays on the IR tier without the split, is split (qore#6104)
    testHandlerBudget() {
        TmpDir tmp("qore-jit-split-");
        string path = write(tmp, "handlers.qr", getHandlerCode(150));
        string ast = runScript(path, "ast").out;
        # 7507 IR instructions, under the IR budget; a handler cost of about 24000, over this budget, and of at most
        # about 6000 in each of its functions (the coordinator counts all the locals of the function)
        # without the LLVM budget, which the compile cost of its split is over by default (qore#8296): the handler
        # budget is tested
        hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_JIT_MAX_HANDLER_COST=12000 "
            "QORE_JIT_MAX_LLVM_INSTRUCTIONS=0");
        assertEq(ast, r.out, "results");
        assertTrue(exists getSplit(r.trace, "big"), "split: " + r.trace.join("\n"));
        assertEq(1, (select r.trace, $1 =~ /^\[BG-JIT\] compiled 'big@[^']*' and promoted to JIT tier/).size(),
            "compiled");
        # negative: with the split disabled, it stays on the IR tier
        r = runScript(path, "jit", "QORE_JIT_MAX_HANDLER_COST=12000 QORE_JIT_SPLIT_MIN_INSTS=0");
        assertEq(ast, r.out, "results without the split");
        assertEq(1, (select r.trace, $1 =~ /^\[BG-JIT\] skipped native promotion of 'big@.*handler budget exceeded/)
            .size(), "without the split: the function stays on the IR tier");
    }

    #! a small function that calls a function that is split is compiled, without the split function in its batch
    /** The function of testHandlerBudget(), which is split for its handler budget, under the IR budget: folded into
        the batch of its caller, it made the batch fail the handler budget, and the caller stayed on the IR tier
    */
    testBatchCallee() {
        TmpDir tmp("qore-jit-split-");
        string code = replace(getHandlerCode(150), "    t += big(c);", "    t += root(c);");
        code = replace(code, "int t = 0;", "int sub root(int n) {\n    return big(n) + 1;\n}\n\nint t = 0;");
        string path = write(tmp, "batch-callee.qr", code);
        string ast = runScript(path, "ast").out;
        hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_JIT_MAX_HANDLER_COST=12000");
        assertEq(ast, r.out, "results");
        assertTrue(exists getSplit(r.trace, "big"), "the callee is split: " + r.trace.join("\n"));
        assertEq(1, (select r.trace, $1 =~ /^\[BG-JIT\] compiled 'root@[^']*' and promoted to JIT tier/).size(),
            "the caller is compiled: " + r.trace.join("\n"));
        assertEq((), (select r.trace, $1 =~ /^\[BG-JIT\] skipped native promotion of 'root@/), "the caller is not "
            "skipped");
    }

    #! negative: no split over QORE_JIT_MAX_SPLIT_IR_INSTRUCTIONS, nor with QORE_JIT_SPLIT_MIN_INSTS=0
    testNotSplit() {
        TmpDir tmp("qore-jit-split-");
        # over the IR budget: not split, the function stays on the IR tier, as without the split
        string path = write(tmp, "big-200.qr", getCode(100, 200, 3));
        string ast = runScript(path, "ast").out;
        foreach string env in (("QORE_JIT_MAX_SPLIT_IR_INSTRUCTIONS=1000", "QORE_JIT_SPLIT_MIN_INSTS=0")) {
            hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", env);
            assertEq(ast, r.out, env);
            assertEq(NOTHING, getSplit(r.trace, "big"), env + ": the function is not split");
            assertEq((), (select r.trace, $1 =~ /^\[BG-JIT\] splitting 'big@/), env + ": no split is started");
            assertEq(1, (select r.trace,
                $1 =~ /^\[BG-JIT\] skipped native promotion of 'big@.*compilation budget exceeded/).size(),
                env + ": the function stays on the IR tier");
        }
        # under the IR budget, the default does not split the function: it is compiled whole (without the LLVM budget,
        # which it is over whole: that split is testLlvmBudget()'s)
        path = write(tmp, "big-100.qr", getCode(100, 100, 3));
        hash<ExecModeHarness::ModeRunResult> r = runScript(path, "jit", "QORE_JIT_MAX_LLVM_INSTRUCTIONS=0");
        assertEq(runScript(path, "ast").out, r.out, "under the IR budget");
        assertEq(NOTHING, getSplit(r.trace, "big"), "under the IR budget: the function is not split");
        assertEq(1, (select r.trace, $1 =~ /^\[BG-JIT\] compiled 'big@[^']*' and promoted to JIT tier/).size(),
            "under the IR budget: the function is compiled");
    }
}
