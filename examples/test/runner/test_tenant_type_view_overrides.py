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

This test parses the public methods of DataProviderTypeCache and the methods the view defines, and checks, for each
base public method, that the view overrides it or the list names it with a reason.  It also fails for a list entry
that is no longer a base public method, or that the view overrides anyway (a stale allowance), so the list cannot
drift from the code.

Hardening (qore#10127):
 - Methods are collected not only at the top level of the class body but also inside access-specifier blocks
   (`public { ... }`, `private { ... }`, `private:internal { ... }`), attributing the block's access to a method
   that has no inline modifier of its own, so a public method grouped in a `public {` block is not missed.
 - Qore dispatches on parameter types, so a base method NAME with more than one signature (a true overload) is
   covered only when the view overrides EACH base signature with a matching parameter-type list (or the name is
   listed).  A name with a single base signature keeps a plain name match, so a view override that legitimately
   widens the parameters (an extra optional argument) or a constructor with different parameters is not a false
   failure.  There are no overloaded public reads in the base today; this guards a future one.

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

#! the access-specifier block openers of a class body; a method inside such a block with no inline modifier of its
#! own takes the block's access
ACCESS_BLOCKS = {"public", "private", "private:internal", "private:hierarchy"}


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


def split_top_level(s, seps=",", open_close="()<>{}[]"):
    """Splits \a s on the given separators that are at the top nesting level (not inside (), <>, {} or [])."""
    opens = open_close[0::2]
    closes = open_close[1::2]
    pairs = dict(zip(closes, opens))
    parts = []
    buf = []
    stack = []
    for c in s:
        if c in opens:
            stack.append(c)
        elif c in closes and stack and stack[-1] == pairs[c]:
            stack.pop()
        if c in seps and not stack:
            parts.append("".join(buf))
            buf = []
        else:
            buf.append(c)
    parts.append("".join(buf))
    return parts


def param_types(param_text):
    """Returns the tuple of parameter TYPES of a method's parameter list (the text between the outer parentheses).

    Qore dispatches on types, so the names and default values do not take part: each parameter's default (`= ...`)
    is dropped, then its trailing name identifier is dropped, and the remaining type text is whitespace-normalized.
    Nested templates/calls (`code<*DataProviderTypeCache()>`) and their commas are preserved because the split is at
    the top nesting level only.  An empty list returns an empty tuple."""
    param_text = param_text.strip()
    if not param_text:
        return ()
    types = []
    for raw in split_top_level(param_text, ","):
        part = raw.split("=", 1)[0].strip()      # drop any default value
        if not part:
            continue
        mw = LAST_WORD.search(part)              # drop the parameter name (the last identifier)
        type_text = part[:mw.start(1)].strip() if mw else part
        types.append(re.sub(r"\s+", " ", type_text))
    return tuple(types)


def paren_body(head, idx):
    """Given a header string and the index of the method's opening "(", returns the text inside the matching ")"."""
    depth = 0
    i = idx
    while i < len(head):
        c = head[i]
        if c == "(":
            depth += 1
        elif c == ")":
            depth -= 1
            if depth == 0:
                return head[idx + 1:i]
        i += 1
    return head[idx + 1:]                         # unterminated (header split across lines): best effort


def methods(body):
    """Returns {name: [(mods, param_types), ...]} for every method declared in a class body, at the top level of the
    body and inside access-specifier blocks.  A method header is a line whose first "(" is preceded by the method
    name and no "=" (which would make it a member or constant initializer such as `const X = new X();`); the method
    name is the last word before that "(", and its modifiers (which begin with 'private' for a non-public method) are
    the words before the name.  A method inside a `public {`/`private {`/`private:internal {` block with no inline
    modifier takes the block's access.  The return type's own syntax (a leading "*", a "<...>" template, commas) does
    not matter: only the name before "(" and the parameter types are read."""
    rv = {}
    depth = 0
    #! access level inherited from an enclosing access-specifier block, indexed by the depth at which the block's
    #! body lives; None at the top level
    access_at = {0: None}
    for line in body.split("\n"):
        stripped = line.strip()
        if stripped:
            # an access-specifier block opener: record the access for its body depth
            nodab = stripped.rstrip()
            opener = nodab[:-1].strip() if nodab.endswith("{") else None
            if opener in ACCESS_BLOCKS:
                access_at[depth + 1] = opener
            elif depth in access_at or depth == 0:
                head_full = stripped.split("{", 1)[0]
                idx = head_full.find("(")
                # at the top level of the class body every `name(...)` header is a method; inside an access-specifier
                # block a `Type name();` is a MEMBER with a constructor-call initializer (ends with ';', no body), so
                # there a header counts as a method only when a body brace opens on the same line (qore#10127)
                in_block = access_at.get(depth) is not None
                has_body = "{" in stripped
                if idx != -1 and "=" not in head_full[:idx] and (not in_block or has_body):
                    mw = LAST_WORD.search(head_full[:idx])
                    if mw and mw.group(1) not in KEYWORDS:
                        name = mw.group(1)
                        inline_mods = head_full[:mw.start(1)].strip()
                        # a method with no inline access modifier takes the enclosing block's access, if any
                        block_access = access_at.get(depth)
                        mods = inline_mods if inline_mods else (block_access or "")
                        ptypes = param_types(paren_body(head_full, idx))
                        rv.setdefault(name, []).append((mods, ptypes))
        depth += line.count("{") - line.count("}")
        # leaving a block clears any access recorded for the depth we just left
        for d in [d for d in access_at if d > depth and d != 0]:
            del access_at[d]
    return rv


def public_base_methods():
    """{name: [param_types, ...]} for the public methods of DataProviderTypeCache (modifiers not starting 'private').
    A name maps to the parameter-type tuples of its public signatures (more than one means a true overload)."""
    body = class_body(decomment(BASE.read_text(encoding="utf-8")), "DataProviderTypeCache")
    rv = {}
    for name, sigs in methods(body).items():
        pub = [ptypes for mods, ptypes in sigs if not mods.startswith("private")]
        if pub:
            rv[name] = pub
    return rv


def view_signatures():
    """{name: set(param_types)} for every method the view defines (any access)."""
    body = class_body(decomment(VIEW.read_text(encoding="utf-8")), "DataProviderTypeReadView")
    rv = {}
    for name, sigs in methods(body).items():
        rv[name] = {ptypes for mods, ptypes in sigs}
    return rv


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
        view = view_signatures()
        for name in ("getTypeImpl", "getRoot", "lookupTypeFromPath", "size", "getVisibleTree"):
            self.assertIn(name, view, "the parser finds the methods the view defines")

    def test_every_public_read_is_overridden_or_listed(self):
        base = public_base_methods()
        view = view_signatures()
        listed = read_list()
        uncovered = []
        for name, sigs in sorted(base.items()):
            if name in listed:
                continue
            if name not in view:
                uncovered.append(name)
                continue
            # a name with more than one public base signature is a true overload: the view must override each base
            # signature with a matching parameter-type list, or Qore would dispatch an unoverridden signature to the
            # base's empty state.  A single-signature name is covered by a plain name match (a widening override is
            # fine).
            if len(sigs) > 1:
                for ptypes in sigs:
                    if ptypes not in view[name]:
                        uncovered.append("%s(%s)" % (name, ", ".join(ptypes)))
        self.assertEqual([], uncovered, "public methods of DataProviderTypeCache that the tenant type view neither "
                         "overrides nor lists in %s with a reason (see this test's description): each would read the "
                         "view's own empty base state and answer with wrong results" % LIST.name)

    def test_list_is_current(self):
        base = public_base_methods()
        view = view_signatures()
        listed = read_list()
        not_base = ["line %d: %s" % (v[2], name) for name, v in listed.items() if name not in base]
        self.assertEqual([], not_base, "entries of %s that are not public methods of the base cache" % LIST.name)
        overridden = ["line %d: %s" % (v[2], name) for name, v in listed.items() if name in view]
        self.assertEqual([], overridden, "entries of %s that the view overrides anyway (stale allowances)" % LIST.name)
        bad = ["line %d: %s" % (v[2], v[0]) for v in listed.values() if v[0] not in CATEGORIES]
        self.assertEqual([], bad, "unknown categories in %s" % LIST.name)


if __name__ == "__main__":
    unittest.main()
