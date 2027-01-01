#!/usr/bin/env python3
"""Tests for the early fail-fast CI stage and whole-tree check list (qore#9395).

Verifies:
1. .gitlab-ci.yml defines the early-checks stage between build and test.
2. The early-checks job runs on build-perf's Release build, once, in the default execution mode,
   extends .not-nightly, uses the resolved Ubuntu amd64 digest image, and is
   gated into pipeline-passed.
3. Jobs in the test stage have explicit needs so they can start before early-checks finishes.
   Only pipeline-passed waits for early-checks.
4. examples/test/docker_test/whole-tree-checks.txt contains valid, unique repo
   paths including all initial required checks.
5. examples/test/docker_test/test-early-checks.sh runs .qtest (default execution mode), .py,
   i18n, and release-notes checks via ci-suites.sh, reports failures without
   short-circuiting remaining checks, and rejects missing or unsupported entries.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import shutil
import signal
import stat
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_ci_required_status import ci_blocks, needs, NOT_JOBS  # noqa: E402

IS_LINUX = os.path.isdir("/proc/self/task")

if IS_LINUX:
    import ctypes
    _LIBC = ctypes.CDLL(None, use_errno=True)
    _LIBC.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
    _LIBC.prctl.restype = ctypes.c_int
    _PR_SET_CHILD_SUBREAPER = 36

    def _enable_child_subreaper():
        _LIBC.prctl(_PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0)


def _has_user_pid_ns():
    unshare = shutil.which("unshare")
    if not unshare or not IS_LINUX:
        return False
    return subprocess.run(
        [unshare, "-U", "--map-current-user", "-p", "-f", "--mount-proc", "true"],
        capture_output=True,
    ).returncode == 0


def _wait_for_path(path, timeout=60.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if path.exists():
            return True
        time.sleep(0.02)
    return path.exists()


def _wait_for_pid_gone(pid, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return True
        if IS_LINUX:
            try:
                stat_txt = Path(f"/proc/{pid}/stat").read_text()
                if stat_txt.rsplit(") ", 1)[1].split(" ", 1)[0] in ("Z", "X", "x"):
                    return True
            except OSError:
                return True
        time.sleep(0.02)
    try:
        os.kill(pid, 0)
        return False
    except ProcessLookupError:
        return True

ROOT = Path(__file__).resolve().parents[3]
DOCKER = ROOT / "examples" / "test" / "docker_test"
CHECKS_FILE = DOCKER / "whole-tree-checks.txt"
SCRIPT = DOCKER / "test-early-checks.sh"

INITIAL_REQUIRED_CHECKS = (
    "examples/test/qlib/PrivilegedClassMembers/privileged-class-members.qtest",
    "examples/test/qore/misc/debug-builtin-guards.qtest",
    "examples/test/qore/misc/qlib-requires-by-name.qtest",
    "examples/test/qore/misc/live-provider-optin.qtest",
    "examples/test/qore/functions/user-functional-domains/QlibAllModulesLoad-1.qtest",
    "examples/test/qore/functions/user-functional-domains/QlibAllModulesLoad-2.qtest",
    "examples/test/qore/functions/user-functional-domains/qlib-restricted-callers.qtest",
    "examples/test/qlib/DebugCredentials/DebugCredentials.qtest",
    "examples/test/qore/security/sandbox-bind-policy.qtest",
    "examples/test/qlib/RestSchemaActions/RestSchemaTypeDigests.qtest",
    "examples/test/module-cpp-api/uncontrolled-api/member-accessor-domains.qtest",
    "examples/test/runner/test_program_state_domains.py",
    "examples/test/runner/test_libqore_exports.py",
    "examples/test/runner/test_assert_programs.py",
)


def parse_checks_file(path):
    entries = []
    for raw in path.read_text().splitlines():
        line = re.sub(r"#.*", "", raw).strip()
        if line:
            entries.append(line)
    return entries


def make_executable(path, content):
    path.write_text(content)
    path.chmod(path.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)


class CiEarlyChecksConfigTest(unittest.TestCase):
    def setUp(self):
        self.text, self.blocks = ci_blocks()

    def test_stages_order(self):
        stages_block = self.blocks["stages"]
        stages = re.findall(r"(?m)^  - (\S+)$", stages_block)
        self.assertIn("build", stages)
        self.assertIn("early-checks", stages)
        self.assertIn("test", stages)
        self.assertLess(stages.index("build"), stages.index("early-checks"))
        self.assertLess(stages.index("early-checks"), stages.index("test"))

    def test_early_checks_job_definition(self):
        self.assertIn("early-checks", self.blocks)
        block = self.blocks["early-checks"]
        self.assertRegex(block, r"(?m)^  extends: \.not-nightly$")
        self.assertRegex(block, r"(?m)^  stage: early-checks$")
        self.assertRegex(block, r"(?m)^  image: \$QORE_TEST_BASE_UBUNTU_AMD64_IMAGE$")
        self.assertRegex(block, r"(?m)^  services: \[\]$")
        self.assertRegex(block, r"(?m)^    QORE_EARLY_CHECKS_TEST_OPTS: '-penable-debug'$")
        self.assertIn("  timeout: 35 minutes\n", block)
        self.assertIn('    TEST_TIMEOUT: "900"\n', block)
        self.assertIn('    KUBERNETES_CPU_REQUEST: "4"\n', block)
        self.assertIn('    KUBERNETES_CPU_LIMIT: "8"\n', block)
        self.assertIn('    QORE_CI_MAX_TEST_JOBS: "8"\n', block)
        self.assertIn("test/docker_test/test-early-checks.sh", block)
        job_needs = needs(block)
        self.assertIn("resolve-qore-test-base-images", job_needs)
        self.assertIn("build-perf", job_needs)
        self.assertTrue(job_needs["build-perf"]["artifacts"])
        self.assertNotIn("build-ubuntu-amd64", job_needs)
        perf_needs = needs(self.blocks["test-perf"])
        self.assertIn("build-perf", perf_needs)
        self.assertTrue(perf_needs["build-perf"]["artifacts"])
        self.assertIn("tree-already-tested", job_needs)
        self.assertTrue(job_needs["tree-already-tested"]["optional"])

    def test_macos_shards_restore_one_required_build(self):
        build = self.blocks["build-macos"]
        test = self.blocks["test-macos"]
        self.assertNotIn("test-macos-trial", self.blocks)
        for block in (build, test):
            self.assertNotIn("allow_failure", block)
            self.assertIn("tree-tested-skip.sh", block)
        self.assertEqual({"tree-already-tested"}, set(needs(build)))
        self.assertIn("test-macos.sh --build", build)
        self.assertIn("      - macos-build.tar.*", build)
        self.assertIn("      - build/build.log", build)
        self.assertIn("    when: always", build)
        self.assertIn("    QORE_TEST_DURATION_PROFILE: test-macos", build)
        self.assertIn("    - !reference [build-macos, rules]", test)
        self.assertIn("  variables: !reference [build-macos, variables]", test)
        self.assertRegex(test, r"(?m)^  parallel: 2$")
        self.assertEqual({"optional": False, "artifacts": True}, needs(test)["build-macos"])
        self.assertIn("test-macos.sh --test", test)
        self.assertNotIn("skipping trial", test)
        self.assertEqual(3, test.count("${REPO_NAME}-macos-${CI_NODE_INDEX}"))
        for job in ("check-build-warnings", "pipeline-passed"):
            self.assertEqual({"optional": True, "artifacts": False}, needs(self.blocks[job])["build-macos"])
        self.assertNotIn("test-macos", needs(self.blocks["check-build-warnings"]))
        self.assertEqual({"optional": True, "artifacts": False}, needs(self.blocks["pipeline-passed"])["test-macos"])

    def test_test_stage_does_not_wait_for_early_checks(self):
        jobs = [name for name, body in self.blocks.items() if not name.startswith(".") and name not in NOT_JOBS
                and re.search(r"(?m)^  stage:\s*test$", body)]
        self.assertGreaterEqual(len(jobs), 15)
        for job in jobs:
            with self.subTest(job=job):
                # Without needs, GitLab waits for all earlier stages, including early-checks.
                self.assertRegex(self.blocks[job], r"(?m)^  needs:")
                self.assertNotIn("early-checks", needs(self.blocks[job]))

    def test_pipeline_passed_waits_for_early_checks_and_arm64(self):
        for distro in ("ubuntu", "alpine"):
            job = f"test-{distro}-arm64"
            self.assertEqual({"optional": True, "artifacts": False}, needs(self.blocks["pipeline-passed"])[job])
        # pipeline-passed must gate on early-checks
        passed_needs = needs(self.blocks["pipeline-passed"])
        self.assertIn("early-checks", passed_needs)
        self.assertTrue(passed_needs["early-checks"]["optional"])
        self.assertFalse(passed_needs["early-checks"]["artifacts"])

    def test_whole_tree_checks_list(self):
        self.assertTrue(CHECKS_FILE.is_file(), f"missing {CHECKS_FILE}")
        entries = parse_checks_file(CHECKS_FILE)
        self.assertEqual(len(entries), len(set(entries)), "duplicate entries in whole-tree-checks.txt")
        for entry in entries:
            self.assertTrue((ROOT / entry).is_file(), f"missing check file listed in whole-tree-checks.txt: {entry}")
            self.assertTrue(entry.endswith((".qtest", ".py")), f"unsupported check extension: {entry}")
        for required in INITIAL_REQUIRED_CHECKS:
            self.assertIn(required, entries)


class CiEarlyChecksScriptTest(unittest.TestCase):
    def _make_fixture(self, tmpdir, *, checks_text, qtest_rc=0, py_rc=0, i18n_rc=0, rn_rc=0, hdr_rc=0):
        root = Path(tmpdir)
        (root / "examples" / "test" / "docker_test").mkdir(parents=True)
        (root / "test").symlink_to(root / "examples" / "test")
        (root / "qlib").mkdir()
        (root / "bin").mkdir()
        (root / "doxygen").mkdir()
        (root / "tools").mkdir()
        (root / "build" / "qlib-qmod").mkdir(parents=True)
        (root / "build" / "modules" / "i18n").mkdir(parents=True)
        (root / "build" / "CMakeCache.txt").write_text("CMAKE_BUILD_TYPE:STRING=Release\n")
        (root / "build" / "qore-ci-build-artifact-info").write_text("qore_ci_build_artifact_info_version=1\n")

        # copy real script and ci-suites.sh / ci-job-processes.sh / ci-core-capture.sh
        for name in ("test-early-checks.sh", "ci-suites.sh", "ci-job-processes.sh", "ci-core-capture.sh",
                     "ci-resource-report.sh", "run-early-suites.py"):
            dst = root / "examples" / "test" / "docker_test" / name
            shutil.copy2(DOCKER / name, dst)
        make_executable(root / "examples" / "test" / "docker_test" / "print-ci-provenance.sh", "#!/bin/sh\nexit 0\n")
        make_executable(root / "examples" / "test" / "docker_test" / "ci-build-image-check.sh", "#!/bin/sh\nexit 0\n")

        log_file = root / "invocations.log"
        make_executable(
            root / "run_tests.sh",
            f"#!/bin/sh\necho \"run_tests:$QORE_TEST_OPTS:$*\" >> \"{log_file}\"\nexit {qtest_rc}\n",
        )
        make_executable(
            root / "build" / "qore",
            f"#!/bin/sh\necho \"qore:$*\" >> \"{log_file}\"\nexit {i18n_rc}\n",
        )
        (root / "bin" / "qore-data-provider-i18n").write_text("# stub\n")
        (root / "doxygen" / "check-release-notes.py").write_text(
            f"import pathlib, sys\n"
            f"with open({str(log_file)!r}, 'a') as f: f.write('release_notes\\n')\n"
            f"sys.exit({rn_rc})\n"
        )
        (root / "tools" / "qore-module-api-headers.py").write_text(
            f"import sys\n"
            f"with open({str(log_file)!r}, 'a') as f: f.write('module_api_headers\\n')\n"
            f"sys.exit({hdr_rc})\n"
        )
        (root / "examples" / "test" / "a.qtest").write_text("# stub qtest\n")
        (root / "examples" / "test" / "b.py").write_text(
            f"import os, sys\n"
            f"with open({str(log_file)!r}, 'a') as f: f.write('py:' + os.environ.get('QORE_TEST_BUILD_DIR', '') + '\\n')\n"
            f"sys.exit({py_rc})\n"
        )
        checks_file = root / "examples" / "test" / "docker_test" / "whole-tree-checks.txt"
        checks_file.write_text(checks_text)
        return root, log_file

    def _script_popen_kwargs(self, root, **extra):
        env = {
            "PATH": str(root / "bin") + os.pathsep + os.environ.get("PATH", "/usr/bin:/bin"),
            "QORE_SRC_DIR": str(root),
            "QORE_EARLY_CHECKS_BUILD_DIR": str(root / "build"),
            "ENV_FILE": str(root / "no-env.sh"),
            "QORE_TEST_OPTS": "-penable-debug",
            "QORE_EXCLUDE_PERF_TESTS": "1",
            "QORE_CI_JOB_TREE_ONLY": "1",
            "TMPDIR": str(root),
        }
        env.update(extra)
        kwargs = {
            "cwd": root,
            "env": env,
            "text": True,
            # the script ends only its own tree and session (QORE_CI_JOB_TREE_ONLY=1), never sibling tests running
            # beside it in the same container PID namespace; on Linux PR_SET_CHILD_SUBREAPER also adopts escaped
            # double-forked setsid() children under the script
            "start_new_session": True,
        }
        if IS_LINUX:
            kwargs["preexec_fn"] = _enable_child_subreaper
        return kwargs

    def _run_script(self, root, **extra):
        return subprocess.run(
            ["sh", str(root / "examples" / "test" / "docker_test" / "test-early-checks.sh")],
            capture_output=True,
            **self._script_popen_kwargs(root, **extra),
        )

    def test_root_hands_crash_directory_to_runner_before_gosu(self):
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, log_file = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\n")
            # Exercise the CI branch without requiring root or a system qore account.
            make_executable(root / "bin/id", '#!/bin/sh\ncase "$1" in -u) echo 0;; qore) exit 0;; esac\n')
            make_executable(root / "bin/chown", """#!/bin/sh
