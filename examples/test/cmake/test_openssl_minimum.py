#!/usr/bin/env python3
"""Verify the OpenSSL minimum of the Qore build (qore#8190) with CMAKE_EXECUTABLE (or cmake).

QUIC and HTTP/3 are always built and use only ngtcp2's ngtcp2_crypto_ossl backend, which needs the QUIC API of
OpenSSL 3.5, so OpenSSL 3.5 is the minimum: cmake/QoreCheckOpenSslVersion.cmake fails the configuration for an older
OpenSSL (or for a library that reports an older OpenSSL version, as LibreSSL and BoringSSL do) with a message that
names the version found, the minimum, the reason and OPENSSL_ROOT_DIR; CMakeLists.txt runs the check right after
finding OpenSSL; and the sources have no code paths or configuration checks left for older OpenSSL versions or for
features that OpenSSL 3.5 cannot be built without.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
SCRIPT = ROOT / "cmake" / "QoreCheckOpenSslVersion.cmake"

# configuration results and macros that only distinguished OpenSSL versions older than 3.5
REMOVED_MACROS = (
    "HAVE_OPENSSL_CONST", "HAVE_OPENSSL_HMAC_RV", "HAVE_OPENSSL_SHA512", "HAVE_OPENSSL_SHA", "HAVE_OPENSSL_MDC2",
    "NEED_SSL_CTX_NEW_CONST", "HAVE_X509_GET_SIGNATURE_NID", "HAVE_X509_GET0_SIGNATURE_CONST",
    "HAVE_X509_GET0_PUBKEY", "HAVE_OPENSSL_INIT_CRYPTO", "HAVE_SSL_SET_MAX_PROTO_VERSION", "HAVE_SSL_SET_HOSTFLAGS",
    "HAVE_SSL_SET1_HOST", "HAVE_EVP_MAC_CTX_NEW", "HAVE_SSL_READ_EX", "HAVE_BIO_METH_NEW", "HAVE_TLS_SERVER_METHOD",
    "HAVE_OPENSSL_ENGINE_H", "OPENSSL_3_PLUS", "OPENSSL_CONST", "OPENSSL_X509_GET0_SIGNATURE_CONST", "SSL_METHOD_CONST",
)

# macros that a preprocessor condition cannot depend on with OpenSSL 3.5 or later: OpenSSL 3.5 cannot be configured
# without SHA-2 or RSA (they are not in the @disablables of its Configure, so its configuration.h never defines
# OPENSSL_NO_SHA256, OPENSSL_NO_SHA512 or OPENSSL_NO_RSA), NO_MD2 is the OpenSSL 0.9 spelling of OPENSSL_NO_MD2, and
# SSL_OP_IGNORE_UNEXPECTED_EOF is defined since OpenSSL 3.0; the OPENSSL_NO_* macros of the features that OpenSSL 3.5
# can be built without (ex: OPENSSL_NO_MD2, OPENSSL_NO_MDC2, OPENSSL_NO_RC5, OPENSSL_NO_DSA) stay
DEAD_CONDITION_MACROS = (
    "OPENSSL_NO_SHA", "OPENSSL_NO_SHA0", "OPENSSL_NO_SHA1", "OPENSSL_NO_SHA256", "OPENSSL_NO_SHA512",
    "OPENSSL_NO_RSA", "NO_MD2", "SSL_OP_IGNORE_UNEXPECTED_EOF",
    # LibreSSL and BoringSSL are not supported (the configuration rejects them), so their macros are never defined
    "LIBRESSL_VERSION_NUMBER", "OPENSSL_IS_BORINGSSL",
)

# the lowest supported value of each version macro
MIN_VERSION = {"OPENSSL_VERSION_NUMBER": 0x30500000, "OPENSSL_VERSION_MAJOR": 3}
_MACRO = r"(OPENSSL_VERSION_NUMBER|OPENSSL_VERSION_MAJOR)"
# an integer literal with an optional suffix (ex: 0x30500000UL)
_INT = r"(0[xX][0-9a-fA-F]+|\d+)(?:[uU](?:ll|LL|[lL])?|(?:ll|LL|[lL])[uU]?)?\b"
_OP = r"(<=|>=|==|!=|<|>)"
_COMPARISON = re.compile(r"\b" + _MACRO + r"\s*" + _OP + r"\s*" + _INT + r"|\b" + _INT + r"\s*" + _OP + r"\s*" + _MACRO
                         + r"\b")
_PREREQ = re.compile(r"\bOPENSSL_VERSION_PREREQ\s*\(\s*(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*,\s*(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\s*\)")
# the minor and patch versions only mean something together with the major version
_PARTIAL = re.compile(r"\bOPENSSL_VERSION_(MINOR|PATCH)\b")
# OpenSSL 3.5 and later define all of these, so a test for them has a fixed result
_DEFINED = re.compile(r"\bdefined\s*\(?\s*OPENSSL_VERSION_(NUMBER|MAJOR|PREREQ)\b")
_IFDEF = re.compile(r"^\s*#\s*(?:ifdef|ifndef|elifdef|elifndef)\s+OPENSSL_VERSION_(NUMBER|MAJOR|PREREQ)\b")
_CONDITION = re.compile(r"^\s*#\s*(if|ifdef|ifndef|elif|elifdef|elifndef)\b")
# the operator that gives the same result with the operands swapped
_SWAPPED = {"<": ">", ">": "<", "<=": ">=", ">=": "<=", "==": "==", "!=": "!="}


# a single token in parentheses (ex: (0x30000000L) or (OPENSSL_VERSION_MAJOR)), which the preprocessor reads as the
# token itself
_PARENTHESIZED = re.compile(r"\(\s*([A-Za-z_]\w*|(?:0[xX][0-9a-fA-F]+|\d+)[uUlL]*)\s*\)")


_COMMENT = re.compile(r"/\*.*?\*/|//.*")


def _strip_comments(line):
    """Returns the line with its comments replaced by a space, as the preprocessor reads it (a comment between tokens
    must not hide a check)"""
    return _COMMENT.sub(" ", line)


def _unparenthesize(line):
    """Returns the line with the parentheses around single tokens replaced by spaces, also when nested; the spaces
    keep the token apart from a preceding identifier (ex: defined(X) becomes defined X)"""
    while True:
        unwrapped = _PARENTHESIZED.sub(r" \1 ", line)
        if unwrapped == line:
            return line
        line = unwrapped


def _int(literal):
    """Returns the value of an integer literal as the C preprocessor reads it (a leading 0 means octal), or None for
    an invalid octal literal"""
    if literal[:2] in ("0x", "0X"):
        return int(literal, 16)
    if len(literal) > 1 and literal[0] == "0":
        try:
            return int(literal, 8)
        except ValueError:
            return None
    return int(literal, 10)


def _fixed(op, value, low):
    """Returns True if <x> <op> <value> has the same result for every x >= low"""
    if op in ("<", ">="):
        return value <= low
    # <=, >, == and != change their result only at a value >= low
    return value < low


def dead_version_checks(line):
    """Returns the OpenSSL version checks in a line whose result is the same for every supported version (3.5 and
    later), and the uses of OPENSSL_VERSION_MINOR or OPENSSL_VERSION_PATCH in a preprocessor condition, which a human
    has to check (or which are written with OPENSSL_VERSION_NUMBER or OPENSSL_VERSION_PREREQ()); checks that tell
    supported versions apart (ex: OpenSSL 4) are allowed"""
    found = []
    line = _unparenthesize(_strip_comments(line))
    for m in _COMPARISON.finditer(line):
        if m.group(1):
            macro, op, value = m.group(1), m.group(2), _int(m.group(3))
        else:
            macro, op, value = m.group(6), _SWAPPED[m.group(5)], _int(m.group(4))
        # an invalid literal is reported for a human to check
        if value is None or _fixed(op, value, MIN_VERSION[macro]):
            found.append(m.group(0))
    for m in _PREREQ.finditer(line):
        # OPENSSL_VERSION_PREREQ(maj, min) is true for every version >= maj.min; an invalid literal is reported
        major, minor = _int(m.group(1)), _int(m.group(2))
        if major is None or minor is None or (major, minor) <= (3, 5):
            found.append(m.group(0))
    if _CONDITION.search(line):
        found.extend(m.group(0) for m in _PARTIAL.finditer(line))
        found.extend(m.group(0) for m in _DEFINED.finditer(line))
        found.extend(m.group(0) for m in _IFDEF.finditer(line))
    return found


def logical_lines(text):
    """Yields the line number and the text of each logical line, with the backslash-continued lines joined"""
    start = None
    parts = []
    for number, line in enumerate(text.splitlines(), 1):
        if start is None:
            start = number
        if line.endswith("\\"):
            parts.append(line[:-1])
            continue
        parts.append(line)
        yield start, " ".join(parts)
        start = None
        parts = []
    if parts:
        yield start, " ".join(parts)


_REMOVED = re.compile(r"\b(" + "|".join(REMOVED_MACROS) + r")\b")
_DEAD_CONDITION = re.compile(_CONDITION.pattern + r".*\b(" + "|".join(DEAD_CONDITION_MACROS) + r")\b")
# the digests of OpenSSL's legacy provider that a library can declare in its headers but not export (ex: the system
# OpenSSL of Fedora does not export EVP_mdc2()): they are fetched by name at run time, never referenced at link time
_LEGACY_DIGEST_CALL = re.compile(r"\bEVP_(md2|md4|mdc2|ripemd160)\s*\(")


def scan_source(text):
    """Returns the line number and text of the logical lines that use a removed macro, depend on a macro that
    OpenSSL 3.5 always or never defines, check the OpenSSL version with a fixed result, or reference a legacy digest
    at link time"""
    found = []
    for number, line in logical_lines(text):
        # comments are no code: a macro named in one is no use, and one between tokens must not hide a use
        code = _strip_comments(line)
        if _REMOVED.search(code) or _DEAD_CONDITION.search(code) or dead_version_checks(code) \
                or _LEGACY_DIGEST_CALL.search(code):
            found.append((number, line))
    return found


class OpenSslVersionCheckTest(unittest.TestCase):
    def setUp(self):
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        directory = tempfile.TemporaryDirectory(prefix="qore-openssl-minimum-")
        self.addCleanup(directory.cleanup)
        self.dir = Path(directory.name)

    def check(self, version, include_dir="/opt/fake-openssl/include"):
        """Runs qore_check_openssl_version() in script mode; returns the result and its output with the line
        breaks that CMake adds to wrapped messages removed"""
        driver = self.dir / "driver.cmake"
        driver.write_text(f'include("{SCRIPT.as_posix()}")\n'
                          'qore_check_openssl_version("${TEST_VERSION}" "${TEST_INCLUDE_DIR}")\n'
                          'message(STATUS "QORE-OPENSSL-CHECK-PASSED")\n')
        result = subprocess.run([CMAKE, f"-DTEST_VERSION={version}", f"-DTEST_INCLUDE_DIR={include_dir}", "-P",
                                 str(driver)], capture_output=True, text=True, timeout=60)
        return result, " ".join((result.stdout + result.stderr).split())

    def test_script_exists(self):
        self.assertTrue(SCRIPT.is_file(), f"{SCRIPT} is missing")

    def test_older_versions_are_rejected(self):
        # 2.0.0 is what LibreSSL reports (OPENSSL_VERSION_NUMBER 0x20000000L), 1.1.1 what BoringSSL reports
        for version in ("3.4.1", "3.4.0", "3.0.13", "3.0", "1.1.1w", "1.1.1", "2.0.0", "0.9.8zh"):
            with self.subTest(version=version):
                result, output = self.check(version)
                self.assertNotEqual(0, result.returncode, output)
                self.assertNotIn("QORE-OPENSSL-CHECK-PASSED", output)
                self.assertIn(f"OpenSSL {version} was found in /opt/fake-openssl/include", output)
                self.assertIn("requires OpenSSL 3.5 or later", output)
                self.assertIn("ngtcp2_crypto_ossl", output)
                self.assertIn("QUIC and HTTP/3", output)
                self.assertIn("LibreSSL, BoringSSL and quictls are not supported", output)
                self.assertIn("OPENSSL_ROOT_DIR", output)

    def test_unknown_version_is_rejected(self):
        result, output = self.check("")
        self.assertNotEqual(0, result.returncode, output)
        self.assertNotIn("QORE-OPENSSL-CHECK-PASSED", output)
        self.assertIn("the version of the OpenSSL found in /opt/fake-openssl/include could not be determined",
                      output)
        self.assertIn("requires OpenSSL 3.5 or later", output)
        self.assertIn("OPENSSL_ROOT_DIR", output)

    def test_supported_versions_are_accepted(self):
        for version in ("3.5.0", "3.5", "3.5.4", "3.6.0", "3.10.1", "4.0.0"):
            with self.subTest(version=version):
                result, output = self.check(version)
                self.assertEqual(0, result.returncode, output)
                self.assertIn("QORE-OPENSSL-CHECK-PASSED", output)
                self.assertNotIn("requires OpenSSL 3.5 or later", output)


class OpenSslMinimumSourceTest(unittest.TestCase):
    maxDiff = None

    def test_configuration_runs_the_check_after_finding_openssl(self):
        source = (ROOT / "CMakeLists.txt").read_text()
        match = re.search(r'^find_package\(OpenSSL REQUIRED\)\n'
                          r'include\("\$\{CMAKE_SOURCE_DIR\}/cmake/QoreCheckOpenSslVersion\.cmake"\)\n'
                          r'qore_check_openssl_version\("\$\{OPENSSL_VERSION\}" "\$\{OPENSSL_INCLUDE_DIR\}"\)\n',
                          source, re.M)
        self.assertIsNotNone(match, "CMakeLists.txt does not check the OpenSSL version after finding OpenSSL")
        # there is only one place where Qore finds OpenSSL
        self.assertEqual(1, len(re.findall(r'find_package\s*\(\s*OpenSSL\b', source)))

    def test_no_checks_for_older_openssl_versions(self):
        paths = [ROOT / "cmake" / "unix-config.h.cmake", ROOT / "cmake" / "QoreMacrosIntern.cmake"]
        for directory in ("lib", "include"):
            for suffix in ("*.cpp", "*.h", "*.qpp", "*.c", "*.ypp", "*.lpp"):
                paths.extend((ROOT / directory).rglob(suffix))
        found = []
        for path in paths:
            for number, line in scan_source(path.read_text(errors="replace")):
                found.append(f"{path.relative_to(ROOT)}:{number}: {line.strip()}")
        self.assertEqual([], found)

    def test_version_check_classification(self):
        for line in ("#if OPENSSL_VERSION_NUMBER < 0x30000000L", "#if OPENSSL_VERSION_NUMBER >= 0x10101000L",
                     "#if defined(DEBUG) && OPENSSL_VERSION_NUMBER >= 0x30400000",
                     "#if defined(OPENSSL_VERSION_MAJOR) && OPENSSL_VERSION_MAJOR >= 3",
                     "#if !defined(OPENSSL_VERSION_MAJOR) || OPENSSL_VERSION_MAJOR < 3",
                     "#if OPENSSL_VERSION_MAJOR > 2",
                     "#if 0x10100000L <= OPENSSL_VERSION_NUMBER", "#if OPENSSL_VERSION_PREREQ(3, 0)",
                     "#if OPENSSL_VERSION_PREREQ(3,5)",
                     # comparisons at exactly 3.5 whose result is the same for every supported version
                     "#if OPENSSL_VERSION_NUMBER >= 0x30500000L", "#if OPENSSL_VERSION_NUMBER < 0x30500000L",
                     "#if 0x30500000L <= OPENSSL_VERSION_NUMBER", "#if 0x30500000L > OPENSSL_VERSION_NUMBER",
                     "#if OPENSSL_VERSION_NUMBER > 0x304000ffL", "#if OPENSSL_VERSION_NUMBER != 0x30000000L",
                     "#if OPENSSL_VERSION_NUMBER == 0x30000000L", "#if OPENSSL_VERSION_NUMBER <= 0x304fffffL",
                     # integer suffixes
                     "#if OPENSSL_VERSION_NUMBER >= 0x10101000UL", "#if OPENSSL_VERSION_NUMBER < 0x30000000U",
                     "#if OPENSSL_VERSION_NUMBER >= 0x10101000LL", "#if OPENSSL_VERSION_NUMBER >= 0x10101000ULL",
                     "#if OPENSSL_VERSION_NUMBER >= 0x10101000ul", "#if 0x10100000LU <= OPENSSL_VERSION_NUMBER",
                     # literals with a leading 0 are octal: 01000000000 is 0x8000000, below 3.5; 08 is invalid and
                     # is reported for a human to check
                     "#if OPENSSL_VERSION_MAJOR >= 03", "#if OPENSSL_VERSION_MAJOR < 003",
                     "#if OPENSSL_VERSION_NUMBER < 01000000000", "#if OPENSSL_VERSION_MAJOR >= 08",
                     # single tokens in parentheses, also nested
                     "#if OPENSSL_VERSION_NUMBER >= (0x10101000L)", "#if (OPENSSL_VERSION_MAJOR) >= 3",
                     "#if ((OPENSSL_VERSION_NUMBER)) < ( 0x30000000UL )",
                     "#if defined(DEBUG) && (OPENSSL_VERSION_NUMBER >= (0x10101000L))",
                     # tests of a macro that OpenSSL 3.5 and later always define, and uses of the minor or patch
                     # version as the argument of defined
                     "#if defined(OPENSSL_VERSION_MAJOR)", "#ifdef OPENSSL_VERSION_NUMBER",
                     "#elif !defined OPENSSL_VERSION_PREREQ", "#ifndef OPENSSL_VERSION_NUMBER",
                     "#if defined(OPENSSL_VERSION_MINOR)", "#if defined(OPENSSL_VERSION_PATCH) && X",
                     "#if OPENSSL_VERSION_PREREQ(3, 08)", "#if OPENSSL_VERSION_PREREQ(0x3, 0)",
                     "#if OPENSSL_VERSION_PREREQ(3, 0x5)", "#elifdef OPENSSL_VERSION_MAJOR",
                     "#elifndef OPENSSL_VERSION_PREREQ",
                     # comments between tokens
                     "#if OPENSSL_VERSION_NUMBER /* 1.1.1 */ >= 0x10101000L", "#if defined/**/OPENSSL_VERSION_NUMBER",
                     # the minor and patch versions only mean something with the major version: they are reported
                     # for a human to check, or to be written with OPENSSL_VERSION_NUMBER or OPENSSL_VERSION_PREREQ()
                     "#if OPENSSL_VERSION_MAJOR == 3 && OPENSSL_VERSION_MINOR < 5", "#if OPENSSL_VERSION_MINOR >= 5",
                     "#elif OPENSSL_VERSION_PATCH > 1"):
            with self.subTest(line=line):
                self.assertNotEqual([], dead_version_checks(line))
        for line in ("#if OPENSSL_VERSION_NUMBER >= 0x40000000L", "#if OPENSSL_VERSION_NUMBER < 0x30600000L",
                     "#if OPENSSL_VERSION_MAJOR >= 4", "#if OPENSSL_VERSION_MAJOR < 4", "#if OPENSSL_VERSION_MAJOR > 3",
                     "#if OPENSSL_VERSION_PREREQ(3, 6)", "#if OPENSSL_VERSION_PREREQ(4, 0)",
                     "// OpenSSL 3.6.5 stopped doing that",
                     # comparisons at exactly 3.5 whose result depends on the patch release
                     "#if OPENSSL_VERSION_NUMBER > 0x30500000L", "#if OPENSSL_VERSION_NUMBER <= 0x30500000L",
                     "#if OPENSSL_VERSION_NUMBER == 0x30500000L", "#if OPENSSL_VERSION_NUMBER != 0x30500000UL",
                     "#if 0x30500000L < OPENSSL_VERSION_NUMBER", "#if OPENSSL_VERSION_NUMBER < 0x40000000ULL",
                     "#if OPENSSL_VERSION_NUMBER >= 0x30600000LU",
                     # the major version tells 3.x from 4.x
                     "#if OPENSSL_VERSION_MAJOR == 3", "#if OPENSSL_VERSION_MAJOR != 3",
                     "#if OPENSSL_VERSION_MAJOR >= 04", "#if OPENSSL_VERSION_MAJOR < 04",
                     # a check written in a trailing comment is no check
                     "#if OPENSSL_VERSION_MAJOR >= 4 // was OPENSSL_VERSION_NUMBER >= 0x10101000L",
                     "#if X /* OPENSSL_VERSION_PREREQ(3, 0) */",
                     # parenthesized operands of checks that tell supported versions apart
                     "#if (OPENSSL_VERSION_MAJOR) >= (4)", "#if OPENSSL_VERSION_NUMBER >= (0x40000000L)",
                     "#if OPENSSL_VERSION_PREREQ((3), (6))"):
            with self.subTest(line=line):
                self.assertEqual([], dead_version_checks(line))

    def test_source_scan(self):
        source = "\n".join((
            "#if 1",                                              # 1
            "#elifdef OPENSSL_NO_SHA256",                         # 2: flagged
            "#elifndef NO_MD2",                                   # 3: flagged
            "#elifdef OPENSSL_NO_MDC2",                           # 4: OpenSSL 3.5 can be built without MDC2
            "#if defined(DEBUG) && \\",                           # 5: flagged with its continuation line
            "    !defined(OPENSSL_NO_RSA)",                       # 6
            "#if defined(DEBUG) \\",                              # 7: flagged with its continuation lines
            "    && OPENSSL_VERSION_NUMBER \\",                     # 8
            "    >= 0x10101000L",                                 # 9
            "#if OPENSSL_VERSION_NUMBER >= 0x40000000L \\",       # 10: an OpenSSL 4 check is allowed
            "    && !defined(OPENSSL_NO_MD2)",                    # 11
            "#  ifndef  OPENSSL_NO_SHA512",                       # 12: flagged
            "// OPENSSL_NO_RSA cannot be defined",                # 13: a comment
            "#ifdef LIBRESSL_VERSION_NUMBER",                     # 14: flagged: LibreSSL is not supported
            "#if defined(OPENSSL_IS_BORINGSSL)",                  # 15: flagged: BoringSSL is not supported
            "// LibreSSL and BoringSSL are rejected",             # 16: a comment
            "#if OPENSSL_VERSION_NUMBER >= 0x40000000L // was OPENSSL_VERSION_NUMBER >= 0x10101000L",  # 17: no check
            "#if X // OPENSSL_NO_SHA256 cannot be defined",       # 18: the comment names the macro
            "#if X /* LibreSSL: LIBRESSL_VERSION_NUMBER */",      # 19: the comment names the macro
            "#/**/if defined(LIBRESSL_VERSION_NUMBER)",           # 20: flagged: the comment is no token
            "int x; // HAVE_OPENSSL_INIT_CRYPTO was removed",     # 21: a removed macro named in a comment
            "#endif",                                             # 22
            "md = EVP_mdc2();",                                   # 23: flagged: referenced at link time
            "dh.doDigest(err, EVP_md2 (), xsink);",               # 24: flagged: referenced at link time
            "md = q_lookup_digest(\"MDC2\");",                    # 25: fetched by name at run time
            "// EVP_mdc2() is not exported by every OpenSSL",     # 26: a comment
            "md = EVP_md5();",                                    # 27: a default digest
            "md = EVP_ripemd160();",                              # 28: flagged: referenced at link time
            "md = EVP_md4();",                                    # 29: flagged: referenced at link time
        ))
        self.assertEqual([2, 3, 5, 7, 12, 14, 15, 20, 23, 24, 28, 29], [number for number, _ in scan_source(source)])


if __name__ == "__main__":
    unittest.main()
