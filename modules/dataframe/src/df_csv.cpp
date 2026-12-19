/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    df_csv.cpp

    CSV reader/writer implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "df_csv.h"
#include "df_atomic_file.h"

#include <qore/QoreFdStreambuf.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreNeverDestroyed.h"

#include <cassert>
#include <cerrno>
#include <charconv>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <limits>
#include <locale>
#include <memory>
#include <mutex>
#include <ostream>
#include <streambuf>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <sys/types.h>
#include <unistd.h>

#if defined(QORE_DF_HAVE_USELOCALE) && defined(__APPLE__)
// newlocale() and uselocale() are declared here on Darwin
#include <xlocale.h>
#endif

namespace QoreDataFrameNS {

//! The size of the buffer for the text of a float cell; the longest is 24 characters ("-2.2250738585072014e-308")
static constexpr size_t CsvFloatBufSize = 32;

//! Writes the text of a float cell of a CSV file to the buffer and returns its length
/** A finite value is written as the text of std::to_chars() without a precision, the shortest text that reads back as
    the same double, so that readCSV() gives the value that was written (qore#8491), with ".0" appended to an integral
    value written without an exponent, so that a float column of integral values is read back as a float column; the
    text with ".0" is then not the shortest one (ex: "10000.0" for 1e4, as std::to_chars() writes the fixed form
    "10000", which is not longer than "1e+04").
    std::to_chars() does not depend on the locale (qore#8471).  NaN and the infinities are written as \c "nan",
    \c "-nan", \c "inf" and \c "-inf", as q_concat_float_g() writes them, which strtod() reads back.
*/
static size_t formatCsvFloat(char (&buf)[CsvFloatBufSize], double f) {
    const char* special = nullptr;
    if (std::isnan(f)) {
        special = std::signbit(f) ? "-nan" : "nan";
    } else if (std::isinf(f)) {
        special = f < 0 ? "-inf" : "inf";
    }
    if (special) {
        size_t len = strlen(special);
        memcpy(buf, special, len);
        return len;
    }
    // room is left for ".0"
    std::to_chars_result rv = std::to_chars(buf, buf + CsvFloatBufSize - 2, f);
    assert(rv.ec == std::errc());
    size_t len = rv.ptr - buf;
    if (!memchr(buf, '.', len) && !memchr(buf, 'e', len)) {
        buf[len++] = '.';
        buf[len++] = '0';
    }
    return len;
}

//! The microseconds of a day
static constexpr int64_t MicrosPerDay = INT64_C(86400000000);

//! Returns the days since 1970-01-01 of a date of the proleptic Gregorian calendar, with year 0 before year 1
/** H. Hinnant's days_from_civil() algorithm; it is exact for every year of an int64 of days whose day count does not
    overflow, and the callers pass years of at most 6 digits.
*/
static int64_t csvDaysFromCivil(int64_t y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(y - era * 400);
    const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

//! Returns the date of the proleptic Gregorian calendar of the days since 1970-01-01 (H. Hinnant's civil_from_days())
static void csvCivilFromDays(int64_t z, int64_t& y, unsigned& m, unsigned& d) {
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = static_cast<unsigned>(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = static_cast<int64_t>(yoe) + era * 400 + (m <= 2);
}

//! The size of the buffer for the text of a date cell; the longest is 30 characters
//! ("-290308-12-21T19:59:05.224192Z")
static constexpr size_t CsvDateBufSize = 40;

//! Writes the text of an absolute date of a CSV file to the buffer and returns its length: ISO-8601 in UTC, with its
//! microseconds if it has any
/** ex: \c "2026-12-04T15:30:00Z", \c "2026-12-04T15:30:00.250000Z"; a year before 0 or after 9999 has a sign
    (\c "-0044-03-15T00:00:00Z", \c "+12026-01-01T00:00:00Z"), as ISO-8601 writes an expanded year (qore#8502)
*/
static size_t formatCsvDate(char (&buf)[CsvDateBufSize], int64_t micros) {
    int64_t days = micros / MicrosPerDay;
    int64_t rem = micros % MicrosPerDay;
    if (rem < 0) {
        rem += MicrosPerDay;
        --days;
    }
    int64_t y;
    unsigned m, d;
    csvCivilFromDays(days, y, m, d);
    unsigned secs = static_cast<unsigned>(rem / 1000000);
    unsigned us = static_cast<unsigned>(rem % 1000000);
    int len;
    if (y < 0 || y > 9999) {
        len = snprintf(buf, sizeof(buf), "%c%04lld", y < 0 ? '-' : '+', static_cast<long long>(y < 0 ? -y : y));
    } else {
        len = snprintf(buf, sizeof(buf), "%04lld", static_cast<long long>(y));
    }
    len += snprintf(buf + len, sizeof(buf) - len, "-%02u-%02uT%02u:%02u:%02u", m, d, secs / 3600, secs / 60 % 60,
        secs % 60);
    if (us) {
        len += snprintf(buf + len, sizeof(buf) - len, ".%06u", us);
    }
    assert(len > 0 && static_cast<size_t>(len) < CsvDateBufSize);
    buf[len++] = 'Z';
    return len;
}

//! Writes the text of a date cell of a CSV file: an absolute date as ISO-8601 in UTC, and a duration as an ISO-8601
//! duration in seconds, as pivot() labels it (ex: \c "PT90S", \c "PT1.5S", \c "-PT0.000001S") (qore#8502)
/** The text is formatted in a buffer on the stack, so that no memory is allocated for a cell.
*/
static void writeCsvText(std::ostream& file, const std::string& s, char sep, char quote_char, bool only_field);

//! Writes a formatted scalar (int, float, bool, date) to CSV, quoting if custom sep/quote_char collides with it
static void writeCsvScalar(std::ostream& file, const char* data, size_t len, char sep, char quote_char) {
    if (sep == ',' && quote_char == '"') {
        file.write(data, static_cast<std::streamsize>(len));
        return;
    }
    writeCsvText(file, std::string(data, len), sep, quote_char, false);
}

static void writeCsvDate(std::ostream& file, int64_t micros, bool duration, char sep, char quote_char) {
    if (duration) {
        char buf[DataFrameDurationBufSize];
        writeCsvScalar(file, buf, dataFrameFormatDuration(buf, micros), sep, quote_char);
    } else {
        char buf[CsvDateBufSize];
        writeCsvScalar(file, buf, formatCsvDate(buf, micros), sep, quote_char);
    }
}

//! Reads exactly n decimal digits
static bool parseCsvDigits(const char*& p, const char* end, unsigned n, unsigned& out) {
    if (end - p < static_cast<ptrdiff_t>(n)) {
        return false;
    }
    unsigned v = 0;
    for (unsigned i = 0; i < n; ++i, ++p) {
        if (*p < '0' || *p > '9') {
            return false;
        }
        v = v * 10 + (*p - '0');
    }
    out = v;
    return true;
}

//! Reads the 1 to 6 digits of a fraction of a second as microseconds
static bool parseCsvFraction(const char*& p, const char* end, int64_t& us) {
    unsigned digits = 0;
    int64_t v = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        if (++digits > 6) {
            return false;
        }
        v = v * 10 + (*p++ - '0');
    }
    if (!digits) {
        return false;
    }
    for (; digits < 6; ++digits) {
        v *= 10;
    }
    us = v;
    return true;
}

//! Parses an ISO-8601 date and time with its time zone, as writeCSV() writes an absolute date (qore#8502)
/** The text is \c YYYY-MM-DDTHH:MM:SS[.ffffff](Z|+HH:MM|-HH:MM), with a fraction of 1 to 6 digits; the date must
    exist and fit in the range of a date cell.  The year is written as writeCSV() writes it: from 0 to 9999 with
    exactly 4 digits and no sign, before 0 with a \c "-" and 4 digits or more with no leading zero beyond 4 digits
    (\c "-0044", \c "-12345"), and after 9999 with a \c "+" and no leading zero (\c "+10000"); a year of more
    than 6 digits is outside the range.  No other form of a year is a date.
*/
static bool tryParseCsvDate(const std::string& s, int64_t& out) {
    const char* p = s.c_str();
    const char* end = p + s.size();
    bool negative = p < end && *p == '-';
    bool sign = p < end && (*p == '+' || *p == '-');
    if (sign) {
        ++p;
    }
    const char* ystart = p;
    int64_t y = 0;
    unsigned ydigits = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        if (++ydigits > 6) {
            return false;
        }
        y = y * 10 + (*p++ - '0');
    }
    // only the form of a year that writeCSV() writes ("%04lld" with a sign outside of 0 - 9999) is a date
    if (ydigits < 4 || (ydigits > 4 && *ystart == '0')) {
        return false;
    }
    if (sign ? (negative ? !y : y <= 9999) : y > 9999) {
        return false;
    }
    if (negative) {
        y = -y;
    }
    unsigned mo, d, h, mi, sec;
    if (p == end || *p++ != '-' || !parseCsvDigits(p, end, 2, mo) || p == end || *p++ != '-'
            || !parseCsvDigits(p, end, 2, d) || p == end || *p++ != 'T' || !parseCsvDigits(p, end, 2, h)
            || p == end || *p++ != ':' || !parseCsvDigits(p, end, 2, mi) || p == end || *p++ != ':'
            || !parseCsvDigits(p, end, 2, sec)) {
        return false;
    }
    int64_t us = 0;
    if (p < end && *p == '.') {
        ++p;
        if (!parseCsvFraction(p, end, us)) {
            return false;
        }
    }
    int64_t offset_secs = 0;
    if (p < end && *p == 'Z') {
        ++p;
    } else if (p < end && (*p == '+' || *p == '-')) {
        int sign = *p++ == '-' ? -1 : 1;
        unsigned oh, om;
        if (!parseCsvDigits(p, end, 2, oh) || p == end || *p++ != ':' || !parseCsvDigits(p, end, 2, om)
                || oh > 23 || om > 59) {
            return false;
        }
        offset_secs = sign * static_cast<int64_t>(oh * 3600 + om * 60);
    } else {
        return false;
    }
    if (p != end || mo < 1 || mo > 12 || d < 1 || h > 23 || mi > 59 || sec > 59) {
        return false;
    }
    // the last day of the month: the day after it is the first day of the next month
    unsigned next_m = mo == 12 ? 1 : mo + 1;
    int64_t next_y = mo == 12 ? y + 1 : y;
    int64_t days = csvDaysFromCivil(y, mo, 1);
    if (d > static_cast<uint64_t>(csvDaysFromCivil(next_y, next_m, 1) - days)) {
        return false;
    }
    days += d - 1;
    // the microseconds of the time of day after the offset, from -1 to 2 days
    int64_t time_micros = (static_cast<int64_t>(h) * 3600 + mi * 60 + sec - offset_secs) * 1000000 + us;
    // a date before the epoch is counted from the end of its day, so that a date of the last day of the range does
    // not overflow before its time is added
    if (days < 0) {
        ++days;
        time_micros -= MicrosPerDay;
    }
    int64_t micros;
    if (__builtin_mul_overflow(days, MicrosPerDay, &micros) || __builtin_add_overflow(micros, time_micros, &micros)) {
        return false;
    }
    out = micros;
    return true;
}

//! Parses the text that writeCSV() writes for a boolean: \c true or \c false, in lower case and with nothing around it
//! (qore#8506)
/** inference and reading use it, so that a field is a boolean value in the one if and only if it is in the other
*/
static bool tryParseCsvBool(const std::string& s, bool& out) {
    if (s == "true") {
        out = true;
        return true;
    }
    if (s == "false") {
        out = false;
        return true;
    }
    return false;
}

//! Parses a duration in seconds, as writeCSV() writes it: \c [-]PT<seconds>[.ffffff]S (qore#8502)
static bool tryParseCsvDuration(const std::string& s, int64_t& out) {
    const char* p = s.c_str();
    const char* end = p + s.size();
    bool negative = false;
    if (p < end && *p == '-') {
        negative = true;
        ++p;
    }
    if (end - p < 3 || p[0] != 'P' || p[1] != 'T') {
        return false;
    }
    p += 2;
    uint64_t secs = 0;
    unsigned digits = 0;
    while (p < end && *p >= '0' && *p <= '9') {
        if (__builtin_mul_overflow(secs, 10u, &secs) || __builtin_add_overflow(secs, static_cast<unsigned>(*p - '0'),
                &secs)) {
            return false;
        }
        ++digits;
        ++p;
    }
    if (!digits) {
        return false;
    }
    int64_t us = 0;
    if (p < end && *p == '.') {
        ++p;
        if (!parseCsvFraction(p, end, us)) {
            return false;
        }
    }
    if (p == end || *p++ != 'S' || p != end) {
        return false;
    }
    // the magnitude must fit in an int64, including the most negative value
    uint64_t magnitude;
    if (__builtin_mul_overflow(secs, UINT64_C(1000000), &magnitude)
            || __builtin_add_overflow(magnitude, static_cast<uint64_t>(us), &magnitude)
            || magnitude > (negative ? UINT64_C(9223372036854775808) : static_cast<uint64_t>(INT64_MAX))) {
        return false;
    }
    out = negative ? static_cast<int64_t>(0 - magnitude) : static_cast<int64_t>(magnitude);
    return true;
}

namespace {

//! Buffered RFC 4180 CSV record reader that preserves LF, CR, and CRLF inside quoted fields
//! and reports unterminated quotes with their starting line and record number (qore#8507).

//! Returns true if a read of a CSV file that returned no data failed, false at the end of the file
/** libstdc++ sets badbit when the read() of the file fails (ex: \c EISDIR for a directory, \c EIO), but libc++ (the
    library of macOS) reports a failed read() as the end of the file (eofbit and failbit) and keeps its \c errno, so a
    read error is found by the \c errno of the read too; the caller sets \c errno to 0 before the read, and a read
    at the end of the file does not set it
*/
static bool csvReadFailed(const std::istream& stream, int read_errno) {
    return stream.bad() || read_errno;
}

class CsvRecordReader {
public:
    static constexpr size_t BufSize = 65536;
    //! Maximum single CSV field size (64 MiB) to bound memory on unterminated quotes or malformed streams (qore#8507)
    static constexpr size_t MaxFieldSize = 64 * 1024 * 1024;
    //! Fixed platform-independent per-field charge (32 bytes) applied toward MaxRecordSize so the record limit
    //! does not vary with sizeof(std::string) across C++ standard libraries (qore#8507)
    static constexpr size_t FieldOverheadBytes = 32;
    //! Maximum single CSV record size (128 MiB, counting field bytes plus FieldOverheadBytes per field)
    //! so a record with millions of small/empty fields cannot grow memory without bound (qore#8507)
    static constexpr size_t MaxRecordSize = 128 * 1024 * 1024;

