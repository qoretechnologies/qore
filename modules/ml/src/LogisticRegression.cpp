/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    LogisticRegression.cpp

    Qore ml module - LogisticRegression implementation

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

#include "QC_LogisticRegression.h"
#include "ml_serialization.h"

#include <LBFGS.h>

#include <algorithm>
#include <set>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclLogisticRegressionResult;

QoreLogisticRegression::QoreLogisticRegression(double learning_rate, int max_iterations,
    double tolerance, double regularization, const std::string& penalty, bool fit_intercept)
    : learning_rate(learning_rate), max_iterations(max_iterations), tolerance(tolerance),
      regularization(regularization), penalty(penalty), fit_intercept(fit_intercept) {
}

double QoreLogisticRegression::sigmoid(double z) const {
    // Clamp to avoid overflow in exp()
    if (z > 500.0) {
        z = 500.0;
    } else if (z < -500.0) {
        z = -500.0;
    }
    return 1.0 / (1.0 + std::exp(-z));
}

VectorXd QoreLogisticRegression::softmax(const VectorXd& z) const {
    // Subtract max for numerical stability
    double max_z = z.maxCoeff();
    VectorXd exp_z = (z.array() - max_z).exp();
    double sum = exp_z.sum();
    if (sum <= 0.0) {
        // Fallback: uniform probabilities
        return VectorXd::Constant(z.size(), 1.0 / z.size());
    }
    return exp_z / sum;
}

// raises an exception and returns -1 if a class label is not a number, else returns 0
static int checkLabels(const VectorXd& y, ExceptionSink* xsink) {
    if (y.hasNaN()) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR", "a class label that is not a number is not supported");
        return -1;
    }
    return 0;
}

void QoreLogisticRegression::fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names, const std::string* target) {
    StateLock lk(*this);
    fitLocked(lk, X, y, xsink, names, target);
}

