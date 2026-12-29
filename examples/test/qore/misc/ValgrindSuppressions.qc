# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the ValgrindSuppressions-<n>.qtest tests: each runs one part of them so that each part stays well under
# run_tests.sh's 300 s limit in debug builds (all six valgrind qore invocations together took ~441 s in a debug build
# after the two arm64 InstCombine JIT cases were added: qore#8248), and together they run every case (see addPartCase()).

#! Tests the valgrind suppressions of the tests (examples/test/valgrind.supp)
/** run_tests.sh passes the suppressions to every valgrind that a test starts.  They suppress reports of LLVM 21's JIT
    that are not errors (see the file), and must not suppress a report of Qore's own code: with them, a deliberate read
    of a value that was never written in Qore's code (dbg_read_uninitialized()), a read of freed memory
    (dbg_use_after_free()) and a value that was never written passed by Qore's code to the LLVM call that its JIT makes
    (dbg_llvm_uninitialized_level()), debug functions, are still reported, and a JIT compile has no report, also of
    code that LLVM's InstCombine reports on arm64 (llvm21-instcombine-select-binop-arm64-csel), also when the function
    is compiled with a function that it calls (llvm21-instcombine-select-binop-arm64-csel-batch).

    They also suppress a read of OpenSSL's AES-OCB code after its own table (openssl-ocb-offsets-encrypt and
    openssl-ocb-offsets-decrypt), and must not suppress a read after the caller's input in the same code, or such a
    read in other code.
*/
class ValgrindSuppressionsBase inherits QUnit::Test {
    public {
        #! a function compiled to native code
        const JitScript = "%modern
int sub f(int x) { int s = 0; for (int i = 0; i < x; ++i) { s += i; } return s; }
int t = 0;
for (int i = 0; i < 20; ++i) { t += f(10); }
printf(\"%d\\n\", t);
";

        #! a function whose compound assignment to a local declared without a value is lowered with the weak share
        #! check of a store (qore#7342), which masks a select: LLVM's InstCombine reports it on arm64 (see the
        #! suppressions)
        const JitSelectMaskScript = "%modern
int sub f(int x) { int s; for (int i = 0; i < x; ++i) { s += i * 2; } return s; }
int t = 0;
for (int i = 0; i < 20; ++i) { t += f(10); }
printf(\"%d\\n\", t);
";

        #! a function that calls such a function, which the JIT compiles with it
        #! (QoreJIT::compileFunctionBatchInternal())
        const JitBatchSelectMaskScript = "%modern
int sub g(int x) { int s; for (int i = 0; i < x; ++i) { s += i * 2; } return s; }
int sub f(int x) { return g(x) + 1; }
int t = 0;
for (int i = 0; i < 20; ++i) { t += f(10); }
printf(\"%d\\n\", t);
";
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
        string valgrind;
        string qore_bin;
        string libqore_dir;
        string supp;
        TmpDir tmp("qore-valgrind-suppressions-");
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        valgrind = trim(backquote("command -v valgrind 2>/dev/null || true"));
        qore_bin = TestInterpreter::qore_interpreter();
        libqore_dir = ENV.QORE_LIBDIR ?? dirname(qore_bin);
        supp = normalize_dir(get_script_dir() + "/../../valgrind.supp");
        addPartCase(1, "a report of Qore's code is not suppressed", \testQoreReport());
        addPartCase(1, "a use-after-free of Qore's code is not suppressed", \testUseAfterFree());
        addPartCase(2, "an uninitialised value that Qore's code passes to LLVM is not suppressed", \testLlvmArgument());
        addPartCase(3, "a JIT compile has no report", \testJit());
        addPartCase(4, "a JIT compile of a select that a binary operator uses has no report", \testJitSelectMask());
        addPartCase(5, "a JIT compile of a function with the function that it calls, with such a select, has no report",
            \testJitBatchSelectMask());
        addPartCase(6, "only the read of OpenSSL's AES-OCB code after its own table is suppressed", \testOpensslOcb());
        set_return_value(main());
    }

    #! adds a case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    testQoreReport() {
        checkAvailable();
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("dbg_read_uninitialized() requires a debug build");
        }
        string out = run("-e 'printf(\"%d\\n\", dbg_read_uninitialized());'");
        assertRegex("Conditional jump or move depends on uninitialised value", out, "the read is reported");
        assertRegex("f_dbg_read_uninitialized", out, "in Qore's code");
    }

    testUseAfterFree() {
        checkAvailable();
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("dbg_use_after_free() requires a debug build");
        }
        string out = run("-e 'printf(\"%d\\n\", dbg_use_after_free());'");
        assertRegex("Invalid read of size", out, "the read is reported");
        assertRegex("f_dbg_use_after_free", out, "in Qore's code");
    }

