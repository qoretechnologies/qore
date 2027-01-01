#!/bin/bash

set -e
set -x

# authenticate the clones CMake makes from github.com (see github-auth.sh)
. "$(dirname "$0")/github-auth.sh"

# macOS CI test script for GitLab Runner.
#
# Package manager preference: MacPorts (/opt/local) is preferred and used by
# the prof CI runner.  Homebrew (/opt/homebrew) is supported as a fallback for
# ad-hoc local runs only.  We detect MacPorts via /opt/local/bin/port (not
# just directory presence) so a stray /opt/homebrew tree on a MacPorts host
# does not flip the script into Homebrew mode.

PM=
if [ -x /opt/local/bin/port ]; then
    PM=macports
elif [ -x /opt/homebrew/bin/brew ]; then
    PM=homebrew
fi

if [ "$PM" = "macports" ]; then
    export PATH="/opt/local/bin:/opt/local/sbin:${PATH}"
    export PKG_CONFIG_PATH="/opt/local/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
    export LDFLAGS="-L/opt/local/lib ${LDFLAGS:-}"
    export CPPFLAGS="-I/opt/local/include ${CPPFLAGS:-}"
elif [ "$PM" = "homebrew" ]; then
    eval "$(/opt/homebrew/bin/brew shellenv)"
    HB="$(brew --prefix)"

    # Self-heal: install build-critical Homebrew packages that may be
    # missing from a stale Tart VM image (image was built before the
    # package was added to qore-test-base/prep-macos.sh).  CMakeLists
    # requires Eigen3, c-ares, Kerberos, and ICU unconditionally. brew
    # install is idempotent (no-op if already installed), so this is safe
    # to run on a fresh image too.
    REQUIRED_BREW_PKGS=(eigen krb5 c-ares icu4c coreutils)
    for pkg in "${REQUIRED_BREW_PKGS[@]}"; do
        if ! brew list "$pkg" >/dev/null 2>&1; then
            echo "=== Installing missing Homebrew package: $pkg ==="
            brew install "$pkg"
        fi
    done

    # Add keg-only package paths so CMake/find_program can locate them
    export PATH="${HB}/opt/coreutils/libexec/gnubin:${HB}/opt/bison/bin:${HB}/opt/flex/bin:${PATH}"
    # Ensure linker and pkg-config find Homebrew libraries (including keg-only)
    KEG_PKGS=(icu4c openssl@3 libxml2 libxslt zlib bzip2 expat readline ncurses libffi sqlite openldap krb5 c-ares libarchive curl libtool ossp-uuid libyaml)
    for pkg in "${KEG_PKGS[@]}"; do
        kp="$(brew --prefix "$pkg" 2>/dev/null)" || continue
        [ -d "$kp/lib/pkgconfig" ] && export PKG_CONFIG_PATH="$kp/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
        [ -d "$kp/lib" ] && export LDFLAGS="-L$kp/lib ${LDFLAGS:-}"
        [ -d "$kp/include" ] && export CPPFLAGS="-I$kp/include ${CPPFLAGS:-}"
    done
    export LDFLAGS="-L${HB}/lib ${LDFLAGS:-}"
    export CPPFLAGS="-I${HB}/include ${CPPFLAGS:-}"
    export PKG_CONFIG_PATH="${HB}/lib/pkgconfig:${PKG_CONFIG_PATH:-}"
fi

# Add cargo bin to PATH (tree-sitter CLI installed via cargo)
if [ -d "$HOME/.cargo/bin" ]; then
    export PATH="$HOME/.cargo/bin:${PATH}"
fi

# Setup source directory
QORE_SRC_DIR="${QORE_SRC_DIR:-$(pwd)}"
export QORE_SRC_DIR
cd "${QORE_SRC_DIR}"

./test/docker_test/print-ci-provenance.sh || true

# Number of parallel jobs (use sysctl on macOS)
MAKE_JOBS="${MAKE_JOBS:-$(sysctl -n hw.ncpu)}"

# Configure with CMake using the package-manager prefix selected above
case "$PM" in
    macports)
        CMAKE_PREFIX="/opt/local"
        PM_PREFIX="/opt/local"
        ;;
    homebrew)
        # Homebrew on Apple Silicon; include keg-only package prefixes for CMake
        HB_PREFIX="${HB:-/opt/homebrew}"
        CMAKE_PREFIX="${HB_PREFIX};${HB_PREFIX}/opt/icu4c;${HB_PREFIX}/opt/openssl@3;${HB_PREFIX}/opt/libxml2;${HB_PREFIX}/opt/ossp-uuid"
        PM_PREFIX="${HB_PREFIX}"
        ;;
    *)
        CMAKE_PREFIX=""
        PM_PREFIX=""
        ;;
