/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    yaml-scalar-util.cpp

    Shared scalar parsing utilities for YAML module

    Qore Programming Language

    Copyright 2003 - 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include "yaml-scalar-util.h"
#include "yaml-module.h"

#include <climits>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <ctype.h>
#include <errno.h>
#include <strings.h>
#include <math.h>

static const char* invalid_date_format = "invalid date format";
static const char* truncated_date = "invalid date format; input truncated";
static const char* invalid_chars_after_time = "invalid characters after time value";

static DateTimeNode* dt_err(ExceptionSink* xsink, const char* val, size_t len, const char* msg) {
    QoreString quoted(QCS_UTF8);
    DateTime::formatErrorInput(quoted, val, len);
    xsink->raiseException(QY_PARSE_ERR, "cannot parse timestamp value %s: %s", quoted.c_str(), msg);
    return nullptr;
}

static unsigned is_prec(const char* str, size_t len, ExceptionSink* xsink) {
    unsigned iteration = 0;
    if (len < 3 || str[0] != '{') {
        return 0;
    }

    const char* p = str + 1;
    const char* end = str + len;
    unsigned prec = 0;
    while (p < end && isdigit(static_cast<unsigned char>(*p))) {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
            return 0;
        }
        unsigned digit = *p++ - '0';
        if (prec > (UINT_MAX - digit) / 10) {
            return 0;
        }
        prec = prec * 10 + digit;
    }
    if (p == (str + 1) || p == end || *p != '}' || (p + 1) != end) {
        return 0;
    }
    return prec;
}

// Match only the special float spellings defined by the YAML core schema.
// In particular, NaN has no sign and arbitrary mixed case is not accepted.
static bool yaml_try_parse_special_float(const char* val, size_t len, double& result) {
    bool sign = len && (*val == '-' || *val == '+');
    if (len == static_cast<size_t>(4 + sign)
        && (!memcmp(val + sign, ".inf", 4) || !memcmp(val + sign, ".Inf", 4)
            || !memcmp(val + sign, ".INF", 4))) {
        result = *val == '-' ? -INFINITY : INFINITY;
        return true;
    }
    if (len == 4 && (!memcmp(val, ".nan", 4) || !memcmp(val, ".NaN", 4) || !memcmp(val, ".NAN", 4))) {
        result = NAN;
        return true;
    }
    return false;
}

// Scan a decimal mantissa and optional exponent, requiring digits in each.
// Return the first unconsumed byte so callers can validate Qore number suffixes.
static const char* yaml_scan_numeric(const char* val, size_t len, bool& integer, ExceptionSink* xsink) {
    unsigned iteration = 0;
    const char* str = val;
    const char* end = val + len;
    integer = true;
    if (str != end && (*str == '-' || *str == '+')) {
        ++str;
    }
    const char* digits = str;
    while (str != end && *str >= '0' && *str <= '9') {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
            return nullptr;
        }
        ++str;
    }
    bool mantissa_digits = str != digits;
    if (str != end && *str == '.') {
        integer = false;
        digits = ++str;
        while (str != end && *str >= '0' && *str <= '9') {
            if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
                return nullptr;
            }
            ++str;
        }
        mantissa_digits = mantissa_digits || str != digits;
    }
    if (!mantissa_digits) {
        return nullptr;
    }
    if (str != end && (*str == 'e' || *str == 'E')) {
        integer = false;
        ++str;
        if (str != end && (*str == '-' || *str == '+')) {
            ++str;
        }
        digits = str;
        while (str != end && *str >= '0' && *str <= '9') {
            if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
                return nullptr;
            }
            ++str;
        }
        if (str == digits) {
            return nullptr;
        }
    }
    return str;
}

double yaml_parse_float(const char* val, size_t len, ExceptionSink* xsink) {
    assert(val);
    double special;
    if (yaml_try_parse_special_float(val, len, special)) {
        return special;
    }
    bool sign = (*val == '-' || *val == '+');
    if ((len == static_cast<size_t>(5 + sign)) && (!strcasecmp(val + sign, "@nan@")
        || !strcasecmp(val + sign, "@inf@"))) {
        if (val[1 + sign] == 'n' || val[1 + sign] == 'N') {
            return (double)NAN;
        }
        double d = (double)INFINITY;
        if (*val == '-') {
            d = -d;
        }
        return d;
    }
    bool integer;
    if (yaml_scan_numeric(val, len, integer, xsink) != val + len) {
        if (*xsink) return 0.0;
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse floating-point value %s", quoted.c_str());
        return 0.0;
    }
    // Use locale-independent parsing
    return q_strtod(val);
}

