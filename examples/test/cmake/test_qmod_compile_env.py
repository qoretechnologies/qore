#!/usr/bin/env python3
"""Verify the environment and the extra dependencies of the qmod AOT compile of a user module (qore#8654):
QORE_QMOD_COMPILE_ENV, QORE_QMOD_COMPILE_ENV_<name>, QORE_QMOD_COMPILE_DEPENDS and QORE_QMOD_COMPILE_DEPENDS_<name>,
with CMAKE_EXECUTABLE (or cmake), and the Makefile and (if available) Ninja generators.

A stand-in for qcc writes the module and logs, for each compile, the module and the values of the test's variables in
its environment.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")

# writes the -o output and its depfile, and logs the module and the test's variables in its environment
FAKE_QCC = r'''import json
import os
import sys
from pathlib import Path
args = sys.argv[1:]
output = Path(args[args.index("-o") + 1])
depfile = Path(next(arg for arg in args if arg.startswith("--depfile=")).split("=", 1)[1])
source = Path(args[args.index("-m") + 1])
env = {name: value for name, value in os.environ.items() if name.startswith("QMOD_ENV_TEST_")}
env["QORE_MODULE_DIR"] = os.environ.get("QORE_MODULE_DIR")
with open(Path(__file__).parent / "compiles.log", "a") as log:
    log.write(json.dumps({"module": output.name, "env": env}) + "\n")
output.write_text("qmod\n")
depfile.write_text(f"{output}: \\\n    {source}\n")
'''


def clean_environment():
    """The environment of the test's cmake runs: without the variables that the stand-in for qcc logs, so that only
    the values that the build gives the compile are seen"""
    return {name: value for name, value in os.environ.items() if not name.startswith("QMOD_ENV_TEST_")}


class QmodCompileEnvTest(unittest.TestCase):
    generator = "Unix Makefiles"

    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        if self.generator == "Ninja":
            if not shutil.which("ninja"):
                self.skipTest("ninja is required for the Ninja generator")
        elif not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        directory = tempfile.TemporaryDirectory(prefix="qore-qmod-compile-env-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source, self.build = self.root / "source", self.root / "build"
        (self.source / "qlib").mkdir(parents=True)
        for name in ("Probe", "Other"):
            (self.source / "qlib" / f"{name}.qm").write_text("%modern\n")
        (self.source / "qcc.py").write_text(FAKE_QCC)
        qcc = self.source / "qcc"
        qcc.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{self.source / "qcc.py"}" "$@"\n')
        qcc.chmod(0o755)
        (self.source / "qcc-format.stamp").write_text("format\n")
        self.input = self.root / "generated.jar"
        self.input.write_text("jar\n")
        # older than any output of the build, so that touching it later makes it newer than they are
        past = self.input.stat().st_mtime - 100
        os.utime(self.input, (past, past))
        (self.source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QmodCompileEnv NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES ON)
set(QORE_QCC_EXECUTABLE "{qcc.as_posix()}")
set(QCC_FORMAT_STAMP "${{CMAKE_SOURCE_DIR}}/qcc-format.stamp")
set(QORE_AOT_LINK_SOURCE_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_QM_METADATA_ENV "QORE_MODULE_DIR=metadata-env")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
file(WRITE "${{CMAKE_BINARY_DIR}}/have-hook.txt" "${{QORE_HAVE_QMOD_COMPILE_ENV}}")
include("${{CMAKE_SOURCE_DIR}}/settings.cmake")
qore_user_module("qlib/Probe.qm")
qore_user_module("qlib/Other.qm")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
''')
        self.settings("")
        result = subprocess.run([CMAKE, "-G", self.generator, "-S", str(self.source), "-B", str(self.build)],
                                capture_output=True, text=True, timeout=60, env=clean_environment())
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def settings(self, text):
        (self.source / "settings.cmake").write_text(text)

    def compiles(self):
        log = self.source / "compiles.log"
        return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

    def build_all(self):
        """Builds both modules and returns the compiles of that build: module file name -> its environment"""
        before = len(self.compiles())
        result = subprocess.run([CMAKE, "--build", str(self.build), "--target", "Probe-qmod", "Other-qmod"],
                                capture_output=True, text=True, timeout=120, env=clean_environment())
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        new = self.compiles()[before:]
        rv = {c["module"]: c["env"] for c in new}
        self.assertEqual(len(new), len(rv), f"a module was compiled more than once: {new}")
        return rv

    def test_hook_is_reported(self):
        self.assertEqual("TRUE", (self.build / "have-hook.txt").read_text())

    def test_without_the_hook_the_compile_gets_the_metadata_env_only(self):
        self.assertEqual({
            "Probe.qmod": {"QORE_MODULE_DIR": "metadata-env"},
            "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"},
        }, self.build_all())
        self.assertEqual({}, self.build_all(), "nothing changed: nothing is compiled")

    def test_general_and_module_environment(self):
        self.build_all()
        # the general value applies to every module, the module's own to that module only, after the general one;
        # an assignment of QORE_QMOD_COMPILE_ENV comes after those of QORE_QM_METADATA_ENV
        self.settings('set(QORE_QMOD_COMPILE_ENV "QMOD_ENV_TEST_ALL=all" "QMOD_ENV_TEST_ONE=general" '
                      '"QORE_MODULE_DIR=compile-env")\n'
                      'set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=probe")\n')
        self.assertEqual({
            "Probe.qmod": {"QMOD_ENV_TEST_ALL": "all", "QMOD_ENV_TEST_ONE": "probe",
                           "QORE_MODULE_DIR": "compile-env"},
            "Other.qmod": {"QMOD_ENV_TEST_ALL": "all", "QMOD_ENV_TEST_ONE": "general",
                           "QORE_MODULE_DIR": "compile-env"},
        }, self.build_all())
        self.assertEqual({}, self.build_all(), "nothing changed: nothing is compiled")

    def test_changed_module_value_rebuilds_that_module_only(self):
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=first")\n')
        self.assertEqual({
            "Probe.qmod": {"QMOD_ENV_TEST_ONE": "first", "QORE_MODULE_DIR": "metadata-env"},
            "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"},
        }, self.build_all())
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=second")\n')
        self.assertEqual({"Probe.qmod": {"QMOD_ENV_TEST_ONE": "second", "QORE_MODULE_DIR": "metadata-env"}},
                         self.build_all())
        # removing it rebuilds that module, which then gets no value
        self.settings("")
        self.assertEqual({"Probe.qmod": {"QORE_MODULE_DIR": "metadata-env"}}, self.build_all())
        self.assertEqual({}, self.build_all())

    def test_module_dependency_rebuilds_that_module_only(self):
        self.settings(f'set(QORE_QMOD_COMPILE_DEPENDS_Probe "{self.input.as_posix()}")\n')
        self.assertEqual({"Probe.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())
        os.utime(self.input, None)
        self.assertEqual({"Probe.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())

    def test_general_dependency_rebuilds_every_module(self):
        self.settings(f'set(QORE_QMOD_COMPILE_DEPENDS "{self.input.as_posix()}")\n')
        self.build_all()
        os.utime(self.input, None)
        self.assertEqual({"Probe.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())


class QmodCompileEnvNinjaTest(QmodCompileEnvTest):
    generator = "Ninja"


if __name__ == "__main__":
    unittest.main()
