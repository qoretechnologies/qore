/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file ProtobufHelper.cpp protobuf <-> Qore hash conversion implementation */
/*
    Qore protobuf module

    Copyright (C) 2026 Qore Technologies, s.r.o.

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
*/

#include "ProtobufHelper.h"

#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>

using google::protobuf::Message;
using google::protobuf::Descriptor;
using google::protobuf::FieldDescriptor;
using google::protobuf::OneofDescriptor;
using google::protobuf::Reflection;

namespace {
// the number of message levels being converted in this thread: the conversion recurses with the nesting of messages
thread_local int nesting_depth = 0;

//! counts a message level of a conversion, and checks the nesting depth and the thread's stack
class NestingGuard {
public:
    NestingGuard(const Descriptor* desc, ExceptionSink* xsink) {
        // the top-level message is level 0
        if (++nesting_depth > ProtobufHelper::MaxNesting + 1) {
            xsink->raiseException("PROTOBUF-DEPTH-ERROR", "message type '%s' is nested more than %d levels deep; "
                "deeper messages cannot be converted", std::string(desc->full_name()).c_str(),
                ProtobufHelper::MaxNesting);
            return;
        }
        if (q_check_stack(xsink)) {
            return;
        }
        ok = true;
    }

    ~NestingGuard() {
        --nesting_depth;
    }

    explicit operator bool() const {
        return ok;
    }

private:
    bool ok = false;
};

// the work of the conversions of this thread since the last check for cancellation, see check_step()
thread_local size_t conversion_steps = 0;

//! Counts a field, an element or a map entry of a conversion, and checks regularly if the thread was cancelled
/** The work of a conversion follows the size of its result, which can be much larger than what is converted: a value
    can be in a hash many times, and a message without data has a value for each field of its type (qore#9717)

    @param size the number of bytes copied for a string or binary value

    @return true for OK, false if an exception was raised
*/
bool check_step(ExceptionSink* xsink, size_t size = 0) {
    conversion_steps += 1 + size / 1024;
    if (conversion_steps < 256) {
        return true;
    }
    conversion_steps = 0;
    return !qore_check_cancel(xsink, "converting a protobuf message");
}

struct FieldContext {
    const Descriptor* msg_desc;
    const FieldDescriptor* field;
    const FieldDescriptor* val_field;
    int64_t elem_index = -1;
    bool is_map_value = false;

    std::string fieldName() const {
        if (field->is_extension()) {
            return ProtobufHelper::extensionKey(field);
        }
        return std::string(field->name());
    }

