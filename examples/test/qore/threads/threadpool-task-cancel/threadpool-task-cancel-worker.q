#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# makes cancellation requests to a ThreadPool worker and to the async I/O dispatcher's callback worker during a task
# and between two tasks, and reports what each task saw at its cancellation points
# usage: threadpool-task-cancel-worker.q <exec mode>
# output: one line per case: "<case>|<result>,<result>,...", loc a task's result is
# "<task>:<thread_cancelled()>:<exception raised at its next cancellation point, with the reason, or 'none'>"
#
# A request "between tasks" is made while the worker clears the thread-local data of its previous task: the
# destructor of a thread_local object of that task waits there (with cancellation deferred, as the destructor of a
# trusted class) until the request has been made and the next task submitted.  Every interleaving is forced with
# Queues; no case depends on timing.

%modern
%no-child-restrictions

const ExecModes = {"ast": EM_AST, "ir": EM_IR, "jit": EM_JIT, "tiered": EM_TIERED};

#! the safety limit for a wait of the main thread; the cases never reach it
const Timeout = 60s;

#! the code of the sandboxed Program
const SandboxedSource = "
%modern

bool sub do_cancel(int tid, string reason) {
    return cancel_thread(tid, reason);
}

# reaches the cancellation points of this Program's code
hash<auto> sub probe() {
    bool tc = thread_cancelled();
    try {
        for (int i = 0; i < 2; ++i) {
        }
        return {\"tc\": tc};
    } catch (hash<ExceptionInfo> ex) {
        return {\"tc\": tc, \"err\": ex.err, \"desc\": ex.desc};
    }
}

# blocks a task in this Program's code
sub park(Queue ev, Queue block) {
    ev.push(gettid());
    block.get();
}
";

#! waits in its destructor, which runs when the worker clears the thread-local data of the task that created it
class BetweenTasks {
    private {
        Queue ev;
        Queue go;
    }

    constructor(Queue ev, Queue go) {
        self.ev = ev;
        self.go = go;
    }

    destructor() {
        ev.push("between");
        go.get();
    }
}

thread_local *BetweenTasks between;

class CaseRunner {
    public {
        Program pgm;
        Queue ev();
        Queue go();
        Queue dispatcher_block();
        #! the step of the next timer callback
        int timer_step;
    }

    constructor(ExecMode mode) {
        SandboxManager sm();
        pgm = new Program(PO_NEW_STYLE | PO_STRICT_ARGS | PO_REQUIRE_TYPES);
        pgm.setExecMode(mode);
        pgm.setSandboxManager(sm);
        pgm.parse(SandboxedSource, "sandboxed");
    }

    #! reaches the cancellation points of this Program's code
    static hash<auto> probe() {
        bool tc = thread_cancelled();
        try {
            for (int i = 0; i < 2; ++i) {
            }
            return {"tc": tc};
        } catch (hash<ExceptionInfo> ex) {
            return {"tc": tc, "err": ex.err, "desc": ex.desc};
        }
    }

    static string format(string label, hash<auto> r) {
        string result;
        if (!r.err) {
            result = "none";
        } else if (r.err != "THREAD-CANCELLED") {
            result = r.err;
        } else {
            result = (r.desc =~ x/ cancelled: (.*)$/)[0] ?? "-";
        }
        return sprintf("%s:%s:%s", label, r.tc ? "T" : "F", result);
    }

    #! a task that runs the probe in this Program ("host") or in the sandboxed Program ("sandboxed")
    private code probeTask(string loc) {
        return sub () {
            ev.push(loc == "host" ? CaseRunner::probe() : pgm.callFunction("probe"));
        };
    }

    #! makes a request from this (unrestricted) Program or from the sandboxed Program
    /** The sandboxed Program's request is delivered only if the thread runs its code (\a in_scope): a worker of a pool
        does not exist for it otherwise (qore#6750)
    */
    private request(int tid, string who, string reason, bool in_scope = False) {
        bool delivered = who == "host" ? cancel_thread(tid, reason) : pgm.callFunction("do_cancel", tid, reason);
        bool expected = who == "host" || in_scope;
        if (delivered != expected) {
            throw "TEST-ERROR", sprintf("the request of %y was %sdelivered", who, delivered ? "" : "not ");
        }
    }

    #! a request between two tasks; the second task runs in \a loc; \a stop: the pool is stopped instead
    string between(string who, string loc, bool stop = False) {
        ThreadPool pool(1, 1, 1);
        on_exit pool.stopWait();
        pool.submit(sub () {
            between = new BetweenTasks(ev, go);
            ev.push(gettid());
        });
        int tid = ev.get(Timeout);
        list<string> results;
        auto e = ev.get(Timeout);
        if (e != "between") {
            return sprintf("unexpected:%y", e);
        }
        request(tid, who, "between");
        if (stop) {
            go.push(True);
            pool.stopWait();
            return "stopped";
        }
        pool.submit(probeTask(loc));
        go.push(True);
        e = ev.get(Timeout);
        if (e.typeCode() != NT_HASH) {
            return sprintf("unexpected:%y", e);
        }
        results += format("next", e);
        return results.join(",");
    }

    #! a request during a task that waits in \a loc, then a task that runs in \a loc
    string during(string who, string loc) {
        ThreadPool pool(1, 1, 1);
        on_exit pool.stopWait();
        Queue block();
        pool.submit(sub () {
            hash<auto> r;
            try {
                if (loc == "host") {
                    ev.push(gettid());
                    block.get();
                } else {
                    pgm.callFunction("park", ev, block);
                }
                r.tc = thread_cancelled();
            } catch (hash<ExceptionInfo> ex) {
                r = {"tc": True, "err": ex.err, "desc": ex.desc};
            }
            ev.push(r);
        });
        int tid = ev.get(Timeout);
        request(tid, who, "during", loc != "host");
        list<string> results;
        auto e = ev.get(Timeout);
        if (e.typeCode() != NT_HASH) {
            return sprintf("unexpected:%y", e);
        }
        results += format("task", e);
        pool.submit(probeTask(loc));
        e = ev.get(Timeout);
        if (e.typeCode() != NT_HASH) {
            return sprintf("unexpected:%y", e);
        }
        results += format("next", e);
        return results.join(",");
    }

    #! the timer callback of the async I/O dispatcher: runs the step that the timer's data names
    /** The timers have no data, which leaves nothing to release: a timer with code (or with data with a value to
        release) would make the dispatcher run the release of that value as an item before the callback, and that
        item, not the callback, would follow the previous callback.  The step is set before the timer is added.
    */
    private timerCallback(hash<auto> info) {
        switch (timer_step) {
            # the first callback: its thread_local object is released after it
            case 1:
                between = new BetweenTasks(ev, go);
                ev.push(gettid());
                break;
            case 2:
                ev.push(CaseRunner::probe());
                break;
            case 3:
                ev.push(pgm.callFunction("probe"));
                break;
            # a callback that waits until it is cancelled
            case 4:
                hash<auto> r;
                try {
                    ev.push(gettid());
                    dispatcher_block.get();
                    r.tc = thread_cancelled();
                } catch (hash<ExceptionInfo> ex) {
                    r = {"tc": True, "err": ex.err, "desc": ex.desc};
                }
                ev.push(r);
                break;
        }
    }

    #! sets the timer callback of the async I/O dispatcher
    setTimerCallback() {
        AsyncIoController::setTimerCallback(\timerCallback());
    }

    #! adds a timer that runs the given step
    private addTimer(int step) {
        timer_step = step;
        AsyncIoController::addTimerDelay(0, NOTHING);
    }

    #! a request between two callbacks of the async I/O dispatcher (its only worker); the second runs in \a loc
    string dispatcherBetween(string who, string loc) {
        addTimer(1);
        int tid = ev.get(Timeout);
        auto e = ev.get(Timeout);
        if (e != "between") {
            return sprintf("unexpected:%y", e);
        }
        request(tid, who, "between");
        addTimer(loc == "host" ? 2 : 3);
        go.push(True);
        e = ev.get(Timeout);
        if (e.typeCode() != NT_HASH) {
            return sprintf("unexpected:%y", e);
        }
        return format("next", e);
    }

    #! a request during a callback of the async I/O dispatcher, then another callback
    string dispatcherDuring() {
        addTimer(4);
        int tid = ev.get(Timeout);
        request(tid, "host", "during");
        list<string> results;
        auto e = ev.get(Timeout);
        if (e.typeCode() != NT_HASH) {
            return sprintf("unexpected:%y", e);
        }
        results += format("task", e);
        addTimer(2);
        e = ev.get(Timeout);
        if (e.typeCode() != NT_HASH) {
            return sprintf("unexpected:%y", e);
        }
        results += format("next", e);
        return results.join(",");
    }
}

ExecMode mode = ExecModes{ARGV[0] ?? "tiered"};
# one callback worker, so that consecutive callbacks run on the same thread; set before the dispatcher is created
AsyncIoController::setMaxCallbackWorkers(1);
CaseRunner runner(mode);
runner.setTimerCallback();
printf("between host|%s\n", runner.between("host", "host"));
printf("between host, sandboxed task|%s\n", runner.between("host", "sandboxed"));
printf("between sandboxed|%s\n", runner.between("sandboxed", "sandboxed"));
printf("between, then stop|%s\n", runner.between("host", "host", True));
printf("during host|%s\n", runner.during("host", "host"));
printf("during sandboxed|%s\n", runner.during("sandboxed", "sandboxed"));
printf("dispatcher between host|%s\n", runner.dispatcherBetween("host", "host"));
printf("dispatcher between sandboxed|%s\n", runner.dispatcherBetween("sandboxed", "sandboxed"));
printf("dispatcher during|%s\n", runner.dispatcherDuring());
