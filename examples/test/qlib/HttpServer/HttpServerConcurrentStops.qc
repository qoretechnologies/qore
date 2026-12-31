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
            {"name": "a request of a listener that was deleted while it stops stops the server",
                "call": \deletedRequestTest()},
            {"name": "the server is deleted while a call waits for a stop that stopListenerIDNoWait() began",
                "call": \reservedDeleteTest()},
            {"name": "stopListenerID() stops the listener when its thread is cancelled", "call": \cancelledTest()},
            {"name": "a listener whose stop() does not call the base method", "call": \unbegunTest()},
            {"name": "the server stops a listener whose stop() does not call the base method",
                "call": \unbegunServerTest()},
            {"name": "the server's stop ends when the stop() of a listener raises an exception",
                "call": \unbegunErrorTest()},
            {"name": "the controller stops a listener whose stop() does not call the base method",
                "call": \unbegunControllerTest()},
            {"name": "a listener whose stop() does not call the base method loses its last handler",
                "call": \unbegunHandlerTest()},
            {"name": "a request that stops another listener waits until it is removed", "call": \waitsTest()},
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
        foreach int n in ((2, 3)) {
            string label = sprintf("requests of %d listeners stop the next listener each", n);
            addPartCase(1, "ast: " + label, \mutualTest(), ("ast", n));
            addPartCase(2, "ir: " + label, \mutualTest(), ("ir", n));
            addPartCase(3, "jit: " + label, \mutualTest(), ("jit", n));
            addPartCase(4, "tiered: " + label, \mutualTest(), ("tiered", n));
        }
        foreach list<string> args in ((
            ("direct", "first"), ("direct", "second"), ("both", "first"), ("handler", "first"), ("handler", "second"),
            ("server", "first"), ("server", "second"), ("io", "first"), ("io", "second"),
        )) {
            string label = sprintf("a request that runs the stop itself and another one stop each other's listeners: "
                "%s, %s", args[0], args[1]);
            addPartCase(1, "ast: " + label, \inlineTest(), ("ast", args[0], args[1]));
            addPartCase(2, "ir: " + label, \inlineTest(), ("ir", args[0], args[1]));
            addPartCase(3, "jit: " + label, \inlineTest(), ("jit", args[0], args[1]));
            addPartCase(4, "tiered: " + label, \inlineTest(), ("tiered", args[0], args[1]));
        }
        foreach string stop in (("reserved", "own")) {
            string label = sprintf("a request stops the QUIC listener of its TLS listener, which stops: %s", stop);
            addPartCase(1, "ast: " + label, \pairTest(), ("ast", stop));
            addPartCase(2, "ir: " + label, \pairTest(), ("ir", stop));
            addPartCase(3, "jit: " + label, \pairTest(), ("jit", stop));
            addPartCase(4, "tiered: " + label, \pairTest(), ("tiered", stop));
        }
        foreach string order in (("tls-first", "quic-first", "quic-deleted")) {
            string label = "requests of a TLS listener and of its QUIC listener stop each other's listener: " + order;
            addPartCase(1, "ast: " + label, \pairCircleTest(), ("ast", order));
            addPartCase(2, "ir: " + label, \pairCircleTest(), ("ir", order));
            addPartCase(3, "jit: " + label, \pairCircleTest(), ("jit", order));
            addPartCase(4, "tiered: " + label, \pairCircleTest(), ("tiered", order));
        }
        foreach string deleted in (("tls", "quic", "quic-reserved")) {
            string label = "an HTTP/3 request stops a listener when one of its TLS/QUIC pair was deleted: " + deleted;
            addPartCase(1, "ast: " + label, \deletedPairTest(), ("ast", deleted));
            addPartCase(2, "ir: " + label, \deletedPairTest(), ("ir", deleted));
            addPartCase(3, "jit: " + label, \deletedPairTest(), ("jit", deleted));
            addPartCase(4, "tiered: " + label, \deletedPairTest(), ("tiered", deleted));
        }
        # the waits of a request that has the only handler thread
        foreach string stop in (("server", "listener")) {
            string label = "another request gets a handler thread while a request waits: " + stop;
            addPartCase(1, "ast: " + label, \workerTest(), ("ast", stop));
            addPartCase(2, "ir: " + label, \workerTest(), ("ir", stop));
            addPartCase(3, "jit: " + label, \workerTest(), ("jit", stop));
            addPartCase(4, "tiered: " + label, \workerTest(), ("tiered", stop));
        }
        foreach string how in (("notify-server", "notify-listener", "notify-handler", "notify-inline",
                "notify-immediate", "notify-bind", "notify-reserved", "handler-server", "handler-listener", "override",
                "started-server", "started-listener", "wait", "mark", "mark-error")) {
            string label = "code that a stop calls does not wait for a stop: " + how;
            addPartCase(1, "ast: " + label, \stopCodeTest(), ("ast", how));
            addPartCase(2, "ir: " + label, \stopCodeTest(), ("ir", how));
            addPartCase(3, "jit: " + label, \stopCodeTest(), ("jit", how));
            addPartCase(4, "tiered: " + label, \stopCodeTest(), ("tiered", how));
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

    private deletedRequestTest(string mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to see that the stop waits for the request");
        }
        check(runWorker(mode, "deleted-request"), "request: returned\nlisteners: 0\n");
    }

    private stopCodeTest(string mode, string how) {
        if (how == "mark-error" && !Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to raise an exception in a stop");
        }
        string expected;
        switch (how) {
            case "override":
            case /^notify/: expected = "code of the stop: returned\nrequest: returned\n"; break;
            case /^handler/: expected = "code of the stop: returned\nstopListenerID: returned\n"; break;
            case "started-server": expected = "listenerStarted: returned\naddListener: returned\n"; break;
            case "started-listener":
                expected = "listenerStarted: returned\naddListener: returned\nrequest: returned\n";
                break;
            case "wait": expected = "code of the stop: HTTP-SERVER-ERROR\nits thread: returned, removed\n"; break;
            case /^mark/:
                expected = "code of the stop: TEST-ERROR\nserver: stopped, handler pool: THREADPOOL-ERROR\n";
                break;
        }
        check(runWorker(mode, "stop-code", how), expected + "server: returned\nlisteners: 0\n");
    }

    private reservedDeleteTest(string mode) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to see that the call waits");
        }
        check(runWorker(mode, "reserved-delete"), "delete: returned\nstopListenerID: returned\n");
    }

    private workerTest(string mode, string stop) {
        if (stop == "server" && !Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to see the first wait of the stop");
        }
        check(runWorker(mode, "worker", stop), "other request: waits\n"
            + (stop == "server" ? "in the stop: runs\n" : "")
            + "request 0: returned\nrequest 1: returned\nlistener: stopped\n");
    }

    private unbegunTest(string mode) {
        foreach string call in ("stopListenerID", "stopListener", "stopListenerIDNoWait") {
            check(runWorker(mode, "unbegun", call), sprintf("first: %s\nsecond: HTTP-SERVER-ERROR\n"
                "again: HTTP-SERVER-ERROR\nlistener: not stopped\nwith the base method: returned\n"
                "listener: stopped\nlisteners: 1\n",
                call == "stopListenerIDNoWait" ? "returned" : "HTTP-SERVER-ERROR"));
        }
    }

    private cancelledTest(string mode) {
        check(runWorker(mode, "cancelled"), "stopListenerID: returned\nlistener: stopped\n"
            "again: INVALID-LISTENER-ERROR\nserver: returned\nlisteners: 0\n");
    }

    private mutualTest(string mode, int n) {
        check(runWorker(mode, "mutual", n.toString()), (foldl $1 + $2, (map sprintf("request %d: returned\n", $1),
            xrange(n))) + "listeners: returned\nlisteners: 0\n");
    }

    private inlineTest(string mode, string how, string order) {
        check(runWorker(mode, "inline", how, order), "request 0: returned\nrequest 1: returned\nlisteners: returned\n"
            "listeners: 0\n");
    }

    private waitsTest(string mode) {
        check(runWorker(mode, "waits"), "the stopped listener: served: True stopped: True listed: False\n"
            "request 0: returned\nrequest 1: returned\n");
    }

    private pairTest(string mode, string stop) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to see that the stop has made its reservations");
        }
        check(runWorker(mode, "pair", stop), sprintf("protocol: h1\nQUIC listener: %s\nrequest: returned\n"
            "stop: returned\nlisteners: 1\n", stop == "own" ? "stopped" : "not stopped"));
    }

    private pairCircleTest(string mode, string order) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to see that a stop has begun");
        }
        check(runWorker(mode, "pair-circle", order), "protocols: h3 h1\nHTTP/3 request: returned\n"
            "HTTP/1.1 request: returned\nlisteners: 0\n");
    }

    private deletedPairTest(string mode, string deleted) {
        if (!Option::HAVE_LIBRARY_DEBUGGING) {
            testSkip("needs a debug build of the library to see that a request waits for a stop");
        }
        check(runWorker(mode, "deleted-pair", deleted), "protocol: h3\nHTTP/3 request: does not wait\n"
            "its result: returned\n" + (deleted == "tls" ? "request of B: returned\n" : "") + "listeners: 0\n");
    }

    private unbegunServerTest(string mode) {
        check(runWorker(mode, "unbegun", "server"), "server: returned\nstopped: 3 of 3\nlisteners: 0\n");
    }

    private unbegunErrorTest(string mode) {
        map check(runWorker(mode, "unbegun", $1.key), $1.value + "THREADPOOL-ERROR\nstopped: 3 of 3\n"), {
            "error": "server: TEST-ERROR\nserver: stopped, handler pool: ",
            # an error that is named as an interruption does not end the stop half-way either; the caller that waits
            # for the stop does not get it, as another thread was interrupted
            "interruption": "server: returned\nserver: stopped, handler pool: ",
        }.pairIterator();
    }

    private unbegunControllerTest(string mode) {
        check(runWorker(mode, "unbegun", "controller"), "stopListenerID: HTTP-SERVER-ERROR\nlistener: stopped\n");
    }

    private unbegunHandlerTest(string mode) {
        check(runWorker(mode, "unbegun", "handler"), "remove: HTTP-SERVER-ERROR\nstopListenerID: returned\n"
            "listener: stopped\n");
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
