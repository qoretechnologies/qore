#!/bin/sh
# -*- mode: sh -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Sourced by the CI scripts that build or test Qore on Ubuntu (build.sh, test-ubuntu.sh): selects the C and C++
# compilers of the job.  The Linux jobs build with the image's gcc, except the ubuntu-arm64 pair, which builds and tests
# with clang (QORE_CI_COMPILER=clang in .gitlab-ci.yml): without a Linux clang build, a clang-only failure on Linux
# reached the batches unseen (qore#8406: no clang build of libqore linked).  The test job needs the same compiler as
# its build job: qcc links the code that it compiles with the compiler that built Qore (cxx in aot-link.conf), and the
# test job builds the release build of the performance tests itself.

#! qore_ci_use_compiler [<build dir>]: exports CC and CXX for the compiler that QORE_CI_COMPILER names (gcc, the
#  default, or clang)
#  For clang it takes the clang of the newest LLVM of the image (/usr/lib/llvm-N), or, given the build directory of a
#  build that was made with clang (the test job's build/ artifact), the clang that its aot-link.conf names (cxx), so
#  that the test job uses its build job's compiler.  The clang is installed when the image lacks it, as qore-test-base
#  has none yet; the time of the installation is shown.  Returns non-zero if the compiler is unknown, if the build
#  directory's compiler is not a clang-N, or if it cannot be installed.
qore_ci_use_compiler() {
    case "${QORE_CI_COMPILER:-gcc}" in
        gcc)
            return 0
            ;;
        clang)
            ;;
        *)
            echo "ERROR: unknown QORE_CI_COMPILER '${QORE_CI_COMPILER}' (gcc or clang)" >&2
            return 1
            ;;
    esac

    if [ -n "${1:-}" ] && [ -f "$1/aot-link.conf" ]; then
        # the compiler of the build: cxx=/usr/bin/clang++-N
        _qore_ci_cxx=$(sed -n 's/^cxx=//p' "$1/aot-link.conf")
        _qore_ci_llvm_major=${_qore_ci_cxx##*/clang++-}
        case "${_qore_ci_llvm_major}" in
            ''|*[!0-9]*)
                echo "ERROR: QORE_CI_COMPILER=clang: the build in $1 was made with '${_qore_ci_cxx}', not a" \
                    "clang++-N" >&2
                return 1
                ;;
        esac
    else
        _qore_ci_llvm_dir=$(ls -d /usr/lib/llvm-* 2>/dev/null | sort -V | tail -1)
        if [ -z "${_qore_ci_llvm_dir}" ]; then
            echo "ERROR: QORE_CI_COMPILER=clang: the image has no LLVM in /usr/lib/llvm-N" >&2
            return 1
        fi
        _qore_ci_llvm_major=${_qore_ci_llvm_dir##*/llvm-}
    fi
    if ! command -v "clang++-${_qore_ci_llvm_major}" > /dev/null 2>&1; then
        echo && echo "-- installing clang-${_qore_ci_llvm_major} (the image has none) --"
        _qore_ci_start=$(date +%s)
        if ! command -v apt-get > /dev/null 2>&1; then
            echo "ERROR: QORE_CI_COMPILER=clang: no clang-${_qore_ci_llvm_major} and no apt-get to install it" >&2
            return 1
        fi
        apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
            "clang-${_qore_ci_llvm_major}" || return 1
        echo "-- clang-${_qore_ci_llvm_major} installed in $(($(date +%s) - _qore_ci_start)) s --"
    fi
    CC="clang-${_qore_ci_llvm_major}"
    CXX="clang++-${_qore_ci_llvm_major}"
    export CC CXX
    echo "-- compilers: CC=${CC} CXX=${CXX} ($(${CXX} --version | head -1)) --"
}
