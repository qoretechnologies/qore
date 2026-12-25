# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Publication after other qcc targets write their depfiles (qore#9854)."""

import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


TOOLS = Path(__file__).resolve().parents[3] / "tools"
QORE = os.environ.get("QORE_BINARY") or shutil.which("qore")


@unittest.skipUnless(QORE and os.name == "posix", "requires qore and the POSIX build driver")
class GraphRetryTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name).resolve()
        self.context = self.root / ".qcc-context"
        names = "abcde"
        lines = ["format=1", "kind=qcc-object-group", "group=graph-retry"]
        for name in names:
            src = self.root / f"{name}.qc"
            src.write_text(f'%new-style\nstring sub {name}Func() {{ return "{name}"; }}\n')
            lines.append(f"input={src}")
            (self.root / f"{name}.qo.d").write_text(f"{self.root}/{name}.qo.stamp: {src}\n")
        lines.extend(f"output={self.root}/{name}.qo" for name in names)
        self.context.write_text("\n".join(lines) + "\n")
        self.script = self.root / "qcc-single.sh"
        self.calls = self.root / "calls"
        self.env = {k: v for k, v in os.environ.items() if not k.startswith("QORE_QCC_")}
        # qore-qo-incremental invokes qore-qo-source-order, which requires the json binary module from the build tree
        # that QORE belongs to (clean OBS/Launchpad build roots have no installed Qore in the system module path).
        build_dir = Path(QORE).resolve().parent
        module_dirs = sorted(p for p in (build_dir / "modules").glob("*/") if p.is_dir())
        if self.env.get("QORE_MODULE_DIR"):
            module_dirs.extend(Path(p) for p in self.env["QORE_MODULE_DIR"].split(os.pathsep) if p)
        if module_dirs:
            self.env["QORE_MODULE_DIR"] = os.pathsep.join(map(str, module_dirs))
        self.env.update(QORE_QCC_QORE_EXECUTABLE=QORE, QORE_QCC_PLANNED_STALE="1",
                        QORE_QCC_PREREQUISITES_READY="1")

    def build(self, changes):
        # Between the real plan and publication, s edits the source and each
        # other letter toggles that neighbour's edge to a.
        self.calls.write_text("")
        self.script.write_text("""set -eu
cd "$(dirname "$2")"
echo "$2" >> calls
n=$(awk 'END { print NR }' calls)
name=$(printf '%s' "$CHANGES" | cut -c "$n")
if [ "$name" = s ]; then
    echo "# edited" >> "$1"
elif [ -n "$name" ]; then
    dep="$name.qo.d"
    if grep -q compile-contract "$dep"; then
        echo "$PWD/$name.qo.stamp: $PWD/$name.qc" > "$dep"
    else
        echo "$PWD/$name.qo.stamp: $PWD/$name.qc $PWD/a.qo.compile-contract.stamp" > "$dep"
    fi
fi
for suffix in '' .status.json .content.stamp .compile-contract.stamp .aggregate-contract.stamp \
        .stamp .source.manifest.json .source-parse-defines; do
    echo compiled > "$2$suffix"
done
echo '{"source_parse_defines":[]}' > "$2.idx.json"
""")
        return subprocess.run([TOOLS / "qore-qo-incremental", self.root / "e.qo",
                               self.root / "e.qc", self.script], env=dict(self.env, CHANGES=changes),
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=60)

    def edit_after_transition(self, *, once=False):
        # The lock helper returns only after the locked attempt has finished.
        # Edit the source then, before the driver resolves the next plan.
        wrapper = self.root / "qore-wrapper"
        wrapper.write_text("""#!/bin/sh
"$REAL_QORE" "$@"
rc=$?
if [ "$1" = "$LOCK_TOOL" ] && [ "$rc" = 76 ]; then
    if [ "$EDIT_MODE" = always ] || [ ! -e "$5.edits" ]; then
        echo '# changed between attempts' >> "$5" || exit 1
        echo edited >> "$5.edits" || exit 1
    fi
fi
exit "$rc"
""")
        wrapper.chmod(0o755)
        self.env.update(QORE_QCC_QORE_EXECUTABLE=str(wrapper), REAL_QORE=QORE,
                        LOCK_TOOL=str(TOOLS / "qore-qo-lock"), EDIT_MODE="once" if once else "always")

    def test_source_churn_between_transitions(self):
        self.edit_after_transition()
        result = self.build("b" * 12)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("something other than this build", result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 3)
        self.assertFalse(list((self.root / ".qcc-scc").glob("*.generation.json")))

    def test_one_edit_between_transitions(self):
        self.edit_after_transition(once=True)
        result = self.build("bbb")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 4)
        self.assertEqual((self.root / "e.qc.edits").read_text(), "edited\n")

    def check_two_edits(self, changes):
        self.edit_after_transition(once=True)
        result = self.build(changes)
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("something other than this build", result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), len(changes))

    def test_edit_between_attempts_then_during_compile(self):
        self.check_two_edits("bs")

    def test_edit_during_compile_then_between_attempts(self):
        self.check_two_edits("sbb")

    def test_settling_graph(self):
        result = self.build("bcd")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 4)
        record, = (self.root / ".qcc-scc").glob("*.generation.json")
        parallel = json.loads(record.read_text())
        record.unlink()
        # Serial order: all three neighbours have already published their depfiles.
        result = self.build("")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 1)
        serial = json.loads(record.read_text())
        for key in ("graph_generation", "generation", "scc"):
            self.assertEqual(parallel[key], serial[key])

    def test_repeated_graph(self):
        result = self.build("bbbbbbbb")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("repeated dependency graph transition", result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 3)
        self.assertFalse(list((self.root / ".qcc-scc").glob("*.generation.json")))

    def test_graph_changes_and_source_edit(self):
        # The same graph can be rejected again with different source inputs.
        result = self.build("bbsb")
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 5)

    def test_source_retry_stays_bounded(self):
        result = self.build("sbs")
        self.assertNotEqual(result.returncode, 0, result.stdout)
        self.assertIn("something other than this build", result.stdout)
        self.assertEqual(len(self.calls.read_text().splitlines()), 3)


if __name__ == "__main__":
    unittest.main()
