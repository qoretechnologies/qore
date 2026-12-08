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

    Not covered (none exist in the repository): wrappers whose callable parameter is typed as auto/any/untyped,
    and closure-valued variables (e.g. 'code addX = sub (...) { addTestCase(...); }').
    """
    candidates = []
    for clean in clean_texts:
        for name, params_text, body in _iter_definitions(clean):
            if name in base:
                continue
            cparams = callable_param_names(params_text)
            if not cparams:
                continue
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


def discover_registrars_by_file(helper_files, root=ROOT, base=BASE_REGISTRARS):
    """discovers wrapper registrars keyed by (helper_path -> frozenset[name]) with file-scoped transitive resolution
    across helper files so cross-file registrars are only applied to files that can actually reach them"""
    per_file_candidates = []
    raw_by_file = {}
    local_defs_by_file = {}
    for path, raw, clean in helper_files:
        raw_by_file[path] = raw
        defs = list(_iter_definitions(clean))
        local_defs_by_file[path] = {name for name, _, _ in defs}
        for name, params_text, body in defs:
            if name in base:
                continue
            cparams = callable_param_names(params_text)
            if not cparams:
                continue
            per_file_candidates.append((path, name, cparams, body))

    by_file = {}
    changed = True
    while changed:
        changed = False
        for path, name, cparams, body in per_file_candidates:
            own = by_file.get(path, ())
            if name in own:
                continue
            visible = set(registrars_for_file(path, raw_by_file[path], by_file, root, base=base))
            # Locally defined names not yet proven registrars shadow same-named registrars in sibling helpers
            visible -= (local_defs_by_file[path] - set(own)) - set(base)
            reg_re = re.compile(r"\b(?:" + "|".join(re.escape(r) for r in sorted(visible)) + r")\s*\(")
            for rm in reg_re.finditer(body):
                end = paren_end(body, rm.end() - 1)
                args = body[rm.end():end if end >= 0 else len(body)]
                if any(re.search(r"\b%s\b" % re.escape(cp), args) for cp in cparams):
                    by_file.setdefault(path, set()).add(name)
                    changed = True
                    break
    return {path: frozenset(names) for path, names in by_file.items()}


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
    closure uses them.

    A locally defined non-registrar function or method shadows any inherited cross-file registrar of the same name so
    that a same-named synchronous helper in another file is not falsely flagged, while a helper file calling its own
    wrapper registrar (or a local registrar override) still rediscovers it from its own definition.
    """
    if "foreach" not in text:
        return []
    text = NON_CODE.sub(" ", text)
    inherited = frozenset(registrars) if registrars is not None else BASE_REGISTRARS
    # Strip locally defined names from inherited cross-file registrars before local discovery so a local synchronous
    # helper shadows a same-named cross-file registrar, while a local registrar (or helper file calling itself) is
    # rediscovered cleanly from its own definition.
    non_base_inherited = inherited - BASE_REGISTRARS
    if non_base_inherited and any(r in text for r in non_base_inherited):
        local_defs = {name for name, _, _ in _iter_definitions(text)}
        effective_base = inherited - (local_defs & non_base_inherited)
    else:
        effective_base = inherited
    if "code" in text and any(r in text for r in effective_base):
        regs = discover_registrars((text,), base=effective_base)
    else:
        regs = effective_base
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


def helper_registrar_files(root=ROOT, paths=None):
    """returns (path, raw_text, cleaned_text) tuples of non-.qtest helper files and qlib files mentioning addTestCase
    or addPartCase for file-keyed cross-file wrapper registrar discovery"""
    if paths is None:
        paths = test_files(root)
    files = []
    for p in paths:
        if p.suffix != ".qtest":
            raw = p.read_text(errors="replace")
            if "code" in raw:
                files.append((p, raw, NON_CODE.sub(" ", raw)))
    qlib = root / "qlib"
    if qlib.is_dir():
        for p in sorted(qlib.rglob("*")):
            if p.suffix in QORE_EXTENSIONS and p.is_file():
                raw = p.read_text(errors="replace")
                if "code" in raw and ("addTestCase" in raw or "addPartCase" in raw):
                    files.append((p, raw, NON_CODE.sub(" ", raw)))
    return files