    CsvRecordReader(std::istream& stream, const std::string& path, char sep, char quote)
            : stream(&stream), path(path), sep(sep), quote(quote), buf(std::make_unique<char[]>(BufSize)),
              buf_ptr(buf.get()) {
    }

    //! Zero-copy memory-buffer constructor for Pass 2 replay of non-seekable streams (qore#8522)
    CsvRecordReader(const char* data, size_t data_len, const std::string& path, char sep, char quote)
            : stream(nullptr), path(path), sep(sep), quote(quote), buf_ptr(data), len(data_len), eof(true) {
    }

    //! Returns the exact number of raw bytes consumed from the underlying stream so far
    int64_t bytesConsumed() const {
        return total_consumed;
    }

    //! Starts capturing all subsequent consumed raw bytes into \a out (for non-seekable Pass 1)
    void startCapture(std::string* out) {
        capture = out;
    }

    //! Limits total raw bytes read from the stream (for Pass 2 bounding on seekable files, qore#8522)
    void setByteLimit(int64_t limit) {
        byte_limit = limit;
    }

    //! Strips a UTF-8 BOM (EF BB BF) at offset 0 if present (qore#8507)
    /** @return true on success, false if a read error or cancellation occurred (\a *xsink is set)
    */
    bool skipUtf8Bom(ExceptionSink* xsink) {
        assert(total_consumed == 0 && pos == 0);
        while (len < 3 && stream && !eof) {
            if (qore_check_cancel(xsink, "reading CSV file")) {
                eof = true;
                return false;
            }
            errno = 0;
            stream->read(buf.get() + len, static_cast<std::streamsize>(BufSize - len));
            int saved_errno = errno;
            std::streamsize n = stream->gcount();
            if (n > 0) {
                len += static_cast<size_t>(n);
                continue;
            }
            if (csvReadFailed(*stream, saved_errno)) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "error reading CSV file '%s': %s", path.c_str(),
                    saved_errno ? strerror(saved_errno) : "I/O error");
                eof = true;
                return false;
            }
            eof = true;
            break;
        }
        if (len >= 3
                && static_cast<unsigned char>(buf_ptr[0]) == 0xEF
                && static_cast<unsigned char>(buf_ptr[1]) == 0xBB
                && static_cast<unsigned char>(buf_ptr[2]) == 0xBF) {
            consumeChar();
            consumeChar();
            consumeChar();
        }
        return true;
    }

