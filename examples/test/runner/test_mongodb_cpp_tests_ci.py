#!/usr/bin/env python3
"""The C++ tests of the mongodb module are built in the CI jobs that build a tree and run in the test jobs, and run
in the RPM builds.

qore-mongodb-error-mask-test checks the masks of the driver's texts with a corpus of URIs against the libmongoc of the
build (qoretechnologies/qore#8944); the CI images have their own libmongoc, so the test runs there as in the RPM
specs' %check.  run-mongodb-cpp-tests.sh --build builds the tests in the job that builds the tree, while its objects
are there (build.sh removes them from its artifact, so that a build of a target on the artifact would compile libqore
again), and run-mongodb-cpp-tests.sh, a suite of the test jobs, only runs them.  These tests run the script with
stand-ins for cmake and the tests: the run mode never runs cmake, reports a test that fails or was not built on a FAIL:
line, and runs nothing for a build without the module, for a job that runs a subset of the tests and for a shard other
than the first; the build mode builds the three tests; and the CI scripts and the specs use the script and the tests.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
DOCKER = ROOT / "examples/test/docker_test"
SCRIPT = DOCKER / "run-mongodb-cpp-tests.sh"
TESTS = ("qore-mongodb-error-mask-test", "qore-mongodb-bson-array-test", "qore-mongodb-bson-encoding-test")


class RunMongodbCppTestsTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.build = self.dir / "build"
        (self.build / "modules" / "mongodb").mkdir(parents=True)
        self.bin = self.dir / "bin"
        self.bin.mkdir()
        self.log = self.dir / "cmake.log"
        # a stand-in for cmake that logs its arguments and makes nothing
        self.write_exec(self.bin / "cmake", f'#!/bin/sh\necho "$@" >> "{self.log}"\nexit ${{CMAKE_RC:-0}}\n')

    def write_exec(self, path, text):
        path.write_text(text)
        path.chmod(0o755)

    def add_module(self):
        (self.build / "modules" / "mongodb" / "mongodb-api-2.4.qmod").write_text("")

    def add_test(self, name, rc):
        self.write_exec(self.build / "modules" / "mongodb" / name, f"#!/bin/sh\necho ran-{name}\nexit {rc}\n")

    def run_script(self, *args, **env):
        environ = {k: v for k, v in os.environ.items() if k not in ("QORE_TEST_DIRS", "CI_NODE_INDEX")}
        environ["PATH"] = f"{self.bin}{os.pathsep}{environ.get('PATH', '')}"
        environ.update(env)
        return subprocess.run(["sh", str(SCRIPT), *args], capture_output=True, text=True, env=environ)

    def test_runs_every_test_and_builds_nothing(self):
        self.add_module()
        for t in TESTS:
            self.add_test(t, 0)
        r = self.run_script(str(self.build))
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        for t in TESTS:
            self.assertIn(f"ran-{t}", r.stdout)
        self.assertNotIn("FAIL:", r.stdout)
        self.assertFalse(self.log.exists(), "the run mode ran cmake")

    def test_a_failing_or_missing_test_fails_and_the_others_run(self):
        self.add_module()
        self.add_test(TESTS[0], 1)
        self.add_test(TESTS[2], 0)
        r = self.run_script(str(self.build))
        self.assertEqual(1, r.returncode)
        self.assertIn(f"FAIL: {TESTS[0]}", r.stdout)
        self.assertIn(f"FAIL: {TESTS[1]} was not built", r.stdout)
        self.assertIn(f"ran-{TESTS[2]}", r.stdout)
        self.assertFalse(self.log.exists(), "the run mode ran cmake")

    def test_a_built_test_that_fails_fails_the_run(self):
        # every test is built and one fails: its status alone fails the run (with a test that was not built too, the
        # status of the missing test would hide a lost failure)
        self.add_module()
        for i, t in enumerate(TESTS):
            self.add_test(t, 1 if i == 1 else 0)
        r = self.run_script(str(self.build))
        self.assertEqual(1, r.returncode, r.stdout + r.stderr)
        self.assertIn(f"FAIL: {TESTS[1]}\n", r.stdout)
        self.assertNotIn("was not built", r.stdout)
        for t in TESTS:
            self.assertIn(f"ran-{t}", r.stdout)

    def test_build_mode_builds_the_tests(self):
        self.add_module()
        r = self.run_script("--build", str(self.build), "3")
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        built = self.log.read_text()
        self.assertIn(f"--build {self.build} --parallel 3 --target", built)
        for t in TESTS:
            self.assertIn(t, built)
        self.assertNotIn("ran-", r.stdout)

    def test_a_failed_build_fails(self):
        self.add_module()
        r = self.run_script("--build", str(self.build), "3", CMAKE_RC="2")
        self.assertEqual(1, r.returncode)
        self.assertIn("FAIL: the mongodb module's C++ tests could not be built", r.stdout)

    def test_nothing_without_the_module(self):
        for args in ((str(self.build),), ("--build", str(self.build), "3")):
            r = self.run_script(*args)
            self.assertEqual(0, r.returncode, args)
            self.assertIn("no mongodb module was built", r.stdout)
            self.assertFalse(self.log.exists(), f"cmake was run: {args}")

    def test_nothing_for_a_subset_or_another_shard(self):
        self.add_module()
        for t in TESTS:
            self.add_test(t, 0)
        for env in ({"QORE_TEST_DIRS": "qore/misc"}, {"CI_NODE_INDEX": "2"}):
            r = self.run_script(str(self.build), **env)
            self.assertEqual(0, r.returncode, env)
            self.assertNotIn("ran-", r.stdout, env)
        r = self.run_script(str(self.build), CI_NODE_INDEX="1")
        self.assertEqual(0, r.returncode)
        self.assertIn(f"ran-{TESTS[0]}", r.stdout)

    def test_ci_scripts_and_specs_build_and_run_the_tests(self):
        # the build job builds the tests while its objects are there, before it removes them from the artifact
        build = (DOCKER / "build.sh").read_text()
        self.assertRegex(build, r'run-mongodb-cpp-tests\.sh" --build "\$\{QORE_SRC_DIR\}/build"')
        self.assertLess(build.index("run-mongodb-cpp-tests.sh\" --build"), build.index('find . -name "*.o" -delete'))
        # every call names the script by its absolute path: a script calls it from the build directory too (where
        # a relative path does not exist, and set -e ends the job)
        for script in ("build.sh", "test-alpine.sh", "test-ubuntu.sh", "test-macos.sh"):
            text = (DOCKER / script).read_text()
            calls = [line for line in text.splitlines()
                     if "run-mongodb-cpp-tests.sh" in line and not line.lstrip().startswith("#")]
            self.assertTrue(calls, f"{script} calls run-mongodb-cpp-tests.sh")
            for line in calls:
                self.assertIn('"${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh"', line,
                              f"{script}: a call of run-mongodb-cpp-tests.sh by a relative path: {line.strip()}")
        for script in ("test-alpine.sh", "test-ubuntu.sh", "test-macos.sh"):
            text = (DOCKER / script).read_text()
            # the suite only runs the tests
            self.assertRegex(text, r'qore_ci_suite "mongodb module C\+\+ tests"[^\n]*(\\\n[^\n]*)*'
                             r'run-mongodb-cpp-tests\.sh" "\$\{(QORE_SRC_DIR\}/build|BUILD_DIR)\}?"\n', script)
            # every tree that the script builds itself gets the tests
            builds = len(re.findall(r"^\s*make -j\$\{MAKE_JOBS\}\n\s*(#[^\n]*\n\s*)?[^\n]*run-mongodb-cpp-tests\.sh\"? "
                                    r"--build", text, re.M))
            if script == "test-macos.sh":
                self.assertIn('run-mongodb-cpp-tests.sh" --build "${BUILD_DIR}"', text)
            else:
                self.assertEqual(2, builds, f"{script}: the debug builds of the script build the tests")
        for spec in ("qore.spec-multi", "qore.spec-fedora", "qore.spec-opensuse"):
            text = (ROOT / spec).read_text()
            # the %check section, up to the next section
            check = text[text.index("\n%check"):]
            end = re.search(r"\n%(install|files|clean|changelog|package|description|pre|post)\b", check)
            check = check[:end.start()] if end else check
            for t in TESTS:
                self.assertRegex(check, r"--target [^\n]*" + re.escape(t), f"{spec}: %check builds {t}")
                self.assertIn(f"build/modules/mongodb/{t}", check, f"{spec}: %check runs {t}")


if __name__ == "__main__":
    unittest.main()
