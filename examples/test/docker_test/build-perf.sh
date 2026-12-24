#!/bin/sh

set -e
set -x

# authenticate the clones CMake makes from github.com (see github-auth.sh)
. "$(dirname "$0")/github-auth.sh"

# Build script for performance tests - compiles Qore with Release optimization.
# Used by the CI build stage; test-perf downloads the build/ artifact.

# Source environment from the Docker image (provides INSTALL_PREFIX, etc.)
ENV_FILE=${ENV_FILE:-/tmp/env.sh}
if [ -f "${ENV_FILE}" ]; then
    . "${ENV_FILE}"
fi

# setup QORE_SRC_DIR env var
cwd=`pwd`
if [ "${QORE_SRC_DIR}" = "" ]; then
    if [ -e "$cwd/qlib/SqlUtil.qm" ] || [ -e "$cwd/bin/qdbg" ] || [ -e "$cwd/cmake/QoreMacros.cmake" ] || [ -e "$cwd/lib/QoreLib.cpp" ]; then
        QORE_SRC_DIR=$cwd
    else
        QORE_SRC_DIR=$WORKDIR/qore
    fi
fi
export QORE_SRC_DIR

export MAKE_JOBS=${MAKE_JOBS:-6}

${QORE_SRC_DIR}/test/docker_test/print-ci-provenance.sh || true

if ! command -v pkg-config > /dev/null 2>&1 || ! pkg-config --exists krb5 krb5-gssapi libcares; then
    echo && echo "-- installing Kerberos 5 and c-ares development headers --"
    if command -v apt-get > /dev/null 2>&1; then
        apt-get update -qq && apt-get install -y -qq libkrb5-dev libcares-dev
    elif command -v apk > /dev/null 2>&1; then
        apk add --no-cache krb5-dev c-ares-dev
    elif command -v dnf > /dev/null 2>&1; then
        dnf install -y krb5-devel c-ares-devel
    elif command -v yum > /dev/null 2>&1; then
        yum install -y krb5-devel c-ares-devel
    fi
fi

if [ ! -f /usr/share/eigen3/cmake/Eigen3Config.cmake ] \
    && [ ! -f /usr/lib/cmake/eigen3/Eigen3Config.cmake ] \
    && [ ! -f /usr/lib64/cmake/eigen3/Eigen3Config.cmake ] \
    && [ ! -f /usr/lib/x86_64-linux-gnu/cmake/eigen3/Eigen3Config.cmake ]; then
    echo && echo "-- installing Eigen3 development headers --"
    if command -v apt-get > /dev/null 2>&1; then
        apt-get update -qq && apt-get install -y -qq libeigen3-dev
    elif command -v apk > /dev/null 2>&1; then
        apk add --no-cache eigen-dev
    elif command -v dnf > /dev/null 2>&1; then
        dnf install -y eigen3-devel
    elif command -v yum > /dev/null 2>&1; then
        yum install -y eigen3-devel
    fi
fi

if ! command -v protoc > /dev/null 2>&1 \
    && [ ! -f /usr/lib/cmake/protobuf/protobuf-config.cmake ] \
    && [ ! -f /usr/lib64/cmake/protobuf/protobuf-config.cmake ] \
    && [ ! -f /usr/lib/x86_64-linux-gnu/cmake/protobuf/protobuf-config.cmake ]; then
    echo && echo "-- installing Protobuf development files --"
    if command -v apt-get > /dev/null 2>&1; then
        apt-get update -qq && apt-get install -y -qq libprotobuf-dev protobuf-compiler
    elif command -v apk > /dev/null 2>&1; then
        apk add --no-cache protobuf-dev
    elif command -v dnf > /dev/null 2>&1; then
        dnf install -y protobuf-devel protobuf-compiler
    elif command -v yum > /dev/null 2>&1; then
        yum install -y protobuf-devel protobuf-compiler
    fi
fi

if ! pkg-config --exists libutf8proc 2>/dev/null \
    && [ ! -f /usr/include/utf8proc.h ] \
    && [ ! -f /usr/local/include/utf8proc.h ]; then
    echo && echo "-- installing utf8proc development files --"
    if command -v apt-get > /dev/null 2>&1; then
        apt-get update -qq && apt-get install -y -qq libutf8proc-dev
    elif command -v apk > /dev/null 2>&1; then
        apk add --no-cache utf8proc-dev
    elif command -v dnf > /dev/null 2>&1; then
        dnf install -y utf8proc-devel
    elif command -v yum > /dev/null 2>&1; then
        yum install -y utf8proc-devel
    fi
fi

# install tree-sitter CLI for astparser module build
if ! command -v tree-sitter > /dev/null 2>&1; then
    echo && echo "-- installing tree-sitter CLI --"
    cargo install tree-sitter-cli@0.26.5
fi

# build Qore with Release optimization: only qore and the modules for early checks and performance tests (their qmods
# and the binary modules), not the whole tree with the qmods of every user module (see perf-build-targets.py)
echo && echo "-- building Qore (Release) for early checks and performance tests --"
cd ${QORE_SRC_DIR}
# the tests that test-perf runs: its job sets QORE_PERF_TESTS_ONLY=1 and clears QORE_EXCLUDE_PERF_TESTS, which the
# other jobs (this one too) get from the global variables of .gitlab-ci.yml
PERF_TESTS=$(QORE_EXCLUDE_PERF_TESTS="" QORE_PERF_TESTS_ONLY=1 ./run_tests.sh -l)
if [ -z "${PERF_TESTS}" ]; then
    echo "no performance tests found"
    exit 1
