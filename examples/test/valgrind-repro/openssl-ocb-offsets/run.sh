#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Reproduces, with no Qore code, the invalid read that the suppressions openssl-ocb-offsets-encrypt and
# openssl-ocb-offsets-decrypt in examples/test/valgrind.supp cover: on x86_64 with AES-NI, OpenSSL's AES-OCB code reads
# 16 bytes after its table of offsets (https://github.com/openssl/openssl/issues/34408; proposed fix:
# https://github.com/openssl/openssl/pull/34409).  Remove the suppressions when the distributions ship a fix.
# ocb_read.c makes two valid calls of EVP_CipherUpdate(), with 1 block and with 30.  Without suppressions valgrind
# reports "Invalid read of size 16" for "encrypt" and "decrypt"; with the suppressions file it reports nothing for them,
# and still reports the two errors of a caller: "input", an input buffer that is too short, which the same OpenSSL
# functions read, and "own", the same kind of read in the program itself.
# Usage: run.sh; it needs valgrind, a C compiler and the OpenSSL headers.

set -e
dir=$(cd "$(dirname "$0")" && pwd)
supp=$dir/../../valgrind.supp
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

cc -g -O1 "$dir/ocb_read.c" -lcrypto -o "$tmp/ocb_read"

for mode in encrypt decrypt; do
    echo "== $mode without suppressions"
    VALGRIND_OPTS= valgrind -q "$tmp/ocb_read" $mode
    echo "== $mode with $supp"
    VALGRIND_OPTS= valgrind -q --error-exitcode=97 --suppressions="$supp" "$tmp/ocb_read" $mode
done
for mode in input own; do
    echo "== $mode with $supp: still reported"
    rc=0
    VALGRIND_OPTS= valgrind -q --error-exitcode=97 --suppressions="$supp" "$tmp/ocb_read" $mode || rc=$?
    [ $rc -eq 97 ] || { echo "$mode: not reported (exit code $rc)"; exit 1; }
done
