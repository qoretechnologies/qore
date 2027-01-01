#!/bin/bash

set -e
set -x

# This script prepares the qore-test-base image that the CI job runs in: it installs packages and replaces the image's
# Qore installation.  It must not run anywhere else, where it would change the host or a developer's container.  The
# image names itself in /etc/qore-test-base-build-info (written by write-build-info.sh of qore-test-base); an
# environment variable could be set anywhere, so it is not asked.
QORE_TEST_BASE_INFO_FILE=/etc/qore-test-base-build-info
if [ ! -f "${QORE_TEST_BASE_INFO_FILE}" ]; then
    echo "ERROR: $0 runs only in a qore-test-base CI image, which has ${QORE_TEST_BASE_INFO_FILE}: refusing to run" >&2
    exit 1
fi
QORE_IMAGE_PREFIX=$(sed -n 's/^install_prefix=//p' "${QORE_TEST_BASE_INFO_FILE}" | head -n 1)
case "${QORE_IMAGE_PREFIX}" in
    /?*) ;;
    *)
        echo "ERROR: ${QORE_TEST_BASE_INFO_FILE} names no absolute install_prefix ('${QORE_IMAGE_PREFIX}'):" \
            "refusing to run" >&2
        exit 1
        ;;
esac

# authenticate the clones CMake makes from github.com (see github-auth.sh)
. "$(dirname "$0")/github-auth.sh"
# no process the job starts may outlive it (see ci-job-processes.sh)
. "$(dirname "$0")/ci-job-processes.sh"
qore_ci_mark_job_processes

ENV_FILE=/tmp/env.sh

# setup QORE_SRC_DIR env var
cwd=`pwd`
if [ "${QORE_SRC_DIR}" = "" ]; then
    if [ -e "$cwd/qlib/SqlUtil.qm" ] || [ -e "$cwd/bin/qdbg" ] || [ -e "$cwd/cmake/QoreMacros.cmake" ] || [ -e "$cwd/lib/QoreLib.cpp" ]; then
        QORE_SRC_DIR=$cwd
    else
        QORE_SRC_DIR=$WORKDIR/qore
    fi
fi

echo "export QORE_SRC_DIR=${QORE_SRC_DIR}" >> ${ENV_FILE}

echo "export QORE_UID=1000" >> ${ENV_FILE}
echo "export QORE_GID=1000" >> ${ENV_FILE}

. ${ENV_FILE}

${QORE_SRC_DIR}/test/docker_test/print-ci-provenance.sh || true

# The build artifact was compiled against the binary modules of the build job's qore-test-base image: a job on another
# image (the image tag was published again during the pipeline) fails before any test runs (see ci-build-image-check.sh)
if [ -f "${QORE_SRC_DIR}/build/CMakeCache.txt" ]; then
    "${QORE_SRC_DIR}/test/docker_test/ci-build-image-check.sh" \
        "${QORE_SRC_DIR}/build/qore-ci-build-artifact-info" || exit 1
fi

if [ -z "${QORE_DB_CONNSTR_PGSQL}" ]; then
    apk add --no-cache postgresql-client
    . examples/test/docker_test/postgres_lib.sh
    setup_postgres_on_host
    drop_pgsql_schema=1
fi
if [ -z "${QORE_DB_CONNSTR_ORACLE}" ]; then
    . examples/test/docker_test/init_oracle.sh
    . ${ENV_FILE}
fi
if [ -z "${REDIS_URL}" ]; then
    . examples/test/docker_test/redis_lib.sh
    setup_redis_on_host
fi

# Compile against the native module directory of this CI image.  It is read from the image's qore, so this must run
# before the image's libqore is removed below.
QORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS-$(qore --module-dir)}

# The tests run with the libqore that this job installs: remove the one that the image installed in its install prefix
# (make install of qore-test-base's prep-alpine-build.sh).  Only that library directory is touched; a search of the
# whole file system also removed the libqore of build trees mounted into the container.
for libqore in "${QORE_IMAGE_PREFIX:?}"/lib/libqore.so*; do
    if [ -e "${libqore}" ] || [ -L "${libqore}" ]; then
        rm -f "${libqore}"
    fi
