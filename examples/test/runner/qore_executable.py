"""Select the Qore (and sibling build-tool) executables that tests start (qore#8698, qore#8820).

A test that starts the bare command `qore` runs whatever Qore is first on PATH, which can be an installed one
rather than the build under test.  A Python test loads this file by its path (it runs with `python3 -I`, which keeps
the test's own directory off sys.path):

    spec = importlib.util.spec_from_file_location("qore_executable", <source root>/examples/test/runner/qore_executable.py)

and starts select_qore() instead, with child_environment() as the child's environment.  Multi-tool tests call
select_build_tools() so every required tool comes from one build.  Shell integration scripts invoke this file
directly (`python3 -I examples/test/runner/qore_executable.py [--source-root DIR]`), and
examples/test/cmake/build_tools.py delegates here so runner tests, CMake tests, and integration scripts share one
implementation and one selection rule.

The unified selection rule:
- QORE_TEST_BUILD_DIR, when present in the environment, wins over per-tool variables (qore#8698) so a test never
  mixes a build's tool with an installed Qore: an empty value or any missing/non-executable tool in that directory
  raises QoreExecutableError (which subclasses AssertionError) and never falls back;
- Otherwise an explicit per-tool path variable (e.g. QORE_BINARY or QORE_QCC_EXECUTABLE), when present in the
  environment, selects that tool (when multiple per-tool variables are set to different directories, each explicit
  variable is honored as given; if only a subset of tools has an explicit variable set, any remaining companion tool
  is looked up in that tool's directory and raises unittest.SkipTest if absent): an empty value, a bare command name
  without a directory component, or a non-executable/missing explicit path raises QoreExecutableError and never falls
  back;
- Otherwise the build of the source tree: `build/` first, then the other directories at the top of the source tree in
  name order, the first complete build (CMakeCache.txt, libqore, and every requested tool executable); a build that
  lacks any requested tool is skipped as a whole;
- Otherwise there is no build to test, and select_build_tools() raises unittest.SkipTest.
PATH is never searched.

examples/test/runner/test_python_qore_selection.py and examples/test/cmake/test_build_tool_selection.py check the
selection and the tests/scripts that use it.
"""
import os
from pathlib import Path
import sys
import unittest

SOURCE_ROOT = Path(__file__).resolve().parents[3]
LIBRARIES = ("libqore.so", "libqore.dylib")


class QoreExecutableError(AssertionError):
    """The explicitly selected executable (QORE_TEST_BUILD_DIR / QORE_BINARY / tool variable) is invalid or missing."""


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


def _build_executables(directory, names):
    """Returns {name: Path} if directory is a complete build containing every requested tool, else None."""
    if not (directory / "CMakeCache.txt").is_file() or _find_library(directory) is None:
        return None
    found = {}
    for name in names:
        exe = directory / _exe_name(name)
        if not _is_executable(exe):
            return None
        found[name] = exe
    return found


def select_build_tools(tools, source_root=None, environ=None):
    """Selects a set of build tools together from one build so a test never mixes builds.

    `tools` is a non-empty sequence of `(name, path_variable)` pairs (where `path_variable` may be None).
    Returns a dict `{name: Path}`.
    """
    if not tools:
        raise ValueError("tools must not be empty")
    environ = os.environ if environ is None else environ
    root = Path(source_root) if source_root is not None else SOURCE_ROOT

    # 1. QORE_TEST_BUILD_DIR wins over per-tool variables (qore#8698)
    if "QORE_TEST_BUILD_DIR" in environ:
        explicit = environ["QORE_TEST_BUILD_DIR"]
        if not explicit:
            raise QoreExecutableError("QORE_TEST_BUILD_DIR is empty; set it to a build directory")
        directory = Path(explicit)
        if not directory.is_absolute():
            directory = Path.cwd() / directory
        selected = {}
        for name, _ in tools:
            path = directory / _exe_name(name)
            if not _is_executable(path):
                raise QoreExecutableError(f"QORE_TEST_BUILD_DIR={explicit}: there is no executable {name} at {path}; "
                                          "build it, or set QORE_TEST_BUILD_DIR to a complete build")
            selected[name] = path
        return selected

    # 2. Explicit per-tool path variables (if any is set, all requested tools come from explicit paths / same dir)
    explicit_tools = [(name, var) for name, var in tools if var and var in environ]
    if explicit_tools:
        selected = {}
        inferred_dir = None
        for name, var in explicit_tools:
            explicit = environ[var]
            if not explicit:
                raise QoreExecutableError(f"{var} is empty; set it to a path to the build's {name}")
            if not os.path.dirname(explicit):
                raise QoreExecutableError(f"{var} must specify a path to the build's {name}: {explicit}")
            path = Path(explicit)
            if not path.is_absolute():
                path = Path.cwd() / path
            if not _is_executable(path):
                raise QoreExecutableError(f"{var}={explicit}: there is no executable {name} at {path}; "
                                          f"build it, or set {var} to a complete build")
            selected[name] = path
            if inferred_dir is None:
                inferred_dir = path.parent
        for name, _ in tools:
            if name in selected:
                continue
            path = inferred_dir / _exe_name(name)
            if not _is_executable(path):
                raise unittest.SkipTest(f"there is no executable {name} at {path} next to the selected tool; "
                                        "build it, or set QORE_TEST_BUILD_DIR to a complete build")
            selected[name] = path
        return selected

    # 3. Complete build of the source tree: build/ first, then other top-level dirs in name order
    names = [name for name, _ in tools]
    candidates = [root / "build"]
    try:
        candidates += sorted(entry for entry in root.iterdir() if entry.is_dir() and entry.name != "build")
    except OSError:
        pass
    for directory in candidates:
        if found := _build_executables(directory, names):
            return found

    first_name, first_var = tools[0]
    hint = first_var or "QORE_TEST_BUILD_DIR"
    raise unittest.SkipTest(
        f"no complete Qore build in {root} (expected {root / 'build' / _exe_name(first_name)}): "
        f"set QORE_TEST_BUILD_DIR or {hint} to a build, or build the source tree "
        f"(the {first_name} on PATH is never used)"
    )


def select_build_tool(name, path_variable=None, source_root=None, environ=None):
    """Returns the Path of the selected build tool executable."""
    return select_build_tools(((name, path_variable),), source_root=source_root, environ=environ)[name]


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
