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
# the install marker of the fixtures that compile qore_relocated_dirs.h (qore#8434): its name and the version that
# the fixtures give the resolver
MARKER_NAME = "libqore-20.install"
MARKER_VERSION = "3.0.0"


def marker_content(rel_libdir, version=MARKER_VERSION):
    """Returns the content of an install marker as "cmake --install" writes it"""
    return f"qore-install 1 {version} {rel_libdir}\n"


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

    def test_build_tree_symlink_rejected(self):
        """A file symlink to a build-tree libqore must not evade the build-tree check (qore#8434)."""
        if not sys.platform.startswith("linux"):
            self.skipTest("ELF LD_LIBRARY_PATH symlink probe is Linux-specific")
        qore_bin = BUILD_DIR / "qore"
        if not qore_bin.is_file():
            self.skipTest(f"no built qore binary in {BUILD_DIR}")
        # Find the SONAME symlink in BUILD_DIR (e.g. libqore.so.20)
        sonames = [p for p in BUILD_DIR.glob("libqore.so.*") if p.is_symlink()]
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

        The install writes the marker beside the library; the build tree has none.  A copy of the installed library
        directory, with all its files or with only the library and the marker (a library-only installation),
        relocates to the copy, also below an unrelated CMake project; a copy whose marker names another version or
        has none keeps the configured directories, as the build tree does.
        """
        if not sys.platform.startswith("linux"):
            self.skipTest("the LD_LIBRARY_PATH probe is Linux-specific (the resolver fixtures cover macOS)")
        qore_bin = BUILD_DIR / "qore"
        if not qore_bin.is_file():
            self.skipTest(f"no built qore binary in {BUILD_DIR}")
        installed, _ = self.install()
        markers = [Path(f) for f in installed if re.fullmatch(r"libqore-\d+\.install", Path(f).name)]
        self.assertEqual(1, len(markers), f"one install marker: {markers}")
        marker = markers[0]
        lib = next(Path(f) for f in installed if re.fullmatch(r"libqore\.so\.\d+", Path(f).name))
        self.assertEqual(lib.parent, marker.parent, "the marker is beside the library")
        rel_libdir = marker.parent.relative_to(self.prefix)
        fields = marker.read_text().split()
        self.assertEqual(4, len(fields), f"the marker: {fields}")
        self.assertEqual(["qore-install", "1", str(rel_libdir)], [fields[0], fields[1], fields[3]],
                         "the marker names the library directory")
        version = fields[2]
        self.assertEqual([], [str(p) for p in BUILD_DIR.rglob(marker.name)][:5], "the build tree has no marker")

        def module_dir(libdir):
            env = os.environ.copy()
            env["LD_LIBRARY_PATH"] = str(libdir)
            return subprocess.check_output([str(qore_bin), "--module-dir"], env=env, text=True, timeout=30).strip()

        configured = module_dir(BUILD_DIR)

        # an unrelated CMakeCache.txt above the installation (the test's temporary directory holds the prefix)
        (self.tmp / "CMakeCache.txt").write_text("# unrelated project cache\n")
        self.assertTrue(Path(module_dir(marker.parent)).is_relative_to(self.prefix),
                        "the installation below an unrelated CMake project did not relocate")

        # a plain copy of the installed library directory
        full = self.tmp / "copy-full"
        shutil.copytree(marker.parent, full / rel_libdir, symlinks=True)
        self.assertTrue(Path(module_dir(full / rel_libdir)).is_relative_to(full), "the copied libdir")

        # a library-only installation: the library files and the marker, no module directory
        only = self.tmp / "copy-library-only"
        (only / rel_libdir).mkdir(parents=True)
        for path in marker.parent.iterdir():
            if path.name.startswith("libqore.so") or path.name == marker.name:
                shutil.copy2(path, only / rel_libdir / path.name, follow_symlinks=False)
        self.assertTrue(Path(module_dir(only / rel_libdir)).is_relative_to(only), "the library-only installation")

        # a marker of another version, and none
        (only / rel_libdir / marker.name).write_text(f"qore-install 1 0.{version} {rel_libdir}\n")
        self.assertEqual(configured, module_dir(only / rel_libdir), "a marker of another version relocated")
        (only / rel_libdir / marker.name).unlink()
        self.assertEqual(configured, module_dir(only / rel_libdir), "a library without a marker relocated")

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
        """An allocation failure in RelocatedInstallDirs must not abort and must leave all defaults intact (qore#8434)."""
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

static std::atomic<long> g_allocs{0};
static long g_fail_at = 0;

void* operator new(std::size_t sz) {
    long n = ++g_allocs;
    if (g_fail_at > 0 && n == g_fail_at) {
        throw std::bad_alloc();
    }
    if (sz == 0) {
        sz = 1;
    }
    void* p = malloc(sz);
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
    g_fail_at = strtol(argv[2], nullptr, 10);
    g_allocs.store(0);

    const char* m = "/configured/lib/qore-modules";
    const char* mv = "/configured/lib/qore-modules/3.0.0";
    const char* u = "/abs/override/user-modules";
    const char* uv = "/configured/share/qore-modules/3.0.0";
    const char* p = "/configured";

    qore_reloc_detail::RelocatedInstallDirs reloc(
        "libqore-20.install",
        "3.0.0",
        "lib",
        "lib/qore-modules",
        "lib/qore-modules/3.0.0",
        "/abs/override/user-modules",
        "share/qore-modules/3.0.0",
        m, mv, u, uv, p,
        nullptr,
        fake_lib);

    printf("%ld\n%s\n%s\n%s\n%s\n%s\n", g_allocs.load(), m, mv, u, uv, p);
    return 0;
}
''')
        cmd = [cxx, "-std=c++20", f"-I{ROOT / 'include'}", str(src), "-o", str(exe)]
        if sys.platform.startswith("linux"):
            cmd.append("-ldl")
        res = subprocess.run(cmd, text=True, capture_output=True, timeout=30)
        self.assertEqual(0, res.returncode, res.stdout + res.stderr)

        # Normal run (no injected failure): prefix-relative entries relocate, absolute override stays intact
        r0 = subprocess.run([str(exe), str(fake_lib), "0"], text=True, capture_output=True, timeout=30)
        self.assertEqual(0, r0.returncode, r0.stdout + r0.stderr)
        lines0 = r0.stdout.splitlines()
        total_allocs = int(lines0[0])
        self.assertGreater(total_allocs, 0, "expected RelocatedInstallDirs to perform heap allocations")
        reloc_expected = [
            f"{reloc_root}/lib/qore-modules",
            f"{reloc_root}/lib/qore-modules/3.0.0",
            "/abs/override/user-modules",
            f"{reloc_root}/share/qore-modules/3.0.0",
            str(reloc_root),
        ]
        self.assertEqual(reloc_expected, lines0[1:])

        configured_expected = [
            "/configured/lib/qore-modules",
            "/configured/lib/qore-modules/3.0.0",
            "/abs/override/user-modules",
            "/configured/share/qore-modules/3.0.0",
            "/configured",
        ]

        # Inject std::bad_alloc at EVERY allocation point 1..total_allocs:
        # must never abort (exit 0) and must leave ALL 5 pointers at configured defaults (no partial publish).
        for fail_at in range(1, total_allocs + 1):
            r = subprocess.run([str(exe), str(fake_lib), str(fail_at)], text=True, capture_output=True, timeout=30)
            self.assertEqual(0, r.returncode,
                             f"injected std::bad_alloc at alloc #{fail_at} aborted/failed (rc={r.returncode}): {r.stderr}")
            got = r.stdout.splitlines()[1:]
            self.assertEqual(configured_expected, got,
                             f"injected std::bad_alloc at alloc #{fail_at} partially published pointers: {got}")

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

extern "C" void qore_probe_reloc(const char* override_path) {
    const char* m = "/configured/lib64/qore-modules";
    const char* mv = "/configured/lib64/qore-modules/3.0.0";
    const char* u = "/configured/share/qore-modules/";
    const char* uv = "/configured/share/qore-modules/3.0.0";
    const char* p = "/configured";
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
    auto fn = reinterpret_cast<void (*)(const char*)>(dlsym(h, "qore_probe_reloc"));
    if (!fn) {
        fprintf(stderr, "dlsym failed: %s\n", dlerror());
        return 4;
    }
    fn(argc >= 3 ? argv[2] : nullptr);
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

        # 12. A directory link to the library directory from outside the prefix (as /lib -> /usr/lib) resolves to
        # the real prefix, not to the link's parent
        merged = self.tmp / "merged"
        (merged / "usr" / "lib64").mkdir(parents=True)
        (merged / "usr" / "lib64" / MARKER_NAME).write_text(marker_content("lib64"))
        build_dso(merged / "usr" / "lib64" / lib_name)
        (merged / "lib64").symlink_to("usr/lib64")
        self.assertEqual(str(merged / "usr"), probe_prefix(merged / "lib64" / lib_name),
                         "a directory link to the library directory")

if __name__ == "__main__":
    unittest.main()
