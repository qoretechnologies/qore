#!/usr/bin/env python3
"""The assert methods of QUnit return no value: a test never uses what one returns.

A QUnit assert method (assertTrue(), assertEq(), ...) records a failed assertion and returns nothing.  Code that uses
its result, such as

    if (!assertTrue(is_file(exe), "built the executable")) { continue; }

always takes the branch (the negation of no value is true), so the checks after it never run, and the test passes
without them: the qcc executable checks of two tests were skipped that way.  An assert method is called as a statement;
a test that needs the condition afterwards tests the condition itself:

    assertTrue(is_file(exe), "built the executable");
    if (!is_file(exe)) { continue; }

These tests fail when the code (not the strings or comments) of a test source or of a module in qlib uses the result
of a QUnit assert method: after '!', '&&', '||', '?', an assignment or comparison, 'return', or as an argument or a
condition.  A call as a statement, an element of a 'map' expression that discards its results, and methods of other
classes whose names begin with 'assert' are not concerned; the names of the assert methods are read from QUnit.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]

#: the QUnit module, which declares the assert methods
QUNIT = ROOT / "qlib/QUnit.qm"

#: the files of Qore code that are scanned
SOURCE_SUFFIXES = (".qtest", ".qm", ".qc", ".qi", ".ql", ".q", ".qr")


def assert_names(text):
    """The names of the assert methods that QUnit declares without a return type (that return no value)"""
    return sorted(set(re.findall(r"^\s+public\s+(assert[A-Za-z]+)\s*\(", text, re.M)))


def sources():
    """The test sources and the modules of qlib"""
    files = []
    for d in ("examples/test", "qlib"):
        files += [p for p in (ROOT / d).rglob("*") if p.suffix in SOURCE_SUFFIXES and p.is_file()]
    files += [p for p in (ROOT / "modules").glob("*/test/**/*") if p.suffix in SOURCE_SUFFIXES and p.is_file()]
    return sorted(files)


# the regular expression literals of Qore: (prefix, number of delimited parts, takes options, opening delimiters), as
# lib/scanner.lpp takes them after =~ (regex_googleplex): every form, a match also as m/.../
REGEX_FORMS = (("tr", 2, False, "/{"), ("s", 2, True, "/{"), ("x", 1, True, "/{"), ("m", 1, True, "/{"),
               ("", 1, True, "/"))
# after !~ (regex_negative_universe): a match only
NEGATIVE_REGEX_FORMS = (("m", 1, True, "/{"), ("", 1, True, "/"))
# after case (case_state): a match, as /.../ or m{...}, after spaces, tabs or carriage returns
CASE_REGEX_FORMS = (("m", 1, True, "{"), ("", 1, True, "/"))
REGEX_OPTIONS = "gimxsunU"


def regex_end(text, i, forms=REGEX_FORMS):
    """Returns the end of the regular expression literal that starts at i, or -1 if none starts there

    A literal is /.../, s/.../.../, tr/.../.../ or x/.../ (a part ends at an unescaped '/'), or m{...}, s{...}{...},
    tr{...}{...} or x{...} (a part ends at the brace that closes its opening brace, nested braces counted, escapes
    skipped), followed by its options
    """
    n = len(text)
    for prefix, parts, options, delimiters in forms:
        if not text.startswith(prefix, i):
            continue
        j = i + len(prefix)
        if j >= n or text[j] not in delimiters:
            continue
        if text[j] == "/":
            j += 1
            for _ in range(parts):
                while j < n and text[j] != "/":
                    j += 2 if text[j] == "\\" else 1
                if j >= n:
                    return -1
                j += 1
        else:
            for part in range(parts):
                if part:
                    while j < n and text[j].isspace():
                        j += 1
                    if j >= n or text[j] != "{":
                        return -1
                depth, j = 1, j + 1
                while j < n and depth:
                    if text[j] == "\\":
                        j += 2
                        continue
                    if text[j] == "{":
                        depth += 1
                    elif text[j] == "}":
                        depth -= 1
                    j += 1
                if depth:
                    return -1
        while options and j < n and text[j] in REGEX_OPTIONS:
            j += 1
        return min(j, n)
    return -1


def regex_operand(text, i):
    """Returns the start and the end of the regular expression literal that the operator at i takes, or None

    A literal follows =~ (any form), !~ (a match) and case (case /.../: or case m{...}:, with or without whitespace);
    its '#', quotes and comment delimiters are not code
    """
    space = " \t\r\n"
    if text.startswith("=~", i):
        j = i + 2
        forms = REGEX_FORMS
    elif text.startswith("!~", i):
        j = i + 2
        forms = NEGATIVE_REGEX_FORMS
    elif text.startswith("case", i) and not (i and (text[i - 1].isalnum() or text[i - 1] == "_")) \
            and not (i + 4 < len(text) and (text[i + 4].isalnum() or text[i + 4] == "_")):
        j = i + 4
        forms = CASE_REGEX_FORMS
        space = " \t\r"
    else:
        return None
    while j < len(text) and text[j] in space:
        j += 1
    end = regex_end(text, j, forms)
    return (j, end) if end >= 0 else None


def code_mask(text):
    """Returns a mask of the characters of Qore code: not string literals, not regular expression literals and not
    comments ('$#' is code)"""
    mask = bytearray(len(text))
    i, n, start = 0, len(text), 0

    def code(a, b):
        for k in range(a, b):
            mask[k] = 1

    while i < n:
        c = text[i]
        if c in "=!c":
            literal = regex_operand(text, i)
            if literal:
                code(start, literal[0])
                i = start = literal[1]
                continue
        if (c == "#" and not (i and text[i - 1] == "$")) or (c == "/" and text.startswith("/*", i)):
            code(start, i)
            if c == "#":
                end = text.find("\n", i)
                i = n if end < 0 else end
            else:
                end = text.find("*/", i + 2)
                i = n if end < 0 else end + 2
            start = i
            continue
        if c in "\"'":
            code(start, i)
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            i = start = min(j + 1, n)
            continue
        i += 1
    code(start, n)
    return mask


def used_results(text, names):
    """Returns the line numbers and the source lines of the calls of the assert methods whose result is used"""
    if not names:
        return []
    call = re.compile(r"(?<![\w.:])(?:(?:self|[A-Za-z_]\w*)\s*(?:\.|::)\s*)?\b(" + "|".join(names) + r")\s*\(")
    mask = code_mask(text)
    lines = text.splitlines()
    found = []
    for match in call.finditer(text):
        start = match.start()
        if not mask[start]:
            continue
        # the code before the call, skipping whitespace, strings and comments
        k = start - 1
        while k >= 0 and (text[k].isspace() or not mask[k]):
            k -= 1
        if k < 0:
            continue
        prev = text[k]
        w = k
        while w >= 0 and (text[w].isalnum() or text[w] == "_"):
            w -= 1
        word = text[w + 1:k + 1]
        two = text[k - 1:k + 1] if k >= 1 else ""
        used = False
        if word == "return":
            used = True
        elif not word:
            if prev in "!?=([," or two in ("&&", "||"):
                used = True
            elif prev == ":" and two != "::":
                # the alternative of a ternary operator; a label or a case is a statement
                used = "?" in text[text.rfind("\n", 0, k) + 1:k]
        if used:
            line = text.count("\n", 0, start) + 1
            found.append((line, lines[line - 1].strip()))
    return found


class QUnitAssertResultTest(unittest.TestCase):
    def test_qunit_declares_assert_methods(self):
        names = assert_names(QUNIT.read_text())
        self.assertIn("assertTrue", names)
        self.assertIn("assertEq", names)

    def test_no_source_uses_an_assert_result(self):
        names = assert_names(QUNIT.read_text())
        errors = []
        for path in sources():
            text = path.read_text(errors="replace")
            if "assert" not in text:
                continue
            for line, source in used_results(text, names):
                errors.append("%s:%d: the result of a QUnit assert method is used, but it returns no value: %s"
                              % (path.relative_to(ROOT), line, source))
        self.assertEqual([], errors, "\n".join(errors))

    def test_check_finds_used_results_only(self):
        names = ["assertEq", "assertTrue"]
        sample = "\n".join([
            "if (!assertTrue(is_file(exe), \"built\")) { continue; }",           # 1: used
            "bool b = assertEq(1, x);",                                          # 2: used
            "return assertTrue(x);",                                             # 3: used
            "foo(assertEq(1, 2));",                                              # 4: used
            "if (x && assertTrue(y)) {}",                                        # 5: used
            "auto v = c ? assertTrue(x) : 0;",                                   # 6: used
            "assertTrue(x, \"a statement\");",                                   # 7: not used
            "self.assertEq(1, x);",                                              # 8: not used
            "map assertEq($1, $1), list;",                                       # 9: not used
            "if (x) assertTrue(y);",                                             # 10: not used
            "# if (!assertTrue(x)) in a comment",                                # 11: not used
            "string s = \"if (!assertTrue(x))\";",                               # 12: not used
            "string r = client.assertServerType(t);",                            # 13: not used (another method)
            "public assertEq(auto expected, auto actual) {",                     # 14: not used (a declaration)
            "printf(\"%d\\n\", $#); assertEq(1, x);",                            # 15: not used ($# is code)
        ])
        self.assertEqual([1, 2, 3, 4, 5, 6], [line for line, _ in used_results(sample, names)])

    def test_regex_literals_are_not_comments(self):
        # a '#' in a regular expression literal starts no comment (qore#8944: a false positive in
        # modules/mongodb/test/mongodb-error-mask.qtest); each line has a used assert after its literal, which a
        # checker that reads the rest of the line as a comment does not find, and a statement assert on the next line,
        # which a checker that reads the literal as code takes as used
        names = ["assertEq", "assertTrue"]
        lines = [
            ("*string t = (ex.desc =~ x/^ping failed: (#+) \\(domain/)[0];", False),
            ("assertTrue(exists t, \"a statement\");", False),
            ("bool b = (s =~ /a#b/) && assertTrue(x);", True),
            ("s =~ s{#{1}}{x}g; bool c = !assertTrue(x);", True),
            ("s =~ s{a}  {#}; bool c = !assertTrue(x);", True),
            ("s =~ tr/#/x/; bool c = !assertTrue(x);", True),
            ("s =~ tr{#}{x}; bool c = !assertTrue(x);", True),
            ("s =~ x{(#)}; bool c = !assertTrue(x);", True),
            ("if (s !~ m{\\}#}i) { bool c = !assertTrue(x);", True),
            ("s =~ m/#/; bool c = !assertTrue(x);", True),
            ("bool d = s !~ m/#/i && !assertTrue(x);", True),
            ("    assertTrue(z);", False),
            ("}", False),
            ("s =~ s/a\\/#/b/; bool c = !assertTrue(x); # if (!assertTrue(x)) in a comment", True),
            ("auto v = (s =~ /\\/#/) ? assertTrue(x) : 0;", True),
            ("switch (s) { case /#/: bool c = !assertTrue(x); }", True),
            ("switch (s) { case/#/: bool c = !assertTrue(x); }", True),
            ("switch (s) { case m{#}: bool c = !assertTrue(x); }", True),
            ("switch (s) { case =~ /#/: bool c = !assertTrue(x); }", True),
            ("int i = x / 2; bool c = !assertTrue(i);", True),
            ("assertEq(1, x);", False),
        ]
        sample = "\n".join(line for line, _ in lines)
        expected = [n + 1 for n, (_, used) in enumerate(lines) if used]
        self.assertEqual(expected, [line for line, _ in used_results(sample, names)])

        # the end of each form, with its options
        for text, end in (("/a#b/gi;", 7), ("s/a/b/g;", 7), ("tr/a/b/g;", 7), ("x/(a)/;", 6), ("m{a{b}c}i;", 9),
                          ("s{a}{b}g;", 8), ("s{a} \n {b};", 10), ("tr{a}{b}i;", 8), ("x{a\\}b}u;", 8), ("/a\\/b/;", 6)):
            self.assertEqual(end, regex_end(text, 0), text)
        # after case, only /.../ and m{...}
        self.assertEqual(-1, regex_end("x/2:", 0, CASE_REGEX_FORMS))
        self.assertEqual(-1, regex_end("s/a/b/:", 0, CASE_REGEX_FORMS))
        self.assertEqual(4, regex_end("m{a}:", 0, CASE_REGEX_FORMS))
        self.assertEqual(5, regex_end("m/a/i", 0))
        # after case, no m/.../; after !~, only a match
        self.assertEqual(-1, regex_end("m/a/:", 0, CASE_REGEX_FORMS))
        self.assertIsNone(regex_operand("s !~ s/a/b/;", 2))
        self.assertIsNone(regex_operand("s !~ x/(a)/;", 2))
        self.assertEqual((5, 10), regex_operand("s !~ m/#/i;", 2))
        # a literal without its closing delimiter is not one: the line is read as before
        self.assertEqual(-1, regex_end("/abc", 0))
        self.assertEqual(-1, regex_end("s{a}", 0))
        self.assertEqual(-1, regex_end("s{a} x", 0))
        self.assertEqual((5, 8), regex_operand("x =~ /#/;", 2))
        self.assertEqual((4, 7), regex_operand("case/#/:", 0))
        self.assertEqual((6, 9), regex_operand("case \t/#/:", 0))
        # case_state skips spaces, tabs and carriage returns only: after a line break, '/' is not a literal
        self.assertIsNone(regex_operand("case\n/#/:", 0))
        self.assertIsNone(regex_operand("x =~ y;", 2))
        self.assertIsNone(regex_operand("showcase /a/", 4))
        self.assertIsNone(regex_operand("case_x /a/", 0))
        # a division after case (case x/2: ... a / b) is not a literal
        self.assertIsNone(regex_operand("case x/2: y = a / b;", 0))

if __name__ == "__main__":
    unittest.main()
