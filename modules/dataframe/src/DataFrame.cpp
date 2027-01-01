/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    DataFrame.cpp

    DataFrame core implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_DataFrame.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <locale>
#include <sstream>
#include <unordered_set>

namespace QoreDataFrameNS {

namespace {

struct RecordColumnInference {
    bool has_int = false;
    bool has_float = false;
    bool has_string = false;
    bool has_bool = false;
    bool has_date = false;
    //! an absolute date and a relative date (qore#6107)
    bool has_absolute_date = false;
    bool has_relative_date = false;
    bool has_auto = false;
};

static void mergeRecordColumnType(RecordColumnInference& inf, QoreValue value) {
    if (value.isNullOrNothing()) {
        return;
    }

    switch (value.getType()) {
        case NT_INT:
            inf.has_int = true;
            break;
        case NT_FLOAT:
        case NT_NUMBER:
            inf.has_float = true;
            break;
        case NT_STRING:
            inf.has_string = true;
            break;
        case NT_BOOLEAN:
            inf.has_bool = true;
            break;
        case NT_DATE:
            inf.has_date = true;
            if (value.get<const DateTimeNode>()->isRelative()) {
                inf.has_relative_date = true;
            } else {
                inf.has_absolute_date = true;
            }
            break;
        default:
            inf.has_auto = true;
            break;
    }
}

static ColumnType finishRecordColumnType(const RecordColumnInference& inf) {
    if (inf.has_auto) {
        return ColumnType::AUTO;
    }
    if (inf.has_string) {
        return ColumnType::STRING;
    }
    // a float with a bool or a date makes a string column, as the list constructor infers it (qore#6097)
    if (inf.has_float && !inf.has_bool && !inf.has_date) {
        return ColumnType::FLOAT64;
    }
    if (inf.has_int && !inf.has_bool && !inf.has_date) {
        return ColumnType::INT64;
    }
    if (inf.has_bool && !inf.has_int && !inf.has_float && !inf.has_date) {
        return ColumnType::BOOL;
    }
    if (inf.has_date && !inf.has_int && !inf.has_float && !inf.has_bool) {
        // absolute and relative dates make a column that holds any value, as a concatenation of the two does
        // (qore#6107)
        return inf.has_absolute_date && inf.has_relative_date ? ColumnType::AUTO : ColumnType::DATE;
    }
    if (inf.has_int || inf.has_float || inf.has_bool || inf.has_date) {
        return ColumnType::STRING;
    }
    return ColumnType::FLOAT64;
}

static bool getContiguousSelectionRange(const std::vector<int64_t>& indices, int64_t n_rows,
        int64_t& start, ExceptionSink* xsink) {
    if (indices.empty()) {
        start = 0;
        return true;
    }

    start = indices[0];
    if (start < 0 || start >= n_rows || indices.size() > static_cast<size_t>(n_rows - start)) {
        return false;
    }

    for (size_t i = 1; i < indices.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking contiguous DataFrame row selection")) {
            return false;
        }
        if (indices[i] != start + static_cast<int64_t>(i)) {
            return false;
        }
    }

    return true;
}

static ColumnType fastRecordColumnType(QoreValue value) {
    if (value.isNullOrNothing()) {
        return ColumnType::AUTO;
    }

    switch (value.getType()) {
        case NT_INT:
            return ColumnType::INT64;
        case NT_FLOAT:
        case NT_NUMBER:
            return ColumnType::FLOAT64;
        case NT_STRING:
            return ColumnType::STRING;
        case NT_BOOLEAN:
            return ColumnType::BOOL;
        case NT_DATE:
            return ColumnType::DATE;
        default:
            return ColumnType::AUTO;
    }
}

static bool fastRecordValueCompatible(ColumnType type, QoreValue value) {
    if (value.isNullOrNothing()) {
        return true;
    }

    switch (type) {
        case ColumnType::FLOAT64:
            return value.getType() == NT_FLOAT || value.getType() == NT_NUMBER || value.getType() == NT_INT;
        case ColumnType::INT64:
            return value.getType() == NT_INT;
        // a string column stores a scalar value as its string form; any other value (a list, a hash, a char) makes
        // a column that holds any value, as mergeRecordColumnType() infers it (qore#6097)
        case ColumnType::STRING:
            // the scalar values are told with no call into the library, as QoreValue::getType() costs more than
            // storing a short string: a value held in the value itself (a short string, an int, a float, a bool),
            // and a value in a node
            if (value.isPointer()) {
                qore_type_t t = value.getPtr()->getType();
                return t == NT_STRING || t == NT_NUMBER || t == NT_DATE || t == NT_INT || t == NT_FLOAT
                    || t == NT_BOOLEAN;
            }
            if (value.isShortString() || value.isInt() || value.isFloat() || value.isBool()) {
                return true;
            }
            switch (value.getType()) {
                case NT_STRING:
                case NT_INT:
                case NT_FLOAT:
                case NT_NUMBER:
                case NT_BOOLEAN:
                case NT_DATE:
                    return true;
                default:
                    return false;
            }
        case ColumnType::BOOL:
            return value.getType() == NT_BOOLEAN;
        case ColumnType::DATE:
            return value.getType() == NT_DATE;
        case ColumnType::AUTO:
            return true;
        default:
            return false;
    }
}

static void initializeRecordColumnData(ColumnData& data, ColumnType type, int64_t n) {
    data.type = type;
    data.n_rows = n;
    data.null_mask.resize(n, 0);
    switch (data.type) {
        case ColumnType::FLOAT64:
            data.float_data.resize(n);
            break;
        case ColumnType::INT64:
            data.int_data.resize(n);
            break;
        case ColumnType::STRING:
            data.str_data.resize(n);
            break;
        case ColumnType::BOOL:
            data.bool_data.resize(n);
            break;
        case ColumnType::DATE:
            data.date_data.resize(n);
            break;
        case ColumnType::AUTO:
            data.auto_data.resize(n);
            break;
        default:
            break;
    }
}

//! stores a value of a record in a cell
/** @param date_kind for a date column, the kind of its dates (a DataFrameDateKind value), set by the first date
    if -1; never 0, the value of a date that cannot be stored, so that such a date is never taken for one of that
    kind (qore#6107)

    @return 0 for success, -1 if an exception was raised, 1 if a date is not of the kind of the others
*/
__attribute__((always_inline)) static inline int storeRecordValue(ColumnData& data, int64_t i, QoreValue value,
        int& date_kind, ExceptionSink* xsink) {
    if (value.isNullOrNothing()) {
        data.null_mask[i] = 1;
        if (data.type == ColumnType::FLOAT64) {
            data.float_data(i) = std::numeric_limits<double>::quiet_NaN();
        }
        return 0;
    }

    switch (data.type) {
        case ColumnType::FLOAT64:
            data.float_data(i) = value.getAsFloat();
            break;
        case ColumnType::INT64:
            data.int_data[i] = value.getAsBigInt();
            break;
        case ColumnType::STRING:
            return dataFrameUtf8String(value, data.str_data[i], xsink);
        case ColumnType::BOOL:
            data.bool_data[i] = value.getAsBool() ? 1 : 0;
            break;
        case ColumnType::DATE:
            if (value.getType() == NT_DATE) {
                const DateTimeNode* dt = value.get<const DateTimeNode>();
                int64 micros;
                // a date of the kind of the others is stored with one comparison
                int kind = dt->getEpochMicrosecondsUTCCheckedKind(micros);
                if (kind == date_kind) {
                    data.date_data[i] = micros;
                    return 0;
                }
                if (!kind) {
                    return dataFrameDateOutOfRange(dt, xsink);
                }
                if (date_kind >= 0) {
                    return 1;
                }
                date_kind = kind;
                data.date_data[i] = micros;
                return 0;
            }
            data.null_mask[i] = 1;
            break;
        case ColumnType::AUTO:
            data.setAutoValue(i, value, nullptr);
            break;
        default:
            break;
    }
    return 0;
}

static QoreColumnarColumnType columnarTypeFromDataFrameType(ColumnType type) {
    switch (type) {
        case ColumnType::FLOAT64:
            return QoreColumnarColumnType::Float;
        case ColumnType::INT64:
            return QoreColumnarColumnType::Int;
        case ColumnType::BOOL:
            return QoreColumnarColumnType::Bool;
        case ColumnType::DATE:
            return QoreColumnarColumnType::Date;
        case ColumnType::STRING:
            return QoreColumnarColumnType::String;
        case ColumnType::AUTO:
        default:
            return QoreColumnarColumnType::Auto;
    }
}

static QoreBufferElementType bufferTypeFromDataFrameType(ColumnType type) {
    switch (type) {
        case ColumnType::FLOAT64:
            return QoreBufferElementType::Float64;
        case ColumnType::INT64:
            return QoreBufferElementType::Int64;
        case ColumnType::BOOL:
            return QoreBufferElementType::Bool;
        case ColumnType::STRING:
            return QoreBufferElementType::String;
        case ColumnType::DATE:
            return QoreBufferElementType::Int64;
        default:
            return QoreBufferElementType::Invalid;
    }
}

static ColumnType dataFrameTypeFromColumnarType(QoreColumnarColumnType type) {
    switch (type) {
        case QoreColumnarColumnType::Bool:
            return ColumnType::BOOL;
        case QoreColumnarColumnType::Int:
            return ColumnType::INT64;
        case QoreColumnarColumnType::Float:
            return ColumnType::FLOAT64;
        case QoreColumnarColumnType::Number:
            return ColumnType::AUTO;
        case QoreColumnarColumnType::Date:
            return ColumnType::DATE;
        case QoreColumnarColumnType::String:
            return ColumnType::STRING;
        case QoreColumnarColumnType::Binary:
            return ColumnType::AUTO;
        case QoreColumnarColumnType::Auto:
        default:
            return ColumnType::AUTO;
    }
}

static ColumnType dataFrameTypeFromColumnarSchema(const QoreColumnarTypeDescriptor& schema,
        QoreColumnarColumnType fallback) {
    switch (schema.kind) {
        case QoreColumnarTypeKind::Bool:
            return ColumnType::BOOL;
        case QoreColumnarTypeKind::Int:
            return ColumnType::INT64;
        case QoreColumnarTypeKind::Float:
            return ColumnType::FLOAT64;
        case QoreColumnarTypeKind::String:
            return ColumnType::STRING;
        case QoreColumnarTypeKind::Date:
        case QoreColumnarTypeKind::Timestamp:
        case QoreColumnarTypeKind::Duration:
            return ColumnType::DATE;
        case QoreColumnarTypeKind::Number:
        case QoreColumnarTypeKind::Binary:
        case QoreColumnarTypeKind::Decimal128:
        case QoreColumnarTypeKind::List:
        case QoreColumnarTypeKind::LargeList:
        case QoreColumnarTypeKind::FixedSizeList:
        case QoreColumnarTypeKind::Struct:
        case QoreColumnarTypeKind::Map:
        case QoreColumnarTypeKind::Dictionary:
        case QoreColumnarTypeKind::Auto:
            return ColumnType::AUTO;
        default:
            return dataFrameTypeFromColumnarType(fallback);
    }
}

static void preserveColumnarSchema(ColumnData& data, const std::string& name,
        const QoreColumnarTypeDescriptor& schema) {
    data.columnar_schema = schema;
    data.columnar_schema.name = name;
    data.has_columnar_schema = true;
}

static bool qoreDataFrameStringPredicate(QoreValue cell, const std::string& op, QoreValue value,
        ExceptionSink* xsink) {
    QoreStringValueHelper cell_str(cell);
    QoreStringValueHelper cmp_str(value, cell_str->getEncoding(), xsink);
    if (*xsink) {
        return false;
    }

    std::string lhs(cell_str->c_str(), cell_str->size());
    std::string rhs(cmp_str->c_str(), cmp_str->size());
    if (op == "contains") {
        return lhs.find(rhs) != std::string::npos;
    }
    if (op == "startswith") {
        return lhs.compare(0, rhs.size(), rhs) == 0;
    }
    if (op == "endswith") {
        return lhs.size() >= rhs.size()
            && lhs.compare(lhs.size() - rhs.size(), rhs.size(), rhs) == 0;
    }
    return false;
}

static bool qoreDataFrameSoftEqual(QoreValue lhs, QoreValue rhs, ExceptionSink* xsink) {
    QoreValue l = lhs.isEnum() ? lhs.getEnumMember()->getValue() : lhs;
    QoreValue r = rhs.isEnum() ? rhs.getEnumMember()->getValue() : rhs;
    qore_type_t lt = l.getType();
    qore_type_t rt = r.getType();

    if (lt == NT_STRING || rt == NT_STRING) {
        QoreStringValueHelper ls(l);
        // the right string is converted to the encoding of the left one, or to its own encoding if the left one is
        // US-ASCII, as by the core == operator
        const QoreEncoding* common = ls->getEncoding();
        if (common == QCS_USASCII && rt == NT_STRING) {
            const QoreEncoding* renc = QoreStringDataHelper(r).getEncoding();
            if (renc) {
                common = renc;
            }
        }
        QoreStringValueHelper rs(r, common, xsink);
        return *xsink ? false : ls->equalSoft(*rs, xsink);
    }
    // a char is compared with another char by its code point, and with any other value but a string as its code
    // point, as an int is, as by the core == operator (QoreLogicalEqualsOperatorNode::softEqual(), qore#6036)
    if (lt == NT_CHAR && rt == NT_CHAR) {
        return l.getChar() == r.getChar();
    }
    if (lt == NT_NUMBER) {
        switch (rt) {
            case NT_NUMBER:
                return l.get<const QoreNumberNode>()->equals(*r.get<const QoreNumberNode>());
            case NT_FLOAT:
                return l.get<const QoreNumberNode>()->equals(r.getAsFloat());
            case NT_INT:
            case NT_BOOLEAN:
            case NT_CHAR:
                return l.get<const QoreNumberNode>()->equals(r.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> rn(new QoreNumberNode(r), xsink);
                return l.get<const QoreNumberNode>()->equals(**rn);
            }
        }
    }
    if (rt == NT_NUMBER) {
        switch (lt) {
            case NT_FLOAT:
                return r.get<const QoreNumberNode>()->equals(l.getAsFloat());
            case NT_INT:
            case NT_BOOLEAN:
            case NT_CHAR:
                return r.get<const QoreNumberNode>()->equals(l.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> ln(new QoreNumberNode(l), xsink);
                return r.get<const QoreNumberNode>()->equals(**ln);
            }
        }
    }
    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        return l.getAsFloat() == r.getAsFloat();
    }
    if (lt == NT_INT || rt == NT_INT || lt == NT_CHAR || rt == NT_CHAR) {
        return l.getAsBigInt() == r.getAsBigInt();
    }
    if (lt == NT_BOOLEAN || rt == NT_BOOLEAN) {
        return l.getAsBool() == r.getAsBool();
    }
    if (lt == NT_DATE || rt == NT_DATE) {
        DateTimeValueHelper ld(l);
        DateTimeValueHelper rd(r);
        return ld->isEqual(*rd);
    }
    return lt == rt && l.getInternalNode() && r.getInternalNode()
        && l.getInternalNode()->is_equal_soft(r.getInternalNode(), xsink);
}

//! the ordering operators of the core: <, <=, > and >=
enum class QoreDataFrameOrder {
    LT,
    LE,
    GT,
    GE,
};

//! returns the operator that gives the same result with its operands swapped
static constexpr QoreDataFrameOrder qoreDataFrameSwapOrder(QoreDataFrameOrder o) {
    switch (o) {
        case QoreDataFrameOrder::LT: return QoreDataFrameOrder::GT;
        case QoreDataFrameOrder::LE: return QoreDataFrameOrder::GE;
        case QoreDataFrameOrder::GT: return QoreDataFrameOrder::LT;
        case QoreDataFrameOrder::GE: return QoreDataFrameOrder::LE;
    }
    return o;
}

//! applies an ordering operator to two scalar values (or to a three-way comparison result and 0)
template <QoreDataFrameOrder O, typename T>
static bool qoreDataFrameOrderScalar(T l, T r) {
    if constexpr (O == QoreDataFrameOrder::LT) {
        return l < r;
    } else if constexpr (O == QoreDataFrameOrder::LE) {
        return l <= r;
    } else if constexpr (O == QoreDataFrameOrder::GT) {
        return l > r;
    } else {
        return l >= r;
    }
}

//! applies an ordering operator to a number and another value
template <QoreDataFrameOrder O, typename T>
static bool qoreDataFrameOrderNumber(const QoreNumberNode* l, const T& r) {
    if constexpr (O == QoreDataFrameOrder::LT) {
        return l->lessThan(r);
    } else if constexpr (O == QoreDataFrameOrder::LE) {
        return l->lessThanOrEqual(r);
    } else if constexpr (O == QoreDataFrameOrder::GT) {
        return l->greaterThan(r);
    } else {
        return l->greaterThanOrEqual(r);
    }
}

