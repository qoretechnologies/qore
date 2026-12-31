# -*- mode: qore; indent-tabs-mode: nil -*-

/*  ConnectionSchemeLockRelease.qc Copyright 2026 Qore Technologies, s.r.o.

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

# the lock of the connection scheme registry is released in every case

# The cases of the ConnectionSchemeLockRelease-<n>.qtest tests: each runs one part of them (see addPartCase()), and
# together they run every case.  A case at the end of the stack makes 1,000 to 2,000 calls.

class ConnectionSchemeLockReleaseBase inherits QUnit::Test {
    private {
        #! the stack of the threads that call the registry at different depths
        const StackSize = 1024 * 1024;

        #! the stack is made larger in steps of a page, so that it ends at different places of the call
        const PageSize = 4096;
        const Pages = 5;

        #! how many small frames of each of two kinds are added at each depth, for the same reason
        const Pads = 4;

        #! the limit for an answer of the registry to another thread; reached only if the lock is kept
        const AnswerLimit = 20s;

        #! the depths that are tried for the first call; the search ends when the call is no longer reached
        const MaxDepth = 1 << 16;

        #! True when the current try reached the call
        bool reached;

        #! the part of the cases that this test runs
        int part;

        #! the call at the end of the recursion
        code<nothing()> leaf;

        #! numbers the schemes that the test registers
        int seq = 0;

        #! the scheme of the current try
        string scheme;

        #! the revision of the registry before the current try
        int revision;

        #! code that a sandbox governs; its publisher runs without the lock, which is taken before and after it
        Program sandboxed(PO_NEW_STYLE | PO_NO_CHILD_PO_RESTRICTIONS);

        #! connections whose subtype information was not used yet
        FilesystemConnection file_conn("file", "file", "file:///", {}, {});
        FtpConnection ftp_conn("ftp", "ftp", "ftp://localhost", {}, {});
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        hash<string, code<nothing()>> calls = {
            "registered scheme": sub () { ConnectionSchemeCache::getScheme("http"); },
            "pending scheme": sub () { ConnectionSchemeCache::getScheme(scheme); },
            "register": sub () {
                ConnectionSchemeCache::registerScheme(scheme + "-new", HttpConnection::ConnectionScheme);
            },
            "register pending": sub () {
                ConnectionSchemeCache::registerPendingScheme(scheme + "-new", sub () {});
            },
            "deregister": sub () { ConnectionSchemeCache::deregisterScheme(scheme); },
            "revision": sub () { ConnectionSchemeCache::getRegistryRevision(); },
            "snapshot": sub () {
                ConnectionSchemeCache::publishStableRegistrySnapshot(ConnectionSchemeCache::getRegistryRevision(),
                    auto sub () { return ConnectionSchemeCache::getScheme("http"); });
            },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            addPartCase(1, "end of the stack: " + i.key, \endOfStackTest(), (i.key, i.value));
        }
        calls = {
            "sandboxed snapshot": sub () { sandboxed.callFunction("snapshot", revision); },
            "get": sub () { ConnectionSchemeCache::get(); },
            "size": sub () { ConnectionSchemeCache::size(); },
            "empty": sub () { ConnectionSchemeCache::empty(); },
            "list": sub () { ConnectionSchemeCache::listSchemes(); },
            "list all": sub () { ConnectionSchemeCache::listAllSchemeNames(); },
            "load all": sub () { ConnectionSchemeCache::getLoadAll(); },
            # the first call that succeeds stores the information, and no later call takes the lock; if a call kept
            # it, the next one of the same thread raises an exception
            "file subtypes": sub () { file_conn.getDataProviderSubtypes(); },
            "ftp subtypes": sub () { ftp_conn.getDataProviderSubtypes(); },
        };
        sandboxed.setSandboxManager(new SandboxManager());
        sandboxed.parse("%modern
%requires ConnectionProvider
auto sub snapshot(int revision) {
    return ConnectionSchemeCache::publishStableRegistrySnapshot(revision, auto sub () { return 1; });
}", "sandboxed");
        # only the call itself is at the end of the stack, not the load of the modules
        ConnectionSchemeCache::getLoadAll();
        load_module("FilePoller");
        load_module("FtpPoller");
        foreach hash<auto> i in (calls.pairIterator()) {
            addPartCase(2, "end of the stack: " + i.key, \endOfStackTest(), (i.key, i.value));
        }
        addPartCase(2, "cancelled thread", \cancelTest());
        addPartCase(2, "exception while the lock is held", \exceptionTest());
        addPartCase(2, "nested lookup", \nestedTest());

        set_return_value(main());
    }

    #! Adds a case of the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Calls the registry at the end of the stack, with the stack ending at many places of the call
    private endOfStackTest(string name, code<nothing()> call) {
        # registers the scheme and what its lookup needs with a normal stack
        ConnectionSchemeCache::getScheme("http");
        leaf = call;

        hash<auto> h = {"depth": 0, "failed": 0, "passed": 0, "kept": "", "other": ()};
        for (int page = 0; page < Pages && !h.kept; ++page) {
            Queue result();
            int size = set_default_thread_stack_size(StackSize + page * PageSize);
            {
                on_exit set_default_thread_stack_size(size);
                background runDepths(result);
            }
            hash<auto> rv = result.get();
            if (rv.ex) {
                throw rv.ex.err, rv.ex.desc;
            }
            h.depth = rv.depth;
            h.failed += rv.failed;
            h.passed += rv.passed;
            h.kept = rv.kept;
            h.other += rv.other;
        }
        # the search found the end of the stack, and calls ended there with an exception
        assertGt(0, h.depth, name + ": depth");
        assertGt(0, h.failed, name + ": calls that ended with the stack");
        assertGt(0, h.passed, name + ": calls that returned");
        assertEq("", h.kept, name + ": every call released the lock");
        assertEq((), h.other, name + ": no other exception");
        if (m_options.verbose > 2) {
            printf("%s: depth %d, %d calls failed, %d returned\n", name, h.depth, h.failed, h.passed);
        }
    }

    #! Finds the greatest depth at which the call is still reached and makes the calls from there
    private runDepths(Queue result) {
        hash<auto> rv = {"depth": 0, "failed": 0, "passed": 0, "kept": "", "other": ()};
        try {
            int lo = 0;
            int hi = 1;
            while (hi < MaxDepth) {
                tryDepth(hi, 0);
                if (!reached) {
                    break;
                }
                lo = hi;
                hi *= 2;
            }
            while (hi - lo > 1) {
                int mid = (lo + hi) / 2;
                tryDepth(mid, 0);
                if (reached) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            rv.depth = lo;
            # from the greatest depth up to the first one at which every call has enough stack
            for (int depth = lo + 1; depth > 0 && !rv.kept; --depth) {
                int failed = rv.failed;
                for (int pad = 0; pad < Pads * Pads; ++pad) {
                    *hash<ExceptionInfo> ex = tryDepth(depth, pad);
                    if (!reached) {
                        continue;
                    }
                    if (!ex) {
                        ++rv.passed;
                    } else if (ex.err == "STACK-LIMIT-EXCEEDED") {
                        ++rv.failed;
                    } else {
                        rv.other += ex.err + ": " + ex.desc;
                    }
                    # another thread gets an answer, and the scheme of the try can be used
                    if (*string err = checkOtherThread()) {
                        rv.kept = sprintf("depth %d + %d: %s", depth, pad, err);
                        break;
                    }
                }
                if (depth < lo && rv.failed == failed) {
                    break;
                }
            }
        } catch (hash<ExceptionInfo> ex) {
            rv.ex = ex;
        }
        result.push(rv);
    }

    #! One try: a new pending scheme, then the call below \a depth levels of data and \a pad small frames
    /** The schemes of the last try are removed, as some calls go through every scheme of the registry.
    */
    private *hash<ExceptionInfo> tryDepth(int depth, int pad) {
        reached = False;
        if (scheme) {
            map ConnectionSchemeCache::deregisterScheme($1), (scheme, scheme + "-new");
        }
        string name = scheme = sprintf("lock-release-%d", ++seq);
        ConnectionSchemeCache::registerPendingScheme(name, sub () {
            ConnectionSchemeCache::registerScheme(name, HttpConnection::ConnectionScheme);
        });
        revision = ConnectionSchemeCache::getRegistryRevision();
        auto data = "leaf";
        for (int i = 0; i < depth; ++i) {
            data = i % 2 ? {"a": data} : (data,);
        }
        try {
            padFrames(pad / Pads, pad % Pads, data);
        } catch (hash<ExceptionInfo> ex) {
            return ex;
        }
    }

    #! Adds \a a frames of a method with statements in a block and \a b frames of a method with one expression
    private padFrames(int a, int b, auto data) {
        if (a) {
            padFrames(a - 1, b, data);
            return;
        }
        padExpr(b, data);
    }

    private auto padExpr(int b, auto data) {
        return b ? padExpr(b - 1, data) : walk(data);
    }

    #! Walks nested data with one call for each level
    private auto walk(auto data) {
        switch (data.typeCode()) {
            case NT_HASH: {
                return walk(data.a);
            }
            case NT_LIST: {
                return walk(data[0]);
            }
            default: {
                reached = True;
                leaf();
                break;
            }
        }
    }

    #! Returns a description if the registry does not answer another thread
    private *string checkOtherThread(string name = "http") {
        Queue answer();
        code<nothing()> ask = sub () {
            try {
                answer.push(exists ConnectionSchemeCache::getScheme(name) ? "ok" : "no scheme");
            } catch (hash<ExceptionInfo> ex) {
                answer.push(ex.err + ": " + ex.desc);
            }
        };
        # a pending scheme too: its initialization takes the locks that a registered scheme does not need
        string pending = sprintf("lock-release-check-%d", ++seq);
        code<nothing()> ask_pending = sub () {
            try {
                # here and not in the calling thread, which would wait without a limit for a lock that is kept
                ConnectionSchemeCache::registerPendingScheme(pending, sub () {
                    ConnectionSchemeCache::registerScheme(pending, HttpConnection::ConnectionScheme);
                });
                answer.push(exists ConnectionSchemeCache::getScheme(pending) ? "ok" : "no scheme");
            } catch (hash<ExceptionInfo> ex) {
                answer.push(ex.err + ": " + ex.desc);
            }
        };
        background ask();
        background ask_pending();
        for (int i = 0; i < 2; ++i) {
            string str;
            try {
                str = answer.get(AnswerLimit);
            } catch (hash<ExceptionInfo> ex) {
                return "no answer for another thread: " + ex.err;
            }
            if (str != "ok") {
                return str;
            }
        }
        # no lock is kept, so that this call does not wait
        ConnectionSchemeCache::deregisterScheme(pending);
    }

    #! Cancels the current thread from another one; returns when the request is there
    /** A thread cannot cancel itself.  The wait does not see the request, so the caller goes on until its next
        cancellation point.
    */
    private static cancelThisThread() {
        int tid = gettid();
        defer_thread_cancel(sub () {
            Counter done(1);
            background sub () {
                on_exit done.dec();
                cancel_thread(tid, "test");
            }();
            done.waitForZero(AnswerLimit);
        });
        if (!thread_cancelled()) {
            throw "TEST-ERROR", "the thread is not cancelled";
        }
    }

    #! A thread with a pending cancellation releases the lock
    private cancelTest() {
        hash<string, code<nothing()>> calls = {
            "before the lookup": sub () {
                ConnectionSchemeLockReleaseBase::cancelThisThread();
                ConnectionSchemeCache::getScheme("http");
            },
            "in the initialization": sub () {
                string name = sprintf("lock-release-cancel-%d", ++seq);
                ConnectionSchemeCache::registerPendingScheme(name, sub () {
                    ConnectionSchemeLockReleaseBase::cancelThisThread();
                    ConnectionSchemeCache::registerScheme(name, HttpConnection::ConnectionScheme);
                });
                ConnectionSchemeCache::getScheme(name);
            },
            "with the lock held": sub () {
                ConnectionSchemeCache::publishStableRegistrySnapshot(ConnectionSchemeCache::getRegistryRevision(),
                    auto sub () {
                        ConnectionSchemeLockReleaseBase::cancelThisThread();
                        return ConnectionSchemeCache::getScheme("http");
                    });
            },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            code<nothing()> call = i.value;
            Queue result();
            # stays alive until the other thread has its answer, as the end of a thread releases its locks
            Counter checked(1);
            background sub () {
                string err = "";
                try {
                    call();
                    # a check point, if the call had none
                    usleep(1us);
                } catch (hash<ExceptionInfo> ex) {
                    err = ex.err;
                }
                # the request stays until then: the thread would end at its next wait, which releases its locks
                clear_thread_cancel();
                result.push(err);
                checked.waitForZero();
            }();
            {
                on_exit checked.dec();
                assertEq("THREAD-CANCELLED", result.get(), i.key);
                assertNothing(checkOtherThread(), i.key + ": released");
            }
        }
    }

    #! An exception that is raised while the lock is held releases it
    private exceptionTest() {
        int revision = ConnectionSchemeCache::getRegistryRevision();
        assertThrows("TEST-ERROR", sub () {
            ConnectionSchemeCache::publishStableRegistrySnapshot(revision, auto sub () {
                throw "TEST-ERROR", "publisher";
            });
        });
        assertNothing(checkOtherThread(), "publisher");

        # an old revision
        assertThrows("CONNECTION-SCHEME-SNAPSHOT-STALE", sub () {
            ConnectionSchemeCache::publishStableRegistrySnapshot(revision - 1, auto sub () { return 1; });
        });
        assertNothing(checkOtherThread(), "old revision");

        string name = sprintf("lock-release-exception-%d", ++seq);
        ConnectionSchemeCache::registerPendingScheme(name, sub () { throw "TEST-ERROR", "initialization"; });
        assertThrows("TEST-ERROR", sub () { ConnectionSchemeCache::getScheme(name); });
        assertNothing(checkOtherThread(), "initialization");
    }

    #! A lookup by the thread that holds the lock leaves it held, and the outer call releases it
    private nestedTest() {
        Queue started();
        Queue answer();
        bool early;
        auto rv = ConnectionSchemeCache::publishStableRegistrySnapshot(ConnectionSchemeCache::getRegistryRevision(),
            auto sub () {
                auto nested = ConnectionSchemeCache::getScheme("http");
                background sub () {
                    started.push(True);
                    ConnectionSchemeCache::getScheme("http");
                    answer.push(True);
                }();
                started.get();
                # the other thread cannot have an answer, as the nested lookup did not release the lock
                early = !answer.empty();
                return nested;
            });
        assertTrue(exists rv, "nested lookup");
        assertFalse(early, "the nested lookup keeps the lock of the outer call");
        assertTrue(answer.get(AnswerLimit), "the outer call released the lock");
        assertNothing(checkOtherThread(), "after the nested lookup");
    }
}
