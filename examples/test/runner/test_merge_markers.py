#!/usr/bin/env python3
"""Check that no file of the source tree has a leftover marker of a merge conflict.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
import os
from pathlib import Path
import re
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
# "=======" is not looked for: it also underlines titles
MARKER = re.compile(rb'^(?:<{7}|\|{7}|>{7})(?: [^\r\n]*)?\r?$', re.M)
SKIPPED_DIRECTORIES = {'.git', '__pycache__', 'autom4te.cache', 'node_modules'}


def source_files(root):
    """Return the regular files below a directory, without build directories and links."""
    for path, directories, files in os.walk(root):
        directories[:] = sorted(d for d in directories if d not in SKIPPED_DIRECTORIES
                                and not d.startswith('build')
                                and not os.path.exists(os.path.join(path, d, 'CMakeCache.txt')))
        for name in sorted(files):
            file = Path(path, name)
            if file.is_file() and not file.is_symlink():
                yield file


def markers(root):
    """Return "file:line: text" for each marker."""
    rv = []
    for file in source_files(root):
        data = file.read_bytes()
        if b'\0' in data[:8192]:
            continue
        for match in MARKER.finditer(data):
            line = data.count(b'\n', 0, match.start()) + 1
            rv.append(f'{file.relative_to(root)}:{line}: {match.group().decode(errors="replace").strip()}')
    return rv


class MergeMarkerTest(unittest.TestCase):
    def test_source_tree(self):
        self.assertGreater(sum(1 for _ in source_files(ROOT / 'qlib')), 100)
        self.assertEqual([], markers(ROOT))

    def test_markers_are_found(self):
        ours, base, theirs = '<' * 7, '|' * 7, '>' * 7
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'build').mkdir()
            (root / 'build' / 'ignored.txt').write_text(f'{ours} HEAD\n')
            (root / 'title.txt').write_text(f'Title\n=======\n {ours} HEAD\n{ours}< HEAD\n| {base} |\n')
            (root / 'binary').write_bytes(b'\0\n' + ours.encode() + b' HEAD\n')
            self.assertEqual([], markers(root))
            (root / 'conflict.txt').write_bytes(
                f'a\n{ours} HEAD\nb\n{base} 046c1b1512\r\nc\n=======\nd\n{theirs}\n'.encode())
            self.assertEqual([f'conflict.txt:2: {ours} HEAD', f'conflict.txt:4: {base} 046c1b1512',
                              f'conflict.txt:8: {theirs}'], markers(root))


if __name__ == '__main__':
    unittest.main()
