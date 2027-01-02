/* -*- indent-tabs-mode: nil -*- */
/*
    QoreNumberNode.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>
#include "qore/intern/ql_math.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/QoreFormatBounds.h"
#include "qore/intern/qore_date_private.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"
#include "qore/intern/qore_thread_intern.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <memory>
#include <string>

// The significand contains a possible leading minus sign and decimal digits only.
// Work in a local string so a cancellation never appends a partial result to the caller's destination.
static int qore_format_round_trip_digits(QoreString& str, const std::string& significand, int64 exponent,
        bool scientific, ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "formatting a round-trip number")) {
        return -1;
    }
    assert(!significand.empty());
    bool negative = significand[0] == '-';
    size_t start = negative ? 1 : 0;
    size_t end = significand.size();
    size_t count = 0;
    while (end > start + 1 && significand[end - 1] == '0') {
        if (!(++count % 100) && qore_check_cancel(xsink, "formatting a round-trip number")) {
            return -1;
        }
        --end;
    }
    assert(end > start);
    size_t digits = end - start;
    QoreString result;
    if (negative) {
        result.concat('-');
    }
    auto appendZeros = [&](int64 zeros) -> int {
        assert(zeros >= 0);
        while (zeros) {
            if (qore_check_cancel(xsink, "expanding a decimal exponent")) {
                return -1;
            }
            unsigned chunk = static_cast<unsigned>(std::min<int64>(zeros, 65536));
            result.addch('0', chunk);
            zeros -= chunk;
        }
        return 0;
    };
    if (scientific) {
        result.concat(significand[start]);
        if (digits > 1) {
            result.concat('.');
            result.concat(significand.data() + start + 1, digits - 1);
        }
        result.sprintf("e" QLLD, exponent - 1);
    } else if (exponent <= 0) {
        result.concat("0.");
        if (appendZeros(-exponent)) {
            return -1;
        }
        result.concat(significand.data() + start, digits);
    } else if (static_cast<uint64_t>(exponent) >= digits) {
        result.concat(significand.data() + start, digits);
        if (appendZeros(exponent - static_cast<int64>(digits))) {
            return -1;
        }
    } else {
        size_t point = static_cast<size_t>(exponent);
        result.concat(significand.data() + start, point);
        result.concat('.');
        result.concat(significand.data() + start + point, digits - point);
    }
    if (qore_check_cancel(xsink, "formatting a round-trip number")) {
        return -1;
    }
    str.concat(result.c_str(), result.size());
    return 0;
}

int qore_number_private::getFloatRoundTripString(QoreString& str, double value, bool scientific,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "formatting a round-trip float")) {
        return -1;
    }
    if (!std::isfinite(value)) {
        str.concat(std::isnan(value) ? "NaN" : std::signbit(value) ? "-INF" : "INF");
        return 0;
    }
    if (!value) {
        str.concat(std::signbit(value) ? "-0" : "0");
        if (scientific) {
            str.concat("e0");
        }
        return 0;
    }
    // Scientific to_chars minimizes significant digits. Expanding this result gives the same
    // decimal value in plain notation; fixed to_chars can instead emit hundreds of integer digits.
    char buffer[64]; // double: sign, 17 digits, decimal point, e, exponent sign and at most 3 exponent digits
    auto converted = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::scientific);
    if (converted.ec != std::errc()) {
        xsink->raiseException("NUMBER-CONVERSION-ERROR", "could not format a floating-point value");
        return -1;
    }
    std::string text(buffer, converted.ptr);
    size_t e = text.find('e');
    assert(e != std::string::npos);
    const char* exp_start = text.data() + e + 1;
    if (*exp_start == '+') {
        ++exp_start;
    }
    int exponent;
    auto parsed = std::from_chars(exp_start, text.data() + text.size(), exponent);
    if (parsed.ec != std::errc() || parsed.ptr != text.data() + text.size()) {
        xsink->raiseException("NUMBER-CONVERSION-ERROR", "could not read a formatted decimal exponent");
        return -1;
    }
    text.resize(e);
    size_t point = text.find('.');
    if (point != std::string::npos) {
        text.erase(point, 1);
    }
    return qore_format_round_trip_digits(str, text, exponent + 1, scientific, xsink);
}

int qore_number_private::getRoundTripString(QoreString& str, bool scientific, ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "formatting a round-trip number")) {
        return -1;
    }
    if (!mpfr_number_p(num)) {
        str.concat(mpfr_nan_p(num) ? "NaN" : mpfr_signbit(num) ? "-INF" : "INF");
        return 0;
    }
    if (mpfr_zero_p(num)) {
        str.concat(mpfr_signbit(num) ? "-0" : "0");
        if (scientific) {
            str.concat("e0");
        }
        return 0;
    }
    mpfr_exp_t exponent;
    using MpfrString = std::unique_ptr<char, decltype(&mpfr_free_str)>;
    MpfrString raw(mpfr_get_str(nullptr, &exponent, 10, 0, num, QORE_MPFR_RND), &mpfr_free_str);
    if (!raw) {
        xsink->raiseException("NUMBER-CONVERSION-ERROR", "could not format a number's significand");
        return -1;
    }
    std::string selected(raw.get());
    size_t low = 1;
    size_t high = selected.size() - (selected[0] == '-' ? 1 : 0);
    // MPFR's automatic digit count is a proven round-trip upper bound at this precision.
    // Decimal grids nest as precision increases: existence of a valid candidate is monotone.
    // Test both neighbors, since binary rounding intervals at powers of two are asymmetric.
    // A nearest-only test can miss the shortest valid decimal on the wider side of the interval.
    qore_number_private restored(mpfr_get_prec(num));
    auto selectDigits = [&](size_t digits, std::string& candidate, mpfr_exp_t& candidate_exp) -> bool {
        for (mpfr_rnd_t rounding : {MPFR_RNDN, MPFR_RNDD, MPFR_RNDU}) {
            if (qore_check_cancel(xsink, "finding a round-trip decimal significand")) {
                return false;
            }
            MpfrString text(mpfr_get_str(nullptr, &candidate_exp, 10, digits, num, rounding), &mpfr_free_str);
            if (!text) {
                xsink->raiseException("NUMBER-CONVERSION-ERROR", "could not format a number's significand");
                return false;
            }
            QoreString input;
            input.sprintf("%se" QLLD, text.get(), static_cast<int64>(candidate_exp) - static_cast<int64>(digits));
            int rc = mpfr_set_str(restored.num, input.c_str(), 10, QORE_MPFR_RND);
            if (rc) {
                xsink->raiseException("NUMBER-CONVERSION-ERROR", "could not parse a decimal significand");
                return false;
            }
            if (mpfr_equal_p(num, restored.num)) {
                candidate = text.get();
                return true;
            }
        }
        return false;
    };
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        std::string candidate;
        mpfr_exp_t candidate_exp;
        bool matches = selectDigits(mid, candidate, candidate_exp);
        if (*xsink) {
            return -1;
        }
        if (matches) {
            high = mid;
            selected = std::move(candidate);
            exponent = candidate_exp;
        } else {
            low = mid + 1;
        }
    }
    return qore_format_round_trip_digits(str, selected, static_cast<int64>(exponent), scientific, xsink);
}

// At the guarded storage precision, adjacent decimal candidates are many binary ulps apart.
// Rounding to that grid skips any trailing run of zeros (or carries a run of nines). If the
// result restores the input, no shorter decimal can restore it with a different value:
// every shorter decimal is also on this grid. Otherwise use the general shortest-string search.
static int qore_decimal_round_trip(QoreString& str, const qore_number_private& value, size_t digits,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "formatting a round-trip number")) {
        return -1;
    }
    mpfr_exp_t exponent;
    std::unique_ptr<char, decltype(&mpfr_free_str)> raw(
        mpfr_get_str(nullptr, &exponent, 10, digits, value.num, QORE_MPFR_RND), &mpfr_free_str);
    if (raw) {
        QoreString input;
        input.sprintf("%se" QLLD, raw.get(), static_cast<int64>(exponent) - static_cast<int64>(digits));
        qore_number_private restored(mpfr_get_prec(value.num));
        if (!mpfr_set_str(restored.num, input.c_str(), 10, QORE_MPFR_RND) && mpfr_equal_p(value.num, restored.num)) {
            return qore_format_round_trip_digits(str, raw.get(), static_cast<int64>(exponent), false, xsink);
        }
    }
    return value.getRoundTripString(str, false, xsink);
}

int qore_number_private::getDecimalString(QoreString& str, int precision, int scale, ExceptionSink* xsink) const {
    size_t start = str.size();
    qore_number_rounding_info_t rounding;
    getAsString(str, true, 10, &rounding);
    // the display string is the value, unless its rounding removed digits after a run of 0 or 9 digits
    if (!rounding.sig_digits) {
        return 0;
    }
    // the most significant digits of an exact decimal value: the decimal digits of the precision less the guard
    // digits; log10(2) < 0.30103
    size_t prec_digits = static_cast<size_t>(getPrec()) * 30103 / 100000;
    if (prec_digits <= QORE_NUM_EXACT_DECIMAL_GUARD_DIGITS) {
        return 0;
    }
    size_t max_digits = prec_digits - QORE_NUM_EXACT_DECIMAL_GUARD_DIGITS;
    // a decimal value other than the display string that converts back to the number has at least the significant
    // digits and the digits after the decimal point through the end of the run that the rounding removed (it ends
    // with the run of 9 digits that the rounding rounded up, or with the digit after the run of 0 or 9 digits)
    if (rounding.sig_digits > max_digits || (scale >= 0 && rounding.frac_digits > static_cast<size_t>(scale))) {
        return 0;
    }
    QoreString exact;
    size_t digits = precision > 0 ? std::min(max_digits, static_cast<size_t>(precision)) : max_digits;
    if (qore_decimal_round_trip(exact, *this, digits, xsink)) {
        str.terminate(start);
        return -1;
    }
    // the significant, integer and fractional digits of the exact value
    size_t first = 0;
    size_t last = 0;
    size_t count = 0;
    size_t int_digits = 0;
    size_t frac_digits = 0;
    bool frac = false;
    for (const char* p = exact.c_str(); *p; ++p) {
        if (*p == '.') {
            frac = true;
            continue;
        }
        if (*p < '0' || *p > '9') {
            continue;
        }
        ++count;
        if (frac) {
            ++frac_digits;
        }
        if (*p != '0') {
            if (!first) {
                first = count;
            }
            last = count;
        }
        if (first && !frac) {
            ++int_digits;
        }
    }
    if (!first || (last - first + 1) > max_digits) {
        return 0;
    }
    if (scale >= 0) {
        if (frac_digits > static_cast<size_t>(scale)
                || (precision > 0 && int_digits + static_cast<size_t>(scale) > static_cast<size_t>(precision))) {
            return 0;
        }
    } else if (precision > 0 && int_digits + frac_digits > static_cast<size_t>(precision)) {
        return 0;
    }
    str.terminate(start);
    str.concat(exact.c_str(), exact.size());
    return 0;
}

size_t qore_number_private::getStringSize(int base) const {
    if (zero() || !number()) {
        return 0;
    }
    // the number has as many bits before the decimal point, or zero bits after it, as its binary exponent says
    double exp = std::fabs(static_cast<double>(mpfr_get_exp(num)));
    double digits = (exp + static_cast<double>(mpfr_get_prec(num))) / std::log2(static_cast<double>(base));
    return digits >= static_cast<double>(SIZE_MAX / 2) ? SIZE_MAX : static_cast<size_t>(digits) + 4;
}

int qore_number_private::checkStringSize(int base, ExceptionSink* xsink) const {
    return qore_sb_check_large_alloc(getStringSize(base), xsink, "number to string conversion");
}

void qore_number_private::getAsString(QoreString& str, bool round, int base,
        qore_number_rounding_info_t* rounding) const {
    // first check for zero
    if (zero()) {
        str.concat("0");
        return;
    }

    // a number with a large exponent has as many digits: where there is no exception sink, one that does not fit within
    // the sandbox memory limit is given in scientific notation, which has the same value; not a small one, which
    // checkStringSize() allows as well
    if (base == 10 && number()) {
        const size_t size = getStringSize(base);
        if (size > QORE_SANDBOX_UNCHECKED_BYTES && size > qore_sb_available()) {
            getScientificString(str, round);
            return;
        }
    }

    mpfr_exp_t exp;

    // MPFR's automatic digit count is sufficient to round-trip at the source precision,
    // but can round away low integer digits when the exponent exceeds that precision.
    // Raw integral output must also retain its value in a higher-precision consumer.
    // The binary exponent bounds the number of digits in every supported base (>= 2).
    size_t digits = !round && mpfr_integer_p(num) ? static_cast<size_t>(mpfr_get_exp(num)) : 0;
    char* buf = mpfr_get_str(0, &exp, base, digits, num, QORE_MPFR_RND);
    if (!buf) {
        numError(str);
        return;
    }
    ON_BLOCK_EXIT(mpfr_free_str, buf);

    //printd(5, "qore_number_private::getAsString(round: %d) this: %p buf: '%s'\n", round, this, buf);

    // if it's a regular number, then format accordingly
    if (number()) {
        int sgn = sign();
        size_t len = str.size() + (sgn < 0 ? 1 : 0);
        //printd(5, "qore_number_private::getAsString() this: %p '%s' exp " QLLD " len: " QLLD "\n", this, buf, exp, len);

        size_t dp = 0;

        str.concat(buf);
        // trim the trailing zeros off the end
        str.trim_trailing('0');
        if (exp <= 0) {
        exp = -exp;
        str.insert("0.", len);
        dp = len + 1;
        //printd(5, "qore_number_private::getAsString() this: %p str: '%s' exp: " QLLD " dp: " QLLD " len: " QLLD "\n", this, str.c_str(), exp, dp, len);
        if (exp)
            str.insertch('0', len + 2, exp);
        } else {
            // get remaining length of string (how many characters were added)
            size_t rlen = str.size() - len;

            //printd(5, "qore_number_private::getAsString() this: %p str: '%s' exp: " QLLD " rlen: " QLLD "\n", this, str.c_str(), exp, rlen);

            // assert that we have added at least 1 character
            assert(rlen > 0);
            if ((size_t)exp > rlen)
                str.insertch('0', str.size(), exp - rlen);
            else if ((size_t)exp < rlen) {
                str.insertch('.', len + exp, 1);
                dp = len + exp;
            }
        }
        // try to do some rounding (noise reduction with binary->decimal conversions)
        if (dp && round) {
            applyRoundingHeuristic(str, dp, str.size(), QORE_MPFR_ROUND_THRESHOLD, QORE_MPFR_ROUND_THRESHOLD_2,
                len - (sgn < 0 ? 1 : 0), rounding);
        }
    } else
        str.concat(buf);

    //printd(5, "qore_number_private::getAsString() this: %p returning '%s'\n", this, str.c_str());
}

void qore_number_private::applyRoundingHeuristic(QoreString& str, size_t dp, size_t last, int round_threshold_1,
        int round_threshold_2, size_t num_start, qore_number_rounding_info_t* rounding) {
    // the position of the last significant digit
    qore_offset_t pos = (qore_offset_t)dp;
    size_t i = dp;
    // when the integer part is zero, the zeros that follow the decimal point place the first significant digit
    // and are not conversion noise; start the scan at that digit, with the zero before it as the last digit kept
    if (dp && str[dp - 1] == '0' && (dp - 1 == num_start || (dp - 2 == num_start && str[num_start] == '-'))) {
        size_t first = dp + 1;
        while (first < last && str[first] == '0') {
            ++first;
        }
        if (first > dp + 1) {
            i = first;
            pos = (qore_offset_t)first - 1;
        }
    }
    // the last digit found in the sequence
    char lc = 0;
    // 0 or 9 count
    unsigned cnt = 0;
    ssize_t has_e = str.find('e');
    // the offset of the digit after the run that stopped the scan
    size_t stop = 0;
    // don't check the last character
    --last;
    // check all except the last digit
    while (i < last) {
        char c = str[i++];
        if (c == '0' || c == '9') {
            // continue the sequence
            if (c == lc) {
                ++cnt;
                continue;
            }

            // check for 2nd threshold
            if (cnt > (unsigned)round_threshold_2) {
                stop = i - 1;
                break;
            }

            // set last digit to digit found
            lc = c;
        } else {
            // check for 2nd threshold
            if (cnt > (unsigned)round_threshold_2) {
                stop = i - 1;
                break;
            }
            // no 0 or 9 digit found
            lc = 0;
        }

        // mark position of the last significant digit
        pos = i - 2;
        //printd(5, "qore_number_private::applyRoundingHeuristic('%s') set pos: %lld ('%c') dp: %lld\n", str.c_str(),
        //    pos, str[pos], dp);

        // reset count
        cnt = 0;
    }

    // round the number for display
    if (cnt > (unsigned)round_threshold_1) {
        if (rounding) {
            // a run at the end of the scan is followed by the last digit, which is removed too
            if (!stop) {
                stop = last;
            }
            // count the significant digits before the digit after the run: the characters from the first nonzero
            // digit, less the decimal point
            const char* buf = str.c_str();
            size_t first = num_start;
            while (first < stop && (buf[first] < '1' || buf[first] > '9')) {
                ++first;
            }
            rounding->sig_digits = stop - first - (first < dp ? 1 : 0);
            rounding->frac_digits = stop - dp - 1;
        }
        //printd(5, "ROUND BEFORE: (pos: %d dp: %d cnt: %d has_e: %d lc: '%c') '%s'\n", pos, dp, cnt, (int)has_e, lc,
        //    str.c_str());
        // if rounding right after the decimal point, then remove the decimal point
        if (pos == (qore_offset_t)dp) {
            --pos;
        }
        // remove the excess digits
        if (has_e == -1) {
            str.terminate(pos + 1);
        } else {
            str.replace(pos + 1, has_e - pos - 1, nullptr);
            //printd(5, "qore_number_private::applyRoundingHeuristic() after replace str: '%s'\n", str.c_str());
        }

        // rounding down is easy; the truncation is enough
        if (lc == '9') {
            // round up
            roundUp(str, pos);
        }
        //printd(5, "ROUND AFTER: %s\n", str.c_str());
    }
}

int qore_number_private::roundUp(QoreString& str, qore_offset_t pos) {
    for (; pos >= 0; --pos) {
        char c = str[pos];
        if (c == '.') {
            continue;
        }
        if (!pos && c == '-') {
            break;
        }
        if (c < '9') {
            str.replaceChar(pos, c + 1);
            break;
        }
        str.replaceChar(pos, '0');
    }
    //printd(5, "qore_number_private::roundUp() str: '%s' pos: %lld\n", str.c_str(), pos);
    if (pos == -1 || (!pos && str[0] == '-')) {
        str.insertch('1', pos + 1, 1);
        //printd(5, "qore_number_private::roundUp() after insertch(): str: '%s'\n", str.c_str());
        return 1;
    }
    return 0;
}

int qore_number_private::formatNumberString(QoreString& num, const QoreString& fmt, ExceptionSink* xsink) {
    assert(!num.empty());
    // the format is processed in the encoding of the number string, the default encoding, which is ASCII-compatible;
    // a format in another encoding is converted (the characters of a format in a stateful encoding such as UTF-7 or
    // ISO-2022-JP have no bytes of their own, and the separators of a format in UTF-16 are not single bytes)
    if (fmt.getEncoding() != num.getEncoding()) {
        TempEncodingHelper tfmt(fmt, num.getEncoding(), xsink);
        if (!tfmt) {
            return -1;
        }
        return formatNumberString(num, **tfmt, xsink);
    }
    // get the length of the format string in characters (not bytes)
    size_t fl = fmt.length();
    if (fmt.empty()) {
        printd(5, "qore_number_private::formatNumberString() invalid format string: '%s' for number: '%s'\n",
            fmt.c_str(), num.c_str());
        return 0;
    }

    // get thousands separator character
    QoreString tsep;
    if (tsep.concat(fmt, 0, 1, xsink)) {
        return -1;
    }
    if (tsep == "?") {
        tsep.clear();
    }

    // decimal separator
    QoreString dsep;
    // number of digits after the decimal separator
    int prec = 0;
    if (fl > 2) {
        if (dsep.concat(fmt, 1, 1, xsink)) {
            return -1;
        }
        // get byte offset of start of decimal precision number
        qore_offset_t i = fmt.getByteOffset(2, xsink);
        if (*xsink) {
            return -1;
        }
        assert(i >= 2);
        prec = atoi(fmt.c_str() + i);
    }

    return formatNumberStringIntern(num, prec, dsep, tsep, xsink);
}

int qore_number_private::formatNumberString(QoreString& num, int prec, const QoreString& dsep_str,
        const QoreString& tsep_str, ExceptionSink* xsink) {
    assert(!num.empty());
    TempEncodingHelper dsep(dsep_str, num.getEncoding(), xsink);
    if (*xsink)
        return -1;
    TempEncodingHelper tsep(tsep_str, num.getEncoding(), xsink);
    if (*xsink)
        return -1;

    return formatNumberStringIntern(num, prec, **dsep, **tsep, xsink);
}

namespace {
//! an integer for the duration of a scope
struct QoreMpz {
    mpz_t z;

    QoreMpz() {
        mpz_init(z);
    }

    ~QoreMpz() {
        mpz_clear(z);
    }

    QoreMpz(const QoreMpz&) = delete;
    QoreMpz& operator=(const QoreMpz&) = delete;
};

//! a value with the given precision for the duration of a scope
struct QoreMpfrValue {
    mpfr_t v;

    explicit QoreMpfrValue(mpfr_prec_t prec) {
        mpfr_init2(v, prec < MPFR_PREC_MIN ? MPFR_PREC_MIN : prec);
    }

    ~QoreMpfrValue() {
        mpfr_clear(v);
    }

    QoreMpfrValue(const QoreMpfrValue&) = delete;
    QoreMpfrValue& operator=(const QoreMpfrValue&) = delete;
};

//! how a value is rounded to an integer
enum class QoreDecimalRounding {
    HalfAway,
    Ceil,
    Floor,
};

//! sets @a q to @a num / @a den (@a den > 0) rounded to an integer as given by @a mode
void qore_mpz_div_round(mpz_t q, const mpz_t num, const mpz_t den, QoreDecimalRounding mode) {
    switch (mode) {
        case QoreDecimalRounding::Ceil:
            mpz_cdiv_q(q, num, den);
            return;
        case QoreDecimalRounding::Floor:
            mpz_fdiv_q(q, num, den);
            return;
        case QoreDecimalRounding::HalfAway: {
            // floor((2 * |num| + den) / (2 * den)), with the sign of num
            QoreMpz n2, d2;
            mpz_abs(n2.z, num);
            mpz_mul_2exp(n2.z, n2.z, 1);
            mpz_add(n2.z, n2.z, den);
            mpz_mul_2exp(d2.z, den, 1);
            mpz_fdiv_q(q, n2.z, d2.z);
            if (mpz_sgn(num) < 0) {
                mpz_neg(q, q);
            }
            return;
        }
    }
}

//! the bounds of log2(10) in units of 10^-8: LOG2_10_LOW < log2(10) * 10^8 < LOG2_10_HIGH
constexpr __int128 LOG2_10_LOW = 332192809;
constexpr __int128 LOG2_10_HIGH = 332192810;
constexpr __int128 LOG2_10_UNIT = 100000000;
}

namespace {
// Scientific notation bounds the storage even for exponents far beyond the precision limit.
constexpr int decimal_digits_limit = QORE_MAX_PREC * 30103 / 100000 + 1;

struct DecimalOperand {
    QoreMpz coefficient;
    int64 exponent = 0;
    int digits = 0;

    bool read(const QoreNumberNode& value, ExceptionSink* xsink) {
        QoreString text;
        if (value.toStringRoundTrip(text, true, xsink)) {
            return false;
        }
        std::string s(text.c_str());
        size_t e = s.find('e');
        int64 weight;
        if (e == std::string::npos
                || std::from_chars(s.data() + e + 1, s.data() + s.size(), weight).ec != std::errc()) {
            return false;
        }
        s.resize(e);
        size_t dot = s.find('.');
        if (dot != std::string::npos) {
            s.erase(dot, 1);
        }
        digits = static_cast<int>(s.size()) - (s[0] == '-');
        exponent = weight - digits + 1;
        return digits <= decimal_digits_limit && !mpz_set_str(coefficient.z, s.c_str(), 10);
    }

    bool align(int64 target) {
        int64 shift = exponent - target;
        if (shift > decimal_digits_limit - digits) {
            return false;
        }
        if (shift) {
            QoreMpz factor;
            mpz_ui_pow_ui(factor.z, 10, shift);
            mpz_mul(coefficient.z, coefficient.z, factor.z);
        }
        return true;
    }
};

// Reduce first. A denominator with no prime factors other than 2 and 5 gives a terminating quotient.
bool decimal_quotient(mpz_t result, int64& exponent, DecimalOperand& a, DecimalOperand& b) {
    mpz_ptr num = a.coefficient.z;
    mpz_ptr den = b.coefficient.z;
    if (mpz_sgn(den) < 0) {
        mpz_neg(num, num);
        mpz_neg(den, den);
    }
    exponent = a.exponent - b.exponent;
    QoreMpz factor, reduced;
    mpz_gcd(factor.z, num, den);
    mpz_divexact(num, num, factor.z);
    mpz_divexact(den, den, factor.z);
    unsigned long twos = mpz_scan1(den, 0);
    mpz_tdiv_q_2exp(reduced.z, den, twos);
    mpz_set_ui(factor.z, 5);
    unsigned long fives = mpz_remove(reduced.z, reduced.z, factor.z);
    if (!mpz_cmp_ui(reduced.z, 1)) {
        if (twos > fives) {
            if (twos - fives > QORE_MAX_PREC / 2) {
                return false;
            }
            mpz_ui_pow_ui(factor.z, 5, twos - fives);
            mpz_mul(result, num, factor.z);
        } else {
            mpz_mul_2exp(result, num, fives - twos);
        }
        exponent -= std::max(twos, fives);
        return true;
    }

    // Normalize to [1,10) in magnitude. The leading decimal digits determine whether the
    // tentative quotient is below one. mpz_sizeinbase(10) alone can be one digit too large.
    int weight = a.digits - b.digits;
    mpz_ui_pow_ui(factor.z, 10, std::abs(weight));
    if (weight < 0) {
        mpz_mul(num, num, factor.z);
    } else {
        mpz_mul(den, den, factor.z);
    }
    if (mpz_cmpabs(num, den) < 0) {
        mpz_mul_ui(num, num, 10);
        --weight;
    }
    mpz_ui_pow_ui(factor.z, 10, 37);
    mpz_mul(num, num, factor.z);
    qore_mpz_div_round(result, num, den, QoreDecimalRounding::HalfAway);
    exponent += weight - 37;
    return true;
}
}

namespace {
// Scientific notation bounds the conversion and lets us count significant digits without expanding zeros.
struct FloatDecimal {
    uint64_t coefficient;
    int exponent;

    bool read(double value) {
        if (value < 1e15 && std::trunc(value) == value) {
            coefficient = static_cast<uint64_t>(value);
            exponent = 0;
            return true;
        }
        // A finite double needs at most 17 digits. Scientific to_chars always emits 'e' and a
        // signed exponent, so the parser stops at the returned end without a terminating NUL.
        char text[40];
        auto end = std::to_chars(text, text + sizeof(text), value, std::chars_format::scientific).ptr;
        const char* p = text;
        coefficient = *p++ - '0';
        int places = 0;
        if (*p == '.') {
            ++p;
            while (*p != 'e') {
                if (++places > 14) {
                    return false;
                }
                coefficient = coefficient * 10 + (*p++ - '0');
            }
        }
        ++p;
        bool negative = *p++ == '-';
        int power = 0;
        while (p < end) {
            power = power * 10 + (*p++ - '0');
        }
        exponent = (negative ? -power : power) - places;
        return true;
    }

    void set(mpq_t result, bool negative) const {
        mpz_import(mpq_numref(result), 1, 1, sizeof(coefficient), 0, 0, &coefficient);
        if (negative) {
            mpz_neg(mpq_numref(result), mpq_numref(result));
        }
        if (exponent > 0) {
            QoreMpz factor;
            mpz_ui_pow_ui(factor.z, 10, exponent);
            mpz_mul(mpq_numref(result), mpq_numref(result), factor.z);
        } else if (exponent < 0) {
            mpz_ui_pow_ui(mpq_denref(result), 10, -exponent);
            mpq_canonicalize(result);
        }
    }
};
}

double qore_decimal_float_op(double a, double b, char op, ExceptionSink* xsink) {
    if ((op == '/' || op == '%') && !b) {
        xsink->raiseException("DIVISION-BY-ZERO", "zero divisor for float operator '%c'", op);
        return 0;
    }
    FloatDecimal x, y;
    if (!std::isfinite(a) || !std::isfinite(b) || !a || !b
            || (std::abs(a) <= 0x1p53 && std::abs(b) <= 0x1p53 && std::trunc(a) == a && std::trunc(b) == b)
            || !x.read(std::abs(a)) || !y.read(std::abs(b))) {
        switch (op) {
            case '+': return a + b;
            case '-': return a - b;
            case '*': return a * b;
            case '/': return a / b;
            default: return std::fmod(a, b);
        }
    }

    // Common price * quantity: both the coefficient and 10^0 through 10^22 are exactly representable.
    // Only the final multiplication or division rounds.
    if (op == '*') {
        unsigned __int128 product = static_cast<unsigned __int128>(x.coefficient) * y.coefficient;
        int e = x.exponent + y.exponent;
        if (product <= (uint64_t(1) << 53) && e >= -22 && e <= 22) {
            static constexpr double powers[] = {1, 1e1, 1e2, 1e3, 1e4, 1e5, 1e6, 1e7, 1e8, 1e9, 1e10, 1e11,
                1e12, 1e13, 1e14, 1e15, 1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22};
            double c = static_cast<uint64_t>(product);
            double result = e < 0 ? c / powers[-e] : c * powers[e];
            return std::signbit(a) != std::signbit(b) ? -result : result;
        }
    }

    mpq_t lhs, rhs;
    mpq_inits(lhs, rhs, nullptr);
    x.set(lhs, std::signbit(a));
    y.set(rhs, std::signbit(b));
    switch (op) {
        case '+': mpq_add(lhs, lhs, rhs); break;
        case '-': mpq_sub(lhs, lhs, rhs); break;
        case '*': mpq_mul(lhs, lhs, rhs); break;
        case '/': mpq_div(lhs, lhs, rhs); break;
        default: {
            mpq_t quotient;
            mpq_init(quotient);
            mpq_div(quotient, lhs, rhs);
            mpz_tdiv_q(mpq_numref(quotient), mpq_numref(quotient), mpq_denref(quotient));
            mpz_set_ui(mpq_denref(quotient), 1);
            mpq_mul(quotient, quotient, rhs);
            mpq_sub(lhs, lhs, quotient);
            mpq_clear(quotient);
        }
    }
    QoreMpfrValue rounded(53);
    mpfr_set_q(rounded.v, lhs, MPFR_RNDN);
    if (!mpfr_zero_p(rounded.v) && mpfr_get_exp(rounded.v) < -1021) {
        // Avoid double rounding at subnormal midpoints. A rational with denominator D differs from
        // a midpoint by at least 1 / (D * 2^1075) unless equal. Resolve that distance before get_d().
        mpfr_set_prec(rounded.v, mpz_sizeinbase(mpq_denref(lhs), 2) + 56);
        mpfr_set_q(rounded.v, lhs, MPFR_RNDN);
    }
    mpq_clears(lhs, rhs, nullptr);
    double result = mpfr_get_d(rounded.v, MPFR_RNDN);
    return op == '%' && !result ? std::copysign(0.0, a) : result;
}

QoreNumberNode* qore_decimal_op(const QoreNumberNode& lhs, const QoreNumberNode& rhs, char op,
        ExceptionSink* xsink) {
    auto fallback = [&]() -> QoreNumberNode* {
        switch (op) {
            case '+': return lhs.doPlus(rhs);
            case '-': return lhs.doMinus(rhs);
            case '*': return lhs.doMultiply(rhs);
            case '/': return lhs.doDivideBy(rhs, xsink);
            default: {
                int64 divisor = rhs.getAsBigInt();
                if (!divisor) {
                    xsink->raiseException("DIVISION-BY-ZERO", "modula operand cannot be zero");
                    return nullptr;
                }
                return new QoreNumberNode(qore_int_mod(lhs.getAsBigInt(), divisor));
            }
        }
    };
    if (lhs.nan() || rhs.nan() || lhs.inf() || rhs.inf() || (rhs.zero() && (op == '/' || op == '%'))) {
        return fallback();
    }
    DecimalOperand a, b;
    if (!a.read(lhs, xsink) || !b.read(rhs, xsink)) {
        return *xsink ? nullptr : fallback();
    }
    QoreMpz result;
    int64 exponent;
    if (op == '*') {
        if (a.digits + b.digits - 1 > decimal_digits_limit) {
            return fallback();
        }
        mpz_mul(result.z, a.coefficient.z, b.coefficient.z);
        exponent = a.exponent + b.exponent;
    } else if (op == '/') {
        if (!decimal_quotient(result.z, exponent, a, b)) {
            return fallback();
        }
    } else {
        exponent = std::min(a.exponent, b.exponent);
        if (!a.align(exponent) || !b.align(exponent)) {
            return fallback();
        }
        if (op == '+') {
            mpz_add(result.z, a.coefficient.z, b.coefficient.z);
        } else if (op == '-') {
            mpz_sub(result.z, a.coefficient.z, b.coefficient.z);
        } else {
            mpz_tdiv_r(result.z, a.coefficient.z, b.coefficient.z);
        }
    }
    if (!mpz_sgn(result.z)) {
        return new QoreNumberNode(0ll);
    }
    if (mpz_sizeinbase(result.z, 2) > QORE_MAX_PREC) {
        return fallback();
    }
    char digits[decimal_digits_limit + 3];
    mpz_get_str(digits, 10, result.z);
    std::string text(digits);
    while (text.back() == '0') {
        text.pop_back();
        ++exponent;
    }
    text += "e" + std::to_string(exponent);
    ReferenceHolder<QoreNumberNode> value(new QoreNumberNode(text.c_str()), xsink);
    if (value->getPrec() == QORE_MAX_PREC) {
        DecimalOperand check;
        if (!check.read(**value, xsink) || check.exponent != exponent) {
            return *xsink ? nullptr : fallback();
        }
        mpz_set_str(result.z, text.substr(0, text.find('e')).c_str(), 10);
        if (mpz_cmp(check.coefficient.z, result.z)) {
            return fallback();
        }
    }
    return value.release();
}

mpfr_prec_t qore_number_private::getDecimalRoundPrec(const mpfr_t x, q_mpfr_unary_nr_func_t func, int64 prec) {
    assert(mpfr_regular_p(x));
    assert(prec > 0);
    QoreDecimalRounding mode = func == mpfr_ceil
        ? QoreDecimalRounding::Ceil
        : (func == mpfr_floor ? QoreDecimalRounding::Floor : QoreDecimalRounding::HalfAway);

    const bool neg = mpfr_signbit(x);
    // 2^(e - 1) <= |x| < 2^e
    const __int128 e = mpfr_get_exp(x);
    const __int128 k = prec;

    // |x * 10^k| < 1/2 (as in roundDecimal()): the result is zero, or 10^-k
    if (e * LOG2_10_UNIT + k * LOG2_10_HIGH <= -LOG2_10_UNIT) {
        if ((mode == QoreDecimalRounding::Ceil && !neg) || (mode == QoreDecimalRounding::Floor && neg)) {
            return getDecimalPrec(1, -prec);
        }
        return QORE_DEFAULT_PREC;
    }

    // a value whose magnitude is a power of 10 of more than QORE_MAX_PREC / 5 has the maximum precision, as has a
    // nonzero result of it: a large value is its own result but for the digits after the decimal point
    const __int128 max_magnitude = QORE_MAX_PREC / 5 + 2;
    if ((e - 1) * LOG2_10_UNIT >= max_magnitude * LOG2_10_HIGH) {
        return QORE_MAX_PREC;
    }
    if (e * LOG2_10_UNIT <= -max_magnitude * LOG2_10_HIGH) {
        // a small value: |x * 10^k| >= 1 (2^(e - 1) * 10^k >= 1), so the result is not zero and has at most the
        // magnitude of 10 |x|
        if ((e - 1) * LOG2_10_UNIT + k * LOG2_10_LOW >= 0) {
            return QORE_MAX_PREC;
        }
        // otherwise |x * 10^k| < 2, so the result is zero, 10^-k or 2 * 10^-k; |x * 10^k| >= 1/4 (else the result
        // is zero, above), so 10^-k <= 4|x| and k > QORE_MAX_PREC / 5: a nonzero result has the maximum precision
        if ((mode == QoreDecimalRounding::Ceil && !neg) || (mode == QoreDecimalRounding::Floor && neg)) {
            return QORE_MAX_PREC;
        }
        // the result is zero if |x| < t * 10^-k, with t = 1/2 when rounded half away from zero and t = 1 when
        // rounded toward zero (|x| is never t * 10^-k, which is not a binary number); 10^-k is bounded in intervals of
        // increasing precision until |x| is on one side of the bound
        const bool half = mode == QoreDecimalRounding::HalfAway;
        QoreMpfrValue ax(mpfr_get_prec(x));
        mpfr_abs(ax.v, x, MPFR_RNDN);
        QoreMpfrValue kv(64);
        mpfr_set_sj(kv.v, -prec, MPFR_RNDN);
        for (mpfr_prec_t q = mpfr_get_prec(x) + 64;; q *= 2) {
            QoreMpfrValue t_lo(q), t_hi(q);
            mpfr_exp10(t_lo.v, kv.v, MPFR_RNDD);
            mpfr_exp10(t_hi.v, kv.v, MPFR_RNDU);
            if (half) {
                mpfr_div_2ui(t_lo.v, t_lo.v, 1, MPFR_RNDN);
                mpfr_div_2ui(t_hi.v, t_hi.v, 1, MPFR_RNDN);
            }
            if (mpfr_less_p(ax.v, t_lo.v)) {
                return QORE_DEFAULT_PREC;
            }
            if (mpfr_greater_p(ax.v, t_hi.v)) {
                return QORE_MAX_PREC;
            }
        }
    }

    // the result is n * 10^-kk exactly, with the integer n; when x * 10^k is an integer, x is its own result, and the
    // decimal digits of x are those of x * 10^kk with the number of binary digits of x after the binary point; |e|
    // is at most about 5500 here, so n has at most about 14000 decimal digits
    __int128 kk = k;
    const __int128 frac_bits = static_cast<__int128>(mpfr_min_prec(x)) - e;
    if (k >= frac_bits) {
        kk = frac_bits > 0 ? frac_bits : 0;
    }
    // x = z * 2^ze exactly
    QoreMpz z;
    mpfr_exp_t ze = mpfr_get_z_2exp(z.z, x);
    QoreMpz num;
    mpz_ui_pow_ui(num.z, 5, static_cast<unsigned long>(kk));
    mpz_mul(num.z, num.z, z.z);
    QoreMpz n;
    __int128 shift = static_cast<__int128>(ze) + kk;
    if (shift >= 0) {
        mpz_mul_2exp(n.z, num.z, static_cast<mp_bitcnt_t>(shift));
    } else {
        QoreMpz den;
        mpz_set_ui(den.z, 1);
        mpz_mul_2exp(den.z, den.z, static_cast<mp_bitcnt_t>(-shift));
        qore_mpz_div_round(n.z, num.z, den.z, mode);
    }
    if (!mpz_sgn(n.z)) {
        return QORE_DEFAULT_PREC;
    }
    mpz_abs(n.z, n.z);
    // the decimal digits of n, and its trailing zeros, which are not significant digits of the result
    std::string str(mpz_sizeinbase(n.z, 10) + 2, '\0');
    mpz_get_str(&str[0], 10, n.z);
    int64_t len = static_cast<int64_t>(strlen(str.c_str()));
    int64_t digits = len;
    while (digits > 1 && str[digits - 1] == '0') {
        --digits;
    }
    return getDecimalPrec(digits, len - 1 - static_cast<int64_t>(kk));
}

void qore_number_private::roundDecimal(mpfr_t rv, const mpfr_t x, q_mpfr_unary_nr_func_t func, int64 prec) {
    assert(mpfr_regular_p(x));
    assert(prec);
    QoreDecimalRounding mode = func == mpfr_ceil
        ? QoreDecimalRounding::Ceil
        : (func == mpfr_floor ? QoreDecimalRounding::Floor : QoreDecimalRounding::HalfAway);
    assert(mode != QoreDecimalRounding::HalfAway || func == mpfr_round);

    const bool neg = mpfr_signbit(x);
    // 2^(e - 1) <= |x| < 2^e
    const __int128 e = mpfr_get_exp(x);
    // the precision of the result
    const __int128 p = mpfr_get_prec(rv);
    const __int128 k = prec;

    // x * 10^k is an integer if k is at least the number of binary digits of x after the binary point: then x is its
    // own multiple of 10^-k
    if (k > 0 && k >= static_cast<__int128>(mpfr_min_prec(x)) - e) {
        mpfr_set(rv, x, QORE_MPFR_RND);
        return;
    }

    // |x * 10^k| < 1/2: the result is zero, or 10^-k with the sign of x when it is rounded away from zero
    // (|x * 10^k| < 2^(e + k * log2(10)), with an upper bound of k * log2(10))
    if (e * LOG2_10_UNIT + k * (k > 0 ? LOG2_10_HIGH : LOG2_10_LOW) <= -LOG2_10_UNIT) {
        if ((mode == QoreDecimalRounding::Ceil && !neg) || (mode == QoreDecimalRounding::Floor && neg)) {
            // 10^-k, correctly rounded to the precision of the result
            QoreMpfrValue t(64);
            mpfr_set_sj(t.v, prec, MPFR_RNDN);
            mpfr_neg(t.v, t.v, MPFR_RNDN);
            mpfr_exp10(rv, t.v, QORE_MPFR_RND);
            if (neg) {
                mpfr_neg(rv, rv, QORE_MPFR_RND);
            }
        } else {
            mpfr_set_zero(rv, neg ? -1 : 1);
        }
        return;
    }

    // 10^-k <= 2^(e - p - 3), an eighth of the unit in the last place of x at the precision of the result: the
    // multiple of 10^-k, which is at most 10^-k from x, is x correctly rounded (with a lower bound of k * log2(10))
    if (k * (k > 0 ? LOG2_10_LOW : LOG2_10_HIGH) >= (p + 3 - e) * LOG2_10_UNIT) {
        mpfr_set(rv, x, QORE_MPFR_RND);
        return;
    }

    // otherwise |x * 10^k| is about 1/4 or more and below 2^(p + 8) (the bounds of log2(10) leave a few bits of
    // slack), so the multiple of 10^-k is an integer of at most about p + 8 bits times 10^-k; 10^-k = 5^-k * 2^-k,
    // whose binary part only scales the exponent, exactly
    const unsigned long ak = static_cast<unsigned long>(k > 0 ? k : -k);
    QoreMpz n;
    // a small 5^|k| (log2(5) < 2.322): the integer and the result are computed exactly, in integer arithmetic
    if (static_cast<__int128>(ak) * 2322 <= (4 * p + 256) * 1000) {
        // x = z * 2^ze exactly
        QoreMpz z;
        mpfr_exp_t ze = mpfr_get_z_2exp(z.z, x);
        QoreMpz p5;
        mpz_ui_pow_ui(p5.z, 5, ak);
        QoreMpz num, den;
        if (k > 0) {
            // x * 10^k = z * 5^k * 2^(ze + k)
            mpz_mul(num.z, z.z, p5.z);
            __int128 shift = static_cast<__int128>(ze) + k;
            if (shift >= 0) {
                mpz_mul_2exp(n.z, num.z, static_cast<mp_bitcnt_t>(shift));
            } else {
                mpz_set_ui(den.z, 1);
                mpz_mul_2exp(den.z, den.z, static_cast<mp_bitcnt_t>(-shift));
                qore_mpz_div_round(n.z, num.z, den.z, mode);
            }
            if (!mpz_sgn(n.z)) {
                mpfr_set_zero(rv, neg ? -1 : 1);
                return;
            }
            // n / 10^k = (n / 5^k) / 2^k: the division of the exact operands rounds once, and the scaling is exact
            QoreMpfrValue nf(static_cast<mpfr_prec_t>(mpz_sizeinbase(n.z, 2)));
            mpfr_set_z(nf.v, n.z, MPFR_RNDN);
            QoreMpfrValue tf(static_cast<mpfr_prec_t>(mpz_sizeinbase(p5.z, 2)));
            mpfr_set_z(tf.v, p5.z, MPFR_RNDN);
            mpfr_div(rv, nf.v, tf.v, QORE_MPFR_RND);
            mpfr_div_2ui(rv, rv, ak, QORE_MPFR_RND);
            return;
        }
        // x * 10^k = z * 2^(ze - |k|) / 5^|k|
        mpz_set(den.z, p5.z);
        __int128 shift = static_cast<__int128>(ze) - ak;
        if (shift >= 0) {
            mpz_mul_2exp(num.z, z.z, static_cast<mp_bitcnt_t>(shift));
        } else {
            mpz_set(num.z, z.z);
            mpz_mul_2exp(den.z, den.z, static_cast<mp_bitcnt_t>(-shift));
        }
        qore_mpz_div_round(n.z, num.z, den.z, mode);
        if (!mpz_sgn(n.z)) {
            mpfr_set_zero(rv, neg ? -1 : 1);
            return;
        }
        // n * 10^|k| = (n * 5^|k|) * 2^|k|: rounded once, and the scaling is exact
        mpz_mul(n.z, n.z, p5.z);
        mpfr_set_z(rv, n.z, QORE_MPFR_RND);
        mpfr_mul_2ui(rv, rv, ak, QORE_MPFR_RND);
        return;
    }

    // a large 5^|k| (more than 4p + 255 bits): |x * 10^k| is never an integer or halfway between two (that would
    // need 5^|k| to divide the integer of x, or |k| to be the number of binary digits of x after the binary point
    // less one, with |x * 10^k| < 2^(p + 8)), and the multiple n * 10^-k of 10^-k is not a binary number (5^|k|
    // does not divide n), so both are found with intervals and approximations of increasing precision, which end;
    // the exponent of the values in the computation stays near that of x, so that a value near the limit of the
    // exponent range does not overflow (10^k itself can be out of the range)

    // the integer is found for |x|: the floor of a negative value is the ceiling of its magnitude, and vice versa
    QoreDecimalRounding amode = mode;
    if (neg && mode == QoreDecimalRounding::Ceil) {
        amode = QoreDecimalRounding::Floor;
    } else if (neg && mode == QoreDecimalRounding::Floor) {
        amode = QoreDecimalRounding::Ceil;
    }
    // |x| * 2^k, exactly
    QoreMpfrValue ax(mpfr_get_prec(x));
    mpfr_abs(ax.v, x, MPFR_RNDN);
    if (k > 0) {
        mpfr_mul_2ui(ax.v, ax.v, ak, MPFR_RNDN);
    } else {
        mpfr_div_2ui(ax.v, ax.v, ak, MPFR_RNDN);
    }
    // the integer of a value in the interval of |x * 10^k| as given by amode
    auto to_integer = [amode](mpz_t r, const mpfr_t y, mpfr_prec_t q) {
        switch (amode) {
            case QoreDecimalRounding::Ceil:
                mpfr_get_z(r, y, MPFR_RNDU);
                return;
            case QoreDecimalRounding::Floor:
                mpfr_get_z(r, y, MPFR_RNDD);
                return;
            case QoreDecimalRounding::HalfAway: {
                // floor(y + 1/2), with y + 1/2 exact when y >= 1/4 (y < 2^(p + 8) and q >= p + 64); for a smaller
                // y, the rounded sum stays below 1, so its floor (0) is right too
                QoreMpfrValue h(q + 2);
                mpfr_add_d(h.v, y, 0.5, MPFR_RNDN);
                mpfr_get_z(r, h.v, MPFR_RNDD);
                return;
            }
        }
    };
    for (mpfr_prec_t q = static_cast<mpfr_prec_t>(p) + 64;; q *= 2) {
        // 5^|k| below and above, and |x * 10^k| below and above
        QoreMpfrValue s_lo(q), s_hi(q), y_lo(q), y_hi(q);
        mpfr_ui_pow_ui(s_lo.v, 5, ak, MPFR_RNDD);
        mpfr_ui_pow_ui(s_hi.v, 5, ak, MPFR_RNDU);
        if (k > 0) {
            mpfr_mul(y_lo.v, ax.v, s_lo.v, MPFR_RNDD);
            mpfr_mul(y_hi.v, ax.v, s_hi.v, MPFR_RNDU);
        } else {
            mpfr_div(y_lo.v, ax.v, s_hi.v, MPFR_RNDD);
            mpfr_div(y_hi.v, ax.v, s_lo.v, MPFR_RNDU);
        }
        QoreMpz n_lo, n_hi;
        to_integer(n_lo.z, y_lo.v, q);
        to_integer(n_hi.z, y_hi.v, q);
        if (!mpz_cmp(n_lo.z, n_hi.z)) {
            mpz_set(n.z, n_lo.z);
            break;
        }
    }
    if (!mpz_sgn(n.z)) {
        mpfr_set_zero(rv, neg ? -1 : 1);
        return;
    }
    // n * 10^-k = (n / 5^k) / 2^k or (n * 5^|k|) * 2^|k|, correctly rounded when the approximation's error allows it
    for (mpfr_prec_t q = static_cast<mpfr_prec_t>(p) + 64;; q *= 2) {
        QoreMpfrValue s(q), r(q);
        mpfr_ui_pow_ui(s.v, 5, ak, MPFR_RNDN);
        // exact: n has fewer than q bits
        mpfr_set_z(r.v, n.z, MPFR_RNDN);
        if (k > 0) {
            mpfr_div(r.v, r.v, s.v, MPFR_RNDN);
        } else {
            mpfr_mul(r.v, r.v, s.v, MPFR_RNDN);
        }
        // two roundings to nearest: the relative error is below 2^(2 - q)
        if (mpfr_can_round(r.v, q - 3, MPFR_RNDN, MPFR_RNDZ, static_cast<mpfr_prec_t>(p) + 1)) {
            mpfr_set(rv, r.v, QORE_MPFR_RND);
            break;
        }
    }
    if (neg) {
        mpfr_neg(rv, rv, QORE_MPFR_RND);
    }
    if (k > 0) {
        mpfr_div_2ui(rv, rv, ak, QORE_MPFR_RND);
    } else {
        mpfr_mul_2ui(rv, rv, ak, QORE_MPFR_RND);
    }
}

int qore_number_private::doRound(QoreString& num, qore_offset_t& dp, int prec) {
    // must round before the decimal point - get the position of the number to round
    int dt = dp + prec;
    bool roundup = (num[dt] > '4');
    //printd(5, "qore_number_private::doRound() num: '%s' dp: " QLLD " prec: %d roundup: %d\n", num.c_str(), dp, prec,
    //  roundup);
    // if the position is not in the string, then return 0
    if (dt < 0 || (!roundup && !dt)) {
        num.set("0", num.getEncoding());
        return -1;
    }
    num.terminate(dp);
    for (int i = dt; i < dp; ++i)
        const_cast<char*>(num.c_str())[i] = '0';
    if (roundup && roundUp(num, dt - 1))
        ++dp;
    return 0;
}

int qore_number_private::formatNumberStringIntern(QoreString& num, int prec, const QoreString& dsep,
        const QoreString& tsep, ExceptionSink* xsink) {
    //printd(5, "qore_number_private::formatNumberStringIntern() num: '%s' prec: %d dsep: '%s' tsep: '%s'\n",
    //  num.c_str(), prec, dsep.c_str(), tsep.c_str());

    // the digits and separators to be added are checked against the sandbox memory limit first
    {
        size_t extra = qore_sb_mul(num.size() / 3, tsep.size());
        if (prec > 0) {
            extra = qore_sb_add(extra, static_cast<size_t>(prec));
        }
        if (qore_sb_check_large_alloc(qore_sb_add(extra, dsep.size()), xsink, "number formatting")) {
            return -1;
        }
    }
    // non-zero flag: if any digits are non-zero
    bool nonzero = false;

    //printd(5, "qore_number_private::formatNumberString() tsep: '%s' dsep: '%s' prec: %d '%s'\n", tsep.c_str(),
    //  dsep.c_str(), prec, num.c_str());

    // start of digits before the decimal point
    qore_offset_t ds = num[0] == '-' ? 1 : 0;

    // find decimal point
    qore_offset_t dp = num.find('.');
    if (dp != -1) {
        // how many digits do we have now after the decimal point
        size_t d = num.strlen() - dp - 1;
        assert(d);
        if (prec >= 0) {
            if ((int)d < prec)
                num.addch('0', prec - d);
            else if ((int)d > prec) {
                if ((num[dp + prec + 1] > '4') && (roundUp(num, dp + prec)))
                    ++dp;
                if (!prec)
                    num.terminate(dp);
                else
                    num.terminate(dp + prec + 1);
            }
        }

        // scan for non-zero digits if negative
        if (ds) {
            for (const char* c = num.c_str(); *c; ++c) {
                if (*c > '0' && *c <= '9') {
                    nonzero = true;
                    break;
                }
            }
        }

        // trim trailing zeros if only significant digits should be included or the precision is negative
        if (prec < 0) {
            bool removed_decimal = false;

            num.trim_trailing('0');
            size_t len = num.size();
            if (num[len - 1] == '.') {
                num.terminate(len - 1);
                removed_decimal = true;
            }

            // perform pre-decimal rounding if necessary
            if (prec != QORE_NUM_ALL_DIGITS && doRound(num, dp, prec))
                return 0;

            if (removed_decimal)
                prec = 0;
        }
        // now substitute decimal point if necessary
        else if (prec > 0 && (dsep.strlen() != 1 || dsep[0] != '.'))
            num.replace(dp, 1, dsep.c_str());
    } else {
        dp = num.size();
        if ((prec < 0) && (prec != QORE_NUM_ALL_DIGITS) && doRound(num, dp, prec))
            return 0;

        // scan for non-zero digits if negative
        if (ds) {
            for (const char* c = num.c_str(); *c; ++c) {
                if (*c > '0' && *c <= '9') {
                    nonzero = true;
                    break;
                }
            }
        }

        if (prec > 0) {
            // add decimal point
            qore_string_private::get(num)->concat(&dsep);
            // add zeros for significant digits
            num.addch('0', prec);
        }
    }

    if (!tsep.empty()) {
        // now insert the thousands separators
        qore_offset_t separators = (dp - ds - 1) / 3;
        if (separators <= 16) {
            // work backwards from the decimal point
            for (qore_offset_t i = dp - 3; i > ds; i -= 3) {
                num.replace(i, 0, tsep.c_str());
            }
        } else {
            // the text is made anew in one pass, as an insertion would move the rest of the text for each separator
            // the first group has one to three digits
            qore_offset_t i = dp - separators * 3;
            QoreString text(num.getEncoding());
            text.concat(num.c_str(), i);
            QoreWalkWork work;
            for (; i < dp; i += 3) {
                if (work.add(tsep.size(), xsink, "number formatting")) {
                    return -1;
                }
                text.concat(tsep.c_str(), tsep.size());
                text.concat(num.c_str() + i, 3);
            }
            text.concat(num.c_str() + dp, num.size() - dp);
            size_t size = text.size();
            num.takeAndTerminate(text.giveBuffer(), size);
        }
    }

    //printd(0, "qore_number_private::formatNumberString() ok '%s'\n", num.c_str());

    // remove minus sign if negative -0(.0*)
    if (ds && !nonzero) {
        num.trim_leading('-');
    }

    //assert(false); xxx
    return 0;
}

QoreNumberNode::QoreNumberNode(struct qore_number_private* p) : SimpleValueQoreNode(NT_NUMBER), priv(p) {
}

QoreNumberNode::QoreNumberNode(const QoreValue n) : SimpleValueQoreNode(NT_NUMBER), priv(nullptr) {
    qore_type_t t = n.getType();
    if (t == NT_NUMBER) {
        priv = new qore_number_private(*(n.get<const QoreNumberNode>()->priv));
        return;
    }

    if (t == NT_STRING) {
        QoreStringValueHelper str(n);
        QoreAsciiCompatStringHelper text(**str);
        priv = new qore_number_private(text.c_str());
        return;
    }

    // a char converts to its code point (qore#6020)
    if (t == NT_INT || t == NT_CHAR) {
        priv = new qore_number_private(n.getAsBigInt());
        return;
    }

    if (t != NT_BOOLEAN
        && t != NT_DATE
        && t != NT_NULL
        && t != NT_FLOAT) {
        priv = new qore_number_private(0ll);
        return;
    }

    priv = new qore_number_private(n.getAsFloat());
}

QoreNumberNode::QoreNumberNode(double f) : SimpleValueQoreNode(NT_NUMBER), priv(new qore_number_private(f)) {
}

QoreNumberNode::QoreNumberNode(int64 i) : SimpleValueQoreNode(NT_NUMBER), priv(new qore_number_private(i)) {
}

QoreNumberNode::QoreNumberNode(const char* str) : SimpleValueQoreNode(NT_NUMBER), priv(new qore_number_private(str)) {
}

QoreNumberNode::QoreNumberNode(const char* str, unsigned prec) : SimpleValueQoreNode(NT_NUMBER),
        priv(new qore_number_private(str, prec)) {
}

QoreNumberNode::QoreNumberNode() : SimpleValueQoreNode(NT_NUMBER), priv(new qore_number_private(0ll)) {
}

QoreNumberNode::QoreNumberNode(const QoreNumberNode& old) : SimpleValueQoreNode(old),
        priv(new qore_number_private(*old.priv)) {
}

QoreNumberNode::~QoreNumberNode() {
   delete priv;
}

// get the value of the type in a string context (default implementation = del = false and returns NullString)
// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
// use the QoreStringValueHelper class (defined in QoreStringNode.h) instead of using this function directly
QoreString* QoreNumberNode::getStringRepresentation(bool& del) const {
    del = true;
    QoreString* str = new QoreString;
    priv->getAsString(*str);
    return str;
}

// concatenate string representation to a QoreString (no action for complex types = default implementation)
void QoreNumberNode::getStringRepresentation(QoreString& str) const {
    priv->getAsString(str);
}

// if del is true, then the returned DateTime * should be deleted, if false, then it should not
// the seconds and microseconds are split as for an absolute date from a float with no exception sink: the fraction was
// taken from a float of the int of the value, which lost precision above 2^24 seconds and was undefined above 2^31, and
// a value out of range, infinity and NaN were undefined (qore#6212)
DateTime *QoreNumberNode::getDateTimeRepresentation(bool& del) const {
    del = true;
    int64 secs;
    int us;
    qore_split_float_seconds_saturated(priv->getAsFloat(), secs, us);
    return DateTime::makeAbsoluteLocal(currentTZ(), secs, us);
}

// assign date representation to a DateTime (no action for complex types = default implementation)
void QoreNumberNode::getDateTimeRepresentation(DateTime& dt) const {
    int64 secs;
    int us;
    qore_split_float_seconds_saturated(priv->getAsFloat(), secs, us);
    dt.setLocalDate(currentTZ(), secs, us);
}

bool QoreNumberNode::getAsBoolImpl() const {
    return priv->getAsBool();
}

int QoreNumberNode::getAsIntImpl() const {
    return priv->getAsBigInt();
}

int64 QoreNumberNode::getAsBigIntImpl() const {
    return priv->getAsBigInt();
}

double QoreNumberNode::getAsFloatImpl() const {
    return priv->getAsFloat();
}

// in the YAML formats, non-finite values must be rendered as ".nan", ".inf", and "-.inf"; the default rendering
// ("@NaN@", "@Inf@", "-@Inf@") cannot be parsed as YAML
// note that the sign is only queried for infinite values; mpfr_sgn() sets the erange flag when called on NaN
static bool concat_yaml_nonfinite_number(QoreString& str, const qore_number_private& n) {
    bool is_inf = n.inf();
    return q_concat_yaml_nonfinite(str, n.nan(), is_inf, is_inf && n.sign() < 0);
}

int QoreNumberNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    if (q_yaml_format(foff) && concat_yaml_nonfinite_number(str, *priv)) {
        return 0;
    }
    if (QoreFormatBoundsContext* fb = thread_get_format_bounds()) {
        if (fb->elideNumber(str, priv->getMaxTextSize())) {
            return 0;
        }
    }
    if (xsink && priv->checkStringSize(10, xsink)) {
        return -1;
    }
    getStringRepresentation(str);
    return 0;
}

// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
QoreString *QoreNumberNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    if (q_yaml_format(foff)) {
        std::unique_ptr<QoreString> rv(new QoreString);
        if (concat_yaml_nonfinite_number(*rv, *priv)) {
            del = true;
            return rv.release();
        }
    }
    if (xsink && priv->checkStringSize(10, xsink)) {
        del = false;
        return nullptr;
    }
    return getStringRepresentation(del);
}

AbstractQoreNode* QoreNumberNode::realCopy() const {
    return new QoreNumberNode(*this);
}

// the type passed must always be equal to the current type
bool QoreNumberNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    if (v->getType() == NT_NUMBER)
        return equals(*reinterpret_cast<const QoreNumberNode*>(v));

    return equals(v->getAsFloat());
}

bool QoreNumberNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    if (v->getType() != NT_NUMBER)
        return false;
    const QoreNumberNode* n = reinterpret_cast<const QoreNumberNode*>(v);
    return equals(*n);
}

// returns the type name as a c string
const char* QoreNumberNode::getTypeName() const {
    return getStaticTypeName();
}

int QoreNumberNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    parse_context.typeInfo = numberTypeInfo;
    return 0;
}

bool QoreNumberNode::zero() const {
    return priv->zero();
}

// documented in QoreLibIntern.h
bool qore_number_divisor_is_zero(const QoreValue& v) {
    switch (v.getType()) {
        case NT_NUMBER:
            return v.get<const QoreNumberNode>()->zero();
        // their conversion to a number is zero exactly when their float is
        case NT_INT:
        case NT_FLOAT:
        case NT_BOOLEAN:
        case NT_NOTHING:
        case NT_NULL:
            return v.getAsFloat() == 0.0;
        default: {
            // the number that the division converts the value to (ex: a string)
            SimpleRefHolder<QoreNumberNode> n(new QoreNumberNode(v));
            return n->zero();
        }
    }
}

// documented in QoreLibIntern.h
bool qore_constant_divisor_is_zero(const QoreValue& v) {
    return v.getAsFloat() == 0.0 && qore_number_divisor_is_zero(v);
}

int QoreNumberNode::sign() const {
    return priv->sign();
}

// add the argument to this value and return the result
QoreNumberNode* QoreNumberNode::doPlus(const QoreNumberNode& right) const {
    return new QoreNumberNode(priv->doPlus(*right.priv));
}

// subtract the argument from this value and return the result
QoreNumberNode* QoreNumberNode::doMinus(const QoreNumberNode& n) const {
    return new QoreNumberNode(priv->doMinus(*n.priv));
}

// multiply the argument to this value and return the result
QoreNumberNode* QoreNumberNode::doMultiply(const QoreNumberNode& n) const {
    return new QoreNumberNode(priv->doMultiply(*n.priv));
}

// add the argument to this value and return the result (can throw a division-by-zero exception)
QoreNumberNode* QoreNumberNode::doDivideBy(const QoreNumberNode& n, ExceptionSink* xsink) const {
    qore_number_private* p = priv->doDivideBy(*n.priv, xsink);
    return p ? new QoreNumberNode(p) : 0;
}

// divide this value by the argument and return the result (can throw a division-by-zero exception)
QoreNumberNode* QoreNumberNode::doDivideBy(double d, ExceptionSink* xsink) const {
    qore_number_private n(d);
    qore_number_private* p = priv->doDivideBy(n, xsink);
    return p ? new QoreNumberNode(p) : 0;
}

// divide this value by the argument and return the result (can throw a division-by-zero exception)
QoreNumberNode* QoreNumberNode::doDivideBy(int64 i, ExceptionSink* xsink) const {
    qore_number_private n(i);
    qore_number_private* p = priv->doDivideBy(n, xsink);
    return p ? new QoreNumberNode(p) : 0;
}

QoreNumberNode* QoreNumberNode::negate() const {
    return new QoreNumberNode(priv->negate());
}

bool QoreNumberNode::lessThan(const QoreNumberNode& n) const {
    return priv->lessThan(*n.priv);
}

bool QoreNumberNode::lessThan(double n) const {
    return priv->lessThan(n);
}

bool QoreNumberNode::lessThan(int64 n) const {
    return priv->lessThan(n);
}

bool QoreNumberNode::lessThanOrEqual(const QoreNumberNode& n) const {
    return priv->lessThanOrEqual(*n.priv);
}

bool QoreNumberNode::lessThanOrEqual(double n) const {
    return priv->lessThanOrEqual(n);
}

bool QoreNumberNode::lessThanOrEqual(int64 n) const {
    return priv->lessThanOrEqual(n);
}

bool QoreNumberNode::greaterThan(const QoreNumberNode& n) const {
    return priv->greaterThan(*n.priv);
}

bool QoreNumberNode::greaterThan(double n) const {
    return priv->greaterThan(n);
}

bool QoreNumberNode::greaterThan(int64 n) const {
    return priv->greaterThan(n);
}

bool QoreNumberNode::greaterThanOrEqual(const QoreNumberNode& n) const {
    return priv->greaterThanOrEqual(*n.priv);
}

bool QoreNumberNode::greaterThanOrEqual(double n) const {
    return priv->greaterThanOrEqual(n);
}

bool QoreNumberNode::greaterThanOrEqual(int64 n) const {
    return priv->greaterThanOrEqual(n);
}

bool QoreNumberNode::equals(const QoreNumberNode& n) const {
    return priv->equals(*n.priv);
}

bool QoreNumberNode::equals(double n) const {
    return priv->equals(n);
}

bool QoreNumberNode::equals(int64 n) const {
    return priv->equals(n);
}

QoreNumberNode* QoreNumberNode::numberRefSelf() const {
    ref();
    return const_cast<QoreNumberNode*>(this);
}

void QoreNumberNode::toString(QoreString& str, int fmt) const {
    priv->toString(str, fmt);
}

int QoreNumberNode::toStringRoundTrip(QoreString& str, bool scientific, ExceptionSink* xsink) const {
    return priv->getRoundTripString(str, scientific, xsink);
}

int QoreNumberNode::getDecimalString(QoreString& str, int precision, int scale, ExceptionSink* xsink) const {
    return priv->getDecimalString(str, precision, scale, xsink);
}

unsigned QoreNumberNode::getPrec() const {
    return priv->getPrec();
}

QoreNumberNode* QoreNumberNode::toNumber(const QoreValue n) {
    qore_type_t t = n.getType();

    if (t == NT_NUMBER)
        return n.get<const QoreNumberNode>()->numberRefSelf();

    if (t == NT_FLOAT)
        return new QoreNumberNode(n.getAsFloat());

    if (t == NT_STRING) {
        QoreStringValueHelper str(n);
        QoreAsciiCompatStringHelper text(**str);
        return new QoreNumberNode(text.c_str());
    }

    // a char converts to its code point (qore#6020)
    if (t == NT_INT || t == NT_CHAR) {
        return new QoreNumberNode(n.getAsBigInt());
    }

    return new QoreNumberNode(n.getAsFloat());
}

QoreNumberNode* QoreNumberNode::toNumber(const AbstractQoreNode* n) {
    QoreValue v(n);
    return toNumber(v);
}

bool QoreNumberNode::nan() const {
    return priv->nan();
}

void QoreNumberNode::appendExactKey(std::string& key) const {
    priv->appendExactKey(key);
}

bool QoreNumberNode::inf() const {
    return priv->inf();
}

bool QoreNumberNode::ordinary() const {
    return priv->number();
}

QoreNumberNodeHelper::QoreNumberNodeHelper(const QoreValue n) {
    if (n.hasNode() && get_node_type(n.getInternalNode()) == NT_NUMBER) {
        del = false;
        num = n.get<const QoreNumberNode>();
    } else {
        del = true;
        num = new QoreNumberNode(n);
    }
}

QoreNumberNodeHelper::~QoreNumberNodeHelper() {
    if (del)
        const_cast<QoreNumberNode*>(num)->deref();
}

QoreNumberNode* QoreNumberNodeHelper::getReferencedValue() {
    auto rv = const_cast<QoreNumberNode*>(num);
    num = 0;
    del = false;
    if (!del)
        rv->ref();
    return rv;
}
