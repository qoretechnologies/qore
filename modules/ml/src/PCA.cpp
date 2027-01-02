/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    PCA.cpp

    Qore ml module - PCA class implementation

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

#include "QC_PCA.h"
#include "ml_serialization.h"

#include <Eigen/Eigenvalues>

#include <algorithm>
#include <new>
#include <utility>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclPCAResult;

void QorePCA::fitInternal(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    MLStateLock lk(mtx);
    doFit(data, xsink, names);
}

void QorePCA::doFit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    try {
        // the field names change with the model
        std::vector<std::string> new_names;
        if (names) {
            new_names = *names;
        }

        if (data.rows() > INT32_MAX || data.cols() > INT32_MAX) {
            xsink->raiseException("ML-PCA-ERROR", "the number of rows and columns must each be at most %d", INT32_MAX);
            return;
        }
        int n = static_cast<int>(data.rows());
        int d = static_cast<int>(data.cols());

        if (n == 0 || d == 0) {
            xsink->raiseException("ML-PCA-ERROR",
                "no data provided: at least one sample with one feature is required");
            return;
        }

        // the covariance matrix and its eigenvectors have the square of the number of features; there are up to four
        // such matrices at once
        if (mlCheckMemory(mlMatrixBytes(d, d, 4), "PCA fit", xsink)) {
            return;
        }

        // the new state is computed first and replaces the model's state only when the fit succeeds, so that a
        // failed fit leaves the previous model as it was

        // Compute mean
        VectorXd new_mean;
        new_mean = data.colwise().mean();

        // Center data
        MatrixXd centered = data.rowwise() - new_mean.transpose();

        // Optionally scale
        VectorXd new_stddev;
        if (scale) {
            // Compute standard deviation
            new_stddev.resize(d);
            for (int j = 0; j < d; ++j) {
                double variance = centered.col(j).squaredNorm() / (n > 1 ? n - 1 : 1);
                new_stddev(j) = std::sqrt(variance);
                if (new_stddev(j) < 1e-12) {
                    new_stddev(j) = 1.0;  // avoid division by zero for constant features
                }
            }
            for (int j = 0; j < d; ++j) {
                centered.col(j) /= new_stddev(j);
            }
        } else {
            new_stddev = VectorXd::Ones(d);
        }

        // Compute covariance matrix (1/(n-1) * X^T * X)
        MatrixXd cov;
        if (n > 1) {
            cov = (centered.transpose() * centered) / (n - 1);
        } else {
            cov = centered.transpose() * centered;
        }

        // Eigendecomposition
        Eigen::SelfAdjointEigenSolver<MatrixXd> solver(cov);
        if (solver.info() != Eigen::Success) {
            xsink->raiseException("ML-PCA-ERROR",
                "eigendecomposition failed; the covariance matrix may be singular");
            return;
        }

        VectorXd eigenvalues = solver.eigenvalues();
        MatrixXd eigenvectors = solver.eigenvectors();

        // Sort eigenvalues descending (SelfAdjointEigenSolver returns ascending)
        int total_components = d;
        std::vector<int> sorted_indices(total_components);
        for (int i = 0; i < total_components; ++i) {
            sorted_indices[i] = total_components - 1 - i;
        }

        // Compute total variance
        double total_variance = eigenvalues.sum();
        if (total_variance < 1e-12) {
            total_variance = 1.0;  // avoid division by zero
        }

        // Determine number of components to keep
        int keep = total_components;
        if (n_components > 0 && n_components < keep) {
            keep = n_components;
        }

        // If variance_threshold > 0, determine components by cumulative variance
        if (variance_threshold > 0.0) {
            double cumulative = 0.0;
            int threshold_keep = 0;
            for (int i = 0; i < total_components; ++i) {
                cumulative += eigenvalues(sorted_indices[i]) / total_variance;
                ++threshold_keep;
                if (cumulative >= variance_threshold) {
                    break;
                }
            }
            if (n_components > 0) {
                keep = std::min(keep, threshold_keep);
            } else {
                keep = threshold_keep;
            }
        }

        if (keep < 1) {
            keep = 1;
        }

        // Store top components (rows = components, cols = features)
        MatrixXd new_components(keep, d);
        VectorXd new_evr(keep);
        for (int i = 0; i < keep; ++i) {
            new_components.row(i) = eigenvectors.col(sorted_indices[i]).transpose();
            new_evr(i) = eigenvalues(sorted_indices[i]) / total_variance;
        }

        n_features = d;
        actual_n_components = keep;
        mean_vec = std::move(new_mean);
        stddev_vec = std::move(new_stddev);
        components = std::move(new_components);
        explained_variance_ratio_vec = std::move(new_evr);
        if (names) {
            field_names.swap(new_names);
        }
        fitted = true;
    } catch (const std::bad_alloc&) {
        // the previous model, if any, is unchanged
        xsink->raiseException("ML-PCA-ERROR", "the covariance matrix of " QLLD " features does not fit in the "
            "available memory", (int64)data.cols());
    }
}

