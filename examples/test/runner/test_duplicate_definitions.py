#!/usr/bin/env python3
"""A Python test or helper under examples/test/runner/ does not shadow a function, method, class, or
module/class-level assignment with another definition of the same name in the same block (qore#8954).

In Python, a second ``def``, ``class``, or module/class-level assignment with the same name in the same
scope silently replaces the first one.  In a ``unittest.TestCase``, a duplicated ``test_*`` method
silently hides the earlier test so its assertions never run.  This guard walks the AST of every Python
file under ``examples/test/runner/`` and fails on any duplicate definition in the same block (allowing
``@<name>.setter``/``@<name>.deleter`` matching the defined name, ``@<name>.register`` or
``@<x>.register`` on ``_``, ``@overload``, augmented assignments, local variable rebinding inside
functions, and mutually exclusive ``if``/``else``, ``try``/``except``, or ``match``/``case`` branches).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import ast
from pathlib import Path
import sys
import unittest


ROOT = Path(__file__).resolve().parents[3]
RUNNER_DIR = Path(__file__).resolve().parent

_CONDITIONAL_NODES = tuple(
    cls for cls in (ast.If, ast.Try, getattr(ast, "TryStar", None), getattr(ast, "Match", None)) if cls is not None
)


def _register_attr(dec):
    """Return the ``Attribute`` node for ``@x.register`` or ``@x.register(...)``, else ``None``."""
    if isinstance(dec, ast.Attribute) and dec.attr == "register":
        return dec
    if isinstance(dec, ast.Call) and isinstance(dec.func, ast.Attribute) and dec.func.attr == "register":
        return dec.func
    return None


def _is_allowed_redefinition(node):
    """True for decorators that intentionally reuse a method/function name."""
    if not isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
        return False
    for dec in node.decorator_list:
        if isinstance(dec, ast.Name) and dec.id == "overload":
            return True
        if isinstance(dec, ast.Attribute):
            if dec.attr == "overload":
                return True
            if (
                dec.attr in ("setter", "deleter")
                and isinstance(dec.value, ast.Name)
                and dec.value.id == node.name
            ):
                return True
        reg = _register_attr(dec)
        if reg is not None and (
            node.name == "_" or (isinstance(reg.value, ast.Name) and reg.value.id == node.name)
        ):
            return True
    return False


def _target_names(target):
    """Yield bound variable names from an assignment target, ignoring attributes, subscripts, and ``_``."""
    if isinstance(target, ast.Name):
        if target.id != "_":
            yield target.id
    elif isinstance(target, (ast.Tuple, ast.List)):
        for elt in target.elts:
            yield from _target_names(elt)
    elif isinstance(target, ast.Starred):
        yield from _target_names(target.value)


def _record_name(seen, name, lineno, kind, label, scope, problems):
    if name in seen:
        problems.append(
            "%s:%d: duplicate %s '%s%s' (first defined at line %d)"
            % (label, lineno, kind, scope, name, seen[name])
        )
    else:
        seen[name] = lineno


def _walk_block(stmts, label, scope, problems, check_assigns=False):
    seen = {}
    for node in stmts:
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            if not _is_allowed_redefinition(node):
                _record_name(seen, node.name, node.lineno, type(node).__name__, label, scope, problems)
            _walk_block(
                node.body,
                label,
                scope + node.name + ".",
                problems,
                check_assigns=isinstance(node, ast.ClassDef),
            )
            continue

        if check_assigns:
            if isinstance(node, ast.Assign):
                for target in node.targets:
                    for name in _target_names(target):
                        _record_name(seen, name, node.lineno, "Assign", label, scope, problems)
                continue
            if isinstance(node, ast.AnnAssign) and node.value is not None and isinstance(node.target, ast.Name):
                if node.target.id != "_":
                    _record_name(seen, node.target.id, node.lineno, "AnnAssign", label, scope, problems)
                continue

        sub_check_assigns = check_assigns and isinstance(node, _CONDITIONAL_NODES)
        body = getattr(node, "body", None)
        if isinstance(body, list):
            _walk_block(body, label, scope, problems, check_assigns=sub_check_assigns)
        handlers = getattr(node, "handlers", None)
        if isinstance(handlers, list):
            for handler in handlers:
                _walk_block(handler.body, label, scope, problems, check_assigns=sub_check_assigns)
        cases = getattr(node, "cases", None)
        if isinstance(cases, list):
            for case in cases:
                _walk_block(case.body, label, scope, problems, check_assigns=sub_check_assigns)
        for attr in ("orelse", "finalbody"):
            sub = getattr(node, attr, None)
            if isinstance(sub, list):
                _walk_block(sub, label, scope, problems, check_assigns=sub_check_assigns)


def find_duplicate_definitions(source, label):
    """Return a list of human-readable problem strings for duplicate definitions in ``source``."""
    tree = ast.parse(source, filename=label)
    problems = []
    _walk_block(tree.body, label, "", problems, check_assigns=True)
    return problems


class DuplicateDefinitionsTest(unittest.TestCase):
    def test_no_duplicate_definitions_in_runner(self):
        """Every Python file under examples/test/runner/ defines each symbol once per scope"""
        files = sorted(RUNNER_DIR.rglob("*.py"))
        self.assertGreaterEqual(len(files), 50)
        problems = []
        for path in files:
            if not path.is_file():
                continue
            rel = path.relative_to(ROOT).as_posix()
            problems.extend(find_duplicate_definitions(path.read_bytes(), rel))
        self.assertEqual(
            [],
            problems,
            "duplicate definitions found:\n" + "\n".join(problems),
        )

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
            "@overload\n"
            "async def aparse(x: int) -> int: ...\n"
            "async def aparse(x):\n"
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
            "@fmt.register\n"
            "def _(x: bytes):\n"
            "    return x.hex()\n"
            "def reg_same(x):\n"
            "    return x\n"
            "@reg_same.register\n"
            "def reg_same(x: int):\n"
            "    return x + 1\n"
            "@reg_same.register(str)\n"
            "def reg_same(x):\n"
            "    return x\n"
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

    def test_rejects_mismatched_decorator_exemptions(self):
        """A @x.setter, @x.deleter, or @x.register decorator does not exempt a different function name"""
        src = (
            "class Holder:\n"
            "    def test_a(self):\n"
            "        pass\n"
            "    @other.setter\n"
            "    def test_a(self):\n"
            "        pass\n"
            "    def test_b(self):\n"
            "        pass\n"
            "    @other.deleter\n"
            "    def test_b(self):\n"
            "        pass\n"
            "    def test_c(self):\n"
            "        pass\n"
            "    @other.register\n"
            "    def test_c(self):\n"
            "        pass\n"
            "    def test_d(self):\n"
            "        pass\n"
            "    @other.register(int)\n"
            "    def test_d(self):\n"
            "        pass\n"
            "    def test_e(self):\n"
            "        pass\n"
            "    @a.test_e.setter\n"
            "    def test_e(self):\n"
            "        pass\n"
            "    def _(self):\n"
            "        pass\n"
            "    @other.setter\n"
            "    def _(self):\n"
            "        pass\n"
            "    @other.something(int)\n"
            "    def _(self):\n"
            "        pass\n"
            "    def test_f(self):\n"
            "        pass\n"
            "    @a.test_f.register\n"
            "    def test_f(self):\n"
            "        pass\n"
            "    def test_g(self):\n"
            "        pass\n"
            "    @a.test_g.register(int)\n"
            "    def test_g(self):\n"
            "        pass\n"
            "    def test_h(self):\n"
            "        pass\n"
            "    @test_h.other\n"
            "    def test_h(self):\n"
            "        pass\n"
            "    @test_h.something(int)\n"
            "    def test_h(self):\n"
            "        pass\n"
            "class Dup:\n"
            "    pass\n"
            "@overload\n"
            "class Dup:\n"
            "    pass\n"
        )
        problems = find_duplicate_definitions(src, "mismatch.py")
        self.assertEqual(
            [
                "mismatch.py:5: duplicate FunctionDef 'Holder.test_a' (first defined at line 2)",
                "mismatch.py:10: duplicate FunctionDef 'Holder.test_b' (first defined at line 7)",
                "mismatch.py:15: duplicate FunctionDef 'Holder.test_c' (first defined at line 12)",
                "mismatch.py:20: duplicate FunctionDef 'Holder.test_d' (first defined at line 17)",
                "mismatch.py:25: duplicate FunctionDef 'Holder.test_e' (first defined at line 22)",
                "mismatch.py:30: duplicate FunctionDef 'Holder._' (first defined at line 27)",
                "mismatch.py:33: duplicate FunctionDef 'Holder._' (first defined at line 27)",
                "mismatch.py:38: duplicate FunctionDef 'Holder.test_f' (first defined at line 35)",
                "mismatch.py:43: duplicate FunctionDef 'Holder.test_g' (first defined at line 40)",
                "mismatch.py:48: duplicate FunctionDef 'Holder.test_h' (first defined at line 45)",
                "mismatch.py:51: duplicate FunctionDef 'Holder.test_h' (first defined at line 45)",
                "mismatch.py:56: duplicate ClassDef 'Dup' (first defined at line 53)",
            ],
            problems,
        )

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

    def test_catches_duplicates_in_except_else_finally_and_case(self):
        """Duplicate definitions inside except, else, finally, and match/case blocks are reported"""
        src = (
            "try:\n"
            "    pass\n"
            "except Exception:\n"
            "    def dup_exc():\n"
            "        return 1\n"
            "    def dup_exc():\n"
            "        return 2\n"
            "else:\n"
            "    def dup_try_else():\n"
            "        return 1\n"
            "    def dup_try_else():\n"
            "        return 2\n"
            "finally:\n"
            "    def dup_fin():\n"
            "        return 1\n"
            "    def dup_fin():\n"
            "        return 2\n"
            "if False:\n"
            "    pass\n"
            "else:\n"
            "    def dup_if_else():\n"
            "        return 1\n"
            "    def dup_if_else():\n"
            "        return 2\n"
        )
        problems = find_duplicate_definitions(src, "blocks.py")
        self.assertEqual(
            [
                "blocks.py:6: duplicate FunctionDef 'dup_exc' (first defined at line 4)",
                "blocks.py:11: duplicate FunctionDef 'dup_try_else' (first defined at line 9)",
                "blocks.py:16: duplicate FunctionDef 'dup_fin' (first defined at line 14)",
                "blocks.py:23: duplicate FunctionDef 'dup_if_else' (first defined at line 21)",
            ],
            problems,
        )
        if sys.version_info >= (3, 10):
            match_src = (
                "match 1:\n"
                "    case 1:\n"
                "        def dup_case():\n"
                "            return 1\n"
                "        def dup_case():\n"
                "            return 2\n"
            )
            self.assertEqual(
                ["match.py:5: duplicate FunctionDef 'dup_case' (first defined at line 3)"],
                find_duplicate_definitions(match_src, "match.py"),
            )

    def test_catches_duplicate_module_and_class_assignments(self):
        """Duplicate module-level and class-level assignments (including annotated and unpacked) are reported"""
        src = (
            "CATEGORIES = ('a', 'b')\n"
            "CATEGORIES = ('a', 'b')\n"
            "VAL: int = 1\n"
            "VAL: int = 2\n"
            "MIX: int = 1\n"
            "MIX = 2\n"
            "A, B = 1, 2\n"
            "B = 3\n"
            "[C, D] = [1, 2]\n"
            "D = 3\n"
            "E, *F = [1, 2, 3]\n"
            "F = []\n"
            "CONST = 1\n"
            "def CONST():\n"
            "    return 2\n"
            "class Cfg:\n"
            "    X = 1\n"
            "    X = 2\n"
            "    Y: str = 'a'\n"
            "    Y: str = 'b'\n"
            "    def m(self):\n"
            "        pass\n"
            "    m = 1\n"
            "if True:\n"
            "    BRANCH_CONST = 1\n"
            "    BRANCH_CONST = 2\n"
            "try:\n"
            "    TRY_CONST = 1\n"
            "    TRY_CONST = 2\n"
            "except Exception:\n"
            "    pass\n"
            "CHAIN_A = CHAIN_B = 1\n"
            "CHAIN_B = 2\n"
            "def make_cls():\n"
            "    class LocalCfg:\n"
            "        Z = 1\n"
            "        Z = 2\n"
        )
        problems = find_duplicate_definitions(src, "assigns.py")
        self.assertEqual(
            [
                "assigns.py:2: duplicate Assign 'CATEGORIES' (first defined at line 1)",
                "assigns.py:4: duplicate AnnAssign 'VAL' (first defined at line 3)",
                "assigns.py:6: duplicate Assign 'MIX' (first defined at line 5)",
                "assigns.py:8: duplicate Assign 'B' (first defined at line 7)",
                "assigns.py:10: duplicate Assign 'D' (first defined at line 9)",
                "assigns.py:12: duplicate Assign 'F' (first defined at line 11)",
                "assigns.py:14: duplicate FunctionDef 'CONST' (first defined at line 13)",
                "assigns.py:18: duplicate Assign 'Cfg.X' (first defined at line 17)",
                "assigns.py:20: duplicate AnnAssign 'Cfg.Y' (first defined at line 19)",
                "assigns.py:23: duplicate Assign 'Cfg.m' (first defined at line 21)",
                "assigns.py:26: duplicate Assign 'BRANCH_CONST' (first defined at line 25)",
                "assigns.py:29: duplicate Assign 'TRY_CONST' (first defined at line 28)",
                "assigns.py:33: duplicate Assign 'CHAIN_B' (first defined at line 32)",
                "assigns.py:37: duplicate Assign 'make_cls.LocalCfg.Z' (first defined at line 36)",
            ],
            problems,
        )
        if sys.version_info >= (3, 10):
            match_src = (
                "match 1:\n"
                "    case 1:\n"
                "        CASE_CONST = 1\n"
                "        CASE_CONST = 2\n"
            )
            self.assertEqual(
                ["match_assign.py:4: duplicate Assign 'CASE_CONST' (first defined at line 3)"],
                find_duplicate_definitions(match_src, "match_assign.py"),
            )

    def test_allows_augmented_conditional_and_local_assignments(self):
        """Augmented assignments, conditional branches, local rebinding, loops, and annotations are allowed"""
        src = (
            "COUNT = 0\n"
            "COUNT += 1\n"
            "TYPED: int\n"
            "TYPED = 1\n"
            "_: int = 1\n"
            "_: int = 2\n"
            "_, FIRST = (1, 2)\n"
            "_, SECOND = (3, 4)\n"
            "DATA = {}\n"
            "DATA['a'] = 1\n"
            "DATA['a'] = 2\n"
            "DEFAULT = 0\n"
            "if True:\n"
            "    DEFAULT = 1\n"
            "    COND = 'a'\n"
            "else:\n"
            "    COND = 'b'\n"
            "try:\n"
            "    MAYBE = 1\n"
            "except Exception:\n"
            "    MAYBE = 2\n"
            "for i in range(2):\n"
            "    val = i\n"
            "    val = i + 1\n"
            "class Cfg:\n"
            "    N = 1\n"
            "    N += 2\n"
            "    if True:\n"
            "        OPT = 1\n"
            "    else:\n"
            "        OPT = 2\n"
            "    def method(self):\n"
            "        x = 1\n"
            "        x = 2\n"
            "        if True:\n"
            "            y = 1\n"
            "            y = 2\n"
            "        return x\n"
        )
        self.assertEqual([], find_duplicate_definitions(src, "ok_assigns.py"))


if __name__ == "__main__":
    unittest.main()
