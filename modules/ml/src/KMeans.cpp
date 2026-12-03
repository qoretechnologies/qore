/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    KMeans.cpp

    Qore ml module - KMeans class implementation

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

#include "QC_KMeans.h"
#include "ml_serialization.h"

#include <cmath>
#include <new>
#include <numeric>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclKMeansResult;

void QoreKMeans::initKMeansPP(const MatrixXd& data) {
    int n = static_cast<int>(data.rows());
    int d = static_cast<int>(data.cols());

    centroids.resize(k, d);

    // Choose first centroid uniformly at random
    std::uniform_int_distribution<int> dist(0, n - 1);
    int first = dist(rng);
    centroids.row(0) = data.row(first);

    // For each subsequent centroid, choose with probability proportional to D(x)^2
    VectorXd min_distances(n);
    for (int c = 1; c < k; ++c) {
        // Compute distance to nearest existing centroid for each point
        for (int i = 0; i < n; ++i) {
            double min_d = std::numeric_limits<double>::max();
            for (int j = 0; j < c; ++j) {
                double d_val = (data.row(i) - centroids.row(j)).squaredNorm();
                if (d_val < min_d) {
                    min_d = d_val;
                }
            }
            min_distances(i) = min_d;
        }

        // Normalize to get probabilities
        double total = min_distances.sum();
        if (!(total > 0.0) || !std::isfinite(total)) {
            // All distances are zero, or they have no finite sum (values that are not numbers or too large):
            // choose uniformly
            int idx = dist(rng);
            centroids.row(c) = data.row(idx);
            continue;
        }

        // Choose next centroid using weighted random selection
        std::uniform_real_distribution<double> uni(0.0, total);
        double target = uni(rng);
        double cumsum = 0.0;
        int chosen = n - 1;
        for (int i = 0; i < n; ++i) {
            cumsum += min_distances(i);
            if (cumsum >= target) {
                chosen = i;
                break;
            }
        }
        centroids.row(c) = data.row(chosen);
    }
}

void QoreKMeans::initRandom(const MatrixXd& data) {
    int n = static_cast<int>(data.rows());
    int d = static_cast<int>(data.cols());

    centroids.resize(k, d);

    // Randomly select k distinct data points as initial centroids
    std::vector<int> indices(n);
    std::iota(indices.begin(), indices.end(), 0);

    // Fisher-Yates shuffle for first k elements
    for (int i = 0; i < k && i < n; ++i) {
        std::uniform_int_distribution<int> dist(i, n - 1);
        int j = dist(rng);
        std::swap(indices[i], indices[j]);
    }

    for (int i = 0; i < k; ++i) {
        centroids.row(i) = data.row(indices[i]);
    }
}

std::vector<int> QoreKMeans::assignClusters(const MatrixXd& data) const {
    int n = static_cast<int>(data.rows());
    std::vector<int> assignments(n);

    for (int i = 0; i < n; ++i) {
        double min_dist = std::numeric_limits<double>::max();
        int best = 0;
        for (int c = 0; c < k; ++c) {
            double d = (data.row(i) - centroids.row(c)).squaredNorm();
            if (d < min_dist) {
                min_dist = d;
                best = c;
            }
        }
        assignments[i] = best;
    }

    return assignments;
}

void QoreKMeans::updateCentroids(const MatrixXd& data, const std::vector<int>& assignments) {
    int d = static_cast<int>(data.cols());

    MatrixXd new_centroids = MatrixXd::Zero(k, d);
    std::vector<int> counts(k, 0);

    int n = static_cast<int>(data.rows());
    for (int i = 0; i < n; ++i) {
        new_centroids.row(assignments[i]) += data.row(i);
        counts[assignments[i]]++;
    }

    for (int c = 0; c < k; ++c) {
        if (counts[c] > 0) {
            centroids.row(c) = new_centroids.row(c) / counts[c];
        }
    }

    centroid_counts = counts;
}

void QoreKMeans::fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    StateLock lk(*this);
    fitLocked(lk, data, xsink, names);
}

