#!/usr/bin/env python3
"""The aarch64 stack check in CI (qore#8725): build-alpine-arm64 makes a gcc Release build of Qore in the arm64 Alpine
image, whose build.sh (with QORE_CI_STACK_CHECK=1) checks the frames of libqore's per-call path of interpreted code
against tools/stack-usage-budgets-aarch64-alpine-linux-musl.txt with tools/check-stack-usage.py, as build-perf checks
the x86_64 budgets, and test-alpine-arm64 tests that Release build; no job of its own does the check.  These tests
check .gitlab-ci.yml and examples/test/docker_test/build.sh, and that the budget file that the check selects for each
aarch64 target is the one calibrated for it.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
import os
from pathlib import Path
import re
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[3]
CI = ROOT / ".gitlab-ci.yml"
DOCKER = ROOT / "examples/test/docker_test"
BUILD = DOCKER / "build.sh"
CHECKER = ROOT / "tools/check-stack-usage.py"
# the job that checks the aarch64 budgets, with its image and the target of its C library
JOB = "build-alpine-arm64"
IMAGE = "$QORE_TEST_BASE_ALPINE_ARM64_IMAGE"
TARGET = "aarch64-alpine-linux-musl"
# the aarch64 targets that have a budget file (aarch64-linux-gnu for manual checks)
TARGETS = ("aarch64-linux-gnu", "aarch64-alpine-linux-musl")


def load_checker():
    spec = importlib.util.spec_from_file_location("check_stack_usage", CHECKER)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def job_body(name):
    """The lines of a job of .gitlab-ci.yml: indented or empty, up to the next top-level line"""
    m = re.search(rf"^{re.escape(name)}:\n(?P<body>(?:(?: .*)?\n)+)", CI.read_text(), re.M)
    return m.group("body") if m else None


def jobs():
    """The names of the jobs (and templates) of .gitlab-ci.yml"""
    return re.findall(r"^([\w.-]+):\n", CI.read_text(), re.M)


def script_commands(path):
    """The commands of a shell script with their continuation lines joined, without comments"""
    out = []
    current = ""
    for line in path.read_text().splitlines():
        stripped = line.strip()
        if not current and (not stripped or stripped.startswith("#")):
            continue
        current += " " + stripped
        if current.endswith("\\"):
            current = current[:-1]
            continue
        out.append(current.strip())
        current = ""
    return out


class StackCheckJobTest(unittest.TestCase):
    def test_the_alpine_arm64_build_is_a_gcc_release_build_with_the_check(self):
        body = job_body(JOB)
        self.assertIsNotNone(body, f"{JOB} is a job of the pipeline")
        self.assertIn(f"  image: {IMAGE}\n", body)
        self.assertRegex(body, r"\n    - arm64\n")
        self.assertIn('    CMAKE_BUILD_TYPE: "Release"\n', body)
        self.assertIn('    QORE_CI_STACK_CHECK: "1"\n', body)
        # the budgets are calibrated for gcc: no clang (as build-ubuntu-arm64 builds with)
        self.assertNotIn("QORE_CI_COMPILER", body)
        # the limit that the runner allows at most; a Release build that needed more would have to be reported
        self.assertIn('KUBERNETES_MEMORY_LIMIT: "24Gi"', body)
        self.assertRegex(body, r"script:\n    - \. test/docker_test/tree-tested-skip\.sh\n"
                               r"    - test/docker_test/build\.sh\n")

    def test_only_the_alpine_arm64_build_checks_the_stack(self):
        # another build job would check a build that the budgets are not calibrated for (debug builds are skipped,
        # clang on Ubuntu arm64 has no budgets) without checking anything
        text = CI.read_text()
        self.assertEqual(1, len(re.findall(r"QORE_CI_STACK_CHECK:", text)))
        self.assertIn("QORE_CI_STACK_CHECK", job_body(JOB))

    def test_no_job_of_its_own(self):
        # option E: the check is part of the build job, no other job builds for it
        self.assertFalse([j for j in jobs() if j.startswith("check-stack")], jobs())
        self.assertFalse((DOCKER / "check-stack-arm64.sh").exists())

    def test_the_tests_run_on_the_release_build(self):
        body = job_body("test-alpine-arm64")
        self.assertRegex(body, r"needs: \[[^\]]*\bbuild-alpine-arm64\b")
        self.assertIn(f"  image: {IMAGE}\n", body)
        # it tests the build of build-alpine-arm64 as it is: it builds no other (the perf tests, for which
        # test-alpine.sh makes a release build, are excluded in every test job but test-perf) and sets no build type of
        # its own
        self.assertNotIn("CMAKE_BUILD_TYPE", body)
        self.assertNotIn("QORE_EXCLUDE_PERF_TESTS", body)
        self.assertRegex(CI.read_text(), r'(?m)^  QORE_EXCLUDE_PERF_TESTS: "1"$')
        # the test options of the other jobs: --enable-debug, also on a Release build
        self.assertNotIn("QORE_TEST_OPTS", body)
        self.assertRegex(CI.read_text(), r"(?m)^  QORE_TEST_OPTS: '-penable-debug'$")


class BuildScriptTest(unittest.TestCase):
    def test_the_check_adds_the_stack_usage_report(self):
        commands = script_commands(BUILD)
        configure = [c for c in commands if c.startswith("cmake ..")]
        self.assertEqual(1, len(configure), commands)
        self.assertIn("${STACK_CHECK_ARG}", configure[0])
        self.assertIn("-DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE:-debug}", configure[0])
        self.assertIn("-DSINGLE_COMPILATION_UNIT=1", configure[0])
        # no flags beyond those of the build type, which the budget files name
        self.assertNotIn("CMAKE_CXX_FLAGS", configure[0])
        self.assertNotIn("CMAKE_INTERPROCEDURAL_OPTIMIZATION", configure[0])
        text = BUILD.read_text()
        self.assertRegex(text, r'if \[ "\$\{QORE_CI_STACK_CHECK\}" = "1" \]; then\n'
                               r'    STACK_CHECK_ARG=-DQORE_STACK_USAGE_REPORT=ON\nfi\n')
        self.assertRegex(text, r"(?m)^STACK_CHECK_ARG=$")

    def test_the_check_is_a_suite_that_fails_the_job_at_its_end(self):
        commands = script_commands(BUILD)
        check = [i for i, c in enumerate(commands) if "check-stack-usage.py" in c]
        self.assertEqual(1, len(check), commands)
        command = commands[check[0]]
        # a build that no budget file is for (a compiler major version or a target without budgets) is skipped with
        # 77, which the suite summary shows as skipped (ci-suites.sh), as in build-perf.sh; strict calibration is the
        # checker's default (a MISCALIBRATED build fails), so no option asks for it
        self.assertTrue(command.startswith("qore_ci_suite_skippable "), command)
        self.assertIn(" --skip-exit-code 77 ", command)
        self.assertNotIn("--require-calibrated", command)
        self.assertNotIn("--strict-calibration", command)
        self.assertEqual('if [ "${QORE_CI_STACK_CHECK}" = "1" ]; then', commands[check[0] - 1])
        # the checker selects the budget file of the build's target
        self.assertNotIn("--budgets", command)
        self.assertNotIn("--force", command)
        self.assertIn('"${QORE_SRC_DIR}/build"', command)
        # it needs the object files, which the script then removes
        removal = [i for i, c in enumerate(commands) if c.startswith('find . -name "*.o" -delete')]
        self.assertEqual(1, len(removal), commands)
        self.assertLess(check[0], removal[0])
        # it fails the job at its end, after the artifact info is written
        self.assertEqual("qore_ci_suites_summary", commands[-1])

    def test_the_artifact_info_names_the_build_type(self):
        # the artifact info names the build type that the build was configured with (the job's CMAKE_BUILD_TYPE, with
        # the same default), which test-alpine.sh reports when it installs the build (a Release build in
        # build-alpine-arm64)
        commands = script_commands(BUILD)
        configure = [c for c in commands if c.startswith("cmake ..")][0]
        default = re.search(r"-DCMAKE_BUILD_TYPE=\$\{CMAKE_BUILD_TYPE:-(\w+)\}", configure)
        self.assertTrue(default, configure)
        info = [c for c in commands if "cmake_build_type=" in c]
        self.assertEqual(1, len(info), commands)
        for env, expected in (({"CMAKE_BUILD_TYPE": "Release"}, "Release"), ({}, default.group(1))):
            with self.subTest(env=env):
                r = subprocess.run(["sh", "-c", info[0]], capture_output=True, text=True, timeout=30,
                    env=dict({"PATH": os.environ.get("PATH", "/usr/bin:/bin")}, **env))
                self.assertEqual(0, r.returncode, r.stderr)
                self.assertEqual("cmake_build_type=%s\n" % expected, r.stdout)
        self.assertIn("s/^cmake_build_type=//p", (DOCKER / "test-alpine.sh").read_text())

    def test_targets_select_their_budget_files(self):
        checker = load_checker()
        for target in TARGETS:
            with self.subTest(target=target):
                path = Path(checker.select_budgets(target))
                self.assertEqual(f"stack-usage-budgets-{target}.txt", path.name)
                settings, budgets = checker.parse_budgets(path.read_text(), str(path))
                self.assertEqual(target, settings["target"])
                self.assertEqual("GNU", settings["compiler"])
                self.assertEqual("Release", settings["build-type"])
                self.assertIn("QoreIRInterpreter::execute", [func for func, _, _ in budgets])
        # the job's target is the one of the alpine image's gcc, whose budget file it checks
        self.assertEqual(f"stack-usage-budgets-{TARGET}.txt", Path(checker.select_budgets(TARGET)).name)
        self.assertIn(f"tools/stack-usage-budgets-{TARGET}.txt", job_body(JOB))

    def test_budget_files_name_the_job_that_checks_them(self):
        # which CI job checks which budget file is documented in each file and in the checker
        files = {
            "stack-usage-budgets.txt": "Checked in CI by build-perf",
            "stack-usage-budgets-aarch64-alpine-linux-musl.txt": "Checked in CI by build-alpine-arm64",
            "stack-usage-budgets-aarch64-linux-gnu.txt": "Not checked in CI",
        }
        for name, text in files.items():
            with self.subTest(name=name):
                self.assertIn(text, (ROOT / "tools" / name).read_text())
        doc = CHECKER.read_text()
        for name, job in (("stack-usage-budgets.txt", "build-perf"),
                          ("stack-usage-budgets-aarch64-alpine-linux-musl.txt", "build-alpine-arm64")):
            self.assertRegex(doc, rf"tools/{re.escape(name)}[^.]* in the\s+{job}\s+job")


if __name__ == "__main__":
    unittest.main()
