# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Static and compiler guards for qore#9149: libqore visibility and config macros must not depend on include order.

When libqore is built from separate compilation units (-DSINGLE_COMPILATION_UNIT=OFF), a source file that includes
another Qore header before qore/Qore.h reaches qore/common.h first.  qore/common.h must include qore/intern/config.h
under #ifdef _QORE_LIB_INTERN before evaluating HAVE_GCC_VISIBILITY so DLLLOCAL and DLLEXPORT_BOUND are never silently
defined empty.  Internal headers that test unix-config.h macros must likewise include qore/intern/config.h (directly
or transitively) before testing those macros.
"""

import os
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
INCLUDE_DIR = os.path.join(ROOT, "include")
COMMON_H = os.path.join(INCLUDE_DIR, "qore", "common.h")
UNIX_CONFIG_CMAKE = os.path.join(ROOT, "cmake", "unix-config.h.cmake")
SEPARATE_UNITS_SH = os.path.join(ROOT, "examples", "test", "docker_test", "build-separate-units.sh")
TEST_MACOS_SH = os.path.join(ROOT, "examples", "test", "docker_test", "test-macos.sh")

# Internal headers that intentionally do not include qore/intern/config.h:
# - qore_relocated_dirs.h is compiled standalone into install-prefix test fixtures without HAVE_UNIX_CONFIG_H
#   (examples/test/cmake/test_install_prefix.py) and guards macOS with `defined(DARWIN) || defined(__APPLE__)`.
INTERN_CONFIG_ALLOWLIST = frozenset({"qore_relocated_dirs.h"})


def _strip_shell_comment(line):
    """Strips an unquoted trailing shell comment (`# ...`) from a logical shell line."""
    in_single = False
    in_double = False
    escaped = False
    for idx, ch in enumerate(line):
        if escaped:
            escaped = False
            continue
        if ch == "\\" and not in_single:
            escaped = True
            continue
        if ch == "'" and not in_double:
            in_single = not in_single
        elif ch == '"' and not in_single:
            in_double = not in_double
        elif ch == "#" and not in_single and not in_double:
            if idx == 0 or line[idx - 1].isspace():
                return line[:idx].strip()
    return line.strip()


def _iter_logical_shell_lines(text):
    """Yields (start_lineno, logical_line) with backslash-newline continuations joined and comments stripped."""
    buf = []
    start_lineno = None
    for lineno, raw in enumerate(text.splitlines(), 1):
        stripped = raw.rstrip("\r\n")
        if start_lineno is None:
            start_lineno = lineno
        if stripped.endswith("\\") and not stripped.endswith("\\\\"):
            buf.append(stripped[:-1])
            continue
        buf.append(stripped)
        logical = _strip_shell_comment(" ".join(part.strip() for part in buf))
        yield start_lineno, logical
        buf = []
        start_lineno = None
    if buf:
        logical = _strip_shell_comment(" ".join(part.strip() for part in buf))
        yield start_lineno, logical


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


_EXPORT_CHECK_CMD_RE = re.compile(
    r'^python3(?:\s+-[A-Za-z0-9]+)*\s+'
    r'"?(?:\$\{QORE_SRC_DIR\}|\$QORE_SRC_DIR)/tools/check-libqore-exports\.py"?\s+'
    r'"?(?:\$\{BUILD_DIR\}|\$BUILD_DIR)"?$'
)


def check_separate_units_export_check(text):
    """Returns a list of violations if build-separate-units.sh does not run tools/check-libqore-exports.py
    as a failing-fast foreground command under `set -e`."""
    errexit = False
    found_any = False
    violations = []

    for lineno, line in _iter_logical_shell_lines(text):
        if not line:
            continue
        if re.match(r"^set\s+-[A-Za-z]*e[A-Za-z]*(?:\s|$)", line) or re.match(
            r"^set\s+-o\s+errexit(?:\s|$)", line
        ):
            errexit = True
        elif re.match(r"^set\s+\+[A-Za-z]*e[A-Za-z]*(?:\s|$)", line) or re.match(
            r"^set\s+\+o\s+errexit(?:\s|$)", line
        ):
            errexit = False

        if "tools/check-libqore-exports.py" not in line:
            continue
        found_any = True
        if not errexit:
            violations.append(
                f"build-separate-units.sh:{lineno}: tools/check-libqore-exports.py runs without `set -e` active"
            )
        if not _EXPORT_CHECK_CMD_RE.match(line):
            violations.append(
                f"build-separate-units.sh:{lineno}: tools/check-libqore-exports.py must be an unconditional "
                f"foreground command ending with BUILD_DIR (got: {line!r})"
            )

    if not found_any:
        violations.append("test/docker_test/build-separate-units.sh does not run tools/check-libqore-exports.py")
    return violations


def check_macos_script_runs_visibility_test(text):
    """Returns a list of violations if test-macos.sh does not run test_libqore_visibility in its runner suite."""
    for lineno, line in _iter_logical_shell_lines(text):
        if not line:
            continue
        if "qore_ci_suite" in line and "unittest" in line and "test_libqore_exports" in line:
            if re.search(r"(\|\||&&|;|[|&])\s*(?:true|:|\S*)\s*$", line):
                return [
                    f"test-macos.sh:{lineno}: runner suite line suppresses or chains exit status: {line!r}"
                ]
            tokens = line.split()
            if "test_libqore_visibility" in tokens:
                return []
            return [
                f"test-macos.sh:{lineno}: runner checks unittest suite does not include test_libqore_visibility"
            ]
    return ["test/docker_test/test-macos.sh does not run the runner checks unittest suite with test_libqore_visibility"]


def _load_unix_config_macros(unix_config_cmake_path):
    macros = set()
    with open(unix_config_cmake_path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^\s*#cmakedefine\d*\s+(\w+)", line)
            if m:
                macros.add(m.group(1))
    return macros


def check_intern_headers_include_config_before_macros(
    include_dir=INCLUDE_DIR, unix_config_cmake_path=UNIX_CONFIG_CMAKE, allowlist=INTERN_CONFIG_ALLOWLIST
):
    """Returns violations for any include/qore/intern/*.h header that tests a unix-config.h.cmake macro
    before transitively including qore/intern/config.h."""
    cfg_macros = _load_unix_config_macros(unix_config_cmake_path)
    cache = {}

    def pulls_config(rel_path, visiting=None):
        if rel_path in ("qore/intern/config.h", "qore/common.h", "qore/Qore.h"):
            return True
        if rel_path in cache:
            return cache[rel_path]
        if visiting is None:
            visiting = set()
        if rel_path in visiting:
            return False
        visiting.add(rel_path)
        full = os.path.join(include_dir, rel_path)
        if not os.path.isfile(full):
            cache[rel_path] = False
            return False
        res = False
        with open(full, encoding="utf-8", errors="ignore") as f:
            for line in f:
                m = re.match(r'^\s*#\s*include\s+[<"](qore/[^>"]+)[>"]', line)
                if m and pulls_config(m.group(1), visiting):
                    res = True
                    break
        cache[rel_path] = res
        return res

    violations = []
    intern_dir = os.path.join(include_dir, "qore", "intern")
    for fn in sorted(os.listdir(intern_dir)):
        if not fn.endswith(".h") or fn in ("config.h", "unix-config.h", "win32-config.h") or fn in allowlist:
            continue
        path = os.path.join(intern_dir, fn)
        with open(path, encoding="utf-8", errors="ignore") as f:
            for lineno, raw in enumerate(f, 1):
                s = raw.strip()
                m = re.match(r'^#\s*include\s+[<"](qore/[^>"]+)[>"]', s)
                if m and pulls_config(m.group(1)):
                    break
                if re.match(r"^#\s*if(?:n?def)?\b", s):
                    if re.match(r"^#\s*ifndef\s+_?QORE_", s):
                        continue
                    tokens = set(re.findall(r"\b[A-Z][A-Z0-9_]{2,}\b", s))
                    matched = sorted(tokens & cfg_macros)
                    if matched:
                        violations.append(
                            f"include/qore/intern/{fn}:{lineno}: tests config macro(s) {', '.join(matched)} "
                            f"before including qore/intern/config.h"
                        )
                        break
    return violations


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

    def test_separate_units_script_negative_missing_and_commented(self):
        v = check_separate_units_export_check("#!/bin/sh\nset -e\ncmake --build build\n")
        self.assertEqual(1, len(v))
        v = check_separate_units_export_check(
            '#!/bin/sh\nset -e\n# python3 -I "${QORE_SRC_DIR}/tools/check-libqore-exports.py" "${BUILD_DIR}"\n'
        )
        self.assertEqual(1, len(v))

    def test_separate_units_script_negative_status_suppression(self):
        base = '#!/bin/sh\nset -e\n'
        cmd = 'python3 -I "${QORE_SRC_DIR}/tools/check-libqore-exports.py" "${BUILD_DIR}"'
        bad_lines = [
            f"{cmd} || true",
            f"{cmd} || :",
            f"{cmd}; true",
            f"{cmd} | cat",
            f"{cmd} &",
            f"! {cmd}",
            f"if {cmd}; then echo ok; fi",
            f"{cmd} \\\n    || true",
        ]
        for line in bad_lines:
            with self.subTest(line=line):
                v = check_separate_units_export_check(base + line + "\n")
                self.assertTrue(v, f"expected violation for: {line!r}")

    def test_separate_units_script_negative_without_errexit(self):
        cmd = 'python3 -I "${QORE_SRC_DIR}/tools/check-libqore-exports.py" "${BUILD_DIR}"\n'
        v_missing = check_separate_units_export_check("#!/bin/sh\n" + cmd)
        self.assertTrue(any("without `set -e`" in x for x in v_missing), v_missing)
        v_disabled = check_separate_units_export_check("#!/bin/sh\nset -e\nset +e\n" + cmd)
        self.assertTrue(any("without `set -e`" in x for x in v_disabled), v_disabled)

    def test_macos_script_runs_visibility_test(self):
        with open(TEST_MACOS_SH, encoding="utf-8") as f:
            text = f.read()
        self.assertEqual([], check_macos_script_runs_visibility_test(text))

    def test_macos_script_negative(self):
        missing = (
            'qore_ci_suite "runner checks" python3 -m unittest -v \\\n'
            '    test_loaded_libqore.LoadedLibqoreTest \\\n'
            '    test_libqore_exports\n'
        )
        self.assertTrue(check_macos_script_runs_visibility_test(missing))
        commented = (
            'qore_ci_suite "runner checks" python3 -m unittest -v \\\n'
            '    test_libqore_exports # test_libqore_visibility\n'
        )
        self.assertTrue(check_macos_script_runs_visibility_test(commented))
        suppressed = (
            'qore_ci_suite "runner checks" python3 -m unittest -v '
            'test_libqore_exports test_libqore_visibility || true\n'
        )
        self.assertTrue(check_macos_script_runs_visibility_test(suppressed))

    def test_intern_headers_include_config_before_macros(self):
        self.assertEqual([], check_intern_headers_include_config_before_macros())

    def test_intern_headers_config_check_negative_and_positive(self):
        with tempfile.TemporaryDirectory() as td:
            intern_dir = os.path.join(td, "qore", "intern")
            os.makedirs(intern_dir)
            with open(os.path.join(intern_dir, "good.h"), "w", encoding="utf-8") as f:
                f.write('#ifndef _QORE_GOOD_H\n#define _QORE_GOOD_H\n#include "qore/intern/config.h"\n#ifdef HAVE_POLL\n#endif\n#endif\n')
            self.assertEqual(
                [],
                check_intern_headers_include_config_before_macros(
                    include_dir=td, unix_config_cmake_path=UNIX_CONFIG_CMAKE, allowlist=frozenset()
                ),
            )
            with open(os.path.join(intern_dir, "bad_missing.h"), "w", encoding="utf-8") as f:
                f.write("#ifndef _QORE_BAD_H\n#define _QORE_BAD_H\n#ifdef HAVE_IO_URING\n#endif\n#endif\n")
            with open(os.path.join(intern_dir, "bad_order.h"), "w", encoding="utf-8") as f:
                f.write('#ifndef _QORE_BAD2_H\n#define _QORE_BAD2_H\n#ifdef HAVE_POLL\n#endif\n#include "qore/intern/config.h"\n#endif\n')
            v = check_intern_headers_include_config_before_macros(
                include_dir=td, unix_config_cmake_path=UNIX_CONFIG_CMAKE, allowlist=frozenset()
            )
            self.assertEqual(2, len(v), v)
            self.assertTrue(any("bad_missing.h" in x and "HAVE_IO_URING" in x for x in v), v)
            self.assertTrue(any("bad_order.h" in x and "HAVE_POLL" in x for x in v), v)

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

    def test_compiler_ftp_control_poll_operation_compiles_first(self):
        """QC_FtpControlPollOperation.h must compile as the first include in a libqore TU (qore#9149)."""
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        cfg_inc = _find_unix_config_include_dir()
        if not cxx or not cfg_inc:
            self.skipTest("requires a C++ compiler and a configured build dir with unix-config.h")

        unix_cfg = os.path.join(cfg_inc, "qore", "intern", "unix-config.h")
        with open(unix_cfg, encoding="utf-8", errors="ignore") as f:
            cfg_text = f.read()
        build_mode_flag = "-DDEBUG" if re.search(r"^\s*#\s*define\s+DEBUG\b", cfg_text, re.M) else "-DNDEBUG"
        extra_cppflags = shlex.split(os.environ.get("CPPFLAGS", ""))

        src = '#include "qore/intern/QC_FtpControlPollOperation.h"\n'
        with tempfile.TemporaryDirectory() as td:
            cpp = os.path.join(td, "ftp_ctrl_first.cpp")
            with open(cpp, "w", encoding="utf-8") as f:
                f.write(src)
            cmd = [
                cxx,
                "-std=c++20",
                "-fsyntax-only",
                build_mode_flag,
                "-D_QORE_LIB_INTERN",
                "-DHAVE_UNIX_CONFIG_H",
                "-DQORE_BUILDING_LIBQORE",
                "-I" + cfg_inc,
                "-I" + os.path.join(ROOT, "include"),
                *extra_cppflags,
                cpp,
            ]
            res = subprocess.run(cmd, capture_output=True, text=True)
            self.assertEqual(0, res.returncode, f"compile failed: {res.stderr}")


if __name__ == "__main__":
    unittest.main()
