/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreColumnarResult.cpp

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.
*/

#include <qore/QoreColumnarResult.h>

#include "qore/intern/QC_ColumnarResult.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/QoreAsciiCompatStringHelper.h"
#include "qore/intern/QoreBufferNodePrivate.h"
#include "qore/intern/QoreColumnarResultPrivate.h"
#include "qore/intern/QoreSandboxMemory.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <initializer_list>
#include <limits>
#include <memory>
#include <strings.h>
#include <utility>

namespace {

enum class ColumnarInferredKind {
    Unknown,
    Bool,
    Int,
    Float,
    Number,
    String,
    Date,
    Binary,
    Auto,
};

struct ColumnarShape {
    QoreColumnarColumnType column_type = QoreColumnarColumnType::Auto;
    QoreBufferElementType buffer_type = QoreBufferElementType::Invalid;
    const QoreTypeInfo* element_type = autoTypeInfo;
    bool nullable = false;
    bool dense = false;
    int32_t decimal_precision = 0;
    int32_t decimal_scale = 0;
    QoreColumnarTypeKind kind = QoreColumnarTypeKind::Auto;
    std::string time_unit;
    std::string timezone;
    //! a dense integer column whose values must be integers (not coerced as the values of a scale-0 decimal
    //! column narrowed to int64 are)
    bool exact_values = false;
};

static bool columnar_parse_decimal_metadata(const std::string& native_type, int32_t& precision, int32_t& scale);

static bool columnar_decimal_metadata_is_supported(int32_t precision, int32_t scale) {
    return precision > 0 && precision <= 38 && scale >= 0 && scale <= precision;
}

//! Returns true if a scale-0 numeric/decimal of the given precision always fits losslessly in int64.
/** \c NUMERIC(p,0) spans [-(10^p - 1), 10^p - 1]; this is contained in signed int64
    ([-2^63, 2^63 - 1], where 2^63 - 1 ≈ 9.22e18) for all values iff \c p <= 18
    (max 10^18 - 1 < 2^63 - 1).  \c p >= 19 can overflow, so such columns must remain
    decimal128.  Narrowing here keeps the columnar fetch path type-consistent with the
    scalar/row paths (Datasource::selectRow(), Table::select(), fetchColumns()), which
    already return such values as Qore \c integer.
*/
static bool columnar_decimal_narrows_to_int64(int32_t precision, int32_t scale) {
    return scale == 0 && precision >= 1 && precision <= 18;
}

static void columnar_shape_set_int64(ColumnarShape& shape) {
    shape.column_type = QoreColumnarColumnType::Int;
    shape.buffer_type = QoreBufferElementType::Int64;
    shape.kind = QoreColumnarTypeKind::Int;
    shape.element_type = bigIntTypeInfo;
    shape.dense = true;
    shape.decimal_precision = 0;
    shape.decimal_scale = 0;
}

static void columnar_shape_set_decimal128(ColumnarShape& shape, int32_t precision, int32_t scale) {
    shape.column_type = QoreColumnarColumnType::Number;
    shape.buffer_type = QoreBufferElementType::Decimal128;
    shape.kind = QoreColumnarTypeKind::Decimal128;
    shape.element_type = numberTypeInfo;
    shape.dense = true;
    shape.decimal_precision = precision > 0 ? precision : 38;
    shape.decimal_scale = scale >= 0 ? scale : 0;
}

//! Sets a dense numeric/decimal column shape, narrowing scale-0 precision<=18 columns to int64.
/** This is the single policy point for columnar numeric/decimal narrowing: every path that
    knows a column's precision and scale (native-type parsing, DBI \c desc metadata, recursive
    schema, and serialized buffers) routes its decimal shape decision through here so the
    narrowing is driver-agnostic and applied uniformly.
*/
static void columnar_shape_set_decimal(ColumnarShape& shape, int32_t precision, int32_t scale) {
    if (columnar_decimal_narrows_to_int64(precision, scale)) {
        columnar_shape_set_int64(shape);
        return;
    }
    columnar_shape_set_decimal128(shape, precision, scale);
}

static void columnar_shape_set_temporal(ColumnarShape& shape, QoreColumnarTypeKind kind,
        const char* time_unit = "us") {
    shape.column_type = QoreColumnarColumnType::Date;
    shape.buffer_type = QoreBufferElementType::Int64;
    shape.kind = kind;
    shape.element_type = dateTypeInfo;
    shape.dense = true;
    shape.time_unit = time_unit ? time_unit : "us";
}

static std::string columnar_lower_type(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
        [](unsigned char c) -> char { return static_cast<char>(qore_ascii_tolower(c)); });

    size_t begin = 0;
    while (begin < value.size() && qore_isspace(value[begin])) {
        ++begin;
    }

    size_t end = value.size();
    while (end > begin && qore_isspace(value[end - 1])) {
        --end;
    }

    value = value.substr(begin, end - begin);
    size_t paren = value.find('(');
    if (paren != std::string::npos) {
        value.resize(paren);
        while (!value.empty() && qore_isspace(value.back())) {
            value.pop_back();
        }
    }
    return value;
}

static bool columnar_type_is_one_of(const std::string& value, std::initializer_list<const char*> names) {
    for (const char* name : names) {
        if (value == name) {
            return true;
        }
    }
    return false;
}

// returns the whole string, with any NUL characters, so that a value with a NUL character is never cut to another
// valid value
static std::string columnar_get_string_value(QoreValue value) {
    if (value.getType() != NT_STRING) {
        return std::string();
    }

    QoreStringValueHelper str(value);
    return std::string(str->c_str(), str->size());
}

static std::string columnar_get_desc_string(const QoreHashNode* desc, const char* key) {
    return desc ? columnar_get_string_value(desc->getKeyValue(key)) : std::string();
}

static int64 columnar_get_desc_int(const QoreHashNode* desc, const char* key, int64 def = 0) {
    if (!desc) {
        return def;
    }

    QoreValue value = desc->getKeyValue(key);
    return value.getType() == NT_INT ? value.getAsBigInt() : def;
}

static bool columnar_get_desc_nullable(const QoreHashNode* desc) {
    if (!desc) {
        return false;
    }

    QoreValue value = desc->getKeyValue("nullable");
    return value.getType() == NT_BOOLEAN ? value.getAsBool() : false;
}

static const QoreHashNode* columnar_get_desc_column(const QoreHashNode* desc, const char* key) {
    if (!desc) {
        return nullptr;
    }

    QoreValue value = desc->getKeyValue(key);
    return value.getType() == NT_HASH ? value.get<const QoreHashNode>() : nullptr;
}

static bool columnar_shape_from_native_type(const std::string& native_type, int64 maxsize, ColumnarShape& shape) {
    std::string type = columnar_lower_type(native_type);
    if (type.empty()) {
        return false;
    }

    if (type.size() > 2 && type.compare(type.size() - 2, 2, "[]") == 0) {
        shape = {QoreColumnarColumnType::Auto, QoreBufferElementType::Invalid, autoTypeInfo, true, false};
        return true;
    }

    if (!type.empty() && type[0] == '_') {
        shape = {QoreColumnarColumnType::Auto, QoreBufferElementType::Invalid, autoTypeInfo, true, false};
        return true;
    }

    if (columnar_type_is_one_of(type, {"bool", "boolean", "bit", "sql_bit"})) {
        shape = {QoreColumnarColumnType::Bool, QoreBufferElementType::Bool, boolTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"tinyint", "int1", "sql_tinyint"})) {
        shape = {QoreColumnarColumnType::Int, QoreBufferElementType::Int8, bigIntTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"smallint", "int2", "sql_smallint"})) {
        shape = {QoreColumnarColumnType::Int, QoreBufferElementType::Int16, bigIntTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"integer", "int", "int4", "serial", "mediumint", "sql_integer"})) {
        shape = {QoreColumnarColumnType::Int, QoreBufferElementType::Int32, bigIntTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"bigint", "int8", "bigserial", "longlong", "sql_bigint"})) {
        shape = {QoreColumnarColumnType::Int, QoreBufferElementType::Int64, bigIntTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"real", "float4", "sql_real", "binary_float"})) {
        shape = {QoreColumnarColumnType::Float, QoreBufferElementType::Float32, floatTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"double", "double precision", "float8", "sql_double", "binary_double"})) {
        shape = {QoreColumnarColumnType::Float, QoreBufferElementType::Float64, floatTypeInfo, false, true};
        return true;
    }

    if (type == "float") {
        shape = {QoreColumnarColumnType::Float,
            maxsize == 4 ? QoreBufferElementType::Float32 : QoreBufferElementType::Float64,
            floatTypeInfo, false, true};
        return true;
    }

    if (columnar_type_is_one_of(type, {"numeric", "decimal", "number", "sql_numeric", "sql_decimal"})) {
        int32_t precision = 0;
        int32_t scale = 0;
        if (columnar_parse_decimal_metadata(native_type, precision, scale)
                && columnar_decimal_metadata_is_supported(precision, scale)) {
            columnar_shape_set_decimal(shape, precision, scale);
            return true;
        }
        shape = {QoreColumnarColumnType::Number, QoreBufferElementType::Invalid, numberTypeInfo, false, false};
        return true;
    }

    if (type.find("char") != std::string::npos || type.find("text") != std::string::npos
            || type.find("clob") != std::string::npos || type == "string" || type == "enum"
            || type == "set" || type == "uuid" || type == "xml") {
        shape = {QoreColumnarColumnType::String, QoreBufferElementType::String, stringTypeInfo, true, true};
        return true;
    }

    if (type == "interval" || type == "sql_interval" || type.find("interval ") == 0) {
        columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Duration);
        return true;
    }

    if (type == "date" || type == "sql_date") {
        columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Date);
        return true;
    }

    if (type.find("timestamp") != std::string::npos || type.find("datetime") != std::string::npos
            || type == "sql_timestamp" || type == "smalldatetime" || type == "datetime2"
            || type == "datetimeoffset" || type == "timestamptz") {
        columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Timestamp);
        if (type.find("time zone") != std::string::npos || type == "timestamptz"
                || type == "datetimeoffset") {
            shape.timezone = "UTC";
        }
        return true;
    }

    if (type == "time" || type == "timetz" || type == "sql_time" || type.find("time ") == 0) {
        columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Date);
        return true;
    }

    if (type.find("binary") != std::string::npos || type.find("blob") != std::string::npos
            || type == "bytea" || type == "raw" || type == "varbinary") {
        shape = {QoreColumnarColumnType::Binary, QoreBufferElementType::Invalid, binaryTypeInfo, false, false};
        return true;
    }

    if (type == "json" || type == "jsonb" || type == "geometry" || type == "geography") {
        shape = {QoreColumnarColumnType::Auto, QoreBufferElementType::Invalid, autoTypeInfo, true, false};
        return true;
    }

    return false;
}

static bool columnar_shape_from_desc(const QoreHashNode* desc, ColumnarShape& shape) {
    if (!desc) {
        return false;
    }

    if (columnar_shape_from_native_type(
            columnar_get_desc_string(desc, "native_type"), columnar_get_desc_int(desc, "maxsize"), shape)) {
        shape.nullable = shape.nullable || columnar_get_desc_nullable(desc);
        int32_t precision = static_cast<int32_t>(columnar_get_desc_int(desc, "precision", shape.decimal_precision));
        int32_t scale = static_cast<int32_t>(columnar_get_desc_int(desc, "scale", shape.decimal_scale));
        if (shape.column_type == QoreColumnarColumnType::Number
                && columnar_decimal_metadata_is_supported(precision, scale)) {
            columnar_shape_set_decimal(shape, precision, scale);
        }
        return true;
    }

    switch (columnar_get_desc_int(desc, "type", NT_NOTHING)) {
        case NT_BOOLEAN:
            shape = {QoreColumnarColumnType::Bool, QoreBufferElementType::Bool, boolTypeInfo,
                columnar_get_desc_nullable(desc), true};
            return true;
        case NT_INT:
            shape = {QoreColumnarColumnType::Int, QoreBufferElementType::Int64, bigIntTypeInfo,
                columnar_get_desc_nullable(desc), true};
            return true;
        case NT_FLOAT:
            shape = {QoreColumnarColumnType::Float, QoreBufferElementType::Float64, floatTypeInfo,
                columnar_get_desc_nullable(desc), true};
            return true;
        case NT_NUMBER:
            shape = {QoreColumnarColumnType::Number, QoreBufferElementType::Invalid, numberTypeInfo,
                columnar_get_desc_nullable(desc), false};
            return true;
        case NT_STRING:
            shape = {QoreColumnarColumnType::String, QoreBufferElementType::String, stringTypeInfo, true, true};
            return true;
        case NT_DATE:
            columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Timestamp);
            shape.nullable = columnar_get_desc_nullable(desc);
            return true;
        case NT_BINARY:
            shape = {QoreColumnarColumnType::Binary, QoreBufferElementType::Invalid, binaryTypeInfo,
                columnar_get_desc_nullable(desc), false};
            return true;
        default:
            break;
    }

    return false;
}

static ColumnarInferredKind columnar_value_kind(QoreValue value) {
    switch (value.getType()) {
        case NT_BOOLEAN:
            return ColumnarInferredKind::Bool;
        case NT_INT:
            return ColumnarInferredKind::Int;
        case NT_FLOAT:
            return ColumnarInferredKind::Float;
        case NT_NUMBER:
            return ColumnarInferredKind::Number;
        case NT_STRING:
            return ColumnarInferredKind::String;
        case NT_DATE:
            return ColumnarInferredKind::Date;
        case NT_BINARY:
            return ColumnarInferredKind::Binary;
        default:
            return ColumnarInferredKind::Auto;
    }
}

static void columnar_merge_kind(ColumnarInferredKind& current, ColumnarInferredKind value) {
    if (current == ColumnarInferredKind::Unknown) {
        current = value;
        return;
    }
    if (current == value) {
        return;
    }
    if ((current == ColumnarInferredKind::Int && value == ColumnarInferredKind::Float)
            || (current == ColumnarInferredKind::Float && value == ColumnarInferredKind::Int)) {
        current = ColumnarInferredKind::Float;
        return;
    }
    if ((current == ColumnarInferredKind::Int || current == ColumnarInferredKind::Float
            || current == ColumnarInferredKind::Number)
            && (value == ColumnarInferredKind::Int || value == ColumnarInferredKind::Float
                || value == ColumnarInferredKind::Number)) {
        current = ColumnarInferredKind::Number;
        return;
    }
    current = ColumnarInferredKind::Auto;
}

static ColumnarShape columnar_shape_from_kind(ColumnarInferredKind kind, bool nullable) {
    switch (kind) {
        case ColumnarInferredKind::Bool:
            return {QoreColumnarColumnType::Bool, QoreBufferElementType::Bool, boolTypeInfo, nullable, true};
        case ColumnarInferredKind::Int:
            return {QoreColumnarColumnType::Int, QoreBufferElementType::Int64, bigIntTypeInfo, nullable, true};
        case ColumnarInferredKind::Float:
            return {QoreColumnarColumnType::Float, QoreBufferElementType::Float64, floatTypeInfo, nullable, true};
        case ColumnarInferredKind::Number:
            return {QoreColumnarColumnType::Number, QoreBufferElementType::Invalid, numberTypeInfo, nullable, false};
        case ColumnarInferredKind::String:
            return {QoreColumnarColumnType::String, QoreBufferElementType::String, stringTypeInfo, nullable, true};
        case ColumnarInferredKind::Date:
            {
                ColumnarShape shape;
                columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Timestamp);
                shape.nullable = nullable;
                return shape;
            }
        case ColumnarInferredKind::Binary:
            return {QoreColumnarColumnType::Binary, QoreBufferElementType::Invalid, binaryTypeInfo, nullable, false};
        default:
            return {QoreColumnarColumnType::Auto, QoreBufferElementType::Invalid, autoTypeInfo, true, false};
    }
}

static bool columnar_list_has_nulls(const QoreListNode* list, ExceptionSink* xsink) {
    ConstListIterator i(list);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "columnar DBI result null scan")) {
            return true;
        }
        qore_type_t value_type = i.getValue().getType();
        if (value_type == NT_NOTHING || value_type == NT_NULL) {
            return true;
        }
    }
    return false;
}

static ColumnarShape columnar_infer_list_shape(const QoreListNode* list, ExceptionSink* xsink) {
    ColumnarInferredKind kind = ColumnarInferredKind::Unknown;
    bool nullable = false;

    ConstListIterator i(list);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "columnar DBI result inference")) {
            return columnar_shape_from_kind(ColumnarInferredKind::Auto, true);
        }

        QoreValue value = i.getValue();
        if (value.getType() == NT_NOTHING || value.getType() == NT_NULL) {
            nullable = true;
            continue;
        }
        columnar_merge_kind(kind, columnar_value_kind(value));
    }

    return columnar_shape_from_kind(kind, nullable);
}

static QoreListNode* columnar_make_typed_list(const QoreListNode* source, const QoreTypeInfo* element_type,
        bool nullable, ExceptionSink* xsink) {
    const QoreTypeInfo* ti = nullable ? qore_get_or_nothing_type(element_type) : element_type;
    if (ti == autoTypeInfo) {
        return source->listRefSelf();
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(ti), xsink);
    ConstListIterator i(source);
    while (i.next()) {
        if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "columnar DBI list conversion")) {
            return nullptr;
        }
        rv->push(i.getReferencedValue(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

//! Returns true if a string is a numeric string that a dense integer column accepts from a script
/** A numeric string is an optional sign and decimal digits, with optional leading and trailing whitespace, whose
    value fits in an int64: exactly the strings that the string-to-int conversion of \c softint and
    QoreStringNode::getAsBigInt() reads in full, without ignoring trailing characters (as in \c "1.5", \c "1e3" or
    \c "12abc") or saturating an out-of-range value.
*/
static bool columnar_string_is_integer(const QoreString& str) {
    return QoreAsciiCompatStringHelper::withText(str, [] (const char* p, size_t len) -> bool {
        char* end;
        errno = 0;
        strtoll(p, &end, 10);
        if (end == p || errno == ERANGE) {
            return false;
        }
        const char* e = p + len;
        while (end < e && qore_isspace(*end)) {
            ++end;
        }
        // a NUL character before the end of the string stops the scan, and it is not whitespace
        return end == e;
    });
}

//! Checks a non-null value given by a script for a dense integer column
/** A dense integer column built from script values accepts int, float, number and numeric string values (see
    columnar_string_is_integer()); any other value, including a boolean, raises an exception instead of being
    converted to an integer.  Called only for a value that is not an int, float or number, which the caller accepts,
    so that those values cost nothing more than in a column built by a DBI driver.

    @param value the value; not NOTHING or NULL, and not an int, float or number
    @param type the type of \a value
    @param name the column name
    @param row the row index of \a value
    @param xsink for the exception

    @return 0 if the value is accepted, -1 if an exception was raised
*/
static __attribute__((noinline, cold)) int columnar_check_script_int_value(QoreValue value, qore_type_t type,
        const char* name, size_t row, ExceptionSink* xsink) {
    // the caller accepts these types without calling this function
    assert(type != NT_INT && type != NT_FLOAT && type != NT_NUMBER);
    switch (type) {
        case NT_STRING: {
            QoreStringValueHelper str(value);
            if (columnar_string_is_integer(**str)) {
                return 0;
            }
            xsink->raiseException("COLUMNAR-RESULT-ERROR", "integer column '%s' row " QLLD " has a string that is "
                "not a decimal integer; expected int, float, number, a numeric string, NULL or NOTHING", name,
                static_cast<int64>(row));
            return -1;
        }
        default:
            xsink->raiseException("COLUMNAR-RESULT-ERROR", "integer column '%s' row " QLLD " has type '%s'; "
                "expected int, float, number, a numeric string, NULL or NOTHING", name, static_cast<int64>(row),
                value.getFullTypeName());
            return -1;
    }
}

//! Checks that a value for a dense integer column is in the range of int64, and raises an exception if not
/** Called only for a value that may be out of the range (qore#6681): a float that is out of the range or NaN, a number
    that is not zero and not a regular value below 2^63 in magnitude, and any other value that
    QoreValue::getAsBigInt() converts to \c INT64_MAX or \c INT64_MIN (it saturates); a value whose integer part is
    not in the range, or NaN, raises an exception instead of being stored as another value, and the limits themselves
    are accepted

    @param value the value; a float, number or string
    @param type the type of \a value
    @param name the column name
    @param row the row index of \a value
    @param xsink for the exception

    @return 0 if the value is in the range, -1 if an exception was raised
*/
static __attribute__((noinline, cold)) int columnar_check_int_limit(QoreValue value, qore_type_t type,
        const char* name, size_t row, ExceptionSink* xsink) {
    bool out_of_range = false;
    switch (type) {
        case NT_FLOAT:
            // called for a float only when it is out of the range or NaN
            out_of_range = true;
            break;
        case NT_NUMBER: {
            // the value truncated toward zero does not fit in int64 (also NaN and the infinities)
            const QoreNumberNode* n = value.get<const QoreNumberNode>();
            out_of_range = !mpfr_fits_intmax_p(qore_number_private::get(*n)->num, MPFR_RNDZ);
            break;
        }
        case NT_STRING: {
            QoreStringValueHelper str(value);
            QoreAsciiCompatStringHelper::withText(**str, [&out_of_range] (const char* p, size_t len) -> bool {
                errno = 0;
                strtoll(p, nullptr, 10);
                out_of_range = errno == ERANGE;
                return true;
            });
            break;
        }
        default:
            break;
    }
    if (out_of_range) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR", "integer column '%s' row " QLLD " has a value outside the "
            "range of a 64-bit integer, which the column cannot hold: %s; the column must be described as a number or "
            "decimal column", name, static_cast<int64>(row), value.getFullTypeName());
        return -1;
    }
    return 0;
}

//! Returns the values of a column list in the storage of a column of the given shape
/** @param source the column values
    @param shape the column shape
    @param name the column name, for errors
    @param script_values true if the values were given by a script (ColumnarResult::fromColumnHash(),
    ColumnarResult::fromRows() and deserialization), false if they come from a DBI driver or from an existing
    result; a value given by a script for a dense integer column is checked by columnar_check_script_int_value()
    @param xsink for errors
*/
static QoreValue columnar_make_column_value(const QoreListNode* source, const ColumnarShape& shape,
        const char* name, bool script_values, ExceptionSink* xsink) {
    if (shape.column_type == QoreColumnarColumnType::Date && shape.buffer_type == QoreBufferElementType::Int64
            && (shape.kind == QoreColumnarTypeKind::Date || shape.kind == QoreColumnarTypeKind::Timestamp
                || shape.kind == QoreColumnarTypeKind::Duration)) {
        if (qore_buffer_node_private::checkSize(QoreBufferElementType::Int64, shape.nullable,
                source ? source->size() : 0, xsink)) {
            return QoreValue();
        }
        ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(QoreBufferElementType::Int64, shape.nullable,
            source ? source->size() : 0), xsink);
        if (!source) {
            return rv.release();
        }

        ConstListIterator i(source);
        while (i.next()) {
            if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink, "dense temporal column conversion")) {
                return QoreValue();
            }

            QoreValue value = i.getValue();
            if (value.isNothing() || value.getType() == NT_NULL) {
                if (rv->setEntry(i.index(), QoreValue(), xsink)) {
                    return QoreValue();
                }
                continue;
            }
            if (value.getType() != NT_DATE) {
                xsink->raiseException("COLUMNAR-RESULT-ERROR",
                    "dense temporal column element %d has type '%s'; expected date or NOTHING",
                    static_cast<int>(i.index()), value.getTypeName());
                return QoreValue();
            }
            const DateTimeNode* dt = value.get<const DateTimeNode>();
            int64_t microseconds = shape.kind == QoreColumnarTypeKind::Duration
                ? dt->getRelativeMicroseconds() : dt->getEpochMicrosecondsUTC();
            ValueHolder dense_value(QoreValue(microseconds), xsink);
            if (rv->setEntry(i.index(), *dense_value, xsink)) {
                return QoreValue();
            }
        }
        return rv.release();
    }

    if (shape.dense) {
        if (shape.buffer_type == QoreBufferElementType::Decimal128) {
            ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(shape.buffer_type, shape.nullable, source, xsink,
                shape.decimal_precision > 0 ? shape.decimal_precision : 38, shape.decimal_scale), xsink);
            return *xsink ? QoreValue() : rv.release();
        }
        if (shape.column_type == QoreColumnarColumnType::Int && source && !shape.exact_values) {
            // a scale-0, precision<=18 numeric/decimal column narrows to int64 (see
            // columnar_decimal_narrows_to_int64()); its source list still carries the driver's
            // number/float values, so coerce each non-null element to int while building the
            // dense int64 buffer to match the scalar/row fetch paths; a value given by a script must
            // be an int, float, number or numeric string (columnar_check_script_int_value())
            if (qore_buffer_node_private::checkSize(shape.buffer_type, shape.nullable, source->size(), xsink)) {
                return QoreValue();
            }
            ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(shape.buffer_type, shape.nullable,
                source->size()), xsink);
            ConstListIterator i(source);
            while (i.next()) {
                if (i.index() && !(i.index() % 100) && qore_check_cancel(xsink,
                        "dense integer column conversion")) {
                    return QoreValue();
                }
                QoreValue value = i.getValue();
                if (!value.isInt()) {
                    qore_type_t type = value.getType();
                    if (type == NT_NOTHING || type == NT_NULL) {
                        if (rv->setEntry(i.index(), QoreValue(), xsink)) {
                            return QoreValue();
                        }
                        continue;
                    }
                    if (type != NT_INT) {
                        if (script_values && type != NT_FLOAT && type != NT_NUMBER
                                && columnar_check_script_int_value(value, type, name, i.index(), xsink)) {
                            return QoreValue();
                        }
                        // an int outside of the inline range is held in a node of its own, which setEntry() copies
                        // and which is released here (qore#6146); released only when it is not inline, as a
                        // ValueHolder would cost an out-of-line discard() call for every converted value
                        // a value outside the range of int64, or NaN, is not stored as another value (qore#6681): a
                        // string, a float and a number are converted here, with a range check that is part of the
                        // conversion, which is cheaper than getAsBigInt() (it saturates, after a type dispatch); any
                        // other value is converted by getAsBigInt(), and a saturated result (INT64_MAX or INT64_MIN)
                        // is checked
                        // an enum member is converted as its base value: getType() gives the base value's type,
                        // which is read below from the value itself (the enum member's value is borrowed)
                        if (value.isEnum()) {
                            value = value.getEnumBaseValue();
                        }
                        int64 converted;
                        if (type == NT_STRING) {
                            if (value.isShortString()) {
                                // at most 7 characters: always in the range of int64; converted as by getAsBigInt()
                                char buf[8];
                                value.getShortString(buf);
                                converted = strtoll(buf, nullptr, 10);
                            } else {
                                // converted as by QoreStringNode::getAsBigIntImpl(), without the type dispatch and
                                // the virtual call of getAsBigInt(); strtoll() saturates: the limits are checked
                                converted = QoreAsciiCompatStringHelper::withText(*value.get<const QoreStringNode>(),
                                        [] (const char* p, size_t) -> int64 {
                                    return strtoll(p, nullptr, 10);
                                });
                                if (static_cast<uint64_t>(converted)
                                        - static_cast<uint64_t>(std::numeric_limits<int64>::max()) <= 1
                                        && columnar_check_int_limit(value, type, name, i.index(), xsink)) {
                                    return QoreValue();
                                }
                            }
                        } else if (type == NT_FLOAT) {
                            double d = value.getDouble();
                            // NaN fails both comparisons; 2^63 is exact in a double
                            if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0)) {
                                columnar_check_int_limit(value, type, name, i.index(), xsink);
                                return QoreValue();
                            }
                            converted = static_cast<int64>(d);
                        } else if (type == NT_NUMBER) {
                            mpfr_srcptr num = qore_number_private::get(*value.get<const QoreNumberNode>())->num;
                            // a regular value below 2^63 in magnitude (exponent <= 63) and zero fit; NaN, the
                            // infinities and larger magnitudes (of which only -2^63 fits) are checked out of line
                            if (!mpfr_zero_p(num) && !(mpfr_regular_p(num) && mpfr_get_exp(num) <= 63)
                                    && columnar_check_int_limit(value, type, name, i.index(), xsink)) {
                                return QoreValue();
                            }
                            converted = mpfr_get_sj(num, QORE_MPFR_RNDZ);
                        } else {
                            converted = value.getAsBigInt();
                            // INT64_MAX and INT64_MIN (= INT64_MAX + 1) in one unsigned comparison
                            if (static_cast<uint64_t>(converted)
                                    - static_cast<uint64_t>(std::numeric_limits<int64>::max())
                                    <= 1 && columnar_check_int_limit(value, type, name, i.index(), xsink)) {
                                return QoreValue();
                            }
                        }
                        QoreValue int_value(converted);
                        int rc = rv->setEntry(i.index(), int_value, xsink);
                        if (!int_value.isInt()) {
                            int_value.discard(xsink);
                        }
                        if (rc) {
                            return QoreValue();
                        }
                        continue;
                    }
                }
                // an int value is stored as it is
                if (rv->setEntry(i.index(), value, xsink)) {
                    return QoreValue();
                }
            }
            return rv.release();
        }
        ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(shape.buffer_type, shape.nullable, source, xsink),
            xsink);
        return *xsink ? QoreValue() : rv.release();
    }
    return columnar_make_typed_list(source, shape.element_type, shape.nullable, xsink);
}

