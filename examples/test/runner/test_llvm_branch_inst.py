#!/usr/bin/env python3
# -*- coding: utf-8 -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
# documentation files (the "Software"), to deal in the Software without restriction, including without limitation the
# rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit
# persons to whom the Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all copies or substantial portions of the
# Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE
# WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR
# COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR
# OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
"""The LLVM code uses llvm::BranchInst only for the LLVM versions without llvm::UncondBrInst

LLVM 23 split BranchInst into UncondBrInst and CondBrInst and deprecated BranchInst, with its isConditional() and
isUnconditional() (qore#8387): a use of them warns (-Wdeprecated-declarations), which the CI's build warning check
fails on.  Only the macOS job of the CI builds with LLVM 23, so this checks the code of every C and C++ source of the
repository: BranchInst, isConditional() and isUnconditional() are used only where QORE_LLVM_HAVE_UNCONDBRINST is not
defined, which is the #else (or #elif) of "#ifdef QORE_LLVM_HAVE_UNCONDBRINST" or "#if defined(...)", or the first
branch of "#ifndef QORE_LLVM_HAVE_UNCONDBRINST" or "#if !defined(...)"; for LLVM 23, the code uses UncondBrInst or
CondBrInst, or an llvm::Instruction* that holds the result of IRBuilder::CreateCondBr() (qore#8143).  The configure
check in CMakeLists.txt that defines QORE_LLVM_HAVE_UNCONDBRINST must test each of the LLVM 23 branch classes that
the code uses.
"""

from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[3]

# the deprecated class and queries of LLVM 23, as names, whatever follows them (QoreIRBranchInstruction and the like
# are not matched)
DEPRECATED = re.compile(r"\bBranchInst\b|\bisConditional\b|\bisUnconditional\b")
# the LLVM 23 branch classes, which the configure check must test
LLVM23_CLASSES = re.compile(r"\b(?:Uncond|Cond)BrInst\b")
GUARD = "QORE_LLVM_HAVE_UNCONDBRINST"
# the C and C++ sources
SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc", ".ipp", ".tcc", ".qpp", ".ypp", ".lpp"}
# the directories of a tree that is not under git that are not sources (build trees, fetched dependencies)
NOT_SOURCES = re.compile(r"^(build.*|_deps|node_modules|\.git)$")
# the opening of a raw string literal
RAW_OPEN = re.compile(r'"([^()\\\s]{0,16})\(')


def sources(root=ROOT):
    """Returns the C and C++ sources of the tree: those that git tracks, or every one outside the build trees"""
    try:
        out = subprocess.run(["git", "-C", str(root), "ls-files", "-z"], capture_output=True, check=True,
                             timeout=120).stdout.decode("utf-8", "replace")
        files = [root / f for f in out.split("\0") if f]
    except (OSError, subprocess.SubprocessError):
        files = [p for p in root.rglob("*")
                 if not any(NOT_SOURCES.match(part) for part in p.relative_to(root).parts[:-1])]
    return sorted(p for p in files if p.suffix in SUFFIXES and p.is_file())