    std::string describe() const {
        std::string msg_name(msg_desc->full_name());
        std::string fname = fieldName();
        std::string tname(val_field->type_name());
        if (is_map_value) {
            return std::string("map field '") + fname + "' (" + tname
                + " value) in message type '" + msg_name + "'";
        }
        if (elem_index >= 0) {
            return std::string("repeated ") + tname + " field '" + fname
                + "' element " + std::to_string(elem_index) + " in message type '" + msg_name + "'";
        }
        return tname + " field '" + fname
            + "' in message type '" + msg_name + "'";
    }
};

// Resolves weak/opaque references (with a strong reference held by caller's ValueHolder) and unwraps Qore enums
// to their underlying scalar value.
static QoreValue unwrapValue(QoreValue raw_val, ValueHolder& holder, ExceptionSink* xsink) {
    holder = raw_val.resolveIndirectRef();
    if (*xsink) {
        return QoreValue();
    }
    QoreValue v = *holder;
    if (v.isEnum()) {
        return v.getEnumMember()->getValue();
    }
    return v;
}

static bool parseStrictSignedDecimal(const char* str, size_t len, int64_t min_val, int64_t max_val,
        int64_t& out, bool* out_of_range = nullptr) {
    if (out_of_range) {
        *out_of_range = false;
    }
    if (!len) {
        return false;
    }
    const char* start = str;
    const char* end = str + len;
    if (*start == '+') {
        ++start;
        if (start == end || *start < '0' || *start > '9') {
            return false;
        }
    }
    int64_t val = 0;
    auto res = std::from_chars(start, end, val);
    if (res.ec == std::errc::result_out_of_range && res.ptr == end) {
        if (out_of_range) {
            *out_of_range = true;
        }
        return false;
    }
    if (res.ec != std::errc() || res.ptr != end) {
        return false;
    }
    if (val < min_val || val > max_val) {
        if (out_of_range) {
            *out_of_range = true;
        }
        return false;
    }
    out = val;
    return true;
}

static bool parseStrictUnsignedDecimal(const char* str, size_t len, uint64_t max_val, uint64_t& out,
        bool* out_of_range = nullptr) {
    if (out_of_range) {
        *out_of_range = false;
    }
    if (!len) {
        return false;
    }
    const char* start = str;
    const char* end = str + len;
    if (*start == '-') {
        const char* p = start + 1;
        if (p < end) {
            bool all_digits = true;
            for (; p < end; ++p) {
                if (*p < '0' || *p > '9') {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits && out_of_range) {
                *out_of_range = true;
            }
        }
        return false;
    }
    if (*start == '+') {
        ++start;
        if (start == end || *start < '0' || *start > '9') {
            return false;
        }
    }
    uint64_t val = 0;
    auto res = std::from_chars(start, end, val);
    if (res.ec == std::errc::result_out_of_range && res.ptr == end) {
        if (out_of_range) {
            *out_of_range = true;
        }
        return false;
    }
    if (res.ec != std::errc() || res.ptr != end) {
        return false;
    }
    if (val > max_val) {
        if (out_of_range) {
            *out_of_range = true;
        }
        return false;
    }
    out = val;
    return true;
}

static bool parseStrictFloatString(const char* str, size_t len, double& out, bool& out_of_range) {
    out_of_range = false;
    if (!len) {
        return false;
    }
    // Exact proto3 JSON special float/double names
    if (len == 3 && std::memcmp(str, "NaN", 3) == 0) {
        out = std::numeric_limits<double>::quiet_NaN();
        return true;
    }
    if (len == 8 && std::memcmp(str, "Infinity", 8) == 0) {
        out = std::numeric_limits<double>::infinity();
        return true;
    }
    if (len == 9 && std::memcmp(str, "-Infinity", 9) == 0) {
        out = -std::numeric_limits<double>::infinity();
        return true;
    }

    // Validate complete ASCII decimal floating-point syntax: [+-]?(\d+(\.\d*)?|\.\d+)([eE][+-]?\d+)?
    // (rejects whitespace, embedded NUL, hex floats, non-proto3 inf/nan names, and trailing junk)
    const char* p = str;
    const char* end = str + len;
    if (*p == '+' || *p == '-') {
        ++p;
    }
    bool saw_digit = false;
    while (p < end && *p >= '0' && *p <= '9') {
        saw_digit = true;
        ++p;
    }
    if (p < end && *p == '.') {
        ++p;
        while (p < end && *p >= '0' && *p <= '9') {
            saw_digit = true;
            ++p;
        }
    }
    if (!saw_digit) {
        return false;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        if (p < end && (*p == '+' || *p == '-')) {
            ++p;
        }
        bool saw_exp_digit = false;
        while (p < end && *p >= '0' && *p <= '9') {
            saw_exp_digit = true;
            ++p;
        }
        if (!saw_exp_digit) {
            return false;
        }
    }
    if (p != end) {
        return false;
    }

    const char* parse_start = (*str == '+') ? (str + 1) : str;
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L
    double val = 0.0;
    auto res = std::from_chars(parse_start, end, val);
    if (res.ec == std::errc() && res.ptr == end) {
        out = val;
        return true;
    }
    if (res.ec == std::errc::result_out_of_range && res.ptr == end) {
        // Distinguish finite overflow (out of range -> error) from underflow to +/-0.0
        SimpleRefHolder<QoreNumberNode> num(new QoreNumberNode(parse_start));
        double d = num->getAsFloat();
        if (!num->ordinary() || !std::isfinite(d)) {
            out_of_range = true;
            return false;
        }
        out = d;
        return true;
    }
    return false;
#else
    SimpleRefHolder<QoreNumberNode> num(new QoreNumberNode(parse_start));
    double d = num->getAsFloat();
    if (!num->ordinary() || !std::isfinite(d)) {
        out_of_range = true;
        return false;
    }
    out = d;
    return true;
#endif
}

static QoreValue uint64ToQore(uint64_t val) {
    if (val > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        // Return an arbitrary-precision number for values in [2^63, 2^64 - 1] so they are not wrapped
        // to negative ints and round-trip losslessly through encode() and toJson() (qore#9658).
        return new QoreNumberNode(std::to_string(val).c_str());
    }
    return static_cast<int64>(val);
}

static bool convertToSignedInt(QoreValue raw_val, int64_t min_val, int64_t max_val, int64_t& out,
        const FieldContext& ctx, ExceptionSink* xsink, bool allow_string = true) {
    ValueHolder holder(xsink);
    QoreValue v = unwrapValue(raw_val, holder, xsink);
    if (*xsink) {
        return false;
    }

    switch (v.getType()) {
        case NT_INT: {
            int64_t iv = v.getAsBigInt();
            if (iv < min_val || iv > max_val) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = iv;
            return true;
        }
        case NT_FLOAT: {
            double d = v.getAsFloat();
            if (!std::isfinite(d)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert non-finite value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (std::trunc(d) != d) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert fractional value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (min_val == std::numeric_limits<int64_t>::min()
                    && max_val == std::numeric_limits<int64_t>::max()) {
                // 2^63 == 9223372036854775808.0 is exact in IEEE 754 double; >= 2^63 overflows int64_t
                if (d < -9223372036854775808.0 || d >= 9223372036854775808.0) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "value of type '%s' is out of range for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                    return false;
                }
            } else if (d < static_cast<double>(min_val) || d > static_cast<double>(max_val)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = static_cast<int64_t>(d);
            return true;
        }
        case NT_NUMBER: {
            const QoreNumberNode* num = v.get<const QoreNumberNode>();
            if (!num->ordinary()) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert non-finite value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (num->lessThan(static_cast<int64>(min_val)) || num->greaterThan(static_cast<int64>(max_val))) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            int64 iv = num->getAsBigInt();
            if (!num->equals(iv)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert fractional value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = static_cast<int64_t>(iv);
            return true;
        }
        case NT_STRING: {
            if (!allow_string) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            QoreStringValueHelper s(v, QCS_UTF8, xsink);
            if (*xsink || !check_step(xsink, s->size())) {
                return false;
            }
            bool out_of_range = false;
            if (!parseStrictSignedDecimal(s->c_str(), s->size(), min_val, max_val, out, &out_of_range)) {
                if (out_of_range) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "value of type '%s' is out of range for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                } else {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "cannot convert value of type '%s' for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                }
                return false;
            }
            return true;
        }
        default:
            xsink->raiseException("PROTOBUF-TYPE-ERROR",
                "cannot convert value of type '%s' for %s",
                raw_val.getFullTypeName(), ctx.describe().c_str());
            return false;
    }
}

static bool convertToUnsignedInt(QoreValue raw_val, uint64_t max_val, uint64_t& out,
        const FieldContext& ctx, ExceptionSink* xsink) {
    ValueHolder holder(xsink);
    QoreValue v = unwrapValue(raw_val, holder, xsink);
    if (*xsink) {
        return false;
    }

    switch (v.getType()) {
        case NT_INT: {
            int64_t iv = v.getAsBigInt();
            if (iv < 0 || static_cast<uint64_t>(iv) > max_val) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = static_cast<uint64_t>(iv);
            return true;
        }
        case NT_FLOAT: {
            double d = v.getAsFloat();
            if (!std::isfinite(d)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert non-finite value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (std::trunc(d) != d) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert fractional value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (max_val == std::numeric_limits<uint64_t>::max()) {
                // 2^64 == 18446744073709551616.0 is exact in IEEE 754 double; >= 2^64 overflows uint64_t
                if (d < 0.0 || d >= 18446744073709551616.0) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "value of type '%s' is out of range for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                    return false;
                }
            } else if (d < 0.0 || d > static_cast<double>(max_val)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = static_cast<uint64_t>(d);
            return true;
        }
        case NT_NUMBER: {
            const QoreNumberNode* num = v.get<const QoreNumberNode>();
            if (!num->ordinary()) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert non-finite value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (num->sign() < 0) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            if (!num->greaterThan(static_cast<int64>(std::numeric_limits<int64_t>::max()))) {
                int64 iv = num->getAsBigInt();
                if (!num->equals(iv)) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "cannot convert fractional value of type '%s' for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                    return false;
                }
                if (static_cast<uint64_t>(iv) > max_val) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "value of type '%s' is out of range for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                    return false;
                }
                out = static_cast<uint64_t>(iv);
                return true;
            }
            if (max_val <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            // Value > INT64_MAX: subtract 2^63 in arbitrary precision and check remainder in [0, INT64_MAX]
            SimpleRefHolder<QoreNumberNode> two63(new QoreNumberNode("9223372036854775808"));
            SimpleRefHolder<QoreNumberNode> rem(num->doMinus(**two63));
            if (rem->greaterThan(static_cast<int64>(std::numeric_limits<int64_t>::max()))) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            int64 lo = rem->getAsBigInt();
            if (!rem->equals(lo)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "cannot convert fractional value of type '%s' for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = static_cast<uint64_t>(lo) + (UINT64_C(1) << 63);
            return true;
        }
        case NT_STRING: {
            QoreStringValueHelper s(v, QCS_UTF8, xsink);
            if (*xsink || !check_step(xsink, s->size())) {
                return false;
            }
            bool out_of_range = false;
            if (!parseStrictUnsignedDecimal(s->c_str(), s->size(), max_val, out, &out_of_range)) {
                if (out_of_range) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "value of type '%s' is out of range for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                } else {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "cannot convert value of type '%s' for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                }
                return false;
            }
            return true;
        }
        default:
            xsink->raiseException("PROTOBUF-TYPE-ERROR",
                "cannot convert value of type '%s' for %s",
                raw_val.getFullTypeName(), ctx.describe().c_str());
            return false;
    }
}

static bool convertToDouble(QoreValue raw_val, double& out, const FieldContext& ctx, ExceptionSink* xsink) {
    ValueHolder holder(xsink);
    QoreValue v = unwrapValue(raw_val, holder, xsink);
    if (*xsink) {
        return false;
    }

    switch (v.getType()) {
        case NT_FLOAT:
            out = v.getAsFloat();
            return true;
        case NT_INT:
            out = static_cast<double>(v.getAsBigInt());
            return true;
        case NT_NUMBER: {
            const QoreNumberNode* num = v.get<const QoreNumberNode>();
            double d = num->getAsFloat();
            if (num->ordinary() && !std::isfinite(d)) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "value of type '%s' is out of range for %s",
                    raw_val.getFullTypeName(), ctx.describe().c_str());
                return false;
            }
            out = d;
            return true;
        }
        case NT_STRING: {
            QoreStringValueHelper s(v, QCS_UTF8, xsink);
            if (*xsink || !check_step(xsink, s->size())) {
                return false;
            }
            bool out_of_range = false;
            if (!parseStrictFloatString(s->c_str(), s->size(), out, out_of_range)) {
                if (out_of_range) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "value of type '%s' is out of range for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                } else {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "cannot convert value of type '%s' for %s",
                        raw_val.getFullTypeName(), ctx.describe().c_str());
                }
                return false;
            }
            return true;
        }
        default:
            xsink->raiseException("PROTOBUF-TYPE-ERROR",
                "cannot convert value of type '%s' for %s",
                raw_val.getFullTypeName(), ctx.describe().c_str());
            return false;
    }
}

