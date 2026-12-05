#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Reproduces, with no Qore code, the leak that the suppression libsasl2-2.1.28-gs2-client-plugin-table in
# examples/test/valgrind.supp covers (qore#8556): Cyrus SASL 2.1.28's GS2 plugin (libgs2.so of libsasl2-modules)
# allocates its table of client mechanisms in gs2_client_plug_init() and its mech_free (gs2_common_mech_free()) never
# frees it, so sasl_client_done() leaves it behind.  mongoc_init() calls sasl_client_init() and mongoc_cleanup() calls
# sasl_client_done(), so a process that loads the mongodb module reports it at exit although the module calls
# mongoc_cleanup().  init_done.c makes only those two calls; the first run below reports "212 (192 direct, 20
# indirect) bytes in 1 blocks are definitely lost" (the size depends on the GSS-API mechanisms installed) under
# sasl_client_add_plugin() <- sasl_client_init(), with gs2_client_plug_init() as a frame (--keep-debuginfo=yes names
# it: the plugin is unloaded by then); the second run, with the suppressions file, reports no leak (its first entry,
# which names the plugin's frames, matches; the second entry is bound to libmongoc and covers the Qore runs without
# --keep-debuginfo=yes).  Fixed upstream by
# cyrusimap/cyrus-sasl#968 (bf026182bf, not in a release as of 2.1.28); remove the suppression when the distributions
# ship the fix.
# Usage: run.sh; it needs valgrind, a C compiler, the libsasl2 headers and the libsasl2 GS2 plugin (libsasl2-modules).

set -e
dir=$(cd "$(dirname "$0")" && pwd)
supp=$dir/../../valgrind.supp
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

cc "$dir/init_done.c" -lsasl2 -o "$tmp/init_done"

echo "== init_done.c without suppressions"
VALGRIND_OPTS= valgrind --leak-check=full --keep-debuginfo=yes "$tmp/init_done"

echo "== init_done.c with $supp"
VALGRIND_OPTS= valgrind --leak-check=full --keep-debuginfo=yes --errors-for-leak-kinds=definite,indirect \
    --error-exitcode=97 --suppressions="$supp" "$tmp/init_done"