//! returns the result of the core ordering operator on two values
/** As the core operators' implementations (QoreLogicalLessThanOperatorNode::doLessThan(),
    QoreLogicalLessThanOrEqualsOperatorNode::doLessThanOrEquals(), QoreLogicalGreaterThanOperatorNode::doGreaterThan()
    and QoreLogicalGreaterThanOrEqualsOperatorNode::doGreaterThanOrEquals()), each operator is applied as it is, never
    as the negation or the swap of another one: a float NaN is unordered, so that <= is not the negation of >
*/
template <QoreDataFrameOrder O>
static bool qoreDataFrameOrderValues(QoreValue lhs, QoreValue rhs, ExceptionSink* xsink) {
    QoreValue l = lhs.isEnum() ? lhs.getEnumMember()->getValue() : lhs;
    QoreValue r = rhs.isEnum() ? rhs.getEnumMember()->getValue() : rhs;
    qore_type_t lt = l.getType();
    qore_type_t rt = r.getType();

    if (lt == NT_NUMBER) {
        const QoreNumberNode* ln = l.get<const QoreNumberNode>();
        switch (rt) {
            case NT_NUMBER:
                return qoreDataFrameOrderNumber<O>(ln, *r.get<const QoreNumberNode>());
            case NT_FLOAT:
                return qoreDataFrameOrderNumber<O>(ln, r.getAsFloat());
            case NT_BOOLEAN:
            case NT_CHAR:
            case NT_INT:
                return qoreDataFrameOrderNumber<O>(ln, (int64)r.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> rn(new QoreNumberNode(r), xsink);
                return qoreDataFrameOrderNumber<O>(ln, **rn);
            }
        }
    }
    if (rt == NT_NUMBER) {
        constexpr QoreDataFrameOrder S = qoreDataFrameSwapOrder(O);
        const QoreNumberNode* rn = r.get<const QoreNumberNode>();
        switch (lt) {
            case NT_FLOAT:
                return qoreDataFrameOrderNumber<S>(rn, l.getAsFloat());
            case NT_BOOLEAN:
            case NT_CHAR:
            case NT_INT:
                return qoreDataFrameOrderNumber<S>(rn, (int64)l.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> ln(new QoreNumberNode(l), xsink);
                return qoreDataFrameOrderNumber<S>(rn, **ln);
            }
        }
    }
    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        return qoreDataFrameOrderScalar<O>(l.getAsFloat(), r.getAsFloat());
    }
    if (lt == NT_INT || rt == NT_INT) {
        return qoreDataFrameOrderScalar<O>(l.getAsBigInt(), r.getAsBigInt());
    }
    if (lt == NT_STRING || rt == NT_STRING) {
        QoreStringValueHelper ls(l);
        QoreStringValueHelper rs(r, ls->getEncoding(), xsink);
        return *xsink ? false : qoreDataFrameOrderScalar<O>(ls->compare(*rs), 0);
    }
    // a char is compared with any other value but a string as its code point, as an int is (qore#6040)
    if (lt == NT_CHAR || rt == NT_CHAR) {
        return qoreDataFrameOrderScalar<O>(l.getAsBigInt(), r.getAsBigInt());
    }
    if (lt == NT_DATE || rt == NT_DATE) {
        DateTimeValueHelper ld(l);
        DateTimeValueHelper rd(r);
        return qoreDataFrameOrderScalar<O>(DateTime::compareDates(*ld, *rd), 0);
    }
    return qoreDataFrameOrderScalar<O>(l.getAsFloat(), r.getAsFloat());
}

static bool qoreDataFrameListContainsValue(const QoreListNode* values, QoreValue value,
        ExceptionSink* xsink) {
    assert(values);
    for (size_t i = 0; i < values->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking DataFrame list filter values")) {
            return false;
        }
        QoreValue entry = values->retrieveEntry(i);
        if (value.isNullOrNothing() || entry.isNullOrNothing()) {
            if (value.isNullOrNothing() && entry.isNullOrNothing()) {
                return true;
            }
            continue;
        }
        if (qoreDataFrameSoftEqual(value, entry, xsink)) {
            return true;
        }
        if (*xsink) {
            return false;
        }
    }
    return false;
}

static bool qoreDataFrameListContainsString(const QoreListNode* values, const std::string& value,
        ExceptionSink* xsink) {
    // the string cells are in UTF-8
    SimpleRefHolder<QoreStringNode> str(new QoreStringNode(value, QCS_UTF8));
    return qoreDataFrameListContainsValue(values, QoreValue(*str), xsink);
}

static bool qoreDataFrameListContainsDateMicros(const QoreListNode* values, int64_t micros,
        ExceptionSink* xsink) {
    assert(values);
    for (size_t i = 0; i < values->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking DataFrame date list filter values")) {
            return false;
        }
        QoreValue entry = values->retrieveEntry(i);
        if (entry.getType() != NT_DATE) {
            continue;
        }
        const DateTimeNode* dt = entry.get<const DateTimeNode>();
        if (!dt->isRelative() && dt->getEpochMicrosecondsUTC() == micros) {
            return true;
        }
    }
    return false;
}

//! returns true if the value is an absolute date whose time in microseconds since the epoch fits in an int64
/** The core operators compare two absolute dates by their epoch seconds and microseconds, which is the comparison of
    their epoch microseconds when they fit in an int64, as the cells of a date column do
*/
static bool qoreDataFrameIsAbsoluteDateMicros(QoreValue value) {
    if (value.getType() != NT_DATE) {
        return false;
    }
    const DateTimeNode* dt = value.get<const DateTimeNode>();
    if (dt->isRelative()) {
        return false;
    }
    constexpr int64 max_seconds = std::numeric_limits<int64_t>::max() / 1000000 - 1;
    int64 seconds = dt->getEpochSecondsUTC();
    return seconds <= max_seconds && seconds >= -max_seconds;
}

//! returns true if every value of the list is null or an absolute date that qoreDataFrameIsAbsoluteDateMicros()
//! accepts, so that qoreDataFrameListContainsDateMicros() gives the result of the core == operator for any cell of a
//! date column of absolute dates
static bool qoreDataFrameListHasOnlyAbsoluteDates(const QoreListNode* values) {
    assert(values);
    for (size_t i = 0; i < values->size(); ++i) {
        QoreValue entry = values->retrieveEntry(i);
        if (!entry.isNullOrNothing() && !qoreDataFrameIsAbsoluteDateMicros(entry)) {
            return false;
        }
    }
    return true;
}

static bool qoreDataFrameAutoCellMatches(QoreValue cell, const std::string& op, QoreValue value,
        ExceptionSink* xsink) {
    if (op == "contains" || op == "startswith" || op == "endswith") {
        return qoreDataFrameStringPredicate(cell, op, value, xsink);
    }
    if (op == "in" || op == "not_in") {
        if (value.getType() != NT_LIST) {
            return false;
        }
        return qoreDataFrameListContainsValue(value.get<const QoreListNode>(), cell, xsink);
    }
    if (op == "==") {
        return qoreDataFrameSoftEqual(cell, value, xsink);
    }
    if (op == "!=") {
        return !qoreDataFrameSoftEqual(cell, value, xsink);
    }
    if (op == "<") {
        return qoreDataFrameOrderValues<QoreDataFrameOrder::LT>(cell, value, xsink);
    }
    if (op == "<=") {
        return qoreDataFrameOrderValues<QoreDataFrameOrder::LE>(cell, value, xsink);
    }
    if (op == ">") {
        return qoreDataFrameOrderValues<QoreDataFrameOrder::GT>(cell, value, xsink);
    }
    if (op == ">=") {
        return qoreDataFrameOrderValues<QoreDataFrameOrder::GE>(cell, value, xsink);
    }
    return false;
}

}

QoreDataFrame::QoreDataFrame() {
    QORE_KEYED_HASH_SITE("dataframe-1", col_index);
}

QoreDataFrame::~QoreDataFrame() {
    // the object's destructor detaches the DataFrame; private data released without it still releases its claims
    if (attached) {
        releaseScanColumns(columns);
    }
    if (owner_obj) {
        for (const auto& col : columns) {
            if (col.data && col.data->hasDenseBuffer()) {
                col.data->dense_buffer->unregisterSharedOwner(owner_obj);
            }
        }
        const_cast<QoreObject*>(owner_obj)->tDeref();
        owner_obj = nullptr;
    }
}

void QoreDataFrame::attach(QoreObject& self) {
    // the columns replaced by copies are released after the locks
    std::vector<std::shared_ptr<ColumnData>> replaced;
    {
        std::lock_guard<std::mutex> lk(mtx);
        {
            std::lock_guard<std::mutex> slk(scan_mtx);
            assert(!attached);
            scan_columns = claimScanColumns(columns, replaced);
            attached = true;
            self.tRef();
            owner_obj = &self;
            if (scan_columns) {
                // the object's count follows the DataFrame's under its lock (see AbstractScannablePrivateData)
                self.addPrivateDataScan(CID_DATAFRAME);
                markScanColumnValuesStored(self, columns);
            }
        }
        // BufferTrackState::mutex is a leaf lock; registering under mtx serializes with dropColumn()/destructor()
        // and avoids a ref()-before-push_back snapshot vector (S3, L3)
        for (const auto& col : columns) {
            if (col.data && col.data->hasDenseBuffer()) {
                col.data->dense_buffer->registerSharedOwner(&self);
            }
        }
    }
}

void QoreDataFrame::destructor(QoreObject& self, ExceptionSink* xsink) {
    // the columns are released after the locks: releasing a value can run a destructor that uses this DataFrame
    std::vector<Column> old_columns;
    const QoreObject* old_owner = nullptr;
    {
        std::lock_guard<std::mutex> lk(mtx);
        {
            std::lock_guard<std::mutex> slk(scan_mtx);
            if (attached) {
                if (scan_columns) {
                    // the values are given up; the object's recursive set counted their references as internal
                    self.privateDataValuesRemoved();
                    self.removePrivateDataScan(CID_DATAFRAME);
                    scan_columns = 0;
                }
                releaseScanColumns(columns);
                attached = false;
            }
            old_owner = owner_obj;
            owner_obj = nullptr;
            old_columns.swap(columns);
            col_index.clear();
            n_rows = 0;
        }
        // Unregister under mtx (after scan_mtx is released) so a concurrent dropColumn() cannot interleave and
        // leave a stale owner registration; old_owner still holds our tRef() until after mtx is released (S3)
        if (old_owner) {
            for (const auto& col : old_columns) {
                if (col.data && col.data->hasDenseBuffer()) {
                    col.data->dense_buffer->unregisterSharedOwner(old_owner);
                }
            }
        }
    }
    if (old_owner) {
        const_cast<QoreObject*>(old_owner)->tDeref();
    }
}

bool QoreDataFrame::scanValues(QorePrivateDataScanner& scanner) {
    // the scan never blocks (see AbstractScannablePrivateData::scanValues()): with the lock held by another thread
    // the columns cannot be reported, and the collector scans the object again once it has been released
    std::unique_lock<std::mutex> slk(scan_mtx, std::try_to_lock);
    if (!slk.owns_lock()) {
        scanner.contended();
        return false;
    }
    if (!scan_columns) {
        return false;
    }
    return scanColumnValues(columns, scanner);
}

void setDataFramePrivate(QoreObject& obj, QoreDataFrame* df) {
    assert(df);
    // a reference for this function: other code that has the object already can delete it at any time
    ExceptionSink xsink;
    df->ref();
    ReferenceHolder<QoreDataFrame> ref(df, &xsink);
    obj.setPrivate(CID_DATAFRAME, df);
    df->attach(obj);
}

//! Returns the hash in a list element, or nullptr if the element has another type
/** QoreValue::get() does not check the type of the value, so the type must be checked first
*/
static const QoreHashNode* getElementHash(const QoreListNode* l, size_t i) {
    QoreValue v = l->retrieveEntry(i);
    return v.getType() == NT_HASH ? v.get<const QoreHashNode>() : nullptr;
}

//! Returns the list in a list element, or nullptr if the element has another type
static const QoreListNode* getElementList(const QoreListNode* l, size_t i) {
    QoreValue v = l->retrieveEntry(i);
    return v.getType() == NT_LIST ? v.get<const QoreListNode>() : nullptr;
}

QoreDataFrame* QoreDataFrame::fromRecords(const QoreListNode* records,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "building DataFrame from records")) {
        return nullptr;
    }
    if (!records || records->empty()) {
        return new QoreDataFrame();
    }

    // First pass: collect column names from the first record
    const QoreHashNode* first = getElementHash(records, 0);
    if (!first) {
        xsink->raiseException("DATAFRAME-ERROR",
            "expected list of hashes, got non-hash element at index 0");
        return nullptr;
    }

    std::vector<std::string> col_names;
    col_names.reserve(first->size());
    ConstHashIterator hi(first);
    while (hi.next()) {
        col_names.push_back(hi.getKey());
    }

    int64_t n = (int64_t)records->size();
    size_t num_cols = col_names.size();
    std::vector<const char*> col_keys;
    col_keys.reserve(num_cols);
    for (const std::string& name : col_names) {
        col_keys.push_back(name.c_str());
    }

    std::vector<ColumnType> fast_types(num_cols);
    bool can_fast = true;
    for (size_t c = 0; c < num_cols; ++c) {
        fast_types[c] = fastRecordColumnType(first->getKeyValue(col_keys[c]));
        if (fast_types[c] == ColumnType::AUTO) {
            can_fast = false;
            break;
        }
    }

    if (can_fast) {
        auto* df = new QoreDataFrame();
        df->n_rows = n;
        df->columns.reserve(num_cols);
        df->col_index.reserve(num_cols);

        for (size_t c = 0; c < num_cols; ++c) {
            auto data = std::make_shared<ColumnData>();
            initializeRecordColumnData(*data, fast_types[c], n);

            Column col;
            col.name = col_names[c];
            col.data = std::move(data);
            df->col_index[col.name] = df->columns.size();
            df->columns.push_back(std::move(col));
        }

        bool fast_failed = false;
        ExceptionSink fast_xsink;
        std::vector<int> date_kinds(num_cols, -1);
        for (int64_t i = 0; i < n; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "building DataFrame from records")) {
                delete df;
                return nullptr;
            }
            const QoreHashNode* row = getElementHash(records, i);
            if (!row) {
                xsink->raiseException("DATAFRAME-ERROR",
                    "expected hash at index " QLLD ", got non-hash", (int64)i);
                delete df;
                return nullptr;
            }
            for (size_t c = 0; c < num_cols; ++c) {
                QoreValue value = row->getKeyValue(col_keys[c]);
                if (!fastRecordValueCompatible(fast_types[c], value)) {
                    fast_failed = true;
                    break;
                }
                // a value that cannot be stored in the column's cell is stored by the path that infers the type of
                // every column first, as a later value can make the column one that stores it, or raise its error
                // a date that is not of the kind of the others (a duration with absolute dates) makes a column that
                // holds any value, which the path that infers the type of every column first makes (qore#6107)
                if (storeRecordValue(*df->columns[c].data, i, value, date_kinds[c], &fast_xsink)) {
                    fast_xsink.clear();
                    fast_failed = true;
                    break;
                }
            }
            if (fast_failed) {
                break;
            }
        }

        if (!fast_failed) {
            // a column of durations has their schema (qore#6107)
            for (size_t c = 0; c < num_cols; ++c) {
                if (date_kinds[c] == DFDK_RELATIVE) {
                    dataFrameSetDurationSchema(*df->columns[c].data);
                }
            }
            return df;
        }
        delete df;
    }

    std::vector<RecordColumnInference> inferred(num_cols);
    std::vector<const QoreHashNode*> rows;
    rows.reserve(n);
    for (int64_t i = 0; i < n; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "inferring DataFrame record columns")) {
            return nullptr;
        }
        const QoreHashNode* row = getElementHash(records, i);
        if (!row) {
            xsink->raiseException("DATAFRAME-ERROR",
                "expected hash at index " QLLD ", got non-hash", (int64)i);
            return nullptr;
        }
        rows.push_back(row);
        for (size_t c = 0; c < num_cols; ++c) {
            mergeRecordColumnType(inferred[c], row->getKeyValue(col_keys[c]));
        }
    }

    auto* df = new QoreDataFrame();
    df->n_rows = n;
    df->columns.reserve(num_cols);
    df->col_index.reserve(num_cols);
    for (size_t c = 0; c < num_cols; ++c) {
        auto data = std::make_shared<ColumnData>();
        initializeRecordColumnData(*data, finishRecordColumnType(inferred[c]), n);
        if (data->type == ColumnType::DATE && inferred[c].has_relative_date) {
            dataFrameSetDurationSchema(*data);
        }

        Column col;
        col.name = col_names[c];
        col.data = std::move(data);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    for (int64_t i = 0; i < n; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building DataFrame from records")) {
            delete df;
            return nullptr;
        }
        const QoreHashNode* row = rows[i];
        for (size_t c = 0; c < num_cols; ++c) {
            // the dates of a date column are all of one kind here
            int date_kind = -1;
            if (storeRecordValue(*df->columns[c].data, i, row->getKeyValue(col_keys[c]), date_kind, xsink)) {
                delete df;
                return nullptr;
            }
        }
    }

    return df;
}

QoreDataFrame* QoreDataFrame::fromColumns(const QoreHashNode* columns,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "building DataFrame from columns")) {
        return nullptr;
    }
    if (!columns || columns->empty()) {
        return new QoreDataFrame();
    }

    auto* df = new QoreDataFrame();
    int64_t expected_rows = -1;

    ConstHashIterator hi(columns);
    while (hi.next()) {
        QoreValue col_value = hi.get();
        const QoreListNode* values = col_value.getType() == NT_LIST
            ? col_value.get<const QoreListNode>() : nullptr;
        const QoreBufferNode* buffer = col_value.getType() == NT_BUFFER
            ? col_value.get<const QoreBufferNode>() : nullptr;
        if (!values && !buffer) {
            xsink->raiseException("DATAFRAME-ERROR",
                "column '%s' value must be a list or buffer", hi.getKey());
            delete df;
            return nullptr;
        }

        int64_t col_rows = values ? (int64_t)values->size() : (int64_t)buffer->size();
        if (expected_rows < 0) {
            expected_rows = col_rows;
        } else if (col_rows != expected_rows) {
            xsink->raiseException("DATAFRAME-ERROR",
                "column '%s' has " QLLD " rows, expected " QLLD,
                hi.getKey(), (int64)col_rows, (int64)expected_rows);
            delete df;
            return nullptr;
        }

        Column col;
        col.name = hi.getKey();
        ReferenceHolder<QoreBufferNode> private_buffer(xsink);
        if (!values && privateColumnBuffer(buffer, private_buffer, !columns->is_unique(), xsink)) {
            delete df;
            return nullptr;
        }
        col.data = values
            ? buildColumnDataAuto(values, xsink)
            : buildColumnDataFromBuffer(buffer, xsink);
        if (*xsink) {
            delete df;
            return nullptr;
        }
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    df->n_rows = expected_rows >= 0 ? expected_rows : 0;
    return df;
}

