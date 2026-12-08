#!/usr/bin/env python3
"""The protocol of a parsed URL is given in a message of a user module only through get_masked_url_scheme() (#8912).

parse_url() returns the text before the first "://" of a URL as its protocol, so for a string without a scheme that
has a "://" later (in its path or its query) the protocol can hold the user information of the URL and so its
password.  A module that gives the protocol in an exception, an error or a log line gives it through
get_masked_url_scheme(), which returns it only if it is a valid scheme (the check of the builtin clients).

This test scans the user modules in qlib/ for a message statement (throw, raiseError(), sprintf(), a log call) that
gives the protocol of a parse_url() result as an argument without get_masked_url_scheme(): a variable assigned from
parse_url() in the same file, or a parse_url() call itself.  A protocol that a module checked against a fixed list of
schemes before it gives it is listed in ALLOWED with the reason.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# a statement that gives text to a message: an exception, an error or a log line (a formatted string assigned to a
# variable is a URL being built more often than a message, so a statement that only calls sprintf() is not scanned)
MESSAGE = re.compile(r"\bthrow\b|\b(?:raiseError|printf|log|logInfo|logError|logWarn|logDebug|logTrace|error|warning|"
                     r"warn|info|debug|trace|fatal)\s*\(")
# a variable assigned from parse_url(): a declaration or an assignment
PARSED = re.compile(r"(?:^|[\s(,;])(\w+)\s*=\s*parse_url\s*\(")
# the member of AbstractConnection with the parsed URL of a connection (from parseUrl(), which calls parse_url() for
# the connections that do not parse their URL in another way); it is scanned in every file
MEMBERS = ("urlh",)
# a protocol given as an argument: preceded by '(' or ',' and followed by ',' or ')' (after an optional case
# conversion), so that a comparison, a test or a "??" default is not an argument
ARG = r"[(,]\s*(%s)\s*(?:\.\s*(?:lwr|upr)\s*\(\s*\)\s*)?(?=[,)])"

# (file relative to qlib/, variable): the reason the protocol in a message cannot hold user information
ALLOWED = {
}


def code_lines(text):
    """The code of each line, without comments and with the text of string literals removed ("protocol" is kept, as
    a hash key), so that neither a comment nor a format string can match.  A '#' outside a string starts a comment
    to the end of the line; a block comment ends with "*/".  A string does not continue past the end of a line here,
    so that a quote in a regular expression cannot hide the lines after it."""
    out = []
    in_block = False
    for line in text.splitlines():
        code = []
        i = 0
        n = len(line)
        while i < n:
            if in_block:
                end = line.find("*/", i)
                if end < 0:
                    i = n
                    break
                in_block = False
                i = end + 2
                continue
            c = line[i]
            if c == "#":
                break
            if c == "/" and line.startswith("/*", i):
                in_block = True
                i += 2
                continue
            if c in "\"'":
                j = i + 1
                while j < n and line[j] != c:
                    j += 2 if line[j] == "\\" else 1
                literal = line[i + 1:j]
                code.append('"protocol"' if literal == "protocol" else '""')
                i = j + 1
                continue
            code.append(c)
            i += 1
        out.append("".join(code))
    return out


def statements(lines):
    """Yields (line number, statement code) for each statement: the code lines up to a ';', '{' or '}'."""
    start = None
    buf = []
    for n, line in enumerate(lines, 1):
        code = line.strip()
        if not code:
            continue
        if start is None:
            start = n
        buf.append(code)
        if code.endswith((";", "{", "}")):
            yield start, " ".join(buf)
            start = None
            buf = []
    if buf:
        yield start, " ".join(buf)


def offenders_in(rel, text):
    lines = code_lines(text)
    names = set(MEMBERS)
    for line in lines:
        for m in PARSED.finditer(line):
            names.add(m.group(1))
    exprs = [r"parse_url\s*\([^;]*?\)\s*(?:\.\s*protocol\b|\{\s*\"protocol\"\s*\})"]
    for name in sorted(names):
        if (rel, name) in ALLOWED:
            continue
        exprs.append(r"\b%s\s*(?:\.\s*protocol\b|\{\s*\"protocol\"\s*\})" % re.escape(name))
    found = []
    for n, stmt in statements(lines):
        if not MESSAGE.search(stmt):
            continue
        for expr in exprs:
            for m in re.finditer(ARG % expr, stmt):
                # the protocol given through get_masked_url_scheme() is the argument of that call
                if re.search(r"get_masked_url_scheme\s*\(\s*$", stmt[:m.start(1)]):
                    continue
                found.append("%s:%d: %s" % (rel, n, m.group(1)))
    return found


class UrlSchemeInMessagesTest(unittest.TestCase):
    def test_scan_finds_a_protocol_argument(self):
        """The scan finds the shapes that it is for, and passes the ones that cannot give the user information."""
        bad = (
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", sprintf("scheme %y unknown", uh.protocol);\n'
            'raiseError("scheme %y in %y", uh.protocol.lwr(),\n'
            '    get_masked_url(url));\n'
            'log(LoggerLevel::INFO, "%s", parse_url(url).protocol);\n'
            'throw "X", sprintf("%y", uh{"protocol"});\n'
            'throw "X", sprintf("%y", uh{"host"});\n'
            'throw "X", sprintf("%y %y", name, urlh.protocol);\n'
            'error("%y", uh.protocol); /* a comment\n'
            ' that ends here */\n'
        )
        self.assertEqual(["t.qm:2: uh.protocol", "t.qm:3: uh.protocol", "t.qm:5: parse_url(url).protocol",
                          't.qm:6: uh{"protocol"}', "t.qm:8: urlh.protocol",
                          "t.qm:9: uh.protocol"], offenders_in("t.qm", bad))
        good = (
            'hash<UrlInfo> uh = parse_url(url);\n'
            'throw "X", sprintf("scheme %y unknown", get_masked_url_scheme(uh.protocol));\n'
            'if (uh.protocol == "http") { x(); }\n'
            'string u = sprintf("%s://%s", uh.protocol ?? "https", uh.host);\n'
            '# throw "X", sprintf("%y", uh.protocol);\n'
            'throw "X", sprintf("uh.protocol %y", get_masked_url(url));\n'
            '/** @code{.py}\n'
            'throw "X", sprintf("%y", uh.protocol);\n'
            '    @endcode\n'
            '*/\n'
            'string mime = "*/*"; if (x =~ /"/) { y(); }\n'
            'throw "X", sprintf("%y", get_masked_url_scheme(urlh.protocol));\n'
        )
        self.assertEqual([], offenders_in("t.qm", good))

    def test_qlib_messages(self):
        files = sorted(p for p in QLIB.rglob("*") if p.suffix in (".qm", ".qc") and p.is_file())
        self.assertGreater(len(files), 100, "the user modules are found")
        found = []
        for path in files:
            text = path.read_text(encoding="utf-8", errors="replace")
            if "parse_url" not in text:
                continue
            found += offenders_in(path.relative_to(QLIB).as_posix(), text)
        self.assertEqual([], found, "the protocol of a parsed URL is given in a message without "
                         "get_masked_url_scheme(): it can hold the password of a URL without a scheme (qore#8912)")

    def test_allowed_entries_exist(self):
        for (rel, name), reason in ALLOWED.items():
            path = QLIB / rel
            self.assertTrue(path.is_file(), rel)
            self.assertRegex(path.read_text(encoding="utf-8"), r"\b%s\s*=\s*parse_url\s*\(" % re.escape(name),
                             "%s: %s" % (rel, reason))


if __name__ == "__main__":
    unittest.main()
