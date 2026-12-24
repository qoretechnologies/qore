#!/usr/bin/env python3
"""build-perf.sh builds what early checks and performance tests need: perf-build-targets.py gives qore and the targets of the
modules that the tests require, also through the test modules they require by path and the files they include.

These tests check the modules found for the real performance tests and for fixture tests with each form of
requirement, the targets of qlib and binary modules, and that build-perf.sh selects its tests as test-perf.sh runs
them (run_tests.sh -P).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
import os
from pathlib import Path
import re
import shutil
import sys
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location("perf_build_targets",
                                              ROOT / "examples/test/docker_test/perf-build-targets.py")
targets = importlib.util.module_from_spec(spec)
spec.loader.exec_module(targets)


def perf_tests():
    out = subprocess.run(["sh", str(ROOT / "run_tests.sh"), "-P", "-l"], cwd=ROOT, check=True, capture_output=True,
                         text=True, env={"PATH": "/usr/bin:/bin"}).stdout
    return [str(ROOT / line) for line in out.split()]


class PerfBuildTargetsTest(unittest.TestCase):
    def test_modules_of_the_perf_tests(self):
        tests = perf_tests()
        self.assertGreaterEqual(len(tests), 8)
        modules = targets.modules_of(tests)
        # by name, by path to a qlib module (DbTestConnections.qm requires ../../qlib/... by path), a binary module,
        # and the modules of the test modules required by path (TestCertificates.qm, ExecModeHarness.qm)
        for name in ("QUnit", "HttpServer", "WebSocketHandler", "DataProvider", "json", "TableMapper", "FsUtil"):
            self.assertIn(name, modules)
        # every module the tests name in their own lines is found
        for test in tests:
            for kind, name in re.findall(r"(?m)^%(requires|try-module)\s+([A-Za-z]\w*)\s*$",
                                         Path(test).read_text()):
                self.assertIn(name, modules, "%s of %s" % (name, test))

    def test_forms_of_requirement(self):
        # outside the source tree, which the tests may not write
        with tempfile.TemporaryDirectory(prefix="qore-perf-targets-") as directory:
            root = Path(directory).resolve()
            qlib = os.path.relpath(ROOT / "qlib", root)
            (root / "sub").mkdir()
            (root / "Helper.qm").write_text("%requires Mime\n%requires ./sub/Deep.qm\n")
            (root / "sub/Deep.qm").write_text("%requires(reexport) Logger\n")
            (root / "inc.qc").write_text("%requires WebSocketUtil\n")
            test = root / "t.qtest"
            test.write_text("%modern\n%requires QUnit\n%requires Util >= 1.0\n%try-module process\n"
                            "%requires ./Helper.qm\n%include inc.qc\n"
                            + "%requires ${SCRIPT_DIR}/" + qlib + "/DataProvider\n"
                            + "%requires " + qlib + "/FsUtil.qm\n"
                            + "# %requires NotThis\n")
            self.assertEqual({"QUnit", "Util", "process", "Mime", "Logger", "WebSocketUtil", "DataProvider",
                              "FsUtil"}, targets.modules_of([test]))

    def test_candidate_lists(self):
        with tempfile.TemporaryDirectory(prefix="qore-perf-list-") as directory:
            root = Path(directory)
            (root / "Optional.qm").write_text("%requires HttpServer\n%requires Util\n")
            test = root / "t.qtest"
            test.write_text("%try-module ./Optional.qm\n%try-module json\n%requires Util\n%requires process\n")

            def candidates(*args):
                return subprocess.check_output(
                    [sys.executable, "-I", targets.__file__, *args, str(test)], text=True).strip().split(";")

            self.assertEqual(["qore", "Util-qmod"], candidates())
            self.assertEqual(["HttpServer-qmod", "json"], candidates("--optional"))

    def test_perf_target_graph(self):
        # A shared prerequisite runs just once, including with Make's recursive generator.
        for generator, program in (("Unix Makefiles", "make"), ("Ninja", "ninja")):
            with self.subTest(generator=generator), tempfile.TemporaryDirectory(prefix="qore-perf-graph-") as directory:
                if not shutil.which("cmake") or not shutil.which(program):
                    self.skipTest("requires cmake and " + program)
                root = Path(directory)
                helper = ROOT / "cmake/QorePerfTargets.cmake"
                (root / "CMakeLists.txt").write_text(
                    "cmake_minimum_required(VERSION 3.14)\nproject(test NONE)\n"
                    'foreach(t shared qore Util-qmod json unrelated)\n'
                    '    add_custom_target(${t} COMMAND "${CMAKE_COMMAND}" -E echo "built-${t}" VERBATIM)\n'
                    'endforeach()\nadd_dependencies(Util-qmod shared)\nadd_dependencies(json shared)\n'
                    f'include("{helper}")\n')

                def configure(*args):
                    return subprocess.run(["cmake", "-G", generator, *args, "."], cwd=root,
                                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

                def build():
                    return subprocess.run(["cmake", "--build", ".", "--target", "qore-perf"], cwd=root,
                                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

                normal = configure()
                self.assertEqual(0, normal.returncode, normal.stdout)
                self.assertNotEqual(0, build().returncode)
                good = configure("-DQORE_PERF_TARGETS=qore;Util-qmod", "-DQORE_PERF_OPTIONAL_TARGETS=json;absent")
                self.assertEqual(0, good.returncode, good.stdout)
                self.assertIn("optional performance target absent", good.stdout)
                result = build()
                self.assertEqual(0, result.returncode, result.stdout)
                self.assertCountEqual(["shared", "qore", "Util-qmod", "json"],
                                      re.findall(r"^built-([\w-]+)$", result.stdout, re.M))
                bad = configure("-DQORE_PERF_TARGETS=qore;Missing-qmod")
                self.assertNotEqual(0, bad.returncode)
                self.assertIn("required performance target Missing-qmod", bad.stdout)

    def test_targets(self):
        self.assertEqual("QUnit-qmod", targets.target_of("QUnit"))
        self.assertEqual("DataProvider-qmod", targets.target_of("DataProvider"))
        self.assertEqual("json", targets.target_of("json"))
        # C++ test modules in examples/test/module-cpp-api/CMakeLists.txt are resolved directly
        self.assertEqual("uncontrolledprobe", targets.target_of("uncontrolledprobe"))
        self.assertEqual("restrictedbuiltinprobe", targets.target_of("restrictedbuiltinprobe"))
        # a module from the image (not in this tree) has no target
        self.assertIsNone(targets.target_of("process"))
        self.assertIsNone(targets.target_of("xml"))

    def test_build_perf_selects_the_tests_test_perf_runs(self):
        build = (ROOT / "examples/test/docker_test/build-perf.sh").read_text()
        test = (ROOT / "examples/test/docker_test/test-perf.sh").read_text()
        # as the test-perf job sets them, whatever the job's own variables (QORE_EXCLUDE_PERF_TESTS=1 is global)
        self.assertIn('PERF_TESTS=$(QORE_EXCLUDE_PERF_TESTS="" QORE_PERF_TESTS_ONLY=1 ./run_tests.sh -l)', build)
        ci = (ROOT / ".gitlab-ci.yml").read_text()
        perf_job = re.search(r"(?ms)^test-perf:\n.*?(?=^\S)", ci).group(0)
        self.assertRegex(perf_job, r'QORE_PERF_TESTS_ONLY: "1"')
        self.assertRegex(perf_job, r'QORE_EXCLUDE_PERF_TESTS: ""')
        # the selection works in the environment of a job with the global variables
        out = subprocess.run(["sh", "-c", 'QORE_EXCLUDE_PERF_TESTS="" QORE_PERF_TESTS_ONLY=1 ./run_tests.sh -l'],
                             cwd=ROOT, capture_output=True, text=True,
                             env={"PATH": "/usr/bin:/bin", "QORE_EXCLUDE_PERF_TESTS": "1"})
        self.assertEqual(0, out.returncode, out.stderr)
        self.assertEqual(sorted(perf_tests()), sorted(str(ROOT / line) for line in out.stdout.split()))
        for flag, name in (("", "PERF_TARGETS"), ("--optional ", "PERF_OPTIONAL_TARGETS")):
            self.assertIn(name + "=$(python3 -I test/docker_test/perf-build-targets.py " + flag
                          + "${PERF_TESTS} ${EARLY_CHECK_QTESTS} bin/qore-data-provider-i18n)", build)
            self.assertIn('"-DQORE_' + name + '=${' + name + '}"', build)
        self.assertIn("examples/test/docker_test/whole-tree-checks.txt", build)
        self.assertRegex(build, r"make -j\$\{MAKE_JOBS\} qore-perf\n")
        self.assertRegex(test, r"qore_ci_suite \"[^\"]*\" \./run_tests\.sh -P\n")
        # the partial build is not installed
        self.assertNotRegex(test, r"(?m)^\s*cmake --install")

    def test_release_build_tests(self):
        """The tests that check a release build ("# test-release-build: <why>", see test_release_build_markers.py) are
        in the list that build-perf.sh builds for, so their modules are built (issue #6540)"""
        recursion = str((ROOT / "examples/test/qore/stack/recursion-frame-budget.qtest").resolve())
        self.assertIn(recursion, {str(Path(t).resolve()) for t in perf_tests()})
        self.assertIn("QUnit", targets.modules_of([recursion]))


if __name__ == "__main__":
    unittest.main()