QoreHashNode* QorePCA::transformInternal(const RowVectorXd& point, ExceptionSink* xsink) {
    StateLock lk(*this);
    return transformInternalLocked(lk, point, xsink);
}

QoreHashNode* QorePCA::transformInternalLocked(const StateLock& lk, const RowVectorXd& point, ExceptionSink* xsink) {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before transform()");
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-PCA-ERROR",
            "input has %d features but model was fitted with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    // Center and scale
    RowVectorXd centered = point - mean_vec.transpose();
    if (scale) {
        for (int j = 0; j < n_features; ++j) {
            centered(j) /= stddev_vec(j);
        }
    }

    // Project onto components: result = centered * components^T
    VectorXd projected = components * centered.transpose();

    // Build result hash
    ReferenceHolder<QoreListNode> comp_list(new QoreListNode(floatTypeInfo), xsink);
    for (int i = 0; i < actual_n_components; ++i) {
        comp_list->push(projected(i), xsink);
    }

    ReferenceHolder<QoreListNode> evr_list(new QoreListNode(floatTypeInfo), xsink);
    double total = 0.0;
    for (int i = 0; i < actual_n_components; ++i) {
        evr_list->push(explained_variance_ratio_vec(i), xsink);
        total += explained_variance_ratio_vec(i);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclPCAResult, xsink), xsink);
    rv->setKeyValue("components", comp_list.release(), xsink);
    rv->setKeyValue("explained_variance_ratio", evr_list.release(), xsink);
    rv->setKeyValue("total_explained_variance", total, xsink);

    return rv.release();
}

QoreListNode* QorePCA::transformMatrix(const MatrixXd& data, ExceptionSink* xsink) {
    StateLock lk(*this);
    return transformMatrixLocked(lk, data, xsink);
}

QoreListNode* QorePCA::transformMatrixLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) {
    assert(&lk.model == this);
    return doTransformMatrix(data, xsink);
}

QoreHashNode* QorePCA::transformMatrixColumns(const MatrixXd& data, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    return doTransformMatrixColumns(data, xsink);
}

void QorePCA::swapFittedState(FittedState& state) {
    components.swap(state.components);
    mean_vec.swap(state.mean_vec);
    stddev_vec.swap(state.stddev_vec);
    explained_variance_ratio_vec.swap(state.explained_variance_ratio_vec);
    std::swap(n_features, state.n_features);
    std::swap(actual_n_components, state.actual_n_components);
    std::swap(fitted, state.fitted);
}

// a fit and transform that fails or is cancelled in its fit or in its transform leaves the model as it was before
// it: the previous state is kept aside and restored unless both succeed
QoreListNode* QorePCA::fitTransformInternal(const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names) {
    StateLock lk(*this);
    return fitTransformInternalLocked(lk, data, xsink, names);
}

