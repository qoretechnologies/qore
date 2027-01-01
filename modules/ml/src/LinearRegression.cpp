/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    LinearRegression.cpp

    Qore ml module - LinearRegression implementation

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

#include "QC_LinearRegression.h"
#include "ml_serialization.h"

// Extern declarations for hashdecls (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclLinearRegressionResult;
extern const TypedHashDecl* hashdeclLinearRegressionModelInfo;

QoreLinearRegression::QoreLinearRegression(bool fit_intercept, bool normalize)
    : fit_intercept(fit_intercept), do_normalize(normalize) {
}

void QoreLinearRegression::fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names, const std::string* target) {
    StateLock lk(*this);
    fitLocked(lk, X, y, xsink, names, target);
}

void QoreLinearRegression::fitLocked(const StateLock& lk, const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names, const std::string* target) {
    assert(&lk.model == this);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "X has %d rows but y has %d elements; they must match",
            static_cast<int>(X.rows()), static_cast<int>(y.size()));
        return;
    }

    // the new state is built aside and replaces the current one only when the fit succeeds
    int new_n_features = static_cast<int>(X.cols());
    VectorXd new_means;
    VectorXd new_stds;
    VectorXd new_coefficients;
    double new_intercept = 0.0;
    double new_r_squared = 0.0;

    // Optionally normalize features
    MatrixXd X_proc = X;
    if (do_normalize) {
        new_means = X.colwise().mean();
        new_stds.resize(new_n_features);
        for (int j = 0; j < new_n_features; ++j) {
            double std_val = std::sqrt((X.col(j).array() - new_means(j)).square().mean());
            new_stds(j) = (std_val > 1e-10) ? std_val : 1.0;
        }
        X_proc = (X.rowwise() - new_means.transpose()).array().rowwise() / new_stds.transpose().array();
    }

    // Solve using normal equations with QR decomposition for numerical stability
    if (fit_intercept) {
        // Augment X with a column of ones for the intercept
        MatrixXd X_aug(X_proc.rows(), X_proc.cols() + 1);
        X_aug << X_proc, MatrixXd::Ones(X_proc.rows(), 1);

        VectorXd beta = X_aug.colPivHouseholderQr().solve(y);

        new_coefficients = beta.head(new_n_features);
        new_intercept = beta(new_n_features);
    } else {
        new_coefficients = X_proc.colPivHouseholderQr().solve(y);
        new_intercept = 0.0;
    }

    // If normalized, transform coefficients back to original scale
    if (do_normalize) {
        for (int j = 0; j < new_n_features; ++j) {
            new_coefficients(j) /= new_stds(j);
        }
        if (fit_intercept) {
            // Adjust intercept for the mean shift
            new_intercept -= new_coefficients.dot(new_means);
        }
    }

    // Compute R-squared
    VectorXd y_pred = X * new_coefficients;
    if (fit_intercept) {
        y_pred.array() += new_intercept;
    }
    double ss_res = (y - y_pred).squaredNorm();
    double y_mean = y.mean();
    double ss_tot = (y.array() - y_mean).square().sum();
    if (ss_tot > 1e-10) {
        new_r_squared = 1.0 - ss_res / ss_tot;
    } else {
        new_r_squared = (ss_res < 1e-10) ? 1.0 : 0.0;
    }

    std::vector<std::string> new_names;
    std::string new_target;
    if (names) {
        new_names = *names;
    }
    if (target) {
        new_target = *target;
    }

    n_features = new_n_features;
    coefficients = std::move(new_coefficients);
    intercept = new_intercept;
    r_squared = new_r_squared;
    if (do_normalize) {
        feature_means = std::move(new_means);
        feature_stds = std::move(new_stds);
    }
    ML_DBG_HOLD_POINT("fit-field-names");
    if (names) {
        field_names.swap(new_names);
    }
    if (target) {
        target_field.swap(new_target);
    }
    fitted = true;
}

void QoreLinearRegression::update(const MatrixXd& X, const VectorXd& y,
    double lr, ExceptionSink* xsink) {
    StateLock lk(*this);
    updateLocked(lk, X, y, lr, xsink);
}

