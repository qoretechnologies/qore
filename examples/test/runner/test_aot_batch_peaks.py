"""Exercise the batch memory sampler with deterministic readings and no sleeps."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


class BatchPeaks(unittest.TestCase):
    def test_phase_boundaries(self):
        root = Path(__file__).resolve().parents[3]
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not shutil.which(compiler[0]):
            self.skipTest("C++ compiler unavailable")
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "peaks"
            subprocess.run([*compiler, "-std=c++17", "-pthread", "-I", root / "include",
                            root / "test/cpp/aot-batch-peaks.cpp", "-o", exe], check=True)
            subprocess.run([exe, Path(work) / "report"], check=True, timeout=30)


if __name__ == "__main__":
    unittest.main()
