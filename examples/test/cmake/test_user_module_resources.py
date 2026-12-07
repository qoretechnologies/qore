#!/usr/bin/env python3
"""Verify source-only module resource installs with CMAKE_EXECUTABLE (or cmake).

The docs-fast render uses Qore from QORE_TEST_BUILD_DIR (the checkout's build/ by default).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
import shutil
import sys
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

if __package__:
    from .build_tools import build_tool
else:
    from build_tools import build_tool

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
QORE_EXE = "qore.exe" if os.name == "nt" else "qore"


class UserModuleResourcesTest(unittest.TestCase):
    def test_docs_fast_from_out_of_tree_build(self):
        # The render loads binary modules from the qore's own build tree, so only a build directory can select it:
        # QORE_BINARY alone may name an installed qore whose modules belong to another libqore (qore#8698)
        qore = build_tool(ROOT, "qore")
        build_dir = qore.parent
        doxygen = shutil.which("doxygen")
        if not doxygen:
            self.skipTest("Rendering a module requires Doxygen")
        with tempfile.TemporaryDirectory(prefix="qore-doc-assets-") as directory:
            root = Path(directory)
            source, build = root / "source tree", root / "separate build"
            assets = source / "doxygen"
            (assets / "qlib").mkdir(parents=True)
            template = Path("qlib/Doxyfile.cmake.tmpl")
            shutil.copyfile(ROOT / "doxygen" / template, assets / template)
            for name in ("header_template.html", "footer_template.html", "dox_qore.css", "Qore-Q.ico",
                         "qore-logo-55x151-white.png"):
                shutil.copyfile(ROOT / "doxygen" / name, assets / name)
            module = source / "qlib/DocFixture"
            module.mkdir(parents=True)
            (module / "DocFixture.qm").write_text('''module DocFixture {
    version = "1.0";
    desc = "Module documentation fixture";
    author = "Qore";
    url = "https://qore.org";
    license = "MIT";
}
/** @mainpage Out-of-tree module documentation */
''')
            (module / "extra file.txt").write_text("module asset\n")
            (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(DocAssets NONE)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_BUILD_AOT_MODULES OFF)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(DOXYGEN_FOUND TRUE)
set(DOXYGEN_EXECUTABLE "{Path(doxygen).as_posix()}")
set(QORE_QDX_COMMAND "{qore.as_posix()}" "{ROOT.as_posix()}/doxygen/qdx")
set(QORE_USER_MODULES_DIR share/qore-modules)
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
qore_user_module("qlib/DocFixture" "extra file.txt")
''')
            env = os.environ.copy()
            module_dirs = [ROOT / "qlib", *sorted((build_dir / "modules").glob("*/"))]
            if env.get("QORE_MODULE_DIR"):
                module_dirs.extend(env["QORE_MODULE_DIR"].split(os.pathsep))
            env["QORE_MODULE_DIR"] = os.pathsep.join(map(str, module_dirs))
            for command in ([CMAKE, "-S", source, "-B", build],
                            [CMAKE, "--build", build, "--target", "docs-fast-DocFixture"]):
                result = subprocess.run(command, capture_output=True, text=True, timeout=90, env=env)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            html = build / "docs/modules/DocFixture/html"
            page = (html / "index.html").read_text()
            self.assertIn("Out-of-tree module documentation", page)
            self.assertIn("custom footer", page)
            self.assertIn("Qore-Q.ico", page)
            for name in ("dox_qore.css", "Qore-Q.ico"):
                self.assertEqual((assets / name).read_bytes(), (html / name).read_bytes())
            self.assertEqual("module asset\n", (html / "extra file.txt").read_text())

    def test_docs_fast_skips_when_only_an_installed_qore_exists(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            installed = root / QORE_EXE
            installed.touch(mode=0o755)
            build = root / "build"
            with patch.dict(os.environ, PATH=str(root), QORE_BINARY=str(installed)), patch(__name__ + ".ROOT", root):
                os.environ.pop("QORE_TEST_BUILD_DIR", None)
                self.assertIsNotNone(shutil.which("qore"))
                with self.assertRaises(unittest.SkipTest) as skipped:
                    self.test_docs_fast_from_out_of_tree_build()
                self.assertIn(str(build), str(skipped.exception))

    def test_build_time_configuration_and_reciprocal_links(self):
        doxygen = shutil.which("doxygen")
        if not doxygen:
            self.skipTest("Doxygen is required for rendered-link verification")
        with tempfile.TemporaryDirectory(prefix="qore-qlib-doc-passes-") as directory:
            root = Path(directory)
            source, build = root / "source with spaces", root / "build with spaces"
            (source / "qlib").mkdir(parents=True)
            for name, peer in (("App", "Reference"), ("Reference", "App")):
                (source / "qlib" / f"{name}.qm").write_text("%modern\n")
                (source / f"{name}.dox").write_text(
                    f'/** @mainpage {name}\n@section {name.lower()}intro Introduction\n'
                    f'@ref {peer.lower()}intro "{peer}"\n*/\n')
            # Both doc passes import Unused. Only the final pass links to
            # Reference. Searching App should still find every Reference symbol.
            (source / "qlib/App.qm").write_text("%modern\n%requires Unused\n")
            (source / "qlib/Unused.qm").write_text("%modern\n")
            (source / "Unused.dox").write_text("/** @mainpage Unused */\n")
            for name in ("App", "Reference", "Unused"):
                (source / f"{name}.h").write_text(
                    f"/** A searchable class. */ class {name}Symbol {{}};\n")
            # Model qdx's build-time regeneration of the base Doxyfile. Phase
            # settings must survive both the initial build and a repeated build.
            (source / "qdx.py").write_text(r'''import sys
from pathlib import Path
if any(arg.endswith("Doxyfile.cmake.tmpl") for arg in sys.argv):
    template = next(i for i, arg in enumerate(sys.argv) if arg.endswith("Doxyfile.cmake.tmpl"))
    config = Path(sys.argv[template + 1])
    name = config.name.removeprefix("Doxyfile.")
    build = config.parent.parent
    source = Path(__file__).parent
    tags = " ".join(arg[2:] for arg in sys.argv if arg.startswith("-t"))
    config.write_text(f"""PROJECT_NAME = {name}
