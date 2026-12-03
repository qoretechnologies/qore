#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The helper of DebugToolRunnerKill.qtest: starts a child with DebugToolRunner whose command starts a process that
# holds the FIFO given open for writing, writes the process group of the child and the FIFO of its watchdog, and waits
# until it is killed

%modern

%requires process >= 2.2
%requires ./DebugToolRunner.qm

%exec-class DebugToolRunnerKillHelper

class DebugToolRunnerKillHelper {
    constructor() {
        string probe = ARGV[0];
        DebugToolRunner runner();
        # the command starts a process in the background that holds the FIFO open for writing; the command's process
        # waits for it, so only the watchdog, which kills the whole process group, ends that process
        DebugToolChild child = runner.start("/bin/sh", ("-c", sprintf("sleep 1000000 8> %s & wait",
            DebugToolRunner::quote(probe))), getcwd(), {});
        printf("%d %s\n", child.p.id(), child.getWatchdogPath());
        flush();
        # until the test kills this process: the test does not write to its standard input
        stdin.readLine();
    }
}
