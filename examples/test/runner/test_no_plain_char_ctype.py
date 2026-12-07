#!/usr/bin/env python3
"""Guard test: no raw ctype calls in include/ or lib/ outside the qore_* wrappers (qore#8767).

Also verifies that examples/test/runner/strict_ctype.c compiles cleanly and aborts
on a negative plain char while accepting EOF and unsigned char values 0..255.
"""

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
# Match direct call forms (`tolower(...)`, `std::tolower(...)`, `::tolower(...)`)
# and ALL by-name / address / macro / ternary / brace / EOL forms:
#   `::tolower`, `std::tolower`, `&isalpha`, `tolower)`, `tolower,`, `{isdigit, isalpha}`,
#   `#define X isdigit`, `x?isdigit:isalpha`, `return isdigit` at EOL, etc.,
# while ignoring member accesses (`.tolower(`, `->tolower(`) and `qore_*` wrappers.
CTYPE_RE = re.compile(
    r"(?<!qore_)(?<![A-Za-z0-9_>.])(?:"
    r"(?:std::|::)\s*(?:" + _CTYPE_NAMES + r")\b"
    r"|&\s*(?:(?:std::|::)\s*)?(?:" + _CTYPE_NAMES + r")\b"
    r"|(?:" + _CTYPE_NAMES + r")\s*\("
    r"|(?<=[,(=?{\s:])(?:" + _CTYPE_NAMES + r")(?=\s*(?:[,);}:]|$))"
    r")"
)

# Only the qore_* inline wrapper definitions in QoreLib.h and standalone tools/vendored-fork files
# (lib/qpp.cpp, modules/linenoise/src/linenoise/linenoise.cpp) may call std::is*/is*/std::to*/to* directly.
ALLOWED_WRAPPER_RE = re.compile(
    r"^\s*static\s+inline\s+(?:bool|char)\s+qore_(?:" + "|".join(CTYPE_FUNCS) + r")\s*\(\s*unsigned\s+char\s+c\s*\)"
)
ALLOWED_WRAPPER_FILES = {
    "include/qore/QoreLib.h",
    "lib/qpp.cpp",
    "modules/linenoise/src/linenoise/linenoise.cpp",
}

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


def find_ctype_violations(text: str, rel: str) -> list[str]:
    is_qpp = rel.endswith(".qpp")
    violations: list[str] = []
    for ln, code in strip_comments_and_docs(text, is_qpp):
        if not CTYPE_RE.search(code):
            continue
        if rel in ALLOWED_WRAPPER_FILES and ALLOWED_WRAPPER_RE.match(code):
            continue
        violations.append(f"{rel}:{ln}: {code.strip()}")
    return violations


class TestNoPlainCharCtype(unittest.TestCase):
    def test_no_raw_ctype_calls_in_lib_and_include(self) -> None:
        violations: list[str] = []
        # Top-level CLI sources (command-line.cpp, qore-main.cpp, qcc-main.cpp, etc.)
        for path in sorted(REPO_ROOT.glob("*.cpp")) + sorted(REPO_ROOT.glob("*.h")):
            rel = path.relative_to(REPO_ROOT).as_posix()
            violations.extend(find_ctype_violations(path.read_text(encoding="utf-8", errors="replace"), rel))
        # Core headers, libqore, and in-tree binary modules (excluding vendored third-party / generated grammars)
        for sub in ("include", "lib", "modules"):
            for dp, dns, fns in os.walk(REPO_ROOT / sub):
                if sub == "modules":
                    dns[:] = [d for d in dns if d not in EXCLUDED_MODULE_DIRS]
                for fn in sorted(fns):
                    if not fn.endswith((".h", ".hpp", ".cpp", ".cc", ".c", ".qpp", ".lpp", ".ypp")):
                        continue
                    path = pathlib.Path(dp) / fn
                    rel = path.relative_to(REPO_ROOT).as_posix()
                    text = path.read_text(encoding="utf-8", errors="replace")
                    violations.extend(find_ctype_violations(text, rel))
        self.assertEqual(
            violations,
            [],
            f"Found {len(violations)} raw ctype call(s) in top-level/include/lib/modules; "
            f"use qore_is*/qore_to* helpers from <qore/QoreLib.h>:\n" + "\n".join(violations[:40]),
        )

    def test_scanner_catches_call_and_by_name_forms(self) -> None:
        # Must flag every direct call and by-name / address / macro / brace / ternary / EOL form
        bad_samples = [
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
            "auto p = flag ?\n    isdigit\n    : isalpha;",
            "auto p = flag?isdigit:isalpha;",
            "auto p = octal ? yaml_core_is_octal : isxdigit;",
        ]
        for sample in bad_samples:
            hits = find_ctype_violations(sample, "lib/sample.cpp")
            self.assertGreaterEqual(len(hits), 1, f"expected scanner to flag {sample!r}, got {hits!r}")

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
        with tempfile.TemporaryDirectory(prefix="strict-ctype-test-") as td:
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
