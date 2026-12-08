#!/usr/bin/env python3
"""The Python tests that start Qore start the Qore under test, never the qore first on PATH (qore#8820).

qore_executable.py selects it: QORE_TEST_BUILD_DIR, else QORE_BINARY, else the build of the source tree, else the test
is skipped; an explicit selection without an executable fails and names its path.  The cases here put a decoy qore
first on PATH, which records that it ran, and check the selection and each test that starts Qore (the HTTPClient
tests and the Qore A2aClient case of the A2A SDK interop test, which runs here against stubs of its SDK packages).
"""
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

RUNNER = Path(__file__).resolve().parent
TEST_ROOT = RUNNER.parent
SPEC = importlib.util.spec_from_file_location("qore_executable", RUNNER / "qore_executable.py")
QORE_EXECUTABLE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(QORE_EXECUTABLE)

HTTP_CLIENT = TEST_ROOT / "qore" / "classes" / "HTTPClient"
ENTRY_POINTS = (
    (HTTP_CLIENT / "test_pre_encoded_request_target.py",
     "test_constructor_preserves_unreserved_and_reserved_characters"),
    (HTTP_CLIENT / "test_tls_error_output.py", "test_trusted_certificate"),
)
A2A_TEST = TEST_ROOT / "qlib" / "A2aServerHandler" / "a2a-integration" / "test_a2a_sdk_interop.py"
A2A_SCRIPT = TEST_ROOT / "qlib" / "A2aServerHandler" / "a2a-integration" / "run_integration_test.sh"
MCP_SCRIPT = TEST_ROOT / "qlib" / "McpServerHandler" / "mcp-integration" / "run_integration_test.sh"
BUILD_TOOLS_PATH = TEST_ROOT / "cmake" / "build_tools.py"
# the modules that test_a2a_sdk_interop.py imports from the A2A SDK and its server
A2A_STUB_MODULES = ("httpx", "uvicorn", "starlette", "starlette.applications", "a2a", "a2a.types", "a2a.server",
                    "a2a.server.request_handlers", "a2a.server.agent_execution",
                    "a2a.server.agent_execution.context", "a2a.server.tasks",
                    "a2a.server.tasks.inmemory_task_store", "a2a.server.routes",
                    "a2a.server.routes.jsonrpc_routes", "a2a.server.routes.agent_card_routes")
STUB = ("def __getattr__(name):\n"
        "    return type(name, (), {'__init__': lambda self, *args, **kwargs: None})\n")
A2A_DRIVER = """import importlib.util, json, sys
sys.path.insert(0, sys.argv[1])
spec = importlib.util.spec_from_file_location("a2a_interop", sys.argv[2])
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
tester = module.InteropTest()
tester.test_qore_client_against_sdk_server("http://127.0.0.1:9")
print("RESULTS " + json.dumps(tester.results))
"""


