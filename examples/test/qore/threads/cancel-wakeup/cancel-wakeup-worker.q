#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# cancels threads blocked in each kind of wait and reports which path ended each wait
# usage: cancel-wakeup-worker.q <tmpdir> <file with a TLS certificate and private key> [scope]
# with "scope", each blocking call runs in a CancellationScope, and the request is the scope's (issue #7941)
# output: one line per case: "<case>|<exception>|<wakes>|<checks>|<detail>", where <wakes> is the number of times the
# request woke the wait in each trial ("1/1/1"; "-" in builds without the debug counters), and <checks> the most
# cancellation checks that the waiting thread made during the call in any trial after the first (-1 without the debug
# counters): the first call of a case's code also compiles it, and the compilation checks for a request at fixed
# intervals of its work, so the checks of the first trial measure the size of the code, not the wait

%modern
%no-child-restrictions

# the number of times each case is run; the longest latency is reported
const Trials = 3;

# the debug counters and the wait for a registered wait exist in debug builds only
const Counted = Option::HAVE_LIBRARY_DEBUGGING;

string tmpdir = ARGV[0];
string tls_pem = ReadOnlyFile::readTextFile(ARGV[1]);
# True if each blocking call runs in a cancellation scope, whose request is made instead of cancel_thread()
bool ScopeMode = ARGV[2] == "scope";
# the scope of the blocking call of the current case in scope mode
*CancellationScope case_scope;
int fifo_seq = 0;

# creates a FIFO that a child process writes to once it is running: opening it for reading blocks until there is a
# writer, so reading it tells the test that the child has started
string sub make_fifo() {
    string path = sprintf("%s/fifo-%d", tmpdir, ++fifo_seq);
    if (mkfifo(path)) {
        throw "FIFO-ERROR", sprintf("mkfifo(%y): %s", path, strerror());
    }
    return path;
}

# waits until the child process started by a case has written to its FIFO, or until the case's call has ended
/** Opening the FIFO for reading blocks until the child opens it for writing.  A call that ends before its child
    opens the FIFO, because it failed or the child was not started, leaves the child that would open it missing, so
    the FIFO is opened in a thread of its own that pushes to \a events, where the end of the call is pushed too.

    The reader closes the FIFO before it reports that it was opened: a case uses the same FIFO in every trial, and a
    reader still holding it open when the next trial starts would let that trial's child open the FIFO, write to it
    and close it before that trial's reader opens it, which then waits for a writer that never comes, and the trial
    ends only when its child's command does (issue #6439).

    @return the end of the call if it ended first; the FIFO's reader is then released by a writer of its own
*/
*hash<auto> sub wait_fifo(string path, Queue events) {
    background sub () {
        ReadOnlyFile f(path);
        f.readBinary(1);
        f.close();
        events.push({"opened": True});
    }();
    hash<auto> ev = events.get();
    if (ev.opened) {
        return;
    }
    File w();
    w.open2(path, O_WRONLY);
    w.write("x");
    w.close();
    # the reader's event, after the end of the call
    events.get();
    return ev;
}

# runs a blocking call in a new thread, waits until the call is about to block (or has blocked), requests
# cancellation, and returns the exception that ended the call and the time from the request to the end of the call
/** A call that ended before the request could be made is reported with an error code that starts with "EARLY:",
    followed by the exception (or "NONE") that ended it, and the exception's description as its detail.
*/
hash<auto> sub cancel_one(code blocking, code wait_blocked, *code cancel, bool await_wait) {
    Queue started();
    # the end of the call ({"done": ...}); a case that waits for a child process of the call also gets its start here
    Queue events();
    int tid = background sub () {
        hash<auto> rv;
        # the counters of the waiting thread before and after the call
        int wakes = Counted ? call_function("dbg_get_cancel_wake_count") : 0;
        int checks = Counted ? call_function("dbg_get_cancel_check_count") : 0;
        try {
            *CancellationScope scope;
            if (ScopeMode) {
                scope = new CancellationScope(NOTHING, "cancel-wakeup scope");
                case_scope = scope;
            }
            started.push(True);
            rv.detail = blocking();
            rv.err = "NONE";
        } catch (hash<ExceptionInfo> ex) {
            rv.err = ex.err;
            # the argument of a cancellation names its request
            rv.detail = ex.err == "THREAD-CANCELLED" && ex.arg.typeCode() == NT_HASH ? ex.arg.source : ex.arg;
            rv.desc = ex.desc;
        }
        if (Counted) {
            rv.wakes = call_function("dbg_get_cancel_wake_count") - wakes;
            rv.checks = call_function("dbg_get_cancel_check_count") - checks;
        }
        events.push({"done": rv});
    }();
    started.get();
    *hash<auto> early = wait_blocked(events);
    if (early) {
        return early.done + {
            "err": "EARLY:" + early.done.err,
            "detail": early.done.desc ?? early.done.detail,
        };
    }
    # the request is made while the thread is blocked in the wait under test, which cannot end any other way: the
    # debug hook delivers it before the thread can leave the wait
    if (!cancel && await_wait && Counted && !ScopeMode) {
        if (!call_function("dbg_cancel_in_cancellable_wait", tid, "cancel-wakeup test", 3600000)) {
            return {"err": "NOT-BLOCKED", "detail": "the thread did not block in a cancellable wait"};
        }
    } else {
        if (await_wait && Counted && !call_function("dbg_wait_for_cancellable_wait", tid, 3600000)) {
            return {"err": "NOT-BLOCKED", "detail": "the thread did not block in a cancellable wait"};
        }
        if (cancel) {
            cancel(tid);
        } else {
            cancel_tid(tid);
        }
    }
    return events.get().done;
}

