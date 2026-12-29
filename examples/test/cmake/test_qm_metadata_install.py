#!/usr/bin/env python3
"""Verify the install layout of the API metadata of user modules.

Qore's own user modules install it into a directory of each module's own: two user modules with a file of the same name
(ServerSentEventConnection.qc of ServerSentEventClient and ServerSentEventHandler) each keep its metadata, where in one
directory the file of one module replaced the other's.  An external module's user modules install it flat into the
binary module's directory, which the module packages list (RPM: <module>/*.meta.json), with a warning for files of the
same name, unless the module sets QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT to per-module.  The extraction uses Qore
from QORE_TEST_BUILD_DIR (the checkout's build/ by default).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

if __package__:
    from .build_tools import build_tool
else:
    from build_tools import build_tool

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")


def module_source(name, file_class, file_name="Same.qc"):
    """Returns the files of a user module named name with a file file_name that declares the class file_class"""
    return {
        f"{name}.qm": f'''module {name} {{
    version = "1.0";
    desc = "metadata layout fixture";
    author = "Qore";
    url = "https://qore.org";
    license = "MIT";
}}
''',
        file_name: f"public class {name}::{file_class} {{\n    public {{\n        int value = 1;\n    }}\n}}\n",
    }


# the class that each fixture module's Same.qc declares
CLASSES = {"FirstFixture": "FirstSame", "SecondFixture": "SecondSame"}


class QmMetadataInstallTest(unittest.TestCase):
    def run_cmake(self, commands, env, fail=False):
        """Runs the commands; returns the output of the first one (the configuration)"""
        outputs = []
        for command in commands:
            result = subprocess.run(command, capture_output=True, text=True, timeout=300, env=env)
            outputs.append(result.stdout + result.stderr)
            if fail:
                self.assertNotEqual(0, result.returncode, f"{command}:\n{outputs[-1]}")
                return outputs[0]
            self.assertEqual(0, result.returncode, f"{command}:\n{outputs[-1]}")
        return outputs[0]

    def install(self, root, external, layout=None, modules=("FirstFixture", "SecondFixture"), fail=False,
                file_names=None):
        """Configures, builds and installs a project with the user modules; returns (metadata dir, configure output)

        file_names gives the name of the second file by module, if it is not Same.qc
        """
        qore = build_tool(ROOT, "qore")
        build_dir = qore.parent
        module_dirs = [*sorted((build_dir / "modules").glob("*/")), ROOT / "qlib"]
        source, build, prefix = root / "source", root / "build", root / "prefix"
        for module in modules:
            path = source / "qlib" / module
            path.mkdir(parents=True)
            for name, text in module_source(module, CLASSES[module],
                                              (file_names or {}).get(module, "Same.qc")).items():
                (path / name).write_text(text)
        env_list = ";".join([f"QORE_MODULE_DIR={':'.join(map(str, module_dirs))}", "QORE_INCLUDE_DIR=",
                             f"LD_LIBRARY_PATH={build_dir}", f"DYLD_LIBRARY_PATH={build_dir}"])
        if external:
            # an external binary module: QORE_EXTERNAL_BINARY_MODULE() names it, and its user modules install
            # their metadata in the module's directory
            declare = "set(_external_module_name fixture)\n"
            if layout is not None:
                declare += f"set(QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT {layout})\n"
            calls = "".join(f'qore_external_user_module("qlib/{module}" "")\n' for module in modules)
            meta = prefix / "share/qore/metadata/fixture"
        else:
            declare = "set(QORE_QM_METADATA_SUBDIR core-qlib)\n"
            calls = "".join(f'qore_user_module("qlib/{module}" "")\n' for module in modules)
            meta = prefix / "share/qore/metadata/core-qlib"
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(MetadataLayout NONE)
include(GNUInstallDirs)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_BUILD_AOT_MODULES OFF)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_METADATA_DIR share/qore/metadata)
set(QORE_EXECUTABLE "{qore.as_posix()}")
set(QORE_QM_METADATA_EXECUTABLE "{(ROOT / 'bin/qore-extract-qm-metadata').as_posix()}")
set(QORE_QM_METADATA_ENV "{env_list}")
{declare}foreach(target docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
{calls}''')
        output = self.run_cmake([[CMAKE, "-S", source, "-B", build, f"-DCMAKE_INSTALL_PREFIX={prefix}"],
                                 [CMAKE, "--build", build],
                                 [CMAKE, "--install", build]], os.environ.copy(), fail)
        return meta, output

    def check_per_module(self, meta):
        """Checks that each user module's metadata is in a directory of its own, Same.qc with its own class"""
        files = sorted(str(path.relative_to(meta)) for path in meta.rglob("*.meta.json"))
        self.assertEqual(["FirstFixture/FirstFixture.qm.meta.json", "FirstFixture/Same.qc.meta.json",
                          "SecondFixture/Same.qc.meta.json", "SecondFixture/SecondFixture.qm.meta.json"], files)
        for module, file_class in CLASSES.items():
            text = (meta / module / "Same.qc.meta.json").read_text()
            json.loads(text)
            self.assertIn(file_class, text, f"{module}/Same.qc.meta.json")
            other = "SecondSame" if file_class == "FirstSame" else "FirstSame"
            self.assertNotIn(other, text, f"{module}/Same.qc.meta.json")

    def test_user_modules(self):
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            meta, output = self.install(Path(directory), False)
            self.check_per_module(meta)
            self.assertNotIn("replaces that of", output)

    def test_external_user_modules_flat(self):
        """By default an external module's metadata is flat, as its packages list it, with a warning for a collision"""
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            meta, output = self.install(Path(directory), True)
            files = sorted(str(path.relative_to(meta)) for path in meta.rglob("*"))
            self.assertEqual(["FirstFixture.qm.meta.json", "Same.qc.meta.json", "SecondFixture.qm.meta.json"], files)
            # the file lists of the module packages: RPM <module>/*.meta.json, Debian the directory
            self.assertEqual(files, sorted(path.name for path in meta.glob("*.meta.json")))
            self.assertEqual([], [path for path in meta.iterdir() if path.is_dir()])
            self.assertIn("the API metadata Same.qc.meta.json of user module SecondFixture replaces that of user "
                          "module FirstFixture", " ".join(output.split()))
            self.assertIn("QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT to per-module", " ".join(output.split()))

    def test_external_user_modules_flat_no_collision(self):
        """Without files of the same name there is no warning"""
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            meta, output = self.install(Path(directory), True, modules=("FirstFixture",))
            self.assertEqual(["FirstFixture.qm.meta.json", "Same.qc.meta.json"],
                             sorted(path.name for path in meta.iterdir()))
            self.assertNotIn("replaces that of", output)

    def test_external_user_modules_flat_case(self):
        """Names that differ in case only are one file on a file system that ignores the case: there is a warning"""
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            _, output = self.install(Path(directory), True, file_names={"SecondFixture": "same.qc"})
            self.assertIn("the API metadata same.qc.meta.json of user module SecondFixture replaces that of user "
                          "module FirstFixture", " ".join(output.split()))

    def test_external_user_modules_flat_explicit(self):
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            meta, output = self.install(Path(directory), True, "flat")
            self.assertEqual(["FirstFixture.qm.meta.json", "Same.qc.meta.json", "SecondFixture.qm.meta.json"],
                             sorted(path.name for path in meta.iterdir()))
            self.assertIn("replaces that of", output)

    def test_external_user_modules_per_module(self):
        """A module that asks for it installs each user module's metadata in a directory of its own"""
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            meta, output = self.install(Path(directory), True, "per-module")
            self.check_per_module(meta)
            self.assertNotIn("replaces that of", output)

    def test_external_user_modules_bad_layout(self):
        with tempfile.TemporaryDirectory(prefix="qore-qm-metadata-") as directory:
            _, output = self.install(Path(directory), True, "nested", fail=True)
            self.assertIn('QORE_EXTERNAL_USER_MODULE_METADATA_LAYOUT is "nested"', " ".join(output.split()))


if __name__ == "__main__":
    unittest.main()
