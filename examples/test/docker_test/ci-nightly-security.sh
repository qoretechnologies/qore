#!/bin/sh
# -*- mode: sh -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The job nightly-security of the nightly pipeline (design/ci-nightly-security.md, qore#8628): runs the security tests
# (examples/test/qore/security) with run_tests.sh -v in the execution mode QORE_CI_EXEC_MODE (ast, ir, jit or tiered,
# one job of the job's matrix each), with the options and the time limit per test of the test job of the mode
# (test-<mode>-ubuntu-amd64 in .gitlab-ci.yml; examples/test/runner/test_ci_nightly_security.py keeps them the same), through test-ubuntu.sh.
# Every test of the directory runs, also those whose checks all run in child processes with execution modes of their
# own, which the test jobs of the modes leave to the default-mode jobs.

set -u

case "${QORE_CI_EXEC_MODE:-}" in
    ast|jit)
        mode_opts="--exec-mode=${QORE_CI_EXEC_MODE}"
        ;;
    ir)
        mode_opts="--exec-mode=ir --ir-fallback-warn"
        ;;
    tiered)
        mode_opts="--exec-mode=tiered --jit-ir-threshold=3 --jit-jit-threshold=10"
        ;;
    *)
        echo "QORE_CI_EXEC_MODE must be ast, ir, jit or tiered, not \"${QORE_CI_EXEC_MODE:-}\"" >&2
        exit 2
        ;;
esac

QORE_TEST_OPTS="-penable-debug ${mode_opts}"
QORE_TEST_DIRS="qore/security"
QORE_CI_RUN_TESTS_VERBOSE=1
# the time limit of a test in the test jobs of the modes
TEST_TIMEOUT=600
export QORE_TEST_OPTS QORE_TEST_DIRS QORE_CI_RUN_TESTS_VERBOSE TEST_TIMEOUT
# GitLab gives each job of a parallel:matrix the shard variables, and run_tests.sh would run only that shard of the
# tests: every job of the matrix runs every test
unset CI_NODE_INDEX CI_NODE_TOTAL
# the harness tests whose checks run in children with their own modes are run as well (see above)
unset QORE_TEST_EXCLUDE_EXEC_MODE_CHILDREN

exec "$(dirname "$0")/test-ubuntu.sh"