void QoreLogisticRegression::fitLocked(const StateLock& lk, const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names, const std::string* target) {
    assert(&lk.model == this);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "X has %d rows but y has %d elements; they must match",
            static_cast<int>(X.rows()), static_cast<int>(y.size()));
        return;
    }
    if (checkLabels(y, xsink)) {
        return;
    }

    int n_samples = static_cast<int>(X.rows());
    // the new state is built aside and replaces the current one only when the fit succeeds
    int new_n_features = static_cast<int>(X.cols());

    // Extract unique sorted classes from y
    std::set<double> class_set;
    for (int i = 0; i < n_samples; ++i) {
        class_set.insert(y(i));
    }
    std::vector<double> new_classes(class_set.begin(), class_set.end());
    int n_classes = static_cast<int>(new_classes.size());

    if (n_classes < 2) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "need at least 2 distinct classes for classification; found %d", n_classes);
        return;
    }

    bool new_is_binary = (n_classes == 2);

    // Number of weight vectors: 1 for binary, n_classes for OvR multiclass
    int n_models = new_is_binary ? 1 : n_classes;
    MatrixXd new_weights = MatrixXd::Zero(n_models, new_n_features);
    VectorXd new_intercepts = VectorXd::Zero(n_models);

    // For binary classification: map classes[0] -> 0, classes[1] -> 1
    // For multiclass OvR: for each class c, create binary target (1 if class == c, 0 otherwise)

    for (int m = 0; m < n_models; ++m) {
        // Create binary target vector for this model
        VectorXd y_binary(n_samples);
        if (new_is_binary) {
            for (int i = 0; i < n_samples; ++i) {
                y_binary(i) = (y(i) == new_classes[1]) ? 1.0 : 0.0;
            }
        } else {
            for (int i = 0; i < n_samples; ++i) {
                y_binary(i) = (y(i) == new_classes[m]) ? 1.0 : 0.0;
            }
        }

        // L-BFGS quasi-Newton optimizer for each binary classifier
        int n_params = fit_intercept ? new_n_features + 1 : new_n_features;
        VectorXd params = VectorXd::Zero(n_params);

        auto objective = [&](const VectorXd& x, VectorXd& grad) -> double {
            RowVectorXd w_local = x.head(new_n_features).transpose();
            double b_local = fit_intercept ? x(new_n_features) : 0.0;

            // Forward pass: sigmoid(X * w^T + b)
            VectorXd z = (X * w_local.transpose()).array() + b_local;
            VectorXd predictions(n_samples);
            for (int i = 0; i < n_samples; ++i) {
                predictions(i) = sigmoid(z(i));
            }

            // Log-loss: -(1/n) * sum(y*log(p) + (1-y)*log(1-p))
            double loss = 0.0;
            for (int i = 0; i < n_samples; ++i) {
                double p = std::clamp(predictions(i), 1e-15, 1.0 - 1e-15);
                loss -= y_binary(i) * std::log(p) + (1.0 - y_binary(i)) * std::log(1.0 - p);
            }
            loss /= n_samples;

            // L2 regularization
            if (penalty == "l2") {
                loss += 0.5 * regularization * w_local.squaredNorm();
            }

            // Gradient
            VectorXd error = predictions - y_binary;
            VectorXd grad_w = X.transpose() * error / n_samples;
            if (penalty == "l2") {
                grad_w += regularization * w_local.transpose();
            }
            grad.head(new_n_features) = grad_w;
            if (fit_intercept) {
                grad(new_n_features) = error.mean();
            }

            return loss;
        };

        LBFGSpp::LBFGSParam<double> lbfgs_params;
        lbfgs_params.max_iterations = max_iterations;
        lbfgs_params.epsilon = tolerance;
        lbfgs_params.m = 10;

        LBFGSpp::LBFGSSolver<double> lbfgs_solver(lbfgs_params);
        double final_loss;
        try {
            lbfgs_solver.minimize(objective, params, final_loss);
        } catch (const std::bad_alloc&) {
            xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
                "not enough memory to fit the model to data of this size");
            return;
        } catch (const std::exception&) {
            // L-BFGS may throw on convergence issues; use current params
        }

        new_weights.row(m) = params.head(new_n_features).transpose();
        new_intercepts(m) = fit_intercept ? params(new_n_features) : 0.0;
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
    classes = std::move(new_classes);
    is_binary = new_is_binary;
    weights = std::move(new_weights);
    intercepts = std::move(new_intercepts);
    if (names) {
        field_names.swap(new_names);
    }
    if (target) {
        target_field.swap(new_target);
    }
    fitted = true;
}