sub cancel_tid(int tid) {
    if (ScopeMode) {
        case_scope.cancel("cancel-wakeup test");
    } else {
        cancel_thread(tid, "cancel-wakeup test");
    }
}

sub nothing_to_wait_for(Queue events) {
}

# runs a case Trials times and prints its line
sub run_case(string name, code blocking, code wait_blocked = \nothing_to_wait_for(), *code cancel,
        bool await_wait = True) {
    *string err;
    list<string> wakes = ();
    int max_checks = -1;
    string detail = "";
    for (int i = 0; i < Trials; ++i) {
        hash<auto> rv = cancel_one(blocking, wait_blocked, cancel, await_wait);
        if (exists err && rv.err != err) {
            err = sprintf("%s/%s", err, rv.err);
        } else {
            err = rv.err;
        }
        wakes += exists rv.wakes ? rv.wakes.toString() : "-";
        # the first trial compiles the case's code (see the header): its checks are not the wait's
        if (i && exists rv.checks && rv.checks > max_checks) {
            max_checks = rv.checks;
        }
        if (exists rv.detail) {
            detail = sprintf("%y", rv.detail);
        }
    }
    printf("%s|%s|%s|%d|%s\n", name, err, wakes.join("/"), max_checks, detail);
    flush();
}

# a connected socket pair; nothing is ever sent from the server side
hash<auto> sub socket_pair(bool tls) {
    Socket listener();
    listener.bind("127.0.0.1:0", True);
    listener.listen();
    on_exit listener.close();
    if (tls) {
        listener.setCertificate(tls_pem);
        listener.setPrivateKey(tls_pem);
    }
    int port = listener.getSocketInfo().port;
    Queue accepted();
    background sub () {
        try {
            accepted.push(tls ? listener.acceptSSL(15s) : listener.accept(15s));
        } catch (hash<ExceptionInfo> ex) {
            accepted.push(ex);
        }
    }();
    Socket client();
    string target = sprintf("127.0.0.1:%d", port);
    if (tls) {
        client.setSslVerifyMode(SSL_VERIFY_NONE);
        client.connectSSL(target, 15s);
    } else {
        client.connect(target, 15s);
    }
    auto a = accepted.get(15s);
    if (!(a instanceof Socket)) {
        throw a.err, a.desc;
    }
    return {"client": client, "server": a};
}

# a pipe read: nothing is ever written to the pipe
run_case("pipe read", auto sub () {
    hash<PipeInfo> p = File::getPipe();
    return p.read.readBinary(1);
});

# a backquote read: the child writes nothing to its output before it is killed
{
    string fifo = make_fifo();
    run_case("backquote read", auto sub () {
        return backquote(sprintf("printf x > '%s'; exec sleep 60", fifo));
    }, *hash<auto> sub (Queue events) { return wait_fifo(fifo, events); });
}

# a process wait: the child never exits by itself
{
    string fifo = make_fifo();
    run_case("system wait", auto sub () {
        return system(sprintf("printf x > '%s'; exec sleep 60", fifo));
    }, *hash<auto> sub (Queue events) { return wait_fifo(fifo, events); });
}

# a StreamPipe read: nothing is ever written to the pipe
run_case("stream pipe read", auto sub () {
    StreamPipe sp();
    return sp.getInputStream().read(1);
});

# a socket read and a TLS socket read: the peer never sends anything; the connections are made before the case runs
{
    list<hash<auto>> pairs = map socket_pair(False), xrange(Trials);
    int idx = 0;
    run_case("socket read", auto sub () {
        return pairs[idx++].client.recv(1);
    });
    list<hash<auto>> tls_pairs = map socket_pair(True), xrange(Trials);
    idx = 0;
    run_case("tls socket read", auto sub () {
        return tls_pairs[idx++].client.recv(1);
    });
    map ($1.client.close(), $1.server.close()), pairs + tls_pairs;
}

# sleep() and usleep()
run_case("sleep", auto sub () {
    return sleep(60);
});
run_case("usleep", auto sub () {
    return usleep(60s);
});

# lock waits: the lock is held by this thread for the whole case
{
    Mutex m();
    m.lock();
    run_case("mutex lock", auto sub () { m.lock(); });
    run_case("mutex lock timeout", auto sub () { return m.lock(60s); });
    run_case("auto lock", auto sub () { AutoLock al(m); });
    m.unlock();

    RWLock rw();
    rw.writeLock();
    run_case("read lock", auto sub () { rw.readLock(); });
    run_case("read lock timeout", auto sub () { return rw.readLock(60s); });
    rw.writeUnlock();
    rw.readLock();
    run_case("write lock", auto sub () { rw.writeLock(); });
    run_case("write lock timeout", auto sub () { return rw.writeLock(60s); });
    rw.readUnlock();

    Gate g();
    g.enter();
    run_case("gate enter", auto sub () { g.enter(); });
    run_case("gate enter timeout", auto sub () { return g.enter(60s); });
    g.exit();
}

