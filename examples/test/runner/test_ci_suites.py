#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
# documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
# rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
# persons to whom the Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
# Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
# WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
# COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
# OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
"""A CI job runs all of its test suites and ends with a summary of the failing ones (batch rule v9.2 B)

The CI scripts run their suites with qore_ci_suite (examples/test/docker_test/ci-suites.sh): a failing suite does not
stop the next one, also under set -e, and qore_ci_suites_summary prints every failing suite with its failing tests and
fails the job.  In pipeline 70914 test-macos stopped at a failure of the runner checks and ran no qtest.
"""

import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
DOCKER = ROOT / "examples" / "test" / "docker_test"
SUITES = DOCKER / "ci-suites.sh"
CI = ROOT / ".gitlab-ci.yml"

# the CI scripts that run test suites, with the suites that each must run through qore_ci_suite
SUITE_SCRIPTS = {
    DOCKER / "test-ubuntu.sh": ['run-mongodb-cpp-tests.sh" "${QORE_SRC_DIR}/build"', "./run_tests.sh"],
    DOCKER / "test-alpine.sh": ['run-mongodb-cpp-tests.sh" "${QORE_SRC_DIR}/build"', "./run_tests.sh"],
    DOCKER / "test-macos.sh": [
        "check-stack-usage.py",
        "test_aot_link_config.AotLinkConfigTest.test_pkgconfig_interfaces_and_configuration_specific_imports_link",
        "test_loaded_libqore.LoadedLibqoreTest", 'run-mongodb-cpp-tests.sh" "${BUILD_DIR}"', "./run_tests.sh",
    ],
    DOCKER / "test-cmake.sh": [
        "-s examples/test/cmake", "-s examples/test/runner", "examples/test/docker_test/runner-shard.py",
        "test_call_allocations.py",
    ],
    DOCKER / "test-perf.sh": ["./run_tests.sh -P"],
    DOCKER / "test-early-checks.sh": [
        "./run_tests.sh ${QTEST_LIST}",
        "qore-data-provider-i18n",
        "check-release-notes.py",
        "qore-module-api-headers.py",
    ],
    DOCKER / "test-tsan.sh": ["./run_tests.sh ${TSAN_TESTS}", 'test -z "${REPORTS}"'],
    DOCKER / "check-docs.sh": ["test_module_release_notes.py", "check-module-release-notes.py",
                               "test_release_notes.py", "test_release_notes_tool.py", "check-release-notes.py",
                               "test_module_mainpage_layout.py",
                               "check-module-mainpage.py", "check-rendered-refs.py"],
    ROOT / "examples" / "test" / "cpp" / "run-sanitizers.sh": ['"$out/core-$name"'],
    DOCKER / "build-perf.sh": ["check-stack-usage.py", "check-hot-inlining.py"],
    DOCKER / "build.sh": ["check-stack-usage.py"],
}


def run_shell(shell, script, cwd=None):
    return subprocess.run([shell, "-c", script], capture_output=True, text=True, cwd=cwd,
                          env={**os.environ, "TMPDIR": tempfile.gettempdir()})


def statements(text):
    """Returns the commands of a shell script with their continuation lines joined, without comments"""
    out = []
    current = ""
    for line in text.splitlines():
        stripped = line.strip()
        if not current and (not stripped or stripped.startswith("#")):
            continue
        current += " " + stripped
        if stripped.endswith("\\"):
            current = current[:-1]
            continue
        out.append(current.strip())
        current = ""
    return out


def macos_build_phases():
    """Find the logged build and the qtest invocation by the commands their wrappers execute."""
    commands = statements((DOCKER / "test-macos.sh").read_text())
    builds = []
    runners = []
    for index, command in enumerate(commands):
        if command.startswith("qore_ci_build_logged "):
            # The first argument is the log path, and the rest is the build command.
            argv = shlex.split(command, comments=True)[2:]
            if argv[:2] == ["cmake", "--build"] or (argv and argv[0] in ("make", "gmake", "ninja")):
                builds.append(index)
        elif command.startswith("qore_ci_suite "):
            # The first argument is the suite name, which can itself mention run_tests.sh.
            if shlex.split(command, comments=True)[2:3] == ["./run_tests.sh"]:
                runners.append(index)
    if len(builds) != 1 or len(runners) != 1:
        raise AssertionError(f"expected one logged build and one qtest invocation, "
                             f"found {len(builds)} and {len(runners)}")
    return commands, builds[0], runners[0]


