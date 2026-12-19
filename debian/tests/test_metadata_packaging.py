#!/usr/bin/python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Check that runtime JSON API metadata is packaged in qore-stdlib, not libqore-dev."""

from pathlib import Path
import re
import shutil
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[2]
DEBIAN = ROOT / "debian"


def parse_control_stanzas(text):
    """Parse debian/control stanzas into a list of dicts keyed by lowercase field name."""
    stanzas = []
    current = {}
    last_field = None
    for raw_line in text.splitlines():
        if not raw_line.strip():
            if current:
                stanzas.append(current)
                current = {}
                last_field = None
            continue
        if raw_line.startswith("#"):
            continue
        if raw_line[0] in (" ", "\t"):
            if last_field is not None:
                current[last_field] += "\n" + raw_line.strip()
            continue
        field, _, value = raw_line.partition(":")
        last_field = field.strip().lower()
        current[last_field] = value.strip()
    if current:
        stanzas.append(current)
    return stanzas


def parse_relations(value):
    return [item.strip() for item in re.split(r",\s*", value.replace("\n", " ")) if item.strip()]


def install_entries(path):
    return [line.strip() for line in path.read_text().splitlines()
            if line.strip() and not line.strip().startswith("#")]


class MetadataPackagingTest(unittest.TestCase):
    def test_metadata_is_packaged_in_stdlib_and_not_dev(self):
        stdlib_entries = install_entries(DEBIAN / "qore-stdlib.install")
        dev_entries = install_entries(DEBIAN / "libqore-dev.install")
        self.assertIn("usr/share/qore/metadata/", stdlib_entries)
        self.assertFalse(
            any(
                entry.rstrip("/") == "usr/share/qore/metadata"
                or entry.startswith("usr/share/qore/metadata/")
                for entry in dev_entries
            ),
            f"libqore-dev.install must not package runtime metadata: {dev_entries}",
        )

    def test_stdlib_breaks_and_replaces_older_libqore_dev_snapshots(self):
        stanzas = parse_control_stanzas((DEBIAN / "control").read_text())
        stdlib = next((s for s in stanzas if s.get("package") == "qore-stdlib"), None)
        self.assertIsNotNone(stdlib, "Package: qore-stdlib stanza missing from debian/control")
        for field in ("breaks", "replaces"):
            relations = parse_relations(stdlib.get(field, ""))
            self.assertIn(
                "libqore-dev (<< ${binary:Version})",
                relations,
                f"qore-stdlib {field} must cover earlier 3.0 libqore-dev snapshots: {relations}",
            )
        if shutil.which("dpkg"):
            # Confirm that an earlier 3.0 snapshot is strictly less than a newer snapshot
            # (whereas '<< 3.0.0~' would NOT match an already-published 3.0.0~git snapshot).
            old_snap = "3.0.0~git20260928.12-0qore1~ubuntu26.04"
            new_snap = "3.0.0~git20261218.1-0qore1~ubuntu26.04"
            self.assertEqual(
                0,
                subprocess.run(["dpkg", "--compare-versions", old_snap, "lt", new_snap]).returncode,
            )
            self.assertNotEqual(
                0,
                subprocess.run(["dpkg", "--compare-versions", old_snap, "lt", "3.0.0~"]).returncode,
            )

    def test_runtime_autopkgtest_verifies_installed_metadata(self):
        runtime_test = (DEBIAN / "tests/runtime").read_text()
        self.assertIn("/usr/share/qore/metadata", runtime_test)
        self.assertIn("QppDocIndex::buildFromDirectory", runtime_test)


if __name__ == "__main__":
    unittest.main()
