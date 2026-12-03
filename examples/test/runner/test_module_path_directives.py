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
(*.qtest and the Qore sources under examples/test and modules/*/test) names a directory that does not exist, names a
directory called qlib other than the repository's (examples/test/qlib holds the modules' tests), or cannot be
resolved: it uses a variable other than ${SCRIPT_DIR} (or ${SCRIPT_DIR} in the unquoted %append-module-path, which
does not expand it), or a relative path, which Qore looks up from the working directory of the process (the unquoted
%append-module-path resolves only a path beginning with ".." against the file's directory).  A script that a test runs
in its own directory is listed in RUN_IN_OWN_DIRECTORY.  A directive may name any directory that exists (a test's own
module directory, for example), not only qlib.  A directive in a file that another one includes (.qc, .qi and the
other include files) is an error: its ${SCRIPT_DIR} is the directory of the including file.  A directive with an
escaped quote, newline or tab or a @NAME@ placeholder is text that a test writes into another file, and is not
checked; any other directive at the start of a line is checked, in a comment, a skipped %ifdef block or a multi-line
string too, which can only add errors.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[3]

#: the files with Qore code: tests, scripts, modules, classes and include files
SUFFIXES = (".qtest", ".q", ".qr", ".qm", ".qc", ".qi", ".ql", ".qclass", ".qconst", ".qfd", ".qsd", ".qsm", ".qwf")
#: the files that are parsed as a Program's main file, whose directory ${SCRIPT_DIR} is: in another file (included, or a
#: part of a separated module), ${SCRIPT_DIR} is the directory of the file that includes it
MAIN_SUFFIXES = (".qtest", ".q", ".qr", ".qm")
#: a module path directive: at the start of a line, as the scanner accepts it (lib/scanner.lpp)
DIRECTIVE = re.compile(r"^%(?P<name>prepend-module-path|append-module-path)[ \t]+(?P<arg>[^\n\r]*)\r?$", re.MULTILINE)
#: a directive in a string that a test writes into another file: an escaped quote, newline or tab, or a placeholder
TEMPLATE = re.compile(r'\\["ntr]|@[A-Za-z_][A-Za-z0-9_]*@')
#: a variable of the legacy unquoted %append-module-path: $NAME (lib/scanner.lpp scanner_process_path())
LEGACY_VARIABLE = re.compile(r"\$[A-Za-z0-9_]+")

#: the scripts that a test runs in their own directory, so that a path relative to the working directory is relative
#: to the script: the reason
RUN_IN_OWN_DIRECTORY = {
    "examples/test/qore/misc/module-loader/recursive-load-dir.qr":
        "recursive-dependency.qtest runs it in its own directory, to load its modules by the process-wide module path",
}


def source_files():
    """The Qore files of the tests: under examples/test and modules/*/test"""
    roots = [ROOT / "examples/test"] + sorted((ROOT / "modules").glob("*/test"))
    files = []
    for directory in roots:
        files += sorted(path for path in directory.rglob("*") if path.suffix in SUFFIXES and path.is_file())
    return files


def expand(arg, script_dir):
    """Expands a quoted or %prepend-module-path path as expand_module_path_macros() does (lib/QoreProgram.cpp)

    Returns the path, or None and the reason when the path cannot be resolved here: a variable other than
    ${SCRIPT_DIR}.
    """
    out = []
    i = 0
    n = len(arg)
    while i < n:
        if arg.startswith("\\$", i) or arg.startswith("$$", i):
            out.append("$")
            i += 2
            continue
        if arg.startswith("${", i):
            j = arg.find("}", i + 2)
            if j < 0:
                return None, "an unterminated ${...}"
            name = arg[i + 2:j]
            if name != "SCRIPT_DIR":
                return None, "the variable ${%s}, which this check cannot resolve (only ${SCRIPT_DIR})" % name
            out.append(str(script_dir))
            i = j + 1
            continue
        out.append(arg[i])
        i += 1
    return "".join(out), None


def resolve(name, arg, script_dir, own_directory):
    """Returns the directories that a directive's argument names, as (path, error) pairs

    A path is None when it cannot be resolved, with the reason in error.
    """
    if name == "prepend-module-path" or arg.startswith('"'):
        # the new-style form: one path, quoted (lib/QoreProgram.cpp applyModulePathDirective())
        if len(arg) >= 2 and arg[0] == '"' and arg[-1] == '"':
            arg = arg[1:-1]
        if not arg or '"' in arg:
            return [(None, "a path that is empty or contains a quote")]
        path, error = expand(arg, script_dir)
        if error:
            return [(None, error)]
        if not Path(path).is_absolute() and not own_directory:
            # the path is looked up from the working directory of the process, not of the file
            return [(None, "a relative path, which is relative to the working directory; use \"${SCRIPT_DIR}/...\"")]
        return [(script_dir / path, None)]
    # the legacy form of %append-module-path: colon-separated paths, $NAME variables, and a path beginning with ".."
    # relative to the script's directory (lib/scanner.lpp scanner_process_path())
    result = []
    for part in arg.split(":"):
        if not part:
            continue
        if "${" in part:
            result.append((None, "${...} in an unquoted path, which is not expanded there; quote the path"))
        elif LEGACY_VARIABLE.search(part):
            variable = LEGACY_VARIABLE.search(part).group()
            result.append((None, "the variable %s, which this check cannot resolve" % variable))
        elif Path(part).is_absolute() or part.startswith("..") or own_directory:
            result.append((script_dir / part, None))
        else:
            result.append((None, "a relative path that does not begin with \"..\", which is relative to the working "
                                 "directory; use \"${SCRIPT_DIR}/...\""))
    return result


def check_file(path, qlib=ROOT / "qlib", own_directory=False):
    """Returns the directories that a file's directives name and a list of errors in them

    A directive that names a directory called qlib must name the repository's, given in qlib.  With own_directory, the
    file runs in its own directory, so that a path relative to the working directory is relative to it.
    """
    checked = []
    errors = []
    text = path.read_text(encoding="utf-8", errors="replace")
    for match in DIRECTIVE.finditer(text):
        arg = match.group("arg").strip()
        if TEMPLATE.search(arg):
            continue
        where = "%s:%d: %%%s %s" % (path, text.count("\n", 0, match.start()) + 1, match.group("name"), arg)
        if path.suffix not in MAIN_SUFFIXES:
            errors.append("%s: a module path directive in a file that another one includes resolves against the "
                          "directory of the including file; put it in the main file" % where)
            continue
        for target, error in resolve(match.group("name"), arg, path.parent, own_directory):
            if error:
                errors.append("%s: %s" % (where, error))
                continue
            checked.append((where, target))
            if not target.is_dir():
                errors.append("%s: names a directory that does not exist" % where)
            elif target.name == "qlib" and target.resolve() != qlib.resolve():
                # examples/test/qlib holds the tests of the modules: one level too few reaches it instead of qlib
                errors.append("%s: names a qlib directory other than the repository's (%s)" % (where, qlib))
    return checked, errors


class ModulePathDirectiveTest(unittest.TestCase):
    def test_directories_exist(self):
        errors = []
        count = 0
        for path in source_files():
            name = str(path.relative_to(ROOT))
            checked, found = check_file(path, own_directory=name in RUN_IN_OWN_DIRECTORY)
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
            (base / "a/b/m$x").mkdir()
            test = base / "a/b/case.qtest"
            cases = {
                '%prepend-module-path "${SCRIPT_DIR}/../../qlib"': (1, 0),
                '%prepend-module-path "${SCRIPT_DIR}/../../qlib" ': (1, 0),
                '%prepend-module-path ${SCRIPT_DIR}/../../qlib': (1, 0),
                '%append-module-path "${SCRIPT_DIR}/mods"': (1, 0),
                '%append-module-path ../b/mods': (1, 0),
                '%append-module-path ../b/mods:../../qlib': (2, 0),
                '%prepend-module-path "' + str(base / "qlib") + '"': (1, 0),
                '%append-module-path ' + str(base / "qlib"): (1, 0),
                # the escapes of a quoted path: $$ and \\$ are a $
                '%prepend-module-path "${SCRIPT_DIR}/m$$x"': (1, 0),
                '%prepend-module-path "${SCRIPT_DIR}/m\\$x"': (1, 0),
                # one level too deep or too shallow, a missing directory, and a file that is not a directory
                '%prepend-module-path "${SCRIPT_DIR}/../../../qlib"': (1, 1),
                '%prepend-module-path "${SCRIPT_DIR}/qlib"': (1, 1),
                '%append-module-path "${SCRIPT_DIR}/missing"': (1, 1),
                '%append-module-path ../../../qlib': (1, 1),
                '%append-module-path ../b/mods:../missing': (2, 1),
                '%prepend-module-path "${SCRIPT_DIR}/case.qtest"': (1, 1),
                # a qlib directory that exists but is not the repository's
                '%prepend-module-path "${SCRIPT_DIR}/../qlib"': (1, 1),
                # each directive is checked
                '%prepend-module-path "${SCRIPT_DIR}/../../qlib"\n%prepend-module-path "${SCRIPT_DIR}/x"': (2, 1),
                # a path relative to the working directory: quoted, or unquoted without a leading ..
                '%prepend-module-path "mods"': (0, 1),
                '%prepend-module-path mods': (0, 1),
                '%append-module-path "mods"': (0, 1),
                '%append-module-path mods': (0, 1),
                '%append-module-path .': (0, 1),
                # ${SCRIPT_DIR} is not expanded in the unquoted %append-module-path
                '%append-module-path ${SCRIPT_DIR}/mods': (0, 1),
                # variables other than ${SCRIPT_DIR} cannot be resolved
                '%prepend-module-path "${HOME}/qlib"': (0, 1),
                '%append-module-path $OMQ_DIR/qlib': (0, 1),
                '%prepend-module-path "${SCRIPT_DIR}/${QORE_VERSION}"': (0, 1),
                '%prepend-module-path "${SCRIPT_DIR}/${UNCLOSED"': (0, 1),
                # a bare $NAME in a quoted path is text
                '%prepend-module-path "${SCRIPT_DIR}/m$x"': (1, 0),
                '%prepend-module-path "${SCRIPT_DIR}/$X"': (1, 1),
                # malformed paths
                '%prepend-module-path ""': (0, 1),
                '%prepend-module-path "a"b"': (0, 1),
                # the text of a directive that the test writes into another file, and other text that is not one
                '    s = "%prepend-module-path \\"${SCRIPT_DIR}/nowhere\\"\\n"': (0, 0),
                '%prepend-module-path \\"${SCRIPT_DIR}/nowhere\\"': (0, 0),
                '%append-module-path xxx\\t++$x;': (0, 0),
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
            # a file that runs in its own directory may name a directory relative to the working directory
            for text, (checked, errors) in {'%append-module-path .': (1, 0), '%prepend-module-path "mods"': (1, 0),
                                            '%append-module-path missing': (1, 1)}.items():
                with self.subTest(text=text, own_directory=True):
                    test.write_text(text + "\n")
                    found, found_errors = check_file(test, base / "qlib", own_directory=True)
                    self.assertEqual(checked, len(found), found)
                    self.assertEqual(errors, len(found_errors), found_errors)
            # a file with CRLF line ends
            test.write_bytes(b'%prepend-module-path "${SCRIPT_DIR}/x"\r\n%prepend-module-path "${SCRIPT_DIR}/mods"\r\n')
            found, found_errors = check_file(test, base / "qlib")
            self.assertEqual(2, len(found), found)
            self.assertEqual(1, len(found_errors), found_errors)
            # a directive in a file that another one includes, whose ${SCRIPT_DIR} is the including file's directory
            for suffix in (".qi", ".qc", ".ql"):
                with self.subTest(suffix=suffix):
                    include = test.with_suffix(suffix)
                    include.write_text('%prepend-module-path "${SCRIPT_DIR}/mods"\n')
                    found, found_errors = check_file(include, base / "qlib")
                    self.assertEqual(([], 1), (found, len(found_errors)), found_errors)

    def test_own_directory_scripts_exist(self):
        # each script that runs in its own directory exists, and has a module path directive
        for name, why in RUN_IN_OWN_DIRECTORY.items():
            with self.subTest(name=name):
                self.assertTrue(DIRECTIVE.search((ROOT / name).read_text()), name)
                # the reason names the test that runs it there, which does
                test = re.match(r"(\S+\.qtest) runs it in its own directory", why)
                self.assertIsNotNone(test, why)
                test = (ROOT / name).parent / test.group(1)
                self.assertIn(Path(name).name, test.read_text(), test)


if __name__ == "__main__":
    unittest.main()
