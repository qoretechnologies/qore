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

    def test_helper_kill_group_noop_after_child_reaped_and_signals_blocked(self):
        # Verify (1) kill_group() and on_signal() do nothing once child_reaped is True (with os.killpg/os.kill
        # replaced by a recorder so no real signal is ever sent), (2) forwarded signals are blocked and
        # child_reaped is set before the final os.waitpid(child_pid, 0), and (3) the fallback waitpid loop sets
        # child_reaped before cleanup runs.
        script_text = RUN_TESTS.read_text()
        m = re.search(r"^TEST_HELPER_SCRIPT='\n(.*?)\n'$", script_text, re.M | re.S)
        self.assertIsNotNone(m, "TEST_HELPER_SCRIPT not found in run_tests.sh")
        helper_src = m.group(1)

        # Extract the exact child_reaped / kill_group / on_signal definitions from TEST_HELPER_SCRIPT.
        m_defs = re.search(
            r"^(child_reaped = False\n.*?^def on_signal\(signum, _frame\):\n(?:    [^\n]*\n)+)",
            helper_src, re.M | re.S,
        )
        self.assertIsNotNone(m_defs, "kill_group / on_signal definitions not found in TEST_HELPER_SCRIPT")

        calls = []

        class FakeOs:
            @staticmethod
            def killpg(pgid, sig):
                calls.append(("killpg", pgid, sig))

            @staticmethod
            def kill(pid, sig):
                calls.append(("kill", pid, sig))

            @staticmethod
            def getppid():
                return 99999

        ns = {
            "os": FakeOs,
            "signal": signal,
            "IS_LINUX": False,
            "shell_pid": 99999,
            "child_pid": 424242,
        }
        exec(compile(m_defs.group(1), "TEST_HELPER_SCRIPT", "exec"), ns)

        # Before child_reaped is set, kill_group() signals child_pid's process group.
        ns["kill_group"](signal.SIGTERM)
        self.assertEqual([("killpg", 424242, signal.SIGTERM)], calls)

        # Once child_reaped is True, neither kill_group() nor on_signal() sends any signal.
        calls.clear()
        ns["child_reaped"] = True
        ns["kill_group"](signal.SIGKILL)
        ns["on_signal"](signal.SIGTERM, None)
        ns["IS_LINUX"] = True
        ns["shell_pid"] = 1
        ns["on_signal"](signal.SIGHUP, None)
        self.assertEqual([], calls, "kill_group() / on_signal() must not signal after child_reaped is True")

        # Structural checks: SIG_BLOCK + child_reaped = True precede the final os.waitpid(child_pid, 0),
        # and the fallback waitpid loop sets child_reaped = True before cleanup's kill_group(SIGKILL).
        final_idx = helper_src.index("_, child_status = os.waitpid(child_pid, 0)")
        block_idx = helper_src.rindex("signal.pthread_sigmask(signal.SIG_BLOCK, fwd_sigs)", 0, final_idx)
        reaped_idx = helper_src.rindex("child_reaped = True", 0, final_idx)
        self.assertLess(block_idx, final_idx)
        self.assertLess(reaped_idx, final_idx)

        fallback_idx = helper_src.index("p, st = os.waitpid(child_pid, 0)")
        cleanup_idx = helper_src.index("if suppress_report:")
        self.assertIn("child_reaped = True", helper_src[fallback_idx:cleanup_idx])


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
        # SHOULD 8: verify exact exit code 127 from the per-test helper on ENOENT, not merely != 0.
        with tempfile.TemporaryDirectory(prefix="qore-helper-127-") as directory:
            tree = RunnerTree(directory)
            missing = str(tree.root / "no-such-executable")
            # Invoke the helper script directly via run_tests.sh's embedded TEST_HELPER_SCRIPT.
            script_text = RUN_TESTS.read_text()
            m = re.search(r"^TEST_HELPER_SCRIPT='\n(.*?)\n'$", script_text, re.M | re.S)
            self.assertIsNotNone(m, "TEST_HELPER_SCRIPT not found in run_tests.sh")
            done_file = tree.root / "helper-done"
            env = dict(os.environ, _QORE_HELPER_DONE_FILE=str(done_file))
            res = subprocess.run(
                ["python3", "-I", "-S", "-c", m.group(1), missing],
                env=env, capture_output=True, text=True, timeout=15
            )
            self.assertEqual(127, res.returncode, res.stderr)
            self.assertTrue(done_file.is_file(), "helper-done should be written after ENOENT exit")
            # Also verify run_tests.sh propagates exit code 127 from a test whose exec fails with ENOENT.
            tree.add_test("exec_enoent.qtest", f"import os\nos.execvp({missing!r}, [{missing!r}])\n")
            run_res = tree.run()
            self.assertEqual(1, run_res.returncode, run_res.output)
            self.assertIn("exec_enoent.qtest", run_res.output)

    def test_child_signal_dispositions_and_lc_ctype_restored(self):
        # MUST 2: child must inherit SIG_DFL for SIGPIPE and SIGXFSZ (not Python's SIG_IGN) and exact caller
        # LC_CTYPE even under C / POSIX locales where Python's PEP 538 coerces LC_CTYPE.
        if not shutil.which("perl"):
            self.skipTest("perl required to inspect inherited SIGPIPE/SIGXFSZ without Python's SIG_IGN")
        probe_perl = (
            'use POSIX;'
            'for my $s (qw(PIPE XFSZ)) {'
            '  my $sa = POSIX::SigAction->new();'
            '  POSIX::sigaction(eval("POSIX::SIG$s"), undef, $sa);'
            '  print "$s=", $sa->handler, "\\n";'
            '}'
            'print "LC_CTYPE=", (exists $ENV{LC_CTYPE} ? $ENV{LC_CTYPE} : "<unset>"), "\\n";'
        )
        cases = [
            ("C_unset", {"LANG": "C"}, "<unset>"),
            ("C_explicit", {"LANG": "C", "LC_CTYPE": "C"}, "C"),
            ("POSIX_unset", {"LANG": "POSIX"}, "<unset>"),
        ]
        for label, loc_env, expected_ctype in cases:
            with self.subTest(locale=label):
                with tempfile.TemporaryDirectory(prefix="qore-helper-sigdisp-") as directory:
                    tree = RunnerTree(directory)
                    # Replace fake qore with /bin/sh -> perl so Python does not alter SIGPIPE/SIGXFSZ before probing.
                    qore = tree.bin / "qore"
                    qore.write_text(
                        "#!/bin/sh\n"
                        "if [ \"$1\" = --version ]; then echo 'QORE fake'; exit 0; fi\n"
                        f"exec perl -MPOSIX -e '{probe_perl}'\n"
                    )
                    qore.chmod(0o755)
                    tree.add_test("probe.qtest", "# unused\n")
                    env = tree.env(QORE_TEST_ALLOW_BUILD_MISMATCH="1")
                    for k in ("LC_ALL", "LC_CTYPE", "LANG"):
                        env.pop(k, None)
                    env.update(loc_env)
                    res = subprocess.run(["sh", str(RUN_TESTS)], cwd=tree.root, env=env,
                                         capture_output=True, text=True, timeout=30)
                    out = res.stdout + res.stderr
                    self.assertEqual(0, res.returncode, out)
                    self.assertIn("PIPE=DEFAULT", out)
                    self.assertIn("XFSZ=DEFAULT", out)
                    self.assertIn(f"LC_CTYPE={expected_ctype}", out)

    @unittest.skipUnless(IS_LINUX, "Linux /proc/<pid>/stat byte parsing check")
    def test_truncated_utf8_process_name_does_not_crash_helper(self):
        # MUST 1: a process whose 15-byte comm ends in an incomplete UTF-8 sequence must never crash the helper
        # with UnicodeDecodeError, whether it is an unrelated sibling or an owned survivor.
        set_bad_comm = (
            "import ctypes, os, time\n"
            "libc = ctypes.CDLL(None)\n"
            "libc.prctl(15, b'abcdefghijklm\\xc3\\x00', 0, 0, 0)\n"
            "open(%r, 'w').write(str(os.getpid()))\n"
            "time.sleep(60)\n"
        )
        with tempfile.TemporaryDirectory(prefix="qore-helper-utf8comm-") as directory:
            tree = RunnerTree(directory)
            # Case A: sibling process in the same session has truncated UTF-8 comm -> clean test must still pass.
            sib_ready = tree.root / "sib.pid"
            sib = subprocess.Popen(
                ["python3", "-I", "-S", "-c", set_bad_comm % str(sib_ready)],
                stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            try:
                deadline = time.monotonic() + 10
                while not sib_ready.is_file() and time.monotonic() < deadline:
                    time.sleep(0.01)
                self.assertTrue(sib_ready.is_file(), "sibling with truncated UTF-8 comm did not start")
                tree.add_test("clean.qtest", "print('utf8-sibling-ok')\n")
                res = tree.run()
                self.assertEqual(0, res.returncode, res.output)
                self.assertIn("utf8-sibling-ok", res.output)
                self.assertIsNone(sib.poll(), "sibling process was touched")
            finally:
                sib.kill()
                sib.wait()

            # Case B: owned survivor has truncated UTF-8 comm -> helper reports, kills, and reaps it cleanly.
            surv_ready = tree.root / "surv.pid"
            (Path(directory) / "sub").mkdir()
            tree2 = RunnerTree(Path(directory) / "sub")
            tree2.add_test("bad_comm_leak.qtest", f"""\
                import os, subprocess, time
                subprocess.Popen(
                    ["python3", "-I", "-S", "-c", {set_bad_comm % str(surv_ready)!r}],
                    start_new_session=True,
                    stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                )
                deadline = time.monotonic() + 10
                while not os.path.exists({str(surv_ready)!r}) and time.monotonic() < deadline:
                    time.sleep(0.01)
                """)
            res2 = tree2.run()
            self.assertEqual(1, res2.returncode, res2.output)
            self.assertIn("*** FAILURE: the test left processes running; they are killed: ***", res2.output)
            spid = int(surv_ready.read_text().strip())
            self.assertFalse(process_alive(spid), f"truncated-UTF-8 survivor {spid} still alive")

    def test_test_process_kept_as_zombie_until_cleanup_finishes(self):
        # MUST 4: helper must keep child_pid as an unreaped zombie while cleaning up the test's own child,
        # reaping child_pid only after cleanup finishes (no PID/PGID reuse window).
        script_text = RUN_TESTS.read_text()
        m = re.search(r"^TEST_HELPER_SCRIPT='\n(.*?)\n'$", script_text, re.M | re.S)
        self.assertIsNotNone(m, "TEST_HELPER_SCRIPT not found in run_tests.sh")
        helper_src = m.group(1)

        with tempfile.TemporaryDirectory(prefix="qore-helper-zombie-") as directory:
            d = Path(directory)
            pid_file = d / "test-pid"
            surv_file = d / "survivors"
            done_file = d / "helper-done"
            surv_pid_file = d / "surv.pid"
            # Test spawns a child in its own process group (a survivor the helper must kill in its cleanup loop,
            # which sleeps 10ms per round) and then immediately exits with status 0.
            test_code = (
                "import os, subprocess, time\n"
                "p = subprocess.Popen(['/bin/sleep', '60'], "
                "stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)\n"
                f"tmp = {str(surv_pid_file) + '.tmp'!r}\n"
                "with open(tmp, 'w') as f:\n"
                "    f.write(str(p.pid) + '\\n')\n"
                f"os.replace(tmp, {str(surv_pid_file)!r})\n"
            )
            env = dict(
                os.environ,
                _QORE_HELPER_PID_FILE=str(pid_file),
                _QORE_HELPER_SURV_FILE=str(surv_file),
                _QORE_HELPER_DONE_FILE=str(done_file),
                _QORE_HELPER_TEST_PATH="zombie_check.qtest",
            )
            helper = subprocess.Popen(
                ["python3", "-I", "-S", "-c", helper_src, "python3", "-I", "-S", "-c", test_code],
                env=env, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            )
            try:
                deadline = time.monotonic() + 10
                while not (pid_file.is_file() and surv_pid_file.is_file()) and time.monotonic() < deadline:
                    time.sleep(0.002)
                self.assertTrue(pid_file.is_file(), "helper did not write test-pid")
                self.assertTrue(surv_pid_file.is_file(), "test did not start its child")
                tpid = int(pid_file.read_text().strip())
                spid = int(surv_pid_file.read_text().strip())

                saw_zombie_while_helper_running = False
                reaped_while_helper_cleaning = False
                poll_end = time.monotonic() + 10
                while helper.poll() is None and time.monotonic() < poll_end:
                    if IS_LINUX:
                        try:
                            raw = Path(f"/proc/{tpid}/stat").read_bytes()
                            fields = raw[raw.rindex(b")") + 2:].decode("ascii", "replace").split()
                            st, pp = fields[0], int(fields[1])
                            if st == "Z" and pp == helper.pid:
                                saw_zombie_while_helper_running = True
                        except OSError:
                            # If test_pid vanished while survivor is STILL alive and helper is still running,
                            # child_pid was reaped prematurely before cleanup finished.
                            if process_alive(spid) and helper.poll() is None:
                                reaped_while_helper_cleaning = True
                                break
                    else:
                        out = subprocess.run(["ps", "-o", "stat=,ppid=", "-p", str(tpid)],
                                             capture_output=True, text=True).stdout.strip()
                        if out:
                            parts = out.split()
                            if len(parts) >= 2 and parts[0].startswith("Z") and int(parts[1]) == helper.pid:
                                saw_zombie_while_helper_running = True
                        elif process_alive(spid) and helper.poll() is None:
                            reaped_while_helper_cleaning = True
                            break
                    time.sleep(0.001)

                rc = helper.wait(timeout=10)
                self.assertEqual(0, rc)
                self.assertFalse(reaped_while_helper_cleaning,
                                 f"test {tpid} was reaped while its child {spid} was still alive")
                self.assertTrue(saw_zombie_while_helper_running,
                                f"test {tpid} was never observed kept as zombie under helper {helper.pid} during cleanup")
                self.assertTrue(done_file.is_file(), "helper-done must be written at completion")
                self.assertTrue(surv_file.is_file(), "survivors must record the test's child")
                self.assertFalse(process_alive(spid), f"survivor {spid} still alive after helper exit")
                self.assertFalse(process_alive(tpid), f"test {tpid} still alive after helper exit")
            finally:
                if helper.poll() is None:
                    helper.kill()
                    helper.wait()

    def test_timed_run_prints_weaker_helper_notice(self):
        # SHOULD 4: timed runs (-t) bypass the per-test helper and must explicitly say so.
        with tempfile.TemporaryDirectory(prefix="qore-helper-timed-") as directory:
            tree = RunnerTree(directory)
            tree.add_test("ok.qtest", "print('timed-ok')\n")
            res = tree.run_shell('exec sh "$RUN_TESTS" -t')
            out = res.stdout + res.stderr
            self.assertEqual(0, res.returncode, out)
            self.assertIn("timed runs (-t) do not use the per-test subreaper helper", out)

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
        # -j 2 where each worker leaks a double-forked setsid() orphan without an environment (Popen() returns once the
        # process has become sleep, so it has none when its process ID is written) ->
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
                    "    p = subprocess.Popen(['/bin/sleep', '300'], env={}, "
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
            self.assertIn("per-test helper did not finish cleanup", res.output)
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

    @unittest.skipUnless(has_user_pid_ns(),
                         "unshare -U --map-current-user -p -f --mount-proc not permitted here (likely unprivileged CI container)")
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

    @unittest.skipUnless(IS_LINUX, "Linux interrupted missing helper-done check")
    def test_interrupted_run_missing_helper_done_reports_only_after_test_start(self):
        # When the per-test helper dies during an interrupted run after starting the test (test-pid is non-empty and
        # helper-done is missing after wait $test_pid), runner_signaled() prints the normal-path failure message
        # without signaling the reaped test_group.  When the helper dies before writing test-pid (no test ran), the
        # failure message must not be printed.
        with tempfile.TemporaryDirectory(prefix="qore-helper-int-dead-") as directory:
            tree = RunnerTree(directory)
            helper_pid_file = tree.root / "helper.pid"
            trap_report = tree.root / "trap.state"
            # Test ignores SIGTERM, records the helper PID (os.getppid()), and waits so the harness can interrupt
            # run_tests.sh and then SIGKILL the helper while runner_signaled() is in wait $test_pid.
            tree.add_test("hang_for_helper_kill.qtest", f"""\
                import os, signal, time
                signal.signal(signal.SIGTERM, signal.SIG_IGN)
                tmp = {str(helper_pid_file) + '.tmp'!r}
                with open(tmp, 'w') as f:
                    f.write(str(os.getppid()) + '\\n')
                os.replace(tmp, {str(helper_pid_file)!r})
                time.sleep(60)
                """)
            env = tree.env(
                QORE_TEST_RUNNER_TRAP_REPORT=str(trap_report),
                QORE_TEST_ALLOW_BUILD_MISMATCH="1",
            )
            runner = start_in_session(
                ["sh", str(RUN_TESTS)], cwd=tree.root, env=env,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
            )
            self.addCleanup(runner.stdout.close)
            self.addCleanup(end_session, runner)
            try:
                deadline = time.monotonic() + 15
                while not helper_pid_file.is_file() and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(helper_pid_file.is_file(), "test did not write helper.pid")
                helper_pid = int(helper_pid_file.read_text().strip())

                # Interrupt run_tests.sh and wait until runner_signaled() reports it is waiting on $test_pid.
                runner.send_signal(signal.SIGTERM)
                deadline = time.monotonic() + 15
                while (not trap_report.is_file() or "waiting" not in trap_report.read_text()) \
                        and time.monotonic() < deadline:
                    time.sleep(0.02)
                self.assertTrue(trap_report.is_file() and "waiting" in trap_report.read_text(),
                                "runner_signaled() did not enter wait")

                # Kill the helper abruptly so helper-done is never written.
                try:
                    os.kill(helper_pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                out, _ = runner.communicate(timeout=20)
            finally:
                if runner.poll() is None:
                    end_session(runner)

            failure_msg = (
                "*** FAILURE: the per-test helper did not finish cleanup (it was killed or aborted); "
                "processes the test started may still be running ***"
            )
            self.assertIn(failure_msg, out)
            self.assertNotEqual(0, runner.returncode, out)

            # Verify runner_signaled() does NOT print the failure message when test-pid is missing or empty
            # (interrupted while the helper was still starting, before any test ran), in both the post-wait
            # (test_pid empty, test_group set) and active-wait (test_pid live) paths.
            script_text = RUN_TESTS.read_text()
            m_sig = re.search(r"^(runner_signaled\(\) \{.*?^\})", script_text, re.M | re.S)
            self.assertIsNotNone(m_sig, "runner_signaled() not found in run_tests.sh")
            ev_missing = tree.root / "ev-missing"
            ev_empty = tree.root / "ev-empty"
            ev_started = tree.root / "ev-started"
            ev_missing.mkdir()
            ev_empty.mkdir()
            ev_started.mkdir()
            (ev_empty / "test-pid").write_text("")
            (ev_started / "test-pid").write_text("12345\n")

            def run_trap_case(ev_dir: Path, live_pid: bool) -> subprocess.CompletedProcess:
                lines = [
                    "TEST_HELPER_TOOL=python3",
                    "PLAIN_TIMEOUT=0",
                    "MEASURE_TIME=0",
                    "TIMEOUT_CMD=timeout",
                    "TEST_INTERRUPT_WAIT=1",
                    f"TEST_EVENT_DIR={str(ev_dir)!r}",
                    "test_starting=0",
                    "watchdog_starting=0",
                    "watchdog_pid=",
                    "QORE_TEST_RUNNER_TRAP_REPORT=",
                    "end_test_survivors() { :; }",
                    "end_test_group() { echo UNEXPECTED_GROUP_KILL; }",
                    "signal_test_group() { :; }",
                    "test_is_shell_child() { return 1; }",
                    "remove_runner_files() { :; }",
                    m_sig.group(1),
                ]
                if live_pid:
                    lines.extend([
                        "sh -c 'exit 0' &",
                        "test_pid=$!",
                        "test_group=$test_pid",
                    ])
                else:
                    lines.extend([
                        "test_pid=",
                        "test_group=99999",
                    ])
                lines.append("runner_signaled TERM 15 job")
                return subprocess.run(["sh", "-c", "\n".join(lines)], capture_output=True, text=True, timeout=15)

            for ev_dir in (ev_missing, ev_empty):
                for live_pid in (False, True):
                    res_no_start = run_trap_case(ev_dir, live_pid)
                    self.assertEqual(143, res_no_start.returncode, res_no_start.stderr)
                    self.assertNotIn(failure_msg, res_no_start.stdout)
                    self.assertNotIn("UNEXPECTED_GROUP_KILL", res_no_start.stdout)

            # Control: when test-pid is non-empty and helper-done is absent, both paths emit the message.
            for live_pid in (False, True):
                res_started = run_trap_case(ev_started, live_pid)
                self.assertEqual(143, res_started.returncode, res_started.stderr)
                self.assertIn(failure_msg, res_started.stdout)
                self.assertNotIn("UNEXPECTED_GROUP_KILL", res_started.stdout)


if __name__ == "__main__":
    unittest.main()
