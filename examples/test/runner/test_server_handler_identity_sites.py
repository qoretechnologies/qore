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
Socket, a listener or a connection of the server's own classes are listed in SAFE_SITES by their lines, as a handler's class
cannot reach them.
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

CALL_RE = re.compile(r"((?:[\w.$\{\}\[\]]|\([^()]*\))+)\s*\.\s*(uniqueHash|className|hasCallableMethod)\s*\(")

#! The calls of the three pseudo-methods that the server modules still make, on the server's own sockets, listeners
#! and connections, which a handler's class cannot reach: (source, the text of the line with white space collapsed)
#! -> the number of calls on that line.  A call is allowed by the line that it is on, not by the name of its
#! receiver: a handler that an edit keeps in a variable named like a socket (s, sock, listener, ...) changes the text
#! of its line, which is then not in this table, and fails.  A new call on a socket is added here with the line
#! (after a check that its receiver is a Socket, a listener or a connection of the server's own classes).
SAFE_SITES = {
    ('qlib/HttpServer.qm',
     ': s.uniqueHash();'): 1,
    ('qlib/HttpServer.qm',
     '? s.uniqueHash() + " " + header_info.session_id'): 1,
    ('qlib/HttpServer.qm',
     'if (!listeners{lid} || listeners{lid}.uniqueHash() != l.uniqueHash()) {'): 2,
    ('qlib/HttpServer.qm',
     'listenerStoppedIntern(string(l.getID()), l.uniqueHash(), l.getAddress(), l.getName());'): 1,
    ('qlib/HttpServer.qm',
     'log(LoggerLevel::DEBUG, " ", sock.uniqueHash());'): 2,
    ('qlib/HttpServer.qm',
     'log(LoggerLevel::DEBUG, " ", sock.uniqueHash(), code, reason);'): 1,
    ('qlib/HttpServer.qm',
     'log(LoggerLevel::ERROR, " ", sock.uniqueHash(), ex.err, ex.desc);'): 1,
    ('qlib/HttpServer.qm',
     'phi.attempt = asyncIo.reservePersistentSessionAttempt(s.uniqueHash(), handler);'): 1,
    ('qlib/HttpServer.qm',
     'sock_key = s.uniqueHash();'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     '" " + sock.uniqueHash(), ex);'): 2,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     '" ": http_listener ? http_listener.uniqueHash() : NOTHING,'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     '@assert(dispatch_uh == dispatch_sock.uniqueHash());'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     '@assert(uh == sock.uniqueHash());'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'HttpAsyncSocketIoController::checkPersistentQueueKey(key, dispatch_sock.uniqueHash());'): 2,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'closeListenerConnections(listener.uniqueHash());'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'endH3Operation(cinfo.sock.uniqueHash());'): 3,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'if (li && li.uniqueHash() == conn_listener_hash) {'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'lingeringClose(sock.uniqueHash(), sock, listener, cx, target, sock.isSecure());'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'listener.uniqueHash() + " " + session_id);'): 2,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'logShutdownException(" " + lsock.uniqueHash(), ex);'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'logShutdownException(" " + sock.uniqueHash(), ex);'): 2,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'refuseHttp3RequestOfDeletedTarget(uh, new_cinfo, listener.uniqueHash(), session_id, stream_id,'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'remove removed_listeners{http_listener ? http_listener.uniqueHash() : lhash};'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'removeListenerIntern(listener.uniqueHash(), listener);'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'return resolveListenerHashUnlocked(listener.uniqueHash(), \\lhash);'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'stopAccepting(listener.uniqueHash());'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'string base_uh = listener.uniqueHash();'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'string http_listener_hash = http_listener.uniqueHash();'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'string lh = listener.uniqueHash();'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'string lhash = listener.uniqueHash();'): 3,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'string lkey = cinfo.sock.uniqueHash();'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'string uh = sock.uniqueHash();'): 5,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'waitListenerDispatches(listener.uniqueHash());'): 1,
    ('qlib/HttpServerAsyncIo/HttpAsyncSocketIoController.qc',
     'wakeSocketIfPresent(sock, sock.uniqueHash(), " ");'): 2,
}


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


