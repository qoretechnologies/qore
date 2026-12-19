#!/usr/bin/env python3
"""The HTTP server modules key their tables by the engine's identity of a handler, not by its own methods (qore#9099).

A handler is an object of a class that other code writes, also one of a sandboxed Program: such a class can declare
uniqueHash(), className() and hasCallableMethod() (a method of the class wins over the pseudo-method of the same name),
so a call of one of them on a handler runs that class's code at a place of the server's own bookkeeping, where it can
return a value that collides with another handler's key, or throw.  The server modules therefore use
get_object_unique_hash(), get_class_name() and has_callable_method(), which never call a method of the object.

This test fails on a call of one of the three pseudo-methods on a receiver that holds a handler, a poll operation, a
value of a handler's reply, or on the object of the server itself (self), in the sources of the server modules
(qlib/HttpServer.qm, qlib/HttpServerUtil.qm, qlib/WebSocketHandler.qm and qlib/HttpServerAsyncIo/): calls on a
Socket, a listener or a connection of the server's own classes are not covered, as a handler's class cannot reach them.
Comments and the contents of strings are not code and are skipped.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import importlib.util
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

#! the sources of the server modules
SOURCES = [
    "qlib/HttpServer.qm",
    "qlib/HttpServerUtil.qm",
    "qlib/WebSocketHandler.qm",
]

#! the receivers of calls that a handler's class cannot reach: the server's own sockets, listeners and connections (a
#! handler's class cannot declare a method on them); any other receiver of the three pseudo-methods fails
SAFE_RECEIVER = (r"(?:sock|s|lsock|l|li|listener|http_listener|dispatch_sock|cinfo\.sock|listeners\{lid\}|"
                 r"self\.listener|\$\.listener)")
CALL_RE = re.compile(r"([\w.$\{\}\[\]]+)\s*\.\s*(uniqueHash|className|hasCallableMethod)\s*\(")
SAFE_RE = re.compile("^" + SAFE_RECEIVER + "$")

#! (source, receiver, method) -> number of calls allowed there
ALLOWED = {}


def load_strip_code():
    spec = importlib.util.spec_from_file_location(
        "server_frame_marker_sites", Path(__file__).with_name("test_server_frame_marker_sites.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod.strip_code


def sources():
    out = [ROOT / s for s in SOURCES]
    out.extend(sorted((QLIB / "HttpServerAsyncIo").glob("*.qc")))
    return out


class ServerHandlerIdentitySites(unittest.TestCase):
    def test_sources_exist(self):
        for p in sources():
            self.assertTrue(p.is_file(), str(p))

    def test_no_pseudo_method_call_on_a_handler(self):
        strip_code = load_strip_code()
        found = []
        for p in sources():
            code, _ = strip_code(p.read_text(encoding="utf-8"))
            for m in CALL_RE.finditer(code):
                if SAFE_RE.match(m.group(1)):
                    continue
                line = code.count("\n", 0, m.start()) + 1
                found.append((str(p.relative_to(ROOT)), line, m.group(1), m.group(2)))
        counts = {}
        for src, _, recv, meth in found:
            counts[(src, recv, meth)] = counts.get((src, recv, meth), 0) + 1
        bad = [f for f in found if counts[(f[0], f[2], f[3])] > ALLOWED.get((f[0], f[2], f[3]), 0)]
        self.assertEqual([], bad, "a handler's own method runs at a place of the server's bookkeeping; use "
                         "get_object_unique_hash(), get_class_name() or has_callable_method()")

    def test_the_pattern_finds_a_call(self):
        # the check finds what it forbids, so that an edit of RECEIVER cannot leave it blind
        strip_code = load_strip_code()
        code, _ = strip_code("string a = handler.uniqueHash();\n# h.className()\nstring b = \"h.className()\";\n"
                             "bool c = self.hasCallableMethod(\"x\");\nstring d = sock.uniqueHash();\n")
        hits = [(m.group(1), m.group(2)) for m in CALL_RE.finditer(code) if not SAFE_RE.match(m.group(1))]
        self.assertEqual([("handler", "uniqueHash"), ("self", "hasCallableMethod")], hits)

    def test_the_functions_are_used(self):
        text = "".join(p.read_text(encoding="utf-8") for p in sources())
        for fn in ("get_object_unique_hash(", "get_class_name(", "has_callable_method("):
            self.assertIn(fn, text)


if __name__ == "__main__":
    unittest.main()
