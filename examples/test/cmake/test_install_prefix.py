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

The install runs the build tree's install script as "cmake --install --prefix <dir> --component <c>" does, from a
copy whose install manifest is written to the test's temporary directory: the script writes it into the build tree,
which the user that runs the test may not be allowed to write (the CI jobs build as root and test as another user).
The install rules themselves are the build tree's: the copy includes the scripts of the subdirectories by their
absolute paths.  A configured prefix that is empty (the macOS CI job configures with -DCMAKE_INSTALL_PREFIX=) is the
root directory, below which the temporary prefix always is, so the checks against it are not made then.

The test needs a configured and built Qore build tree (QORE_TEST_BUILD_DIR, or build/ in this tree), and is skipped
without one.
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
BUILD_DIR = Path(os.environ.get("QORE_TEST_BUILD_DIR", str(ROOT / "build")))
COMPONENTS = ("qore-bootstrap", "Unspecified")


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


if __name__ == "__main__":
    unittest.main()
