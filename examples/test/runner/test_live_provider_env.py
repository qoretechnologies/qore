#!/usr/bin/env python3
"""run_tests.sh removes ambient provider credential variables for every test unless live calls are enabled (qore#9108).

Uses made-up values only and never prints any credential variable value.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_watchdog import ROOT, RUN_TESTS, RunnerTree  # noqa: E402

AMBIENT_FILE = ROOT / "examples/test/live-provider-ambient-vars.txt"
LIVE_HELPER = ROOT / "examples/test/LiveProviderTest.qm"

# Made-up sentinel values — never real keys, never printed
FAKE_VALUES = {
    "aws": "fake-aws-sentinel-9108",
    "google": "fake-google-sentinel-9108",
    "azure": "fake-azure-sentinel-9108",
}

# Expected providers and a representative set of variables per provider
EXPECTED_SAMPLE = {
    "aws": ("AWS_ACCESS_KEY_ID", "AWS_SECRET_ACCESS_KEY", "AWS_PROFILE", "AWS_ROLE_ARN"),
    "google": ("GOOGLE_APPLICATION_CREDENTIALS", "CLOUDSDK_CONFIG"),
    "azure": ("AZURE_CLIENT_ID", "AZURE_CLIENT_SECRET", "MSI_SECRET"),
}


def load_ambient_spec():
    """Parses examples/test/live-provider-ambient-vars.txt into (unset_by_provider, set_by_provider)."""
    unset_map = {}
    set_map = {}
    for raw in AMBIENT_FILE.read_text().splitlines():
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split()
        if parts[0] == "unset" and len(parts) == 3:
            unset_map.setdefault(parts[1], []).append(parts[2])
        elif parts[0] == "set" and len(parts) == 3 and "=" in parts[2]:
            k, v = parts[2].split("=", 1)
            set_map.setdefault(parts[1], {})[k] = v
        else:
            raise AssertionError(f"unexpected line in {AMBIENT_FILE}: {raw!r}")
    return unset_map, set_map


class LiveProviderEnvTest(unittest.TestCase):
    """run_tests.sh strips ambient provider credentials for all tests unless QORE_TEST_LIVE_PROVIDERS enables them."""

    def _run_probe(self, optin, unset_map, set_map, extra_files=None):
        """Runs a stand-in test under run_tests.sh with fake ambient credentials and returns boolean match status."""
        with tempfile.TemporaryDirectory(prefix="qore-live-env-") as td:
            tree = RunnerTree(td)
            for fname in (extra_files or ()):
                (tree.root / fname).write_text("")
            report = Path(td) / "report.json"
            all_unset = {p: list(vs) for p, vs in unset_map.items()}
            all_set = {p: dict(vs) for p, vs in set_map.items()}
            # The test script checks presence/equality only and writes booleans (never values) to report.json
            tree.add_test("probe.qtest", f"""\
                import json, os
                unset_map = {all_unset!r}
                set_map = {all_set!r}
                fakes = {FAKE_VALUES!r}
                out = {{"unset": {{}}, "set": {{}}}}
                for prov, names in unset_map.items():
                    out["unset"][prov] = {{
                        n: ("absent" if n not in os.environ else ("fake" if os.environ[n] == fakes[prov] else "other"))
                        for n in names
                    }}
                for prov, kv in set_map.items():
                    out["set"][prov] = {{
                        k: (os.environ.get(k) == v) for k, v in kv.items()
                    }}
                with open({str(report)!r}, "w") as fh:
                    json.dump(out, fh)
                print("Ran 1 test case, 1 succeeded")
                """)
            extra = {}
            for prov, names in unset_map.items():
                for n in names:
                    extra[n] = FAKE_VALUES[prov]
            for prov, kv in set_map.items():
                for k in kv:
                    extra.pop(k, None)
            if optin is not None:
                extra["QORE_TEST_LIVE_PROVIDERS"] = optin
            env = tree.env(**extra)
            if optin is None:
                env.pop("QORE_TEST_LIVE_PROVIDERS", None)
            for prov, kv in set_map.items():
                for k in kv:
                    env.pop(k, None)
            res = subprocess.run(
                ["sh", str(RUN_TESTS), "-d", "tests"],
                cwd=tree.root,
                env=env,
                capture_output=True,
                text=True,
                timeout=60,
            )
            self.assertEqual(0, res.returncode, f"run_tests.sh failed: stdout={res.stdout}\nstderr={res.stderr}")
            self.assertTrue(report.exists(), "probe test did not write its report")
            return json.loads(report.read_text())

    def test_shared_file_exists_and_used_by_helper(self):
        self.assertTrue(AMBIENT_FILE.is_file(), f"shared list file missing: {AMBIENT_FILE}")
        unset_map, set_map = load_ambient_spec()
        for prov, sample in EXPECTED_SAMPLE.items():
            self.assertIn(prov, unset_map)
            for var in sample:
                self.assertIn(var, unset_map[prov])
        self.assertEqual("true", set_map.get("aws", {}).get("AWS_EC2_METADATA_DISABLED"))
        self.assertEqual("1", set_map.get("google", {}).get("QORE_GCP_ADC_DISABLED"))

        # LiveProviderTest.qm must read the shared file instead of duplicating the variable names
        helper_src = LIVE_HELPER.read_text()
        self.assertIn("live-provider-ambient-vars.txt", helper_src,
                      "LiveProviderTest.qm must load ambient variables from live-provider-ambient-vars.txt")
        self.assertNotIn('"AWS_ACCESS_KEY_ID"', helper_src,
                         "LiveProviderTest.qm must not duplicate the ambient variable list")

    def test_default_strips_all_ambient_vars(self):
        self.assertTrue(AMBIENT_FILE.is_file(), f"shared list file missing: {AMBIENT_FILE}")
        unset_map, set_map = load_ambient_spec()
        rep = self._run_probe(None, unset_map, set_map)
        for prov, statuses in rep["unset"].items():
            for var, st in statuses.items():
                self.assertEqual("absent", st, f"{prov}:{var} should be unset by default")
        for prov, flags in rep["set"].items():
            for var, matched in flags.items():
                self.assertTrue(matched, f"{prov}:{var} disable var should be set by default")

    def test_selective_optin_keeps_enabled_and_strips_disabled(self):
        self.assertTrue(AMBIENT_FILE.is_file(), f"shared list file missing: {AMBIENT_FILE}")
        unset_map, set_map = load_ambient_spec()
        rep = self._run_probe(" AWS , google ", unset_map, set_map)
        for prov in ("aws", "google"):
            for var, st in rep["unset"][prov].items():
                self.assertEqual("fake", st, f"{prov}:{var} should be preserved when enabled")
            for var, matched in rep["set"].get(prov, {}).items():
                self.assertFalse(matched, f"{prov}:{var} should not be forced when {prov} is enabled")
        for var, st in rep["unset"]["azure"].items():
            self.assertEqual("absent", st, f"azure:{var} should be unset when only aws,google enabled")

    def test_all_and_one_keep_all_providers(self):
        self.assertTrue(AMBIENT_FILE.is_file(), f"shared list file missing: {AMBIENT_FILE}")
        unset_map, set_map = load_ambient_spec()
        for optin in ("1", "all", " ALL ", " 1 "):
            rep = self._run_probe(optin, unset_map, set_map)
            for prov, statuses in rep["unset"].items():
                for var, st in statuses.items():
                    self.assertEqual("fake", st, f"{prov}:{var} should be preserved for {optin!r}")
            for prov, flags in rep["set"].items():
                for var, matched in flags.items():
                    self.assertFalse(matched, f"{prov}:{var} should not be forced for {optin!r}")

    def test_garbage_optin_strips_all(self):
        self.assertTrue(AMBIENT_FILE.is_file(), f"shared list file missing: {AMBIENT_FILE}")
        unset_map, set_map = load_ambient_spec()
        for optin in ("", "0", "no", "yes", "true", "aws-x", "*"):
            rep = self._run_probe(optin, unset_map, set_map)
            for prov, statuses in rep["unset"].items():
                for var, st in statuses.items():
                    self.assertEqual("absent", st, f"{prov}:{var} should be unset for garbage {optin!r}")

    def test_glob_char_does_not_expand_filenames(self):
        self.assertTrue(AMBIENT_FILE.is_file(), f"shared list file missing: {AMBIENT_FILE}")
        unset_map, set_map = load_ambient_spec()
        # Create a file literally named "aws" in cwd; an unquoted `for _lp_id in $_lp_opt`
        # would glob "*" to "aws" and mistakenly enable AWS live credentials.
        rep = self._run_probe("*", unset_map, set_map, extra_files=("aws",))
        for var, st in rep["unset"]["aws"].items():
            self.assertEqual("absent", st, f"aws:{var} must stay unset when cwd has file 'aws' and optin='*'")


if __name__ == "__main__":
    unittest.main()
