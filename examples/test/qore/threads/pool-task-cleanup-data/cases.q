#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The cases of pool-task-cleanup-data.qtest: each runs a task and then another one in the same worker thread, which
# reports what it finds.  In the case "abort", they are the abort() and the onComplete() of an operation, which one
# worker calls one after the other; in the cases "exit-handler-*", a step and the onComplete() of an operation.  The
# arguments are the case and the kind of the worker ("pool" or "async").  Lines on stdout: "+pass" for each run of a
# cleanup routine that stores a value without end, "+..." for other events.

%modern
%enable-all-warnings

thread_local auto tl;

#! set by the cleanup routine of the case "mark-below"; only the worker thread uses it while the tasks run
our bool cleaned = False;

#! saves thread-local data when it is destroyed
class Saver {
    destructor() {
        save_thread_data("left", "data of a destructor");
    }
}

#! gives the variable a value when it is destroyed
class Assigner {
    destructor() {
        tl = "value of a destructor";
    }
}

#! sets the cleanup routine that saves data without end when it is destroyed
class Renewer {
    destructor() {
        try {
            set_thread_resource(\renew(), 1);
        } catch (hash<ExceptionInfo> ex) {
            stdout.printf("+refused %s\n", ex.err);
        }
    }
}

#! raises an exception, whose value saves data when it is destroyed, when it is destroyed
class Thrower {
    destructor() {
        throw "DATA-ERROR", "raised by a destructor of the data", new Saver();
    }
}

#! sets the cleanup routine that assigns the variable without end when it is destroyed
class VariableRenewer {
    destructor() {
        try {
            set_thread_resource(\renew_variable(), 1);
        } catch (hash<ExceptionInfo> ex) {
            stdout.printf("+refused %s\n", ex.err);
        }
    }
}

sub renew_variable(auto arg) {
    stdout.printf("+pass\n");
    tl = new VariableRenewer();
}

sub renew(auto arg) {
    stdout.printf("+pass\n");
    save_thread_data("left", new Renewer());
}

sub save(auto arg) {
    save_thread_data("left", arg);
}

sub save_and_throw(auto arg) {
    save_thread_data("left", arg);
    throw "CLEANUP-ERROR", "raised by the cleanup routine";
}

sub assign(auto arg) {
    tl = arg;
}

sub assign_saver(auto arg) {
    tl = new Saver();
}

sub note_cleaned(auto arg) {
    cleaned = True;
}

sub note(auto arg) {
    stdout.printf("+cleanup %s\n", arg);
}

#! an operation that waits until it is canceled; one worker then calls abort() and onComplete()
class CanceledOperation inherits AbstractPollOperation<auto> {
    private {
        EventNotifier notifier;
        code on_abort;
        code on_complete;
    }

    constructor(EventNotifier notifier, code on_abort, code on_complete) {
        self.notifier = notifier;
        self.on_abort = on_abort;
        self.on_complete = on_complete;
    }

    string getGoal() {
        return "waiting";
    }

    string getState() {
        return "waiting";
    }

    bool goalReached() {
        return False;
    }

    *hash<SocketPollInfo> continuePoll() {
        return <SocketPollInfo>{
            "events": SOCK_POLLIN,
            "socket": notifier,
        };
    }

    abort() {
        on_abort();
    }

    nothing onComplete(hash<SocketPollResultInfo> result) {
        on_complete();
    }
}

#! the code of the Program of the cases "exit-handler-*": an operation that has one step
const OperationSource = "%modern
class StepOperation inherits AbstractPollOperation<auto> {
    private {
        EventNotifier notifier;
        code on_step;
        code on_complete;
        bool done = False;
    }

    constructor(EventNotifier notifier, code on_step, code on_complete) {
        self.notifier = notifier;
        self.on_step = on_step;
        self.on_complete = on_complete;
    }

    string getGoal() {
        return \"done\";
    }

    string getState() {
        return done ? \"done\" : \"waiting\";
    }

    bool goalReached() {
        return done;
    }

    *hash<SocketPollInfo> continuePoll() {
        on_step();
        done = True;
    }

    nothing onComplete(hash<SocketPollResultInfo> result) {
        on_complete();
    }
}

object sub create(EventNotifier notifier, code on_step, code on_complete) {
    return new StepOperation(notifier, on_step, on_complete);
}
";

