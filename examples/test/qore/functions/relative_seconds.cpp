/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include <qore/Qore.h>

#include <cstdio>
#include <memory>
#include <stdexcept>
#include <string>

static unsigned cases = 0;

static void require(bool valid, const char* message) {
    if (!valid) {
        throw std::runtime_error(message);
    }
}

static void check(const DateTime& value, int64 expected_us) {
    require(value.isRelative(), "expected a relative date");
    require(value.getRelativeMicroseconds() == expected_us, "incorrect duration");
    require(!value.getYear() && !value.getMonth() && !value.getDay(), "elapsed time became calendar time");
    require(value.getHour() == expected_us / 3600000000LL, "incorrect elapsed hours");
    require(value.getMinute() == (expected_us / 60000000) % 60, "incorrect minutes");
    require(value.getSecond() == (expected_us / 1000000) % 60, "incorrect seconds");
    require(value.getMicrosecond() == expected_us % 1000000, "incorrect microseconds");
    ++cases;
}

static void secondsCases() {
    std::unique_ptr<DateTime> origin(DateTime::makeAbsolute(nullptr, int64(1790000000), 123456));
    // An independent microsecond oracle stays within both the int hour and int64 duration ranges.
    for (int64 seconds : {3600000000LL, 0LL, 1LL, -1LL, 60LL, -60LL, 3600LL, -3600LL, 86400LL, -86400LL,
            2147483647LL, 2147483648LL, 2147486400LL, 4294967296LL,
            -2147483647LL, -2147483648LL, -2147486400LL, -3600000000LL, -4294967296LL,
            7730941129200LL, -7730941132800LL}) {
        for (int micros : {-2147483647 - 1, -1000001, -999999, -1, 0, 1, 999999, 1000001, 2147483647}) {
            const int64 expected_us = seconds * 1000000 + micros;
            ExceptionSink xsink;
            std::unique_ptr<DateTime> value(DateTime::makeRelativeFromSeconds(seconds, micros, &xsink));
            require(value && !xsink, "DateTime::makeRelativeFromSeconds() raised an exception");
            check(*value, expected_us);
            SimpleRefHolder<DateTimeNode> node(DateTimeNode::makeRelativeFromSeconds(seconds, micros, &xsink));
            require(*node && !xsink, "DateTimeNode::makeRelativeFromSeconds() raised an exception");
            check(**node, expected_us);
            DateTime assigned(false);
            require(!assigned.setRelativeDateSeconds(seconds, micros, &xsink) && !xsink,
                "DateTime::setRelativeDateSeconds() raised an exception");
            check(assigned, expected_us);
        }
        QoreValue input(seconds);
        DateTimeValueHelper value(input);
        check(**value, seconds * 1000000);
        DateTimeNodeValueHelper node(input);
        check(**node, seconds * 1000000);
        DateTime converted(input);
        check(converted, seconds * 1000000);
        SimpleRefHolder<DateTimeNode> converted_node(new DateTimeNode(input));
        check(**converted_node, seconds * 1000000);
        ExceptionSink xsink;
        DateTime added(true);
        require(!added.addSecondsTo(seconds, 0, &xsink) && !xsink, "DateTime::addSecondsTo() raised an exception");
        check(added, seconds * 1000000);
        std::unique_ptr<DateTime> sum(origin->add(converted, &xsink));
        require(sum && !xsink, "DateTime::add() raised an exception");
        require(sum->getEpochSecondsUTC() - origin->getEpochSecondsUTC() == seconds,
            "absolute-date addition lost elapsed seconds");
        require(sum->getMicrosecond() == 123456, "absolute-date addition lost microseconds");
        ++cases;
    }
    for (double seconds : {2147483648.25, 3600000000.5, -2147483648.25, -3600000000.5}) {
        QoreValue input(seconds);
        const int64 expected_us = static_cast<int64>(seconds * 1000000);
        DateTimeValueHelper value(input);
        check(**value, expected_us);
        DateTimeNodeValueHelper node(input);
        check(**node, expected_us);
    }
    // The fraction brings these inputs back inside the normalized hour range before it is narrowed.
    for (int64 seconds : {7730941132800LL, -7730941136400LL}) {
        int micros = seconds > 0 ? -1 : 1;
        int64 expected_us = seconds * 1000000 + micros;
        ExceptionSink xsink;
        std::unique_ptr<DateTime> value(DateTime::makeRelativeFromSeconds(seconds, micros, &xsink));
        require(value && !xsink, "DateTime::makeRelativeFromSeconds() raised an exception");
        check(*value, expected_us);
        SimpleRefHolder<DateTimeNode> node(DateTimeNode::makeRelativeFromSeconds(seconds, micros, &xsink));
        require(*node && !xsink, "DateTimeNode::makeRelativeFromSeconds() raised an exception");
        check(**node, expected_us);
        DateTime assigned(false);
        require(!assigned.setRelativeDateSeconds(seconds, micros, &xsink) && !xsink,
            "DateTime::setRelativeDateSeconds() raised an exception");
        check(assigned, expected_us);
    }
    // one hour more is out of range: the overloads with an exception sink raise INVALID-DATE (issue #6103)
    for (int64 seconds : {7730941132800LL, -7730941136400LL}) {
        ExceptionSink xsink;
        std::unique_ptr<DateTime> value(DateTime::makeRelativeFromSeconds(seconds, 0, &xsink));
        require(!value && xsink, "DateTime::makeRelativeFromSeconds() did not raise an exception");
        xsink.clear();
        SimpleRefHolder<DateTimeNode> node(DateTimeNode::makeRelativeFromSeconds(seconds, 0, &xsink));
        require(!*node && xsink, "DateTimeNode::makeRelativeFromSeconds() did not raise an exception");
        xsink.clear();
        DateTime assigned(false);
        require(assigned.setRelativeDateSeconds(seconds, 0, &xsink) && xsink,
            "DateTime::setRelativeDateSeconds() did not raise an exception");
        xsink.clear();
        ++cases;
    }
}

