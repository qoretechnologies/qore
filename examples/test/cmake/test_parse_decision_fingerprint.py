#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Verify that every source that decides parse-time choices is in the qcc format fingerprint (qore#9142)."""

import os
from pathlib import Path
import re
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
# the drivers run with cmake -P set the minimum version of the top-level CMakeLists.txt, as an included module runs
# under the policies of its project; the module itself must not need any (see test_the_check_needs_no_policies)
PRELUDE = "cmake_minimum_required(VERSION 3.14)\n"
MODULE = ROOT / "cmake" / "QoreParseDecisionSources.cmake"

NAMED = (
    "include/qore/intern/QoreTypeInfo.h",
    "lib/QoreTypeInfo.cpp",
    "lib/QoreTypeSpecMatchHandlers.cpp",
    "lib/Function.cpp",
    "lib/QoreClass.cpp",
    "include/qore/intern/QoreClassIntern.h",
    "include/qore/intern/typed_hash_decl_private.h",
    "lib/TypedHashDecl.cpp",
    "include/qore/intern/qore_enum_decl_private.h",
    "lib/QoreEnumDecl.cpp",
    # found by their content
    "lib/BarewordNode.cpp",
    "include/qore/intern/NewComplexTypeNode.h",
)

# the files of _qcc_format_excluded_sources in CMakeLists.txt, as an argument of the drivers
EXCLUDED = ";".join(f"{ROOT}/{name}" for name in re.findall(
    r"\$\{CMAKE_SOURCE_DIR\}/(\S+)", re.search(r"set\(_qcc_format_excluded_sources\n(.*?)\n\)",
                                                (ROOT / "CMakeLists.txt").read_text(), re.S).group(1)))


def fingerprinted_sources():
    """The files of _qcc_format_sources in CMakeLists.txt, as paths relative to the source tree."""
    text = (ROOT / "CMakeLists.txt").read_text()
    match = re.search(r"set\(_qcc_format_sources\n(.*?)\n\)", text, re.S)
    assert match, "_qcc_format_sources not found in CMakeLists.txt"
    sources = []
    for line in match.group(1).splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        assert line.startswith("${CMAKE_SOURCE_DIR}/"), line
        sources.append(line[len("${CMAKE_SOURCE_DIR}/"):])
    return sources


class ParseDecisionFingerprintTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-parse-decision-")
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)

    def check(self, fingerprinted):
        """Runs the configure-time check on the given fingerprinted sources; returns (rc, output, missing)."""
        driver = self.root / "driver.cmake"
        driver.write_text(f'''{PRELUDE}include("{MODULE}")
set(_sources)
foreach(_s IN LISTS FINGERPRINTED)
    list(APPEND _sources "{ROOT}/${{_s}}")
endforeach()
set(QORE_PARSE_DECISION_EXCLUDED_SOURCES "{EXCLUDED}")
qore_check_parse_decision_sources(_missing "{ROOT}" ${{_sources}})
foreach(_m IN LISTS _missing)
    file(RELATIVE_PATH _r "{ROOT}" "${{_m}}")
    message(STATUS "MISSING ${{_r}}")
endforeach()
''')
        result = subprocess.run([CMAKE, f"-DFINGERPRINTED={';'.join(fingerprinted)}", "-P", str(driver)],
                                text=True, capture_output=True, timeout=60)
        output = result.stdout + result.stderr
        missing = re.findall(r"MISSING (\S+)", output)
        return result.returncode, output, missing

    def parse_decision_sources(self):
        driver = self.root / "list.cmake"
        driver.write_text(f'''{PRELUDE}include("{MODULE}")
set(_excluded "{EXCLUDED}")
qore_parse_decision_sources(_s "{ROOT}" ${{_excluded}})
foreach(_x IN LISTS _s)
    file(RELATIVE_PATH _r "{ROOT}" "${{_x}}")
    message(STATUS "SRC ${{_r}}")
endforeach()
''')
        result = subprocess.run([CMAKE, "-P", str(driver)], text=True, capture_output=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return re.findall(r"SRC (\S+)", result.stdout + result.stderr)

    def test_the_list_names_the_decision_sources(self):
        sources = self.parse_decision_sources()
        for named in NAMED:
            self.assertIn(named, sources)
        # the type matching families are globbed
        self.assertIn("include/qore/intern/QoreTypeSpecMatchRegistry.h", sources)
        self.assertIn("lib/QoreTypeSpecMatchRegistry.cpp", sources)
        for source in sources:
            self.assertTrue((ROOT / source).is_file(), source)

    def test_a_new_source_is_found_by_its_content(self):
        """A file that makes a parse decision is checked without being listed; one that only reads it is not."""
        files = {
            "lib/QoreTypeInfo.cpp": "",
            "lib/NewNode.cpp": "int NewNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {\n}\n",
            "lib/NewLiteral.cpp":
                "int NewLiteral::parseInit(QoreValue& val, QoreParseContext& parse_context) {\n}\n",
            "lib/NewNote.cpp": "void f() {\n    ParseNarrowedTypeScope::note(false);\n}\n",
            "lib/NewType.cpp": "void f() {\n    lvar->parseSetNarrowedType(ti);\n}\n",
            "include/qore/intern/NewNode.h":
                "    int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override {\n",
            "include/qore/intern/FixedTypeNode.h": "        return boolTypeInfo;\n",
            "include/qore/intern/StoredTypeNode.h": "        return returnTypeInfo;\n",
            "lib/Excluded.cpp": "int X::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {\n}\n",
            "lib/Caller.cpp": "void f() {\n    exp->parseInitImpl(val, parse_context);\n}\n",
            "include/qore/intern/Declaration.h":
                "    int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;\n",
        }
        for name, text in files.items():
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(text)
        driver = self.root / "content.cmake"
        driver.write_text(f'''{PRELUDE}include("{MODULE}")
qore_parse_decision_sources(_s "{self.root}" "{self.root}/lib/Excluded.cpp")
message(STATUS "SRC ${{_s}}")
''')
        result = subprocess.run([CMAKE, "-P", str(driver)], text=True, capture_output=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        others = ("include/qore/intern/StoredTypeNode.h", "include/qore/intern/Declaration.h", "lib/Caller.cpp",
                  "lib/Excluded.cpp")
        for name in files:
            found = f"{self.root}/{name}" in result.stdout + result.stderr
            self.assertEqual(name not in others, found, name)

    def test_every_parse_decision_source_is_fingerprinted(self):
        fingerprinted = fingerprinted_sources()
        for source in self.parse_decision_sources():
            self.assertIn(source, fingerprinted, f"{source} decides parse-time choices but is not in "
                                                 "_qcc_format_sources")
        rc, output, missing = self.check(fingerprinted)
        self.assertEqual(0, rc, output)
        self.assertEqual([], missing, output)

    def test_a_removed_source_is_reported(self):
        fingerprinted = fingerprinted_sources()
        for named in NAMED:
            reduced = [s for s in fingerprinted if s != named]
            self.assertEqual(len(fingerprinted) - 1, len(reduced), named)
            rc, output, missing = self.check(reduced)
            self.assertEqual(0, rc, output)
            self.assertEqual([named], missing, output)

    def test_a_source_in_both_lists_is_found(self):
        driver = self.root / "both.cmake"
        driver.write_text(f'''{PRELUDE}include("{MODULE}")
set(_fingerprinted a.cpp b.cpp c.cpp)
set(_excluded d.cpp b.cpp)
set(_others d.cpp e.cpp)
qore_find_common_sources(_both _fingerprinted _excluded)
qore_find_common_sources(_none _fingerprinted _others)
message(STATUS "BOTH <${{_both}}> <${{_none}}>")
''')
        result = subprocess.run([CMAKE, "-P", str(driver)], text=True, capture_output=True, timeout=60)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("BOTH <b.cpp> <>", result.stdout + result.stderr)
        excluded = [name[len(f"{ROOT}/"):] for name in EXCLUDED.split(";")]
        self.assertIn("lib/QoreIRInterpreter.cpp", excluded)
        self.assertEqual([], [name for name in fingerprinted_sources() if name in excluded])

    def test_an_empty_fingerprint_reports_every_source(self):
        rc, output, missing = self.check(["lib/unrelated.cpp"])
        self.assertEqual(0, rc, output)
        self.assertEqual(sorted(self.parse_decision_sources()), sorted(missing))

    def test_a_source_tree_without_decision_sources_fails(self):
        driver = self.root / "empty.cmake"
        driver.write_text(f'''{PRELUDE}include("{MODULE}")
qore_check_parse_decision_sources(_missing "{self.root}")
''')
        result = subprocess.run([CMAKE, "-P", str(driver)], text=True, capture_output=True, timeout=60)
        self.assertNotEqual(0, result.returncode, result.stdout + result.stderr)
        self.assertIn("parse-decision sources found", result.stderr)

    def test_the_check_needs_no_policies(self):
        """The check gives the same result in a script that sets no minimum version (all policies unset)."""
        fingerprinted = fingerprinted_sources()
        named = NAMED[0]
        reduced = [s for s in fingerprinted if s != named]
        driver = self.root / "nopolicy.cmake"
        driver.write_text(f'''include("{MODULE}")
set(_sources)
foreach(_s IN LISTS FINGERPRINTED)
    list(APPEND _sources "{ROOT}/${{_s}}")
endforeach()
set(QORE_PARSE_DECISION_EXCLUDED_SOURCES "{EXCLUDED}")
qore_check_parse_decision_sources(_missing "{ROOT}" ${{_sources}})
foreach(_m IN LISTS _missing)
    file(RELATIVE_PATH _r "{ROOT}" "${{_m}}")
    message(STATUS "MISSING ${{_r}}")
endforeach()
''')
        result = subprocess.run([CMAKE, f"-DFINGERPRINTED={';'.join(reduced)}", "-P", str(driver)],
                                text=True, capture_output=True, timeout=60)
        output = result.stdout + result.stderr
        self.assertEqual(0, result.returncode, output)
        self.assertNotIn("CMP0057", output)
        self.assertEqual([named], re.findall(r"MISSING (\S+)", output), output)

    def test_cmakelists_checks_and_fails_the_configure(self):
        text = (ROOT / "CMakeLists.txt").read_text()
        self.assertIn("include(${CMAKE_SOURCE_DIR}/cmake/QoreParseDecisionSources.cmake)", text)
        self.assertIn("Parse-decision sources are not in _qcc_format_sources", text)


if __name__ == "__main__":
    unittest.main()
