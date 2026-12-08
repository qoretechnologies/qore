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
ADD_CLOSURE = re.compile(r"\b(?:addTestCase|addPartCase)\s*\(")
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


QORE_EXTENSIONS = frozenset({".qtest", ".qc", ".qm", ".q", ".qr", ".ql", ".qi"})


def test_files(root=ROOT):
    """returns every Qore source file under examples/test and modules/*/test, sorted.

    Helper files (.qc, .qm, .q, .qr, .ql, .qi) are scanned as well as .qtest scripts because split-test classes and
    shared helpers under examples/test and modules/*/test register cases with addTestCase() or addPartCase().
    """
    paths = []
    examples_test = root / "examples/test"
    if examples_test.is_dir():
        paths.extend(p for p in examples_test.rglob("*") if p.suffix in QORE_EXTENSIONS and p.is_file())
    modules = root / "modules"
    if modules.is_dir():
        for mod_test in modules.glob("*/test"):
            if mod_test.is_dir():
                paths.extend(p for p in mod_test.rglob("*") if p.suffix in QORE_EXTENSIONS and p.is_file())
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

    def test_scans_helper_extensions(self):
        # qore#8822: split-test classes (.qc) and other Qore helper files under examples/test and modules/*/test
        # register cases with addTestCase() or addPartCase() and must be scanned as well as *.qtest
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bad_ex_qc = root / "examples/test/split/Helper.qc"
            bad_ex_qm = root / "examples/test/lib/shared.qm"
            ok_ex_q = root / "examples/test/lib/run.q"
            ok_ex_qr = root / "examples/test/lib/rest.qr"
            ok_ex_ql = root / "examples/test/lib/inc.ql"
            ok_ex_qi = root / "examples/test/lib/checks.qi"
            ignored_txt = root / "examples/test/lib/notes.txt"
            ignored_dir = root / "examples/test/split/dir.qc"
            bad_mod_qc = root / "modules/sample/test/mod_helper.qc"
            bad_mod_nested_qm = root / "modules/sample/test/sub/nested.qm"
            for p in (bad_ex_qc, bad_ex_qm, ok_ex_q, ok_ex_qr, ok_ex_ql, ok_ex_qi, ignored_txt, bad_mod_qc,
                      bad_mod_nested_qm):
                p.parent.mkdir(parents=True, exist_ok=True)
            ignored_dir.mkdir(parents=True, exist_ok=True)
            bad_ex_qc.write_text('foreach string mode in (("ast", "ir")) {\n'
                                 '    addPartCase(1, mode, sub () { run(mode); });\n'
                                 '}\n')
            bad_ex_qm.write_text('foreach string enc in (("utf8", "ascii")) {\n'
                                 '    addTestCase(enc, sub () { run(enc); });\n'
                                 '}\n')
            bad_mod_qc.write_text('foreach string fmt in (("csv", "parquet")) {\n'
                                  '    addTestCase(fmt, sub () { run(fmt); });\n'
                                  '}\n')
            bad_mod_nested_qm.write_text('foreach string k in (("a", "b")) {\n'
                                         '    addTestCase(k, sub () { run(k); });\n'
                                         '}\n')
            for p in (ok_ex_q, ok_ex_qr, ok_ex_ql, ok_ex_qi):
                p.write_text('addTestCase("ok", sub () {});\n')
            ignored_txt.write_text('foreach string x in (("a", "b")) {\n'
                                   '    addTestCase(x, sub () { run(x); });\n'
                                   '}\n')
            expected = sorted([bad_ex_qc, bad_ex_qm, ok_ex_q, ok_ex_qr, ok_ex_ql, ok_ex_qi, bad_mod_qc,
                               bad_mod_nested_qm])
            self.assertEqual(expected, test_files(root))
            with mock.patch.object(sys.modules[__name__], "ROOT", root):
                with self.assertRaises(AssertionError) as cm:
                    self.test_no_loop_variable_in_closures()
            msg = str(cm.exception)
            self.assertIn("examples/test/split/Helper.qc (loop variable mode)", msg)
            self.assertIn("examples/test/lib/shared.qm (loop variable enc)", msg)
            self.assertIn("modules/sample/test/mod_helper.qc (loop variable fmt)", msg)
            self.assertIn("modules/sample/test/sub/nested.qm (loop variable k)", msg)
            self.assertNotIn("notes.txt", msg)
            self.assertNotIn("dir.qc", msg)


if __name__ == "__main__":
    unittest.main()
