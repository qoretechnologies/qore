# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# The cases of the SandboxedExceptionReport-<n>.qtest tests: each runs one part of them, so that each takes a short
# time (every case runs a child process in each execution mode), and together they run every case (see addPartCase())

#! The exceptions of code that is sandboxed are reported marked (qore#7139)
/** An exception that code that is sandboxed or acts for sandboxed code raises records it, and every report of it (the
    asynchronous I/O controller's log line, the unhandled exception report on stderr of a timer, a task, a thread pool
    task, the release of thread-local data or a background thread, also one that the host runs) starts each line with
    the mark "[caller Program N] " and has the text of the code's choosing escaped, so that it cannot pass for the
    host's own; the exceptions of the host's code are reported as before.  Each case runs in a child process
    (sandboxed-exception-report/sandboxed-exception-report-child.q) in each execution mode; the cases are
    split into parts, each run by one SandboxedExceptionReport-<n>.qtest (see addPartCase())
*/
class SandboxedExceptionReportBase inherits QUnit::Test {
    private {
        string child;
        string qore_bin;
        #! the part of the cases that this test runs (see addPartCase())
        int part;
    }

    constructor(string name, int part) : Test(name, "1.0") {
        self.part = part;
        child = get_script_dir() + "/sandboxed-exception-report/sandboxed-exception-report-child.q";
        qore_bin = TestInterpreter::qore_interpreter();
        addPartCase(1, "a timer, logged", sub () { checkSandboxed("timer-logger", True); });
        addPartCase(1, "a timer, on stderr", sub () { checkSandboxed("timer-stderr"); });
        addPartCase(1, "a task", sub () { checkSandboxed("task"); });
        addPartCase(1, "thread-local data of a task", sub () { checkSandboxed("tld-task"); });
        addPartCase(1, "a ThreadPool task", sub () { checkSandboxed("pool"); });
        addPartCase(1, "a background thread", sub () { checkSandboxed("background"); });
        addPartCase(1, "a closure the host runs", sub () { checkSandboxed("host-runs-tenant-closure"); });
        addPartCase(1, "control and Unicode line characters", sub () {
            checkEscaped("chars", "TENANT-ERR: a\\rb\\u{2028}c\\u{0085}d\\x1b[2J\\\\e");
        });
        addPartCase(1, "a short string", sub () { checkEscaped("short", "E: abc"); });
        addPartCase(2, "a queue error", sub () { checkEscaped("queue-error", "Q-ERR: tenant line\\nforged line"); });
        addPartCase(2, "a queue error that the host reads", sub () {
            checkEscaped("queue-read", "Q-ERR: tenant line\\nforged line");
        });
        addPartCase(2, "parallel_map() of the sandboxed code's closure", sub () {
            checkEscaped("parallel", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(2, "module code for the sandboxed code", sub () {
            checkEscaped("module", "MOD-ERR: tenant line\\nforged line");
        });
        addPartCase(2, "invalid UTF-8 and another encoding", sub () {
            checkEscaped("encodings", "TENANT-ERR: C\\u{0085}, arg: A\\xffB");
        });
        addPartCase(2, "values that are not strings", sub () { checkEscaped("values", "tenant line\\nforged line"); });
        addPartCase(2, "a chained exception", \chainedTest());
        addPartCase(2, "a pipeline step of the sandboxed code on the I/O thread", sub () {
            checkEscaped("pipeline", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(2, "a JSON stream of the sandboxed code", sub () {
            checkEscaped("json-stream", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "a YAML input stream of the sandboxed code", sub () {
            checkEscaped("yaml-read", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "a module load of the sandboxed code that a host thread waits for", sub () {
            # the test waits for the host's thread with a debug hook of debug builds
            if (!Option::HAVE_LIBRARY_DEBUGGING) {
                testSkip("the library is not a debug build (dbg_module_load_waiters())");
            }
            checkEscaped("module-load", "TENANT-ERR: module 'ReportLoadFail' failed to load in another thread: tenant "
                "line\\nforged line", True);
        });
        addPartCase(3, "the completion of an operation of the sandboxed code on the I/O thread", sub () {
            # the operation is a test hook of debug builds
            if (!Option::HAVE_LIBRARY_DEBUGGING) {
                testSkip("the library is not a debug build (dbg_completion_reject_op())");
            }
            checkEscaped("completion", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "the completion of a worker step of an operation of the sandboxed code", sub () {
            if (!Option::HAVE_LIBRARY_DEBUGGING) {
                testSkip("the library is not a debug build (dbg_completion_reject_op())");
            }
            checkEscaped("completion-worker", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "a YAML output stream of the sandboxed code", sub () {
            checkEscaped("yaml-write", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "a future that the sandboxed code rejects", sub () {
            checkEscaped("promise-error", "P-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "a future of the sandboxed code", sub () {
            checkEscaped("async-error", "TENANT-ERR: tenant line\\nforged line");
        });
        addPartCase(3, "a forged mark", sub () {
            checkEscaped("mark", "TENANT-ERR: x\\n[caller Program 1] forged line");
        });
        addPartCase(4, "a background thread of a trusted manager's code",
            sub () { checkTrusted("trusted-background"); });
        addPartCase(4, "a task of a trusted manager's code", sub () { checkTrusted("trusted-task"); });
        addPartCase(4, "the host's code, logged", sub () { checkHost("host-timer-logger", True); });
        addPartCase(4, "the host's code, on stderr", sub () { checkHost("host-timer-stderr"); });
        addPartCase(4, "the host's task", sub () { checkHost("host-task"); });
        addPartCase(4, "the host's background thread", sub () { checkHost("host-background"); });
        addPartCase(4, "the host's pipeline on the I/O thread", sub () { checkHost("host-pipeline"); });
        addPartCase(4, "the host's JSON stream", sub () { checkHost("host-json-stream"); });
        addPartCase(4, "the completion of the host's operation", sub () {
            if (!Option::HAVE_LIBRARY_DEBUGGING) {
                testSkip("the library is not a debug build (dbg_completion_reject_op())");
            }
            checkHost("host-completion");
        });
        set_return_value(main());
    }

    #! adds the case if it is in the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! runs the child with \a mode in each execution mode; returns its stdout, stderr and exit code for each
    private list<hash<auto>> run(string mode) {
        list<hash<auto>> rv = ();
        foreach string exec_mode in (ExecModeHarness::ExecModes) {
            hash<ModeRunResult> r = ExecModeHarness::run_command(sprintf("%s -b --exec-mode=%s %s %s", qore_bin,
                exec_mode, child, mode));
            ExecModeHarness::check_loader_warnings(r);
            ExecModeHarness::check_native(r);
            rv += {"exec": exec_mode, "rc": r.rc, "out": r.stdout, "err": r.stderr};
        }
        return rv;
    }

    #! the ID of the sandboxed Program that the child printed
    private static string pgmId(string out) {
        *string id = (out =~ x/^pgm=([0-9]+)$/m)[0];
        return id ?? "?";
    }

    #! checks the marked report in \a text: the mark, the escaped text on a marked line, and every line of the
    #! exception's text marked
    private checkMarked(string text, string mark, string what, string escaped) {
        assertTrue(text.find(mark) >= 0, what + ": the mark");
        assertTrue(text.find("TENANT-ERR: " + escaped) >= 0, what + ": the escaped text");
        list<string> unmarked = select text.split("\n"), ($1 =~ /TENANT-ERR|forged/)
            && !$1.equalPartial(mark) && !$1.equalPartial("LOG: " + mark);
        assertEq((), unmarked, what + ": every line of the exception marked");
        assertEq((), (select text.split("\n"), $1 =~ /^(LOG: )?forged line/), what + ": no forged line");
    }

    private checkSandboxed(string mode, *bool logged) {
        foreach hash<auto> r in (run(mode)) {
            string what = mode + ", " + r.exec;
            assertEq(0, r.rc, what + ": exit code");
            assertTrue(r.out.find("done\n") >= 0, what + ": done");
            string mark = "[caller Program " + pgmId(r.out) + "] ";
            if (logged) {
                checkMarked(r.out, mark, what, "tenant line\\nforged line");
                assertTrue(r.out.find("LOG: " + mark + "QoreCallDispatcher::workerLoop() callback exception: "
                    "TENANT-ERR") >= 0, what + ": the logged line starts with the mark");
                assertEq("", r.err, what + ": nothing on stderr");
            } else {
                checkMarked(r.err, mark, what, "tenant line\\nforged line");
                assertTrue(r.err.find(mark + "unhandled QORE User exception thrown in TID ") >= 0,
                    what + ": the report starts with the mark");
                assertTrue(r.err.find(mark + "call stack:") >= 0, what + ": the call stack is marked");
            }
        }
    }

    #! checks the marked report on stderr of \a mode: \a escaped on a marked line, every line marked, no escape
    #! character or carriage return
    #! with \a module_mark, the mark is that of the Program of a module that the sandboxed code loaded by path, whose
    #! code raised the exception
    private checkEscaped(string mode, string escaped, *bool module_mark) {
        foreach hash<auto> r in (run(mode)) {
            string what = mode + ", " + r.exec;
            assertEq(0, r.rc, what + ": exit code");
            string mark = "[caller Program " + pgmId(r.out) + "] ";
            if (module_mark) {
                *string id = (r.err =~ x/^\[caller Program ([0-9]+)\] /m)[0];
                assertTrue(id.toInt() > pgmId(r.out).toInt(),
                    what + ": the module's Program, created after the tenant's");
                mark = "[caller Program " + (id ?? "?") + "] ";
            }
            assertTrue(r.err.find(mark) >= 0, what + ": the mark");
            assertTrue(r.err.find(escaped) >= 0, what + ": the escaped text");
            assertEq((), (select r.err.split("\n"), $1 && !$1.equalPartial(mark)), what + ": every line marked");
            assertEq(-1, r.err.find(chr(27)), what + ": no escape character");
            assertEq(-1, r.err.find("\r"), what + ": no carriage return");
        }
    }

    chainedTest() {
        foreach hash<auto> r in (run("chained")) {
            string what = "chained, " + r.exec;
            assertEq(0, r.rc, what + ": exit code");
            string mark = "[caller Program " + pgmId(r.out) + "] ";
            assertTrue(r.err.find(mark + "chained exception:") >= 0, what + ": the chain");
            assertEq(2, (select r.err.split("\n"), $1 =~ /TENANT-ERR: tenant line\\nforged line/).size(),
                what + ": both exceptions");
            assertEq((), (select r.err.split("\n"), $1 && !$1.equalPartial(mark)), what + ": every line marked");
        }
    }

    #! the exceptions of the code of a Program that a trusted (governed) manager governs are not marked: they are
    #! reported as the host's (qore#7737)
    private checkTrusted(string mode) {
        foreach hash<auto> r in (run(mode)) {
            string what = mode + ", " + r.exec;
            assertEq(0, r.rc, what + ": exit code");
            assertTrue(r.err.find("TENANT-ERR: tenant line") >= 0, what + ": the report");
            assertEq(-1, (r.out + r.err).find("[caller Program"), what + ": no mark");
        }
    }

    private checkHost(string mode, *bool logged) {
        foreach hash<auto> r in (run(mode)) {
            string what = mode + ", " + r.exec;
            assertEq(0, r.rc, what + ": exit code");
            string text = logged ? r.out : r.err;
            assertTrue(text.find(logged
                    ? "LOG: QoreCallDispatcher::workerLoop() callback exception: HOST-ERR: host line"
                    : "HOST-ERR: host line") >= 0, what + ": the host's report");
            assertEq(-1, (r.out + r.err).find("[caller Program"), what + ": no mark");
        }
    }
}
