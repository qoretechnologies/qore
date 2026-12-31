# -*- mode: qore; indent-tabs-mode: nil -*-

/*  HttpServerConcurrentStops.qc Copyright 2026 Qore Technologies, s.r.o.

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

# The cases of the HttpServerConcurrentStops-<n>.qtest tests: stops of a server and of its listeners that run at the
# same time, also in a request that the stops wait for (qore#7692, qore#10345).  Each test runs the cases of one
# execution mode, and together they run every case (see addPartCase())

class HttpServerConcurrentStopsBase inherits QUnit::Test {
    private {
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        foreach string stop in (("stop", "stopImmediate", "stopNoWait", "delete")) {
            foreach hash<auto> i in ((
                {"proto": "h1", "call": "stopListenerID"},
                {"proto": "h1", "call": "stopListener"},
                {"proto": "h1", "call": "own"},
                {"proto": "h1", "call": "server"},
                {"proto": "h2", "call": "stopListenerID"},
                {"proto": "h3", "call": "stopListenerID"},
            )) {
                string label = sprintf("%s: %s in a request during %s", i.proto, i.call, stop);
                addPartCase(1, "ast: " + label, \requestTest(), ("ast", i.proto, stop, i.call));
                addPartCase(2, "ir: " + label, \requestTest(), ("ir", i.proto, stop, i.call));
                addPartCase(3, "jit: " + label, \requestTest(), ("jit", i.proto, stop, i.call));
                addPartCase(4, "tiered: " + label, \requestTest(), ("tiered", i.proto, stop, i.call));
            }
        }
        # the server stops in a request of a listener that another call stops
        foreach string proto in (("h1", "h2", "h3")) {
            string label = proto + ": the server stops in a request during stopListenerID()";
            addPartCase(1, "ast: " + label, \requestTest(), ("ast", proto, "listener", "server"));
            addPartCase(2, "ir: " + label, \requestTest(), ("ir", proto, "listener", "server"));
            addPartCase(3, "jit: " + label, \requestTest(), ("jit", proto, "listener", "server"));
            addPartCase(4, "tiered: " + label, \requestTest(), ("tiered", proto, "listener", "server"));
            # without a drain, whose wait takes the request out of the counts that the stop of the listener waits for
            label = proto + ": the server stops without a drain in a request during stopListenerID()";
            addPartCase(1, "ast: " + label, \requestTest(), ("ast", proto, "listener", "server-now"));
            addPartCase(2, "ir: " + label, \requestTest(), ("ir", proto, "listener", "server-now"));
            addPartCase(3, "jit: " + label, \requestTest(), ("jit", proto, "listener", "server-now"));
            addPartCase(4, "tiered: " + label, \requestTest(), ("tiered", proto, "listener", "server-now"));
        }
        addPartCase(1, "ast: stop notifications that stop the other listeners", \notificationTest(), "ast");
        addPartCase(2, "ir: stop notifications that stop the other listeners", \notificationTest(), "ir");
        addPartCase(3, "jit: stop notifications that stop the other listeners", \notificationTest(), "jit");
        addPartCase(4, "tiered: stop notifications that stop the other listeners", \notificationTest(), "tiered");
        foreach string stop in (("release", "delete")) {
            string label = "HttpListener::stop() ends in the server's destructor after a " + stop;
            addPartCase(1, "ast: " + label, \directTest(), ("ast", stop));
            addPartCase(2, "ir: " + label, \directTest(), ("ir", stop));
            addPartCase(3, "jit: " + label, \directTest(), ("jit", stop));
            addPartCase(4, "tiered: " + label, \directTest(), ("tiered", stop));
        }
        foreach hash<auto> i in ((
            {"name": "a listener is deleted while its stop runs", "call": \deletedTest()},
            {"name": "the server stops a listener that stopListenerID() did not stop", "call": \cancelledTest()},
            {"name": "the server is released while a listener with a QUIC listener stops", "call": \releaseTest()},
        )) {
            addPartCase(1, "ast: " + i.name, i.call, "ast");
            addPartCase(2, "ir: " + i.name, i.call, "ir");
            addPartCase(3, "jit: " + i.name, i.call, "jit");
            addPartCase(4, "tiered: " + i.name, i.call, "tiered");
        }
        foreach string order in (("first", "second")) {
            string label = sprintf("the server and its %s listener are stopped in requests", order);
            addPartCase(1, "ast: " + label, \crossTest(), ("ast", order));
            addPartCase(2, "ir: " + label, \crossTest(), ("ir", order));
            addPartCase(3, "jit: " + label, \crossTest(), ("jit", order));
            addPartCase(4, "tiered: " + label, \crossTest(), ("tiered", order));
        }
        foreach string how in (("listener", "partner")) {
            string label = how + ": stopListenerID() returns when the listener has been removed";
            addPartCase(1, "ast: " + label, \removedTest(), ("ast", how));
            addPartCase(2, "ir: " + label, \removedTest(), ("ir", how));
            addPartCase(3, "jit: " + label, \removedTest(), ("jit", how));
            addPartCase(4, "tiered: " + label, \removedTest(), ("tiered", how));
        }
        set_return_value(main());
    }

    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    private requestTest(string mode, string proto, string stop, string call) {
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, "request", proto, stop, call);
        if (stop == "delete") {
            # the call can also find the server deleted
            assertRegex("^request: (returned|OBJECT-ALREADY-DELETED)\nserver: returned\n$", r.stdout);
        } else {
            assertEq("request: returned\nserver: returned\nlisteners: 0\n", r.stdout);
        }
        assertEq("", r.stderr);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private notificationTest(string mode) {
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, "notification");
        assertEq(strmul("notification: returned\n", 3) + "server: returned\nlisteners: 0\n", r.stdout);
        assertEq("", r.stderr);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private directTest(string mode, string stop) {
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, "direct", stop);
        assertEq("listener: returned\nserver: returned\n", r.stdout);
        assertEq("", r.stderr);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private deletedTest(string mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to hold the stop of a listener");
        }
        check(runWorker(mode, "deleted"), "getListeners(): returned: 1,2\nlast listener: stopped\nserver: returned\n"
            "listeners: 0\n");
    }

    private cancelledTest(string mode) {
        check(runWorker(mode, "cancelled"), "listener: not stopped\nserver: returned\nlisteners: 0\n");
    }

    private releaseTest(string mode) {
        check(runWorker(mode, "release"), "server: returned\n");
    }

    private crossTest(string mode, string order) {
        check(runWorker(mode, "cross", order), "the request that stops the listener: returned\n"
            "the request that stops the server: returned\nlisteners: 0\n");
    }

    #! checks the output of a worker, which writes nothing to stderr and ends without error
    private check(hash<ExecModeHarness::ModeRunResult> r, string expected) {
        assertEq(expected, r.stdout);
        assertEq("", r.stderr);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private removedTest(string mode, string how) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to hold the stop of a listener");
        }
        hash<ExecModeHarness::ModeRunResult> r = runWorker(mode, how);
        assertEq(sprintf("listener: returned, removed\n%s: returned\n",
            how == "partner" ? "TCP listener" : "server"), r.stdout);
        assertEq("", r.stderr);
        assertEq(0, r.rc, "the exit status of the worker");
    }

    private static hash<ExecModeHarness::ModeRunResult> runWorker(string mode, softlist<string> args1, ...) {
        string dir = normalize_dir(get_script_dir());
        # native code is not checked here, and is not waited for
        return ExecModeHarness::run_command(sprintf(
            "QORE_MODULE_DIR=%s %s -b --enable-debug --exec-mode=%s %s %s",
            quote((normalize_dir(dir + "/../../../../qlib"), ENV.QORE_MODULE_DIR ?? ()).join(PathSep)),
            quote(TestInterpreter::qore_interpreter()), mode,
            quote(dir + "/HttpServerConcurrentStops/stops-worker.q"), (args1 + (argv ?? ())).join(" ")), False,
            "QORE_JIT_TIMING=1");
    }

    private static string quote(string value) {
        return "'" + replace(value, "'", "'\"'\"'") + "'";
    }
}
