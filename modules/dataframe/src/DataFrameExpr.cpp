/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    DataFrameExpr.cpp

    DataFrame expression helper implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_DataFrameExpr.h"

#include <utility>

namespace QoreDataFrameNS {

QoreDataFrameRowMask::QoreDataFrameRowMask(std::vector<uint8_t> mask) : mask(std::move(mask)) {
}

QoreDataFrameRowMask* QoreDataFrameRowMask::fromList(const QoreListNode* values, ExceptionSink* xsink) {
    std::vector<uint8_t> mask;
    mask.reserve(values->size());
    for (size_t i = 0; i < values->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "building DataFrame row mask from a list")) {
            return nullptr;
        }
        mask.push_back(values->retrieveEntry(i).getAsBool() ? 1 : 0);
    }
    return new QoreDataFrameRowMask(std::move(mask));
}

static bool validateMaskSizes(size_t lhs_size, size_t rhs_size, const char* operation, ExceptionSink* xsink) {
    if (lhs_size == rhs_size) {
        return true;
    }
    xsink->raiseException("DATAFRAME-ROWMASK-ERROR",
        "cannot %s DataFrame row masks with different lengths (left mask has %zu rows; right mask has %zu rows)",
        operation, lhs_size, rhs_size);
    return false;
}

int64_t QoreDataFrameRowMask::size() const {
    return static_cast<int64_t>(mask.size());
}

int64_t QoreDataFrameRowMask::count(ExceptionSink* xsink) const {
    int64_t count = 0;
    for (size_t i = 0; i < mask.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "counting DataFrame row mask entries")) {
            return 0;
        }
        if (mask[i]) {
            ++count;
        }
    }
    return count;
}

QoreListNode* QoreDataFrameRowMask::toList(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> list(new QoreListNode(boolTypeInfo), xsink);
    for (size_t i = 0; i < mask.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "converting DataFrame row mask to a list")) {
            return nullptr;
        }
        list->push(static_cast<bool>(mask[i]), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return list.release();
}

QoreDataFrameRowMask* QoreDataFrameRowMask::intersect(const QoreDataFrameRowMask& other,
        ExceptionSink* xsink) const {
    if (!validateMaskSizes(mask.size(), other.mask.size(), "intersect", xsink)) {
        return nullptr;
    }

    std::vector<uint8_t> result(mask.size());
    const uint8_t* b = other.mask.data();
    const uint8_t* a = mask.data();
    uint8_t* r = result.data();
    if (!forDataFrameRowBlocks(static_cast<int64_t>(mask.size()), xsink, "intersecting DataFrame row masks",
            [&](int64_t begin, int64_t end) {
                for (int64_t i = begin; i < end; ++i) {
                    r[i] = a[i] && b[i];
                }
            })) {
        return nullptr;
    }
    return new QoreDataFrameRowMask(std::move(result));
}

QoreDataFrameRowMask* QoreDataFrameRowMask::unionWith(const QoreDataFrameRowMask& other,
        ExceptionSink* xsink) const {
    if (!validateMaskSizes(mask.size(), other.mask.size(), "build the union of", xsink)) {
        return nullptr;
    }

    std::vector<uint8_t> result(mask.size());
    const uint8_t* b = other.mask.data();
    const uint8_t* a = mask.data();
    uint8_t* r = result.data();
    if (!forDataFrameRowBlocks(static_cast<int64_t>(mask.size()), xsink, "combining DataFrame row masks",
            [&](int64_t begin, int64_t end) {
                for (int64_t i = begin; i < end; ++i) {
                    r[i] = a[i] || b[i];
                }
            })) {
        return nullptr;
    }
    return new QoreDataFrameRowMask(std::move(result));
}

QoreDataFrameRowMask* QoreDataFrameRowMask::symmetricDifference(const QoreDataFrameRowMask& other,
        ExceptionSink* xsink) const {
    if (!validateMaskSizes(mask.size(), other.mask.size(), "compute the symmetric difference of", xsink)) {
        return nullptr;
    }

    std::vector<uint8_t> result(mask.size());
    const uint8_t* b = other.mask.data();
    const uint8_t* a = mask.data();
    uint8_t* r = result.data();
    if (!forDataFrameRowBlocks(static_cast<int64_t>(mask.size()), xsink, "combining DataFrame row masks",
            [&](int64_t begin, int64_t end) {
                for (int64_t i = begin; i < end; ++i) {
                    r[i] = static_cast<bool>(a[i]) != static_cast<bool>(b[i]);
                }
            })) {
        return nullptr;
    }
    return new QoreDataFrameRowMask(std::move(result));
}

QoreDataFrameRowMask* QoreDataFrameRowMask::invert(ExceptionSink* xsink) const {
    std::vector<uint8_t> result(mask.size());
    const uint8_t* a = mask.data();
    uint8_t* r = result.data();
    if (!forDataFrameRowBlocks(static_cast<int64_t>(mask.size()), xsink, "inverting DataFrame row mask",
            [&](int64_t begin, int64_t end) {
                for (int64_t i = begin; i < end; ++i) {
                    r[i] = !a[i];
                }
            })) {
        return nullptr;
    }
    return new QoreDataFrameRowMask(std::move(result));
}

QoreDataFrameColumnRef::QoreDataFrameColumnRef(std::string column) : column(std::move(column)) {
}

QoreDataFrameRowMask* QoreDataFrameColumnRef::compare(const QoreDataFrame& df, const std::string& op,
        QoreValue value, ExceptionSink* xsink) const {
    std::vector<uint8_t> mask = df.compareColumnMask(column, op, value, xsink);
    if (*xsink) {
        return nullptr;
    }
    return new QoreDataFrameRowMask(std::move(mask));
}

QoreListNode* QoreDataFrameColumnRef::values(const QoreDataFrame& df, ExceptionSink* xsink) const {
    return df.getColumn(column, xsink);
}

QoreDataFrame* getColumnRefDataFrame(const QoreObject& colref, ExceptionSink* xsink) {
    ValueHolder df_obj(colref.getReferencedMemberNoMethod("df", QC_COLUMNREF, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    // set when the ColumnRef is created (DataFrame::column()), and the member's type is DataFrame
    assert(df_obj->getType() == NT_OBJECT);
    if (df_obj->getType() != NT_OBJECT) {
        xsink->raiseException("DATAFRAME-ERROR", "the ColumnRef has no DataFrame");
        return nullptr;
    }
    return static_cast<QoreDataFrame*>(
        df_obj->get<const QoreObject>()->getReferencedPrivateData(CID_DATAFRAME, xsink));
}

} // namespace QoreDataFrameNS
