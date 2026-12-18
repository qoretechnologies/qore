#!/usr/bin/env python3
"""Guard test: no raw ctype calls in top-level, include/, lib/, or modules/ outside qore_* wrappers (qore#8767).

Also verifies that examples/test/runner/strict_ctype.c compiles cleanly and aborts
on a negative plain char while accepting EOF and unsigned char values 0..255.
"""

from __future__ import annotations

import os
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

REPO_ROOT = pathlib.Path(__file__).resolve().parents[3]

CTYPE_FUNCS = (
    "isalnum", "isalpha", "isblank", "iscntrl", "isdigit", "isgraph",
    "islower", "isprint", "ispunct", "isspace", "isupper", "isxdigit",
    "tolower", "toupper",
)
_CTYPE_NAMES = "|".join(CTYPE_FUNCS)
# Match any bare, `std::`, or `::` occurrence of a <cctype> name outside member accesses
# (`.tolower`, `->tolower`) and `qore_*` wrappers. This covers direct calls, address-of,
# C-style casts (`(fn_t)isdigit`), template arguments (`apply<isdigit>(c)`,
# `Pred<int(int), isdigit>`), dereferences (`*isdigit`), brace initializers, macros,
# ternaries, and end-of-line occurrences.
CTYPE_RE = re.compile(
    r"(?<![A-Za-z0-9_.])(?<!->)(?:(?:std::|::)\s*)?(?:" + _CTYPE_NAMES + r")\b"
)

# Only the qore_* inline wrapper definitions in QoreLib.h and standalone tool lib/qpp.cpp
# may call std::is*/is*/std::to*/to* directly.
ALLOWED_WRAPPER_RE = re.compile(
    r"^\s*static\s+inline\s+(?:bool|char)\s+qore_(?:" + "|".join(CTYPE_FUNCS) + r")\s*\(\s*unsigned\s+char\s+c\s*\)"
)
ALLOWED_WRAPPER_FILES = {
    "include/qore/QoreLib.h",
    "lib/qpp.cpp",
}

# Known pre-existing ctype sites in fingerprinted qcc-format sources (verified UB-free;
# convert in an AOT batch). Keyed by exact stripped code text and expected occurrence
# count so line-number shifts do not break the guard, any new call is caught, and stale
# pins fail loudly once the AOT batch converts them.
EXEMPT_SITES: dict[str, dict[str, int]] = {
    "qcc-main.cpp": {
        "return c == '' ? '' : static_cast<char>(std::tolower(c));": 1,
        "c = static_cast<char>(std::tolower(c));": 1,
        "if (std::isspace(static_cast<unsigned char>(c))) {": 1,
    },
}


def _temp_base_dir() -> str | None:
    """Return an explicit temp parent directory (TMPDIR if set, else /var/tmp when present; never default /tmp)."""
    tmpdir = os.environ.get("TMPDIR")
    if tmpdir:
        return tmpdir
    if os.path.isdir("/var/tmp"):
        return "/var/tmp"
    return None

SCANNED_EXTENSIONS = (".h", ".hpp", ".cpp", ".cc", ".c", ".mm", ".qpp", ".lpp", ".ypp")

# Vendored third-party code and generated tree-sitter grammars under modules/ are excluded from the scan:
# - modules/json/third-party: vendored upstream jsoncons library
# - modules/astparser/grammars, node_modules: generated tree-sitter parser.c and JS deps
EXCLUDED_MODULE_DIRS = {"third-party", "grammars", "node_modules"}

# Qore builtin function declarations in .qpp files (not C++ ctype calls).
QPP_DECL_RE = re.compile(r"^\s*(?:string|nothing)\s+(?:tolower|toupper)\s*\(")


def strip_comments_and_docs(text: str, is_qpp: bool) -> list[tuple[int, str]]:
    """Return (1-based line_no, code_only_line) with C/C++ comments and qpp doc blocks blanked."""
    out: list[tuple[int, str]] = []
    in_block = False
    for idx, raw in enumerate(text.splitlines(), 1):
        line = raw
        if in_block:
            end = line.find("*/")
            if end < 0:
                continue
            line = line[end + 2:]
            in_block = False
        # Strip inline /* ... */ and detect unclosed /*
        cleaned = []
        i = 0
        n = len(line)
        in_str = None
        while i < n:
            ch = line[i]
            if in_str:
                if ch == "\\" and i + 1 < n:
                    i += 2
                    continue
                if ch == in_str:
                    cleaned.append(ch)
                    in_str = None
                i += 1
                continue
            if ch in ('"', "'"):
                in_str = ch
                cleaned.append(ch)
                i += 1
                continue
            if ch == "/" and i + 1 < n and line[i + 1] == "/":
                break
            if ch == "/" and i + 1 < n and line[i + 1] == "*":
                end = line.find("*/", i + 2)
                if end < 0:
                    in_block = True
                    break
                i = end + 2
                cleaned.append(" ")
                continue
            cleaned.append(ch)
            i += 1
        code = "".join(cleaned)
        if is_qpp and QPP_DECL_RE.match(code):
            continue
        out.append((idx, code))
    return out


