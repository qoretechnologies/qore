# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the BackgroundCallingProgram-<n>.qtest tests: each runs one part of them, so that each takes a short time,
# and together they run every case (see addPartCase())

%requires ../../TestInterpreter.qm
%requires ../../ExecModeHarness.qm

#! Test for issue #9827: module code has the same state in each form of a call, in each execution mode
/** The frames in which the IR interpreter runs the expression of background, the code of handlers and a function that the
    JIT does not compile have the current Program, as with the AST interpreter.  The programs call module code in each form
    several times and print its state, which is the same in each mode.
*/
public class BackgroundCallingProgramBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin = realpath(TestInterpreter::qore_interpreter());
        string lib_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        string dir = get_script_dir() + "/background-calling-program";
        string probe = dir + "/background-calling-program.q";
        string domain_probe = dir + "/calling-program-domains.q";

        const Forms = ("function", "function, closure argument", "public function", "static method",
            "static method, closure argument", "method", "method, closure argument", "closure", "closure, closure argument",
            "function reference", "function reference, closure argument", "static method reference", "method reference",
            "variable in a hash", "member", "call_function()", "call_object_method()", "expression", "on_exit handler",
            "on_error handler", "on_error handler in the thread's function", "on_success handler");
    }

    constructor(string name, int part) : Test(name, "1.0", \ARGV) {
        self.part = part;

        addPartCase(1, "execution modes", \modeTest());
        addPartCase(1, "the IR tier", \irTierTest());
        addPartCase(1, "debugger events", \debuggerTest());
        addPartCase(2, "qcc -O0 executable", \aotTest(), "-O0");
        addPartCase(2, "qcc -O3 executable", \aotTest(), "-O3");
        addPartCase(3, "functional domains, interpreters", \domainTest(), (("ast", "ir"),));
        addPartCase(3, "functional domains, the IR tier", \domainIrTierTest());
        addPartCase(3, "functional domains, code that the JIT does not compile", \domainNotCompiledTest());
        addPartCase(4, "functional domains, native code", \domainTest(), (("jit", "tiered"),));
        addPartCase(5, "functional domains, qcc -O0", \domainAotTest(), "-O0");
        addPartCase(6, "functional domains, qcc -O3", \domainAotTest(), "-O3");
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private static list<string> getExpected() {
        list<string> rv;
        for (int start = 1; start <= 3; ++start) {
            foreach string sandbox in ("no sandbox", "sandbox") {
                foreach string form in (Forms) {
                    push rv, sprintf("%s, start %d, %s: ran, for 0, restricted %y", sandbox, start, form,
                        sandbox == "sandbox");
                }
                # in a thread of sandboxed code, a closure and an object add the sandbox that they were created with, so that
                # its state is another one than that of the call that started it
                push rv, sprintf("%s, start %d, code of the Program: %s", sandbox, start, sandbox == "sandbox"
                    ? "ran PERMISSION-DENIED ran" + strmul(" PERMISSION-DENIED", 5) : "ran" + strmul(" ran", 7));
                # module code records the application of a sandboxed caller only; the options of the caller apply in both
                # modules
                push rv, sprintf("%s, start %d, module code called by it: %s", sandbox, start, sandbox == "sandbox"
                    ? "application/refused" + strmul(" application/refused", 5)
                    : "none/allowed" + strmul(" none/allowed", 5));
                push rv, sprintf("%s, start %d, own context: ran%s", sandbox, start, strmul(" ran", 4));
                push rv, sprintf("%s, start %d, context of another Program: %s", sandbox, start, sandbox == "sandbox"
                    ? "PERMISSION-DENIED" + strmul(" PERMISSION-DENIED", 4) : "ran" + strmul(" ran", 4));
                # the Program and the module code that it calls cancel the timers of each other
                push rv, sprintf("%s, start %d, timers canceled: yes%s", sandbox, start, strmul(" yes", 9));
            }
        }
        return rv;
    }

    private string command(string cmd, string module_dir = dir) {
        *string path = ENV.QORE_MODULE_DIR;
        return sprintf("env LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s QORE_MODULE_DIR=%s%s %s", lib_dir, lib_dir,
            lib_dir, module_dir, path.val() ? ":" + path : "", cmd);
    }

    private check(hash<ExecModeHarness::ModeRunResult> r, string label) {
        assertEq(0, r.rc, label + ": exit status: " + r.stderr);
        assertEq(getExpected(), (select r.stdout.split("\n"), $1 != ""), label);
        assertEq("", r.stderr, label + ": standard error");
    }

    #! compiles the modules with qcc into a directory
    private compileModules(string qcc, string level, string target) {
        foreach string mod in ("BackgroundCalledLib", "BackgroundCallingLib") {
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(sprintf("%s %s --module -o %s %s",
                qcc, level, target + "/" + mod + ".qmod", dir + "/" + mod + ".qm"), target + ":" + dir));
            assertEq(0, r.rc, r.out);
            assertTrue(is_file(target + "/" + mod + ".qmod"), r.out);
        }
    }

    modeTest() {
        foreach string mode in (ExecModeHarness::ExecModes) {
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(
                sprintf("%s --exec-mode=%s %s", qore_bin, mode, probe)));
            ExecModeHarness::check_native(r);
            check(r, mode);
        }
    }

    irTierTest() {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(
            sprintf("%s --exec-mode=tiered %s", qore_bin, probe)), NOTHING, ExecModeHarness::IRTierEnv);
        check(r, ExecModeHarness::IRTierName);
    }

    aotTest(string level) {
        string qcc = TestInterpreter::require_qcc_compiler();
        TmpDir tmp("qore-background-calling-");
        string exe = tmp.path + "/probe";
        compileModules(qcc, level, tmp.path);
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(sprintf("%s %s -o %s %s", qcc, level,
            exe, probe), tmp.path));
        assertEq(0, r.rc, r.out);
        check(ExecModeHarness::run_command(command(exe, tmp.path)), "qcc " + level);
        # the module's source, run by the runtime of the executable
        check(ExecModeHarness::run_command(command(exe)), "qcc " + level + ", module source");
    }

    #! checks the output of the program of the functional domains against that of the AST interpreter
    private checkDomains(hash<ExecModeHarness::ModeRunResult> r, string label, string expected) {
        assertEq(0, r.rc, label + ": exit status: " + r.stderr);
        assertEq(expected, r.stdout, label);
        assertEq("", r.stderr, label + ": standard error");
    }

    #! the code of the threads and of the handlers makes the same debugger events in each mode
    debuggerTest() {
        string expected;
        foreach string mode in (ExecModeHarness::ExecModes) {
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(
                sprintf("%s --exec-mode=%s %s", qore_bin, mode, dir + "/calling-program-debugger.q")));
            if (mode == "ast") {
                expected = r.stdout;
                # a thread that calls look() makes the events of this function only
                assertRegex("(?m)^steps form 0 thread: attach enter:3 step:3 step:3 step:4 leave:3 exit detach$", expected);
                assertRegex("(?m)^run form 0 thread: attach breakpoint:3 exit detach$", expected);
            }
            checkDomains(r, mode, expected);
        }
    }

    #! returns the output of the program of the functional domains with the AST interpreter, which every run must have
    private string getDomains() {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(sprintf("%s --exec-mode=ast %s",
            qore_bin, domain_probe)));
        assertEq(0, r.rc, "ast: exit status: " + r.stderr);
        # each form gives the result of a direct call
        assertEq((), (select r.stdout.split("\n"), $1 =~ /direct call:/), "the forms of a call");
        assertRegex("(?m)^external information, call 4: application, INVALID-FUNCTION-ACCESS, [0-9]+ forms$",
            r.stdout, "the state of the domain in the second module");
        return r.stdout;
    }

    #! module code and a module that it calls have the same state in each form of a call, in each mode and in each call
    domainTest(list<string> modes) {
        string expected = getDomains();
        foreach string mode in (modes) {
            checkDomains(ExecModeHarness::run_command(command(sprintf("%s --exec-mode=%s %s", qore_bin, mode,
                domain_probe))), mode, expected);
        }
    }

    domainIrTierTest() {
        checkDomains(ExecModeHarness::run_command(command(sprintf("%s --exec-mode=tiered %s", qore_bin, domain_probe)),
            NOTHING, ExecModeHarness::IRTierEnv), ExecModeHarness::IRTierName, getDomains());
    }

    #! native code that is over the budget is not compiled: the functions and the top-level code run with the IR interpreter
    domainNotCompiledTest() {
        checkDomains(ExecModeHarness::run_command(command(sprintf("env QORE_JIT_MAX_LLVM_INSTRUCTIONS=1 %s --exec-mode=jit "
            "%s", qore_bin, domain_probe))), "jit, nothing compiled", getDomains());
    }

    domainAotTest(string level) {
        string expected = getDomains();
        string qcc = TestInterpreter::require_qcc_compiler();
        TmpDir tmp("qore-calling-domains-");
        string exe = tmp.path + "/probe";
        compileModules(qcc, level, tmp.path);
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command(sprintf("%s %s -o %s %s", qcc,
            level, exe, domain_probe), tmp.path));
        assertEq(0, r.rc, r.out);
        checkDomains(ExecModeHarness::run_command(command(exe, tmp.path)), "qcc " + level, expected);
        # the modules compiled with qcc, used by a program that is not
        foreach string mode in (("ast", "tiered")) {
            checkDomains(ExecModeHarness::run_command(command(sprintf("%s --exec-mode=%s %s", qore_bin, mode,
                domain_probe), tmp.path)), "modules of qcc " + level + ", " + mode, expected);
        }
    }
}
