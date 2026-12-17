#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""The external module probe of qore-aot-probe.stamp covers every module that qlib loads with %try-module.

The stamp records the availability and API version of each probed module, and every qlib qmod rule depends on it, so
a change found at configure time re-AOTs the qmods.  The list in the root CMakeLists.txt is kept equal to the set of
external modules that qlib loads with %try-module (#9463: grpc and zip, used by Connect and Hl7v2Util, were missing).
A module that appears after a qmod was compiled without it is covered separately, by each qmod's optional-module stamp
checked on every build (cmake/QoreOptionalModuleStamp.cmake, qore#6145).  The binary modules of this tree
(modules/<name>) are built before the qmods and need no probe; a qlib module loaded with %try-module is a user module,
not an external binary module.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]

# "%try-module xml", "%try-module(ex) xml >= 1.4", "  %try-module zip" (a parse directive at the start of a line)
TRY_MODULE = re.compile(r"^\s*%try-module\s*(?:\([^)]*\)\s*)?([A-Za-z_][A-Za-z0-9_]*)", re.MULTILINE)
PROBE_LIST = re.compile(r"^set\(_qore_aot_probe_modules\s+([^)]*)\)", re.MULTILINE)


def try_module_targets(qlib, base):
    """Returns {module name: [source paths relative to base]} of every %try-module directive in the qlib sources."""
    found = {}
    for path in sorted(qlib.rglob("*")):
        if path.suffix not in (".qm", ".qc") or not path.is_file():
            continue
        for name in TRY_MODULE.findall(path.read_text(encoding="utf-8", errors="replace")):
            found.setdefault(name, []).append(path.relative_to(base).as_posix())
    return found


def intree_binary_modules(modules):
    """The binary modules of this tree: each directory of modules/ with a CMakeLists.txt."""
    return {p.name for p in modules.iterdir() if (p / "CMakeLists.txt").is_file()}


def qlib_modules(qlib):
    """The user modules of qlib: qlib/<Name>.qm and qlib/<Name>/<Name>.qm."""
    names = {p.stem for p in qlib.glob("*.qm")}
    names |= {p.name for p in qlib.iterdir() if p.is_dir() and (p / f"{p.name}.qm").is_file()}
    return names


def probe_list(cmakelists_text):
    m = PROBE_LIST.findall(cmakelists_text)
    if len(m) != 1:
        raise AssertionError(f"expected one set(_qore_aot_probe_modules ...) in CMakeLists.txt, found {len(m)}")
    return m[0].split()


def expected_probe_set(root):
    qlib = root / "qlib"
    excluded = intree_binary_modules(root / "modules") | qlib_modules(qlib)
    return {name: paths for name, paths in try_module_targets(qlib, root).items() if name not in excluded}


class AotProbeModulesTest(unittest.TestCase):
    def test_probe_list_is_the_set_of_external_try_modules_of_qlib(self):
        expected = expected_probe_set(ROOT)
        listed = probe_list((ROOT / "CMakeLists.txt").read_text())
        self.assertEqual(len(listed), len(set(listed)), f"duplicate names in the probe list: {listed}")
        missing = {n: expected[n] for n in expected if n not in listed}
        extra = sorted(set(listed) - set(expected))
        self.assertEqual(missing, {}, "external modules loaded with %try-module in qlib but not probed "
                         "(add them to _qore_aot_probe_modules in CMakeLists.txt)")
        self.assertEqual(extra, [], "probed modules that no qlib source loads with %try-module")

    def test_the_modules_of_9463_are_probed(self):
        listed = probe_list((ROOT / "CMakeLists.txt").read_text())
        for name in ("grpc", "zip"):
            self.assertIn(name, listed)

    def test_intree_and_qlib_modules_are_not_probed(self):
        listed = set(probe_list((ROOT / "CMakeLists.txt").read_text()))
        # ocr and reflection are loaded with %try-module in qlib but built in this tree
        self.assertTrue({"ocr", "reflection"} <= intree_binary_modules(ROOT / "modules"))
        self.assertEqual(listed & intree_binary_modules(ROOT / "modules"), set())
        self.assertEqual(listed & qlib_modules(ROOT / "qlib"), set())

    # the scanner itself, on a fixture tree
    def test_scanner_finds_each_directive_form_and_applies_the_exclusions(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            (root / "qlib" / "Pkg").mkdir(parents=True)
            (root / "modules" / "inner").mkdir(parents=True)
            (root / "modules" / "inner" / "CMakeLists.txt").write_text("")
            (root / "modules" / "nocmake").mkdir()
            (root / "qlib" / "Pkg" / "Pkg.qm").write_text(
                "%try-module alpha\n  %try-module(ex) beta >= 1.2\n%try-module inner\n%try-module Other\n"
                "# %try-module commented\nx = '%try-module notatstart';\n")
            (root / "qlib" / "Pkg" / "part.qc").write_text("%try-module gamma\n")
            (root / "qlib" / "Other.qm").write_text("%try-module alpha\n")
            (root / "qlib" / "notes.txt").write_text("%try-module ignored\n")
            got = expected_probe_set(root)
            # not: inner (a binary module of the tree), Other (a qlib module), nocmake (no CMakeLists.txt: not a
            # module of the tree, so it would be probed if used), the commented and in-string text, a .txt file
            self.assertEqual(sorted(got), ["alpha", "beta", "gamma"])
            self.assertEqual(got["alpha"], ["qlib/Other.qm", "qlib/Pkg/Pkg.qm"])
            self.assertEqual(got["gamma"], ["qlib/Pkg/part.qc"])

    def test_probe_list_parser_rejects_a_missing_or_duplicated_list(self):
        with self.assertRaises(AssertionError):
            probe_list("# no list\n")
        with self.assertRaises(AssertionError):
            probe_list("set(_qore_aot_probe_modules a)\nset(_qore_aot_probe_modules b)\n")
        self.assertEqual(probe_list("set(_qore_aot_probe_modules a b\n    c)\n"), ["a", "b", "c"])


if __name__ == "__main__":
    unittest.main()
