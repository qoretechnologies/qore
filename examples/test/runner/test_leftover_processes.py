#!/usr/bin/env python3
"""What run_tests.sh ends when a test has ended, and a test that needs podman without running it.

A test must end the processes it starts, and run_tests.sh fails and kills a test's leftovers.  It must not kill a
per-user helper that a container runtime started as a side effect of a command the test ran: rootless podman's first
command starts a pause process (catatonit -P) in a user namespace of its own, which every later container of the user
needs, and ending it broke all the rootless containers of the host (found on a host where RestClientPoolPerf.qtest ran
"podman image exists").  The helper is told by its user namespace, not by its name.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import fcntl
import os
from pathlib import Path
import re
import select
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
import textwrap
import threading
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_watchdog import (BUILD_DIR, HAVE_QORE, HAVE_TIMEOUT, ROOT, RUN_TESTS, RunnerTree,  # noqa: E402
                           no_core_dumps, release_fifo)

PODMAN_TEST = ROOT / "examples/test/qlib/RestClient/RestClientPoolPerf.qtest"


def can_make_user_namespace():
    """Returns True if an unprivileged process can make a user namespace (some CI hosts block it)"""
    unshare = shutil.which("unshare")
    return bool(unshare) and subprocess.run([unshare, "-U", "--map-root-user", "true"],
                                            capture_output=True).returncode == 0


def alive(pid):
    """Returns True if the process is running (not ended, not a zombie)"""
    try:
        state = Path(f"/proc/{pid}/stat").read_text().rsplit(") ", 1)[1].split()[0]
    except OSError:
        return False
    return state not in ("Z", "X")


@unittest.skipUnless(HAVE_TIMEOUT and Path("/proc/self/ns/user").exists(), "Linux with a timeout command only")
class LeftoverProcessesTest(unittest.TestCase):
    """The processes a test leaves are ended; a per-user helper in a user namespace of its own is not"""

    def setUp(self):
        self.pids = []

    def tearDown(self):
        for pid in self.pids:
            try:
                os.kill(pid, signal.SIGKILL)
            except OSError:
                pass

    def test_user_helper_survives_and_leaked_child_is_ended(self):
        if not can_make_user_namespace():
            self.skipTest("user namespaces are not available")
        with tempfile.TemporaryDirectory(prefix="qore-runner-leftover-") as directory:
            tree = RunnerTree(directory)
            # a test that runs a command which starts a helper in a user namespace of its own (the helper has the
            # test's environment, so also its process mark, as podman's pause process has), and that leaks a child
            tree.add_test("leaks.qtest", f"""\
                import os
                import subprocess
                import sys
                import time
                helper = subprocess.Popen(["unshare", "-U", "--map-root-user", "sleep", "301"],
                                          start_new_session=True, stdin=subprocess.DEVNULL,
                                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                leaked = subprocess.Popen(["sleep", "00000302"], start_new_session=True, stdin=subprocess.DEVNULL,
                                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                # the helper has made its user namespace once its namespace differs from this process's: the runner
                # must not look for survivors before (no waiting by time: the child's exec is what changes it)
                mine = os.readlink("/proc/self/ns/user")
                deadline = time.monotonic() + 30
                while os.readlink("/proc/%d/ns/user" % helper.pid) == mine:
                    if helper.poll() is not None or time.monotonic() > deadline:
                        sys.exit("the helper did not make its user namespace")
                    os.sched_yield()
                with open({str(tree.root / "pids")!r}, "w") as f:
                    f.write("%d %d\\n" % (helper.pid, leaked.pid))
                """)
            result = tree.run()
            helper_pid, leaked_pid = (int(p) for p in (tree.root / "pids").read_text().split())
            self.pids.extend((helper_pid, leaked_pid))
            self.assertNotEqual(0, result.returncode, result.output)
            self.assertIn("*** FAILURE: the test left processes running; they are killed: ***", result.output)
            self.assertIn("pid %d (" % leaked_pid, result.output)
            self.assertIn("comm sleep", result.output)
            self.assertIn("test ./examples/test/tests/leaks.qtest", result.output)
            # its arguments are not printed (no process id contains this text: it has leading zeros)
            self.assertNotIn("00000302", result.output)
            self.assertNotIn("FAILURE: the test left processes running; they are killed: ***\n  pid %d (" % helper_pid,
                             result.output)
            self.assertEqual(1, result.output.count("not ending process %d:" % helper_pid),
                             "the skipped helper is noted once\n" + result.output)
            self.assertTrue(alive(helper_pid), "the user's helper was killed by the runner\n" + result.output)
            # the leak is killed with SIGKILL before the runner returns (a zombie is not running)
            self.assertFalse(alive(leaked_pid), "the process the test leaked was not killed")

    def test_interrupted_run_notes_an_excused_helper_once(self):
        # an interrupted runner looks for survivors twice (when its trap ends the test, and when it has waited for it),
        # and finds the excused helper both times: the note is printed once
        if not can_make_user_namespace():
            self.skipTest("user namespaces are not available")
        with tempfile.TemporaryDirectory(prefix="qore-runner-leftover-") as directory:
            tree = RunnerTree(directory)
            ready_r, ready_w = os.pipe()
            # at a descriptor that the runner does not use (it uses 4 and 5)
            ready_fd = fcntl.fcntl(ready_w, fcntl.F_DUPFD, 50)
            os.close(ready_w)
            hold = tree.root / "hold"
            os.mkfifo(hold)
            tree.add_test("blocks.qtest", f"""\
                # test-timeout: 600
                import os
                import subprocess
                import sys
                import time
                helper = subprocess.Popen(["unshare", "-U", "--map-root-user", "sleep", "306"],
                                          start_new_session=True, stdin=subprocess.DEVNULL,
                                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                mine = os.readlink("/proc/self/ns/user")
                deadline = time.monotonic() + 30
                while os.readlink("/proc/%d/ns/user" % helper.pid) == mine:
                    if helper.poll() is not None or time.monotonic() > deadline:
                        sys.exit("the helper did not make its user namespace")
                    os.sched_yield()
                os.write({ready_fd}, b"%d\\n" % helper.pid)
                open({str(hold)!r}).read()
                """)
            runner = None
            try:
                # Append for the two tee writers, as in test_descendant_stacks.stack_runner().
                output_path = tree.root / "runner.out"
                with open(output_path, "ab") as output_file:
                    runner = subprocess.Popen(["sh", str(RUN_TESTS)], cwd=tree.root, env=tree.env(),
                                              stdout=output_file, stderr=subprocess.STDOUT, pass_fds=(ready_fd,),
                                              preexec_fn=no_core_dumps)
                os.close(ready_fd)
                readable, _, _ = select.select([ready_r], [], [], 120)
                self.assertEqual([ready_r], readable, "the test did not start")
                data = os.read(ready_r, 100)
                self.assertNotEqual(b"", data, "the run ended before the test started")
                helper_pid = int(data)
                self.pids.append(helper_pid)
                runner.send_signal(signal.SIGTERM)
                runner.wait(timeout=120)
                output = output_path.read_text()
                self.assertEqual(-signal.SIGTERM, runner.returncode, output)
                self.assertEqual(1, output.count("not ending process %d:" % helper_pid), output)
                self.assertTrue(alive(helper_pid), "the runner ended the user's helper\n" + output)
            finally:
                if runner is not None and runner.poll() is None:
                    runner.kill()
                    runner.wait()
                os.close(ready_r)

    def test_a_process_that_waits_at_a_pipe_is_released(self):
        # the cleanup for a run that did not end the process, which waits at the second pipe or has not come to it yet
        with tempfile.TemporaryDirectory(prefix="qore-runner-leftover-") as directory:
            started, unopened = Path(directory) / "started", Path(directory) / "unopened"
            for pipe in (started, unopened):
                os.mkfifo(pipe)
            with subprocess.Popen(["cat", str(started), str(unopened)], start_new_session=True,
                                  stdin=subprocess.DEVNULL, stderr=subprocess.DEVNULL) as process:
                try:
                    with open(started, "w"):
                        pass
                    release_fifo(unopened)
                    # it has read the end of the file, or has found no file
                    self.assertIn(process.wait(timeout=30), (0, 1))
                finally:
                    process.kill()
            self.assertFalse(unopened.exists())

    def test_namespaced_leak_that_holds_the_output_of_the_test_is_reported(self):
        # a leak in a user namespace of its own that holds the test's output keeps a CI job from ending, so the
        # namespace does not excuse it (a parallel run: the output of a test is its log, which no other runner holds)
        if not can_make_user_namespace():
            self.skipTest("user namespaces are not available")
        with tempfile.TemporaryDirectory(prefix="qore-runner-leftover-") as directory:
            tree = RunnerTree(directory)
            started, unopened = tree.root / "started", tree.root / "unopened"
            for pipe in (started, unopened):
                os.mkfifo(pipe)
            tree.add_test("holds.qtest", f"""\
                import os
                import subprocess
                import sys
                # no redirection: the child keeps the test's output open
                p = subprocess.Popen(["unshare", "-U", "--map-root-user", "cat", {str(started)!r}, {str(unopened)!r}],
                                     start_new_session=True, stdin=subprocess.DEVNULL)
                # waits until cat has opened the pipe: unshare has made the namespace and is cat then, which waits at
                # the second pipe until it is killed
                with open({str(started)!r}, "w"):
                    pass
                if os.readlink("/proc/%d/ns/user" % p.pid) == os.readlink("/proc/self/ns/user"):
                    sys.exit("the helper did not make its user namespace")
                """)
            tree.add_test("other.qtest", "print('other')\n")
            try:
                result = tree.run(QORE_TEST_JOBS="2")
            finally:
                # also if the run was given up: the process is in a session of its own
                release_fifo(unopened)
            self.assertNotEqual(0, result.returncode, result.output)
            self.assertIn("*** FAILURE: the test left processes running; they are killed: ***", result.output)
            self.assertIn("comm cat", result.output)
            self.assertIn("test ./examples/test/tests/holds.qtest", result.output)
            self.assertNotIn(unopened.name, result.output)

    def test_detached_leak_in_the_runner_user_namespace_is_ended(self):
        # a leak that only calls setsid() (no namespace of its own) is still a leak
        with tempfile.TemporaryDirectory(prefix="qore-runner-leftover-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("detaches.qtest", f"""\
                import subprocess
                p = subprocess.Popen(["sleep", "00000304"], start_new_session=True, stdin=subprocess.DEVNULL,
                                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                open({str(tree.root / "pid")!r}, "w").write(str(p.pid))
                """)
            result = tree.run()
            self.pids.append(int((tree.root / "pid").read_text()))
            self.assertNotEqual(0, result.returncode, result.output)
            self.assertIn("comm sleep", result.output)
            self.assertIn("test ./examples/test/tests/detaches.qtest", result.output)
            # its arguments are not printed (no process id contains this text: it has leading zeros)
            self.assertNotIn("00000304", result.output)


def write_fake_podman(tree, log, rm_rc=0, inspect_rc=0):
    """A podman that records its arguments in the log and runs nothing

    Its "run" succeeds and prints a container ID, as "podman run -d" does, but starts no server; "port" gives port 1
    of the loopback address, where nothing listens, so that a connection to it is refused at once; and "inspect"
    gives the state of a container that has exited, so that the readiness probe of the test stops after its first
    attempt instead of waiting for its time limit.  "rm" exits with rm_rc, and "inspect" fails with inspect_rc
    unless it is 0.
    """
    inspect = "echo exited; exit 0" if not inspect_rc else f"echo 'Error: no container' >&2; exit {inspect_rc}"
    tree.write_script("podman", f"""\
        #!/bin/sh
        echo "$*" >> '{log}'
        case "$1" in
            run) echo 0123456789abcdef; exit 0 ;;
            port) echo 127.0.0.1:1; exit 0 ;;
            inspect) {inspect} ;;
            rm) echo "fake removal failure" >&2; exit {rm_rc} ;;
        esac
        exit 1
        """)


def nginx_image_store(home):
    """Writes a local image store that has the nginx:alpine image of RestClientPoolPerf.qtest"""
    store = home / ".local/share/containers/storage/vfs-images"
    store.mkdir(parents=True)
    (store / "images.json").write_text('[{"id":"abc","names":["docker.io/library/nginx:alpine"]}]')


@unittest.skipUnless(HAVE_QORE, f"no qore build in {BUILD_DIR} (QORE_TEST_BUILD_DIR)")
class PodmanTestWithoutImageTest(unittest.TestCase):
    """RestClientPoolPerf.qtest skips without running podman when the image is not in a local store

    The qtest runs through run_tests.sh with the qore of the build, as the qore cases of test_watchdog.py do: the
    runner sets up the library path and the module path (the binary modules of the build and the qlib of this tree),
    so the result does not depend on the qore or the modules that the host has installed or on the environment.
    """

    def run_qtest(self, home_setup=None, rm_rc=0, inspect_rc=0):
        with tempfile.TemporaryDirectory(prefix="qore-runner-podman-") as directory:
            tree = RunnerTree(directory, qore=True)
            log = tree.root / "podman.log"
            write_fake_podman(tree, log, rm_rc, inspect_rc)
            home = tree.root / "home"
            home.mkdir()
            if home_setup:
                home_setup(home)
            case = tree.tests / "qlib/RestClient"
            case.mkdir(parents=True)
            shutil.copy(PODMAN_TEST, case / PODMAN_TEST.name)
            result = tree.run(QORE_TEST_DIRS="qlib/RestClient", HOME=str(home), XDG_DATA_HOME="",
                              QORE_PODMAN_SYSTEM_STORE=str(tree.root / "no-system-store"))
            return result, result.output, (log.read_text().splitlines() if log.exists() else [])

    def test_no_image_store_skips_without_running_podman(self):
        result, output, calls = self.run_qtest()
        self.assertEqual(0, result.returncode, output)
        # the global setup skips the test, and its test cases are skipped with its reason (qore#6659)
        self.assertIn("globalSetUp skipped the test: nginx:alpine image not available locally", output)
        self.assertNotIn("FAIL", output)
        self.assertEqual([], calls, "podman was run on a host without the image: " + output)

    def test_store_without_the_image_skips_without_running_podman(self):
        def other_image(home):
            store = home / ".local/share/containers/storage/overlay-images"
            store.mkdir(parents=True)
            (store / "images.json").write_text('[{"id":"abc","names":["docker.io/library/nginx:1.0"]}]')
        result, output, calls = self.run_qtest(other_image)
        self.assertEqual(0, result.returncode, output)
        self.assertEqual([], calls, output)

    def test_store_with_the_image_runs_podman(self):
        # the other side of the check: the image is there, so the test does start its container (here, a fake one that
        # starts nothing), and removes it again at the end; as the container runtime and the image are there, a server
        # that does not answer the readiness probe fails the test instead of skipping it, and a container that is not
        # running fails it at once, without waiting for the time limit of the probe (qore#9103)
        result, output, calls = self.run_qtest(nginx_image_store)
        self.assertNotEqual(0, result.returncode, output)
        self.assertIn("NGINX-SETUP-ERROR", output)
        self.assertIn("is not running (state: exited) and did not answer GET /health", output)
        self.assertNotIn("globalSetUp skipped the test", output)
        run_calls = [c.split() for c in calls if c.startswith("run -d")]
        self.assertEqual(1, len(run_calls), calls)
        # podman ends and removes the container by itself after its time limit, also when the test is interrupted or
        # killed before its teardown removes it
        self.assertIn("--rm", run_calls[0])
        self.assertIn("--timeout", run_calls[0])
        self.assertEqual("600", run_calls[0][run_calls[0].index("--timeout") + 1])
        # the probe made one attempt: the state of the container was read once
        self.assertEqual(1, sum(1 for c in calls if c.startswith("inspect")), calls)
        rm_calls = [c.split() for c in calls if c.startswith("rm ")]
        self.assertEqual(1, len(rm_calls), calls)
        # a container that podman has already removed (it runs with --rm) is not an error of the removal; older
        # podman versions fail "rm -f" for a missing container without --ignore
        self.assertIn("-f", rm_calls[0])
        self.assertIn("--ignore", rm_calls[0])
        self.assertFalse(any(c.startswith("image exists") for c in calls), calls)

    def test_failed_removal_is_reported(self):
        # a container that podman cannot remove at the end would be left running: the test reports it as a failure
        result, output, calls = self.run_qtest(nginx_image_store, rm_rc=2)
        self.assertNotEqual(0, result.returncode, output)
        self.assertIn("NGINX-TEARDOWN-ERROR", output)
        self.assertIn("could not remove the nginx container", output)
        self.assertIn("(exit code 2): fake removal failure", output)
        self.assertTrue(any(c.startswith("rm -f") for c in calls), calls)

    def test_state_errors_fail_after_retries(self):
        # a state that podman cannot give is read again at the next probe; the setup fails only after three probes in
        # a row without one (here: every inspect fails, and the server never answers)
        result, output, calls = self.run_qtest(nginx_image_store, inspect_rc=125)
        self.assertNotEqual(0, result.returncode, output)
        self.assertIn("NGINX-SETUP-ERROR", output)
        self.assertIn("could not give the state of the nginx container", output)
        self.assertIn("3 times in a row", output)
        self.assertIn("exit code 125: Error: no container", output)
        self.assertEqual(3, sum(1 for c in calls if c.startswith("inspect")), calls)
        self.assertTrue(any(c.startswith("rm -f") for c in calls), calls)


class StalledServer:
    """A TCP listener on a free loopback port that accepts connections but never reads from them or answers

    The connections are kept open until stop(); a thread accepts them, and stop() wakes it through a pipe, so that it
    ends without a time limit or a poll.  An error of the thread is kept in "error" for the test to check.
    """

    def __init__(self):
        self.connections = []
        self.error = None
        self.wake_read = self.wake_write = None
        self.listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            self.listener.bind(("127.0.0.1", 0))
            self.listener.listen(64)
            self.listener.setblocking(False)
            self.port = self.listener.getsockname()[1]
            self.wake_read, self.wake_write = os.pipe()
            self.thread = threading.Thread(target=self.accept_connections, daemon=True)
            self.thread.start()
        except BaseException:
            # nothing is left open when the listener cannot be set up or its thread cannot start
            self.close()
            raise

    def accept_connections(self):
        try:
            while True:
                readable, _, _ = select.select([self.listener, self.wake_read], [], [])
                if self.wake_read in readable:
                    return
                try:
                    connection, _ = self.listener.accept()
                except (BlockingIOError, InterruptedError):
                    continue
                self.connections.append(connection)
        except BaseException as error:
            # reported to the test, which checks it
            self.error = error

    def close(self):
        for connection in self.connections:
            connection.close()
        self.listener.close()
        for fd in (self.wake_read, self.wake_write):
            if fd is not None:
                os.close(fd)

    def stop(self):
        try:
            os.write(self.wake_write, b"x")
            self.thread.join()
        finally:
            self.close()


def stall_case_limit():
    """Returns the time limit of the qtest's stall case in seconds, from the qtest's own constants

    The stall case runs StallLoads loads, each within RequestTimeout and StallMargin.
    """
    source = PODMAN_TEST.read_text()

    def constant(name, unit=""):
        match = re.search(rf"^\s*const {name} = ([0-9]+){unit};", source, re.M)
        if not match:
            raise AssertionError(f"no constant {name} in {PODMAN_TEST}")
        return int(match.group(1))

    return constant("StallLoads") * (constant("RequestTimeout", "s") + constant("StallMargin", "s"))


@unittest.skipUnless(HAVE_QORE, f"no qore build in {BUILD_DIR} (QORE_TEST_BUILD_DIR)")
class PodmanTestStalledServerTest(unittest.TestCase):
    """RestClientPoolPerf.qtest's clients turn requests to a server that never answers into recorded failures

    The test-only QORE_RESTCLIENT_POOL_PERF_STALL_URL points the qtest at a listener that accepts but never answers;
    the qtest then starts no container and runs only its stall case, which requires every request to fail for a time
    limit and each load to end within the limits of the clients (qore#9103).
    """

    def setUp(self):
        self.server = StalledServer()

    def tearDown(self):
        self.server.stop()

    def test_stalled_requests_are_recorded_failures_within_the_limits(self):
        with tempfile.TemporaryDirectory(prefix="qore-runner-stall-") as directory:
            tree = RunnerTree(directory, qore=True)
            log = tree.root / "podman.log"
            write_fake_podman(tree, log)
            case = tree.tests / "qlib/RestClient"
            case.mkdir(parents=True)
            shutil.copy(PODMAN_TEST, case / PODMAN_TEST.name)
            # run_tests.sh ends the qtest at its own limits plus a margin, and the runner gives it the same and a margin
            limit = stall_case_limit()
            result = tree.run(timeout=limit + 120, QORE_TEST_DIRS="qlib/RestClient", TEST_TIMEOUT=str(limit + 60),
                              QORE_RESTCLIENT_POOL_PERF_STALL_URL=f"https://127.0.0.1:{self.server.port}")
            output = result.output
            calls = log.read_text().splitlines() if log.exists() else []
        self.assertEqual(0, result.returncode, output)
        self.assertIn("Ran 1 test case, 1 succeeded", output)
        # the clients connected: the server stalled them, it did not refuse them
        self.assertIsNone(self.server.error)
        self.assertTrue(self.server.connections, output)
        # each kind of client, with the connection stalled (https) and with the response stalled (http)
        for client in ("RestClientPool", "RestClientIoPool", "RestClientIoPool + shared manager"):
            for stage in ("connection", "response"):
                label = f"{client} ({stage})"
                self.assertIn(f"stalled {label}: 2 of 2 requests failed in ", output)
                self.assertRegex(output, f"stalled {re.escape(label)}: thread 0 request 0: [A-Z0-9-]*TIMEOUT")
        # no container is started for a stalled server
        self.assertEqual([], calls, output)


if __name__ == "__main__":
    unittest.main()
