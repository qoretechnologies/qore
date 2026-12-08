"""Select the Qore executable that a Python test starts, the way run_tests.sh selects it (qore#8820).

A Python test that starts the bare command `qore` runs whatever Qore is first on PATH, which can be an installed one
rather than the build under test.  A test loads this file by its path (it runs with `python3 -I`, which keeps the
test's own directory off sys.path):

    spec = importlib.util.spec_from_file_location("qore_executable", <source root>/examples/test/runner/qore_executable.py)

and starts select_qore() instead, with child_environment() as the child's environment.

The selection:
- QORE_BINARY, when set, is the explicit choice (run_tests.sh exports it to the tests), and else QORE_TEST_BUILD_DIR,
  the build that the CMake tests use (its qore): when there is no executable file at that path, select_qore() raises
  QoreExecutableError, which names the path, and never falls back to another Qore;
- otherwise the build of the source tree: `build/` first, then the other directories at the top of the source tree in
  name order, the first one that is a configured build (CMakeCache.txt) with both the qore executable and libqore;
- otherwise there is no build to test, and select_qore() raises unittest.SkipTest.
PATH is never searched.

examples/test/runner/test_python_qore_selection.py checks the selection and the tests that use it.
"""
import os
from pathlib import Path
import unittest

SOURCE_ROOT = Path(__file__).resolve().parents[3]
LIBRARIES = ("libqore.so", "libqore.dylib")


class QoreExecutableError(RuntimeError):
    """The explicitly selected Qore executable (QORE_BINARY) is not there."""


def _is_executable(path):
    return path.is_file() and os.access(path, os.X_OK)


def _build_executable(directory):
    """Returns the qore executable of a complete build directory, or None."""
    qore = directory / "qore"
    if not (directory / "CMakeCache.txt").is_file() or not _is_executable(qore):
        return None
    if not any((directory / name).is_file() for name in LIBRARIES):
        return None
    return qore


def select_qore(source_root=None, environ=None):
    """Returns the path (a string) of the Qore executable to start."""
    environ = os.environ if environ is None else environ
    root = Path(source_root) if source_root is not None else SOURCE_ROOT
    for variable, name in (("QORE_BINARY", None), ("QORE_TEST_BUILD_DIR", "qore")):
        if not (explicit := environ.get(variable)):
            continue
        path = Path(explicit) / name if name else Path(explicit)
        if not path.is_absolute():
            path = Path.cwd() / path
        if not _is_executable(path):
            raise QoreExecutableError(f"{variable}={explicit}: there is no executable Qore at {path}; build it, or "
                                      f"set {variable} to a complete build")
        return str(path)
    candidates = [root / "build"]
    try:
        candidates += sorted(entry for entry in root.iterdir() if entry.is_dir() and entry.name != "build")
    except OSError:
        pass
    for directory in candidates:
        if qore := _build_executable(directory):
            return str(qore)
    raise unittest.SkipTest(f"no Qore build in {root}: set QORE_BINARY to the qore of a build, or build the source "
                            "tree (the Qore on PATH is never used)")


def child_environment(qore, environ=None):
    """Returns the environment for a child running the given Qore: the library next to it, when there is one, is
    found first."""
    environ = dict(os.environ if environ is None else environ)
    directory = Path(qore).parent
    if any((directory / name).is_file() for name in LIBRARIES):
        for variable in ("LD_LIBRARY_PATH", "DYLD_LIBRARY_PATH"):
            environ[variable] = os.pathsep.join(filter(None, (str(directory), environ.get(variable))))
    return environ
