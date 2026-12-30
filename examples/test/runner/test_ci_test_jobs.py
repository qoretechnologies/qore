#!/usr/bin/env python3
"""The Linux CI test jobs run as many tests at a time as the CPU and memory limits of their pod allow.

qore_ci_test_jobs (examples/test/docker_test/ci-resource-report.sh) reads the limits from a cgroup directory, which
the cases make (cgroup v2 and v1), and the number of CPUs online, which they give; the test scripts of the Linux jobs
give the number it prints to run_tests.sh as QORE_TEST_JOBS.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_ci_required_status import ci_blocks  # noqa: E402

ROOT = Path(__file__).resolve().parents[3]
REPORT = ROOT / "examples/test/docker_test/ci-resource-report.sh"


class CiTestJobsTest(unittest.TestCase):
    def jobs(self, cpus, files, env=None):
        with tempfile.TemporaryDirectory(prefix="qore-ci-test-jobs-") as directory:
            for name, value in files.items():
                path = Path(directory) / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(value + "\n")
            # the test scripts of the jobs source the report under set -e
            result = subprocess.run(["sh", "-c", 'set -e; . "$1"; jobs=$(qore_ci_test_jobs "$2" "$3"); echo "$jobs"',
                                     "sh", str(REPORT),
                                     str(cpus), directory], env=env or {}, capture_output=True, text=True,
                                    timeout=60)
            self.assertEqual(0, result.returncode, result.stderr)
            self.assertEqual("", result.stderr)
            return int(result.stdout)

    def test_missing_and_partial_cgroup_files(self):
        # a pod that shows neither cpu.max nor the cgroup v1 files (the CI pods of pipeline 63612): the CPUs online,
        # at most 4, and no failure under set -e
        self.assertEqual(4, self.jobs(32, {}))
        self.assertEqual(2, self.jobs(2, {}))
        # cgroup v1 with only some of the files
        self.assertEqual(3, self.jobs(32, {"cpu/cpu.cfs_quota_us": "250000", "cpu/cpu.cfs_period_us": "100000"}))

    def test_cgroup_v2(self):
        gib = 1024 ** 3
        # the CPU quota, rounded up
        self.assertEqual(3, self.jobs(32, {"cpu.max": "250000 100000", "memory.max": str(16 * gib)}))
        # the memory limit: 1536 MB per test
        self.assertEqual(2, self.jobs(32, {"cpu.max": "400000 100000", "memory.max": str(3 * gib + 1)}))
        # no limits: the CPUs online, at most 4
        self.assertEqual(4, self.jobs(32, {"cpu.max": "max 100000", "memory.max": "max"}))
        self.assertEqual(2, self.jobs(2, {"cpu.max": "max 100000", "memory.max": "max"}))
        # never less than one
        self.assertEqual(1, self.jobs(32, {"cpu.max": "50000 100000", "memory.max": str(gib)}))

    def test_cgroup_v1(self):
        gib = 1024 ** 3
        self.assertEqual(2, self.jobs(8, {"cpu/cpu.cfs_quota_us": "200000", "cpu/cpu.cfs_period_us": "100000",
                                          "memory/memory.limit_in_bytes": str(8 * gib)}))
        # -1 and the huge number of v1 are no limits
        self.assertEqual(3, self.jobs(3, {"cpu/cpu.cfs_quota_us": "-1", "cpu/cpu.cfs_period_us": "100000",
                                          "memory/memory.limit_in_bytes": "9223372036854771712"}))

    def test_no_cgroup_files(self):
        self.assertEqual(4, self.jobs(16, {}))
        self.assertEqual(1, self.jobs(1, {}))

    def test_settings(self):
        gib = 1024 ** 3
        files = {"cpu.max": "max 100000", "memory.max": str(8 * gib)}
        self.assertEqual(8, self.jobs(32, files, {"QORE_CI_MAX_TEST_JOBS": "16", "QORE_CI_TEST_JOB_MEMORY_MB": "1024"}))
        self.assertEqual(1, self.jobs(32, files, {"QORE_CI_TEST_JOB_MEMORY_MB": "8192"}))

    def test_container_limits_in_a_host_cgroup_mount(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "cgroup.controllers").touch()
            group = root / "pod" / "build"
            group.mkdir(parents=True)
            (group / "cpu.max").write_text("400000 100000\n")
            proc = root / "proc-cgroup"
            for path, want in (("/pod/build", group), ("/", root), ("/absent", root), ("/pod/../pod/build", root)):
                with self.subTest(path=path):
                    proc.write_text(f"0::{path}\n")
                    result = subprocess.run(["sh", "-ec", '. "$1"; qore_ci_cgroup "$2" "$3"', "sh", str(REPORT),
                                             str(root), str(proc)], check=True, capture_output=True, text=True)
                    self.assertEqual(str(want), result.stdout.strip())

    @unittest.skipUnless(Path("/sys/fs/cgroup/cgroup.controllers").is_file(), "requires cgroup v2")
    def test_resource_report_reads_events_from_the_same_container_as_the_limits(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / "memory.events").write_text("oom_kill 12345\n")
            (root / "cpu.stat").write_text("usage_usec 54321\n")
            result = subprocess.run(["sh", "-ec",
                                     '. "$1"; qore_ci_cgroup() { echo "$container"; }; '
                                     'container=$2; qore_ci_resource_report test', "sh", str(REPORT), directory],
                                    check=True, capture_output=True, text=True)
            self.assertIn("cgroup.cpu.stat=usage_usec 54321", result.stdout.splitlines())
            self.assertIn("cgroup.memory.events=oom_kill 12345", result.stdout.splitlines())

    def test_alpine_arm64_build_can_use_eight_cpus(self):
        _, blocks = ci_blocks()
        build = blocks["build-alpine-arm64"]
        self.assertIn('    KUBERNETES_CPU_REQUEST: "6"', build)
        self.assertIn('    KUBERNETES_CPU_LIMIT: "8"', build)
        self.assertIn('    MAKE_JOBS: "8"', build)
        self.assertIn('    KUBERNETES_MEMORY_REQUEST: "16Gi"', build)
        self.assertIn('    KUBERNETES_MEMORY_LIMIT: "24Gi"', build)

    def test_tsan_job_runs_six_tests_at_a_time(self):
        _, blocks = ci_blocks()
        self.assertIn('    QORE_CI_MAX_TEST_JOBS: "6"', blocks["test-tsan-ubuntu-amd64"])
        self.assertFalse([line for line in blocks["test-tsan-ubuntu-amd64"] if "KUBERNETES_MEMORY" in line])
        script = (REPORT.parent / "test-tsan.sh").read_text()
        # the two tests whose qcc needs the most memory never run beside each other
        for name in ("ir/AOTStaticModuleMetadata.qtest", "qore/threads/frame-check-qcc-o3.qtest"):
            text = (ROOT / "examples/test" / name).read_text()
            self.assertRegex(text, r"(?m)^# test-parallel: serial - ")
        self.assertIn('QORE_TEST_JOBS="${QORE_TEST_JOBS:-$(qore_ci_test_jobs)}"', script)
        # the peak of the memory is printed after the tests, also when one of them failed
        self.assertLess(script.index("./run_tests.sh ${TSAN_TESTS}"),
                        script.index('qore_ci_resource_report "after the tests"'))
        self.assertLess(script.index('qore_ci_resource_report "after the tests"'),
                        script.index("qore_ci_suites_summary || TEST_RC=1"))

    def test_parallel_linux_jobs_fit_the_runner_budget(self):
        text, blocks = ci_blocks()
        # A job-only variable cannot identify a pipeline when GitLab expands resource groups.
        self.assertNotRegex(text, r"(?m)^\s*resource_group:.*\bCI_PIPELINE_ID\b")
        jobs = {}
        for name, block in blocks.items():
            parallel = re.search(r"(?m)^  parallel: (\d+)$", block)
            if name.startswith("test-") and name != "test-macos" and parallel:
                self.assertIn("  extends: .parallel-tests\n", block, name)
                jobs[name] = int(parallel[1])
                if name.endswith("-arm64"):
                    self.assertIn('    QORE_CI_MAX_TEST_JOBS: "6"', block)
                    # part 2/2 runs when the macOS jobs on the same host have usually ended; the export comes before the
                    # tests
                    export = "    - if [ \"$CI_NODE_INDEX\" = 2 ]; then export QORE_CI_MAX_TEST_JOBS=8; fi\n"
                    self.assertIn(export, block)
                    self.assertLess(block.index(export), block.index("    - test/docker_test/test-"))
        self.assertEqual({"test-ubuntu-amd64": 4, "test-alpine-amd64": 4, "test-tiered-ubuntu-amd64": 2,
                          "test-jit-ubuntu-amd64": 2, "test-ir-ubuntu-amd64": 2,
                          "test-ubuntu-arm64": 2, "test-alpine-arm64": 2}, jobs)
        # 14 amd64 shards, TSan and one shared AST/perf slot leave four slots for the build-system matrix.
        for job in ("test-ast-ubuntu-amd64", "test-perf"):
            self.assertIn('  resource_group: "ast-perf-$CI_PIPELINE_IID"', blocks[job])
        for job in ("test-ast-ubuntu-amd64", "test-tsan-ubuntu-amd64",
                    "test-cmake-alpine-amd64", "test-cmake-ubuntu-amd64"):
            self.assertIn("  extends: .parallel-tests\n", blocks[job])
        template = blocks[".parallel-tests"]
        self.assertIn("  extends: .not-nightly\n", template)
        self.assertIn('    KUBERNETES_CPU_REQUEST: "4"', template)
        self.assertIn('    KUBERNETES_CPU_LIMIT: "8"', template)
        self.assertIn('    QORE_CI_MAX_TEST_JOBS: "8"', template)
        env = {"QORE_CI_MAX_TEST_JOBS": "8"}
        self.assertEqual(8, self.jobs(32, {}, env))
        self.assertEqual(4, self.jobs(32, {"cpu.max": "400000 100000"}, env))
        self.assertEqual(5, self.jobs(32, {"memory.max": str(8 * 1024 ** 3)}, env))

    def test_linux_test_jobs_run_tests_in_parallel(self):
        # the test scripts of the Linux jobs set QORE_TEST_JOBS from the pod's limits and give it to run_tests.sh,
        # which they run as another user with an environment of its own
        for script in ("test-ubuntu.sh", "test-alpine.sh"):
            with self.subTest(script=script):
                source = (ROOT / "examples/test/docker_test" / script).read_text()
                self.assertIn('QORE_TEST_JOBS="${QORE_TEST_JOBS:-$(qore_ci_test_jobs)}"', source)
                run = source[source.index("QORE_TEST_JOBS=\"${QORE_TEST_JOBS:-"):]
                run = run[:run.index("./run_tests.sh")]
                self.assertRegex(run, r'gosu qore:qore env \\\n(.*\\\n)*    QORE_TEST_JOBS="\$\{QORE_TEST_JOBS\}" \\\n')


if __name__ == "__main__":
    unittest.main()
