#!/usr/bin/env python3
"""Guard: every builtin qclass inheriting Serializable must declare both serializer= and deserializer=,
unless explicitly listed in ALLOW_NO_SERIALIZER (which raises SERIALIZATION-ERROR / DESERIALIZATION-ERROR).

Prevents new builtin Serializable subclasses from accidentally omitting a serializer/deserializer
without an explicit decision.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

# Builtin classes inheriting Serializable that intentionally have no serializer/deserializer
# and therefore raise SERIALIZATION-ERROR / DESERIALIZATION-ERROR.
ALLOW_NO_SERIALIZER = {
    "JsonRpcClient": "modules/json/src/QC_JsonRpcClient.qpp",
}


def scan_qpp_classes(root: Path):
    """Returns dict[name] = (rel_path, parents, has_serializer, has_deserializer)."""
    classes = {}
    qpp_files = sorted(root.glob("lib/*.qpp")) + sorted(root.glob("modules/*/src/*.qpp"))
    for path in qpp_files:
        text = path.read_text(errors="replace")
        for m in re.finditer(r"\bqclass\s+(\w+)\s*\[([^\]]*)\]", text, re.S):
            name = m.group(1)
            attrs = m.group(2)
            parents = []
            for key in ("vparent", "parent"):
                pm = re.search(rf"\b{key}\s*=\s*([^;]+)", attrs)
                if pm:
                    parents.extend(p.strip() for p in pm.group(1).split(",") if p.strip())
            has_ser = bool(re.search(r"\bserializer\s*=", attrs))
            has_deser = bool(re.search(r"\bdeserializer\s*=", attrs))
            rel = str(path.relative_to(root))
            classes[name] = (rel, parents, has_ser, has_deser)
    return classes


def inherits_serializable(name: str, classes: dict, seen=None) -> bool:
    if seen is None:
        seen = set()
    if name in seen:
        return False
    seen.add(name)
    if name == "Serializable":
        return True
    if name not in classes:
        return False
    for par in classes[name][1]:
        if inherits_serializable(par, classes, seen):
            return True
    return False


class BuiltinSerializersTest(unittest.TestCase):
    def test_all_builtin_serializable_classes_accounted_for(self):
        classes = scan_qpp_classes(ROOT)
        self.assertIn("Serializable", classes)
        self.assertIn("HTTPClient", classes)

        unexpected_missing = []
        asymmetric = []
        stale_allow = []

        for name, (rel, _parents, has_ser, has_deser) in sorted(classes.items()):
            if not inherits_serializable(name, classes):
                continue
            if has_ser != has_deser:
                asymmetric.append(f"{name} ({rel}): serializer={has_ser}, deserializer={has_deser}")
            elif not has_ser and not has_deser:
                if name not in ALLOW_NO_SERIALIZER:
                    unexpected_missing.append(f"{name} ({rel})")
            else:
                if name in ALLOW_NO_SERIALIZER:
                    stale_allow.append(f"{name} ({rel})")

        self.assertEqual([], asymmetric, f"builtin Serializable classes with only one of serializer/deserializer: {asymmetric}")
        self.assertEqual([], unexpected_missing,
                         f"builtin Serializable classes missing serializer/deserializer (add both or document in ALLOW_NO_SERIALIZER): {unexpected_missing}")
        self.assertEqual([], stale_allow,
                         f"classes in ALLOW_NO_SERIALIZER now have serializer/deserializer and should be removed: {stale_allow}")


if __name__ == "__main__":
    unittest.main()
