#!/usr/bin/env python3
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
"""Verify that a user module that requires an optional binary module is built only with that module.

Some bundled binary modules are built only when their libraries are found: mongodb (libmongoc) is added by
CMakeLists.txt only in an if() block, and ocr (tesseract, leptonica) returns from its own CMakeLists.txt when they are
missing.  A qlib user module that requires such a module (with %requires, not %try-module) cannot be compiled to its
AOT qmod, documented or loaded without it, so its qore_user_module() call must be in a block with the same condition
(if (TARGET <module>) for a module whose own CMakeLists.txt can return() without it); otherwise a build without the library fails (MongoDbDataProvider without libmongoc: the
Homebrew build of qoretechnologies/homebrew-qore).  The same applies to a user module that requires such a user
module.
"""

from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[3]

IF = re.compile(r"^\s*if\s*\((?P<cond>.*)\)\s*$", re.IGNORECASE)
ELSEIF = re.compile(r"^\s*elseif\s*\((?P<cond>.*)\)\s*$", re.IGNORECASE)
ELSE = re.compile(r"^\s*else\s*\(.*\)\s*$", re.IGNORECASE)
ENDIF = re.compile(r"^\s*endif\s*\(.*\)\s*$", re.IGNORECASE)
ADD_MODULE = re.compile(r"^\s*add_subdirectory\s*\(\s*modules/(?P<name>[A-Za-z0-9_]+)\s*\)", re.IGNORECASE)
USER_MODULE = re.compile(r'^\s*qore_user_module\s*\(\s*"qlib/(?P<path>[^"]+)"', re.IGNORECASE)
REQUIRES = re.compile(r"^\s*%requires(?:\([a-z]+\))?\s+(?P<name>[A-Za-z0-9_]+)\s*(?:$|[<>=!#])", re.MULTILINE)
RETURN = re.compile(r"^\s*return\s*\(\s*\)", re.IGNORECASE | re.MULTILINE)


def norm(cond):
    """Returns a condition with its spaces removed, so that 'TARGET  ocr' and 'TARGET ocr' are the same."""
    return re.sub(r"\s+", " ", cond.strip())


def scan(cmake_text):
    """Returns the conditions of the add_subdirectory(modules/<m>) and qore_user_module() calls of a CMakeLists.txt.

    @return (binary, user): binary maps a module name to the conditions of the if() blocks its add_subdirectory() is
    in; user maps a qlib path (as given to qore_user_module()) to the conditions of its call.  The condition of an
    else() or elseif() branch is not that of its if(): it is recorded as 'NOT(<cond>)' so that it never matches.
    """
    stack = []
    binary = {}
    user = {}
    for raw in cmake_text.splitlines():
        line = raw.split("#", 1)[0]
        m = IF.match(line)
        if m:
            stack.append(norm(m.group("cond")))
            continue
        if ELSEIF.match(line) or ELSE.match(line):
            if stack:
                stack[-1] = "NOT(%s)" % stack[-1]
            continue
        if ENDIF.match(line):
            if stack:
                stack.pop()
            continue
        m = ADD_MODULE.match(line)
        if m:
            binary[m.group("name")] = list(stack)
            continue
        m = USER_MODULE.match(line)
        if m:
            user[m.group("path")] = list(stack)
    return binary, user


def module_requires(root, path):
    """Returns the names that a qlib module (a .qm file or a directory of .qm and .qc files) requires."""
    p = root / "qlib" / path
    files = [p] if p.is_file() else sorted(list(p.glob("*.qm")) + list(p.glob("*.qc")))
    names = set()
    for f in files:
        names.update(REQUIRES.findall(f.read_text(errors="replace")))
    return names


def module_name(path):
    """Returns the module name of a qlib path: qlib/Foo.qm and qlib/Foo give Foo."""
    return Path(path).name.removesuffix(".qm")


def check(root, cmake_text, optional_in_module):
    """Returns the problems: user modules that require an optional module but are not built only with it.

    @param optional_in_module the binary modules that their own CMakeLists.txt may leave out (with return()); a user
    module that requires one must be registered in an if (TARGET <module>) block: the condition of the
    add_subdirectory() block does not guarantee the module, as its own checks can still leave it out
    """
    binary, user = scan(cmake_text)
    # the conditions under which each optional module is built: a module may need any of them
    guards = {}
    for name, conds in binary.items():
        if name in optional_in_module:
            guards[name] = {"TARGET %s" % name}
        elif conds:
            guards[name] = set(conds)
    reqs = {module_name(path): module_requires(root, path) for path in user}
    conds_of = {module_name(path): set(conds) for path, conds in user.items()}
    # a user module that requires a guarded module is itself built only under the conditions of its own call, and
    # a user module that requires it needs one of them too (to a fixed point); one that has none can never be
    # satisfied, so that its dependents are reported with it
    changed = True
    while changed:
        changed = False
        for name in reqs:
            if name not in guards and any(dep in guards for dep in reqs[name] if dep != name):
                guards[name] = conds_of[name] or {"<a condition that the module is not built under>"}
                changed = True
    problems = []
    for name in sorted(reqs):
        for dep in sorted(reqs[name]):
            if dep == name or dep not in guards:
                continue
            if not (guards[dep] & conds_of[name]):
                problems.append("qlib module %s requires %s, which is built only if (%s), but its "
                                "qore_user_module() call is not in such a block" % (name, dep,
                                                                                    " or ".join(sorted(guards[dep]))))
    return problems