done

export MAKE_JOBS=${MAKE_JOBS:-6}
NEED_RELEASE_BUILD=1
if [ "${QORE_EXCLUDE_PERF_TESTS}" = "1" ]; then
    NEED_RELEASE_BUILD=0
fi

# ensure LLVM static libraries are installed (needed for JIT/AOT linking)
# Alpine splits static libs into -static and -gtest packages
echo "-- ensuring LLVM static libraries --"
apk update
LLVM_VER=$(ls -d /usr/lib/llvm* 2>/dev/null | sed 's|.*/llvm||' | sort -n | tail -1)
if [ -n "$LLVM_VER" ]; then
    apk add --no-cache llvm${LLVM_VER}-static llvm${LLVM_VER}-gtest
fi

# ensure CMAKE_PREFIX_PATH includes LLVM (for images without it in env.sh)
if [ -z "${CMAKE_PREFIX_PATH}" ]; then
    LLVM_PREFIX=$(ls -d /usr/lib/llvm* 2>/dev/null | sort -V | tail -1)
    if [ -n "$LLVM_PREFIX" ]; then
        export CMAKE_PREFIX_PATH="${LLVM_PREFIX}"
    fi
fi

cd ${QORE_SRC_DIR}

if ! command -v pkg-config > /dev/null 2>&1 || ! pkg-config --exists krb5 krb5-gssapi libcares; then
    echo && echo "-- installing Kerberos 5 and c-ares development headers --"
    apk add --no-cache krb5-dev c-ares-dev
fi

if [ ! -f /usr/share/eigen3/cmake/Eigen3Config.cmake ] \
    && [ ! -f /usr/lib/cmake/eigen3/Eigen3Config.cmake ] \
    && [ ! -f /usr/lib64/cmake/eigen3/Eigen3Config.cmake ] \
    && [ ! -f /usr/lib/x86_64-linux-gnu/cmake/eigen3/Eigen3Config.cmake ]; then
    echo && echo "-- installing Eigen3 development headers --"
    apk add --no-cache eigen-dev
fi

if ! command -v protoc > /dev/null 2>&1 \
    && [ ! -f /usr/lib/cmake/protobuf/protobuf-config.cmake ] \
    && [ ! -f /usr/lib64/cmake/protobuf/protobuf-config.cmake ] \
    && [ ! -f /usr/lib/x86_64-linux-gnu/cmake/protobuf/protobuf-config.cmake ]; then
    echo && echo "-- installing Protobuf development files --"
    apk add --no-cache protobuf-dev
fi

if ! pkg-config --exists libutf8proc 2>/dev/null \
    && [ ! -f /usr/include/utf8proc.h ] \
    && [ ! -f /usr/local/include/utf8proc.h ]; then
    echo && echo "-- installing utf8proc development files --"
    apk add --no-cache utf8proc-dev
fi

# build or install Qore
if [ -d "${QORE_SRC_DIR}/build" ] && [ -f "${QORE_SRC_DIR}/build/CMakeCache.txt" ]; then
    if [ "$NEED_RELEASE_BUILD" = "1" ]; then
        # Pre-built artifact from build stage — install it, then build release in parallel
        echo && echo "-- installing pre-built Qore and building release --"
        (cd ${QORE_SRC_DIR}/build && cmake --install .) &
        INSTALL_PID=$!

        # install tree-sitter CLI for astparser module build (needed for release cmake)
        if ! command -v tree-sitter > /dev/null 2>&1; then
            echo && echo "-- installing tree-sitter CLI --"
            cargo install tree-sitter-cli@0.26.5
        fi

        (
            echo "Building Release mode..."
            mkdir -p build-release
            cd build-release
            cmake .. -DCMAKE_BUILD_TYPE=release \
                "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS}" -DQORE_QCC_TEST_HOOKS=ON -DSINGLE_COMPILATION_UNIT=1 -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX}
            make -j${MAKE_JOBS}
            echo "Release build complete"
        ) &
        RELEASE_BUILD_PID=$!

        if ! wait $INSTALL_PID; then
            echo "Debug install failed"
            exit 1
        fi
        if ! wait $RELEASE_BUILD_PID; then
            echo "Release build failed"
            exit 1
        fi
        echo "Install and release build completed successfully"
    else
        # the build type of the build job (a Release build in build-alpine-arm64, qore#8725; debug otherwise)
        echo && echo "-- installing pre-built Qore ($(sed -n 's/^cmake_build_type=//p' \
            "${QORE_SRC_DIR}/build/qore-ci-build-artifact-info")); perf tests excluded, skipping release build --"
        cd ${QORE_SRC_DIR}/build
        cmake --install .
        cd ${QORE_SRC_DIR}
    fi