    //! Reads one CSV record into \a fields.
    /** Returns true if a record (or empty line, with \a is_empty set to true) was read;
        returns false on clean EOF or on error (in which case \a *xsink is set).
    */
    bool readRecord(std::vector<std::string>& fields, bool& is_empty, ExceptionSink* xsink,
            bool strict_quotes = true) {
        fields.clear();
        is_empty = false;

        char c;
        if (!peekChar(c, xsink)) {
            return false;
        }
        ++record_num;

        // An unquoted empty line (\n, \r\n, or \r) is reported with is_empty = true so callers
        // can skip blank data lines while still treating "" (quoted empty string) as a 1-field row.
        if (c == '\n') {
            consumeChar();
            ++line_num;
            is_empty = true;
            return true;
        }
        if (c == '\r') {
            consumeChar();
            char next;
            if (peekChar(next, xsink)) {
                if (next == '\n') {
                    consumeChar();
                }
            } else if (*xsink) {
                return false;
            }
            ++line_num;
            is_empty = true;
            return true;
        }

        std::string field;
        size_t record_bytes = 0;
        bool in_quote = false;
        bool at_field_start = true;
        bool after_quote = false;
        int64_t quote_start_line = line_num;
        auto pushField = [&]() -> bool {
            if (record_bytes + FieldOverheadBytes > MaxRecordSize) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "CSV record exceeds maximum size of %zu bytes in file '%s' at line " QLLD " (record " QLLD ")",
                    MaxRecordSize, path.c_str(), static_cast<int64>(line_num), static_cast<int64>(record_num));
                return false;
            }
            record_bytes += FieldOverheadBytes;
            fields.push_back(std::move(field));
            field.clear();
            if (!stream && !(fields.size() & 0xFFFF) && qore_check_cancel(xsink, "reading CSV file")) {
                return false;
            }
            return true;
        };
        auto appendFieldChar = [&](char ch) -> bool {
            if (field.size() >= MaxFieldSize) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "CSV field exceeds maximum size of %zu bytes in file '%s' at line " QLLD " (record " QLLD ")",
                    MaxFieldSize, path.c_str(), static_cast<int64>(line_num), static_cast<int64>(record_num));
                return false;
            }
            if (record_bytes >= MaxRecordSize) {
                xsink->raiseException("DATAFRAME-IO-ERROR",
                    "CSV record exceeds maximum size of %zu bytes in file '%s' at line " QLLD " (record " QLLD ")",
                    MaxRecordSize, path.c_str(), static_cast<int64>(line_num), static_cast<int64>(record_num));
                return false;
            }
            if (!stream && !((field.size() + 1) & 0xFFFF) && qore_check_cancel(xsink, "reading CSV file")) {
                return false;
            }
            field += ch;
            ++record_bytes;
            return true;
        };
        while (true) {
            if (!nextChar(c, xsink)) {
                if (*xsink) {
                    return false;
                }
                if (in_quote) {
                    xsink->raiseException("DATAFRAME-IO-ERROR",
                        "unterminated quoted field in CSV file '%s' starting at line " QLLD " (record " QLLD ")",
                        path.c_str(), static_cast<int64>(quote_start_line), static_cast<int64>(record_num));
                    return false;
                }
                return pushField();
            }

            if (in_quote) {
                if (c == quote) {
                    char next;
                    if (peekChar(next, xsink)) {
                        if (next == quote) {
                            consumeChar();
                            if (!appendFieldChar(quote)) {
                                return false;
                            }
                        } else {
                            in_quote = false;
                            after_quote = true;
                        }
                    } else if (*xsink) {
                        return false;
                    } else {
                        in_quote = false;
                        after_quote = true;
                    }
                } else if (c == '\n') {
                    if (!appendFieldChar(c)) {
                        return false;
                    }
                    ++line_num;
                } else if (c == '\r') {
                    if (!appendFieldChar(c)) {
                        return false;
                    }
                    char next;
                    if (peekChar(next, xsink)) {
                        if (next == '\n') {
                            consumeChar();
                            if (!appendFieldChar('\n')) {
                                return false;
                            }
                        }
                    } else if (*xsink) {
                        return false;
                    }
                    ++line_num;
                } else {
                    if (!appendFieldChar(c)) {
                        return false;
                    }
                }
            } else {
                if (c == quote && at_field_start) {
                    in_quote = true;
                    at_field_start = false;
                    quote_start_line = line_num;
                } else if (c == sep) {
                    if (!pushField()) {
                        return false;
                    }
                    at_field_start = true;
                    after_quote = false;
                } else if (c == '\n') {
                    ++line_num;
                    return pushField();
                } else if (c == '\r') {
                    char next;
                    if (peekChar(next, xsink)) {
                        if (next == '\n') {
                            consumeChar();
                        }
                    } else if (*xsink) {
                        return false;
                    }
                    ++line_num;
                    return pushField();
                } else if (after_quote) {
                    if (strict_quotes) {
                        xsink->raiseException("DATAFRAME-IO-ERROR",
                            "unexpected character after closing quote in CSV file '%s' at line " QLLD " (record " QLLD ")",
                            path.c_str(), static_cast<int64>(line_num), static_cast<int64>(record_num));
                        return false;
                    }
                    if (!appendFieldChar(c)) {
                        return false;
                    }
                    after_quote = false;
                } else {
                    if (!appendFieldChar(c)) {
                        return false;
                    }
                    at_field_start = false;
                }
            }
        }
    }