QoreDataFrame* QoreDataFrame::fromColumnarResult(const QoreColumnarResult* result,
        ExceptionSink* xsink) {
    if (qore_check_cancel(xsink, "building DataFrame from columnar result")) {
        return nullptr;
    }
    if (!result) {
        return new QoreDataFrame();
    }

    auto* df = new QoreDataFrame();
    df->n_rows = static_cast<int64_t>(result->numRows());

    for (size_t i = 0; i < result->numColumns(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building DataFrame from columnar result")) {
            delete df;
            return nullptr;
        }

        const QoreColumnarResult::Column* src = result->getColumn(i);
        assert(src);

        Column col;
        col.name = src->name;

        switch (src->data.getType()) {
            case NT_LIST: {
                const QoreListNode* values = src->data.get<const QoreListNode>();
                ColumnType type = dataFrameTypeFromColumnarSchema(src->schema, src->column_type);
                col.data = type == ColumnType::AUTO
                    ? buildColumnData(values, ColumnType::AUTO, xsink) : buildColumnData(values, type, xsink);
                break;
            }
            case NT_BUFFER: {
                const QoreBufferNode* src_buffer = src->data.get<const QoreBufferNode>();
                ReferenceHolder<QoreBufferNode> private_buffer(xsink);
                if (privateColumnBuffer(src_buffer, private_buffer, true, xsink)) {
                    break;
                }
                if ((src->schema.kind == QoreColumnarTypeKind::Date
                            || src->schema.kind == QoreColumnarTypeKind::Timestamp
                            || src->schema.kind == QoreColumnarTypeKind::Duration)
                        && src_buffer->getElementType() == QoreBufferElementType::Int64) {
                    col.data = buildColumnDataFromTemporalBuffer(src_buffer, xsink);
                } else {
                    col.data = buildColumnDataFromBuffer(src_buffer, xsink);
                }
                break;
            }
            default:
                xsink->raiseException("DATAFRAME-ERROR",
                    "ColumnarResult column '%s' has unsupported storage type '%s'; expected list or buffer",
                    src->name.c_str(), src->data.getTypeName());
                delete df;
                return nullptr;
        }

        if (*xsink) {
            delete df;
            return nullptr;
        }
        if (col.data) {
            preserveColumnarSchema(*col.data, col.name, src->schema);
        }
        if (col.data && col.data->n_rows != df->n_rows) {
            xsink->raiseException("DATAFRAME-ERROR",
                "ColumnarResult column '%s' has " QLLD " rows, expected " QLLD,
                src->name.c_str(), (int64)col.data->n_rows, (int64)df->n_rows);
            delete df;
            return nullptr;
        }

        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df;
}

int64_t QoreDataFrame::numRows() const {
    std::lock_guard<std::mutex> lk(mtx);
    return n_rows;
}

int64_t QoreDataFrame::numCols() const {
    std::lock_guard<std::mutex> lk(mtx);
    return (int64_t)columns.size();
}

QoreListNode* QoreDataFrame::columnNames(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    ReferenceHolder<QoreListNode> list(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& col : columns) {
        list->push(new QoreStringNode(col.name), xsink);
    }
    return list.release();
}

QoreListNode* QoreDataFrame::dtypes(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    ReferenceHolder<QoreListNode> list(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& col : columns) {
        list->push(new QoreStringNode(columnTypeName(col.data->type)), xsink);
    }
    return list.release();
}

QoreHashNode* QoreDataFrame::shape(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclDataFrameShape, xsink), xsink);
    h->setKeyValue("rows", n_rows, xsink);
    h->setKeyValue("cols", (int64_t)columns.size(), xsink);
    return h.release();
}

int QoreDataFrame::getColIdx(const std::string& name, ExceptionSink* xsink) const {
    auto it = col_index.find(name);
    if (it == col_index.end()) {
        xsink->raiseException("DATAFRAME-COLUMN-ERROR",
            "column '%s' not found", name.c_str());
        return -1;
    }
    return (int)it->second;
}

QoreListNode* QoreDataFrame::getColumn(const std::string& name,
        ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    int idx = getColIdx(name, xsink);
    if (idx < 0) {
        return nullptr;
    }
    return columnToQoreList(*columns[idx].data, xsink);
}

QoreBufferNode* QoreDataFrame::getColumnBuffer(const std::string& name,
        ExceptionSink* xsink, bool* is_shared_storage) const {
    std::lock_guard<std::mutex> lk(mtx);
    int idx = getColIdx(name, xsink);
    if (idx < 0) {
        return nullptr;
    }
    if (is_shared_storage) {
        *is_shared_storage = columns[idx].data->hasDenseBuffer();
    }
    return columnToQoreBuffer(*columns[idx].data, xsink);
}

QoreHashNode* QoreDataFrame::getRow(int64_t index, ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (n_rows == 0) {
        xsink->raiseException("DATAFRAME-INDEX-ERROR",
            "row index " QLLD " out of range: DataFrame is empty", (int64)index);
        return nullptr;
    }
    if (index < 0 || index >= n_rows) {
        xsink->raiseException("DATAFRAME-INDEX-ERROR",
            "row index " QLLD " out of range (0.." QLLD ")", (int64)index, (int64)(n_rows - 1));
        return nullptr;
    }

    // the column names are the keys of the row; a name with a NUL character cannot be a key
    if (checkDataFrameColumnKeys(columns, xsink)) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> row(new QoreHashNode(autoTypeInfo), xsink);
    for (const auto& col : columns) {
        QoreValue v = col.data->getValueAt(index, xsink);
        if (*xsink) {
            return nullptr;
        }
        row->setKeyValue(col.name.c_str(), v, xsink);
    }
    return row.release();
}

QoreDataFrame* QoreDataFrame::sliceRows(int64_t start, int64_t count,
        ExceptionSink* xsink) const {
    // Caller must hold lock
    auto* df = new QoreDataFrame();
    df->n_rows = count;

    for (const auto& src_col : columns) {
        if (df->columns.size() && !(df->columns.size() % 100)
                && qore_check_cancel(xsink, "slicing DataFrame rows")) {
            delete df;
            return nullptr;
        }

        std::shared_ptr<ColumnData> new_data;
        if (src_col.data->hasDenseBuffer()) {
            ReferenceHolder<QoreBufferNode> buffer(src_col.data->dense_buffer->view(
                static_cast<size_t>(start), static_cast<size_t>(count)), xsink);
            new_data = buildColumnDataFromDenseRows(*src_col.data, *buffer, xsink);
            if (*xsink) {
                delete df;
                return nullptr;
            }
        } else {
            new_data = std::make_shared<ColumnData>();
            new_data->type = src_col.data->type;
            new_data->n_rows = count;
            new_data->null_mask.assign(
                src_col.data->null_mask.begin() + start,
                src_col.data->null_mask.begin() + start + count);

            switch (src_col.data->type) {
                case ColumnType::FLOAT64:
                    new_data->float_data = src_col.data->float_data.segment(start, count);
                    break;
                case ColumnType::INT64:
                    new_data->int_data.assign(
                        src_col.data->int_data.begin() + start,
                        src_col.data->int_data.begin() + start + count);
                    break;
                case ColumnType::STRING:
                    new_data->str_data.assign(
                        src_col.data->str_data.begin() + start,
                        src_col.data->str_data.begin() + start + count);
                    break;
                case ColumnType::BOOL:
                    new_data->bool_data.assign(
                        src_col.data->bool_data.begin() + start,
                        src_col.data->bool_data.begin() + start + count);
                    break;
                case ColumnType::DATE:
                    new_data->date_data.assign(
                        src_col.data->date_data.begin() + start,
                        src_col.data->date_data.begin() + start + count);
                    break;
                case ColumnType::AUTO:
                    new_data->auto_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "slicing auto DataFrame rows")) {
                            delete df;
                            return nullptr;
                        }
                        if (!new_data->null_mask[i]) {
                            new_data->setAutoValue(i, src_col.data->auto_data[start + i], xsink);
                        }
                    }
                    break;
                default:
                    break;
            }
        }
        if (new_data && src_col.data->has_columnar_schema) {
            preserveColumnarSchema(*new_data, src_col.name, src_col.data->columnar_schema);
        }
        if (new_data && src_col.data->external_column_kind != ExternalColumnKind::NONE) {
            sliceExternalColumnRef(*new_data, *src_col.data, start, count);
        }

        Column col;
        col.name = src_col.name;
        col.data = std::move(new_data);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df;
}

QoreDataFrame* QoreDataFrame::head(int64_t n, ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (n < 0) {
        n = 0;
    }
    if (n > n_rows) {
        n = n_rows;
    }
    return sliceRows(0, n, xsink);
}

QoreDataFrame* QoreDataFrame::tail(int64_t n, ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (n < 0) {
        n = 0;
    }
    if (n > n_rows) {
        n = n_rows;
    }
    return sliceRows(n_rows - n, n, xsink);
}

QoreDataFrame* QoreDataFrame::slice(int64_t start, int64_t end,
        ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (start < 0) {
        start = 0;
    }
    if (end > n_rows) {
        end = n_rows;
    }
    if (start >= end) {
        return new QoreDataFrame();
    }
    return sliceRows(start, end - start, xsink);
}

QoreDataFrame* QoreDataFrame::sliceRange(const QoreValue& start_index, const QoreValue& stop_index,
        ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (!n_rows) {
        return new QoreDataFrame();
    }

    bool no_start = start_index.isNothing();
    bool no_stop = stop_index.isNothing();
    int64_t start = no_start ? 0 : start_index.getAsBigInt();
    int64_t stop = no_stop ? n_rows - 1 : stop_index.getAsBigInt();

    if ((no_start && stop < 0) || (no_stop && start >= n_rows)) {
        return new QoreDataFrame();
    }

    if (start < stop) {
        if (start >= n_rows || stop < 0) {
            return new QoreDataFrame();
        }
        if (start < 0) {
            start = 0;
        }
        if (stop >= n_rows) {
            stop = n_rows - 1;
        }
        return sliceRows(start, stop - start + 1, xsink);
    }

    if (stop > n_rows - 1 || start < 0) {
        return new QoreDataFrame();
    }
    if (stop < 0) {
        stop = 0;
    }
    if (start >= n_rows) {
        start = n_rows - 1;
    }

    std::vector<int64_t> indices;
    indices.reserve(start - stop + 1);
    for (int64_t i = start; i >= stop; --i) {
        if (indices.size() && !(indices.size() % 100) && qore_check_cancel(xsink, "slicing DataFrame range")) {
            return nullptr;
        }
        indices.push_back(i);
    }
    return selectRows(indices, xsink);
}

QoreListNode* QoreDataFrame::toRecords(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "converting DataFrame to records")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);
    // the column names are the keys of each record; a name with a NUL character cannot be a key
    if (checkDataFrameColumnKeys(columns, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> list(new QoreListNode(autoTypeInfo), xsink);

    for (int64_t i = 0; i < n_rows; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "converting DataFrame to records")) {
            return nullptr;
        }
        ReferenceHolder<QoreHashNode> row(new QoreHashNode(autoTypeInfo), xsink);
        for (const auto& col : columns) {
            QoreValue v = col.data->getValueAt(i, xsink);
            if (*xsink) {
                return nullptr;
            }
            row->setKeyValue(col.name.c_str(), v, xsink);
        }
        list->push(row.release(), xsink);
    }

    return list.release();
}

QoreHashNode* QoreDataFrame::toColumnHash(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    // the column names are the keys of the hash; a name with a NUL character cannot be a key
    if (checkDataFrameColumnKeys(columns, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

    for (const auto& col : columns) {
        QoreListNode* values = columnToQoreList(*col.data, xsink);
        if (*xsink) {
            return nullptr;
        }
        h->setKeyValue(col.name.c_str(), values, xsink);
    }

    return h.release();
}

QoreColumnarResult* QoreDataFrame::toColumnarResult(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "converting DataFrame to columnar result")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);
    // a ColumnarResult names its columns with C strings, which are the keys of its records and column hashes; a name
    // with a NUL character cannot be one
    if (checkDataFrameColumnKeys(columns, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreColumnarResult> result(new QoreColumnarResult, xsink);

    for (const auto& col : columns) {
        if (result->numColumns() && !(result->numColumns() % 100)
                && qore_check_cancel(xsink, "converting DataFrame to columnar result")) {
            return nullptr;
        }

        const ColumnData& cd = *col.data;
        QoreColumnarColumnType columnar_type = columnarTypeFromDataFrameType(cd.type);
        QoreBufferElementType buffer_type = cd.hasDenseBuffer()
            ? cd.dense_buffer_type : bufferTypeFromDataFrameType(cd.type);
        bool nullable = cd.hasDenseBuffer() ? cd.dense_buffer->hasNullableElements() : cd.countNull() > 0;
        QoreColumnarTypeDescriptor schema;
        bool use_schema = cd.has_columnar_schema;
        if (use_schema) {
            schema = cd.columnar_schema;
            schema.name = col.name;
            schema.nullable = schema.nullable || nullable;
            if (schema.buffer_type == QoreBufferElementType::Invalid
                    && buffer_type != QoreBufferElementType::Invalid) {
                schema.buffer_type = buffer_type;
            }
            if (schema.column_type == QoreColumnarColumnType::Auto) {
                schema.column_type = columnar_type;
            }
        }

        // the column data, made again if the kept schema does not match it
        auto make_data = [&]() -> QoreValue {
            if (buffer_type != QoreBufferElementType::Invalid) {
                return columnToQoreBuffer(cd, xsink);
            }
            return columnToQoreList(cd, xsink);
        };

        if (use_schema) {
            ValueHolder data(make_data(), xsink);
            if (*xsink) {
                return nullptr;
            }
            // the schema kept from a ColumnarResult or Arrow column describes the column as it was then; a column
            // whose values no longer match it (qore#6214), so that the schema is refused or the values cannot be
            // stored in the buffer of its kind, is added with the schema of its values
            ExceptionSink schema_xsink;
            if (!result->addColumn(col.name.c_str(), data.release(), schema, &schema_xsink)) {
                continue;
            }
            // the error code is read in either string representation: an exception's values can be inline strings
            QoreStringDataHelper err_str(schema_xsink.getExceptionErr());
            if (!err_str || (err_str != "COLUMNAR-SCHEMA-ERROR" && err_str != "BUFFER-TYPE-ERROR"
                    && err_str != "BUFFER-RANGE-ERROR" && err_str != "COLUMNAR-RESULT-ERROR")) {
                xsink->assimilate(schema_xsink);
                return nullptr;
            }
            schema_xsink.clear();
        }

        ValueHolder data(make_data(), xsink);
        if (*xsink) {
            return nullptr;
        }
        if (result->addColumn(col.name.c_str(), data.release(), columnar_type, buffer_type, nullable, "", xsink)) {
            return nullptr;
        }
    }

    return result.release();
}

QoreListNode* QoreDataFrame::describe(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "computing DataFrame statistics")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);
    ReferenceHolder<QoreListNode> result(new QoreListNode(hashdeclColumnStats->getTypeInfo()), xsink);

    for (const auto& col : columns) {
        ReferenceHolder<QoreHashNode> stats(new QoreHashNode(hashdeclColumnStats, xsink), xsink);
        const ColumnData& cd = *col.data;

        stats->setKeyValue("name", new QoreStringNode(col.name), xsink);
        stats->setKeyValue("dtype", new QoreStringNode(columnTypeName(cd.type)), xsink);
        stats->setKeyValue("count", cd.countNonNull(), xsink);
        stats->setKeyValue("null_count", cd.countNull(), xsink);

        // Numeric statistics for float64 and int64
        if (cd.type == ColumnType::FLOAT64 || cd.type == ColumnType::INT64) {
            // Collect non-null values
            std::vector<double> vals;
            vals.reserve(cd.n_rows);
            for (int64_t i = 0; i < cd.n_rows; ++i) {
                if (!cd.isNull(i)) {
                    double v = (cd.type == ColumnType::FLOAT64)
                        ? cd.float_data(i) : (double)cd.int_data[i];
                    vals.push_back(v);
                }
            }

            if (!vals.empty()) {
                // a NaN value cannot be ordered for the minimum, the maximum and the quantiles; it raises
                // NAN-COMPARE-ERROR, as the <=> operator and sortBy() do, before the values are sorted (qore#6107)
                if (cd.type == ColumnType::FLOAT64 && std::any_of(vals.begin(), vals.end(), [] (double v) {
                        return std::isnan(v);
                    })) {
                    xsink->raiseException("NAN-COMPARE-ERROR", "DataFrame column '%s' has a NaN value, which cannot "
                        "be ordered for its minimum, maximum and quantiles", col.name.c_str());
                    return nullptr;
                }
                std::sort(vals.begin(), vals.end());
                double sum = 0;
                for (double v : vals) {
                    sum += v;
                }
                double mean = sum / vals.size();

                double var_sum = 0;
                for (double v : vals) {
                    var_sum += (v - mean) * (v - mean);
                }
                double std_val = (vals.size() > 1)
                    ? std::sqrt(var_sum / (vals.size() - 1)) : 0.0;

                auto percentile = [&vals](double p) -> double {
                    double idx = p * (vals.size() - 1);
                    int lo = (int)idx;
                    int hi = lo + 1;
                    if (hi >= (int)vals.size()) {
                        return vals.back();
                    }
                    double frac = idx - lo;
                    return vals[lo] * (1.0 - frac) + vals[hi] * frac;
                };

                stats->setKeyValue("mean", mean, xsink);
                stats->setKeyValue("std", std_val, xsink);
                stats->setKeyValue("min", vals.front(), xsink);
                stats->setKeyValue("q25", percentile(0.25), xsink);
                stats->setKeyValue("q50", percentile(0.50), xsink);
                stats->setKeyValue("q75", percentile(0.75), xsink);
                stats->setKeyValue("max", vals.back(), xsink);
            }
        }

        // Unique count for string columns
        if (cd.type == ColumnType::STRING) {
            qore_keyed_string_set uniq;
            QORE_KEYED_HASH_SITE("dataframe-5", uniq);
            for (int64_t i = 0; i < cd.n_rows; ++i) {
                if (!cd.isNull(i)) {
                    uniq.insert(cd.str_data[i]);
                }
            }
            stats->setKeyValue("unique_count", (int64_t)uniq.size(), xsink);
        }

        result->push(stats.release(), xsink);
    }

    return result.release();
}

