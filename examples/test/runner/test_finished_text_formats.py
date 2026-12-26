#!/usr/bin/env python3
"""Check that qlib gives no finished text as a format.

A function that takes a format, such as error() of a logger, also formats when no argument follows.  A text that has
been formatted already, or that comes from elsewhere, is given with "%s" or as an argument: a percent sign in it is
otherwise read as a format code.

Copyright 2026 Qore Technologies, s.r.o.

SPDX-License-Identifier: MIT
"""

import os
import re
import unittest
from pathlib import Path

QORE_ROOT = Path(os.environ.get("QORE_SOURCE_DIR", Path(__file__).resolve().parents[3]))

# the functions with a format, and the position of the format in their arguments
FORMAT_CALLS = re.compile(
    r"(?<![\w$])(?:"
    r"(?P<first>(?:LoggerWrapper::|logger\.)(?:trace|debug|detail|info|warn|error|fatal)"
    r"|(?<!\.)(?:log(?:Debug|Detail|Info|Warn|Error|Trace)|printfImpl|error|make(?:200|400|500|501)))"
    r"|(?P<second>(?:LoggerWrapper::|logger\.|(?<!\.))(?:log|logArgs)|(?<!\.)error2)"
    r")\("
)

FORMATTED = re.compile(r"v?sprintf\(")
STRING = re.compile(r'"(?:[^"\\]|\\.)*"|\'[^\']*\'')


def strip_comments(text):
    """Return the text with its comments blanked, and with the same positions."""
    out = []
    pos = 0
    for match in re.finditer(r'"(?:[^"\\]|\\.)*"|\'[^\']*\'|/\*.*?\*/|#[^\n]*', text, re.S):
        out.append(text[pos:match.start()])
        token = match.group()
        out.append(token if token[0] in "\"'" else re.sub(r"[^\n]", " ", token))
        pos = match.end()
    out.append(text[pos:])
    return "".join(out)


def call_arguments(text, start):
    """Return the arguments of the call whose first argument begins at the position."""
    args = []
    depth = 0
    begin = pos = start
    while pos < len(text):
        match = STRING.match(text, pos)
        if match:
            pos = match.end()
            continue
        char = text[pos]
        if char in "([{":
            depth += 1
        elif char in ")]}":
            if not depth:
                last = text[begin:pos].strip()
                return args + ([last] if last else [])
            depth -= 1
        elif char == "," and not depth:
            args.append(text[begin:pos].strip())
            begin = pos + 1
        pos += 1
    return args


def is_finished(arg):
    """Return True if the format is a text made at run time."""
    match = FORMATTED.match(arg)
    if match and len(call_arguments(arg, match.end())) and arg.endswith(")"):
        return True
    # a literal with something appended, or the description of an exception
    rest = STRING.sub("", arg)
    return bool(re.search(r"\+\s*[\w$]", rest)) or bool(re.fullmatch(r"(?:\w+|\$1)\.(?:desc|err)", arg))


def find_problems(text):
    """Return the line numbers of the calls that give a finished text as a format."""
    code = strip_comments(text)
    problems = []
    for match in FORMAT_CALLS.finditer(code):
        args = call_arguments(code, match.end())
        # some classes have a log() of their own whose first argument is the format
        index = 0 if match.group("first") or (args and STRING.match(args[0]) and "logArgs" not in match.group()) else 1
        if len(args) == index + 1 and is_finished(args[index]):
            problems.append(code.count("\n", 0, match.start()) + 1)
    return problems


class FinishedTextFormatTest(unittest.TestCase):
    """The check itself, and qlib."""

    def test_check(self):
        bad = (
            'LoggerWrapper::error(sprintf("a %s", b));',
            'LoggerWrapper::error(sprintf("a %s",\n    log_get_masked_exception_desc(ex)));',
            'logger.debug(vsprintf(fmt, argv));',
            'logger.logArgs("INFO", sprintf("a %s", b));',
            'log(1, "failed: " + validation);',
            'log(2, sprintf("a %y", uri));',
            'error2(ex.err, ex.desc);',
            'printfImpl("  "+formatBreakpoint(b));',
        )
        for text in bad:
            self.assertEqual([1], find_problems(text), text)
        good = (
            'LoggerWrapper::error("a %s", b);',
            'LoggerWrapper::error("%s", sprintf("a %s", b));',
            'logger.logArgs("INFO", "a %s", (b, c));',
            'log(1, "failed: %s", validation);',
            'error2(ex.err, "%s", ex.desc);',
            'error("a literal " "in two parts");',
            '# LoggerWrapper::error(sprintf("a %s", b));',
            '/** logger.error(sprintf("a %s", b)); */',
            'logArgs(LoggerLevel::INFO, "Pop3Client: " + msg, argv);',
            'printfImpl("%s: %s", tc.error(sprintf("%y", arg)), text);',
            'log("reference data: %s", (foldl $1 + ", " + $2, l));',
        )
        for text in good:
            self.assertEqual([], find_problems(text), text)

    def test_qlib(self):
        problems = []
        files = [path for path in sorted((QORE_ROOT / "qlib").rglob("*")) if path.suffix in (".qm", ".qc")]
        self.assertGreater(len(files), 500)
        for path in files:
            for line in find_problems(path.read_text(encoding="utf-8", errors="replace")):
                problems.append(f"{path.relative_to(QORE_ROOT)}:{line}")
        self.assertEqual([], problems, "a finished text is given as a format; use \"%s\" or arguments")


if __name__ == "__main__":
    unittest.main()
