#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The helper of DebugToolRunnerKill.qtest: starts a child with DebugToolRunner whose standard output is the helper's,
# a pipe whose read end only the test holds, and is killed (SIGKILL) at the point given:
# - "exec": by the child, before it runs its command (after it was bound to the helper)
# - "success": by itself, once the child runs its command, before DebugToolRunner::start() returns
# - "after": by the test, once DebugToolRunner::start() has returned and the helper wrote "started"
# The pipe ends when the helper and its child have ended, which the test waits for

%modern

%requires process >= 2.2
%requires ./DebugToolRunner.qm

%exec-class DebugToolRunnerKillHelper

class DebugToolRunnerKillHelper {
    constructor() {
        string point = ARGV[0];
        int helper_pid = getpid();
        hash<auto> opts = {};
        opts.stdout = stdout;
        switch (point) {
            case "exec":
                # runs in the child between fork() and exec()
                opts.on_exec_setup = sub (hash<auto> e) {
                    Process::terminate(helper_pid);
                };
                break;
            case "success":
                # runs in the helper once the child runs its command
                opts.on_success = sub (hash<auto> e) {
                    Process::terminate(helper_pid);
                };
                break;
            case "after":
                break;
            default:
                throw "HELPER-ERROR", sprintf("unknown point %y", point);
        }
        DebugToolRunner runner();
        runner.start("sleep", ("1000000",), getcwd(), {}, opts);
        stdout.print("started\n");
        stdout.sync();
        # until the test kills this process: the test does not write to its standard input
        stdin.readLine();
    }
}
