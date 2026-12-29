#!/usr/bin/env python3
"""Verify that a qcc source group builds in an empty build directory when its shared parse fails (qore#7727).

QORE_QCC_COMPILE_OBJECTS() first compiles a group of sources in one shared parse (tools/qore-qo-batch-bootstrap);
when that parse fails and no component spans several sources, the helper falls back to compiling each source on its
own and succeeds.  That run published nothing, so it put the group's ordering token, which is also the output of its
recipe, back as it was before; in an empty build directory there was none, so it removed it, and the Makefile
generator then stopped at the next target that depends on it: "No rule to make target
.../.qcc-scc/.qcc-batch-bootstrap.stamp, needed by .../.qcc-incremental-plan.stamp".  A build directory with a stamp
left from an earlier build did not show it.

The two sources of the group here define the same function: each compiles on its own, and their shared parse fails.

The long-path variants build a group whose sources are in a directory whose path, mangled, is longer than the
255-byte limit of a file name (NAME_MAX), as with a long TMPDIR: the objects and sidecars of a source were named after
its whole mangled path, and the build failed with "File name too long" (qore#8136).  Their sources compile together,
so qcc names the objects of the shared parse itself (qcc -c --output-dir), and its names must be the ones that
QORE_QCC_SOURCE_ID() gave CMake.

The test uses qcc and qore from QORE_TEST_BUILD_DIR. Without it, explicit tool paths (QORE_QCC_EXECUTABLE / QORE_BINARY;
missing companion tools skip) or the first complete checkout build (build/, then other top-level dirs) are used.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

import hashlib
import os
from pathlib import Path
import re
import shutil
import sys
import subprocess
import tempfile
import unittest

if __package__:
    from .build_tools import build_tool, build_tools
else:
    from build_tools import build_tool, build_tools

ROOT = Path(__file__).resolve().parents[3]
CMAKE = os.environ.get("CMAKE_EXECUTABLE", "cmake")
HELPERS = ("incremental", "source-order", "batch-bootstrap", "incremental-plan", "prune")
#! The file-name limit of Linux and macOS file systems
NAME_MAX = 255
#! The longest source identity (QORE_AOT_SOURCE_ID_MAX in include/qore/intern/QoreAOT.h)
SOURCE_ID_MAX = 128


def source_id(path):
    """Returns the identity that names the objects of the source at the real path given (QORE_QCC_SOURCE_ID())."""
    mangled = re.sub(r"[^A-Za-z0-9_]", "_", path)
    if len(mangled) <= SOURCE_ID_MAX:
        return mangled
    digest = hashlib.sha256(path.encode()).hexdigest()[:32]
    return f"_h{digest}_{mangled[len(mangled) - (SOURCE_ID_MAX - 35):]}"


class QccFreshBuildTest(unittest.TestCase):
    def setUp(self):
        tools = build_tools(ROOT, (("qcc", "QORE_QCC_EXECUTABLE"), ("qore", "QORE_BINARY")))
        self.qcc = tools["qcc"]
        self.qore = tools["qore"]
        if not shutil.which(CMAKE):
            self.skipTest("CMake is required")
        # qore runs qore-qo-source-order at configure time, which loads binary modules (json): those of the build that
        # qore belongs to, as test_user_module_resources does, and only then the ones in QORE_MODULE_DIR.  A build
        # configured without an install prefix (the macOS CI job) has no module directory of its own, and the modules
        # installed in a prefix belong to another libqore
        self.env = os.environ.copy()
        build_dir = self.qore.parent
        module_dirs = [ROOT / "qlib", *sorted((build_dir / "modules").glob("*/"))]
        if self.env.get("QORE_MODULE_DIR"):
            module_dirs.extend(self.env["QORE_MODULE_DIR"].split(os.pathsep))
        self.env["QORE_MODULE_DIR"] = os.pathsep.join(map(str, module_dirs))
        directory = tempfile.TemporaryDirectory(prefix="qore-qcc-fresh-build-")
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)

    def group_project(self, generator=None):
        generator = generator or ("Ninja" if shutil.which("ninja") else "Unix Makefiles")
        source = self.root / ("source-" + generator.replace(" ", ""))
        build = self.root / ("build-" + generator.replace(" ", ""))
        source.mkdir()
        helpers = "\n".join(f'set(QORE_QCC_{helper.upper().replace("-", "_")}_HELPER '
                            f'"{(ROOT / "tools" / ("qore-qo-" + helper)).as_posix()}")' for helper in HELPERS)
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QccGroupEdit NONE)
include("{(ROOT / "cmake" / "QoreMacros.cmake").as_posix()}")
set(QORE_QCC_EXECUTABLE "{self.qcc.as_posix()}")
set(QORE_EXECUTABLE "{self.qore.as_posix()}")
{helpers}
file(GLOB parts "${{CMAKE_SOURCE_DIR}}/*.qc")
QORE_QCC_COMPILE_OBJECTS(objects GROUP Probe OUTPUT_DIR ${{CMAKE_BINARY_DIR}}/qo
    SCRIPT_DIR ${{CMAKE_BINARY_DIR}}/scripts SOURCES ${{parts}} PARSE_OPTIONS PO_MODERN STAMPS_VAR stamps
    BOOTSTRAP_AGGREGATE_OUTPUT ${{CMAKE_BINARY_DIR}}/group.qo BOOTSTRAP_AGGREGATE_SYMBOL probe
    BOOTSTRAP_AGGREGATE_NATIVE_REGISTERS)
add_custom_target(objects ALL)
add_dependencies(objects qore_qcc_Probe_incremental_plan)
add_custom_target(consumer DEPENDS ${{stamps}})
''')
        env = dict(self.env, QORE_QCC_SUBSET_PARSE="0")

        def rebuild():
            for args in (["-S", str(source), "-B", str(build), "-G", generator],
                         ["--build", str(build), "--parallel", "3"]):
                result = subprocess.run([CMAKE, *args], env=env, text=True, timeout=300,
                                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                self.assertEqual(0, result.returncode, result.stdout[-3000:])
            return result.stdout

        return source, build, rebuild

    def test_member_result(self):
        """One planner pass answers the member recipes, until a relevant input changes."""
        source, build, rebuild = self.group_project()
        paths = [source / f"part{i}.qc" for i in range(5)]
        for i, peer in enumerate((1, 0, 0, 2, 3)):
            paths[i].write_text(f"class Part{i} {{ int use(Part{peer} x) {{ return x.result(); }} "
                                f"int result() {{ return {i}; }} }}\n")
        paths[4].write_text("%include part3.qc\n" + paths[4].read_text())
        rebuild()
        scripts = build / "scripts"
        objects = [build / "qo" / (source_id(str(p.resolve())) + ".qo") for p in paths]
        scc = build / "qo" / ".qcc-scc"
        stamp = scc / ".qcc-batch-bootstrap.stamp"
        table = scc / ".qcc-incremental-plan.stamp"
        context = scripts / ".qcc-context"
        graph = scripts / ".qcc-context.graph-snapshot.json"
        if not (sys.platform.startswith("linux") or sys.platform == "darwin"):
            self.assertFalse(table.read_bytes())
            return
        self.assertTrue(table.read_text().startswith("current-v1 "))

        def current(i, expected, output=None):
            p = subprocess.run([self.qcc, "--plan-current", context, graph, stamp, table, paths[i],
                                output or objects[i]], env=self.env, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, timeout=30)
            self.assertEqual(expected, p.returncode == 0 and p.stdout.strip() == "current", (i, p.stdout))

        def recipe(i, fast):
            marker = self.root / ("lookup-" + str(i))
            wrapper = self.root / "count-qore"
            wrapper.write_text('#!/bin/sh\n: > "$LOOKUP"\nexec "$REAL_QORE" "$@"\n')
            wrapper.chmod(0o700)
            env = dict(self.env, QORE_QCC_PLAN_TOOL=str(self.qcc), QORE_QCC_PREREQUISITES_ORDERED="1",
                       QORE_QCC_GRAPH_SNAPSHOT=str(graph), QORE_QCC_BATCH_BOOTSTRAP_STAMP=str(stamp),
                       QORE_QCC_QORE_EXECUTABLE=str(wrapper), REAL_QORE=str(self.qore), LOOKUP=str(marker))
            p = subprocess.run([ROOT / "tools/qore-qo-incremental", objects[i], paths[i], scripts / "qcc-single.sh"],
                               env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)
            self.assertEqual(0, p.returncode, p.stdout)
            self.assertEqual(not fast, marker.exists())

        for i in range(len(paths)):
            current(i, True)
        current(1, False, objects[0])
        recipe(0, True)
        current(1, True)  # validation of a peer only advanced its success stamp
        original = table.read_bytes()
        table.write_bytes(original[:-1])
        current(0, False)
        recipe(1, False)
        table.write_bytes(original)
        current(0, True)
        # Replacing one artifact invalidates the entire component, even at the
        # same size and with the original mtime restored.
        index = Path(str(objects[1]) + ".idx.json")
        old = index.stat()
        index.write_bytes(index.read_bytes())
        os.utime(index, ns=(old.st_atime_ns, old.st_mtime_ns))
        current(0, False)
        current(4, True)
        Path(str(objects[0]) + ".declaration-contract.stamp").touch()
        current(2, False)
        current(4, True)
        # Only depfile edges are frozen. A reverse source edge merges
        # two formerly separate components before any contract is written.
        order = ROOT / "tools/qore-qo-source-order"
        env = dict(self.env, QORE_QCC_GRAPH_SNAPSHOT=str(graph))

        def component():
            return subprocess.check_output([self.qore, order, "--scc-for", context, objects[4]],
                                           env=env, text=True, timeout=30).split("\t")[1]

        key = component()
        old_source = paths[3].read_text()
        paths[3].write_text("%include part4.qc\n" + old_source)
        self.assertNotEqual(key, component())
        current(4, False)
        paths[3].write_text(old_source + "# digest has not been regenerated\n")
        rows = self.root / "rows"
        rows.touch()
        env["QORE_QCC_PLAN_ROWS"] = str(rows)
        subprocess.run([self.qore, order, "--scc-source-stale", "--rebuild-closure", "--all-members",
                        "--batch-stamp", stamp, context], env=env, check=True, timeout=30,
                       stdout=subprocess.PIPE)
        self.assertFalse(rows.read_bytes())
        paths[3].write_text(old_source)
        rebuild()
        current(4, True)
        graph.touch()
        current(4, False)
        table.rename(self.root / "expired")
        rebuild()
        current(4, True)
        context.touch()
        current(4, False)
        recipe(4, False)

    def test_member_concurrent_consumers(self):
        """A second build publishes a new plan while a stamp consumer is waiting."""
        import time

        for generator in ("Ninja", "Unix Makefiles"):
            if not shutil.which("ninja" if generator == "Ninja" else "make"):
                continue
            with self.subTest(generator=generator):
                source, build, rebuild = self.group_project(generator)
                paths = [source / f"part{i}.qc" for i in range(3)]
                for i, path in enumerate(paths):
                    path.write_text(f"class Part{i} {{ int result() {{ return {i}; }} }}\n")
                gate = source / "gate"
                gate.write_text("""#!/bin/sh