QoreNumberNode* yaml_parse_number(const char* val, size_t len, ExceptionSink* xsink) {
    assert(val);
    auto invalid = [&]() -> QoreNumberNode* {
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse number value %s", quoted.c_str());
        return nullptr;
    };
    if (!len || memchr(val, '\0', len)) {
        return invalid();
    }
    const char* end = val + len;
    bool sign = (*val == '-' || *val == '+');

    // check for @inf@ and @nan@
    if (len >= static_cast<size_t>(5 + sign)
            && (!strncasecmp(val + sign, "@nan@", 5) || !strncasecmp(val + sign, "@inf@", 5))) {
        const char* p = val + sign + 5;
        if (p == end) {
            return new QoreNumberNode(val);
        }
        if (*p == 'n') {
            ++p;
            if (p == end) {
                return new QoreNumberNode(val);
            }
            unsigned prec = is_prec(p, end - p, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (prec) {
                return new QoreNumberNode(val, prec);
            }
        }
        return invalid();
    }

    bool integer;
    const char* p = yaml_scan_numeric(val, len, integer, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (!p) {
        return invalid();
    }
    if (p < end && *p == 'n') {
        ++p;
    }
    if (p == end) {
        return new QoreNumberNode(val);
    }
    if (*p == '{') {
        unsigned prec = is_prec(p, end - p, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (prec) {
            return new QoreNumberNode(val, prec);
        }
    }
    return invalid();
}

QoreValue yaml_try_parse_number(const char* val, size_t len, ExceptionSink* xsink, bool no_simple_numeric) {
    assert(val);
    double special;
    if (yaml_try_parse_special_float(val, len, special)) {
        return no_simple_numeric ? QoreValue() : QoreValue(special);
    }

    bool sign = (*val == '-' || *val == '+');

    // check for @inf@ and @nan@
    if (!strncasecmp(val + sign, "@nan@", 5) || !strncasecmp(val + sign, "@inf@", 5)) {
        if (len == static_cast<size_t>(5 + sign)) {
            if (val[1 + sign] == 'n' || val[1 + sign] == 'N')
                return (double)NAN;
            double d = (double)INFINITY;
            if (*val == '-')
                d = -d;
            return d;
        }
        if (val[5 + sign] == 'n') {
            if (len == static_cast<size_t>(6 + sign))
                return new QoreNumberNode(val);
            else {
                unsigned prec = is_prec(val + sign + 6, len - sign - 6, xsink);
                if (prec)
                    return new QoreNumberNode(val, prec);
            }
        }
        return QoreValue();
    }

    bool integer;
    const char* str = yaml_scan_numeric(val, len, integer, xsink);
    if (!str) {
        return QoreValue();
    }
    if (str != val + len) {
        if (*str == 'n') {
            if (str + 1 == val + len) {
                return new QoreNumberNode(val);
            }
            unsigned prec = is_prec(str + 1, len - (str - val) - 1, xsink);
            if (prec) {
                return new QoreNumberNode(val, prec);
            }
        }
        return QoreValue();
    }

    if (integer) {
        if ((len < 19
            || (len == 19 && !sign
                && ((strcmp(val, "9223372036854775807") <= 0)))
            || (len == 20 && sign
                && ((*val == '+' && strcmp(val, "+9223372036854775807") <= 0)
                    || (*val == '-' && strcmp(val, "-9223372036854775808") <= 0))))) {
            if (no_simple_numeric) {
                return QoreValue();
            }
            errno = 0;
            int64 iv = strtoll(val, 0, 10);
            assert(errno != ERANGE);
            return iv;
        }
        // if it is an integer requiring > 64bits, use "number" if possible
        return new QoreNumberNode(val);
    }

    // Use locale-independent parsing
    return no_simple_numeric ? QoreValue() : QoreValue(q_strtod(val));
}

// Checks if the value matches the pattern for an absolute date/time string.
// This performs format validation only (YYYY-MM-DD pattern with valid ranges for month 01-12
// and day 01-31); actual date validity (e.g., rejecting Feb 30) is handled by
// yaml_parse_absolute_date() when the date is parsed by Qore's date parsing functions.
bool yaml_check_absolute_date(size_t len, const char* val, bool quoted) {
    if (quoted) {
        // we expect a full date when single quoted
        return (len >= 19 && isdigit(static_cast<unsigned char>(val[0])) && isdigit(static_cast<unsigned char>(val[1])) && isdigit(static_cast<unsigned char>(val[2])) && isdigit(static_cast<unsigned char>(val[3]))
            && val[4] == '-'
            && ((val[5] == '0' && isdigit(static_cast<unsigned char>(val[6]))) || (val[5] == '1' && (val[6] >= '0' && val[6] <= '2')))
            && val[7] == '-'
            && (((val[8] >= '0' && val[8] <= '2') && isdigit(static_cast<unsigned char>(val[9])))
                || (val[8] == '3' && (val[9] == '0' || val[9] == '1')))
            && val[10] == ' '
            && (((val[11] == '0' || (val[11] == '1')) && isdigit(static_cast<unsigned char>(val[12])))
                || (val[11] == '2' && (val[12] >= '0' && val[12] <= '3')))
            && val[13] == ':'
            && ((val[14] >= '0' && val[14] <= '5') && isdigit(static_cast<unsigned char>(val[15])))
            && val[16] == ':'
            && ((val[17] >= '0' && val[17] <= '5') && isdigit(static_cast<unsigned char>(val[18]))));
    } else {
        return (len >= 9 && isdigit(static_cast<unsigned char>(val[0])) && isdigit(static_cast<unsigned char>(val[1])) && isdigit(static_cast<unsigned char>(val[2])) && isdigit(static_cast<unsigned char>(val[3]))
            && val[4] == '-'
            && ((val[5] == '0' && isdigit(static_cast<unsigned char>(val[6]))) || (val[5] == '1' && (val[6] >= '0' && val[6] <= '2')))
            && val[7] == '-'
            && (((val[8] >= '0' && val[8] <= '2') && isdigit(static_cast<unsigned char>(val[9])))
                || (val[8] == '3' && (val[9] == '0' || val[9] == '1'))));
    }
}

bool yaml_check_duration(const char* val, size_t len, ExceptionSink* xsink) {
    // the duration itself is read by Qore's date() parser, which follows ISO 8601 (see yaml_resolve_duration());
    // here a plain scalar is only checked for the text that a duration in ISO 8601 notation can contain: the "P",
    // the upper-case designators of ISO 8601, the Qore microsecond designator "u", digits, signs, decimal signs and
    // the separators of the alternative format; lower-case designators and white space, which date() also accepts in
    // strings, leave a plain scalar a string
    if (!len || val[0] != 'P') {
        return false;
    }
    unsigned iteration = 0;
    for (size_t i = 1; i < len; ++i) {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
            return false;
        }
        if (val[i] == '\0' || !strchr("0123456789YMWDTHSu-.,:", val[i])) {
            return false;
        }
    }
    return true;
}

DateTimeNode* yaml_resolve_duration(const char* val, size_t len, ExceptionSink* xsink) {
    if (!yaml_check_duration(val, len, xsink)) {
        return nullptr;
    }
    // a scalar that ISO 8601 does not read as a duration (ex: "PT", the country code of Portugal, or "P1D1D", with a
    // repeated component) is a string
    ExceptionSink dsink;
    DateTimeNode* rv = yaml_parse_duration(val, len, &dsink);
    if (dsink) {
        dsink.clear();
        return nullptr;
    }
    return rv;
}

// always return the date/time value in the current timezone
static DateTimeNode* yaml_return_date(DateTimeNode* d) {
    d->setZone(currentTZ());
    return d;
}

DateTimeNode* yaml_parse_absolute_date(const char* val, size_t len, ExceptionSink* xsink) {
    if (len < 8) {
        return dt_err(xsink, val, len, invalid_date_format);
    }

    const char* end = val + len;
    int year = 0;
    for (int i = 0; i < 4; ++i) {
        if (!isdigit(static_cast<unsigned char>(val[i]))) {
            return dt_err(xsink, val, len, invalid_date_format);
        }
        year = year * 10 + (val[i] - '0');
    }
    const char* p = val + 4;

    if (p == end || *p != '-') {
        return dt_err(xsink, val, len, invalid_date_format);
    }

    ++p;
    if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
        return dt_err(xsink, val, len, invalid_date_format);
    }
    int month = *p - '0';
    ++p;
    if (p < end && isdigit(static_cast<unsigned char>(*p))) {
        month = month * 10 + (*p - '0');
        ++p;
    }

    if (p == end || *p != '-') {
        return dt_err(xsink, val, len, invalid_date_format);
    }

    ++p;
    if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
        return dt_err(xsink, val, len, invalid_date_format);
    }
    int day = *p - '0';
    ++p;
    if (p < end && isdigit(static_cast<unsigned char>(*p))) {
        day = day * 10 + (*p - '0');
        ++p;
    }

    // according to the YAML draft timestamp spec, if no time zone
    // information is given, then the value is assumed to be in UTC
    // http://yaml.org/type/timestamp.html

    // if there is no time portion, return date in UTC
    if (p == end) {
        return yaml_return_date(DateTimeNode::makeAbsolute(0, year, month, day));
    }

    if (*p != ' ' && *p != 't' && *p != 'T') {
        return dt_err(xsink, val, len, "invalid date/time separator character");
    }

    ++p;
    if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
        return dt_err(xsink, val, len, truncated_date);
    }

    int hour = *p - '0';
    ++p;
    if (p < end && isdigit(static_cast<unsigned char>(*p))) {
        hour = hour * 10 + (*p - '0');
        ++p;
    }

    if (p == end) {
        return dt_err(xsink, val, len, truncated_date);
    }
    if (*p != ':') {
        return dt_err(xsink, val, len, "invalid hours/minutes separator character");
    }

    ++p;
    if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
        return dt_err(xsink, val, len, truncated_date);
    }

    int minute = *p - '0';
    ++p;
    if (p < end && isdigit(static_cast<unsigned char>(*p))) {
        minute = minute * 10 + (*p - '0');
        ++p;
    }

    if (p == end) {
        return dt_err(xsink, val, len, truncated_date);
    }
    if (*p != ':') {
        return dt_err(xsink, val, len, "invalid minutes/seconds separator character");
    }

    ++p;
    if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
        return dt_err(xsink, val, len, truncated_date);
    }

    int second = *p - '0';
    ++p;
    if (p < end && isdigit(static_cast<unsigned char>(*p))) {
        second = second * 10 + (*p - '0');
        ++p;
    }

    if (p == end) {
        return yaml_return_date(DateTimeNode::makeAbsolute(0, year, month, day, hour, minute, second));
    }

    int us = 0;
    if (*p == '.') {
        ++p;
        if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
            return dt_err(xsink, val, len, truncated_date);
        }

        // Qore stores microseconds. Consume extra digits without accumulating them.
        unsigned iteration = 0;
        int frac_len = 0;
        while (p < end && isdigit(static_cast<unsigned char>(*p))) {
            if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML timestamp parsing")) {
                return nullptr;
            }
            if (frac_len < 6) {
                us = us * 10 + (*p - '0');
                ++frac_len;
            }
            ++p;
        }
        while (frac_len < 6) {
            us *= 10;
            ++frac_len;
        }
    }

    if (p == end) {
        return yaml_return_date(DateTimeNode::makeAbsolute(0, year, month, day, hour, minute, second, us));
    }

    const AbstractQoreZoneInfo* zone = 0;

    // read timezone
    if (*p == ' ') {
        ++p;
        if (p == end) {
            return dt_err(xsink, val, len, truncated_date);
        }
    }
    if (*p == 'Z') {
        ++p;
    } else if (*p == '+' || *p == '-') {
        int mult = *p == '-' ? -1 : 1;

        ++p;
        if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
            return dt_err(xsink, val, len, truncated_date);
        }

        int utc_h = *p - '0';
        ++p;
        if (p < end && isdigit(static_cast<unsigned char>(*p))) {
            utc_h = utc_h * 10 + (*p - '0');
            ++p;
        }

        int offset = utc_h * 3600;

        if (p < end) {
            if (*p != ':') {
                return dt_err(xsink, val, len, "invalid time zone hours/minutes separator character");
            }

            ++p;
            if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
                return dt_err(xsink, val, len, truncated_date);
            }

            int utc_m = *p - '0';
            ++p;
            if (p < end && isdigit(static_cast<unsigned char>(*p))) {
                utc_m = utc_m * 10 + (*p - '0');
                ++p;
            }

            offset += utc_m * 60;

            if (p < end) {
                if (*p != ':') {
                    return dt_err(xsink, val, len, "invalid time zone hours/minutes separator character");
                }

                ++p;
                if (p == end || !isdigit(static_cast<unsigned char>(*p))) {
                    return dt_err(xsink, val, len, truncated_date);
                }

                int utc_s = *p - '0';
                ++p;
                if (p < end && isdigit(static_cast<unsigned char>(*p))) {
                    utc_s = utc_s * 10 + (*p - '0');
                    ++p;
                }

                offset += utc_s;
            }
        }

        zone = findCreateOffsetZone(offset * mult);
    } else {
        return dt_err(xsink, val, len, invalid_chars_after_time);
    }

    if (p != end) {
        return dt_err(xsink, val, len, invalid_chars_after_time);
    }

    return yaml_return_date(DateTimeNode::makeAbsolute(zone, year, month, day, hour, minute, second, us));
}

