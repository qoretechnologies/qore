#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Runs the build-system tests in examples/test/cmake (the CMake macros and scripts, qpp, qcc and the documentation
# toolchain, with real CMake, Doxygen and compilers) against the build of the CI build job (the build/ artifact), and
# the tests of the test runner (run_tests.sh) in examples/test/runner, which use stand-ins instead of a build.
# They run as a user without root privileges, as the other tests do: one of them checks a directory permission, which
# root bypasses.

set -e
set -x

# no process the job starts may outlive it (see ci-job-processes.sh)
. "$(dirname "$0")/ci-job-processes.sh"
qore_ci_mark_job_processes

# setup QORE_SRC_DIR env var
cwd=`pwd`
if [ "${QORE_SRC_DIR}" = "" ]; then
    if [ -e "$cwd/qlib/SqlUtil.qm" ] || [ -e "$cwd/bin/qdbg" ] || [ -e "$cwd/cmake/QoreMacros.cmake" ] || [ -e "$cwd/lib/QoreLib.cpp" ]; then
        QORE_SRC_DIR=$cwd
    else
        QORE_SRC_DIR=$WORKDIR/qore
    fi
fi

${QORE_SRC_DIR}/test/docker_test/print-ci-provenance.sh || true

BUILD_DIR=${QORE_SRC_DIR}/build
if [ ! -f "${BUILD_DIR}/CMakeCache.txt" ]; then
    echo "no Qore build in ${BUILD_DIR}: the tests run against the build job's build/ artifact"
    exit 1
fi

# The build artifact was compiled against the binary modules of the build job's qore-test-base image: a job on another
# image (the image tag was published again during the pipeline) fails before any test runs (see ci-build-image-check.sh)
"${QORE_SRC_DIR}/test/docker_test/ci-build-image-check.sh" "${BUILD_DIR}/qore-ci-build-artifact-info" || exit 1

# the user the tests run as
if ! id qore > /dev/null 2>&1; then
    if command -v useradd > /dev/null 2>&1; then
        useradd -m -U qore
    else
        adduser -D qore
    fi
fi

# the tests take the build's tools from these variables (a qpp in the PATH would be the image's)
cd ${QORE_SRC_DIR}
# Local runs discover all runner tests, including allocations. CI assigns allocations to one job per image.
. "${QORE_SRC_DIR}/test/docker_test/ci-suites.sh"
set -- "${QORE_CI_CMAKE_SUITE:-all}"
if [ "$1" = all ]; then
    set -- cmake runner
elif [ "$1" = cmake-allocations ]; then
    set -- cmake call-allocations
elif [ "$1" = runner-allocations ]; then
    set -- runner-parallel call-allocations
fi
for suite do
    case "$suite" in
        cmake)
            qore_ci_suite "build-system tests (examples/test/cmake)" gosu qore env \
                QORE_QPP_EXECUTABLE="${BUILD_DIR}/qpp" \
                QORE_QCC_EXECUTABLE="${BUILD_DIR}/qcc" \
                QORE_BINARY="${BUILD_DIR}/qore" \
                QORE_TEST_BUILD_DIR="${BUILD_DIR}" \
                python3 -B -W error -m unittest discover -s examples/test/cmake -v
            ;;
        runner)
            qore_ci_suite "runner checks (examples/test/runner)" \
                gosu qore python3 -B -W error -m unittest discover -s examples/test/runner -p "test_*.py" -v
            ;;
        runner-parallel|runner-1|runner-2)
            # All runner jobs use the same allocation skip as unsharded CI discovery.
            qore_ci_suite "runner checks ($suite)" gosu qore env QORE_CI_CMAKE_SUITE=runner \
                python3 -B -W error examples/test/docker_test/runner-shard.py "$suite"
            ;;
        call-allocations)
            test -x "${BUILD_DIR}/qore"
            # Ubuntu provides Valgrind. Alpine retains the normal skips when it is unavailable.
            if [ ! -f /etc/alpine-release ]; then
                command -v valgrind
            fi
            qore_ci_suite "Callgrind allocation checks" gosu qore env QORE_BINARY="${BUILD_DIR}/qore" \
                python3 -B -W error examples/test/runner/test_call_allocations.py -v
            ;;
        *) echo "unknown QORE_CI_CMAKE_SUITE: $suite" >&2; exit 1 ;;
    esac
done
TEST_RC=0
qore_ci_suites_summary || TEST_RC=1

# the runner ends the job only when no process the job started still holds its output
if ! qore_ci_end_job_processes; then
    exit 1
fi
exit ${TEST_RC}
