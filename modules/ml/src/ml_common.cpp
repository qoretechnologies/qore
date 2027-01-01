/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ml_common.cpp

    Qore ml module - shared Eigen conversion utilities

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

#include "ml_common.h"
#include "QoreMLModel.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include <limits>
#include <new>

//! Sizes a matrix for the given number of rows and columns of input data
/** The rows of the data can be the same list or hash, or hashes without most of the fields, so the size of the matrix
    is not bounded by the memory that the data holds.

    @return 0 if OK, -1 if an \c ML-DATA-ERROR or a \c SANDBOX-MEMORY-LIMIT exception was raised
*/
int mlAllocMatrix(MatrixXd& matrix, size_t n_rows, size_t n_cols, ExceptionSink* xsink) {
    // the matrix, and the two copies that a model makes of it at most
    if (mlCheckMemory(mlMatrixBytes(n_rows, n_cols, 3), "the matrix of the data", xsink)) {
        return -1;
    }
    try {
        matrix.resize(static_cast<Eigen::Index>(n_rows), static_cast<Eigen::Index>(n_cols));
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-DATA-ERROR", "not enough memory for a matrix of %zu rows of %zu columns", n_rows,
            n_cols);
        return -1;
    }
    return 0;
}

QoreListNode* mlMatrixToList(const MatrixXd& matrix, const char* what, ExceptionSink* xsink) {
    if (mlCheckMemory(mlBytes(mlBytes(matrix.rows(), matrix.cols()), sizeof(QoreValue)), what, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (Eigen::Index i = 0; i < matrix.rows(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, what)) {
            return nullptr;
        }
        ReferenceHolder<QoreListNode> row(new QoreListNode(autoTypeInfo), xsink);
        for (Eigen::Index j = 0; j < matrix.cols(); ++j) {
            if (row->push(matrix(i, j), xsink)) {
                return nullptr;
            }
        }
        if (rv->push(row.release(), xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

#ifdef DEBUG
#include <atomic>
#include <condition_variable>
#endif

int mlCheckFieldKeys(const std::vector<std::string>& field_names, ExceptionSink* xsink) {
    for (size_t i = 0; i < field_names.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking field names")) {
            return -1;
        }
        if (QoreHashNode::checkKey(field_names[i].data(), field_names[i].size(), xsink)) {
            return -1;
        }
    }
    return 0;
}

MatrixXd qoreListOfHashesToMatrix(const QoreListNode* data,
    std::vector<std::string>& field_names, ExceptionSink* xsink) {

    if (!data || data->empty()) {
        xsink->raiseException("ML-DATA-ERROR", "empty data list provided");
        return MatrixXd();
    }

    // Get field names from the first hash
    QoreValue first = data->retrieveEntry(0);
    if (first.getType() != NT_HASH) {
        xsink->raiseException("ML-DATA-ERROR", "data list must contain hash elements; got type '%s'",
            first.getTypeName());
        return MatrixXd();
    }
    const QoreHashNode* first_hash = first.get<const QoreHashNode>();

    // Collect numeric field names
    ConstHashIterator hi(first_hash);
    while (hi.next()) {
        QoreValue val = hi.get();
        qore_type_t vt = val.getType();
        if (vt == NT_INT || vt == NT_FLOAT || vt == NT_NUMBER) {
            field_names.push_back(hi.getKey());
        }
    }

    if (field_names.empty()) {
        xsink->raiseException("ML-DATA-ERROR", "no numeric fields found in data");
        return MatrixXd();
    }

    size_t n_rows = data->size();
    size_t n_cols = field_names.size();
    MatrixXd matrix;
    if (mlAllocMatrix(matrix, n_rows, n_cols, xsink)) {
        return MatrixXd();
    }

    for (size_t i = 0; i < n_rows; ++i) {
        QoreValue row_val = data->retrieveEntry(i);
        if (row_val.getType() != NT_HASH) {
            xsink->raiseException("ML-DATA-ERROR", "data element %zu is not a hash", i);
            return MatrixXd();
        }
        const QoreHashNode* row = row_val.get<const QoreHashNode>();
        for (size_t j = 0; j < n_cols; ++j) {
            QoreValue v = row->getKeyValue(field_names[j].c_str());
            matrix(i, j) = v.getAsFloat();
        }
    }

    return matrix;
}

MatrixXd qoreListOfListsToMatrix(const QoreListNode* data, ExceptionSink* xsink) {
    if (!data || data->empty()) {
        xsink->raiseException("ML-DATA-ERROR", "empty matrix provided");
        return MatrixXd();
    }

    // Get dimensions from first row
    QoreValue first = data->retrieveEntry(0);
    if (first.getType() != NT_LIST) {
        xsink->raiseException("ML-DATA-ERROR", "matrix must contain list elements; got type '%s'",
            first.getTypeName());
        return MatrixXd();
    }
    const QoreListNode* first_row = first.get<const QoreListNode>();
    size_t n_cols = first_row->size();

    if (n_cols == 0) {
        xsink->raiseException("ML-DATA-ERROR", "matrix rows must not be empty");
        return MatrixXd();
    }

    size_t n_rows = data->size();
    MatrixXd matrix;
    if (mlAllocMatrix(matrix, n_rows, n_cols, xsink)) {
        return MatrixXd();
    }

    for (size_t i = 0; i < n_rows; ++i) {
        QoreValue row_val = data->retrieveEntry(i);
        if (row_val.getType() != NT_LIST) {
            xsink->raiseException("ML-DATA-ERROR", "matrix element %zu is not a list", i);
            return MatrixXd();
        }
        const QoreListNode* row = row_val.get<const QoreListNode>();
        if (row->size() != n_cols) {
            xsink->raiseException("ML-DATA-ERROR",
                "matrix row %zu has %zu columns, expected %zu", i, row->size(), n_cols);
            return MatrixXd();
        }
        for (size_t j = 0; j < n_cols; ++j) {
            QoreValue v = row->retrieveEntry(j);
            if (v.isNullOrNothing()) {
                matrix(i, j) = std::numeric_limits<double>::quiet_NaN();
            } else {
                matrix(i, j) = v.getAsFloat();
            }
        }
    }

    return matrix;
}

VectorXd qoreListToVector(const QoreListNode* data, ExceptionSink* xsink) {
    if (!data || data->empty()) {
        xsink->raiseException("ML-DATA-ERROR", "empty list provided");
        return VectorXd();
    }

    size_t n = data->size();
    VectorXd vec(n);
    for (size_t i = 0; i < n; ++i) {
        vec(i) = data->retrieveEntry(i).getAsFloat();
    }
    return vec;
}

QoreListNode* eigenVectorToQoreList(const VectorXd& vec) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), nullptr);
    for (Eigen::Index i = 0; i < vec.size(); ++i) {
        rv->push(vec(i), nullptr);
    }
    return rv.release();
}

QoreListNode* eigenMatrixColumnsToFloatBuffers(const MatrixXd& matrix, ExceptionSink* xsink,
        const char* context) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (Eigen::Index c = 0; c < matrix.cols(); ++c) {
        if (c && !(c % 100) && qore_check_cancel(xsink, context)) {
            return nullptr;
        }
        ReferenceHolder<QoreBufferNode> buffer(
            new QoreBufferNode(QoreBufferElementType::Float64, false, static_cast<size_t>(matrix.rows())), xsink);
        double* values = static_cast<double*>(buffer->getRawData());
        for (Eigen::Index r = 0; r < matrix.rows(); ++r) {
            if (r && !(r % 100) && qore_check_cancel(xsink, context)) {
                return nullptr;
            }
            values[r] = matrix(r, c);
        }
        rv->push(buffer.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreBufferNode* qoreFloat64BufferFilled(size_t length, double value, ExceptionSink* xsink,
        const char* context) {
    ReferenceHolder<QoreBufferNode> buffer(
        new QoreBufferNode(QoreBufferElementType::Float64, false, length), xsink);
    double* values = static_cast<double*>(buffer->getRawData());
    for (size_t i = 0; i < length; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, context)) {
            return nullptr;
        }
        values[i] = value;
    }
    return buffer.release();
}

QoreHashNode* eigenRowToQoreHash(const MatrixXd& matrix, Eigen::Index row,
    const std::vector<std::string>& field_names, ExceptionSink* xsink) {
    if (mlCheckFieldKeys(field_names, xsink)) {
        return nullptr;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t j = 0; j < field_names.size(); ++j) {
        rv->setKeyValue(field_names[j].c_str(), matrix(row, j), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

RowVectorXd qoreHashToRowVector(const QoreHashNode* hash,
    const std::vector<std::string>& field_names, ExceptionSink* xsink) {
    RowVectorXd row(field_names.size());
    for (size_t j = 0; j < field_names.size(); ++j) {
        QoreValue v = mlRecordField(hash, field_names[j]);
        if (v.isNullOrNothing()) {
            row(j) = std::numeric_limits<double>::quiet_NaN();
        } else {
            row(j) = v.getAsFloat();
        }
    }
    return row;
}

RowVectorXd qoreListToRowVector(const QoreListNode* list, ExceptionSink* xsink) {
    if (!list || list->empty()) {
        xsink->raiseException("ML-DATA-ERROR", "empty row provided");
        return RowVectorXd();
    }
    size_t n = list->size();
    RowVectorXd row(n);
    for (size_t i = 0; i < n; ++i) {
        row(i) = list->retrieveEntry(i).getAsFloat();
    }
    return row;
}

int QoreMLModel::getRecordRow(const StateLock& lk, const QoreHashNode* record, RowVectorXd& row, const char* err,
        const char* desc, ExceptionSink* xsink, std::vector<std::string>* names) const {
    assert(&lk.model == this);
    std::vector<std::string> field_names = getFieldNamesLocked();
    if (field_names.empty()) {
        xsink->raiseException(err, "%s", desc);
        return -1;
    }
    // a result keyed by the field names cannot have a field name with a NUL character
    if (names && mlCheckFieldKeys(field_names, xsink)) {
        return -1;
    }
    RowVectorXd new_row = qoreHashToRowVector(record, field_names, xsink);
    if (*xsink) {
        return -1;
    }
    ML_DBG_HOLD_POINT("record-mapped");
    row.swap(new_row);
    if (names) {
        names->swap(field_names);
    }
    return 0;
}

int QoreMLModel::getRecordMatrix(const StateLock& lk, const QoreListNode* data, MatrixXd& X, VectorXd& y,
        const char* err, const char* desc, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    std::vector<std::string> field_names = getFieldNamesLocked();
    std::string target_name = getTargetFieldLocked();
    if (field_names.empty() || target_name.empty()) {
        xsink->raiseException(err, "%s", desc);
        return -1;
    }
    if (!data || data->empty()) {
        xsink->raiseException("ML-DATA-ERROR", "empty data list provided");
        return -1;
    }

    size_t n_rows = data->size();
    size_t n_cols = field_names.size();
    MatrixXd new_X;
    if (mlAllocMatrix(new_X, n_rows, n_cols, xsink)) {
        return -1;
    }
    VectorXd new_y(n_rows);
    for (size_t i = 0; i < n_rows; ++i) {
        QoreValue row_val = data->retrieveEntry(i);
        if (row_val.getType() != NT_HASH) {
            xsink->raiseException("ML-DATA-ERROR", "data element %zu is not a hash", i);
            return -1;
        }
        const QoreHashNode* row = row_val.get<const QoreHashNode>();
        for (size_t j = 0; j < n_cols; ++j) {
            new_X(i, j) = mlRecordField(row, field_names[j]).getAsFloat();
        }
        new_y(i) = mlRecordField(row, target_name).getAsFloat();
    }
    ML_DBG_HOLD_POINT("record-mapped");
    X.swap(new_X);
    y.swap(new_y);
    return 0;
}

#ifdef DEBUG
namespace {
//! the hold point of the tests of the state locks (qore#7893)
struct MLDbgHold {
    std::mutex m;
    std::condition_variable cond;
    //! true while a point is armed and not reached, read without the lock by the points that are not armed
    std::atomic<bool> armed{false};
    //! the armed point
    std::string point;
    //! a thread was held at the point
    bool held = false;
    //! the held thread may continue, or the hold was released before the point was reached
    bool released = false;
    //! a thread waited for the lock of a model or of a validator while a thread was held
    bool contended = false;
};

QoreNeverDestroyed<MLDbgHold> ml_dbg_hold_storage;
MLDbgHold& ml_dbg_hold = ml_dbg_hold_storage.value;
}

void mlDbgHoldPoint(const char* point) {
    if (!ml_dbg_hold.armed.load()) {
        return;
    }
    std::unique_lock<std::mutex> lk(ml_dbg_hold.m);
    if (!ml_dbg_hold.armed.load() || ml_dbg_hold.point != point) {
        return;
    }
    ml_dbg_hold.armed.store(false);
    ml_dbg_hold.held = true;
    ml_dbg_hold.cond.notify_all();
    ml_dbg_hold.cond.wait(lk, [] { return ml_dbg_hold.released; });
}

void mlDbgNoteLockWait() {
    std::lock_guard<std::mutex> lk(ml_dbg_hold.m);
    if (ml_dbg_hold.held && !ml_dbg_hold.released) {
        ml_dbg_hold.contended = true;
        ml_dbg_hold.released = true;
        ml_dbg_hold.cond.notify_all();
    }
}

void mlDbgHoldArm(const std::string& point) {
    std::lock_guard<std::mutex> lk(ml_dbg_hold.m);
    ml_dbg_hold.point = point;
    ml_dbg_hold.held = false;
    ml_dbg_hold.released = false;
    ml_dbg_hold.contended = false;
    ml_dbg_hold.armed.store(true);
}

bool mlDbgHoldWait() {
    std::unique_lock<std::mutex> lk(ml_dbg_hold.m);
    ml_dbg_hold.cond.wait(lk, [] { return ml_dbg_hold.held || ml_dbg_hold.released; });
    return ml_dbg_hold.held;
}

QoreHashNode* mlDbgHoldRelease() {
    bool held, contended;
    {
        std::lock_guard<std::mutex> lk(ml_dbg_hold.m);
        ml_dbg_hold.armed.store(false);
        ml_dbg_hold.released = true;
        ml_dbg_hold.cond.notify_all();
        held = ml_dbg_hold.held;
        contended = ml_dbg_hold.contended;
    }
    QoreHashNode* h = new QoreHashNode(autoTypeInfo);
    h->setKeyValue("held", held, nullptr);
    h->setKeyValue("contended", contended, nullptr);
    return h;
}
#endif
