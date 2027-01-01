"""Checks that the HTTP client closes a connection before it logs a message about it.

A logger can raise an error, so a message that is logged before the close can leave the connection open.  In
HttpClientIo connections are closed with a reason through closeRecorded() of the connection manager (or a method that
calls it), which closes first and logs then.  This test reads the sources and reports a call of recordClose() anywhere
else, a recordClose() that logs, and a message right before a close.
"""

import pathlib
import re
import unittest

REPO = pathlib.Path(__file__).resolve().parents[3]
SOURCES = sorted((REPO / "qlib" / "HttpClientIo").glob("*.q[cm]"))

# the methods that may call recordClose(): each closes the connection also if its logger raises an error
RECORDERS = {"closeRecorded", "releaseConnectionStateIntern", "handleConnectionError", "handleConnectionClosed"}

# the calls that close a connection
CLOSE = re.compile(r"(?:\btry \{ )?(?:(?:[\w.\[\]]+\.)?close\(\)|closeRecorded\w*\(|closeOutsidePool\(|"
                   r"closeEvictedConnections\(|closeTimedOutConnection\(|evictDeadConnections\(|heCloseLegs\()")
LOG = re.compile(r"(?:\w+\.)?log(?:Args|RecordedClose)?\(")
METHOD = re.compile(r"^    (?:[\w:<>*,]+ )*(\w+)\(")


def statements(text):
    """Yields (line number, method, statement) of the source; the statement has no comments and one line."""
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    method, current, start = None, "", 0
    for number, line in enumerate(text.split("\n"), 1):
        code = line.strip()
        if not code or code.startswith("#"):
            continue
        found = METHOD.match(line)
        if found and not code.endswith(";"):
            method = found.group(1)
        if not current:
            start = number
        current = (current + " " + code).strip()
        if code.endswith((";", "{", "}")):
            yield start, method, current
            current = ""


def problems(text):
    """Returns the places of a source that can log before a connection is closed."""
    rv = []
    previous = None
    for number, method, code in statements(text):
        if re.search(r"(?<!\w)recordClose\(", code) and method != "recordClose" and method not in RECORDERS:
            rv.append((number, "recordClose() is called in %s(): use closeRecorded()" % method))
        if method == "recordClose" and re.search(r"\blog\w*\(", code) and not code.endswith("{"):
            rv.append((number, "recordClose() logs"))
        if previous and LOG.match(previous) and CLOSE.match(code):
            rv.append((number, "a message is logged right before the close"))
        # the start of a block does not come between a message and the close
        if code != "try {":
            previous = code
    return rv


class HttpClientCloseLogTest(unittest.TestCase):
    def test_sources(self):
        self.assertTrue(SOURCES)
        found = ["%s:%d: %s" % (path.relative_to(REPO), number, text) for path in SOURCES
                 for number, text in problems(path.read_text(encoding="utf-8"))]
        self.assertEqual([], found)

    def test_recorders_exist(self):
        text = "\n".join(path.read_text(encoding="utf-8") for path in SOURCES)
        callers = {method for _, method, code in statements(text) if re.search(r"(?<!\w)recordClose\(", code)}
        self.assertEqual(RECORDERS | {"recordClose"}, callers)

    def test_detection(self):
        def method(*lines):
            return "\n".join(("class A {", "    private newPlace(HttpClientConnection conn) {")
                             + tuple("        " + line for line in lines) + ("    }", "}"))

        self.assertEqual(1, len(problems(method('recordClose(conn, "x");', "conn.close();"))))
        log = 'log(LoggerLevel::DEBUG, "x");'
        self.assertEqual(1, len(problems(method('log(LoggerLevel::DEBUG, "%d",', "    1);", "conn.close();"))))
        self.assertEqual(1, len(problems(method(log, "# why", "try {", "    conn.close();"))))
        self.assertEqual(1, len(problems(method(log, "evictDeadConnections(url);"))))
        self.assertEqual(1, len(problems(method(log, "try { h1conn.close(); } catch () {}"))))
        self.assertEqual([], problems(method('closeRecorded((conn,), "x");', log)))
        self.assertEqual([], problems(method('on_exit closeRecorded((conn,), "x");', log)))
        logs = "class A {\n    private hash<auto> recordClose(HttpClientConnection conn, string reason) {\n" \
            "        logRecordedClose(entry);\n    }\n}"
        self.assertEqual(1, len(problems(logs)))


if __name__ == "__main__":
    unittest.main()
