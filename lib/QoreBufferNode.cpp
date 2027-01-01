/*
    QoreBufferNode.cpp

    Qore Programming Language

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>
#include "qore/intern/ql_math.h"
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreBufferNodePrivate.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#ifdef DEBUG
#include "qore/intern/ql_debug.h"
#endif

#ifdef _Q_WINDOWS
#include <malloc.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreSandboxMemory.h"

#include <limits>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <vector>

static constexpr size_t QORE_BUFFER_ALIGNMENT = 64;
static constexpr int32_t QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION = 38;
static constexpr int32_t QORE_BUFFER_DECIMAL128_DEFAULT_SCALE = 0;

//! Returns the size of a bitmap with one bit for each element, in whole 64-bit words; every size fits
static size_t qore_buffer_bitmap_bytes(size_t elements) {
    return (elements / 64 + (elements % 64 ? 1 : 0)) * 8;
}

static bool qore_buffer_external_storage_supported(QoreBufferElementType element_type) {
    switch (element_type) {
        case QoreBufferElementType::Int8:
        case QoreBufferElementType::Int16:
        case QoreBufferElementType::Int32:
        case QoreBufferElementType::Int64:
        case QoreBufferElementType::Float32:
        case QoreBufferElementType::Float64:
        case QoreBufferElementType::Bool:
        case QoreBufferElementType::Decimal128:
            return true;
        default:
            return false;
    }
}

struct qore_buffer_decimal_parse_result_t {
    __int128 unscaled = 0;
    int32_t scale = 0;
    int32_t precision = 1;
};

static __int128 qore_buffer_decimal_pow10(int32_t exp) {
    assert(exp >= 0 && exp <= QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
    __int128 rv = 1;
    for (int32_t i = 0; i < exp; ++i) {
        rv *= 10;
    }
    return rv;
}

static __int128 qore_buffer_decimal_abs(__int128 value) {
    return value < 0 ? -value : value;
}

static int32_t qore_buffer_decimal_precision(__int128 value) {
    __int128 v = qore_buffer_decimal_abs(value);
    int32_t rv = 1;
    while (v >= 10) {
        v /= 10;
        ++rv;
    }
    return rv;
}

static bool qore_buffer_decimal_fits_precision(__int128 value, int32_t precision) {
    assert(precision > 0 && precision <= QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
    return qore_buffer_decimal_abs(value) < qore_buffer_decimal_pow10(precision);
}

static QoreBufferDecimal128 qore_buffer_decimal_storage_from_int128(__int128 value) {
    unsigned __int128 bits = static_cast<unsigned __int128>(value);
    return QoreBufferDecimal128{static_cast<uint64_t>(bits), static_cast<int64_t>(bits >> 64)};
}

static __int128 qore_buffer_decimal_storage_to_int128(QoreBufferDecimal128 value) {
    unsigned __int128 bits = (static_cast<unsigned __int128>(static_cast<uint64_t>(value.high)) << 64)
        | value.low;
    return static_cast<__int128>(bits);
}

static std::string qore_buffer_decimal_to_string(__int128 unscaled, int32_t scale) {
    bool negative = unscaled < 0;
    unsigned __int128 value = negative
        ? static_cast<unsigned __int128>(-unscaled)
        : static_cast<unsigned __int128>(unscaled);

    std::string digits;
    do {
        digits.push_back(static_cast<char>('0' + (value % 10)));
        value /= 10;
    } while (value);
    std::reverse(digits.begin(), digits.end());

    if (scale > 0) {
        if (static_cast<int32_t>(digits.size()) <= scale) {
            digits.insert(0, static_cast<size_t>(scale - digits.size() + 1), '0');
        }
        digits.insert(digits.end() - scale, '.');
        while (!digits.empty() && digits.back() == '0') {
            digits.pop_back();
        }
        if (!digits.empty() && digits.back() == '.') {
            digits.pop_back();
        }
    }

    if (negative && digits != "0") {
        digits.insert(digits.begin(), '-');
    }
    return digits;
}

/** @param precision the precision of the decimal value
    @param scale the scale of the decimal value, or -1 if it is inferred from the value

    A number is converted with its exact decimal value when it has one that fits \a precision and \a scale, and
    otherwise with its display string (QoreNumberNode::getDecimalString(); issue #6837)
*/
static int qore_buffer_decimal_value_string(QoreValue value, std::string& str, const char* context,
        ExceptionSink* xsink, int32_t precision, int32_t scale) {
    switch (value.getType()) {
        case NT_INT:
            str = std::to_string(value.getAsBigInt());
            return 0;
        case NT_NUMBER: {
            const QoreNumberNode* number = value.get<const QoreNumberNode>();
            if (!number->ordinary()) {
                xsink->raiseException("BUFFER-RANGE-ERROR",
                    "cannot assign non-finite number value to buffer<decimal128> %s", context);
                return -1;
            }
            QoreString tmp;
            if (number->getDecimalString(tmp, precision, scale, xsink)) {
                return -1;
            }
            str.assign(tmp.c_str(), tmp.size());
            return 0;
        }
        default:
            xsink->raiseException("BUFFER-TYPE-ERROR",
                "cannot assign type '%s' to buffer<decimal128> %s; expected int or number; use number literals "
                "(for example 1.23n) for exact decimal values", value.getFullTypeName(), context);
            return -1;
    }
}

static int qore_buffer_parse_decimal_string(const std::string& input, qore_buffer_decimal_parse_result_t& out,
        const char* context, ExceptionSink* xsink) {
    size_t begin = 0;
    while (begin < input.size() && qore_isspace(input[begin])) {
        ++begin;
    }
    size_t end = input.size();
    while (end > begin && qore_isspace(input[end - 1])) {
        --end;
    }
    if (begin == end) {
        xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign empty decimal value to buffer<decimal128> %s",
            context);
        return -1;
    }

    bool negative = false;
    size_t pos = begin;
    if (input[pos] == '+' || input[pos] == '-') {
        negative = input[pos] == '-';
        ++pos;
    }

    bool seen_digit = false;
    bool seen_dot = false;
    int64_t fractional_digits = 0;
    std::string digits;
    for (; pos < end; ++pos) {
        unsigned char c = static_cast<unsigned char>(input[pos]);
        if (qore_isdigit(c)) {
            seen_digit = true;
            digits.push_back(static_cast<char>(c));
            if (seen_dot) {
                ++fractional_digits;
            }
            continue;
        }
        if (input[pos] == '.' && !seen_dot) {
            seen_dot = true;
            continue;
        }
        break;
    }

    if (!seen_digit) {
        xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> %s; "
            "expected at least one digit", input.c_str(), context);
        return -1;
    }

    int64_t exponent = 0;
    if (pos < end && (input[pos] == 'e' || input[pos] == 'E')) {
        ++pos;
        bool exponent_negative = false;
        if (pos < end && (input[pos] == '+' || input[pos] == '-')) {
            exponent_negative = input[pos] == '-';
            ++pos;
        }
        if (pos == end || !qore_isdigit(input[pos])) {
            xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> %s; "
                "invalid exponent", input.c_str(), context);
            return -1;
        }
        while (pos < end && qore_isdigit(input[pos])) {
            exponent = (exponent * 10) + (input[pos] - '0');
            if (exponent > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION * 2) {
                xsink->raiseException("BUFFER-RANGE-ERROR", "cannot assign decimal value '%s' to "
                    "buffer<decimal128> %s; exponent is too large for decimal128 storage", input.c_str(), context);
                return -1;
            }
            ++pos;
        }
        if (exponent_negative) {
            exponent = -exponent;
        }
    }

    if (pos != end) {
        xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> %s; "
            "unexpected character '%c'", input.c_str(), context, input[pos]);
        return -1;
    }

    int64_t scale = fractional_digits - exponent;
    if (scale < 0) {
        digits.append(static_cast<size_t>(-scale), '0');
        scale = 0;
    }
    if (scale > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> %s; "
            "scale " QLLD " exceeds decimal128 maximum scale %d", input.c_str(), context, (int64)scale,
            QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
        return -1;
    }

    size_t first_non_zero = digits.find_first_not_of('0');
    size_t significant_digits = first_non_zero == std::string::npos ? 1 : digits.size() - first_non_zero;
    if (significant_digits > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> %s; "
            "precision " QLLD " exceeds decimal128 maximum precision %d", input.c_str(), context,
            (int64)significant_digits, QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
        return -1;
    }

    __int128 unscaled = 0;
    for (char c : digits) {
        unscaled = (unscaled * 10) + (c - '0');
    }
    if (negative) {
        unscaled = -unscaled;
    }

    out.unscaled = unscaled;
    out.scale = static_cast<int32_t>(scale);
    out.precision = static_cast<int32_t>(significant_digits);
    return 0;
}

/** @param precision the precision of the decimal value
    @param scale the scale of the decimal value, or -1 if the scale is inferred from the value
*/
static int qore_buffer_parse_decimal_value(QoreValue value, qore_buffer_decimal_parse_result_t& out,
        const char* context, ExceptionSink* xsink, int32_t precision = QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION,
        int32_t scale = -1) {
    std::string str;
    if (qore_buffer_decimal_value_string(value, str, context, xsink, precision, scale)) {
        return -1;
    }
    return qore_buffer_parse_decimal_string(str, out, context, xsink);
}

static int qore_buffer_decimal_rescale(qore_buffer_decimal_parse_result_t& value, int32_t target_precision,
        int32_t target_scale, const char* context, ExceptionSink* xsink) {
    assert(target_precision > 0 && target_precision <= QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
    assert(target_scale >= 0 && target_scale <= QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
    if (value.scale < target_scale) {
        int32_t diff = target_scale - value.scale;
        __int128 multiplier = qore_buffer_decimal_pow10(diff);
        __int128 limit = qore_buffer_decimal_pow10(target_precision) - 1;
        if (qore_buffer_decimal_abs(value.unscaled) > (limit / multiplier)) {
            xsink->raiseException("BUFFER-RANGE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> "
                "%s; scaled precision exceeds %d digits",
                qore_buffer_decimal_to_string(value.unscaled, value.scale).c_str(), context, target_precision);
            return -1;
        }
        value.unscaled *= multiplier;
        value.scale = target_scale;
    } else if (value.scale > target_scale) {
        int32_t diff = value.scale - target_scale;
        __int128 divisor = qore_buffer_decimal_pow10(diff);
        if (value.unscaled % divisor) {
            xsink->raiseException("BUFFER-RANGE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> "
                "%s with scale %d without losing precision",
                qore_buffer_decimal_to_string(value.unscaled, value.scale).c_str(), context, target_scale);
            return -1;
        }
        value.unscaled /= divisor;
        value.scale = target_scale;
    }

    value.precision = qore_buffer_decimal_precision(value.unscaled);
    if (!qore_buffer_decimal_fits_precision(value.unscaled, target_precision)) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "cannot assign decimal value '%s' to buffer<decimal128> %s; "
            "precision exceeds %d digits", qore_buffer_decimal_to_string(value.unscaled, value.scale).c_str(),
            context, target_precision);
        return -1;
    }
    return 0;
}

static int qore_buffer_decimal_checked_add(__int128& target, __int128 value, int32_t precision,
        const char* context, ExceptionSink* xsink) {
    __int128 limit = qore_buffer_decimal_pow10(precision) - 1;
    if ((value > 0 && target > limit - value) || (value < 0 && target < -limit - value)) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<decimal128>.%s() result exceeds precision %d",
            context, precision);
        return -1;
    }
    target += value;
    return 0;
}

static int qore_buffer_decimal_validate_metadata(int32_t& precision, int32_t& scale, ExceptionSink* xsink) {
    if (precision <= 0) {
        precision = QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION;
    }
    if (scale < 0) {
        scale = QORE_BUFFER_DECIMAL128_DEFAULT_SCALE;
    }
    if (precision > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION) {
        if (xsink) {
            xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<decimal128> precision %d exceeds maximum "
                "precision %d", precision, QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
        }
        return -1;
    }
    if (scale > precision) {
        if (xsink) {
            xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<decimal128> scale %d exceeds precision %d",
                scale, precision);
        }
        return -1;
    }
    return 0;
}

static int64 qore_buffer_count_nulls_bitmap(const uint8_t* validity, size_t offset, size_t length,
        ExceptionSink* xsink) {
    if (!validity || !length) {
        return 0;
    }
    int64 rv = 0;
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "counting external buffer nulls")) {
            return -1;
        }
        size_t physical = offset + i;
        if (!(validity[physical / 8] & (uint8_t(1) << (physical % 8)))) {
            ++rv;
        }
    }
    return rv;
}

static void* qore_buffer_aligned_alloc(size_t size) {
    if (!size) {
        return nullptr;
    }
#ifdef _Q_WINDOWS
    void* ptr = _aligned_malloc(size, QORE_BUFFER_ALIGNMENT);
    if (!ptr) {
        throw std::bad_alloc();
    }
    return ptr;
#else
    void* ptr = nullptr;
    int rc = posix_memalign(&ptr, QORE_BUFFER_ALIGNMENT, size);
    if (rc || !ptr) {
        throw std::bad_alloc();
    }
    return ptr;
#endif
}

static void qore_buffer_aligned_free(void* ptr) {
#ifdef _Q_WINDOWS
    _aligned_free(ptr);
#else
    free(ptr);
#endif
}

namespace {
//! the header in front of the storage of a buffer: what the storage is charged to
/** It is a part of the allocation, so that the layout of the public class does not change (a binary module allocates
    the class inline); it takes the space of one alignment unit, so that the elements stay aligned
*/
struct alignas(QORE_BUFFER_ALIGNMENT) QoreBufferStorageHeader {
    QoreSandboxChargeRecord sb;
};
static_assert(sizeof(QoreBufferStorageHeader) == QORE_BUFFER_ALIGNMENT, "the header keeps the alignment");
}

//! Returns the memory that is allocated and charged for storage of the given size: with the header
static size_t qore_buffer_storage_bytes(size_t size) {
    return size ? qore_sb_add(size, sizeof(QoreBufferStorageHeader)) : 0;
}

//! Returns the header of storage
static QoreBufferStorageHeader* qore_buffer_storage_header(uint8_t* ptr) {
    return reinterpret_cast<QoreBufferStorageHeader*>(ptr) - 1;
}

//! Allocates storage for a buffer, which is charged to the sandbox call of the current thread
static uint8_t* qore_buffer_storage_alloc(size_t size) {
    if (!size) {
        return nullptr;
    }
    // no object can be larger than the range of ptrdiff_t
    if (size > static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max()) - sizeof(QoreBufferStorageHeader)) {
        throw std::bad_alloc();
    }
    void* p = qore_buffer_aligned_alloc(sizeof(QoreBufferStorageHeader) + size);
    QoreBufferStorageHeader* h = new (p) QoreBufferStorageHeader;
    h->sb.sync(qore_buffer_storage_bytes(size));
    return reinterpret_cast<uint8_t*>(h + 1);
}

//! Frees the storage of a buffer and releases its charge, on any thread
static void qore_buffer_storage_free(uint8_t* ptr) {
    if (!ptr) {
        return;
    }
    QoreBufferStorageHeader* h = qore_buffer_storage_header(ptr);
    h->sb.release();
    qore_buffer_aligned_free(h);
}

//! New storage takes the place of old storage, which is freed next
/** The charge stays with the call that made the buffer, whoever changes it, as with a string or a list; storage without
    a charge that is replaced in a call is charged to that call
*/
static void qore_buffer_storage_keep_charge(uint8_t* ptr, size_t size, uint8_t* old_ptr) {
    QoreSandboxChargeRecord& sb = qore_buffer_storage_header(ptr)->sb;
    sb.swap(qore_buffer_storage_header(old_ptr)->sb);
    sb.sync(qore_buffer_storage_bytes(size));
}

//! Returns true if the current thread's sandbox call can allocate the given number of bytes within its memory limit
static bool qore_buffer_allowed(size_t bytes) {
    const QoreSandboxMemTls& t = qore_sb_mem;
    return !t.charge || (bytes <= static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max())
        && static_cast<int64_t>(bytes) - t.balance <= t.charge->remaining());
}

QoreBufferNode::AlignedByteBuffer::AlignedByteBuffer(const AlignedByteBuffer& old) {
    qore_aligned_byte_buffer_ops(this).resize(old.len);
    if (len) {
        memcpy(ptr, old.ptr, len);
    }
}

QoreBufferNode::AlignedByteBuffer& QoreBufferNode::AlignedByteBuffer::operator=(const AlignedByteBuffer& old) {
    if (this == &old) {
        return *this;
    }
    qore_aligned_byte_buffer_ops(this).resize(old.len);
    if (len) {
        memcpy(ptr, old.ptr, len);
    }
    return *this;
}

QoreBufferNode::AlignedByteBuffer::~AlignedByteBuffer() {
    qore_aligned_byte_buffer_ops(this).clear();
}

void qore_aligned_byte_buffer_ops::resizeImpl(QoreBufferNode::AlignedByteBuffer* b, size_t n_size, bool clear_data) {
    uint8_t*& ptr = b->ptr;
    size_t& len = b->len;
    if (n_size == len) {
        if (clear_data && ptr) {
            memset(ptr, 0, len);
        }
        return;
    }

    uint8_t* old_ptr = ptr;
    size_t old_len = len;
    ptr = qore_buffer_storage_alloc(n_size);
    len = n_size;
    if (ptr) {
        if (clear_data) {
            memset(ptr, 0, len);
        } else if (old_ptr) {
            size_t copy_len = old_len < len ? old_len : len;
            memcpy(ptr, old_ptr, copy_len);
            if (copy_len < len) {
                memset(ptr + copy_len, 0, len - copy_len);
            }
        } else {
            memset(ptr, 0, len);
        }
        if (old_ptr) {
            qore_buffer_storage_keep_charge(ptr, len, old_ptr);
        }
    }
    qore_buffer_storage_free(old_ptr);
}

void qore_aligned_byte_buffer_ops::replaceImpl(QoreBufferNode::AlignedByteBuffer* b,
        QoreBufferNode::AlignedByteBuffer& other) {
    if (b->ptr && other.ptr) {
        qore_buffer_storage_keep_charge(other.ptr, other.len, b->ptr);
    }
    std::swap(b->ptr, other.ptr);
    std::swap(b->len, other.len);
}

