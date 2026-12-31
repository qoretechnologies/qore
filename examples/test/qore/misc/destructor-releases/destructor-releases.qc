# -*- mode: qore; indent-tabs-mode: nil -*-

/*  destructor-releases.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
*/

# The cases of the destructor-releases-<n>.qtest tests: each runs the cases of one execution mode, and together they
# run every case

#! Tests that what the code of a destructor releases is deleted before the code goes on (qore#10306)
/** Deletions nested more than 16 deep are made by a loop, so that data of any depth is deleted; a destructor's code
    releases objects in the same order at every depth.  See design/dgc.md, "Deleting long chains".
*/
class DestructorReleasesBase inherits QUnit::Test {
    #! @param part 1 - 4: the position in ExecModeHarness::ExecModes of the execution mode that the test runs
    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        # each execution mode has its test
        @assert(ExecModeHarness::ExecModes.size() == 4);
        string mode = ExecModeHarness::ExecModes[part - 1];
        addTestCase(mode, \releasesTest(), mode);
        addTestCase(mode + ": chains of Programs", \programLinksTest(), mode);
        set_return_value(main());
    }

    private releasesTest(string mode) {
        string out = ExecModeHarness::run(sprintf("'%s' --exec-mode=%s '%s'", TestInterpreter::qore_interpreter(),
            mode, get_script_dir() + "/destructor-releases-script.q"), ExecModeHarness::NativeCheck::Jit);
        # some need the check of the stack
        assertEq(Option::HAVE_MANAGE_STACK ? "591 checks\n" : "580 checks\n", out);
    }

    #! chains of Programs that an exit hook or the argument of a thread resource holds are deleted to their end
    private programLinksTest(string mode) {
        hash<ModeRunResult> h = ExecModeHarness::run_command(sprintf("'%s' --exec-mode=%s '%s'",
            TestInterpreter::qore_interpreter(), mode, get_script_dir() + "/program-links.q"), NOTHING,
            ExecModeHarness::TraceEnv);
        assertEq(0, h.rc, h.stderr);
        list<string> lines = h.stdout.split("\n");
        assertEq("hook, 40 Programs: 0 deleted before, 40 deleted, all ran, error none", lines[0]);
        assertEq("resource, 40 Programs: 0 deleted before, 40 deleted, all ran, error none", lines[1]);
        if (Option::HAVE_MANAGE_STACK) {
            # the code runs, or finds no stack, where the stack limit is reached; the data is released all the same
            foreach string way in ("hook", "resource") {
                assertRegex("^" + way + ", 300 Programs: 0 deleted before, 300 deleted, (all|some) ran, "
                    "error (none|STACK-LIMIT-EXCEEDED)$", lines[$# * 2 + 2]);
                assertEq(way + " at the stack limit: ran, error STACK-LIMIT-EXCEEDED", lines[$# * 2 + 3]);
            }
        }
        # no other error than that of the refused code
        assertEq((), (select h.stderr.split("\n"), $1 =~ /^[A-Z][A-Z0-9-]+: / && $1 !~ /^STACK-LIMIT-EXCEEDED: /));
    }
}
