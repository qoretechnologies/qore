# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# The cases of the JITLargeFunctionBlocks-<n>.qtest tests: each runs one part of them, so that each takes a short time,
# and together they run every case (see addPartCase())

#! The size of the LLVM function that the JIT generates for a function with many locals and many exits (qore#5989)
/** A function with many locals and many exits (here: a try statement after another, each one with an exit on an
    exception, and early returns) took seconds to compile with the JIT, because the code of each exit was emitted at
    the exit and was as long as the function has locals and cleanup slots: the number of LLVM instructions grew with
    the product of the exits and the locals.  The exits of the function on an exception, and the returns of a function
    with many of them, share one block that releases the locals and runs the on_block_exit handlers, the releases of
    the temporaries of a statement that an exit holds a return value across take one call, and the lifetime markers of
    the locals at the exits are limited.  This test generates two functions of different sizes, has the JIT compile them
    (QORE_DUMP_LLVM_IR, without optimization, so that the code that is dumped is that of the lowering) and checks that
    no block other than the entry block is as large as the product of the locals and a constant (the size of the
    function was in the order of the product before), that the entry block grows with the locals, and that the whole
    function grows less than with the product when the function grows by the same factor.
*/
class JITLargeFunctionBlocksBase inherits QUnit::Test {
    public {
        #! the number of locals and of try statements of the smaller and of the larger function
        const Small = (50, 20);
        const Large = (100, 40);

        #! the largest block of the LLVM function other than its entry block, for each local of the function
        /** The lowering of the exits made blocks of 57 instructions for each local at 100 locals; they are 17 with
            the blocks shared by the exits
        */
        const MaxBlockPerLocal = 30;

        #! the largest size of the entry block for each local of the function (68 with the lowering of the slots)
        const MaxEntryPerLocal = 100;

        #! the largest ratio of the sizes of the entry blocks of the larger and of the smaller function (2.0 when
        #! the size is linear in the number of locals)
        const MaxEntryRatio = 2.5;

        #! the largest ratio of the number of instructions of the larger and of the smaller function: 2.25 with the
        #! shared exits, and 3.39 before (the sizes grow by 2 in the locals and in the try statements: the product
        #! grows by 4)
        const MaxTotalRatio = 2.8;

        #! the largest ratio of the number of instructions of the function with 40 catch blocks that have a handler and
        #! a local and of the one with 20 (2.98 with the handler code inline, 2.09 with tables)
        const MaxHandlerRatio = 2.5;

        #! the catch blocks of the function of testHandlerBudget() and testHandlerTablesForced()
        const HandlerBlocks = 100;

        #! the catch blocks of each slice of HandlerBlocks that testHandlerTablesForced() compiles with the inline code
        #! of the handlers forced, in a part of its own (qore#6436)
        const HandlerSlice = 25;
    }

    private {
        string qore_bin;

        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        addPartCase(1, "the blocks of a function with many locals and exits are bounded", \testBlocks());
        addPartCase(1, "the function with shared exits returns the same results as the AST", \testResults());
        addPartCase(1, "the code that runs the handlers of a function grows with its handlers", \testHandlerSize());
        # the function with 100 catch blocks with the default handler code, and the handler budget: a part of its own
        addPartCase(7, "a function with many catch blocks that have handlers compiles, and the budget is kept",
            \testHandlerBudget());
        addPartCase(2, "the function with many catch blocks gives the result of the AST with the handler tables "
            "forced on", \testHandlerTablesForced(), ("QORE_JIT_OBE_TABLE_BUDGET=0", ("jit", "tiered")));
        # the runs with the inline code of the handlers forced take long to compile: the time grows with the square of
        # the catch blocks (150 s on a debug build for 100 of them), so the 100 catch blocks are compiled in four
        # slices of HandlerSlice of them, each slice a part of its own, in JIT mode and in tiered mode (qore#6436)
        foreach string mode in (("jit", "tiered")) {
            addPartCase(3, getSliceCaseName(mode, 0), \testHandlerTablesForced(), getSliceArgs(mode, 0));
            addPartCase(4, getSliceCaseName(mode, HandlerSlice), \testHandlerTablesForced(),
                getSliceArgs(mode, HandlerSlice));
            addPartCase(5, getSliceCaseName(mode, 2 * HandlerSlice), \testHandlerTablesForced(),
                getSliceArgs(mode, 2 * HandlerSlice));
            addPartCase(6, getSliceCaseName(mode, 3 * HandlerSlice), \testHandlerTablesForced(),
                getSliceArgs(mode, 3 * HandlerSlice));
        }
        addPartCase(1, "the shared exits release the value of a handler's return", \testHandlerReturnOnException());
        set_return_value(main());
    }

