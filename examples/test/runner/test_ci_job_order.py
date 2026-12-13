#!/usr/bin/env python3
"""The CI build and test stages define their longest / critical-path amd64 jobs first (qore#8904).

GitLab creates pipeline jobs stage by stage in .gitlab-ci.yml definition order (ascending job ID) and dispatches
pending jobs by ascending ID.  Putting the critical-path builds ahead of standalone checks and the longest amd64 test
jobs ahead of shorter or non-gating jobs keeps heavy jobs from waiting behind short ones when runner slots are tight.

Copyright (C) 2026 Qore Technologies, s.r.o.
"""

from pathlib import Path
import re
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_ci_required_status import ci_blocks, NOT_JOBS  # noqa: E402


def stage_jobs(blocks, stage):
    """Top-level job names of a stage in .gitlab-ci.yml definition order."""
    result = []
    for name, body in blocks.items():
        if name.startswith(".") or name in NOT_JOBS:
            continue
        match = re.search(r"(?m)^  stage:\s*(\S+)$", body)
        if match and match.group(1) == stage:
            result.append(name)
    return result


class CiJobOrderTest(unittest.TestCase):
    def setUp(self):
        self.text, self.blocks = ci_blocks()

    def assert_all_before(self, ordered, earlier, later, label):
        positions = {name: idx for idx, name in enumerate(ordered)}
        for first in earlier:
            self.assertIn(first, positions, f"{label}: missing job {first}")
            for second in later:
                self.assertIn(second, positions, f"{label}: missing job {second}")
                self.assertLess(
                    positions[first], positions[second],
                    f"{label}: expected {first} (pos {positions[first]}) before {second} (pos {positions[second]})",
                )

    def test_build_stage_critical_path_builders_precede_checks(self):
        ordered = stage_jobs(self.blocks, "build")
        critical_builders = ["build-ubuntu-amd64", "build-alpine-amd64"]
        perf_builder = ["build-perf"]
        long_check = ["check-build-separate-units"]
        fast_checks = [
            "check-fast-routes-core-sanitizers",
            "check-module-release-notes",
            "check-third-party-sources",
        ]
        all_checks = [name for name in ordered if name.startswith("check-")]
        self.assert_all_before(ordered, critical_builders, perf_builder + all_checks, "build stage")
        self.assert_all_before(ordered, perf_builder, all_checks, "build stage perf")
        self.assert_all_before(ordered, long_check, fast_checks, "build stage checks")

    def test_test_stage_longest_amd64_jobs_precede_shorter_ones(self):
        ordered = stage_jobs(self.blocks, "test")
        heavy_core = [
            "test-tsan-ubuntu-amd64",
            "test-ubuntu-amd64",
            "test-alpine-amd64",
        ]
        exec_sharded = [
            "test-tiered-ubuntu-amd64",
            "test-jit-ubuntu-amd64",
            "test-ir-ubuntu-amd64",
        ]
        exec_single = ["test-ast-ubuntu-amd64"]
        cmake_jobs = ["test-cmake-alpine-amd64", "test-cmake-ubuntu-amd64"]
        short_tail = ["test-perf", "check-build-warnings"]

        self.assert_all_before(ordered, heavy_core, exec_sharded + exec_single + cmake_jobs + short_tail, "test stage")
        self.assert_all_before(ordered, exec_sharded, exec_single + cmake_jobs + short_tail, "test stage exec modes")
        self.assert_all_before(ordered, exec_single, cmake_jobs + short_tail, "test stage ast vs cmake")
        self.assert_all_before(ordered, cmake_jobs, short_tail, "test stage cmake vs short tail")

    def test_cmake_matrix_puts_runner_suite_first(self):
        template = self.blocks[".cmake-test-suites"]
        match = re.search(r"parallel:\s+matrix:\s+- QORE_CI_CMAKE_SUITE: \[([^\]]+)\]", template)
        self.assertIsNotNone(match, ".cmake-test-suites defines QORE_CI_CMAKE_SUITE matrix")
        suites = [suite.strip() for suite in match.group(1).split(",")]
        self.assertEqual("runner", suites[0], f"runner suite must be first in {suites}")


if __name__ == "__main__":
    unittest.main()
