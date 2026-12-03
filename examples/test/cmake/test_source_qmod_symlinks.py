#!/usr/bin/env python3
"""Verify the source qmod link scripts (cmake/EnsureSourceQmodSymlinks.cmake, cmake/RemoveSourceQmodSymlinks.cmake)
with CMAKE_EXECUTABLE (or cmake): which source qlib/ links to the built qmods they create, repair and remove, and that
they print no warning.

The qmod directory of a split module links its resource directories back into the source qlib/ (as
FhirRestDataProvider/fhir does), and file(GLOB_RECURSE) in script mode, where the policies of the project do not
apply, warned on every build that CMP0009 was not set when it met that link.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")


@unittest.skipIf(os.name == "nt", "the build links qmods only where symbolic links are available")
class SourceQmodSymlinksTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        directory = tempfile.TemporaryDirectory(prefix="qore-source-qmod-links-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.qlib, self.qmods = self.root / "qlib", self.root / "build" / "qlib-qmod"
        # a flat module, a split module with a resource directory, a qmod with no source module
        (self.qlib / "Split" / "data").mkdir(parents=True)
        (self.qmods / "Split").mkdir(parents=True)
        for path in (self.qlib / "Flat.qm", self.qlib / "Split" / "Split.qm", self.qlib / "Real.qm"):
            path.write_text("%modern\n")
        (self.qlib / "Split" / "data" / "schema.json").write_text("{}\n")
        # module sources and a real qmod in the resource directory: no module of this tree, never to be touched
        (self.qlib / "Split" / "data" / "Inner.qm").write_text("%modern\n")
        (self.qlib / "Split" / "data" / "Inner.qmod").write_text("real inner qmod\n")
        # a real qmod in the source tree is never replaced
        (self.qlib / "Real.qmod").write_text("real qmod\n")
        for path in (self.qmods / "Flat.qmod", self.qmods / "Split" / "Split.qmod", self.qmods / "Real.qmod",
                     self.qmods / "NoSource.qmod"):
            path.write_text("qmod\n")
        # the build links the resource directory beside the split module's qmod
        (self.qmods / "Split" / "data").symlink_to(self.qlib / "Split" / "data")

    def run_script(self, name, *defines):
        result = subprocess.run([CMAKE, f"-DQORE_SOURCE_QLIB_DIR={self.qlib}", f"-DQORE_BUILD_QMOD_DIR={self.qmods}",
                                 *defines, "-P", str(ROOT / "cmake" / name)],
                                capture_output=True, text=True, timeout=60)
        output = result.stdout + result.stderr
        self.assertEqual(0, result.returncode, output)
        self.assertNotRegex(output, r"(?i)warning", output)
        return output

    def ensure(self, *defines):
        return self.run_script("EnsureSourceQmodSymlinks.cmake", *defines)

    def links(self):
        """Returns the links below the source qlib/ and their targets"""
        return {str(path.relative_to(self.qlib)): os.readlink(path)
                for path in sorted(self.qlib.rglob("*.qmod")) if path.is_symlink()}

    def assert_untouched(self):
        self.assertEqual("real qmod\n", (self.qlib / "Real.qmod").read_text())
        self.assertFalse((self.qlib / "Real.qmod").is_symlink())
        self.assertEqual("real inner qmod\n", (self.qlib / "Split" / "data" / "Inner.qmod").read_text())
        self.assertFalse((self.qlib / "Split" / "data" / "Inner.qmod").is_symlink())
        self.assertTrue((self.qmods / "Split" / "data").is_symlink())

    def test_ensure_links_the_modules_of_the_tree(self):
        expected = {"Flat.qmod": str(self.qmods / "Flat.qmod"), "Split/Split.qmod": str(self.qmods / "Split/Split.qmod")}
        output = self.ensure()
        self.assertEqual(expected, self.links())
        self.assertIn("2 created, 0 fixed, 0 removed, 0 stale", output)
        self.assert_untouched()
        # nothing to do
        self.assertNotIn("Source qmod symlinks ensured", self.ensure())
        self.assertEqual(expected, self.links())

        # a link to another file is repaired, a link whose target is gone is removed
        (self.qlib / "Flat.qmod").unlink()
        (self.qlib / "Flat.qmod").symlink_to(self.qmods / "NoSource.qmod")
        (self.qlib / "Gone.qmod").symlink_to(self.qmods / "Gone.qmod")
        output = self.ensure()
        self.assertIn("0 created, 1 fixed, 1 removed, 0 stale", output)
        self.assertEqual(expected, self.links())
        self.assert_untouched()

        # a qmod older than the format stamp is not linked, and its link is removed
        stamp = self.root / "build" / "qcc-format.stamp"
        stamp.write_text("format=1\n")
        os.utime(self.qmods / "Flat.qmod", (1_000_000_000, 1_000_000_000))
        os.utime(stamp, (1_000_000_100, 1_000_000_100))
        output = self.ensure(f"-DQORE_QCC_FORMAT_STAMP={stamp}")
        self.assertEqual({"Split/Split.qmod": expected["Split/Split.qmod"]}, self.links())
        self.assertIn("1 removed", output)
        self.assert_untouched()

    def test_remove_drops_only_the_links_into_the_tree(self):
        self.ensure()
        other = self.root / "other" / "qlib-qmod" / "Other.qmod"
        other.parent.mkdir(parents=True)
        other.write_text("qmod\n")
        (self.qlib / "Other.qmod").symlink_to(other)
        output = self.run_script("RemoveSourceQmodSymlinks.cmake")
        self.assertIn("Removed 2 generated source qmod symlink(s)", output)
        self.assertEqual({"Other.qmod": str(other)}, self.links())
        self.assert_untouched()


if __name__ == "__main__":
    unittest.main()
