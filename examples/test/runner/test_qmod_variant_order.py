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
"""The qmod variants of a user module are built after the variants of the modules that it requires (qore#6947)

A variant (<module>.without-<optional modules>.qmod) is compiled with qcc --without-module, and the compile loads the
same variant of each module that the module requires.  The build orders the variants as it orders the modules'
.qmod files, from each module's %requires; without that edge an incremental build could compile a variant against a
stale variant of a dependency, which fails once the module requires a newer version of the dependency.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]
MACROS = ROOT / "cmake" / "QoreMacros.cmake"


def finalize_body(text):
    m = re.search(r"^function\(QORE_FINALIZE_USER_MODULE_DEPENDENCIES\)(.*?)^endfunction\(\)", text, re.S | re.M)
    return m.group(1) if m else None


class QmodVariantOrderTest(unittest.TestCase):
    def test_variants_follow_the_requires_edges(self):
        body = finalize_body(MACROS.read_text())
        self.assertIsNotNone(body, "QORE_FINALIZE_USER_MODULE_DEPENDENCIES() is defined")
        qmod_edge = body.find("add_dependencies(${_mod}-qmod ${_dep_name}-qmod)")
        self.assertGreaterEqual(qmod_edge, 0, "the module's .qmod follows the .qmod of each module it requires")
        variant_edge = body.find("add_dependencies(${_mod}-qmod-variants ${_dep_name}-qmod-variants)")
        self.assertGreaterEqual(variant_edge, 0,
                                "the module's variants follow the variants of each module it requires")
        # only where both have variants: a module without optional modules has no variants target
        guard = body.rfind("if (TARGET ${_mod}-qmod-variants AND TARGET ${_dep_name}-qmod-variants)", 0,
                           variant_edge)
        self.assertGreaterEqual(guard, 0, "the edge is added only when both variants targets exist")
        self.assertEqual(-1, body.find("endif", guard, variant_edge), "the edge is inside that check")
        # the edge is added in the same loop over the module's requirements as the .qmod edge
        loop = body.rfind("foreach(_dep ${_all_deps})", 0, qmod_edge)
        self.assertGreaterEqual(loop, 0)
        self.assertEqual(-1, body.find("endforeach", loop, variant_edge), "in the loop over the requirements")


if __name__ == "__main__":
    unittest.main()