// the buffer errors raised while a column is built name the element only; adds the column (issue #6181)
static void columnar_add_column_to_buffer_error(const char* name, ExceptionSink* xsink) {
    QoreValue err = xsink->getExceptionErr();
    if (err.getType() != NT_STRING) {
        return;
    }
    // the error code can be held in inline short string storage, which has no QoreStringNode
    QoreStringDataHelper e(err);
    if (e == "BUFFER-RANGE-ERROR" || e == "BUFFER-TYPE-ERROR") {
        xsink->appendLastDescription(" (column '%s')", name);
    }
}

static size_t columnar_value_size(QoreValue value) {
    switch (value.getType()) {
        case NT_LIST:
            return value.get<const QoreListNode>()->size();
        case NT_BUFFER:
            return value.get<const QoreBufferNode>()->size();
        default:
            return 0;
    }
}

static QoreValue columnar_value_at(QoreValue value, size_t index, ExceptionSink* xsink) {
    switch (value.getType()) {
        case NT_LIST:
            return value.get<const QoreListNode>()->retrieveEntry(index).refSelf();
        case NT_BUFFER:
            return value.get<const QoreBufferNode>()->getReferencedEntry(index, xsink);
        default:
            return QoreValue();
    }
}

static void columnar_split_microseconds(int64_t micros, int64_t& seconds, int& microseconds) {
    seconds = micros / 1000000;
    microseconds = static_cast<int>(micros % 1000000);
    if (microseconds < 0) {
        --seconds;
        microseconds += 1000000;
    }
}

static bool columnar_schema_is_temporal(const QoreColumnarTypeDescriptor& schema) {
    return schema.kind == QoreColumnarTypeKind::Date || schema.kind == QoreColumnarTypeKind::Timestamp
        || schema.kind == QoreColumnarTypeKind::Duration;
}

static QoreValue columnar_materialized_value_at(const QoreColumnarResult::Column& column, size_t index,
        ExceptionSink* xsink) {
    if (columnar_schema_is_temporal(column.schema) && column.data.getType() == NT_BUFFER) {
        const QoreBufferNode* buffer = column.data.get<const QoreBufferNode>();
        if (buffer->getElementType() == QoreBufferElementType::Int64) {
            ValueHolder raw(buffer->getReferencedEntry(index, xsink), xsink);
            if (*xsink || raw->isNullOrNothing()) {
                return raw.release();
            }
            int64_t seconds = 0;
            int microseconds = 0;
            columnar_split_microseconds(raw->getAsBigInt(), seconds, microseconds);
            return column.schema.kind == QoreColumnarTypeKind::Duration
                ? QoreValue(DateTimeNode::makeRelative(0, 0, 0, 0, 0, seconds, microseconds))
                : QoreValue(DateTimeNode::makeAbsolute(currentTZ(), seconds, microseconds));
        }
    }
    return columnar_value_at(column.data, index, xsink);
}

static size_t columnar_mask_size(QoreValue mask, ExceptionSink* xsink) {
    switch (mask.getType()) {
        case NT_LIST:
            return mask.get<const QoreListNode>()->size();
        case NT_BUFFER: {
            const QoreBufferNode* buffer = mask.get<const QoreBufferNode>();
            if (buffer->getElementType() != QoreBufferElementType::Bool) {
                xsink->raiseException("COLUMNAR-RESULT-ERROR",
                    "row mask buffer has element type '%s'; expected buffer<bool>",
                    qore_buffer_element_type_name(buffer->getElementType()));
                return 0;
            }
            return mask.get<const QoreBufferNode>()->size();
        }
        default:
            xsink->raiseException("COLUMNAR-RESULT-ERROR",
                "row mask has type '%s'; expected list<bool> or buffer<bool>", mask.getTypeName());
            return 0;
    }
}

static bool columnar_mask_at(QoreValue mask, size_t index, ExceptionSink* xsink) {
    switch (mask.getType()) {
        case NT_LIST:
            return mask.get<const QoreListNode>()->retrieveEntry(index).getAsBool();
        case NT_BUFFER: {
            ValueHolder value(mask.get<const QoreBufferNode>()->getReferencedEntry(index, xsink), xsink);
            return !value->isNullOrNothing() && value->getAsBool();
        }
        default:
            return false;
    }
}

static size_t columnar_mask_count(QoreValue mask, ExceptionSink* xsink) {
    size_t count = 0;
    size_t size = columnar_mask_size(mask, xsink);
    if (*xsink) {
        return 0;
    }
    for (size_t i = 0; i < size; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "counting columnar row mask")) {
            return 0;
        }
        if (columnar_mask_at(mask, i, xsink)) {
            ++count;
        }
    }
    return count;
}

static QoreValue columnar_filter_value(QoreValue value, QoreValue mask, size_t selected, ExceptionSink* xsink) {
    if (value.getType() == NT_LIST) {
        const QoreListNode* source = value.get<const QoreListNode>();
        ReferenceHolder<QoreListNode> rv(new QoreListNode(source->getValueTypeInfo()), xsink);
        for (size_t i = 0; i < source->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "filtering columnar list column")) {
                return QoreValue();
            }
            if (columnar_mask_at(mask, i, xsink)) {
                rv->push(source->retrieveEntry(i).refSelf(), xsink);
                if (*xsink) {
                    return QoreValue();
                }
            }
        }
        return rv.release();
    }

    if (value.getType() == NT_BUFFER) {
        const QoreBufferNode* source = value.get<const QoreBufferNode>();
        if (source->getElementType() == QoreBufferElementType::String) {
            ReferenceHolder<QoreListNode> values(new QoreListNode(source->getElementTypeInfo()), xsink);
            for (size_t i = 0; i < source->size(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "filtering columnar string buffer column")) {
                    return QoreValue();
                }
                bool keep = columnar_mask_at(mask, i, xsink);
                if (*xsink) {
                    return QoreValue();
                }
                if (keep) {
                    QoreValue entry = source->getReferencedEntry(i, xsink);
                    if (*xsink) {
                        entry.discard(xsink);
                        return QoreValue();
                    }
                    values->push(entry, xsink);
                    if (*xsink) {
                        return QoreValue();
                    }
                }
            }
            ReferenceHolder<QoreBufferNode> rv(
                new QoreBufferNode(source->getElementType(), source->hasNullableElements(), *values, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        if (qore_buffer_node_private::checkSize(source->getElementType(), source->hasNullableElements(), selected,
                xsink)) {
            return QoreValue();
        }
        // carry the source buffer's decimal precision and scale (ignored for other element types)
        ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(source->getElementType(),
            source->hasNullableElements(), selected, source->getDecimalPrecision(), source->getDecimalScale()),
            xsink);
        if (source->getElementType() == QoreBufferElementType::Decimal128) {
            // the elements are copied without a conversion to a number and back (qore#6220)
            std::vector<size_t> indices;
            indices.reserve(selected);
            for (size_t i = 0; i < source->size(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "filtering columnar buffer column")) {
                    return QoreValue();
                }
                if (columnar_mask_at(mask, i, xsink)) {
                    indices.push_back(i);
                }
                if (*xsink) {
                    return QoreValue();
                }
            }
            assert(indices.size() == selected);
            if (qore_buffer_node_private::takeDecimalImpl(*rv, source, indices.data(), indices.size(),
                    "filtering columnar buffer column", xsink)) {
                return QoreValue();
            }
            return rv.release();
        }
        size_t out = 0;
        for (size_t i = 0; i < source->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "filtering columnar buffer column")) {
                return QoreValue();
            }
            if (columnar_mask_at(mask, i, xsink)) {
                ValueHolder value(source->getReferencedEntry(i, xsink), xsink);
                if (*xsink || rv->setEntry(out++, *value, xsink)) {
                    return QoreValue();
                }
            }
        }
        return rv.release();
    }

    assert(false);
    return QoreValue();
}

static std::vector<size_t> columnar_take_indices(const QoreListNode* indices, size_t row_count,
        ExceptionSink* xsink) {
    std::vector<size_t> rv;
    rv.reserve(indices ? indices->size() : 0);
    if (!indices) {
        return rv;
    }

    for (size_t i = 0; i < indices->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking columnar row indices")) {
            return {};
        }
        int64_t index = indices->retrieveEntry(i).getAsBigInt();
        if (index < 0 || static_cast<size_t>(index) >= row_count) {
            xsink->raiseException("COLUMNAR-RESULT-ERROR",
                "row index " QLLD " at offset " QLLD " is outside row range 0.." QLLD,
                (int64)index, static_cast<int64>(i), static_cast<int64>(row_count ? row_count - 1 : 0));
            return {};
        }
        rv.push_back(static_cast<size_t>(index));
    }
    return rv;
}

static QoreValue columnar_take_value(QoreValue value, const std::vector<size_t>& indices, ExceptionSink* xsink) {
    if (value.getType() == NT_LIST) {
        const QoreListNode* source = value.get<const QoreListNode>();
        ReferenceHolder<QoreListNode> rv(new QoreListNode(source->getValueTypeInfo()), xsink);
        for (size_t i = 0; i < indices.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "taking columnar list rows")) {
                return QoreValue();
            }
            rv->push(source->retrieveEntry(indices[i]).refSelf(), xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return rv.release();
    }

    if (value.getType() == NT_BUFFER) {
        const QoreBufferNode* source = value.get<const QoreBufferNode>();
        if (source->getElementType() == QoreBufferElementType::String) {
            ReferenceHolder<QoreListNode> values(new QoreListNode(source->getElementTypeInfo()), xsink);
            for (size_t i = 0; i < indices.size(); ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "taking columnar string buffer rows")) {
                    return QoreValue();
                }
                QoreValue entry = source->getReferencedEntry(indices[i], xsink);
                if (*xsink) {
                    entry.discard(xsink);
                    return QoreValue();
                }
                values->push(entry, xsink);
                if (*xsink) {
                    return QoreValue();
                }
            }
            ReferenceHolder<QoreBufferNode> rv(
                new QoreBufferNode(source->getElementType(), source->hasNullableElements(), *values, xsink), xsink);
            return *xsink ? QoreValue() : rv.release();
        }

        if (qore_buffer_node_private::checkSize(source->getElementType(), source->hasNullableElements(),
                indices.size(), xsink)) {
            return QoreValue();
        }
        // carry the source buffer's decimal precision and scale (ignored for other element types)
        ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(source->getElementType(),
            source->hasNullableElements(), indices.size(), source->getDecimalPrecision(),
            source->getDecimalScale()), xsink);
        if (source->getElementType() == QoreBufferElementType::Decimal128) {
            // the elements are copied without a conversion to a number and back (qore#6220)
            if (qore_buffer_node_private::takeDecimalImpl(*rv, source, indices.data(), indices.size(),
                    "taking columnar buffer rows", xsink)) {
                return QoreValue();
            }
            return rv.release();
        }
        for (size_t i = 0; i < indices.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "taking columnar buffer rows")) {
                return QoreValue();
            }
            ValueHolder entry(source->getReferencedEntry(indices[i], xsink), xsink);
            if (*xsink || rv->setEntry(i, *entry, xsink)) {
                return QoreValue();
            }
        }
        return rv.release();
    }

    assert(false);
    return QoreValue();
}

static QoreValue columnar_slice_value(QoreValue value, size_t offset, size_t count, ExceptionSink* xsink) {
    if (value.getType() == NT_LIST) {
        const QoreListNode* source = value.get<const QoreListNode>();
        ReferenceHolder<QoreListNode> rv(new QoreListNode(source->getValueTypeInfo()), xsink);
        size_t end = offset + count;
        for (size_t i = offset; i < end; ++i) {
            if (i != offset && !((i - offset) % 100) && qore_check_cancel(xsink, "slicing columnar list column")) {
                return QoreValue();
            }
            rv->push(source->retrieveEntry(i).refSelf(), xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return rv.release();
    }

    if (value.getType() == NT_BUFFER) {
        return value.get<const QoreBufferNode>()->view(offset, count);
    }

    assert(false);
    return QoreValue();
}

static bool columnar_value_is_null(QoreValue value, size_t index, ExceptionSink* xsink) {
    switch (value.getType()) {
        case NT_LIST:
            return value.get<const QoreListNode>()->retrieveEntry(index).isNullOrNothing();
        case NT_BUFFER:
            return value.get<const QoreBufferNode>()->isElementNull(index);
        default:
            assert(false);
            return true;
    }
}

static bool columnar_mask_op_is_and(const char* op, ExceptionSink* xsink) {
    if (!op) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR",
            "unsupported row-mask operator '<null>'; expected '&&' or '||'");
        return false;
    }
    if (!strcmp(op, "&&") || !strcasecmp(op, "AND")) {
        return true;
    }
    if (!strcmp(op, "||") || !strcasecmp(op, "OR")) {
        return false;
    }
    xsink->raiseException("COLUMNAR-RESULT-ERROR",
        "unsupported row-mask operator '%s'; expected '&&' or '||'", op);
    return false;
}

static bool columnar_string_predicate_matches(QoreValue raw_value, const char* op, const QoreString& needle,
        bool ignore_case, ExceptionSink* xsink) {
    if (raw_value.isNullOrNothing()) {
        return false;
    }

    QoreStringValueHelper raw(raw_value, QCS_UTF8, xsink);
    if (*xsink) {
        return false;
    }

    QoreString haystack(**raw);
    QoreString needle_value(needle);
    if (ignore_case) {
        haystack.toupr();
        needle_value.toupr();
    }

    if (!strcmp(op, "contains")) {
        return haystack.bindex(needle_value) >= 0;
    }
    if (!strcmp(op, "starts-with")) {
        return haystack.startsWith(std::string(needle_value.c_str(), needle_value.size()));
    }
    if (!strcmp(op, "ends-with")) {
        return haystack.endsWith(std::string(needle_value.c_str(), needle_value.size()));
    }

    xsink->raiseException("COLUMNAR-RESULT-ERROR",
        "unsupported string predicate '%s'; expected contains, starts-with, or ends-with", op);
    return false;
}

static QoreColumnarColumnType columnar_type_from_buffer(QoreBufferElementType buffer_type) {
    if (qore_buffer_element_type_is_integer(buffer_type)) {
        return QoreColumnarColumnType::Int;
    }
    if (qore_buffer_element_type_is_float(buffer_type)) {
        return QoreColumnarColumnType::Float;
    }
    if (buffer_type == QoreBufferElementType::Bool) {
        return QoreColumnarColumnType::Bool;
    }
    if (buffer_type == QoreBufferElementType::String) {
        return QoreColumnarColumnType::String;
    }
    if (buffer_type == QoreBufferElementType::Decimal128) {
        return QoreColumnarColumnType::Number;
    }
    return QoreColumnarColumnType::Auto;
}

static QoreColumnarTypeKind columnar_kind_from_flat_type(QoreColumnarColumnType type) {
    switch (type) {
        case QoreColumnarColumnType::Bool:
            return QoreColumnarTypeKind::Bool;
        case QoreColumnarColumnType::Int:
            return QoreColumnarTypeKind::Int;
        case QoreColumnarColumnType::Float:
            return QoreColumnarTypeKind::Float;
        case QoreColumnarColumnType::Number:
            return QoreColumnarTypeKind::Number;
        case QoreColumnarColumnType::String:
            return QoreColumnarTypeKind::String;
        case QoreColumnarColumnType::Date:
            return QoreColumnarTypeKind::Date;
        case QoreColumnarColumnType::Binary:
            return QoreColumnarTypeKind::Binary;
        case QoreColumnarColumnType::Auto:
        default:
            return QoreColumnarTypeKind::Auto;
    }
}

static QoreColumnarColumnType columnar_flat_type_from_kind(QoreColumnarTypeKind kind) {
    switch (kind) {
        case QoreColumnarTypeKind::Bool:
            return QoreColumnarColumnType::Bool;
        case QoreColumnarTypeKind::Int:
            return QoreColumnarColumnType::Int;
        case QoreColumnarTypeKind::Float:
            return QoreColumnarColumnType::Float;
        case QoreColumnarTypeKind::Number:
        case QoreColumnarTypeKind::Decimal128:
            return QoreColumnarColumnType::Number;
        case QoreColumnarTypeKind::String:
            return QoreColumnarColumnType::String;
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
        case QoreColumnarTypeKind::Duration:
            return QoreColumnarColumnType::Date;
        case QoreColumnarTypeKind::Binary:
            return QoreColumnarColumnType::Binary;
        case QoreColumnarTypeKind::Auto:
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList:
        case QoreColumnarTypeKind::Struct:
        case QoreColumnarTypeKind::Map:
        case QoreColumnarTypeKind::Dictionary:
        default:
            return QoreColumnarColumnType::Auto;
    }
}

static bool columnar_type_kind_from_name(const std::string& value, QoreColumnarTypeKind& kind) {
    std::string type = columnar_lower_type(value);
    if (type == "bool" || type == "boolean") {
        kind = QoreColumnarTypeKind::Bool;
    } else if (type == "int" || type == "integer") {
        kind = QoreColumnarTypeKind::Int;
    } else if (type == "float" || type == "double") {
        kind = QoreColumnarTypeKind::Float;
    } else if (type == "number" || type == "numeric" || type == "decimal") {
        kind = QoreColumnarTypeKind::Number;
    } else if (type == "string" || type == "utf8" || type == "large_utf8") {
        kind = QoreColumnarTypeKind::String;
    } else if (type == "date") {
        kind = QoreColumnarTypeKind::Date;
    } else if (type == "binary" || type == "large_binary" || type == "fixed_size_binary") {
        kind = QoreColumnarTypeKind::Binary;
    } else if (type == "timestamp") {
        kind = QoreColumnarTypeKind::Timestamp;
    } else if (type == "duration") {
        kind = QoreColumnarTypeKind::Duration;
    } else if (type == "decimal128") {
        kind = QoreColumnarTypeKind::Decimal128;
    } else if (type == "list") {
        kind = QoreColumnarTypeKind::List;
    } else if (type == "large_list") {
        kind = QoreColumnarTypeKind::LargeList;
    } else if (type == "fixed_size_list") {
        kind = QoreColumnarTypeKind::FixedSizeList;
    } else if (type == "struct") {
        kind = QoreColumnarTypeKind::Struct;
    } else if (type == "map") {
        kind = QoreColumnarTypeKind::Map;
    } else if (type == "dictionary") {
        kind = QoreColumnarTypeKind::Dictionary;
    } else if (type == "auto") {
        kind = QoreColumnarTypeKind::Auto;
    } else {
        return false;
    }
    return true;
}

static QoreColumnarTypeDescriptor columnar_descriptor_from_flat(QoreColumnarColumnType column_type,
        QoreBufferElementType buffer_type, bool nullable, const char* native_type) {
    QoreColumnarTypeDescriptor schema;
    schema.kind = columnar_kind_from_flat_type(column_type);
    schema.column_type = column_type;
    schema.buffer_type = buffer_type;
    schema.nullable = nullable;
    schema.native_type = native_type ? native_type : "";
    if (buffer_type == QoreBufferElementType::Decimal128) {
        schema.kind = QoreColumnarTypeKind::Decimal128;
        schema.column_type = QoreColumnarColumnType::Number;
        schema.precision = 38;
        schema.scale = 0;
    } else if (column_type == QoreColumnarColumnType::Date
            && buffer_type == QoreBufferElementType::Int64) {
        schema.time_unit = "us";
    }
    return schema;
}

static QoreColumnarTypeDescriptor columnar_descriptor_from_shape(const ColumnarShape& shape,
        const char* native_type) {
    QoreColumnarTypeDescriptor schema =
        columnar_descriptor_from_flat(shape.column_type, shape.buffer_type, shape.nullable, native_type);
    if (shape.kind != QoreColumnarTypeKind::Auto) {
        schema.kind = shape.kind;
        schema.column_type = columnar_flat_type_from_kind(shape.kind);
    }
    if (shape.buffer_type == QoreBufferElementType::Decimal128) {
        schema.kind = QoreColumnarTypeKind::Decimal128;
        schema.column_type = QoreColumnarColumnType::Number;
        schema.precision = shape.decimal_precision > 0 ? shape.decimal_precision : 38;
        schema.scale = shape.decimal_scale;
    }
    if (shape.kind == QoreColumnarTypeKind::Date || shape.kind == QoreColumnarTypeKind::Timestamp
            || shape.kind == QoreColumnarTypeKind::Duration) {
        schema.column_type = QoreColumnarColumnType::Date;
        schema.buffer_type = QoreBufferElementType::Int64;
        schema.time_unit = shape.time_unit.empty() ? "us" : shape.time_unit;
        schema.timezone = shape.timezone;
    }
    return schema;
}

static bool columnar_parse_decimal_metadata(const std::string& native_type, int32_t& precision, int32_t& scale) {
    std::string type = columnar_lower_type(native_type);
    if (type.find("decimal") == std::string::npos && type.find("numeric") == std::string::npos
            && type.find("number") == std::string::npos) {
        return false;
    }

    size_t open = native_type.find('(');
    size_t comma = native_type.find(',', open == std::string::npos ? 0 : open + 1);
    size_t close = native_type.find(')', comma == std::string::npos ? 0 : comma + 1);
    if (open == std::string::npos || comma == std::string::npos || close == std::string::npos) {
        return false;
    }

    precision = static_cast<int32_t>(std::strtol(native_type.substr(open + 1, comma - open - 1).c_str(), nullptr, 10));
    scale = static_cast<int32_t>(std::strtol(native_type.substr(comma + 1, close - comma - 1).c_str(), nullptr, 10));
    return precision > 0 && scale >= 0;
}

//! The maximum nesting depth of a column schema (the top-level schema has depth 0), as for Arrow IPC data
/** Schemas are parsed, checked, exported and serialized recursively, and a schema can come from untrusted data
    (qore#6214).
*/
static constexpr unsigned COLUMNAR_MAX_SCHEMA_DEPTH = 64;

//! The flags of QoreColumnarResult::addColumnIntern()
enum : int {
    //! a list column whose schema describes dense storage is converted to a buffer
    COLUMNAR_ADD_CONVERT = (1 << 0),
    //! the schema is checked against the data (columnar_check_column())
    COLUMNAR_ADD_CHECK = (1 << 1),
    //! a declared buffer type or decimal precision and scale that the storage does not have is an error instead of
    //! being completed from the storage
    COLUMNAR_ADD_STRICT = (1 << 2),
    //! the values of a list column converted to a buffer were given by a script and are checked (see
    //! columnar_make_column_value())
    COLUMNAR_ADD_SCRIPT_VALUES = (1 << 3),
};

static bool columnar_kind_is_temporal(QoreColumnarTypeKind kind) {
    return kind == QoreColumnarTypeKind::Date || kind == QoreColumnarTypeKind::Timestamp
        || kind == QoreColumnarTypeKind::Duration;
}

//! Returns true if a column or value of the given kind can be stored in a buffer with the given element type
/** These are the combinations that the library produces: the buffer type of each scalar kind, buffer<int64> for a
    temporal kind (its values in microseconds), buffer<decimal128> for decimal128, and, for a dictionary, the buffer
    type of its value kind.  A number, binary, list, struct or map column is always a list.
*/
static bool columnar_kind_accepts_buffer(const QoreColumnarTypeDescriptor& schema, QoreBufferElementType type) {
    switch (schema.kind) {
        case QoreColumnarTypeKind::Bool:
            return type == QoreBufferElementType::Bool;
        case QoreColumnarTypeKind::Int:
            return qore_buffer_element_type_is_integer(type);
        case QoreColumnarTypeKind::Float:
            return qore_buffer_element_type_is_float(type);
        case QoreColumnarTypeKind::String:
            return type == QoreBufferElementType::String;
        case QoreColumnarTypeKind::Decimal128:
            return type == QoreBufferElementType::Decimal128;
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
        case QoreColumnarTypeKind::Duration:
            return type == QoreBufferElementType::Int64;
        case QoreColumnarTypeKind::Dictionary:
            // the values of a dictionary column are decoded; without a value kind, any scalar buffer is accepted
            return schema.children.empty() || columnar_kind_accepts_buffer(schema.children[0], type);
        case QoreColumnarTypeKind::Auto:
            // completed from the buffer type by the caller
            return true;
        default:
            return false;
    }
}

//! Returns the names of the value types that a list value of the given kind can have, for error messages
static const char* columnar_kind_value_types(QoreColumnarTypeKind kind) {
    switch (kind) {
        case QoreColumnarTypeKind::Bool:
            return "bool";
        case QoreColumnarTypeKind::Int:
            return "int, or number with no fractional part";
        case QoreColumnarTypeKind::Float:
            return "float or int";
        case QoreColumnarTypeKind::Number:
            return "number, int, float or string";
        case QoreColumnarTypeKind::Decimal128:
            return "number, int or float";
        case QoreColumnarTypeKind::String:
            return "string";
        case QoreColumnarTypeKind::Binary:
            return "binary";
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
        case QoreColumnarTypeKind::Duration:
            return "date";
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList:
            return "list";
        case QoreColumnarTypeKind::Struct:
        case QoreColumnarTypeKind::Map:
            return "hash";
        default:
            return "any type";
    }
}