QoreStringNode* QoreDataFrame::toString(int64_t max_rows, ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);

    // no rows are shown for 0 or a negative number; the default is applied by the caller
    if (max_rows < 0) {
        max_rows = 0;
    }

    std::ostringstream oss;
    // numbers are written in the classic locale: a global C++ locale that an embedding application or a module has
    // set with std::locale::global() must not change their decimal point or group their digits (qore#8471)
    oss.imbue(std::locale::classic());
    oss << "DataFrame(" << n_rows << " rows x " << columns.size() << " cols)\n";

    // Column headers; the string is in UTF-8, the encoding of the string cells, and the names, which are in the
    // default encoding, are converted to it
    for (size_t c = 0; c < columns.size(); ++c) {
        if (c > 0) {
            oss << "\t";
        }
        std::string name;
        ExceptionSink name_xsink;
        if (dataFrameUtf8Bytes(columns[c].name.data(), columns[c].name.size(), QCS_DEFAULT, name, &name_xsink)) {
            name_xsink.clear();
            name = columns[c].name;
        }
        oss << name;
    }
    oss << "\n";

    // Rows
    int64_t show = std::min(max_rows, n_rows);
    for (int64_t i = 0; i < show; ++i) {
        for (size_t c = 0; c < columns.size(); ++c) {
            if (c > 0) {
                oss << "\t";
            }
            const ColumnData& cd = *columns[c].data;
            if (cd.isNull(i)) {
                oss << "NULL";
            } else {
                switch (cd.type) {
                    case ColumnType::FLOAT64:
                        oss << cd.float_data(i);
                        break;
                    case ColumnType::INT64:
                        oss << cd.int_data[i];
                        break;
                    case ColumnType::STRING:
                        oss << cd.str_data[i];
                        break;
                    case ColumnType::BOOL:
                        oss << (cd.bool_data[i] ? "True" : "False");
                        break;
                    case ColumnType::DATE:
                        oss << cd.date_data[i];
                        break;
                    case ColumnType::AUTO:
                        oss << dataFrameUtf8Key(cd.auto_data[i]);
                        break;
                    default:
                        oss << "?";
                        break;
                }
            }
        }
        oss << "\n";
    }

    if (n_rows > show) {
        oss << "... (" << (n_rows - show) << " more rows)\n";
    }

    return new QoreStringNode(oss.str(), QCS_UTF8);
}

// --- ML Integration ---

QoreListNode* QoreDataFrame::toMatrix(const QoreListNode* col_list,
        ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);

    // Resolve columns — if null, use all numeric columns
    std::vector<size_t> col_indices;
    if (col_list && col_list->size() > 0) {
        for (size_t i = 0; i < col_list->size(); ++i) {
            std::string name;
            if (!getDataFrameString(col_list->retrieveEntry(i), name)) {
                xsink->raiseException("DATAFRAME-ERROR",
                    "toMatrix column list element %zu is not a string", i);
                return nullptr;
            }
            int idx = getColIdx(name, xsink);
            if (idx < 0) {
                return nullptr;
            }
            ColumnType t = columns[idx].data->type;
            if (t != ColumnType::FLOAT64 && t != ColumnType::INT64) {
                xsink->raiseException("DATAFRAME-ERROR",
                    "toMatrix: column '%s' is %s, not numeric",
                    name.c_str(), columnTypeName(t));
                return nullptr;
            }
            col_indices.push_back(idx);
        }
    } else {
        // All numeric columns
        for (size_t i = 0; i < columns.size(); ++i) {
            ColumnType t = columns[i].data->type;
            if (t == ColumnType::FLOAT64 || t == ColumnType::INT64) {
                col_indices.push_back(i);
            }
        }
    }

    // the rows are list<float> and the matrix list<list<float>>, as documented: a caller that needs these types
    // (the ML processors) then needs no cast, which would copy every row; a list is created with the type of its
    // values
    const QoreTypeInfo* row_type = qore_get_complex_list_type(floatTypeInfo);
    if (col_indices.empty()) {
        return new QoreListNode(row_type);
    }

    // Build matrix: list of row lists
    ReferenceHolder<QoreListNode> matrix(new QoreListNode(row_type), xsink);
    for (int64_t r = 0; r < n_rows; ++r) {
        ReferenceHolder<QoreListNode> row(new QoreListNode(floatTypeInfo), xsink);
        for (size_t ci : col_indices) {
            const ColumnData& cd = *columns[ci].data;
            if (cd.isNull(r)) {
                row->push(std::numeric_limits<double>::quiet_NaN(), xsink);
            } else if (cd.type == ColumnType::FLOAT64) {
                row->push(cd.float_data(r), xsink);
            } else {
                row->push((double)cd.int_data[r], xsink);
            }
        }
        matrix->push(row.release(), xsink);
    }

    return matrix.release();
}

QoreListNode* QoreDataFrame::toVector(const std::string& column,
        ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);

    int idx = getColIdx(column, xsink);
    if (idx < 0) {
        return nullptr;
    }

    const ColumnData& cd = *columns[idx].data;
    if (cd.type != ColumnType::FLOAT64 && cd.type != ColumnType::INT64) {
        xsink->raiseException("DATAFRAME-ERROR",
            "toVector: column '%s' is %s, not numeric",
            column.c_str(), columnTypeName(cd.type));
        return nullptr;
    }

    ReferenceHolder<QoreListNode> list(new QoreListNode(floatTypeInfo), xsink);
    for (int64_t i = 0; i < n_rows; ++i) {
        if (cd.isNull(i)) {
            list->push(std::numeric_limits<double>::quiet_NaN(), xsink);
        } else if (cd.type == ColumnType::FLOAT64) {
            list->push(cd.float_data(i), xsink);
        } else {
            list->push((double)cd.int_data[i], xsink);
        }
    }

    return list.release();
}

QoreDataFrame* QoreDataFrame::fromMatrix(const QoreListNode* matrix,
        const QoreListNode* column_names, ExceptionSink* xsink) {
    if (!matrix || matrix->empty()) {
        return new QoreDataFrame();
    }

    // Determine dimensions from first row
    const QoreListNode* first_row = getElementList(matrix, 0);
    if (!first_row) {
        xsink->raiseException("DATAFRAME-ERROR",
            "fromMatrix: first element is not a list");
        return nullptr;
    }
    size_t num_cols = first_row->size();
    int64_t num_rows = (int64_t)matrix->size();
    for (int64_t r = 1; r < num_rows; ++r) {
        if (!(r % 100) && qore_check_cancel(xsink, "checking DataFrame matrix rows")) {
            return nullptr;
        }
        QoreValue row = matrix->retrieveEntry(r);
        if (!row.isNullOrNothing() && row.getType() != NT_LIST) {
            xsink->raiseException("DATAFRAME-ERROR", "fromMatrix: the row at index " QLLD " is not a list; got type "
                "'%s' instead", (int64)r, row.getFullTypeName());
            return nullptr;
        }
    }

    // Generate column names if not provided
    std::vector<std::string> names;
    if (column_names && column_names->size() > 0) {
        for (size_t i = 0; i < column_names->size() && i < num_cols; ++i) {
            std::string name;
            names.push_back(getDataFrameString(column_names->retrieveEntry(i), name)
                ? name : ("col_" + std::to_string(i)));
        }
    }
    while (names.size() < num_cols) {
        names.push_back("col_" + std::to_string(names.size()));
    }

    // Build float64 columns
    auto* df = new QoreDataFrame();
    df->n_rows = num_rows;

    for (size_t c = 0; c < num_cols; ++c) {
        auto cd = std::make_shared<ColumnData>();
        cd->type = ColumnType::FLOAT64;
        cd->n_rows = num_rows;
        cd->null_mask.resize(num_rows, 0);
        cd->float_data.resize(num_rows);

        for (int64_t r = 0; r < num_rows; ++r) {
            const QoreListNode* row = getElementList(matrix, r);
            if (!row || c >= row->size()) {
                cd->null_mask[r] = 1;
                cd->float_data(r) = std::numeric_limits<double>::quiet_NaN();
            } else {
                QoreValue v = row->retrieveEntry(c);
                if (v.isNullOrNothing()) {
                    cd->null_mask[r] = 1;
                    cd->float_data(r) = std::numeric_limits<double>::quiet_NaN();
                } else {
                    cd->float_data(r) = v.getAsFloat();
                }
            }
        }

        Column col;
        col.name = names[c];
        col.data = std::move(cd);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df;
}

// --- Query Operations ---

QoreDataFrame* QoreDataFrame::selectRows(const std::vector<int64_t>& indices,
        ExceptionSink* xsink) const {
    // Caller must hold lock
    std::unique_ptr<QoreDataFrame> df(new QoreDataFrame());
    int64_t count = (int64_t)indices.size();
    df->n_rows = count;

    bool identity_selection = count == n_rows;
    if (identity_selection) {
        for (int64_t i = 0; i < count; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "checking DataFrame row selection")) {
                return nullptr;
            }
            if (indices[i] != i) {
                identity_selection = false;
                break;
            }
        }
    }
    if (!identity_selection) {
        int64_t contiguous_start = 0;
        if (getContiguousSelectionRange(indices, n_rows, contiguous_start, xsink)) {
            return sliceRows(contiguous_start, count, xsink);
        }
        if (*xsink) {
            return nullptr;
        }
    }

    for (const auto& src_col : columns) {
        if (df->columns.size() && !(df->columns.size() % 100)
                && qore_check_cancel(xsink, "selecting DataFrame rows")) {
            return nullptr;
        }

        std::shared_ptr<ColumnData> new_data;
        if (identity_selection) {
            new_data = src_col.data;
        } else if (src_col.data->hasDenseBuffer()) {
            const QoreBufferNode* src_buffer = src_col.data->dense_buffer;
            QoreBufferElementType element_type = src_col.data->dense_buffer_type;
            ReferenceHolder<QoreBufferNode> buffer(xsink);
            if (element_type == QoreBufferElementType::String) {
                // build the string buffer once from all selected values instead of rebuilding storage per row
                ReferenceHolder<QoreListNode> values(new QoreListNode(src_buffer->getElementTypeInfo()), xsink);
                for (int64_t i = 0; i < count; ++i) {
                    if (i && !(i % 100) && qore_check_cancel(xsink, "selecting dense DataFrame rows")) {
                        return nullptr;
                    }
                    QoreValue entry = src_buffer->getReferencedEntry(static_cast<size_t>(indices[i]), xsink);
                    if (*xsink) {
                        entry.discard(xsink);
                        return nullptr;
                    }
                    values->push(entry, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                }
                buffer = new QoreBufferNode(element_type, src_buffer->hasNullableElements(), *values, xsink);
                if (*xsink) {
                    return nullptr;
                }
            } else {
                // the buffer of the selected rows has the decimal precision and scale of the source buffer, so that
                // each decimal value of the source can be stored in it
                buffer = new QoreBufferNode(element_type, src_buffer->hasNullableElements(), static_cast<size_t>(count),
                    src_buffer->getDecimalPrecision(), src_buffer->getDecimalScale());
                // a fixed-width element is copied as it is stored, not as a Qore value, which a buffer cannot always
                // store again: a buffer<float32> does not accept a NaN or infinite value; a bool buffer is bit-packed
                size_t width = element_type == QoreBufferElementType::Bool
                    ? 0 : qore_buffer_element_storage_size(element_type);
                const uint8_t* src_data = width ? static_cast<const uint8_t*>(src_buffer->getRawData()) : nullptr;
                uint8_t* dst_data = src_data && count ? static_cast<uint8_t*>(buffer->getRawData()) : nullptr;
                if (dst_data) {
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting dense DataFrame rows")) {
                            return nullptr;
                        }
                        memcpy(dst_data + static_cast<size_t>(i) * width,
                            src_data + static_cast<size_t>(indices[i]) * width, width);
                    }
                    // the null elements are set after the values are copied
                    const uint8_t* src_validity = src_buffer->getRawValidityData();
                    size_t validity_offset = src_buffer->getRawValidityBitOffset();
                    for (int64_t i = 0; src_validity && i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting dense DataFrame rows")) {
                            return nullptr;
                        }
                        size_t bit = validity_offset + static_cast<size_t>(indices[i]);
                        if (!(src_validity[bit / 8] & (uint8_t(1) << (bit % 8)))
                                && buffer->setEntry(static_cast<size_t>(i), QoreValue(), xsink)) {
                            return nullptr;
                        }
                    }
                } else {
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting dense DataFrame rows")) {
                            return nullptr;
                        }
                        ValueHolder value(src_buffer->getReferencedEntry(static_cast<size_t>(indices[i]), xsink),
                            xsink);
                        if (*xsink || buffer->setEntry(static_cast<size_t>(i), *value, xsink)) {
                            return nullptr;
                        }
                    }
                }
            }

            new_data = buildColumnDataFromDenseRows(*src_col.data, *buffer, xsink);
            if (*xsink) {
                return nullptr;
            }
        } else {
            new_data = std::make_shared<ColumnData>();
            new_data->type = src_col.data->type;
            new_data->n_rows = count;
            new_data->null_mask.resize(count);

            switch (src_col.data->type) {
                case ColumnType::FLOAT64: {
                    new_data->float_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting float DataFrame rows")) {
                            return nullptr;
                        }
                        new_data->null_mask[i] = src_col.data->null_mask[indices[i]];
                        new_data->float_data(i) = src_col.data->float_data(indices[i]);
                    }
                    break;
                }
                case ColumnType::INT64: {
                    new_data->int_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting int DataFrame rows")) {
                            return nullptr;
                        }
                        new_data->null_mask[i] = src_col.data->null_mask[indices[i]];
                        new_data->int_data[i] = src_col.data->int_data[indices[i]];
                    }
                    break;
                }
                case ColumnType::STRING: {
                    new_data->str_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting string DataFrame rows")) {
                            return nullptr;
                        }
                        new_data->null_mask[i] = src_col.data->null_mask[indices[i]];
                        new_data->str_data[i] = src_col.data->str_data[indices[i]];
                    }
                    break;
                }
                case ColumnType::BOOL: {
                    new_data->bool_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting bool DataFrame rows")) {
                            return nullptr;
                        }
                        new_data->null_mask[i] = src_col.data->null_mask[indices[i]];
                        new_data->bool_data[i] = src_col.data->bool_data[indices[i]];
                    }
                    break;
                }
                case ColumnType::DATE: {
                    new_data->date_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting date DataFrame rows")) {
                            return nullptr;
                        }
                        new_data->null_mask[i] = src_col.data->null_mask[indices[i]];
                        new_data->date_data[i] = src_col.data->date_data[indices[i]];
                    }
                    break;
                }
                case ColumnType::AUTO: {
                    new_data->auto_data.resize(count);
                    for (int64_t i = 0; i < count; ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "selecting auto DataFrame rows")) {
                            return nullptr;
                        }
                        int64_t src_index = indices[i];
                        new_data->null_mask[i] = src_col.data->null_mask[src_index];
                        if (!new_data->null_mask[i]) {
                            new_data->setAutoValue(i, src_col.data->auto_data[src_index], xsink);
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }
        if (new_data && src_col.data->has_columnar_schema) {
            preserveColumnarSchema(*new_data, src_col.name, src_col.data->columnar_schema);
        }

        Column col;
        col.name = src_col.name;
        col.data = std::move(new_data);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df.release();
}

QoreDataFrame* QoreDataFrame::select(const QoreListNode* col_list,
        ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "selecting DataFrame columns")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);

    auto* df = new QoreDataFrame();
    df->n_rows = n_rows;

    for (size_t i = 0; i < col_list->size(); ++i) {
        std::string name;
        if (!getDataFrameString(col_list->retrieveEntry(i), name)) {
            xsink->raiseException("DATAFRAME-ERROR",
                "column list element %zu is not a string", i);
            delete df;
            return nullptr;
        }
        int idx = getColIdx(name, xsink);
        if (idx < 0) {
            delete df;
            return nullptr;
        }
        // Share the column data (COW — no copy until mutation)
        Column col;
        col.name = name;
        col.data = columns[idx].data;
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df;
}

namespace {
//! Sets the row mask for a core comparison of each cell of a typed column with a value of its own type
/** A loop for each operator, without a branch on the operator or a check for cancellation in it, so that the
    compiler vectorizes it; a cell compares as the C++ operator compares it, as the generic loop does
*/
template <typename T>
bool compareTypedColumnMask(const T* cells, T cmp, bool op_eq, bool op_ne, bool op_lt, bool op_le, bool op_gt,
        uint8_t* mask, int64_t n_rows, ExceptionSink* xsink) {
    const char* what = "building DataFrame row mask";
    if (op_eq) {
        return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
            for (int64_t i = begin; i < end; ++i) { mask[i] = cells[i] == cmp; }
        });
    }
    if (op_ne) {
        return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
            for (int64_t i = begin; i < end; ++i) { mask[i] = cells[i] != cmp; }
        });
    }
    if (op_lt) {
        return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
            for (int64_t i = begin; i < end; ++i) { mask[i] = cells[i] < cmp; }
        });
    }
    if (op_le) {
        return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
            for (int64_t i = begin; i < end; ++i) { mask[i] = cells[i] <= cmp; }
        });
    }
    if (op_gt) {
        return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
            for (int64_t i = begin; i < end; ++i) { mask[i] = cells[i] > cmp; }
        });
    }
    return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
        for (int64_t i = begin; i < end; ++i) { mask[i] = cells[i] >= cmp; }
    });
}

