"""The JIT compile-cost tool (tools/perf/jitcost/jitcost.sh, qore#8142) gives the instructions per statement of a
build at each JIT optimization level, or of a build and a base build with the delta.  A stand-in valgrind reports
instructions that depend only on the size of the probe that it is given, so the arithmetic and the output are checked
without valgrind or a build."""

import os
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools/perf/jitcost/jitcost.sh"

# reports 1000 + 100 * the number of lines of the probe (the last argument) as the run's instruction count, as
# callgrind writes it to stderr; with FAIL set, it reports nothing
STAND_IN = """#!/bin/sh
for a in "$@"; do last=$a; done
if [ -n "$FAIL" ]; then
    echo "valgrind: failed" >&2
    exit 1
fi
n=$(wc -l < "$last")
echo "==1== Collected : $((1000 + 100 * n))" >&2
"""


class JitCostToolTest(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="jitcost-test-"))
        self.valgrind = self.tmp / "valgrind"
        self.valgrind.write_text(STAND_IN)
        self.valgrind.chmod(self.valgrind.stat().st_mode | stat.S_IXUSR)
        self.addCleanup(subprocess.run, ["rm", "-rf", str(self.tmp)], check=False)

    def run_tool(self, args, **env):
        e = dict(os.environ, JITCOST_VALGRIND=str(self.valgrind), TMPDIR=str(self.tmp))
        e.pop("JITCOST_WRAP", None)
        e.update(env)
        return subprocess.run(["sh", str(TOOL)] + [str(a) for a in args], env=e, capture_output=True, text=True)

    def test_one_build(self):
        # every statement of the probe is one line: 100 instructions per statement at every level
        p = self.run_tool(["/no/build"])
        self.assertEqual(0, p.returncode, p.stderr)
        self.assertEqual(["L0 100", "L1 100", "L2 100", "L3 100"], p.stdout.splitlines())

    def test_two_builds(self):
        p = self.run_tool(["/no/new", "/no/base"], LEVELS="0 3")
        self.assertEqual(0, p.returncode, p.stderr)
        self.assertEqual(["L0 100 100 0", "L3 100 100 0"], p.stdout.splitlines())

    def test_probe_sizes(self):
        p = self.run_tool(["/no/build"], LEVELS="2", JITCOST_N0="6", JITCOST_N1="18")
        self.assertEqual(0, p.returncode, p.stderr)
        self.assertEqual(["L2 100"], p.stdout.splitlines())

    def test_failed_run(self):
        p = self.run_tool(["/no/build"], LEVELS="0", FAIL="1")
        self.assertEqual(1, p.returncode)
        self.assertEqual(["L0 -"], p.stdout.splitlines())
        self.assertIn("the run of /no/build at level 0", p.stderr)

    def test_usage_errors(self):
        self.assertEqual(2, self.run_tool([]).returncode)
        self.assertEqual(2, self.run_tool(["/a", "/b", "/c"]).returncode)
        self.assertEqual(2, self.run_tool(["/a"], JITCOST_N0="48", JITCOST_N1="24").returncode)
        self.assertEqual(2, self.run_tool(["/a"], JITCOST_N0="x").returncode)
        self.assertEqual(2, self.run_tool(["/a"], LEVELS="0 4").returncode)


if __name__ == "__main__":
    unittest.main()
