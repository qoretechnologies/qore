# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Static, behavioural, and compiler guards for qore#9149: libqore visibility and config macros must not depend on
header include order, and internal headers must not break external-style module builds (such as modules/i18n).
"""

import os
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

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

# Internal headers that include qore/intern/config.h unconditionally because they are themselves only ever included
# under `#ifdef _QORE_LIB_INTERN` (from qore/Qore.h).
INTERN_UNCONDITIONAL_CONFIG_ALLOWLIST = frozenset({"QoreLibIntern.h"})

# Internal headers that directly include qore/intern/config.h under #ifdef _QORE_LIB_INTERN.
CONFIG_GUARDED_INTERN_HEADERS = (
    "ModuleInfo.h",
    "QoreDir.h",
    "QoreIoUring.h",
    "QoreNamespaceList.h",
    "QorePollCompat.h",
    "QoreSignal.h",
    "QoreTimeZoneManager.h",
    "qore_number_private.h",
    "qore_qd_private.h",
    "xxhash.h",
)

# Internal socket/poll-operation headers that include QoreSocketObject.h and must compile as the first include
# in a libqore TU (avoiding the QoreSocketObject.h -> Qore.h -> QoreLibIntern.h -> QoreHttpClientObject.h cycle).
SOCKET_FIRST_INCLUDE_INTERN_HEADERS = (
    "QC_FtpControlPollOperation.h",
    "QC_FtpDataPollOperation.h",
    "QC_Http2PollOperationBase.h",
    "QC_HttpAcceptPollOperationBase.h",
    "QC_HttpIdlePollOperationBase.h",
    "QC_HttpKeepAlivePollOperationBase.h",
    "QC_HttpWebSocketPollOperationBase.h",
    "QC_Socket.h",
    "QC_WebSocketClientPollOperationBase.h",
    "QoreSocketObjectPrivate.h",
)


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


def run_stubbed_separate_units_script(script_text, export_check_rc):
    """Runs a stubbed copy of build-separate-units.sh with a fake check-libqore-exports.py returning
    export_check_rc.  Returns (returncode, ran_export_check, stdout, stderr)."""
    with tempfile.TemporaryDirectory() as td:
        src_dir = os.path.join(td, "src")
        docker_dir = os.path.join(src_dir, "test", "docker_test")
        tools_dir = os.path.join(src_dir, "tools")
        bin_dir = os.path.join(td, "bin")
        build_dir = os.path.join(td, "build")
        sentinel = os.path.join(td, "export_check_ran")
        os.makedirs(docker_dir)
        os.makedirs(tools_dir)
        os.makedirs(bin_dir)
        os.makedirs(build_dir)

        script_path = os.path.join(docker_dir, "build-separate-units.sh")
        with open(script_path, "w", encoding="utf-8") as f:
            f.write(script_text)
        os.chmod(script_path, 0o755)

        def write_exec(path, content):
            with open(path, "w", encoding="utf-8") as f:
                f.write(content)
            os.chmod(path, os.stat(path).st_mode | stat.S_IXUSR)

        write_exec(os.path.join(docker_dir, "github-auth.sh"), "#!/bin/sh\n:\n")
        write_exec(os.path.join(docker_dir, "print-ci-provenance.sh"), "#!/bin/sh\nexit 0\n")
        write_exec(os.path.join(docker_dir, "ci-build-deps.sh"), "qore_ci_install_build_deps() { :; }\n")
        write_exec(os.path.join(docker_dir, "ci-build-log.sh"), "qore_ci_build_logged() { shift; \"$@\"; }\n")
        write_exec(os.path.join(bin_dir, "cmake"), "#!/bin/sh\nexit 0\n")
        write_exec(
            os.path.join(tools_dir, "check-libqore-exports.py"),
            f"import sys\nwith open({sentinel!r}, 'w', encoding='utf-8') as f:\n"
            f"    f.write(' '.join(sys.argv[1:]))\n"
            f"sys.exit({int(export_check_rc)})\n",
        )

        env = os.environ.copy()
        env["PATH"] = bin_dir + os.pathsep + env.get("PATH", "")
        env["QORE_SRC_DIR"] = src_dir
        env["QORE_SEPARATE_UNITS_BUILD_DIR"] = build_dir
        res = subprocess.run(["sh", script_path], env=env, capture_output=True, text=True)
        return res.returncode, os.path.isfile(sentinel), res.stdout, res.stderr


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
    """Loads both #cmakedefine/#cmakedefine01 and #define NAME @VAR@ macro names from unix-config.h.cmake."""
    macros = set()
    with open(unix_config_cmake_path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^\s*#(?:cmakedefine\d*|define)\s+(\w+)", line)
            if m:
                macros.add(m.group(1))
    return macros


def check_intern_headers_include_config_before_macros(
    include_dir=INCLUDE_DIR, unix_config_cmake_path=UNIX_CONFIG_CMAKE, allowlist=INTERN_CONFIG_ALLOWLIST
):
    """Returns violations for any include/qore/intern/*.h header that tests a unix-config.h.cmake macro
    before transitively including qore/intern/config.h, or includes qore/intern/config.h without #ifdef _QORE_LIB_INTERN."""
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
        guard_depth = 0
        in_lib_intern = False
        has_config = False
        with open(path, encoding="utf-8", errors="ignore") as f:
            for lineno, raw in enumerate(f, 1):
                s = raw.strip()
                if re.match(r"^#\s*if\b|^#\s*ifdef\b|^#\s*ifndef\b", s):
                    guard_depth += 1
                    if re.match(r"^#\s*ifdef\s+_QORE_LIB_INTERN\b", s) or re.match(
                        r"^#\s*if\b.*\bdefined\s*\(\s*_QORE_LIB_INTERN\s*\)", s
                    ):
                        in_lib_intern = guard_depth
                elif re.match(r"^#\s*endif\b", s):
                    if in_lib_intern == guard_depth:
                        in_lib_intern = False
                    guard_depth = max(0, guard_depth - 1)
                elif re.match(r"^#\s*else\b|^#\s*elif\b", s):
                    if in_lib_intern == guard_depth:
                        in_lib_intern = False

                m = re.match(r'^#\s*include\s+[<"](qore/[^>"]+)[>"]', s)
                if m:
                    if m.group(1) == "qore/intern/config.h":
                        if not in_lib_intern and fn not in INTERN_UNCONDITIONAL_CONFIG_ALLOWLIST:
                            violations.append(
                                f"include/qore/intern/{fn}:{lineno}: qore/intern/config.h include is not guarded "
                                f"by _QORE_LIB_INTERN"
                            )
                        has_config = True
                    elif pulls_config(m.group(1)):
                        has_config = True
                    continue

                if not has_config and re.match(r"^#\s*if(?:n?def)?\b", s):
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


def _implicit_include_dirs(cxx):
    # GCC and Clang report their ordered system search path on stderr.
    probe = subprocess.run([cxx, "-E", "-v", "-x", "c++", "-"], input="", capture_output=True,
                           text=True, errors="replace", env=dict(os.environ, LC_ALL="C"))
    search = probe.stderr.partition("#include <...> search starts here:")[2].partition("End of search list.")[0]
    return {os.path.realpath(line.strip()) for line in search.splitlines() if line.strip()}


def _compiler_cppflags(cfg_inc, cxx):
    """Use explicit preprocessor flags first, then OpenSSL from the build that supplied unix-config.h."""
    flags = shlex.split(os.environ.get("CPPFLAGS", ""))
    if not cfg_inc:
        return flags
    cache = os.path.join(os.path.dirname(cfg_inc), "CMakeCache.txt")
    try:
        with open(cache, encoding="utf-8", errors="replace") as f:
            for line in f:
                if line.startswith("OPENSSL_INCLUDE_DIR:"):
                    path = line.partition("=")[2].strip()
                    if path and path != "NOTFOUND" and not path.endswith("-NOTFOUND"):
                        # A regular -I would outrank even an earlier explicit -isystem.
                        # Moving an implicit directory forward breaks include_next in libstdc++.
                        if os.path.realpath(path) not in _implicit_include_dirs(cxx):
                            flags.extend(["-isystem", path])
                    break
    except FileNotFoundError:
        pass
    return flags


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

    def test_separate_units_script_fails_when_export_check_fails(self):
        """Behavioural test: running a stubbed build-separate-units.sh must actually invoke
        tools/check-libqore-exports.py and propagate its non-zero exit status."""
        with open(SEPARATE_UNITS_SH, encoding="utf-8") as f:
            text = f.read()
        # Positive control: passing export check exits 0 and runs the script
        rc_ok, ran_ok, out_ok, err_ok = run_stubbed_separate_units_script(text, 0)
        self.assertTrue(ran_ok, f"check-libqore-exports.py was not invoked (out={out_ok!r}, err={err_ok!r})")
        self.assertEqual(0, rc_ok, f"expected rc=0 when export check passes (err={err_ok!r})")
        # Negative case: failing export check must fail the CI script
        rc_fail, ran_fail, out_fail, err_fail = run_stubbed_separate_units_script(text, 1)
        self.assertTrue(ran_fail, f"check-libqore-exports.py was not invoked (out={out_fail!r}, err={err_fail!r})")
        self.assertNotEqual(0, rc_fail, "build-separate-units.sh must fail when check-libqore-exports.py fails")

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
                f.write(
                    '#ifndef _QORE_GOOD_H\n#define _QORE_GOOD_H\n'
                    '#ifdef _QORE_LIB_INTERN\n#include "qore/intern/config.h"\n#endif\n'
                    '#ifdef HAVE_POLL\n#endif\n#endif\n'
                )
            self.assertEqual(
                [],
                check_intern_headers_include_config_before_macros(
                    include_dir=td, unix_config_cmake_path=UNIX_CONFIG_CMAKE, allowlist=frozenset()
                ),
            )
            with open(os.path.join(intern_dir, "bad_missing.h"), "w", encoding="utf-8") as f:
                f.write("#ifndef _QORE_BAD_H\n#define _QORE_BAD_H\n#ifdef HAVE_IO_URING\n#endif\n#endif\n")
            with open(os.path.join(intern_dir, "bad_define_macro.h"), "w", encoding="utf-8") as f:
                f.write("#pragma once\n#if TARGET_BITS == 64\n#endif\n")
            with open(os.path.join(intern_dir, "bad_unguarded.h"), "w", encoding="utf-8") as f:
                f.write('#ifndef _QORE_BAD3_H\n#define _QORE_BAD3_H\n#include "qore/intern/config.h"\n#ifdef HAVE_POLL\n#endif\n#endif\n')
            with open(os.path.join(intern_dir, "bad_order.h"), "w", encoding="utf-8") as f:
                f.write(
                    '#ifndef _QORE_BAD2_H\n#define _QORE_BAD2_H\n#ifdef HAVE_POLL\n#endif\n'
                    '#ifdef _QORE_LIB_INTERN\n#include "qore/intern/config.h"\n#endif\n#endif\n'
                )
            v = check_intern_headers_include_config_before_macros(
                include_dir=td, unix_config_cmake_path=UNIX_CONFIG_CMAKE, allowlist=frozenset()
            )
            self.assertEqual(4, len(v), v)
            self.assertTrue(any("bad_missing.h" in x and "HAVE_IO_URING" in x for x in v), v)
            self.assertTrue(any("bad_define_macro.h" in x and "TARGET_BITS" in x for x in v), v)
            self.assertTrue(any("bad_unguarded.h" in x and "not guarded" in x for x in v), v)
            self.assertTrue(any("bad_order.h" in x and "HAVE_POLL" in x for x in v), v)

    @patch(__name__ + "._implicit_include_dirs", return_value=set())
    def test_compiler_cppflags_from_selected_build(self, implicit_dirs):
        with tempfile.TemporaryDirectory() as td, patch.dict(os.environ, {"CPPFLAGS": '-I"my headers" -DFOO=1'}):
            inc = os.path.join(td, "include")
            flags = ["-Imy headers", "-DFOO=1"]
            self.assertEqual(flags, _compiler_cppflags(None, "c++"))
            self.assertEqual(flags, _compiler_cppflags(inc, "c++"))
            openssl = os.path.join(td, "OpenSSL headers")
            for entry, expected in (
                ("", flags),
                ("OPENSSL_INCLUDE_DIR:PATH=", flags),
                ("OPENSSL_INCLUDE_DIR:PATH=OPENSSL_INCLUDE_DIR-NOTFOUND", flags),
                ("OPENSSL_INCLUDE_DIR:PATH=" + openssl, flags + ["-isystem", openssl]),
            ):
                with self.subTest(entry=entry):
                    with open(os.path.join(td, "CMakeCache.txt"), "w", encoding="utf-8") as f:
                        f.write("OPENSSL_INCLUDE_DIR-ADVANCED:INTERNAL=1\n" + entry + "\n")
                    self.assertEqual(expected, _compiler_cppflags(inc, "c++"))

            implicit_dirs.return_value = {os.path.realpath(openssl)}
            self.assertEqual(flags, _compiler_cppflags(inc, "c++"))

    def test_cached_system_include_preserves_cstdlib(self):
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("requires a C++ compiler")
        with tempfile.TemporaryDirectory() as td, patch.dict(os.environ, {"CPPFLAGS": ""}):
            directories = _implicit_include_dirs(cxx)
            self.assertTrue(directories, "expected compiler include search paths")
            for directory in directories:
                if os.path.isfile(os.path.join(directory, "stdlib.h")):
                    with self.subTest(directory=directory):
                        with open(os.path.join(td, "CMakeCache.txt"), "w", encoding="utf-8") as f:
                            f.write(f"OPENSSL_INCLUDE_DIR:PATH={directory}\n")
                        flags = _compiler_cppflags(os.path.join(td, "include"), cxx)
                        res = subprocess.run([cxx, "-E", "-x", "c++", *flags, "-"],
                                             input="#include <cstdlib>\n", capture_output=True, text=True)
                        self.assertEqual(0, res.returncode, res.stderr)
                        self.assertEqual([], flags)

    def test_explicit_include_precedes_cached_openssl(self):
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("requires a C++ compiler")
        with tempfile.TemporaryDirectory() as td:
            for name in ("explicit", "cached"):
                directory = os.path.join(td, name + " headers")
                os.mkdir(directory)
                with open(os.path.join(directory, "selected.h"), "w", encoding="utf-8") as f:
                    f.write(name + "\n")
            with open(os.path.join(td, "CMakeCache.txt"), "w", encoding="utf-8") as f:
                f.write(f"OPENSSL_INCLUDE_DIR:PATH={td}/cached headers\n")
            for option in ("-I", "-isystem"):
                cppflags = f'{option} "{td}/explicit headers"'
                with self.subTest(option=option), patch.dict(os.environ, {"CPPFLAGS": cppflags}):
                    flags = _compiler_cppflags(os.path.join(td, "include"), cxx)
                    res = subprocess.run([cxx, "-E", "-P", "-x", "c++", *flags, "-"],
                                         input="#include <selected.h>\n", capture_output=True, text=True)
                    self.assertEqual(0, res.returncode, res.stderr)
                    self.assertEqual("explicit", res.stdout.strip())

    def test_external_module_preprocess_of_config_intern_headers(self):
        """External-style modules (such as modules/i18n) build without _QORE_LIB_INTERN or HAVE_UNIX_CONFIG_H;
        the config-guarded internal headers must not pull config.h and trigger `#error` in that mode."""
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        if not cxx:
            self.skipTest("requires a C++ compiler")
        extra_cppflags = _compiler_cppflags(_find_unix_config_include_dir(), cxx)
        for hdr in CONFIG_GUARDED_INTERN_HEADERS:
            with self.subTest(header=hdr):
                res = subprocess.run(
                    [
                        cxx,
                        "-std=c++20",
                        "-E",
                        "-DHAVE_GCC_VISIBILITY=1",
                        "-DBUILDING_DLL=1",
                        "-I" + INCLUDE_DIR,
                        *extra_cppflags,
                        "-x",
                        "c++",
                        "-",
                    ],
                    input=f'#include "qore/intern/{hdr}"\n',
                    capture_output=True,
                    text=True,
                )
                self.assertEqual(0, res.returncode, f"{hdr} failed external-module preprocess: {res.stderr}")

    def test_jit_unit_type_refs_declares_constant_initialization(self):
        # The split Clang Release link also needs this hidden TLS declaration to suppress its initializer wrapper.
        # Checking the declaration here keeps the runner independent of LLVM development headers.
        with open(os.path.join(INCLUDE_DIR, "qore", "intern", "QoreIRToLLVM.h"), encoding="utf-8") as f:
            self.assertRegex(f.read(), r"(?m)^DLLLOCAL\s+extern\s+thread_local\s+constinit\s+"
                             r"std::unique_ptr<QoreTypeRefSet>\s*\*\s*qore_jit_unit_type_refs\s*;")

    @unittest.skipUnless(sys.platform == "linux", "requires the Linux ELF linker")
    def test_clang_release_links_hidden_type_ref_shard_tls(self):
        """Clang must link users of the hidden shard offset across translation units (qore#9197)."""
        clang = next((path for name in ("clang++", "clang++-22", "clang++-21") if (path := shutil.which(name))), None)
        if not clang or not shutil.which("ld.bfd"):
            self.skipTest("requires clang++ and GNU ld.bfd")
        with tempfile.TemporaryDirectory() as td:
            header = '#include "qore/intern/QoreTypeOwner.h"\n'
            consumer = os.path.join(td, "consumer.cpp")
            provider = os.path.join(td, "provider.cpp")
            with open(consumer, "w", encoding="utf-8") as f:
                f.write(header + 'extern "C" DLLEXPORT ptrdiff_t read_offset() {\n'
                        '    return qore_type_ref_shard_offset;\n}\n')
            with open(provider, "w", encoding="utf-8") as f:
                f.write(header + "thread_local constinit ptrdiff_t qore_type_ref_shard_offset = -1;\n")
            res = subprocess.run(
                [clang, "-std=c++20", "-O3", "-fPIC", "-shared", "-fuse-ld=bfd", "-Wl,-z,defs",
                 "-DHAVE_GCC_VISIBILITY", "-I" + INCLUDE_DIR, consumer, provider, "-o", os.path.join(td, "probe.so")],
                capture_output=True, text=True,
            )
            self.assertEqual(0, res.returncode, res.stderr)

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
                "-I" + INCLUDE_DIR,
                *_compiler_cppflags(cfg_inc, cxx),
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

    def test_compiler_socket_intern_headers_compile_first(self):
        """Internal socket/poll-operation headers must compile as the first include in a libqore TU (qore#9149)."""
        cxx = shutil.which("c++") or shutil.which("g++") or shutil.which("clang++")
        cfg_inc = _find_unix_config_include_dir()
        if not cxx or not cfg_inc:
            self.skipTest("requires a C++ compiler and a configured build dir with unix-config.h")

        unix_cfg = os.path.join(cfg_inc, "qore", "intern", "unix-config.h")
        with open(unix_cfg, encoding="utf-8", errors="ignore") as f:
            cfg_text = f.read()
        build_mode_flag = "-DDEBUG" if re.search(r"^\s*#\s*define\s+DEBUG\b", cfg_text, re.M) else "-DNDEBUG"
        extra_cppflags = _compiler_cppflags(cfg_inc, cxx)

        with tempfile.TemporaryDirectory() as td:
            for hdr in SOCKET_FIRST_INCLUDE_INTERN_HEADERS:
                with self.subTest(header=hdr):
                    cpp = os.path.join(td, hdr + ".cpp")
                    with open(cpp, "w", encoding="utf-8") as f:
                        f.write(f'#include "qore/intern/{hdr}"\n')
                    cmd = [
                        cxx,
                        "-std=c++20",
                        "-fsyntax-only",
                        build_mode_flag,
                        "-D_QORE_LIB_INTERN",
                        "-DHAVE_UNIX_CONFIG_H",
                        "-DQORE_BUILDING_LIBQORE",
                        "-I" + cfg_inc,
                        "-I" + INCLUDE_DIR,
                        *extra_cppflags,
                        cpp,
                    ]
                    res = subprocess.run(cmd, capture_output=True, text=True)
                    self.assertEqual(0, res.returncode, f"{hdr} failed first-include compile: {res.stderr}")


if __name__ == "__main__":
    unittest.main()
