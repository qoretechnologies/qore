/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    qore_number_private.h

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

#ifndef _QORE_QORE_NUMBER_PRIVATE_H

#define _QORE_QORE_NUMBER_PRIVATE_H

#ifdef _QORE_LIB_INTERN
#include "qore/intern/config.h"
#include "qore/intern/QoreSandboxMemory.h"
#endif

#include <cmath>
#include <memory>

// the number of consecutive trailing 0 or 9 digits that will be rounded in string output
#define QORE_MPFR_ROUND_THRESHOLD 9
// the number of consecutive trailing 0 or 9 digits that will be rounded in string output if there are 2 trailing non-0/9 digits
#define QORE_MPFR_ROUND_THRESHOLD_2 15

// the magic precesion number that indicates that all decimals should be included in the output string when formatting
#define QORE_NUM_ALL_DIGITS -999999

#define QORE_DEFAULT_PREC 128
// the number of decimal digits of precision beyond the significant digits of a number parsed from a decimal string
#define QORE_NUM_STRING_GUARD_DIGITS 20
// the number of decimal digits of a number's precision beyond the significant digits of its exact decimal value that
// make it an exact decimal value for decimal storage: the length of the shortest run of 0 or 9 digits that stops the
// scan of the display rounding (see qore_number_private::getDecimalString())
#define QORE_NUM_EXACT_DECIMAL_GUARD_DIGITS (QORE_MPFR_ROUND_THRESHOLD_2 + 2)

//! the digits that the display rounding of a number keeps before the digits that it removes
struct qore_number_rounding_info_t {
    //! the significant digits through the end of the run of 0 or 9 digits removed with the digits after it
    size_t sig_digits = 0;
    //! the digits after the decimal point through the end of that run
    size_t frac_digits = 0;
};
#define QORE_MAX_PREC 8192
#ifndef HAVE_MPFR_RNDN
#define MPFR_RNDN GMP_RNDN
#define MPFR_RNDZ GMP_RNDZ
#endif
// round to nearest (roundTiesToEven in IEEE 754-2008)
#define QORE_MPFR_RND MPFR_RNDN
// round toward zero
#define QORE_MPFR_RNDZ MPFR_RNDZ
// MPFR_RNDA

#ifndef HAVE_MPFR_EXP_T
typedef mp_exp_t mpfr_exp_t;
#endif

#ifdef HAVE_MPFR_SPRINTF
#define QORE_MPFR_SPRINTF_ARG 'R'
#else
#define QORE_MPFR_SPRINTF_ARG 'L'
#endif

//! A temporary MPFR number for one operation
/** Its significand is on the stack for a precision up to QORE_MAX_PREC, which is the precision of every number, and
    on the heap above it; it is made with MPFR's custom interface, so it is not cleared, and its precision is not
    changed.  MPFR_DECL_INIT() is not used, as it declares a variable-length array, which is not standard C++.
*/
class QoreMpfrTmp {
public:
    DLLLOCAL explicit QoreMpfrTmp(mpfr_prec_t prec) {
        size_t size = mpfr_custom_get_size(prec);
        void* significand;
        if (size <= sizeof(local)) {
            significand = local;
        } else {
            heap.reset(new mp_limb_t[(size + sizeof(mp_limb_t) - 1) / sizeof(mp_limb_t)]);
            significand = heap.get();
        }
        mpfr_custom_init(significand, prec);
        mpfr_custom_init_set(num, MPFR_NAN_KIND, 0, prec, significand);
    }

    QoreMpfrTmp(const QoreMpfrTmp&) = delete;
    QoreMpfrTmp& operator=(const QoreMpfrTmp&) = delete;

    //! the number
    mpfr_t num;

private:
    //! the significand of a number with a precision up to QORE_MAX_PREC
    mp_limb_t local[(QORE_MAX_PREC + GMP_NUMB_BITS - 1) / GMP_NUMB_BITS];
    //! the significand of a number with a higher precision
    std::unique_ptr<mp_limb_t[]> heap;
};

#define MPFR_TMP_VAR(x, p) QoreMpfrTmp tmp_##x((mpfr_prec_t)(p)); mpfr_t& x = tmp_##x.num

// for binary operations on MPFR data
typedef int (*q_mpfr_binary_func_t)(mpfr_t, const mpfr_t, const mpfr_t, mpfr_rnd_t);
// for unary operations on MPFR data
typedef int (*q_mpfr_unary_func_t)(mpfr_t, const mpfr_t, mpfr_rnd_t);
// for unary operations on MPFR data without a rounding argument
typedef int (*q_mpfr_unary_nr_func_t)(mpfr_t, const mpfr_t);

struct qore_number_private_intern {
    mpfr_t num;
    //! what the number is charged to in the sandbox memory accounting
    QoreSandboxChargeRecord sb;

    DLLLOCAL qore_number_private_intern() {
        mpfr_init2(num, QORE_DEFAULT_PREC);
        syncCharge();
    }

