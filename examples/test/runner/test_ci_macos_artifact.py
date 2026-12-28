"""Round-trip the macOS trial archive in a fresh checkout with a real Ninja graph."""

import os
from pathlib import Path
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


@unittest.skipUnless(all(shutil.which(tool) for tool in ("git", "ninja", "bash")) and tar_writes_pax(),
                     "needs Git, Ninja and a tar that writes the pax format")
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
        (build / "build.ninja").write_text(
            "rule copy\n  command = cp $in $out\nbuild qpp: copy ../source\n"
            "build qore: copy qpp\nbuild qcc: copy qpp\n")
        subprocess.run(["ninja", "qore", "qcc"], cwd=build, check=True, stdout=subprocess.PIPE)
        (build / "qore").chmod(0o755)
        (build / "libqore.1.dylib").touch()
        (build / "libqore.dylib").symlink_to("libqore.1.dylib")
        (build / "sample.qmod").write_bytes(b"module")
        (self.root / "qlib").mkdir()
        self.link = self.root / "qlib" / "sample.qmod"
        self.link.symlink_to("../build/sample.qmod")
        self.action("pack")
        build.rename(self.root / "original")
        self.link.unlink()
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
        self.assertTrue(self.link.is_symlink())
        self.assertEqual(b"module", self.link.read_bytes())
        self.assertTrue(os.access(self.root / "build" / "qore", os.X_OK))

    def test_other_commit(self):
        self.env["CI_COMMIT_SHA"] = "b" * 40
        self.assertIn("path or commit differs", self.action("unpack", False))

    def test_unexpected_module(self):
        (self.root / "build").mkdir()
        (self.root / "build" / "extra.qmod").touch()
        self.assertIn("extra.qmod", self.action("unpack", False))