def find_ctype_violations(
    text: str,
    rel: str,
    matched_exempt: dict[str, dict[str, int]] | None = None,
) -> list[str]:
    is_qpp = rel.endswith(".qpp")
    exempt_map = EXEMPT_SITES.get(rel, {})
    seen_exempt: dict[str, int] = {}
    violations: list[str] = []
    for ln, code in strip_comments_and_docs(text, is_qpp):
        if not CTYPE_RE.search(code):
            continue
        if rel in ALLOWED_WRAPPER_FILES and ALLOWED_WRAPPER_RE.match(code):
            continue
        stripped = code.strip()
        allowed = exempt_map.get(stripped, 0)
        if allowed > 0 and seen_exempt.get(stripped, 0) < allowed:
            seen_exempt[stripped] = seen_exempt.get(stripped, 0) + 1
            continue
        violations.append(f"{rel}:{ln}: {stripped}")
    if matched_exempt is not None and seen_exempt:
        matched_exempt[rel] = seen_exempt
    return violations


def scan_directory_tree(
    root: pathlib.Path,
    rel_base: pathlib.Path,
    excluded_dirs: frozenset[str] = frozenset(),
    matched_exempt: dict[str, dict[str, int]] | None = None,
) -> list[str]:
    """Walk `root` and return all raw ctype violations in files matching SCANNED_EXTENSIONS."""
    violations: list[str] = []
    for dp, dns, fns in os.walk(root):
        if excluded_dirs:
            dns[:] = [d for d in dns if d not in excluded_dirs]
        for fn in sorted(fns):
            if not fn.endswith(SCANNED_EXTENSIONS):
                continue
            path = pathlib.Path(dp) / fn
            rel = path.relative_to(rel_base).as_posix()
            text = path.read_text(encoding="utf-8", errors="replace")
            violations.extend(find_ctype_violations(text, rel, matched_exempt))
    return violations


