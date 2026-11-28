/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    MinMaxScaler.cpp

    Qore ml module - MinMaxScaler implementation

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

#include "QC_MinMaxScaler.h"
#include "ml_serialization.h"

#include <new>

extern const TypedHashDecl* hashdeclMinMaxScalerInfo;

//! computes the scale factors and offsets of each feature from its minimum and maximum
static void mmComputeScaleFactors(double feature_min, double feature_max, const VectorXd& data_min,
        const VectorXd& data_max, VectorXd& scale, VectorXd& min_adj) {
    double range = feature_max - feature_min;
    Eigen::Index n_features = data_min.size();
    scale.resize(n_features);
    min_adj.resize(n_features);
    for (Eigen::Index j = 0; j < n_features; ++j) {
        double data_range = data_max(j) - data_min(j);
        if (data_range > 1e-10) {
            scale(j) = range / data_range;
        } else {
            // Constant feature: map to feature_min
            scale(j) = 0.0;
        }
        min_adj(j) = feature_min - data_min(j) * scale(j);
    }
}

void QoreMinMaxScaler::computeScaleFactors() {
    mmComputeScaleFactors(feature_min, feature_max, data_min, data_max, scale, min_adj);
}

//! sets the minimum and maximum of each column of @p data
static void mmComputeDataRange(const MatrixXd& data, VectorXd& data_min, VectorXd& data_max) {
    if (!data.hasNaN()) {
        data_min = data.colwise().minCoeff();
        data_max = data.colwise().maxCoeff();
        return;
    }
    // a value that is not a number is ignored; a column of only such values has a range that is not a number
    data_min.resize(data.cols());
    data_max.resize(data.cols());
    for (Eigen::Index j = 0; j < data.cols(); ++j) {
        double lo = std::numeric_limits<double>::quiet_NaN();
        double hi = lo;
        for (Eigen::Index i = 0; i < data.rows(); ++i) {
            double v = data(i, j);
            if (std::isnan(v)) {
                continue;
            }
            if (std::isnan(lo) || v < lo) {
                lo = v;
            }
            if (std::isnan(hi) || v > hi) {
                hi = v;
            }
        }
        data_min(j) = lo;
        data_max(j) = hi;
    }
}

void QoreMinMaxScaler::fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    MLStateLock lk(mtx);

    if (data.rows() == 0 || data.cols() == 0) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }

    // the new fit is built aside and replaces the previous one only when it is complete
    VectorXd new_min, new_max, new_scale, new_adj;
    std::vector<std::string> new_names;
    try {
        mmComputeDataRange(data, new_min, new_max);
        mmComputeScaleFactors(feature_min, feature_max, new_min, new_max, new_scale, new_adj);
        if (names) {
            new_names = *names;
        }
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR", "not enough memory to fit " QLLD " features",
            (int64)data.cols());
        return;
    }

    n_features = static_cast<int>(data.cols());
    data_min.swap(new_min);
    data_max.swap(new_max);
    scale.swap(new_scale);
    min_adj.swap(new_adj);
    if (names) {
        field_names.swap(new_names);
    }
    fitted = true;
}

RowVectorXd QoreMinMaxScaler::transformRow(const RowVectorXd& row, ExceptionSink* xsink) const {
    if (row.size() != n_features) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(row.size()), n_features);
        return RowVectorXd();
    }
    return row.array() * scale.transpose().array() + min_adj.transpose().array();
}

RowVectorXd QoreMinMaxScaler::inverseTransformRow(const RowVectorXd& row, ExceptionSink* xsink) const {
    if (row.size() != n_features) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(row.size()), n_features);
        return RowVectorXd();
    }

    RowVectorXd result(n_features);
    for (int j = 0; j < n_features; ++j) {
        if (std::abs(scale(j)) > 1e-10) {
            result(j) = (row(j) - min_adj(j)) / scale(j);
        } else {
            // Constant feature: return data_min
            result(j) = data_min(j);
        }
    }
    return result;
}

MatrixXd QoreMinMaxScaler::transform(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return transformLocked(lk, data, xsink);
}

MatrixXd QoreMinMaxScaler::transformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return MatrixXd();
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(data.cols()), n_features);
        return MatrixXd();
    }

    return (data.array().rowwise() * scale.transpose().array()).rowwise() + min_adj.transpose().array();
}

MatrixXd QoreMinMaxScaler::inverseTransform(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return inverseTransformLocked(lk, data, xsink);
}