//! Returns true if a value that is not NOTHING or NULL can be a value of the given kind in a list
/** The value types are the ones that the library produces for each kind: the values of the drivers and of an
    Arrow import (an unsigned 64-bit integer too big for an int is a number, a numeric value can be a string) and of
    fromColumnHash() inference.
*/
static bool columnar_value_type_matches_kind(qore_type_t type, QoreColumnarTypeKind kind) {
    switch (kind) {
        case QoreColumnarTypeKind::Bool:
            return type == NT_BOOLEAN;
        case QoreColumnarTypeKind::Int:
            return type == NT_INT || type == NT_NUMBER;
        case QoreColumnarTypeKind::Float:
            return type == NT_FLOAT || type == NT_INT;
        case QoreColumnarTypeKind::Number:
            return type == NT_NUMBER || type == NT_INT || type == NT_FLOAT || type == NT_STRING;
        case QoreColumnarTypeKind::Decimal128:
            return type == NT_NUMBER || type == NT_INT || type == NT_FLOAT;
        case QoreColumnarTypeKind::String:
            return type == NT_STRING;
        case QoreColumnarTypeKind::Binary:
            return type == NT_BINARY;
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
        case QoreColumnarTypeKind::Duration:
            return type == NT_DATE;
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList:
            return type == NT_LIST;
        case QoreColumnarTypeKind::Struct:
        case QoreColumnarTypeKind::Map:
            return type == NT_HASH;
        default:
            return true;
    }
}

//! Returns the type of a value, reading the type of a node inline
static inline qore_type_t columnar_value_type(const QoreValue& value) {
    if (value.isPointer()) {
        const AbstractQoreNode* n = value.getPtr();
        if (n) {
            return n->getType();
        }
    }
    return value.getType();
}

//! Checks the parts of a schema that do not depend on the data: time units, decimal parameters and sizes
static int columnar_check_descriptor(const char* name, const QoreColumnarTypeDescriptor& schema, const char* err,
        ExceptionSink* xsink, unsigned depth = 0) {
    if (depth > COLUMNAR_MAX_SCHEMA_DEPTH) {
        xsink->raiseException(err, "column '%s' schema is nested more than %u levels deep", name,
            COLUMNAR_MAX_SCHEMA_DEPTH);
        return -1;
    }
    // a date column can also be in days, as an Arrow date32 column
    if (columnar_kind_is_temporal(schema.kind) && !schema.time_unit.empty() && schema.time_unit != "s"
            && schema.time_unit != "ms" && schema.time_unit != "us" && schema.time_unit != "ns"
            && (schema.kind != QoreColumnarTypeKind::Date || schema.time_unit != "day")) {
        xsink->raiseException(err, "column '%s' %s schema has time unit '%s'; expected s, ms, us or ns%s", name,
            qore_columnar_type_kind_name(schema.kind), schema.time_unit.c_str(),
            schema.kind == QoreColumnarTypeKind::Date ? " (or day)" : "");
        return -1;
    }
    if (schema.kind == QoreColumnarTypeKind::Decimal128
            && !columnar_decimal_metadata_is_supported(schema.precision, schema.scale)) {
        xsink->raiseException(err, "column '%s' decimal128 schema requires precision 1..38 and scale 0..precision; "
            "got precision %d, scale %d", name, schema.precision, schema.scale);
        return -1;
    }
    if (schema.kind == QoreColumnarTypeKind::FixedSizeList && schema.fixed_size <= 0) {
        xsink->raiseException(err, "column '%s' fixed_size_list schema requires a positive fixed_size; got %d", name,
            schema.fixed_size);
        return -1;
    }
    if (schema.fixed_size < 0) {
        xsink->raiseException(err, "column '%s' %s schema has negative fixed_size %d", name,
            qore_columnar_type_kind_name(schema.kind), schema.fixed_size);
        return -1;
    }
    for (size_t i = 0; i < schema.children.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking columnar schema children")) {
            return -1;
        }
        if (columnar_check_descriptor(name, schema.children[i], err, xsink, depth + 1)) {
            return -1;
        }
    }
    return 0;
}

//! The maximum number of padding elements of the null values of a column with a fixed size beyond the number of
//! elements of its other values
static constexpr size_t COLUMNAR_MAX_FIXED_SIZE_NULL_PADDING = 1 << 24;

//! The state of the check of the values of a column
struct ColumnarCheckState {
    //! the number of null and other values of a child or column schema with a fixed size
    struct FixedSizeCount {
        const QoreColumnarTypeDescriptor* schema;
        size_t nulls;
        size_t values;
    };
    std::vector<FixedSizeCount> fixed_size_counts;

    void count(const QoreColumnarTypeDescriptor& schema, bool is_null) {
        for (FixedSizeCount& c : fixed_size_counts) {
            if (c.schema == &schema) {
                ++(is_null ? c.nulls : c.values);
                return;
            }
        }
        fixed_size_counts.push_back({&schema, is_null ? (size_t)1 : 0, is_null ? 0 : (size_t)1});
    }

    //! raises an exception if the null values of a schema with a fixed size need more padding than the data holds
    /** Every value of a fixed-size list or binary column, null or not, has \c fixed_size elements in Arrow storage;
        the padding of the null values is bounded by the size of the other values.
    */
    int checkFixedSizes(const char* name, const char* err, ExceptionSink* xsink) const {
        for (const FixedSizeCount& c : fixed_size_counts) {
            size_t fixed_size = static_cast<size_t>(c.schema->fixed_size);
            if (c.nulls > c.values && c.nulls > COLUMNAR_MAX_FIXED_SIZE_NULL_PADDING / fixed_size) {
                xsink->raiseException(err, "column '%s' %s schema with fixed_size %d has " QLLD " null values and "
                    QLLD " other values; the null values of a column with a fixed size can have at most as many "
                    "elements as the other values or " QLLD, name, qore_columnar_type_kind_name(c.schema->kind),
                    c.schema->fixed_size, (int64)c.nulls, (int64)c.values,
                    (int64)COLUMNAR_MAX_FIXED_SIZE_NULL_PADDING);
                return -1;
            }
        }
        return 0;
    }
};

//! Returns true if a number value has no fractional part
static bool columnar_number_is_integral(const QoreValue& value) {
    return mpfr_integer_p(qore_number_private::get(*value.get<const QoreNumberNode>())->num);
}

static int columnar_check_value(const char* name, QoreColumnarTypeDescriptor& schema, QoreValue value, size_t row,
        bool nested, ColumnarCheckState& st, const char* err, ExceptionSink* xsink);

//! Checks the values of a list against a schema; a NOTHING or NULL value makes the schema nullable
static int columnar_check_list_values(const char* name, QoreColumnarTypeDescriptor& schema, const QoreListNode* list,
        size_t row, bool top_level, ColumnarCheckState& st, const char* err,
        ExceptionSink* xsink) {
    // the values are read directly, as this is the only part of the check whose cost depends on the size of the data
    const qore_list_private* lp = qore_list_private::get(list);
    const QoreValue* entry = lp->entry;
    size_t length = lp->length;

    // the kind of the values, without children to check them against: only the value type is checked
    const QoreColumnarTypeDescriptor* value_schema = &schema;
    while (value_schema->kind == QoreColumnarTypeKind::Dictionary && !value_schema->children.empty()) {
        value_schema = &value_schema->children[0];
    }
    QoreColumnarTypeKind kind = value_schema->kind;
    bool scalar;
    switch (kind) {
        case QoreColumnarTypeKind::Auto:
        case QoreColumnarTypeKind::Dictionary:
            scalar = value_schema->children.empty();
            break;
        case QoreColumnarTypeKind::Binary:
            scalar = value_schema->fixed_size <= 0;
            break;
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList:
        case QoreColumnarTypeKind::Struct:
        case QoreColumnarTypeKind::Map:
            scalar = false;
            break;
        default:
            scalar = true;
            break;
    }

    if (scalar) {
        bool any = kind == QoreColumnarTypeKind::Auto || kind == QoreColumnarTypeKind::Dictionary;
        bool nullable = false;
        for (size_t i = 0; i < length; ++i) {
            if (i && !(i % 1024) && qore_check_cancel(xsink, "checking columnar values")) {
                return -1;
            }
            qore_type_t type = columnar_value_type(entry[i]);
            if (type == NT_NOTHING || type == NT_NULL) {
                nullable = true;
                continue;
            }
            if (!any && (!columnar_value_type_matches_kind(type, kind)
                    || (type == NT_NUMBER && kind == QoreColumnarTypeKind::Int
                        && !columnar_number_is_integral(entry[i])))) {
                // raises the exception
                return columnar_check_value(name, schema, entry[i], top_level ? i : row, !top_level, st, err, xsink);
            }
        }
        if (nullable) {
            schema.nullable = true;
        }
        return 0;
    }

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 1024) && qore_check_cancel(xsink, "checking columnar values")) {
            return -1;
        }
        if (columnar_check_value(name, schema, entry[i], top_level ? i : row, !top_level, st, err, xsink)) {
            return -1;
        }
    }
    return 0;
}

//! Checks one value against a schema, and the values in it against the child schemas
static int columnar_check_value(const char* name, QoreColumnarTypeDescriptor& schema, QoreValue value, size_t row,
        bool nested, ColumnarCheckState& st, const char* err, ExceptionSink* xsink) {
    qore_type_t type = columnar_value_type(value);
    bool is_null = type == NT_NOTHING || type == NT_NULL;
    // the values of a column with a fixed size are counted to bound the padding of its null values
    if (schema.fixed_size > 0 && (schema.kind == QoreColumnarTypeKind::FixedSizeList
            || schema.kind == QoreColumnarTypeKind::Binary)) {
        st.count(schema, is_null);
    }
    if (is_null) {
        schema.nullable = true;
        return 0;
    }
    QoreColumnarTypeKind kind = schema.kind;
    if (kind == QoreColumnarTypeKind::Dictionary) {
        // a dictionary value is a value of its value kind
        return schema.children.empty() ? 0
            : columnar_check_value(name, schema.children[0], value, row, nested, st, err, xsink);
    }
    if (type == NT_NUMBER && kind == QoreColumnarTypeKind::Int && !columnar_number_is_integral(value)) {
        xsink->raiseException(err, "column '%s' row " QLLD " has a number with a fractional part in an int %s", name,
            (int64)row, nested ? "child" : "column");
        return -1;
    }
    if (!columnar_value_type_matches_kind(type, kind)) {
        if (!nested) {
            xsink->raiseException(err, "column '%s' row " QLLD " has a value of type '%s'; a %s value must be %s",
                name, (int64)row, value.getTypeName(), qore_columnar_type_kind_name(kind),
                columnar_kind_value_types(kind));
        } else {
            xsink->raiseException(err, "column '%s' row " QLLD " child '%s' has a value of type '%s'; "
                "a %s value must be %s", name, (int64)row, schema.name.empty() ? "item" : schema.name.c_str(),
                value.getTypeName(),
                qore_columnar_type_kind_name(kind), columnar_kind_value_types(kind));
        }
        return -1;
    }
    switch (kind) {
        case QoreColumnarTypeKind::Binary:
            if (schema.fixed_size > 0 && value.get<const BinaryNode>()->size() != (size_t)schema.fixed_size) {
                xsink->raiseException(err, "column '%s' row " QLLD " has a binary value of " QLLD " bytes; the "
                    "schema has fixed_size %d", name, (int64)row, (int64)value.get<const BinaryNode>()->size(),
                    schema.fixed_size);
                return -1;
            }
            return 0;
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList: {
            const QoreListNode* l = value.get<const QoreListNode>();
            if (kind == QoreColumnarTypeKind::FixedSizeList && l->size() != (size_t)schema.fixed_size) {
                xsink->raiseException(err, "column '%s' row " QLLD " has a list of " QLLD " elements; the "
                    "fixed_size_list schema has fixed_size %d", name, (int64)row, (int64)l->size(),
                    schema.fixed_size);
                return -1;
            }
            return schema.children.empty() ? 0
                : columnar_check_list_values(name, schema.children[0], l, row, false, st, err, xsink);
        }
        case QoreColumnarTypeKind::Struct: {
            const QoreHashNode* h = value.get<const QoreHashNode>();
            for (QoreColumnarTypeDescriptor& child : schema.children) {
                if (child.name.empty()) {
                    continue;
                }
                if (columnar_check_value(name, child, h->getKeyValue(child.name.c_str()), row, true, st, err, xsink)) {
                    return -1;
                }
            }
            return 0;
        }
        case QoreColumnarTypeKind::Map: {
            if (schema.children.size() < 2) {
                return 0;
            }
            ConstHashIterator hi(value.get<const QoreHashNode>());
            size_t n = 0;
            while (hi.next()) {
                if (n && !(n % 100) && qore_check_cancel(xsink, "checking columnar map values")) {
                    return -1;
                }
                ++n;
                if (columnar_check_value(name, schema.children[1], hi.get(), row, true, st, err, xsink)) {
                    return -1;
                }
            }
            return 0;
        }
        default:
            return 0;
    }
}

//! Checks a column schema against the column data and completes it from the data
/** Every entry point that accepts a schema calls this, so that no result has a schema that its data contradicts:
    the kind must be one that the storage can hold (columnar_kind_accepts_buffer() for a buffer, and for a list the
    kind of each value: columnar_value_type_matches_kind(), checked recursively against the child schemas).

    The schema is completed from the data: a NOTHING or NULL value or a buffer with nullable elements makes it
    nullable, a buffer column gets the buffer type of its buffer (and the precision and scale of a decimal buffer),
    and a buffer column with no kind gets the kind of its buffer type.  With \a strict, a declared buffer type,
    precision or scale that differs from the storage is an error instead.

    The cost is constant for a buffer column; a list column is scanned once.
*/
static int columnar_check_column(const char* name, QoreColumnarTypeDescriptor& schema, QoreValue data, bool strict,
        const char* err, ExceptionSink* xsink) {
    // the decimal parameters of a decimal buffer column are completed from the buffer before the schema is checked
    if (!strict && data.getType() == NT_BUFFER && schema.kind == QoreColumnarTypeKind::Decimal128) {
        const QoreBufferNode* buffer = data.get<const QoreBufferNode>();
        if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
            schema.precision = buffer->getDecimalPrecision();
            schema.scale = buffer->getDecimalScale();
        }
    }
    if (columnar_check_descriptor(name, schema, err, xsink)) {
        return -1;
    }

    if (data.getType() == NT_BUFFER) {
        const QoreBufferNode* buffer = data.get<const QoreBufferNode>();
        QoreBufferElementType type = buffer->getElementType();
        if (schema.buffer_type != QoreBufferElementType::Invalid && schema.buffer_type != type) {
            if (strict) {
                xsink->raiseException(err, "column '%s' schema has buffer type '%s', but its data is a buffer<%s>",
                    name, qore_buffer_element_type_name(schema.buffer_type), qore_buffer_element_type_name(type));
                return -1;
            }
        }
        if (!columnar_kind_accepts_buffer(schema, type)) {
            xsink->raiseException(err, "column '%s' has kind '%s', which cannot be stored in its buffer<%s> data",
                name, qore_columnar_type_kind_name(schema.kind), qore_buffer_element_type_name(type));
            return -1;
        }
        schema.buffer_type = type;
        if (schema.kind == QoreColumnarTypeKind::Auto) {
            schema.kind = columnar_kind_from_flat_type(columnar_type_from_buffer(type));
            if (type == QoreBufferElementType::Decimal128) {
                schema.kind = QoreColumnarTypeKind::Decimal128;
            }
        }
        if (type == QoreBufferElementType::Decimal128) {
            int32_t precision = buffer->getDecimalPrecision();
            int32_t scale = buffer->getDecimalScale();
            if (strict && (schema.precision != precision || schema.scale != scale)) {
                xsink->raiseException(err, "column '%s' schema has decimal precision %d and scale %d, but its data "
                    "is a buffer<decimal128> with precision %d and scale %d", name, schema.precision, schema.scale,
                    precision, scale);
                return -1;
            }
            schema.precision = precision;
            schema.scale = scale;
        }
        if (columnar_kind_is_temporal(schema.kind) && schema.time_unit.empty()) {
            schema.time_unit = "us";
        }
        if (buffer->hasNullableElements()) {
            schema.nullable = true;
        }
        schema.column_type = columnar_flat_type_from_kind(schema.kind);
        return 0;
    }

    if (data.getType() != NT_LIST) {
        xsink->raiseException(err, "column '%s' has type '%s'; expected list or buffer", name, data.getTypeName());
        return -1;
    }

    // date, timestamp, duration and decimal128 columns are always stored in a buffer
    if (columnar_kind_is_temporal(schema.kind) || schema.kind == QoreColumnarTypeKind::Decimal128) {
        xsink->raiseException(err, "column '%s' has kind '%s', which requires buffer storage, but its data is a list",
            name, qore_columnar_type_kind_name(schema.kind));
        return -1;
    }
    if (schema.buffer_type != QoreBufferElementType::Invalid) {
        if (strict) {
            xsink->raiseException(err, "column '%s' schema has buffer type '%s', but its data is a list", name,
                qore_buffer_element_type_name(schema.buffer_type));
            return -1;
        }
        schema.buffer_type = QoreBufferElementType::Invalid;
    }
    ColumnarCheckState st;
    if (columnar_check_list_values(name, schema, data.get<const QoreListNode>(), 0, true, st, err, xsink)
            || st.checkFixedSizes(name, err, xsink)) {
        return -1;
    }
    schema.column_type = columnar_flat_type_from_kind(schema.kind);
    return 0;
}

static QoreColumnarTypeDescriptor columnar_descriptor_from_desc(const QoreHashNode* desc,
        const QoreColumnarTypeDescriptor& fallback, ExceptionSink* xsink);