void QoreKMeans::fitLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    assert(&lk.model == this);
    if (data.rows() > INT32_MAX || data.cols() > INT32_MAX) {
        xsink->raiseException("ML-KMEANS-ERROR", "the number of rows and columns must each be at most %d",
            INT32_MAX);
        return;
    }
    int n = static_cast<int>(data.rows());
    if (n == 0) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "no data provided: at least one sample is required");
        return;
    }
    if (k > n) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "k (%d) is larger than the number of samples (%d); "
            "reduce k or provide more data", k, n);
        return;
    }

    // the field names change with the model
    std::vector<std::string> new_names;
    if (names) {
        new_names = *names;
    }

    // a fit that fails or is cancelled leaves the model as it was before the fit: its state is moved aside here and
    // moved back unless the fit succeeds; the centroid counts are copied, as a fit without iterations keeps them,
    // before the centroids are moved, so that a failed copy leaves the model as it was
    struct PreviousState {
        QoreKMeans& m;
        std::vector<int> centroid_counts;
        MatrixXd centroids;
        std::mt19937 rng;
        double inertia;
        int n_features;
        bool fitted;
        bool keep = false;

        PreviousState(QoreKMeans& m) : m(m), centroid_counts(m.centroid_counts), centroids(std::move(m.centroids)),
                rng(m.rng), inertia(m.inertia), n_features(m.n_features), fitted(m.fitted) {
        }

        ~PreviousState() {
            if (!keep) {
                m.centroids = std::move(centroids);
                m.centroid_counts.swap(centroid_counts);
                m.rng = rng;
                m.inertia = inertia;
                m.n_features = n_features;
                m.fitted = fitted;
            }
        }
    } previous(*this);

    n_features = static_cast<int>(data.cols());

    // Initialize centroids
    if (init_method == "kmeans++") {
        initKMeansPP(data);
    } else {
        initRandom(data);
    }

    centroid_counts.resize(k, 0);

    // Lloyd's algorithm
    for (int iter = 0; iter < max_iterations; ++iter) {
        if (qore_check_cancel(xsink, "KMeans fit")) {
            return;
        }

        MatrixXd old_centroids = centroids;

        std::vector<int> assignments = assignClusters(data);
        updateCentroids(data, assignments);

        // Check convergence: max centroid movement
        double max_movement = 0.0;
        for (int c = 0; c < k; ++c) {
            double movement = (centroids.row(c) - old_centroids.row(c)).norm();
            if (movement > max_movement) {
                max_movement = movement;
            }
        }
        if (max_movement < tolerance) {
            break;
        }
    }

    // Compute inertia
    inertia = 0.0;
    std::vector<int> final_assignments = assignClusters(data);
    for (int i = 0; i < n; ++i) {
        inertia += (data.row(i) - centroids.row(final_assignments[i])).squaredNorm();
    }

    fitted = true;
    ML_DBG_HOLD_POINT("fit-field-names");
    if (names) {
        field_names.swap(new_names);
    }
    previous.keep = true;
}

void QoreKMeans::update(const MatrixXd& data, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before update()");
        return;
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(data.cols()), n_features);
        return;
    }
    if (data.rows() > INT32_MAX) {
        xsink->raiseException("ML-KMEANS-ERROR", "the number of rows must be at most %d", INT32_MAX);
        return;
    }

    int n = static_cast<int>(data.rows());

    // the batch updates copies of the centroids and their counts, which replace the model's only when the whole
    // batch succeeds, so that a failed or cancelled update leaves the model as it was
    MatrixXd new_centroids = centroids;
    std::vector<int> new_counts = centroid_counts;

    // Mini-batch update (Sculley 2010)
    for (int i = 0; i < n; ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "KMeans update")) {
            return;
        }
        // Find nearest centroid
        double min_dist = std::numeric_limits<double>::max();
        int best = 0;
        for (int c = 0; c < k; ++c) {
            double d = (data.row(i) - new_centroids.row(c)).squaredNorm();
            if (d < min_dist) {
                min_dist = d;
                best = c;
            }
        }

        // Update centroid with learning rate 1/(count+1)
        // the count saturates at its maximum, where the learning rate no longer changes
        if (new_counts[best] < INT32_MAX - 1) {
            ++new_counts[best];
        }
        double lr = 1.0 / new_counts[best];
        new_centroids.row(best) = (1.0 - lr) * new_centroids.row(best) + lr * data.row(i);
    }

    // Recompute inertia on this batch
    double new_inertia = 0.0;
    for (int i = 0; i < n; ++i) {
        double min_dist = std::numeric_limits<double>::max();
        for (int c = 0; c < k; ++c) {
            double d = (data.row(i) - new_centroids.row(c)).squaredNorm();
            if (d < min_dist) {
                min_dist = d;
            }
        }
        new_inertia += min_dist;
    }

    centroids.swap(new_centroids);
    centroid_counts.swap(new_counts);
    inertia = new_inertia;
}