class TestNoPlainCharCtype(unittest.TestCase):
    def test_no_raw_ctype_calls_in_lib_and_include(self) -> None:
        violations: list[str] = []
        matched_exempt: dict[str, dict[str, int]] = {}
        # Top-level CLI sources (command-line.cpp, qore-main.cpp, qcc-main.cpp with pinned sites, etc.)
        for path in sorted(REPO_ROOT.glob("*.cpp")) + sorted(REPO_ROOT.glob("*.h")):
            rel = path.relative_to(REPO_ROOT).as_posix()
            violations.extend(
                find_ctype_violations(path.read_text(encoding="utf-8", errors="replace"), rel, matched_exempt)
            )
        # Core headers, libqore, and in-tree binary modules (excluding vendored third-party / generated grammars)
        for sub in ("include", "lib", "modules"):
            excluded = frozenset(EXCLUDED_MODULE_DIRS) if sub == "modules" else frozenset()
            violations.extend(scan_directory_tree(REPO_ROOT / sub, REPO_ROOT, excluded, matched_exempt))
        self.assertEqual(
            violations,
            [],
            f"Found {len(violations)} raw ctype call(s) in top-level/include/lib/modules; "
            f"use qore_is*/qore_to* helpers from <qore/QoreLib.h>:\n" + "\n".join(violations[:40]),
        )
        # Verify every pinned exemption in EXEMPT_SITES still matched its exact expected count
        self.assertEqual(
            matched_exempt,
            EXEMPT_SITES,
            "Stale or mismatched EXEMPT_SITES pin(s); update EXEMPT_SITES after converting pinned sites",
        )

    def test_scanner_catches_call_and_by_name_forms(self) -> None:
        # Must flag every direct call and by-name / cast / template / deref / macro / brace / ternary / EOL form
        bad_single_line = [
            "int x = tolower(c);",
            "int x = std::isalpha(c);",
            "int x = ::isdigit(c);",
            "std::transform(lname.begin(), lname.end(), lname.begin(), ::tolower);",
            "std::transform(s.begin(), s.end(), s.begin(), std::toupper);",
            "auto fn = &isalpha;",
            "auto fn = &::isspace;",
            "auto fn = &std::isalnum;",
            "std::all_of(s.begin(), s.end(), isdigit);",
            "apply(tolower, s);",
            "int (*tbl[])(int) = {isdigit, isalpha};",
            "#define MY_ISDIGIT isdigit",
            "auto p = flag?isdigit:isalpha;",
            "auto p = octal ? yaml_core_is_octal : isxdigit;",
            "auto fn = (fn_t)isdigit;",
            "apply<isdigit>(c);",
            "Pred<int(int), isdigit> p;",
            "auto fn = *isdigit;",
            "bool ok = a>isdigit;",
        ]
        for sample in bad_single_line:
            hits = find_ctype_violations(sample, "lib/sample.cpp")
            self.assertEqual(len(hits), 1, f"expected scanner to flag {sample!r}, got {hits!r}")

        # Multi-line EOL form (both lines carry bare ctype names)
        multiline = "auto p = flag ?\n    isdigit\n    : isalpha;"
        self.assertEqual(len(find_ctype_violations(multiline, "lib/sample.cpp")), 2)

        # Unpinned call or duplicate of a pinned call in qcc-main.cpp is caught
        self.assertEqual(len(find_ctype_violations("int x = isdigit(c);", "qcc-main.cpp")), 1)
        dup_pin = "c = static_cast<char>(std::tolower(c));\nc = static_cast<char>(std::tolower(c));\n"
        self.assertEqual(len(find_ctype_violations(dup_pin, "qcc-main.cpp")), 1)

        # Objective-C++ (.mm) files are discovered and scanned by the directory walk
        with tempfile.TemporaryDirectory(prefix="ctype-walk-test-", dir=_temp_base_dir()) as td:
            td_path = pathlib.Path(td)
            mm_dir = td_path / "modules" / "ml" / "src"
            mm_dir.mkdir(parents=True)
            (mm_dir / "Tensor_Metal.mm").write_text("int x = isdigit(c);\n", encoding="utf-8")
            hits = scan_directory_tree(td_path / "modules", td_path, frozenset(EXCLUDED_MODULE_DIRS))
            self.assertEqual(hits, ["modules/ml/src/Tensor_Metal.mm:1: int x = isdigit(c);"])

        # Must NOT flag safe qore_* helpers, member methods, comments, or string literals
        ok_samples = [
            "char c = qore_tolower(x);",
            "std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return qore_tolower(c); });",
            "obj.tolower();",
            "ptr->toupper();",
            "// std::transform(a, b, c, ::tolower);",
            'const char* s = "::tolower";',
        ]
        for sample in ok_samples:
            hits = find_ctype_violations(sample, "lib/sample.cpp")
            self.assertEqual(hits, [], f"unexpected false positive on {sample!r}: {hits!r}")

    @unittest.skipUnless(sys.platform.startswith("linux"), "LD_PRELOAD strict_ctype self-test is Linux-only")
    def test_strict_ctype_preload_catches_negative_char(self) -> None:
        src = REPO_ROOT / "examples/test/runner/strict_ctype.c"
        self.assertTrue(src.is_file(), f"missing {src}")
        with tempfile.TemporaryDirectory(prefix="strict-ctype-test-", dir=_temp_base_dir()) as td:
            so_path = pathlib.Path(td) / "strict_ctype.so"
            probe_c = pathlib.Path(td) / "probe.c"
            probe_bin = pathlib.Path(td) / "probe"
            subprocess.run(
                ["cc", "-shared", "-fPIC", "-O2", "-o", str(so_path), str(src), "-ldl"],
                check=True,
            )
            probe_c.write_text(
                "#include <ctype.h>\n"
                "#include <stdio.h>\n"
                "#undef isalpha\n"
                "int main(int argc, char** argv) {\n"
                "    if (argc > 1 && argv[1][0] == 'b') {\n"
                "        volatile signed char bad = (signed char)0xe9;\n"
                "        return isalpha(bad);\n"
                "    }\n"
                "    volatile unsigned char ok = 0xe9;\n"
                "    return isalpha(ok) + isalpha(EOF);\n"
                "}\n",
                encoding="utf-8",
            )
            subprocess.run(["cc", "-O0", "-o", str(probe_bin), str(probe_c)], check=True)
            env = os.environ.copy()
            env["LD_PRELOAD"] = str(so_path)
            good = subprocess.run([str(probe_bin), "g"], env=env, capture_output=True, text=True)
            self.assertEqual(good.returncode, 0, f"valid ctype call failed: {good.stderr}")
            bad = subprocess.run([str(probe_bin), "b"], env=env, capture_output=True, text=True)
            self.assertNotEqual(bad.returncode, 0, "strict_ctype failed to abort on negative char")
            self.assertIn("strict_ctype: UB detected: isalpha(", bad.stderr)


if __name__ == "__main__":
    unittest.main()