# a condition wait: the lock is held again when the cancellation is raised
{
    Mutex m();
    Condition c();
    run_case("condition wait", auto sub () {
        m.lock();
        on_exit m.unlock();
        try {
            c.wait(m);
        } catch (hash<ExceptionInfo> ex) {
            # the wait ends with the lock held
            if (!m.lockOwner()) {
                throw "LOCK-NOT-HELD", "the lock is not held after the cancelled wait";
            }
            rethrow;
        }
    });
}

# a counter, queue and semaphore wait
{
    Counter cnt(1);
    run_case("counter wait", auto sub () { cnt.waitForZero(); });
    Queue q();
    run_case("queue get", auto sub () { return q.get(); });
    Semaphore sem(0);
    run_case("auto semaphore", auto sub () { AutoSemaphore as(sem); });
}

# a channel select wait, with and without a timeout
{
    Channel ch();
    run_case("channel select", auto sub () {
        return channel_select(({"channel": ch, "op": "recv"},));
    });
    run_case("channel select timeout", auto sub () {
        return channel_select(({"channel": ch, "op": "recv"},), 60s);
    });
}

# a Datasource transaction lock wait: this thread holds the lock for the whole case
{
    *Datasource ds;
    try {
        ds = new Datasource("dbitest:u/p@db");
        ds.setAutoCommit(False);
        ds.open();
        ds.beginTransaction();
    } catch (hash<ExceptionInfo> ex) {
        printf("datasource lock|SKIP|-|-1|%s\n", ex.err);
        remove ds;
    }
    if (ds) {
        run_case("datasource lock", auto sub () { return ds.exec("select 1"); });
        ds.rollback();
    }
}

# a program interrupt during a backquote read in a sandboxed Program
{
    string fifo = make_fifo();
    SandboxManager sm();
    # backquote() runs the command with the shell, which the sandbox must allow to be executed
    sm.addFilesystemAllowedPath("/bin/sh", QSEC_EXECUTE);
    Program p(PO_NEW_STYLE);
    p.setSandboxManager(sm);
    p.parse("string sub run(string cmd) { return backquote(cmd); }", "cancel-wakeup-interrupt");
    run_case("interrupted backquote read", auto sub () {
        # the previous trial's interrupt has ended its call; this trial starts without it
        sm.clearInterrupt();
        return p.callFunction("run", sprintf("printf x > '%s'; exec sleep 60", fifo));
    }, *hash<auto> sub (Queue events) { return wait_fifo(fifo, events); }, sub (int tid) {
        sm.requestInterrupt();
    });
}

# a cancellation requested during a deferral is delivered only after the deferred wait has completed normally
{
    string fifo = make_fifo();
    # one FIFO per trial; the child finishes only once the cancellation has been requested (see the cancel code
    # below)
    list<string> releases = map make_fifo(), xrange(Trials);
    int idx = 0;
    string release;
    run_case("deferred backquote read", auto sub () {
        release = releases[idx++];
        string out = defer_thread_cancel(string sub () {
            return backquote(sprintf("printf x > '%s'; read l < '%s'; printf done", fifo, release));
        });
        # the next cancellation point raises the request; the output of the deferred call is reported with it
        try {
            usleep(1);
        } catch (hash<ExceptionInfo> ex) {
            throw ex.err, ex.desc, out;
        }
        return out;
    }, *hash<auto> sub (Queue events) { return wait_fifo(fifo, events); }, sub (int tid) {
        cancel_tid(tid);
        # the request is pending: let the child of the deferred call finish
        File w();
        w.open2(release, O_WRONLY);
        w.write("go\n");
        w.close();
    }, False);
}

# after a cancelled wait and clear_thread_cancel(), the next wait is not woken by the earlier request
{
    Queue ready();
    run_case("wait after cleared cancel", auto sub () {
        hash<PipeInfo> p = File::getPipe();
        try {
            # the request is made once the thread is in this block, so that this read is what it cancels
            ready.push(True);
            p.read.readBinary(1);
        } catch (hash<ExceptionInfo> ex) {
            # the request is withdrawn by its requester
            if (ScopeMode) {
                case_scope.release();
            } else {
                clear_thread_cancel();
            }
        }
        # a read with a timeout ends on its timeout, not on the earlier request: no request wakes it
        int wakes = Counted ? call_function("dbg_get_cancel_wake_count") : 0;
        try {
            p.read.readBinary(1, 200);
        } catch (hash<ExceptionInfo> ex) {
            int woken = Counted ? call_function("dbg_get_cancel_wake_count") - wakes : 0;
            throw "AFTER-CLEAR", ex.err, ex.err != "THREAD-CANCELLED" && !woken;
        }
    }, sub (Queue events) { ready.get(); }, NOTHING, False);
}
