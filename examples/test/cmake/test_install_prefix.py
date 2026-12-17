#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Checks that "cmake --install --prefix <dir>" installs Qore below <dir> (qore#7849).

The install destinations are relative to the install prefix, so that the prefix given at install time relocates the
installation; before, most of them were absolute paths of the prefix given at configure time, and "--prefix" did not
apply to them.  The build tree's components that hold the core installation (qore-bootstrap: the programs, the
library, the headers, the CMake package files, the module sources, the catalogs and the metadata; and the unnamed
component: aot-link.conf) are installed into a temporary prefix, and every file installed, as the install manifests
and the install log name them, must be below it.  aot-link.conf must name the library directory of the install-time
prefix, and the installed QoreConfig.cmake must take its paths from its own location. With install RPATH enabled,
the installed executables must find libqore in that prefix and a consumer must extract metadata from a sample module.
The AOT-compiled modules (qore-qlib-aot) use the same relative directories; they are not installed here, as they are
large.

A relocated installation finds its modules below its new prefix by the install marker beside the library
(qore#8434): the tests install and copy real installations, and compile qore_relocated_dirs.h into fixtures that
check the rule against installed, build-tree, linked, copied and mismatched layouts.

The install runs the build tree's install script as "cmake --install --prefix <dir> --component <c>" does, from a
copy whose install manifest is written to the test's temporary directory: the script writes it into the build tree,
which the user that runs the test may not be allowed to write (the CI jobs build as root and test as another user).
The install rules themselves are the build tree's: the copy includes the scripts of the subdirectories by their
absolute paths.  A configured prefix that is empty (the macOS CI job configures with -DCMAKE_INSTALL_PREFIX=) is the
root directory, below which the temporary prefix always is, so the checks against it are not made then.

The modules that qcc links name no directory of the build tree or of the installation that linked them, and load in
a moved installation with the libqore of that installation only (qore#9453): on ELF platforms by the soname of libqore,
on macOS by its install name (@rpath/libqore.<n>.dylib), which dyld matches to the libqore that is already loaded.  On
macOS the images that a process maps are read with dyld's API (_dyld_register_func_for_add_image() in a library that
the test inserts, _dyld_get_image_name() in an embedding host that the test compiles), and not from dyld's trace, whose
format is not stable.

The test needs a configured and built Qore build tree (QORE_TEST_BUILD_DIR, or build/ in this tree), and is skipped
without one.
"""
import json
import os
import platform
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
BUILD_DIR = Path(os.environ.get("QORE_TEST_BUILD_DIR", str(ROOT / "build")))
COMPONENTS = ("qore-bootstrap", "Unspecified")
# the install marker of the fixtures that compile qore_relocated_dirs.h (qore#8434): its name and the version that
# the fixtures give the resolver
MARKER_NAME = "libqore-20.install"
MARKER_VERSION = "3.0.0"


def marker_content(rel_libdir, version=MARKER_VERSION):
    """Returns the content of an install marker as "cmake --install" writes it"""
    return f"qore-install 1 {version} {rel_libdir}\n"


# Mach-O load commands that name a library that the file depends on
MACHO_DEPENDENCY_COMMANDS = ("LC_LOAD_DYLIB", "LC_LOAD_WEAK_DYLIB", "LC_REEXPORT_DYLIB", "LC_LOAD_UPWARD_DYLIB")

# a library that writes the path of every image loaded in the process, as it is loaded, to the file that
# QORE_TEST_IMAGE_LIST names (an image that is unloaded later stays listed); inserted with DYLD_INSERT_LIBRARIES.  It
# removes the variable from the environment, so that child processes neither list their images nor overwrite the
# list, and a forked child that does not exec writes nothing
IMAGE_LIST_SOURCE = r"""
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
static FILE* image_list;
static pid_t image_list_pid;
static void add_image(const struct mach_header* mh, intptr_t slide) {
    (void)slide;
    Dl_info info;
    if (!image_list || getpid() != image_list_pid) {
        return;
    }
    if (dladdr(mh, &info) && info.dli_fname) {
        fprintf(image_list, "%s\n", info.dli_fname);
    } else {
        // listed all the same, so that a missing image can be told from one without a name
        fprintf(image_list, "unnamed image %p\n", (const void*)mh);
    }
    fflush(image_list);
}
__attribute__((constructor)) static void init_image_list(void) {
    const char* path = getenv("QORE_TEST_IMAGE_LIST");
    if (!path) {
        return;
    }
    // close-on-exec: a child that execs does not inherit the list
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    image_list = fd < 0 ? NULL : fdopen(fd, "w");
    if (fd >= 0 && !image_list) {
        close(fd);
    }
    unsetenv("QORE_TEST_IMAGE_LIST");
    unsetenv("DYLD_INSERT_LIBRARIES");
    if (image_list) {
        image_list_pid = getpid();
        // called at once for every image already loaded, then for each image as it is loaded
        _dyld_register_func_for_add_image(add_image);
    }
}
"""

# an embedding host without a runpath: opens each argument with dlopen() in turn and stops at the first that fails,
# then prints the images loaded in the process
EMBEDDING_HOST_SOURCE = r"""
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <stdint.h>
#include <stdio.h>
int main(int argc, char** argv) {
    int rc = 0;
    for (int i = 1; i < argc; ++i) {
        void* handle = dlopen(argv[i], RTLD_NOW | RTLD_GLOBAL);
        printf("%s %s\n", handle ? "LOADED" : "FAILED", argv[i]);
        if (!handle) {
            rc = 1;
            break;
        }
    }
    for (uint32_t i = 0, n = _dyld_image_count(); i < n; ++i) {
        const char* name = _dyld_get_image_name(i);
        if (name) {
            printf("IMAGE %s\n", name);
        }
    }
    return rc;
}
"""


def macho_load_command_strings(path):
    """Returns (command, string) for each load command of a Mach-O file that names a library or a directory"""
    out = subprocess.run(["otool", "-l", str(path)], text=True, capture_output=True, check=True).stdout
    result = []
    command = None
    for line in out.splitlines():
        match = re.match(r"^\s*cmd (LC_\w+)$", line)
        if match:
            command = match.group(1)
            continue
        match = re.match(r"^\s*(?:name|path) (.*) \(offset \d+\)$", line)
        if match and command:
            result.append((command, match.group(1)))
    return result


def macho_install_name(path):
    """Returns the install name (LC_ID_DYLIB) of a Mach-O library"""
    names = [value for command, value in macho_load_command_strings(path) if command == "LC_ID_DYLIB"]
    return names[0] if len(names) == 1 else None


def classify_macho_libqore_install_name(name, library):
    """Classifies the install name (LC_ID_DYLIB) of the build tree's libqore, the name its modules depend on

    Returns "rpath" for @rpath/libqore.<n>.dylib, the name that the Qore build gives libqore (INSTALL_NAME_DIR "@rpath"
    with CMAKE_MACOSX_RPATH; CMAKE_SKIP_RPATH and CMAKE_SKIP_INSTALL_RPATH do not change it, by policy CMP0068), and
    "absolute" for an absolute path that is this library (a build tree configured with CMAKE_MACOSX_RPATH=OFF names
    it so); raises ValueError for anything else, a relative name included.
    """
    if not name:
        raise ValueError(f"{library} has no install name")
    if re.fullmatch(r"@rpath/libqore\.\d+\.dylib", name):
        return "rpath"
    if os.path.isabs(name) and os.path.realpath(name) == os.path.realpath(library):
        return "absolute"
    raise ValueError(f"unexpected install name of {library}: {name}")


@unittest.skipUnless((BUILD_DIR / "cmake_install.cmake").is_file() and (BUILD_DIR / "CMakeCache.txt").is_file(),
                     f"no configured Qore build tree in {BUILD_DIR} (QORE_TEST_BUILD_DIR)")
class InstallPrefixTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-install-prefix-")
        self.addCleanup(temporary.cleanup)
        self.tmp = Path(os.path.realpath(temporary.name))
        # the real path, as the manifests name it
        self.prefix = self.tmp / "prefix"
        cache = (BUILD_DIR / "CMakeCache.txt").read_text(errors="replace")
        paths = dict(re.findall(r"^(CMAKE_INSTALL_PREFIX|CMAKE_HOME_DIRECTORY|CMAKE_CACHEFILE_DIR):[^=\n]+=(.*)$",
                                cache, re.M))
        # Distro packages deliberately omit install RPATH and resolve libqore through the system loader cache.
        self.skip_rpath = bool(re.search(r"^CMAKE_SKIP_(?:INSTALL_)?RPATH:BOOL=(?:ON|YES|TRUE|1)$",
                                        cache, re.M | re.I))
        # the only setting that gives the build tree's libqore an absolute Mach-O install name (MachoInstallNameTest);
        # a cache entry given with -D and no type is UNINITIALIZED
        self.macosx_rpath_off = bool(re.search(r"^CMAKE_MACOSX_RPATH:[A-Z]+=(?:OFF|NO|FALSE|N|0)$", cache,
                                               re.M | re.I))
        configured = paths["CMAKE_INSTALL_PREFIX"]
        self.project_trees = {BUILD_DIR.resolve(), Path(paths["CMAKE_HOME_DIRECTORY"]),
                              Path(paths["CMAKE_CACHEFILE_DIR"])}
        # the configured prefix without its trailing slashes; empty for the root directory
        self.configured = configured.rstrip("/")
        if self.configured:
            self.assertFalse(str(self.prefix).startswith(self.configured + "/"),
                             "the temporary prefix is not below the configured one")

    def install_script(self):
        """Returns a copy of the build tree's install script that writes its manifest to the temporary directory"""
        text = (BUILD_DIR / "cmake_install.cmake").read_text()
        pattern = re.compile(r'file\(WRITE "[^"\n]*/\$\{CMAKE_INSTALL_MANIFEST\}"')
        self.assertEqual(1, len(pattern.findall(text)), "the install script writes one install manifest")
        manifests = self.tmp / "manifests"
        manifests.mkdir()
        text = pattern.sub(lambda m: f'file(WRITE "{manifests}/${{CMAKE_INSTALL_MANIFEST}}"', text)
        script = self.tmp / "cmake_install.cmake"
        script.write_text(text)
        return script, manifests

    def install(self):
        script, manifests = self.install_script()
        installed = []
        log = ""
        for component in COMPONENTS:
            # as "cmake --install <build> --prefix <prefix> --component <component>"
            result = subprocess.run(["cmake", f"-DCMAKE_INSTALL_PREFIX={self.prefix}",
                                     f"-DCMAKE_INSTALL_COMPONENT={component}", "-P", str(script)],
                                    text=True, capture_output=True, timeout=1800)
            self.assertEqual(0, result.returncode, f"{component}: {result.stdout[-4000:]}{result.stderr[-4000:]}")
            log += result.stdout
            manifest = manifests / f"install_manifest_{component}.txt"
            self.assertTrue(manifest.is_file(), f"{component}: the install wrote its manifest")
            installed += manifest.read_text().splitlines()
        return installed, log

    def test_everything_below_the_prefix(self):
        installed, log = self.install()
        self.assertTrue(installed, "files are installed")
        root = str(self.prefix) + "/"
        outside = [path for path in installed if not path.startswith(root)]
        self.assertEqual([], outside[:20], f"{len(outside)} of {len(installed)} files are installed outside the prefix")
        # the paths that the install reports, also those of the install scripts that write files themselves
        reported = re.findall(r"^-- (?:Installing|Up-to-date): (.*)$", log, re.M)
        self.assertEqual([], [path for path in reported if not path.startswith(root)][:20],
                         "the install reports no path outside the prefix")
        # nothing is written below the configured prefix (the root directory, when it is empty, holds everything)
        if self.configured:
            self.assertEqual([], [path for path in installed if path.startswith(self.configured + "/")])

        # aot-link.conf names the library directory of the install-time prefix
        confs = list(self.prefix.glob("**/qore/aot-link.conf"))
        self.assertEqual(1, len(confs), f"one aot-link.conf: {confs}")
        libdir = [line for line in confs[0].read_text().splitlines() if line.startswith("libdir=")]
        self.assertEqual(1, len(libdir))
        installed_libdir = Path(libdir[0][len("libdir="):])
        self.assertIn(self.prefix, installed_libdir.parents)
        self.assertTrue(installed_libdir.is_dir(), "the library directory exists")

        # the installed QoreConfig.cmake takes its paths from its location, not from the configured prefix
        configs = list(self.prefix.glob("**/cmake/Qore/QoreConfig.cmake"))
        self.assertEqual(1, len(configs), f"one QoreConfig.cmake: {configs}")
        text = configs[0].read_text()
        self.assertIn('get_filename_component(_qore_install_prefix "${CMAKE_CURRENT_LIST_DIR}/', text)
        # loaded through a linked directory, it looks for its headers to find its real prefix (qore#8403)
        self.assertIn('/qore/Qore.h")', text)
        for tree in self.project_trees:
            # Match the directory itself or one of its children, allowing similarly named sibling directories.
            tree_path = r"""(?<![^"'(=;\s])""" + re.escape(tree.as_posix()) + r"""(?=[/;"')\s]|$)"""
            self.assertNotRegex(text, tree_path,
                                f"the installed QoreConfig.cmake refers to the project tree {tree}")

        # Read the installed package as a consumer. Qore's SDK paths must relocate, but paths of external
        # dependencies, such as /usr/lib/llvm-21/include when configured with prefix /usr, need not.
        probe = self.tmp / "CMakeLists.txt"
        probe.write_text('''cmake_minimum_required(VERSION 3.14)
project(CheckInstalledQore NONE)
include("${config}")
if(expect_metadata)
    if(NOT QORE_QM_METADATA_EXECUTABLE)
        message(FATAL_ERROR "The relocated QoreApiMetadata::toJson() probe failed")
    endif()
    qore_extract_qm_metadata(prefix-test PrefixTest.qm)
endif()
foreach(var QORE_INCLUDE_DIR QORE_LIBRARY QORE_EXECUTABLE QORE_QPP_EXECUTABLE QORE_QCC_EXECUTABLE
            QORE_CMAKE_DIR QORE_MODULES_DIR QORE_USER_MODULES_DIR QORE_CATALOG_DIR QORE_METADATA_DIR)
    file(RELATIVE_PATH rel "${prefix}" "${${var}}")
    if(IS_ABSOLUTE "${rel}" OR rel STREQUAL ".." OR rel MATCHES "^[.][.]/")
        message(FATAL_ERROR "${var} points outside the relocated Qore installation: ${${var}}")
    endif()
endforeach()
''')
        (self.tmp / "PrefixTest.qm").write_text("public namespace PrefixTest { public const Answer = 42; }\n")
        env = os.environ.copy()
        # Let the relocated executable find its shared library and modules without any environment override (qore#8434).
        env.pop("QORE_MODULE_DIR", None)
        env.pop("QORE_MODULE_DIR_ONLY", None)
        if sys.platform.startswith("linux"):
            env.pop("LD_LIBRARY_PATH", None)
        elif sys.platform == "darwin":
            env.pop("DYLD_LIBRARY_PATH", None)
            env.pop("DYLD_FALLBACK_LIBRARY_PATH", None)
        if not self.skip_rpath:
            for name in ("qore", "qcc"):
                exe = next(Path(f) for f in installed if Path(f).name == name and Path(f).is_file())
                if sys.platform.startswith("linux"):
                    libs = subprocess.check_output(["ldd", exe], env=env, text=True)
                    match = re.search(r"^\s*libqore\.so[^ ]* => (.+?) \(", libs, re.M)
                    self.assertIsNotNone(match, libs)
                    self.assertEqual(installed_libdir.resolve(), Path(match[1]).resolve().parent, str(exe))
                elif sys.platform == "darwin":
                    commands = subprocess.check_output(["otool", "-l", exe], text=True)
                    rel = os.path.relpath(installed_libdir, exe.parent)
                    expected = "@loader_path" if rel == "." else f"@loader_path/{rel}"
                    self.assertIn(expected, re.findall(r"^\s*path (.+) \(offset \d+\)$", commands, re.M), str(exe))
        result = subprocess.run(["cmake", "-S", str(self.tmp), "-B", str(self.tmp / "consumer-build"),
                                 f"-Dconfig={configs[0]}", f"-Dprefix={self.prefix}",
                                 f"-Dexpect_metadata={'OFF' if self.skip_rpath else 'ON'}"],
                                text=True, capture_output=True, timeout=60, env=env)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        if not self.skip_rpath:
            build = self.tmp / "consumer-build"
            result = subprocess.run(["cmake", "--build", build, "--target", "prefix-test-qm-metadata"],
                                    text=True, capture_output=True, timeout=60, env=env)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            metadata = json.loads((build / "PrefixTest.qm.meta.json").read_text())
            self.assertIn("PrefixTest", [ns["name"] for ns in metadata["data"]["namespaces"]])

    def test_aot_modules_name_no_build_tree(self):
        """The AOT-compiled modules name no directory of the build tree in their dynamic section (qore#9453)

        qcc links them, and the install copies them as they are (CMake rewrites the runpaths of its own targets only),
        so a runpath to the build tree's libqore stayed in every installed module; a module needs none, as libqore,
        which loads it, is always loaded before it.  On macOS the module depends on libqore by its install name
        (@rpath/libqore.<n>.dylib), which dyld matches to the loaded libqore without a runpath.
        """
        if sys.platform == "darwin":
            self.check_aot_modules_macho()
            return
        if not sys.platform.startswith("linux"):
            self.skipTest("the dynamic section is checked on ELF and Mach-O platforms")
        readelf = shutil.which("readelf")
        if not readelf:
            self.skipTest("no readelf to read the dynamic section")
        modules = sorted((BUILD_DIR / "qlib-qmod").glob("**/*.qmod"))
        if not modules:
            self.skipTest(f"no AOT-compiled modules in {BUILD_DIR / 'qlib-qmod'}")
        trees = sorted({str(tree) for tree in self.project_trees} | {str(BUILD_DIR.resolve())})
        named = []
        for module in modules:
            dynamic = subprocess.run([readelf, "-d", str(module)], text=True, capture_output=True, check=True).stdout
            self.assertIn("libqore.so", dynamic, f"{module}: needs libqore")
            # a runpath that the link configuration gives on purpose is kept (test_native_build_config checks that
            # qcc gives none by default); only a directory of the source or build tree is an error, in an entry of
            # the dynamic section or a string of the dynamic string table that a removed entry left behind
            strings = subprocess.run([readelf, "--string-dump=.dynstr", str(module)], text=True, capture_output=True,
                                     check=True).stdout
            for line in dynamic.splitlines() + strings.splitlines():
                if any(tree in line for tree in trees):
                    named.append(f"{module}: {line.strip()}")
        self.assertEqual([], named[:20], f"{len(named)} dynamic entries of {len(modules)} modules")

    def test_moved_install_loads_qcc_module(self):
        """A module that qcc links loads in a moved installation without the build tree (qore#9453)

        The installation is moved to another prefix and the original one is removed; the moved qore loads a module
        that the build tree's qcc linked, and the process maps libqore of the moved prefix only: no file of the build
        tree is loaded.  On macOS also a module that the installed qcc linked, in a directory of its own and loading
        the first one, as an external module does; see check_moved_install_macho().
        """
        if not (sys.platform.startswith("linux") or sys.platform == "darwin"):
            self.skipTest("the files that the process maps are read on Linux and macOS")
        if self.skip_rpath:
            self.skipTest("install RPATH is disabled in this build")
        qcc = BUILD_DIR / "qcc"
        if not qcc.is_file():
            self.skipTest(f"no qcc in {BUILD_DIR}")
        if sys.platform == "darwin":
            self.check_moved_install_macho(qcc)
            return
        installed, _ = self.install()
        qore_rel = next(Path(f) for f in installed if Path(f).name == "qore" and Path(f).is_file()).relative_to(
            self.prefix)
        moved = self.tmp / "moved"
        shutil.copytree(self.prefix, moved, symlinks=True)
        shutil.rmtree(self.prefix)

        modules = self.tmp / "modules"
        modules.mkdir()
        source = self.tmp / "MovedProbe.qm"
        source.write_text('%modern\nmodule MovedProbe { version = "1.0"; desc = "probe"; author = "test"; '
                          'url = "https://qore.org"; license = "MIT"; }\npublic int sub answer() { return 42; }\n')
        result = subprocess.run([str(qcc), "-m", "-o", str(modules / "MovedProbe.qmod"), str(source)], text=True,
                                capture_output=True, timeout=600)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

        env = {k: v for k, v in os.environ.items()
               if not k.startswith("QORE_") and not k.startswith("LD_")}
        env["QORE_MODULE_DIR"] = str(modules)
        env["QORE_MODULE_DIR_ONLY"] = "1"
        # the files that the process maps once the module is loaded: the dynamic loader's own trace is not portable
        # (musl has none)
        result = subprocess.run([str(moved / qore_rel), "-n", "-l", "MovedProbe", "-e",
                                 'printf("%d\\n", answer()); print(ReadOnlyFile::readTextFile("/proc/self/maps"));'],
                                env=env, text=True, capture_output=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout[-4000:] + result.stderr[-4000:])
        lines = result.stdout.splitlines()
        self.assertEqual("42", lines[0])
        mapped = sorted({line.split(None, 5)[5] for line in lines[1:] if len(line.split(None, 5)) == 6
                         and line.split(None, 5)[5].startswith("/")})
        trees = sorted({str(tree) for tree in self.project_trees} | {str(BUILD_DIR.resolve())})
        self.assertEqual([], [path for path in mapped if any(path.startswith(tree + "/") for tree in trees)],
                         "the process maps no file of the build tree")
        libqore = [path for path in mapped if Path(path).name.startswith("libqore.so")]
        self.assertEqual(1, len(libqore), "\n".join(mapped))
        self.assertTrue(Path(libqore[0]).resolve().is_relative_to(moved.resolve()),
                        f"libqore is loaded from the moved installation: {libqore[0]}")
        self.assertIn(str((modules / "MovedProbe.qmod").resolve()), {str(Path(path).resolve()) for path in mapped},
                      "the module is loaded")

    def project_tree_strings(self):
        """Returns the directories of the source and build trees, as strings"""
        return sorted({str(tree) for tree in self.project_trees} | {str(BUILD_DIR.resolve())})

    def macho_module_errors(self, module, libqore_name, directories):
        """Returns the errors in the load commands of a module that qcc linked (qore#9453)

        The module depends on libqore by its install name, has no runpath (LC_RPATH), and names none of the given
        directories in another load command.  The dependency on libqore is not checked against the directories: when
        libqore's install name is the absolute path of the build tree's library (CMAKE_MACOSX_RPATH=OFF), the module
        depends on it by that path, which check_aot_modules_macho() reports as a skip.
        """
        commands = macho_load_command_strings(module)
        errors = []
        dependencies = [value for command, value in commands if command in MACHO_DEPENDENCY_COMMANDS]
        if libqore_name not in dependencies:
            errors.append(f"{module}: no dependency on {libqore_name}: {dependencies}")
        errors += [f"{module}: {command} {value}" for command, value in commands if command == "LC_RPATH"]
        errors += [f"{module}: {command} {value}" for command, value in commands if command != "LC_RPATH"
                   and not (command in MACHO_DEPENDENCY_COMMANDS and value == libqore_name)
                   and any(value == d or value.startswith(d + "/") for d in directories)]
        return errors

    def check_aot_modules_macho(self):
        """The Mach-O branch of test_aot_modules_name_no_build_tree()"""
        if not shutil.which("otool"):
            self.skipTest("no otool to read the load commands")
        libraries = sorted(BUILD_DIR.glob("libqore.*.dylib"))
        self.assertTrue(libraries, f"a libqore in {BUILD_DIR}")
        libqore_name = macho_install_name(libraries[0])
        self.assertTrue(libqore_name, f"the install name of {libraries[0]}")
        # libqore keeps its @rpath install name with CMAKE_SKIP_RPATH and CMAKE_SKIP_INSTALL_RPATH
        # (MachoInstallNameTest)
        try:
            kind = classify_macho_libqore_install_name(libqore_name, libraries[0])
        except ValueError as err:
            self.fail(str(err))
        if kind == "absolute" and not self.macosx_rpath_off:
            self.fail(f"{libraries[0]} has the absolute install name {libqore_name}, but CMAKE_MACOSX_RPATH is not "
                      "OFF in the build's cache")
        # every module, also those in a directory of their own
        modules = sorted((BUILD_DIR / "qlib-qmod").glob("**/*.qmod"))
        if not modules:
            self.skipTest(f"no AOT-compiled modules in {BUILD_DIR / 'qlib-qmod'}")
        errors = []
        for module in modules:
            errors += self.macho_module_errors(module, libqore_name, self.project_tree_strings())
        self.assertEqual([], errors[:20], f"{len(errors)} errors in {len(modules)} modules")
        if kind == "absolute":
            # the checks above passed, but the modules depend on the build tree's libqore by its absolute path, and
            # keep that dependency when they are installed
            self.skipTest(f"the modules depend on {libqore_name}, the build tree's libqore, by its absolute path "
                          "(libqore's install name with CMAKE_MACOSX_RPATH=OFF); not checked")

    def compile_c(self, source_text, output, *flags):
        """Compiles a C source with the system compiler, without a runpath"""
        source = output.with_suffix(".c")
        source.write_text(source_text)
        result = subprocess.run(["cc", "-o", str(output), str(source), *flags], text=True, capture_output=True,
                                timeout=120)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return output

    def check_moved_install_macho(self, build_qcc):
        """The Mach-O branch of test_moved_install_loads_qcc_module()

        Two modules: MovedProbe, linked by the build tree's qcc, and NestedProbe, linked by the installed qcc in a
        directory of its own (as an external module that is built against an installed Qore) and loading
        MovedProbe.  Neither has a runpath.  After the installation is moved and the original prefix removed:
        - the moved qore loads both, and the process has one libqore, the moved one, and no image of the source or
          build tree or of the original prefix (the images are read with dyld's API by an inserted library)
        - an embedding host without a runpath that opens the moved libqore by its path and then the modules loads
          them with that libqore
        - a module opened before any libqore loads no libqore: before qore#9453, its runpath loaded the build tree's
          or the original prefix's libqore beside the one that the process would load later
        - executables that qcc links with and without a runpath (AOTLinkConfig::emit_rpath, unchanged) load the moved
          libqore, given by DYLD_LIBRARY_PATH, and the modules with it; DYLD_LIBRARY_PATH is searched before the
          runpath, which names the build tree, so this checks the modules, not the executable's runpath (checked by
          its load commands above)
        """
        if not shutil.which("otool") or not shutil.which("cc"):
            self.skipTest("no otool or C compiler")
        installed, _ = self.install()

        def installed_file(name):
            return next(Path(f) for f in installed if Path(f).name == name and Path(f).is_file())
        qore_rel = installed_file("qore").relative_to(self.prefix)
        installed_qcc = installed_file("qcc")
        libqore = next(Path(f) for f in installed if re.fullmatch(r"libqore\.\d+\.dylib", Path(f).name)
                       and Path(f).is_file() and not Path(f).is_symlink())
        libqore_rel = libqore.relative_to(self.prefix)
        libqore_name = macho_install_name(libqore)
        self.assertRegex(libqore_name or "", r"^@rpath/libqore\.\d+\.dylib$", f"the install name of {libqore}")

        # a clean environment: no module path, library path or link configuration of the caller
        base_env = {k: v for k, v in os.environ.items()
                    if not k.startswith("QORE_") and not k.startswith("DYLD_")}

        modules = self.tmp / "modules"
        (modules / "NestedProbe").mkdir(parents=True)
        moved_probe = modules / "MovedProbe.qmod"
        nested_probe = modules / "NestedProbe" / "NestedProbe.qmod"
        sources = self.tmp / "src"
        sources.mkdir()
        header = 'version = "1.0"; desc = "probe"; author = "test"; url = "https://qore.org"; license = "MIT";'
        (sources / "MovedProbe.qm").write_text(f'%modern\nmodule MovedProbe {{ {header} }}\n'
                                               'public int sub answer() { return 42; }\n')
        (sources / "NestedProbe.qm").write_text(f'%modern\n%requires MovedProbe\nmodule NestedProbe {{ {header} }}\n'
                                                'public int sub nested() { return answer() + 1; }\n')
        (sources / "use.q").write_text('%modern\n%requires MovedProbe\n%requires NestedProbe\n'
                                       'printf("%d %d\\n", answer(), nested());\n')
        compile_env = dict(base_env, QORE_MODULE_DIR=f"{modules}:{modules / 'NestedProbe'}")

        def qcc_run(qcc, *args, env=compile_env):
            result = subprocess.run([str(qcc), *args], env=env, text=True, capture_output=True, timeout=900)
            self.assertEqual(0, result.returncode, f"{qcc} {args}: {result.stdout[-4000:]}{result.stderr[-4000:]}")

        qcc_run(build_qcc, "-m", "-o", str(moved_probe), str(sources / "MovedProbe.qm"))
        qcc_run(installed_qcc, "-m", "-o", str(nested_probe), str(sources / "NestedProbe.qm"))
        # executables: the build tree's link configuration gives a runpath to its libqore; a copy without it
        build_conf = (BUILD_DIR / "aot-link.conf").read_text()
        self.assertRegex(build_conf, r"(?m)^emit_rpath=1$", "the build tree links executables with a runpath")
        no_rpath_conf = self.tmp / "aot-link-no-rpath.conf"
        no_rpath_conf.write_text(re.sub(r"(?m)^emit_rpath=1$", "emit_rpath=0", build_conf))
        exe_rpath = self.tmp / "use-rpath"
        exe_no_rpath = self.tmp / "use-no-rpath"
        qcc_run(build_qcc, "-o", str(exe_rpath), str(sources / "use.q"))
        qcc_run(build_qcc, "-o", str(exe_no_rpath), str(sources / "use.q"),
                env=dict(compile_env, QORE_AOT_LINK_CONF=str(no_rpath_conf)))

        image_list_lib = self.compile_c(IMAGE_LIST_SOURCE, self.tmp / "imagelist.dylib", "-dynamiclib")
        host = self.compile_c(EMBEDDING_HOST_SOURCE, self.tmp / "embedding-host")

        # the load commands: no runpath and no directory of the source or build tree or of the prefix in a module
        directories = self.project_tree_strings() + [str(self.prefix)]
        errors = []
        for module in (moved_probe, nested_probe):
            errors += self.macho_module_errors(module, libqore_name, directories)
        self.assertEqual([], errors)
        # executable policy: a runpath to the libqore of the build tree as configured, or none
        exe_rpaths = [value for command, value in macho_load_command_strings(exe_rpath) if command == "LC_RPATH"]
        self.assertEqual([str(BUILD_DIR.resolve())], [str(Path(p).resolve()) for p in exe_rpaths], str(exe_rpath))
        self.assertEqual([], [value for command, value in macho_load_command_strings(exe_no_rpath)
                              if command == "LC_RPATH"], str(exe_no_rpath))

        moved = self.tmp / "moved"
        shutil.copytree(self.prefix, moved, symlinks=True)
        shutil.rmtree(self.prefix)
        moved_libqore = (moved / libqore_rel).resolve()
        forbidden = [str(Path(d).resolve()) for d in self.project_tree_strings()] + [str(self.prefix)]
        run_env = dict(base_env, QORE_MODULE_DIR=f"{modules}:{modules / 'NestedProbe'}", QORE_MODULE_DIR_ONLY="1")

        def check_images(images, what, expect_modules=True):
            images = [str(Path(image).resolve()) for image in images]
            self.assertEqual([], [image for image in images
                                  if any(image == d or image.startswith(d + "/") for d in forbidden)],
                             f"{what}: no image of the source or build tree or of the original prefix")
            libqores = [image for image in images if re.fullmatch(r"libqore\.\d+\.dylib", Path(image).name)]
            self.assertEqual([str(moved_libqore)], libqores, f"{what}: one libqore, the moved one")
            if expect_modules:
                for module in (moved_probe, nested_probe):
                    self.assertIn(str(module.resolve()), images, f"{what}: {module.name} is loaded")

        def run_listed(command, what, env):
            image_list = self.tmp / f"images-{what}.txt"
            env = dict(env, DYLD_INSERT_LIBRARIES=str(image_list_lib), QORE_TEST_IMAGE_LIST=str(image_list))
            result = subprocess.run(command, env=env, text=True, capture_output=True, timeout=120)
            self.assertEqual(0, result.returncode, f"{what}: {result.stdout[-4000:]}{result.stderr[-4000:]}")
            self.assertTrue(image_list.is_file(), f"{what}: the inserted library listed the images")
            check_images(image_list.read_text().splitlines(), what)
            return result.stdout

        out = run_listed([str(moved / qore_rel), "-n", "-l", "MovedProbe", "-l", "NestedProbe", "-e",
                          'printf("%d %d\\n", answer(), nested());'], "qore", run_env)
        self.assertEqual("42 43", out.strip())

        # an embedding host without a runpath loads the moved libqore by its path, then the modules
        result = subprocess.run([str(host), str(moved_libqore), str(moved_probe), str(nested_probe)], env=base_env,
                                text=True, capture_output=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        check_images([line[len("IMAGE "):] for line in result.stdout.splitlines() if line.startswith("IMAGE ")],
                     "embedding host")

        # a module opened before libqore: fails and loads no libqore (by the status and the images, not dyld's
        # message)
        for module in (moved_probe, nested_probe):
            result = subprocess.run([str(host), str(module)], env=base_env, text=True, capture_output=True,
                                    timeout=60)
            self.assertNotEqual(0, result.returncode, f"{module.name} opened without libqore: {result.stdout}")
            self.assertIn(f"FAILED {module}", result.stdout.splitlines())
            images = [line[len("IMAGE "):] for line in result.stdout.splitlines() if line.startswith("IMAGE ")]
            self.assertEqual([], [image for image in images if "libqore" in Path(image).name],
                             f"{module.name} opened without libqore loads no libqore")

        # executables with and without a runpath, with the moved libqore given by DYLD_LIBRARY_PATH
        for exe in (exe_rpath, exe_no_rpath):
            out = run_listed([str(exe)], exe.name, dict(run_env, DYLD_LIBRARY_PATH=str(moved_libqore.parent)))
            self.assertEqual("42 43", out.strip())

    def test_relocated_module_directories(self):
        """Two relocated copies of the same install each load their own modules and QoreApiMetadata (qore#8434)."""
        if self.skip_rpath:
            self.skipTest("install RPATH is disabled in this build")
        installed, _ = self.install()
        self.assertTrue(installed, "files are installed")

        # Copy the staged installation to a second independent prefix (no rebuild, no reinstall)
        prefix1 = self.prefix
        prefix2 = self.tmp / "prefix2"
        shutil.copytree(prefix1, prefix2, symlinks=True)

        # Locate the versioned user-module directory inside each prefix
        meta1 = next(prefix1.rglob("QoreApiMetadata.qm"))
        user_ver_rel = meta1.parent.parent.relative_to(prefix1)
        user_ver1 = prefix1 / user_ver_rel
        user_ver2 = prefix2 / user_ver_rel
        self.assertTrue(user_ver1.is_dir())
        self.assertTrue(user_ver2.is_dir())

        # Place a distinct module with the same name in each prefix
        for tag, udir in (("prefix1", user_ver1), ("prefix2", user_ver2)):
            (udir / "RelocProbe.qm").write_text(
                f"%modern\nmodule RelocProbe {{ version = \"1.0\"; desc = \"probe\"; author = \"test\"; url = \"\"; license = \"MIT\"; }}\n"
                f"public namespace RelocProbe {{ public string sub origin() {{ return \"{tag}\"; }} }}\n"
            )

        qore_rel = next(Path(f) for f in installed if Path(f).name == "qore" and Path(f).is_file()).relative_to(prefix1)
        env = os.environ.copy()
        env.pop("QORE_MODULE_DIR", None)
        env.pop("QORE_MODULE_DIR_ONLY", None)
        if sys.platform.startswith("linux"):
            env.pop("LD_LIBRARY_PATH", None)
        elif sys.platform == "darwin":
            env.pop("DYLD_LIBRARY_PATH", None)
            env.pop("DYLD_FALLBACK_LIBRARY_PATH", None)

        for tag, pfx, other in (("prefix1", prefix1, prefix2), ("prefix2", prefix2, prefix1)):
            qore = pfx / qore_rel
            # --module-path must report directories under pfx (not other, not configured prefix)
            mpath = subprocess.check_output([str(qore), "--module-path"], env=env, text=True, timeout=30).strip()
            for entry in mpath.split(os.pathsep):
                self.assertTrue(Path(entry).resolve().is_relative_to(pfx.resolve()),
                                f"{tag}: --module-path entry {entry!r} not under {pfx}")
                self.assertFalse(Path(entry).resolve().is_relative_to(other.resolve()),
                                 f"{tag}: --module-path entry {entry!r} leaked {other}")

            # RelocProbe must load from this prefix, never the other
            out = subprocess.check_output(
                [str(qore), "-n", "-e", '%modern\n%requires RelocProbe\nprintf("%s", RelocProbe::origin());'],
                env=env, text=True, timeout=30,
            )
            self.assertEqual(tag, out, f"{tag}: loaded wrong RelocProbe: {out!r}")

            # QoreApiMetadata and astparser must load from this prefix
            out = subprocess.check_output(
                [str(qore), "-n", "-e",
                 '%modern\n%requires QoreApiMetadata\nprintf("%s\\n%s", get_module_hash().QoreApiMetadata.filename, get_module_hash().astparser.filename);'],
                env=env, text=True, timeout=30,
            )
            meta_file, ast_file = out.splitlines()
            self.assertTrue(Path(meta_file).resolve().is_relative_to(pfx.resolve()),
                            f"{tag}: QoreApiMetadata loaded from {meta_file!r}, expected under {pfx}")
            self.assertTrue(Path(ast_file).resolve().is_relative_to(pfx.resolve()),
                            f"{tag}: astparser loaded from {ast_file!r}, expected under {pfx}")

            # get_qore_library_info() module dirs must point under this prefix
            info_json = subprocess.check_output(
                [str(qore), "-n", "-e",
                 '%modern\nhash<auto> i = get_qore_library_info();\n'
                 'printf("%s\\n%s\\n%s\\n%s", i.UserModuleVerDir, i.UserModuleDir, i.BinaryModuleVerDir, i.BinaryModuleDir);'],
                env=env, text=True, timeout=30,
            )
            for d in info_json.splitlines():
                self.assertTrue(Path(d).resolve().is_relative_to(pfx.resolve()),
                                f"{tag}: library info dir {d!r} not under {pfx}")

        # Explicit QORE_MODULE_DIR must still take precedence over relocated standard module directories
        override_dir = self.tmp / "override"
        override_dir.mkdir()
        (override_dir / "RelocProbe.qm").write_text(
            "%modern\nmodule RelocProbe { version = \"1.0\"; desc = \"override\"; author = \"test\"; url = \"\"; license = \"MIT\"; }\n"
            "public namespace RelocProbe { public string sub origin() { return \"override\"; } }\n"
        )
        env_override = env.copy()
        env_override["QORE_MODULE_DIR"] = str(override_dir)
        out = subprocess.check_output(
            [str(prefix2 / qore_rel), "-n", "-e", '%modern\n%requires RelocProbe\nprintf("%s", RelocProbe::origin());'],
            env=env_override, text=True, timeout=30,
        )
        self.assertEqual("override", out, "explicit QORE_MODULE_DIR must take precedence")

        # ${QORE_PREFIX} in %append-module-path resolves to the relocated prefix
        extra_dir = prefix2 / "extra-mods"
        extra_dir.mkdir()
        (extra_dir / "RelocExtra.qm").write_text(
            "%modern\nmodule RelocExtra { version = \"1.0\"; desc = \"extra\"; author = \"test\"; url = \"\"; license = \"MIT\"; }\n"
            "public namespace RelocExtra { public string sub value() { return \"from-prefix2-extra\"; } }\n"
        )
        out = subprocess.check_output(
            [str(prefix2 / qore_rel), "-n", "-e",
             '%modern\n%append-module-path "${QORE_PREFIX}/extra-mods"\n%requires RelocExtra\nprintf("%s", RelocExtra::value());'],
            env=env, text=True, timeout=30,
        )
        self.assertEqual("from-prefix2-extra", out, "${QORE_PREFIX} must resolve to the relocated prefix")

    def test_build_tree_symlink_rejected(self):
        """A file symlink to a build-tree libqore must not evade the build-tree check (qore#8434)."""
        if not sys.platform.startswith("linux"):
            self.skipTest("ELF LD_LIBRARY_PATH symlink probe is Linux-specific")
        qore_bin = BUILD_DIR / "qore"
        if not qore_bin.is_file():
            self.skipTest(f"no built qore binary in {BUILD_DIR}")
        # glibc searches a DT_RPATH without a DT_RUNPATH (the default of some linkers) before LD_LIBRARY_PATH, and the
        # probe would load the build tree's library; musl searches LD_LIBRARY_PATH first
        if platform.libc_ver()[0] == "glibc":
            readelf = shutil.which("readelf")
            if not readelf:
                self.skipTest("no readelf to check that LD_LIBRARY_PATH steers the build tree's qore")
            dynamic = subprocess.run([readelf, "-d", str(qore_bin)], text=True, capture_output=True,
                                     timeout=30).stdout
            if "(RPATH)" in dynamic and "(RUNPATH)" not in dynamic:
                self.skipTest(f"{qore_bin} has a DT_RPATH, which LD_LIBRARY_PATH cannot override with glibc")
        # The SONAME symlink in BUILD_DIR (libqore.so.<major> of this version, not another one left there)
        major = re.search(r"libqore-(\d+)\.install", (BUILD_DIR / "cmake_install.cmake").read_text())
        sonames = [p for p in BUILD_DIR.glob(f"libqore.so.{major[1] if major else '*'}") if p.is_symlink()]
        if not sonames:
            self.skipTest(f"no libqore.so.<major> symlink in {BUILD_DIR}")
        soname = sonames[0].name
        real_lib = sonames[0].resolve()

        # Direct build-tree run must keep the configured module dir
        direct_env = os.environ.copy()
        direct_env["LD_LIBRARY_PATH"] = str(BUILD_DIR)
        direct_dir = subprocess.check_output([str(qore_bin), "--module-dir"], env=direct_env, text=True, timeout=30).strip()

        # Find the configured relative libdir from CMakeCache.txt (or installed prefix)
        installed, _ = self.install()
        installed_lib = next(Path(f) for f in installed if Path(f).name == soname)
        rel_libdir = installed_lib.parent.relative_to(self.prefix)

        # Create a file symlink at <tmp>/alias/<rel_libdir>/<soname> -> <BUILD_DIR>/libqore.so.<ver>
        alias_root = self.tmp / "build-alias"
        alias_libdir = alias_root / rel_libdir
        alias_libdir.mkdir(parents=True)
        (alias_libdir / soname).symlink_to(real_lib)

        alias_env = os.environ.copy()
        alias_env["LD_LIBRARY_PATH"] = str(alias_libdir)
        alias_dir = subprocess.check_output([str(qore_bin), "--module-dir"], env=alias_env, text=True, timeout=30).strip()
        self.assertEqual(direct_dir, alias_dir,
                         f"symlink to build-tree libqore evaded build-tree check: got {alias_dir!r}, expected {direct_dir!r}")

        # Positive control: a directory symlink to an installed prefix's libdir still relocates properly
        dir_alias_root = self.tmp / "installed-dir-alias"
        dir_alias_parent = (dir_alias_root / rel_libdir).parent
        dir_alias_parent.mkdir(parents=True)
        (dir_alias_root / rel_libdir).symlink_to(installed_lib.parent)
        pos_env = os.environ.copy()
        pos_env["LD_LIBRARY_PATH"] = str(dir_alias_root / rel_libdir)
        pos_dir = subprocess.check_output([str(qore_bin), "--module-dir"], env=pos_env, text=True, timeout=30).strip()
        self.assertTrue(Path(pos_dir).resolve().is_relative_to(self.prefix.resolve()),
                        f"installed-directory alias failed to relocate: got {pos_dir!r}, expected under {self.prefix}")

    def test_install_marker(self):
        """The installed library's marker alone decides whether it relocates (qore#8434).

        The install writes the marker beside the library; the build tree has none beside its library.  A copy of the
        installed qore and library directory, with all its files or with only the library and the marker (a
        library-only installation), relocates to the copy, also below an unrelated CMake project; a copy whose marker
        names another version or has none keeps the configured directories, as the build tree does.  The copies run
        the installed qore, which finds the library of its own copy by its install RPATH (or, without one, by
        LD_LIBRARY_PATH).
        """
        if not sys.platform.startswith("linux"):
            self.skipTest("the installed-copy probe is Linux-specific (the resolver fixtures cover macOS)")
        qore_bin = BUILD_DIR / "qore"
        if not qore_bin.is_file():
            self.skipTest(f"no built qore binary in {BUILD_DIR}")
        installed, _ = self.install()
        markers = [Path(f) for f in installed if re.fullmatch(r"libqore-\d+\.install", Path(f).name)]
        self.assertEqual(1, len(markers), f"one install marker: {markers}")
        marker = markers[0]
        # the packages ship the marker under the name that the install gives it
        spec = (ROOT / "qore.spec-multi").read_text()
        soname = re.search(r"^%global soname (\d+)$", spec, re.M)
        self.assertIsNotNone(soname, "qore.spec-multi defines %{soname}")
        self.assertEqual(f"libqore-{soname[1]}.install", marker.name, "the marker name of qore.spec-multi")
        self.assertIn("%{_libdir}/libqore-%{soname}.install", spec.splitlines(), "qore.spec-multi ships the marker")
        self.assertIn(f"usr/lib/*/{marker.name}",
                      (ROOT / "debian" / f"libqore{soname[1]}.install").read_text().splitlines(),
                      "the Debian library package ships the marker")
        lib = next(Path(f) for f in installed if re.fullmatch(r"libqore\.so\.\d+", Path(f).name))
        self.assertEqual(lib.parent, marker.parent, "the marker is beside the library")
        rel_libdir = marker.parent.relative_to(self.prefix)
        fields = marker.read_text().split()
        self.assertEqual(4, len(fields), f"the marker: {fields}")
        self.assertEqual(["qore-install", "1", str(rel_libdir)], [fields[0], fields[1], fields[3]],
                         "the marker names the library directory")
        version = fields[2]
        build_libs = list(BUILD_DIR.glob("libqore.so.*"))
        self.assertTrue(build_libs, f"no libqore in {BUILD_DIR}")
        self.assertFalse((build_libs[0].resolve().parent / marker.name).exists(),
                         "the build tree has a marker beside its library")
        qore_inst = next(Path(f) for f in installed if Path(f).name == "qore" and Path(f).is_file())
        rel_bin = qore_inst.parent.relative_to(self.prefix)

        env = os.environ.copy()
        env.pop("QORE_MODULE_DIR", None)
        env.pop("QORE_MODULE_DIR_ONLY", None)

        def module_dir(prefix):
            run_env = env.copy()
            run_env["LD_LIBRARY_PATH"] = str(prefix / rel_libdir)
            return subprocess.check_output([str(prefix / rel_bin / "qore"), "--module-dir"], env=run_env, text=True,
                                           timeout=30).strip()

        def copy_qore(prefix):
            (prefix / rel_bin).mkdir(parents=True)
            shutil.copy2(qore_inst, prefix / rel_bin / "qore")

        configured = subprocess.check_output([str(qore_bin), "--module-dir"], env=env, text=True, timeout=30).strip()
        self.assertFalse(Path(configured).is_relative_to(self.tmp), f"the build tree relocated: {configured}")

        # an unrelated CMakeCache.txt above the installation (the test's temporary directory holds the prefix)
        (self.tmp / "CMakeCache.txt").write_text("# unrelated project cache\n")
        self.assertTrue(Path(module_dir(self.prefix)).is_relative_to(self.prefix),
                        "the installation below an unrelated CMake project did not relocate")

        # a plain copy of the installed library directory (and qore)
        full = self.tmp / "copy-full"
        copy_qore(full)
        shutil.copytree(marker.parent, full / rel_libdir, symlinks=True)
        self.assertTrue(Path(module_dir(full)).is_relative_to(full), "the copied libdir")

        # a library-only installation: the library files and the marker, no module directory
        only = self.tmp / "copy-library-only"
        copy_qore(only)
        (only / rel_libdir).mkdir(parents=True)
        for path in marker.parent.iterdir():
            if path.name.startswith("libqore.so") or path.name == marker.name:
                shutil.copy2(path, only / rel_libdir / path.name, follow_symlinks=False)
        self.assertTrue(Path(module_dir(only)).is_relative_to(only), "the library-only installation")

        # a marker of another version, and none
        (only / rel_libdir / marker.name).write_text(f"qore-install 1 0.{version} {rel_libdir}\n")
        self.assertEqual(configured, module_dir(only), "a marker of another version relocated")
        (only / rel_libdir / marker.name).unlink()
        self.assertEqual(configured, module_dir(only), "a library without a marker relocated")

    def test_static_embed_keeps_configured_dirs(self):
        """A static embed of libqore in a PIE under <fixture>/lib/ must keep configured defaults (qore#8434)."""
        if not (sys.platform.startswith("linux") or sys.platform == "darwin"):
            self.skipTest("Unix PIE static-embed probe is Linux/macOS-specific")
        cxx = shutil.which("c++")
        if not cxx:
            self.skipTest("no C++ compiler found")

        fixture_lib = self.tmp / "fixture" / "lib"
        fixture_lib.mkdir(parents=True)
        # a valid install marker beside the executable: only the image identification keeps the defaults
        (fixture_lib / MARKER_NAME).write_text(marker_content("lib"))
        src = self.tmp / "static_embed_probe.cpp"
        src.write_text(r'''
#include "qore/intern/qore_relocated_dirs.h"
#include <cstdio>

static const char* g_mod = "/configured/lib/qore-modules";
static const char* g_mod_ver = "/configured/lib/qore-modules/3.0.0";
static const char* g_umod = "/configured/share/qore-modules/";
static const char* g_umod_ver = "/configured/share/qore-modules/3.0.0";
static const char* g_prefix = "/configured";

static const qore_reloc_detail::RelocatedInstallDirs g_reloc(
    "libqore-20.install",
    "3.0.0",
    "lib",
    "lib/qore-modules",
    "lib/qore-modules/3.0.0",
    "share/qore-modules/",
    "share/qore-modules/3.0.0",
    g_mod, g_mod_ver, g_umod, g_umod_ver, g_prefix,
    reinterpret_cast<const void*>(&printf));

int main() {
    // Also test with an address inside this executable itself (static embed of libqore)
    const char* m = "/configured/lib/qore-modules";
    const char* mv = "/configured/lib/qore-modules/3.0.0";
    const char* u = "/configured/share/qore-modules/";
    const char* uv = "/configured/share/qore-modules/3.0.0";
    const char* p = "/configured";
    qore_reloc_detail::RelocatedInstallDirs local_reloc(
        "libqore-20.install",
        "3.0.0",
        "lib",
        "lib/qore-modules",
        "lib/qore-modules/3.0.0",
        "share/qore-modules/",
        "share/qore-modules/3.0.0",
        m, mv, u, uv, p,
        reinterpret_cast<const void*>(&main));
    printf("%s\n%s\n%s\n%s\n%s\n", m, mv, u, uv, p);
    return 0;
}
''')
        for exe_name in ("static-embed", "libqore.embed"):
            exe = fixture_lib / exe_name
            cmd = [cxx, "-std=c++20", "-fPIE", "-pie", f"-I{ROOT / 'include'}", str(src), "-o", str(exe)]
            if sys.platform.startswith("linux"):
                cmd.append("-ldl")
            res = subprocess.run(cmd, text=True, capture_output=True, timeout=30)
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)
            out = subprocess.check_output([str(exe)], text=True, timeout=30).splitlines()
            self.assertEqual([
                "/configured/lib/qore-modules",
                "/configured/lib/qore-modules/3.0.0",
                "/configured/share/qore-modules/",
                "/configured/share/qore-modules/3.0.0",
                "/configured",
            ], out, f"static embed PIE {exe_name} unexpectedly relocated: {out}")

    def test_startup_alloc_failure_fails_closed(self):
        """RelocatedInstallDirs allocates nothing, and a directory that does not fit keeps all defaults (qore#8434).

        The resolver runs while libqore is loaded, before main(): it must neither abort nor publish some directories
        and not others.  It uses only its own buffers, so an allocation that would fail cannot happen there (every
        allocation of the probe throws std::bad_alloc), and a result too long for a buffer keeps every configured
        directory.
        """
        if not (sys.platform.startswith("linux") or sys.platform == "darwin"):
            self.skipTest("Unix allocation-failure probe is Linux/macOS-specific")
        cxx = shutil.which("c++")
        if not cxx:
            self.skipTest("no C++ compiler found")

        # Create a real installed-like library path under self.tmp/reloc/lib/libqore.so.20
        reloc_root = self.tmp / "alloc-reloc"
        reloc_lib = reloc_root / "lib"
        reloc_lib.mkdir(parents=True)
        fake_lib = reloc_lib / "libqore.so.20"
        fake_lib.write_text("")
        (reloc_lib / MARKER_NAME).write_text(marker_content("lib"))

        src = self.tmp / "alloc_fail_probe.cpp"
        exe = self.tmp / "alloc_fail_probe"
        src.write_text(r'''
#include "qore/intern/qore_relocated_dirs.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <string>

static std::atomic<long> g_allocs{0};
static bool g_fail = false;

void* operator new(std::size_t sz) {
    ++g_allocs;
    if (g_fail) {
        throw std::bad_alloc();
    }
    void* p = malloc(sz ? sz : 1);
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}

void operator delete(void* p) noexcept {
    free(p);
}

void operator delete(void* p, std::size_t) noexcept {
    free(p);
}

int main(int argc, char** argv) {
    if (argc < 3) {
        return 2;
    }
    const char* fake_lib = argv[1];
    // "long": the user module version directory does not fit in its buffer
    std::string long_rel = std::string("share/") + std::string(PATH_MAX, 'x');
    const char* rel_uv = argc > 3 ? long_rel.c_str() : "share/qore-modules/3.0.0";

    const char* m = "/configured/lib/qore-modules";
    const char* mv = "/configured/lib/qore-modules/3.0.0";
    const char* u = "/abs/override/user-modules";
    const char* uv = "/configured/share/qore-modules/3.0.0";
    const char* p = "/configured";

    // the resolver's object is static in libqore; here it is too large for a test's stack
    auto* reloc = static_cast<qore_reloc_detail::RelocatedInstallDirs*>(
        malloc(sizeof(qore_reloc_detail::RelocatedInstallDirs)));
    g_allocs.store(0);
    g_fail = argv[2][0] == '1';
    new (reloc) qore_reloc_detail::RelocatedInstallDirs(
        "libqore-20.install",
        "3.0.0",
        "lib",
        "lib/qore-modules",
        "lib/qore-modules/3.0.0",
        "/abs/override/user-modules",
        rel_uv,
        m, mv, u, uv, p,
        nullptr,
        fake_lib);
    g_fail = false;

    printf("%ld\n%s\n%s\n%s\n%s\n%s\n", g_allocs.load(), m, mv, u, uv, p);
    free(reloc);
    return 0;
}
''')
        cmd = [cxx, "-std=c++20", f"-I{ROOT / 'include'}", str(src), "-o", str(exe)]
        if sys.platform.startswith("linux"):
            cmd.append("-ldl")
        res = subprocess.run(cmd, text=True, capture_output=True, timeout=30)
        self.assertEqual(0, res.returncode, res.stdout + res.stderr)

        reloc_expected = [
            f"{reloc_root}/lib/qore-modules",
            f"{reloc_root}/lib/qore-modules/3.0.0",
            "/abs/override/user-modules",
            f"{reloc_root}/share/qore-modules/3.0.0",
            str(reloc_root),
        ]
        # relocates without allocating, also when every allocation would fail
        for fail in ("0", "1"):
            r = subprocess.run([str(exe), str(fake_lib), fail], text=True, capture_output=True, timeout=30)
            self.assertEqual(0, r.returncode, f"fail={fail}: rc={r.returncode}: {r.stdout}{r.stderr}")
            lines = r.stdout.splitlines()
            self.assertEqual("0", lines[0], f"fail={fail}: the resolver allocated")
            self.assertEqual(reloc_expected, lines[1:], f"fail={fail}")

        # a directory that does not fit: no pointer is published
        r = subprocess.run([str(exe), str(fake_lib), "0", "long"], text=True, capture_output=True, timeout=30)
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        self.assertEqual([
            "/configured/lib/qore-modules",
            "/configured/lib/qore-modules/3.0.0",
            "/abs/override/user-modules",
            "/configured/share/qore-modules/3.0.0",
            "/configured",
        ], r.stdout.splitlines()[1:], "a directory that does not fit partially published the directories")

    def test_libdir_directory_symlink_alias(self):
        """A relocated install whose libdir is a directory symlink (e.g. lib64 -> lib) must resolve even when the loader reports the canonical path (qore#8434)."""
        if not (sys.platform.startswith("linux") or sys.platform == "darwin"):
            self.skipTest("Unix directory-alias probe is Linux/macOS-specific")
        cxx = shutil.which("c++")
        if not cxx:
            self.skipTest("no C++ compiler found")

        lib_ext = "20.dylib" if sys.platform == "darwin" else "so.20"
        lib_name = f"libqore.{lib_ext}"

        # Every installed layout below has the install marker beside the physical library, as "cmake --install"
        # writes it (into <prefix>/lib64, which may be a link to lib); a build tree never has one.
        # Layout 1: physical ordinary/lib64/<lib_name> with installed module layout
        ordinary = self.tmp / "ordinary"
        (ordinary / "lib64" / "qore-modules").mkdir(parents=True)
        (ordinary / "lib64" / MARKER_NAME).write_text(marker_content("lib64"))
        # Layout 2: symlinked installed/lib64 -> lib, physical library in installed/lib/<lib_name> with module layout
        installed = self.tmp / "installed"
        (installed / "lib" / "qore-modules").mkdir(parents=True)
        (installed / "lib64").symlink_to("lib")
        (installed / "lib" / MARKER_NAME).write_text(marker_content("lib64"))
        # Layout 3: unrelated directory with no lib64 symlink (must stay at /configured, even with a marker)
        unrelated = self.tmp / "unrelated"
        (unrelated / "other").mkdir(parents=True)
        (unrelated / "other" / MARKER_NAME).write_text(marker_content("lib64"))
        # Layout 4: library-only install (bare/lib64/<lib_name> and its marker, no module directory): relocates, as
        # a package that ships the library apart from the modules installs it (qore#8434 fu4)
        bare = self.tmp / "bare"
        (bare / "lib64").mkdir(parents=True)
        (bare / "lib64" / MARKER_NAME).write_text(marker_content("lib64"))

        dso_src = self.tmp / "alias_dso.cpp"
        dso_src.write_text(r'''
#include "qore/intern/qore_relocated_dirs.h"
#include <cstdio>

extern "C" void qore_probe_reloc(const char* override_path, const char* configured) {
    const char* m = "/configured/lib64/qore-modules";
    const char* mv = "/configured/lib64/qore-modules/3.0.0";
    const char* u = "/configured/share/qore-modules/";
    const char* uv = "/configured/share/qore-modules/3.0.0";
    const char* p = configured ? configured : "/configured";
    qore_reloc_detail::RelocatedInstallDirs reloc(
        "libqore-20.install",
        "3.0.0",
        "lib64",
        "lib64/qore-modules",
        "lib64/qore-modules/3.0.0",
        "share/qore-modules/",
        "share/qore-modules/3.0.0",
        m, mv, u, uv, p,
        reinterpret_cast<const void*>(&qore_probe_reloc),
        override_path);
    printf("%s\n%s\n%s\n%s\n%s\n", m, mv, u, uv, p);
}
''')
        runner_src = self.tmp / "alias_runner.cpp"
        runner_src.write_text(r'''
#include <cstdio>
#include <dlfcn.h>

int main(int argc, char** argv) {
    if (argc < 2) {
        return 2;
    }
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) {
        fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 3;
    }
    auto fn = reinterpret_cast<void (*)(const char*, const char*)>(dlsym(h, "qore_probe_reloc"));
    if (!fn) {
        fprintf(stderr, "dlsym failed: %s\n", dlerror());
        return 4;
    }
    // argv[2]: the image path to use ("" for the loaded one); argv[3]: the configured prefix
    fn(argc >= 3 && argv[2][0] ? argv[2] : nullptr, argc >= 4 ? argv[3] : nullptr);
    dlclose(h);
    return 0;
}
''')
        runner = self.tmp / "alias_runner"
        cmd_r = [cxx, "-std=c++20", str(runner_src), "-o", str(runner)]
        if sys.platform.startswith("linux"):
            cmd_r.append("-ldl")
        res = subprocess.run(cmd_r, text=True, capture_output=True, timeout=30)
        self.assertEqual(0, res.returncode, res.stdout + res.stderr)

        for dst_lib in (ordinary / "lib64" / lib_name, installed / "lib" / lib_name, unrelated / "other" / lib_name,
                        bare / "lib64" / lib_name):
            cmd_d = [cxx, "-std=c++20", "-shared", "-fPIC", f"-I{ROOT / 'include'}", str(dso_src), "-o", str(dst_lib)]
            if sys.platform.startswith("linux"):
                cmd_d.append("-ldl")
            res = subprocess.run(cmd_d, text=True, capture_output=True, timeout=30)
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)

        # 1. Physical ordinary/lib64 -> relocates to ordinary
        out_ord = subprocess.check_output([str(runner), str(ordinary / "lib64" / lib_name)], text=True, timeout=30).splitlines()
        self.assertEqual(str(ordinary), out_ord[4], f"physical lib64 failed: {out_ord}")

        # 2. Loaded through installed/lib64 symlink -> relocates to installed
        out_alias = subprocess.check_output([str(runner), str(installed / "lib64" / lib_name)], text=True, timeout=30).splitlines()
        self.assertEqual(str(installed), out_alias[4], f"symlinked lib64 failed: {out_alias}")

        # 3. Loaded with canonical installed/lib path (as Darwin dladdr reports for lib64 -> lib) -> relocates to installed
        out_canon = subprocess.check_output(
            [str(runner), str(installed / "lib" / lib_name), str(installed / "lib" / lib_name)],
            text=True, timeout=30,
        ).splitlines()
        self.assertEqual([
            f"{installed}/lib64/qore-modules",
            f"{installed}/lib64/qore-modules/3.0.0",
            f"{installed}/share/qore-modules/",
            f"{installed}/share/qore-modules/3.0.0",
            str(installed),
        ], out_canon, f"canonicalized lib64 -> lib path failed to recover prefix: {out_canon}")

        # 4. Unrelated directory with no lib64 alias -> keeps /configured
        out_unrel = subprocess.check_output([str(runner), str(unrelated / "other" / lib_name)], text=True, timeout=30).splitlines()
        self.assertEqual("/configured", out_unrel[4], f"unrelated dir unexpectedly relocated: {out_unrel}")

        def build_dso(path):
            cmd = [cxx, "-std=c++20", "-shared", "-fPIC", f"-I{ROOT / 'include'}", str(dso_src), "-o", str(path)]
            if sys.platform.startswith("linux"):
                cmd.append("-ldl")
            res = subprocess.run(cmd, text=True, capture_output=True, timeout=30)
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)

        def probe_prefix(path):
            return subprocess.check_output([str(runner), str(path)], text=True, timeout=30).splitlines()[4]

        # 5. Ninja Multi-Config build tree (mc/build/CMakeCache.txt, mc/build/Debug/<lib_name>, sibling
        # mc/lib64 -> build/Debug): a build tree has no install marker, so both spellings keep /configured (qore#8434 fu2)
        mc = self.tmp / "mc"
        (mc / "build" / "Debug").mkdir(parents=True)
        (mc / "build" / "CMakeCache.txt").write_text("# Ninja Multi-Config build cache\n")
        (mc / "lib64").symlink_to("build/Debug")
        mc_lib = mc / "build" / "Debug" / lib_name
        build_dso(mc_lib)
        for probe_path in (mc_lib, mc / "lib64" / lib_name):
            self.assertEqual("/configured", probe_prefix(probe_path),
                             f"multi-config build tree ({probe_path}) unexpectedly relocated")

        # 6. Deep build tree (a CMAKE_LIBRARY_OUTPUT_DIRECTORY override: deep/build/artifacts/native/platform/lib/Debug)
        # with sibling deep/lib64 -> build/artifacts/native/platform/lib/Debug: no marker, /configured (qore#8434 fu3)
        deep = self.tmp / "deep"
        deep_dir = deep / "build" / "artifacts" / "native" / "platform" / "lib" / "Debug"
        (deep_dir / "qore-modules").mkdir(parents=True)
        (deep / "build" / "CMakeCache.txt").write_text("# deep build tree cache\n")
        (deep / "lib64").symlink_to("build/artifacts/native/platform/lib/Debug")
        deep_lib = deep_dir / lib_name
        build_dso(deep_lib)
        for probe_path in (deep_lib, deep / "lib64" / lib_name):
            self.assertEqual("/configured", probe_prefix(probe_path),
                             f"deep build tree ({probe_path}) unexpectedly relocated")

        # 7. Library-only install (bare/lib64/<lib_name> and its marker, no module directory) relocates: the module
        # directories need not exist (qore#8434 fu4)
        self.assertEqual(str(bare), probe_prefix(bare / "lib64" / lib_name), "library-only install did not relocate")

        # 8. An unrelated CMakeCache.txt above a real installation does not matter (qore#8434 fu4)
        cached = self.tmp / "project" / "sub"
        (cached / "inst" / "lib64").mkdir(parents=True)
        (self.tmp / "project" / "CMakeCache.txt").write_text("# unrelated project cache\n")
        (cached / "CMakeCache.txt").write_text("# unrelated project cache\n")
        (cached / "inst" / "lib64" / MARKER_NAME).write_text(marker_content("lib64"))
        build_dso(cached / "inst" / "lib64" / lib_name)
        self.assertEqual(str(cached / "inst"), probe_prefix(cached / "inst" / "lib64" / lib_name),
                         "an installation below an unrelated CMake project did not relocate")

        # 9. A plain copy of an installed library directory with its marker relocates to the copy
        copy = self.tmp / "copy"
        copy.mkdir()
        shutil.copytree(ordinary / "lib64", copy / "lib64", symlinks=True)
        self.assertEqual(str(copy), probe_prefix(copy / "lib64" / lib_name), "copied library directory did not relocate")

        # 10. A marker that does not name this version or library directory, a missing marker, and a marker that is
        # not a regular file (a FIFO, which must not block) keep /configured, whatever else the prefix has (here a
        # module directory)
        for tag, setup in (("version", lambda d: (d / MARKER_NAME).write_text(marker_content("lib64", "2.9.9"))),
                           ("libdir", lambda d: (d / MARKER_NAME).write_text(marker_content("lib"))),
                           ("content", lambda d: (d / MARKER_NAME).write_text(marker_content("lib64") + "extra\n")),
                           ("missing", lambda d: None),
                           ("directory", lambda d: (d / MARKER_NAME).mkdir()),
                           ("fifo", lambda d: os.mkfifo(d / MARKER_NAME))):
            prefix = self.tmp / f"bad-marker-{tag}"
            (prefix / "lib64" / "qore-modules").mkdir(parents=True)
            setup(prefix / "lib64")
            build_dso(prefix / "lib64" / lib_name)
            self.assertEqual("/configured", probe_prefix(prefix / "lib64" / lib_name),
                             f"a {tag} marker mismatch relocated")

        # 11. A file link to an installed library from another directory resolves to the installation; a file link
        # to a build-tree library (no marker) keeps /configured
        links = self.tmp / "links" / "lib64"
        links.mkdir(parents=True)
        (links / lib_name).symlink_to(ordinary / "lib64" / lib_name)
        self.assertEqual(str(ordinary), probe_prefix(links / lib_name), "a link to an installed library")
        build_links = self.tmp / "build-links" / "lib64"
        build_links.mkdir(parents=True)
        (build_links / MARKER_NAME).write_text(marker_content("lib64"))
        (build_links / lib_name).symlink_to(mc_lib)
        self.assertEqual("/configured", probe_prefix(build_links / lib_name),
                         "a link to a build-tree library beside a marker relocated")

        # 12. A directory link to the library directory from outside the prefix (as /lib -> /usr/lib on a merged-/usr
        # system) never makes the link's parent the prefix
        merged = self.tmp / "merged"
        (merged / "usr" / "lib64").mkdir(parents=True)
        (merged / "usr" / "lib64" / MARKER_NAME).write_text(marker_content("lib64"))
        build_dso(merged / "usr" / "lib64" / lib_name)
        (merged / "lib64").symlink_to("usr/lib64")
        def probe_configured(path, configured):
            return subprocess.check_output([str(runner), str(path), "", str(configured)], text=True,
                                           timeout=30).splitlines()

        configured_dirs = ["/configured/lib64/qore-modules", "/configured/lib64/qore-modules/3.0.0",
                           "/configured/share/qore-modules/", "/configured/share/qore-modules/3.0.0"]

        # the real directory gives the prefix "merged/usr" (never the link's parent "merged"), with every loader; the
        # configured prefix (a distribution's /usr) keeps its directories as they are spelled
        self.assertEqual(str(merged / "usr"), probe_prefix(merged / "lib64" / lib_name),
                         "a directory link to the library directory")
        self.assertEqual(configured_dirs + [str(merged / "usr")],
                         probe_configured(merged / "lib64" / lib_name, merged / "usr"),
                         "a directory link to the library directory of the configured prefix")

        # 13. A library directory linked into another tree (P/lib64 -> Q/lib64, the marker in Q/lib64), loaded through
        # the link: when the configured prefix is P (an installation that was not moved, with its libraries on another
        # disk) or Q, the configured directories stay as they are spelled, whatever path the loader names; else the
        # real directory gives Q, with every loader
        linked = self.tmp / "linked"
        (linked / "Q" / "lib64").mkdir(parents=True)
        (linked / "Q" / "lib64" / MARKER_NAME).write_text(marker_content("lib64"))
        build_dso(linked / "Q" / "lib64" / lib_name)
        (linked / "P").mkdir()
        (linked / "P" / "lib64").symlink_to(linked / "Q" / "lib64")
        via_p = linked / "P" / "lib64" / lib_name
        self.assertEqual(str(linked / "Q"), probe_prefix(via_p), "a linked library directory, neither configured")
        for configured in (linked / "P", linked / "Q"):
            self.assertEqual(configured_dirs + [str(configured)], probe_configured(via_p, configured),
                             f"a linked library directory, configured prefix {configured}")
        # the same image named by its real path (as dyld names it), configured prefix P
        self.assertEqual(configured_dirs + [str(linked / "P")],
                         probe_configured(linked / "Q" / "lib64" / lib_name, linked / "P"),
                         "a linked library directory named by its real path, configured prefix P")

        # 14. An installation that was not moved keeps its configured directories as they are spelled, also when its
        # prefix is spelled through a link (configured prefix link-to-ordinary -> ordinary)
        (self.tmp / "link-to-ordinary").symlink_to(ordinary)
        self.assertEqual(configured_dirs + [str(self.tmp / "link-to-ordinary")],
                         probe_configured(ordinary / "lib64" / lib_name, self.tmp / "link-to-ordinary"),
                         "an installation that was not moved")

        # 15. A symlink farm (GNU Stow): the package installed in ordinary/, its library linked into the configured
        # prefix's library directory: the configured installation, whatever path the loader names
        farm = self.tmp / "farm"
        (farm / "lib64").mkdir(parents=True)
        (farm / "lib64" / lib_name).symlink_to(ordinary / "lib64" / lib_name)
        for path in (farm / "lib64" / lib_name, ordinary / "lib64" / lib_name):
            self.assertEqual(configured_dirs + [str(farm)], probe_configured(path, farm),
                             f"a symlink farm's library ({path}) relocated")


