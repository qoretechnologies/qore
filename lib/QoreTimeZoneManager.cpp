/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreTimeZoneManager.cpp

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
#include "qore/intern/QoreDiagnosticOutput.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreTimeZoneManager.h"
#include "qore/intern/qore_date_private.h"
#include "qore/intern/qore_qf_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreSandboxProvenance.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <optional>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#ifndef _Q_WINDOWS
#include <fcntl.h>
#include <climits>
#include <deque>
#include <vector>
#include <sys/param.h>
#include <openssl/evp.h>
#include "qore/intern/QoreOpenSSLErrorScope.h"
#ifndef _Q_WINDOWS
#include <dirent.h>
#include <strings.h>
#endif
#else
#include <direct.h>
#endif

#ifndef _Q_WINDOWS
static int read_zone_fd(int fd, std::string& data, struct stat& sbuf);
#endif

#ifdef HAVE_GLOB_H
#include <glob.h>
#else
#include "qore/intern/qore_glob.h"
#endif

#define QB(x) ((x) ? "true" : "false")

// never destroyed: code run at exit can use them (qore#8518)
static QoreNeverDestroyed<std::string> AbstractQoreZoneInfo_localtime_path_prefix_storage;
std::string& AbstractQoreZoneInfo::localtime_path_prefix =
    AbstractQoreZoneInfo_localtime_path_prefix_storage.value;
static QoreNeverDestroyed<std::string> AbstractQoreZoneInfo_localtime_location_storage;
std::string& AbstractQoreZoneInfo::localtime_location =
    AbstractQoreZoneInfo_localtime_location_storage.value;