fi
# also build the modules needed by the early fail-fast whole-tree checks (qore#9395) and the i18n check
EARLY_CHECK_QTESTS=$(sed 's/\r$//; s/#.*//; s/^[[:space:]]*//; s/[[:space:]]*$//' \
    examples/test/docker_test/whole-tree-checks.txt | grep '\.qtest$' || true)
PERF_TARGETS=$(python3 -I test/docker_test/perf-build-targets.py ${PERF_TESTS} ${EARLY_CHECK_QTESTS} bin/qore-data-provider-i18n)
PERF_OPTIONAL_TARGETS=$(python3 -I test/docker_test/perf-build-targets.py --optional ${PERF_TESTS} ${EARLY_CHECK_QTESTS} bin/qore-data-provider-i18n)
mkdir -p build
cd build
# Remove intermediate object files on every exit (including failed builds) so artifacts:when:always stays
# within the instance artifact size limit and never loses build.log (qore#9148)
cleanup_build_objects() {
    find "${QORE_SRC_DIR}/build" -name "*.o" -delete 2>/dev/null || true
}
trap cleanup_build_objects EXIT
# the qmod build cache, when the job has one (see qmod-cache.sh)
. "${QORE_SRC_DIR}/test/docker_test/qmod-cache.sh"
qore_qmod_cache_setup "${QORE_SRC_DIR}"
# QORE_STACK_USAGE_REPORT: libqore's frame sizes for the stack usage check below (it does not change the code)
# Compile against the native module directory of this CI image.
QORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS-$(qore --module-dir)}
cmake .. -DCMAKE_BUILD_TYPE=Release \
    "-DQORE_PERF_TARGETS=${PERF_TARGETS}" "-DQORE_PERF_OPTIONAL_TARGETS=${PERF_OPTIONAL_TARGETS}" \
    "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS}" -DQORE_QCC_TEST_HOOKS=ON -DSINGLE_COMPILATION_UNIT=1 -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX} \
    -DQORE_STACK_USAGE_REPORT=ON ${QMOD_CACHE_ARG:+"${QMOD_CACHE_ARG}"}
# the compiler output is kept in build.log for check-build-warnings: the only x86_64 release build with gcc (see
# ci-build-log.sh)
. "${QORE_SRC_DIR}/test/docker_test/ci-build-log.sh"
qore_ci_build_logged build.log make -j${MAKE_JOBS} qore-perf
# the frames of the per-call path of interpreted code against their budgets: each byte more is a byte more at each
# level of a recursion (issue #5852); this is the release build with the compiler the budgets are calibrated for.  A
# build of a compiler major version (an image with another GCC) or target without budgets is SKIPPED with 77, which the
# job's summary shows as skipped, not as passed (see ci-suites.sh: qore_ci_suite_skippable)
# both checks run, also when the first fails, and the job ends with the summary of the failing ones (see ci-suites.sh)
. "${QORE_SRC_DIR}/test/docker_test/ci-suites.sh"
qore_ci_suite_skippable "stack frames of the call path (tools/stack-usage-budgets.txt)" \
    python3 -I ${QORE_SRC_DIR}/tools/check-stack-usage.py --skip-exit-code 77 ${QORE_SRC_DIR}/build
qore_ci_suite "explicitly inlined calls of the hot paths (tools/hot-inlining.txt)" \
    python3 -I ${QORE_SRC_DIR}/tools/check-hot-inlining.py ${QORE_SRC_DIR}/build
# the guard checks the qmods this build made, which are only those of the targets above
qore_qmod_cache_finish "${QORE_SRC_DIR}" "${QORE_SRC_DIR}/build"

# Remove intermediate object files to reduce artifact size
find . -name "*.o" -delete 2>/dev/null || true

{
    echo "qore_ci_build_artifact_info_version=1"
    printf "created_utc=%s\n" "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    printf "ci_job_name=%s\n" "${CI_JOB_NAME:-unknown}"
    printf "ci_job_image=%s\n" "${CI_JOB_IMAGE:-unknown}"
    printf "ci_commit_sha=%s\n" "${CI_COMMIT_SHA:-unknown}"
    printf "qore_source_head=%s\n" "$(git -C "${QORE_SRC_DIR}" rev-parse HEAD 2>/dev/null || echo unknown)"
    echo "cmake_build_type=Release"
    if [ -f /etc/qore-test-base-build-info ]; then
        echo
        echo "[qore-test-base-build-info]"
        cat /etc/qore-test-base-build-info
    fi
    if [ -x "${QORE_SRC_DIR}/build/qore" ]; then
        echo
        echo "[built-qore-version]"
        # the built qore with the built libqore, as the tests run it: the image's LD_LIBRARY_PATH names the library
        # directory of the image's Qore installation, which is searched before the build's run path and holds an older
        # libqore
        LD_LIBRARY_PATH="${QORE_SRC_DIR}/build${LD_LIBRARY_PATH:+:${LD_LIBRARY_PATH}}" \
            "${QORE_SRC_DIR}/build/qore" -V 2>&1 || true
    fi
} > "${QORE_SRC_DIR}/build/qore-ci-build-artifact-info"

# the job fails if a check failed (above)
qore_ci_suites_summary
