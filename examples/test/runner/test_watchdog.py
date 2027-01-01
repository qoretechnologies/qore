#!/usr/bin/env python3
"""The watchdog of run_tests.sh: the event FIFO through which a test reports to it, and how it ends a test that
exceeds its time limit.

run_tests.sh runs a tree of its own with a stand-in for qore that runs each test file with Python, so a test is a
Python script that does what the case needs: it records what the runner gives it, reports events through the FIFO,
handles or ignores signals, or hangs.  The time limits are real, a few seconds each.  The cases of SignalQoreTest run
qore tests with the qore of the build in QORE_TEST_BUILD_DIR, or in build/ in this tree, and are skipped without one.
The runner tested is QORE_RUN_TESTS_SH if set (to show that a case fails with an older run_tests.sh), else the one in
this tree.  Core dumps are disabled for the runner and the tests: its "ulimit -c unlimited" cannot raise the hard
limit of 0.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import errno
import fcntl
import json
import os
from pathlib import Path
import re
import resource
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import textwrap
import time
import unittest
import unittest.mock


ROOT = Path(__file__).resolve().parents[3]
RUN_TESTS = Path(os.environ.get("QORE_RUN_TESTS_SH", str(ROOT / "run_tests.sh"))).resolve()

# the commands run_tests.sh times a test with: GNU or BusyBox timeout, or GNU timeout as gtimeout (macOS)
HAVE_TIMEOUT = bool(shutil.which("timeout") or shutil.which("gtimeout"))

# the build whose qore runs the qore tests
BUILD_DIR = Path(os.environ.get("QORE_TEST_BUILD_DIR", str(ROOT / "build")))
LIBQORE = next((BUILD_DIR / name for name in ("libqore.so", "libqore.dylib") if (BUILD_DIR / name).exists()), None)
HAVE_QORE = (BUILD_DIR / "qore").exists() and LIBQORE is not None


def no_core_dumps():
    """Sets up a process of the harness: no core dumps, and the default action for the signals the runner traps

    A signal that is ignored when a shell starts cannot be trapped (POSIX), and a CI job ran these tests with SIGINT
    ignored (a background command of a non-interactive shell ignores it, and the process inherits that), so the runner
    ignored the SIGINT of the interrupt cases, which waited for it until their time limit.
    """
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    for sig in (signal.SIGHUP, signal.SIGINT, signal.SIGTERM):
        signal.signal(sig, signal.SIG_DFL)


def start_in_session(args, **kwargs):
    """Starts a command of the harness (a runner, or a shell that runs the runner's functions) in a session of its own

    end_session() then ends every process that the command started: a runner that is killed, or that a time limit of
    the harness ends, runs no trap, and its watchdog's reader, which holds the write end of its event FIFO, would
    otherwise run until its own time limit (issue #6298)
    """
    return subprocess.Popen(args, start_new_session=True, preexec_fn=no_core_dumps, **kwargs)


def session_processes(sid):
    """Returns the IDs of the processes of the session that have not ended (zombies are left out)"""
    if os.path.isdir("/proc/self"):
        pids = []
        for entry in os.listdir("/proc"):
            if not entry.isdigit():
                continue
            try:
                # the name of any process of the host can be cut inside of a character: it has at most 15 bytes
                with open(f"/proc/{entry}/stat", errors="replace") as f:
                    stat = f.read()
            except OSError:
                continue
            # after the command's name in parentheses: state, ppid, pgrp, session
            fields = stat[stat.rindex(")") + 2:].split()
            if fields[0] != "Z" and int(fields[3]) == sid:
                pids.append(int(entry))
        return pids
    # elsewhere (macOS) the session of each process: "pgrep -s" finds none there, as ps shows no session IDs
    result = subprocess.run(["ps", "-A", "-o", "pid=", "-o", "stat="], capture_output=True, text=True)
    pids = []
    for line in result.stdout.splitlines():
        fields = line.split()
        if len(fields) < 2 or fields[1].startswith("Z"):
            continue
        try:
            if os.getsid(int(fields[0])) == sid:
                pids.append(int(fields[0]))
        except OSError:
            # ended since, or not ours to see
            continue
    return pids


def wait_for_exit(pid, timeout=60):
    """Waits until the given process has ended, for at most the time given: for its exit event (a pidfd on Linux, a
    kqueue elsewhere), not for a time; only where neither exists is it checked every 50 ms.  A process that has ended
    but has not been waited for (a zombie) has ended."""
    if hasattr(os, "pidfd_open"):
        try:
            fd = os.pidfd_open(pid)
        except ProcessLookupError:
            return
        except OSError as e:
            # the kernel answers EINVAL for a process that ends in this moment, and for an ID that a thread has now
            if e.errno == errno.EINVAL:
                return
            if e.errno not in (errno.ENOSYS, errno.EPERM):
                raise
        else:
            try:
                select.select([fd], [], [], timeout)
            finally:
                os.close(fd)
            return
    elif hasattr(select, "kqueue"):
        kq = select.kqueue()
        try:
            event = select.kevent(pid, filter=select.KQ_FILTER_PROC, flags=select.KQ_EV_ADD | select.KQ_EV_ONESHOT,
                                  fflags=select.KQ_NOTE_EXIT)
            try:
                kq.control([event], 1, timeout)
            except ProcessLookupError:
                pass
        finally:
            kq.close()
        return
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return
        time.sleep(0.05)


def release_fifo(path):
    """Removes a FIFO and ends a cat that a test left and that waits for a writer of it, or is about to

    For the cleanup of a test whose runner did not end the process: it can be in a session of its own, and its process
    ID is not needed.  A process that waits, or opens the FIFO before it is removed, reads the end of the file when the
    descriptor is closed; one that comes later finds no file.  It exits in each case.
    """
    fifo = os.open(path, os.O_RDWR)
    try:
        os.unlink(path)
    finally:
        os.close(fifo)


def end_session(process):
    """Kills every process of the session of a command started with start_in_session() and waits for the command

    The session, not the command's process group: the runner runs its tests and its watchdog's reader under timeout,
    which puts each of them in a process group of its own.  The processes that a test of the run starts in a session of
    their own are not in it; the runner ends them.  Each process that is killed is waited for until it has ended (see
    wait_for_exit()), and the session is listed again, until it has no process left (zombies are not listed), or
    until a list is the same as the one before, whose processes did not end within the time of the waits.
    """
    killed = None
    while True:
        pids = set(session_processes(process.pid)) - {os.getpid()}
        if not pids or pids == killed:
            break
        for pid in pids:
            try:
                os.kill(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        for pid in pids:
            wait_for_exit(pid)
        killed = pids
    process.wait()


def run_in_session(args, timeout, capture_output=False, **kwargs):
    """subprocess.run() for a command of the harness: when the time limit expires, or the harness fails while the
    command runs, every process of the command's session is killed, not only the command (see start_in_session())"""
    if capture_output:
        kwargs["stdout"] = kwargs["stderr"] = subprocess.PIPE
    with start_in_session(args, **kwargs) as process:
        try:
            stdout, stderr = process.communicate(timeout=timeout)
        except BaseException:
            end_session(process)
            raise
    return subprocess.CompletedProcess(process.args, process.returncode, stdout, stderr)


# the commit that the stand-in builds of the harness's trees name (see RunnerTree)
STAND_IN_COMMIT = "6897" * 10


# the first line of a stand-in qore that names STAND_IN_COMMIT for --version, as a build's qore does
STAND_IN_VERSION = '[ "$1" = --version ] && { echo "  git hash: %s"; exit 0; }\n' % STAND_IN_COMMIT


def stand_in_build(root, binaries, commit=STAND_IN_COMMIT):
    """Makes the tree at root an archive of the commit of a stand-in build in binaries (#6897): run_tests.sh compares
    the tree's .git-archive-revision with the commit that its qore names (see STAND_IN_VERSION), and the qcc that the
    tests would use, here the stand-in next to qore, must come from the same build"""
    (Path(root) / ".git-archive-revision").write_text(commit + "\n")
    qcc = Path(binaries) / "qcc"
    qcc.write_text("#!/bin/sh\necho 'qcc stand-in of commit %s'\n" % commit)
    qcc.chmod(0o755)


def build_commit():
    """Returns the commit that the build in BUILD_DIR was made from (qore --version), or the stand-in commit without
    one"""
    if not HAVE_QORE:
        return STAND_IN_COMMIT
    result = subprocess.run([str(BUILD_DIR / "qore"), "--version"], capture_output=True, text=True,
                            env=dict(os.environ, LD_LIBRARY_PATH=str(BUILD_DIR), DYLD_LIBRARY_PATH=str(BUILD_DIR)))
    match = re.search(r"^\s*git hash:\s*([0-9a-f]{40,64})\s*$", result.stdout, re.M)
    return match.group(1) if match else STAND_IN_COMMIT


class SessionProcessesTest(unittest.TestCase):
    """session_processes() of the harness, which reads the state of every process of the machine"""

    @unittest.skipUnless(os.path.exists("/proc/self/comm"), "a process sets its name through /proc on Linux only")
    def test_process_name_cut_within_a_character(self):
        """the kernel cuts the name of a process after 15 bytes: it is not always valid UTF-8"""
        code = ("import sys\n"
                "with open('/proc/self/comm', 'wb', buffering=0) as f:\n"
                "    f.write(b'name-of-a-caf\\xc3')\n"
                "print('ready', flush=True)\n"
                "sys.stdin.read()\n")
        process = start_in_session([sys.executable, "-I", "-c", code], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            self.assertEqual(b"ready\n", process.stdout.readline())
            self.assertIn(b"\xc3)", Path(f"/proc/{process.pid}/stat").read_bytes())
            self.assertEqual([process.pid], session_processes(process.pid))
        finally:
            # not end_session(), which uses the function that is tested
            process.kill()
            process.communicate()


class RunnerTree:
    """A tree that run_tests.sh runs in, with Python scripts as its tests, or qore scripts with the qore of the build"""

    def __init__(self, directory, qore=False):
        self.qore = qore
        self.root = Path(directory)
        self.bin = self.root / "bin"
        self.bin.mkdir()
        self.tests = self.root / "examples/test"
        helpers = self.tests / "docker_test"
        helpers.mkdir(parents=True)
        # run_tests.sh reads its helpers from the tree it runs in
        (helpers / "ci-job-processes.sh").symlink_to(ROOT / "examples/test/docker_test/ci-job-processes.sh")
        # and the list of the providers' credentials that it takes out of the environment of the tests
        (self.tests / "live-provider-ambient-vars.txt").symlink_to(
            ROOT / "examples/test/live-provider-ambient-vars.txt")
        self.cores = self.root / "cores"
        self.cores.mkdir()
        self.tmp = self.root / "tmp"
        self.tmp.mkdir()
        (self.bin / "libqore.so").touch()
        # the modules of the qore tests: QUnit from the source of this tree (QORE_TEST_SOURCE_MODULES below)
        (self.root / "qlib").symlink_to(ROOT / "qlib")
        # The tree is an archive of the commit of its build (#6897): .git-archive-revision names it, and the stand-in
        # qore and qcc name it as the commit of their build; a tree of the qore tests names the commit of the build
        # whose qore runs them, whose qcc is next to it
        self.commit = build_commit() if qore else STAND_IN_COMMIT
        stand_in_build(self.root, self.bin, self.commit)
        # qore: prints the commit for --version, and runs the test file it is given with Python, in the same process
        self.write_script("qore", f"""\
            #!/bin/sh
            if [ "$1" = --version ]; then
                echo "  git hash: {self.commit}"
                exit 0
            fi
            for arg in "$@"; do
                case "$arg" in
                    *.qtest) exec '{sys.executable}' -B "$arg" ;;
                esac
            done
            echo "no test file in: $*" >&2
            exit 2
            """)
        # sudo: fails; with CI set, run_tests.sh sets the core file name of a macOS machine (kern.corefile, one setting
        # for the whole machine) with "sudo -n" where sudo needs no password, which must not happen here
        self.write_script("sudo", """\
            #!/bin/sh
            exit 1
            """)

    def write_script(self, name, source):
        path = self.bin / name
        path.write_text(textwrap.dedent(source))
        path.chmod(0o755)
        return path

    def add_test(self, name, source, directory="tests"):
        """Adds a test: a Python script with the given source"""
        path = self.tests / directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(textwrap.dedent(source))
        return path

    def env(self, **variables):
        env = {
            # CI: the runner does not set the machine's core pattern, which a root run outside CI would do
            "CI": "1",
            "HOME": os.environ.get("HOME", str(self.root)),
            "PATH": str(self.bin) + os.pathsep + os.environ.get("PATH", os.defpath),
            "TMPDIR": str(self.tmp),
            "QORE_BINARY": str(self.bin / "qore"),
            "LIBQORE_BINARY": str(self.bin / "libqore.so"),
            "CORE_DIR": str(self.cores),
            "TREE": str(self.root),
        }
        if self.qore:
            env.update({
                "QORE_BINARY": str(BUILD_DIR / "qore"),
                "LIBQORE_BINARY": str(LIBQORE),
                "QORE_TEST_SOURCE_MODULES": "1",
            })
        env.update(variables)
        return env

    def run_shell(self, script, timeout=120, **variables):
        """Runs a shell script in the tree; RUN_TESTS names the runner"""
        return run_in_session(["sh", "-c", script], timeout, cwd=self.root,
                              env=self.env(RUN_TESTS=str(RUN_TESTS), **variables), capture_output=True, text=True)

    def run(self, timeout=120, **variables):
        """Runs the runner in the tree; returns its result, with its output in both streams in "output\""""
        result = self.run_shell('exec sh "$RUN_TESTS"', timeout, **variables)
        result.output = result.stdout + result.stderr
        return result

    @staticmethod
    def sections(output):
        """Returns the output of each test, by the name of its file"""
        sections = {}
        for part in output.split("Running test (")[1:]:
            name = part.split("\n", 1)[0].rsplit("/", 1)[-1]
            sections[name] = part.split("*************************************", 1)[0]
        return sections

    def break_fifo(self, target=None):
        """Makes the event FIFO of the runner fail: another runner removes it between this runner's mkfifo and its
        open, as runners that shared their FIFO did; an open would then make a regular file.  With a target, the FIFO
        is replaced with a symbolic link to it, which an open would create.  The other FIFOs of the runner (those of a
        parallel run and of its trap) are made as usual."""
        real = shutil.which("mkfifo")
        replace = f"ln -s '{target}' \"$@\"" if target else ":"
        self.write_script("mkfifo", f"""\
            #!/bin/sh
            '{real}' "$@" || exit
            case "$*" in
                */events) rm -f "$@"; {replace} ;;
            esac
            """)


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
class WaitForExitTest(unittest.TestCase):
    """wait_for_exit(): what the kernel answers for a process that has ended ends the wait"""

    @unittest.skipUnless(hasattr(os, "pidfd_open"), "no pidfds")
    def test_process_that_has_ended(self):
        for number in (errno.ESRCH, errno.EINVAL):
            with self.subTest(errno.errorcode[number]):
                with unittest.mock.patch("os.pidfd_open", side_effect=OSError(number, "")) as opened, \
                        unittest.mock.patch("os.kill") as kill:
                    wait_for_exit(1)
                opened.assert_called_once_with(1)
                kill.assert_not_called()

    @unittest.skipUnless(hasattr(os, "pidfd_open"), "no pidfds")
    def test_other_errors_are_raised(self):
        with unittest.mock.patch("os.pidfd_open", side_effect=OSError(errno.EMFILE, "")):
            with self.assertRaises(OSError):
                wait_for_exit(1)


class EventFifoTest(unittest.TestCase):
    """The event FIFO of a runner is its own"""

    def test_runners_with_one_process_id_on_one_tree_have_fifos_of_their_own(self):
        # Runners in containers on one bind-mounted tree all had process ID 2, and so one FIFO, which they removed and
        # made again for each test: another runner's removal between this runner's mkfifo and its open made the open
        # create a regular file, at whose end the watchdog ended the test as having exceeded its time limit.  Here the
        # two runners are subshells of one shell, which have its process ID ($$), and they share the tree and the core
        # directory.  Each test records the FIFO it was given and whether it is one.  The runners write their output to
        # files: a runner takes a process other than itself and its ancestors that holds the output of the tests for
        # one that a test left running (Linux), and in a subshell $$ is not the runner but the shell, which holds the
        # output of this test's command.
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            record = """\
                import os
                import stat
                import sys
                fifo = os.environ["QORE_TEST_EVENT_FIFO"]
                with open(os.path.join(os.environ["TREE"], sys.argv[0].split(os.sep)[-2]), "w") as f:
                    f.write(fifo + "\\n" + str(stat.S_ISFIFO(os.stat(fifo).st_mode)) + "\\n")
                """
            tree.add_test("record.qtest", record, "a")
            tree.add_test("record.qtest", record, "b")
            result = tree.run_shell("""\
                QORE_TEST_DIRS=a; export QORE_TEST_DIRS; (. "$RUN_TESTS") > a.log 2>&1; echo "runner a: $?"
                QORE_TEST_DIRS=b; (. "$RUN_TESTS") > b.log 2>&1; echo "runner b: $?"
                """)
            output = (result.stdout + result.stderr + (tree.root / "a.log").read_text()
                      + (tree.root / "b.log").read_text())
            self.assertIn("runner a: 0", result.stdout, output)
            self.assertIn("runner b: 0", result.stdout, output)
            fifo_a, is_fifo_a = (tree.root / "a").read_text().splitlines()
            fifo_b, is_fifo_b = (tree.root / "b").read_text().splitlines()
            self.assertNotEqual(fifo_a, fifo_b, "two runners with one process ID on one tree share their event FIFO")
            for fifo, is_fifo in ((fifo_a, is_fifo_a), (fifo_b, is_fifo_b)):
                self.assertEqual("True", is_fifo, fifo)
                # in a directory of the runner's own in TMPDIR, which it removes when it ends; not in the core
                # directory, which other runners on the tree share
                directory = Path(fifo).parent
                self.assertEqual(tree.tmp, directory.parent, fifo)
                self.assertFalse(directory.exists(), fifo)
            self.assertEqual([], sorted(p.name for p in tree.cores.iterdir()),
                             "the runners leave the core directory empty")


@unittest.skipUnless(os.path.isdir("/proc/self/task"), "processes a test leaves are found through /proc (Linux)")
class SharedOutputTest(unittest.TestCase):
    """Runners that share their output (the shards of one job) are no survivors of each other's tests"""

    def test_a_runner_does_not_end_another_runner_that_shares_its_output(self):
        # A process that held the output of the tests was a survivor of the test that had just ended, unless it was
        # the runner or one of its ancestors: another runner writing to the same pipe was killed.  Runner b's test runs
        # while runner a's test ends and a looks for survivors, and only then ends.
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            b_running = tree.root / "b-running"
            b_release = tree.root / "b-release"
            os.mkfifo(b_running)
            os.mkfifo(b_release)
            # each reader reads the line written, not up to the end of the FIFO, which a read that waits when the
            # writer closes can miss on macOS (#8000)
            tree.add_test("waits.qtest", f"""\
                with open({str(b_running)!r}, "w") as f:
                    f.write("running\\n")
                open({str(b_release)!r}).readline()
                print("test b ended", flush=True)
                """, "b")
            tree.add_test("ends.qtest", f"""\
                open({str(b_running)!r}).readline()
                print("test a ended", flush=True)
                """, "a")
            # both runners write to this shell's output, a pipe
            result = tree.run_shell(f"""\
                QORE_TEST_DIRS=b sh "$RUN_TESTS" & b=$!
                QORE_TEST_DIRS=a sh "$RUN_TESTS"; echo "runner a: $?"
                echo released 1<> {str(b_release)!r}
                wait $b; echo "runner b: $?"
                """)
            output = result.stdout + result.stderr
            self.assertIn("test a ended", output)
            self.assertIn("test b ended", output)
            self.assertIn("runner a: 0", output)
            self.assertIn("runner b: 0", output)
            self.assertNotIn("left processes running", output)


class InterruptedRunnerTest(unittest.TestCase):
    """A runner ended by a signal ends the test that runs, its watchdog and the processes the test left, removes its
    files, the directory of its event FIFO among them, and ends by the signal"""

    def interrupt(self, sig, test_source="", wait=None, test_lines=(), second_signal=False, jobs=1, hold_output=False):
        """Runs a runner whose test blocks, sends the runner the signal and checks that it ends as it should

        test_source: lines of Python (a string or a list) that the test runs first, with {ready} and {alive} for the
        descriptors of the harness's pipes; second_signal: the runner is sent the signal again once it reports that
        its trap waits for the test; jobs: the number of tests the runner runs at the same time (QORE_TEST_JOBS), each
        of them a test that blocks; the signal is sent once all of them run, each line of test_lines must be in the
        output once for each test, and with a second signal every process of a run of several tests must have ended
        when the runner has; hold_output: the commands that copy the output of the test (tee) start to copy it when
        the runner has ended
        """
        if isinstance(test_source, str):
            test_source = [test_source]
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            # every process of the run inherits the write ends of these pipes, at descriptors the runner does not use
            # (it uses 4 and 5): the ready pipe carries the test's message, or is at its end if the run ends before the
            # test writes it; the alive pipe is at its end when the last process of the run has ended (the runner, its
            # watchdog, the test and what the test started)
            ready_r = alive_r = None
            write_ends = []
            runner = None
            output_hold = None
            try:
                if hold_output:
                    # open for reading and writing, so that no open of it waits
                    output_hold_path = tree.root / "output-hold"
                    os.mkfifo(output_hold_path)
                    output_hold = os.open(output_hold_path, os.O_RDWR)
                    tree.write_script("tee", f"""\
                        #!/bin/sh
                        read -r released < '{output_hold_path}'
                        exec '{shutil.which("tee")}' "$@"
                        """)
                ready_r, ready_w = os.pipe()
                alive_r, alive_w = os.pipe()
                for fd in (ready_w, alive_w):
                    write_ends.append(fcntl.fcntl(fd, fcntl.F_DUPFD, 50))
                    os.close(fd)
                ready_fd, alive_fd = write_ends
                # the test tells the harness that it runs (the runner has made its files and started its watchdog by
                # then) and blocks on a FIFO that only the harness's cleanup writes: it reads one byte of it, which the
                # cleanup writes for each test, not up to its end, which a read that waits when the writer closes can
                # miss on macOS (#8000)
                hold = tree.root / "hold"
                os.mkfifo(hold)
                for number in range(1, jobs + 1):
                    tree.add_test("blocks%d.qtest" % number, f"""\
                        # test-timeout: 600
                        import os
                        {(chr(10) + " " * 24).join(line.format(ready=ready_fd, alive=alive_fd) for line in test_source)}
                        os.write({ready_fd}, b"running\\n")
                        os.read(os.open({str(hold)!r}, os.O_RDONLY), 1)
                        """)
                env = tree.env()
                if jobs > 1:
                    env["QORE_TEST_JOBS"] = str(jobs)
                if wait is not None:
                    env["QORE_TEST_INTERRUPT_WAIT"] = str(wait)
                trap_report = None
                if second_signal:
                    # the runner reports through it that its trap waits for the test; open for reading and writing,
                    # so that the harness's wait for the report is bounded by the select below, not by an open
                    report_path = tree.root / "trap-report"
                    os.mkfifo(report_path)
                    trap_report = os.open(report_path, os.O_RDWR | os.O_NONBLOCK)
                    env["QORE_TEST_RUNNER_TRAP_REPORT"] = str(report_path)
                # the output goes to a file, so that a process left holding it cannot keep the harness waiting: the
                # alive pipe reports it
                # Append for the two tee writers, as in test_descendant_stacks.stack_runner().
                output_path = tree.root / "runner.out"
                with open(output_path, "ab") as output_file:
                    runner = start_in_session(["sh", str(RUN_TESTS)], cwd=tree.root, env=env, stdout=output_file,
                                              stderr=subprocess.STDOUT, pass_fds=tuple(write_ends))
                for fd in write_ends:
                    os.close(fd)
                write_ends = []
                started = b""
                while started.count(b"\n") < jobs:
                    readable, _, _ = select.select([ready_r], [], [], 120)
                    self.assertEqual([ready_r], readable, "the tests did not start")
                    data = os.read(ready_r, 100)
                    self.assertNotEqual(b"", data, "the run ended before the tests started")
                    started += data
                self.assertEqual(b"running\n" * jobs, started)
                self.assertEqual(1, len(list(tree.tmp.glob("qore-test-events.*"))),
                                 "the runner made its FIFO directory")
                runner.send_signal(sig)
                if second_signal:
                    # each test's shell reports it (a parallel run)
                    reports = b""
                    while reports.count(b"\n") < jobs:
                        readable, _, _ = select.select([trap_report], [], [], 60)
                        self.assertEqual([trap_report], readable, "the runner did not report that its trap waits")
                        reports += os.read(trap_report, 100)
                    self.assertEqual(b"waiting\n" * jobs, reports)
                    runner.send_signal(sig)
                runner.wait(timeout=120)
                if hold_output:
                    readable, _, _ = select.select([alive_r], [], [], 0)
                    self.assertEqual([], readable, "the output of the test was copied by another command")
                    # a line for each of the two commands, one for each output channel
                    os.write(output_hold, b"released\n" * 2)
                # The read returns when no process holds the pipe anymore; one that is left keeps it open, which the
                # time limit of the select ends as a failure.  The runner of several tests waits for every process it
                # started, so the pipe is at its end at once.  The runner of one test at a time has the commands that
                # copy the test's output (tee) read pipes that it holds open itself while the test runs: they end only
                # after the runner that a signal ends.
                readable, _, _ = select.select([alive_r], [], [], 0 if second_signal and jobs > 1 else 60)
                self.assertEqual([alive_r], readable, "a process of the run is left after signal %d" % sig)
                self.assertEqual(b"", os.read(alive_r, 1), "a process of the run is left after signal %d" % sig)
                # complete only now: the commands that copy the output of a test can write it after the runner has ended
                output = output_path.read_text()
                # the runner ends by the signal, so that its caller sees why
                self.assertEqual(-sig, runner.returncode, output)
                for line in test_lines:
                    self.assertEqual(jobs, output.count(line), output)
                if jobs > 1:
                    # the output of each test that was ended is printed
                    for number in range(1, jobs + 1):
                        self.assertIn("blocks%d.qtest" % number, output)
            finally:
                # a run that a failure left ends: the runner, and its watchdog's reader, which a runner that is killed
                # does not end
                if runner is not None:
                    end_session(runner)
                # a test that is left (after a failure) is released from its FIFO, if it waits there: a byte for each
                try:
                    hold_fd = os.open(tree.root / "hold", os.O_WRONLY | os.O_NONBLOCK)
                except OSError as e:
                    if e.errno not in (errno.ENXIO, errno.ENOENT):
                        raise
                else:
                    try:
                        os.write(hold_fd, b"x" * jobs)
                    finally:
                        os.close(hold_fd)
                for fd in write_ends + [ready_r, alive_r, output_hold, trap_report if second_signal else None]:
                    if fd is not None:
                        os.close(fd)
            self.assertEqual([], list(tree.tmp.glob("qore-test-events.*")),
                             "the runner ended by signal %d left its FIFO directory" % sig)
            self.assertEqual([], list(tree.tmp.glob("qore-run-tests.*")),
                             "the runner ended by signal %d left the directory of its parallel run" % sig)
            self.assertEqual([], sorted(p.name for p in tree.cores.iterdir()),
                             "the runner ended by signal %d left its files in the core directory" % sig)

    def test_sighup(self):
        self.interrupt(signal.SIGHUP)

    def test_sigint(self):
        self.interrupt(signal.SIGINT)

    def test_sigterm(self):
        self.interrupt(signal.SIGTERM)

    @unittest.skipUnless(HAVE_TIMEOUT, "the runner bounds its wait for the test only with a timeout command")
    def test_the_output_of_the_test_is_copied_after_the_runner_has_ended(self):
        # the runner does not wait for the commands that copy the output, which has its report that the test was killed
        self.interrupt(signal.SIGTERM, [
            "import signal",
            "terms = []",
            "signal.signal(signal.SIGTERM, lambda *args: os._exit(0) if terms else terms.append(1))",
        ], 1, ("the run is interrupted, and the test did not end within 1s: SIGKILL sent",), second_signal=True,
            hold_output=True)

    @unittest.skipUnless(HAVE_TIMEOUT, "the runner bounds its wait for the test only with a timeout command")
    def test_a_test_that_handles_the_signal_and_hangs_is_killed(self):
        # it ignores SIGTERM: the runner kills it after its wait
        self.interrupt(signal.SIGTERM, "import signal; signal.signal(signal.SIGTERM, signal.SIG_IGN)", 1,
                       ("the run is interrupted, and the test did not end within 1s: SIGKILL sent",))

    @unittest.skipUnless(HAVE_TIMEOUT, "the runner bounds its wait for the test only with a timeout command")
    def test_a_second_signal_while_the_trap_runs_is_ignored(self):
        # The second signal re-entered the trap, which started a second helper and lost the first one: that one held
        # the output until its wait ended and then signalled the test's old process ID.  The test ignores the first
        # SIGTERM and ends at a second one, which it must not get (the runner ignores the second signal): it is
        # killed after the wait, which the runner reports once, and every process of the run ends.  This proves the
        # fix only where sh is dash (Linux CI): bash defers the second signal until the trap has ended, so the trap is
        # not re-entered there with or without the fix.
        self.interrupt(signal.SIGTERM, [
            "import signal",
            "terms = []",
            "signal.signal(signal.SIGTERM, lambda *args: os._exit(0) if terms else terms.append(1))",
        ], 1, ("the run is interrupted, and the test did not end within 1s: SIGKILL sent",), second_signal=True)

    @unittest.skipUnless(os.path.isdir("/proc/self/task"), "processes a test leaves are found through /proc (Linux)")
    def test_the_processes_a_test_left_are_ended(self):
        # the test starts a process that outlives it (in a session of its own, so that no signal to the test's
        # process group reaches it), which inherits the test's mark and the harness's pipes
        self.interrupt(signal.SIGTERM, "import subprocess; subprocess.Popen(['sleep', '600'], start_new_session=True, "
                       "pass_fds=({ready}, {alive}))")

    # The processes that a test started in its own process group are ended with it, on every platform (#6835): one
    # that the signal ends, and one that ignores it, which is killed once the test has ended.  Before, only the test's
    # own process was signalled, and the processes it left were found and ended only on Linux.
    TEST_CHILDREN = ("import subprocess",
                     "subprocess.Popen(['sleep', '600'], pass_fds=({ready}, {alive}))",
                     "subprocess.Popen(['sh', '-c', 'trap \"\" HUP TERM; exec sleep 600'],"
                     " pass_fds=({ready}, {alive}))")

    def test_the_processes_of_a_test_are_ended_with_it(self):
        self.interrupt(signal.SIGTERM, list(self.TEST_CHILDREN))

    def test_the_processes_of_a_test_are_ended_with_it_in_a_parallel_run(self):
        self.interrupt(signal.SIGHUP, list(self.TEST_CHILDREN), jobs=2)

    # A parallel run (QORE_TEST_JOBS) ended by a signal ends each test that runs as a run of one test at a time does:
    # its traps were "exit", which left the tests, their watchdogs and their shells running, and the event FIFO
    # directory behind.  Its shells run in the background, where SIGINT cannot be trapped, so the runner sends them
    # SIGTERM for it.
    def test_sighup_in_a_parallel_run(self):
        self.interrupt(signal.SIGHUP, jobs=2)

    def test_sigint_in_a_parallel_run(self):
        self.interrupt(signal.SIGINT, jobs=2)

    def test_sigterm_in_a_parallel_run(self):
        self.interrupt(signal.SIGTERM, jobs=2)

    @unittest.skipUnless(HAVE_TIMEOUT, "the runner bounds its wait for the test only with a timeout command")
    def test_tests_that_handle_the_signal_and_hang_in_a_parallel_run_are_killed(self):
        self.interrupt(signal.SIGTERM, "import signal; signal.signal(signal.SIGTERM, signal.SIG_IGN)", 1,
                       ("the run is interrupted, and the test did not end within 1s: SIGKILL sent",), jobs=2)

    @unittest.skipUnless(HAVE_TIMEOUT, "the runner bounds its wait for the test only with a timeout command")
    def test_a_second_signal_while_the_trap_of_a_parallel_run_runs_is_ignored(self):
        self.interrupt(signal.SIGTERM, [
            "import signal",
            "terms = []",
            "signal.signal(signal.SIGTERM, lambda *args: os._exit(0) if terms else terms.append(1))",
        ], 1, ("the run is interrupted, and the test did not end within 1s: SIGKILL sent",), second_signal=True,
            jobs=2)

    @unittest.skipUnless(os.path.isdir("/proc/self/task"), "processes a test leaves are found through /proc (Linux)")
    def test_the_processes_the_tests_of_a_parallel_run_left_are_ended(self):
        self.interrupt(signal.SIGTERM, "import subprocess; subprocess.Popen(['sleep', '600'], start_new_session=True, "
                       "pass_fds=({ready}, {alive}))", jobs=2)


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
@unittest.skipUnless(HAVE_TIMEOUT, "the runner reads its events without a watchdog without a timeout command")
class KilledRunnerTest(unittest.TestCase):
    """A runner that the harness kills, as at the time limit of a case, leaves no process of its run (issue #6298)

    A killed runner runs no trap, so nothing tells its watchdog's reader to end, and the reader holds the write end of
    the event FIFO, so it never reads its end: it ran until its own time limit (300 s), and the test until its limit.
    """

    def test_a_killed_runner_leaves_no_process_of_its_run(self):
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            # every process of the run inherits the write ends of these pipes (see InterruptedRunnerTest.interrupt())
            ready_r = alive_r = None
            write_ends = []
            runner = None
            try:
                ready_r, ready_w = os.pipe()
                alive_r, alive_w = os.pipe()
                for fd in (ready_w, alive_w):
                    write_ends.append(fcntl.fcntl(fd, fcntl.F_DUPFD, 50))
                    os.close(fd)
                ready_fd = write_ends[0]
                hold = tree.root / "hold"
                os.mkfifo(hold)
                tree.add_test("blocks.qtest", f"""\
                    # test-timeout: 600
                    import os
                    os.write({ready_fd}, b"running\\n")
                    open({str(hold)!r}).read()
                    """)
                with open(tree.root / "runner.out", "ab") as output_file:
                    runner = start_in_session(["sh", str(RUN_TESTS)], cwd=tree.root, env=tree.env(),
                                              stdout=output_file, stderr=subprocess.STDOUT,
                                              pass_fds=tuple(write_ends))
                for fd in write_ends:
                    os.close(fd)
                write_ends = []
                # the test runs: the runner has started its watchdog's reader
                readable, _, _ = select.select([ready_r], [], [], 120)
                self.assertEqual([ready_r], readable, "the test did not start")
                self.assertEqual(b"running\n", os.read(ready_r, 100))
                # the harness ends the run, as at the time limit of a case or after a failure
                end_session(runner)
                # the pipe is at its end once no process of the run holds it; a process that is left keeps it open,
                # which the time limit of the select ends as a failure
                readable, _, _ = select.select([alive_r], [], [], 60)
                self.assertEqual([alive_r], readable, "a process of the killed run is left")
                self.assertEqual(b"", os.read(alive_r, 1), "a process of the killed run is left")
            finally:
                if runner is not None:
                    end_session(runner)
                for fd in write_ends + [ready_r, alive_r]:
                    if fd is not None:
                        os.close(fd)


# The driver of OrphanedWatchdogTest (arguments: the tree, the runner, the mode, and the seconds it waits for a report).
# It runs a runner whose test blocks, kills the runner alone with SIGKILL, as a kill by process ID does (the runner's
# trap, which stops the watchdog, does not run then), lets the test end, and then lets the time limit of the orphaned
# watchdog pass: the tree's stand-in timeout reads it from the latch.  Modes 1 and 2 need a PID namespace of the
# driver's own (Linux), where it is process 1, which the test is reparented to: it reaps the test, and a shell starts a
# process that takes the test's ID (through ns_last_pid) before the limit passes, as the watchdog subshell of a test
# of another run did (#6875).  In mode 2 that shell takes the runner's ID first, so that the process is a child of the
# runner's ID, as when another runner has taken it.  The process ignores SIGABRT, so that a watchdog that signals it
# sends it SIGKILL too.  Whatever happens, the driver releases the test and the latch when it ends.  Prints the result
# as JSON.
ORPHAN_DRIVER = r"""
import fcntl
import json
import os
import select
import signal
import subprocess
import sys

tree, runner_sh, mode, wait_secs = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
result = {"test_pid": None, "victim_pid": None, "victim_status": None, "left": False}


def read_line(fd, what):
    # Reads whole lines (a write of a pipe here is one line, and two writes may be read at once)
    line = b""
    while not line.endswith(b"\n"):
        readable, _, _ = select.select([fd], [], [], wait_secs)
        if not readable:
            raise SystemExit("timed out waiting for " + what)
        data = os.read(fd, 100)
        if not data:
            raise SystemExit("no " + what)
        line += data
    return line.decode()


def wait_for_end(fd, what):
    # Waits until no process holds the write end of the pipe or FIFO
    while True:
        readable, _, _ = select.select([fd], [], [], wait_secs)
        if not readable:
            raise SystemExit("timed out waiting for " + what)
        if not os.read(fd, 100):
            return


def children(parent):
    pids = []
    for entry in os.listdir("/proc"):
        if entry.isdigit():
            try:
                # the name of any process of the host can be cut inside of a character: it has at most 15 bytes
                with open("/proc/%s/stat" % entry, errors="replace") as f:
                    stat = f.read()
            except OSError:
                continue
            if int(stat[stat.rindex(")") + 2:].split()[1]) == parent:
                pids.append(int(entry))
    return pids


def set_next_pid(pid):
    with open("/proc/sys/kernel/ns_last_pid", "w") as f:
        f.write(str(pid - 1))


def release(name, line):
    # Writes the line to the FIFO if a process reads it
    try:
        fd = os.open(os.path.join(tree, name), os.O_WRONLY | os.O_NONBLOCK)
    except OSError:
        return
    try:
        os.write(fd, line)
    except OSError:
        pass
    finally:
        os.close(fd)


def run():
    # the test reports its process ID through the ready pipe; every process of the run inherits the write end of the
    # alive pipe, which is at its end once all of them have ended
    ready_r, ready_w = os.pipe()
    alive_r, alive_w = os.pipe()
    write_ends = []
    for fd in (ready_w, alive_w):
        write_ends.append(fcntl.fcntl(fd, fcntl.F_DUPFD, 50))
        os.close(fd)
    # only the test opens the test-alive FIFO for writing: it is at its end once the test has ended
    test_alive = os.open(os.path.join(tree, "test-alive"), os.O_RDONLY | os.O_NONBLOCK)
    with open(os.path.join(tree, "runner.out"), "ab") as out:
        runner = subprocess.Popen(["sh", runner_sh], cwd=tree, stdout=out, stderr=subprocess.STDOUT,
                                  pass_fds=tuple(write_ends))
    for fd in write_ends:
        os.close(fd)
    # the test reports its ID, and the watchdog that it has started its read (see the stand-in timeout), in either
    # order
    reports = []
    while len(reports) < 2:
        reports += read_line(ready_r, "the reports of the test and the watchdog").splitlines()
    result["test_pid"] = test_pid = int([r for r in reports if r.startswith("running ")][0].split()[1])
    test_parent = None
    if mode:
        try:
            with open("/proc/%d/stat" % test_pid) as f:
                s = f.read()
            test_parent = int(s[s.rindex(")") + 2:].split()[1])
        except OSError:
            test_parent = test_pid
    exclude_child = test_parent if (test_parent and test_parent != runner.pid) else test_pid
    watchdogs = [pid for pid in children(runner.pid) if pid != exclude_child] if mode else []
    # the runner is killed alone: its watchdog runs on, orphaned; the per-test helper ends the test on shell death
    # (PDEATHSIG/kqueue), so release() opens "hold" non-blocking instead of blocking when the reader has already exited
    os.kill(runner.pid, signal.SIGKILL)
    runner.wait()
    release("hold", b"end\n")
    fl = fcntl.fcntl(test_alive, fcntl.F_GETFL)
    fcntl.fcntl(test_alive, fcntl.F_SETFL, fl & ~os.O_NONBLOCK)
    wait_for_end(test_alive, "the end of the test")
    shell = None
    if mode:
        # reap the test (or its per-test helper) once adopted by PID 1 so test_pid is free
        reap_target = exclude_child
        try:
            os.waitpid(reap_target, 0)
        except ChildProcessError:
            pass
        while os.path.exists("/proc/%d" % test_pid):
            try:
                p, _ = os.waitpid(-1, os.WNOHANG)
            except ChildProcessError:
                break
            if p == 0:
                break
            if p in watchdogs:
                watchdogs.remove(p)
        # the shell waits for "go" (its input), starts the process, which reports its ID (the shell's error output),
        # and reports how the process ended (its output)
        go_r, go_w = os.pipe()
        status_r, status_w = os.pipe()
        report_r, report_w = os.pipe()
        if mode == 2:
            set_next_pid(runner.pid)
        victim = ("import os, signal; signal.signal(signal.SIGABRT, signal.SIG_IGN); "
                  "os.write(2, ('ready %d\\n' % os.getpid()).encode()); signal.pause()")
        shell = subprocess.Popen(["sh", "-c", 'read go; "$0" -c "$1" & v=$!; wait $v; echo "status $?"',
                                  sys.executable, victim], stdin=go_r, stdout=status_w, stderr=report_w)
        for fd in (go_r, status_w, report_w):
            os.close(fd)
        result["shell_pid"] = shell.pid
        result["runner_pid"] = runner.pid
        set_next_pid(test_pid)
        os.write(go_w, b"go\n")
        os.close(go_w)
        result["victim_pid"] = victim_pid = int(read_line(report_r, "the report of the process").split()[1])
    # the watchdog's time limit passes
    with open(os.path.join(tree, "limit-latch"), "w") as f:
        f.write("limit\n")
    if mode:
        # until the watchdog ends (the shell ends after the process)
        while watchdogs:
            pid, _ = os.waitpid(-1, 0)
            if pid in watchdogs:
                watchdogs.remove(pid)
        # a process that the watchdog has sent SIGKILL may not have ended yet: SIGTERM ends one that is alive, and one
        # that has been sent SIGKILL ends by that (the kernel sets its exit status when the signal is sent)
        try:
            os.kill(victim_pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        result["victim_status"] = int(read_line(status_r, "the status of the process").split()[1])
        shell.wait()
    # every process of the run ends
    readable, _, _ = select.select([alive_r], [], [], wait_secs)
    result["left"] = not readable or os.read(alive_r, 1) != b""


try:
    run()
finally:
    # a case that fails leaves nothing waiting: the test and the watchdog's stand-in timeout are released
    release("hold", b"end\n")
    release("limit-latch", b"limit\n")
    with open(os.path.join(tree, "runner.out")) as f:
        result["output"] = f.read()
    print(json.dumps(result))
"""


def can_reuse_process_ids():
    """Returns True if a process of the harness can choose the ID of the next process (ns_last_pid, as process 1 of a
    PID namespace of its own in a user namespace of its own)"""
    if not shutil.which("unshare") or not os.path.isdir("/proc/self/task"):
        return False
    try:
        result = subprocess.run(["unshare", "-Urpf", "--mount-proc", "sh", "-c",
                                 "echo 100 > /proc/sys/kernel/ns_last_pid && sh -c 'echo $$'"],
                                capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired):
        return False
    return result.returncode == 0 and result.stdout.strip() == "101"


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
class OrphanedWatchdogTest(unittest.TestCase):
    """The watchdog of a runner that has been killed signals only the test, never a process that has taken its ID

    A runner killed with SIGKILL (a kill by process ID) does not stop its watchdog, which, at the test's time limit,
    sent SIGABRT and SIGKILL to the test's process ID, though the test had ended long before: the process that had
    taken the ID by then was killed, such as the watchdog subshell of a test of another run (#6875: it was reported as
    "Killed: 9", and its run as a watchdog error with exit code 137).
    """

    TEST = """\
        # test-timeout: 600
        import os
        alive = open(os.path.join(os.environ["TREE"], "test-alive"), "w")
        os.write(50, ("running %d\\n" % os.getpid()).encode())
        open(os.path.join(os.environ["TREE"], "hold")).readline()
        """

    def run_orphan(self, mode, test=TEST, wait=120):
        """Runs the driver in a session of its own, and returns its exit code and its result; every process of the
        session has ended then, whatever the driver did (see end_session())"""
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            for name in ("hold", "test-alive", "limit-latch"):
                os.mkfifo(tree.root / name)
            real_timeout = shutil.which("timeout") or shutil.which("gtimeout")
            # the watchdog's read of its event FIFO until the test's limit (600 s) reports that it has started (Python
            # writes it: dash has no redirections of descriptors above 9) and ends when the case writes to the latch,
            # and its wait for the test to end after SIGABRT (60 s) ends at once; anything else is timed as usual
            tree.write_script("timeout", f"""\
                #!/bin/sh
                case "$1 $2 $3" in
                    "600 sh -c")
                        '{sys.executable}' -c 'import os; os.write(50, b"watching\\n")'
                        read -r line < "$TREE/limit-latch"
                        exit 124
                        ;;
                    "60 sh -c")
                        exit 124
                        ;;
                esac
                exec '{real_timeout}' "$@"
                """)
            tree.add_test("ends.qtest", test)
            driver = tree.root / "driver.py"
            driver.write_text(ORPHAN_DRIVER)
            command = [sys.executable, "-B", str(driver), str(tree.root), str(RUN_TESTS), str(mode), str(wait)]
            if mode:
                command[:0] = ["unshare", "-Urpf", "--mount-proc"]
            process = start_in_session(command, cwd=tree.root, env=tree.env(), stdout=subprocess.PIPE,
                                       stderr=subprocess.PIPE, text=True)
            try:
                stdout, stderr = process.communicate(timeout=300)
            finally:
                end_session(process)
            self.assertEqual([], session_processes(process.pid), "a process of the case is left")
            result = json.loads(stdout) if stdout.strip() else {"output": ""}
            result["driver"] = stdout + stderr
            return process.returncode, result

    def run_and_check(self, mode):
        rc, result = self.run_orphan(mode)
        self.assertEqual(0, rc, result["driver"])
        return result

    def assert_nothing_sent(self, result):
        output = result["output"]
        self.assertNotRegex(output, r"SIG[A-Z0-9]+ sent")
        self.assertIn("is no longer the test: nothing is sent to it", output)
        self.assertFalse(result["left"], "a process of the run is left: " + output)

    def test_an_orphaned_watchdog_does_not_signal_a_test_that_has_ended(self):
        self.assert_nothing_sent(self.run_and_check(0))

    def test_a_failing_case_leaves_no_process(self):
        # the test ends without reporting, so the driver fails: the runner, its watchdog and its stand-in timeout,
        # which waits for the latch, are ended all the same
        rc, result = self.run_orphan(0, test="# test-timeout: 600\n", wait=5)
        self.assertNotEqual(0, rc, result["driver"])
        self.assertIn("timed out waiting for the reports of the test and the watchdog", result["driver"])

    def assert_process_not_signalled(self, result):
        self.assertEqual(result["test_pid"], result["victim_pid"],
                         "the process did not get the test's ID: the case cannot check anything")
        # 143: the case's own SIGTERM ended it
        self.assertEqual(143, result["victim_status"], "the watchdog signalled the process that took the test's ID: "
                         + result["output"])
        self.assert_nothing_sent(result)

    @unittest.skipUnless(can_reuse_process_ids(), "a process ID is chosen through ns_last_pid in a PID namespace of "
                         "its own (Linux, unshare, user namespaces)")
    def test_an_orphaned_watchdog_does_not_kill_a_process_that_took_the_test_s_id(self):
        self.assert_process_not_signalled(self.run_and_check(1))

    @unittest.skipUnless(can_reuse_process_ids(), "a process ID is chosen through ns_last_pid in a PID namespace of "
                         "its own (Linux, unshare, user namespaces)")
    def test_an_orphaned_watchdog_does_not_kill_a_child_of_a_shell_that_took_the_runner_s_id(self):
        # the process is the child of the runner's process ID, as when another runner has taken it, so a check of the
        # test's parent alone passes
        result = self.run_and_check(2)
        self.assertEqual(result["runner_pid"], result["shell_pid"],
                         "the shell did not get the runner's ID: the case cannot check anything")
        self.assert_process_not_signalled(result)


class FailedFifoTest(unittest.TestCase):
    """A watchdog whose event FIFO fails reports it; it does not take it for the time limit"""

    def test_a_fifo_that_is_gone_when_opened_is_a_watchdog_error_and_not_a_timeout(self):
        # The open made a regular file, whose read ended at once, and the watchdog took that for the time limit: it
        # reported the test as having exceeded its 600 s limit and sent it SIGUSR1 at once.  Now the runner sees that
        # the FIFO is gone before it opens it, reports it, and runs the test with the timeout command instead.
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            tree.break_fifo()
            tree.add_test("passes.qtest", """\
                # test-timeout: 60
                import time
                print("test started", flush=True)
                time.sleep(2)
                print("test ran to its end", flush=True)
                """)
            result = tree.run()
            self.assertIn("test ran to its end", result.output)
            self.assertIn("WATCHDOG ERROR: the watchdog's event FIFO", result.output)
            self.assertIn("was removed after it was made, before it was opened: the test is run with a plain time"
                          " limit", result.output)
            self.assertNotIn("TIMEOUT", result.output)
            self.assertNotIn("exceeded", result.output)
            # the test passed, but the run fails as a harness error
            self.assertRegex(result.output, r"Passed 1 out of +1 tests\. 0 tests failed\.")
            self.assertIn("Harness errors: the watchdog of 1 tests failed", result.output)
            self.assertIn("TESTING RESULT: Failure.", result.output)
            self.assertEqual(1, result.returncode, result.output)

    def test_a_test_is_still_ended_at_its_limit_when_the_fifo_has_failed(self):
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            tree.break_fifo()
            # the test blocks on a FIFO that nothing writes, so it can only end by its time limit; that the limit is
            # kept, not cut short, is shown by the time the run took (no earlier end is possible), not by a margin
            hold = tree.root / "hold"
            os.mkfifo(hold)
            tree.add_test("hangs.qtest", f"""\
                # test-timeout: 3
                print("test started", flush=True)
                open({str(hold)!r}).read()
                """)
            # a second test runs after it as usual
            tree.add_test("passes.qtest", """\
                print("second test ran", flush=True)
                """)
            start = time.monotonic()
            result = tree.run()
            elapsed = time.monotonic() - start
            self.assertIn("WATCHDOG ERROR: the watchdog's event FIFO", result.output)
            self.assertIn("test started", result.output)
            self.assertGreaterEqual(elapsed, 3, "the test was ended before its limit: " + result.output)
            self.assertIn("timeout command returned status", result.output)
            self.assertIn("limit 3s; expiry unconfirmed", result.output)
            self.assertIn("second test ran", result.output)
            self.assertRegex(result.output, r"Passed 1 out of +2 tests\. 1 tests failed\.")
            self.assertIn("Harness errors: the watchdog of 2 tests failed", result.output)
            self.assertEqual(2, result.returncode, result.output)

    def test_a_watchdog_error_in_a_parallel_run_fails_the_run(self):
        # each test of a parallel run runs in a shell of its own, which counted the watchdog's error only there: the
        # run passed
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            tree.break_fifo()
            for name in ("a.qtest", "b.qtest"):
                tree.add_test(name, f"""\
                    # test-timeout: 60
                    print("test {name} ran to its end", flush=True)
                    """)
            result = tree.run(QORE_TEST_JOBS="2")
            self.assertIn("2 at a time", result.output)
            self.assertEqual(2, result.output.count("WATCHDOG ERROR: the watchdog's event FIFO"), result.output)
            self.assertIn("test a.qtest ran to its end", result.output)
            self.assertIn("test b.qtest ran to its end", result.output)
            self.assertRegex(result.output, r"Passed 2 out of +2 tests\. 0 tests failed\.")
            self.assertIn("Harness errors: the watchdog of 2 tests failed (WATCHDOG ERROR in their output):\n"
                          "./examples/test/tests/a.qtest\n./examples/test/tests/b.qtest\n", result.output)
            self.assertIn("TESTING RESULT: Failure.", result.output)
            self.assertEqual(2, result.returncode, result.output)

    def test_the_open_of_the_fifo_never_makes_a_file(self):
        # A read-write redirection creates the file it opens when it is missing: an open of the FIFO's name after the
        # FIFO had gone made a regular file there.  Here the FIFO is replaced with a symbolic link to a file that does
        # not exist, which such an open would create; the runner sees that the name is no longer a FIFO and does not
        # open it (qore#7931).
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            target = tree.root / "made-by-the-open"
            tree.break_fifo(target)
            tree.add_test("passes.qtest", """\
                # test-timeout: 60
                print("test ran to its end", flush=True)
                """)
            result = tree.run()
            self.assertFalse(target.exists(), "the open of the event FIFO made a file: " + result.output)
            self.assertIn("test ran to its end", result.output)
            self.assertIn("was removed after it was made, before it was opened: the test is run with a plain time"
                          " limit", result.output)
            self.assertIn("Harness errors: the watchdog of 1 tests failed", result.output)
            self.assertEqual(1, result.returncode, result.output)
            # the symbolic link went with the runner's directory of events
            self.assertEqual([], list(tree.tmp.glob("qore-test-events.*")), result.output)


def runner_function(name):
    """Returns the source of a function of the runner tested"""
    match = re.search(r"^" + name + r"\(\) \{\n.*?^\}\n", RUN_TESTS.read_text(), re.S | re.M)
    if match is None:
        raise AssertionError(f"{name}() is not in {RUN_TESTS}")
    return match.group(0)


class RunnerDescendantsTest(unittest.TestCase):
    """The processes that descend from a runner are found even when a process ends during the scan"""

    def test_a_process_that_ends_during_the_scan_is_skipped(self):
        # awk read the status files as its input files and ended at the first one that was gone, and printed nothing,
        # which disabled the rule that finds the processes that hold the output of the tests.  A /proc of its own
        # (QORE_TEST_PROC) has a process whose status file is gone, as when it ends between the glob and the read.
        with tempfile.TemporaryDirectory(prefix="qore-runner-proc-") as directory:
            proc = Path(directory)
            for pid, ppid in ((100, 1), (101, 100), (103, 101), (104, 1)):
                (proc / str(pid)).mkdir()
                (proc / str(pid) / "status").write_text(f"Name:\tp{pid}\nPPid:\t{ppid}\n")
            (proc / "102").mkdir()
            (proc / "102" / "status").symlink_to(proc / "gone")
            result = run_in_session(["sh", "-c", runner_function("runner_descendants") + "runner_descendants 100"],
                                    60, env=dict(os.environ, QORE_TEST_PROC=str(proc)), capture_output=True,
                                    text=True)
            self.assertEqual(["101", "103"], sorted(result.stdout.split()), result.stdout + result.stderr)


def watchdog_functions():
    """Returns the source of read_test_event() and run_with_watchdog() in the runner tested, with the functions that
    run_with_watchdog() calls to start and end the test's process group (#6835), where the runner has them; without
    TEST_GROUP_TOOL set, the test runs in the shell's own group"""
    source = RUN_TESTS.read_text()
    functions = []
    names = ["read_test_event", "run_with_watchdog"]
    # the check of the FIFO's descriptor (#7931), where the runner has it
    if re.search(r"^event_fd_is_fifo\(\) \{", source, re.M):
        names[:0] = ["event_fd_is_fifo"]
    # the watchdog prints the native call stacks of the test's other processes (#6888), with the functions that the
    # runner has of these
    names[:0] = [name for name in ("capture_descendant_stacks", "test_stack_processes", "process_command_line",
                                   "process_ended", "runs_stack_tool", "stack_attach_refused", "stack_attach_failed",
                                   "test_stack_process_check", "runs_stack_helper")
                 if re.search(r"^" + name + r"\(\) \{", source, re.M)]
    if re.search(r"^exec_in_test_group\(\) \{", source, re.M):
        names[:0] = ["exec_in_test_group", "end_test_group"]
    if re.search(r"^resolve_real_test_pid\(\) \{", source, re.M):
        names[:0] = ["resolve_real_test_pid"]
    # the watchdog signals only the test (#6875)
    if re.search(r"^test_is_shell_child\(\) \{", source, re.M):
        names[:0] = ["test_is_shell_child"]
    if re.search(r"^test_has_mark\(\) \{", source, re.M):
        names[:0] = ["test_has_mark"]
    for name in names:
        match = re.search(r"^" + name + r"\(\) \{\n.*?^\}\n", source, re.S | re.M)
        if match is None:
            raise AssertionError(f"{name}() is not in {RUN_TESTS}")
        functions.append(match.group(0))
    return "".join(functions)


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
class WatchdogReadTest(unittest.TestCase):
    """A read of the event FIFO that ends without an event, before the time limit, is a watchdog error

    It cannot happen once the runner has made sure that its descriptor is the FIFO (see FailedFifoTest), so these
    cases run the watchdog's functions from run_tests.sh, as the reproduction of the race did, with a read_test_event()
    of their own.
    """

    def run_watchdog(self, read_test_event, command, limit=30, signals_enabled=1):
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            timeout = "timeout" if shutil.which("timeout") else "gtimeout"
            script = textwrap.dedent(f"""\
                TIMEOUT_CMD={timeout}
                TIMEOUT_SIGNAL_OPTS=""
                TEST_STACK_DUMP_WAIT=30
                TEST_TIMEOUT_SIGNAL=ABRT
                TEST_SIGNALS_ENABLED={signals_enabled}
                TEST_EVENT_FIFO="$PWD/events"
                RUNNER_SHELL_PID=$$
                TEST_EVENT_DIR="$PWD"
                TEST_PROCESS_MARK=watchdog-read-test.$$
                """) + watchdog_functions() + textwrap.dedent(read_test_event) + textwrap.dedent(f"""\
                run_with_watchdog {limit} {command}
                echo "run_with_watchdog: $? WATCHDOG_TEST_EXIT=$WATCHDOG_TEST_EXIT" \\
                    "WATCHDOG_TIMED_OUT=$WATCHDOG_TIMED_OUT WATCHDOG_ERROR=$WATCHDOG_ERROR"
                """)
            result = run_in_session(["sh", "-c", script], 120, cwd=directory, capture_output=True, text=True)
            result.output = result.stdout + result.stderr
            return result

    def test_a_read_that_ends_before_the_limit_is_a_watchdog_error_and_the_test_is_not_ended(self):
        # a read of a file that ends, and a read that fails
        for name, read in (("end of file", "echo eof"), ("failed read", "return 2")):
            with self.subTest(read=name):
                result = self.run_watchdog(f"""\
                    read_test_event() {{
                        {read}
                    }}
                    """, "sh -c 'sleep 2; echo test ran to its end'")
                self.assertIn("WATCHDOG ERROR: the watchdog's read of its event FIFO ended without an event",
                              result.output)
                self.assertIn("test ran to its end", result.output)
                self.assertNotIn("exceeded", result.output)
                self.assertIn("run_with_watchdog: 0 WATCHDOG_TEST_EXIT=0 WATCHDOG_TIMED_OUT=0 WATCHDOG_ERROR=1",
                              result.output)

    def test_a_read_that_fails_after_the_limit_does_not_leave_the_test_running(self):
        # the time limit passes once the test ignores SIGUSR1 (it reports that through a FIFO of its own), then the read
        # for the call stacks fails: the test is ended at once, without waiting for the call stacks or for it to end
        result = self.run_watchdog("""\
            mkfifo ready
            read_test_event() {
                if [ ! -e limit-passed ]; then
                    : > limit-passed
                    read line < ready
                    return 124
                fi
                echo eof
            }
            """, f"'{sys.executable}' -c 'import signal, time; signal.signal(signal.SIGUSR1, signal.SIG_IGN); "
               "open(\"ready\", \"w\").write(\"ready\\n\"); time.sleep(60); print(\"test ran to its end\")'")
        self.assertIn("the test exceeded its 30s limit", result.output)
        self.assertIn("WATCHDOG ERROR: the watchdog's read of its event FIFO ended without an event", result.output)
        self.assertNotIn("test ran to its end", result.output)
        # every function that the watchdog calls is there ("sh: 1: capture_descendant_stacks: not found")
        self.assertNotRegex(result.output, r"(?m)(: not found|command not found)$")
        # the failed read makes the watchdog send SIGKILL right after the timeout signal, so the test ends with
        # whichever arrives first: SIGABRT (134) or, when its core dump has not finished, SIGKILL (137); either way it
        # does not run to its end
        self.assertRegex(result.output, r"run_with_watchdog: 124 WATCHDOG_TEST_EXIT=13[47] WATCHDOG_TIMED_OUT=1 "
                                        r"WATCHDOG_ERROR=1")


@unittest.skipUnless(os.path.isdir("/proc/self"), "the names of processes are read from /proc")
class SessionProcessesTest(unittest.TestCase):
    def test_a_name_cut_within_a_character(self):
        # Linux keeps 15 bytes of a name, here the first byte of a two-byte character is the last one
        process = start_in_session([sys.executable, "-I", "-S", "-c",
            "import sys; open('/proc/self/comm', 'wb').write(b'12345678901234\\xc3\\xa4'); print('named', flush=True); "
            "sys.stdin.read()"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            self.assertEqual(b"named\n", process.stdout.readline())
            with open(f"/proc/{process.pid}/comm", "rb") as f:
                self.assertEqual(b"12345678901234\xc3\n", f.read())
            self.assertEqual([process.pid], session_processes(process.pid))
        finally:
            process.stdin.close()
            process.stdout.close()
            process.wait(timeout=60)


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
class EventFdCheckTest(unittest.TestCase):
    """The runner checks that descriptor 4 is the event FIFO by the descriptor itself, not by the name /dev/fd/4

    On macOS, stat() of /dev/fd/<n> can describe descriptor <n> of another process that looks up the same name at the
    same time: with the tests of two parallel runs starting beside each other, the check of /dev/fd/4 said that the
    FIFO the runner had just opened was not a FIFO, and the run failed with a WATCHDOG ERROR for a test that passed
    (qore#7931).  These cases run the watchdog's functions from run_tests.sh in bash, whose "[" is replaced with a
    function that answers for /dev/fd/4 as that stat() did: for another process's descriptor 4, a regular file (dash,
    the sh of Debian and Ubuntu, does not take "[" as the name of a function).

    The function is defined before bash enters POSIX mode, as the run_tests.sh functions run in it: bash before 5.3
    (5.2 of Ubuntu 24.04, 3.2 of macOS) refuses a function named "[" in POSIX mode ("`[': not a valid identifier"),
    and calls one defined before.  As bash then starts outside POSIX mode, where "bash -c" sources the file that
    BASH_ENV names, it runs without BASH_ENV.
    """

    # the stand-in for "[", given the regular file that it describes for /dev/fd/4; then POSIX mode
    STAND_IN = """\
        [() {{
            if command [ "$#" -eq 3 ] && command [ "$2" = /dev/fd/4 ]; then
                command [ "$1" '{other}' ]
                return
            fi
            command [ "$@"
        }}
        set -o posix
        """

    def bash(self):
        bash = shutil.which("bash")
        if bash is None:
            self.skipTest("no bash, whose \"[\" can be replaced")
        return bash

    @staticmethod
    def bash_env():
        """the environment of the bash runs: without BASH_ENV, whose file bash -c would source before the script"""
        env = dict(os.environ)
        env.pop("BASH_ENV", None)
        return env

    def run_watchdog(self, command, limit=30):
        bash = self.bash()
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            other = Path(directory) / "descriptor-4-of-another-process"
            other.write_text("")
            stand_in = textwrap.dedent(self.STAND_IN.format(other=other))
            # the stand-in answers as it should: a descriptor 4 that is a FIFO is shown as a regular file
            check = run_in_session([bash, "-c", stand_in + 'mkfifo check; exec 4<>check; '
                                    '[ -e /dev/fd/4 ] && ! [ -p /dev/fd/4 ] && [ -p check ] && shopt -qo posix && '
                                    'echo stand-in'],
                                   60, cwd=directory, env=self.bash_env(), capture_output=True, text=True)
            self.assertEqual("stand-in\n", check.stdout, check.stderr)
            timeout = "timeout" if shutil.which("timeout") else "gtimeout"
            script = stand_in + textwrap.dedent(f"""\
                TIMEOUT_CMD={timeout}
                TIMEOUT_SIGNAL_OPTS=""
                TEST_STACK_DUMP_WAIT=30
                TEST_TIMEOUT_SIGNAL=ABRT
                TEST_SIGNALS_ENABLED=1
                TEST_EVENT_FIFO="$PWD/events"
                RUNNER_SHELL_PID=$$
                TEST_EVENT_DIR="$PWD"
                TEST_PROCESS_MARK=event-fd-check-test.$$
                watchdog_message() {{
                    echo "$@"
                }}
                """) + watchdog_functions() + textwrap.dedent(f"""\
                run_with_watchdog {limit} {command}
                echo "run_with_watchdog: $? WATCHDOG_TEST_EXIT=$WATCHDOG_TEST_EXIT" \\
                    "WATCHDOG_TIMED_OUT=$WATCHDOG_TIMED_OUT WATCHDOG_ERROR=$WATCHDOG_ERROR"
                """)
            result = run_in_session([bash, "-c", script], 120, cwd=directory, env=self.bash_env(),
                                    capture_output=True, text=True)
            result.output = result.stdout + result.stderr
            return result

    def test_bash_env_of_the_caller_is_not_sourced(self):
        # a BASH_ENV file of the caller would run before the stand-in and the watchdog functions; this one says so
        with tempfile.TemporaryDirectory(prefix="qore-runner-bash-env-") as directory:
            bash_env = Path(directory) / "bash-env"
            bash_env.write_text('echo "BASH_ENV was sourced"\n')
            saved = os.environ.get("BASH_ENV")
            os.environ["BASH_ENV"] = str(bash_env)
            try:
                result = self.run_watchdog("sh -c 'echo test ran to its end'")
            finally:
                if saved is None:
                    del os.environ["BASH_ENV"]
                else:
                    os.environ["BASH_ENV"] = saved
        self.assertNotIn("BASH_ENV was sourced", result.output)
        self.assertIn("run_with_watchdog: 0 WATCHDOG_TEST_EXIT=0 WATCHDOG_TIMED_OUT=0 WATCHDOG_ERROR=0", result.output)

    def test_a_fifo_that_stat_of_dev_fd_does_not_show_is_still_the_fifo(self):
        result = self.run_watchdog("sh -c 'echo test ran to its end'")
        self.assertIn("test ran to its end", result.output)
        self.assertNotIn("WATCHDOG ERROR", result.output)
        self.assertIn("run_with_watchdog: 0 WATCHDOG_TEST_EXIT=0 WATCHDOG_TIMED_OUT=0 WATCHDOG_ERROR=0", result.output)

    def test_the_watchdog_still_reads_the_test_s_events(self):
        # the line that the check writes and reads back is not an event, and the test's own events still reach the
        # watchdog: it sends SIGUSR1 to a test that reported its handler, and ends it once it has printed its stacks
        result = self.run_watchdog(f"'{sys.executable}' -c '{EVENT_REPORTING_TEST}'", limit=2)
        self.assertNotIn("WATCHDOG ERROR", result.output)
        self.assertIn("test hangs", result.output)
        self.assertIn("SIGUSR1 sent for the call stacks of its threads", result.output)
        self.assertIn("call stacks printed", result.output)
        self.assertRegex(result.output, r"run_with_watchdog: 124 WATCHDOG_TEST_EXIT=\d+ WATCHDOG_TIMED_OUT=1 "
                                        r"WATCHDOG_ERROR=0")

    def test_the_check_tells_a_fifo_from_other_files_without_waiting(self):
        # event_fd_is_fifo() itself, in sh: a FIFO passes, also with a line that a process left by an earlier test
        # wrote before the check; a regular file (empty, or holding lines after the one it writes), /dev/null and a
        # closed descriptor fail, at once (each case has a time limit of its own)
        check = "TEST_PROCESS_MARK=unit.1\n" + runner_function("event_fd_is_fifo")
        cases = (
            ("fifo", "mkfifo f; exec 4<>f", 0),
            ("fifo with an earlier event", "mkfifo f; exec 4<>f; echo 'handler 1' >&4", 0),
            ("regular file", "exec 4<>regular", 1),
            ("regular file with lines", "printf 'handler 1\\nhandler 2\\nfifo-check\\nhandler 3\\n' > lines; "
                                        "exec 4<>lines", 1),
            ("/dev/null", "exec 4<>/dev/null", 1),
            ("closed descriptor", "exec 4>&-", 1),
        )
        for name, setup, expected in cases:
            with self.subTest(descriptor=name), \
                    tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
                result = run_in_session(["sh", "-c", check + setup + '\nevent_fd_is_fifo; echo "rc=$?"'], 30,
                                        cwd=directory, capture_output=True, text=True)
                self.assertEqual(f"rc={expected}", result.stdout.strip(), result.stderr)


# A test that reports its SIGUSR1 handler through the event FIFO and hangs; the handler prints its call stacks and
# reports "dumped"
EVENT_REPORTING_TEST = """\
import os, signal, time
def report(event):
    fd = os.open(os.environ["QORE_TEST_EVENT_FIFO"], os.O_WRONLY | os.O_NONBLOCK)
    os.write(fd, (event + "\\n").encode())
    os.close(fd)
def stacks(sig, frame):
    print("call stacks printed", flush=True)
    report("dumped")
signal.signal(signal.SIGUSR1, stacks)
report("handler %d" % os.getpid())
print("test hangs", flush=True)
time.sleep(600)
"""


# A test that hangs until it is ended; it reports through the event FIFO and handles SIGUSR1 as its parameters say:
# REPORT is the process ID it reports as having the handler ("" for none, "self" for its own), HANDLE is "handler"
# (prints "call stacks printed" and reports "dumped"), "ignore" or "default", and MASKS is a list of the
# (SigBlk, SigCgt) masks of its threads in a /proc tree of its own (QORE_TEST_PROC), made before it reports
HANGING_TEST = """\
    # test-timeout: 3
    import os
    import signal
    import time
    REPORT = {report!r}
    HANDLE = {handle!r}
    MASKS = {masks!r}
    fifo = os.environ["QORE_TEST_EVENT_FIFO"]

    def report(event):
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, (event + "\\n").encode())
        os.close(fd)

    def stacks(sig, frame):
        print("call stacks printed", flush=True)
        report("dumped")

    if HANDLE == "handler":
        signal.signal(signal.SIGUSR1, stacks)
    elif HANDLE == "ignore":
        signal.signal(signal.SIGUSR1, signal.SIG_IGN)
    if MASKS is not None:
        task = os.path.join(os.environ["QORE_TEST_PROC"], str(os.getpid()), "task")
        os.makedirs(task)
        for i, (blocked, caught) in enumerate(MASKS):
            os.makedirs(os.path.join(task, str(i + 1)))
            with open(os.path.join(task, str(i + 1), "status"), "w") as f:
                f.write("Name:\\tpython\\nSigQ:\\t0/1000\\nSigPnd:\\t0000000000000000\\nShdPnd:\\t0000000000000000\\n"
                        "SigBlk:\\t%s\\nSigIgn:\\t0000000000000000\\nSigCgt:\\t%s\\n" % (blocked, caught))
    if REPORT:
        report("handler %d" % (os.getpid() if REPORT == "self" else int(REPORT)))
    print("test hangs", flush=True)
    while True:
        time.sleep(600)
"""

# the masks of a thread that blocks or catches SIGUSR1, and of one that does neither
USR1 = format(1 << (signal.SIGUSR1 - 1), "016x")
NONE = "0" * 16


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
class SignalTest(unittest.TestCase):
    """A test that exceeds its time limit is sent SIGUSR1 only when the signal cannot end it; otherwise it is aborted
    at once (SIGABRT), so that it dumps core

    SIGUSR1 ended a test that did not handle it, with no core dump and no call stacks, as one that hung before QUnit had
    installed its handler.
    """

    def run_tests(self, tests, proc=None, awk_without_math=False, **variables):
        """Runs the given tests ({file: (report, handle, masks)}); returns the output of each test and the result

        With awk_without_math, the runner's awk is a stand-in for a BusyBox awk built without math support (as Ubuntu's
        busybox package): it rejects a program that uses the "^" operator, with BusyBox's error, and runs the system's
        awk otherwise.
        """
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory)
            if awk_without_math:
                real = shutil.which("awk")
                self.assertIsNotNone(real, "no awk in PATH")
                tree.write_script("awk", f"""\
                    #!/bin/sh
                    for arg in "$@"; do
                        case "$arg" in
                            *" ^ "*)
                                echo "awk: cmd. line:1: Math support is not compiled in" >&2
                                exit 1
                                ;;
                        esac
                    done
                    exec '{real}' "$@"
                    """)
            for name, (report, handle, masks) in tests.items():
                tree.add_test(name, HANGING_TEST.format(report=report, handle=handle, masks=masks))
            if proc is not None:
                # a /proc tree of the tests' own: empty, so the thread masks of no process can be read, unless a test
                # makes its own
                (tree.root / "proc").mkdir()
                variables["QORE_TEST_PROC"] = str(tree.root / "proc")
            variables.setdefault("QORE_TEST_STACK_DUMP_WAIT", "60")
            result = tree.run(**variables)
            sections = RunnerTree.sections(result.output)
            self.assertEqual(sorted(tests), sorted(sections), result.output)
            return sections, result

    def assert_usr1(self, output, stacks=True):
        self.assertIn("the test exceeded its 3s limit: SIGUSR1 sent for the call stacks of its threads", output)
        if stacks:
            self.assertIn("call stacks printed", output)
        self.assertIn("TIMEOUT: test exceeded 3s limit (it was ended by signal 6)", output)

    def assert_aborted_at_once(self, output):
        self.assertIn("test hangs", output)
        self.assertIn("the test exceeded its 3s limit: SIGABRT sent at once, as it does not handle SIGUSR1", output)
        self.assertNotIn("SIGUSR1 sent", output)
        self.assertIn("TIMEOUT: test exceeded 3s limit (it was ended by signal 6)", output)

    def test_a_test_without_a_handler_is_aborted_at_once(self):
        # with the thread masks of /proc where it exists (Linux), and without them, where QUnit's report decides
        for proc in (None, "empty"):
            with self.subTest(proc=proc):
                sections, result = self.run_tests({"hangs.qtest": ("", "default", None)}, proc=proc)
                self.assert_aborted_at_once(sections["hangs.qtest"])
                self.assertEqual(1, result.returncode, result.output)

    def test_a_test_with_a_handler_is_sent_sigusr1_and_prints_its_call_stacks(self):
        # it reports its handler, and catches the signal (/proc/<pid>/task/*/status on Linux); the call stacks are
        # printed, the test is aborted when it reports them, without waiting for QORE_TEST_STACK_DUMP_WAIT
        for proc in (None, "empty"):
            with self.subTest(proc=proc):
                sections, result = self.run_tests({"handler.qtest": ("self", "handler", None)}, proc=proc)
                self.assert_usr1(sections["handler.qtest"])

    def test_the_report_of_the_test_s_own_process_decides(self):
        # a Qore handler does not show in the signal masks of the threads: Qore's signal thread waits for the signal
        # with sigwait(), and Linux shows it as unblocked in that thread meanwhile
        child = os.getpid()
        sections, result = self.run_tests({
            "reported.qtest": ("self", "ignore", None),
            # the masks do not matter when the handler is reported
            "reported-not-blocked.qtest": ("self", "ignore", [(NONE, NONE)]),
            # a process that the test started has the FIFO in its environment as well
            "reported-by-another-process.qtest": (str(child), "ignore", None),
            "not-reported.qtest": ("", "ignore", None),
        }, proc="empty", QORE_TEST_STACK_DUMP_WAIT="1")
        for name in ("reported.qtest", "reported-not-blocked.qtest"):
            with self.subTest(test=name):
                self.assert_usr1(sections[name], stacks=False)
        for name in ("reported-by-another-process.qtest", "not-reported.qtest"):
            with self.subTest(test=name):
                self.assert_aborted_at_once(sections[name])

    def check_masks(self, awk_without_math=False):
        # the masks in the /proc tree that each test makes for itself, which run_tests.sh reads wherever the test's
        # task directory exists in it; a test that ignores SIGUSR1 survives it, and is aborted after
        # QORE_TEST_STACK_DUMP_WAIT
        sections, result = self.run_tests({
            "all-block.qtest": ("", "ignore", [(USR1, NONE), (USR1, NONE)]),
            "caught.qtest": ("", "ignore", [(NONE, USR1), (NONE, USR1)]),
            "one-blocks.qtest": ("", "ignore", [(USR1, NONE), (NONE, NONE)]),
            "no-threads.qtest": ("", "ignore", []),
        }, proc="empty", awk_without_math=awk_without_math, QORE_TEST_STACK_DUMP_WAIT="1")
        for name in ("all-block.qtest", "caught.qtest"):
            with self.subTest(test=name):
                self.assert_usr1(sections[name], stacks=False)
        for name in ("one-blocks.qtest", "no-threads.qtest"):
            with self.subTest(test=name):
                self.assert_aborted_at_once(sections[name])

    def test_on_linux_a_test_that_catches_or_blocks_the_signal_in_every_thread_is_sent_it(self):
        self.check_masks()

    def test_the_masks_are_read_with_an_awk_without_math_support(self):
        # the runner's awk programs use no math functions or "^": a BusyBox awk built without math support rejected the
        # mask check's whole program, so a test that caught or blocked SIGUSR1 was aborted at once, without its call
        # stacks
        self.check_masks(awk_without_math=True)

    def test_signal_handling_disabled(self):
        sections, result = self.run_tests({"handler.qtest": ("self", "handler", [(USR1, USR1)])}, proc="empty",
                                          QORE_TEST_OPTS="-b")
        output = sections["handler.qtest"]
        self.assertIn("the test exceeded its 3s limit: SIGABRT sent (signal handling is disabled)", output)
        self.assertNotIn("SIGUSR1 sent", output)
        self.assertNotIn("call stacks printed", output)
        self.assertIn("TIMEOUT: test exceeded 3s limit (it was ended by signal 6)", output)


# A test that hangs until it is ended, with a handler for SIGUSR1 that it reports, and the threads in a /proc tree of
# its own (QORE_TEST_PROC) given by TASKS, {tid: (stat, wchan)} (None: no such file), with the pressure files given by
# PRESSURE, {resource: content}; QORE_TEST_CGROUP, if set, is a directory where it writes CGROUP, {file: content};
# PROC_CGROUP, if not None, is the content of its /proc/<pid>/cgroup
THREADS_TEST = """\
    # test-timeout: 3
    import os
    import signal
    import time
    TASKS = {tasks!r}
    PRESSURE = {pressure!r}
    CGROUP = {cgroup!r}
    PROC_CGROUP = {proc_cgroup!r}
    fifo = os.environ["QORE_TEST_EVENT_FIFO"]

    def report(event):
        fd = os.open(fifo, os.O_WRONLY | os.O_NONBLOCK)
        os.write(fd, (event + "\\n").encode())
        os.close(fd)

    def stacks(sig, frame):
        print("call stacks printed", flush=True)
        report("dumped")

    def write(path, content):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            f.write(content)

    signal.signal(signal.SIGUSR1, stacks)
    proc = os.environ["QORE_TEST_PROC"]
    for tid, (stat, wchan) in TASKS.items():
        task = os.path.join(proc, str(os.getpid()), "task", tid)
        os.makedirs(task)
        if stat is not None:
            write(os.path.join(task, "stat"), stat)
        if wchan is not None:
            write(os.path.join(task, "wchan"), wchan)
    for resource, content in PRESSURE.items():
        write(os.path.join(proc, "pressure", resource), content)
    if PROC_CGROUP is not None:
        write(os.path.join(proc, str(os.getpid()), "cgroup"), PROC_CGROUP)
    if "QORE_TEST_CGROUP" in os.environ:
        for name, content in CGROUP.items():
            write(os.path.join(os.environ["QORE_TEST_CGROUP"], name), content)
    report("handler %d" % os.getpid())
    print("test hangs", flush=True)
    while True:
        time.sleep(600)
"""


# the line that the runner prints at the time limit if the CPU pressure of the last five minutes was 50% or more (qore#7353)
STARVED = ("the machine was CPU-starved while the test ran (a task waited for a CPU %s%% of the last 5 minutes): this "
           "timeout is probably not a hang; run the test alone, run fewer jobs at once, or raise TEST_TIMEOUT")


def proc_stat(tid, comm, state, utime, stime):
    """Returns the content of a /proc/<pid>/task/<tid>/stat file with the given fields (3, 14 and 15)"""
    fields = [state] + ["0"] * 10 + [str(utime), str(stime)] + ["0"] * 37
    return "%s (%s) %s\n" % (tid, comm, " ".join(fields))


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
class ThreadStatesTest(unittest.TestCase):
    """A test that exceeds its time limit has the state of its threads printed at the limit and again before it is
    aborted, with the machine's pressure stall information and the cgroup's CPU and memory events: the core of a test
    that hung showed only where its threads were, not whether one was waiting to be scheduled or in the kernel
    (qore#5744)"""

    def run_test(self, tasks, pressure=None, cgroup=None, proc_cgroup=None, **variables):
        """Runs THREADS_TEST; with proc_cgroup, QORE_TEST_CGROUP is not set, so the cgroup is the one it names"""
        with tempfile.TemporaryDirectory(prefix="qore-runner-threads-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("threads.qtest", THREADS_TEST.format(tasks=tasks, pressure=pressure or {},
                                                               cgroup=cgroup or {}, proc_cgroup=proc_cgroup))
            # a /proc tree of the test's own, which it fills
            (tree.root / "proc").mkdir()
            variables["QORE_TEST_PROC"] = str(tree.root / "proc")
            if cgroup is not None:
                variables["QORE_TEST_CGROUP"] = str(tree.root / "cgroup")
            elif proc_cgroup is None:
                # a cgroup directory with nothing in it, so that the machine's own is not read
                (tree.root / "no-cgroup").mkdir()
                variables["QORE_TEST_CGROUP"] = str(tree.root / "no-cgroup")
            result = tree.run(QORE_TEST_STACK_DUMP_WAIT="60", **variables)
            sections = RunnerTree.sections(result.output)
            self.assertEqual(["threads.qtest"], sorted(sections), result.output)
            output = sections["threads.qtest"]
            # the test is ended as without the snapshots: its call stacks first, then SIGABRT
            self.assertIn("call stacks printed", output)
            self.assertIn("TIMEOUT: test exceeded 3s limit (it was ended by signal 6)", output)
            self.assertEqual(1, result.returncode, result.output)
            return output

    @staticmethod
    def snapshots(output):
        """Returns the lines of each snapshot, by when it was taken"""
        rv = {}
        current = None
        for line in output.splitlines():
            m = re.match(r"\*\*\* threads of process \d+ (.*) \(state, CPU time in 1/\d+ s, kernel wait channel\) \*\*\*$",
                         line)
            if m:
                current = rv.setdefault(m.group(1), [])
            elif current is not None and line.startswith("    "):
                current.append(line.strip())
            else:
                current = None
        return rv

    def test_the_threads_their_states_and_cpu_times_are_printed_twice(self):
        output = self.run_test({
            "100": (proc_stat(100, "qore", "S", 250, 17), "futex_wait_queue"),
            # the bg compile thread of qore#5744: runnable, at 87 ticks
            "101": (proc_stat(101, "qore", "R", 87, 2), "0"),
            # a command name with spaces and parentheses: the fields follow the last ")"
            "102": (proc_stat(102, "a (b) c)", "D", 5, 9), "folio_wait_bit_common"),
            # no wait channel: "?"
            "103": (proc_stat(103, "qore", "S", 1, 0), None),
        })
        expected = [
            "thread 100 (qore): state S, user 250, system 17, wchan futex_wait_queue",
            "thread 101 (qore): state R, user 87, system 2, wchan 0",
            "thread 102 (a (b) c)): state D, user 5, system 9, wchan folio_wait_bit_common",
            "thread 103 (qore): state S, user 1, system 0, wchan ?",
        ]
        snapshots = self.snapshots(output)
        self.assertEqual(["at its time limit", "before SIGABRT"], list(snapshots), output)
        for when, lines in snapshots.items():
            with self.subTest(when=when):
                self.assertEqual(expected, lines, output)
        # the first snapshot is printed before the test is sent SIGUSR1, the second after its call stacks
        self.assertLess(output.index("threads of process"), output.index("SIGUSR1 sent"), output)
        self.assertLess(output.index("call stacks printed"), output.rindex("threads of process"), output)

    def test_pressure_and_cgroup_files_that_can_be_read_are_printed(self):
        output = self.run_test({"100": (proc_stat(100, "qore", "R", 1, 0), "0")}, pressure={
            "cpu": "some avg10=91.50 avg60=80.00 avg300=70.00 total=123\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=0\n",
            "memory": "some avg10=0.10 avg60=0.00 avg300=0.00 total=5\nfull avg10=0.05 avg60=0.00 avg300=0.00 total=2\n",
            # no io file: not printed
        }, cgroup={
            "cpu.stat": "usage_usec 100\nnr_throttled 7\n",
            # no memory.events: not printed
        })
        lines = self.snapshots(output)["at its time limit"]
        self.assertEqual([
            "thread 100 (qore): state R, user 1, system 0, wchan 0",
            "pressure cpu: some avg10=91.50 avg60=80.00 avg300=70.00 total=123 full avg10=0.00 avg60=0.00 "
            "avg300=0.00 total=0",
            "pressure memory: some avg10=0.10 avg60=0.00 avg300=0.00 total=5 full avg10=0.05 avg60=0.00 "
            "avg300=0.00 total=2",
            STARVED % "70.00",
            "cgroup cpu.stat: usage_usec 100 nr_throttled 7",
        ], lines, output)

    def cpu_pressure_lines(self, cpu):
        """The lines of the snapshot at the time limit of a test whose CPU pressure file has the content cpu"""
        output = self.run_test({"100": (proc_stat(100, "qore", "R", 1, 0), "0")}, pressure={"cpu": cpu})
        return self.snapshots(output), output

    def test_a_machine_with_contended_cpus_is_reported_once_at_the_limit(self):
        # qore#7353: the test of a run on a machine whose CPUs were contended for was starved, not hung
        snapshots, output = self.cpu_pressure_lines(
            "some avg10=10.00 avg60=20.00 avg300=50.00 total=1\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=0\n")
        self.assertIn(STARVED % "50.00", snapshots["at its time limit"], output)
        # not in the snapshot before the abort: it is the same finding
        self.assertNotIn(STARVED % "50.00", snapshots["before SIGABRT"], output)

    def test_a_machine_with_idle_cpus_is_not_reported(self):
        snapshots, output = self.cpu_pressure_lines(
            "some avg10=99.00 avg60=99.00 avg300=49.99 total=1\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=0\n")
        for when, lines in snapshots.items():
            with self.subTest(when=when):
                self.assertEqual([], [line for line in lines if "CPU-starved" in line], output)

    def test_the_full_line_and_a_missing_average_do_not_report_starvation(self):
        # only the "some" line counts: "full" is the time that no task could run
        snapshots, output = self.cpu_pressure_lines(
            "some avg10=1.00 avg60=1.00 avg300=1.00 total=1\nfull avg10=90.00 avg60=90.00 avg300=90.00 total=0\n")
        self.assertEqual([], [line for line in snapshots["at its time limit"] if "CPU-starved" in line], output)
        snapshots, output = self.cpu_pressure_lines("some avg10=99.00 avg60=99.00 total=1\n")
        self.assertEqual([], [line for line in snapshots["at its time limit"] if "CPU-starved" in line], output)

    @unittest.skipUnless(os.access("/sys/fs/cgroup/cpu.stat", os.R_OK), "no cgroup v2 cpu.stat in /sys/fs/cgroup")
    def test_without_qore_test_cgroup_the_test_s_own_cgroup_is_read(self):
        # the cgroup of the test's /proc/<pid>/cgroup ("0::<path>", cgroup v2), under /sys/fs/cgroup: the root here,
        # as in a container's cgroup namespace; a cgroup that does not exist is not replaced by the root, which on a
        # host is the whole machine
        tasks = {"100": (proc_stat(100, "qore", "R", 1, 0), "0")}
        lines = self.snapshots(self.run_test(tasks, proc_cgroup="0::/\n"))["at its time limit"]
        self.assertEqual(1, len([line for line in lines if line.startswith("cgroup cpu.stat: usage_usec ")]), lines)
        lines = self.snapshots(self.run_test(tasks, proc_cgroup="0::/qore-test-no-such-cgroup-%d\n" % os.getpid()))[
            "at its time limit"]
        self.assertEqual(["thread 100 (qore): state R, user 1, system 0, wchan 0"], lines)

    def test_a_thread_whose_stat_cannot_be_read_or_parsed_is_skipped(self):
        # a thread that ended before its stat was read, one whose stat is cut short, one with no command name
        output = self.run_test({
            "100": (None, None),
            "101": ("101 (qore) R 0 0\n", "0"),
            "102": ("102 qore R " + " ".join(["0"] * 50) + "\n", "0"),
            "103": (proc_stat(103, "qore", "S", 4, 1), "do_epoll_wait"),
        })
        snapshots = self.snapshots(output)
        self.assertEqual(["at its time limit", "before SIGABRT"], list(snapshots), output)
        for when, lines in snapshots.items():
            with self.subTest(when=when):
                self.assertEqual(["thread 103 (qore): state S, user 4, system 1, wchan do_epoll_wait"], lines, output)

    def test_nothing_is_printed_without_the_test_s_task_directory(self):
        # where /proc/<pid>/task does not exist (not Linux), there is no snapshot, and the test is ended as before
        with tempfile.TemporaryDirectory(prefix="qore-runner-threads-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("hangs.qtest", HANGING_TEST.format(report="self", handle="handler", masks=None))
            (tree.root / "proc").mkdir()
            result = tree.run(QORE_TEST_PROC=str(tree.root / "proc"), QORE_TEST_STACK_DUMP_WAIT="60")
            output = RunnerTree.sections(result.output)["hangs.qtest"]
            self.assertIn("SIGUSR1 sent for the call stacks of its threads", output)
            self.assertIn("TIMEOUT: test exceeded 3s limit (it was ended by signal 6)", output)
            self.assertNotIn("threads of process", output)

    @unittest.skipUnless(os.path.isdir("/proc/self/task"), "the threads of a process are in /proc on Linux")
    def test_the_threads_of_a_real_process_are_read_from_proc(self):
        # QORE_TEST_PROC unset: the test's own threads in /proc; the test makes no /proc tree of its own (no tasks)
        with tempfile.TemporaryDirectory(prefix="qore-runner-threads-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("hangs.qtest", HANGING_TEST.format(report="self", handle="handler", masks=None))
            result = tree.run(QORE_TEST_STACK_DUMP_WAIT="60")
            output = RunnerTree.sections(result.output)["hangs.qtest"]
            snapshots = self.snapshots(output)
            self.assertEqual(["at its time limit", "before SIGABRT"], list(snapshots), output)
            for when, lines in snapshots.items():
                with self.subTest(when=when):
                    # the test's one thread (Python), asleep in time.sleep(), or still returning to it from its
                    # SIGUSR1 handler when the second snapshot is taken; its command name is that of the
                    # interpreter, which the stand-in for qore execs
                    threads = [line for line in lines if line.startswith("thread ")]
                    self.assertEqual(1, len(threads), output)
                    self.assertRegex(threads[0], r"^thread \d+ \(.+\): state [RS], user \d+, system \d+, wchan \S+$")
            self.assertIn("TIMEOUT: test exceeded 3s limit (it was ended by signal 6)", output)


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs a test without its watchdog without a timeout command")
@unittest.skipUnless(HAVE_QORE, f"no qore build in {BUILD_DIR}")
class SignalQoreTest(unittest.TestCase):
    """The same with qore tests, and QUnit from this tree"""

    QUNIT_TEST = """\
        #!/usr/bin/env qore
        # test-timeout: 5
        %modern
        %requires QUnit
        %exec-class HangTest
        class HangTest inherits QUnit::Test {
            constructor() : Test("HangTest", "1.0") {
                addTestCase("hangs", \\hangsInQueueGet());
                set_return_value(main());
            }
            hangsInQueueGet() {
                Queue q();
                q.get();
            }
        }
        """

    # hangs before it creates its QUnit test object, so it has no SIGUSR1 handler
    PLAIN_TEST = """\
        #!/usr/bin/env qore
        # test-timeout: 5
        %modern
        Queue q();
        q.get();
        """

    def run_tests(self, tests, **variables):
        with tempfile.TemporaryDirectory(prefix="qore-runner-watchdog-") as directory:
            tree = RunnerTree(directory, qore=True)
            for name, source in tests.items():
                tree.add_test(name, source)
            result = tree.run(QORE_TEST_STACK_DUMP_WAIT="60", **variables)
            sections = RunnerTree.sections(result.output)
            self.assertEqual(sorted(tests), sorted(sections), result.output)
            return sections

    def test_qunit_test_that_hangs_prints_its_call_stacks_and_one_that_hangs_before_it_is_aborted(self):
        sections = self.run_tests({"qunit.qtest": self.QUNIT_TEST, "plain.qtest": self.PLAIN_TEST})
        output = sections["qunit.qtest"]
        self.assertIn("the test exceeded its 5s limit: SIGUSR1 sent for the call stacks of its threads", output)
        self.assertIn("=== QUnit: SIGUSR1: call stacks of all threads ===", output)
        self.assertIn("HangTest::hangsInQueueGet", output)
        self.assertIn("TIMEOUT: test exceeded 5s limit (it was ended by signal 6)", output)
        output = sections["plain.qtest"]
        self.assertIn("the test exceeded its 5s limit: SIGABRT sent at once, as it does not handle SIGUSR1", output)
        self.assertNotIn("SIGUSR1 sent", output)
        self.assertIn("TIMEOUT: test exceeded 5s limit (it was ended by signal 6)", output)

    def test_qunit_test_with_signal_handling_disabled_is_aborted_at_once(self):
        sections = self.run_tests({"qunit.qtest": self.QUNIT_TEST}, QORE_TEST_OPTS="-b")
        output = sections["qunit.qtest"]
        self.assertIn("the test exceeded its 5s limit: SIGABRT sent (signal handling is disabled)", output)
        self.assertNotIn("SIGUSR1 sent", output)
        self.assertNotIn("=== QUnit: SIGUSR1", output)
        self.assertIn("TIMEOUT: test exceeded 5s limit (it was ended by signal 6)", output)


if __name__ == "__main__":
    unittest.main()
