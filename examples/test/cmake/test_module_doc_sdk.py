#!/usr/bin/env python3
"""Validate installed documentation inputs with real CMake and Doxygen.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")


@unittest.skipUnless(shutil.which("doxygen"), "Doxygen is required")
class ModuleDocSdkTest(unittest.TestCase):
    def run_command(self, command, cwd):
        result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertNotIn("warning:", result.stderr.lower())
        self.assertNotIn("error:", result.stderr.lower())
        return result

    def make_tag(self, root, name, case_sense_names=None):
        source = root / (name + ".dox")
        source.write_text(f"/** @page {name} {name} reference */\n")
        config = root / (name + ".Doxyfile")
        tag = root / (name + ".tag")
        config.write_text(f'''QUIET = YES
INPUT = "{source}"
GENERATE_HTML = NO
GENERATE_LATEX = NO
GENERATE_TAGFILE = "{tag}"
''' + (f"CASE_SENSE_NAMES = {case_sense_names}\n" if case_sense_names else ""))
        self.run_command(["doxygen", str(config)], root)
        return tag

    def configure_installed_assets(self, root, *, missing_header=False, relative_template=False,
                                   project_version=None):
        source = root / "module source"
        (source / "docs").mkdir(parents=True)
        sdk = root / "sdk prefix/custom data/qore"
        sdk.mkdir(parents=True)
        for name in ("Doxyfile.in", "header_template.html", "dox_qore.css", "Qore-Q.ico",
                     "qore-logo-55x151-white.png"):
            if name != "header_template.html" or not missing_header:
                shutil.copyfile(ROOT / "doxygen" / name, sdk / name)
        shutil.copyfile(ROOT / "doxygen/footer_template.html", source / "docs/footer_template.html")
        (source / "fixture.dox").write_text("/** @mainpage SDK asset fixture */\n")
        template = sdk / "Doxyfile.in"
        if relative_template:
            template = Path(os.path.relpath(template, source))
        # a module states its version in project(), or in three variables
        project = f"VERSION {project_version} LANGUAGES NONE" if project_version else "NONE"
        version = "" if project_version else "set(VERSION_MAJOR 1)\nset(VERSION_MINOR 0)\nset(VERSION_PATCH 0)\n"
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(InstalledDocAssets {project})
include("{ROOT}/cmake/QoreMacros.cmake")
set(module_name fixture)
set(CURRENT_MODULE_NAME fixture)
{version}set(_dox_input "\\\"${{CMAKE_SOURCE_DIR}}/fixture.dox\\\"")
set(_dox_output "${{CMAKE_BINARY_DIR}}/docs")
qore_configure_module_doxygen("{template}" "${{CMAKE_BINARY_DIR}}/Doxyfile")
file(APPEND "${{CMAKE_BINARY_DIR}}/Doxyfile" "\\nWARN_AS_ERROR = YES\\n")
''')
        build = root / "build"
        for prefix in (root / "consumer prefix", root / "another prefix"):
            self.run_command([CMAKE, "-S", str(source), "-B", str(build),
                              f"-DCMAKE_INSTALL_PREFIX={prefix}"], root)
            config = (build / "Doxyfile").read_text()
            self.assertNotIn(str(prefix), config)
            self.assertIn(f'HTML_HEADER            = "{sdk}/header_template.html"', config)
        return build, sdk

    def test_installed_assets_ignore_consumer_prefix_and_support_spaces(self):
        for relative in (False, True):
            with self.subTest(relative=relative), tempfile.TemporaryDirectory(
                    prefix="qore doc assets ") as directory:
                build, sdk = self.configure_installed_assets(Path(directory), relative_template=relative)
                self.run_command(["doxygen", "Doxyfile"], build)
                html = build / "docs/html"
                self.assertIn("SDK asset fixture", (html / "index.html").read_text())
                for name in ("dox_qore.css", "Qore-Q.ico", "qore-logo-55x151-white.png"):
                    self.assertEqual((sdk / name).read_bytes(), (html / name).read_bytes())

    def test_pages_show_the_version_of_the_module(self):
        for project_version, shown in ((None, "1.0.0"), ("2.5.1", "2.5.1"), ("2.5", "2.5")):
            with self.subTest(project_version=project_version), tempfile.TemporaryDirectory(
                    prefix="qore doc version ") as directory:
                build, _ = self.configure_installed_assets(Path(directory), project_version=project_version)
                self.run_command(["doxygen", "Doxyfile"], build)
                self.assertIn(f'<span id="projectnumber">&#160;{shown}</span>',
                              (build / "docs/html/index.html").read_text())

    def test_missing_sdk_header_fails_instead_of_using_consumer_assets(self):
        with tempfile.TemporaryDirectory(prefix="qore missing doc asset ") as directory:
            build, sdk = self.configure_installed_assets(Path(directory), missing_header=True)
            result = subprocess.run(["doxygen", "Doxyfile"], cwd=build,
                                    capture_output=True, text=True, timeout=60)
            self.assertNotEqual(0, result.returncode)
            self.assertIn(str(sdk / "header_template.html"), result.stderr)
            self.assertIn("does not exist", result.stderr)

    def configure(self, root, *, language_tag=True, image_dirs=(), two_phase=False, module_indexes=False,
                  provider_icon=False, module_index_case_sense_names=None):
        source = root / "module source"
        source.mkdir(exist_ok=True)
        icon = source / "qlib/ExampleDataProvider/app.svg"
        if provider_icon:
            icon.parent.mkdir(parents=True)
            icon.write_text('<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16">'
                            '<rect width="16" height="16" fill="red"/></svg>')
        for name in image_dirs:
            (source / name).mkdir(exist_ok=True)
        language = self.make_tag(root, "language") if language_tag else root / "absent.tag"
        native = self.make_tag(root, "native")
        if two_phase:
            self.make_tag(root, "child")
        if module_indexes:
            self.make_tag(root, "SdkDependency", module_index_case_sense_names)
        input_file = source / "module.dox"
        input_file.write_text("/** @page module Module\n"
                              + ("See @ref language and " if language_tag else "See ")
                              + "@ref native.\n"
                              + ("See @ref child.\n" if two_phase else "")
                              + ("See @ref SdkDependency.\n" if module_indexes else "")
                              + ('<img src="app.svg" width="32" alt="Example app"/>\n'
                                 if provider_icon else "") + "*/\n")
        template = root / "Doxyfile.in"
        template.write_text('''QUIET = YES
INPUT = "@_dox_input@"
OUTPUT_DIRECTORY = "@CMAKE_BINARY_DIR@/output"
GENERATE_LATEX = NO
WARN_AS_ERROR = YES
IMAGE_PATH = @QORE_MODULE_DOXYGEN_IMAGE_PATH@
TAGFILES = @TAGFILES@ @QORE_CORE_DOC_TAGFILES@
''')
        script = root / "configure.cmake"
        script.write_text(f'''set(CMAKE_SOURCE_DIR "{source}")
set(CMAKE_BINARY_DIR "{root}")
include("{ROOT}/cmake/QoreMacros.cmake")
set(QORE_DOXYGEN_TAGFILE "{language}")
set(QORE_DOXYGEN_TAG_URL "https://example.invalid/language")
set(QORE_DOXYGEN_MODULE_TAG_DIR "{root}")
set(QORE_DOXYGEN_MODULE_URL "https://example.invalid/modules")
set(QORE_DOXYGEN_MODULES "{'SdkDependency;Unavailable' if module_indexes else ''}")
set(TAGFILES "\\\"{native}=https://example.invalid/native\\\"")
set(_dox_input "{input_file}")
set(QORE_DOXYGEN_IMAGES "{icon if provider_icon else ''}")
qore_configure_module_doxygen("{template}" "{root}/Doxyfile")
file(WRITE "{root}/tagfiles-after" "${{TAGFILES}}")
''')
        config = root / "Doxyfile"
        if two_phase:
            (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(TwoPhaseDocSdk NONE)
include("{script}")
set(DOXYGEN_FOUND TRUE)
set(DOXYGEN_EXECUTABLE doxygen)
add_custom_target(docs)
add_custom_target(docs-module)
add_custom_target(docs-child)
file(MAKE_DIRECTORY "${{CMAKE_BINARY_DIR}}/doxygen")
file(WRITE "${{CMAKE_BINARY_DIR}}/doxygen/Doxyfile.child" "# child\n")
qore_binary_module_two_phase_docs(module "child")
''')
            self.run_command([CMAKE, "-S", str(source), "-B", str(root)], root)
            config = root / "Doxyfile.final"
        else:
            self.run_command([CMAKE, "-P", str(script)], root)
        self.assertEqual(f'"{native}=https://example.invalid/native"',
                         (root / "tagfiles-after").read_text())
        self.run_command(["doxygen", str(config)], root)
        html = (root / "output/html/module.html").read_text()
        self.assertIn("https://example.invalid/native/native.html", html)
        return html, config.read_text(), source

    def test_provider_icon_is_copied_from_qlib(self):
        with tempfile.TemporaryDirectory(prefix="qore provider icon ") as directory:
            root = Path(directory)
            html, config, source = self.configure(root, provider_icon=True)
            self.assertRegex(html, r'(?:src|data)="app\.svg"')
            self.assertIn(f'"{source}/qlib/ExampleDataProvider"', config)
            self.assertEqual((source / "qlib/ExampleDataProvider/app.svg").read_bytes(),
                             (root / "output/html/app.svg").read_bytes())

    def test_two_phase_docs_retain_language_and_caller_indexes(self):
        with tempfile.TemporaryDirectory(prefix="qore doc two phase ") as directory:
            html, _, _ = self.configure(Path(directory), two_phase=True)
            self.assertIn("https://example.invalid/language/language.html", html)
            self.assertIn("../../child/html/child.html", html)

    def test_selected_installed_module_indexes_resolve_links(self):
        # A module's index names the files of its pages as its own documentation was generated: with
        # CASE_SENSE_NAMES = NO (the default on a case-insensitive file system, as on macOS) a page name's capitals
        # are escaped ("_sdk_dependency.html"), so a link must use the file name in the index
        for case_sense_names in ("YES", "NO"):
            with self.subTest(case_sense_names=case_sense_names), tempfile.TemporaryDirectory(
                    prefix="qore installed module indexes ") as directory:
                root = Path(directory)
                html, config, _ = self.configure(root, module_indexes=True, two_phase=True,
                                                 module_index_case_sense_names=case_sense_names)
                page = ET.parse(root / "SdkDependency.tag").find("./compound[@kind='page'][name='SdkDependency']")
                filename = page.findtext("filename")
                self.assertEqual("SdkDependency.html" if case_sense_names == "YES" else "_sdk_dependency.html",
                                 filename)
                self.assertIn("https://example.invalid/modules/SdkDependency/html/" + filename, html)
                self.assertNotIn("Unavailable.tag", config)

    def test_module_index_installation_is_optional_and_preserves_content(self):
        with tempfile.TemporaryDirectory(prefix="qore install module indexes ") as directory:
            root = Path(directory)
            tag = self.make_tag(root, "available")
            prefix = root / "sdk"
            (root / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(InstallDocIndex NONE)
include("{ROOT}/cmake/QoreMacros.cmake")
set(CMAKE_INSTALL_FULL_DATADIR "{prefix}/share")
set(QORE_INSTALL_COMPONENT_BOOTSTRAP sdk)
qore_install_module_doxygen_tag(Module "{tag}")
qore_install_module_doxygen_tag(Unavailable "{root}/absent.tag")
''')
            self.run_command([CMAKE, "-S", str(root), "-B", str(root / "build")], root)
            self.run_command([CMAKE, "--install", str(root / "build"), "--component", "sdk"], root)
            self.assertEqual(tag.read_bytes(), (prefix / "share/qore/module-tags/Module.tag").read_bytes())
            self.assertFalse((prefix / "share/qore/module-tags/Unavailable.tag").exists())

    def test_invalid_installed_module_index_name_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            script = root / "invalid.cmake"
            script.write_text(f'''include("{ROOT}/cmake/QoreMacros.cmake")
set(QORE_DOXYGEN_MODULES "../outside")
qore_configure_module_doxygen("absent.in" "output")
''')
            result = subprocess.run([CMAKE, "-P", str(script)], cwd=root, capture_output=True, text=True,
                                    timeout=60)
            self.assertNotEqual(0, result.returncode)
            self.assertIn("Invalid QORE_DOXYGEN_MODULES name", result.stderr)

    def test_external_native_module_installs_index_only_when_built(self):
        for datadir in ("default", "gnu", "empty", "relative", "absolute", "legacy-full"):
            with self.subTest(datadir=datadir), tempfile.TemporaryDirectory(
                    prefix="qore external index ") as directory:
                root = Path(directory)
                source = root / "source"
                build = root / "build"
                prefix = root / "relocated sdk"
                stage = root / "stage"
                data_path = prefix / "share"
                data_config = ""
                if datadir == "gnu":
                    data_config = "include(GNUInstallDirs)"
                elif datadir == "empty":
                    data_config = 'set(CMAKE_INSTALL_DATADIR "")'
                elif datadir == "relative":
                    data_config = 'set(CMAKE_INSTALL_DATADIR "custom data")'
                    data_path = prefix / "custom data"
                elif datadir in ("absolute", "legacy-full"):
                    data_path = root / "absolute data"
                    variable = ("CMAKE_INSTALL_DATADIR" if datadir == "absolute"
                                else "CMAKE_INSTALL_FULL_DATADIR")
                    data_config = f'set({variable} "{data_path}")'
                (source / "cmake").mkdir(parents=True)
                (source / "cmake/cmake_uninstall.cmake.in").write_text("# fixture\n")
                (source / "fixture.c").write_text("void fixture(void) {}\n")
                (source / "Doxyfile.in").write_text("PROJECT_NAME = Fixture\n")
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ExternalNativeIndex C)
include("{ROOT}/cmake/QoreMacros.cmake")
{data_config}
set(QORE_INSTALL_COMPONENT_BOOTSTRAP doc-index)
set(QORE_USERMODULE_DOXYGEN_TEMPLATE "${{CMAKE_SOURCE_DIR}}/Doxyfile.in")
set(QORE_MODULES_DIR lib/qore-modules)
set(QORE_API_VERSION 2.3)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
add_library(fixture MODULE fixture.c)
qore_binary_module_intern2(fixture 1.0 "" "2")
''')
                self.run_command([CMAKE, "-S", str(source), "-B", str(build),
                                  f"-DCMAKE_INSTALL_PREFIX={root / 'original sdk'}"], root)
                self.run_command([CMAKE, "--build", str(build), "--target", "fixture"], root)
                # Stage the complete install, just as packaging does, before any
                # documentation exists. DESTDIR also confines a bad absolute
                # destination to the fixture instead of touching the host root.
                install = [CMAKE, "-E", "env", f"DESTDIR={stage}", CMAKE,
                           "--install", str(build), "--prefix", str(prefix)]
                self.run_command(install, root)
                self.assertTrue((stage / prefix.relative_to(prefix.anchor)
                                 / "lib/qore-modules/fixture-api-2.3.qmod").is_file())
                self.assertFalse((stage / "qore").exists())
                installed = (stage / data_path.relative_to(data_path.anchor)
                             / "qore/module-tags/fixture.tag")
                self.assertFalse(installed.exists())
                tag = self.make_tag(build, "fixture")
                self.run_command(install + ["--component", "doc-index"], root)
                self.assertEqual(tag.read_bytes(), installed.read_bytes())
                self.assertEqual([installed], list(stage.rglob("*.tag")))
                self.assertFalse((root / "original sdk").exists())

    def test_language_and_module_references_with_space_paths(self):
        with tempfile.TemporaryDirectory(prefix="qore doc sdk ") as directory:
            html, config, source = self.configure(Path(directory), image_dirs=("docs", "doxygen"))
            self.assertIn("https://example.invalid/language/language.html", html)
            for name in ("docs", "doxygen"):
                self.assertIn(f'"{source / name}"', config)

    def test_sdk_without_language_index_or_image_directories(self):
        with tempfile.TemporaryDirectory(prefix="qore doc minimal ") as directory:
            html, config, _ = self.configure(Path(directory), language_tag=False)
            self.assertNotIn("example.invalid/language", html)
            self.assertNotIn("absent.tag", config)
            self.assertIn("IMAGE_PATH = \n", config)

    @unittest.skipUnless(os.name == "posix" and shutil.which("dot"), "Graphviz and sh are required")
    def test_dot_wrapper_preserves_graph_and_output_paths(self):
        with tempfile.TemporaryDirectory(prefix="qore doc graphs ") as directory:
            root = Path(directory)
            graph = root / "input graph.dot"
            svg = root / "output graph.svg"
            graph.write_text('digraph G { n [label="Qore::zzz8stringzzz9"]; }\n')
            self.run_command([str(ROOT / "doxygen/dot"), str(graph), "-Tsvg", "-o", str(svg)], root)
            self.assertIn("<string>", list(ET.parse(svg).getroot().itertext()))

    def test_native_docs_target_reads_default_directory_and_explicit_files(self):
        for explicit in (False, True):
            with self.subTest(explicit=explicit), tempfile.TemporaryDirectory(prefix="qore native docs ") as directory:
                root = Path(directory)
                source = root / "module source"
                build = root / "module build"
                source.mkdir()
                build.mkdir()
                (source / "cmake").mkdir()
                (source / "cmake/cmake_uninstall.cmake.in").write_text("# fixture\n")
                (source / "fixture.c").write_text("void fixture(void) {}\n")
                (source / "Doxyfile.in").write_text(
                    'QUIET = YES\nINPUT = @_dox_input@\nFILE_PATTERNS = *.dox\n'
                    'OUTPUT_DIRECTORY = "@_dox_output@"\nGENERATE_LATEX = NO\nWARN_AS_ERROR = YES\n')
                (build / "first page.dox").write_text("/** @page first First */\n")
                (source / "second page.dox").write_text("/** @page second Second */\n")
                inputs = ""
                if explicit:
                    inputs = ('set(MODULE_DOX_INPUT "${CMAKE_BINARY_DIR}/first page.dox" '
                              '"${CMAKE_SOURCE_DIR}/second page.dox")')
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(NativeDocInputs C)
include("{ROOT}/cmake/QoreMacros.cmake")
set(QORE_USERMODULE_DOXYGEN_TEMPLATE "${{CMAKE_SOURCE_DIR}}/Doxyfile.in")
set(QORE_MODULES_DIR lib/qore-modules)
set(QORE_API_VERSION 2.3)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_QDX_COMMAND "${{CMAKE_COMMAND}}" -E true)
{inputs}
add_library(fixture MODULE fixture.c)
qore_binary_module(fixture 1.0)
''')
                self.run_command([CMAKE, "-S", str(source), "-B", str(build)], root)
                self.run_command([CMAKE, "--build", str(build), "--target", "docs"], root)
                self.assertTrue((build / "html/first.html").is_file())
                self.assertEqual(explicit, (build / "html/second.html").is_file())

    def test_external_user_modules_only_reference_registered_indexes(self):
        for separated, native in ((False, False), (True, False), (True, True)):
            with self.subTest(separated=separated, native=native), tempfile.TemporaryDirectory(
                    prefix="qore user doc sdk ") as directory:
                root = Path(directory)
                source = root / "source"
                build = root / "build"
                build.mkdir()
                module = source / ("qlib/Fixture/Fixture.qm" if separated else "qlib/Fixture.qm")
                module.parent.mkdir(parents=True)
                module.write_text("%modern\nmodule Fixture { version = \"1.0\"; }\n")
                if separated:
                    (module.parent / "Child.qc").write_text("# child class\n")
                self.make_tag(build, "dependency")
                if native:
                    self.make_tag(build, "native")
                template = source / "Doxyfile.in"
                input_setting = '"@_dox_input@"' if native else "@_dox_input@"
                template.write_text(f'''QUIET = YES
INPUT = {input_setting}
OUTPUT_DIRECTORY = "@CMAKE_BINARY_DIR@/output"
GENERATE_LATEX = NO
WARN_AS_ERROR = YES
TAGFILES = @TAGFILES@ @QORE_CORE_DOC_TAGFILES@
''')
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(UserModuleDocSdk NONE)
include("{ROOT}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(DOXYGEN_FOUND TRUE)
set(QORE_USERMODULE_DOXYGEN_TEMPLATE "{template}")
set(QORE_QDX_COMMAND "${{CMAKE_COMMAND}}" -E true)
set(DOXYGEN_EXECUTABLE doxygen)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_DOXYGEN_TAGFILE "{root}/absent.tag")
{'set(_external_module_name native)' if native else ''}
add_custom_target(docs)
add_custom_target(docs-module)
add_custom_target(docs-dependency)
qore_external_user_module("{'qlib/Fixture' if separated else 'qlib/Fixture.qm'}" "dependency")
''')
                self.run_command([CMAKE, "-S", str(source), "-B", str(build)], root)
                header = build / "doxygen/qlib/Fixture/Fixture.qm.dox.h"
                header.write_text("/** @page fixture Fixture\nSee @ref dependency.\n"
                                  + ("See @ref native.\n" if native else "") + "*/\n")
                if separated:
                    (header.parent / "Child.qc.dox.h").write_text("/** @page child Child */\n")
                config = build / "doxygen/Doxyfile.Fixture"
                self.run_command([CMAKE, "--build", str(build), "--target", "docs-Fixture"], root)
                if separated:
                    self.assertTrue((build / "output/html/child.html").is_file())
                html = (build / "output/html/fixture.html").read_text()
                self.assertIn("../../dependency/html/dependency.html", html)
                if native:
                    self.assertIn("../../native/html/native.html", html)
                else:
                    self.assertNotIn(str(build / ".tag"), config.read_text())


class BuildTreeDocToolsTest(unittest.TestCase):
    """A module built against a Qore build tree runs that tree's documentation tools, which are scripts in its source
    tree, with the tree's qore and modules; a qore on PATH is another Qore or none at all."""

    QORE = "/qore build/qore"
    QDX = "/qore source/doxygen/qdx"
    QJAR = "/qore source/doxygen/qjar"
    BUILD_TREE_PATH = "/qore build/qlib-qmod:/qore source/qlib:/qore build/modules/astparser"

    def macro_settings(self, root, in_build_tree, module_dir=None):
        """Returns QORE_QDX_COMMAND, QORE_QJAR_COMMAND and QORE_DOCS_ENV as QoreMacros.cmake sets them."""
        source = root / ("build-tree" if in_build_tree else "installed") / "consumer"
        source.mkdir(parents=True)
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(DocTools NONE)
set(QORE_IN_BUILD_TREE {"TRUE" if in_build_tree else "FALSE"})
set(QORE_EXECUTABLE "{self.QORE}")
set(QORE_QDX_EXECUTABLE "{self.QDX}")
set(QORE_QJAR_EXECUTABLE "{self.QJAR}")
set(QORE_BUILDTREE_USER_MODULE_PATH "{self.BUILD_TREE_PATH if in_build_tree else ""}")
include("{ROOT}/cmake/QoreMacros.cmake")
file(WRITE "${{CMAKE_BINARY_DIR}}/result.txt" "${{QORE_QDX_COMMAND}}\\n${{QORE_QJAR_COMMAND}}\\n${{QORE_DOCS_ENV}}\\n")
''')
        env = {name: value for name, value in os.environ.items() if name not in ("QORE_MODULE_DIR", "QORE_DOC_DEFINES")}
        if module_dir is not None:
            env["QORE_MODULE_DIR"] = module_dir
        build = source.parent / "build"
        result = subprocess.run([CMAKE, "-S", str(source), "-B", str(build)], capture_output=True, text=True,
                                timeout=60, env=env)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return (build / "result.txt").read_text().splitlines()

    def test_build_tree_tools_run_with_its_qore_and_modules(self):
        with tempfile.TemporaryDirectory(prefix="qore doc tools ") as directory:
            qdx, qjar, docs_env = self.macro_settings(Path(directory), True)
            self.assertEqual(f"{self.QORE};{self.QDX}", qdx)
            self.assertEqual(f"{self.QORE};{self.QJAR}", qjar)
            self.assertEqual(f"QORE_MODULE_DIR={self.BUILD_TREE_PATH}", docs_env.split(";")[0])

    def test_build_tree_modules_come_before_the_environment(self):
        with tempfile.TemporaryDirectory(prefix="qore doc tools ") as directory:
            _, _, docs_env = self.macro_settings(Path(directory), True, "/other modules")
            self.assertEqual(f"QORE_MODULE_DIR={self.BUILD_TREE_PATH}:/other modules", docs_env.split(";")[0])

    def test_installed_tools_are_unchanged(self):
        with tempfile.TemporaryDirectory(prefix="qore doc tools ") as directory:
            root = Path(directory)
            qdx, qjar, docs_env = self.macro_settings(root, False)
            self.assertEqual(self.QDX, qdx)
            self.assertEqual(self.QJAR, qjar)
            self.assertTrue(docs_env.startswith("QORE_DOC_DEFINES="), docs_env)
            shutil.rmtree(root / "installed")
            _, _, docs_env = self.macro_settings(root, False, "/other modules")
            self.assertEqual("QORE_MODULE_DIR=/other modules", docs_env.split(";")[0])


if __name__ == "__main__":
    unittest.main()