void qore_aligned_byte_buffer_ops::clearImpl(QoreBufferNode::AlignedByteBuffer* b) {
    uint8_t*& ptr = b->ptr;
    size_t& len = b->len;
    if (ptr) {
        qore_buffer_storage_free(ptr);
        ptr = nullptr;
    }
    len = 0;
}

const char* qore_buffer_device_kind_name(QoreBufferDeviceKind kind) {
    switch (kind) {
        case QoreBufferDeviceKind::Unknown:
            return "unknown";
        case QoreBufferDeviceKind::Cuda:
            return "cuda";
        case QoreBufferDeviceKind::Rocm:
            return "rocm";
        case QoreBufferDeviceKind::OpenCL:
            return "opencl";
        case QoreBufferDeviceKind::Vulkan:
            return "vulkan";
        case QoreBufferDeviceKind::OneAPI:
            return "oneapi";
        case QoreBufferDeviceKind::Metal:
            return "metal";
        case QoreBufferDeviceKind::Java:
            return "java";
        case QoreBufferDeviceKind::Other:
            return "other";
    }
    return "unknown";
}

const char* qore_buffer_element_type_name(QoreBufferElementType element_type) {
    switch (element_type) {
        case QoreBufferElementType::Int8:
            return "int8";
        case QoreBufferElementType::Int16:
            return "int16";
        case QoreBufferElementType::Int32:
            return "int32";
        case QoreBufferElementType::Int64:
            return "int64";
        case QoreBufferElementType::Float32:
            return "float32";
        case QoreBufferElementType::Float64:
            return "float64";
        case QoreBufferElementType::Bool:
            return "bool";
        case QoreBufferElementType::String:
            return "string";
        case QoreBufferElementType::Decimal128:
            return "decimal128";
        default:
            return "invalid";
    }
}

bool qore_buffer_element_type_from_name(const char* name, QoreBufferElementType& element_type) {
    if (!strcmp(name, "int8")) {
        element_type = QoreBufferElementType::Int8;
    } else if (!strcmp(name, "int16")) {
        element_type = QoreBufferElementType::Int16;
    } else if (!strcmp(name, "int32")) {
        element_type = QoreBufferElementType::Int32;
    } else if (!strcmp(name, "int64")) {
        element_type = QoreBufferElementType::Int64;
    } else if (!strcmp(name, "float32")) {
        element_type = QoreBufferElementType::Float32;
    } else if (!strcmp(name, "float64")) {
        element_type = QoreBufferElementType::Float64;
    } else if (!strcmp(name, "bool")) {
        element_type = QoreBufferElementType::Bool;
    } else if (!strcmp(name, "string")) {
        element_type = QoreBufferElementType::String;
    } else if (!strcmp(name, "decimal128")) {
        element_type = QoreBufferElementType::Decimal128;
    } else {
        element_type = QoreBufferElementType::Invalid;
        return false;
    }
    return true;
}

const QoreTypeInfo* qore_buffer_element_scalar_type_info(QoreBufferElementType element_type, bool nullable) {
    const QoreTypeInfo* rv = nullptr;
    switch (element_type) {
        case QoreBufferElementType::Int8:
        case QoreBufferElementType::Int16:
        case QoreBufferElementType::Int32:
        case QoreBufferElementType::Int64:
            rv = nullable ? bigIntOrNothingTypeInfo : bigIntTypeInfo;
            break;
        case QoreBufferElementType::Float32:
        case QoreBufferElementType::Float64:
            rv = nullable ? floatOrNothingTypeInfo : floatTypeInfo;
            break;
        case QoreBufferElementType::Bool:
            rv = nullable ? boolOrNothingTypeInfo : boolTypeInfo;
            break;
        case QoreBufferElementType::String:
            rv = nullable ? stringOrNothingTypeInfo : stringTypeInfo;
            break;
        case QoreBufferElementType::Decimal128:
            rv = nullable ? numberOrNothingTypeInfo : numberTypeInfo;
            break;
        default:
            rv = nullable ? anyTypeInfo : autoTypeInfo;
            break;
    }
    return rv;
}

size_t qore_buffer_element_storage_size(QoreBufferElementType element_type) {
    switch (element_type) {
        case QoreBufferElementType::Int8:
            return sizeof(int8_t);
        case QoreBufferElementType::Int16:
            return sizeof(int16_t);
        case QoreBufferElementType::Int32:
        case QoreBufferElementType::Float32:
            return sizeof(int32_t);
        case QoreBufferElementType::Int64:
        case QoreBufferElementType::Float64:
            return sizeof(int64_t);
        case QoreBufferElementType::Bool:
            return 0;
        case QoreBufferElementType::String:
            return 0;
        case QoreBufferElementType::Decimal128:
            return sizeof(QoreBufferDecimal128);
        default:
            return 0;
    }
}

bool qore_buffer_element_type_is_integer(QoreBufferElementType element_type) {
    return element_type == QoreBufferElementType::Int8
        || element_type == QoreBufferElementType::Int16
        || element_type == QoreBufferElementType::Int32
        || element_type == QoreBufferElementType::Int64;
}

bool qore_buffer_element_type_is_float(QoreBufferElementType element_type) {
    return element_type == QoreBufferElementType::Float32 || element_type == QoreBufferElementType::Float64;
}

bool qore_buffer_element_type_is_decimal(QoreBufferElementType element_type) {
    return element_type == QoreBufferElementType::Decimal128;
}

static bool qore_buffer_element_type_is_numeric(QoreBufferElementType element_type) {
    return qore_buffer_element_type_is_integer(element_type) || qore_buffer_element_type_is_float(element_type)
        || qore_buffer_element_type_is_decimal(element_type);
}

static bool qore_buffer_op_is_comparison(QoreBufferBinaryOperation op) {
    switch (op) {
        case QoreBufferBinaryOperation::Equal:
        case QoreBufferBinaryOperation::NotEqual:
        case QoreBufferBinaryOperation::LessThan:
        case QoreBufferBinaryOperation::LessThanOrEqual:
        case QoreBufferBinaryOperation::GreaterThan:
        case QoreBufferBinaryOperation::GreaterThanOrEqual:
            return true;
        default:
            return false;
    }
}

static const char* qore_buffer_op_symbol(QoreBufferBinaryOperation op) {
    switch (op) {
        case QoreBufferBinaryOperation::Add:
            return "+";
        case QoreBufferBinaryOperation::Subtract:
            return "-";
        case QoreBufferBinaryOperation::Multiply:
            return "*";
        case QoreBufferBinaryOperation::Divide:
            return "/";
        case QoreBufferBinaryOperation::Equal:
            return "==";
        case QoreBufferBinaryOperation::NotEqual:
            return "!=";
        case QoreBufferBinaryOperation::LessThan:
            return "<";
        case QoreBufferBinaryOperation::LessThanOrEqual:
            return "<=";
        case QoreBufferBinaryOperation::GreaterThan:
            return ">";
        case QoreBufferBinaryOperation::GreaterThanOrEqual:
            return ">=";
        default:
            return "?";
    }
}

bool qore_buffer_binary_op_applies(const QoreValue& left, const QoreValue& right) {
    return left.getType() == NT_BUFFER || right.getType() == NT_BUFFER;
}

struct qore_buffer_parse_operand_t {
    bool is_buffer = false;
    bool has_specific_buffer_type = false;
    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    bool nullable_elements = false;
    bool may_be_nothing = false;
    bool may_be_null = false;
    bool can_be_int = false;
    bool can_be_float = false;
    bool can_be_number = false;
    bool can_be_bool = false;
    bool can_be_string = false;
    bool known = false;
};

static qore_buffer_parse_operand_t qore_buffer_parse_operand(const QoreTypeInfo* typeInfo) {
    qore_buffer_parse_operand_t rv;
    if (!typeInfo) {
        return rv;
    }
    rv.known = QoreTypeInfo::hasType(typeInfo);
    rv.may_be_nothing = QoreTypeInfo::parseReturns(typeInfo, NT_NOTHING) != QTI_NOT_EQUAL;
    rv.may_be_null = QoreTypeInfo::parseReturns(typeInfo, NT_NULL) != QTI_NOT_EQUAL;

    const QoreTypeInfo* buffer_type = QoreTypeInfo::getReturnComplexBufferOrNothing(typeInfo);
    if (buffer_type) {
        rv.is_buffer = true;
        if (const QoreComplexBufferTypeInfo* bti = QoreTypeInfo::getComplexBufferType(buffer_type)) {
            rv.has_specific_buffer_type = true;
            rv.element_type = bti->getBufferElementType();
            rv.nullable_elements = bti->hasNullableElements();
        }
        return rv;
    }

    if (QoreTypeInfo::isType(typeInfo, NT_BUFFER)) {
        rv.is_buffer = true;
        return rv;
    }

    rv.can_be_int = QoreTypeInfo::parseReturns(typeInfo, NT_INT) != QTI_NOT_EQUAL;
    rv.can_be_float = QoreTypeInfo::parseReturns(typeInfo, NT_FLOAT) != QTI_NOT_EQUAL;
    rv.can_be_number = QoreTypeInfo::parseReturns(typeInfo, NT_NUMBER) != QTI_NOT_EQUAL;
    rv.can_be_bool = QoreTypeInfo::parseReturns(typeInfo, NT_BOOLEAN) != QTI_NOT_EQUAL;
    rv.can_be_string = QoreTypeInfo::parseReturns(typeInfo, NT_STRING) != QTI_NOT_EQUAL;
    return rv;
}

static bool qore_buffer_parse_operand_is_numeric_scalar(const qore_buffer_parse_operand_t& operand) {
    return !operand.is_buffer && (operand.can_be_int || operand.can_be_float || operand.can_be_number);
}

static bool qore_buffer_parse_operand_is_bool_scalar(const qore_buffer_parse_operand_t& operand) {
    return !operand.is_buffer && operand.can_be_bool && !operand.can_be_int && !operand.can_be_float
        && !operand.can_be_number;
}

static bool qore_buffer_parse_operand_is_string_scalar(const qore_buffer_parse_operand_t& operand) {
    return !operand.is_buffer && operand.can_be_string && !operand.can_be_int && !operand.can_be_float
        && !operand.can_be_number && !operand.can_be_bool;
}

static bool qore_buffer_parse_operand_is_null_scalar(const qore_buffer_parse_operand_t& operand) {
    return !operand.is_buffer && !operand.can_be_int && !operand.can_be_float && !operand.can_be_bool
        && !operand.can_be_number && !operand.can_be_string && (operand.may_be_nothing || operand.may_be_null);
}

static bool qore_buffer_parse_operand_is_supported_for_comparison(const qore_buffer_parse_operand_t& buffer_operand,
        const qore_buffer_parse_operand_t& other_operand) {
    assert(buffer_operand.is_buffer);
    if (!buffer_operand.has_specific_buffer_type) {
        return true;
    }
    if (qore_buffer_parse_operand_is_null_scalar(other_operand)) {
        return true;
    }
    if (qore_buffer_element_type_is_numeric(buffer_operand.element_type)) {
        return other_operand.is_buffer
            ? (!other_operand.has_specific_buffer_type
                || qore_buffer_element_type_is_numeric(other_operand.element_type))
            : qore_buffer_parse_operand_is_numeric_scalar(other_operand);
    }
    if (buffer_operand.element_type == QoreBufferElementType::Bool) {
        return other_operand.is_buffer
            ? (!other_operand.has_specific_buffer_type
                || other_operand.element_type == QoreBufferElementType::Bool)
            : qore_buffer_parse_operand_is_bool_scalar(other_operand);
    }
    if (buffer_operand.element_type == QoreBufferElementType::String) {
        return other_operand.is_buffer
            ? (!other_operand.has_specific_buffer_type
                || other_operand.element_type == QoreBufferElementType::String)
            : qore_buffer_parse_operand_is_string_scalar(other_operand);
    }
    return false;
}

static bool qore_buffer_parse_operand_is_supported_for_arithmetic(const qore_buffer_parse_operand_t& buffer_operand,
        const qore_buffer_parse_operand_t& other_operand) {
    assert(buffer_operand.is_buffer);
    if (!buffer_operand.has_specific_buffer_type) {
        return true;
    }
    if (!qore_buffer_element_type_is_numeric(buffer_operand.element_type)) {
        return false;
    }
    if (qore_buffer_parse_operand_is_null_scalar(other_operand)) {
        return true;
    }
    return other_operand.is_buffer
        ? (!other_operand.has_specific_buffer_type || qore_buffer_element_type_is_numeric(other_operand.element_type))
        : qore_buffer_parse_operand_is_numeric_scalar(other_operand);
}

const QoreTypeInfo* qore_buffer_binary_op_type(const QoreTypeInfo* leftTypeInfo, const QoreTypeInfo* rightTypeInfo,
        QoreBufferBinaryOperation op) {
    qore_buffer_parse_operand_t left = qore_buffer_parse_operand(leftTypeInfo);
    qore_buffer_parse_operand_t right = qore_buffer_parse_operand(rightTypeInfo);

    if (!left.is_buffer && !right.is_buffer) {
        return nullptr;
    }

    const qore_buffer_parse_operand_t& buffer_operand = left.is_buffer ? left : right;
    const qore_buffer_parse_operand_t& other_operand = left.is_buffer ? right : left;
    bool comparison = qore_buffer_op_is_comparison(op);
    bool supported = comparison
        ? qore_buffer_parse_operand_is_supported_for_comparison(buffer_operand, other_operand)
        : qore_buffer_parse_operand_is_supported_for_arithmetic(buffer_operand, other_operand);
    if (!supported) {
        return nothingTypeInfo;
    }

    if (comparison) {
        bool nullable = (left.is_buffer && left.nullable_elements) || (right.is_buffer && right.nullable_elements)
            || left.may_be_nothing || right.may_be_nothing || left.may_be_null || right.may_be_null;
        return qore_get_complex_buffer_type(QoreBufferElementType::Bool, nullable);
    }

    if (!buffer_operand.has_specific_buffer_type || (other_operand.is_buffer && !other_operand.has_specific_buffer_type)) {
        return bufferTypeInfo;
    }

    bool nullable = (left.is_buffer && left.nullable_elements) || (right.is_buffer && right.nullable_elements)
        || left.may_be_nothing || right.may_be_nothing || left.may_be_null || right.may_be_null;
    bool floating = qore_buffer_element_type_is_float(buffer_operand.element_type)
        || (other_operand.is_buffer
            ? qore_buffer_element_type_is_float(other_operand.element_type)
            : other_operand.can_be_float);
    if (floating) {
        return qore_get_complex_buffer_type(QoreBufferElementType::Float64, nullable);
    }
    bool decimal = qore_buffer_element_type_is_decimal(buffer_operand.element_type)
        || (other_operand.is_buffer
            ? qore_buffer_element_type_is_decimal(other_operand.element_type)
            : other_operand.can_be_number);
    return qore_get_complex_buffer_type(decimal ? QoreBufferElementType::Decimal128 : QoreBufferElementType::Int64,
        nullable);
}

struct qore_buffer_runtime_operand_t {
    const QoreBufferNode* buffer = nullptr;
    QoreValue scalar;
};

static QoreBufferElementType qore_buffer_runtime_operand_element_type(const qore_buffer_runtime_operand_t& operand) {
    if (operand.buffer) {
        return operand.buffer->getElementType();
    }
    switch (operand.scalar.getType()) {
        case NT_INT:
            return QoreBufferElementType::Int64;
        case NT_FLOAT:
            return QoreBufferElementType::Float64;
        case NT_NUMBER:
            return QoreBufferElementType::Decimal128;
        case NT_BOOLEAN:
            return QoreBufferElementType::Bool;
        case NT_STRING:
            return QoreBufferElementType::String;
        default:
            return QoreBufferElementType::Invalid;
    }
}

static bool qore_buffer_runtime_operand_is_null_scalar(const qore_buffer_runtime_operand_t& operand) {
    return !operand.buffer && (operand.scalar.isNothing() || operand.scalar.getType() == NT_NULL);
}

static bool qore_buffer_runtime_operand_nullable(const qore_buffer_runtime_operand_t& operand) {
    return operand.buffer ? operand.buffer->hasNullableElements() : qore_buffer_runtime_operand_is_null_scalar(operand);
}

static QoreValue qore_buffer_runtime_operand_value(const qore_buffer_runtime_operand_t& operand, size_t index,
        bool& is_null) {
    if (operand.buffer) {
        is_null = operand.buffer->isElementNull(index);
        return is_null ? QoreValue() : operand.buffer->getReferencedEntry(index);
    }
    is_null = qore_buffer_runtime_operand_is_null_scalar(operand);
    return is_null ? QoreValue() : operand.scalar;
}

static bool qore_buffer_runtime_operand_is_numeric(const qore_buffer_runtime_operand_t& operand) {
    QoreBufferElementType element_type = qore_buffer_runtime_operand_element_type(operand);
    return qore_buffer_element_type_is_numeric(element_type);
}

static bool qore_buffer_runtime_operand_is_bool(const qore_buffer_runtime_operand_t& operand) {
    return qore_buffer_runtime_operand_element_type(operand) == QoreBufferElementType::Bool;
}

static bool qore_buffer_runtime_operand_is_string(const qore_buffer_runtime_operand_t& operand) {
    return qore_buffer_runtime_operand_element_type(operand) == QoreBufferElementType::String;
}

