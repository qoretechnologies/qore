#!/usr/bin/env python3
"""Finds license texts in documentation comments of Qore modules, and makes plain comments of them.

    tools/license-comments.py check [<tree>]
    tools/license-comments.py change [<tree>]

A license in a "/**" comment above a namespace is shown as the description of the namespace in the documentation and in
the API metadata.  The license belongs into a "/*" comment.

"check" lists the files with such a comment.  "change" removes one "*" from the comment in each of them, and nothing
else; if one of the comments does not have exactly one of the known forms (for example because it also describes the
file, which belongs into a comment of its own), it lists it and changes no file.

The exit code is 0 if no such comment is there or if all have been changed, 1 if there are any (check) or if one cannot
be changed (change), and 2 for a usage error.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import shutil
import sys

#: the directories with the sources of Qore modules
DIRECTORIES = ("qlib", "modules")
SUFFIXES = (".qm", ".qc")

#: a documentation comment that begins a line
DOC_COMMENT = re.compile(rb"^[ \t]*(/\*\*(?!/).*?\*/)", re.DOTALL | re.MULTILINE)
#: what only a license text has
LICENSE = re.compile(rb"Permission\s+is\s+hereby\s+granted|SPDX-License-Identifier|WITHOUT\s+WARRANTY"
                     rb"|\A/\*\*\s*(\S+\s+)?Copyright\s+(\(C\)\s+)?[0-9]")
#: only blank lines, "#" comments and parse directives stand before the first comment of a file
START = re.compile(rb"\A(?:[ \t]*(?:[#%][^\r\n]*)?\r?\n)*[ \t]*\Z")

COPYRIGHT = rb"Copyright (?:\(C\) )?[0-9][0-9, -]* Qore Technologies, s\.r\.o\."
MIT = rb"""Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
persons to whom the Software is furnished to do so, subject to the following conditions: The above copyright notice
and this permission notice shall be included in all copies or substantial portions of the Software. THE SOFTWARE IS
PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT
HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE."""
#: the known forms, with each run of white space as one space
FORMS = (
    re.compile(rb"/\*\* \S+ " + COPYRIGHT + rb" " + re.escape(b" ".join(MIT.split())) + rb" \*/"),
    re.compile(rb"/\*\* " + COPYRIGHT + rb" SPDX-License-Identifier: MIT \*/"),
)


def find(data):
    """Returns the offset of each documentation comment with a license, and if it can be changed."""
    found = []
    first = data.find(b"/*")
    for match in DOC_COMMENT.finditer(data):
        text = match.group(1)
        if LICENSE.search(text):
            offset = match.start(1)
            known = offset == first and START.match(data[:offset]) is not None \
                and any(form.fullmatch(b" ".join(text.split())) for form in FORMS)
            found.append((offset, known))
    return found


def sources(tree):
    """Returns the module sources of a tree; links are not followed."""
    for directory in DIRECTORIES:
        for path, directories, files in os.walk(tree / directory):
            directories.sort()
            for name in sorted(files):
                source = Path(path) / name
                if name.endswith(SUFFIXES) and not source.is_symlink():
                    yield source


def scan(tree):
    """Returns the changed text of each file that can be changed, and the places that cannot be changed."""
    changes = {}
    others = []
    for source in sources(tree):
        data = source.read_bytes()
        found = find(data)
        for offset, known in found:
            if not known or len(found) > 1:
                others.append("%s:%d" % (source.relative_to(tree), data.count(b"\n", 0, offset) + 1))
            else:
                # "/**" -> "/*"
                changes[source] = data[:offset + 2] + data[offset + 3:]
    return changes, others


def write(path, data):
    """Replaces a file in one step, with its mode."""
    temporary = path.with_name(path.name + ".license-comments")
    try:
        temporary.write_bytes(data)
        shutil.copymode(path, temporary)
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def main(arguments):
    if not 1 <= len(arguments) <= 2 or arguments[0] not in ("check", "change"):
        print(__doc__.split("\n\n")[1], file=sys.stderr)
        return 2
    tree = Path(arguments[1]) if len(arguments) == 2 else Path(__file__).resolve().parent.parent
    if not (tree / DIRECTORIES[0]).is_dir():
        print("%s is not a Qore source tree" % tree, file=sys.stderr)
        return 2

    changes, others = scan(tree)
    for place in others:
        print("%s: license in a documentation comment that has another form; change it by hand" % place)
    if arguments[0] == "check":
        for source in changes:
            print("%s: license in a documentation comment (\"/**\"); use \"/*\"" % source.relative_to(tree))
        print("%d license texts in documentation comments" % (len(changes) + len(others)))
        return 1 if changes or others else 0

    if others:
        print("no file changed")
        return 1
    for source, data in changes.items():
        write(source, data)
    print("%d files changed" % len(changes))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
