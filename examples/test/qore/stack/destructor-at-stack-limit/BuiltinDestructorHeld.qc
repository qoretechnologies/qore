# -*- mode: qore; indent-tabs-mode: nil -*-
# The cases of the BuiltinDestructorHeld-<n>.qtest tests: the script runs in the ast and ir modes, in the jit
# mode and in the tiered mode, so that each test takes a short time, and once for each class, so that the time limit of
# a run holds for the rows of one class

/*  Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! checks that a lock that an object of a builtin class holds is free once a STACK-LIMIT-EXCEEDED exception is caught
/** The limit is reached while the object holds the lock, by the code itself or by code without a sandbox that it calls,
    at the limit of the thread and at that of a sandbox.  The lock is free at once, and so another thread can take it
    while the thread goes on with its next task.

    Where the thread has a stack guard for it, a destructor of any class gets a slice of the stack at the limit of a
    thread, and an AutoGate releases its gate also without its destructor: these rows guard the behavior.  Whether one
    of a sandbox's limits falls where a destructor would be refused depends on the sizes of the frames;
    builtin-destructor-limit.qtest has the rows that prove that the destructor of a builtin class makes no stack check
*/
class BuiltinDestructorHeldBase inherits QUnit::Test {
    private {
        string qore_bin = TestInterpreter::qore_interpreter();
        string script = get_script_dir() + "builtin-destructor-held-script.q";
        string timeout_cmd;
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        const Classes = ("AutoLock", "AutoReadLock", "AutoWriteLock", "AutoGate");
        const Codes = ("own code", "called code");
        const Limits = ("limit of a sandbox", "limit of the thread", "limit of the thread in a sandbox");
        #! the stack size limit of the sandbox
        const SandboxLimit = 300000;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        timeout_cmd = trim(ENV.QORE_TIMEOUT_EXECUTABLE ?? backquote(
            "command -v timeout 2>/dev/null || command -v gtimeout 2>/dev/null || true"));
        foreach string cls in (Classes) {
            addPartCase(1, "ast mode, " + cls, \heldTest(), "ast", cls);
            addPartCase(1, "ir mode, " + cls, \heldTest(), "ir", cls);
            addPartCase(2, "jit mode, " + cls, \heldTest(), "jit", cls);
            addPartCase(3, "tiered mode, " + cls, \heldTest(), "tiered", cls);
        }
        set_return_value(main());
    }

    setUp() {
        if (!Option::HAVE_STACK_GUARD) {
            testSkip("Qore library was not built with stack protection support");
        }
    }

    #! adds a case if it is in the part that this test runs: each case is in one part, and each part is a test
    private addPartCase(int case_part, string name, code call, string mode, string cls) {
        if (case_part == part) {
            addTestCase(name, call, (mode, cls));
        }
    }

    private heldTest(string mode, string cls) {
        string out = ExecModeHarness::run(sprintf("%s%s --enable-debug --exec-mode=%s %s %d %s; echo EXIT=$?",
            timeout_cmd ? sprintf("%s -s KILL %s ", timeout_cmd, ENV.QORE_STACK_TEST_TIMEOUT ?? "240") : "", qore_bin,
            mode, script, SandboxLimit, cls));
        assertRegex("\nDONE\nEXIT=0\n", out, "the script ran to its end");
        foreach string code in (Codes) {
            foreach string limit in (Limits) {
                string name = sprintf("%s, %s, %s", cls, code, limit);
                *list<*string> m = regex_extract(out,
                    sprintf("(?:^|\n)%s: calls=([0-9]+) kept=([0-9]+) kept_later=([0-9]+)\n", name));
                assertEq(3, m.lsize(), name + ": in the output");
                assertGt(0, m[0].toInt(), name + ": the limit is reached while the lock is held");
                assertEq("0", m[1], name + ": locks that were kept after the exception was caught");
                assertEq("0", m[2], name + ": locks that another thread cannot take during the next task");
            }
        }
    }
}
