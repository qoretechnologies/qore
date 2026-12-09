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


def _iter_definitions(clean):
    """yields (name, params_text, body) for each function/method definition in cleaned Qore source"""
    pos = 0
    while True:
        m = DEF_CANDIDATE.search(clean, pos)
        if not m:
            break
        pos = m.end()
        name = m.group(1)
        if name in DEF_KEYWORDS:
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
        yield name, clean[m.end():close_p], block_after(clean, k)


def discover_registrars(clean_texts, base=BASE_REGISTRARS):
    """discovers QUnit test-case wrapper registrars by fixed-point scan over cleaned Qore source texts.

    A function or method is a wrapper registrar if it accepts an explicit callable parameter (code, *code,
    code<...>) and forwards that parameter into a known registrar call (starting from base, transitively so
    multi-hop wrappers such as addProtoCase -> addNumberedPartCase -> addTestCase are discovered automatically).

    Cross-file wrapper registrars are collected into a single shared set across examples/test, modules/*/test,
    and qlib/.  An unrelated file that happens to define a same-named synchronous helper taking a closure in a
    foreach loop fails loudly (rename the helper) rather than silently missing #6636 captures across transitive
    %include chains, forwarding superclass overrides, unrelated classes in the same file, or test helper modules.

    Not covered (none exist in the repository): wrappers whose callable parameter is typed as auto/any/untyped,
    and closure-valued variables (e.g. 'code addX = sub (...) { addTestCase(...); }').
    """
    registrars = set(base)
    if not registrars:
        return frozenset()
    candidates = []
    for clean in clean_texts:
        for name, params_text, body in _iter_definitions(clean):
            if name in registrars:
                continue
            cparams = callable_param_names(params_text)
            if not cparams:
                continue
            candidates.append((name, cparams, body))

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
    inherited = frozenset(registrars) if registrars is not None else BASE_REGISTRARS
    if not inherited:
        return []
    text = NON_CODE.sub(" ", text)
    if "code" in text and any(r in text for r in inherited):
        regs = discover_registrars((text,), base=inherited)
    else:
        regs = inherited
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
    """returns cleaned texts of non-.qtest helper files and qlib files mentioning addTestCase or addPartCase for
    shared cross-file wrapper registrar discovery"""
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
        registrars = discover_registrars(helper_registrar_texts(ROOT, paths))
        bad = []
        for path in paths:
            found = offenders(path.read_text(errors="replace"), registrars)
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
        # qore#8822: closures passed to wrapper registrars (single-hop, multi-hop in reverse order, generic-return,
        # '<'/'>' defaults, defaulted code param, *code param, deprecated("..."), private:internal, top-level after
        # %directive, or cross-file helper/qlib including transitive %include, forwarding overrides, unrelated
        # same-named classes, and examples/test module dirs) must be scanned; non-callable "int code" params,
        # keywords ("sub", "constructor"), constructor init lists, non-forwarding helpers, and empty registrar sets
        # must not produce false positives
        same_file = """
%modern
sub addTopCase(string name, code c) {
    addTestCase(name, c);
}
class Base {
    constructor(string n, code c) {}
}
class T inherits Base {
    private addModeCases(string name, code c) {
        addTestCase(name, c);
    }
    private addProtoCase(string name, code call) {
        addNumberedPartCase(1, name, call);
    }
    private addNumberedPartCase(int part, string name, code call) {
        addTestCase(name, call);
    }
    private hash<auto> addTypedCase(string name, bool flag = 1 > 0, code<nothing()> c) {
        addTestCase(name, c);
        return {};
    }
    private addLtDefault(string name, bool f = 1 < 2, code<hash<string, int>()> c) {
        addTestCase(name, c);
    }
    private addDefaultedCode(string name, code c = sub () {}) {
        addTestCase(name, c);
    }
    private addStarCode(string name, *code c) {
        addTestCase(name, c);
    }
    deprecated("use addModeCases") private addDeprecatedCase(string name, code c) {
        addTestCase(name, c);
    }
    private:internal addInternalCase(string name, code c) {
        addTestCase(name, c);
    }
    private addStatusCase(string name, int code) {
        addTestCase(name, \\doCheck(), code);
    }
    private runNow(code fn) {
        fn();
    }
    constructor(string n, code c) : Base(n, c) {
        addTestCase(n, c);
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
        foreach string lt_m in (("l1", "l2")) {
            addLtDefault(lt_m, True, hash<string, int> sub () { run(lt_m); return {}; });
        }
        foreach string def_m in (("d1", "d2")) {
            addDefaultedCode(def_m, sub () { run(def_m); });
        }
        foreach string star_m in (("s1", "s2")) {
            addStarCode(star_m, sub () { run(star_m); });
        }
        foreach string dep_m in (("p1", "p2")) {
            addDeprecatedCase(dep_m, sub () { run(dep_m); });
        }
        foreach string int_m in (("i1", "i2")) {
            addInternalCase(int_m, sub () { run(int_m); });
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
        self.assertEqual(
            ["top_m", "mode", "proto", "typed_m", "lt_m", "def_m", "star_m", "dep_m", "int_m"],
            offenders(same_file),
        )
        # Keyword exclusion: "sub" in a returned closure forwarding a code param to addTestCase() (prefix "return "
        # has no punctuation, so only DEF_KEYWORDS rejects it; fails if "sub" is removed)
        self.assertNotIn("sub", discover_registrars((
            'code sub getWrap() { return sub (string name, code c) { addTestCase(name, c); }; }\n',
        )))
        # Constructor with initializer list must not yield "constructor" or the base initializer "Base"
        # (pins prefix punctuation rejection in _iter_definitions(); fails if prefix rejection is removed)
        self.assertEqual([], list(_iter_definitions(
            'class Sub inherits Base { constructor(string n, code c) : Base(n, c) { addTestCase(n, c); } }\n'
        )))
        self.assertEqual(BASE_REGISTRARS, discover_registrars((
            'class Sub inherits Base { constructor(string n, code c) : Base(n, c) { addTestCase(n, c); } }\n',
        )))
        # Constructor without initializer list forwarding a code param must not promote "constructor"
        # (pins "constructor" in DEF_KEYWORDS; fails if "constructor" is removed)
        self.assertEqual(BASE_REGISTRARS, discover_registrars((
            'class C { constructor(string n, code c) { addTestCase(n, c); } }\n',
        )))
        # Empty registrar set must match nothing (must not build an empty alternation regex matching every call)
        self.assertEqual(frozenset(), discover_registrars(
            ('sub f(string n, code c) { foo(n, c); }\n',), base=(),
        ))
        self.assertEqual([], offenders(
            'foreach string m in (("a", "b")) {\n    addTestCase(m, sub () { run(m); });\n}\n',
            registrars=(),
        ))

        # Cross-file wrappers: multi-pass helper order (AProtoExt.qc < ProtoBase.qc), P1 transitive %include across
        # dirs, P2 forwarding superclass override, P3 unrelated same-named class method, P4 examples/test module dir,
        # and top-level + directory qlib modules
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            ext_helper = root / "examples/test/d1/AProtoExt.qc"
            helper = root / "examples/test/d1/ProtoBase.qc"
            mid_helper = root / "examples/test/d1/Mid.qc"
            ext_test = root / "examples/test/d1/ext-1.qtest"
            p1_transitive = root / "examples/test/d2/p1_transitive.qtest"
            p2_override = root / "examples/test/d1/p2_override.qtest"
            p3_other_class = root / "examples/test/d1/p3_other_class.qtest"
            test_mod_helper = root / "examples/test/qlib/MyTestMod/Cases.qc"
            p4_test_mod = root / "examples/test/other/p4_test_mod.qtest"
            qlib_helper = root / "qlib/MyQUnitHelper.qm"
            qlib_user = root / "examples/test/qlib_user.qtest"
            qlib_mod_helper = root / "qlib/MyQUnitMod/Helper.qc"
            qlib_mod_user = root / "examples/test/qlib_mod_user.qtest"
            sync_only = root / "examples/test/d1/sync_only.qtest"
            same_name_sync = root / "examples/test/d2/same_name_sync.qtest"
            for p in (ext_helper, helper, mid_helper, ext_test, p1_transitive, p2_override, p3_other_class,
                      test_mod_helper, p4_test_mod, qlib_helper, qlib_user, qlib_mod_helper, qlib_mod_user,
                      sync_only, same_name_sync):
                p.parent.mkdir(parents=True, exist_ok=True)
            # Sorts BEFORE ProtoBase.qc so cross-file fixed-point iteration needs >1 pass (kills changed=True mutant)
            ext_helper.write_text(
                "class ProtoExt inherits ProtoBase {\n"
                "    private addExtCase(string name, code call) {\n"
                "        addProtoCase(name, call);\n"
                "    }\n"
                "}\n"
            )
            helper.write_text(
                "class ProtoBase {\n"
                "    private addProtoCase(string name, code call) {\n"
                "        addNumberedPartCase(1, name, call);\n"
                "    }\n"
                "    private addNumberedPartCase(int part, string name, code call) {\n"
                "        addTestCase(name, call);\n"
                "    }\n"
                "    private registerOwn() {\n"
                "        foreach string self_p in ((\"h1\", \"h2\")) {\n"
                "            addProtoCase(self_p, sub () { check(self_p); });\n"
                "        }\n"
                "    }\n"
                "}\n"
            )
            mid_helper.write_text(
                "%include ProtoBase.qc\n"
                "class Mid inherits ProtoBase {}\n"
            )
            ext_test.write_text(
                "foreach string ext_p in ((\"e1\", \"e2\")) {\n"
                "    addExtCase(ext_p, sub () { check(ext_p); });\n"
                "}\n"
            )
            # P1: transitive %include across directories (file never names ProtoBase)
            p1_transitive.write_text(
                "%include ../d1/Mid.qc\n"
                "foreach string p1 in ((\"a\", \"b\")) {\n"
                "    addProtoCase(p1, sub () { check(p1); });\n"
                "}\n"
            )
            # P2: subclass override forwarding its code param to ProtoBase::addProtoCase()
            p2_override.write_text(
                "class T inherits ProtoBase {\n"
                "    private addProtoCase(string name, code call) {\n"
                "        ProtoBase::addProtoCase(name, call);\n"
                "    }\n"
                "    constructor() {\n"
                "        foreach string p2 in ((\"a\", \"b\")) {\n"
                "            addProtoCase(p2, sub () { check(p2); });\n"
                "        }\n"
                "    }\n"
                "}\n"
            )
            # P3: unrelated class with same-named sync method in the same file as a ProtoBase subclass
            p3_other_class.write_text(
                "class Other {\n"
                "    addProtoCase(string s, code c) { c(); }\n"
                "}\n"
                "class T inherits ProtoBase {\n"
                "    constructor() {\n"
                "        foreach string p3 in ((\"a\", \"b\")) {\n"
                "            addProtoCase(p3, sub () { check(p3); });\n"
                "        }\n"
                "    }\n"
                "}\n"
            )
            # P4: test helper module directory under examples/test/qlib/<Mod>/
            test_mod_helper.write_text(
                "public sub addTestModCase(string name, code c) {\n"
                "    addTestCase(name, c);\n"
                "}\n"
            )
            p4_test_mod.write_text(
                "%requires ../qlib/MyTestMod\n"
                "foreach string p4 in ((\"a\", \"b\")) {\n"
                "    addTestModCase(p4, sub () { check(p4); });\n"
                "}\n"
            )
            qlib_helper.write_text(
                "public sub addQlibCase(string name, code c) {\n"
                "    addTestCase(name, c);\n"
                "}\n"
            )
            qlib_user.write_text(
                "%requires MyQUnitHelper\n"
                "foreach string qm in ((\"q1\", \"q2\")) {\n"
                "    addQlibCase(qm, sub () { check(qm); });\n"
                "}\n"
            )
            qlib_mod_helper.write_text(
                "public sub addQlibModCase(string name, code c) {\n"
                "    addTestCase(name, c);\n"
                "}\n"
            )
            qlib_mod_user.write_text(
                "%requires MyQUnitMod\n"
                "foreach string mod_m in ((\"m1\", \"m2\")) {\n"
                "    addQlibModCase(mod_m, sub () { check(mod_m); });\n"
                "}\n"
            )
            # Non-forwarding synchronous helper must not be classified as a registrar
            sync_only.write_text(
                "sub runSyncHelper(string name, code fn) { fn(); }\n"
                "foreach string s1 in ((\"a\", \"b\")) {\n"
                "    runSyncHelper(s1, sub () { check(s1); });\n"
                "}\n"
            )
            # Documented "fails loudly" contract: an unrelated file defining a same-named synchronous helper
            # (addProtoCase) is flagged under the shared helper registrar set rather than silently shadowed
            same_name_sync.write_text(
                "sub addProtoCase(string name, code fn) { fn(); }\n"
                "foreach string sn1 in ((\"a\", \"b\")) {\n"
                "    addProtoCase(sn1, sub () { check(sn1); });\n"
                "}\n"
            )
            with mock.patch.object(sys.modules[__name__], "ROOT", root):
                with self.assertRaises(AssertionError) as cm:
                    self.test_no_loop_variable_in_closures()
            msg = str(cm.exception)
            self.assertIn("examples/test/d1/ProtoBase.qc (loop variable self_p)", msg)
            self.assertIn("examples/test/d1/ext-1.qtest (loop variable ext_p)", msg)
            self.assertIn("examples/test/d2/p1_transitive.qtest (loop variable p1)", msg)
            self.assertIn("examples/test/d1/p2_override.qtest (loop variable p2)", msg)
            self.assertIn("examples/test/d1/p3_other_class.qtest (loop variable p3)", msg)
            self.assertIn("examples/test/other/p4_test_mod.qtest (loop variable p4)", msg)
            self.assertIn("examples/test/qlib_user.qtest (loop variable qm)", msg)
            self.assertIn("examples/test/qlib_mod_user.qtest (loop variable mod_m)", msg)
            self.assertIn("examples/test/d2/same_name_sync.qtest (loop variable sn1)", msg)
            self.assertNotIn("sync_only.qtest", msg)


if __name__ == "__main__":
    unittest.main()