void QoreLogisticRegression::fitSparse(const SparseMatrixXd& X, const VectorXd& y, ExceptionSink* xsink) {
    MLStateLock lk(mtx);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "X has %d rows but y has %d elements; they must match",
            static_cast<int>(X.rows()), static_cast<int>(y.size()));
        return;
    }
    if (checkLabels(y, xsink)) {
        return;
    }

    int n_samples = static_cast<int>(X.rows());
    // the new state is built aside and replaces the current one only when the fit succeeds
    int new_n_features = static_cast<int>(X.cols());

    // Extract unique sorted classes from y
    std::set<double> class_set;
    for (int i = 0; i < n_samples; ++i) {
        class_set.insert(y(i));
    }
    std::vector<double> new_classes(class_set.begin(), class_set.end());
    int n_classes = static_cast<int>(new_classes.size());

    if (n_classes < 2) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "need at least 2 distinct classes for classification; found %d", n_classes);
        return;
    }

    bool new_is_binary = (n_classes == 2);

    // Number of weight vectors: 1 for binary, n_classes for OvR multiclass
    int n_models = new_is_binary ? 1 : n_classes;
    // the number of features is an argument of the sparse matrix: the weights of the models, and the weights, their
    // previous values and the gradient of the model that is fitted
    if (mlCheckMemory(mlMatrixBytes(static_cast<int64_t>(n_models) + 4, new_n_features),
            "LogisticRegression sparse fit", xsink)) {
        return;
    }
    MatrixXd new_weights = MatrixXd::Zero(n_models, new_n_features);
    VectorXd new_intercepts = VectorXd::Zero(n_models);

    // Note: normalization with sparse data is skipped (centering destroys sparsity)

    for (int m = 0; m < n_models; ++m) {
        // Create binary target vector for this model
        VectorXd y_binary(n_samples);
        if (new_is_binary) {
            for (int i = 0; i < n_samples; ++i) {
                y_binary(i) = (y(i) == new_classes[1]) ? 1.0 : 0.0;
            }
        } else {
            for (int i = 0; i < n_samples; ++i) {
                y_binary(i) = (y(i) == new_classes[m]) ? 1.0 : 0.0;
            }
        }

        // Gradient descent for this binary classifier
        RowVectorXd w = RowVectorXd::Zero(new_n_features);
        double b = 0.0;

        for (int iter = 0; iter < max_iterations; ++iter) {
            if (qore_check_cancel(xsink, "LogisticRegression fitSparse")) {
                return;
            }

            // Compute predictions: sigmoid(X * w^T + b)
            // Sparse * dense = dense (efficient via Eigen overloads)
            VectorXd z = (X * w.transpose()).array() + b;
            VectorXd predictions(n_samples);
            for (int i = 0; i < n_samples; ++i) {
                predictions(i) = sigmoid(z(i));
            }

            // Compute error
            VectorXd error = predictions - y_binary;

            // Compute gradients
            // gradient_w = (1/n) * X^T * error + regularization * w (for L2)
            // Sparse^T * dense = dense (efficient via Eigen overloads)
            RowVectorXd gradient_w = (X.transpose() * error).transpose() / n_samples;
            if (penalty == "l2") {
                gradient_w += regularization * w;
            }

            double gradient_b = 0.0;
            if (fit_intercept) {
                gradient_b = error.mean();
            }

            // Update weights
            RowVectorXd old_w = w;
            w -= learning_rate * gradient_w;
            if (fit_intercept) {
                b -= learning_rate * gradient_b;
            }

            // Check convergence: max absolute weight change
            double max_change = (w - old_w).array().abs().maxCoeff();
            if (max_change < tolerance) {
                break;
            }
        }

        new_weights.row(m) = w;
        new_intercepts(m) = b;
    }

    n_features = new_n_features;
    classes = std::move(new_classes);
    is_binary = new_is_binary;
    weights = std::move(new_weights);
    intercepts = std::move(new_intercepts);
    fitted = true;
}

void QoreLogisticRegression::update(const MatrixXd& X, const VectorXd& y,
    double lr, ExceptionSink* xsink) {
    StateLock lk(*this);
    updateLocked(lk, X, y, lr, xsink);
}