    //! Accounts the memory of the number, which depends on its precision
    /** Called whenever the precision is set: the significand of a number with the highest precision is a hundred times
        the size of its place in a list
    */
    DLLLOCAL void syncCharge() {
        sb.sync(sizeof(QoreNumberNode) + sizeof(qore_number_private_intern)
            + mpfr_custom_get_size(mpfr_get_prec(num)));
    }

    DLLLOCAL qore_number_private_intern(mpfr_prec_t prec) {
        if (prec > QORE_MAX_PREC)
            prec = QORE_MAX_PREC;
        mpfr_init2(num, prec);
        syncCharge();
    }

    DLLLOCAL ~qore_number_private_intern() {
        sb.release();
        mpfr_clear(num);
    }

    DLLLOCAL qore_number_private_intern(const qore_number_private_intern&) = delete;
    DLLLOCAL qore_number_private_intern& operator=(const qore_number_private_intern&) = delete;

    DLLLOCAL void checkPrec(q_mpfr_binary_func_t func, const mpfr_t r) {
        mpfr_prec_t prec;
        if (func == mpfr_mul || func == mpfr_div) {
            prec = mpfr_get_prec(num) + mpfr_get_prec(r);
        } else {
            prec = QORE_MAX(mpfr_get_prec(num), mpfr_get_prec(r)) + 1;
        }
        // as for the result of any other operation, the precision is at most QORE_MAX_PREC
        if (prec > QORE_MAX_PREC) {
            prec = QORE_MAX_PREC;
        }
        if (prec > mpfr_get_prec(num)) {
            mpfr_prec_round(num, prec, QORE_MPFR_RND);
            syncCharge();
        }
    }

    DLLLOCAL void setPrec(mpfr_prec_t prec) {
        if (prec > QORE_MAX_PREC)
            prec = QORE_MAX_PREC;
        mpfr_prec_round(num, prec, QORE_MPFR_RND);
        syncCharge();
    }

    DLLLOCAL static void do_divide_by_zero(ExceptionSink* xsink) {
        xsink->raiseException("DIVISION-BY-ZERO", "division by zero error in numeric operator");
    }

    DLLLOCAL static void checkFlags(ExceptionSink* xsink) {
#ifdef HAVE_MPFR_DIVBY0
        if (mpfr_divby0_p()) {
            mpfr_clear_divby0();
            do_divide_by_zero(xsink);
        }
#endif
        if (mpfr_erangeflag_p()) {
            mpfr_clear_erangeflag();
            xsink->raiseException("INVALID-NUMERIC-OPERATION", "invalid numeric operation attempted");
        }
    }
};

struct qore_number_private : public qore_number_private_intern {
    DLLLOCAL explicit qore_number_private(mpfr_prec_t prec) : qore_number_private_intern(prec) {
    }

    DLLLOCAL qore_number_private(double f) {
        /* from the MPFR docs: http://www.mpfr.org/mpfr-current/mpfr.html
            Note: If you want to store a floating-point constant to a mpfr_t, you should use mpfr_set_str
            (or one of the MPFR constant functions, such as mpfr_const_pi for Pi) instead of mpfr_set_flt,
            mpfr_set_d, mpfr_set_ld or mpfr_set_decimal64. Otherwise the floating-point constant will be
            first converted into a reduced-precision (e.g., 53-bit) binary (or decimal, for
            mpfr_set_decimal64) number before MPFR can work with it.
        */

        // as "%.17g" in the C locale: the decimal point does not depend on the locale (qore#8421)
        QoreString str;
        q_concat_float_g(str, f, 17);
        // MPFR accepts '.' in every locale, so no locale needs to be installed here
        mpfr_set_str(num, str.c_str(), 10, QORE_MPFR_RND);
    }

    DLLLOCAL qore_number_private(int64 i) {
        mpfr_set_sj(num, i, QORE_MPFR_RND);
    }

