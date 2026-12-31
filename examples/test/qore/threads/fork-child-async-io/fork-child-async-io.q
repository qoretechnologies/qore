#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# run by fork-child-async-io.qtest: a thread forks the process, the child uses the library's asynchronous I/O and
# returns; the child must end when its last thread that runs code has ended, although the threads of the asynchronous
# I/O still wait for work, and must run the work that is queued then first (qore#10408).  The first argument is the
# thread that forks: "background", "pool" (a task of a ThreadPool), "task" (a task of AsyncIoController::submitTask()),
# "callback" (the callback of a timer) or "main"; the second one is what the child does: see the hash Actions.  The
# child writes its output without flushing it.  The parent waits for the end of the child with a pipe whose writing end
# the child keeps until it ends, and ends the child if it does not end (a hang guard, not a timing assertion; shorter
# than the time after which an idle callback worker ends)

%modern

const HangGuard = 30s;

# shared by the threads of a process
our string forker = ARGV[0];
our string action = ARGV[1];
# the child keeps the writing end until it ends
our hash<PipeInfo> p = File::getPipe();
our Queue forked();
#! the thread of the child that forked returns
our Queue returning();
#! the parent of the child
our int parent = getpid();

#! a connection through loopback, which the asynchronous I/O makes
sub connect() {
    Socket l();
    l.bind("127.0.0.1:0");
    l.listen();
    Socket s();
    s.connect("127.0.0.1:" + l.getSocketInfo().port, HangGuard);
    s.close();
    if (!AsyncIoController::running()) {
        printf("child: no I/O thread runs\n");
    }
}

#! one task runs and two are queued for the only callback worker when the thread returns
sub tasks() {
    AsyncIoController::setMaxCallbackWorkers(1);
    Queue begun();
    for (int i = 1; i < 4; ++i) {
        int n = i;
        AsyncIoController::submitTask(sub () {
            begun.push(True);
            usleep(100ms);
            printf("child: task %d ended\n", n);
        });
    }
    begun.get(HangGuard);
}

#! a task runs, and ends only after the callback of a timer has begun
sub timer() {
    Queue begun();
    Queue fired();
    AsyncIoController::submitTask(sub () {
        begun.push(True);
        fired.get(HangGuard);
        printf("child: task ended\n");
    });
    AsyncIoController::addTimerDelay(100ms, sub () {
        fired.push(True);
        usleep(100ms);
        printf("child: timer callback ended\n");
    });
    begun.get(HangGuard);
}

#! the callback of a timer runs when the thread returns; no task is submitted
sub callback() {
    Queue begun();
    AsyncIoController::addTimerDelay(1ms, sub () {
        begun.push(True);
        usleep(100ms);
        printf("child: callback ended\n");
    });
    begun.get(HangGuard);
}

#! a task starts a thread, which ends last
sub late() {
    AsyncIoController::submitTask(sub () {
        background sub () {
            usleep(200ms);
            printf("child: late thread ended\n");
        }();
    });
}

#! a thread has run a task and waits for the next one
sub idle() {
    Queue done();
    AsyncIoController::submitTask(sub () {
        done.push(True);
    });
    done.get(HangGuard);
    # the thread waits when it has released the task
    usleep(200ms);
}

#! the thread returns while the threads of the asynchronous I/O start
sub starting() {
    AsyncIoController::addTimerDelay(1h, sub () {});
}

#! another thread that waits for this one uses the asynchronous I/O and ends last
sub other() {
    int tid = gettid();
    background sub () {
        if (forker == "main") {
            # the main thread waits for all other threads at the end of the process: its TID is released after them
            returning.get(HangGuard);
        } else {
            thread_join(tid, HangGuard);
        }
        connect();
        printf("child: other thread ended\n");
    }();
}

#! a child of the child does the same
sub grandchild() {
    connect();
    if (!fork()) {
        connect();
        printf("grandchild: thread returns\n");
    }
}

our hash<string, code> Actions = {
    "nothing": sub () {},
    "connect": \connect(),
    "tasks": \tasks(),
    "timer": \timer(),
    "callback": \callback(),
    "late": \late(),
    "idle": \idle(),
    "starting": \starting(),
    "other": \other(),
    "grandchild": \grandchild(),
};

sub forkHere() {
    int pid = fork();
    if (pid) {
        forked.push(pid);
        return;
    }
    # a grandchild is in the process group of the child
    setsid();
    Actions{action}();
    printf("child: thread returns\n");
    returning.push(True);
}

*ThreadPool tp;
switch (forker) {
    case "background":
        background forkHere();
        break;
    case "pool":
        tp = new ThreadPool(1);
        tp.submit(\forkHere());
        break;
    case "task":
        AsyncIoController::submitTask(\forkHere());
        break;
    case "callback":
        AsyncIoController::addTimerDelay(1ms, \forkHere());
        break;
    case "main":
        forkHere();
        break;
}
# the child of the main thread returns here as well, and ends as any other process
if (getpid() == parent) {
    int pid = forked.get(HangGuard);
    p.write.close();
    if (p.read.isDataAvailable(HangGuard) && !exists p.read.read(1)) {
        printf("parent: the child ended\n");
    } else {
        printf("parent: the child did not end\n");
        kill(-pid, SIGKILL);
        kill(pid, SIGKILL);
    }
    flush();
    if (tp) {
        tp.stopWait();
    }
}