static QoreHashNode* columnar_descriptor_to_hash(const QoreColumnarTypeDescriptor& schema, ExceptionSink* xsink,
        unsigned depth = 0) {
    if (depth > COLUMNAR_MAX_SCHEMA_DEPTH) {
        xsink->raiseException("SERIALIZATION-ERROR", "column schema is nested more than %u levels deep",
            COLUMNAR_MAX_SCHEMA_DEPTH);
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    if (!schema.name.empty()) {
        h->setKeyValue("name", new QoreStringNode(schema.name), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    h->setKeyValue("kind", new QoreStringNode(qore_columnar_type_kind_name(schema.kind)), xsink);
    if (*xsink) {
        return nullptr;
    }
    h->setKeyValue("type", new QoreStringNode(qore_columnar_column_type_name(schema.column_type)), xsink);
    if (*xsink) {
        return nullptr;
    }
    h->setKeyValue("nullable", schema.nullable, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (schema.buffer_type != QoreBufferElementType::Invalid) {
        h->setKeyValue("buffer_type", new QoreStringNode(qore_buffer_element_type_name(schema.buffer_type)), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (!schema.native_type.empty()) {
        h->setKeyValue("native_type", new QoreStringNode(schema.native_type), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (schema.precision || schema.kind == QoreColumnarTypeKind::Decimal128) {
        h->setKeyValue("precision", static_cast<int64>(schema.precision), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (schema.scale || schema.kind == QoreColumnarTypeKind::Decimal128) {
        h->setKeyValue("scale", static_cast<int64>(schema.scale), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (schema.fixed_size) {
        h->setKeyValue("fixed_size", static_cast<int64>(schema.fixed_size), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (!schema.time_unit.empty()) {
        h->setKeyValue("time_unit", new QoreStringNode(schema.time_unit), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (!schema.timezone.empty()) {
        h->setKeyValue("timezone", new QoreStringNode(schema.timezone), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (!schema.dictionary_index_type.empty()) {
        h->setKeyValue("dictionary_index_type", new QoreStringNode(schema.dictionary_index_type), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (!schema.children.empty()) {
        ReferenceHolder<QoreListNode> children(new QoreListNode(autoTypeInfo), xsink);
        for (size_t i = 0; i < schema.children.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "building columnar schema children")) {
                return nullptr;
            }
            children->push(columnar_descriptor_to_hash(schema.children[i], xsink, depth + 1), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        h->setKeyValue("children", children.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return h.release();
}

static QoreColumnarTypeDescriptor columnar_descriptor_from_desc_hash(const QoreHashNode* desc,
        const QoreColumnarTypeDescriptor& fallback, ExceptionSink* xsink, const char* err = "COLUMNAR-SCHEMA-ERROR",
        unsigned depth = 0) {
    QoreColumnarTypeDescriptor schema = fallback;
    if (!desc) {
        return schema;
    }
    if (depth > COLUMNAR_MAX_SCHEMA_DEPTH) {
        xsink->raiseException(err, "column schema is nested more than %u levels deep", COLUMNAR_MAX_SCHEMA_DEPTH);
        return schema;
    }

    std::string name = columnar_get_desc_string(desc, "name");
    if (!name.empty()) {
        // a column or field name is the key of the hashes of the result and of its struct values
        if (QoreHashNode::checkKey(name.data(), name.size(), xsink)) {
            return schema;
        }
        schema.name = std::move(name);
    }

    std::string kind_name = columnar_get_desc_string(desc, "kind");
    if (kind_name.empty()) {
        kind_name = columnar_get_desc_string(desc, "logical_type");
    }
    // an explicit kind is not replaced by the kind derived from the buffer type below: a date, timestamp or
    // duration column is stored in a buffer<int64>, and its schema has both
    bool has_kind = false;
    if (!kind_name.empty()) {
        QoreColumnarTypeKind kind;
        if (columnar_type_kind_from_name(kind_name, kind)) {
            schema.kind = kind;
            schema.column_type = columnar_flat_type_from_kind(kind);
            has_kind = kind != QoreColumnarTypeKind::Auto;
        }
    }

    QoreValue nullable = desc->getKeyValue("nullable");
    if (nullable.getType() == NT_BOOLEAN) {
        schema.nullable = nullable.getAsBool();
    }

    // the native type, buffer type, time unit and time zone are passed on as C strings (to the shape and type
    // lookups and in Arrow format strings), so a value with a NUL character, which would be cut at the NUL character
    // and name another value, is refused
    std::string native_type = columnar_get_desc_string(desc, "native_type");
    if (q_check_no_nul(native_type.data(), native_type.size(), "native type", "native types",
            err, xsink)) {
        return schema;
    }
    if (!native_type.empty()) {
        schema.native_type = native_type;
    }

    // set if an explicit kind is given with a buffer type, which are checked against each other below
    bool check_kind_buffer = false;
    std::string buffer_type = columnar_get_desc_string(desc, "buffer_type");
    if (q_check_no_nul(buffer_type.data(), buffer_type.size(), "buffer type", "buffer types",
            err, xsink)) {
        return schema;
    }
    if (!buffer_type.empty()) {
        QoreBufferElementType parsed = QoreBufferElementType::Invalid;
        if (qore_buffer_element_type_from_name(buffer_type.c_str(), parsed)) {
            schema.buffer_type = parsed;
            if (!has_kind) {
                schema.column_type = columnar_type_from_buffer(parsed);
                schema.kind = columnar_kind_from_flat_type(schema.column_type);
            }
            // a number column in a buffer<decimal128> is a decimal128 column
            if (parsed == QoreBufferElementType::Decimal128
                    && (!has_kind || schema.kind == QoreColumnarTypeKind::Number)) {
                schema.kind = QoreColumnarTypeKind::Decimal128;
                schema.column_type = QoreColumnarColumnType::Number;
            }
            check_kind_buffer = has_kind;
        }
    }

    schema.precision = static_cast<int32_t>(columnar_get_desc_int(desc, "precision", schema.precision));
    schema.scale = static_cast<int32_t>(columnar_get_desc_int(desc, "scale", schema.scale));
    schema.fixed_size = static_cast<int32_t>(columnar_get_desc_int(desc, "fixed_size", schema.fixed_size));

    std::string time_unit = columnar_get_desc_string(desc, "time_unit");
    if (q_check_no_nul(time_unit.data(), time_unit.size(), "time unit", "time units", err,
            xsink)) {
        return schema;
    }
    if (!time_unit.empty()) {
        schema.time_unit = std::move(time_unit);
    }
    std::string timezone = columnar_get_desc_string(desc, "timezone");
    if (q_check_no_nul(timezone.data(), timezone.size(), "time zone", "time zones", err,
            xsink)) {
        return schema;
    }
    if (!timezone.empty()) {
        schema.timezone = std::move(timezone);
    }
    std::string dictionary_index_type = columnar_get_desc_string(desc, "dictionary_index_type");
    if (!dictionary_index_type.empty()) {
        schema.dictionary_index_type = std::move(dictionary_index_type);
    }

    QoreValue children_value = desc->getKeyValue("children");
    if (children_value.getType() == NT_LIST) {
        const QoreListNode* children = children_value.get<const QoreListNode>();
        schema.children.clear();
        schema.children.reserve(children->size());
        for (size_t i = 0; i < children->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "parsing columnar schema children")) {
                return schema;
            }
            QoreValue child_value = children->retrieveEntry(i);
            if (child_value.getType() != NT_HASH) {
                continue;
            }
            QoreColumnarTypeDescriptor child_fallback;
            schema.children.push_back(
                columnar_descriptor_from_desc_hash(child_value.get<const QoreHashNode>(), child_fallback, xsink, err,
                    depth + 1));
            if (*xsink) {
                return schema;
            }
        }
    }

    // an explicit kind is checked against an explicit buffer type here, as the child schemas of a nested column have
    // no storage of their own to be checked against (qore#6214)
    if (check_kind_buffer && !columnar_kind_accepts_buffer(schema, schema.buffer_type)) {
        xsink->raiseException(err, "a column schema of kind '%s' cannot have buffer type '%s'",
            qore_columnar_type_kind_name(schema.kind), qore_buffer_element_type_name(schema.buffer_type));
        return schema;
    }

    if (schema.kind == QoreColumnarTypeKind::Number && columnar_parse_decimal_metadata(schema.native_type,
            schema.precision, schema.scale) && schema.precision <= 38) {
        schema.kind = QoreColumnarTypeKind::Decimal128;
        schema.column_type = QoreColumnarColumnType::Number;
    }
    if (schema.kind == QoreColumnarTypeKind::Decimal128) {
        schema.column_type = QoreColumnarColumnType::Number;
        schema.buffer_type = QoreBufferElementType::Decimal128;
        if (schema.precision <= 0) {
            schema.precision = 38;
        }
        if (schema.scale < 0) {
            schema.scale = 0;
        }
        if (!columnar_decimal_metadata_is_supported(schema.precision, schema.scale)) {
            xsink->raiseException(err,
                "decimal128 column schema requires precision 1..38 and scale 0..precision; got precision %d, "
                "scale %d", schema.precision, schema.scale);
        }
    }
    if (schema.kind == QoreColumnarTypeKind::Date || schema.kind == QoreColumnarTypeKind::Timestamp
            || schema.kind == QoreColumnarTypeKind::Duration) {
        schema.column_type = QoreColumnarColumnType::Date;
        if (schema.buffer_type == QoreBufferElementType::Invalid) {
            schema.buffer_type = QoreBufferElementType::Int64;
        }
        if (schema.time_unit.empty()) {
            schema.time_unit = "us";
        }
    }

    return schema;
}

static QoreColumnarTypeDescriptor columnar_descriptor_from_desc(const QoreHashNode* desc,
        const QoreColumnarTypeDescriptor& fallback, ExceptionSink* xsink) {
    if (!desc) {
        return fallback;
    }

    QoreValue schema_value = desc->getKeyValue("schema");
    if (schema_value.getType() == NT_HASH) {
        return columnar_descriptor_from_desc_hash(schema_value.get<const QoreHashNode>(), fallback, xsink);
    }

    return columnar_descriptor_from_desc_hash(desc, fallback, xsink);
}

static constexpr int64 COLUMNAR_RESULT_SERIALIZATION_VERSION = 1;

static size_t columnar_bitmap_bytes(size_t bits) {
    return (bits + 7) / 8;
}

static bool columnar_bitmap_get(const uint8_t* bytes, size_t index) {
    return bytes[index / 8] & (uint8_t(1) << (index % 8));
}

static void columnar_bitmap_set(uint8_t* bytes, size_t index, bool value) {
    uint8_t mask = uint8_t(1) << (index % 8);
    if (value) {
        bytes[index / 8] |= mask;
    } else {
        bytes[index / 8] &= ~mask;
    }
}

static BinaryNode* columnar_binary_from_bytes(const void* data, size_t size) {
    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
    if (size) {
        bin->append(data, size);
    }
    return bin.release();
}

static BinaryNode* columnar_copy_bitmap(const uint8_t* bytes, size_t bit_offset, size_t length,
        const char* context, ExceptionSink* xsink) {
    assert(xsink);
    if (!bytes && length) {
        xsink->raiseException("SERIALIZATION-ERROR", "missing bitmap data while %s", context);
        return nullptr;
    }

    size_t byte_count = columnar_bitmap_bytes(length);
    std::vector<uint8_t> normalized(byte_count, 0);
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, context)) {
            return nullptr;
        }
        columnar_bitmap_set(normalized.data(), i, columnar_bitmap_get(bytes, bit_offset + i));
    }
    return columnar_binary_from_bytes(normalized.data(), normalized.size());
}

static int columnar_checked_storage_size(QoreBufferElementType element_type, size_t length, size_t& byte_count,
        const char* error, ExceptionSink* xsink) {
    size_t element_size = qore_buffer_element_storage_size(element_type);
    if (!element_size) {
        xsink->raiseException(error,
            "buffer<%s> does not have byte-addressable storage", qore_buffer_element_type_name(element_type));
        return -1;
    }
    if (length > std::numeric_limits<size_t>::max() / element_size) {
        xsink->raiseException(error,
            "buffer<%s> length " QLLD " overflows serialized byte size",
            qore_buffer_element_type_name(element_type), (int64)length);
        return -1;
    }
    byte_count = length * element_size;
    return 0;
}

static void columnar_set_hash_string(QoreHashNode& h, const char* key, const char* value, ExceptionSink* xsink) {
    h.setKeyValue(key, new QoreStringNode(value), xsink);
}

static QoreHashNode* columnar_serialize_raw_buffer(const QoreBufferNode* buffer, ExceptionSink* xsink) {
    assert(xsink);
    if (buffer->ensureHostStorage(xsink)) {
        return nullptr;
    }

    const QoreBufferElementType element_type = buffer->getElementType();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    columnar_set_hash_string(**rv, "storage", "buffer-raw-v1", xsink);
    if (*xsink) {
        return nullptr;
    }
    columnar_set_hash_string(**rv, "element_type", qore_buffer_element_type_name(element_type), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("nullable", buffer->hasNullableElements(), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("length", static_cast<int64>(buffer->size()), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (element_type == QoreBufferElementType::Decimal128) {
        rv->setKeyValue("precision", static_cast<int64>(buffer->getDecimalPrecision()), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue("scale", static_cast<int64>(buffer->getDecimalScale()), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    SimpleRefHolder<BinaryNode> data;
    if (element_type == QoreBufferElementType::Bool) {
        data = columnar_copy_bitmap(static_cast<const uint8_t*>(buffer->getRawData()),
            buffer->getRawDataBitOffset(), buffer->size(), "serializing buffer<bool> data", xsink);
    } else {
        size_t byte_count = 0;
        if (columnar_checked_storage_size(element_type, buffer->size(), byte_count, "SERIALIZATION-ERROR", xsink)) {
            return nullptr;
        }
        const void* raw = buffer->getRawData();
        if (!raw && byte_count) {
            xsink->raiseException("SERIALIZATION-ERROR",
                "missing raw data while serializing buffer<%s>", qore_buffer_element_type_name(element_type));
            return nullptr;
        }
        data = columnar_binary_from_bytes(raw, byte_count);
    }
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("data", data.release(), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (buffer->hasNullableElements()) {
        const uint8_t* validity = buffer->getRawValidityData();
        if (validity) {
            SimpleRefHolder<BinaryNode> validity_bin(columnar_copy_bitmap(validity,
                buffer->getRawValidityBitOffset(), buffer->size(), "serializing buffer validity bitmap", xsink));
            if (*xsink) {
                return nullptr;
            }
            rv->setKeyValue("validity", validity_bin.release(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    return rv.release();
}

static QoreHashNode* columnar_serialize_list_buffer(const QoreBufferNode* buffer, ExceptionSink* xsink) {
    assert(xsink);
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    columnar_set_hash_string(**rv, "storage", "buffer-list-v1", xsink);
    if (*xsink) {
        return nullptr;
    }
    columnar_set_hash_string(**rv, "element_type", qore_buffer_element_type_name(buffer->getElementType()), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("nullable", buffer->hasNullableElements(), xsink);
    if (*xsink) {
        return nullptr;
    }
    if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
        rv->setKeyValue("precision", static_cast<int64>(buffer->getDecimalPrecision()), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue("scale", static_cast<int64>(buffer->getDecimalScale()), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    rv->setKeyValue("values", buffer->toList(xsink), xsink);
    return *xsink ? nullptr : rv.release();
}

static QoreHashNode* columnar_serialize_column_data(const QoreColumnarResult::Column& column,
        ExceptionSink* xsink) {
    assert(xsink);
    if (column.data.getType() == NT_BUFFER) {
        const QoreBufferNode* buffer = column.data.get<const QoreBufferNode>();
        return buffer->getElementType() == QoreBufferElementType::String
            ? columnar_serialize_list_buffer(buffer, xsink)
            : columnar_serialize_raw_buffer(buffer, xsink);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    columnar_set_hash_string(**rv, "storage", "value", xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("value", column.data.refSelf(), xsink);
    return *xsink ? nullptr : rv.release();
}

static QoreValue columnar_required_key(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    assert(xsink);
    bool exists = false;
    QoreValue value = h ? h->getKeyValueExistence(key, exists) : QoreValue();
    if (!exists) {
        xsink->raiseException("DESERIALIZATION-ERROR", "missing key '%s' while deserializing %s", key, context);
        return QoreValue();
    }
    return value;
}

static std::string columnar_required_string(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    QoreValue value = columnar_required_key(h, key, context, xsink);
    if (*xsink) {
        return std::string();
    }
    if (value.getType() != NT_STRING) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'string'",
            key, context, value.getTypeName());
        return std::string();
    }
    // the whole string, with any NUL characters
    QoreStringValueHelper str(value);
    return std::string(str->c_str(), str->size());
}

static int64 columnar_required_int(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    QoreValue value = columnar_required_key(h, key, context, xsink);
    if (*xsink) {
        return 0;
    }
    if (value.getType() != NT_INT) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'int'",
            key, context, value.getTypeName());
        return 0;
    }
    return value.getAsBigInt();
}

static int64 columnar_optional_int(const QoreHashNode* h, const char* key, int64 def, const char* context,
        ExceptionSink* xsink) {
    bool exists = false;
    QoreValue value = h->getKeyValueExistence(key, exists);
    if (!exists) {
        return def;
    }
    if (value.getType() != NT_INT) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'int'",
            key, context, value.getTypeName());
        return def;
    }
    return value.getAsBigInt();
}

static bool columnar_required_bool(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    QoreValue value = columnar_required_key(h, key, context, xsink);
    if (*xsink) {
        return false;
    }
    if (value.getType() != NT_BOOLEAN) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'bool'",
            key, context, value.getTypeName());
        return false;
    }
    return value.getAsBool();
}

static const QoreHashNode* columnar_required_hash(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    QoreValue value = columnar_required_key(h, key, context, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (value.getType() != NT_HASH) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'hash'",
            key, context, value.getTypeName());
        return nullptr;
    }
    return value.get<const QoreHashNode>();
}

static const QoreListNode* columnar_required_list(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    QoreValue value = columnar_required_key(h, key, context, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (value.getType() != NT_LIST) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'list'",
            key, context, value.getTypeName());
        return nullptr;
    }
    return value.get<const QoreListNode>();
}

static const BinaryNode* columnar_required_binary(const QoreHashNode* h, const char* key, const char* context,
        ExceptionSink* xsink) {
    QoreValue value = columnar_required_key(h, key, context, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (value.getType() != NT_BINARY) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "key '%s' while deserializing %s has type '%s'; expecting 'binary'",
            key, context, value.getTypeName());
        return nullptr;
    }
    return value.get<const BinaryNode>();
}

static QoreBufferElementType columnar_required_buffer_type(const QoreHashNode* h, const char* context,
        ExceptionSink* xsink) {
    std::string type_name = columnar_required_string(h, "element_type", context, xsink);
    if (*xsink) {
        return QoreBufferElementType::Invalid;
    }
    // the type name is looked up as a C string, so a name with a NUL character, which would be cut at the NUL
    // character and name another type, is refused
    if (q_check_no_nul(type_name.data(), type_name.size(), "buffer element type", "buffer element types",
            "DESERIALIZATION-ERROR", xsink)) {
        return QoreBufferElementType::Invalid;
    }

    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (!qore_buffer_element_type_from_name(type_name.c_str(), element_type)) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "invalid buffer element type '%s' while deserializing %s", type_name.c_str(), context);
    }
    return element_type;
}

struct ColumnarSerializedBufferOwner {
    std::vector<uint8_t> data;
    std::vector<uint8_t> validity;
    //! what the copies are charged to
    QoreSandboxChargeRecord sb;

    ~ColumnarSerializedBufferOwner() {
        sb.release();
    }
};

static int columnar_copy_binary(const BinaryNode* bin, std::vector<uint8_t>& out) {
    out.resize(bin->size());
    if (!out.empty()) {
        memcpy(out.data(), bin->getPtr(), out.size());
    }
    return 0;
}

static QoreValue columnar_deserialize_raw_buffer(const QoreHashNode* h, ExceptionSink* xsink) {
    static constexpr const char* context = "raw columnar buffer";
    QoreBufferElementType element_type = columnar_required_buffer_type(h, context, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (element_type == QoreBufferElementType::String) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "raw serialization is not supported for buffer<string>");
        return QoreValue();
    }

    bool nullable = columnar_required_bool(h, "nullable", context, xsink);
    int64 length_int = columnar_required_int(h, "length", context, xsink);
    const BinaryNode* data_bin = columnar_required_binary(h, "data", context, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (length_int < 0) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "raw columnar buffer length " QLLD " is invalid", length_int);
        return QoreValue();
    }
    size_t length = static_cast<size_t>(length_int);
    if (static_cast<int64>(length) != length_int) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "raw columnar buffer length " QLLD " cannot be represented on this platform", length_int);
        return QoreValue();
    }

    size_t expected_data_size = element_type == QoreBufferElementType::Bool
        ? columnar_bitmap_bytes(length) : 0;
    if (element_type != QoreBufferElementType::Bool
            && columnar_checked_storage_size(element_type, length, expected_data_size, "DESERIALIZATION-ERROR",
                xsink)) {
        return QoreValue();
    }
    if (data_bin->size() != expected_data_size) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "raw columnar buffer data has " QLLD " bytes; expecting " QLLD,
            (int64)(data_bin->size()), (int64)expected_data_size);
        return QoreValue();
    }

    const BinaryNode* validity_bin = nullptr;
    bool has_validity = false;
    QoreValue validity_value = h->getKeyValueExistence("validity", has_validity);
    if (has_validity) {
        if (!nullable) {
            xsink->raiseException("DESERIALIZATION-ERROR",
                "raw columnar buffer has a validity bitmap but is marked non-nullable");
            return QoreValue();
        }
        if (validity_value.getType() != NT_BINARY) {
            xsink->raiseException("DESERIALIZATION-ERROR",
                "raw columnar buffer validity has type '%s'; expecting 'binary'",
                validity_value.getTypeName());
            return QoreValue();
        }
        validity_bin = validity_value.get<const BinaryNode>();
        size_t expected_validity_size = columnar_bitmap_bytes(length);
        if (validity_bin->size() != expected_validity_size) {
            xsink->raiseException("DESERIALIZATION-ERROR",
                "raw columnar buffer validity has " QLLD " bytes; expecting " QLLD,
                (int64)(validity_bin->size()), (int64)expected_validity_size);
            return QoreValue();
        }
    }

    int32_t precision = static_cast<int32_t>(
        columnar_optional_int(h, "precision", 38, context, xsink));
    int32_t scale = static_cast<int32_t>(columnar_optional_int(h, "scale", 0, context, xsink));
    if (*xsink) {
        return QoreValue();
    }

    if (!length) {
        return element_type == QoreBufferElementType::Decimal128
            ? QoreValue(new QoreBufferNode(element_type, nullable, 0, precision, scale))
            : QoreValue(new QoreBufferNode(element_type, nullable, 0));
    }

    std::shared_ptr<ColumnarSerializedBufferOwner> owner = std::make_shared<ColumnarSerializedBufferOwner>();
    size_t copy_size = data_bin->size() + (validity_bin ? validity_bin->size() : 0);
    if (qore_sb_check_alloc(copy_size, xsink, "buffer allocation")) {
        return QoreValue();
    }
    owner->sb.sync(copy_size);
    columnar_copy_binary(data_bin, owner->data);
    const uint8_t* validity = nullptr;
    int64 null_count = 0;
    if (validity_bin) {
        columnar_copy_binary(validity_bin, owner->validity);
        validity = owner->validity.data();
        null_count = -1;
    }

    QoreBufferNode* buffer = element_type == QoreBufferElementType::Decimal128
        ? QoreBufferNode::wrapExternalStorage(element_type, nullable, length, owner->data.data(), validity, owner,
            null_count, precision, scale, xsink)
        : QoreBufferNode::wrapExternalStorage(element_type, nullable, length, owner->data.data(), validity, owner,
            null_count, xsink);
    return *xsink ? QoreValue() : QoreValue(buffer);
}

static QoreValue columnar_deserialize_list_buffer(const QoreHashNode* h, ExceptionSink* xsink) {
    static constexpr const char* context = "list columnar buffer";
    QoreBufferElementType element_type = columnar_required_buffer_type(h, context, xsink);
    bool nullable = columnar_required_bool(h, "nullable", context, xsink);
    const QoreListNode* values = columnar_required_list(h, "values", context, xsink);
    if (*xsink) {
        return QoreValue();
    }

    int32_t precision = static_cast<int32_t>(
        columnar_optional_int(h, "precision", 38, context, xsink));
    int32_t scale = static_cast<int32_t>(columnar_optional_int(h, "scale", 0, context, xsink));
    if (*xsink) {
        return QoreValue();
    }

    return element_type == QoreBufferElementType::Decimal128
        ? QoreValue(new QoreBufferNode(element_type, nullable, values, xsink, precision, scale))
        : QoreValue(new QoreBufferNode(element_type, nullable, values, xsink));
}

static QoreValue columnar_deserialize_column_data(const QoreHashNode* h, ExceptionSink* xsink) {
    static constexpr const char* context = "columnar column data";
    std::string storage = columnar_required_string(h, "storage", context, xsink);
    if (*xsink) {
        return QoreValue();
    }

    if (storage == "value") {
        return columnar_required_key(h, "value", context, xsink).refSelf();
    }
    if (storage == "buffer-raw-v1") {
        return columnar_deserialize_raw_buffer(h, xsink);
    }
    if (storage == "buffer-list-v1") {
        return columnar_deserialize_list_buffer(h, xsink);
    }

    xsink->raiseException("DESERIALIZATION-ERROR",
        "unsupported columnar column data storage '%s'", storage.c_str());
    return QoreValue();
}

static void columnar_shape_apply_schema(ColumnarShape& shape, const QoreColumnarTypeDescriptor& schema) {
    if (schema.kind == QoreColumnarTypeKind::Decimal128
            || schema.buffer_type == QoreBufferElementType::Decimal128) {
        columnar_shape_set_decimal(shape, schema.precision > 0 ? schema.precision : 38,
            schema.scale >= 0 ? schema.scale : 0);
    } else if (schema.kind == QoreColumnarTypeKind::Date || schema.kind == QoreColumnarTypeKind::Timestamp
            || schema.kind == QoreColumnarTypeKind::Duration) {
        columnar_shape_set_temporal(shape, schema.kind, schema.time_unit.empty() ? "us" : schema.time_unit.c_str());
        shape.nullable = schema.nullable;
        shape.timezone = schema.timezone;
    }
}

static bool columnar_dense_shape_from_schema(const QoreColumnarTypeDescriptor& schema, ColumnarShape& shape) {
    if (!schema.native_type.empty() && columnar_shape_from_native_type(schema.native_type, 0, shape)) {
        shape.nullable = shape.nullable || schema.nullable;

        if (schema.kind == QoreColumnarTypeKind::Timestamp || schema.kind == QoreColumnarTypeKind::Duration) {
            columnar_shape_set_temporal(shape, schema.kind,
                schema.time_unit.empty() ? "us" : schema.time_unit.c_str());
            shape.nullable = shape.nullable || schema.nullable;
            if (!schema.timezone.empty()) {
                shape.timezone = schema.timezone;
            }
        } else if (schema.kind == QoreColumnarTypeKind::Date && shape.kind == QoreColumnarTypeKind::Date) {
            columnar_shape_set_temporal(shape, QoreColumnarTypeKind::Date,
                schema.time_unit.empty() ? "us" : schema.time_unit.c_str());
            shape.nullable = shape.nullable || schema.nullable;
            if (!schema.timezone.empty()) {
                shape.timezone = schema.timezone;
            }
        } else if (schema.kind == QoreColumnarTypeKind::Decimal128
                || schema.buffer_type == QoreBufferElementType::Decimal128) {
            columnar_shape_set_decimal(shape, schema.precision > 0 ? schema.precision : 38,
                schema.scale >= 0 ? schema.scale : 0);
            shape.nullable = shape.nullable || schema.nullable;
        }

        return shape.dense;
    }

    if (schema.kind == QoreColumnarTypeKind::Date || schema.kind == QoreColumnarTypeKind::Timestamp
            || schema.kind == QoreColumnarTypeKind::Duration) {
        columnar_shape_set_temporal(shape, schema.kind, schema.time_unit.empty() ? "us" : schema.time_unit.c_str());
        shape.nullable = schema.nullable;
        shape.timezone = schema.timezone;
        return true;
    }

    if (schema.kind == QoreColumnarTypeKind::Decimal128
            || schema.buffer_type == QoreBufferElementType::Decimal128) {
        columnar_shape_set_decimal(shape, schema.precision > 0 ? schema.precision : 38,
            schema.scale >= 0 ? schema.scale : 0);
        shape.nullable = schema.nullable;
        return true;
    }

    return false;
}

struct QoreArrowSchemaPrivate {
    std::string format;
    std::string name;
    std::string metadata;
    std::vector<ArrowSchema*> children;
};

struct QoreArrowArrayPrivate {
    std::vector<ArrowArray*> children;
    std::vector<const void*> buffers;
    std::vector<std::vector<uint8_t>> owned_buffers;
    std::vector<QoreValue> refs;

    ~QoreArrowArrayPrivate() {
        ExceptionSink xsink;
        for (QoreValue& ref : refs) {
            ref.discard(&xsink);
        }
    }
};

struct QoreArrowImportedOwner {
    ArrowSchema schema = {};
    ArrowArray array = {};

    ~QoreArrowImportedOwner() {
        if (array.release) {
            array.release(&array);
        }
        if (schema.release) {
            schema.release(&schema);
        }
    }
};

struct QoreArrowValueVector {
    std::vector<QoreValue> values;

    ~QoreArrowValueVector() {
        ExceptionSink xsink;
        for (QoreValue& value : values) {
            value.discard(&xsink);
        }
    }
};

class QoreArrowValueSource {
public:
    virtual ~QoreArrowValueSource() = default;
    virtual size_t size() const = 0;
    virtual QoreValue get(size_t index, ExceptionSink* xsink) const = 0;
};

class QoreArrowListValueSource : public QoreArrowValueSource {
public:
    QoreArrowListValueSource(const QoreListNode* n_list) : list(n_list) {
    }

    size_t size() const override {
        return list ? list->size() : 0;
    }

    QoreValue get(size_t index, ExceptionSink*) const override {
        return list->retrieveEntry(index).refSelf();
    }

private:
    const QoreListNode* list;
};

class QoreArrowVectorValueSource : public QoreArrowValueSource {
public:
    QoreArrowVectorValueSource(const std::vector<QoreValue>& n_values) : values(n_values) {
    }

    size_t size() const override {
        return values.size();
    }

    QoreValue get(size_t index, ExceptionSink*) const override {
        return values[index].refSelf();
    }

private:
    const std::vector<QoreValue>& values;
};

static void qore_arrow_schema_release_callback(ArrowSchema* schema) {
    if (!schema || !schema->release) {
        return;
    }

    QoreArrowSchemaPrivate* priv = static_cast<QoreArrowSchemaPrivate*>(schema->private_data);
    if (priv) {
        for (ArrowSchema* child : priv->children) {
            if (child) {
                if (child->release) {
                    child->release(child);
                }
                delete child;
            }
        }
        delete priv;
    }
    if (schema->dictionary) {
        if (schema->dictionary->release) {
            schema->dictionary->release(schema->dictionary);
        }
        delete schema->dictionary;
    }
    std::memset(schema, 0, sizeof(*schema));
}

static void qore_arrow_array_release_callback(ArrowArray* array) {
    if (!array || !array->release) {
        return;
    }

    QoreArrowArrayPrivate* priv = static_cast<QoreArrowArrayPrivate*>(array->private_data);
    if (priv) {
        for (ArrowArray* child : priv->children) {
            if (child) {
                if (child->release) {
                    child->release(child);
                }
                delete child;
            }
        }
        delete priv;
    }
    if (array->dictionary) {
        if (array->dictionary->release) {
            array->dictionary->release(array->dictionary);
        }
        delete array->dictionary;
    }
    std::memset(array, 0, sizeof(*array));
}

static QoreArrowSchemaPrivate* qore_arrow_init_schema(ArrowSchema* schema, const char* format, const char* name,
        bool nullable, int64_t children) {
    std::memset(schema, 0, sizeof(*schema));
    QoreArrowSchemaPrivate* priv = new QoreArrowSchemaPrivate;
    priv->format = format ? format : "";
    priv->name = name ? name : "";
    priv->children.resize(children, nullptr);
    schema->format = priv->format.c_str();
    schema->name = priv->name.empty() ? nullptr : priv->name.c_str();
    schema->flags = nullable ? ARROW_FLAG_NULLABLE : 0;
    schema->n_children = children;
    schema->children = children ? priv->children.data() : nullptr;
    schema->release = qore_arrow_schema_release_callback;
    schema->private_data = priv;
    return priv;
}

static QoreArrowArrayPrivate* qore_arrow_init_array(ArrowArray* array, int64_t length, int64_t null_count,
        int64_t offset, int64_t buffers, int64_t children) {
    std::memset(array, 0, sizeof(*array));
    QoreArrowArrayPrivate* priv = new QoreArrowArrayPrivate;
    priv->buffers.resize(buffers, nullptr);
    priv->children.resize(children, nullptr);
    array->length = length;
    array->null_count = null_count;
    array->offset = offset;
    array->n_buffers = buffers;
    array->buffers = buffers ? priv->buffers.data() : nullptr;
    array->n_children = children;
    array->children = children ? priv->children.data() : nullptr;
    array->release = qore_arrow_array_release_callback;
    array->private_data = priv;
    return priv;
}

static size_t qore_arrow_bitmap_bytes(size_t length) {
    return (length + 7) / 8;
}

static bool qore_arrow_get_bit(const uint8_t* bitmap, size_t bit) {
    return bitmap && (bitmap[bit / 8] & (1u << (bit % 8)));
}

static void qore_arrow_set_bit(uint8_t* bitmap, size_t bit, bool value) {
    if (value) {
        bitmap[bit / 8] |= static_cast<uint8_t>(1u << (bit % 8));
    } else {
        bitmap[bit / 8] &= static_cast<uint8_t>(~(1u << (bit % 8)));
    }
}

static const void* qore_arrow_add_owned_buffer(QoreArrowArrayPrivate* priv, size_t index,
        std::vector<uint8_t>&& buffer) {
    priv->owned_buffers.push_back(std::move(buffer));
    const void* ptr = priv->owned_buffers.back().empty() ? nullptr : priv->owned_buffers.back().data();
    priv->buffers[index] = ptr;
    return ptr;
}

static std::vector<uint8_t> qore_arrow_copy_bitmap_range(const uint8_t* src, size_t bit_offset, size_t length,
        ExceptionSink* xsink, const char* context) {
    std::vector<uint8_t> dst(qore_arrow_bitmap_bytes(length), 0);
    if (!src) {
        return dst;
    }
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, context)) {
            return dst;
        }
        if (qore_arrow_get_bit(src, bit_offset + i)) {
            qore_arrow_set_bit(dst.data(), i, true);
        }
    }
    return dst;
}

static bool qore_arrow_parse_decimal_format(const char* format, int32_t& precision, int32_t& scale) {
    if (!format || format[0] != 'd' || format[1] != ':') {
        return false;
    }
    char* end = nullptr;
    long p = std::strtol(format + 2, &end, 10);
    if (!end || *end != ',') {
        return false;
    }
    long s = std::strtol(end + 1, &end, 10);
    long width = 128;
    if (end && *end == ',') {
        width = std::strtol(end + 1, &end, 10);
    }
    if ((end && *end) || width != 128 || p <= 0 || p > 38 || s < 0 || s > p) {
        return false;
    }
    precision = static_cast<int32_t>(p);
    scale = static_cast<int32_t>(s);
    return true;
}

static std::string qore_arrow_decimal_format(int32_t precision, int32_t scale) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), "d:%d,%d,128", precision > 0 ? precision : 38, scale >= 0 ? scale : 0);
    return buffer;
}

static bool qore_arrow_parse_int_suffix(const char* format, const char* prefix, int32_t& value) {
    value = 0;
    if (!format || !prefix) {
        return false;
    }
    size_t prefix_len = std::strlen(prefix);
    if (std::strncmp(format, prefix, prefix_len)) {
        return false;
    }
    char* end = nullptr;
    long parsed = std::strtol(format + prefix_len, &end, 10);
    if (!end || *end || parsed <= 0 || parsed > std::numeric_limits<int32_t>::max()) {
        return false;
    }
    value = static_cast<int32_t>(parsed);
    return true;
}

static const char* qore_arrow_time_unit_name(char unit) {
    switch (unit) {
        case 's':
            return "s";
        case 'm':
            return "ms";
        case 'u':
            return "us";
        case 'n':
            return "ns";
        default:
            return nullptr;
    }
}

static char qore_arrow_time_unit_char(const std::string& unit) {
    if (unit == "s" || unit == "second") {
        return 's';
    }
    if (unit == "ms" || unit == "milli" || unit == "millisecond") {
        return 'm';
    }
    if (unit == "ns" || unit == "nano" || unit == "nanosecond") {
        return 'n';
    }
    return 'u';
}

static std::string qore_arrow_temporal_format_from_schema(const QoreColumnarTypeDescriptor& schema_desc) {
    char unit = qore_arrow_time_unit_char(schema_desc.time_unit);
    if (schema_desc.kind == QoreColumnarTypeKind::Duration) {
        std::string format = "tD";
        format.push_back(unit);
        return format;
    }

    std::string format = "ts";
    format.push_back(unit);
    format.push_back(':');
    format += schema_desc.timezone;
    return format;
}

static bool qore_arrow_parse_timestamp_format(const char* format, std::string& unit, std::string& timezone) {
    unit.clear();
    timezone.clear();
    if (!format || std::strncmp(format, "ts", 2) || !format[2] || format[3] != ':') {
        return false;
    }
    const char* unit_name = qore_arrow_time_unit_name(format[2]);
    if (!unit_name) {
        return false;
    }
    unit = unit_name;
    timezone = format + 4;
    return true;
}

static bool qore_arrow_parse_duration_format(const char* format, std::string& unit) {
    unit.clear();
    if (!format || std::strncmp(format, "tD", 2) || !format[2] || format[3]) {
        return false;
    }
    const char* unit_name = qore_arrow_time_unit_name(format[2]);
    if (!unit_name) {
        return false;
    }
    unit = unit_name;
    return true;
}

static bool qore_arrow_parse_time_format(const char* format, std::string& unit) {
    unit.clear();
    if (!format || std::strncmp(format, "tt", 2) || !format[2] || format[3]) {
        return false;
    }
    const char* unit_name = qore_arrow_time_unit_name(format[2]);
    if (!unit_name) {
        return false;
    }
    unit = unit_name;
    return true;
}

static int qore_arrow_checked_scale_temporal(int64_t value, int64_t multiplier, int64_t divisor, int64_t& result,
        ExceptionSink* xsink, const char* context) {
    if (divisor != 1) {
        result = value / divisor;
        return 0;
    }

    __int128 scaled = static_cast<__int128>(value) * multiplier;
    if (scaled > std::numeric_limits<int64_t>::max() || scaled < std::numeric_limits<int64_t>::min()) {
        xsink->raiseException("ARROW-C-DATA-ERROR", "%s temporal value " QLLD " exceeds Qore int64 range",
            context ? context : "Arrow C Data", (int64)value);
        return -1;
    }
    result = static_cast<int64_t>(scaled);
    return 0;
}

static int qore_arrow_temporal_to_microseconds(int64_t value, char unit, int64_t& result, ExceptionSink* xsink,
        const char* context) {
    switch (unit) {
        case 's':
            return qore_arrow_checked_scale_temporal(value, 1000000, 1, result, xsink, context);
        case 'm':
            return qore_arrow_checked_scale_temporal(value, 1000, 1, result, xsink, context);
        case 'n':
            return qore_arrow_checked_scale_temporal(value, 1, 1000, result, xsink, context);
        case 'u':
        default:
            result = value;
            return 0;
    }
}

static int qore_arrow_microseconds_to_temporal(int64_t value, char unit, int64_t& result, ExceptionSink* xsink,
        const char* context) {
    switch (unit) {
        case 's':
            return qore_arrow_checked_scale_temporal(value, 1, 1000000, result, xsink, context);
        case 'm':
            return qore_arrow_checked_scale_temporal(value, 1, 1000, result, xsink, context);
        case 'n':
            return qore_arrow_checked_scale_temporal(value, 1000, 1, result, xsink, context);
        case 'u':
        default:
            result = value;
            return 0;
    }
}

static bool qore_arrow_format_to_buffer_type(const char* format, QoreBufferElementType& element_type,
        int32_t& precision, int32_t& scale) {
    precision = 0;
    scale = 0;
    if (!format) {
        return false;
    }
    if (!std::strcmp(format, "c")) {
        element_type = QoreBufferElementType::Int8;
    } else if (!std::strcmp(format, "s")) {
        element_type = QoreBufferElementType::Int16;
    } else if (!std::strcmp(format, "i")) {
        element_type = QoreBufferElementType::Int32;
    } else if (!std::strcmp(format, "l")) {
        element_type = QoreBufferElementType::Int64;
    } else if (!std::strcmp(format, "f")) {
        element_type = QoreBufferElementType::Float32;
    } else if (!std::strcmp(format, "g")) {
        element_type = QoreBufferElementType::Float64;
    } else if (!std::strcmp(format, "b")) {
        element_type = QoreBufferElementType::Bool;
    } else if (qore_arrow_parse_decimal_format(format, precision, scale)) {
        element_type = QoreBufferElementType::Decimal128;
    } else {
        element_type = QoreBufferElementType::Invalid;
        return false;
    }
    return true;
}

static const char* qore_arrow_format_from_buffer_type(QoreBufferElementType element_type) {
    switch (element_type) {
        case QoreBufferElementType::Int8:
            return "c";
        case QoreBufferElementType::Int16:
            return "s";
        case QoreBufferElementType::Int32:
            return "i";
        case QoreBufferElementType::Int64:
            return "l";
        case QoreBufferElementType::Float32:
            return "f";
        case QoreBufferElementType::Float64:
            return "g";
        case QoreBufferElementType::Bool:
            return "b";
        case QoreBufferElementType::String:
            return "U";
        default:
            return nullptr;
    }
}

static QoreBufferElementType qore_arrow_buffer_type_from_schema(const QoreColumnarTypeDescriptor& schema) {
    if (schema.buffer_type != QoreBufferElementType::Invalid) {
        return schema.buffer_type;
    }
    switch (schema.kind) {
        case QoreColumnarTypeKind::Bool:
            return QoreBufferElementType::Bool;
        case QoreColumnarTypeKind::Int:
            return QoreBufferElementType::Int64;
        case QoreColumnarTypeKind::Float:
            return QoreBufferElementType::Float64;
        case QoreColumnarTypeKind::String:
            return QoreBufferElementType::String;
        case QoreColumnarTypeKind::Decimal128:
            return QoreBufferElementType::Decimal128;
        default:
            return QoreBufferElementType::Invalid;
    }
}

static int64_t qore_arrow_int64_length(size_t length, ExceptionSink* xsink, const char* context) {
    if (length > static_cast<size_t>(std::numeric_limits<int64_t>::max())) {
        xsink->raiseException("ARROW-C-DATA-ERROR", "%s length " QLLD " exceeds Arrow int64 range", context, (int64)length);
        return -1;
    }
    return static_cast<int64_t>(length);
}

static int qore_arrow_export_buffer_array(const QoreBufferNode* buffer, const char* name, ArrowSchema* schema,
        ArrowArray* array, ExceptionSink* xsink, QoreValue keep_alive = QoreValue(),
        const char* format_override = nullptr, bool schema_nullable = false) {
    if (buffer->ensureHostStorage(xsink)) {
        keep_alive.discard(xsink);
        return -1;
    }

    size_t length = buffer->size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "buffer export");
    if (*xsink) {
        keep_alive.discard(xsink);
        return -1;
    }

    int64_t null_count = buffer->hasNullableElements()
        ? static_cast<int64_t>(length - buffer->countValid(xsink))
        : 0;
    if (*xsink) {
        keep_alive.discard(xsink);
        return -1;
    }

    std::string decimal_format;
    const char* format = nullptr;
    if (format_override) {
        format = format_override;
    } else if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
        decimal_format = qore_arrow_decimal_format(buffer->getDecimalPrecision(), buffer->getDecimalScale());
        format = decimal_format.c_str();
    } else {
        format = qore_arrow_format_from_buffer_type(buffer->getElementType());
    }
    if (!format) {
        xsink->raiseException("ARROW-C-DATA-ERROR", "cannot export buffer<%s> through Arrow C Data",
            qore_buffer_element_type_name(buffer->getElementType()));
        keep_alive.discard(xsink);
        return -1;
    }

    QoreArrowSchemaPrivate* schema_priv = qore_arrow_init_schema(schema, format, name,
        schema_nullable || buffer->hasNullableElements(), 0);
    if (!decimal_format.empty()) {
        schema_priv->format = decimal_format;
        schema->format = schema_priv->format.c_str();
    }

    int64_t n_buffers = buffer->getElementType() == QoreBufferElementType::String ? 3 : 2;
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, n_buffers, 0);
    if (!keep_alive.isNothing()) {
        array_priv->refs.push_back(keep_alive);
        keep_alive = QoreValue();
    }

    if (buffer->getElementType() == QoreBufferElementType::String) {
        std::vector<uint8_t> validity(buffer->hasNullableElements() ? qore_arrow_bitmap_bytes(length) : 0, 0);
        std::vector<int64_t> offsets64(length + 1, 0);
        std::vector<uint8_t> bytes;
        int64_t current = 0;
        for (size_t i = 0; i < length; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow string buffer")) {
                return -1;
            }
            offsets64[i] = current;
            if (buffer->isElementNull(i)) {
                continue;
            }
            if (buffer->hasNullableElements()) {
                qore_arrow_set_bit(validity.data(), i, true);
            }
            ValueHolder value(buffer->getReferencedEntry(i, xsink), xsink);
            if (*xsink) {
                return -1;
            }
            QoreStringValueHelper str(*value, QCS_UTF8, xsink);
            if (*xsink) {
                return -1;
            }
            size_t len = str->strlen();
            if (len > static_cast<size_t>(std::numeric_limits<int64_t>::max() - current)) {
                xsink->raiseException("ARROW-C-DATA-ERROR",
                    "Arrow string buffer for column '%s' exceeds int64 offset range", name ? name : "");
                return -1;
            }
            const uint8_t* ptr = reinterpret_cast<const uint8_t*>(str->c_str());
            bytes.insert(bytes.end(), ptr, ptr + len);
            current += static_cast<int64_t>(len);
        }
        offsets64[length] = current;
        if (current <= std::numeric_limits<int32_t>::max()) {
            std::vector<uint8_t> offsets((length + 1) * sizeof(int32_t), 0);
            int32_t* offset_ptr = reinterpret_cast<int32_t*>(offsets.data());
            for (size_t i = 0; i <= length; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow string offsets")) {
                    return -1;
                }
                offset_ptr[i] = static_cast<int32_t>(offsets64[i]);
            }
            schema_priv->format = "u";
            schema->format = schema_priv->format.c_str();
            if (buffer->hasNullableElements()) {
                qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
            }
            qore_arrow_add_owned_buffer(array_priv, 1, std::move(offsets));
            qore_arrow_add_owned_buffer(array_priv, 2, std::move(bytes));
            return 0;
        }

        std::vector<uint8_t> offsets((length + 1) * sizeof(int64_t), 0);
        std::memcpy(offsets.data(), offsets64.data(), offsets.size());
        if (buffer->hasNullableElements()) {
            qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
        }
        qore_arrow_add_owned_buffer(array_priv, 1, std::move(offsets));
        qore_arrow_add_owned_buffer(array_priv, 2, std::move(bytes));
        return 0;
    }

    const uint8_t* validity = buffer->getRawValidityData();
    size_t validity_bit_offset = buffer->getRawValidityBitOffset();
    if (validity && validity_bit_offset) {
        qore_arrow_add_owned_buffer(array_priv, 0, qore_arrow_copy_bitmap_range(validity, validity_bit_offset,
            length, xsink, "exporting Arrow validity bitmap"));
        if (*xsink) {
            return -1;
        }
    } else {
        array_priv->buffers[0] = validity;
    }

    const uint8_t* data = static_cast<const uint8_t*>(buffer->getRawData());
    if (length && !data) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "cannot export buffer<%s> through Arrow C Data without host storage",
            qore_buffer_element_type_name(buffer->getElementType()));
        return -1;
    }
    if (buffer->getElementType() == QoreBufferElementType::Bool && buffer->getRawDataBitOffset()) {
        qore_arrow_add_owned_buffer(array_priv, 1, qore_arrow_copy_bitmap_range(data, buffer->getRawDataBitOffset(),
            length, xsink, "exporting Arrow bool bitmap"));
        if (*xsink) {
            return -1;
        }
    } else {
        array_priv->buffers[1] = data;
    }
    return 0;
}

static int qore_arrow_export_temporal_buffer_array(const QoreBufferNode* buffer,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink, QoreValue keep_alive = QoreValue()) {
    if (buffer->getElementType() != QoreBufferElementType::Int64) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "temporal column '%s' requires buffer<int64> storage for Arrow C Data export; got buffer<%s>",
            name ? name : "", qore_buffer_element_type_name(buffer->getElementType()));
        keep_alive.discard(xsink);
        return -1;
    }

    std::string format = qore_arrow_temporal_format_from_schema(schema_desc);
    char unit = qore_arrow_time_unit_char(schema_desc.time_unit);
    if (unit == 'u') {
        return qore_arrow_export_buffer_array(buffer, name, schema, array, xsink, std::move(keep_alive),
            format.c_str(), schema_desc.nullable);
    }

    if (buffer->ensureHostStorage(xsink)) {
        keep_alive.discard(xsink);
        return -1;
    }
    size_t length = buffer->size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "temporal buffer export");
    if (*xsink) {
        keep_alive.discard(xsink);
        return -1;
    }

    int64_t null_count = buffer->hasNullableElements()
        ? static_cast<int64_t>(length - buffer->countValid(xsink))
        : 0;
    if (*xsink) {
        keep_alive.discard(xsink);
        return -1;
    }

    qore_arrow_init_schema(schema, format.c_str(), name,
        schema_desc.nullable || buffer->hasNullableElements(), 0);
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 2, 0);
    if (!keep_alive.isNothing()) {
        array_priv->refs.push_back(keep_alive);
        keep_alive = QoreValue();
    }

    std::vector<uint8_t> validity(null_count > 0 ? qore_arrow_bitmap_bytes(length) : 0, 0);
    std::vector<uint8_t> data(length * sizeof(int64_t), 0);
    int64_t* values = reinterpret_cast<int64_t*>(data.data());
    const int64_t* raw = static_cast<const int64_t*>(buffer->getRawData());
    if (length && !raw) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "cannot export temporal column '%s' through Arrow C Data without host storage", name ? name : "");
        return -1;
    }

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow temporal buffer values")) {
            return -1;
        }
        if (buffer->isElementNull(i)) {
            continue;
        }
        if (null_count > 0) {
            qore_arrow_set_bit(validity.data(), i, true);
        }
        if (qore_arrow_microseconds_to_temporal(raw[i], unit, values[i], xsink,
                "exporting Arrow temporal buffer values")) {
            return -1;
        }
    }

    if (null_count > 0) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }
    qore_arrow_add_owned_buffer(array_priv, 1, std::move(data));
    return 0;
}