    //! returns the precision of a number parsed from a decimal string
    /** The precision depends only on the decimal value of the string, never on how it is written, so that numbers of
        the same value compare equal however they were made: a number literal, number() of a string with a sign,
        leading or trailing zeros or an exponent, or a value read from a decimal column with the zeros of its scale
        (issue #6976).  It is the largest of:
        - QORE_DEFAULT_PREC bits
        - the bits of the significant digits of the value plus QORE_NUM_STRING_GUARD_DIGITS digits: the significant
          digits are those of the shortest significand of the value, so leading zeros and the zeros at the end of
          the significand do not count (123.45678901234567890 and 1.234567890123456789e2 have 19); the guard digits
          make the binary conversion error of a decimal value show as a run of more than
          QORE_MPFR_ROUND_THRESHOLD_2 0 or 9 digits after the digits of the value in the string form of the number,
          which the display rounding removes, so that the number prints as the decimal value it was parsed from
          (issue #6824)
        - 5 bits for each power of 10 of the magnitude of the value (the decimal exponent of its first significant
          digit), which makes an integer value exact and keeps the precision of a value with a large or small
          exponent

        and at most QORE_MAX_PREC bits.  A string that is not a decimal number (NaN or infinity) has
        QORE_DEFAULT_PREC bits; the digits are read as mpfr_set_str() reads them, up to the first character that is
        not part of the number.
    */
    DLLLOCAL static mpfr_prec_t getDecimalStringPrec(const char* str) {
        const char* p = str;
        while (*p == ' ' || (*p >= '\t' && *p <= '\r')) {
            ++p;
        }
        if (*p == '-' || *p == '+') {
            ++p;
        }
        // the index of each digit of the significand, the number of digits before the decimal point, and the indices
        // of the first and last nonzero digits
        int64_t index = 0;
        int64_t int_digits = -1;
        int64_t first = -1;
        int64_t last = -1;
        for (; ; ++p) {
            if (*p >= '0' && *p <= '9') {
                if (*p != '0') {
                    if (first < 0) {
                        first = index;
                    }
                    last = index;
                }
                ++index;
            } else if (*p == '.' && int_digits < 0) {
                int_digits = index;
            } else {
                break;
            }
        }
        // zero, or not a decimal number
        if (first < 0) {
            return QORE_DEFAULT_PREC;
        }
        if (int_digits < 0) {
            int_digits = index;
        }
        // the exponent; a larger one than QORE_MAX_PREC gives the maximum precision anyway
        int64_t exp = 0;
        if (index && (*p == 'e' || *p == 'E')) {
            ++p;
            bool neg = false;
            if (*p == '-' || *p == '+') {
                neg = *p == '-';
                ++p;
            }
            for (; *p >= '0' && *p <= '9'; ++p) {
                if (exp <= QORE_MAX_PREC) {
                    exp = exp * 10 + (*p - '0');
                }
            }
            if (neg) {
                exp = -exp;
            }
        }
        // the significant digits, and the decimal exponent of the first significant digit
        return getDecimalPrec(last - first + 1, int_digits - 1 - first + exp);
    }

    //! returns the precision of a nonzero decimal value (see getDecimalStringPrec())
    /** @param digits the significant digits of the value: those of its shortest significand
        @param magnitude the decimal exponent of the first significant digit of the value
    */
    DLLLOCAL static mpfr_prec_t getDecimalPrec(int64_t digits, int64_t magnitude) {
        if (magnitude < 0) {
            magnitude = -magnitude;
        }
        if (digits > QORE_MAX_PREC || magnitude > QORE_MAX_PREC / 5) {
            return QORE_MAX_PREC;
        }
        // log2(10) < 3.322 bits per decimal digit
        int64_t prec = ((digits + QORE_NUM_STRING_GUARD_DIGITS) * 3322 + 999) / 1000;
        prec = QORE_MAX(prec, magnitude * 5);
        if (prec > QORE_MAX_PREC) {
            prec = QORE_MAX_PREC;
        }
        return QORE_MAX(QORE_DEFAULT_PREC, static_cast<mpfr_prec_t>(prec));
    }

    DLLLOCAL qore_number_private(const char* str) : qore_number_private_intern(getDecimalStringPrec(str)) {
        if (!str[0]) {
            mpfr_set_sj(num, 0, QORE_MPFR_RND);
        } else {
            // MPFR also accepts the decimal point of the locale; only '.' is one (qore#8421)
            QoreClassicLocaleHelper classic;
            mpfr_set_str(num, str, 10, QORE_MPFR_RND);
        }
    }

    DLLLOCAL qore_number_private(const char* str, unsigned prec) : qore_number_private_intern(QORE_MAX(QORE_DEFAULT_PREC, prec)) {
        QoreClassicLocaleHelper classic;
        mpfr_set_str(num, str, 10, QORE_MPFR_RND);
    }

    DLLLOCAL qore_number_private(const qore_number_private& old) : qore_number_private_intern(mpfr_get_prec(old.num)) {
        mpfr_set(num, old.num, QORE_MPFR_RND);
    }

    DLLLOCAL double getAsFloat() const {
        return mpfr_get_d(num, QORE_MPFR_RND);
    }

    DLLLOCAL int64 getAsBigInt() const {
        return mpfr_get_sj(num, QORE_MPFR_RNDZ);
    }

    DLLLOCAL bool getAsBool() const {
        return !zero();
    }

    DLLLOCAL bool zero() const {
        return (bool)mpfr_zero_p(num);
    }

    DLLLOCAL bool nan() const {
        return (bool)mpfr_nan_p(num);
    }

