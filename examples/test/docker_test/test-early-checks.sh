#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Early fail-fast CI stage (qore#9395): runs the whole-tree check list in
# examples/test/docker_test/whole-tree-checks.txt on the Release build from build-perf (once, default mode), plus the
# data-provider i18n catalog check and the language release-notes check.  No database services are required.

set -e
set -x

# no process the job starts may outlive it (see ci-job-processes.sh)
. "$(dirname "$0")/ci-job-processes.sh"
qore_ci_mark_job_processes

# Source environment from the Docker image (provides INSTALL_PREFIX, etc.)
ENV_FILE=${ENV_FILE:-/tmp/env.sh}
if [ -f "${ENV_FILE}" ]; then
    . "${ENV_FILE}"
fi

# setup QORE_SRC_DIR env var
cwd=$(pwd)
if [ "${QORE_SRC_DIR}" = "" ]; then
    if [ -e "$cwd/qlib/SqlUtil.qm" ] || [ -e "$cwd/bin/qdbg" ] || [ -e "$cwd/cmake/QoreMacros.cmake" ] || [ -e "$cwd/lib/QoreLib.cpp" ]; then
        QORE_SRC_DIR=$cwd
    else
        QORE_SRC_DIR=$WORKDIR/qore
    fi
fi
export QORE_SRC_DIR

BUILD_DIR=${QORE_EARLY_CHECKS_BUILD_DIR:-${QORE_SRC_DIR}/build}
CHECKS_FILE=${QORE_EARLY_CHECKS_FILE:-${QORE_SRC_DIR}/examples/test/docker_test/whole-tree-checks.txt}

"${QORE_SRC_DIR}/test/docker_test/print-ci-provenance.sh" || true

if [ ! -f "${BUILD_DIR}/CMakeCache.txt" ]; then
    echo "no Qore Release build in ${BUILD_DIR}: early-checks runs against build-perf's build/ artifact" >&2
    exit 1
fi

# The build artifact was compiled against the binary modules of the build job's qore-test-base image: a job on another
# image (the image tag was published again during the pipeline) fails before any test runs (see ci-build-image-check.sh)
"${QORE_SRC_DIR}/test/docker_test/ci-build-image-check.sh" \
    "${BUILD_DIR}/qore-ci-build-artifact-info" || exit 1

if [ ! -f "${CHECKS_FILE}" ]; then
    echo "whole-tree check list not found: ${CHECKS_FILE}" >&2
    exit 1
fi

# core dumps: the pattern is the one every CI job on the node sets, as the node has only one (see
# ci-core-capture.sh); cores are kept in crash-dumps/ (the job artifact)
. "${QORE_SRC_DIR}/test/docker_test/ci-core-capture.sh"
qore_ci_setup_core_capture
mkdir -p "${QORE_SRC_DIR}/crash-dumps"

# run as non-root user qore when invoked as root in CI, matching test-ubuntu.sh and test-cmake.sh
RUN_AS=""
if [ "$(id -u)" = "0" ] && command -v gosu > /dev/null 2>&1; then
    if ! id qore > /dev/null 2>&1; then
        if command -v useradd > /dev/null 2>&1; then
            useradd -m -U qore
        else
            adduser -D qore
        fi
    fi
    # run_tests.sh creates its test-start and test-cores markers here after dropping privileges.
    chown qore:qore "${QORE_SRC_DIR}/crash-dumps"
    RUN_AS="gosu qore:qore"
fi

# Build module search path for the Release build tree: built qmods, built binary modules, then source qlib
EARLY_MODULE_DIR="${BUILD_DIR}/qlib-qmod"
for mod_dir in "${BUILD_DIR}"/modules/*; do
    if [ -d "${mod_dir}" ]; then
        EARLY_MODULE_DIR="${EARLY_MODULE_DIR}:${mod_dir}"
    fi
done
EARLY_MODULE_DIR="${EARLY_MODULE_DIR}:${QORE_SRC_DIR}/qlib${QORE_MODULE_DIR:+:${QORE_MODULE_DIR}}"
EARLY_LD_LIBRARY_PATH="${BUILD_DIR}${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}"

cd "${QORE_SRC_DIR}"
. "${QORE_SRC_DIR}/test/docker_test/ci-suites.sh"

# Parse the whole-tree check list (one repo-relative path per line; blank lines and '#' comments ignored)
QTEST_LIST=""
PY_LIST=""
LIST_ERR=0
while IFS= read -r raw_line || [ -n "${raw_line}" ]; do
    # strip trailing CR, leading/trailing spaces, and '#' comments
    line=$(printf '%s\n' "${raw_line}" | sed 's/\r$//; s/#.*//; s/^[[:space:]]*//; s/[[:space:]]*$//')
    if [ -z "${line}" ]; then
        continue
    fi
    if [ ! -f "${QORE_SRC_DIR}/${line}" ]; then
        echo "ERROR: whole-tree check listed in ${CHECKS_FILE} does not exist: ${line}" >&2
        LIST_ERR=1
        continue
    fi
    case "${line}" in
        *.qtest)
            QTEST_LIST="${QTEST_LIST:+${QTEST_LIST} }${line}"
            ;;
        *.py)
            PY_LIST="${PY_LIST:+${PY_LIST} }${line}"
            ;;
        *)
            echo "ERROR: unsupported check type in ${CHECKS_FILE}: ${line} (expected *.qtest or *.py)" >&2
            LIST_ERR=1
            ;;
    esac
