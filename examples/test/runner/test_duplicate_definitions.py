#!/usr/bin/env python3
"""A Python test or helper under examples/test/runner/ does not define two functions, methods, or classes with the
same name in the same scope (qore#8954).

In Python, a second ``def`` or ``class`` with the same name in the same class or module silently replaces the first
one.  In a ``unittest.TestCase``, a duplicated ``test_*`` method silently hides the earlier test so its assertions
never run.  This guard walks the AST of every Python file under ``examples/test/runner/`` and fails on any duplicate
function, method, or class definition in the same block (allowing ``@<prop>.setter``, ``@<prop>.deleter``,
``@overload``, and mutually exclusive ``if``/``else`` or ``match``/``case`` branches).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import ast
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[3]
RUNNER_DIR = Path(__file__).resolve().parent


def _is_allowed_redefinition(node):
    """True for decorators that intentionally reuse a method/function name."""
    if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
        return False
    for dec in node.decorator_list:
        if isinstance(dec, ast.Name) and dec.id == "overload":
            return True
        if isinstance(dec, ast.Attribute) and dec.attr in ("setter", "deleter", "overload", "register"):
            return True
        if isinstance(dec, ast.Call):
            fn = dec.func
            if isinstance(fn, ast.Attribute) and fn.attr == "register":
                return True
    return False


def _walk_block(stmts, label, scope, problems):
    seen = {}
    for node in stmts:
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            if not _is_allowed_redefinition(node):
                if node.name in seen:
                    problems.append(
                        "%s:%d: duplicate %s '%s%s' (first defined at line %d)"
                        % (label, node.lineno, type(node).__name__, scope, node.name, seen[node.name])
                    )
                else:
                    seen[node.name] = node.lineno
            _walk_block(node.body, label, scope + node.name + ".", problems)
            continue

        body = getattr(node, "body", None)
        if isinstance(body, list):
            _walk_block(body, label, scope, problems)
        handlers = getattr(node, "handlers", None)
        if isinstance(handlers, list):
            for handler in handlers:
                _walk_block(handler.body, label, scope, problems)
        cases = getattr(node, "cases", None)
        if isinstance(cases, list):
            for case in cases:
                _walk_block(case.body, label, scope, problems)
        for attr in ("orelse", "finalbody"):
            sub = getattr(node, attr, None)
            if isinstance(sub, list):
                _walk_block(sub, label, scope, problems)


def find_duplicate_definitions(source, label):
    """Return a list of human-readable problem strings for duplicate definitions in ``source``."""
    tree = ast.parse(source, filename=label)
    problems = []
    _walk_block(tree.body, label, "", problems)
    return problems


class DuplicateDefinitionsTest(unittest.TestCase):
    def test_no_duplicate_definitions_in_runner(self):
        """Every Python file under examples/test/runner/ defines each function, method, and class once per scope"""
        files = sorted(RUNNER_DIR.rglob("*.py"))
        self.assertGreaterEqual(len(files), 50)
        problems = []
        for path in files:
            if not path.is_file():
                continue
            rel = path.relative_to(ROOT).as_posix()
            problems.extend(find_duplicate_definitions(path.read_bytes(), rel))
        self.assertEqual([], problems, "duplicate function, method, or class definitions found:\n" + "\n".join(problems))

    def test_catches_duplicate_test_methods(self):
        """A duplicate test method in a TestCase is reported with both line numbers"""
        src = (
            "import unittest\n"
            "class SampleTest(unittest.TestCase):\n"
            "    def test_one(self):\n"
            "        pass\n"
            "    def test_one(self):\n"
            "        pass\n"
        )
        problems = find_duplicate_definitions(src, "sample.py")
        self.assertEqual(
            ["sample.py:5: duplicate FunctionDef 'SampleTest.test_one' (first defined at line 3)"],
            problems,
        )

    def test_catches_duplicate_functions_and_classes(self):
        """Duplicate module-level functions, async functions, classes, and cross-kind shadowing are reported"""
        src = (
            "def helper():\n"
            "    return 1\n"
            "def helper():\n"
            "    return 2\n"
            "async def work():\n"
            "    return 1\n"
            "async def work():\n"
            "    return 2\n"
            "class Box:\n"
            "    pass\n"
            "class Box:\n"
            "    pass\n"
            "class Dual:\n"
            "    pass\n"
            "def Dual():\n"
            "    return 0\n"
        )
        problems = find_duplicate_definitions(src, "mod.py")
        self.assertEqual(
            [
                "mod.py:3: duplicate FunctionDef 'helper' (first defined at line 1)",
                "mod.py:7: duplicate AsyncFunctionDef 'work' (first defined at line 5)",
                "mod.py:11: duplicate ClassDef 'Box' (first defined at line 9)",
                "mod.py:15: duplicate FunctionDef 'Dual' (first defined at line 13)",
            ],
            problems,
        )

    def test_allows_properties_overloads_and_branches(self):
        """Property accessors, typing overloads, singledispatch registers, and if/else branches are allowed"""
        src = (
            "import typing\n"
            "from functools import singledispatch\n"
            "from typing import overload\n"
            "@overload\n"
            "def parse(x: int) -> int: ...\n"
            "@typing.overload\n"
            "def parse(x: str) -> str: ...\n"
            "def parse(x):\n"
            "    return x\n"
            "@singledispatch\n"
            "def fmt(x):\n"
            "    return str(x)\n"
            "@fmt.register(int)\n"
            "def _(x):\n"
            "    return hex(x)\n"
            "@fmt.register(str)\n"
            "def _(x):\n"
            "    return repr(x)\n"
            "class Holder:\n"
            "    @property\n"
            "    def val(self):\n"
            "        return 1\n"
            "    @val.setter\n"
            "    def val(self, v):\n"
            "        pass\n"
            "    @val.deleter\n"
            "    def val(self):\n"
            "        pass\n"
            "if True:\n"
            "    def cond_fn():\n"
            "        return 1\n"
            "else:\n"
            "    def cond_fn():\n"
            "        return 2\n"
        )
        self.assertEqual([], find_duplicate_definitions(src, "ok.py"))

    def test_catches_nested_scope_duplicates(self):
        """Duplicate definitions inside functions or inside the same conditional branch are reported"""
        src = (
            "def outer():\n"
            "    def inner():\n"
            "        return 1\n"
            "    def inner():\n"
            "        return 2\n"
            "if True:\n"
            "    def branch_fn():\n"
            "        return 1\n"
            "    def branch_fn():\n"
            "        return 2\n"
        )
        problems = find_duplicate_definitions(src, "nested.py")
        self.assertEqual(
            [
                "nested.py:4: duplicate FunctionDef 'outer.inner' (first defined at line 2)",
                "nested.py:9: duplicate FunctionDef 'branch_fn' (first defined at line 7)",
            ],
            problems,
        )


if __name__ == "__main__":
    unittest.main()
