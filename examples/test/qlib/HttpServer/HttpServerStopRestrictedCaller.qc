# -*- mode: qore; indent-tabs-mode: nil -*-

/*  HttpServerStopRestrictedCaller.qc Copyright 2026 Qore Technologies, s.r.o.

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

# The cases of the HttpServerStopRestrictedCaller-<n>.qtest tests: the stops of a server and of its listeners for
# callers with and without thread control and sandboxes, also when the thread that is started for a stop ends before it
# has run it, and when the server is deleted meanwhile (qore#10345).  Each test runs the cases of one execution mode,
# and together they run every case (see addPartCase())

class HttpServerStopRestrictedCallerBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;

        const Calls = ("stop", "stopImmediate", "stopNoWait", "stopListener", "stopListenerID", "stopListenerIDNoWait",
            "listener, then stop twice", "stop, then delete", "delete");
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        foreach string caller in (("trusted", "options", "code-safety", "isolated")) {
            foreach string owner in (("own", "host")) {
                foreach bool fail in ((False, True)) {
                    string label = sprintf("%s caller, server of %s%s", caller,
                        owner == "own" ? "the caller" : "the host", fail ? ", the threads fail" : "");
                    addPartCase(1, "ast: " + label, \stopTest(), ("ast", caller, owner, fail));
                    addPartCase(2, "ir: " + label, \stopTest(), ("ir", caller, owner, fail));
                    addPartCase(3, "jit: " + label, \stopTest(), ("jit", caller, owner, fail));
                    addPartCase(4, "tiered: " + label, \stopTest(), ("tiered", caller, owner, fail));
                }
            }
        }
        foreach string caller in (("code-safety", "isolated")) {
            string label = caller + " caller that is interrupted or can start no thread";
            addPartCase(1, "ast: " + label, \limitTest(), ("ast", caller));
            addPartCase(2, "ir: " + label, \limitTest(), ("ir", caller));
            addPartCase(3, "jit: " + label, \limitTest(), ("jit", caller));
            addPartCase(4, "tiered: " + label, \limitTest(), ("tiered", caller));
        }
        string label = "the server is deleted while a stop waits";
        addPartCase(1, "ast: " + label, \deletedTest(), "ast");
        addPartCase(2, "ir: " + label, \deletedTest(), "ir");
        addPartCase(3, "jit: " + label, \deletedTest(), "jit");
        addPartCase(4, "tiered: " + label, \deletedTest(), "tiered");
        label = "the server is deleted while a stop in a request waits";
        addPartCase(1, "ast: " + label, \deletedInRequestTest(), "ast");
        addPartCase(2, "ir: " + label, \deletedInRequestTest(), "ir");
        addPartCase(3, "jit: " + label, \deletedInRequestTest(), "jit");
        addPartCase(4, "tiered: " + label, \deletedInRequestTest(), "tiered");
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private stopTest(string mode, string caller, string owner, bool fail) {
        if (fail && !Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to end the threads");
        }
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, caller, owner, fail ? "fail" : "");
        # the module stops a server of the host in a thread of its own for sandboxed code; no thread that calls the hook
        # is started then
        bool system_threads = owner == "host" && (caller == "code-safety" || caller == "isolated");
        # a sandbox of the default level refuses to delete an object of the host
        bool no_delete = owner == "host" && caller == "isolated";
        string expected = foldl $1 + $2, (map sprintf("%s=stopped\n%s of a subclass=stopped\n", $1, $1), Calls,
            !no_delete || $1 !~ /delete/);
        expected += "stop in two threads=stopped,stopped\n";
        expected += sprintf("ended threads=%s\n", fail && !system_threads ? "some" : "none");
        assertEq(expected, r.stdout);
        assertEq(0, r.rc, "the exit status of the worker");
        if (fail && !system_threads) {
            assertRegex("STOP-THREAD-TEST", r.stderr, "the threads end with the exception");
        } else {
            assertEq("", r.stderr);
        }
    }

    private limitTest(string mode, string caller) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to interrupt the Program in the thread");
        }
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, caller, "own", "limits");
        assertEq("stop, no thread=stopped
threads=0
server stops=1
delete=deleted
stop, interrupted=PROGRAM-INTERRUPTED
threads=1
delete=deleted
stopListenerID, no thread=stopped
threads=0
server stops=0
delete=deleted
stopListenerID, interrupted=PROGRAM-INTERRUPTED
threads=1
delete=deleted
", r.stdout);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private deletedTest(string mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to delete the server before the wait");
        }
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, "trusted", "own", "deleted");
        assertEq("stopImmediate=stopped,stopped
delete=deleted
stopListenerID=stopped,stopped
delete=deleted
", r.stdout);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private deletedInRequestTest(string mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to delete the server before the wait");
        }
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, "trusted", "own", "deleted-in-request");
        assertEq("stopImmediate=request: stopped,stopped
delete=deleted
stopListenerID=request: stopped,stopped
delete=deleted
stopListenerID of its own listener=request: stopped,stopped
delete=deleted
stopListenerID of another server=request: OBJECT-ALREADY-DELETED,stopped
delete=deleted
", r.stdout);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private static hash<ExecModeHarness::ModeRunResult> runWorker(string mode, string caller, string owner,
            string how) {
        string dir = normalize_dir(get_script_dir());
        # native code is not checked here, and is not waited for
        return ExecModeHarness::run_command(sprintf(
            "QORE_MODULE_DIR=%s %s -b --enable-debug --exec-mode=%s %s %s %s %s",
            quote((normalize_dir(dir + "/../../../../qlib"), ENV.QORE_MODULE_DIR ?? ()).join(PathSep)),
            quote(TestInterpreter::qore_interpreter()), mode,
            quote(dir + "/HttpServerStopRestrictedCaller/stop-worker.q"), caller, owner, how), False,
            "QORE_JIT_TIMING=1");
    }

    private static string quote(string value) {
        return "'" + replace(value, "'", "'\"'\"'") + "'";
    }
}