else
    # install tree-sitter CLI for astparser module build
    if ! command -v tree-sitter > /dev/null 2>&1; then
        echo && echo "-- installing tree-sitter CLI --"
        cargo install tree-sitter-cli@0.26.5
    fi

    if [ "$NEED_RELEASE_BUILD" = "1" ]; then
        echo && echo "-- building Qore Debug and Release in parallel --"

        (
            echo "Building Debug mode..."
            mkdir -p build
            cd build
            cmake .. -DCMAKE_BUILD_TYPE=debug \
                "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS}" -DQORE_QCC_TEST_HOOKS=ON -DSINGLE_COMPILATION_UNIT=1 -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX}
            make -j${MAKE_JOBS}
            # the mongodb module's C++ tests, while the objects are there (see run-mongodb-cpp-tests.sh)
            "${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh" --build "${QORE_SRC_DIR}/build" "${MAKE_JOBS}"
            make install
            echo "Debug build complete"
        ) &
        DEBUG_BUILD_PID=$!

        (
            echo "Building Release mode..."
            mkdir -p build-release
            cd build-release
            cmake .. -DCMAKE_BUILD_TYPE=release \
                "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS}" -DQORE_QCC_TEST_HOOKS=ON -DSINGLE_COMPILATION_UNIT=1 -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX}
            make -j${MAKE_JOBS}
            echo "Release build complete"
        ) &
        RELEASE_BUILD_PID=$!

        echo "Waiting for builds to complete..."
        if ! wait $DEBUG_BUILD_PID; then
            echo "Debug build failed"
            exit 1
        fi
        if ! wait $RELEASE_BUILD_PID; then
            echo "Release build failed"
            exit 1
        fi
        echo "Both builds completed successfully"
    else
        echo && echo "-- building Qore Debug; perf tests excluded, skipping release build --"
        mkdir -p build
        cd build
        cmake .. -DCMAKE_BUILD_TYPE=debug \
            "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS}" -DQORE_QCC_TEST_HOOKS=ON -DSINGLE_COMPILATION_UNIT=1 -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX}
        make -j${MAKE_JOBS}
        # the mongodb module's C++ tests, while the objects are there (see run-mongodb-cpp-tests.sh)
        "${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh" --build "${QORE_SRC_DIR}/build" "${MAKE_JOBS}"
        make install
        cd ${QORE_SRC_DIR}
        echo "Debug build complete"
    fi
fi

# Build artifacts contain build/qlib-qmod, while the source-tree symlinks made
# by the build job are outside the artifact. Restore them before in-tree tests
# use explicit qlib-relative qmod paths.
cmake \
    -DQORE_SOURCE_QLIB_DIR="${QORE_SRC_DIR}/qlib" \
    -DQORE_BUILD_QMOD_DIR="${QORE_SRC_DIR}/build/qlib-qmod" \
    -DQORE_QCC_FORMAT_STAMP="${QORE_SRC_DIR}/build/qcc-format.stamp" \
    -P "${QORE_SRC_DIR}/cmake/EnsureSourceQmodSymlinks.cmake"

# add Qore user and group
if ! grep -q "^qore:x:${QORE_GID}" /etc/group; then
    addgroup -g ${QORE_GID} qore