private:
    bool fillBuffer(ExceptionSink* xsink) {
        if (!stream || eof) {
            return false;
        }
        if (qore_check_cancel(xsink, "reading CSV file")) {
            eof = true;
            return false;
        }
        size_t to_read = BufSize;
        if (byte_limit >= 0) {
            int64_t remaining = byte_limit - total_read;
            if (remaining <= 0) {
                eof = true;
                return false;
            }
            if (remaining < static_cast<int64_t>(to_read)) {
                to_read = static_cast<size_t>(remaining);
            }
        }
        errno = 0;
        stream->read(buf.get(), static_cast<std::streamsize>(to_read));
        int saved_errno = errno;
        std::streamsize n = stream->gcount();
        if (n > 0) {
            total_read += static_cast<int64_t>(n);
            pos = 0;
            len = static_cast<size_t>(n);
            return true;
        }
        if (csvReadFailed(*stream, saved_errno)) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "error reading CSV file '%s': %s", path.c_str(),
                saved_errno ? strerror(saved_errno) : "I/O error");
            eof = true;
            return false;
        }
        eof = true;
        return false;
    }

    bool peekChar(char& c, ExceptionSink* xsink) {
        if (pos >= len && !fillBuffer(xsink)) {
            return false;
        }
        c = buf_ptr[pos];
        return true;
    }

    void consumeChar() {
        assert(pos < len);
        if (capture) {
            capture->push_back(buf_ptr[pos]);
        }
        ++pos;
        ++total_consumed;
    }

    bool nextChar(char& c, ExceptionSink* xsink) {
        if (!peekChar(c, xsink)) {
            return false;
        }
        consumeChar();
        return true;
    }

    std::istream* stream;
    const std::string& path;
    char sep;
    char quote;
    std::unique_ptr<char[]> buf;
    const char* buf_ptr = nullptr;
    size_t pos = 0;
    size_t len = 0;
    bool eof = false;
    int64_t total_consumed = 0;
    int64_t total_read = 0;
    int64_t byte_limit = -1;
    std::string* capture = nullptr;
    int64_t record_num = 0;
    int64_t line_num = 1;
};

} // anonymous namespace

//! Try to parse a string as int64; returns true on success.
//! If \a overflowed is non-null, sets \c *overflowed to true when the entire string is a valid
//! base-10 integer that overflows int64 (ERANGE) (qore#8522).
static bool tryParseInt(const std::string& s, int64_t& out, bool* overflowed = nullptr) {
    if (overflowed) {
        *overflowed = false;
    }
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    long long val = strtoll(s.c_str(), &end, 10);
    if (end != s.c_str() + s.size() || end == s.c_str()) {
        return false;
    }
    if (errno == ERANGE) {
        if (overflowed) {
            *overflowed = true;
        }
        return false;
    }
    if (errno != 0) {
        return false;
    }
    out = (int64_t)val;
    return true;
}

#ifdef QORE_DF_HAVE_USELOCALE
//! Returns the C locale, or (locale_t)0 if it cannot be created
/** Created once and deliberately never freed, as in the Qore library (q_strtod()): using a freed locale_t is
    undefined behavior, and no point after the last CSV file was read is known.  The operating system reclaims it at
    process exit.
*/
static locale_t getClassicLocale() {
    static locale_t classic = newlocale(LC_ALL_MASK, "C", (locale_t)0);
    return classic;
}
#endif

//! Installs the C locale in the current thread while it exists
/** The C library functions that parse numbers with the decimal point of the locale use \c '.' while it is installed,
    whatever locale an embedding application or a module has set with \c setlocale() (qore#8471), as
    QoreClassicLocaleHelper does in the Qore library (qore#8421).
*/
class DataFrameClassicLocaleHelper {
public:
    DLLLOCAL DataFrameClassicLocaleHelper() {
#ifdef QORE_DF_HAVE_USELOCALE
        locale_t classic = getClassicLocale();
        if (classic != (locale_t)0) {
            prev = uselocale(classic);
            assert(prev != (locale_t)0);
        }
#endif
    }

    DLLLOCAL ~DataFrameClassicLocaleHelper() {
#ifdef QORE_DF_HAVE_USELOCALE
        if (prev != (locale_t)0) {
            uselocale(prev);
        }
#endif
    }

    DLLLOCAL DataFrameClassicLocaleHelper(const DataFrameClassicLocaleHelper&) = delete;
    DLLLOCAL DataFrameClassicLocaleHelper& operator=(const DataFrameClassicLocaleHelper&) = delete;

private:
#ifdef QORE_DF_HAVE_USELOCALE
    //! the locale of the thread before, or (locale_t)0 if none was installed
    locale_t prev = (locale_t)0;
#endif
};

//! Try to parse a string as double; returns true on success
/** The text is parsed as \c strtod() parses it in the C locale: the decimal point is always \c '.', whatever the
    numeric locale of the process (qore#8471); q_strtod() is not used, as it does not return the end of the number,
    and a field is a float only if all of it is one.

    A value whose magnitude is below the smallest normal double is a float: \c strtod() sets \c ERANGE for it, but
    returns the nearest double, which is a subnormal value (such as \c "5e-324", which writeCSV() writes for the
    smallest one) or zero (qore#8491); a value that is too large for a double is not one.
*/
static bool tryParseFloat(const std::string& s, double& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    double val;
    int err;
    {
        DataFrameClassicLocaleHelper classic;
        errno = 0;
        val = strtod(s.c_str(), &end);
        // read before the locale is restored, which may set errno
        err = errno;
    }
    if ((err != 0 && (err != ERANGE || !std::isfinite(val))) || end != s.c_str() + s.size() || end == s.c_str()) {
        return false;
    }
    // the sign of a NaN is kept, as writeCSV() writes it ("-nan"): the strtod() of musl returns a NaN without its
    // sign, while that of glibc and macOS keep it (qore#8491); the sign follows the whitespace that strtod() skips,
    // the characters for which isspace() is true in the C locale
    if (std::isnan(val)) {
        size_t i = s.find_first_not_of(" \t\n\v\f\r");
        // strtod() read a number, so a character that is not whitespace precedes the end
        assert(i != std::string::npos);
        if (s[i] == '-') {
            val = std::copysign(val, -1.0);
        }
    }
    out = val;
    return true;
}

//! Check if a string represents a null/missing value
static bool isNullString(const std::string& s, const std::string& null_string) {
    if (s.empty()) {
        return true;
    }
    if (!null_string.empty() && s == null_string) {
        return true;
    }
    if (s == "NA" || s == "N/A" || s == "null" || s == "NULL" || s == "None") {
        return true;
    }
    return false;
}

//! The type of a column of a CSV file, as inferred from its fields
struct CsvColumnType {
    ColumnType type;
    //! true for a date column of durations
    bool duration = false;
};

//! Largest integer magnitude exactly representable in IEEE 754 binary64 (2^53)
static constexpr int64_t MaxExactDoubleInt = INT64_C(1) << 53;

//! Incremental column type inference state across all rows of a CSV file (qore#8522)
/** A column of integers is an int column, of integers (within +/-2^53) and floats a float column, of the ISO-8601
    dates that writeCSV() writes a date column, of the ISO-8601 durations in seconds that it writes a date column of
    durations (qore#8502), of the texts "true" and "false" that writeCSV() writes for a boolean a boolean column
    (qore#8506), and any other column is a string column; null values are left out.
*/
struct CsvColumnInference {
    bool all_int = true;
    bool all_float = true;
    bool all_date = true;
    bool all_duration = true;
    bool all_bool = true;
    bool has_non_null = false;
    //! true if an int64 with |v| > 2^53 was seen (cannot widen to float64 without losing precision)
    bool has_imprecise_int = false;

    //! Returns true once no typed candidate remains (column has widened to STRING)
    bool isString() const {
        return !all_int && !all_float && !all_date && !all_duration && !all_bool;
    }

    //! Observes a single raw field value
    void observe(const std::string& v, const std::string& null_string) {
        if (isString() || isNullString(v, null_string)) {
            return;
        }
        has_non_null = true;

        int64_t ival;
        if (all_int || (all_float && !has_imprecise_int)) {
            bool int_overflow = false;
            if (tryParseInt(v, ival, &int_overflow)) {
                if (ival < -MaxExactDoubleInt || ival > MaxExactDoubleInt) {
                    has_imprecise_int = true;
                }
            } else {
                all_int = false;
                if (int_overflow) {
                    // An integer outside int64 range exceeds +/-2^53 and cannot widen to float64 without
                    // losing precision (qore#8522)
                    has_imprecise_int = true;
                }
            }
        }
        double fval;
        if (all_float && !tryParseFloat(v, fval)) {
            all_float = false;
        }
        if (!all_int && has_imprecise_int) {
            all_float = false;
        }
        if (all_date && !tryParseCsvDate(v, ival)) {
            all_date = false;
        }
        if (all_duration && !tryParseCsvDuration(v, ival)) {
            all_duration = false;
        }
        bool bval;
        if (all_bool && !tryParseCsvBool(v, bval)) {
            all_bool = false;
        }
    }