static int qore_buffer_validate_runtime_operands(const qore_buffer_runtime_operand_t& left,
        const qore_buffer_runtime_operand_t& right, QoreBufferBinaryOperation op, ExceptionSink* xsink) {
    assert(left.buffer || right.buffer);

    if (left.buffer && right.buffer && left.buffer->size() != right.buffer->size()) {
        xsink->raiseException("BUFFER-SIZE-ERROR", "cannot apply '%s' to buffer<%s> with length " QLLD
            " and buffer<%s> with length " QLLD "; buffer operands must have the same length",
            qore_buffer_op_symbol(op), qore_buffer_element_type_name(left.buffer->getElementType()),
            (int64)(left.buffer->size()), qore_buffer_element_type_name(right.buffer->getElementType()), (int64)(right.buffer->size()));
        return -1;
    }

    bool comparison = qore_buffer_op_is_comparison(op);
    bool left_null_scalar = qore_buffer_runtime_operand_is_null_scalar(left);
    bool right_null_scalar = qore_buffer_runtime_operand_is_null_scalar(right);
    if (comparison) {
        if (left_null_scalar || right_null_scalar) {
            const qore_buffer_runtime_operand_t& other = left_null_scalar ? right : left;
            if (qore_buffer_runtime_operand_is_numeric(other) || qore_buffer_runtime_operand_is_bool(other)
                    || qore_buffer_runtime_operand_is_string(other)) {
                return 0;
            }
        }
        bool numeric = qore_buffer_runtime_operand_is_numeric(left) && qore_buffer_runtime_operand_is_numeric(right);
        bool boolean = qore_buffer_runtime_operand_is_bool(left) && qore_buffer_runtime_operand_is_bool(right);
        bool string = qore_buffer_runtime_operand_is_string(left) && qore_buffer_runtime_operand_is_string(right);
        if (numeric || boolean || string) {
            return 0;
        }
        xsink->raiseException("BUFFER-OPERATION-ERROR", "cannot apply '%s' to %s and %s; buffer comparisons "
            "support numeric buffers with int/float operands, bool buffers with bool operands, or string buffers "
            "with string operands",
            qore_buffer_op_symbol(op), left.buffer ? QoreTypeInfo::getName(left.buffer->getTypeInfo())
                : left.scalar.getFullTypeName(),
            right.buffer ? QoreTypeInfo::getName(right.buffer->getTypeInfo()) : right.scalar.getFullTypeName());
        return -1;
    }

    if (left_null_scalar || right_null_scalar) {
        const qore_buffer_runtime_operand_t& other = left_null_scalar ? right : left;
        if (qore_buffer_runtime_operand_is_numeric(other)) {
            return 0;
        }
    }

    if (qore_buffer_runtime_operand_is_numeric(left) && qore_buffer_runtime_operand_is_numeric(right)) {
        return 0;
    }

    xsink->raiseException("BUFFER-OPERATION-ERROR", "cannot apply '%s' to %s and %s; buffer arithmetic supports "
        "int/float buffers with int/float operands",
        qore_buffer_op_symbol(op), left.buffer ? QoreTypeInfo::getName(left.buffer->getTypeInfo())
            : left.scalar.getFullTypeName(),
        right.buffer ? QoreTypeInfo::getName(right.buffer->getTypeInfo()) : right.scalar.getFullTypeName());
    return -1;
}

static QoreBufferElementType qore_buffer_arithmetic_result_element_type(const qore_buffer_runtime_operand_t& left,
        const qore_buffer_runtime_operand_t& right) {
    QoreBufferElementType left_type = qore_buffer_runtime_operand_element_type(left);
    QoreBufferElementType right_type = qore_buffer_runtime_operand_element_type(right);
    if (qore_buffer_element_type_is_float(left_type) || qore_buffer_element_type_is_float(right_type)) {
        return QoreBufferElementType::Float64;
    }
    if (qore_buffer_element_type_is_decimal(left_type) || qore_buffer_element_type_is_decimal(right_type)) {
        return QoreBufferElementType::Decimal128;
    }
    return QoreBufferElementType::Int64;
}

static QoreValue qore_buffer_compute_arithmetic_value(QoreValue left, QoreValue right,
        QoreBufferBinaryOperation op, QoreBufferElementType result_element_type, ExceptionSink* xsink) {
    if (result_element_type == QoreBufferElementType::Decimal128) {
        QoreNumberNodeHelper l(left);
        QoreNumberNodeHelper r(right);
        switch (op) {
            case QoreBufferBinaryOperation::Add:
                return (*l)->doPlus(**r);
            case QoreBufferBinaryOperation::Subtract:
                return (*l)->doMinus(**r);
            case QoreBufferBinaryOperation::Multiply:
                return (*l)->doMultiply(**r);
            case QoreBufferBinaryOperation::Divide:
                return (*l)->doDivideBy(**r, xsink);
            default:
                assert(false);
                return QoreValue();
        }
    }

    if (result_element_type == QoreBufferElementType::Float64) {
        double l = left.getAsFloat();
        double r = right.getAsFloat();
        switch (op) {
            case QoreBufferBinaryOperation::Add:
                return l + r;
            case QoreBufferBinaryOperation::Subtract:
                return l - r;
            case QoreBufferBinaryOperation::Multiply:
                return l * r;
            case QoreBufferBinaryOperation::Divide:
                if (!r) {
                    xsink->raiseException("DIVISION-BY-ZERO", "division by zero found in buffer floating-point "
                        "expression");
                    return QoreValue();
                }
                return l / r;
            default:
                assert(false);
                return QoreValue();
        }
    }

    int64 l = left.getAsBigInt();
    int64 r = right.getAsBigInt();
    switch (op) {
        case QoreBufferBinaryOperation::Add:
            return qore_int_add(l, r);
        case QoreBufferBinaryOperation::Subtract:
            return qore_int_sub(l, r);
        case QoreBufferBinaryOperation::Multiply:
            return qore_int_mul(l, r);
        case QoreBufferBinaryOperation::Divide:
            if (!r) {
                xsink->raiseException("DIVISION-BY-ZERO", "division by zero found in buffer integer expression");
                return QoreValue();
            }
            return qore_int_div(l, r);
        default:
            assert(false);
            return QoreValue();
    }
}

static bool qore_buffer_compute_comparison_value(QoreValue left, QoreValue right, QoreBufferBinaryOperation op) {
    if (left.getType() == NT_BOOLEAN && right.getType() == NT_BOOLEAN) {
        bool l = left.getAsBool();
        bool r = right.getAsBool();
        switch (op) {
            case QoreBufferBinaryOperation::Equal:
                return l == r;
            case QoreBufferBinaryOperation::NotEqual:
                return l != r;
            case QoreBufferBinaryOperation::LessThan:
                return !l && r;
            case QoreBufferBinaryOperation::LessThanOrEqual:
                return !l || r;
            case QoreBufferBinaryOperation::GreaterThan:
                return l && !r;
            case QoreBufferBinaryOperation::GreaterThanOrEqual:
                return l || !r;
            default:
                assert(false);
                return false;
        }
    }

    if (left.getType() == NT_NUMBER || right.getType() == NT_NUMBER) {
        QoreNumberNodeHelper l(left);
        QoreNumberNodeHelper r(right);
        switch (op) {
            case QoreBufferBinaryOperation::Equal:
                return (*l)->equals(**r);
            case QoreBufferBinaryOperation::NotEqual:
                return !(*l)->equals(**r);
            case QoreBufferBinaryOperation::LessThan:
                return (*l)->lessThan(**r);
            case QoreBufferBinaryOperation::LessThanOrEqual:
                return (*l)->lessThanOrEqual(**r);
            case QoreBufferBinaryOperation::GreaterThan:
                return (*l)->greaterThan(**r);
            case QoreBufferBinaryOperation::GreaterThanOrEqual:
                return (*l)->greaterThanOrEqual(**r);
            default:
                assert(false);
                return false;
        }
    }

    if (left.getType() == NT_FLOAT || right.getType() == NT_FLOAT) {
        double l = left.getAsFloat();
        double r = right.getAsFloat();
        switch (op) {
            case QoreBufferBinaryOperation::Equal:
                return l == r;
            case QoreBufferBinaryOperation::NotEqual:
                return l != r;
            case QoreBufferBinaryOperation::LessThan:
                return l < r;
            case QoreBufferBinaryOperation::LessThanOrEqual:
                return l <= r;
            case QoreBufferBinaryOperation::GreaterThan:
                return l > r;
            case QoreBufferBinaryOperation::GreaterThanOrEqual:
                return l >= r;
            default:
                assert(false);
                return false;
        }
    }

    if (left.getType() == NT_STRING && right.getType() == NT_STRING) {
        QoreStringNodeValueHelper lstr(left);
        QoreStringNodeValueHelper rstr(right);
        int cmp = lstr->compare(*rstr);
        switch (op) {
            case QoreBufferBinaryOperation::Equal:
                return cmp == 0;
            case QoreBufferBinaryOperation::NotEqual:
                return cmp != 0;
            case QoreBufferBinaryOperation::LessThan:
                return cmp < 0;
            case QoreBufferBinaryOperation::LessThanOrEqual:
                return cmp <= 0;
            case QoreBufferBinaryOperation::GreaterThan:
                return cmp > 0;
            case QoreBufferBinaryOperation::GreaterThanOrEqual:
                return cmp >= 0;
            default:
                assert(false);
                return false;
        }
    }

    int64 l = left.getAsBigInt();
    int64 r = right.getAsBigInt();
    switch (op) {
        case QoreBufferBinaryOperation::Equal:
            return l == r;
        case QoreBufferBinaryOperation::NotEqual:
            return l != r;
        case QoreBufferBinaryOperation::LessThan:
            return l < r;
        case QoreBufferBinaryOperation::LessThanOrEqual:
            return l <= r;
        case QoreBufferBinaryOperation::GreaterThan:
            return l > r;
        case QoreBufferBinaryOperation::GreaterThanOrEqual:
            return l >= r;
        default:
            assert(false);
            return false;
    }
}

static int32_t qore_buffer_decimal_operand_scale(const qore_buffer_runtime_operand_t& operand, ExceptionSink* xsink) {
    if (operand.buffer) {
        return operand.buffer->getElementType() == QoreBufferElementType::Decimal128
            ? operand.buffer->getDecimalScale() : 0;
    }
    if (operand.scalar.getType() == NT_NUMBER) {
        qore_buffer_decimal_parse_result_t parsed;
        if (qore_buffer_parse_decimal_value(operand.scalar, parsed, "scalar operand", xsink)) {
            return -1;
        }
        return parsed.scale;
    }
    return 0;
}

static int32_t qore_buffer_decimal_result_scale(const qore_buffer_runtime_operand_t& left,
        const qore_buffer_runtime_operand_t& right, QoreBufferBinaryOperation op, ExceptionSink* xsink) {
    int32_t left_scale = qore_buffer_decimal_operand_scale(left, xsink);
    if (*xsink) {
        return -1;
    }
    int32_t right_scale = qore_buffer_decimal_operand_scale(right, xsink);
    if (*xsink) {
        return -1;
    }
    int32_t rv = 0;
    switch (op) {
        case QoreBufferBinaryOperation::Add:
        case QoreBufferBinaryOperation::Subtract:
            rv = std::max(left_scale, right_scale);
            break;
        case QoreBufferBinaryOperation::Multiply:
            rv = left_scale + right_scale;
            break;
        case QoreBufferBinaryOperation::Divide:
            rv = std::max<int32_t>(std::max(left_scale, right_scale), 10);
            break;
        default:
            rv = std::max(left_scale, right_scale);
            break;
    }
    if (rv > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<decimal128> operation '%s' requires scale %d, "
            "which exceeds maximum decimal128 scale %d", qore_buffer_op_symbol(op), rv,
            QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
        return -1;
    }
    return rv;
}

namespace {
// The input is either one decimal coefficient or a dense column. Read no payload at a null position.
struct DecimalBufferOperand {
    const QoreBufferNode* buffer = nullptr;
    int scale = 0;
    __int128 coefficient = 0;
    __int128 factor = 1;

    bool init(QoreValue value, ExceptionSink* xsink) {
        if (buffer) {
            if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
                scale = buffer->getDecimalScale();
            } else if (buffer->getElementType() != QoreBufferElementType::Int64) {
                return false;
            }
            return !buffer->ensureHostStorage(xsink);
        }
        if (value.getType() == NT_INT) {
            coefficient = value.getAsBigInt();
            return true;
        }
        if (value.getType() != NT_NUMBER) {
            return false;
        }
        const QoreNumberNode* n = value.get<const QoreNumberNode>();
        if (n->nan() || n->inf()) {
            return false;
        }
        QoreString text;
        if (n->toStringRoundTrip(text, true, xsink)) {
            return false;
        }
        // Check the scientific exponent before expanding any zeros in the decimal parser.
        const char* e = std::strchr(text.c_str(), 'e');
        if (!e) {
            return false;
        }
        long weight = std::strtol(e + 1, nullptr, 10);
        long digits = e - text.c_str() - (text.c_str()[0] == '-') - (std::strchr(text.c_str(), '.') != nullptr);
        if (digits > 38 || weight >= 38 || weight < digits - 39) {
            return false;
        }
        qore_buffer_decimal_parse_result_t parsed;
        if (qore_buffer_parse_decimal_string(text.c_str(), parsed, "scalar operand", xsink)) {
            return false;
        }
        scale = parsed.scale;
        coefficient = parsed.unscaled;
        return true;
    }

    bool nullAt(size_t i) const {
        return buffer && buffer->isElementNull(i);
    }

    bool read(size_t i, __int128& result) const {
        __int128 v = coefficient;
        if (buffer) {
            if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
                v = qore_buffer_decimal_storage_to_int128(qore_buffer_node_private::view(buffer).getDecimalStorage(i));
            } else {
                v = buffer->getReferencedEntry(i).getAsBigInt();
            }
        }
        return !__builtin_mul_overflow(v, factor, &result);
    }
};
}

QoreValue qore_try_decimal_float_op(QoreValue left, QoreValue right, char op, ExceptionSink* xsink) {
    if (op != '+' && op != '-' && op != '*' && op != '/' && op != '%') {
        return QoreValue();
    }
    qore_buffer_runtime_operand_t l{left.getType() == NT_BUFFER ? left.get<const QoreBufferNode>() : nullptr, left};
    qore_buffer_runtime_operand_t r{right.getType() == NT_BUFFER ? right.get<const QoreBufferNode>() : nullptr, right};
    auto lt = qore_buffer_runtime_operand_element_type(l);
    auto rt = qore_buffer_runtime_operand_element_type(r);
    bool lf = qore_buffer_element_type_is_float(lt);
    bool rf = qore_buffer_element_type_is_float(rt);
    if ((!lf && !rf) || (!lf && !qore_buffer_element_type_is_integer(lt))
            || (!rf && !qore_buffer_element_type_is_integer(rt))) {
        return QoreValue();
    }
    if (!l.buffer && !r.buffer) {
        return qore_decimal_float_op(left.getAsFloat(), right.getAsFloat(), op, xsink);
    }
    if (l.buffer && r.buffer && l.buffer->size() != r.buffer->size()) {
        xsink->raiseException("BUFFER-SIZE-ERROR", "float buffer operands must have the same length");
        return QoreValue();
    }
    if ((l.buffer && l.buffer->ensureHostStorage(xsink)) || (r.buffer && r.buffer->ensureHostStorage(xsink))) {
        return QoreValue();
    }
    size_t length = l.buffer ? l.buffer->size() : r.buffer->size();
    bool nullable = qore_buffer_runtime_operand_nullable(l) || qore_buffer_runtime_operand_nullable(r);
    ReferenceHolder<QoreBufferNode> out(new QoreBufferNode(QoreBufferElementType::Float64, nullable, length), xsink);
    qore_buffer_node_private dest(*out);
    auto data = static_cast<double*>((*out)->getRawData());
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "decimal float arithmetic")) {
            return QoreValue();
        }
        // Only primitive integer and float entries reach here.
        bool ln = false, rn = false;
        QoreValue a = qore_buffer_runtime_operand_value(l, i, ln);
        QoreValue b = qore_buffer_runtime_operand_value(r, i, rn);
        if (ln || rn) {
            dest.setValidityBit(i, false);
            continue;
        }
        data[i] = qore_decimal_float_op(a.getAsFloat(), b.getAsFloat(), op, xsink);
        if (*xsink) {
            return QoreValue();
        }
    }
    return out.release();
}

QoreValue qore_decimal_buffer_op(QoreValue lhs, QoreValue rhs, char op, ExceptionSink* xsink) {
    DecimalBufferOperand a{lhs.getType() == NT_BUFFER ? lhs.get<const QoreBufferNode>() : nullptr};
    DecimalBufferOperand b{rhs.getType() == NT_BUFFER ? rhs.get<const QoreBufferNode>() : nullptr};
    if (a.buffer && b.buffer && a.buffer->size() != b.buffer->size()) {
        xsink->raiseException("BUFFER-SIZE-ERROR", "decimal buffer operands must have the same length");
        return QoreValue();
    }
    if ((!a.buffer && !b.buffer) || (op != '+' && op != '-' && op != '*')
            || !a.init(lhs, xsink) || !b.init(rhs, xsink)) {
        return QoreValue();
    }
    int scale = op == '*' ? a.scale + b.scale : std::max(a.scale, b.scale);
    if (scale > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION) {
        return QoreValue();
    }
    if (op != '*') {
        a.factor = qore_buffer_decimal_pow10(scale - a.scale);
        b.factor = qore_buffer_decimal_pow10(scale - b.scale);
    }
    const size_t length = a.buffer ? a.buffer->size() : b.buffer->size();
    bool nullable = (a.buffer && a.buffer->hasNullableElements()) || (b.buffer && b.buffer->hasNullableElements());
    ReferenceHolder<QoreBufferNode> out(new QoreBufferNode(QoreBufferElementType::Decimal128, nullable,
        length, QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION, scale), xsink);
    qore_buffer_node_private dest(*out);
    const __int128 limit = qore_buffer_decimal_pow10(QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION);
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "decimal buffer arithmetic")) {
            return QoreValue();
        }
        if (a.nullAt(i) || b.nullAt(i)) {
            dest.setValidityBit(i, false);
            continue;
        }
        __int128 x, y, result;
        if (!a.read(i, x) || !b.read(i, y)) {
            return QoreValue();
        }
        bool overflow = op == '+' ? __builtin_add_overflow(x, y, &result)
            : op == '-' ? __builtin_sub_overflow(x, y, &result) : __builtin_mul_overflow(x, y, &result);
        if (overflow || result <= -limit || result >= limit) {
            return QoreValue();
        }
        dest.setDecimalStorage(i, qore_buffer_decimal_storage_from_int128(result));
    }
    return out.release();
}