DateTimeNode* yaml_parse_duration(const char* val, size_t len, ExceptionSink* xsink) {
    if (memchr(val, '\0', len)) {
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException("INVALID-DATE", "cannot parse ISO 8601 duration string %s: embedded NUL byte",
            quoted.c_str());
        return nullptr;
    }
    ReferenceHolder<DateTimeNode> rv(new DateTimeNode(val, xsink), xsink);
    return *xsink ? nullptr : rv.release();
}

static QoreValue yaml_parse_int(const char* val, size_t len, ExceptionSink* xsink) {
    if (!len || memchr(val, '\0', len)) {
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse integer value %s", quoted.c_str());
        return QoreValue();
    }
    // YAML 1.2 hexadecimal (0x...) or octal (0o...)
    if (len >= 3 && val[0] == '0' && (val[1] == 'x' || val[1] == 'o')) {
        int base = val[1] == 'x' ? 16 : 8;
        for (size_t i = 2; i < len; ++i) {
            unsigned char c = static_cast<unsigned char>(val[i]);
            bool ok = base == 16 ? isxdigit(c) : (c >= '0' && c <= '7');
            if (!ok) {
                QoreString quoted(QCS_UTF8);
                DateTime::formatErrorInput(quoted, val, len);
                xsink->raiseException(QY_PARSE_ERR, "cannot parse integer value %s", quoted.c_str());
                return QoreValue();
            }
        }
        errno = 0;
        char* end = nullptr;
        unsigned long long v = strtoull(val + 2, &end, base);
        if (errno || end != val + len || v > static_cast<unsigned long long>(LLONG_MAX)) {
            QoreString quoted(QCS_UTF8);
            DateTime::formatErrorInput(quoted, val, len);
            xsink->raiseException(QY_PARSE_ERR, "integer value %s is out of range", quoted.c_str());
            return QoreValue();
        }
        return static_cast<int64>(v);
    }
    // Decimal: optional sign followed by one or more ASCII digits (no whitespace or trailing bytes)
    size_t start = (val[0] == '+' || val[0] == '-') ? 1 : 0;
    if (start == len) {
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse integer value %s", quoted.c_str());
        return QoreValue();
    }
    for (size_t i = start; i < len; ++i) {
        if (!isdigit(static_cast<unsigned char>(val[i]))) {
            QoreString quoted(QCS_UTF8);
            DateTime::formatErrorInput(quoted, val, len);
            xsink->raiseException(QY_PARSE_ERR, "cannot parse integer value %s", quoted.c_str());
            return QoreValue();
        }
    }
    errno = 0;
    char* end = nullptr;
    long long v = strtoll(val, &end, 10);
    if (errno == ERANGE || end != val + len) {
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "integer value %s is out of range", quoted.c_str());
        return QoreValue();
    }
    return static_cast<int64>(v);
}

