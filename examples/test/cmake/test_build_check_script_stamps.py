#!/usr/bin/env python3
"""Verify that run_tests.sh tells from the stamps of the build-time scripts whether a build has a change of a script
(qore#7902), with real CMake builds: with the Makefile generator, and with Ninja when it is installed.

run_tests.sh compares a script of cmake/ that a custom command depends on or runs (cmake -P) with a file that the
command writes whenever it runs.  The scripts that write their real output only when its content changes (so that
what depends on it is not built again for nothing) keep its time after a change that leaves the output as it was, so
the commands touch a stamp: a command with an output of its own makes the stamp its output and the real file its
byproduct (qore_generate_aot_link_config() in cmake/QoreAOTLinkConfig.cmake), so that the Makefile generators do not
run it again in every build; a target that runs its commands in every build touches a stamp after them
(qore_aot_runtime_identity_targets() in cmake/QoreMacrosIntern.cmake).

The project uses those functions of the Qore build from a copy of cmake/ in a git repository, with a stand-in qore
that names the commit for run_tests.sh, and a test that the runner runs as a shell script.  A change of a script that
leaves its output as it was is refused until a build has run the script, and accepted after it; the real output keeps
its time, and the next build does not run the command again.  Instead of waiting, a test moves every file of the test
back in time before it changes a script, which leaves their order unchanged.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import shlex
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "examples" / "test" / "runner"))
from test_build_match import git, write_script  # noqa: E402
from test_watchdog import end_session, session_processes  # noqa: E402

CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
RUN_TESTS = Path(os.environ.get("QORE_RUN_TESTS_SH", str(ROOT / "run_tests.sh"))).resolve()

PROJECT = '''cmake_minimum_required(VERSION 3.14)
project(BuildCheckScriptStamps NONE)
include("${CMAKE_SOURCE_DIR}/cmake/QoreMacrosIntern.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/QoreMacros.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/QoreAOTLinkConfig.cmake")
# a command with an output of its own whose script rewrites its real output only when its content changes
qore_generate_aot_link_config("${CMAKE_BINARY_DIR}/aot-link.conf" "base" "" "")
add_custom_target(link-config ALL)
add_dependencies(link-config qore-aot-link-config)
# a target that runs its scripts in every build
set(_manifest "${CMAKE_BINARY_DIR}/qcc-format-sources.txt")
set(_labels "${CMAKE_BINARY_DIR}/qcc-format-source-labels.txt")
qore_write_generated_source("${_manifest}" "${CMAKE_SOURCE_DIR}/codegen.cpp\\n")
qore_write_generated_source("${_labels}" "codegen.cpp\\n")
qore_aot_runtime_identity_targets(STAMP "${CMAKE_BINARY_DIR}/qcc-format.stamp" INPUT_LIST "${_manifest}"
    INPUT_LABELS "${_labels}" HEADER "${CMAKE_BINARY_DIR}/include/qore_aot_runtime_identity.h")
add_custom_target(identity ALL)
add_dependencies(identity qore-aot-runtime-identity)
'''

# the qore stand-in: names the commit for --version, and runs the test file it is given as a shell script
QORE = '''#!/bin/sh
if [ "$1" = --version ]; then
    echo "QORE stand-in"
    echo "  git hash: `cat "$(dirname "$0")/hash"`"
    exit 0
fi
for arg in "$@"; do
    case "$arg" in
        *.qtest) exec sh "$arg" ;;
    esac
done
exit 2
'''

# the qcc stand-in for the qmod source-check and optional-module-stamp rules: advertises module-sources check,
# creates missing .sources.stamp files without touching existing ones, writes <depfile>.optional so Build 2 exercises
# QoreOptionalModuleStamp.cmake's .optional.stamp.list update, and logs every compile outside the git tree
FAKE_QCC = r'''import sys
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
with open(Path(__file__).parent.parent / "qcc-compiles.log", "a") as log:
    log.write(output.name + "\n")
output.write_text("qmod\n")
depfile.write_text(f"{output}: \\\n    {source}\n")
Path(str(depfile) + ".optional").write_text("")
'''

QMOD_PROJECT = '''cmake_minimum_required(VERSION 3.14)
project(AlwaysRunScriptStamps NONE)
include("${CMAKE_SOURCE_DIR}/cmake/QoreMacrosIntern.cmake")
include("${CMAKE_SOURCE_DIR}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES ON)
set(QORE_QCC_EXECUTABLE "${CMAKE_SOURCE_DIR}/fake-qcc")
set(QORE_AOT_LINK_SOURCE_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_QM_METADATA_ENV "QORE_MODULE_DIR=metadata-env")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${target})
endforeach()
set(QCC_FORMAT_STAMP "${CMAKE_BINARY_DIR}/qcc-format.stamp")
set(_manifest "${CMAKE_BINARY_DIR}/qcc-format-sources.txt")
set(_labels "${CMAKE_BINARY_DIR}/qcc-format-source-labels.txt")
qore_write_generated_source("${_manifest}" "${CMAKE_SOURCE_DIR}/codegen.cpp\\n")
qore_write_generated_source("${_labels}" "codegen.cpp\\n")
qore_aot_runtime_identity_targets(STAMP "${QCC_FORMAT_STAMP}" INPUT_LIST "${_manifest}"
    INPUT_LABELS "${_labels}" HEADER "${CMAKE_BINARY_DIR}/include/qore_aot_runtime_identity.h")
qore_user_module("qlib/OptMod.qm")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
'''


def parse_ninja_custom_commands(text):
    """Returns a list of (outputs, command, restat) tuples for CUSTOM_COMMAND build statements in build.ninja"""
    lines = text.splitlines()
    joined = []
    i = 0
    while i < len(lines):
        line = lines[i]
        while (len(line) - len(line.rstrip("$"))) % 2 == 1 and i + 1 < len(lines):
            i += 1
            line = line[:-1] + lines[i].lstrip()
        joined.append(line)
        i += 1
    edges = []
    i = 0
    while i < len(joined):
        line = joined[i]
        if line.startswith("build ") and ": CUSTOM_COMMAND" in line:
            lhs = line[len("build "):line.index(": CUSTOM_COMMAND")]
            outputs = [tok for tok in lhs.split() if tok != "|"]
            command = ""
            restat = ""
            i += 1
            while i < len(joined) and (joined[i].startswith("  ") or joined[i] == ""):
                stripped = joined[i].strip()
                if stripped.startswith("COMMAND = "):
                    command = stripped[len("COMMAND = "):]
                elif stripped.startswith("restat = "):
                    restat = stripped[len("restat = "):]
                i += 1
            edges.append((outputs, command, restat))
            continue
        i += 1
    return edges


def make_writable(path):
    """Gives the owner write permission on path and on every file and directory below it (not symbolic links)"""
    for entry in [path, *path.rglob("*")]:
        if not entry.is_symlink():
            entry.chmod(entry.stat().st_mode | stat.S_IWUSR)


class BuildCheckScriptStampsTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        if not shutil.which("git"):
            self.skipTest("git is required")
        directory = tempfile.TemporaryDirectory(prefix="qore-script-stamps-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        self.tree = self.root / "tree"
        shutil.copytree(ROOT / "cmake", self.tree / "cmake")
        # the copy keeps the modes of a read-only source tree; the tests edit it
        make_writable(self.tree / "cmake")
        (self.tree / "CMakeLists.txt").write_text(PROJECT)
        (self.tree / "codegen.cpp").write_text("// a fingerprinted source\n")
        helpers = self.tree / "examples/test/docker_test"
        helpers.mkdir(parents=True)
        shutil.copy(ROOT / "examples/test/docker_test/ci-job-processes.sh", helpers)
        (self.tree / "examples/test/tests").mkdir(parents=True)
        (self.tree / "examples/test/tests/t.qtest").write_text("echo 'the test ran'\n")
        (self.tree / ".gitignore").write_text("/build/\n/cores/\n/tmp/\n/bin/\n")
        git(self.tree, "init", "-q")
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-q", "-m", "first")
        self.build = self.tree / "build"
        # sudo: fails, so that run_tests.sh does not set the core file name of a macOS machine with it
        self.bin = self.tree / "bin"
        write_script(self.bin / "sudo", "#!/bin/sh\nexit 1\n")
        (self.tree / "cores").mkdir()
        (self.tree / "tmp").mkdir()

    def generators(self):
        generators = []
        if shutil.which("make") or shutil.which("gmake"):
            generators.append("Unix Makefiles")
        if shutil.which("ninja"):
            generators.append("Ninja")
        if not generators:
            self.skipTest("make or ninja is required")
        return generators

    def run_cmake(self, *args):
        result = subprocess.run([CMAKE, *map(str, args)], capture_output=True, text=True, timeout=300)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def build_all(self):
        self.run_cmake("--build", self.build)

    def stand_in_qore(self):
        """The build's qore, libqore and qcc (which run_tests.sh takes before an installed one), which name the tree's
        commit"""
        (self.build / "hash").write_text(git(self.tree, "rev-parse", "HEAD") + "\n")
        write_script(self.build / "qore", QORE)
        write_script(self.build / "qcc", "#!/bin/sh\necho 'qcc stand-in'\n")
        (self.build / "libqore.so").touch()

    def age(self, seconds):
        """Moves the time of every file of the test back by the given number of seconds"""
        for path in [self.root, *self.root.rglob("*")]:
            info = path.lstat()
            os.utime(path, ns=(info.st_atime_ns - seconds * 1_000_000_000,
                               info.st_mtime_ns - seconds * 1_000_000_000), follow_symlinks=False)

    def edit(self, name):
        """Changes a script after time has passed since the last build, leaving what it writes as it was"""
        self.age(5)
        path = self.tree / "cmake" / name
        path.write_text(path.read_text() + "# a change that leaves the output as it was\n")

    def run_runner(self):
        env = {
            "CI": "1",
            "HOME": os.environ.get("HOME", str(self.tree)),
            "PATH": str(self.bin) + os.pathsep + os.environ.get("PATH", os.defpath),
            "TMPDIR": str(self.tree / "tmp"),
            "QORE_BINARY": str(self.build / "qore"),
            "LIBQORE_BINARY": str(self.build / "libqore.so"),
            "CORE_DIR": str(self.tree / "cores"),
            "QORE_TEST_DIRS": "tests",
        }
        process = subprocess.Popen(["sh", str(RUN_TESTS)], cwd=self.tree, env=env, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True, start_new_session=True)
        try:
            stdout, stderr = process.communicate(timeout=120)
        finally:
            end_session(process)
        self.assertEqual([], session_processes(process.pid), "a process of the run is left")
        return process.returncode, stdout + stderr

    def assert_runs(self):
        rc, output = self.run_runner()
        self.assertEqual(0, rc, output)
        self.assertIn("the test ran", output)
        self.assertNotIn("MISMATCH", output)

    def assert_refused(self, path):
        rc, output = self.run_runner()
        self.assertNotEqual(0, rc, output)
        self.assertNotIn("the test ran", output)
        self.assertIn("*** MISMATCH: the build does not match the tree", output)
        self.assertIn("    " + path + "\n", output)

    def mtimes(self, *names):
        return [(self.build / name).stat().st_mtime_ns for name in names]

    def run_generator(self, generator):
        self.run_cmake("-G", generator, "-S", self.tree, "-B", self.build)
        self.build_all()
        self.stand_in_qore()
        self.assert_runs()

        # the writer of the AOT link configuration: refused until a build has run it; the configuration keeps its
        # time, the stamp is newer, and the next build does not run the command again
        self.edit("QoreWriteAOTLinkConfig.cmake")
        config, stamp = "aot-link.conf", "aot-link.conf.stamp"
        config_time = self.mtimes(config)
        self.assert_refused("cmake/QoreWriteAOTLinkConfig.cmake")
        self.build_all()
        self.assert_runs()
        self.assertEqual(config_time, self.mtimes(config))
        stamp_time = self.mtimes(stamp)
        self.assertLess(*config_time, *stamp_time)
        self.build_all()
        self.assertEqual(stamp_time, self.mtimes(stamp))
        # a removed configuration is written again, although its stamp is newer than the inputs (the Makefile
        # generators have no rule for a byproduct: <target>-byproducts removes the stamp then)
        content = (self.build / config).read_text()
        (self.build / config).unlink()
        self.build_all()
        self.assertEqual(content, (self.build / config).read_text())
        self.assert_runs()

        # a script of the target that runs in every build (the issue's example): refused until a build has run it;
        # the identity header keeps its time
        self.edit("QoreWriteAOTRuntimeIdentity.cmake")
        header = "include/qore_aot_runtime_identity.h"
        header_time = self.mtimes(header)
        self.assert_refused("cmake/QoreWriteAOTRuntimeIdentity.cmake")
        self.build_all()
        self.assertEqual(header_time, self.mtimes(header))
        self.assert_runs()

        # a file that CMake reads: refused until a build has configured the build again, which leaves CMakeCache.txt
        # as it was (CMake writes it only when the cache changes) and writes the generator's files
        self.age(5)
        cache_time = self.mtimes("CMakeCache.txt")
        path = self.tree / "CMakeLists.txt"
        path.write_text(path.read_text() + "# a change that leaves the configuration as it was\n")
        self.assert_refused("CMakeLists.txt")
        self.build_all()
        self.assertEqual(cache_time, self.mtimes("CMakeCache.txt"))
        self.assert_runs()

    def test_a_script_change_is_accepted_once_a_build_ran_the_script(self):
        for generator in self.generators():
            with self.subTest(generator=generator):
                if self.build.exists():
                    shutil.rmtree(self.build)
                git(self.tree, "checkout", "-q", "--", "cmake", "CMakeLists.txt")
                self.run_generator(generator)

    def cmake_version(self):
        out = self.run_cmake("--version")
        match = re.search(r"cmake version (\d+)\.(\d+)", out)
        self.assertIsNotNone(match, out)
        return int(match.group(1)), int(match.group(2))

    def test_always_run_script_stamps_preserve_ninja_restat(self):
        """Always-run script targets touch their #7902 stamps in COMMAND without listing them (or internal
        sidecar state rewritten on unchanged builds) in BYPRODUCTS, so Ninja implementations with per-edge
        restat (such as Alpine's samurai) do not treat them as updating sibling conditional outputs, while
        run_tests.sh still detects script edits (qore#9394)"""
        (self.tree / "qlib").mkdir(exist_ok=True)
        (self.tree / "qlib" / "OptMod.qm").write_text("%modern\n%try-module xml\n")
        (self.tree / "fake-qcc.py").write_text(FAKE_QCC)
        write_script(self.tree / "fake-qcc",
                     f'#!/bin/sh\nexec {shlex.quote(sys.executable)} '
                     f'{shlex.quote(str(self.tree / "fake-qcc.py"))} "$@"\n')
        (self.tree / "CMakeLists.txt").write_text(QMOD_PROJECT)
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-q", "-m", "qmod rules")
        log_path = self.root / "qcc-compiles.log"
        has_source_check = self.cmake_version() >= (3, 19)
        for generator in self.generators():
            with self.subTest(generator=generator):
                if self.build.exists():
                    shutil.rmtree(self.build)
                if log_path.exists():
                    log_path.unlink()
                git(self.tree, "checkout", "-q", "--", "cmake", "CMakeLists.txt")
                self.run_cmake("-G", generator, "-S", self.tree, "-B", self.build)

                if generator == "Ninja":
                    edges = parse_ninja_custom_commands((self.build / "build.ninja").read_text())

                    def edge_for(target_output):
                        matches = [e for e in edges if target_output in e[0]]
                        self.assertEqual(1, len(matches), f"expected one CUSTOM_COMMAND edge for {target_output}")
                        return matches[0]

                    outputs, command, restat = edge_for("CMakeFiles/qcc-format-version")
                    self.assertEqual("1", restat)
                    self.assertFalse(any(o.endswith("CMakeFiles/qcc-format-version.stamp") for o in outputs), outputs)
                    self.assertIn("qcc-format-version.stamp", command)

                    if has_source_check:
                        outputs, command, restat = edge_for("CMakeFiles/qore-qmod-source-check")
                        self.assertEqual("1", restat)
                        self.assertFalse(any(o.endswith("CMakeFiles/qore-qmod-source-check.stamp") for o in outputs),
                                         outputs)
                        self.assertIn("qore-qmod-source-check.stamp", command)

                    outputs, command, restat = edge_for("CMakeFiles/OptMod-qmod-optional-check")
                    self.assertEqual("1", restat)
                    self.assertTrue(any(o.endswith("qlib-qmod/OptMod.qmod.optional.stamp") for o in outputs), outputs)
                    self.assertFalse(any(o.endswith("qlib-qmod/OptMod.qmod.optional.stamp.list") for o in outputs),
                                     outputs)
                    self.assertFalse(any(o.endswith("qlib-qmod/OptMod.qmod.optional.ran") for o in outputs), outputs)
                    self.assertIn("OptMod.qmod.optional.ran", command)
                    self.assertEqual([], [e for e in edges
                                          if any(o.endswith("OptMod.qmod.optional.check") for o in e[0])],
                                     "no separate SYMBOLIC optional.check edge without restat")

                self.build_all()
                self.assertEqual(["OptMod.qmod", "OptMod.without-xml.qmod"],
                                 log_path.read_text().splitlines())
                list_file = self.build / "qlib-qmod" / "OptMod.qmod.optional.stamp.list"
                list_before = list_file.read_text()
                self.stand_in_qore()
                self.assert_runs()

                # an unchanged build updates .optional.stamp.list once <qmod>.d.optional exists, and must
                # recompile neither the module nor its variant
                self.build_all()
                self.assertNotEqual(list_before, list_file.read_text(),
                                    "Build 2 should record the new <qmod>.d.optional digest in .optional.stamp.list")
                self.assertEqual(["OptMod.qmod", "OptMod.without-xml.qmod"],
                                 log_path.read_text().splitlines())

                # run_tests.sh (#7902) still detects edits to the scripts whose touched stamps are not BYPRODUCTS
                scripts = ["QoreOptionalModuleStamp.cmake"]
                if has_source_check:
                    scripts.insert(0, "QoreQmodSourceCheck.cmake")
                for script in scripts:
                    self.edit(script)
                    self.assert_refused("cmake/" + script)
                    self.build_all()
                    self.assert_runs()
                    self.assertEqual(["OptMod.qmod", "OptMod.without-xml.qmod"],
                                     log_path.read_text().splitlines(),
                                     f"re-running {script} with unchanged outputs must not recompile qmods")

    def test_builtin_api_identity_stamp_is_not_a_byproduct(self):
        """CMakeLists.txt's qore-builtin-api-identity target touches its #7902 stamp without listing it in
        BYPRODUCTS alongside the conditional identity header (qore#9394)"""
        cmake_lists = (ROOT / "CMakeLists.txt").read_text()
        start = re.search(r"add_custom_target\(\s*qore-builtin-api-identity\b", cmake_lists)
        self.assertIsNotNone(start, "qore-builtin-api-identity target not found in CMakeLists.txt")
        depth = 0
        end = None
        for idx in range(start.start(), len(cmake_lists)):
            ch = cmake_lists[idx]
            if ch == "(":
                depth += 1
            elif ch == ")":
                depth -= 1
                if depth == 0:
                    end = idx
                    break
        self.assertIsNotNone(end, "unclosed add_custom_target(qore-builtin-api-identity ...)")
        body = cmake_lists[start.end():end]
        self.assertRegex(body, r"COMMAND\s+\$\{CMAKE_COMMAND\}\s+-E\s+touch\s+.*qore-builtin-api-identity\.stamp")
        byproducts = re.search(r"BYPRODUCTS\s+(.*?)(?:\n\s*(?:COMMAND|COMMENT|DEPENDS|WORKING_DIRECTORY|VERBATIM)\b|\Z)",
                               body, re.S)
        self.assertIsNotNone(byproducts, "qore-builtin-api-identity target must declare BYPRODUCTS")
        self.assertIn("${QORE_BUILTIN_API_IDENTITY_HEADER}", byproducts.group(1))
        self.assertNotIn("qore-builtin-api-identity.stamp", byproducts.group(1))

    def test_optional_check_waits_for_producers_and_recovers_missing_stamps(self):
        """<name>-qmod-optional-check must wait for binary module producers (including late ones),
        required user module producers, and QORE_QMOD_COMPILE_DEPENDS targets so a parallel build
        that materializes a previously absent optional candidate recompiles on the first build
        and settles to a no-op on the second, while missing stamps recover cleanly (qore#9394)"""
        (self.tree / "qlib").mkdir(exist_ok=True)
        (self.tree / "qlib" / "DepMod.qm").write_text("%modern\n")
        (self.tree / "qlib" / "OptMod.qm").write_text("%modern\n%requires DepMod\n%try-module xml\n")
        (self.tree / "fake-qcc.py").write_text(FAKE_QCC)
        write_script(self.tree / "fake-qcc",
                     f'#!/bin/sh\nexec {shlex.quote(sys.executable)} '
                     f'{shlex.quote(str(self.tree / "fake-qcc.py"))} "$@"\n')
        provider_script = self.tree / "provider.cmake"
        provider_script.write_text("# empty initially\n")
        extra_dep_script = self.tree / "extra-dep.cmake"
        extra_dep_script.write_text("# empty initially\n")
        project = QMOD_PROJECT.replace(
            'qore_user_module("qlib/OptMod.qm")',
            'add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/provider.stamp"\n'
            '    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/provider.cmake"\n'
            '    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/provider.stamp"\n'
            '    DEPENDS "${CMAKE_SOURCE_DIR}/provider.cmake" VERBATIM)\n'
            'add_custom_target(provider DEPENDS "${CMAKE_BINARY_DIR}/provider.stamp")\n'
            'add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/extra_dep.stamp"\n'
            '    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/extra-dep.cmake"\n'
            '    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/extra_dep.stamp"\n'
            '    DEPENDS "${CMAKE_SOURCE_DIR}/extra-dep.cmake" VERBATIM)\n'
            'add_custom_target(extra_dep DEPENDS "${CMAKE_BINARY_DIR}/extra_dep.stamp")\n'
            'set(QORE_AOT_BINARY_MODULE_TARGETS provider)\n'
            'set(QORE_QMOD_COMPILE_DEPENDS_OptMod extra_dep)\n'
            'qore_user_module("qlib/DepMod.qm")\n'
            'qore_user_module("qlib/OptMod.qm")\n'
            'add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/late_provider.stamp"\n'
            '    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/late_provider.stamp" VERBATIM)\n'
            'add_custom_target(late_provider DEPENDS "${CMAKE_BINARY_DIR}/late_provider.stamp")\n'
            'list(APPEND QORE_AOT_BINARY_MODULE_TARGETS late_provider)',
        )
        (self.tree / "CMakeLists.txt").write_text(project)
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-q", "-m", "optional producer ordering")
        log_path = self.root / "qcc-compiles.log"

        for generator in self.generators():
            with self.subTest(generator=generator):
                if self.build.exists():
                    shutil.rmtree(self.build)
                if log_path.exists():
                    log_path.unlink()
                provider_script.write_text("# empty initially\n")
                self.run_cmake("-G", generator, "-S", self.tree, "-B", self.build)

                if generator == "Ninja":
                    ninja_text = (self.build / "build.ninja").read_text()
                    opt_edge = re.search(
                        r"(?m)^build [^\n]*CMakeFiles/OptMod-qmod-optional-check[^\n]*: CUSTOM_COMMAND[^\n]*$",
                        ninja_text,
                    )
                    self.assertIsNotNone(opt_edge, "OptMod-qmod-optional-check edge missing from build.ninja")
                    edge_line = opt_edge.group(0)
                    self.assertIn("||", edge_line, edge_line)
                    order_only = set(edge_line.split("||", 1)[1].split())
                    for producer in ("provider", "late_provider", "extra_dep", "DepMod-qmod-main"):
                        self.assertIn(producer, order_only,
                                      f"OptMod-qmod-optional-check must wait for {producer}: {edge_line}")

                def build_opt_main():
                    self.run_cmake("--build", self.build, "--target", "OptMod-qmod-main", "-j", "6")

                def opt_compiles():
                    return [line for line in log_path.read_text().splitlines() if line == "OptMod.qmod"]

                build_opt_main()
                self.assertEqual(1, len(opt_compiles()))

                provider_so = self.build / "provider.so"
                opt_dep = self.build / "qlib-qmod" / "OptMod.qmod.d.optional"
                opt_dep.write_text(f"{provider_so}\n")
                build_opt_main()
                self.assertEqual(1, len(opt_compiles()), "settling missing candidate must not recompile")

                # Producer sleeps 0.4s before writing provider.so; parallel -j6 build must still run
                # OptMod-qmod-optional-check AFTER provider finishes, recompiling on Build 1 and settling on Build 2
                provider_script.write_text(
                    f'execute_process(COMMAND "{sys.executable}" -c "import time; time.sleep(0.4)")\n'
                    f'file(WRITE "{provider_so}" "so")\n'
                )
                build_opt_main()
                self.assertTrue(provider_so.exists())
                self.assertEqual(2, len(opt_compiles()),
                                 "OptMod.qmod must recompile on first build when producer creates candidate")
                build_opt_main()
                self.assertEqual(2, len(opt_compiles()),
                                 "second build after candidate appears must be a stable no-op")

                # Missing .optional.ran and .optional.stamp.list recover without recompilation
                ran_stamp = self.build / "qlib-qmod" / "OptMod.qmod.optional.ran"
                list_stamp = self.build / "qlib-qmod" / "OptMod.qmod.optional.stamp.list"
                opt_stamp = self.build / "qlib-qmod" / "OptMod.qmod.optional.stamp"
                ran_stamp.unlink()
                list_stamp.unlink()
                build_opt_main()
                self.assertTrue(ran_stamp.is_file())
                self.assertTrue(list_stamp.is_file())
                self.assertEqual(2, len(opt_compiles()),
                                 "restoring deleted .optional.ran / .optional.stamp.list must not recompile")

                # Missing .optional.stamp triggers one recompile and then settles to a no-op
                opt_stamp.unlink()
                build_opt_main()
                self.assertTrue(opt_stamp.is_file())
                self.assertEqual(3, len(opt_compiles()),
                                 "restoring deleted .optional.stamp must recompile OptMod.qmod once")
                build_opt_main()
                self.assertEqual(3, len(opt_compiles()),
                                 "build after .optional.stamp recovery must settle to a no-op")

    def test_optional_check_waits_for_late_and_genex_compile_depends(self):
        """<name>-qmod-optional-check evaluates QORE_QMOD_COMPILE_DEPENDS[_<name>] at generation
        time so targets declared after qore_user_module() and generator-expression targets
        ($<1:producer>) still precede the optional probe on both Make and Ninja (qore#9394)"""
        (self.tree / "qlib").mkdir(exist_ok=True)
        (self.tree / "qlib" / "OptMod.qm").write_text("%modern\n%try-module xml\n")
        (self.tree / "fake-qcc.py").write_text(FAKE_QCC)
        write_script(self.tree / "fake-qcc",
                     f'#!/bin/sh\nexec {shlex.quote(sys.executable)} '
                     f'{shlex.quote(str(self.tree / "fake-qcc.py"))} "$@"\n')
        produce_script = self.tree / "produce.cmake"
        produce_script.write_text("# empty initially\n")
        producer_def = (
            'add_custom_command(OUTPUT "${CMAKE_BINARY_DIR}/built.stamp"\n'
            '    COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_SOURCE_DIR}/produce.cmake"\n'
            '    COMMAND "${CMAKE_COMMAND}" -E touch "${CMAKE_BINARY_DIR}/built.stamp"\n'
            '    DEPENDS "${CMAKE_SOURCE_DIR}/produce.cmake" VERBATIM)\n'
            'add_custom_target(producer DEPENDS "${CMAKE_BINARY_DIR}/built.stamp")\n'
        )
        cases = (
            ("late",
             'set(QORE_QMOD_COMPILE_DEPENDS_OptMod producer)\n'
             'qore_user_module("qlib/OptMod.qm")\n' + producer_def),
            ("genex",
             producer_def
             + 'set(QORE_QMOD_COMPILE_DEPENDS_OptMod "$<1:producer>")\n'
             'qore_user_module("qlib/OptMod.qm")\n'),
        )
        log_path = self.root / "qcc-compiles.log"
        for mode, snippet in cases:
            (self.tree / "CMakeLists.txt").write_text(
                QMOD_PROJECT.replace('qore_user_module("qlib/OptMod.qm")', snippet)
            )
            for generator in self.generators():
                with self.subTest(mode=mode, generator=generator):
                    if self.build.exists():
                        shutil.rmtree(self.build)
                    if log_path.exists():
                        log_path.unlink()
                    produce_script.write_text("# empty initially\n")
                    self.run_cmake("-G", generator, "-S", self.tree, "-B", self.build)

                    if generator == "Ninja":
                        ninja_text = (self.build / "build.ninja").read_text()
                        opt_edge = re.search(
                            r"(?m)^build [^\n]*CMakeFiles/OptMod-qmod-optional-check[^\n]*: CUSTOM_COMMAND[^\n]*$",
                            ninja_text,
                        )
                        self.assertIsNotNone(opt_edge, "OptMod-qmod-optional-check edge missing from build.ninja")
                        rhs = opt_edge.group(0).split(": CUSTOM_COMMAND", 1)[1]
                        self.assertIn("producer", rhs.split(),
                                      f"OptMod-qmod-optional-check must depend on producer ({mode}): {opt_edge.group(0)}")

                    def build_opt_main():
                        self.run_cmake("--build", self.build, "--target", "OptMod-qmod-main", "-j", "6")

                    def opt_count():
                        return len([line for line in log_path.read_text().splitlines() if line == "OptMod.qmod"])

                    counts = []
                    build_opt_main()
                    counts.append(opt_count())

                    provider_so = self.build / "provider.so"
                    (self.build / "qlib-qmod" / "OptMod.qmod.d.optional").write_text(f"{provider_so}\n")
                    build_opt_main()
                    counts.append(opt_count())

                    produce_script.write_text(
                        f'execute_process(COMMAND "{sys.executable}" -c "import time; time.sleep(0.5)")\n'
                        f'file(WRITE "{provider_so}" "so")\n'
                    )
                    build_opt_main()
                    self.assertTrue(provider_so.exists())
                    counts.append(opt_count())

                    build_opt_main()
                    counts.append(opt_count())
                    self.assertEqual([1, 1, 2, 2], counts, f"unexpected compile counts for {mode} on {generator}")


if __name__ == "__main__":
    unittest.main()