[ "$#" = 2 ] && [ "$1" = qore:qore ] && [ "$2" = "$QORE_SRC_DIR/crash-dumps" ] && [ -d "$2" ] || exit 1
touch "$2/.owned-by-qore"
""")
            make_executable(root / "bin/gosu", """#!/bin/sh
[ "$1" = qore:qore ] && [ -f "$QORE_SRC_DIR/crash-dumps/.owned-by-qore" ] || exit 1
shift
exec "$@"
""")
            res = self._run_script(root)
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)
            self.assertTrue((root / "crash-dumps/.owned-by-qore").exists())
            self.assertIn("run_tests:", log_file.read_text())

    def test_all_checks_pass(self):
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, log_file = self._make_fixture(
                tmpdir,
                checks_text="# comment\n\nexamples/test/a.qtest\nexamples/test/b.py  # inline\n",
            )
            res = self._run_script(root)
            self.assertEqual(0, res.returncode, res.stdout + "\n" + res.stderr)
            lines = log_file.read_text().splitlines()
            self.assertTrue(any(line == "run_tests:-penable-debug:examples/test/a.qtest"
                                for line in lines), lines)
            self.assertIn(f"py:{root / 'build'}", lines)
            checks = [line for line in lines if "--check-source-tree" in line]
            self.assertEqual(len(checks), 1, lines)
            for flag in ("--enable-debug", "--require-standard-locales", "--require-complete-locales"):
                self.assertIn(flag, checks[0].partition(":")[2].split())
            self.assertTrue(checks[0].endswith(f"-o {root}"), checks[0])
            self.assertFalse(any("--exec-mode" in line for line in lines), lines)
            self.assertIn("release_notes", lines)
            self.assertIn("module_api_headers", lines)

    def test_failure_still_runs_remaining_suites(self):
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, log_file = self._make_fixture(
                tmpdir,
                checks_text="examples/test/a.qtest\nexamples/test/b.py\n",
                qtest_rc=1,
            )
            res = self._run_script(root)
            self.assertNotEqual(0, res.returncode)
            lines = log_file.read_text().splitlines()
            # Python check, i18n check, and release notes still ran even though qtest failed
            self.assertIn(f"py:{root / 'build'}", lines)
            self.assertTrue(any("--check-source-tree" in line for line in lines), lines)
            self.assertFalse(any("--exec-mode" in line for line in lines), lines)
            self.assertIn("release_notes", lines)
            self.assertIn("module_api_headers", lines)

    def test_overlap_and_output(self):
        # Both commands must reach the barrier before either can finish. No timing comparison.
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, _ = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\nexamples/test/b.py\n")
            (root / "test/docker_test/ci-resource-report.sh").write_text("qore_ci_test_jobs() { echo 4; }\n")
            make_executable(root / "run_tests.sh", """#!/bin/sh
