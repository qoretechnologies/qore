#!/usr/bin/env python3
"""The library modules key their tables of objects by the engine's identity (qore#9517, qore#9539).

An observer, a data type and a server-sent event connection is an object of a class that other code writes: such a
class can declare uniqueHash() (a method of the class wins over the pseudo-method of the same name), so a table keyed
by obj.uniqueHash() can be made to replace, remove or match another object's entry.  These modules therefore use
get_object_unique_hash(), which never calls a method of the object: also for the proofs of HttpClientIo, the cookie jar
of a connection manager, the type and schema caches of Swagger, OpenApi3, RestSchemaValidator and ProviderIndex, the
register of lent datasources of SqlUtil and the owner keys of the asynchronous operations of the client modules
(qore#9539).

This test fails on a call of uniqueHash() in the sources of these modules, except the calls listed in ALLOWED, whose
value names an object in a message and keys nothing.  Comments and the contents of strings are not code and are
skipped.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import importlib.util
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

#! the module directories whose sources are checked
MODULE_DIRS = ["DataProvider", "A2aServerHandler", "McpServerHandler", "HttpClientIo", "HttpClientStreamingIo",
               "ProviderIndex"]

#! the module files whose sources are checked, relative to qlib
MODULE_FILES = ["Swagger.qm", "OpenApi3.qm", "RestSchemaValidator.qm", "RestClientIo.qm", "QoreLlmTypes.qm",
                "Qorize.qm", "SqlUtil/SqlUtil.qm"]

#! a call of uniqueHash(): the receiver is a name (a.b.c) or the result of an expression (cast<T>(x), f(), h{k}),
#! which is reported as "<expr>"
CALL_RE = re.compile(r"(?:([\w$]+(?:\s*\.\s*[\w$]+)*)|[)\]}>])\s*\.\s*uniqueHash\s*\(")

#! (source relative to the repository, receiver) -> number of calls allowed there: the value only names the object in a
#! message
ALLOWED = {
    ("qlib/DataProvider/DataProviderPipeline.qc", "self"): 1,
}


def load_strip_code():
    spec = importlib.util.spec_from_file_location(
        "server_frame_marker_sites", Path(__file__).with_name("test_server_frame_marker_sites.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.strip_code


def sources():
    out = []
    for d in MODULE_DIRS:
        out.extend(sorted((QLIB / d).glob("*.qc")))
        out.extend(sorted((QLIB / d).glob("*.qm")))
    out.extend(QLIB / f for f in MODULE_FILES)
    return out


def find_calls(text, strip_code):
    code, _ = strip_code(text)
    return [re.sub(r"\s+", "", m.group(1)) if m.group(1) else "<expr>" for m in CALL_RE.finditer(code)]


class ObjectIdentityKeySites(unittest.TestCase):
    def test_sources_exist(self):
        self.assertTrue(sources())
        for d in MODULE_DIRS:
            self.assertTrue((QLIB / d).is_dir(), d)
        for f in MODULE_FILES:
            self.assertTrue((QLIB / f).is_file(), f)

    def test_no_unique_hash_method_call(self):
        strip_code = load_strip_code()
        counts = {}
        for p in sources():
            rel = p.relative_to(ROOT).as_posix()
            for receiver in find_calls(p.read_text(encoding="utf-8"), strip_code):
                counts[(rel, receiver)] = counts.get((rel, receiver), 0) + 1
        found = sorted("%s: %s.uniqueHash() (%d)" % (k[0], k[1], n) for k, n in counts.items()
                       if n > ALLOWED.get(k, 0))
        self.assertEqual([], found, "calls of uniqueHash() that key a table by a method the object's class can "
                         "declare; use get_object_unique_hash()")

    def test_allowed_calls_exist(self):
        """an entry of ALLOWED that no longer matches a call is removed"""
        strip_code = load_strip_code()
        for (rel, receiver), n in ALLOWED.items():
            calls = find_calls((ROOT / rel).read_text(encoding="utf-8"), strip_code)
            self.assertEqual(n, calls.count(receiver), "%s: %s" % (rel, receiver))

    def test_detects_a_call(self):
        strip_code = load_strip_code()
        self.assertEqual(["observer"], find_calls("observer_map{observer.uniqueHash()} = info;\n", strip_code))
        self.assertEqual([], find_calls("# observer.uniqueHash()\nstring s = \"x.uniqueHash()\";\n", strip_code))
        self.assertEqual([], find_calls("observer_map{get_object_unique_hash(observer)} = info;\n", strip_code))
        # the receiver can be the result of an expression (qore#9517 seat S1)
        self.assertEqual(["<expr>"], find_calls("remove submap{cast<McpSubscriptionStream>(conn).uniqueHash()};\n",
                                                strip_code))
        self.assertEqual(["<expr>", "<expr>", "<expr>"],
                         find_calls("x{getType().uniqueHash()} = 1; y{h{k}.uniqueHash()} = 1; z{l[0].uniqueHash()};\n",
                                    strip_code))
        self.assertEqual(["a.b"], find_calls("k = a . b . uniqueHash ();\n", strip_code))


if __name__ == "__main__":
    unittest.main()
