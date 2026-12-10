#!/usr/bin/env python3
"""The functional domains of builtin variants that calls fixed at parse time check against the calling code (qore#9153).

A call whose builtin variant was fixed when the code was parsed was checked against the options of the code's Program
then; module code that a sandboxed caller calls runs with the caller's restrictions too, which only a check of the
call can see.  The domains in QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS (include/qore/intern/Function.h) are checked
at each such call as for a variant found at run time; every other domain must be checked where its use is (a policy
of the governing sandbox, a check of the calling code in the builtin code), or be listed as open with the reason.

These tests scan the attribute lists (``[...]`` before the body, also of signatures over several lines) of the
functions and methods of the qpp files of the library (lib/*.qpp) and of the modules (modules/*/src/*.qpp) for their
domains (``dom=``), and fail:

- for a domain that DOMAINS below does not classify, and for an entry of DOMAINS that no variant has any more;
- if the domains classified as "mask" are not those of QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS;
- for each builtin variant of a domain of the mask that is not a no-op (``NOOP``, ``RUNTIME_NOOP``) and is missing from
  the variants that the inventory tests call from library module code for a restricted, sandboxed caller (INVENTORIES
  below: one ``"<name>(<parameter types>)"`` key per variant, in the inventory of the library or of the module whose
  qpp file declares the variant), and for each key there that no variant has;
- for a class (``qclass``) that declares a domain of the mask: the check covers the variants, not the classes.

So a new builtin variant of a checked domain gets a test that its fixed call is refused to such a caller, and a new
domain must be classified.
"""

import pathlib
import re
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]
MASK_HEADER = ROOT / "include" / "qore" / "intern" / "Function.h"
#! the library modules of the inventory tests: one for the library, one for each module with variants of a checked
#! domain
INVENTORIES = [
    ROOT / "examples" / "test" / "qore" / "security" / "fixed-variant-external-info" / "lib"
    / "FixedVariantInventory.qm",
    ROOT / "modules" / "i18n" / "test" / "fixed-variant-external-info" / "FixedVariantInventoryI18n.qm",
    ROOT / "modules" / "dataframe" / "test" / "fixed-variant-external-info" / "FixedVariantInventoryDataFrame.qm",
]

#! the classification of each domain of a builtin variant: "mask" for the domains that a fixed call checks against the
#! calling code, "control: <the check>" for those checked where their use is, "open: <reason>" for those that are not
#! checked for module code that runs for a restricted caller, "none" for the attributes that are no restriction
DOMAINS = {
    "EXTERNAL_INFO": "mask",
    "UNCONTROLLED_API": "control: check_sandbox_uncontrolled_api() applies the uncontrolled-API policy of the "
        "governing sandbox to fixed variants",
    "FILESYSTEM": "control: the file-system policy of the governing sandbox, checked in the builtin code",
    "NETWORK": "control: the network policy of the governing sandbox, checked in the builtin code",
    "PROCESS": "control: qore_check_process_control() in the builtin code refuses code that a restricting sandbox "
        "governs or that acts for it",
    "EXTERNAL_PROCESS": "control: the process-control checks of the builtin code refuse sandboxed callers",
    "DATABASE": "control: the datasource policy of the governing sandbox",
    "TERMINAL_IO": "control: the terminal checks of the builtin code refuse sandboxed callers",
    "THREAD_INFO": "open: information about the threads of the process (gettid(), num_threads(), thread_list()); "
        "no external information of the host",
    "THREAD_CONTROL": "open: thread state and information calls (set_thread_name(), get_all_thread_call_stacks()); "
        "threads that a sandboxed caller starts are limited by the sandbox",
    "THREAD_CLASS": "open: the synchronization objects of the code that creates them",
    "MODULES": "open: load_module() of library code loads a module into the module's own Program",
    "LOCALE_CONTROL": "open: the time zone of the calling thread only",
    "EMBEDDED_LOGIC": "open: library modules that parse code for their callers declare the domain (qore#9125)",
    "DEBUGGER": "none: a positive domain (PO_ALLOW_DEBUGGER): the restrictions of a caller do not remove it",
    "INJECTION": "none: a positive domain (PO_ALLOW_INJECTION): the restrictions of a caller do not remove it",
    "IN_MODULE": "none: the attribute of module code, no restriction",
    "DEFAULT": "none: no domain",
}