QoreValue qore_buffer_binary_op(const QoreValue& left, const QoreValue& right, QoreBufferBinaryOperation op,
        ExceptionSink* xsink) {
    if (!qore_buffer_binary_op_applies(left, right)) {
        return QoreValue();
    }

    qore_buffer_runtime_operand_t l{left.getType() == NT_BUFFER ? left.get<const QoreBufferNode>() : nullptr, left};
    qore_buffer_runtime_operand_t r{right.getType() == NT_BUFFER ? right.get<const QoreBufferNode>() : nullptr, right};
    if (qore_buffer_validate_runtime_operands(l, r, op, xsink)) {
        return QoreValue();
    }
    if ((l.buffer && l.buffer->ensureHostStorage(xsink)) || (r.buffer && r.buffer->ensureHostStorage(xsink))) {
        return QoreValue();
    }

    bool comparison = qore_buffer_op_is_comparison(op);
    size_t length = l.buffer ? l.buffer->size() : r.buffer->size();
    bool nullable = qore_buffer_runtime_operand_nullable(l) || qore_buffer_runtime_operand_nullable(r);
    QoreBufferElementType result_element_type = comparison
        ? QoreBufferElementType::Bool
        : qore_buffer_arithmetic_result_element_type(l, r);

    int32_t result_decimal_scale = 0;
    if (result_element_type == QoreBufferElementType::Decimal128) {
        result_decimal_scale = qore_buffer_decimal_result_scale(l, r, op, xsink);
        if (*xsink) {
            return QoreValue();
        }
    }

    if (qore_buffer_node_private::checkSize(result_element_type, nullable, length, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<QoreBufferNode> rv(result_element_type == QoreBufferElementType::Decimal128
        ? new QoreBufferNode(result_element_type, nullable, length, QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION,
            result_decimal_scale)
        : new QoreBufferNode(result_element_type, nullable, length), xsink);
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "buffer elementwise operation")) {
            return QoreValue();
        }

        bool left_null = false;
        bool right_null = false;
        QoreValue lv = qore_buffer_runtime_operand_value(l, i, left_null);
        ValueOptionalRefHolder lv_holder(lv, l.buffer && !left_null, xsink);
        QoreValue rv_value = qore_buffer_runtime_operand_value(r, i, right_null);
        ValueOptionalRefHolder rv_value_holder(rv_value, r.buffer && !right_null, xsink);
        if (left_null || right_null) {
            if ((*rv)->setEntry(i, QoreValue(), xsink)) {
                return QoreValue();
            }
            continue;
        }

        QoreValue value = comparison
            ? QoreValue(qore_buffer_compute_comparison_value(*lv_holder, *rv_value_holder, op))
            : qore_buffer_compute_arithmetic_value(*lv_holder, *rv_value_holder, op, result_element_type, xsink);
        ValueHolder value_holder(value, xsink);
        if (*xsink || (*rv)->setEntry(i, *value_holder, xsink)) {
            return QoreValue();
        }
    }

    return rv.release();
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements)
        : AbstractQoreNode(NT_BUFFER, true, false), element_type(element_type),
        nullable_elements(nullable_elements) {
    assert(element_type != QoreBufferElementType::Invalid);
    qore_buffer_node_private(this).normalizeDecimalMetadata();
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements, size_t length)
        : QoreBufferNode(element_type, nullable_elements) {
    qore_buffer_node_private(this).resizeStorage(length);
    if (nullable_elements && length) {
        memset(validity_buffer.data(), 0xff, validity_buffer.size());
        null_count = 0;
    }
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements, size_t length,
        int32_t decimal_precision, int32_t decimal_scale) : QoreBufferNode(element_type, nullable_elements) {
    if (element_type == QoreBufferElementType::Decimal128) {
        this->decimal_precision = decimal_precision;
        this->decimal_scale = decimal_scale;
        qore_buffer_node_private(this).normalizeDecimalMetadata();
    }
    qore_buffer_node_private(this).resizeStorage(length);
    if (nullable_elements && length) {
        memset(validity_buffer.data(), 0xff, validity_buffer.size());
        null_count = 0;
    }
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements, const QoreListNode* list,
        ExceptionSink* xsink) : QoreBufferNode(element_type, nullable_elements, list, xsink,
        QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION, -1) {
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements, const QoreListNode* list,
        ExceptionSink* xsink, int32_t decimal_precision, int32_t decimal_scale)
        : QoreBufferNode(element_type, nullable_elements) {
    // the list is read more than once, and the conversion of an element can run other code (qore#9670)
    QoreWeakReadSnapshot<QoreListNode, qore_list_private> snapshot(list, xsink);
    list = *snapshot;
    if (element_type == QoreBufferElementType::Decimal128) {
        this->decimal_precision = decimal_precision;
        this->decimal_scale = decimal_scale;
        if (qore_buffer_decimal_validate_metadata(this->decimal_precision, this->decimal_scale,
                decimal_scale >= 0 ? xsink : nullptr)) {
            return;
        }
        if (decimal_scale < 0 && list) {
            int32_t inferred_scale = QORE_BUFFER_DECIMAL128_DEFAULT_SCALE;
            ConstListIterator i(list);
            while (i.next()) {
                if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink,
                        "buffer<decimal128> scale inference")) {
                    return;
                }
                QoreValue value = i.getValue();
                if (value.isNothing() || value.getType() == NT_NULL) {
                    continue;
                }
                qore_buffer_decimal_parse_result_t parsed;
                char context[64];
                snprintf(context, sizeof(context), "element %d", (int)i.index());
                if (qore_buffer_parse_decimal_value(value, parsed, context, xsink, this->decimal_precision)) {
                    return;
                }
                inferred_scale = std::max(inferred_scale, parsed.scale);
            }
            this->decimal_scale = inferred_scale;
            if (qore_buffer_decimal_validate_metadata(this->decimal_precision, this->decimal_scale, xsink)) {
                return;
            }
        } else {
            qore_buffer_node_private(this).normalizeDecimalMetadata();
        }
    }

    if (list && qore_buffer_node_private(this).checkCopySize(list->size(), xsink)) {
        return;
    }
    qore_buffer_node_private(this).resizeStorage(list ? list->size() : 0);
    if (!list) {
        return;
    }
    if (element_type == QoreBufferElementType::String) {
        qore_buffer_node_private(this).assignStringList(list, xsink);
        return;
    }

    ConstListIterator i(list);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "buffer construction")) {
            return;
        }
        if (setEntry(i.index(), i.getValue(), xsink)) {
            return;
        }
    }
}

namespace {

// the storage-sharing state of the buffers that a module holds or that QoreObjects own (qore#9576)
/** It lives here, outside of QoreBufferNode, so that the layout of the public class does not change (a binary module
    allocates the class inline): a buffer pays for it only once a holder, an owner, a write or a view of it is
    recorded, and the entry is removed when the buffer is destroyed.  All of it is guarded by buffer_track_mutex, which
    is taken after nothing and calls nothing that takes another lock but the reference count of a QoreObject.
*/
struct BufferTrack {
    //! the references of this node (a root or a view) that module holders declared
    int holders = 0;
    //! the active in-place writes into this root's storage
    int writes = 0;
    //! true once an owner registered on this root was seen shared (never reset)
    bool latched = false;
    //! the weak (tRef) QoreObject owners registered on this root
    std::vector<const QoreObject*> owners;
    //! the views of this root that were created while the root had an entry
    std::vector<const QoreBufferNode*> views;

    bool empty() const {
        return !holders && !writes && !latched && owners.empty() && views.empty();
    }
};

struct BufferTrackState {
    std::mutex mutex;
    // a child process created with fork() can take the lock (see QoreForkHandlers.h)
    QoreForkStdMutex fork_handler{mutex, QFLR_SIDE_TABLES, "buffer_tracks"};
    std::unordered_map<const QoreBufferNode*, BufferTrack> map;
};

// the number of entries: a node with no recorded state is never looked up (read without the lock, a hint only)
constinit std::atomic<size_t> buffer_track_count{0};

// never destroyed, so that a buffer that a static object releases at exit finds it
QoreNeverDestroyed<BufferTrackState> buffer_track_state_storage;

BufferTrackState& buffer_track_state() {
    return buffer_track_state_storage.value;
}

using BufferTrackMap = std::unordered_map<const QoreBufferNode*, BufferTrack>;

// the caller holds the state's mutex
void buffer_track_update_count(const BufferTrackMap& m) {
    buffer_track_count.store(m.size(), std::memory_order_relaxed);
}

// the caller holds the state's mutex: removes an entry that records nothing
void buffer_track_prune(BufferTrackMap& m, const QoreBufferNode* n) {
    auto i = m.find(n);
    if (i != m.end() && i->second.empty()) {
        m.erase(i);
        buffer_track_update_count(m);
    }
}

// the caller holds the state's mutex: the entry of a node, created if there is none
BufferTrack& buffer_track_entry(BufferTrackMap& m, const QoreBufferNode* n) {
    auto i = m.find(n);
    if (i == m.end()) {
        i = m.emplace(n, BufferTrack()).first;
        buffer_track_update_count(m);
    }
    return i->second;
}

}

QoreBufferNode::QoreBufferNode(QoreBufferNode* parent, size_t offset, size_t length)
        : AbstractQoreNode(NT_BUFFER, true, false), element_type(parent->element_type),
        nullable_elements(parent->nullable_elements), decimal_precision(parent->decimal_precision),
        decimal_scale(parent->decimal_scale), length(length), view_parent(parent), view_offset(offset) {
    assert(parent);
    assert(!parent->isView());
    assert(offset <= parent->length);
    assert(length <= parent->length - offset);
    view_parent->ref();
    if (buffer_track_count.load(std::memory_order_relaxed)) {
        // a root with a recorded state records its views too; the count changes under the same lock, so a reader
        // never sees a view that is counted and not listed, or listed and not counted
        try {
            BufferTrackState& st = buffer_track_state();
            std::lock_guard<std::mutex> lg(st.mutex);
            auto i = st.map.find(view_parent);
            if (i != st.map.end()) {
                i->second.views.push_back(this);
            }
            ++view_parent->view_ref_count;
        } catch (...) {
            // nothing else was done and no destructor runs
            view_parent->deref(nullptr);
            throw;
        }
    } else {
        ++view_parent->view_ref_count;
    }
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements, size_t length,
        const void* data, const uint8_t* validity, std::shared_ptr<const void> owner, int64_t null_count,
        int32_t decimal_precision, int32_t decimal_scale)
        : AbstractQoreNode(NT_BUFFER, true, false), element_type(element_type),
        nullable_elements(nullable_elements), decimal_precision(decimal_precision), decimal_scale(decimal_scale),
        length(length), null_count(null_count), external_owner(std::move(owner)),
        external_data(static_cast<const uint8_t*>(data)), external_validity(validity) {
    assert(element_type != QoreBufferElementType::Invalid);
    assert(qore_buffer_external_storage_supported(element_type));
    assert(!length || external_data);
    assert(!length || external_owner);
    qore_buffer_node_private(this).normalizeDecimalMetadata();
}

QoreBufferNode::QoreBufferNode(QoreBufferElementType element_type, bool nullable_elements, size_t length,
        const void* device_data, const uint8_t* device_validity, std::shared_ptr<const void> owner,
        int64_t null_count, const QoreBufferDeviceInfo& device_info,
        QoreBufferDeviceCopyToHostCallback copy_to_host, int32_t decimal_precision, int32_t decimal_scale)
        : AbstractQoreNode(NT_BUFFER, true, false), element_type(element_type),
        nullable_elements(nullable_elements), decimal_precision(decimal_precision), decimal_scale(decimal_scale),
        length(length), null_count(null_count), external_device_owner(std::move(owner)),
        external_device_data(device_data), external_device_validity(device_validity),
        external_device_info(device_info), external_device_copy_to_host(copy_to_host) {
    assert(element_type != QoreBufferElementType::Invalid);
    assert(qore_buffer_external_storage_supported(element_type));
    assert(!length || external_device_data);
    assert(!length || external_device_owner);
    assert(!length || external_device_copy_to_host);
    qore_buffer_node_private(this).normalizeDecimalMetadata();
}

QoreBufferNode::~QoreBufferNode() {
    if (buffer_track_count.load(std::memory_order_relaxed)) {
        std::vector<const QoreObject*> owners;
        {
            BufferTrackState& st = buffer_track_state();
            std::lock_guard<std::mutex> lg(st.mutex);
            auto i = st.map.find(this);
            if (i != st.map.end()) {
                assert(!i->second.writes);
                assert(i->second.views.empty());
                owners = std::move(i->second.owners);
                st.map.erase(i);
            }
            if (view_parent) {
                auto p = st.map.find(view_parent);
                if (p != st.map.end()) {
                    auto it = std::find(p->second.views.begin(), p->second.views.end(), this);
                    if (it != p->second.views.end()) {
                        p->second.views.erase(it);
                    }
                    buffer_track_prune(st.map, view_parent);
                }
                --view_parent->view_ref_count;
            }
            buffer_track_update_count(st.map);
        }
        for (const QoreObject* owner : owners) {
            const_cast<QoreObject*>(owner)->tDeref();
        }
        if (view_parent) {
            view_parent->deref(nullptr);
        }
        return;
    }
    if (view_parent) {
        --view_parent->view_ref_count;
        view_parent->deref(nullptr);
    }
}

void QoreBufferNode::registerSharedOwner(const QoreObject* obj) const {
    if (!obj) {
        return;
    }
    const QoreBufferNode* root = view_parent ? view_parent : this;
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    BufferTrack& t = buffer_track_entry(st.map, root);
    if (qore_object_is_shared(obj)) {
        t.latched = true;
    }
    if (std::find(t.owners.begin(), t.owners.end(), obj) == t.owners.end()) {
        try {
            t.owners.push_back(obj);
        } catch (...) {
            buffer_track_prune(st.map, root);
            throw;
        }
        obj->tRef();
    }
}

void QoreBufferNode::unregisterSharedOwner(const QoreObject* obj) const {
    if (!obj || !buffer_track_count.load(std::memory_order_relaxed)) {
        return;
    }
    const QoreBufferNode* root = view_parent ? view_parent : this;
    const QoreObject* removed = nullptr;
    {
        BufferTrackState& st = buffer_track_state();
        std::lock_guard<std::mutex> lg(st.mutex);
        auto i = st.map.find(root);
        if (i == st.map.end()) {
            return;
        }
        BufferTrack& t = i->second;
        if (qore_object_is_shared(obj)) {
            t.latched = true;
        }
        auto it = std::find(t.owners.begin(), t.owners.end(), obj);
        if (it != t.owners.end()) {
            removed = *it;
            t.owners.erase(it);
        }
        buffer_track_prune(st.map, root);
    }
    if (removed) {
        const_cast<QoreObject*>(removed)->tDeref();
    }
}

#ifdef DEBUG
size_t qore_buffer_node_private::dbgSharedOwnerCount() const {
    if (!buffer_track_count.load(std::memory_order_relaxed)) {
        return 0;
    }
    const QoreBufferNode* root = storageRoot();
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    auto i = st.map.find(root);
    return i == st.map.end() ? 0 : i->second.owners.size();
}
#endif

bool QoreBufferNode::hasSharedOwner() const {
    if (!buffer_track_count.load(std::memory_order_relaxed)) {
        return false;
    }
    const QoreBufferNode* root = view_parent ? view_parent : this;
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    auto i = st.map.find(root);
    if (i == st.map.end()) {
        return false;
    }
    BufferTrack& t = i->second;
    if (t.latched) {
        return true;
    }
    for (const QoreObject* owner : t.owners) {
        if (qore_object_is_shared(owner)) {
            t.latched = true;
            return true;
        }
    }
    return false;
}

void QoreBufferNode::addModuleHolder() const {
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    BufferTrack& t = buffer_track_entry(st.map, this);
    // the references that can be a holder's own: all of a view's, and a root's but the ones its views hold
    int available = reference_count() - (view_parent ? 0 : view_ref_count.load());
    if (t.holders >= available) {
        // the declaration has no reference to stand for: it would hide a reference that other code holds
        buffer_track_prune(st.map, this);
        return;
    }
    if (view_parent) {
        // a view that was made before its root had a state is listed now, so that the check counts it by its holders
        // and not as a reference that no module declared
        BufferTrack& rt = buffer_track_entry(st.map, view_parent);
        if (std::find(rt.views.begin(), rt.views.end(), this) == rt.views.end()) {
            rt.views.push_back(this);
        }
    }
    ++t.holders;
}

void QoreBufferNode::removeModuleHolder() const {
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    auto i = st.map.find(this);
    assert(i != st.map.end() && i->second.holders > 0);
    if (i == st.map.end() || i->second.holders <= 0) {
        return;
    }
    --i->second.holders;
    buffer_track_prune(st.map, this);
}

// the caller holds the state's mutex: true if a reference to the root or to one of its views exists that no module
// holder declared (a view's own reference to the root is counted by view_ref_count)
bool qore_buffer_node_private::foreignHolderLocked(const QoreBufferNode* root) {
    BufferTrackState& st = buffer_track_state();
    auto ri = st.map.find(root);
    int root_holders = ri == st.map.end() ? 0 : ri->second.holders;
    int view_count = root->view_ref_count.load();
    if (root->reference_count() > view_count + root_holders) {
        return true;
    }
    size_t listed = ri == st.map.end() ? 0 : ri->second.views.size();
    if (static_cast<size_t>(view_count) > listed) {
        // a view that was made before the root had a state: no module declared it, and a view exists only while
        // something holds it
        return true;
    }
    if (ri != st.map.end()) {
        for (const QoreBufferNode* v : ri->second.views) {
            auto vi = st.map.find(v);
            int v_holders = vi == st.map.end() ? 0 : vi->second.holders;
            if (v->reference_count() > v_holders) {
                return true;
            }
        }
    }
    return false;
}

bool QoreBufferNode::hasForeignHolder() const {
    const QoreBufferNode* root = view_parent ? view_parent : this;
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    return qore_buffer_node_private::foreignHolderLocked(root);
}

int QoreBufferNode::beginStorageWrite() const {
    const QoreBufferNode* root = view_parent ? view_parent : this;
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    if (qore_buffer_node_private::foreignHolderLocked(root)) {
        return -1;
    }
    ++buffer_track_entry(st.map, root).writes;
    return 0;
}

void QoreBufferNode::endStorageWrite() const {
    const QoreBufferNode* root = view_parent ? view_parent : this;
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    auto i = st.map.find(root);
    assert(i != st.map.end() && i->second.writes > 0);
    if (i == st.map.end() || i->second.writes <= 0) {
        return;
    }
    --i->second.writes;
    buffer_track_prune(st.map, root);
}

QoreBufferNode* QoreBufferNode::refUnlessStorageWrite() const {
    const QoreBufferNode* root = view_parent ? view_parent : this;
    BufferTrackState& st = buffer_track_state();
    std::lock_guard<std::mutex> lg(st.mutex);
    auto i = st.map.find(root);
    if (i != st.map.end() && i->second.writes) {
        return nullptr;
    }
    ref();
    return const_cast<QoreBufferNode*>(this);
}