class SuiteHelperTest(unittest.TestCase):
    def test_failing_first_suite_runs_the_next_and_fails(self):
        # under set -e, with sh and bash: the first suite fails, the next ones run, and the summary fails the script
        script = (f'set -e; . "{SUITES}"; '
                  "qore_ci_suite first sh -c 'echo FAIL: test_a \\(m.T\\); echo ERROR: test_b \\(m.T\\); exit 1'; "
                  "qore_ci_suite second sh -c 'echo second-ran'; "
                  "qore_ci_suite third sh -c 'printf \"TESTING RESULT: Failure.\\nFailed tests:\\n./x/a.qtest\\n"
                  "./x/b.qtest\\n*****\\n\"; exit 2'; "
                  "qore_ci_suites_summary; echo not-reached")
        for shell in ("sh", "bash"):
            r = run_shell(shell, script)
            self.assertNotEqual(0, r.returncode, shell)
            self.assertIn("second-ran", r.stdout, shell)
            self.assertNotIn("not-reached", r.stdout, shell)
            summary = r.stdout[r.stdout.index("CI suite summary"):]
            self.assertIn("FAILED: first (exit code 1)", summary, shell)
            self.assertIn("FAIL: test_a (m.T)", summary, shell)
            self.assertIn("ERROR: test_b (m.T)", summary, shell)
            self.assertIn("passed: second", summary, shell)
            self.assertIn("FAILED: third (exit code 2)", summary, shell)
            self.assertRegex(summary, r"Failed tests:\n +\./x/a\.qtest\n +\./x/b\.qtest\n")
            self.assertIn("3 suites, 2 failed", summary, shell)

    def test_all_passing(self):
        r = run_shell("sh", f'set -e; . "{SUITES}"; qore_ci_suite one true; qore_ci_suite two true; '
                            "qore_ci_suites_summary; echo rc=$?")
        self.assertEqual(0, r.returncode)
        self.assertIn("2 suites, 0 failed", r.stdout)
        self.assertIn("rc=0", r.stdout)

    def test_skipped_suite(self):
        # a suite run with qore_ci_suite_skippable that exits with 77 is shown as skipped, neither passed nor failed,
        # and does not fail the job; another non-zero status still fails it
        for shell in ("sh", "bash"):
            r = run_shell(shell, f'set -e; . "{SUITES}"; qore_ci_suite one true; '
                                 "qore_ci_suite_skippable two sh -c 'echo stack usage: SKIPPED; exit 77'; "
                                 "qore_ci_suites_summary; echo rc=$?")
            self.assertEqual(0, r.returncode, shell)
            self.assertIn("SKIPPED (exit code 77)", r.stdout, shell)
            summary = r.stdout[r.stdout.index("CI suite summary"):]
            self.assertIn("passed: one", summary, shell)
            self.assertIn("skipped: two (see its output)", summary, shell)
            self.assertNotIn("FAILED", summary, shell)
            self.assertIn("2 suites, 0 failed, 1 skipped", summary, shell)
            self.assertIn("rc=0", r.stdout, shell)
            r = run_shell(shell, f'set -e; . "{SUITES}"; qore_ci_suite_skippable one sh -c "exit 78"; '
                                 "qore_ci_suites_summary; echo not-reached")
            self.assertNotEqual(0, r.returncode, shell)
            self.assertIn("FAILED: one (exit code 78)", r.stdout, shell)

    def test_exit_77_fails_a_suite_that_is_not_skippable(self):
        # skipping is opt-in: run_tests.sh exits with the number of failed tests, so 77 from a suite run with
        # qore_ci_suite is a failure, also after a skippable suite (whose opt-in does not carry over)
        for shell in ("sh", "bash"):
            r = run_shell(shell, f'set -e; . "{SUITES}"; '
                                 "qore_ci_suite_skippable one sh -c 'exit 77'; "
                                 "qore_ci_suite two sh -c 'echo 77 tests failed; exit 77'; "
                                 "qore_ci_suites_summary; echo not-reached")
            self.assertNotEqual(0, r.returncode, shell)
            self.assertNotIn("not-reached", r.stdout, shell)
            summary = r.stdout[r.stdout.index("CI suite summary"):]
            self.assertIn("skipped: one (see its output)", summary, shell)
            self.assertIn("FAILED: two (exit code 77)", summary, shell)
            self.assertIn("2 suites, 1 failed, 1 skipped", summary, shell)

    def test_suite_that_did_not_end_normally_fails_with_255(self):
        # under set -e, with sh and bash: a suite whose group subshell is killed never writes its status file; reading
        # the missing file must not end the script, the suite is FAILED with 255, the next suite runs, and the summary
        # is printed and fails the job (also with dash, the sh of Debian and Ubuntu, where it is installed)
        for shell in ("sh", "bash") + (("dash",) if shutil.which("dash") else ()):
            with tempfile.TemporaryDirectory(prefix="qore-ci-suites-test-") as tmp:
                # the parent of the suite's command is the group subshell of the pipe, which writes the status
                script = (f'set -e; . "{SUITES}"; '
                          "qore_ci_suite one sh -c 'echo one-started; kill -9 $PPID'; "
                          "qore_ci_suite two sh -c 'echo two-ran'; "
                          "qore_ci_suites_summary; echo not-reached")
                r = subprocess.run([shell, "-c", script], capture_output=True, text=True,
                                   env={**os.environ, "TMPDIR": tmp})
                self.assertNotEqual(0, r.returncode, shell + ": " + r.stdout + r.stderr)
                self.assertIn("one-started", r.stdout, shell)
                self.assertIn("suite 1: one FAILED (exit code 255)", r.stdout, shell)
                self.assertIn("two-ran", r.stdout, shell)
                self.assertNotIn("not-reached", r.stdout, shell)
                self.assertIn("CI suite summary", r.stdout, shell + ": " + r.stdout + r.stderr)
                summary = r.stdout[r.stdout.index("CI suite summary"):]
                self.assertIn("FAILED: one (exit code 255)", summary, shell)
                self.assertIn("passed: two", summary, shell)
                self.assertIn("2 suites, 1 failed, 0 skipped", summary, shell)
                # the summary removed the suites' directory
                self.assertEqual([], os.listdir(tmp), shell)

    def test_suite_status_is_not_tee_s(self):
        # under set -e, with sh, bash and dash (no pipefail): the status of a suite is its command's, never that of the
        # tee that shows and logs its output; a tee that fails (here a stand-in that tees and exits 1) does not end the
        # script, a failing suite is FAILED with its own status and a passing one passed
        for shell in ("sh", "bash") + (("dash",) if shutil.which("dash") else ()):
            with tempfile.TemporaryDirectory(prefix="qore-ci-suites-test-") as tmp:
                stub = Path(tmp) / "bin"
                stub.mkdir()
                (stub / "tee").write_text('#!/bin/sh\n%s "$@"\nexit 1\n' % shutil.which("tee"))
                (stub / "tee").chmod(0o755)
                suites = Path(tmp) / "suites"
                suites.mkdir()
                script = (f'set -e; . "{SUITES}"; '
                          "qore_ci_suite one sh -c 'echo FAIL: test_a \\(m.T\\); exit 3'; "
                          "qore_ci_suite two sh -c 'echo two-ran'; "
                          "qore_ci_suites_summary; echo not-reached")
                r = subprocess.run([shell, "-c", script], capture_output=True, text=True,
                                   env={**os.environ, "TMPDIR": str(suites),
                                        "PATH": str(stub) + os.pathsep + os.environ.get("PATH", "")})
                self.assertNotEqual(0, r.returncode, shell + ": " + r.stdout + r.stderr)
                self.assertIn("suite 1: one FAILED (exit code 3)", r.stdout, shell + ": " + r.stdout + r.stderr)
                self.assertIn("two-ran", r.stdout, shell)
                self.assertNotIn("not-reached", r.stdout, shell)
                summary = r.stdout[r.stdout.index("CI suite summary"):]
                self.assertIn("FAILED: one (exit code 3)", summary, shell)
                self.assertIn("FAIL: test_a (m.T)", summary, shell)
                self.assertIn("passed: two", summary, shell)
                self.assertIn("2 suites, 1 failed, 0 skipped", summary, shell)
                self.assertEqual([], os.listdir(suites), shell)
                # a log that the real tee cannot open (a directory in its place): the suite's status still counts, and
                # the summary says that its output was not logged
                logs = Path(tmp) / "logs"
                (logs / "1.log").mkdir(parents=True)
                script = (f'set -e; . "{SUITES}"; qore_ci_suites_dir="{logs}"; '
                          "qore_ci_suite one sh -c 'echo one-ran; exit 4'; "
                          "qore_ci_suites_summary; echo not-reached")
                r = subprocess.run([shell, "-c", script], capture_output=True, text=True,
                                   env={**os.environ, "TMPDIR": str(suites)})
                self.assertNotEqual(0, r.returncode, shell + ": " + r.stdout + r.stderr)
                self.assertIn("one-ran", r.stdout, shell)
                self.assertNotIn("not-reached", r.stdout, shell)
                summary = r.stdout[r.stdout.index("CI suite summary"):]
                self.assertIn("FAILED: one (exit code 4)\n    (its output was not logged: see the output of the suite "
                              "above)\n", summary, shell)
                self.assertIn("1 suites, 1 failed, 0 skipped", summary, shell)

    def test_suite_output_is_shown(self):
        r = run_shell("sh", f'. "{SUITES}"; qore_ci_suite one sh -c "echo shown; echo err >&2; exit 3"; '
                            "qore_ci_suites_summary || echo summary-failed")
        self.assertIn("shown", r.stdout)
        self.assertIn("err", r.stdout)
        self.assertIn("FAILED: one (exit code 3)", r.stdout)
        self.assertIn("no failing test named in its output", r.stdout)
        self.assertIn("summary-failed", r.stdout)


