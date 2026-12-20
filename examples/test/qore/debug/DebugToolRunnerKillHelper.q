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
    #! Writes the ready line; "ok usr1" reports that a SIGUSR1 handler that dumps state without ending the helper is
    #! installed, which DebugToolChild::declareDumpHandler() is then told
    private static signalReady(*string ready_fifo, bool dump_handler = False) {
        if (ready_fifo.val()) {
            File rf();
            rf.open2(ready_fifo, O_WRONLY);
            rf.write(dump_handler ? "ok usr1\n" : "ok\n");
            rf.close();
        }
    }

    #! Installs a SIGUSR1 handler that writes \a marker and the call stacks to stderr and does not end the process
    private static bool installDumpHandler(string marker) {
        if (!HAVE_SIGNAL_HANDLING) {
            return False;
        }
        set_signal_handler(SIGUSR1, sub (int sig) {
            stderr.printf("=== %s ===\n%Y\n=== end-%s ===\n", marker, get_all_thread_call_stacks(), marker);
            stderr.sync();
        });
        return True;
    }

    #! Starts a worker in its own process group that writes its PID; returns the worker and its first line
    private static list<auto> startWorker() {
        Process worker("/bin/sh", ("-c", "echo \"grandchild-pid $$\"; exec sleep 1000000"), {"stdout_stream": True});
        InputStream wout = worker.getStdoutStream();
        string line = "";
        while (line.find("\n") < 0) {
            *binary b = wout.read(256);
            if (!exists b) {
                break;
            }
            line += b.toString();
        }
        return (worker, line);
    }

    constructor() {
        string point = ARGV[0];
        if (point == "hang-usr1") {
            # Installs a SIGUSR1 handler that dumps call stacks, reports it with its readiness, and blocks
            # deterministically without sleeping (qore#8752)
            bool handler = DebugToolRunnerKillHelper::installDumpHandler("helper-usr1-stack-dump");
            stdout.print("ready\n");
            stdout.sync();
            signalReady(ARGV[1], handler);
            Counter forever(1);
            forever.waitForZero();
            return;
        }
        if (point == "hang-usr1-tree") {
            # As hang-usr1, with a worker in its own process group: the reported handler lets the tool be signalled
            # although it has a descendant, which must still be ended with it (qore#8752)
            bool handler = DebugToolRunnerKillHelper::installDumpHandler("helper-usr1-tree-stack-dump");
            list<auto> w = DebugToolRunnerKillHelper::startWorker();
            Process worker = w[0];
            on_exit if (worker.running()) {
                worker.terminateTree();
                worker.wait(5s);
            }
            stdout.print(w[1]);
            stdout.sync();
            signalReady(ARGV[1], handler);
            Counter forever(1);
            forever.waitForZero();
            return;
        }
        if (point == "deadlock") {
            # Two threads that each wait for what the other must do first (a Counter that the other decrements
            # only after its own wait), so that every thread waits in a futex() and the Qore call stacks show no
            # more than the wait calls; Qore's lock deadlock detection does not apply to a Counter (qore#8752)
            bool handler = DebugToolRunnerKillHelper::installDumpHandler("helper-deadlock-stack-dump");
            Counter c1(1);
            Counter c2(1);
            Counter ended(2);
            background sub () {
                on_exit ended.dec();
                c2.waitForZero();
                c1.dec();
            }();
            background sub () {
                on_exit ended.dec();
                c1.waitForZero();
                c2.dec();
            }();
            stdout.print("ready\n");
            stdout.sync();
            signalReady(ARGV[1], handler);
            ended.waitForZero();
            return;
        }
        if (point == "hang-fork") {
            # An ordinary child made with fork(), in the helper's process group, with its name and no children, as
            # the macOS kill_on_parent_exit watcher; a SIGUSR1 handler marks a signal but is not reported, so the
            # helper must not be signalled; blocks forever (qore#8752)
            int fork_pid = fork();
            if (!fork_pid) {
                Counter forever(1);
                forever.waitForZero();
                return;
            }
            DebugToolRunnerKillHelper::installDumpHandler("helper-fork-usr1");
            stdout.printf("fork-pid %d\nready\n", fork_pid);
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
