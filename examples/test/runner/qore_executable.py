"""Select the Qore (or sibling build-tool) executable that a test starts, matching run_tests.sh (qore#8820).

A test that starts the bare command `qore` runs whatever Qore is first on PATH, which can be an installed one
rather than the build under test.  A Python test loads this file by its path (it runs with `python3 -I`, which keeps
the test's own directory off sys.path):

    spec = importlib.util.spec_from_file_location("qore_executable", <source root>/examples/test/runner/qore_executable.py)

and starts select_qore() instead, with child_environment() as the child's environment.  Shell integration scripts
invoke this file directly (`python3 -I examples/test/runner/qore_executable.py [--source-root DIR]`), and
examples/test/cmake/build_tools.py delegates to select_build_tool() so all test suites share one rule and one
implementation.

The unified selection rule:
- An explicit tool path variable (e.g. QORE_BINARY, which run_tests.sh exports to the tests, or QORE_QCC_EXECUTABLE),
  when present in the environment, is checked first: an empty value, a bare command name without a directory component,
  or a non-executable/missing path raises QoreExecutableError (which subclasses AssertionError) and never falls back;
- Otherwise QORE_TEST_BUILD_DIR, when present in the environment, is checked next: an empty value or a missing/non-
  executable tool in that directory raises QoreExecutableError and never falls back;
- Otherwise the build of the source tree: `build/` first, then the other directories at the top of the source tree in
  name order, the first one that is a configured, complete, non-stale build (CMakeCache.txt, libqore, executable tool,
  and tool mtime >= libqore mtime);
- Otherwise there is no build to test, and select_build_tool() raises unittest.SkipTest.
PATH is never searched.

examples/test/runner/test_python_qore_selection.py checks the selection and the tests/scripts that use it.
"""
import os
from pathlib import Path
import sys
import unittest

SOURCE_ROOT = Path(__file__).resolve().parents[3]
LIBRARIES = ("libqore.so", "libqore.dylib")


class QoreExecutableError(AssertionError):
    """The explicitly selected executable (QORE_BINARY / QORE_TEST_BUILD_DIR / tool variable) is invalid or missing."""


def _exe_name(name):
    return name + ".exe" if os.name == "nt" else name


def _is_executable(path):
    return path.is_file() and os.access(path, os.X_OK)


def _find_library(directory):
    for name in LIBRARIES:
        candidate = directory / name
        if candidate.is_file():
            return candidate
    return None


def _build_executable(directory, name="qore"):
    """Returns the executable of a complete, non-stale build directory, or None."""
    exe = directory / _exe_name(name)
    if not (directory / "CMakeCache.txt").is_file() or not _is_executable(exe):
        return None
    library = _find_library(directory)
    if library is None:
        return None
    try:
        if exe.stat().st_mtime_ns < library.stat().st_mtime_ns:
            return None
    except OSError:
        return None
    return exe


def select_build_tool(name, path_variable=None, source_root=None, environ=None):
    """Returns the Path of the selected build tool executable."""
    environ = os.environ if environ is None else environ
    root = Path(source_root) if source_root is not None else SOURCE_ROOT
    exe_name = _exe_name(name)

    if path_variable and path_variable in environ:
        explicit = environ[path_variable]
        if not explicit:
            raise QoreExecutableError(f"{path_variable} is empty; set it to a path to the build's {name}")
        if not os.path.dirname(explicit):
            raise QoreExecutableError(f"{path_variable} must specify a path to the build's {name}: {explicit}")
        path = Path(explicit)
        if not path.is_absolute():
            path = Path.cwd() / path
        if not _is_executable(path):
            raise QoreExecutableError(f"{path_variable}={explicit}: there is no executable {name} at {path}; "
                                      f"build it, or set {path_variable} to a complete build")
        return path

    if "QORE_TEST_BUILD_DIR" in environ:
        explicit = environ["QORE_TEST_BUILD_DIR"]
        if not explicit:
            raise QoreExecutableError(f"QORE_TEST_BUILD_DIR is empty; set it to a build directory containing {name}")
        path = Path(explicit) / exe_name
        if not path.is_absolute():
            path = Path.cwd() / path
        if not _is_executable(path):
            raise QoreExecutableError(f"QORE_TEST_BUILD_DIR={explicit}: there is no executable {name} at {path}; "
                                      "build it, or set QORE_TEST_BUILD_DIR to a complete build")
        return path

    candidates = [root / "build"]
    try:
        candidates += sorted(entry for entry in root.iterdir() if entry.is_dir() and entry.name != "build")
    except OSError:
        pass
    for directory in candidates:
        if exe := _build_executable(directory, name):
            return exe

    hint = path_variable or "QORE_TEST_BUILD_DIR"
    raise unittest.SkipTest(
        f"no complete, up-to-date Qore build in {root} (expected {root / 'build' / exe_name}): "
        f"set {hint} or QORE_TEST_BUILD_DIR to a build, or build the source tree (the {name} on PATH is never used)"
    )


def select_qore(source_root=None, environ=None):
    """Returns the path (a string) of the Qore executable to start."""
    return str(select_build_tool("qore", path_variable="QORE_BINARY", source_root=source_root, environ=environ))


def child_environment(qore, environ=None):
    """Returns the environment for a child running the given Qore: the library next to it, when there is one, is
    found first."""
    environ = dict(os.environ if environ is None else environ)
    directory = Path(qore).parent
    if _find_library(directory) is not None:
        for variable in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
            environ[variable] = os.pathsep.join(filter(None, (str(directory), environ.get(variable))))
    return environ


def main(argv=None):
    args = sys.argv[1:] if argv is None else argv
    source_root = None
    if len(args) == 2 and args[0] == "--source-root":
        source_root = args[1]
    elif args:
        print("usage: qore_executable.py [--source-root DIR]", file=sys.stderr)
        return 2
    try:
        print(select_qore(source_root=source_root))
        return 0
    except (QoreExecutableError, unittest.SkipTest) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
