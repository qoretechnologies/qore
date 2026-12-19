#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""The external module probe of qore-aot-probe.stamp runs only a qore of this build's install prefix.

cmake/QoreAotProbeInterpreter.cmake selects the qore at every configure: the install prefix's qore when its library
is of this version and has this configuration's module directories, never one from PATH, CMAKE_PREFIX_PATH,
CMAKE_PROGRAM_PATH or a cache of an earlier configure, and it runs the qore without inherited library search
variables.  The fixture project includes the module and records the stamp as the root CMakeLists.txt does; the fake
qore of each case logs every run, so a case can check that a competing qore was never run.
"""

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
VERSION = "3.0.0"

# a fake qore: "-l <module> -ne ..." prints the API version of <module> when <dir>/<module>.present exists, and the
# library query prints <dir>/version and <dir>/moduledir; every run is logged with whether LD_LIBRARY_PATH was set
FAKE_QORE = """#!/bin/sh
d=$(cd "$(dirname "$0")" && pwd)
ld="${LD_LIBRARY_PATH+x}${LD_PRELOAD+x}"
ld="$ld${DYLD_LIBRARY_PATH+x}${DYLD_FALLBACK_LIBRARY_PATH+x}${DYLD_INSERT_LIBRARIES+x}"
if [ -n "$ld" ]; then
    ld=set
else
    ld=unset
fi
printf 'run %s ld=%s\n' "$(printf '%s' "$*" | tr '\n' ' ')" "$ld" >> "$d/runs.log"
[ -f "$d/fail" ] && { echo "cannot start" >&2; exit 127; }
if [ "$1" = "-l" ]; then
    [ -f "$d/$2.present" ] || exit 2
    cat "$d/$2.present"
    exit 0
fi
cat "$d/version"; echo
cat "$d/moduledir"; echo
"""

FIXTURE = """cmake_minimum_required(VERSION 3.14)
project(probe_fixture NONE)
# the variables that a test gives the processes started by the configure; they are set here, after CMake started, as
# a variable such as DYLD_INSERT_LIBRARIES would change how the cmake process itself is loaded
if (FIXTURE_INHERITED_ENV AND NOT FIXTURE_INHERITED_VALUE)
    # an empty value would unset the variables, and the test would check nothing
    message(FATAL_ERROR "FIXTURE_INHERITED_VALUE is empty")
endif()
foreach (_name IN LISTS FIXTURE_INHERITED_ENV)
    set(ENV{{${{_name}}}} "${{FIXTURE_INHERITED_VALUE}}")
endforeach()
# the install directories that the module uses (GNUInstallDirs warns in a project without a language)
set(CMAKE_INSTALL_FULL_BINDIR "${{CMAKE_INSTALL_PREFIX}}/bin")
set(VERSION {version})
set(MODULE_VER_DIR ${{CMAKE_INSTALL_PREFIX}}/lib/qore-modules/${{VERSION}})
list(APPEND CMAKE_MODULE_PATH "{root}/cmake")
if (DEFINED FIXTURE_EXTERNAL_DIRS)
    set(external_dirs "${{FIXTURE_EXTERNAL_DIRS}}")
else()
    set(external_dirs "${{MODULE_VER_DIR}}")
endif()
# as in the root CMakeLists.txt
unset(_qore_exe CACHE)
include(QoreAotProbeInterpreter)
if (external_dirs)
    qore_aot_probe_interpreter(_qore_exe _qore_exe_origin)
else()
    set(_qore_exe "")
    set(_qore_exe_origin "none: the probe is disabled without external module directories")