fi
if ! grep -q "^qore:x:${QORE_UID}" /etc/passwd; then
    adduser -u ${QORE_UID} -D -G qore -h /home/qore -s /bin/bash qore
fi

# Install gdb for crash diagnostics (captures backtraces on segfault).  This
# is strictly optional — gdb is only used to post-process core dumps after a
# segfault, and the tests themselves do not depend on it.  A failed install
# must not abort the test run.
#
# Alpine has broken apk installs in the past when the pinned base-image musl
# version (e.g. 1.2.5-r21) skews behind the repo's current musl-dbg
# dependency pin (e.g. 1.2.5-r22 with [!musl<1.2.5-r22]), causing apk to
# refuse the install with a long "unable to select packages" dependency
# chain.  When that happens, attempt an `apk upgrade` first to bring musl
# into sync; if that still fails, carry on without gdb — tests will just
# lose backtrace capture on segfault, which is diagnostic, not functional.
if ! command -v gdb > /dev/null 2>&1; then
    if ! apk add --no-cache gdb 2>/dev/null; then
        echo "WARNING: initial gdb install failed (likely apk repo drift vs. base image);"
        echo "WARNING: attempting 'apk upgrade' + retry..."
        apk upgrade --no-cache 2>/dev/null || true
        if ! apk add --no-cache gdb 2>/dev/null; then
            echo "WARNING: gdb install still failing — continuing without crash backtrace support"
        fi
    fi
fi

# Enable core dumps before dropping to qore user (needs root for /proc/sys writes): the pattern is the one every CI
# job on the node sets, as the node has only one (see ci-core-capture.sh); cores are kept in crash-dumps/ (the job
# artifact)
. "${QORE_SRC_DIR}/test/docker_test/ci-core-capture.sh"
qore_ci_setup_core_capture
CORE_DIR="${QORE_SRC_DIR}/crash-dumps"
mkdir -p "$CORE_DIR"
chown qore:qore "$CORE_DIR"

# own everything by the qore user
chown -R qore:qore ${QORE_SRC_DIR}

# Core tests need native modules from the image (for example yaml and xml), but
# must not see AOT user modules compiled by the image's older Qore. Native
# modules carry an API suffix; expose only those through an isolated link farm,
# and only those built for a module API that this qore loads (see
# ci-native-modules.sh).
. "${QORE_SRC_DIR}/test/docker_test/ci-native-modules.sh"
SYSTEM_BINARY_MODULE_DIR=$(${QORE_SRC_DIR}/build/qore --module-dir)
# The link farm is a directory of this run's own, so no other content has to be removed from it; the qore user that
# runs the tests reads it
CI_NATIVE_MODULE_DIR=$(mktemp -d "${TMPDIR:-/tmp}/qore-ci-native-modules.XXXXXX")
chmod 755 "${CI_NATIVE_MODULE_DIR}"
qore_ci_native_module_farm "${QORE_SRC_DIR}/build/qore" "${CI_NATIVE_MODULE_DIR}" "${SYSTEM_BINARY_MODULE_DIR}"

# run the tests against job-built modules, source qlib, and compatible native
# modules only. run_tests.sh prepends the build qmod and binary-module paths.
export QORE_MODULE_DIR=${QORE_SRC_DIR}/qlib:${CI_NATIVE_MODULE_DIR}
export QORE_MODULE_DIR_ONLY=1
cd ${QORE_SRC_DIR}

