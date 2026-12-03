#!/usr/bin/env python3
"""The delivery callback of a WebSocket client poll operation is read once before it is called (issue #8041).

clearCallbacks(), which stopAsyncIo() runs on the disconnecting thread, sets the on_poll_complete member of a poll
operation to NOTHING while an I/O worker can be delivering received frames.  A dispatch site that tests the member and
then reads it again to call it can find NOTHING at the second read: the call raises REFERENCE-CALL-ERROR in the worker
and the message is lost.  Every site in qlib/WebSocketClient.qm reads the member into a local once and calls the local.

This test checks that no site calls the member itself (on_poll_complete()) and that every site that tests it in a
condition does not call it afterwards.  The race window is between two reads of one expression, which no test of the
module's behavior can hit.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
SOURCE = ROOT / "qlib" / "WebSocketClient.qm"


def source_lines():
    return SOURCE.read_text(encoding="utf-8").splitlines()


def code_of(line):
    """The code of a line: without its comment (a # outside a string is a comment in these sources)."""
    return line.split("#", 1)[0]


class WebSocketCallbackReadOnceTest(unittest.TestCase):
    def test_no_site_calls_the_member(self):
        offenders = [
            "%d: %s" % (n, line.strip())
            for n, line in enumerate(source_lines(), 1)
            if re.search(r"(?<![\w.])on_poll_complete\s*\(\s*\)", code_of(line))
        ]
        self.assertEqual([], offenders, "a call of the member on_poll_complete itself: read it into a local first "
                         "(clearCallbacks() clears it from another thread, qore#8041)")

    def test_no_site_tests_the_member_in_a_condition(self):
        """A test of the member in a condition (if (... on_poll_complete ...)) is followed by a second read."""
        offenders = [
            "%d: %s" % (n, line.strip())
            for n, line in enumerate(source_lines(), 1)
            if re.search(r"\bif\s*\(.*(?<![\w.])on_poll_complete\b", code_of(line))
        ]
        self.assertEqual([], offenders, "a condition that tests the member on_poll_complete: read it into a local "
                         "and test the local (qore#8041)")

    def test_the_sites_read_the_member_once(self):
        """Every read of the member for a call is an assignment to a local code variable, and the local is called."""
        lines = source_lines()
        reads = [n for n, line in enumerate(lines)
                 if re.search(r"\*code\s+\w+\s*=\s*on_poll_complete\s*;", code_of(line))]
        self.assertGreaterEqual(len(reads), 5, "the five dispatch sites read the callback into a local")
        for n in reads:
            m = re.search(r"\*code\s+(\w+)\s*=", lines[n])
            local = m.group(1)
            window = "\n".join(code_of(l) for l in lines[n + 1:n + 4])
            self.assertRegex(window, r"if\s*\(\s*%s\s*\)" % local, "line %d: the local is tested" % (n + 1))
            self.assertRegex(window, r"\b%s\s*\(\s*\)" % local, "line %d: the local is called" % (n + 1))


if __name__ == "__main__":
    unittest.main()
