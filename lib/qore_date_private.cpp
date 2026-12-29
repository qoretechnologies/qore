/* -*- indent-tabs-mode: nil -*- */
/*
    qore_date_private.cpp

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
#include "qore/intern/qore_date_private.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <limits>
#include <string>
#include <sys/time.h>

const char *STATIC_UTC = "UTC";

const int qore_date_info::month_lengths[] = { 0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
const int qore_date_info::positive_months[] = { 0,  31,  59,  90,  120,  151,  181,  212,  243,  273,  304,  334,  365 };
const int qore_date_info::negative_months[] = { 0, -31, -61, -92, -122, -153, -184, -214, -245, -275, -306, -334, -365 };

struct date_s {
   const char *long_name;
   const char *abbr;
   const char *upper_long_name;
   const char *upper_abbr;
};

// month names (in English)
static const struct date_s months[] = {
   { "January", "Jan", "JANUARY", "JAN" },
   { "February", "Feb", "FEBRUARY", "FEB" },
   { "March", "Mar", "MARCH", "MAR" },
   { "April", "Apr", "APRIL", "APR" },
   { "May", "May", "MAY", "MAY" },
   { "June", "Jun", "JUNE", "JUN" },
   { "July", "Jul", "JULY", "JUL" },
   { "August", "Aug", "AUGUST", "AUG" },
   { "September", "Sep", "SEPTEMBER", "SEP" },
   { "October", "Oct", "OCTOBER", "OCT" },
   { "November", "Nov", "NOVEMBER", "NOV" },
   { "December", "Dec", "DECEMBER", "DEC" }
};

// day names (in English!) FIXME: add locale-awareness!
static const struct date_s days[] = {
   { "Sunday", "Sun", "SUNDAY", "SUN" },
   { "Monday", "Mon", "MONDAY", "MON" },
   { "Tuesday", "Tue", "TUESDAY", "TUE" },
   { "Wednesday", "Wed", "WEDNESDAY", "WED" },
   { "Thursday", "Thu", "THURSDAY", "THU" },
   { "Friday", "Fri", "FRIDAY", "FRI" },
   { "Saturday", "Sat", "SATURDAY", "SAT" }
};

static int ampm(int hour) {
    int i = hour % 12;
    return i ? i : 12;
}

static void concat_year(QoreString& str, int64 year) {
    int64 magnitude = year;
    if (magnitude < 0) {
        str.concat('-');
        magnitude = -magnitude;
    }
    str.sprintf(QLLDx(04), magnitude);
}

//! Returns true if the character is the UTC designator, which RFC 3339 section 5.6 allows in either case
static bool is_utc_designator(char c) {
    return c == 'Z' || c == 'z';
}

//! The most bytes of a date or duration string that an INVALID-DATE message quotes (qore#8401)
static constexpr size_t QORE_DATE_ERROR_INPUT_MAX = 64;
//! The most bytes of a date or duration string that are read for an INVALID-DATE message: those quoted, and the rest
//! of a character that the bound splits
static constexpr size_t QORE_DATE_ERROR_INPUT_READ = QORE_DATE_ERROR_INPUT_MAX + 3;

//! Appends a byte of the input to a quote in an error message: a printable ASCII character as it is (a quote or a
//! backslash escaped with a backslash), a control character, DEL or a byte that is not ASCII as \\xNN
static void append_date_error_byte(std::string& out, unsigned char c) {
    if (c == '\'' || c == '\\') {
        out += '\\';
        out += static_cast<char>(c);
    } else if (c < 0x20 || c >= 0x7f) {
        static constexpr char hex[] = "0123456789abcdef";
        out += "\\x";
        out += hex[c >> 4];
        out += hex[c & 0xf];
    } else {
        out += static_cast<char>(c);
    }
}

//! Returns the length of the well-formed UTF-8 character (RFC 3629) of more than one byte at the start of \a str,
//! which has \a avail bytes, or 0 if there is none there
static size_t date_error_utf8_char_len(const unsigned char* str, size_t avail) {
    unsigned char c = str[0];
    size_t k;
    // the range of the byte after the lead byte, which excludes overlong forms, surrogates and code points past
    // U+10FFFF
    unsigned char lo = 0x80, hi = 0xbf;
    if (c >= 0xc2 && c <= 0xdf) {
        k = 2;
    } else if (c >= 0xe0 && c <= 0xef) {
        k = 3;
        if (c == 0xe0) {
            lo = 0xa0;
        } else if (c == 0xed) {
            hi = 0x9f;
        }
    } else if (c >= 0xf0 && c <= 0xf4) {
        k = 4;
        if (c == 0xf0) {
            lo = 0x90;
        } else if (c == 0xf4) {
            hi = 0x8f;
        }
    } else {
        return 0;
    }
    if (k > avail || str[1] < lo || str[1] > hi) {
        return 0;
    }
    for (size_t i = 2; i < k; ++i) {
        if ((str[i] & 0xc0) != 0x80) {
            return 0;
        }
    }
    return k;
}

//! Returns the quote of a date or duration string for an INVALID-DATE message: the string in single quotes, or, if it
//! is longer than QORE_DATE_ERROR_INPUT_MAX bytes, its bytes up to the bound, without a character that the bound
//! would split, followed by "..." and the length of the string, so that the size of the message does not depend on
//! the size of the input (qore#8401)
/** A well-formed UTF-8 character is quoted as it is, and any other byte as append_date_error_byte() gives it, so
    that the message is valid UTF-8 whatever the encoding of the string (an ASCII-compatible encoding is parsed
    without conversion).

    @param str the string, of which at least the first min(\a len, QORE_DATE_ERROR_INPUT_READ) bytes are readable
    @param len the length of the string in bytes
*/
static std::string date_error_input(const char* str, size_t len) {
    const unsigned char* s = reinterpret_cast<const unsigned char*>(str);
    size_t limit = std::min(len, QORE_DATE_ERROR_INPUT_MAX);
    // the bytes that can be read to find a character that the bound splits
    size_t avail = std::min(len, QORE_DATE_ERROR_INPUT_READ);
    std::string out;
    out.reserve(limit * 4 + 40);
    out += '\'';
    size_t i = 0;
    while (i < limit) {
        size_t k = s[i] > 0x7f ? date_error_utf8_char_len(s + i, limit - i) : 0;
        if (k) {
            out.append(str + i, k);
            i += k;
            continue;
        }
        // a byte that starts a character that the bound splits ends the quote
        if (s[i] > 0x7f && limit < len && date_error_utf8_char_len(s + i, avail - i) > 0) {
            break;
        }
        append_date_error_byte(out, s[i]);
        ++i;
    }
    out += '\'';
    if (i < len) {
        out += "... (";
        out += std::to_string(len);
        out += " bytes)";
    }
    return out;
}

//! Returns the quote of a date or duration string for an INVALID-DATE message (see date_error_input(const char*,
//! size_t))
static std::string date_error_input(const char* str) {
    return date_error_input(str, strlen(str));
}

void DateTime::formatErrorInput(QoreString& out, const char* str, size_t len) {
    std::string quoted = date_error_input(str, len);
    out.concat(quoted.data(), quoted.size());
}

//! Returns the quote of one byte of a date or duration string for an INVALID-DATE message (see
//! append_date_error_byte()): a byte that is not ASCII, as part of a character, is escaped
static std::string date_error_char(char c) {
    std::string out(1, '\'');
    append_date_error_byte(out, static_cast<unsigned char>(c));
    out += '\'';
    return out;
}

//! Returns true if a zone designator starts at the position: the UTC designator, a UTC offset, \c UTC or \c GMT,
//! also after a space
static bool is_zone_start(const char* p) {
    if (*p == ' ') {
        ++p;
    }
    return is_utc_designator(*p) || *p == '+' || *p == '-' || !qore_ascii_strncasecmp(p, "UTC", 3) || !qore_ascii_strncasecmp(p, "GMT", 3);
}

//! Reads the UTC offset of a date/time string: "+" or "-" and the hours, optionally followed by the minutes and the
//! seconds, each with or without a ":" separator ("+02", "+02:00", "+0200", "-05:30:15")
/** @param str the whole string, for error messages
    @param p the position of the sign; on success, the position after the offset
    @param allow_seconds true if the offset can have seconds: after a time, as %Qore writes the offset of a zone
    whose offset is not a whole number of minutes ("-00:44:30"); not after a date without a time, where ISO 8601
    (section 4.2.5.1) and RFC 3339 (section 5.6) offsets have only hours and minutes, and a seconds part can only be a
    time that lost its separator ("2026-10-01+10:00:00" for "2026-10-01 10:00:00" with its space encoded as "+")
    @param offset the offset in seconds east of UTC
    @param xsink for an exception if the offset cannot be read; can be nullptr

    @return 0 if the offset was read, -1 if not
*/
static int read_utc_offset(const char* str, const char*& p, bool allow_seconds, int& offset, ExceptionSink* xsink) {
    int mult = *p == '-' ? -1 : 1;
    ++p;
    if (!qore_isdigit(*p)) {
        if (xsink) {
            if (*p) {
                xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered unknown char "
                    "%s when parsing the UTC offset", date_error_input(str).c_str(), date_error_char(*p).c_str());
            } else {
                xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered end of data "
                    "when parsing the UTC offset", date_error_input(str).c_str());
            }
        }
        return -1;
    }

    int utc_h = *p - '0';
    ++p;
    if (qore_isdigit(*p)) {
        utc_h = utc_h * 10 + (*p - '0');
        ++p;
    }
    offset = utc_h * 3600;

    // the minutes and then the seconds, each after an optional ':'
    static const int units[] = {60, 1};
    for (int i = 0; i < 2; ++i) {
        const char* q = p;
        if (*q == ':') {
            ++q;
        }
        if (!qore_isdigit(*q)) {
            if (q != p) {
                // a ':' without what it separates
                const char* what = i ? "seconds" : "minutes";
                if (xsink) {
                    if (*q) {
                        xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered "
                            "unknown char %s when parsing the UTC offset %s",
                            date_error_input(str).c_str(), date_error_char(*q).c_str(), what);
                    } else {
                        xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered end of "
                            "data when parsing the UTC offset %s", date_error_input(str).c_str(), what);
                    }
                }
                return -1;
            }
            break;
        }
        if (i && !allow_seconds) {
            if (xsink) {
                xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; a UTC offset after a date "
                    "without a time has only hours and minutes, as in ISO 8601 and RFC 3339; a seconds part there can "
                    "only be a time without its separator", date_error_input(str).c_str());
            }
            return -1;
        }
        int v = *q - '0';
        ++q;
        if (qore_isdigit(*q)) {
            v = v * 10 + (*q - '0');
            ++q;
        }
        offset += v * units[i];
        p = q;
    }

    offset *= mult;
    return 0;
}

//! Returns true if a weekday name abbreviation as Qore writes it ("Thu", in any case) starts at the position
static bool is_weekday_abbr(const char* p) {
    for (const auto& day : days) {
        if (!qore_ascii_strncasecmp(p, day.abbr, 3)) {
            return true;
        }
    }
    return false;
}

//! Reads what can follow a complete date or time in a date/time string, and refuses any other text
/** After a time, a weekday name abbreviation, as Qore writes a date (\c "Thu"); then a zone designator: the UTC
    designator \c Z (also \c z, RFC 3339 section 5.6), \c UTC, \c GMT or a UTC offset (with seconds only after a
    time; see read_utc_offset()), also after a space; then,
    after a zone designator, a zone name in parentheses, which is not read, as the designator gives the zone (Qore
    writes a date as <tt>2026-01-01 10:00:00.500000 Thu +01:00 (CET)</tt>); then white space.

    @param str the whole string, for error messages
    @param p the position after the date or the time
    @param after_time true if a time precedes, after which a weekday name and a UTC offset with seconds can be
    written
    @param zone the zone; set to UTC or to the zone of the UTC offset if one is given, otherwise left as it is
    @param xsink for an exception for any other text; can be nullptr

    @return 0 if the rest of the string was read, -1 if not
*/
static int read_date_suffix(const char* str, const char* p, bool after_time, const AbstractQoreZoneInfo*& zone,
        ExceptionSink* xsink) {
    // a weekday name, which is not checked against the date, as in the RFC 7231 formats
    if (after_time && *p == ' ' && is_weekday_abbr(p + 1) && !qore_isalpha(*(p + 4))) {
        p += 4;
    }

    // the zone designator
    bool have_zone = false;
    const char* q = p;
    if (*q == ' ') {
        ++q;
    }
    if (is_utc_designator(*q) && !qore_isalpha(*(q + 1))) {
        zone = nullptr;
        p = q + 1;
        have_zone = true;
    } else if ((!qore_ascii_strncasecmp(q, "UTC", 3) || !qore_ascii_strncasecmp(q, "GMT", 3)) && !qore_isalpha(*(q + 3))) {
        zone = nullptr;
        p = q + 3;
        have_zone = true;
    } else if (*q == '+' || *q == '-') {
        int offset = 0;
        if (read_utc_offset(str, q, after_time, offset, xsink)) {
            return -1;
        }
        zone = findCreateOffsetZone(offset);
        p = q;
        have_zone = true;
    }

    // a zone name after the zone designator, which gives the zone
    if (have_zone) {
        q = p;
        if (*q == ' ') {
            ++q;
        }
        if (*q == '(') {
            const char* e = strchr(q + 1, ')');
            if (e && e > q + 1) {
                p = e + 1;
            }
        }
    }

    // trailing white space
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        ++p;
    }
    if (*p) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered unknown char %s",
                date_error_input(str).c_str(), date_error_char(*p).c_str());
        }
        return -1;
    }
    return 0;
}

static int get_uint(const char *&p, int digits) {
    int rc = 0;
    for (int i = 0; i < digits; ++i) {
        if (*p < '0' || *p > '9')
            return -1;
        rc = (10 * rc) + ((*p) - '0');
        ++p;
    }
    return rc;
}

//! Returns true if the character is an ASCII digit; unlike isdigit(), it takes any char value
static bool is_ascii_digit(char c) {
    return c >= '0' && c <= '9';
}

//! the decimal fraction of a number: its digits after the decimal sign, and its sign (qore#6109)
struct QoreDecimalFraction {
    //! the digits after the decimal sign, or nullptr if the number has no decimal sign
    const char* digits = nullptr;
    //! the number of digits
    size_t len = 0;
    //! true if the number is negative
    bool negative = false;
    //! true if a digit is not zero; set only by get_duration_number(), for hasValue()
    bool nonzero = false;

