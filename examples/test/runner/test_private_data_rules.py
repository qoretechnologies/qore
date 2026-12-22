#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Reports the builtin classes with private data that the value-aware registration checks refuse (qore#7745).

An object that holds the private data of a builtin class is accepted in a process-wide registration of code that a
trusted (governed) sandbox governs only if the class declares that its private data holds no Qore objects, closures or
call references (scalar values only; the qpp class flag "noQoreValues") or registers a visitor of the values that it
holds (the qpp class property "values_visitor") and declares that its objects are registrable (the qpp class flag
"registrable"; a visitor alone makes the private data readable only for the checks of code that no sandbox governs,
qore#6948); the private data of any other class is refused, as the checks cannot
walk it (see
design/module-sandboxing-audit-guide.md).  This check lists the qpp classes with private data ("arg=") that declare
neither, so that the audit stays visible; it does not fail for them.  It fails only if the declarations cannot be read
or a declared rule names no private data.

Usage: test_private_data_rules.py [-v]
"""

from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[3]

# a qpp class declaration: the name and the bracketed properties, which can span lines
QCLASS = re.compile(r"^qclass\s+([A-Za-z_]\w*)(?:<[^>]*>)?\s*\[(.*?)\];", re.M | re.S)


def qpp_classes(root):
    """Returns (file, class, properties) for every qpp class declaration of libqore and the binary modules."""
    files = sorted(root.glob("lib/*.qpp")) + sorted(root.glob("modules/*/src/*.qpp"))
    rv = []
    for f in files:
        text = f.read_text(encoding="utf-8", errors="replace")
        for m in QCLASS.finditer(text):
            rv.append((f.relative_to(root), m.group(1), m.group(2)))
    return rv


def classify(props):
    """Returns 'value-free', 'visitor', 'refused' or None (no private data) for the properties of a class."""
    has_arg = re.search(r"(^|;)\s*arg\s*=", props) is not None
    flags = re.search(r"(^|;)\s*flags\s*=\s*([^;\]]*)", props)
    value_free = bool(flags and "noQoreValues" in [x.strip() for x in flags.group(2).split(",")])
    visitor = re.search(r"(^|;)\s*values_visitor\s*=", props) is not None
    registrable = bool(flags and "registrable" in [x.strip() for x in flags.group(2).split(",")])
    if not has_arg:
        return "rule without private data" if (value_free or visitor or registrable) else None
    if registrable and not visitor:
        return "registrable without visitor"
    if visitor:
        # a visitor makes the private data readable for the checks of code that no sandbox governs; only the flag
        # "registrable" lets governed code register the objects of the class (qore#6948)
        return "visitor" if registrable else "check-only visitor"
    if value_free:
        return "value-free"
    return "refused"


class PrivateDataRulesTest(unittest.TestCase):
    def test_report(self):
        classes = qpp_classes(ROOT)
        self.assertTrue(classes, "no qpp class declarations found")
        report = {}
        for f, name, props in classes:
            kind = classify(props)
            if kind:
                report.setdefault(kind, []).append("%s (%s)" % (name, f))
        # a rule must belong to a class with private data
        self.assertNotIn("rule without private data", report, report.get("rule without private data"))
        self.assertNotIn("registrable without visitor", report, report.get("registrable without visitor"))
        # the classes whose rules are known
        names = {kind: {x.split(" ")[0] for x in v} for kind, v in report.items()}
        self.assertIn("Queue", names.get("visitor", set()))
        self.assertIn("Mutex", names.get("value-free", set()))
        self.assertIn("ThreadPool", names.get("check-only visitor", set()))
        refused = report.get("refused", [])
        print("\nbuiltin classes with private data whose objects the value-aware registration checks refuse "
              "(no noQoreValues flag and no values_visitor): %d" % len(refused), file=sys.stderr)
        for line in sorted(refused):
            print("  " + line, file=sys.stderr)


if __name__ == "__main__":
    unittest.main()