MatrixXd QoreMinMaxScaler::inverseTransformLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return MatrixXd();
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "input has %d features but scaler was fitted with %d features",
            static_cast<int>(data.cols()), n_features);
        return MatrixXd();
    }

    MatrixXd result(data.rows(), n_features);
    for (Eigen::Index i = 0; i < data.rows(); ++i) {
        for (int j = 0; j < n_features; ++j) {
            if (std::abs(scale(j)) > 1e-10) {
                result(i, j) = (data(i, j) - min_adj(j)) / scale(j);
            } else {
                result(i, j) = data_min(j);
            }
        }
    }
    return result;
}

MatrixXd QoreMinMaxScaler::fitTransform(const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names) {
    StateLock lk(*this);
    return fitTransformLocked(lk, data, xsink, names);
}

MatrixXd QoreMinMaxScaler::fitTransformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names) {
    assert(&lk.model == this);

    if (data.rows() == 0 || data.cols() == 0) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return MatrixXd();
    }

    // the fit and the transform succeed together, or the previous fit is kept
    VectorXd new_min, new_max, new_scale, new_adj;
    std::vector<std::string> new_names;
    MatrixXd result;
    try {
        mmComputeDataRange(data, new_min, new_max);
        mmComputeScaleFactors(feature_min, feature_max, new_min, new_max, new_scale, new_adj);
        if (names) {
            new_names = *names;
        }
        result = (data.array().rowwise() * new_scale.transpose().array()).rowwise()
            + new_adj.transpose().array();
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR", "not enough memory to fit and transform " QLLD
            " rows of " QLLD " features", (int64)data.rows(), (int64)data.cols());
        return MatrixXd();
    }

    n_features = static_cast<int>(data.cols());
    data_min.swap(new_min);
    data_max.swap(new_max);
    scale.swap(new_scale);
    min_adj.swap(new_adj);
    if (names) {
        field_names.swap(new_names);
    }
    fitted = true;
    return result;
}

QoreHashNode* QoreMinMaxScaler::getInfo(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> dmin_list(new QoreListNode(floatTypeInfo), xsink);
    ReferenceHolder<QoreListNode> dmax_list(new QoreListNode(floatTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        dmin_list->push(data_min(j), xsink);
        dmax_list->push(data_max(j), xsink);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclMinMaxScalerInfo, xsink), xsink);
    rv->setKeyValue("data_min", dmin_list.release(), xsink);
    rv->setKeyValue("data_max", dmax_list.release(), xsink);
    rv->setKeyValue("feature_min", feature_min, xsink);
    rv->setKeyValue("feature_max", feature_max, xsink);
    rv->setKeyValue("n_features", static_cast<int64>(n_features), xsink);

    return rv.release();
}

QoreListNode* QoreMinMaxScaler::getDataMinList(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        rv->push(data_min(j), xsink);
    }
    return rv.release();
}

QoreListNode* QoreMinMaxScaler::getDataMaxList(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-MIN-MAX-SCALER-ERROR",
            "scaler has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        rv->push(data_max(j), xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreMinMaxScaler::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeScalar(buf, feature_min);
    MLSerialization::writeScalar(buf, feature_max);
    // Model state
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeVector(buf, data_min);
    MLSerialization::writeVector(buf, data_max);
    MLSerialization::writeVector(buf, scale);
    MLSerialization::writeVector(buf, min_adj);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreMinMaxScaler* QoreMinMaxScaler::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    double feature_min = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double feature_max = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd data_min_v = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd data_max_v = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd scale_v = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd min_adj_v = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "MinMaxScaler", xsink)) {
        return nullptr;
    }
    // the same comparison as the constructor
    if (feature_min >= feature_max) {
        stateError(xsink, "MinMaxScaler", "feature_min (%g) must be less than feature_max (%g)", feature_min,
            feature_max);
        return nullptr;
    }
    if (checkRange(n_features, 1, INT32_MAX, "MinMaxScaler", "the number of features", xsink)
        || checkSize(data_min_v.size(), n_features, "MinMaxScaler", "the number of data minimums", xsink)
        || checkSize(data_max_v.size(), n_features, "MinMaxScaler", "the number of data maximums", xsink)
        || checkSize(scale_v.size(), n_features, "MinMaxScaler", "the number of scale factors", xsink)
        || checkSize(min_adj_v.size(), n_features, "MinMaxScaler", "the number of offsets", xsink)) {
        return nullptr;
    }

    std::unique_ptr<QoreMinMaxScaler> obj(new QoreMinMaxScaler(feature_min, feature_max));
    obj->n_features = n_features;
    obj->data_min = std::move(data_min_v);
    obj->data_max = std::move(data_max_v);
    obj->scale = std::move(scale_v);
    obj->min_adj = std::move(min_adj_v);
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