def unsafe_calls(rel, code):
    """Returns (source, line number, receiver, method) of the calls in the stripped code of \a rel that SAFE_SITES
    does not allow."""
    lines = code.split("\n")
    seen = {}
    bad = []
    for m in CALL_RE.finditer(code):
        ln = code.count("\n", 0, m.start())
        key = (rel, " ".join(lines[ln].split()))
        seen[key] = seen.get(key, 0) + 1
        if seen[key] > SAFE_SITES.get(key, 0):
            bad.append((rel, ln + 1, m.group(1), m.group(2)))
    return bad


class ServerHandlerIdentitySites(unittest.TestCase):
    def test_sources_exist(self):
        for p in sources():
            self.assertTrue(p.is_file(), str(p))

    def test_no_pseudo_method_call_on_a_handler(self):
        strip_code = load_strip_code()
        found = []
        for p in sources():
            code, _ = strip_code(p.read_text(encoding="utf-8"))
            found.extend(unsafe_calls(str(p.relative_to(ROOT)), code))
        self.assertEqual([], found, "a handler's own method runs at a place of the server's bookkeeping; use "
                         "get_object_unique_hash(), get_class_name() or has_callable_method()")

    def test_every_allowed_site_is_still_there(self):
        # an entry of SAFE_SITES that no call uses is stale: it would allow a handler call on that line later
        strip_code = load_strip_code()
        used = {}
        for p in sources():
            rel = str(p.relative_to(ROOT))
            code, _ = strip_code(p.read_text(encoding="utf-8"))
            lines = code.split("\n")
            for m in CALL_RE.finditer(code):
                key = (rel, " ".join(lines[code.count("\n", 0, m.start())].split()))
                used[key] = used.get(key, 0) + 1
        self.assertEqual({}, {k: v for k, v in SAFE_SITES.items() if used.get(k, 0) != v})

    def test_the_check_finds_a_call(self):
        # the check finds what it forbids, so that an edit of CALL_RE or SAFE_SITES cannot leave it blind
        strip_code = load_strip_code()
        code, _ = strip_code("string a = handler.uniqueHash();\n# h.className()\nstring b = \"h.className()\";\n"
                             "bool c = self.hasCallableMethod(\"x\");\n")
        self.assertEqual([("x.qm", 1, "handler", "uniqueHash"), ("x.qm", 4, "self", "hasCallableMethod")],
                         unsafe_calls("x.qm", code))
        # a receiver that is the result of a call is a handler too
        code, _ = strip_code("string a = get_handler().className();\nstring b = lookup(path, 1).uniqueHash();\n")
        self.assertEqual([("x.qm", 1, "get_handler()", "className"), ("x.qm", 2, "lookup(path, 1)", "uniqueHash")],
                         unsafe_calls("x.qm", code))

    def test_a_handler_in_a_variable_named_like_a_socket_fails(self):
        # the receivers' names allow nothing: a handler held in "s", "sock" or "listener" is found (qore#9099 N1)
        strip_code = load_strip_code()
        for name in ("s", "sock", "listener", "l", "http_listener"):
            code, _ = strip_code("AbstractHttpRequestHandler %s = get_handler();\nstring k = %s.uniqueHash();\n"
                                 % (name, name))
            self.assertEqual([("x.qm", 2, name, "uniqueHash")], unsafe_calls("x.qm", code), name)

    def test_the_functions_are_used(self):
        text = "".join(p.read_text(encoding="utf-8") for p in sources())
        for fn in ("get_object_unique_hash(", "get_class_name(", "has_callable_method("):
            self.assertIn(fn, text)


if __name__ == "__main__":
    unittest.main()
