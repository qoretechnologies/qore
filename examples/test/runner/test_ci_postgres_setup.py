#!/usr/bin/env python3
"""Exercise examples/test/docker_test/postgres_lib.sh without a live PostgreSQL server:
- setup_postgres_on_host() grants CREATEROLE and CREATEDB (never SUPERUSER) to the per-job role, revokes TEMP from
  PUBLIC, creates a companion <user>_notemp role with CONNECT only, and exports QORE_DB_CONNSTR_PGSQL_NOTEMP without
  printing the connection string even under xtrace (set -x);
- QORE_DB_CONNSTR_JDBC_PGSQL is exported silently when the PostgreSQL JDBC JAR is present, never printed under xtrace,
  and omitted silently when the JAR is absent;
- cleanup_postgres_on_host() drops both roles and the database.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
POSTGRES_LIB = ROOT / "examples/test/docker_test/postgres_lib.sh"


class CiPostgresSetupTest(unittest.TestCase):
    def run_setup(self, with_jar: bool):
        with tempfile.TemporaryDirectory(prefix="qore-pg-setup-") as tmp:
            root = Path(tmp)
            fake_bin = root / "bin"
            fake_bin.mkdir()
            sql_log = root / "psql.sql"
            env_file = root / "env.sh"

            fake_qore = fake_bin / "qore"
            fake_qore.write_text(
                "#!/bin/sh\n"
                "case \"$*\" in\n"
                "  *get_random_string*) printf 'AbCdEfGhIj' ;;\n"
                "  *getServerVersion*) printf '180000' ;;\n"
                "  *) exit 0 ;;\n"
                "esac\n"
            )
            fake_qore.chmod(0o755)

            fake_psql = fake_bin / "psql"
            fake_psql.write_text(f"#!/bin/sh\ncat >> '{sql_log}'\nprintf -- '---END---\\n' >> '{sql_log}'\n")
            fake_psql.chmod(0o755)

            jar_path = root / "postgresql.jar"
            if with_jar:
                jar_path.write_bytes(b"PK\x05\x06" + b"\x00" * 18)

            script = (
                "set -ex\n"
                f". '{POSTGRES_LIB}'\n"
                "setup_postgres_on_host\n"
                "{ set +x; } 2>/dev/null\n"
                "printf 'NOTEMP_SET=%s\\n' \"$([ -n \"${QORE_DB_CONNSTR_PGSQL_NOTEMP:-}\" ] && echo yes || echo no)\"\n"
                "printf 'JDBC_SET=%s\\n' \"$([ -n \"${QORE_DB_CONNSTR_JDBC_PGSQL:-}\" ] && echo yes || echo no)\"\n"
                "printf 'JDBC_HAS_URL=%s\\n' \"$(printf '%s' \"${QORE_DB_CONNSTR_JDBC_PGSQL:-}\" | grep -q 'url=jdbc:postgresql://pgsql:5432/qore_test_abcdefghij,classpath=' && echo yes || echo no)\"\n"
                "set -x\n"
                "cleanup_postgres_on_host\n"
            )
            env = {
                "PATH": f"{fake_bin}:/usr/bin:/bin",
                "ENV_FILE": str(env_file),
                "RUNNER_HOST": "pgsql",
                "QORE_PGJDBC_JAR": str(jar_path),
            }
            res = subprocess.run(["sh", "-c", script], env=env, capture_output=True, text=True)
            self.assertEqual(0, res.returncode, res.stdout + res.stderr)
            return res.stdout, res.stderr, sql_log.read_text(), env_file.read_text()

    def test_with_jar_sets_notemp_and_jdbc_without_printing_connstrs(self):
        stdout, stderr, sql, env_text = self.run_setup(with_jar=True)
        combined = stdout + stderr
        self.assertIn("NOTEMP_SET=yes", stdout)
        self.assertIn("JDBC_SET=yes", stdout)
        self.assertIn("JDBC_HAS_URL=yes", stdout)
        # Neither sensitive connection string may appear in traced stdout or stderr
        self.assertNotIn("QORE_DB_CONNSTR_JDBC_PGSQL=", combined)
        self.assertNotIn("jdbc:qore_test_abcdefghij", combined)
        self.assertNotIn("QORE_DB_CONNSTR_PGSQL_NOTEMP=", combined)
        self.assertNotIn("qore_test_abcdefghij_notemp/qore", combined)
        # Role privileges: createrole + createdb, never superuser
        self.assertIn("create user qore_test_abcdefghij password 'qore' createrole createdb;", sql)
        self.assertNotIn("superuser", sql.lower())
        self.assertIn("revoke temp on database qore_test_abcdefghij from public;", sql)
        self.assertIn("create user qore_test_abcdefghij_notemp password 'qore';", sql)
        self.assertIn("grant connect on database qore_test_abcdefghij to qore_test_abcdefghij_notemp;", sql)
        self.assertIn("drop role if exists qore_test_abcdefghij_notemp;", sql)
        # Re-sourcing ENV_FILE under set -x also must not print either connection string
        with tempfile.TemporaryDirectory(prefix="qore-pg-re-") as tmp:
            re_env = Path(tmp) / "env.sh"
            re_env.write_text(env_text)
            res = subprocess.run(["sh", "-xc", f". '{re_env}'"], capture_output=True, text=True)
            self.assertEqual(0, res.returncode, res.stderr)
            self.assertNotIn("QORE_DB_CONNSTR_JDBC_PGSQL=", res.stdout + res.stderr)
            self.assertNotIn("QORE_DB_CONNSTR_PGSQL_NOTEMP=", res.stdout + res.stderr)

    def test_missing_jar_is_silent_and_leaves_jdbc_unset(self):
        stdout, stderr, _, env_text = self.run_setup(with_jar=False)
        self.assertIn("NOTEMP_SET=yes", stdout)
        self.assertIn("JDBC_SET=no", stdout)
        self.assertNotIn("QORE_DB_CONNSTR_JDBC_PGSQL", env_text)
        self.assertNotIn("QORE_DB_CONNSTR_JDBC_PGSQL", stdout + stderr)
        self.assertNotIn("postgresql.jar", stdout)


if __name__ == "__main__":
    unittest.main()
