# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Static and compiler guards for qore#9149: libqore visibility macros must not depend on header include order.

When libqore is built from separate compilation units (-DSINGLE_COMPILATION_UNIT=OFF), a source file that includes
another Qore header before qore/Qore.h reaches qore/common.h first.  qore/common.h must include qore/intern/config.h
under #ifdef _QORE_LIB_INTERN before evaluating HAVE_GCC_VISIBILITY so DLLLOCAL and DLLEXPORT_BOUND are never silently
defined empty.
"""

import os
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
COMMON_H = os.path.join(ROOT, "include", "qore", "common.h")
SEPARATE_UNITS_SH = os.path.join(ROOT, "examples", "test", "docker_test", "build-separate-units.sh")


def check_common_h_visibility_config(text):
    """Returns a list of violations if common.h does not include qore/intern/config.h under _QORE_LIB_INTERN
    before HAVE_GCC_VISIBILITY."""
    violations = []
    guard_depth = 0
    in_lib_intern = False
    config_line = None
    config_guarded = False
    vis_line = None

    for lineno, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if re.match(r"^#\s*if\b|^#\s*ifdef\b|^#\s*ifndef\b", line):
            guard_depth += 1
            if re.match(r"^#\s*ifdef\s+_QORE_LIB_INTERN\b", line) or re.match(
                r"^#\s*if\b.*\bdefined\s*\(\s*_QORE_LIB_INTERN\s*\)", line
            ):
                in_lib_intern = guard_depth
        elif re.match(r"^#\s*endif\b", line):
            if in_lib_intern == guard_depth:
                in_lib_intern = False
            guard_depth = max(0, guard_depth - 1)
        elif re.match(r"^#\s*else\b|^#\s*elif\b", line):
            if in_lib_intern == guard_depth:
                in_lib_intern = False

        if config_line is None and re.match(r'^#\s*include\s+[<"]qore/intern/config\.h[>"]', line):
            config_line = lineno
            config_guarded = bool(in_lib_intern)

        if vis_line is None and re.match(r"^#\s*if(?:def)?\b.*\bHAVE_GCC_VISIBILITY\b", line):
            vis_line = lineno

    if vis_line is None:
        violations.append("include/qore/common.h does not reference HAVE_GCC_VISIBILITY")
    if config_line is None:
        violations.append(
            "include/qore/common.h does not include qore/intern/config.h under #ifdef _QORE_LIB_INTERN"
        )
    else:
        if not config_guarded:
            violations.append(
                f"include/qore/common.h:{config_line}: qore/intern/config.h include is not guarded by _QORE_LIB_INTERN"
            )
        if vis_line is not None and config_line > vis_line:
            violations.append(
                f"include/qore/common.h:{config_line}: qore/intern/config.h included after HAVE_GCC_VISIBILITY "
                f"(line {vis_line})"
            )
    return violations


def check_separate_units_export_check(text):
    """Returns a list of violations if build-separate-units.sh does not run tools/check-libqore-exports.py."""
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("#"):
            continue
        if "tools/check-libqore-exports.py" in line:
            return []
    return ["test/docker_test/build-separate-units.sh does not run tools/check-libqore-exports.py"]


def _find_unix_config_include_dir():
    """Finds a configured build directory containing include/qore/intern/unix-config.h, or None."""
    candidates = []
    env_dir = os.environ.get("QORE_TEST_BUILD_DIR")
    if env_dir:
        candidates.append(env_dir)
    for name in ("build", "build-debug", "build-nonscu", "build-separate-units"):
        candidates.append(os.path.join(ROOT, name))
    for d in candidates:
        inc = os.path.join(d, "include")
        if os.path.isfile(os.path.join(inc, "qore", "intern", "unix-config.h")):
            return inc
    return None


class LibqoreVisibilityGuardTest(unittest.TestCase):
    def test_common_h_includes_config_before_visibility(self):
        with open(COMMON_H, encoding="utf-8") as f:
            text = f.read()
        self.assertEqual([], check_common_h_visibility_config(text))

    def test_common_h_negative_missing_config(self):
        sample = "#ifndef _QORE_COMMON_H\n#define _QORE_COMMON_H\n#ifdef HAVE_GCC_VISIBILITY\n#define DLLLOCAL\n#endif\n#endif\n"
        v = check_common_h_visibility_config(sample)
        self.assertTrue(any("does not include" in x for x in v), v)

    def test_common_h_negative_unguarded_config(self):
        sample = (
            '#ifndef _QORE_COMMON_H\n#define _QORE_COMMON_H\n'
            '#include "qore/intern/config.h"\n'
            '#ifdef HAVE_GCC_VISIBILITY\n#define DLLLOCAL\n#endif\n#endif\n'
        )
        v = check_common_h_visibility_config(sample)
        self.assertTrue(any("not guarded" in x for x in v), v)

    def test_common_h_negative_config_after_visibility(self):
        sample = (
            '#ifndef _QORE_COMMON_H\n#define _QORE_COMMON_H\n'
            '#ifdef HAVE_GCC_VISIBILITY\n#define DLLLOCAL\n#endif\n'
            '#ifdef _QORE_LIB_INTERN\n#include "qore/intern/config.h"\n#endif\n#endif\n'
        )
        v = check_common_h_visibility_config(sample)
        self.assertTrue(any("included after HAVE_GCC_VISIBILITY" in x for x in v), v)

    def test_separate_units_script_checks_exports(self):
        with open(SEPARATE_UNITS_SH, encoding="utf-8") as f:
            text = f.read()
        self.assertEqual([], check_separate_units_export_check(text))

    def test_separate_units_script_negative(self):
        v = check_separate_units_export_check("#!/bin/sh\ncmake --build build\n")
        self.assertEqual(1, len(v))

    def test_compiler_dlllocal_hidden_when_header_precedes_qore_h(self):
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        nm = shutil.which("nm")
        cfg_inc = _find_unix_config_include_dir()
        if not cxx or not nm or not cfg_inc:
            self.skipTest("requires a C++ compiler, nm, and a configured build dir with unix-config.h")

        src = (
            '#include "qore/intern/WebSocketCloseRecord.h"\n'
            'extern "C" DLLLOCAL void qore_test_visibility_hidden_sym() {}\n'
            'extern "C" DLLEXPORT void qore_test_visibility_exported_sym() {}\n'
        )
        with tempfile.TemporaryDirectory() as td:
            cpp = os.path.join(td, "vis.cpp")
            so = os.path.join(td, "libvis.so")
            with open(cpp, "w", encoding="utf-8") as f:
                f.write(src)
            cmd = [
                cxx,
                "-std=c++20",
                "-shared",
                "-fPIC",
                "-D_QORE_LIB_INTERN",
                "-DHAVE_UNIX_CONFIG_H",
                "-DQORE_BUILDING_LIBQORE",
                "-I" + cfg_inc,
                "-I" + os.path.join(ROOT, "include"),
                cpp,
                "-o",
                so,
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(0, res.returncode, f"compile failed: {res.stderr}")
            nm_cmd = [nm, "-gU", so] if os.uname().sysname == "Darwin" else [nm, "-D", "--defined-only", so]
            nm_res = subprocess.run(nm_cmd, capture_output=True, text=True, check=True)
            self.assertNotIn("qore_test_visibility_hidden_sym", nm_res.stdout)
            self.assertIn("qore_test_visibility_exported_sym", nm_res.stdout)


if __name__ == "__main__":
    unittest.main()