QoreHashNode* QoreKMeans::predictInternal(const RowVectorXd& point, ExceptionSink* xsink) const {
    if (point.size() != n_features) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    // Compute distances to all centroids
    ReferenceHolder<QoreListNode> distances(new QoreListNode(autoTypeInfo), xsink);
    double min_dist = std::numeric_limits<double>::max();
    int best = 0;

    for (int c = 0; c < k; ++c) {
        double d = (point - centroids.row(c)).norm();
        distances->push(d, xsink);
        if (d < min_dist) {
            min_dist = d;
            best = c;
        }
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclKMeansResult, xsink), xsink);
    rv->setKeyValue("cluster", static_cast<int64>(best), xsink);
    rv->setKeyValue("distance", min_dist, xsink);
    rv->setKeyValue("centroid_distances", distances.release(), xsink);

    return rv.release();
}

QoreHashNode* QoreKMeans::predict(const RowVectorXd& point, ExceptionSink* xsink) {
    StateLock lk(*this);
    return predictLocked(lk, point, xsink);
}

QoreHashNode* QoreKMeans::predictLocked(const StateLock& lk, const RowVectorXd& point, ExceptionSink* xsink) {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predict()");
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreKMeans::predictMatrix(const MatrixXd& data, ExceptionSink* xsink) {
    StateLock lk(*this);
    return predictMatrixLocked(lk, data, xsink);
}

QoreListNode* QoreKMeans::predictMatrixLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predictMatrix()");
        return nullptr;
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(data.cols()), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclKMeansResult->getTypeInfo()), xsink);
    for (Eigen::Index i = 0; i < data.rows(); ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "KMeans predict")) {
            return nullptr;
        }
        RowVectorXd row = data.row(i);
        QoreHashNode* result = predictInternal(row, xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->push(result, xsink);
    }
    return rv.release();
}

