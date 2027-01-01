#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Verify that Qore's own qlib AOT build stops on UNASSIGNED-VARIABLE while external builds do not (qore#10491).

Qore's root CMakeLists.txt sets QORE_QMOD_EXTRA_FLAGS to `-w unassigned-variable`, which
QORE_USER_MODULE_AOT_RULES() passes to qcc when compiling qlib .qmod targets.  External module
repositories and Qorus include cmake/QoreMacros.cmake without setting QORE_QMOD_EXTRA_FLAGS, so
their .qmod builds keep QP_WARN_MODULES semantics and are not broken by unassigned-variable warnings.
"""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
QCC = Path(os.environ.get("QORE_QCC_EXECUTABLE", ROOT / "build/qcc")).resolve()
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")

UNASSIGNED_SINGLE = """%modern
module UnassignedSingle {
    version = "1.0";
    desc = "deliberate unassigned-variable example for qlib build check";
    author = "Qore";
    license = "MIT";
}
public auto sub bad_read() {
    int x;
    return x;
}
"""

UNASSIGNED_SPLIT_QM = """%modern
module UnassignedSplit {
    version = "1.0";
    desc = "deliberate split-module unassigned-variable example";
    author = "Qore";
    license = "MIT";
}
"""

UNASSIGNED_SPLIT_QC = """public auto sub split_bad_read() {
    int x;
    return x;
}
"""

CLEAN_SINGLE = """%modern
module CleanSingle {
    version = "1.0";
    desc = "clean module for qlib build check";
    author = "Qore";
    license = "MIT";
}
public int sub good_read() {
    int x = 1;
    return x;
}
"""


def qlib_extra_flags_line():
    """Returns the QORE_QMOD_EXTRA_FLAGS setting from the root CMakeLists.txt."""
    text = (ROOT / "CMakeLists.txt").read_text()
    match = re.search(r"^set\(QORE_QMOD_EXTRA_FLAGS\b[^\n]*\)$", text, re.M)
    if not match:
        raise AssertionError("CMakeLists.txt does not set QORE_QMOD_EXTRA_FLAGS")
    return match.group(0)


class QlibUnassignedVariableCheckTest(unittest.TestCase):
    def setUp(self):
        if not QCC.is_file():
            self.skipTest(f"requires the build's qcc ({QCC}; set QORE_QCC_EXECUTABLE)")
        self.env = dict(os.environ, QORE_LIBDIR=str(QCC.parent), LD_LIBRARY_PATH=str(QCC.parent),
                        DYLD_LIBRARY_PATH=str(QCC.parent))

    def _configure_project(self, include_qlib_flags, modules):
        temp = tempfile.TemporaryDirectory(prefix="qore-qlib-unassigned-check-")
        self.addCleanup(temp.cleanup)
        root = Path(temp.name)
        source = root / "source"
        build = root / "build"
        prefix = root / "prefix"
        (source / "qlib").mkdir(parents=True)
        (source / "format.stamp").touch()

        mod_calls = []
        for rel, content in modules.items():
            dest = source / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(content)
        seen_targets = set()
        for rel in modules:
            parts = Path(rel).parts
            if len(parts) == 2:
                mod_arg = rel
            else:
                mod_arg = str(Path(parts[0]) / parts[1])
            if mod_arg not in seen_targets:
                seen_targets.add(mod_arg)
                mod_calls.append(f'qore_user_module("{mod_arg}")')

        extra_flags = qlib_extra_flags_line() if include_qlib_flags else ""
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QlibUnassignedCheck NONE)
set(QORE_INSTALL_COMPONENT_QLIB_AOT qore-qlib-aot)
set(QORE_QMOD_INSTALL_COMPONENT ${{QORE_INSTALL_COMPONENT_QLIB_AOT}})
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(MODULE_DIR "${{CMAKE_INSTALL_PREFIX}}/lib/qore-modules")
set(USER_MODULE_DIR "${{CMAKE_INSTALL_PREFIX}}/share/qore-modules")
set(MODULE_VER_DIR "${{MODULE_DIR}}/3.0.0")
set(USER_MODULE_VER_DIR "${{USER_MODULE_DIR}}/3.0.0")
include("{ROOT.as_posix()}/cmake/QoreExternalModuleDirs.cmake")
qore_build_module_env(QORE_QM_METADATA_ENV "${{CMAKE_SOURCE_DIR}}/qlib")
set(QORE_BUILD_AOT_MODULES ON)
set(QORE_AOT_LINK_SOURCE_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_AOT_MODULES_DIR lib/qore-modules)
set(QORE_QCC_EXECUTABLE "{QCC.as_posix()}")
set(QCC_FORMAT_STAMP "${{CMAKE_SOURCE_DIR}}/format.stamp")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
{extra_flags}
{chr(10).join(mod_calls)}
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
''')
        res = subprocess.run([CMAKE, "-S", str(source), "-B", str(build),
                              f"-DCMAKE_INSTALL_PREFIX={prefix}"],
                             env=self.env, text=True, capture_output=True, timeout=180)
        self.assertEqual(0, res.returncode, res.stdout + res.stderr)
        return build

    def test_qlib_build_stops_on_unassigned_single_module(self):
        build = self._configure_project(True, {"qlib/UnassignedSingle.qm": UNASSIGNED_SINGLE})
        res = subprocess.run([CMAKE, "--build", str(build), "--target", "UnassignedSingle-qmod"],
                             env=self.env, text=True, capture_output=True, timeout=180)
        output = res.stdout + res.stderr
        self.assertNotEqual(0, res.returncode, f"expected qlib build to fail on UNASSIGNED-VARIABLE:\n{output}")
        self.assertIn("UNASSIGNED-VARIABLE", output)

    def test_qlib_build_stops_on_unassigned_split_module(self):
        build = self._configure_project(True, {
            "qlib/UnassignedSplit/UnassignedSplit.qm": UNASSIGNED_SPLIT_QM,
            "qlib/UnassignedSplit/UnassignedSplit.qc": UNASSIGNED_SPLIT_QC,
        })
        res = subprocess.run([CMAKE, "--build", str(build), "--target", "UnassignedSplit-qmod"],
                             env=self.env, text=True, capture_output=True, timeout=180)
        output = res.stdout + res.stderr
        self.assertNotEqual(0, res.returncode, f"expected split qlib build to fail on UNASSIGNED-VARIABLE:\n{output}")
        self.assertIn("UNASSIGNED-VARIABLE", output)

    def test_qlib_build_succeeds_on_clean_module(self):
        build = self._configure_project(True, {"qlib/CleanSingle.qm": CLEAN_SINGLE})
        res = subprocess.run([CMAKE, "--build", str(build), "--target", "CleanSingle-qmod"],
                             env=self.env, text=True, capture_output=True, timeout=180)
        self.assertEqual(0, res.returncode, res.stdout + res.stderr)

    def test_external_build_without_qlib_flags_succeeds(self):
        build = self._configure_project(False, {"qlib/UnassignedSingle.qm": UNASSIGNED_SINGLE})
        res = subprocess.run([CMAKE, "--build", str(build), "--target", "UnassignedSingle-qmod"],
                             env=self.env, text=True, capture_output=True, timeout=180)
        self.assertEqual(0, res.returncode, res.stdout + res.stderr)


if __name__ == "__main__":
    unittest.main()