static bool yaml_is_null_scalar(const char* val, size_t len) {
    return !len
        || (len == 1 && val[0] == '~')
        || (len == 4 && (!memcmp(val, "null", 4) || !memcmp(val, "Null", 4) || !memcmp(val, "NULL", 4)));
}

QoreValue yaml_parse_tagged_scalar(const char* val, size_t len, const char* tag, ExceptionSink* xsink) {
    if (!strcmp(tag, YAML_TIMESTAMP_TAG))
        return yaml_parse_absolute_date(val, len, xsink);
    if (!strcmp(tag, YAML_BINARY_TAG)) {
        if (len > static_cast<size_t>(INT_MAX)) {
            xsink->raiseException(QY_PARSE_ERR, "binary scalar length %zu exceeds maximum supported size", len);
            return QoreValue();
        }
        return parseBase64(val, static_cast<int>(len), xsink);
    }
    if (!strcmp(tag, YAML_STR_TAG))
        return new QoreStringNode(val, len, QCS_UTF8);
    if (!strcmp(tag, YAML_NULL_TAG)) {
        if (yaml_is_null_scalar(val, len)) {
            return QoreValue();
        }
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse null value %s", quoted.c_str());
        return QoreValue();
    }
    if (!strcmp(tag, YAML_BOOL_TAG)) {
        if (len == 4 && (!memcmp(val, "true", 4) || !memcmp(val, "True", 4) || !memcmp(val, "TRUE", 4))) {
            return true;
        }
        if (len == 5 && (!memcmp(val, "false", 5) || !memcmp(val, "False", 5) || !memcmp(val, "FALSE", 5))) {
            return false;
        }
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse boolean value %s", quoted.c_str());
        return QoreValue();
    }
    if (!strcmp(tag, YAML_INT_TAG)) {
        return yaml_parse_int(val, len, xsink);
    }
    if (!strcmp(tag, YAML_FLOAT_TAG)) {
        return yaml_parse_float(val, len, xsink);
    }
    if (!strcmp(tag, QORE_YAML_DURATION_TAG)) {
        // a duration tagged as such must be one that Qore reads
        ExceptionSink dsink;
        DateTimeNode* rv = yaml_parse_duration(val, len, &dsink);
        if (dsink) {
            // the description belongs to the exception, so it is used before the exception is cleared
            {
                QoreValue desc = dsink.getExceptionDesc();
                QoreStringValueHelper desc_str(desc);
                QoreString quoted(QCS_UTF8);
                DateTime::formatErrorInput(quoted, val, len);
                xsink->raiseException(QY_PARSE_ERR, "cannot parse duration value %s: %s",
                    quoted.c_str(), desc_str->c_str());
            }
            dsink.clear();
            return QoreValue();
        }
        return rv;
    }
    if (!strcmp(tag, QORE_YAML_NUMBER_TAG))
        return yaml_parse_number(val, len, xsink);
    if (!strcmp(tag, QORE_YAML_SQLNULL_TAG)) {
        if (yaml_is_null_scalar(val, len) || (len == 7 && !memcmp(val, "sqlnull", 7))) {
            return &Null;
        }
        QoreString quoted(QCS_UTF8);
        DateTime::formatErrorInput(quoted, val, len);
        xsink->raiseException(QY_PARSE_ERR, "cannot parse null value %s", quoted.c_str());
        return QoreValue();
    }

    QoreString quoted(QCS_UTF8);
    DateTime::formatErrorInput(quoted, tag, strlen(tag));
    xsink->raiseException(QY_PARSE_ERR, "don't know how to parse scalar tag %s", quoted.c_str());
    return QoreValue();
}

