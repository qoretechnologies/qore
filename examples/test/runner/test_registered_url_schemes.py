#!/usr/bin/env python3
"""Every URL scheme that a user module registers is a valid URL scheme (#8959).

parse_url() and the other URL parsers refuse a URL whose text before the first "://" is not a valid scheme (RFC 3986
section 3.1: a letter followed by letters, digits, '+', '-' or '.'), so a connection scheme that is not one cannot
be used in a connection URL: creating the connection raises PARSE-URL-ERROR.  This test scans the user modules in
qlib/ for the names given to ConnectionSchemeCache::registerScheme() and for the keys of the "schemes" hash and the
values of the "base_scheme_map" hash of a connection scheme, and checks each against the rule (ASCII only, as the
parser checks it independently of the locale).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]
QLIB = ROOT / "qlib"

# the scheme rule of RFC 3986 section 3.1 (ALPHA and DIGIT are ASCII, RFC 5234 appendix B.1)
SCHEME = re.compile(r"[A-Za-z][A-Za-z0-9+.-]*\Z")
# a call that registers a scheme; the name can be on the next line
REGISTER = re.compile(r"\bregisterScheme\s*\(\s*\"([^\"]*)\"", re.S)
# the "schemes" hash of a connection scheme, which has no nested hash
SCHEMES_HASH = re.compile(r"\"schemes\"\s*:\s*\{([^{}]*)\}", re.S)
# the "base_scheme_map" hash of a connection scheme: base scheme -> connection scheme
BASE_MAP_HASH = re.compile(r"\"base_scheme_map\"\s*:\s*\{([^{}]*)\}", re.S)
# a string key of a hash literal
HASH_KEY = re.compile(r"\"([^\"]*)\"\s*:")
# a string value of a hash literal
HASH_VALUE = re.compile(r":\s*\"([^\"]*)\"")
# a line comment, removed before the scan
COMMENT = re.compile(r"(?m)^\s*#.*$")


def source_files():
    """Returns the user module sources in qlib/"""
    return sorted(p for p in QLIB.rglob("*") if p.suffix in (".qm", ".qc") and p.is_file())


def registered_schemes(text):
    """Returns (scheme, what) for each scheme that the text registers or declares"""
    text = COMMENT.sub("", text)
    found = [(m.group(1), "registerScheme()") for m in REGISTER.finditer(text)]
    for m in SCHEMES_HASH.finditer(text):
        found += [(k, "\"schemes\" key") for k in HASH_KEY.findall(m.group(1))]
    for m in BASE_MAP_HASH.finditer(text):
        found += [(v, "\"base_scheme_map\" value") for v in HASH_VALUE.findall(m.group(1))]
    return found


def invalid_schemes(text):
    """Returns (scheme, what) for each registered or declared scheme that is not a valid URL scheme"""
    return [(s, what) for s, what in registered_schemes(text) if not SCHEME.match(s)]


class RegisteredUrlSchemesTest(unittest.TestCase):
    def test_rule(self):
        # the rule accepts the schemes of RFC 3986 and refuses text that is not one
        for s in ("http", "https", "onerecord", "svn+ssh", "a.b-c", "s3", "Z9"):
            self.assertIsNotNone(SCHEME.match(s), s)
        for s in ("", "1r", "1rs", "-x", "+x", ".x", "a_b", "a b", "a/b", "äx", "xä"):
            self.assertIsNone(SCHEME.match(s), s)

    def test_scan(self):
        # the scan finds a scheme in each form, also on the line after the call, and skips comments
        text = ('ConnectionSchemeCache::registerScheme("1r", X::ConnectionScheme);\n'
                'ConnectionSchemeCache::registerScheme(\n    "ok", X::ConnectionScheme);\n'
                '# ConnectionSchemeCache::registerScheme("2x", X::ConnectionScheme);\n'
                '"schemes": {\n    "1rs": True,\n    "good": True,\n},\n'
                '"base_scheme_map": {\n    "https": "1rs",\n    "http": "good",\n},\n')
        self.assertEqual([("1r", "registerScheme()"), ("ok", "registerScheme()"), ("1rs", "\"schemes\" key"),
                          ("good", "\"schemes\" key"), ("1rs", "\"base_scheme_map\" value"),
                          ("good", "\"base_scheme_map\" value")], registered_schemes(text))
        self.assertEqual([("1r", "registerScheme()"), ("1rs", "\"schemes\" key"),
                          ("1rs", "\"base_scheme_map\" value")], invalid_schemes(text))

    def test_scheme_map(self):
        """Check declarations, registrations and on-demand loaders together (#9837, #9840)."""
        modules = set()
        registered = set()
        declared = set()
        cache = QLIB / "ConnectionProvider" / "ConnectionSchemeCache.qc"
        mapping = cache.read_text().split("SchemeMap = {", 1)[1].split("};", 1)[0]
        entries = re.findall(r'"([^"]+)"\s*:\s*"([^"]+)"', COMMENT.sub("", mapping))
        self.assertEqual(len(entries), len(dict(entries)), "duplicate scheme in SchemeMap")

        for path in source_files():
            module = Path(path.relative_to(QLIB).parts[0]).stem
            modules.add(module)
            if path == cache:
                continue  # recursive calls in the implementation
            # Skip documentation examples, preserving inline text like the /v1/* route in SGLangRestClient.
            source = re.sub(r"(?ms)^\s*/\*.*?\*/", "", COMMENT.sub("", path.read_text()))
            if "MongoDbConnection::SrvScheme" in source:
                definition = (QLIB / module / "MongoDbConnection.qc").read_text()
                literal = re.search(r'const SrvScheme = ("[^"]+");', definition).group(1)
                source = source.replace("MongoDbConnection::SrvScheme", literal)
            for schemes in SCHEMES_HASH.findall(source):
                # AbstractConnection also constructs a per-instance scheme with getType() at runtime.
                declared.update((name, module) for name in HASH_KEY.findall(schemes))
            for arg in re.findall(r'ConnectionSchemeCache::register(?:Pending)?Scheme\s*\(\s*([^,)]+),', source):
                self.assertRegex(arg, r'^"[^"]+"$', str(path))
                registered.add((arg[1:-1], module))

        self.assertGreater(len({mod for _, mod in registered}), 100)
        self.assertIn(("connect", "ConnectDataProvider"), registered)
        # Optional modules from other repositories have no source here.
        self.assertSetEqual(registered, {(scheme, mod) for scheme, mod in entries if mod in modules})

        # ConnectionProvider initializes its own schemes in the cache directly (#9840).
        initial = cache.read_text().split(">> cache = {", 1)[1].split("};", 1)[0]
        builtins = {(name, "ConnectionProvider") for name in HASH_KEY.findall(initial)}
        self.assertIn(("https", "ConnectionProvider"), declared)
        self.assertIn(("sglangs", "SGLangRestClient"), declared)
        self.assertIn(("s3compatibles", "AwsRestClient"), declared)
        self.assertEqual(set(), declared - registered - builtins, "declared schemes without a registration")

    def test_qlib(self):
        errors = []
        count = 0
        for p in source_files():
            text = p.read_text(encoding="utf-8", errors="replace")
            count += len(REGISTER.findall(COMMENT.sub("", text)))
            for s, what in invalid_schemes(text):
                errors.append(f"{p.relative_to(ROOT)}: {what} {s!r} is not a valid URL scheme (RFC 3986 section "
                              "3.1: a letter followed by letters, digits, '+', '-' or '.'); URLs with it are refused")
        # the scan found the registrations: a change of the call that the pattern misses would pass silently
        self.assertGreater(count, 100, "registerScheme() calls found in qlib")
        self.assertEqual([], errors, "\n" + "\n".join(errors))


if __name__ == "__main__":
    unittest.main()
