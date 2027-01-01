/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    LOF.cpp

    Qore ml module - Local Outlier Factor implementation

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

#include "QC_LOF.h"
#include "ml_serialization.h"
#include "ml_nearest.h"

#include <new>
#include <stdexcept>

#include <algorithm>
#include <numeric>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclLOFResult;

QoreLOF::QoreLOF(int k, double threshold)
    : k(k), threshold(threshold) {
}

VectorXd QoreLOF::computeDistances(const RowVectorXd& point) const {
    int n = static_cast<int>(ref_data.rows());
    VectorXd distances(n);
    for (int i = 0; i < n; ++i) {
        distances(i) = (point - ref_data.row(i)).norm();
    }
    return distances;
}

std::vector<int> QoreLOF::findKNN(VectorXd& distances) const {
    // the k nearest: neighbors at the same distance are taken and ordered in the order of the reference data, and a
    // NaN distance (from a NaN or infinite value) is infinite, the farthest
    std::vector<int> indices;
    ml_select_nearest(distances.data(), static_cast<int>(distances.size()), k, indices);
    return indices;
}

double QoreLOF::reachabilityDistance(double actual_dist, int ref_idx) const {
    return std::max(actual_dist, ref_k_distances[ref_idx]);
}

double QoreLOF::computeLRD(const RowVectorXd& point, const VectorXd& distances,
    const std::vector<int>& knn) const {
    double sum_reach_dist = 0.0;
    for (int idx : knn) {
        sum_reach_dist += reachabilityDistance(distances(idx), idx);
    }
    if (sum_reach_dist < 1e-10) {
        return std::numeric_limits<double>::max();
    }
    return static_cast<double>(knn.size()) / sum_reach_dist;
}

void QoreLOF::fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    StateLock lk(*this);
    fitLocked(lk, data, xsink, names);
}

void QoreLOF::fitLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    assert(&lk.model == this);

    if (data.rows() == 0 || data.cols() == 0) {
        xsink->raiseException("ML-LOF-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }

    int n = static_cast<int>(data.rows());
    if (n <= k) {
        xsink->raiseException("ML-LOF-ERROR",
            "k (%d) must be less than the number of samples (%d); reduce k or provide more data",
            k, n);
        return;
    }

    // each sample has a list of its k nearest neighbors
    if (mlCheckMemory(mlBytes(mlBytes(n, k), sizeof(int)), "LOF fit", xsink)) {
        return;
    }

    // the state is built aside and replaces the model's only when the fit succeeds; the memory that the fit needs
    // grows with the square of the number of rows, so running out of memory raises an exception (qore#7852)
    std::vector<std::vector<int>> knn_idx;
    std::vector<double> kd;
    std::vector<double> lrds;
    MatrixXd ref;
    try {
        // Compute pairwise distances and k-NN for all reference points
        knn_idx.resize(n);
        kd.resize(n);
        VectorXd distances(n);
        std::vector<int> sel;
        for (int i = 0; i < n; ++i) {
            if (i % 100 == 0 && qore_check_cancel(xsink, "LOF fit")) {
                return;
            }

            // Compute distances from point i to all other points
            for (int j = 0; j < n; ++j) {
                distances(j) = (data.row(i) - data.row(j)).norm();
            }

            // Find the k nearest neighbors other than the point itself: neighbors at the same distance are taken and
            // ordered in the order of the data, and a NaN distance (from a NaN or infinite value) is infinite; each
            // list keeps only its k neighbors
            ml_select_nearest(distances.data(), n, k, sel, i);
            knn_idx[i].assign(sel.begin(), sel.end());
            kd[i] = distances(sel.back());
        }

        // Compute LRD for all reference points
        lrds.resize(n);
        for (int i = 0; i < n; ++i) {
            double sum_reach_dist = 0.0;
            for (int j_idx : knn_idx[i]) {
                double actual_dist = (data.row(i) - data.row(j_idx)).norm();
                // a NaN distance is infinite, as in the selection of the neighbors
                if (std::isnan(actual_dist)) {
                    actual_dist = std::numeric_limits<double>::infinity();
                }
                sum_reach_dist += std::max(actual_dist, kd[j_idx]);
            }
            if (sum_reach_dist < 1e-10) {
                lrds[i] = std::numeric_limits<double>::max();
            } else {
                lrds[i] = static_cast<double>(k) / sum_reach_dist;
            }
        }
        ref = data;
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-LOF-ERROR", "not enough memory to fit the model to %d rows", n);
        return;
    } catch (const std::length_error&) {
        xsink->raiseException("ML-LOF-ERROR", "not enough memory to fit the model to %d rows", n);
        return;
    }

    // the field names change with the model (qore#7854)
    std::vector<std::string> new_names;
    if (names) {
        new_names = *names;
    }
    n_features = static_cast<int>(data.cols());
    ref_data.swap(ref);
    ref_knn_indices.swap(knn_idx);
    ref_k_distances.swap(kd);
    ref_lrds.swap(lrds);
    if (names) {
        field_names.swap(new_names);
    }
    fitted = true;
}

QoreHashNode* QoreLOF::scoreInternal(const RowVectorXd& point, ExceptionSink* xsink) const {
    if (point.size() != n_features) {
        xsink->raiseException("ML-LOF-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    // Compute distances to all reference points
    VectorXd distances = computeDistances(point);

    // Find k nearest neighbors among reference data
    std::vector<int> knn = findKNN(distances);

    // Compute k-distance (distance to k-th neighbor)
    double k_distance = distances(knn.back());

    // Compute LRD of the query point
    double lrd_point = computeLRD(point, distances, knn);

    // Compute LOF as average ratio of neighbor LRDs to point LRD
    double lof_sum = 0.0;
    for (int idx : knn) {
        if (lrd_point < 1e-10) {
            // Point is at same location as neighbors; treat as non-anomalous
            lof_sum += 1.0;
        } else {
            lof_sum += ref_lrds[idx] / lrd_point;
        }
    }
    double lof_score = lof_sum / static_cast<double>(knn.size());

    bool is_anomaly = lof_score >= threshold;

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclLOFResult, xsink), xsink);
    rv->setKeyValue("lof_score", lof_score, xsink);
    rv->setKeyValue("is_anomaly", is_anomaly, xsink);
    rv->setKeyValue("k_distance", k_distance, xsink);
    rv->setKeyValue("k", static_cast<int64>(k), xsink);

    return rv.release();
}

QoreHashNode* QoreLOF::score(const RowVectorXd& point, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return scoreLocked(lk, point, xsink);
}

QoreHashNode* QoreLOF::scoreLocked(const StateLock& lk, const RowVectorXd& point, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LOF-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before scoring");
        return nullptr;
    }
    return scoreInternal(point, xsink);
}