void yaml_format_finite_float(QoreString& out, double f) {
    assert(std::isfinite(f));
    // a value that round-trips with at most DBL_DIG significant digits is printed with that precision, as %g
    // drops trailing zeros; other values need more digits, and max_digits10 always suffices; the text is formatted
    // and read in the C locale, so its decimal point does not depend on the locale (qore#8421)
    for (int prec = std::numeric_limits<double>::digits10; prec <= std::numeric_limits<double>::max_digits10;
            ++prec) {
        out.clear();
        q_concat_float_g(out, f, prec);
        if (q_strtod(out.c_str()) == f) {
            break;
        }
    }
    // keep integral floats distinguishable from integers on parse, without adding a decimal point to an exponent
    if (!strpbrk(out.c_str(), ".eE")) {
        out.concat(".0");
    }
}

// returns true if val[0..len) consists of at least one character of the given class
static bool yaml_core_all(const char* val, size_t len, int (*is_class)(int), ExceptionSink* xsink) {
    unsigned iteration = 0;
    if (!len) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
            return false;
        }
        if (!is_class(static_cast<unsigned char>(val[i]))) {
            return false;
        }
    }
    return true;
}

static int yaml_core_is_octal(int c) {
    return c >= '0' && c <= '7';
}

// YAML 1.2 core schema float: [-+]? ( \. [0-9]+ | [0-9]+ ( \. [0-9]* )? ) ( [eE] [-+]? [0-9]+ )?
static bool yaml_core_is_float(const char* val, size_t len, ExceptionSink* xsink) {
    unsigned iteration = 0;
    const char* p = val;
    const char* end = val + len;
    if (p < end && (*p == '-' || *p == '+')) {
        ++p;
    }
    const char* digits = p;
    while (p < end && isdigit(static_cast<unsigned char>(*p))) {
        if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
            return false;
        }
        ++p;
    }
    bool mantissa = p > digits;
    if (p < end && *p == '.') {
        ++p;
        const char* frac = p;
        while (p < end && isdigit(static_cast<unsigned char>(*p))) {
            if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
                return false;
            }
            ++p;
        }
        mantissa = mantissa || p > frac;
    }
    if (!mantissa) {
        return false;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        if (p < end && (*p == '-' || *p == '+')) {
            ++p;
        }
        const char* exp = p;
        while (p < end && isdigit(static_cast<unsigned char>(*p))) {
            if (++iteration % 100 == 0 && qore_check_cancel(xsink, "YAML scalar parsing")) {
                return false;
            }
            ++p;
        }
        if (p == exp) {
            return false;
        }
    }
    return p == end;
}