def strip_code(text):
    """Returns the text with comments, string literals and character literals blanked out; lines are kept"""
    out = []
    i = 0
    n = len(text)

    def ident_before(pos):
        start = pos
        while start > 0 and (text[start - 1].isalnum() or text[start - 1] == "_"):
            start -= 1
        return text[start:pos]

    def blank(s):
        return "".join("\n" if c == "\n" else " " for c in s)

    def quoted(q, start, end):
        # the literal from start to end (exclusive), with its delimiters kept
        if end - start >= 2 and text[end - 1] == q:
            return q + blank(text[start + 1:end - 1]) + q
        return blank(text[start:end])

    while i < n:
        c = text[i]
        if text.startswith("//", i):
            end = i
            # a backslash at the end of the line continues the comment
            while True:
                end = text.find("\n", end)
                if end < 0:
                    end = n
                    break
                if text[end - 1] == "\\":
                    end += 1
                    continue
                break
            out.append(blank(text[i:end]))
            i = end
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            out.append(blank(text[i:end]))
            i = end
        elif c == '"':
            if ident_before(i) in ("R", "LR", "uR", "UR", "u8R"):
                m = RAW_OPEN.match(text, i)
                if m:
                    close = text.find(")" + m.group(1) + '"', m.end())
                    end = n if close < 0 else close + len(m.group(1)) + 2
                    out.append(quoted('"', i, end))
                    i = end
                    continue
            j = i + 1
            while j < n and text[j] != '"' and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            end = min(j + 1, n)
            out.append(quoted('"', i, end))
            i = end
        elif c == "'":
            prefix = ident_before(i)
            if prefix and prefix not in ("L", "u", "U", "u8"):
                # a digit separator (1'000)
                out.append(c)
                i += 1
                continue
            j = i + 1
            while j < n and text[j] != "'" and text[j] != "\n":
                j += 2 if text[j] == "\\" else 1
            end = min(j + 1, n)
            out.append(quoted("'", i, end))
            i = end
        else:
            out.append(c)
            i += 1
    return "".join(out)


def _unparen(expr):
    """Removes the parentheses around a whole expression"""
    while expr.startswith("(") and expr.endswith(")"):
        depth = 0
        for k, c in enumerate(expr):
            depth += c == "("
            depth -= c == ")"
            if depth == 0 and k < len(expr) - 1:
                return expr
        expr = expr[1:-1]
    return expr


def _split(expr, op):
    """Returns the terms of the expression joined by the operator outside parentheses"""
    depth = 0
    terms, start = [], 0
    k = 0
    while k < len(expr):
        c = expr[k]
        depth += c == "("
        depth -= c == ")"
        if depth == 0 and expr.startswith(op, k):
            terms.append(expr[start:k])
            start = k + len(op)
            k += len(op)
            continue
        k += 1
    terms.append(expr[start:])
    return terms


def _polarity(expr):
    """Returns 1 if the #if expression (without whitespace) is true exactly when the guard is defined, -1 if it is true
    only when the guard is not defined, 0 if it does not tell, and None if it does not test the guard"""
    if not re.search(rf"\b{GUARD}\b", expr):
        return None
    expr = _unparen(expr)
    if len(_split(expr, "||")) > 1:
        return 0
    terms = _split(expr, "&&")
    if len(terms) > 1:
        # a conjunction with a term that is true only when the guard is not defined
        return -1 if any(_polarity(t) == -1 for t in terms) else 0
    if expr.startswith("!"):
        p = _polarity(expr[1:])
        return -p if p == 1 else 0
    if expr in (f"defined({GUARD})", GUARD):
        return 1
    return 0


def unguarded_uses(text):
    """Returns the lines (1-based) that use a deprecated name where QORE_LLVM_HAVE_UNCONDBRINST may be defined"""
    found = []
    # for each open conditional: [whether an earlier branch tests that the guard is defined, whether the current
    # branch is compiled only when the guard is not defined]
    stack = []
    lines = strip_code(text).split("\n")
    n = 0
    while n < len(lines):
        start = n
        code = lines[n]
        n += 1
        directive = re.match(r"\s*#\s*(\w+)(.*)", code)
        if directive:
            # a directive continues on the next line after a backslash
            while code.rstrip().endswith("\\") and n < len(lines):
                code = code.rstrip()[:-1] + " " + lines[n]
                n += 1
            directive = re.match(r"\s*#\s*(\w+)(.*)", code)
            # "defined X" is written "defined(X)" before the whitespace is removed
            name = directive.group(1)
            rest = re.sub(r"\s+", "", re.sub(r"\bdefined\s+(\w+)", r"defined(\1)", directive.group(2)))
            if name in ("ifdef", "elifdef"):
                pol = 1 if rest == GUARD else None
            elif name in ("ifndef", "elifndef"):
                pol = -1 if rest == GUARD else None
            elif name in ("if", "elif"):
                pol = _polarity(rest)
            else:
                pol = None
            if name in ("if", "ifdef", "ifndef"):
                stack.append([pol == 1, pol == -1])
            elif name in ("elif", "elifdef", "elifndef") and stack:
                stack[-1][1] = stack[-1][0] or pol == -1
                stack[-1][0] = stack[-1][0] or pol == 1
            elif name == "else" and stack:
                stack[-1][1] = stack[-1][0]
            elif name == "endif" and stack:
                stack.pop()
            if name not in ("if", "ifdef", "ifndef", "elif", "elifdef", "elifndef", "else", "endif"):
                # the body of a macro and the other directives are code
                if DEPRECATED.search(code) and not any(not_defined for _, not_defined in stack):
                    found.append(start + 1)
            continue
        if DEPRECATED.search(code) and not any(not_defined for _, not_defined in stack):
            found.append(start + 1)
    return found


