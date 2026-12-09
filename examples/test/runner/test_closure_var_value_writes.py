#!/usr/bin/env python3
"""Nothing writes the value of a captured variable (ClosureVarValue) other than through its own primitives.

A variable that a closure registered process-wide captured is marked, and every write to it goes through
ClosureVarValue::getLValue(), which checks it by the rule of the registered objects (issue #7937).  A write that
bypasses getLValue() through `cv->val.assign(...)` would bypass the check, so this lists the places that do it:

* lib/LocalVar.cpp and lib/Variable.cpp hold the primitives (the lifecycle, the lvalue helper and its committed write);
* the two integer-add fast paths of lib/QoreIRInterpreter.cpp write a plain int over a plain int (a variable that
  holds anything else returns to the slow path that goes through getLValue()), and plain data is what the rule allows
  to every caller, so they need no check.

A new direct write fails this test: route it through ClosureVarValue::getLValue(), or, when it can only ever replace
plain data with plain data, add it here with the reason.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest


ROOT = Path(__file__).resolve().parents[3]

#: the names that the code gives pointers to a ClosureVarValue
CELL = r"(?:cvv|cv|cvar|env_cvv|frame_cvv|cell|var|c)"
#: a write of the value through such a pointer
WRITE = re.compile(r"\b" + CELL + r"->val\.(?:assign\(|set[A-Za-z]*\(|removeValue\(|discard\(|clear\(|"
                   r"multiply|add|subtract)")
#: the primitives
PRIMITIVES = {"lib/LocalVar.cpp", "lib/Variable.cpp"}
#: the writes of plain int over plain int: file -> number of writes
PLAIN_INT_WRITES = {"lib/QoreIRInterpreter.cpp": 2}
SUFFIXES = {".cpp", ".h", ".qpp", ".ypp", ".lpp"}


def direct_writes():
    """Returns the files that write a captured variable's value directly, with the lines"""
    found = {}
    for top in ("lib", "include", "modules"):
        for path in sorted((ROOT / top).rglob("*")):
            if path.suffix not in SUFFIXES or not path.is_file():
                continue
            rel = path.relative_to(ROOT).as_posix()
            if rel in PRIMITIVES or "/build" in rel:
                continue
            for n, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
                if WRITE.search(line):
                    found.setdefault(rel, []).append(n)
    return found


class ClosureVarValueWrites(unittest.TestCase):
    def test_only_plain_int_adds_write_directly(self):
        found = direct_writes()
        unexpected = {f: l for f, l in found.items() if f not in PLAIN_INT_WRITES}
        self.assertEqual({}, unexpected, "a write of a captured variable's value that bypasses "
                         "ClosureVarValue::getLValue() (issue #7937)")
        for f, n in PLAIN_INT_WRITES.items():
            self.assertEqual(n, len(found.get(f, [])), f"the direct int writes of {f}")

    def test_cell_flag_is_checked_in_get_lvalue(self):
        text = (ROOT / "lib/Variable.cpp").read_text()
        body = text[text.index("int ClosureVarValue::getLValue(LValueHelper& lvh, bool for_remove"):]
        body = body[:body.index("\n}\n")]
        self.assertIn("registered.load(", body)
        self.assertIn("setRegisteredCellWrite(", body)


if __name__ == "__main__":
    unittest.main()