enum class CoreScalarType { String, Null, True, False, Decimal, Octal, Hexadecimal, Infinity, NaN, Float };

// Classify the spelling before converting it. Emitters also need the type of keys too large to convert.
static CoreScalarType yaml_core_plain_type(const char* val, size_t len, ExceptionSink* xsink) {
    if (!len || !strcmp(val, "~") || !strcmp(val, "null") || !strcmp(val, "Null") || !strcmp(val, "NULL")) {
        return CoreScalarType::Null;
    }
    if (!strcmp(val, "true") || !strcmp(val, "True") || !strcmp(val, "TRUE")) {
        return CoreScalarType::True;
    }
    if (!strcmp(val, "false") || !strcmp(val, "False") || !strcmp(val, "FALSE")) {
        return CoreScalarType::False;
    }
    bool sign = *val == '-' || *val == '+';
    if (yaml_core_all(val + sign, len - sign, isdigit, xsink)) {
        return CoreScalarType::Decimal;
    }
    if (len > 2 && val[0] == '0' && (val[1] == 'o' || val[1] == 'x')) {
        bool octal = val[1] == 'o';
        if (yaml_core_all(val + 2, len - 2, octal ? yaml_core_is_octal : isxdigit, xsink)) {
            return octal ? CoreScalarType::Octal : CoreScalarType::Hexadecimal;
        }
    }
    const char* f = val + sign;
    if (len - sign == 4 && (!strcmp(f, ".inf") || !strcmp(f, ".Inf") || !strcmp(f, ".INF"))) {
        return CoreScalarType::Infinity;
    }
    if (!sign && (!strcmp(val, ".nan") || !strcmp(val, ".NaN") || !strcmp(val, ".NAN"))) {
        return CoreScalarType::NaN;
    }
    return !*xsink && yaml_core_is_float(val, len, xsink) ? CoreScalarType::Float : CoreScalarType::String;
}

