#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# the child of os-thread-limit.qtest (allocFailureTest()): the memory for the count of a pool worker's OS thread cannot
# be allocated; the pool reports the failed start on stderr, as for any worker that cannot be started, starts the
# worker again and runs the task, and every count is released; prints "RESULT: OK" on stdout

%modern
%no-child-restrictions

SandboxManager sm();
sm.setMaxThreads(8);
Program p(PO_NO_TERMINAL_IO);
p.setSandboxManager(sm);
p.parse('%modern
ThreadPool sub make() { return new ThreadPool(0, 0, 0, 10); }
sub run(ThreadPool tp, Counter c) { tp.submit(sub () { c.dec(); }); }
', "t");
ThreadPool tp = p.callFunction("make");
int before = dbg_sandbox_os_threads(sm);
Counter c(1);
dbg_sandbox_os_thread_fail_entry(1);
p.callFunction("run", tp, c);
bool ran = !c.waitForZero(30s);
dbg_sandbox_os_thread_fail_entry(0);
tp.stopWait();
delete tp;
int after = dbg_sandbox_os_thread_wait(sm, 0, 30000);
if (before >= 1 && ran && !after) {
    print("RESULT: OK\n");
} else {
    printf("RESULT: FAILED: the pool's own thread was counted: %d, the task ran: %y, counted at the end: %d\n", before,
        ran, after);
}