static int qore_arrow_export_values_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink);

static int qore_arrow_export_values_as_buffer(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    QoreBufferElementType element_type = qore_arrow_buffer_type_from_schema(schema_desc);
    if (element_type == QoreBufferElementType::Invalid) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "column '%s' schema kind '%s' is not supported by Arrow C Data export without nested metadata",
            name ? name : "", qore_columnar_type_kind_name(schema_desc.kind));
        return -1;
    }

    ReferenceHolder<QoreListNode> values(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < source.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "collecting Arrow export values")) {
            return -1;
        }
        values->push(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
    }

    ValueHolder buffer_value(xsink);
    if (element_type == QoreBufferElementType::Decimal128) {
        buffer_value = new QoreBufferNode(element_type, schema_desc.nullable, *values, xsink,
            schema_desc.precision > 0 ? schema_desc.precision : 38, schema_desc.scale);
    } else {
        buffer_value = new QoreBufferNode(element_type, schema_desc.nullable, *values, xsink);
    }
    if (*xsink) {
        return -1;
    }
    const QoreBufferNode* buffer = buffer_value->get<const QoreBufferNode>();
    return qore_arrow_export_buffer_array(buffer, name, schema, array, xsink, buffer_value.release());
}

static int qore_arrow_export_binary_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    size_t length = source.size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "binary export");
    if (*xsink) {
        return -1;
    }

    bool fixed = schema_desc.fixed_size > 0;
    std::vector<uint8_t> validity(schema_desc.nullable ? qore_arrow_bitmap_bytes(length) : 0, 0);
    std::vector<int64_t> offsets64(fixed ? 0 : length + 1, 0);
    std::vector<uint8_t> bytes;
    int64_t current = 0;
    int64_t null_count = 0;

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow binary values")) {
            return -1;
        }
        if (!fixed) {
            offsets64[i] = current;
        }

        ValueHolder row(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        if (row->isNullOrNothing()) {
            ++null_count;
            if (fixed) {
                bytes.resize(bytes.size() + schema_desc.fixed_size, 0);
            }
            continue;
        }
        if (row->getType() != NT_BINARY) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "binary column '%s' row " QLLD " has type '%s'; expected binary or NOTHING",
                name ? name : "", (int64)i, row->getTypeName());
            return -1;
        }
        if (schema_desc.nullable) {
            qore_arrow_set_bit(validity.data(), i, true);
        }
        const BinaryNode* bin = row->get<const BinaryNode>();
        if (fixed && static_cast<int64_t>(bin->size()) != schema_desc.fixed_size) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "fixed_size_binary column '%s' row " QLLD " has " QLLD " bytes; expected %d",
                name ? name : "", (int64)i, (int64)(bin->size()), schema_desc.fixed_size);
            return -1;
        }
        if (!fixed && bin->size() > static_cast<size_t>(std::numeric_limits<int64_t>::max() - current)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "binary column '%s' exceeds Arrow int64 offset range", name ? name : "");
            return -1;
        }
        const uint8_t* ptr = static_cast<const uint8_t*>(bin->getPtr());
        bytes.insert(bytes.end(), ptr, ptr + bin->size());
        if (!fixed) {
            current += static_cast<int64_t>(bin->size());
        }
    }

    if (fixed) {
        std::string format = "w:" + std::to_string(schema_desc.fixed_size);
        qore_arrow_init_schema(schema, format.c_str(), name, schema_desc.nullable, 0);
        QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 2, 0);
        if (schema_desc.nullable) {
            qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
        }
        qore_arrow_add_owned_buffer(array_priv, 1, std::move(bytes));
        return 0;
    }

    offsets64[length] = current;
    if (current <= std::numeric_limits<int32_t>::max()) {
        qore_arrow_init_schema(schema, "z", name, schema_desc.nullable, 0);
        QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 3, 0);
        std::vector<uint8_t> offsets((length + 1) * sizeof(int32_t), 0);
        int32_t* offset_ptr = reinterpret_cast<int32_t*>(offsets.data());
        for (size_t i = 0; i <= length; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow binary offsets")) {
                return -1;
            }
            offset_ptr[i] = static_cast<int32_t>(offsets64[i]);
        }
        if (schema_desc.nullable) {
            qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
        }
        qore_arrow_add_owned_buffer(array_priv, 1, std::move(offsets));
        qore_arrow_add_owned_buffer(array_priv, 2, std::move(bytes));
        return 0;
    }

    qore_arrow_init_schema(schema, "Z", name, schema_desc.nullable, 0);
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 3, 0);
    std::vector<uint8_t> offsets((length + 1) * sizeof(int64_t), 0);
    std::memcpy(offsets.data(), offsets64.data(), offsets.size());
    if (schema_desc.nullable) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }
    qore_arrow_add_owned_buffer(array_priv, 1, std::move(offsets));
    qore_arrow_add_owned_buffer(array_priv, 2, std::move(bytes));
    return 0;
}

static int qore_arrow_export_temporal_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    size_t length = source.size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "temporal export");
    if (*xsink) {
        return -1;
    }

    char unit = qore_arrow_time_unit_char(schema_desc.time_unit);
    std::string format;
    if (schema_desc.kind == QoreColumnarTypeKind::Duration) {
        format = "tD";
        format.push_back(unit);
    } else {
        format = "ts";
        format.push_back(unit);
        format.push_back(':');
        format += schema_desc.timezone;
    }

    qore_arrow_init_schema(schema, format.c_str(), name, schema_desc.nullable, 0);
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, 0, 0, 2, 0);

    std::vector<uint8_t> validity(schema_desc.nullable ? qore_arrow_bitmap_bytes(length) : 0, 0);
    std::vector<uint8_t> data(length * sizeof(int64_t), 0);
    int64_t* values = reinterpret_cast<int64_t*>(data.data());
    int64_t null_count = 0;

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow temporal values")) {
            return -1;
        }
        ValueHolder row(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        if (row->isNullOrNothing()) {
            ++null_count;
            continue;
        }
        if (row->getType() != NT_DATE) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "temporal column '%s' row " QLLD " has type '%s'; expected date or NOTHING",
                name ? name : "", (int64)i, row->getTypeName());
            return -1;
        }
        const DateTimeNode* dt = row->get<const DateTimeNode>();
        bool duration = schema_desc.kind == QoreColumnarTypeKind::Duration;
        if (duration && !dt->isRelative()) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "duration column '%s' row " QLLD " has an absolute date; expected relative date duration",
                name ? name : "", (int64)i);
            return -1;
        }
        if (!duration && dt->isRelative()) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "timestamp column '%s' row " QLLD " has a relative date; expected absolute date/time",
                name ? name : "", (int64)i);
            return -1;
        }
        if (schema_desc.nullable) {
            qore_arrow_set_bit(validity.data(), i, true);
        }
        int64_t microseconds = duration ? dt->getRelativeMicroseconds() : dt->getEpochMicrosecondsUTC();
        if (qore_arrow_microseconds_to_temporal(microseconds, unit, values[i], xsink,
                "exporting Arrow temporal values")) {
            return -1;
        }
    }

    array->null_count = null_count;
    if (schema_desc.nullable) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }
    qore_arrow_add_owned_buffer(array_priv, 1, std::move(data));
    return 0;
}

static int qore_arrow_export_list_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    if (schema_desc.children.empty()) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "cannot export list column '%s' through Arrow C Data without child schema metadata", name ? name : "");
        return -1;
    }

    size_t length = source.size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "list export");
    if (*xsink) {
        return -1;
    }

    bool large = schema_desc.kind == QoreColumnarTypeKind::LargeList;
    std::vector<uint8_t> validity(schema_desc.nullable ? qore_arrow_bitmap_bytes(length) : 0, 0);
    std::vector<uint8_t> offsets((length + 1) * (large ? sizeof(int64_t) : sizeof(int32_t)), 0);
    QoreArrowValueVector child_values;
    int64_t current = 0;
    int64_t null_count = 0;

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow list offsets")) {
            return -1;
        }
        if (large) {
            reinterpret_cast<int64_t*>(offsets.data())[i] = current;
        } else {
            if (current > std::numeric_limits<int32_t>::max()) {
                xsink->raiseException("ARROW-C-DATA-ERROR",
                    "list column '%s' exceeds Arrow 32-bit list offset range; use large_list schema metadata",
                    name ? name : "");
                return -1;
            }
            reinterpret_cast<int32_t*>(offsets.data())[i] = static_cast<int32_t>(current);
        }

        ValueHolder row(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        if (row->isNullOrNothing()) {
            ++null_count;
            continue;
        }
        if (row->getType() != NT_LIST) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "list column '%s' row " QLLD " has type '%s'; expected list or NOTHING",
                name ? name : "", (int64)i, row->getTypeName());
            return -1;
        }
        if (schema_desc.nullable) {
            qore_arrow_set_bit(validity.data(), i, true);
        }
        const QoreListNode* row_list = row->get<const QoreListNode>();
        if (row_list->size() > static_cast<size_t>(std::numeric_limits<int64_t>::max() - current)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "list column '%s' child length exceeds Arrow int64 range", name ? name : "");
            return -1;
        }
        for (size_t j = 0; j < row_list->size(); ++j) {
            if (j && !(j % 100) && qore_check_cancel(xsink, "collecting Arrow list child values")) {
                return -1;
            }
            child_values.values.push_back(row_list->retrieveEntry(j).refSelf());
        }
        current += static_cast<int64_t>(row_list->size());
    }

    if (large) {
        reinterpret_cast<int64_t*>(offsets.data())[length] = current;
    } else {
        if (current > std::numeric_limits<int32_t>::max()) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "list column '%s' exceeds Arrow 32-bit list offset range; use large_list schema metadata",
                name ? name : "");
            return -1;
        }
        reinterpret_cast<int32_t*>(offsets.data())[length] = static_cast<int32_t>(current);
    }

    qore_arrow_init_schema(schema, large ? "+L" : "+l", name, schema_desc.nullable, 1);
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 2, 1);
    if (schema_desc.nullable) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }
    qore_arrow_add_owned_buffer(array_priv, 1, std::move(offsets));

    schema->children[0] = new ArrowSchema{};
    array->children[0] = new ArrowArray{};
    QoreArrowVectorValueSource child_source(child_values.values);
    const std::string& child_name = schema_desc.children[0].name;
    return qore_arrow_export_values_array(child_source, schema_desc.children[0], child_name.c_str(),
        schema->children[0], array->children[0], xsink);
}

static int qore_arrow_export_fixed_size_list_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    if (schema_desc.children.empty()) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "cannot export fixed_size_list column '%s' through Arrow C Data without child schema metadata",
            name ? name : "");
        return -1;
    }
    if (schema_desc.fixed_size <= 0) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "fixed_size_list column '%s' requires a positive fixed_size", name ? name : "");
        return -1;
    }

    size_t length = source.size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "fixed_size_list export");
    if (*xsink) {
        return -1;
    }

    std::vector<uint8_t> validity(schema_desc.nullable ? qore_arrow_bitmap_bytes(length) : 0, 0);
    QoreArrowValueVector child_values;
    int64_t null_count = 0;

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow fixed_size_list values")) {
            return -1;
        }
        ValueHolder row(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        if (row->isNullOrNothing()) {
            ++null_count;
            for (int32_t j = 0; j < schema_desc.fixed_size; ++j) {
                child_values.values.push_back(QoreValue());
            }
            continue;
        }
        if (row->getType() != NT_LIST) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "fixed_size_list column '%s' row " QLLD " has type '%s'; expected list or NOTHING",
                name ? name : "", (int64)i, row->getTypeName());
            return -1;
        }
        const QoreListNode* row_list = row->get<const QoreListNode>();
        if (static_cast<int32_t>(row_list->size()) != schema_desc.fixed_size) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "fixed_size_list column '%s' row " QLLD " has " QLLD " values; expected %d",
                name ? name : "", (int64)i, (int64)(row_list->size()), schema_desc.fixed_size);
            return -1;
        }
        if (schema_desc.nullable) {
            qore_arrow_set_bit(validity.data(), i, true);
        }
        for (size_t j = 0; j < row_list->size(); ++j) {
            if (j && !(j % 100) && qore_check_cancel(xsink, "collecting Arrow fixed_size_list child values")) {
                return -1;
            }
            child_values.values.push_back(row_list->retrieveEntry(j).refSelf());
        }
    }

    std::string format = "+w:" + std::to_string(schema_desc.fixed_size);
    qore_arrow_init_schema(schema, format.c_str(), name, schema_desc.nullable, 1);
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 1, 1);
    if (schema_desc.nullable) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }

    schema->children[0] = new ArrowSchema{};
    array->children[0] = new ArrowArray{};
    QoreArrowVectorValueSource child_source(child_values.values);
    const std::string& child_name = schema_desc.children[0].name;
    return qore_arrow_export_values_array(child_source, schema_desc.children[0], child_name.c_str(),
        schema->children[0], array->children[0], xsink);
}

