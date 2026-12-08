#!/usr/bin/env python3
"""A closure given to addTestCase(), addPartCase(), or a wrapper registrar inside a foreach loop must not use the loop
variable (qore#6636).

A Qore closure binds a local variable, not its value, and the variable of a foreach loop is one variable for all
iterations: when QUnit runs the test cases after the loop, every such closure reads the variable's last value, so a
test that adds one case per execution mode runs the last mode under the name of each.  The loop variable must be
copied into a local declared in the loop's body, or given to the test case as its argument
(addTestCase(name, \\method(), value)).

This test fails for every Qore test or helper file whose foreach loop gives addTestCase(), addPartCase(), or a
discovered wrapper registrar a closure (sub ...) that uses the loop variable.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
from pathlib import Path
import re
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[3]

FOREACH = re.compile(r"\bforeach\s+(?:[\w:<>*,\s]+?\s+)?(\w+)\s+in\s*\(")
BASE_REGISTRARS = frozenset({"addTestCase", "addPartCase"})
# Match each literal or comment as a whole so delimiters inside it do not affect the surrounding code.
# Qore single quotes and backticks use their contents verbatim; $# is the implicit element index.
NON_CODE = re.compile(r'''"(?:[^"\\]|\\.)*"|'[^']*'|`[^`]*`|/\*.*?\*/|(?<!\$)\#[^\n]*''', re.S)
DEF_CANDIDATE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")
DEF_KEYWORDS = frozenset({
    "if", "for", "foreach", "in", "while", "switch", "catch", "sub", "constructor", "destructor", "copy",
    "main", "on_exit", "on_success", "on_error", "context", "subcontext", "summarize", "where", "sortBy",
    "sortDescendingBy",
})


def strip_balanced_angles(text):
    """replaces balanced '<...>' generic type arguments in a declaration prefix with spaces"""
    out = []
    depth = 0
    for ch in text:
        if ch == "<":
            depth += 1
            out.append(" ")
        elif ch == ">" and depth > 0:
            depth -= 1
            out.append(" ")
        elif depth == 0:
            out.append(ch)
        else:
            out.append(" ")
    return "".join(out)


def paren_end(text, open_pos):
    """returns the index of the ')' matching '(' at open_pos, or -1 if unmatched"""
    depth = 0
    for i in range(open_pos, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if not depth:
                return i
    return -1


def split_top_level_commas(text):
    """splits text on top-level commas, ignoring commas inside () or <> (only tracking <> before '=' defaults)"""
    parts = []
    depth_p = 0
    depth_a = 0
    in_default = False
    start = 0
    for i, ch in enumerate(text):
        if ch == "(":
            depth_p += 1
        elif ch == ")":
            depth_p -= 1
        elif depth_p == 0 and ch == "=" and not in_default:
            in_default = True
            depth_a = 0
        elif not in_default and ch == "<":
            depth_a += 1
        elif not in_default and ch == ">" and depth_a > 0:
            depth_a -= 1
        elif ch == "," and depth_p == 0 and depth_a == 0:
            parts.append(text[start:i])
            start = i + 1
            in_default = False
    parts.append(text[start:])
    return parts


def callable_param_names(params_text):
    """returns names of parameters declared with a callable type (code, *code, code<...>)"""
    names = []
    for raw in split_top_level_commas(params_text):
        decl = raw.split("=", 1)[0].strip()
        if not decl:
            continue
        m = re.match(r"^(?:\*\s*)?(?:(?:::)?Qore::)?code(?:\s*<.*>)?\s+(\w+)$", decl)
        if m:
            names.append(m.group(1))
    return names


def discover_registrars(clean_texts, base=BASE_REGISTRARS):
    """discovers QUnit test-case wrapper registrars by fixed-point scan over cleaned Qore source texts.

    A function or method is a wrapper registrar if it accepts a callable parameter (code) and forwards that
    parameter into a known registrar call (starting from base, transitively so multi-hop wrappers such as
    addProtoCase -> addNumberedPartCase -> addTestCase are discovered automatically).
    """
    candidates = []
    for clean in clean_texts:
        pos = 0
        while True:
            m = DEF_CANDIDATE.search(clean, pos)
            if not m:
                break
            pos = m.end()
            name = m.group(1)
            if name in DEF_KEYWORDS or name in base:
                continue
            close_p = paren_end(clean, m.end() - 1)
            if close_p < 0:
                continue
            # A definition header is followed by '{' (skipping whitespace)
            k = close_p + 1
            while k < len(clean) and clean[k].isspace():
                k += 1
            if k >= len(clean) or clean[k] != "{":
                continue
            # Reject constructor init lists (': Base(...) {') and expression prefixes;
            # strip %directives, deprecated("..."), visibility qualifiers, and balanced generic return types first
            stmt_start = max(clean.rfind(";", 0, m.start()), clean.rfind("{", 0, m.start()),
                             clean.rfind("}", 0, m.start())) + 1
            prefix = clean[stmt_start:m.start()]
            prefix = re.sub(r"(?m)^[ \t]*%[^\n]*", "", prefix)
            prefix = re.sub(r"\bdeprecated\s*\([^)]*\)", " ", prefix)
            prefix = strip_balanced_angles(prefix).strip()
            prefix_no_vis = re.sub(r"\bprivate:(?:internal|hierarchy)\b|::", "", prefix)
            if re.search(r"[()=,;?!:~+\-/%&|^<>\[\\]", prefix_no_vis):
                continue
            cparams = callable_param_names(clean[m.end():close_p])
            if not cparams:
                continue
            body = block_after(clean, k)
            candidates.append((name, cparams, body))

    registrars = set(base)
    changed = True
    while changed:
        changed = False
        reg_re = re.compile(r"\b(?:" + "|".join(re.escape(r) for r in sorted(registrars)) + r")\s*\(")
        for name, cparams, body in candidates:
            if name in registrars:
                continue
            for rm in reg_re.finditer(body):
                end = paren_end(body, rm.end() - 1)
                args = body[rm.end():end if end >= 0 else len(body)]
                if any(re.search(r"\b%s\b" % re.escape(cp), args) for cp in cparams):
                    registrars.add(name)
                    changed = True
                    break
    return frozenset(registrars)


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


def offenders(text, registrars=None):
    """returns the loop variables of the foreach loops whose addTestCase(), addPartCase(), or wrapper-registrar
    closure uses them"""
    if "foreach" not in text:
        return []
    text = NON_CODE.sub(" ", text)
    base = registrars or BASE_REGISTRARS
    regs = discover_registrars((text,), base=base) if ("code" in text and any(r in text for r in base)) else base
    add_closure = re.compile(r"\b(?:" + "|".join(re.escape(r) for r in sorted(regs)) + r")\s*\(")
    rv = []
    for m in FOREACH.finditer(text):
        var = m.group(1)
        body = block_after(text, m.end())
        for a in add_closure.finditer(body):
            # the arguments of the call: up to its closing parenthesis
            end = paren_end(body, a.end() - 1)
            if end < 0:
                end = len(body)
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
    shared helpers under examples/test and modules/*/test register cases with addTestCase(), addPartCase(), or a
    wrapper registrar.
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


def helper_registrar_texts(root=ROOT, paths=None):
    """returns cleaned texts of non-.qtest helper files (and qlib files mentioning addTestCase) for cross-file
    wrapper registrar discovery"""
    if paths is None:
        paths = test_files(root)
    texts = []
    for p in paths:
        if p.suffix != ".qtest":
            raw = p.read_text(errors="replace")
            if "code" in raw:
                texts.append(NON_CODE.sub(" ", raw))
    qlib = root / "qlib"
    if qlib.is_dir():
        for p in sorted(qlib.rglob("*")):
            if p.suffix in QORE_EXTENSIONS and p.is_file():
                raw = p.read_text(errors="replace")
                if "code" in raw and ("addTestCase" in raw or "addPartCase" in raw):
                    texts.append(NON_CODE.sub(" ", raw))
    return texts


class AddTestCaseLoopClosuresTest(unittest.TestCase):
    maxDiff = None

    def test_no_loop_variable_in_closures(self):
        paths = test_files(ROOT)
        shared_registrars = discover_registrars(helper_registrar_texts(ROOT, paths))
        bad = []
        for path in paths:
            found = offenders(path.read_text(errors="replace"), shared_registrars)
            if found:
                bad.append("%s (loop variable %s)" % (path.relative_to(ROOT), ", ".join(found)))
        self.assertEqual([], bad, "a closure given to addTestCase(), addPartCase(), or a wrapper registrar in a "
                         "foreach loop uses the loop variable, so every case sees its last value (qore#6636): copy "
                         "it into a local of the loop's body or give it as the test case's argument")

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

    def test_scans_wrapper_registrars(self):
        # qore#8822: closures passed to wrapper registrars (single-hop, multi-hop, generic-return, defaulted,
        # top-level after %directive, or cross-file) must be scanned; non-callable "int code" params and sync
        # helpers must not be misclassified as registrars
        same_file = """
