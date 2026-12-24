#!/usr/bin/env python3
"""Prints the build targets that the given tests need: qore and the module targets of the modules they require.

usage: perf-build-targets.py [--optional] <test>...

build-perf.sh builds only these for the performance tests (run_tests.sh -P), instead of the whole tree with every
user module's qmod (most of the 997 s of the job in pipeline 63444).  A test's modules are those of its %requires and
%try-module lines, and, for a test module required by path (ex: ../../TestCertificates.qm) or an included file,
those of its own lines, recursively.  A module of qlib/ has the target <module>-qmod, whose dependencies build the
qmods of the modules it requires and the binary modules; a binary module of modules/ has its own target; a module
of neither (ex: xml, from the image) has none.  The default list contains qore and the required in-tree targets.
--optional prints only targets reached exclusively through %try-module. CMake checks the lists after declaring
the targets, so disabled optional modules can be reported and skipped.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import argparse


ROOT = Path(__file__).resolve().parents[3]
# "%requires Util", "%requires(reexport) Mime", "%requires Util >= 1.0", "%try-module process", "%include x.qc"
DIRECTIVE = re.compile(r"(?m)^\s*%(requires|try-module|include)\b(?:\s*\([^)]*\))?\s+(\S+)")


def modules_of(paths, include_optional=True):
    """The module names that the files require, following the files they require by path and include"""
    names = set()
    seen = set()
    todo = [Path(p).resolve() for p in paths]
    while todo:
        path = todo.pop()
        if path in seen or not path.is_file():
            continue
        seen.add(path)
        for kind, arg in DIRECTIVE.findall(path.read_text(errors="replace")):
            if kind == "try-module" and not include_optional:
                continue
            # a variable in the path, as in "${SCRIPT_DIR}/...": a path, not a module name
            if kind == "include" or "/" in arg or arg.endswith((".qm", ".qc", ".ql", ".q")):
                target = (path.parent / arg.replace("${SCRIPT_DIR}/", "")).resolve()
                # a module of qlib/ required by path (ex: ../../../qlib/DataProvider or ../../../qlib/QUnit.qm)
                try:
                    under_qlib = target.relative_to(ROOT / "qlib")
                except ValueError:
                    under_qlib = None
                if under_qlib is not None and kind != "include":
                    names.add(re.sub(r"\.qm$", "", under_qlib.parts[0]))
                else:
                    todo.append(target)
            else:
                names.add(arg)
    return names


def _cpp_api_test_modules():
    """C++ test module targets defined in examples/test/module-cpp-api/CMakeLists.txt"""
    cmake_file = ROOT / "examples" / "test" / "module-cpp-api" / "CMakeLists.txt"
    if not cmake_file.is_file():
        return set()
    return set(re.findall(r"(?m)^\s*add_library\(\s*([A-Za-z0-9_.-]+)\s+MODULE\b",
                          cmake_file.read_text(errors="replace")))


CPP_API_TEST_MODULES = _cpp_api_test_modules()


def target_of(name):
    """The build target of a module, or None if this tree does not build it"""
    if (ROOT / "qlib" / (name + ".qm")).is_file() or (ROOT / "qlib" / name / (name + ".qm")).is_file():
        return name + "-qmod"
    if (ROOT / "modules" / name / "CMakeLists.txt").is_file():
        return name
    if name in CPP_API_TEST_MODULES:
        return name
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--optional", action="store_true")
    parser.add_argument("tests", nargs="+")
    args = parser.parse_args()
    required = modules_of(args.tests, include_optional=False)
    names = modules_of(args.tests) - required if args.optional else required
    targets = [] if args.optional else ["qore"]
    for name in sorted(names):
        target = target_of(name)
        if target:
            targets.append(target)
    print(";".join(targets))


if __name__ == "__main__":
    main()
