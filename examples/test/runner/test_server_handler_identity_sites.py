#!/usr/bin/env python3
"""The HTTP server modules key their tables by the engine's identity of a handler, not by its own methods (qore#9099).

A handler is an object of a class that other code writes, also one of a sandboxed Program: such a class can declare
uniqueHash(), className() and hasCallableMethod() (a method of the class wins over the pseudo-method of the same name),
so a call of one of them on a handler runs that class's code at a place of the server's own bookkeeping, where it can
return a value that collides with another handler's key, or throw.  The server modules therefore use
get_object_unique_hash(), get_class_name() and has_callable_method(), which never call a method of the object.

This test fails on a call of one of the three pseudo-methods on a receiver that holds a handler, a poll operation, a
value of a handler's reply, or on the object of the server itself (self), in the sources of the server modules
(qlib/HttpServer.qm, qlib/HttpServerUtil.qm, qlib/WebSocketHandler.qm and qlib/HttpServerAsyncIo/), whatever the
receiver is: the server modules make no call of the three at all, also on a Socket, a listener or a connection of
their own classes (qore#9539), so that no receiver, variable name, line text, count or declared type can hide a handler
(qore#9099 S2).  It also fails on a call of one of them by name through call_object_method() and its relatives, whose
method name is a string literal in the statement.
Comments and the contents of strings are not code and are skipped (the string literals that name a method are read
from the strings that the stripper returns).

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

#! a call of one of the three on any receiver; the receiver is found by receiver_before(), as it can contain any
#! number of nested parentheses
CALL_RE = re.compile(r"\.\s*(uniqueHash|className|hasCallableMethod)\s*\(")

#! the functions that call a method of an object by the name that is their second argument
DYNAMIC_RE = re.compile(r"\b(call_object_method(?:_args)?|callObjectMethod(?:Args)?)\s*\(")

#! the names of the three pseudo-methods
NAMES = ("uniqueHash", "className", "hasCallableMethod")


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


def receiver_before(code, pos):
    """Returns the text of the receiver that ends before the \".\" at \a pos: identifier characters, member and
    subscript marks, and balanced parenthesized groups (of any depth) with the names that they follow."""
    i = pos
    while i > 0 and code[i - 1].isspace():
        i -= 1
    end = i
    while i > 0:
        c = code[i - 1]
        if c == ")":
            depth = 0
            while i > 0:
                c = code[i - 1]
                i -= 1
                if c == ")":
                    depth += 1
                elif c == "(":
                    depth -= 1
                    if depth == 0:
                        break
        elif c.isalnum() or c in "_.$:{}[]":
            i -= 1
        else:
            break
    return code[i:end].strip()


def unsafe_calls(rel, code, strings=()):
    """Returns (source, line number, receiver, method) of the calls in the stripped code of \a rel of one of the three
    pseudo-methods, and of the calls by name through call_object_method() and its relatives (their receiver is the
    function's name); \a strings are the string literals that strip_code() returned with the code."""
    bad = []
    for m in CALL_RE.finditer(code):
        bad.append((rel, code.count("\n", 0, m.start()) + 1, receiver_before(code, m.start()), m.group(1)))
    # a call by name names the method in a string literal of its statement (any argument: the receiver can itself be
    # a call with string arguments); a name in a variable or a constant, or built by concatenation, cannot be seen by a
    # text check, and the server modules make no such call (the by-name calls that they make have literal names)
    by_offset = sorted(strings)
    for m in DYNAMIC_RE.finditer(code):
        end = code.find(";", m.end())
        end = len(code) if end < 0 else end
        for off, text in by_offset:
            if off < m.end():
                continue
            if off >= end:
                break
            if text in NAMES:
                bad.append((rel, code.count("\n", 0, m.start()) + 1, m.group(1), text))
    return sorted(bad, key=lambda b: (b[1], b[3]))


class ServerHandlerIdentitySites(unittest.TestCase):
    def test_sources_exist(self):
        for p in sources():
            self.assertTrue(p.is_file(), str(p))

    def test_no_pseudo_method_call_on_a_handler(self):
        strip_code = load_strip_code()
        found = []
        for p in sources():
            code, strings = strip_code(p.read_text(encoding="utf-8"))
            found.extend(unsafe_calls(str(p.relative_to(ROOT)), code, strings))
        self.assertEqual([], found, "a handler's own method runs at a place of the server's bookkeeping; use "
                         "get_object_unique_hash(), get_class_name() or has_callable_method()")

    @staticmethod
    def check(src, rel="x.qm"):
        code, strings = load_strip_code()(src)
        return unsafe_calls(rel, code, strings)

    def test_the_check_finds_a_call(self):
        # the check finds what it forbids, so that an edit of CALL_RE can not leave it blind
        self.assertEqual([("x.qm", 1, "handler", "uniqueHash"), ("x.qm", 4, "self", "hasCallableMethod")],
                         self.check("string a = handler.uniqueHash();\n# h.className()\nstring b = \"h.className()\";\n"
                                    "bool c = self.hasCallableMethod(\"x\");\n"))
        # a receiver that is the result of a call is a handler too
        self.assertEqual([("x.qm", 1, "get_handler()", "className"), ("x.qm", 2, "lookup(path, 1)", "uniqueHash")],
                         self.check("string a = get_handler().className();\nstring b = lookup(path, 1).uniqueHash();\n"))
        # nested parentheses and casts in the receiver do not hide the call
        self.assertEqual([("x.qm", 1, "foo(bar(x))", "className"),
                          ("x.qm", 2, "(get(a))", "uniqueHash"),
                          ("x.qm", 3, "(a ?? b(c))", "className")],
                         self.check("string a = foo(bar(x)).className();\nstring b = cast<X>(get(a)).uniqueHash();\n"
                                    "string c = (a ?? b(c)).className();\n"))
        # a call reference is a call of the method later
        self.assertEqual([("x.qm", 1, "handler", "uniqueHash")],
                         self.check("code c = \\handler.uniqueHash();\n"))

    def test_a_receiver_cannot_hide_a_handler(self):
        # no receiver is allowed (qore#9099 S2): not a variable named like a socket, not a listener or connection,
        # not a line that an earlier version allowed, not a type that is changed on the line of the declaration
        for name in ("s", "sock", "listener", "l", "http_listener", "conn", "wsc"):
            self.assertEqual([("x.qm", 2, name, "uniqueHash")],
                             self.check("AbstractHttpRequestHandler %s = get_handler();\nstring k = %s.uniqueHash();\n"
                                        % (name, name)), name)
        # N1b: a handler is put in a variable and its own method keys a table; the line that keys the socket is
        # rewritten to the engine's function, so no count of lines is the same
        self.assertEqual([("x.qm", 3, "s", "uniqueHash")],
                         self.check("auto s = handler;\nstring k = get_object_unique_hash(sock);\n"
                                    "string h = s.uniqueHash();\n"))
        # N1c: the same text of a line, moved into a function that takes a handler
        self.assertEqual([("x.qm", 2, "sock", "uniqueHash")],
                         self.check("string handlerKey(AbstractHttpRequestHandler sock) {\n"
                                    "    string uh = sock.uniqueHash();\n    return uh;\n}\n"))
        # N1f/N1g: the type of the receiver changes on the line of its declaration
        for typ in ("Socket", "AbstractHttpRequestHandler", "object", "auto"):
            self.assertEqual([("x.qm", 1, "sock", "uniqueHash")],
                             self.check("addIdleConnection(%s sock) { string uh = sock.uniqueHash(); }\n" % typ), typ)

    def test_a_call_by_name_is_found(self):
        # R1: the server modules already call handler methods by name, so the three can be called that way too
        for fn in ("call_object_method", "call_object_method_args", "callObjectMethod", "callObjectMethodArgs"):
            for name in NAMES:
                self.assertEqual([("x.qm", 1, fn, name)],
                                 self.check("auto r = %s(current, \"%s\");\n" % (fn, name)), (fn, name))
        # a receiver that is itself a call with string arguments does not hide the name
        self.assertEqual([("x.qm", 1, "call_object_method", "className")],
                         self.check("auto r = call_object_method(get(\"a\"), \"className\");\n"))
        # the name on the next line of the same statement
        self.assertEqual([("x.qm", 1, "call_object_method", "className")],
                         self.check("auto r = call_object_method(h,\n    \"className\");\n"))
        # other methods are not the three, in a comment or after the statement ends the call is not one
        self.assertEqual([], self.check("auto r = call_object_method(handler, \"getMaxMessageSize\");\n"
                                        "string n = \"uniqueHash\";\n# call_object_method(h, \"className\");\n"))

    def test_the_functions_are_used(self):
        text = "".join(p.read_text(encoding="utf-8") for p in sources())
        for fn in ("get_object_unique_hash(", "get_class_name(", "has_callable_method("):
            self.assertIn(fn, text)


if __name__ == "__main__":
    unittest.main()
