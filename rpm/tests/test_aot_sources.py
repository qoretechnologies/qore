# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT
from contextlib import redirect_stderr
import importlib.util
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

loader = importlib.util.spec_from_file_location("aot_sources", Path(__file__).resolve().parents[1] / "install-aot-sources.py")
sources = importlib.util.module_from_spec(loader)
loader.loader.exec_module(sources)


class SourceFixture(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / "source"
        self.buildroot = self.root / "buildroot"
        self.buildroot.mkdir()
        (self.source / "qlib/Probe").mkdir(parents=True)
        self.module = self.source / "qlib/Probe/Probe.qm"
        self.module.write_text("%modern\n")
        (self.module.parent / "method.qc").write_text("public int sub answer() { return 42; }\n")
        (self.module.parent / "icon.svg").write_text("<svg/>")
        (self.module.parent / "Probe.qmod").symlink_to("missing-build-output")
        self.prefix = "/usr/src/debug/package-1.0"
        self.destination = self.buildroot / self.prefix.lstrip("/")


class SourceInstallTest(SourceFixture):
    def install(self):
        return sources.install_sources(self.buildroot, self.prefix, ["qlib"], self.source)

    def test_sources_keep_paths_timestamps_and_contents(self):
        os.utime(self.module, (1_600_000_000, 1_600_000_000))
        self.assertEqual(2, self.install())
        installed = self.destination / "qlib/Probe/Probe.qm"
        self.assertEqual(self.module.read_bytes(), installed.read_bytes())
        self.assertEqual(self.module.stat().st_mtime_ns, installed.stat().st_mtime_ns)
        self.assertEqual(0o644, installed.stat().st_mode & 0o777)
        self.assertEqual(2, len([p for p in self.destination.rglob("*") if p.is_file()]))

    def test_source_and_destination_escapes_fail_before_copy(self):
        outside = self.root / "outside.qm"
        outside.write_text("outside")
        (self.module.parent / "escape.qm").symlink_to(outside)
        with self.assertRaisesRegex(ValueError, "inside the source root"):
            self.install()
        self.assertFalse(self.destination.exists())
        (self.module.parent / "escape.qm").unlink()
        (self.buildroot / "usr").symlink_to(self.root)
        with self.assertRaisesRegex(ValueError, "escapes the buildroot"):
            self.install()

    def test_invalid_prefix_and_missing_source_are_rejected(self):
        for prefix in (".", "/usr/src/debug", "/usr/src/debug/../escape", "/etc"):
            with self.subTest(prefix=prefix), self.assertRaises(ValueError):
                sources.install_sources(self.buildroot, prefix, ["qlib"], self.source)
        with self.assertRaisesRegex(ValueError, "Missing"):
            sources.install_sources(self.buildroot, self.prefix, ["absent"], self.source)
        self.assertFalse(self.destination.exists())

    def test_outside_directory_and_parent_components_are_rejected(self):
        outside = self.root / "empty"
        outside.mkdir()
        (self.source / "linked").symlink_to(outside)
        for name in (outside, "../empty", "linked", "qlib/../qlib"):
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "inside the source root"):
                sources.install_sources(self.buildroot, self.prefix, [name], self.source)
        self.assertFalse(self.destination.exists())

    def test_failed_replacement_preserves_previous_file(self):
        self.install()
        installed = self.destination / "qlib/Probe/Probe.qm"
        previous = installed.read_bytes()
        self.module.write_text("changed")
        with patch.object(sources.os, "replace", side_effect=OSError("write failed")):
            with self.assertRaisesRegex(OSError, "write failed"):
                self.install()
        self.assertEqual(previous, installed.read_bytes())
        self.assertFalse(list(self.destination.rglob(".qore-source-*")))