endif()
message(STATUS "AOT external module probe: ${{_qore_exe_origin}}")
file(WRITE ${{CMAKE_BINARY_DIR}}/qore-aot-probe-origin.txt "${{_qore_exe_origin}}\\n")
# the probe of the root CMakeLists.txt, with the environment of its execute_process()
set(content "")
foreach(module xml uuid)
    if (NOT external_dirs)
        set(state disabled)
    elseif (NOT _qore_exe)
        set(state no-qore-yet)
    else()
        execute_process(
            COMMAND ${{CMAKE_COMMAND}} -E env ${{QORE_AOT_PROBE_ENV_UNSET}} QORE_MODULE_DIR=${{external_dirs}}
                QORE_MODULE_DIR_ONLY=1 "${{_qore_exe}}" -l ${{module}} -ne "printf(1);"
            RESULT_VARIABLE rc OUTPUT_VARIABLE state OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if (NOT rc EQUAL 0 OR "${{state}}" STREQUAL "")
            set(state missing)
        endif()
    endif()
    string(APPEND content "${{module}}=${{state}}\n")
endforeach()
file(WRITE ${{CMAKE_BINARY_DIR}}/qore-aot-probe.stamp.in "${{content}}")
configure_file(${{CMAKE_BINARY_DIR}}/qore-aot-probe.stamp.in ${{CMAKE_BINARY_DIR}}/qore-aot-probe.stamp COPYONLY)
"""


@unittest.skipIf(sys.platform == "win32", "the fake qore is a POSIX shell script")
class AotProbeInterpreterTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-aot-probe-")
        self.addCleanup(temporary.cleanup)
        # the real path: CMake resolves a relative path against the real path of its working directory (/private/var
        # on macOS)
        self.root = Path(temporary.name).resolve()
        self.source = self.root / "source"
        self.source.mkdir()
        (self.source / "CMakeLists.txt").write_text(FIXTURE.format(version=VERSION, root=ROOT.as_posix()))
        self.prefix = self.root / "prefix"
        self.build = self.root / "build"
        # a competing qore of the same version on PATH, in CMAKE_PREFIX_PATH and CMAKE_PROGRAM_PATH, which loads
        # every module: it must never run
        self.competing = self.fake_qore(self.root / "host" / "bin", VERSION, "/host/lib/qore-modules/" + VERSION)
        for module in ("xml", "uuid"):
            (self.competing.parent / f"{module}.present").write_text("9.9")

    def fake_qore(self, bindir, version, moduledir):
        bindir.mkdir(parents=True, exist_ok=True)
        qore = bindir / "qore"
        qore.write_text(FAKE_QORE)
        qore.chmod(0o755)
        (bindir / "version").write_text(version)
        (bindir / "moduledir").write_text(moduledir)
        return qore

    def prefix_qore(self, version=VERSION, moduledir=None):
        if moduledir is None:
            moduledir = self.module_ver_dir()
        return self.fake_qore(self.prefix / "bin", version, moduledir)

    def module_ver_dir(self):
        # the module directory of the fixture's configuration
        return f"{self.prefix}/lib/qore-modules/{VERSION}"

    def configure(self, *args, success=True, cwd=None):
        env = dict(os.environ)
        env["PATH"] = f"{self.competing.parent}{os.pathsep}{env.get('PATH', '')}"
        result = subprocess.run(
            [CMAKE, "-S", self.source, "-B", self.build, f"-DCMAKE_INSTALL_PREFIX={self.prefix}",
             f"-DCMAKE_PREFIX_PATH={self.competing.parent.parent}",
             f"-DCMAKE_PROGRAM_PATH={self.competing.parent}", *args],
            text=True, capture_output=True, timeout=120, env=env, cwd=cwd)
        output = result.stdout + result.stderr
        if success:
            self.assertEqual(0, result.returncode, output)
            self.assertNotRegex(output, r"(?im)\bwarning\b")
        else:
            self.assertNotEqual(0, result.returncode, output)
        return output

    def origin(self):
        return (self.build / "qore-aot-probe-origin.txt").read_text().strip()

    def stamp(self):
        return (self.build / "qore-aot-probe.stamp").read_text()

    def runs(self, qore):
        log = qore.parent / "runs.log"
        return log.read_text().splitlines() if log.exists() else []

    def cached_qore_exe(self):
        return re.search(r"^_qore_exe:", (self.build / "CMakeCache.txt").read_text(), re.M)

    def test_root_cmakelists_selects_the_probe_qore_with_the_module(self):
        text = (ROOT / "CMakeLists.txt").read_text()
        self.assertNotRegex(text, r"find_program\(\s*_qore_exe", "no search of PATH or a cache for the probe qore")
        self.assertIn("unset(_qore_exe CACHE)", text)
        self.assertRegex(text, r"if \(QORE_BUILD_EXTERNAL_MODULE_DIRS\)\s+"
                               r"qore_aot_probe_interpreter\(_qore_exe _qore_exe_origin\)")
        # the probe runs the selected qore without the inherited library search variables
        self.assertRegex(text, r"COMMAND \$\{CMAKE_COMMAND\} -E env \$\{QORE_AOT_PROBE_ENV_UNSET\} "
                               r"\$\{_qore_probe_env\}\s+"
                               r"\"\$\{_qore_exe\}\" -l \$\{_pm\}")

    def test_no_prefix_qore_never_runs_a_competing_qore(self):
        self.configure()
        self.assertRegex(self.origin(), r"^none: no qore in the install prefix yet")
        self.assertEqual("xml=no-qore-yet\nuuid=no-qore-yet\n", self.stamp())
        self.assertEqual([], self.runs(self.competing))

    def test_a_cached_competing_qore_of_an_earlier_configure_is_dropped(self):
        # a cache written by the find_program() of earlier versions
        self.configure(f"-D_qore_exe:FILEPATH={self.competing}")
        self.assertIsNone(self.cached_qore_exe(), "the cached path is removed")
        self.assertRegex(self.origin(), r"^none: no qore in the install prefix yet")
        self.assertEqual([], self.runs(self.competing))

    def test_the_staged_prefix_qore_is_used_on_the_next_configure(self):
        self.configure()
        self.assertEqual("xml=no-qore-yet\nuuid=no-qore-yet\n", self.stamp())
        staged = self.prefix_qore()
        (staged.parent / "xml.present").write_text("1.4")
        self.configure()
        self.assertEqual(f"install prefix: {staged} (version {VERSION}, {self.module_ver_dir()})", self.origin())
        self.assertEqual("xml=1.4\nuuid=missing\n", self.stamp())
        self.assertEqual([], self.runs(self.competing))
        self.assertIsNone(self.cached_qore_exe())

    def test_inherited_library_search_variables_are_not_passed_to_the_probe(self):
        staged = self.prefix_qore()
        names = ["LD_LIBRARY_PATH", "LD_PRELOAD", "DYLD_LIBRARY_PATH", "DYLD_FALLBACK_LIBRARY_PATH"]
        # dyld ends every process that it cannot insert a library into, so a directory is given only where dyld does
        # not run; on macOS the fake qore, a /bin/sh script, gets no DYLD_* variable anyway (System Integrity
        # Protection removes them for system executables), so the DYLD_* checks run on the other platforms
        if sys.platform != "darwin":
            names.append("DYLD_INSERT_LIBRARIES")
        self.configure(f"-DFIXTURE_INHERITED_ENV={';'.join(names)}",
                       f"-DFIXTURE_INHERITED_VALUE={self.competing.parent}")
        runs = self.runs(staged)
        self.assertEqual(3, len(runs), runs)  # the library query and one run per module
        for run in runs:
            self.assertTrue(run.endswith(" ld=unset"), run)

    def test_a_provider_that_appears_changes_the_stamp_and_an_unchanged_one_does_not(self):
        staged = self.prefix_qore()
        self.configure()
        self.assertEqual("xml=missing\nuuid=missing\n", self.stamp())
        stamp = self.build / "qore-aot-probe.stamp"
        first = stamp.stat().st_mtime_ns
        os.utime(stamp, ns=(first - 10**9, first - 10**9))
        settled = stamp.stat().st_mtime_ns
        self.configure()
        self.assertEqual(settled, stamp.stat().st_mtime_ns, "an unchanged probe leaves the stamp unwritten")
        (staged.parent / "uuid.present").write_text("1.2")
        self.configure()
        self.assertEqual("xml=missing\nuuid=1.2\n", self.stamp())
        self.assertNotEqual(settled, stamp.stat().st_mtime_ns)
        (staged.parent / "uuid.present").unlink()
        self.configure()
        self.assertEqual("xml=missing\nuuid=missing\n", self.stamp())

    def test_a_prefix_qore_of_another_version_is_not_used(self):
        staged = self.prefix_qore(version="2.9.0")
        self.configure()
        self.assertEqual(f"none: {staged} is version 2.9.0, not {VERSION}", self.origin())
        self.assertEqual("xml=no-qore-yet\nuuid=no-qore-yet\n", self.stamp())
        self.assertEqual(1, len(self.runs(staged)), "only the library query runs")
        self.assertEqual([], self.runs(self.competing))

    def test_a_prefix_qore_with_other_module_directories_is_not_used(self):
        self.configure()
        staged = self.prefix_qore(moduledir="/host/lib/qore-modules/" + VERSION)
        self.configure()
        self.assertEqual(f"none: {staged} uses the module directory /host/lib/qore-modules/{VERSION}, "
                         f"not {self.module_ver_dir()}", self.origin())
        self.assertEqual("xml=no-qore-yet\nuuid=no-qore-yet\n", self.stamp())

    def test_a_prefix_qore_that_does_not_run_is_not_used(self):
        staged = self.prefix_qore()
        (staged.parent / "fail").write_text("")
        self.configure()
        self.assertRegex(self.origin(), rf"^none: {re.escape(str(staged))} does not run \(127: cannot start\)$")
        self.assertEqual("xml=no-qore-yet\nuuid=no-qore-yet\n", self.stamp())

    def test_an_explicit_probe_qore_is_used_as_given(self):
        explicit = self.fake_qore(self.root / "explicit" / "bin", "1.0.0", "/elsewhere")
        (explicit.parent / "uuid.present").write_text("1.1")
        self.prefix_qore()
        self.configure(f"-DQORE_AOT_PROBE_QORE={explicit}")
        self.assertEqual(f"explicit: {explicit} (QORE_AOT_PROBE_QORE)", self.origin())
        self.assertEqual("xml=missing\nuuid=1.1\n", self.stamp())
        self.assertEqual(2, len(self.runs(explicit)), "no library query for an explicit qore")
        # clearing it on a later configure returns to the install prefix's qore
        self.configure("-DQORE_AOT_PROBE_QORE=")
        self.assertRegex(self.origin(), r"^install prefix: ")

    def test_a_relative_explicit_probe_qore_is_relative_to_the_directory_cmake_runs_in(self):
        explicit = self.fake_qore(self.root / "tools", "1.0.0", "/elsewhere")
        self.configure("-DQORE_AOT_PROBE_QORE=tools/qore", cwd=self.root)
        self.assertEqual(f"explicit: {explicit} (QORE_AOT_PROBE_QORE)", self.origin())

    def test_a_relative_explicit_probe_qore_of_a_cache_script_is_relative_to_the_build_directory(self):
        # an initial cache script sets the entry as written, without CMake's conversion of -D paths
        explicit = self.fake_qore(self.build / "tools", "1.0.0", "/elsewhere")
        script = self.root / "initial-cache.cmake"
        script.write_text('set(QORE_AOT_PROBE_QORE "tools/qore" CACHE FILEPATH "")\n')
        self.configure("-C", script)
        self.assertEqual(f"explicit: {explicit} (QORE_AOT_PROBE_QORE)", self.origin())

    def test_a_relative_typed_explicit_probe_qore_is_relative_to_the_build_directory(self):
        # a typed -D keeps the relative value as given
        explicit = self.fake_qore(self.build / "tools", "1.0.0", "/elsewhere")
        self.configure("-DQORE_AOT_PROBE_QORE:FILEPATH=tools/qore", cwd=self.root)
        self.assertEqual(f"explicit: {explicit} (QORE_AOT_PROBE_QORE)", self.origin())

    def test_a_missing_explicit_probe_qore_fails_the_configure(self):
        output = self.configure(f"-DQORE_AOT_PROBE_QORE={self.root / 'nowhere' / 'qore'}", success=False)
        self.assertRegex(" ".join(output.split()),
                         r"QORE_AOT_PROBE_QORE: \"[^\"]*nowhere/qore\" \([^)]*nowhere/qore\) is not a file")

    def test_a_cross_build_does_not_run_the_prefix_qore(self):
        staged = self.prefix_qore(moduledir="/not/queried")
        self.configure("-DCMAKE_SYSTEM_NAME=Generic")
        self.assertRegex(self.origin(), r"^none: a cross build cannot run the qore of its install prefix")
        self.assertEqual("xml=no-qore-yet\nuuid=no-qore-yet\n", self.stamp())
        self.assertEqual([], self.runs(staged))

    def test_without_external_module_directories_the_probe_is_disabled(self):
        staged = self.prefix_qore()
        self.configure("-DFIXTURE_EXTERNAL_DIRS=")
        self.assertEqual("xml=disabled\nuuid=disabled\n", self.stamp())
        self.assertEqual("none: the probe is disabled without external module directories", self.origin())
        self.assertEqual([], self.runs(staged), "no qore runs without external module directories")


if __name__ == "__main__":
    unittest.main()