namespace {
// the size of a TZif header: magic (4), version (1), unused (15) and six four-octet counts (RFC 9636 section 3.1)
constexpr size_t TzifHeaderSize = 44;

// the offset of the first count in a TZif header
constexpr size_t TzifCountOffset = 20;

// the count fields of a TZif header in file order (RFC 9636 section 3.1)
enum TzifCount : unsigned {
    TZIF_ISUTCNT = 0,
    TZIF_ISSTDCNT,
    TZIF_LEAPCNT,
    TZIF_TIMECNT,
    TZIF_TYPECNT,
    TZIF_CHARCNT,
    TZIF_NUM_COUNTS,
};

// TZif integers are big-endian, signed integers are two's complement (RFC 9636 section 3)
uint32_t tzif_u4(const unsigned char* p) {
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16)
        | (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

int32_t tzif_i4(const unsigned char* p) {
    return static_cast<int32_t>(tzif_u4(p));
}

int64 tzif_i8(const unsigned char* p) {
    return static_cast<int64>((static_cast<uint64_t>(tzif_u4(p)) << 32) | tzif_u4(p + 4));
}

// reads a transition time or leap second occurrence of the given size
int64 tzif_time(const unsigned char* p, unsigned time_size) {
    assert(time_size == 4 || time_size == 8);
    return time_size == 8 ? tzif_i8(p) : static_cast<int64>(tzif_i4(p));
}

void tzif_read_counts(const unsigned char* header, uint32_t* counts) {
    for (unsigned i = 0; i < TZIF_NUM_COUNTS; ++i) {
        counts[i] = tzif_u4(header + TzifCountOffset + i * 4);
    }
}

// returns the size of a data block (RFC 9636 section 3.2); each count is less than 2^32 and the multipliers add up to
// at most 30, so the size cannot overflow
uint64_t tzif_data_block_size(const uint32_t* counts, unsigned time_size) {
    return static_cast<uint64_t>(counts[TZIF_TIMECNT]) * (time_size + 1)
        + static_cast<uint64_t>(counts[TZIF_TYPECNT]) * 6
        + counts[TZIF_CHARCNT]
        + static_cast<uint64_t>(counts[TZIF_LEAPCNT]) * (time_size + 4)
        + counts[TZIF_ISSTDCNT]
        + counts[TZIF_ISUTCNT];
}

// checks the counts of the header of the data block that is read (RFC 9636 section 3.1)
int tzif_check_counts(const uint32_t* counts, const char* fn, ExceptionSink* xsink) {
    uint32_t typecnt = counts[TZIF_TYPECNT];
    if (!typecnt) {
        xsink->raiseException("TZINFO-ERROR", "%s: invalid TZif header: typecnt is zero; a TZif file must have at "
            "least one local time type", fn);
        return -1;
    }
    if (!counts[TZIF_CHARCNT]) {
        xsink->raiseException("TZINFO-ERROR", "%s: invalid TZif header: charcnt is zero; a TZif file must have at "
            "least one time zone designation", fn);
        return -1;
    }
    if (counts[TZIF_ISUTCNT] && counts[TZIF_ISUTCNT] != typecnt) {
        xsink->raiseException("TZINFO-ERROR", "%s: invalid TZif header: isutcnt (%u) must be zero or equal to "
            "typecnt (%u)", fn, counts[TZIF_ISUTCNT], typecnt);
        return -1;
    }
    if (counts[TZIF_ISSTDCNT] && counts[TZIF_ISSTDCNT] != typecnt) {
        xsink->raiseException("TZINFO-ERROR", "%s: invalid TZif header: isstdcnt (%u) must be zero or equal to "
            "typecnt (%u)", fn, counts[TZIF_ISSTDCNT], typecnt);
        return -1;
    }
    return 0;
}

void tzif_raise_truncated(const char* fn, const char* what, uint64_t end, size_t len, ExceptionSink* xsink) {
    xsink->raiseException("TZINFO-ERROR", "%s: truncated TZif file: the %s needs %llu bytes, but the file has only "
        "%llu bytes", fn, what, static_cast<unsigned long long>(end), static_cast<unsigned long long>(len));
}

bool tz_ascii_alpha(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

bool tz_ascii_digit(char c) {
    return c >= '0' && c <= '9';
}

// returns true if a time zone designation has only ASCII alphanumerics, '-' and '+' (RFC 9636 section 4)
bool tz_designation_is_valid(const char* desig) {
    for (const char* p = desig; *p; ++p) {
        if (!tz_ascii_alpha(*p) && !tz_ascii_digit(*p) && *p != '-' && *p != '+') {
            return false;
        }
    }
    return true;
}

// returns a numeric designation for a UT offset, such as "-10" or "+0530" (RFC 9636 section 4)
std::string tz_numeric_designation(int32_t utoff) {
    int64 secs = utoff;
    char sign = secs < 0 ? '-' : '+';
    if (secs < 0) {
        secs = -secs;
    }
    int hours = static_cast<int>(secs / SECS_PER_HOUR);
    int minutes = static_cast<int>(secs % SECS_PER_HOUR / SECS_PER_MINUTE);
    int seconds = static_cast<int>(secs % SECS_PER_MINUTE);
    QoreStringMaker str("%c%02d", sign, hours);
    if (minutes || seconds) {
        str.sprintf("%02d", minutes);
        if (seconds) {
            str.sprintf("%02d", seconds);
        }
    }
    return str.c_str();
}

// parses a POSIX TZ string (POSIX.1-2017 "Base Definitions" section 8.3, with the version 3 extension for the hours
// of rule times in RFC 9636 section 3.3.2)
class PosixTzParser {
public:
    PosixTzParser(const char* str, size_t len, const char* fn, ExceptionSink* xsink) : p(str),
            end(str + len), tz(str, len), fn(fn), xsink(xsink) {
    }

    bool atEnd() const {
        return p == end;
    }

    bool accept(char c) {
        if (p < end && *p == c) {
            ++p;
            return true;
        }
        return false;
    }

    bool nextIsDigit() const {
        return p < end && tz_ascii_digit(*p);
    }

    bool nextIsOffset() const {
        return p < end && (tz_ascii_digit(*p) || *p == '+' || *p == '-');
    }

    // std and dst: at least three alphabetic characters, or at least three ASCII alphanumerics, '+' or '-' in angle
    // brackets
    int parseName(std::string& name, const char* what) {
        if (accept('<')) {
            const char* b = p;
            while (p < end && (tz_ascii_alpha(*p) || tz_ascii_digit(*p) || *p == '+' || *p == '-')) {
                ++p;
            }
            name.assign(b, p - b);
            if (!accept('>')) {
                return error("the quoted %s abbreviation is not terminated with '>' or contains a character other "
                    "than an ASCII letter, a digit, '+' or '-'", what);
            }
        } else {
            const char* b = p;
            while (p < end && tz_ascii_alpha(*p)) {
                ++p;
            }
            name.assign(b, p - b);
        }
        if (name.size() < 3) {
            return error("the %s abbreviation has fewer than 3 characters", what);
        }
        return 0;
    }

    // offset: [+|-]hh[:mm[:ss]] with hh from 0 to 24; returns the POSIX value, which is positive west of UTC
    int parseOffset(int& secs, const char* what) {
        return parseTime(secs, 24, what);
    }

    // date[/time] of a rule
    int parseDate(int& form, int& day, int& week, int& month, int& time, const char* what) {
        if (accept('J')) {
            form = 0;
            if (parseNumber(day, 1, 365, what, "Julian day")) {
                return -1;
            }
        } else if (accept('M')) {
            form = 2;
            if (parseNumber(month, 1, 12, what, "month")) {
                return -1;
            }
            if (!accept('.')) {
                return error("the %s rule date has no '.' after the month", what);
            }
            if (parseNumber(week, 1, 5, what, "week")) {
                return -1;
            }
            if (!accept('.')) {
                return error("the %s rule date has no '.' after the week", what);
            }
            if (parseNumber(day, 0, 6, what, "day of the week")) {
                return -1;
            }
        } else if (nextIsDigit()) {
            form = 1;
            if (parseNumber(day, 0, 365, what, "zero-based Julian day")) {
                return -1;
            }
        } else {
            return error("the %s rule date must have the form Jn, n or Mm.w.d", what);
        }
        time = 2 * SECS_PER_HOUR;
        if (accept('/')) {
            // RFC 9636 section 3.3.2: the hours may be signed and from -167 to 167
            return parseTime(time, 167, what);
        }
        return 0;
    }

    // raises TZINFO-ERROR; fmt is a literal format with one %s for what
    int error(const char* fmt, const char* what) {
        QoreStringNodeHolder desc(new QoreStringNode);
        desc->sprintf("%s: invalid TZ string \"%s\" in the TZif footer: ", fn, tz.c_str());
        desc->sprintf(fmt, what);
        xsink->raiseException("TZINFO-ERROR", desc.release());
        return -1;
    }

private:
    const char* p;
    const char* end;
    std::string tz;
    const char* fn;
    ExceptionSink* xsink;

    // parses an unsigned number from min to max; the range in the message starts at shown_min for a signed value
    int parseNumber(int& value, int min, int max, const char* what, const char* field) {
        return parseNumber(value, min, max, what, field, min);
    }

    int parseNumber(int& value, int min, int max, const char* what, const char* field, int shown_min) {
        if (!nextIsDigit()) {
            QoreStringMaker msg("the %s %s must be a number", what, field);
            return error("%s", msg.c_str());
        }
        value = 0;
        while (nextIsDigit()) {
            value = value * 10 + (*p - '0');
            ++p;
            if (value > max) {
                break;
            }
        }
        if (value < min || value > max) {
            QoreStringMaker msg("the %s %s must be from %d to %d", what, field, shown_min, max);
            return error("%s", msg.c_str());
        }
        return 0;
    }

    // [+|-]hh[:mm[:ss]]
    int parseTime(int& secs, int max_hours, const char* what) {
        bool neg = false;
        if (accept('-')) {
            neg = true;
        } else {
            accept('+');
        }
        int hours;
        if (parseNumber(hours, 0, max_hours, what, "hours", -max_hours)) {
            return -1;
        }
        int minutes = 0;
        int seconds = 0;
        if (accept(':')) {
            if (parseNumber(minutes, 0, 59, what, "minutes")) {
                return -1;
            }
            if (accept(':') && parseNumber(seconds, 0, 59, what, "seconds")) {
                return -1;
            }
        }
        secs = hours * SECS_PER_HOUR + minutes * SECS_PER_MINUTE + seconds;
        if (neg) {
            secs = -secs;
        }
        return 0;
    }
};
}

int QorePosixTzRule::parse(const char* str, size_t len, const char* fn, ExceptionSink* xsink) {
    PosixTzParser parser(str, len, fn, xsink);

    // std offset
    if (parser.parseName(std_name, "standard time")) {
        return -1;
    }
    if (!parser.nextIsOffset()) {
        return parser.error("%s has no UTC offset", "standard time");
    }
    int offset;
    if (parser.parseOffset(offset, "standard time")) {
        return -1;
    }
    // the POSIX offset is the time added to local time to get UTC, so it is positive west of UTC
    std_utoff = -offset;
    if (parser.atEnd()) {
        dst_utoff = std_utoff;
        return 0;
    }

    // [dst [offset] [,rule]]
    if (parser.parseName(dst_name, "daylight saving time")) {
        return -1;
    }
    has_dst = true;
    if (parser.nextIsOffset()) {
        if (parser.parseOffset(offset, "daylight saving time")) {
            return -1;
        }
        dst_utoff = -offset;
    } else {
        // POSIX: daylight saving time is one hour ahead of standard time by default
        dst_utoff = std_utoff + SECS_PER_HOUR;
    }

    if (parser.atEnd()) {
        // POSIX leaves the rule implementation-defined when it is missing; this is the default rule of the reference
        // implementation (tzcode) and of glibc
        start.form = DateForm::MonthWeekDay;
        start.month = 3;
        start.week = 2;
        start.day = 0;
        end.form = DateForm::MonthWeekDay;
        end.month = 11;
        end.week = 1;
        end.day = 0;
        return 0;
    }

    if (!parser.accept(',')) {
        return parser.error("%s must be followed by a ',' and a rule", "daylight saving time");
    }
    for (unsigned i = 0; i < 2; ++i) {
        DateRule& rule = i ? end : start;
        const char* what = i ? "end" : "start";
        int form = 0;
        if (parser.parseDate(form, rule.day, rule.week, rule.month, rule.time, what)) {
            return -1;
        }
        rule.form = form == 0 ? DateForm::Julian1 : (form == 1 ? DateForm::Julian0 : DateForm::MonthWeekDay);
        if (!i && !parser.accept(',')) {
            return parser.error("the %s rule must be followed by a ',' and the end rule", what);
        }
    }
    if (!parser.atEnd()) {
        return parser.error("%s", "unexpected text after the end rule");
    }
    return 0;
}

int64 QorePosixTzRule::getRuleTime(int year, const DateRule& rule, int utoff) {
    int64 day_start;
    switch (rule.form) {
        case DateForm::Julian1: {
            // Jn: February 29 is never counted, so day 60 is always March 1
            int64 day = rule.day - 1;
            if (rule.day >= 60 && qore_date_info::isLeapYear(year)) {
                ++day;
            }
            day_start = qore_date_info::getEpochSeconds(year, 1, 1) + day * SECS_PER_DAY;
            break;
        }

        case DateForm::Julian0:
            day_start = qore_date_info::getEpochSeconds(year, 1, 1) + static_cast<int64>(rule.day) * SECS_PER_DAY;
            break;

        case DateForm::MonthWeekDay: {
            // the first given day of the week in the month, then the given week; week 5 is the last one
            int first_dow = qore_date_info::getDayOfWeek(year, rule.month, 1);
            int day = 1 + (rule.day - first_dow + 7) % 7 + (rule.week - 1) * 7;
            int last = qore_date_info::getLastDayOfMonth(rule.month, year);
            while (day > last) {
                day -= 7;
            }
            day_start = qore_date_info::getEpochSeconds(year, rule.month, day);
            break;
        }

        default:
            assert(false);
            day_start = 0;
            break;
    }
    // the rule time is local time with the given UTC offset
    return day_start + rule.time - utoff;
}

unsigned QorePosixTzRule::getYearTransitions(int year, YearTransition (&trans)[2], bool& year_dst) const {
    // the start time is given in standard time and the end time in daylight saving time
    int64 dst_start = getRuleTime(year, start, std_utoff);
    int64 dst_end = getRuleTime(year, end, dst_utoff);
    if (dst_end < dst_start) {
        // daylight saving time at the start and at the end of the year, as in the southern hemisphere
        trans[0] = {dst_end, false};
        trans[1] = {dst_start, true};
        return 2;
    }
    int64 year_secs = (qore_date_info::isLeapYear(year) ? 366 : 365) * static_cast<int64>(SECS_PER_DAY);
    if (dst_start < dst_end && dst_end - dst_start < year_secs) {
        trans[0] = {dst_start, true};
        trans[1] = {dst_end, false};
        return 2;
    }
    // RFC 9636 section 3.3.1: daylight saving time is in effect all year if it ends a year after it starts, leaving
    // no room for standard time; a rule that ends when it starts has no daylight saving time
    year_dst = dst_start < dst_end;
    return 0;
}

int QorePosixTzRule::getUTCOffset(int64 epoch_offset, bool& is_dst, const char*& zone_name, uint64_t* since,
        QoreUTCOffsetSpan* span) const {
    bool dst = false;
    uint64_t since_transition = UINT64_MAX;
    // the time to the nearest transition examined that is after the time, if any
    uint64_t until_transition = UINT64_MAX;
    bool next_found = false;
    if (has_dst) {
        // the Gregorian calendar repeats every 400 years, so the rule gives the same result for the equivalent time
        // from 1970 to 2370, for which no calculation can overflow
        int64 t = epoch_offset % SECS_IN_400_YEARS;
        if (t < 0) {
            t += SECS_IN_400_YEARS;
        }
        int64 year_offset = t;
        int year;
        bool leap_year;
        qore_date_info::get_epoch_year(year_offset, year, leap_year);
        assert(year >= 1970 && year <= 2370);

        // a rule time can be up to 167 hours before the rule date, so a transition of the next year can be in this
        // year; the transitions of two years before are always before this year
        bool found = false;
        for (int y = year + 1; y >= year - 2 && !found; --y) {
            YearTransition trans[2];
            bool year_dst = false;
            unsigned count = getYearTransitions(y, trans, year_dst);
            if (!count) {
                dst = year_dst;
                found = true;
            } else {
                for (unsigned i = 2; i && !found; --i) {
                    if (t >= trans[i - 1].time) {
                        dst = trans[i - 1].dst;
                        since_transition = static_cast<uint64_t>(t - trans[i - 1].time);
                        found = true;
                    } else {
                        uint64_t until = static_cast<uint64_t>(trans[i - 1].time - t);
                        if (until < until_transition) {
                            until_transition = until;
                        }
                        next_found = true;
                    }
                }
            }
        }
        assert(found);
    }
    if (since) {
        *since = since_transition;
    }
    if (span) {
        // a year with daylight saving time all year has no transition, but the years around it can have: not known
        span->since = (since_transition == UINT64_MAX && has_dst) ? 0 : since_transition;
        // the transitions after the time that were examined include the next one, as those of the next year are
        // examined first; if none was, it is not known
        span->until = has_dst ? (next_found ? until_transition : 0) : UINT64_MAX;
    }
    is_dst = dst;
    zone_name = dst ? dst_name.c_str() : std_name.c_str();
    return dst ? dst_utoff : std_utoff;
}

AbstractQoreZoneInfo::AbstractQoreZoneInfo(const std::string& n_name, int n_utcoff) : name(n_name), utcoff(n_utcoff),
        has_dst(false) {
    // issue #3736: a zoneinfo file in the directory of the local time file is shown by its region name
    if (!localtime_path_prefix.empty() && !name.compare(0, localtime_path_prefix.size(), localtime_path_prefix)) {
        const char* rest = name.c_str() + localtime_path_prefix.size();
        if (QoreTimeZoneManager::isRegionName(rest, strlen(rest))) {
            name = rest;
        }
    }
}

QoreZoneInfo::QoreZoneInfo(std::string& n_name, const char* path, ExceptionSink* xsink)
        : AbstractQoreZoneInfo(n_name), valid(false) {
    assert(path && *path);
    printd(5, "QoreZoneInfo::QoreZoneInfo() this: %p name: %s path: %s\n", this, name.c_str(), path);

    // the file is opened at exactly the given path
    QoreFile f;
    if (f.open2(xsink, path)) {
        return;
    }

    // read the whole file, which is small; one byte more than the maximum shows a file that is too large
    SimpleRefHolder<BinaryNode> data(f.readBinary(static_cast<qore_offset_t>(MaxFileSize + 1), xsink));
    if (*xsink) {
        return;
    }
    // no data is returned for an empty file
    size_t len = data ? data->size() : 0;
    init(len ? static_cast<const unsigned char*>(data->getPtr()) : nullptr, len, path, xsink);
}

size_t QoreZoneInfo::memorySize() const {
    size_t size = sizeof(*this) + name.capacity() + QoreDSTTransitions.capacity() * sizeof(QoreDSTTransition)
        + tti.capacity() * sizeof(QoreTransitionInfo) + leapinfo.capacity() * sizeof(QoreLeapInfo);
    for (const QoreTransitionInfo& i : tti) {
        size += i.abbr.capacity();
    }
    if (footer) {
        size += sizeof(QorePosixTzRule) + 64;
    }
    return size;
}

QoreZoneInfo::QoreZoneInfo(std::string& n_name, const unsigned char* data, size_t len, const char* fn,
        ExceptionSink* xsink) : AbstractQoreZoneInfo(n_name), valid(false) {
    assert(fn);
    init(data, len, fn, xsink);
}

void QoreZoneInfo::init(const unsigned char* data, size_t len, const char* label, ExceptionSink* xsink) {
    assert(!valid);
    assert(data || !len);
    // the label (a path or a region) is shown in the messages of the parser valid in the default encoding
    const std::string msg_label = qore_msg_text(label);
    const char* fn = msg_label.c_str();
    if (len > MaxFileSize) {
        xsink->raiseException("TZINFO-ERROR", "%s: the file is larger than the maximum TZif file size of %llu "
            "bytes", fn, static_cast<unsigned long long>(MaxFileSize));
        return;
    }

    if (parse(data, len, fn, xsink)) {
        return;
    }

    if (setStandardInfo(xsink)) {
        return;
    }

    valid = true;
}

int QoreZoneInfo::parse(const unsigned char* data, size_t len, const char* fn, ExceptionSink* xsink) {
    // RFC 9636 section 3.1: the file starts with the version 1 header
    if (len < 4 || memcmp(data, "TZif", 4)) {
        if (len < 4) {
            tzif_raise_truncated(fn, "TZif header", TzifHeaderSize, len, xsink);
        } else {
            xsink->raiseException("TZINFO-ERROR", "%s: invalid file magic", fn);
        }
        return -1;
    }
    if (len < TzifHeaderSize) {
        tzif_raise_truncated(fn, "TZif header", TzifHeaderSize, len, xsink);
        return -1;
    }
    // the version is NUL for version 1 and an ASCII digit from '2' for later versions; a reader of one version can
    // read later versions (RFC 9636 section 3)
    unsigned char version = data[4];
    if (version && version < '2') {
        xsink->raiseException("TZINFO-ERROR", "%s: invalid TZif version byte 0x%02x", fn,
            static_cast<unsigned>(version));
        return -1;
    }

    uint32_t counts[TZIF_NUM_COUNTS];
    tzif_read_counts(data, counts);
    // RFC 9636 section 4: the lengths of the headers and data blocks are checked against the size of the file
    uint64_t v1_end = TzifHeaderSize + tzif_data_block_size(counts, 4);
    if (v1_end > len) {
        tzif_raise_truncated(fn, "version 1 data block", v1_end, len, xsink);
        return -1;
    }

    if (!version) {
        // a version 1 file only has the 32-bit data block; any data after it is ignored (RFC 9636 section 4)
        if (tzif_check_counts(counts, fn, xsink)) {
            return -1;
        }
        return parseDataBlock(data, TzifHeaderSize, 4, counts, fn, xsink);
    }

    // RFC 9636 section 4: in a version 2+ file, the version 1 header and data block are only skipped
    size_t v2_header = static_cast<size_t>(v1_end);
    if (len - v2_header < TzifHeaderSize) {
        tzif_raise_truncated(fn, "version 2+ TZif header", v2_header + TzifHeaderSize, len, xsink);
        return -1;
    }
    if (memcmp(data + v2_header, "TZif", 4) || data[v2_header + 4] < '2') {
        xsink->raiseException("TZINFO-ERROR", "%s: invalid version 2+ TZif header at byte %llu; a version 2+ TZif "
            "file must have a second \"TZif\" header after the version 1 data block", fn,
            static_cast<unsigned long long>(v2_header));
        return -1;
    }
    tzif_read_counts(data + v2_header, counts);
    if (tzif_check_counts(counts, fn, xsink)) {
        return -1;
    }
    uint64_t v2_end = v2_header + TzifHeaderSize + tzif_data_block_size(counts, 8);
    if (v2_end > len) {
        tzif_raise_truncated(fn, "version 2+ data block", v2_end, len, xsink);
        return -1;
    }
    if (parseDataBlock(data, v2_header + TzifHeaderSize, 8, counts, fn, xsink)) {
        return -1;
    }

    // RFC 9636 section 3.3: the footer is a newline, a TZ string and a newline
    size_t pos = static_cast<size_t>(v2_end);
    if (pos == len || data[pos] != '\n') {
        xsink->raiseException("TZINFO-ERROR", "%s: the TZif footer is missing; a version 2+ TZif file must end with "
            "a footer: a newline, a TZ string and a newline", fn);
        return -1;
    }
    const unsigned char* tz = data + pos + 1;
    const unsigned char* tz_end = static_cast<const unsigned char*>(memchr(tz, '\n', len - pos - 1));
    if (!tz_end) {
        xsink->raiseException("TZINFO-ERROR", "%s: the TZ string in the TZif footer is not terminated with a "
            "newline", fn);
        return -1;
    }
    // any data after the footer is for later versions and is ignored (RFC 9636 section 3)
    size_t tz_len = static_cast<size_t>(tz_end - tz);
    if (!tz_len) {
        // an empty TZ string: local time after the last transition is not available
        return 0;
    }
    if (memchr(tz, '\0', tz_len)) {
        xsink->raiseException("TZINFO-ERROR", "%s: the TZ string in the TZif footer contains a NUL character", fn);
        return -1;
    }
    if (*tz == ':') {
        xsink->raiseException("TZINFO-ERROR", "%s: the TZ string in the TZif footer begins with ':'; the meaning "
            "of such a TZ string is implementation-defined, and it is not supported", fn);
        return -1;
    }
    std::unique_ptr<QorePosixTzRule> rule(new QorePosixTzRule);
    if (rule->parse(reinterpret_cast<const char*>(tz), tz_len, fn, xsink)) {
        return -1;
    }
    footer = std::move(rule);
    return 0;
}

int QoreZoneInfo::parseDataBlock(const unsigned char* data, size_t offset, unsigned time_size,
        const uint32_t* counts, const char* fn, ExceptionSink* xsink) {
    assert(time_size == 4 || time_size == 8);
    const uint32_t timecnt = counts[TZIF_TIMECNT];
    const uint32_t typecnt = counts[TZIF_TYPECNT];
    const uint32_t charcnt = counts[TZIF_CHARCNT];
    const uint32_t leapcnt = counts[TZIF_LEAPCNT];
    const uint32_t isstdcnt = counts[TZIF_ISSTDCNT];
    const uint32_t isutcnt = counts[TZIF_ISUTCNT];
    assert(typecnt && charcnt);
    printd(5, "QoreZoneInfo::parseDataBlock() time size: %u isutcnt: %u isstdcnt: %u leapcnt: %u timecnt: %u "
        "typecnt: %u charcnt: %u\n", time_size, isutcnt, isstdcnt, leapcnt, timecnt, typecnt, charcnt);

    // real zoneinfo files have a few hundred transitions; a file with very many is refused, as each one takes more
    // memory parsed than in the file
    if (timecnt > MaxTransitions) {
        xsink->raiseException("TZINFO-ERROR", "%s: the TZif file has %u transitions; the maximum is %u", fn, timecnt,
            MaxTransitions);
        return -1;
    }

    // the caller has checked that the whole data block is in the buffer (RFC 9636 section 3.2)
    const unsigned char* p = data + offset;

    // transition times in strictly ascending order
    QoreDSTTransitions.resize(timecnt);
    for (uint32_t i = 0; i < timecnt; ++i, p += time_size) {
        int64 t = tzif_time(p, time_size);
        if (i && t <= QoreDSTTransitions[i - 1].time) {
            xsink->raiseException("TZINFO-ERROR", "%s: TZif transition time %u (%lld) is not greater than the "
                "previous one (%lld); transition times must be in strictly ascending order", fn, i,
                static_cast<long long>(t), static_cast<long long>(QoreDSTTransitions[i - 1].time));
            return -1;
        }
        QoreDSTTransitions[i].time = t;
        QoreDSTTransitions[i].trans = nullptr;
    }

    // transition types: indices of local time type records
    const unsigned char* trans_types = p;
    for (uint32_t i = 0; i < timecnt; ++i) {
        if (trans_types[i] >= typecnt) {
            xsink->raiseException("TZINFO-ERROR", "%s: TZif transition type index %u (%u) is not less than "
                "typecnt (%u)", fn, i, static_cast<unsigned>(trans_types[i]), typecnt);
            return -1;
        }
    }
    p += timecnt;

    // local time type records
    const unsigned char* designations = p + static_cast<size_t>(typecnt) * 6;
    tti.resize(typecnt);
    for (uint32_t i = 0; i < typecnt; ++i, p += 6) {
        int32_t utoff = tzif_i4(p);
        if (utoff == INT32_MIN) {
            xsink->raiseException("TZINFO-ERROR", "%s: the UT offset of TZif local time type %u is -2^31", fn, i);
            return -1;
        }
        unsigned char isdst = p[4];
        if (isdst > 1) {
            xsink->raiseException("TZINFO-ERROR", "%s: the DST indicator of TZif local time type %u is %u; it must "
                "be 0 or 1", fn, i, static_cast<unsigned>(isdst));
            return -1;
        }
        unsigned char desigidx = p[5];
        if (desigidx >= charcnt) {
            xsink->raiseException("TZINFO-ERROR", "%s: the designation index of TZif local time type %u (%u) is "
                "not less than charcnt (%u)", fn, i, static_cast<unsigned>(desigidx), charcnt);
            return -1;
        }
        if (!memchr(designations + desigidx, '\0', charcnt - desigidx)) {
            xsink->raiseException("TZINFO-ERROR", "%s: the designation of TZif local time type %u is not "
                "terminated with a NUL character", fn, i);
            return -1;
        }
        QoreTransitionInfo& info = tti[i];
        info.utcoff = utoff;
        info.isdst = isdst;
        const char* desig = reinterpret_cast<const char*>(designations + desigidx);
        // RFC 9636 section 4: a designation with other bytes than ASCII alphanumerics, '-' and '+' is replaced
        // with a numeric designation derived from the UT offset
        if (tz_designation_is_valid(desig)) {
            info.abbr = desig;
        } else {
            info.abbr = tz_numeric_designation(utoff);
        }
        info.isstd = false;
        info.isutc = false;
    }
    p += charcnt;

    // leap-second records
    leapinfo.resize(leapcnt);
    for (uint32_t i = 0; i < leapcnt; ++i, p += time_size + 4) {
        leapinfo[i].ttime = tzif_time(p, time_size);
        leapinfo[i].total = tzif_i4(p + time_size);
    }

    // standard/wall indicators, then UT/local indicators
    for (uint32_t i = 0; i < isstdcnt; ++i, ++p) {
        if (*p > 1) {
            xsink->raiseException("TZINFO-ERROR", "%s: the standard/wall indicator of TZif local time type %u is "
                "%u; it must be 0 or 1", fn, i, static_cast<unsigned>(*p));
            return -1;
        }
        tti[i].isstd = *p;
    }
    for (uint32_t i = 0; i < isutcnt; ++i, ++p) {
        if (*p > 1) {
            xsink->raiseException("TZINFO-ERROR", "%s: the UT/local indicator of TZif local time type %u is %u; it "
                "must be 0 or 1", fn, i, static_cast<unsigned>(*p));
            return -1;
        }
        tti[i].isutc = *p;
    }
    assert(static_cast<uint64_t>(p - (data + offset)) == tzif_data_block_size(counts, time_size));

    // tti is complete and is not changed after this
    for (uint32_t i = 0; i < timecnt; ++i) {
        QoreDSTTransitions[i].trans = &tti[trans_types[i]];
    }
    return 0;
}

int QoreZoneInfo::setStandardInfo(ExceptionSink* xsink) {
    for (const QoreTransitionInfo& info : tti) {
        if (info.isdst) {
            has_dst = true;
            break;
        }
    }

    if (footer) {
        // the footer gives local time after the last transition, so its standard time is the current standard time
        // of the zone (RFC 9636 section 3.3)
        utcoff = footer->getStandardOffset();
        if (footer->hasDST()) {
            has_dst = true;
        }
        return 0;
    }

    // without a footer, scan the time types from the end to get the default UTC offset for this zone
    // if we start from the first, we'll get some historical offset which may be different than the modern offset
    unsigned i = static_cast<unsigned>(tti.size());
    while (i) {
        --i;
        if (!(i % 100) && qore_check_cancel(xsink, "selecting the standard time zone offset")) {
            return -1;
        }
        if (!tti[i].isdst) {
            utcoff = tti[i].utcoff;
            break;
        }
    }
    return 0;
}

#ifdef _Q_WINDOWS
//! the registry key of the Windows time zones
#define WTZ_KEY "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Time Zones"

//! sets \a stored to the stored name of the time zone key that \a name opens (qore#7783)
/** The registry does not distinguish the case of key names: \a name itself if it is a key, otherwise the key whose
    name differs from it only in case.  Returns false if there is none (also for a zoneinfo region name, which has a
    \c / and is no key) or the keys cannot be read
*/
static bool win_stored_tz_key_name(const char* name, std::string& stored) {
    HKEY hk;
    if (RegOpenKeyEx(HKEY_LOCAL_MACHINE, WTZ_KEY, 0, KEY_ENUMERATE_SUB_KEYS, &hk) != ERROR_SUCCESS) {
        return false;
    }
    ON_BLOCK_EXIT(RegCloseKey, hk);
    // key names are at most 255 characters
    char buf[256];
    bool found = false;
    for (DWORD i = 0; ; ++i) {
        DWORD len = sizeof buf;
        LONG rc = RegEnumKeyEx(hk, i, buf, &len, nullptr, nullptr, nullptr, nullptr);
        if (rc == ERROR_NO_MORE_ITEMS) {
            break;
        }
        if (rc != ERROR_SUCCESS) {
            continue;
        }
        if (!strcmp(buf, name)) {
            stored = name;
            return true;
        }
        if (!found && !_stricmp(buf, name)) {
            stored.assign(buf, len);
            found = true;
        }
    }
    return found;
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::processFile(const char* fn, bool use_path, ExceptionSink* xsink) {
    tzmap_t::iterator i = tzmap.find(fn);
    if (i != tzmap.end()) {
        return i->second;
    }

    // a name with a backslash is no time zone key name (it would open another key, or the key with a separator at its
    // end, as a name of its own)
    if (strchr(fn, '\\')) {
        raiseUnknownRegion(fn, xsink);
        return nullptr;
    }

    // a spelling of a time zone key (a name that differs from the key's stored name in case, which the registry does
    // not distinguish) gets a zone of its own, named as given, only while fewer than MaxSpellingZones spellings have
    // zones; after that, the zone of the key's stored name, so that the zones that names add are bounded by the keys
    // and that limit (qore#7783, as for the spellings of zoneinfo regions, qore#7592)
    bool spelling = false;
    {
        std::string stored;
        if (win_stored_tz_key_name(fn, stored) && stored != fn) {
            if (win_spelling_zones >= MaxSpellingZones) {
                return processFile(stored.c_str(), use_path, xsink);
            }
            spelling = true;
        }
    }


    AbstractQoreZoneInfo* rv;

    // zoneinfo files given as paths are loaded by findLoadRegionFromPath()
    assert(!use_path);
    (void)use_path;
    {
        //printd(5, "QoreTimeZoneManager::processFile() %s: loading from registry\n", fn);
        std::unique_ptr<QoreWindowsZoneInfo> tzi(new QoreWindowsZoneInfo(fn, xsink));
        if (!*(tzi.get())) {
            return nullptr;
        }

        // the map entry is made first, so that the zone is owned if it cannot be made
        AbstractQoreZoneInfo*& slot = tzmap[fn];
        rv = slot = tzi.release();
    }
    ++tzsize;
    if (spelling) {
        ++win_spelling_zones;
    }

    return rv;
}
#endif

int QoreZoneInfo::getUTCOffsetImpl(int64 epoch_offset, bool &is_dst, const char*& zone_name,
        QoreUTCOffsetSpan* span) const {
    assert(!tti.empty());
    const QoreTransitionInfo* type;
    if (QoreDSTTransitions.empty()) {
        // RFC 9636 section 3.2: without transitions, local time is given by the footer TZ string if present and
        // nonempty, otherwise by time type 0
        if (footer) {
            return footer->getUTCOffset(epoch_offset, is_dst, zone_name, nullptr, span);
        }
        type = &tti[0];
        if (span) {
            span->since = UINT64_MAX;
            span->until = UINT64_MAX;
        }
    } else if (epoch_offset < QoreDSTTransitions.front().time) {
        // local time before the first transition is given by time type 0
        type = &tti[0];
        if (span) {
            span->since = UINT64_MAX;
            span->until = static_cast<uint64_t>(QoreDSTTransitions.front().time) - static_cast<uint64_t>(epoch_offset);
        }
    } else if (footer && epoch_offset >= QoreDSTTransitions.back().time) {
        // local time on or after the last transition is given by the footer TZ string if present and nonempty
        uint64_t since;
        int offset = footer->getUTCOffset(epoch_offset, is_dst, zone_name, &since, span);
        // the TZ string must be consistent with the last transition (RFC 9636 section 3.3); if it is not, the type of
        // the last transition applies up to the first transition of the rule after it, as in the reference
        // implementation
        uint64_t since_last = static_cast<uint64_t>(epoch_offset)
            - static_cast<uint64_t>(QoreDSTTransitions.back().time);
        if (since == UINT64_MAX || since < since_last) {
            // the UTC offset can have changed at the last transition
            if (span && span->since > since_last) {
                span->since = since_last;
            }
            return offset;
        }
        type = QoreDSTTransitions.back().trans;
        if (span) {
            span->since = since_last;
            span->until = 0;
        }
    } else {
        // the type of a transition applies from its time up to, but not including, the next transition time; after
        // the last transition of a file without a footer TZ string, local time is unspecified, and the type of the
        // last transition is used, as in the reference implementation
        dst_transition_vec_t::const_iterator i = std::upper_bound(QoreDSTTransitions.begin(),
            QoreDSTTransitions.end(), epoch_offset, [](int64 t, const QoreDSTTransition& trans) {
                return t < trans.time;
            });
        assert(i != QoreDSTTransitions.begin());
        type = (i - 1)->trans;
        if (span) {
            span->since = static_cast<uint64_t>(epoch_offset) - static_cast<uint64_t>((i - 1)->time);
            span->until = i == QoreDSTTransitions.end()
                ? UINT64_MAX
                : static_cast<uint64_t>(i->time) - static_cast<uint64_t>(epoch_offset);
        }
    }
    assert(type);
    is_dst = type->isdst;
    zone_name = type->abbr.c_str();
    return type->utcoff;
}

// format: S00[[:]00[[:]00]] (S is + or -)
const QoreOffsetZoneInfo* QoreTimeZoneManager::findCreateOffsetZone(const char* offset, ExceptionSink* xsink) {
    static const char* fmt = "format must be: +DD[:DD[:DD]] or -DD[:DD[:DD]] where D is a digit from 0 - 9 (the ':' "
        "characters are optional)";

    // the caller must verify that the first character is either + or -
    assert(*offset == '-' || *offset == '+');

    if (strlen(offset) < 3) {
        if (xsink) {
            xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': less than minimum 3 "
                "characters long; %s", qore_msg_text(offset).c_str(), fmt);
        }
        return nullptr;
    }

    const char* p = offset + 1;
    if (!qore_isdigit(*p)) {
        if (xsink) {
            xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': expecting a digit "
                "after the offset sign character; %s", qore_msg_text(offset).c_str(), fmt);
        }
        return nullptr;
    }
    int secs = (*p - '0') * SECS_PER_HOUR * 10;
    ++p;
    if (!qore_isdigit(*p)) {
        if (xsink) {
            xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': expecting a 2 digit "
                "value for the hours portion of the UTC offset; %s", qore_msg_text(offset).c_str(), fmt);
        }
        return nullptr;
    }
    secs += (*p - '0') * SECS_PER_HOUR;
    ++p;
    if (*p) {
        if (*p == ':')
            ++p;
        if (!qore_isdigit(*p)) {
            if (xsink) {
                xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': expecting a digit "
                    "for the minutes portion of the UTC offset; %s", qore_msg_text(offset).c_str(), fmt);
            }
            return nullptr;
        }
        secs += (*p - '0') * SECS_PER_MINUTE * 10;
        ++p;
        if (!qore_isdigit(*p)) {
            if (xsink) {
                xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': expecting a 2 "
                    "digit value for the minutes portion of the UTC offset; %s", qore_msg_text(offset).c_str(), fmt);
            }
            return nullptr;
        }
        secs += (*p - '0') * SECS_PER_MINUTE;
        ++p;
        if (*p) {
            if (*p == ':')
                ++p;
            if (!qore_isdigit(*p)) {
                if (xsink) {
                    xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': expecting a "
                        "digit for the seconds portion of the UTC offset; %s", qore_msg_text(offset).c_str(), fmt);
                }
                return nullptr;
            }
            secs += (*p - '0') * 10;
            ++p;
            if (!qore_isdigit(*p)) {
                if (xsink) {
                    xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': expecting a 2 "
                        "digit value for the seconds portion of the UTC offset; %s",
                        qore_msg_text(offset).c_str(), fmt);
                }
                return nullptr;
            }
            secs += *p - '0';
            ++p;
            if (*p) {
                if (xsink) {
                    xsink->raiseException("PARSE-SET-TIME-ZONE-ERROR", "error setting UTC offset '%s': excess text after "
                        "the seconds value; %s", qore_msg_text(offset).c_str(), fmt);
                }
                return nullptr;
            }
        }
    }

    //printd(5, "QoreTimeZoneManager::findCreateOffsetZone(%s) secs: %d\n", offset, secs);

    // this is not an error; this is the UTC offset
    if (!secs) {
        return nullptr;
    }

    // we do not need to check for '+' or '-' here; this has been verified by the caller before sending to this function
    if (*offset == '-') {
        secs = -secs;
    }

    // first search standard zones (unlocked)
    tzomap_t::iterator i = tzo_std_map.find(secs);
    if (i != tzo_std_map.end()) {
        return i->second;
    }

    // now search custom zones
    QoreAutoRWWriteLocker al(rwl_offset);
    i = tzomap.find(secs);
    if (i != tzomap.end()) {
        return i->second;
    }

    QoreString tmp;
    concatOffset(secs, tmp);
    QoreOffsetZoneInfo* ozi = new QoreOffsetZoneInfo(tmp.c_str(), secs);
    tzomap[secs] = ozi;
    //printd(5, "QoreTimeZoneManager::findCreateOffsetZone(%s) secs: %d returning %p\n", offset, secs, ozi);
    return ozi;
}