%modern
sub addTopCase(string name, code c) {
    addTestCase(name, c);
}
class T {
    private addModeCases(string name, code c) {
        addTestCase(name, c);
    }
    private addNumberedPartCase(int part, string name, code call) {
        addTestCase(name, call);
    }
    private addProtoCase(string name, code call) {
        addNumberedPartCase(1, name, call);
    }
    private hash<auto> addTypedCase(string name, bool flag = 1 > 0, code<nothing()> c) {
        addTestCase(name, c);
        return {};
    }
    private addStatusCase(string name, int code) {
        addTestCase(name, \\doCheck(), code);
    }
    private runNow(code fn) {
        fn();
    }
    constructor() {
        foreach string top_m in (("t1", "t2")) {
            addTopCase(top_m, sub () { run(top_m); });
        }
        foreach string mode in (("ast", "ir")) {
            addModeCases(mode, sub () { run(mode); });
        }
        foreach string proto in (("h1", "h2")) {
            addProtoCase(proto, sub () { run(proto); });
        }
        foreach string typed_m in (("a", "b")) {
            addTypedCase(typed_m, True, sub () { run(typed_m); });
        }
        foreach string ok_m in (("a", "b")) {
            string copy = ok_m;
            addModeCases(ok_m, sub () { run(copy); });
        }
        foreach string sync_m in (("x", "y")) {
            runNow(sub () { run(sync_m); });
            addStatusCase(sync_m, sub () { run(sync_m); });
        }
    }
}
"""
        self.assertEqual(["top_m", "mode", "proto", "typed_m"], offenders(same_file))
        # Ensure "foreach ... in (code)" never promotes "in" to a registrar
        self.assertNotIn("in", discover_registrars((
            'foreach string x in (code) { addTestCase("t", code); }\n',
        )))

        # Cross-file wrapper defined in a .qc helper and called from a .qtest subclass
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            helper = root / "examples/test/split/ProtoBase.qc"
            sub_test = root / "examples/test/split/proto-1.qtest"
            helper.parent.mkdir(parents=True)
            helper.write_text(
                "class ProtoBase {\n"
                "    private addNumberedPartCase(int part, string name, code call) {\n"
                "        addTestCase(name, call);\n"
                "    }\n"
                "    private addProtoCase(string name, code call) {\n"
                "        addNumberedPartCase(1, name, call);\n"
                "    }\n"
                "}\n"
            )
            sub_test.write_text(
                "foreach string proto in ((\"h1\", \"h2\")) {\n"
                "    addProtoCase(proto, sub () { check(proto); });\n"
                "}\n"
            )
            with mock.patch.object(sys.modules[__name__], "ROOT", root):
                with self.assertRaises(AssertionError) as cm:
                    self.test_no_loop_variable_in_closures()
            self.assertIn("examples/test/split/proto-1.qtest (loop variable proto)", str(cm.exception))


if __name__ == "__main__":
    unittest.main()
