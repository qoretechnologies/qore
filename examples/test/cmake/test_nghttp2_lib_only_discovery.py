#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Verify that Qore's lib-only nghttp2 build does not look for ngtcp2 and nghttp3 (CMAKE_EXECUTABLE, or cmake).

When Qore builds nghttp2 from source, it builds only the library (ENABLE_LIB_ONLY), which needs neither ngtcp2 nor
nghttp3: nghttp2 looks for them only for its HTTP/3 applications.  nghttp2's FindLibngtcp2 and FindLibnghttp3 cache the
include directory they find and then read its version.h; when the ngtcp2 or nghttp3 found by an earlier configuration
is removed, a later configuration of the same build directory reads the cached path and fails ("file STRINGS file
.../ngtcp2/version.h cannot be read").  CMakeLists.txt therefore disables both packages for the nghttp2 subproject,
as it does for its other optional packages.
"""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")


def disabled_packages():
    """Returns the packages that CMakeLists.txt disables for its lib-only nghttp2 build."""
    text = (ROOT / "CMakeLists.txt").read_text()
    matches = re.findall(r"^\s*set\(_QORE_NGHTTP2_DISABLED_FIND_PACKAGES\s+([^)]*)\)", text, re.MULTILINE)
    if len(matches) != 1:
        raise AssertionError("expected one _QORE_NGHTTP2_DISABLED_FIND_PACKAGES list in CMakeLists.txt; found %d"
                             % len(matches))
    return matches[0].split()


# Find modules shaped like nghttp2's: find_path() caches the include directory, and version.h is then read from it
FIND_MODULE = textwrap.dedent("""\
    find_path(LIB{upper}_INCLUDE_DIR NAMES {lower}/{lower}.h)
    if(LIB{upper}_INCLUDE_DIR)
      file(STRINGS "${{LIB{upper}_INCLUDE_DIR}}/{lower}/version.h" LIB{upper}_VERSION REGEX "VERSION")
    endif()
    set(Lib{lower}_FOUND FALSE)
    """)

PROJECT = textwrap.dedent("""\
    cmake_minimum_required(VERSION 3.21)
    project(nghttp2_lib_only_discovery NONE)
    list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
    foreach(_pkg IN LISTS DISABLED)
        set(CMAKE_DISABLE_FIND_PACKAGE_${_pkg} ON)
    endforeach()
    # as nghttp2's CMakeLists.txt does, also in a lib-only build
    find_package(Libngtcp2 1.23.0)
    find_package(Libnghttp3 1.17.0)
    """)


class Nghttp2LibOnlyDiscoveryTest(unittest.TestCase):
    def configure(self, disabled):
        """Configures a project whose cache holds the include directories of a removed ngtcp2 and nghttp3."""
        with tempfile.TemporaryDirectory(prefix="nghttp2-discovery-") as tmp:
            source = Path(tmp) / "src"
            (source / "cmake").mkdir(parents=True)
            (source / "CMakeLists.txt").write_text(PROJECT)
            for lower in ("ngtcp2", "nghttp3"):
                (source / "cmake" / ("FindLib%s.cmake" % lower)).write_text(
                    FIND_MODULE.format(upper=lower.upper(), lower=lower))
            removed = Path(tmp) / "removed-prefix" / "include"
            self.assertFalse(removed.exists())
            result = subprocess.run(
                [CMAKE, "-S", str(source), "-B", str(Path(tmp) / "build"),
                 "-DDISABLED=" + ";".join(disabled),
                 "-DLIBNGTCP2_INCLUDE_DIR:PATH=" + str(removed),
                 "-DLIBNGHTTP3_INCLUDE_DIR:PATH=" + str(removed)],
                capture_output=True, text=True)
            return result

    def test_qore_disables_ngtcp2_and_nghttp3(self):
        packages = disabled_packages()
        for package in ("Libngtcp2", "Libnghttp3"):
            self.assertIn(package, packages)
        # the optional packages that were already disabled stay disabled
        for package in ("Jansson", "Libevent", "Jemalloc"):
            self.assertIn(package, packages)

    def test_stale_cached_paths_do_not_fail_the_configuration(self):
        result = self.configure(disabled_packages())
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertNotIn("cannot be read", result.stderr)

    def test_stale_cached_paths_fail_without_disabling(self):
        # negative: the project reproduces the failure that the disabled packages prevent
        for package in ("Libngtcp2", "Libnghttp3"):
            with self.subTest(enabled=package):
                result = self.configure([p for p in disabled_packages() if p != package])
                self.assertNotEqual(0, result.returncode)
                self.assertIn("version.h", result.stderr)
                self.assertIn("cannot be read", result.stderr)


if __name__ == "__main__":
    unittest.main()