    //! returns true if a digit is not zero
    DLLLOCAL bool hasValue() const {
        return nonzero;
    }
};

//! The number of characters that a scan of the ISO 8601 duration parser reads between two cancellation checks
/** A duration string can be of any length: a number can have any number of leading zeroes or fraction digits, and
    white space can follow the string, so each scan of the parser that is bounded only by the string counts the
    characters it reads in a local counter and checks for cancellation (qore_check_cancel()) each time it has read
    this many of them, as other native loops that are bounded only by their input do.  A run shorter than the
    interval makes no check, and the parser reads a bounded number of runs (its components are ordered).

    The parser checks only when it has an exception sink for the exception of the check; without one, the string is
    parsed to its end, as before.  A string shorter than the interval cannot reach a check in any scan, so the parser
    reads it with the code without checks (\a Checked false in the functions below), which is as fast as before; a
    longer string is read with the checks (\a Checked true), and gives the same result.
*/
static constexpr unsigned QORE_DURATION_CANCEL_INTERVAL = 100;

//! Counts a character read by a scan of the ISO 8601 duration parser in the scan's counter
/** @tparam Checked true to check for cancellation each QORE_DURATION_CANCEL_INTERVAL characters; false for no check

    @param count the scan's counter
    @param xsink the sink for the exception of a check; must not be nullptr if \a Checked is true

    @return true if the thread was cancelled, with the exception raised in the sink
*/
template <bool Checked>
static inline bool qore_duration_scan_step(unsigned& count, ExceptionSink* xsink) {
    if constexpr (Checked) {
        if (__builtin_expect(++count == QORE_DURATION_CANCEL_INTERVAL, 0)) {
            count = 0;
            assert(xsink);
            return qore_check_cancel(xsink, "ISO 8601 duration parsing");
        }
    } else {
        (void)count;
        (void)xsink;
    }
    return false;
}

//! Reads the number of an ISO 8601 duration component: an optional \c "-", digits, and an optional fraction after a
//! decimal sign, which is a full stop or a comma in ISO 8601
/** Reading stops at the first character that cannot be part of the number, so it never passes the terminating NUL.

    @param p the position of the number; on success, the position after it
    @param val the integer part, with the sign
    @param frac the fraction, with the same sign as the number; its digits are nullptr if there is no decimal sign
    @param err set to a description of the error if the number cannot be read; left nullptr if the thread was
    cancelled
    @param xsink for the exception of a cancellation check, if \a Checked is true

    @return 0 if the number was read, -1 if not, or if the thread was cancelled (with the exception raised)
*/
template <bool Checked>
static int get_duration_number(const char*& p, int& val, QoreDecimalFraction& frac, const char*& err,
        ExceptionSink* xsink) {
    bool negative = *p == '-';
    if (negative) {
        ++p;
    }

    if (!is_ascii_digit(*p)) {
        err = "expecting a number";
        return -1;
    }

    // leading zeroes can make a number in range arbitrarily long
    int64 rc = 0;
    unsigned count = 0;
    do {
        rc = (10 * rc) + ((*p) - '0');
        if (rc > std::numeric_limits<int>::max()) {
            err = "a number is too large";
            return -1;
        }
        ++p;
        if (qore_duration_scan_step<Checked>(count, xsink)) {
            return -1;
        }
    } while (is_ascii_digit(*p));

    frac = QoreDecimalFraction();
    if (*p == '.' || *p == ',') {
        ++p;
        if (!is_ascii_digit(*p)) {
            err = "a decimal sign is not followed by digits";
            return -1;
        }
        // the digits are kept as they are written, so that the fraction is exact (qore#6109)
        frac.digits = p;
        while (is_ascii_digit(*p)) {
            if (*p != '0') {
                frac.nonzero = true;
            }
            ++p;
            if (qore_duration_scan_step<Checked>(count, xsink)) {
                return -1;
            }
        }
        frac.len = p - frac.digits;
        frac.negative = negative;
    }

    val = negative ? -static_cast<int>(rc) : static_cast<int>(rc);
    return 0;
}

//! Adds a value to a duration field; returns -1 if the sum does not fit in the field
static int add_duration_value(int& field, int64 val) {
    int64 sum = static_cast<int64>(field) + val;
    if (sum > std::numeric_limits<int>::max() || sum < std::numeric_limits<int>::min()) {
        return -1;
    }
    field = static_cast<int>(sum);
    return 0;
}

//! Raises the exception for a duration string that cannot be read, if there is an exception sink; returns -1
static int duration_error(ExceptionSink* xsink, const char* str, const char* p, const char* what) {
    if (xsink) {
        if (*p) {
            xsink->raiseException("INVALID-DATE", "cannot parse ISO 8601 duration string %s at offset %d (char "
                "%s): %s", date_error_input(str).c_str(), static_cast<int>(p - str), date_error_char(*p).c_str(), what);
        } else {
            xsink->raiseException("INVALID-DATE", "cannot parse ISO 8601 duration string %s at the end of the "
                "string: %s", date_error_input(str).c_str(), what);
        }
    }
    return -1;
}

bool qore_date_info::isLeapYear(int64 year) {
   if (!(year % 100))
      return !(year % 400) ? true : false;
   return (year % 4) ? false : true;
}

int qore_date_info::getMonthIxFromAbbr(const char* abbr) {
   for (int i = 0; i < 12; ++i) {
      if (!qore_ascii_strcasecmp(months[i].abbr, abbr))
         return i;
   }
   // not found
   return -1;
}

void qore_absolute_time::set(double f, const AbstractQoreZoneInfo* n_zone) {
    // the whole seconds and the fraction; the fraction was taken from a float of the int of the value, which lost
    // precision above 2^24 seconds and was undefined above 2^31 (qore#6212)
    int64 n_epoch;
    int n_us;
    qore_split_float_seconds_saturated(f, n_epoch, n_us);
    set(n_zone, n_epoch, n_us);
}

void qore_absolute_time::set(const AbstractQoreZoneInfo* n_zone, const QoreValue v) {
   qore_type_t t = v.getType();
   if (t == NT_BOOLEAN) {
      zone = n_zone;
      epoch = v.getAsBool() ? 1 : 0;
      us = 0;
   } else if (t == NT_INT) {
      set(n_zone, v.getAsBigInt(), 0);
   } else if (t == NT_FLOAT) {
      set(v.getAsFloat(), n_zone);
   } else if (t == NT_STRING) {
      // a short string is not a node; the helper provides the string
      QoreStringValueHelper str(v);
      QoreAsciiCompatStringHelper text(**str);
      set(text.c_str(), n_zone);
   } else if (v.hasNode()) {
      const AbstractQoreNode* n = v.getInternalNode();
      switch (get_node_type(n)) {
         case NT_DATE: {
            const DateTimeNode* d = reinterpret_cast<const DateTimeNode*>(n);
            if (d->priv->relative) {
               int64 us = d->priv->d.rel.getRelativeMicroseconds();
               int64 s = us / 1000000;
               us -= s * 1000000;
               set(n_zone, s, us);
            }
            else
               set(d->priv->d.abs);
            break;
         }
         default: {
            double f = n ? n->getAsFloat() : 0.0;
            set(f, n_zone);
            break;
         }
      }
   }
}

// helper: skip whitespace
static inline void skip_ws(const char*& p) {
    while (*p == ' ' || *p == '\t') {
        ++p;
    }
}

// helper: parse a variable-width unsigned integer (1 or 2 digits)
static int get_uint_var(const char*& p) {
    if (!qore_isdigit(*p)) {
        return -1;
    }
    int rc = *p - '0';
    ++p;
    if (qore_isdigit(*p)) {
        rc = rc * 10 + (*p - '0');
        ++p;
    }
    return rc;
}

// Try to parse an RFC 7231 / RFC 2822 date string.
// Supports:
//   IMF-fixdate : Sun, 06 Nov 1994 08:49:37 GMT        (RFC 7231 preferred)
//   RFC 850     : Sunday, 06-Nov-94 08:49:37 GMT        (obsolete)
//   asctime     : Sun Nov  6 08:49:37 1994              (obsolete)
//   RFC 2822    : Mon, 06 Nov 1994 08:49:37 +0000       (email dates)
// Returns true if the string was recognized and parsed, false otherwise.
static bool try_parse_rfc7231(const char* str, qore_absolute_time& target, ExceptionSink* xsink) {
    const char* p = str;

    // RFC 7231 / RFC 2822 dates start with a day-of-week name (alpha chars)
    if (!qore_isalpha(*p)) {
        return false;
    }

    // Skip day-of-week name (we don't validate it — just skip past it)
    while (qore_isalpha(*p)) {
        ++p;
    }

    // Determine format: asctime has no comma after day-of-week
    bool is_asctime = (*p != ',');

    if (!is_asctime) {
        // Skip comma and whitespace: "Sun, " or "Sunday, "
        ++p;  // skip ','
        skip_ws(p);
    } else {
        // asctime: "Sun Nov  6 08:49:37 1994" — skip whitespace after day name
        skip_ws(p);
    }

    int day, month_ix, year, hour, minute, second;

    if (is_asctime) {
        // asctime format: Mon Nov  6 08:49:37 1994
        // Parse month abbreviation (3 chars)
        if (!qore_isalpha(*p)) {
            return false;
        }
        char mon_buf[4];
        for (int i = 0; i < 3; ++i) {
            if (!qore_isalpha(p[i])) {
                return false;
            }
            mon_buf[i] = p[i];
        }
        mon_buf[3] = '\0';
        p += 3;

        month_ix = qore_date_info::getMonthIxFromAbbr(mon_buf);
        if (month_ix < 0) {
            return false;
        }

        // Skip whitespace (may be 1 or 2 spaces for single-digit day)
        skip_ws(p);

        // Parse day (1 or 2 digits)
        day = get_uint_var(p);
        if (day < 1 || day > 31) {
            return false;
        }

        skip_ws(p);

        // Parse time: HH:MM:SS
        hour = get_uint(p, 2);
        if (hour < 0 || *p != ':') {
            return false;
        }
        ++p;
        minute = get_uint(p, 2);
        if (minute < 0 || *p != ':') {
            return false;
        }
        ++p;
        second = get_uint(p, 2);
        if (second < 0) {
            return false;
        }

        skip_ws(p);

        // Parse 4-digit year
        year = get_uint(p, 4);
        if (year < 0) {
            return false;
        }
    } else {
        // IMF-fixdate / RFC 850 / RFC 2822: day comes first
        // Parse day (1 or 2 digits)
        day = get_uint_var(p);
        if (day < 1 || day > 31) {
            return false;
        }

        // Separator: space or dash
        char sep = *p;
        if (sep != ' ' && sep != '-') {
            return false;
        }
        ++p;

        // Parse month abbreviation (3 chars)
        if (!qore_isalpha(*p)) {
            return false;
        }
        char mon_buf[4];
        for (int i = 0; i < 3; ++i) {
            if (!qore_isalpha(p[i])) {
                return false;
            }
            mon_buf[i] = p[i];
        }
        mon_buf[3] = '\0';
        p += 3;

        month_ix = qore_date_info::getMonthIxFromAbbr(mon_buf);
        if (month_ix < 0) {
            return false;
        }

        // Separator (same as before)
        if (*p != sep) {
            return false;
        }
        ++p;

        // Parse year: 4 digits (IMF-fixdate / RFC 2822) or 2 digits (RFC 850)
        if (!qore_isdigit(*p)) {
            return false;
        }
        year = get_uint(p, 2);
        if (year < 0) {
            return false;
        }
        if (qore_isdigit(*p)) {
            // 4-digit year: we already have the first 2 digits, read 2 more
            int low = get_uint(p, 2);
            if (low < 0) {
                return false;
            }
            year = year * 100 + low;
        } else {
            // 2-digit year (RFC 850): interpret per RFC 2822 §4.3
            // 00-49 → 2000-2049, 50-99 → 1950-1999
            year += (year < 50) ? 2000 : 1900;
        }

        skip_ws(p);

        // Parse time: HH:MM:SS
        hour = get_uint(p, 2);
        if (hour < 0 || *p != ':') {
            return false;
        }
        ++p;
        minute = get_uint(p, 2);
        if (minute < 0 || *p != ':') {
            return false;
        }
        ++p;
        second = get_uint(p, 2);
        if (second < 0) {
            return false;
        }

        skip_ws(p);
    }

    // Validate ranges
    int month = month_ix + 1;  // month_ix is 0-based
    if (month < 1 || month > 12 || day < 1 || hour > 23 || minute > 59 || second > 59) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "RFC 7231 date %s has invalid field values",
                date_error_input(str).c_str());
        }
        target.set((const AbstractQoreZoneInfo*)nullptr, 0, 0);
        return true;
    }
    if (day > qore_date_info::getLastDayOfMonth(month, year)) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "RFC 7231 date %s: day %d exceeds days in month %d/%d",
                date_error_input(str).c_str(), day, month, year);
        }
        target.set((const AbstractQoreZoneInfo*)nullptr, 0, 0);
        return true;
    }

    // Parse optional timezone: "GMT", "+HHMM", "-HHMM", or end of string
    int utc_offset = 0;
    if (*p && qore_ascii_strncasecmp(p, "GMT", 3) != 0 && qore_ascii_strncasecmp(p, "UTC", 3) != 0) {
        // Try RFC 2822 numeric offset: +HHMM or -HHMM
        if (*p == '+' || *p == '-') {
            int sign = (*p == '-') ? -1 : 1;
            ++p;
            int off_h = get_uint(p, 2);
            if (off_h < 0) {
                return false;
            }
            int off_m = get_uint(p, 2);
            if (off_m < 0) {
                off_m = 0;  // allow "+HH" without minutes
            }
            utc_offset = sign * (off_h * 3600 + off_m * 60);
        } else {
            // RFC 5322 section 4.3 (obs-zone): the North American zone names have their offsets ("EST" is
            // -0500); any other alphabetic zone, including the military single letters, SHOULD be considered
            // equivalent to -0000, and so to UTC
            static const struct {
                const char* name;
                int offset;
            } obs_zones[] = {
                {"EST", -5}, {"EDT", -4}, {"CST", -6}, {"CDT", -5},
                {"MST", -7}, {"MDT", -6}, {"PST", -8}, {"PDT", -7},
            };
            for (const auto& zone : obs_zones) {
                if (!qore_ascii_strncasecmp(p, zone.name, 3) && !qore_isalpha(p[3])) {
                    utc_offset = zone.offset * 3600;
                    break;
                }
            }
        }
    }

    // Compute UTC epoch seconds and adjust for offset
    int64 epoch_secs = qore_date_info::getEpochSeconds(year, month, day, hour, minute, second);
    // Subtract offset to convert to UTC (e.g., +0500 means local is ahead, so UTC = local - 5h)
    epoch_secs -= utc_offset;
    target.set((const AbstractQoreZoneInfo*)nullptr, epoch_secs, 0);
    return true;
}