static void checkComponents(const DateTime& value, int y, int mo, int d, int h, int mi, int s, int us,
        const char* input) {
    auto fail_msg = [&](const char* what) {
        return std::string(what) + " for input '" + input + "'";
    };
    require(value.isRelative(), fail_msg("expected a relative date").c_str());
    require(value.getYear() == y, fail_msg("incorrect year").c_str());
    require(value.getMonth() == mo, fail_msg("incorrect month").c_str());
    require(value.getDay() == d, fail_msg("incorrect day").c_str());
    require(value.getHour() == h, fail_msg("incorrect hour").c_str());
    require(value.getMinute() == mi, fail_msg("incorrect minute").c_str());
    require(value.getSecond() == s, fail_msg("incorrect second").c_str());
    require(value.getMicrosecond() == us, fail_msg("incorrect microsecond").c_str());
    ++cases;
}

static void relativeStringCases() {
    struct StrCase {
        const char* input;
        int y, mo, d, h, mi, s, us;
    };
    const StrCase str_cases[] = {
        // 1 to 6 fraction digits
        {"1.5", 0, 0, 0, 0, 0, 1, 500000},
        {"1.12", 0, 0, 0, 0, 0, 1, 120000},
        {"1.123", 0, 0, 0, 0, 0, 1, 123000},
        {"1.1234", 0, 0, 0, 0, 0, 1, 123400},
        {"1.12345", 0, 0, 0, 0, 0, 1, 123450},
        {"1.123456", 0, 0, 0, 0, 0, 1, 123456},
        // 7, 12, and 30 fraction digits
        {"1.1234567", 0, 0, 0, 0, 0, 1, 123456},
        {"1.123456789012", 0, 0, 0, 0, 0, 1, 123456},
        {"1.123456789012345678901234567890", 0, 0, 0, 0, 0, 1, 123456},
        {"1.999999999999999999999999999999", 0, 0, 0, 0, 0, 1, 999999},
        // leading zeros
        {"1.05", 0, 0, 0, 0, 0, 1, 50000},
        {"1.000001", 0, 0, 0, 0, 0, 1, 1},
        {"1.0000019", 0, 0, 0, 0, 0, 1, 1},
        {"1.0000001", 0, 0, 0, 0, 0, 1, 0},
        {"1.000000000000000000000000000001", 0, 0, 0, 0, 0, 1, 0},
        {"0.0000001", 0, 0, 0, 0, 0, 0, 0},
        // text after digits and text before dot
        {"100.5", 0, 0, 0, 0, 1, 0, 500000},
        {"100.5,102.0", 0, 0, 0, 0, 1, 0, 500000},
        {"1.5abc", 0, 0, 0, 0, 0, 1, 500000},
        {"1.5,2", 0, 0, 0, 0, 0, 1, 500000},
        {"1.1234567,trailing", 0, 0, 0, 0, 0, 1, 123456},
        {"1.1234567.890", 0, 0, 0, 0, 0, 1, 123456},
        {"100,102.5", 0, 0, 0, 0, 1, 0, 0},
        {"100,102.0123456", 0, 0, 0, 0, 1, 0, 0},
        // no digit after dot
        {"1.", 0, 0, 0, 0, 0, 1, 0},
        {"1.abc", 0, 0, 0, 0, 0, 1, 0},
        {"1.-5", 0, 0, 0, 0, 0, 1, 0},
        {"1..5", 0, 0, 0, 0, 0, 1, 0},
        {".", 0, 0, 0, 0, 0, 0, 0},
        {"-.", 0, 0, 0, 0, 0, 0, 0},
        // leading dot, whitespace, plus, non-numeric
        {".5", 0, 0, 0, 0, 0, 0, 500000},
        {" .5", 0, 0, 0, 0, 0, 0, 500000},
        {"+1.1234567", 0, 0, 0, 0, 0, 1, 123456},
        {"abc.5", 0, 0, 0, 0, 0, 0, 0},
        {"", 0, 0, 0, 0, 0, 0, 0},
        // negative values
        {"-1.5", 0, 0, 0, 0, 0, -1, -500000},
        {"-1.123456", 0, 0, 0, 0, 0, -1, -123456},
        {"-1.1234567", 0, 0, 0, 0, 0, -1, -123456},
        {"-1.123456789012", 0, 0, 0, 0, 0, -1, -123456},
        {"-1.123456789012345678901234567890", 0, 0, 0, 0, 0, -1, -123456},
        {"-1.0000001", 0, 0, 0, 0, 0, -1, 0},
        {"-0.5", 0, 0, 0, 0, 0, 0, -500000},
        {"-0.1234567", 0, 0, 0, 0, 0, 0, -123456},
        {"-0.0000001", 0, 0, 0, 0, 0, 0, 0},
        {"-100.5", 0, 0, 0, 0, -1, 0, -500000},
        {"-100.5,102.0", 0, 0, 0, 0, -1, 0, -500000},
        {"-1.", 0, 0, 0, 0, 0, -1, 0},
        {"-1.abc", 0, 0, 0, 0, 0, -1, 0},
        {"-.5", 0, 0, 0, 0, 0, 0, -500000},
        {" -1.1234567", 0, 0, 0, 0, 0, -1, -123456},
        // 8-digit date-only and 14-digit YYYYMMDDHHmmSS strings
        {"00010203", 1, 2, 3, 0, 0, 0, 0},
        {"00010203.1234567", 1, 2, 3, 0, 0, 0, 123456},
        {"00010203,foo", 1, 2, 3, 0, 0, 0, 0},
        {"-00010203", -1, -2, -3, 0, 0, 0, 0},
        {"-00010203.1234567", -1, -2, -3, 0, 0, 0, -123456},
        {"+00010203", 1, 2, 3, 0, 0, 0, 0},
        {" 00010203", 1, 2, 3, 0, 0, 0, 0},
        {"00010203040506.1234567", 1, 2, 3, 4, 5, 6, 123456},
        {"-00010203040506.1234567", -1, -2, -3, -4, -5, -6, -123456},
        {"-1234567", 0, 0, -1, -23, -46, -7, 0},
    };
    for (const StrCase& tc : str_cases) {
        // 1. DateTime::setRelativeDate(const char*)
        DateTime dt;
        dt.setRelativeDate(tc.input);
        checkComponents(dt, tc.y, tc.mo, tc.d, tc.h, tc.mi, tc.s, tc.us, tc.input);

        // 2. DateTime(const QoreValue) with QoreStringNode
        SimpleRefHolder<QoreStringNode> str(new QoreStringNode(tc.input));
        QoreValue val(*str);
        DateTime dt_val(val);
        checkComponents(dt_val, tc.y, tc.mo, tc.d, tc.h, tc.mi, tc.s, tc.us, tc.input);

        // 3. DateTimeNode(const QoreValue) with QoreStringNode
        SimpleRefHolder<DateTimeNode> dtn(new DateTimeNode(val));
        checkComponents(**dtn, tc.y, tc.mo, tc.d, tc.h, tc.mi, tc.s, tc.us, tc.input);
    }
}

int main() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int status = 0;
    try {
        secondsCases();
        relativeStringCases();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL after %u cases: %s\n", cases, error.what());
        status = 1;
    }
    qore_cleanup();
    if (!status) {
        std::printf("PASS: %u relative-seconds cases\n", cases);
    }
    return status;
}
