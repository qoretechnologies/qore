# Copyright (C) 2026 Qore Technologies, s.r.o.
"""SQLStatement skips without taking a database lock when Oracle is unconfigured (#9122)."""
from pathlib import Path
import importlib.util
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location("qore_executable", Path(__file__).with_name("qore_executable.py"))
TOOLS = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(TOOLS)


class SQLStatementIsolationTest(unittest.TestCase):
    def test_no_oracle_leaves_no_lock(self):
        qore = TOOLS.select_qore()
        script = ROOT / "examples/test/qore/classes/SQLStatement/SQLStatement.qtest"
        env = TOOLS.child_environment(qore)
        for key in ("QORE_DB_CONNSTR_ORACLE", "QORE_DB_CONNSTR_ORACLE_SYS", "QORE_TEST_LOCK_DIR"):
            env.pop(key, None)
        with tempfile.TemporaryDirectory() as tmp:
            env["TMPDIR"] = tmp
            result = subprocess.run([qore, str(script)], env=env, capture_output=True, timeout=60)
            self.assertEqual(0, result.returncode)
            self.assertIn(b"2 test cases, 2 skipped", result.stdout + result.stderr)
            self.assertEqual([], list(Path(tmp).iterdir()))


if __name__ == "__main__":
    unittest.main()
