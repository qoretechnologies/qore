# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (c) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

%requires ../../TestInterpreter.qm
%requires ../../QoreBuildTree.qm
%requires ../../ExecModeHarness.qm

#! A compiled function whose frame is larger than the stack guard checks the stack for its frame (qore#6124, #6414)
/** Every compiled function checks the stack in its entry block, after its prologue has allocated its frame; a frame
    larger than the stack guard could reach past the end of the thread's stack before the check ran, and the check's
    own call then faulted (loading DataProvider in a thread with a 182KB stack on Linux).  Such a function is now a
    thunk that checks the stack for its frame before it calls the function's code.  The fixture calls a function with a
    large frame (a hash literal of hashdecl casts, more of them where the platform's minimum thread stack is larger)
    in threads with stacks from the platform's minimum around the size it needs, with
    the JIT and in an AOT module, and loads DataProvider in threads with stacks around the size that its constant
    initializers need: each thread gets the result or \c STACK-LIMIT-EXCEEDED, and none crashes.
*/
public class FrameCheckStackBase inherits QUnit::Test {
    public {
        #! the number of entries of the hash literal of the function with a large frame, where the smallest stack
        #! tried is BaseStackKb (more where the platform's minimum thread stack is larger; see setup())
        const Entries = 300;

        #! the smallest stack in KB tried for the function with a large frame where the platform allows it; the
        #! stacks tried go up to StackSpanKb above the smallest one, in steps of StackStepKb
        const BaseStackKb = 96;
        const StackSpanKb = 160;
        const StackStepKb = 8;

        #! the bytes of frame that an entry of the hash literal adds, about (qore#6415: 96.4 on x86_64 and arm64),
        #! by which the literal grows where the smallest stack tried is larger than BaseStackKb
        const FrameBytesPerEntryEstimate = 96;

        #! the JIT's default limit of IR instructions for a function compiled to native code
        #! (QORE_JIT_MAX_IR_INSTRUCTIONS)
        const JitMaxIrInstructions = 10000;

        #! the most bytes of frame per entry of the hash literal: the arrays of the entries' constructions share
        #! the stack (qore#6415: about 96 bytes per entry on x86_64; 184 with qcc and 328 with the JIT before)
        const MaxFrameBytesPerEntry = 150;

        #! the number of entries of the list literal of the function whose frame is nearly all one array
        const ArrayEntries = 2000;
    }

    private {
        int part;
        string root;
        string libdir;
        string exe;
        *TmpDir dir;
        #! the smallest stack in KB that a thread can be created with on this platform
        int min_stack_kb;
        #! the smallest stack in KB tried for the function with a large frame
        int stack_start_kb;
        #! the number of entries of the hash literal of the function with a large frame
        int entries;
    }

    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        addPartCase(1, "JIT function with a large frame", \jitTest());
        addPartCase(2, "AOT function with a large frame", \aotTest());
        # Each DataProvider probe needs a fresh process for a first module load on its thread.
        # Divide the same stack-size sweep between two runner jobs (qore#8209).
        addPartCase(3, "DataProvider load in a small stack (170-200 KB)", \dataProviderTest(), (170, 202));
        addPartCase(4, "DataProvider load in a small stack (202-232 KB)", \dataProviderTest(), (202, 234));
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private static string quote(string value) {
        return "'" + replace(value, "'", "'\"'\"'") + "'";
    }

    #! Returns the build tree of the qore under test, if any (see small-thread-stack.qtest)
    private static *string findBuildTree() {
        list<string> candidates;
        if (ENV.LIBQORE_BINARY && is_file(ENV.LIBQORE_BINARY)) {
            push candidates, dirname(realpath(ENV.LIBQORE_BINARY));
        }
        string qore = TestInterpreter::qore_interpreter();
        if (qore !~ /\//) {
            *string found;
            foreach string d in (ENV.PATH.split(":")) {
                if (d && is_executable(d + "/" + qore)) {
                    found = d + "/" + qore;
                    break;
                }
            }
            qore = found ?? "";
        }
        if (qore && is_file(qore)) {
            push candidates, dirname(realpath(qore));
        }
        foreach string d in (candidates) {
            if ((is_file(d + "/libqore.so") || is_file(d + "/libqore.dylib"))
                    && is_file(d + "/include/qore/qore-version.h")) {
                return d;
            }
        }
    }