bool QoreBufferNode::isHeldOnlyByCaller() const {
    if (hasExternalStorage() || hasExternalDeviceStorage()) {
        return false;
    }
    if (reference_count() != 1) {
        return false;
    }
    // a view holds a reference to its root, and so does every other view of it
    return !view_parent || view_parent->reference_count() == 1;
}

void qore_buffer_node_private::normalizeDecimalMetadataImpl(QoreBufferNode* b) {

    if (b->element_type != QoreBufferElementType::Decimal128) {
        b->decimal_precision = QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION;
        b->decimal_scale = QORE_BUFFER_DECIMAL128_DEFAULT_SCALE;
        return;
    }
    if (b->decimal_precision <= 0 || b->decimal_precision > QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION) {
        b->decimal_precision = QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION;
    }
    if (b->decimal_scale < 0) {
        b->decimal_scale = QORE_BUFFER_DECIMAL128_DEFAULT_SCALE;
    }
    if (b->decimal_scale > b->decimal_precision) {
        b->decimal_scale = b->decimal_precision;
    }
}

QoreBufferNode* QoreBufferNode::wrapExternalStorage(QoreBufferElementType element_type, bool nullable_elements,
        size_t length, const void* data, const uint8_t* validity, std::shared_ptr<const void> owner,
        int64_t null_count, ExceptionSink* xsink) {
    return qore_buffer_node_private::wrapExternalStorageImpl(element_type, nullable_elements, 0, length, data, validity, std::move(owner),
        null_count, false, 0, 0, xsink);
}

QoreBufferNode* QoreBufferNode::wrapExternalStorage(QoreBufferElementType element_type, bool nullable_elements,
        size_t length, const void* data, const uint8_t* validity, std::shared_ptr<const void> owner,
        int64_t null_count, int32_t decimal_precision, int32_t decimal_scale, ExceptionSink* xsink) {
    return qore_buffer_node_private::wrapExternalStorageImpl(element_type, nullable_elements, 0, length, data, validity, std::move(owner),
        null_count, true, decimal_precision, decimal_scale, xsink);
}

QoreBufferNode* QoreBufferNode::wrapExternalStorage(QoreBufferElementType element_type, bool nullable_elements,
        size_t offset, size_t length, const void* data, const uint8_t* validity, std::shared_ptr<const void> owner,
        int64_t null_count, ExceptionSink* xsink) {
    return qore_buffer_node_private::wrapExternalStorageImpl(element_type, nullable_elements, offset, length, data, validity, std::move(owner),
        null_count, false, 0, 0, xsink);
}

QoreBufferNode* QoreBufferNode::wrapExternalStorage(QoreBufferElementType element_type, bool nullable_elements,
        size_t offset, size_t length, const void* data, const uint8_t* validity, std::shared_ptr<const void> owner,
        int64_t null_count, int32_t decimal_precision, int32_t decimal_scale, ExceptionSink* xsink) {
    return qore_buffer_node_private::wrapExternalStorageImpl(element_type, nullable_elements, offset, length, data, validity, std::move(owner),
        null_count, true, decimal_precision, decimal_scale, xsink);
}

QoreBufferNode* qore_buffer_node_private::wrapExternalStorageImpl(QoreBufferElementType element_type, bool nullable_elements,
        size_t offset, size_t length, const void* data, const uint8_t* validity, std::shared_ptr<const void> owner,
        int64_t null_count, bool has_decimal_metadata, int32_t decimal_precision, int32_t decimal_scale,
        ExceptionSink* xsink) {
    if (!xsink) {
        return nullptr;
    }
    if (!qore_buffer_external_storage_supported(element_type)) {
        xsink->raiseException("BUFFER-TYPE-ERROR",
            "cannot wrap external storage for buffer<%s>; only fixed-width numeric and bool buffers are supported",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        if (!has_decimal_metadata) {
            xsink->raiseException("BUFFER-TYPE-ERROR",
                "cannot wrap external storage for buffer<decimal128> without decimal precision and scale metadata; "
                "use the metadata-aware QoreBufferNode::wrapExternalStorage() overload");
            return nullptr;
        }
        if (decimal_precision <= 0 || decimal_scale < 0) {
            xsink->raiseException("BUFFER-RANGE-ERROR",
                "external buffer<decimal128> storage requires precision 1..%d and scale 0..precision; got "
                "precision %d, scale %d", QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION, decimal_precision,
                decimal_scale);
            return nullptr;
        }
        if (qore_buffer_decimal_validate_metadata(decimal_precision, decimal_scale, xsink)) {
            return nullptr;
        }
    } else {
        decimal_precision = QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION;
        decimal_scale = QORE_BUFFER_DECIMAL128_DEFAULT_SCALE;
    }
    if (offset > std::numeric_limits<size_t>::max() - length) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external buffer offset " QLLD " and length " QLLD " overflow storage size", (int64)offset, (int64)length);
        return nullptr;
    }
    size_t root_length = offset + length;
    if (root_length && !data) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "cannot wrap non-empty external buffer<%s> storage without a data pointer",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (root_length && !owner) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "cannot wrap non-empty external buffer<%s> storage without an owner",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (nullable_elements && !validity && null_count > 0) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external nullable buffer<%s> storage with null_count " QLLD " requires a validity bitmap",
            qore_buffer_element_type_name(element_type), (int64)null_count);
        return nullptr;
    }
    if (null_count < -1) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external buffer<%s> null_count must be >= -1; got " QLLD,
            qore_buffer_element_type_name(element_type), (int64)null_count);
        return nullptr;
    }
    if (nullable_elements && null_count > static_cast<int64>(length)) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external buffer<%s> null_count " QLLD " exceeds length " QLLD,
            qore_buffer_element_type_name(element_type), (int64)null_count, (int64)length);
        return nullptr;
    }

    int64_t root_null_count = 0;
    if (nullable_elements) {
        if (!validity) {
            root_null_count = 0;
        } else if (!offset && null_count >= 0) {
            root_null_count = null_count;
        } else {
            root_null_count = qore_buffer_count_nulls_bitmap(validity, 0, root_length, xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    ReferenceHolder<QoreBufferNode> root(new QoreBufferNode(element_type, nullable_elements, root_length, data,
        validity, std::move(owner), root_null_count, decimal_precision, decimal_scale), xsink);
    if (!offset) {
        return root.release();
    }

    QoreBufferNode* rv = new QoreBufferNode(*root, offset, length);
    return rv;
}

QoreBufferNode* QoreBufferNode::wrapExternalDeviceStorage(QoreBufferElementType element_type, bool nullable_elements,
        size_t length, const void* device_data, const uint8_t* device_validity, std::shared_ptr<const void> owner,
        int64_t null_count, const QoreBufferDeviceInfo& device_info,
        QoreBufferDeviceCopyToHostCallback copy_to_host, ExceptionSink* xsink) {
    return qore_buffer_node_private::wrapExternalDeviceStorageImpl(element_type, nullable_elements, length, device_data, device_validity,
        std::move(owner), null_count, device_info, copy_to_host, false, 0, 0, xsink);
}

QoreBufferNode* QoreBufferNode::wrapExternalDeviceStorage(QoreBufferElementType element_type, bool nullable_elements,
        size_t length, const void* device_data, const uint8_t* device_validity, std::shared_ptr<const void> owner,
        int64_t null_count, const QoreBufferDeviceInfo& device_info,
        QoreBufferDeviceCopyToHostCallback copy_to_host, int32_t decimal_precision, int32_t decimal_scale,
        ExceptionSink* xsink) {
    return qore_buffer_node_private::wrapExternalDeviceStorageImpl(element_type, nullable_elements, length, device_data, device_validity,
        std::move(owner), null_count, device_info, copy_to_host, true, decimal_precision, decimal_scale, xsink);
}

QoreBufferNode* qore_buffer_node_private::wrapExternalDeviceStorageImpl(QoreBufferElementType element_type,
        bool nullable_elements, size_t length, const void* device_data, const uint8_t* device_validity,
        std::shared_ptr<const void> owner, int64_t null_count, const QoreBufferDeviceInfo& device_info,
        QoreBufferDeviceCopyToHostCallback copy_to_host, bool has_decimal_metadata, int32_t decimal_precision,
        int32_t decimal_scale, ExceptionSink* xsink) {
    if (!xsink) {
        return nullptr;
    }
    if (!qore_buffer_external_storage_supported(element_type)) {
        xsink->raiseException("BUFFER-TYPE-ERROR",
            "cannot wrap external device storage for buffer<%s>; only fixed-width numeric and bool buffers are "
            "supported",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        if (!has_decimal_metadata) {
            xsink->raiseException("BUFFER-TYPE-ERROR",
                "cannot wrap external device storage for buffer<decimal128> without decimal precision and scale "
                "metadata; use the metadata-aware QoreBufferNode::wrapExternalDeviceStorage() overload");
            return nullptr;
        }
        if (decimal_precision <= 0 || decimal_scale < 0) {
            xsink->raiseException("BUFFER-RANGE-ERROR",
                "external device buffer<decimal128> storage requires precision 1..%d and scale 0..precision; got "
                "precision %d, scale %d", QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION, decimal_precision,
                decimal_scale);
            return nullptr;
        }
        if (qore_buffer_decimal_validate_metadata(decimal_precision, decimal_scale, xsink)) {
            return nullptr;
        }
    } else {
        decimal_precision = QORE_BUFFER_DECIMAL128_DEFAULT_PRECISION;
        decimal_scale = QORE_BUFFER_DECIMAL128_DEFAULT_SCALE;
    }
    if (length && !device_data) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "cannot wrap non-empty external device buffer<%s> storage without a device data pointer",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (length && !owner) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "cannot wrap non-empty external device buffer<%s> storage without an owner",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (length && !copy_to_host) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "cannot wrap non-empty external device buffer<%s> storage without a copy-to-host callback",
            qore_buffer_element_type_name(element_type));
        return nullptr;
    }
    if (nullable_elements && !device_validity && null_count > 0) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external nullable device buffer<%s> storage with null_count " QLLD " requires a validity bitmap",
            qore_buffer_element_type_name(element_type), (int64)null_count);
        return nullptr;
    }
    if (null_count < -1) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external device buffer<%s> null_count must be >= -1; got " QLLD,
            qore_buffer_element_type_name(element_type), (int64)null_count);
        return nullptr;
    }
    if (nullable_elements && null_count > static_cast<int64>(length)) {
        xsink->raiseException("BUFFER-EXTERNAL-STORAGE-ERROR",
            "external device buffer<%s> null_count " QLLD " exceeds length " QLLD,
            qore_buffer_element_type_name(element_type), (int64)null_count, (int64)length);
        return nullptr;
    }
    if (nullable_elements && !device_validity) {
        null_count = 0;
    } else if (!nullable_elements) {
        null_count = 0;
    }

    return new QoreBufferNode(element_type, nullable_elements, length, device_data, device_validity, std::move(owner),
        null_count, device_info, copy_to_host, decimal_precision, decimal_scale);
}

size_t qore_buffer_node_private::getDataByteSize(QoreBufferElementType type, size_t n_length) {
    if (type == QoreBufferElementType::Bool) {
        return qore_buffer_bitmap_bytes(n_length);
    }
    // a string has an entry in the storage, after the header
    size_t header_size = 0;
    size_t element_size = sizeof(uint64_t);
    if (type == QoreBufferElementType::String) {
        header_size = sizeof(StringHeader);
    } else {
        element_size = qore_buffer_element_storage_size(type);
    }
    size_t rv;
    return __builtin_mul_overflow(n_length, element_size, &rv) || __builtin_add_overflow(rv, header_size, &rv)
        ? std::numeric_limits<size_t>::max() : rv;
}

//! Returns the memory that a list of strings takes while the storage of a buffer<string> is written
static size_t qore_buffer_string_list_size(size_t n) {
    // the string and its entry in the list of null values
    return qore_sb_mul(n, sizeof(std::string) + 1);
}

int qore_buffer_node_private::checkSize(QoreBufferElementType type, bool nullable, size_t n_length,
        ExceptionSink* xsink) {
    if (!xsink) {
        return 0;
    }
    constexpr size_t max_size = static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max());
    size_t size = getDataByteSize(type, n_length);
    size_t bitmap_size = nullable ? qore_buffer_bitmap_bytes(n_length) : 0;
    if (qore_sb_check_alloc(qore_sb_add(qore_buffer_storage_bytes(size), qore_buffer_storage_bytes(bitmap_size)),
            xsink, "buffer allocation")) {
        return -1;
    }
    if (size > max_size || bitmap_size > max_size - size) {
        xsink->raiseException("BUFFER-SIZE-ERROR", "a buffer<%s%s> with " QLLD " elements is too large",
            nullable ? "*" : "", qore_buffer_element_type_name(type), static_cast<int64>(n_length));
        return -1;
    }
    return 0;
}

void qore_buffer_node_private::resizeStorageImpl(QoreBufferNode* b, size_t n_length) {

    assert(!b->isView());
    b->external_owner.reset();
    b->external_data = nullptr;
    b->external_validity = nullptr;
    b->external_device_owner.reset();
    b->external_device_data = nullptr;
    b->external_device_validity = nullptr;
    b->external_device_info = QoreBufferDeviceInfo();
    b->external_device_copy_to_host = nullptr;
    // the buffer has no elements until all of its storage exists: the allocation can fail
    b->length = 0;
    b->null_count = 0;
    qore_aligned_byte_buffer_ops(b->data_buffer).resize(qore_buffer_node_private(b).dataByteSize(n_length), true);
    if (b->nullable_elements) {
        qore_aligned_byte_buffer_ops(b->validity_buffer).resize(qore_buffer_bitmap_bytes(n_length), true);
        b->null_count = static_cast<int64>(n_length);
    } else {
        qore_aligned_byte_buffer_ops(b->validity_buffer).clear();
    }
    b->length = n_length;
}

int qore_buffer_node_private::materializeDeviceStorageSlowImpl(QoreBufferNode* b, ExceptionSink* xsink) {

    assert(b->external_device_data);
    size_t data_size = qore_buffer_node_private(b).dataByteSize(b->length);
    size_t validity_size = b->nullable_elements ? qore_buffer_bitmap_bytes(b->length) : 0;
    // host storage that was made before can be used without an exception sink
    if (b->data_buffer.size() == data_size
            && (!b->nullable_elements || b->validity_buffer.size() == validity_size)) {
        return 0;
    }
    if (!xsink) {
        return -1;
    }
    if (!b->external_device_copy_to_host) {
        xsink->raiseException("BUFFER-DEVICE-STORAGE-ERROR",
            "cannot materialize external device buffer<%s> storage without a copy-to-host callback",
            qore_buffer_element_type_name(b->element_type));
        return -1;
    }

    if (qore_buffer_node_private(b).checkCopySize(b->length, xsink)) {
        return -1;
    }
    // the host storage is made and checked apart and becomes the storage of the buffer when it is complete
    QoreBufferNode::AlignedByteBuffer data;
    QoreBufferNode::AlignedByteBuffer validity;
    int64 null_count = b->nullable_elements ? b->null_count : 0;
    qore_aligned_byte_buffer_ops(data).resize(data_size);
    uint8_t* validity_dest = nullptr;
    if (b->nullable_elements) {
        qore_aligned_byte_buffer_ops(validity).resize(validity_size);
        if (b->external_device_validity) {
            validity_dest = validity.data();
        } else {
            if (validity_size) {
                memset(validity.data(), 0xff, validity_size);
            }
            null_count = 0;
        }
    }

    int rc = b->external_device_copy_to_host(data.data(), validity_dest, b->length, b->external_device_data,
        b->external_device_validity, b->external_device_info, b->external_device_owner.get(), xsink);
    if (rc) {
        if (!*xsink) {
            xsink->raiseException("BUFFER-DEVICE-STORAGE-ERROR",
                "copy-to-host callback failed while materializing external device buffer<%s> storage",
                qore_buffer_element_type_name(b->element_type));
        }
        return -1;
    }
    if (validity_dest && null_count < 0) {
        null_count = qore_buffer_count_nulls_bitmap(validity_dest, 0, b->length, xsink);
        if (*xsink) {
            return -1;
        }
    }
    // the data last: hasHostStorage() takes it as the sign that the host storage is there
    qore_aligned_byte_buffer_ops(b->validity_buffer).replace(validity);
    b->null_count = null_count;
    qore_aligned_byte_buffer_ops(b->data_buffer).replace(data);
    return 0;
}

int qore_buffer_node_private::materializeDeviceStorageImpl(QoreBufferNode* b, ExceptionSink* xsink) {

    QoreBufferNode* root = qore_buffer_node_private(b).storageRoot();
    std::lock_guard<std::mutex> lock(root->storage_mutex);
    return qore_buffer_node_private(root).materializeDeviceStorageUnlocked(xsink);
}

int qore_buffer_node_private::detachExternalStorageImpl(QoreBufferNode* b, ExceptionSink* xsink) {

    QoreBufferNode* root = qore_buffer_node_private(b).storageRoot();
    std::lock_guard<std::mutex> lock(root->storage_mutex);
    if (root->external_device_data) {
        if (qore_buffer_node_private(root).materializeDeviceStorageUnlocked(xsink)) {
            return -1;
        }
        root->external_device_owner.reset();
        root->external_device_data = nullptr;
        root->external_device_validity = nullptr;
        root->external_device_info = QoreBufferDeviceInfo();
        root->external_device_copy_to_host = nullptr;
        return 0;
    }
    if (!root->external_data) {
        return 0;
    }
    if (!xsink) {
        return -1;
    }

    size_t data_size = qore_buffer_node_private(root).dataByteSize(root->length);
    if (qore_buffer_node_private(root).checkCopySize(root->length, xsink)) {
        return -1;
    }
    qore_aligned_byte_buffer_ops(root->data_buffer).resize(data_size, false);
    if (data_size) {
        memcpy(root->data_buffer.data(), root->external_data, data_size);
    }

    if (root->nullable_elements) {
        size_t validity_size = qore_buffer_bitmap_bytes(root->length);
        qore_aligned_byte_buffer_ops(root->validity_buffer).resize(validity_size, false);
        if (validity_size) {
            if (root->external_validity) {
                memcpy(root->validity_buffer.data(), root->external_validity, validity_size);
            } else {
                memset(root->validity_buffer.data(), 0xff, validity_size);
                root->null_count = 0;
            }
        }
    } else {
        qore_aligned_byte_buffer_ops(root->validity_buffer).clear();
        root->null_count = 0;
    }

    root->external_data = nullptr;
    root->external_validity = nullptr;
    root->external_owner.reset();
    return 0;
}