static int qore_arrow_export_struct_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    size_t length = source.size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "struct export");
    if (*xsink) {
        return -1;
    }

    qore_arrow_init_schema(schema, "+s", name, schema_desc.nullable, schema_desc.children.size());
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, 0, 0, 1,
        schema_desc.children.size());

    std::vector<uint8_t> validity(schema_desc.nullable ? qore_arrow_bitmap_bytes(length) : 0, 0);
    std::vector<QoreArrowValueVector> child_values(schema_desc.children.size());
    int64_t null_count = 0;

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow struct values")) {
            return -1;
        }
        ValueHolder row(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        if (row->isNullOrNothing()) {
            ++null_count;
            for (QoreArrowValueVector& child : child_values) {
                child.values.push_back(QoreValue());
            }
            continue;
        }
        if (row->getType() != NT_HASH) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "struct column '%s' row " QLLD " has type '%s'; expected hash or NOTHING",
                name ? name : "", (int64)i, row->getTypeName());
            return -1;
        }
        if (schema_desc.nullable) {
            qore_arrow_set_bit(validity.data(), i, true);
        }
        const QoreHashNode* row_hash = row->get<const QoreHashNode>();
        for (size_t c = 0; c < schema_desc.children.size(); ++c) {
            if (c && !(c % 100) && qore_check_cancel(xsink, "collecting Arrow struct child values")) {
                return -1;
            }
            const std::string& child_name = schema_desc.children[c].name;
            child_values[c].values.push_back(row_hash->getKeyValue(child_name.c_str()).refSelf());
        }
    }

    array->null_count = null_count;
    if (schema_desc.nullable) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }

    for (size_t c = 0; c < schema_desc.children.size(); ++c) {
        schema->children[c] = new ArrowSchema{};
        array->children[c] = new ArrowArray{};
        QoreArrowVectorValueSource child_source(child_values[c].values);
        const std::string& child_name = schema_desc.children[c].name;
        if (qore_arrow_export_values_array(child_source, schema_desc.children[c], child_name.c_str(),
                schema->children[c], array->children[c], xsink)) {
            return -1;
        }
    }
    return 0;
}

static int qore_arrow_export_map_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    size_t length = source.size();
    int64_t arrow_length = qore_arrow_int64_length(length, xsink, "map export");
    if (*xsink) {
        return -1;
    }

    QoreColumnarTypeDescriptor key_desc;
    key_desc.name = "key";
    key_desc.kind = QoreColumnarTypeKind::String;
    key_desc.column_type = QoreColumnarColumnType::String;
    key_desc.buffer_type = QoreBufferElementType::String;
    key_desc.nullable = false;
    if (!schema_desc.children.empty()) {
        key_desc = schema_desc.children[0];
        key_desc.name = "key";
    }

    QoreColumnarTypeDescriptor item_desc;
    item_desc.name = "item";
    item_desc.kind = QoreColumnarTypeKind::String;
    item_desc.column_type = QoreColumnarColumnType::String;
    item_desc.buffer_type = QoreBufferElementType::String;
    item_desc.nullable = true;
    if (schema_desc.children.size() > 1) {
        item_desc = schema_desc.children[1];
        item_desc.name = "item";
    }

    std::vector<uint8_t> validity(schema_desc.nullable ? qore_arrow_bitmap_bytes(length) : 0, 0);
    std::vector<uint8_t> offsets((length + 1) * sizeof(int32_t), 0);
    QoreArrowValueVector entries;
    int64_t current = 0;
    int64_t null_count = 0;

    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting Arrow map offsets")) {
            return -1;
        }
        if (current > std::numeric_limits<int32_t>::max()) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "map column '%s' exceeds Arrow 32-bit offset range", name ? name : "");
            return -1;
        }
        reinterpret_cast<int32_t*>(offsets.data())[i] = static_cast<int32_t>(current);

        ValueHolder row(source.get(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        if (row->isNullOrNothing()) {
            ++null_count;
            continue;
        }
        if (row->getType() != NT_HASH) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "map column '%s' row " QLLD " has type '%s'; expected hash or NOTHING",
                name ? name : "", (int64)i, row->getTypeName());
            return -1;
        }
        if (schema_desc.nullable) {
            qore_arrow_set_bit(validity.data(), i, true);
        }

        ConstHashIterator hi(row->get<const QoreHashNode>());
        while (hi.next()) {
            if (current && !(current % 100) && qore_check_cancel(xsink, "collecting Arrow map entries")) {
                return -1;
            }
            if (current > std::numeric_limits<int32_t>::max()) {
                xsink->raiseException("ARROW-C-DATA-ERROR",
                    "map column '%s' exceeds Arrow 32-bit offset range", name ? name : "");
                return -1;
            }
            ReferenceHolder<QoreHashNode> entry(new QoreHashNode(autoTypeInfo), xsink);
            entry->setKeyValue("key", new QoreStringNode(hi.getKey()), xsink);
            if (*xsink) {
                return -1;
            }
            entry->setKeyValue("item", hi.get().refSelf(), xsink);
            if (*xsink) {
                return -1;
            }
            entries.values.push_back(entry.release());
            ++current;
        }
    }

    if (current > std::numeric_limits<int32_t>::max()) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "map column '%s' exceeds Arrow 32-bit offset range", name ? name : "");
        return -1;
    }
    reinterpret_cast<int32_t*>(offsets.data())[length] = static_cast<int32_t>(current);

    qore_arrow_init_schema(schema, "+m", name, schema_desc.nullable, 1);
    QoreArrowArrayPrivate* array_priv = qore_arrow_init_array(array, arrow_length, null_count, 0, 2, 1);
    if (schema_desc.nullable) {
        qore_arrow_add_owned_buffer(array_priv, 0, std::move(validity));
    }
    qore_arrow_add_owned_buffer(array_priv, 1, std::move(offsets));

    QoreColumnarTypeDescriptor entries_desc;
    entries_desc.kind = QoreColumnarTypeKind::Struct;
    entries_desc.column_type = QoreColumnarColumnType::Auto;
    entries_desc.nullable = false;
    entries_desc.children.push_back(key_desc);
    entries_desc.children.push_back(item_desc);

    schema->children[0] = new ArrowSchema{};
    array->children[0] = new ArrowArray{};
    QoreArrowVectorValueSource entry_source(entries.values);
    return qore_arrow_export_struct_array(entry_source, entries_desc, "entries", schema->children[0],
        array->children[0], xsink);
}

static int qore_arrow_export_values_array(const QoreArrowValueSource& source,
        const QoreColumnarTypeDescriptor& schema_desc, const char* name, ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    switch (schema_desc.kind) {
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
            return qore_arrow_export_list_array(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::FixedSizeList:
            return qore_arrow_export_fixed_size_list_array(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::Struct:
            return qore_arrow_export_struct_array(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::Map:
            return qore_arrow_export_map_array(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::Binary:
            return qore_arrow_export_binary_array(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
        case QoreColumnarTypeKind::Duration:
            return qore_arrow_export_temporal_array(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::Dictionary:
            if (!schema_desc.children.empty()) {
                return qore_arrow_export_values_array(source, schema_desc.children[0], name, schema, array, xsink);
            }
            return qore_arrow_export_values_as_buffer(source, schema_desc, name, schema, array, xsink);
        case QoreColumnarTypeKind::Bool:
        case QoreColumnarTypeKind::Int:
        case QoreColumnarTypeKind::Float:
        case QoreColumnarTypeKind::String:
        case QoreColumnarTypeKind::Decimal128:
            return qore_arrow_export_values_as_buffer(source, schema_desc, name, schema, array, xsink);
        default:
            if (schema_desc.buffer_type != QoreBufferElementType::Invalid) {
                return qore_arrow_export_values_as_buffer(source, schema_desc, name, schema, array, xsink);
            }
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "column '%s' schema kind '%s' is not supported by Arrow C Data export",
                name ? name : "", qore_columnar_type_kind_name(schema_desc.kind));
            return -1;
    }
}

static bool qore_arrow_array_is_null(const ArrowArray* array, int64_t index) {
    const uint8_t* validity = array && array->n_buffers > 0
        ? static_cast<const uint8_t*>(array->buffers[0])
        : nullptr;
    return validity && !qore_arrow_get_bit(validity, static_cast<size_t>(array->offset + index));
}

static std::string qore_arrow_decimal_to_string(const uint8_t* data, int64_t index, int32_t scale) {
    uint64_t low = 0;
    int64_t high = 0;
    std::memcpy(&low, data + (index * 16), sizeof(low));
    std::memcpy(&high, data + (index * 16) + sizeof(low), sizeof(high));
    unsigned __int128 raw = (static_cast<unsigned __int128>(static_cast<uint64_t>(high)) << 64) | low;
    bool negative = high < 0;
    unsigned __int128 magnitude = negative ? (~raw + 1) : raw;

    std::string digits;
    do {
        digits.push_back(static_cast<char>('0' + (magnitude % 10)));
        magnitude /= 10;
    } while (magnitude);
    std::reverse(digits.begin(), digits.end());

    if (scale > 0) {
        if (digits.size() <= static_cast<size_t>(scale)) {
            digits.insert(digits.begin(), static_cast<size_t>(scale) - digits.size() + 1, '0');
        }
        digits.insert(digits.end() - scale, '.');
    }
    if (negative) {
        digits.insert(digits.begin(), '-');
    }
    return digits;
}

static QoreColumnarTypeDescriptor qore_arrow_schema_to_descriptor(const ArrowSchema* schema, ExceptionSink* xsink,
        unsigned depth = 0) {
    QoreColumnarTypeDescriptor desc;
    if (depth > COLUMNAR_MAX_SCHEMA_DEPTH) {
        xsink->raiseException("ARROW-C-DATA-ERROR", "Arrow schema is nested more than %u levels deep",
            COLUMNAR_MAX_SCHEMA_DEPTH);
        return desc;
    }
    desc.name = schema && schema->name ? schema->name : "";
    desc.nullable = schema && (schema->flags & ARROW_FLAG_NULLABLE);
    if (!schema || !schema->format) {
        return desc;
    }
    desc.native_type = schema->format;

    if (schema->dictionary) {
        desc.kind = QoreColumnarTypeKind::Dictionary;
        desc.column_type = QoreColumnarColumnType::Auto;
        desc.dictionary_index_type = schema->format;
        QoreColumnarTypeDescriptor dictionary = qore_arrow_schema_to_descriptor(schema->dictionary, xsink, depth + 1);
        if (*xsink) {
            return desc;
        }
        if (dictionary.name.empty()) {
            dictionary.name = "dictionary";
        }
        desc.children.push_back(std::move(dictionary));
        return desc;
    }

    int32_t precision = 0;
    int32_t scale = 0;
    int32_t fixed_size = 0;
    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (qore_arrow_format_to_buffer_type(schema->format, element_type, precision, scale)) {
        desc.buffer_type = element_type;
        desc.column_type = columnar_type_from_buffer(element_type);
        desc.kind = element_type == QoreBufferElementType::Decimal128
            ? QoreColumnarTypeKind::Decimal128
            : columnar_kind_from_flat_type(desc.column_type);
        desc.precision = precision;
        desc.scale = scale;
        return desc;
    }

    std::string unit;
    std::string timezone;
    if (!std::strcmp(schema->format, "u") || !std::strcmp(schema->format, "U")) {
        desc.kind = QoreColumnarTypeKind::String;
        desc.column_type = QoreColumnarColumnType::String;
        desc.buffer_type = QoreBufferElementType::String;
    } else if (!std::strcmp(schema->format, "z") || !std::strcmp(schema->format, "Z")
            || qore_arrow_parse_int_suffix(schema->format, "w:", fixed_size)) {
        desc.kind = QoreColumnarTypeKind::Binary;
        desc.column_type = QoreColumnarColumnType::Binary;
        desc.fixed_size = fixed_size;
    } else if ((!std::strcmp(schema->format, "C") || !std::strcmp(schema->format, "S")
            || !std::strcmp(schema->format, "I") || !std::strcmp(schema->format, "L"))) {
        desc.kind = QoreColumnarTypeKind::Int;
        desc.column_type = QoreColumnarColumnType::Int;
    } else if (!std::strcmp(schema->format, "tdD") || !std::strcmp(schema->format, "tdm")) {
        desc.kind = QoreColumnarTypeKind::Date;
        desc.column_type = QoreColumnarColumnType::Date;
        desc.time_unit = !std::strcmp(schema->format, "tdD") ? "s" : "ms";
    } else if (qore_arrow_parse_timestamp_format(schema->format, unit, timezone)) {
        desc.kind = QoreColumnarTypeKind::Timestamp;
        desc.column_type = QoreColumnarColumnType::Date;
        desc.time_unit = std::move(unit);
        desc.timezone = std::move(timezone);
        if (qore_arrow_time_unit_char(desc.time_unit) == 'u') {
            desc.buffer_type = QoreBufferElementType::Int64;
        }
    } else if (qore_arrow_parse_duration_format(schema->format, unit)) {
        desc.kind = QoreColumnarTypeKind::Duration;
        desc.column_type = QoreColumnarColumnType::Date;
        desc.time_unit = std::move(unit);
        if (qore_arrow_time_unit_char(desc.time_unit) == 'u') {
            desc.buffer_type = QoreBufferElementType::Int64;
        }
    } else if (qore_arrow_parse_time_format(schema->format, unit)) {
        desc.kind = QoreColumnarTypeKind::Date;
        desc.column_type = QoreColumnarColumnType::Date;
        desc.time_unit = std::move(unit);
    } else if (!std::strcmp(schema->format, "+l")) {
        desc.kind = QoreColumnarTypeKind::List;
        desc.column_type = QoreColumnarColumnType::Auto;
    } else if (!std::strcmp(schema->format, "+L")) {
        desc.kind = QoreColumnarTypeKind::LargeList;
        desc.column_type = QoreColumnarColumnType::Auto;
    } else if (qore_arrow_parse_int_suffix(schema->format, "+w:", fixed_size)) {
        desc.kind = QoreColumnarTypeKind::FixedSizeList;
        desc.column_type = QoreColumnarColumnType::Auto;
        desc.fixed_size = fixed_size;
    } else if (!std::strcmp(schema->format, "+s")) {
        desc.kind = QoreColumnarTypeKind::Struct;
        desc.column_type = QoreColumnarColumnType::Auto;
    } else if (!std::strcmp(schema->format, "+m")) {
        desc.kind = QoreColumnarTypeKind::Map;
        desc.column_type = QoreColumnarColumnType::Auto;
        if (schema->n_children == 1 && schema->children && schema->children[0] && schema->children[0]->children
                && schema->children[0]->n_children >= 2 && schema->children[0]->children[0]
                && schema->children[0]->children[1]) {
            QoreColumnarTypeDescriptor key = qore_arrow_schema_to_descriptor(schema->children[0]->children[0], xsink,
                depth + 1);
            if (*xsink) {
                return desc;
            }
            key.name = "key";
            key.nullable = false;
            desc.children.push_back(std::move(key));
            QoreColumnarTypeDescriptor item = qore_arrow_schema_to_descriptor(schema->children[0]->children[1], xsink,
                depth + 1);
            if (*xsink) {
                return desc;
            }
            item.name = "item";
            desc.children.push_back(std::move(item));
            return desc;
        }
    } else {
        desc.kind = QoreColumnarTypeKind::Auto;
        desc.column_type = QoreColumnarColumnType::Auto;
    }

    for (int64_t i = 0; i < schema->n_children; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "importing Arrow schema children")) {
            return desc;
        }
        desc.children.push_back(qore_arrow_schema_to_descriptor(schema->children[i], xsink, depth + 1));
        if (*xsink) {
            return desc;
        }
    }
    return desc;
}

static QoreValue qore_arrow_value_at(const ArrowSchema* schema, const ArrowArray* array, int64_t index,
        ExceptionSink* xsink);

static QoreListNode* qore_arrow_list_to_qore(const ArrowSchema* schema, const ArrowArray* array,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int64_t i = 0; i < array->length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "importing Arrow values")) {
            return nullptr;
        }
        rv->push(qore_arrow_value_at(schema, array, i, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

static QoreValue qore_arrow_unsigned_value_at(const ArrowSchema* schema, const ArrowArray* array, int64_t physical,
        ExceptionSink* xsink) {
    if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow unsigned integer array '%s' has invalid fixed-width buffers",
            schema->name ? schema->name : "");
        return QoreValue();
    }
    const uint8_t* data = static_cast<const uint8_t*>(array->buffers[1]);
    if (!std::strcmp(schema->format, "C")) {
        return static_cast<int64_t>(reinterpret_cast<const uint8_t*>(data)[physical]);
    }
    if (!std::strcmp(schema->format, "S")) {
        return static_cast<int64_t>(reinterpret_cast<const uint16_t*>(data)[physical]);
    }
    if (!std::strcmp(schema->format, "I")) {
        return static_cast<int64_t>(reinterpret_cast<const uint32_t*>(data)[physical]);
    }
    if (!std::strcmp(schema->format, "L")) {
        uint64_t value = reinterpret_cast<const uint64_t*>(data)[physical];
        if (value <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
            return static_cast<int64_t>(value);
        }
        std::string str = std::to_string(value);
        return new QoreNumberNode(str.c_str());
    }
    return QoreValue();
}

static int qore_arrow_integer_index_at(const ArrowSchema* schema, const ArrowArray* array, int64_t index,
        int64_t& value, ExceptionSink* xsink) {
    int64_t physical = array->offset + index;
    int32_t precision = 0;
    int32_t scale = 0;
    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (qore_arrow_format_to_buffer_type(schema->format, element_type, precision, scale)) {
        if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow dictionary index array '%s' has invalid fixed-width buffers",
                schema->name ? schema->name : "");
            return -1;
        }
        const uint8_t* data = static_cast<const uint8_t*>(array->buffers[1]);
        switch (element_type) {
            case QoreBufferElementType::Int8:
                value = reinterpret_cast<const int8_t*>(data)[physical];
                return 0;
            case QoreBufferElementType::Int16:
                value = reinterpret_cast<const int16_t*>(data)[physical];
                return 0;
            case QoreBufferElementType::Int32:
                value = reinterpret_cast<const int32_t*>(data)[physical];
                return 0;
            case QoreBufferElementType::Int64:
                value = reinterpret_cast<const int64_t*>(data)[physical];
                return 0;
            default:
                break;
        }
    }

    if (!std::strcmp(schema->format, "C") || !std::strcmp(schema->format, "S")
            || !std::strcmp(schema->format, "I") || !std::strcmp(schema->format, "L")) {
        if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow dictionary index array '%s' has invalid fixed-width buffers",
                schema->name ? schema->name : "");
            return -1;
        }
        const uint8_t* data = static_cast<const uint8_t*>(array->buffers[1]);
        if (!std::strcmp(schema->format, "C")) {
            value = reinterpret_cast<const uint8_t*>(data)[physical];
        } else if (!std::strcmp(schema->format, "S")) {
            value = reinterpret_cast<const uint16_t*>(data)[physical];
        } else if (!std::strcmp(schema->format, "I")) {
            value = reinterpret_cast<const uint32_t*>(data)[physical];
        } else {
            uint64_t uvalue = reinterpret_cast<const uint64_t*>(data)[physical];
            if (uvalue > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                xsink->raiseException("ARROW-C-DATA-ERROR",
                    "Arrow dictionary index array '%s' has uint64 index value outside Qore int64 range",
                    schema->name ? schema->name : "");
                return -1;
            }
            value = static_cast<int64_t>(uvalue);
        }
        return 0;
    }

    xsink->raiseException("ARROW-C-DATA-ERROR",
        "Arrow dictionary index array '%s' has unsupported index format '%s'",
        schema->name ? schema->name : "", schema->format ? schema->format : "<null>");
    return -1;
}

static QoreValue qore_arrow_binary_value_at(const ArrowSchema* schema, const ArrowArray* array, int64_t physical,
        ExceptionSink* xsink) {
    int32_t fixed_size = 0;
    if (qore_arrow_parse_int_suffix(schema->format, "w:", fixed_size)) {
        if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow fixed_size_binary array '%s' has invalid buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        if (physical > std::numeric_limits<int64_t>::max() / fixed_size) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow fixed_size_binary array '%s' offset exceeds Arrow int64 range",
                schema->name ? schema->name : "");
            return QoreValue();
        }
        const uint8_t* bytes = static_cast<const uint8_t*>(array->buffers[1]);
        SimpleRefHolder<BinaryNode> bin(new BinaryNode);
        bin->append(bytes + (physical * fixed_size), fixed_size);
        return bin.release();
    }

    if (std::strcmp(schema->format, "z") && std::strcmp(schema->format, "Z")) {
        return QoreValue();
    }
    if (array->n_buffers < 3 || !array->buffers[1] || (!array->buffers[2] && array->length)) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow binary array '%s' has invalid buffers", schema->name ? schema->name : "");
        return QoreValue();
    }
    int64_t begin;
    int64_t end;
    if (!std::strcmp(schema->format, "z")) {
        const int32_t* offsets = static_cast<const int32_t*>(array->buffers[1]);
        begin = offsets[physical];
        end = offsets[physical + 1];
    } else {
        const int64_t* offsets = static_cast<const int64_t*>(array->buffers[1]);
        begin = offsets[physical];
        end = offsets[physical + 1];
    }
    if (begin < 0 || end < begin) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow binary array '%s' has invalid offsets", schema->name ? schema->name : "");
        return QoreValue();
    }
    const char* bytes = static_cast<const char*>(array->buffers[2]);
    SimpleRefHolder<BinaryNode> bin(new BinaryNode);
    bin->append(bytes + begin, static_cast<size_t>(end - begin));
    return bin.release();
}

static DateTimeNode* qore_arrow_make_absolute_from_microseconds(const AbstractQoreZoneInfo* zone, int64_t value) {
    int64_t secs = value / 1000000;
    int us = static_cast<int>(value % 1000000);
    if (us < 0) {
        --secs;
        us += 1000000;
    }
    return DateTimeNode::makeAbsolute(zone, secs, us);
}

static DateTimeNode* qore_arrow_make_relative_from_microseconds(int64_t value) {
    int64_t secs = value / 1000000;
    int us = static_cast<int>(value % 1000000);
    if (us < 0) {
        --secs;
        us += 1000000;
    }
    return DateTimeNode::makeRelative(0, 0, 0, 0, 0, secs, us);
}

