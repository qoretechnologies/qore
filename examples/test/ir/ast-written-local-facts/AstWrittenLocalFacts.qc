# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the AstWrittenLocalFacts-<n>.qtest tests: each runs one part of them, so that each takes a short time,
# and together they run every case (see addPartCase())

#! A local is assigned in an expression that the AST interpreter evaluates for compiled code
/** The reference expression of a foreach loop over a reference and the size of a sized buffer are evaluated by the AST
    interpreter in every execution mode; an assignment there has no IR instruction.  A member of a hash local read after
    such an expression must be read from the value that the local has then, with the check of its type, as the local may
    have no value or a value of another type: the code that qcc generates must not read it without that check, and the
    output must be that of the AST interpreter in every execution mode.  The plain forms check the ordinary values of
    the same expressions.  The handler rows assign a local in such code (also in the arguments of filled() and of the
    construction of a declared variable) in on_exit and on_error handlers that an exception runs; the reference rows
    make references that evaluate no code (to a local, to a list element and a hash path whose keys compiled code
    computes) and ones whose root is not a local (a member of self, an element of a global).  The destructor rows clear
    a local whose object raises an exception in its destructor in such expressions: the exception must end the function,
    or reach the catch block of a try block in the same function, as in the AST interpreter.
*/
class AstWrittenLocalFactsBase inherits QUnit::Test {
    public {
        #! the functions that assign the local in an expression of the AST interpreter, read after it
        const Written = ("ref_foreach", "ref_foreach_after", "ref_foreach_read", "buffer");

        #! a function that reads the member of a hash local that nothing assigns again: its read needs no check
        const Control = "control";

        #! the calls of the helpers that read a member of a hash without the check of its type
        const Unchecked = "@qore_rt_hash_key_(truthy|access_hash)(_prehashed)?(_throwing)?\\(";

        #! the output of the AST interpreter
        const Expected = "ref_foreach 0: 2 1 [[11, 12]]\n"
            "ref_foreach_after 0: 1 1 [[3, 6]]\n"
            "ref_foreach_read 0: 2 1\n"
            "buffer 0: 1 1 2\n"
            "control 0: 1 1 0\n"
            "ref_foreach_plain 0: [[1, 2], [3, 4]]\n"
            "buffer_plain 0: 1\n"
            "buffer_try 0: 1 2\n"
            "buffer_handler 0: 1 2, -\n"
            "ref_foreach_try 0: 1 [[2, 3]]\n"
            "ref_foreach_handler 0: 1 [[2, 3]], -\n"
            "buffer_two 0: 1 1 2\n"
            "ref_foreach_two 0: 1 1 [[2, 3]]\n"
            "loop_buffer 0: 1 null\n"
            "loop_ref 0: 1 null\n"
            "loop_construct 0: 1 null\n"
            "loop_buffer_try 0: 1 null\n"
            "loop_ref_try 0: 1 null\n"
            "decl_first 0: {a: 0} [1] 2\n"
            "operand_closure 0: {a: 2} 1 [3] 1 3 1\n"
            "new_buffer_first 0: 2 1\n"
            "loop_new_ref 0: 1 0\n"
            "int_buffer 0: 5 5\n"
            "float_buffer 0: 3.0 1\n"
            "int_buffer_then_read 0: 6 7 6\n"
            "bool_buffer 0: no 2\n"
            "param_buffer 0: 4\n"
            "int_buffer_try 0: ROW-ERR 6\n"
            "int_buffer_on_exit 0: exit 6\n"
            "int_foreach 0: [1, 2, 5] 2\n"
            "float_foreach 0: [1.0, 2.0, 5.0] 2.0\n"
            "param_foreach 0: [1, 3, 3] 1\n"
            "int_foreach_try 0: ROW-ERR 2\n"
            "int_foreach_on_exit 0: exit 2\n"
            "int_construct 0: 5\n"
            "do_while_hash 0: True 1 null\n"
            "lv_index_store 0: [5, 0, 0] 0\n"
            "lv_hash_key 0: {1: 1} 1\n"
            "lv_compound 0: [3, 1, 1] 0\n"
            "lv_preinc 0: [1, 0, 0, 0] 1\n"
            "lv_float 0: [5, 0, 0] 0.0\n"
            "lv_bool 0: no [7, 0]\n"
            "lv_param 0: [0, 9, 0, 0, 0] 1\n"
            "lv_remove 0: [\"1\", \"2\"] 0\n"
            "lv_delete 0: [\"1\", \"2\"] 0\n"
            "lv_push 0: [[1], [], []] 0\n"
            "lv_splice 0: [[2], [1, 2], [1, 2]] 0\n"
            "lv_extract 0: [1] [[2], [1, 2], [1, 2]] 0\n"
            "lv_try 0: ROW-ERR 1\n"
            "lv_on_exit 0: exit 1\n"
            "do_while_read_before 0: 1 True\n"
            "on_exit_assigns 0: in handler 6, after 6\n"
            "ctx_int 0: 5 3\n"
            "ctx_param 0: 4 2\n"
            "find_int 0: 5 [2, 3]\n"
            "ref_key_int 0: 5 [0, 0, 7]\n"
            "on_exit_exc 0: in handler 6, after 6\n"
            "on_error_exc 0: in handler 11, after 11\n"
            "on_error_float 0: in handler 2.25 False, after 2.25 False\n"
            "on_exit_param 0: in handler 2, after 2\n"
            "ref_self 0: 11 1 11\n"
            "ref_plain 0: 11 1\n"
            "ref_key_ops 0: [9, 0, 0] 0 0\n"
            "ref_path_ops 0: {a: {b: 20}} 0\n"
            "ref_global 0: [30, 0, 0] 0\n"
            "int_filled 0: 2 3\n"
            "hash_filled 0: 1 2\n"
            "value_filled 0: 3 3\n"
            "loop_filled 0: 1 null\n"
            "on_error_filled 0: in handler 4, after 4\n"
            "on_error_construct 0: in handler 8, after 8\n"
            "on_exit_construct 0: in handler 1.0, after 1.0\n"
            "construct_try 0: caught 1\n"
            "nested_handler 0: inner 6 outer 6, after 6\n"
            "on_error_string 0: in handler b0c, after b0c\n"
            "on_exit_list 0: in handler [0, 9], after [0, 9]\n"
            "on_error_string_read 0: in handler b0c (read b0), after b0c\n"
            "on_exit_list_read 0: in handler [0, 9] (read [0]), after [0, 9]\n"
            "ref_foreach 1: 0 null [[11, 12]]\n"
            "ref_foreach_after 1: 0 null [[3, 6]]\n"
            "ref_foreach_read 1: 0 null\n"
            "buffer 1: 0 null 2\n"
            "control 1: 1 1 1\n"
            "ref_foreach_plain 1: [[1, 2], [4, 5]]\n"
            "buffer_plain 1: 2\n"
            "buffer_try 1: handler null, catch null\n"
            "buffer_handler 1: ROW-ERROR, handler null\n"
            "ref_foreach_try 1: handler null, catch null\n"
            "ref_foreach_handler 1: ROW-ERROR, handler null\n"
            "buffer_two 1: handler null 1, catch null 1\n"
            "ref_foreach_two 1: handler null 1, catch null 1\n"
            "loop_buffer 1: 2 null\n"
            "loop_ref 1: 2 null\n"
            "loop_construct 1: 2 null\n"
            "loop_buffer_try 1: 2 null\n"
            "loop_ref_try 1: 2 null\n"
            "decl_first 1: {a: 1} [2] 3\n"
            "operand_closure 1: {a: 3} 2 [5] 2 5 2\n"
            "new_buffer_first 1: 2 2\n"
            "loop_new_ref 1: 2 0\n"
            "int_buffer 1: 6 6\n"
            "float_buffer 1: 4.5 1\n"
            "int_buffer_then_read 1: 7 8 7\n"
            "bool_buffer 1: no 2\n"
            "param_buffer 1: 5\n"
            "int_buffer_try 1: ROW-ERR 7\n"
            "int_buffer_on_exit 1: exit 7\n"
            "int_foreach 1: [4, 2, 3] 3\n"
            "float_foreach 1: [4.0, 2.0, 3.0] 3.0\n"
            "param_foreach 1: [1, 2, 5] 2\n"
            "int_foreach_try 1: ROW-ERR 3\n"
            "int_foreach_on_exit 1: exit 3\n"
            "int_construct 1: 6\n"
            "do_while_hash 1: True 2 null\n"
            "lv_index_store 1: [0, 5, 0] 1\n"
            "lv_hash_key 1: {2: 1} 2\n"
            "lv_compound 1: [1, 3, 1] 1\n"
            "lv_preinc 1: [0, 1, 0, 0] 2\n"
            "lv_float 1: [0, 5, 0] 1.0\n"
            "lv_bool 1: yes [0, 7]\n"
            "lv_param 1: [0, 0, 9, 0, 0] 2\n"
            "lv_remove 1: [\"0\", \"2\"] 1\n"
            "lv_delete 1: [\"0\", \"2\"] 1\n"
            "lv_push 1: [[], [1], []] 1\n"
            "lv_splice 1: [[1, 2], [2], [1, 2]] 1\n"
            "lv_extract 1: [1] [[1, 2], [2], [1, 2]] 1\n"
            "lv_try 1: ROW-ERR 2\n"
            "lv_on_exit 1: exit 2\n"
            "do_while_read_before 1: 1 True\n"
            "on_exit_assigns 1: in handler 7, after 7\n"
            "ctx_int 1: 8 3\n"
            "ctx_param 1: 5 2\n"
            "find_int 1: 8 [2, 3]\n"
            "ref_key_int 1: 6 [7, 0, 0]\n"
            "on_exit_exc 1: in handler 7, after 7\n"
            "on_error_exc 1: in handler 12, after 12\n"
            "on_error_float 1: in handler 3.25 False, after 3.25 False\n"
            "on_exit_param 1: in handler 4, after 4\n"
            "ref_self 1: 13 2 12\n"
            "ref_plain 1: 12 2\n"
            "ref_key_ops 1: [0, 10, 0] 1 1\n"
            "ref_path_ops 1: {a: {b: 21}} 1\n"
            "ref_global 1: [30, 31, 0] 1\n"
            "int_filled 1: 3 4\n"
            "hash_filled 1: null 2\n"
            "value_filled 1: 4 4\n"
            "loop_filled 1: 2 null\n"
            "on_error_filled 1: in handler 5, after 5\n"
            "on_error_construct 1: in handler 9, after 9\n"
            "on_exit_construct 1: in handler 3.0, after 3.0\n"
            "construct_try 1: caught 2\n"
            "nested_handler 1: inner 7 outer 7, after 7\n"
            "on_error_string 1: in handler b1c, after b1c\n"
            "on_exit_list 1: in handler [1, 9], after [1, 9]\n"
            "on_error_string_read 1: in handler b1c (read b1), after b1c\n"
            "on_exit_list_read 1: in handler [1, 9] (read [1]), after [1, 9]\n"
            "ref_foreach 2: 0 null [[11, 12]]\n"
            "ref_foreach_after 2: 0 null [[3, 6]]\n"
            "ref_foreach_read 2: 0 null\n"
            "buffer 2: 0 null 2\n"
            "control 2: 1 1 2\n"
            "ref_foreach_plain 2: [[3, 4], [3, 4]]\n"
            "buffer_plain 2: 3\n"
            "buffer_try 2: handler null, catch null\n"
            "buffer_handler 2: ROW-ERROR, handler null\n"
            "ref_foreach_try 2: handler null, catch null\n"
            "ref_foreach_handler 2: ROW-ERROR, handler null\n"
            "buffer_two 2: handler null 1, catch null 1\n"
            "ref_foreach_two 2: handler null 1, catch null 1\n"
            "loop_buffer 2: 3 null\n"
            "loop_ref 2: 3 null\n"
            "loop_construct 2: 3 null\n"
            "loop_buffer_try 2: 3 null\n"
            "loop_ref_try 2: 3 null\n"
            "decl_first 2: {a: 2} [3] 4\n"
            "operand_closure 2: {a: 4} 3 [7] 3 7 3\n"
            "new_buffer_first 2: 2 3\n"
            "loop_new_ref 2: 3 0\n"
            "int_buffer 2: 7 7\n"
            "float_buffer 2: 6.0 1\n"
            "int_buffer_then_read 2: 8 9 8\n"
            "bool_buffer 2: yes 1\n"
            "param_buffer 2: 6\n"
            "int_buffer_try 2: ROW-ERR 8\n"
            "int_buffer_on_exit 2: exit 8\n"
            "int_foreach 2: [1, 6, 3] 4\n"
            "float_foreach 2: [1.0, 6.0, 3.0] 4.0\n"
            "param_foreach 2: [4, 2, 3] 3\n"
            "int_foreach_try 2: ROW-ERR 4\n"
            "int_foreach_on_exit 2: exit 4\n"
            "int_construct 2: 7\n"
            "do_while_hash 2: True 3 null\n"
            "lv_index_store 2: [0, 0, 5] 2\n"
            "lv_hash_key 2: {3: 1} 3\n"
            "lv_compound 2: [1, 1, 3] 2\n"
            "lv_preinc 2: [0, 0, 1, 0] 3\n"
            "lv_float 2: [0, 0, 5] 2.0\n"
            "lv_bool 2: yes [0, 7]\n"
            "lv_param 2: [0, 0, 0, 9, 0] 3\n"
            "lv_remove 2: [\"0\", \"1\"] 2\n"
            "lv_delete 2: [\"0\", \"1\"] 2\n"
            "lv_push 2: [[], [], [1]] 2\n"
            "lv_splice 2: [[1, 2], [1, 2], [2]] 2\n"
            "lv_extract 2: [1] [[1, 2], [1, 2], [2]] 2\n"
            "lv_try 2: ROW-ERR 3\n"
            "lv_on_exit 2: exit 3\n"
            "do_while_read_before 2: 2 True\n"
            "on_exit_assigns 2: in handler 8, after 8\n"
            "ctx_int 2: 11 3\n"
            "ctx_param 2: 6 2\n"
            "find_int 2: 11 [2, 3]\n"
            "ref_key_int 2: 7 [0, 7, 0]\n"
            "on_exit_exc 2: in handler 8, after 8\n"
            "on_error_exc 2: in handler 13, after 13\n"
            "on_error_float 2: in handler 4.25 False, after 4.25 False\n"
            "on_exit_param 2: in handler 6, after 6\n"
            "ref_self 2: 15 3 13\n"
            "ref_plain 2: 13 3\n"
            "ref_key_ops 2: [0, 0, 11] 2 2\n"
            "ref_path_ops 2: {a: {b: 22}} 2\n"
            "ref_global 2: [30, 31, 32] 2\n"
            "int_filled 2: 4 5\n"
            "hash_filled 2: null 2\n"
            "value_filled 2: 5 5\n"
            "loop_filled 2: 3 null\n"
            "on_error_filled 2: in handler 6, after 6\n"
            "on_error_construct 2: in handler 10, after 10\n"
            "on_exit_construct 2: in handler 5.0, after 5.0\n"
            "construct_try 2: caught 3\n"
            "nested_handler 2: inner 8 outer 8, after 8\n"
            "on_error_string 2: in handler b2c, after b2c\n"
            "on_exit_list 2: in handler [2, 9], after [2, 9]\n"
            "on_error_string_read 2: in handler b2c (read b2), after b2c\n"
            "on_exit_list_read 2: in handler [2, 9] (read [2]), after [2, 9]\n";

        #! the output of the AST interpreter for the program of the destructor rows (dtorProgram())
        const DtorExpected = "dt_buffer 0: DTOR-ERR\n"
            "dt_foreach 0: DTOR-ERR\n"
            "dt_ref_key 0: DTOR-ERR\n"
            "dt_buffer_try 0: DTOR-ERR null\n"
            "dt_foreach_try 0: DTOR-ERR [1, 2, 3] null\n"
            "dt_ref_key_try 0: DTOR-ERR [0, 0, 0] null\n"
            "dt_foreach_read 0: DTOR-ERR [1, 2, 3] null True\n"
            "dt_buffer_read 0: DTOR-ERR null True\n"
            "dt_on_error_read 0: handler DTOR-ERR [1, 2, 3] null\n"
            "dt_by_ref 0: DTOR-ERR [1, 2, 3]\n"
            "dt_buffer 1: DTOR-ERR\n"
            "dt_foreach 1: DTOR-ERR\n"
            "dt_ref_key 1: DTOR-ERR\n"
            "dt_buffer_try 1: DTOR-ERR null\n"
            "dt_foreach_try 1: DTOR-ERR [1, 2, 3] null\n"
            "dt_ref_key_try 1: DTOR-ERR [0, 0, 0] null\n"
            "dt_foreach_read 1: DTOR-ERR [1, 2, 3] null True\n"
            "dt_buffer_read 1: DTOR-ERR null True\n"
            "dt_on_error_read 1: handler DTOR-ERR [1, 2, 3] null\n"
            "dt_by_ref 1: DTOR-ERR [1, 2, 3]\n"
            "dt_buffer 2: DTOR-ERR\n"
            "dt_foreach 2: DTOR-ERR\n"
            "dt_ref_key 2: DTOR-ERR\n"
            "dt_buffer_try 2: DTOR-ERR null\n"
            "dt_foreach_try 2: DTOR-ERR [1, 2, 3] null\n"
            "dt_ref_key_try 2: DTOR-ERR [0, 0, 0] null\n"
            "dt_foreach_read 2: DTOR-ERR [1, 2, 3] null True\n"
            "dt_buffer_read 2: DTOR-ERR null True\n"
            "dt_on_error_read 2: handler DTOR-ERR [1, 2, 3] null\n"
            "dt_by_ref 2: DTOR-ERR [1, 2, 3]\n";

        #! the environment of a run in which every function is compiled at its first call
        const JitEnv = "QORE_JIT_SYNC_COMPILE=1 QORE_JIT_THRESHOLD=1 QORE_IR_THRESHOLD=1";
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string qore_bin;
        string env;
        TmpDir dir;
        string script;
        #! the same program in a Program that cannot be debugged, whose native code has no debugger step events
        string script_no_debugging;
        #! the program of the destructor rows
        string dtor_script;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        qore_bin = TestInterpreter::qore_interpreter();
        string libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        env = sprintf("LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s QORE_LIBDIR=%s", libqore_dir, libqore_dir, libqore_dir);
        dir = new TmpDir("ast-written-local-facts-");
        script = dir.path + "/program.q";
        File f();
        f.open2(script, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(program());
        f.close();
        script_no_debugging = dir.path + "/program-no-debugging.q";
        f = new File();
        f.open2(script_no_debugging, O_CREAT | O_TRUNC | O_WRONLY);
        f.write("%no-debugging\n" + program());
        f.close();

        dtor_script = dir.path + "/dtor.q";
        f = new File();
        f.open2(dtor_script, O_CREAT | O_TRUNC | O_WRONLY);
        f.write(dtorProgram());
        f.close();

        addPartCase(1, "generated code", \codeTest());
        # each execution mode in a case of its own, so that every mode reports its output
        foreach string mode in (("ast", "ir")) {
            addPartCase(1, "execution mode " + mode, \modeTest(), mode);
        }
        foreach string mode in (("jit", "tiered")) {
            addPartCase(2, "execution mode " + mode, \modeTest(), mode);
        }
        addPartCase(2, "jit at the first call", \jitFirstCallTest(), False);
        addPartCase(2, "jit at the first call without debugging", \jitFirstCallTest(), True);
        # each optimization level in a case of its own, so that both report their output
        addPartCase(3, "executable -O0", \aotTest(), "-O0");
        addPartCase(3, "executable -O3", \aotTest(), "-O3");
        # the destructor rows in ast and ir only: native code runs the destructor of a local's old value later
        # (qore#10183)
        foreach string mode in (("ast", "ir")) {
            addPartCase(1, "destructor rows, execution mode " + mode, \dtorTest(), mode);
        }
        set_return_value(main());
    }

    #! adds a case of the part \a case_part if this test runs that part
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! the reads after the assignment call a helper that checks the type of the value
    codeTest() {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        string exe = dir.path + "/dump";
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s -O0 -o %s %s", env,
            qcc_bin, exe, script), NOTHING, "QORE_DUMP_LLVM_IR=1");
        assertEq(0, r.rc, "qcc: exit status");
        unlink(exe);
        # the unchecked helpers called by each function
        hash<string, int> unchecked;
        hash<string, bool> defined;
        *string fn;
        foreach string line in (r.stderr_lines) {
            if (line =~ /^define /) {
                # a function of the program, or another one (a helper, an outlined part), whose calls are not counted
                *list<*string> m = line =~ x/^define [^@]*@([a-z_]+?)_[a-z]*__h[0-9a-f]+/;
                fn = m[0];
                if (fn) {
                    defined{fn} = True;
                }
                continue;
            }
            if (fn && regex(line, Unchecked)) {
                ++unchecked{fn};
            }
        }
        foreach string name in (Written) {
            assertTrue(defined{name}, name + " is compiled");
            assertEq(NOTHING, unchecked{name}, name + ": no read without the check");
        }
        # the reads of the control function show that the check above sees reads without the type check
        assertTrue(unchecked{Control} > 0, Control + ": read without the check");
    }

    #! the output of the program in the execution mode \a mode
    modeTest(string mode) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s --exec-mode=%s %s",
            env, qore_bin, mode, script));
        assertEq(0, r.rc, mode + ": exit status");
        assertEq(Expected, r.stdout, mode);
    }

    #! the output of the program with every function compiled to native code at its first call, with the debugger's
    #! step events or without them (\a no_debugging)
    jitFirstCallTest(bool no_debugging) {
        string label = no_debugging ? " without debugging" : "";
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s --exec-mode=jit %s",
            env, qore_bin, no_debugging ? script_no_debugging : script), NOTHING, JitEnv);
        assertEq(0, r.rc, "jit at the first call" + label + ": exit status");
        assertEq(Expected, r.stdout, "jit at the first call" + label);
    }

    #! the output of the executable that qcc makes at the optimization level \a level
    aotTest(string level) {
        string qcc_bin = TestInterpreter::require_qcc_compiler();
        if (!is_file(qcc_bin)) {
            testSkip("qcc is not available at " + qcc_bin);
        }
        string exe = dir.path + "/program" + level;
        on_exit unlink(exe);
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s %s -o %s %s", env,
            qcc_bin, level, exe, script));
        assertTrue(is_file(exe), level + ": qcc compiles the program: " + r.out);
        r = ExecModeHarness::run_command(sprintf("%s %s", env, exe));
        assertEq(0, r.rc, level + ": exit status");
        assertEq(Expected, r.stdout, "qcc " + level);
    }

    #! the output of the program of the destructor rows in the execution mode \a mode
    dtorTest(string mode) {
        hash<ExecModeHarness::ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s %s --exec-mode=%s %s",
            env, qore_bin, mode, dtor_script));
        assertEq(0, r.rc, mode + ": exit status");
        assertEq(DtorExpected, r.stdout, mode);
    }

    #! returns the program of the destructor rows
    private static string dtorProgram() {
        return "%modern
%disable-all-warnings
# a local that holds an object whose destructor raises an exception is cleared in the size of a sized buffer and in
# the reference of a foreach loop, which the AST interpreter evaluates, and in the key of a reference, which compiled
# code computes: the exception is raised in the function that clears the local, which ends there
class Thrower {
    destructor() { throw \"DTOR-ERR\", \"destructor\"; }
}
string sub dt_buffer(int i) {
    *Thrower t = new Thrower();
    bool had = exists t;
    buffer<int64> b = buffer<int64>::sized((t = NOTHING) ? 1 : i + 1);
    return sprintf(\"no exception %d %y %y\", b.size(), t, had);
}
string sub dt_foreach(int i) {
    *Thrower t = new Thrower();
    bool had = exists t;
    list<int> l = (1, 2, 3);
    foreach int e in (\\l[(t = NOTHING) ? 0 : i]) {
        e += 1;
    }
    return sprintf(\"no exception %y %y %y\", l, t, had);
}
string sub dt_ref_key(int i) {
    *Thrower t = new Thrower();
    bool had = exists t;
    list<int> l = (0, 0, 0);
    reference<int> r = \\l[(t = NOTHING) ? 0 : i];
    r = 7;
    return sprintf(\"no exception %y %y %y\", l, t, had);
}
string sub dt_call(code c, int i) {
    try {
        return c(i);
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
}
# the same with the try block in the function that clears the local, which reads the local in its catch block
string sub dt_buffer_try(int i) {
    *Thrower t = new Thrower();
    try {
        buffer<int64> b = buffer<int64>::sized((t = NOTHING) ? 1 : i + 1);
        return sprintf(\"no exception %d %y\", b.size(), t);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %y\", ex.err, t);
    }
}
string sub dt_foreach_try(int i) {
    *Thrower t = new Thrower();
    list<int> l = (1, 2, 3);
    try {
        foreach int e in (\\l[(t = NOTHING) ? 0 : i]) {
            e += 1;
        }
        return sprintf(\"no exception %y %y\", l, t);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %y %y\", ex.err, l, t);
    }
}
string sub dt_ref_key_try(int i) {
    *Thrower t = new Thrower();
    list<int> l = (0, 0, 0);
    try {
        reference<int> r = \\l[(t = NOTHING) ? 0 : i];
        r = 7;
        return sprintf(\"no exception %y %y\", l, t);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %y %y\", ex.err, l, t);
    }
}
# the local is read before the try block, so that compiled code already holds its value when the foreach loop or the
# buffer clears it
string sub dt_foreach_read(int i) {
    *Thrower t = new Thrower();
    list<int> l = (1, 2, 3);
    bool had = exists t;
    try {
        foreach int e in (\\l[(t = NOTHING) ? 0 : i]) {
            e += 1;
        }
        return sprintf(\"no exception %y %y %y\", l, t, had);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %y %y %y\", ex.err, l, t, had);
    }
}
string sub dt_buffer_read(int i) {
    *Thrower t = new Thrower();
    bool had = exists t;
    try {
        buffer<int64> b = buffer<int64>::sized((t = NOTHING) ? 1 : i + 1);
        return sprintf(\"no exception %d %y %y\", b.size(), t, had);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %y %y\", ex.err, t, had);
    }
}
string sub dt_on_error_read(int i) {
    string s = \"\";
    *Thrower t = new Thrower();
    list<int> l = (1, 2, 3);
    bool had = exists t;
    try {
        on_error s += \"handler\";
        foreach int e in (\\l[(t = NOTHING) ? 0 : i]) {
            e += 1;
        }
    } catch (hash<ExceptionInfo> ex) {
        s += sprintf(\" %s %y %y\", ex.err, l, t);
    }
    return s;
}
# the same in a function without a try block that gets the list by reference
sub dt_loop_by_ref(int i, reference<list<int>> l) {
    *Thrower t = new Thrower();
    bool had = exists t;
    foreach int e in (\\l[(t = NOTHING) ? 0 : i]) {
        e += 1;
    }
}
string sub dt_by_ref(int i) {
    list<int> l = (1, 2, 3);
    try {
        dt_loop_by_ref(i, \\l);
        return sprintf(\"no exception %y\", l);
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %y\", ex.err, l);
    }
}
for (int i = 0; i < 3; ++i) {
    printf(\"dt_buffer %d: %s\\n\", i, dt_call(\\dt_buffer(), i));
    printf(\"dt_foreach %d: %s\\n\", i, dt_call(\\dt_foreach(), i));
    printf(\"dt_ref_key %d: %s\\n\", i, dt_call(\\dt_ref_key(), i));
    printf(\"dt_buffer_try %d: %s\\n\", i, dt_buffer_try(i));
    printf(\"dt_foreach_try %d: %s\\n\", i, dt_foreach_try(i));
    printf(\"dt_ref_key_try %d: %s\\n\", i, dt_ref_key_try(i));
    printf(\"dt_foreach_read %d: %s\\n\", i, dt_foreach_read(i));
    printf(\"dt_buffer_read %d: %s\\n\", i, dt_buffer_read(i));
    printf(\"dt_on_error_read %d: %s\\n\", i, dt_on_error_read(i));
    printf(\"dt_by_ref %d: %s\\n\", i, dt_by_ref(i));
}
";
    }

    #! returns the program
    private static string program() {
        return "%modern
%disable-all-warnings
hash<auto> sub mk() { return {\"a\": 1}; }
string sub ref_foreach(int i) {
    *hash<auto> h = mk();
    list<auto> l = ((1, 2),);
    int r = 0;
    auto v;
    foreach auto e in (\\l[(h = (i ? NOTHING : mk())) ? 0 : 0]) {
        e += 10;
        if (h.a) { r += 1; }
        v = h.a;
    }
    return sprintf(\"%d %y %y\", r, v, l);
}
string sub ref_foreach_after(int i) {
    *hash<auto> h = mk();
    list<auto> l = ((1, 2),);
    foreach auto e in (\\l[(h = (i ? NOTHING : mk())) ? 0 : 0]) {
        e *= 3;
    }
    int r = 0;
    if (h.a) { r = 1; }
    auto v = h.a;
    return sprintf(\"%d %y %y\", r, v, l);
}
string sub ref_foreach_read(int i) {
    *hash<auto> h = mk();
    list<auto> l = ((1, 2),);
    int r = 0;
    foreach auto e in (\\l[(h = (i ? NOTHING : mk())) ? 0 : 0]) {
        if (h.a) { r += 1; }
    }
    return sprintf(\"%d %y\", r, h.a);
}
string sub buffer(int i) {
    *hash<auto> h = mk();
    buffer<int64> b = buffer<int64>::sized((h = (i ? NOTHING : mk())) ? 2 : 2);
    int r = 0;
    if (h.a) { r = 1; }
    auto v = h.a;
    return sprintf(\"%d %y %d\", r, v, b.size());
}
string sub control(int i) {
    *hash<auto> h = mk();
    int r = 0;
    if (h.a) { r = 1; }
    auto v = h.a;
    return sprintf(\"%d %y %d\", r, v, i);
}
string sub ref_foreach_plain(int i) {
    list<auto> l = ((1, 2), (3, 4));
    foreach auto e in (\\l[i % 2]) {
        e += i;
    }
    return sprintf(\"%y\", l);
}
string sub buffer_plain(int i) {
    buffer<int64> b = buffer<int64>::sized(i + 1);
    return sprintf(\"%d\", b.size());
}
int sub thr() { throw \"ROW-ERROR\"; }
string sub buffer_try(int i) {
    *hash<auto> h = mk();
    string seen = \"-\";
    try {
        on_error { seen = sprintf(\"handler %y\", h.a); }
        buffer<int64> b = buffer<int64>::sized((h = (i ? NOTHING : mk())) ? 2 : thr());
        seen = sprintf(\"%y %d\", h.a, b.size());
    } catch (hash<ExceptionInfo> ex) {
        seen += sprintf(\", catch %y\", h.a);
    }
    return seen;
}
string sub buffer_handler(int i, reference<string> seen) {
    *hash<auto> h = mk();
    on_error { seen = sprintf(\"handler %y\", h.a); }
    buffer<int64> b = buffer<int64>::sized((h = (i ? NOTHING : mk())) ? 2 : thr());
    return sprintf(\"%y %d\", h.a, b.size());
}
string sub ref_foreach_try(int i) {
    *hash<auto> h = mk();
    list<auto> l = ((1, 2),);
    string seen = \"-\";
    try {
        on_error { seen = sprintf(\"handler %y\", h.a); }
        foreach auto e in (\\l[(h = (i ? NOTHING : mk())) ? 0 : thr()]) {
            e += 1;
        }
        seen = sprintf(\"%y %y\", h.a, l);
    } catch (hash<ExceptionInfo> ex) {
        seen += sprintf(\", catch %y\", h.a);
    }
    return seen;
}
string sub ref_foreach_handler(int i, reference<string> seen) {
    *hash<auto> h = mk();
    list<auto> l = ((1, 2),);
    on_error { seen = sprintf(\"handler %y\", h.a); }
    foreach auto e in (\\l[(h = (i ? NOTHING : mk())) ? 0 : thr()]) {
        e += 1;
    }
    return sprintf(\"%y %y\", h.a, l);
}
string sub outside(code c, int i) {
    string seen = \"-\";
    try {
        return c(i, \\seen) + \", \" + seen;
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s, %s\", ex.err, seen);
    }
}
string sub buffer_two(int i) {
    *hash<auto> h = mk();
    *hash<auto> g;
    string seen = \"-\";
    try {
        on_error { seen = sprintf(\"handler %y %y\", h.a, g.a); }
        g = mk();
        buffer<int64> b = buffer<int64>::sized((h = (i ? NOTHING : mk())) ? 2 : thr());
        seen = sprintf(\"%y %y %d\", h.a, g.a, b.size());
    } catch (hash<ExceptionInfo> ex) {
        seen += sprintf(\", catch %y %y\", h.a, g.a);
    }
    return seen;
}
string sub ref_foreach_two(int i) {
    *hash<auto> h = mk();
    *hash<auto> g;
    list<auto> l = ((1, 2),);
    string seen = \"-\";
    try {
        on_error { seen = sprintf(\"handler %y %y\", h.a, g.a); }
        g = mk();
        foreach auto e in (\\l[(h = (i ? NOTHING : mk())) ? 0 : thr()]) {
            e += 1;
        }
        seen = sprintf(\"%y %y %y\", h.a, g.a, l);
    } catch (hash<ExceptionInfo> ex) {
        seen += sprintf(\", catch %y %y\", h.a, g.a);
    }
    return seen;
}
string sub loop_buffer(int i) {
    *hash<auto> h = mk();
    int n = 0;
    while (h.a && n < 5) {
        ++n;
        buffer<int64> b = buffer<int64>::sized((h = (n > i ? NOTHING : mk())) ? 1 : 1);
    }
    return sprintf(\"%d %y\", n, h.a);
}
string sub loop_ref(int i) {
    *hash<auto> h = mk();
    list<auto> l = ((1,),);
    int n = 0;
    while (h.a && n < 5) {
        ++n;
        foreach auto e in (\\l[(h = (n > i ? NOTHING : mk())) ? 0 : 0]) {
        }
    }
    return sprintf(\"%d %y\", n, h.a);
}
string sub loop_construct(int i) {
    *hash<auto> h = mk();
    int n = 0;
    while (h.a && n < 5) {
        ++n;
        Counter c((h = (n > i ? NOTHING : mk())) ? 1 : 1);
    }
    return sprintf(\"%d %y\", n, h.a);
}
string sub loop_buffer_try(int i) {
    *hash<auto> h = mk();
    int n = 0;
    try {
        while (h.a && n < 5) {
            ++n;
            buffer<int64> b = buffer<int64>::sized((h = (n > i ? NOTHING : mk())) ? 1 : 1);
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return sprintf(\"%d %y\", n, h.a);
}
string sub loop_ref_try(int i) {
    *hash<auto> h = mk();
    list<auto> l = ((1,),);
    int n = 0;
    try {
        while (h.a && n < 5) {
            ++n;
            foreach auto e in (\\l[(h = (n > i ? NOTHING : mk())) ? 0 : 0]) {
            }
        }
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return sprintf(\"%d %y\", n, h.a);
}
# a typed hash and a typed list declared with an argument and a buffer constructed with new take the values of their
# operands: their expressions are not evaluated as code that can assign a local, first in a function, where no other
# instruction already ends the facts (found by ir/AOTFinalClosureInternalMethod); sized() has no operand
string sub decl_first(int i) {
    hash<string, int> h({\"a\": i});
    list<int> l(i + 1);
    buffer<int64> b = buffer<int64>::sized(i + 2);
    return sprintf(\"%y %y %d\", h, l, b.size());
}
string sub operand_closure(int i) {
    int x = 0;
    code c = int sub () { x = i + 1; return i + 2; };
    hash<string, int> h({\"a\": c()});
    string r = sprintf(\"%y %d\", h, x);
    list<int> l(c() + x);
    r += sprintf(\" %y %d\", l, x);
    buffer<int64> b = buffer<int64>::sized(c() + x);
    return r + sprintf(\" %d %d\", b.size(), x);
}
string sub new_buffer_first(int i) {
    buffer<int64> b = new buffer<int64>((i, i + 1));
    return sprintf(\"%d %y\", b.size(), b[1]);
}
# a reference to a local given to a constructor: the loop condition reads the local that the constructor assigned
class RefSetter {
    constructor(reference<int> r, int v) { r = v; }
}
string sub loop_new_ref(int i) {
    int x = 1;
    int n = 0;
    while (x && n < 5) {
        ++n;
        RefSetter s = new RefSetter(\\x, n > i ? 0 : 1);
    }
    return sprintf(\"%d %d\", n, x);
}
# a local or a parameter of type int, float or bool that such code assigns, read after it, in a catch block or in an
# on_exit handler; and a do-while loop whose condition reads a hash that the loop body assigns
int sub thr(int v) { throw \"ROW-ERR\", sprintf(\"%d\", v); }
class IntArg {
    constructor(int v) {}
}
string sub int_buffer(int i) {
    int x = 5;
    buffer<int64> b = buffer<int64>::sized(x += i);
    return sprintf(\"%d %d\", x, b.size());
}
string sub float_buffer(int i) {
    float x = 1.5;
    buffer<int64> b = buffer<int64>::sized((x *= (i + 2)) ? 1 : 0);
    return sprintf(\"%y %d\", x, b.size());
}
string sub int_buffer_then_read(int i) {
    int x = 5;
    buffer<int64> b = buffer<int64>::sized(x += i + 1);
    int y = x + 1;
    return sprintf(\"%d %d %d\", x, y, b.size());
}
string sub bool_buffer(int i) {
    bool t = True;
    buffer<int64> b = buffer<int64>::sized((t = (i > 1)) ? 1 : 2);
    if (t) {
        return sprintf(\"yes %d\", b.size());
    }
    return sprintf(\"no %d\", b.size());
}
int sub param_buffer(int i) {
    buffer<int64> b = buffer<int64>::sized(i += 3);
    return i + 1;
}
string sub int_buffer_try(int i) {
    int x = 5;
    try {
        buffer<int64> b = buffer<int64>::sized((x += i + 1) + thr(i));
        return \"no exception\";
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %d\", ex.err, x);
    }
}
string sub int_buffer_on_exit(int i) {
    string s = \"\";
    int x = 5;
    {
        on_exit s += sprintf(\"exit %d\", x);
        buffer<int64> b = buffer<int64>::sized(x += i + 1);
    }
    return s;
}
string sub int_foreach(int i) {
    int x = 1;
    list<int> l = (1, 2, 3);
    foreach int e in (\\l[(x += i + 1) % 3]) {
        e += x;
    }
    return sprintf(\"%y %d\", l, x);
}
string sub float_foreach(int i) {
    float x = 1.0;
    list<float> l = (1.0, 2.0, 3.0);
    foreach float e in (\\l[int(x += i + 1) % 3]) {
        e += x;
    }
    return sprintf(\"%y %y\", l, x);
}
string sub param_foreach(int i) {
    list<int> l = (1, 2, 3);
    foreach int e in (\\l[(i += 1) % 3]) {
        e += i;
    }
    return sprintf(\"%y %d\", l, i);
}
string sub int_foreach_try(int i) {
    int x = 1;
    list<int> l = (1, 2, 3);
    try {
        foreach int e in (\\l[((x += i + 1) + thr(i)) % 3]) {
        }
        return \"no exception\";
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %d\", ex.err, x);
    }
}
string sub int_foreach_on_exit(int i) {
    string s = \"\";
    int x = 1;
    list<int> l = (1, 2, 3);
    {
        on_exit s += sprintf(\"exit %d\", x);
        foreach int e in (\\l[(x += i + 1) % 3]) {
        }
    }
    return s;
}
string sub int_construct(int i) {
    int x = 5;
    IntArg a(x += i);
    return sprintf(\"%d\", x);
}
string sub do_while_hash(int i) {
    int n = 0;
    *hash<auto> h = {\"a\": True};
    bool first = h.a;
    do {
        ++n;
        buffer<int64> b = buffer<int64>::sized((h = (n > i ? NOTHING : {\"a\": True})) ? 1 : 0);
    } while (h.a && n < 5);
    return sprintf(\"%y %d %y\", first, n, h);
}
# a local or a parameter that the index or key of an lvalue assigns, read after it, in a catch block or in an
# on_exit handler
string sub lv_index_store(int i) {
    int x = 0;
    list<int> l = (0, 0, 0);
    l[x += i] = 5;
    return sprintf(\"%y %d\", l, x);
}
string sub lv_hash_key(int i) {
    int x = i;
    hash<string, int> h();
    h{sprintf(\"%d\", ++x)} = 1;
    return sprintf(\"%y %d\", h, x);
}
string sub lv_compound(int i) {
    int x = 0;
    list<int> l = (1, 1, 1);
    l[x += i] += 2;
    return sprintf(\"%y %d\", l, x);
}
string sub lv_preinc(int i) {
    int x = i;
    list<int> l = (0, 0, 0, 0);
    ++l[x++];
    return sprintf(\"%y %d\", l, x);
}
string sub lv_float(int i) {
    float x = 0.0;
    list<int> l = (0, 0, 0);
    l[int(x += i)] = 5;
    return sprintf(\"%y %y\", l, x);
}
string sub lv_bool(int i) {
    bool b = False;
    list<int> l = (0, 0);
    l[(b = (i > 0)) ? 1 : 0] = 7;
    if (b) {
        return sprintf(\"yes %y\", l);
    }
    return sprintf(\"no %y\", l);
}
string sub lv_param(int i) {
    list<int> l = (0, 0, 0, 0, 0);
    l[i += 1] = 9;
    return sprintf(\"%y %d\", l, i);
}
string sub lv_remove(int i) {
    int x = 0;
    hash<string, int> h = {\"0\": 0, \"1\": 1, \"2\": 2};
    remove h{string(x += i)};
    return sprintf(\"%y %d\", keys h, x);
}
string sub lv_delete(int i) {
    int x = 0;
    hash<string, int> h = {\"0\": 0, \"1\": 1, \"2\": 2};
    delete h{string(x += i)};
    return sprintf(\"%y %d\", keys h, x);
}
string sub lv_push(int i) {
    int x = 0;
    list<list<int>> ll = ((), (), ());
    push ll[x += i], 1;
    return sprintf(\"%y %d\", ll, x);
}
string sub lv_splice(int i) {
    int x = 0;
    list<list<int>> ll = ((1, 2), (1, 2), (1, 2));
    splice ll[x += i], 0, 1;
    return sprintf(\"%y %d\", ll, x);
}
string sub lv_extract(int i) {
    int x = 0;
    list<list<int>> ll = ((1, 2), (1, 2), (1, 2));
    list<int> r = extract ll[x += i], 0, 1;
    return sprintf(\"%y %y %d\", r, ll, x);
}
string sub lv_try(int i) {
    int x = 0;
    list<int> l = (0, 0, 0, 0);
    try {
        l[(x += i + 1) + thr(i)] = 5;
        return \"no exception\";
    } catch (hash<ExceptionInfo> ex) {
        return sprintf(\"%s %d\", ex.err, x);
    }
}
string sub lv_on_exit(int i) {
    string s = \"\";
    int x = 0;
    list<int> l = (0, 0, 0, 0);
    {
        on_exit s += sprintf(\"exit %d\", x);
        l[x += i + 1] = 5;
    }
    return s;
}
# a do-while loop whose body assigns a hash read before the loop, which its body reads again
hash<auto> sub dw_make() {
    return {\"a\": 1};
}
*hash<auto> sub dw_next(bool b) {
    return b ? {\"a\": 2} : NOTHING;
}
string sub do_while_read_before(int i) {
    *hash<auto> h = dw_make();
    bool c = h.a == 1;
    int n = 0;
    do {
        ++n;
        buffer<int64> b = buffer<int64>::sized((h = dw_next(n < i)) ? 1 : 1);
        if (!h.a) {
            break;
        }
    } while (n < 5);
    return sprintf(\"%d %y\", n, c);
}
# an on_exit handler that assigns a local and then runs code of the AST interpreter that assigns it again
string sub on_exit_assigns(int i) {
    int x = 0;
    string s;
    {
        on_exit {
            x = i + 1;
            buffer<int64> b = buffer<int64>::sized(x += 5);
            s = sprintf(\"in handler %d\", x);
        }
        s = \"\";
    }
    return sprintf(\"%s, after %d\", s, x);
}
# a local or a parameter that code of the AST interpreter assigns in a context or find statement, or in the key of a
# reference
string sub ctx_int(int i) {
    int x = 5;
    hash<auto> q = {\"a\": (1, 2, 3)};
    int n = 0;
    context (q) where ((x += i) > 0) {
        ++n;
    }
    return sprintf(\"%d %d\", x, n);
}
string sub ctx_param(int x) {
    hash<auto> q = {\"a\": (1, 2)};
    int n = 0;
    context (q) where ((x += 2) > 0) {
        ++n;
    }
    return sprintf(\"%d %d\", x, n);
}
string sub find_int(int i) {
    int x = 5;
    hash<auto> q = {\"a\": (1, 2, 3)};
    auto r = find %a in q where ((x += i) && %a > 1);
    return sprintf(\"%d %y\", x, r);
}
sub set_ref(reference<int> r) { r = 7; }
string sub ref_key_int(int i) {
    int x = 5;
    list<int> l = (0, 0, 0);
    set_ref(\\l[(x += i) % 3]);
    return sprintf(\"%d %y\", x, l);
}
# handlers run by an exception that assign a local in code of the AST interpreter
string sub on_exit_exc(int i) {
    int x = 0;
    string s;
    try {
        on_exit {
            x = i + 1;
            buffer<int64> b = buffer<int64>::sized(x += 5);
            s = sprintf(\"in handler %d\", x);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %d\", s, x);
}
string sub on_error_exc(int i) {
    int x = 0;
    string s;
    try {
        on_error {
            x = i + 1;
            list<int> l = (1, 2, 3);
            foreach int e in (\\l[(x += 10) % 3]) {
                e += 1;
            }
            s = sprintf(\"in handler %d\", x);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %d\", s, x);
}
string sub on_error_float(int i) {
    float f = 0.5;
    bool b;
    string s;
    try {
        on_error {
            f = i + 0.25;
            b = True;
            buffer<int64> bf = buffer<int64>::sized((f += 2) > 0 ? (b = False) ? 1 : 2 : 3);
            s = sprintf(\"in handler %y %y\", f, b);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %y %y\", s, f, b);
}
string sub on_exit_param(int i) {
    string s;
    try {
        on_exit {
            i += 1;
            buffer<int64> b = buffer<int64>::sized(i *= 2);
            s = sprintf(\"in handler %d\", i);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %d\", s, i);
}
# references that evaluate no code, and ones whose root is not a variable
our list<int> ref_gl = (0, 0, 0);
class RefSelfHolder {
    public { int m = 1; }
    string f(int i) {
        int x = i;
        int y = x + m;
        reference<int> r = \\self.m;
        r = y + 10;
        x += m;
        return sprintf(\"%d %d %d\", x, y, m);
    }
}
string sub ref_plain(int i) {
    int x = i;
    int y = x + 1;
    reference<int> r = \\x;
    r = y + 10;
    return sprintf(\"%d %d\", x, y);
}
string sub ref_key_ops(int i) {
    list<int> l = (0, 0, 0);
    int k = i;
    int z = k + l[k];
    reference<int> r = \\l[k];
    r = z + 9;
    return sprintf(\"%y %d %d\", l, k, z);
}
string sub ref_path_ops(int i) {
    hash<auto> h = {\"a\": {\"b\": i}};
    string kk = \"b\";
    int z = h.a.b;
    reference r = \\h.a{kk};
    r = z + 20;
    return sprintf(\"%y %d\", h, z);
}
string sub ref_global(int i) {
    int z = i;
    reference<int> r = \\ref_gl[i];
    r = z + 30;
    return sprintf(\"%y %d\", ref_gl, z);
}
# the arguments of buffer<T>::filled(), which the AST interpreter evaluates, assign a local
string sub int_filled(int i) {
    int x = 2;
    buffer<int64> b = buffer<int64>::filled((x += i) + 1, 7);
    return sprintf(\"%d %d\", x, b.size());
}
string sub hash_filled(int i) {
    *hash<auto> h = mk();
    buffer<int64> b = buffer<int64>::filled((h = (i ? NOTHING : mk())) ? 2 : 2, 0);
    return sprintf(\"%y %d\", h.a, b.size());
}
string sub value_filled(int i) {
    int x = 1;
    buffer<int64> b = buffer<int64>::filled(2, x *= (i + 3));
    return sprintf(\"%d %y\", x, b[1]);
}
string sub loop_filled(int i) {
    *hash<auto> h = mk();
    int n = 0;
    while (h.a && n < 5) {
        ++n;
        buffer<int64> b = buffer<int64>::filled((h = (n > i ? NOTHING : mk())) ? 1 : 1, 0);
    }
    return sprintf(\"%d %y\", n, h.a);
}
string sub on_error_filled(int i) {
    int x = 0;
    string s;
    try {
        on_error {
            x = i + 1;
            buffer<int64> b = buffer<int64>::filled(x += 3, 1);
            s = sprintf(\"in handler %d\", x);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %d\", s, x);
}
# the argument of the construction of a declared variable, which the AST interpreter evaluates, assigns a local
string sub on_error_construct(int i) {
    int x = 0;
    string s;
    try {
        on_error {
            x = i + 1;
            IntArg a(x += 7);
            s = sprintf(\"in handler %d\", x);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %d\", s, x);
}
string sub on_exit_construct(int i) {
    float f = 0.5;
    string s;
    try {
        on_exit {
            f = i + 0.5;
            IntArg a(int(f *= 2));
            s = sprintf(\"in handler %y\", f);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %y\", s, f);
}
string sub construct_try(int i) {
    int x = 1;
    try {
        IntArg a(x += i);
        throw \"ERR\";
    } catch () {
        return sprintf(\"caught %d\", x);
    }
}
# a nested handler assigns a local of the outer function in code of the AST interpreter; string and list locals
string sub nested_handler(int i) {
    int x = 0;
    string s;
    try {
        on_error {
            try {
                on_exit {
                    x = i + 2;
                    buffer<int64> b = buffer<int64>::sized(x += 4);
                    s = sprintf(\"inner %d\", x);
                }
                throw \"ERR2\";
            } catch () {
            }
            s += sprintf(\" outer %d\", x);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %d\", s, x);
}
string sub on_error_string(int i) {
    string v = \"a\";
    string s;
    try {
        on_error {
            v = \"b\" + i;
            buffer<int64> b = buffer<int64>::sized((v += \"c\").size());
            s = sprintf(\"in handler %s\", v);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %s\", s, v);
}
string sub on_exit_list(int i) {
    list<int> v = (1,);
    string s;
    try {
        on_exit {
            v = (i,);
            buffer<int64> b = buffer<int64>::sized((v += 9).size());
            s = sprintf(\"in handler %y\", v);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %y\", s, v);
}
string sub on_error_string_read(int i) {
    string v = \"a\";
    string s;
    try {
        on_error {
            v = \"b\" + i;
            string t = v;
            buffer<int64> b = buffer<int64>::sized((v += \"c\").size());
            s = sprintf(\"in handler %s (read %s)\", v, t);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %s\", s, v);
}
string sub on_exit_list_read(int i) {
    list<int> v = (1,);
    string s;
    try {
        on_exit {
            v = (i,);
            list<int> t = v;
            buffer<int64> b = buffer<int64>::sized((v += 9).size());
            s = sprintf(\"in handler %y (read %y)\", v, t);
        }
        throw \"ERR\";
    } catch () {
    }
    return sprintf(\"%s, after %y\", s, v);
}
for (int i = 0; i < 3; ++i) {
    printf(\"ref_foreach %d: %s\\n\", i, ref_foreach(i));
    printf(\"ref_foreach_after %d: %s\\n\", i, ref_foreach_after(i));
    printf(\"ref_foreach_read %d: %s\\n\", i, ref_foreach_read(i));
    printf(\"buffer %d: %s\\n\", i, buffer(i));
    printf(\"control %d: %s\\n\", i, control(i));
    printf(\"ref_foreach_plain %d: %s\\n\", i, ref_foreach_plain(i));
    printf(\"buffer_plain %d: %s\\n\", i, buffer_plain(i));
    printf(\"buffer_try %d: %s\\n\", i, buffer_try(i));
    printf(\"buffer_handler %d: %s\\n\", i, outside(\\buffer_handler(), i));
    printf(\"ref_foreach_try %d: %s\\n\", i, ref_foreach_try(i));
    printf(\"ref_foreach_handler %d: %s\\n\", i, outside(\\ref_foreach_handler(), i));
    printf(\"buffer_two %d: %s\\n\", i, buffer_two(i));
    printf(\"ref_foreach_two %d: %s\\n\", i, ref_foreach_two(i));
    printf(\"loop_buffer %d: %s\\n\", i, loop_buffer(i));
    printf(\"loop_ref %d: %s\\n\", i, loop_ref(i));
    printf(\"loop_construct %d: %s\\n\", i, loop_construct(i));
    printf(\"loop_buffer_try %d: %s\\n\", i, loop_buffer_try(i));
    printf(\"loop_ref_try %d: %s\\n\", i, loop_ref_try(i));
    printf(\"decl_first %d: %s\\n\", i, decl_first(i));
    printf(\"operand_closure %d: %s\\n\", i, operand_closure(i));
    printf(\"new_buffer_first %d: %s\\n\", i, new_buffer_first(i));
    printf(\"loop_new_ref %d: %s\\n\", i, loop_new_ref(i));
    printf(\"int_buffer %d: %s\\n\", i, int_buffer(i));
    printf(\"float_buffer %d: %s\\n\", i, float_buffer(i));
    printf(\"int_buffer_then_read %d: %s\\n\", i, int_buffer_then_read(i));
    printf(\"bool_buffer %d: %s\\n\", i, bool_buffer(i));
    printf(\"param_buffer %d: %d\\n\", i, param_buffer(i));
    printf(\"int_buffer_try %d: %s\\n\", i, int_buffer_try(i));
    printf(\"int_buffer_on_exit %d: %s\\n\", i, int_buffer_on_exit(i));
    printf(\"int_foreach %d: %s\\n\", i, int_foreach(i));
    printf(\"float_foreach %d: %s\\n\", i, float_foreach(i));
    printf(\"param_foreach %d: %s\\n\", i, param_foreach(i));
    printf(\"int_foreach_try %d: %s\\n\", i, int_foreach_try(i));
    printf(\"int_foreach_on_exit %d: %s\\n\", i, int_foreach_on_exit(i));
    printf(\"int_construct %d: %s\\n\", i, int_construct(i));
    printf(\"do_while_hash %d: %s\\n\", i, do_while_hash(i));
    printf(\"lv_index_store %d: %s\\n\", i, lv_index_store(i));
    printf(\"lv_hash_key %d: %s\\n\", i, lv_hash_key(i));
    printf(\"lv_compound %d: %s\\n\", i, lv_compound(i));
    printf(\"lv_preinc %d: %s\\n\", i, lv_preinc(i));
    printf(\"lv_float %d: %s\\n\", i, lv_float(i));
    printf(\"lv_bool %d: %s\\n\", i, lv_bool(i));
    printf(\"lv_param %d: %s\\n\", i, lv_param(i));
    printf(\"lv_remove %d: %s\\n\", i, lv_remove(i));
    printf(\"lv_delete %d: %s\\n\", i, lv_delete(i));
    printf(\"lv_push %d: %s\\n\", i, lv_push(i));
    printf(\"lv_splice %d: %s\\n\", i, lv_splice(i));
    printf(\"lv_extract %d: %s\\n\", i, lv_extract(i));
    printf(\"lv_try %d: %s\\n\", i, lv_try(i));
    printf(\"lv_on_exit %d: %s\\n\", i, lv_on_exit(i));
    printf(\"do_while_read_before %d: %s\\n\", i, do_while_read_before(i));
    printf(\"on_exit_assigns %d: %s\\n\", i, on_exit_assigns(i));
    printf(\"ctx_int %d: %s\\n\", i, ctx_int(i));
    printf(\"ctx_param %d: %s\\n\", i, ctx_param(i));
    printf(\"find_int %d: %s\\n\", i, find_int(i));
    printf(\"ref_key_int %d: %s\\n\", i, ref_key_int(i));
    printf(\"on_exit_exc %d: %s\\n\", i, on_exit_exc(i));
    printf(\"on_error_exc %d: %s\\n\", i, on_error_exc(i));
    printf(\"on_error_float %d: %s\\n\", i, on_error_float(i));
    printf(\"on_exit_param %d: %s\\n\", i, on_exit_param(i));
    printf(\"ref_self %d: %s\\n\", i, (new RefSelfHolder()).f(i));
    printf(\"ref_plain %d: %s\\n\", i, ref_plain(i));
    printf(\"ref_key_ops %d: %s\\n\", i, ref_key_ops(i));
    printf(\"ref_path_ops %d: %s\\n\", i, ref_path_ops(i));
    printf(\"ref_global %d: %s\\n\", i, ref_global(i));
    printf(\"int_filled %d: %s\\n\", i, int_filled(i));
    printf(\"hash_filled %d: %s\\n\", i, hash_filled(i));
    printf(\"value_filled %d: %s\\n\", i, value_filled(i));
    printf(\"loop_filled %d: %s\\n\", i, loop_filled(i));
    printf(\"on_error_filled %d: %s\\n\", i, on_error_filled(i));
    printf(\"on_error_construct %d: %s\\n\", i, on_error_construct(i));
    printf(\"on_exit_construct %d: %s\\n\", i, on_exit_construct(i));
    printf(\"construct_try %d: %s\\n\", i, construct_try(i));
    printf(\"nested_handler %d: %s\\n\", i, nested_handler(i));
    printf(\"on_error_string %d: %s\\n\", i, on_error_string(i));
    printf(\"on_exit_list %d: %s\\n\", i, on_exit_list(i));
    printf(\"on_error_string_read %d: %s\\n\", i, on_error_string_read(i));
    printf(\"on_exit_list_read %d: %s\\n\", i, on_exit_list_read(i));
}
";
    }
}