    #! the name of the case of testHandlerTablesForced() for a slice of the catch blocks in an execution mode
    private string getSliceCaseName(string mode, int first) {
        return sprintf("the function with many catch blocks (catch blocks %d-%d) gives the result of the AST in %s "
            "mode with the inline handler code forced", first, first + HandlerSlice - 1, mode == "jit" ? "JIT" : mode);
    }

    #! the arguments of testHandlerTablesForced() for a slice of the catch blocks in an execution mode
    private list<auto> getSliceArgs(string mode, int first) {
        return ("QORE_JIT_OBE_TABLE_BUDGET=100000000", mode, first, HandlerSlice);
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Builds a function with \a locals locals and \a blocks try statements, some of which return early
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

    #! Runs the script; the native compilation of its function completes before the process ends
    private string runScript(string code, string exec_mode, string env) {
        TmpFile tmp(NOTHING, ".qr");
        tmp.file.write(code);
        tmp.file.close();
        # the lowering of one function: not split into bounded functions (qore#6379)
        return ExecModeHarness::run(sprintf("QORE_JIT_SPLIT_MIN_INSTS=0 %s %s --enable-debug --exec-mode=%s %s", env,
            qore_bin, exec_mode, tmp.path));
    }

    #! Returns the number of LLVM instructions in the entry block, in the largest other block, and in the function
    /** @return a hash with the keys \c entry, \c max_other and \c total, or no value if the dump has no function
        \c big
    */
    private *hash<auto> getSizes(string dump) {
        list<string> lines = dump.split("\n");
        int start = -1;
        foreach string line in (lines) {
            if (line =~ /^define .* @"big@/) {
                start = $#;
                break;
            }
        }
        if (start < 0) {
            return;
        }
        # the entry block is the one that the JIT names stack_check (the block before it has no label)
        int index = 0;
        list<int> sizes = (0,);
        list<string> names = ("",);
        for (int i = start + 1; i < lines.size(); ++i) {
            string line = lines[i];
            if (line =~ /^}/) {
                break;
            }
            *list<string> m = (line =~ x/^([A-Za-z_.0-9$-]+):/);
            if (m) {
                sizes += 0;
                names += m[0];
                ++index;
                continue;
            }
            # an instruction is indented; the empty lines and the comments are not
            if (line =~ /^  [^ ;]/) {
                ++sizes[index];
            }
        }
        int total = 0;
        int entry = 0;
        int max_other = 0;
        foreach int size in (sizes) {
            total += size;
            if (names[$#] == "stack_check") {
                entry = size;
            } else if (size > max_other) {
                max_other = size;
            }
        }
        return {"entry": entry, "max_other": max_other, "total": total};
    }

    private hash<auto> compile(int locals, int blocks) {
        return compileCode(getCode(locals, blocks, 3000), sprintf("%d locals", locals));
    }

    #! Has the JIT compile the function \c big of the script, and returns the sizes of its LLVM function
    private hash<auto> compileCode(string code, string what, *string env) {
        string out = runScript(code, "jit", "QORE_DUMP_LLVM_IR=1 QORE_JIT_OPT_LEVEL=0 QORE_JIT_MAX_IR_INSTRUCTIONS=0 "
            "QORE_JIT_MAX_HANDLER_COST=0 " + (env ?? ""));
        *hash<auto> sizes = getSizes(out);
        if (!sizes) {
            throw "NO-DUMP", sprintf("no LLVM function 'big' in the output (%d bytes) for %s: the function was not "
                "compiled", out.size(), what);
        }
        return sizes;
    }

    testBlocks() {
        hash<auto> small = compile(Small[0], Small[1]);
        hash<auto> large = compile(Large[0], Large[1]);
        list<hash<auto>> cases = (
            {"name": "small", "locals": Small[0], "sizes": small},
            {"name": "large", "locals": Large[0], "sizes": large},
        );
        foreach hash<auto> i in (cases) {
            assertTrue(i.sizes.max_other <= MaxBlockPerLocal * i.locals,
                sprintf("%s: the largest block other than the entry block has %d instructions for %d locals (at "
                "most %d)", i.name, i.sizes.max_other, i.locals, MaxBlockPerLocal * i.locals));
            assertTrue(i.sizes.entry <= MaxEntryPerLocal * i.locals,
                sprintf("%s: the entry block has %d instructions for %d locals (at most %d)", i.name, i.sizes.entry,
                i.locals, MaxEntryPerLocal * i.locals));
        }
        float entry_ratio = float(large.entry) / small.entry;
        assertTrue(entry_ratio <= MaxEntryRatio, sprintf("the entry block grows by %0.2f when the locals double (at "
            "most %0.2f): %d -> %d", entry_ratio, MaxEntryRatio, small.entry, large.entry));
        float total_ratio = float(large.total) / small.total;
        assertTrue(total_ratio <= MaxTotalRatio, sprintf("the function grows by %0.2f when the locals and the exits "
            "double (at most %0.2f): %d -> %d instructions", total_ratio, MaxTotalRatio, small.total, large.total));
    }

    #! The shared exits do not change the result of the function, with and without an exception in it
    testResults() {
        string code = getCode(Small[0], Small[1], 300);
        # the script is run through its path: compare the result lines only
        string ast = runResultLine(code, "ast");
        foreach string mode in (("ir", "jit", "tiered")) {
            assertEq(ast, runResultLine(code, mode), mode);
        }
    }

    #! A function with n try statements whose catch blocks have a local and an on_exit handler (qore#6104)
    /** @param n the number of try statements
        @param first the index of the first try statement: the try statements of a slice of a larger function are
        those of the larger function from this index (qore#6436)
    */
    private string getHandlerCode(int n, int first = 0) {
        string code = "%modern

int sub may_throw(int i) { if (i < 0) { throw \"NEG\", \"negative\"; } return i + 1; }

int sub big(int n) {
    int r = 0;
";
        for (int i = first; i < first + n; ++i) {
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
for (int c = 0; c < 3000; ++c) {
    t += big(c);
}
printf(\"rv:%d\\n\", t);
";
        return code;
    }

    #! Runs the script in JIT mode with the native compilation synchronous and traced, and returns the output with the trace
    /** The trace is on stderr, which ExecModeHarness removes from the output of a run
    */
    private string runTrace(string code, string env) {
        TmpFile tmp(NOTHING, ".qr");
        tmp.file.write(code);
        tmp.file.close();
        return backquote(sprintf("QORE_JIT_SPLIT_MIN_INSTS=0 %s QORE_JIT_SYNC_COMPILE=1 QORE_IR_THRESHOLD=1 "
            "QORE_JIT_THRESHOLD=1 QORE_JIT_TIMING=1 %s --exec-mode=jit %s 2>&1", env, qore_bin, tmp.path));
    }

    #! The code that runs the handlers of a function takes the product of its handlers and locals to compile
    /** A function with 200 of these try statements took 25 to 40 minutes to compile with the JIT though it has fewer
        IR instructions than the budget of QORE_JIT_MAX_IR_INSTRUCTIONS; it has a budget of its own now
        (QORE_JIT_MAX_HANDLER_COST), and a function over it stays on the IR tier, where it runs as before.
    */
    testHandlerBudget() {
        # the code that runs the handlers uses tables for a function this size, so it is compiled (without the LLVM
        # budget, whose compile cost it is over by default: the handler budget is tested; qore#8296)
        string big = getHandlerCode(HandlerBlocks);
        string out = runTrace(big, "QORE_JIT_MAX_LLVM_INSTRUCTIONS=0");
        assertFalse(out =~ /handler budget exceeded/, "a function with 100 catch blocks with handlers is compiled");
        assertRegex("compiled 'big[^']*' and promoted to JIT tier", out);
        # a limit that the function is over keeps it on the IR tier: set by the environment
        string small = getHandlerCode(20);
        out = runTrace(small, "QORE_JIT_MAX_HANDLER_COST=1000");
        assertRegex("skipped native promotion of 'big[^']*' \\(handler budget exceeded", out);
        out = runTrace(small, "");
        assertFalse(out =~ /handler budget exceeded/, "a function with 20 catch blocks with handlers is compiled");

        # the result is that of the AST in every mode, whichever tier runs the function
        string expected = runResultLine(big, "ast");
        foreach string mode in (("ir", "jit", "tiered")) {
            assertEq(expected, runResultLine(big, mode), mode);
        }
    }

    #! The function of testHandlerBudget() gives the result of the AST with the tables forced on or off
    /** @param env the environment that forces the tables on or off
        @param modes the execution modes to run the function in
        @param first the first catch block of the slice of the function to compile
        @param n the catch blocks of the slice of the function to compile

        These are cases of their own, in parts of their own, as the inline code of the handlers of this function takes
        long to compile: with it forced, each case compiles a slice of the catch blocks of the function (qore#6436)
    */
    testHandlerTablesForced(string env, softlist<string> modes, int first = 0, int n = HandlerBlocks) {
        string big = getHandlerCode(n, first);
        string expected = runResultLine(big, "ast");
        foreach string mode in (modes) {
            assertEq(expected, runResultLineEnv(big, mode, env), env + " " + mode);
        }
    }

    #! The LLVM function of a function with many handlers grows with the handlers (qore#6110)
    /** Each place that runs the pending handlers publishes the locals of the function to the runtime and reloads them
        afterwards: written inline, that is a number of instructions in the number of locals, and the function grew
        by 2.98 when its handlers and locals doubled; with the table-driven helpers it grows by 2.1 (linear).
    */
    testHandlerSize() {
        hash<auto> small = compileCode(getHandlerCode(20), "20 catch blocks");
        hash<auto> large = compileCode(getHandlerCode(40), "40 catch blocks");
        float ratio = float(large.total) / small.total;
        assertTrue(ratio <= MaxHandlerRatio, sprintf("the function grows by %0.2f when its handlers and locals double "
            "(at most %0.2f): %d -> %d instructions", ratio, MaxHandlerRatio, small.total, large.total));
        # the tables make the same function the same size per handler whichever way the sizes are reached
        hash<auto> inline = compileCode(getHandlerCode(40), "40 catch blocks, inline code",
            "QORE_JIT_OBE_TABLE_BUDGET=100000000");
        assertTrue(inline.total > 2 * large.total, sprintf("the inline code of the handlers is larger than the code "
            "that uses tables: %d and %d instructions", inline.total, large.total));
    }

    #! Functions whose exits on an exception (no handler of the function takes them) have handlers that return values
    /** The exits share one block (exception_exit_tail) that runs the handlers and releases the locals, and releases
        the value that a handler's return replaced it with (the hold slot of qore#5992) after the locals; the output has
        the result of each function and the order of the destructors of the values, which must be the AST's.
    */
    private string getHandlerReturnCode() {
        return "%modern
our list<string> log = ();
class T {
    public { string n; }
    constructor(string n) { self.n = n; }
    destructor() { log += \"~\" + n; }
}
auto sub t1() {
    on_exit { log += \"x1\"; return new T(\"h1\"); }
    T a(\"a1\");
    throw \"E1\", \"d1\";
}
auto sub t2() {
    on_exit { log += \"x2\"; return new T(\"h2\"); }
    on_error { log += \"e2\"; return new T(\"he2\"); }
    T a(\"a2\");
    T b(\"b2\");
    throw \"E2\", \"d2\";
}
auto sub t3(bool fail) {
    on_exit { log += \"x3\"; return new T(\"h3\"); }
    T a(\"a3\");
    if (fail) {
        throw \"E3\", \"d3\";
    }
    return new T(\"r3\");
}
auto sub t4() {
    T a(\"a4\");
    {
        on_exit { log += \"x4\"; return new T(\"h4\"); }
        T b(\"b4\");
        rethrow_it();
    }
}
sub rethrow_it() {
    throw \"E4\", \"d4\";
}
string sub run(string name, code c) {
    string r;
    try {
        auto v = c();
        r = sprintf(\"%s: %s\", name, v ? v.n : \"nothing\");
    } catch (hash<ExceptionInfo> ex) {
        r = sprintf(\"%s: caught %s\", name, ex.err);
    }
    r += \" \" + log.join(\",\");
    log = ();
    return r;
}
string out = run(\"t1\", \\t1()) + \"\\n\" + run(\"t2\", \\t2()) + \"\\n\" + run(\"t3 fail\", auto sub () { return t3(True); }) + \"\\n\"
    + run(\"t3 ok\", auto sub () { return t3(False); }) + \"\\n\" + run(\"t4\", \\t4()) + \"\\n\";
print(out);
printf(\"rv:done\\n\");
";
    }

    testHandlerReturnOnException() {
        string code = getHandlerReturnCode();
        string ast = runOutput(code, "ast");
        assertRegex("t1: ", ast, "the script ran: " + ast);
        foreach string mode in (("ir", "jit", "tiered")) {
            assertEq(ast, runOutput(code, mode), mode);
        }
    }

    #! Returns the output of the script without the lines of warnings
    private string runOutput(string code, string exec_mode) {
        string out;
        foreach string line in (runScript(code, exec_mode, "").split("\n")) {
            if (line =~ /^(t[0-9]|rv:)/) {
                out += line + "\n";
            }
        }
        return out;
    }

    private string runResultLineEnv(string code, string exec_mode, string env) {
        foreach string line in (runScript(code, exec_mode, env).split("\n")) {
            if (line =~ /^rv:/) {
                return trim(line);
            }
        }
        throw "NO-RESULT", sprintf("no result line in the output of %s", exec_mode);
    }

    private string runResultLine(string code, string exec_mode) {
        foreach string line in (runScript(code, exec_mode, "").split("\n")) {
            if (line =~ /^rv:/) {
                return trim(line);
            }
        }
        throw "NO-RESULT", sprintf("no result line in the output of %s", exec_mode);
    }
}