#ifdef DEBUG
static std::atomic<int64_t> qore_dbg_buffer_string_storage_builds{0};

int64 qore_dbg_get_buffer_string_storage_builds() {
    return qore_dbg_buffer_string_storage_builds.load(std::memory_order_relaxed);
}

QoreHashNode* qore_dbg_get_buffer_string_storage_info(const QoreBufferNode* b) {
    assert(b->getElementType() == QoreBufferElementType::String);
    return qore_buffer_node_private(b).getStringStorageInfo();
}

QoreHashNode* qore_buffer_node_private::getStringStorageInfo() {
    QoreBufferNode* root = storageRoot();
    std::lock_guard<std::mutex> lock(root->storage_mutex);
    StringHeader header = {0, 0, 0};
    if (root->data_buffer.size() >= sizeof(header)) {
        memcpy(&header, root->data_buffer.data(), sizeof(header));
    }
    QoreHashNode* rv = new QoreHashNode(autoTypeInfo);
    rv->setKeyValue("size", static_cast<int64>(root->data_buffer.size()), nullptr);
    rv->setKeyValue("used", static_cast<int64>(header.used), nullptr);
    rv->setKeyValue("dead", static_cast<int64>(header.dead), nullptr);
    rv->setKeyValue("text", static_cast<int64>(header.text), nullptr);
    return rv;
}
#endif

//! Writes the record of a string that is not empty and returns its size
static size_t writeStringRecord(uint8_t* dest, const char* str, size_t str_len) {
    assert(str_len);
    uint64_t len = static_cast<uint64_t>(str_len);
    memcpy(dest, &len, sizeof(len));
    memcpy(dest + sizeof(len), str, str_len);
    return sizeof(len) + str_len;
}

int qore_buffer_node_private::assignStringStorageImpl(QoreBufferNode* b, const std::vector<std::string>& values, const std::vector<uint8_t>& nulls, ExceptionSink* xsink) {

    assert(!b->isView());
    assert(b->element_type == QoreBufferElementType::String);
    assert(values.size() == b->length);
    assert(nulls.empty() || nulls.size() == b->length);
#ifdef DEBUG
    qore_dbg_buffer_string_storage_builds.fetch_add(1, std::memory_order_relaxed);
#endif

    size_t total = 0;
    // not greater than the total
    size_t text = 0;
    for (size_t i = 0; i < values.size(); ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "building string buffer entries")) {
            return -1;
        }
        if (!nulls.empty() && nulls[i]) {
            continue;
        }
        if (__builtin_add_overflow(total, stringRecordSize(values[i].size()), &total)) {
            xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<string> byte storage size overflow");
            return -1;
        }
        text += values[i].size();
    }

    constexpr size_t max_size = static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max());
    size_t records_pos = qore_buffer_node_private(b).dataByteSize(b->length);
    if (records_pos > max_size || total > max_size - records_pos) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<string> storage size overflow");
        return -1;
    }
    size_t validity_size = b->nullable_elements ? qore_buffer_bitmap_bytes(b->length) : 0;
    if (xsink && qore_sb_check_alloc(qore_sb_add(qore_buffer_storage_bytes(records_pos + total),
            qore_buffer_storage_bytes(validity_size)), xsink, "buffer allocation")) {
        return -1;
    }
    // the storage is made apart and becomes the storage of the buffer when it is complete: the buffer is unchanged if
    // the memory cannot be allocated or if the work is stopped
    QoreBufferNode::AlignedByteBuffer data;
    QoreBufferNode::AlignedByteBuffer validity;
    int64 null_count = 0;
    qore_aligned_byte_buffer_ops(data).resize(records_pos + total);
    if (b->nullable_elements) {
        qore_aligned_byte_buffer_ops(validity).resize(validity_size);
    }

    // new storage is zeroed: all strings are empty, and no element is valid
    uint64_t* entries = reinterpret_cast<uint64_t*>(data.data() + sizeof(StringHeader));
    uint8_t* validity_bytes = validity.data();
    size_t pos = records_pos;
    for (size_t i = 0; i < values.size(); ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "building string buffer data")) {
            return -1;
        }
        if (nulls.empty() || !nulls[i]) {
            const std::string& value = values[i];
            if (!value.empty()) {
                entries[i] = static_cast<uint64_t>(pos);
                pos += writeStringRecord(data.data() + pos, value.data(), value.size());
            }
            if (validity_bytes) {
                validity_bytes[i / 8] |= uint8_t(1) << (i % 8);
            }
        } else {
            ++null_count;
        }
    }
    assert(pos == records_pos + total);
    assert(b->nullable_elements || !null_count);
    StringHeader* header = reinterpret_cast<StringHeader*>(data.data());
    header->used = static_cast<uint64_t>(total);
    header->text = static_cast<uint64_t>(text);

    std::lock_guard<std::mutex> lock(b->storage_mutex);
    qore_aligned_byte_buffer_ops(b->data_buffer).replace(data);
    qore_aligned_byte_buffer_ops(b->validity_buffer).replace(validity);
    b->null_count = null_count;
    return 0;
}

int qore_buffer_node_private::assignStringRangeImpl(QoreBufferNode* b, const QoreBufferNode& source, size_t offset, size_t count, bool reverse, ExceptionSink* xsink) {

    assert(!b->isView());
    assert(b->element_type == QoreBufferElementType::String);
    assert(source.element_type == QoreBufferElementType::String);
    assert(count == b->length);
    assert(offset < source.length || !count);
    assert(!count || (reverse ? offset + 1 >= count : count <= source.length - offset));

    const qore_buffer_node_private src = view(&source);
    if (count && xsink && qore_sb_mem.charge) {
        // the text is held twice while the storage is written
        size_t text = static_cast<size_t>(src.payloadBytes(reverse ? offset + 1 - count : offset, count, xsink));
        if (*xsink) {
            return -1;
        }
        if (qore_sb_check_alloc(qore_sb_add(qore_buffer_string_list_size(count), qore_sb_mul(text, 2)), xsink,
                "buffer allocation")) {
            return -1;
        }
    }
    std::vector<std::string> values(count);
    std::vector<uint8_t> nulls(b->nullable_elements ? count : 0, 0);
    for (size_t i = 0; i < count; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "copying string buffer data")) {
            return -1;
        }
        size_t source_index = reverse ? offset - i : offset + i;
        if (source.isElementNull(source_index)) {
            if (b->nullable_elements) {
                nulls[i] = 1;
            }
            continue;
        }
        StringRef str = src.getString(src.physicalIndex(source_index));
        if (str.len) {
            values[i].assign(str.ptr, str.len);
        }
    }
    return qore_buffer_node_private(b).assignStringStorage(values, nulls, xsink);
}

int qore_buffer_node_private::assignStringListImpl(QoreBufferNode* b, const QoreListNode* list, ExceptionSink* xsink) {

    assert(b->element_type == QoreBufferElementType::String);
    assert(!b->isView());
    assert(list);

    if (qore_sb_check_alloc(qore_buffer_string_list_size(b->length), xsink, "buffer allocation")) {
        return -1;
    }
    std::vector<std::string> values(b->length);
    std::vector<uint8_t> nulls(b->nullable_elements ? b->length : 0, 0);
    ConstListIterator i(list);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "buffer<string> construction")) {
            return -1;
        }

        QoreValue value = i.getValue();
        if (value.isNothing() || value.getType() == NT_NULL) {
            if (!b->nullable_elements) {
                xsink->raiseException("BUFFER-TYPE-ERROR",
                    "cannot assign NOTHING or NULL to non-nullable buffer<string> element %d", (int)i.index());
                return -1;
            }
            nulls[i.index()] = 1;
            continue;
        }
        if (value.getType() != NT_STRING) {
            xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign type '%s' to buffer<string> element %d; "
                "expected string", value.getFullTypeName(), (int)i.index());
            return -1;
        }

        QoreStringValueHelper str(value, QCS_UTF8, xsink);
        if (*xsink) {
            return -1;
        }
        values[i.index()].assign(str->c_str(), str->size());
    }
    return qore_buffer_node_private(b).assignStringStorage(values, nulls, xsink);
}

int qore_buffer_node_private::fillStringImpl(QoreBufferNode* b, QoreValue value, ExceptionSink* xsink) {

    assert(b->element_type == QoreBufferElementType::String);
    assert(!b->isView());

    size_t list_size = qore_buffer_string_list_size(b->length);
    if (value.getType() == NT_STRING) {
        // the text is held twice while the storage is written; a short text is in the value itself and has no node
        QoreStringValueHelper text(value);
        list_size = qore_sb_add(list_size, qore_sb_mul(qore_sb_mul(b->length, text->size()), 2));
    }
    if (qore_sb_check_alloc(list_size, xsink, "buffer allocation")) {
        return -1;
    }
    std::vector<std::string> values(b->length);
    std::vector<uint8_t> nulls(b->nullable_elements ? b->length : 0, 0);
    if (value.isNothing() || value.getType() == NT_NULL) {
        if (!b->nullable_elements) {
            xsink->raiseException("BUFFER-TYPE-ERROR",
                "cannot assign NOTHING or NULL to non-nullable buffer<string> elements");
            return -1;
        }
        for (size_t i = 0; i < b->length; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "filling nullable string buffer")) {
                return -1;
            }
            nulls[i] = 1;
        }
        return qore_buffer_node_private(b).assignStringStorage(values, nulls, xsink);
    }
    if (value.getType() != NT_STRING) {
        xsink->raiseException("BUFFER-TYPE-ERROR",
            "cannot assign type '%s' to buffer<string> elements; expected string", value.getFullTypeName());
        return -1;
    }

    QoreStringValueHelper str(value, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }
    for (size_t i = 0; i < b->length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "filling string buffer")) {
            return -1;
        }
        values[i].assign(str->c_str(), str->size());
    }
    return qore_buffer_node_private(b).assignStringStorage(values, nulls, xsink);
}

int qore_buffer_node_private::setStringValueImpl(QoreBufferNode* b, size_t index, QoreValue value, ExceptionSink* xsink) {

    assert(index < b->length);
    assert(b->element_type == QoreBufferElementType::String);
    if (value.getType() != NT_STRING) {
        xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign type '%s' to buffer<string> element %d; "
            "expected string", value.getFullTypeName(), (int)index);
        return -1;
    }

    QoreStringValueHelper str(value, QCS_UTF8, xsink);
    if (*xsink) {
        return -1;
    }

    QoreBufferNode* root = qore_buffer_node_private(b).storageRoot();
    size_t physical = qore_buffer_node_private(b).physicalIndex(index);
    std::lock_guard<std::mutex> lock(root->storage_mutex);
    // a null pointer stands for a null element, and an empty string can have no buffer
    return setStringUnlockedImpl(root, physical, str->empty() ? "" : str->c_str(), str->size(), xsink);
}

int qore_buffer_node_private::setStringNullImpl(QoreBufferNode* b, size_t index, ExceptionSink* xsink) {

    assert(index < b->length);
    assert(b->element_type == QoreBufferElementType::String);
    assert(b->nullable_elements);
    QoreBufferNode* root = qore_buffer_node_private(b).storageRoot();
    size_t physical = qore_buffer_node_private(b).physicalIndex(index);
    std::lock_guard<std::mutex> lock(root->storage_mutex);
    return setStringUnlockedImpl(root, physical, nullptr, 0, xsink);
}

int qore_buffer_node_private::setStringUnlockedImpl(QoreBufferNode* b, size_t physical, const char* str, size_t len,
        ExceptionSink* xsink) {

    assert(!b->isView());
    assert(!b->external_data && !b->external_device_data);
    assert(physical < b->length);
    assert(str || (!len && b->nullable_elements));

    qore_buffer_node_private priv(b);
    uint8_t* data = b->data_buffer.data();
    StringHeader* header = reinterpret_cast<StringHeader*>(data);
    size_t records_pos = priv.dataByteSize(b->length);
    size_t room = b->data_buffer.size() - records_pos - static_cast<size_t>(header->used);

    // the record of a null element has already been counted as not used
    size_t old_len = b->isElementNull(physical) ? 0 : priv.getString(physical).len;
    size_t old_size = stringRecordSize(old_len);
    size_t new_size;
    size_t live;
    if (__builtin_add_overflow(len, len ? sizeof(uint64_t) : 0, &new_size)
            || __builtin_add_overflow(static_cast<size_t>(header->used - header->dead) - old_size, new_size, &live)) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<string> byte storage size overflow");
        return -1;
    }
    size_t dead = static_cast<size_t>(header->dead) + old_size;

    // the storage is also built anew when more than half of it is not used any more, so that it does not stay large
    // when long strings are replaced by short ones; the work of a build is less than that of writing the unused bytes
    if (new_size > room) {
        return rebuildStringStorageImpl(b, physical, str, len, live, xsink);
    }
    if (dead > live && dead - live > records_pos
            && qore_buffer_allowed(qore_buffer_storage_bytes(records_pos + live))) {
        try {
            return rebuildStringStorageImpl(b, physical, str, len, live, xsink);
        } catch (const std::bad_alloc&) {
            // the present storage has room for the string
        }
    }

    if (str) {
        uint64_t pos = 0;
        if (len) {
            pos = static_cast<uint64_t>(records_pos) + header->used;
            header->used += writeStringRecord(data + pos, str, len);
        }
        // the record is complete before a reader can find it
        uint64_t* entries = reinterpret_cast<uint64_t*>(data + sizeof(StringHeader));
        __atomic_store_n(entries + physical, pos, __ATOMIC_RELEASE);
    }
    // the entry of an element that becomes null is kept, so that a reader that has already found it valid gets the old
    // string
    header->dead = static_cast<uint64_t>(dead);
    __atomic_store_n(&header->text, header->text - old_len + len, __ATOMIC_RELAXED);
    if (b->nullable_elements) {
        priv.setValidityBit(physical, str);
    }
    return 0;
}

int qore_buffer_node_private::rebuildStringStorageImpl(QoreBufferNode* b, size_t physical, const char* str,
        size_t len, size_t live, ExceptionSink* xsink) {
#ifdef DEBUG
    qore_dbg_buffer_string_storage_builds.fetch_add(1, std::memory_order_relaxed);
#endif

    constexpr size_t max_size = static_cast<size_t>(std::numeric_limits<ptrdiff_t>::max());
    size_t records_pos = qore_buffer_node_private(b).dataByteSize(b->length);
    if (records_pos > max_size || live > max_size - records_pos) {
        xsink->raiseException("BUFFER-RANGE-ERROR", "buffer<string> storage size overflow");
        return -1;
    }

    // there is room for as much again, so that the work of the builds, spread over the assignments that fill the room,
    // does not depend on the number of elements; without the memory for it, or if it would exceed the memory limit of the
    // sandbox, the storage is built without the room
    size_t size = records_pos + live;
    if (qore_sb_check_alloc(qore_buffer_storage_bytes(size), xsink, "buffer allocation")) {
        return -1;
    }
    QoreBufferNode::AlignedByteBuffer data;
    bool allocated = false;
    if (size <= max_size / 2 && qore_buffer_allowed(qore_buffer_storage_bytes(size * 2))) {
        try {
            qore_aligned_byte_buffer_ops(data).resize(size * 2);
            allocated = true;
        } catch (const std::bad_alloc&) {
        }
    }
    if (!allocated) {
        qore_aligned_byte_buffer_ops(data).resize(size);
    }

    // new storage is zeroed: all strings are empty
    qore_buffer_node_private priv(b);
    uint64_t* entries = reinterpret_cast<uint64_t*>(data.data() + sizeof(StringHeader));
    size_t pos = records_pos;
    size_t text = 0;
    for (size_t i = 0; i < b->length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "updating string buffer")) {
            return -1;
        }
        StringRef value;
        if (i == physical) {
            value = {str, len};
        } else if (b->isElementNull(i)) {
            continue;
        } else {
            value = priv.getString(i);
        }
        if (value.len) {
            assert(pos + stringRecordSize(value.len) <= size);
            entries[i] = static_cast<uint64_t>(pos);
            pos += writeStringRecord(data.data() + pos, value.ptr, value.len);
            text += value.len;
        }
    }
    assert(pos == size);
    StringHeader* header = reinterpret_cast<StringHeader*>(data.data());
    header->used = static_cast<uint64_t>(live);
    header->text = static_cast<uint64_t>(text);

    // nothing can fail from here on.  The old storage is freed at the end of this function: the storage lock doesn't
    // keep a reader without the lock from it, as in every replacement of the storage
    if (!str) {
        priv.setValidityBit(physical, false);
    }
    qore_aligned_byte_buffer_ops(b->data_buffer).replace(data);
    if (str && b->nullable_elements) {
        priv.setValidityBit(physical, true);
    }
    return 0;
}

static bool qore_buffer_integer_fits(QoreBufferElementType element_type, int64 value) {
    switch (element_type) {
        case QoreBufferElementType::Int8:
            return value >= std::numeric_limits<int8_t>::min() && value <= std::numeric_limits<int8_t>::max();
        case QoreBufferElementType::Int16:
            return value >= std::numeric_limits<int16_t>::min() && value <= std::numeric_limits<int16_t>::max();
        case QoreBufferElementType::Int32:
            return value >= std::numeric_limits<int32_t>::min() && value <= std::numeric_limits<int32_t>::max();
        case QoreBufferElementType::Int64:
            return true;
        default:
            return false;
    }
}