# The tests of the binary modules built with Qore are in their source directories (modules/*/test), which
# run_tests.sh runs only when named; those of a module this build did not make (mongodb is built only when libmongoc
# is found) are not run.  A job that runs a subset of the tests (QORE_TEST_DIRS) runs none of them.
QORE_TEST_EXTRA_DIRS=""
if [ -z "${QORE_TEST_DIRS}" ]; then
    for dir in modules/*/test; do
        mod=$(basename "$(dirname "${dir}")")
        if ls "${QORE_SRC_DIR}/build/modules/${mod}"/*.qmod > /dev/null 2>&1; then
            QORE_TEST_EXTRA_DIRS="${QORE_TEST_EXTRA_DIRS} ${dir}"
        else
            echo "-- no ${mod} module was built; its tests in ${dir} are not run --"
        fi
    done
fi

export QORE_DEBUG_BINARY="${QORE_SRC_DIR}/build/qore"
export QORE_LIBDIR="${QORE_SRC_DIR}/build"
TEST_LD_LIBRARY_PATH="${QORE_SRC_DIR}/build:${QORE_SRC_DIR}/build/lib:${QORE_SRC_DIR}/build/lib/.libs"
if [ "$NEED_RELEASE_BUILD" = "1" ]; then
    # Set up binary selector that uses Release for performance-sensitive tests
    chmod +x ./test/docker_test/qore_binary_selector.sh
    export QORE_RELEASE_BINARY="${QORE_SRC_DIR}/build-release/qore"
    export QORE_BINARY="${QORE_SRC_DIR}/test/docker_test/qore_binary_selector.sh"
    TEST_LD_LIBRARY_PATH="${TEST_LD_LIBRARY_PATH}:${QORE_SRC_DIR}/build-release:${QORE_SRC_DIR}/build-release/lib:${QORE_SRC_DIR}/build-release/lib/.libs"
else
    export QORE_RELEASE_BINARY=""
    export QORE_BINARY="${QORE_DEBUG_BINARY}"
fi

# Set up LIBQORE path for run_tests.sh (installed from the build job's build)
if [ -f "${QORE_SRC_DIR}/build/libqore.so" ]; then
    export LIBQORE_BINARY="${QORE_SRC_DIR}/build/libqore.so"
elif [ -f "${QORE_SRC_DIR}/build/libqore.dylib" ]; then
    export LIBQORE_BINARY="${QORE_SRC_DIR}/build/libqore.dylib"
fi

# Run tests with binary selector only when perf tests are included.
# Pass environment variables explicitly to gosu to ensure they're available in the test process
# Set LD_LIBRARY_PATH to ensure binaries use the correct libqore.so from build directory
if [ "$NEED_RELEASE_BUILD" = "1" ]; then
    echo && echo "-- running all tests (performance tests in Release mode, others in Debug) --"
else
    echo && echo "-- running tests with the pre-built Qore of the build job; performance tests excluded --"
fi
# the CPUs and memory the job may use, and (after the tests) its peak memory use (see ci-resource-report.sh); the
# tests run as many at a time as the pod's CPU and memory limits allow (QORE_TEST_JOBS, see run_tests.sh), unless the
# job sets QORE_TEST_JOBS; see run_tests.sh for the tests that run in a lane of their own
. "${QORE_SRC_DIR}/test/docker_test/ci-resource-report.sh"
qore_ci_resource_report "before the tests"
QORE_TEST_CGROUP=$(qore_ci_cgroup)
export QORE_TEST_CGROUP
QORE_TEST_JOBS="${QORE_TEST_JOBS:-$(qore_ci_test_jobs)}"
echo "QORE_TEST_JOBS=${QORE_TEST_JOBS}"
# the job's suites run to their ends and the job ends with the summary of the failing ones (see ci-suites.sh)
. "${QORE_SRC_DIR}/test/docker_test/ci-suites.sh"
TEST_RC=0
# the C++ tests of the mongodb module, with its URI corpus against the libmongoc of the image, as the RPM specs'
# %check runs them: the build job built them (see run-mongodb-cpp-tests.sh; qoretechnologies/qore#8944), and nothing
# is built here
qore_ci_suite "mongodb module C++ tests" gosu qore:qore env \
    QORE_TEST_DIRS="${QORE_TEST_DIRS:-}" \
    CI_NODE_INDEX="${CI_NODE_INDEX:-}" \
    LD_LIBRARY_PATH="${TEST_LD_LIBRARY_PATH}:${LD_LIBRARY_PATH:-}" \
    "${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh" "${QORE_SRC_DIR}/build"
# the root helper through which run_tests.sh captures the native call stacks of the processes of a test that exceeds
# its time limit (see ci-stack-capture.sh): the tests run as qore, whose debugger yama's ptrace_scope may not let attach
. "${QORE_SRC_DIR}/test/docker_test/ci-stack-capture.sh"
qore_ci_start_stack_capture qore
qore_ci_suite "Qore tests (run_tests.sh)" gosu qore:qore env \
    QORE_TEST_RETRY_FLAKY=1 \
    QORE_TEST_RETRY_ARTIFACT="${QORE_SRC_DIR}/passed-on-retry.txt" \
    QORE_DEBUG_BINARY="${QORE_DEBUG_BINARY}" \
    QORE_RELEASE_BINARY="${QORE_RELEASE_BINARY}" \
    QORE_BINARY="${QORE_BINARY}" \
    QORE_LIBDIR="${QORE_LIBDIR}" \
    QORE_MODULE_DIR="${QORE_MODULE_DIR}" \
    QORE_MODULE_DIR_ONLY="${QORE_MODULE_DIR_ONLY}" \
    QORE_EXCLUDE_PERF_TESTS="${QORE_EXCLUDE_PERF_TESTS}" \
    QORE_PERF_TESTS_ONLY="${QORE_PERF_TESTS_ONLY}" \
    QORE_TEST_EXTRA_DIRS="${QORE_TEST_EXTRA_DIRS}" \
    QORE_TEST_JOBS="${QORE_TEST_JOBS}" \
    LIBQORE_BINARY="${LIBQORE_BINARY}" \
    LD_LIBRARY_PATH="${TEST_LD_LIBRARY_PATH}:${LD_LIBRARY_PATH}" \
    QORE_TEST_STACK_CAPTURE_HELPER="${QORE_TEST_STACK_CAPTURE_HELPER}" \
    ./run_tests.sh
# no process of the job may outlive it (see ci-job-processes.sh)
qore_ci_stop_stack_capture
qore_ci_resource_report "after the tests"
# the databases, schemas and users that killed test runs (of this job or of earlier ones) left on the shared test
# database servers; a server that cannot be reached is reported, and the cleanup never fails the job
# the script needs modules that the build makes (yaml, json and reflection, through Util and the isolation modules):
# its module path is the one that run_tests.sh gives the tests, with the build's qmods and binary module directories
# before QORE_MODULE_DIR
LEFTOVERS_MODULE_DIR="${QORE_MODULE_DIR}"
for moddir in "${QORE_SRC_DIR}"/build/modules/*/; do
    if [ -d "${moddir}" ]; then
        LEFTOVERS_MODULE_DIR="${moddir%/}:${LEFTOVERS_MODULE_DIR}"
    fi
