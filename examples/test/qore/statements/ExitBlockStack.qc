# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the ExitBlockStack-<n>.qtest tests: parts 1, 3 and 5 run the programs in the execution modes, parts 2 and
# 4 as executables that qcc compiled, and part 6 tests the limits of sandboxes and has the other cases of qcc -O3, so
# that each takes a short time

#! Exit blocks (on_exit, on_success, on_error) run to their end wherever the stack limit is exceeded
/** The programs in exit-block-stack/ call functions with exit blocks at each offset near the end of the stack in each
    execution mode and as qcc-compiled executables
*/
class ExitBlockStackBase inherits QUnit::Test {
    public {
        #! the options of qcc for the executables
        const Optimizations = ("-O0", "-O3");

        #! the stack sizes of the threads that exit-block-stack.q runs in, with its paddings, its levels and a
        #! sandbox's stack limit
        const Runs = {
            "128 KB": "131072 8 12",
            "256 KB": "262144 8 40",
            "1 MB": "1048576 8 40",
            "a sandbox with 192 KB": "1048576 8 40 196608",
            # the thread's own limit is the one in force
            "a sandbox with 1 MB in 256 KB": "262144 8 16 1048576",
            # an outer sandbox's limit is far behind the inner one
            "a sandbox with 192 KB in one with 512 KB": "1048576 8 16 196608 524288",
            # the block cannot get more than the outer sandbox's limit
            "a sandbox with 1 MB in one with 192 KB": "2097152 8 16 1048576 196608",
            "a sandbox with 192 KB in one with 196 KB": "1048576 8 16 196608 200704",
        };

        #! the arguments of exit-block-limits.q, and if exit blocks get stack beyond the limit that their code has
        /** None gets stack beyond the limit of another call into a sandbox
        */
        const Limits = {
            "thread call 0 192000": True,
            # a sandbox's limit holds in a trusted build
            "thread build 0 192000": False,
            # the thread's own limit is in force, and the sandbox's is far behind it, or nearer than the step
            "own call 0 100000": True,
            "own call 0 2048": True,
            "own build 0 2048": True,
            "short call 0 100000": True,
            "nested call 800000 192000": True,
            "nested build 800000 192000": False,
            # the outer limit is nearer than the step
            "near call 800000 192000": True,
            # ... or the one in force
            "nested call 192000 800000": False,
            "nested call 192000 0": False,
            # the outer sandbox's code created the Program
            "created call 400000 200000": True,
            "created call 400000 400000": False,
            "created build 400000 400000": False,
            "back call 200000 800000": False,
            "back call 192000 400000": False,
            # the code of the sandbox that loads a module, called by the module's init closure
            "loader call 460000 400000": False,
            "loader-twice call 460000 400000": False,
            "loader build 460000 400000": False,
            "loader call 420000 400000": False,
            "loader call 350000 400000": False,
            "loader call 350000 0": False,
            "loader build 350000 0": False,
            # the module's init closure calls another sandbox
            "other call 100000 400000": True,
            "other call 0 400000": True,
            "other-back call 0 400000": True,
            # ... which has a limit of its own
            "other call 0 100000": False,
            "other build 100000 400000": False,
            # ... or runs destructors on their slice of the stack guard
            "destructor call 0 0": True,
            "destructor call 100000 0": True,
            # the inner sandbox's code calls code without a sandbox
            "callback call 800000 200000": True,
            "callback call 200000 210000": False,
            # ... or starts a thread
            "spawn call 400000 200000": True,
            "spawn call 200000 400000": False,
        };

        #! how a function runs in each execution mode: from the AST, from its IR or as native code
        const Tiers = {
            "ast": "ast",
            "ir": "ir",
            "jit": "native",
            "tiered": "native",
        };

        #! the functions of other Programs in each half of exit-block-stack-cases.q that report how they ran
        const TierCases = {
            "1": ("failures of 12 statements",),
            "2": ("3 functions that call each other", "24 functions that call each other",
                "blocks of two Programs"),
        };

        #! the numbers of calls after which a function runs in the IR interpreter and in native code
        const TierThresholds = ("1 1", "1 2", "2 2", "2 50", "1 200", "1 400", "200 400", "1 1000000");

        #! the time limit of a program in seconds: the longest needs about 80 s of CPU time in a debug build
        const RunLimit = 480;

        #! the exit status of a program that was killed at the limit
        const KilledStatus = 137;

        #! the runs in which an outer sandbox's limit does not leave a block its stack
        const Hard = ("a sandbox with 1 MB in one with 192 KB", "a sandbox with 192 KB in one with 196 KB");
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir;
        string timeout_cmd;
        TmpDir tmp("qore-exit-block-stack-");
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        timeout_cmd = ENV.QORE_TIMEOUT_EXECUTABLE ?? backquote(
            "command -v timeout 2>/dev/null || command -v gtimeout 2>/dev/null || true");
        trim timeout_cmd;
        # what is checked is the result in each mode, at stack sizes at which not all code is compiled
        ExecModeHarness::set_default_check(ExecModeHarness::NativeCheck::None);

        foreach string mode in (ExecModeHarness::ExecModes) {
            string m = mode;
            addPartCase(6, "limits of sandboxes: " + m, sub () { checkLimits(m); });
            # the modes that compile the code take longer
            if (m == "tiered") {
                addPartCase(3, "exit blocks at the end of the stack: " + m, sub () { checkForms(m); });
                addPartCase(3, "cases of their own: " + m, sub () { checkCases(m); });
                continue;
            }
            if (m == "jit") {
                addPartCase(5, "exit blocks at the end of the stack: " + m, sub () { checkForms(m); });
                addPartCase(5, "cases of their own: " + m, sub () { checkCases(m); });
                continue;
            }
            addPartCase(1, "exit blocks at the end of the stack: " + m, sub () { checkForms(m); });
            addPartCase(1, "cases of their own: " + m, sub () { checkCases(m); });
        }
        addPartCase(3, "functions that change to native code", \checkTiers());
        foreach string opt in (Optimizations) {
            string o = opt;
            if (o == "-O3") {
                addPartCase(4, "exit blocks at the end of the stack: qcc " + o, sub () { checkForms(o); });
                addPartCase(6, "cases of their own: qcc " + o, sub () { checkCases(o); });
                continue;
            }
            addPartCase(2, "exit blocks at the end of the stack: qcc " + o, sub () { checkForms(o); });
            addPartCase(2, "cases of their own: qcc " + o, sub () { checkCases(o); });
        }
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! runs a program in an execution mode, or as an executable compiled with an option of qcc
    private string runProgram(string name, string mode, string args) {
        string source = get_script_dir() + "/exit-block-stack/" + name + ".q";
        string prefix = getLimitPrefix()
            + sprintf("env LD_LIBRARY_PATH='%s' DYLD_LIBRARY_PATH='%s' ", libqore_dir, libqore_dir);
        if (name == "exit-block-limits") {
            # the modules that it loads
            prefix += sprintf("QORE_MODULE_DIR='%s/../misc/module-loader/stopped-module-load:%s' ", get_script_dir(),
                ENV.QORE_MODULE_DIR ?? "");
        }
        if (mode !~ /^-/) {
            return runLimited(sprintf("%s'%s' -b --exec-mode=%s '%s' %s", prefix, qore_bin, mode, source, args));
        }
        string exe = tmp.path + "/" + name + mode;
        if (!is_file(exe)) {
            hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf(
                "%senv QORE_LIBDIR='%s' '%s' %s -o '%s' '%s'", prefix, libqore_dir, dirname(qore_bin) + "/qcc", mode,
                exe, source));
            assertTrue(is_file(exe), "qcc " + mode + ": " + r.out);
        }
        return runLimited(sprintf("%s'%s' -b %s", prefix, exe, args));
    }

