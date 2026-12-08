"""Regression tests for build-tool selection in the CMake tests (qore#8698).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

if __package__:
    from . import test_qcc_fresh_build as fresh
    from . import test_qcc_source_id as source_id
    from . import test_user_module_resources as resources
else:
    import test_qcc_fresh_build as fresh
    import test_qcc_source_id as source_id
    import test_user_module_resources as resources


class BuildToolSelectionTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.build = self.root / "obj-test"
        self.build.mkdir()
        decoys = self.root / "installed"
        decoys.mkdir()
        # Executable decoys make PATH lookup observable without invoking an installed Qore.
        self.suffix = ".exe" if os.name == "nt" else ""
        for tool in ("qcc", "qore"):
            (decoys / (tool + self.suffix)).touch(mode=0o755)
        env = os.environ.copy()
        for key in ("QORE_TEST_BUILD_DIR", "QORE_QCC_EXECUTABLE", "QORE_QPP_EXECUTABLE", "QORE_BINARY"):
            env.pop(key, None)
        env["PATH"] = str(decoys) + os.pathsep + env.get("PATH", "")
        env_patch = patch.dict(os.environ, env, clear=True)
        env_patch.start()
        self.addCleanup(env_patch.stop)
        for module in (resources, fresh, source_id):
            root_patch = patch.object(module, "ROOT", self.root)
            root_patch.start()
            self.addCleanup(root_patch.stop)

    def check_selection(self, case, directory, name, exception):
        with self.assertRaises((AssertionError, unittest.SkipTest)) as caught:
            case()
        self.assertIsInstance(caught.exception, exception)
        self.assertIn(str(directory / (name + self.suffix)), str(caught.exception))

    def test_explicit_incomplete_build_fails_for_each_missing_tool(self):
        os.environ["QORE_TEST_BUILD_DIR"] = str(self.build)
        self.check_selection(resources.UserModuleResourcesTest().test_docs_fast_from_out_of_tree_build,
                             self.build, "qore", AssertionError)
        case = source_id.QccSourceIdTest("test_qcc_missing_source")
        case.setUp()
        self.addCleanup(case.doCleanups)
        self.check_selection(case.test_qcc_missing_source, self.build, "qcc", AssertionError)
        (self.build / ("qcc" + self.suffix)).touch(mode=0o755)
        self.check_selection(fresh.QccFreshBuildTest().setUp, self.build, "qore", AssertionError)

    def test_implicit_missing_build_skips_despite_path_tools(self):
        build = self.root / "build"
        case = source_id.QccSourceIdTest("test_qcc_missing_source")
        case.setUp()
        self.addCleanup(case.doCleanups)
        for entry in (case.test_qcc_missing_source, fresh.QccFreshBuildTest().setUp):
            with self.subTest(entry=entry.__qualname__):
                self.check_selection(entry, build, "qcc", unittest.SkipTest)

    def test_build_directory_takes_precedence_over_explicit_paths(self):
        os.environ["QORE_TEST_BUILD_DIR"] = str(self.build)
        case = fresh.QccFreshBuildTest()
        self.addCleanup(case.doCleanups)
        for name, variable in (("qcc", "QORE_QCC_EXECUTABLE"), ("qore", "QORE_BINARY")):
            filename = name + self.suffix
            os.environ[variable] = str(self.root / "installed" / filename)
            (self.build / filename).touch(mode=0o755)
        case.setUp()
        self.assertEqual(self.build / ("qcc" + self.suffix), case.qcc)
        self.assertEqual(self.build / ("qore" + self.suffix), case.qore)

    def test_explicit_tool_path_without_build_directory(self):
        for name, variable in (("qcc", "QORE_QCC_EXECUTABLE"), ("qore", "QORE_BINARY")):
            with self.subTest(tool=name):
                tool = self.build / (name + self.suffix)
                with patch.dict(os.environ, {variable: str(tool)}):
                    with self.assertRaises(AssertionError) as missing:
                        fresh.build_tool(self.root, name, variable)
                    self.assertIn(str(tool), str(missing.exception))
                    tool.touch(mode=0o755)
                    self.assertEqual(tool, fresh.build_tool(self.root, name, variable))
                with patch.dict(os.environ, {variable: name}):
                    with self.assertRaisesRegex(AssertionError, variable):
                        fresh.build_tool(self.root, name, variable)

    def test_tree_scan_selects_complete_build_as_one_set(self):
        partial = self.root / "build"
        partial.mkdir()
        (partial / "CMakeCache.txt").write_text("")
        (partial / "libqore.so").write_text("")
        (partial / ("qore" + self.suffix)).touch(mode=0o755)
        complete = self.root / "build-debug"
        complete.mkdir()
        (complete / "CMakeCache.txt").write_text("")
        (complete / "libqore.so").write_text("")
        (complete / ("qore" + self.suffix)).touch(mode=0o755)
        (complete / ("qcc" + self.suffix)).touch(mode=0o755)
        case = fresh.QccFreshBuildTest()
        self.addCleanup(case.doCleanups)
        case.setUp()
        self.assertEqual(complete / ("qcc" + self.suffix), case.qcc)
        self.assertEqual(complete / ("qore" + self.suffix), case.qore)
