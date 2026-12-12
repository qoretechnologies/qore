#!/usr/bin/env python3
"""A long test can be split into parts: its class, in <name>.qc, adds each case with addPartCase(<part>, ...), and each
<name>-<part>.qtest runs the cases of one part, so that no test takes long (CMakeBuildHelpers and
AOTSccIncrementalDriver, which took 224 s and 165 s in the macOS CI job).  These tests fail when a case is in a part that
no test runs, or a part test runs no case, so that the parts together always run every case; and when a case's
addPartCase() line is gone, so that no part runs it (a method of the class that nothing refers to; see unadded_cases()).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
PART_CASE = re.compile(r"\baddPartCase\(\s*(\d+)\s*,")
# the Qore keywords that the method scan below would read as a method with no parameters ("if () {" cannot occur, but
# "sub f() {" in a nested block can)
KEYWORDS = {"if", "while", "for", "foreach", "switch", "catch", "return", "sub", "in", "do", "try", "else", "case"}
# the methods that QUnit or Qore calls by their name
HOOKS = {"constructor", "destructor", "copy", "setUp", "tearDown", "globalSetUp", "globalTearDown"}
# cases that no addPartCase() line has added since they were written (none was ever in git; issue #9285): they are
# listed, so that the check applies to every other case; the list only shrinks (a listed case that is added fails)
NEVER_ADDED = {
    # and hexToInt(), a helper that nothing calls
    "examples/test/ir/AOTSmoke.qc": {"testCompileV1Binary", "testExecuteV1Binary", "testV1HeaderWithMethodCalls",
                                     "testV1HeaderArithmetic", "testV1BinaryRegressionPrevious", "hexToInt"},
    "examples/test/ir/JITSmoke.qc": {"testReferenceAssignment"},
}


def code_only(text):
    """Returns the Qore source with the contents of strings, regex literals and comments blanked (lines kept)"""
    out = []
    i = 0
    n = len(text)
    while i < n:
        c = text[i]
        if c == "#" and not (i and text[i - 1] == "$"):
            # a comment ("$#" is the implicit index of foreach and map, not a comment)
            j = text.find("\n", i)
            j = n if j < 0 else j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
        elif c == "/" and re.search(r"[=!]~\s*(?:s|x|tr|y)?$", text[max(0, i - 256):i]):
            # a regex literal: =~ /.../, =~ x/.../, =~ s/.../.../, =~ tr/.../.../ (the operator may end the line before)
            delims = 2 if re.search(r"[=!]~\s*(?:s|tr|y)$", text[max(0, i - 256):i]) else 1
            j = i + 1
            while j < n and delims:
                if text[j] == "\\":
                    j += 2
                    continue
                if text[j] == "/":
                    delims -= 1
                j += 1
        elif c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j]) + c)
            i = j + 1
            continue
        else:
            out.append(c)
            i += 1
            continue
        out.append(re.sub(r"[^\n]", " ", text[i:j]))
        i = j
    return "".join(out)


def unadded_cases(text):
    """Returns the methods of the class that adds the cases (its addPartCase()) that nothing in the file refers to (by a
    call reference or a call), or None if the file has no such class

    A case whose addPartCase() line is deleted is found when nothing else refers to its method: not when its method
    takes arguments and other lines add it with other arguments, nor when the case is a closure or an object, nor when
    the defaults of its parameters have parentheses or braces (the method is not seen)
    """
    code = code_only(text)
    helper = re.search(r"\bprivate\s+addPartCase\s*\(\s*int\s+case_part", code)
    if not helper:
        return None
    brace = code.find("{", code.rfind("class ", 0, helper.start()))
    depth = 0
    for end in range(brace, len(code)):
        depth += {"{": 1, "}": -1}.get(code[end], 0)
        if not depth:
            break
    body = code[brace + 1:end]
    names = []
    depth = 0
    # a method: its name, its parameters and the start of its body
    for m in re.finditer(r"[{}]|(?<![:\w])(\w+)\s*\([^(){};]*\)\s*\{", body):
        if m.group(0) == "}":
            depth -= 1
            continue
        # not the call of the constructor of a parent class (": Parent(...) {")
        if (m.group(1) and not depth and m.group(1) not in KEYWORDS | HOOKS
                and not body[:m.start()].rstrip().endswith(":")):
            names.append(m.group(1))
        depth += 1
    # each name occurs once in its definition
    return [name for name in names
            if len(re.findall(r"\\%s\b" % name, code)) + len(re.findall(r"(?<![\w\\])%s\s*\(" % name, code)) <= 1]


class SplitTestsTest(unittest.TestCase):
    def split_classes(self):
        return [path for path in sorted((ROOT / "examples/test").rglob("*.qc"))
                if PART_CASE.search(path.read_text(errors="replace"))]

    def test_every_part_runs(self):
        classes = self.split_classes()
        self.assertGreaterEqual(len(classes), 2)
        for qc in classes:
            with self.subTest(qc=str(qc.relative_to(ROOT))):
                name = qc.stem
                parts = sorted({int(n) for n in PART_CASE.findall(qc.read_text())})
                # the numbered part tests; other tests may share the name's prefix (CMakeBuildHelpers-generic-context.qtest)
                part_test = re.compile(re.escape(name) + r"-(\d+)\.qtest")
                tests = sorted((t for t in qc.parent.glob(name + "-*.qtest") if part_test.fullmatch(t.name)),
                               key=lambda t: int(part_test.fullmatch(t.name).group(1)))
                self.assertEqual(["%s-%d.qtest" % (name, n) for n in range(1, len(tests) + 1)],
                                 [t.name for t in tests], "the part tests are numbered from 1")
                self.assertEqual(list(range(1, len(tests) + 1)), parts,
                                 "each part test runs cases, and each case is in a part that a test runs")
                for n, test in enumerate(tests, 1):
                    text = test.read_text()
                    self.assertRegex(text, r"(?m)^%%include %s\.qc$" % re.escape(name))
                    self.assertRegex(text, r'%sBase\("[^"]+", %d\)' % (re.escape(name), n),
                                     "%s runs part %d" % (test.name, n))
                    self.assertTrue(test.stat().st_mode & 0o111, "%s is executable" % test.name)
                # the class itself is not a test
                self.assertFalse((qc.parent / (name + ".qtest")).exists())

    def test_every_case_is_added(self):
        for qc in self.split_classes():
            rel = str(qc.relative_to(ROOT))
            with self.subTest(qc=rel):
                unadded = unadded_cases(qc.read_text(errors="replace"))
                self.assertIsNotNone(unadded, "the class that adds the cases is found")
                known = NEVER_ADDED.get(rel, set())
                self.assertEqual(sorted(known), sorted(set(unadded) & known),
                                 "a listed case that is added now is removed from NEVER_ADDED")
                self.assertEqual([], [n for n in unadded if n not in known],
                                 "each case has its addPartCase() line (or is called by the class)")
        self.assertEqual(set(), set(NEVER_ADDED) - {str(qc.relative_to(ROOT)) for qc in self.split_classes()})

    def test_unadded_case_is_found(self):
        cls = (
            'class SampleBase inherits QUnit::Test {\n'
            '    constructor(string name, int part) : QUnit::Test(name, "1.0") {\n'
            '        addPartCase(1, "a", \\caseA());\n'
            '        addPartCase(2, "b", \\caseB());\n'
            '        foreach int opt in (0, 3) {\n'
            '            addPartCase(3, "c " + opt, \\caseC(), (opt,));\n'
            '        }\n'
            '        set_return_value(main());\n'
            '    }\n'
            '    private addPartCase(int case_part, string name, code call, *softlist<auto> args) {\n'
            '        if (case_part == part) {\n'
            '            addTestCase(name, call, args);\n'
            '        }\n'
            '    }\n'
            '    private string helper(list<auto> l) {\n'
            '        foreach auto v in (l) { l[$#] = v; }\n'
            '        return "\\caseB caseB() \\caseC";\n'
            '    }\n'
            '    caseA() {\n'
            '        string s = "x";\n'
            '        s =~ s/caseB\\(\\)/\\caseC/g;\n'
            '        s =~ tr/caseB/caseC/;\n'
            '        assertEq("x", helper((s,)));\n'
            '    }\n'
            '    caseB() {\n'
            '        # caseB() and \\caseB in a comment\n'
            '        assertTrue("y" =~\n'
            '            /\\caseB caseB\\(\\) "caseC(/);\n'
            '    }\n'
            '    caseC(int opt) {\n'
            '        assertEq(0, opt % 3);\n'
            '    }\n'
            '}\n')
        self.assertEqual([], unadded_cases(cls))
        # the line of a case is deleted: the case is found, though strings, comments and regexes name it
        line_b = '        addPartCase(2, "b", \\caseB());\n'
        self.assertIn(line_b, cls)
        self.assertEqual(["caseB"], unadded_cases(cls.replace(line_b, "")))
        # the line of a case with arguments, added in a loop
        line_c = '            addPartCase(3, "c " + opt, \\caseC(), (opt,));\n'
        self.assertIn(line_c, cls)
        self.assertEqual(["caseC"], unadded_cases(cls.replace(line_c, "")))
        # a method that the class calls is not a case
        calls_b = cls.replace(line_b, "").replace("helper((s,)));", "helper((s,))); caseB();")
        self.assertEqual([], unadded_cases(calls_b))
        self.assertIsNone(unadded_cases("class Other inherits QUnit::Test {\n}\n"))

    def test_part_helper_adds_only_its_part(self):
        for qc in self.split_classes():
            text = qc.read_text()
            with self.subTest(qc=qc.name):
                self.assertRegex(text, r"(?s)private addPartCase\(int case_part, string name, code call, "
                                       r"\*softlist<auto> args\) \{\s*if \(case_part == part\) \{\s*"
                                       r"addTestCase\(name, call, args\);")
                # every case of the constructor goes through it
                ctor = text.split("    constructor(string name, int part)", 1)[1].split("set_return_value(main())")[0]
                self.assertNotIn("addTestCase(", ctor)


if __name__ == "__main__":
    unittest.main()
