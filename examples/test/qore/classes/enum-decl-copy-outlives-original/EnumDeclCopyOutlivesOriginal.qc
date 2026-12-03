# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the EnumDeclCopyOutlivesOriginal-<n>.qtest tests: each runs one part of them, so that each takes a
# short time, and together they run every case (see addPartCase())

#! Regression test for issue #7347: a copy of an enum declaration in the namespace of a Program reads no declaration
#! that another Program owns
/** The namespaces of a Program enumerate their enums in the order of their declaration (#7171).  The order of an enum
    declaration was read through a pointer to the original declaration, which a copy in the namespace of another Program
    keeps: when the Program that owns the original is deleted first (at the end of the process, a module that another
    Program imports from, as DataProvider is imported by a user module), the namespace of the other Program read freed
    memory.  The order is now stored in the copy.

    The valgrind cases run RestConnectionTls.qtest, which loads the AOT module DataProvider through a user module, in
    a child process under valgrind, which must report no error: they are the cases that fail without the change, and
    they are skipped without valgrind.  Each runs one shard of the test cases of RestConnectionTls.qtest (its
    \c --shard option), so that each part takes a short time under valgrind; together they run all of them, and each
    loads the modules and ends the process, where the freed memory was read.  The separate enum-declaration-order-in-process.qtest checks the order in each
    execution mode selected by the runner.
*/
class EnumDeclCopyOutlivesOriginalBase inherits QUnit::Test {
    public {
        #! the shards of the test cases of RestConnectionTls.qtest that the valgrind cases run, one in each part
        const ValgrindShards = 4;
    }

    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;

        # each part runs one shard of the cases of RestConnectionTls.qtest under valgrind
        addPartCase(1, valgrindCaseName(1), \valgrindTest(), (1, ValgrindShards));
        addPartCase(2, valgrindCaseName(2), \valgrindTest(), (2, ValgrindShards));
        addPartCase(3, valgrindCaseName(3), \valgrindTest(), (3, ValgrindShards));
        addPartCase(4, valgrindCaseName(4), \valgrindTest(), (4, ValgrindShards));

        set_return_value(main());
    }

    #! adds a case if it is in the part of this test
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! the name of the valgrind case that runs shard \a shard
    private static string valgrindCaseName(int shard) {
        return sprintf("a user module that imports enums from an AOT module is deleted after it (shard %d/%d)", shard,
            ValgrindShards);
    }

    #! runs shard \a shard of \a shards of the test cases of RestConnectionTls.qtest under valgrind
    valgrindTest(int shard, int shards) {
        string valgrind = trim(backquote("command -v valgrind 2>/dev/null"));
        if (!valgrind) {
            testSkip("valgrind is not available");
        }
        string qore_bin = TestInterpreter::qore_interpreter();
        string script = get_script_dir() + "/../../../qlib/FileLocationHandler/RestConnectionTls.qtest";
        if (!is_file(script)) {
            testSkip("RestConnectionTls.qtest is not in this tree");
        }
        string cmd = sprintf("QORE_PCRE2_NO_JIT=1 %s -q --error-exitcode=99 %s -b --exec-mode=ir --enable-debug %s "
            "--shard=%d/%d 2>&1; echo EXIT=$?", valgrind, qore_bin, script, shard, shards);
        string out = backquote(cmd);
        assertFalse(out =~ /Invalid read|Invalid write|uninitialised|Conditional jump/,
            "valgrind reports no memory error: " + out.substr(0, 1500));
        assertTrue(out =~ /EXIT=0/, "the script and valgrind end without error: " + out.substr(-300));
        assertTrue(out =~ /succeeded/, "the script ran its test cases");
    }
}