//! Sets the row mask for a core comparison of each cell of a string column with a string in UTF-8
/** Strings compare by their bytes, as std::string compares them in the generic loop; equality compares the sizes
    first, then the bytes
*/
bool compareStringColumnMask(const std::string* cells, const std::string& cmp, bool op_eq, bool op_ne, bool op_lt,
        bool op_le, bool op_gt, uint8_t* mask, int64_t n_rows, ExceptionSink* xsink) {
    const char* what = "building DataFrame row mask";
    if (op_eq || op_ne) {
        const char* cmp_data = cmp.data();
        const size_t cmp_size = cmp.size();
        const uint8_t match = op_eq ? 1 : 0;
        return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
            for (int64_t i = begin; i < end; ++i) {
                const std::string& cell = cells[i];
                const bool eq = cell.size() == cmp_size && !memcmp(cell.data(), cmp_data, cmp_size);
                mask[i] = eq ? match : static_cast<uint8_t>(!match);
            }
        });
    }
    return forDataFrameRowBlocks(n_rows, xsink, what, [&](int64_t begin, int64_t end) {
        for (int64_t i = begin; i < end; ++i) {
            const int c = cells[i].compare(cmp);
            mask[i] = op_lt ? c < 0 : (op_le ? c <= 0 : (op_gt ? c > 0 : c >= 0));
        }
    });
}
}

std::vector<uint8_t> QoreDataFrame::compareColumnMask(const std::string& column, const std::string& op,
        QoreValue value, ExceptionSink* xsink) const {
    // Validate operator; never destroyed: a Program destroyed at exit can filter a DataFrame (#8548)
    static const QoreNeverDestroyedLocal<const std::unordered_set<std::string>> valid_ops_storage(
        std::unordered_set<std::string> {
            "==", "!=", "<", "<=", ">", ">=",
            "in", "not_in", "contains", "startswith", "endswith",
            "is_null", "not_null",
        });
    const std::unordered_set<std::string>& valid_ops = valid_ops_storage.get();
    if (!valid_ops.count(op)) {
        xsink->raiseException("DATAFRAME-FILTER-ERROR",
            "unknown filter operator '%s'; valid operators: ==, !=, <, <=, >, >=, "
            "in, not_in, contains, startswith, endswith, is_null, not_null", op.c_str());
        return {};
    }

    if (qore_check_cancel(xsink, "building DataFrame row mask")) {
        return {};
    }
    std::lock_guard<std::mutex> lk(mtx);

    int col_idx = getColIdx(column, xsink);
    if (col_idx < 0) {
        return {};
    }

    const ColumnData& cd = *columns[col_idx].data;
    std::vector<uint8_t> mask(n_rows, 0);

    const bool op_eq = op == "==";
    const bool op_ne = op == "!=";
    const bool op_lt = op == "<";
    const bool op_le = op == "<=";
    const bool op_gt = op == ">";
    const bool op_ge = op == ">=";
    const bool op_in = op == "in";
    const bool op_not_in = op == "not_in";
    const bool op_contains = op == "contains";
    const bool op_startswith = op == "startswith";
    const bool op_endswith = op == "endswith";
    const bool op_is_null = op == "is_null";
    const bool op_not_null = op == "not_null";
    const bool cmp_is_null = value.isNullOrNothing();
    const QoreListNode* cmp_list = nullptr;
    if (op_in || op_not_in) {
        if (value.getType() != NT_LIST) {
            xsink->raiseException("DATAFRAME-FILTER-ERROR",
                "filter operator '%s' expects a list value, got %s",
                op.c_str(), value.getFullTypeName());
            return {};
        }
        cmp_list = value.get<const QoreListNode>();
    }
    // a cell is compared with the value as the core operators (==, !=, <, <=, > and >=) compare them (qore#6061); the
    // typed comparison of a column's cells is used only for a value with which it gives the core operators' result,
    // which is a value of the column's own type (and an int for a float column, which the core operators compare as a
    // float); with any other value, the comparison kind is AUTO, and each cell is compared as a value of any type
    const bool op_core = op_eq || op_ne || op_lt || op_le || op_gt || op_ge;
    // the core operators compare an enum member as its value
    const QoreValue cmp_value = value.isEnum() ? value.getEnumMember()->getValue() : value;
    const qore_type_t cmp_type = cmp_value.getType();
    ColumnType cmp_kind = cd.type;
    double cmp_float = 0.0;
    int64_t cmp_int = 0;
    bool cmp_bool = false;
    int64_t cmp_date = 0;
    std::string cmp_string;
    if (!cmp_is_null) {
        switch (cd.type) {
            case ColumnType::FLOAT64:
                if (op_core) {
                    if (cmp_type == NT_FLOAT || cmp_type == NT_INT) {
                        cmp_float = cmp_value.getAsFloat();
                    } else {
                        cmp_kind = ColumnType::AUTO;
                    }
                }
                break;
            case ColumnType::INT64:
                if (op_core) {
                    if (cmp_type == NT_INT) {
                        cmp_int = cmp_value.getAsBigInt();
                    } else {
                        cmp_kind = ColumnType::AUTO;
                    }
                }
                break;
            case ColumnType::STRING:
                if (op_core) {
                    // a cell is a string in UTF-8; the core operators convert the value to the encoding of the cell
                    // and compare the bytes of strings in UTF-8, so the typed comparison is used when the value can
                    // be converted to UTF-8
                    if (cmp_type == NT_STRING) {
                        ExceptionSink conv_xsink;
                        QoreStringValueHelper sh(cmp_value, QCS_UTF8, &conv_xsink);
                        if (conv_xsink) {
                            // the core comparison of each cell raises the exception
                            conv_xsink.clear();
                            cmp_kind = ColumnType::AUTO;
                        } else {
                            cmp_string = dataFrameStdString(*sh);
                        }
                    } else {
                        cmp_kind = ColumnType::AUTO;
                    }
                } else if (op_contains || op_startswith || op_endswith) {
                    // the value is converted to the encoding of the cells, UTF-8, as for a column that holds any
                    // value (qoreDataFrameStringPredicate()), which raises a conversion error for the first cell that
                    // is not null
                    ExceptionSink conv_xsink;
                    QoreStringValueHelper sh(value, QCS_UTF8, &conv_xsink);
                    if (conv_xsink) {
                        if (cd.countNonNull()) {
                            xsink->assimilate(conv_xsink);
                            return {};
                        }
                        conv_xsink.clear();
                    } else {
                        cmp_string = dataFrameStdString(*sh);
                    }
                }
                break;
            case ColumnType::BOOL:
                if (op_core) {
                    if (cmp_type == NT_BOOLEAN) {
                        cmp_bool = cmp_value.getAsBool();
                    } else {
                        cmp_kind = ColumnType::AUTO;
                    }
                }
                break;
            case ColumnType::DATE:
                // the cells of a duration column are relative dates, which are always compared as values
                if (cd.isDuration()) {
                    if (op_core || op_in || op_not_in) {
                        cmp_kind = ColumnType::AUTO;
                    }
                } else if (op_core) {
                    if (qoreDataFrameIsAbsoluteDateMicros(cmp_value)) {
                        cmp_date = cmp_value.get<const DateTimeNode>()->getEpochMicrosecondsUTC();
                    } else {
                        cmp_kind = ColumnType::AUTO;
                    }
                } else if ((op_in || op_not_in) && !qoreDataFrameListHasOnlyAbsoluteDates(cmp_list)) {
                    cmp_kind = ColumnType::AUTO;
                }
                break;
            default:
                break;
        }
    }

    // a core operator with a value of the column's own type: a tight loop for each type and operator, which the
    // compiler vectorizes, then a pass over the null cells, which no such comparison matches; a column of any values
    // (AUTO), whose comparison kind is its own type, is compared cell by cell below
    if (op_core && !cmp_is_null && cmp_kind == cd.type && cmp_kind != ColumnType::AUTO) {
        bool done = true;
        switch (cmp_kind) {
            case ColumnType::FLOAT64:
                done = compareTypedColumnMask(cd.float_data.data(), cmp_float, op_eq, op_ne, op_lt, op_le, op_gt,
                    mask.data(), n_rows, xsink);
                break;
            case ColumnType::INT64:
                done = compareTypedColumnMask(cd.int_data.data(), cmp_int, op_eq, op_ne, op_lt, op_le, op_gt,
                    mask.data(), n_rows, xsink);
                break;
            case ColumnType::DATE:
                done = compareTypedColumnMask(cd.date_data.data(), cmp_date, op_eq, op_ne, op_lt, op_le, op_gt,
                    mask.data(), n_rows, xsink);
                break;
            case ColumnType::BOOL: {
                const uint8_t cmp_byte = cmp_bool ? 1 : 0;
                done = compareTypedColumnMask(cd.bool_data.data(), cmp_byte, op_eq, op_ne, op_lt, op_le, op_gt,
                    mask.data(), n_rows, xsink);
                break;
            }
            case ColumnType::STRING:
                done = compareStringColumnMask(cd.str_data.data(), cmp_string, op_eq, op_ne, op_lt, op_le, op_gt,
                    mask.data(), n_rows, xsink);
                break;
            default:
                // not reached: the comparison kind of any other column is AUTO
                assert(false);
                done = false;
                break;
        }
        if (!done) {
            return {};
        }
        if (!cd.null_mask.empty()) {
            const uint8_t* nulls = cd.null_mask.data();
            const int64_t n_nulls = std::min(n_rows, static_cast<int64_t>(cd.null_mask.size()));
            uint8_t* m = mask.data();
            for (int64_t i = 0; i < n_nulls; ++i) {
                m[i] &= static_cast<uint8_t>(!nulls[i]);
            }
        }
        return mask;
    }

    for (int64_t i = 0; i < n_rows; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building DataFrame row mask")) {
            return {};
        }

        if (cd.isNull(i)) {
            if (op_in || op_not_in) {
                bool match = qoreDataFrameListContainsValue(cmp_list, QoreValue(), xsink);
                if (*xsink) {
                    return {};
                }
                mask[i] = (op_in ? match : !match) ? 1 : 0;
            } else {
                mask[i] = (op_is_null || (op_eq && cmp_is_null)) ? 1 : 0;
            }
            continue;
        }

        if (op_not_null) {
            mask[i] = 1;
            continue;
        }
        if (op_is_null || cmp_is_null) {
            mask[i] = (op_ne && cmp_is_null) ? 1 : 0;
            continue;
        }

        bool match = false;

        if (cmp_kind == ColumnType::FLOAT64) {
            double cell = cd.float_data(i);
            if (op_in || op_not_in) {
                // a value can hold a float in a node of its own, which the holder releases
                ValueHolder cell_value(QoreValue(cell), xsink);
                match = qoreDataFrameListContainsValue(cmp_list, *cell_value, xsink);
            }
            else if (op_eq) { match = cell == cmp_float; }
            else if (op_ne) { match = cell != cmp_float; }
            else if (op_lt) { match = cell < cmp_float; }
            else if (op_le) { match = cell <= cmp_float; }
            else if (op_gt) { match = cell > cmp_float; }
            else if (op_ge) { match = cell >= cmp_float; }
        } else if (cmp_kind == ColumnType::INT64) {
            int64_t cell = cd.int_data[i];
            if (op_in || op_not_in) {
                // a value holds an int outside of the 48-bit range in a node of its own, which the holder releases
                ValueHolder cell_value(QoreValue(cell), xsink);
                match = qoreDataFrameListContainsValue(cmp_list, *cell_value, xsink);
            }
            else if (op_eq) { match = cell == cmp_int; }
            else if (op_ne) { match = cell != cmp_int; }
            else if (op_lt) { match = cell < cmp_int; }
            else if (op_le) { match = cell <= cmp_int; }
            else if (op_gt) { match = cell > cmp_int; }
            else if (op_ge) { match = cell >= cmp_int; }
        } else if (cmp_kind == ColumnType::STRING) {
            const std::string& cell = cd.str_data[i];
            if (op_in || op_not_in) { match = qoreDataFrameListContainsString(cmp_list, cell, xsink); }
            else if (op_eq) { match = cell == cmp_string; }
            else if (op_ne) { match = cell != cmp_string; }
            // byte order (std::char_traits<char> compares unsigned), as QoreString::compare() orders strings in the
            // same encoding, as by the core operators
            else if (op_lt) { match = cell < cmp_string; }
            else if (op_le) { match = cell <= cmp_string; }
            else if (op_gt) { match = cell > cmp_string; }
            else if (op_ge) { match = cell >= cmp_string; }
            else if (op_contains) { match = cell.find(cmp_string) != std::string::npos; }
            else if (op_startswith) { match = cell.compare(0, cmp_string.size(), cmp_string) == 0; }
            else if (op_endswith) {
                match = cell.size() >= cmp_string.size()
                    && cell.compare(cell.size() - cmp_string.size(), cmp_string.size(), cmp_string) == 0;
            }
        } else if (cmp_kind == ColumnType::BOOL) {
            bool cell = cd.bool_data[i];
            if (op_in || op_not_in) { match = qoreDataFrameListContainsValue(cmp_list, QoreValue(cell), xsink); }
            else if (op_eq) { match = cell == cmp_bool; }
            else if (op_ne) { match = cell != cmp_bool; }
            // the core operators order bools as False < True
            else if (op_lt) { match = cell < cmp_bool; }
            else if (op_le) { match = cell <= cmp_bool; }
            else if (op_gt) { match = cell > cmp_bool; }
            else if (op_ge) { match = cell >= cmp_bool; }
        } else if (cmp_kind == ColumnType::DATE) {
            int64_t cell = cd.date_data[i];
            if (op_in || op_not_in) { match = qoreDataFrameListContainsDateMicros(cmp_list, cell, xsink); }
            else if (op_eq) { match = cell == cmp_date; }
            else if (op_ne) { match = cell != cmp_date; }
            else if (op_lt) { match = cell < cmp_date; }
            else if (op_le) { match = cell <= cmp_date; }
            else if (op_gt) { match = cell > cmp_date; }
            else if (op_ge) { match = cell >= cmp_date; }
        } else if (cmp_kind == ColumnType::AUTO) {
            if (cd.type == ColumnType::AUTO) {
                assert(i < static_cast<int64_t>(cd.auto_data.size()));
                match = qoreDataFrameAutoCellMatches(cd.auto_data[i], op, value, xsink);
            } else {
                // a typed cell compared with a value of another type is compared as the value that the DataFrame
                // returns for it
                ValueHolder cell(cd.getValueAt(i, xsink), xsink);
                if (!*xsink) {
                    match = qoreDataFrameAutoCellMatches(*cell, op, value, xsink);
                }
            }
            if (*xsink) {
                return {};
            }
        }

        if (*xsink) {
            return {};
        }
        if (op_not_in) {
            match = !match;
        }
        if (match) {
            mask[i] = 1;
        }
    }

    return mask;
}

QoreDataFrame* QoreDataFrame::filterMask(const std::vector<uint8_t>& mask, ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "filtering DataFrame with row mask")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);

    if (static_cast<int64_t>(mask.size()) != n_rows) {
        xsink->raiseException("DATAFRAME-FILTER-ERROR",
            "row mask length " QLLD " does not match DataFrame row count " QLLD,
            (int64)(static_cast<int64_t>(mask.size())), (int64)n_rows);
        return nullptr;
    }

    std::vector<int64_t> matching_rows;
    matching_rows.reserve(mask.size());
    for (int64_t i = 0; i < n_rows; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "filtering DataFrame with row mask")) {
            return nullptr;
        }
        if (mask[i]) {
            matching_rows.push_back(i);
        }
    }

    return selectRows(matching_rows, xsink);
}

QoreDataFrame* QoreDataFrame::filter(const std::string& column, const std::string& op,
        QoreValue value, ExceptionSink* xsink) const {
    std::vector<uint8_t> mask = compareColumnMask(column, op, value, xsink);
    if (*xsink) {
        return nullptr;
    }
    return filterMask(mask, xsink);
}

