#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Compile a typed qpp body the two ways external modules use it (qore#9619)."""

import os
from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("QORE_TEST_BUILD_DIR", ROOT / "build")).resolve()
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")

PROJECT = """\
cmake_minimum_required(VERSION 3.16)
project(probe)
find_package(Qore CONFIG REQUIRED NO_DEFAULT_PATH PATHS "${QORE_BUILD}/cmake")
set(CMAKE_CXX_STANDARD 17)
include_directories(${QORE_INCLUDE_DIRS})
qore_wrap_qpp_value(generated probe.qpp)
if(SCU)
    add_library(probe MODULE single.cpp)
    add_custom_target(generate_probe DEPENDS ${generated})
    add_dependencies(probe generate_probe)
    target_include_directories(probe PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    qore_binary_module(probe 1.0)
else()
    add_library(probe MODULE ${generated})
    qore_external_binary_module(probe 1.0)
endif()
if(COMPLETE)
    target_compile_definitions(probe PRIVATE COMPLETE)
endif()
"""

PROBE = """\
#include <qore/Qore.h>
/** @defgroup probe Probe
*/
///@{
//! Return a value
/** Tests falling through a non-void function. */
int probe(bool ok) {
    if (ok) {
        return 42;
    }
#ifdef COMPLETE
    return 0;
#endif
}
///@}
"""


class ModuleReturnTest(unittest.TestCase):
    def test_missing_return(self):
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp)
            (src / "CMakeLists.txt").write_text(PROJECT)
            (src / "probe.qpp").write_text(PROBE)
            (src / "single.cpp").write_text('#include "probe.cpp"\n')
            (src / "cmake").mkdir()
            (src / "cmake/cmake_uninstall.cmake.in").touch()
            for variant in ("complete", "incomplete", "scu"):
                with self.subTest(variant=variant):
                    build = src / variant
                    subprocess.run([CMAKE, "-S", src, "-B", build, f"-DQORE_BUILD={BUILD}",
                                    f"-DSCU={int(variant == 'scu')}", f"-DCOMPLETE={int(variant == 'complete')}"],
                                   check=True)
                    result = subprocess.run([CMAKE, "--build", build, "--target", "probe"],
                                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                    if variant == "complete":
                        self.assertEqual(result.returncode, 0, result.stdout)
                    else:
                        self.assertNotEqual(result.returncode, 0, result.stdout)
                        self.assertRegex(result.stdout, r"return-type|C471[56]")


if __name__ == "__main__":
    unittest.main()
