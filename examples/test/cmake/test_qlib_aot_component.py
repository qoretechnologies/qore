#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Verify that the qore-qlib-aot target builds every file that its install component installs (qore#8499).

The component installs each qlib module's .qmod and the module's optional-module variants
(<name>.without-<module>.qmod, design/aot-optional-module-variants.md); a variant has a target of its own
(<name>-qmod-variants), and when qore-qlib-aot did not depend on it, building qore-qlib-aot and installing the
component (cmake --install --component qore-qlib-aot, or the install-qore-qlib-aot target) failed with "failed to
stage AOT qmod" for the first variant.

The test builds a small project with the qore-qlib-aot targets of the root CMakeLists.txt and the build's qcc.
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

# a module with an optional-module variant: it requests msgpack with %try-module
PROBE = """%modern
%try-module msgpack
%define NoMsgpack
%endtry
module Probe {
    version = "1.0";
    desc = "qore-qlib-aot component probe";
    author = "Qore";
    license = "MIT";
}
public string sub probe_value() {
%ifdef NoMsgpack
    return "without msgpack";
%else
    return "with msgpack";
%endif
}
"""

# a module without variants
PLAIN = """%modern
module Plain {
    version = "1.0";
    desc = "qore-qlib-aot component probe without variants";
    author = "Qore";
    license = "MIT";
}
public string sub plain_value() {
    return "plain";
}
"""


def qlib_aot_targets():
    """Returns the definitions of qore-qlib-aot and install-qore-qlib-aot in the root CMakeLists.txt."""
    text = (ROOT / "CMakeLists.txt").read_text()
    match = re.search(r"^add_custom_target\(qore-qlib-aot\)$.*?"
                      r"^add_custom_target\(install-qore-qlib-aot$.*?^    VERBATIM\)$", text, re.M | re.S)
    if not match:
        raise AssertionError("CMakeLists.txt does not define qore-qlib-aot and install-qore-qlib-aot")
    return match.group(0)


class QlibAotComponentTest(unittest.TestCase):
    def setUp(self):
        if not QCC.is_file():
            self.skipTest(f"requires the build's qcc ({QCC}; set QORE_QCC_EXECUTABLE)")
        temp = tempfile.TemporaryDirectory(prefix="qore-qlib-aot-component-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.source = self.root / "source"
        self.build = self.root / "build"
        self.prefix = self.root / "prefix"
        (self.source / "qlib").mkdir(parents=True)
        (self.source / "qlib/Probe.qm").write_text(PROBE)
        (self.source / "qlib/Plain.qm").write_text(PLAIN)
        (self.source / "format.stamp").touch()
        (self.source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QlibAotComponent NONE)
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
set(QORE_QMOD_OPTIONAL_VARIANT_MODULES msgpack)
set(QORE_QCC_EXECUTABLE "{QCC.as_posix()}")
set(QCC_FORMAT_STAMP "${{CMAKE_SOURCE_DIR}}/format.stamp")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
qore_user_module("qlib/Probe.qm")
qore_user_module("qlib/Plain.qm")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
{qlib_aot_targets()}
''')
        self.env = dict(os.environ, QORE_LIBDIR=str(QCC.parent), LD_LIBRARY_PATH=str(QCC.parent),
                        DYLD_LIBRARY_PATH=str(QCC.parent))
        self.invoke(CMAKE, "-S", self.source, "-B", self.build, f"-DCMAKE_INSTALL_PREFIX={self.prefix}")

    def invoke(self, *args):
        result = subprocess.run(args, env=self.env, text=True, capture_output=True, timeout=300)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def installed(self):
        return sorted(path.name for path in (self.prefix / "lib/qore-modules").iterdir())

    def test_the_variant_is_generated(self):
        # the probe is meaningful only if the module has a variant target
        self.assertIn("Probe-qmod-variants", self.invoke(CMAKE, "--build", self.build, "--target", "help"))

    def test_install_component_after_the_aggregate_build(self):
        # the commands of the report: build the aggregate, then install its component
        self.invoke(CMAKE, "--build", self.build, "--target", "qore-qlib-aot")
        self.assertTrue((self.build / "qlib-qmod/Probe.without-msgpack.qmod").is_file(),
                        "qore-qlib-aot did not build the optional-module variant")
        self.invoke(CMAKE, "--install", self.build, "--component", "qore-qlib-aot")
        self.assertEqual(["Plain.qmod", "Probe.qmod", "Probe.without-msgpack.qmod"], self.installed())

    def test_install_target(self):
        # install-qore-qlib-aot builds its prerequisite, the aggregate, first
        self.invoke(CMAKE, "--build", self.build, "--target", "install-qore-qlib-aot")
        self.assertEqual(["Plain.qmod", "Probe.qmod", "Probe.without-msgpack.qmod"], self.installed())


if __name__ == "__main__":
    unittest.main()