static bool convertToFloat(QoreValue raw_val, float& out, const FieldContext& ctx, ExceptionSink* xsink) {
    double d;
    if (!convertToDouble(raw_val, d, ctx, xsink)) {
        return false;
    }
    float f = static_cast<float>(d);
    if (std::isfinite(d) && !std::isfinite(f)) {
        xsink->raiseException("PROTOBUF-TYPE-ERROR",
            "value of type '%s' is out of range for %s",
            raw_val.getFullTypeName(), ctx.describe().c_str());
        return false;
    }
    out = f;
    return true;
}

static bool convertToBool(QoreValue raw_val, bool& out, const FieldContext& ctx, ExceptionSink* xsink) {
    ValueHolder holder(xsink);
    QoreValue v = unwrapValue(raw_val, holder, xsink);
    if (*xsink) {
        return false;
    }

    if (v.getType() != NT_BOOLEAN) {
        xsink->raiseException("PROTOBUF-TYPE-ERROR",
            "cannot convert value of type '%s' for %s",
            raw_val.getFullTypeName(), ctx.describe().c_str());
        return false;
    }
    out = v.getAsBool();
    return true;
}

static bool convertToString(QoreValue raw_val, std::string& out, const FieldContext& ctx, ExceptionSink* xsink) {
    ValueHolder holder(xsink);
    QoreValue v = unwrapValue(raw_val, holder, xsink);
    if (*xsink) {
        return false;
    }

    if (v.getType() != NT_STRING) {
        xsink->raiseException("PROTOBUF-TYPE-ERROR",
            "cannot convert value of type '%s' for %s",
            raw_val.getFullTypeName(), ctx.describe().c_str());
        return false;
    }
    // a protobuf string is UTF-8 text (handles both QoreStringNode and inline short strings)
    QoreStringValueHelper str(v, QCS_UTF8, xsink);
    if (*xsink) {
        return false;
    }
    out.assign(str->c_str(), str->size());
    return check_step(xsink, out.size());
}

static bool convertToBytes(QoreValue raw_val, std::string& out, const FieldContext& ctx, ExceptionSink* xsink) {
    ValueHolder holder(xsink);
    QoreValue v = unwrapValue(raw_val, holder, xsink);
    if (*xsink) {
        return false;
    }

    if (v.getType() != NT_BINARY) {
        xsink->raiseException("PROTOBUF-TYPE-ERROR",
            "cannot convert value of type '%s' for %s",
            raw_val.getFullTypeName(), ctx.describe().c_str());
        return false;
    }
    const BinaryNode* bin = v.get<const BinaryNode>();
    out.assign(static_cast<const char*>(bin->getPtr()), bin->size());
    return check_step(xsink, out.size());
}
}

