#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Every tool and man page that the build installs belongs to a Debian package.

CMake installs the programs of QORE_BIN_FILES to bin and every man/*.1 to share/man/man1 (CMakeLists.txt); the
Debian build installs them to debian/tmp, and dh_missing fails the package build when a file there is in no
package's .install list (qdbg-mcp and its man page were not, which was found only by a full package build).  This
test checks the same from the sources: each such file matches a pattern of a debian/*.install file.
"""

import fnmatch
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]


def cmake_bin_files():
    """returns the names of the programs that CMakeLists.txt installs from QORE_BIN_FILES"""
    text = (ROOT / "CMakeLists.txt").read_text()
    match = re.search(r"set\(QORE_BIN_FILES\s+(.*?)\)", text, re.S)
    if not match:
        raise AssertionError("CMakeLists.txt has no set(QORE_BIN_FILES ...)")
    return sorted(Path(entry).name for entry in match.group(1).split())


def man_pages():
    """returns the names of the man pages that CMakeLists.txt installs (man/*.1)"""
    return sorted(path.name for path in (ROOT / "man").glob("*.1"))


def install_patterns():
    """returns the patterns of the debian/*.install files, each with the package that it belongs to"""
    patterns = []
    for path in sorted((ROOT / "debian").glob("*.install")):
        for line in path.read_text().splitlines():
            line = line.strip()
            if line and not line.startswith("#"):
                # a line is a source pattern, optionally followed by a destination directory
                patterns.append((line.split()[0], path.stem))
    return patterns


def packages_of(installed_path, patterns):
    return sorted({package for pattern, package in patterns if fnmatch.fnmatchcase(installed_path, pattern)})


def metadata_owners(patterns):
    """returns packages whose debian/*.install pattern owns usr/share/qore/metadata or any path beneath it"""
    return sorted({
        package for pattern, package in patterns
        if pattern.rstrip("/") == "usr/share/qore/metadata"
        or pattern.startswith("usr/share/qore/metadata/")
        or fnmatch.fnmatchcase("usr/share/qore/metadata/", pattern)
        or fnmatch.fnmatchcase("usr/share/qore/metadata/core/x.meta.json", pattern)
    })


class DebianInstalledFilesTest(unittest.TestCase):
    def setUp(self):
        self.patterns = install_patterns()

    def test_lists_are_read(self):
        # the lists that the other tests check are not empty, so that a changed layout cannot pass them vacuously
        self.assertIn("qdbg", cmake_bin_files())
        self.assertIn("qore.1", man_pages())
        self.assertIn(("usr/bin/qdbg", "qore"), self.patterns)

    def test_every_installed_program_is_packaged(self):
        missing = [name for name in cmake_bin_files() if not packages_of(f"usr/bin/{name}", self.patterns)]
        self.assertEqual([], missing, "programs installed by CMake (QORE_BIN_FILES) in no debian/*.install")

    def test_every_installed_man_page_is_packaged(self):
        missing = [name for name in man_pages()
                   if not packages_of(f"usr/share/man/man1/{name}", self.patterns)]
        self.assertEqual([], missing, "man pages installed by CMake (man/*.1) in no debian/*.install")

    def test_each_program_is_in_one_package(self):
        # two packages that install the same file cannot be installed together
        for name in cmake_bin_files():
            with self.subTest(program=name):
                self.assertLessEqual(len(packages_of(f"usr/bin/{name}", self.patterns)), 1)

    def test_qdbg_mcp_is_a_debug_tool(self):
        self.assertEqual(["qore-debug-tools"], packages_of("usr/bin/qdbg-mcp", self.patterns))
        self.assertEqual(["qore-debug-tools"], packages_of("usr/share/man/man1/qdbg-mcp.1", self.patterns))

    def test_runtime_api_metadata_is_in_stdlib(self):
        self.assertEqual(["qore-stdlib"], packages_of("usr/share/qore/metadata/", self.patterns))
        self.assertEqual(["qore-stdlib"], metadata_owners(self.patterns))

    def test_metadata_owners_boundary(self):
        base = [("usr/share/qore/metadata/", "qore-stdlib")]
        cases = [
            ("sibling directory stays green", base + [("usr/share/qore/metadata-other/", "libqore-dev")],
             ["qore-stdlib"]),
            ("sibling glob stays green", base + [("usr/share/qore/metadata-other/*.json", "libqore-dev")],
             ["qore-stdlib"]),
            ("child glob duplicate fails", base + [("usr/share/qore/metadata/*.json", "libqore-dev")],
             ["libqore-dev", "qore-stdlib"]),
            ("child subdir duplicate fails", base + [("usr/share/qore/metadata/core/", "libqore-dev")],
             ["libqore-dev", "qore-stdlib"]),
            ("exact dir without slash duplicate fails", base + [("usr/share/qore/metadata", "libqore-dev")],
             ["libqore-dev", "qore-stdlib"]),
        ]
        for label, patterns, expected in cases:
            with self.subTest(case=label):
                self.assertEqual(expected, metadata_owners(patterns))


if __name__ == "__main__":
    unittest.main()