QoreListNode* QorePCA::fitTransformInternalLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names) {
    assert(&lk.model == this);
    // the field names change with the model, when both the fit and the transform succeed
    std::vector<std::string> new_names;
    if (names) {
        new_names = *names;
    }
    FittedState previous;
    swapFittedState(previous);
    try {
        doFit(data, xsink);
        if (*xsink) {
            swapFittedState(previous);
            return nullptr;
        }
        QoreListNode* rv = doTransformMatrix(data, xsink);
        if (*xsink) {
            swapFittedState(previous);
            return nullptr;
        }
        if (names) {
            field_names.swap(new_names);
        }
        return rv;
    } catch (...) {
        swapFittedState(previous);
        throw;
    }
}

QoreHashNode* QorePCA::fitTransformMatrixColumns(const MatrixXd& data, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    FittedState previous;
    swapFittedState(previous);
    try {
        doFit(data, xsink);
        if (*xsink) {
            swapFittedState(previous);
            return nullptr;
        }
        QoreHashNode* rv = doTransformMatrixColumns(data, xsink);
        if (*xsink) {
            swapFittedState(previous);
            return nullptr;
        }
        return rv;
    } catch (...) {
        swapFittedState(previous);
        throw;
    }
}

QoreListNode* QorePCA::doTransformMatrix(const MatrixXd& data, ExceptionSink* xsink) {
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before transformMatrix()");
        return nullptr;
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-PCA-ERROR",
            "input has %d features but model was fitted with %d features",
            static_cast<int>(data.cols()), n_features);
        return nullptr;
    }

    // Center and scale all at once
    MatrixXd centered = data.rowwise() - mean_vec.transpose();
    if (scale) {
        for (int j = 0; j < n_features; ++j) {
            centered.col(j) /= stddev_vec(j);
        }
    }

    // Project: result = centered * components^T  (n x actual_n_components)
    MatrixXd projected = centered * components.transpose();

    double total_evr = 0.0;
    for (int i = 0; i < actual_n_components; ++i) {
        total_evr += explained_variance_ratio_vec(i);
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclPCAResult->getTypeInfo()), xsink);
    for (Eigen::Index r = 0; r < data.rows(); ++r) {
        if (r % 100 == 0 && qore_check_cancel(xsink, "PCA transformMatrix")) {
            return nullptr;
        }
        ReferenceHolder<QoreListNode> comp_list(new QoreListNode(floatTypeInfo), xsink);
        for (int i = 0; i < actual_n_components; ++i) {
            comp_list->push(projected(r, i), xsink);
        }

        ReferenceHolder<QoreListNode> evr_list(new QoreListNode(floatTypeInfo), xsink);
        for (int i = 0; i < actual_n_components; ++i) {
            evr_list->push(explained_variance_ratio_vec(i), xsink);
        }

        ReferenceHolder<QoreHashNode> h(new QoreHashNode(hashdeclPCAResult, xsink), xsink);
        h->setKeyValue("components", comp_list.release(), xsink);
        h->setKeyValue("explained_variance_ratio", evr_list.release(), xsink);
        h->setKeyValue("total_explained_variance", total_evr, xsink);

        rv->push(h.release(), xsink);
    }

    return rv.release();
}