//! Compares two values as the core <=> operator does (QoreLogicalComparisonOperatorNode::doComparison()) (qore#6097)
/** @param cmp the result: -1, 0 or 1
    @return 0 for success, -1 if the operator raises an exception (NAN-COMPARE-ERROR for a NaN value)
*/
int qoreDataFrameCompareValues(QoreValue lhs, QoreValue rhs, int& cmp, ExceptionSink* xsink) {
    QoreValue l = lhs.isEnum() ? lhs.getEnumMember()->getValue() : lhs;
    QoreValue r = rhs.isEnum() ? rhs.getEnumMember()->getValue() : rhs;
    qore_type_t lt = l.getType();
    qore_type_t rt = r.getType();

    if (lt == NT_STRING || rt == NT_STRING) {
        QoreStringValueHelper ls(l);
        QoreStringValueHelper rs(r, ls->getEncoding(), xsink);
        if (*xsink) {
            return -1;
        }
        int rc = ls->compare(*rs);
        cmp = rc < 0 ? -1 : (rc > 0 ? 1 : 0);
        return 0;
    }

    // the result of a comparison with a number, as the operator computes it
    auto number_cmp = [&cmp](bool less, bool equal) {
        cmp = less ? -1 : (equal ? 0 : 1);
    };
    auto nan_error = [xsink](const char* what, const char* side) {
        xsink->raiseException("NAN-COMPARE-ERROR", "NaN in %s value on %s hand side of logical comparison operator",
            what, side);
        return -1;
    };

    if (lt == NT_NUMBER) {
        const QoreNumberNode* ln = l.get<const QoreNumberNode>();
        if (ln->nan()) {
            return nan_error("arbitrary-precision", "left");
        }
        switch (rt) {
            case NT_NUMBER: {
                const QoreNumberNode* rn = r.get<const QoreNumberNode>();
                if (rn->nan()) {
                    return nan_error("arbitrary-precision", "right");
                }
                number_cmp(ln->lessThan(*rn), ln->equals(*rn));
                return 0;
            }
            case NT_FLOAT: {
                double f = r.getAsFloat();
                if (std::isnan(f)) {
                    return nan_error("floating-point", "right");
                }
                number_cmp(ln->lessThan(f), ln->equals(f));
                return 0;
            }
            case NT_CHAR:
            case NT_INT:
            case NT_BOOLEAN: {
                int64 ri = r.getAsBigInt();
                number_cmp(ln->lessThan(ri), ln->equals(ri));
                return 0;
            }
            default: {
                ReferenceHolder<QoreNumberNode> rn(new QoreNumberNode(r), xsink);
                number_cmp(ln->lessThan(**rn), ln->equals(**rn));
                return 0;
            }
        }
    }

    if (rt == NT_NUMBER) {
        const QoreNumberNode* rn = r.get<const QoreNumberNode>();
        if (rn->nan()) {
            return nan_error("arbitrary-precision", "right");
        }
        switch (lt) {
            case NT_FLOAT: {
                double lf = l.getAsFloat();
                if (std::isnan(lf)) {
                    return nan_error("floating-point", "left");
                }
                number_cmp(rn->greaterThan(lf), rn->equals(lf));
                return 0;
            }
            case NT_CHAR:
            case NT_INT:
            case NT_BOOLEAN: {
                int64 li = l.getAsBigInt();
                number_cmp(rn->greaterThan(li), rn->equals(li));
                return 0;
            }
            default: {
                ReferenceHolder<QoreNumberNode> ln(new QoreNumberNode(l), xsink);
                number_cmp(ln->lessThan(*rn), ln->equals(*rn));
                return 0;
            }
        }
    }

    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        double lf = l.getAsFloat();
        if (std::isnan(lf)) {
            return nan_error("floating-point", "left");
        }
        double rf = r.getAsFloat();
        if (std::isnan(rf)) {
            return nan_error("floating-point", "right");
        }
        cmp = lf < rf ? -1 : (lf == rf ? 0 : 1);
        return 0;
    }

    if (lt == NT_INT || rt == NT_INT || lt == NT_CHAR || rt == NT_CHAR) {
        int64 li = l.getAsBigInt();
        int64 ri = r.getAsBigInt();
        cmp = li < ri ? -1 : (li == ri ? 0 : 1);
        return 0;
    }

    DateTimeValueHelper ld(l);
    DateTimeValueHelper rd(r);
    int rc = DateTime::compareDates(*ld, *rd);
    cmp = rc < 0 ? -1 : (rc > 0 ? 1 : 0);
    return 0;
}

QoreDataFrame* QoreDataFrame::sortBy(const QoreListNode* col_list,
        const QoreListNode* asc_list, ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "sorting DataFrame")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);

    if (n_rows == 0) {
        return new QoreDataFrame();
    }

    // Resolve column indices and ascending flags
    struct SortKey {
        int col_idx;
        bool ascending;
    };
    std::vector<SortKey> keys;

    for (size_t i = 0; i < col_list->size(); ++i) {
        std::string name;
        if (!getDataFrameString(col_list->retrieveEntry(i), name)) {
            xsink->raiseException("DATAFRAME-ERROR",
                "sort column list element %zu is not a string", i);
            return nullptr;
        }
        int idx = getColIdx(name, xsink);
        if (idx < 0) {
            return nullptr;
        }
        bool asc = true;
        if (asc_list && i < asc_list->size()) {
            asc = asc_list->retrieveEntry(i).getAsBool();
        }
        keys.push_back({idx, asc});
    }

    // Build index permutation
    std::vector<int64_t> perm(n_rows);
    for (int64_t i = 0; i < n_rows; ++i) {
        perm[i] = i;
    }

    // the cells of a column that holds any value are ordered as the core <=> operator orders them, which raises an
    // exception for a NaN value; the first one is raised after the sort, and the comparisons of such cells return
    // false after it
    ExceptionSink cmp_xsink;
    bool cmp_failed = false;
    std::stable_sort(perm.begin(), perm.end(), [&](int64_t a, int64_t b) -> bool {
        for (const auto& key : keys) {
            const ColumnData& cd = *columns[key.col_idx].data;
            bool a_null = cd.isNull(a);
            bool b_null = cd.isNull(b);
            // Nulls sort last
            if (a_null && b_null) { continue; }
            if (a_null) { return false; }
            if (b_null) { return true; }

            int cmp = 0;
            switch (cd.type) {
                case ColumnType::FLOAT64: {
                    double va = cd.float_data(a), vb = cd.float_data(b);
                    cmp = (va < vb) ? -1 : (va > vb) ? 1 : 0;
                    // a NaN value compares neither less nor greater; it raises NAN-COMPARE-ERROR, as with the <=>
                    // operator, which is checked only for values that are not ordered, so that it costs nothing
                    // for the others
                    if (!cmp && (std::isnan(va) || std::isnan(vb))) {
                        if (!cmp_failed) {
                            cmp_xsink.raiseException("NAN-COMPARE-ERROR", "NaN in floating-point value on %s hand "
                                "side of logical comparison operator", std::isnan(va) ? "left" : "right");
                            cmp_failed = true;
                        }
                        return false;
                    }
                    break;
                }
                case ColumnType::INT64: {
                    int64_t va = cd.int_data[a], vb = cd.int_data[b];
                    cmp = (va < vb) ? -1 : (va > vb) ? 1 : 0;
                    break;
                }
                case ColumnType::STRING:
                    cmp = cd.str_data[a].compare(cd.str_data[b]);
                    break;
                case ColumnType::BOOL: {
                    int va = cd.bool_data[a], vb = cd.bool_data[b];
                    cmp = (va < vb) ? -1 : (va > vb) ? 1 : 0;
                    break;
                }
                case ColumnType::DATE: {
                    int64_t va = cd.date_data[a], vb = cd.date_data[b];
                    cmp = (va < vb) ? -1 : (va > vb) ? 1 : 0;
                    break;
                }
                case ColumnType::AUTO:
                    assert(a < static_cast<int64_t>(cd.auto_data.size())
                        && b < static_cast<int64_t>(cd.auto_data.size()));
                    if (cmp_failed) {
                        return false;
                    }
                    if (qoreDataFrameCompareValues(cd.auto_data[a], cd.auto_data[b], cmp, &cmp_xsink)) {
                        cmp_failed = true;
                        return false;
                    }
                    break;
                default:
                    break;
            }
            if (cmp != 0) {
                return key.ascending ? (cmp < 0) : (cmp > 0);
            }
        }
        return false;  // equal
    });
    if (cmp_failed) {
        xsink->assimilate(cmp_xsink);
        return nullptr;
    }

    return selectRows(perm, xsink);
}

//! Copies the rows of a dense buffer to a dense buffer of the same element type, from the given row of the target
/** A fixed-width element is copied as it is stored (see selectRows()); a bool element is copied as a value.
    String buffers are built once in concat() rather than updated per row.

    @return 0 for success, -1 if an exception was raised
*/
static int copyDenseBufferRows(const QoreBufferNode& src, QoreBufferNode& dst, size_t offset, ExceptionSink* xsink) {
    size_t n = src.size();
    QoreBufferElementType element_type = src.getElementType();
    assert(element_type != QoreBufferElementType::String);
    size_t width = element_type == QoreBufferElementType::Bool
        ? 0 : qore_buffer_element_storage_size(element_type);
    const uint8_t* src_data = width ? static_cast<const uint8_t*>(src.getRawData()) : nullptr;
    uint8_t* dst_data = src_data && n ? static_cast<uint8_t*>(dst.getRawData()) : nullptr;
    if (!dst_data) {
        for (size_t i = 0; i < n; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "concatenating dense DataFrame rows")) {
                return -1;
            }
            ValueHolder value(src.getReferencedEntry(i, xsink), xsink);
            if (*xsink || dst.setEntry(offset + i, *value, xsink)) {
                return -1;
            }
        }
        return 0;
    }
    memcpy(dst_data + offset * width, src_data, n * width);
    const uint8_t* src_validity = src.getRawValidityData();
    size_t validity_offset = src.getRawValidityBitOffset();
    for (size_t i = 0; src_validity && i < n; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "concatenating dense DataFrame rows")) {
            return -1;
        }
        size_t bit = validity_offset + i;
        if (!(src_validity[bit / 8] & (uint8_t(1) << (bit % 8))) && dst.setEntry(offset + i, QoreValue(), xsink)) {
            return -1;
        }
    }
    return 0;
}