class MachoInstallNameTest(unittest.TestCase):
    """The install name of libqore on macOS (qore#9453): what the module check accepts, and what CMake gives libqore

    Needs no Qore build tree: the CMake cases configure and build a library of their own with the policies, minimum
    version and libqore install-name settings of this tree's CMakeLists.txt.
    """
    CMAKE_LISTS = Path(__file__).resolve().parents[3] / "CMakeLists.txt"

    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-install-name-")
        self.addCleanup(temporary.cleanup)
        self.tmp = Path(os.path.realpath(temporary.name))

    def test_classify(self):
        library = self.tmp / "build" / "libqore.20.dylib"
        library.parent.mkdir()
        library.write_bytes(b"")
        (self.tmp / "link").symlink_to(library.parent)
        self.assertEqual("rpath", classify_macho_libqore_install_name("@rpath/libqore.20.dylib", library))
        self.assertEqual("absolute", classify_macho_libqore_install_name(str(library), library))
        # the same library through a link to its directory
        self.assertEqual("absolute", classify_macho_libqore_install_name(str(self.tmp / "link" / library.name),
                                                                        library))
        other = self.tmp / "other" / library.name
        other.parent.mkdir()
        other.write_bytes(b"")
        cwd = os.getcwd()
        self.addCleanup(os.chdir, cwd)
        # a relative name, also from the library's own directory, where it would resolve to the library
        os.chdir(library.parent)
        for name in (None, "", str(other), library.name, "./" + library.name, "@rpath/libfoo.dylib",
                     "@rpath/sub/libqore.20.dylib", "@loader_path/libqore.20.dylib",
                     "@executable_path/../lib/libqore.20.dylib", "@rpath/libqore.dylib"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                classify_macho_libqore_install_name(name, library)

    def cmake_fixture(self):
        """Returns a CMake project that builds a library with libqore's install-name settings from CMakeLists.txt"""
        text = self.CMAKE_LISTS.read_text()
        minimum = re.search(r"^cmake_minimum_required\([^)]*\)", text, re.M)
        self.assertIsNotNone(minimum, f"cmake_minimum_required() in {self.CMAKE_LISTS}")
        policies = re.findall(r"^\s*(cmake_policy\(SET CMP\d+ (?:NEW|OLD)\))", text, re.M)
        self.assertTrue(policies, f"cmake_policy() in {self.CMAKE_LISTS}")
        self.assertRegex(text, r"(?m)^\s*set_target_properties\(libqore PROPERTIES INSTALL_NAME_DIR \"@rpath\"\)",
                         "libqore's install name directory")
        self.assertRegex(text, r"(?m)^set\(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE\)")
        source = self.tmp / "src"
        source.mkdir()
        (source / "q.c").write_text("int q(void) { return 1; }\n")
        (source / "CMakeLists.txt").write_text("\n".join([
            minimum.group(0), *policies, "project(fixture C)", "set(CMAKE_BUILD_WITH_INSTALL_RPATH FALSE)",
            "add_library(libqore SHARED q.c)",
            'set_target_properties(libqore PROPERTIES OUTPUT_NAME qore VERSION 20 SOVERSION 20 '
            'INSTALL_NAME_DIR "@rpath")',
            "install(TARGETS libqore LIBRARY DESTINATION lib)", ""]))
        return source

    @unittest.skipUnless(sys.platform == "darwin", "Mach-O install names are macOS-specific")
    def test_cmake_skip_rpath_keeps_rpath_install_name(self):
        if not shutil.which("cmake") or not shutil.which("otool"):
            self.skipTest("needs cmake and otool")
        source = self.cmake_fixture()
        # DESTDIR would move the install of each case
        env = {key: value for key, value in os.environ.items()
               if not key.startswith(("CMAKE_", "DYLD_")) and key != "DESTDIR"}
        cases = {"default": ([], "rpath"),
                 "skip_rpath": (["-DCMAKE_SKIP_RPATH=ON"], "rpath"),
                 "skip_install_rpath": (["-DCMAKE_SKIP_INSTALL_RPATH=ON"], "rpath"),
                 "both": (["-DCMAKE_SKIP_RPATH=ON", "-DCMAKE_SKIP_INSTALL_RPATH=ON"], "rpath"),
                 # the only setting here that gives the build tree's library an absolute install name
                 "macosx_rpath_off": (["-DCMAKE_MACOSX_RPATH=OFF"], "absolute")}
        for case, (flags, expected) in cases.items():
            with self.subTest(case=case):
                build = self.tmp / f"build-{case}"
                prefix = self.tmp / f"prefix-{case}"
                for command in (["cmake", "-S", str(source), "-B", str(build), f"-DCMAKE_INSTALL_PREFIX={prefix}",
                                 *flags],
                                ["cmake", "--build", str(build)], ["cmake", "--install", str(build)]):
                    result = subprocess.run(command, text=True, capture_output=True, env=env, timeout=300)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                library = build / "libqore.20.dylib"
                self.assertEqual(expected, classify_macho_libqore_install_name(macho_install_name(library), library))
                # the installed library is always named by @rpath
                installed = prefix / "lib" / "libqore.20.dylib"
                self.assertEqual("@rpath/libqore.20.dylib", macho_install_name(installed))


if __name__ == "__main__":
    unittest.main()