void qore_absolute_time::set(const char* str, const AbstractQoreZoneInfo* n_zone, ExceptionSink* xsink) {
    // Try RFC 7231 / RFC 2822 format first (starts with alpha = day-of-week name)
    if (qore_isalpha(*str)) {
        if (try_parse_rfc7231(str, *this, xsink)) {
            return;
        }
        // Fall through to ISO-8601 parsing (will likely fail with a clear error)
    }

    size_t len = strlen(str);

    // we need at least YYYYMMDD
    if (len < 8) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "date %s is too short; need at least 8 digits for a date/time "
                "value (ex: YYYYMMDD)", date_error_input(str).c_str());
        }
        set(n_zone, 0, 0);
        return;
    }

    const char* p = str;

    bool signed_year = *p == '-' || *p == '+';
    bool negative_year = *p == '-';
    if (signed_year) {
        ++p;
    }
    const char* first_digit = p;
    int64 magnitude = 0;
    int64 limit = negative_year ? -static_cast<int64>(std::numeric_limits<int>::min())
        : std::numeric_limits<int>::max();
    bool overflow = false;
    size_t count = 0;
    while (*p >= '0' && *p <= '9') {
        if (!overflow) {
            int digit = *p - '0';
            if (magnitude > (limit - digit) / 10) {
                overflow = true;
            } else {
                magnitude = magnitude * 10 + digit;
            }
        }
        ++p;
        if (!(++count % 100) && xsink && qore_check_cancel(xsink, "parsing an extended calendar year")) {
            set(n_zone, 0, 0);
            return;
        }
    }
    // A separator after an unsigned basic YYYYMMDD[HHMMSS] can introduce the
    // time or its UTC offset. A longer separated year has a following -MM-DD.
    bool needs_sep = *p == '-' && (signed_year || count == 4
        || (p[1] && p[2] && p[3] == '-'));
    int year;
    if (count < 4 || (signed_year && !needs_sep) || (needs_sep && overflow)) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "date %s: invalid calendar year; expected at least four "
                "digits within %d to %d, with separators for signed or extended years", date_error_input(str).c_str(),
                std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
        }
        set(n_zone, 0, 0);
        return;
    }
    if (needs_sep) {
        year = static_cast<int>(negative_year ? -magnitude : magnitude);
        ++p;
    } else {
        // Preserve the existing unsigned YYYYMMDD basic form, including compact times.
        p = first_digit;
        year = get_uint(p, 4);
    }

    int month = get_uint(p, 2);
    if (month < 0) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "date %s: cannot parse month value; expecting 1 - 12 inclusive",
                date_error_input(str).c_str());
        }
        set(n_zone, year, 1, 1, 0, 0, 0, 0);
        return;
    }

    if (xsink && (month < 1 || month > 12)) {
        xsink->raiseException("INVALID-DATE", "date %s provides an invalid month value: %d; expecting 1 - 12 inclusive",
            date_error_input(str).c_str(), month);
        set(n_zone, year, month, 1, 0, 0, 0, 0);
        return;
    }

    if (needs_sep) {
        if (*p == '-') {
            ++p;
        } else {
            if (xsink) {
                if (*p) {
                    xsink->raiseException("INVALID-DATE", "cannot parse date string %s; encountered unknown char %s",
                        date_error_input(str).c_str(), date_error_char(*p).c_str());
                } else {
                    xsink->raiseException("INVALID-DATE", "cannot parse date string %s; encountered end of data "
                        "after month", date_error_input(str).c_str());
                }
            }

            set(n_zone, year, month, 1, 0, 0, 0, 0);
            return;
        }
    }

    int day = get_uint(p, 2);
    if (day < 0) {
        if (xsink) {
            xsink->raiseException("INVALID-DATE", "date %s: cannot parse day value", date_error_input(str).c_str());
        }
        set(n_zone, year, month, 1, 0, 0, 0, 0);
        return;
    }

    // check if day is valid
    if (xsink) {
        if (day < 1) {
            // check how many days in the given month
            int dom = qore_date_info::getLastDayOfMonth(month, year);
            xsink->raiseException("INVALID-DATE", "date %s provides an invalid day of the month: %d; " \
                "%04d-%02d has %d days", date_error_input(str).c_str(), day, year, month, dom);
            set(n_zone, year, month, day, 0, 0, 0, 0);
            return;
        } else if (day > 28) {
            // check how many days in the given month
            int dom = qore_date_info::getLastDayOfMonth(month, year);
            if (day > dom) {
                xsink->raiseException("INVALID-DATE", "date %s provides an invalid day of the month: %d; " \
                    "%04d-%02d has %d days", date_error_input(str).c_str(), day, year, month, dom);
                set(n_zone, year, month, day, 0, 0, 0, 0);
                return;
            }
        }
    }

    //printd(5, "set: date: %04d-%02d-%02d\n", year, month, day);

    // a time follows after a separator: the time designator "T" (which RFC 3339 section 5.6 also allows in lower
    // case), a space, or "-"; or directly in the basic format
    bool time_designator = *p == 't' || *p == 'T';
    const char* tp = p;
    if (*tp == ' ' || time_designator || *tp == '-') {
        ++tp;
    }
    if (!qore_isdigit(*tp) || !qore_isdigit(*(tp + 1))) {
        // a date without a time: it can be followed by a zone designator and white space, and by nothing else
        const AbstractQoreZoneInfo* zone = n_zone;
        if (read_date_suffix(str, p, false, zone, xsink)) {
            set(n_zone, year, month, day, 0, 0, 0, 0);
            return;
        }
        set(zone, year, month, day, 0, 0, 0, 0);
        return;
    }
    p = tp;

    int hour = get_uint(p, 2);
    assert(hour >= 0);
    if (xsink && hour > 23) {
        xsink->raiseException("INVALID-DATE", "date %s provides an invalid hour value: %d; expecting 0 - 23 inclusive",
            date_error_input(str).c_str(), hour);
        set(n_zone, year, month, day, hour, 0, 0, 0);
        return;
    }

    int minute = 0;
    int second = 0;
    // a fraction can only follow the seconds: a fraction of the minute or of the hour is not read
    bool have_seconds = false;
    // ISO 8601 reduced precision: a time of only the hour ("T10"), also with a zone designator ("T10Z",
    // "T10+02:00"), after the time designator
    if (!time_designator || (*p && !is_zone_start(p))) {
        needs_sep = false;
        if (*p == ':') {
            needs_sep = true;
            ++p;
        }

        minute = get_uint(p, 2);
        if (minute < 0) {
            if (xsink) {
                xsink->raiseException("INVALID-DATE", "date %s: cannot parse minute value; expecting 0 - 59 inclusive",
                    date_error_input(str).c_str());
            }
            set(n_zone, year, month, day, hour, 0, 0, 0);
            return;
        }

        if (xsink && minute > 59) {
            xsink->raiseException("INVALID-DATE", "date %s provides an invalid minute value: %d; expecting 0 - 59 "
                "inclusive", date_error_input(str).c_str(), minute);
            set(n_zone, year, month, day, hour, minute, 0, 0);
            return;
        }

        // the seconds, which ISO 8601 reduced precision allows to be left out in both the extended ("10:00Z",
        // "10:00+02:00") and the basic ("1000Z", "1000+0200") formats
        if (needs_sep ? *p == ':' : qore_isdigit(*p)) {
            if (needs_sep) {
                ++p;
            }
            second = get_uint(p, 2);
            if (second < 0) {
                if (xsink) {
                    xsink->raiseException("INVALID-DATE", "date %s: cannot parse second value; expecting 0 - 59 "
                        "inclusive", date_error_input(str).c_str());
                }
                set(n_zone, year, month, day, hour, minute, 0, 0);
                return;
            }
            if (xsink && second > 59) {
                xsink->raiseException("INVALID-DATE", "date %s provides an invalid second value: %d; expecting 0 - "
                    "59 inclusive", date_error_input(str).c_str(), second);
                set(n_zone, year, month, day, hour, minute, second, 0);
                return;
            }
            have_seconds = true;
        }
    }

    int us = 0;
    // the decimal sign of a fraction of a second, which is a comma or a full stop in ISO 8601
    if (have_seconds && (*p == '.' || *p == ',')) {
        ++p;
        if (!qore_isdigit(*p)) {
            if (xsink) {
                if (*p) {
                    xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered unknown "
                        "char %s when parsing microseconds",
                        date_error_input(str).c_str(), date_error_char(*p).c_str());
                } else {
                    xsink->raiseException("INVALID-DATE", "cannot parse date/time string %s; encountered end of "
                        "data after decimal point", date_error_input(str).c_str());
                }
            }
            set(n_zone, year, month, day, hour, minute, second, 0);
            return;
        }

        // read all digits
        int dlen = 0;
        while (qore_isdigit(*p)) {
            // ignore excess digits beyond microsecond resolution
            if (dlen < 6) {
                us *= 10;
                us += *p - '0';
            }
            ++dlen;
            ++p;
        }

        // adjust to microseconds
        while (dlen < 6) {
            us *= 10;
            ++dlen;
        }
    }

    // the time can be followed by a weekday name, a zone designator, a zone name and white space, and by nothing
    // else
    const AbstractQoreZoneInfo* zone = n_zone;
    if (read_date_suffix(str, p, true, zone, xsink)) {
        set(n_zone, year, month, day, hour, minute, second, us);
        return;
    }
    set(zone, year, month, day, hour, minute, second, us);
}

__int128 qore_absolute_time::getRelativeMicroseconds128() const {
    // find the difference between the current time and our time; in 128 bits, as the microseconds until a date far
    // in the future do not fit an int64 (qore#6103)
    int now_us;
    int64 now_seconds = q_epoch_us(now_us);
    // NOTE: we *must* cast "us" to int or we will get invalid results on macOS with clang++ 16 for example
    __int128 ds = (static_cast<__int128>(epoch) - now_seconds) * 1000000 + ((int)us - now_us);
    return ds < 0 ? 0 : ds;
}

void qore_absolute_time::getAsString(QoreString &str, bool yaml) const {
    qore_time_info i;
    get(i);

    // YAML timestamps only support UTC offsets with a resolution of one minute; if this value's offset has a
    // seconds component (only possible with historic LMT zone rules), then render the value in UTC instead, which
    // designates the same point in time with an offset that can be represented
    if (yaml && (i.utcoffset % SECS_PER_MINUTE)) {
        get(nullptr, i);
    }

    concat_year(str, i.year);
    str.sprintf("-%02d-%02d %02d:%02d:%02d.%06d", i.month, i.day, i.hour, i.minute, i.second, i.us);

    if (yaml) {
        // YAML timestamps take the UTC offset directly after the time with no day of week and no zone name,
        // otherwise the value cannot be parsed as a YAML timestamp
        str.concat(' ');
        concatOffset(i.utcoffset, str, false);
        return;
    }

    const char *wday = days[qore_date_info::getDayOfWeek(i.year, i.month, i.day)].abbr;
    str.sprintf(" %s ", wday);
    concatOffset(i.utcoffset, str, false);
    // only concat zone name if it exists and is not the same as the offset just output
    if (*i.zname && *i.zname != '+' && *i.zname != '-') {
        str.sprintf(" (%s)", i.zname);
    }
}

// the largest absolute value of a year that a carry of int days cannot take out of the range of an int: int days
// change the year by less than 5880000 (qore#6103)
static constexpr int64 QORE_DATE_SAFE_YEAR = std::numeric_limits<int>::max() - 6000000;