int qore_buffer_node_private::setValueImpl(QoreBufferNode* b, size_t index, QoreValue value, ExceptionSink* xsink) {

    assert(index < b->length);
    if (!xsink) {
        return -1;
    }
    switch (b->element_type) {
        case QoreBufferElementType::Int8:
        case QoreBufferElementType::Int16:
        case QoreBufferElementType::Int32:
        case QoreBufferElementType::Int64: {
            if (value.getType() != NT_INT) {
                xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign type '%s' to buffer<%s> element %d; "
                    "expected int", value.getFullTypeName(), qore_buffer_element_type_name(b->element_type),
                    (int)index);
                return -1;
            }
            int64 i = value.getAsBigInt();
            if (!qore_buffer_integer_fits(b->element_type, i)) {
                xsink->raiseException("BUFFER-RANGE-ERROR", "integer value " QLLD " is outside the range of "
                    "buffer<%s> element %d", i, qore_buffer_element_type_name(b->element_type), (int)index);
                return -1;
            }
            if (qore_buffer_node_private(b).ensureOwnedStorage(xsink)) {
                return -1;
            }
            size_t physical = qore_buffer_node_private(b).physicalIndex(index);
            uint8_t* ptr = qore_buffer_node_private(b).dataBytes() + (physical * qore_buffer_element_storage_size(b->element_type));
            switch (b->element_type) {
                case QoreBufferElementType::Int8: {
                    int8_t v = static_cast<int8_t>(i);
                    memcpy(ptr, &v, sizeof(v));
                    break;
                }
                case QoreBufferElementType::Int16: {
                    int16_t v = static_cast<int16_t>(i);
                    memcpy(ptr, &v, sizeof(v));
                    break;
                }
                case QoreBufferElementType::Int32: {
                    int32_t v = static_cast<int32_t>(i);
                    memcpy(ptr, &v, sizeof(v));
                    break;
                }
                case QoreBufferElementType::Int64: {
                    int64_t v = static_cast<int64_t>(i);
                    memcpy(ptr, &v, sizeof(v));
                    break;
                }
                default:
                    assert(false);
            }
            break;
        }
        case QoreBufferElementType::Float32:
        case QoreBufferElementType::Float64: {
            qore_type_t t = value.getType();
            if (t != NT_FLOAT && t != NT_INT) {
                xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign type '%s' to buffer<%s> element %d; "
                    "expected float or int", value.getFullTypeName(), qore_buffer_element_type_name(b->element_type),
                    (int)index);
                return -1;
            }
            double d = value.getAsFloat();
            if (b->element_type == QoreBufferElementType::Float32) {
                if (!std::isfinite(d) || d < -std::numeric_limits<float>::max()
                        || d > std::numeric_limits<float>::max()) {
                    xsink->raiseException("BUFFER-RANGE-ERROR", "floating-point value %f is outside the range of "
                        "buffer<float32> element %d", d, (int)index);
                    return -1;
                }
                if (qore_buffer_node_private(b).ensureOwnedStorage(xsink)) {
                    return -1;
                }
                float v = static_cast<float>(d);
                memcpy(qore_buffer_node_private(b).dataBytes() + (qore_buffer_node_private(b).physicalIndex(index) * sizeof(v)), &v, sizeof(v));
            } else {
                if (qore_buffer_node_private(b).ensureOwnedStorage(xsink)) {
                    return -1;
                }
                memcpy(qore_buffer_node_private(b).dataBytes() + (qore_buffer_node_private(b).physicalIndex(index) * sizeof(d)), &d, sizeof(d));
            }
            break;
        }
        case QoreBufferElementType::Bool: {
            if (value.getType() != NT_BOOLEAN) {
                xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign type '%s' to buffer<bool> element %d; "
                    "expected bool", value.getFullTypeName(), (int)index);
                return -1;
            }
            if (qore_buffer_node_private(b).ensureOwnedStorage(xsink)) {
                return -1;
            }
            qore_buffer_node_private(b).setBoolBit(index, value.getAsBool());
            break;
        }
        case QoreBufferElementType::Decimal128: {
            qore_buffer_decimal_parse_result_t parsed;
            char context[64];
            snprintf(context, sizeof(context), "element %d", (int)index);
            if (qore_buffer_parse_decimal_value(value, parsed, context, xsink, b->decimal_precision,
                        b->decimal_scale)
                    || qore_buffer_decimal_rescale(parsed, b->decimal_precision, b->decimal_scale, context, xsink)) {
                return -1;
            }
            if (qore_buffer_node_private(b).ensureOwnedStorage(xsink)) {
                return -1;
            }
            qore_buffer_node_private(b).setDecimalStorage(index, qore_buffer_decimal_storage_from_int128(parsed.unscaled));
            break;
        }
        case QoreBufferElementType::String:
            return qore_buffer_node_private(b).setStringValue(index, value, xsink);
        default:
            assert(false);
    }
    if (b->nullable_elements) {
        qore_buffer_node_private(b).setValidityBit(index, true);
    }
    return 0;
}

int qore_buffer_node_private::takeDecimalImpl(QoreBufferNode* b, const QoreBufferNode* source,
        const size_t* indices, size_t count, const char* cancel_context, ExceptionSink* xsink) {
    assert(xsink);
    assert(b->element_type == QoreBufferElementType::Decimal128);
    assert(source->element_type == QoreBufferElementType::Decimal128);
    assert(b->decimal_precision == source->decimal_precision && b->decimal_scale == source->decimal_scale);
    assert(b->nullable_elements == source->nullable_elements);
    assert(b->length == count);
    assert(!b->isView() && !b->external_data && !b->external_device_data);
    if (!count) {
        return 0;
    }
    if (source->ensureHostStorage(xsink)) {
        return -1;
    }

    const qore_buffer_node_private src = view(source);
    qore_buffer_node_private dst(b);
    // the absolute value of each element is less than this bound
    __int128 limit = qore_buffer_decimal_pow10(b->decimal_precision);
    for (size_t i = 0; i < count; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, cancel_context)) {
            return -1;
        }
        size_t index = indices[i];
        assert(index < source->length);
        // the elements of the new buffer are valid
        if (source->nullable_elements && !src.getValidityBit(index)) {
            dst.setNull(i);
            continue;
        }
        QoreBufferDecimal128 value = src.getDecimalStorage(index);
        __int128 unscaled = qore_buffer_decimal_storage_to_int128(value);
        if (unscaled >= limit || unscaled <= -limit) {
            ValueHolder number(source->getReferencedEntry(index, xsink), xsink);
            if (*xsink || b->setEntry(i, *number, xsink)) {
                return -1;
            }
            continue;
        }
        dst.setDecimalStorage(i, value);
    }
    return 0;
}

bool QoreBufferNode::getAsBoolImpl() const {
    if (qore_get_native_semantic_policy().strictBoolean()) {
        return false;
    }
    return !empty();
}

int QoreBufferNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("%sbuffer<%s> object %p (" QLLD " element%s)",
        nullable_elements ? "nullable " : "", qore_buffer_element_type_name(element_type), this, (int64)(size()),
        size() == 1 ? "" : "s");
    return 0;
}

QoreString* QoreBufferNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

AbstractQoreNode* QoreBufferNode::realCopy() const {
    return copy();
}

bool QoreBufferNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    return is_equal_hard(v, xsink);
}

bool QoreBufferNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const QoreBufferNode* b = dynamic_cast<const QoreBufferNode*>(v);
    if (!b || element_type != b->element_type || nullable_elements != b->nullable_elements || length != b->length) {
        return false;
    }
    if (element_type == QoreBufferElementType::Decimal128
            && (decimal_precision != b->decimal_precision || decimal_scale != b->decimal_scale)) {
        return false;
    }
    if (ensureHostStorage(xsink) || b->ensureHostStorage(xsink)) {
        return false;
    }
    for (size_t i = 0; i < length; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer comparison")) {
            return false;
        }
        if (isElementNull(i) != b->isElementNull(i)) {
            return false;
        }
        if (!isElementNull(i)) {
            switch (element_type) {
                case QoreBufferElementType::Int8:
                case QoreBufferElementType::Int16:
                case QoreBufferElementType::Int32:
                case QoreBufferElementType::Int64: {
                    ValueHolder left(getReferencedEntry(i), xsink);
                    ValueHolder right(b->getReferencedEntry(i), xsink);
                    if (left->getAsBigInt() != right->getAsBigInt()) {
                        return false;
                    }
                    break;
                }
                case QoreBufferElementType::Float32:
                case QoreBufferElementType::Float64: {
                    ValueHolder left(getReferencedEntry(i), xsink);
                    ValueHolder right(b->getReferencedEntry(i), xsink);
                    if (left->getAsFloat() != right->getAsFloat()) {
                        return false;
                    }
                    break;
                }
                case QoreBufferElementType::Bool:
                    if (qore_buffer_node_private(this).getBoolBit(i) != qore_buffer_node_private(b).getBoolBit(i)) {
                        return false;
                    }
                    break;
                case QoreBufferElementType::String:
                    {
                        size_t left_physical = qore_buffer_node_private(this).physicalIndex(i);
                        size_t right_physical = qore_buffer_node_private(b).physicalIndex(i);
                        qore_buffer_node_private::StringRef left = qore_buffer_node_private::view(this)
                            .getString(left_physical);
                        qore_buffer_node_private::StringRef right = qore_buffer_node_private::view(b)
                            .getString(right_physical);
                        if (left.len != right.len || (left.len && memcmp(left.ptr, right.ptr, left.len))) {
                            return false;
                        }
                    }
                    break;
                case QoreBufferElementType::Decimal128: {
                    QoreBufferDecimal128 l = qore_buffer_node_private(this).getDecimalStorage(i);
                    QoreBufferDecimal128 r = qore_buffer_node_private(b).getDecimalStorage(i);
                    if (l.low != r.low || l.high != r.high) {
                        return false;
                    }
                    break;
                }
                default:
                    assert(false);
            }
        }
    }
    return true;
}

const char* QoreBufferNode::getTypeName() const {
    return getStaticTypeName();
}

QoreValue QoreBufferNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    needs_deref = false;
    return const_cast<QoreBufferNode*>(this);
}

QoreBufferNode* QoreBufferNode::copy(ExceptionSink* xsink) const {
    return qore_buffer_node_private(this).copy(nullable_elements, xsink);
}

QoreBufferNode* qore_buffer_node_private::copyDeviceStorageImpl(QoreBufferNode* b, bool n_nullable_elements) {

    QoreBufferNode* root = qore_buffer_node_private(b).storageRoot();
    ReferenceHolder<QoreBufferNode> rv(nullptr);
    {
        std::lock_guard<std::mutex> lock(root->storage_mutex);
        if (!root->external_device_data) {
            return nullptr;
        }
        rv = new QoreBufferNode(root->element_type, n_nullable_elements, root->length, root->external_device_data,
            root->external_device_validity, root->external_device_owner, root->null_count, root->external_device_info,
            root->external_device_copy_to_host, root->decimal_precision, root->decimal_scale);
    }
    // the view holds a reference to its root
    return b->isView() ? new QoreBufferNode(*rv, b->view_offset, b->length) : rv.release();
}

QoreBufferNode* qore_buffer_node_private::copyImpl(QoreBufferNode* b, bool n_nullable_elements, ExceptionSink* xsink) {

    assert(n_nullable_elements || !b->nullable_elements);
    if (b->ensureHostStorage(xsink)) {
        if (xsink) {
            return nullptr;
        }
        QoreBufferNode* rv = copyDeviceStorageImpl(b, n_nullable_elements);
        if (rv) {
            return rv;
        }
        // another thread made the host storage meanwhile
    }

    if (checkSize(b->element_type, n_nullable_elements, b->length, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreBufferNode> rv(b->element_type == QoreBufferElementType::Decimal128
        ? new QoreBufferNode(b->element_type, n_nullable_elements, b->length, b->decimal_precision, b->decimal_scale)
        : new QoreBufferNode(b->element_type, n_nullable_elements, b->length), nullptr);
    if (b->element_type == QoreBufferElementType::String) {
        if (qore_buffer_node_private(rv).assignStringRange(*b, 0, b->length, false, xsink)) {
            return nullptr;
        }
    } else if (b->element_type == QoreBufferElementType::Bool) {
        for (size_t i = 0; i < b->length; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer copy")) {
                return nullptr;
            }
            qore_buffer_node_private(rv).setBoolBit(i, qore_buffer_node_private(b).getBoolBit(i));
        }
    } else if (b->length) {
        size_t element_size = qore_buffer_element_storage_size(b->element_type);
        // the const getRawData() reads external storage (Arrow); the non-const form gives nullptr for it
        memcpy((*rv)->data_buffer.data(), static_cast<const QoreBufferNode*>(b)->getRawData(), b->length * element_size);
    }

    if (n_nullable_elements && b->element_type != QoreBufferElementType::String) {
        if (b->nullable_elements) {
            for (size_t i = 0; i < b->length; ++i) {
                if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer copy validity")) {
                    return nullptr;
                }
                qore_buffer_node_private(rv).setValidityBit(i, !b->isElementNull(i));
            }
        } else {
            if (b->length) {
                memset((*rv)->validity_buffer.data(), 0xff, (*rv)->validity_buffer.size());
            }
            (*rv)->null_count = 0;
        }
    }
    return rv.release();
}

const QoreTypeInfo* QoreBufferNode::getTypeInfo() const {
    return qore_get_complex_buffer_type(element_type, nullable_elements);
}

const QoreTypeInfo* QoreBufferNode::getElementTypeInfo() const {
    return qore_buffer_element_scalar_type_info(element_type, nullable_elements);
}

void* QoreBufferNode::getRawData() {
    if (!length || hasExternalStorage() || hasExternalDeviceStorage()) {
        return nullptr;
    }
    if (element_type == QoreBufferElementType::String) {
        return nullptr;
    }
    size_t physical = qore_buffer_node_private(this).physicalIndex(0);
    if (element_type == QoreBufferElementType::Bool) {
        return qore_buffer_node_private(this).dataBytes() + (physical / 8);
    }
    return qore_buffer_node_private(this).dataBytes() + (physical * qore_buffer_element_storage_size(element_type));
}

const void* QoreBufferNode::getRawData() const {
    if (!length) {
        return nullptr;
    }
    if (element_type == QoreBufferElementType::String) {
        return nullptr;
    }
    if (hasExternalDeviceStorage() && !hasHostStorage()) {
        return nullptr;
    }
    size_t physical = qore_buffer_node_private(this).physicalIndex(0);
    if (element_type == QoreBufferElementType::Bool) {
        return qore_buffer_node_private::view(this).dataBytes() + (physical / 8);
    }
    return qore_buffer_node_private::view(this).dataBytes() + (physical * qore_buffer_element_storage_size(element_type));
}

const uint8_t* QoreBufferNode::getRawValidityData() const {
    if (!nullable_elements || !length) {
        return nullptr;
    }
    if (hasExternalDeviceStorage() && !hasHostStorage()) {
        return nullptr;
    }
    const uint8_t* bytes = qore_buffer_node_private::view(this).validityBytes();
    if (!bytes) {
        return nullptr;
    }
    size_t physical = qore_buffer_node_private(this).physicalIndex(0);
    return bytes + (physical / 8);
}

size_t QoreBufferNode::getRawDataBitOffset() const {
    if (!length || element_type != QoreBufferElementType::Bool) {
        return 0;
    }
    return qore_buffer_node_private(this).physicalIndex(0) % 8;
}

size_t QoreBufferNode::getRawValidityBitOffset() const {
    if (!length || !nullable_elements) {
        return 0;
    }
    return qore_buffer_node_private(this).physicalIndex(0) % 8;
}

bool QoreBufferNode::hasExternalStorage() const {
    return qore_buffer_node_private::view(this).storageRoot()->external_data;
}

bool QoreBufferNode::hasExternalDeviceStorage() const {
    return qore_buffer_node_private::view(this).storageRoot()->external_device_data;
}

bool QoreBufferNode::hasHostStorage() const {
    const QoreBufferNode* root = qore_buffer_node_private::view(this).storageRoot();
    return !root->length || root->external_data || root->data_buffer.data();
}

int QoreBufferNode::ensureHostStorage(ExceptionSink* xsink) const {
    return qore_buffer_node_private(const_cast<QoreBufferNode*>(qore_buffer_node_private::view(this).storageRoot())).materializeDeviceStorage(xsink);
}

const void* QoreBufferNode::getDeviceData() const {
    return qore_buffer_node_private::view(this).storageRoot()->external_device_data;
}

const uint8_t* QoreBufferNode::getDeviceValidityData() const {
    return qore_buffer_node_private::view(this).storageRoot()->external_device_validity;
}

const QoreBufferDeviceInfo* QoreBufferNode::getDeviceInfo() const {
    const QoreBufferNode* root = qore_buffer_node_private::view(this).storageRoot();
    return root->external_device_data ? &root->external_device_info : nullptr;
}

bool QoreBufferNode::isElementNull(size_t index) const {
    if (index >= length || !nullable_elements) {
        return false;
    }
    return !qore_buffer_node_private(this).getValidityBit(index);
}

QoreValue QoreBufferNode::getReferencedEntry(size_t index) const {
    return getReferencedEntry(index, nullptr);
}

QoreValue QoreBufferNode::getReferencedEntry(size_t index, ExceptionSink* xsink) const {
    if (index >= length) {
        return QoreValue();
    }
    if (ensureHostStorage(xsink)) {
        return QoreValue();
    }
    if (isElementNull(index)) {
        return QoreValue();
    }

    size_t physical = qore_buffer_node_private(this).physicalIndex(index);
    switch (element_type) {
        case QoreBufferElementType::Int8: {
            int8_t v;
            memcpy(&v, qore_buffer_node_private::view(this).dataBytes() + physical, sizeof(v));
            return static_cast<int64>(v);
        }
        case QoreBufferElementType::Int16: {
            int16_t v;
            memcpy(&v, qore_buffer_node_private::view(this).dataBytes() + (physical * sizeof(v)), sizeof(v));
            return static_cast<int64>(v);
        }
        case QoreBufferElementType::Int32: {
            int32_t v;
            memcpy(&v, qore_buffer_node_private::view(this).dataBytes() + (physical * sizeof(v)), sizeof(v));
            return static_cast<int64>(v);
        }
        case QoreBufferElementType::Int64: {
            int64_t v;
            memcpy(&v, qore_buffer_node_private::view(this).dataBytes() + (physical * sizeof(v)), sizeof(v));
            return static_cast<int64>(v);
        }
        case QoreBufferElementType::Float32: {
            float v;
            memcpy(&v, qore_buffer_node_private::view(this).dataBytes() + (physical * sizeof(v)), sizeof(v));
            return static_cast<double>(v);
        }
        case QoreBufferElementType::Float64: {
            double v;
            memcpy(&v, qore_buffer_node_private::view(this).dataBytes() + (physical * sizeof(v)), sizeof(v));
            return v;
        }
        case QoreBufferElementType::Bool:
            return qore_buffer_node_private(this).getBoolBit(index);
        case QoreBufferElementType::String: {
            qore_buffer_node_private::StringRef str = qore_buffer_node_private::view(this).getString(physical);
            return QoreValue::makeStringValue(str.ptr, str.len, QCS_UTF8);
        }
        case QoreBufferElementType::Decimal128: {
            __int128 value = qore_buffer_decimal_storage_to_int128(qore_buffer_node_private(this).getDecimalStorage(index));
            return new QoreNumberNode(qore_buffer_decimal_to_string(value, decimal_scale).c_str());
        }
        default:
            assert(false);
            return QoreValue();
    }
}