// YAML 1.1 readers also resolve booleans, merge/value keys, timestamps and additional numeric spellings.
static bool yaml_legacy_key_needs_quotes(const char* key, ExceptionSink* xsink) {
    for (const char* word : {"y", "Y", "n", "N", "yes", "Yes", "YES", "no", "No", "NO",
            "on", "On", "ON", "off", "Off", "OFF", "<<", "="}) {
        if (!strcmp(key, word)) {
            return true;
        }
    }

    auto span = [xsink](const char* text, const char* chars) -> size_t {
        size_t n = 0;
        while (text[n] && strchr(chars, text[n])) {
            if (++n % 100 == 0 && qore_check_cancel(xsink, "YAML mapping key emission")) {
                break;
            }
        }
        return n;
    };
    const char* p = key;
    if (*p == '+' || *p == '-') {
        ++p;
    }
    if (*p == '0' && (p[1] == 'b' || p[1] == 'x')) {
        const char* digits = p[1] == 'b' ? "01_" : "0123456789abcdefABCDEF_";
        p += 2;
        return *p && !p[span(p, digits)];
    }
    const char* digits = "0123456789";
    const char* digits_sep = "0123456789_";
    bool whole = *p >= '0' && *p <= '9';
    if (!whole && !(*p == '.' && p[1] >= '0' && p[1] <= '9')) {
        return false;
    }
    p += span(p, digits_sep);
    if (*p == '-' && p - key == 4 && span(key, digits) == 4) {
        // A date or timestamp. Include the single-digit month, day, and hour used by YAML 1.1.
        ++p;
        size_t month = span(p, digits);
        if (!month || month > 2 || p[month] != '-') {
            return false;
        }
        p += month + 1;
        size_t day = span(p, digits);
        if (!day || day > 2) {
            return false;
        }
        p += day;
        if (!*p) {
            return true;
        }
        if (*p != 'T' && *p != 't' && *p != ' ' && *p != '\t') {
            return false;
        }
        ++p;
        // Quote time-like suffixes without interpreting their calendar or timezone values.
        return *p && !p[span(p, "0123456789:.+-Z \t")];
    }

    unsigned components = 0;
    while (*p == ':') {
        if (++components % 100 == 0 && qore_check_cancel(xsink, "YAML mapping key emission")) {
            return false;
        }
        ++p;
        size_t component = span(p, digits);
        if (!component || component > 2 || (component == 2 && *p > '5')) {
            return false;
        }
        p += component;
    }
    if (*p == '.') {
        ++p;
        p += span(p, digits_sep);
    }
    if (*p == 'e' || *p == 'E') {
        ++p;
        if (*p == '+' || *p == '-') {
            ++p;
        }
        size_t exponent = span(p, digits);
        if (!exponent) {
            return false;
        }
        p += exponent;
    }
    return !*p;
}