QoreHashNode* QoreKMeans::predictMatrixColumns(const MatrixXd& data, bool include_centroid_distances,
        ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    try {
        if (!fitted) {
            xsink->raiseException("ML-KMEANS-ERROR",
                "model has not been fitted: call fit() or fitMatrix() before predictMatrixColumns()");
            return nullptr;
        }
        if (data.cols() != n_features) {
            xsink->raiseException("ML-KMEANS-ERROR",
                "input has %d features but model was trained with %d features",
                static_cast<int>(data.cols()), n_features);
            return nullptr;
        }

        size_t n_rows = static_cast<size_t>(data.rows());
        ReferenceHolder<QoreBufferNode> cluster_buffer(
            new QoreBufferNode(QoreBufferElementType::Int64, false, n_rows), xsink);
        ReferenceHolder<QoreBufferNode> distance_buffer(
            new QoreBufferNode(QoreBufferElementType::Float64, false, n_rows), xsink);
        int64* clusters = static_cast<int64*>(cluster_buffer->getRawData());
        double* distances = static_cast<double*>(distance_buffer->getRawData());

        ReferenceHolder<QoreListNode> centroid_buffers(new QoreListNode(autoTypeInfo), xsink);
        std::vector<double*> centroid_values;
        if (include_centroid_distances) {
            centroid_values.reserve(k);
            for (int c = 0; c < k; ++c) {
                if (c && !(c % 100) && qore_check_cancel(xsink, "KMeans centroid buffer allocation")) {
                    return nullptr;
                }
                ReferenceHolder<QoreBufferNode> buffer(
                    new QoreBufferNode(QoreBufferElementType::Float64, false, n_rows), xsink);
                centroid_values.push_back(static_cast<double*>(buffer->getRawData()));
                centroid_buffers->push(buffer.release(), xsink);
                if (*xsink) {
                    return nullptr;
                }
            }
        }

        for (Eigen::Index i = 0; i < data.rows(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "KMeans predictMatrixColumns")) {
                return nullptr;
            }

            double min_dist = std::numeric_limits<double>::max();
            int best = 0;
            for (int c = 0; c < k; ++c) {
                if (c && !(c % 100) && qore_check_cancel(xsink, "KMeans centroid distance calculation")) {
                    return nullptr;
                }
                double d = (data.row(i) - centroids.row(c)).norm();
                if (include_centroid_distances) {
                    centroid_values[c][i] = d;
                }
                if (d < min_dist) {
                    min_dist = d;
                    best = c;
                }
            }
            clusters[i] = best;
            distances[i] = min_dist;
        }

        ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
        rv->setKeyValue("cluster", cluster_buffer.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue("distance", distance_buffer.release(), xsink);
        if (*xsink) {
            return nullptr;
        }
        if (include_centroid_distances) {
            rv->setKeyValue("centroid_distances", centroid_buffers.release(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
        return rv.release();
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-KMEANS-ERROR", "the result of " QLLD " rows for %d centroids does not fit in the "
            "available memory", (int64)data.rows(), k);
        return nullptr;
    }
}

QoreListNode* QoreKMeans::getCentroids(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-KMEANS-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int c = 0; c < k; ++c) {
        ReferenceHolder<QoreListNode> row(new QoreListNode(autoTypeInfo), xsink);
        for (int j = 0; j < n_features; ++j) {
            row->push(centroids(c, j), xsink);
        }
        rv->push(row.release(), xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreKMeans::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeInt32(buf, k);
    MLSerialization::writeInt32(buf, max_iterations);
    MLSerialization::writeScalar(buf, tolerance);
    MLSerialization::writeString(buf, init_method);
    // Model state
    MLSerialization::writeMatrix(buf, centroids);
    MLSerialization::writeIntVector(buf, centroid_counts);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeScalar(buf, inertia);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreKMeans* QoreKMeans::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t k = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t max_iterations = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double tolerance = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string init_method = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    MatrixXd centroids = MLSerialization::readMatrix(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<int> centroid_counts = MLSerialization::readIntVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double inertia = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "KMeans", xsink)
        || checkOneOf(init_method, {"kmeans++", "random"}, "KMeans", "init_method", xsink)
        || checkRange(k, 1, INT32_MAX, "KMeans", "k", xsink)
        || checkRange(n_features, 1, INT32_MAX, "KMeans", "the number of features", xsink)
        || checkSize(centroids.rows(), k, "KMeans", "the number of centroids", xsink)
        || checkSize(centroids.cols(), n_features, "KMeans", "the number of centroid columns", xsink)
        || checkSize(centroid_counts.size(), k, "KMeans", "the number of centroid counts", xsink)) {
        return nullptr;
    }
    // update() increments a count before it divides by it
    for (int count : centroid_counts) {
        if (checkRange(count, 0, INT32_MAX - 1, "KMeans", "a centroid count", xsink)) {
            return nullptr;
        }
    }

    std::unique_ptr<QoreKMeans> obj(new QoreKMeans(k, max_iterations, tolerance, 1,
        init_method));
    obj->centroids = std::move(centroids);
    obj->centroid_counts = std::move(centroid_counts);
    obj->n_features = n_features;
    obj->inertia = inertia;
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