def probe_source(cmake_text):
    """Returns the source of the configure check that defines QORE_LLVM_HAVE_UNCONDBRINST, or None"""
    m = re.search(rf'check_cxx_source_compiles\("((?:\\.|[^"\\])*)"\s*{GUARD}\s*\)', cmake_text)
    return m.group(1) if m else None


class LlvmBranchInstTest(unittest.TestCase):
    def test_no_unguarded_branch_inst(self):
        offenders = []
        for path in sources():
            text = path.read_text(errors="replace")
            if not DEPRECATED.search(text):
                continue
            for n in unguarded_uses(text):
                offenders.append(f"{path.relative_to(ROOT)}:{n}")
        self.assertEqual([], offenders, "use llvm::BranchInst, isConditional() and isUnconditional() only where "
                         f"{GUARD} is not defined (LLVM 23 deprecates them)")

    def test_scope(self):
        # every C and C++ source of the tree, wherever it is: the LLVM code is in lib/ and include/, and also in
        # qcc-main.cpp, modules/ and the C++ programs of examples/test/
        paths = {p.relative_to(ROOT).as_posix() for p in sources()}
        for f in ("lib/QoreIRToLLVM.cpp", "include/qore/intern/QoreIRToLLVM.h", "qcc-main.cpp"):
            self.assertIn(f, paths)
        for prefix in ("include/qore/intern/", "modules/", "examples/test/"):
            self.assertTrue(any(p.startswith(prefix) for p in paths), prefix)
        self.assertTrue(any(re.match(r"include/qore/[^/]+\.h$", p) for p in paths), "include/qore/*.h")
        self.assertTrue(any(re.match(r"lib/.+\.qpp$", p) for p in paths), "lib/*.qpp")
        self.assertFalse([p for p in paths if p.startswith("build")], "no build tree")

    def test_probe_tests_each_llvm23_class(self):
        probe = probe_source((ROOT / "CMakeLists.txt").read_text())
        self.assertTrue(probe, f"the configure check of {GUARD} is in CMakeLists.txt")
        tested = set(LLVM23_CLASSES.findall(probe))
        self.assertEqual({"UncondBrInst", "CondBrInst"}, tested)
        used = set()
        for path in sources():
            text = path.read_text(errors="replace")
            if LLVM23_CLASSES.search(text):
                used |= set(LLVM23_CLASSES.findall(strip_code(text)))
        self.assertTrue(used, "the code uses the LLVM 23 branch classes")
        self.assertEqual(set(), used - tested, "the configure check tests each LLVM 23 branch class used")

    def test_detector(self):
        g = GUARD
        # the uses that the check finds
        for code in (
                # outside any guard
                "auto* br = llvm::dyn_cast_or_null<llvm::BranchInst>(term);",
                "llvm::BranchInst* check = builder->CreateCondBr(c, a, b);",
                "if (branch && branch->isConditional()) {",
                # with a space or a line break before the call, or as a member pointer
                "if (branch && branch->isConditional ()) {",
                "if (br->isUnconditional\n()) {",
                "auto f = &llvm::BranchInst::isConditional;",
                # in the branches compiled with the guard defined
                f"#ifdef {g}\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#if defined({g})\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#if defined {g}\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#ifndef {g}\nx();\n#else\nbr->isUnconditional();\n#endif",
                f"#if !defined({g})\nx();\n#else\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#if ! defined ( {g} )\nx();\n#elif A\nbr->isConditional();\n#endif",
                f"#if !{g}\nx();\n#else\nbr->isConditional();\n#endif",
                f"#ifdef {g}\nx();\n#else\ny();\n#endif\nllvm::BranchInst::Create(a, b);",
                # under other conditions, or ones that do not tell whether the guard is defined
                "#if LLVM_VERSION_MAJOR >= 19\nllvm::BranchInst::Create(a, b);\n#else\nx();\n#endif",
                f"#if !defined({g}) || A\nbr->isConditional();\n#endif",
                f"#if defined({g}) && A\nx();\n#else\nbr->isConditional();\n#endif",
                f"#if !(defined({g}) && A)\nbr->isConditional();\n#endif",
                f"#if !!defined({g})\nbr->isConditional();\n#endif",
                # code after a char literal with a double quote, or after a string with an escaped quote
                "char q = '\"'; auto* b = llvm::dyn_cast<llvm::BranchInst>(t); char r = '\"';",
                "const char* s = \"a\\\"b\"; br->isConditional();",
                "x(u8'\"'); br->isUnconditional(); y('\"');",
                # code after a digit separator and after a raw string
                "int k = 1'000; br->isConditional(); int j = 2'000;",
                "auto s = R\"(a \" b)\"; br->isConditional();",
                # in the body of a macro, also on a continuation line
                "#define IS_COND(b) (b)->isConditional()",
                "#define IS_COND(b) \\\n    (b)->isConditional()",
                f"#ifdef {g}\n#define BR llvm::BranchInst\n#endif"):
            self.assertTrue(unguarded_uses(code), code)
        # the uses that it leaves
        for code in (
                f"#ifdef {g}\nllvm::UncondBrInst::Create(a, b);\n#else\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#ifdef {g}\nx();\n#elif LLVM_VERSION_MAJOR >= 19\nllvm::BranchInst::Create(a, b);\n#else\n"
                "llvm::BranchInst* b = llvm::BranchInst::Create(a, b);\n#endif",
                f"#ifdef {g}\nx();\n#else\n#if A\nbr->isConditional();\n#endif\n#endif",
                f"#if defined({g})\nx();\n#else\nbr->isConditional();\n#endif",
                f"#ifndef {g}\nbr->isConditional();\n#else\nx();\n#endif",
                f"#if !defined({g})\nllvm::BranchInst::Create(a, b);\n#else\nx();\n#endif",
                f"#if !defined {g}\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#if !({g})\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#if !defined({g}) && LLVM_VERSION_MAJOR >= 19\nllvm::BranchInst::Create(a, b);\n#endif",
                f"#if A\nx();\n#elif !defined({g})\nbr->isConditional();\n#endif",
                f"#if \\\n    !defined({g})\nbr->isConditional();\n#endif",
                "// a BranchInst is deprecated in LLVM 23",
                "/* BranchInst::isConditional() */ x();",
                "/*\n BranchInst\n*/",
                "// a comment that continues \\\n BranchInst",
                "msg(\"BranchInst\");",
                "msg(\"a \\\" BranchInst\");",
                "auto s = R\"x(BranchInst \" isConditional())x\";",
                "char q = '\"'; x(\"BranchInst\"); char r = '\\'';",
                "static_cast<const QoreIRBranchInstruction*>(inst);",
                "llvm::Instruction* check = builder->CreateCondBr(c, a, b);",
                f"#ifndef {g}\n#define IS_COND(b) (b)->isConditional()\n#endif",
                "#include <llvm/IR/Instructions.h>"):
            self.assertFalse(unguarded_uses(code), code)

    def test_probe_source(self):
        self.assertEqual("int main() { return 0; }",
                         probe_source(f'check_cxx_source_compiles("int main() {{ return 0; }}"\n{GUARD})'))
        self.assertIsNone(probe_source('check_cxx_source_compiles("int main() { return 0; }"\nOTHER)'))


if __name__ == "__main__":
    unittest.main()
