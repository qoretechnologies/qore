"""Locate executables under test in the selected Qore build tree.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
import os
from pathlib import Path
import unittest


def build_tool(root, name, path_variable=None):
    """An explicitly requested tool is mandatory; an unbuilt default checkout can skip."""
    selected = os.environ.get("QORE_TEST_BUILD_DIR")
    override = os.environ.get(path_variable) if path_variable and selected is None else None
    if override:
        # A bare command would again delegate executable selection to PATH.
        if not os.path.dirname(override):
            raise AssertionError(f"{path_variable} must specify a path to the build's {name}: {override}")
        path = Path(override).absolute()
    else:
        if selected == "":
            raise AssertionError("QORE_TEST_BUILD_DIR is empty")
        directory = Path(selected).resolve() if selected is not None else root / "build"
        path = directory / (name + ".exe" if os.name == "nt" else name)
    if path.is_file() and os.access(path, os.X_OK):
        return path
    message = f"No executable {path}; build {name} or set QORE_TEST_BUILD_DIR"
    if selected is not None or override:
        raise AssertionError(message)
    raise unittest.SkipTest(message)