int QoreBufferNode::setEntry(size_t index, QoreValue value, ExceptionSink* xsink) {
    if (!xsink) {
        return -1;
    }
    if (index >= length) {
        xsink->raiseException("BUFFER-INDEX-ERROR", "buffer<%s> index %d is out of range for buffer length " QLLD,
            qore_buffer_element_type_name(element_type), (int)index, (int64)length);
        return -1;
    }
    if (value.isNothing() || value.getType() == NT_NULL) {
        if (!nullable_elements) {
            xsink->raiseException("BUFFER-TYPE-ERROR", "cannot assign NOTHING or NULL to non-nullable buffer<%s> "
                "element %d", qore_buffer_element_type_name(element_type), (int)index);
            return -1;
        }
        if (element_type == QoreBufferElementType::String) {
            return qore_buffer_node_private(this).setStringNull(index, xsink);
        }
        if (qore_buffer_node_private(this).ensureOwnedStorage(xsink)) {
            return -1;
        }
        qore_buffer_node_private(this).setNull(index);
        return 0;
    }
    return qore_buffer_node_private(this).setValue(index, value, xsink);
}

int QoreBufferNode::fill(QoreValue value, ExceptionSink* xsink) {
    if (!xsink) {
        return -1;
    }
    if (element_type == QoreBufferElementType::String) {
        return qore_buffer_node_private(this).fillString(value, xsink);
    }
    int32_t scale = decimal_scale;
    if (element_type == QoreBufferElementType::Decimal128 && !(value.isNothing() || value.getType() == NT_NULL)) {
        qore_buffer_decimal_parse_result_t parsed;
        if (qore_buffer_parse_decimal_value(value, parsed, "fill value", xsink, decimal_precision,
                scale == QORE_BUFFER_DECIMAL128_DEFAULT_SCALE ? -1 : scale)) {
            return -1;
        }
        if (scale == QORE_BUFFER_DECIMAL128_DEFAULT_SCALE && parsed.scale > scale) {
            scale = parsed.scale;
        }
        if (qore_buffer_decimal_validate_metadata(decimal_precision, scale, xsink)) {
            return -1;
        }
    }
    if (!length) {
        decimal_scale = scale;
        return 0;
    }

    // the value is converted and checked once, in a buffer of one element; nothing can fail or stop the work after the
    // first element of this buffer is changed.  The time of the loops below is that of the allocation of the storage
    ReferenceHolder<QoreBufferNode> element(new QoreBufferNode(element_type, nullable_elements, 1, decimal_precision,
        scale), xsink);
    if (element->setEntry(0, value, xsink)
            || (length > 100 && qore_check_cancel(xsink, "buffer filled construction"))
            || qore_buffer_node_private(this).ensureOwnedStorage(xsink)) {
        return -1;
    }
    decimal_scale = scale;
    qore_buffer_node_private(this).fillElements(**element);
    return 0;
}

//! Sets \a count bits from bit \a start
static void qore_buffer_fill_bits(uint8_t* bytes, size_t start, size_t count, bool value) {
    auto set_bit = [bytes, value](size_t i) {
        uint8_t mask = uint8_t(1) << (i % 8);
        if (value) {
            bytes[i / 8] |= mask;
        } else {
            bytes[i / 8] &= ~mask;
        }
    };
    for (; count && start % 8; ++start, --count) {
        set_bit(start);
    }
    if (size_t whole = count / 8) {
        memset(bytes + start / 8, value ? 0xff : 0, whole);
        start += whole * 8;
        count -= whole * 8;
    }
    for (; count; ++start, --count) {
        set_bit(start);
    }
}

void qore_buffer_node_private::fillElementsImpl(QoreBufferNode* b, const QoreBufferNode& element) {

    assert(b->length);
    assert(element.length == 1 && !element.isView());
    assert(b->element_type == element.element_type && b->element_type != QoreBufferElementType::String);
    assert(b->nullable_elements == element.nullable_elements);
    qore_buffer_node_private dst(b);
    bool valid = !element.isElementNull(0);
    if (valid) {
        size_t start = dst.physicalIndex(0);
        if (b->element_type == QoreBufferElementType::Bool) {
            qore_buffer_fill_bits(dst.dataBytes(), start, b->length, view(&element).getBoolBit(0));
        } else {
            size_t width = qore_buffer_element_storage_size(b->element_type);
            uint8_t* p = dst.dataBytes() + start * width;
            const uint8_t* value = element.data_buffer.data();
            for (size_t i = 0; i < b->length; ++i, p += width) {
                memcpy(p, value, width);
            }
        }
    }
    if (!b->nullable_elements) {
        return;
    }
    if (b->isView()) {
        // counts the null elements of the root that are changed
        for (size_t i = 0; i < b->length; ++i) {
            dst.setValidityBit(i, valid);
        }
        return;
    }
    qore_buffer_fill_bits(dst.validityBytes(), 0, b->length, valid);
    b->null_count = valid ? 0 : static_cast<int64>(b->length);
}

QoreListNode* QoreBufferNode::toList(ExceptionSink* xsink) const {
    if (ensureHostStorage(xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(getElementTypeInfo()), xsink);
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "buffer toList")) {
            return nullptr;
        }
        rv->push(getReferencedEntry(i), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

size_t QoreBufferNode::countValid(ExceptionSink* xsink) const {
    if (!nullable_elements) {
        return length;
    }
    if (ensureHostStorage(xsink)) {
        return 0;
    }
    if (!isView()) {
        return length - static_cast<size_t>(null_count);
    }
    size_t rv = 0;
    for (size_t i = 0; i < length; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer count")) {
            return 0;
        }
        if (!isElementNull(i)) {
            ++rv;
        }
    }
    return rv;
}

int64 qore_buffer_node_private::payloadBytesImpl(const QoreBufferNode* b, size_t start, size_t count,
        ExceptionSink* xsink) {
    assert(start <= b->length);
    assert(count <= b->length - start);
    // strings are the only elements with a variable length, and their storage is always in the host's memory
    if (!count || b->element_type != QoreBufferElementType::String) {
        return 0;
    }

    const qore_buffer_node_private p = view(b);
    const size_t first = b->view_offset + start;
    const size_t end = first + count;
    if (count == p.storageRoot()->length) {
        const StringHeader* header = reinterpret_cast<const StringHeader*>(p.dataBytes());
        return static_cast<int64>(__atomic_load_n(&header->text, __ATOMIC_RELAXED));
    }
    // the lengths of a part of the elements are added, as the storage also has the strings that no element uses any
    // more; the string of a null element has no meaning
    const uint8_t* validity = b->nullable_elements && p.storageRoot()->null_count ? p.validityBytes() : nullptr;
    uint64_t rv = 0;
    for (size_t i = first; i < end; ++i) {
        if (i != first && !((i - first) % 100) && qore_check_cancel(xsink, "buffer payload size")) {
            return 0;
        }
        if (!validity || (validity[i / 8] & (uint8_t(1) << (i % 8)))) {
            rv += p.getString(i).len;
        }
    }
    return static_cast<int64>(rv);
}

QoreValue QoreBufferNode::sum(ExceptionSink* xsink) const {
    if (ensureHostStorage(xsink)) {
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::String) {
        xsink->raiseException("BUFFER-OPERATION-ERROR", "buffer<string>.sum() is not supported");
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        __int128 rv = 0;
        for (size_t i = 0; i < length; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer sum")) {
                return QoreValue();
            }
            if (isElementNull(i)) {
                continue;
            }
            if (qore_buffer_decimal_checked_add(rv,
                    qore_buffer_decimal_storage_to_int128(qore_buffer_node_private(this).getDecimalStorage(i)), decimal_precision, "sum", xsink)) {
                return QoreValue();
            }
        }
        return new QoreNumberNode(qore_buffer_decimal_to_string(rv, decimal_scale).c_str());
    }
    if (qore_buffer_element_type_is_float(element_type)) {
        double rv = 0.0;
        for (size_t i = 0; i < length; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer sum")) {
                return QoreValue();
            }
            if (isElementNull(i)) {
                continue;
            }
            ValueHolder value(getReferencedEntry(i), xsink);
            rv += value->getAsFloat();
        }
        return rv;
    }

    int64 rv = 0;
    for (size_t i = 0; i < length; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer sum")) {
            return QoreValue();
        }
        if (isElementNull(i)) {
            continue;
        }
        if (element_type == QoreBufferElementType::Bool) {
            rv += qore_buffer_node_private(this).getBoolBit(i) ? 1 : 0;
        } else {
            ValueHolder value(getReferencedEntry(i), xsink);
            rv = qore_int_add(rv, value->getAsBigInt());
        }
    }
    return rv;
}

QoreValue QoreBufferNode::mean(ExceptionSink* xsink) const {
    if (ensureHostStorage(xsink)) {
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::String) {
        xsink->raiseException("BUFFER-OPERATION-ERROR", "buffer<string>.mean() is not supported");
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        size_t count = 0;
        __int128 total = 0;
        for (size_t i = 0; i < length; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer mean")) {
                return QoreValue();
            }
            if (isElementNull(i)) {
                continue;
            }
            if (qore_buffer_decimal_checked_add(total,
                    qore_buffer_decimal_storage_to_int128(qore_buffer_node_private(this).getDecimalStorage(i)), decimal_precision, "mean", xsink)) {
                return QoreValue();
            }
            ++count;
        }
        if (!count) {
            return QoreValue();
        }
        ReferenceHolder<QoreNumberNode> sum(new QoreNumberNode(qore_buffer_decimal_to_string(total,
            decimal_scale).c_str()), xsink);
        return (*sum)->doDivideBy(static_cast<int64>(count), xsink);
    }
    size_t count = 0;
    double rv = 0.0;
    for (size_t i = 0; i < length; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer mean")) {
            return QoreValue();
        }
        if (isElementNull(i)) {
            continue;
        }
        ++count;
        if (element_type == QoreBufferElementType::Bool) {
            rv += qore_buffer_node_private(this).getBoolBit(i) ? 1.0 : 0.0;
        } else {
            ValueHolder value(getReferencedEntry(i), xsink);
            rv += value->getAsFloat();
        }
    }
    return count ? QoreValue(rv / count) : QoreValue();
}

QoreValue QoreBufferNode::min(ExceptionSink* xsink) const {
    if (ensureHostStorage(xsink)) {
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::String) {
        xsink->raiseException("BUFFER-OPERATION-ERROR", "buffer<string>.min() is not supported");
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        bool found = false;
        __int128 rv = 0;
        for (size_t i = 0; i < length; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer min")) {
                return QoreValue();
            }
            if (isElementNull(i)) {
                continue;
            }
            __int128 n = qore_buffer_decimal_storage_to_int128(qore_buffer_node_private(this).getDecimalStorage(i));
            if (!found || n < rv) {
                rv = n;
            }
            found = true;
        }
        return found ? QoreValue(new QoreNumberNode(qore_buffer_decimal_to_string(rv, decimal_scale).c_str()))
            : QoreValue();
    }
    bool found = false;
    int64 int_rv = 0;
    double float_rv = 0.0;
    bool bool_rv = true;
    for (size_t i = 0; i < length; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer min")) {
            return QoreValue();
        }
        if (isElementNull(i)) {
            continue;
        }
        switch (element_type) {
            case QoreBufferElementType::Int8:
            case QoreBufferElementType::Int16:
            case QoreBufferElementType::Int32:
            case QoreBufferElementType::Int64: {
                ValueHolder value(getReferencedEntry(i), xsink);
                int64 n = value->getAsBigInt();
                if (!found || n < int_rv) {
                    int_rv = n;
                }
                break;
            }
            case QoreBufferElementType::Float32:
            case QoreBufferElementType::Float64: {
                ValueHolder value(getReferencedEntry(i), xsink);
                double n = value->getAsFloat();
                if (!found || n < float_rv) {
                    float_rv = n;
                }
                break;
            }
            case QoreBufferElementType::Bool: {
                bool n = qore_buffer_node_private(this).getBoolBit(i);
                if (!n) {
                    bool_rv = false;
                }
                break;
            }
            default:
                assert(false);
        }
        found = true;
    }

    if (!found) {
        return QoreValue();
    }
    if (qore_buffer_element_type_is_float(element_type)) {
        return float_rv;
    }
    if (element_type == QoreBufferElementType::Bool) {
        return bool_rv;
    }
    return int_rv;
}

QoreValue QoreBufferNode::max(ExceptionSink* xsink) const {
    if (ensureHostStorage(xsink)) {
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::String) {
        xsink->raiseException("BUFFER-OPERATION-ERROR", "buffer<string>.max() is not supported");
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        bool found = false;
        __int128 rv = 0;
        for (size_t i = 0; i < length; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer max")) {
                return QoreValue();
            }
            if (isElementNull(i)) {
                continue;
            }
            __int128 n = qore_buffer_decimal_storage_to_int128(qore_buffer_node_private(this).getDecimalStorage(i));
            if (!found || n > rv) {
                rv = n;
            }
            found = true;
        }
        return found ? QoreValue(new QoreNumberNode(qore_buffer_decimal_to_string(rv, decimal_scale).c_str()))
            : QoreValue();
    }
    bool found = false;
    int64 int_rv = 0;
    double float_rv = 0.0;
    bool bool_rv = false;
    for (size_t i = 0; i < length; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer max")) {
            return QoreValue();
        }
        if (isElementNull(i)) {
            continue;
        }
        switch (element_type) {
            case QoreBufferElementType::Int8:
            case QoreBufferElementType::Int16:
            case QoreBufferElementType::Int32:
            case QoreBufferElementType::Int64: {
                ValueHolder value(getReferencedEntry(i), xsink);
                int64 n = value->getAsBigInt();
                if (!found || n > int_rv) {
                    int_rv = n;
                }
                break;
            }
            case QoreBufferElementType::Float32:
            case QoreBufferElementType::Float64: {
                ValueHolder value(getReferencedEntry(i), xsink);
                double n = value->getAsFloat();
                if (!found || n > float_rv) {
                    float_rv = n;
                }
                break;
            }
            case QoreBufferElementType::Bool: {
                bool n = qore_buffer_node_private(this).getBoolBit(i);
                if (n) {
                    bool_rv = true;
                }
                break;
            }
            default:
                assert(false);
        }
        found = true;
    }

    if (!found) {
        return QoreValue();
    }
    if (qore_buffer_element_type_is_float(element_type)) {
        return float_rv;
    }
    if (element_type == QoreBufferElementType::Bool) {
        return bool_rv;
    }
    return int_rv;
}

QoreBufferNode* QoreBufferNode::slice(size_t offset, size_t count, ExceptionSink* xsink) const {
    assert(offset <= length);
    assert(count <= length - offset);
    if (ensureHostStorage(xsink)) {
        return nullptr;
    }
    if (qore_buffer_node_private(this).checkCopySize(count, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreBufferNode> rv(element_type == QoreBufferElementType::Decimal128
        ? new QoreBufferNode(element_type, nullable_elements, count, decimal_precision, decimal_scale)
        : new QoreBufferNode(element_type, nullable_elements, count), xsink);

    if (element_type == QoreBufferElementType::String) {
        if (qore_buffer_node_private(rv).assignStringRange(*this, offset, count, false, xsink)) {
            return nullptr;
        }
        return rv.release();
    }

    if (element_type == QoreBufferElementType::Bool) {
        for (size_t i = 0; i < count; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer slice")) {
                return nullptr;
            }
            qore_buffer_node_private(rv).setBoolBit(i, qore_buffer_node_private(this).getBoolBit(offset + i));
        }
    } else if (count) {
        size_t element_size = qore_buffer_element_storage_size(element_type);
        const uint8_t* source = static_cast<const uint8_t*>(getRawData()) + (offset * element_size);
        memcpy((*rv)->data_buffer.data(), source, count * element_size);
    }

    if (nullable_elements) {
        for (size_t i = 0; i < count; ++i) {
            if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer slice validity")) {
                return nullptr;
            }
            qore_buffer_node_private(rv).setValidityBit(i, qore_buffer_node_private(this).getValidityBit(offset + i));
        }
    }
    return rv.release();
}

QoreBufferNode* QoreBufferNode::view(size_t offset, size_t count) const {
    assert(offset <= length);
    assert(count <= length - offset);
    QoreBufferNode* root = const_cast<QoreBufferNode*>(qore_buffer_node_private::view(this).storageRoot());
    return new QoreBufferNode(root, view_offset + offset, count);
}

bool qore_buffer_node_private::isUniqueForMutationImpl(QoreBufferNode* b) {

    if (b->hasExternalStorage() || b->hasExternalDeviceStorage()) {
        return false;
    }
    if (b->isView()) {
        return true;
    }

    return b->reference_count() == (b->view_ref_count.load(std::memory_order_acquire) + 1);
}

QoreBufferNode* QoreBufferNode::sliceRange(size_t start, size_t stop, ExceptionSink* xsink) const {
    assert(start < length);
    assert(stop < length);
    if (ensureHostStorage(xsink)) {
        return nullptr;
    }

    if (start <= stop) {
        return slice(start, stop - start + 1, xsink);
    }

    size_t count = start - stop + 1;
    if (qore_buffer_node_private(this).checkCopySize(count, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreBufferNode> rv(element_type == QoreBufferElementType::Decimal128
        ? new QoreBufferNode(element_type, nullable_elements, count, decimal_precision, decimal_scale)
        : new QoreBufferNode(element_type, nullable_elements, count), xsink);
    if (element_type == QoreBufferElementType::String) {
        if (qore_buffer_node_private(rv).assignStringRange(*this, start, count, true, xsink)) {
            return nullptr;
        }
        return rv.release();
    }

    for (size_t i = 0; i < count; ++i) {
        if (xsink && i && !(i % 100) && qore_check_cancel(xsink, "buffer reverse slice")) {
            return nullptr;
        }
        size_t source_index = start - i;
        if (isElementNull(source_index)) {
            qore_buffer_node_private(rv).setNull(i);
        } else {
            ValueHolder value(getReferencedEntry(source_index), xsink);
            if (rv->setEntry(i, *value, xsink)) {
                return nullptr;
            }
        }
    }
    return rv.release();
}
