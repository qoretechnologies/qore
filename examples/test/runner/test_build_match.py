#!/usr/bin/env python3
"""run_tests.sh refuses to run the tests of a tree with a build made from other sources (#6897)

Each case makes a git repository with a few files of each kind (libqore's sources in lib/, a module in qlib/, a test
in examples/test/) and a stand-in build in build/: a qore script that names the commit in build/hash for --version and
runs a test file as a shell script, a libqore, a qcc, and the CMakeCache.txt of a build configured from the tree.  The
times of the files are set explicitly (a file changed after the build is newer than it), so no case waits for the
clock.  The runner tested is QORE_RUN_TESTS_SH if set (to show that a case fails with an older run_tests.sh), else the
one in this tree.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import tempfile
import threading
import sys
import textwrap
import unittest


ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_watchdog import end_session, session_processes  # noqa: E402
RUN_TESTS = Path(os.environ.get("QORE_RUN_TESTS_SH", str(ROOT / "run_tests.sh"))).resolve()

# the time of the build's files, and of the sources made before it
BUILD_TIME = 2000000000
SOURCE_TIME = BUILD_TIME - 1000
# the time of a file changed after the build
LATER = BUILD_TIME + 1000

OTHER_COMMIT = "1234567890abcdef" * 2 + "12345678"


def git(cwd, *args):
    return subprocess.run(["git", "-c", "user.name=Qore runner test", "-c", "user.email=runner-test@invalid",
                           "-c", "init.defaultBranch=main", *args], cwd=cwd, check=True, capture_output=True,
                          text=True).stdout.strip()


def make_escape(path):
    """The given path escaped as CMake's Makefile generators escape it in a rule"""
    return (str(path).replace("\\", "\\\\").replace("$", "$$").replace(" ", "\\ ").replace("#", "\\#")
            .replace("=", "$(EQUALS)"))


def ninja_escape(path):
    """The given path escaped as Ninja escapes it in a build statement"""
    return str(path).replace("$", "$$").replace(" ", "$ ").replace(":", "$:")


def shell_quote(path):
    """The given path in double quotes, as CMake quotes an argument of a VERBATIM command for the shell"""
    return '"%s"' % str(path).replace("\\", "\\\\").replace('"', '\\"').replace("$", "\\$").replace("`", "\\`")


def write_script(path, source):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(textwrap.dedent(source))
    path.chmod(0o755)
    return path


def stand_in_build(build, source_dir, commit):
    """Makes a stand-in build in the given directory, configured from source_dir, that names the given commit"""
    build.mkdir(parents=True, exist_ok=True)
    (build / "hash").write_text(commit + "\n")
    # qore: names the commit for --version: that of the libqore it loads, the first in LD_LIBRARY_PATH that has one, or
    # else the one next to it, as a qore linked with libqore finds it; with a version latch, it waits for it first (a
    # libqore that hangs in its initialization).  It runs the test file it is given as a shell script.
    write_script(build / "qore", """\
        #!/bin/sh
        if [ "$1" = --version ]; then
            if [ -n "$VERSION_LATCH" ]; then
                read -r line < "$VERSION_LATCH"
            fi
            lib=$(dirname "$0")
            for dir in `echo "$LD_LIBRARY_PATH" | tr : ' '`; do
                if [ -f "$dir/libqore.so" ] && [ -f "$dir/hash" ]; then
                    lib=$dir
                    break
                fi
            done
            echo "QORE stand-in"
            echo "  git hash: `cat "$lib/hash"`"
            exit 0
        fi
        for arg in "$@"; do
            case "$arg" in
                *.qtest) exec sh "$arg" ;;
            esac
        done
        exit 2
        """)
    write_script(build / "qcc", """\
        #!/bin/sh
        echo "qcc stand-in"
        """)
    (build / "libqore.so").touch()
    (build / "CMakeCache.txt").write_text("CMAKE_HOME_DIRECTORY:INTERNAL=%s\nCMAKE_GENERATOR:INTERNAL=Unix Makefiles\n"
                                          % source_dir)
    (build / "qlib-qmod").mkdir(exist_ok=True)
    set_times(build, BUILD_TIME)


def set_times(path, when):
    """Sets the times of the file, or of the directory and everything in it, except .git"""
    path = Path(path)
    if path.is_dir():
        for directory, dirs, files in os.walk(path):
            dirs[:] = [d for d in dirs if d != ".git"]
            for name in files:
                full = os.path.join(directory, name)
                if not os.path.islink(full):
                    os.utime(full, (when, when))
            os.utime(directory, (when, when))
    else:
        os.utime(path, (when, when))