bool yaml_key_needs_quotes(const char* key, size_t len, ExceptionSink* xsink) {
    return yaml_core_plain_type(key, len, xsink) != CoreScalarType::String
        || (!*xsink && yaml_legacy_key_needs_quotes(key, xsink));
}

QoreValue yaml_parse_core_schema_scalar(const char* val, size_t len, yaml_scalar_style_t style,
                                        ExceptionSink* xsink) {
    // https://yaml.org/spec/1.2.2/#1032-tag-resolution: only plain scalars are resolved
    if (style != YAML_PLAIN_SCALAR_STYLE && style != YAML_ANY_SCALAR_STYLE) {
        return new QoreStringNode(val, len, QCS_UTF8);
    }
    CoreScalarType type = yaml_core_plain_type(val, len, xsink);
    if (*xsink) return QoreValue();
    switch (type) {
        case CoreScalarType::String:
            return new QoreStringNode(val, len, QCS_UTF8);
        case CoreScalarType::Null:
            return QoreValue();
        case CoreScalarType::True:
            return true;
        case CoreScalarType::False:
            return false;
        case CoreScalarType::Decimal: {
            errno = 0;
            char* end;
            long long v = strtoll(val, &end, 10);
            if (!errno && end == val + len) {
                return static_cast<int64>(v);
            }
            return new QoreNumberNode(val);
        }
        case CoreScalarType::Octal:
        case CoreScalarType::Hexadecimal: {
            errno = 0;
            char* end;
            unsigned long long v = strtoull(val + 2, &end, type == CoreScalarType::Octal ? 8 : 16);
            if (!errno && end == val + len && v <= static_cast<unsigned long long>(LLONG_MAX)) {
                return static_cast<int64>(v);
            }
            QoreString quoted(QCS_UTF8);
            DateTime::formatErrorInput(quoted, val, len);
            xsink->raiseException(QY_PARSE_ERR, "integer value %s is out of range", quoted.c_str());
            return QoreValue();
        }
        case CoreScalarType::Infinity:
            return *val == '-' ? -INFINITY : INFINITY;
        case CoreScalarType::NaN:
            return static_cast<double>(NAN);
        case CoreScalarType::Float:
            return q_strtod(val);
    }
    return QoreValue();
}

QoreValue yaml_parse_implicit_scalar(const char* val, size_t len, yaml_scalar_style_t style,
                                      bool favor_string, ExceptionSink* xsink) {
    // Double-quoted and block scalars always contain string data.
    if (favor_string || style == YAML_DOUBLE_QUOTED_SCALAR_STYLE
        || style == YAML_LITERAL_SCALAR_STYLE || style == YAML_FOLDED_SCALAR_STYLE) {
        return new QoreStringNode(val, len, QCS_UTF8);
    }

    // For single-quoted strings, check for dates and numbers
    if (style == YAML_SINGLE_QUOTED_SCALAR_STYLE) {
        if (yaml_check_absolute_date(len, val, true)) {
            return yaml_parse_absolute_date(val, len, xsink);
        }

        QoreValue n = yaml_try_parse_number(val, len, xsink, true);
        if (*xsink) return QoreValue();
        return n ? n : new QoreStringNode(val, len, QCS_UTF8);
    }

    // Plain scalars - full type inference
    // check for boolean values
    if (!strcmp(val, "true"))
        return true;
    if (!strcmp(val, "false"))
        return false;

    // check for null
    if (!strcmp(val, "null") || !strcmp(val, "~") || !len)
        return QoreValue();

    // check for sqlnull
    if (!strcmp(val, "sqlnull"))
        return &Null;

    // check for absolute date/time values
    if (yaml_check_absolute_date(len, val)) {
        return yaml_parse_absolute_date(val, len, xsink);
    }

    // check for relative date/time values (durations)
    if (DateTimeNode* d = yaml_resolve_duration(val, len, xsink)) {
        return d;
    }

    if (*xsink) return QoreValue();
    QoreValue n = yaml_try_parse_number(val, len, xsink);
    if (n) {
        return n;
    }

    if (*xsink) return QoreValue();
    return new QoreStringNode(val, len, QCS_UTF8);
}