    #! returns the start of a command that ends the program at its time limit
    private string getLimitPrefix() {
        return timeout_cmd ? sprintf("%s -s KILL %d ", timeout_cmd, RunLimit) : "";
    }

    #! runs a command and returns its output
    /** A program that was killed at its time limit wrote only a part of its lines: it is reported as that, and not as
        a program whose blocks did not run
    */
    private string runLimited(string command) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(command);
        ExecModeHarness::check_loader_warnings(r);
        if (r.rc == KilledStatus) {
            throw "EXIT-BLOCK-STACK-TIME-LIMIT", sprintf("the program was killed, as at its time limit of %d s: %s: "
                "output: %s", RunLimit, command, r.out);
        }
        return r.out;
    }

    private checkForms(string mode) {
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("Qore library was not built with stack protection support");
        }
        foreach hash<auto> run in (Runs.pairIterator()) {
            int count = 0;
            foreach string line in (runProgram("exit-block-stack", mode, run.value).split("\n")) {
                if (!line.val()) {
                    continue;
                }
                # split() leaves out an empty last field
                list<string> l = (line + "|").split("|");
                string label = sprintf("%s, %s: %s", mode, run.key, line);
                assertEq(5, l.size(), label);
                ++count;
                assertGt(10, l[1].toInt(), label);
                # every block did its work, once; a destructor is not started at all at the end of the stack in a call
                # into a sandbox with a stack size limit
                if (!inlist(run.key, Hard) && (run.key !~ /sandbox/ || l[0] !~ /^object/)) {
                    assertEq("0", l[2], label);
                }
                assertEq("0", l[3], label);
                # with 128 KB, compiled functions have less than the reserve at every offset: they are all refused
                assertRegex(l[0] =~ /^rethrow/ ? "^(STACK-LIMIT-EXCEEDED,OTHER|OTHER,STACK-LIMIT-EXCEEDED|OTHER)$"
                    : l[0] !~ /^exception before/ ? "^(STACK-LIMIT-EXCEEDED)?$"
                    : run.key == "128 KB" ? "^TEST(,STACK-LIMIT-EXCEEDED)?$|^STACK-LIMIT-EXCEEDED(,TEST)?$"
                    : "^TEST(,STACK-LIMIT-EXCEEDED)?$|^STACK-LIMIT-EXCEEDED,TEST$", l[4], label);
            }
            assertEq(30, count, mode + ", " + run.key);
        }
    }

    #! the stack that exit blocks get ends at the limits of the other calls into sandboxes
    private checkLimits(string mode) {
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("Qore library was not built with stack protection support");
        }
        if (!HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library");
        }
        foreach hash<auto> i in (Limits.pairIterator()) {
            assertEq(sprintf("%y|False||%s\n", i.value, Tiers{mode}), runProgram("exit-block-limits", mode, i.key),
                mode + ": " + i.key);
        }
    }

    #! a block is the same one for the count of the failures in the interpreter and in native code
    private checkTiers() {
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("Qore library was not built with stack protection support");
        }
        foreach string thresholds in (TierThresholds) {
            (string ir, string jit) = thresholds.split(" ");
            string out = runLimited(sprintf("env LD_LIBRARY_PATH='%s' DYLD_LIBRARY_PATH='%s' "
                "QORE_JIT_SYNC_COMPILE=1 QORE_IR_THRESHOLD=%s QORE_JIT_THRESHOLD=%s %s'%s' -b --exec-mode=tiered "
                "'%s/exit-block-stack/exit-block-tiers.q'", libqore_dir, libqore_dir, ir, jit,
                getLimitPrefix(), qore_bin, get_script_dir()));
            assertEq(strmul("STACK-LIMIT-EXCEEDED|bx\n", 3), out, "thresholds " + thresholds);
        }
    }

    #! each line of the program is "case|result|expected result"
    private checkCases(string mode) {
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("Qore library was not built with stack protection support");
        }
        # each half has a time limit of its own
        foreach int half in ((1, 2)) {
            list<string> names = ();
            list<string> tier_names = ();
            foreach string line in (runProgram("exit-block-stack-cases", mode, half.toString()).split("\n")) {
                if (*list<*string> t = regex_extract(line, "^tier: ([a-z]+): (.*)$")) {
                    tier_names += t[1];
                    # the code of the other Programs is not compiled by qcc: it is compiled as in the default mode
                    if (Tiers{mode}) {
                        assertEq(Tiers{mode}, t[0], mode + ": " + line);
                    }
                    continue;
                }
                # the exception that ends a thread is reported without the separator
                if (line !~ /\|/) {
                    continue;
                }
                list<string> l = (line + "|").split("|");
                assertEq(3, l.size(), mode + ": " + line);
                names += l[0];
                if (l[0] =~ /all are counted/ && (mode == "jit" || mode == "tiered")) {
                    # a recursion whose function is compiled meanwhile can raise the exception of its end more than
                    # once
                    assertGe(l[2].toInt(), l[1].toInt(), mode + ": " + l[0]);
                    continue;
                }
                assertEq(l[2], l[1], mode + ": " + l[0]);
            }
            string label = sprintf("%s, half %d", mode, half);
            assertEq("end", names.last(), label + ": the program ran to its end");
            assertEq(half == 1 ? 60 : 78, names.size(), label);
            assertEq(HAVE_LIBRARY_DEBUGGING ? TierCases{half} : (), tier_names, label + ": the other Programs");
        }
    }
}