esac

# With no argument, build and test in the same checkout for local runs.
BUILD_DIR="${QORE_SRC_DIR}/build"
if [ "${1:-}" = --test ]; then
    bash test/docker_test/macos-build-artifact.sh unpack
else
# Build phase
rm -rf "${BUILD_DIR}"
mkdir -p "${BUILD_DIR}"
if [ "${1:-}" = --build ]; then
    touch "${BUILD_DIR}/before-configure"
fi

# install Rust/cargo if not available (needed for tree-sitter-cli)
if ! command -v cargo > /dev/null 2>&1; then
    echo "=== Installing Rust toolchain ==="
    curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y --default-toolchain stable --profile minimal
    source "$HOME/.cargo/env"
fi

# install tree-sitter CLI for astparser module build
if ! command -v tree-sitter > /dev/null 2>&1; then
    echo "=== Installing tree-sitter CLI ==="
    cargo install tree-sitter-cli@0.26.5
fi

echo "=== Building Qore on macOS ==="
cd "${BUILD_DIR}"

# Find LLVM installation (Homebrew, MacPorts, manual install, or llvm-config)
LLVM_PREFIX=""
for dir in /opt/homebrew/opt/llvm /usr/local/opt/llvm /opt/homebrew/opt/llvm@* /usr/local/opt/llvm@*; do
    if [ -d "$dir" ]; then
        LLVM_PREFIX="$dir"
    fi
done
# Check MacPorts (highest version)
if [ -z "$LLVM_PREFIX" ]; then
    for dir in /opt/local/libexec/llvm-*; do
        if [ -d "$dir" ]; then
            LLVM_PREFIX="$dir"
        fi
    done
