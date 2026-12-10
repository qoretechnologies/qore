#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Reproduces, with no Qore code, the valgrind 3.26.0 + glibc 2.42+ (Linux 6.13+) false positive
# reported in qore#8929, qore#8308, and qore#8062 (https://bugs.kde.org/show_bug.cgi?id=514297):
#
#   1. Plain valgrind intermittently reports "Invalid read" or "Invalid write" in big_frame() on the
#      thread's own stack (frame #0) because glibc installs guard pages with madvise(MADV_GUARD_INSTALL),
#      which valgrind does not track, causing overlapping stack registrations and a false stack-switch
#      when a cached stack is reused.  The outcome depends on valgrind scheduling and mmap placement: it
#      reproduces in most runs on a lightly loaded host and far less often under heavy load (roughly 1 in 4
#      to 1 in 17 observed).  This script retries up to ATTEMPTS times (default 5); "did not reproduce" on a
#      busy host does not show the host is unaffected.
#   2. Under test/cpp/valgrind-noguard.c (MADV_GUARD_INSTALL -> EINVAL, falling back to mprotect(PROT_NONE)),
#      every thread stack is registered disjointly and valgrind reports 0 errors.
#
# Usage: [ATTEMPTS=5] run.sh; it needs valgrind and a C compiler on Linux >= 6.13 with glibc >= 2.42.

set -e
dir=$(cd "$(dirname "$0")" && pwd)
noguard_src=$dir/../../../../test/cpp/valgrind-noguard.c
attempts=${ATTEMPTS:-5}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

cc -O0 -g -pthread -Wall -Wextra -Werror "$dir/stack_overlap.c" -o "$tmp/stack_overlap"
cc -O2 -Wall -Wextra -Werror "$noguard_src" -o "$tmp/valgrind-noguard"

echo "== stack_overlap.c under plain valgrind (expects Invalid read/write in big_frame() on affected glibc/valgrind)"
plain_rc=0
reproduced=0
attempt=1
while [ "$attempt" -le "$attempts" ]; do
    set +e
    VALGRIND_OPTS= valgrind --fair-sched=yes --error-exitcode=97 "$tmp/stack_overlap" >"$tmp/plain.log" 2>&1
    plain_rc=$?
    set -e
    if [ "$plain_rc" -eq 97 ]; then
        if grep -q 'big_frame' "$tmp/plain.log"; then
            echo "reproduced on attempt $attempt (exit code $plain_rc):"
            cat "$tmp/plain.log"
            reproduced=1
            break
        fi
        echo "unexpected valgrind error (no big_frame frame) on attempt $attempt (exit code $plain_rc):" >&2
        cat "$tmp/plain.log" >&2
        exit 1
    fi
    attempt=$((attempt + 1))
done
if [ "$reproduced" -eq 0 ]; then
    echo "did not reproduce in $attempts attempts (exit code $plain_rc); on a busy host this does not show the host is unaffected (try ATTEMPTS=20)"
    cat "$tmp/plain.log"
fi

echo "== stack_overlap.c under valgrind-noguard (expects 0 errors)"
VALGRIND_OPTS= "$tmp/valgrind-noguard" valgrind --fair-sched=yes --error-exitcode=97 "$tmp/stack_overlap"
