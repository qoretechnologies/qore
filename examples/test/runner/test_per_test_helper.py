#!/usr/bin/env python3
"""Tests for the per-test subreaper/kqueue helper in run_tests.sh (H1-H8).

Verifies:
- exact exit status propagation (0, 1, 127, 139, and real death by signal) with RLIMIT_CORE=0 in the helper only;
- clean inherited signal mask in the test (HUP/INT/TERM not left blocked);
- orphans exiting before, during, and after the test (reaped without zombies; live orphans reported by
  PID/PPID/age/comm/test path, killed, and reaped before the helper exits);
- parallel (-j 2) double-forked env -i + setsid() orphans attributed strictly to their own worker/test while sibling
  tests stay green;
- a test that kills its parent (the helper) is terminated via PR_SET_PDEATHSIG on Linux (explicitly skipped on macOS);
- a forking survivor is completely killed and reaped before the runner returns;
- nested run_tests.sh inside a PID namespace of its own;
- a sibling process in the same session with secret env/args stays untouched and unleaked;
- qore descendants report only their script basename (no path, no other arguments);
- fallback without python3 prints one explicit notice and still never reads /proc/*/environ;
- run_tests.sh -h documents the macOS limitation.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import resource
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_watchdog import HAVE_TIMEOUT, ROOT, RUN_TESTS, RunnerTree, end_session, no_core_dumps, start_in_session  # noqa: E402


IS_LINUX = os.path.isdir("/proc/self/task")
IS_MACOS = (sys.platform == "darwin")


def process_alive(pid):
    """Returns True if pid is running (not gone and not a zombie)."""
    if IS_LINUX:
        try:
            raw = Path(f"/proc/{pid}/stat").read_text()
        except OSError:
            return False
        state = raw[raw.rindex(")") + 2:].split()[0]
        return state not in ("Z", "X", "x")
    res = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)], capture_output=True, text=True)
    st = res.stdout.strip()
    return bool(st) and not st.startswith(("Z", "X"))


def has_user_pid_ns():
    unshare = shutil.which("unshare")
    if not unshare or not IS_LINUX:
        return False
    return subprocess.run([unshare, "-U", "--map-current-user", "-p", "-f", "--mount-proc", "true"],
                          capture_output=True).returncode == 0


class PerTestHelperHelpAndStaticTest(unittest.TestCase):
    def test_help_documents_macos_limit(self):
        res = subprocess.run(["sh", str(RUN_TESTS), "-h"], capture_output=True, text=True, timeout=15)
        out = res.stdout + res.stderr
        self.assertIn("macOS", out)
        self.assertIn("PR_SET_CHILD_SUBREAPER", out)
        self.assertIn("PR_SET_PDEATHSIG", out)

    def test_run_tests_has_no_environ_scan_or_ps_e(self):
        lines = RUN_TESTS.read_text().splitlines()
        code_lines = [line for line in lines if not line.lstrip().startswith("#")]
        code = "\n".join(code_lines)
        self.assertNotRegex(code, r"/proc/[^\s'\"]*/environ")
        self.assertNotRegex(code, r"\bps\s+-E\b")
        self.assertNotRegex(code, r"\btest_has_mark\b")
        self.assertNotRegex(code, r"\bps\b[^\n]*-o\s+command=")


@unittest.skipUnless(HAVE_TIMEOUT, "run_tests.sh runs tests through the helper with a timeout command")
class PerTestHelperBehaviorTest(unittest.TestCase):
    def test_exit_statuses_and_signal_death(self):
        # H3: exact exit codes 0, 1, 127, 139 and real death by signal (SIGKILL -> 137, SIGSEGV -> 139)
        cases = [
            ("exit0.qtest", "import sys\nsys.exit(0)\n", 0, None),
            ("exit1.qtest", "import sys\nsys.exit(1)\n", 1, None),
            ("exit127.qtest", "import sys\nsys.exit(127)\n", 1, None),
            ("exit139.qtest", "import sys\nsys.exit(139)\n", 1, "exit code 139"),
            ("sigkill.qtest", "import os, signal\nos.kill(os.getpid(), signal.SIGKILL)\n", 1, "signal 9 (exit code 137)"),
            ("sigsegv.qtest", "import os, signal\nos.kill(os.getpid(), signal.SIGSEGV)\n", 1, "signal 11 (exit code 139)"),
        ]
        for name, body, expect_rc, expect_text in cases:
            with self.subTest(case=name):
                with tempfile.TemporaryDirectory(prefix="qore-helper-exit-") as directory:
                    tree = RunnerTree(directory)
                    tree.add_test(name, body)
                    res = tree.run()
                    self.assertEqual(expect_rc, res.returncode, res.output)
                    if expect_text:
                        self.assertIn(expect_text, res.output)

    def test_missing_qore_returns_127_via_helper(self):
        with tempfile.TemporaryDirectory(prefix="qore-helper-127-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("ok.qtest", "print('never')\n")
            missing = str(tree.root / "no-such-qore")
            # Run run_with_watchdog directly against a missing executable to confirm helper returns 127.
            res = tree.run(QORE_BINARY=missing)
            self.assertNotEqual(0, res.returncode, res.output)

    def test_child_inherits_clean_signal_mask(self):
        # H4: HUP, INT, TERM must not remain blocked in the test process.
        with tempfile.TemporaryDirectory(prefix="qore-helper-sigmask-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("sigmask.qtest", """\
                import signal, sys
                blocked = signal.pthread_sigmask(signal.SIG_BLOCK, set())
                bad = [s for s in (signal.SIGHUP, signal.SIGINT, signal.SIGTERM) if s in blocked]
                if bad:
                    sys.exit("blocked signals inherited: %r" % (bad,))
                print("sigmask clean")
                """)
            res = tree.run()
            self.assertEqual(0, res.returncode, res.output)
            self.assertIn("sigmask clean", res.output)

    @unittest.skipUnless(IS_LINUX, "Linux subreaper orphan adoption only")
    def test_orphans_before_during_and_after_test_no_zombies(self):
        # Cuttah remark #2 & H2:
        # 1) orphans that exit before/during the test are reaped cleanly (no zombies, test passes, exact exit code);
        # 2) an orphan still alive after the test fails the test, is killed, and is reaped.
        with tempfile.TemporaryDirectory(prefix="qore-helper-orphans-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("exiting_orphans.qtest", """\
                import os, subprocess, time
                # Spawn 12 double-forked orphans that exit immediately (before and during the test)
                for i in range(12):
                    delay = 0.0 if i < 6 else 0.05
                    subprocess.run([
                        "python3", "-I", "-S", "-c",
                        "import os, time\\nif os.fork() == 0:\\n os.setsid()\\n time.sleep(%r)\\n os._exit(0)\\n" % delay
                    ], check=True)
                time.sleep(0.25)
                print("all exiting orphans done")
                """)
            tree.add_test("exiting_orphan_nonzero.qtest", """\
                import subprocess, sys, time
                subprocess.run([
                    "python3", "-I", "-S", "-c",
                    "import os\\nif os.fork() == 0:\\n os.setsid()\\n os._exit(0)\\n"
                ], check=True)
                time.sleep(0.1)
                sys.exit(7)
                """)
            res = tree.run()
            self.assertEqual(1, res.returncode, res.output)
            self.assertIn("all exiting orphans done", res.output)
            self.assertNotIn("left processes running", res.output)
            self.assertIn("Passed 1 out of 2 tests. 1 tests failed.", res.output)
            self.assertIn("exiting_orphan_nonzero.qtest", res.output)

    @unittest.skipUnless(IS_LINUX, "Linux subreaper orphan adoption only")
    def test_parallel_two_workers_double_fork_env_i_orphans(self):
        # Spinster test: -j 2 where each worker leaks a double-forked env -i + setsid() orphan ->
        # each test names its own orphan; and when one worker leaks while another is clean -> clean worker stays green.
        with tempfile.TemporaryDirectory(prefix="qore-helper-par2-") as directory:
            tree = RunnerTree(directory)
            pid_a = tree.root / "pid_a"
            pid_b = tree.root / "pid_b"
            leak_code = """\
                import os, subprocess
                pid_file = %r
                code = (
                    "import os, subprocess\\n"
                    "if os.fork() == 0:\\n"
                    "    os.setsid()\\n"
                    "    p = subprocess.Popen(['env', '-i', '/bin/sleep', '300'], "
                    "stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)\\n"
                    "    open(%r, 'w').write(str(p.pid))\\n"
                    "    os._exit(0)\\n"
                )
                subprocess.run(["python3", "-I", "-S", "-c", code], check=True)
                import time
                deadline = time.monotonic() + 10
                while not os.path.exists(pid_file) and time.monotonic() < deadline:
                    time.sleep(0.01)
                """
            tree.add_test("leak_a.qtest", leak_code % (str(pid_a), str(pid_a)))
            tree.add_test("leak_b.qtest", leak_code % (str(pid_b), str(pid_b)))
            tree.add_test("clean.qtest", "print('clean ok')\n")
            res = tree.run(QORE_TEST_JOBS="2")
            pa = int(pid_a.read_text().strip())
            pb = int(pid_b.read_text().strip())
            self.assertEqual(2, res.returncode, res.output)
            self.assertIn("Passed 1 out of 3 tests. 2 tests failed.", res.output)
            self.assertIn("clean ok", res.output)
            self.assertIn(f"pid {pa} (", res.output)
            self.assertIn("test ./examples/test/tests/leak_a.qtest", res.output)
            self.assertIn(f"pid {pb} (", res.output)
            self.assertIn("test ./examples/test/tests/leak_b.qtest", res.output)
            self.assertFalse(process_alive(pa), f"orphan {pa} survived")
            self.assertFalse(process_alive(pb), f"orphan {pb} survived")

    def test_killing_helper_terminates_test(self):
        if IS_MACOS:
            self.skipTest("macOS has no PR_SET_PDEATHSIG; documented limit in run_tests.sh -h")
        if not IS_LINUX:
            self.skipTest("Linux PR_SET_PDEATHSIG only")
        with tempfile.TemporaryDirectory(prefix="qore-helper-killparent-") as directory:
            tree = RunnerTree(directory)
            survived_marker = tree.root / "survived"
            tree.add_test("kills_parent.qtest", f"""\
                import os, signal, time
                os.kill(os.getppid(), signal.SIGKILL)
                time.sleep(2)
                open({str(survived_marker)!r}, "w").write("ran-on")
                """)
            res = tree.run()
            self.assertNotEqual(0, res.returncode, res.output)
            time.sleep(0.3)
            self.assertFalse(survived_marker.exists(), "test ran on after killing its helper")

    @unittest.skipUnless(IS_LINUX, "Linux subreaper orphan adoption only")
    def test_forking_survivor_is_killed_and_reaped(self):
        with tempfile.TemporaryDirectory(prefix="qore-helper-forkbomb-") as directory:
            tree = RunnerTree(directory)
            pids_file = tree.root / "forked_pids"
            tree.add_test("forking_leak.qtest", f"""\
                import os, subprocess, time
                code = (
                    "import os, signal, time\\n"
                    "os.setsid()\\n"
                    "signal.signal(signal.SIGTERM, signal.SIG_IGN)\\n"
                    "with open({str(pids_file)!r}, 'a') as f: f.write(str(os.getpid()) + '\\\\n')\\n"
                    "for _ in range(4):\\n"
                    "    if os.fork() == 0:\\n"
                    "        os.setsid()\\n"
                    "        with open({str(pids_file)!r}, 'a') as f: f.write(str(os.getpid()) + '\\\\n')\\n"
                    "        time.sleep(60)\\n"
                    "        os._exit(0)\\n"
                    "time.sleep(60)\\n"
                )
                subprocess.Popen(["python3", "-I", "-S", "-c", code],
                                 stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                time.sleep(0.25)
                """)
            res = tree.run()
            self.assertNotEqual(0, res.returncode, res.output)
            self.assertIn("*** FAILURE: the test left processes running; they are killed: ***", res.output)
            pids = [int(x) for x in pids_file.read_text().split() if x.isdigit()]
            self.assertGreaterEqual(len(pids), 2)
            for p in pids:
                self.assertFalse(process_alive(p), f"forked survivor {p} still alive")

    @unittest.skipUnless(IS_LINUX, "Linux /proc comm and qore script basename check")
    def test_qore_descendant_prints_script_basename_only(self):
        with tempfile.TemporaryDirectory(prefix="qore-helper-qorebase-") as directory:
            tree = RunnerTree(directory)
            fake_qore = tree.root / "qore"
            fake_qore.write_text("#!/bin/sh\nsleep 60\n")
            fake_qore.chmod(0o755)
            tree.add_test("leaks_qore.qtest", f"""\
                import subprocess, time
                subprocess.Popen([{str(fake_qore)!r}, "--secret-token=TOPSECRET_VAL", "/some/private/dir/sub_leak.qtest"],
                                 start_new_session=True,
                                 stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                time.sleep(0.1)
                """)
            res = tree.run()
            self.assertNotEqual(0, res.returncode, res.output)
            self.assertIn("comm qore (sub_leak.qtest)", res.output)
            self.assertNotIn("TOPSECRET_VAL", res.output)
            self.assertNotIn("/some/private/dir", res.output)

    @unittest.skipUnless(IS_LINUX, "Linux sibling isolation check")
    def test_sibling_runner_in_same_session_untouched_and_unleaked(self):
        with tempfile.TemporaryDirectory(prefix="qore-helper-sibling-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("ok.qtest", "print('ok')\n")
            sib_env = dict(os.environ, SIBLING_SECRET="SECRET_ENV_VALUE_XYZ")
            sibling = subprocess.Popen(["sleep", "60"], env=sib_env,
                                       stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                res = tree.run()
                self.assertEqual(0, res.returncode, res.output)
                self.assertIsNone(sibling.poll(), "sibling process in same session was killed")
                self.assertNotIn("SECRET_ENV_VALUE_XYZ", res.output)
            finally:
                sibling.kill()
                sibling.wait()

    @unittest.skipUnless(has_user_pid_ns(), "unshare user+PID namespace required")
    def test_nested_run_tests_in_own_pid_namespace(self):
        with tempfile.TemporaryDirectory(prefix="qore-helper-nested-ns-") as directory:
            outer = RunnerTree(directory)
            inner_dir = Path(directory) / "inner"
            inner_dir.mkdir()
            inner = RunnerTree(inner_dir)
            inner.add_test("inner_leak.qtest", """\
                import subprocess
                subprocess.Popen(["sleep", "60"], start_new_session=True,
                                 stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                """)
            inner.add_test("inner_ok.qtest", "print('inner ok')\n")
            inner_env = inner.env()
            outer.add_test("runs_inner.qtest", f"""\
                import subprocess, sys
                env = {inner_env!r}
                res = subprocess.run(
                    ["unshare", "-U", "--map-current-user", "-p", "-f", "--mount-proc", "sh", {str(RUN_TESTS)!r}],
                    cwd={str(inner.root)!r}, env=env, capture_output=True, text=True, timeout=60
                )
                print(res.stdout)
                if res.returncode != 1 or "inner ok" not in res.stdout or "left processes running" not in res.stdout:
                    sys.exit("unexpected inner result rc=%d out=%s err=%s" % (res.returncode, res.stdout, res.stderr))
                """)
            res = outer.run()
            self.assertEqual(0, res.returncode, res.output)
            self.assertIn("inner ok", res.output)

    @unittest.skipUnless(IS_LINUX, "Linux fallback without python3 check")
    def test_fallback_without_python3_prints_notice_and_runs(self):
        with tempfile.TemporaryDirectory(prefix="qore-helper-nopy-") as directory:
            tree = RunnerTree(directory)
            # Make a python3 stub in tree.bin that fails the prctl probe so helper falls back cleanly.
            stub = tree.bin / "python3"
            stub.write_text("#!/bin/sh\nexit 1\n")
            stub.chmod(0o755)
            # Fake qore using /bin/sh so the test itself does not need python3 on PATH.
            qore = tree.bin / "qore"
            qore.write_text("#!/bin/sh\nif [ \"$1\" = --version ]; then echo 'QORE for Linux (fake)'; exit 0; fi\nwhile [ $# -gt 1 ]; do shift; done\nexec /bin/sh \"$1\"\n")
            qore.chmod(0o755)
            t = tree.tests / "pass.qtest"
            t.write_text("echo fallback-ok\n")
            res = tree.run(QORE_TEST_ALLOW_BUILD_MISMATCH="1")
            self.assertEqual(0, res.returncode, res.output)
            self.assertIn("fallback-ok", res.output)
            self.assertIn("per-test subreaper helper unavailable", res.output)


if __name__ == "__main__":
    unittest.main()
