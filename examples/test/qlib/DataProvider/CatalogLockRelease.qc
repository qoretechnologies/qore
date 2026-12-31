# -*- mode: qore; indent-tabs-mode: nil -*-

/*  CatalogLockRelease.qc Copyright 2026 Qore Technologies, s.r.o.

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

# the lock of the application and action catalog is released in every case

# The cases of the CatalogLockRelease-<n>.qtest tests: each runs one part of them (see addPartCase()), and together they
# run every case.  A case with depths makes about 2,000 calls, each with new applications.

#! Ends a publication when another thread waits for it
class EndPublication inherits Counter {
    public {
        #! the number of waits
        static int waits = 0;
    }

    private {
        string app;
    }

    constructor(string app) {
        self.app = app;
    }

    waitForZero() {
        ++waits;
        CatalogLockReleaseBase::endPublication(app);
    }
}

#! Cancels the thread that waits for a publication, in its wait
class CancelledWait inherits Counter {
    constructor() : Counter(1) {
    }

    waitForZero() {
        CatalogLockReleaseBase::cancelThisThread();
        # raises the error of the cancellation
        Counter::waitForZero(CatalogLockReleaseBase::AnswerLimit);
        throw "TEST-ERROR", "the wait was not ended";
    }
}

#! Records in its destructor if the catalog can be used
class CatalogUser {
    private {
        Queue result;
    }

    constructor(Queue result) {
        self.result = result;
    }

    destructor() {
        try {
            DataProviderActionCatalog::getCatalogRevision();
            result.push("ok");
        } catch (hash<ExceptionInfo> ex) {
            result.push(ex.err);
        }
    }

    call() {
    }
}

class CatalogLockReleaseBase inherits QUnit::Test {
    public {
        const Catalog = "DataProvider::DataProviderActionCatalog";

        #! the limit for an answer of the catalog to another thread
        const AnswerLimit = 20s;
    }

    private {
        #! the size of the threads that call the catalog at different depths
        const ThreadSize = 1024 * 1024;

        #! the size of the threads that start an application with many actions
        const StartSize = 2 * 1024 * 1024;

        #! the size is made larger in steps of a page, so that it ends at different places of the call
        const PageSize = 4096;
        const Pages = 5;

        #! how many small frames of each of two kinds are added at each depth, for the same reason
        const Pads = 4;

        #! the number of actions of the application that is started
        const Actions = 400;

        #! the depths that are tried for the first call; the search ends when the call is no longer reached
        const MaxDepth = 1 << 16;

        #! True when the current try reached the call
        bool reached;

        #! the part of the cases that this test runs
        int part;

        #! the call at the end of the recursion
        code<nothing()> leaf;

        #! numbers the applications that the test registers
        int seq = 0;

        #! the application of the current try: registered with one action
        string app;

        #! the application of the current try that is not registered yet
        string new_app;
    }

    constructor(string name, int part) : QUnit::Test(name, "1.0", \ARGV) {
        self.part = part;
        hash<string, code<nothing()>> calls = {
            "revision": sub () { DataProviderActionCatalog::getCatalogRevision(); },
            "app": sub () { DataProviderActionCatalog::getApp(app); },
            "pending app": sub () { DataProviderActionCatalog::getApp(new_app); },
            "app names": sub () { DataProviderActionCatalog::getAppNamesNoInit(); },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            addPartCase(1, "depths: " + i.key, \depthTest(), (i.key, i.value));
        }
        calls = {
            "register app": sub () { DataProviderActionCatalog::registerApp(getAppInfo(new_app + "-new")); },
            "register app again": sub () { DataProviderActionCatalog::registerApp(getAppInfo(app)); },
            "register action": sub () { DataProviderActionCatalog::registerAction(getAction(app, "new")); },
            "register actions": sub () {
                DataProviderActionCatalog::registerActions((getAction(app, "new-1"), getAction(app, "new-2")));
            },
            "register pending app": sub () {
                DataProviderActionCatalog::registerPendingApp(new_app + "-new", sub () {});
            },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            addPartCase(2, "depths: " + i.key, \depthTest(), (i.key, i.value));
        }
        calls = {
            "register pending action": sub () {
                DataProviderActionCatalog::registerPendingAppAction(app, "new", sub () {});
            },
            "register lazy actions": sub () { DataProviderActionCatalog::registerLazyAppActions(app, sub () {}); },
            "report failure": sub () {
                DataProviderActionCatalog::reportInitializationFailure("app", app, NOTHING,
                    <ExceptionInfo>{"err": "TEST", "desc": "test"});
            },
            "mutation": sub () {
                DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () { return True; });
            },
            "scheme callback": sub () {
                DataProviderActionCatalog::setSchemeLookupCallback(*hash<auto> sub (string scheme) {});
            },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            addPartCase(3, "depths: " + i.key, \depthTest(), (i.key, i.value));
        }
        calls = {
            "register file API": sub () { DataProviderActionCatalog::registerAppFileApi(app, getFileApi()); },
            "file API": sub () { DataProviderActionCatalog::getAppFileApi(app); },
            "file API names": sub () { DataProviderActionCatalog::getAppFileApiNames(); },
            "deregister file API": sub () { DataProviderActionCatalog::deregisterAppFileApi(app); },
            "deregister app": sub () { DataProviderActionCatalog::deregisterDynamicApp(app); },
            # the lock is released during the wait and taken again after it
            "wait for a publication": sub () {
                CatalogLockReleaseBase::registerDuringPublication(app, new EndPublication(app));
            },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            addPartCase(4, "depths: " + i.key, \depthTest(), (i.key, i.value));
        }
        addPartCase(2, "wait for a publication", \waitTest());
        addPartCase(3, "application with many actions", \manyActionsTest());
        addPartCase(2, "cancelled thread", \cancelTest());
        addPartCase(2, "exception while the lock is held", \exceptionTest());
        addPartCase(2, "nested call", \nestedTest());
        addPartCase(2, "order of release", \orderTest());

        set_return_value(main());
    }

    #! Adds a case of the part that this test runs
    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {
        if (case_part == part) {
            addTestCase(name, call, args);
        }
    }

    #! Reserves an application as a publication in another thread does
    static startPublication(string app, Counter done) {
        StaticMember m = Class::forName(Catalog).getStaticMember("publishing");
        m.setValue({app: {"fork_gen": get_fork_generation(), "done": done}});
    }

    static endPublication(string app) {
        StaticMember m = Class::forName(Catalog).getStaticMember("publishing");
        m.setValue({});
    }

    #! Registers an action during a publication of its application, which waits; an action for later would not wait
    static registerDuringPublication(string app, Counter done) {
        CatalogLockReleaseBase::startPublication(app, done);
        on_exit CatalogLockReleaseBase::endPublication(app);
        DataProviderActionCatalog::registerAction(CatalogLockReleaseBase::getAction(app, "new"));
    }

    private static hash<DataProviderAppInfo> getAppInfo(string name) {
        return <DataProviderAppInfo>{
            "name": name,
            "display_name": name,
            "short_desc": "An application",
            "desc": "An application",
            "groups": (AppGroup::WebAutomation,),
            "logo": "<svg/>",
            "logo_file_name": "app.svg",
            "logo_mime_type": MimeTypeSvg,
            "dynamic": True,
        };
    }

    private static hash<DataProviderActionInfo> getAction(string app, string name) {
        return <DataProviderActionInfo>{
            "app": app,
            "path": "/" + name,
            "action": name,
            "display_name": "Action",
            "short_desc": "An action",
            "desc": "An action",
            "action_code": DPAT_API,
        };
    }

    private static hash<DataProviderFileApiInfo> getFileApi() {
        return <DataProviderFileApiInfo>{
            "read_action": "act",
            "read_path_option": "path",
            "read_mode": DPFR_DATA,
        };
    }

    #! Calls the catalog at many depths
    private depthTest(string name, code<nothing()> call) {
        # what the call needs is loaded
        makeApps();
        call();
        leaf = call;

        hash<auto> h = {"depth": 0, "failed": 0, "passed": 0, "kept": "", "other": ()};
        for (int page = 0; page < Pages && !h.kept; ++page) {
            Queue result();
            int size = set_default_thread_stack_size(ThreadSize + page * PageSize);
            {
                on_exit set_default_thread_stack_size(size);
                background runDepths(result);
            }
            hash<auto> rv = result.get();
            if (rv.ex || rv.kept) {
                # the next case does not touch the applications of this one: a call that did not end its publication
                # leaves them unusable
                app = "";
            }
            if (rv.ex) {
                throw rv.ex.err, rv.ex.desc;
            }
            h.depth = rv.depth;
            h.failed += rv.failed;
            h.passed += rv.passed;
            h.kept = rv.kept;
            h.other += rv.other;
        }
        assertEq("", h.kept, name + ": every call released what it held");
        # calls ended with an exception, and others returned
        assertGt(0, h.depth, name + ": depth");
        assertGt(0, h.failed, name + ": calls that ended with an exception");
        assertGt(0, h.passed, name + ": calls that returned");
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
            # from the greatest depth up to the first one at which every call returns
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
                    # another thread gets an answer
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
            # the error of a lock that this thread did not release in an earlier call, or of a publication that it did
            # not end
            if (ex.err == "LOCK-ERROR" || ex.err == "SANDBOX-REGISTRATION-BUSY") {
                rv.kept = ex.err + ": " + ex.desc;
            } else {
                rv.ex = ex;
            }
        }
        result.push(rv);
    }

    #! Removes the applications of the last try and registers those of the next one
    private makeApps() {
        if (app) {
            map DataProviderActionCatalog::deregisterDynamicApp($1), (app, new_app, new_app + "-new");
        }
        app = sprintf("CatalogLock%d", ++seq);
        string name = new_app = app + "-pending";
        DataProviderActionCatalog::registerApp(CatalogLockReleaseBase::getAppInfo(app));
        DataProviderActionCatalog::registerAction(CatalogLockReleaseBase::getAction(app, "act"));
        DataProviderActionCatalog::registerPendingApp(name, sub () {
            DataProviderActionCatalog::registerApp(CatalogLockReleaseBase::getAppInfo(name));
        });
    }

    #! One try: new applications, then the call below \a depth levels of data and \a pad small frames
    private *hash<ExceptionInfo> tryDepth(int depth, int pad) {
        reached = False;
        makeApps();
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

    #! Returns a description if the catalog does not answer another thread
    private *string checkOtherThread() {
        Queue answer();
        background sub () {
            try {
                DataProviderActionCatalog::getCatalogRevision();
                answer.push("ok");
            } catch (hash<ExceptionInfo> ex) {
                answer.push(ex.err + ": " + ex.desc);
            }
        }();
        string str;
        try {
            str = answer.get(AnswerLimit);
        } catch (hash<ExceptionInfo> ex) {
            return "no answer for another thread: " + ex.err;
        }
        return str == "ok" ? NOTHING : str;
    }

    #! The call of the cases with a publication waits for it once, and an action for later does not wait
    private waitTest() {
        makeApps();
        int waits = EndPublication::waits;
        CatalogLockReleaseBase::registerDuringPublication(app, new EndPublication(app));
        assertEq(waits + 1, EndPublication::waits);
        {
            CatalogLockReleaseBase::startPublication(app, new EndPublication(app));
            on_exit CatalogLockReleaseBase::endPublication(app);
            DataProviderActionCatalog::registerPendingAppAction(app, "later", sub () {});
        }
        assertEq(waits + 1, EndPublication::waits);
        assertNothing(checkOtherThread(), "released");
    }

    #! The first use of an application whose actions each ask for the application when they are registered
    private manyActionsTest() {
        for (int page = 0; page < Pages; ++page) {
            string name = sprintf("CatalogLockMany%d", page);
            DataProviderActionCatalog::registerPendingApp(name, sub () {
                DataProviderActionCatalog::registerApp(CatalogLockReleaseBase::getAppInfo(name));
            });
            for (int i = 0; i < Actions; ++i) {
                string action = sprintf("act-%d", i);
                DataProviderActionCatalog::registerPendingAppAction(name, action, sub () {
                    DataProviderActionCatalog::getAppEx(name);
                    DataProviderActionCatalog::registerAction(CatalogLockReleaseBase::getAction(name, action));
                });
            }
            Queue result();
            Counter checked(1);
            int size = set_default_thread_stack_size(StartSize + page * PageSize);
            {
                on_exit set_default_thread_stack_size(size);
                background sub () {
                    string err = "";
                    try {
                        DataProviderActionCatalog::getApp(name);
                    } catch (hash<ExceptionInfo> ex) {
                        err = ex.err;
                    }
                    result.push(err);
                    # stays alive until the other thread has its answer, as the end of a thread releases its locks
                    checked.waitForZero();
                }();
            }
            on_exit checked.dec();
            string err = result.get();
            assertNothing(checkOtherThread(), name + ": released");
            assertEq("", err, name + ": first use");
            list<hash<DataProviderInitializationFailureInfo>> failures =
                DataProviderActionCatalog::getInitializationFailures((name,));
            # near the end of the stack, the catalog cannot make its copy of the error and has a text in its place
            assertEq((), (map $1.error, failures, !inlist($1.error, ("STACK-LIMIT-EXCEEDED",
                "DATA-PROVIDER-FAILURE-COPY-ERROR", "<value that cannot be copied>"))), name + ": other failures");
            if (m_options.verbose > 2) {
                printf("%s: %d of %d actions failed\n", name, failures.size(), Actions);
            }
        }
    }

    #! Cancels the current thread from another one; returns when the request is there
    /** A thread cannot cancel itself.  The wait does not see the request, so the caller goes on until its next
        cancellation point.
    */
    static cancelThisThread() {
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
        makeApps();
        hash<string, code<nothing()>> calls = {
            "before the call": sub () {
                CatalogLockReleaseBase::cancelThisThread();
                DataProviderActionCatalog::getApp(app);
            },
            "with the lock held": sub () {
                DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
                    CatalogLockReleaseBase::cancelThisThread();
                    DataProviderActionCatalog::getAppFileApi(app);
                    return False;
                });
            },
            "in a wait": sub () {
                CatalogLockReleaseBase::registerDuringPublication(app, new CancelledWait());
            },
        };
        foreach hash<auto> i in (calls.pairIterator()) {
            code<nothing()> call = i.value;
            Queue result();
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
            on_exit checked.dec();
            assertEq("THREAD-CANCELLED", result.get(), i.key);
            assertNothing(checkOtherThread(), i.key + ": released");
        }
    }

    #! An exception that is raised while the lock is held releases it
    private exceptionTest() {
        makeApps();
        assertThrows("TEST-ERROR", sub () {
            DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
                throw "TEST-ERROR", "mutation";
            });
        });
        assertNothing(checkOtherThread(), "mutation");
        assertThrows("APP-ERROR", "already pending", sub () {
            DataProviderActionCatalog::registerPendingApp(new_app, sub () {});
        });
        assertNothing(checkOtherThread(), "pending app");
        assertThrows("APP-ERROR", "already registered", sub () {
            DataProviderActionCatalog::registerPendingAppAction(app, "act", sub () {});
        });
        assertNothing(checkOtherThread(), "registered action");
    }

    #! A call by the thread that holds the lock leaves it held, and the outer call releases it
    private nestedTest() {
        makeApps();
        Queue started();
        Queue answer();
        bool early;
        bool rv = DataProviderActionCatalog::commitDiscoveryCatalogMutation(bool sub () {
            DataProviderActionCatalog::getAppFileApi(app);
            DataProviderActionCatalog::getAppNamesNoInit();
            background sub () {
                started.push(True);
                DataProviderActionCatalog::getCatalogRevision();
                answer.push(True);
            }();
            started.get();
            # the other thread cannot have an answer, as the nested calls did not release the lock; if one did, the
            # outer call would also raise LOCK-ERROR when it releases the lock
            early = !answer.empty();
            return True;
        });
        assertTrue(rv, "outer call");
        assertFalse(early, "the nested calls keep the lock of the outer call");
        assertTrue(answer.get(AnswerLimit), "the outer call released the lock");
        assertNothing(checkOtherThread(), "after the nested calls");
    }

    #! What a call removes from the catalog is released after the lock
    private orderTest() {
        Queue result();
        makeApps();
        {
            # the catalog holds the only reference to the object
            CatalogUser user(result);
            DataProviderActionCatalog::registerPendingAppAction(app, "user", sub () { user.call(); });
        }
        assertEq(0, result.size(), "held by the catalog");
        DataProviderActionCatalog::deregisterDynamicApp(app);
        assertEq("ok", result.get(AnswerLimit), "pending action of a removed application");
    }
}
