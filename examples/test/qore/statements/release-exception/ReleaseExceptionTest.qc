# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! an exception that a destructor raises when a statement or a block releases a value leaves the block (qore#9915)
/** In the ir, jit and tiered modes, the function went on after a store to a local variable, a call of a closure
    whose result is not used, a map statement and the end of a catch block, until an instruction found the exception:
    exit handlers that the block had registered did not run, and one that it does not reach did. A break or a return
    out of a catch block did so in native code as well. In a try block, the exception that the value of a predicate
    or of a fold raised left the block without its catch block. The whole output of the programs must be that of the
    AST interpreter in every execution mode.

    Native code releases the value of a continue out of a switch statement (qore#9933) and of a fold in a try block
    (qore#9934) later: these forms are left out there until those issues are fixed (see release-at-end.q).
*/
class ReleaseExceptionTest inherits QUnit::Test {
    public {
        #! the environment of a run with the default thresholds: only the compilation trace, which run_command() takes
        const DefaultEnv = "QORE_JIT_TIMING=1";

        #! enough rounds for the functions that become hot to change the tier
        const Rounds = 10;
    }

    private {
        string qore_bin;
        string env;
        #! lines of the program's output
        list<string> lines;
        #! the output of the AST interpreter
        string expected;
        #! the output of the AST interpreter for the forms that are compared in native code
        string native_expected;
    }

    #! runs the program, whose output has the given lines
    constructor(string program, list<string> lines)
            : QUnit::Test("an exception when a statement releases a value: " + program, "1.0", \ARGV) {
        self.lines = lines;
        qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);

        addTestCase(program, \programTest(), program);
        set_return_value(main());
    }

    programTest(string program) {
        string script = get_script_dir() + "/" + program;
        expected = run(script, "ast", DefaultEnv);
        native_expected = run(script, "ast", DefaultEnv, " native");
        list<string> expected_lines = expected.split("\n");
        foreach string line in (lines) {
            assertTrue(inlist(line, expected_lines), "the AST interpreter prints: " + line);
        }
        # the interpreter with the default thresholds
        compare(run(script, "ir", DefaultEnv), "ir");
        # the functions run on the IR tier from their first call
        compare(ExecModeHarness::run_ir_tier(command(script, "tiered")), ExecModeHarness::IRTierName);
        # native code from the first call, or when the functions become hot
        foreach string mode in (("jit", "tiered")) {
            compare(run(script, mode, DefaultEnv, " native"), mode, native_expected);
        }
        compare(ExecModeHarness::run(command(script, "jit") + " native"), "jit (synchronous)", native_expected);
        aotTest(script);
    }

    #! the executables of qcc
    private aotTest(string script) {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        TmpDir dir("release-exception-");
        foreach int opt in (0, 3) {
            string exe = sprintf("%s/rows-O%d", dir.path, opt);
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s -O%d -o %s %s", env,
                qcc_bin, opt, exe, script));
            assertTrue(is_file(exe), sprintf("qcc -O%d compiles the script: %s", opt, r.out));
            compare(ExecModeHarness::run_command(sprintf("%s %s %d native", env, exe, Rounds), NOTHING, DefaultEnv).out,
                sprintf("qcc -O%d", opt), native_expected);
        }
    }

    private string command(string script, string mode) {
        return sprintf("%s %s --exec-mode=%s %s %d", env, qore_bin, mode, script, Rounds);
    }

    private string run(string script, string mode, string run_env, string args = "") {
        return ExecModeHarness::run_command(command(script, mode) + args, NOTHING, run_env).out;
    }

    #! compares an output with that of the AST interpreter, and shows only the lines that differ
    private compare(string out, string label, *string expected_out) {
        list<string> exp = (expected_out ?? expected).split("\n");
        list<string> act = out.split("\n");
        list<string> diffs = ();
        for (int i = 0; i < max(exp.size(), act.size()) && diffs.size() < 20; ++i) {
            if (exp[i] !== act[i]) {
                diffs += sprintf("%d: expected %y, got %y", i + 1, exp[i], act[i]);
            }
        }
        assertEq((), diffs, label);
    }
}