// the days from 1970-01-01 to the given date of the proleptic Gregorian calendar (H. Hinnant's days_from_civil())
static constexpr int64 qore_days_from_civil(int64 y, int64 m, int64 d) {
    y -= m <= 2;
    const int64 era = (y >= 0 ? y : y - 399) / 400;
    const int64 yoe = y - era * 400;
    const int64 doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const int64 doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

// the range of the epoch offset of an absolute date: from the start of year QORE_DATE_MIN_YEAR to the end of year
// QORE_DATE_MAX_YEAR, one year inside the range of an int on each side, so that the year of a date in the range fits
// an int in every time zone (qore#6103)
static_assert(QORE_DATE_MAX_EPOCH == qore_days_from_civil(QORE_DATE_MAX_YEAR, 12, 31) * SECS_PER_DAY
    + SECS_PER_DAY - 1, "QORE_DATE_MAX_EPOCH");
static_assert(QORE_DATE_MIN_EPOCH == qore_days_from_civil(QORE_DATE_MIN_YEAR, 1, 1) * SECS_PER_DAY,
    "QORE_DATE_MIN_EPOCH");
static_assert(QORE_DATE_WIDE_MAX_EPOCH == qore_days_from_civil(std::numeric_limits<int>::max(), 12, 31)
    * SECS_PER_DAY + SECS_PER_DAY - 1, "QORE_DATE_WIDE_MAX_EPOCH");
static_assert(QORE_DATE_WIDE_MIN_EPOCH == qore_days_from_civil(std::numeric_limits<int>::min(), 1, 1) * SECS_PER_DAY,
    "QORE_DATE_WIDE_MIN_EPOCH");
static_assert(qore_days_from_civil(1970, 1, 1) == 0 && qore_days_from_civil(2000, 3, 1) == 11017
    && qore_days_from_civil(1, 1, 1) == -719162, "qore_days_from_civil()");

// normalize_day() for a year and days of any size; a slow path of qore_absolute_time::addRelative()
static void normalize_day_wide(int64& year, int& month, int64& day) {
    // whole 400-year cycles of 146097 days first, so that the loops below take at most 400 years; whether a year is
    // a leap year depends only on the year modulo 400
    int64 cycles = day / 146097;
    year += cycles * 400;
    day -= cycles * 146097;
    // the year modulo 400 in a positive int, for getLastDayOfMonth()
    auto ly = [](int64 y) { return static_cast<int>((y % 400) + 2000); };
    if (day > 0) {
        int i;
        while (day > (i = qore_date_info::getLastDayOfMonth(month, ly(year)))) {
            day -= i;
            ++month;
            if (month == 13) {
                month = 1;
                ++year;
            }
        }
        return;
    }
    while (day < 1) {
        --month;
        if (!month) {
            month = 12;
            --year;
        }
        day += qore_date_info::getLastDayOfMonth(month, ly(year));
    }
}

int qore_absolute_time::saturate(bool positive) {
    epoch = positive ? QORE_DATE_MAX_EPOCH : QORE_DATE_MIN_EPOCH;
    us = 0;
    return QDO_ABSOLUTE;
}

int qore_absolute_time::setEpochMicroseconds(__int128 total_us) {
    __int128 n_epoch = total_us / 1000000;
    int n_us = static_cast<int>(total_us % 1000000);
    if (n_us < 0) {
        n_us += 1000000;
        --n_epoch;
    }
    if (__builtin_expect(n_epoch > QORE_DATE_MAX_EPOCH || n_epoch < QORE_DATE_MIN_EPOCH, 0)) {
        return saturate(n_epoch > 0);
    }
    epoch = static_cast<int64>(n_epoch);
    us = static_cast<unsigned>(n_us);
    return QDO_NONE;
}

int qore_absolute_time::addAbsolute(const qore_absolute_time& dt) {
    // the sum of the epoch offsets, in the current time zone, as before (qore#6103)
    zone = currentTZ();
    return setEpochMicroseconds((static_cast<__int128>(epoch) + dt.epoch) * 1000000 + us + dt.us);
}

int qore_absolute_time::unaryMinus() {
    // the negative of the epoch offset with its microseconds; the range of epoch offsets is not symmetric
    return setEpochMicroseconds(-(static_cast<__int128>(epoch) * 1000000 + us));
}

int qore_absolute_time::addSecondsTo(int64 secs, int n_us) {
    // in 128 bits, so that no sum can overflow
    __int128 total_us = static_cast<__int128>(us) + n_us;
    __int128 n_epoch = static_cast<__int128>(epoch) + secs + total_us / 1000000;
    int n_usecs = static_cast<int>(total_us % 1000000);
    if (n_usecs < 0) {
        n_usecs += 1000000;
        --n_epoch;
    }
    if (__builtin_expect(n_epoch > QORE_DATE_MAX_EPOCH || n_epoch < QORE_DATE_MIN_EPOCH, 0)) {
        return saturate(n_epoch > 0);
    }
    set(zone, static_cast<int64>(n_epoch), n_usecs);
    return QDO_NONE;
}

template <bool neg>
int qore_absolute_time::addRelative(const qore_relative_time& dt) {
    // the components are read with their sign for subtraction in 64 bits, so that negating the smallest int cannot
    // overflow (qore#6103)
    const int64 dyear = neg ? -static_cast<int64>(dt.year) : dt.year;
    const int64 dmonth = neg ? -static_cast<int64>(dt.month) : dt.month;
    const int64 dday = neg ? -static_cast<int64>(dt.day) : dt.day;
    const int64 dhour = neg ? -static_cast<int64>(dt.hour) : dt.hour;
    const int64 dminute = neg ? -static_cast<int64>(dt.minute) : dt.minute;
    const int64 dsecond = neg ? -static_cast<int64>(dt.second) : dt.second;
    const int64 dus = neg ? -static_cast<int64>(dt.us) : dt.us;

    int64 usecs;

    // break down date and do day, month, and year math
    if (dt.year || dt.month || dt.day) {
        // a date out of range (ex: localtime(9223372036854775807)) cannot be broken down: the epoch plus the UTC
        // offset could overflow
        if (__builtin_expect(epoch > QORE_DATE_MAX_EPOCH || epoch < QORE_DATE_MIN_EPOCH, 0)) {
            return saturate(epoch > 0);
        }
        // get the broken-down date values for the date in local time
        qore_simple_tm2 tm(epoch + AbstractQoreZoneInfo::getUTCOffset(zone, epoch), us);

#ifdef DEBUG
        // only needed by the debugging statement at the bottom
        //int64 oe=epoch;
#endif
        //printd(5, "absolute_time::operator+= this=%p %lld.%06d (%d) %04d-%02d-%02d %02d:%02d:%02d.%06d (+%dY %dM %dD %dh %dm %ds %dus)\n", this, epoch, us, zone ? zone->getUTCOffset(epoch) : 0, tm.year, tm.month, tm.day, tm.hour, tm.minute, tm.second, tm.us, dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second, dt.us);

        // add years, months, and days; the year and the month are added and the month is normalized in 64 bits, so
        // that the sums cannot overflow
        int64 year = static_cast<int64>(tm.year) + dyear;
        int64 month = static_cast<int64>(tm.month) + dmonth;
        if (month > 12 || month < 1) {
            --month;
            normalize_units2<int64, int64>(year, month, 12);
            ++month;
        }
        // tm.day is at most 31, so the sum cannot overflow
        int64 day = static_cast<int64>(tm.day) + dday;
        if (__builtin_expect(static_cast<uint64_t>(year + QORE_DATE_SAFE_YEAR)
                > static_cast<uint64_t>(2 * QORE_DATE_SAFE_YEAR)
                || static_cast<uint64_t>(day - std::numeric_limits<int>::min())
                    > static_cast<uint64_t>(std::numeric_limits<unsigned>::max()), 0)) {
            // slow path: a year near the limits of an int or a day sum that does not fit an int
            if (year > std::numeric_limits<int>::max() || year < std::numeric_limits<int>::min()) {
                return saturate(year > 0);
            }
            tm.year = static_cast<int>(year);
            tm.month = static_cast<int>(month);
            // normalize to the end of the month
            normalize_dm(tm.year, tm.month, tm.day);
            year = tm.year;
            day = static_cast<int64>(tm.day) + dday;
            // normalize to the correct day, month, and year
            normalize_day_wide(year, tm.month, day);
            if (year > std::numeric_limits<int>::max() || year < std::numeric_limits<int>::min()) {
                return saturate(year > 0);
            }
            tm.year = static_cast<int>(year);
            tm.day = static_cast<int>(day);
        } else {
            tm.year = static_cast<int>(year);
            tm.month = static_cast<int>(month);
            // normalize to the end of the month
            normalize_dm(tm.year, tm.month, tm.day);

            // the day can only have been reduced to the end of the month, so the sum still fits
            tm.day += static_cast<int>(dday);
            // normalize to the correct day, month, and year
            normalize_day(tm.year, tm.month, tm.day);
        }

        // the same local time on the target day, converted to an instant as by date construction, so that a local
        // time that exists keeps its time of day, and one in a gap or an overlap of a transition is resolved as
        // documented (date_local_time_conversion); the time components are then added in elapsed time (qore#8184)
        epoch = qore_date_info::getEpochSeconds(tm.year, tm.month, tm.day, tm.hour, tm.minute, tm.second);
        setLocalIntern(tm.us);

        usecs = us;
    } else {
        usecs = us;
    }

    // get resulting microseconds (in 64 bits: the microseconds of a relative date can be any int)
    usecs += dus;

    // add time component; the offset fits in 64 bits, as the components are ints, but the epoch can be any int64
    const int64 delta = SECS_PER_HOUR * dhour + SECS_PER_MINUTE * dminute + dsecond;
    if (__builtin_expect(__builtin_add_overflow(epoch, delta, &epoch), 0)) {
        // the sum overflows in the direction of the offset
        return saturate(delta > 0);
    }

    // normalize epoch and microseconds
    if (usecs <= -1000000 || usecs >= 1000000) {
        int64 units = usecs / 1000000;
        if (__builtin_expect(__builtin_add_overflow(epoch, units, &epoch), 0)) {
            return saturate(units > 0);
        }
        usecs -= units * 1000000;
    }
    // the result must be a date whose year is in range
    if (__builtin_expect(epoch > QORE_DATE_MAX_EPOCH || epoch < QORE_DATE_MIN_EPOCH, 0)) {
        return saturate(epoch > 0);
    }
    if (usecs < 0) {
        usecs += 1000000;
        if (__builtin_expect(--epoch < QORE_DATE_MIN_EPOCH, 0)) {
            return saturate(false);
        }
    }
    us = static_cast<unsigned>(usecs);

    //printd(5, "absolute_time::operator+= new epoch=%lld.%06d (diff=%lld)\n", epoch, tm.us, epoch - oe);
    return QDO_NONE;
}

template int qore_absolute_time::addRelative<false>(const qore_relative_time& dt);
template int qore_absolute_time::addRelative<true>(const qore_relative_time& dt);

// sets a component of a relative date from a 64-bit value: saturates it if it does not fit and records the first
// component that does not fit in code
static void qore_rel_set_component(int& field, int64 v, int which, int& code) {
    if (__builtin_expect(v > std::numeric_limits<int>::max(), 0)) {
        field = std::numeric_limits<int>::max();
    } else if (__builtin_expect(v < std::numeric_limits<int>::min(), 0)) {
        field = std::numeric_limits<int>::min();
    } else {
        field = static_cast<int>(v);
        return;
    }
    if (code == QDO_NONE) {
        code = which;
    }
}

// as normalize_units() for 64-bit values; a carry that does not fit saturates the bigger unit
static void qore_rel_normalize_wide(int64& bigger, int64& smaller, int64 ratio) {
    if (smaller <= -ratio || smaller >= ratio) {
        int64 units = smaller / ratio;
        smaller -= units * ratio;
        if (__builtin_add_overflow(bigger, units, &bigger)) {
            bigger = units > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
        }
    }
    if (bigger > 0) {
        if (smaller < 0) {
            smaller += ratio;
            --bigger;
        }
    } else if (bigger < 0 && smaller > 0) {
        smaller -= ratio;
        ++bigger;
    }
}

// the steps of normalize() for the hours and the smaller units, in 64 bits
static void qore_rel_normalize_time_wide(int64& n_hour, int64& n_minute, int64& n_second, int64& n_us) {
    qore_rel_normalize_wide(n_second, n_us, 1000000);
    qore_rel_normalize_wide(n_minute, n_second, 60);
    qore_rel_normalize_wide(n_hour, n_minute, 60);

    // align the signs of the hours and the smaller units, as normalize() does; the smaller units are now less than
    // one hour
    int64 time_us = n_minute * MICROSECS_PER_MINUTE + n_second * MICROSECS_PER_SEC + n_us;
    if (n_hour < 0 && time_us > 0) {
        ++n_hour;
        time_us -= MICROSECS_PER_HOUR;
    } else if (n_hour > 0 && time_us < 0) {
        --n_hour;
        time_us += MICROSECS_PER_HOUR;
    }
    n_minute = time_us / MICROSECS_PER_MINUTE;
    time_us %= MICROSECS_PER_MINUTE;
    n_second = time_us / MICROSECS_PER_SEC;
    n_us = time_us % MICROSECS_PER_SEC;
}

// the components of a relative date normalized for a comparison, as normalize() and then normalize(true) normalize
// them, in 64 bits
static void qore_rel_compare_key(const qore_simple_tm& t, int64* k) {
    int64 y = t.year, mo = t.month, d = t.day, h = t.hour, mi = t.minute, s = t.second, u = t.us;
    // normalize()
    qore_rel_normalize_time_wide(h, mi, s, u);
    qore_rel_normalize_wide(y, mo, 12);
    // normalize(true)
    qore_rel_normalize_time_wide(h, mi, s, u);
    qore_rel_normalize_wide(d, h, 24);
    qore_rel_normalize_wide(y, d, 365);
    qore_rel_normalize_wide(mo, d, 31);
    qore_rel_normalize_wide(y, mo, 12);
    k[0] = y;
    k[1] = mo;
    k[2] = d;
    k[3] = h;
    k[4] = mi;
    k[5] = s;
    k[6] = u;
}

int qore_relative_time::compare(const qore_relative_time& rt) const {
    int64 l[7], r[7];
    qore_rel_compare_key(*this, l);
    qore_rel_compare_key(rt, r);
    for (int i = 0; i < 7; ++i) {
        if (l[i] != r[i]) {
            return l[i] > r[i] ? 1 : -1;
        }
    }
    return 0;
}

int qore_relative_time::setWide(int64 n_year, int64 n_month, int64 n_day, int64 n_hour, int64 n_minute,
        int64 n_second, int64 n_us) {
    // the steps of normalize() in 64 bits
    qore_rel_normalize_time_wide(n_hour, n_minute, n_second, n_us);
    qore_rel_normalize_wide(n_year, n_month, 12);

    int code = QDO_NONE;
    qore_rel_set_component(year, n_year, QDO_YEARS, code);
    qore_rel_set_component(month, n_month, QDO_MONTHS, code);
    qore_rel_set_component(day, n_day, QDO_DAYS, code);
    qore_rel_set_component(hour, n_hour, QDO_HOURS, code);
    // the smaller units are normalized, so they fit
    minute = static_cast<int>(n_minute);
    second = static_cast<int>(n_second);
    us = static_cast<int>(n_us);
    return code;
}

int qore_relative_time::addWide(const qore_relative_time& dt, bool neg) {
    const int64 sign = neg ? -1 : 1;
    return setWide(year + sign * dt.year, month + sign * dt.month, day + sign * dt.day, hour + sign * dt.hour,
        minute + sign * dt.minute, second + sign * dt.second, us + sign * dt.us);
}

int qore_relative_time::add(const qore_relative_time& dt) {
    // every component is checked: the minutes, seconds and microseconds of a value that is not normalized (such as
    // the literal PT140S) can have any int value (qore#6103); each check is a branch, which is cheaper than combining
    // the overflow flags, and the components are only changed once all sums fit
    int y, mo, d, h, mi, s, u;
    if (__builtin_expect(__builtin_add_overflow(year, dt.year, &y), 0)
            || __builtin_expect(__builtin_add_overflow(month, dt.month, &mo), 0)
            || __builtin_expect(__builtin_add_overflow(day, dt.day, &d), 0)
            || __builtin_expect(__builtin_add_overflow(hour, dt.hour, &h), 0)
            || __builtin_expect(__builtin_add_overflow(minute, dt.minute, &mi), 0)
            || __builtin_expect(__builtin_add_overflow(second, dt.second, &s), 0)
            || __builtin_expect(__builtin_add_overflow(us, dt.us, &u), 0)) {
        return addWide(dt, false);
    }
    year = y;
    month = mo;
    day = d;
    hour = h;
    minute = mi;
    second = s;
    us = u;

    return normalizeChecked();
}

int qore_relative_time::subtract(const qore_relative_time& dt) {
    int y, mo, d, h, mi, s, u;
    if (__builtin_expect(__builtin_sub_overflow(year, dt.year, &y), 0)
            || __builtin_expect(__builtin_sub_overflow(month, dt.month, &mo), 0)
            || __builtin_expect(__builtin_sub_overflow(day, dt.day, &d), 0)
            || __builtin_expect(__builtin_sub_overflow(hour, dt.hour, &h), 0)
            || __builtin_expect(__builtin_sub_overflow(minute, dt.minute, &mi), 0)
            || __builtin_expect(__builtin_sub_overflow(second, dt.second, &s), 0)
            || __builtin_expect(__builtin_sub_overflow(us, dt.us, &u), 0)) {
        return addWide(dt, true);
    }
    year = y;
    month = mo;
    day = d;
    hour = h;
    minute = mi;
    second = s;
    us = u;

    return normalizeChecked();
}

int qore_relative_time::subtract(const qore_absolute_time& dt) {
    // an absolute date can hold any epoch offset (ex: localtime(int)), so the difference is checked
    int64 s;
    if (__builtin_expect(__builtin_sub_overflow(static_cast<int64>(second), dt.epoch, &s), 0)) {
        s = dt.epoch > 0 ? std::numeric_limits<int64>::min() : std::numeric_limits<int64>::max();
    }
    return setWide(year, month, day, hour, minute, s, static_cast<int64>(us) - static_cast<int64>(dt.us));
}

int qore_relative_time::unaryMinusSaturated() {
    int code = QDO_NONE;
    qore_rel_set_component(year, -static_cast<int64>(year), QDO_YEARS, code);
    qore_rel_set_component(month, -static_cast<int64>(month), QDO_MONTHS, code);
    qore_rel_set_component(day, -static_cast<int64>(day), QDO_DAYS, code);
    qore_rel_set_component(hour, -static_cast<int64>(hour), QDO_HOURS, code);
    qore_rel_set_component(minute, -static_cast<int64>(minute), QDO_MINUTES, code);
    qore_rel_set_component(second, -static_cast<int64>(second), QDO_SECONDS, code);
    qore_rel_set_component(us, -static_cast<int64>(us), QDO_MICROSECONDS, code);
    return code;
}

int qore_relative_time::addSecondsTo(double secs) {
    int64 whole;
    int n_us;
    int code = qore_split_float_seconds(secs, whole, n_us);
    if (__builtin_expect(code != QDO_NONE, 0)) {
        if (code == QDO_HOURS) {
            hour = secs > 0 ? std::numeric_limits<int>::max() : std::numeric_limits<int>::min();
        }
        return code;
    }
    return addSecondsTo(whole, n_us);
}

// the length of a year and of a month for the fraction of a duration component: a year is 365 days and a month 30
// days, as in the ISO 8601 duration parser
#define QORE_DURATION_YEAR_US (365 * MICROSECS_PER_AVG_DAY)
#define QORE_DURATION_MONTH_US (30 * MICROSECS_PER_AVG_DAY)

//! splits the fraction of a duration component into days, hours, minutes, seconds and microseconds (qore#6109)
/** The ISO 8601 duration parser (setIso8601()) and the multiplication of a relative date by a float (multiply())
    use this function, so that they give the same components for the same decimal fraction.

    @param unit_us the length of the component in microseconds (a year is 365 days, a month 30 days, a day 24 hours)
    @param frac the decimal fraction
    @param parts the days, hours, minutes, seconds and microseconds of the fraction, with its sign
    @param xsink for the exception of a cancellation check of the ISO 8601 duration parser, which can give a
    fraction of any length, if \a Checked is true (multiply() gives a bounded fraction and makes no check)

    @return 0 for success, -1 if the thread was cancelled (with the exception raised)

    The fraction is computed exactly from all its decimal digits and truncated to microseconds, as date(float)
    truncates a fraction of a microsecond: the digits are taken from the last to the first with
    I = (digit * unit_us + I) / 10, which gives floor(unit_us * 0.d1...dn), as floor((n + f) / 10) = floor(n / 10)
    for an integer n and 0 <= f < 1; I stays below unit_us * 10 / 9, so no step can overflow.
*/
template <bool Checked>
static int qore_duration_fraction(int64 unit_us, const QoreDecimalFraction& frac, int64* parts,
        ExceptionSink* xsink) {
    int64 us = 0;
    unsigned count = 0;
    for (size_t i = frac.len; i > 0; --i) {
        us = ((frac.digits[i - 1] - '0') * unit_us + us) / 10;
        if (qore_duration_scan_step<Checked>(count, xsink)) {
            return -1;
        }
    }
    if (frac.negative) {
        us = -us;
    }
    parts[0] = us / MICROSECS_PER_AVG_DAY;
    us %= MICROSECS_PER_AVG_DAY;
    parts[1] = us / MICROSECS_PER_HOUR;
    us %= MICROSECS_PER_HOUR;
    parts[2] = us / MICROSECS_PER_MINUTE;
    us %= MICROSECS_PER_MINUTE;
    parts[3] = us / MICROSECS_PER_SEC;
    parts[4] = us % MICROSECS_PER_SEC;
    return 0;
}

//! adds the fraction of a duration component to a relative date
/** @return 0 for success, -1 if a component does not fit, -2 if the thread was cancelled (with the exception raised)
*/
template <bool Checked>
static int add_duration_fraction(qore_relative_time& r, int64 unit_us, const QoreDecimalFraction& frac,
        ExceptionSink* xsink) {
    int64 parts[5];
    if (qore_duration_fraction<Checked>(unit_us, frac, parts, xsink)) {
        return -2;
    }
    if (add_duration_value(r.day, parts[0]) || add_duration_value(r.hour, parts[1])
            || add_duration_value(r.minute, parts[2]) || add_duration_value(r.second, parts[3])
            || add_duration_value(r.us, parts[4])) {
        return -1;
    }
    return 0;
}

// the index of each component of a relative date in the arrays of multiply()
enum { QRM_YEAR, QRM_MONTH, QRM_DAY, QRM_HOUR, QRM_MINUTE, QRM_SECOND, QRM_US, QRM_COUNT };

// adds v to acc, saturating at the limits of int64 (a saturated component is out of the range of a relative date)
static void qore_rel_acc_add(int64& acc, int64 v) {
    if (__builtin_add_overflow(acc, v, &acc)) {
        acc = v > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
    }
}

int qore_relative_time::multiply(int64 factor) {
    const int comp[QRM_COUNT] = {year, month, day, hour, minute, second, us};
    int64 acc[QRM_COUNT];
    for (int i = 0; i < QRM_COUNT; ++i) {
        if (__builtin_expect(__builtin_mul_overflow(static_cast<int64>(comp[i]), factor, &acc[i]), 0)) {
            // a product that does not fit 64 bits is out of the range of a relative date
            acc[i] = (comp[i] < 0) != (factor < 0) ? std::numeric_limits<int64>::min()
                : std::numeric_limits<int64>::max();
        }
    }
    return setWide(acc[QRM_YEAR], acc[QRM_MONTH], acc[QRM_DAY], acc[QRM_HOUR], acc[QRM_MINUTE], acc[QRM_SECOND],
        acc[QRM_US]);
}

int qore_relative_time::multiply(double factor) {
    if (__builtin_expect(!std::isfinite(factor), 0)) {
        return QDO_NOT_FINITE;
    }
    // the length of each component for its fraction, as in the ISO 8601 duration parser; a fraction of a
    // microsecond is dropped, as the parser drops it
    static constexpr int64 unit_us[QRM_COUNT] = {QORE_DURATION_YEAR_US, QORE_DURATION_MONTH_US,
        MICROSECS_PER_AVG_DAY, MICROSECS_PER_HOUR, MICROSECS_PER_MINUTE, MICROSECS_PER_SEC, 0};
    const int comp[QRM_COUNT] = {year, month, day, hour, minute, second, us};
    int64 acc[QRM_COUNT] = {0, 0, 0, 0, 0, 0, 0};
    for (int i = 0; i < QRM_COUNT; ++i) {
        if (!comp[i]) {
            continue;
        }
        double p = static_cast<double>(comp[i]) * factor;
        // the product must fit an int64 before it is converted; one that does not is out of the range of a relative
        // date
        if (__builtin_expect(!(p < 9223372036854775808.0 && p >= -9223372036854775808.0), 0)) {
            acc[i] = p > 0 ? std::numeric_limits<int64>::max() : std::numeric_limits<int64>::min();
            continue;
        }
        int64 whole = static_cast<int64>(p);
        qore_rel_acc_add(acc[i], whole);
        // the fraction is carried to the smaller units as the ISO 8601 duration parser carries the fraction of the
        // product written in decimal (ex: months(1) * 1.5 and date("P1.5M") are both 1 month 15 days)
        if (unit_us[i] && static_cast<double>(whole) != p) {
            // the shortest decimal that gives the product, whose digits after the decimal point are its fraction
            char buf[400];
            std::to_chars_result tc = std::to_chars(buf, buf + sizeof(buf), p, std::chars_format::fixed);
            const char* dot = tc.ec == std::errc() ? static_cast<const char*>(memchr(buf, '.', tc.ptr - buf))
                : nullptr;
            if (dot) {
                QoreDecimalFraction frac;
                frac.digits = dot + 1;
                frac.len = tc.ptr - frac.digits;
                frac.negative = p < 0;
                int64 parts[5];
                qore_duration_fraction<false>(unit_us[i], frac, parts, nullptr);
                for (int j = 0; j < 5; ++j) {
                    qore_rel_acc_add(acc[QRM_DAY + j], parts[j]);
                }
            }
        }
    }
    return setWide(acc[QRM_YEAR], acc[QRM_MONTH], acc[QRM_DAY], acc[QRM_HOUR], acc[QRM_MINUTE], acc[QRM_SECOND],
        acc[QRM_US]);
}

int qore_date_private::raiseOverflow(int code, const char* op, ExceptionSink* xsink) {
    assert(code != QDO_NONE);
    if (!xsink) {
        return -1;
    }
    static const char* units[] = {nullptr, "years", "months", "days", "hours", "minutes", "seconds",
        "microseconds"};
    if (code == QDO_ABSOLUTE) {
        xsink->raiseException("INVALID-DATE", "%s overflow: the result is outside the range of an absolute date "
            "(years %d to %d)", op, QORE_DATE_MIN_YEAR, QORE_DATE_MAX_YEAR);
    } else if (code == QDO_DURATION) {
        xsink->raiseException("INVALID-DATE", "%s: the duration does not fit a signed 64-bit integer in the unit "
            "requested", op);
    } else if (code == QDO_NOT_FINITE) {
        xsink->raiseException("INVALID-DATE", "%s: a floating-point value that is not a finite number (NaN or "
            "infinity) cannot give a date", op);
    } else {
        assert(code >= QDO_YEARS && code <= QDO_MICROSECONDS);
        xsink->raiseException("INVALID-DATE", "%s overflow: the result has more %s than a relative date can hold "
            "(%d to %d)", op, units[code], std::numeric_limits<int>::min(), std::numeric_limits<int>::max());
    }
    return -1;
}

// truncation and rounding of date/time values to a unit (qore#2947)

//! an instant or a local time in microseconds from the epoch; 128 bits hold every date in microseconds
typedef __int128 qore_date_us_t;

//! returns the length of a unit of a fixed length (QDU_HOUR or smaller) in microseconds
static int64 qore_date_unit_length(qore_date_unit_e unit) {
    switch (unit) {
        case QDU_MICROSECOND: return 1;
        case QDU_MILLISECOND: return 1000;
        case QDU_SECOND: return MICROSECS_PER_SEC;
        case QDU_MINUTE: return MICROSECS_PER_MINUTE;
        case QDU_HOUR: return MICROSECS_PER_HOUR;
        default: break;
    }
    assert(false);
    return 1;
}

//! returns the floor of a / b for b > 0
static qore_date_us_t qore_date_floor_div(qore_date_us_t a, int64 b) {
    assert(b > 0);
    qore_date_us_t q = a / b;
    if (a % b < 0) {
        --q;
    }
    return q;
}

//! returns the UTC offset in seconds of the zone at the instant
static int qore_date_us_offset(const AbstractQoreZoneInfo* zone, qore_date_us_t t) {
    return AbstractQoreZoneInfo::getUTCOffset(zone,
        qore_date_saturate_int64(qore_date_floor_div(t, MICROSECS_PER_SEC)));
}

//! returns the local time of the instant in the zone
static qore_date_us_t qore_date_us_local(const AbstractQoreZoneInfo* zone, qore_date_us_t t) {
    return t + static_cast<qore_date_us_t>(qore_date_us_offset(zone, t)) * MICROSECS_PER_SEC;
}

//! returns the local time of the start of the unit that holds the local time
static qore_date_us_t qore_date_unit_start(qore_date_us_t local, qore_date_unit_e unit) {
    switch (unit) {
        case QDU_DAY:
            return qore_date_floor_div(local, MICROSECS_PER_AVG_DAY) * MICROSECS_PER_AVG_DAY;

        case QDU_WEEK: {
            qore_date_us_t days = qore_date_floor_div(local, MICROSECS_PER_AVG_DAY);
            // 1970-01-01 was a Thursday: the days since the last Monday are (days + 3) mod 7
            int since_monday = static_cast<int>((days + 3) % 7);
            if (since_monday < 0) {
                since_monday += 7;
            }
            return (days - since_monday) * MICROSECS_PER_AVG_DAY;
        }

        case QDU_MONTH:
        case QDU_YEAR: {
            qore_simple_tm tm;
            tm.set(qore_date_saturate_int64(qore_date_floor_div(local, MICROSECS_PER_SEC)), 0);
            return static_cast<qore_date_us_t>(qore_date_info::getEpochSeconds(tm.year,
                unit == QDU_MONTH ? tm.month : 1, 1)) * MICROSECS_PER_SEC;
        }

        default: {
            int64 len = qore_date_unit_length(unit);
            return qore_date_floor_div(local, len) * len;
        }
    }
}

//! returns the local time of the start of the unit after the one that starts at the given local time
static qore_date_us_t qore_date_next_unit_start(qore_date_us_t start, qore_date_unit_e unit) {
    switch (unit) {
        case QDU_DAY:
            return start + MICROSECS_PER_AVG_DAY;

        case QDU_WEEK:
            return start + 7 * MICROSECS_PER_AVG_DAY;

        case QDU_MONTH:
        case QDU_YEAR: {
            qore_simple_tm tm;
            tm.set(qore_date_saturate_int64(qore_date_floor_div(start, MICROSECS_PER_SEC)), 0);
            // the day after the last day of the month or of the year, so that the year is never incremented past the
            // range of an int
            int month = unit == QDU_MONTH ? tm.month : 12;
            return (static_cast<qore_date_us_t>(qore_date_info::getEpochSeconds(tm.year, month,
                qore_date_info::getLastDayOfMonth(month, tm.year))) + SECS_PER_DAY) * MICROSECS_PER_SEC;
        }

        default:
            // a unit of a fixed length
            return start + qore_date_unit_length(unit);
    }
}

//! returns the earliest instant in [lo, hi] whose local time is at or after the given local time
/** The range is within a transition of the zone, where the local time increases with the instant; if the local time
    of \a hi is before the given local time, \a hi is returned
*/
static qore_date_us_t qore_date_first_at_local(const AbstractQoreZoneInfo* zone, qore_date_us_t lo,
        qore_date_us_t hi, qore_date_us_t local) {
    if (qore_date_us_local(zone, lo) >= local) {
        return lo;
    }
    // invariant: local(lo) < local <= local(hi)
    while (hi - lo > 1) {
        qore_date_us_t mid = lo + (hi - lo) / 2;
        if (qore_date_us_local(zone, mid) >= local) {
            hi = mid;
        } else {
            lo = mid;
        }
    }
    return hi;
}

//! finds an instant whose local time in the zone is the given local time
/** The local time can occur more than once (when the clock is set back by a transition) or not at all (when a
    transition skips it); the candidates are the local time with the UTC offset of the zone at \a hint and with the
    UTC offsets in effect around the local time.

    @param zone the zone
    @param local the local time
    @param hint an instant near the local time
    @param earliest true for the earliest occurrence, false for the latest
    @param after if not null, an occurrence must be after this instant
    @param not_after if not null, an occurrence must not be after this instant
    @param rv the occurrence found
    @param min_off the smallest UTC offset of the candidates
    @param max_off the largest UTC offset of the candidates

    @return true if the local time occurs within the bounds
*/
static bool qore_date_find_local(const AbstractQoreZoneInfo* zone, qore_date_us_t local, qore_date_us_t hint,
        bool earliest, const qore_date_us_t* after, const qore_date_us_t* not_after, qore_date_us_t& rv,
        int& min_off, int& max_off) {
    int hint_off = qore_date_us_offset(zone, hint);
    qore_date_us_t p = local - static_cast<qore_date_us_t>(hint_off) * MICROSECS_PER_SEC;
    // the UTC offsets in effect around the local time: before and after any transition near it
    const int offsets[] = {
        hint_off,
        qore_date_us_offset(zone, p),
        qore_date_us_offset(zone, p - MICROSECS_PER_AVG_DAY),
        qore_date_us_offset(zone, p + MICROSECS_PER_AVG_DAY),
    };
    min_off = hint_off;
    max_off = hint_off;
    bool found = false;
    for (int off : offsets) {
        if (off < min_off) {
            min_off = off;
        } else if (off > max_off) {
            max_off = off;
        }
        qore_date_us_t s = local - static_cast<qore_date_us_t>(off) * MICROSECS_PER_SEC;
        if ((after && s <= *after) || (not_after && s > *not_after) || qore_date_us_offset(zone, s) != off) {
            continue;
        }
        if (!found || (earliest ? s < rv : s > rv)) {
            rv = s;
            found = true;
        }
    }
    return found;
}

//! returns an instant whose local time in the zone is the given local time
/** As qore_date_find_local(), but if the local time does not occur within the bounds, because a transition skipped
    it, the first instant whose local time is after it is returned
*/
static qore_date_us_t qore_date_from_local(const AbstractQoreZoneInfo* zone, qore_date_us_t local,
        qore_date_us_t hint, bool earliest, const qore_date_us_t* after, const qore_date_us_t* not_after) {
    qore_date_us_t rv = 0;
    int min_off;
    int max_off;
    if (qore_date_find_local(zone, local, hint, earliest, after, not_after, rv, min_off, max_off)) {
        return rv;
    }
    // the local time was skipped by a transition: the first instant after it is between the candidates
    qore_date_us_t lo = local - static_cast<qore_date_us_t>(max_off) * MICROSECS_PER_SEC;
    qore_date_us_t hi = local - static_cast<qore_date_us_t>(min_off) * MICROSECS_PER_SEC;
    if (after && lo <= *after) {
        lo = *after + 1;
    }
    if (not_after && hi > *not_after) {
        hi = *not_after;
    }
    if (hi < lo) {
        hi = lo;
    }
    return qore_date_first_at_local(zone, lo, hi, local);
}

//! returns the start of the unit that holds the instant in local time
/** The start is an instant at or before \a t whose local time is the start of the unit: for a unit of a fixed length
    (QDU_HOUR and smaller), the latest such instant, so that an hour repeated by a transition to standard time is a
    unit of its own, and for a longer unit the earliest; if the local time of the start was skipped by a transition,
    the first instant after it
*/
static qore_date_us_t qore_date_truncate_us(const AbstractQoreZoneInfo* zone, qore_date_us_t t,
        qore_date_unit_e unit) {
    if (unit <= QDU_SECOND) {
        // UTC offsets are whole seconds: the start does not depend on the zone
        int64 len = qore_date_unit_length(unit);
        return qore_date_floor_div(t, len) * len;
    }
    qore_date_us_t start = qore_date_unit_start(qore_date_us_local(zone, t), unit);
    return qore_date_from_local(zone, start, t, unit > QDU_HOUR, nullptr, &t);
}

//! returns the instant rounded to the nearest start of a unit in elapsed time, half up
static qore_date_us_t qore_date_round_us(const AbstractQoreZoneInfo* zone, qore_date_us_t t, qore_date_unit_e unit) {
    if (unit <= QDU_SECOND) {
        // UTC offsets are whole seconds: the start does not depend on the zone
        int64 len = qore_date_unit_length(unit);
        return qore_date_floor_div(t + len / 2, len) * len;
    }
    qore_date_us_t start_local = qore_date_unit_start(qore_date_us_local(zone, t), unit);
    qore_date_us_t start = qore_date_from_local(zone, start_local, t, unit > QDU_HOUR, nullptr, &t);
    // the first instant after the value whose local time is the start of the next unit
    qore_date_us_t next = qore_date_from_local(zone, qore_date_next_unit_start(start_local, unit), t, true, &t,
        nullptr);
    if (unit <= QDU_HOUR) {
        // a transition between the value and the next start can start a unit: when the clock is set back, the local
        // time after it can be the start of a unit again (ex: 02:00 CET after 02:59 CEST)
        int off = qore_date_us_offset(zone, t);
        if (qore_date_us_offset(zone, next) != off) {
            // the first instant after the value with another UTC offset; invariant: off(lo) == off != off(hi)
            qore_date_us_t lo = t;
            qore_date_us_t hi = next;
            while (hi - lo > 1) {
                qore_date_us_t mid = lo + (hi - lo) / 2;
                if (qore_date_us_offset(zone, mid) == off) {
                    lo = mid;
                } else {
                    hi = mid;
                }
            }
            // the start of the unit at the transition, if the local time after it is the start of a unit, or else the
            // first start of a unit after the transition
            qore_date_us_t trans_start = qore_date_truncate_us(zone, hi, unit);
            if (trans_start <= t) {
                trans_start = qore_date_from_local(zone,
                    qore_date_unit_start(qore_date_us_local(zone, hi), unit) + qore_date_unit_length(unit), hi, true,
                    &t, nullptr);
            }
            if (trans_start > t && trans_start < next) {
                next = trans_start;
            }
        }
    }
    // the start of the next unit if it is as close or closer in elapsed time
    return (t - start) >= (next - t) ? next : start;
}

//! sets the value to the instant in microseconds unless it is out of the range of an absolute date
/** @param t the original value
    @param r the result
    @param epoch the epoch offset of the value to set
    @param us the microseconds of the value to set

    @return QDO_NONE, or QDO_ABSOLUTE if the result is out of the range of an absolute date and further from the range
    than the original value (which can be out of the range, ex: from a date string with the largest year), in which
    case the value is not changed
*/
static int qore_date_set_result(qore_date_us_t t, qore_date_us_t r, int64& epoch, unsigned& us) {
    constexpr qore_date_us_t max_us = (static_cast<qore_date_us_t>(QORE_DATE_MAX_EPOCH) + 1) * MICROSECS_PER_SEC - 1;
    constexpr qore_date_us_t min_us = static_cast<qore_date_us_t>(QORE_DATE_MIN_EPOCH) * MICROSECS_PER_SEC;
    if ((r > max_us && r > t) || (r < min_us && r < t)) {
        return QDO_ABSOLUTE;
    }
    qore_date_us_t secs = qore_date_floor_div(r, MICROSECS_PER_SEC);
    epoch = static_cast<int64>(secs);
    us = static_cast<unsigned>(r - secs * MICROSECS_PER_SEC);
    return QDO_NONE;
}

int qore_absolute_time::truncate(qore_date_unit_e unit) {
    qore_date_us_t t = static_cast<qore_date_us_t>(epoch) * MICROSECS_PER_SEC + us;
    return qore_date_set_result(t, qore_date_truncate_us(zone, t, unit), epoch, us);
}

int qore_absolute_time::round(qore_date_unit_e unit) {
    qore_date_us_t t = static_cast<qore_date_us_t>(epoch) * MICROSECS_PER_SEC + us;
    return qore_date_set_result(t, qore_date_round_us(zone, t, unit), epoch, us);
}

int64 qore_absolute_time::checkLocal(const AbstractQoreZoneInfo* zone, int64 local, int off, int64 e) {
    int eoff = AbstractQoreZoneInfo::getUTCOffset(zone, e);
    if (eoff == off) {
        return e;
    }
    int64 prev = e;
    for (int i = 0; i < 2; ++i) {
        int64 c = sat_sub(local, eoff);
        int coff = AbstractQoreZoneInfo::getUTCOffset(zone, c);
        if (coff == eoff) {
            return c;
        }
        prev = e;
        e = c;
        eoff = coff;
    }
    // a local time in a gap has no instant: the later one of the last two candidates, which were converted with the UTC
    // offsets before and after the gap, is after the gap, and its local time is later by the length of the gap
    return prev > e ? prev : e;
}

void qore_absolute_time::setMidnight() {
    if (truncate(QDU_DAY) != QDO_NONE) {
        // the local day starts before the range of an absolute date (ex: the first day of the range in a zone with a
        // UTC offset); the value is unchanged, and its local midnight is set as before qore#8165, without an exception
        assert(epoch < QORE_DATE_MIN_EPOCH + 2 * SECS_PER_DAY);
        setTime(0, 0, 0, 0);
    }
}

//! returns the hours, minutes, seconds and microseconds of a relative date as one duration in microseconds
static int64 qore_rel_time_us(int hour, int minute, int second, int us) {
    // fits an int64: 2^31 hours are less than 2^63 microseconds, with the other components of any int value
    return static_cast<int64>(hour) * MICROSECS_PER_HOUR + static_cast<int64>(minute) * MICROSECS_PER_MINUTE
        + static_cast<int64>(second) * MICROSECS_PER_SEC + us;
}

int qore_relative_time::truncate(qore_date_unit_e unit) {
    switch (unit) {
        case QDU_YEAR:
            month = 0;
            [[fallthrough]];
        case QDU_MONTH:
            day = 0;
            [[fallthrough]];
        case QDU_DAY:
            hour = 0;
            minute = 0;
            second = 0;
            us = 0;
            return QDO_NONE;

        case QDU_WEEK:
            // a relative date has no week component; rejected by the caller
            assert(false);
            return QDO_NONE;

        default:
            break;
    }
    int64 len = qore_date_unit_length(unit);
    int64 t = qore_rel_time_us(hour, minute, second, us);
    // toward zero
    t -= t % len;
    return setWide(year, month, day, 0, 0, 0, t);
}

int qore_relative_time::round(qore_date_unit_e unit) {
    assert(unit <= QDU_HOUR);
    int64 len = qore_date_unit_length(unit);
    int64 t = qore_rel_time_us(hour, minute, second, us);
    int64 rem = t % len;
    t -= rem;
    // a remainder of at least half the unit is rounded away from zero; |t| + len fits an int64
    if (rem >= len - rem) {
        t += len;
    } else if (-rem >= len + rem) {
        t -= len;
    }
    return setWide(year, month, day, 0, 0, 0, t);
}

namespace {
//! a member of the Qore::DateUnit enum
struct qore_date_unit_info {
    //! the member name
    const char* member;
    //! the value of the member
    const char* value;
};

//! the members of the Qore::DateUnit enum in the order of qore_date_unit_e
const qore_date_unit_info qore_date_units[] = {
    {"Microsecond", "microsecond"},
    {"Millisecond", "millisecond"},
    {"Second", "second"},
    {"Minute", "minute"},
    {"Hour", "hour"},
    {"Day", "day"},
    {"Week", "week"},
    {"Month", "month"},
    {"Year", "year"},
};
static_assert(sizeof(qore_date_units) / sizeof(qore_date_units[0]) == QDU_YEAR + 1,
    "qore_date_units must have an entry for each qore_date_unit_e value");
}

int qore_date_private::getUnit(const QoreValue v, qore_date_unit_e& unit, ExceptionSink* xsink) {
    // the value is an enum member (TAG_ENUM) or a string, which can be held inline
    QoreStringDataHelper str(v);
    if (str) {
        for (int i = 0; i <= QDU_YEAR; ++i) {
            const char* value = qore_date_units[i].value;
            if (str.size() == strlen(value) && !memcmp(str.c_str(), value, str.size())) {
                unit = static_cast<qore_date_unit_e>(i);
                return 0;
            }
        }
    }
    if (str) {
        xsink->raiseException("DATE-UNIT-ERROR", "invalid date unit '%s'; expecting a value of the Qore::DateUnit "
            "enum", str.c_str());
    } else {
        xsink->raiseException("DATE-UNIT-ERROR", "invalid date unit (type '%s'); expecting a value of the "
            "Qore::DateUnit enum", v.getFullTypeName());
    }
    return -1;
}

int qore_date_private::roundTo(qore_date_unit_e unit, bool round, ExceptionSink* xsink) {
    if (!relative) {
        int code = round ? d.abs.round(unit) : d.abs.truncate(unit);
        if (code != QDO_NONE) {
            return raiseOverflow(code, round ? "date rounding" : "date truncation", xsink);
        }
        return 0;
    }

    if (unit == QDU_WEEK) {
        xsink->raiseException("DATE-UNIT-ERROR", "a relative date/time value cannot be %s to DateUnit::Week, as it "
            "has no week component", round ? "rounded" : "truncated");
        return -1;
    }
    if (round && unit > QDU_HOUR) {
        xsink->raiseException("DATE-UNIT-ERROR", "a relative date/time value cannot be rounded to DateUnit::%s, as "
            "relative days, months and years have no fixed length; only DateUnit::Hour and smaller units can round a "
            "relative date/time value", qore_date_units[unit].member);
        return -1;
    }
    int code = round ? d.rel.round(unit) : d.rel.truncate(unit);
    if (code != QDO_NONE) {
        return raiseOverflow(code, round ? "relative date rounding" : "relative date truncation", xsink);
    }
    return 0;
}

int qore_date_private::setRelativeDateSeconds(double secs, ExceptionSink* xsink) {
    relative = true;
    d.rel.zero();
    int64 whole;
    int us;
    int code = qore_split_float_seconds(secs, whole, us);
    if (__builtin_expect(code != QDO_NONE, 0)) {
        if (code == QDO_HOURS) {
            d.rel.hour = secs > 0 ? std::numeric_limits<int>::max() : std::numeric_limits<int>::min();
        }
        return raiseOverflow(code, "conversion to a relative date", xsink);
    }
    return setRelativeDateSeconds(whole, us, xsink);
}

QoreValue qore_date_private::multiply(const QoreValue& l, const QoreValue& r, ExceptionSink* xsink) {
    const bool left_date = l.getType() == NT_DATE;
    const DateTimeNode* dt = left_date ? l.get<const DateTimeNode>() : r.get<const DateTimeNode>();
    const QoreValue& factor = left_date ? r : l;

    SimpleRefHolder<DateTimeNode> rv(new DateTimeNode(true));
    qore_date_private* p = qore_relative_time::getPrivate(*rv);
    int code;
    if (dt->isRelative()) {
        p->d.rel.set(qore_relative_time::getPrivate(dt)->d.rel);
        code = QDO_NONE;
    } else {
        // an absolute date gives the time from now until it
        int64 us = dt->getRelativeMicroseconds();
        code = p->d.rel.setSeconds(us / 1000000, static_cast<int>(us % 1000000));
    }
    if (code == QDO_NONE) {
        qore_type_t ft = factor.getType();
        // each component is multiplied (qore#6109); a number factor is a float factor
        code = (ft == NT_FLOAT || ft == NT_NUMBER)
            ? p->d.rel.multiply(factor.getAsFloat())
            : p->d.rel.multiply(factor.getAsBigInt());
    }
    if (__builtin_expect(code != QDO_NONE, 0)) {
        raiseOverflow(code, "relative date multiplication", xsink);
        return QoreValue();
    }
    return rv.release();
}

DateTimeNode* qore_make_relative_date_from_float(double secs, ExceptionSink* xsink) {
    int64 whole;
    int us;
    int code = qore_split_float_seconds(secs, whole, us);
    if (__builtin_expect(code != QDO_NONE, 0)) {
        qore_date_private::raiseOverflow(code, "conversion to a relative date", xsink);
        return nullptr;
    }
    return DateTimeNode::makeRelativeFromSeconds(whole, us, xsink);
}

int qore_relative_time::set(const QoreValue v) {
    qore_type_t t = v.getType();
    if (t == NT_BOOLEAN) {
        set(0, 0, 0, 0, 0, (int)v.getAsBool(), 0);
    } else if (t == NT_INT) {
        zero();
        return addSecondsTo(v.getAsBigInt());
    } else if (t == NT_FLOAT) {
        zero();
        return addSecondsTo(v.getAsFloat());
    } else if (t == NT_STRING) {
        // a short string is not a node; the helper provides the string
        QoreStringValueHelper str(v);
        QoreAsciiCompatStringHelper text(**str);
        set(text.c_str());
    } else if (v.hasNode()) {
        const AbstractQoreNode* n = v.getInternalNode();
        switch (get_node_type(n)) {
            case NT_DATE: {
                const DateTimeNode* d = reinterpret_cast<const DateTimeNode*>(n);
                if (d->priv->relative)
                    set(d->priv->d.rel);
                else {
                    zero();
                    return addSecondsTo(d->priv->d.abs.epoch, d->priv->d.abs.us);
                }
                break;
            }
            default:
                double f = n ? n->getAsFloat() : 0.0;
                zero();
                return addSecondsTo(f);
        }
    } else {
        // no value or a value held without a node, such as NULL, gives a zero relative date/time
        zero();
    }
    return QDO_NONE;
}

void qore_relative_time::set(const char* str, ExceptionSink* xsink) {
    if (*str == 'P' || *str == 'p') {
        setIso8601(str, xsink);
        return;
    }

    const char* s = str;
    while (qore_isspace(*s)) {
        ++s;
    }
    const char* num_start = s;
    bool neg = false;
    if (*s == '-') {
        neg = true;
        ++s;
    } else if (*s == '+') {
        ++s;
    }

    char* end = nullptr;
    int64 date = strtoll(num_start, &end, 10);

    // for date-only strings (8 integer digits YYYYMMDD), move the date up to the right position
    if (end > s && (end - s) == 8) {
        date *= 1000000;
    }

    int us = 0;
    const char* p = (*end == '.') ? end : (*s == '.' ? s : nullptr);
    if (p) {
        const char* f = p + 1;
        int dlen = 0;
        while (dlen < 6 && qore_isdigit(*f)) {
            us = us * 10 + (*f - '0');
            ++dlen;
            ++f;
        }
        while (dlen < 6) {
            us *= 10;
            ++dlen;
        }
        if (neg) {
            us = -us;
        }
    }

    setLiteral(date, us);
}

void concatOffset(int utcoffset, QoreString& str, bool allow_z) {
    //printd(0, "concatOffset(%d)", utcoffset);

    // issue #2684 do not concatenate a "Z" with no offset, output +00:00
    // unless allow_z is set
    if (allow_z && !utcoffset) {
        str.concat('Z');
        return;
    }
    str.concat(utcoffset < 0 ? '-' : '+');
    if (utcoffset < 0) {
        utcoffset = -utcoffset;
    }
    int h = utcoffset / SECS_PER_HOUR;
    // the remaining seconds after hours
    int r = utcoffset % SECS_PER_HOUR;
    // minutes
    int m = r / SECS_PER_MINUTE;
    // we have already output the hour sign above
    str.sprintf("%02d:%02d", h < 0 ? -h : h, m);
    // see if there are any seconds
    int s = utcoffset - h * SECS_PER_HOUR - m * SECS_PER_MINUTE;
    if (s) {
        str.sprintf(":%02d", s);
    }
}

void qore_date_private::format(QoreString &str, const char *fmt) const {
    qore_time_info i;
    get(i);

    const char *s = fmt;
    while (*s) {
        switch (*s) {
            case 'Y':
                if (s[1] != 'Y') {
                    str.concat('Y');
                    break;
                }
                s++;
                if ((s[1] == 'Y') && (s[2] == 'Y')) {
                    concat_year(str, i.year);
                    s += 2;
                }
                else
                    str.sprintf("%02d", i.year - (i.year / 100) * 100);
                break;
            case 'M':
                if (s[1] == 'M') {
                    str.sprintf("%02d", i.month);
                    s++;
                    break;
                }
                if ((s[1] == 'o') && (s[2] == 'n')) {
                    s += 2;
                    if ((s[1] == 't') && (s[2] == 'h')) {
                        s += 2;
                        if (i.month && (i.month <= 12))
                            str.sprintf("%s", months[(int)i.month - 1].long_name);
                        else
                            str.sprintf("Month%d", i.month - 1);
                        break;
                    }
                    if (i.month && (i.month <= 12))
                        str.sprintf("%s", months[(int)i.month - 1].abbr);
                    else
                        str.sprintf("M%02d", i.month);
                    break;
                }
                if ((s[1] == 'O') && (s[2] == 'N')) {
                    s += 2;
                    if ((s[1] == 'T') && (s[2] == 'H')) {
                        s += 2;
                        if (i.month && (i.month <= 12)) {
                            str.sprintf("%s", months[(int)i.month - 1].upper_long_name);
                        }
                        else
                            str.sprintf("MONTH%d", i.month);
                        break;
                    }
                    if (i.month && (i.month <= 12)) {
                        str.sprintf("%s", months[(int)i.month - 1].upper_abbr);
                    }
                    else
                        str.sprintf("M%02d", i.month);
                    break;
                }
                str.sprintf("%d", i.month);
                break;
            case 'D':
                if (s[1] == 'D') {
                    str.sprintf("%02d", i.day);
                    s++;
                    break;
                }
                if ((s[1] == 'a') && (s[2] == 'y')) {
                    s += 2;
                    int wday = qore_date_info::getDayOfWeek(i.year, i.month, i.day);
                    str.sprintf("%s", days[wday].long_name);
                    break;
                }
                if ((s[1] == 'A') && (s[2] == 'Y')) {
                    s += 2;
                    int wday = qore_date_info::getDayOfWeek(i.year, i.month, i.day);
                    str.sprintf("%s", days[wday].upper_long_name);
                    break;
                }
                if ((s[1] == 'y') || (s[1] == 'Y')) {
                    s++;
                    int wday = qore_date_info::getDayOfWeek(i.year, i.month, i.day);
                    str.sprintf("%s", *s == 'Y' ? days[wday].upper_abbr : days[wday].abbr);
                    break;
                }
                if (s[1] == 'n' || s[1] == 'N') { // day number
                    int dn = !relative ? d.abs.getDayNumber() : 0;
                    ++s;
                    str.sprintf(*s == 'n' ? "%d" : "%03d", dn);
                    break;
                }
                str.sprintf("%d", i.day);
                break;
            case 'H':
                if (s[1] == 'H') {
                    str.sprintf("%02d", i.hour);
                    s++;
                }
                else
                    str.sprintf("%d", i.hour);
                break;
            case 'h':
                if (s[1] == 'h') {
                    str.sprintf("%02d", ampm(i.hour));
                    s++;
                }
                else
                    str.sprintf("%d", ampm(i.hour));
                break;
            case 'I': {
                if (s[1] == 'F') {
                    ++s;
                    if (!relative) {
                        concat_year(str, i.year);
                        str.sprintf("-%02d-%02dT%02d:%02d:%02d", i.month, i.day, i.hour, i.minute, i.second);
                        if (i.us) {
                            str.sprintf(".%06d", i.us);
                            // trim trailing zeros
                            str.trim_trailing("0");
                        }
                        concatOffset(i.utcoffset, str, false);
                    } else {
                        str.concat('P');
                        size_t len = str.size();
                        if (i.year) {
                            str.sprintf("%dY", i.year);
                        }
                        if (i.month) {
                            str.sprintf("%dM", i.month);
                        }
                        if (i.day) {
                            str.sprintf("%dD", i.day);
                        }
                        if (i.hour || i.minute || i.second || i.us) {
                            str.concat('T');
                            if (i.hour) {
                                str.sprintf("%dH", i.hour);
                            }
                            if (i.minute) {
                                str.sprintf("%dM", i.minute);
                            }
                            if (i.us) {
                                str.sprintf("%d.%06d", i.second, i.us);
                                // trim trailing zeros
                                str.trim_trailing("0");
                                str.concat('S');
                            } else if (i.second) {
                                str.sprintf("%dS", i.second);
                            }
                        }
                        // output "P0D" if all elements are zero indicating a zero-length duration
                        if (len == str.size()) {
                            str.concat("0D");
                        }
                    }
                    break;
                }
                int64 yr;
                int wk, wd;
                if (!relative) {
                    d.abs.getISOWeek(yr, wk, wd);
                } else {
                    yr = 0;
                    wk = 0;
                    wd = 0;
                }
                if (s[1] == 'y' || s[1] == 'Y') {
                    ++s;
                    if (*s == 'y') {
                        str.sprintf(QLLD, yr);
                    } else {
                        concat_year(str, yr);
                    }
                    break;
                }
                if (s[1] == 'w' || s[1] == 'W') {
                    ++s;
                    str.sprintf(*s == 'w' ? "%d" : "%02d", wk);
                    break;
                }
                if (s[1] == 'd' || s[1] == 'D') {
                    ++s;
                    str.sprintf("%d", wd);
                    break;
                }
                concat_year(str, yr);
                str.sprintf("-W%02d-%d", wk, wd);
                break;
            }
            case 'P':
                if (i.hour > 11)
                    str.sprintf("PM");
                else
                    str.sprintf("AM");
                break;
            case 'p':
                if (i.hour > 11)
                    str.sprintf("pm");
                else
                    str.sprintf("am");
                break;
            case 'm':
                if (s[1] == 'm') {
                    str.sprintf("%02d", i.minute);
                    s++;
                } else if (s[1] == 's') {
                    str.sprintf("%03d", i.us / 1000);
                    s++;
                }
                else
                str.sprintf("%d", i.minute);
                break;
            case 'S':
                if (s[1] == 'S') {
                str.sprintf("%02d", i.second);
                s++;
                }
                else
                str.sprintf("%d", i.second);
                break;
            case 'u':
                if (s[1] == 'u') {
                    str.sprintf("%03d", i.us / 1000);
                    s++;
                } else if (s[1] == 's') {
                    str.sprintf("%06d", i.us);
                    s++;
                }
                else
                    str.sprintf("%d", i.us / 1000);
                break;
            case 'x':
                if (s[1] == 'x') {
                    str.sprintf("%06d", i.us);
                    s++;
                }
                else
                    str.sprintf("%d", i.us);
                break;
            case 'y':
                str.sprintf("%06d", i.us);
                str.trim_trailing('0');
                break;
            case 'z':
                str.sprintf("%s", i.zname);
                break;
                // add iso8601 UTC offset
            case 'Z':
                concatOffset(i.utcoffset, str, false);
                break;
            case '@':
                concatOffset(i.utcoffset, str, true);
                break;
            default:
                str.concat(*s);
                break;
        }
        s++;
    }
}

//! Returns true for the white space that can follow a duration string
static bool is_duration_trailing_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

//! The components of the format with designators in the order that ISO 8601 gives them
enum qore_duration_component_e {
    QDC_YEAR = 0,
    QDC_MONTH,
    QDC_WEEK,
    QDC_DAY,
    QDC_HOUR,
    QDC_MINUTE,
    QDC_SECOND,
    QDC_MICROSECOND,
};

int qore_relative_time::setIso8601(const char* str, ExceptionSink* xsink) {
    // a string shorter than the interval of the cancellation checks cannot reach one; the length is found only up to
    // the interval, so a long string is not scanned without checks
    if (xsink && strnlen(str, QORE_DURATION_CANCEL_INTERVAL) == QORE_DURATION_CANCEL_INTERVAL) {
        return setIso8601Impl<true>(str, xsink);
    }
    return setIso8601Impl<false>(str, xsink);
}

template <bool Checked>
int qore_relative_time::setIso8601Impl(const char* str, ExceptionSink* xsink) {
    zero();

    const char* p = str;
    assert(*p == 'P' || *p == 'p');
    ++p;

    // the alternative format (ISO 8601:2004 4.4.3.3): "PYYYY-MM-DDThh:mm:ss" (extended) or "PYYYYMMDDThhmmss"
    // (basic), recognized by its date: four digits and a '-', or eight digits
    {
        const char* q = p;
        bool after_t = *q == 'T' || *q == 't';
        if (after_t) {
            ++q;
        }
        const char* e = q;
        // the scans bounded only by the string check for cancellation as they read it
        unsigned count = 0;
        while (is_ascii_digit(*e)) {
            ++e;
            if (qore_duration_scan_step<Checked>(count, xsink)) {
                return -1;
            }
        }
        size_t digits = e - q;
        if (!after_t && ((digits == 4 && *e == '-')
            || (digits == 8 && (*e == 'T' || *e == 't' || !*e || is_duration_trailing_ws(*e))))) {
            return setIso8601Alternative<Checked>(str, p, xsink);
        }
        if (digits && *e == ':') {
            return duration_error(xsink, str, e, "a time in the alternative format must follow its date "
                "(ex: 'P0000-00-00T01:00:00'), as in ISO 8601; with designators, write the time as 'PT1H'");
        }
    }

    // the format with designators (ISO 8601:2004 4.4.3.2)
    // true after the time designator "T"
    bool time = false;
    // true once a component has been read, and once a component has been read after the time designator
    bool have_component = false;
    bool have_time_component = false;
    // the last component read, to keep the order of ISO 8601
    int last = -1;
    // true if the last component read has a decimal fraction, which only the last component may have
    bool have_fraction = false;
    while (true) {
        if (*p == 'T' || *p == 't') {
            if (time) {
                return duration_error(xsink, str, p, "the time designator 'T' is repeated");
            }
            time = true;
            ++p;
        }

        // the end of the string, which can have trailing white space
        if (!*p || is_duration_trailing_ws(*p)) {
            unsigned count = 0;
            while (is_duration_trailing_ws(*p)) {
                ++p;
                if (qore_duration_scan_step<Checked>(count, xsink)) {
                    return -1;
                }
            }
            if (*p) {
                return duration_error(xsink, str, p, "unexpected text after white space");
            }
            break;
        }

        if (have_fraction) {
            return duration_error(xsink, str, p, "a component follows one with a decimal fraction; only the last "
                "(smallest) component can have a decimal fraction, as in ISO 8601");
        }

        const char* num = p;
        QoreDecimalFraction d;
        int val = 0;
        const char* err = nullptr;
        if (get_duration_number<Checked>(p, val, d, err, xsink)) {
            // no error description: the thread was cancelled
            return err ? duration_error(xsink, str, p, err) : -1;
        }

        // the designator of the component; the position stays on it until the component is read, so the position
        // is never advanced past the end of the string
        const char c = *p;
        if (!c) {
            return duration_error(xsink, str, p, "a number has no designator");
        }

        int comp;
        switch (c) {
            case 'Y': case 'y': comp = QDC_YEAR; break;
            case 'M': case 'm': comp = time ? QDC_MINUTE : QDC_MONTH; break;
            case 'W': case 'w': comp = QDC_WEEK; break;
            case 'D': case 'd': comp = QDC_DAY; break;
            case 'H': case 'h': comp = QDC_HOUR; break;
            case 'S': case 's': comp = QDC_SECOND; break;
            // %Qore extension: <int>u for microseconds
            case 'u': comp = QDC_MICROSECOND; break;
            default:
                return duration_error(xsink, str, p, "unknown designator");
        }

        if (comp >= QDC_HOUR && !time) {
            // the string with the time designator where it is missing, as a hint
            // (quoted as the string itself: a bounded prefix, qore#8401); only the bytes that the quote can include
            // are copied
            size_t num_len = strlen(num);
            size_t hint_len = (num - str) + 1 + num_len;
            std::string hint(str, std::min(static_cast<size_t>(num - str), QORE_DATE_ERROR_INPUT_READ));
            if (hint.size() < QORE_DATE_ERROR_INPUT_READ) {
                hint += 'T';
                hint.append(num, std::min(num_len, QORE_DATE_ERROR_INPUT_READ - hint.size()));
            }
            QoreStringMaker what("the time component '%c' must follow the time designator 'T', as in ISO 8601 "
                "(ex: %s)", c, date_error_input(hint.data(), hint_len).c_str());
            return duration_error(xsink, str, p, what.c_str());
        }
        if (comp < QDC_HOUR && time) {
            return duration_error(xsink, str, p, "a date component (Y, W or D) follows the time designator 'T'");
        }
        if (comp <= last) {
            return duration_error(xsink, str, p, "a component is repeated or out of order; ISO 8601 orders them "
                "as Y, M, W, D, then after the time designator 'T': H, M, S");
        }

        int rc = 0;
        switch (comp) {
            case QDC_YEAR:
                rc = add_duration_value(year, val);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, QORE_DURATION_YEAR_US, d, xsink);
                }
                break;

            case QDC_MONTH:
                rc = add_duration_value(month, val);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, QORE_DURATION_MONTH_US, d, xsink);
                }
                break;

            case QDC_WEEK:
                rc = add_duration_value(day, static_cast<int64>(val) * 7);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, 7 * MICROSECS_PER_AVG_DAY, d, xsink);
                }
                break;

            case QDC_DAY:
                rc = add_duration_value(day, val);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, MICROSECS_PER_AVG_DAY, d, xsink);
                }
                break;

            case QDC_HOUR:
                rc = add_duration_value(hour, val);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, MICROSECS_PER_HOUR, d, xsink);
                }
                break;

            case QDC_MINUTE:
                rc = add_duration_value(minute, val);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, MICROSECS_PER_MINUTE, d, xsink);
                }
                break;

            case QDC_SECOND:
                rc = add_duration_value(second, val);
                if (!rc && d.hasValue()) {
                    rc = add_duration_fraction<Checked>(*this, MICROSECS_PER_SEC, d, xsink);
                }
                break;

            case QDC_MICROSECOND:
                // a fraction of a microsecond is ignored
                rc = add_duration_value(us, val);
                break;

            default:
                assert(false);
        }
        if (rc == -2) {
            // the thread was cancelled
            return -1;
        }
        if (rc) {
            return duration_error(xsink, str, p, "a component value is out of range");
        }

        last = comp;
        // a fraction was given if the number has a decimal sign, even when its digits are zero
        if (d.digits) {
            have_fraction = true;
        }
        have_component = true;
        if (time) {
            have_time_component = true;
        }

        // the designator was read above, so it is not the terminating NUL
        ++p;
    }

    if (time && !have_time_component) {
        return duration_error(xsink, str, p, "the time designator 'T' is not followed by a time component");
    }
    if (!have_component) {
        return duration_error(xsink, str, p, "the duration has no component");
    }
    return 0;
}