done < "${CHECKS_FILE}"

if [ "${LIST_ERR}" != "0" ]; then
    exit 1
fi
if [ -z "${QTEST_LIST}" ] && [ -z "${PY_LIST}" ]; then
    echo "ERROR: no checks found in ${CHECKS_FILE}" >&2
    exit 1
fi

TEST_RC=0
# Keep one run_tests.sh owner of the crash directory. It enforces test-parallel markers, private
# temporary directories and per-test timeouts. Its -t option would force serial execution.
# Reserve up to two CPUs for the Python and catalog checks alongside the Qore tests.
. "${QORE_SRC_DIR}/test/docker_test/ci-resource-report.sh"
jobs=$(qore_ci_test_jobs)
qtest_jobs=1
if [ "$jobs" -gt 3 ]; then
    qtest_jobs=$((jobs - 2))
fi
qore_ci_suite_workers=$((jobs - qtest_jobs + 1))
echo "early-checks: $jobs slots, $qtest_jobs for Qore tests"

if [ -n "${QTEST_LIST}" ]; then
    # shellcheck disable=SC2086
    qore_ci_suite "whole-tree Qore checks (run_tests.sh)" ${RUN_AS} env \
        QORE_BINARY="${BUILD_DIR}/qore" \
        QORE_TEST_BUILD_DIR="${BUILD_DIR}" \
        QORE_TEST_OPTS="${QORE_EARLY_CHECKS_TEST_OPTS:--penable-debug}" \
        QORE_EXCLUDE_PERF_TESTS="" \
        QORE_PERF_TESTS_ONLY="" \
        QORE_MODULE_DIR="${QORE_SRC_DIR}/qlib${QORE_MODULE_DIR:+:${QORE_MODULE_DIR}}" \
        QORE_TEST_JOBS="$qtest_jobs" \
        ./run_tests.sh ${QTEST_LIST}
fi

for py_check in ${PY_LIST}; do
    qore_ci_suite "whole-tree Python check (${py_check})" ${RUN_AS} env \
        QORE_BINARY="${BUILD_DIR}/qore" \
        QORE_TEST_BUILD_DIR="${BUILD_DIR}" \
        python3 -B -W error "${py_check}" -v
done

qore_ci_suite "data-provider i18n catalog check (qore-data-provider-i18n)" ${RUN_AS} env \
    LD_LIBRARY_PATH="${EARLY_LD_LIBRARY_PATH}" \
    QORE_MODULE_DIR="${EARLY_MODULE_DIR}" \
    "${BUILD_DIR}/qore" --enable-debug \
    "${QORE_SRC_DIR}/bin/qore-data-provider-i18n" --no-color --check-source-tree \
    --require-standard-locales --require-complete-locales -o "${QORE_SRC_DIR}"

qore_ci_suite "release notes (doxygen/check-release-notes.py)" ${RUN_AS} \
    python3 -I "${QORE_SRC_DIR}/doxygen/check-release-notes.py"

qore_ci_suite "module API public headers (tools/qore-module-api-headers.py)" ${RUN_AS} \
    python3 -B "${QORE_SRC_DIR}/tools/qore-module-api-headers.py"

# Join every suite before collecting cores or checking for surviving processes.
python3 -B "${QORE_SRC_DIR}/test/docker_test/run-early-suites.py" \
    "$qore_ci_suites_dir" "$qore_ci_suite_count" "$qore_ci_suite_workers" || TEST_RC=1

# the cores of the processes the tests started are kept with those of the tests
qore_ci_collect_cores "${QORE_SRC_DIR}/crash-dumps"
# the runner ends the job only when no process the job started still holds its output
qore_ci_suites_summary || TEST_RC=1
if ! qore_ci_end_job_processes && [ "${TEST_RC}" = "0" ]; then
    TEST_RC=1
fi
exit ${TEST_RC}