INPUT = "{source / (name + '.dox')}" "{source / (name + '.h')}"
TAGFILES = {tags}
EXTERNAL_PAGES = NO
EXTERNAL_GROUPS = NO
OUTPUT_DIRECTORY = "{build / 'docs/modules' / name}"
GENERATE_TAGFILE = "{build / (name + '.tag')}"
GENERATE_LATEX = NO
QUIET = YES
WARN_IF_DOC_ERROR = YES
WARN_AS_ERROR = YES
""")
''')
            (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QlibDocPasses NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(DOXYGEN_FOUND TRUE)
set(DOXYGEN_EXECUTABLE "{doxygen}")
set(QORE_QDX_COMMAND "{sys.executable}" "${{CMAKE_SOURCE_DIR}}/qdx.py")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
set(QORE_DOC_EXTRA_MODULES_App Reference)
set(QORE_DOC_EXTRA_MODULES_Reference App)
set(QORE_DOC_PRUNE_SEARCH "{sys.executable}" -I "{ROOT.as_posix()}/doxygen/prune-module-search.py")
qore_user_module("qlib/Unused.qm")
qore_user_module("qlib/App.qm")
qore_user_module("qlib/Reference.qm")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
''')
            result = subprocess.run([CMAKE, "-S", str(source), "-B", str(build)],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertFalse((build / "doxygen/Doxyfile.App").exists())
            for iteration in range(2):
                result = subprocess.run([CMAKE, "--build", str(build), "--target", "docs", "-j2"],
                                        capture_output=True, text=True, timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertNotIn("warning:", (result.stdout + result.stderr).lower())
                for name, peer in (("App", "Reference"), ("Reference", "App")):
                    html = (build / f"docs/modules/{name}/html/index.html").read_text()
                    self.assertIn(f'../../{peer}/html/index.html#{peer.lower()}intro', html)
                    tag = build / f"{name}.tag"
                    timestamp = tag.stat().st_mtime_ns
                    result = subprocess.run([doxygen, str(build / f"doxygen/Doxyfile.{name}.final")],
                                            cwd=build, capture_output=True, text=True, timeout=30)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    self.assertEqual(timestamp, tag.stat().st_mtime_ns)
                # The manual Doxygen invocation above restored the complete
                # search index. Check this positive control before rebuilding.
                search = build / "docs/modules/App/html/search"

                def index():
                    return "".join(shard.read_text() for shard in search.glob("all_*.js"))

                self.assertIn("UnusedSymbol", index())
                for target in ("docs-fast-App", "docs-App", "docs-App-final"):
                    result = subprocess.run([CMAKE, "--build", str(build), "--target", target],
                                            capture_output=True, text=True, timeout=60)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    symbols = index()
                    self.assertIn("AppSymbol", symbols)
                    self.assertNotIn("UnusedSymbol", symbols)
                    if target.endswith("-final"):
                        self.assertIn("ReferenceSymbol", symbols)
            # Final rendering must still reject genuinely broken references.
            with (source / "App.dox").open("a") as output:
                output.write("/** @page broken Broken\n@ref nonexistentintro\n*/\n")
            result = subprocess.run([CMAKE, "--build", str(build), "--target", "docs", "-j2"],
                                    capture_output=True, text=True, timeout=60)
            self.assertNotEqual(0, result.returncode)
            self.assertIn("nonexistentintro", result.stdout + result.stderr)

    def test_same_named_class_files_are_isolated_across_final_passes(self):
        doxygen = shutil.which("doxygen")
        if not doxygen:
            self.skipTest("Doxygen is required for rendered-link verification")
        with tempfile.TemporaryDirectory(prefix="qore-qlib-doc-collision-") as directory:
            root = Path(directory)
            source, build = root / "source with spaces", root / "build with spaces"
            for name, peer in (("App", "Reference"), ("Reference", "App")):
                module = source / "qlib" / name
                module.mkdir(parents=True)
                (module / f"{name}.qm").write_text(
                    f'/** @mainpage {name}\n@section {name.lower()}intro Introduction\n'
                    f'@ref {name}::Shared "Local class" and @ref {peer.lower()}intro "Peer"\n*/\n')
                (module / "Shared.qc").write_text(
                    f'namespace {name} {{ /** The {name} class. */ class Shared {{}}; }}\n')
            # Model qdx's documented output contract: separated .qc files are
            # emitted beside the requested .qm output, retaining their basenames.
            (source / "qdx.py").write_text(r'''import sys
from pathlib import Path
if "--post" in sys.argv:
    sys.exit(0)
if any(arg.endswith("Doxyfile.cmake.tmpl") for arg in sys.argv):
    index = next(i for i, arg in enumerate(sys.argv) if arg.endswith("Doxyfile.cmake.tmpl"))
    config = Path(sys.argv[index + 1])
    name = config.name.removeprefix("Doxyfile.")
    output = Path(next(arg for arg in sys.argv if arg.startswith("-M=")).split(":", 1)[1])
    build = config.parent.parent
    config.write_text(f"""PROJECT_NAME = {name}
