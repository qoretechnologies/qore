#!/usr/bin/env python3
"""Every update scope of a shared or registered object has a class that says what it writes (qore#8245).

An update scope (SandboxManager::updateSharedObject() in Qore, qore_update_shared_object() in C++) lets the code of an
object's own class change the object when it is shared or registered, also in a call for restricted code: it is the
one sanctioned way past the freeze of an object that a process-wide registry published.  The core checks who opens
the scope and which code runs in it, but not what the code writes: the rule that the update computes the new state
from the object itself, never from data that a caller gives, is the reviewer's.  An update that stored a value that a
caller gave (an argument, an object or code of the caller, a global) would carry it into an object that every Program
of the process reads.

These tests scan the C++ sources of the library and of the modules (include, lib, modules/*/src: files ending in .cpp,
.h, .hpp, .c, .mm and .qpp) and the standard modules (qlib: .qm and .qc), as test_process_wide_registry_inventory.py
reads them (without comments and the contents of string literals), for every call of updateSharedObject(),
qore_update_shared_object() and of the core's implementation of the scopes (runSharedUpdate(),
runSharedUpdateNative()), and for every call of a helper that shared-update-scopes.txt lists (a definition that opens a
scope with code that its caller gives), and fail for each call site that the list does not have, for each entry of the
list that the scan no longer finds, for a call that is in no definition that the scan recognizes, for an unknown
class, for a line of a class that needs a reason without one, and for a helper that code outside its module can call.
A line of the list is:

    <class> <path> <definition>[#<n>]  [# <reason>]

where <definition> is the function or method around the call (Class::method), with #<n> for the n-th call in it (from
2 on, in the order of the source), so that a call that is added, removed or moved to another definition changes the
list; and <class> is what the scope writes:

    api           the implementation of the update scope API in the core (a reason is not needed)
    helper        a definition that opens a scope with code that its caller gives, so that its callers are the call
                  sites; it must be private to its module (a Qore function that is not public, a private:internal
                  method, a C++ function that is not exported), and needs a reason
    self-derived  values computed only from the object itself: its members and the objects of its own graph (the
                  schema objects of a document), such as a type or a regular expression that it builds on first use
    derived-state the object's own bookkeeping: a constant, a flag, a counter, the state of an operation of the object
                  (a build in progress, its undo records) or a removal of what the object cached
    trusted-state values computed from the object and from process-wide state that only code that no sandbox governs
                  changes; needs a reason
    caller-input  a value that depends on an argument of the caller; needs the reason why it cannot carry a caller's
                  data into a shared or registered object
    caller-code   the scope runs code that its caller gives; needs the reason why that code cannot change the object

A helper of Qore code is matched in the files of its module (the .qm file, or the directory of a separated module);
the calls of a helper method count only in the definitions of its class.  The scan matches calls by name: a call
through a call reference, call_function() or reflection is not seen, and a scope of a module outside this repository
is not listed; a reviewer of such code applies the rule by hand (see design/shared-update-scopes.md).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))

import test_process_wide_registry_inventory as inventory  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
LIST = Path(__file__).resolve().parent / "shared-update-scopes.txt"

CLASSES = {"api", "helper", "self-derived", "derived-state", "trusted-state", "caller-input", "caller-code"}

#! the classes whose lines give a reason
REASON_CLASSES = {"helper", "trusted-state", "caller-input", "caller-code"}

#! the functions that open an update scope, and the core's implementation of the scopes
SCOPE_CALLS = ("updateSharedObject", "qore_update_shared_object", "runSharedUpdate", "runSharedUpdateNative")

#! the words before a name that make a call of it, not its definition or declaration
CALL_WORDS = {"return", "on_exit", "on_error", "on_success", "else", "throw", "case", "do", "try", "in", "remove",
              "delete", "elif", "not", "and", "or"}


def sources():
    """Returns the files that the scan reads, as (relative path, path)."""
    tops = [ROOT / "include", ROOT / "lib", ROOT / "qlib"] + sorted((ROOT / "modules").glob("*/src"))
    for top in tops:
        for path in sorted(top.rglob("*")):
            rel = path.relative_to(ROOT).as_posix()
            if path.is_file() and path.suffix in inventory.SUFFIXES and "/test/" not in rel:
                yield rel, path


def module_of(rel):
    """Returns the module of a file of qlib: the .qm file, or the directory of a separated module; else the file."""
    parts = rel.split("/")
    if parts[0] == "qlib" and len(parts) > 2:
        return "/".join(parts[:2])
    return rel


def is_declaration(code, pos):
    """True if the name at pos is the name of a definition or a declaration: a type or a modifier is before it."""
    before = code[max(0, pos - 200):pos]
    m = re.search(r"(?<![\w:])([\w>*&]+)\s+(?:[A-Za-z_]\w*::)*$", before)
    if not m:
        return False
    word = m.group(1)
    if word in CALL_WORDS:
        return False
    # a name after "->" or "." is a method call
    return not before.rstrip().endswith(("->", "."))


def scan_file(rel, path, names):
    """Returns {(path, definition, n): line} for the calls of the names in the file: n counts the calls in one
    definition, from 1.

    names maps a name to the class whose definitions its calls count in, or None for any definition.  A call of a
    method of another object (obj.name(), ptr->name()) counts only for the names of the scope calls; a call that is in
    no definition that the scan recognizes is returned with the definition inventory.UNATTRIBUTED.
    """
    found = {}
    counts = {}
    pattern = re.compile(r"(?<![\w$])(%s)\s*\(" % "|".join(re.escape(n) for n in sorted(names, key=len, reverse=True)))
    # a file whose text has none of the names has no call of them
    if not pattern.search(path.read_text(encoding="utf-8", errors="replace")):
        return found
    code = inventory.read_code(path, False)[0]
    if not pattern.search(code):
        return found
    defs = inventory.read_code(path)[1]
    for m in pattern.finditer(code):
        name = m.group(1)
        pos = m.start()
        if is_declaration(code, pos):
            continue
        receiver = re.search(r"(\.|->)\s*$", code[max(0, pos - 4):pos])
        if receiver and name not in SCOPE_CALLS and not code[max(0, pos - 12):pos].rstrip().endswith("self."):
            continue
        around = [d for d in defs if d[0] < pos < d[1]]
        definition = max(around, key=lambda d: d[0])[2] if around else inventory.UNATTRIBUTED
        cls = names[name]
        if cls is not None and definition.rpartition("::")[0].split("::")[-1] != cls:
            continue
        n = counts.get(definition, 0) + 1
        counts[definition] = n
        found[(rel, definition, n)] = code.count("\n", 0, pos) + 1
    return found


def read_list(path=None):
    """Returns {(path, definition, n): (class, line number, reason)}."""
    rv = {}
    for num, line in enumerate((path or LIST).read_text(encoding="utf-8").split("\n"), 1):
        text = line.partition("#")[0]
        # the "#<n>" of a definition is not a comment
        m = re.match(r"\s*(\S+)\s+(\S+)\s+(\S+?)(?:#(\d+))?(?:\s+#\s*(.*))?\s*$", line)
        if not text.strip():
            continue
        if not m:
            raise ValueError("%s: line %d: cannot parse %r" % (LIST.name, num, line))
        cls, rel, definition, n, reason = m.groups()
        key = (rel, definition, int(n) if n else 1)
        if key in rv:
            raise ValueError("%s: line %d: %s %s is listed twice" % (LIST.name, num, rel, definition))
        rv[key] = (cls, num, (reason or "").strip())
    return rv


def helper_names(listed):
    """Returns {module: {name: class}} for the Qore helpers of the list, and {None: {name: class}} for the C++ helpers,
    whose calls count in every C++ file."""
    rv = {}
    for (rel, definition, _), (cls, _, _) in listed.items():
        if cls == "helper":
            owner, _, name = definition.rpartition("::")
            module = module_of(rel) if Path(rel).suffix in inventory.QORE_SUFFIXES else None
            rv.setdefault(module, {})[name] = owner.split("::")[-1] if owner else None
    return rv


def scan(listed=None, files=None):
    """Returns {(path, definition, n): line} for every call site of an update scope and of a listed helper."""
    listed = read_list() if listed is None else listed
    helpers = helper_names(listed)
    files = list(sources()) if files is None else files
    found = {}
    for rel, path in files:
        names = {name: None for name in SCOPE_CALLS}
        names.update(helpers.get(module_of(rel) if path.suffix in inventory.QORE_SUFFIXES else None, {}))
        found.update(scan_file(rel, path, names))
    return found


def helper_visibility_problems(listed, files=None):
    """Returns the helpers of the list that code outside their module can call: a public Qore function, a Qore method
    that is not private:internal, or an exported C++ function."""
    files = dict(sources()) if files is None else files
    problems = []
    for (rel, definition, _), (cls, num, _) in sorted(listed.items(), key=lambda i: i[1][1]):
        if cls != "helper" or rel not in files:
            continue
        code, defs = inventory.read_code(files[rel])
        owner = definition.rpartition("::")[0]
        starts = [d[0] for d in defs if d[2] == definition]
        if not starts:
            problems.append("line %d: %s %s: no definition found" % (num, rel, definition))
            continue
        for start in starts:
            # the header: the code from the end of the statement or block before the definition to its "{"
            header = code[max(code.rfind(c, 0, start) for c in ";{}") + 1:start]
            words = set(re.findall(r"[\w:]+", header))
            if files[rel].suffix in inventory.QORE_SUFFIXES:
                private = "private:internal" in words if owner else "public" not in words
            else:
                private = "DLLEXPORT" not in words
            if not private:
                problems.append("line %d: %s %s can be called from outside its module" % (num, rel, definition))
                break
    return problems


class SharedUpdateScopesTest(unittest.TestCase):
    def scan_files(self, texts, listed):
        """Scans files with the given relative paths and texts in a temporary directory."""
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            files = []
            for rel, text in texts.items():
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")
                files.append((rel, path))
            return scan(listed, files), helper_visibility_problems(listed, dict(files))

    def test_scan_finds_sites(self):
        found = scan()
        self.assertGreater(len(found), 30, "the scan finds the update scopes of the library and the standard modules")
        for key in (("lib/QC_SandboxManager.qpp", "SandboxManager::updateSharedObject", 1),
                    ("lib/QoreObject.cpp", "qore_update_shared_object", 1),
                    ("qlib/DataProvider/AbstractDataProviderType.qc", "AbstractDataProviderType::getPatternRegex", 1),
                    ("qlib/DataProvider/DataProviderSandboxCheck.qc", "DataProviderSandboxCheck::decide", 1),
                    ("qlib/RestSchemaValidator.qm", "AbstractRestSchemaObject::getFieldIntern", 2),
                    ("qlib/Swagger.qm", "SwaggerSchema::getResponseDataType", 1)):
            self.assertIn(key, found)

    def test_sites_are_listed(self):
        listed = read_list()
        found = scan(listed)
        unattributed = ["%s:%d" % (k[0], line) for k, line in sorted(found.items())
                        if k[1] == inventory.UNATTRIBUTED]
        self.assertEqual([], unattributed, "update scope calls that are in no definition that the scan recognizes")
        missing = ["%s %s%s (line %d)" % (k[0], k[1], "#%d" % k[2] if k[2] > 1 else "", line)
                   for k, line in sorted(found.items()) if k not in listed]
        self.assertEqual([], missing, "update scope call sites that %s does not list with a class (see this test's "
                         "description)" % LIST.name)
        stale = ["line %d: %s %s" % (v[1], k[0], k[1]) for k, v in sorted(listed.items(), key=lambda i: i[1][1])
                 if k not in found]
        self.assertEqual([], stale, "entries of %s that the scan no longer finds" % LIST.name)

    def test_classes(self):
        listed = read_list()
        bad = ["line %d: %s" % (v[1], v[0]) for v in listed.values() if v[0] not in CLASSES]
        self.assertEqual([], bad, "unknown classes")
        no_reason = ["line %d: %s %s" % (v[1], k[0], k[1]) for k, v in listed.items()
                     if v[0] in REASON_CLASSES and not v[2].strip("# ")]
        self.assertEqual([], no_reason, "lines of %s whose class needs a reason ('# <reason>')" % LIST.name)
        not_core = ["line %d: %s %s" % (v[1], k[0], k[1]) for k, v in listed.items()
                    if v[0] == "api" and not k[0].startswith(("lib/", "include/"))]
        self.assertEqual([], not_core, "api lines of %s outside the core" % LIST.name)

    def test_helpers_are_private(self):
        self.assertEqual([], helper_visibility_problems(read_list()), "helpers that open an update scope with code "
                         "that their caller gives must be private to their module")

    def test_new_and_moved_sites(self):
        qc = ("class A {\n    f() {\n        SandboxManager::updateSharedObject(self, sub () { x = 1; });\n    }\n"
              "    g() {\n        Qore::SandboxManager::updateSharedObject(self, sub () { y = 1; });\n"
              "        SandboxManager::updateSharedObject(self, sub () { z = 1; });\n    }\n}\n")
        listed = {("qlib/A.qm", "A::f", 1): ("self-derived", 1, "")}
        found, _ = self.scan_files({"qlib/A.qm": qc}, listed)
        # a second call in a definition is a site of its own
        self.assertEqual({("qlib/A.qm", "A::f", 1): 3, ("qlib/A.qm", "A::g", 1): 6, ("qlib/A.qm", "A::g", 2): 7},
                         found)
        # a call moved to another definition is another site
        moved = qc.replace("    f() {\n        SandboxManager", "    h() {\n        SandboxManager")
        found, _ = self.scan_files({"qlib/A.qm": moved}, listed)
        self.assertNotIn(("qlib/A.qm", "A::f", 1), found)
        self.assertIn(("qlib/A.qm", "A::h", 1), found)

    def test_comments_strings_and_declarations(self):
        # a call in a comment or a string is not a site; the definition and the declarations of the API are not
        cpp = ("/** qore_update_shared_object(self, build_cache, priv, xsink); */\n"
               "DLLEXPORT QoreValue qore_update_shared_object(QoreObject* obj, q_shared_object_update_t update,\n"
               "    void* arg, ExceptionSink* xsink);\n"
               "QoreValue qore_update_shared_object(QoreObject* obj, q_shared_object_update_t update, void* arg,\n"
               "        ExceptionSink* xsink) {\n    return qore_object_private::get(*obj)->runSharedUpdateNative("
               "update, arg, xsink);\n}\n"
               "static void f(QoreObject* o) {\n    const char* s = \"updateSharedObject(\";\n"
               "    qore_update_shared_object(o, cb, nullptr, xsink);\n}\n")
        found, _ = self.scan_files({"lib/a.cpp": cpp}, {})
        self.assertEqual({("lib/a.cpp", "qore_update_shared_object", 1): 6, ("lib/a.cpp", "f", 1): 10}, found)

    def test_helpers(self):
        qm = ("auto sub upd(object obj, code c) {\n    return SandboxManager::updateSharedObject(obj, c);\n}\n"
              "class B {\n    f() {\n        upd(self, sub () { x = 1; });\n    }\n"
              "    g(object o) {\n        o.upd(1);\n    }\n}\n")
        other = "class C {\n    f() {\n        upd(self, sub () { x = 1; });\n    }\n}\n"
        listed = {("qlib/B.qm", "upd", 1): ("helper", 1, "forwards the closures of B")}
        found, problems = self.scan_files({"qlib/B.qm": qm, "qlib/C.qm": other}, listed)
        # the helper's calls in its module are sites; a method call of the same name and another module's are not
        self.assertEqual({("qlib/B.qm", "upd", 1): 2, ("qlib/B.qm", "B::f", 1): 6}, found)
        self.assertEqual([], problems)
        # a public helper is refused
        found, problems = self.scan_files({"qlib/B.qm": "public " + qm}, listed)
        self.assertEqual(["line 1: qlib/B.qm upd can be called from outside its module"], problems)
        # a helper method counts in its class, in all the files of a separated module, and must be private:internal
        dqc = ("class D {\n    private:internal put(code c) {\n        SandboxManager::updateSharedObject(self, c);\n"
               "    }\n    f() {\n        put(sub () { x = 1; });\n    }\n}\n")
        eqc = "class E {\n    f() {\n        put(sub () { x = 1; });\n    }\n}\n"
        listed = {("qlib/D/D.qc", "D::put", 1): ("helper", 1, "forwards the closures of D")}
        found, problems = self.scan_files({"qlib/D/D.qc": dqc, "qlib/D/E.qc": eqc}, listed)
        self.assertEqual({("qlib/D/D.qc", "D::put", 1): 3, ("qlib/D/D.qc", "D::f", 1): 6}, found)
        self.assertEqual([], problems)
        found, problems = self.scan_files({"qlib/D/D.qc": dqc.replace("private:internal put", "put")}, listed)
        self.assertEqual(["line 1: qlib/D/D.qc D::put can be called from outside its module"], problems)

    def test_cpp_helper(self):
        # the calls of a C++ helper count in every C++ file; an exported helper is refused
        h = ("static QoreValue run_update(QoreObject* o, q_shared_object_update_t f, ExceptionSink* xsink) {\n"
             "    return qore_update_shared_object(o, f, nullptr, xsink);\n}\n")
        c = "void g(QoreObject* o, ExceptionSink* xsink) {\n    run_update(o, build_cache, xsink);\n}\n"
        listed = {("lib/h.cpp", "run_update", 1): ("helper", 1, "forwards the updates of the module")}
        found, problems = self.scan_files({"lib/h.cpp": h, "modules/m/src/c.cpp": c}, listed)
        self.assertEqual({("lib/h.cpp", "run_update", 1): 2, ("modules/m/src/c.cpp", "g", 1): 2}, found)
        self.assertEqual([], problems)
        found, problems = self.scan_files({"lib/h.cpp": "DLLEXPORT " + h}, listed)
        self.assertEqual(["line 1: lib/h.cpp run_update can be called from outside its module"], problems)

    def test_list_rules(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "list.txt"
            path.write_text("# a comment\nself-derived qlib/A.qm A::f\ncaller-input qlib/A.qm A::g#2  # why\n"
                            "derived-state qlib/A.qm A::g\n", encoding="utf-8")
            self.assertEqual({("qlib/A.qm", "A::f", 1): ("self-derived", 2, ""),
                              ("qlib/A.qm", "A::g", 2): ("caller-input", 3, "why"),
                              ("qlib/A.qm", "A::g", 1): ("derived-state", 4, "")}, read_list(path))
            path.write_text("self-derived qlib/A.qm A::f\nself-derived qlib/A.qm A::f#1\n", encoding="utf-8")
            with self.assertRaises(ValueError):
                read_list(path)

    def test_unattributed(self):
        found, _ = self.scan_files({"qlib/F.qm": "code c = sub () {};\nSandboxManager::updateSharedObject(o, c);\n"},
                                   {})
        self.assertEqual({("qlib/F.qm", inventory.UNATTRIBUTED, 1): 2}, found)


if __name__ == "__main__":
    unittest.main()