    //! appends a binary key of the exact value of the number (see QoreNumberNode::appendExactKey())
    /** The significand of an MPFR number is normalized (its most significant bit is set) and aligned to the most
        significant bit of its most significant limb, so two numbers of the same value at different precisions have
        the same limbs but for zero limbs at the end of the one of the higher precision, which are left out.
    */
    DLLLOCAL void appendExactKey(std::string& key) const {
        if (mpfr_nan_p(num)) {
            key += 'N';
            return;
        }
        if (mpfr_zero_p(num)) {
            // +0 == -0
            key += '0';
            return;
        }
        bool neg = mpfr_signbit(num);
        if (mpfr_inf_p(num)) {
            key += neg ? '-' : '+';
            key += 'I';
            return;
        }
        key += neg ? '-' : '+';
        int64 exp = (int64)mpfr_get_exp(num);
        key.append(reinterpret_cast<const char*>(&exp), sizeof(exp));
        // the limbs from the least significant one: the zero limbs at the low end are left out; this relies on two
        // properties of MPFR: mpfr_custom_get_significand() gives the significand of any mpfr_t (it reads its
        // limb pointer), and the bits of the least significant limb below the precision are always zero (an MPFR
        // invariant, checked by mpfr_check()), so two equal values have equal limbs in a partly used last limb too
        const mp_limb_t* limbs = static_cast<const mp_limb_t*>(mpfr_custom_get_significand(num));
        size_t n = (mpfr_get_prec(num) + GMP_NUMB_BITS - 1) / GMP_NUMB_BITS;
        size_t low = 0;
        while (low < n && !limbs[low]) {
            ++low;
        }
        for (size_t i = n; i > low; --i) {
            key.append(reinterpret_cast<const char*>(&limbs[i - 1]), sizeof(mp_limb_t));
        }
    }

    DLLLOCAL bool inf() const {
        return (bool)mpfr_inf_p(num);
    }

    DLLLOCAL bool number() const {
        return (bool)mpfr_number_p(num);
    }

#ifdef HAVE_MPFR_REGULAR
    // regular and not zero
    DLLLOCAL bool regular() const {
        return (bool)mpfr_regular_p(num);
    }
#endif

    DLLLOCAL int sign() const {
        return mpfr_sgn(num);
    }

    //! appends the number formatted with a printf() format
    /** @return 0 if the number was appended, -1 if its output cannot be formatted (it is then not appended), as it
        would be longer than INT_MAX characters
    */
    DLLLOCAL int sprintf(QoreString& str, const char* fmt) const {
        // MPFR and the C library write the decimal point of the locale: an embedding application or a module can set
        // one that is not '.' with setlocale() (qore#8421)
        QoreClassicLocaleHelper classic;
#ifdef HAVE_MPFR_SPRINTF
        //printd(5, "qore_number_private::sprintf() fmt: '%s'\n", fmt);
        int len = mpfr_snprintf(0, 0, fmt, num);
        if (len < 0) {
            return -1;
        }
        if (!len) {
            return 0;
        }
        str.allocate(str.size() + len + 1);
        mpfr_sprintf((char*)(str.getBuffer() + str.size()), fmt, num);
        str.terminate(str.size() + len);
#else
        // if there is no mpfr_sprintf, then we convert to a long double and output the number
        long double ld = mpfr_get_ld(num, QORE_MPFR_RND);
        int len = ::snprintf(0, 0, fmt, ld);
        if (len < 0) {
            return -1;
        }
        if (!len) {
            return 0;
        }
        str.allocate(str.size() + len + 1);
        ::snprintf((char*)(str.getBuffer() + str.size()), len + 1, fmt, ld);
        str.terminate(str.size() + len);
#endif
        return 0;
    }

    DLLLOCAL void getScientificString(QoreString& str, bool round = true) const {
#ifdef HAVE_MPFR_SPRINTF
        if (sprintf(str, "%Re")) {
            numError(str);
        }
#else
        if (sprintf(str, "%Le")) {
            numError(str);
        }
#endif

        if (round) {
            qore_offset_t i = str.find('.');
            if (i != -1) {
                qore_offset_t e = str.rfind('e');
                if (e != -1) {
                    applyRoundingHeuristic(str, i, e);
                }
            }
        }
    }

    //! appends the string form of the number
    /** @param str the string to append to
        @param round apply the display rounding (applyRoundingHeuristic())
        @param base the base of the digits
        @param rounding if not null and the display rounding removed digits, set to the digits through the end of
        the run of 0 or 9 digits that it removed with the digits after it; otherwise unchanged
    */
    DLLLOCAL void getAsString(QoreString& str, bool round = true, int base = 10,
            qore_number_rounding_info_t* rounding = nullptr) const;

    //! returns an upper bound of the size of the string that getAsString() gives, which follows from the exponent
    DLLLOCAL size_t getStringSize(int base) const;

    //! checks the size of the string that getAsString() gives against the sandbox memory limit
    /** @return 0 if it fits, -1 if not (exception raised)
    */
    DLLLOCAL int checkStringSize(int base, ExceptionSink* xsink) const;

    //! appends the decimal string to convert the number to a fixed-scale decimal value
    /** See QoreNumberNode::getDecimalString()
    */
    DLLLOCAL int getDecimalString(QoreString& str, int precision, int scale, ExceptionSink* xsink) const;

    DLLLOCAL int getRoundTripString(QoreString& str, bool scientific, ExceptionSink* xsink) const;