done
if [ -d "${QORE_SRC_DIR}/build/qlib-qmod" ]; then
    LEFTOVERS_MODULE_DIR="${QORE_SRC_DIR}/build/qlib-qmod:${LEFTOVERS_MODULE_DIR}"
fi
gosu qore:qore env \
    QORE_MODULE_DIR="${LEFTOVERS_MODULE_DIR}" \
    QORE_MODULE_DIR_ONLY="${QORE_MODULE_DIR_ONLY}" \
    LD_LIBRARY_PATH="${TEST_LD_LIBRARY_PATH}:${LD_LIBRARY_PATH}" \
    "${QORE_DEBUG_BINARY}" examples/test/docker_test/drop-test-run-leftovers.q || true

# the cores of the processes the tests started are kept with those of the tests
qore_ci_collect_cores "$CORE_DIR"
# the notice of QORE_CI_NATIVE_MODULE_API_TRANSITION (the native modules whose tests were skipped, or that it is not
# needed), at the end of the job's log
qore_ci_native_module_notice
qore_ci_suites_summary || TEST_RC=1
if [ "${TEST_RC}" != "0" ]; then
    qore_ci_end_job_processes || true
    exit ${TEST_RC}
fi

if [ "${drop_pgsql_schema}" = "1" ]; then
    cleanup_postgres_on_host
fi

# the runner ends the job only when no process the job started still holds its output
if ! qore_ci_end_job_processes; then
    exit 1
fi
