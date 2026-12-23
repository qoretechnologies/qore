#!/usr/bin/env python3
"""The qmod variants of a user module are built after the variants of every module that it requires, directly or
through modules that have no variants (qore#6947)

A variant (<module>.without-<optional modules>.qmod) is compiled with qcc --without-module, and the compile loads the
same variant of each module on every path of the module's %requires, also through a module that has no variants of
its own (AwsS3DataProvider.without-xml.qmod loads RestClient.without-xml.qmod through AwsRestClient, as its depfile
shows).  QORE_FINALIZE_USER_MODULE_DEPENDENCIES() orders the variants target of a module after the variants targets
of every module in the closure of its requirements; without that edge an incremental build can compile a variant
against a stale variant of a dependency, which fails once a module on the path requires a newer version of it.

The test configures a project of user modules with the Makefile and (if available) Ninja generators and checks the
configured build graph (the target dependencies in CMakeFiles/Makefile2, or ninja -t query), and that a build of one
module's variants target alone compiles the variants of the modules that it requires first.  A stand-in for qcc
writes the module and logs each compile.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")

FAKE_QCC = r'''import json
import sys
from pathlib import Path
args = sys.argv[1:]
if "--version" in args:
    print("qcc (Qore Code Compiler) v1.0\nBuild checks: module-sources")
    sys.exit(0)
if "--check-module-sources" in args:
    qmods = Path(args[args.index("--check-module-sources") + 1][1:]).read_text().splitlines()
    for qmod in qmods:
        stamp = Path(qmod + ".sources.stamp")
        if not stamp.exists():
            stamp.write_text("")
    sys.exit(0)
output = Path(args[args.index("-o") + 1])
depfile = Path(next(arg for arg in args if arg.startswith("--depfile=")).split("=", 1)[1])
source = Path(args[args.index("-m") + 1])
with open(Path(__file__).parent / "compiles.log", "a") as log:
    log.write(json.dumps(output.name) + "\n")
output.write_text("qmod\n")
depfile.write_text(f"{output}: \\\n    {source}\n")
'''

# Base and Top have variants (an optional module), Mid has none; Top requires Base only through Mid, Direct requires
# Base itself, Lone requires none of them
MODULES = {
    "Base": "%modern\n%try-module xml\n",
    "Mid": "%modern\n%requires Base\n",
    "Top": "%modern\n%requires(reexport) Mid >= 1.0\n%try-module xml\n",
    "Direct": "%modern\n%requires Base\n%try-module xml\n",
    "Lone": "%modern\n%try-module xml\n",
}


class QmodVariantOrderTest(unittest.TestCase):
    generator = "Unix Makefiles"

    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        if self.generator == "Ninja":
            if not shutil.which("ninja"):
                self.skipTest("ninja is required for the Ninja generator")
        elif not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        directory = tempfile.TemporaryDirectory(prefix="qore-qmod-variant-order-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.source, self.build = self.root / "source", self.root / "build"
        (self.source / "qlib").mkdir(parents=True)
        for name, text in MODULES.items():
            (self.source / "qlib" / f"{name}.qm").write_text(text)
        (self.source / "qcc.py").write_text(FAKE_QCC)
        qcc = self.source / "qcc"
        qcc.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{self.source / "qcc.py"}" "$@"\n')
        qcc.chmod(0o755)
        (self.source / "qcc-format.stamp").write_text("format\n")
        modules = "".join(f'qore_user_module("qlib/{name}.qm")\n' for name in MODULES)
        (self.source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QmodVariantOrder NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES ON)
set(QORE_QCC_EXECUTABLE "{qcc.as_posix()}")
set(QCC_FORMAT_STAMP "${{CMAKE_SOURCE_DIR}}/qcc-format.stamp")
set(QORE_AOT_LINK_SOURCE_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
{modules}QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
''')
        result = subprocess.run([CMAKE, "-G", self.generator, "-S", str(self.source), "-B", str(self.build)],
                                capture_output=True, text=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def target_dependencies(self, target):
        """The targets that @p target depends on in the configured build graph"""
        if self.generator == "Ninja":
            result = subprocess.run(["ninja", "-C", str(self.build), "-t", "query", target], capture_output=True,
                                    text=True, timeout=60)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            # the inputs of the target's phony edge: files (paths) and the targets that it depends on (names)
            inputs = result.stdout.split("outputs:")[0].splitlines()[2:]
            names = (re.sub(r"^\|\|?\s*", "", line.strip()) for line in inputs)
            return {name for name in names if name and "/" not in name}
        makefile2 = (self.build / "CMakeFiles" / "Makefile2").read_text()
        return set(re.findall(r"^CMakeFiles/%s\.dir/all: CMakeFiles/([^ \n]+)\.dir/all$" % re.escape(target),
                              makefile2, re.M))

    def compiles(self):
        log = self.source / "compiles.log"
        return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

    def test_variants_targets_exist_for_modules_with_optional_modules_only(self):
        for name in ("Base", "Top", "Direct", "Lone"):
            # the variants wait for the module's own .qmod (<name>-qmod-main); <name>-qmod builds both (qore#9306)
            self.assertIn(f"{name}-qmod-main", self.target_dependencies(f"{name}-qmod-variants"))
            self.assertIn(f"{name}-qmod-variants", self.target_dependencies(f"{name}-qmod"))
        result = subprocess.run([CMAKE, "--build", str(self.build), "--target", "Mid-qmod-variants"],
                                capture_output=True, text=True, timeout=60)
        self.assertNotEqual(0, result.returncode, "Mid has no optional module, so no variants target")

    def test_variants_follow_the_variants_of_transitive_requirements(self):
        # Top requires Base only through Mid, which has no variants
        self.assertIn("Base-qmod-variants", self.target_dependencies("Top-qmod-variants"))

    def test_variants_follow_the_variants_of_direct_requirements(self):
        self.assertIn("Base-qmod-variants", self.target_dependencies("Direct-qmod-variants"))

    def test_no_edge_to_modules_not_required(self):
        deps = self.target_dependencies("Lone-qmod-variants")
        self.assertEqual(set(), {t for t in deps if t.endswith("-qmod-variants")})
        self.assertNotIn("Top-qmod-variants", self.target_dependencies("Base-qmod-variants"))

    def test_building_one_variants_target_compiles_the_required_variants_first(self):
        result = subprocess.run([CMAKE, "--build", str(self.build), "--target", "Top-qmod-variants"],
                                capture_output=True, text=True, timeout=120)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        compiles = self.compiles()
        self.assertIn("Base.without-xml.qmod", compiles, "the variant that Top's variant loads through Mid is built")
        self.assertLess(compiles.index("Base.without-xml.qmod"), compiles.index("Top.without-xml.qmod"))
        self.assertLess(compiles.index("Mid.qmod"), compiles.index("Top.without-xml.qmod"))
        # nothing that Top does not require
        self.assertNotIn("Lone.without-xml.qmod", compiles)
        self.assertNotIn("Direct.without-xml.qmod", compiles)


class QmodVariantOrderNinjaTest(QmodVariantOrderTest):
    generator = "Ninja"


if __name__ == "__main__":
    unittest.main()