QoreHashNode* QorePCA::doTransformMatrixColumns(const MatrixXd& data, ExceptionSink* xsink) {
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before transformMatrixColumns()");
        return nullptr;
    }
    if (data.cols() != n_features) {
        xsink->raiseException("ML-PCA-ERROR",
            "input has %d features but model was fitted with %d features",
            static_cast<int>(data.cols()), n_features);
        return nullptr;
    }

    MatrixXd centered = data.rowwise() - mean_vec.transpose();
    if (scale) {
        for (int j = 0; j < n_features; ++j) {
            if (j && !(j % 100) && qore_check_cancel(xsink, "PCA column scaling")) {
                return nullptr;
            }
            centered.col(j) /= stddev_vec(j);
        }
    }

    MatrixXd projected = centered * components.transpose();
    double total_evr = 0.0;
    for (int i = 0; i < actual_n_components; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "PCA explained variance calculation")) {
            return nullptr;
        }
        total_evr += explained_variance_ratio_vec(i);
    }

    ReferenceHolder<QoreListNode> component_buffers(
        eigenMatrixColumnsToFloatBuffers(projected, xsink, "building PCA component buffers"), xsink);
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreBufferNode> total_buffer(
        qoreFloat64BufferFilled(static_cast<size_t>(data.rows()), total_evr, xsink,
            "building PCA total variance buffer"), xsink);
    if (*xsink) {
        return nullptr;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("components", component_buffers.release(), xsink);
    if (*xsink) {
        return nullptr;
    }
    rv->setKeyValue("total_explained_variance", total_buffer.release(), xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreListNode* QorePCA::getComponents(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int i = 0; i < actual_n_components; ++i) {
        ReferenceHolder<QoreListNode> row(new QoreListNode(floatTypeInfo), xsink);
        for (int j = 0; j < n_features; ++j) {
            row->push(components(i, j), xsink);
        }
        rv->push(row.release(), xsink);
    }
    return rv.release();
}

QoreListNode* QorePCA::getExplainedVarianceRatio(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(floatTypeInfo), xsink);
    for (int i = 0; i < actual_n_components; ++i) {
        rv->push(explained_variance_ratio_vec(i), xsink);
    }
    return rv.release();
}

QoreListNode* QorePCA::getMean(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    return eigenVectorToQoreList(mean_vec);
}

QoreListNode* QorePCA::getStddev(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-PCA-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    return eigenVectorToQoreList(stddev_vec);
}

std::vector<uint8_t> QorePCA::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeInt32(buf, n_components);
    MLSerialization::writeScalar(buf, variance_threshold);
    MLSerialization::writeBool(buf, center);
    MLSerialization::writeBool(buf, scale);
    // Model state
    MLSerialization::writeInt32(buf, actual_n_components);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeMatrix(buf, components);
    MLSerialization::writeVector(buf, mean_vec);
    MLSerialization::writeVector(buf, stddev_vec);
    MLSerialization::writeVector(buf, explained_variance_ratio_vec);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QorePCA* QorePCA::deserializeState(const uint8_t* data, size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t n_components = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double variance_threshold = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool center = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool pca_scale = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    int32_t actual_n_components = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    MatrixXd components = MLSerialization::readMatrix(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd mean_vec = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd stddev_vec = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd explained_variance_ratio_vec = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that fit() establishes (qore#7844): it keeps between 1 component and
    // one per feature, and no more than n_components when that is positive
    using namespace MLSerialization;
    if (checkEnd(remaining, "PCA", xsink)
        || checkRange(n_features, 1, INT32_MAX, "PCA", "the number of features", xsink)
        || checkRange(actual_n_components, 1, n_components > 0 ? std::min(n_components, n_features) : n_features,
            "PCA", "the number of components kept", xsink)
        || checkSize(components.rows(), actual_n_components, "PCA", "the number of component rows", xsink)
        || checkSize(components.cols(), n_features, "PCA", "the number of component columns", xsink)
        || checkSize(mean_vec.size(), n_features, "PCA", "the size of the mean vector", xsink)
        || checkSize(stddev_vec.size(), n_features, "PCA", "the size of the standard deviation vector", xsink)
        || checkSize(explained_variance_ratio_vec.size(), actual_n_components, "PCA",
            "the size of the explained variance ratio vector", xsink)) {
        return nullptr;
    }

    std::unique_ptr<QorePCA> obj(new QorePCA(n_components, variance_threshold, center, pca_scale));
    obj->actual_n_components = actual_n_components;
    obj->n_features = n_features;
    obj->components = std::move(components);
    obj->mean_vec = std::move(mean_vec);
    obj->stddev_vec = std::move(stddev_vec);
    obj->explained_variance_ratio_vec = std::move(explained_variance_ratio_vec);
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