void QoreLogisticRegression::updateLocked(const StateLock& lk, const MatrixXd& X, const VectorXd& y,
    double lr, ExceptionSink* xsink) {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before update()");
        return;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(X.cols()), n_features);
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "X has %d rows but y has %d elements; they must match",
            static_cast<int>(X.rows()), static_cast<int>(y.size()));
        return;
    }
    if (X.rows() == 0) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "cannot update on empty data");
        return;
    }

    // Verify y contains only known classes
    for (Eigen::Index i = 0; i < y.size(); ++i) {
        bool found = false;
        for (size_t c = 0; c < classes.size(); ++c) {
            if (y(i) == classes[c]) {
                found = true;
                break;
            }
        }
        if (!found) {
            xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
                "target value %f at index %d is not a known class from training",
                y(i), static_cast<int>(i));
            return;
        }
    }

    if (qore_check_cancel(xsink, "LogisticRegression update")) {
        return;
    }

    int n_samples = static_cast<int>(X.rows());
    int n_models = is_binary ? 1 : static_cast<int>(classes.size());

    // the update is applied to a copy that replaces the model only when every class is updated
    MatrixXd new_weights = weights;
    VectorXd new_intercepts = intercepts;

    for (int m = 0; m < n_models; ++m) {
        // Create binary target vector for this model
        VectorXd y_binary(n_samples);
        if (is_binary) {
            for (int i = 0; i < n_samples; ++i) {
                y_binary(i) = (y(i) == classes[1]) ? 1.0 : 0.0;
            }
        } else {
            for (int i = 0; i < n_samples; ++i) {
                y_binary(i) = (y(i) == classes[m]) ? 1.0 : 0.0;
            }
        }

        // Compute predictions: sigmoid(X * w^T + b)
        RowVectorXd w = new_weights.row(m);
        double b = new_intercepts(m);

        VectorXd z = (X * w.transpose()).array() + b;
        VectorXd predictions(n_samples);
        for (int i = 0; i < n_samples; ++i) {
            predictions(i) = sigmoid(z(i));
        }

        // Compute error and gradient
        VectorXd error = predictions - y_binary;
        RowVectorXd gradient_w = (X.transpose() * error).transpose() / n_samples;
        if (penalty == "l2") {
            gradient_w += regularization * w;
        }

        double gradient_b = 0.0;
        if (fit_intercept) {
            gradient_b = error.mean();
        }

        // Update weights
        new_weights.row(m) -= lr * gradient_w;
        if (fit_intercept) {
            new_intercepts(m) -= lr * gradient_b;
        }
    }

    weights = std::move(new_weights);
    intercepts = std::move(new_intercepts);
}

QoreHashNode* QoreLogisticRegression::predictInternal(const RowVectorXd& point,
    ExceptionSink* xsink) const {
    if (point.size() != n_features) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    int n_classes = static_cast<int>(classes.size());
    VectorXd probabilities(n_classes);

    if (is_binary) {
        double z = point.dot(weights.row(0).transpose()) + intercepts(0);
        double p1 = sigmoid(z);
        probabilities(0) = 1.0 - p1;
        probabilities(1) = p1;
    } else {
        // Compute raw scores for each class
        VectorXd scores(n_classes);
        for (int c = 0; c < n_classes; ++c) {
            scores(c) = point.dot(weights.row(c).transpose()) + intercepts(c);
        }
        // Apply softmax to get probabilities
        probabilities = softmax(scores);
    }

    // Find class with highest probability
    int best_class = 0;
    double max_prob = probabilities(0);
    for (int c = 1; c < n_classes; ++c) {
        if (probabilities(c) > max_prob) {
            max_prob = probabilities(c);
            best_class = c;
        }
    }

    // Build result hash
    ReferenceHolder<QoreListNode> prob_list(new QoreListNode(floatTypeInfo), xsink);
    for (int c = 0; c < n_classes; ++c) {
        prob_list->push(probabilities(c), xsink);
    }

    ReferenceHolder<QoreListNode> class_list(new QoreListNode(floatTypeInfo), xsink);
    for (int c = 0; c < n_classes; ++c) {
        class_list->push(classes[c], xsink);
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclLogisticRegressionResult, xsink), xsink);
    rv->setKeyValue("predicted_class", classes[best_class], xsink);
    rv->setKeyValue("max_probability", max_prob, xsink);
    rv->setKeyValue("probabilities", prob_list.release(), xsink);
    rv->setKeyValue("classes", class_list.release(), xsink);

    return rv.release();
}

QoreHashNode* QoreLogisticRegression::predict(const RowVectorXd& point,
    ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictLocked(lk, point, xsink);
}