//! Reads a two-digit field of a duration in the alternative format and checks its carry-over point
static int get_duration_alt_field(const char* str, const char*& p, int max, const char* name, int& val,
        ExceptionSink* xsink) {
    const char* start = p;
    val = get_uint(p, 2);
    if (val < 0) {
        QoreStringMaker what("expecting the two digits of the %s", name);
        return duration_error(xsink, str, start, what.c_str());
    }
    if (val > max) {
        QoreStringMaker what("the %s value %d exceeds its carry-over point %d, which ISO 8601 sets for the "
            "alternative format", name, val, max);
        return duration_error(xsink, str, start, what.c_str());
    }
    return 0;
}

template <bool Checked>
int qore_relative_time::setIso8601Alternative(const char* str, const char* p, ExceptionSink* xsink) {
    // the extended format has separators: "PYYYY-MM-DDThh:mm:ss"; the basic format has none: "PYYYYMMDDThhmmss"
    bool extended = p[4] == '-';
    int n_year = get_uint(p, 4);
    assert(n_year >= 0);
    if (extended) {
        ++p;
    }

    // the carry-over points of ISO 8601:2004 4.4.3.3: 12 months, 30 days, 24 hours, 60 minutes and 60 seconds
    int n_month = 0, n_day = 0, n_hour = 0, n_minute = 0, n_second = 0, n_us = 0;
    if (get_duration_alt_field(str, p, 12, "months", n_month, xsink)) {
        return -1;
    }
    if (extended) {
        if (*p != '-') {
            return duration_error(xsink, str, p, "expecting '-' after the months");
        }
        ++p;
    }
    if (get_duration_alt_field(str, p, 30, "days", n_day, xsink)) {
        return -1;
    }

    if (*p == 'T' || *p == 't') {
        ++p;
        if (get_duration_alt_field(str, p, 24, "hours", n_hour, xsink)) {
            return -1;
        }
        if (extended) {
            if (*p != ':') {
                return duration_error(xsink, str, p, "expecting ':' after the hours");
            }
            ++p;
        }
        if (get_duration_alt_field(str, p, 60, "minutes", n_minute, xsink)) {
            return -1;
        }
        // the seconds, which can be left out as in a time of reduced accuracy
        if (extended ? *p == ':' : is_ascii_digit(*p)) {
            if (extended) {
                ++p;
            }
            if (get_duration_alt_field(str, p, 60, "seconds", n_second, xsink)) {
                return -1;
            }
            // a decimal fraction of the seconds, the lowest order component
            if (*p == '.' || *p == ',') {
                ++p;
                if (!is_ascii_digit(*p)) {
                    return duration_error(xsink, str, p, "a decimal sign is not followed by digits");
                }
                int dlen = 0;
                unsigned count = 0;
                while (is_ascii_digit(*p)) {
                    // excess digits beyond microsecond resolution are ignored, and not counted, so that the count
                    // cannot overflow
                    if (dlen < 6) {
                        n_us = n_us * 10 + (*p - '0');
                        ++dlen;
                    }
                    ++p;
                    if (qore_duration_scan_step<Checked>(count, xsink)) {
                        return -1;
                    }
                }
                while (dlen < 6) {
                    n_us *= 10;
                    ++dlen;
                }
            }
        }
    }

    unsigned count = 0;
    while (is_duration_trailing_ws(*p)) {
        ++p;
        if (qore_duration_scan_step<Checked>(count, xsink)) {
            return -1;
        }
    }
    if (*p) {
        return duration_error(xsink, str, p, "unexpected text in a duration in the alternative format");
    }

    set(n_year, n_month, n_day, n_hour, n_minute, n_second, n_us);
    return 0;
}