static QoreValue qore_arrow_temporal_value_at(const ArrowSchema* schema, const ArrowArray* array, int64_t physical,
        ExceptionSink* xsink) {
    if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow temporal array '%s' has invalid fixed-width buffers", schema->name ? schema->name : "");
        return QoreValue();
    }
    const uint8_t* data = static_cast<const uint8_t*>(array->buffers[1]);

    if (!std::strcmp(schema->format, "tdD")) {
        int64_t days = reinterpret_cast<const int32_t*>(data)[physical];
        return DateTimeNode::makeAbsolute(currentTZ(), days * 86400, 0);
    }
    if (!std::strcmp(schema->format, "tdm")) {
        int64_t ms = reinterpret_cast<const int64_t*>(data)[physical];
        int64_t microseconds = 0;
        if (qore_arrow_temporal_to_microseconds(ms, 'm', microseconds, xsink, "importing Arrow date64 value")) {
            return QoreValue();
        }
        return qore_arrow_make_absolute_from_microseconds(currentTZ(), microseconds);
    }

    std::string unit;
    std::string timezone;
    if (qore_arrow_parse_timestamp_format(schema->format, unit, timezone)) {
        int64_t raw = reinterpret_cast<const int64_t*>(data)[physical];
        const AbstractQoreZoneInfo* zone = currentTZ();
        if (!timezone.empty()) {
            zone = find_create_timezone(timezone.c_str(), xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        int64_t microseconds = 0;
        if (qore_arrow_temporal_to_microseconds(raw, schema->format[2], microseconds, xsink,
                "importing Arrow timestamp value")) {
            return QoreValue();
        }
        return qore_arrow_make_absolute_from_microseconds(zone, microseconds);
    }
    if (qore_arrow_parse_duration_format(schema->format, unit)) {
        int64_t raw = reinterpret_cast<const int64_t*>(data)[physical];
        int64_t microseconds = 0;
        if (qore_arrow_temporal_to_microseconds(raw, schema->format[2], microseconds, xsink,
                "importing Arrow duration value")) {
            return QoreValue();
        }
        return qore_arrow_make_relative_from_microseconds(microseconds);
    }
    if (qore_arrow_parse_time_format(schema->format, unit)) {
        bool wide = schema->format[2] == 'u' || schema->format[2] == 'n';
        int64_t raw = wide ? reinterpret_cast<const int64_t*>(data)[physical]
            : reinterpret_cast<const int32_t*>(data)[physical];
        int64_t microseconds = 0;
        if (qore_arrow_temporal_to_microseconds(raw, schema->format[2], microseconds, xsink,
                "importing Arrow time value")) {
            return QoreValue();
        }
        return qore_arrow_make_relative_from_microseconds(microseconds);
    }

    return QoreValue();
}

static QoreValue qore_arrow_value_at(const ArrowSchema* schema, const ArrowArray* array, int64_t index,
        ExceptionSink* xsink) {
    if (qore_arrow_array_is_null(array, index)) {
        return QoreValue();
    }

    int64_t physical = array->offset + index;
    if (schema->dictionary || array->dictionary) {
        if (!schema->dictionary || !array->dictionary) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow dictionary array '%s' is missing dictionary schema or array",
                schema->name ? schema->name : "");
            return QoreValue();
        }
        int64_t dictionary_index = 0;
        if (qore_arrow_integer_index_at(schema, array, index, dictionary_index, xsink)) {
            return QoreValue();
        }
        if (dictionary_index < 0 || dictionary_index >= array->dictionary->length) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow dictionary array '%s' index " QLLD " out of range (0.." QLLD ")",
                schema->name ? schema->name : "", (int64)dictionary_index, (int64)(array->dictionary->length - 1));
            return QoreValue();
        }
        return qore_arrow_value_at(schema->dictionary, array->dictionary, dictionary_index, xsink);
    }

    int32_t precision = 0;
    int32_t scale = 0;
    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (qore_arrow_format_to_buffer_type(schema->format, element_type, precision, scale)) {
        if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow array '%s' has invalid fixed-width buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        const uint8_t* data = static_cast<const uint8_t*>(array->buffers[1]);
        switch (element_type) {
            case QoreBufferElementType::Int8:
                return static_cast<int64_t>(reinterpret_cast<const int8_t*>(data)[physical]);
            case QoreBufferElementType::Int16:
                return static_cast<int64_t>(reinterpret_cast<const int16_t*>(data)[physical]);
            case QoreBufferElementType::Int32:
                return static_cast<int64_t>(reinterpret_cast<const int32_t*>(data)[physical]);
            case QoreBufferElementType::Int64:
                return reinterpret_cast<const int64_t*>(data)[physical];
            case QoreBufferElementType::Float32:
                return static_cast<double>(reinterpret_cast<const float*>(data)[physical]);
            case QoreBufferElementType::Float64:
                return reinterpret_cast<const double*>(data)[physical];
            case QoreBufferElementType::Bool:
                return qore_arrow_get_bit(data, static_cast<size_t>(physical));
            case QoreBufferElementType::Decimal128: {
                std::string value = qore_arrow_decimal_to_string(data, physical, scale);
                return new QoreNumberNode(value.c_str());
            }
            default:
                break;
        }
    }

    if (!std::strcmp(schema->format, "C") || !std::strcmp(schema->format, "S")
            || !std::strcmp(schema->format, "I") || !std::strcmp(schema->format, "L")) {
        return qore_arrow_unsigned_value_at(schema, array, physical, xsink);
    }

    if (!std::strcmp(schema->format, "u") || !std::strcmp(schema->format, "U")) {
        if (array->n_buffers < 3 || !array->buffers[1] || (!array->buffers[2] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow string array '%s' has invalid buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        int64_t begin;
        int64_t end;
        if (!std::strcmp(schema->format, "u")) {
            const int32_t* offsets = static_cast<const int32_t*>(array->buffers[1]);
            begin = offsets[physical];
            end = offsets[physical + 1];
        } else {
            const int64_t* offsets = static_cast<const int64_t*>(array->buffers[1]);
            begin = offsets[physical];
            end = offsets[physical + 1];
        }
        if (begin < 0 || end < begin) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow string array '%s' has invalid offsets", schema->name ? schema->name : "");
            return QoreValue();
        }
        const char* bytes = static_cast<const char*>(array->buffers[2]);
        return QoreValue::makeStringValue(bytes + begin, static_cast<size_t>(end - begin), QCS_UTF8);
    }

    int32_t fixed_size = 0;
    if (!std::strcmp(schema->format, "z") || !std::strcmp(schema->format, "Z")
            || qore_arrow_parse_int_suffix(schema->format, "w:", fixed_size)) {
        return qore_arrow_binary_value_at(schema, array, physical, xsink);
    }

    std::string unit;
    std::string timezone;
    if (!std::strcmp(schema->format, "tdD") || !std::strcmp(schema->format, "tdm")
            || qore_arrow_parse_timestamp_format(schema->format, unit, timezone)
            || qore_arrow_parse_duration_format(schema->format, unit)
            || qore_arrow_parse_time_format(schema->format, unit)) {
        return qore_arrow_temporal_value_at(schema, array, physical, xsink);
    }

    if (!std::strcmp(schema->format, "+l") || !std::strcmp(schema->format, "+L")) {
        if (schema->n_children != 1 || array->n_children != 1 || array->n_buffers < 2 || !array->buffers[1]) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow list array '%s' has invalid children or buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        int64_t begin;
        int64_t end;
        if (!std::strcmp(schema->format, "+l")) {
            const int32_t* offsets = static_cast<const int32_t*>(array->buffers[1]);
            begin = offsets[physical];
            end = offsets[physical + 1];
        } else {
            const int64_t* offsets = static_cast<const int64_t*>(array->buffers[1]);
            begin = offsets[physical];
            end = offsets[physical + 1];
        }
        if (begin < 0 || end < begin) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow list array '%s' has invalid offsets", schema->name ? schema->name : "");
            return QoreValue();
        }
        ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
        for (int64_t i = begin; i < end; ++i) {
            if (i != begin && !((i - begin) % 100) && qore_check_cancel(xsink, "importing Arrow list value")) {
                return QoreValue();
            }
            list->push(qore_arrow_value_at(schema->children[0], array->children[0], i, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return list.release();
    }

    if (qore_arrow_parse_int_suffix(schema->format, "+w:", fixed_size)) {
        if (schema->n_children != 1 || array->n_children != 1 || array->n_buffers < 1) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow fixed_size_list array '%s' has invalid children or buffers",
                schema->name ? schema->name : "");
            return QoreValue();
        }
        ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
        if (physical > std::numeric_limits<int64_t>::max() / fixed_size) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow fixed_size_list array '%s' child offset exceeds Arrow int64 range",
                schema->name ? schema->name : "");
            return QoreValue();
        }
        int64_t begin = physical * fixed_size;
        if (begin > std::numeric_limits<int64_t>::max() - fixed_size) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow fixed_size_list array '%s' child range exceeds Arrow int64 range",
                schema->name ? schema->name : "");
            return QoreValue();
        }
        int64_t end = begin + fixed_size;
        for (int64_t i = begin; i < end; ++i) {
            if (i != begin && !((i - begin) % 100)
                    && qore_check_cancel(xsink, "importing Arrow fixed_size_list value")) {
                return QoreValue();
            }
            list->push(qore_arrow_value_at(schema->children[0], array->children[0], i, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return list.release();
    }

    if (!std::strcmp(schema->format, "+s")) {
        if (schema->n_children != array->n_children) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow struct array '%s' has " QLLD " schema children and " QLLD " array children",
                schema->name ? schema->name : "", (int64)schema->n_children, (int64)array->n_children);
            return QoreValue();
        }
        ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), xsink);
        for (int64_t i = 0; i < schema->n_children; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "importing Arrow struct value")) {
                return QoreValue();
            }
            hash->setKeyValue(schema->children[i]->name ? schema->children[i]->name : "",
                qore_arrow_value_at(schema->children[i], array->children[i], physical, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return hash.release();
    }

    if (!std::strcmp(schema->format, "+m")) {
        if (schema->n_children != 1 || array->n_children != 1 || array->n_buffers < 2 || !array->buffers[1]
                || !schema->children[0] || !array->children[0] || schema->children[0]->n_children < 2
                || array->children[0]->n_children < 2) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow map array '%s' has invalid entries child or buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        const int32_t* offsets = static_cast<const int32_t*>(array->buffers[1]);
        int64_t begin = offsets[physical];
        int64_t end = offsets[physical + 1];
        if (begin < 0 || end < begin) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow map array '%s' has invalid offsets", schema->name ? schema->name : "");
            return QoreValue();
        }
        const ArrowSchema* entries_schema = schema->children[0];
        const ArrowArray* entries_array = array->children[0];
        ReferenceHolder<QoreHashNode> hash(new QoreHashNode(autoTypeInfo), xsink);
        for (int64_t i = begin; i < end; ++i) {
            if (i != begin && !((i - begin) % 100) && qore_check_cancel(xsink, "importing Arrow map value")) {
                return QoreValue();
            }
            int64_t entry_index = entries_array->offset + i;
            ValueHolder key(qore_arrow_value_at(entries_schema->children[0], entries_array->children[0], entry_index,
                xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
            QoreStringValueHelper key_str(*key, QCS_UTF8, xsink);
            if (*xsink) {
                return QoreValue();
            }
            // a map key with a NUL character cannot be a hash key
            if (QoreHashNode::checkKey(key_str->c_str(), key_str->size(), xsink)) {
                return QoreValue();
            }
            hash->setKeyValue(key_str->c_str(),
                qore_arrow_value_at(entries_schema->children[1], entries_array->children[1], entry_index, xsink),
                xsink);
            if (*xsink) {
                return QoreValue();
            }
        }
        return hash.release();
    }

    xsink->raiseException("ARROW-C-DATA-ERROR", "unsupported Arrow C Data format '%s' for column '%s'",
        schema->format ? schema->format : "<null>", schema->name ? schema->name : "");
    return QoreValue();
}

static QoreValue qore_arrow_import_top_level_column(const ArrowSchema* schema, const ArrowArray* array,
        std::shared_ptr<const void> owner, const QoreColumnarTypeDescriptor& desc, ExceptionSink* xsink) {
    if (schema->dictionary || array->dictionary) {
        ReferenceHolder<QoreListNode> values(qore_arrow_list_to_qore(schema, array, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        return values.release();
    }

    int32_t precision = 0;
    int32_t scale = 0;
    QoreBufferElementType element_type = QoreBufferElementType::Invalid;
    if (qore_arrow_format_to_buffer_type(schema->format, element_type, precision, scale)) {
        if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow fixed-width array '%s' has invalid buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        bool nullable = desc.nullable || array->null_count > 0 || (array->n_buffers > 0 && array->buffers[0]);
        if (element_type == QoreBufferElementType::Decimal128) {
            return QoreBufferNode::wrapExternalStorage(element_type, nullable, static_cast<size_t>(array->offset),
                static_cast<size_t>(array->length), array->buffers[1],
                array->n_buffers > 0 ? static_cast<const uint8_t*>(array->buffers[0]) : nullptr,
                owner, array->null_count, precision, scale, xsink);
        }
        return QoreBufferNode::wrapExternalStorage(element_type, nullable, static_cast<size_t>(array->offset),
            static_cast<size_t>(array->length), array->buffers[1],
            array->n_buffers > 0 ? static_cast<const uint8_t*>(array->buffers[0]) : nullptr,
            owner, array->null_count, xsink);
    }

    if (!std::strcmp(schema->format, "u") || !std::strcmp(schema->format, "U")) {
        ReferenceHolder<QoreListNode> values(qore_arrow_list_to_qore(schema, array, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        return new QoreBufferNode(QoreBufferElementType::String, desc.nullable || array->null_count > 0,
            *values, xsink);
    }

    if ((desc.kind == QoreColumnarTypeKind::Timestamp || desc.kind == QoreColumnarTypeKind::Duration)
            && qore_arrow_time_unit_char(desc.time_unit) == 'u') {
        if (array->n_buffers < 2 || (!array->buffers[1] && array->length)) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow temporal array '%s' has invalid buffers", schema->name ? schema->name : "");
            return QoreValue();
        }
        bool nullable = desc.nullable || array->null_count > 0 || (array->n_buffers > 0 && array->buffers[0]);
        return QoreBufferNode::wrapExternalStorage(QoreBufferElementType::Int64, nullable,
            static_cast<size_t>(array->offset), static_cast<size_t>(array->length), array->buffers[1],
            array->n_buffers > 0 ? static_cast<const uint8_t*>(array->buffers[0]) : nullptr,
            owner, array->null_count, xsink);
    }

    ReferenceHolder<QoreListNode> values(qore_arrow_list_to_qore(schema, array, xsink), xsink);
    if (*xsink) {
        return QoreValue();
    }
    return values.release();
}

}

const char* qore_columnar_column_type_name(QoreColumnarColumnType type) {
    switch (type) {
        case QoreColumnarColumnType::Bool:
            return "bool";
        case QoreColumnarColumnType::Int:
            return "int";
        case QoreColumnarColumnType::Float:
            return "float";
        case QoreColumnarColumnType::Number:
            return "number";
        case QoreColumnarColumnType::String:
            return "string";
        case QoreColumnarColumnType::Date:
            return "date";
        case QoreColumnarColumnType::Binary:
            return "binary";
        case QoreColumnarColumnType::Auto:
        default:
            return "auto";
    }
}

const char* qore_columnar_type_kind_name(QoreColumnarTypeKind kind) {
    switch (kind) {
        case QoreColumnarTypeKind::Bool:
            return "bool";
        case QoreColumnarTypeKind::Int:
            return "int";
        case QoreColumnarTypeKind::Float:
            return "float";
        case QoreColumnarTypeKind::Number:
            return "number";
        case QoreColumnarTypeKind::String:
            return "string";
        case QoreColumnarTypeKind::Date:
            return "date";
        case QoreColumnarTypeKind::Binary:
            return "binary";
        case QoreColumnarTypeKind::Timestamp:
            return "timestamp";
        case QoreColumnarTypeKind::Duration:
            return "duration";
        case QoreColumnarTypeKind::Decimal128:
            return "decimal128";
        case QoreColumnarTypeKind::List:
            return "list";
        case QoreColumnarTypeKind::LargeList:
            return "large_list";
        case QoreColumnarTypeKind::FixedSizeList:
            return "fixed_size_list";
        case QoreColumnarTypeKind::Struct:
            return "struct";
        case QoreColumnarTypeKind::Map:
            return "map";
        case QoreColumnarTypeKind::Dictionary:
            return "dictionary";
        case QoreColumnarTypeKind::Auto:
        default:
            return "auto";
    }
}

QoreColumnarResult::Column::Column(std::string n_name, QoreColumnarColumnType n_column_type,
        QoreBufferElementType n_buffer_type, bool n_nullable, std::string n_native_type, QoreValue n_data)
        : name(std::move(n_name)), column_type(n_column_type), buffer_type(n_buffer_type), nullable(n_nullable),
        native_type(std::move(n_native_type)), data(n_data) {
    schema = columnar_descriptor_from_flat(column_type, buffer_type, nullable, native_type.c_str());
    schema.name = name;
}

QoreColumnarResult::Column::Column(std::string n_name, const QoreColumnarTypeDescriptor& n_schema,
        QoreValue n_data) : name(std::move(n_name)), column_type(n_schema.column_type),
        buffer_type(n_schema.buffer_type), nullable(n_schema.nullable), native_type(n_schema.native_type),
        schema(n_schema), data(n_data) {
    schema.name = name;
}

QoreColumnarResult::Column::Column(Column&& old) noexcept
        : name(std::move(old.name)), column_type(old.column_type), buffer_type(old.buffer_type),
        nullable(old.nullable), native_type(std::move(old.native_type)), schema(std::move(old.schema)),
        data(old.data) {
    old.data = QoreValue();
}

QoreColumnarResult::Column& QoreColumnarResult::Column::operator=(Column&& old) noexcept {
    if (this != &old) {
        ExceptionSink xsink;
        data.discard(&xsink);
        name = std::move(old.name);
        column_type = old.column_type;
        buffer_type = old.buffer_type;
        nullable = old.nullable;
        native_type = std::move(old.native_type);
        schema = std::move(old.schema);
        data = old.data;
        old.data = QoreValue();
    }
    return *this;
}

QoreColumnarResult::Column::~Column() {
    ExceptionSink xsink;
    data.discard(&xsink);
}

QoreColumnarResult::QoreColumnarResult() {
}

QoreColumnarResult::~QoreColumnarResult() {
}

int qore_columnar_result_private::setRowCount(size_t n_rows, ExceptionSink* xsink) {
    if (!b->columns.empty() && b->row_count != n_rows) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR",
            "column has " QLLD " rows, expected " QLLD, (int64)n_rows, (int64)b->row_count);
        return -1;
    }
    b->row_count = n_rows;
    return 0;
}

int QoreColumnarResult::addColumn(const char* name, QoreValue data, QoreColumnarColumnType column_type,
        QoreBufferElementType buffer_type, bool nullable, const char* native_type, ExceptionSink* xsink) {
    QoreColumnarTypeDescriptor schema = columnar_descriptor_from_flat(column_type, buffer_type, nullable,
        native_type);
    return addColumn(name, data, schema, xsink);
}

int QoreColumnarResult::addColumn(const char* name, QoreValue data, const QoreColumnarTypeDescriptor& schema,
        ExceptionSink* xsink) {
    return qore_columnar_result_private(this).addColumnIntern(name, data, schema, COLUMNAR_ADD_CONVERT | COLUMNAR_ADD_CHECK, "COLUMNAR-SCHEMA-ERROR",
        xsink);
}

int qore_columnar_result_private::addColumnIntern(const char* name, QoreValue data, const QoreColumnarTypeDescriptor& schema,
        int flags, const char* err, ExceptionSink* xsink) {
    bool script_values = flags & COLUMNAR_ADD_SCRIPT_VALUES;
    ValueHolder data_holder(data, xsink);
    size_t size = columnar_value_size(data);
    if (data.getType() != NT_LIST && data.getType() != NT_BUFFER) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR",
            "column '%s' has type '%s'; expected list or buffer", name, data.getTypeName());
        return -1;
    }
    if (setRowCount(size, xsink)) {
        return -1;
    }

    if ((flags & COLUMNAR_ADD_CONVERT) && data.getType() == NT_LIST) {
        const QoreListNode* source = data.get<const QoreListNode>();
        ColumnarShape shape;
        if (columnar_dense_shape_from_schema(schema, shape)) {
            if (!shape.nullable) {
                shape.nullable = columnar_list_has_nulls(source, xsink);
                if (*xsink) {
                    return -1;
                }
            }

            QoreColumnarTypeDescriptor column_schema = columnar_descriptor_from_shape(shape, schema.native_type.c_str());
            column_schema.name = schema.name;
            ValueHolder column_value(columnar_make_column_value(source, shape, name, script_values, xsink),
                xsink);
            if (*xsink) {
                columnar_add_column_to_buffer_error(name, xsink);
                return -1;
            }
            if ((flags & COLUMNAR_ADD_CHECK) && columnar_check_column(name, column_schema, *column_value,
                    flags & COLUMNAR_ADD_STRICT, err, xsink)) {
                return -1;
            }

            b->columns.emplace_back(name, column_schema, column_value.release());
            return 0;
        }
    }

    if (flags & COLUMNAR_ADD_CHECK) {
        QoreColumnarTypeDescriptor column_schema = schema;
        if (columnar_check_column(name, column_schema, data, flags & COLUMNAR_ADD_STRICT, err, xsink)) {
            return -1;
        }
        b->columns.emplace_back(name, column_schema, data_holder.release());
        return 0;
    }

    b->columns.emplace_back(name, schema, data_holder.release());
    return 0;
}

//! Sets the shape of a list column given to fromColumnHash() from a kind or buffer type given in its description
/** The kind of the schema gives the storage of the column: a scalar kind a buffer of its type (or of the buffer type
    given), whose element type the values must have, and a number, binary, list, struct or map kind a list, whose
    values are checked against the kind when the column is added.  A dictionary column is stored as its value kind.
    A temporal or decimal128 column was set up by columnar_shape_apply_schema(); an auto column keeps the inferred
    shape.  An int column with number values and no buffer type given is a list, whose numbers must have no
    fractional part.
*/
static int columnar_shape_from_explicit_schema(const char* name, QoreColumnarTypeDescriptor& schema,
        const QoreColumnarTypeDescriptor& base, const QoreListNode* source, ColumnarShape& shape,
        ExceptionSink* xsink) {
    const QoreColumnarTypeDescriptor* storage = &schema;
    if (schema.kind == QoreColumnarTypeKind::Dictionary && !schema.children.empty()) {
        storage = &schema.children[0];
    }
    // the buffer type of the inferred shape is not one given with another kind
    QoreBufferElementType buffer_type = schema.kind != base.kind && schema.buffer_type == base.buffer_type
        ? QoreBufferElementType::Invalid : schema.buffer_type;
    switch (storage->kind) {
        case QoreColumnarTypeKind::Bool:
        case QoreColumnarTypeKind::Int:
        case QoreColumnarTypeKind::Float:
        case QoreColumnarTypeKind::String: {
            // an int column with number values, which an int buffer cannot hold, is a list, as when it is imported
            // from Arrow data with unsigned 64-bit integers; its values are checked when the column is added
            if (storage->kind == QoreColumnarTypeKind::Int && buffer_type == QoreBufferElementType::Invalid
                    && source) {
                const qore_list_private* lp = qore_list_private::get(source);
                for (size_t i = 0; i < lp->length; ++i) {
                    if (columnar_value_type(lp->entry[i]) == NT_NUMBER) {
                        shape.column_type = QoreColumnarColumnType::Int;
                        shape.buffer_type = QoreBufferElementType::Invalid;
                        shape.kind = storage->kind;
                        shape.element_type = autoTypeInfo;
                        shape.dense = false;
                        schema.buffer_type = QoreBufferElementType::Invalid;
                        return 0;
                    }
                }
            }
            if (buffer_type == QoreBufferElementType::Invalid) {
                buffer_type = storage->kind == QoreColumnarTypeKind::Bool ? QoreBufferElementType::Bool
                    : storage->kind == QoreColumnarTypeKind::Int ? QoreBufferElementType::Int64
                    : storage->kind == QoreColumnarTypeKind::Float ? QoreBufferElementType::Float64
                    : QoreBufferElementType::String;
            }
            if (!columnar_kind_accepts_buffer(*storage, buffer_type)) {
                xsink->raiseException("COLUMNAR-SCHEMA-ERROR", "column '%s' has kind '%s', which cannot be stored "
                    "in a buffer<%s>", name, qore_columnar_type_kind_name(schema.kind),
                    qore_buffer_element_type_name(buffer_type));
                return -1;
            }
            shape.column_type = columnar_flat_type_from_kind(storage->kind);
            shape.buffer_type = buffer_type;
            shape.kind = storage->kind;
            shape.element_type = autoTypeInfo;
            shape.dense = true;
            shape.exact_values = true;
            schema.buffer_type = buffer_type;
            return 0;
        }
        case QoreColumnarTypeKind::Number:
        case QoreColumnarTypeKind::Binary:
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList:
        case QoreColumnarTypeKind::Struct:
        case QoreColumnarTypeKind::Map:
            if (buffer_type != QoreBufferElementType::Invalid) {
                xsink->raiseException("COLUMNAR-SCHEMA-ERROR", "column '%s' has kind '%s', which is stored in a "
                    "list and cannot have buffer type '%s'", name, qore_columnar_type_kind_name(schema.kind),
                    qore_buffer_element_type_name(buffer_type));
                return -1;
            }
            shape.column_type = columnar_flat_type_from_kind(storage->kind);
            shape.buffer_type = QoreBufferElementType::Invalid;
            shape.kind = storage->kind;
            // the values are checked against the kind when the column is added
            shape.element_type = autoTypeInfo;
            shape.dense = false;
            schema.buffer_type = QoreBufferElementType::Invalid;
            return 0;
        default:
            return 0;
    }
}

QoreColumnarResult* QoreColumnarResult::fromColumnHash(const QoreHashNode* columns, const QoreHashNode* desc,
        ExceptionSink* xsink) {
    return qore_columnar_result_private::fromColumnHashIntern(columns, desc, false, xsink);
}

QoreColumnarResult* qore_columnar_result_private::fromScriptColumnHash(const QoreHashNode* columns, const QoreHashNode* desc,
        ExceptionSink* xsink) {
    return fromColumnHashIntern(columns, desc, true, xsink);
}

QoreColumnarResult* qore_columnar_result_private::fromColumnHashIntern(const QoreHashNode* columns, const QoreHashNode* desc,
        bool script_values, ExceptionSink* xsink) {
    assert(xsink);
    if (!columns) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR", "columnar result creation requires a column hash");
        return nullptr;
    }

    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    ConstHashIterator i(columns);
    while (i.next()) {
        if (rv->numColumns() && !(rv->numColumns() % 100)
                && qore_check_cancel(xsink, "columnar DBI result conversion")) {
            return nullptr;
        }

        QoreValue value = i.get();
        const QoreHashNode* column_desc = columnar_get_desc_column(desc, i.getKey());
        std::string native_type = columnar_get_desc_string(column_desc, "native_type");
        // the native type is passed on as a C string, so a value with a NUL character, which would be cut at the NUL
        // character, is refused
        if (q_check_no_nul(native_type.data(), native_type.size(), "native type", "native types",
                "COLUMNAR-RESULT-ERROR", xsink)) {
            return nullptr;
        }

        if (value.getType() == NT_BUFFER) {
            const QoreBufferNode* buffer = value.get<const QoreBufferNode>();
            QoreColumnarTypeDescriptor schema = columnar_descriptor_from_flat(
                columnar_type_from_buffer(buffer->getElementType()), buffer->getElementType(),
                buffer->hasNullableElements(), native_type.c_str());
            if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
                schema.kind = QoreColumnarTypeKind::Decimal128;
                schema.column_type = QoreColumnarColumnType::Number;
                schema.precision = buffer->getDecimalPrecision();
                schema.scale = buffer->getDecimalScale();
            }
            schema = columnar_descriptor_from_desc(column_desc, schema, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (buffer->getElementType() == QoreBufferElementType::Decimal128) {
                // the precision and scale of a decimal buffer column are those of the buffer; a number column
                // in a buffer<decimal128> is a decimal128 column, and any other kind is checked below
                if (schema.kind == QoreColumnarTypeKind::Number || schema.kind == QoreColumnarTypeKind::Auto) {
                    schema.kind = QoreColumnarTypeKind::Decimal128;
                    schema.column_type = QoreColumnarColumnType::Number;
                }
                schema.precision = buffer->getDecimalPrecision();
                schema.scale = buffer->getDecimalScale();
            }
            // the buffer is the column data as given, so the schema is checked against it strictly
            if (qore_columnar_result_private(rv).addColumnIntern(i.getKey(), value.refSelf(), schema, COLUMNAR_ADD_CHECK | COLUMNAR_ADD_STRICT
                | (script_values ? COLUMNAR_ADD_SCRIPT_VALUES : 0),
                    "COLUMNAR-SCHEMA-ERROR", xsink)) {
                return nullptr;
            }
            continue;
        }

        if (value.getType() != NT_LIST) {
            xsink->raiseException("COLUMNAR-RESULT-ERROR",
                "column '%s' has type '%s'; expected list or buffer", i.getKey(), value.getTypeName());
            return nullptr;
        }

        const QoreListNode* source = value.get<const QoreListNode>();
        ColumnarShape shape;
        if (columnar_shape_from_desc(column_desc, shape)) {
            if (!shape.nullable) {
                shape.nullable = columnar_list_has_nulls(source, xsink);
            }
        } else {
            shape = columnar_infer_list_shape(source, xsink);
        }
        if (*xsink) {
            return nullptr;
        }

        QoreColumnarTypeDescriptor base = columnar_descriptor_from_shape(shape, native_type.c_str());
        QoreColumnarTypeDescriptor schema = columnar_descriptor_from_desc(column_desc, base, xsink);
        if (*xsink) {
            return nullptr;
        }
        columnar_shape_apply_schema(shape, schema);
        // a kind or buffer type given in the description gives the storage of the column (qore#6214)
        if ((schema.kind != base.kind || schema.buffer_type != base.buffer_type)
                && columnar_shape_from_explicit_schema(i.getKey(), schema, base, source, shape, xsink)) {
            return nullptr;
        }

        ValueHolder column_value(columnar_make_column_value(source, shape, i.getKey(), script_values, xsink),
            xsink);
        if (*xsink) {
            columnar_add_column_to_buffer_error(i.getKey(), xsink);
            return nullptr;
        }
        // the schema can come from a "schema" sub-hash of the description, whose native type can make a list column
        // that the shape left as a list a dense column, so its values are converted and checked there; the schema
        // is then checked against the storage strictly
        if (qore_columnar_result_private(rv).addColumnIntern(i.getKey(), column_value.release(), schema, COLUMNAR_ADD_CONVERT | COLUMNAR_ADD_CHECK
                | COLUMNAR_ADD_STRICT | (script_values ? COLUMNAR_ADD_SCRIPT_VALUES : 0),
                "COLUMNAR-SCHEMA-ERROR", xsink)) {
            return nullptr;
        }
    }

    return rv.release();
}

QoreColumnarResult* QoreColumnarResult::fromRows(const QoreListNode* rows, const QoreHashNode* desc,
        ExceptionSink* xsink) {
    return qore_columnar_result_private::fromRowsIntern(rows, desc, false, xsink);
}

QoreColumnarResult* qore_columnar_result_private::fromScriptRows(const QoreListNode* rows, const QoreHashNode* desc,
        ExceptionSink* xsink) {
    return fromRowsIntern(rows, desc, true, xsink);
}

