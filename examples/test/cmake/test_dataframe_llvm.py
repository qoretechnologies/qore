#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""The dataframe codegen callbacks must link directly to the same LLVM as libqore (#10223)."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import unittest


ROOT = Path(__file__).resolve().parents[3]
BUILD = Path(os.environ.get("QORE_TEST_BUILD_DIR", ROOT / "build"))
MAC = sys.platform == "darwin"


def dependencies(binary):
    if MAC:
        lines = subprocess.check_output(["otool", "-L", binary], text=True).splitlines()[1:]
        names = [line.strip().split(" (compatibility version")[0] for line in lines]
    else:
        dynamic = subprocess.check_output(["readelf", "-d", binary], text=True, env=dict(os.environ, LC_ALL="C"))
        names = re.findall(r"\(NEEDED\).*?\[([^]]+)\]", dynamic)
    return {name for name in names if Path(name).name.startswith("libLLVM")}


class DataframeLLVM(unittest.TestCase):
    def require_build(self, reason):
        # CI names a complete build. Only an unconfigured local discovery may skip this test.
        if "QORE_TEST_BUILD_DIR" in os.environ:
            self.fail(reason)
        self.skipTest(reason)

    @unittest.skipUnless(MAC or sys.platform.startswith("linux"), "requires Mach-O or ELF")
    def test_direct_llvm_dependency(self):
        module = next((BUILD / "modules/dataframe").glob("dataframe-api-*.qmod"), None)
        core = BUILD / ("libqore.dylib" if MAC else "libqore.so")
        if not module or not core.exists():
            self.require_build(f"requires dataframe and libqore in {BUILD}")
        for tool in ("nm", "otool" if MAC else "readelf"):
            if not shutil.which(tool):
                self.require_build(f"requires {tool}")

        # ELF imports remain undefined even after a correct link. Check DT_NEEDED directly:
        # ldd would include transitive dependencies and mask the missing link.
        args = ["nm", "-u", "-m"] if MAC else ["nm", "-D", "-u"]
        imports = subprocess.check_output([*args, module], text=True)
        llvm = [line for line in imports.splitlines() if "4llvm" in line]
        self.assertTrue(llvm, "expected LLVM imports from df_plugin.cpp")
        expected = dependencies(core)
        self.assertEqual(len(expected), 1, expected)
        self.assertEqual(dependencies(module), expected, f"check direct linkage for {llvm[0]}")
        if MAC:
            for line in llvm:
                self.assertIn("(from libLLVM", line)


if __name__ == "__main__":
    unittest.main()
