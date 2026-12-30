#!/usr/bin/env python3
"""The tenant type view answers every public read from the visible types only.

A host that runs tenants in sandboxed, tenant-isolated Programs gives each such Program a read-only view of the data
provider type cache: DataProviderTypeReadView, a DataProviderTypeCache subclass returned by
DataProvider::getCallerTypeView() in place of the process-wide cache (qore#10127).  The view must expose only the
tenant's own types and the types the host has marked built-in; a host-owned, non-built-in type must be unknown to it.

A public method of DataProviderTypeCache that the view does NOT override reads the view's own (empty) base members and
so answers with wrong, not refused, results -- nothing found, size zero -- without an error.  Worse, a read that
returns a DataProviderTypeEntry of the process-wide tree would hand the tenant an object whose parent and children
lead to hidden types.  So EVERY public method of the base must either be overridden in the view, or be listed in
tenant-type-view-overrides.txt next to this file with a reason (a method that answers from the visible types only
because it delegates to an overridden method, or that is not a type read at all).

This test parses the public methods of DataProviderTypeCache (the 4-space-indented method headers of the class body
whose modifiers do not begin with \c private, i.e. not private, not private:internal, not private static) and the
methods the view defines, and checks, for each base public method, that the view overrides it or the list names it
with a reason.  It also fails for a list entry that is no longer a base public method, or that the view overrides
anyway (a stale allowance), so the list cannot drift from the code.

The list gives each entry a one-word category and a reason:

    delegates     the view does not override the method itself, but the method calls an overridden method (so it
                  answers from the visible types); the reason names the overridden method
    not-a-read    the method is not a type read (a constructor, destructor, copy, or a mutator the view refuses in
                  its own override is NOT listed here -- it is overridden); the reason says what it is

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
BASE = ROOT / "qlib" / "DataProvider" / "DataProviderTypeCache.qc"
VIEW = ROOT / "qlib" / "DataProvider" / "DataProviderTypeReadView.qc"
LIST = Path(__file__).resolve().parent / "tenant-type-view-overrides.txt"
CATEGORIES = {"delegates", "not-a-read"}

#! control-flow keywords that are followed by "(" but are not method names
KEYWORDS = {"if", "while", "for", "foreach", "switch", "catch", "do", "return", "on_exit", "on_error", "on_success",
            "else"}


def decomment(text):
    """Removes block comments (incl. doxygen /** */) and line comments, keeping string literals intact."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    text = re.sub(r"#.*$", "", text, flags=re.M)
    return text


def class_body(text, name):
    """Returns the text of the body of the named class (between its opening and matching closing brace)."""
    m = re.search(r"\bclass\s+" + re.escape(name) + r"\b[^{]*\{", text)
    if not m:
        raise AssertionError("class %s not found" % name)
    depth = 1
    i = m.end()
    start = i
    while i < len(text) and depth:
        c = text[i]
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        i += 1
    return text[start:i - 1]


#! the last identifier of a string (the token immediately before the method's "(" on a header line)
LAST_WORD = re.compile(r"(\w+)\s*$")


def methods(body):
    """Returns {name: mods} for every method declared directly in a class body (at brace depth 0 within the body),
    where \a mods is the leading modifier text (possibly empty) before the method name.  A method header is a
    top-level line whose first "(" is preceded by the method name and no "=" (which would make it a member or
    constant initializer such as `const X = new X();`); the method name is the last word before that "(", and its
    modifiers (which begin with 'private' for a non-public method) are the words before the name.  The return type's
    own syntax (a leading "*", a "<...>" template, commas) does not matter: only the name before "(" is read."""
    rv = {}
    depth = 0
    for line in body.split("\n"):
        stripped = line.strip()
        if depth == 0 and line.startswith("    ") and not line.startswith("     ") and stripped:
            head = stripped.split("{", 1)[0]
            idx = head.find("(")
            if idx != -1 and "=" not in head[:idx]:
                mw = LAST_WORD.search(head[:idx])
                if mw and mw.group(1) not in KEYWORDS:
                    rv[mw.group(1)] = head[:mw.start(1)].strip()
        depth += line.count("{") - line.count("}")
    return rv


def public_base_methods():
    """The names of the public methods of DataProviderTypeCache (modifiers do not begin with 'private')."""
    body = class_body(decomment(BASE.read_text(encoding="utf-8")), "DataProviderTypeCache")
    return {name for name, mods in methods(body).items() if not mods.startswith("private")}


def view_methods():
    """The names of the methods the view defines."""
    body = class_body(decomment(VIEW.read_text(encoding="utf-8")), "DataProviderTypeReadView")
    return set(methods(body))


def read_list():
    """Returns {name: (category, reason, line)} from the list file."""
    rv = {}
    for n, line in enumerate(LIST.read_text(encoding="utf-8").split("\n"), 1):
        line = line.split("#", 1)[0].strip()
        if line:
            parts = line.split(None, 2)
            name, category = parts[0], parts[1]
            reason = parts[2] if len(parts) > 2 else ""
            rv[name] = (category, reason, n)
    return rv


class TenantTypeViewOverridesTest(unittest.TestCase):
    def test_parser_finds_known_methods(self):
        base = public_base_methods()
        for name in ("getType", "getTypeImpl", "lookupTypeFromPath", "size", "listRegisteredTypes", "registerType"):
            self.assertIn(name, base, "the parser finds the public methods of the base cache")
        view = view_methods()
        for name in ("getTypeImpl", "getRoot", "lookupTypeFromPath", "size", "getVisibleTree"):
            self.assertIn(name, view, "the parser finds the methods the view defines")

    def test_every_public_read_is_overridden_or_listed(self):
        base = public_base_methods()
        view = view_methods()
        listed = read_list()
        uncovered = sorted(name for name in base if name not in view and name not in listed)
        self.assertEqual([], uncovered, "public methods of DataProviderTypeCache that the tenant type view neither "
                         "overrides nor lists in %s with a reason (see this test's description): each would read the "
                         "view's own empty base state and answer with wrong results" % LIST.name)

    def test_list_is_current(self):
        base = public_base_methods()
        view = view_methods()
        listed = read_list()
        not_base = ["line %d: %s" % (v[2], name) for name, v in listed.items() if name not in base]
        self.assertEqual([], not_base, "entries of %s that are not public methods of the base cache" % LIST.name)
        overridden = ["line %d: %s" % (v[2], name) for name, v in listed.items() if name in view]
        self.assertEqual([], overridden, "entries of %s that the view overrides anyway (stale allowances)" % LIST.name)
        bad = ["line %d: %s" % (v[2], v[0]) for v in listed.values() if v[0] not in CATEGORIES]
        self.assertEqual([], bad, "unknown categories in %s" % LIST.name)


if __name__ == "__main__":
    unittest.main()