const QoreOffsetZoneInfo* QoreTimeZoneManager::findCreateOffsetZone(int seconds_east) {
    if (!seconds_east) {
        return nullptr;
    }

    QoreAutoRWWriteLocker al(rwl_offset);
    tzomap_t::iterator i = tzomap.find(seconds_east);
    if (i != tzomap.end()) {
        return i->second;
    }

    QoreString tmp;
    concatOffset(seconds_east, tmp);
    QoreOffsetZoneInfo* ozi = new QoreOffsetZoneInfo(tmp.c_str(), seconds_east);
    tzomap[seconds_east] = ozi;
    return ozi;
}

const QoreOffsetZoneInfo* QoreTimeZoneManager::findCreateCheckedOffsetZone(int64 seconds_east,
        ExceptionSink* xsink) {
    if (seconds_east > QORE_MAX_UTC_OFFSET || seconds_east < -QORE_MAX_UTC_OFFSET) {
        xsink->raiseException("TZINFO-ERROR", "invalid UTC offset " QLLD "; the offset must be less than a day: from "
            "%d to %d seconds", seconds_east, -QORE_MAX_UTC_OFFSET, QORE_MAX_UTC_OFFSET);
        return nullptr;
    }
    return findCreateOffsetZone(static_cast<int>(seconds_east));
}

const QoreOffsetZoneInfo* QoreTimeZoneManager::findCreateDataOffsetZone(int64 seconds_east, ExceptionSink* xsink) {
    if (seconds_east > QORE_MAX_DATA_UTC_OFFSET || seconds_east < -QORE_MAX_DATA_UTC_OFFSET) {
        xsink->raiseException("DESERIALIZATION-ERROR", "invalid UTC offset " QLLD " in serialized data; expecting an "
            "offset from %d to %d seconds", seconds_east, -QORE_MAX_DATA_UTC_OFFSET, QORE_MAX_DATA_UTC_OFFSET);
        return nullptr;
    }
    return findCreateOffsetZone(static_cast<int>(seconds_east));
}

int QoreTimeZoneManager::setLocalTZ(std::string fname, AbstractQoreZoneInfo* tzi) {
    localtz = tzi;
    tzmap[fname] = localtz;
    localtzname = fname;
    ++tzsize;

    printd(1, "QoreTimeZoneManager::setLocalTZ() set zoneinfo from region: %s (%s has_dst: %d utcoff: %d)\n",
        fname.c_str(), AbstractQoreZoneInfo::getRegionName(tzi), AbstractQoreZoneInfo::hasDST(tzi),
        AbstractQoreZoneInfo::getUTCOffset(tzi));

    return 0;
}