def registrars_for_file(path, raw_text, by_file, root=ROOT, base=BASE_REGISTRARS):
    """returns the registrar names visible to path from base and reachable helper/qlib files"""
    regs = set(base)
    qlib_root = root / "qlib"
    for hpath, names in by_file.items():
        if hpath == path:
            regs.update(names)
            continue
        if hpath.parent == path.parent:
            regs.update(names)
            continue
        # Cross-directory test helper or qlib module: reachable if the file names the helper/module stem
        if hpath.stem in raw_text:
            regs.update(names)
            continue
        if qlib_root in hpath.parents and hpath.parent != qlib_root:
            if hpath.relative_to(qlib_root).parts[0] in raw_text:
                regs.update(names)
    return frozenset(regs)


class AddTestCaseLoopClosuresTest(unittest.TestCase):
    maxDiff = None

    def test_no_loop_variable_in_closures(self):
        paths = test_files(ROOT)
        by_file = discover_registrars_by_file(helper_registrar_files(ROOT, paths), ROOT)
        bad = []
        for path in paths:
            raw = path.read_text(errors="replace")
            regs = registrars_for_file(path, raw, by_file, ROOT)
            found = offenders(raw, regs)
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
        # qore#8822: closures passed to wrapper registrars (single-hop, multi-hop, generic-return, '<'/'>' defaults,
        # defaulted code param, *code param, deprecated("..."), private:internal, top-level after %directive, or
        # cross-file helper/qlib) must be scanned; non-callable "int code" params, keywords ("sub"), constructor init
        # lists, and same-named synchronous helpers in other/same directories must not be misclassified as registrars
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
        # Constructor with initializer list must not promote "constructor"/"Base" or shadow an inherited registrar
        # (pins prefix punctuation rejection in _iter_definitions() through public offenders())
        self.assertEqual(BASE_REGISTRARS, discover_registrars((
            'class Sub inherits Base { constructor(string n, code c) : Base(n, c) { addTestCase(n, c); } }\n',
        )))
        self.assertEqual(["init_m"], offenders("""
class Sub inherits BaseReg {
    constructor(string n, code c) : BaseReg(n, c) {
        foreach string init_m in (("a", "b")) {
            BaseReg(init_m, sub () { check(init_m); });
        }
    }
}
""", registrars=BASE_REGISTRARS | {"BaseReg"}))
        # Constructor without initializer list forwarding a code param must not promote "constructor"
        # (pins "constructor" in DEF_KEYWORDS; fails if "constructor" is removed)
        self.assertEqual(BASE_REGISTRARS, discover_registrars((
            'class C { constructor(string n, code c) { addTestCase(n, c); } }\n',
        )))

        # Cross-file wrappers (.qc helpers + top-level and directory qlib modules) and file-scoped isolation
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            helper = root / "examples/test/split/ProtoBase.qc"
            ext_helper = root / "examples/test/split/ProtoExt.qc"
            sync_wrap_helper = root / "examples/test/split/SyncWrapHelper.qc"
            sub_test = root / "examples/test/split/proto-1.qtest"
            ext_test = root / "examples/test/split/ext-1.qtest"
            sync_same_dir = root / "examples/test/split/sync_same_dir.qtest"
            sync_wrap_user = root / "examples/test/split/sync_wrap_user.qtest"
            override_same_dir = root / "examples/test/split/override_same_dir.qtest"
            sync_other_dir = root / "examples/test/other/sync_other_dir.qtest"
            qlib_helper = root / "qlib/MyQUnitHelper.qm"
            qlib_user = root / "examples/test/qlib_user.qtest"
            qlib_mod_helper = root / "qlib/MyQUnitMod/Helper.qc"
            qlib_mod_user = root / "examples/test/qlib_mod_user.qtest"
            qlib_unrelated = root / "examples/test/other/qlib_unrelated.qtest"
            for p in (helper, ext_helper, sync_wrap_helper, sub_test, ext_test, sync_same_dir, sync_wrap_user,
                      override_same_dir, sync_other_dir, qlib_helper, qlib_user, qlib_mod_helper, qlib_mod_user,
                      qlib_unrelated):
                p.parent.mkdir(parents=True, exist_ok=True)
            helper.write_text(
                "class ProtoBase {\n"
                "    private addNumberedPartCase(int part, string name, code call) {\n"
                "        addTestCase(name, call);\n"
                "    }\n"
                "    private addProtoCase(string name, code call) {\n"
                "        addNumberedPartCase(1, name, call);\n"
                "    }\n"
                "    private registerOwn() {\n"
                "        foreach string self_p in ((\"h1\", \"h2\")) {\n"
                "            addProtoCase(self_p, sub () { check(self_p); });\n"
                "        }\n"
                "    }\n"
                "}\n"
            )
            # Second helper chaining through ProtoBase::addProtoCase: pins cross-helper transitive discovery
            ext_helper.write_text(
                "class ProtoExt inherits ProtoBase {\n"
                "    private addExtCase(string name, code call) {\n"
                "        addProtoCase(name, call);\n"
                "    }\n"
                "}\n"
            )
            # Sibling helper defining a local sync addProtoCase + wrapper calling it: pins helper-level shadowing
            sync_wrap_helper.write_text(
                "class SyncWrapHelper {\n"
                "    private addProtoCase(string name, code fn) { fn(); }\n"
                "    private runSyncWrap(string name, code fn) { addProtoCase(name, fn); }\n"
                "}\n"
            )
            sub_test.write_text(
                "foreach string proto in ((\"h1\", \"h2\")) {\n"
                "    addProtoCase(proto, sub () { check(proto); });\n"
                "}\n"
            )
            ext_test.write_text(
                "foreach string ext_p in ((\"e1\", \"e2\")) {\n"
                "    addExtCase(ext_p, sub () { check(ext_p); });\n"
                "}\n"
            )
            # Same-named synchronous helper in the SAME directory: local non-registrar shadows ProtoBase::addProtoCase
            sync_same_dir.write_text(
                "sub addProtoCase(string name, code fn) { fn(); }\n"
                "foreach string s1 in ((\"a\", \"b\")) {\n"
                "    addProtoCase(s1, sub () { check(s1); });\n"
                "}\n"
            )
            sync_wrap_user.write_text(
                "foreach string sw in ((\"a\", \"b\")) {\n"
                "    runSyncWrap(sw, sub () { check(sw); });\n"
                "}\n"
            )
            # Local registrar override with the same name in the SAME directory: must still be flagged
            override_same_dir.write_text(
                "sub addProtoCase(string name, code fn) { addTestCase(name, fn); }\n"
                "foreach string o1 in ((\"a\", \"b\")) {\n"
                "    addProtoCase(o1, sub () { check(o1); });\n"
                "}\n"
            )
            # Call to unrelated same-named helper in ANOTHER directory (not referencing ProtoBase): pins file-keyed scoping
            sync_other_dir.write_text(
                "foreach string s2 in ((\"a\", \"b\")) {\n"
                "    addProtoCase(s2, sub () { check(s2); });\n"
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
            # Unrelated test mentioning "qlib" (via QUnit.qm) must NOT inherit top-level qlib/MyQUnitHelper.qm
            qlib_unrelated.write_text(
                "%requires ../../../../qlib/QUnit.qm\n"
                "foreach string u1 in ((\"u1\", \"u2\")) {\n"
                "    addQlibCase(u1, sub () { check(u1); });\n"
                "}\n"
            )
            with mock.patch.object(sys.modules[__name__], "ROOT", root):
                with self.assertRaises(AssertionError) as cm:
                    self.test_no_loop_variable_in_closures()
            msg = str(cm.exception)
            self.assertIn("examples/test/split/ProtoBase.qc (loop variable self_p)", msg)
            self.assertIn("examples/test/split/proto-1.qtest (loop variable proto)", msg)
            self.assertIn("examples/test/split/ext-1.qtest (loop variable ext_p)", msg)
            self.assertIn("examples/test/split/override_same_dir.qtest (loop variable o1)", msg)
            self.assertIn("examples/test/qlib_user.qtest (loop variable qm)", msg)
            self.assertIn("examples/test/qlib_mod_user.qtest (loop variable mod_m)", msg)
            self.assertNotIn("sync_same_dir.qtest", msg)
            self.assertNotIn("sync_wrap_user.qtest", msg)
            self.assertNotIn("sync_other_dir.qtest", msg)
            self.assertNotIn("qlib_unrelated.qtest", msg)


if __name__ == "__main__":
    unittest.main()
