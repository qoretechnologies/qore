#!/usr/bin/env python3
"""The module path directives of the tests name directories that exist.

A test loads the modules of the tree it tests by prepending the repository's qlib directory to its module path:

    %prepend-module-path "${SCRIPT_DIR}/../../qlib"

(the path relative to the test's own directory).  Qore adds a directory that does not exist to the module path
without an error, so a test that copied the directive of a test in another directory, one level more or less deep,
silently loads QUnit, Util and every module it requires from the installed Qore or QORE_MODULE_DIR instead
(qore#7911).  run_tests.sh puts qlib in QORE_MODULE_DIR, which hides that in CI, but a test run directly then tests
other modules than the tree's.

These tests fail when a %prepend-module-path or %append-module-path directive in a test or in a file of the tests
(*.qtest and the Qore sources under examples/test and modules/*/test) names a directory that does not exist relative
to the file, names a directory called qlib other than the repository's (examples/test/qlib holds the modules' tests),
or uses a variable other than ${SCRIPT_DIR}, whose value the check cannot know.  A directive may name any directory
that exists (a test's own module directory, for example), not only qlib.  The text of a directive
that a test writes into a file of its own (in a string, with escaped quotes or a @NAME@ placeholder that the test
replaces) is not a directive of the file and is not checked.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]

#: the files with Qore code: tests, scripts, modules, classes and include files
SUFFIXES = (".qtest", ".q", ".qr", ".qm", ".qc", ".qi", ".ql", ".qclass", ".qconst", ".qfd", ".qsd", ".qsm", ".qwf")
#: a module path directive: at the start of a line, as the scanner accepts it (lib/scanner.lpp)
DIRECTIVE = re.compile(r"^%(?P<name>prepend-module-path|append-module-path)[ \t]+(?P<arg>[^\n\r]*)$", re.MULTILINE)
#: a variable reference: ${NAME} or the legacy $NAME
VARIABLE = re.compile(r"\$\{(?P<braced>[^}]*)\}|\$(?P<bare>[A-Za-z_][A-Za-z0-9_]*)")
#: a directive in a string that a test writes into another file: an escaped quote or other escape, or a placeholder
TEMPLATE = re.compile(r"\\|@[A-Za-z_][A-Za-z0-9_]*@")


def source_files():
    """The Qore files of the tests: under examples/test and modules/*/test"""
    roots = [ROOT / "examples/test"] + sorted((ROOT / "modules").glob("*/test"))
    files = []
    for directory in roots:
        files += sorted(path for path in directory.rglob("*") if path.suffix in SUFFIXES and path.is_file())
    return files


def check_file(path, qlib=ROOT / "qlib"):
    """Returns the directives of a file that it checked and a list of errors in them

    A directive that names a directory called qlib must name the repository's, given in qlib.
    """
    checked = []
    errors = []
    text = path.read_text(errors="replace")
    for match in DIRECTIVE.finditer(text):
        arg = match.group("arg").strip()
        if TEMPLATE.search(arg):
            continue
        where = "%s:%d" % (path, text.count("\n", 0, match.start()) + 1)
        if len(arg) >= 2 and arg[0] == '"' and arg[-1] == '"':
            arg = arg[1:-1]
        if not arg or '"' in arg:
            errors.append("%s: %%%s has a malformed path: %r" % (where, match.group("name"), match.group("arg")))
            continue
        unsupported = sorted({v.group("braced") if v.group("braced") is not None else v.group("bare")
                              for v in VARIABLE.finditer(arg)} - {"SCRIPT_DIR"})
        if unsupported:
            errors.append("%s: %%%s uses a variable other than ${SCRIPT_DIR}, which this check cannot resolve: %s"
                          % (where, match.group("name"), ", ".join(unsupported)))
            continue
        expanded = arg.replace("${SCRIPT_DIR}", str(path.parent))
        target = Path(expanded)
        if not target.is_absolute():
            target = path.parent / target
        checked.append((where, arg, target))
        if not target.is_dir():
            errors.append("%s: %%%s names a directory that does not exist: %s"
                          % (where, match.group("name"), match.group("arg").strip()))
        elif target.name == "qlib" and target.resolve() != qlib.resolve():
            # examples/test/qlib holds the tests of the modules: one level too few reaches it instead of qlib
            errors.append("%s: %%%s names a qlib directory other than the repository's (%s): %s"
                          % (where, match.group("name"), qlib, match.group("arg").strip()))
    return checked, errors


