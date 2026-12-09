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
"""The LLVM lowering uses llvm::BranchInst only for the LLVM versions without llvm::UncondBrInst

LLVM 23 split BranchInst into UncondBrInst and CondBrInst and deprecated BranchInst, with its isConditional() and
isUnconditional() (qore#8387): a use of them warns (-Wdeprecated-declarations), which the CI's build warning check
fails on.  Only the macOS job of the CI builds with LLVM 23, so this checks the code: BranchInst, isConditional() and
isUnconditional() are used only in the branch of "#ifdef QORE_LLVM_HAVE_UNCONDBRINST" for the LLVM versions without
UncondBrInst (#else or #elif), as in QoreIRToLLVM.cpp; for LLVM 23, UncondBrInst or CondBrInst, or an
llvm::Instruction* that holds the result of IRBuilder::CreateCondBr() (qore#8143: the size reference mode's checks).
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

# the deprecated class and queries of LLVM 23 (QoreIRBranchInstruction and the like are not matched)
DEPRECATED = re.compile(r"\bBranchInst\b|\bisConditional\(\)|\bisUnconditional\(\)")
GUARD = "QORE_LLVM_HAVE_UNCONDBRINST"


def sources():
    for pattern in ("lib/*.cpp", "lib/*.h", "include/qore/intern/*.h"):
        yield from sorted(ROOT.glob(pattern))


def unguarded_uses(text):
    """Returns the lines (1-based) that use a deprecated name outside the branch of "#ifdef
    QORE_LLVM_HAVE_UNCONDBRINST" for the LLVM versions without UncondBrInst"""
    found = []
    # for each open conditional: whether it tests the guard, and whether it is past its first branch
    stack = []
    in_comment = False
    for n, line in enumerate(text.splitlines(), 1):
        code = line
        # block comments (a line that opens one and has code before it keeps that code)
        if in_comment:
            end = code.find("*/")
            if end < 0:
                continue
            code = code[end + 2:]
            in_comment = False
        start = code.find("/*")
        if start >= 0 and code.find("*/", start + 2) < 0:
            in_comment = True
            code = code[:start]
        code = re.sub(r"/\*.*?\*/", "", code)
        code = code.split("//", 1)[0]
        # string literals are not code
        code = re.sub(r'"(?:\\.|[^"\\])*"', '""', code)
        directive = re.match(r"\s*#\s*(\w+)(.*)", code)
        if directive:
            name, rest = directive.group(1), directive.group(2)
            if name in ("if", "ifdef", "ifndef"):
                stack.append([name != "ifndef" and re.search(rf"\b{GUARD}\b", rest) is not None, False])
            elif name in ("else", "elif") and stack:
                stack[-1][1] = True
            elif name == "endif" and stack:
                stack.pop()
            continue
        if DEPRECATED.search(code) and not any(guard and past_first for guard, past_first in stack):
            found.append(n)
    return found


class LlvmBranchInstTest(unittest.TestCase):
    def test_no_unguarded_branch_inst(self):
        offenders = []
        for path in sources():
            text = path.read_text(errors="replace")
            if not DEPRECATED.search(text):
                continue
            for n in unguarded_uses(text):
                offenders.append(f"{path.relative_to(ROOT)}:{n}")
        self.assertEqual([], offenders, "use llvm::BranchInst, isConditional() and isUnconditional() only in the "
                         "#else of #ifdef QORE_LLVM_HAVE_UNCONDBRINST (LLVM 23 deprecates them)")

    def test_detector(self):
        # the uses that the check finds: outside any guard, in the LLVM 23 branch of the guard, under another
        # conditional, and with the guard negated
        for code in ("auto* br = llvm::dyn_cast_or_null<llvm::BranchInst>(term);",
                     "llvm::BranchInst* check = builder->CreateCondBr(c, a, b);",
                     "if (branch && branch->isConditional()) {",
                     "#ifdef QORE_LLVM_HAVE_UNCONDBRINST\nllvm::BranchInst::Create(a, b);\n#endif",
                     "#if LLVM_VERSION_MAJOR >= 19\nllvm::BranchInst::Create(a, b);\n#else\nx();\n#endif",
                     "#ifndef QORE_LLVM_HAVE_UNCONDBRINST\nx();\n#else\nbr->isUnconditional();\n#endif",
                     "#ifdef QORE_LLVM_HAVE_UNCONDBRINST\nx();\n#endif\nllvm::BranchInst::Create(a, b);"):
            self.assertTrue(unguarded_uses(code), code)
        # the uses that it leaves: in the branch for the versions without UncondBrInst, nested in it, in comments
        # and strings, and names that only contain the deprecated one
        for code in ("#ifdef QORE_LLVM_HAVE_UNCONDBRINST\nllvm::UncondBrInst::Create(a, b);\n#else\n"
                     "llvm::BranchInst::Create(a, b);\n#endif",
                     "#ifdef QORE_LLVM_HAVE_UNCONDBRINST\nx();\n#elif LLVM_VERSION_MAJOR >= 19\n"
                     "llvm::BranchInst::Create(a, b);\n#else\nllvm::BranchInst* b = llvm::BranchInst::Create(a, b);\n"
                     "#endif",
                     "#ifdef QORE_LLVM_HAVE_UNCONDBRINST\nx();\n#else\n#if A\nbr->isConditional();\n#endif\n#endif",
                     "// a BranchInst is deprecated in LLVM 23",
                     "/* BranchInst::isConditional() */ x();",
                     "/*\n BranchInst\n*/",
                     "msg(\"BranchInst\");",
                     "static_cast<const QoreIRBranchInstruction*>(inst);",
                     "llvm::Instruction* check = builder->CreateCondBr(c, a, b);"):
            self.assertFalse(unguarded_uses(code), code)


if __name__ == "__main__":
    unittest.main()