    #! an optimization level that was never written, passed by Qore's code to the LLVM call that Qore's JIT makes
    #! (buildPerModuleDefaultPipeline()): it is reported in that LLVM function, which the suppressions do not match, as
    #! they match only the frames of LLVM's own reports
    testLlvmArgument() {
        checkAvailable();
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("dbg_llvm_uninitialized_level() requires a debug build");
        }
        string out = run("-e 'printf(\"%d\\n\", dbg_llvm_uninitialized_level());'");
        assertRegex("Conditional jump or move depends on uninitialised value", out, "the use is reported");
        assertRegex("buildPerModuleDefaultPipeline", out, "in the LLVM function that uses it");
        assertRegex("qore_jit_dbg_pipeline_uninitialized_level", out, "called by Qore's code");
    }

    testJit() {
        checkJit("jit.q", JitScript, "900");
    }

    testJitSelectMask() {
        checkJit("jit-select-mask.q", JitSelectMaskScript, "1800");
    }

    testJitBatchSelectMask() {
        checkJit("jit-batch-select-mask.q", JitBatchSelectMaskScript, "1820");
    }

    #! OpenSSL reads after its table of offsets with valid calls; the errors of a caller are still reported
    testOpensslOcb() {
        checkAvailable();
        string source = normalize_dir(get_script_dir() + "/../../valgrind-repro/openssl-ocb-offsets/ocb_read.c");
        string program = tmp.path + DirSep + "ocb_read";
        int rc;
        string out = backquote(sprintf("cc -E %s 2>&1 >/dev/null", quote(source)), \rc);
        if (rc) {
            testSkip("the program needs x86_64, a C compiler and the OpenSSL headers: " + out);
        }
        out = backquote(sprintf("cc -g -O1 %s -lcrypto -o %s 2>&1", quote(source), quote(program)), \rc);
        assertEq(0, rc, "the program is compiled: " + out);
        out = runProgram(program, "encrypt", False, \rc);
        if (rc == 2 && out =~ /AES-128-OCB is not available/) {
            testSkip("this OpenSSL does not have AES-OCB");
        }
        # a missing report says something about OpenSSL only if the program ran
        checkRan("encrypt", rc, out);
        if (out !~ /Invalid read of size 16/) {
            testSkip("this OpenSSL does not read after its table (no AES-NI, or fixed)");
        }
        out = runProgram(program, "decrypt", False, \rc);
        checkRan("decrypt", rc, out);
        assertRegex("Invalid read of size 16", out, "reported without suppressions");
        foreach string mode in ("encrypt", "decrypt") {
            out = runProgram(program, mode, True, \rc);
            checkRan(mode, rc, out);
            assertFalse(out =~ /==[0-9]+==/, mode + ": no report: " + out);
        }
        out = runProgram(program, "input", True, \rc);
        checkRan("input", rc, out);
        assertRegex("Invalid read of size 16", out, "the read after the caller's input is reported");
        assertRegex("CRYPTO_ocb128_encrypt", out, "in the same OpenSSL function");
        out = runProgram(program, "own", True, \rc);
        checkRan("own", rc, out);
        assertRegex("Invalid read of size 16", out, "the read in other code is reported");
        # the innermost frame can be that of the compiler's inline function
        assertRegex("main \\(ocb_read\\.c:", out, "in the program");
        assertFalse(out =~ /libcrypto|CRYPTO_/, "not in OpenSSL: " + out);
    }

    #! checks that the program ran to its end under valgrind
    private checkRan(string mode, int rc, string out) {
        assertEq(0, rc, mode + ": exit code: " + out);
        assertRegex(mode + ": ok", out, mode + ": the program ran");
    }

    #! runs the program under valgrind, with only the suppressions of the tests or with none
    private string runProgram(string program, string mode, bool suppress, reference<int> rc) {
        return backquote(sprintf("VALGRIND_OPTS= %s -q %s %s %s 2>&1", quote(valgrind),
            suppress ? "--suppressions=" + quote(supp) : "", quote(program), mode), \rc);
    }

    #! runs the script compiled to native code under valgrind and checks its result and that it has no report
    private checkJit(string name, string code, string result) {
        checkAvailable();
        string script = tmp.path + DirSep + name;
        File f();
        f.open2(script, O_CREAT | O_WRONLY | O_TRUNC);
        f.write(code);
        f.close();
        string out = run("--exec-mode=jit " + quote(script), "QORE_JIT_SYNC_COMPILE=1 ");
        assertEq(result, trim((select out.split("\n"), $1 =~ /^[0-9]+$/)[0] ?? ""), "the script ran: " + out);
        assertFalse(out =~ /Conditional jump|uninitialised|Invalid read|Invalid write/, "no report: " + out);
    }

    private checkAvailable() {
        if (!valgrind) {
            testSkip("valgrind is not available");
        }
        if (!is_file(supp)) {
            testSkip("the suppressions file is not in this tree");
        }
    }

    #! runs qore under valgrind with only the suppressions of the tests
    private string run(string args, *string env) {
        return backquote(sprintf("%sQORE_PCRE2_NO_JIT=1 VALGRIND_OPTS= LD_LIBRARY_PATH=%s DYLD_LIBRARY_PATH=%s %s -q "
            "--suppressions=%s %s -b %s 2>&1", env ?? "", quote(libqore_dir), quote(libqore_dir), quote(valgrind),
            quote(supp), quote(qore_bin), args));
    }

    #! quotes a path for the shell
    private static string quote(string s) {
        return "'" + replace(s, "'", "'\\''") + "'";
    }
}