    DLLLOCAL static int getFloatRoundTripString(QoreString& str, double value, bool scientific, ExceptionSink* xsink);

    DLLLOCAL void toString(QoreString& str, int fmt = QORE_NF_DEFAULT) const {
        bool raw = !(fmt & QORE_NF_RAW);
        if (fmt & QORE_NF_SCIENTIFIC)
            getScientificString(str, raw);
        else
            getAsString(str, raw);
    }

    DLLLOCAL int format(QoreString& str, const QoreString& fmt, ExceptionSink* xsink) {
        if (checkStringSize(10, xsink)) {
            return -1;
        }
        getAsString(str);
        return formatNumberString(str, fmt, xsink);
    }

    DLLLOCAL int format(QoreString& str, int prec, const QoreString& dsep_str, const QoreString& tsep_str, ExceptionSink* xsink) {
        if (checkStringSize(10, xsink)) {
            return -1;
        }
        getAsString(str);
        return formatNumberString(str, prec, dsep_str, tsep_str, xsink);
    }

    DLLLOCAL bool lessThan(const qore_number_private& right) const {
        return mpfr_less_p(num, right.num);
    }

    DLLLOCAL bool lessThan(double right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num) || std::isnan(right)) // If any of the "numbers" is NaN.
            return false;
        mpfr_set_d(r, right, QORE_MPFR_RND);
        return mpfr_less_p(num, r);
    }

    DLLLOCAL bool lessThan(int64 right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num)) // If the number is NaN.
            return false;
        mpfr_set_sj(r, right, QORE_MPFR_RND);
        return mpfr_less_p(num, r);
    }

    DLLLOCAL bool lessThanOrEqual(const qore_number_private& right) const {
        return mpfr_lessequal_p(num, right.num);
    }

    DLLLOCAL bool lessThanOrEqual(double right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num) || std::isnan(right)) // If any of the "numbers" is NaN.
            return false;
        mpfr_set_d(r, right, QORE_MPFR_RND);
        return mpfr_lessequal_p(num, r);
    }

    DLLLOCAL bool lessThanOrEqual(int64 right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num)) // If the number is NaN.
            return false;
        mpfr_set_sj(r, right, QORE_MPFR_RND);
        return mpfr_lessequal_p(num, r);
    }

    DLLLOCAL bool greaterThan(const qore_number_private& right) const {
        return mpfr_greater_p(num, right.num);
    }

    DLLLOCAL bool greaterThan(double right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num) || std::isnan(right)) // If any of the "numbers" is NaN.
            return false;
        mpfr_set_d(r, right, QORE_MPFR_RND);
        return mpfr_greater_p(num, r);
    }

    DLLLOCAL bool greaterThan(int64 right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num)) // If the number is NaN.
            return false;
        mpfr_set_sj(r, right, QORE_MPFR_RND);
        return mpfr_greater_p(num, r);
    }

    DLLLOCAL bool greaterThanOrEqual(const qore_number_private& right) const {
        return mpfr_greaterequal_p(num, right.num);
    }

    DLLLOCAL bool greaterThanOrEqual(double right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num) || std::isnan(right)) // If any of the "numbers" is NaN.
            return false;
        mpfr_set_d(r, right, QORE_MPFR_RND);
        return mpfr_greaterequal_p(num, r);
    }

    DLLLOCAL bool greaterThanOrEqual(int64 right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num)) // If the number is NaN.
            return false;
        mpfr_set_sj(r, right, QORE_MPFR_RND);
        return mpfr_greaterequal_p(num, r);
    }

    DLLLOCAL bool equals(const qore_number_private& right) const {
        return mpfr_equal_p(num, right.num);
    }

    DLLLOCAL bool equals(double right) const {
        if (mpfr_nan_p(num) || std::isnan(right)) // If any of the "numbers" is NaN.
            return false;
        return 0 == mpfr_cmp_d(num, right);
    }

    DLLLOCAL bool equals(int64 right) const {
        MPFR_TMP_VAR(r, QORE_DEFAULT_PREC);
        if (mpfr_nan_p(num)) // If the number is NaN.
            return false;
        mpfr_set_sj(r, right, QORE_MPFR_RND);
        return mpfr_equal_p(num, r);
    }

    DLLLOCAL qore_number_private* doBinary(q_mpfr_binary_func_t func, const qore_number_private& r, ExceptionSink* xsink = 0) const {
        mpfr_prec_t prec;
        if (func == mpfr_pow) {
            // the precision grows with the magnitude of the integer part of the exponent; it is at least the base's,
            // as for an exponent between -1 and 1, NaN or a negative exponent, which gave a precision that MPFR
            // rejects by aborting the process
            int64 e = r.getAsBigInt();
            mpfr_prec_t m = e < -QORE_MAX_PREC || e > QORE_MAX_PREC
                ? QORE_MAX_PREC
                : (e < 0 ? static_cast<mpfr_prec_t>(-e) : static_cast<mpfr_prec_t>(e));
            prec = mpfr_get_prec(num) * QORE_MAX(static_cast<mpfr_prec_t>(1), m);
        } else if (func == mpfr_mul || func == mpfr_div) {
            prec = mpfr_get_prec(num) + mpfr_get_prec(r.num);
        } else {
            prec = QORE_MAX(mpfr_get_prec(num), mpfr_get_prec(r.num)) + 1;
        }
        std::unique_ptr<qore_number_private> p(new qore_number_private(prec));
        func(p->num, num, r.num, QORE_MPFR_RND);
        if (xsink)
            checkFlags(xsink);

        return (xsink && *xsink) ? 0 : p.release();
    }

    DLLLOCAL qore_number_private* doPlus(const qore_number_private& r) const {
        return doBinary(mpfr_add, r);
    }

    DLLLOCAL qore_number_private* doMinus(const qore_number_private& r) const {
        return doBinary(mpfr_sub, r);
    }

    DLLLOCAL qore_number_private* doMultiply(const qore_number_private& r) const {
        return doBinary(mpfr_mul, r);
    }

    //! a division by zero (also of zero, infinity or NaN, and by -0) raises DIVISION-BY-ZERO (qore#1034)
    /** The divisor is checked before the division, which then cannot set the MPFR divide-by-zero flag; the MPFR
        flags, which are global to the thread and which other operations may have left set, are not read
    */
    DLLLOCAL qore_number_private* doDivideBy(const qore_number_private& r, ExceptionSink* xsink) const {
        if (r.zero()) {
            do_divide_by_zero(xsink);
            return nullptr;
        }
        return doBinary(mpfr_div, r);
    }

    DLLLOCAL qore_number_private* doUnary(q_mpfr_unary_func_t func, ExceptionSink* xsink = 0) const {
        qore_number_private* p = new qore_number_private(*this);
        func(p->num, num, QORE_MPFR_RND);
        if (xsink)
            checkFlags(xsink);

        return p;
    }

    DLLLOCAL void negateInPlace() {
        mpfr_neg(num, num, QORE_MPFR_RND);
    }

    DLLLOCAL qore_number_private* negate() const {
        return doUnary(mpfr_neg);
    }

    DLLLOCAL qore_number_private* absolute() const {
        return doUnary(mpfr_abs);
    }

    DLLLOCAL qore_number_private* doUnaryNR(q_mpfr_unary_nr_func_t func, ExceptionSink* xsink = 0) const {
        qore_number_private* p = new qore_number_private(*this);
        func(p->num, num);
        if (xsink)
            checkFlags(xsink);

        return p;
    }

    // for round functions: round(), ceil(), floor()
    //! rounds to a multiple of 10^-prec, exactly; see roundDecimal()
    /** With digits after the decimal point (@a prec > 0), the result is a decimal value, and it has the precision of
        the number parsed from its decimal string (see getDecimalRoundPrec()), so that it is the same number as the
        number literal of the value (issue #7014); otherwise the result has the precision of the number.
    */
    DLLLOCAL qore_number_private* doRoundNR(q_mpfr_unary_nr_func_t func, int64 prec = 0, ExceptionSink* xsink = NULL)
            const {
        std::unique_ptr<qore_number_private> p0(new qore_number_private(prec > 0 && mpfr_regular_p(num)
            ? getDecimalRoundPrec(num, func, prec)
            : mpfr_get_prec(num)));

        // zero, infinity and NaN are their own result at any precision
        if (prec == 0 || !mpfr_regular_p(num)) {
            func(p0->num, num);
        } else {
            roundDecimal(p0->num, num, func, prec);
        }

        if (xsink)
            checkFlags(xsink);

        return p0.release();
    }

    //! sets @a rv to the multiple of 10^-prec given by @a func (mpfr_round(), mpfr_ceil() or mpfr_floor()) for @a x
    /** The multiple is found exactly, in integer arithmetic, and @a rv is it correctly rounded to its own precision;
        no floating-point power of 10 is used, so that any precision is exact (qore#6278)

        @param rv the result; its precision is that of the result
        @param x a regular (finite, nonzero) value
        @param func mpfr_round() (halfway values are rounded away from zero), mpfr_ceil() or mpfr_floor()
        @param prec the number of decimal digits after the decimal point; a negative number rounds to a power of 10
    */
    DLLLOCAL static void roundDecimal(mpfr_t rv, const mpfr_t x, q_mpfr_unary_nr_func_t func, int64 prec);

    //! returns the precision of the number parsed from the decimal string of the multiple of 10^-prec that
    //! roundDecimal() gives for @a x (see getDecimalStringPrec())
    /** The result of roundDecimal() correctly rounded to this precision is the number parsed from its decimal string
        (issue #7014)

        @param x a regular (finite, nonzero) value
        @param func mpfr_round(), mpfr_ceil() or mpfr_floor()
        @param prec the number of decimal digits after the decimal point; must be positive
    */
    DLLLOCAL static mpfr_prec_t getDecimalRoundPrec(const mpfr_t x, q_mpfr_unary_nr_func_t func, int64 prec);

    //! returns the most bytes that the decimal text of the number can have, without making it
    /** a number of a few bytes, such as 1e1000000000n, can have a text of any size
    */
    DLLLOCAL size_t getMaxTextSize() const {
        // the sign, the point, a leading zero and rounding
        constexpr size_t Extra = 16;
        size_t bits = static_cast<size_t>(getPrec());
        if (number() && !zero()) {
            const mpfr_exp_t exp = mpfr_get_exp(num);
            if (exp < 0) {
                // the zeros after the point
                bits += static_cast<size_t>(-(exp + 1)) + 1;
            } else if (static_cast<size_t>(exp) > bits) {
                bits = static_cast<size_t>(exp);
            }
        }
        // log10(2) < 0.30103
        return bits / 100000 * 30103 + bits % 100000 * 30103 / 100000 + Extra;
    }

    DLLLOCAL mpfr_prec_t getPrec() const {
        return mpfr_get_prec(num);
    }

    DLLLOCAL void inc() {
        MPFR_TMP_VAR(tmp, mpfr_get_prec(num));
        mpfr_set(tmp, num, QORE_MPFR_RND);
        mpfr_add_si(num, tmp, 1, QORE_MPFR_RND);
    }

    DLLLOCAL void dec() {
        MPFR_TMP_VAR(tmp, mpfr_get_prec(num));
        mpfr_set(tmp, num, QORE_MPFR_RND);
        mpfr_sub_si(num, tmp, 1, QORE_MPFR_RND);
    }

    DLLLOCAL void doBinaryInplace(q_mpfr_binary_func_t func, const qore_number_private& r, ExceptionSink* xsink = 0) {
        checkPrec(func, r.num);
        // some compilers (sun/oracle pro c++ notably) do not support arrays with a variable size
        // if not, we can't use the stack for the temporary variable and have to use a dynamically-allocated one
        MPFR_TMP_VAR(tmp, mpfr_get_prec(num));
        mpfr_set(tmp, num, QORE_MPFR_RND);
        func(num, tmp, r.num, QORE_MPFR_RND);
        if (xsink)
            checkFlags(xsink);
    }

    DLLLOCAL void plusEquals(const qore_number_private& r) {
        doBinaryInplace(mpfr_add, r);
    }

    DLLLOCAL void minusEquals(const qore_number_private& r) {
        doBinaryInplace(mpfr_sub, r);
    }

    DLLLOCAL void multiplyEquals(const qore_number_private& r) {
        doBinaryInplace(mpfr_mul, r);
    }

    DLLLOCAL void divideEquals(const qore_number_private& r) {
        assert(!r.zero());
        doBinaryInplace(mpfr_div, r);
    }

    DLLLOCAL static void negateInPlace(QoreNumberNode& n) {
        n.priv->negateInPlace();
    }

    DLLLOCAL static int doRound(QoreString& num, qore_offset_t& dp, int prec);

    DLLLOCAL static int formatNumberString(QoreString& num, const QoreString& fmt, ExceptionSink* xsink);

    DLLLOCAL static int formatNumberString(QoreString& num, int prec, const QoreString& dsep_str, const QoreString& tsep_str, ExceptionSink* xsink);

