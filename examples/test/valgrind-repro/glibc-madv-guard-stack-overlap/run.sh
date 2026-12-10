#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Reproduces, with no Qore code, the valgrind 3.26.0 + glibc 2.42+ (Linux 6.13+) false positive
# reported in qore#8929, qore#8308, and qore#8062 (https://bugs.kde.org/show_bug.cgi?id=514297):
#
#   1. Plain valgrind intermittently reports "Invalid read" or "Invalid write" in big_frame() on the
#      thread's own stack (frame #0) because glibc installs guard pages with madvise(MADV_GUARD_INSTALL),
#      which valgrind does not track, causing overlapping stack registrations and a false stack-switch
#      when a cached stack is reused.  The outcome depends on valgrind scheduling and mmap placement, so
#      this script retries up to 5 times.
#   2. Under test/cpp/valgrind-noguard.c (MADV_GUARD_INSTALL -> EINVAL, falling back to mprotect(PROT_NONE)),
#      every thread stack is registered disjointly and valgrind reports 0 errors.
#
# Usage: run.sh; it needs valgrind and a C compiler on Linux >= 6.13 with glibc >= 2.42.

set -e
dir=$(cd "$(dirname "$0")" && pwd)
noguard_src=$dir/../../../../test/cpp/valgrind-noguard.c
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

cc -O0 -g -pthread "$dir/stack_overlap.c" -o "$tmp/stack_overlap"
cc -O2 "$noguard_src" -o "$tmp/valgrind-noguard"

echo "== stack_overlap.c under plain valgrind (expects Invalid read/write in big_frame() frame #0 on affected glibc/valgrind)"
plain_rc=0
for attempt in 1 2 3 4 5; do
    set +e
    VALGRIND_OPTS= valgrind --fair-sched=yes --error-exitcode=97 "$tmp/stack_overlap" >"$tmp/plain.log" 2>&1
    plain_rc=$?
    set -e
    if [ "$plain_rc" -eq 97 ]; then
        echo "reproduced on attempt $attempt (exit code $plain_rc):"
        cat "$tmp/plain.log"
        break
    fi
done
if [ "$plain_rc" -ne 97 ]; then
    echo "did not reproduce in 5 attempts (exit code $plain_rc)"
    cat "$tmp/plain.log"
fi

echo "== stack_overlap.c under valgrind-noguard (expects 0 errors)"
VALGRIND_OPTS= "$tmp/valgrind-noguard" valgrind --fair-sched=yes --error-exitcode=97 "$tmp/stack_overlap"
