#!/bin/sh
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Reproduces, with no Qore code, the "possibly lost" report that the suppression icu-unified-cache-plural-rules in
# examples/test/valgrind.supp covers (qore#9171): icu::PluralRules::forLocale() caches SharedPluralRules in ICU's
# process-wide UnifiedCache, whose icu::UnicodeString heap buffers are stored via interior pointers past a 4-byte
# refcount header.  plural_rules.cpp makes one PluralRules::forLocale("en") call and frees the returned object via
# std::unique_ptr; the first run below reports "possibly lost" (688 bytes in 2 blocks on ICU 78; the exact byte count
# varies by ICU version) under UnifiedCache::_get() <- PluralRules::createSharedInstance() <- PluralRules::forLocale(),
# and the second run with the suppressions file reports 0 errors.
# Usage: run.sh; it needs valgrind, a C++17 compiler, and the ICU headers and libraries (libicui18n, libicuuc).

set -e
dir=$(cd "$(dirname "$0")" && pwd)
supp=$dir/../../valgrind.supp
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT INT TERM

c++ -std=c++17 "$dir/plural_rules.cpp" -licui18n -licuuc -o "$tmp/plural_rules"

echo "== plural_rules.cpp without suppressions"
VALGRIND_OPTS= valgrind --leak-check=full --show-leak-kinds=definite,indirect,possible "$tmp/plural_rules"

echo "== plural_rules.cpp with $supp"
VALGRIND_OPTS= valgrind --leak-check=full --show-leak-kinds=definite,indirect,possible \
    --errors-for-leak-kinds=definite,indirect,possible --error-exitcode=97 \
    --suppressions="$supp" "$tmp/plural_rules"