void qore_date_private::setRelativeDate(const char* str, ExceptionSink* xsink) {
    relative = true;
    d.rel.set(str, xsink);
}

void qore_date_private::setAbsoluteDate(const char *str, const AbstractQoreZoneInfo *zone, ExceptionSink* xsink) {
   relative = false;
   d.abs.set(str, zone, xsink);
}

void qore_date_private::setDate(const char *str) {
   assert(str);
   if (*str == 'P' || *str == 'p')
      setRelativeDate(str);
   else
      setAbsoluteDate(str);
}

void qore_date_private::setDate(const char *str, ExceptionSink* xsink) {
   assert(str);
   if (*str == 'P' || *str == 'p')
      setRelativeDate(str, xsink);
   else
      setAbsoluteDate(str, currentTZ(), xsink);
}

void qore_simple_tm2::getISOWeek(int64& yr, int& week, int& wday) const {
   // get day of week of jan 1 of this year
   int jan1 = qore_date_info::getDayOfWeek(year, 1, 1);

   // calculate day in calendar week
   int dn = qore_date_info::getDayNumber(year, month, day);
   int dow = (dn + jan1 - 1) % 7;
   wday = !dow ? 7 : dow;

   //printd(5, "qore_simple_tm2::getISOWeek() year=%d, start=%d, daw=%d dn=%d offset=%d\n", year, jan1, dow, dn, (jan1 > 4 ? 9 - jan1 : 2 - jan1));
   if ((!jan1 && dn == 1) || (jan1 == 5 && dn < 4) || (jan1 == 6 && dn < 3)) {
      yr = static_cast<int64>(year) - 1;
      jan1 = qore_date_info::getDayOfWeek(yr, 1, 1);
      //printd(5, "qore_simple_tm2::getISOWeek() previous year=%d, start=%d, leap=%d\n", yr, jan1, qore_date_info::isLeapYear(yr));
      if (jan1 == 4 || (jan1 == 3 && qore_date_info::isLeapYear(yr))) {
         week = 53;
      } else {
         week = 52;
      }
      return;
   }
   yr = year;

   int offset = jan1 > 4 ? jan1 - 9 : jan1 - 2;
   week = ((dn + offset) / 7) + 1;
   if (week == 53) {
      if (jan1 == 4 || (jan1 == 3 && qore_date_info::isLeapYear(yr))) {
         return;
      } else {
         ++yr;
         week = 1;
      }
   }
}

// normalize the given date to the last day of the month
void normalize_dm(int &year, int &month, int &day) {
   // normalize months and years
   if (month > 12 || month < 1) {
      --month;
      normalize_units2<int, int>(year, month, 12);
      ++month;
   }

   // fix resulting day of month; check for leap years
   if (month == 2 && day > 28)
      day = qore_date_info::isLeapYear(year) ? 29 : 28;
   else // otherwise set day to last day of month if necessary
      if (day > qore_date_info::month_lengths[month])
         day = qore_date_info::month_lengths[month];
}

// normalize to the correct day, month, and year
void normalize_day(int &year, int &month, int &day) {
   // assumes month is already normalized
   assert(month > 0 && month < 13);

   if (day > 0) {
      int i;
      while (day > (i = qore_date_info::getLastDayOfMonth(month, year))) {
         day -= i;
         ++month;
         if (month == 13) {
            month = 1;
            ++year;
         }
      }
      return;
   }

   while (day < 1) {
      --month;
      if (!month) {
         month = 12;
         --year;
      }
      day += qore_date_info::getLastDayOfMonth(month, year);
   }
}