    #! compiles the fixture once
    private setup() {
        if (exe) {
            return;
        }
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("runtime built without native stack protection");
        }
        root = realpath(get_script_dir() + "/../../../..");
        if (ENV.QORE_LIBDIR) {
            libdir = realpath(ENV.QORE_LIBDIR);
        } else {
            *string d = findBuildTree();
            if (!d) {
                testSkip("the qore under test is not in a build tree (the fixture is compiled with the headers of "
                    "this checkout and of its build tree): set QORE_LIBDIR to the build tree, or run the test with "
                    "the qore of a build tree");
            }
            libdir = d;
        }
        dir = new TmpDir("qore-frame-check-stack-");
        exe = dir.path + "/frame-check-stack";
        list<string> args = (ENV.CXX ?? "c++", "-std=c++17", "-pthread", "-g", "-O2", "-I" + root + "/include",
            "-I" + libdir + "/include", get_script_dir() + "/frame_check_stack.cpp", "-L" + libdir,
            "-Wl,-rpath," + libdir, "-lqore", "-o", exe);
        *list<*string> target = (Qore::CFLAGS =~ x/(-mmacosx-version-min=\S+)/);
        if (target) {
            push args, target[0];
        }
        # a sanitizer build of libqore needs the same sanitizer in the fixture (qore#6587)
        args += QoreBuildTree::sanitizer_flags(libdir);
        int status;
        string output = backquote((map quote($1), args).join(" ") + " 2>&1", \status);
        assertEq(0, status, output);

