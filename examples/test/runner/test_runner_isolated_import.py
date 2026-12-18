#!/usr/bin/env python3
"""Every runner test file in examples/test/runner/ must import and start alone under python3 -I -B -W error (qore#8921).

`unittest discover -s examples/test/runner` puts the runner directory on sys.path, which hides a missing
`sys.path.insert(0, str(Path(__file__).resolve().parent))` before a sibling import.  Running a runner test file
directly in isolated mode (`python3 -I -B -W error <file> --help`) drops the script's directory and cwd from
sys.path, so any unguarded top-level sibling import fails with ModuleNotFoundError.

Because `--help` exits inside `unittest.main()` before executing test methods, only top-level (module-level)
imports are caught by this check.  `-B` is passed explicitly because `-I` ignores `PYTHONDONTWRITEBYTECODE`
and would otherwise write `__pycache__` into the scanned source tree.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

RUNNER_DIR = Path(__file__).resolve().parent
#: CI suite-selection variables stripped from child environments so import-time suite skips do not fail `--help`
STRIPPED_ENV_VARS = ("QORE_CI_CMAKE_SUITE",)


def check_isolated_import(path, cwd):
    """Runs `python3 -I -B -W error <path> --help` from `cwd` and returns the CompletedProcess."""
    env = {k: v for k, v in os.environ.items() if k not in STRIPPED_ENV_VARS}
    return subprocess.run(
        [sys.executable, "-I", "-B", "-W", "error", str(path), "--help"],
        capture_output=True,
        text=True,
        timeout=30,
        cwd=str(cwd),
        env=env,
    )


class RunnerIsolatedImportTest(unittest.TestCase):
    def assert_isolated_imports(self, directory):
        """Checks every test_*.py in `directory` under `python3 -I -B -W error <file> --help`."""
        files = sorted(Path(directory).glob("test_*.py"))
        self.assertGreater(len(files), 0)
        failures = []
        with tempfile.TemporaryDirectory(prefix="qore-8921-") as tmp:
            for path in files:
                proc = check_isolated_import(path, tmp)
                if proc.returncode != 0:
                    detail = (proc.stderr or proc.stdout).strip()
                    failures.append(f"{path.name} (rc={proc.returncode}): {detail}")
        self.assertEqual([], failures, "Runner tests failed under `python3 -I -B -W error <file> --help`:\n"
                         + "\n".join(failures))

    def test_all_runner_tests_import_under_isolated_mode(self):
        pycache = RUNNER_DIR / "__pycache__"
        had_pycache = pycache.exists()
        self.assert_isolated_imports(RUNNER_DIR)
        if not had_pycache:
            self.assertFalse(pycache.exists(), f"{pycache} was created in the source tree")

    def test_catches_missing_sys_path_for_sibling_import(self):
        with tempfile.TemporaryDirectory(prefix="qore-8921-neg-") as tmp:
            tmp_dir = Path(tmp)
            (tmp_dir / "helper_mod.py").write_text("VALUE = 1\n")
            (tmp_dir / "test_bad.py").write_text(
                "import unittest\n"
                "from helper_mod import VALUE\n"
                "if __name__ == '__main__':\n"
                "    unittest.main()\n"
            )
            with self.assertRaises(AssertionError) as raised:
                self.assert_isolated_imports(tmp_dir)
            self.assertIn("test_bad.py", str(raised.exception))
            self.assertIn("ModuleNotFoundError", str(raised.exception))

    def test_no_pycache_created_in_scanned_dir(self):
        with tempfile.TemporaryDirectory(prefix="qore-8921-pyc-") as tmp:
            tmp_dir = Path(tmp)
            (tmp_dir / "helper_mod.py").write_text("VALUE = 1\n")
            (tmp_dir / "test_good.py").write_text(
                "from pathlib import Path\n"
                "import sys\n"
                "import unittest\n"
                "sys.path.insert(0, str(Path(__file__).resolve().parent))\n"
                "from helper_mod import VALUE\n"
                "if __name__ == '__main__':\n"
                "    unittest.main()\n"
            )
            self.assert_isolated_imports(tmp_dir)
            self.assertFalse((tmp_dir / "__pycache__").exists(),
                             "isolated-import check must not create __pycache__ in scanned directory")

    def test_ignores_ci_suite_selection_env(self):
        with patch.dict(os.environ, {"QORE_CI_CMAKE_SUITE": "runner"}):
            self.assert_isolated_imports(RUNNER_DIR)


if __name__ == "__main__":
    unittest.main()
