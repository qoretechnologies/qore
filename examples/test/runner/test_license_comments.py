#!/usr/bin/env python3
"""The license of a Qore module source is in a plain comment, not in a documentation comment.

A license in a "/**" comment above a namespace is shown as the description of the namespace in the documentation and in
the API metadata.  tools/license-comments.py finds and changes such comments; these tests run its check on the source
tree and check its rules on small trees.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import importlib.util
from pathlib import Path
import os
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools/license-comments.py"


def load_tool():
    """Returns the tool as a module, without a bytecode file in the source tree."""
    spec = importlib.util.spec_from_file_location("license_comments", TOOL)
    module = importlib.util.module_from_spec(spec)
    saved = sys.dont_write_bytecode
    sys.dont_write_bytecode = True
    try:
        spec.loader.exec_module(module)
    finally:
        sys.dont_write_bytecode = saved
    return module


LICENSE = " Test.qc Copyright 2025 - 2026 Qore Technologies, s.r.o.\n\n    " \
    + load_tool().MIT.decode().replace("\n", "\n    ") + "\n*/"
HEAD = "# -*- mode: qore -*-\n#! A test\n\n"
CODE = "\n\npublic namespace N {\n#! A class\npublic class C {\n}\n}\n"


class LicenseCommentTest(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.tree = Path(directory.name)
        (self.tree / "qlib/Test").mkdir(parents=True)

    def add(self, name, text):
        path = self.tree / "qlib/Test" / name
        path.write_bytes(text.encode())
        return path

    def run_tool(self, mode, tree=None):
        return subprocess.run([sys.executable, "-I", str(TOOL), mode, str(tree or self.tree)],
                              capture_output=True, text=True, check=False)

    def test_source_tree(self):
        result = self.run_tool("check", ROOT)
        self.assertEqual((0, ""), (result.returncode, result.stderr),
                         result.stdout[:4000] + "\nrun: tools/license-comments.py change")

    def test_generator(self):
        text = (ROOT / "tools/botocore-rest-json-to-openapi.py").read_text(encoding="utf-8")
        self.assertIn('"/* Copyright 2026 Qore Technologies, s.r.o."', text)
        self.assertNotIn('"/** Copyright', text)

    def test_change(self):
        texts = {
            "a.qc": HEAD + "/**" + LICENSE + CODE,
            "b.qm": "/**" + LICENSE + CODE,
            "c.qc": HEAD + "/** Copyright 2026 Qore Technologies, s.r.o.\n    SPDX-License-Identifier: MIT\n*/" + CODE,
            # line ends and text that is not ASCII stay as they are
            "d.qc": (HEAD + "/**" + LICENSE + CODE + "# \u00e4\n").replace("\n", "\r\n"),
        }
        paths = {name: self.add(name, text) for name, text in texts.items()}
        paths["a.qc"].chmod(0o755)
        result = self.run_tool("check")
        self.assertEqual(1, result.returncode, result.stdout)
        for name in texts:
            self.assertIn("qlib/Test/%s: license in a documentation comment (" % name, result.stdout)
            self.assertEqual(texts[name].encode(), paths[name].read_bytes(), name)

        result = self.run_tool("change")
        self.assertEqual((0, "4 files changed\n", ""), (result.returncode, result.stdout, result.stderr))
        for name, text in texts.items():
            self.assertEqual(text.replace("/**", "/*", 1).encode(), paths[name].read_bytes(), name)
        self.assertEqual(0o755, paths["a.qc"].stat().st_mode & 0o777)
        self.assertEqual(sorted(texts), sorted(os.listdir(self.tree / "qlib/Test")))

        self.assertEqual(0, self.run_tool("check").returncode)
        result = self.run_tool("change")
        self.assertEqual((0, "0 files changed\n"), (result.returncode, result.stdout))

    def test_nothing_is_changed_if_one_comment_has_another_form(self):
        good_text = HEAD + "/**" + LICENSE + CODE
        others = {
            "describes the file": HEAD + "/**" + LICENSE[:-2] + "\n    Reads files.\n*/" + CODE,
            "documentation command": HEAD + "/** @file Test.qc\n   " + LICENSE + CODE,
            "after code": HEAD + "const A = 1;\n/**" + LICENSE + CODE,
            "after another comment": HEAD + "/* text */\n/**" + LICENSE + CODE,
            "twice": good_text + "/**" + LICENSE + "\n",
            "only a copyright line": HEAD + "/** Test.qc Copyright 2026 Qore Technologies, s.r.o. */" + CODE,
            "only an SPDX line": HEAD + "/** Reads files\n    SPDX-License-Identifier: MIT\n*/" + CODE,
            "changed license": good_text.replace("free of charge", "for a charge"),
        }
        good = self.add("a.qc", good_text)
        for what, text in others.items():
            with self.subTest(what):
                other = self.add("z.qc", text)
                for mode in ("check", "change"):
                    result = self.run_tool(mode)
                    self.assertEqual(1, result.returncode, result.stdout)
                    self.assertRegex(result.stdout, r"qlib/Test/z\.qc:\d+: license in a documentation comment that has "
                                                    "another form")
                self.assertIn("no file changed", result.stdout)
                self.assertEqual(good_text.encode(), good.read_bytes())
                self.assertEqual(text.encode(), other.read_bytes())

    def test_modules_directory(self):
        path = self.tree / "modules/test/qlib/Test.qm"
        path.parent.mkdir(parents=True)
        path.write_text("/**" + LICENSE + CODE, encoding="utf-8")
        self.assertIn("modules/test/qlib/Test.qm: license", self.run_tool("check").stdout)
        self.assertEqual("1 files changed\n", self.run_tool("change").stdout)
        self.assertEqual("/*" + LICENSE + CODE, path.read_text(encoding="utf-8"))

    def test_many_lines_before_code(self):
        # with Windows line ends; the time must not grow with each line in a way that the check does not end
        self.add("a.qc", "# text\r\n" * 2000 + "const A = 1;\r\n/**" + LICENSE + CODE)
        result = subprocess.run([sys.executable, "-I", str(TOOL), "check", str(self.tree)], capture_output=True,
                                text=True, check=False, timeout=60)
        self.assertEqual(1, result.returncode, result.stderr)
        self.assertIn("qlib/Test/a.qc:2002: license in a documentation comment that has another form", result.stdout)

    def test_other_comments(self):
        texts = {
            "a.qc": HEAD + "/*" + LICENSE + "\n\n/** The copyright notices of a file are read with this class */"
                + CODE,
            "b.qc": HEAD + "/**/\n/** A class for licenses */" + CODE,
            "c.txt": "/**" + LICENSE,
        }
        paths = {name: self.add(name, text) for name, text in texts.items()}
        (self.tree / "qlib/Test/link.qc").symlink_to(self.tree / "qlib/Test/c.txt")
        for mode in ("check", "change"):
            result = self.run_tool(mode)
            self.assertEqual((0, ""), (result.returncode, result.stderr), result.stdout)
        for name, text in texts.items():
            self.assertEqual(text.encode(), paths[name].read_bytes(), name)

    def test_usage(self):
        self.assertEqual(2, self.run_tool("other").returncode)
        self.assertEqual(2, self.run_tool("check", self.tree / "none").returncode)


if __name__ == "__main__":
    unittest.main()
