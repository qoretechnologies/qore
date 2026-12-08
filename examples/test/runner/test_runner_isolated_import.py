#!/usr/bin/env python3
"""Every runner test file in examples/test/runner/ must import and start alone under python3 -I -W error (qore#8921).

`unittest discover -s examples/test/runner` puts the runner directory on sys.path, which hides a missing
`sys.path.insert(0, str(Path(__file__).resolve().parent))` before a sibling import.  Running a runner test file
directly in isolated mode (`python3 -I -W error <file>`) drops the script's directory and cwd from sys.path, so
any unguarded sibling import fails with ModuleNotFoundError.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

RUNNER_DIR = Path(__file__).resolve().parent


def check_isolated_import(path, cwd):
    """Runs `python3 -I -W error <path> --help` from `cwd` and returns the CompletedProcess."""
    return subprocess.run(
        [sys.executable, "-I", "-W", "error", str(path), "--help"],
        capture_output=True,
        text=True,
        timeout=30,
        cwd=str(cwd),
    )


class RunnerIsolatedImportTest(unittest.TestCase):
    def test_all_runner_tests_import_under_isolated_mode(self):
        files = sorted(RUNNER_DIR.glob("test_*.py"))
        self.assertGreater(len(files), 0)
        failures = []
        with tempfile.TemporaryDirectory(prefix="qore-8921-") as tmp:
            for path in files:
                proc = check_isolated_import(path, tmp)
                if proc.returncode != 0:
                    detail = (proc.stderr or proc.stdout).strip()
                    failures.append(f"{path.name} (rc={proc.returncode}): {detail}")
        self.assertEqual([], failures, "Runner tests failed under `python3 -I -W error <file> --help`:\n"
                         + "\n".join(failures))

    def test_catches_missing_sys_path_for_sibling_import(self):
        with tempfile.TemporaryDirectory(prefix="qore-8921-neg-") as tmp:
            tmp_dir = Path(tmp)
            (tmp_dir / "helper_mod.py").write_text("VALUE = 1\n")
            bad = tmp_dir / "test_bad.py"
            bad.write_text(
                "import unittest\n"
                "from helper_mod import VALUE\n"
                "if __name__ == '__main__':\n"
                "    unittest.main()\n"
            )
            proc = check_isolated_import(bad, tmp_dir)
            self.assertNotEqual(0, proc.returncode)
            self.assertIn("ModuleNotFoundError", proc.stderr)


if __name__ == "__main__":
    unittest.main()