void QoreLinearRegression::updateLocked(const StateLock& lk, const MatrixXd& X, const VectorXd& y,
    double lr, ExceptionSink* xsink) {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before update()");
        return;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(X.cols()), n_features);
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "X has %d rows but y has %d elements; they must match",
            static_cast<int>(X.rows()), static_cast<int>(y.size()));
        return;
    }
    if (X.rows() == 0) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "cannot update on empty data");
        return;
    }

    int n = static_cast<int>(X.rows());

    // the update is applied to a copy that replaces the model only when the whole batch is processed
    VectorXd new_coefficients = coefficients;
    double new_intercept = intercept;
    double new_r_squared = 0.0;

    // SGD update: for each row adjust coefficients and intercept
    for (int i = 0; i < n; ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "LinearRegression update")) {
            return;
        }
        double predicted = X.row(i).dot(new_coefficients) + new_intercept;
        double error = predicted - y(i);
        new_coefficients -= lr * error * X.row(i).transpose();
        if (fit_intercept) {
            new_intercept -= lr * error;
        }
    }

    // Recompute R-squared on the new batch
    VectorXd y_pred = X * new_coefficients;
    if (fit_intercept) {
        y_pred.array() += new_intercept;
    }
    double ss_res = (y - y_pred).squaredNorm();
    double y_mean = y.mean();
    double ss_tot = (y.array() - y_mean).square().sum();
    if (ss_tot > 1e-10) {
        new_r_squared = 1.0 - ss_res / ss_tot;
    } else {
        new_r_squared = (ss_res < 1e-10) ? 1.0 : 0.0;
    }

    coefficients = std::move(new_coefficients);
    intercept = new_intercept;
    r_squared = new_r_squared;
}

QoreHashNode* QoreLinearRegression::predictInternal(const RowVectorXd& point, ExceptionSink* xsink) const {
    if (point.size() != n_features) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    double prediction = point.dot(coefficients) + intercept;

    ReferenceHolder<QoreListNode> coef_list(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        coef_list->push(coefficients(j), xsink);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclLinearRegressionResult, xsink), xsink);
    rv->setKeyValue("prediction", prediction, xsink);
    rv->setKeyValue("coefficients", coef_list.release(), xsink);
    rv->setKeyValue("intercept", intercept, xsink);
    rv->setKeyValue("r_squared", r_squared, xsink);

    return rv.release();
}

QoreHashNode* QoreLinearRegression::predict(const RowVectorXd& point, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictLocked(lk, point, xsink);
}

QoreHashNode* QoreLinearRegression::predictLocked(const StateLock& lk,
    const RowVectorXd& point, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predict()");
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreLinearRegression::predictMatrix(const MatrixXd& X, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictMatrixLocked(lk, X, xsink);
}

QoreListNode* QoreLinearRegression::predictMatrixLocked(const StateLock& lk,
    const MatrixXd& X, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predictMatrix()");
        return nullptr;
    }

    if (X.cols() != n_features) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(X.cols()), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclLinearRegressionResult->getTypeInfo()), xsink);
    for (Eigen::Index i = 0; i < X.rows(); ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "LinearRegression predictMatrix")) {
            return nullptr;
        }
        RowVectorXd row = X.row(i);
        QoreHashNode* result = predictInternal(row, xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->push(result, xsink);
    }
    return rv.release();
}

QoreHashNode* QoreLinearRegression::getModelInfo(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> coef_list(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        coef_list->push(coefficients(j), xsink);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclLinearRegressionModelInfo, xsink), xsink);
    rv->setKeyValue("coefficients", coef_list.release(), xsink);
    rv->setKeyValue("intercept", intercept, xsink);
    rv->setKeyValue("r_squared", r_squared, xsink);
    rv->setKeyValue("n_features", static_cast<int64>(n_features), xsink);

    return rv.release();
}

QoreListNode* QoreLinearRegression::getCoefficients(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < n_features; ++j) {
        rv->push(coefficients(j), xsink);
    }
    return rv.release();
}

double QoreLinearRegression::getIntercept(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return 0.0;
    }
    return intercept;
}

double QoreLinearRegression::getRSquared(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return 0.0;
    }
    return r_squared;
}

QoreListNode* QoreLinearRegression::getFeatureMeans(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    if (!do_normalize) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model was not fitted with normalization; feature means are not available");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < feature_means.size(); ++j) {
        rv->push(feature_means(j), xsink);
    }
    return rv.release();
}

QoreListNode* QoreLinearRegression::getFeatureStds(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    if (!do_normalize) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "model was not fitted with normalization; feature standard deviations are not available");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int j = 0; j < feature_stds.size(); ++j) {
        rv->push(feature_stds(j), xsink);
    }
    return rv.release();
}

