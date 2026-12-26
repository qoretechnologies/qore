# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! an object that is given to a parameter through a weakly assigned local lives as in the AST interpreter
/** The read of the local gives the caller no reference to the object.  A call in native code handed over a reference
    that the caller did not have, so that the object could be destroyed while another variable held it, and the entry of
    a function made by qcc held no reference to an object that it only reads, so that the object could be destroyed
    while the function used it.  The whole output of the program, with the place where each object is destroyed, must be
    that of the AST interpreter in every execution mode.
*/
class WeakObjectArgumentsBase inherits QUnit::Test {
    public {
        #! the environment of a run with the default thresholds: only the compilation trace, which run_command() takes
        const DefaultEnv = "QORE_JIT_TIMING=1";

        #! parts of the output of the AST interpreter
        const Expected = (
            # the global variable keeps the object after the call, and its destructor runs once, when it goes away
            "read 1\nfunction_read back 1\nheld\ndestroyed 1\nreleased\n",
            "read 1\nwritten 7\nfunction_write_s back 7\nheld\ndestroyed 1\nreleased\n",
            # the parameter keeps the object until the function returns
            "dropped\nread 1\ndestroyed 1\nfunction_read_drop back 1\nnot held\nreleased\n",
            "dropped\nread 1\ndestroyed 1\nfunction_read_drop_s back 1\nnot held\nreleased\n",
            "dropped\ndestroyed 1\nfunction_raise back \"ROW: raised 1\"\nnot held\nreleased\n",
            # the write of the parameter releases the object
            "dropped\nread 1\ndestroyed 1\nwritten 7\nfunction_write_drop back 7\nnot held\nreleased\n",
            # the value returned keeps it until the function that made the call returns
            "dropped\nfunction_give_back back object 1\nnot held\nreleased\ndestroyed 1\n",
            "list 3 [1, 1]\n",
            # a closure that captures the weakly assigned local does not keep the object: a method call through it
            # raises an exception once the object is destroyed
            "dropped\nread 1\ndestroyed 1\ncaptured OBJECT-ALREADY-DELETED\ncaptured_read_drop back 1\nnot held\n"
                "released\n",
        );

        #! enough rounds for the functions that become hot to change the tier
        const Rounds = 10;
    }

    private {
        #! the part of the cases that the test runs
        int part;
        string qore_bin;
        string env;
        string script = get_script_dir() + "/weak-object-arguments.q";
        #! the output of the AST interpreter
        string expected;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);

        addPartCase(1, "ast, ir, jit, tiered and the IR tier", \modesTest());
        addPartCase(1, "the output of the AST interpreter", \outputTest());
        addPartCase(2, "jit from the first call", \jitTest());
        addPartCase(3, "qcc -O0", \aotTest(), (0,));
        addPartCase(4, "qcc -O3", \aotTest(), (3,));
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! sets the output that every mode is compared with
    private setExpected() {
        expected = run("ast", DefaultEnv);
    }

    modesTest() {
        setExpected();
        # every execution mode with the default thresholds
        foreach string mode in (("ir", "jit", "tiered")) {
            compare(run(mode, DefaultEnv), mode);
        }
        # the functions run on the IR tier from their first call
        compare(ExecModeHarness::run_ir_tier_stdout(command("tiered")), ExecModeHarness::IRTierName);
    }

    jitTest() {
        setExpected();
        # native code from the first call
        compare(ExecModeHarness::run_stdout(command("jit")), "jit (synchronous)");
    }

    #! the AST interpreter's own output, in a case of its own: a wrong text does not end the comparison of the modes
    outputTest() {
        string out = run("ast", DefaultEnv);
        foreach string text in (Expected) {
            assertTrue(out.find(text) >= 0, "the AST interpreter prints: " + text);
        }
    }

    #! an executable of qcc
    aotTest(int opt) {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        setExpected();
        TmpDir dir("weak-object-arguments-");
        string exe = sprintf("%s/rows-O%d", dir.path, opt);
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s -O%d -o %s %s", env,
            qcc_bin, opt, exe, script));
        assertEq(0, r.rc, sprintf("qcc -O%d compiles the script: %s", opt, r.out));
        assertTrue(is_file(exe));
        compare(runCommand(sprintf("%s %s %d", env, exe, Rounds), DefaultEnv), sprintf("qcc -O%d", opt));
    }

    private string command(string mode) {
        return sprintf("%s %s --exec-mode=%s %s %d", env, qore_bin, mode, script, Rounds);
    }

    private string run(string mode, string run_env) {
        return runCommand(command(mode), run_env);
    }

    #! returns the output of a run, which must end normally: a fault at exit leaves the output complete
    private string runCommand(string cmd, string run_env) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(cmd, NOTHING, run_env);
        assertEq(0, r.rc, "the exit status of " + cmd);
        return r.out;
    }

    #! compares an output with that of the AST interpreter, and shows only the lines that differ
    private compare(string out, string label) {
        list<string> exp = expected.split("\n");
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
