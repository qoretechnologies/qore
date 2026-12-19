#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Reproduces, with no Qore code, the reports that the qore#8693 entries of qore.supp cover: the allocations of the ELF
# constructors of ONNX Runtime (the ml module's dependency) and libgomp (the ocr module's, through tesseract) are
# reported as definitely lost by a process that loaded them as dependencies of a library opened with dlopen() and
# that has an iconv (gconv) module loaded at exit.  valgrind calls glibc's __libc_freeres() at exit, which frees the
# dependency lists of the loaded objects and then closes the gconv modules; that close unloads every object that
# dlopen() loaded only as a dependency, so the static data that pointed to the blocks is gone when the leaks are
# searched.  Natively, __libc_freeres() never runs and nothing is unloaded.
#
# The runs below: (1) without the conversion: no leak; (2) with it: the libraries' blocks are definitely lost and
# LD_DEBUG=files shows their link maps destroyed after the "calling fini" lines of the exit; (3) with it and
# --run-libc-freeres=no: nothing definitely lost, but the dynamic linker's own memory is reported as possibly lost
# (two blocks of 2,304 bytes, allocated by _dl_find_object_update() in the dlopen() of the library and of the gconv
# module), which would need a suppression of those ld.so frames of its own and the option in every valgrind command,
# so it is not used; (4) with it and qore.supp, without
# --keep-debuginfo=yes: all six blocks are reported (exit code 97), as the entries name the unloaded libraries'
# objects, which valgrind knows only with that option; (5) as (4), with --keep-debuginfo=yes: no error.
# Seen with glibc 2.39, valgrind 3.22.0, ONNX Runtime 1.24.1 and libgomp 14 (aarch64); glibc 2.38 to 2.41 are
# affected (2.38 by source; earlier releases not checked), while glibc 2.42 and later unload no dependency (glibc
# commit d12cb8e45232 frees the dependency lists after closing the gconv modules), so runs (2), (4) and (5) report no
# block there (not checked; run (3)'s possibly lost blocks of the dynamic linker do not depend on it).
# Usage: run.sh; it needs valgrind, a C compiler, libonnxruntime.so.1 and libgomp (with omp.h) where the compiler and
# the dynamic linker find them.

set -e
dir=$(cd "$(dirname "$0")" && pwd)
supp=$dir/../../../../qore.supp
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

cc -shared -fPIC -fopenmp "$dir/dep.c" -l:libonnxruntime.so.1 -o "$tmp/libdep.so"
cc "$dir/main.c" -ldl -o "$tmp/main"

echo "== (1) dlopen() only"
VALGRIND_OPTS= valgrind --leak-check=full "$tmp/main" "$tmp/libdep.so"

echo "== (2) dlopen() and a conversion to ISO-8859-1"
LD_DEBUG=files LD_DEBUG_OUTPUT="$tmp/ld" VALGRIND_OPTS= valgrind --leak-check=full "$tmp/main" "$tmp/libdep.so" iconv
grep -h "destroying link map" "$tmp"/ld.* \
    || echo "no object unloaded at exit: glibc >= 2.42 frees the dependency lists after closing the gconv modules"

echo "== (3) as (2), with --run-libc-freeres=no"
VALGRIND_OPTS= valgrind --leak-check=full --run-libc-freeres=no "$tmp/main" "$tmp/libdep.so" iconv

echo "== (4) as (2), with $supp, without --keep-debuginfo=yes"
rc=0
VALGRIND_OPTS= valgrind --leak-check=full --errors-for-leak-kinds=definite,indirect --error-exitcode=97 \
    --suppressions="$supp" "$tmp/main" "$tmp/libdep.so" iconv || rc=$?
case $rc in
    97) echo "== (4) exit code 97: all blocks are reported, as qore.supp matches them only with --keep-debuginfo=yes" ;;
    0) echo "== (4) exit code 0: no block reported (nothing unloaded, or other frames than these entries name)" ;;
    *) echo "== (4) failed with exit code $rc" >&2; exit "$rc" ;;
esac

echo "== (5) as (4), with --keep-debuginfo=yes"
VALGRIND_OPTS= valgrind --leak-check=full --keep-debuginfo=yes --errors-for-leak-kinds=definite,indirect \
    --error-exitcode=97 --suppressions="$supp" "$tmp/main" "$tmp/libdep.so" iconv
