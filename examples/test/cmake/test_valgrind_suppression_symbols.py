"""Keep the libqore function names in the Linux Valgrind suppressions in sync with a debug build."""

import fnmatch
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]
SUPPRESSIONS = ROOT / "examples/test/valgrind.supp"
# The library frames in this file belong to LLVM, to ICU (system ICU and V8/libnode's bundled ICU, qore#9171), to
# Cyrus SASL (libsasl2 and its GS2 plugin, qore#8556), to the allocator that valgrind replaces (malloc, calloc and
# operator new, _Znwm), and to glibc (__pthread_once_slow of libc and _dl_init of the dynamic linker, in the entries of
# the libraries that __libc_freeres() unloads, qore#8693). Match LLVM's and ICU's namespaces, not mentions of LLVM in
# argument types: optimizeModule takes an llvm::Module but is a file-local function in libqore.
LLVM_FUNCTION = re.compile(r"^_ZN[rVKRO]*4llvm")
ICU_FUNCTION = re.compile(r"^_ZN[rVKRO]*(?:3icu(?=[0-9])|[0-9]+icu_[0-9]+(?=[0-9*])|\?icu\*(?=[0-9]))")
FOREIGN_FUNCTION = re.compile(r"^(?:malloc|calloc|_Znwm|__pthread_once_slow|_dl_init|sasl_client_[a-z_]+"
                              r"|gs2_client_[a-z_]+)$")


ICU_PLURAL_RULES_ENTRY = "icu-unified-cache-plural-rules"
EXPECTED_ICU_PLURAL_RULES_BODY = [
    "Memcheck:Leak",
    "match-leak-kinds: possible",
    "fun:malloc",
    "...",
    "fun:_ZN?icu*13UnicodeString8allocateEi*",
    "...",
    "fun:_ZN?icu*16PluralRuleParser5parseERKNS_13UnicodeStringEPNS_11PluralRulesER10UErrorCode*",
    "...",
    "fun:_ZN?icu*11PluralRules17internalForLocaleERKNS_6LocaleE11UPluralTypeR10UErrorCode*",
    "...",
    "fun:_ZNK?icu*14LocaleCacheKeyINS_17SharedPluralRulesEE12createObjectEPKvR10UErrorCode*",
    "...",
    "fun:_ZNK?icu*12UnifiedCache4_getERKNS_12CacheKeyBaseERPKNS_12SharedObjectEPKvR10UErrorCode*",
    "...",
    "fun:_ZN?icu*11PluralRules20createSharedInstanceERKNS_6LocaleE11UPluralTypeR10UErrorCode*",
]


def suppression_entries(source):
    """Parse valgrind.supp into a dict mapping entry name -> list of non-comment body lines.

    Raises ValueError if an entry name appears more than once.
    """
    entries = {}
    entry = None
    body = []
    for raw_line in source.splitlines():
        line = raw_line.partition("#")[0].strip()
        if not line:
            continue
        if line == "{":
            entry = ""
            body = []
        elif line == "}":
            if entry:
                if entry in entries:
                    raise ValueError(f"duplicate suppression entry {entry!r}")
                entries[entry] = body
            entry = None
            body = []
        elif entry == "":
            entry = line
        elif entry is not None:
            body.append(line)
    return entries


def check_icu_plural_rules_entry(source):
    """Return an error string if the icu-unified-cache-plural-rules entry is missing, duplicated, or loosened, else None."""
    try:
        entries = suppression_entries(source)
    except ValueError as exc:
        return str(exc)
    if ICU_PLURAL_RULES_ENTRY not in entries:
        return f"missing suppression entry {ICU_PLURAL_RULES_ENTRY!r}"
    actual = entries[ICU_PLURAL_RULES_ENTRY]
    if actual != EXPECTED_ICU_PLURAL_RULES_BODY:
        return (f"{ICU_PLURAL_RULES_ENTRY} body drifted from pinned leak kind / frames:\n"
                f"expected: {EXPECTED_ICU_PLURAL_RULES_BODY!r}\n"
                f"actual:   {actual!r}")
    return None