QoreDataFrame* QoreDataFrame::concat(const QoreListNode* dataframes, int axis,
        ExceptionSink* xsink) {
    if (!dataframes || dataframes->empty()) {
        return new QoreDataFrame();
    }
    if (axis != 0 && axis != 1) {
        xsink->raiseException("DATAFRAME-ERROR",
            "concat axis must be 0 (vertical) or 1 (horizontal), got %d", axis);
        return nullptr;
    }

    if (axis == 0) {
        // Vertical concat: stack rows; the columns of the first DataFrame are the columns of the result, and a later
        // DataFrame without one of them gives null values.
        //
        // No two DataFrame locks may be held at once: the same DataFrame may be given more than once, and another
        // thread may lock the same DataFrames in another order.  So a snapshot of each DataFrame is taken under its
        // own lock, one at a time, and the snapshots are merged without any lock held.  Column data is immutable
        // and shared, so a snapshot only copies references to it.
        struct Snapshot {
            std::vector<Column> columns;
            df_col_index_t col_index;
            int64_t n_rows;
        };
        std::vector<Snapshot> snapshots;
        snapshots.reserve(dataframes->size());
        for (size_t d = 0; d < dataframes->size(); ++d) {
            if (d && !(d % 100) && qore_check_cancel(xsink, "vertically concatenating DataFrames")) {
                return nullptr;
            }
            // an element of a list of objects can be a weak reference to an object
            ValueHolder held(dataframes->retrieveEntry(d).resolveIndirectRef(), xsink);
            if (*xsink) {
                return nullptr;
            }
            QoreObject* df_obj = held->getType() == NT_OBJECT ? held->get<QoreObject>() : nullptr;
            if (!df_obj) {
                xsink->raiseException("DATAFRAME-ERROR", "concat list element %zu is not a DataFrame", d);
                return nullptr;
            }
            ReferenceHolder<QoreDataFrame> cur_df(static_cast<QoreDataFrame*>(
                df_obj->getReferencedPrivateData(CID_DATAFRAME, xsink)), xsink);
            if (*xsink) {
                return nullptr;
            }
            if (!cur_df) {
                xsink->raiseException("DATAFRAME-ERROR", "concat list element %zu is not a DataFrame", d);
                return nullptr;
            }
            std::lock_guard<std::mutex> lk(cur_df->mtx);
            snapshots.push_back({cur_df->columns, cur_df->col_index, cur_df->n_rows});
        }

        const std::vector<Column>& first_columns = snapshots[0].columns;
        size_t num_cols = first_columns.size();

        // a column with dense storage (a float32 or decimal128 column, for example) whose source columns all have
        // dense storage of the same element type and decimal metadata (or are missing, which gives nulls) is
        // concatenated as dense storage, which keeps its element type and columnar schema (qore#6097)
        std::vector<bool> dense(num_cols, false);
        for (size_t c = 0; c < num_cols; ++c) {
            const ColumnData& first = *first_columns[c].data;
            if (!first.hasDenseBuffer()) {
                continue;
            }
            bool same = true;
            for (size_t d = 1; same && d < snapshots.size(); ++d) {
                auto it = snapshots[d].col_index.find(first_columns[c].name);
                if (it == snapshots[d].col_index.end()) {
                    continue;
                }
                const ColumnData& src = *snapshots[d].columns[it->second].data;
                // a timestamp and a duration column both have a buffer<int64> of microseconds (whatever the time
                // unit of their schema), which mean other values: absolute dates and time values
                same = src.hasDenseBuffer() && src.type == first.type
                    && src.dense_buffer_type == first.dense_buffer_type
                    && src.dense_buffer->getDecimalPrecision() == first.dense_buffer->getDecimalPrecision()
                    && src.dense_buffer->getDecimalScale() == first.dense_buffer->getDecimalScale()
                    && src.isDuration() == first.isDuration();
            }
            dense[c] = same;
        }
        // the columnar schema of a concatenated column with a schema: the schema that holds the cells of all its
        // columns, as dataFrameMergeColumnSchema() merges them for melt() and join() (qore#6144): the time unit
        // "us" if the columns have different time units (a column without a schema holds microseconds) and "UTC" if
        // they have different time zones, as an export writes the cells in the schema's time unit and time zone
        // (qore#6097), nullable if a column is, and no native type that does not describe them all; date and
        // timestamp schemas, which it does not merge, give the timestamp schema, as the key column of a join does,
        // and other date or duration schemas that it does not merge give the first one with no native type (an
        // export writes the cells in its time unit and time zone, so it holds them all); other schemas that it does
        // not merge give no schema, as the first one would not describe all the columns (returns false then)
        auto concatSchema = [](const ColumnData& first, const std::string& name,
                const std::vector<Snapshot>& snapshots, QoreColumnarTypeDescriptor& rv) -> bool {
            bool has_schema = first.has_columnar_schema;
            QoreColumnarTypeDescriptor schema = first.columnar_schema;
            schema.name.clear();
            bool merged = true;
            for (const Snapshot& snapshot : snapshots) {
                auto it = snapshot.col_index.find(name);
                if (it == snapshot.col_index.end()) {
                    continue;
                }
                const ColumnData& src = *snapshot.columns[it->second].data;
                if (&src != &first && !dataFrameMergeColumnSchema(has_schema, schema, first, src)) {
                    merged = false;
                    break;
                }
            }
            if (merged) {
                if (!has_schema) {
                    return false;
                }
                rv = schema;
                return true;
            }
            if (first.type != ColumnType::DATE) {
                return false;
            }
            // date and timestamp schemas: the first timestamp schema (or the first schema if no column has a
            // timestamp schema), with the unit and zone of all the columns
            const QoreColumnarTypeDescriptor* ts = nullptr;
            bool nullable = false;
            bool other_unit = false;
            bool other_zone = false;
            std::string unit0;
            std::string zone0;
            bool first_src = true;
            for (const Snapshot& snapshot : snapshots) {
                auto it = snapshot.col_index.find(name);
                if (it == snapshot.col_index.end()) {
                    continue;
                }
                const ColumnData& src = *snapshot.columns[it->second].data;
                std::string unit = src.has_columnar_schema && !src.columnar_schema.time_unit.empty()
                    ? src.columnar_schema.time_unit : std::string("us");
                std::string zone = src.has_columnar_schema ? src.columnar_schema.timezone : std::string();
                if (first_src) {
                    unit0 = unit;
                    zone0 = zone;
                    first_src = false;
                } else {
                    other_unit = other_unit || unit != unit0;
                    other_zone = other_zone || zone != zone0;
                }
                // a column without a schema leaves the nullability alone, as in dataFrameMergeColumnSchema()
                if (src.has_columnar_schema) {
                    nullable = nullable || src.columnar_schema.nullable;
                    if (!ts && src.columnar_schema.kind == QoreColumnarTypeKind::Timestamp) {
                        ts = &src.columnar_schema;
                    }
                }
            }
            rv = ts ? *ts : first.columnar_schema;
            rv.name.clear();
            rv.native_type.clear();
            rv.nullable = nullable;
            if (other_unit) {
                rv.time_unit = "us";
            }
            if (other_zone) {
                rv.timezone = "UTC";
            }
            return true;
        };

        // the columns concatenated as lists of values
        std::vector<size_t> list_cols;
        list_cols.reserve(num_cols);
        for (size_t c = 0; c < num_cols; ++c) {
            if (!dense[c]) {
                list_cols.push_back(c);
            }
        }

        // the value lists of the result columns, dereferenced on every exit
        struct ColumnValues {
            std::vector<QoreListNode*> lists;
            ExceptionSink* xsink;

            ~ColumnValues() {
                for (QoreListNode* list : lists) {
                    if (list) {
                        list->deref(xsink);
                    }
                }
            }
        } col_values{std::vector<QoreListNode*>(num_cols, nullptr), xsink};
        for (size_t c = 0; c < num_cols; ++c) {
            if (c && !(c % 100) && qore_check_cancel(xsink, "initializing DataFrame concat columns")) {
                return nullptr;
            }
            col_values.lists[c] = new QoreListNode(autoTypeInfo);
        }

        int64_t total_rows = 0;
        for (size_t d = 0; d < snapshots.size(); ++d) {
            if (d && !(d % 100) && qore_check_cancel(xsink, "vertically concatenating DataFrames")) {
                return nullptr;
            }
            const Snapshot& snapshot = snapshots[d];
            // the source column of each result column, or nullptr if the DataFrame does not have it
            std::vector<const ColumnData*> sources(num_cols, nullptr);
            for (size_t c = 0; c < num_cols; ++c) {
                if (c && !(c % 100) && qore_check_cancel(xsink, "vertically concatenating DataFrame columns")) {
                    return nullptr;
                }
                auto it = snapshot.col_index.find(first_columns[c].name);
                if (it != snapshot.col_index.end()) {
                    sources[c] = snapshot.columns[it->second].data.get();
                }
            }

            for (int64_t r = 0; r < snapshot.n_rows; ++r) {
                if (r && !(r % 100) && qore_check_cancel(xsink, "vertically concatenating DataFrame rows")) {
                    return nullptr;
                }
                for (size_t k = 0; k < list_cols.size(); ++k) {
                    if (k && !(k % 100) && qore_check_cancel(xsink, "vertically concatenating DataFrame columns")) {
                        return nullptr;
                    }
                    size_t c = list_cols[k];
                    if (sources[c]) {
                        QoreValue v = sources[c]->getValueAt(r, xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                        col_values.lists[c]->push(v, xsink);
                    } else {
                        col_values.lists[c]->push(QoreValue(), xsink);
                    }
                }
            }
            total_rows += snapshot.n_rows;
        }

        // Build result
        std::unique_ptr<QoreDataFrame> result(new QoreDataFrame());
        result->n_rows = total_rows;
        for (size_t c = 0; c < num_cols; ++c) {
            if (c && !(c % 100) && qore_check_cancel(xsink, "building vertically concatenated DataFrame")) {
                return nullptr;
            }
            Column col;
            col.name = first_columns[c].name;
            if (dense[c]) {
                const ColumnData& first = *first_columns[c].data;
                ReferenceHolder<QoreBufferNode> buffer(xsink);
                if (first.dense_buffer_type == QoreBufferElementType::String) {
                    // build the concatenated string buffer once from all rows instead of rebuilding storage per row
                    ReferenceHolder<QoreListNode> values(new QoreListNode(stringOrNothingTypeInfo), xsink);
                    size_t row_idx = 0;
                    for (size_t d = 0; d < snapshots.size(); ++d) {
                        auto it = snapshots[d].col_index.find(col.name);
                        if (it == snapshots[d].col_index.end()) {
                            // a DataFrame without the column gives null values
                            for (int64_t r = 0; r < snapshots[d].n_rows; ++r, ++row_idx) {
                                if (row_idx && !(row_idx % 100)
                                        && qore_check_cancel(xsink, "concatenating dense DataFrame rows")) {
                                    return nullptr;
                                }
                                values->push(QoreValue(), xsink);
                                if (*xsink) {
                                    return nullptr;
                                }
                            }
                        } else {
                            const QoreBufferNode& src = *snapshots[d].columns[it->second].data->dense_buffer;
                            size_t n = src.size();
                            for (size_t r = 0; r < n; ++r, ++row_idx) {
                                if (row_idx && !(row_idx % 100)
                                        && qore_check_cancel(xsink, "concatenating dense DataFrame rows")) {
                                    return nullptr;
                                }
                                QoreValue entry = src.getReferencedEntry(r, xsink);
                                if (*xsink) {
                                    entry.discard(xsink);
                                    return nullptr;
                                }
                                values->push(entry, xsink);
                                if (*xsink) {
                                    return nullptr;
                                }
                            }
                        }
                    }
                    buffer = new QoreBufferNode(QoreBufferElementType::String, true, *values, xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                } else {
                    buffer = new QoreBufferNode(first.dense_buffer_type, true, static_cast<size_t>(total_rows),
                        first.dense_buffer->getDecimalPrecision(), first.dense_buffer->getDecimalScale());
                    size_t offset = 0;
                    for (size_t d = 0; d < snapshots.size(); ++d) {
                        auto it = snapshots[d].col_index.find(col.name);
                        if (it == snapshots[d].col_index.end()) {
                            // a DataFrame without the column gives null values
                            for (int64_t r = 0; r < snapshots[d].n_rows; ++r) {
                                if (buffer->setEntry(offset + static_cast<size_t>(r), QoreValue(), xsink)) {
                                    return nullptr;
                                }
                            }
                        } else if (copyDenseBufferRows(*snapshots[d].columns[it->second].data->dense_buffer, **buffer,
                                offset, xsink)) {
                            return nullptr;
                        }
                        offset += static_cast<size_t>(snapshots[d].n_rows);
                    }
                }
                col.data = buildColumnDataFromDenseRows(first, *buffer, xsink);
                if (*xsink) {
                    return nullptr;
                }
                QoreColumnarTypeDescriptor schema;
                if (first.has_columnar_schema && concatSchema(first, col.name, snapshots, schema)) {
                    preserveColumnarSchema(*col.data, col.name, schema);
                }
            } else {
                // columns of different types make the column that the column hash constructor makes of their
                // values (qore#6100), not one of the first column's type, which would convert the other values to
                // it; a date column of absolute dates and one of time values (durations) make a column that holds
                // any value, as a date column would make dates of time values or time values of dates; date columns
                // of time values only keep the schema of the first one, which makes their cells time values
                const ColumnData& first = *first_columns[c].data;
                ColumnType type = first.type;
                bool same_types = true;
                bool keep_schema = false;
                bool duration = type == ColumnType::DATE && first.isDuration();
                for (size_t d = 1; d < snapshots.size(); ++d) {
                    auto it = snapshots[d].col_index.find(col.name);
                    if (it == snapshots[d].col_index.end()) {
                        continue;
                    }
                    const ColumnData& src = *snapshots[d].columns[it->second].data;
                    if (src.type != first.type) {
                        same_types = false;
                    } else if (type == ColumnType::DATE && src.isDuration() != duration) {
                        type = ColumnType::AUTO;
                    }
                }
                // int64 and decimal columns make a decimal column, which holds the ints exactly as numbers, or a
                // column that holds the exact values with no schema if the decimal would have more than 38 digits;
                // decimal columns of different schemas make one of the schema that holds them all (qore#6144)
                std::vector<const ColumnData*> cols;
                cols.push_back(&first);
                for (size_t d = 1; d < snapshots.size(); ++d) {
                    auto it = snapshots[d].col_index.find(col.name);
                    if (it != snapshots[d].col_index.end()) {
                        cols.push_back(snapshots[d].columns[it->second].data.get());
                    }
                }
                bool dec_has_schema = false;
                QoreColumnarTypeDescriptor dec_schema;
                bool int_decimal = !same_types && dataFrameIntDecimalSchema(cols, dec_has_schema, dec_schema);
                bool decimals = same_types && type == ColumnType::AUTO && dataFrameIsDecimalColumn(first);
                if (decimals) {
                    dec_has_schema = true;
                    dec_schema = first.columnar_schema;
                    dec_schema.name.clear();
                    for (size_t i = 1; i < cols.size(); ++i) {
                        if (!dataFrameIsDecimalColumn(*cols[i])
                                || !dataFrameMergeColumnSchema(dec_has_schema, dec_schema, first, *cols[i])) {
                            dec_has_schema = false;
                            break;
                        }
                    }
                }
                if (int_decimal) {
                    // the ints become numbers in a decimal column
                    QoreListNode* values = col_values.lists[c];
                    if (dec_has_schema) {
                        for (size_t i = 0; i < values->size(); ++i) {
                            if (i && !(i % 100) && qore_check_cancel(xsink, "concatenating DataFrame decimals")) {
                                return nullptr;
                            }
                            QoreValue v = values->retrieveEntry(i);
                            if (v.getType() == NT_INT) {
                                values->setEntry(i, new QoreNumberNode(v.getAsBigInt()), xsink);
                            }
                        }
                    }
                    col.data = buildColumnData(values, ColumnType::AUTO, xsink);
                    if (!*xsink && dec_has_schema) {
                        preserveColumnarSchema(*col.data, col.name, dec_schema);
                    }
                } else if (!same_types) {
                    col.data = buildColumnDataAuto(col_values.lists[c], xsink);
                } else if (decimals) {
                    col.data = buildColumnData(col_values.lists[c], type, xsink);
                    if (!*xsink && dec_has_schema) {
                        preserveColumnarSchema(*col.data, col.name, dec_schema);
                    }
                } else {
                    keep_schema = type == ColumnType::DATE && duration;
                    col.data = buildColumnData(col_values.lists[c], type, xsink);
                }
                if (*xsink) {
                    return nullptr;
                }
                QoreColumnarTypeDescriptor schema;
                if (keep_schema && concatSchema(first, col.name, snapshots, schema)) {
                    preserveColumnarSchema(*col.data, col.name, schema);
                }
            }
            result->col_index[col.name] = result->columns.size();
            result->columns.push_back(std::move(col));
        }
        return result.release();
    }

    auto* result = new QoreDataFrame();
    int64_t expected_rows = -1;

    for (size_t d = 0; d < dataframes->size(); ++d) {
        if (d && !(d % 100) && qore_check_cancel(xsink, "horizontally concatenating DataFrames")) {
            delete result;
            return nullptr;
        }

        // an element of a list of objects can be a weak reference to an object
        ValueHolder held(dataframes->retrieveEntry(d).resolveIndirectRef(), xsink);
        if (*xsink) {
            delete result;
            return nullptr;
        }
        QoreObject* df_obj = held->getType() == NT_OBJECT ? held->get<QoreObject>() : nullptr;
        if (!df_obj) {
            delete result;
            xsink->raiseException("DATAFRAME-ERROR",
                "concat list element %zu is not a DataFrame", d);
            return nullptr;
        }

        ReferenceHolder<QoreDataFrame> cur_df(static_cast<QoreDataFrame*>(
            df_obj->getReferencedPrivateData(CID_DATAFRAME, xsink)), xsink);
        if (*xsink) {
            delete result;
            return nullptr;
        }
        if (!cur_df) {
            delete result;
            xsink->raiseException("DATAFRAME-ERROR",
                "concat list element %zu is not a DataFrame", d);
            return nullptr;
        }

        std::lock_guard<std::mutex> lk(cur_df->mtx);
        if (expected_rows < 0) {
            expected_rows = cur_df->n_rows;
            result->n_rows = expected_rows;
        } else if (cur_df->n_rows != expected_rows) {
            delete result;
            xsink->raiseException("DATAFRAME-ERROR",
                "concat list element %zu has " QLLD " rows, expected " QLLD,
                d, (int64)cur_df->n_rows, (int64)expected_rows);
            return nullptr;
        }

        size_t local_col_count = 0;
        for (const Column& src_col : cur_df->columns) {
            if (local_col_count && !(local_col_count % 100)
                && qore_check_cancel(xsink, "horizontally concatenating DataFrame columns")) {
                delete result;
                return nullptr;
            }

            if (result->col_index.count(src_col.name)) {
                delete result;
                xsink->raiseException("DATAFRAME-COLUMN-ERROR",
                    "horizontal concat would create duplicate column '%s'; rename or select columns before "
                    "concatenating", src_col.name.c_str());
                return nullptr;
            }

            Column col;
            col.name = src_col.name;
            col.data = src_col.data;
            result->col_index[col.name] = result->columns.size();
            result->columns.push_back(std::move(col));
            ++local_col_count;
        }
    }

    if (expected_rows < 0) {
        result->n_rows = 0;
    }
    return result;
}

QoreDataFrame* QoreDataFrame::fillna(QoreValue value, ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "filling DataFrame nulls")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);

    auto* df = new QoreDataFrame();
    df->n_rows = n_rows;

    for (const auto& src_col : columns) {
        // If column has no nulls, share data (COW)
        if (src_col.data->countNull() == 0) {
            Column col;
            col.name = src_col.name;
            col.data = src_col.data;
            df->col_index[col.name] = df->columns.size();
            df->columns.push_back(std::move(col));
            continue;
        }

        // copy the column with nulls, without its preserved storage, which would keep the null values
        std::shared_ptr<ColumnData> new_data = src_col.data->copyForUpdate();
        // Clear null_mask and fill with the replacement value
        for (int64_t i = 0; i < n_rows; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "filling DataFrame nulls")) {
                delete df;
                return nullptr;
            }
            if (new_data->null_mask[i]) {
                new_data->null_mask[i] = 0;
                switch (new_data->type) {
                    case ColumnType::FLOAT64:
                        new_data->float_data(i) = value.getAsFloat();
                        break;
                    case ColumnType::INT64:
                        new_data->int_data[i] = value.getAsBigInt();
                        break;
                    case ColumnType::STRING:
                        if (dataFrameUtf8String(value, new_data->str_data[i], xsink)) {
                            delete df;
                            return nullptr;
                        }
                        break;
                    case ColumnType::BOOL:
                        new_data->bool_data[i] = value.getAsBool() ? 1 : 0;
                        break;
                    case ColumnType::DATE:
                        // as when a column is built: a value that is not a date, or a date that is not of the kind
                        // of the column (a duration in a column of absolute dates or the reverse), leaves the value
                        // null (qore#6107)
                        if (value.getType() == NT_DATE) {
                            // the kind is checked first, so that a date of the other kind leaves the value null
                            // even if it is outside the range of a date cell
                            const DateTimeNode* dt = value.get<const DateTimeNode>();
                            if (dt->isRelative() != new_data->isDuration()) {
                                new_data->null_mask[i] = 1;
                                new_data->date_data[i] = 0;
                            } else if (dataFrameDateMicros(dt, new_data->date_data[i], xsink)) {
                                delete df;
                                return nullptr;
                            }
                        } else {
                            new_data->null_mask[i] = 1;
                        }
                        break;
                    case ColumnType::AUTO:
                        new_data->setAutoValue(i, value, xsink);
                        break;
                    default:
                        break;
                }
            }
        }

        Column col;
        col.name = src_col.name;
        col.data = std::move(new_data);
        df->col_index[col.name] = df->columns.size();
        df->columns.push_back(std::move(col));
    }

    return df;
}

QoreDataFrame* QoreDataFrame::dropna(ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "dropping DataFrame null rows")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);

    std::vector<int64_t> keep_rows;
    for (int64_t i = 0; i < n_rows; ++i) {
        bool has_null = false;
        for (const auto& col : columns) {
            if (col.data->isNull(i)) {
                has_null = true;
                break;
            }
        }
        if (!has_null) {
            keep_rows.push_back(i);
        }
    }

    return selectRows(keep_rows, xsink);
}