// returns the value of a string field as a UTF-8 string; raises INVALID-ENCODING if it is not valid UTF-8
/* A protobuf string is UTF-8 text: proto3 refuses a message with one that is not valid UTF-8, but proto2 does not
   check it (qore#6604); the text is checked where it enters the program
*/
static QoreStringNode* protobuf_string(const std::string& val, const FieldDescriptor* field, const char* what,
        const char* where, ExceptionSink* xsink) {
    if (!check_step(xsink, val.size())) {
        return nullptr;
    }
    if (q_get_invalid_text_offset(QCS_UTF8, val.data(), val.size()) >= 0) {
        QoreString desc;
        desc.sprintf("%s '%s'", what, std::string(field->full_name()).c_str());
        q_check_text_encoding(QCS_UTF8, val.data(), val.size(), where, desc.c_str(), xsink);
        return nullptr;
    }
    return new QoreStringNode(val.data(), val.size(), QCS_UTF8);
}

QoreHashNode* ProtobufHelper::messageToHash(const Message& msg, const char* where, ExceptionSink* xsink) {
    const Descriptor* desc = msg.GetDescriptor();
    const Reflection* ref = msg.GetReflection();

    NestingGuard guard(desc, xsink);
    if (!guard) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), xsink);

    for (int i = 0; i < desc->field_count(); ++i) {
        if (!check_step(xsink)) {
            return nullptr;
        }
        const FieldDescriptor* field = desc->field(i);

        // a member of a oneof has a value only when it is set: with the default values of the others, the hash would
        // not tell which member the message has, and encoding it would set another one (qore#9704)
        if (field->real_containing_oneof() && !ref->HasField(msg, field)) {
            continue;
        }

        // the holder releases a value returned with an exception
        ValueHolder val(xsink);
        if (field->is_map()) {
            val = mapFieldToHash(msg, field, ref, where, xsink);
        } else if (field->is_repeated()) {
            val = repeatedFieldToList(msg, field, ref, where, xsink);
        } else {
            val = fieldToQore(msg, field, ref, where, xsink);
        }
        if (*xsink || hash->setKeyValue(std::string(field->name()), val.release(), xsink)) {
            return nullptr;
        }
    }

    // the extension fields that are set in the message, which are not fields of its descriptor; they are given with
    // their full names in square brackets, as in protobuf's JSON and text formats
    if (desc->extension_range_count()) {
        std::vector<const FieldDescriptor*> fields;
        ref->ListFields(msg, &fields);
        for (const FieldDescriptor* field : fields) {
            if (!check_step(xsink)) {
                return nullptr;
            }
            if (!field->is_extension()) {
                continue;
            }
            ValueHolder val(xsink);
            if (field->is_repeated()) {
                val = repeatedFieldToList(msg, field, ref, where, xsink);
            } else {
                val = fieldToQore(msg, field, ref, where, xsink);
            }
            if (*xsink || hash->setKeyValue(extensionKey(field), val.release(), xsink)) {
                return nullptr;
            }
        }
    }

    return hash.release();
}

const FieldDescriptor* ProtobufHelper::findSetExtension(const Message& msg, ExceptionSink* xsink) {
    const Reflection* ref = msg.GetReflection();
    std::vector<const FieldDescriptor*> fields;
    ref->ListFields(msg, &fields);
    for (const FieldDescriptor* field : fields) {
        if (!check_step(xsink)) {
            return nullptr;
        }
        if (field->is_extension()) {
            return field;
        }
        if (field->cpp_type() != FieldDescriptor::CPPTYPE_MESSAGE) {
            continue;
        }
        // the nesting of the message was bounded when it was made from a hash
        if (field->is_repeated()) {
            for (int i = 0, e = ref->FieldSize(msg, field); i < e; ++i) {
                const FieldDescriptor* rv = check_step(xsink)
                    ? findSetExtension(ref->GetRepeatedMessage(msg, field, i), xsink)
                    : nullptr;
                if (rv || *xsink) {
                    return rv;
                }
            }
        } else {
            const FieldDescriptor* rv = findSetExtension(ref->GetMessage(msg, field), xsink);
            if (rv || *xsink) {
                return rv;
            }
        }
    }
    return nullptr;
}

std::string ProtobufHelper::extensionKey(const FieldDescriptor* field) {
    return std::string("[") + std::string(field->full_name()) + "]";
}

const FieldDescriptor* ProtobufHelper::findExtension(const Descriptor* desc, const char* key) {
    if (!desc->extension_range_count()) {
        return nullptr;
    }
    // "[full.name]", or the full name alone
    std::string name(key);
    if (name.size() > 2 && name.front() == '[' && name.back() == ']') {
        name = name.substr(1, name.size() - 2);
    }
    if (isNoSymbol(name)) {
        return nullptr;
    }
    const FieldDescriptor* field = desc->file()->pool()->FindExtensionByName(name);
    return field && field->containing_type() == desc ? field : nullptr;
}

