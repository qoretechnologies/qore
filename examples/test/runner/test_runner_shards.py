#!/usr/bin/env python3
"""Check parallel and split runner discovery against the unsharded unittest command.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


DOCKER = Path(__file__).resolve().parents[1] / "docker_test"
RUNNER = "examples/test/runner"


class RunnerShardsTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.tests = self.root / RUNNER
        self.tests.mkdir(parents=True)

    def invoke(self, shard=None):
        args = (["-m", "unittest", "discover", "-s", RUNNER, "-p", "test_*.py", "-v"]
                if shard is None else [str(DOCKER / "runner-shard.py"), shard])
        return subprocess.run([sys.executable, "-B", "-W", "error", *args], cwd=self.root,
                              env=dict(os.environ, QORE_CI_CMAKE_SUITE="runner"),
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)

    def test_partition(self):
        # Include future modules on either side, the boundary itself and a module-level skip.
        case = ("import unittest\nclass Case(unittest.TestCase):\n"
                "    def test_ok(self): pass\n"
                "    def test_skip(self): self.skipTest('fixture')\n")
        for stem in ("aaa", "program_state_domains", "zzz"):
            (self.tests / f"test_{stem}.py").write_text(case)
        (self.tests / "test_call_allocations.py").write_text(
            (DOCKER.parent / "runner/test_call_allocations.py").read_text())
        (self.tests / "helper.py").write_text("raise AssertionError()\n")

        def outcomes(shard):
            run = self.invoke(shard)
            self.assertEqual(0, run.returncode, run.stdout)
            return [line for line in run.stdout.splitlines() if " ... " in line]

        all_tests = outcomes(None)
        first = outcomes("runner-1")
        second = outcomes("runner-2")
        self.assertCountEqual(all_tests, outcomes("runner-parallel"))
        self.assertEqual(7, len(all_tests))
        self.assertEqual(all_tests, first + second)
        self.assertIn("test_call_allocations", first[-1])
        self.assertIn("test_program_state_domains", second[0])

    def test_packages_stay_together(self):
        # Discovery imports packages even when their names do not match test_*.py.
        package = self.tests / "aaa"
        package.mkdir()
        (package / "__init__.py").write_text("import unittest\nraise unittest.SkipTest('package skip')\n")
        package = self.tests / "zzz"
        package.mkdir()
        (package / "__init__.py").write_text("")
        (package / "test_a.py").write_text(
            "import unittest\nclass Case(unittest.TestCase):\n    def test_child(self): pass\n")
        parallel = self.invoke("runner-parallel")
        self.assertEqual(0, parallel.returncode, parallel.stdout)
        self.assertIn("package skip", parallel.stdout)
        self.assertIn("test_child", parallel.stdout)
        for shard, expected, other in (("runner-1", "package skip", "test_child"),
                                       ("runner-2", "test_child", "package skip")):
            run = self.invoke(shard)
            self.assertEqual(0, run.returncode, run.stdout)
            self.assertIn(expected, run.stdout)
            self.assertNotIn(other, run.stdout)

    def test_ci_dispatch(self):
        # Exercise the actual suite selection and summary without the image setup or a user switch.
        (self.root / "examples/test/docker_test").symlink_to(DOCKER, target_is_directory=True)
        (self.tests / "test_a.py").write_text(
            "import os, unittest\n"
            "class Case(unittest.TestCase):\n"
            "    def test_ci(self): self.assertEqual('runner', os.environ['QORE_CI_CMAKE_SUITE'])\n")
        (self.tests / "test_z.py").write_text(
            "import unittest\nclass Case(unittest.TestCase):\n    def test_bad(self): self.fail('fixture')\n")
        dispatcher = (DOCKER / "test-cmake.sh").read_text().split('set -- "${QORE_CI_CMAKE_SUITE', 1)[1]
        script = ('set -e\n. examples/test/docker_test/ci-suites.sh\n'
                  'gosu() { shift; "$@"; }\nqore_ci_end_job_processes() { :; }\n'
                  'set -- "${QORE_CI_CMAKE_SUITE' + dispatcher)
        for suite, status in (("runner-1", 0), ("runner-2", 1), ("runner-parallel", 1), ("runner", 1)):
            run = subprocess.run(["sh", "-c", script], cwd=self.root, env=dict(os.environ, QORE_CI_CMAKE_SUITE=suite),
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)
            self.assertEqual(status, run.returncode, run.stdout)
            self.assertIn("1 failed" if status else "0 failed", run.stdout)

    def test_combined_job_attempts_both_suites_and_reports_either_failure(self):
        dispatcher = (DOCKER / "test-cmake.sh").read_text().split('set -- "${QORE_CI_CMAKE_SUITE', 1)[1]
        script = (f'set -e\n. "{DOCKER}/ci-suites.sh"\n'
                  'BUILD_DIR=.\nvalgrind() { :; }\nqore_ci_end_job_processes() { :; }\n'
                  'gosu() { case "$*" in *test_call_allocations.py*) echo ALLOC_RAN; test "$FAIL" != alloc ;; '
                  '*runner-shard.py*runner-parallel*) echo RUNNER_RAN; test "$FAIL" != runner ;; '
                  '*examples/test/cmake*) echo CMAKE_RAN; test "$FAIL" != cmake ;; *) return 2 ;; esac; }\n'
                  'set -- "${QORE_CI_CMAKE_SUITE' + dispatcher)
        (self.root / "qore").touch(mode=0o755)
        for suite, first in (("cmake-allocations", "cmake"), ("runner-allocations", "runner")):
            for failure in (first, "alloc", ""):
                with self.subTest(suite=suite, failure=failure):
                    run = subprocess.run(["sh", "-c", script], cwd=self.root,
                                         env=dict(os.environ, QORE_CI_CMAKE_SUITE=suite, FAIL=failure),
                                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=30)
                    self.assertEqual(int(bool(failure)), run.returncode, run.stdout)
                    self.assertEqual(1, run.stdout.count("ALLOC_RAN"), run.stdout)
                    self.assertEqual(1, run.stdout.count(first.upper() + "_RAN"), run.stdout)

    def test_empty_and_unknown_shards_fail(self):
        for shard in ("runner-1", "runner-2", "runner-3", "runner-parallel"):
            self.assertNotEqual(0, self.invoke(shard).returncode)

    def test_errors_reach_only_the_owning_shard(self):
        (self.tests / "test_a.py").write_text("import warnings\nwarnings.warn('fixture warning')\n")
        (self.tests / "test_z.py").write_text("raise ImportError('fixture import')\n")
        run = self.invoke("runner-parallel")
        self.assertEqual(1, run.returncode, run.stdout)
        self.assertIn("fixture warning", run.stdout)
        self.assertIn("fixture import", run.stdout)
        for shard, expected, other in (("runner-1", "fixture warning", "fixture import"),
                                       ("runner-2", "fixture import", "fixture warning")):
            run = self.invoke(shard)
            self.assertEqual(1, run.returncode, run.stdout)
            self.assertIn(expected, run.stdout)
            self.assertNotIn(other, run.stdout)


if __name__ == "__main__":
    unittest.main()