QoreDataFrame* QoreDataFrame::valueCounts(const std::string& column, bool dropna,
        bool sort_desc, const std::string& count_name, ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "counting DataFrame column values")) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(mtx);

    int idx = getColIdx(column, xsink);
    if (idx < 0) {
        return nullptr;
    }

    const ColumnData& src = *columns[idx].data;
    const std::string out_count_name = count_name == column ? "value_count" : count_name;

    if (src.type == ColumnType::INT64) {
        struct IntCountEntry {
            int64_t value;
            bool is_null;
            int64_t count;
        };
        // the range of the values: when it is small compared to the number of rows, each value is counted in a
        // slot of its own in an array indexed by its offset from the minimum, without hashing or an allocation for
        // each distinct value
        const int64_t* cells = src.int_data.data();
        const uint8_t* nulls = src.null_mask.empty() ? nullptr : src.null_mask.data();
        const int64_t n_nulls = std::min(n_rows, static_cast<int64_t>(src.null_mask.size()));
        bool have_value = false;
        int64_t vmin = 0;
        int64_t vmax = 0;
        if (!forDataFrameRowBlocks(n_rows, xsink, "counting integer DataFrame values",
                [&](int64_t begin, int64_t end) {
                    for (int64_t row = begin; row < end; ++row) {
                        if (nulls && row < n_nulls && nulls[row]) {
                            continue;
                        }
                        const int64_t v = cells[row];
                        if (!have_value) {
                            vmin = vmax = v;
                            have_value = true;
                        } else if (v < vmin) {
                            vmin = v;
                        } else if (v > vmax) {
                            vmax = v;
                        }
                    }
                })) {
            return nullptr;
        }
        // the slots take at most 8 bytes for each row (and at least 64 KiB may always be used)
        const uint64_t range = have_value ? static_cast<uint64_t>(vmax) - static_cast<uint64_t>(vmin) : 0;
        const bool use_slots = have_value
            && range < std::max<uint64_t>(8192, static_cast<uint64_t>(n_rows));
        //! for each value in the range, the index of its entry plus one, or 0 for a value not seen yet
        std::vector<size_t> slots;
        qore_keyed_fold_int_map<int64_t, size_t> value_map;
        QORE_KEYED_HASH_SITE("dataframe-6", value_map);
        if (use_slots) {
            slots.resize(static_cast<size_t>(range) + 1, 0);
        } else {
            value_map.reserve(static_cast<size_t>(std::min<int64_t>(n_rows, 65536)));
        }
        std::vector<IntCountEntry> entries;
        int64_t null_entry = -1;
        for (int64_t row = 0; row < n_rows; ++row) {
            if (row && !(row % DATAFRAME_CANCEL_BLOCK_ROWS)
                    && qore_check_cancel(xsink, "counting integer DataFrame values")) {
                return nullptr;
            }
            if (use_slots && !(nulls && row < n_nulls && nulls[row])) {
                const int64_t value = cells[row];
                size_t& slot = slots[static_cast<uint64_t>(value) - static_cast<uint64_t>(vmin)];
                if (!slot) {
                    entries.push_back({value, false, 1});
                    slot = entries.size();
                } else {
                    ++entries[slot - 1].count;
                }
                continue;
            }
            if (src.isNull(row)) {
                if (dropna) {
                    continue;
                }
                if (null_entry < 0) {
                    null_entry = static_cast<int64_t>(entries.size());
                    entries.push_back({0, true, 1});
                } else {
                    ++entries[null_entry].count;
                }
                continue;
            }
            int64_t value = src.int_data[row];
            // one search for a value that is counted and for a new one
            auto [it, inserted] = value_map.try_emplace(value, entries.size());
            if (inserted) {
                entries.push_back({value, false, 1});
            } else {
                ++entries[it->second].count;
            }
        }

        std::vector<size_t> order(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "ordering integer DataFrame value counts")) {
                return nullptr;
            }
            order[i] = i;
        }
        if (sort_desc) {
            std::stable_sort(order.begin(), order.end(), [&entries](size_t a, size_t b) {
                return entries[a].count > entries[b].count;
            });
        }

        auto* df = new QoreDataFrame();
        df->n_rows = static_cast<int64_t>(entries.size());
        auto value_cd = std::make_shared<ColumnData>();
        value_cd->type = ColumnType::INT64;
        value_cd->n_rows = df->n_rows;
        value_cd->null_mask.resize(df->n_rows, 0);
        value_cd->int_data.resize(df->n_rows);
        auto count_cd = std::make_shared<ColumnData>();
        count_cd->type = ColumnType::INT64;
        count_cd->n_rows = df->n_rows;
        count_cd->null_mask.resize(df->n_rows, 0);
        count_cd->int_data.resize(df->n_rows);
        for (int64_t out = 0; out < df->n_rows; ++out) {
            if (out && !(out % 100) && qore_check_cancel(xsink, "building integer DataFrame value counts")) {
                delete df;
                return nullptr;
            }
            const IntCountEntry& entry = entries[order[out]];
            value_cd->null_mask[out] = entry.is_null ? 1 : 0;
            value_cd->int_data[out] = entry.value;
            count_cd->int_data[out] = entry.count;
        }
        Column value_col;
        value_col.name = column;
        value_col.data = std::move(value_cd);
        df->col_index[value_col.name] = df->columns.size();
        df->columns.push_back(std::move(value_col));
        Column count_col;
        count_col.name = out_count_name;
        count_col.data = std::move(count_cd);
        df->col_index[count_col.name] = df->columns.size();
        df->columns.push_back(std::move(count_col));
        return df;
    }

    if (src.type == ColumnType::STRING) {
        struct StringCountEntry {
            std::string value;
            bool is_null;
            int64_t count;
        };
        qore_keyed_string_map<size_t> value_map;
        QORE_KEYED_HASH_SITE("dataframe-7", value_map);
        value_map.reserve(static_cast<size_t>(std::min<int64_t>(n_rows, 65536)));
        std::vector<StringCountEntry> entries;
        int64_t null_entry = -1;
        for (int64_t row = 0; row < n_rows; ++row) {
            if (row && !(row % 100) && qore_check_cancel(xsink, "counting string DataFrame values")) {
                return nullptr;
            }
            if (src.isNull(row)) {
                if (dropna) {
                    continue;
                }
                if (null_entry < 0) {
                    null_entry = static_cast<int64_t>(entries.size());
                    entries.push_back({"", true, 1});
                } else {
                    ++entries[null_entry].count;
                }
                continue;
            }
            const std::string& value = src.str_data[row];
            // one search for a value that is counted and for a new one
            auto [it, inserted] = value_map.try_emplace(value, entries.size());
            if (inserted) {
                entries.push_back({value, false, 1});
            } else {
                ++entries[it->second].count;
            }
        }

        std::vector<size_t> order(entries.size());
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "ordering string DataFrame value counts")) {
                return nullptr;
            }
            order[i] = i;
        }
        if (sort_desc) {
            std::stable_sort(order.begin(), order.end(), [&entries](size_t a, size_t b) {
                return entries[a].count > entries[b].count;
            });
        }

        auto* df = new QoreDataFrame();
        df->n_rows = static_cast<int64_t>(entries.size());
        auto value_cd = std::make_shared<ColumnData>();
        value_cd->type = ColumnType::STRING;
        value_cd->n_rows = df->n_rows;
        value_cd->null_mask.resize(df->n_rows, 0);
        value_cd->str_data.resize(df->n_rows);
        auto count_cd = std::make_shared<ColumnData>();
        count_cd->type = ColumnType::INT64;
        count_cd->n_rows = df->n_rows;
        count_cd->null_mask.resize(df->n_rows, 0);
        count_cd->int_data.resize(df->n_rows);
        for (int64_t out = 0; out < df->n_rows; ++out) {
            if (out && !(out % 100) && qore_check_cancel(xsink, "building string DataFrame value counts")) {
                delete df;
                return nullptr;
            }
            const StringCountEntry& entry = entries[order[out]];
            value_cd->null_mask[out] = entry.is_null ? 1 : 0;
            value_cd->str_data[out] = entry.value;
            count_cd->int_data[out] = entry.count;
        }
        Column value_col;
        value_col.name = column;
        value_col.data = std::move(value_cd);
        df->col_index[value_col.name] = df->columns.size();
        df->columns.push_back(std::move(value_col));
        Column count_col;
        count_col.name = out_count_name;
        count_col.data = std::move(count_cd);
        df->col_index[count_col.name] = df->columns.size();
        df->columns.push_back(std::move(count_col));
        return df;
    }

    if (src.type == ColumnType::BOOL) {
        struct BoolCountEntry {
            bool value;
            bool is_null;
            int64_t count;
        };
        std::vector<BoolCountEntry> entries;
        int64_t false_entry = -1;
        int64_t true_entry = -1;
        int64_t null_entry = -1;
        for (int64_t row = 0; row < n_rows; ++row) {
            if (row && !(row % 100) && qore_check_cancel(xsink, "counting bool DataFrame values")) {
                return nullptr;
            }
            if (src.isNull(row)) {
                if (dropna) {
                    continue;
                }
                if (null_entry < 0) {
                    null_entry = static_cast<int64_t>(entries.size());
                    entries.push_back({false, true, 1});
                } else {
                    ++entries[null_entry].count;
                }
            } else if (src.bool_data[row]) {
                if (true_entry < 0) {
                    true_entry = static_cast<int64_t>(entries.size());
                    entries.push_back({true, false, 1});
                } else {
                    ++entries[true_entry].count;
                }
            } else {
                if (false_entry < 0) {
                    false_entry = static_cast<int64_t>(entries.size());
                    entries.push_back({false, false, 1});
                } else {
                    ++entries[false_entry].count;
                }
            }
        }

        if (sort_desc) {
            std::stable_sort(entries.begin(), entries.end(), [](const BoolCountEntry& a, const BoolCountEntry& b) {
                return a.count > b.count;
            });
        }

        auto* df = new QoreDataFrame();
        df->n_rows = static_cast<int64_t>(entries.size());
        auto value_cd = std::make_shared<ColumnData>();
        value_cd->type = ColumnType::BOOL;
        value_cd->n_rows = df->n_rows;
        value_cd->null_mask.resize(df->n_rows, 0);
        value_cd->bool_data.resize(df->n_rows);
        auto count_cd = std::make_shared<ColumnData>();
        count_cd->type = ColumnType::INT64;
        count_cd->n_rows = df->n_rows;
        count_cd->null_mask.resize(df->n_rows, 0);
        count_cd->int_data.resize(df->n_rows);
        for (int64_t out = 0; out < df->n_rows; ++out) {
            const BoolCountEntry& entry = entries[out];
            value_cd->null_mask[out] = entry.is_null ? 1 : 0;
            value_cd->bool_data[out] = entry.value ? 1 : 0;
            count_cd->int_data[out] = entry.count;
        }
        Column value_col;
        value_col.name = column;
        value_col.data = std::move(value_cd);
        df->col_index[value_col.name] = df->columns.size();
        df->columns.push_back(std::move(value_col));
        Column count_col;
        count_col.name = out_count_name;
        count_col.data = std::move(count_cd);
        df->col_index[count_col.name] = df->columns.size();
        df->columns.push_back(std::move(count_col));
        return df;
    }

    struct CountEntry {
        int64_t first_row;
        int64_t count;
    };
    qore_keyed_string_map<size_t> entry_map;
    QORE_KEYED_HASH_SITE("dataframe-8", entry_map);
    entry_map.reserve(static_cast<size_t>(std::min<int64_t>(n_rows, 65536)));
    std::vector<CountEntry> entries;

    for (int64_t row = 0; row < n_rows; ++row) {
        if (row && !(row % 100) && qore_check_cancel(xsink, "counting DataFrame column values")) {
            return nullptr;
        }
        if (dropna && src.isNull(row)) {
            continue;
        }

        std::string key = dataFrameValueKey(src, row);
        // one search for a value that is counted and for a new one
        auto [it, inserted] = entry_map.try_emplace(std::move(key), entries.size());
        if (inserted) {
            entries.push_back({row, 1});
        } else {
            ++entries[it->second].count;
        }
    }

    std::vector<size_t> order(entries.size());
    for (size_t i = 0; i < entries.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "ordering DataFrame value counts")) {
            return nullptr;
        }
        order[i] = i;
    }
    if (sort_desc) {
        std::stable_sort(order.begin(), order.end(), [&entries](size_t a, size_t b) {
            return entries[a].count > entries[b].count;
        });
    }

    auto* df = new QoreDataFrame();
    df->n_rows = static_cast<int64_t>(entries.size());

    auto value_cd = std::make_shared<ColumnData>();
    value_cd->type = src.type;
    value_cd->n_rows = df->n_rows;
    value_cd->null_mask.resize(df->n_rows, 0);
    switch (src.type) {
        case ColumnType::FLOAT64:
            value_cd->float_data.resize(df->n_rows);
            break;
        case ColumnType::INT64:
            value_cd->int_data.resize(df->n_rows);
            break;
        case ColumnType::STRING:
            value_cd->str_data.resize(df->n_rows);
            break;
        case ColumnType::BOOL:
            value_cd->bool_data.resize(df->n_rows);
            break;
        case ColumnType::DATE:
            value_cd->date_data.resize(df->n_rows);
            break;
        case ColumnType::AUTO:
            value_cd->auto_data.resize(df->n_rows);
            break;
        default:
            break;
    }

    auto count_cd = std::make_shared<ColumnData>();
    count_cd->type = ColumnType::INT64;
    count_cd->n_rows = df->n_rows;
    count_cd->null_mask.resize(df->n_rows, 0);
    count_cd->int_data.resize(df->n_rows);

    for (int64_t out = 0; out < df->n_rows; ++out) {
        if (out && !(out % 100) && qore_check_cancel(xsink, "building DataFrame value counts")) {
            delete df;
            return nullptr;
        }
        const CountEntry& entry = entries[order[out]];
        int64_t row = entry.first_row;
        value_cd->null_mask[out] = src.null_mask[row];
        if (!value_cd->null_mask[out]) {
            switch (src.type) {
                case ColumnType::FLOAT64:
                    value_cd->float_data(out) = src.float_data(row);
                    break;
                case ColumnType::INT64:
                    value_cd->int_data[out] = src.int_data[row];
                    break;
                case ColumnType::STRING:
                    value_cd->str_data[out] = src.str_data[row];
                    break;
                case ColumnType::BOOL:
                    value_cd->bool_data[out] = src.bool_data[row];
                    break;
                case ColumnType::DATE:
                    value_cd->date_data[out] = src.date_data[row];
                    break;
                case ColumnType::AUTO:
                    value_cd->setAutoValue(out, src.auto_data[row], xsink);
                    if (*xsink) {
                        delete df;
                        return nullptr;
                    }
                    break;
                default:
                    break;
            }
        }
        count_cd->int_data[out] = entry.count;
    }

    Column value_col;
    value_col.name = column;
    value_col.data = std::move(value_cd);
    df->col_index[value_col.name] = df->columns.size();
    df->columns.push_back(std::move(value_col));

    Column count_col;
    count_col.name = out_count_name;
    count_col.data = std::move(count_cd);
    df->col_index[count_col.name] = df->columns.size();
    df->columns.push_back(std::move(count_col));

    return df;
}

bool QoreDataFrame::hasMissingValue(const std::string& column, ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    int idx = getColIdx(column, xsink);
    return idx >= 0 && columns[idx].data->hasNull(xsink);
}

int64_t QoreDataFrame::nunique(const std::string& column, bool dropna,
        ExceptionSink* xsink) const {
    if (qore_check_cancel(xsink, "counting unique DataFrame values")) {
        return 0;
    }
    std::lock_guard<std::mutex> lk(mtx);

    int idx = getColIdx(column, xsink);
    if (idx < 0) {
        return 0;
    }

    const ColumnData& src = *columns[idx].data;
    if (src.type == ColumnType::INT64) {
        qore_keyed_fold_int_set<int64_t> seen;
        QORE_KEYED_HASH_SITE("dataframe-9", seen);
        seen.reserve(static_cast<size_t>(std::min<int64_t>(n_rows, 65536)));
        bool seen_null = false;
        for (int64_t row = 0; row < n_rows; ++row) {
            if (row && !(row % 100) && qore_check_cancel(xsink, "counting unique integer DataFrame values")) {
                return 0;
            }
            if (src.isNull(row)) {
                if (!dropna) {
                    seen_null = true;
                }
            } else {
                seen.insert(src.int_data[row]);
            }
        }
        return static_cast<int64_t>(seen.size()) + (seen_null ? 1 : 0);
    }
    if (src.type == ColumnType::STRING) {
        // the strings of the column outlive the set, so it keeps views of them and copies none
        qore_keyed_string_view_set seen;
        QORE_KEYED_HASH_SITE("dataframe-10", seen);
        seen.reserve(static_cast<size_t>(std::min<int64_t>(n_rows, 65536)));
        bool seen_null = false;
        for (int64_t row = 0; row < n_rows; ++row) {
            if (row && !(row % 100) && qore_check_cancel(xsink, "counting unique string DataFrame values")) {
                return 0;
            }
            if (src.isNull(row)) {
                if (!dropna) {
                    seen_null = true;
                }
            } else {
                seen.insert(std::string_view(src.str_data[row]));
            }
        }
        return static_cast<int64_t>(seen.size()) + (seen_null ? 1 : 0);
    }
    if (src.type == ColumnType::BOOL) {
        bool seen_false = false;
        bool seen_true = false;
        bool seen_null = false;
        for (int64_t row = 0; row < n_rows; ++row) {
            if (row && !(row % 100) && qore_check_cancel(xsink, "counting unique bool DataFrame values")) {
                return 0;
            }
            if (src.isNull(row)) {
                if (!dropna) {
                    seen_null = true;
                }
            } else if (src.bool_data[row]) {
                seen_true = true;
            } else {
                seen_false = true;
            }
        }
        return (seen_false ? 1 : 0) + (seen_true ? 1 : 0) + (seen_null ? 1 : 0);
    }

    qore_keyed_string_set seen;
    QORE_KEYED_HASH_SITE("dataframe-11", seen);
    seen.reserve(static_cast<size_t>(std::min<int64_t>(n_rows, 65536)));
    for (int64_t row = 0; row < n_rows; ++row) {
        if (row && !(row % 100) && qore_check_cancel(xsink, "counting unique DataFrame values")) {
            return 0;
        }
        if (dropna && src.isNull(row)) {
            continue;
        }
        seen.insert(dataFrameValueKey(src, row));
    }
    return static_cast<int64_t>(seen.size());
}

// --- Mutation ---

void QoreDataFrame::addColumn(QoreObject& self, const std::string& name, const QoreListNode* data,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lk(mtx);

    if (col_index.count(name)) {
        xsink->raiseException("DATAFRAME-COLUMN-ERROR",
            "column '%s' already exists", name.c_str());
        return;
    }

    int64_t col_rows = data ? (int64_t)data->size() : 0;
    if (n_rows > 0 && col_rows != n_rows) {
        xsink->raiseException("DATAFRAME-COLUMN-ERROR",
            "column '%s' has " QLLD " rows, expected " QLLD,
            name.c_str(), (int64)col_rows, (int64)n_rows);
        return;
    }

    Column col;
    col.name = name;
    col.data = buildColumnDataAuto(data, xsink);
    if (*xsink) {
        return;
    }

    if (n_rows == 0) {
        n_rows = col_rows;
    }

    col_index[name] = columns.size();
    {
        std::lock_guard<std::mutex> slk(scan_mtx);
        // a new column, so no other holder reports its values
        bool scan = attached && col.data->needsScan() && col.data->claimScan();
        assert(!attached || !col.data->needsScan() || scan);
        columns.push_back(std::move(col));
        if (scan) {
            // the object's count follows the DataFrame's under its lock (see AbstractScannablePrivateData)
            if (!scan_columns++) {
                self.addPrivateDataScan(CID_DATAFRAME);
            }
            // no scan follows the new edges
            for (const QoreValue& v : columns.back().data->auto_data) {
                if (AbstractScannablePrivateData::needsScan(v)) {
                    self.privateDataValueStored(v);
                }
            }
        }
    }
}

void QoreDataFrame::dropColumn(QoreObject& self, const std::string& name, ExceptionSink* xsink) {
    // the column is released after the locks: releasing a value can run a destructor that uses this DataFrame
    std::shared_ptr<ColumnData> dropped;
    {
        std::lock_guard<std::mutex> lk(mtx);

        int idx = getColIdx(name, xsink);
        if (idx < 0) {
            return;
        }

        {
            std::lock_guard<std::mutex> slk(scan_mtx);
            dropped = std::move(columns[idx].data);
            columns.erase(columns.begin() + idx);
            if (attached && dropped->needsScan()) {
                // the values are given up; the object's recursive set counted their references as internal
                self.privateDataValuesRemoved();
                dropped->releaseScan();
                assert(scan_columns > 0);
                if (!--scan_columns) {
                    self.removePrivateDataScan(CID_DATAFRAME);
                }
            }
        }
        rebuildIndex();
        if (owner_obj && dropped && dropped->hasDenseBuffer()) {
            bool still_held = false;
            for (const auto& col : columns) {
                if (col.data && col.data->hasDenseBuffer() && col.data->dense_buffer == dropped->dense_buffer) {
                    still_held = true;
                    break;
                }
            }
            if (!still_held) {
                // Run owner unregister/re-register under mtx (after scan_mtx is released) so a concurrent
                // dropColumn() or destructor() cannot interleave and leave a stale owner registration (S3).
                // BufferTrackState::mutex is a leaf lock, owner_obj holds our own tRef() until destructor(),
                // and doing this directly under mtx eliminates the ref()-before-push_back snapshot vector (L3).
                dropped->dense_buffer->unregisterSharedOwner(owner_obj);
                try {
                    for (const auto& col : columns) {
                        if (col.data && col.data->hasDenseBuffer()) {
                            col.data->dense_buffer->registerSharedOwner(owner_obj);
                        }
                    }
                } catch (const std::bad_alloc&) {
                    xsink->raiseException("OUT-OF-MEMORY",
                        "failed to update shared storage owner registration after dropping column '%s'",
                        name.c_str());
                }
            }
        }
    }
}

void QoreDataFrame::renameColumn(const std::string& old_name,
        const std::string& new_name, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lk(mtx);

    int idx = getColIdx(old_name, xsink);
    if (idx < 0) {
        return;
    }

    if (col_index.count(new_name)) {
        xsink->raiseException("DATAFRAME-COLUMN-ERROR",
            "column '%s' already exists", new_name.c_str());
        return;
    }

    columns[idx].name = new_name;
    rebuildIndex();
}

void QoreDataFrame::rebuildIndex() {
    col_index.clear();
    for (size_t i = 0; i < columns.size(); ++i) {
        col_index[columns[i].name] = i;
    }
}

} // namespace QoreDataFrameNS