    //! Resolves the final inferred column type after observing all rows
    CsvColumnType finalize() const {
        if (!has_non_null) {
            return {ColumnType::FLOAT64};  // all null -> default to float
        }
        if (all_int) {
            return {ColumnType::INT64};
        }
        if (all_float) {
            return {ColumnType::FLOAT64};
        }
        if (all_date) {
            return {ColumnType::DATE};
        }
        if (all_duration) {
            return {ColumnType::DATE, true};
        }
        if (all_bool) {
            return {ColumnType::BOOL};
        }
        return {ColumnType::STRING};
    }
};

// Ensure Eigen VectorXd has capacity for at least n elements (doubling strategy)
static void ensureFloatCapacity(Eigen::VectorXd& vec, int64_t needed) {
    if (needed <= vec.size()) {
        return;
    }
    int64_t new_cap = vec.size() * 2;
    if (new_cap < needed) {
        new_cap = needed;
    }
    if (new_cap < 64) {
        new_cap = 64;
    }
    vec.conservativeResize(new_cap);
}

// Helper: append a parsed field value to column storage
static void appendFieldToColumn(ColumnData& cd, const std::string& field,
        const std::string& null_string) {
    int64_t idx = cd.n_rows;
    ++cd.n_rows;
    cd.null_mask.push_back(0);

    if (isNullString(field, null_string)) {
        cd.null_mask[idx] = 1;
        switch (cd.type) {
            case ColumnType::INT64:
                cd.int_data.push_back(0);
                break;
            case ColumnType::FLOAT64:
                ensureFloatCapacity(cd.float_data, cd.n_rows);
                cd.float_data(idx) = std::numeric_limits<double>::quiet_NaN();
                break;
            case ColumnType::STRING:
                cd.str_data.emplace_back();
                break;
            case ColumnType::BOOL:
                cd.bool_data.push_back(0);
                break;
            case ColumnType::DATE:
                cd.date_data.push_back(0);
                break;
            default:
                break;
        }
        return;
    }

    // defensive fallback if a field unexpectedly fails to parse in Pass 2 (for example, if the file was
    // modified in place between Pass 1 and Pass 2): store a null cell with the type's null sentinel
    switch (cd.type) {
        case ColumnType::INT64: {
            int64_t val;
            if (!tryParseInt(field, val)) {
                cd.null_mask[idx] = 1;
                val = 0;
            }
            cd.int_data.push_back(val);
            break;
        }
        case ColumnType::FLOAT64: {
            double val;
            if (!tryParseFloat(field, val)) {
                cd.null_mask[idx] = 1;
                val = std::numeric_limits<double>::quiet_NaN();
            }
            ensureFloatCapacity(cd.float_data, cd.n_rows);
            cd.float_data(idx) = val;
            break;
        }
        case ColumnType::STRING:
            cd.str_data.push_back(field);
            break;
        case ColumnType::BOOL: {
            // only the texts that writeCSV() writes are boolean values: any other field is null (qore#8506)
            bool bval = false;
            if (!tryParseCsvBool(field, bval)) {
                cd.null_mask[idx] = 1;
            }
            cd.bool_data.push_back(bval ? 1 : 0);
            break;
        }
        case ColumnType::DATE: {
            int64_t val = 0;
            if (!(cd.isDuration() ? tryParseCsvDuration(field, val) : tryParseCsvDate(field, val))) {
                cd.null_mask[idx] = 1;
                val = 0;
            }
            cd.date_data.push_back(val);
            break;
        }
        default:
            break;
    }
}

#ifdef DEBUG
// never destroyed: code run at exit can set or clear the hook (#8548; a std::mutex is destroyed at exit with libc++)
static QoreNeverDestroyed<std::mutex> g_csv_pass1_hook_mtx_storage;
static std::mutex& g_csv_pass1_hook_mtx = g_csv_pass1_hook_mtx_storage.value;
static ResolvedCallReferenceNode* g_csv_pass1_hook = nullptr;

QoreValue f_dbg_csv_set_pass1_hook(const QoreListNode* params, RuntimeConfig& rc, ExceptionSink* xsink) {
    if (!qore_sandbox_allows_uncontrolled_apis(QoreSandboxManagerHelper::Policy)) {
        xsink->raiseException("SANDBOX-ACCESS-ERROR",
            "DataFrame::dbg_csv_set_pass1_hook() is not allowed under sandbox lockdown");
        return QoreValue();
    }
    QoreValue v = get_param_value(params, 0);
    ResolvedCallReferenceNode* new_cb = nullptr;
    if (!v.isNullOrNothing()) {
        new_cb = v.get<ResolvedCallReferenceNode>();
        new_cb->ref();
    }
    ResolvedCallReferenceNode* old_cb = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_csv_pass1_hook_mtx);
        old_cb = g_csv_pass1_hook;
        g_csv_pass1_hook = new_cb;
    }
    if (old_cb) {
        old_cb->deref(xsink);
    }
    return QoreValue();
}

void df_csv_clear_debug_hooks() {
    ResolvedCallReferenceNode* old_cb = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_csv_pass1_hook_mtx);
        old_cb = g_csv_pass1_hook;
        g_csv_pass1_hook = nullptr;
    }
    if (old_cb) {
        ExceptionSink xsink;
        old_cb->deref(&xsink);
    }
}
#endif

