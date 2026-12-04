#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The helper of DebugToolRunnerKill.qtest: starts a child with DebugToolRunner whose standard output is the helper's,
# a pipe whose read end only the test holds, and is killed (SIGKILL) at the point given:
# - "exec": by the test when the executed shell writes "exec", independently of start() returning
# - "success": by itself, once the child runs its command, before DebugToolRunner::start() returns
# - "after": by the test, once DebugToolRunner::start() has returned and the helper wrote "started"
# The pipe ends when the helper and its child have ended, which the test waits for.
# In "tree" mode the helper is itself the tool and starts a worker in its own process group.

%modern

%prepend-module-path "${SCRIPT_DIR}/../../../../qlib"

%requires process >= 2.2
%requires ./DebugToolRunner.qm

%exec-class DebugToolRunnerKillHelper

class DebugToolRunnerKillHelper {
    constructor() {
        string point = ARGV[0];
        if (point == "tree") {
            # Process puts the worker in a new process group. Its input pipe releases it even when the test fails.
            Process worker("/bin/sh", ("-c", "printf R; read answer; printf S"), {"stdin": stdin, "stdout": stdout});
            worker.wait();
            return;
        }
        int helper_pid = getpid();
        hash<auto> opts = {};
        opts.stdout = stdout;
        string command = "sleep";
        list<string> args = ("1000000",);
        switch (point) {
            case "exec":
                # The shell writes from the new process image; the pipe stays open across its exec of sleep.
                command = "/bin/sh";
                args = ("-c", "echo exec; exec sleep 1000000");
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
        runner.start(command, args, getcwd(), {}, opts);
        if (point == "after") {
            stdout.print("started\n");
            stdout.sync();
        }
        # until the test kills this process: the test does not write to its standard input
        stdin.readLine();
    }
}
