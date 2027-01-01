#!/usr/bin/env python3
"""Verify the environment and the extra dependencies of the qmod AOT compile of a user module (qore#8654):
QORE_QMOD_COMPILE_ENV, QORE_QMOD_COMPILE_ENV_<name>, QORE_QMOD_COMPILE_DEPENDS and QORE_QMOD_COMPILE_DEPENDS_<name>,
with CMAKE_EXECUTABLE (or cmake), and the Makefile and (if available) Ninja generators: the compile of the module and
of its --without-module variants, the check of its sources, special characters, invalid entries and targets in the
dependencies.  test_qmod_cache.py tests them with the qmod build cache.

A stand-in for qcc writes the module and logs, for each compile, the module and the values of the test's variables in
its environment.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")

# writes the -o output and its depfile, and logs the module and the test's variables in its environment; reports the
# check of the qmods' sources with --version, and logs each check of them (--check-module-sources @<list>), with its
# environment, writing the sources stamps of the qmods that it checks
FAKE_QCC = r'''import json
import os
import sys
from pathlib import Path
args = sys.argv[1:]
if "--version" in args:
    print("qcc (Qore Code Compiler) v1.0\nBuild checks: module-sources")
    sys.exit(0)
if "--dump-info" in args:
    name = Path(args[args.index("--dump-info") + 1]).name
    with open(Path(__file__).parent / "reads.log", "a") as log:
        print(name, file=log)
    if os.environ.get("QORE_MODULE_DIR") != "metadata-env":
        sys.exit(1)
    if name == "Probe.qmod":
        print("    unavailable optional modules: 2")
        print("      msgpack")
        print("      xml >= 1.0")
        print("    other metadata: 1")
    else:
        print("    unavailable optional modules: 0")
    sys.exit(0)
if "--check-module-sources" in args:
    qmods = Path(args[args.index("--check-module-sources") + 1][1:]).read_text().splitlines()
    env = {name: value for name, value in os.environ.items() if name.startswith("QMOD_ENV_TEST_")}
    env["QORE_MODULE_DIR"] = os.environ.get("QORE_MODULE_DIR")
    with open(Path(__file__).parent / "checks.log", "a") as log:
        log.write(json.dumps({"modules": sorted(Path(q).name for q in qmods), "env": env}) + "\n")
    for qmod in qmods:
        stamp = Path(qmod + ".sources.stamp")
        if not stamp.exists():
            stamp.write_text("")
    sys.exit(0)
output = Path(args[args.index("-o") + 1])
depfile = Path(next(arg for arg in args if arg.startswith("--depfile=")).split("=", 1)[1])
source = Path(args[args.index("-m") + 1])
env = {name: value for name, value in os.environ.items() if name.startswith("QMOD_ENV_TEST_")}
env["QORE_MODULE_DIR"] = os.environ.get("QORE_MODULE_DIR")
with open(Path(__file__).parent / "compiles.log", "a") as log:
    log.write(json.dumps({"module": output.name, "env": env}) + "\n")
output.write_text("qmod\n")
depfile.write_text(f"{output}: \\\n    {source}\n")
'''


def clean_environment():
    """The environment of the test's cmake runs: without the variables that the stand-in for qcc logs, so that only
    the values that the build gives the compile are seen"""
    return {name: value for name, value in os.environ.items() if not name.startswith("QMOD_ENV_TEST_")}


class QmodCompileEnvTest(unittest.TestCase):
    generator = "Unix Makefiles"

    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        if self.generator == "Ninja":
            if not shutil.which("ninja"):
                self.skipTest("ninja is required for the Ninja generator")
        elif not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        directory = tempfile.TemporaryDirectory(prefix="qore-qmod-compile-env-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self._mtime_step = 1_000 if self.generator == "Ninja" else 1_000_000_000
        self.source, self.build = self.root / "source", self.root / "build"
        (self.source / "qlib").mkdir(parents=True)
        for name in ("Probe", "Other"):
            (self.source / "qlib" / f"{name}.qm").write_text("%modern\n")
        (self.source / "qcc.py").write_text(FAKE_QCC)
        qcc = self.source / "qcc"
        qcc.write_text(f'#!/bin/sh\nexec "{sys.executable}" "{self.source / "qcc.py"}" "$@"\n')
        qcc.chmod(0o755)
        (self.source / "qcc-format.stamp").write_text("format\n")
        self.input = self.root / "generated.jar"
        self.input.write_text("jar\n")
        # older than any output of the build, so that touching it later makes it newer than they are
        past = self.input.stat().st_mtime - 100
        os.utime(self.input, (past, past))
        (self.source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QmodCompileEnv NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES ON)
set(QORE_QCC_EXECUTABLE "{qcc.as_posix()}")
set(QCC_FORMAT_STAMP "${{CMAKE_SOURCE_DIR}}/qcc-format.stamp")
set(QORE_AOT_LINK_SOURCE_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_QM_METADATA_ENV "QORE_MODULE_DIR=metadata-env")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
file(WRITE "${{CMAKE_BINARY_DIR}}/have-hook.txt" "${{QORE_HAVE_QMOD_COMPILE_ENV}}")
include("${{CMAKE_SOURCE_DIR}}/settings.cmake")
qore_user_module("qlib/Probe.qm")
qore_user_module("qlib/Other.qm")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
''')
        self.settings("")
        result = subprocess.run([CMAKE, "-G", self.generator, "-S", str(self.source), "-B", str(self.build)],
                                capture_output=True, text=True, timeout=60, env=clean_environment())
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def shift(self, delta_ns):
        """Moves the timestamps of every file and directory in the test tree by @p delta_ns nanoseconds, preserving
        their relative order"""
        follow = {"follow_symlinks": False} if os.utime in os.supports_follow_symlinks else {}
        entries = sorted([self.root, *self.root.rglob("*")], key=lambda p: len(p.parts), reverse=True)
        for path in entries:
            st = path.lstat()
            os.utime(path, ns=(st.st_atime_ns + delta_ns, st.st_mtime_ns + delta_ns), **follow)

    def touch(self, *paths):
        """Makes @p paths strictly newer than every other file in the test tree so that coarse kernel timestamp ticks
        or whole-second filesystems cannot leave an edited input with the same mtime as Makefile, build.ninja or a
        prior output"""
        if not paths:
            return
        newest = max(p.lstat().st_mtime_ns for p in [self.root, *self.root.rglob("*")])
        # Makefiles may compare whole seconds (e.g. GNU Make 3.81) and settle() shifts them back by whole seconds;
        # Ninja records output mtimes in .ninja_log at nanosecond precision, so start with a small bump (1 us) and
        # verify the filesystem actually stored a strictly newer mtime, stepping up to coarser representable
        # resolutions (1 ms, 1 s, 2 s) when sub-second timestamps are truncated.
        steps = (1_000, 1_000_000, 1_000_000_000, 2_000_000_000) if self.generator == "Ninja" else (
            1_000_000_000, 2_000_000_000)
        probe = paths[0]
        target = None
        for step in steps:
            candidate = newest + step
            os.utime(probe, ns=(candidate, candidate))
            if probe.lstat().st_mtime_ns > newest:
                target = candidate
                self._mtime_step = max(self._mtime_step, step)
                break
        self.assertIsNotNone(target, f"could not advance mtime of {probe} past {newest}")
        for path in paths[1:]:
            os.utime(path, ns=(target, target))
            self.assertGreater(path.lstat().st_mtime_ns, newest)

    def settle(self):
        """Shifts the test tree back before a build so that no file is newer than a file written now, preventing
        future-timestamp warnings and spurious rebuilds while keeping relative order"""
        probe = self.root / "settle-probe"
        probe.write_bytes(b"")
        try:
            now = probe.lstat().st_mtime_ns
            newest = max(p.lstat().st_mtime_ns for p in [self.root, *self.root.rglob("*")] if p != probe)
        finally:
            probe.unlink()
        if self.generator == "Ninja":
            excess = newest - now
            if excess > 0:
                # Shift by a multiple of the filesystem's representable step so coarse timestamps never collapse
                # two distinct steps into the same tick while keeping nanosecond filesystems within 1 us.
                unit = self._mtime_step
                self.shift(-(-(-excess // unit) * unit))
            return
        excess = newest - (now - 1_000_000_000)
        if excess > 0:
            self.shift(-(-(-excess // 1_000_000_000) * 1_000_000_000))

    def settings(self, text):
        path = self.source / "settings.cmake"
        path.write_text(text)
        if self.build.exists():
            self.touch(path)

    def compiles(self):
        log = self.source / "compiles.log"
        return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

    def checks(self):
        log = self.source / "checks.log"
        return [json.loads(line) for line in log.read_text().splitlines()] if log.exists() else []

    def configure(self):
        return subprocess.run([CMAKE, "-S", str(self.source), "-B", str(self.build)], capture_output=True, text=True,
                              timeout=60, env=clean_environment())

    def build_all(self, *targets):
        """Builds both modules (and @p targets) and returns the compiles of that build: module file name -> its
        environment"""
        self.settle()
        before = len(self.compiles())
        before_checks = len(self.checks())
        result = subprocess.run([CMAKE, "--build", str(self.build), "--target", "Probe-qmod", "Other-qmod", *targets],
                                capture_output=True, text=True, timeout=120, env=clean_environment())
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.build_output = result.stdout + result.stderr
        # each target of the command line runs the check with the Makefile generator: the checks that it ran
        self.last_checks = []
        for check in self.checks()[before_checks:]:
            if check not in self.last_checks:
                self.last_checks.append(check)
        new = self.compiles()[before:]
        rv = {c["module"]: c["env"] for c in new}
        self.assertEqual(len(new), len(rv), f"a module was compiled more than once: {new}")
        return rv

    def test_hook_is_reported(self):
        self.assertEqual("TRUE", (self.build / "have-hook.txt").read_text())

    def test_without_the_hook_the_compile_gets_the_metadata_env_only(self):
        self.assertEqual({
            "Probe.qmod": {"QORE_MODULE_DIR": "metadata-env"},
            "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"},
        }, self.build_all())
        self.assertEqual({}, self.build_all(), "nothing changed: nothing is compiled")

    def test_general_and_module_environment(self):
        self.build_all()
        # the general value applies to every module, the module's own to that module only, after the general one;
        # an assignment of QORE_QMOD_COMPILE_ENV comes after those of QORE_QM_METADATA_ENV
        self.settings('set(QORE_QMOD_COMPILE_ENV "QMOD_ENV_TEST_ALL=all" "QMOD_ENV_TEST_ONE=general" '
                      '"QORE_MODULE_DIR=compile-env")\n'
                      'set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=probe")\n')
        self.assertEqual({
            "Probe.qmod": {"QMOD_ENV_TEST_ALL": "all", "QMOD_ENV_TEST_ONE": "probe",
                           "QORE_MODULE_DIR": "compile-env"},
            "Other.qmod": {"QMOD_ENV_TEST_ALL": "all", "QMOD_ENV_TEST_ONE": "general",
                           "QORE_MODULE_DIR": "compile-env"},
        }, self.build_all())
        self.assertEqual({}, self.build_all(), "nothing changed: nothing is compiled")

    def test_changed_module_value_rebuilds_that_module_only(self):
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=first")\n')
        self.assertEqual({
            "Probe.qmod": {"QMOD_ENV_TEST_ONE": "first", "QORE_MODULE_DIR": "metadata-env"},
            "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"},
        }, self.build_all())
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=second")\n')
        self.assertEqual({"Probe.qmod": {"QMOD_ENV_TEST_ONE": "second", "QORE_MODULE_DIR": "metadata-env"}},
                         self.build_all())
        # removing it rebuilds that module, which then gets no value
        self.settings("")
        self.assertEqual({"Probe.qmod": {"QORE_MODULE_DIR": "metadata-env"}}, self.build_all())
        self.assertEqual({}, self.build_all())

    def test_module_dependency_rebuilds_that_module_only(self):
        self.settings(f'set(QORE_QMOD_COMPILE_DEPENDS_Probe "{self.input.as_posix()}")\n')
        self.assertEqual({"Probe.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())
        self.touch(self.input)
        self.assertEqual({"Probe.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())

    def test_general_dependency_rebuilds_every_module(self):
        self.settings(f'set(QORE_QMOD_COMPILE_DEPENDS "{self.input.as_posix()}")\n')
        self.build_all()
        self.touch(self.input)
        self.assertEqual({"Probe.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())

    def test_sources_are_checked_in_the_environment_of_the_compile(self):
        """The check of the qmods' sources runs in the environment of each module's compile: the modules with the
        same one together (qore#8654)"""
        self.build_all()
        self.assertEqual([{"modules": ["Other.qmod", "Probe.qmod"], "env": {"QORE_MODULE_DIR": "metadata-env"}}],
                         self.last_checks)
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QORE_MODULE_DIR=probe-env" "QMOD_ENV_TEST_ONE=a|b c")\n')
        self.assertEqual({"Probe.qmod": {"QMOD_ENV_TEST_ONE": "a|b c", "QORE_MODULE_DIR": "probe-env"}},
                         self.build_all())
        self.assertEqual([
            {"modules": ["Other.qmod"], "env": {"QORE_MODULE_DIR": "metadata-env"}},
            {"modules": ["Probe.qmod"], "env": {"QMOD_ENV_TEST_ONE": "a|b c", "QORE_MODULE_DIR": "probe-env"}},
        ], self.last_checks)
        # both with the same environment of their own: checked together
        self.settings('set(QORE_QMOD_COMPILE_ENV "QORE_MODULE_DIR=all-env")\n')
        self.assertEqual({"Probe.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual([{"modules": ["Other.qmod", "Probe.qmod"], "env": {"QORE_MODULE_DIR": "all-env"}}],
                         self.last_checks)

    def test_special_characters_and_unset(self):
        """Spaces, '=', '|', quotes, '$' and a backslash in a value reach the compile as they are; --unset=NAME
        removes a variable that an earlier assignment set"""
        values = {"QMOD_ENV_TEST_SPACES": "a b  c", "QMOD_ENV_TEST_EQ": "a=b=c", "QMOD_ENV_TEST_EMPTY": "",
                  "QMOD_ENV_TEST_CHARS": "\"q\" 'q' $HOME `x` ~/x #%&|>\\x"}
        entries = " ".join(
            '"%s=%s"' % (n, v.replace("\\", "\\\\").replace('"', '\\"').replace("$", "\\$"))
            for n, v in values.items())
        self.settings('set(QORE_QMOD_COMPILE_ENV %s "QMOD_ENV_TEST_GONE=x")\n'
                      'set(QORE_QMOD_COMPILE_ENV_Probe "--unset=QMOD_ENV_TEST_GONE")\n' % entries)
        compiles = self.build_all()
        self.assertEqual(dict(values, QORE_MODULE_DIR="metadata-env"), compiles["Probe.qmod"])
        self.assertEqual(dict(values, QMOD_ENV_TEST_GONE="x", QORE_MODULE_DIR="metadata-env"), compiles["Other.qmod"])
        self.assertEqual({}, self.build_all())

    def test_invalid_entries_fail_the_configuration(self):
        """An entry that is neither NAME=value nor --unset=NAME fails the configuration with a message naming the
        variable and the entry"""
        for setting, var, entry in (
                ('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE")', "QORE_QMOD_COMPILE_ENV_Probe",
                 "QMOD_ENV_TEST_ONE"),
                # a ';' in a value splits the entry
                ('set(QORE_QMOD_COMPILE_ENV "QMOD_ENV_TEST_ONE=a;b")', "QORE_QMOD_COMPILE_ENV", "b"),
                ('set(QORE_QMOD_COMPILE_ENV "=value")', "QORE_QMOD_COMPILE_ENV", "=value"),
                ('set(QORE_QMOD_COMPILE_ENV "1NAME=value")', "QORE_QMOD_COMPILE_ENV", "1NAME=value"),
                ('set(QORE_QMOD_COMPILE_ENV "--unset=NAME=value")', "QORE_QMOD_COMPILE_ENV", "--unset=NAME=value"),
                ('set(QORE_QMOD_COMPILE_ENV "--unset=")', "QORE_QMOD_COMPILE_ENV", "--unset="),
                # a backslash at the end of a value escapes the ';' after it, which joins the next entry to it
                ('set(QORE_QMOD_COMPILE_ENV "QMOD_ENV_TEST_ONE=a\\\\" "QMOD_ENV_TEST_TWO=b")',
                 "QORE_QMOD_COMPILE_ENV", "QMOD_ENV_TEST_ONE=a;QMOD_ENV_TEST_TWO=b"),
                # and the last entry cannot end with a backslash either
                ('set(QORE_QMOD_COMPILE_ENV "QMOD_ENV_TEST_ONE=a\\\\")', "QORE_QMOD_COMPILE_ENV",
                 "QMOD_ENV_TEST_ONE=a\\"),
                ('set(QORE_QMOD_COMPILE_ENV "QMOD_ENV_TEST_ONE=a\nb")', "QORE_QMOD_COMPILE_ENV",
                 "QMOD_ENV_TEST_ONE=a\nb")):
            with self.subTest(setting=setting):
                self.settings(setting + "\n")
                result = self.configure()
                self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
                # (CMake breaks the lines of the message)
                self.assertIn(" ".join(("%s: invalid entry '%s'" % (var, entry)).split()),
                              " ".join(result.stderr.split()))
        self.settings("")
        result = self.configure()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def test_external_optional_module_report(self):
        cmake = self.source / "CMakeLists.txt"
        cmake.write_text(cmake.read_text().replace('qore_user_module("qlib/Probe.qm")',
            'qore_external_user_module("qlib/Probe.qm" "")').replace('qore_user_module("qlib/Other.qm")',
            'qore_external_user_module("qlib/Other.qm" "")'))
        (self.source / "qlib" / "Probe.qm").write_text("%modern\n%try-module xml\n")
        result = self.configure()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        builds = self.build_all("Probe-qmod-variants")
        self.assertIn("Probe.without-xml.qmod", builds)
        self.assertEqual(1, self.build_output.count("Probe.qmod was compiled without"))
        self.assertIn("msgpack, xml >= 1.0", self.build_output)
        self.assertNotIn("Other.qmod was compiled without", self.build_output)
        self.assertIn("loads the source instead", self.build_output)
        self.assertNotIn("other metadata", self.build_output)
        self.assertEqual({}, self.build_all("Probe-qmod-variants"))
        self.assertNotIn("was compiled without", self.build_output)
        self.assertCountEqual(["Probe.qmod", "Other.qmod"], (self.source / "reads.log").read_text().splitlines())

    def test_failed_info_does_not_fail_compile(self):
        cmake = self.source / "CMakeLists.txt"
        cmake.write_text(cmake.read_text().replace('qore_user_module("qlib/Probe.qm")',
            'qore_external_user_module("qlib/Probe.qm" "")'))
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QORE_MODULE_DIR=override")\n')
        result = self.configure()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("Probe.qmod", self.build_all())
        self.assertNotIn("was compiled without", self.build_output)
        self.assertEqual(["Probe.qmod"], (self.source / "reads.log").read_text().splitlines())

    def test_optional_module_variants(self):
        """The --without-module variants of a module are compiled in its environment, and again when it or a
        dependency changes"""
        (self.source / "qlib" / "Probe.qm").write_text("%modern\n%try-module xml\n")
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=a b=c")\n'
                      f'set(QORE_QMOD_COMPILE_DEPENDS_Probe "{self.input.as_posix()}")\n')
        # the variants' target is new: the build tool must know it before it is named
        result = self.configure()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        expected = {"QMOD_ENV_TEST_ONE": "a b=c", "QORE_MODULE_DIR": "metadata-env"}
        self.assertEqual({"Probe.qmod": expected, "Probe.without-xml.qmod": expected,
                          "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"}}, self.build_all("Probe-qmod-variants"))
        self.assertEqual({}, self.build_all("Probe-qmod-variants"))
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=other")\n'
                      f'set(QORE_QMOD_COMPILE_DEPENDS_Probe "{self.input.as_posix()}")\n')
        expected = {"QMOD_ENV_TEST_ONE": "other", "QORE_MODULE_DIR": "metadata-env"}
        self.assertEqual({"Probe.qmod": expected, "Probe.without-xml.qmod": expected},
                         self.build_all("Probe-qmod-variants"))
        self.touch(self.input)
        self.assertEqual({"Probe.qmod", "Probe.without-xml.qmod"}, set(self.build_all("Probe-qmod-variants")))
        self.assertEqual({}, self.build_all("Probe-qmod-variants"))

    def test_module_target_builds_its_variants(self):
        """The target of a module builds its --without-module variants too, and rebuilds them when the module's source
        changes: a module rebuilt by its target never sits beside variants compiled from its old source (qore#9306)"""
        source = self.source / "qlib" / "Probe.qm"
        source.write_text("%modern\n%try-module xml\n")
        # the variants are new: the build tool must know them before they are built
        result = self.configure()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertEqual({"Probe.qmod", "Probe.without-xml.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())
        # the module's source changes: its target rebuilds the module and its variant, and nothing else
        source.write_text("%modern\n%try-module xml\n# changed\n")
        self.touch(source)
        self.assertEqual({"Probe.qmod", "Probe.without-xml.qmod"}, set(self.build_all()))
        self.assertEqual({}, self.build_all())
        # the variants' target still builds them by name
        self.assertEqual({}, self.build_all("Probe-qmod-variants"))

    def build_targets(self, *targets):
        """Builds @p targets alone and returns the module files that the build compiled, in the order of the
        compiles"""
        self.settle()
        before = len(self.compiles())
        result = subprocess.run([CMAKE, "--build", str(self.build), "--target", *targets],
                                capture_output=True, text=True, timeout=120, env=clean_environment())
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return [c["module"] for c in self.compiles()[before:]]

    def test_module_of_a_dependent_does_not_wait_for_variants(self):
        """The .qmod of a module that requires another waits for the other module's .qmod only, not for its
        --without-module variants (<name>-qmod-main), while the variants of the module wait for those of the module
        that it requires, and the module's target builds all of them (qore#9306, qore#9005)"""
        (self.source / "qlib" / "Probe.qm").write_text("%modern\n%try-module xml\n")
        (self.source / "qlib" / "Other.qm").write_text("%modern\n%requires Probe\n%try-module xml\n")
        result = self.configure()
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        # the module alone: the module that it requires, and no variant of either
        self.assertEqual(["Probe.qmod", "Other.qmod"], self.build_targets("Other-qmod-main"))
        # its variants: the variant of the module that it requires comes first
        self.assertEqual(["Probe.without-xml.qmod", "Other.without-xml.qmod"],
                         self.build_targets("Other-qmod-variants"))
        self.assertEqual([], self.build_targets("Other-qmod"))
        # the module's target builds the module, its variants and those of the module that it requires
        edited = []
        for name in ("Probe", "Other"):
            path = self.source / "qlib" / f"{name}.qm"
            path.write_text(path.read_text() + "# changed\n")
            edited.append(path)
        self.touch(*edited)
        compiles = self.build_targets("Other-qmod")
        self.assertEqual({"Probe.qmod", "Probe.without-xml.qmod", "Other.qmod", "Other.without-xml.qmod"},
                         set(compiles))
        self.assertLess(compiles.index("Probe.qmod"), compiles.index("Other.qmod"))
        self.assertLess(compiles.index("Probe.without-xml.qmod"), compiles.index("Other.without-xml.qmod"))
        self.assertEqual([], self.build_targets("Other-qmod"))

    def test_target_and_its_file(self):
        """A target in the dependencies is built before the compile, and the file it writes, listed too, compiles the
        module again when it changes"""
        generated = self.build / "generated" / "provider.jar"
        self.settings(f'''add_custom_command(OUTPUT "{generated.as_posix()}"
    COMMAND "${{CMAKE_COMMAND}}" -E copy "{self.input.as_posix()}" "{generated.as_posix()}"
    DEPENDS "{self.input.as_posix()}" VERBATIM)
add_custom_target(provider-jar DEPENDS "{generated.as_posix()}")
set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_JAR={generated.as_posix()}")
set(QORE_QMOD_COMPILE_DEPENDS_Probe provider-jar "{generated.as_posix()}")
''')
        self.assertEqual({"Probe.qmod", "Other.qmod"}, set(self.build_all()))
        self.assertEqual("jar\n", generated.read_text())
        self.assertEqual({}, self.build_all())
        self.input.write_text("jar 2\n")
        self.touch(self.input)
        self.assertEqual({"Probe.qmod"}, set(self.build_all()))
        self.assertEqual("jar 2\n", generated.read_text())
        self.assertEqual({}, self.build_all())

    def test_same_tick_settings_edit_reconfigures(self):
        """Editing settings.cmake when the filesystem clock has not advanced past the configure timestamp still
        triggers reconfiguration and does not cause a spurious second build"""
        # Move the configured build tree forward so a plain write_text() lands at or before Makefile / build.ninja.
        self.shift(2_000_000_000)
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=same-tick")\n')
        self.assertEqual({
            "Probe.qmod": {"QMOD_ENV_TEST_ONE": "same-tick", "QORE_MODULE_DIR": "metadata-env"},
            "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"},
        }, self.build_all())
        self.assertEqual({}, self.build_all(), "nothing changed: nothing is compiled")

    def test_coarse_mtime_filesystem_reconfigures_and_rebuilds(self):
        """On a whole-second mtime filesystem (where a sub-second bump rounds back to the existing timestamp),
        touch() falls back to a representable step so settings edits still trigger reconfiguration and builds"""
        orig_utime = os.utime
        tick = 1_000_000_000

        def coarse_utime(path, *args, **kwargs):
            if "ns" in kwargs:
                kwargs["ns"] = tuple(t // tick * tick for t in kwargs["ns"])
            return orig_utime(path, *args, **kwargs)

        os.utime = coarse_utime
        self.addCleanup(setattr, os, "utime", orig_utime)
        self.shift(0)
        self.shift(2_000_000_000)
        build_file = self.build / ("build.ninja" if self.generator == "Ninja" else "Makefile")
        self.settings('set(QORE_QMOD_COMPILE_ENV_Probe "QMOD_ENV_TEST_ONE=coarse")\n')
        self.assertGreater((self.source / "settings.cmake").lstat().st_mtime_ns, build_file.lstat().st_mtime_ns)
        self.assertEqual({
            "Probe.qmod": {"QMOD_ENV_TEST_ONE": "coarse", "QORE_MODULE_DIR": "metadata-env"},
            "Other.qmod": {"QORE_MODULE_DIR": "metadata-env"},
        }, self.build_all())
        self.assertEqual({}, self.build_all(), "nothing changed: nothing is compiled")
        before = max(p.lstat().st_mtime_ns for p in [self.root, *self.root.rglob("*")])
        self.touch(self.input)
        self.assertGreater(self.input.lstat().st_mtime_ns, before)


class QmodCompileEnvNinjaTest(QmodCompileEnvTest):
    generator = "Ninja"


if __name__ == "__main__":
    unittest.main()
