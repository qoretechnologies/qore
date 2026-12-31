#!/usr/bin/env python3
r"""The standard modules mark the host types that tenant-isolated code may see.

A host that runs tenants in sandboxed, tenant-isolated Programs gives each such Program a read-only view of the data
provider type cache that holds only the tenant's own types and the types that the host has explicitly marked
"built-in" (DataProvider::getCallerTypeView(), DataProviderTypeReadView; qore#10127).  A type that no code marks is
invisible to tenant-isolated code, which fails closed: it is a deliberate default, not an accident.  So a standard
module that registers a process-wide type decides, for each type, whether tenant-isolated code may see it, and marks
the ones that may with DataProvider::markBuiltinTypes() (or, in the core module itself, DataProviderTypeCache's
markBuiltin()); the mark is made once, in the module's own code, where the host context runs without a tenant's
sandbox provenance.

This test scans the sources of the standard modules (qlib) for calls that register a process-wide data provider type
with a literal path -- a call of DataProvider::registerType() or of the type cache's registerType() whose first
argument is a string literal -- and checks, for EACH such registration, that the same literal path is also marked
built-in in the file (it appears as a string literal in a markBuiltinTypes()/markBuiltin()/setBuiltin() statement),
or that tenant-builtin-marks.txt next to this file lists that path as deliberately hidden (qore#10127).  It is a
per-registration check: a file that registers two types and marks only one fails for the unmarked one, even though
the file marks a type.  It also fails for each list entry that is no longer a registered-but-unmarked path.

Registrations whose path is not a string literal (the generic registration machinery -- registerType(path, type)
reached through a variable, and markBuiltin($1) over a computed list) carry no literal and are not checked per path:
they are the plumbing, not a module's own decision about a named type.

The list gives each entry a category:

    hidden        the path names a process-wide type that tenant-isolated code must not see (the reason names why);
                  the module registers it but deliberately marks it with nothing

A registered path that is marked in the same file needs no entry: its own mark is the decision.  A path listed as
\c hidden must be registered and unmarked, so that the list cannot hide a type that the module does in fact expose.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"
LIST = Path(__file__).resolve().parent / "tenant-builtin-marks.txt"
CATEGORIES = {"hidden"}

#! a string literal (double-quoted, with backslash escapes); type paths have no escapes, so the raw inner text is
#! compared directly on both sides
STRING = re.compile(r'"(?:\\.|[^"\\])*"')
#! a call that registers a process-wide type with a literal path: the module-facing DataProvider::registerType(), or
#! the type cache's own registerType() reached through an instance (type_cache.registerType("...", ...)), whose first
#! argument is a string literal.  A call whose first argument is a variable (the generic registerType(path, type)
#! machinery) does not match and is not checked per path.  The unqualified method definitions are not calls (no "."
#! and not "DataProvider::").
REGISTER_LITERAL = re.compile(
    r'(?:\bDataProvider::registerType|\b[A-Za-z_]\w*\.registerType)\s*\(\s*("(?:\\.|[^"\\])*")')
#! a token that marks a type built-in: the module-facing DataProvider::markBuiltinTypes(), the type cache's
#! markBuiltin(), or the private setter that the cache and the read view use.  The literal paths of the statement are
#! the string literals from the token to the next ";" -- this covers markBuiltinTypes(("a", "b")) and
#! map type_cache.markBuiltin($1), ("a", "b"); alike.
MARK = re.compile(r"\b(?:markBuiltinTypes|markBuiltin|setBuiltin)\s*\(")


def decomment(text):
    """Removes block comments (incl. doxygen /** */) and line comments, keeping string literals intact (type paths
    live in string literals, so they must survive)."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"#.*$", "", text, flags=re.M)
    return text


def inner(literal):
    """The text between the quotes of a string literal."""
    return literal[1:-1]


def scan():
    r"""Returns {rel path: (registered, marked)} for every qlib source file that registers a process-wide data
    provider type with a literal path, where \a registered is the set of literal paths given to registerType() and
    \a marked is the set of literal paths named in the file's mark statements."""
    rv = {}
    for path in sorted(list(QLIB.rglob("*.qm")) + list(QLIB.rglob("*.qc"))):
        code = decomment(path.read_text(encoding="utf-8", errors="replace"))
        registered = {inner(m.group(1)) for m in REGISTER_LITERAL.finditer(code)}
        if not registered:
            continue
        marked = set()
        for m in MARK.finditer(code):
            seg = code[m.start():]
            semi = seg.find(";")
            if semi >= 0:
                seg = seg[:semi]
            marked |= {inner(s) for s in STRING.findall(seg)}
        rv[path.relative_to(ROOT).as_posix()] = (registered, marked)
    return rv


def read_list():
    """Returns {path: (category, line)} from the list file."""
    rv = {}
    for n, line in enumerate(LIST.read_text(encoding="utf-8").split("\n"), 1):
        line = line.split("#", 1)[0].strip()
        if line:
            category, rel = line.split(None, 1)
            rv[rel.strip()] = (category, n)
    return rv


class TenantBuiltinMarksTest(unittest.TestCase):
    def test_scan_finds_registering_files(self):
        found = scan()
        for rel in ("qlib/DataProvider/DataProvider.qc", "qlib/FtpPollerUtil.qm", "qlib/FilePoller.qm"):
            self.assertIn(rel, found, "the scan finds a file that registers a process-wide type with a literal path")
        registered, marked = found["qlib/DataProvider/DataProvider.qc"]
        self.assertIn("qore/hash", registered, "the core module registers the basic qore types")
        self.assertIn("qore/hash", marked, "the core module marks the basic qore types built-in")

    def test_every_registration_is_marked_or_listed(self):
        listed = set(read_list())
        unmarked = []
        for rel, (registered, marked) in sorted(scan().items()):
            for p in sorted(registered - marked):
                if p not in listed:
                    unmarked.append("%s: %s" % (rel, p))
        self.assertEqual([], unmarked, "qlib registrations of a process-wide data provider type whose literal path is "
                         "neither marked built-in in the same file nor listed in %s with a category (see this test's "
                         "description)" % LIST.name)

    def test_list_is_current(self):
        listed = read_list()
        unmarked = set()
        for registered, marked in scan().values():
            unmarked |= (registered - marked)
        stale = ["line %d: %s" % (v[1], rel) for rel, v in listed.items() if rel not in unmarked]
        self.assertEqual([], stale, "entries of %s that are not registered-but-unmarked type paths" % LIST.name)
        bad = ["line %d: %s" % (v[1], v[0]) for v in listed.values() if v[0] not in CATEGORIES]
        self.assertEqual([], bad, "unknown categories")


if __name__ == "__main__":
    unittest.main()