QoreColumnarResult* qore_columnar_result_private::fromRowsIntern(const QoreListNode* rows, const QoreHashNode* desc,
        bool script_values, ExceptionSink* xsink) {
    assert(xsink);
    if (!rows) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR", "columnar row result creation requires a row list");
        return nullptr;
    }

    std::vector<std::string> names;
    if (desc && !desc->empty()) {
        ConstHashIterator hi(desc);
        while (hi.next()) {
            if (names.size() && !(names.size() % 100)
                    && qore_check_cancel(xsink, "columnar DBI row column collection")) {
                return nullptr;
            }
            names.push_back(hi.getKey());
        }
    } else if (!rows->empty()) {
        QoreValue first = rows->retrieveEntry(0);
        if (first.getType() != NT_HASH) {
            xsink->raiseException("COLUMNAR-RESULT-ERROR",
                "row result entry has type '%s'; expected hash", first.getTypeName());
            return nullptr;
        }
        ConstHashIterator hi(first.get<const QoreHashNode>());
        while (hi.next()) {
            if (names.size() && !(names.size() % 100)
                    && qore_check_cancel(xsink, "columnar DBI row column collection")) {
                return nullptr;
            }
            names.push_back(hi.getKey());
        }
    }

    ReferenceHolder<QoreHashNode> columns(new QoreHashNode(autoTypeInfo), xsink);
    std::vector<QoreListNode*> lists;
    lists.reserve(names.size());
    for (const std::string& name : names) {
        ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);
        lists.push_back(*list);
        columns->setKeyValue(name.c_str(), list.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    ConstListIterator li(rows);
    while (li.next()) {
        if (li.index() && !(li.index() % 100) && qore_check_cancel(xsink, "columnar DBI row conversion")) {
            return nullptr;
        }

        QoreValue row_value = li.getValue();
        if (row_value.getType() != NT_HASH) {
            xsink->raiseException("COLUMNAR-RESULT-ERROR",
                "row result entry " QLLD " has type '%s'; expected hash", (int64)li.index(),
                row_value.getTypeName());
            return nullptr;
        }

        const QoreHashNode* row = row_value.get<const QoreHashNode>();
        for (size_t n = 0; n < names.size(); ++n) {
            lists[n]->push(row->getKeyValue(names[n].c_str()).refSelf(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    return fromColumnHashIntern(*columns, desc, script_values, xsink);
}

QoreHashNode* QoreColumnarResult::serialize(ExceptionSink* xsink) const {
    assert(xsink);
    if (row_count > static_cast<size_t>(std::numeric_limits<int64>::max())) {
        xsink->raiseException("SERIALIZATION-ERROR",
            "columnar result row count " QLLD " cannot be represented in serialized data", (int64)row_count);
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("version", COLUMNAR_RESULT_SERIALIZATION_VERSION, xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("row_count", static_cast<int64>(row_count), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreListNode> serialized_columns(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "serializing columnar result columns")) {
            return nullptr;
        }

        const Column& column = columns[i];
        ReferenceHolder<QoreHashNode> ch(new QoreHashNode(autoTypeInfo), xsink);
        ch->setKeyValue("name", new QoreStringNode(column.name), xsink);
        if (*xsink) {
            return nullptr;
        }
        ch->setKeyValue("schema", columnar_descriptor_to_hash(column.schema, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        ch->setKeyValue("data", columnar_serialize_column_data(column, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        serialized_columns->push(ch.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    rv->setKeyValue("columns", serialized_columns.release(), xsink);
    return *xsink ? nullptr : rv.release();
}

QoreColumnarResult* QoreColumnarResult::deserialize(const QoreHashNode* sdata, ExceptionSink* xsink) {
    assert(xsink);
    if (!sdata) {
        xsink->raiseException("DESERIALIZATION-ERROR", "missing serialized columnar result payload");
        return nullptr;
    }

    int64 version = columnar_required_int(sdata, "version", "columnar result", xsink);
    if (*xsink) {
        return nullptr;
    }
    if (version != COLUMNAR_RESULT_SERIALIZATION_VERSION) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "unsupported columnar result serialization version " QLLD "; expecting " QLLD,
            version, COLUMNAR_RESULT_SERIALIZATION_VERSION);
        return nullptr;
    }

    int64 row_count_int = columnar_required_int(sdata, "row_count", "columnar result", xsink);
    const QoreListNode* serialized_columns = columnar_required_list(sdata, "columns", "columnar result", xsink);
    if (*xsink) {
        return nullptr;
    }
    if (row_count_int < 0) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "serialized columnar result row_count " QLLD " is invalid", row_count_int);
        return nullptr;
    }
    size_t expected_rows = static_cast<size_t>(row_count_int);
    if (static_cast<int64>(expected_rows) != row_count_int) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "serialized columnar result row_count " QLLD " cannot be represented on this platform", row_count_int);
        return nullptr;
    }

    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    for (size_t i = 0; i < serialized_columns->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "deserializing columnar result columns")) {
            return nullptr;
        }

        QoreValue column_value = serialized_columns->retrieveEntry(i);
        if (column_value.getType() != NT_HASH) {
            xsink->raiseException("DESERIALIZATION-ERROR",
                "serialized columnar result column " QLLD " has type '%s'; expecting 'hash'",
                (int64)i, column_value.getTypeName());
            return nullptr;
        }
        const QoreHashNode* column_hash = column_value.get<const QoreHashNode>();

        std::string name = columnar_required_string(column_hash, "name", "columnar result column", xsink);
        const QoreHashNode* schema_hash = columnar_required_hash(column_hash, "schema", "columnar result column",
            xsink);
        const QoreHashNode* data_hash = columnar_required_hash(column_hash, "data", "columnar result column",
            xsink);
        if (*xsink) {
            return nullptr;
        }
        // a column name is the key of the records and column hashes of the result
        if (QoreHashNode::checkKey(name.data(), name.size(), xsink)) {
            return nullptr;
        }

        QoreColumnarTypeDescriptor fallback;
        fallback.name = name;
        QoreColumnarTypeDescriptor schema = columnar_descriptor_from_desc_hash(schema_hash, fallback, xsink,
            "DESERIALIZATION-ERROR");
        if (*xsink) {
            return nullptr;
        }
        ValueHolder data(columnar_deserialize_column_data(data_hash, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        // serialized data can come from an untrusted source: its schema is checked strictly against the data, which
        // is not converted (qore#6214)
        if (qore_columnar_result_private(rv).addColumnIntern(name.c_str(), data.release(), schema, COLUMNAR_ADD_CHECK | COLUMNAR_ADD_STRICT
                | COLUMNAR_ADD_SCRIPT_VALUES,
                "DESERIALIZATION-ERROR", xsink)) {
            return nullptr;
        }
    }

    if (rv->numRows() != expected_rows) {
        xsink->raiseException("DESERIALIZATION-ERROR",
            "serialized columnar result row_count " QLLD " does not match column row count " QLLD,
            static_cast<int64>(expected_rows), static_cast<int64>(rv->numRows()));
        return nullptr;
    }

    return rv.release();
}

const QoreColumnarResult::Column* QoreColumnarResult::getColumn(size_t index) const {
    return index < columns.size() ? &columns[index] : nullptr;
}

const QoreColumnarResult::Column* QoreColumnarResult::findColumn(const char* name) const {
    for (const Column& column : columns) {
        if (!std::strcmp(column.name.c_str(), name)) {
            return &column;
        }
    }
    return nullptr;
}

QoreListNode* QoreColumnarResult::getColumnNames(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "columnar result column name list")) {
            return nullptr;
        }
        rv->push(new QoreStringNode(columns[i].name), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreListNode* QoreColumnarResult::getSchema(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "columnar result schema list")) {
            return nullptr;
        }
        const Column& column = columns[i];
        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
        h->setKeyValue("name", new QoreStringNode(column.name), xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue("type", new QoreStringNode(qore_columnar_column_type_name(column.column_type)), xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue("nullable", column.nullable, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (column.buffer_type != QoreBufferElementType::Invalid) {
            h->setKeyValue("buffer_type", new QoreStringNode(qore_buffer_element_type_name(column.buffer_type)), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        if (!column.native_type.empty()) {
            h->setKeyValue("native_type", new QoreStringNode(column.native_type), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        h->setKeyValue("schema", columnar_descriptor_to_hash(column.schema, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->push(h.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreListNode* QoreColumnarResult::getSchemaV2(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "columnar result v2 schema list")) {
            return nullptr;
        }
        rv->push(columnar_descriptor_to_hash(columns[i].schema, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreHashNode* QoreColumnarResult::toColumnHash(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "columnar result column hash")) {
            return nullptr;
        }
        rv->setKeyValue(columns[i].name.c_str(), columns[i].data.refSelf(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

//! Materialize a temporal int64 buffer column into a list<date>.
/** Only called from the temporal branch of toMaterializedColumnHash() — caller
    has already verified \c column.schema is temporal and \c column.data is a
    \c buffer<int64>.  Null entries (returned by getReferencedEntry() when the
    underlying buffer slot is NULL) round-trip as NOTHING, in a \c list<*date> for a nullable column.
*/
static QoreListNode* columnar_buffer_int64_to_date_list(
        const QoreColumnarResult::Column& column, ExceptionSink* xsink) {
    const QoreBufferNode* buffer = column.data.get<const QoreBufferNode>();
    const size_t n = buffer->size();
    // a column with nullable elements can hold nulls, which a list<date> cannot (qore#6218)
    ReferenceHolder<QoreListNode> out(new QoreListNode(buffer->hasNullableElements() || column.schema.nullable
        ? qore_get_or_nothing_type(dateTypeInfo) : dateTypeInfo), xsink);
    const AbstractQoreZoneInfo* zone = currentTZ();
    const bool is_relative = (column.schema.kind == QoreColumnarTypeKind::Duration);
    for (size_t r = 0; r < n; ++r) {
        if (r && !(r % 100) && qore_check_cancel(xsink, "materializing temporal column to list")) {
            return nullptr;
        }
        ValueHolder raw(buffer->getReferencedEntry(r, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        if (raw->isNullOrNothing()) {
            out->push(QoreValue(), xsink);
            if (*xsink) {
                return nullptr;
            }
            continue;
        }
        int64_t seconds = 0;
        int microseconds = 0;
        columnar_split_microseconds(raw->getAsBigInt(), seconds, microseconds);
        DateTimeNode* dt = is_relative
            ? DateTimeNode::makeRelative(0, 0, 0, 0, 0, seconds, microseconds)
            : DateTimeNode::makeAbsolute(zone, seconds, microseconds);
        out->push(QoreValue(dt), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return out.release();
}

QoreHashNode* QoreColumnarResult::toMaterializedColumnHash(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink,
                "columnar result materialized column hash")) {
            return nullptr;
        }
        const Column& column = columns[i];
        // Temporal columns stored as buffer<int64> microseconds need
        // reconstruction into list<date> — toColumnHash() returns the raw
        // buffer to preserve the efficient form; this method exists for the
        // callers that need native typing instead.  Any other column shape
        // (including a temporal column whose data is already a list<date>
        // from a non-buffer source) passes through with no copy.
        bool materialize = columnar_schema_is_temporal(column.schema)
                && column.data.getType() == NT_BUFFER
                && column.data.get<const QoreBufferNode>()->getElementType()
                        == QoreBufferElementType::Int64;
        QoreValue value = materialize
                ? QoreValue(columnar_buffer_int64_to_date_list(column, xsink))
                : column.data.refSelf();
        if (*xsink) {
            value.discard(xsink);
            return nullptr;
        }
        rv->setKeyValue(column.name.c_str(), value, xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreListNode* QoreColumnarResult::toRows(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (size_t r = 0; r < row_count; ++r) {
        if (r && !(r % 100) && qore_check_cancel(xsink, "columnar result row materialization")) {
            return nullptr;
        }
        ReferenceHolder<QoreHashNode> row(new QoreHashNode(autoTypeInfo), xsink);
        for (const Column& column : columns) {
            row->setKeyValue(column.name.c_str(), columnar_materialized_value_at(column, r, xsink), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        rv->push(row.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreColumnarResult* QoreColumnarResult::filter(QoreValue mask, ExceptionSink* xsink) const {
    assert(xsink);
    size_t mask_size = columnar_mask_size(mask, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (mask_size != row_count) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR",
            "row mask length " QLLD " does not match columnar result row count " QLLD,
            static_cast<int64>(mask_size), static_cast<int64>(row_count));
        return nullptr;
    }

    size_t selected = columnar_mask_count(mask, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "filtering columnar result")) {
            return nullptr;
        }
        const Column& column = columns[i];
        ValueHolder data(columnar_filter_value(column.data, mask, selected, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        // the data is made from the data of a column whose schema was checked when it was added
        if (qore_columnar_result_private(rv).addColumnIntern(column.name.c_str(), data.release(), column.schema, 0, nullptr, xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreColumnarResult* QoreColumnarResult::take(const QoreListNode* row_indices, ExceptionSink* xsink) const {
    assert(xsink);
    std::vector<size_t> indices = columnar_take_indices(row_indices, row_count, xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "taking columnar result rows")) {
            return nullptr;
        }
        const Column& column = columns[i];
        ValueHolder data(columnar_take_value(column.data, indices, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        // the data is made from the data of a column whose schema was checked when it was added
        if (qore_columnar_result_private(rv).addColumnIntern(column.name.c_str(), data.release(), column.schema, 0, nullptr, xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreColumnarResult* QoreColumnarResult::slice(size_t offset, size_t count, ExceptionSink* xsink) const {
    assert(xsink);
    if (offset > row_count || count > row_count - offset) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR",
            "slice offset " QLLD " count " QLLD " out of range for " QLLD " rows",
            static_cast<int64>(offset), static_cast<int64>(count), static_cast<int64>(row_count));
        return nullptr;
    }

    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    for (size_t i = 0; i < columns.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "slicing columnar result")) {
            return nullptr;
        }
        const Column& column = columns[i];
        ValueHolder data(columnar_slice_value(column.data, offset, count, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        // the data is made from the data of a column whose schema was checked when it was added
        if (qore_columnar_result_private(rv).addColumnIntern(column.name.c_str(), data.release(), column.schema, 0, nullptr, xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreValue QoreColumnarResult::combineMasks(QoreValue lhs, QoreValue rhs, const char* op, ExceptionSink* xsink) {
    assert(xsink);
    bool is_and = columnar_mask_op_is_and(op, xsink);
    if (*xsink) {
        return QoreValue();
    }

    size_t lhs_size = columnar_mask_size(lhs, xsink);
    if (*xsink) {
        return QoreValue();
    }
    size_t rhs_size = columnar_mask_size(rhs, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (lhs_size != rhs_size) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR",
            "cannot combine row masks of different lengths: " QLLD " and " QLLD,
            static_cast<int64>(lhs_size), static_cast<int64>(rhs_size));
        return QoreValue();
    }

    if (qore_buffer_node_private::checkSize(QoreBufferElementType::Bool, false, lhs_size, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(QoreBufferElementType::Bool, false, lhs_size), xsink);
    for (size_t i = 0; i < lhs_size; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "combining columnar row masks")) {
            return QoreValue();
        }
        bool selected = is_and
            ? (columnar_mask_at(lhs, i, xsink) && columnar_mask_at(rhs, i, xsink))
            : (columnar_mask_at(lhs, i, xsink) || columnar_mask_at(rhs, i, xsink));
        if (*xsink) {
            return QoreValue();
        }
        if (rv->setEntry(i, QoreValue(selected), xsink)) {
            return QoreValue();
        }
    }
    return rv.release();
}

QoreValue QoreColumnarResult::invertMask(QoreValue mask, ExceptionSink* xsink) {
    assert(xsink);
    size_t mask_size = columnar_mask_size(mask, xsink);
    if (*xsink) {
        return QoreValue();
    }

    if (qore_buffer_node_private::checkSize(QoreBufferElementType::Bool, false, mask_size, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(QoreBufferElementType::Bool, false, mask_size), xsink);
    for (size_t i = 0; i < mask_size; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "inverting columnar row mask")) {
            return QoreValue();
        }
        bool selected = !columnar_mask_at(mask, i, xsink);
        if (*xsink || rv->setEntry(i, QoreValue(selected), xsink)) {
            return QoreValue();
        }
    }
    return rv.release();
}

QoreValue QoreColumnarResult::nullMask(const char* name, bool invert, ExceptionSink* xsink) const {
    assert(xsink);
    const Column* column = findColumn(name);
    if (!column) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR", "column '%s' does not exist", name);
        return QoreValue();
    }

    if (qore_buffer_node_private::checkSize(QoreBufferElementType::Bool, false, row_count, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(QoreBufferElementType::Bool, false, row_count), xsink);
    for (size_t i = 0; i < row_count; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building columnar null mask")) {
            return QoreValue();
        }
        bool selected = columnar_value_is_null(column->data, i, xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (invert) {
            selected = !selected;
        }
        if (rv->setEntry(i, QoreValue(selected), xsink)) {
            return QoreValue();
        }
    }
    return rv.release();
}

QoreValue QoreColumnarResult::stringPredicateMask(const char* name, const char* op, const QoreStringNode* value,
        bool ignore_case, ExceptionSink* xsink) const {
    assert(xsink);
    const Column* column = findColumn(name);
    if (!column) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR", "column '%s' does not exist", name);
        return QoreValue();
    }

    if (qore_buffer_node_private::checkSize(QoreBufferElementType::Bool, false, row_count, xsink)) {
        return QoreValue();
    }
    ReferenceHolder<QoreBufferNode> rv(new QoreBufferNode(QoreBufferElementType::Bool, false, row_count), xsink);
    for (size_t i = 0; i < row_count; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building columnar string predicate mask")) {
            return QoreValue();
        }
        QoreValue raw = columnar_value_at(column->data, i, xsink);
        ValueHolder raw_holder(raw, xsink);
        if (*xsink) {
            return QoreValue();
        }
        bool selected = columnar_string_predicate_matches(raw, op, *value, ignore_case, xsink);
        if (*xsink || rv->setEntry(i, QoreValue(selected), xsink)) {
            return QoreValue();
        }
    }
    return rv.release();
}

QoreValue QoreColumnarResult::getColumnValue(const char* name, ExceptionSink* xsink) const {
    const Column* column = findColumn(name);
    if (!column) {
        xsink->raiseException("COLUMNAR-RESULT-ERROR", "column '%s' does not exist", name);
        return QoreValue();
    }
    return column->data.refSelf();
}

void qore_columnar_result_private::attach(QoreObject& self) const {
    bool registered = false;
    for (const QoreColumnarResult::Column& column : b->columns) {
        if (!needs_scan(column.data)) {
            continue;
        }
        if (!registered) {
            // the columns do not change, so the registration is kept for the life of the object
            self.addPrivateDataScan(CID_COLUMNARRESULT);
            registered = true;
        }
        // no scan follows the new edge
        self.privateDataValueStored(column.data);
    }
}

bool QoreColumnarResult::scanValues(QorePrivateDataScanner& scanner) {
    // the columns do not change once the result is the private data of an object, and it is the private data of one
    // object only, so each container is reported once and read without a lock
    for (const Column& column : columns) {
        if (scanner.scan(column.data)) {
            return true;
        }
    }
    return false;
}

QoreObject* qore_columnar_result_to_object(QoreColumnarResult* result, ExceptionSink* xsink) {
    if (!result) {
        return nullptr;
    }
    // the result is given to one object: an object reports its column containers, which the result references once
    assert(result->reference_count() == 1);
    ReferenceHolder<QoreColumnarResult> result_holder(result, xsink);
    ReferenceHolder<QoreObject> obj(new QoreObject(QC_COLUMNARRESULT, nullptr), xsink);
    obj->setPrivate(CID_COLUMNARRESULT, result_holder.release());
    qore_columnar_result_private(result).attach(**obj);
    return obj.release();
}

QoreColumnarResult* qore_columnar_result_try_from_object(const QoreObject* obj, ExceptionSink* xsink) {
    return obj ? static_cast<QoreColumnarResult*>(obj->tryGetReferencedPrivateData(CID_COLUMNARRESULT, xsink))
        : nullptr;
}

QoreColumnarResult* qore_columnar_result_from_value(const QoreValue& value, const QoreHashNode* desc,
        const char* context, ExceptionSink* xsink) {
    assert(xsink);
    switch (value.getType()) {
        case NT_HASH:
            return QoreColumnarResult::fromColumnHash(value.get<const QoreHashNode>(), desc, xsink);
        case NT_LIST:
            return QoreColumnarResult::fromRows(value.get<const QoreListNode>(), desc, xsink);
        case NT_NOTHING:
        case NT_NULL:
            return new QoreColumnarResult;
        default:
            xsink->raiseException("COLUMNAR-RESULT-ERROR",
                "%s returned type '%s'; expected a hash of column containers, a list of row hashes, NOTHING, or NULL",
                context ? context : "columnar conversion input", value.getTypeName());
            return nullptr;
    }
}

int qore_columnar_result_export_arrow_c_data(const QoreColumnarResult* result, ArrowSchema* schema,
        ArrowArray* array, ExceptionSink* xsink) {
    assert(xsink);
    if (!result || !schema || !array) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow C Data export requires non-null ColumnarResult, ArrowSchema, and ArrowArray pointers");
        return -1;
    }

    std::memset(schema, 0, sizeof(*schema));
    std::memset(array, 0, sizeof(*array));

    int64_t row_count = qore_arrow_int64_length(result->numRows(), xsink, "ColumnarResult export");
    if (*xsink) {
        return -1;
    }
    int64_t column_count = qore_arrow_int64_length(result->numColumns(), xsink, "ColumnarResult export");
    if (*xsink) {
        return -1;
    }

    qore_arrow_init_schema(schema, "+s", nullptr, false, column_count);
    qore_arrow_init_array(array, row_count, 0, 0, 1, column_count);

    for (size_t i = 0; i < result->numColumns(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "exporting ColumnarResult to Arrow C Data")) {
            qore_arrow_schema_release(schema);
            qore_arrow_array_release(array);
            return -1;
        }

        const QoreColumnarResult::Column* column = result->getColumn(i);
        assert(column);
        schema->children[i] = new ArrowSchema{};
        array->children[i] = new ArrowArray{};

        int rc;
        if (column->data.getType() == NT_BUFFER) {
            const QoreBufferNode* buffer = column->data.get<const QoreBufferNode>();
            if (column->schema.kind == QoreColumnarTypeKind::Date
                    || column->schema.kind == QoreColumnarTypeKind::Timestamp
                    || column->schema.kind == QoreColumnarTypeKind::Duration) {
                rc = qore_arrow_export_temporal_buffer_array(buffer, column->schema, column->name.c_str(),
                    schema->children[i], array->children[i], xsink, column->data.refSelf());
            } else {
                rc = qore_arrow_export_buffer_array(buffer, column->name.c_str(), schema->children[i],
                    array->children[i], xsink, column->data.refSelf(), nullptr, column->schema.nullable);
            }
        } else if (column->data.getType() == NT_LIST) {
            QoreArrowListValueSource source(column->data.get<const QoreListNode>());
            rc = qore_arrow_export_values_array(source, column->schema, column->name.c_str(),
                schema->children[i], array->children[i], xsink);
        } else {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "column '%s' has type '%s'; expected list or buffer for Arrow C Data export",
                column->name.c_str(), column->data.getTypeName());
            rc = -1;
        }

        if (rc || *xsink) {
            qore_arrow_schema_release(schema);
            qore_arrow_array_release(array);
            return -1;
        }
    }

    return 0;
}

QoreColumnarResult* qore_columnar_result_import_arrow_c_data(ArrowSchema* schema, ArrowArray* array,
        ExceptionSink* xsink) {
    assert(xsink);
    if (!schema || !array || !schema->release || !array->release) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow C Data import requires non-null ArrowSchema and ArrowArray pointers with release callbacks");
        return nullptr;
    }
    if (!schema->format || std::strcmp(schema->format, "+s")) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow C Data import expects a top-level struct schema ('+s'); got '%s'",
            schema->format ? schema->format : "<null>");
        return nullptr;
    }
    if (schema->n_children != array->n_children) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow C Data import got " QLLD " schema children and " QLLD " array children",
            (int64)schema->n_children, (int64)array->n_children);
        return nullptr;
    }
    if (array->length < 0 || array->offset < 0) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow C Data import requires non-negative top-level length and offset; got length " QLLD
            ", offset " QLLD, (int64)array->length, (int64)array->offset);
        return nullptr;
    }
    if (array->offset > std::numeric_limits<int64_t>::max() - array->length) {
        xsink->raiseException("ARROW-C-DATA-ERROR",
            "Arrow C Data import top-level offset " QLLD " and length " QLLD " exceed Arrow int64 range",
            (int64)array->offset, (int64)array->length);
        return nullptr;
    }

    std::shared_ptr<QoreArrowImportedOwner> import_owner = std::make_shared<QoreArrowImportedOwner>();
    import_owner->schema = *schema;
    import_owner->array = *array;
    std::memset(schema, 0, sizeof(*schema));
    std::memset(array, 0, sizeof(*array));
    std::shared_ptr<const void> storage_owner(import_owner, static_cast<const void*>(import_owner.get()));

    const ArrowSchema* root_schema = &import_owner->schema;
    const ArrowArray* root_array = &import_owner->array;
    ReferenceHolder<QoreColumnarResult> rv(new QoreColumnarResult, xsink);
    for (int64_t i = 0; i < root_schema->n_children; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "importing Arrow C Data ColumnarResult")) {
            return nullptr;
        }
        const ArrowSchema* child_schema = root_schema->children[i];
        const ArrowArray* child_array = root_array->children[i];
        if (!child_schema || !child_array) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow C Data import child " QLLD " is missing schema or array", (int64)i);
            return nullptr;
        }
        if (child_array->length < 0 || child_array->offset < 0) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow C Data import child '%s' requires non-negative length and offset; got length " QLLD
                ", offset " QLLD, child_schema->name ? child_schema->name : "", (int64)child_array->length,
                (int64)child_array->offset);
            return nullptr;
        }
        int64_t required_child_length = root_array->offset + root_array->length;
        if (child_array->length < required_child_length) {
            xsink->raiseException("ARROW-C-DATA-ERROR",
                "Arrow C Data import child '%s' has length " QLLD ", but top-level offset " QLLD
                " and length " QLLD " require at least " QLLD " child values",
                child_schema->name ? child_schema->name : "", (int64)child_array->length, (int64)root_array->offset,
                (int64)root_array->length, (int64)required_child_length);
            return nullptr;
        }

        QoreColumnarTypeDescriptor desc = qore_arrow_schema_to_descriptor(child_schema, xsink);
        if (*xsink) {
            return nullptr;
        }
        ArrowArray adjusted_child = *child_array;
        if (root_array->offset) {
            if (child_array->offset > std::numeric_limits<int64_t>::max() - root_array->offset) {
                xsink->raiseException("ARROW-C-DATA-ERROR",
                    "Arrow C Data import child '%s' offset " QLLD " plus top-level offset " QLLD
                    " exceeds Arrow int64 range", child_schema->name ? child_schema->name : "",
                    (int64)child_array->offset, (int64)root_array->offset);
                return nullptr;
            }
            adjusted_child.offset = child_array->offset + root_array->offset;
            adjusted_child.length = root_array->length;
            adjusted_child.release = nullptr;
        }
        ValueHolder column(qore_arrow_import_top_level_column(child_schema,
            root_array->offset ? &adjusted_child : child_array, storage_owner, desc, xsink),
            xsink);
        if (*xsink) {
            return nullptr;
        }
        if (rv->addColumn(desc.name.empty() ? "" : desc.name.c_str(), column.release(), desc, xsink)) {
            return nullptr;
        }
    }

    return rv.release();
}

void qore_arrow_schema_release(ArrowSchema* schema) {
    if (schema && schema->release) {
        schema->release(schema);
    }
}

void qore_arrow_array_release(ArrowArray* array) {
    if (array && array->release) {
        array->release(array);
    }
}