set -eu
if [ "${HOLD:-}" = yes ]; then
    touch "$SYNC/entered"
    for i in $(seq 1 600); do
        [ ! -f "$SYNC/go" ] || break
        sleep 0.1
    done
    test -f "$SYNC/go"
fi
exec "$HELPER" "$@"
""")
                gate.chmod(0o700)
                project = source / "CMakeLists.txt"
                project.write_text(project.read_text().replace("file(GLOB parts",
                    f'set(QORE_QCC_INCREMENTAL_HELPER "{gate}")\nfile(GLOB parts'))
                rebuild()
                args = [CMAKE, "--build", str(build), "--target", "consumer", "--parallel", "1"]
                env = dict(self.env, SYNC=str(source), HELPER=str(ROOT / "tools/qore-qo-incremental"),
                           QORE_QCC_SUBSET_PARSE="0")
                table = build / "qo/.qcc-scc/.qcc-incremental-plan.stamp"
                # Force only the ordered member commands to run.
                (build / "scripts/qcc-single.sh").touch()
                objects = sorted((build / "qo").glob("*.qo"))
                self.assertEqual(len(objects), 3)
                with (source / "first.log").open("w") as log, subprocess.Popen(
                        args, env=dict(env, HOLD="yes"), stdout=log, stderr=subprocess.STDOUT) as first:
                    try:
                        for _ in range(300):
                            if (source / "entered").exists() or first.poll() is not None:
                                break
                            time.sleep(0.1)
                        self.assertTrue((source / "entered").exists(), (source / "first.log").read_text())
                        prior = table.stat().st_ino
                        paths[1].write_text(paths[1].read_text() + "# second build\n")
                        subprocess.run(args, env=env, check=True, timeout=45, stdout=subprocess.PIPE)
                        self.assertNotEqual(prior, table.stat().st_ino)
                        published = [p.read_bytes() for p in objects]
                    finally:
                        (source / "go").touch()
                        first.wait(timeout=45)
                self.assertEqual(first.returncode, 0, (source / "first.log").read_text())
                self.assertEqual(published, [p.read_bytes() for p in objects])
                self.assertTrue(all(Path(str(p) + ".stamp").is_file() for p in objects))

    def test_refresh_handoff(self):
        """Re-running bootstrap leaves the entire edited cycle behind its ordering token."""
        source, build, rebuild = self.group_project()
        paths = [source / f"part{i}.qc" for i in range(5)]
        for i, peer in enumerate((1, 0, 0, 2, 3)):
            paths[i].write_text(f"class Part{i} {{ int use(Part{peer} x) {{ return x.result(); }} "
                                f"int result() {{ return {i}; }} }}\n")
        stub = source / "external.stub"
        stub.write_text("class External {}\n")
        project = source / "CMakeLists.txt"
        project.write_text(project.read_text().replace(
            "GROUP Probe", 'GROUP Probe STUBS "${CMAKE_SOURCE_DIR}/external.stub"'))
        rebuild()
        scc = build / "qo" / ".qcc-scc"
        bootstrap = scc / ".qcc-batch-bootstrap.stamp"
        plan = scc / ".qcc-incremental-plan.stamp"
        script = build / "scripts" / "qcc-batch.sh"
        batch = script.read_text()
        peer = build / "qo" / (source_id(str(paths[1].resolve())) + ".qo")
        stamp = Path(str(peer) + ".stamp")
        original = peer.stat().st_mtime_ns

        def edit():
            paths[0].write_text(paths[0].read_text() + "# trailing comment\n")
            # A build dependency can rerun bootstrap alongside a source edit.
            script.touch()

        def run():
            return subprocess.run([CMAKE, "--build", str(build)], env=dict(self.env, QORE_QCC_SUBSET_PARSE="0"),
                                  text=True, timeout=90, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)

        edit()
        old = bootstrap.stat().st_mtime_ns
        log = rebuild()
        self.assertGreater(bootstrap.stat().st_mtime_ns, old, log)
        self.assertIn("refreshed source metadata for 1 of 5", log)
        self.assertNotIn("compiling the group in one shared parse", log)
        self.assertEqual(stamp.stat().st_mtime_ns, bootstrap.stat().st_mtime_ns)
        self.assertEqual(original, peer.stat().st_mtime_ns)
        plan.unlink()
        again = run()
        self.assertEqual(0, again.returncode, again.stdout)
        self.assertIn("Planning Probe incremental qcc build", again.stdout)
        self.assertNotIn("refreshed source metadata", again.stdout)
        self.assertNotIn("compiling the group", again.stdout)
        self.assertEqual(original, peer.stat().st_mtime_ns)

        # A previous failure can leave an intact object without a success stamp.
        edit()
        stamp.unlink()
        recovery = rebuild()
        self.assertNotIn("refreshed source metadata", recovery)
        self.assertIn("compiling the group in one shared parse", recovery)
        self.assertTrue(stamp.is_file())

        # Intervene after qcc succeeds, before the helper publishes the cycle.
        self.env["PEER_SOURCE"] = str(paths[1])
        self.env["STUB_FILE"] = str(stub)
        for action in ("exit 98", 'echo "class Added {}" >> "$PEER_SOURCE"',
                       'cp -p "$STUB_FILE" "$STUB_FILE.new" && mv "$STUB_FILE.new" "$STUB_FILE"'):
            edit()
            before = stamp.stat().st_mtime_ns
            script.write_text(batch.replace(" exec ", " ") +
                              'if [ "${QORE_QCC_REFRESH_BATCH:-}" = 1 ]; then\n' + action + '\nfi\n')
            result = run()
            self.assertIn("refreshed source metadata for 1 of 5", result.stdout)
            self.assertNotEqual(0, result.returncode, result.stdout)
            if action != "exit 98":
                self.assertIn("changed during metadata refresh, build again", result.stdout)
            self.assertEqual(before, stamp.stat().st_mtime_ns)
            self.assertLess(before, bootstrap.stat().st_mtime_ns)
            self.assertIn("compiling the group in one shared parse", rebuild())

        # A stamp reset after planning still exists and leaves every input
        # unchanged, but cannot prove success for the current context. Exercise
        # publication directly so the automatic replan cannot hide exit 76.
        helper = [self.qore, ROOT / "tools/qore-qo-source-order"]
        args = ["--batch-stamp", bootstrap, build / "scripts" / ".qcc-context"]
        stale = self.root / "stale"
        keys = self.root / "keys"
        bootstrap.touch()
        rows = subprocess.check_output([*helper, "--scc-source-stale", "--all-members", *args],
                                       env=dict(self.env, QORE_QCC_REFRESH_STATE=str(stale) + ".refresh"),
                                       text=True, timeout=30)
        stale.write_text(rows)
        keys.write_text("".join(sorted({row.split("\t")[1] + "\n" for row in rows.splitlines()})))
        os.utime(stamp, (1, 1))
        result = subprocess.run([*helper, "--scc-publish-set", *args, keys],
                                env=dict(self.env, QORE_QCC_REFRESH_PLAN=str(stale)),
                                text=True, timeout=30, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        self.assertEqual(76, result.returncode, result.stdout)

    def test_group_edits(self):
        """Four of the first twenty edits are in one cycle. The rest are separate components."""
        source, build, rebuild = self.group_project()
        paths = [source / f"part{i:03}.qc" for i in range(224)]
        for i, path in enumerate(paths):
            # A ring of eight mutual dependencies with a wide fan-out.
            peer = (i + 1) % 8 if i < 8 else 0
            include = "%include part001.qc\n" if i == 0 else ""
            path.write_text(f"{include}class Part{i} {{\n"
                            f"    int use(Part{peer} x) {{ return x.result(); }}\n"
                            f"    int result() {{ return {i}; }}\n}}\n")

        def snapshot():
            return {p.name: (p.stat().st_mtime_ns, hashlib.sha256(p.read_bytes()).digest())
                    for p in (build / "qo").glob("*.qo")}

        def products():
            return {str(p.relative_to(build)): hashlib.sha256(p.read_bytes()).digest()
                    for pattern in ("*.qo", "*.qo.d", "*.qo.idx.json", "*.qo.*-contract.stamp")
                    for p in build.rglob(pattern)}

        def check_clean(label):
            expected = products()
            build.rename(self.root / label)
            rebuild()
            self.assertEqual(expected, products())
            # Continue the next edit from the incremental tree.
            build.rename(self.root / f"{label}-clean")
            (self.root / label).rename(build)

        rebuild()
        before = snapshot()
        self.assertEqual(len(paths), len(before))
        selected = paths[:4] + paths[8:]
        for path in selected[:20]:
            path.touch()
        rebuild()
        self.assertEqual(before, snapshot())
        for count in (20, 200):
            aggregate = build / "group.qo"
            original = aggregate.read_bytes()
            contracts = {p: p.read_bytes() for p in (build / "qo").glob("*.qo.*-contract.stamp")}
            self.assertEqual(len(paths) * 4, len(contracts))
            for path in selected[:count]:
                with path.open("a") as f:
                    f.write(f"\n# edit {count}\n")
            log = rebuild()
            self.assertNotIn("compiling the group in one shared parse", log)
            self.assertNotIn("script-context .qo", log)
            self.assertIn(f"refreshed source metadata for {count} of {len(paths)} objects", log)
            self.assertNotEqual(original, aggregate.read_bytes())
            self.assertEqual(contracts, {p: p.read_bytes() for p in contracts})
            after = snapshot()
            edited = {source_id(str(p.resolve())) + ".qo" for p in selected[:count]}
            self.assertEqual(edited, {name for name in after if after[name][1] != before[name][1]})
            self.assertEqual(edited, {name for name in after if after[name][0] != before[name][0]})
            check_clean(f"comments-{count}")
            before = snapshot()

        # A declaration edit in the ring must reach consumers. A missing edge
        # record cannot prove that the old lowering is reusable either.
        consumer = source_id(str(paths[-1].resolve())) + ".qo"
        previous = snapshot()[consumer]
        paths[0].write_text(paths[0].read_text().replace("int result()", "int result(int n = 0)")
                            .replace("return 0;", "return n;"))
        self.assertIn("compiling the group in one shared parse", rebuild())
        self.assertNotEqual(previous[1], snapshot()[consumer][1])
        check_clean("declaration")
        (build / "qo" / (source_id(str(paths[0].resolve())) + ".qo.d")).unlink()
        with paths[0].open("a") as f:
            f.write("\n# another edit\n")
        self.assertIn("compiling the group in one shared parse", rebuild())
        check_clean("missing-depfile")

    def write_project(self, source, conflicting=True):
        """Writes the project of a group of two sources, which with @p conflicting cannot compile together."""
        source.mkdir(parents=True)
        for name in ("a", "b"):
            # each source compiles on its own; in one shared parse, the second definition of dup() is an error
            sub = "dup" if conflicting else f"sub_{name}"
            (source / f"{name}.q").write_text(f'%modern\nsub {sub}() {{}}\nprintf("{name}\\n");\n')
        helpers = "\n".join(f'set(QORE_QCC_{helper.upper().replace("-", "_")}_HELPER '
                            f'"{(ROOT / "tools" / ("qore-qo-" + helper)).as_posix()}")' for helper in HELPERS)
        (source / "CMakeLists.txt").write_text(f'''cmake_minimum_required(VERSION 3.14...3.31)
project(QccFreshBuild NONE)
include("{(ROOT / "cmake" / "QoreMacros.cmake").as_posix()}")
set(QORE_QCC_EXECUTABLE "{self.qcc.as_posix()}")
set(QORE_EXECUTABLE "{self.qore.as_posix()}")
{helpers}
QORE_QCC_COMPILE_OBJECTS(objects GROUP Probe OUTPUT_DIR ${{CMAKE_BINARY_DIR}}/qo
    SCRIPT_DIR ${{CMAKE_BINARY_DIR}}/qo-scripts SOURCES a.q b.q ORDER_TARGETS_VAR order_targets)
add_custom_target(objects ALL)
add_dependencies(objects ${{order_targets}})
''')

    def build(self, generator, source=None, conflicting=True):
        """Configures and builds the group twice in an empty build directory with the given generator.

        Returns the build directory."""
        if source is None:
            source = self.root / "source"
        self.write_project(source, conflicting)
        build = self.root / ("build-" + generator.split()[0].lower())
        configure = subprocess.run([CMAKE, "-S", str(source), "-B", str(build), "-G", generator],
                                   capture_output=True, text=True, env=self.env)
        self.assertEqual(0, configure.returncode, configure.stdout + configure.stderr)
        output = ""
        for attempt in ("first", "second"):
            result = subprocess.run([CMAKE, "--build", str(build)], capture_output=True, text=True, env=self.env)
            output += result.stdout + result.stderr
            self.assertEqual(0, result.returncode, f"{generator}, {attempt} build:\n{output}")
        self.assertNotIn("File name too long", output)
        if conflicting:
            self.assertIn("batch bootstrap failed; falling back to per-source compilation", output,
                          "the shared parse of the group fails, and the helper falls back")
        else:
            self.assertNotIn("batch bootstrap failed", output, "the sources compile together")
        self.assertNotIn("No rule to make target", output)
        objects = sorted(path.name for path in (build / "qo").glob("*.qo"))
        expected = sorted(source_id(str((source / f"{name}.q").resolve())) + ".qo" for name in ("a", "b"))
        self.assertEqual(expected, objects, "each source was compiled to the object that its identity names")
        return build

    def build_long_path(self, generator):
        """Builds a group whose sources are in a directory whose mangled path is longer than a file name can be."""
        # three components of 100 bytes each: each is a valid file name, and the mangled path is over NAME_MAX
        source = self.root.joinpath(*(f"{index}-" + "d" * 98 for index in range(3)), "source")
        self.assertGreater(len(re.sub(r"[^A-Za-z0-9_]", "_", str(source.resolve() / "a.q"))), NAME_MAX)
        build = self.build(generator, source, conflicting=False)
        too_long = [str(path) for path in build.rglob("*") if len(path.name.encode()) > NAME_MAX]
        self.assertEqual([], too_long, "no generated file name is longer than NAME_MAX")
        for path in (build / "qo").glob("*.qo"):
            self.assertEqual(SOURCE_ID_MAX + len(".qo"), len(path.name), f"a bounded object name: {path.name}")
            self.assertRegex(path.name, r"^_h[0-9a-f]{32}_.*_source_[ab]_q\.qo$",
                             "the bounded name keeps the end of the path, with the file name")

    def test_makefiles(self):
        """An empty build directory builds with the Makefile generator, whose next target needs the token."""
        if not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        self.build("Unix Makefiles")

    def test_ninja(self):
        """An empty build directory builds with Ninja too."""
        if not shutil.which("ninja"):
            self.skipTest("ninja is required for the Ninja generator")
        self.build("Ninja")

    def test_makefiles_long_path(self):
        """Sources in a directory whose mangled path is longer than NAME_MAX build with the Makefile generator."""
        if not shutil.which("make") and not shutil.which("gmake"):
            self.skipTest("make is required for the Makefile generator")
        self.build_long_path("Unix Makefiles")

    def test_ninja_long_path(self):
        """Sources in a directory whose mangled path is longer than NAME_MAX build with Ninja."""
        if not shutil.which("ninja"):
            self.skipTest("ninja is required for the Ninja generator")
        self.build_long_path("Ninja")


if __name__ == "__main__":
    unittest.main()
