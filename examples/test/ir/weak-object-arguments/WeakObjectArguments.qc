# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! an object that is given to a parameter through a weakly assigned local lives as in the AST interpreter
/** The read of the local gives the caller no reference to the object.  A call in native code handed over a reference
    that the caller did not have, so that the object could be destroyed while another variable held it, and the entry of
    a function made by qcc held no reference to an object that it only reads, so that the object could be destroyed
    while the function used it.  The whole output of the program, with the place where each object is destroyed, must be
    that of the AST interpreter in every execution mode.

    The rows of weak-object-arguments.q have a local without a declared type, and the arguments of such a call are
    bound when the call runs.  The rows of weak-object-direct-calls.q have a local of a declared type, so that native
    code calls the function directly; directCallsTest() checks that in the code that qcc makes.  One of these rows gives
    a list whose type is not proven to a parameter with a declared type; its arguments can be bound.

    The rows of weak-closure-variable-arguments.q have a local that a closure uses as well.  Its read always takes a
    reference, which the call hands over to the parameter: an object, also one in a hash or a list, is destroyed when
    the function releases it, as in the AST interpreter, and not when the call returns.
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

        #! parts of the output of the AST interpreter for the rows whose calls are direct
        const DirectExpected = (
            # the global variable keeps the object after the call; the lists, which the function took over, are gone
            "destroyed 100\ntaken_read 1 held\ndestroyed 1\nreleased\n",
            "dropped\ndestroyed 100\ndestroyed 1\ntaken_read_drop 1 not held\nreleased\n",
            "dropped\ndestroyed 100\ndestroyed 1\ntaken_static 1 not held\nreleased\n",
            "destroyed 100\nbound_read 1 held\ndestroyed 1\nreleased\n",
            "borrowed_read 1 held\ndestroyed 1\nreleased\n",
            "dropped\ndestroyed 1\nborrowed_read_drop 1 not held\nreleased\n",
            "dropped\nborrowed_give_back 1 not held\nreleased\ndestroyed 1\n",
            "dropped\ndestroyed 1\nROW: raised 1\nborrowed_raise 0 not held\nreleased\n",
        );

        #! parts of the output of the AST interpreter for the rows with a local that a closure uses as well
        const ClosureExpected = (
            # the parameter is a copy, which is the last holder of the object in the hash or list
            "dropped\ndestroyed 1\nwritten 7\nhash_item not held\n",
            "dropped\ndestroyed 1\nwritten 7\nlist_item not held\n",
            # the variable that holds the hash is not changed
            "hash_held 2 1 1\n",
            # the write of the parameter releases the object
            "dropped\ndestroyed 1\nwritten 7\nobject 1 not held\n",
            "dropped\ndestroyed 1\nwritten 7\nobject_auto 1 not held\n",
            "dropped\ndestroyed 1\nwritten 7\nobject_raise ROW: raised 1\n",
            "written 7\nobject_held 1 1\ndestroyed 1\ndropped\n",
        );

        #! the rows whose function takes over the lists, but not the object, with the function that each one calls
        const TakenRows = {
            "row_taken_read": "taken_read",
            "row_taken_read_drop": "taken_read_drop",
            "row_taken_object": "taken_read_drop",
            "row_taken_static": "Calls___static_taken_static",
            "row_taken_method": "Calls__taken_method",
        };

        #! the rows whose call can bind its arguments, with the function that each one calls
        /** The list is given to a parameter with a declared type, and the type of a list with evaluated elements is not
            proven.
        */
        const BoundRows = {
            "row_bound_read": "bound_read",
        };

        #! the rows whose function borrows the object, with the function that each one calls
        const BorrowedRows = {
            "row_borrowed_read": "borrowed_read",
            "row_borrowed_read_drop": "borrowed_read_drop",
            "row_borrowed_give_back": "borrowed_give_back",
            "row_borrowed_raise": "borrowed_raise",
            "row_borrowed_beside": "borrowed_beside",
        };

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

        if (part == 5) {
            script = get_script_dir() + "/weak-object-direct-calls.q";
        } else if (part == 6) {
            script = get_script_dir() + "/weak-closure-variable-arguments.q";
        }

        addPartCase(1, "ast, ir, jit, tiered and the IR tier", \modesTest());
        addPartCase(1, "the output of the AST interpreter", \outputTest(), (Expected,));
        addPartCase(2, "jit from the first call", \jitTest());
        addPartCase(3, "qcc -O0", \aotTest(), (0,));
        addPartCase(4, "qcc -O3", \aotTest(), (3,));
        addPartCase(5, "direct calls: ast, ir, jit, tiered and the IR tier", \modesTest());
        addPartCase(5, "direct calls: the output of the AST interpreter", \outputTest(), (DirectExpected,));
        addPartCase(5, "direct calls: jit from the first call", \jitTest());
        addPartCase(5, "direct calls: qcc -O0", \aotTest(), (0,));
        addPartCase(5, "direct calls: qcc -O3", \aotTest(), (3,));
        addPartCase(5, "direct calls: the code that qcc makes", \directCallsTest());
        addPartCase(6, "closure variable: ast, ir, jit, tiered and the IR tier", \modesTest());
        addPartCase(6, "closure variable: the output of the AST interpreter", \outputTest(), (ClosureExpected,));
        addPartCase(6, "closure variable: jit from the first call", \jitTest());
        addPartCase(6, "closure variable: qcc -O0", \aotTest(), (0,));
        addPartCase(6, "closure variable: qcc -O3", \aotTest(), (3,));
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
    outputTest(list<auto> texts) {
        string out = run("ast", DefaultEnv);
        foreach string text in (texts) {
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

    #! the code of each row contains the direct call of its function, which hands over the right references
    /** Without this check, the rows would pass without a direct call: the call that binds its arguments when it runs
        gives the same output.  For a parameter that is borrowed, the code only shows that the entry calls the function
        that takes the reference; the output of the row shows that the object lives.
    */
    directCallsTest() {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        TmpDir dir("weak-object-arguments-");
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s QORE_DUMP_IR_BEFORE_OPT=1 %s "
            "-O0 -o %s/rows %s", env, qcc_bin, dir.path, script));
        assertEq(0, r.rc, "qcc compiles the script");
        hash<string, string> bodies = getBodies(r.stderr);

        # each row's functions are in the lists above
        assertEq(sort(keys (TakenRows + BoundRows + BorrowedRows)), sort(keys getRows(bodies)), "the rows");
        foreach hash<auto> row in (TakenRows.pairIterator()) {
            list<string> calls = getDirectCalls(getRows(bodies){row.key} ?? "", row.value);
            # a direct call that hands over the second and third arguments, the lists, and not the first one, the object
            assertEq(("011",), (map $1 =~ x/\.own\.([01]+)$/[0] ?? "none", calls), row.key + " calls " + row.value);
        }
        foreach hash<auto> row in (BoundRows.pairIterator()) {
            # no direct call, or one that hands over the list and not the object
            foreach string call in (getDirectCalls(getRows(bodies){row.key} ?? "", row.value)) {
                assertRegex("\\.own\\.01$", call, row.key + " calls " + row.value);
            }
        }
        foreach hash<auto> row in (BorrowedRows.pairIterator()) {
            list<string> calls = getDirectCalls(getRows(bodies){row.key} ?? "", row.value);
            assertEq(1, calls.size(), row.key + " calls " + row.value);
            assertTrue((bodies{calls[0] ?? ""} ?? "").find("@qore_rt_weak_share_borrowed_param(") >= 0,
                row.value + " calls the function that takes the reference");
        }
    }

    #! returns the text of each function that a dump of LLVM IR defines, by the name of the function
    private hash<string, string> getBodies(string dump) {
        hash<string, string> rv();
        *string name;
        list<string> lines = ();
        foreach string line in (dump.split("\n")) {
            if (line.startsWith("define ")) {
                name = (line =~ x/@"?([^"(]+)"?\(/)[0];
                lines = ();
            } else if (name && line == "}") {
                rv{name} = lines.join("\n");
                remove name;
            } else if (name) {
                lines += line;
            }
        }
        return rv;
    }

    #! returns the text of the functions of the rows, with their fast entries, by the name of the row
    private hash<string, string> getRows(hash<string, string> bodies) {
        hash<string, string> rv();
        foreach string name in (keys bodies) {
            *list<*string> match = (name
                =~ x/^(?:Calls___static_)?(row_[a-z_]+)_int__h[0-9a-f]+(?:_fast_h[0-9a-f]+)?$/);
            if (*string row = match[0]) {
                rv{row} = (rv{row} ?? "") + bodies{name} + "\n";
            }
        }
        return rv;
    }

    #! returns the names of the entries of the function \a name that \a body calls directly
    private list<string> getDirectCalls(string body, string name) {
        list<string> rv = ();
        foreach string line in (body.split("\n")) {
            *string callee = (line =~ x/(?:call|invoke) [^@]*@"?([^"(]+)"?\(/)[0];
            if (callee && callee =~ /_fast_h[0-9a-f]+/ && callee.startsWith(name + "_")) {
                rv += callee;
            }
        }
        return rv;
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
