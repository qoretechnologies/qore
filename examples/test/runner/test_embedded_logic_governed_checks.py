#!/usr/bin/env python3
"""The checks of the EMBEDDED_LOGIC functional domain in the modules answer for governed calls (qore#9727).

In SandboxManager::callGoverned() and callGovernedComposed() the host's code keeps its own functional domains, so
SandboxManager::isCallerRestricted() gives the host's answer there; but input that the host's code evaluates as code in
the call (an option string with %EVAL=, a template, a migration script) is the governed Program's.  Library code that
evaluates input as code checks it with SandboxManager::isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC), which counts
the restrictions of the governed Program as well.

These tests scan the sources of the standard modules (qlib) and of the binary modules (modules) and fail:
- for a check of EMBEDDED_LOGIC with isCallerRestricted(), isLentToRestricted() or their C++ forms
  (qore_caller_restricts_domain(), qore_caller_lent_to_restricts_domain()), which would give the host's answer in a
  governed call: such code uses isCallerOrGovernedRestricted()
- if a check of the known evaluators of input does not use isCallerOrGovernedRestricted()
- for a declaration of the EMBEDDED_LOGIC domain (a function's [dom=...] or a module's domains) that
  embedded-logic-governed-checks.txt next to this file does not list with the reason why the host's answer is right
  for it (the declared domain is checked against the calling code, the host's code in a governed call), and for an
  entry of the list that no longer declares it

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
LIST = Path(__file__).resolve().parent / "embedded-logic-governed-checks.txt"
SOURCE_SUFFIXES = {".qm", ".qc", ".qpp", ".cpp", ".h"}

# a check of the caller's domains that gives the host's answer in a governed call, with EMBEDDED_LOGIC in its argument
HOST_CHECK = re.compile(
    r"\b(isCallerRestricted|isLentToRestricted|qore_caller_restricts_domain|qore_caller_lent_to_restricts_domain"
    # Util's public wrappers, which ask isCallerRestricted() / isLentToRestricted() inside
    r"|check_caller_domain_access|check_creator_domain_access)"
    r"\s*\(([^()]|\([^()]*\))*EMBEDDED_LOGIC")
GOVERNED_CHECK = re.compile(r"\bisCallerOrGovernedRestricted\s*\(\s*(Qore::)?DOM_EMBEDDED_LOGIC\s*\)")
DECLARED = re.compile(r"\[dom=[A-Z_,\s]*\bEMBEDDED_LOGIC\b")
MODULE_DOMAINS = re.compile(r'^\s*domains\s*=\s*"[^"]*\bEMBEDDED_LOGIC\b')
FUNCTION_NAME = re.compile(r"^\s*(?:[\w:<>*,]+\s+)*?(\w+)\s*\(")

# the evaluators of input that must check with isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC): path -> count
GOVERNED_SITES = {
    "qlib/CommandLineValues.qm": 1,
    "qlib/WebUtil.qm": 1,
    "qlib/Schema/MigrationExecutor.qc": 1,
    "qlib/Schema/SchemaAccessCheck.qc": 1,
}


def sources():
    """Returns the module source files, without tests."""
    for top in ("qlib", "modules"):
        for path in sorted((ROOT / top).rglob("*")):
            rel = path.relative_to(ROOT)
            if path.suffix in SOURCE_SUFFIXES and path.is_file() and "test" not in rel.parts \
                    and "build" not in rel.parts[1:2] and "grammars" not in rel.parts:
                yield path, rel.as_posix()


def code_lines(text):
    """Returns the lines of a source without the text of # and // comments (a whole-line comment only, which keeps
    the strings intact)."""
    rv = []
    for line in text.splitlines():
        s = line.lstrip()
        rv.append("" if s.startswith("#") or s.startswith("//") or s.startswith("*") else line)
    return rv


def declaring_function(lines, i):
    """Returns the name of the function whose declaration has the [dom=...] on line i."""
    for j in range(i, max(i - 4, -1), -1):
        m = FUNCTION_NAME.match(lines[j])
        if m and m.group(1) not in ("sub", "if", "while", "for"):
            return m.group(1)
    return None


def scan():
    """Returns (host checks, governed check counts, declarations): host checks as (path, line), declarations as a set
    of (path, function or "module")."""
    host = []
    governed = {}
    declared = set()
    for path, rel in sources():
        try:
            text = path.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        lines = code_lines(text)
        joined = "\n".join(lines)
        for m in HOST_CHECK.finditer(joined):
            host.append((rel, joined.count("\n", 0, m.start()) + 1))
        n = len(GOVERNED_CHECK.findall(joined))
        if n:
            governed[rel] = n
        if path.suffix not in (".qm", ".qc"):
            continue
        for i, line in enumerate(lines):
            if MODULE_DOMAINS.match(line):
                declared.add((rel, "module"))
            if DECLARED.search(line):
                declared.add((rel, declaring_function(lines, i) or "?"))
    return host, governed, declared


def load_list():
    """Returns the reviewed declarations: (path, function) -> reason."""
    rv = {}
    for n, line in enumerate(LIST.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        parts = line.split("\t")
        if len(parts) != 3 or not all(p.strip() for p in parts):
            raise ValueError("%s:%d: expected <path>TAB<function>TAB<reason>: %r" % (LIST.name, n, line))
        key = (parts[0], parts[1])
        if key in rv:
            raise ValueError("%s:%d: duplicate entry %s %s" % (LIST.name, n, parts[0], parts[1]))
        rv[key] = parts[2]
    return rv


class EmbeddedLogicGovernedChecksTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.host, cls.governed, cls.declared = scan()

    def test_no_host_answer_checks(self):
        self.assertEqual([], self.host, "a check of EMBEDDED_LOGIC gives the host's answer in a governed call; use "
            "SandboxManager::isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC) (qore#9727)")

    def test_governed_sites(self):
        for rel, n in GOVERNED_SITES.items():
            self.assertEqual(n, self.governed.get(rel, 0), "%s: isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC)"
                % rel)

    def test_declarations_reviewed(self):
        listed = load_list()
        missing = sorted(self.declared - set(listed))
        self.assertEqual([], missing, "EMBEDDED_LOGIC declarations not reviewed for governed calls; add them to %s "
            "with the reason why the host's answer is right, or check the input with "
            "isCallerOrGovernedRestricted()" % LIST.name)
        stale = sorted(set(listed) - self.declared)
        self.assertEqual([], stale, "entries of %s that declare no EMBEDDED_LOGIC domain any more" % LIST.name)

    def test_scanner(self):
        """The patterns find the forms that they are meant to find, and only those."""
        self.assertTrue(HOST_CHECK.search("if (SandboxManager::isCallerRestricted(DOM_EMBEDDED_LOGIC)) {"))
        self.assertTrue(HOST_CHECK.search("isLentToRestricted(DOM_FILESYSTEM | Qore::DOM_EMBEDDED_LOGIC)"))
        self.assertTrue(HOST_CHECK.search("qore_caller_restricts_domain(QDOM_EMBEDDED_LOGIC)"))
        self.assertTrue(HOST_CHECK.search("check_caller_domain_access(DOM_EMBEDDED_LOGIC, \"eval\");"))
        self.assertTrue(HOST_CHECK.search("Util::check_creator_domain_access(Qore::DOM_EMBEDDED_LOGIC, desc)"))
        self.assertTrue(HOST_CHECK.search("isCallerRestricted(f(1) | DOM_EMBEDDED_LOGIC)"))
        self.assertFalse(HOST_CHECK.search("isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC)"))
        self.assertFalse(HOST_CHECK.search("isCallerRestricted(DOM_FILESYSTEM)) { x(DOM_EMBEDDED_LOGIC);"))
        self.assertTrue(GOVERNED_CHECK.search("SandboxManager::isCallerOrGovernedRestricted(DOM_EMBEDDED_LOGIC)"))
        self.assertTrue(DECLARED.search("    static string add(string src) [dom=EMBEDDED_LOGIC] {"))
        self.assertTrue(DECLARED.search("    constructor() [dom=FILESYSTEM,EMBEDDED_LOGIC]"))
        self.assertFalse(DECLARED.search("    constructor() [dom=FILESYSTEM]"))
        self.assertTrue(MODULE_DOMAINS.match('    domains = "NETWORK,EMBEDDED_LOGIC";'))
        lines = ["    private static check(Program p,", "            int x) [dom=EMBEDDED_LOGIC] {"]
        self.assertEqual("check", declaring_function(lines, 1))
        self.assertEqual("create", declaring_function(["    public object sub create(*hash o) [dom=X] {"], 0))
        self.assertEqual("constructor", declaring_function(["    constructor(int a) [dom=X] {"], 0))
        self.assertEqual("launch", declaring_function(["    public hash<auto> launch(string s) [dom=X] {"], 0))
        self.assertEqual(["", "x"], code_lines("# isCallerRestricted(DOM_EMBEDDED_LOGIC)\nx"))


if __name__ == "__main__":
    unittest.main()