class ModulePathDirectiveTest(unittest.TestCase):
    def test_directories_exist(self):
        errors = []
        count = 0
        for path in source_files():
            checked, found = check_file(path)
            count += len(checked)
            errors += [error.replace(str(ROOT) + "/", "") for error in found]
        # the check reads the tests' directives: thousands of tests prepend qlib
        self.assertGreater(count, 3000)
        if errors:
            self.fail("%d module path directive(s) name a directory that does not exist, another qlib or cannot be "
                      "checked:\n%s" % (len(errors), "\n".join(errors)))

    def test_check_finds_bad_paths(self):
        with tempfile.TemporaryDirectory(prefix="qore-module-path-directives-") as directory:
            base = Path(directory)
            (base / "qlib").mkdir()
            (base / "a/b/mods").mkdir(parents=True)
            (base / "a/qlib").mkdir()
            test = base / "a/b/case.qtest"
            cases = {
                '%prepend-module-path "${SCRIPT_DIR}/../../qlib"': (1, 0),
                '%prepend-module-path "${SCRIPT_DIR}/../../qlib" ': (1, 0),
                '%prepend-module-path ${SCRIPT_DIR}/../../qlib': (1, 0),
                '%append-module-path "${SCRIPT_DIR}/mods"': (1, 0),
                '%append-module-path mods': (1, 0),
                '%append-module-path .': (1, 0),
                '%prepend-module-path "' + str(base / "qlib") + '"': (1, 0),
                # one level too deep or too shallow, a missing directory, and a file that is not a directory
                '%prepend-module-path "${SCRIPT_DIR}/../../../qlib"': (1, 1),
                '%prepend-module-path "${SCRIPT_DIR}/qlib"': (1, 1),
                '%append-module-path "${SCRIPT_DIR}/missing"': (1, 1),
                '%append-module-path ../../../qlib': (1, 1),
                '%prepend-module-path "${SCRIPT_DIR}/case.qtest"': (1, 1),
                # a qlib directory that exists but is not the repository's
                '%prepend-module-path "${SCRIPT_DIR}/../qlib"': (1, 1),
                # each directive is checked
                '%prepend-module-path "${SCRIPT_DIR}/../../qlib"\n%prepend-module-path "${SCRIPT_DIR}/x"': (2, 1),
                # variables other than ${SCRIPT_DIR} cannot be resolved
                '%prepend-module-path "${HOME}/qlib"': (0, 1),
                '%append-module-path $OMQ_DIR/qlib': (0, 1),
                '%prepend-module-path "${SCRIPT_DIR}/${QORE_VERSION}"': (0, 1),
                # malformed paths
                '%prepend-module-path ""': (0, 1),
                '%prepend-module-path "a"b"': (0, 1),
                # the text of a directive that the test writes into another file, and other text that is not one
                '    s = "%prepend-module-path \\"${SCRIPT_DIR}/nowhere\\"\\n"': (0, 0),
                '%prepend-module-path \\"${SCRIPT_DIR}/nowhere\\"': (0, 0),
                '%append-module-path @DIR@': (0, 0),
                '%%prepend-module-path "%s"': (0, 0),
                ' %prepend-module-path "${SCRIPT_DIR}/nowhere"': (0, 0),
                '# %prepend-module-path "${SCRIPT_DIR}/nowhere"': (0, 0),
            }
            for text, (checked, errors) in cases.items():
                with self.subTest(text=text):
                    test.write_text("#!/usr/bin/env qore\n%modern\n" + text + "\n")
                    found, found_errors = check_file(test, base / "qlib")
                    self.assertEqual(checked, len(found), found)
                    self.assertEqual(errors, len(found_errors), found_errors)


if __name__ == "__main__":
    unittest.main()