void QoreLinearRegression::fitSparse(const SparseMatrixXd& X, const VectorXd& y, ExceptionSink* xsink) {
    MLStateLock lk(mtx);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
            "X has %d rows but y has %d elements; they must match",
            static_cast<int>(X.rows()), static_cast<int>(y.size()));
        return;
    }

    // the new state is built aside and replaces the current one only when the fit succeeds
    int new_n_features = static_cast<int>(X.cols());
    VectorXd new_coefficients;
    double new_intercept = 0.0;
    double new_r_squared = 0.0;
    int n_samples = static_cast<int>(X.rows());

    // Note: normalization with sparse data is skipped (centering destroys sparsity)
    // Users should pre-normalize if needed

    double y_mean = 0.0;
    if (fit_intercept) {
        y_mean = y.mean();
    }

    // Form sparse normal equations: (X^T * X) * beta = X^T * y
    // with an intercept the equations are dense
    if (mlCheckMemory(sparseNormalBytes(X, fit_intercept), "LinearRegression sparse fit", xsink)) {
        return;
    }
    SparseMatrixXd XtX = (X.transpose() * X).pruned();
    VectorXd Xty = X.transpose() * y;

    if (fit_intercept) {
        // Compute X column means for intercept adjustment
        VectorXd col_sums = X.transpose() * VectorXd::Ones(n_samples);
        VectorXd X_mean = col_sums / n_samples;

        // Implicit centering via adjusted normal equations:
        // (X_c)^T (X_c) = X^T X - n * X_mean * X_mean^T
        // (X_c)^T y_c   = X^T y - n * X_mean * y_mean
        MatrixXd mean_outer = n_samples * X_mean * X_mean.transpose();
        // Convert XtX to dense for the adjustment (normal equations are p x p, typically small)
        MatrixXd XtX_dense = MatrixXd(XtX) - mean_outer;
        VectorXd Xty_adj = Xty - n_samples * X_mean * y_mean;

        // Solve dense normal equations (p x p system -- usually small)
        new_coefficients = XtX_dense.ldlt().solve(Xty_adj);
        new_intercept = y_mean - X_mean.dot(new_coefficients);
    } else {
        // Solve sparse system: X^T X * beta = X^T y
        Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> solver;
        // Need column-major for SimplicialLDLT
        Eigen::SparseMatrix<double> XtX_colmajor = XtX;
        if (mlCheckMemory(sparseFactorBytes(XtX_colmajor), "LinearRegression sparse fit", xsink)) {
            return;
        }
        solver.compute(XtX_colmajor);
        if (solver.info() != Eigen::Success) {
            xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
                "sparse LDLT decomposition failed");
            return;
        }
        new_coefficients = solver.solve(Xty);
        if (solver.info() != Eigen::Success) {
            xsink->raiseException("ML-LINEAR-REGRESSION-ERROR",
                "sparse LDLT solve failed");
            return;
        }
        new_intercept = 0.0;
    }

    // Compute R-squared: need y_pred = X * coefficients + intercept
    VectorXd y_pred = (X * new_coefficients).array() + new_intercept;
    double ss_res = (y - y_pred).squaredNorm();
    double ss_tot = (y.array() - y.mean()).square().sum();
    if (ss_tot > 1e-10) {
        new_r_squared = 1.0 - ss_res / ss_tot;
    } else {
        new_r_squared = (ss_res < 1e-10) ? 1.0 : 0.0;
    }

    n_features = new_n_features;
    coefficients = std::move(new_coefficients);
    intercept = new_intercept;
    r_squared = new_r_squared;
    fitted = true;
}

std::vector<uint8_t> QoreLinearRegression::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeBool(buf, fit_intercept);
    MLSerialization::writeBool(buf, do_normalize);
    // Model state
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeVector(buf, coefficients);
    MLSerialization::writeScalar(buf, intercept);
    MLSerialization::writeScalar(buf, r_squared);
    MLSerialization::writeVector(buf, feature_means);
    MLSerialization::writeVector(buf, feature_stds);
    MLSerialization::writeStringVector(buf, field_names);
    MLSerialization::writeString(buf, target_field);
    return buf;
}

QoreLinearRegression* QoreLinearRegression::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    bool fit_intercept = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool do_normalize = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd coefficients = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double intercept = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double r_squared = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd feature_means = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd feature_stds = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string target_field = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that fit() establishes (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "LinearRegression", xsink)
        || checkRange(n_features, 1, INT32_MAX, "LinearRegression", "the number of features", xsink)
        || checkSize(coefficients.size(), n_features, "LinearRegression", "the number of coefficients", xsink)
        || checkSize(feature_stds.size(), feature_means.size(), "LinearRegression",
            "the number of feature standard deviations", xsink)
        || (!do_normalize && checkSize(feature_means.size(), 0, "LinearRegression",
            "the number of feature means without normalization", xsink))) {
        return nullptr;
    }
    for (Eigen::Index i = 0; i < feature_stds.size(); ++i) {
        // a standard deviation is positive (a constant feature has 1)
        if (!(feature_stds(i) > 0.0)) {
            stateError(xsink, "LinearRegression", "a feature standard deviation must be positive");
            return nullptr;
        }
    }

    std::unique_ptr<QoreLinearRegression> obj(new QoreLinearRegression(fit_intercept, do_normalize));
    obj->n_features = n_features;
    obj->coefficients = std::move(coefficients);
    obj->intercept = intercept;
    obj->r_squared = r_squared;
    obj->feature_means = std::move(feature_means);
    obj->feature_stds = std::move(feature_stds);
    obj->field_names = std::move(field_names);
    obj->target_field = std::move(target_field);
    obj->fitted = true;
    return obj.release();
}
