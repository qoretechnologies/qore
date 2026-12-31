"""Check which modules a script object uses when the main object is absent."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

if __package__:
    from .build_tools import build_tool
else:
    from build_tools import build_tool

ROOT = Path(__file__).resolve().parents[3]


class MemberOwners(unittest.TestCase):
    def setUp(self):
        self.qcc = build_tool(ROOT, "qcc", "QORE_QCC_EXECUTABLE")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.env = dict(os.environ, QORE_MODULE_DIR=str(self.root), QORE_MODULE_DIR_ONLY="1")
        self.env.pop("QORE_AOT_TRACE_MEMBER_OWNERS", None)
        self.write("Provider.qm", '''%modern
module Provider { version = "1.0"; desc = "fixture"; author = "Qore"; license = "MIT"; }
public namespace Sample {
    public class Base { int value() { return 7; } }
    public const Offset = 42;
}
''')
        self.main = self.write("main.qc", "%modern\n%requires Provider\npublic class Main {}\n")
        self.other = self.write("other.qc", "%modern\npublic class Other {}\n")

    def write(self, name, text):
        path = self.root / name
        path.write_text(text)
        return path

    def compile(self, *args, trace=True):
        env = self.env.copy()
        if trace:
            env["QORE_AOT_TRACE_MEMBER_OWNERS"] = "1"
        result = subprocess.run([self.qcc, "-c", "--parse-option=PO_MODERN", *args],
                                env=env, capture_output=True, text=True, cwd=self.root, timeout=120)
        self.assertEqual(0, result.returncode, result.stdout + result.stderr)
        return [json.loads(line.removeprefix("qcc-owner "))
                for line in result.stderr.splitlines() if line.startswith("qcc-owner ")]

    def test_compare_preloaded_members(self):
        derived = self.write("derived.qc", "%modern\npublic namespace Sample { public class Derived inherits Base {} }\n")
        output = self.root / "obj"
        output.mkdir()
        rows = self.compile(f"--output-dir={output}", self.main, derived, self.other)
        log = self.root / "trace.log"

        def report(name, events, *args):
            log.write_text("".join("qcc-owner " + json.dumps(row) + "\n" for row in events))
            path = self.root / name
            result = subprocess.run([sys.executable, Path(__file__).with_name("qcc_member_owners.py"),
                                     "--qcc", self.qcc, *args, log, output, path],
                                    cwd=self.root, env=self.env, capture_output=True, text=True, timeout=120)
            self.assertEqual(0, result.returncode, result.stderr)
            return {Path(row["source"]).name: row for row in map(json.loads, path.read_text().splitlines())}

        measured = report("measured", rows, "--main", self.main)
        self.assertEqual(["main"], measured["main.qc"]["full"])
        self.assertEqual(["Provider"], measured["derived.qc"]["reads"])
        self.assertFalse(measured["derived.qc"]["full"])
        self.assertFalse(measured["other.qc"]["reads"])
        self.assertIn("Provider", measured["other.qc"]["requests"])
        incomplete = report("incomplete", [row for row in rows if row["event"] != "use"])
        self.assertEqual(["Provider"], incomplete["derived.qc"]["missing"])
        self.assertIn("missing owner", incomplete["derived.qc"]["full"])
        self.assertTrue(all("no main" in row["full"] for row in incomplete.values()))

    def test_function_and_default(self):
        provider = self.root / "Provider.qm"
        provider.write_text(provider.read_text().replace("public const Offset", "public int sub getOffset() { return 7; }\n    public const Offset"))
        fn = self.write("function.qc", "%modern\npublic int sub callProvider() { return Sample::getOffset(); }\n")
        default = self.write("default.qc", "%modern\npublic int sub useDefault(int x = Sample::getOffset()) { return x; }\n")
        output = self.root / "obj"
        output.mkdir()
        rows = self.compile(f"--output-dir={output}", self.main, fn, default, self.other)
        uses = {Path(r["source"]).name for r in rows if r["event"] == "use" and r["module"] == "Provider"}
        for name in (fn.name, default.name):
            with self.subTest(name=name):
                self.assertIn(name, uses)
        self.assertNotIn(self.other.name, uses)
        preload = self.root / "preload"
        preload.mkdir()
        obj, = output.glob("*default_qc.qo")
        shutil.copyfile(obj, preload / obj.name)
        rows = self.compile("-L", preload, "-o", self.root / "probe.qo", self.other)
        self.assertIn("Provider", {r["module"] for r in rows if r["event"] == "read"})

    def test_hash_type(self):
        provider = self.root / "Provider.qm"
        provider.write_text(provider.read_text().replace("public const Offset", "public hashdecl Row { int id; }\n    public const Offset"))
        typed = self.write("typed.qc", "%modern\npublic hash<Sample::Row> sub takeRow(hash<Sample::Row> r) { return r; }\n")
        output = self.root / "obj"
        output.mkdir()
        rows = self.compile(f"--output-dir={output}", self.main, typed, self.other)
        uses = {Path(r["source"]).name for r in rows if r["event"] == "use" and r["module"] == "Provider"}
        with self.subTest(phase="emit"):
            self.assertIn(typed.name, uses)
            self.assertNotIn(self.other.name, uses)
        preload = self.root / "preload"
        preload.mkdir()
        obj, = output.glob("*typed_qc.qo")
        shutil.copyfile(obj, preload / obj.name)
        rows = self.compile("-L", preload, "-o", self.root / "probe.qo", self.other)
        self.assertIn("Provider", {r["module"] for r in rows if r["event"] == "read"})

    def test_plugin_type(self):
        self.env["QORE_MODULE_DIR"] = os.pathsep.join(filter(None, (str(self.root), os.getenv("QORE_MODULE_DIR"))))
        if not os.getenv("QORE_MODULE_DIR_ONLY"):
            self.env.pop("QORE_MODULE_DIR_ONLY")
        self.main.write_text("%modern\n%requires reflection\npublic class Main {}\n")
        use = self.write("typed.qc", "%modern\npublic class Typed { Reflection::Type take(Reflection::Type arg)"
                         " { return arg; } }\n")
        output = self.root / "obj"
        output.mkdir()
        rows = self.compile(f"--output-dir={output}", self.main, use, self.other)
        self.assertIn(("typed.qc", "reflection"),
                      {(Path(r["source"]).name, r["module"]) for r in rows if r["event"] == "use"})
        preload = self.root / "preload"
        preload.mkdir()
        obj, = output.glob("*typed_qc.qo")
        shutil.copyfile(obj, preload / obj.name)
        rows = self.compile("-L", preload, "-o", self.root / "probe.qo", self.other)
        self.assertIn("reflection", {r["module"] for r in rows if r["event"] == "read"})

    def test_reexport_and_signature(self):
        self.write("Facade.qm", '%modern\n%requires(reexport) Provider\n'
                   'module Facade { version = "1.0"; desc = "fixture"; author = "Qore"; license = "MIT"; }\n')
        self.main.write_text("%modern\n%requires Facade\npublic class Main {}\n")
        use = self.write("use.qc", "%modern\npublic class Use { Sample::Base echo(Sample::Base arg) { return arg; } }\n")
        output = self.root / "obj"
        output.mkdir()
        rows = self.compile(f"--output-dir={output}", self.main, use, self.other)
        self.assertIn(("use.qc", "Provider"),
                      {(Path(r["source"]).name, r["module"]) for r in rows if r["event"] == "use"})
        preload = self.root / "preload"
        preload.mkdir()
        obj, = output.glob("*use_qc.qo")
        shutil.copyfile(obj, preload / obj.name)
        rows = self.compile("-L", preload, "-o", self.root / "probe.qo", self.other)
        self.assertIn("Facade", {r["module"] for r in rows if r["event"] == "request"})
        self.assertIn("Provider", {r["module"] for r in rows if r["event"] == "read"})

    def test_member_without_main(self):
        derived = self.write("derived.qc", "%modern\npublic namespace Sample { public class Derived inherits Base {} }\n")
        folded = self.write("folded.qc", "%modern\npublic const Answer = Sample::Offset + 1;\n")
        output = self.root / "obj"
        output.mkdir()
        args = [f"--output-dir={output}", self.main, derived, folded, self.other]

        def objects():
            return {p.name: p.read_bytes() for p in output.glob("*.qo")}

        self.assertFalse(self.compile(*args, trace=False))
        reference = objects()
        self.assertEqual(4, len(reference))
        rows = self.compile(*args)
        self.assertEqual(reference, objects())
        uses = {(Path(r["source"]).name, r["module"]) for r in rows if r["event"] == "use"}
        self.assertIn(("derived.qc", "Provider"), uses)
        self.assertIn(("folded.qc", "Provider"), uses)
        self.assertNotIn(("other.qc", "Provider"), uses)

        probe = self.write("probe.qc", "%modern\npublic class Probe {}\n")
        for member in ("derived", "other"):
            with self.subTest(member=member):
                preload = self.root / member
                preload.mkdir()
                obj, = output.glob(f"*{member}_qc.qo")
                shutil.copyfile(obj, preload / obj.name)
                rows = self.compile("-L", preload, "-o", self.root / f"{member}.qo", probe)
                requests = {r["module"] for r in rows if r["event"] == "request"}
                reads = {r["module"] for r in rows if r["event"] == "read"}
                self.assertIn("Provider", requests)
                self.assertEqual(member == "derived", "Provider" in reads)


if __name__ == "__main__":
    unittest.main()
