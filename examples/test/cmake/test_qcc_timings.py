"""Exercise the optional qcc rule and compiler launchers without building Qore."""

import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[3]
TIMER = ROOT / 'tools/qore-qo-timing'
SINGLE = 'qore-qo-incremental'
BATCH = 'qore-qo-batch-bootstrap'


class Timings(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.build = self.root / 'build'
        self.build.mkdir()
        self.logs = self.build / 'qcc-timings'
        self.scripts = self.build / 'scripts'
        self.driver = self.root / 'incremental'
        self.driver.write_text('#!/bin/sh\nexec "$2" compile "$3" -o "$1"\n')
        self.driver.chmod(0o700)
        self.compiler = self.root / 'fake-qcc'
        self.compiler.write_text('''#!/usr/bin/env python3
import os, sys
from pathlib import Path
if '-o' in sys.argv and not os.environ.get('FAKE_RC'):
    output = Path(sys.argv[sys.argv.index('-o') + 1])
    output.write_bytes(b'object')
sys.exit(int(os.environ.get('FAKE_RC', 0)))
''')
        self.compiler.chmod(0o700)

    def configure(self, enabled):
        # Supply the three configure-time plan files, without invoking Qore.
        plan = self.root / 'plan'
        plan.write_text('''#!/usr/bin/env python3
from pathlib import Path
import sys
folder = Path(sys.argv[-1]).parent
for name in ('direct-deps', 'build-deps', 'scc-map'):
    (folder / (name + '.cmake')).touch()
''')
        plan.chmod(0o700)
        (self.root / 'part.qc').touch()
        (self.root / 'CMakeLists.txt').write_text(f'''cmake_minimum_required(VERSION 3.19)
project(Probe NONE)
include("{ROOT}/cmake/QoreMacros.cmake")
set(QORE_CMAKE_DIR "{ROOT}/tools")
set(QORE_QCC_EXECUTABLE "{self.compiler}")
set(QORE_QCC_SOURCE_ORDER_HELPER "{plan}")
set(QORE_QCC_INCREMENTAL_HELPER "/bin/sh")
QORE_QCC_COMPILE_OBJECTS(objects GROUP Probe OUTPUT_DIR "${{CMAKE_BINARY_DIR}}/qo"
    SCRIPT_DIR "${{CMAKE_BINARY_DIR}}/scripts" SOURCES "${{CMAKE_SOURCE_DIR}}/part.qc")
''')
        subprocess.run([os.environ.get('CMAKE_EXECUTABLE', 'cmake'), '-S', self.root, '-B', self.build,
                        *(['-DQORE_QCC_TIMINGS=ON'] if enabled else [])], check=True)

    def rows(self):
        return [json.loads(line) for path in self.logs.glob('*.jsonl') for line in path.read_text().splitlines()]

    def test_generated_commands(self):
        self.configure(False)
        script = self.scripts / 'qcc-single.sh'
        self.assertNotIn('qore-qo-timing', script.read_text())
        output = self.build / 'probe.qo'
        subprocess.run(['sh', script, 'part.qc', output, ''], check=True)
        self.assertFalse(self.logs.exists())
        self.configure(True)
        # A shell stands in for the incremental wrapper and runs the generated compiler script.
        wrapper = self.scripts / ('timed-' + SINGLE)
        driver = self.build / 'driver'
        driver.write_text('sh "$1" part.qc "$2" ""\n')
        subprocess.run([wrapper, driver, script, output], check=True)
        row, = self.rows()
        self.assertEqual(row['qcc_rc'], 0)
        self.assertEqual(output.read_bytes(), b'object')

    def test_concurrent(self):
        jobs = []
        for i in range(2):
            out = self.build / f'{i}.qo'
            jobs.append(subprocess.Popen([TIMER, self.build, SINGLE, self.driver, out, TIMER, self.compiler]))
        for job in jobs:
            self.assertEqual(job.wait(), 0)
        rows = self.rows()
        self.assertEqual(len({r['run_id'] for r in rows}), 2)
        self.assertTrue(all(row['qcc_rc'] == 0 for row in rows))
        self.assertEqual({r['output'] for r in self.rows()}, {'0.qo', '1.qo'})

    def test_no_compile(self):
        subprocess.run([TIMER, self.build, SINGLE, 'true', self.build / 'same.qo'], check=True)
        row, = self.rows()
        for key in ('qcc_rc', 'qcc_start_ns', 'qcc_exit_ns', 'publish_ns', 'output_ctime', 'output_mtime'):
            self.assertIsNone(row[key])
        self.assertEqual((row['outcome'], row['rule_rc']), ('unchanged', 0))

    def test_batch_and_retry(self):
        context = self.build / 'context'
        output = self.build / 'result.qo'
        other = self.build / 'old.qo'
        other.touch()
        time.sleep(0.03)
        context.write_text(f'output={output}\noutput={other}\n')
        driver = self.root / 'driver'
        driver.write_text('''#!/bin/sh
FAKE_RC=75 "$3" compile "$4" || test $? = 75 || exit 1
"$3" compile "$4" -o "$5"
''')
        driver.chmod(0o700)
        subprocess.run([TIMER, self.build, BATCH, driver, context, self.build / 'stamp',
                        TIMER, self.compiler, output], check=True)
        first, last = self.rows()
        self.assertIsNone(first['output_ctime'])
        self.assertEqual((first['qcc_rc'], first['outcome'], last['attempt']), (75, 'retry', 2))
        self.assertEqual(last['output_ctime'], output.stat().st_ctime_ns)
        self.assertEqual(last['output_mtime'], output.stat().st_mtime_ns)
        self.assertIsNone(last['publish_ns'])
        self.assertLessEqual(first['qcc_exit_ns'], last['qcc_start_ns'])
        self.assertLessEqual(last['qcc_start_ns'], last['qcc_exit_ns'])
        self.assertLessEqual(last['qcc_exit_ns'], last['rule_end_ns'])

    def test_rename(self):
        before = self.root / 'before'
        after = self.root / 'after'
        before.touch()
        initial = before.stat()
        time.sleep(0.03)
        before.rename(after)
        self.assertEqual(initial.st_mtime_ns, after.stat().st_mtime_ns)
        if after.stat().st_ctime_ns == initial.st_ctime_ns:
            self.skipTest('filesystem did not distinguish rename time')
        self.assertGreater(after.stat().st_ctime_ns, initial.st_ctime_ns)

    def test_failure_and_unwritable(self):
        cmd = [TIMER, self.build, SINGLE, self.driver, self.build / 'fail.qo', TIMER, self.compiler]
        self.assertEqual(subprocess.call(cmd, env=dict(os.environ, FAKE_RC='42')), 42)
        row, = self.rows()
        self.assertEqual((row['qcc_rc'], row['rule_rc'], row['output_ctime']), (42, 42, None))
        self.logs.rename(self.root / 'saved')
        self.logs.touch()
        subprocess.run(cmd, check=True)
        self.assertEqual(subprocess.call(cmd, env=dict(os.environ, FAKE_RC='42')), 42)


if __name__ == '__main__':
    unittest.main()
