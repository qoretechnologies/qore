"""Locate executables under test in the selected Qore build tree.

Delegates to examples/test/runner/qore_executable.py so CMake tests, runner tests, and integration
scripts all enforce the same selection rules (qore#8698, qore#8820).

Copyright (C) 2026 Qore Technologies, s.r.o.
"""
import importlib.util
from pathlib import Path

_SPEC = importlib.util.spec_from_file_location(
    "qore_executable",
    Path(__file__).resolve().parents[1] / "runner" / "qore_executable.py",
)
_QORE_EXECUTABLE = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(_QORE_EXECUTABLE)


def build_tool(root, name, path_variable=None):
    """An explicitly requested tool is mandatory; an unbuilt default checkout can skip."""
    return _QORE_EXECUTABLE.select_build_tool(name, path_variable=path_variable, source_root=root)


def build_tools(root, tools):
    """Selects multiple tools together from one build so a test never mixes builds."""
    return _QORE_EXECUTABLE.select_build_tools(tools, source_root=root)