def optional_in_module(root):
    """Returns the bundled binary modules whose own CMakeLists.txt can leave the module out with return()."""
    out = set()
    for f in (root / "modules").glob("*/CMakeLists.txt"):
        if RETURN.search(f.read_text(errors="replace")):
            out.add(f.parent.name)
    return out


class OptionalBinaryModuleUsersTest(unittest.TestCase):
    def test_tree(self):
        """The user modules of this tree that require an optional binary module are built only with it."""
        text = (ROOT / "CMakeLists.txt").read_text()
        binary, _ = scan(text)
        # the optional module that motivated this test is still found as optional
        self.assertEqual(["MONGOC_FOUND"], binary.get("mongodb"))
        self.assertEqual([], check(ROOT, text, optional_in_module(ROOT)))

    def fixture(self, tmp, cmake, qlib):
        for name, src in qlib.items():
            f = Path(tmp) / "qlib" / name
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(src)
        return check(Path(tmp), cmake, {"ocr"})

    def test_unguarded_user_module_is_reported(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            problems = self.fixture(tmp, "if (MONGOC_FOUND)\n    add_subdirectory(modules/mongodb)\nendif()\n"
                                    'qore_user_module("qlib/MongoDbDataProvider" "logo.svg")\n',
                                    {"MongoDbDataProvider/MongoDbDataProvider.qm": "%requires mongodb\n"})
        self.assertEqual(1, len(problems))
        self.assertIn("MongoDbDataProvider requires mongodb", problems[0])

    def test_guarded_user_module_is_accepted(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            problems = self.fixture(tmp, "if (MONGOC_FOUND)\n    add_subdirectory(modules/mongodb)\nendif()\n"
                                    "if (MONGOC_FOUND)\n"
                                    '    qore_user_module("qlib/MongoDbDataProvider" "logo.svg")\nendif()\n',
                                    {"MongoDbDataProvider/MongoDbDataProvider.qm":
                                     "%requires(reexport) DataProvider\n%requires mongodb\n"})
        self.assertEqual([], problems)

    def test_else_branch_is_not_the_guard(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            problems = self.fixture(tmp, "if (MONGOC_FOUND)\n    add_subdirectory(modules/mongodb)\nendif()\n"
                                    "if (MONGOC_FOUND)\nelse()\n"
                                    '    qore_user_module("qlib/MongoDbDataProvider" "logo.svg")\nendif()\n',
                                    {"MongoDbDataProvider/MongoDbDataProvider.qm": "%requires mongodb\n"})
        self.assertEqual(1, len(problems))

    def test_try_module_is_not_a_requirement(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            problems = self.fixture(tmp, "if (MONGOC_FOUND)\n    add_subdirectory(modules/mongodb)\nendif()\n"
                                    'qore_user_module("qlib/Uses.qm")\n',
                                    {"Uses.qm": "%try-module mongodb\n%define NoMongo\n%endtry\n"})
        self.assertEqual([], problems)

    def test_module_that_returns_needs_a_target_guard(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            cmake = 'add_subdirectory(modules/ocr)\nqore_user_module("qlib/OcrUser.qm")\n'
            self.assertEqual(1, len(self.fixture(tmp, cmake, {"OcrUser.qm": "%requires ocr\n"})))
            cmake = 'add_subdirectory(modules/ocr)\nif (TARGET ocr)\n    qore_user_module("qlib/OcrUser.qm")\nendif()\n'
            self.assertEqual([], self.fixture(tmp, cmake, {"OcrUser.qm": "%requires ocr\n"}))

    def test_module_that_returns_needs_a_target_guard_also_when_its_directory_is_guarded(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            # the condition of the add_subdirectory() block is true while the module's own checks can leave it out
            cmake = ("if (OCR_LIBS_FOUND)\n    add_subdirectory(modules/ocr)\nendif()\n"
                     'if (OCR_LIBS_FOUND)\n    qore_user_module("qlib/OcrUser.qm")\nendif()\n')
            problems = self.fixture(tmp, cmake, {"OcrUser.qm": "%requires ocr\n"})
            self.assertEqual(1, len(problems))
            self.assertIn("built only if (TARGET ocr)", problems[0])
            cmake = ("if (OCR_LIBS_FOUND)\n    add_subdirectory(modules/ocr)\nendif()\n"
                     'if (TARGET ocr)\n    qore_user_module("qlib/OcrUser.qm")\nendif()\n')
            self.assertEqual([], self.fixture(tmp, cmake, {"OcrUser.qm": "%requires ocr\n"}))

    def test_requirement_is_transitive(self):
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            cmake = ("if (MONGOC_FOUND)\n    add_subdirectory(modules/mongodb)\n"
                     '    qore_user_module("qlib/MongoDbDataProvider")\nendif()\n'
                     'qore_user_module("qlib/MongoUser.qm")\n')
            problems = self.fixture(tmp, cmake, {"MongoDbDataProvider/MongoDbDataProvider.qm": "%requires mongodb\n",
                                                 "MongoUser.qm": "%requires MongoDbDataProvider >= 1.0\n"})
        self.assertEqual(1, len(problems))
        self.assertIn("MongoUser requires MongoDbDataProvider", problems[0])


if __name__ == "__main__":
    unittest.main()