const Cases = {
    # the cleanup routine saves data
    "data": sub () {
        set_thread_resource(\save(), "data");
    },
    # the cleanup routine gives a variable a value
    "variable": sub () {
        set_thread_resource(\assign(), "value");
    },
    # the value that the cleanup routine gives a variable saves data when it is released
    "variable-saves": sub () {
        set_thread_resource(\assign_saver(), 1);
    },
    # the cleanup routine of a mark below the last one saves data
    "marks": sub () {
        set_thread_resource(\save(), "data");
        mark_thread_resources();
        set_thread_resource(\note(), "of the last mark");
    },
    # the only resource is below the last mark, which has none
    "mark-below": sub () {
        set_thread_resource(\note_cleaned(), 1);
        mark_thread_resources();
    },
    # the destructor of a value of the data gives a variable a value; no resource is set and no exception is raised
    "data-assigns": sub () {
        save_thread_data("assigner", new Assigner());
    },
    # the abort() of an operation leaves data and a variable, and its cleanup routine saves data
    "abort": sub () {
        save_thread_data("left", "own data");
        tl = "own value";
        set_thread_resource(\save(), "data");
    },
    # the cleanup routine raises an exception after it saved data; the other routine runs as well
    "error": sub () {
        set_thread_resource(\save_and_throw(), "data");
        set_thread_resource(\note(), "after the error");
    },
    # the exception of the release of the data has a value that saves data when it is destroyed
    "exception-value": sub () {
        save_thread_data("thrower", new Thrower());
    },
    # the data that the cleanup routine saves sets the routine again when it is released
    "renew": sub () {
        set_thread_resource(\renew(), 1);
    },
    # the value that the cleanup routine gives the variable sets the routine again when it is released
    "renew-variable": sub () {
        set_thread_resource(\renew_variable(), 1);
    },
    # the step leaves nothing; the thread exit handler of its Program stores a value when the worker leaves the Program
    "exit-handler-data": sub () {
    },
    "exit-handler-variable": sub () {
    },
    # a task that leaves nothing
    "own": sub () {
        save_thread_data("left", "own data");
        tl = "own value";
        stdout.printf("+own %y %y\n", get_thread_data("left"), tl);
        delete_thread_data("left");
        delete tl;
    },
    # a task that leaves its own values
    "left": sub () {
        save_thread_data("left", "own data");
        tl = "own value";
    },
};

string name = shift ARGV;
string kind = shift ARGV;

Queue q();
code first = sub () {
    on_exit q.push(gettid());
    Cases{name}();
};
code next_task = sub () {
    # the task can use data and variables as usual
    hash<auto> found = {"data": get_thread_data("left"), "variable": tl, "cleaned": cleaned};
    save_thread_data("left", "next");
    tl = "next";
    q.push(found + {"tid": gettid(), "usable": get_thread_data("left") == "next" && tl == "next"});
};

int tid;
hash<auto> found;
if (kind == "pool") {
    # one worker: the next task runs in the thread of the first one, after the release of its values
    ThreadPool pool(1, 1, 1, 60s);
    pool.submit(first);
    pool.submit(next_task);
    tid = q.get();
    found = q.get();
    pool.stopWait();
} else if (name == "abort") {
    EventNotifier notifier();
    string owner = sprintf("pool-task-cleanup-data-%d", getpid());
    AsyncIoController::submit(<SocketPollOperationInfo>{
        "sock": notifier,
        "spop": new CanceledOperation(notifier, first, next_task),
        "owner": owner,
        "to": -1s,
    });
    AsyncIoController::waitForProcessing();
    AsyncIoController::cancelByOwner(owner);
    tid = q.get();
    found = q.get();
} else if (name =~ /^exit-handler-/) {
    AsyncIoController::setMaxCallbackWorkers(1);
    Program p(PO_NEW_STYLE);
    p.parse(OperationSource, "operation");
    EventNotifier notifier();
    object op = p.callFunction("create", notifier, first, next_task);
    p.setThreadEntryHandler(NOTHING, sub (auto arg) {
        if (name == "exit-handler-data") {
            save_thread_data("left", "data of the exit handler");
        } else {
            tl = "value of the exit handler";
        }
    });
    AsyncIoController::submit(<SocketPollOperationInfo>{
        "sock": notifier,
        "spop": op,
        "owner": sprintf("pool-task-cleanup-data-%d", getpid()),
        "to": -1s,
    });
    tid = q.get();
    found = q.get();
    p.setThreadEntryHandler();
} else {
    # one callback worker, which runs the next callback after the release of the values of the first one
    AsyncIoController::setMaxCallbackWorkers(1);
    # the timers have no code of their own, whose release would be an item of its own between the two callbacks, after
    # which the worker releases its values as well
    AsyncIoController::setTimerCallback(sub (hash<auto> ev) {
        if (ev.udata == 1) {
            first();
        } else {
            next_task();
        }
    });
    AsyncIoController::addTimer(now_us(), 1);
    tid = q.get();
    AsyncIoController::addTimer(now_us(), 2);
    found = q.get();
}
stdout.printf("+same thread: %y\n", tid == found.tid);
if (name == "mark-below") {
    stdout.printf("+cleanup before the next task: %y\n", found.cleaned);
}
stdout.printf("+next task: data: %s, variable: %s, usable: %y\n", exists found.data ? "left" : "none",
    exists found.variable ? "left" : "none", found.usable);
