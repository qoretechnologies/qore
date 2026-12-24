#!/bin/sh

set -e
set -x

# authenticate the clones CMake makes from github.com (see github-auth.sh)
. "$(dirname "$0")/github-auth.sh"

# Build script - compiles Qore and produces build artifacts.
# Used by the CI build stage; test jobs download the build/ artifact
# and skip compilation.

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

# the development files that the image may lack (see ci-build-deps.sh)
. "$(dirname "$0")/ci-build-deps.sh"
qore_ci_install_build_deps
# the job's compilers: gcc, or clang where QORE_CI_COMPILER=clang (see ci-compiler.sh)
. "$(dirname "$0")/ci-compiler.sh"
qore_ci_use_compiler

# install tree-sitter CLI for astparser module build
if ! command -v tree-sitter > /dev/null 2>&1; then
    echo && echo "-- installing tree-sitter CLI --"
    cargo install tree-sitter-cli@0.26.5
fi

# build Qore
echo && echo "-- building Qore --"
cd ${QORE_SRC_DIR}
mkdir -p build
cd build
# Remove intermediate object files on every exit (including failed builds) so artifacts:when:always stays
# within the instance artifact size limit and never loses build.log or compile-memory.txt (qore#9148)
cleanup_build_objects() {
    find "${QORE_SRC_DIR}/build" -name "*.o" -delete 2>/dev/null || true
}
trap cleanup_build_objects EXIT
# the qmod build cache, when the job has one (see qmod-cache.sh)
. "${QORE_SRC_DIR}/test/docker_test/qmod-cache.sh"
qore_qmod_cache_setup "${QORE_SRC_DIR}"
# Compile against the native module directory of this CI image.
QORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS-$(qore --module-dir)}
# the memory of each compile is logged for check-build-warnings, which warns when the build nears the memory limit of
# the job's container (ci-compile-memory.py, qore#7780)
COMPILE_MEMORY_TOOL="${QORE_SRC_DIR}/test/docker_test/ci-compile-memory.py"
COMPILE_MEMORY_ARGS=
if command -v python3 > /dev/null 2>&1; then
    COMPILE_MEMORY_ARGS="-DCMAKE_C_COMPILER_LAUNCHER=${COMPILE_MEMORY_TOOL} -DCMAKE_CXX_COMPILER_LAUNCHER=${COMPILE_MEMORY_TOOL}"
    QORE_CI_COMPILE_MEMORY_LOG="${QORE_SRC_DIR}/build/compile-memory.log"
    rm -f "${QORE_CI_COMPILE_MEMORY_LOG}"
    export QORE_CI_COMPILE_MEMORY_LOG
fi
# the stack check of a job that sets QORE_CI_STACK_CHECK=1 (build-alpine-arm64, a gcc Release build, qore#8725): the
# frames of libqore's per-call path of interpreted code against the budget file of the build's target
# (tools/stack-usage-budgets-<target>.txt, which tools/check-stack-usage.py selects), as build-perf checks the x86_64
# budgets; QORE_STACK_USAGE_REPORT writes the frame sizes (it does not change the code)
STACK_CHECK_ARG=
if [ "${QORE_CI_STACK_CHECK}" = "1" ]; then
    STACK_CHECK_ARG=-DQORE_STACK_USAGE_REPORT=ON
fi
# Keep the split and its stack budgets. Only the opted-in Release job with
# a verified memory limit can schedule the two large compiles together.
parallel_release=OFF
if [ "${QORE_CI_PARALLEL_RELEASE:-0}" = 1 ] && [ "${CMAKE_BUILD_TYPE:-debug}" = Release ] &&
        python3 -I "${COMPILE_MEMORY_TOOL}" parallel-release; then
    parallel_release=ON
fi
cmake .. -DCMAKE_BUILD_TYPE=${CMAKE_BUILD_TYPE:-debug} ${STACK_CHECK_ARG} \
    "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS}" -DQORE_QCC_TEST_HOOKS=ON -DSINGLE_COMPILATION_UNIT=1 -DSINGLE_COMPILATION_UNIT_SPLIT=ON -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX} \
    -DSINGLE_COMPILATION_UNIT_SPLIT_PARALLEL="${parallel_release}" \
    ${QMOD_CACHE_ARG:+"${QMOD_CACHE_ARG}"} ${COMPILE_MEMORY_ARGS}
# the compiler output is kept in build.log for check-build-warnings (see ci-build-log.sh)
. "${QORE_SRC_DIR}/test/docker_test/ci-build-log.sh"
build_rc=0
qore_ci_build_logged build.log make -j${MAKE_JOBS} || build_rc=$?
# the report is written also when the build failed, to show in the job's output what the compiles used
if [ -n "${COMPILE_MEMORY_ARGS}" ]; then
    python3 "${COMPILE_MEMORY_TOOL}" report "${QORE_CI_COMPILE_MEMORY_LOG}" "${QORE_SRC_DIR}/build/compile-memory.txt"
fi
if [ "${build_rc}" != 0 ]; then
    exit "${build_rc}"
fi
# the stack check needs the object files (see check-stack-usage.py), so it runs before they are removed; a frame over
# its budget, or a build that differs from the one its budgets are calibrated for (MISCALIBRATED: other flags, or not
# the split single compilation unit of this script), fails the job at its end (the suite summary), after the artifact
# info is written; test-alpine-arm64, which needs the job, then does not run, while its build log still reaches
# check-build-warnings (the job keeps its artifacts when it fails, see above).  A build of a compiler major version (an
# image with another GCC) or target without budgets is SKIPPED with 77, which the job's summary shows as skipped, not
# as passed (see ci-suites.sh: qore_ci_suite_skippable), as in build-perf.sh
. "${QORE_SRC_DIR}/test/docker_test/ci-suites.sh"
if [ "${QORE_CI_STACK_CHECK}" = "1" ]; then
    qore_ci_suite_skippable "stack frames of the call path (tools/stack-usage-budgets-<target>.txt)" \
        python3 -I ${QORE_SRC_DIR}/tools/check-stack-usage.py --skip-exit-code 77 "${QORE_SRC_DIR}/build"
fi
qore_qmod_cache_finish "${QORE_SRC_DIR}" "${QORE_SRC_DIR}/build"

# the mongodb module's C++ tests, which the test jobs run from the artifact: they are built here, while the objects are
# there (see run-mongodb-cpp-tests.sh)
"${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh" --build "${QORE_SRC_DIR}/build" "${MAKE_JOBS}" || exit 1

# Remove intermediate object files to reduce artifact size
find . -name "*.o" -delete 2>/dev/null || true

{
    echo "qore_ci_build_artifact_info_version=1"
    printf "created_utc=%s\n" "$(date -u '+%Y-%m-%dT%H:%M:%SZ')"
    printf "ci_job_name=%s\n" "${CI_JOB_NAME:-unknown}"
    printf "ci_job_image=%s\n" "${CI_JOB_IMAGE:-unknown}"
    printf "ci_commit_sha=%s\n" "${CI_COMMIT_SHA:-unknown}"
    printf "qore_source_head=%s\n" "$(git -C "${QORE_SRC_DIR}" rev-parse HEAD 2>/dev/null || echo unknown)"
    printf "cmake_build_type=%s\n" "${CMAKE_BUILD_TYPE:-debug}"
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

# the result of the stack check, if the job runs it
qore_ci_suites_summary