QoreDataFrame* QoreDataFrame::readCSV(const std::string& path, const QoreHashNode* options,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "reading CSV file")) {
        return nullptr;
    }

    // Parse options
    char sep = ',';
    char quote_char = '"';
    bool has_header = true;
    std::string null_string;
    int skip_rows = 0;
    int64_t max_rows = -1;

    if (options) {
        QoreValue v = options->getKeyValue("separator");
        std::string s;
        if (getDataFrameString(v, s) && !s.empty()) {
            sep = s[0];
        }
        v = options->getKeyValue("quote_char");
        if (getDataFrameString(v, s) && !s.empty()) {
            quote_char = s[0];
        }
        v = options->getKeyValue("header");
        if (!v.isNullOrNothing()) {
            has_header = v.getAsBool();
        }
        v = options->getKeyValue("null_string");
        if (v.getType() == NT_STRING) {
            // the fields are compared in the default encoding, in which they are read; a string that it cannot
            // represent raises DATAFRAME-ENCODING-ERROR (qore#6100)
            // a short string is stored in the value, with no string node
            QoreStringDataHelper str(v);
            std::string utf8;
            if (dataFrameUtf8Bytes(str.c_str(), str.size(), str.getEncoding(), utf8, xsink)
                    || dataFrameDefaultString(utf8, null_string, xsink)) {
                return nullptr;
            }
        }
        v = options->getKeyValue("skip_rows");
        if (!v.isNullOrNothing()) {
            skip_rows = (int)v.getAsBigInt();
        }
        v = options->getKeyValue("max_rows");
        if (!v.isNullOrNothing()) {
            max_rows = v.getAsBigInt();
        }
    }

    if (sep == '\r' || sep == '\n') {
        xsink->raiseException("DATAFRAME-OPTION-ERROR", "CSV separator cannot be CR or LF");
        return nullptr;
    }
    if (quote_char == '\r' || quote_char == '\n') {
        xsink->raiseException("DATAFRAME-OPTION-ERROR", "CSV quote_char cannot be CR or LF");
        return nullptr;
    }
    if (sep == quote_char) {
        xsink->raiseException("DATAFRAME-OPTION-ERROR", "CSV separator and quote_char must be different");
        return nullptr;
    }

    // the file is read on behalf of the calling program, so its sandbox must allow it
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_READ, xsink)) {
        return nullptr;
    }

    // Open file with O_CLOEXEC and moved off standard descriptors 0-2 (qore#8639);
    // QoreFdIStream opens in binary mode on Windows, preserving embedded CR/CRLF verbatim.
    QoreFdIStream file(path);
    if (!file.is_open()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot open file '%s': %s", path.c_str(), strerror(file.getErrno()));
        return nullptr;
    }

    // Detect seekability before CsvRecordReader buffers chunks from the stream
    std::streampos initial_pos = file.tellg();
    bool seekable = (initial_pos != std::streampos(-1));

    CsvRecordReader reader(file, path, sep, quote_char);
    if (!reader.skipUtf8Bom(xsink)) {
        return nullptr;
    }
    std::vector<std::string> tmp_fields;
    bool is_empty = false;

    // Skip rows (counting CSV records, including any with quoted newlines; preamble lines are not
    // parsed with strict post-closing-quote validation so lines like '"Report" generated ...' are skipped)
    for (int i = 0; i < skip_rows; ++i) {
        if (!reader.readRecord(tmp_fields, is_empty, xsink, /*strict_quotes=*/false)) {
            if (*xsink) {
                return nullptr;
            }
            break;
        }
    }

    // Read header
    std::vector<std::string> col_names;
    if (has_header) {
        if (!reader.readRecord(col_names, is_empty, xsink)) {
            if (*xsink) {
                return nullptr;
            }
            return new QoreDataFrame();  // empty file
        }
    }

    // --- Streaming two-pass approach (qore#8522) ---
    // Pass 1: Infer column types across all records read (up to max_rows), skipping nulls so a long null prefix
    // never loses typed data and a later non-matching value widens the column type rather than dropping data.
    // For seekable files this uses O(num_cols) memory; for non-seekable streams (e.g., pipes/FIFOs) raw data
    // bytes are captured during Pass 1 and re-parsed zero-copy in Pass 2.
    int64_t data_start_offset = reader.bytesConsumed();
    std::string buffered_bytes;
    if (!seekable) {
        reader.startCapture(&buffered_bytes);
    }

    size_t num_cols = 0;
    std::vector<CsvColumnInference> inferences;
    const std::string empty_field;
    int64_t rows_seen = 0;
    bool pass1_complete = true;

    while (max_rows < 0 || rows_seen < max_rows) {
        if ((rows_seen % 10000) == 0 && rows_seen > 0) {
            if (qore_check_cancel(xsink, "reading CSV file")) {
                return nullptr;
            }
        }
        if (!reader.readRecord(tmp_fields, is_empty, xsink)) {
            if (*xsink) {
                return nullptr;
            }
            break;
        }
        if (is_empty) {
            continue;
        }

        if (rows_seen == 0) {
            num_cols = tmp_fields.size();
            if (col_names.empty()) {
                for (size_t c = 0; c < num_cols; ++c) {
                    col_names.push_back("col_" + std::to_string(c));
                }
            }
            if (num_cols > col_names.size()) {
                num_cols = col_names.size();
            }
            inferences.resize(num_cols);
        }

        bool all_string = true;
        for (size_t c = 0; c < num_cols; ++c) {
            const std::string& field = (c < tmp_fields.size()) ? tmp_fields[c] : empty_field;
            inferences[c].observe(field, null_string);
            if (!inferences[c].isString()) {
                all_string = false;
            }
        }
        ++rows_seen;

        if (seekable && all_string && num_cols > 0) {
            // Every column has already widened to STRING; no further inference needed on seekable files
            pass1_complete = false;
            break;
        }
    }

    if (rows_seen == 0) {
        return new QoreDataFrame();
    }
    int64_t pass1_end_offset = reader.bytesConsumed();

    assert(inferences.size() == num_cols);
    std::vector<CsvColumnType> types(num_cols);
    for (size_t c = 0; c < num_cols; ++c) {
        types[c] = inferences[c].finalize();
    }

    // Pass 2: Create column storage and populate from file (or buffered_bytes if non-seekable)
    std::unique_ptr<QoreDataFrame> df(new QoreDataFrame());
    const size_t initial_reserve = static_cast<size_t>(rows_seen);
    for (size_t c = 0; c < num_cols; ++c) {
        auto cd = std::make_shared<ColumnData>();
        cd->type = types[c].type;
        cd->n_rows = 0;
        cd->null_mask.reserve(initial_reserve);
        if (types[c].duration) {
            dataFrameSetDurationSchema(*cd);
        }
        switch (types[c].type) {
            case ColumnType::INT64:
                cd->int_data.reserve(initial_reserve);
                break;
            case ColumnType::FLOAT64:
                ensureFloatCapacity(cd->float_data, rows_seen);
                break;
            case ColumnType::STRING:
                cd->str_data.reserve(initial_reserve);
                break;
            case ColumnType::BOOL:
                cd->bool_data.reserve(initial_reserve);
                break;
            case ColumnType::DATE:
                cd->date_data.reserve(initial_reserve);
                break;
            default:
                break;
        }
        Column col;
        col.name = col_names[c];
        col.data = std::move(cd);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    if (!seekable) {
        CsvRecordReader mem_reader(buffered_bytes.data(), buffered_bytes.size(), path, sep, quote_char);
        int64_t rows_read = 0;
        while (rows_read < rows_seen) {
            if ((rows_read % 10000) == 0 && rows_read > 0) {
                if (qore_check_cancel(xsink, "reading CSV file")) {
                    return nullptr;
                }
            }
            if (!mem_reader.readRecord(tmp_fields, is_empty, xsink)) {
                if (*xsink) {
                    return nullptr;
                }
                break;
            }
            if (is_empty) {
                continue;
            }
            for (size_t c = 0; c < num_cols; ++c) {
                const std::string& field = (c < tmp_fields.size()) ? tmp_fields[c] : empty_field;
                appendFieldToColumn(*df->columns[c].data, field, null_string);
            }
            ++rows_read;
        }
        buffered_bytes.clear();
        buffered_bytes.shrink_to_fit();
    } else {
#ifdef DEBUG
        {
            ResolvedCallReferenceNode* cb = nullptr;
            {
                std::lock_guard<std::mutex> lk(g_csv_pass1_hook_mtx);
                cb = g_csv_pass1_hook;
                g_csv_pass1_hook = nullptr;
            }
            if (cb) {
                ValueHolder rv(cb->execValue(nullptr, xsink), xsink);
                cb->deref(xsink);
                if (*xsink) {
                    return nullptr;
                }
            }
        }
#endif
        file.clear();
        errno = 0;
        std::streampos cur_pos = file.tellg();
        int saved_errno = errno;
        if (cur_pos == std::streampos(-1)) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "cannot determine position in file '%s': %s", path.c_str(),
                saved_errno ? strerror(saved_errno) : "I/O error");
            return nullptr;
        }
        std::streamoff delta = static_cast<std::streamoff>(data_start_offset) - (cur_pos - initial_pos);
        errno = 0;
        file.seekg(delta, std::ios::cur);
        saved_errno = errno;
        if (!file) {
            xsink->raiseException("DATAFRAME-IO-ERROR",
                "cannot seek file '%s': %s", path.c_str(),
                saved_errno ? strerror(saved_errno) : "I/O error");
            return nullptr;
        }

        // Bound Pass 2 to the rows Pass 1 inspected when Pass 1 reached EOF, so rows appended
        // concurrently between passes cannot produce silent nulls in typed columns (qore#8522)
        int64_t pass2_limit = max_rows;
        if (pass1_complete && (pass2_limit < 0 || rows_seen < pass2_limit)) {
            pass2_limit = rows_seen;
        }

        CsvRecordReader reader2(file, path, sep, quote_char);
        if (pass1_complete) {
            // Also cap raw bytes to Pass 1's exact end offset so a concurrent append to a partial final
            // line without a trailing newline cannot corrupt the last cell into a silent null (qore#8522)
            reader2.setByteLimit(pass1_end_offset - data_start_offset);
        }
        int64_t rows_read = 0;
        while (pass2_limit < 0 || rows_read < pass2_limit) {
            // Periodic cancellation check every 10K rows
            if ((rows_read % 10000) == 0 && rows_read > 0) {
                if (qore_check_cancel(xsink, "reading CSV file")) {
                    return nullptr;
                }
            }
            if (!reader2.readRecord(tmp_fields, is_empty, xsink)) {
                if (*xsink) {
                    return nullptr;
                }
                break;
            }
            if (is_empty) {
                continue;
            }

            for (size_t c = 0; c < num_cols; ++c) {
                const std::string& field = (c < tmp_fields.size()) ? tmp_fields[c] : empty_field;
                appendFieldToColumn(*df->columns[c].data, field, null_string);
            }
            ++rows_read;
        }
    }
    file.close();

    // Trim over-allocated Eigen float vectors to actual size
    for (auto& col : df->columns) {
        if (col.data->type == ColumnType::FLOAT64
                && col.data->float_data.size() > col.data->n_rows) {
            col.data->float_data.conservativeResize(col.data->n_rows);
        }
    }

    // the fields are read in the default encoding, and the string cells are in UTF-8, so the string cells are
    // converted after they are read unless the default encoding is UTF-8, which reads them with no conversion
    if (QCS_DEFAULT != QCS_UTF8) {
        for (auto& col : df->columns) {
            if (col.data->type != ColumnType::STRING) {
                continue;
            }
            for (int64_t i = 0; i < col.data->n_rows; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting CSV string fields")) {
                    return nullptr;
                }
                if (col.data->isNull(i)) {
                    continue;
                }
                std::string& cell = col.data->str_data[i];
                std::string utf8;
                if (dataFrameConvertUtf8Bytes(cell.data(), cell.size(), QCS_DEFAULT, utf8, xsink)) {
                    return nullptr;
                }
                cell = std::move(utf8);
            }
        }
    }

    // Set final row count from first column
    df->n_rows = df->columns.empty() ? 0 : df->columns[0].data->n_rows;
    return df.release();
}

