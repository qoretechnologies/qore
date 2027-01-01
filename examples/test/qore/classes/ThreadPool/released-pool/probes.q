# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# the program of released-pool.qtest: the end of a pool whose object ends with and without its destructor

%modern

# the object whose constructor failed
class Kept {
    public {
        static *object obj;
        static bool fail = False;
    }
}

class TestPool inherits ThreadPool {
    constructor() : ThreadPool(1) {
        if (Kept::fail) {
            Kept::obj = self;
            throw "TEST-ERROR", "not made";
        }
    }
}

# returns the next result, or ends the program if there is none: a thread waits without an end then
string sub next(Queue q, string what) {
    try {
        return q.get(60s);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", what, ex.err);
        exit(1);
    }
}

# returns a pool whose constructor ended or failed
ThreadPool sub make(bool fail) {
    if (!fail) {
        return new TestPool();
    }
    Kept::fail = True;
    on_exit {
        Kept::fail = False;
        Kept::obj = NOTHING;
    }
    try {
        new TestPool();
    } catch (hash<ExceptionInfo> ex) {
        if (ex.err != "TEST-ERROR") {
            rethrow;
        }
    }
    return cast<ThreadPool>(Kept::obj);
}

# releases the last reference to the object of the pool; returns the exception raised, if any
string sub release(reference<*ThreadPool> tp, bool refuse) {
    if (refuse) {
        # debug-builtin-guard: released-pool.qtest skips without library debugging
        call_function("dbg_refuse_destructor", "ThreadPool");
    }
    try {
        remove tp;
    } catch (hash<ExceptionInfo> ex) {
        return ex.err;
    }
    return "no exception";
}

# a thread that is not a worker of the pool releases it
string sub other_thread(bool fail, bool refuse) {
    Queue done();
    background sub () {
        *ThreadPool tp = make(fail);
        Queue ran();
        tp.submit(sub () { ran.push("ran"); });
        next(ran, "a task");
        done.push(release(\tp, refuse));
    }();
    return next(done, "another thread");
}

# a task of the pool releases it; a task that waits is canceled
string sub own_task(bool fail, bool refuse) {
    Queue go();
    Queue done();
    code start = sub () {
        *ThreadPool tp = make(fail);
        tp.submit(sub () {
            go.get();
            done.push(release(\tp, refuse));
        });
        tp.submit(sub () { done.push("queued task ran"); }, sub () { done.push("canceled"); });
    };
    start();
    go.push(1);
    string rv = next(done, "own task");
    return rv + " / " + next(done, "the queued task");
}

# a child process, which has no threads of the pool, releases it
string sub child(bool fail, bool refuse) {
    *ThreadPool tp = make(fail);
    Queue ran();
    tp.submit(sub () { ran.push("ran"); });
    next(ran, "a task before fork()");
    hash<PipeInfo> p = File::getPipe();
    flush();
    int pid = fork();
    if (!pid) {
        p.write.write(release(\tp, refuse));
        p.write.close();
        exit(0);
    }
    # the end of the input comes when the child has closed its end
    p.write.close();
    string rv = "";
    while (True) {
        if (!p.read.isDataAvailable(60s)) {
            kill(pid, SIGKILL);
            printf("a child process: it does not end\n");
            exit(1);
        }
        *string str = p.read.read(1);
        if (!exists str) {
            break;
        }
        rv += str;
    }
    # the pool of the parent is not concerned
    tp.submit(sub () { ran.push("goes on"); });
    return rv + " / " + next(ran, "a task after fork()");
}

foreach list<auto> c in (("deleted", False, False), ("destructor refused", False, True),
    ("constructor failed", True, False)) {
    string name = c[0];
    bool fail = c[1];
    bool refuse = c[2];
    printf("%s, another thread: %s\n", name, other_thread(fail, refuse));
    printf("%s, a task of the pool: %s\n", name, own_task(fail, refuse));
%ifdef HAVE_FORK
    printf("%s, a child process: %s\n", name, child(fail, refuse));
%endif
}
