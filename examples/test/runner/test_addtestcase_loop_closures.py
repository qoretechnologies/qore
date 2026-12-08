#!/usr/bin/env python3
"""A closure given to addTestCase() inside a foreach loop must not use the loop variable (qore#6636).

A Qore closure binds a local variable, not its value, and the variable of a foreach loop is one variable for all
iterations: when QUnit runs the test cases after the loop, every such closure reads the variable's last value, so a
test that adds one case per execution mode runs the last mode under the name of each.  The loop variable must be
copied into a local declared in the loop's body, or given to the test case as its argument
(addTestCase(name, \\method(), value)).

This test fails for every test script whose foreach loop gives addTestCase() a closure (sub ...) that uses the loop
variable.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
from pathlib import Path
import re
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]

FOREACH = re.compile(r"\bforeach\s+(?:[\w:<>*,\s]+?\s+)?(\w+)\s+in\s*\(")
ADD_CLOSURE = re.compile(r"\baddTestCase\s*\(")
# Match each literal or comment as a whole so delimiters inside it do not affect the surrounding code.
# Qore single quotes and backticks use their contents verbatim; $# is the implicit element index.
NON_CODE = re.compile(r'''"(?:[^"\\]|\\.)*"|'[^']*'|`[^`]*`|/\*.*?\*/|(?<!\$)\#[^\n]*''', re.S)


def block_after(text, pos):
    """returns the text of the braced block that starts at the first '{' at or after pos, or ''"""
    start = text.find("{", pos)
    if start < 0:
        return ""
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if not depth:
                return text[start:i + 1]
    return text[start:]


def offenders(text):
    """returns the loop variables of the foreach loops whose addTestCase() closure uses them"""
    text = NON_CODE.sub(" ", text)
    rv = []
    for m in FOREACH.finditer(text):
        var = m.group(1)
        body = block_after(text, m.end())
        for a in ADD_CLOSURE.finditer(body):
            # the arguments of the call: up to its closing parenthesis
            depth = 0
            end = len(body)
            for i in range(a.end() - 1, len(body)):
                if body[i] == "(":
                    depth += 1
                elif body[i] == ")":
                    depth -= 1
                    if not depth:
                        end = i
                        break
            args = body[a.end():end]
            closure = re.search(r"\bsub\s*\(", args)
            if not closure:
                continue
            # a local of the loop's body that copies the variable is declared before the call: the closure uses the
            # copy, so only a direct use of the loop variable in the closure counts
            if re.search(r"\b%s\b" % re.escape(var), args[closure.start():]):
                rv.append(var)
                break
    return rv


def test_files(root=ROOT):
    """returns every .qtest file under examples/test and modules/*/test, sorted.

    Only *.qtest files are scanned (matching the original examples/test scope): helper .q/.qm files do not inherit
    QUnit::Test or register cases with addTestCase().
    """
    paths = list((root / "examples/test").rglob("*.qtest"))
    modules = root / "modules"
    if modules.is_dir():
        paths.extend(modules.glob("*/test/**/*.qtest"))
    return sorted(paths)


class AddTestCaseLoopClosuresTest(unittest.TestCase):
    maxDiff = None

    def test_no_loop_variable_in_closures(self):
        bad = []
        for path in test_files(ROOT):
            found = offenders(path.read_text(errors="replace"))
            if found:
                bad.append("%s (loop variable %s)" % (path.relative_to(ROOT), ", ".join(found)))
        self.assertEqual([], bad, "a closure given to addTestCase() in a foreach loop uses the loop variable, so "
                         "every case sees its last value (qore#6636): copy it into a local of the loop's body or "
                         "give it as the test case's argument")

    def test_detects_the_pattern(self):
        self.assertEqual(["mode"], offenders("""
foreach string mode in (("ast", "ir")) {
    addTestCase(mode, sub () { checkMode(mode); });
}"""))
        # a copy in the loop's body, or the value as the argument, is fine
        self.assertEqual([], offenders("""
foreach string mode in (("ast", "ir")) {
    string m = mode;
    addTestCase(mode, sub () { checkMode(m); });
}"""))
        self.assertEqual([], offenders("""
foreach string mode in (("ast", "ir")) {
    addTestCase(mode, \\checkMode(), mode);
}"""))

    def test_literal_format_option_does_not_capture_the_loop_variable(self):
        source = r'''
foreach string mode in (modes) {
    string copy = mode;
    addTestCase(mode, sub () { run(sprintf("--exec-mode=%s", copy)); });
}'''
        self.assertEqual([], offenders(source))
        self.assertEqual(["mode"], offenders(source.replace('", copy', '", mode')))

    def test_literal_delimiters_do_not_hide_a_capture(self):
        self.assertEqual(["mode"], offenders(r'''
foreach string mode in (modes) {
    addTestCase(mode, sub () { log("quoted \"#)\"", '}'); check($#, mode); });
}'''))

    def test_scans_module_test_roots(self):
        # qore#8822: test_no_loop_variable_in_closures() reaches modules/*/test as well as examples/test
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            mod_test = root / "modules/sample/test/bad.qtest"
            mod_test.parent.mkdir(parents=True)
            mod_test.write_text('foreach string fmt in (("csv", "parquet")) {\n'
                                '    addTestCase(fmt, sub () { run(fmt); });\n'
                                '}\n')
            ex_test = root / "examples/test/ok.qtest"
            ex_test.parent.mkdir(parents=True)
            ex_test.write_text('addTestCase("ok", sub () {});\n')
            found = test_files(root)
            self.assertEqual([ex_test, mod_test], found)
            with mock.patch.object(sys.modules[__name__], "ROOT", root):
                with self.assertRaises(AssertionError) as cm:
                    self.test_no_loop_variable_in_closures()
            self.assertIn("modules/sample/test/bad.qtest (loop variable fmt)", str(cm.exception))


if __name__ == "__main__":
    unittest.main()
