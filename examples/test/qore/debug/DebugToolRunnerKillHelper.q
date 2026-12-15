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
    private static signalReady(*string ready_fifo) {
        if (ready_fifo.val()) {
            File rf();
            rf.open2(ready_fifo, O_WRONLY);
            rf.write("ok\n");
            rf.close();
        }
    }

    constructor() {
        string point = ARGV[0];
        if (point == "hang-usr1") {
            # Installs a SIGUSR1 handler that dumps call stacks, signals readiness, and blocks deterministically
            # without sleeping (qore#8752)
            if (HAVE_SIGNAL_HANDLING) {
                set_signal_handler(SIGUSR1, sub (int sig) {
                    stderr.printf("=== helper-usr1-stack-dump ===\n%Y\n=== end-helper-usr1-stack-dump ===\n",
                        get_all_thread_call_stacks());
                    stderr.sync();
                });
            }
            stdout.print("ready\n");
            stdout.sync();
            signalReady(ARGV[1]);
            Counter forever(1);
            forever.waitForZero();
            return;
        }
        if (point == "hang-tree") {
            # Starts a grandchild in its own process group and blocks forever (qore#8752).
            # The grandchild writes its PID to a pipe so the helper knows it has started before signaling readiness.
            Process worker("/bin/sh", ("-c", "echo \"grandchild-pid $$\"; exec sleep 1000000"),
                {"stdout_stream": True});
            on_exit if (worker.running()) {
                worker.terminateTree();
                worker.wait(5s);
            }
            InputStream wout = worker.getStdoutStream();
            string line = "";
            while (line.find("\n") < 0) {
                *binary b = wout.read(256);
                if (!exists b) {
                    break;
                }
                line += b.toString();
            }
            stdout.print(line);
            stdout.sync();
            signalReady(ARGV[1]);
            Counter forever(1);
            forever.waitForZero();
            return;
        }
        if (point == "hang-silent") {
            # Silent hung child with no output; ignores extra args (such as synthetic -H header markers) (qore#8752)
            signalReady(ARGV[1]);
            Counter forever(1);
            forever.waitForZero();
            return;
        }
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
