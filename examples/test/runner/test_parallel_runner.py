#!/usr/bin/env python3
"""run_tests.sh runs QORE_TEST_JOBS tests at a time, in lanes, and prints the output of each test as a whole.

The tests run run_tests.sh on a tree of stand-in tests: the qore stand-in runs a test file as a shell script, so each
test does what the case needs.  Tests that must run at the same time meet at FIFOs (each blocks until the other one
opens its end), so a run that does not run them at the same time never ends, and the case fails on its time limit;
nothing waits for a time.  The cases check the output (each test's output whole, between its header and its footer,
and the summary), the exit status (the number of failed tests), the lanes (one serial test at a time beside the
others, an exclusive test alone), the order (longest first), a test's time limit, and the processes a test leaves.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import errno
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
import time
import unittest


ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_watchdog import STAND_IN_VERSION, end_session, release_fifo, stand_in_build  # noqa: E402

# runs the test file given (the argument ending in .qtest) as a shell script
QORE_STANDIN = """#!/bin/sh
""" + STAND_IN_VERSION + """for a in "$@"; do
    case "$a" in
        *.qtest) exec sh "$a" ;;
    esac
done
exit 2
"""


def valid_lane_declaration(line):
    """A lane declaration names its lane and gives a reason of at least three words: the resource the test shares"""
    match = re.match(r"^# test-parallel: (serial|exclusive) - (\S.*)$", line)
    return bool(match) and len(match.group(2).split()) >= 3


class ParallelRunnerTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="qore-runner-parallel-")
        self.root = Path(self.directory.name)
        self.tests = self.root / "examples/test"
        (self.tests / "docker_test").mkdir(parents=True)
        (self.tests / "docker_test/ci-job-processes.sh").symlink_to(
            ROOT / "examples/test/docker_test/ci-job-processes.sh")
        self.bin = self.root / "bin"
        self.bin.mkdir()
        (self.bin / "libqore.so").touch()
        qore = self.bin / "qore"
        qore.write_text(QORE_STANDIN)
        qore.chmod(0o755)
        stand_in_build(self.root, self.bin)
        self.shared = self.root / "shared"
        self.shared.mkdir()
        # the pipes at which the processes that make_leaving_test() leaves wait
        self.unopened = []

    def tearDown(self):
        for pipe in self.unopened:
            release_fifo(pipe)
        self.directory.cleanup()

    def fifo(self, name):
        """Makes a FIFO in the shared directory; a stand-in test that meets another through it reads the line that the
        other writes, not up to the end of the FIFO, which a read that waits when the writer closes can miss on macOS
        (#8000)"""
        path = self.shared / name
        os.mkfifo(path)
        return path

    def make_test(self, name, script, header=""):
        path = self.tests / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#!/bin/sh\n" + header + script)
        return path

    def make_leaving_test(self, name, redirect="", script=""):
        """Makes a test that leaves a process with an environment of its own, and returns the name of a file that is only
        in the process's arguments.

        The process is a cat that opens two pipes one after the other.  The test opens the first one for writing, which
        waits until cat has opened it, so the process is no copy of the shell and no env any more when the test ends.
        Nobody opens the second one before tearDown(), so cat waits there until the runner kills it.
        """
        started, unopened = self.fifo(name + "-started"), self.fifo(name + "-unopened")
        self.unopened.append(unopened)
        self.make_test(name, f"env -i /bin/cat '{started}' '{unopened}'{redirect} &\n: > '{started}'\n{script}")
        return unopened.name

    def runner_env(self, jobs, path=None):
        return {
            "PATH": path or (str(self.bin) + os.pathsep + os.defpath),
            "QORE_BINARY": str(self.bin / "qore"),
            "LIBQORE_BINARY": str(self.bin / "libqore.so"),
            "CORE_DIR": str(self.root / "cores"),
            "SHARED": str(self.shared),
            "QORE_TEST_JOBS": str(jobs),
        }

    @staticmethod
    def session_snapshot(sid):
        """Record parentage, CPU time and wait state before the timeout cleanup ends the runner session."""
        columns = "pid=,ppid=,etime=,time=,stat=,wchan=,comm="
        try:
            listing = subprocess.run(["ps", "-A", "-o", columns], capture_output=True, text=True, errors="replace", timeout=3)
        except (OSError, subprocess.TimeoutExpired) as exc:
            return f"ps unavailable: {exc}"
        if listing.returncode:
            return f"ps failed: {listing.stderr.strip()}"
        rows = ["PID PPID ELAPSED CPU STAT WCHAN COMM"]
        for line in listing.stdout.splitlines():
            try:
                if os.getsid(int(line.split()[0])) == sid:
                    rows.append(line)
            except OSError:
                continue  # exited between ps and getsid, or outside our visibility
        return "\n".join(rows)

    def run_runner(self, jobs, extra=None, timeout=60, path=None, preexec_fn=None, end_left=False):
        """Runs the runner in a session of its own; every process of the session that is left is ended if the run
        fails or times out, or with end_left once it has ended: a case that kills a shell of the run leaves that
        shell's watchdog, orphaned, until the test's time limit (#6875)"""
        env = self.runner_env(jobs, path)
        env.update(extra or {})
        with subprocess.Popen(["sh", str(ROOT / "run_tests.sh")], cwd=self.root, env=env, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE, text=True, start_new_session=True, preexec_fn=preexec_fn) as process:
            try:
                stdout, stderr = process.communicate(timeout=timeout)
            except subprocess.TimeoutExpired as exc:
                try:
                    first = self.session_snapshot(process.pid)
                    time.sleep(1)
                    second = self.session_snapshot(process.pid)
                    stdout = (exc.stdout or b"").decode(errors="replace")
                    stderr = (exc.stderr or b"").decode(errors="replace")
                    self.fail(f"runner timed out after {timeout}s\nsession at timeout:\n{first}\n"
                              f"session one second later:\n{second}\nrunner stdout:\n{stdout}\nrunner stderr:\n{stderr}")
                finally:
                    end_session(process)
            except BaseException:
                end_session(process)
                raise
            if end_left:
                end_session(process)
            return subprocess.CompletedProcess(process.args, process.returncode, stdout, stderr)

    def test_debug_options(self):
        # Record arguments before the stand-in discards them to run the test.
        binary = self.bin / "qore"
        binary.write_text(QORE_STANDIN.replace('exec sh "$a"', 'echo "$@" > "$SHARED/args"; exec sh "$a"'))
        self.make_test("debug.qtest", "exit 0\n")
        for extra, expected, state in (
            ({}, ["--enable-debug"], "enabled"),
            ({"QORE_TEST_OPTS": "-penable-debug --exec-mode=ir"},
             ["--enable-debug", "-penable-debug", "--exec-mode=ir"], "enabled"),
            ({"QORE_TEST_DEBUG": "0", "QORE_TEST_OPTS": "-b"}, ["-b"], "disabled"),
            ({"QORE_TEST_DEBUG": "0", "QORE_TEST_OPTS": "--enable-debug"}, ["--enable-debug"], "enabled"),
            ({"QORE_TEST_DEBUG": "0", "QORE_TEST_OPTS": "-p enable-debug"}, ["-p", "enable-debug"], "enabled"),
            ({"QORE_TEST_DEBUG": "0", "QORE_TEST_OPTS": "--set-parse-option enable-debug"},
             ["--set-parse-option", "enable-debug"], "enabled"),
            ({"QORE_TEST_DEBUG": "0", "QORE_TEST_OPTS": "-p no-database"}, ["-p", "no-database"], "disabled"),
        ):
            with self.subTest(extra=extra):
                result = self.run_runner(1, extra)
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertIn("Debug statements: " + state, result.stdout)
                args = (self.shared / "args").read_text().split()
                self.assertEqual(args[:-1], expected)

    def blocks(self, output):
        """Returns {test name: the lines of its block} and checks that each block is whole"""
        blocks = {}
        current = None
        for line in output.splitlines():
            match = re.match(r"Running test \((\d+)/(\d+)\): \./examples/test/(\S+)$", line)
            if match:
                self.assertIsNone(current, "a block starts before %s ends" % current)
                current = match.group(3)
                blocks[current] = []
                continue
            match = re.match(r"Test time: \./examples/test/(\S+): (\d+)s$", line)
            if match:
                self.assertEqual(current, match.group(1), "the footer of the block's test")
                current = None
                continue
            if current:
                blocks[current].append(line)
                # a line that a test prints names the test
                if line.startswith("out "):
                    self.assertEqual("out " + current, line.split(":")[0], "a line of another test in the block")
        self.assertIsNone(current)
        return blocks

    @unittest.skipUnless(os.path.isdir("/proc/self/task") and shutil.which("timeout"), "Linux signal cleanup")
    def test_unhandled_serial_group_signal(self):
        # The runner's diagnostic must still reach a reader before it sends KILL to the unresponsive test.
        self.make_test("silent.qtest", "trap '' TERM\necho ready\nexec sleep 90\n")
        env = self.runner_env(1)
        env["QORE_TEST_INTERRUPT_WAIT"] = "1"
        with subprocess.Popen(["sh", str(ROOT / "run_tests.sh")], cwd=self.root, env=env, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, start_new_session=True, bufsize=0) as process:
            try:
                deadline = time.monotonic() + 30
                while True:
                    self.assertTrue(select.select([process.stdout], [], [], max(0, deadline - time.monotonic()))[0])
                    line = process.stdout.readline()
                    self.assertTrue(line)
                    if line == b"ready\n":
                        break
                os.killpg(process.pid, signal.SIGTERM)
                output, _ = process.communicate(timeout=15)
                self.assertNotEqual(0, process.returncode)
                self.assertIn(b"SIGKILL sent", output)
            finally:
                end_session(process)

    @unittest.skipUnless(os.path.isdir("/proc/self/task"), "Linux output holder detection")
    def test_unhandled_serial_output_holder(self):
        # The shell exits while a process with no test mark still has the runner's private output open.
        argument = self.make_leaving_test("leaves.qtest", script="echo left\n")
        result = self.run_runner(1, timeout=15, end_left=True)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        self.assertIn("left processes running", result.stdout)
        self.assertRegex(result.stdout, r"comm cat, test \./examples/test/leaves\.qtest")
        self.assertNotIn(argument, result.stdout)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux capture FIFO ownership")
    def test_unhandled_paused_reader(self):
        # Model a terminal stall by pausing the reader itself beyond the five-second drain limit.
        # Keep the same PID and no child with a duplicate of the FIFO.
        tee = self.bin / "tee"
        tee.write_text(f"#!{sys.executable}\nimport os, sys, time\ntime.sleep(8)\n"
                       f"os.execv({shutil.which('tee')!r}, sys.argv)\n")
        tee.chmod(0o755)
        self.make_test("paused.qtest", "echo last-line\n")
        result = self.run_runner(1, timeout=20)
        self.assertEqual(0, result.returncode, result.stderr)
        self.assertIn("last-line", result.stdout)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux capture FIFO ownership")
    def test_unhandled_held_descriptor(self):
        # A writer on fd 3 evades checks for inherited stdout and stderr.  With the per-test subreaper helper it is
        # killed and reported as a leftover process before capture drains, affecting only its own test.
        argument = self.make_leaving_test("a.qtest", redirect=" 3>&1 >/dev/null 2>&1")
        self.make_test("b.qtest", "echo second\n")
        self.make_test("c.qtest", "echo third\n")
        result = self.run_runner(1, timeout=30, end_left=True)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        self.assertIn("Passed 2 out of 3", result.stdout)
        self.assertIn("left processes running", result.stdout)
        self.assertNotIn(argument, result.stdout)

    def test_unhandled_exceptions(self):
        user = "unhandled QORE User exception thrown in TID 2 at first.q:17"
        system = "unhandled QORE System exception thrown in TID 3 at second.q:8"
        self.make_test("both.qtest", f'echo "{user}"\necho details\necho "{system}" >&2\n')
        self.make_test("other.qtest", f'echo "{user}"\n')
        self.make_test("clean.qtest", 'echo "unhandled QORE User exceptions"\n')
        marker = "Unhandled Qore exceptions in tests that exited successfully:"
        for mode, jobs, status in ((None, 1, 0), ("report", 2, 0), ("fail", 2, 2), ("off", 1, 0)):
            with self.subTest(mode=mode):
                result = self.run_runner(jobs, {"QORE_TEST_UNHANDLED": mode} if mode else {})
                self.assertEqual(status, result.returncode, result.stdout + result.stderr)
                self.assertIn("details", result.stdout)
                if mode == "off":
                    self.assertNotIn(marker, result.stdout)
                    self.assertIn(system, result.stderr)
                    continue
                if jobs == 1:
                    self.assertIn(system, result.stderr)
                    self.assertNotIn(system, result.stdout.split(marker)[0])
                summary = result.stdout.split(marker)
                self.assertEqual(2, len(summary), result.stdout)
                self.assertIn("both.qtest: " + user, summary[1])
                self.assertIn("both.qtest: " + system, summary[1])
                self.assertIn("other.qtest: " + user, summary[1])
                self.assertNotIn("details", summary[1])
                self.assertNotIn("clean.qtest", summary[1])
        invalid = self.run_runner(1, {"QORE_TEST_UNHANDLED": "sometimes"})
        self.assertNotEqual(0, invalid.returncode)
        self.assertIn("QORE_TEST_UNHANDLED", invalid.stderr)

    def test_unhandled_absolute_path_and_junit(self):
        path = self.make_test("known.qtest", 'echo "unhandled QORE User exception expected" >&2\n')
        (self.tests / "runner").mkdir()
        (self.tests / "runner/unhandled-known.tsv").write_text(
            "examples/test/known.qtest\tUser exception expected$\tworker failure\n")
        env = self.runner_env(1)
        env["QORE_TEST_UNHANDLED"] = "fail"
        alias = self.root.parent / (self.root.name + "-alias")
        alias.symlink_to(self.root, target_is_directory=True)
        self.addCleanup(alias.unlink)
        for args, status in (([str(path)], 0), ([str(alias / path.relative_to(self.root))], 0),
                             (["-j", str(self.make_test("new.qtest",
                                        'echo "unhandled QORE System exception unexpected" >&2\n'))], 1)):
            result = subprocess.run(["sh", str(ROOT / "run_tests.sh"), *args], cwd=self.root, env=env,
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(status, result.returncode, result.stdout + result.stderr)
            self.assertNotIn("Unhandled Qore exceptions", result.stdout)

    def test_unhandled_exceptions_list_has_reasons(self):
        for line in (ROOT / "examples/test/runner/unhandled-known.tsv").read_text().splitlines():
            if not line or line.startswith("#"):
                continue
            path, pattern, reason, *limits = line.split("\t")
            if limits:
                code, count = limits
                self.assertRegex(code, r"^[A-Z][A-Z0-9-]+$")
                self.assertRegex(count, r"^([1-9][0-9]*|[*])$")
            self.assertTrue((ROOT / path).is_file(), path)
            self.assertTrue(pattern.strip() and reason.strip(), line)

    def test_unhandled_code_and_count(self):
        header = "unhandled QORE User exception thrown in TID 2 at "
        cases = {
            "ok": ["EXPECTED: message", "[caller Program 3] EXPECTED: message", "AGAIN: a", "AGAIN: b"],
            "extra": ["EXPECTED: a", "EXPECTED: b", "EXPECTED: c"],
            "different": ["EXPECTED-MORE: message"],
            "missing": [""],
            "other": ["EXPECTED: message"],
        }
        (self.tests / "runner").mkdir()
        entries = []
        for name, messages in cases.items():
            body = "".join(f'echo "{header}{name}.q:{i}"\necho "{msg}"\n'
                           for i, msg in enumerate(messages))
            self.make_test(name + ".qtest", body)
            if name != "other":
                for code, count in (("EXPECTED", 2), ("AGAIN", "*")):
                    entries.append(f"examples/test/{name}.qtest\tUser exception\tworker test\t{code}\t{count}\n")
        (self.tests / "runner/unhandled-known.tsv").write_text("".join(entries))
        for jobs in (1, 2):
            result = self.run_runner(jobs, {"QORE_TEST_UNHANDLED": "fail"})
            self.assertEqual(4, result.returncode, result.stdout + result.stderr)
            summary = result.stdout.split("Unhandled Qore exceptions in tests that exited successfully:")[-1]
            self.assertEqual(4, summary.count(header), summary)
            for name in ("extra", "different", "missing", "other"):
                self.assertIn(header + name + (".q:2" if name == "extra" else ".q:0"), summary)

    def test_unhandled_exceptions_known(self):
        known = "unhandled QORE User exception thrown in TID 7 at expected.q:1"
        unknown = "unhandled QORE System exception thrown in TID 8 at unexpected.q:2"
        self.make_test("known.qtest", f'echo "{known}" >&2\n')
        self.make_test("both.qtest", f'echo "{known}"\necho "{unknown}"\n')
        self.make_test("other.qtest", f'echo "{known}"\n')
        (self.tests / "runner").mkdir()
        (self.tests / "runner/unhandled-known.tsv").write_text("".join(
            f"examples/test/{name}.qtest\tUser exception .* at expected[.]q:1$\tchecks a worker failure\n"
            for name in ("known", "both")) + "examples/test/other.qtest\t.*\t   \n")
        result = self.run_runner(1, {"QORE_TEST_UNHANDLED": "fail"})
        self.assertEqual(2, result.returncode, result.stdout + result.stderr)
        summary = result.stdout.split("Unhandled Qore exceptions in tests that exited successfully:")[-1]
        self.assertIn("both.qtest: " + unknown, summary)
        self.assertIn("other.qtest: " + known, summary)
        self.assertNotIn("both.qtest: " + known, summary)
        self.assertNotIn("known.qtest", summary)

    @unittest.skipUnless(shutil.which("timeout") or shutil.which("gtimeout"), "needs timeout")
    def test_unhandled_exception_timeout(self):
        self.make_test("late.qtest", 'echo "unhandled QORE System exception thrown in TID 2" >&2\nsleep 30\n',
                       "# test-timeout: 1\n")
        result = self.run_runner(1, {"QORE_TEST_UNHANDLED": "fail", "QORE_TEST_STACK_DUMP_WAIT": "1"})
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        self.assertIn("TIMEOUT:", result.stdout)
        self.assertNotIn("Unhandled Qore exceptions in tests", result.stdout)

    def test_memory_pressure_delays_extra_workers(self):
        # The fifth test must start after one of the first four ends, even if the cgroup stays full.
        (self.shared / "memory.max").write_text(str(16 * 1024 ** 3) + "\n")
        (self.shared / "memory.current").write_text(str(15 * 1024 ** 3) + "\n")
        for i in range(5):
            self.make_test(f"{i}.qtest", 'echo start >> "$SHARED/events"\nsleep 1\necho end >> "$SHARED/events"\n')
        result = self.run_runner(5, {"QORE_TEST_CGROUP": str(self.shared)})
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        events = (self.shared / "events").read_text().splitlines()
        self.assertEqual(5, events.count("end"))
        self.assertLessEqual(events.index("end"), 4)

    def test_memory_of_the_job_after_each_test(self):
        for i in range(2):
            self.make_test(f"{i}.qtest", "exit 0\n")
        line = "Memory of the job after the test: anon "
        for stat, expected in (("anon 3221225472\nfile 99\n", 2), ("file 99\nanon 3221225472\n", 0), ("anon x\n", 0),
                               ("", 0), (None, 0)):
            with self.subTest(stat=stat):
                path = self.shared / "memory.stat"
                if stat is None:
                    path.unlink()
                else:
                    path.write_text(stat)
                result = self.run_runner(2, {"QORE_TEST_CGROUP": str(self.shared)})
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual(expected, result.stdout.count(line + "3072 MiB\n"), result.stdout)
                self.assertEqual(expected, result.stdout.count(line), result.stdout)
                self.assertNotIn("memory.stat", result.stderr)
        self.assertNotIn(line, self.run_runner(2).stdout)

    def test_tests_run_at_the_same_time_and_print_whole(self):
        # a and b meet: each blocks until the other one runs
        self.fifo("ab")
        self.make_test("a.qtest", 'echo "out a.qtest: 1"\nread -r line < "$SHARED/ab"\necho "out a.qtest: 2"\n')
        self.make_test("b.qtest", 'echo "out b.qtest: 1"\necho met > "$SHARED/ab"\necho "out b.qtest: 2"\n'
                                  'echo "out b.qtest: err" >&2\n')
        self.make_test("c.qtest", 'echo "out c.qtest: 1"\nexit 3\n')
        self.make_test("d.qtest", 'echo "out d.qtest: 1"\n')
        result = self.run_runner(2)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        blocks = self.blocks(result.stdout)
        self.assertEqual({"a.qtest", "b.qtest", "c.qtest", "d.qtest"}, set(blocks))
        for name in blocks:
            outs = [line for line in blocks[name] if line.startswith("out ")]
            expected = {"a.qtest": ["out a.qtest: 1", "out a.qtest: 2"],
                        "b.qtest": ["out b.qtest: 1", "out b.qtest: 2", "out b.qtest: err"],
                        "c.qtest": ["out c.qtest: 1"], "d.qtest": ["out d.qtest: 1"]}[name]
            self.assertEqual(expected, outs, name)
        self.assertIn("Running 4 tests, 2 at a time (0 serial, 0 exclusive)", result.stdout)
        self.assertIn("TESTING RESULT: Failure.", result.stdout)
        self.assertIn("Passed 3 out of 4 tests. 1 tests failed.", result.stdout)
        self.assertTrue(result.stdout.rstrip().endswith("Failed tests:\n./examples/test/c.qtest\n"
                                                        "*************************************"), result.stdout)

    def test_exit_status_is_the_number_of_failed_tests(self):
        for i in range(5):
            self.make_test("t%d.qtest" % i, "exit %d\n" % (i % 2))
        result = self.run_runner(3)
        self.assertEqual(2, result.returncode, result.stdout + result.stderr)
        failed = result.stdout.split("Failed tests:\n", 1)[1].split("\n*")[0].split()
        self.assertEqual(["./examples/test/t1.qtest", "./examples/test/t3.qtest"], failed, "in the order of names")
        # every test passes
        for i in range(5):
            self.make_test("t%d.qtest" % i, "exit 0\n")
        result = self.run_runner(3)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("Passed 5 out of 5 tests. 0 tests failed.", result.stdout)

    def test_serial_lane(self):
        # one serial test at a time: each takes a lock that another serial test would find taken; a serial test
        # runs beside the others: s1 meets the free test f
        serial = "# test-parallel: serial - shares the stand-in's lock\n"
        lock = ('mkdir "$SHARED/lock" || { echo "out $T: the lock is taken"; exit 1; }\n'
                '%s\nrmdir "$SHARED/lock"\n')
        self.fifo("s1f")
        self.make_test("s1.qtest", lock % 'read -r line < "$SHARED/s1f"', serial)
        self.make_test("s2.qtest", lock % "sleep 0", serial)
        self.make_test("s3.qtest", lock % "sleep 0", serial)
        self.make_test("f.qtest", 'echo met > "$SHARED/s1f"\n')
        self.make_test("g.qtest", "exit 0\n")
        result = self.run_runner(3)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("Running 5 tests, 3 at a time (3 serial, 0 exclusive)", result.stdout)

    def test_exclusive_tests_run_alone(self):
        # an exclusive test finds no other test running; the others meet, so they run at the same time
        exclusive = "# test-parallel: exclusive - counts the tests that run\n"
        running = ('touch "$SHARED/running.$$"\n%s\nrm -f "$SHARED/running.$$"\n')
        alone = ('n=$(ls "$SHARED" | grep -c "^running\\.")\n'
                 '[ "$n" = 1 ] || { echo "out x: $n tests run"; exit 1; }\n')
        self.fifo("ab")
        self.make_test("a.qtest", running % 'read -r line < "$SHARED/ab"')
        self.make_test("b.qtest", running % 'echo met > "$SHARED/ab"')
        self.make_test("x1.qtest", running % alone, exclusive)
        self.make_test("x2.qtest", running % alone, exclusive)
        self.make_test("c.qtest", running % "sleep 0")
        result = self.run_runner(3)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("(0 serial, 2 exclusive)", result.stdout)
        # the exclusive tests run first
        order = re.findall(r"Running test \(\d+/\d+\): \./examples/test/(\S+)", result.stdout)
        self.assertEqual({"x1.qtest", "x2.qtest"}, set(order[:2]))

    def run_duration_order(self, header=""):
        names = ["a.qtest", "b.qtest", "c.qtest", "d.qtest"]
        for name in names:
            self.make_test(name, "exit 0\n", header)
        (self.tests / "docker_test/test-durations.tsv").write_text(
            "test\ttest-ubuntu-amd64\nexamples/test/a.qtest\t1\nexamples/test/b.qtest\t40\n"
            "examples/test/c.qtest\t5\nexamples/test/d.qtest\t30\n")
        test_timeout = 60
        build_check_wait = 60
        result = self.run_runner(2, {"QORE_TEST_EXTRA_DIRS": "", "TMPDIR": str(self.shared.resolve()),
                                     "TEST_TIMEOUT": str(test_timeout), "QORE_TEST_BUILD_CHECK_WAIT": str(build_check_wait)},
                                 timeout=build_check_wait + len(names) * test_timeout)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return result.stdout

    def test_longest_first(self):
        # The scheduler creates each numbered job directory before it launches the worker. Record that
        # parent-side order so the assertion is independent of when each worker gets CPU time (#8083).
        mkdir = self.bin / "mkdir"
        mkdir.write_text('#!/bin/sh\n'
                         'case "$1" in "$TMPDIR"/qore-run-tests.*/[1-4]) echo "${1##*/}" >> "$SHARED/order";; esac\n'
                         'command -p mkdir "$@"\n')
        mkdir.chmod(0o755)
        output = self.run_duration_order()
        # The job numbers follow the names a, b, c, d; the durations order them b, d, c, a.
        self.assertEqual(["2", "4", "3", "1"], (self.shared / "order").read_text().splitlines())
        self.assertIn("Running test (2/4): ./examples/test/b.qtest", output)

    def test_longest_first_in_serial_lane(self):
        # With only the serial lane populated, each result header is printed before the next test starts.
        output = self.run_duration_order("# test-parallel: serial - observes the dispatch order\n")
        headers = re.findall(r"^Running test \((\d+)/4\): \./examples/test/(\S+)$", output, re.MULTILINE)
        self.assertEqual([("2", "b.qtest"), ("4", "d.qtest"), ("3", "c.qtest"), ("1", "a.qtest")], headers)

    def test_shell_that_dies_is_a_failure(self):
        # the shell that runs a test is killed (here by the test itself): the run counts the test as failed and goes
        # on, instead of waiting for its result.  With the per-test helper, $PPID is the helper and its parent is the
        # worker shell.
        self.make_test("dies.qtest", r'''
parent() {
    if [ -r /proc/$1/status ]; then
        awk '/^PPid:/ { print $2 }' /proc/$1/status
    else
        ps -o ppid= -p $1 | tr -d ' '
    fi
}
worker=$(parent $PPID)
kill -9 "$worker"
sleep 5
''')
        self.make_test("ok.qtest", "exit 0\n")
        result = self.run_runner(2, end_left=True)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        self.assertIn("*** the shell that ran ./examples/test/dies.qtest ended without its result ***", result.stdout)
        self.assertIn("Passed 1 out of 2 tests. 1 tests failed.", result.stdout)
        self.assertIn("Failed tests:\n./examples/test/dies.qtest\n", result.stdout)

    def test_shells_of_a_test_that_die_are_a_failure(self):
        # every shell between run_tests.sh and the test is killed (here by the test itself), so none of them reports
        # that the test ended: the run still counts the test as failed and goes on, instead of waiting for it forever;
        # run_tests.sh is the process that its subshells name with $$ (QORE_TEST_PROCESS_MARK is "<$$>.<number>")
        self.make_test("dies.qtest", r'''
main=${QORE_TEST_PROCESS_MARK%.*}
parent() {
    if [ -r /proc/$1/status ]; then
        awk '/^PPid:/ { print $2 }' /proc/$1/status
    else
        ps -o ppid= -p $1 | tr -d ' '
    fi
}
shells=""
p=$PPID
while [ -n "$p" ] && [ "$p" -gt 1 ] && [ "$p" != "$main" ]; do
    shells="$shells $p"
    p=$(parent $p)
done
[ "$p" = "$main" ] || { echo "out dies.qtest: run_tests.sh $main is not an ancestor"; exit 1; }
echo "out dies.qtest: killing$shells" > "$SHARED/killed"
kill -9 $shells
''')
        self.make_test("ok.qtest", "exit 0\n")
        result = self.run_runner(2, end_left=True)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        # the test found and killed the shells above it, the one that reports the test included
        self.assertRegex((self.shared / "killed").read_text(), r"^out dies.qtest: killing \d+ \d+")
        self.assertIn("*** the shell that ran ./examples/test/dies.qtest ended without its result ***", result.stdout)
        self.assertIn("Passed 1 out of 2 tests. 1 tests failed.", result.stdout)
        self.assertIn("Failed tests:\n./examples/test/dies.qtest\n", result.stdout)

    def test_cores_of_the_processes_of_a_test(self):
        # Two tests with the same file name crash at the same time, each after a process it started has left a core
        # (a core named with that process's ID, not the test's), so that both cores are there when each test looks
        # for its own: each test's backtrace is made from the core that holds its mark (the environment of every
        # process of the test has QORE_TEST_PROCESS_MARK), into a file of its own.  The gdb stand-in prints the
        # arguments it is given, which are the backtrace.  The tests dump no core of their own (ulimit -c 0).
        gdb = self.bin / "gdb"
        gdb.write_text('#!/bin/sh\necho "gdb $*"\n')
        gdb.chmod(0o755)
        cores = self.root / "cores"
        crash = ('printf "\\177ELF\\0\\0QORE_TEST_PROCESS_MARK=%%s\\0PATH=/bin\\0" "$QORE_TEST_PROCESS_MARK" '
                 '> "$CORE_DIR/core.child.%s"\n%s\nulimit -c 0\nkill -SEGV $$\n')
        self.fifo("ab")
        self.fifo("ba")
        # each core is written before either test crashes
        self.make_test("a/x.qtest", crash % ("1", 'echo met > "$SHARED/ab"\nread -r line < "$SHARED/ba"'))
        self.make_test("b/x.qtest", crash % ("2", 'read -r line < "$SHARED/ab"\necho met > "$SHARED/ba"'))
        result = self.run_runner(2, {"CORE_DIR": str(cores)})
        self.assertEqual(2, result.returncode, result.stdout + result.stderr)
        blocks = self.blocks(result.stdout)
        for test, core in (("a/x.qtest", "core.child.1"), ("b/x.qtest", "core.child.2")):
            with self.subTest(test=test):
                self.assertIn("*** CRASH: test killed by signal 11 (exit code 139) ***", blocks[test])
                self.assertIn("*** Core dump found: %s - extracting backtrace ***" % (cores / core), blocks[test])
                name = "backtrace-%s_x.txt" % test.split("/")[0]
                backtrace = (cores / name).read_text()
                self.assertIn(str(cores / core), backtrace, name)

    def test_run_without_tests_prints_its_settings(self):
        # a run that selects no test ends with an error once it has printed its settings (the datasource strings with
        # their passwords masked, which run-tests-credentials.qtest checks); -l prints nothing but the error
        (self.tests / "empty").mkdir()
        extra = {"QORE_DB_CONNSTR_PGSQL": "pgsql:user/secret-pw@db%localhost:5432", "QORE_TEST_EXTRA_DIRS": ""}
        for jobs in (1, 3):
            with self.subTest(jobs=jobs):
                result = subprocess.run(["sh", str(ROOT / "run_tests.sh"), "-d", "empty"], cwd=self.root,
                                        env=dict(self.runner_env(jobs), **extra), capture_output=True, text=True,
                                        timeout=60)
                self.assertEqual(1, result.returncode, result.stdout + result.stderr)
                self.assertIn("ERROR: no tests found to run", result.stderr)
                self.assertIn("QORE_DB_CONNSTR_PGSQL: pgsql:user/****@db%localhost:5432", result.stdout)
                self.assertNotIn("secret-pw", result.stdout + result.stderr)
        result = subprocess.run(["sh", str(ROOT / "run_tests.sh"), "-l", "-d", "empty"], cwd=self.root,
                                env=dict(self.runner_env(1), **extra), capture_output=True, text=True, timeout=60)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        self.assertEqual("", result.stdout)
        self.assertEqual("ERROR: no tests found to run\n", result.stderr)

    def fake_getconf(self, output, rc=0):
        """Returns a PATH whose getconf prints the given GNU_LIBC_VERSION and exits with the given status (a getconf
        that fails prints an error, as musl's does); other variables are given to the real getconf"""
        directory = self.root / "getconf-bin"
        directory.mkdir(exist_ok=True)
        getconf = directory / "getconf"
        getconf.write_text("#!/bin/sh\n"
                           "if [ \"$1\" != GNU_LIBC_VERSION ]; then\n"
                           "    PATH=/usr/bin:/bin exec getconf \"$@\"\n"
                           "fi\n"
                           f"printf '%s\\n' '{output}'\n"
                           f"[ {rc} -eq 0 ] || echo 'getconf: GNU_LIBC_VERSION: unknown variable' >&2\n"
                           f"exit {rc}\n")
        getconf.chmod(0o755)
        return os.pathsep.join((str(directory), str(self.bin), os.defpath))

    def test_valgrind_options(self):
        """the tests' valgrind gets the suppressions of the tree and fair scheduling, and --keep-debuginfo=yes on glibc
        2.38 to 2.41, whose __libc_freeres() unloads the libraries that the qore#8693 entries of valgrind.supp name
        (only once: not when the caller or the Oracle case gives it); the caller's options come last"""
        self.make_test("v.qtest", 'echo "out v.qtest: $VALGRIND_OPTS"\n')
        source = Path(os.path.realpath(self.root))
        base = f"--fair-sched=yes --suppressions={source}/examples/test/valgrind.supp"
        oracle = (f"--keep-debuginfo=yes --num-callers=36 "
                  f"--suppressions={source}/examples/test/valgrind-oracle-ic23.supp")
        cases = [
            # (getconf output, getconf status, the caller's VALGRIND_OPTS, extra environment, expected options)
            ("glibc 2.38", 0, None, {}, base + " --keep-debuginfo=yes"),
            ("glibc 2.39", 0, None, {}, base + " --keep-debuginfo=yes"),
            ("glibc 2.40", 0, None, {}, base + " --keep-debuginfo=yes"),
            ("glibc 2.41", 0, None, {}, base + " --keep-debuginfo=yes"),
            ("glibc 2.39.1", 0, None, {}, base + " --keep-debuginfo=yes"),
            ("glibc 2.39", 0, "--num-callers=40", {}, base + " --keep-debuginfo=yes --num-callers=40"),
            # the caller's choice is kept, and the option is not given twice
            ("glibc 2.39", 0, "--keep-debuginfo=no", {}, base + " --keep-debuginfo=no"),
            ("glibc 2.39", 0, "--num-callers=40 --keep-debuginfo=yes", {},
             base + " --num-callers=40 --keep-debuginfo=yes"),
            ("glibc 2.39", 0, None, {"QORE_DB_CONNSTR_ORACLE": "oracle:user/pass@db"}, base + " " + oracle),
            # glibc releases that are not affected (or were not checked), and versions that only start like one
            ("glibc 2.37", 0, None, {}, base),
            ("glibc 2.42", 0, None, {}, base),
            ("glibc 2.410", 0, None, {}, base),
            ("glibc 2.3", 0, None, {}, base),
            ("glibc 3.39", 0, None, {}, base),
            ("", 0, None, {}, base),
            # a getconf that fails (musl, macOS) is not an affected glibc, even if it printed something
            ("", 1, None, {}, base),
            ("glibc 2.39", 1, "--num-callers=40", {}, base + " --num-callers=40"),
            # getconf absent from PATH: a stand-in exits 127, the shell's status for a command not found; not an
            # affected glibc either, also with output
            ("", 127, None, {}, base),
            ("glibc 2.39", 127, "--num-callers=40", {}, base + " --num-callers=40"),
        ]
        for output, rc, caller, extra, expected in cases:
            with self.subTest(getconf=output, rc=rc, caller=caller, extra=sorted(extra)):
                env = dict(extra, QORE_TEST_EXTRA_DIRS="")
                if caller is not None:
                    env["VALGRIND_OPTS"] = caller
                result = self.run_runner(1, extra=env, path=self.fake_getconf(output, rc))
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual(["out v.qtest: " + expected],
                                 [line for line in self.blocks(result.stdout)["v.qtest"] if line.startswith("out ")])
                self.assertNotIn("unknown variable", result.stdout + result.stderr)

    def test_jobs_setting(self):
        self.make_test("a.qtest", "exit 0\n")
        self.make_test("b.qtest", "exit 0\n")
        result = self.run_runner("auto")
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertRegex(result.stdout, r"Running 2 tests, 2 at a time")
        for value in ("x", "-1", "2.5"):
            with self.subTest(value=value):
                result = self.run_runner(value)
                self.assertEqual(1, result.returncode)
                self.assertIn("QORE_TEST_JOBS is a number of tests or \"auto\"", result.stderr)
        # one test at a time, also when the variable is empty, prints as before: no parallel run
        for value in (1, ""):
            with self.subTest(value=value):
                result = self.run_runner(value)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual("", result.stderr)
                self.assertNotIn("at a time", result.stdout)
                self.assertEqual(2, len(self.blocks(result.stdout)))
                self.assertIn("Passed 2 out of 2 tests. 0 tests failed.", result.stdout)

    def child_runs(self, pid, fifo):
        """Returns True if the given process runs and is the cat child that the hanging test started (checking state
        and comm only; never reading /proc/<pid>/cmdline or running ps -o command=)."""
        if os.path.isdir("/proc/self"):
            try:
                with open(f"/proc/{pid}/stat") as f:
                    stat = f.read()
            except (FileNotFoundError, ProcessLookupError):
                return False
            comm = stat[stat.index("(") + 1:stat.rindex(")")]
            # the state, after the command name in parentheses
            return stat[stat.rindex(")") + 2:].split()[0] != "Z" and comm == "cat"
        result = subprocess.run(["ps", "-o", "stat=", "-o", "comm=", "-p", str(pid)], capture_output=True,
                                text=True)
        line = result.stdout.strip()
        # ps exits with 1 and prints nothing for a process that does not exist
        if result.returncode not in (0, 1) or result.stderr.strip() or (result.returncode == 0) != bool(line):
            raise AssertionError("ps cannot tell whether process %d runs: %r" % (pid, result))
        if not line:
            return False
        parts = line.split(None, 1)
        return len(parts) == 2 and not parts[0].startswith("Z") and os.path.basename(parts[1].strip()) == "cat"

    def child_ends(self, pid, fifo, timeout=10):
        """Returns True if the child (see child_runs()) has ended or ends within the time given: a SIGKILL that the
        runner sent before it ended is delivered asynchronously.  Waits for the process's exit event (a pidfd on
        Linux, a kqueue elsewhere), not for a time; only where neither exists (Python < 3.9, a kernel without pidfds
        or a seccomp filter that denies them) is the child checked every 50 ms until the time has passed"""
        if not self.child_runs(pid, fifo):
            return True
        if hasattr(os, "pidfd_open"):
            try:
                fd = os.pidfd_open(pid)
            except ProcessLookupError:
                return True
            except OSError as e:
                # the process ends in this moment, or a thread has its ID now
                if e.errno == errno.EINVAL:
                    return not self.child_runs(pid, fifo)
                if e.errno not in (errno.ENOSYS, errno.EPERM):
                    raise
            else:
                try:
                    select.select([fd], [], [], timeout)
                finally:
                    os.close(fd)
                return not self.child_runs(pid, fifo)
        elif hasattr(select, "kqueue"):
            kq = select.kqueue()
            try:
                event = select.kevent(pid, filter=select.KQ_FILTER_PROC, flags=select.KQ_EV_ADD | select.KQ_EV_ONESHOT,
                                      fflags=select.KQ_NOTE_EXIT)
                try:
                    kq.control([event], 1, timeout)
                except ProcessLookupError:
                    return True
            finally:
                kq.close()
            return not self.child_runs(pid, fifo)
        # no event source: a bounded check
        deadline = time.monotonic() + timeout
        while self.child_runs(pid, fifo):
            if time.monotonic() >= deadline:
                return False
            time.sleep(0.05)
        return True

    def time_limit(self, jobs):
        """A test that exceeds its time limit is ended with every process that it started (#6835): its child, which
        blocks on a FIFO that nothing writes, was left running for good where nothing looks for the processes a test
        leaves (macOS); the child's process ID is in a file, and the child is killed after the run if it still runs"""
        timeout = shutil.which("timeout") or shutil.which("gtimeout")
        if not timeout:
            self.skipTest("needs timeout or gtimeout")
        fifo = self.fifo("never")
        child_file = self.shared / "child"
        # the test blocks until its limit: nothing writes to the FIFO; the other test still runs and passes.  The
        # child does not hold the output, so that a run that leaves it running ends, and the check below reports it
        self.make_test("hang.qtest", 'echo "out hang.qtest: started"\ncat "$SHARED/never" > /dev/null 2>&1 &\n'
                       'echo $! > "$SHARED/child.new" && mv "$SHARED/child.new" "$SHARED/child"\nwait\n',
                       "# test-timeout: 1\n")
        self.make_test("ok.qtest", "exit 0\n")
        path = str(self.bin) + os.pathsep + os.path.dirname(timeout) + os.pathsep + os.defpath
        child = None
        try:
            # without a core dump of the aborted test, which would be left where the system writes cores (/tmp):
            # the runner's "ulimit -c unlimited" cannot raise a hard limit of 0
            result = self.run_runner(jobs, {"QORE_TEST_STACK_DUMP_WAIT": "1"}, path=path,
                                     preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0)))
            self.assertTrue(child_file.exists(), result.stdout + result.stderr)
            child = int(child_file.read_text())
            self.assertEqual(1, result.returncode, result.stdout + result.stderr)
            blocks = self.blocks(result.stdout)
            self.assertIn("out hang.qtest: started", blocks["hang.qtest"])
            # the test does not announce a SIGUSR1 handler (see test_watchdog.py), so it is aborted at once
            self.assertIn("*** the test exceeded its 1s limit: SIGABRT sent at once, as it does not handle SIGUSR1,"
                          " which would end it without its call stacks or a core dump ***", blocks["hang.qtest"])
            self.assertIn("TIMEOUT: test exceeded 1s limit (it was ended by signal 6)", blocks["hang.qtest"])
            self.assertIn("Failed tests:\n./examples/test/hang.qtest\n", result.stdout)
            # the runner ended the child with the test: it is not one that the test left (which would be reported)
            self.assertFalse([line for line in blocks["hang.qtest"] if "left processes running" in line],
                             blocks["hang.qtest"])
            self.assertTrue(self.child_ends(child, fifo), "the child of the timed-out test %d still runs" % child)
        finally:
            if child is None and child_file.exists():
                child = int(child_file.read_text())
            if child is not None and self.child_runs(child, fifo):
                try:
                    os.kill(child, signal.SIGKILL)
                except ProcessLookupError:
                    pass

    def test_time_limit_in_a_parallel_run(self):
        self.time_limit(2)

    def test_time_limit_in_a_run_of_one_test_at_a_time(self):
        self.time_limit(1)

    @unittest.skipUnless(sys.platform.startswith("linux"), "the runner looks for leftover processes in /proc")
    def test_leftover_processes_in_a_parallel_run(self):
        # a process that the test leaves with an environment of its own (no QORE_TEST_PROCESS_MARK) still holds the
        # test's output, and is found by it, although it has left the runner's process tree (init adopted it when the
        # test ended): the log of a parallel run's test is the run's own, so no other runner holds it
        argument = self.make_leaving_test("leaves.qtest", script="echo \"out leaves.qtest: left\"\n")
        self.make_test("ok.qtest", "exit 0\n")
        result = self.run_runner(2, end_left=True)
        self.assertEqual(1, result.returncode, result.stdout + result.stderr)
        blocks = self.blocks(result.stdout)
        self.assertIn("*** FAILURE: the test left processes running; they are killed: ***", blocks["leaves.qtest"])
        self.assertTrue(any(re.search(r"comm cat, test \./examples/test/leaves\.qtest", line)
                            for line in blocks["leaves.qtest"]), blocks["leaves.qtest"])
        self.assertFalse(any(argument in line for line in blocks["leaves.qtest"]), blocks["leaves.qtest"])
        self.assertEqual(["./examples/test/leaves.qtest"],
                         result.stdout.split("Failed tests:\n", 1)[1].split("\n*")[0].split())

    def test_lane_declarations(self):
        # the lanes that tests declare are "serial" or "exclusive", with the reason: the resource the test shares
        declaration = re.compile(r"(?m)^#\s*test-parallel:.*$")
        found = 0
        for test in sorted((ROOT / "examples/test").rglob("*.qtest")) + sorted((ROOT / "modules").glob(
                "*/test/**/*.qtest")):
            for line in declaration.findall(test.read_text(errors="replace")):
                found += 1
                self.assertTrue(valid_lane_declaration(line), "%s: '%s' is not '# test-parallel: serial|exclusive - "
                                "<the resource it shares>'" % (test, line))
        self.assertGreater(found, 0)
        # the check refuses a declaration without a reason
        for line in ("# test-parallel: serial", "# test-parallel: serial -", "# test-parallel: serial - ",
                     "# test-parallel: exclusive - yes", "# test-parallel: serial - shared", "#test-parallel: serial",
                     "# test-parallel: parallel - it uses the test databases",
                     "# test-parallel: serial: it uses the test databases"):
            with self.subTest(line=line):
                self.assertFalse(valid_lane_declaration(line))
        self.assertTrue(valid_lane_declaration("# test-parallel: serial - it uses the server-wide settings"))

    def test_database_tests_isolate_their_objects(self):
        # A test that runs beside others (no lane) and uses the shared PostgreSQL, MySQL or Oracle test database works
        # in a schema or database of its own (PgsqlTestIsolation.qm, MysqlTestIsolation.qm, OracleTestIsolation.qm),
        # so that it neither shares an object with another test nor sees another test's objects in a listing; a test
        # that does not need one says why here
        no_objects = "it creates no database object"
        unique = "every object it creates has a name of its own run (a random part or the process id)"
        exempt = {
            "PGSQL": {
                "examples/test/misc/DbTestConnections.qtest": "it only parses datasource strings",
                "examples/test/bin/run_tests/run-tests-credentials.qtest": "it only prints datasource strings",
                "examples/test/qlib/DataProvider/EmptyConditionValues.qtest": unique,
                "examples/test/qlib/QoreRagUtils/VectorStoreConformance.qtest": unique,
                "examples/test/qlib/SqlUtil/SqlUtilExpressionCast.qtest": "it does not connect",
                "examples/test/qore/misc/live-provider-optin.qtest": "it does not connect",
                "examples/test/qlib/SqlUtil/SqlUtilSchemaSections.qtest": "it makes a schema of its own run",
                "examples/test/qlib/SchemaReverse/SchemaReverseCodeExports.qtest":
                    "it makes two schemas of its own run (with the process id)",
                "examples/test/qore/classes/Datasource/Datasource.qtest": no_objects,
                "examples/test/qore/classes/Datasource/commit-lost-connection.qtest": unique,
                "examples/test/qore/classes/DatasourcePool/DatasourcePool.qtest": no_objects,
                "examples/test/qore/classes/SQLStatement/stmt-autocommit.qtest": no_objects,
                "modules/dataframe/test/dataframe-dbi.qtest": unique,
                "modules/dataframe/test/dataframe.qtest": "its tables are temporary tables of its own session",
            },
            "MYSQL": {
                "examples/test/misc/DbTestConnections.qtest": "it only parses datasource strings",
                "examples/test/bin/run_tests/run-tests-credentials.qtest": "it only prints datasource strings",
                "examples/test/qlib/SqlUtil/MysqlReferentialActions.qtest": unique,
                "examples/test/qlib/SqlUtil/MysqlSequenceFunction.qtest": unique,
                "examples/test/qlib/SqlUtil/SerializationConfig.qtest": no_objects,
                "examples/test/qlib/SqlUtil/PgsqlKeyAlignment.qtest": "it does not connect to MySQL",
                "examples/test/qlib/SqlUtil/MssqlKeyAlignment.qtest": "it does not connect to MySQL",
                "examples/test/qlib/SqlUtil/DropSqlIfExists.qtest": "it uses only its PostgreSQL and Oracle connections",
                "examples/test/qlib/DbDataProvider/DbSqlUtilWhereOperators.qtest": unique,
                "examples/test/qlib/DbDataProvider/DbMaterializedViewRefresh.qtest": no_objects + " in MySQL",
                "examples/test/qore/classes/Datasource/Datasource.qtest": no_objects,
                "examples/test/qore/classes/DatasourcePool/DatasourcePool.qtest": no_objects,
                "examples/test/qore/dbi/describe-keeps-bound-values.qtest": no_objects,
                "modules/dataframe/test/dataframe-dbi.qtest": unique,
            },
        }
        exempt["ORACLE"] = {
            "examples/test/misc/DbTestConnections.qtest": "it only parses datasource strings",
            "examples/test/bin/run_tests/run-tests-credentials.qtest": "it only prints datasource strings",
            "examples/test/qlib/DbDataProvider/DbSqlUtilWhereOperators.qtest": unique,
            "examples/test/qore/classes/Datasource/Datasource.qtest": no_objects,
            "examples/test/qore/classes/DatasourcePool/DatasourcePool.qtest": no_objects,
            "examples/test/qore/dbi/describe-keeps-bound-values.qtest": no_objects,
            "modules/dataframe/test/dataframe-dbi.qtest": unique,
        }
        exempt["FREETDS"] = {
            "examples/test/misc/DbTestConnections.qtest": "it only parses datasource strings",
            "examples/test/bin/run_tests/run-tests-credentials.qtest": "it only prints datasource strings",
            "examples/test/qlib/SqlUtil/PgsqlKeyAlignment.qtest": "it does not connect to SQL Server",
            "examples/test/qlib/SqlUtil/DropSqlIfExists.qtest": "it uses only its PostgreSQL and Oracle connections",
            "examples/test/qlib/SchemaReverse/schema-reverse.qtest": "it skips SQL Server, whose reverse output it "
                "does not know",
            "examples/test/qore/classes/Datasource/Datasource.qtest": no_objects,
            "examples/test/qore/classes/DatasourcePool/DatasourcePool.qtest": no_objects,
            "modules/dataframe/test/dataframe-dbi.qtest": unique,
        }
        module = {"PGSQL": "PgsqlTestIsolation.qm", "MYSQL": "MysqlTestIsolation.qm", "ORACLE": "OracleTestIsolation.qm",
                  "FREETDS": "MssqlTestIsolation.qm", "JDBC_PGSQL": "PgsqlTestIsolation.qm",
                  "JDBC_ORACLE": "OracleTestIsolation.qm", "JDBC_MSSQL": "MssqlTestIsolation.qm",
                  "JDBC_FIREBIRD": "FirebirdTestIsolation.qm"}
        # the JDBC connections are not given by DbTestConnections
        for db in ("JDBC_PGSQL", "JDBC_ORACLE", "JDBC_MSSQL", "JDBC_FIREBIRD"):
            exempt[db] = {"modules/dataframe/test/dataframe-dbi.qtest": unique}
        lane = re.compile(r"(?m)^# test-parallel: ")
        checked = {db: 0 for db in module}
        for test in sorted((ROOT / "examples/test").rglob("*.qtest")) + sorted((ROOT / "modules").glob(
                "*/test/**/*.qtest")):
            source = test.read_text(errors="replace")
            if lane.search(source):
                continue
            name = str(test.relative_to(ROOT))
            for db in module:
                if not re.search(r"\bQORE_DB_CONNSTR_%s\b" % db, source) and (db.startswith("JDBC_")
                        or "DbTestConnections::get" not in source):
                    continue
                checked[db] += 1
                if module[db] in source:
                    self.assertNotIn(name, exempt[db], "%s uses %s: it needs no exemption" % (name, module[db]))
                    continue
                self.assertIn(name, exempt[db], "%s uses the shared %s test database beside other tests: it must "
                              "use %s" % (name, db, module[db]))
        # the exemptions are of tests that exist and use the database
        for db in exempt:
            for name in exempt[db]:
                self.assertTrue((ROOT / name).is_file(), name)
        self.assertGreater(checked["PGSQL"], 20)
        self.assertGreater(checked["MYSQL"], 5)
        self.assertGreater(checked["ORACLE"], 5)
        self.assertGreater(checked["FREETDS"], 5)
        for db in ("JDBC_PGSQL", "JDBC_ORACLE", "JDBC_MSSQL", "JDBC_FIREBIRD"):
            self.assertGreater(checked[db], 0, db)

    def test_process_limit_tests_are_exclusive(self):
        # A test that reads the process or thread limit of the machine does so to reach it: while it holds every
        # process the limit allows, the tests beside it cannot fork or start a thread ("Cannot fork"), so it must run
        # alone (max-threads-count.qtest under the pids.max limit of a container killed the tests beside it)
        limit = re.compile(r"pids\.max|Max processes|RLIMIT_NPROC|ulimit\s+-u|kern\.maxproc|maxprocperuid|"
                           r"threads-max")
        exclusive = re.compile(r"(?m)^# test-parallel: exclusive - \S")
        found = []
        for test in sorted((ROOT / "examples/test").rglob("*.qtest")) + sorted((ROOT / "modules").glob(
                "*/test/**/*.qtest")):
            source = test.read_text(errors="replace")
            if limit.search(source):
                found.append(test.relative_to(ROOT))
                self.assertTrue(exclusive.search(source), "%s reads the process limit of the machine: it must "
                                "declare '# test-parallel: exclusive - <why>'" % test.relative_to(ROOT))
        # the check finds the test that reaches the limit
        self.assertIn(Path("examples/test/qore/threads/max-threads-count.qtest"), found)

    @staticmethod
    def _load_helper_scan_owned():
        """Extract read_proc_stat/qore_script_basename/scan_owned from run_tests.sh's TEST_HELPER_SCRIPT."""
        import ast

        source = (ROOT / "run_tests.sh").read_text(errors="replace")
        marker = "\nTEST_HELPER_SCRIPT='\n"
        start = source.index(marker) + len(marker)
        end = source.index("\n'\n", start)
        helper_src = source[start:end]
        tree = ast.parse(helper_src)
        wanted = {"read_proc_stat", "qore_script_basename", "scan_owned"}
        body = [node for node in tree.body if isinstance(node, ast.FunctionDef) and node.name in wanted]
        assert {node.name for node in body} == wanted
        mod = ast.Module(body=body, type_ignores=[])
        ns = {
            "os": os,
            "IS_LINUX": True,
            "helper_pid": 677838,
            "child_pid": 677839,
            "test_outputs": set(),
            "test_path": "./examples/test/qore/misc/AOTModuleInitLocation.qtest",
        }
        exec(compile(mod, "<run_tests.sh:TEST_HELPER_SCRIPT>", "exec"), ns)
        return ns["scan_owned"]

    def test_helper_rechecks_timeout_with_unreadable_exe(self):
        """A process named timeout whose /proc/<pid>/exe cannot be read is looked at once more before it counts."""
        import builtins
        import io
        from unittest import mock

        scan_owned = self._load_helper_scan_owned()
        helper_pid = 677838
        child_pid = 677839
        watcher_pid = 677995

        def stat_bytes(pid, comm, state, ppid, pgid, flags, starttime=1234):
            return (
                f"{pid} ({comm}) {state} {ppid} {pgid} {pgid} 0 -1 {flags} "
                f"0 0 0 0 0 0 0 0 20 0 1 0 {starttime} 0 0\n"
            ).encode()

        cases = [
            # (name, comm, stat2, exe2, expect_to_kill, expect_watcher, expect_zombie)
            ("exiting-pf-exiting", "timeout", stat_bytes(watcher_pid, "timeout", "R", helper_pid, child_pid, 0x400104),
             FileNotFoundError(), False, False, False),
            ("exiting-zombie", "timeout", stat_bytes(watcher_pid, "timeout", "Z", helper_pid, child_pid, 0x400104),
             FileNotFoundError(), False, False, True),
            ("exiting-gone", "timeout", FileNotFoundError(), FileNotFoundError(), False, False, False),
            ("reused-pid", "timeout", stat_bytes(watcher_pid, "timeout", "S", helper_pid, child_pid, 0x400100, 9999),
             FileNotFoundError(), False, False, False),
            ("busybox-on-second-look", "timeout",
             stat_bytes(watcher_pid, "timeout", "S", helper_pid, child_pid, 0x400100),
             "/bin/busybox", False, True, False),
            ("still-running-unreadable-timeout", "timeout",
             stat_bytes(watcher_pid, "timeout", "S", helper_pid, child_pid, 0x400100),
             PermissionError(), True, False, False),
            ("still-running-unreadable-sleep", "sleep",
             stat_bytes(watcher_pid, "sleep", "S", helper_pid, child_pid, 0x400100),
             PermissionError(), True, False, False),
        ]

        for name, comm, stat2, exe2, expect_kill, expect_watcher, expect_zombie in cases:
            with self.subTest(case=name):
                stat_reads = {watcher_pid: 0}
                exe_reads = {watcher_pid: 0}
                stat1 = stat_bytes(watcher_pid, comm, "S", helper_pid, child_pid, 0x400100)

                def fake_listdir(path):
                    if path == "/proc":
                        return [str(helper_pid), str(child_pid), str(watcher_pid)]
                    if path == f"/proc/{watcher_pid}/fd":
                        return []
                    raise FileNotFoundError(path)

                def fake_open(path, mode="r", *args, **kwargs):
                    if path == f"/proc/{helper_pid}/stat":
                        return io.BytesIO(stat_bytes(helper_pid, "python3", "S", 1, helper_pid, 0x400100))
                    if path == f"/proc/{child_pid}/stat":
                        return io.BytesIO(stat_bytes(child_pid, "qore", "Z", helper_pid, child_pid, 0x400104))
                    if path == f"/proc/{watcher_pid}/stat":
                        stat_reads[watcher_pid] += 1
                        if stat_reads[watcher_pid] == 1:
                            return io.BytesIO(stat1)
                        if isinstance(stat2, Exception):
                            raise stat2
                        return io.BytesIO(stat2)
                    if path == "/proc/uptime":
                        return io.StringIO("100.0 100.0\n")
                    raise FileNotFoundError(path)

                def fake_readlink(path):
                    if path in ("/proc/self/ns/user", f"/proc/{watcher_pid}/ns/user"):
                        return "user:[4026531837]"
                    if path == f"/proc/{watcher_pid}/exe":
                        exe_reads[watcher_pid] += 1
                        if exe_reads[watcher_pid] == 1:
                            raise FileNotFoundError(path)
                        if isinstance(exe2, Exception):
                            raise exe2
                        return exe2
                    raise FileNotFoundError(path)

                with mock.patch.object(os, "listdir", side_effect=fake_listdir), \
                     mock.patch.object(os, "readlink", side_effect=fake_readlink), \
                     mock.patch.object(builtins, "open", side_effect=fake_open):
                    to_kill, watchers, _excused, other_zombies = scan_owned()

                self.assertEqual(watcher_pid in to_kill, expect_kill, f"to_kill={to_kill}")
                self.assertEqual(watcher_pid in watchers, expect_watcher, f"watchers={watchers}")
                self.assertEqual(watcher_pid in other_zombies, expect_zombie, f"zombies={other_zombies}")
                if comm == "timeout":
                    self.assertEqual(exe_reads[watcher_pid], 2)
                    self.assertEqual(stat_reads[watcher_pid], 2)
                else:
                    self.assertEqual(exe_reads[watcher_pid], 1)
                    self.assertEqual(stat_reads[watcher_pid], 1)

    @unittest.skipUnless(os.name == "posix", "POSIX /proc shell helper test")
    def test_ci_running_processes_rechecks_timeout_with_unreadable_exe(self):
        """qore_ci_running_processes() looks at a timeout process with an unreadable exe once more before counting."""
        proc = self.root / "fake_proc"
        proc.mkdir()
        state_dir = self.root / "readlink_state"
        state_dir.mkdir()
        bin_wrap = self.root / "wrap_bin"
        bin_wrap.mkdir()

        def write_stat(pid, comm, state, flags, starttime=1234):
            d = proc / str(pid)
            d.mkdir(exist_ok=True)
            (d / "stat").write_text(
                f"{pid} ({comm}) {state} 1 {pid} {pid} 0 -1 {flags} "
                f"0 0 0 0 0 0 0 0 20 0 1 0 {starttime} 0 0\n"
            )

        # 201: timeout exiting on second look (PF_EXITING) -> not counted
        write_stat(201, "timeout", "S", 0x400100)
        # 202: timeout resolving to /bin/busybox on second look -> watcher
        write_stat(202, "timeout", "S", 0x400100)
        # 203: timeout still alive with unreadable exe on both looks -> still counted as running
        write_stat(203, "timeout", "S", 0x400100)

        real_readlink = shutil.which("readlink")
        self.assertIsNotNone(real_readlink)
        wrapper = bin_wrap / "readlink"
        wrapper.write_text(f"""#!/bin/sh
target="$1"
case "$target" in
    "{proc}/201/exe")
        if [ ! -f "{state_dir}/201" ]; then
            : > "{state_dir}/201"
            exit 1
        fi
        printf '201 (timeout) R 1 201 201 0 -1 4194564 0 0 0 0 0 0 0 0 20 0 1 0 1234 0 0\\n' > "{proc}/201/stat"
        exit 1
        ;;
    "{proc}/202/exe")
        if [ ! -f "{state_dir}/202" ]; then
            : > "{state_dir}/202"
            exit 1
        fi
        echo "/bin/busybox"
        exit 0
        ;;
    "{proc}/203/exe")
        exit 1
        ;;
esac
exec "{real_readlink}" "$@"
""")
        wrapper.chmod(0o755)

        script = ROOT / "examples/test/docker_test/ci-job-processes.sh"
        env = dict(os.environ)
        env["QORE_CI_PROC"] = str(proc)
        env["PATH"] = f"{bin_wrap}:{env.get('PATH', os.defpath)}"
        res = subprocess.run(
            ["sh", "-c", '. "$0" && qore_ci_running_processes 201 202 203', str(script)],
            env=env, capture_output=True, text=True, timeout=15,
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertEqual(res.stdout, "watcher 202\nrunning 203 timeout\n")


if __name__ == "__main__":
    unittest.main()
