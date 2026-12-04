/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    df_csv.cpp

    CSV reader/writer implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "df_csv.h"

#include <qore/QoreSandboxManager.h>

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
#include <random>
#include <streambuf>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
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
static void writeCsvDate(std::ostream& file, int64_t micros, bool duration) {
    if (duration) {
        char buf[DataFrameDurationBufSize];
        file.write(buf, dataFrameFormatDuration(buf, micros));
    } else {
        char buf[CsvDateBufSize];
        file.write(buf, formatCsvDate(buf, micros));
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

//! Parse a single CSV line into fields, handling quoted fields
static std::vector<std::string> parseCsvLine(const std::string& line, char sep,
        char quote) {
    std::vector<std::string> fields;
    std::string field;
    bool in_quote = false;

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (in_quote) {
            if (c == quote) {
                // Check for escaped quote (doubled)
                if (i + 1 < line.size() && line[i + 1] == quote) {
                    field += quote;
                    ++i;
                } else {
                    in_quote = false;
                }
            } else {
                field += c;
            }
        } else {
            if (c == quote) {
                in_quote = true;
            } else if (c == sep) {
                fields.push_back(field);
                field.clear();
            } else {
                field += c;
            }
        }
    }
    fields.push_back(field);

    return fields;
}

//! Try to parse a string as int64; returns true on success
static bool tryParseInt(const std::string& s, int64_t& out) {
    if (s.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    long long val = strtoll(s.c_str(), &end, 10);
    if (errno != 0 || end != s.c_str() + s.size() || end == s.c_str()) {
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

//! The type of a column of a CSV file, as inferred from a sample of its fields
struct CsvColumnType {
    ColumnType type;
    //! true for a date column of durations
    bool duration = false;
};

//! Infer column type from a sample of string values
/** A column of integers is an int column, of integers and floats a float column, of the ISO-8601 dates that
    writeCSV() writes a date column, of the ISO-8601 durations in seconds that it writes a date column of durations
    (qore#8502), of the texts "true" and "false" that writeCSV() writes for a boolean a boolean column (qore#8506),
    and any other column is a string column; null values are left out.
*/
static CsvColumnType inferCsvColumnType(const std::vector<std::string>& values,
        const std::string& null_string) {
    bool all_int = true;
    bool all_float = true;
    bool all_date = true;
    bool all_duration = true;
    bool all_bool = true;
    bool has_non_null = false;

    for (const auto& v : values) {
        if (isNullString(v, null_string)) {
            continue;
        }
        has_non_null = true;

        int64_t ival;
        if (all_int && !tryParseInt(v, ival)) {
            all_int = false;
        }
        double fval;
        if (all_float && !tryParseFloat(v, fval)) {
            all_float = false;
        }
        if (all_date && !tryParseCsvDate(v, ival)) {
            all_date = false;
        }
        if (all_duration && !tryParseCsvDuration(v, ival)) {
            all_duration = false;
        }
        if (all_bool && v != "true" && v != "false") {
            all_bool = false;
        }

        if (!all_int && !all_float && !all_date && !all_duration && !all_bool) {
            return {ColumnType::STRING};
        }
    }

    if (!has_non_null) {
        return {ColumnType::FLOAT64};  // all null → default to float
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

    // a field after the sample that is not a value of the type of its column is null, with the value of a null cell
    // of the type, as an empty field is (qore#8505): an integer out of the range of an int64 and a float whose
    // magnitude is too large for a double are not values of their type, as strtoll() and strtod() set ERANGE for
    // them; strtod() also sets ERANGE for a float too small for a normal double, which tryParseFloat() accepts as the
    // subnormal value or the zero that strtod() returns for it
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
            uint8_t val = 0;
            if (field == "true") {
                val = 1;
            } else if (field != "false") {
                cd.null_mask[idx] = 1;
            }
            cd.bool_data.push_back(val);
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

    // the file is read on behalf of the calling program, so its sandbox must allow it
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    if (smh && !smh->checkFilesystemAccess(path.c_str(), QSEC_READ, xsink)) {
        return nullptr;
    }

    // Open file
    std::ifstream file(path);
    if (!file.is_open()) {
        xsink->raiseException("DATAFRAME-IO-ERROR",
            "cannot open file '%s': %s", path.c_str(), strerror(errno));
        return nullptr;
    }

    // Skip rows
    std::string line;
    for (int i = 0; i < skip_rows; ++i) {
        if (!std::getline(file, line)) {
            break;
        }
    }

    // Read header
    std::vector<std::string> col_names;
    if (has_header) {
        if (!std::getline(file, line)) {
            return new QoreDataFrame();  // empty file
        }
        // Strip trailing \r if present (Windows line endings)
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        col_names = parseCsvLine(line, sep, quote_char);
    }

    // --- Streaming two-phase approach ---
    // Phase 1: Read a sample (first 100 rows) for type inference
    static const int SAMPLE_SIZE = 100;
    std::vector<std::vector<std::string>> sample_rows;
    int64_t rows_read = 0;

    // the size is checked first, so that the line after the sample is not read here and lost (qore#8491)
    while ((int64_t)sample_rows.size() < SAMPLE_SIZE && std::getline(file, line)) {
        if (max_rows >= 0 && rows_read >= max_rows) {
            break;
        }
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }
        sample_rows.push_back(parseCsvLine(line, sep, quote_char));
        ++rows_read;
    }

    if (sample_rows.empty()) {
        return new QoreDataFrame();
    }

    // Determine column count and names
    size_t num_cols = sample_rows[0].size();
    if (col_names.empty()) {
        for (size_t c = 0; c < num_cols; ++c) {
            col_names.push_back("col_" + std::to_string(c));
        }
    }
    if (num_cols > col_names.size()) {
        num_cols = col_names.size();
    }

    // Infer types from sample (transposed per-column view)
    std::vector<CsvColumnType> types(num_cols);
    for (size_t c = 0; c < num_cols; ++c) {
        std::vector<std::string> sample_col;
        sample_col.reserve(sample_rows.size());
        for (const auto& row : sample_rows) {
            sample_col.push_back(c < row.size() ? row[c] : "");
        }
        types[c] = inferCsvColumnType(sample_col, null_string);
    }

    // Phase 2: Create column storage and populate from sample + stream remaining
    auto* df = new QoreDataFrame();
    for (size_t c = 0; c < num_cols; ++c) {
        auto cd = std::make_shared<ColumnData>();
        cd->type = types[c].type;
        cd->n_rows = 0;
        if (types[c].duration) {
            dataFrameSetDurationSchema(*cd);
        }
        // Reserve for sample rows; columns grow dynamically after
        switch (types[c].type) {
            case ColumnType::INT64:
                cd->int_data.reserve(sample_rows.size());
                break;
            case ColumnType::STRING:
                cd->str_data.reserve(sample_rows.size());
                break;
            case ColumnType::BOOL:
                cd->bool_data.reserve(sample_rows.size());
                break;
            case ColumnType::DATE:
                cd->date_data.reserve(sample_rows.size());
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

    // Populate from sample rows
    for (const auto& row : sample_rows) {
        for (size_t c = 0; c < num_cols; ++c) {
            const std::string& field = (c < row.size()) ? row[c] : "";
            appendFieldToColumn(*df->columns[c].data, field, null_string);
        }
    }
    // Free sample memory
    sample_rows.clear();
    sample_rows.shrink_to_fit();

    // Stream remaining rows directly into columns
    while (std::getline(file, line)) {
        if (max_rows >= 0 && rows_read >= max_rows) {
            break;
        }
        // Periodic cancellation check every 10K rows
        if ((rows_read % 10000) == 0 && rows_read > 0) {
            if (qore_check_cancel(xsink, "reading CSV file")) {
                delete df;
                return nullptr;
            }
        }
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.empty()) {
            continue;
        }

        auto fields = parseCsvLine(line, sep, quote_char);
        for (size_t c = 0; c < num_cols; ++c) {
            const std::string& field = (c < fields.size()) ? fields[c] : "";
            appendFieldToColumn(*df->columns[c].data, field, null_string);
        }
        ++rows_read;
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
                    delete df;
                    return nullptr;
                }
                if (col.data->isNull(i)) {
                    continue;
                }
                std::string& cell = col.data->str_data[i];
                std::string utf8;
                if (dataFrameConvertUtf8Bytes(cell.data(), cell.size(), QCS_DEFAULT, utf8, xsink)) {
                    delete df;
                    return nullptr;
                }
                cell = std::move(utf8);
            }
        }
    }

    // Set final row count from first column
    df->n_rows = df->columns.empty() ? 0 : df->columns[0].data->n_rows;
    return df;
}

//! The output file of writeCSV(): a temporary file in the directory of the target, renamed over it (qore#8509)
/** The file is written through a stream buffer of its own, which writes to the descriptor and keeps the \c errno of a
    failed write, so that every write error (\c ENOSPC, \c EFBIG, \c EIO, ...) is raised with its text.

    The target is replaced only by commit(): the temporary file is created with \c O_EXCL under a random name in the
    directory of the target, so that rename() replaces the target atomically on the same file system; it is
    written, flushed, synced with fsync() and closed, and every step is checked.  Until commit() succeeds, the
    destructor closes and removes the temporary file, whatever the error (an exception, a write error, a
    cancellation), so the target is left unchanged and no temporary file is left.

    - a symbolic link at the path is followed: the file that it points to (at the end of a chain of links, also a
      dangling one) is replaced and the link is kept, as open() with truncation wrote through it before; the
      temporary file is made in the directory of that file
    - the permission bits of an existing file are given to the new file; a new file gets the mode 0666 less the
      umask, as with open(); the owner and the group of the new file are those that the process gives a new file
      (an existing file of another owner gets the process's owner)
    - an existing file that the process cannot open for writing is not replaced, as before, although rename() could
      replace it; a file in a directory that the process cannot write is not replaced either, as the temporary file
      cannot be made there
    - the sandbox must allow creating, writing and deleting the temporary file, and writing and deleting an existing
      target, which the rename removes (as for Qore::rename())
    - a file of another owner in a directory with the sticky bit (/tmp) cannot be replaced: rename() fails with EPERM
    - an existing target that is not a regular file (a device such as \c /dev/null, a FIFO) cannot be replaced by a
      rename, so it is written to directly, as before
    - the file is synced before the rename, so that a crash after writeCSV() returns does not leave an empty or a
      partial file where the rename was persisted before the data; the rename itself is not synced (the directory
      is not), so after a crash the path has either the old or the new file
*/
class CsvOutputFile : public std::streambuf {
public:
    DLLLOCAL CsvOutputFile() : buf(BufSize) {
        setp(buf.data(), buf.data() + buf.size());
    }

    DLLLOCAL ~CsvOutputFile() override {
        if (fd != -1) {
            ::close(fd);
        }
        if (!tmp_path.empty()) {
            ::unlink(tmp_path.c_str());
        }
    }

    CsvOutputFile(const CsvOutputFile&) = delete;
    CsvOutputFile& operator=(const CsvOutputFile&) = delete;

    //! Opens the output file for the target path; the sandbox of the calling program has allowed writing the path
    /** @param sm the sandbox manager of the calling program, if any
        @return 0 for success, -1 if an exception was raised
    */
    DLLLOCAL int open(const std::string& path, QoreSandboxManager* sm, ExceptionSink* xsink) {
        if (resolveTarget(path, xsink)) {
            return -1;
        }
        // the file at the end of the links was checked by the sandbox, which follows links; it is checked again by
        // its own path, which is the path that is replaced
        if (sm && target != path && !sm->checkFilesystemAccess(target.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
            return -1;
        }

        struct stat st;
        bool exists = !::stat(target.c_str(), &st);
        if (!exists && errno != ENOENT) {
            return raiseError(xsink, "cannot open file '%s' for writing", errno);
        }
        if (exists && !S_ISREG(st.st_mode)) {
            // a device, a FIFO or another file that a rename cannot replace is written to directly; a directory
            // fails here with EISDIR
            fd = ::open(target.c_str(), O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOCTTY);
            if (fd == -1) {
                return raiseError(xsink, "cannot open file '%s' for writing", errno);
            }
            return 0;
        }
        if (exists) {
            // the rename removes the existing file (its inode leaves the directory), so the sandbox must also allow
            // deleting it, as for Qore::rename(), which needs create and delete access to a target that it replaces
            if (sm && !sm->checkFilesystemAccess(target.c_str(), QSEC_WRITE | QSEC_CREATE | QSEC_DELETE, xsink)) {
                return -1;
            }
            // a file that the process cannot write is not replaced; it is opened without truncation to check the
            // same permissions (also ACLs) that open() with truncation checked before, and closed at once
            int wfd = ::open(target.c_str(), O_WRONLY | O_CLOEXEC | O_NOCTTY);
            if (wfd == -1) {
                return raiseError(xsink, "cannot open file '%s' for writing", errno);
            }
            ::close(wfd);
        }

        // the temporary file is made in the directory of the target, so that the rename is atomic
        std::string dir;
        size_t slash = target.rfind('/');
        if (slash == std::string::npos) {
            dir = ".";
        } else {
            dir = slash ? target.substr(0, slash) : std::string("/");
        }

        std::mt19937_64 rng;
        try {
            std::random_device rd;
            std::seed_seq seq{rd(), rd(), rd(), rd(), rd(), rd(), rd(), rd()};
            rng.seed(seq);
        } catch (const std::exception& e) {
            xsink->raiseException("DATAFRAME-IO-ERROR", "cannot make a temporary file name for '%s': %s",
                target.c_str(), e.what());
            return -1;
        }
        static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
        // the mode of a new file is 0666 less the umask, as with open(); that of an existing file is set below
        mode_t create_mode = exists ? (st.st_mode & 0777) : 0666;
        for (int attempt = 0; attempt < 100; ++attempt) {
            // the name does not depend on the name of the target, which may be as long as a name can be, or end in
            // the middle of a multi-byte character if it were cut
            std::string name = dir + "/.dataframe-csv-tmp-";
            for (int i = 0; i < 12; ++i) {
                name += chars[rng() % (sizeof(chars) - 1)];
            }
            // the temporary file is created, written and removed (renamed), all under the policy of the sandbox
            if (sm && !sm->checkFilesystemAccess(name.c_str(), QSEC_CREATE | QSEC_WRITE | QSEC_DELETE, xsink)) {
                return -1;
            }
            fd = ::open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOCTTY, create_mode);
            if (fd != -1) {
                tmp_path = std::move(name);
                break;
            }
            if (errno != EEXIST) {
                int err = errno;
                xsink->raiseException("DATAFRAME-IO-ERROR", "cannot create a temporary file in the directory of '%s' "
                    "to write it: %s", target.c_str(), strerror(err));
                return -1;
            }
        }
        if (fd == -1) {
            xsink->raiseException("DATAFRAME-IO-ERROR", "cannot create a temporary file in the directory of '%s' to "
                "write it: every name tried exists", target.c_str());
            return -1;
        }
        // the permission bits of the existing file, which the umask may have cleared on creation
        if (exists && ::fchmod(fd, st.st_mode & 07777)) {
            return raiseError(xsink, "cannot set the mode of the temporary file for '%s'", errno);
        }
        return 0;
    }

    //! Raises the error of a failed write, if any
    /** @return 0 if no write failed, -1 if an exception was raised
    */
    DLLLOCAL int check(ExceptionSink* xsink) const {
        if (write_err) {
            return raiseError(xsink, "error writing file '%s'", write_err);
        }
        return 0;
    }

    //! Writes the rest of the file, syncs and closes it, and renames it over the target
    /** @return 0 for success, -1 if an exception was raised, and the target is then unchanged
    */
    DLLLOCAL int commit(ExceptionSink* xsink) {
        if (flushBuf()) {
            return check(xsink);
        }
        if (!tmp_path.empty() && ::fsync(fd)) {
            return raiseError(xsink, "error writing file '%s'", errno);
        }
        int rc = ::close(fd);
        fd = -1;
        if (rc) {
            return raiseError(xsink, "error closing file '%s'", errno);
        }
        if (!tmp_path.empty()) {
            if (::rename(tmp_path.c_str(), target.c_str())) {
                return raiseError(xsink, "cannot replace file '%s'", errno);
            }
            tmp_path.clear();
        }
        return 0;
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
    //! the buffer of the stream
    std::vector<char> buf;
    //! the path that is replaced: the path given, or the file at the end of its links
    std::string target;
    //! the path of the temporary file while it exists, empty for a target that is written to directly
    std::string tmp_path;
    //! the descriptor of the file
    int fd = -1;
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
            ssize_t rc = ::write(fd, p, len);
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

    //! Sets the target: the path, or the file that a symbolic link at the path points to, at the end of its links
    /** A link is resolved with readlink() and not realpath(), so that a dangling link gives the file that it points
        to, which is created, as open() creates it.
    */
    DLLLOCAL int resolveTarget(const std::string& path, ExceptionSink* xsink) {
        target = path;
        // as many links as the system follows in a path (SYMLOOP_MAX is 32 on macOS, 40 on Linux)
        for (int links = 0; ; ++links) {
            struct stat st;
            if (::lstat(target.c_str(), &st)) {
                if (errno == ENOENT) {
                    return 0;
                }
                return raiseError(xsink, "cannot open file '%s' for writing", errno);
            }
            if (!S_ISLNK(st.st_mode)) {
                return 0;
            }
            if (links == 40) {
                return raiseError(xsink, "cannot open file '%s' for writing", ELOOP);
            }
            std::vector<char> lbuf(st.st_size > 0 ? static_cast<size_t>(st.st_size) + 1 : PATH_MAX);
            ssize_t len = ::readlink(target.c_str(), lbuf.data(), lbuf.size());
            if (len < 0) {
                return raiseError(xsink, "cannot open file '%s' for writing", errno);
            }
            if (static_cast<size_t>(len) == lbuf.size()) {
                // the link changed since lstat(); it is not followed
                return raiseError(xsink, "cannot open file '%s' for writing", ENAMETOOLONG);
            }
            std::string link(lbuf.data(), static_cast<size_t>(len));
            if (link.empty() || link[0] == '/') {
                target = std::move(link);
            } else {
                size_t slash = target.rfind('/');
                target = slash == std::string::npos ? link : target.substr(0, slash + 1) + link;
            }
        }
    }

    //! Raises DATAFRAME-IO-ERROR with a message that names the target in place of its "%s", and the text of errno
    /** @return -1
    */
    DLLLOCAL int raiseError(ExceptionSink* xsink, const char* msg, int err) const {
        std::string desc(msg);
        size_t pos = desc.find("%s");
        assert(pos != std::string::npos);
        desc.replace(pos, 2, target);
        xsink->raiseException("DATAFRAME-IO-ERROR", "%s: %s", desc.c_str(), strerror(err));
        return -1;
    }
};

//! Writes the text of a string field, which is in the default encoding, quoted if it must be
/** @param only_field true if the field is the only field of its row: an empty field is then quoted, as readCSV()
    skips an empty line (qore#8491)
*/
static void writeCsvText(std::ostream& file, const std::string& s, char sep, bool only_field) {
    if (s.find(sep) != std::string::npos
            || s.find('"') != std::string::npos
            || s.find('\n') != std::string::npos) {
        file << '"';
        for (char ch : s) {
            if (ch == '"') {
                file << "\"\"";
            } else {
                file << ch;
            }
        }
        file << '"';
    } else if (s.empty() && only_field) {
        file << "\"\"";
    } else {
        file << s;
    }
}

//! Writes the text of a UTF-8 string in the default encoding of the CSV file
/** @return 0 for success, -1 if a DATAFRAME-ENCODING-ERROR exception was raised
*/
static int writeCsvUtf8Text(std::ostream& file, const std::string& utf8, char sep, bool only_field,
        ExceptionSink* xsink) {
    if (QCS_DEFAULT == QCS_UTF8) {
        writeCsvText(file, utf8, sep, only_field);
        return 0;
    }
    std::string converted;
    if (dataFrameConvertFromUtf8(utf8, QCS_DEFAULT, converted, xsink)) {
        return -1;
    }
    writeCsvText(file, converted, sep, only_field);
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
static int writeCsvAutoValue(std::ostream& file, QoreValue v, char sep, bool only_field, const std::string& col,
        ExceptionSink* xsink) {
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
            if (only_field) {
                file << "\"\"";
            }
            return 0;
        case NT_INT:
            file << v.getAsBigInt();
            return 0;
        case NT_FLOAT: {
            char buf[CsvFloatBufSize];
            file.write(buf, formatCsvFloat(buf, v.getAsFloat()));
            return 0;
        }
        case NT_BOOLEAN:
            file << (v.getAsBool() ? "true" : "false");
            return 0;
        case NT_DATE: {
            const DateTimeNode* dt = v.get<const DateTimeNode>();
            int64_t micros;
            if (dataFrameDateMicros(dt, micros, xsink)) {
                return -1;
            }
            writeCsvDate(file, micros, dt->isRelative());
            return 0;
        }
        case NT_STRING:
        case NT_CHAR:
        case NT_NUMBER: {
            std::string utf8;
            if (dataFrameUtf8String(v, utf8, xsink)) {
                return -1;
            }
            return writeCsvUtf8Text(file, utf8, sep, only_field, xsink);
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
    if (options) {
        QoreValue v = options->getKeyValue("separator");
        std::string s;
        if (getDataFrameString(v, s) && !s.empty()) {
            sep = s[0];
        }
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
    if (out.open(path, smh.get(), xsink)) {
        return;
    }
    std::ostream file(&out);
    // numbers are written in the classic locale: a global C++ locale that an embedding application or a module has
    // set with std::locale::global() must not change their decimal point or group their digits (qore#8471)
    file.imbue(std::locale::classic());

    // Write header
    for (size_t c = 0; c < columns.size(); ++c) {
        if (c > 0) {
            file << sep;
        }
        file << columns[c].name;
    }
    file << "\n";

    // an empty field that is the only field of its row is quoted, as readCSV() skips an empty line (qore#8491)
    bool only_field = columns.size() == 1;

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
                    file << "\"\"";
                }
                continue;
            }
            switch (cd.type) {
                case ColumnType::INT64:
                    file << cd.int_data[r];
                    break;
                case ColumnType::FLOAT64: {
                    char buf[CsvFloatBufSize];
                    file.write(buf, formatCsvFloat(buf, cd.float_data(r)));
                    break;
                }
                case ColumnType::STRING:
                    // a CSV file is in the default encoding, as are the column names in its header, and a string
                    // cell is in UTF-8
                    if (writeCsvUtf8Text(file, cd.str_data[r], sep, only_field, xsink)) {
                        // the temporary file is removed and the target is unchanged; the encoding of a string is
                        // not checked before the file is opened, as that would convert every string twice
                        return;
                    }
                    break;
                case ColumnType::BOOL:
                    file << (cd.bool_data[r] ? "true" : "false");
                    break;
                case ColumnType::DATE: {
                    // ISO-8601, which readCSV() reads back as a date (qore#8502)
                    writeCsvDate(file, cd.date_data[r], cd.isDuration());
                    break;
                }
                case ColumnType::AUTO:
                    if (writeCsvAutoValue(file, cd.auto_data[r], sep, only_field, columns[c].name, xsink)) {
                        // the temporary file is removed and the target is unchanged (an encoding error)
                        return;
                    }
                    break;
            }
        }
        file << "\n";
    }

    // the rest of the file is written, synced and closed, and it replaces the target
    file.flush();
    out.commit(xsink);
}

} // namespace QoreDataFrameNS
