#!/usr/bin/env python3
"""The library modules key their tables of objects by the engine's identity (qore#9517, qore#9539).

An observer, a data type and a server-sent event connection is an object of a class that other code writes: such a
class can declare uniqueHash() (a method of the class wins over the pseudo-method of the same name), so a table keyed
by obj.uniqueHash() can be made to replace, remove or match another object's entry.  These modules therefore use
get_object_unique_hash(), which never calls a method of the object: also for the proofs of HttpClientIo, the cookie jar
of a connection manager, the type and schema caches of Swagger, OpenApi3, RestSchemaValidator and ProviderIndex, the
register of lent datasources of SqlUtil, the owner keys of the asynchronous operations of the client modules, and the
connection and listener tables of HttpServer, HttpServerAsyncIo and AsyncSocketIo (qore#9539).

This test fails on a call of uniqueHash() in the sources of these modules, except the calls listed in ALLOWED, whose
value names an object in a message and keys nothing.  Comments and the contents of strings are not code and are
skipped.

The methods of HttpServer that its listeners call are public, as the listeners are objects of another class, and they
take the listener as a parameter: anyone can make an HttpListener with the ID of a listener of a server.  This test
therefore also fails on a method of the class HttpServer that is not private, takes an HttpListener and does not check
that it is a listener of the server by its identity (isOwnListener()), except the methods listed in
UNCHECKED_LISTENER_METHODS, which change no state of the server for the listener (qore#9539).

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
               "ProviderIndex", "HttpServerAsyncIo", "AsyncSocketIo"]

#! the module files whose sources are checked, relative to qlib
MODULE_FILES = ["Swagger.qm", "OpenApi3.qm", "RestSchemaValidator.qm", "RestClientIo.qm", "QoreLlmTypes.qm",
                "Qorize.qm", "SqlUtil/SqlUtil.qm", "HttpServer.qm"]

#! the methods of HttpServer that take an HttpListener and need not check its identity: method -> why
UNCHECKED_LISTENER_METHODS = {
    # the listener is used only to log the error with it
    "sendHttpError": "logs with the listener only",
    # returns the value of an error response; the listener is not used
    "buildAsyncErrorResponse": "builds a response value only",
}

#! a method of a class (4-space indentation) up to its opening brace: (modifiers and return type, name, parameters)
METHOD_RE = re.compile(r"^    ((?:[\w$:<>*,]+[ \t]+)*)(\w+)\(([^{;]*?)\)\s*(?:\[[^\]]*\]\s*)?\{", re.M)

#! a parameter of the type HttpListener (or *HttpListener): its name
LISTENER_PARAM_RE = re.compile(r"(?<![\w:])\*?(?:HttpServer::)?HttpListener\s+(\w+)")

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


def http_server_class(text):
    """returns the code of the class HttpServer in HttpServer.qm (from its declaration to the closing brace)"""
    start = text.index("\npublic class HttpServer inherits ")
    end = text.index("\n}\n", start)
    return text[start:end]


def unchecked_listener_methods(code):
    """returns the methods of the given class code that are not private, take an HttpListener and do not call
    isOwnListener() with it: (name, parameter)"""
    out = []
    for m in METHOD_RE.finditer(code):
        mods, name, params = m.group(1), m.group(2), m.group(3)
        if "private" in mods.split() or "private:internal" in mods.split():
            continue
        for param in LISTENER_PARAM_RE.findall(params):
            # the body: up to the closing brace of the method at the same indentation
            body_end = code.find("\n    }", m.end())
            body = code[m.end():body_end if body_end >= 0 else len(code)]
            if not re.search(r"\bisOwnListener\(\s*%s\s*\)" % re.escape(param), body):
                out.append((name, param))
    return out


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

    def test_http_server_listener_methods_check_identity(self):
        strip_code = load_strip_code()
        code, _ = strip_code((QLIB / "HttpServer.qm").read_text(encoding="utf-8"))
        found = [n for n, _ in unchecked_listener_methods(http_server_class(code))
                 if n not in UNCHECKED_LISTENER_METHODS]
        self.assertEqual([], found, "public methods of HttpServer that act for an HttpListener given by the caller "
                         "without checking that it is a listener of the server (isOwnListener())")

    def test_http_server_listener_methods_found(self):
        """the check sees the methods that the listeners call, and each entry of UNCHECKED_LISTENER_METHODS is one"""
        strip_code = load_strip_code()
        code, _ = strip_code((QLIB / "HttpServer.qm").read_text(encoding="utf-8"))
        cls = http_server_class(code)
        names = {m.group(2) for m in METHOD_RE.finditer(cls) if LISTENER_PARAM_RE.search(m.group(3))}
        for n in ("listenerStopped", "stopListenerAccepting", "removeAsyncListener", "startControllerStop",
                  "returnConnectionToAsyncIo", "closeConnectionAfterResponse"):
            self.assertIn(n, names)
        for n in UNCHECKED_LISTENER_METHODS:
            self.assertIn(n, names)
            self.assertIn((n, "listener"), unchecked_listener_methods(cls))

    def test_detects_an_unchecked_listener_method(self):
        code = ("    listenerStopped(HttpListener l) {\n        listenerStoppedIntern(l.getID());\n    }\n"
                "    stopListenerAccepting(HttpListener l) {\n        if (!isOwnListener(l)) {\n            return;\n"
                "        }\n    }\n"
                "    private:internal foo(HttpListener l) {\n    }\n"
                "    closeConnectionAfterResponse(Socket sock, hash<auto> cx,\n            *HttpListener listener) {\n"
                "        if (isOwnListener(sock)) {\n        }\n    }\n")
        self.assertEqual([("listenerStopped", "l"), ("closeConnectionAfterResponse", "listener")],
                         unchecked_listener_methods(code))
        # an HttpListenerOptionInfo parameter is no listener
        self.assertEqual([], unchecked_listener_methods("    f(hash<HttpListenerOptionInfo> opts) {\n    }\n"))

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