INPUT = "{output}" "{output.parent / 'Shared.qc.dox.h'}"
OUTPUT_DIRECTORY = "{build / 'docs/modules' / name}"
GENERATE_TAGFILE = "{build / (name + '.tag')}"
GENERATE_LATEX = NO
QUIET = YES
WARN_IF_DOC_ERROR = YES
WARN_AS_ERROR = YES
""")
else:
    source, output = map(Path, sys.argv[-2:])
    if source.is_dir():
        source = source / (source.name + ".qm")
    output.write_text(source.read_text())
    (output.parent / "Shared.qc.dox.h").write_text((source.parent / "Shared.qc").read_text())
''')
            (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ModuleDocCollision NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(QORE_GENERATE_JAVA_BINDINGS OFF)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(DOXYGEN_FOUND TRUE)
set(DOXYGEN_EXECUTABLE "{doxygen}")
set(QORE_QDX_COMMAND "{sys.executable}" "${{CMAKE_SOURCE_DIR}}/qdx.py")
foreach(target qore docs docs-lang docs-lib)
    add_custom_target(${{target}})
endforeach()
set(QORE_DOC_EXTRA_MODULES_App Reference)
set(QORE_DOC_EXTRA_MODULES_Reference App)
qore_user_module("qlib/App")
qore_user_module("qlib/Reference")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
''')
            result = subprocess.run([CMAKE, "-S", str(source), "-B", str(build)],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            # Serial initial passes reproduce the overwrite deterministically;
            # this must work without relying on a lucky parallel schedule.
            for name in ("App", "Reference"):
                result = subprocess.run([CMAKE, "--build", str(build), "--target", f"docs-{name}"],
                                        capture_output=True, text=True, timeout=60)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            for name in ("App", "Reference"):
                result = subprocess.run([doxygen, str(build / f"doxygen/Doxyfile.{name}.final")],
                                        cwd=build, capture_output=True, text=True, timeout=30)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertEqual("", result.stderr)
                html = (build / f"docs/modules/{name}/html/index.html").read_text()
                tag = ET.parse(build / f"{name}.tag").getroot()
                filename = next(compound.findtext("filename") for compound in tag.findall("compound")
                                if compound.findtext("name") == f"{name}::Shared")
                self.assertIn(f'href="{filename}"', html)
                self.assertTrue((build / f"docs/modules/{name}/html" / filename).is_file())
                generated = build / f"doxygen/qlib/{name}/Shared.qc.dox.h"
                self.assertEqual((source / f"qlib/{name}/Shared.qc").read_text(), generated.read_text())
            self.assertFalse((build / "doxygen/qlib/Shared.qc.dox.h").exists())
            result = subprocess.run([CMAKE, "--build", str(build), "--target", "docs", "-j2"],
                                    capture_output=True, text=True, timeout=60)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertNotIn("warning:", (result.stdout + result.stderr).lower())

    def test_documentation_only_dependencies(self):
        for docs_enabled in (False, True):
            with self.subTest(docs_enabled=docs_enabled), tempfile.TemporaryDirectory(
                    prefix="qore-module-doc-only-") as directory:
                root = Path(directory)
                source = root / "source with spaces"
                modules = source / "qlib"
                modules.mkdir(parents=True)
                (modules / "App.qm").write_text("%modern\n%requires Runtime\n")
                (modules / "Runtime.qm").write_text("%modern\n")
                (modules / "Reference.qm").write_text("%modern\n%requires Leaf\n")
                (modules / "Leaf.qm").write_text("%modern\n")
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ModuleDocOnly NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_DOC_EXTRA_MODULES_App Reference Runtime Reference)
# Reciprocal documentation references must not create a build cycle.
set(QORE_DOC_EXTRA_MODULES_Reference App)
set(DOXYGEN_EXECUTABLE "${{CMAKE_COMMAND}}" -E echo)
set(QORE_QDX_COMMAND "${{CMAKE_COMMAND}}" -E true)
add_custom_target(docs)
file(MAKE_DIRECTORY "${{CMAKE_BINARY_DIR}}/doxygen")
foreach(mod App Runtime Reference Leaf)
    add_custom_target(${{mod}}-qmod)
    if ({"TRUE" if docs_enabled else "FALSE"})
        add_custom_target(docs-${{mod}}
            COMMAND "${{CMAKE_COMMAND}}" -E touch
                "${{CMAKE_BINARY_DIR}}/doxygen/Doxyfile.${{mod}}" VERBATIM)
    endif()
endforeach()
set_property(GLOBAL PROPERTY QORE_USER_MODULE_TARGETS App Runtime Reference Leaf)
_qore_collect_module_doc_tags(App tags ${{QORE_DOC_EXTRA_MODULES_App}})
string(REPLACE ";" "\\n" lines "${{tags}}")
file(WRITE "${{CMAKE_BINARY_DIR}}/tags.txt" "${{lines}}\\n")
QORE_FINALIZE_USER_MODULE_DEPENDENCIES()
get_target_property(aot App-qmod MANUALLY_ADDED_DEPENDENCIES)
file(WRITE "${{CMAKE_BINARY_DIR}}/aot.txt" "${{aot}}")
if (TARGET docs-App)
    get_target_property(docs docs-App MANUALLY_ADDED_DEPENDENCIES)
    file(WRITE "${{CMAKE_BINARY_DIR}}/docs.txt" "${{docs}}")
    get_target_property(final docs-App-final MANUALLY_ADDED_DEPENDENCIES)
    file(WRITE "${{CMAKE_BINARY_DIR}}/final.txt" "${{final}}")
endif()
''')
                build = root / "build"
                result = subprocess.run([CMAKE, "-S", str(source), "-B", str(build)],
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertNotIn("Warning", result.stderr)
                self.assertEqual([
                    "Runtime.tag=../../Runtime/html", "Reference.tag=../../Reference/html",
                    "Leaf.tag=../../Leaf/html",
                ], (build / "tags.txt").read_text().splitlines())
                self.assertEqual("Runtime-qmod", (build / "aot.txt").read_text())
                if docs_enabled:
                    self.assertEqual("docs-Runtime", (build / "docs.txt").read_text())
                    self.assertEqual({"docs-App", "docs-Reference", "docs-Runtime"},
                                     set((build / "final.txt").read_text().split(";")))
                    final = (build / "doxygen/Doxyfile.App.final").read_text()
                    self.assertFalse((build / "doxygen/Doxyfile.App").exists())
                    self.assertIn(f'@INCLUDE = "{build}/doxygen/Doxyfile.App"', final)
                    self.assertNotIn("Runtime.tag=", final)
                    self.assertIn("Reference.tag=../../Reference/html", final)
                    self.assertIn("Leaf.tag=../../Leaf/html", final)
                    self.assertIn("GENERATE_TAGFILE =\n", final)
                    result = subprocess.run([CMAKE, "--build", str(build), "--target", "docs", "-j2"],
                                            capture_output=True, text=True, timeout=30)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    self.assertNotIn("Warning", result.stderr)
                else:
                    self.assertFalse((build / "docs.txt").exists())

    def test_transitive_documentation_tags(self):
        with tempfile.TemporaryDirectory(prefix="qore-module-doc-tags-") as directory:
            root = Path(directory)
            source = root / "source with spaces"
            modules = source / "qlib"
            modules.mkdir(parents=True)
            # Shared/cyclic dependencies must be visited once. Optional and unavailable
            # external modules must not introduce nonexistent tag-file inputs.
            (modules / "App.qm").write_text("%modern\n%requires Shared\n%requires Leaf\n")
            (modules / "Shared.qm").write_text(
                "%modern\n%requires(reexport) native\n%requires Leaf\n%requires external\n"
                "%try-module optional\n%requires unbuilt\n")
            (modules / "Leaf.qm").write_text("%modern\n%requires Shared\n%requires App\n")
            for name in ("native", "unbuilt"):
                (source / "modules" / name).mkdir(parents=True)
            (source / "modules/native/CMakeLists.txt").write_text("add_custom_target(docs-native)\n")
            (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ModuleDocTags NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
add_subdirectory(modules/native)
_qore_collect_module_doc_tags(App tags)
string(REPLACE ";" "\\n" lines "${{tags}}")
file(WRITE "${{CMAKE_BINARY_DIR}}/tags.txt" "${{lines}}\\n")
''')
            build = root / "build with spaces"
            result = subprocess.run([CMAKE, "-S", str(source), "-B", str(build)],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(0, result.returncode, result.stdout + result.stderr)
            self.assertNotIn("Warning", result.stderr)
            self.assertEqual([
                "Shared.tag=../../Shared/html", "Leaf.tag=../../Leaf/html",
                f"{build}/modules/native/native.tag=../../native/html",
            ], (build / "tags.txt").read_text().splitlines())

    def test_external_documentation_inputs(self):
        # Doxyfile values are whitespace-delimited; each input is quoted so that a path with a space stays one input.
        for separated, build_name in ((False, "build~snapshot"), (True, "build~snapshot"),
                                      (False, "build snapshot"), (True, "build snapshot")):
            with self.subTest(separated=separated, build=build_name), tempfile.TemporaryDirectory(
                    prefix="qore-module-doc-inputs-") as directory:
                root = Path(directory)
                source = root / "source"
                module = source / ("qlib/Fixture" if separated else "qlib")
                module.mkdir(parents=True)
                (module / "Fixture.qm").write_text("%modern\n")
                sources = ["Fixture.qm"]
                if separated:
                    (module / "Part.qc").write_text("# fixture\n")
                    sources.append("Part.qc")
                # Resource names containing Qore suffixes must not become inputs.
                resources = ("logo.svg", "logo.qm.svg", "schema.yaml", "schema.json", "wire.proto")
                for name in resources:
                    (module / name).write_text("resource\n")
                (source / "Doxyfile.in").write_text("INPUT = @_dox_input@\n")
                registration = "qlib/Fixture" if separated else "qlib/Fixture.qm"
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ModuleDocInputs NONE)
set(QORE_MODULE_DIR_FOR_DOCS "${{CMAKE_SOURCE_DIR}}/qlib:${{CMAKE_BINARY_DIR}}/modules")
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(DOXYGEN_FOUND TRUE)
set(QORE_USERMODULE_DOXYGEN_TEMPLATE "${{CMAKE_SOURCE_DIR}}/Doxyfile.in")
set(QORE_QDX_COMMAND "${{CMAKE_COMMAND}}" -E true)
set(DOXYGEN_EXECUTABLE "${{CMAKE_COMMAND}}" -E true)
set(QORE_USER_MODULES_DIR share/qore-modules)
add_custom_target(docs)
add_custom_target(docs-module)
qore_external_user_module("{registration}" "")
''')
                build = root / build_name
                result = subprocess.run([CMAKE, "-S", str(source), "-B", str(build)],
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                self.assertNotIn("Warning", result.stderr)
                inputs = " ".join(f'"{build / "doxygen/qlib/Fixture" / (name + ".dox.h")}"' for name in sources)
                self.assertEqual(f"INPUT = {inputs}\n", (build / "doxygen/Doxyfile.Fixture").read_text())
                result = subprocess.run([CMAKE, "--build", str(build), "--target", "docs"],
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(0, result.returncode, result.stdout + result.stderr)

    def test_directory_resources(self):
        for registration in ('qore_user_module("qlib/Fixture")',
                             'qore_external_user_module("qlib/Fixture" "")',
                             'qore_user_modules("qlib/Fixture")'):
            with self.subTest(registration=registration), tempfile.TemporaryDirectory(
                    prefix="qore-module-resources-") as directory:
                root = Path(directory)
                source = root / "source with spaces"
                module = source / "qlib/Fixture"
                module.mkdir(parents=True)
                resources = {"Fixture.qm": "%modern\n", "Part.qc": "# fixture\n",
                             "schema.json": '{"paths": {}}\n', "schema.yaml": "paths: {}\n",
                             "logo.svg": "<svg/>\n", "wire.proto": 'syntax = "proto3";\n'}
                for name, content in resources.items():
                    (module / name).write_text(content)
                (module / "unpackaged.txt").write_text("not a module resource")
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ModuleResources NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(DOXYGEN_FOUND FALSE)
set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen TRUE)
set(QORE_USER_MODULES_DIR share/qore-modules)
set(QORE_QM_SOURCE_INSTALL_COMPONENT source-modules)
{registration}
''')
                build = root / "build-debug"
                install = root / "install"
                for command in ([CMAKE, "-S", str(source), "-B", str(build),
                                 f"-DCMAKE_INSTALL_PREFIX={install}"],
                                [CMAKE, "--install", str(build), "--component", "source-modules"]):
                    result = subprocess.run(command, capture_output=True, text=True, timeout=30)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    self.assertNotIn("Warning", result.stderr)
                installed = install / "share/qore-modules/Fixture"
                self.assertEqual(set(resources), {path.name for path in installed.iterdir()})
                for name, content in resources.items():
                    self.assertEqual(content, (installed / name).read_text())

    def test_module_dir_catalogs_removed(self):
        # catalogs are installed only into the catalog tree; the catalog directories that a copy of the sources left
        # beside the installed sources are removed by the install, which never updates them (qore#8869); the legacy
        # qore_user_modules() installs no catalogs
        for registration in ('qore_user_module("qlib/Fixture")',
                             'qore_external_user_module("qlib/Fixture" "")'):
            for destdir in (False, True):
                with self.subTest(registration=registration, destdir=destdir), tempfile.TemporaryDirectory(
                        prefix="qore-module-dir-catalogs-") as directory:
                    root = Path(directory)
                    source = root / "source with spaces"
                    module = source / "qlib/Fixture"
                    (module / "i18n/fixture-domain").mkdir(parents=True)
                    (module / "Fixture.qm").write_text("%modern\n")
                    (module / "i18n/fixture-domain/en-US.json").write_text('{"current": "message"}\n')
                    (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(ModuleDirCatalogs NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(DOXYGEN_FOUND FALSE)
set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen TRUE)
set(QORE_USER_MODULES_DIR share/qore-modules/)
set(QORE_CATALOG_DIR share/qore/i18n)
set(QORE_QM_SOURCE_INSTALL_COMPONENT source-modules)
{registration}
''')
                    build = root / "build-debug"
                    prefix = root / "install prefix"
                    env = os.environ.copy()
                    env.pop("DESTDIR", None)
                    staged = prefix
                    if destdir:
                        env["DESTDIR"] = str(root / "stage")
                        staged = Path(str(root / "stage") + str(prefix))
                    modules = staged / "share/qore-modules"
                    # what a copy of an earlier generation of the sources left: a split-dir and a flat catalog
                    # directory of the module, and one of another module, which is not this install's to remove
                    for path in ("Fixture/i18n/fixture-domain/en-US.json", "Fixture/i18n/dropped-domain/en-US.json",
                                 "Fixture.i18n/fixture-domain.en-US.json", "Other/i18n/other-domain/en-US.json"):
                        (modules / path).parent.mkdir(parents=True, exist_ok=True)
                        (modules / path).write_text('{"stale": "message"}\n')
                    for command in ([CMAKE, "-S", str(source), "-B", str(build),
                                     f"-DCMAKE_INSTALL_PREFIX={prefix}"],
                                    [CMAKE, "--install", str(build), "--component", "source-modules"]):
                        result = subprocess.run(command, capture_output=True, text=True, timeout=30, env=env)
                        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                        self.assertNotIn("Warning", result.stderr)
                    self.assertIn("Removing stale module catalogs: ", result.stdout)
                    # the module directory is given with a trailing slash, as an installed Qore's configuration does
                    self.assertNotIn("//", result.stdout.split("Removing stale module catalogs: ", 1)[1].splitlines()[0])
                    self.assertEqual({"Fixture.qm"}, {path.name for path in (modules / "Fixture").iterdir()})
                    self.assertFalse((modules / "Fixture.i18n").exists())
                    self.assertTrue((modules / "Other/i18n/other-domain/en-US.json").is_file())
                    self.assertEqual('{"current": "message"}\n',
                                     (staged / "share/qore/i18n/fixture-domain/en-US/Fixture.json").read_text())
                    # with nothing left to remove, the next install reports no removal
                    result = subprocess.run([CMAKE, "--install", str(build), "--component", "source-modules"],
                                            capture_output=True, text=True, timeout=30, env=env)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    self.assertNotIn("Removing stale module catalogs", result.stdout)

    def test_linked_module_dir_catalogs_kept(self):
        # a module directory that is a symbolic link to a checkout's module (qlib/<Module>) is not a copy: its i18n/ is
        # the checkout's catalog source, which the install must not remove (qore#8869); a flat <Module>.i18n beside the
        # link is still a leftover
        for destdir in (False, True):
            with self.subTest(destdir=destdir), tempfile.TemporaryDirectory(
                    prefix="qore-linked-module-dir-catalogs-") as directory:
                root = Path(directory)
                source = root / "source with spaces"
                module = source / "qlib/Fixture"
                (module / "i18n/fixture-domain").mkdir(parents=True)
                (module / "Fixture.qm").write_text("%modern\n")
                (module / "i18n/fixture-domain/en-US.json").write_text('{"current": "message"}\n')
                (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(LinkedModuleDirCatalogs NONE)
include("{ROOT.as_posix()}/cmake/QoreMacros.cmake")
set(QORE_BUILD_AOT_MODULES OFF)
set(DOXYGEN_FOUND FALSE)
set(CMAKE_DISABLE_FIND_PACKAGE_Doxygen TRUE)
set(QORE_USER_MODULES_DIR share/qore-modules/)
set(QORE_CATALOG_DIR share/qore/i18n)
set(QORE_QM_SOURCE_INSTALL_COMPONENT source-modules)
qore_user_module("qlib/Fixture")
''')
                build = root / "build-debug"
                prefix = root / "install prefix"
                env = os.environ.copy()
                env.pop("DESTDIR", None)
                staged = prefix
                if destdir:
                    env["DESTDIR"] = str(root / "stage")
                    staged = Path(str(root / "stage") + str(prefix))
                modules = staged / "share/qore-modules"
                checkout = root / "checkout/qlib/Fixture"
                (checkout / "i18n/fixture-domain").mkdir(parents=True)
                (checkout / "i18n/fixture-domain/en-US.json").write_text('{"checkout": "message"}\n')
                modules.mkdir(parents=True)
                (modules / "Fixture").symlink_to(checkout, target_is_directory=True)
                (modules / "Fixture.i18n").mkdir()
                (modules / "Fixture.i18n/fixture-domain.en-US.json").write_text('{"stale": "message"}\n')
                for command in ([CMAKE, "-S", str(source), "-B", str(build), f"-DCMAKE_INSTALL_PREFIX={prefix}"],
                                [CMAKE, "--install", str(build), "--component", "source-modules"]):
                    result = subprocess.run(command, capture_output=True, text=True, timeout=30, env=env)
                    self.assertEqual(0, result.returncode, result.stdout + result.stderr)
                    self.assertNotIn("Warning", result.stderr)
                self.assertEqual('{"checkout": "message"}\n',
                                 (checkout / "i18n/fixture-domain/en-US.json").read_text())
                self.assertIn("Keeping module catalogs in a linked module directory: ", result.stdout)
                self.assertIn("Removing stale module catalogs: ", result.stdout)
                self.assertFalse((modules / "Fixture.i18n").exists())
                self.assertTrue((modules / "Fixture").is_symlink())
                self.assertEqual('{"current": "message"}\n',
                                 (staged / "share/qore/i18n/fixture-domain/en-US/Fixture.json").read_text())


if __name__ == "__main__":
    unittest.main()
