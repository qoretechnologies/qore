#!/usr/bin/env python3
"""Every call reference class is classified for the registration check of governed code (qore#8245).

Code that a trusted (governed) sandbox governs registers a callback in a process-wide registry only if it is bound to
no object (a function or a static method), a closure built by code that no sandbox governs, a pseudo-method reference
whose value passes, or a bound callback or capability whose callback passes.  The check (checkCallReference() in
lib/QoreSandboxManager.cpp) tells them apart with qore_call_reference_registration_kind() (lib/CallReferenceNode.cpp),
which compares the exact class of the reference with a table, and refuses every class that the table does not have:
a class that the table does not know could hold a callback, or an object, that the check cannot see.

These tests scan the C++ sources of the library and of the modules (include, lib, modules/*/src: .cpp, .h, .hpp, .cc
and .qpp files) for every class that derives, directly or not, from AbstractCallReferenceNode, and fail for each one
that is neither in the table (a "{&typeid(Class), QCRK_<KIND>}" entry) nor listed in a comment line of the same file

    // call-reference-kind refused: <Class> - <reason>
    // call-reference-kind not-a-value: <Class> - <reason>

(refused: a class that the table leaves out on purpose, so the check refuses it; not-a-value: an abstract base class,
or a class of the parse tree that is never a ResolvedCallReferenceNode value), for an entry of either that names no
class that the scan finds, and for a class that is both in the table and listed.  A new call reference class must so
be classified when it is added: a kind that the check accepts needs an entry in the table and a test of its callback
in the check, as the capability kinds have.  A class of the kind QCRK_HOLDER is accepted only through the callback that
qore_get_call_reference_held_callback() returns for it (the check refuses a holder without one), so the tests also
fail for a holder class that has no branch there (qore_exact_node_cast<Class>) and does not override
getSandboxBoundCallback(), which the function calls first.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import unittest


ROOT = Path(os.environ.get("QORE_CALL_REFERENCE_KINDS_ROOT") or Path(__file__).resolve().parents[3])

#! the file of the classification
KINDS_SOURCE = "lib/CallReferenceNode.cpp"

#! the function whose table classifies the classes
KINDS_FUNCTION = "qore_call_reference_registration_kind"

#! the function that returns the callback of a holder (QCRK_HOLDER)
HELD_FUNCTION = "qore_get_call_reference_held_callback"

#! the root of the call reference classes
ROOT_CLASS = "AbstractCallReferenceNode"

#! the kinds of the table
KINDS = {"QCRK_UNBOUND", "QCRK_CLOSURE", "QCRK_PSEUDO_METHOD", "QCRK_HOLDER", "QCRK_BOUND_METHOD"}

#! the suffixes of the C++ sources that are scanned
SUFFIXES = (".cpp", ".h", ".hpp", ".cc", ".qpp")

#! a class (or struct) definition with its base clause; the name may follow an export attribute
CLASS_RE = re.compile(r"\b(?:class|struct)\s+(?:DLLLOCAL\s+|DLLEXPORT\s+)?(\w+)\s*(?:final\s*)?:\s*([^{;()]*)\{", re.S)


def source_files(root):
    """Returns the C++ sources that are scanned"""
    dirs = [root / "include", root / "lib"]
    modules = root / "modules"
    if modules.is_dir():
        dirs += sorted(p / "src" for p in modules.iterdir() if (p / "src").is_dir())
    for d in dirs:
        if not d.is_dir():
            continue
        for p in sorted(d.rglob("*")):
            if p.suffix in SUFFIXES and p.is_file():
                yield p


def strip_comments(text):
    """Removes the comments of C++ source text (not exactly: enough for the class definitions)"""
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    return re.sub(r"//[^\n]*", " ", text)


def bases_of(clause):
    """Returns the names of the base classes of a base clause, without qualifiers and template arguments"""
    clause = re.sub(r"<[^<>]*>", "", clause)
    rv = []
    for part in clause.split(","):
        names = re.findall(r"[A-Za-z_]\w*(?:::\w+)*", part)
        names = [n for n in names if n not in ("public", "protected", "private", "virtual")]
        if names:
            rv.append(names[-1].split("::")[-1])
    return rv


def call_reference_classes(sources):
    """Returns the call reference classes of the sources: {name: path}; \a sources is an iterable of (path, text)"""
    bases = {}
    where = {}
    for path, text in sources:
        for m in CLASS_RE.finditer(strip_comments(text)):
            bases.setdefault(m.group(1), set()).update(bases_of(m.group(2)))
            where.setdefault(m.group(1), path)
    found = {ROOT_CLASS: where.get(ROOT_CLASS, "")}
    changed = True
    while changed:
        changed = False
        for name, b in bases.items():
            if name not in found and b & found.keys():
                found[name] = where[name]
                changed = True
    return found


def function_body(text, name):
    """Returns the body of the definition of the function, which starts at the beginning of a line with its type: a call
    in the condition of a statement, as in "while (... = name(ref)) {", is not taken for it"""
    m = re.search(r"^\w[^\n;{}()]*\b%s\([^;{]*\)\s*\{" % re.escape(name), text, re.M)
    if not m:
        return None
    depth = 0
    i = m.end() - 1
    start = i
    while i < len(text):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start:i + 1]
        i += 1
    return text[start:]


def classification(text):
    """Returns the classification of the source text: ({class: kind} of the table, {class: label} of the comment
    lines, [duplicates])"""
    body = function_body(text, KINDS_FUNCTION)
    table = {}
    dups = []
    for m in re.finditer(r"\{\s*&typeid\((\w+)\),\s*(\w+)\s*\}", body or ""):
        if m.group(1) in table:
            dups.append(m.group(1))
        table[m.group(1)] = m.group(2)
    listed = {}
    for m in re.finditer(r"^\s*//\s*call-reference-kind\s+(refused|not-a-value):\s*(\w+)\s+-\s+\S", text, re.M):
        if m.group(2) in listed:
            dups.append(m.group(2))
        listed[m.group(2)] = m.group(1)
    return table, listed, dups


def problems(classes, table, listed, dups):
    """Returns what is wrong with the classification of the classes found"""
    rv = []
    for name in sorted(classes):
        if name not in table and name not in listed:
            rv.append("unclassified call reference class %s (%s): add it to the table of %s() or a "
                      "'// call-reference-kind refused|not-a-value: %s - <reason>' line in %s"
                      % (name, classes[name], KINDS_FUNCTION, name, KINDS_SOURCE))
    for name in sorted(set(table) | set(listed)):
        if name not in classes:
            rv.append("classified class %s is not a call reference class that the scan finds" % name)
        if name in table and name in listed:
            rv.append("class %s is both in the table and listed as %s" % (name, listed[name]))
    for name, kind in sorted(table.items()):
        if kind not in KINDS:
            rv.append("class %s has the unknown kind %s" % (name, kind))
    for name in dups:
        rv.append("class %s is classified twice" % name)
    return rv


def block_at(text, open_brace):
    """Returns the block that starts at the '{' at index open_brace"""
    depth = 0
    for i in range(open_brace, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[open_brace:i + 1]
    return text[open_brace:]


def class_body(sources, name):
    """Returns the body of the definition of the class in the sources (an iterable of (path, text)), or None"""
    for path, text in sources:
        text = strip_comments(text)
        for m in CLASS_RE.finditer(text):
            if m.group(1) == name:
                return block_at(text, m.end() - 1)
    return None


def holder_problems(table, held_body, sources):
    """Returns what is wrong with the holder classes of the table: each one needs a way to return its callback"""
    rv = []
    for name, kind in sorted(table.items()):
        if kind != "QCRK_HOLDER":
            continue
        if re.search(r"qore_exact_node_cast<%s>" % re.escape(name), held_body or ""):
            continue
        body = class_body(sources, name)
        if body and re.search(r"\bgetSandboxBoundCallback\(\)\s*const\s*override\b", body):
            continue
        rv.append("holder class %s has no branch in %s() and does not override getSandboxBoundCallback(): the "
                  "check refuses it" % (name, HELD_FUNCTION))
    return rv


def read(path):
    return path.read_text(errors="replace")


class CallReferenceKindsTest(unittest.TestCase):
    def test_every_class_is_classified(self):
        classes = call_reference_classes((str(p.relative_to(ROOT)), read(p)) for p in source_files(ROOT))
        table, listed, dups = classification(read(ROOT / KINDS_SOURCE))
        self.assertEqual([], problems(classes, table, listed, dups))
        # the scan and the table find what they look for: a changed declaration style would otherwise pass silently
        for name in ("ResolvedCallReferenceNode", "QoreClosureNode", "FunctionCallReferenceNode",
                     "SandboxBoundCallReference", "SystemThreadCallReference", "ExceptionOriginCallReference",
                     "ThreadCapabilityGuardReferenceNode",
                     "ModuleCleanupWorkReferenceNode", "RunTimeObjectMethodReferenceNode"):
            self.assertIn(name, classes)
        self.assertGreaterEqual(len(table), 18, table)
        # the capability kinds are judged by their callback, and the bound kinds are refused
        for name in ("SandboxBoundCallReference", "SystemThreadCallReference", "ExceptionOriginCallReference",
                     "ThreadCapabilityGuardReferenceNode"):
            self.assertEqual("QCRK_HOLDER", table.get(name), name)
        for name in ("RunTimeObjectMethodReferenceNode", "RunTimeResolvedMethodReferenceNode",
                     "MethodCallReferenceNode", "LocalMethodCallReferenceNode", "RunTimePinnedMemberReferenceNode",
                     "QorePinnedDirectMemberNode"):
            self.assertEqual("QCRK_BOUND_METHOD", table.get(name), name)

    def test_function_body_is_that_of_the_definition(self):
        text = ("static void user(const Node* held) {\n    while (const Node* h = get_held(held)) {\n"
                "        held = h;\n    }\n}\n\nconst Node* get_held(const Node* ref);\n\n"
                "const Node* get_held(const Node* ref) {\n    return ref->cb();\n}\n")
        self.assertEqual("{\n    return ref->cb();\n}", function_body(text, "get_held"))
        # a file with only calls and a declaration has no definition
        self.assertIsNone(function_body(text[:text.index("const Node* get_held(const Node* ref) {")], "get_held"))

    def test_every_holder_returns_its_callback(self):
        sources = [(str(p.relative_to(ROOT)), read(p)) for p in source_files(ROOT)]
        text = read(ROOT / KINDS_SOURCE)
        table = classification(text)[0]
        held = function_body(text, HELD_FUNCTION)
        self.assertIsNotNone(held, HELD_FUNCTION)
        self.assertEqual([], holder_problems(table, held, sources))
        # a holder that has neither fails; one that overrides getSandboxBoundCallback() passes
        bad = "class NewHolder : public ResolvedCallReferenceNode {\n    const ResolvedCallReferenceNode* cb() const;\n};\n"
        good = ("class NewHolder : public ResolvedCallReferenceNode {\n"
                "    const ResolvedCallReferenceNode* getSandboxBoundCallback() const override;\n};\n")
        self.assertTrue(holder_problems({"NewHolder": "QCRK_HOLDER"}, held, sources + [("lib/new.cpp", bad)]))
        self.assertEqual([], holder_problems({"NewHolder": "QCRK_HOLDER"}, held, sources + [("lib/new.cpp", good)]))

    def test_unclassified_class_fails(self):
        """A new subclass, also an indirect one and one split over lines, fails until it is classified"""
        text = read(ROOT / KINDS_SOURCE)
        table, listed, dups = classification(text)
        base = [(str(p.relative_to(ROOT)), read(p)) for p in source_files(ROOT)]
        for src in ("class NewRef : public ResolvedCallReferenceNodeIntern {\n};\n",
                    "class DLLLOCAL NewRef final\n    : public QoreClosureBase {\n};\n",
                    "class NewRef : public ns::LocalFunctionCallReferenceNode, public Other {\n};\n",
                    "class Mid : public ResolvedCallReferenceNode {\n};\nclass NewRef : public Mid {\n};\n"):
            classes = call_reference_classes(base + [("lib/new.cpp", src)])
            self.assertIn("NewRef", classes, src)
            p = problems(classes, table, listed, dups)
            self.assertTrue(any("unclassified call reference class NewRef " in i for i in p), (src, p))
            # classified, it passes
            listed2 = dict(listed)
            listed2["NewRef"] = "refused"
            if "Mid" in classes:
                listed2["Mid"] = "not-a-value"
            self.assertEqual([], problems(classes, table, listed2, dups), src)
        # a class that is not a call reference is not reported, nor one in a comment
        classes = call_reference_classes(base + [("lib/new.cpp", "class Other : public AbstractQoreNode {\n};\n"
                                                  "// class NewRef : public ResolvedCallReferenceNode {\n")])
        self.assertNotIn("Other", classes)
        self.assertNotIn("NewRef", classes)

    def test_stale_and_duplicate_entries_fail(self):
        classes = {"A": "a.cpp", "B": "b.cpp"}
        self.assertTrue(problems(classes, {"A": "QCRK_UNBOUND", "C": "QCRK_UNBOUND"}, {"B": "refused"}, []))
        self.assertTrue(problems(classes, {"A": "QCRK_UNBOUND", "B": "QCRK_UNBOUND"}, {"B": "refused"}, []))
        self.assertTrue(problems(classes, {"A": "QCRK_OTHER"}, {"B": "refused"}, []))
        self.assertTrue(problems(classes, {"A": "QCRK_UNBOUND"}, {"B": "refused"}, ["A"]))
        self.assertEqual([], problems(classes, {"A": "QCRK_UNBOUND"}, {"B": "refused"}, []))


if __name__ == "__main__":
    unittest.main()