def qore_frames(source):
    entry = None
    for raw_line in source.splitlines():
        line = raw_line.partition("#")[0].strip()
        if not line:
            continue
        if line == "{":
            entry = ""
        elif line == "}":
            entry = None
        elif entry == "":
            entry = line
        elif entry and line.startswith("fun:"):
            frame = line[4:]
            if not LLVM_FUNCTION.match(frame) and not ICU_FUNCTION.match(frame) and not FOREIGN_FUNCTION.match(frame):
                yield entry, frame


def stale_frames(source, library):
    frames = list(qore_frames(source))
    missing = {frame for _, frame in frames}
    # Valgrind accepts * and ? in a frame pattern. Literal brackets are common in C++ names.
    patterns = {frame: re.compile(fnmatch.translate(frame.replace("[", "[[]")))
                for frame in missing if "*" in frame or "?" in frame}
    with subprocess.Popen(["nm", "-P", "-p", "--defined-only", str(library)],
                          stdout=subprocess.PIPE, text=True, errors="replace") as nm:
        for line in nm.stdout:
            fields = line.split(None, 2)
            if len(fields) >= 2 and fields[1] in {"t", "T", "W", "i", "I"}:
                symbol = fields[0]
                missing.discard(symbol)
                for pattern in list(patterns):
                    if patterns[pattern].fullmatch(symbol):
                        missing.discard(pattern)
                        del patterns[pattern]
        if nm.wait():
            raise RuntimeError(f"nm failed to read {library}")
    return [f"{entry}: fun:{frame}" for entry, frame in frames if frame in missing]


def build_type(build):
    """Returns the CMAKE_BUILD_TYPE of the CMake build tree build, or None if it has no CMakeCache.txt."""
    try:
        cache = (build / "CMakeCache.txt").read_text(errors="replace")
    except FileNotFoundError:
        return None
    match = re.search(r"(?m)^CMAKE_BUILD_TYPE(?::[^=]*)?=(.*)$", cache)
    return match.group(1).strip() if match else ""


def non_debug_build_reason(build):
    """Returns why the suppression frames are not checked against the build tree build, or None to check them.

    The frames are checked against a Debug build (CMAKE_BUILD_TYPE "Debug" in any case; CI's build.sh gives "debug") and
    against a tree without a CMakeCache.txt, whose type is unknown.
    """
    kind = build_type(build)
    if kind is None or kind.lower() == "debug":
        return None
    return f"{build} is a {kind or 'default'} build, not the debug build the suppressions are for"


class QoreFramesTest(unittest.TestCase):
    def test_foreign_frames_are_not_libqore_frames(self):
        source = """{
            sasl-fixture
            Memcheck:Leak
            match-leak-kinds: definite
            fun:malloc
            fun:gs2_client_plug_init
            fun:sasl_client_add_plugin
            fun:sasl_client_init
            fun:_ZN4llvm11PassBuilder7exampleEv
            fun:_ZN?icu*13UnicodeString8allocateEi*
            fun:_ZNK?icu*12UnifiedCache4_getERKNS_12CacheKeyBaseERPKNS_12SharedObjectEPKvR10UErrorCode*
            fun:_ZN3icu13UnicodeString8allocateEi
            fun:_ZN6icu_7813UnicodeString8allocateEi
            fun:_ZN10icu_helper3fooEv
            fun:qore_frame
        }"""
        self.assertEqual(list(qore_frames(source)),
                         [("sasl-fixture", "_ZN10icu_helper3fooEv"), ("sasl-fixture", "qore_frame")])

    def test_glibc_and_allocator_frames_are_not_libqore_frames(self):
        # the frames of the qore#8693 entries: only the exact names are foreign, not names that contain them
        source = """{
            freeres-fixture
            Memcheck:Leak
            match-leak-kinds: definite,indirect
            fun:calloc
            fun:_Znwm
            fun:__pthread_once_slow
            fun:_dl_init
            fun:_dl_init_qore
            fun:qore_calloc
            fun:_Znwm_helper
            fun:*alloc
        }"""
        self.assertEqual(list(qore_frames(source)),
                         [("freeres-fixture", "_dl_init_qore"), ("freeres-fixture", "qore_calloc"),
                          ("freeres-fixture", "_Znwm_helper"), ("freeres-fixture", "*alloc")])

    def test_checked_in_freeres_entries_have_no_libqore_frames(self):
        entries = suppression_entries(SUPPRESSIONS.read_text())
        names = [name for name in entries if name.endswith("-unloaded-by-libc-freeres")
                 or name.endswith("-unloaded-by-libc-freeres-anonymous")]
        self.assertEqual(sorted(names), sorted([
            "onnxruntime-1.24-ctor-pthread-once-calloc-unloaded-by-libc-freeres",
            "onnxruntime-1.24-ctor-pthread-once-calloc-unloaded-by-libc-freeres-anonymous",
            "onnxruntime-1.24-ctor-new-unloaded-by-libc-freeres",
            "libgomp-1-ctor-malloc-unloaded-by-libc-freeres",
            "libgomp-1-ctor-calloc-unloaded-by-libc-freeres",
        ]))
        self.assertEqual([frame for entry, frame in qore_frames(SUPPRESSIONS.read_text()) if entry in names], [])


class BuildTypeTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory(prefix="qore-build-type-")
        self.addCleanup(temporary.cleanup)
        self.build = Path(temporary.name)

    def test_cache_values(self):
        for line, expected in (("CMAKE_BUILD_TYPE:STRING=Debug", "Debug"), ("CMAKE_BUILD_TYPE:STRING=debug", "debug"),
                               ("CMAKE_BUILD_TYPE:STRING=Release", "Release"), ("CMAKE_BUILD_TYPE=RelWithDebInfo",
                               "RelWithDebInfo"), ("CMAKE_BUILD_TYPE:STRING=", ""), ("OTHER:STRING=Debug", "")):
            with self.subTest(line=line):
                (self.build / "CMakeCache.txt").write_text(f"# cache\nCMAKE_C_FLAGS:STRING=-g\n{line}\n")
                self.assertEqual(expected, build_type(self.build))

    def test_no_cache(self):
        self.assertIsNone(build_type(self.build))

    def test_skip_decision(self):
        for value, checked in (("debug", True), ("Debug", True), ("DEBUG", True), ("RelWithDebInfo", False),
                               ("Release", False), ("release", False), ("MinSizeRel", False), ("", False)):
            with self.subTest(value=value):
                (self.build / "CMakeCache.txt").write_text(f"CMAKE_BUILD_TYPE:STRING={value}\n")
                reason = non_debug_build_reason(self.build)
                if checked:
                    self.assertIsNone(reason)
                else:
                    self.assertIn(f"is a {value or 'default'} build", reason)

    def test_skip_decision_without_cache(self):
        # a tree whose type is unknown is checked, not skipped
        self.assertIsNone(non_debug_build_reason(self.build))


@unittest.skipUnless(sys.platform.startswith("linux"), "suppressions name Linux ELF frames")
class ValgrindSuppressionSymbolsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build = Path(os.environ.get("QORE_TEST_BUILD_DIR", ROOT / "build"))
        cls.library = build / "libqore.so"
        if not cls.library.exists() and "QORE_TEST_BUILD_DIR" not in os.environ:
            raise unittest.SkipTest("set QORE_TEST_BUILD_DIR to the Qore debug build")
        # The suppressions name the frames of the debug builds that the CI test jobs run under Valgrind, and do not
        # apply to a release build by design (see the header of valgrind.supp, qore#8425): GCC's LTO renames a
        # file-local function such as optimizeModule() to <name>.lto_priv.<n>, the name that Valgrind reports and
        # matches, and the entries that name libqore frames match only Ubuntu's aarch64 libLLVM.so.21.1. A package
        # build (the RPM %check, a Release build with -flto=auto) therefore has no frames to check here.
        reason = non_debug_build_reason(build)
        if reason:
            raise unittest.SkipTest(reason)

    def test_stale_frame_names_its_entry(self):
        # Include a real libqore frame and a foreign frame in the same entry.
        _, valid = next(qore_frames(SUPPRESSIONS.read_text()))
        source = f"""{{
            negative-fixture
            Memcheck:Cond
            fun:_ZN4llvm11PassBuilder7exampleEv
            fun:{valid}
            fun:qore_deliberately_stale_frame
        }}"""
        self.assertEqual(stale_frames(source, self.library),
                         ["negative-fixture: fun:qore_deliberately_stale_frame"])

    def test_checked_in_frames(self):
        stale = stale_frames(SUPPRESSIONS.read_text(), self.library)
        self.assertFalse(stale, "\n" + "\n".join(stale))