class BuildMatchFixture(unittest.TestCase):
    """A git repository with a stand-in build (see the module's comment), and the helpers of the cases"""

    TREE_NAME = "tree"

    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix="qore-runner-build-match-")
        self.base = Path(self.directory.name)
        self.tree = self.base / self.TREE_NAME
        self.tree.mkdir()
        # run_tests.sh reads its helpers from the tree it runs in
        helpers = self.tree / "examples/test/docker_test"
        helpers.mkdir(parents=True)
        (helpers / "ci-job-processes.sh").write_text(
            (ROOT / "examples/test/docker_test/ci-job-processes.sh").read_text())
        (self.tree / "lib").mkdir()
        (self.tree / "lib/a.cpp").write_text("int a;\n")
        (self.tree / "lib/b.cpp").write_text("int b;\n")
        (self.tree / "qlib").mkdir()
        (self.tree / "qlib/Mod.qm").write_text("# module\n")
        (self.tree / "qlib/Src.qm").write_text("# module loaded from its source\n")
        (self.tree / "examples/test/tests").mkdir(parents=True)
        self.test = self.tree / "examples/test/tests/t.qtest"
        self.test.write_text("echo 'the test ran'\n")
        (self.tree / ".gitignore").write_text("/build/\n/cores/\n/tmp/\n/bin/\n")
        git(self.tree, "init", "-q")
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-q", "-m", "first")
        self.commit = git(self.tree, "rev-parse", "HEAD")
        set_times(self.tree, SOURCE_TIME)
        self.build = self.tree / "build"
        stand_in_build(self.build, self.tree, self.commit)
        # the build's qmod of Mod
        (self.build / "qlib-qmod/Mod.qmod").touch()
        os.utime(self.build / "qlib-qmod/Mod.qmod", (BUILD_TIME, BUILD_TIME))
        self.bin = self.tree / "bin"
        # sudo: fails; with CI set, run_tests.sh sets the core file name of a macOS machine with "sudo -n" where sudo
        # needs no password, which must not happen here
        write_script(self.bin / "sudo", """\
            #!/bin/sh
            exit 1
            """)
        (self.tree / "cores").mkdir()
        (self.tree / "tmp").mkdir()

    def tearDown(self):
        self.directory.cleanup()

    def depfile(self, obj, *sources):
        """Writes the object file of libqore at the given path (relative to CMakeFiles/libqore.dir) and the depfile that
        the compiler wrote next to it, which names the given sources of lib/ (and a header of the system)"""
        path = self.build / "CMakeFiles/libqore.dir" / obj
        path.parent.mkdir(parents=True, exist_ok=True)
        path.touch()
        os.utime(path, (BUILD_TIME, BUILD_TIME))
        # as make's depfiles escape them: a space, "#" and "$"
        names = ["%s/%s" % (self.tree, source) for source in sources]
        names = [n.replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$") for n in names]
        (path.parent / (path.name + ".d")).write_text("CMakeFiles/libqore.dir/%s: \\\n %s \\\n /usr/include/stdio.h\n"
                                                    % (obj, " \\\n ".join(names)))

    def cmake_files(self):
        """Adds cmake/Foo.cmake, which CMake reads, and cmake/record.txt, which only a tool reads (as
        cmake/module-api-headers.txt), both changed after the build (issue #7900)"""
        (self.tree / "cmake").mkdir(exist_ok=True)
        for name in ("Foo.cmake", "record.txt"):
            (self.tree / "cmake" / name).write_text("# changed\n")
            os.utime(self.tree / "cmake" / name, (LATER, LATER))
            git(self.tree, "add", "cmake/" + name)

    def makefile_inputs(self, *paths, top=True, build=None, targets=()):
        """Writes CMakeFiles/Makefile.cmake as CMake's Makefile generators write it, with the tree's CMakeLists.txt
        (unless top is False) and the given files in its CMAKE_MAKEFILE_DEPENDS list: a path that is not absolute is
        relative to the build directory; and with the DependInfo.cmake of the given targets' directories (such as
        "sub/CMakeFiles/gen.dir") in its CMAKE_DEPEND_INFO_FILES list"""
        build = build or self.build
        lines = ["# CMAKE generated file: DO NOT EDIT!", "", "set(CMAKE_DEPENDS_GENERATOR \"Unix Makefiles\")", "",
                 "set(CMAKE_MAKEFILE_DEPENDS", '  "CMakeCache.txt"']
        if top:
            lines.append('  "%s"' % (self.tree / "CMakeLists.txt"))
        lines += ['  "%s"' % path for path in paths]
        lines += ["  )", "", "set(CMAKE_MAKEFILE_OUTPUTS", '  "Makefile"', "  )", ""]
        if targets:
            lines += ["# Dependency information for all targets:", "set(CMAKE_DEPEND_INFO_FILES"]
            lines += ['  "%s/DependInfo.cmake"' % target for target in targets]
            lines += ["  )", ""]
        path = build / "CMakeFiles/Makefile.cmake"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("\n".join(lines))
        os.utime(path, (BUILD_TIME, BUILD_TIME))

    def ninja_inputs(self, *paths, top=True, wrap=False, statements=()):
        """Configures the build with Ninja and writes build.ninja with the tree's CMakeLists.txt (unless top is False)
        and the given files as the inputs of its RERUN_CMAKE statement, escaped as Ninja escapes them: on one line, as
        CMake writes it, or with wrap, one per line, each continued after a "$" at the end of the line before; the
        given statements of the targets (with their variables) come before it, as CMake writes them"""
        if top:
            paths = (self.tree / "CMakeLists.txt",) + paths
        (self.build / "CMakeCache.txt").write_text("CMAKE_HOME_DIRECTORY:INTERNAL=%s\nCMAKE_GENERATOR:INTERNAL=Ninja\n"
                                                  % self.tree)
        os.utime(self.build / "CMakeCache.txt", (BUILD_TIME, BUILD_TIME))
        escaped = [ninja_escape(p) for p in paths]
        build = ninja_escape(self.build)
        text = ("# CMAKE generated file: DO NOT EDIT!\n\n"
                "cmake_ninja_workdir = %s/\n\n"
                "build cmake_object_order_depends_target_x: phony || CMakeFiles/x.dir\n\n"
                "%s"
                "build build.ninja %s/build.ninja: RERUN_CMAKE | %s\n"
                "  pool = console\n\n"
                "build cmake.verify_globs: VERIFY_GLOBS | CMakeFiles/VerifyGlobs.cmake\n"
                % (build, "".join(statement + "\n\n" for statement in statements), build,
                   (" $\n    " if wrap else " ").join(escaped)))
        (self.build / "build.ninja").write_text(text)
        os.utime(self.build / "build.ninja", (BUILD_TIME, BUILD_TIME))

    def command_scripts(self, *names):
        """Adds the given files of cmake/, changed after the build, which CMake did not read when it configured the
        build: scripts that the build runs (issue #7902)"""
        (self.tree / "cmake").mkdir(exist_ok=True)
        for name in names:
            path = self.tree / "cmake" / name
            path.write_text("# changed\n")
            os.utime(path, (LATER, LATER))
            git(self.tree, "add", "cmake/" + name)

    def command_outputs(self, *paths, when=BUILD_TIME):
        """Writes the given outputs of custom commands (relative to the build directory, or absolute) with the given
        time"""
        for path in paths:
            path = self.build / path
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("output\n")
            os.utime(path, (when, when))

    def build_make(self, target, rules, recipe=""):
        """Writes the build.make of the given target's directory (such as "sub/CMakeFiles/gen.dir") as CMake's Makefile
        generators write it: a rule for each (output, dependency) pair of rules, escaped as make escapes them (one
        dependency per line, "<output>:" for a dependency that is None, the commands after the last rule of an output),
        with the given command line or lines (a list), and the target's own rules"""
        directory, name = target.rsplit("/", 1)
        name = name[:-len(".dir")]
        lines = ["# CMAKE generated file: DO NOT EDIT!", "", ".DELETE_ON_ERROR:", "% : %,v", "",
                 "$(VERBOSE).SILENT:", "", "SHELL = /bin/sh", "EQUALS = =", "",
                 'CMAKE_SOURCE_DIR = "%s"' % str(self.tree).replace("$", "\\$$"), "",
                 "include %s/progress.make" % target, ""]
        outputs = []
        for output, dependency in rules:
            if output not in outputs:
                outputs.append(output)
                lines.append("%s/%s: %s" % (directory, name, make_escape(output)))
            if dependency is None:
                lines.append("%s:" % make_escape(output))
            else:
                lines.append("%s: %s" % (make_escape(output), make_escape(dependency)))
        recipes = recipe if isinstance(recipe, list) else [recipe]
        lines += ["\t@$(CMAKE_COMMAND) -E cmake_echo_color --blue \"Generating\""] + ["\t" + r for r in recipes]
        lines += ["", "%s: %s/build.make" % (name, target), ".PHONY : %s" % name, ""]
        path = self.build / target / "build.make"
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("\n".join(lines))
        os.utime(path, (BUILD_TIME, BUILD_TIME))

    def loader_follows_links(self):
        """Makes the CMakeCache.txt next to the build's libqore name another source tree: the module loader then
        follows every link of this tree's qlib (qore#7030), and the check checks every one"""
        (self.build / "CMakeCache.txt").write_text("CMAKE_HOME_DIRECTORY:INTERNAL=%s\n"
                                                  "CMAKE_GENERATOR:INTERNAL=Unix Makefiles\n" % (self.base / "elsewhere"))
        os.utime(self.build / "CMakeCache.txt", (BUILD_TIME, BUILD_TIME))

    def runner_env(self, tree=None, build=None, **variables):
        tree = tree or self.tree
        build = build or self.build
        env = {
            "CI": "1",
            "HOME": os.environ.get("HOME", str(tree)),
            "PATH": str(self.bin) + os.pathsep + os.environ.get("PATH", os.defpath),
            "TMPDIR": str(tree / "tmp"),
            "QORE_BINARY": str(build / "qore"),
            "LIBQORE_BINARY": str(build / "libqore.so"),
            "CORE_DIR": str(tree / "cores"),
            "QORE_TEST_DIRS": "tests",
        }
        env.update(variables)
        return env

    def run_runner(self, tree=None, build=None, **variables):
        tree = tree or self.tree
        env = self.runner_env(tree, build, **variables)
        # in a session of its own, whose processes are ended once it has ended or when it fails: a runner that does not
        # limit the time of the check leaves a qore that hangs running (test_a_qore_that_hangs_is_ended())
        process = subprocess.Popen(["sh", str(RUN_TESTS)], cwd=tree, env=env, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True, start_new_session=True)
        try:
            stdout, stderr = process.communicate(timeout=120)
        finally:
            end_session(process)
        self.assertEqual([], session_processes(process.pid), "a process of the run is left")
        result = subprocess.CompletedProcess(process.args, process.returncode, stdout, stderr)
        result.output = result.stdout + result.stderr
        return result

    def assert_runs(self, result):
        self.assertEqual(0, result.returncode, result.output)
        self.assertIn("the test ran", result.output)
        self.assertNotIn("MISMATCH", result.output)

    def assert_refused(self, result, *lines):
        self.assertNotEqual(0, result.returncode, result.output)
        self.assertNotIn("the test ran", result.output)
        self.assertIn("*** MISMATCH: the build does not match the tree", result.output)
        self.assertIn("QORE_TEST_ALLOW_BUILD_MISMATCH=1 runs the tests all the same. Exiting.", result.output)
        for line in lines:
            self.assertIn(line, result.output)

    def commit_change(self, path, content, when):
        (self.tree / path).write_text(content)
        git(self.tree, "commit", "-q", "-am", "change " + path)
        os.utime(self.tree / path, (when, when))
        return git(self.tree, "rev-parse", "HEAD")


class BuildMatchTest(BuildMatchFixture):
    def test_a_matching_build_runs(self):
        self.assert_runs(self.run_runner())

    def test_a_build_input_changed_after_the_build_is_refused(self):
        # an edit that was not built
        (self.tree / "lib/a.cpp").write_text("int a = 1;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        self.assert_refused(self.run_runner(), "1 file(s) of the build changed since the build was made (from commit "
                            + self.commit, "    lib/a.cpp")

    def test_a_commit_checked_out_after_the_build_is_refused(self):
        head = self.commit_change("lib/a.cpp", "int a = 2;\n", LATER)
        self.assert_refused(self.run_runner(), self.commit, "the tree is at " + head, "    lib/a.cpp")

    def test_a_change_that_was_built_runs(self):
        # an uncommitted change and a commit made before the build: the build is newer than both
        (self.tree / "lib/a.cpp").write_text("int a = 3;\n")
        os.utime(self.tree / "lib/a.cpp", (SOURCE_TIME, SOURCE_TIME))
        self.commit_change("lib/b.cpp", "int b = 3;\n", SOURCE_TIME)
        self.assert_runs(self.run_runner())

    def test_a_build_of_another_tree_is_refused_for_any_difference(self):
        # the same change, older than the build, in a build that was configured from another tree
        (self.tree / "lib/a.cpp").write_text("int a = 4;\n")
        os.utime(self.tree / "lib/a.cpp", (SOURCE_TIME, SOURCE_TIME))
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", self.commit)
        self.assert_refused(self.run_runner(build=other), "and the build was not made from this tree",
                            "    lib/a.cpp")

    def test_a_module_is_compared_with_its_qmod(self):
        # Mod has a qmod in the build: a change after it is refused, unless the qmod has been made again since
        (self.tree / "qlib/Mod.qm").write_text("# module, changed\n")
        os.utime(self.tree / "qlib/Mod.qm", (LATER, LATER))
        self.assert_refused(self.run_runner(), "    qlib/Mod.qm")
        os.utime(self.build / "qlib-qmod/Mod.qmod", (LATER + 1, LATER + 1))
        self.assert_runs(self.run_runner())

    def test_a_module_without_a_qmod_is_its_source(self):
        (self.tree / "qlib/Src.qm").write_text("# module loaded from its source, changed\n")
        os.utime(self.tree / "qlib/Src.qm", (LATER, LATER))
        self.assert_runs(self.run_runner())

    def test_a_test_only_change_runs(self):
        # a test changed and committed after the build: HEAD is not the build's commit
        self.commit_change("examples/test/tests/t.qtest", "echo 'the test ran'; echo changed\n", LATER)
        (self.tree / "examples/test/tests/new.qtest").write_text("echo new\n")
        result = self.run_runner()
        self.assert_runs(result)
        self.assertIn("changed", result.output)

    def test_an_unknown_build_commit_is_refused(self):
        (self.build / "hash").write_text(OTHER_COMMIT + "\n")
        self.assert_refused(self.run_runner(), "the build's commit %s is not in the tree's repository (the tree is at "
                            "%s)" % (OTHER_COMMIT, self.commit))

    def test_a_build_that_names_no_commit_is_refused(self):
        (self.build / "hash").write_text("unknown\n")
        self.assert_refused(self.run_runner(), "does not name the commit it was made from")

    def test_partial_build_checks_a_path_qcc_only_when_explicitly_selected(self):
        other = self.base / "other-build"
        stand_in_build(other, self.tree, OTHER_COMMIT)
        path = str(other) + os.pathsep + self.runner_env()["PATH"]
        sibling = self.build / "qcc"
        sibling.rename(self.build / "unbuilt-qcc")
        for present in (False, True):
            with self.subTest(non_executable_sibling=present):
                if present:
                    sibling.touch(mode=0o644)
                self.assert_runs(self.run_runner(PATH=path))
                self.assert_refused(self.run_runner(PATH=path, QCC="qcc"),
                                    "the qcc that the tests use (%s/qcc)" % other)

        # Outside a configured build the selector can fall back to PATH, so the guard checks it.
        (self.build / "CMakeCache.txt").rename(self.build / "saved-cache")
        self.assert_refused(self.run_runner(PATH=path), "the qcc that the tests use (%s/qcc)" % other)

    def test_only_the_selected_compiler_override_is_checked(self):
        other = self.base / "other-build"
        stand_in_build(other, self.tree, OTHER_COMMIT)
        path = str(other) + os.pathsep + self.runner_env()["PATH"]
        chosen = self.build / "selected" / "qcc"
        stand_in_build(chosen.parent, self.tree, self.commit)
        (self.build / "qcc").rename(self.build / "unused-qcc")
        for configured in (True, False):
            with self.subTest(configured=configured):
                if not configured:
                    (self.build / "CMakeCache.txt").rename(self.build / "saved-cache")
                self.assert_runs(self.run_runner(QCC=str(chosen), QORE_QCC="qcc", PATH=path))
                self.assert_refused(self.run_runner(QCC="qcc", QORE_QCC=str(chosen), PATH=path),
                                    "the qcc that the tests use (%s/qcc)" % other)

    def test_a_qcc_of_another_build_is_refused(self):
        other = self.base / "other-build"
        stand_in_build(other, self.tree, OTHER_COMMIT)
        for variable in ("QORE_QCC_EXECUTABLE", "QCC_BIN"):
            with self.subTest(variable=variable):
                self.assert_refused(self.run_runner(**{variable: str(other / "qcc")}),
                                    "the qcc that the tests use (%s/qcc): from the build in %s, made from commit %s, "
                                    "not %s" % (other, other.resolve(), OTHER_COMMIT, self.commit))
        # a qcc without a qore next to it cannot be told to be the build's
        lone = self.base / "lone"
        write_script(lone / "qcc", "#!/bin/sh\n")
        self.assert_refused(self.run_runner(QORE_QCC_EXECUTABLE=str(lone / "qcc")),
                            "which has no qore that names its commit")
        # one of the same commit is the build's
        stand_in_build(other, self.tree, self.commit)
        self.assert_runs(self.run_runner(QORE_QCC_EXECUTABLE=str(other / "qcc")))

    def test_qmod_files_of_another_build_are_refused(self):
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", OTHER_COMMIT)
        self.assert_refused(self.run_runner(QORE_TEST_QMOD_DIR=str(other / "qlib-qmod")),
                            "the .qmod files in %s/qlib-qmod: from the build in" % other.resolve())
        # a qlib/*.qmod link into another build, which the loader follows
        self.loader_follows_links()
        (other / "qlib-qmod/Mod.qmod").touch()
        (self.tree / "qlib/Mod.qmod").symlink_to(other / "qlib-qmod/Mod.qmod")
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % other.resolve())
        # links into the build itself
        (self.tree / "qlib/Mod.qmod").unlink()
        (self.tree / "qlib/Mod.qmod").symlink_to(self.build / "qlib-qmod/Mod.qmod")
        self.assert_runs(self.run_runner())

    def test_another_libqore_in_the_library_path_does_not_name_the_build_s_commit(self):
        # the caller's LD_LIBRARY_PATH names another libqore (the image's own, older Qore in a CI job): the build's
        # qore names the commit of the libqore that the tests load, the build's, which the runner puts first
        other = self.base / "other-lib"
        other.mkdir()
        (other / "libqore.so").touch()
        (other / "hash").write_text(OTHER_COMMIT + "\n")
        self.assert_runs(self.run_runner(LD_LIBRARY_PATH=str(other)))
        # a qcc of another build directory of the same commit: the qore next to it names the commit of its own libqore
        companion = self.base / "companion-build"
        stand_in_build(companion, self.tree, self.commit)
        self.assert_runs(self.run_runner(LD_LIBRARY_PATH=str(other), QORE_QCC_EXECUTABLE=str(companion / "qcc")))

    def test_a_qore_that_hangs_is_ended(self):
        # qore --version waits for a latch that nothing writes (a libqore that hangs in its initialization): the
        # check ends it after its time limit and refuses the run
        latch = self.base / "version-latch"
        os.mkfifo(latch)
        self.assert_refused(self.run_runner(VERSION_LATCH=str(latch), QORE_TEST_BUILD_CHECK_WAIT="1"),
                            "does not name the commit it was made from")

    def test_a_reconfigure_after_an_edit_does_not_hide_it(self):
        # CMakeCache.txt and .ninja_log are written by a configure and by any ninja command, without a build of
        # libqore: an edit of libqore's source that came after libqore is refused all the same
        (self.tree / "lib/a.cpp").write_text("int a = 5;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        for name in ("CMakeCache.txt", ".ninja_log"):
            (self.build / name).touch()
            os.utime(self.build / name, (LATER + 10, LATER + 10))
        self.assert_refused(self.run_runner(), "    lib/a.cpp")

    def test_a_cmake_file_is_compared_with_the_configuration(self):
        (self.tree / "cmake").mkdir()
        (self.tree / "cmake/Foo.cmake").write_text("# changed\n")
        os.utime(self.tree / "cmake/Foo.cmake", (LATER, LATER))
        git(self.tree, "add", "cmake/Foo.cmake")
        self.assert_refused(self.run_runner(), "    cmake/Foo.cmake")
        os.utime(self.build / "CMakeCache.txt", (LATER + 10, LATER + 10))
        self.assert_runs(self.run_runner())

    def test_a_cmake_file_that_cmake_did_not_read_is_not_compared(self):
        # the Makefile generators' list of the files that CMake read (CMakeFiles/Makefile.cmake): a file of cmake/ in
        # it is compared with the configuration, one that is not in it (that only a tool reads, as
        # cmake/module-api-headers.txt) is not; the list has paths relative to the build and with "x/../" (issue #7900)
        self.cmake_files()
        self.makefile_inputs("CMakeFiles/3.31.6/CMakeSystem.cmake", "%s/lib/../cmake/Foo.cmake" % self.tree,
                             "/usr/share/cmake/Modules/FindPkgConfig.cmake")
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Foo.cmake")
        self.assertNotIn("cmake/record.txt", result.output)
        self.makefile_inputs("CMakeFiles/3.31.6/CMakeSystem.cmake")
        self.assert_runs(self.run_runner())

    def test_a_relative_input_is_found_in_the_tree(self):
        # a build directory outside the tree: a relative path of the list names the tree's file through ".."
        build = self.base / "outside-build"
        stand_in_build(build, self.tree, self.commit)
        (self.tree / "cmake").mkdir()
        (self.tree / "cmake/Foo.cmake").write_text("# changed\n")
        os.utime(self.tree / "cmake/Foo.cmake", (LATER, LATER))
        git(self.tree, "add", "cmake/Foo.cmake")
        path = build / "CMakeFiles/Makefile.cmake"
        path.parent.mkdir(parents=True)
        path.write_text('set(CMAKE_MAKEFILE_DEPENDS\n  "CMakeCache.txt"\n  "../tree/CMakeLists.txt"\n'
                        '  "../tree/cmake/Foo.cmake"\n  )\n')
        os.utime(path, (BUILD_TIME, BUILD_TIME))
        (self.tree / "cmake/record.txt").write_text("# changed\n")
        os.utime(self.tree / "cmake/record.txt", (LATER, LATER))
        git(self.tree, "add", "cmake/record.txt")
        result = self.run_runner(build=build, QORE_BUILD_DIR=str(build))
        self.assert_refused(result, "    cmake/Foo.cmake")
        self.assertNotIn("cmake/record.txt", result.output)

    def test_an_in_source_build_lists_relative_paths(self):
        # a build in the tree itself: CMake lists the tree's files relative to it (issue #7900)
        stand_in_build(self.tree, self.tree, self.commit)
        self.cmake_files()
        self.makefile_inputs("CMakeLists.txt", "cmake/Foo.cmake", top=False, build=self.tree)
        result = self.run_runner(build=self.tree, QORE_BUILD_DIR=str(self.tree))
        self.assert_refused(result, "    cmake/Foo.cmake")
        self.assertNotIn("cmake/record.txt", result.output)

    def test_a_cmake_file_that_ninja_does_not_list_is_not_compared(self):
        # Ninja: the inputs of the RERUN_CMAKE statement of build.ninja, on continued lines (issue #7900)
        self.cmake_files()
        # a path that ends in "$" ("$$" and then the blank that ends it) before the file
        self.ninja_inputs("/opt/odd$", self.tree / "cmake/Foo.cmake", "/usr/share/cmake/Modules/FindPkgConfig.cmake")
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Foo.cmake")
        self.assertNotIn("cmake/record.txt", result.output)
        self.ninja_inputs()
        self.assert_runs(self.run_runner())

    def test_ninja_continuation_lines_are_read_as_ninja_reads_them(self):
        # a "$" at the end of a line continues the statement on the next line without its leading blanks, so a path can
        # go on there: "Foo$$$" is "Foo$" continued, "Bar$" is "Bar" continued, and "Baz$$" ends the statement
        self.cmake_files()
        for name in ("Foo$.cmake", "Bar.cmake", "Baz.cmake"):
            (self.tree / "cmake" / name).write_text("# changed\n")
            os.utime(self.tree / "cmake" / name, (LATER, LATER))
            git(self.tree, "add", "cmake/" + name)
        self.ninja_inputs()
        text = (self.build / "build.ninja").read_text()
        top = str(self.tree / "CMakeLists.txt")
        text = text.replace(top + "\n", "%s %s/cmake/Foo$$$\n    .cmake %s/cmake/Bar$\n    .cmake $\n    %s/cmake/Baz$$\n"
                            "    %s/cmake/record.txt\n" % (top, self.tree, self.tree, self.tree, self.tree))
        (self.build / "build.ninja").write_text(text)
        os.utime(self.build / "build.ninja", (BUILD_TIME, BUILD_TIME))
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Foo$.cmake", "    cmake/Bar.cmake")
        self.assertNotIn("cmake/Baz.cmake", result.output)
        self.assertNotIn("cmake/record.txt", result.output)

    def test_every_cmake_file_is_compared_without_the_list(self):
        # a Makefile.cmake without the list, or a build.ninja without the statement: which files CMake read is not
        # known, and every file of the CMake kinds is compared, as before (issue #7900)
        self.cmake_files()
        path = self.build / "CMakeFiles/Makefile.cmake"
        path.parent.mkdir(parents=True)
        path.write_text("# CMAKE generated file: DO NOT EDIT!\n")
        self.assert_refused(self.run_runner(), "    cmake/record.txt")
        path.unlink()
        self.ninja_inputs()
        (self.build / "build.ninja").write_text("build all: phony\n")
        self.assert_refused(self.run_runner(), "    cmake/record.txt")
        # a list that does not name the tree's CMakeLists.txt is not a list of this tree's configuration
        (self.build / "build.ninja").unlink()
        self.makefile_inputs(self.tree / "cmake/Foo.cmake", "/usr/share/cmake/Modules/FindPkgConfig.cmake", top=False)
        self.assert_refused(self.run_runner(), "    cmake/record.txt")

    def test_a_stalled_read_of_the_cmake_inputs_compares_every_cmake_file(self):
        # the read of the list waits for a latch that nothing writes (a file system that stalls): the time limit ends
        # it, nothing of it is left (run_runner() checks), and every file of the CMake kinds is compared
        self.cmake_files()
        self.makefile_inputs(self.tree / "cmake/Foo.cmake")
        latch = self.base / "awk-latch"
        os.mkfifo(latch)
        real_awk = shutil.which("awk")
        write_script(self.bin / "awk", f"""\
            #!/bin/sh
            if [ -n "$QORE_DEP_KIND" ]; then
                read -r line < '{latch}'
            fi
            exec '{real_awk}' "$@"
            """)
        self.assert_refused(self.run_runner(QORE_TEST_BUILD_CHECK_WAIT="1"), "    cmake/record.txt")

    def test_a_source_is_compared_with_what_the_tests_use(self):
        # a binary module's source is compared with the module's file, a test program's source with its object file
        for source, obj in (("modules/m/src/m.cpp", "modules/m/m-api-1.0.qmod"),
                            ("examples/test/qore/x/y.cpp", "CMakeFiles/y-test.dir/examples/test/qore/x/y.cpp.o")):
            with self.subTest(source=source):
                (self.tree / source).parent.mkdir(parents=True, exist_ok=True)
                (self.tree / source).write_text("// changed\n")
                git(self.tree, "add", source)
                os.utime(self.tree / source, (LATER, LATER))
                (self.build / obj).parent.mkdir(parents=True, exist_ok=True)
                (self.build / obj).touch()
                os.utime(self.build / obj, (BUILD_TIME, BUILD_TIME))
                self.assert_refused(self.run_runner(), "    " + source)
                os.utime(self.build / obj, (LATER + 10, LATER + 10))
                self.assert_runs(self.run_runner())

    def test_files_that_the_build_makes_nothing_from_are_not_compared(self):
        # a binary module's tests and other files that are not sources, a source under examples/ that a test compiles
        # when it runs (no object of its own, though a directory above has objects of other sources), a source of lib/
        # that libqore does not have (a build with an object for each source has none for it), and an include/
        # header that only a module includes, whose module was built again
        # a build with an object for each source (not one compilation unit), whose depfiles do not name lib/qpp.cpp
        self.depfile("lib/a.cpp.o", "lib/a.cpp")
        (self.build / "modules/m").mkdir(parents=True)
        (self.build / "modules/m/m-api-1.0.qmod").touch()
        os.utime(self.build / "modules/m/m-api-1.0.qmod", (LATER + 10, LATER + 10))
        for obj in ("CMakeFiles/other-test.dir/examples/test/qore/misc/other.cpp.o",):
            (self.build / obj).parent.mkdir(parents=True, exist_ok=True)
            (self.build / obj).touch()
            os.utime(self.build / obj, (BUILD_TIME, BUILD_TIME))
        for path in ("modules/m/test/m.qtest", "modules/m/README", "modules/m/package.json",
                     "examples/test/qore/threads/small_thread_stack.cpp", "examples/test/cmake/samples/sample.cpp",
                     "lib/qpp.cpp", "include/qore/QoreJsonApi.h"):
            (self.tree / path).parent.mkdir(parents=True, exist_ok=True)
            (self.tree / path).write_text("// changed\n")
            git(self.tree, "add", path)
            os.utime(self.tree / path, (LATER, LATER))
        self.assert_runs(self.run_runner())

    def test_git_s_messages_are_not_file_names(self):
        # a git that warns on a diff that works: its message is not taken for a changed file (which led to the tree's
        # root, which a CI job changes when it makes crash-dumps/); git runs without fetching (GIT_NO_LAZY_FETCH)
        real_git = shutil.which("git")
        lazy = self.base / "lazy-fetch"
        write_script(self.bin / "git", f"""\
            #!/bin/sh
            echo "$GIT_NO_LAZY_FETCH" >> '{lazy}'
            echo "warning: a message of git" >&2
            exec '{real_git}' "$@"
            """)
        os.utime(self.tree, (LATER, LATER))
        self.assert_runs(self.run_runner())
        self.assertEqual({"1"}, set(lazy.read_text().split()))

    def test_qmod_links_are_read_with_a_readlink_of_one_file(self):
        # BusyBox's readlink takes one file: the links into another build are found all the same
        self.loader_follows_links()
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", OTHER_COMMIT)
        for name in ("Mod", "Src"):
            (other / ("qlib-qmod/%s.qmod" % name)).touch()
            (self.tree / ("qlib/%s.qmod" % name)).symlink_to(other / ("qlib-qmod/%s.qmod" % name))
        real_readlink = shutil.which("readlink")
        write_script(self.bin / "readlink", f"""\
            #!/bin/sh
            [ $# -eq 1 ] || {{ echo "usage: readlink FILE" >&2; exit 1; }}
            exec '{real_readlink}' "$@"
            """)
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % other.resolve())

    def test_an_installed_qcc_is_not_the_build_s(self):
        # a qcc whose qore has no libqore next to it (an installed one) names the commit of the libqore that its own
        # loader finds, not that of the build's libqore in the tests' library path (which comes first on Linux)
        installed = self.base / "installed" / "bin"
        stand_in_build(installed, self.tree, OTHER_COMMIT)
        (installed / "libqore.so").unlink()
        self.assert_refused(self.run_runner(QCC=str(installed / "qcc")), "the qcc that the tests use (%s/qcc): from the "
                            "build in %s, made from commit %s" % (installed, installed.resolve(), OTHER_COMMIT))

    def test_a_header_of_an_example_module_is_compared_with_its_objects(self):
        # an example module built by add_subdirectory() has its objects in the build directory of its own directory
        header = self.tree / "examples/test/mod/mod.h"
        header.parent.mkdir(parents=True)
        header.write_text("// changed\n")
        git(self.tree, "add", str(header))
        os.utime(header, (LATER, LATER))
        obj = self.build / "examples/test/mod/CMakeFiles/mod.dir/mod.cpp.o"
        obj.parent.mkdir(parents=True)
        obj.touch()
        os.utime(obj, (BUILD_TIME, BUILD_TIME))
        self.assert_refused(self.run_runner(), "    examples/test/mod/mod.h")
        os.utime(obj, (LATER + 10, LATER + 10))
        self.assert_runs(self.run_runner())

    def test_objects_of_helper_targets_are_not_compared(self):
        # a helper target that compiled libqore's sources itself (as in a build tree configured by an older source tree)
        # keeps an old object: libqore's file is compared with libqore only
        for target, when in (("qore-ir-phase0-smoke.dir", BUILD_TIME), ("libqore.dir", LATER + 10)):
            obj = self.build / "CMakeFiles" / target / "lib/a.cpp.o"
            obj.parent.mkdir(parents=True)
            obj.touch()
            os.utime(obj, (when, when))
        (self.tree / "lib/a.cpp").write_text("int a = 6;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        os.utime(self.build / "libqore.so", (LATER + 10, LATER + 10))
        self.assert_runs(self.run_runner())
        os.utime(self.build / "libqore.so", (BUILD_TIME, BUILD_TIME))
        self.assert_refused(self.run_runner(), "    lib/a.cpp")

    def test_removed_files_are_not_compared(self):
        # files removed from libqore, qlib, a binary module and a test program, with what a build left of them (an
        # object, a .qmod, a module directory) older than their directories, and an editor's file in lib/: none of
        # their directories' times is a build's
        (self.tree / "qlib/Gone.qm").write_text("# gone\n")
        (self.tree / "modules/foo/src").mkdir(parents=True)
        (self.tree / "modules/foo/src/foo.cpp").write_text("// foo\n")
        (self.tree / "examples/test/foo").mkdir(parents=True)
        (self.tree / "examples/test/foo/foo.cpp").write_text("int main() {}\n")
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-q", "-m", "more")
        (self.build / "hash").write_text(git(self.tree, "rev-parse", "HEAD") + "\n")
        for leftover in ("qlib-qmod/Gone.qmod", "modules/foo/foo-api-1.0.qmod",
                         "CMakeFiles/libqore.dir/lib/b.cpp.o", "CMakeFiles/foo-test.dir/examples/test/foo/foo.cpp.o"):
            (self.build / leftover).parent.mkdir(parents=True, exist_ok=True)
            (self.build / leftover).touch()
            os.utime(self.build / leftover, (BUILD_TIME, BUILD_TIME))
        for path in ("qlib/Gone.qm", "lib/b.cpp", "modules/foo", "examples/test/foo/foo.cpp"):
            git(self.tree, "rm", "-rq", path)
        (self.tree / "lib/.a.cpp.swp").write_text("an editor's file\n")
        for directory in ("qlib", "lib", "modules", "examples/test/foo"):
            if (self.tree / directory).exists():
                os.utime(self.tree / directory, (LATER, LATER))
        self.assert_runs(self.run_runner())

    def separated_module(self):
        """Adds a separated module in qlib, Sep (qlib/Sep/Sep.qm, X.qc, Y.qc and a file that is not a source), as the
        build's commit, with its .qmod in the real layout: <build>/qlib-qmod/Sep/Sep.qmod, linked from
        qlib/Sep/Sep.qmod; returns the .qmod"""
        sep = self.tree / "qlib/Sep"
        (sep / "i18n").mkdir(parents=True)
        (sep / "Sep.qm").write_text("# module\n")
        (sep / "X.qc").write_text("# x\n")
        (sep / "Y.qc").write_text("# y\n")
        (sep / "i18n/en.json").write_text("{}\n")
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-q", "-m", "sep")
        (self.build / "hash").write_text(git(self.tree, "rev-parse", "HEAD") + "\n")
        set_times(sep, SOURCE_TIME)
        qmod = self.build / "qlib-qmod/Sep/Sep.qmod"
        qmod.parent.mkdir()
        qmod.touch()
        os.utime(qmod, (BUILD_TIME, BUILD_TIME))
        (sep / "Sep.qmod").symlink_to(qmod)
        return qmod

    def test_a_separated_module_is_compared_with_its_qmod(self):
        qmod = self.separated_module()
        (self.tree / "qlib/Sep/X.qc").write_text("# x, changed\n")
        os.utime(self.tree / "qlib/Sep/X.qc", (LATER, LATER))
        self.assert_refused(self.run_runner(), "    qlib/Sep/X.qc")
        os.utime(qmod, (LATER + 10, LATER + 10))
        self.assert_runs(self.run_runner())
        # a file of the module that is not a source (the .qmod does not hold it) is not compared
        (self.tree / "qlib/Sep/i18n/en.json").write_text("{\"a\": 1}\n")
        os.utime(self.tree / "qlib/Sep/i18n/en.json", (LATER + 20, LATER + 20))
        self.assert_runs(self.run_runner())

    def same_rel_links(self):
        """Adds links of this tree's qlib (Mod, and the separated Sep) to the modules at the same paths in another
        build of this tree, made from another commit (a build-debug of an older commit), and in a build of another
        tree; returns those builds"""
        self.separated_module()
        same = self.base / "build-debug"
        stand_in_build(same, self.tree, OTHER_COMMIT)
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", OTHER_COMMIT)
        for build in (same, other):
            (build / "qlib-qmod/Mod.qmod").touch()
            (build / "qlib-qmod/Sep").mkdir()
            (build / "qlib-qmod/Sep/Sep.qmod").touch()
        (self.tree / "qlib/Mod.qmod").symlink_to(same / "qlib-qmod/Mod.qmod")
        (self.tree / "qlib/Sep/Sep.qmod").unlink()
        (self.tree / "qlib/Sep/Sep.qmod").symlink_to(other / "qlib-qmod/Sep/Sep.qmod")
        return same, other

    def test_links_that_the_loader_replaces_are_not_checked(self):
        # The run's libqore is in a build of this tree: the module loader does not load a link of this tree's qlib to
        # the module at the same path in a qlib-qmod directory (qore#7030), whichever build that is (another build of
        # this tree, or one of another tree): it takes the build's own module, or none.  The check mirrors it: it does
        # not check such links, also not by the build that they lead to.  A link to another path is followed, and
        # checked.
        _, other = self.same_rel_links()
        self.assert_runs(self.run_runner())
        (other / "qlib-qmod/Other.qmod").touch()
        (self.tree / "qlib/Mod.qmod").unlink()
        (self.tree / "qlib/Mod.qmod").symlink_to(other / "qlib-qmod/Other.qmod")
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % other.resolve())

    def test_a_link_is_taken_by_the_file_that_it_resolves_to(self):
        # the loader takes a link's target as the physical path of the file that it resolves to: a link to a qlib-qmod
        # path that is itself a link to a module elsewhere (another tree's build) is followed, and checked
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", OTHER_COMMIT)
        (other / "modules-elsewhere").mkdir()
        (other / "modules-elsewhere/Mod.qmod").touch()
        hop = self.base / "hop"
        (hop / "qlib-qmod").mkdir(parents=True)
        (hop / "qlib-qmod/Mod.qmod").symlink_to(other / "modules-elsewhere/Mod.qmod")
        (self.tree / "qlib/Mod.qmod").symlink_to(hop / "qlib-qmod/Mod.qmod")
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % other.resolve())

    def test_a_link_s_path_in_qlib_is_its_own(self):
        # the loader compares a link's target with its own path in qlib (qlib/Foo/Bar.qmod with qlib-qmod/Foo/Bar.qmod),
        # not with that of a separated module of its name (qlib-qmod/Bar/Bar.qmod): such a link is followed, and checked
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", OTHER_COMMIT)
        (other / "qlib-qmod/Bar").mkdir()
        (other / "qlib-qmod/Bar/Bar.qmod").touch()
        (self.tree / "qlib/Foo").mkdir()
        (self.tree / "qlib/Foo/Bar.qmod").symlink_to(other / "qlib-qmod/Bar/Bar.qmod")
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % other.resolve())
        # and a link deeper in qlib to its own path in a qlib-qmod directory is not checked
        (self.tree / "qlib/Foo/Bar.qmod").unlink()
        (other / "qlib-qmod/Foo/Sub").mkdir(parents=True)
        (other / "qlib-qmod/Foo/Sub/Deep.qmod").touch()
        (self.tree / "qlib/Foo/Sub").mkdir()
        (self.tree / "qlib/Foo/Sub/Deep.qmod").symlink_to(other / "qlib-qmod/Foo/Sub/Deep.qmod")
        self.assert_runs(self.run_runner())

    def test_links_that_the_loader_follows_are_checked(self):
        # the run's libqore is not in a build of this tree (the CMakeCache.txt next to it names another tree, or there
        # is none, as next to an installed libqore): the loader follows every link, and the check checks each one,
        # also one into another build of this tree
        same, _ = self.same_rel_links()
        (self.tree / "qlib/Sep/Sep.qmod").unlink()
        (self.tree / "qlib/Sep/Sep.qmod").symlink_to(same / "qlib-qmod/Sep/Sep.qmod")
        self.loader_follows_links()
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % same.resolve())
        (self.build / "CMakeCache.txt").unlink()
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % same.resolve())

    def test_a_separated_module_s_link_into_another_build_is_refused(self):
        self.separated_module()
        self.loader_follows_links()
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", OTHER_COMMIT)
        (other / "qlib-qmod/Sep").mkdir()
        (other / "qlib-qmod/Sep/Sep.qmod").touch()
        (self.tree / "qlib/Sep/Sep.qmod").unlink()
        (self.tree / "qlib/Sep/Sep.qmod").symlink_to(other / "qlib-qmod/Sep/Sep.qmod")
        self.assert_refused(self.run_runner(), "the qlib .qmod links into %s" % other.resolve())

    def test_a_file_removed_from_a_module_in_qlib_is_not_compared(self):
        # like any file that is gone (a limit that the comment of the check names): the module's directory, which an
        # editor's file changes, is no build's time
        self.separated_module()
        git(self.tree, "rm", "-q", "qlib/Sep/X.qc")
        (self.tree / "qlib/Sep/.Y.qc.swp").write_text("an editor's file\n")
        os.utime(self.tree / "qlib/Sep", (LATER + 30, LATER + 30))
        self.assert_runs(self.run_runner())

    def test_headers_of_example_modules_in_other_directories_are_compared(self):
        # a header in include/ with the sources at the module's top, and a header at the top with the sources in src/:
        # each is compared with the objects of its example module (the nearest directory whose CMakeLists.txt defines a
        # target)
        for header, obj in (("examples/test/mod/include/mod.h", "examples/test/mod/CMakeFiles/mod.dir/mod.cpp.o"),
                            ("examples/test/mod2/mod2.h", "examples/test/mod2/CMakeFiles/mod2.dir/src/mod2.cpp.o")):
            with self.subTest(header=header):
                module = self.tree / "/".join(header.split("/")[:3])
                module.mkdir(parents=True, exist_ok=True)
                (module / "CMakeLists.txt").write_text("add_library(m MODULE m.cpp)\n")
                os.utime(module / "CMakeLists.txt", (SOURCE_TIME, SOURCE_TIME))
                path = self.tree / header
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("// changed\n")
                git(self.tree, "add", header, str(module / "CMakeLists.txt"))
                os.utime(path, (LATER, LATER))
                (self.build / obj).parent.mkdir(parents=True, exist_ok=True)
                (self.build / obj).touch()
                os.utime(self.build / obj, (BUILD_TIME, BUILD_TIME))
                self.assert_refused(self.run_runner(), "    " + header)
                os.utime(self.build / obj, (LATER + 10, LATER + 10))
                self.assert_runs(self.run_runner())

    def test_libqore_s_sources_in_one_compilation_unit_are_compared_with_libqore(self):
        # the default build (SINGLE_COMPILATION_UNIT) compiles most of libqore's sources in one unit: libqore.dir/lib/
        # has single-compilation-unit.cpp.o and a few objects of sources that are compiled on their own, but none of a
        # source that the unit includes; the unit's depfile names it.  A source that no depfile names (a file of
        # another platform, or one that nothing compiles) is not compared.
        self.depfile("lib/single-compilation-unit.cpp.o", "lib/a.cpp", "lib/b.cpp")
        self.depfile("lib/JITRuntimeTakeOver.cpp.o", "lib/JITRuntimeTakeOver.cpp")
        self.add_dead_source()
        (self.tree / "lib/a.cpp").write_text("int a = 7;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        result = self.run_runner()
        self.assert_refused(result, "    lib/a.cpp")
        self.assertNotIn("lib/dead.cpp", result.output)
        os.utime(self.build / "libqore.so", (LATER + 10, LATER + 10))
        self.assert_runs(self.run_runner())

    def add_dead_source(self):
        """Adds lib/dead.cpp, which nothing compiles, changed after the build"""
        (self.tree / "lib/dead.cpp").write_text("// dead\n")
        git(self.tree, "add", "lib/dead.cpp")
        os.utime(self.tree / "lib/dead.cpp", (LATER, LATER))

    def test_a_source_that_another_one_includes_is_compared_with_libqore(self):
        # a build with an object for each source: a source that another one includes (the handlers of an expression
        # registry) has no object of its own, but the including source's depfile names it
        with open(self.build / "CMakeCache.txt", "a") as f:
            f.write("SINGLE_COMPILATION_UNIT:BOOL=OFF\n")
        os.utime(self.build / "CMakeCache.txt", (BUILD_TIME, BUILD_TIME))
        self.depfile("lib/a.cpp.o", "lib/a.cpp", "lib/handlers.cpp")
        self.depfile("lib/b.cpp.o", "lib/b.cpp")
        self.add_dead_source()
        (self.tree / "lib/handlers.cpp").write_text("// handlers, changed\n")
        git(self.tree, "add", "lib/handlers.cpp")
        os.utime(self.tree / "lib/handlers.cpp", (LATER, LATER))
        result = self.run_runner()
        self.assert_refused(result, "    lib/handlers.cpp")
        self.assertNotIn("lib/dead.cpp", result.output)

    def test_depfiles_that_ninja_left_are_not_read(self):
        # a Makefile build, then a build with Ninja (configured again), which removes the depfiles of what it compiles:
        # a depfile left by the Makefile build does not tell which sources are in libqore
        self.depfile("lib/single-compilation-unit.cpp.o", "lib/a.cpp")
        (self.build / "CMakeCache.txt").write_text("CMAKE_HOME_DIRECTORY:INTERNAL=%s\nCMAKE_GENERATOR:INTERNAL=Ninja\n"
                                                  % self.tree)
        os.utime(self.build / "CMakeCache.txt", (BUILD_TIME, BUILD_TIME))
        (self.tree / "lib/b.cpp").write_text("int b = 9;\n")
        os.utime(self.tree / "lib/b.cpp", (LATER, LATER))
        self.assert_refused(self.run_runner(), "    lib/b.cpp")

    def test_a_stalled_read_of_the_depfiles_is_ended(self):
        # the read of the depfiles waits for a latch that nothing writes (a file system that stalls): the time limit
        # ends it, nothing of it is left (run_runner() checks), and every source is compared
        self.depfile("lib/single-compilation-unit.cpp.o", "lib/a.cpp")
        self.add_dead_source()
        latch = self.base / "awk-latch"
        os.mkfifo(latch)
        real_awk = shutil.which("awk")
        write_script(self.bin / "awk", f"""\
            #!/bin/sh
            if [ -n "$QORE_DEP_PREFIX_B" ]; then
                read -r line < '{latch}'
            fi
            exec '{real_awk}' "$@"
            """)
        self.assert_refused(self.run_runner(QORE_TEST_BUILD_CHECK_WAIT="1"), "    lib/dead.cpp")

    def test_a_depfile_that_cannot_be_read_makes_every_source_compared(self):
        # the depfile of the single compilation unit cannot be read (another depfile names a source of lib/): a read
        # that fails is no end of the file, and every source is compared
        self.depfile("lib/single-compilation-unit.cpp.o", "lib/a.cpp")
        self.depfile("lib/JITRuntimeTakeOver.cpp.o", "lib/b.cpp")
        depfile = self.build / "CMakeFiles/libqore.dir/lib/single-compilation-unit.cpp.o.d"
        depfile.chmod(0)
        try:
            (self.tree / "lib/a.cpp").write_text("int a = 11;\n")
            os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
            self.assert_refused(self.run_runner(), "    lib/a.cpp")
        finally:
            depfile.chmod(0o644)

    def test_a_signal_during_the_check_leaves_no_file(self):
        # the run is ended by SIGTERM while the check reads the depfiles (a stand-in awk reports that it reads, and
        # waits until the case lets it go on): the check's temporary files are removed, and the run ends by the signal
        self.depfile("lib/single-compilation-unit.cpp.o", "lib/a.cpp")
        (self.tree / "lib/a.cpp").write_text("int a = 12;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        reading = self.base / "awk-reading"
        go_on = self.base / "awk-go-on"
        os.mkfifo(reading)
        os.mkfifo(go_on)
        real_awk = shutil.which("awk")
        write_script(self.bin / "awk", f"""\
            #!/bin/sh
            if [ -n "$QORE_DEP_PREFIX_B" ]; then
                echo reading > '{reading}'
                read -r line < '{go_on}'
            fi
            exec '{real_awk}' "$@"
            """)
        class _FifoGuard:
            def __init__(self, path, local_writes=False):
                self.path = path
                self.local_writes = local_writes
                self.lock = threading.Lock()
                self.peer_failed = False
                self.peer_error = None
                self.local_entered = False
                self.local_opened = False

            def peer_exited(self, err):
                with self.lock:
                    if self.local_opened:
                        return
                    self.peer_failed = True
                    self.peer_error = err
                    need_unblock = self.local_entered
                if need_unblock:
                    try:
                        flags = os.O_RDONLY if self.local_writes else os.O_WRONLY
                        fd = os.open(self.path, flags)
                        os.close(fd)
                    except OSError:
                        pass

            def open_guarded(self):
                with self.lock:
                    if self.peer_failed:
                        raise AssertionError(self.peer_error)
                    self.local_entered = True
                mode = "w" if self.local_writes else "r"
                f = open(self.path, mode)
                with self.lock:
                    self.local_opened = True
                    if self.peer_failed:
                        f.close()
                        raise AssertionError(self.peer_error)
                return f

        reading_guard = _FifoGuard(reading, local_writes=False)
        go_on_guard = _FifoGuard(go_on, local_writes=True)
        env = self.runner_env()
        process = subprocess.Popen(["sh", str(RUN_TESTS)], cwd=self.tree, env=env, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, text=True, start_new_session=True)

        def _watch_process():
            rc = process.wait()
            msg = f"runner exited early (rc={rc}) before opening FIFO"
            reading_guard.peer_exited(msg)
            go_on_guard.peer_exited(msg)

        watcher = threading.Thread(target=_watch_process, daemon=True)
        watcher.start()
        try:
            # the line, not up to the end of the FIFO, which a read that waits when the writer closes can miss on
            # macOS (#8000)
            with reading_guard.open_guarded() as f:
                self.assertEqual("reading\n", f.readline())
            self.assertEqual(1, len(list((self.tree / "tmp").glob("qore-build-depfiles.*"))))
            process.send_signal(signal.SIGTERM)
            with go_on_guard.open_guarded() as f:
                f.write("go on\n")
            stdout, stderr = process.communicate(timeout=120)
        finally:
            end_session(process)
            if process.stdout is not None:
                process.stdout.close()
            if process.stderr is not None:
                process.stderr.close()
            watcher.join(timeout=30)
        self.assertEqual(-signal.SIGTERM, process.returncode, stdout + stderr)
        self.assertEqual([], list((self.tree / "tmp").glob("qore-build-*")))
        self.assertNotIn("the test ran", stdout + stderr)

    def test_without_depfiles_every_source_of_libqore_is_compared(self):
        # Ninja keeps the dependencies in .ninja_deps: a source cannot be told not to be in libqore
        (self.build / "CMakeFiles/libqore.dir/lib").mkdir(parents=True)
        (self.build / "CMakeFiles/libqore.dir/lib/a.cpp.o").touch()
        self.add_dead_source()
        self.assert_refused(self.run_runner(), "    lib/dead.cpp")

    def test_another_tree_s_build_is_compared_for_every_source_of_libqore(self):
        # a build of another tree with an object for each source, which has none for a source that differs: it is
        # refused all the same (only a build of this tree tells which sources libqore has)
        other = self.base / "other-build"
        stand_in_build(other, self.base / "other-tree", self.commit)
        with open(other / "CMakeCache.txt", "a") as f:
            f.write("SINGLE_COMPILATION_UNIT:BOOL=OFF\n")
        (other / "CMakeFiles/libqore.dir/lib").mkdir(parents=True)
        (other / "CMakeFiles/libqore.dir/lib/b.cpp.o").touch()
        (self.tree / "lib/a.cpp").write_text("int a = 8;\n")
        os.utime(self.tree / "lib/a.cpp", (SOURCE_TIME, SOURCE_TIME))
        self.assert_refused(self.run_runner(build=other), "    lib/a.cpp")

    def test_a_cmake_file_of_a_fixture_is_compared_only_if_cmake_processed_it(self):
        # a test compiles a fixture with a CMakeLists.txt of its own when it runs: the build's configure does not read
        # it, unless the build has a directory for it
        cmake = self.tree / "examples/test/qore/misc/fixture/CMakeLists.txt"
        cmake.parent.mkdir(parents=True)
        cmake.write_text("add_executable(fixture fixture.c)\n")
        git(self.tree, "add", str(cmake))
        os.utime(cmake, (LATER, LATER))
        self.assert_runs(self.run_runner())
        (self.build / "examples/test/qore/misc/fixture/CMakeFiles").mkdir(parents=True)
        self.assert_refused(self.run_runner(), "    examples/test/qore/misc/fixture/CMakeLists.txt")

    def test_the_check_leaves_the_tests_environment_as_it_is(self):
        # GIT_NO_LAZY_FETCH is for the check's git only: "VAR=value function" leaves it set and exported in bash
        self.test.write_text("echo 'the test ran'\nif env | grep '^GIT_NO_LAZY_FETCH='; then echo 'leaked'; fi\n")
        result = self.run_runner()
        self.assert_runs(result)
        self.assertNotIn("leaked", result.output)

    def archive(self, marker):
        """Makes a copy of the tree without its repository, with the given .git-archive-revision (None: none)"""
        archive = self.base / "archive"
        shutil.copytree(self.tree, archive, symlinks=True, ignore=shutil.ignore_patterns(".git", "build"))
        if marker is not None:
            (archive / ".git-archive-revision").write_text(marker)
        return archive

    def test_an_archive_needs_the_build_s_commit(self):
        archive = self.archive(self.commit + "\n")
        self.assert_runs(self.run_runner(tree=archive))
        shutil.rmtree(archive)
        archive = self.archive(OTHER_COMMIT + "\n")
        self.assert_refused(self.run_runner(tree=archive), "the tree was made from commit %s "
                            "(.git-archive-revision), the build from %s" % (OTHER_COMMIT, self.commit))
        for marker in (None, "$Format:%H$\n"):
            with self.subTest(marker=marker):
                shutil.rmtree(archive)
                archive = self.archive(marker)
                self.assert_refused(self.run_runner(tree=archive), "the tree has no git repository and no "
                                    ".git-archive-revision naming the commit it was made from")

    def test_the_override_runs_the_tests_and_says_so(self):
        (self.build / "hash").write_text(OTHER_COMMIT + "\n")
        result = self.run_runner(QORE_TEST_ALLOW_BUILD_MISMATCH="1")
        self.assertEqual(0, result.returncode, result.output)
        self.assertIn("*** MISMATCH: the build does not match the tree", result.output)
        self.assertIn("*** the tests run all the same: QORE_TEST_ALLOW_BUILD_MISMATCH=1 ***", result.output)
        self.assertIn("the test ran", result.output)

    def checkout_with_changed_stat_data(self):
        """Makes the tree as a CI job's tree is when the tests start: a checkout whose files are older than its index
        (else git reads them whatever their stat data: they are racily clean), with the index refreshed, and then every
        file replaced by a copy with the same content, mode and mtime: its inode, and so its ctime, are new, as the
        owner and the ctime of every file are after the job's `chown -R` (qore#7615).  Git's default stat check
        (core.checkStat=default) then finds no file matching the index and reads each of them; the inode is used
        because, unlike the ctime, it changes at once whatever the clock's granularity"""
        tracked = git(self.tree, "ls-files").split("\n")
        for name in tracked:
            os.utime(self.tree / name, (SOURCE_TIME - 1000000000, SOURCE_TIME - 1000000000))
        git(self.tree, "update-index", "--refresh")
        for name in tracked:
            path = self.tree / name
            before = path.stat().st_ino
            copy = path.with_name(path.name + ".copy")
            shutil.copy2(path, copy)
            os.replace(copy, path)
            self.assertNotEqual(before, path.stat().st_ino)
        return tracked

    def traced_git(self, log):
        """Puts a git in the path that records the files of the tree that it opens when it compares the tree (git's own
        process, and its children), and the arguments of each run, in the given file"""
        write_script(self.bin / "git", """\
            #!/bin/sh
            echo "ARGS $*" >> '%s'
            for arg in "$@"; do
                if [ "$arg" = diff ]; then
                    exec strace -f -qq -e trace=openat,open -o '%s.strace' %s "$@"
                fi
            done
            exec %s "$@"
            """ % (log, log, shutil.which("git"), shutil.which("git")))

    def test_a_tree_whose_files_changed_owner_and_ctime_is_not_read(self):
        # qore#7615: the job whose comparison was killed after 60 s ran `chown -R` on the tree: git read and hashed each
        # of the 10,773 files that it compares (155 MB) instead of looking at their stat data
        if shutil.which("strace") is None:
            self.skipTest("strace shows which files git opens")
        tracked = self.checkout_with_changed_stat_data()
        log = self.base / "git-runs"
        self.traced_git(log)
        self.assert_runs(self.run_runner())
        opened = Path(str(log) + ".strace").read_text()
        # git runs in the tree (-C): the paths are relative to it, or absolute
        reads = [name for name in tracked if name.startswith(("lib/", "qlib/"))
                 and re.search(r'["/]%s"' % re.escape(name), opened)]
        self.assertEqual([], reads, "git opened files whose size and mtime are the index's")

    def test_the_comparison_ignores_the_owner_and_the_ctime_of_the_files(self):
        # the same, as a check of the command that does not need strace: git is told not to compare what a chown changes
        log = self.base / "git-runs"
        write_script(self.bin / "git", """\
            #!/bin/sh
            echo "ARGS $*" >> '%s'
            exec %s "$@"
            """ % (log, shutil.which("git")))
        self.assert_runs(self.run_runner())
        diffs = [line for line in log.read_text().split("\n") if line.startswith("ARGS ") and " diff " in line]
        self.assertEqual(1, len(diffs), log.read_text())
        self.assertIn("-c core.checkStat=minimal", diffs[0])
        self.assertIn("-c core.trustctime=false", diffs[0])

    def test_a_change_is_found_in_a_tree_whose_stat_data_changed(self):
        # the same tree, with a file that was changed (its size and mtime differ): it is still found
        self.checkout_with_changed_stat_data()
        (self.tree / "lib/a.cpp").write_text("int a = 10;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        self.assert_refused(self.run_runner(), "    lib/a.cpp")

    def fake_git_that_hangs_at_diff(self):
        """Puts a git in the path that hangs where the check compares the tree, and runs the others as git does"""
        write_script(self.bin / "git", """\
            #!/bin/sh
            for arg in "$@"; do
                if [ "$arg" = diff ]; then
                    exec sleep 30
                fi
            done
            exec %s "$@"
            """ % shutil.which("git"))

    def test_empty_selection_prints_settings_without_comparing_the_build(self):
        # The nested run of run-tests-credentials.qtest needs only the settings. A slow git diff
        # must not turn its no-tests result into a build check timeout (qore#7255).
        (self.tree / "examples/test/empty").mkdir()
        self.fake_git_that_hangs_at_diff()
        result = self.run_runner(QORE_TEST_DIRS="empty", QORE_TEST_BUILD_CHECK_WAIT="1")
        self.assertEqual(1, result.returncode, result.output)
        self.assertIn("QORE_DB_CONNSTR:", result.stdout)
        self.assertIn("ERROR: no tests found to run", result.stderr)
        self.assertNotIn("BUILD CHECK FAILED", result.output)

    def test_a_comparison_that_is_killed_is_an_infrastructure_error_not_a_mismatch(self):
        # qore#7615: the comparison that the time limit killed was reported as a mismatch of the build with the tree
        # (the same commit), with "Killed" as the reason
        self.fake_git_that_hangs_at_diff()
        result = self.run_runner(QORE_TEST_BUILD_CHECK_WAIT="1")
        self.assertEqual(75, result.returncode, result.output)
        self.assertNotIn("the test ran", result.output)
        self.assertNotIn("*** MISMATCH:", result.output)
        self.assertNotIn("Killed", result.output)
        self.assertIn("*** BUILD CHECK FAILED: the tree could not be compared with the build's commit "
                      + self.commit, result.output)
        self.assertIn("not a mismatch", result.output)
        self.assertIn("QORE_TEST_BUILD_CHECK_WAIT", result.output)
        self.assertIn("Exiting.", result.output)

    def test_a_comparison_that_is_killed_runs_the_tests_with_the_override(self):
        self.fake_git_that_hangs_at_diff()
        result = self.run_runner(QORE_TEST_BUILD_CHECK_WAIT="1", QORE_TEST_ALLOW_BUILD_MISMATCH="1")
        self.assertEqual(0, result.returncode, result.output)
        self.assertIn("*** BUILD CHECK FAILED: the tree could not be compared with the build's commit", result.output)
        self.assertIn("*** the tests run all the same: QORE_TEST_ALLOW_BUILD_MISMATCH=1 ***", result.output)
        self.assertIn("the test ran", result.output)

    def test_a_comparison_that_fails_is_still_a_mismatch(self):
        # a git that fails for another reason than the time limit (a corrupt repository) keeps its report
        write_script(self.bin / "git", """\
            #!/bin/sh
            for arg in "$@"; do
                if [ "$arg" = diff ]; then
                    echo "fatal: the repository is corrupt" >&2
                    exit 128
                fi
            done
            exec %s "$@"
            """ % shutil.which("git"))
        self.assert_refused(self.run_runner(), "the repository is corrupt")


class BuildCommandScriptTest(BuildMatchFixture):
    """A file of the CMake kinds that CMake did not read when it configured the build, but that a custom command of the
    build depends on or runs (a script that the build runs with cmake -P), is compared with what the command writes
    whenever it runs: the stamps that it touches, or else its first output (issue #7902)"""

    def setUp(self):
        super().setUp()
        # cmake/Write.cmake: the script of the commands; cmake/Unused.cmake: one that no command depends on
        self.command_scripts("Write.cmake", "Unused.cmake")
        self.script = self.tree / "cmake/Write.cmake"

    def check_outputs(self):
        """The script is refused while an output of its commands (.gen/out.h, sub/two.txt) is older than it, and runs
        once each is newer; cmake/Unused.cmake is never compared"""
        self.command_outputs(".gen/out.h", self.build / "sub/two.txt")
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Write.cmake")
        self.assertNotIn("cmake/Unused.cmake", result.output)
        self.command_outputs(self.build / "sub/two.txt", when=LATER + 10)
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Write.cmake")
        self.assertNotIn("cmake/Unused.cmake", result.output)
        self.command_outputs(".gen/out.h", when=LATER + 10)
        self.assert_runs(self.run_runner())

    def test_a_script_that_a_make_rule_depends_on_is_compared_with_the_outputs(self):
        # the rules of the build.make of each target of CMAKE_DEPEND_INFO_FILES: an output relative to the build
        # directory that starts with "." (as .grammar-conflicts-ok) and an absolute one, a dependency with "x/../"
        self.makefile_inputs(targets=("CMakeFiles/gen.dir", "sub/CMakeFiles/two.dir"))
        self.build_make("CMakeFiles/gen.dir", [(".gen/out.h", self.tree / "lib/a.cpp"),
                                               (".gen/out.h", "%s/lib/../cmake/Write.cmake" % self.tree)],
                        "cd %s && /usr/bin/cmake -P %s" % (self.build, self.script))
        self.build_make("sub/CMakeFiles/two.dir", [(self.build / "sub/two.txt", self.script)])
        self.check_outputs()

    def test_a_script_that_a_ninja_command_depends_on_is_compared_with_the_outputs(self):
        # the CUSTOM_COMMAND statements of build.ninja: an implicit input on a continued line, an output relative to the
        # build directory and an absolute one, each again as ${cmake_ninja_workdir}<output>; an implicit output (a
        # BYPRODUCTS file, which the command need not write again) is not compared: it stays older than the script
        self.command_outputs("sub/byproduct.txt")
        self.ninja_inputs(statements=(
            "build .gen/out.h | ${cmake_ninja_workdir}.gen/out.h: CUSTOM_COMMAND %s | $\n    %s || "
            "cmake_object_order_depends_target_x\n  COMMAND = cd %s && /usr/bin/cmake -P %s\n  restat = 1"
            % (ninja_escape(self.tree / "lib/a.cpp"), ninja_escape(self.script), ninja_escape(self.build),
               ninja_escape(self.script)),
            "build %s | sub/byproduct.txt ${cmake_ninja_workdir}sub/two.txt ${cmake_ninja_workdir}sub/byproduct.txt: "
            "CUSTOM_COMMAND %s" % (ninja_escape(self.build / "sub/two.txt"), ninja_escape(self.script)),
        ))
        self.check_outputs()

    def test_a_script_that_no_command_depends_on_is_not_compared(self):
        # make: a command line that runs it (a command that does not name its script in its DEPENDS), the rule of a
        # symbolic output (a target that always runs, whose output is no file), and the build.make of a project that
        # FetchContent built while CMake configured, which is no target of CMAKE_DEPEND_INFO_FILES
        stamp = "_deps/x-subbuild/x-populate-prefix/src/x-stamp/x-patch"
        self.command_outputs("gen/out.h", "gen/out.h.o", stamp)
        self.makefile_inputs(targets=("CMakeFiles/gen.dir", "CMakeFiles/always.dir"))
        self.build_make("CMakeFiles/gen.dir", [("gen/out.h", self.tree / "lib/a.cpp")],
                        "/usr/bin/cmake -P %s" % self.script)
        self.build_make("CMakeFiles/always.dir", [("CMakeFiles/always", self.script)])
        self.build_make("_deps/x-subbuild/CMakeFiles/x-populate.dir", [(stamp, self.script)])
        self.assert_runs(self.run_runner())
        # Ninja: an order-only input, a command line, the inputs of statements of other rules (a compiler's, phony,
        # whose output is an existing directory here), and a symbolic output
        (self.build / "CMakeFiles/Makefile.cmake").unlink()
        script = ninja_escape(self.script)
        self.ninja_inputs(statements=(
            "build gen/out.h: CUSTOM_COMMAND %s || %s\n  COMMAND = /usr/bin/cmake -P %s"
            % (ninja_escape(self.tree / "lib/a.cpp"), script, script),
            "build gen/out.h.o: CXX_COMPILER__gen_Debug %s" % script,
            "build gen: phony gen/out.h %s" % script,
            "build CMakeFiles/always | ${cmake_ninja_workdir}CMakeFiles/always: CUSTOM_COMMAND %s" % script,
        ))
        self.assert_runs(self.run_runner())

    def stamp_commands(self):
        """The commands of the stamp cases as (target, output, dependency, command lines), the script of each changed
        after the build, and the stamps and the real outputs, as old as the build:
        - Write.cmake: a command whose output is a stamp that it touches, the real file its byproduct (as
          cmake/QoreAOTLinkConfig.cmake);
        - Opt.cmake: one whose first output is the real file, which its script writes only when its content changes,
          and which touches another stamp (as QoreOptionalModuleStamp.cmake);
        - Always.cmake: a command of a target that runs in every build, which depends on nothing and touches a stamp
          after the script (as cmake/QoreMacrosIntern.cmake);
        - Rel.cmake: the same, with the paths relative to the directory of a "cd" before them."""
        self.command_scripts("Opt.cmake", "Always.cmake", "Rel.cmake")
        cmake = self.tree / "cmake"
        self.command_outputs("a.stamp", "a.txt", "opt.stamp", "opt.ran", "always.stamp", "sub/rel.stamp")
        return [
            ("CMakeFiles/a.dir", "a.stamp", self.script,
             ["/usr/bin/cmake %s -P %s" % (shell_quote("-DOUTPUT=%s/a.txt" % self.build), shell_quote(self.script)),
              "/usr/bin/cmake -E touch %s" % shell_quote(self.build / "a.stamp")]),
            ("CMakeFiles/opt.dir", "opt.stamp", cmake / "Opt.cmake",
             ["/usr/bin/cmake -P %s" % shell_quote(cmake / "Opt.cmake"),
              "/usr/bin/cmake -E touch %s" % shell_quote(self.build / "opt.ran")]),
            ("CMakeFiles/always.dir", "CMakeFiles/always", None,
             ["/usr/bin/cmake -P %s" % shell_quote(cmake / "Always.cmake"),
              "/usr/bin/cmake -E touch %s" % shell_quote(self.build / "always.stamp")]),
            ("CMakeFiles/rel.dir", "CMakeFiles/rel", None,
             ["cd %s && /usr/bin/cmake -P ../../cmake/Rel.cmake" % shell_quote(self.build / "sub"),
              "cd %s && /usr/bin/cmake -E touch rel.stamp" % shell_quote(self.build / "sub")]),
        ]

    def check_stamps(self):
        """The scripts are refused while their stamps are older than them, and run once the stamps are newer, although
        the real outputs (a.txt, opt.stamp) are still older"""
        self.assert_refused(self.run_runner(), "    cmake/Write.cmake", "    cmake/Opt.cmake", "    cmake/Always.cmake",
                            "    cmake/Rel.cmake")
        self.command_outputs("a.stamp", "opt.ran", "always.stamp", "sub/rel.stamp", when=LATER + 10)
        self.assert_runs(self.run_runner())

    def test_make_commands_that_touch_stamps_are_compared_with_the_stamps(self):
        commands = self.stamp_commands()
        self.makefile_inputs(targets=[target for target, _, _, _ in commands])
        for target, output, dependency, lines in commands:
            # a command line of make writes "$" as "$$"
            self.build_make(target, [(output, dependency)], [line.replace("$", "$$") for line in lines])
        self.check_stamps()

    def test_ninja_commands_that_touch_stamps_are_compared_with_the_stamps(self):
        # the outputs of a statement are its OUTPUT and then its BYPRODUCTS; the command lines are joined with "&&"
        statements = []
        for _, output, dependency, lines in self.stamp_commands():
            outputs = [output] + (["a.txt"] if output == "a.stamp" else ["opt.ran"] if output == "opt.stamp" else [])
            statements.append("build %s | %s: CUSTOM_COMMAND %s\n  COMMAND = %s\n  restat = 1"
                              % (" ".join(ninja_escape(o) for o in outputs),
                                 " ".join("${cmake_ninja_workdir}" + ninja_escape(o) for o in outputs),
                                 ninja_escape(dependency) if dependency else "",
                                 " && ".join(lines).replace("$", "$$")))
        self.ninja_inputs(statements=statements)
        self.check_stamps()

    def test_ninja_multi_config_reads_the_files_of_the_configuration_under_test(self):
        # Ninja Multi-Config: the RERUN_CMAKE statement is in CMakeFiles/common.ninja, the commands of each
        # configuration in CMakeFiles/impl-<configuration>.ninja, and build.ninja includes those of the default one; the
        # qore under test in <build>/Release is of the Release configuration, whose command touches its stamp
        self.ninja_inputs()
        common = (self.build / "build.ninja").read_text()
        (self.build / "CMakeFiles").mkdir(exist_ok=True)
        (self.build / "CMakeFiles/common.ninja").write_text(common)
        (self.build / "build.ninja").write_text("# Build using rules for 'Debug'.\n\n"
                                               "include CMakeFiles/impl-Debug.ninja\n\nbuild all: phony all$:Debug\n")
        script = ninja_escape(self.script)
        for config in ("Debug", "Release"):
            stamp = ninja_escape(self.build / config / "gen.stamp")
            (self.build / "CMakeFiles" / ("impl-%s.ninja" % config)).write_text(
                "build CMakeFiles/gen | ${cmake_ninja_workdir}CMakeFiles/gen: CUSTOM_COMMAND %s\n"
                "  COMMAND = /usr/bin/cmake -P %s && /usr/bin/cmake -E touch %s\n" % (script, script, stamp))
        release = self.build / "Release"
        stand_in_build(release, self.tree, self.commit)
        # the build directory is the one above it, which has the qmods
        shutil.rmtree(release / "qlib-qmod")
        (release / "CMakeCache.txt").unlink()
        self.command_outputs("Debug/gen.stamp", when=LATER + 10)
        self.command_outputs("Release/gen.stamp")
        result = self.run_runner(QORE_BINARY=str(release / "qore"), LIBQORE_BINARY=str(release / "libqore.so"))
        self.assert_refused(result, "    cmake/Write.cmake")
        self.assertNotIn("cmake/Unused.cmake", result.output)
        self.command_outputs("Release/gen.stamp", when=LATER + 10)
        self.command_outputs("Debug/gen.stamp")
        self.assert_runs(self.run_runner(QORE_BINARY=str(release / "qore"), LIBQORE_BINARY=str(release / "libqore.so")))
        # the qore of the build directory itself: the default configuration (Debug)
        self.assert_refused(self.run_runner(), "    cmake/Write.cmake")

    def test_a_configure_after_the_change_of_a_script_does_not_hide_it(self):
        # a file that CMake read and that a command depends on is compared with the configuration and with the outputs:
        # a configure after the change, without a build, is not enough
        self.makefile_inputs(self.script, targets=("CMakeFiles/gen.dir",))
        self.build_make("CMakeFiles/gen.dir", [("gen/out.h", self.script)])
        self.command_outputs("gen/out.h")
        os.utime(self.build / "CMakeFiles/Makefile.cmake", (LATER + 10, LATER + 10))
        self.assert_refused(self.run_runner(), "    cmake/Write.cmake")
        self.command_outputs("gen/out.h", when=LATER + 10)
        self.assert_runs(self.run_runner())

    def test_a_cmake_file_is_compared_with_the_file_that_the_generator_writes_at_each_configure(self):
        # CMake writes CMakeCache.txt only when the cache changes: a configure after a change of a file that CMake reads
        # leaves it older than the change, and writes CMakeFiles/Makefile.cmake or build.ninja (issue #7902)
        self.cmake_files()
        for kind in ("make", "ninja"):
            if kind == "make":
                self.makefile_inputs(self.tree / "cmake/Foo.cmake")
                generated = self.build / "CMakeFiles/Makefile.cmake"
            else:
                generated.unlink()
                self.ninja_inputs(self.tree / "cmake/Foo.cmake")
                generated = self.build / "build.ninja"
            self.assert_refused(self.run_runner(), "    cmake/Foo.cmake")
            os.utime(generated, (LATER + 10, LATER + 10))
            self.assert_runs(self.run_runner())
            # a newer CMakeCache.txt does not count where the generator's file is older
            os.utime(generated, (BUILD_TIME, BUILD_TIME))
            os.utime(self.build / "CMakeCache.txt", (LATER + 10, LATER + 10))
            self.assert_refused(self.run_runner(), "    cmake/Foo.cmake")
            os.utime(self.build / "CMakeCache.txt", (BUILD_TIME, BUILD_TIME))


class BuildMatchSpaceTest(BuildMatchFixture):
    """A tree whose path has a space, a "#" and a "$", which depfiles escape (the tests of such a tree do not run: the
    runner's commands do not quote every path, but the check does)"""

    TREE_NAME = "a tree #1 $x"

    def test_depfiles_are_read_in_a_tree_whose_path_has_a_space(self):
        self.depfile("lib/single-compilation-unit.cpp.o", "lib/a.cpp")
        (self.tree / "lib/dead.cpp").write_text("// dead\n")
        git(self.tree, "add", "lib/dead.cpp")
        os.utime(self.tree / "lib/dead.cpp", (LATER, LATER))
        (self.tree / "lib/a.cpp").write_text("int a = 10;\n")
        os.utime(self.tree / "lib/a.cpp", (LATER, LATER))
        result = self.run_runner()
        self.assert_refused(result, "    lib/a.cpp")
        self.assertNotIn("lib/dead.cpp", result.output)


    def test_cmake_inputs_are_read_in_a_tree_whose_path_has_a_space(self):
        # Makefile.cmake quotes the path, build.ninja escapes " ", ":" and "$" (issue #7900)
        self.cmake_files()
        self.makefile_inputs(self.tree / "cmake/Foo.cmake")
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Foo.cmake")
        self.assertNotIn("cmake/record.txt", result.output)
        (self.build / "CMakeFiles/Makefile.cmake").unlink()
        self.ninja_inputs(self.tree / "cmake/Foo.cmake", wrap=True)
        result = self.run_runner()
        self.assert_refused(result, "    cmake/Foo.cmake")
        self.assertNotIn("cmake/record.txt", result.output)

    def test_scripts_of_commands_are_found_in_a_tree_whose_path_has_a_space(self):
        # a script and an output whose paths have what make escapes (" ", "#", "$", "=") and what Ninja escapes (" ",
        # ":", "$"), in a target directory with a space (issue #7902); the tests of this tree do not run, so the check
        # that accepts the script once its output is newer is shown by the output only
        self.command_scripts("W r#1=$x:y.cmake", "Unused.cmake")
        script = self.tree / "cmake/W r#1=$x:y.cmake"
        output = "gen dir/out #1=2 $y:z.h"
        for kind in ("make", "ninja"):
            self.command_outputs(output)
            if kind == "make":
                self.makefile_inputs(targets=("gen dir/CMakeFiles/gen.dir",))
                self.build_make("gen dir/CMakeFiles/gen.dir", [(output, script)])
            else:
                (self.build / "CMakeFiles/Makefile.cmake").unlink()
                self.ninja_inputs(statements=("build %s | ${cmake_ninja_workdir}%s: CUSTOM_COMMAND %s"
                                              % (ninja_escape(output), ninja_escape(output), ninja_escape(script)),))
            result = self.run_runner()
            self.assert_refused(result, "    cmake/W r#1=$x:y.cmake")
            self.assertNotIn("cmake/Unused.cmake", result.output)
            self.command_outputs(output, when=LATER + 10)
            result = self.run_runner()
            self.assertNotIn("MISMATCH", result.output, kind)
            self.assertNotIn("cmake/W r#1=$x:y.cmake", result.output, kind)

    def test_command_lines_are_split_as_the_shell_splits_them_in_a_tree_whose_path_has_a_space(self):
        # a target that runs in every build: the script and the stamp in double quotes, as CMake quotes them, with a
        # space, "#", "$", a single and a double quote; in make "$" is "$$", in Ninja too (issue #7902)
        self.command_scripts("W r#1=$x:y.cmake", "Unused.cmake")
        script = self.tree / "cmake/W r#1=$x:y.cmake"
        stamp = "st 'q' \"d\" $1.stamp"
        lines = ["/usr/bin/cmake -P %s" % shell_quote(script),
                 "/usr/bin/cmake -E touch %s" % shell_quote(self.build / stamp)]
        for kind in ("make", "ninja"):
            self.command_outputs(stamp)
            if kind == "make":
                self.makefile_inputs(targets=("CMakeFiles/always.dir",))
                self.build_make("CMakeFiles/always.dir", [("CMakeFiles/always", None)],
                                [line.replace("$", "$$") for line in lines])
            else:
                (self.build / "CMakeFiles/Makefile.cmake").unlink()
                command = " && ".join(lines).replace("$", "$$")
                self.ninja_inputs(statements=("build CMakeFiles/always | ${cmake_ninja_workdir}CMakeFiles/always: "
                                              "CUSTOM_COMMAND\n  COMMAND = %s" % command,))
            result = self.run_runner()
            self.assert_refused(result, "    cmake/W r#1=$x:y.cmake")
            self.assertNotIn("cmake/Unused.cmake", result.output)
            self.command_outputs(stamp, when=LATER + 10)
            result = self.run_runner()
            self.assertNotIn("MISMATCH", result.output, kind)
            self.assertNotIn("cmake/W r#1=$x:y.cmake", result.output, kind)


class BuildCheckRetryTest(unittest.TestCase):
    """qore#7615: a run that ends because the comparison of the tree with the build did not finish in time says nothing
    about the tests, so the CI jobs run it again"""

    def test_the_ci_retries_the_exit_code_of_a_comparison_that_did_not_finish_in_time(self):
        ci = (ROOT / ".gitlab-ci.yml").read_text()
        default = re.search(r"(?ms)^default:\n(.*?)^\S", ci)
        self.assertIsNotNone(default, "the CI configuration has a default section")
        retry = re.search(r"(?ms)^  retry:\n(.*?)^  \S", default.group(1))
        self.assertIsNotNone(retry, "the default section has a retry")
        # a failure of the runner itself, and its end while it runs the job, say nothing about the tests
        when = re.search(r"(?m)^    when: \[([a-z_, ]+)\]$", retry.group(1))
        self.assertIsNotNone(when, "the default retry lists its reasons")
        self.assertEqual({"runner_system_failure", "runner_interrupted"}, set(re.split(r", *", when.group(1))))
        codes = re.search(r"(?m)^    exit_codes: \[([0-9, ]+)\]$", retry.group(1))
        self.assertIsNotNone(codes, "the default retry names exit codes")
        # the code that run_tests.sh gives for such a run
        runner = re.search(r'(?s)echo "\*\*\* BUILD CHECK FAILED:.*?Exiting\. \*\*\*"\n\s+exit (\d+)\n',
                           RUN_TESTS.read_text())
        self.assertIsNotNone(runner, "run_tests.sh ends a failed comparison with an exit code")
        self.assertIn(int(runner.group(1)), [int(code) for code in codes.group(1).split(",")])
        # a failure of the runner's own checks (the code 1) is not retried
        self.assertNotIn(1, [int(code) for code in codes.group(1).split(",")])


if __name__ == "__main__":
    unittest.main()