bool ProtobufHelper::hashToMessage(const QoreHashNode* hash, Message* msg, ExceptionSink* xsink) {
    if (!hash) {
        return true;
    }

    const Descriptor* desc = msg->GetDescriptor();
    const Reflection* ref = msg->GetReflection();

    NestingGuard guard(desc, xsink);
    if (!guard) {
        return false;
    }

    ConstHashIterator hi(hash);
    while (hi.next()) {
        if (!check_step(xsink)) {
            return false;
        }
        const char* key = hi.getKey();
        const FieldDescriptor* field = desc->FindFieldByName(key);

        if (!field) {
            // Try camelCase -> snake_case conversion
            field = desc->FindFieldByCamelcaseName(key);
        }

        if (!field) {
            // an extension field of the message type
            field = findExtension(desc, key);
        }

        if (!field) {
            xsink->raiseException("PROTOBUF-FIELD-ERROR",
                "unknown field '%s' in message type '%s'", key, std::string(desc->full_name()).c_str());
            return false;
        }

        QoreValue val = hi.get();

        if (field->is_map()) {
            ValueHolder held(val.resolveIndirectRef(), xsink);
            if (*xsink) {
                return false;
            }
            if (held->getType() != NT_HASH) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "expected hash for map field '%s' in message type '%s', got type '%s'",
                    std::string(field->name()).c_str(), std::string(desc->full_name()).c_str(),
                    val.getFullTypeName());
                return false;
            }
            if (!setMapFieldFromHash(msg, field, ref, held->get<const QoreHashNode>(), xsink)) {
                return false;
            }
        } else if (field->is_repeated()) {
            ValueHolder held(val.resolveIndirectRef(), xsink);
            if (*xsink) {
                return false;
            }
            if (held->getType() != NT_LIST) {
                std::string fname = field->is_extension() ? extensionKey(field) : std::string(field->name());
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "expected list for repeated field '%s' in message type '%s', got type '%s'",
                    fname.c_str(), std::string(desc->full_name()).c_str(),
                    val.getFullTypeName());
                return false;
            }
            if (!setRepeatedFieldFromList(msg, field, ref, held->get<const QoreListNode>(), xsink)) {
                return false;
            }
        } else {
            const OneofDescriptor* oneof = field->real_containing_oneof();
            const FieldDescriptor* other = oneof ? ref->GetOneofFieldDescriptor(*msg, oneof) : nullptr;
            if (!setFieldFromQore(msg, field, ref, val, xsink)) {
                return false;
            }
            // setting a member clears the one that was set, so two members would lose the value of the first one; a
            // message member with no value sets nothing (qore#9704)
            if (other && other != field && ref->HasField(*msg, field)) {
                xsink->raiseException("PROTOBUF-FIELD-ERROR",
                    "fields '%s' and '%s' of message type '%s' cannot both have a value: they are members of the oneof "
                    "'%s'", std::string(other->name()).c_str(), std::string(field->name()).c_str(),
                    std::string(desc->full_name()).c_str(), std::string(oneof->name()).c_str());
                return false;
            }
        }
    }

    return true;
}

QoreValue ProtobufHelper::fieldToQore(const Message& msg, const FieldDescriptor* field,
        const Reflection* ref, const char* where, ExceptionSink* xsink) {
    switch (field->cpp_type()) {
        case FieldDescriptor::CPPTYPE_INT32:
            return (int64)ref->GetInt32(msg, field);
        case FieldDescriptor::CPPTYPE_INT64:
            return ref->GetInt64(msg, field);
        case FieldDescriptor::CPPTYPE_UINT32:
            return (int64)ref->GetUInt32(msg, field);
        case FieldDescriptor::CPPTYPE_UINT64:
            return uint64ToQore(ref->GetUInt64(msg, field));
        case FieldDescriptor::CPPTYPE_DOUBLE:
            return ref->GetDouble(msg, field);
        case FieldDescriptor::CPPTYPE_FLOAT:
            return (double)ref->GetFloat(msg, field);
        case FieldDescriptor::CPPTYPE_BOOL:
            return ref->GetBool(msg, field);
        case FieldDescriptor::CPPTYPE_STRING: {
            std::string scratch;
            const std::string& val = ref->GetStringReference(msg, field, &scratch);
            if (field->type() == FieldDescriptor::TYPE_BYTES) {
                if (!check_step(xsink, val.size())) {
                    return QoreValue();
                }
                {
                    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
                    bin->append(val.data(), val.size());
                    return bin.release();
                }
            }
            return protobuf_string(val, field, "string field", where, xsink);
        }
        case FieldDescriptor::CPPTYPE_ENUM:
            return (int64)ref->GetEnumValue(msg, field);
        case FieldDescriptor::CPPTYPE_MESSAGE: {
            // an unset message field has no value; its default instance is not converted, which for a message type
            // with a field of its own type would never end
            if (!ref->HasField(msg, field)) {
                return QoreValue();
            }
            const Message& sub = ref->GetMessage(msg, field);
            return messageToHash(sub, where, xsink);
        }
        default:
            xsink->raiseException("PROTOBUF-TYPE-ERROR",
                "unsupported field type for field '%s'", std::string(field->name()).c_str());
            return QoreValue();
    }
}

QoreListNode* ProtobufHelper::repeatedFieldToList(const Message& msg,
        const FieldDescriptor* field, const Reflection* ref, const char* where, ExceptionSink* xsink) {
    int count = ref->FieldSize(msg, field);
    ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);

    for (int i = 0; i < count; ++i) {
        if (!check_step(xsink)) {
            return nullptr;
        }
        ValueHolder val(repeatedElementToQore(msg, field, ref, i, where, xsink), xsink);
        if (*xsink || list->push(val.release(), xsink)) {
            return nullptr;
        }
    }

    return list.release();
}

QoreValue ProtobufHelper::repeatedElementToQore(const Message& msg,
        const FieldDescriptor* field, const Reflection* ref, int index, const char* where, ExceptionSink* xsink) {
    switch (field->cpp_type()) {
        case FieldDescriptor::CPPTYPE_INT32:
            return (int64)ref->GetRepeatedInt32(msg, field, index);
        case FieldDescriptor::CPPTYPE_INT64:
            return ref->GetRepeatedInt64(msg, field, index);
        case FieldDescriptor::CPPTYPE_UINT32:
            return (int64)ref->GetRepeatedUInt32(msg, field, index);
        case FieldDescriptor::CPPTYPE_UINT64:
            return uint64ToQore(ref->GetRepeatedUInt64(msg, field, index));
        case FieldDescriptor::CPPTYPE_DOUBLE:
            return ref->GetRepeatedDouble(msg, field, index);
        case FieldDescriptor::CPPTYPE_FLOAT:
            return (double)ref->GetRepeatedFloat(msg, field, index);
        case FieldDescriptor::CPPTYPE_BOOL:
            return ref->GetRepeatedBool(msg, field, index);
        case FieldDescriptor::CPPTYPE_STRING: {
            std::string scratch;
            const std::string& val = ref->GetRepeatedStringReference(msg, field, index, &scratch);
            if (field->type() == FieldDescriptor::TYPE_BYTES) {
                if (!check_step(xsink, val.size())) {
                    return QoreValue();
                }
                {
                    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
                    bin->append(val.data(), val.size());
                    return bin.release();
                }
            }
            return protobuf_string(val, field, "string field", where, xsink);
        }
        case FieldDescriptor::CPPTYPE_ENUM:
            return (int64)ref->GetRepeatedEnumValue(msg, field, index);
        case FieldDescriptor::CPPTYPE_MESSAGE: {
            const Message& sub = ref->GetRepeatedMessage(msg, field, index);
            return messageToHash(sub, where, xsink);
        }
        default:
            xsink->raiseException("PROTOBUF-TYPE-ERROR",
                "unsupported repeated field type for field '%s'", std::string(field->name()).c_str());
            return QoreValue();
    }
}

