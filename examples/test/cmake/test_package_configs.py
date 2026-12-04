#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Exercise the real build-tree and installed SDK configuration generator."""

import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")


class PackageConfigsTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-sdk-config-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.prefix = self.root / "installed"
        for directory in ("bin", "lib", "include", "lib/cmake/Qore"):
            (self.prefix / directory).mkdir(parents=True, exist_ok=True)
        (self.prefix / "lib/libqore.so").touch()
        qore = self.prefix / "bin/qore"
        qore.write_text("#!/bin/sh\nexit 0\n")
        qore.chmod(0o755)
        (self.prefix / "lib/cmake/Qore/QoreMacros.cmake").write_text("set(QORE_MACROS_LOADED TRUE)\n")

    def cmake(self, *args):
        result = subprocess.run([CMAKE, *map(str, args)], text=True, capture_output=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def generate(self, name, empty_prefix=False):
        source = self.root / name / "source with spaces"
        build = self.root / name / "build with spaces"
        (source / "cmake").mkdir(parents=True)
        (source / "cmake/QoreMacros.cmake").write_text("set(QORE_MACROS_LOADED TRUE)\n")
        if empty_prefix:
            # an empty install prefix (qore#7849: the macOS CI job configures with -DCMAKE_INSTALL_PREFIX=), with the
            # directories that GNUInstallDirs gives for it
            dirs = '''set(CMAKE_INSTALL_PREFIX "")
set(CMAKE_INSTALL_LIBDIR lib)
set(CMAKE_INSTALL_FULL_BINDIR "/bin")
set(CMAKE_INSTALL_FULL_LIBDIR "/lib")
set(CMAKE_INSTALL_FULL_INCLUDEDIR "/include")
set(CMAKE_INSTALL_FULL_DATADIR "/share")
'''
        else:
            dirs = f'''set(CMAKE_INSTALL_FULL_BINDIR "{self.prefix}/bin")
set(CMAKE_INSTALL_FULL_LIBDIR "{self.prefix}/lib")
set(CMAKE_INSTALL_FULL_INCLUDEDIR "{self.prefix}/include")
set(CMAKE_INSTALL_FULL_DATADIR "{self.prefix}/share")
'''
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.20)
project(QorePackageFixture NONE)
set(CMAKE_SHARED_LIBRARY_PREFIX lib)
set(CMAKE_SHARED_LIBRARY_SUFFIX .so)
{dirs}set(MODULE_API_MAJOR 1)
set(MODULE_API_MINOR 4)
set(QORE_LLVM_MAJOR_VERSION 21)
set(myprefix "{self.prefix}")
include("{ROOT}/cmake/QoreConfigurePackage.cmake")
qore_configure_package_configs()
''')
        self.cmake("-S", source, "-B", build)
        shutil.copyfile(self.prefix / "bin/qore", build / "qore")
        (build / "qore").chmod(0o755)
        return source, build

    def consume(self, config, name):
        source = self.root / (name + "-consumer")
        source.mkdir()
        (source / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(QoreConsumer NONE)
find_package(Qore CONFIG REQUIRED)
if(NOT QORE_MACROS_LOADED)
    message(FATAL_ERROR "SDK helper macros were not loaded")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/result.txt"
    "${QORE_IN_BUILD_TREE}\\n${QORE_CMAKE_DIR}\\n${QORE_INCLUDE_DIR}\\n${QORE_EXECUTABLE}\\n${QORE_QCC_EXECUTABLE}\\n${QORE_LIBRARY}\\n")
''')
        build = source / "build"
        self.cmake("-S", source, "-B", build, f"-DQore_DIR={config}")
        return (build / "result.txt").read_text().splitlines()

    def test_installed_config_is_independent_of_build_directory(self):
        first_source, first = self.generate("first")
        _, second = self.generate("second")
        config = first / "cmake/install/QoreConfig.cmake"
        self.assertEqual(config.read_bytes(), (second / "cmake/install/QoreConfig.cmake").read_bytes())
        self.assertNotIn(str(first_source), config.read_text())
        self.assertNotIn(str(first), config.read_text())
        installed = self.prefix / "lib/cmake/Qore"
        shutil.copyfile(config, installed / "QoreConfig.cmake")
        # Prove the installed export works with the original source and build gone.
        shutil.rmtree(first.parent)
        report = self.consume(installed, "installed")
        self.assertEqual(["FALSE", str(installed), str(self.prefix / "include"),
                          str(self.prefix / "bin/qore"), str(self.prefix / "bin/qcc"),
                          str(self.prefix / "lib/libqore.so")], report)

    def test_installed_config_with_empty_prefix(self):
        """An empty install prefix configures, and the installed file finds the tree it is installed in (qore#7849)"""
        _, build = self.generate("empty-prefix", empty_prefix=True)
        config = build / "cmake/install/QoreConfig.cmake"
        text = config.read_text()
        # <libdir>/cmake/Qore is three levels below the prefix
        self.assertIn('get_filename_component(_qore_config_real_dir "${CMAKE_CURRENT_LIST_DIR}" REALPATH)\n'
                      'get_filename_component(_qore_install_prefix "${_qore_config_real_dir}/../../../" ABSOLUTE)',
                      text)
        installed = self.prefix / "lib/cmake/Qore"
        shutil.copyfile(config, installed / "QoreConfig.cmake")
        shutil.rmtree(build.parent)
        report = self.consume(installed, "empty-prefix-installed")
        self.assertEqual(["FALSE", str(installed), str(self.prefix / "include"),
                          str(self.prefix / "bin/qore"), str(self.prefix / "bin/qcc"),
                          str(self.prefix / "lib/libqore.so")], report)

    def test_installed_config_through_symlinked_directory(self):
        """The installed file derives its prefix from where it really is when it is loaded through a symbolic link
        (qore#8403: on Fedora, /lib64 is a link to usr/lib64, and a Qore_DIR of /lib64/cmake/Qore gave the prefix /)"""
        _, build = self.generate("symlinked-libdir", empty_prefix=True)
        config = build / "cmake/install/QoreConfig.cmake"
        # a system tree whose lib directory is a link to usr/lib, where Qore is installed with the prefix <system>/usr
        system = self.root / "system"
        usr = system / "usr"
        shutil.copytree(self.prefix, usr, symlinks=True)
        (usr / "share/qore").mkdir(parents=True)
        (usr / "share/qore/Doxyfile.in").write_text("# module documentation template\n")
        shutil.copyfile(config, usr / "lib/cmake/Qore/QoreConfig.cmake")
        (system / "lib").symlink_to("usr/lib", target_is_directory=True)
        shutil.rmtree(build.parent)
        linked = system / "lib/cmake/Qore"
        self.assertTrue((linked / "QoreConfig.cmake").is_file())
        real_usr = usr.resolve(strict=True)
        report = self.consume(linked, "symlinked-libdir")
        self.assertEqual(["FALSE", str(linked), str(real_usr / "include"),
                          str(real_usr / "bin/qore"), str(real_usr / "bin/qcc"),
                          str(real_usr / "lib/libqore.so")], report)
        # the documentation template that a module's docs target needs is found in the real prefix
        self.assertEqual(str(real_usr / "share/qore/Doxyfile.in"),
                         self.doc_inputs(linked, "symlinked-libdir")[0])

    def doc_inputs(self, config, name, *args):
        """Returns the documentation template and the language reference index a module consumer sees."""
        source = self.root / (name + "-doc-consumer")
        source.mkdir()
        (source / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.20)
