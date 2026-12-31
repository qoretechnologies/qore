# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! a thread cancelled while a function is compiled gets a valid function that releases its values in order
/** An analysis of the IR of a function that stops as its thread is cancelled gives no result, which its callers must
    not take for one.

    The control-flow graph of a function (QoreIRControlFlowGraph) is not complete when its construction is cancelled,
    and has no dominators then.  The pass that releases the values read from locals before the locals are written
    (QoreIRFunction::releasePlainLocalReadsBeforeWrites()) did not check that and read the dominators that were never
    made, which ended the process with a SIGSEGV (qore#9819).

    A debug build of libqore stops the analysis operation named in \c QORE_DEBUG_IR_ANALYSIS_CANCEL at its n-th check
    in the process (\c "<operation>:<n>").  The test stops each operation of the construction of the graph at every
    one of its checks in turn in the IR interpreter, and at each of the first checks and then a sample with JIT
    execution (which runs the same pass), for functions whose reads go to a value chosen by <tt>?:</tt> or <tt>??</tt>
    (the pass makes the graph for them), and requires the program's output, which has the order in which the values
    are released.

    The proof that a value is assigned (qore_ir_value_is_proven_assigned()) gives "not proven" when it is cancelled.
    The dataflow of the assigned locals took that as the result of an assignment in its fixed-point loop: the wrong
    state went round the loops of the function for ever, and the process never ended (qore#9819).  The test stops the
    proof at every one of its checks, with a limit to the CPU time of the program.

    The passes that fuse string calls in ahead-of-time compiled code make the graph for the first candidate in a
    function and use it again for the next ones, without checking then that its construction was cancelled: qcc read
    past the end of the dominators in the same way (qore#9819).  The test stops the operations in qcc for a function
    with three candidates.

    The test is skipped with a release build, which has no such setting.
*/
class IRAnalysisCancellationTestBase inherits QUnit::Test {
    public {
        #! the program; "~n" in the trace is the release of object n, "e" the end of the statement
        const Script = "%modern
our string trace = \"\";
class C {
    public { int v; }
    constructor(int v) { self.v = v; }
    destructor() { trace += sprintf(\"~%d \", v); }
    int m() { return v; }
}
int sub choose(bool c) {
    *C o = new C(1);
    *C p = new C(2);
    int rv = (c ? o : p).m() + ((o = NOTHING) ? 1 : 0);
    trace += \"e \";
    return rv;
}
int sub caught(bool c) {
    *C o = new C(8);
    *C p = new C(9);
    try {
        if (!c) {
            throw \"ERR\", \"x\";
        }
        return (c ? o : p).m() + ((p = NOTHING) ? 1 : 0);
    } catch (hash<ExceptionInfo> ex) {
        return (o ?? p).m() + ((o = NOTHING) ? 1 : 0);
    }
}
printf(\"%d %d %d %d %s\\n\", choose(True), choose(False), caught(True), caught(False), trace);
";

        #! the program's output, which the AST interpreter gives too
        const Expected = "1 2 8 8 ~1 e ~2 ~1 e ~2 ~9 ~8 ~8 ~9 \n";

        #! a program with nested loops, each with two ways to its next pass
        const LoopScript = "%modern
int sub nested(int n) {
    int t = 0;
    for (int i = 0; i < n; ++i) {
        if (i == 2) {
            continue;
        }
        for (int j = 0; j < i; ++j) {
            if (j == 1) {
                continue;
            }
            t += j;
        }
    }
    return t;
}
printf(\"%d\\n\", nested(6));
";

        #! the output of the program with the loops
        const LoopExpected = "16\n";

        #! a program with a function whose string calls qcc fuses, each with an argument chosen in other blocks
        const FusionScript = "%modern
int sub both(string v, string a, string b, bool c) {
    int n = 0;
    if (v.lwr().contains(c ? a : b)) {
        n += 1;
    }
    if (v.upr().startsWith(c ? a : b)) {
        n += 2;
    }
    if (v.lwr().endsWith(c ? a : b)) {
        n += 4;
    }
    return n;
}
printf(\"%d %d %d\\n\", both(\"A NEEDLE\", \"needle\", \"A\", True), both(\"A NEEDLE\", \"needle\", \"A\", False),
    both(\"x\", \"x\", \"y\", True));
";

        #! the output of the program with the string calls
        const FusionExpected = "5 2 5\n";

        #! the distance between the checks that are stopped in qcc
        const QccStride = 7;

        #! the operation of the proof that a value is assigned
        const ProofOperation = "IR local assigned-value proof";

        #! the CPU time that a run may take, in seconds: a run takes a fraction of a second
        const CpuLimit = 60;

        #! the operations of the construction of the graph
        const Operations = (
            "IR control-flow analysis",
            "IR exceptional control-flow analysis",
            "IR reachability analysis",
            "IR exceptional reachability analysis",
            "IR dominator analysis",
        );

        #! more checks than an operation has in the program: the sweep ends at the last check of the operation
        const MaxChecks = 2000;
        #! the number of the first checks of an operation that are all stopped with JIT execution
        const JitDenseChecks = 24;
        #! the distance between the later checks that are stopped with JIT execution
        const JitStride = 13;
    }

    private {
        string qore_bin = TestInterpreter::qore_interpreter();
        string dir;
        string script_path;
        string loop_script_path;
        string fusion_script_path;
        string qcc_bin;
    }

    constructor(int part) : QUnit::Test("IRAnalysisCancellationTest", "1.0", \ARGV) {
        # Keep each cancellation sweep intact, including its terminating check.
        if (part == 1) {
            addTestCase("the program's output in each execution mode", \testModes());
        }
        if (part == 1 || part == 2) {
            string mode = part == 1 ? "ir" : "jit";
            foreach string operation in (Operations) {
                addTestCase(sprintf("%s cancelled at each check (%s)", operation, mode), \testCancelled(),
                    (operation, mode));
            }
            addTestCase(sprintf("%s cancelled at each check (%s)", ProofOperation, mode), \testProofCancelled(),
                (mode,));
        }
        if (part == 3) {
            foreach string operation in ("IR control-flow analysis", "IR reachability analysis") {
                addTestCase(operation + " cancelled in qcc", \testQccCancelled(), (operation,));
            }
        }
        set_return_value(main());
    }

    globalSetUp() {
        dir = make_tmp_dir();
        script_path = dir + "/graph.q";
        loop_script_path = dir + "/loops.q";
        fusion_script_path = dir + "/fusion.q";
        foreach hash<auto> i in ({
            script_path: Script,
            loop_script_path: LoopScript,
            fusion_script_path: FusionScript,
        }.pairIterator()) {
            File f();
            f.open2(i.key, O_CREAT | O_TRUNC | O_WRONLY);
            f.write(i.value);
            f.close();
        }
    }

    globalTearDown() {
        if (dir) {
            remove_tree(dir);
        }
    }

    #! runs a program, stopping the operation at check n if one is given; returns True if it was stopped there
    private bool runProgram(string mode, *string operation, *int n, string path = script_path,
            string expected = Expected) {
        string cancel = operation ? sprintf("QORE_DEBUG_IR_ANALYSIS_CANCEL='%s:%d' ", operation, n) : "";
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf(
            "ulimit -t %d; %s%s -b --exec-mode=%s %s", CpuLimit, cancel, qore_bin, mode, path));
        # one assertion for each run that fails, and one for each operation (see testCancelled())
        if (r.rc || r.stdout != expected) {
            fail(sprintf("%s: %s stopped at check %d: exit status %d, output %y, expected %y; stderr: %s", mode,
                operation ?? "nothing", n ?? 0, r.rc, r.stdout, expected, r.stderr));
        }
        return r.stderr =~ /QORE_DEBUG_IR_ANALYSIS_CANCEL: /;
    }

    testModes() {
        foreach string mode in ("ast", "ir", "jit", "tiered") {
            assertFalse(runProgram(mode), mode + ": nothing is stopped");
            assertFalse(runProgram(mode, NOTHING, NOTHING, loop_script_path, LoopExpected), mode
                + ": nothing is stopped in the program with the loops");
        }
    }

    testCancelled(string operation, string mode) {
        if (!runProgram(mode, Operations[0], 1)) {
            testSkip("libqore is not a debug build: QORE_DEBUG_IR_ANALYSIS_CANCEL is not available");
        }
        int n = 1;
        while (n < MaxChecks && runProgram(mode, operation, n)) {
            n += mode == "ir" || n < JitDenseChecks ? 1 : JitStride;
        }
        assertGt(1, n, operation + ": the operation is checked");
        assertLt(MaxChecks, n, operation + ": the operation is stopped up to its last check");
    }

    testProofCancelled(string mode) {
        if (!runProgram(mode, Operations[0], 1)) {
            testSkip("libqore is not a debug build: QORE_DEBUG_IR_ANALYSIS_CANCEL is not available");
        }
        int n = 1;
        while (n < MaxChecks && runProgram(mode, ProofOperation, n, loop_script_path, LoopExpected)) {
            ++n;
        }
        assertGt(1, n, "the proof is checked");
        assertLt(MaxChecks, n, "the proof is stopped at every one of its checks");
    }

    #! compiles and runs the program with the string calls, as runProgram()
    private bool runQcc(*string operation, *int n) {
        string cancel = operation ? sprintf("QORE_DEBUG_IR_ANALYSIS_CANCEL='%s:%d' ", operation, n) : "";
        string exe = dir + "/fusion";
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf(
            "ulimit -t %d; %s%s -O3 -o %s %s", CpuLimit, cancel, qcc_bin, exe, fusion_script_path));
        bool stopped = r.stderr =~ /QORE_DEBUG_IR_ANALYSIS_CANCEL: /;
        if (!r.rc) {
            r = ExecModeHarness::run_command(exe);
        }
        if (r.rc || r.stdout != FusionExpected) {
            fail(sprintf("qcc: %s stopped at check %d: exit status %d, output %y, expected %y; stderr: %s",
                operation ?? "nothing", n ?? 0, r.rc, r.stdout, FusionExpected, r.stderr));
        }
        return stopped;
    }

    testQccCancelled(string operation) {
        qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!runProgram("ir", Operations[0], 1)) {
            testSkip("libqore is not a debug build: QORE_DEBUG_IR_ANALYSIS_CANCEL is not available");
        }
        assertFalse(runQcc(), "nothing is stopped");
        int n = 1;
        while (n < MaxChecks && runQcc(operation, n)) {
            n += QccStride;
        }
        assertGt(1, n, operation + ": the operation is checked");
        assertLt(MaxChecks, n, operation + ": the operation is stopped up to its last check");
    }
}
