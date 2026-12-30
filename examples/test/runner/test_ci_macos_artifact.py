"""Round-trip the macOS build archive in a fresh checkout with a real Ninja graph."""

import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "docker_test" / "macos-build-artifact.sh"


def tar_writes_pax():
    """The script runs on macOS only; the tar of BusyBox (Alpine) has no --format option"""
    return bool(shutil.which("tar")) and subprocess.run(
        ["tar", "--format", "pax", "-cf", os.devnull, SCRIPT.name], cwd=SCRIPT.parent,
        stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0


@unittest.skipUnless(all(shutil.which(tool) for tool in ("git", "ninja", "bash", "cmake")) and tar_writes_pax(),
                     "needs Git, CMake, Ninja and a tar that writes the pax format")
class MacosArtifactTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.env = dict(os.environ, CI_COMMIT_SHA="a" * 40)
        subprocess.run(["git", "init", "-q"], cwd=self.root, check=True)
        (self.root / "source").write_text("source")
        subprocess.run(["git", "add", "source"], cwd=self.root, check=True)
        build = self.root / "build"
        build.mkdir()
        (build / "before-configure").touch()
        # Exercise the build job's generator options. CONFIGURE_DEPENDS adds a forced glob
        # check to a normal Ninja graph even when the checkout has not changed.
        driver = SCRIPT.with_name("test-macos.sh").read_text()
        options = shlex.split(driver.split("generator=(", 1)[1].split(")", 1)[0])
        (self.root / "CMakeLists.txt").write_text(
            "cmake_minimum_required(VERSION 3.16)\nproject(restore NONE)\n"
            'file(GLOB inputs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/source")\n'
            'add_custom_command(OUTPUT qpp COMMAND cp ${inputs} qpp DEPENDS ${inputs})\n'
            "add_custom_command(OUTPUT qore qcc COMMAND cp qpp qore COMMAND cp qpp qcc DEPENDS qpp)\n"
            "add_custom_target(tools ALL DEPENDS qore qcc)\n")
        subprocess.run(["cmake", *options, ".."], cwd=build, check=True, stdout=subprocess.PIPE)
        subprocess.run(["ninja", "qore", "qcc"], cwd=build, check=True, stdout=subprocess.PIPE)
        (build / "qore").chmod(0o755)
        (build / "libqore.1.dylib").touch()
        (build / "libqore.dylib").symlink_to("libqore.1.dylib")
        (build / "sample.qmod").write_bytes(b"module")
        (self.root / "qlib").mkdir()
        self.link = self.root / "qlib" / "sample.qmod"
        self.link.symlink_to("../build/sample.qmod")
        nested = build / "qlib-qmod" / "Nested" / "Nested.qmod"
        nested.parent.mkdir(parents=True)
        nested.write_bytes(b"nested")
        self.nested = self.root / "qlib" / "Nested" / "Nested.qmod"
        self.nested.parent.mkdir()
        self.nested.symlink_to(nested)
        self.action("pack")
        build.rename(self.root / "original")
        self.link.unlink()
        self.nested.unlink()
        (self.root / "source").touch()

    def action(self, mode, success=True):
        result = subprocess.run(["bash", str(SCRIPT), mode], cwd=self.root, env=self.env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.assertEqual(success, result.returncode == 0, result.stdout)
        return result.stdout

    def test_restore(self):
        output = self.action("unpack")
        self.assertIn("ninja: no work to do.", output)
        self.assertIn("runtime, compiler and module hashes", output)
        self.assertTrue(self.nested.is_symlink())
        self.assertEqual(b"nested", self.nested.read_bytes())
        self.assertTrue(self.link.is_symlink())
        self.assertEqual(b"module", self.link.read_bytes())
        self.assertTrue(os.access(self.root / "build" / "qore", os.X_OK))

    def test_missing_qpp_is_not_rebuilt(self):
        self.action("unpack")
        qpp = self.root / "build" / "qpp"
        qpp.unlink()
        self.action("pack")
        self.assertIn("would rebuild qpp", self.action("unpack", False))
        self.assertFalse(qpp.exists())

    def test_other_commit(self):
        self.env["CI_COMMIT_SHA"] = "b" * 40
        self.assertIn("path or commit differs", self.action("unpack", False))

    def test_unexpected_module(self):
        (self.root / "build").mkdir()
        (self.root / "build" / "extra.qmod").touch()
        self.assertIn("qmod count mismatch: expected 4, found 5", self.action("unpack", False))

    def test_retry_one_shard_from_the_same_archive(self):
        self.action("unpack")
        (self.root / "build").rename(self.root / "first-run")
        self.nested.unlink()
        self.link.unlink()
        self.assertIn("runtime, compiler and module hashes", self.action("unpack"))
        self.assertEqual(b"nested", self.nested.read_bytes())

    def test_wrong_runtime_checksum_stops_before_ninja(self):
        self.action("unpack")
        self.nested.write_bytes(b"changed")
        self.repack()
        output = self.action("unpack", False)
        self.assertIn("runtime.sha256", output)
        self.assertNotIn("ninja: no work to do.", output)

    def test_missing_archive(self):
        for archive in self.root.glob("macos-build.tar.*"):
            archive.unlink()
        self.action("unpack", False)

    def test_missing_nested_link(self):
        # Simulate the old archive, which carried the module but omitted its nested link.
        self.action("unpack")
        self.nested.unlink()
        self.repack()
        self.assertIn("qmod count mismatch: expected 4, found 3", self.action("unpack", False))

    def repack(self):
        subprocess.run(["tar", "-czf", "macos-build.tar.gz", "build", "qlib"], cwd=self.root, check=True)
        (self.root / "macos-build.tar.zst").unlink(missing_ok=True)