//! The output file of writeCSV(): a temporary file in the directory of the target, renamed over it (qore#8509)
/** The file is written through a stream buffer of its own, which writes to the descriptor of a DataFrameAtomicFile
    and keeps the \c errno of a failed write, so that every write error (\c ENOSPC, \c EFBIG, \c EIO, ...) is raised
    with its text.  The target is replaced only by commit(); see DataFrameAtomicFile for the guarantees.
*/
class CsvOutputFile : public std::streambuf {
public:
    DLLLOCAL CsvOutputFile() : file(".dataframe-csv-tmp-"), buf(BufSize) {
        setp(buf.data(), buf.data() + buf.size());
    }

    CsvOutputFile(const CsvOutputFile&) = delete;
    CsvOutputFile& operator=(const CsvOutputFile&) = delete;

    //! Opens the output file for the target path; the sandbox of the calling program has allowed writing the path
    /** @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int open(const std::string& path, ExceptionSink* xsink) {
        return file.open(path, xsink);
    }

    //! Raises the error of a failed write, if any
    /** @return 0 if no write failed, -1 if an exception was raised
    */
    DLLLOCAL int check(ExceptionSink* xsink) const {
        if (write_err) {
            return file.raiseError(xsink, "error writing file '%s'", write_err);
        }
        return 0;
    }

    //! Writes the rest of the file, syncs and closes it, and renames it over the target
    /** @return 0 for success, -1 if an exception was raised, and the target is then unchanged
    */
    DLLLOCAL int commit(ExceptionSink* xsink, bool sync) {
        if (flushBuf()) {
            return check(xsink);
        }
        return file.commit(xsink, sync);
    }

protected:
    DLLLOCAL int_type overflow(int_type ch) override {
        if (flushBuf()) {
            return traits_type::eof();
        }
        if (!traits_type::eq_int_type(ch, traits_type::eof())) {
            *pptr() = traits_type::to_char_type(ch);
            pbump(1);
        }
        return traits_type::not_eof(ch);
    }

    DLLLOCAL int sync() override {
        return flushBuf();
    }

private:
    static constexpr size_t BufSize = 65536;
    //! the file, which replaces the target when it is committed
    DataFrameAtomicFile file;
    //! the buffer of the stream
    std::vector<char> buf;
    //! the errno of the first failed write
    int write_err = 0;

    //! Writes the buffer to the file
    /** @return 0 for success, -1 if a write failed (write_err has its errno)
    */
    DLLLOCAL int flushBuf() {
        if (write_err) {
            return -1;
        }
        const char* p = pbase();
        size_t len = pptr() - pbase();
        while (len) {
            ssize_t rc = ::write(file.getFd(), p, len);
            if (rc < 0) {
                if (errno == EINTR) {
                    continue;
                }
                write_err = errno;
                return -1;
            }
            p += rc;
            len -= static_cast<size_t>(rc);
        }
        setp(buf.data(), buf.data() + buf.size());
        return 0;
    }
};

//! Writes the text of a string field, which is in the default encoding, quoted if it must be
/** @param only_field true if the field is the only field of its row: an empty field is then quoted, as readCSV()
    skips an empty line (qore#8491)
*/
static void writeCsvText(std::ostream& file, const std::string& s, char sep, char quote_char, bool only_field) {
    if (s.find(sep) != std::string::npos
            || s.find(quote_char) != std::string::npos
            || s.find('\n') != std::string::npos
            || s.find('\r') != std::string::npos) {
        file << quote_char;
        for (char ch : s) {
            if (ch == quote_char) {
                file << quote_char << quote_char;
            } else {
                file << ch;
            }
        }
        file << quote_char;
    } else if (s.empty() && only_field) {
        file << quote_char << quote_char;
    } else {
        file << s;
    }
}

//! Writes the text of a UTF-8 string in the default encoding of the CSV file
/** @return 0 for success, -1 if a DATAFRAME-ENCODING-ERROR exception was raised
*/
static int writeCsvUtf8Text(std::ostream& file, const std::string& utf8, char sep, char quote_char, bool only_field,
        ExceptionSink* xsink) {
    if (QCS_DEFAULT == QCS_UTF8) {
        writeCsvText(file, utf8, sep, quote_char, only_field);
        return 0;
    }
    std::string converted;
    if (dataFrameConvertFromUtf8(utf8, QCS_DEFAULT, converted, xsink)) {
        return -1;
    }
    writeCsvText(file, converted, sep, quote_char, only_field);
    return 0;
}

//! Checks that a value of a column that holds any value can be written to a CSV file (qore#8501)
/** Called for every value before the file is opened, so that a value that cannot be written leaves a file that exists
    at the path as it was and creates no file.

    @return 0 if the value can be written, -1 if a DATAFRAME-IO-ERROR exception was raised for a value of a type that
    cannot be written (a binary, a list, a hash, an object, ...) or a DATAFRAME-DATE-RANGE-ERROR exception for a date
    outside the range of a date cell
*/
static int checkCsvAutoValue(QoreValue v, const std::string& col, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
        case NT_INT:
        case NT_FLOAT:
        case NT_BOOLEAN:
        case NT_STRING:
        case NT_CHAR:
        case NT_NUMBER:
            return 0;
        case NT_DATE: {
            int64_t micros;
            return dataFrameDateMicros(v.get<const DateTimeNode>(), micros, xsink);
        }
        default:
            break;
    }
    xsink->raiseException("DATAFRAME-IO-ERROR", "column '%s' has a value of type '%s', which cannot be written to a "
        "CSV file", col.c_str(), v.getFullTypeName());
    return -1;
}