QoreHashNode* QoreLogisticRegression::predictLocked(const StateLock& lk, const RowVectorXd& point,
    ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predict()");
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreLogisticRegression::predictMatrix(const MatrixXd& X,
    ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictMatrixLocked(lk, X, xsink);
}

QoreListNode* QoreLogisticRegression::predictMatrixLocked(const StateLock& lk, const MatrixXd& X,
    ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predictMatrix()");
        return nullptr;
    }

    if (X.cols() != n_features) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(X.cols()), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclLogisticRegressionResult->getTypeInfo()), xsink);
    for (Eigen::Index i = 0; i < X.rows(); ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "LogisticRegression predictMatrix")) {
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

QoreListNode* QoreLogisticRegression::getWeights(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (Eigen::Index i = 0; i < weights.rows(); ++i) {
        ReferenceHolder<QoreListNode> row(new QoreListNode(autoTypeInfo), xsink);
        for (Eigen::Index j = 0; j < weights.cols(); ++j) {
            row->push(weights(i, j), xsink);
        }
        rv->push(row.release(), xsink);
    }
    return rv.release();
}

QoreListNode* QoreLogisticRegression::getIntercepts(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (Eigen::Index j = 0; j < intercepts.size(); ++j) {
        rv->push(intercepts(j), xsink);
    }
    return rv.release();
}

QoreListNode* QoreLogisticRegression::getClasses(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-LOGISTIC-REGRESSION-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < classes.size(); ++i) {
        rv->push(classes[i], xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreLogisticRegression::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeScalar(buf, learning_rate);
    MLSerialization::writeInt32(buf, max_iterations);
    MLSerialization::writeScalar(buf, tolerance);
    MLSerialization::writeScalar(buf, regularization);
    MLSerialization::writeString(buf, penalty);
    MLSerialization::writeBool(buf, fit_intercept);
    // Model state
    MLSerialization::writeMatrix(buf, weights);
    MLSerialization::writeVector(buf, intercepts);
    MLSerialization::writeDoubleVector(buf, classes);
    MLSerialization::writeBool(buf, is_binary);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeStringVector(buf, field_names);
    MLSerialization::writeString(buf, target_field);
    return buf;
}

QoreLogisticRegression* QoreLogisticRegression::deserializeState(const uint8_t* data,
    size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    double learning_rate = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t max_iterations = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double tolerance = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double regularization = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string penalty = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool fit_intercept = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    MatrixXd weights = MLSerialization::readMatrix(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    VectorXd intercepts = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> classes = MLSerialization::readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool is_binary = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string target_field = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    const char* model = "LogisticRegression";
    int64_t n_classes = classes.size();
    if (checkEnd(remaining, model, xsink)
        || (learning_rate <= 0.0 && stateError(xsink, model, "learning_rate must be > 0"))
        || checkRange(max_iterations, 1, INT32_MAX, model, "max_iterations", xsink)
        || (tolerance < 0.0 && stateError(xsink, model, "tolerance must be >= 0"))
        || (regularization < 0.0 && stateError(xsink, model, "regularization must be >= 0"))
        || checkOneOf(penalty, {"l2", "none"}, model, "penalty", xsink)
        || checkRange(n_features, 1, INT32_MAX, model, "the number of features", xsink)
        || checkRange(n_classes, 2, INT32_MAX, model, "the number of classes", xsink)
        || (is_binary != (n_classes == 2)
            && stateError(xsink, model, "the binary flag must be set exactly when there are 2 classes"))
        || checkSize(weights.rows(), is_binary ? 1 : n_classes, model, "the number of weight rows", xsink)
        || checkSize(weights.cols(), n_features, model, "the number of weight columns", xsink)
        || checkSize(intercepts.size(), weights.rows(), model, "the number of intercepts", xsink)) {
        return nullptr;
    }
    for (int64_t i = 1; i < n_classes; ++i) {
        // the classes are the distinct labels in ascending order
        if (!(classes[i - 1] < classes[i])) {
            stateError(xsink, model, "the classes must be distinct and in ascending order");
            return nullptr;
        }
    }

    std::unique_ptr<QoreLogisticRegression> obj(new QoreLogisticRegression(
        learning_rate, max_iterations, tolerance, regularization, penalty, fit_intercept));
    obj->weights = std::move(weights);
    obj->intercepts = std::move(intercepts);
    obj->classes = std::move(classes);
    obj->is_binary = is_binary;
    obj->n_features = n_features;
    obj->field_names = std::move(field_names);
    obj->target_field = std::move(target_field);
    obj->fitted = true;
    return obj.release();
}