bool ProtobufHelper::setFieldFromQore(Message* msg, const FieldDescriptor* field,
        const Reflection* ref, QoreValue val, ExceptionSink* xsink,
        const Descriptor* owner_desc, const FieldDescriptor* map_field) {
    FieldContext ctx;
    if (map_field) {
        ctx.msg_desc = owner_desc;
        ctx.field = map_field;
        ctx.val_field = field;
        ctx.is_map_value = true;
    } else {
        ctx.msg_desc = msg->GetDescriptor();
        ctx.field = field;
        ctx.val_field = field;
    }

    switch (field->cpp_type()) {
        case FieldDescriptor::CPPTYPE_INT32: {
            int64_t iv;
            if (!convertToSignedInt(val, std::numeric_limits<int32_t>::min(),
                    std::numeric_limits<int32_t>::max(), iv, ctx, xsink)) {
                return false;
            }
            ref->SetInt32(msg, field, static_cast<int32_t>(iv));
            return true;
        }
        case FieldDescriptor::CPPTYPE_INT64: {
            int64_t iv;
            if (!convertToSignedInt(val, std::numeric_limits<int64_t>::min(),
                    std::numeric_limits<int64_t>::max(), iv, ctx, xsink)) {
                return false;
            }
            ref->SetInt64(msg, field, iv);
            return true;
        }
        case FieldDescriptor::CPPTYPE_UINT32: {
            uint64_t uv;
            if (!convertToUnsignedInt(val, std::numeric_limits<uint32_t>::max(), uv, ctx, xsink)) {
                return false;
            }
            ref->SetUInt32(msg, field, static_cast<uint32_t>(uv));
            return true;
        }
        case FieldDescriptor::CPPTYPE_UINT64: {
            uint64_t uv;
            if (!convertToUnsignedInt(val, std::numeric_limits<uint64_t>::max(), uv, ctx, xsink)) {
                return false;
            }
            ref->SetUInt64(msg, field, uv);
            return true;
        }
        case FieldDescriptor::CPPTYPE_DOUBLE: {
            double d;
            if (!convertToDouble(val, d, ctx, xsink)) {
                return false;
            }
            ref->SetDouble(msg, field, d);
            return true;
        }
        case FieldDescriptor::CPPTYPE_FLOAT: {
            float f;
            if (!convertToFloat(val, f, ctx, xsink)) {
                return false;
            }
            ref->SetFloat(msg, field, f);
            return true;
        }
        case FieldDescriptor::CPPTYPE_BOOL: {
            bool b;
            if (!convertToBool(val, b, ctx, xsink)) {
                return false;
            }
            ref->SetBool(msg, field, b);
            return true;
        }
        case FieldDescriptor::CPPTYPE_STRING: {
            std::string s;
            if (field->type() == FieldDescriptor::TYPE_BYTES) {
                if (!convertToBytes(val, s, ctx, xsink)) {
                    return false;
                }
            } else {
                if (!convertToString(val, s, ctx, xsink)) {
                    return false;
                }
            }
            ref->SetString(msg, field, std::move(s));
            return true;
        }
        case FieldDescriptor::CPPTYPE_ENUM: {
            int64_t iv;
            if (!convertToSignedInt(val, std::numeric_limits<int32_t>::min(),
                    std::numeric_limits<int32_t>::max(), iv, ctx, xsink, false)) {
                return false;
            }
            ref->SetEnumValue(msg, field, static_cast<int>(iv));
            return true;
        }
        case FieldDescriptor::CPPTYPE_MESSAGE: {
            ValueHolder held(val.resolveIndirectRef(), xsink);
            if (*xsink) {
                return false;
            }
            if (!ctx.is_map_value && (held->isNothing() || held->isNull())) {
                return true;
            }
            if (held->getType() != NT_HASH) {
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "expected hash for %s, got type '%s'",
                    ctx.describe().c_str(), val.getFullTypeName());
                return false;
            }
            Message* sub = ref->MutableMessage(msg, field);
            return hashToMessage(held->get<const QoreHashNode>(), sub, xsink);
        }
        default:
            xsink->raiseException("PROTOBUF-TYPE-ERROR",
                "unsupported field type for %s", ctx.describe().c_str());
            return false;
    }
}