QoreListNode* QoreLOF::scoreMatrix(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return scoreMatrixLocked(lk, data, xsink);
}

QoreListNode* QoreLOF::scoreMatrixLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LOF-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before scoring");
        return nullptr;
    }

    if (data.cols() != n_features) {
        xsink->raiseException("ML-LOF-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(data.cols()), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclLOFResult->getTypeInfo()), xsink);
    for (Eigen::Index i = 0; i < data.rows(); ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "LOF scoreMatrix")) {
            return nullptr;
        }
        RowVectorXd row = data.row(i);
        QoreHashNode* result = scoreInternal(row, xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->push(result, xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreLOF::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeInt32(buf, k);
    MLSerialization::writeScalar(buf, threshold);
    // Model state
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeMatrix(buf, ref_data);
    MLSerialization::writeDoubleVector(buf, ref_k_distances);
    MLSerialization::writeDoubleVector(buf, ref_lrds);
    // ref_knn_indices: vector of vector of int
    MLSerialization::writeUint32(buf, static_cast<uint32_t>(ref_knn_indices.size()));
    for (const auto& knn : ref_knn_indices) {
        MLSerialization::writeIntVector(buf, knn);
    }
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreLOF* QoreLOF::deserializeState(const uint8_t* data, size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t k = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double threshold = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    MatrixXd ref_data = MLSerialization::readMatrix(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> ref_k_distances = MLSerialization::readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> ref_lrds = MLSerialization::readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844): fit() keeps the
    // k nearest neighbors of every reference row, and needs more rows than k
    using namespace MLSerialization;
    int64_t rows = ref_data.rows();
    if (checkRange(rows, 2, INT32_MAX, "LOF", "the number of reference rows", xsink)
        || checkRange(k, 1, rows - 1, "LOF", "k", xsink)) {
        return nullptr;
    }

    uint32_t knn_count = MLSerialization::readUint32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    // each neighbor list takes at least 4 bytes
    if (checkSize(knn_count, rows, "LOF", "the number of neighbor lists", xsink)
        || checkRange(knn_count, 1, remaining / 4, "LOF", "the number of neighbor lists", xsink)) {
        return nullptr;
    }
    std::vector<std::vector<int>> ref_knn_indices;
    ref_knn_indices.reserve(knn_count);
    for (uint32_t i = 0; i < knn_count; ++i) {
        ref_knn_indices.push_back(MLSerialization::readIntVector(ptr, remaining, xsink));
        if (*xsink) { return nullptr; }
    }

    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    if (checkEnd(remaining, "LOF", xsink)
        || checkRange(ref_data.cols(), 1, INT32_MAX, "LOF", "the number of reference columns", xsink)
        || checkSize(n_features, ref_data.cols(), "LOF", "the number of features", xsink)
        || checkSize(ref_k_distances.size(), rows, "LOF", "the number of k-distances", xsink)
        || checkSize(ref_lrds.size(), rows, "LOF", "the number of local reachability densities", xsink)) {
        return nullptr;
    }
    // the constructor requires a positive threshold
    if (threshold <= 0.0) {
        stateError(xsink, "LOF", "threshold is %g but must be positive", threshold);
        return nullptr;
    }
    for (int64_t i = 0; i < rows; ++i) {
        if (checkSize(ref_knn_indices[i].size(), k, "LOF", "the size of a neighbor list", xsink)) {
            return nullptr;
        }
        for (int idx : ref_knn_indices[i]) {
            if (checkRange(idx, 0, rows - 1, "LOF", "a neighbor index", xsink)) {
                return nullptr;
            }
        }
    }

    std::unique_ptr<QoreLOF> obj(new QoreLOF(k, threshold));
    obj->n_features = n_features;
    obj->ref_data = std::move(ref_data);
    obj->ref_k_distances = std::move(ref_k_distances);
    obj->ref_lrds = std::move(ref_lrds);
    obj->ref_knn_indices = std::move(ref_knn_indices);
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
