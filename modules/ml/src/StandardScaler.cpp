/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    StandardScaler.cpp

    Qore ml module - StandardScaler implementation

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

#include "QC_StandardScaler.h"
#include "ml_serialization.h"

#include <new>

extern const TypedHashDecl* hashdeclStandardScalerInfo;

//! computes the mean and the standard deviation of each column of @p data
static void ssComputeParams(const MatrixXd& data, VectorXd& mean_vec, VectorXd& std_vec) {
    Eigen::Index n_features = data.cols();
    mean_vec = data.colwise().mean();
    std_vec.resize(n_features);
    for (Eigen::Index j = 0; j < n_features; ++j) {
        double variance = (data.col(j).array() - mean_vec(j)).square().mean();
        double std_val = std::sqrt(variance);
        // Avoid division by zero: if std is near zero, set to 1.0
        std_vec(j) = (std_val > 1e-10) ? std_val : 1.0;
    }
}

void QoreStandardScaler::fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    MLStateLock lk(mtx);

    if (data.rows() == 0 || data.cols() == 0) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }

    // the new fit is built aside and replaces the previous one only when it is complete
    VectorXd new_mean, new_std;
    std::vector<std::string> new_names;
    try {
        ssComputeParams(data, new_mean, new_std);
        if (names) {
            new_names = *names;
        }
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR", "not enough memory to fit " QLLD " features",
            (int64)data.cols());
        return;
    }

    n_features = static_cast<int>(data.cols());
    mean_vec.swap(new_mean);
    std_vec.swap(new_std);
    if (names) {
        field_names.swap(new_names);
    }
    fitted = true;
}

RowVectorXd QoreStandardScaler::transformRow(const RowVectorXd& row, ExceptionSink* xsink) const {
    if (row.size() != n_features) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(row.size()), n_features);
        return RowVectorXd();
    }

    RowVectorXd result = row;
    if (with_mean) {
        result = result.array() - mean_vec.transpose().array();
    }
    if (with_std) {
        result = result.array() / std_vec.transpose().array();
    }
    return result;
}

RowVectorXd QoreStandardScaler::inverseTransformRow(const RowVectorXd& row, ExceptionSink* xsink) const {
    if (row.size() != n_features) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(row.size()), n_features);
        return RowVectorXd();
    }

    RowVectorXd result = row;
    if (with_std) {
        result = result.array() * std_vec.transpose().array();
    }
    if (with_mean) {
        result = result.array() + mean_vec.transpose().array();
    }
    return result;
}

MatrixXd QoreStandardScaler::transform(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return transformLocked(lk, data, xsink);
}

MatrixXd QoreStandardScaler::transformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return MatrixXd();
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(data.cols()), n_features);
        return MatrixXd();
    }

    MatrixXd result = data;
    if (with_mean) {
        result = result.rowwise() - mean_vec.transpose();
    }
    if (with_std) {
        result = result.array().rowwise() / std_vec.transpose().array();
    }
    return result;
}

MatrixXd QoreStandardScaler::inverseTransform(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return inverseTransformLocked(lk, data, xsink);
}

MatrixXd QoreStandardScaler::inverseTransformLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return MatrixXd();
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(data.cols()), n_features);
        return MatrixXd();
    }

    MatrixXd result = data;
    if (with_std) {
        result = result.array().rowwise() * std_vec.transpose().array();
    }
    if (with_mean) {
        result = result.rowwise() + mean_vec.transpose();
    }
    return result;
}

MatrixXd QoreStandardScaler::fitTransform(const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names) {
    StateLock lk(*this);
    return fitTransformLocked(lk, data, xsink, names);
}

MatrixXd QoreStandardScaler::fitTransformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names) {
    assert(&lk.model == this);

    if (data.rows() == 0 || data.cols() == 0) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return MatrixXd();
    }

    // the fit and the transform succeed together, or the previous fit is kept
    VectorXd new_mean, new_std;
    std::vector<std::string> new_names;
    MatrixXd result;
    try {
        ssComputeParams(data, new_mean, new_std);
        if (names) {
            new_names = *names;
        }
        result = data;
        if (with_mean) {
            result = result.rowwise() - new_mean.transpose();
        }
        if (with_std) {
            result = result.array().rowwise() / new_std.transpose().array();
        }
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR", "not enough memory to fit and transform " QLLD
            " rows of " QLLD " features", (int64)data.rows(), (int64)data.cols());
        return MatrixXd();
    }

    n_features = static_cast<int>(data.cols());
    mean_vec.swap(new_mean);
    std_vec.swap(new_std);
    if (names) {
        field_names.swap(new_names);
    }
    fitted = true;
    return result;
}

QoreHashNode* QoreStandardScaler::getInfo(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> mean_list(new QoreListNode(floatTypeInfo), xsink);
    ReferenceHolder<QoreListNode> std_list(new QoreListNode(floatTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        mean_list->push(mean_vec(j), xsink);
        std_list->push(std_vec(j), xsink);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclStandardScalerInfo, xsink), xsink);
    rv->setKeyValue("mean", mean_list.release(), xsink);
    rv->setKeyValue("std", std_list.release(), xsink);
    rv->setKeyValue("n_features", static_cast<int64>(n_features), xsink);
    rv->setKeyValue("with_mean", with_mean, xsink);
    rv->setKeyValue("with_std", with_std, xsink);

    return rv.release();
}

QoreListNode* QoreStandardScaler::getMeanAsList(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        rv->push(mean_vec(j), xsink);
    }
    return rv.release();
}

QoreListNode* QoreStandardScaler::getStdAsList(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-STANDARD-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        rv->push(std_vec(j), xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreStandardScaler::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeBool(buf, with_mean);
    MLSerialization::writeBool(buf, with_std);
    // Model state
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeVector(buf, mean_vec);
    MLSerialization::writeVector(buf, std_vec);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreStandardScaler* QoreStandardScaler::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    bool with_mean = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool with_std = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd mean_vec = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd std_vec = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that fit() establishes (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "StandardScaler", xsink)
        || checkRange(n_features, 1, INT32_MAX, "StandardScaler", "the number of features", xsink)
        || checkSize(mean_vec.size(), n_features, "StandardScaler", "the number of means", xsink)
        || checkSize(std_vec.size(), n_features, "StandardScaler", "the number of standard deviations", xsink)) {
        return nullptr;
    }
    // fit() replaces a standard deviation that is not greater than 1e-10 with 1
    for (Eigen::Index i = 0; i < std_vec.size(); ++i) {
        if (checkValueRange(std_vec(i), 1e-10, std::numeric_limits<double>::infinity(), "StandardScaler",
            "a standard deviation", xsink)) {
            return nullptr;
        }
    }

    std::unique_ptr<QoreStandardScaler> obj(new QoreStandardScaler(with_mean, with_std));
    obj->n_features = n_features;
    obj->mean_vec = std::move(mean_vec);
    obj->std_vec = std::move(std_vec);
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