fi
# Check for manually installed LLVM (e.g., /usr/local/Cellar/llvm/*)
if [ -z "$LLVM_PREFIX" ]; then
    for dir in /usr/local/Cellar/llvm/*/lib/cmake/llvm; do
        if [ -d "$dir" ]; then
            LLVM_PREFIX="$(dirname "$(dirname "$(dirname "$dir")")")"
        fi
    done
fi
# Try llvm-config as last resort (works for manual/source installs)
if [ -z "$LLVM_PREFIX" ]; then
    if command -v llvm-config >/dev/null 2>&1; then
        LLVM_PREFIX="$(llvm-config --prefix)"
    fi
fi

BASE_QORE_MODULE_DIR="${QORE_MODULE_DIR:-}"
EXTRA_MODULE_DIRS=""

add_macos_module_dir() {
    [ -d "$1" ] && EXTRA_MODULE_DIRS="$1:${EXTRA_MODULE_DIRS}"
    return 0
}

add_macos_module_dirs() {
    qore_api_ver="$1"
    for p in "${PM_PREFIX}" /usr/local; do
        [ -z "$p" ] && continue
        if [ -n "$qore_api_ver" ]; then
            add_macos_module_dir "$p/lib/qore-modules/${qore_api_ver}"
            add_macos_module_dir "$p/share/qore-modules/${qore_api_ver}"
        fi
        add_macos_module_dir "$p/lib/qore-modules"
        add_macos_module_dir "$p/share/qore-modules"
    done
}

# AOT qlib compilation happens during `make` and can require pre-installed
# binary modules such as json/yaml/uuid, so expose their unversioned paths now.
add_macos_module_dirs ""
export QORE_MODULE_DIR="${EXTRA_MODULE_DIRS}${BASE_QORE_MODULE_DIR}"

CMAKE_PREFIX_PATH="${CMAKE_PREFIX}"
if [ -n "$LLVM_PREFIX" ]; then
    echo "Found LLVM at: $LLVM_PREFIX"
    if [ -n "$CMAKE_PREFIX_PATH" ]; then
        CMAKE_PREFIX_PATH="${CMAKE_PREFIX_PATH};${LLVM_PREFIX}"
    else
        CMAKE_PREFIX_PATH="${LLVM_PREFIX}"
    fi
fi

# Configure with CMake
# CMAKE_PREFIX_PATH includes package-manager dependencies and LLVM prefix if found
# the qmod build cache, when the job has one (see qmod-cache.sh)
. "${QORE_SRC_DIR}/test/docker_test/qmod-cache.sh"
qore_qmod_cache_setup "${QORE_SRC_DIR}"
# the C and C++ compiler cache, when the job has one (see ccache-ci.sh)
. "${QORE_SRC_DIR}/test/docker_test/ccache-ci.sh"
qore_ccache_setup
# CMake takes a semicolon-separated list. Use only the package prefixes selected above.
cmake_module_dirs=$(printf '%s' "${EXTRA_MODULE_DIRS%:}" | tr : ';')
# Apple make 3.81 cannot group parallel compiler diagnostics. Configure CMake and its recursive builds
# with the same GNU make 4 that honors the logged build's MAKEFLAGS, or use Ninja's grouped output.
if [ "${1:-}" = --build ]; then
    # The build job configures a clean tree once. With CONFIGURE_DEPENDS, Ninja -n cannot
    # run VerifyGlobs and plans regeneration even before we move the build.
    generator=(-G Ninja -DCMAKE_SUPPRESS_REGENERATION=ON)
elif command -v gmake >/dev/null && gmake --output-sync=target --version >/dev/null 2>&1; then
    generator=(-G "Unix Makefiles" "-DCMAKE_MAKE_PROGRAM=$(command -v gmake)")
elif command -v ninja >/dev/null; then
    generator=(-G Ninja)
else
    echo "The macOS CI build needs GNU make 4 (gmake) or Ninja for grouped compiler output" >&2
    exit 1
fi
# QORE_STACK_USAGE_REPORT: libqore's frame sizes for the stack usage check below (-fstack-usage does not change the
# code)
cmake .. "${generator[@]}" \
    "-DQORE_EXTERNAL_MODULE_DIRS=${QORE_EXTERNAL_MODULE_DIRS-${cmake_module_dirs}}" \
    -DCMAKE_BUILD_TYPE=release \
    -DQORE_QCC_TEST_HOOKS=ON \
    -DSINGLE_COMPILATION_UNIT=1 \
    -DQORE_STACK_USAGE_REPORT=ON \
    -DCMAKE_INSTALL_PREFIX="${INSTALL_PREFIX}" \
    -DCMAKE_PREFIX_PATH="${CMAKE_PREFIX_PATH}" \
    ${QMOD_CACHE_ARG:+"${QMOD_CACHE_ARG}"} \
    ${CCACHE_CMAKE_ARGS}

# Build; the compiler output is kept in build.log for check-build-warnings (see ci-build-log.sh)
. "${QORE_SRC_DIR}/test/docker_test/ci-build-log.sh"
qore_ci_build_logged "${BUILD_DIR}/build.log" cmake --build "${BUILD_DIR}" --parallel "${MAKE_JOBS}"
# the mongodb module's C++ tests (see run-mongodb-cpp-tests.sh); the working directory is the build directory here
"${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh" --build "${BUILD_DIR}" "${MAKE_JOBS}"
qore_ccache_finish
qore_qmod_cache_finish "${QORE_SRC_DIR}" "${BUILD_DIR}"

if [ "${1:-}" = --build ]; then
    cd "${QORE_SRC_DIR}"
    echo "=== Packing macOS build ==="
    exec bash test/docker_test/macos-build-artifact.sh pack
fi
fi  # build phase

echo "=== Running Tests ==="
# Keep space for test logs and artifacts if several children crash. Set both limits so
# run_tests.sh and its descendants cannot raise the core file size again.
ulimit -c 0
cd "${QORE_SRC_DIR}"
# every suite runs, also when an earlier one fails, and the job ends with the summary of the failing ones (see
# ci-suites.sh)
. "${QORE_SRC_DIR}/test/docker_test/ci-suites.sh"

# ld64 linker flags, BSD archives, canonical /var paths, prefix discovery, the relocated-install resolver (dylib
# aliases, Mach-O main-image rejection), libqore's install name and qcc modules' dependency on it (#9453),
# dataframe's direct binding to the same LLVM dylib as libqore (#10223) and the filesystem races seen on macOS.
# On Linux, test-cmake.sh discovers the entire suite (examples/test/runner in its two halves, runner-1 and runner-2).
qore_ci_suite "build-system tests (examples/test/cmake)" env QORE_QPP_EXECUTABLE="${BUILD_DIR}/qpp" \
    QORE_QCC_EXECUTABLE="${BUILD_DIR}/qcc" QORE_BINARY="${BUILD_DIR}/qore" QORE_TEST_BUILD_DIR="${BUILD_DIR}" \
    PYTHONPATH="${QORE_SRC_DIR}/examples/test/cmake${PYTHONPATH:+:${PYTHONPATH}}" \
    python3 -B -W error -m unittest -v \
        test_aot_link_config.AotLinkConfigTest.test_pkgconfig_interfaces_and_configuration_specific_imports_link \
        test_aot_prefix_maps.AotPrefixMapsTest.test_archive_is_independent_of_member_times_owners_and_modes \
        test_aot_prefix_maps.AotPrefixMapsTest.test_prefixes_match_canonical_source_paths \
        test_aot_runtime_identity_rebuild.AotRuntimeIdentityRebuildTest.test_identity_change_rebuilds_every_module \
        test_dataframe_llvm \
        test_qore_build_flags.QoreBuildFlagsTest.test_deployment_target_only_on_macos_and_when_set \
        test_qore_build_flags.QoreBuildFlagsTest.test_build_cache \
        test_package_configs.PackageConfigsTest.test_installed_config_with_empty_prefix \
        test_install_prefix.InstallPrefixTest.test_everything_below_the_prefix \
        test_install_prefix.InstallPrefixTest.test_libdir_directory_symlink_alias \
        test_install_prefix.InstallPrefixTest.test_static_embed_keeps_configured_dirs \
        test_install_prefix.InstallPrefixTest.test_startup_alloc_failure_fails_closed \
        test_install_prefix.InstallPrefixTest.test_aot_modules_name_no_build_tree \
        test_install_prefix.InstallPrefixTest.test_moved_install_loads_qcc_module \
        test_install_prefix.MachoInstallNameTest \
        test_package_redirects.PackageRedirectsTest.test_unwritable_parent_fails_before_discovery \
        test_package_redirects.PackageRedirectsTest.test_unwritable_directory_fails_before_discovery \
        test_qmod_cache.LockFileCreationRaceTest \
        test_qmod_cache.OpenOrCreateTest.test_link_is_not_followed \
        test_check_stack_usage.MachOObjectCodeTest \
        test_check_stack_usage.ObjectFormatTest

# the frames of the per-call path of interpreted code against the budgets of Apple clang (issue #5852, #8725): each
# byte more is a byte more at each level of a recursion.  A build whose compiler major version has no budget file is
# SKIPPED, and the job's log then has the frames of this compiler ("stack-usage-frame: " lines), which
# "tools/check-stack-usage.py --make-budgets <log>" turns into its budget file; a skipped check exits with 77, which the
# summary of the job shows as skipped (see ci-suites.sh: skipping is opt-in, with qore_ci_suite_skippable).  A build of
# a compiler major version that has a budget file but other flags, hardening or target fails (MISCALIBRATED): a change
# of the build's settings must not turn the check off
qore_ci_suite_skippable "stack frames of the call path (tools/stack-usage-budgets-arm64-apple-darwin-*.txt)" \
    python3 -I "${QORE_SRC_DIR}/tools/check-stack-usage.py" --skip-exit-code 77 "${BUILD_DIR}"
# The Mach-O loader checks exercise the qore and qcc just built (#7029).
# The stack diagnostics exercise Darwin's sample/lldb and attach restrictions.
# The export check reads the Mach-O export list with Darwin's nm -gU (qore#8546).
# The visibility check compiles a Mach-O dylib with an internal header before Qore.h (qore#9149).
qore_ci_suite "runner checks (examples/test/runner)" env QORE_TEST_BUILD_DIR="${BUILD_DIR}" \
    PYTHONPATH="${QORE_SRC_DIR}/examples/test/runner${PYTHONPATH:+:${PYTHONPATH}}" \
    python3 -B -W error -m unittest -v \
        test_loaded_libqore.LoadedLibqoreTest \
        test_libqore_exports \
        test_libqore_visibility \
        test_descendant_stacks.DescendantStacksTest.test_the_stacks_of_a_child_stuck_on_a_latch_are_printed \
        test_descendant_stacks.DescendantStacksTest.test_an_attach_that_the_system_refuses_is_reported_once_and_not_tried_again

# Core tests need native modules from the image (for example yaml and xml), but
# must not see the image's user modules: those were compiled against the Qore
# that built the image, so a job that changes a qlib API would be tested against
# third-party modules still speaking the old one.  Native modules carry an API
# suffix; expose only those through an isolated link farm.  This mirrors
# test-ubuntu.sh and test-alpine.sh, which build the same farm from
# `qore --module-dir`; macOS cannot use that here because the job configures
# with an empty CMAKE_INSTALL_PREFIX, so the built binary reports no usable
# module directory of its own — hence the same prefix probing as at build time.
# Only the modules built for a module API that this qore loads are exposed (see
# ci-native-modules.sh); a module in both prefixes is linked from the first.
# The link farm is a directory of this run's own, so no other content has to be removed from it
. "${QORE_SRC_DIR}/test/docker_test/ci-native-modules.sh"
CI_NATIVE_MODULE_DIR=$(mktemp -d "${TMPDIR:-/tmp}/qore-ci-native-modules.XXXXXX")
qore_ci_native_module_farm "${BUILD_DIR}/qore" "${CI_NATIVE_MODULE_DIR}" \
    "${PM_PREFIX:+${PM_PREFIX}/lib/qore-modules}" /usr/local/lib/qore-modules

# run the tests against job-built modules, source qlib, and compatible native
# modules only. run_tests.sh prepends the build qmod and binary-module paths.
export QORE_MODULE_DIR="${QORE_SRC_DIR}/qlib:${CI_NATIVE_MODULE_DIR}"
export QORE_MODULE_DIR_ONLY=1

# Run tests using the built qore binary
export PATH="${BUILD_DIR}:${PATH}"

# Skip max thread test on macOS - it can cause kernel panics on Apple Silicon
# when creating 8000+ threads overwhelms the pthread subsystem
export SKIP_MAX_THREAD_TEST=1

# Increase timeout for macOS - WebSocketH2PerfTest is slow with -penable-debug flag
# even in Release mode on macOS CI. Default 300s is not enough.
export TEST_TIMEOUT=600

# Raise the file descriptor limit — macOS defaults to 256 which is too low for
# tests that create many sockets (e.g. AsyncSocketIo scalability test needs ~430)
ulimit -n 4096

# The tests of the binary modules built with Qore are in their source directories (modules/*/test), which
# run_tests.sh runs only when named; those of a module this build did not make (mongodb is built only when libmongoc
# is found) are not run.  A job that runs a subset of the tests (QORE_TEST_DIRS) runs none of them.
QORE_TEST_EXTRA_DIRS=""
if [ -z "${QORE_TEST_DIRS:-}" ]; then
    for dir in modules/*/test; do
        mod=$(basename "$(dirname "${dir}")")
        if ls "${BUILD_DIR}/modules/${mod}"/*.qmod > /dev/null 2>&1; then
            QORE_TEST_EXTRA_DIRS="${QORE_TEST_EXTRA_DIRS} ${dir}"
        else
            echo "-- no ${mod} module was built; its tests in ${dir} are not run --"
        fi
    done
fi
export QORE_TEST_EXTRA_DIRS

# The job runs the tests that declare "# test-platform: macos - <why>" (see run_tests.sh): the tests whose checks
# depend on the platform; the Linux jobs run every test.  A pipeline that sets QORE_TEST_PLATFORM_SUBSET to an empty
# value runs every test here too.  It is set only now, as nothing the build runs reads it.
QORE_TEST_PLATFORM_SUBSET="${QORE_TEST_PLATFORM_SUBSET-macos}"
export QORE_TEST_PLATFORM_SUBSET

# The tests run as many at a time as the machine has CPUs (the VM's size is set in the runner, so it is read here),
# unless QORE_TEST_JOBS says otherwise; see run_tests.sh for the tests that run in a lane of their own
QORE_TEST_JOBS="${QORE_TEST_JOBS:-$(sysctl -n hw.ncpu)}"
export QORE_TEST_JOBS
. ./test/docker_test/ci-resource-report.sh
qore_ci_resource_report "before the tests"

# the C++ tests of the mongodb module, with its URI corpus against the libmongoc of the machine, as the RPM specs'
# %check runs them (see run-mongodb-cpp-tests.sh; qoretechnologies/qore#8944)
qore_ci_suite "mongodb module C++ tests" "${QORE_SRC_DIR}/test/docker_test/run-mongodb-cpp-tests.sh" "${BUILD_DIR}"

# Run the test suite (QORE_TEST_OPTS is read from the environment by run_tests.sh)
export QORE_TEST_RETRY_FLAKY=1
export QORE_TEST_RETRY_ARTIFACT="${QORE_SRC_DIR}/passed-on-retry.txt"
qore_ci_suite "Qore tests (run_tests.sh)" ./run_tests.sh
unset QORE_TEST_RETRY_FLAKY QORE_TEST_RETRY_ARTIFACT
qore_ci_resource_report "after the tests"
# the notice of QORE_CI_NATIVE_MODULE_API_TRANSITION (the native modules whose tests were skipped, or that it is not
# needed), at the end of the job's log
qore_ci_native_module_notice
if ! qore_ci_suites_summary; then
    exit 1
fi

echo "=== macOS CI Tests Complete ==="