class IcuSuppressionPinTest(unittest.TestCase):
    def test_checked_in_icu_plural_rules_entry_is_pinned(self):
        source = SUPPRESSIONS.read_text()
        self.assertIn(ICU_PLURAL_RULES_ENTRY, source)
        self.assertIsNone(check_icu_plural_rules_entry(source))

    def test_loosened_icu_plural_rules_entries_are_rejected(self):
        base = SUPPRESSIONS.read_text()
        self.assertIsNone(check_icu_plural_rules_entry(base))
        parse_frame = "fun:_ZN?icu*16PluralRuleParser5parseERKNS_13UnicodeStringEPNS_11PluralRulesER10UErrorCode*"
        # MS2: wildcard frame, MS3: deleted frame, MS4: definite leak kind added,
        # MS5: over-broad ICU wildcard, MS7: collapsed frames
        mutants = {
            "MS2_wildcard": base.replace(parse_frame, "fun:*", 1),
            "MS3_deleted_frame": base.replace(f"   {parse_frame}\n", "", 1),
            "MS4_definite_leak_kind": base.replace("match-leak-kinds: possible", "match-leak-kinds: possible,definite", 1),
            "MS5_broad_icu_wildcard": base.replace(parse_frame, "fun:_ZN?icu*1*", 1),
            "MS7_collapsed_frames": base.replace(
                "   fun:_ZN?icu*13UnicodeString8allocateEi*\n"
                "   ...\n"
                f"   {parse_frame}\n"
                "   ...\n"
                "   fun:_ZN?icu*11PluralRules17internalForLocaleERKNS_6LocaleE11UPluralTypeR10UErrorCode*\n"
                "   ...\n"
                "   fun:_ZNK?icu*14LocaleCacheKeyINS_17SharedPluralRulesEE12createObjectEPKvR10UErrorCode*\n"
                "   ...\n"
                "   fun:_ZNK?icu*12UnifiedCache4_getERKNS_12CacheKeyBaseERPKNS_12SharedObjectEPKvR10UErrorCode*",
                "   ...",
                1,
            ),
        }
        for name, mutated in mutants.items():
            with self.subTest(mutant=name):
                self.assertNotEqual(mutated, base, f"mutant {name} did not change input")
                self.assertIsNotNone(check_icu_plural_rules_entry(mutated), f"mutant {name} was not rejected")

    def test_duplicate_entry_before_or_after_pinned_is_rejected(self):
        base = SUPPRESSIONS.read_text()
        self.assertIsNone(check_icu_plural_rules_entry(base))
        loose_dup = (
            "{\n"
            f"   {ICU_PLURAL_RULES_ENTRY}\n"
            "   Memcheck:Leak\n"
            "   match-leak-kinds: possible,definite\n"
            "   fun:*\n"
            "}\n"
        )
        # R2: duplicate with the same name placed BEFORE the pinned entry (previously survived because dict kept last)
        with self.subTest(position="before"):
            err = check_icu_plural_rules_entry(loose_dup + "\n" + base)
            self.assertIsNotNone(err, "duplicate entry before pinned entry was not rejected")
            self.assertIn("duplicate", err)
        # R1: duplicate with the same name placed AFTER the pinned entry
        with self.subTest(position="after"):
            err = check_icu_plural_rules_entry(base + "\n" + loose_dup)
            self.assertIsNotNone(err, "duplicate entry after pinned entry was not rejected")
            self.assertIn("duplicate", err)

    def test_distinct_entry_alongside_pinned_is_accepted(self):
        # Negative control: adding a distinct non-duplicate entry alongside the pinned entry still passes
        base = SUPPRESSIONS.read_text()
        distinct = (
            "\n{\n"
            "   distinct-non-duplicate-control\n"
            "   Memcheck:Leak\n"
            "   match-leak-kinds: possible\n"
            "   fun:malloc\n"
            "}\n"
        )
        self.assertIsNone(check_icu_plural_rules_entry(base + distinct))


if __name__ == "__main__":
    unittest.main()