[ "$QORE_TEST_JOBS" = 2 ] || exit 5
echo qore-start
touch qore-ready
for i in $(seq 1 100); do
    if test -f python-ready; then echo qore-end; exit 0; fi
    sleep 0.05
done
exit 6
""")
            (root / "test/b.py").write_text("""from pathlib import Path
import time
print("python-start", flush=True)
Path("python-ready").touch()
for _ in range(100):
    if Path("qore-ready").exists():
        break
    time.sleep(0.05)
else:
    raise SystemExit(7)
print("python-end")
""")
            res = self._run_script(root)
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)
            for name in ("qore", "python"):
                self.assertIn(f"{name}-start\n{name}-end", res.stdout)

    def test_deadline_keeps_partial_output_and_fails_queued_checks(self):
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, log = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\nexamples/test/b.py\n")
            make_executable(root / "run_tests.sh", """#!/bin/sh
echo "FAIL prior-test"
echo "starting stuck-test" >&2
echo $$ > runner.pid
exec sleep 600
""")
            res = self._run_script(root, QORE_CI_MAX_TEST_JOBS="1", QORE_EARLY_CHECKS_TIMEOUT="10")
            self.assertNotEqual(0, res.returncode)
            self.assertIn("FAIL prior-test\nstarting stuck-test\n", res.stdout)
            self.assertIn("whole-tree Qore checks (run_tests.sh) FAILED (deadline reached while running)", res.stdout)
            self.assertIn("whole-tree Python check (examples/test/b.py) FAILED (deadline reached before start)",
                          res.stdout)
            self.assertIn("5 suites, 5 failed", res.stdout)
            self.assertNotIn("module_api_headers", log.read_text() if log.exists() else "")
            with self.assertRaises(ProcessLookupError):
                os.kill(int((root / "runner.pid").read_text()), 0)

    def test_signal_timeout_and_other_failures(self):
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, log = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\nexamples/test/b.py\n",
                                           rn_rc=3)
            make_executable(root / "run_tests.sh", "#!/bin/sh\nkill -TERM $$\n")
            (root / "test/b.py").write_text("import time\ntime.sleep(600)\n")
            # the limit applies to the checks that end by themselves too, which take more than a second on a loaded host
            res = self._run_script(root, TEST_TIMEOUT="10", QORE_CI_MAX_TEST_JOBS="1")
            self.assertNotEqual(0, res.returncode)
            self.assertIn("1 slots, 1 for Qore", res.stdout)
            self.assertIn("signal 15", res.stdout)
            self.assertIn("TIMEOUT after 10s", res.stdout)
            self.assertIn("5 suites, 3 failed", res.stdout)
            self.assertIn("module_api_headers", log.read_text())

    def test_missing_check_entry_fails_fast(self):
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, _ = self._make_fixture(tmpdir, checks_text="examples/test/does-not-exist.qtest\n")
            res = self._run_script(root)
            self.assertNotEqual(0, res.returncode)
            self.assertIn("does not exist", res.stderr)

    def test_process_beside_script_survives(self):
        # A foreign process started beside test-early-checks.sh AFTER qore_ci_mark_job_processes() (so not in
        # QORE_CI_JOB_PREEXISTING) must survive when the script finishes, including inside a CI container's private
        # PID namespace.
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, _ = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\n")
            make_executable(root / "run_tests.sh", """#!/bin/sh