// to set the local time zone information from a file
int QoreTimeZoneManager::setLocalTZ(QoreString fname, bool quiet) {
    if (fname.empty()) {
        return -1;
    }

    ExceptionSink xsink;
    std::string fnamestr = fname.c_str();

    // a relative name is a region; so is an absolute path in the zoneinfo directory followed by a region name
    const char* region = nullptr;
    if (fnamestr[0] != '/') {
        region = fnamestr.c_str();
    } else if (fname.equalPartialPath(root, nullptr) && fnamestr.size() > root.size() + 1
            && fnamestr[root.size()] == '/') {
        const char* rest = fnamestr.c_str() + root.size() + 1;
        if (isRegionName(rest, strlen(rest))) {
            region = rest;
        }
    }

#ifndef _Q_WINDOWS
    if (region) {
        // a region is read by the region loader, never relative to the current directory
        const AbstractQoreZoneInfo* tzi = loadRegion(region, &xsink, false);
        if (!tzi) {
            xsink.clear();
            if (!quiet) {
                printd(0, "ERROR: cannot read the local time zone region %s\n", region);
            }
            return -1;
        }
        localtz = const_cast<AbstractQoreZoneInfo*>(tzi);
        localtzname = region;
        return 0;
    }
#else
    if (region) {
        // a zoneinfo region or Windows time zone name from the registry
        QoreAutoRWWriteLocker al(rwl);
        const AbstractQoreZoneInfo* tzi = processFile(region, false, &xsink);
        if (!tzi) {
            xsink.clear();
            if (!quiet) {
                printd(0, "ERROR: cannot read the local time zone region %s\n", region);
            }
            return -1;
        }
        localtz = const_cast<AbstractQoreZoneInfo*>(tzi);
        localtzname = region;
        return 0;
    }
#endif

    // any other name is an absolute path, opened exactly as given
    if (fnamestr[0] != '/') {
        return -1;
    }
#ifndef _Q_WINDOWS
    // a FIFO or a device does not block the open
    int fd;
    do {
        fd = qore_move_internal_descriptor(open(fnamestr.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        if (!quiet) {
            printd(0, "ERROR: cannot open localtime file %s: %s\n", fnamestr.c_str(), strerror(errno));
        }
        return -1;
    }
    ON_BLOCK_EXIT(close, fd);
    std::string data;
    struct stat sbuf;
    if (read_zone_fd(fd, data, sbuf)) {
        if (!quiet) {
            printd(0, "ERROR: cannot read localtime file %s\n", fnamestr.c_str());
        }
        return -1;
    }
    std::unique_ptr<QoreZoneInfo> tzi(new QoreZoneInfo(fnamestr, reinterpret_cast<const unsigned char*>(data.data()),
        data.size(), fnamestr.c_str(), &xsink));
#else
    std::unique_ptr<QoreZoneInfo> tzi(new QoreZoneInfo(fnamestr, fnamestr.c_str(), &xsink));
#endif
    if (!*(tzi.get())) {
        xsink.clear();
        if (!quiet) {
            printd(0, "ERROR: cannot read localtime file %s\n", fnamestr.c_str());
        }
        return -1;
    }

    return setLocalTZ(fnamestr, tzi.release());
}

#define MAKE_STD_ZONE(offset, name) tzo_std_map[offset] = new QoreOffsetZoneInfo((name), (offset))

QoreTimeZoneManager::QoreTimeZoneManager() : tzsize(0), our_utcoffset(0), root(ZONEINFO_LOCATION), localtz(nullptr) {
    // remove trailing "/" characters from root
    root.trim_trailing('/');

    // create offset time zones for current common time zones to make it
    // possible to have unlocked searched for these

    // UTC+01
    MAKE_STD_ZONE(1 * SECS_PER_HOUR, "+01");

    // UTC+02
    MAKE_STD_ZONE(2 * SECS_PER_HOUR, "+02");

    // UTC+03
    MAKE_STD_ZONE(3 * SECS_PER_HOUR, "+03");

    // UTC+03:30
    MAKE_STD_ZONE(3 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+03:30");

    // UTC+04
    MAKE_STD_ZONE(4 * SECS_PER_HOUR, "+04");

    // UTC+04:30
    MAKE_STD_ZONE(4 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+04:30");

    // UTC+05
    MAKE_STD_ZONE(5 * SECS_PER_HOUR, "+05");

    // UTC+05:30
    MAKE_STD_ZONE(5 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+05:30");

    // UTC+05:45
    MAKE_STD_ZONE(5 * SECS_PER_HOUR + 45 * SECS_PER_MINUTE, "+05:45");

    // UTC+06
    MAKE_STD_ZONE(6 * SECS_PER_HOUR, "+06");

    // UTC+06:30
    MAKE_STD_ZONE(6 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+06:30");

    // UTC+07
    MAKE_STD_ZONE(7 * SECS_PER_HOUR, "+07");

    // UTC+08
    MAKE_STD_ZONE(8 * SECS_PER_HOUR, "+08");

    // UTC+09
    MAKE_STD_ZONE(9 * SECS_PER_HOUR, "+09");

    // UTC+09:30
    MAKE_STD_ZONE(9 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+09:30");

    // UTC+10
    MAKE_STD_ZONE(10 * SECS_PER_HOUR, "+10");

    // UTC+10:30
    MAKE_STD_ZONE(10 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+10:30");

    // UTC+11
    MAKE_STD_ZONE(11 * SECS_PER_HOUR, "+11");

    // UTC+11:30
    MAKE_STD_ZONE(11 * SECS_PER_HOUR + 30 * SECS_PER_MINUTE, "+11:30");

    // UTC+12
    MAKE_STD_ZONE(12 * SECS_PER_HOUR, "+12");

    // UTC+12:45
    MAKE_STD_ZONE(12 * SECS_PER_HOUR + 45 * SECS_PER_MINUTE, "+12:45");

    // UTC+13
    MAKE_STD_ZONE(13 * SECS_PER_HOUR, "+13");

    // UTC+14
    MAKE_STD_ZONE(14 * SECS_PER_HOUR, "+14");

    // UTC-01
    MAKE_STD_ZONE(-1 * SECS_PER_HOUR, "-01");

    // UTC-02
    MAKE_STD_ZONE(-2 * SECS_PER_HOUR, "-02");

    // UTC-03
    MAKE_STD_ZONE(-3 * SECS_PER_HOUR, "-03");

    // UTC-03:30
    MAKE_STD_ZONE(-3 * SECS_PER_HOUR - 30 * SECS_PER_MINUTE, "-03:30");

    // UTC-04
    MAKE_STD_ZONE(-4 * SECS_PER_HOUR, "-04");

    // UTC-04:30
    MAKE_STD_ZONE(-4 * SECS_PER_HOUR - 30 * SECS_PER_MINUTE, "-04:30");

    // UTC-05
    MAKE_STD_ZONE(-5 * SECS_PER_HOUR, "-05");

    // UTC-06
    MAKE_STD_ZONE(-6 * SECS_PER_HOUR, "-06");

    // UTC-07
    MAKE_STD_ZONE(-7 * SECS_PER_HOUR, "-07");

    // UTC-08
    MAKE_STD_ZONE(-8 * SECS_PER_HOUR, "-08");

    // UTC-09
    MAKE_STD_ZONE(-9 * SECS_PER_HOUR, "-09");

    // UTC-09:30
    MAKE_STD_ZONE(-9 * SECS_PER_HOUR - 30 * SECS_PER_MINUTE, "-09:30");

    // UTC-10
    MAKE_STD_ZONE(-10 * SECS_PER_HOUR, "-10");

    // UTC-11
    MAKE_STD_ZONE(-11 * SECS_PER_HOUR, "-11");

    // UTC-12
    MAKE_STD_ZONE(-12 * SECS_PER_HOUR, "-12");
}

// type for mapping zoneinfo names to Windows names
typedef std::map<const char*, const char*, ltstr> tzmap_t;

// maps zoneinfo names to Windows names
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<tzmap_t> win_tzmap_storage;
tzmap_t& win_tzmap = win_tzmap_storage.value;

#ifdef _Q_WINDOWS
static void win_add_map(const char* win, const char* tzr) {
    assert(!strchr(tzr, ' '));
    assert(win_tzmap.find(tzr) == win_tzmap.end());

    win_tzmap[tzr] = win;
}

static const char* win_lookup_tz(const char* tzr) {
    tzmap_t::const_iterator i = win_tzmap.find(tzr);
    return i == win_tzmap.end() ? 0 : i->second;
}

static const char* win_inverse_lookup_tz(const char* tz) {
    for (tzmap_t::const_iterator it = win_tzmap.begin(); it != win_tzmap.end(); ++it) {
        if (strcmp(tz, it->second) == 0)
            return it->first;
    }
    return 0;
}

static void win_init_maps() {
    win_add_map("AUS Central Standard Time", "Australia/Darwin");
    win_add_map("AUS Eastern Standard Time", "Australia/Sydney");
    win_add_map("AUS Eastern Standard Time", "Australia/Melbourne");
    win_add_map("Afghanistan Standard Time", "Asia/Kabul");
    win_add_map("Alaskan Standard Time", "America/Anchorage");
    win_add_map("Alaskan Standard Time", "America/Juneau");
    win_add_map("Alaskan Standard Time", "America/Metlakatla");
    win_add_map("Alaskan Standard Time", "America/Nome");
    win_add_map("Alaskan Standard Time", "America/Sitka");
    win_add_map("Alaskan Standard Time", "America/Yakutat");
    win_add_map("Arab Standard Time", "Asia/Riyadh");
    win_add_map("Arab Standard Time", "Asia/Bahrain");
    win_add_map("Arab Standard Time", "Asia/Kuwait");
    win_add_map("Arab Standard Time", "Asia/Qatar");
    win_add_map("Arab Standard Time", "Asia/Aden");
    win_add_map("Arabian Standard Time", "Asia/Dubai");
    win_add_map("Arabian Standard Time", "Asia/Muscat");
    win_add_map("Arabian Standard Time", "Etc/GMT-4");
    win_add_map("Arabic Standard Time", "Asia/Baghdad");
    win_add_map("Argentina Standard Time", "America/Buenos_Aires");
    win_add_map("Argentina Standard Time", "America/Argentina/La_Rioja");
    win_add_map("Argentina Standard Time", "America/Argentina/Rio_Gallegos");
    win_add_map("Argentina Standard Time", "America/Argentina/Salta");
    win_add_map("Argentina Standard Time", "America/Argentina/San_Juan");
    win_add_map("Argentina Standard Time", "America/Argentina/San_Luis");
    win_add_map("Argentina Standard Time", "America/Argentina/Tucuman");
    win_add_map("Argentina Standard Time", "America/Argentina/Ushuaia");
    win_add_map("Argentina Standard Time", "America/Catamarca");
    win_add_map("Argentina Standard Time", "America/Cordoba");
    win_add_map("Argentina Standard Time", "America/Jujuy");
    win_add_map("Argentina Standard Time", "America/Mendoza");
    win_add_map("Atlantic Standard Time", "America/Halifax");
    win_add_map("Atlantic Standard Time", "Atlantic/Bermuda");
    win_add_map("Atlantic Standard Time", "America/Glace_Bay");
    win_add_map("Atlantic Standard Time", "America/Goose_Bay");
    win_add_map("Atlantic Standard Time", "America/Moncton");
    win_add_map("Atlantic Standard Time", "America/Thule");
    win_add_map("Azerbaijan Standard Time", "Asia/Baku");
    win_add_map("Azores Standard Time", "Atlantic/Azores");
    win_add_map("Azores Standard Time", "America/Scoresbysund");
    win_add_map("Bahia Standard Time", "America/Bahia");
    win_add_map("Bangladesh Standard Time", "Asia/Dhaka");
    win_add_map("Bangladesh Standard Time", "Asia/Thimphu");
    win_add_map("Belarus Standard Time", "Europe/Minsk");
    win_add_map("Canada Central Standard Time", "America/Regina");
    win_add_map("Canada Central Standard Time", "America/Swift_Current");
    win_add_map("Cape Verde Standard Time", "Atlantic/Cape_Verde");
    win_add_map("Cape Verde Standard Time", "Etc/GMT+1");
    win_add_map("Caucasus Standard Time", "Asia/Yerevan");
    win_add_map("Cen. Australia Standard Time", "Australia/Adelaide");
    win_add_map("Cen. Australia Standard Time", "Australia/Broken_Hill");
    win_add_map("Central America Standard Time", "America/Guatemala");
    win_add_map("Central America Standard Time", "America/Belize");
    win_add_map("Central America Standard Time", "America/Costa_Rica");
    win_add_map("Central America Standard Time", "Pacific/Galapagos");
    win_add_map("Central America Standard Time", "America/Tegucigalpa");
    win_add_map("Central America Standard Time", "America/Managua");
    win_add_map("Central America Standard Time", "America/El_Salvador");
    win_add_map("Central America Standard Time", "Etc/GMT+6");
    win_add_map("Central Asia Standard Time", "Asia/Almaty");
    win_add_map("Central Asia Standard Time", "Antarctica/Vostok");
    win_add_map("Central Asia Standard Time", "Asia/Urumqi");
    win_add_map("Central Asia Standard Time", "Indian/Chagos");
    win_add_map("Central Asia Standard Time", "Asia/Bishkek");
    win_add_map("Central Asia Standard Time", "Asia/Qyzylorda");
    win_add_map("Central Asia Standard Time", "Etc/GMT-6");
    win_add_map("Central Brazilian Standard Time", "America/Cuiaba");
    win_add_map("Central Brazilian Standard Time", "America/Campo_Grande");
    win_add_map("Central Europe Standard Time", "Europe/Budapest");
    win_add_map("Central Europe Standard Time", "Europe/Tirane");
    win_add_map("Central Europe Standard Time", "Europe/Prague");
    win_add_map("Central Europe Standard Time", "Europe/Podgorica");
    win_add_map("Central Europe Standard Time", "Europe/Belgrade");
    win_add_map("Central Europe Standard Time", "Europe/Ljubljana");
    win_add_map("Central Europe Standard Time", "Europe/Bratislava");
    win_add_map("Central European Standard Time", "Europe/Warsaw");
    win_add_map("Central European Standard Time", "Europe/Sarajevo");
    win_add_map("Central European Standard Time", "Europe/Zagreb");
    win_add_map("Central European Standard Time", "Europe/Skopje");
    win_add_map("Central Pacific Standard Time", "Pacific/Guadalcanal");
    win_add_map("Central Pacific Standard Time", "Antarctica/Macquarie");
    win_add_map("Central Pacific Standard Time", "Pacific/Ponape");
    win_add_map("Central Pacific Standard Time", "Pacific/Kosrae");
    win_add_map("Central Pacific Standard Time", "Pacific/Noumea");
    win_add_map("Central Pacific Standard Time", "Pacific/Norfolk");
    win_add_map("Central Pacific Standard Time", "Pacific/Bougainville");
    win_add_map("Central Pacific Standard Time", "Pacific/Efate");
    win_add_map("Central Pacific Standard Time", "Etc/GMT-11");
    win_add_map("Central Standard Time", "America/Chicago");
    win_add_map("Central Standard Time", "America/Winnipeg");
    win_add_map("Central Standard Time", "America/Rainy_River");
    win_add_map("Central Standard Time", "America/Rankin_Inlet");
    win_add_map("Central Standard Time", "America/Resolute");
    win_add_map("Central Standard Time", "America/Matamoros");
    win_add_map("Central Standard Time", "America/Indiana/Knox");
    win_add_map("Central Standard Time", "America/Indiana/Tell_City");
    win_add_map("Central Standard Time", "America/Menominee");
    win_add_map("Central Standard Time", "America/North_Dakota/Beulah");
    win_add_map("Central Standard Time", "America/North_Dakota/Center");
    win_add_map("Central Standard Time", "America/North_Dakota/New_Salem");
    win_add_map("Central Standard Time", "CST6CDT");
    win_add_map("Central Standard Time (Mexico)", "America/Mexico_City");
    win_add_map("Central Standard Time (Mexico)", "America/Bahia_Banderas");
    win_add_map("Central Standard Time (Mexico)", "America/Merida");
    win_add_map("Central Standard Time (Mexico)", "America/Monterrey");
    win_add_map("China Standard Time", "Asia/Shanghai");
    win_add_map("China Standard Time", "Asia/Hong_Kong");
    win_add_map("China Standard Time", "Asia/Macau");
    win_add_map("Dateline Standard Time", "Etc/GMT+12");
    win_add_map("E. Africa Standard Time", "Africa/Nairobi");
    win_add_map("E. Africa Standard Time", "Antarctica/Syowa");
    win_add_map("E. Africa Standard Time", "Africa/Djibouti");
    win_add_map("E. Africa Standard Time", "Africa/Asmera");
    win_add_map("E. Africa Standard Time", "Africa/Addis_Ababa");
    win_add_map("E. Africa Standard Time", "Indian/Comoro");
    win_add_map("E. Africa Standard Time", "Indian/Antananarivo");
    win_add_map("E. Africa Standard Time", "Africa/Khartoum");
    win_add_map("E. Africa Standard Time", "Africa/Mogadishu");
    win_add_map("E. Africa Standard Time", "Africa/Juba");
    win_add_map("E. Africa Standard Time", "Africa/Dar_es_Salaam");
    win_add_map("E. Africa Standard Time", "Africa/Kampala");
    win_add_map("E. Africa Standard Time", "Indian/Mayotte");
    win_add_map("E. Africa Standard Time", "Etc/GMT-3");
    win_add_map("E. Australia Standard Time", "Australia/Brisbane");
    win_add_map("E. Australia Standard Time", "Australia/Lindeman");
    win_add_map("E. Europe Standard Time", "Europe/Chisinau");
    win_add_map("E. South America Standard Time", "America/Sao_Paulo");
    win_add_map("Eastern Standard Time", "America/New_York");
    win_add_map("Eastern Standard Time", "America/Nassau");
    win_add_map("Eastern Standard Time", "America/Toronto");
    win_add_map("Eastern Standard Time", "America/Iqaluit");
    win_add_map("Eastern Standard Time", "America/Montreal");
    win_add_map("Eastern Standard Time", "America/Nipigon");
    win_add_map("Eastern Standard Time", "America/Pangnirtung");
    win_add_map("Eastern Standard Time", "America/Thunder_Bay");
    win_add_map("Eastern Standard Time", "America/Havana");
    win_add_map("Eastern Standard Time", "America/Port-au-Prince");
    win_add_map("Eastern Standard Time", "America/Detroit");
    win_add_map("Eastern Standard Time", "America/Indiana/Petersburg");
    win_add_map("Eastern Standard Time", "America/Indiana/Vincennes");
    win_add_map("Eastern Standard Time", "America/Indiana/Winamac");
    win_add_map("Eastern Standard Time", "America/Kentucky/Monticello");
    win_add_map("Eastern Standard Time", "America/Louisville");
    win_add_map("Eastern Standard Time", "EST5EDT");
    win_add_map("Eastern Standard Time (Mexico)", "America/Cancun");
    win_add_map("Egypt Standard Time", "Africa/Cairo");
    win_add_map("Ekaterinburg Standard Time", "Asia/Yekaterinburg");
    win_add_map("FLE Standard Time", "Europe/Kiev");
    win_add_map("FLE Standard Time", "Europe/Mariehamn");
    win_add_map("FLE Standard Time", "Europe/Sofia");
    win_add_map("FLE Standard Time", "Europe/Tallinn");
    win_add_map("FLE Standard Time", "Europe/Helsinki");
    win_add_map("FLE Standard Time", "Europe/Vilnius");
    win_add_map("FLE Standard Time", "Europe/Riga");
    win_add_map("FLE Standard Time", "Europe/Uzhgorod");
    win_add_map("FLE Standard Time", "Europe/Zaporozhye");
    win_add_map("Fiji Standard Time", "Pacific/Fiji");
    win_add_map("GMT Standard Time", "Europe/London");
    win_add_map("GMT Standard Time", "Atlantic/Canary");
    win_add_map("GMT Standard Time", "Atlantic/Faeroe");
    win_add_map("GMT Standard Time", "Europe/Guernsey");
    win_add_map("GMT Standard Time", "Europe/Dublin");
    win_add_map("GMT Standard Time", "Europe/Isle_of_Man");
    win_add_map("GMT Standard Time", "Europe/Jersey");
    win_add_map("GMT Standard Time", "Europe/Lisbon");
    win_add_map("GMT Standard Time", "Atlantic/Madeira");
    win_add_map("GTB Standard Time", "Europe/Bucharest");
    win_add_map("GTB Standard Time", "Asia/Nicosia");
    win_add_map("GTB Standard Time", "Europe/Athens");
    win_add_map("Georgian Standard Time", "Asia/Tbilisi");
    win_add_map("Greenland Standard Time", "America/Godthab");
    win_add_map("Greenwich Standard Time", "Atlantic/Reykjavik");
    win_add_map("Greenwich Standard Time", "Africa/Ouagadougou");
    win_add_map("Greenwich Standard Time", "Africa/Abidjan");
    win_add_map("Greenwich Standard Time", "Africa/Accra");
    win_add_map("Greenwich Standard Time", "Africa/Banjul");
    win_add_map("Greenwich Standard Time", "Africa/Conakry");
    win_add_map("Greenwich Standard Time", "Africa/Bissau");
    win_add_map("Greenwich Standard Time", "Africa/Monrovia");
    win_add_map("Greenwich Standard Time", "Africa/Bamako");
    win_add_map("Greenwich Standard Time", "Africa/Nouakchott");
    win_add_map("Greenwich Standard Time", "Atlantic/St_Helena");
    win_add_map("Greenwich Standard Time", "Africa/Freetown");
    win_add_map("Greenwich Standard Time", "Africa/Dakar");
    win_add_map("Greenwich Standard Time", "Africa/Sao_Tome");
    win_add_map("Greenwich Standard Time", "Africa/Lome");
    win_add_map("Hawaiian Standard Time", "Pacific/Honolulu");
    win_add_map("Hawaiian Standard Time", "Pacific/Rarotonga");
    win_add_map("Hawaiian Standard Time", "Pacific/Tahiti");
    win_add_map("Hawaiian Standard Time", "Pacific/Johnston");
    win_add_map("Hawaiian Standard Time", "Etc/GMT+10");
    win_add_map("India Standard Time", "Asia/Calcutta");
    win_add_map("Iran Standard Time", "Asia/Tehran");
    win_add_map("Israel Standard Time", "Asia/Jerusalem");
    win_add_map("Jordan Standard Time", "Asia/Amman");
    win_add_map("Kaliningrad Standard Time", "Europe/Kaliningrad");
    win_add_map("Korea Standard Time", "Asia/Seoul");
    win_add_map("Libya Standard Time", "Africa/Tripoli");
    win_add_map("Line Islands Standard Time", "Pacific/Kiritimati");
    win_add_map("Line Islands Standard Time", "Etc/GMT-14");
    win_add_map("Magadan Standard Time", "Asia/Magadan");
    win_add_map("Mauritius Standard Time", "Indian/Mauritius");
    win_add_map("Mauritius Standard Time", "Indian/Reunion");
    win_add_map("Mauritius Standard Time", "Indian/Mahe");
    win_add_map("Middle East Standard Time", "Asia/Beirut");
    win_add_map("Montevideo Standard Time", "America/Montevideo");
    win_add_map("Morocco Standard Time", "Africa/Casablanca");
    win_add_map("Morocco Standard Time", "Africa/El_Aaiun");
    win_add_map("Mountain Standard Time", "America/Denver");
    win_add_map("Mountain Standard Time", "America/Edmonton");
    win_add_map("Mountain Standard Time", "America/Cambridge_Bay");
    win_add_map("Mountain Standard Time", "America/Inuvik");
    win_add_map("Mountain Standard Time", "America/Yellowknife");
    win_add_map("Mountain Standard Time", "America/Ojinaga");
    win_add_map("Mountain Standard Time", "America/Boise");
    win_add_map("Mountain Standard Time", "MST7MDT");
    win_add_map("Mountain Standard Time (Mexico)", "America/Chihuahua");
    win_add_map("Mountain Standard Time (Mexico)", "America/Mazatlan");
    win_add_map("Myanmar Standard Time", "Asia/Rangoon");
    win_add_map("Myanmar Standard Time", "Indian/Cocos");
    win_add_map("N. Central Asia Standard Time", "Asia/Novosibirsk");
    win_add_map("N. Central Asia Standard Time", "Asia/Omsk");
    win_add_map("Namibia Standard Time", "Africa/Windhoek");
    win_add_map("Nepal Standard Time", "Asia/Katmandu");
    win_add_map("New Zealand Standard Time", "Pacific/Auckland");
    win_add_map("New Zealand Standard Time", "Antarctica/McMurdo");
    win_add_map("Newfoundland Standard Time", "America/St_Johns");
    win_add_map("North Asia East Standard Time", "Asia/Irkutsk");
    win_add_map("North Asia Standard Time", "Asia/Krasnoyarsk");
    win_add_map("North Asia Standard Time", "Asia/Novokuznetsk");
    win_add_map("North Korea Standard Time", "Asia/Pyongyang");
    win_add_map("Pacific SA Standard Time", "America/Santiago");
    win_add_map("Pacific SA Standard Time", "Antarctica/Palmer");
    win_add_map("Pacific Standard Time", "America/Los_Angeles");
    win_add_map("Pacific Standard Time", "America/Vancouver");
    win_add_map("Pacific Standard Time", "America/Dawson");
    win_add_map("Pacific Standard Time", "America/Whitehorse");
    win_add_map("Pacific Standard Time", "America/Tijuana");
    win_add_map("Pacific Standard Time", "America/Santa_Isabel");
    win_add_map("Pacific Standard Time", "PST8PDT");
    win_add_map("Pakistan Standard Time", "Asia/Karachi");
    win_add_map("Paraguay Standard Time", "America/Asuncion");
    win_add_map("Romance Standard Time", "Europe/Paris");
    win_add_map("Romance Standard Time", "Europe/Brussels");
    win_add_map("Romance Standard Time", "Europe/Copenhagen");
    win_add_map("Romance Standard Time", "Europe/Madrid");
    win_add_map("Romance Standard Time", "Africa/Ceuta");
    win_add_map("Russia Time Zone 10", "Asia/Srednekolymsk");
    win_add_map("Russia Time Zone 11", "Asia/Kamchatka");
    win_add_map("Russia Time Zone 11", "Asia/Anadyr");
    win_add_map("Russia Time Zone 3", "Europe/Samara");
    win_add_map("Russian Standard Time", "Europe/Moscow");
    win_add_map("Russian Standard Time", "Europe/Simferopol");
    win_add_map("Russian Standard Time", "Europe/Volgograd");
    win_add_map("SA Eastern Standard Time", "America/Cayenne");
    win_add_map("SA Eastern Standard Time", "Antarctica/Rothera");
    win_add_map("SA Eastern Standard Time", "America/Fortaleza");
    win_add_map("SA Eastern Standard Time", "America/Araguaina");
    win_add_map("SA Eastern Standard Time", "America/Belem");
    win_add_map("SA Eastern Standard Time", "America/Maceio");
    win_add_map("SA Eastern Standard Time", "America/Recife");
    win_add_map("SA Eastern Standard Time", "America/Santarem");
    win_add_map("SA Eastern Standard Time", "Atlantic/Stanley");
    win_add_map("SA Eastern Standard Time", "America/Paramaribo");
    win_add_map("SA Eastern Standard Time", "Etc/GMT+3");
    win_add_map("SA Pacific Standard Time", "America/Bogota");
    win_add_map("SA Pacific Standard Time", "America/Rio_Branco");
    win_add_map("SA Pacific Standard Time", "America/Eirunepe");
    win_add_map("SA Pacific Standard Time", "America/Coral_Harbour");
    win_add_map("SA Pacific Standard Time", "Pacific/Easter");
    win_add_map("SA Pacific Standard Time", "America/Guayaquil");
    win_add_map("SA Pacific Standard Time", "America/Jamaica");
    win_add_map("SA Pacific Standard Time", "America/Cayman");
    win_add_map("SA Pacific Standard Time", "America/Panama");
    win_add_map("SA Pacific Standard Time", "America/Lima");
    win_add_map("SA Pacific Standard Time", "Etc/GMT+5");
    win_add_map("SA Western Standard Time", "America/La_Paz");
    win_add_map("SA Western Standard Time", "America/Antigua");
    win_add_map("SA Western Standard Time", "America/Anguilla");
    win_add_map("SA Western Standard Time", "America/Aruba");
    win_add_map("SA Western Standard Time", "America/Barbados");
    win_add_map("SA Western Standard Time", "America/St_Barthelemy");
    win_add_map("SA Western Standard Time", "America/Kralendijk");
    win_add_map("SA Western Standard Time", "America/Manaus");
    win_add_map("SA Western Standard Time", "America/Boa_Vista");
    win_add_map("SA Western Standard Time", "America/Porto_Velho");
    win_add_map("SA Western Standard Time", "America/Blanc-Sablon");
    win_add_map("SA Western Standard Time", "America/Curacao");
    win_add_map("SA Western Standard Time", "America/Dominica");
    win_add_map("SA Western Standard Time", "America/Santo_Domingo");
    win_add_map("SA Western Standard Time", "America/Grenada");
    win_add_map("SA Western Standard Time", "America/Guadeloupe");
    win_add_map("SA Western Standard Time", "America/Guyana");
    win_add_map("SA Western Standard Time", "America/St_Kitts");
    win_add_map("SA Western Standard Time", "America/St_Lucia");
    win_add_map("SA Western Standard Time", "America/Marigot");
    win_add_map("SA Western Standard Time", "America/Martinique");
    win_add_map("SA Western Standard Time", "America/Montserrat");
    win_add_map("SA Western Standard Time", "America/Puerto_Rico");
    win_add_map("SA Western Standard Time", "America/Lower_Princes");
    win_add_map("SA Western Standard Time", "America/Grand_Turk");
    win_add_map("SA Western Standard Time", "America/Port_of_Spain");
    win_add_map("SA Western Standard Time", "America/St_Vincent");
    win_add_map("SA Western Standard Time", "America/Tortola");
    win_add_map("SA Western Standard Time", "America/St_Thomas");
    win_add_map("SA Western Standard Time", "Etc/GMT+4");
    win_add_map("SE Asia Standard Time", "Asia/Bangkok");
    win_add_map("SE Asia Standard Time", "Antarctica/Davis");
    win_add_map("SE Asia Standard Time", "Indian/Christmas");
    win_add_map("SE Asia Standard Time", "Asia/Jakarta");
    win_add_map("SE Asia Standard Time", "Asia/Pontianak");
    win_add_map("SE Asia Standard Time", "Asia/Phnom_Penh");
    win_add_map("SE Asia Standard Time", "Asia/Vientiane");
    win_add_map("SE Asia Standard Time", "Asia/Hovd");
    win_add_map("SE Asia Standard Time", "Asia/Saigon");
    win_add_map("SE Asia Standard Time", "Etc/GMT-7");
    win_add_map("Samoa Standard Time", "Pacific/Apia");
    win_add_map("Singapore Standard Time", "Asia/Singapore");
    win_add_map("Singapore Standard Time", "Asia/Brunei");
    win_add_map("Singapore Standard Time", "Asia/Makassar");
    win_add_map("Singapore Standard Time", "Asia/Kuala_Lumpur");
    win_add_map("Singapore Standard Time", "Asia/Kuching");
    win_add_map("Singapore Standard Time", "Asia/Manila");
    win_add_map("Singapore Standard Time", "Etc/GMT-8");
    win_add_map("South Africa Standard Time", "Africa/Johannesburg");
    win_add_map("South Africa Standard Time", "Africa/Bujumbura");
    win_add_map("South Africa Standard Time", "Africa/Gaborone");
    win_add_map("South Africa Standard Time", "Africa/Lubumbashi");
    win_add_map("South Africa Standard Time", "Africa/Maseru");
    win_add_map("South Africa Standard Time", "Africa/Blantyre");
    win_add_map("South Africa Standard Time", "Africa/Maputo");
    win_add_map("South Africa Standard Time", "Africa/Kigali");
    win_add_map("South Africa Standard Time", "Africa/Mbabane");
    win_add_map("South Africa Standard Time", "Africa/Lusaka");
    win_add_map("South Africa Standard Time", "Africa/Harare");
    win_add_map("South Africa Standard Time", "Etc/GMT-2");
    win_add_map("Sri Lanka Standard Time", "Asia/Colombo");
    win_add_map("Syria Standard Time", "Asia/Damascus");
    win_add_map("Taipei Standard Time", "Asia/Taipei");
    win_add_map("Tasmania Standard Time", "Australia/Hobart");
    win_add_map("Tasmania Standard Time", "Australia/Currie");
    win_add_map("Tokyo Standard Time", "Asia/Tokyo");
    win_add_map("Tokyo Standard Time", "Asia/Jayapura");
    win_add_map("Tokyo Standard Time", "Pacific/Palau");
    win_add_map("Tokyo Standard Time", "Asia/Dili");
    win_add_map("Tokyo Standard Time", "Etc/GMT-9");
    win_add_map("Tonga Standard Time", "Pacific/Tongatapu");
    win_add_map("Tonga Standard Time", "Pacific/Enderbury");
    win_add_map("Tonga Standard Time", "Pacific/Fakaofo");
    win_add_map("Tonga Standard Time", "Etc/GMT-13");
    win_add_map("Turkey Standard Time", "Europe/Istanbul");
    win_add_map("US Eastern Standard Time", "America/Indianapolis");
    win_add_map("US Eastern Standard Time", "America/Indiana/Marengo");
    win_add_map("US Eastern Standard Time", "America/Indiana/Vevay");
    win_add_map("US Mountain Standard Time", "America/Phoenix");
    win_add_map("US Mountain Standard Time", "America/Dawson_Creek");
    win_add_map("US Mountain Standard Time", "America/Creston");
    win_add_map("US Mountain Standard Time", "America/Fort_Nelson");
    win_add_map("US Mountain Standard Time", "America/Hermosillo");
    win_add_map("US Mountain Standard Time", "Etc/GMT+7");
    win_add_map("UTC", "Etc/GMT");
    win_add_map("UTC", "America/Danmarkshavn");
    win_add_map("UTC+12", "Etc/GMT-12");
    win_add_map("UTC+12", "Pacific/Tarawa");
    win_add_map("UTC+12", "Pacific/Majuro");
    win_add_map("UTC+12", "Pacific/Kwajalein");
    win_add_map("UTC+12", "Pacific/Nauru");
    win_add_map("UTC+12", "Pacific/Funafuti");
    win_add_map("UTC+12", "Pacific/Wake");
    win_add_map("UTC+12", "Pacific/Wallis");
    win_add_map("UTC-02", "Etc/GMT+2");
    win_add_map("UTC-02", "America/Noronha");
    win_add_map("UTC-02", "Atlantic/South_Georgia");
    win_add_map("UTC-11", "Etc/GMT+11");
    win_add_map("UTC-11", "Pacific/Pago_Pago");
    win_add_map("UTC-11", "Pacific/Niue");
    win_add_map("UTC-11", "Pacific/Midway");
    win_add_map("Ulaanbaatar Standard Time", "Asia/Ulaanbaatar");
    win_add_map("Ulaanbaatar Standard Time", "Asia/Choibalsan");
    win_add_map("Venezuela Standard Time", "America/Caracas");
    win_add_map("Vladivostok Standard Time", "Asia/Vladivostok");
    win_add_map("Vladivostok Standard Time", "Asia/Sakhalin");
    win_add_map("Vladivostok Standard Time", "Asia/Ust-Nera");
    win_add_map("W. Australia Standard Time", "Australia/Perth");
    win_add_map("W. Australia Standard Time", "Antarctica/Casey");
    win_add_map("W. Central Africa Standard Time", "Africa/Lagos");
    win_add_map("W. Central Africa Standard Time", "Africa/Luanda");
    win_add_map("W. Central Africa Standard Time", "Africa/Porto-Novo");
    win_add_map("W. Central Africa Standard Time", "Africa/Kinshasa");
    win_add_map("W. Central Africa Standard Time", "Africa/Bangui");
    win_add_map("W. Central Africa Standard Time", "Africa/Brazzaville");
    win_add_map("W. Central Africa Standard Time", "Africa/Douala");
    win_add_map("W. Central Africa Standard Time", "Africa/Algiers");
    win_add_map("W. Central Africa Standard Time", "Africa/Libreville");
    win_add_map("W. Central Africa Standard Time", "Africa/Malabo");
    win_add_map("W. Central Africa Standard Time", "Africa/Niamey");
    win_add_map("W. Central Africa Standard Time", "Africa/Ndjamena");
    win_add_map("W. Central Africa Standard Time", "Africa/Tunis");
    win_add_map("W. Central Africa Standard Time", "Etc/GMT-1");
    win_add_map("W. Europe Standard Time", "Europe/Berlin");
    win_add_map("W. Europe Standard Time", "Europe/Andorra");
    win_add_map("W. Europe Standard Time", "Europe/Vienna");
    win_add_map("W. Europe Standard Time", "Europe/Zurich");
    win_add_map("W. Europe Standard Time", "Europe/Busingen");
    win_add_map("W. Europe Standard Time", "Europe/Gibraltar");
    win_add_map("W. Europe Standard Time", "Europe/Rome");
    win_add_map("W. Europe Standard Time", "Europe/Vaduz");
    win_add_map("W. Europe Standard Time", "Europe/Luxembourg");
    win_add_map("W. Europe Standard Time", "Europe/Monaco");
    win_add_map("W. Europe Standard Time", "Europe/Malta");
    win_add_map("W. Europe Standard Time", "Europe/Amsterdam");
    win_add_map("W. Europe Standard Time", "Europe/Oslo");
    win_add_map("W. Europe Standard Time", "Europe/Stockholm");
    win_add_map("W. Europe Standard Time", "Arctic/Longyearbyen");
    win_add_map("W. Europe Standard Time", "Europe/San_Marino");
    win_add_map("W. Europe Standard Time", "Europe/Vatican");
    win_add_map("West Asia Standard Time", "Asia/Tashkent");
    win_add_map("West Asia Standard Time", "Antarctica/Mawson");
    win_add_map("West Asia Standard Time", "Asia/Oral");
    win_add_map("West Asia Standard Time", "Asia/Aqtau");
    win_add_map("West Asia Standard Time", "Asia/Aqtobe");
    win_add_map("West Asia Standard Time", "Indian/Maldives");
    win_add_map("West Asia Standard Time", "Indian/Kerguelen");
    win_add_map("West Asia Standard Time", "Asia/Dushanbe");
    win_add_map("West Asia Standard Time", "Asia/Ashgabat");
    win_add_map("West Asia Standard Time", "Asia/Samarkand");
    win_add_map("West Asia Standard Time", "Etc/GMT-5");
    win_add_map("West Pacific Standard Time", "Pacific/Port_Moresby");
    win_add_map("West Pacific Standard Time", "Antarctica/DumontDUrville");
    win_add_map("West Pacific Standard Time", "Pacific/Truk");
    win_add_map("West Pacific Standard Time", "Pacific/Guam");
    win_add_map("West Pacific Standard Time", "Pacific/Saipan");
    win_add_map("West Pacific Standard Time", "Etc/GMT-10");
    win_add_map("Yakutsk Standard Time", "Asia/Yakutsk");
    win_add_map("Yakutsk Standard Time", "Asia/Chita");
    win_add_map("Yakutsk Standard Time", "Asia/Khandyga");
}

/*
static int wdate2date(const SYSTEMTIME& st, DateTime &dt) {
    dt.setDate(0, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds * 1000);
    return 0;
}
*/
static int wdate2str(const SYSTEMTIME& st, QoreString& str) {
    str.sprintf("year: %d mon: %d day: %d dow: %d %02d:%02d:%02d.%03d", st.wYear, st.wMonth, st.wDay, st.wDayOfWeek,
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds * 1000);
    return 0;
}

static int wchar2utf8(const wchar_t *wstr, QoreString& str) {
    size_t len = WideCharToMultiByte(CP_UTF8, 0, wstr, -1, 0, 0, 0, 0);
    if (!len)
        return -1;
    str.reserve(len);
    WideCharToMultiByte(CP_UTF8, 0, wstr, -1, (LPSTR)str.c_str(), len, 0, 0);
    str.terminate(len);
    return 0;
}

static LONG wopenkey(HKEY hKey, const char* path, REGSAM samDesired, HKEY* pkey) {
    return RegOpenKeyEx(hKey, path, 0, samDesired, pkey);
}

#define WERR_SIZE 2048
QoreStringNode* get_windows_err(LONG rc) {
    QoreStringNode* desc = new QoreStringNode;
    desc->reserve(WERR_SIZE);
    DWORD drc = FormatMessage(FORMAT_MESSAGE_FROM_SYSTEM, 0, rc, LANG_USER_DEFAULT, (LPTSTR)desc->c_str(), WERR_SIZE,
        0);
    desc->terminate(drc);
    if (!drc) {
        desc->sprintf("FormatMessage() failed to retrieve error message for code %d", rc);
    } else {
        desc->trim();
    }
    return desc;
}

static int wgetregstr(HKEY hk, const char* name, QoreString& val, ExceptionSink* xsink) {
    DWORD size = 0;
    LONG rc = RegQueryValueEx(hk, name, 0, 0, 0, &size);
    if (rc != ERROR_SUCCESS) {
        xsink->raiseException("TZINFO-ERROR", get_windows_err(rc));
        return -1;
    }
    val.reserve(size);

    rc = RegQueryValueEx(hk, name, 0, 0, (LPBYTE)val.c_str(), &size);
    if (rc != ERROR_SUCCESS) {
        xsink->raiseException("TZINFO-ERROR", get_windows_err(rc));
        return -1;
    }
    val.terminate(size);
    //printd(5, "wgetregstr(%s) got: %s\n", name, val.c_str());
    return 0;
}

typedef struct _REG_TZI_FORMAT {
    LONG Bias;
    LONG StandardBias;
    LONG DaylightBias;
    SYSTEMTIME StandardDate;
    SYSTEMTIME DaylightDate;
} REG_TZI_FORMAT;

#define WTZ_INFO WTZ_KEY "\\"

QoreWindowsZoneInfo::QoreWindowsZoneInfo(const char* n_name, ExceptionSink* xsink) : valid(false), rule(false),
        daylight_first(false), dst_off(0) {
    QoreString key(WTZ_INFO);
    key.concat(n_name);

    HKEY hk;
    LONG rc = wopenkey(HKEY_LOCAL_MACHINE, key.c_str(), KEY_QUERY_VALUE, &hk);
    if (!rc) { // success -> find zoneinfo name
        const char* zoneinfoName = win_inverse_lookup_tz(n_name);
        name = zoneinfoName ? zoneinfoName : n_name;
    } else {
        // try to lookup Windows timezone name from zoneinfo name
        const char* wz = win_lookup_tz(n_name);
        if (wz) {
            key.set(WTZ_INFO);
            key.concat(wz);
            rc = wopenkey(HKEY_LOCAL_MACHINE, key.c_str(), KEY_QUERY_VALUE, &hk);
            if (!rc)
                name = n_name;
        }

        if (rc) {
            QoreStringNode* desc = get_windows_err(rc);
            desc->prepend("': ");
            desc->prepend(key.c_str());
            desc->prepend("error opening windows registry key '");
            xsink->raiseException("TZINFO-ERROR", desc);
            return;
        }
    }
    ON_BLOCK_EXIT(RegCloseKey, hk);

    if (wgetregstr(hk, "Display", display, xsink))
        return;
    if (wgetregstr(hk, "Dlt", daylight, xsink))
        return;
    if (wgetregstr(hk, "Std", standard, xsink))
        return;

    // get TZI value
    REG_TZI_FORMAT tzi;
    DWORD size = sizeof(tzi);
    rc = RegQueryValueEx(hk, "TZI", 0, 0, (BYTE *)&tzi, &size);
    if (rc) {
        xsink->raiseException("TZINFO-ERROR", get_windows_err(rc));
        return;
    }

#ifdef DEBUG
    QoreString sd, dd;
    wdate2str(tzi.StandardDate, sd);
    wdate2str(tzi.DaylightDate, dd);
    printd(5, "QoreWindowsZoneInfo::QoreWindowsZoneInfo(%s) bias: %ld standardbias: %ld daylightbias: %ld "
        "standarddate: %s daylightdate: %s\n", n_name, tzi.Bias, tzi.StandardBias, tzi.DaylightBias, sd.c_str(),
        dd.c_str());
#endif

    // convert to seconds east
    utcoff = tzi.Bias * -60 + tzi.StandardBias * -60;
    if (tzi.DaylightBias) {
        dst_off = tzi.Bias * -60 + tzi.DaylightBias * -60;
        has_dst = true;
    }

    daylight_date = tzi.DaylightDate;
    standard_date = tzi.StandardDate;

    valid = true;
    if (!has_dst)
        return;

    if (!standard_date.wYear && !daylight_date.wYear) {
        rule = true;
        if (daylight_date.wMonth < standard_date.wMonth) {
            daylight_first = true;
        }

        if (standard_date.wDay < 1 || standard_date.wDay > 5 || daylight_date.wDay < 1 || daylight_date.wDay > 5) {
            assert(false);
            valid = false;
        }
    } else {
        // cannot handle this yet
        assert(false);
        valid = false;
    }

    //printd(5, "QoreWindowsZoneInfo::QoreWindowsZoneInfo(%s) utcoff: %d has_dst: %d dst_off: %d\n", n_name, utcoff, has_dst, dst_off);
}

int QoreWindowsZoneInfo::getUTCOffsetImpl(int64 epoch_offset, bool &is_dst, const char*& zone_name,
        QoreUTCOffsetSpan* span) const {
    if (span) {
        // the transitions are not given: not known with daylight saving time
        span->since = has_dst ? 0 : UINT64_MAX;
        span->until = span->since;
    }
    if (has_dst) {
        int64 dst, std;
        qore_simple_tm tm;
        tm.set(epoch_offset, 0);
        getTransitions(tm.year, dst, std);
        if (daylight_first) {
            is_dst = epoch_offset < dst || epoch_offset >= std ? false : true;
        } else {
            is_dst = epoch_offset < std || epoch_offset >= dst ? false : true;
        }
    } else {
        is_dst = false;
    }

    zone_name = is_dst ? daylight.c_str() : standard.c_str();
    return is_dst ? dst_off : utcoff;
}

static int64 wget_trans_date(int year, SYSTEMTIME date, int utc_offset) {
    // get the day of the week of the first day of the transition month (Sun = 0)
    int dow = qore_date_info::getDayOfWeek(year, date.wMonth, 1);

    // get the last day of the month
    int ld = qore_date_info::getLastDayOfMonth(date.wMonth, year);

    // get transition date in month
    // first date date of first occurrence of the day in the month
    int day = date.wDayOfWeek - dow;
    if (day < 0) {
        day += 7;
    }
    ++day;

    day += (date.wDay - 1) * 7;
    if (day > ld) {
        day -= 7;
    }

    QoreString td;
    wdate2str(date, td);
    //printf("wget_trans_date(year: %d, trans: %s, utc_offset: %d) day: %d (dow: %d, ld: %d)\n", year, td.c_str(),
    //    utc_offset, day, dow, ld);

    // get epoch offset for this date as UTC
    int64 rc = qore_date_info::getEpochSeconds(year, date.wMonth, day, date.wHour, date.wMinute, date.wSecond);

    // return with local time offset added
    return rc - utc_offset;
}

void QoreWindowsZoneInfo::getTransitions(int year, int64 &dst, int64 &std) const {
    dst = wget_trans_date(year, daylight_date, utcoff);
    std = wget_trans_date(year, standard_date, dst_off);
}
#endif

namespace {
// A rule supplied by TZ applies at every instant, just like the footer of a TZif file without transitions.
class PosixLocalZone final : public AbstractQoreZoneInfo {
    QorePosixTzRule rule;

    int getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
            QoreUTCOffsetSpan* span) const override {
        return rule.getUTCOffset(epoch_offset, is_dst, zone_name, nullptr, span);
    }

public:
    PosixLocalZone(const std::string& spec, QorePosixTzRule&& r)
            : AbstractQoreZoneInfo(spec, r.getStandardOffset()), rule(std::move(r)) {
        has_dst = rule.hasDST();
    }
};
}

void QoreTimeZoneManager::init_intern(QoreString& TZ) {
    if (SysEnv.get("TZ", TZ)) {
        setFromLocalTimeFile();
        return;
    }

    const char* spec = TZ.c_str();
    if (*spec == ':') {
        ++spec;
    }
    // Empty TZ means UTC. Prefer a zoneinfo file for names like EST5EDT that can also be rules.
    if (!*spec || !setLocalTZ(spec, true)) {
        return;
    }

    ExceptionSink xsink;
    QorePosixTzRule rule;
    if (!rule.parse(spec, strlen(spec), "TZ", &xsink)) {
        setLocalTZ(spec, new PosixLocalZone(spec, std::move(rule)));
        return;
    }
    xsink.clear();
    qore_stderr_printf("warning: unknown time zone TZ='%s', using UTC\n", TZ.c_str());
}

void QoreTimeZoneManager::init() {
    // set localtime path prefix
    {
        std::string path = LOCALTIME_LOCATION;
#ifdef HAVE_REALPATH
        char* new_name = nullptr;
        new_name = realpath(path.c_str(), nullptr);
        if (new_name) {
            ON_BLOCK_EXIT(free, new_name);
            AbstractQoreZoneInfo::localtime_location = new_name;
            char* p = strstr(new_name, "zoneinfo/");
            if (p) {
                *(p + 8) = '\0';
                path = new_name;
            }
        }
#endif
        if (AbstractQoreZoneInfo::localtime_location.empty()) {
            AbstractQoreZoneInfo::localtime_location = LOCALTIME_LOCATION;
        }
        AbstractQoreZoneInfo::localtime_path_prefix = path;
        AbstractQoreZoneInfo::localtime_path_prefix += "/";
    }

    QoreString TZ(QCS_USASCII);

#ifndef _Q_WINDOWS
    init_intern(TZ);
#endif

#ifdef SOLARIS
    // on solaris try to parse /etc/TIMEZONE if TZ is not set
    if (!localtz) {
        QoreFile f;

        if (!f.open("/etc/TIMEZONE")) {
            while (!f.readLine(TZ)) {
                if (!strncmp(TZ.c_str(), "TZ=", 3)) {
                    // remove "TZ=" from string
                    TZ.splice(0, 3, NULL);
                    // remove trailing whitespace and '\n' from string
                    TZ.trim_trailing();
                    // set local time zone region
                    setLocalTZ(TZ);

                    break;
                }
            }
        }
    }
#endif
#ifdef _Q_WINDOWS
    win_init_maps();
    TIME_ZONE_INFORMATION tzi;
    int rc = GetTimeZoneInformation(&tzi);
    // assume UTC if no zone info is available
    if (rc == TIME_ZONE_ID_UNKNOWN) {
        printd(0, "QoreTimeZoneManager::init() Windows GetTimeZoneInformation returned TIME_ZONE_ID_UNKNOWN, "
            "assuming UTC\n");
    } else {
        ExceptionSink xsink;

        if (!SysEnv.get("TZ", TZ)) {
            std::unique_ptr<QoreWindowsZoneInfo> twzi(new QoreWindowsZoneInfo(TZ.c_str(), &xsink));
            if (!*(twzi.get())) {
                xsink.clear();
                printd(1, "error reading windows registry while setting local time zone: %s\n", TZ.c_str());
            } else
                setLocalTZ(TZ.c_str(), twzi.release());
            return;
        }

        QoreString sn;
        wchar2utf8(tzi.StandardName, sn);

        // try to set the local time zone from the standard zone name
        std::unique_ptr<QoreWindowsZoneInfo> twzi(new QoreWindowsZoneInfo(sn.c_str(), &xsink));
        if (!*(twzi.get())) {
            //xsink.handleExceptions();
            xsink.clear();
            printd(1, "error reading windows registry while setting local time zone: %s\n", sn.c_str());
            return;
        }

        setLocalTZ(sn.c_str(), twzi.release());
    }
#endif

    // if no local time zone has been set, then set to UTC
    if (!localtz) {
        setLocalTZ("UTC");
    }
}

void QoreTimeZoneManager::setFromLocalTimeFile() {
    // see if file exists
    struct stat sbuf;
    if (!stat(AbstractQoreZoneInfo::localtime_location.c_str(), &sbuf)) {
        setLocalTZ(AbstractQoreZoneInfo::localtime_location.c_str());
#ifdef DEBUG
    } else {
        printd(0, "cannot determine local time region: could not stat() %s: %s\n",
            AbstractQoreZoneInfo::localtime_location.c_str(), strerror(errno));
#endif
    }
}

bool QoreTimeZoneManager::isRegionName(const char* region, size_t len) {
    assert(region);
    // real region names are short; a long one is refused before anything is done with it
    if (len > MaxRegionNameLength) {
        return false;
    }
    // an empty name and a leading '/' (an empty first component) are refused by the component check below
    size_t component = 0;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = static_cast<unsigned char>(region[i]);
        if (c == '/') {
            // an empty component: a leading, trailing or repeated '/'
            if (!component) {
                return false;
            }
            component = 0;
            continue;
        }
        // ASCII letters, digits, '_', '+' and '-' only: no '.', backslash, NUL or any other character
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '+'
                || c == '-')) {
            return false;
        }
        ++component;
    }
    return component > 0;
}

//! returns a string with NUL characters for a message, not cut at its first NUL character (it would be another name)
/** Each NUL character is shown as \c "\x00" and each backslash as \c "\\", so that a literal \c "\x00" in the string
    cannot look like a NUL character; the text between them is given as qore_msg_text() gives it, valid in the
    default encoding (qore#9064).  The result is cut only at a NUL character or a backslash: once more than 256 bytes
    are shown there, the rest is left out and \c "..." follows.  The text between two of them is never cut here, nor
    by qore_msg_text() when it is valid (it cuts only escaped text, after 256 bytes), so the size of the result is
    bounded by that of \a text, not by 256 bytes
*/
static std::string tz_msg_nul_text(const QoreString& text) {
    static constexpr size_t max_out_bytes = 256;
    const char* str = text.c_str();
    const size_t len = text.size();
    std::string shown;
    size_t start = 0;
    for (size_t i = 0; i <= len; ++i) {
        if (i == len || !str[i] || str[i] == '\\') {
            if (i > start) {
                shown += qore_msg_text(std::string(str + start, i - start).c_str());
            }
            if (i < len) {
                shown += str[i] ? "\\\\" : "\\x00";
            }
            if (shown.size() > max_out_bytes) {
                if (i < len) {
                    shown += "...";
                }
                break;
            }
            start = i + 1;
        }
    }
    return shown;
}

void QoreTimeZoneManager::raiseUnknownRegion(const QoreString& region, ExceptionSink* xsink) {
    // the region is shown whole, with each NUL character as "\x00"
    raiseUnknownRegion(tz_msg_nul_text(region).c_str(), xsink);
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findDataRegion(const QoreString& region, ExceptionSink* xsink) {
    // cut at a NUL character, the name would be another name
    if (strlen(region.c_str()) != region.size()) {
        raiseUnknownRegion(region, xsink);
        return nullptr;
    }
    // Qore 2.2 named the local zone of a host without a named zone by the path of its file: exactly this name, as
    // Qore 2.2 wrote it, is the local zone of the reading process, without file access (qore#10039)
    static constexpr char qore_2_2_local_zone_name[] = "/etc/localtime";
    if (region.size() == sizeof(qore_2_2_local_zone_name) - 1
            && !memcmp(region.c_str(), qore_2_2_local_zone_name, region.size())) {
        return getLocalZoneInfo();
    }
    // the local zone by its name, or a region by its canonical name; never a path
    return findLoadDataRegion(region.c_str(), xsink);
}

void QoreTimeZoneManager::raiseUnknownRegion(const char* region, ExceptionSink* xsink) {
    assert(region);
    xsink->raiseException("TZINFO-ERROR", "unknown time zone region \"%s\"", qore_msg_text(region).c_str());
}

bool QoreTimeZoneManager::isPathName(const char* name) {
    assert(name);
    return *name == '.' || q_absolute_path(name);
}

//! true if the parse options restrict a functional domain
static bool qore_tz_po_restricted(const QoreParseOptions& po) {
    return po.hasAny(QoreParseOptions(QDOM_ALL & ~(QDOM_INJECTION | QDOM_DEBUGGER | QDOM_IN_MODULE)));
}

void QoreTimeZoneManager::raiseRestrictedPath(const char* name, ExceptionSink* xsink) {
    xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "cannot load a time zone from path '%s': restricted code can "
        "load time zone regions only", qore_msg_path(name).c_str());
}

void QoreTimeZoneManager::raiseRestrictedPath(const QoreString& name, ExceptionSink* xsink) {
    const char* str = name.c_str();
    if (strlen(str) == name.size()) {
        raiseRestrictedPath(str, xsink);
        return;
    }
    // a path with a NUL character is shown whole, as cut at the first one it would name another file
    xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "cannot load a time zone from path '%s': restricted code can "
        "load time zone regions only", tz_msg_nul_text(name).c_str());
}

bool QoreTimeZoneManager::callerRestricted() {
    // code that a sandbox governs
    {
        QoreSandboxManagerHelper policy(QoreSandboxManagerHelper::Policy);
        if (policy) {
            return true;
        }
    }
    // the code that calls the library, found past the code of modules (a module's code acts for its caller), with the
    // restrictions of objects and callbacks that restricted code created; the host Program is not restricted
    if (!qore_caller_restricts_domain(QDOM_ALL)) {
        return false;
    }
    QoreProgram* caller = qore_get_calling_program();
    return !caller || !qore_program_private::get(*caller)->tz_host;
}

bool QoreTimeZoneManager::programRestricted(QoreProgram* pgm) {
    assert(pgm);
    qore_program_private* priv = qore_program_private::get(*pgm);
    if (priv->hasSandboxManager()) {
        return true;
    }
    return !priv->tz_host && qore_tz_po_restricted(qore_program_private::readParseOptions(*pgm));
}

int QoreTimeZoneManager::checkRegion(const QoreString& region, bool is_path, ExceptionSink* xsink) {
    // a name that is a path is loaded as a path (findLoadRegion() passes it to findLoadRegionFromPath()); restricted
    // code that cannot load paths at all (no sandbox, or one without a time zone path budget; qore#7566) gets the
    // error of a path that it cannot load first, whatever the path
    if (is_path || isPathName(region.c_str())) {
        if (callerRestrictedForPaths() && !callerSandboxGrantsPaths()) {
            raiseRestrictedPath(region, xsink);
            return -1;
        }
        return q_check_no_nul(region.c_str(), region.size(), "time zone region or path",
            "time zone regions and paths", "TZINFO-ERROR", xsink);
    }
    if (region.empty()) {
        return 0;
    }
    // a region names a file in the zoneinfo directory; findLoadRegion() accepts only a canonical region name, but a
    // region with a NUL character must be refused here, as findLoadRegion() would see it cut at the NUL character
    const char* str = region.c_str();
    if (strlen(str) != region.size()) {
        raiseUnknownRegion(region, xsink);
        return -1;
    }
    // no region has a backslash or a ".." or empty path component
    if (strchr(str, '\\')) {
        raiseUnknownRegion(str, xsink);
        return -1;
    }
    const char* p = str;
    while (true) {
        const char* end = strchr(p, '/');
        size_t len = end ? static_cast<size_t>(end - p) : strlen(p);
        if (!len || (len == 2 && p[0] == '.' && p[1] == '.')) {
            raiseUnknownRegion(str, xsink);
            return -1;
        }
        if (!end) {
            break;
        }
        p = end + 1;
    }
    return 0;
}

#ifndef _Q_WINDOWS
namespace {
//! closes the descriptors of the directories of a path walk
class DirFdStack {
public:
    DirFdStack() = default;
    ~DirFdStack() {
        while (!fds.empty()) {
            pop();
        }
    }
    DirFdStack(const DirFdStack&) = delete;
    DirFdStack& operator=(const DirFdStack&) = delete;

    //! takes ownership of the descriptor; it is closed if it cannot be stored
    void push(int fd) {
        assert(fd >= 0);
        try {
            fds.push_back(fd);
        } catch (...) {
            ::close(fd);
            throw;
        }
    }
    void pop() {
        assert(!fds.empty());
        ::close(fds.back());
        fds.pop_back();
    }
    //! closes all but the first descriptor (the zoneinfo directory)
    void popToRoot() {
        while (fds.size() > 1) {
            pop();
        }
    }
    int top() const {
        assert(!fds.empty());
        return fds.back();
    }
    size_t size() const {
        return fds.size();
    }

private:
    std::vector<int> fds;
};

//! returns true if the path starts with the directory, followed by a '/'; sets the rest of the path
static bool strip_dir_prefix(const std::string& path, const std::string& dir, std::string& rest) {
    if (dir.empty() || path.size() <= dir.size() || path.compare(0, dir.size(), dir) || path[dir.size()] != '/') {
        return false;
    }
    rest = path.substr(dir.size() + 1);
    return true;
}

//! takes the next component of the path still to be walked; "." and empty components are skipped
/** @return false if no component is left
*/
static bool next_component(std::string& todo, size_t& pos, std::string& comp) {
    while (pos < todo.size()) {
        size_t end = todo.find('/', pos);
        if (end == std::string::npos) {
            end = todo.size();
        }
        size_t start = pos;
        pos = end + 1;
        if (end > start && !(end - start == 1 && todo[start] == '.')) {
            comp.assign(todo, start, end - start);
            return true;
        }
    }
    return false;
}

//! returns true if a component is left in the path still to be walked
static bool has_component(const std::string& todo, size_t pos) {
    size_t p = pos;
    std::string comp;
    return next_component(const_cast<std::string&>(todo), p, comp);
}
}

//! the maximum number of symbolic links followed in the zoneinfo directory for one region
static constexpr unsigned QORE_TZ_MAX_SYMLINKS = 40;

#ifndef __APPLE__
//! returns true if the directory does not distinguish the case of \a comp (qore#7783)
/** The directory reaches the same entry with the case of the letters of \a comp swapped: a directory with case
    folding (ext4, f2fs and tmpfs casefold), a file system that does not distinguish case (vfat, exFAT, NTFS, SMB
    shares); a name without letters has no other spelling.  On a file system that distinguishes case, both names
    reach the same entry only if they are links to the same file, which q_find_stored_entry_name() then resolves to
    \a comp
*/
static bool dir_folds_case(int dirfd, const std::string& comp) {
    std::string swapped(comp);
    bool letters = false;
    for (char& c : swapped) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
            letters = true;
        } else if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
            letters = true;
        }
    }
    if (!letters) {
        return false;
    }
    struct stat a, b;
    if (fstatat(dirfd, comp.c_str(), &a, AT_SYMLINK_NOFOLLOW)
            || fstatat(dirfd, swapped.c_str(), &b, AT_SYMLINK_NOFOLLOW)) {
        return false;
    }
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

#endif

#ifndef _Q_WINDOWS
//! sets \a name to the stored name of the entry that \a comp reaches in the directory
/** The entries of the directory are read: \a comp itself if it is an entry, otherwise the entry whose name differs
    from it only in the case of ASCII letters (region names are ASCII; see QoreTimeZoneManager::isRegionName()),
    otherwise the entry that reaches the same file as \a comp (another name of the file: the long name of a vfat
    short name such as \c LOS_AN~1).  Returns false if there is none (the name is then taken as given) or the
    directory cannot be read.

    With \a unique, the name is known for sure or false is returned: another case of ASCII letters is the same entry
    only in a directory that does not distinguish case, and if more than one entry reaches the same file, it is not
    known which one \a comp names
*/
bool q_find_stored_entry_name(int dirfd, const std::string& comp, std::string& name, bool unique) {
    int fd;
    do {
        fd = qore_move_internal_descriptor(openat(dirfd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        return false;
    }
    // fdopendir() owns the descriptor when it succeeds
    struct DirCloser {
        void operator()(DIR* d) const {
            closedir(d);
        }
    };
    std::unique_ptr<DIR, DirCloser> dir(fdopendir(fd));
    if (!dir) {
        ::close(fd);
        return false;
    }
    std::string match;
    bool found = false;
    bool ascii = !unique;
#ifdef _PC_CASE_SENSITIVE
    if (unique) {
        ascii = !fpathconf(dirfd, _PC_CASE_SENSITIVE);
    }
#endif
    while (true) {
        errno = 0;
        struct dirent* de = readdir(dir.get());
        if (!de) {
            if (unique && errno) {
                // the rest of the entries is not known
                return false;
            }
            break;
        }
        if (!strcmp(de->d_name, comp.c_str())) {
            name = comp;
            return true;
        }
        if (ascii && !found && !strcasecmp(de->d_name, comp.c_str())) {
            match = de->d_name;
            found = true;
        }
    }
    if (!found) {
        // another name of the file that comp reaches
        struct stat cs;
        if (!fstatat(dirfd, comp.c_str(), &cs, AT_SYMLINK_NOFOLLOW)) {
            rewinddir(dir.get());
            while (true) {
                errno = 0;
                struct dirent* de = readdir(dir.get());
                if (!de) {
                    if (unique && errno) {
                        // the rest of the entries is not known
                        return false;
                    }
                    break;
                }
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) {
                    continue;
                }
                struct stat es;
                if (fstatat(dirfd, de->d_name, &es, AT_SYMLINK_NOFOLLOW)) {
                    if (unique && errno != ENOENT) {
                        // it can be the same file
                        return false;
                    }
                    continue;
                }
                if (es.st_dev == cs.st_dev && es.st_ino == cs.st_ino) {
                    if (found) {
                        return false;
                    }
                    match = de->d_name;
                    found = true;
                    if (!unique) {
                        break;
                    }
                }
            }
        }
    }
    if (found) {
        name.swap(match);
    }
    return found;
}
#endif

//! sets the name of a directory entry as it is stored (qore#7592, qore#7783)
/** On macOS, whose file systems do not distinguish the case of names by default, the name is the stored name, which
    can differ from \a comp in case.  On other systems it is the stored name in a directory that does not
    distinguish case (dir_folds_case(): case folding, vfat, SMB, ...), read from the directory.  Otherwise, and if
    the stored name cannot be read (a missing entry, which the walk then does not open, or a file system without the
    attribute), it is \a comp
*/
static void get_entry_name(int dirfd, const std::string& comp, std::string& name) {
#ifdef __APPLE__
    if (q_get_stored_entry_name(dirfd, comp.c_str(), name)) {
        return;
    }
#else
    if (dir_folds_case(dirfd, comp) && q_find_stored_entry_name(dirfd, comp, name)) {
        return;
    }
#endif
    name = comp;
}

//! opens the zoneinfo file of a canonical region name if it is reached inside of the zoneinfo directory
/** This is the runtime's own read of its time zone database, so the file-system policy of the calling code does not
    apply.  The file is reached from a descriptor of the resolved zoneinfo directory one component at a time with
    openat() and O_NOFOLLOW, so that no component, also one replaced while the walk runs, leads outside of the
    directory: a symbolic link is read with readlinkat() and followed only inside of the directory (a relative target
    cannot go above it, an absolute one must be in it).  The path still to be walked is one string of at most PATH_MAX
    bytes, whose components are taken one at a time.  The zoneinfo directory must not be writable by code that is not
    trusted, as a hard link or a file put in it would be read.

    @param root the zoneinfo directory
    @param region a canonical region name (QoreTimeZoneManager::isRegionName())
    @param rel the path of the file reached relative to the zoneinfo directory
    @param entry if not nullptr, the name of the entry in the zoneinfo directory that the region reaches (qore#7592):
    the path of the last component of the region relative to the zoneinfo directory, with the links to directories
    on the way resolved and, on macOS, the names of its components as they are stored; a symbolic link that is the
    last component is not resolved.  The region is the name of its entry if and only if it reaches the entry through
    directories, with the case of their names
    @param missing set to true if -1 is returned because the zoneinfo directory or the entry of a component of the
    region does not exist, otherwise to false: an entry that cannot be used, such as a symbolic link to a missing
    file, is not missing (qore#10334)

    @return the descriptor of the file, which the caller closes and checks, or -1 if it cannot be opened: missing,
    outside of the directory, too many symbolic links, a path too long or an I/O error, which the caller does not
    distinguish, except for a missing file (\a missing)
*/
static int open_region_file(const std::string& root, const char* region, std::string& rel, std::string* entry,
        bool& missing) {
    assert(QoreTimeZoneManager::isRegionName(region, strlen(region)));
    missing = false;
#ifdef HAVE_REALPATH
    // the directory is resolved for each load, as the operating system can replace the zoneinfo directory that a
    // symbolic link names (macOS)
    std::unique_ptr<char, decltype(&free)> real_root(realpath(root.c_str(), nullptr), &free);
    if (!real_root) {
        missing = errno == ENOENT;
        return -1;
    }
    std::string real_root_str = real_root.get();
    const std::string& root_str = root;

    DirFdStack dirs;
    // the components of the directories reached, relative to the zoneinfo directory
    std::vector<size_t> rel_len;
    rel.clear();
    {
        int fd;
        do {
            fd = qore_move_internal_descriptor(open(real_root_str.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        } while (fd < 0 && errno == EINTR);
        if (fd < 0) {
            return -1;
        }
        dirs.push(fd);
    }

    std::string todo = region;
    size_t pos = 0;
    std::string comp;
    unsigned links = 0;
    // for the name of the entry: the stored names of the directories reached and their lengths (as rel and rel_len),
    // and the length of the end of the path still to be walked that is the region as given (the components of link
    // targets come before it); entry_rel is no longer kept after the last component of the region was reached
    bool want_entry = entry != nullptr;
    std::string entry_rel;
    std::vector<size_t> entry_rel_len;
    size_t region_tail = todo.size();
    std::string entry_name;
    while (next_component(todo, pos, comp)) {
        if (comp == "..") {
            // the walk cannot go above the zoneinfo directory
            if (dirs.size() == 1) {
                return -1;
            }
            dirs.pop();
            rel.resize(rel_len.back());
            rel_len.pop_back();
            if (want_entry) {
                entry_rel.resize(entry_rel_len.back());
                entry_rel_len.pop_back();
            }
            continue;
        }
        bool last = !has_component(todo, pos);
        // the component is the last of the region as given if it is the last one and in the region's part of the path
        bool region_last = false;
#ifndef __APPLE__
        // the stored name of the component, also for the path walked (rel), which is the canonical name of the file
        // that restricted code gets: in a directory that does not distinguish case, its case variants then reach the
        // zone of the stored name, as on macOS (F_GETPATH in loadRegion()), so that they add no zone (qore#7783)
        get_entry_name(dirs.top(), comp, entry_name);
#else
        if (want_entry) {
            get_entry_name(dirs.top(), comp, entry_name);
        }
#endif
        if (want_entry) {
            size_t start = pos - 1 - comp.size();
            region_last = last && start >= todo.size() - region_tail;
        }
        // a FIFO does not block the open of the last component
        int flags = O_RDONLY | O_CLOEXEC | O_NOFOLLOW | (last ? O_NONBLOCK : O_DIRECTORY);
        int fd;
        do {
            fd = qore_move_internal_descriptor(openat(dirs.top(), comp.c_str(), flags));
        } while (fd < 0 && errno == EINTR);
        if (fd >= 0) {
            // the descriptor is owned by dirs or returned before anything that can fail (std::bad_alloc) is done
            // with it: the new relative path is made first
            std::string new_rel;
            try {
                new_rel = rel;
                if (!new_rel.empty()) {
                    new_rel += '/';
                }
#ifndef __APPLE__
                new_rel += entry_name;
#else
                new_rel += comp;
#endif
                if (!last) {
                    rel_len.push_back(rel.size());
                }
                if (want_entry) {
                    if (region_last) {
                        *entry = entry_rel.empty() ? entry_name : entry_rel + "/" + entry_name;
                    } else if (!last) {
                        entry_rel_len.push_back(entry_rel.size());
                        if (!entry_rel.empty()) {
                            entry_rel += '/';
                        }
                        entry_rel += entry_name;
                    }
                }
            } catch (...) {
                ::close(fd);
                throw;
            }
            rel.swap(new_rel);
            if (last) {
                // the region's part of the path is at its end until its last component is reached
                assert(!want_entry || region_last);
                return fd;
            }
            // closes the descriptor if it cannot be stored
            dirs.push(fd);
            continue;
        }
        // the component cannot be opened without following it: it is followed only if it is a symbolic link now
        char buf[PATH_MAX];
        ssize_t len = readlinkat(dirs.top(), comp.c_str(), buf, sizeof buf);
        if (len <= 0 || static_cast<size_t>(len) >= sizeof buf) {
            // an entry that a link names is not an entry of the region: the link is broken
            missing = len < 0 && errno == ENOENT && !links;
            return -1;
        }
        if (++links > QORE_TZ_MAX_SYMLINKS) {
            return -1;
        }
        // a symbolic link that is the last component of the region is its entry
        if (region_last) {
            *entry = entry_rel.empty() ? entry_name : entry_rel + "/" + entry_name;
            want_entry = false;
        }
        std::string target(buf, static_cast<size_t>(len));
        if (target[0] == '/') {
            // an absolute target must be in the zoneinfo directory; it is walked from the directory
            std::string rest;
            if (!strip_dir_prefix(target, real_root_str, rest) && !strip_dir_prefix(target, root_str, rest)) {
                return -1;
            }
            dirs.popToRoot();
            rel.clear();
            rel_len.clear();
            entry_rel.clear();
            entry_rel_len.clear();
            target = std::move(rest);
        }
        // the target replaces the component; the path still to be walked stays at most PATH_MAX bytes long
        std::string rest = todo.substr(std::min(pos, todo.size()));
        if (target.size() + 1 + rest.size() >= PATH_MAX) {
            return -1;
        }
        todo = rest.empty() ? target : target + "/" + rest;
        pos = 0;
        // the region's part of the path is still at the end of it
        region_tail = std::min(region_tail, rest.size());
    }
    // the walk ended in a directory (a symbolic link to "." or to a directory above)
    return -1;
#else
    return -1;
#endif
}

//! reads an open zoneinfo file, which must be a regular file
/** @param fd the descriptor of the file; not closed here
    @param data the data of the file, at most QoreZoneInfo::MaxFileSize + 1 bytes
    @param sbuf the status of the file

    @return 0 if the file was read, -1 if it is not a regular file (errno is 0) or cannot be read (errno is set)
*/
static int read_zone_fd(int fd, std::string& data, struct stat& sbuf) {
    assert(data.empty());
    if (fstat(fd, &sbuf)) {
        return -1;
    }
    if (!S_ISREG(sbuf.st_mode)) {
        errno = 0;
        return -1;
    }
    // one byte more than the maximum shows a file that is too large
    char buf[8192];
    while (data.size() <= QoreZoneInfo::MaxFileSize) {
        size_t want = std::min(sizeof buf, QoreZoneInfo::MaxFileSize + 1 - data.size());
        ssize_t rc = read(fd, buf, want);
        if (rc < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        if (!rc) {
            break;
        }
        data.append(buf, static_cast<size_t>(rc));
    }
    return 0;
}

//! computes the SHA-256 digest of zoneinfo data; returns 0 for OK
static int zone_digest(const std::string& data, QoreTimeZoneManager::ZoneDigest& digest) {
    QoreOpenSSLErrorScope err_scope;
    unsigned digest_len = 0;
    return (EVP_Digest(data.data(), data.size(), digest.data(), &digest_len, EVP_sha256(), nullptr)
        && digest_len == digest.size()) ? 0 : -1;
}

QoreAliasZoneInfo::QoreAliasZoneInfo(const std::string& n_name, const AbstractQoreZoneInfo* n_target)
        : AbstractQoreZoneInfo(n_name), target(n_target) {
    assert(target);
    utcoff = AbstractQoreZoneInfo::getUTCOffset(target);
    has_dst = AbstractQoreZoneInfo::hasDST(target);
}

int QoreAliasZoneInfo::getUTCOffsetImpl(int64 epoch_offset, bool& is_dst, const char*& zone_name,
        QoreUTCOffsetSpan* span) const {
    assert(target);
    return target->getUTCOffset(epoch_offset, is_dst, zone_name, span);
}

//! the governing restrictions of the code that loads a zone, resolved before the lock is taken
const AbstractQoreZoneInfo* QoreTimeZoneManager::getZone(const std::string& name, const std::string& data,
        const struct stat& sbuf, const std::string& primary_name, bool region, alias_map_t& aliases,
        const char* label, ExceptionSink* xsink, const SandboxTzCharge* charge, bool* over_limit) {
    // the data identifies the zone together with the file it was read from
    ZoneIdentity id;
    id.dev = sbuf.st_dev;
    id.ino = sbuf.st_ino;
    if (zone_digest(data, id.digest)) {
        if (region) {
            raiseUnknownRegion(name.c_str(), xsink);
        } else {
            xsink->raiseException("TZINFO-ERROR", "cannot load time zone file '%s': cannot compute its digest",
                qore_msg_text(label).c_str());
        }
        return nullptr;
    }

    // a new zone is created from the data, without the lock, if no zone of the same file and data exists
    bool known;
    {
        QoreAutoRWReadLocker al(rwl);
        alias_map_t::iterator i = aliases.find(name);
        if (i != aliases.end() && i->second.id == id) {
            return i->second.zone;
        }
        // a spelling gets a new entry only below the limit; the data is not parsed otherwise
        if (over_limit && i == aliases.end() && spelling_zones >= max_spelling_zones) {
            *over_limit = true;
            return nullptr;
        }
        known = identity_map.find(id) != identity_map.end();
    }
    std::unique_ptr<QoreZoneInfo> tzi;
    if (!known) {
        std::string zname = primary_name;
        tzi.reset(new QoreZoneInfo(zname, reinterpret_cast<const unsigned char*>(data.data()), data.size(), label,
            xsink));
        if (!*tzi) {
            assert(*xsink);
            if (region) {
                // a file in the zoneinfo directory that is not a zoneinfo file is no region
                xsink->clear();
                raiseUnknownRegion(name.c_str(), xsink);
            }
            return nullptr;
        }
    }

    TzChargeResult cres = TZC_OK;
    const AbstractQoreZoneInfo* rv = nullptr;
    {
    QoreAutoRWWriteLocker al(rwl);
    alias_map_t::iterator i = aliases.find(name);
    if (i != aliases.end() && i->second.id == id) {
        return i->second.zone;
    }
    // other threads can have given zones to other spellings in the meantime
    if (over_limit && i == aliases.end() && spelling_zones >= max_spelling_zones) {
        *over_limit = true;
        return nullptr;
    }
    identity_map_t::iterator pi = identity_map.find(id);
    // another thread can have created the zone of this file and data in the meantime
    std::unique_ptr<QoreAliasZoneInfo> alias(new QoreAliasZoneInfo(name, pi != identity_map.end() ? pi->second
        : tzi.get()));
    // code that a sandbox governs pays for every name entry that it creates, also one that replaces the zone of a
    // name, with the parsed size of its zone whether or not the zone is shared (qore#7566): zones are never freed
    int64_t charge_bytes = 0;
    if (charge) {
        charge_bytes = static_cast<int64_t>((pi != identity_map.end() ? pi->second : tzi.get())->memorySize()
            + sizeof(QoreAliasZoneInfo) + name.capacity());
        cres = checkSandboxZone(*charge, charge_bytes);
        if (cres != TZC_OK) {
            // the exception is raised without the lock
            goto charge_failed;
        }
    }
    // every allocation is made before the maps refer to a new zone: a failure (std::bad_alloc) leaves no entry
    // without a zone, which a lookup would return as UTC
    if (i != aliases.end() && retired_zones.size() == retired_zones.capacity()) {
        // the vector grows geometrically
        retired_zones.reserve(std::max(static_cast<size_t>(16), retired_zones.size() * 2));
    }
    if (pi == identity_map.end()) {
        // the zone stays owned by tzi if the insertion fails
        identity_map.emplace(id, tzi.get());
        tzi.release();
        ++tzsize;
    }
    rv = alias.get();
    if (i != aliases.end()) {
        // the name reaches another file or other data now: the old zone stays valid for the dates that refer to it;
        // nothing here can fail
        retired_zones.push_back(i->second.zone);
        i->second.zone = alias.release();
        i->second.id = id;
    } else {
        // the entry is inserted last, with its zone; the zone stays owned by alias if the insertion fails
        aliases.emplace(name, AliasZone{alias.get(), id});
        alias.release();
        if (over_limit) {
            ++spelling_zones;
        }
    }
    // the charge is committed with the entry: nothing below can fail
    if (charge) {
        commitSandboxZone(*charge, charge_bytes);
    }
    return rv;
    }
charge_failed:
    raiseChargeError(cres, label, xsink);
    return nullptr;
}

void QoreTimeZoneManager::raiseSandboxPathError(const char* name, bool directive, const char* reason,
        ExceptionSink* xsink) {
    if (directive) {
        // the error of a directive does not name the path
        xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "the %%set-time-zone directive cannot name a zoneinfo file "
            "path in a restricted Program: %s", reason);
    } else {
        xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "cannot load a time zone from path '%s': restricted code "
            "can load time zone regions only; %s", qore_msg_path(name).c_str(), reason);
    }
}

bool QoreTimeZoneManager::callerRestrictedForPaths() {
    // also code that a sandbox governs although no file-system policy applies to it (a system-policy call that
    // sandboxed code makes) and library code that untrusted code loaded while it is initialized; the host Program
    // stays unrestricted even if its parse options restrict functional domains (see callerRestricted())
    if (callerRestricted() || qore_caller_in_untrusted_module_init()) {
        return true;
    }
    ReferenceHolder<QoreSandboxManager> all(qore_caller_sandbox_ref(), nullptr);
    return static_cast<bool>(all);
}

bool QoreTimeZoneManager::callerSandboxGrantsPaths() {
#ifdef _Q_WINDOWS
    return false;
#else
    ReferenceHolder<QoreSandboxManager> all(qore_caller_sandbox_ref(), nullptr);
    if (!all) {
        return false;
    }
    const std::vector<QoreSandboxManager*>* members = QoreSandboxComposition::members(*all);
    if (!members) {
        QoreSandboxMemoryAccount* account = all->getMemoryAccount();
        return account->tz_max_zones.load() > 0 && account->tz_max_bytes.load() > 0;
    }
    for (QoreSandboxManager* sm : *members) {
        QoreSandboxMemoryAccount* account = sm->getMemoryAccount();
        if (account->tz_max_zones.load() <= 0 || account->tz_max_bytes.load() <= 0) {
            return false;
        }
    }
    return true;
#endif
}

QoreTimeZoneManager::SandboxTzCharge::~SandboxTzCharge() {
    for (QoreSandboxMemoryAccount* account : accounts) {
        account->deref();
    }
    for (QoreSandboxManager* sm : policy_managers) {
        sm->deref(nullptr);
    }
}

QoreTimeZoneManager::TzChargeResult QoreTimeZoneManager::checkSandboxZone(const SandboxTzCharge& charge,
        int64_t bytes) {
    for (const QoreSandboxMemoryAccount* account : charge.accounts) {
        if (account->tz_zones.load() + 1 > account->tz_max_zones.load()) {
            return TZC_SANDBOX_ZONES;
        }
        if (account->tz_bytes.load() + bytes > account->tz_max_bytes.load()) {
            return TZC_SANDBOX_BYTES;
        }
    }
    if (!charge.domain.empty()) {
        // the entry is created here, so that the commit cannot fail
        std::pair<int64_t, int64_t>& use = domain_tz_use[charge.domain];
        if (use.first + 1 > MaxDomainPathZones || use.second + bytes > MaxDomainPathBytes) {
            return TZC_DOMAIN;
        }
    }
    return TZC_OK;
}

void QoreTimeZoneManager::commitSandboxZone(const SandboxTzCharge& charge, int64_t bytes) noexcept {
    for (QoreSandboxMemoryAccount* account : charge.accounts) {
        account->tz_zones.fetch_add(1);
        account->tz_bytes.fetch_add(bytes);
    }
    if (!charge.domain.empty()) {
        std::pair<int64_t, int64_t>& use = domain_tz_use.find(charge.domain)->second;
        ++use.first;
        use.second += bytes;
    }
}

void QoreTimeZoneManager::raiseChargeError(TzChargeResult res, const char* name, ExceptionSink* xsink) {
    switch (res) {
        case TZC_SANDBOX_ZONES:
            xsink->raiseException("SANDBOX-TIMEZONE-LIMIT", "cannot load time zone file '%s': a sandbox that "
                "governs the code has loaded the most time zones from paths that its budget allows (see "
                "SandboxManager::setTimeZonePathLimits())", qore_msg_path(name).c_str());
            break;
        case TZC_SANDBOX_BYTES:
            xsink->raiseException("SANDBOX-TIMEZONE-LIMIT", "cannot load time zone file '%s': the time zones that "
                "a sandbox that governs the code loaded from paths would exceed the memory that its budget allows "
                "(see SandboxManager::setTimeZonePathLimits())", qore_msg_path(name).c_str());
            break;
        case TZC_DOMAIN:
            xsink->raiseException("SANDBOX-TIMEZONE-LIMIT", "cannot load time zone file '%s': the code of the "
                "isolation domain has loaded the most time zones from paths that a domain can load",
                qore_msg_path(name).c_str());
            break;
        default:
            assert(false);
            break;
    }
}

//! returns the TZif data of a region that does not need the system's zoneinfo files (qore#10334)
/** UTC has no rules, so it can be used on a system without zoneinfo files (such as a small container image).  The data
    is that of the zoneinfo file (as written by <tt>zic -b slim</tt>), so that the zone is the same as with the files;
    it is used only if the file is missing.

    @param region a region name

    @return the data, or an empty string if the region is not \c "UTC", \c "Etc/UTC" or \c "GMT"
*/
static std::string get_builtin_region_data(const char* region) {
    const char* abbr;
    if (!strcmp(region, "UTC") || !strcmp(region, "Etc/UTC")) {
        abbr = "UTC";
    } else if (!strcmp(region, "GMT")) {
        abbr = "GMT";
    } else {
        return std::string();
    }
    // the header of a version 2 file with one local time type and 4 bytes of designations and nothing else; the type
    // has UT offset 0, no daylight saving time and the designation at index 0
    static constexpr unsigned char block[] = {
        'T', 'Z', 'i', 'f', '2', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
        0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 0,  0, 0, 0, 1,  0, 0, 0, 4,
        0, 0, 0, 0,  0,  0,
    };
    // the version 1 block and the 64-bit block are the same without transitions
    std::string data;
    for (unsigned i = 0; i < 2; ++i) {
        data.append(reinterpret_cast<const char*>(block), sizeof block);
        data.append(abbr, 4);
    }
    data += '\n';
    data += abbr;
    data += "0\n";
    return data;
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::loadRegion(const char* region, ExceptionSink* xsink,
        bool restricted) {
    // the name is checked before anything is accessed
    if (!isRegionName(region, strlen(region))) {
        raiseUnknownRegion(region, xsink);
        return nullptr;
    }
    std::string zone_root;
    {
        // a cached zone needs no file access
        QoreAutoRWReadLocker al(rwl);
        alias_map_t::iterator i = region_aliases.find(region);
        if (i != region_aliases.end()) {
            return i->second.zone;
        }
        // a spelling that restricted code used before maps to the canonical name of its file, and one that other
        // code used after the limit of spellings with zones of their own to the name of its entry (qore#7592)
        spelling_map_t& spellings = restricted ? restricted_spellings : spelling_names;
        spelling_map_t::iterator si = spellings.find(region);
        if (si != spellings.end()) {
            i = region_aliases.find(si->second);
            if (i != region_aliases.end()) {
                return i->second.zone;
            }
        }
        // the zoneinfo directory, which a test hook can change in debug builds (dbgSetZoneinfoRoot())
        zone_root = root.c_str();
    }

    // the file is read without the lock; for code that is not restricted, with the name of the entry reached
    std::string rel;
    std::string entry;
    bool missing;
    int fd = open_region_file(zone_root, region, rel, restricted ? nullptr : &entry, missing);
    if (fd < 0) {
        // UTC can be used without zoneinfo files; a file that exists but cannot be used stays an error (qore#10334)
        std::string builtin = missing ? get_builtin_region_data(region) : std::string();
        if (!builtin.empty()) {
            // no file has this device and inode number together with this data
            struct stat no_file = {};
            QoreStringMaker label("time zone region \"%s\"", region);
            return getZone(region, builtin, no_file, region, true, region_aliases, label.c_str(), xsink);
        }
        raiseUnknownRegion(region, xsink);
        return nullptr;
    }
    ON_BLOCK_EXIT(close, fd);
#ifdef DEBUG
    dbg_region_file_reads.fetch_add(1, std::memory_order_relaxed);
#endif
    std::string data;
    struct stat sbuf;
    if (read_zone_fd(fd, data, sbuf)) {
        raiseUnknownRegion(region, xsink);
        return nullptr;
    }
    // the canonical name of the file reached: its path in the zoneinfo directory with the links resolved, and on a
    // file system that does not distinguish the case of names (macOS) its true name
    std::string canonical = rel;
#ifdef F_GETPATH
    {
        char buf[MAXPATHLEN];
        std::unique_ptr<char, decltype(&free)> real_root(realpath(zone_root.c_str(), nullptr), &free);
        std::string rest;
        if (real_root && !fcntl(fd, F_GETPATH, buf) && strip_dir_prefix(buf, real_root.get(), rest)
                && isRegionName(rest.c_str(), rest.size())) {
            canonical = rest;
        }
    }
#endif

    // errors in the data of a zoneinfo file name the region, not the path of the file
    QoreStringMaker label("time zone region \"%s\"", region);
    // restricted code gets the zone of the file's canonical name, so the names that it can add are bounded by the
    // files of the zoneinfo directory, whatever names it uses (spellings, links to "."); other code gets a zone with
    // the name as given, but a spelling (a name that is not the name of its entry: a case variant, a name through a
    // link to a directory) only while fewer than max_spelling_zones spellings have zones, so that the names that
    // other code adds are bounded by the entries of the zoneinfo directory and that limit (qore#7592)
    if (!restricted && entry != region) {
        return loadSpelling(region, entry, data, sbuf, canonical, label.c_str(), xsink);
    }
    const AbstractQoreZoneInfo* rv = getZone(restricted ? canonical : std::string(region), data, sbuf, canonical,
        true, region_aliases, label.c_str(), xsink);
    if (rv && restricted && canonical != region) {
        // the spelling is remembered, so that restricted code does not read the file for each use of it; the map is
        // bounded (it is emptied when it is full), and it is only a cache, so a failure to remember is ignored
        QoreAutoRWWriteLocker al(rwl);
        try {
            if (restricted_spellings.size() >= MaxRestrictedSpellings) {
                restricted_spellings.clear();
            }
            restricted_spellings.emplace(region, canonical);
        } catch (std::bad_alloc&) {
        }
    }
    return rv;
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::loadSpelling(const char* region, const std::string& entry,
        const std::string& data, const struct stat& sbuf, const std::string& primary_name, const char* label,
        ExceptionSink* xsink) {
    // a zone of its own while the limit allows it
    bool over_limit = false;
    const AbstractQoreZoneInfo* rv = getZone(std::string(region), data, sbuf, primary_name, true, region_aliases,
        label, xsink, nullptr, &over_limit);
    if (!over_limit) {
        return rv;
    }
    assert(!rv);
    // otherwise the zone of the entry name, which is a region name like any other entry's name (a zoneinfo directory
    // whose entries have other names has no region of that name)
    if (!isRegionName(entry.c_str(), entry.size())) {
        raiseUnknownRegion(region, xsink);
        return nullptr;
    }
    // an error in the data names the region as given
    ExceptionSink entry_xsink;
    rv = getZone(entry, data, sbuf, primary_name, true, region_aliases, label, &entry_xsink);
    if (entry_xsink) {
        assert(!rv);
        entry_xsink.clear();
        raiseUnknownRegion(region, xsink);
        return nullptr;
    }
    if (rv) {
        // the spelling is remembered, so that it is not walked for each use; the map is bounded (it is emptied when it
        // is full), and it is only a cache, so a failure to remember is ignored
        QoreAutoRWWriteLocker al(rwl);
        try {
            if (spelling_names.size() >= max_spelling_names) {
                spelling_names.clear();
            }
            spelling_names.emplace(region, entry);
        } catch (std::bad_alloc&) {
        }
    }
    return rv;
}

#ifdef DEBUG
QoreTimeZoneManager::DbgRegionCacheStats QoreTimeZoneManager::dbgGetRegionCacheStats() {
    QoreAutoRWReadLocker al(rwl);
    return DbgRegionCacheStats{region_aliases.size(), spelling_zones, spelling_names.size(),
        restricted_spellings.size(), dbg_region_file_reads.load(std::memory_order_relaxed)};
}

void QoreTimeZoneManager::dbgSetSpellingLimits(size_t zones, size_t names) {
    QoreAutoRWWriteLocker al(rwl);
    max_spelling_zones = zones ? zones : MaxSpellingZones;
    max_spelling_names = names ? names : MaxSpellingNames;
}

int QoreTimeZoneManager::dbgSetZoneinfoRoot(const char* dir, ExceptionSink* xsink) {
    // restricted code (also any code that a sandbox governs) cannot make the runtime read regions from another
    // directory
    if (callerRestrictedForPaths()) {
        xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "restricted code cannot change the zoneinfo directory");
        return -1;
    }
    try {
        QoreString new_root(dir ? dir : ZONEINFO_LOCATION);
        new_root.trim_trailing('/');
        if (!q_absolute_path(new_root.c_str())) {
            xsink->raiseException("DBG-ARGUMENT-ERROR", "the zoneinfo directory '%s' is not an absolute path",
                qore_msg_path(new_root).c_str());
            return -1;
        }
        QoreAutoRWWriteLocker al(rwl);
        root = new_root;
    } catch (std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    return 0;
}
#endif

//! returns the canonical path of an open file, verified to name that file now
/** @param fd the descriptor of the open file
    @param sbuf the status of the open file
    @param opened_path the absolute path the file was opened with
    @param canon the canonical path of the file

    @return 0 for OK, -1 if the canonical path cannot be determined or does not name the open file (it was replaced,
    moved or removed)
*/
static int get_open_file_path(int fd, const struct stat& sbuf, const std::string& opened_path, std::string& canon) {
    canon.clear();
#if defined(F_GETPATH)
    {
        char buf[MAXPATHLEN];
        if (!fcntl(fd, F_GETPATH, buf)) {
            canon = buf;
        }
    }
#elif defined(__linux__)
    {
        char link[64];
        snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
        char buf[PATH_MAX];
        ssize_t len = readlink(link, buf, sizeof buf);
        if (len > 0 && static_cast<size_t>(len) < sizeof buf) {
            canon.assign(buf, static_cast<size_t>(len));
        }
    }
#endif
    if (canon.empty() || canon[0] != '/') {
        if (q_canonical_path(opened_path.c_str(), canon)) {
            return -1;
        }
    }
    // the path must name the open file
    struct stat cbuf;
    if (stat(canon.c_str(), &cbuf) || cbuf.st_dev != sbuf.st_dev || cbuf.st_ino != sbuf.st_ino) {
        return -1;
    }
    return 0;
}

int QoreTimeZoneManager::checkPathPolicy(const char* name, const std::string& path, ExceptionSink* xsink) {
    if (path == name) {
        return qore_qf_private::checkOpenAccess(path.c_str(), O_RDONLY, xsink);
    }
    // errors name the path as given, not the path that is checked
    ExceptionSink xsink2;
    QoreAccessProbe probe(xsink2);
    if (qore_qf_private::checkOpenAccess(path.c_str(), O_RDONLY, &xsink2)) {
        // the error code can be an inline short string, which has no QoreStringNode
        QoreStringDataHelper err(xsink2.getExceptionErr());
        QoreString code(err ? err.c_str() : "FILESYSTEM-ACCESS-DENIED");
        xsink2.clear();
        raisePathDenied(name, code.c_str(), xsink);
        return -1;
    }
    return 0;
}

void QoreTimeZoneManager::raisePathDenied(const char* name, const char* code, ExceptionSink* xsink) {
    static constexpr const char* fmt = "access to time zone path '%s' is not permitted by the security policy";
    // any other code is that of a check that could not be made
    if (!strcmp(code, "FILESYSTEM-ACCESS-DENIED")) {
        qore_raise_access_refusal(xsink, QoreAccessKind::Filesystem, fmt, qore_msg_path(name).c_str());
    } else {
        xsink->raiseException(code, fmt, qore_msg_path(name).c_str());
    }
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::loadPath(const char* name, const std::string& path,
        ExceptionSink* xsink, const SandboxTzCharge* charge) {
    assert(!path.empty() && path[0] == '/');
    // only code that is not restricted loads paths; the file is opened and read without the lock, and a FIFO or a
    // device does not block the open
    int fd;
    do {
        fd = qore_move_internal_descriptor(open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK));
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) {
        if (charge) {
            // code that a sandbox governs learns nothing of a file that a link reaches outside of its policy: every
            // failure before the opened file is checked gives the error of a path that the policy denies
            // (qore#7566)
            raisePathDenied(name, "FILESYSTEM-ACCESS-DENIED", xsink);
        } else {
            xsink->raiseErrnoException("FILE-OPEN2-ERROR", errno, "cannot open '%s'", qore_msg_path(name).c_str());
        }
        return nullptr;
    }
    ON_BLOCK_EXIT(close, fd);
    // the file that was opened is identified by its canonical path, and the policy is checked for that path before
    // anything else is reported about the file, as the file that the open reached can differ from the one that the
    // path named when the policy was checked
    struct stat sbuf;
    std::string canon;
    if (fstat(fd, &sbuf) || get_open_file_path(fd, sbuf, path, canon)) {
        if (charge) {
            raisePathDenied(name, "FILESYSTEM-ACCESS-DENIED", xsink);
        } else {
            xsink->raiseException("TZINFO-ERROR", "time zone file '%s' was replaced or removed while it was loaded",
                qore_msg_path(name).c_str());
        }
        return nullptr;
    }
    // the file opened answers whether it is on procfs (qore#9106)
    int procfs = q_procfs_fd(fd);
    if (charge && !charge->policy_managers.empty()) {
        // the policies of the Program that is parsed decide, for the file that was opened (qore#7566)
        for (QoreSandboxManager* sm : charge->policy_managers) {
            ExceptionSink xsink2;
            QoreAccessProbe probe(xsink2);
            QoreAccessDeciderHelper decider(*sm);
            if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*sm, canon.c_str(), name, QSEC_READ,
                    procfs, &xsink2)) {
                QoreStringDataHelper err(xsink2.getExceptionErr());
                QoreString code(err ? err.c_str() : "FILESYSTEM-ACCESS-DENIED");
                xsink2.clear();
                raisePathDenied(name, code.c_str(), xsink);
                return nullptr;
            }
        }
    } else {
        if (canon != path && checkPathPolicy(name, canon, xsink)) {
            return nullptr;
        }
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
        if (smh && procfs) {
            ExceptionSink xsink2;
            QoreAccessProbe probe(xsink2);
            if (!QoreSandboxComposition::checkCanonicalFilesystemAccess(*smh.get(), canon.c_str(), name, QSEC_READ,
                    procfs, &xsink2)) {
                xsink2.clear();
                raisePathDenied(name, "FILESYSTEM-ACCESS-DENIED", xsink);
                return nullptr;
            }
        }
    }
    std::string data;
    struct stat rbuf;
    if (read_zone_fd(fd, data, rbuf)) {
        if (!errno) {
            xsink->raiseException("TZINFO-ERROR", "time zone file '%s' is not a regular file",
                qore_msg_path(name).c_str());
        } else {
            xsink->raiseErrnoException("TZINFO-ERROR", errno, "cannot read time zone file '%s'",
                qore_msg_path(name).c_str());
        }
        return nullptr;
    }
    // the zone is named by the path as given; zones of the same file and data share their data
    return getZone(name, data, rbuf, canon, false, path_aliases, name, xsink, charge);
}

int QoreTimeZoneManager::prepareSandboxCharge(const char* name, SandboxTzCharge& charge, ExceptionSink* xsink,
        const std::vector<QoreSandboxManager*>* managers) {
    // the name is checked before anything is allocated or resolved: an absolute path without ".", ".." or empty
    // components, which names the zone as given and cannot reach different files from different directories
    size_t len = strlen(name);
    bool valid = *name == '/' && len > 1 && len <= PATH_MAX && name[len - 1] != '/';
    for (const char* p = name; valid && *p; ++p) {
        if (*p == '/') {
            const char* c = p + 1;
            if (*c == '/' || (*c == '.' && (!c[1] || c[1] == '/' || (c[1] == '.' && (!c[2] || c[2] == '/'))))) {
                valid = false;
            }
        }
    }
    bool directive = managers != nullptr;
    if (!valid) {
        raiseSandboxPathError(name, directive, "where its sandboxes grant a budget, code that a sandbox governs can "
            "load only an absolute path without \".\", \"..\" or empty components", xsink);
        return -1;
    }
    // the sandbox that governs the calling code, with every sandbox that governs it (not only the one whose
    // file-system policy applies, which a system-policy call can lift); code restricted only by its parse options
    // or that is restricted with no sandbox to charge cannot load paths (fail closed)
    ReferenceHolder<QoreSandboxManager> all(managers ? nullptr : qore_caller_sandbox_ref(), nullptr);
    if (!managers && !all) {
        raiseRestrictedPath(name, xsink);
        return -1;
    }
    // the members of the sandboxes, flattened and without duplicates: never the account of a composite, which is
    // new for each resolution (qore#7566)
    std::vector<QoreSandboxManager*> flat;
    auto add = [&flat] (QoreSandboxManager* sm) {
        const std::vector<QoreSandboxManager*>* m = QoreSandboxComposition::members(sm);
        if (m) {
            for (QoreSandboxManager* i : *m) {
                if (std::find(flat.begin(), flat.end(), i) == flat.end()) {
                    flat.push_back(i);
                }
            }
        } else if (std::find(flat.begin(), flat.end(), sm) == flat.end()) {
            flat.push_back(sm);
        }
    };
    if (managers) {
        for (QoreSandboxManager* sm : *managers) {
            add(sm);
        }
    } else {
        add(*all);
    }
    if (flat.empty()) {
        raiseRestrictedPath(name, xsink);
        return -1;
    }
    const std::vector<QoreSandboxManager*>* members = &flat;
    charge.accounts.reserve(members->size());
    for (QoreSandboxManager* sm : *members) {
        QoreSandboxMemoryAccount* account = sm->getMemoryAccount();
        if (account->tz_max_zones.load() <= 0 || account->tz_max_bytes.load() <= 0) {
            raiseSandboxPathError(name, directive, "a sandbox that governs the code grants no budget for time zones "
                "loaded from paths (see SandboxManager::setTimeZonePathLimits())", xsink);
            return -1;
        }
        account->ref();
        charge.accounts.push_back(account);
    }
    // the code of one tenant is bounded also across the sandboxes that the host creates for it
    if (managers) {
        // the Program's sandboxes decide; members with different domains, or a mixed one, have no tenant
        charge.domain.clear();
        for (QoreSandboxManager* sm : *members) {
            std::string d;
            int rc = QoreSandboxComposition::foldIsolationDomain(sm, d);
            if (rc < 0 || (rc > 0 && !charge.domain.empty() && charge.domain != d)) {
                charge.domain = QoreSandboxComposition::MixedIsolationDomain;
                break;
            }
            if (rc > 0) {
                charge.domain = d;
            }
        }
        // the file-system policy of each member decides
        charge.policy_managers.reserve(members->size());
        for (QoreSandboxManager* sm : *members) {
            sm->ref();
            charge.policy_managers.push_back(sm);
        }
    } else {
        charge.domain = qore_caller_isolation_domain();
        // while library code that untrusted code loaded is initialized, no file-system policy applies to the code
        // that runs; the policies of the loader's sandboxes decide, as for every other sandboxed load (qore#7566)
        if (qore_caller_in_untrusted_module_init()) {
            charge.policy_managers.reserve(members->size());
            for (QoreSandboxManager* sm : *members) {
                sm->ref();
                charge.policy_managers.push_back(sm);
            }
        }
    }
    if (qore_isolation_domain_is_mixed(charge.domain)) {
        raiseSandboxPathError(name, directive, "the code is governed by the sandboxes of different isolation domains",
            xsink);
        return -1;
    }
    return 0;
}
#endif

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLocalZone(const char* name) const {
    assert(name);
    return (localtz && !strcmp(AbstractQoreZoneInfo::getRegionName(localtz), name)) ? localtz : nullptr;
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadRegion(const char* name, ExceptionSink* xsink) {
    assert(name);
    // an empty region is UTC
    if (!*name) {
        return nullptr;
    }
    // the name of the local zone, which does not change after initialization, returns it without file access, also
    // if it is a path
    if (const AbstractQoreZoneInfo* local = findLocalZone(name)) {
        return local;
    }
#ifdef _Q_WINDOWS
    // a name from data is never loaded as a path, and no name is longer than the limit
    size_t len = strlen(name);
    if (len > MaxRegionNameLength || q_absolute_path_windows(name)) {
        raiseUnknownRegion(name, xsink);
        return nullptr;
    }
    // restricted code can use only the zoneinfo region names that the runtime knows exactly (not Windows time zone
    // names or other spellings), so the names that it adds to the cache are bounded, and it gets the same error for
    // any name that cannot be loaded
    if (callerRestricted()) {
        if (!isRegionName(name, len) || !win_lookup_tz(name)) {
            raiseUnknownRegion(name, xsink);
            return nullptr;
        }
        ExceptionSink xsink2;
        QoreAutoRWWriteLocker al(rwl);
        const AbstractQoreZoneInfo* rv = processFile(name, false, &xsink2);
        if (xsink2) {
            xsink2.clear();
            raiseUnknownRegion(name, xsink);
            return nullptr;
        }
        return rv;
    }
    QoreAutoRWWriteLocker al(rwl);
    // a zoneinfo region or Windows time zone name from the registry
    return processFile(name, false, xsink);
#else
    return loadRegion(name, xsink, callerRestricted());
#endif
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadDataRegion(const char* name, ExceptionSink* xsink) {
    assert(name);
#ifdef _Q_WINDOWS
    return findLoadRegion(name, xsink);
#else
    if (!*name) {
        return nullptr;
    }
    if (const AbstractQoreZoneInfo* local = findLocalZone(name)) {
        return local;
    }
    // restricted code gets the zone of the canonical name of the file reached; other code keeps the name as given, so
    // that its data round-trips
    return loadRegion(name, xsink, callerRestricted());
#endif
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadRegionForProgram(const char* name, QoreProgram* pgm,
        ExceptionSink* xsink) {
    assert(name && pgm);
#ifdef _Q_WINDOWS
    return findLoadRegion(name, xsink);
#else
    if (!*name) {
        return nullptr;
    }
    if (const AbstractQoreZoneInfo* local = findLocalZone(name)) {
        return local;
    }
    return loadRegion(name, xsink, programRestricted(pgm));
#endif
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadedZone(const char* name) {
    assert(name);
    if (const AbstractQoreZoneInfo* local = findLocalZone(name)) {
        return local;
    }
    QoreAutoRWReadLocker al(rwl);
#ifdef _Q_WINDOWS
    tzmap_t::iterator i = tzmap.find(name);
    return i != tzmap.end() ? i->second : nullptr;
#else
    alias_map_t::iterator i = region_aliases.find(name);
    if (i != region_aliases.end()) {
        return i->second.zone;
    }
    i = path_aliases.find(name);
    return i != path_aliases.end() ? i->second.zone : nullptr;
#endif
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadRegionOrPath(const char* name, ExceptionSink* xsink) {
    assert(name);
    // a path is loaded subject to the restrictions of the calling code, also the path of the local zone
    if (*name && isPathName(name)) {
        return findLoadRegionFromPath(name, xsink);
    }
    return findLoadRegion(name, xsink);
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadRegionFromPath(const char* name, ExceptionSink* xsink,
        QoreProgram* pgm) {
    assert(name);
    // restricted code (code that a sandbox governs or whose parse options restrict a functional domain, in a Program
    // that is not the host Program, also when it calls the code of a module) loads regions only; for the
    // %set-time-zone directive, the caller has checked that the Program is not restricted
#ifndef _Q_WINDOWS
    // code that a sandbox governs can load a path that its file-system policy allows, if every one of its sandboxes
    // grants a budget, charged to each of them (qore#7566); other restricted code cannot (code restricted only by its
    // parse options has no sandbox to charge); on Windows, restricted code cannot load paths
    std::unique_ptr<SandboxTzCharge> charge;
    // restricted also when no file-system policy applies (a system-policy call that sandboxed code makes) and while
    // library code that untrusted code loaded is initialized: every sandbox that governs the code decides and pays
    if (!pgm && callerRestrictedForPaths()) {
        charge.reset(new SandboxTzCharge);
        if (prepareSandboxCharge(name, *charge, xsink)) {
            return nullptr;
        }
    }
#else
    if (!pgm && callerRestricted()) {
        raiseRestrictedPath(name, xsink);
        return nullptr;
    }
#endif
    // the restrictions of the calling code apply before anything else, also to a zone that is cached already
    if (runtime_check_parse_option(PO_NO_FILESYSTEM)) {
        xsink->raiseException("ILLEGAL-FILESYSTEM-ACCESS", "cannot load a time zone from path '%s' when sandboxing "
            "restriction PO_NO_FILESYSTEM is set", qore_msg_path(name).c_str());
        return nullptr;
    }
    if (!*name) {
        xsink->raiseException("TZINFO-ERROR", "no zoneinfo file path given");
        return nullptr;
    }
#ifdef _Q_WINDOWS
    // a relative path is made absolute with the current directory once
    std::string path;
    if (q_absolute_path_windows(name)) {
        path = name;
    } else {
        char* cwd = _getcwd(nullptr, 0);
        if (!cwd) {
            xsink->raiseErrnoException("TZINFO-ERROR", errno, "cannot load the time zone from relative path '%s': "
                "cannot determine the current directory", qore_msg_path(name).c_str());
            return nullptr;
        }
        path = cwd;
        free(cwd);
        if (path.empty() || (path.back() != '\\' && path.back() != '/')) {
            path += '\\';
        }
        path += name;
    }
    {
        QoreAutoRWReadLocker al(rwl);
        tzmap_t::iterator i = tzmap.find(path);
        if (i != tzmap.end()) {
            return i->second;
        }
    }
    // the file is read without the lock
    std::string zname = path;
    std::unique_ptr<QoreZoneInfo> tzi(new QoreZoneInfo(zname, path.c_str(), xsink));
    if (!*tzi) {
        return nullptr;
    }
    QoreAutoRWWriteLocker al(rwl);
    tzmap_t::iterator i = tzmap.find(path);
    if (i != tzmap.end()) {
        return i->second;
    }
    // only trusted code loads paths on Windows; the number of zones is bounded, as they are never freed
    if (path_zone_count >= MaxPathZones) {
        xsink->raiseException("TZINFO-ERROR", "cannot load time zone file '%s': the process has loaded the maximum "
            "of %u time zone files", qore_msg_path(name).c_str(), MaxPathZones);
        return nullptr;
    }
    QoreZoneInfo* rv = tzi.get();
    tzmap[path] = rv;
    tzi.release();
    ++tzsize;
    ++path_zone_count;
    return rv;
#else
    // a relative path is made absolute with the current directory once; the policy is checked for this path, and
    // the file is opened at exactly this path
    std::string path;
    if (*name == '/') {
        path = name;
    } else {
        std::unique_ptr<char, decltype(&free)> cwd(getcwd(nullptr, 0), &free);
        if (!cwd) {
            xsink->raiseErrnoException("TZINFO-ERROR", errno, "cannot load the time zone from relative path '%s': "
                "cannot determine the current directory", qore_msg_path(name).c_str());
            return nullptr;
        }
        path = cwd.get();
        if (path.empty() || path.back() != '/') {
            path += '/';
        }
        path += name;
    }
    if (charge && !charge->policy_managers.empty()) {
        if (checkPolicyManagers(name, *charge, xsink)) {
            return nullptr;
        }
    } else if (checkPathPolicy(name, path, xsink)) {
        return nullptr;
    }
    return loadPath(name, path, xsink, charge.get());
#endif
}

int QoreTimeZoneManager::checkPolicyManagers(const char* name, const SandboxTzCharge& charge, ExceptionSink* xsink) {
    ExceptionSink xsink2;
    QoreAccessProbe probe(xsink2);
    QoreSandboxManager* denied_by = nullptr;
    if (!QoreSandboxComposition::checkFilesystemAccess(charge.policy_managers, name, QSEC_READ, &xsink2,
            &denied_by)) {
        // the refusal is raised again with another text: it counts for the sandbox that decided
        std::optional<QoreAccessDeciderHelper> decider;
        if (denied_by) {
            decider.emplace(*denied_by);
        }
        QoreStringDataHelper err(xsink2.getExceptionErr());
        QoreString code(err ? err.c_str() : "FILESYSTEM-ACCESS-DENIED");
        xsink2.clear();
        raisePathDenied(name, code.c_str(), xsink);
        return -1;
    }
    return 0;
}

const AbstractQoreZoneInfo* QoreTimeZoneManager::findLoadSandboxDirectivePath(const char* name,
        const std::vector<QoreSandboxManager*>& managers, ExceptionSink* xsink) {
    assert(name && !managers.empty());
#ifdef _Q_WINDOWS
    raiseRestrictedPath(name, xsink);
    return nullptr;
#else
    SandboxTzCharge charge;
    if (prepareSandboxCharge(name, charge, xsink, &managers)) {
        return nullptr;
    }
    // the name is checked against the policy of each sandbox before anything is accessed, also a zone that is cached
    if (checkPolicyManagers(name, charge, xsink)) {
        return nullptr;
    }
    return loadPath(name, std::string(name), xsink, &charge);
#endif
}

const AbstractQoreZoneInfo* findCreateOffsetZone(int seconds_east) {
    return QTZM.findCreateOffsetZone(seconds_east);
}

const AbstractQoreZoneInfo* find_create_timezone(const char* name, ExceptionSink* xsink) {
    assert(name);
    // see if it's a UTC offset
    if ((name[0] == '+' || name[0] == '-')
            && qore_isdigit(name[1]) && qore_isdigit(name[2])) {
        return QTZM.findCreateOffsetZone(name, xsink);
    }

    return QTZM.findLoadDataRegion(name, xsink);
}

int tz_get_utc_offset(const AbstractQoreZoneInfo* tz, int64 epoch_offset, bool &is_dst, const char*& zone_name) {
    return AbstractQoreZoneInfo::getUTCOffset(tz, epoch_offset, is_dst, zone_name);
}

bool tz_has_dst(const AbstractQoreZoneInfo* tz) {
    return AbstractQoreZoneInfo::hasDST(tz);
}

const char* tz_get_region_name(const AbstractQoreZoneInfo* tz) {
    return AbstractQoreZoneInfo::getRegionName(tz);
}