project(QoreDocConsumer NONE)
find_package(Qore CONFIG REQUIRED)
file(WRITE "${CMAKE_BINARY_DIR}/result.txt"
    "${QORE_USERMODULE_DOXYGEN_TEMPLATE}\\n${QORE_DOXYGEN_TAGFILE}\\n")
''')
        build = source / "build"
        self.cmake("-S", source, "-B", build, f"-DQore_DIR={config}", *args)
        return (build / "result.txt").read_text().splitlines()

    def test_build_tree_documents_modules_with_its_own_sources(self):
        # without an installed Qore, a template in the install prefix does not exist, so a module built against a
        # build tree had no documentation target
        source, build = self.generate("documentation")
        self.assertFalse((self.prefix / "share/qore/Doxyfile.in").exists())
        self.assertEqual([str(source / "doxygen/Doxyfile.in"), str(build / "qore.tag")],
                         self.doc_inputs(build / "cmake", "build-tree"))
        # an index given by the consumer is kept
        tag = self.root / "other index/qore.tag"
        self.assertEqual([str(source / "doxygen/Doxyfile.in"), str(tag)],
                         self.doc_inputs(build / "cmake", "build-tree-tag", f"-DQORE_DOXYGEN_TAGFILE={tag}"))

    def test_installed_config_documents_modules_with_installed_sdk(self):
        source, build = self.generate("installed-documentation")
        installed = self.prefix / "lib/cmake/Qore"
        shutil.copyfile(build / "cmake/install/QoreConfig.cmake", installed / "QoreConfig.cmake")
        shutil.rmtree(source.parent)
        self.assertEqual([str(self.prefix / "share/qore/Doxyfile.in"), str(self.prefix / "share/qore/qore.tag")],
                         self.doc_inputs(installed, "installed"))

    def test_build_tree_and_symlink_keep_build_outputs(self):
        source, build = self.generate("development")
        alias = self.root / "build-alias"
        alias.symlink_to(build, target_is_directory=True)
        for name, directory in (("direct", build), ("symlink", alias)):
            report = self.consume(directory / "cmake", name)
            self.assertEqual(["TRUE", str(source / "cmake"), str(source / "include"),
                              str(build / "qore"), str(build / "qcc"), str(build / "libqore.so")], report)


if __name__ == "__main__":
    unittest.main()