bool ProtobufHelper::setRepeatedFieldFromList(Message* msg, const FieldDescriptor* field,
        const Reflection* ref, const QoreListNode* list, ExceptionSink* xsink) {
    FieldContext ctx;
    ctx.msg_desc = msg->GetDescriptor();
    ctx.field = field;
    ctx.val_field = field;

    for (size_t i = 0; i < list->size(); ++i) {
        if (!check_step(xsink)) {
            return false;
        }
        ctx.elem_index = static_cast<int64_t>(i);
        QoreValue val = list->retrieveEntry(i);

        switch (field->cpp_type()) {
            case FieldDescriptor::CPPTYPE_INT32: {
                int64_t iv;
                if (!convertToSignedInt(val, std::numeric_limits<int32_t>::min(),
                        std::numeric_limits<int32_t>::max(), iv, ctx, xsink)) {
                    return false;
                }
                ref->AddInt32(msg, field, static_cast<int32_t>(iv));
                break;
            }
            case FieldDescriptor::CPPTYPE_INT64: {
                int64_t iv;
                if (!convertToSignedInt(val, std::numeric_limits<int64_t>::min(),
                        std::numeric_limits<int64_t>::max(), iv, ctx, xsink)) {
                    return false;
                }
                ref->AddInt64(msg, field, iv);
                break;
            }
            case FieldDescriptor::CPPTYPE_UINT32: {
                uint64_t uv;
                if (!convertToUnsignedInt(val, std::numeric_limits<uint32_t>::max(), uv, ctx, xsink)) {
                    return false;
                }
                ref->AddUInt32(msg, field, static_cast<uint32_t>(uv));
                break;
            }
            case FieldDescriptor::CPPTYPE_UINT64: {
                uint64_t uv;
                if (!convertToUnsignedInt(val, std::numeric_limits<uint64_t>::max(), uv, ctx, xsink)) {
                    return false;
                }
                ref->AddUInt64(msg, field, uv);
                break;
            }
            case FieldDescriptor::CPPTYPE_DOUBLE: {
                double d;
                if (!convertToDouble(val, d, ctx, xsink)) {
                    return false;
                }
                ref->AddDouble(msg, field, d);
                break;
            }
            case FieldDescriptor::CPPTYPE_FLOAT: {
                float f;
                if (!convertToFloat(val, f, ctx, xsink)) {
                    return false;
                }
                ref->AddFloat(msg, field, f);
                break;
            }
            case FieldDescriptor::CPPTYPE_BOOL: {
                bool b;
                if (!convertToBool(val, b, ctx, xsink)) {
                    return false;
                }
                ref->AddBool(msg, field, b);
                break;
            }
            case FieldDescriptor::CPPTYPE_STRING: {
                std::string s;
                if (field->type() == FieldDescriptor::TYPE_BYTES) {
                    if (!convertToBytes(val, s, ctx, xsink)) {
                        return false;
                    }
                } else {
                    if (!convertToString(val, s, ctx, xsink)) {
                        return false;
                    }
                }
                ref->AddString(msg, field, std::move(s));
                break;
            }
            case FieldDescriptor::CPPTYPE_ENUM: {
                int64_t iv;
                if (!convertToSignedInt(val, std::numeric_limits<int32_t>::min(),
                        std::numeric_limits<int32_t>::max(), iv, ctx, xsink, false)) {
                    return false;
                }
                ref->AddEnumValue(msg, field, static_cast<int>(iv));
                break;
            }
            case FieldDescriptor::CPPTYPE_MESSAGE: {
                ValueHolder held(val.resolveIndirectRef(), xsink);
                if (*xsink) {
                    return false;
                }
                if (held->getType() != NT_HASH) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "expected hash for %s, got type '%s'",
                        ctx.describe().c_str(), val.getFullTypeName());
                    return false;
                }
                Message* sub = ref->AddMessage(msg, field);
                if (!hashToMessage(held->get<const QoreHashNode>(), sub, xsink)) {
                    return false;
                }
                break;
            }
            default:
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "unsupported repeated field type for %s", ctx.describe().c_str());
                return false;
        }
    }

    return true;
}

QoreHashNode* ProtobufHelper::mapFieldToHash(const Message& msg, const FieldDescriptor* field,
        const Reflection* ref, const char* where, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), xsink);

    int count = ref->FieldSize(msg, field);
    if (!count) {
        return hash.release();
    }
    const Descriptor* entry_desc = field->message_type();
    // a map entry is a message level, as in protobuf's parsers
    NestingGuard guard(entry_desc, xsink);
    if (!guard) {
        return nullptr;
    }
    const FieldDescriptor* key_field = entry_desc->map_key();
    const FieldDescriptor* value_field = entry_desc->map_value();

    for (int i = 0; i < count; ++i) {
        const Message& entry = ref->GetRepeatedMessage(msg, field, i);
        const Reflection* entry_ref = entry.GetReflection();

        // Get key as string
        std::string key_str;
        switch (key_field->cpp_type()) {
            case FieldDescriptor::CPPTYPE_STRING:
                key_str = entry_ref->GetString(entry, key_field);
                // a string key is UTF-8 text, as a string field is
                if (q_get_invalid_text_offset(QCS_UTF8, key_str.data(), key_str.size()) >= 0) {
                    QoreString desc;
                    desc.sprintf("map key of field '%s'", std::string(field->full_name()).c_str());
                    q_check_text_encoding(QCS_UTF8, key_str.data(), key_str.size(), where, desc.c_str(), xsink);
                    return nullptr;
                }
                break;
            case FieldDescriptor::CPPTYPE_INT32:
                key_str = std::to_string(entry_ref->GetInt32(entry, key_field));
                break;
            case FieldDescriptor::CPPTYPE_INT64:
                key_str = std::to_string(entry_ref->GetInt64(entry, key_field));
                break;
            case FieldDescriptor::CPPTYPE_UINT32:
                key_str = std::to_string(entry_ref->GetUInt32(entry, key_field));
                break;
            case FieldDescriptor::CPPTYPE_UINT64:
                key_str = std::to_string(entry_ref->GetUInt64(entry, key_field));
                break;
            case FieldDescriptor::CPPTYPE_BOOL:
                key_str = entry_ref->GetBool(entry, key_field) ? "true" : "false";
                break;
            default:
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "unsupported map key type for field '%s'", std::string(field->name()).c_str());
                return nullptr;
        }

        if (!check_step(xsink, key_str.size())) {
            return nullptr;
        }

        // Get value
        ValueHolder val(fieldToQore(entry, value_field, entry_ref, where, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        // a string key with a NUL character cannot be a hash key, and cut at the NUL character, it would merge
        // entries, so the message cannot be decoded to a hash
        if (QoreHashNode::checkKey(key_str.data(), key_str.size(), "PROTOBUF-DECODE-ERROR", "protobuf map key",
                xsink)) {
            return nullptr;
        }
        // a hash key is in the default encoding: the UTF-8 key is converted to it, as parse_json() converts its keys;
        // with a UTF-8 default encoding, the key is used as it is
        if (QCS_DEFAULT == QCS_UTF8) {
            if (hash->setKeyValue(key_str.c_str(), val.release(), xsink) || *xsink) {
                return nullptr;
            }
            continue;
        }
        QoreString key(key_str.data(), key_str.size(), QCS_UTF8);
        if (hash->setKeyValue(key, val.release(), xsink) || *xsink) {
            return nullptr;
        }
    }

    return hash.release();
}

