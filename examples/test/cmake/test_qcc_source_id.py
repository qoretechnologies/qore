#!/usr/bin/env python3
"""Verify the identity that names the objects of a qcc source, whatever the length of its path (qore#8136).

The objects and sidecars of a source (`<id>.qo`, `<id>.qo.d`, `<id>.qo.declaration-contract.stamp`, the
`<id>.sha256` digest of QORE_QCC_COMPILE_OBJECTS() ...) are named after its identity, which is also the name in the
object's register symbols.  It is the real path of the source with every byte outside [A-Za-z0-9_] replaced by "_";
that made a file name longer than the 255-byte limit (NAME_MAX) for a source in a long directory, and the build
failed with "File name too long".  An identity longer than 128 bytes is now "_h", the first 32 hex digits of the
SHA-256 digest of the real path, "_" and the last 93 bytes of the replaced path.

Three places derive it and must agree: libqore's batch compile (qore_aot_script_source_id(), which names the objects
of `qcc -c --output-dir`), qcc's get_batch_object_path() and QORE_QCC_SOURCE_ID() in cmake/QoreMacros.cmake.  The
test checks the CMake function and qcc against the rule written out here.

The qcc tests use QORE_TEST_BUILD_DIR. Without it, QORE_QCC_EXECUTABLE or the checkout's build/qcc is used.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

if __package__:
    from .build_tools import build_tool
else:
    from build_tools import build_tool

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
#! The file-name limit of Linux and macOS file systems
NAME_MAX = 255
#! The longest source identity (QORE_AOT_SOURCE_ID_MAX in include/qore/intern/QoreAOT.h)
SOURCE_ID_MAX = 128
#! The longest suffix of a file named by the identity: an object's sidecar and a temporary-file suffix
LONGEST_SUFFIX = ".qo.declaration-contract.stamp.4294967295.4294967295.tmp"
#! A short directory for the paths that only the rule and CMake see (it does not exist)
SHORT_DIR = "/qcc-source-id"


def mangle(path):
    """Returns the path with every byte outside [A-Za-z0-9_] replaced by "_"."""
    return re.sub(rb"[^A-Za-z0-9_]", b"_", path.encode()).decode()


def source_id(path):
    """Returns the identity of the source at the real path given, as the rule above states it."""
    mangled = mangle(path)
    if len(mangled) <= SOURCE_ID_MAX:
        return mangled
    digest = hashlib.sha256(path.encode()).hexdigest()[:32]
    return f"_h{digest}_{mangled[len(mangled) - (SOURCE_ID_MAX - 35):]}"


def linked_env(qcc):
    """Returns the environment of an executable that qcc linked: its build's libqore is on the library path.

    A build that omits build-directory RUNPATHs (CMAKE_SKIP_INSTALL_RPATH, as the Debian package build sets) links
    executables that find libqore only on the library path; libqore is built in the directory of qcc.
    """
    env = os.environ.copy()
    variable = "DYLD_LIBRARY_PATH" if sys.platform == "darwin" else "LD_LIBRARY_PATH"
    directory = str(Path(qcc).resolve().parent)
    env[variable] = directory + (os.pathsep + env[variable] if env.get(variable) else "")
    return env


class QccSourceIdTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory(prefix="qore-qcc-source-id-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        # a directory whose path makes a source's mangled path longer than a file name can be
        self.long_dir = self.root.joinpath(*(f"{index}-" + "d" * 98 for index in range(3)))

    @staticmethod
    def boundary_path(length):
        """Returns a path whose mangled form is @p length bytes long.

        It is outside the test directory, whose path can itself be longer (a long TMPDIR), and does not exist: only
        the rule and CMake, which name a path that does not exist as it is, see it."""
        prefix = SHORT_DIR + "/"
        return prefix + "x" * (length - len(prefix) - len(".q")) + ".q"

    def cases(self):
        """Returns the paths whose identities the test checks, with what each checks."""
        long_dir = str(self.long_dir)
        return {
            "short": SHORT_DIR + "/lib/short-name.qc",
            # short, unless TMPDIR is long
            "in the test directory": str(self.root / "lib" / "short-name.qc"),
            "at the limit": self.boundary_path(SOURCE_ID_MAX),
            "one over the limit": self.boundary_path(SOURCE_ID_MAX + 1),
            "long a": long_dir + "/source/a.q",
            "long b": long_dir + "/source/b.q",
            # the last 93 bytes are those of "long a": only the digest tells them apart
            "long a, other start": long_dir.replace("/0-", "/9-", 1) + "/source/a.q",
            # the same mangled path as "long a": only the digest tells them apart
            "long a, other separator": long_dir + "/source-a.q",
            "long a, mangled alike": long_dir + "/source/a_q",
            "long, non-ASCII": long_dir + "/söurce/a.q",
        }

    def cmake_ids(self, paths):
        """Returns the identities that QORE_QCC_SOURCE_ID() gives the paths."""
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        script = self.root / "source-id.cmake"
        lines = [f'include("{(ROOT / "cmake" / "QoreMacros.cmake").as_posix()}")']
        for path in paths:
            lines.append(f'QORE_QCC_SOURCE_ID(_id "{path}")')
            lines.append('message("${_id}")')
        script.write_text("\n".join(lines) + "\n", encoding="utf-8")
        result = subprocess.run([CMAKE, "-P", str(script)], capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return result.stderr.splitlines()

    def test_rule(self):
        """The identities stay within the limit, keep the file name, and tell apart the paths that differ."""
        ids = {name: source_id(path) for name, path in self.cases().items()}
        self.assertEqual(mangle(self.cases()["short"]), ids["short"], "a short identity is the mangled path")
        self.assertEqual(mangle(self.cases()["at the limit"]), ids["at the limit"],
                         "an identity of the longest length is the mangled path")
        for name, value in ids.items():
            self.assertLessEqual(len(value), SOURCE_ID_MAX, name)
            self.assertLessEqual(len(value + LONGEST_SUFFIX), NAME_MAX, name)
            self.assertRegex(value, r"^[A-Za-z0-9_]+$", name)
        self.assertEqual(len(set(ids.values())), len(ids), f"every path has an identity of its own: {ids}")
        self.assertTrue(ids["long a"].endswith("_source_a_q"), "the identity ends with the file name")
        self.assertEqual(ids["long a"][-93:], ids["long a, other start"][-93:])
        self.assertEqual(mangle(self.cases()["long a"]), mangle(self.cases()["long a, other separator"]))

    def test_cmake(self):
        """QORE_QCC_SOURCE_ID() follows the rule, and gives the same identity each time."""
        cases = self.cases()
        expected = [source_id(path) for path in cases.values()]
        self.assertEqual(expected, self.cmake_ids(list(cases.values())))
        self.assertEqual(expected, self.cmake_ids(list(cases.values())), "the identity is deterministic")

    def test_qcc_batch(self):
        """qcc -c --output-dir names the objects of long paths as CMake does, and links them."""
        qcc = build_tool(ROOT, "qcc", "QORE_QCC_EXECUTABLE")
        sources = self.write_sources()
        expected = sorted(source_id(path) + ".qo" for path in sources)
        self.assertEqual(sorted(name + ".qo" for name in self.cmake_ids(sources)), expected,
                         "CMake names the objects as qcc must")
        for attempt in ("first", "second"):
            out = self.root / f"qo-{attempt}"
            out.mkdir()
            result = subprocess.run([qcc, "-c", f"--output-dir={out}", f"--depfile-dir={out}", *sources],
                                    capture_output=True, text=True)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertNotIn("File name too long", result.stderr)
            objects = sorted(path.name for path in out.glob("*.qo"))
            self.assertEqual(expected, objects, f"{attempt} compile: {result.stdout + result.stderr}")
            depfiles = sorted(path.name for path in out.glob("*.qo.d"))
            self.assertEqual([name + ".d" for name in expected], depfiles, "each depfile is named after its object")
        # the object's register symbol carries the identity, which the link derives from the object's file name
        app = self.root / "app"
        objects = sorted(str(path) for path in (self.root / "qo-first").glob("*.qo"))
        result = subprocess.run([qcc, "-o", str(app), *objects], capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        result = subprocess.run([str(app)], capture_output=True, text=True, env=linked_env(qcc))
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual([f"source {index}" for index in range(len(sources))], result.stdout.splitlines(),
                         "the executable registers every object and runs the code of each")

    def test_qcc_multi_source_executable(self):
        """qcc -o with several sources of long paths names its temporary objects as its batch compile does."""
        qcc = build_tool(ROOT, "qcc", "QORE_QCC_EXECUTABLE")
        sources = self.write_sources()
        app = self.root / "app"
        # qcc finds the objects that its batch compile wrote by their names; it named them after it had ended the
        # library, whose OpenSSL providers the digest of a long path needs
        result = subprocess.run([qcc, "-o", str(app), *sources], capture_output=True, text=True)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        result = subprocess.run([str(app)], capture_output=True, text=True, env=linked_env(qcc))
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual([f"source {index}" for index in range(len(sources))], result.stdout.splitlines())

    def write_sources(self):
        """Writes sources at the long paths of the cases; the first has the entry function, which calls them all.

        Returns their paths."""
        cases = self.cases()
        names = ["long a", "long b", "long a, other start", "long a, other separator", "long a, mangled alike",
                 "in the test directory"]
        sources = []
        for index, name in enumerate(names):
            path = Path(cases[name])
            path.parent.mkdir(parents=True, exist_ok=True)
            text = f'%modern\nsub f{index}() {{ printf("source {index}\\n"); }}\n'
            if not index:
                text += "sub main() {\n" + "".join(f"    f{i}();\n" for i in range(len(names))) + "}\n"
            path.write_text(text, encoding="utf-8")
            sources.append(str(path))
        return sources

    def test_qcc_missing_source(self):
        """A source that does not exist is an error, and no object is named for it."""
        qcc = build_tool(ROOT, "qcc", "QORE_QCC_EXECUTABLE")
        out = self.root / "qo"
        out.mkdir()
        present = self.long_dir / "present.q"
        present.parent.mkdir(parents=True)
        present.write_text('%modern\nprintf("present\\n");\n', encoding="utf-8")
        result = subprocess.run([qcc, "-c", f"--output-dir={out}", str(present), str(self.long_dir / "absent.q")],
                                capture_output=True, text=True)
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual([], list(out.glob("*absent*")))


if __name__ == "__main__":
    unittest.main()