ATTR_RE = re.compile(r"\[([^\[\]]*)\]\s*\{")
FLAG_RE = re.compile(r"flags\s*=\s*([A-Z_,\s]+)")
DOM_RE = re.compile(r"dom\s*=\s*([A-Z_,\s]*)")
NOOP_FLAGS = {"NOOP", "RUNTIME_NOOP"}


def split_top(text, sep=","):
    """Splits text at sep outside of brackets and quotes."""
    parts, depth, cur, quote = [], 0, [], None
    for ch in text:
        if quote:
            cur.append(ch)
            if ch == quote:
                quote = None
            continue
        if ch in "\"'":
            quote = ch
        elif ch in "(<[{":
            depth += 1
        elif ch in ")>]}":
            depth -= 1
        elif ch == sep and depth == 0:
            parts.append("".join(cur))
            cur = []
            continue
        cur.append(ch)
    if "".join(cur).strip():
        parts.append("".join(cur))
    return parts


def param_type(param):
    """Returns the type of a parameter declaration such as ``softint uid = 0`` or ``*string node``."""
    decl = param.split("=", 1)[0].strip()
    words = decl.split()
    if len(words) < 2:
        return decl
    return " ".join(words[:-1])


def signature_before(text, end):
    """Returns (name, parameter types) of the signature that ends at text[end] (the '[' of its attribute list)."""
    head = text[:end].rstrip()
    if not head.endswith(")"):
        return None
    depth, i = 0, len(head) - 1
    while i >= 0:
        if head[i] == ")":
            depth += 1
        elif head[i] == "(":
            depth -= 1
            if depth == 0:
                break
        i -= 1
    if i < 0:
        return None
    params = head[i + 1:len(head) - 1]
    m = re.search(r"([A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*)\s*$", head[:i])
    if not m:
        return None
    types = tuple(param_type(p) for p in split_top(params) if p.strip() and p.strip() != "...")
    return m.group(1), types


def scan_variants():
    """Returns a list of (path, name, parameter types, domains, flags) of the qpp variants with attribute lists."""
    files = sorted((ROOT / "lib").glob("*.qpp")) + sorted((ROOT / "modules").glob("*/src/*.qpp"))
    result = []
    for path in files:
        text = path.read_text(errors="replace")
        for m in ATTR_RE.finditer(text):
            attrs = m.group(1)
            dm = DOM_RE.search(attrs)
            if not dm:
                continue
            sig = signature_before(text, m.start())
            if not sig:
                continue
            doms = {d.strip() for d in dm.group(1).split(",") if d.strip()}
            fm = FLAG_RE.search(attrs)
            flags = {f.strip() for f in fm.group(1).split(",") if f.strip()} if fm else set()
            result.append((path.relative_to(ROOT), sig[0], sig[1], doms, flags))
    return result


def variant_key(name, types):
    return "%s(%s)" % (name, ", ".join(types))


def mask_domains():
    text = MASK_HEADER.read_text()
    m = re.search(r"#define\s+QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS\s+\(([^)]*)\)", text)
    if not m:
        return None
    return {d.strip()[len("QDOM_"):] for d in m.group(1).split("|") if d.strip()}


def inventory_keys(path):
    return re.findall(r'^\s*"([^"]+\([^"]*\))"\s*:', path.read_text(), re.M)


def inventory_for(path):
    """Returns the inventory of the variants of the qpp file path (relative to ROOT)."""
    parts = path.parts
    if parts[0] == "modules":
        for inv in INVENTORIES:
            if inv.relative_to(ROOT).parts[:2] == parts[:2]:
                return inv
        return None
    return INVENTORIES[0]


class FixedVariantDomainInventoryTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.variants = scan_variants()

    def test_scan_finds_variants(self):
        # the scan must find the variants of the domains that the classification names
        self.assertGreater(len(self.variants), 400)
        names = {v[1] for v in self.variants}
        for name in ("getenv", "Qore::getenv", "SSLTrustStore::getStoreCount", "getaddrinfo"):
            if name in names:
                break
        else:
            self.fail("the scan finds none of the known variants of the external-information domain")

    def test_domains_classified(self):
        found = set()
        for path, name, types, doms, flags in self.variants:
            for d in doms:
                found.add(d)
                self.assertIn(d, DOMAINS, "%s: %s: domain %s is not classified in DOMAINS" %
                    (path, variant_key(name, types), d))
        for d in DOMAINS:
            self.assertIn(d, found, "DOMAINS classifies %s, which no variant has" % d)
        for d, c in DOMAINS.items():
            self.assertRegex(c, r"^(mask|control: .+|open: .+|none: .+)$", "the classification of %s" % d)

    def test_mask_matches_classification(self):
        mask = mask_domains()
        self.assertIsNotNone(mask, "QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS is not defined in %s" % MASK_HEADER)
        self.assertEqual({d for d, c in DOMAINS.items() if c == "mask"}, mask)

    def test_inventory_covers_checked_variants(self):
        mask = {d for d, c in DOMAINS.items() if c == "mask"}
        expected = {inv: set() for inv in INVENTORIES}
        for path, name, types, doms, flags in self.variants:
            if doms & mask and not flags & NOOP_FLAGS:
                inv = inventory_for(path)
                self.assertIsNotNone(inv, "%s: %s: no inventory test for the module" %
                    (path, variant_key(name, types)))
                expected[inv].add(variant_key(name, types))
        for inv in INVENTORIES:
            keys = inventory_keys(inv)
            rel = inv.relative_to(ROOT)
            self.assertEqual(len(keys), len(set(keys)), "duplicate keys in %s" % rel)
            self.assertEqual(sorted(expected[inv] - set(keys)), [], "variants of a checked domain that %s does not "
                "call" % rel)
            self.assertEqual(sorted(set(keys) - expected[inv]), [], "keys of %s that no variant of a checked domain "
                "has" % rel)

    def test_no_class_of_checked_domain(self):
        mask = {d for d, c in DOMAINS.items() if c == "mask"}
        files = sorted((ROOT / "lib").glob("*.qpp")) + sorted((ROOT / "modules").glob("*/src/*.qpp"))
        for path in files:
            for m in re.finditer(r"^\s*qclass\s+(\w+)[^\[]*\[([^\]]*)\]", path.read_text(errors="replace"), re.M):
                dm = DOM_RE.search(m.group(2))
                doms = {d.strip() for d in dm.group(1).split(",") if d.strip()} if dm else set()
                self.assertEqual(set(), doms & mask, "%s: class %s declares a checked domain" %
                    (path.relative_to(ROOT), m.group(1)))


class ParserTest(unittest.TestCase):
    def test_signature(self):
        text = "*string getaddrinfo(*string node,\n    *softstring service, softint family = AF_UNSPEC) [dom=X] {"
        self.assertEqual(("getaddrinfo", ("*string", "*softstring", "softint")),
            signature_before(text, text.index("[")))

    def test_method_signature(self):
        text = "static int SSLTrustStore::getStoreCount() [flags=RET_VALUE_ONLY;dom=EXTERNAL_INFO] {"
        self.assertEqual(("SSLTrustStore::getStoreCount", ()), signature_before(text, text.index("[")))

    def test_hash_type(self):
        text = "nothing f(hash<string, int> h, list<auto> l) [dom=X] {"
        self.assertEqual(("f", ("hash<string, int>", "list<auto>")), signature_before(text, text.index("[")))


if __name__ == "__main__":
    unittest.main()
