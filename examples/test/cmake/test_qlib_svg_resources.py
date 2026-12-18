#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Every SVG file of the user modules in qlib is a well-formed SVG document.

The data provider modules read their app logos from SVG files beside them (File::readTextFile(get_script_dir() +
"/<name>-logo.svg")), and the logos are shown as images by the applications that list the apps; a file that is not
well-formed XML is shown as a broken image.  The logos were Qore string constants before they were moved to files,
and the Discord logo kept the quotes of its concatenated string literals, so the file was not XML.
"""

from pathlib import Path
import re
import unittest
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[3]
SVG = "{http://www.w3.org/2000/svg}svg"


def qlib_svgs() -> list[Path]:
    return sorted((ROOT / "qlib").rglob("*.svg"))


class QlibSvgResourcesTest(unittest.TestCase):
    def test_svg_files_are_well_formed(self):
        files = qlib_svgs()
        # the logos of more than a hundred data provider modules
        self.assertGreater(len(files), 100)
        for path in files:
            with self.subTest(file=str(path.relative_to(ROOT))):
                root = ET.parse(path).getroot()
                self.assertEqual(root.tag, SVG)

    def test_svg_files_have_no_string_literal_quotes(self):
        # the form that the Discord logo had: each line of the file the text of a Qore string literal in quotes
        literal_line = re.compile(r'^\s*"<.*>"\s*$')
        for path in qlib_svgs():
            with self.subTest(file=str(path.relative_to(ROOT))):
                text = path.read_text(encoding="utf-8")
                self.assertIsNone(
                    next((line for line in text.splitlines() if literal_line.match(line)), None)
                )

    def test_logo_files_read_by_modules_exist(self):
        # each logo file that a module reads with readTextFile(get_script_dir() + "/<file>") is one of the checked files
        # (also a call split over two lines)
        read = re.compile(r'readTextFile\(\s*get_script_dir\(\)\s*\+\s*"/([^"]+\.svg)"\s*\)')
        found = 0
        for module in sorted((ROOT / "qlib").rglob("*.q[mc]")):
            for name in read.findall(module.read_text(encoding="utf-8")):
                found += 1
                with self.subTest(module=str(module.relative_to(ROOT)), file=name):
                    self.assertTrue((module.parent / name).is_file())
        # 136 on 2026-12-18
        self.assertGreater(found, 130)


if __name__ == "__main__":
    unittest.main()