bool ProtobufHelper::setMapFieldFromHash(Message* msg, const FieldDescriptor* field,
        const Reflection* ref, const QoreHashNode* hash, ExceptionSink* xsink) {
    const Descriptor* entry_desc = field->message_type();
    const FieldDescriptor* key_field = entry_desc->map_key();
    const FieldDescriptor* value_field = entry_desc->map_value();
    if (hash->empty()) {
        return true;
    }
    // a map entry is a message level, as in protobuf's parsers
    NestingGuard guard(entry_desc, xsink);
    if (!guard) {
        return false;
    }

    const Descriptor* owner_desc = msg->GetDescriptor();
    ConstHashIterator hi(hash);
    while (hi.next()) {
        // Parse and validate key before adding the map entry
        const char* key = hi.getKey();
        if (!check_step(xsink, strlen(key))) {
            return false;
        }
        std::string key_utf8;
        int64_t key_i64 = 0;
        uint64_t key_u64 = 0;
        bool key_bool = false;

        switch (key_field->cpp_type()) {
            case FieldDescriptor::CPPTYPE_STRING: {
                // a hash key is in the default encoding, a protobuf string key is UTF-8 text; with a UTF-8 default
                // encoding, the key is used as it is
                if (QCS_DEFAULT == QCS_UTF8) {
                    key_utf8.assign(key);
                } else {
                    QoreString key_str(key, QCS_DEFAULT);
                    TempEncodingHelper utf8_key(key_str, QCS_UTF8, xsink);
                    if (!utf8_key) {
                        return false;
                    }
                    key_utf8.assign(utf8_key->c_str(), utf8_key->size());
                }
                break;
            }
            case FieldDescriptor::CPPTYPE_INT32:
                if (!parseStrictSignedDecimal(key, std::strlen(key), std::numeric_limits<int32_t>::min(),
                        std::numeric_limits<int32_t>::max(), key_i64)) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "invalid %s map key (type 'string') for map field '%s' in message type '%s'",
                        std::string(key_field->type_name()).c_str(), std::string(field->name()).c_str(),
                        std::string(owner_desc->full_name()).c_str());
                    return false;
                }
                break;
            case FieldDescriptor::CPPTYPE_INT64:
                if (!parseStrictSignedDecimal(key, std::strlen(key), std::numeric_limits<int64_t>::min(),
                        std::numeric_limits<int64_t>::max(), key_i64)) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "invalid %s map key (type 'string') for map field '%s' in message type '%s'",
                        std::string(key_field->type_name()).c_str(), std::string(field->name()).c_str(),
                        std::string(owner_desc->full_name()).c_str());
                    return false;
                }
                break;
            case FieldDescriptor::CPPTYPE_UINT32:
                if (!parseStrictUnsignedDecimal(key, std::strlen(key), std::numeric_limits<uint32_t>::max(),
                        key_u64)) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "invalid %s map key (type 'string') for map field '%s' in message type '%s'",
                        std::string(key_field->type_name()).c_str(), std::string(field->name()).c_str(),
                        std::string(owner_desc->full_name()).c_str());
                    return false;
                }
                break;
            case FieldDescriptor::CPPTYPE_UINT64:
                if (!parseStrictUnsignedDecimal(key, std::strlen(key), std::numeric_limits<uint64_t>::max(),
                        key_u64)) {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "invalid %s map key (type 'string') for map field '%s' in message type '%s'",
                        std::string(key_field->type_name()).c_str(), std::string(field->name()).c_str(),
                        std::string(owner_desc->full_name()).c_str());
                    return false;
                }
                break;
            case FieldDescriptor::CPPTYPE_BOOL:
                if (std::strcmp(key, "true") == 0) {
                    key_bool = true;
                } else if (std::strcmp(key, "false") == 0) {
                    key_bool = false;
                } else {
                    xsink->raiseException("PROTOBUF-TYPE-ERROR",
                        "invalid bool map key (type 'string', expected 'true' or 'false') for map field '%s' "
                        "in message type '%s'",
                        std::string(field->name()).c_str(), std::string(owner_desc->full_name()).c_str());
                    return false;
                }
                break;
            default:
                xsink->raiseException("PROTOBUF-TYPE-ERROR",
                    "unsupported map key type for map field '%s' in message type '%s'",
                    std::string(field->name()).c_str(), std::string(owner_desc->full_name()).c_str());
                return false;
        }

        Message* entry = ref->AddMessage(msg, field);
        const Reflection* entry_ref = entry->GetReflection();
        switch (key_field->cpp_type()) {
            case FieldDescriptor::CPPTYPE_STRING:
                entry_ref->SetString(entry, key_field, std::move(key_utf8));
                break;
            case FieldDescriptor::CPPTYPE_INT32:
                entry_ref->SetInt32(entry, key_field, static_cast<int32_t>(key_i64));
                break;
            case FieldDescriptor::CPPTYPE_INT64:
                entry_ref->SetInt64(entry, key_field, key_i64);
                break;
            case FieldDescriptor::CPPTYPE_UINT32:
                entry_ref->SetUInt32(entry, key_field, static_cast<uint32_t>(key_u64));
                break;
            case FieldDescriptor::CPPTYPE_UINT64:
                entry_ref->SetUInt64(entry, key_field, key_u64);
                break;
            case FieldDescriptor::CPPTYPE_BOOL:
                entry_ref->SetBool(entry, key_field, key_bool);
                break;
            default:
                break;
        }

        // Set value (naming the enclosing message and map field on type errors)
        if (!setFieldFromQore(entry, value_field, entry_ref, hi.get(), xsink, owner_desc, field)) {
            return false;
        }
    }

    return true;
}
