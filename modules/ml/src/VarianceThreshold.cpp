/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    VarianceThreshold.cpp

    VarianceThreshold implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_VarianceThreshold.h"
#include "ml_serialization.h"

#include <memory>
#include <new>

QoreVarianceThreshold::QoreVarianceThreshold(double threshold)
    : threshold(threshold) {
}

//! computes the variance of each column of @p X and the features whose variance is above @p threshold
static void vtComputeSupport(const MatrixXd& X, double threshold, VectorXd& variances, std::vector<bool>& support,
        int& n_selected) {
    Eigen::Index nf = X.cols();
    variances.resize(nf);
    support.assign(nf, false);
    n_selected = 0;

    // Compute per-feature variance
    VectorXd mean = X.colwise().mean();
    for (Eigen::Index f = 0; f < nf; ++f) {
        double var = 0;
        for (int64_t i = 0; i < X.rows(); ++i) {
            double d = X(i, f) - mean(f);
            var += d * d;
        }
        var /= X.rows();  // population variance
        variances(f) = var;
        support[f] = (var > threshold);
        if (support[f]) {
            ++n_selected;
        }
    }
}

//! returns the columns of @p X that @p support selects
static MatrixXd vtSelect(const MatrixXd& X, const std::vector<bool>& support, int n_selected,
        ExceptionSink* xsink) {
    MatrixXd result;
    try {
        result.resize(X.rows(), n_selected);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR", "not enough memory for an output of " QLLD
            " rows of %d columns", (int64)X.rows(), n_selected);
        return MatrixXd();
    }
    int col = 0;
    for (size_t f = 0; f < support.size(); ++f) {
        if (support[f]) {
            result.col(col) = X.col(f);
            ++col;
        }
    }
    return result;
}

int QoreVarianceThreshold::fitAside(const MatrixXd& X, VectorXd& new_variances, std::vector<bool>& new_support,
        int& new_selected, ExceptionSink* xsink) const {
    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR",
            "cannot fit on empty data");
        return -1;
    }
    try {
        vtComputeSupport(X, threshold, new_variances, new_support, new_selected);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR", "not enough memory to fit " QLLD " features",
            (int64)X.cols());
        return -1;
    }
    return 0;
}

void QoreVarianceThreshold::fit(const MatrixXd& X, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lk(mtx);

    // the new fit is built aside and replaces the previous one only when it is complete
    VectorXd new_variances;
    std::vector<bool> new_support;
    int new_selected;
    if (fitAside(X, new_variances, new_support, new_selected, xsink)) {
        return;
    }
    n_features = (int)X.cols();
    variances.swap(new_variances);
    support.swap(new_support);
    n_selected = new_selected;
    fitted = true;
}

MatrixXd QoreVarianceThreshold::transform(const MatrixXd& X,
        ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR",
            "selector has not been fitted");
        return MatrixXd();
    }
    if ((int)X.cols() != n_features) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return MatrixXd();
    }
    return vtSelect(X, support, n_selected, xsink);
}

MatrixXd QoreVarianceThreshold::fitTransform(const MatrixXd& X,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lk(mtx);

    // the fit and the transform succeed together, or the previous fit is kept
    VectorXd new_variances;
    std::vector<bool> new_support;
    int new_selected;
    if (fitAside(X, new_variances, new_support, new_selected, xsink)) {
        return MatrixXd();
    }
    MatrixXd result = vtSelect(X, new_support, new_selected, xsink);
    if (*xsink) {
        return MatrixXd();
    }
    n_features = (int)X.cols();
    variances.swap(new_variances);
    support.swap(new_support);
    n_selected = new_selected;
    fitted = true;
    return result;
}

QoreListNode* QoreVarianceThreshold::getVariances(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR", "not fitted");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> result(new QoreListNode(autoTypeInfo), xsink);
    for (int f = 0; f < n_features; ++f) {
        result->push(variances(f), xsink);
    }
    return result.release();
}

QoreListNode* QoreVarianceThreshold::getSupport(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-VARIANCE-THRESHOLD-ERROR", "not fitted");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> result(new QoreListNode(autoTypeInfo), xsink);
    for (int f = 0; f < n_features; ++f) {
        result->push((bool)support[f], xsink);
    }
    return result.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreVarianceThreshold::serializeStateLocked() const {
    std::vector<uint8_t> buf;
    MLSerialization::writeScalar(buf, threshold);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, n_selected);
    MLSerialization::writeVector(buf, variances);
    MLSerialization::writeInt32(buf, (int32_t)support.size());
    for (bool s : support) {
        MLSerialization::writeInt32(buf, s ? 1 : 0);
    }
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreVarianceThreshold* QoreVarianceThreshold::deserializeState(
        const uint8_t* data, size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;
    using namespace MLSerialization;

    double thr = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t nf = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t ns = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd var = readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    // the support mask is a count and one value per feature, as writeIntVector() writes them
    std::vector<int> sup_values = readIntVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    auto fnames = readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that fit() establishes (qore#7844)
    if (checkEnd(remaining, "VarianceThreshold", xsink)
        || checkRange(nf, 1, INT32_MAX, "VarianceThreshold", "the number of features", xsink)
        || checkSize(var.size(), nf, "VarianceThreshold", "the number of variances", xsink)
        || checkSize(sup_values.size(), nf, "VarianceThreshold", "the number of support values", xsink)) {
        return nullptr;
    }
    // fit() keeps a feature when its variance is greater than the threshold, and counts the kept features
    std::vector<bool> sup(nf);
    int64_t selected = 0;
    for (int32_t i = 0; i < nf; ++i) {
        if (checkRange(sup_values[i], 0, 1, "VarianceThreshold", "a support value", xsink)) {
            return nullptr;
        }
        bool kept = sup_values[i] != 0;
        if (kept != (var(i) > thr)) {
            stateError(xsink, "VarianceThreshold", "the support of feature %d does not agree with its variance "
                "and the threshold", (int)i);
            return nullptr;
        }
        sup[i] = kept;
        if (kept) {
            ++selected;
        }
    }
    if (checkSize(ns, selected, "VarianceThreshold", "the number of selected features", xsink)) {
        return nullptr;
    }

    std::unique_ptr<QoreVarianceThreshold> vt(new QoreVarianceThreshold(thr));
    vt->n_features = nf;
    vt->n_selected = ns;
    vt->variances = std::move(var);
    vt->support = std::move(sup);
    vt->field_names = std::move(fnames);
    vt->fitted = true;
    return vt.release();
}
