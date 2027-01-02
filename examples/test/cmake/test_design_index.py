#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Check the per-topic file list in design/README.md without a build or network."""

from pathlib import Path
import re
import tempfile
import unittest


def index_errors(root):
    index = root / "README.md"
    if not index.is_file():
        return ["missing design/README.md"]
    # The index itself is navigation. Nested READMEs are design records.
    files = {path.relative_to(root).as_posix() for path in root.rglob("*.md") if path != index}
    entries = {}
    errors = []
    in_topics = False
    for number, line in enumerate(index.read_text(encoding="utf-8").splitlines(), 1):
        if line == "## Topics":
            in_topics = True
        if not in_topics:
            continue
        match = re.match(r"^- \[.+?\]\(([^)#]+\.md)\)", line)
        if not match:
            continue
        name = match[1]
        if name in entries:
            errors.append(f"design/README.md:{number}: duplicate {name} from line {entries[name]}")
        elif name not in files:
            errors.append(f"design/README.md:{number}: remove or correct stale entry for {name}")
        entries[name] = number
    for name in sorted(files - entries.keys()):
        title = next((line[2:].strip() for line in (root / name).read_text(encoding="utf-8").splitlines()
                      if line.startswith("# ")), name)
        errors.append(f"design/{name}: add under the relevant topic in design/README.md: - [{title}]({name})")
    return errors


class DesignIndexTest(unittest.TestCase):
    def test_repository(self):
        errors = index_errors(Path(__file__).resolve().parents[3] / "design")
        self.assertFalse(errors, "\n".join(errors))

    def test_index_entries(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "nested").mkdir()
            (root / "nested/README.md").write_text("# A decision\n", encoding="utf-8")
            index = root / "README.md"
            intro = "- [Quick link](nested/README.md)\n## Topics\n## Modules\n"
            entry = "- [A decision](nested/README.md)\n"
            index.write_text(intro + "- [Gone](gone.md)\n", encoding="utf-8")
            errors = index_errors(root)
            self.assertEqual(len(errors), 2)
            self.assertIn("README.md:4: remove or correct stale entry for gone.md", errors[0])
            self.assertIn(entry.strip(), errors[1])
            index.write_text(intro + entry, encoding="utf-8")
            self.assertEqual(index_errors(root), [])
            index.write_text(intro + entry * 2, encoding="utf-8")
            self.assertIn("duplicate nested/README.md", index_errors(root)[0])


if __name__ == "__main__":
    unittest.main()
