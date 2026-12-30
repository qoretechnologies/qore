#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# Run by asyncio_sandbox_queue_limits.qtest: each process prints the timers that count in the sandbox

%modern
%no-child-restrictions

SandboxManager sm();
Program p(PO_MODERN);
p.setSandboxManager(sm);
p.parse("int sub add() { return AsyncIoController::addTimerDelay(1h, sub () {}); }", "sandbox");
p.callFunction("add");
int pid = fork();
printf("%s: %d timers\n", pid ? "parent" : "child", sm.getAsyncQueueLimits().timers);
