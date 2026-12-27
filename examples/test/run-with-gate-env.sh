#!/usr/bin/env bash
# Copyright (C) 2026 Qore Technologies, s.r.o.
# From the gated Qore source tree: run-with-gate-env.sh BUILD_DIR COMMAND [ARG...]
# The build's own modules take precedence. External installations contribute compatible native modules
# and their user-module sources. Local gates allow API transitions by default; set QORE_CI_NATIVE_MODULE_API_TRANSITION=0 for
# CI's strict check. Only CI's native-module helper decides which database variables to unset.
set -e
if (( $# < 2 )); then
    echo "usage: run-with-gate-env.sh BUILD_DIR COMMAND [ARG...]" >&2
    exit 2
fi
build_dir=$(cd -- "$1" && pwd -P)
shift
source "$(dirname -- "${BASH_SOURCE[0]}")/docker_test/ci-native-modules.sh"

case $(uname -s) in
    Linux) export LD_LIBRARY_PATH="$build_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" ;;
    Darwin) export DYLD_LIBRARY_PATH="$build_dir${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}" ;;
esac
export QORE_BINARY="$build_dir/qore"

# As in run_tests.sh, an explicit QORE_MODULE_DIR_ONLY selects the caller's external path, even if it is empty.
if [[ ${QORE_MODULE_DIR_ONLY+x} ]]; then
    external=${QORE_MODULE_DIR:-}
else
    external=$(cat "$build_dir/qore-external-module-dirs.txt")
fi
IFS=: read -r -a external_dirs <<< "$external"
native_dirs=()
module_path="$build_dir/qlib-qmod:$PWD/qlib"
for dir in "$build_dir"/modules/*; do
    [[ -d $dir ]] || continue
    native_dirs+=("$dir")
    module_path+=":$dir"
done
for dir in "${external_dirs[@]}"; do
    [[ -d $dir ]] || continue
    native_dirs+=("$(cd -- "$dir" && pwd -P)")
done

farm=$(mktemp -d "${TMPDIR:-/tmp}/qore-gate-modules.XXXXXXXX")
trap 'rm -rf -- "$farm"' EXIT
export QORE_CI_NATIVE_MODULE_API_TRANSITION=${QORE_CI_NATIVE_MODULE_API_TRANSITION-1}
qore_ci_native_module_farm "$QORE_BINARY" "$farm" "${native_dirs[@]}"
export QORE_MODULE_DIR="$module_path:$farm" QORE_MODULE_DIR_ONLY=1
# as in run_tests.sh: --keep-debuginfo=yes on glibc 2.38 to 2.41, for the qore#8693 entries of valgrind.supp, unless
# the caller gives the option; a getconf that fails (musl, macOS) is not an affected glibc
if [[ " ${VALGRIND_OPTS:-} " != *" --keep-debuginfo="* ]]; then
    glibc_version=$(getconf GNU_LIBC_VERSION 2>/dev/null) || glibc_version=
    case $glibc_version in
        "glibc 2.38"|"glibc 2.38."*|"glibc 2.39"|"glibc 2.39."*|"glibc 2.40"|"glibc 2.40."*|"glibc 2.41"|"glibc 2.41."*)
            VALGRIND_OPTS="--keep-debuginfo=yes${VALGRIND_OPTS:+ $VALGRIND_OPTS}"
            ;;
    esac
fi
# as in run_tests.sh: a valgrind that the command is or starts schedules its threads fairly (qore#8560); the caller's
# options last
export VALGRIND_OPTS="--fair-sched=yes${VALGRIND_OPTS:+ $VALGRIND_OPTS}"
# x86_64: gcm_ghash_avx in OpenSSL's crypto/modes/asm/ghash-x86_64.pl (seen in 3.5.5) sets registers to zero by copying
# them and computing x XOR x (at .Lshort_avx and .Ltail_avx).  Valgrind takes the result for undefined when the
# register was, and reports the use of a GCM tag that has the right value.  Without the CPU's MOVBE bit OpenSSL uses
# gcm_ghash_clmul instead, and keeps AES-NI.  No valgrind option sets a variable for the program it runs, so this is
# done only when the command itself is valgrind; a value that the caller gives is kept.
if [[ ${1##*/} == valgrind && -z ${OPENSSL_ia32cap+x} && $(uname -m) == x86_64 ]]; then
    export OPENSSL_ia32cap='~0x40000000000000'
fi
"$@"