touch "$QORE_SRC_DIR/in-script"
i=0
while [ $i -lt 300 ]; do
    [ -f "$QORE_SRC_DIR/sibling-ready" ] && exit 0
    sleep 0.02
    i=$((i + 1))
done
exit 9
""")
            out_path = root / "script.out"
            err_path = root / "script.err"
            with open(out_path, "w+", encoding="utf-8") as out_f, open(err_path, "w+", encoding="utf-8") as err_f:
                proc = subprocess.Popen(
                    ["sh", str(root / "examples" / "test" / "docker_test" / "test-early-checks.sh")],
                    stdout=out_f,
                    stderr=err_f,
                    **self._script_popen_kwargs(root),
                )
                sibling = None
                try:
                    self.assertTrue(_wait_for_path(root / "in-script"), "script did not reach run_tests.sh")
                    sibling = subprocess.Popen(
                        [sys.executable, "-I", "-S", "-c", "import time; time.sleep(600)"],
                        stdin=subprocess.DEVNULL,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        start_new_session=True,
                    )
                    (root / "sibling-ready").touch()
                    proc.wait(timeout=30)
                    out_f.flush()
                    err_f.flush()
                    combined = out_path.read_text(encoding="utf-8", errors="replace") + err_path.read_text(
                        encoding="utf-8", errors="replace"
                    )
                    self.assertEqual(0, proc.returncode, combined)
                    self.assertIsNone(sibling.poll(), "foreign sibling process was killed by test-early-checks.sh")
                    os.kill(sibling.pid, 0)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=5)
                    if sibling is not None:
                        if sibling.poll() is None:
                            sibling.kill()
                        sibling.wait(timeout=5)

    def test_escaped_child_of_script_is_ended(self):
        # An escaped double-forked child spawned by test-early-checks.sh (calling setsid() on Linux, adopted via
        # PR_SET_CHILD_SUBREAPER; keeping the script's process group on macOS) must be ended by
        # qore_ci_end_job_processes() and fail the script, while a foreign sibling beside it survives.
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-") as tmpdir:
            root, _ = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\n")
            use_setsid = "True" if IS_LINUX else "False"
            make_executable(root / "run_tests.sh", f"""#!/bin/sh
{sys.executable} -I -S -c '
import os, subprocess, sys
if os.fork() == 0:
    if {use_setsid}:
        os.setsid()
    p = subprocess.Popen(
        [sys.executable, "-I", "-S", "-c", "import time; time.sleep(600)"],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    with open(os.path.join(os.environ["QORE_SRC_DIR"], "escaped.pid"), "w") as f:
        f.write(str(p.pid))
    os._exit(0)
'
i=0
while [ $i -lt 100 ] && [ ! -s "$QORE_SRC_DIR/escaped.pid" ]; do
    sleep 0.02
    i=$((i + 1))
done
touch "$QORE_SRC_DIR/in-script"
i=0
while [ $i -lt 300 ]; do
    [ -f "$QORE_SRC_DIR/sibling-ready" ] && exit 0
    sleep 0.02
    i=$((i + 1))
done
exit 9
""")
            out_path = root / "script.out"
            err_path = root / "script.err"
            with open(out_path, "w+", encoding="utf-8") as out_f, open(err_path, "w+", encoding="utf-8") as err_f:
                proc = subprocess.Popen(
                    ["sh", str(root / "examples" / "test" / "docker_test" / "test-early-checks.sh")],
                    stdout=out_f,
                    stderr=err_f,
                    **self._script_popen_kwargs(root),
                )
                sibling = None
                escaped_pid = None
                try:
                    self.assertTrue(_wait_for_path(root / "in-script"), "script did not reach run_tests.sh")
                    escaped_pid = int((root / "escaped.pid").read_text().strip())
                    sibling = subprocess.Popen(
                        [sys.executable, "-I", "-S", "-c", "import time; time.sleep(600)"],
                        stdin=subprocess.DEVNULL,
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL,
                        start_new_session=True,
                    )
                    (root / "sibling-ready").touch()
                    proc.wait(timeout=30)
                    out_f.flush()
                    err_f.flush()
                    combined = out_path.read_text(encoding="utf-8", errors="replace") + err_path.read_text(
                        encoding="utf-8", errors="replace"
                    )
                    self.assertNotEqual(0, proc.returncode, combined)
                    self.assertIn("*** ERROR: processes the job started are still running; they are killed: ***",
                                  combined)
                    self.assertIn(f"pid {escaped_pid}:", combined)
                    self.assertTrue(_wait_for_pid_gone(escaped_pid),
                                    f"escaped child pid {escaped_pid} survived test-early-checks.sh")
                    self.assertIsNone(sibling.poll(), "foreign sibling process was killed by test-early-checks.sh")
                    os.kill(sibling.pid, 0)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait(timeout=5)
                    if escaped_pid is not None:
                        try:
                            os.kill(escaped_pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                    if sibling is not None:
                        if sibling.poll() is None:
                            sibling.kill()
                        sibling.wait(timeout=5)

    @unittest.skipUnless(_has_user_pid_ns(),
                         "unshare -U --map-current-user -p -f --mount-proc not permitted here")
    def test_private_pid_namespace_spares_sibling_and_ends_escaped_child(self):
        # Exercises the exact CI container failure mode locally inside a private PID namespace where
        # qore_ci_in_own_pid_namespace() returns true: a post-mark sibling survives while a setsid() orphan
        # spawned by test-early-checks.sh is caught and killed.
        with tempfile.TemporaryDirectory(prefix="qore-early-checks-ns-") as tmpdir:
            root, _ = self._make_fixture(tmpdir, checks_text="examples/test/a.qtest\n")
            make_executable(root / "run_tests.sh", f"""#!/bin/sh
if [ "${{SPAWN_ESCAPED:-0}}" = 1 ]; then
    {sys.executable} -I -S -c '
import os, subprocess, sys
if os.fork() == 0:
    os.setsid()
    p = subprocess.Popen(
        [sys.executable, "-I", "-S", "-c", "import time; time.sleep(600)"],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    )
    with open(os.path.join(os.environ["QORE_SRC_DIR"], "escaped.pid"), "w") as f:
        f.write(str(p.pid))
    os._exit(0)
'
    i=0
    while [ $i -lt 100 ] && [ ! -s "$QORE_SRC_DIR/escaped.pid" ]; do
        sleep 0.02
        i=$((i + 1))
    done
fi
touch "$QORE_SRC_DIR/in-script"
i=0
while [ $i -lt 300 ]; do
    [ -f "$QORE_SRC_DIR/sibling-ready" ] && exit 0
    sleep 0.02
    i=$((i + 1))
done
exit 9
""")
            driver = r'''
import ctypes, os, signal, subprocess, sys, time
from pathlib import Path

root = Path(sys.argv[1])
libc = ctypes.CDLL(None, use_errno=True)
libc.prctl.argtypes = [ctypes.c_int, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_ulong]
libc.prctl.restype = ctypes.c_int

def enable_subreaper():
    libc.prctl(36, 1, 0, 0, 0)

def wait_for(path, timeout=60.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if path.exists():
            return True
        time.sleep(0.02)
    return path.exists()

def wait_gone(pid, timeout=5.0):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            reaped, _ = os.waitpid(pid, os.WNOHANG)
            if reaped == pid:
                return True
        except ChildProcessError:
            pass
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return True
        try:
            stat_txt = Path(f"/proc/{pid}/stat").read_text()
            if stat_txt.rsplit(") ", 1)[1].split(" ", 1)[0] in ("Z", "X", "x"):
                return True
        except OSError:
            return True
        time.sleep(0.02)
    return False

for spawn_escaped in (False, True):
    for name in ("in-script", "sibling-ready", "escaped.pid"):
        p = root / name
        if p.exists():
            p.unlink()
    env = {
        "PATH": str(root / "bin") + os.pathsep + os.environ.get("PATH", "/usr/bin:/bin"),
        "QORE_SRC_DIR": str(root),
        "QORE_EARLY_CHECKS_BUILD_DIR": str(root / "build"),
        "ENV_FILE": str(root / "no-env.sh"),
        "QORE_TEST_OPTS": "-penable-debug",
        "QORE_EXCLUDE_PERF_TESTS": "1",
        "QORE_CI_JOB_TREE_ONLY": "1",
        "SPAWN_ESCAPED": "1" if spawn_escaped else "0",
        "TMPDIR": str(root),
    }
    # a file, not a pipe: nobody reads the output while the script is waited for, and a new pipe holds only one or two
    # pages when the user has many pipes (/proc/sys/fs/pipe-user-pages-soft), so that the script would block
    out_path = root / "script.out"
    with open(out_path, "w") as out_f:
        proc = subprocess.Popen(
            ["sh", str(root / "examples/test/docker_test/test-early-checks.sh")],
            cwd=root, env=env, stdout=out_f, stderr=subprocess.STDOUT,
            start_new_session=True, preexec_fn=enable_subreaper,
        )
    sibling = None
    try:
        assert wait_for(root / "in-script"), (f"did not reach run_tests.sh (escaped={spawn_escaped}): "
            + out_path.read_text(errors="replace"))
        sibling = subprocess.Popen(
            [sys.executable, "-I", "-S", "-c", "import time; time.sleep(600)"],
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
            start_new_session=True,
        )
        (root / "sibling-ready").touch()
        proc.wait(timeout=30)
        combined = out_path.read_text(errors="replace")
        assert sibling.poll() is None, f"sibling killed (escaped={spawn_escaped}): {combined}"
        os.kill(sibling.pid, 0)
        if spawn_escaped:
            assert proc.returncode != 0, f"expected failure for escaped child: {combined}"
            escaped_pid = int((root / "escaped.pid").read_text().strip())
            assert f"pid {escaped_pid}:" in combined, combined
            assert wait_gone(escaped_pid), f"escaped child {escaped_pid} still alive"
        else:
            assert proc.returncode == 0, f"expected exit 0: {combined}"
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=5)
        if sibling is not None:
            if sibling.poll() is None:
                sibling.kill()
            sibling.wait(timeout=5)
print("PRIVATE_NS_OK")
'''
            res = subprocess.run(
                ["unshare", "-U", "--map-current-user", "-p", "-f", "--mount-proc",
                 sys.executable, "-I", "-c", driver, str(root)],
                capture_output=True, text=True, timeout=60,
            )
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)
            self.assertIn("PRIVATE_NS_OK", res.stdout)


if __name__ == "__main__":
    unittest.main()
