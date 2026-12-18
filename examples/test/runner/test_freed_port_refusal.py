#!/usr/bin/env python3
"""Keep parallel tests from relying on a port staying free after release (qore#9166).

For a refused connection keep a RefusedTcpPort (or its UDP counterpart) alive
through the request. For shutdown check the listener state directly. Another
test can already own the old port when the next connection starts.

This is a source check for common fixture idioms, not a data flow analysis.
It sees literal ephemeral binds followed immediately by saving the port and
closing the same socket, calls to get_free_port(), and direct refusal probes
following a listener stop. It cannot follow aliases, wrappers or generated code.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from collections import Counter
from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_qunit_assert_results import ROOT, SOURCE_SUFFIXES, code_mask


FREE = re.compile(r"\bget_free_port\s*\(")
BIND = re.compile(
    r"""\b(?P<sock>\w+)\s*\.\s*(?:bind\s*\(\s*["'][^"'\n]*:0["']"""
    r"""|bindINET\s*\(\s*[^,;]+,\s*(?:0|["']0["'])(?=\s*[,)]))"""
)
PROBE = re.compile(
    r"""\bassert(?:Throws|Regex|Eq)\s*\(\s*["'](?:SOCKET-CONNECT-ERROR|refused|NOT-SERVED)["']\s*,"""
)
# Require a stop in the last three statements of this block. A deferred
# on_exit stop does not release a port before the assertion.
STOP = re.compile(r"(?:^|;)\s*\w+\.(?:stop|stopListenerID|removeListener(?:ID)?)"
                  r"\s*\([^;{}]*\)\s*;")
# Assertions on an error recorded before shutdown do not probe the port.
CALL = re.compile(
    r"(?:(?:\w+::)?(?:get|notServed|connectResult)\s*\(\s*"
    r"|\\\w+\.connect(?:SSL)?\s*\(\s*\)\s*,\s*\(\s*(?:\+\s*)?)"
    r"(?:(?P<owner>\w+)\s*\.\s*ports?\b|port\b)"
)

# Existing uses only. Count by file and idiom so another use in the same file fails.
BASELINE = {
    # These three calls exercise the function itself and its domain restrictions.
    ("examples/test/qore/functions/user-functional-domains/util-domains/Q6954UtilHelper.qm", "get_free_port"): 3,
    # Tests a bind failure on a specific port, with retries, not connection refusal.
    ("examples/test/qlib/HttpServer/HttpServerH3BindFailure.qtest", "bind-read-close"): 1,
}


def findings(text):
    """Yield the line and the idiom, never the source of the test."""
    # Avoid building a mask for the thousands of unrelated sources.
    possible_bind = "getSocketInfo" in text and "bind" in text and "close" in text
    if not possible_bind and "get_free_port" not in text and not PROBE.search(text):
        return
    mask = code_mask(text)
    code = "".join(c if keep else " " for c, keep in zip(text, mask))
    for match in FREE.finditer(code):
        yield text.count("\n", 0, match.start()) + 1, "get_free_port"
    for match in BIND.finditer(text):
        if not mask[match.start()]:
            continue
        sock = re.escape(match["sock"])
        if re.match(r"[^;{}]*\)\s*;\s*(?:\w+\s+)?\w+\s*=\s*" + sock
                    + r"\s*\.\s*getSocketInfo\s*\(\s*\)\s*\.\s*port\s*;\s*"
                    + sock + r"\s*\.\s*close\s*\(\s*\)\s*;", code[match.end():]):
            yield text.count("\n", 0, match.start()) + 1, "bind-read-close"
    for match in PROBE.finditer(text):
        if not mask[match.start()]:
            continue
        call = CALL.match(code[match.end():].lstrip())
        if not call:
            continue
        block = re.split(r"[{}]", code[:match.start()])[-1]
        recent = block.rsplit(";", 4)[-4:]
        if not STOP.search(";".join(recent)):
            continue
        if call["owner"] and re.search(r"\bRefused(?:Tcp|Udp|TcpQuic)Port\s+" + call["owner"] + r"\b", block):
            continue
        yield text.count("\n", 0, match.start()) + 1, "post-stop refusal"


def sources():
    for directory in [ROOT / "examples/test", *sorted((ROOT / "modules").glob("*/test"))]:
        for path in directory.rglob("*"):
            if path.suffix in SOURCE_SUFFIXES and path.is_file():
                yield path


def check(files, baseline):
    remaining = Counter(baseline)
    errors = []
    for path, text in files:
        for line, kind in findings(text):
            key = path, kind
            if remaining[key]:
                remaining[key] -= 1
            else:
                errors.append(f"{path}:{line}: {kind}: hold a RefusedTcpPort or RefusedUdpPort through the request "
                              "or check listener state instead of probing a released port (qore#9166)")
    for (path, kind), count in remaining.items():
        if count:
            errors.append(f"{path}: remove {count} stale {kind} entries from BASELINE")
    return errors


class FreedPortTest(unittest.TestCase):
    def test_no_new_released_ports(self):
        files = ((path.relative_to(ROOT).as_posix(), path.read_text(errors="replace")) for path in sources())
        errors = check(files, BASELINE)
        self.assertFalse(errors, "\n".join(errors))

    def test_free_port(self):
        for call in ("get_free_port()", "Util::get_free_port ( )"):
            self.assertEqual([(2, "get_free_port")], list(findings("\nint port = " + call + ";")))

    def test_ephemeral_socket(self):
        for bind in ('bind("127.0.0.1:0")', "bindINET('localhost', '0', True)", 'bindINET("127.0.0.1", 0)'):
            text = f"Socket s();\ns.{bind}; # save the port\nint port = s.getSocketInfo().port;\ns.close();"
            self.assertEqual([(2, "bind-read-close")], list(findings(text)))
            for safe in ("other.close();", "on_exit s.close();", "s.listen(); s.close();", ""):
                self.assertEqual([], list(findings(text.replace("s.close();", safe))))
            self.assertEqual([], list(findings(text.replace("s.getSocketInfo", "other.getSocketInfo"))))

    def test_delayed_cleanup(self):
        text = """
            Socket s();
            s.bind("127.0.0.1:0");
            int port = s.getSocketInfo().port;
            assertTrue(s.isOpen());
            s.close();
        """
        self.assertEqual([], list(findings(text)))

    def test_fixed_port(self):
        for bind in ('bind("127.0.0.1:8080")', 'bindINET("127.0.0.1", 0 + offset)'):
            text = f"s.{bind}; port = s.getSocketInfo().port; s.close();"
            self.assertEqual([], list(findings(text)))

    def test_shutdown(self):
        for probe in ('assertRegex("SOCKET-CONNECT-ERROR", get(s.ports[0]));',
                      'assertEq("refused", Test::connectResult(port));',
                      'assertEq("NOT-SERVED", notServed(s.port));',
                      r'assertThrows("SOCKET-CONNECT-ERROR", \c.connect(), ("127.0.0.1:" + li.port, 5s));'):
            text = "srv.stopListenerID(id);\nassertFalse(srv.getListeners().hasKey(id));\n" + probe
            self.assertEqual([(3, "post-stop refusal")], list(findings(text)))
            self.assertEqual([], list(findings("on_exit " + text)))
            self.assertEqual([], list(findings("first() { srv.stop(); } second() { " + probe + " }")))

    def test_bare_port_needs_a_recent_stop(self):
        probe = 'assertEq("refused", connectResult(port));'
        self.assertEqual([(1, "post-stop refusal")], list(findings("srv.stop(); " + probe)))
        self.assertEqual([], list(findings("srv.stop(); one(); two(); three(); " + probe)))
        self.assertEqual([], list(findings(probe)))

    def test_held_or_observed(self):
        self.assertEqual([], list(findings(r'''
            RefusedTcpPort held();
            srv.stop();
            assertThrows("SOCKET-CONNECT-ERROR", \s.connect(), ("127.0.0.1:" + held.port, 5s));
            assertEq("SOCKET-CONNECT-ERROR", ex.err);
            assertFalse(listener.isOpen());
        ''')))

    def test_ignore_non_code(self):
        self.assertEqual([], list(findings(r'''
            # Util::get_free_port()
            /* s.bind("127.0.0.1:0"); port = s.getSocketInfo().port; s.close(); */
            # s.bind("127.0.0.1:0");
            s.bind("127.0.0.1:8080");
            port = s.getSocketInfo().port;
            s.close();
            string example = "get_free_port()";
            bool ok = text =~ /get_free_port()/;
            srv.stop();
            string msg = 'assertEq("refused", connectResult(port));';
            # assertEq("refused", connectResult(port));
            connectResult(port);
        ''')))

    def test_baseline(self):
        baseline = {("a.qm", "get_free_port"): 1}
        call = "get_free_port();\n"
        self.assertEqual([], check([("a.qm", call)], baseline))
        errors = check([("a.qm", call * 2), ("b.qtest", call)], baseline)
        self.assertEqual(2, len(errors))
        self.assertIn("a.qm:2:", errors[0])
        self.assertIn("b.qtest:1:", errors[1])
        self.assertIn("stale", check([], baseline)[0])


if __name__ == "__main__":
    unittest.main()
