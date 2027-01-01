#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""The code generator looks up the callee of a call only where the parse options of both functions are compared.

The tables of the functions compiled together (BatchCalleeInfo) hold the entries and the facts of each function.  Code
that calls a function directly, or that uses its code or its facts, runs with the options of the calling code, so such a
lookup is made with qore_aot_find_nested_callee() (lib/QoreAOT.cpp) or QoreIRToLLVM::findBatchCallee(), which find only a
function whose options are those of the calling code (qore_ir_call_keeps_parse_options()).

The other lookups read or write the entry that a function has itself, or follow one of these.  They are counted in
OWN_ENTRY by what they look up: a new one is looked at, and is added here only if it is not for a call.

The code of a function can also be reached without such a lookup: through a symbol that is made for it (SYMBOLS), or by
a run of its IR (IR_RUNS).  A new symbol or a new run is red here until it is known which parse options it runs with:
those of the function (enter_compiled_body_options() and restore_compiled_body_options(), the runtime's calls), or
those of the calling code, which then must be the same (qore_ir_call_keeps_parse_options() or
runtime_parse_options_match()).
"""

import re
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]

LOOKUP = re.compile(r"\b(\w*batch_callee(?:s|_map))\s*(?:\.|->)\s*(?:find|at|count|contains)\s*\(([^()]*)\)")

# file: {what is looked up: number of lookups}
OWN_ENTRY = {
    "lib/QoreAOT.cpp": {
        "abstract_variant": 1,
        "call.variant": 2,
        "candidate.first": 1,
        "closure_variant": 1,
        "variant": 31,
        "variants[callee_id]": 1,
        "variants[i]": 1,
    },
    "lib/QoreIRToLLVM.cpp": {
        "current_ir_func->source_variant": 1,
        "func.source_variant": 1,
        "variant": 2,
    },
    "lib/QoreJIT.cpp": {
        "callee.variant": 7,
    },
}

SYMBOL = re.compile(r'"(_[a-z_]*(?:fast|dispatch|entry)[a-z_]*)"')

# file: {suffix of a symbol: number of places}
SYMBOLS = {
    "lib/QoreAOT.cpp": {
        # the code of one operation taken out of a function: no body of its own
        "_entry_": 1,
        # the entries that the callee tables name; the table is asked with the lookups above
        "_fast": 5,
        "_generic_fast": 2,
        # the names of the closure entries, which their users ask for below
        "_closure_dispatch_": 1,
        "_closure_native_dispatch_": 1,
        "_closure_native_guarded_dispatch_": 1,
        # the entry that _closure_native_dispatch_ calls
        "_direct_fast": 1,
    },
    "lib/QoreIRToLLVM.cpp": {
        # a closure called in the function that creates it: qore_ir_native_closure_call_eligible() and
        # qore_ir_call_keeps_parse_options()
        "_closure_dispatch_": 1,
        "_closure_native_dispatch_": 1,
        "_closure_native_guarded_dispatch_": 1,
    },
    "lib/QoreJIT.cpp": {
        "_fast": 6,
        # the entry of a call reference: qore_rt_try_call_jit_callref_entry_t() compares the options
        "_fast_cref": 1,
    },
    "lib/QorePseudoNoArgsCalls.cpp": {
        # the key of a cache, no code
        "_variant_fast": 1,
    },
}

IR_RUN = re.compile(r"\bQoreIRInterpreter::execute\(\*?([\w.>-]+),")

# file: {IR that is run: number of runs}
IR_RUNS = {
    # evalTiered() and the specializations of a function set the options
    "lib/Function.cpp": {"ir": 3},
    "lib/JITRuntime.cpp": {
        # the code that execJITWithDeopt() runs, which sets the options
        "ir": 2,
        "callee_ir": 3,
        "body_ir": 2,
        # the expression of a background operator: it has no statements, and its calls are made by the runtime
        "code.ir": 1,
        # the compiled entry of a function with a reference in a generic parameter runs the function's own IR in place of
        # its compiled body, with the options that the entry runs with: a standard entry with those of the function, a
        # fast entry only from code with the same options
        "ir_func": 2,
    },
    "lib/QoreIRInterpreter.cpp": {
        # inline runs: a function, a method and a static method with the options of the callee
        # (QoreIRInlineCalleeParseOptionsHelper), a closure only if its options are the ones in effect, and the run of
        # a function of another Program that the first ones make
        "callee_ir": 5,
        # a handler of a block, with the options that its statements set
        "handler.handler_ir": 1,
    },
    # QoreJIT::executeWithFallback(): its two callers, evalTiered() and top-level code, have set the options
    "lib/QoreJIT.cpp": {"func": 1},
    # top-level code, with the options that ToplevelCodeParseOptionsHelper and its statements set
    "lib/StatementBlock.cpp": {"ir_func": 1},
}


class CalleeLookupsTest(unittest.TestCase):
    def check(self, expected, pattern, strip_comments, what):
        for path in sorted(p for d in ("lib", "include/qore/intern") for p in (ROOT / d).glob("*.[ch]*")):
            text = path.read_text(encoding="utf-8")
            if strip_comments:
                text = re.sub(r"^\s*(?://|\*).*$", "", text, flags=re.M)
            name = path.relative_to(ROOT).as_posix()
            self.assertEqual(expected.get(name, {}), dict(Counter(pattern.findall(text))),
                "%s: %s changed; see the description of this test" % (name, what))

    def test_symbols(self):
        self.check(SYMBOLS, SYMBOL, True, "the symbols of compiled bodies")

    def test_ir_runs(self):
        self.check(IR_RUNS, IR_RUN, True, "the runs of IR")

    def test_lookups(self):
        for path in sorted(p for d in ("lib", "include/qore/intern") for p in (ROOT / d).glob("*.[ch]*")):
            found = Counter(key for _, key in LOOKUP.findall(path.read_text(encoding="utf-8")))
            name = path.relative_to(ROOT).as_posix()
            self.assertEqual(OWN_ENTRY.get(name, {}), dict(found),
                name + ": the lookups of callees changed; see the description of this test")

    def test_pattern(self):
        self.assertEqual([("aot_batch_callee_map", "callee")],
            LOOKUP.findall("auto info = aot_batch_callee_map->find(callee);"))
        self.assertEqual([("batch_callees", "call.variant")], LOOKUP.findall("batch_callees.find(call.variant)"))
        self.assertEqual([], LOOKUP.findall("qore_aot_find_nested_callee(batch_callees, func, callee)"))
        self.assertEqual(["_fast"], SYMBOL.findall('name = ir_func->name + "_fast";'))
        self.assertEqual(["ir", "code.ir", "func"], IR_RUN.findall("QoreIRInterpreter::execute(*ir, rv);"
            "QoreIRInterpreter::execute(*code.ir, rv); QoreIRInterpreter::execute(func, rv)"))
        self.assertEqual([], IR_RUN.findall("bool QoreIRInterpreter::execute(const QoreIRFunction& func, QoreValue& v)"))


if __name__ == "__main__":
    unittest.main()