class JobScriptTest(unittest.TestCase):
    # the checkers of check-docs.sh, as stubs that print their name and exit with the given status
    DOCS_CHECKS = {"examples/test/cmake/test_module_release_notes.py": 1,
                   "doxygen/check-module-release-notes.py": 0,
                   "examples/test/cmake/test_release_notes.py": 0,
                   "examples/test/cmake/test_release_notes_tool.py": 0,
                   "doxygen/check-release-notes.py": 0,
                   "examples/test/cmake/test_module_mainpage_layout.py": 0,
                   "doxygen/check-module-mainpage.py": 0,
                   "doxygen/check-rendered-refs.py": 0}
    # the checkers that check-docs.sh runs with the files of its git ls-files patterns
    DOCS_FILE_CHECKS = ("doxygen/check-module-release-notes.py", "doxygen/check-module-mainpage.py",
                        "doxygen/check-rendered-refs.py")

    @staticmethod
    def xargs_variants(tmp):
        """Returns the PATH prefixes to run check-docs.sh with: the platform's xargs, and with GNU xargs also one that
        behaves as BSD xargs (macOS), which runs nothing when its input is empty"""
        variants = {"native xargs": ""}
        probe = subprocess.run(["xargs", "--version"], capture_output=True, text=True)
        if probe.returncode == 0 and "GNU" in probe.stdout:
            shim = Path(tmp) / "bsd-xargs"
            shim.mkdir()
            real = shutil.which("xargs")
            (shim / "xargs").write_text(f'#!/bin/sh\nexec "{real}" --no-run-if-empty "$@"\n')
            (shim / "xargs").chmod(0o755)
            variants["BSD-like xargs"] = str(shim) + os.pathsep
        return variants

    def run_check_docs(self, tmp, files, path_prefix):
        """Runs check-docs.sh in a tree of stub checkers with the given tracked files; returns the result"""
        tree = Path(tmp) / "tree"
        shutil.rmtree(tree, ignore_errors=True)
        (tree / "examples" / "test" / "docker_test").mkdir(parents=True)
        (tree / "examples" / "test" / "cmake").mkdir()
        (tree / "doxygen").mkdir()
        shutil.copy(SUITES, tree / "examples" / "test" / "docker_test")
        shutil.copy(DOCKER / "check-docs.sh", tree / "examples" / "test" / "docker_test")
        (tree / "test").symlink_to("examples/test")
        for path, rc in self.DOCS_CHECKS.items():
            (tree / path).write_text(f"import sys\nprint('ran {Path(path).name}')\nsys.exit({rc})\n")
        subprocess.run(["git", "init", "-q"], cwd=tree, check=True)
        for path in files:
            (tree / path).parent.mkdir(parents=True, exist_ok=True)
            (tree / path).write_text("\n")
            subprocess.run(["git", "add", path], cwd=tree, check=True)
        env = {**os.environ, "QORE_SRC_DIR": str(tree), "PATH": path_prefix + os.environ.get("PATH", "")}
        return subprocess.run(["sh", "examples/test/docker_test/check-docs.sh"], cwd=tree, capture_output=True,
                              text=True, env=env)

    def test_check_docs_runs_every_check(self):
        # the docs job with a failing first check still runs the others and fails, with GNU and BSD xargs alike
        with tempfile.TemporaryDirectory(prefix="qore-ci-suites-") as tmp:
            for label, prefix in self.xargs_variants(tmp).items():
                # files that the checks' git ls-files patterns name
                r = self.run_check_docs(tmp, ("qlib/T.qm", "qlib/T/T.qc", "modules/m/docs/m.dox.tmpl"), prefix)
                self.assertNotEqual(0, r.returncode, label + ": " + r.stdout + r.stderr)
                for path in self.DOCS_CHECKS:
                    self.assertIn(f"ran {Path(path).name}", r.stdout, f"{label}: {path}")
                self.assertIn("FAILED: module release notes tests (exit code 1)", r.stdout, label)
                self.assertIn("8 suites, 1 failed", r.stdout, label)

    def test_check_docs_without_files(self):
        # with no file that the patterns of a checker match, the checker is not run, with GNU and BSD xargs alike (GNU
        # xargs ran it once with no file, BSD xargs did not), and the suite says so
        with tempfile.TemporaryDirectory(prefix="qore-ci-suites-") as tmp:
            for label, prefix in self.xargs_variants(tmp).items():
                r = self.run_check_docs(tmp, (), prefix)
                for path in self.DOCS_FILE_CHECKS:
                    self.assertNotIn(f"ran {Path(path).name}", r.stdout, f"{label}: {path}")
                self.assertEqual(3, r.stdout.count(": nothing to check"), label + ": " + r.stdout)
                self.assertIn("passed: module release notes\n", r.stdout, label)
                self.assertIn("passed: module main pages\n", r.stdout, label)
                self.assertIn("passed: documentation comments\n", r.stdout, label)
                self.assertIn("8 suites, 1 failed", r.stdout, label)

    def test_scripts_run_their_suites_through_the_helper(self):
        for script, suites in SUITE_SCRIPTS.items():
            text = script.read_text()
            self.assertRegex(text, r'\. "\$\{?(QORE_SRC_DIR|src)\}?/test/docker_test/ci-suites\.sh"',
                             f"{script.name} sources ci-suites.sh")
            commands = statements(text)
            for suite in suites:
                # a command that runs the suite (not one that names it as the output of a build, -o)
                found = [c for c in commands if not c.startswith("echo")
                         and re.search(r"(?<!-o )" + re.escape(suite) + r"(\s|$|[\"'])", c)]
                self.assertTrue(found, f"{script.name} runs {suite}")
                for c in found:
                    self.assertTrue(c.startswith("qore_ci_suite ") or c.startswith("qore_ci_suite_skippable "),
                                    f"{script.name}: {suite} is a suite: {c}")
            # a suite's status is never left to set -e or kept aside where it would stop or hide the next suite
            self.assertNotRegex(text, r"run_tests\.sh[^\n]*\|\| TEST_RC=", script.name)
            self.assertNotRegex(text, r"unittest discover[^\n]*\|\| TEST_RC=", script.name)
            self.assertIn("qore_ci_suites_summary", text, f"{script.name} ends with the summary")
            # the last suite, run with qore_ci_suite or qore_ci_suite_skippable (build.sh runs only a skippable one)
            last_suite = max(m.start() for m in re.finditer(r"qore_ci_suite(?:_skippable)? ", text))
            self.assertGreater(text.rindex("qore_ci_suites_summary"), last_suite,
                               f"{script.name}: the summary comes after the last suite")

    def test_docs_job_runs_the_script(self):
        text = CI.read_text()
        m = re.search(r"^check-module-release-notes:\n(?P<body>(?:(?: .*)?\n)+)", text, re.M)
        self.assertTrue(m)
        body = m.group("body")
        self.assertIn("- test/docker_test/check-docs.sh", body)
        # the checks are no longer separate script lines, of which GitLab runs none after the first that fails
        self.assertNotIn("check-release-notes.py", body)

    def test_jobs_fail_when_their_script_fails(self):
        # the jobs that wrap their script in a condition end with an error when it fails, so that pipeline-passed and
        # ci-github-status see the job as failed
        text = CI.read_text()
        for job in ("test-ast-ubuntu-amd64", "test-ir-ubuntu-amd64", "test-jit-ubuntu-amd64",
                    "test-tiered-ubuntu-amd64", "test-macos", "test-perf"):
            m = re.search(rf"^{re.escape(job)}:\n(?P<body>(?:(?: .*)?\n)+)", text, re.M)
            self.assertTrue(m, job)
            body = m.group("body")
            args = " --test" if job == "test-macos" else ""
            self.assertRegex(body, rf"if test/docker_test/test-[a-z]+\.sh{args}; then", job)
            self.assertRegex(body, r"else\n(?:.*\n)*?\s+exit 1\n", job)


if __name__ == "__main__":
    unittest.main()
