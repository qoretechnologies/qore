/* Copyright (C) 2026 Qore Technologies, s.r.o.
 *
 * Reproduces, with no Qore code, the "possibly lost" report that the suppression icu-unified-cache-plural-rules in
 * examples/test/valgrind.supp covers (qore#9171): a single icu::PluralRules::forLocale() lookup whose returned
 * PluralRules object is freed via std::unique_ptr still leaves ICU's process-wide UnifiedCache holding interior
 * pointers to refcounted icu::UnicodeString buffers at exit.
 */
#include <cstdio>
#include <memory>
#include <unicode/locid.h>
#include <unicode/plurrule.h>
#include <unicode/utypes.h>

int main() {
    UErrorCode err = U_ZERO_ERROR;
    std::unique_ptr<icu::PluralRules> pr(icu::PluralRules::forLocale(icu::Locale("en"), err));
    if (U_FAILURE(err) || !pr) {
        std::fprintf(stderr, "PluralRules::forLocale(): %s\n", u_errorName(err));
        return 1;
    }
    return 0;
}