        # the stacks tried start at the smallest one that a thread can have here (PTHREAD_STACK_MIN is 16KB on
        # macOS, 128KB with glibc on aarch64): the function's frame grows by as much as the smallest stack tried, so
        # that the stacks tried still go from below the size that the frame needs to above it
        hash<ExecModeHarness::ModeRunResult> r = runFixture("", ("min-stack",));
        assertEq(0, r.rc, r.out);
        min_stack_kb = r.out.toInt();
        assertGt(0, min_stack_kb, "the minimum thread stack: " + r.out);
        stack_start_kb = max(BaseStackKb, (min_stack_kb + StackStepKb - 1) / StackStepKb * StackStepKb);
        entries = Entries + ((stack_start_kb - BaseStackKb) * 1024 + FrameBytesPerEntryEstimate - 1)
            / FrameBytesPerEntryEstimate;
    }

    #! the code of a function with a large frame: a hash literal of hashdecl casts with values that are not
    #! constant (about 29KB with 300 entries)
    private string bigFunction() {
        string code = "hash<auto> sub big(string x) {\n    return {\n";
        for (int i = 0; i < entries; ++i) {
            code += sprintf("        \"k%d\": <H>{\"name\": x + \"%d\", \"desc\": \"d%d \" + x, \"args\": (x, %d, "
                "\"a%d\"), \"info\": {\"a\": x, \"b\": %d}},\n", i, i, i, i, i, i);
        }
        code += "    };\n}\n";
        return code;
    }

    #! runs the fixture in its default environment; returns its result: its output on stdout and stderr apart from
    #! the warnings of the module loader, which are not output of the fixture
    private hash<ExecModeHarness::ModeRunResult> runFixture(string env, list<string> args) {
        return ExecModeHarness::run_command("ulimit -c 0; " + env + " LD_LIBRARY_PATH=" + quote(libdir)
            + " DYLD_LIBRARY_PATH=" + quote(libdir) + " " + quote(exe) + " " + (map quote($1), args).join(" "),
            NOTHING, "QORE_JIT_TIMING=1");
    }

    #! the stack sizes of the threads that call the function with a large frame: from below the size that its frame
    #! needs (the stack guard plus the frame) to above it, from the smallest stack tried (see setup())
    private list<string> callStacks() {
        return map sprintf("%d", $1), xrange(stack_start_kb, stack_start_kb + StackSpanKb, StackStepKb);
    }

    #! checks that every thread got the result or STACK-LIMIT-EXCEEDED, that both happened, and that the frame got a
    #! thunk
    private checkCalls(string what, string out, int status, list<string> stacks) {
        assertEq(0, status, what + ": " + out);
        *list<*string> frame = (out =~ x/frame check: [^\n]*big[^\n:]*: ([0-9]+) bytes: thunk/);
        assertTrue(exists frame, what + ": a thunk was made: " + out);
        # the frame grows with the code of the entries of the literal, but not with the arrays of their constructions
        assertLt(entries * MaxFrameBytesPerEntry, frame[0].toInt(), what + ": frame size");
        int ok;
        int ex;
        foreach string kb in (stacks) {
            bool got_result = out.find("\n" + kb + ": ok: " + entries + "\n") >= 0;
            bool got_error = out.find("\n" + kb + ": ex: STACK-LIMIT-EXCEEDED\n") >= 0;
            assertTrue(got_result || got_error, sprintf("%s: %s KB: result or STACK-LIMIT-EXCEEDED: %s", what, kb,
                out));
            if (got_result) {
                ++ok;
            } else if (got_error) {
                ++ex;
            }
        }
        # both must happen, or the test proves nothing: the stacks tried must include one that the frame does not fit in
        string sizes = sprintf("stacks %s KB, %d entries, minimum thread stack %d KB", stacks.join(", "), entries,
            min_stack_kb);
        assertTrue(ok > 0, sprintf("%s: a stack that holds the frame (%s): %s", what, sizes, out));
        assertTrue(ex > 0, sprintf("%s: a stack that does not hold the frame (%s): %s", what, sizes, out));
    }

    private jitTest() {
        setup();
        string code = "hashdecl H { string name; string desc; list<auto> args; hash<auto> info; }\n" + bigFunction()
            + "string sub run() { return sprintf(\"%d\", big(\"z\").size()); }\n";
        string file = dir.path + "/jit.q";
        File f();
        f.open2(file, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(code);
        f.close();
        list<string> stacks = callStacks();
        # a literal grown for a larger minimum stack (see setup()) raises the JIT's limit of IR instructions in
        # proportion, so that the function is still compiled to native code, as with Entries entries; it also lifts
        # the compile cost budget of the lowered code (QORE_JIT_MAX_LLVM_INSTRUCTIONS, qore#8296), which grows with
        # the square of the function's size and would keep the large frame on the IR tier, without a thunk (898
        # entries under ThreadSanitizer lower to about 124000 LLVM instructions, and the 642 entries on aarch64 Linux
        # are also over its default): this test is about the thunk, not about the budget
        string env = "QORE_JIT_SYNC_COMPILE=1 QORE_FRAME_CHECK_REPORT=1";
        if (entries > Entries) {
            env += sprintf(" QORE_JIT_MAX_IR_INSTRUCTIONS=%d QORE_JIT_MAX_LLVM_INSTRUCTIONS=0",
                (JitMaxIrInstructions * entries + Entries - 1) / Entries);
        }
        hash<ExecModeHarness::ModeRunResult> r = runFixture(env, (file, "jit", "call") + stacks);
        # the premise: big() is compiled to native code; a function that the JIT's budgets keep on the IR tier gets no
        # thunk, and the trace says why (qore#8411, #8461)
        list<string> compiled = select r.trace, $1 =~ /^\[BG-JIT\] compiled 'big@/;
        assertFalse(compiled.empty(), "JIT: big() was compiled to native code: " + r.trace.join("\n"));
        checkCalls("JIT", r.out, r.rc, stacks);

        # code can run below the stack limit on the step of an exit block and the slice of a destructor that the block
        # runs, which leave 28KB of the stack guard: a frame of about 16KB, which is nearly all one array, is checked
        # before it is allocated, too
        f.open2(file, O_CREAT | O_WRONLY | O_TRUNC);
        string values = (map $1.toString(), xrange(ArrayEntries - 1)).join(", ");
        f.write("list<auto> sub big(string x) {\n    return (x, " + values
            + ");\n}\nstring sub run() { return sprintf(\"%d\", big(\"z\").size()); }\n");
        f.close();
        r = runFixture(env, (file, "jit", "call", "1024"));
        assertEq(0, r.rc, r.out);
        assertRegex("\n1024: ok: " + ArrayEntries + "\n", r.out);
        *list<*string> frame = (r.out =~ x/frame check: [^\n]*big[^\n:]*: ([0-9]+) bytes: thunk/);
        assertTrue(exists frame, "JIT: a thunk was made for the frame with an array: " + r.out);
        assertGt(ArrayEntries * 8, frame[0].toInt(), "JIT: the size of the frame with an array");
        assertLt(28 * 1024, frame[0].toInt(), "JIT: the size of the frame with an array");
    }

    private aotTest() {
        setup();
        string src_dir = dir.path + "/aot-src";
        string qmod_dir = dir.path + "/aot-qmod";
        mkdir(src_dir);
        mkdir(qmod_dir);
        string mod = "%modern\nmodule BigFrame {\n    version = \"1.0\";\n    desc = \"a function with a large frame\";\n"
            "    author = \"Qore Technologies, s.r.o.\";\n    license = \"MIT\";\n}\n"
            "public namespace BigFrame {\npublic hashdecl H { string name; string desc; list<auto> args; "
            "hash<auto> info; }\npublic " + bigFunction() + "}\n";
        File f();
        f.open2(src_dir + "/BigFrame.qm", O_CREAT | O_WRONLY | O_TRUNC);
        f.write(mod);
        f.close();
        int status;
        string qore = TestInterpreter::qore_interpreter();
        string compile_out = backquote("QORE_FRAME_CHECK_REPORT=1 QORE_LIBDIR=" + quote(libdir) + " "
            + quote(qore) + " -b --compile-module --output " + quote(qmod_dir + "/BigFrame.qmod") + " "
            + quote(src_dir + "/BigFrame.qm") + " 2>&1", \status);
        assertEq(0, status, compile_out);
        assertTrue(is_file(qmod_dir + "/BigFrame.qmod"), compile_out);

        string file = dir.path + "/aot.q";
        f.open2(file, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("%requires BigFrame\nstring sub run() { return sprintf(\"%d\", BigFrame::big(\"z\").size()); }\n");
        f.close();
        list<string> stacks = callStacks();
        hash<ExecModeHarness::ModeRunResult> r = runFixture("QORE_MODULE_DIR=" + quote(qmod_dir),
            (file, "ast", "call") + stacks);
        # the thunk was made when the module was compiled
        checkCalls("AOT", compile_out + r.out, r.rc, stacks);
    }

    private dataProviderTest(int first_kb, int end_kb) {
        setup();
        string file = dir.path + "/dp.q";
        File f();
        f.open2(file, O_CREAT | O_WRONLY | O_TRUNC);
        f.write("%try-module DataProvider\n%endtry\nstring sub run() { return \"loaded\"; }\n");
        f.close();
        string module_dir = root + "/qlib" + (ENV.QORE_MODULE_DIR ? ":" + ENV.QORE_MODULE_DIR : "");
        # around the stack sizes whose stack the constant initializers of DataProvider need
        foreach int kb in (xrange(first_kb, end_kb, 2)) {
            hash<ExecModeHarness::ModeRunResult> r = runFixture("QORE_MODULE_DIR=" + quote(module_dir),
                (file, "ast", "parse", string(kb)));
            assertEq(0, r.rc, sprintf("%d KB: %s", kb, r.out));
            # the result is the last line on stdout, which the fixture flushes when it ends, after its output on
            # stderr
            assertTrue(r.stdout =~ /\n?[0-9]+: (ok: loaded|ex: (PARSE-)?STACK-LIMIT-EXCEEDED)\n$/,
                sprintf("%d KB: loaded or a stack error: %s", kb, r.out));
        }
    }
}
