#!/usr/bin/env python3
"""The C++ tests of the mongodb module run in the GitLab CI jobs and in the RPM builds.

qore-mongodb-error-mask-test checks the masks of the driver's texts with a corpus of URIs against the libmongoc of the
build (qoretechnologies/qore#8944); the CI images have their own libmongoc, so the test runs there as in the RPM
specs' %check.  run-mongodb-cpp-tests.sh builds and runs the module's C++ tests in a build tree: these tests run it
with stand-ins for cmake and the tests, and check that it runs nothing for a build without the module, for a job
that runs a subset of the tests and for a shard other than the first, that it reports each failing test on a FAIL:
line and fails then, and that the CI scripts and the specs run the tests.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
import re
from pathlib import Path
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

    def run_script(self, **env):
        environ = {k: v for k, v in os.environ.items() if k not in ("QORE_TEST_DIRS", "CI_NODE_INDEX")}
        environ["PATH"] = f"{self.bin}{os.pathsep}{environ.get('PATH', '')}"
        environ.update(env)
        return subprocess.run(["sh", str(SCRIPT), str(self.build), "3"], capture_output=True, text=True, env=environ)

    def test_runs_every_test(self):
        self.add_module()
        for t in TESTS:
            self.add_test(t, 0)
        r = self.run_script()
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        for t in TESTS:
            self.assertIn(f"ran-{t}", r.stdout)
        self.assertNotIn("FAIL:", r.stdout)
        built = self.log.read_text()
        self.assertIn(f"--build {self.build} --parallel 3 --target", built)
        for t in TESTS:
            self.assertIn(t, built)

    def test_a_failing_test_fails_and_the_others_run(self):
        self.add_module()
        self.add_test(TESTS[0], 1)
        for t in TESTS[1:]:
            self.add_test(t, 0)
        r = self.run_script()
        self.assertEqual(1, r.returncode)
        self.assertIn(f"FAIL: {TESTS[0]}", r.stdout)
        for t in TESTS[1:]:
            self.assertIn(f"ran-{t}", r.stdout)
            self.assertNotIn(f"FAIL: {t}", r.stdout)

    def test_a_failed_build_fails(self):
        self.add_module()
        r = self.run_script(CMAKE_RC="2")
        self.assertEqual(1, r.returncode)
        self.assertIn("FAIL: the mongodb module's C++ tests could not be built", r.stdout)

    def test_nothing_without_the_module(self):
        r = self.run_script()
        self.assertEqual(0, r.returncode)
        self.assertIn("no mongodb module was built", r.stdout)
        self.assertFalse(self.log.exists(), "cmake was run")

    def test_nothing_for_a_subset_or_another_shard(self):
        self.add_module()
        for env in ({"QORE_TEST_DIRS": "qore/misc"}, {"CI_NODE_INDEX": "2"}):
            r = self.run_script(**env)
            self.assertEqual(0, r.returncode, env)
            self.assertNotIn("ran-", r.stdout, env)
            self.assertFalse(self.log.exists(), f"cmake was run: {env}")
        for t in TESTS:
            self.add_test(t, 0)
        r = self.run_script(CI_NODE_INDEX="1")
        self.assertEqual(0, r.returncode)
        self.assertIn(f"ran-{TESTS[0]}", r.stdout)

    def test_ci_scripts_and_specs_run_the_tests(self):
        for script in ("test-alpine.sh", "test-ubuntu.sh", "test-macos.sh"):
            text = (DOCKER / script).read_text()
            self.assertRegex(text, r'qore_ci_suite "mongodb module C\+\+ tests"[^\n]*(\\\n[^\n]*)*'
                             r'run-mongodb-cpp-tests\.sh', script)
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
