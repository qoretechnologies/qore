#!/usr/bin/env python3
"""Verify that a qcc source group builds in an empty build directory when its shared parse fails (qore#7727).

QORE_QCC_COMPILE_OBJECTS() first compiles a group of sources in one shared parse (tools/qore-qo-batch-bootstrap);
when that parse fails and no component spans several sources, the helper falls back to compiling each source on its
own and succeeds.  That run published nothing, so it put the group's ordering token, which is also the output of its
recipe, back as it was before; in an empty build directory there was none, so it removed it, and the Makefile
generator then stopped at the next target that depends on it: "No rule to make target
.../.qcc-scc/.qcc-batch-bootstrap.stamp, needed by .../.qcc-incremental-plan.stamp".  A build directory with a stamp
left from an earlier build did not show it.

The two sources of the group here define the same function: each compiles on its own, and their shared parse fails.

The long-path variants build a group whose sources are in a directory whose path, mangled, is longer than the
255-byte limit of a file name (NAME_MAX), as with a long TMPDIR: the objects and sidecars of a source were named after
its whole mangled path, and the build failed with "File name too long" (qore#8136).  Their sources compile together,
so qcc names the objects of the shared parse itself (qcc -c --output-dir), and its names must be the ones that
QORE_QCC_SOURCE_ID() gave CMake.

The test needs qcc and qore: QORE_QCC_EXECUTABLE and QORE_BINARY, or the build in QORE_TEST_BUILD_DIR, or the ones in
the PATH.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import hashlib
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
HELPERS = ("incremental", "source-order", "batch-bootstrap", "incremental-plan", "prune")
#! The file-name limit of Linux and macOS file systems
NAME_MAX = 255
#! The longest source identity (QORE_AOT_SOURCE_ID_MAX in include/qore/intern/QoreAOT.h)
SOURCE_ID_MAX = 128


def source_id(path):
    """Returns the identity that names the objects of the source at the real path given (QORE_QCC_SOURCE_ID())."""
    mangled = re.sub(r"[^A-Za-z0-9_]", "_", path)
    if len(mangled) <= SOURCE_ID_MAX:
        return mangled
    digest = hashlib.sha256(path.encode()).hexdigest()[:32]
    return f"_h{digest}_{mangled[len(mangled) - (SOURCE_ID_MAX - 35):]}"


def find_tool(env_name, name):
    """Returns the path of a Qore tool: from the environment, the test build, or the PATH."""
    path = os.environ.get(env_name)
    if path:
        return path
    build = os.environ.get("QORE_TEST_BUILD_DIR")
    if build and (Path(build) / name).is_file():
        return str(Path(build) / name)
    return shutil.which(name)


class QccFreshBuildTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        self.qcc = find_tool("QORE_QCC_EXECUTABLE", "qcc")
        self.qore = find_tool("QORE_BINARY", "qore")
        if not self.qcc or not self.qore:
            self.skipTest("qcc and qore are required")
        # qore runs qore-qo-source-order at configure time, which loads binary modules (json): those of the build that
        # qore belongs to, as test_user_module_resources does, and only then the ones in QORE_MODULE_DIR.  A build
        # configured without an install prefix (the macOS CI job) has no module directory of its own, and the modules
        # installed in a prefix belong to another libqore
        self.env = os.environ.copy()
        build_dir = Path(self.env.get("QORE_TEST_BUILD_DIR", Path(self.qore).resolve().parent))
        module_dirs = [ROOT / "qlib", *sorted((build_dir / "modules").glob("*/"))]
        if self.env.get("QORE_MODULE_DIR"):
            module_dirs.extend(self.env["QORE_MODULE_DIR"].split(os.pathsep))
        self.env["QORE_MODULE_DIR"] = os.pathsep.join(map(str, module_dirs))
        directory = tempfile.TemporaryDirectory(prefix="qore-qcc-fresh-build-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def write_project(self, source, conflicting=True):
        """Writes the project of a group of two sources, which with @p conflicting cannot compile together."""
        source.mkdir(parents=True)
        for name in ("a", "b"):
            # each source compiles on its own; in one shared parse, the second definition of dup() is an error
            sub = "dup" if conflicting else f"sub_{name}"
            (source / f"{name}.q").write_text(f'%modern\nsub {sub}() {{}}\nprintf("{name}\\n");\n')
        helpers = "\n".join(f'set(QORE_QCC_{helper.upper().replace("-", "_")}_HELPER '
                            f'"{(ROOT / "tools" / ("qore-qo-" + helper)).as_posix()}")' for helper in HELPERS)
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QccFreshBuild NONE)
include("{(ROOT / "cmake" / "QoreMacros.cmake").as_posix()}")
set(QORE_QCC_EXECUTABLE "{Path(self.qcc).as_posix()}")
set(QORE_EXECUTABLE "{Path(self.qore).as_posix()}")
{helpers}
QORE_QCC_COMPILE_OBJECTS(objects GROUP Probe OUTPUT_DIR ${{CMAKE_BINARY_DIR}}/qo
    SCRIPT_DIR ${{CMAKE_BINARY_DIR}}/qo-scripts SOURCES a.q b.q ORDER_TARGETS_VAR order_targets)
add_custom_target(objects ALL)
add_dependencies(objects ${{order_targets}})
''')

    def build(self, generator, source=None, conflicting=True):
        """Configures and builds the group twice in an empty build directory with the given generator.

        Returns the build directory."""
        if source is None:
            source = self.root / "source"
        self.write_project(source, conflicting)
        build = self.root / ("build-" + generator.split()[0].lower())
        configure = subprocess.run([CMAKE, "-S", str(source), "-B", str(build), "-G", generator],
                                   capture_output=True, text=True, env=self.env)
        self.assertEqual(0, configure.returncode, configure.stdout + configure.stderr)
        output = ""
        for attempt in ("first", "second"):
            result = subprocess.run([CMAKE, "--build", str(build)], capture_output=True, text=True, env=self.env)
            output += result.stdout + result.stderr
            self.assertEqual(0, result.returncode, f"{generator}, {attempt} build:\n{output}")
        self.assertNotIn("File name too long", output)
        if conflicting:
            self.assertIn("batch bootstrap failed; falling back to per-source compilation", output,
                          "the shared parse of the group fails, and the helper falls back")
        else:
            self.assertNotIn("batch bootstrap failed", output, "the sources compile together")
        self.assertNotIn("No rule to make target", output)
        objects = sorted(path.name for path in (build / "qo").glob("*.qo"))
        expected = sorted(source_id(str((source / f"{name}.q").resolve())) + ".qo" for name in ("a", "b"))
        self.assertEqual(expected, objects, "each source was compiled to the object that its identity names")
        return build

    def build_long_path(self, generator):
        """Builds a group whose sources are in a directory whose mangled path is longer than a file name can be."""
        # three components of 100 bytes each: each is a valid file name, and the mangled path is over NAME_MAX
        source = self.root.joinpath(*(f"{index}-" + "d" * 98 for index in range(3)), "source")
        self.assertGreater(len(re.sub(r"[^A-Za-z0-9_]", "_", str(source.resolve() / "a.q"))), NAME_MAX)
        build = self.build(generator, source, conflicting=False)
        too_long = [str(path) for path in build.rglob("*") if len(path.name.encode()) > NAME_MAX]
        self.assertEqual([], too_long, "no generated file name is longer than NAME_MAX")
        for path in (build / "qo").glob("*.qo"):
            self.assertEqual(SOURCE_ID_MAX + len(".qo"), len(path.name), f"a bounded object name: {path.name}")
            self.assertRegex(path.name, r"^_h[0-9a-f]{32}_.*_source_[ab]_q\.qo$",
                             "the bounded name keeps the end of the path, with the file name")

    def test_makefiles(self):
        """An empty build directory builds with the Makefile generator, whose next target needs the token."""
        if not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        self.build("Unix Makefiles")

    def test_ninja(self):
        """An empty build directory builds with Ninja too."""
        if not shutil.which("ninja"):
            self.skipTest("ninja is required for the Ninja generator")
        self.build("Ninja")

    def test_makefiles_long_path(self):
        """Sources in a directory whose mangled path is longer than NAME_MAX build with the Makefile generator."""
        if not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        self.build_long_path("Unix Makefiles")

    def test_ninja_long_path(self):
        """Sources in a directory whose mangled path is longer than NAME_MAX build with Ninja."""
        if not shutil.which("ninja"):
            self.skipTest("ninja is required for the Ninja generator")
        self.build_long_path("Ninja")


if __name__ == "__main__":
    unittest.main()