protected:
    // assumes dsep, tsep and num all have the same encoding
    DLLLOCAL static int formatNumberStringIntern(QoreString& num, int prec, const QoreString& dsep, const QoreString& tsep, ExceptionSink* xsink);

public:
    DLLLOCAL static void numError(QoreString& str) {
        str.concat("<number error>");
    }

    // try to remove noise from the binary -> decimal conversion process in insignificant digits
    /** @param str the string holding the number
        @param dp the offset of the decimal point
        @param last the offset after the last digit to check
        @param round_threshold_1 a run of more 0 or 9 digits than this ends the significant digits
        @param round_threshold_2 a run of more 0 or 9 digits than this stops the scan
        @param num_start the offset where the number starts in \a str; the leading zeros of a fraction whose
        integer part is zero are not noise, so the scan starts at its first significant digit
        @param rounding if not null and the rounding removes digits, set to the digits from \a num_start through
        the end of the run of 0 or 9 digits that the rounding removes with the digits after it; otherwise unchanged
    */
    DLLLOCAL static void applyRoundingHeuristic(QoreString& str, size_t dp, size_t last,
        int round_threshold_1 = QORE_MPFR_ROUND_THRESHOLD, int round_threshold_2 = QORE_MPFR_ROUND_THRESHOLD_2,
        size_t num_start = 0, qore_number_rounding_info_t* rounding = nullptr);

    // try to remove noise from the binary -> decimal conversion process in insignificant digits
    /** finds the decimal point and attempts to remove noise and round the number if found
    */
    DLLLOCAL static void applyRoundingHeuristicToString(QoreString& str,
                int round_threshold_1 = QORE_MPFR_ROUND_THRESHOLD,
        int round_threshold_2 = QORE_MPFR_ROUND_THRESHOLD_2) {
        qore_offset_t i = str.find('.');
        if (i != -1) {
            applyRoundingHeuristic(str, i, str.size(), round_threshold_1, round_threshold_2);
        }
    }

    // returns number of digits inserted
    DLLLOCAL static int roundUp(QoreString& str, qore_offset_t pos);

    // static accessor methods
    //! appends a number formatted with a printf() format; returns -1 if its output cannot be formatted, 0 otherwise
    DLLLOCAL static int sprintf(const QoreNumberNode& n, QoreString& str, const char* fmt) {
        return n.priv->sprintf(str, fmt);
    }

    DLLLOCAL static void inc(QoreNumberNode& n) {
        n.priv->inc();
    }

    DLLLOCAL static void dec(QoreNumberNode& n) {
        n.priv->dec();
    }

    DLLLOCAL static void plusEquals(QoreNumberNode& n, const QoreNumberNode& r) {
        n.priv->plusEquals(*r.priv);
    }

    DLLLOCAL static void minusEquals(QoreNumberNode& n, const QoreNumberNode& r) {
        n.priv->minusEquals(*r.priv);
    }

    DLLLOCAL static void multiplyEquals(QoreNumberNode& n, const QoreNumberNode& r) {
        n.priv->multiplyEquals(*r.priv);
    }

    DLLLOCAL static void divideEquals(QoreNumberNode& n, const QoreNumberNode& r) {
        n.priv->divideEquals(*r.priv);
    }

    DLLLOCAL static QoreNumberNode* doUnary(const QoreNumberNode& n, q_mpfr_unary_func_t func, ExceptionSink* xsink = 0) {
        qore_number_private* p = n.priv->doUnary(func, xsink);
        return p ? new QoreNumberNode(p) : 0;
    }

    DLLLOCAL static QoreNumberNode* doBinary(const QoreNumberNode& n, q_mpfr_binary_func_t func, const QoreNumberNode& r, ExceptionSink* xsink = 0) {
        qore_number_private* p = n.priv->doBinary(func, *r.priv, xsink);
        return p ? new QoreNumberNode(p) : 0;
    }

    DLLLOCAL static QoreNumberNode* doUnaryNR(const QoreNumberNode& n, q_mpfr_unary_nr_func_t func, ExceptionSink* xsink = 0) {
        qore_number_private* p = n.priv->doUnaryNR(func, xsink);
        return p ? new QoreNumberNode(p) : 0;
    }

    DLLLOCAL static QoreNumberNode* doRoundNR(const QoreNumberNode& n, q_mpfr_unary_nr_func_t func, int64 prec = 0,
            ExceptionSink* xsink = 0) {
        qore_number_private* p = n.priv->doRoundNR(func, prec, xsink);
        return p ? new QoreNumberNode(p) : 0;
    }

    DLLLOCAL static QoreNumberNode* getNaNumber() {
        return new QoreNumberNode(new qore_number_private("@NaN@"));
    }

    DLLLOCAL static QoreNumberNode* getInfinity() {
        return new QoreNumberNode(new qore_number_private("@Inf@"));
    }

    DLLLOCAL static QoreNumberNode* getPi() {
        qore_number_private* p = new qore_number_private(0ll);
        mpfr_const_pi(p->num, QORE_MPFR_RND);
#ifdef HAVE_MPFR_BUILDOPT_TLS_P
        // avoid leaving MPFR cache allocations behind after one-time PI initialization
        mpfr_free_cache2(static_cast<mpfr_free_cache_t>(MPFR_FREE_LOCAL_CACHE | MPFR_FREE_GLOBAL_CACHE));
        mpfr_free_pool();
        mpfr_mp_memory_cleanup();
#endif
        return new QoreNumberNode(p);
    }

    DLLLOCAL static qore_number_private* get(const QoreNumberNode& n) {
        return n.priv;
    }

    DLLLOCAL static QoreStringNode* toBase(double f, int base, ExceptionSink* xsink) {
        std::unique_ptr<qore_number_private> n(new qore_number_private(f));
        return qore_number_private::toBase(n.get(), base, xsink);
    }

    DLLLOCAL static QoreStringNode* toBase(const QoreNumberNode& n, int base, ExceptionSink* xsink) {
        return qore_number_private::toBase(n.priv, base, xsink);
    }

    DLLLOCAL static QoreStringNode* toBase(qore_number_private* n, int base, ExceptionSink* xsink) {
        if (base < 2 || base > 36) {
            xsink -> raiseException("INVALID-BASE", "base %d is invalid; base must be 2 - 36 inclusive", base);
            return 0;
        }

        if (n->checkStringSize(base, xsink)) {
            return nullptr;
        }

        QoreString qs;
        n -> getAsString(qs, 1, base);
        qs.toupr();
        return new QoreStringNode(qs);
    }
};

#endif