//! Writes a value of a column that holds any value (qore#8501)
/** An integer, a float, a boolean, an absolute date, a duration and a string are written as the cells of a column of
    their type are written, a character as a string, an arbitrary-precision number with all its digits, and a null
    value as an empty field.  checkCsvAutoValue() has checked the value before the file was opened.

    @return 0 for success, -1 if an exception was raised
*/
static int writeCsvAutoValue(std::ostream& file, QoreValue v, char sep, char quote_char, bool only_field,
        const std::string& col, ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
            if (only_field) {
                file << quote_char << quote_char;
            }
            return 0;
        case NT_INT: {
            int64 iv = v.getAsBigInt();
            if (sep == ',' && quote_char == '"') {
                file << iv;
            } else {
                char buf[32];
                int n = snprintf(buf, sizeof(buf), QLLD, iv);
                writeCsvScalar(file, buf, static_cast<size_t>(n), sep, quote_char);
            }
            return 0;
        }
        case NT_FLOAT: {
            char buf[CsvFloatBufSize];
            writeCsvScalar(file, buf, formatCsvFloat(buf, v.getAsFloat()), sep, quote_char);
            return 0;
        }
        case NT_BOOLEAN: {
            bool bv = v.getAsBool();
            writeCsvScalar(file, bv ? "true" : "false", bv ? 4 : 5, sep, quote_char);
            return 0;
        }
        case NT_DATE: {
            const DateTimeNode* dt = v.get<const DateTimeNode>();
            int64_t micros;
            if (dataFrameDateMicros(dt, micros, xsink)) {
                return -1;
            }
            writeCsvDate(file, micros, dt->isRelative(), sep, quote_char);
            return 0;
        }
        case NT_STRING:
        case NT_CHAR:
        case NT_NUMBER: {
            std::string utf8;
            if (dataFrameUtf8String(v, utf8, xsink)) {
                return -1;
            }
            return writeCsvUtf8Text(file, utf8, sep, quote_char, only_field, xsink);
        }
        default:
            break;
    }
    // checkCsvAutoValue() raises the exception for such a value before the file is opened
    assert(false);
    xsink->raiseException("DATAFRAME-IO-ERROR", "column '%s' has a value of type '%s', which cannot be written to a "
        "CSV file", col.c_str(), v.getFullTypeName());
    return -1;
}

void QoreDataFrame::writeCSV(const std::string& path,
        const QoreHashNode* options, ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "writing CSV file")) {
        return;
    }

    // Parse options
    char sep = ',';
    char quote_char = '"';
    bool sync = true;
    if (options) {
        QoreValue v = options->getKeyValue("separator");
        std::string s;
        if (getDataFrameString(v, s) && !s.empty()) {
            sep = s[0];
        }
        v = options->getKeyValue("quote_char");
        if (getDataFrameString(v, s) && !s.empty()) {
            quote_char = s[0];
        }
        v = options->getKeyValue("sync");
        if (!v.isNullOrNothing()) {
            sync = v.getAsBool();
        }
    }

    if (sep == '\r' || sep == '\n') {
        xsink->raiseException("DATAFRAME-OPTION-ERROR", "CSV separator cannot be CR or LF");
        return;
    }
    if (quote_char == '\r' || quote_char == '\n') {
        xsink->raiseException("DATAFRAME-OPTION-ERROR", "CSV quote_char cannot be CR or LF");
        return;
    }
    if (sep == quote_char) {
        xsink->raiseException("DATAFRAME-OPTION-ERROR", "CSV separator and quote_char must be different");
        return;
    }

    // the file is written on behalf of the calling program, so its sandbox must allow it
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
        return;
    }

    std::lock_guard<std::mutex> lk(mtx);

    // the values of the columns that hold any value are checked before the file is opened, so that a value that
    // cannot be written leaves a file that exists at the path as it was and creates no file (qore#8501)
    for (const Column& col : columns) {
        const ColumnData& cd = *col.data;
        if (cd.type != ColumnType::AUTO) {
            continue;
        }
        for (int64_t r = 0; r < n_rows; ++r) {
            if (!cd.isNull(r) && checkCsvAutoValue(cd.auto_data[r], col.name, xsink)) {
                return;
            }
        }
    }

    // the file is written to a temporary file that replaces the target only when it was written completely, so that
    // the target is left unchanged by any error (qore#8509)
    CsvOutputFile out;
    if (out.open(path, xsink)) {
        return;
    }
    std::ostream file(&out);
    // numbers are written in the classic locale: a global C++ locale that an embedding application or a module has
    // set with std::locale::global() must not change their decimal point or group their digits (qore#8471)
    file.imbue(std::locale::classic());

    // an empty field that is the only field of its row is quoted, as readCSV() skips an empty line (qore#8491)
    bool only_field = columns.size() == 1;

    // Write header (quoting column names containing separator, quote, LF, or CR)
    for (size_t c = 0; c < columns.size(); ++c) {
        if (c > 0) {
            file << sep;
        }
        writeCsvText(file, columns[c].name, sep, quote_char, only_field);
    }
    file << "\n";

    // Write rows
    for (int64_t r = 0; r < n_rows; ++r) {
        // a write error is raised as soon as it is found; a cancellation leaves the target unchanged
        if (!(r % 100) && (out.check(xsink) || (r && qore_check_cancel(xsink, "writing CSV file")))) {
            return;
        }
        for (size_t c = 0; c < columns.size(); ++c) {
            if (c > 0) {
                file << sep;
            }
            const ColumnData& cd = *columns[c].data;
            if (cd.isNull(r)) {
                // empty for null; the only field of a row is quoted, as readCSV() skips an empty line (qore#8491)
                if (only_field) {
                    file << quote_char << quote_char;
                }
                continue;
            }
            switch (cd.type) {
                case ColumnType::INT64:
                    if (sep == ',' && quote_char == '"') {
                        file << cd.int_data[r];
                    } else {
                        char buf[32];
                        int n = snprintf(buf, sizeof(buf), QLLD, static_cast<int64>(cd.int_data[r]));
                        writeCsvScalar(file, buf, static_cast<size_t>(n), sep, quote_char);
                    }
                    break;
                case ColumnType::FLOAT64: {
                    char buf[CsvFloatBufSize];
                    writeCsvScalar(file, buf, formatCsvFloat(buf, cd.float_data(r)), sep, quote_char);
                    break;
                }
                case ColumnType::STRING:
                    // a CSV file is in the default encoding, as are the column names in its header, and a string
                    // cell is in UTF-8
                    if (writeCsvUtf8Text(file, cd.str_data[r], sep, quote_char, only_field, xsink)) {
                        // the temporary file is removed and the target is unchanged; the encoding of a string is
                        // not checked before the file is opened, as that would convert every string twice
                        return;
                    }
                    break;
                case ColumnType::BOOL: {
                    bool bv = cd.bool_data[r];
                    writeCsvScalar(file, bv ? "true" : "false", bv ? 4 : 5, sep, quote_char);
                    break;
                }
                case ColumnType::DATE: {
                    // ISO-8601, which readCSV() reads back as a date (qore#8502)
                    writeCsvDate(file, cd.date_data[r], cd.isDuration(), sep, quote_char);
                    break;
                }
                case ColumnType::AUTO:
                    if (writeCsvAutoValue(file, cd.auto_data[r], sep, quote_char, only_field, columns[c].name, xsink)) {
                        // the temporary file is removed and the target is unchanged (an encoding error)
                        return;
                    }
                    break;
            }
        }
        file << "\n";
    }

    // the rest of the file is written, synced (unless the sync option is False) and closed, and it replaces the target
    file.flush();
    out.commit(xsink, sync);
}

} // namespace QoreDataFrameNS
