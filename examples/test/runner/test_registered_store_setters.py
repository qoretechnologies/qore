#!/usr/bin/env python3
"""The methods of the check-only builtin classes check and mark what they store (qore#6948).

An object of a builtin class whose private data a values visitor reads (values_visitor=...) can be accepted by a
process-wide registration with the graph of the values that it holds; a class without the registrable flag gives no
check to its methods by itself.  A method of such a class that stores a value in the private data of its object (an
event queue, a callback, an argument, a result) must check the change and mark the value with the one helper of the
registered-object rule (QoreRegisteredStore, qore_registered_object_store() or a class wrapper of them): otherwise
code that a sandbox governs can store its code or objects in an object that the host registered, and the host can store
code of a sandboxed Program there, which every user of the registry then runs.

These tests read every qclass of lib/*.qpp that has a values visitor and no registrable flag, and every instance method
of the class with a parameter that can hold code, an object or a container (not only strings, numbers, dates, binary
data or booleans), and fail for each one whose body calls none of the helpers and that registered-store-setters.txt
next to this file does not list, and for each entry of the list that no longer names such a method.  The list gives
each entry a category:

    transient     the value is used during the call and not kept in the object (ex: data sent, a query's arguments)
    returned      the value is kept only in a new object that the method returns, not in this one
    gated         the class refuses code that a sandbox governs for the method (it may not use the object at all),
                  and the host cannot store code of a sandboxed Program (the reason says how)
    no-values     the class's private data holds no Qore values (its visitor returns none)

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
LIB = ROOT / "lib"
LIST = Path(__file__).resolve().parent / "registered-store-setters.txt"

CATEGORIES = {"transient", "returned", "gated", "no-values"}

#! the helpers of the rule
HELPER = re.compile(r"\bQoreRegisteredStore\b|\bqore_registered_object_store(_args)?\s*\(|\bpromise_store\s*\(|"
                    r"\bqore_check_registered_object_change\s*\(")

#! the parameter types that hold only plain scalar data
SCALAR = {"int", "softint", "bool", "softbool", "string", "softstring", "float", "softfloat", "number", "softnumber",
          "date", "softdate", "timeout", "binary", "data", "nothing"}

QCLASS = re.compile(r"^qclass\s+(\w+)(?:<[^>]*>)?\s*\[(.*?)\];", re.S | re.M)
# a method definition: an optional return type on the same line, then Class::name(params) [attrs] {; the parameters
# hold no parentheses, braces, comments or documentation commands, so that no doc comment is read as one
METHOD = re.compile(r"^(?!static\b)(?:[\w*<>:\[\],]+(?:[ \t]+[\w*<>:\[\],]+)*[ \t]+)?(\w+)::(\w+)\(([^(){};@/]*)\)"
                    r"\s*(?:\[[^\]]*\])?\s*\{", re.M)


def param_types(params):
    """Returns the types of the parameters of a qpp signature"""
    rv = []
    depth = 0
    cur = ""
    for c in params:
        if c in "<[(":
            depth += 1
        elif c in ">])":
            depth -= 1
        if c == "," and depth == 0:
            rv.append(cur)
            cur = ""
        else:
            cur += c
    if cur.strip():
        rv.append(cur)
    types = []
    for p in rv:
        p = p.split("=")[0].strip()
        if not p or p == "...":
            continue
        # the type is all but the last word (the name)
        t = p.rsplit(None, 1)[0] if len(p.split()) > 1 else p
        types.append(" ".join(t.split()))
    return types


def is_scalar(t):
    t = t.lstrip("*")
    base = re.sub(r"<.*", "", t)
    if base == "list":
        # a list of scalars only
        m = re.match(r"list<(\w+)>$", t)
        return bool(m and m.group(1) in SCALAR)
    if base in ("enum", "reference"):
        # an enum is a number; a reference is an output parameter, which the method writes and never keeps
        return True
    return base in SCALAR


def check_only_classes():
    """Returns {class: path} for the qclasses with a values visitor and no registrable flag"""
    rv = {}
    for path in sorted(LIB.glob("*.qpp")):
        text = path.read_text(encoding="utf-8")
        for m in QCLASS.finditer(text):
            attrs = m.group(2)
            if "values_visitor=" not in attrs or "registrable" in attrs:
                continue
            rv[m.group(1)] = path
    return rv


def body_of(text, start):
    """Returns the body of the method whose opening brace is just before \a start"""
    depth = 1
    i = start
    while depth and i < len(text):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
        i += 1
    return text[start:i]


def storing_methods():
    """Returns {(path, Class::method(types)): body} for the methods that the rule covers"""
    rv = {}
    for cls, path in check_only_classes().items():
        text = path.read_text(encoding="utf-8")
        for m in METHOD.finditer(text):
            if m.group(1) != cls:
                continue
            name = m.group(2)
            if name in ("constructor", "destructor", "copy"):
                continue
            types = param_types(m.group(3))
            # a C++ helper of the class in the same file, not a method of the Qore class
            if any("ExceptionSink" in t or "&" in t for t in types):
                continue
            if all(is_scalar(t) for t in types):
                continue
            key = (str(path.relative_to(ROOT)), "%s::%s(%s)" % (cls, name, ", ".join(types)))
            rv[key] = body_of(text, m.end())
    return rv


def read_list():
    rv = {}
    for line in LIST.read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cat, path, rest = line.split(" ", 2)
        sig, reason = rest.split(" - ", 1)
        rv[(path, sig.strip())] = (cat, reason.strip())
    return rv


class RegisteredStoreSetterTest(unittest.TestCase):
    def test_classes_found(self):
        classes = check_only_classes()
        # the classes whose setters were the first cases (qore#6948)
        for cls in ("Datasource", "DatasourcePool", "Socket", "HTTPClient", "FtpClient", "Program", "ThreadPool",
                    "Promise", "FutureImpl"):
            self.assertIn(cls, classes)

    def test_methods_check_or_are_listed(self):
        listed = read_list()
        missing = []
        for key, body in sorted(storing_methods().items()):
            if HELPER.search(body) or key in listed:
                continue
            missing.append("%s %s" % key)
        self.assertEqual(missing, [], "methods of check-only classes that store a value with no registered-object "
                         "check (call QoreRegisteredStore or list them with a reason in %s)" % LIST.name)

    def test_list_entries_exist(self):
        methods = storing_methods()
        stale = []
        for key, (cat, reason) in sorted(read_list().items()):
            self.assertIn(cat, CATEGORIES, "%s: unknown category %r" % (key, cat))
            self.assertTrue(reason, "%s: no reason" % (key,))
            if key not in methods:
                stale.append("%s %s" % key)
            elif HELPER.search(methods[key]):
                stale.append("%s %s (checks itself)" % key)
        self.assertEqual(stale, [], "entries of %s that name no unchecked method" % LIST.name)


if __name__ == "__main__":
    unittest.main()
