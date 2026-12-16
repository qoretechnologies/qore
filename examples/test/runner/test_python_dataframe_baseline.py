#!/usr/bin/env python3
"""bench/python_dataframe_baseline.py, the pandas baseline of the DataFrame benchmark, connects to the PostgreSQL
database of a Qore connection string (QORE_DB_CONNSTR_PGSQL): these tests check that it reads the parts of the string,
a port after the host included, without pandas or SQLAlchemy, which the script needs only for its benchmarks.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import ast
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import re
import unittest
from unittest.mock import Mock, patch


ROOT = Path(__file__).resolve().parents[3]
SCRIPT = ROOT / "bench/python_dataframe_baseline.py"


def load_function(name, **namespace):
    """Load one benchmark function without importing pandas."""
    tree = ast.parse(SCRIPT.read_text(encoding="utf-8"), str(SCRIPT))
    funcs = [node for node in tree.body
             if isinstance(node, ast.FunctionDef) and node.name == name]
    if len(funcs) != 1:
        raise AssertionError(f"{SCRIPT} defines {name}() {len(funcs)} times")
    exec(compile(ast.Module(body=funcs, type_ignores=[]), str(SCRIPT), "exec"), namespace)
    return namespace[name]


class ParseQorePgsqlConnstrTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.parse = staticmethod(load_function("parse_qore_pgsql_connstr", re=re))

    def test_host_and_port(self):
        self.assertEqual({"username": "user", "password": "pw", "database": "db", "host": "localhost",
                          "port": 5432}, self.parse("pgsql:user/pw@db%localhost:5432"))

    def test_host_without_port(self):
        self.assertEqual({"username": "user", "password": "pw", "database": "db", "host": "db.example.com",
                          "port": None}, self.parse("pgsql:user/pw@db%db.example.com"))

    def test_no_host(self):
        # libpq's default, the local Unix socket, as with Qore's pgsql driver: not a TCP connection to localhost
        self.assertEqual({"username": "user", "password": "pw", "database": "db", "host": None,
                          "port": None}, self.parse("pgsql:user/pw@db"))

    def test_special_characters_are_not_encoded(self):
        # the URL is built from the parts, which encodes them itself
        parts = self.parse("pgsql:us:er/p@ss%w0rd@db%127.0.0.1:6543")
        self.assertEqual(("us:er", "p@ss%w0rd", "db", "127.0.0.1", 6543),
                         (parts["username"], parts["password"], parts["database"], parts["host"], parts["port"]))

    def test_other_driver(self):
        with self.assertRaisesRegex(ValueError, "unsupported Qore PostgreSQL connection string"):
            self.parse("mysql:user/pw@db%localhost:3306")


class SqlSkipTest(unittest.TestCase):
    def check_skips(self, message, reason):
        class OperationalError(Exception):
            orig = Exception(message)

        engine = Mock()
        engine.connect.side_effect = OperationalError()
        modules = {
            "sqlalchemy": Mock(create_engine=Mock(return_value=engine)),
            "sqlalchemy.exc": Mock(OperationalError=OperationalError),
        }
        add_sql_cases = load_function("add_sql_cases", os=Mock(), sql_rows=lambda: 1,
                                      qore_pgsql_to_sqlalchemy_url=Mock())
        results = {}
        output = StringIO()
        with patch.dict("sys.modules", modules), redirect_stdout(output):
            add_sql_cases(results)
        engine.connect.assert_called_once_with()
        self.assertEqual(results, {})
        self.assertEqual(output.getvalue().splitlines(), [
            f"pandas_sql_from_query: skipped ({reason})",
            f"pandas_sql_to_table: skipped ({reason})",
        ])

    def test_empty_driver_message(self):
        self.check_skips("", "connection failed")

    def test_whitespace_driver_message(self):
        self.check_skips(" \t\n ", "connection failed")

    def test_first_line_of_driver_message(self):
        self.check_skips("  unavailable\nmore details  ", "unavailable")


if __name__ == "__main__":
    unittest.main()