class SourceQueueTest(SourceFixture):
    """--queue validates the sources in %install, and --run-queue installs them after find-debuginfo."""

    def queue_file(self):
        return self.buildroot / sources.QUEUE_NAME

    def installed_files(self):
        return [path for path in self.destination.rglob("*") if not path.is_dir()]

    def test_queue_validates_without_installing_and_run_installs(self):
        os.utime(self.module, (1_600_000_000, 1_600_000_000))
        self.assertEqual(2, sources.queue_sources(self.buildroot, self.prefix, ["qlib"], self.source))
        self.assertTrue(self.queue_file().is_file())
        # the destination exists, so that find-debuginfo packages it also when it finds no source, but is empty
        self.assertTrue(self.destination.is_dir())
        self.assertEqual([], self.installed_files())
        # RPM rejects a buildroot whose files contain its path
        self.assertNotIn(str(self.buildroot), self.queue_file().read_text())
        self.assertEqual(2, sources.run_queue(self.buildroot))
        self.assertFalse(self.queue_file().exists())
        installed = self.destination / "qlib/Probe/Probe.qm"
        self.assertEqual(self.module.read_bytes(), installed.read_bytes())
        self.assertEqual(self.module.stat().st_mtime_ns, installed.stat().st_mtime_ns)

    def test_queue_records_absolute_source_root_and_appends(self):
        (self.source / "other").mkdir()
        (self.source / "other/Other.qm").write_text("%modern\n")
        cwd = os.getcwd()
        os.chdir(self.source)
        self.addCleanup(os.chdir, cwd)
        sources.queue_sources(self.buildroot, self.prefix, ["qlib"])
        sources.queue_sources(self.buildroot, self.prefix, ["other"])
        entries = [json.loads(line) for line in self.queue_file().read_text().splitlines()]
        self.assertEqual([["qlib"], ["other"]], [entry["sources"] for entry in entries])
        self.assertEqual({str(self.source.resolve())}, {entry["root"] for entry in entries})
        os.chdir(self.root)
        self.assertEqual(3, sources.run_queue(self.buildroot))
        self.assertTrue((self.destination / "other/Other.qm").is_file())

    def test_queue_rejects_invalid_sources_before_recording_them(self):
        for prefix, names in (("/etc", ["qlib"]), (self.prefix, ["absent"]), (self.prefix, ["../empty"])):
            with self.subTest(prefix=prefix, names=names), self.assertRaises(ValueError):
                sources.queue_sources(self.buildroot, prefix, names, self.source)
        self.assertFalse(self.queue_file().exists())

    def test_run_without_queue_does_nothing(self):
        self.assertEqual(0, sources.run_queue(self.buildroot))
        self.assertFalse(self.destination.exists())

    def test_invalid_queue_entries_fail_before_installing(self):
        valid = json.dumps({"root": str(self.source), "prefix": self.prefix, "sources": ["qlib"]})
        for entry in ("not json", "[]", json.dumps({"root": str(self.source), "prefix": self.prefix}),
                      json.dumps({"root": str(self.source), "prefix": self.prefix, "sources": []}),
                      json.dumps({"root": str(self.source), "prefix": self.prefix, "sources": [1]}),
                      json.dumps({"root": 1, "prefix": self.prefix, "sources": ["qlib"]}),
                      json.dumps({"root": str(self.source), "prefix": self.prefix, "sources": ["qlib"], "x": 1})):
            with self.subTest(entry=entry):
                self.queue_file().write_text(valid + "\n" + entry + "\n")
                with self.assertRaisesRegex(ValueError, "invalid queue entry"):
                    sources.run_queue(self.buildroot)
                self.assertFalse(self.destination.exists())
                self.assertTrue(self.queue_file().exists())

    def test_source_removed_after_queueing_fails_before_installing(self):
        (self.source / "other").mkdir()
        (self.source / "other/Other.qm").write_text("%modern\n")
        sources.queue_sources(self.buildroot, self.prefix, ["qlib"], self.source)
        sources.queue_sources(self.buildroot, self.prefix, ["other"], self.source)
        (self.source / "other/Other.qm").unlink()
        (self.source / "other").rmdir()
        with self.assertRaisesRegex(ValueError, "Missing"):
            sources.run_queue(self.buildroot)
        self.assertEqual([], self.installed_files())

    def test_command_line_queue_and_run(self):
        cwd = os.getcwd()
        os.chdir(self.source)
        self.addCleanup(os.chdir, cwd)
        sources.main(["--queue", str(self.buildroot), self.prefix, "qlib"])
        self.assertEqual([], self.installed_files())
        sources.main(["--run-queue", str(self.buildroot)])
        self.assertTrue((self.destination / "qlib/Probe/method.qc").is_file())
        self.assertFalse(self.queue_file().exists())
        sources.main([str(self.buildroot), self.prefix, "qlib"])
        self.assertFalse(self.queue_file().exists())
        with self.assertRaises(SystemExit), redirect_stderr(io.StringIO()):
            sources.main(["--run-queue"])


if __name__ == "__main__":
    unittest.main()