def recorder(path, log):
    """Writes an executable that records that it ran, then exits with no output."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(f"#!/bin/sh\necho \"$0\" >> '{log}'\nexit 0\n")
    path.chmod(0o755)
    return path


def build(directory, log, qore=True, library=True, cache=True):
    """Makes a fake build directory: its qore records that it ran."""
    directory.mkdir(parents=True, exist_ok=True)
    if cache:
        (directory / "CMakeCache.txt").write_text("")
    if library:
        (directory / "libqore.so").write_text("")
    if qore:
        recorder(directory / "qore", log)
    return directory


def temporary_directory(test):
    directory = tempfile.TemporaryDirectory(prefix="qore-8820-")
    test.addCleanup(directory.cleanup)
    return directory.name


class Fixture:
    def __init__(self, root):
        self.root = Path(root)
        self.log = self.root / "ran.log"
        self.decoy = recorder(self.root / "decoy" / "qore", self.log)

    def ran(self):
        return self.log.read_text().splitlines() if self.log.exists() else []

    def environment(self, **variables):
        environ = {name: value for name, value in os.environ.items()
                   if name not in ("QORE_BINARY", "QORE_TEST_BUILD_DIR", "QORE_TEST_VALGRIND_DIR",
                                   "QORE_QCC_EXECUTABLE", "QORE_QPP_EXECUTABLE")}
        environ["PATH"] = os.pathsep.join((str(self.decoy.parent), environ.get("PATH", "")))
        environ.update(variables)
        return environ


class SelectionTest(unittest.TestCase):
    def setUp(self):
        self.fixture = Fixture(temporary_directory(self))
        self.tree = self.fixture.root / "tree"
        self.tree.mkdir()

    def select(self, **variables):
        return QORE_EXECUTABLE.select_qore(self.tree, self.fixture.environment(**variables))

    def test_explicit_binary_is_used(self):
        build(self.tree / "build", self.fixture.log)
        other = build(self.fixture.root / "other", self.fixture.log)
        self.assertEqual(str(other / "qore"), self.select(QORE_BINARY=str(other / "qore")))

    def test_missing_explicit_binary_fails_with_its_path(self):
        build(self.tree / "build", self.fixture.log)
        missing = self.fixture.root / "incomplete" / "qore"
        with self.assertRaises(QORE_EXECUTABLE.QoreExecutableError) as raised:
            self.select(QORE_BINARY=str(missing))
        self.assertIn(str(missing), str(raised.exception))

    def test_build_dir_comes_before_explicit_binary(self):
        chosen = build(self.fixture.root / "chosen", self.fixture.log)
        test_build = build(self.fixture.root / "test-build", self.fixture.log)
        self.assertEqual(str(test_build / "qore"),
                         self.select(QORE_BINARY=str(chosen / "qore"), QORE_TEST_BUILD_DIR=str(test_build)))

    def test_explicit_build_dir_is_used(self):
        build(self.tree / "build", self.fixture.log)
        chosen = build(self.fixture.root / "chosen", self.fixture.log)
        self.assertEqual(str(chosen / "qore"), self.select(QORE_TEST_BUILD_DIR=str(chosen)))

    def test_incomplete_explicit_build_dir_fails_with_its_path(self):
        build(self.tree / "build", self.fixture.log)
        incomplete = build(self.fixture.root / "incomplete", self.fixture.log, qore=False)
        with self.assertRaises(QORE_EXECUTABLE.QoreExecutableError) as raised:
            self.select(QORE_TEST_BUILD_DIR=str(incomplete))
        self.assertIn(str(incomplete / "qore"), str(raised.exception))

    def test_build_of_the_tree_is_found(self):
        build(self.tree / "build", self.fixture.log, qore=False)
        build(self.tree / "a-unconfigured", self.fixture.log, cache=False)
        build(self.tree / "b-no-library", self.fixture.log, library=False)
        debug = build(self.tree / "build-debug", self.fixture.log)
        build(self.tree / "build-release", self.fixture.log)
        self.assertEqual(str(debug / "qore"), self.select())
        default = build(self.tree / "build", self.fixture.log)
        self.assertEqual(str(default / "qore"), self.select())

    def test_no_build_skips(self):
        with self.assertRaises(unittest.SkipTest) as raised:
            self.select()
        self.assertIn("QORE_BINARY", str(raised.exception))

    def test_empty_explicit_selection_fails(self):
        build(self.tree / "build", self.fixture.log)
        for variable in ("QORE_BINARY", "QORE_TEST_BUILD_DIR"):
            with self.subTest(variable=variable):
                with self.assertRaises(QORE_EXECUTABLE.QoreExecutableError) as raised:
                    self.select(**{variable: ""})
                self.assertIn(variable, str(raised.exception))

    def test_bare_explicit_binary_fails(self):
        build(self.tree / "build", self.fixture.log)
        old_cwd = os.getcwd()
        try:
            # even when a ./qore exists in cwd, a bare command name is rejected
            os.chdir(self.fixture.decoy.parent)
            with self.assertRaises(QORE_EXECUTABLE.QoreExecutableError) as raised:
                self.select(QORE_BINARY="qore")
            self.assertIn("QORE_BINARY", str(raised.exception))
        finally:
            os.chdir(old_cwd)

    def test_older_tool_than_libqore_is_accepted(self):
        # qore and qcc load libqore at run time, so a tool older than libqore is valid (qore#8820 fu2)
        tree_build = build(self.tree / "build", self.fixture.log)
        lib = tree_build / "libqore.so"
        exe = tree_build / "qore"
        now = lib.stat().st_mtime
        os.utime(exe, (now - 10, now - 10))
        os.utime(lib, (now + 10, now + 10))
        self.assertEqual(str(exe), self.select())

    def test_tool_set_comes_from_one_complete_build(self):
        # build/ has qore but no qcc; build-debug/ has both: both tools must come from build-debug/
        partial = build(self.tree / "build", self.fixture.log)
        complete = build(self.tree / "build-debug", self.fixture.log)
        recorder(complete / "qcc", self.fixture.log)
        tools = QORE_EXECUTABLE.select_build_tools(
            (("qcc", "QORE_QCC_EXECUTABLE"), ("qore", "QORE_BINARY")),
            source_root=self.tree,
            environ=self.fixture.environment(),
        )
        self.assertEqual(complete / "qcc", tools["qcc"])
        self.assertEqual(complete / "qore", tools["qore"])
        self.assertNotEqual(partial / "qore", tools["qore"])

    def test_partial_explicit_tool_skips_when_companion_missing(self):
        # with only QORE_BINARY set and no qcc next to it, a qcc+qore test skips rather than failing (qore#8820 fu3 N1)
        qore_only = build(self.fixture.root / "qore-only", self.fixture.log)
        with self.assertRaises(unittest.SkipTest):
            QORE_EXECUTABLE.select_build_tools(
                (("qcc", "QORE_QCC_EXECUTABLE"), ("qore", "QORE_BINARY")),
                source_root=self.tree,
                environ=self.fixture.environment(QORE_BINARY=str(qore_only / "qore")),
            )

    def test_build_tools_shares_selection_rules(self):
        spec = importlib.util.spec_from_file_location("build_tools", BUILD_TOOLS_PATH)
        build_tools = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(build_tools)
        chosen = build(self.fixture.root / "chosen", self.fixture.log)
        test_build = build(self.fixture.root / "test-build", self.fixture.log)
        old_env = os.environ.copy()
        try:
            # QORE_TEST_BUILD_DIR beats per-tool variables (qore#8698)
            os.environ.clear()
            os.environ.update(self.fixture.environment(
                QORE_BINARY=str(chosen / "qore"),
                QORE_TEST_BUILD_DIR=str(test_build),
            ))
            self.assertEqual(test_build / "qore", build_tools.build_tool(self.tree, "qore", "QORE_BINARY"))
            # empty explicit settings fail rather than being ignored
            for variable in ("QORE_BINARY", "QORE_TEST_BUILD_DIR"):
                with self.subTest(empty=variable):
                    os.environ.clear()
                    os.environ.update(self.fixture.environment(**{variable: ""}))
                    with self.assertRaises(AssertionError):
                        build_tools.build_tool(self.tree, "qore", "QORE_BINARY")
            # tool-set selection skips a build missing qcc and takes both from the complete build
            build(self.tree / "build", self.fixture.log)
            complete = build(self.tree / "build-debug", self.fixture.log)
            recorder(complete / "qcc", self.fixture.log)
            os.environ.clear()
            os.environ.update(self.fixture.environment())
            selected = build_tools.build_tools(self.tree, (("qcc", "QORE_QCC_EXECUTABLE"), ("qore", "QORE_BINARY")))
            self.assertEqual(complete / "qcc", selected["qcc"])
            self.assertEqual(complete / "qore", selected["qore"])
        finally:
            os.environ.clear()
            os.environ.update(old_env)

    def test_child_environment(self):
        with_library = build(self.fixture.root / "with", self.fixture.log)
        environment = QORE_EXECUTABLE.child_environment(str(with_library / "qore"), {"LD_LIBRARY_PATH": "/x"})
        self.assertEqual(os.pathsep.join((str(with_library), "/x")), environment["LD_LIBRARY_PATH"])
        self.assertEqual(str(with_library), environment["DYLD_LIBRARY_PATH"])
        without = build(self.fixture.root / "without", self.fixture.log, library=False)
        self.assertEqual({"LD_LIBRARY_PATH": "/x"},
                         QORE_EXECUTABLE.child_environment(str(without / "qore"), {"LD_LIBRARY_PATH": "/x"}))


class EntryPointTest(unittest.TestCase):
    def setUp(self):
        self.fixture = Fixture(temporary_directory(self))
        self.selected = build(self.fixture.root / "selected", self.fixture.log)

    def run_test(self, path, method, **variables):
        return subprocess.run([sys.executable, "-I", "-W", "error", str(path), "-k", method], capture_output=True,
                              text=True, timeout=120, env=self.fixture.environment(**variables))

    def check_entry_points(self, **variables):
        for path, method in ENTRY_POINTS:
            with self.subTest(test=path.name):
                if path.name == "test_tls_error_output.py" and not shutil.which("openssl"):
                    self.skipTest("the TLS test needs openssl")
                self.fixture.log.unlink(missing_ok=True)
                process = self.run_test(path, method, **variables)
                # the fake qore prints nothing, so the test fails, after starting it
                self.assertNotEqual(0, process.returncode, process.stdout + process.stderr)
                self.assertEqual([str(self.selected / "qore")], self.fixture.ran(), process.stderr)

    def test_selected_binary_is_started(self):
        self.check_entry_points(QORE_BINARY=str(self.selected / "qore"))

    def test_selected_build_is_started(self):
        self.check_entry_points(QORE_TEST_BUILD_DIR=str(self.selected))

    def test_incomplete_explicit_build_fails_before_starting_qore(self):
        incomplete = build(self.fixture.root / "incomplete", self.fixture.log, qore=False)
        for path, method in ENTRY_POINTS:
            for variables in ({"QORE_BINARY": str(incomplete / "qore")}, {"QORE_TEST_BUILD_DIR": str(incomplete)}):
                with self.subTest(test=path.name, **variables):
                    process = self.run_test(path, method, **variables)
                    self.assertNotEqual(0, process.returncode, process.stdout + process.stderr)
                    self.assertIn("QoreExecutableError", process.stderr)
                    self.assertIn(str(incomplete / "qore"), process.stderr)
                    self.assertEqual([], self.fixture.ran())

    def run_a2a(self, **variables):
        stubs = self.fixture.root / "stubs"
        for name in A2A_STUB_MODULES:
            parts = name.split(".")
            if any(other.startswith(name + ".") for other in A2A_STUB_MODULES):
                module = stubs.joinpath(*parts, "__init__.py")
            else:
                module = stubs.joinpath(*parts[:-1], parts[-1] + ".py")
            module.parent.mkdir(parents=True, exist_ok=True)
            module.write_text(STUB)
        process = subprocess.run([sys.executable, "-I", "-W", "error", "-c", A2A_DRIVER, str(stubs), str(A2A_TEST)],
                                 capture_output=True, text=True, timeout=120, env=self.fixture.environment(**variables))
        self.assertEqual(0, process.returncode, process.stdout + process.stderr)
        line = next(line for line in process.stdout.splitlines() if line.startswith("RESULTS "))
        return process.stdout, json.loads(line[len("RESULTS "):])

    def test_a2a_client_case_starts_the_selected_qore(self):
        for variables in ({"QORE_BINARY": str(self.selected / "qore")}, {"QORE_TEST_BUILD_DIR": str(self.selected)}):
            with self.subTest(**variables):
                self.fixture.log.unlink(missing_ok=True)
                self.run_a2a(**variables)
                self.assertEqual([str(self.selected / "qore")], self.fixture.ran())

    def test_a2a_client_case_fails_for_an_incomplete_explicit_build(self):
        incomplete = build(self.fixture.root / "incomplete", self.fixture.log, qore=False)
        for variables in ({"QORE_BINARY": str(incomplete / "qore")}, {"QORE_TEST_BUILD_DIR": str(incomplete)}):
            with self.subTest(**variables):
                output, results = self.run_a2a(**variables)
                self.assertEqual(1, len(results), output)
                self.assertFalse(results[0]["passed"], output)
                self.assertIn(str(incomplete / "qore"), results[0]["message"])
                self.assertEqual([], self.fixture.ran())

    def _copy_into_tree(self, tree, *files):
        source_root = TEST_ROOT.parents[1]
        dst_helper = tree / "examples" / "test" / "runner" / "qore_executable.py"
        dst_helper.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(RUNNER / "qore_executable.py", dst_helper)
        copied = []
        for src in files:
            rel = src.relative_to(source_root)
            dst = tree / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            copied.append(dst)
        return copied

    def test_no_selection_skips_and_does_not_run_decoy(self):
        empty_tree = self.fixture.root / "empty-tree"
        empty_tree.mkdir()
        copied_http = self._copy_into_tree(empty_tree, *(p for p, _ in ENTRY_POINTS))
        for dst, (_, method) in zip(copied_http, ENTRY_POINTS):
            with self.subTest(test=dst.name):
                self.fixture.log.unlink(missing_ok=True)
                process = self.run_test(dst, method)
                self.assertEqual(0, process.returncode, process.stdout + process.stderr)
                self.assertIn("skipped=1", process.stderr)
                self.assertEqual([], self.fixture.ran())
        (copied_a2a,) = self._copy_into_tree(empty_tree, A2A_TEST)
        with self.subTest(test=copied_a2a.name):
            self.fixture.log.unlink(missing_ok=True)
            stubs = self.fixture.root / "stubs-empty"
            for name in A2A_STUB_MODULES:
                parts = name.split(".")
                module = stubs.joinpath(*parts, "__init__.py") if any(
                    other.startswith(name + ".") for other in A2A_STUB_MODULES
                ) else stubs.joinpath(*parts[:-1], parts[-1] + ".py")
                module.parent.mkdir(parents=True, exist_ok=True)
                module.write_text(STUB)
            process = subprocess.run([sys.executable, "-I", "-W", "error", "-c", A2A_DRIVER, str(stubs), str(copied_a2a)],
                                     capture_output=True, text=True, timeout=120, env=self.fixture.environment())
            self.assertEqual(0, process.returncode, process.stdout + process.stderr)
            self.assertIn("SKIP", process.stdout)
            line = next(line for line in process.stdout.splitlines() if line.startswith("RESULTS "))
            results = json.loads(line[len("RESULTS "):])
            self.assertEqual(1, len(results), process.stdout)
            self.assertTrue(results[0].get("skipped"), results)
            self.assertTrue(results[0].get("passed"), results)
            self.assertEqual([], self.fixture.ran())

    def test_a2a_integration_script_uses_selected_or_tree_build_never_path(self):
        tree = self.fixture.root / "a2a-tree"
        tree.mkdir()
        (script,) = self._copy_into_tree(tree, A2A_SCRIPT)
        stub_py = self.fixture.root / "stub-python"
        stub_py.write_text(
            "#!/bin/sh\n"
            "if [ \"$1\" = \"-c\" ] && [ \"$2\" = \"import httpx\" ]; then exit 0; fi\n"
            f"exec '{sys.executable}' \"$@\"\n"
        )
        stub_py.chmod(0o755)
        tmp = self.fixture.root / "tmp-a2a"
        tmp.mkdir()
        base_env = {"PYTHON": str(stub_py), "TMPDIR": str(tmp)}
        # nothing selected and no tree build: must fail without running the decoy qore on PATH
        self.fixture.log.unlink(missing_ok=True)
        proc = subprocess.run(["bash", str(script), "--test", "server"], capture_output=True, text=True,
                              timeout=30, env=self.fixture.environment(**base_env))
        self.assertNotEqual(0, proc.returncode, proc.stdout + proc.stderr)
        self.assertEqual([], self.fixture.ran(), proc.stdout + proc.stderr)
        # tree build present and QORE_BINARY unset: must run the tree build's qore, never the decoy
        tree_build = build(tree / "build", self.fixture.log)
        self.fixture.log.unlink(missing_ok=True)
        proc = subprocess.run(["bash", str(script), "--test", "server"], capture_output=True, text=True,
                              timeout=30, env=self.fixture.environment(**base_env))
        self.assertEqual([str(tree_build / "qore")], self.fixture.ran(), proc.stdout + proc.stderr)

    def test_mcp_integration_script_uses_selected_or_tree_build_never_path(self):
        tree = self.fixture.root / "mcp-tree"
        tree.mkdir()
        (script,) = self._copy_into_tree(tree, MCP_SCRIPT)
        venv_dir = self.fixture.root / "mcp-venvs"
        fake_py = venv_dir / "2026-07-28" / "bin" / "python"
        fake_py.parent.mkdir(parents=True, exist_ok=True)
        fake_py.write_text(
            "#!/bin/sh\n"
            "case \"$2\" in\n"
            "  *'LATEST_PROTOCOL_VERSION'*) echo 2026-07-28; exit 0 ;;\n"
            "  *'version(\"mcp\")'*) echo 2.0.0; exit 0 ;;\n"
            "  *'import mcp'*) exit 0 ;;\n"
            "esac\n"
            "exit 0\n"
        )
        fake_py.chmod(0o755)
        tmp = self.fixture.root / "tmp-mcp"
        tmp.mkdir()
        base_env = {"PYTHON": sys.executable, "VENVDIR": str(venv_dir), "TMPDIR": str(tmp)}
        # nothing selected and no tree build: must fail without running the decoy qore on PATH
        self.fixture.log.unlink(missing_ok=True)
        proc = subprocess.run(["bash", str(script), "--protocol", "2026-07-28", "--direction", "server"],
                              capture_output=True, text=True, timeout=30, env=self.fixture.environment(**base_env))
        self.assertNotEqual(0, proc.returncode, proc.stdout + proc.stderr)
        self.assertEqual([], self.fixture.ran(), proc.stdout + proc.stderr)
        # QORE_BINARY set: must run QORE_BINARY, never the decoy on PATH
        self.fixture.log.unlink(missing_ok=True)
        proc = subprocess.run(["bash", str(script), "--protocol", "2026-07-28", "--direction", "server"],
                              capture_output=True, text=True, timeout=30,
                              env=self.fixture.environment(**base_env, QORE_BINARY=str(self.selected / "qore")))
        self.assertEqual([str(self.selected / "qore")], self.fixture.ran(), proc.stdout + proc.stderr)
        # tree build present and QORE_BINARY unset: must run the tree build's qore, never the decoy
        tree_build = build(tree / "build", self.fixture.log)
        self.fixture.log.unlink(missing_ok=True)
        proc = subprocess.run(["bash", str(script), "--protocol", "2026-07-28", "--direction", "server"],
                              capture_output=True, text=True, timeout=30, env=self.fixture.environment(**base_env))
        self.assertEqual([str(tree_build / "qore")], self.fixture.ran(), proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
