/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    SVM.cpp

    Support Vector Machine implementation (simplified SMO)

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_SVM.h"
#include "ml_serialization.h"

#include <algorithm>
#include <cmath>
#include <set>

extern const TypedHashDecl* hashdeclSVMResult;

QoreSVM::QoreSVM(double C, const std::string& kernel, double gamma,
        int degree, double tol, int max_iter, int64_t seed)
    : C(C), kernel(kernel), gamma(gamma), degree(degree), tol(tol),
      max_iter(max_iter),
      rng(seed == 0 ? std::random_device{}() : (unsigned)seed) {
}

double QoreSVM::kernelFunc(const RowVectorXd& a, const RowVectorXd& b) const {
    if (kernel == "linear") {
        return a.dot(b);
    }
    if (kernel == "rbf") {
        double dist_sq = (a - b).squaredNorm();
        return std::exp(-gamma * dist_sq);
    }
    // Default: linear
    return a.dot(b);
}

QoreSVM::BinarySVM QoreSVM::trainBinary(const MatrixXd& X, const VectorXd& y,
        double pos_class, double neg_class, size_t held, ExceptionSink* xsink) {
    // Convert labels to +1/-1
    int n = (int)X.rows();
    VectorXd y_bin(n);
    for (int i = 0; i < n; ++i) {
        y_bin(i) = (y(i) == pos_class) ? 1.0 : -1.0;
    }

    // Simplified SMO (Platt 1998, simplified version)
    VectorXd alpha = VectorXd::Zero(n);
    double b = 0.0;

    // Precompute kernel matrix for small datasets (< 5000 samples)
    MatrixXd K;
    bool use_cache = (n <= 5000);
    if (use_cache) {
        if (mlCheckMemory(mlAddBytes(held, mlMatrixBytes(n, n)), "SVM kernel matrix", xsink)) {
            return BinarySVM();
        }
        K.resize(n, n);
        for (int i = 0; i < n; ++i) {
            for (int j = i; j < n; ++j) {
                double val = kernelFunc(X.row(i), X.row(j));
                K(i, j) = val;
                K(j, i) = val;
            }
        }
    }

    auto getK = [&](int i, int j) -> double {
        if (use_cache) {
            return K(i, j);
        }
        return kernelFunc(X.row(i), X.row(j));
    };

    // SMO main loop
    for (int iter = 0; iter < max_iter; ++iter) {
        if ((iter % 100) == 0 && iter > 0) {
            if (qore_check_cancel(xsink, "training SVM")) {
                return {};
            }
        }

        int num_changed = 0;
        for (int i = 0; i < n; ++i) {
            // Compute error for i
            double E_i = -y_bin(i);
            for (int k = 0; k < n; ++k) {
                if (alpha(k) > 0) {
                    E_i += alpha(k) * y_bin(k) * getK(k, i);
                }
            }
            E_i += b;
            E_i -= y_bin(i);  // E_i = f(x_i) - y_i where f(x) = sum(alpha*y*K) + b

            // Recompute: E_i = f(x_i) - y_i
            double f_i = b;
            for (int k = 0; k < n; ++k) {
                if (alpha(k) > 0) {
                    f_i += alpha(k) * y_bin(k) * getK(k, i);
                }
            }
            E_i = f_i - y_bin(i);

            // Check KKT violations
            if ((y_bin(i) * E_i < -tol && alpha(i) < C)
                    || (y_bin(i) * E_i > tol && alpha(i) > 0)) {
                // Select j randomly
                int j = i;
                std::uniform_int_distribution<int> dist(0, n - 2);
                j = dist(rng);
                if (j >= i) { ++j; }

                // Compute error for j
                double f_j = b;
                for (int k = 0; k < n; ++k) {
                    if (alpha(k) > 0) {
                        f_j += alpha(k) * y_bin(k) * getK(k, j);
                    }
                }
                double E_j = f_j - y_bin(j);

                double alpha_i_old = alpha(i);
                double alpha_j_old = alpha(j);

                // Compute bounds
                double L, H;
                if (y_bin(i) != y_bin(j)) {
                    L = std::max(0.0, alpha(j) - alpha(i));
                    H = std::min(C, C + alpha(j) - alpha(i));
                } else {
                    L = std::max(0.0, alpha(i) + alpha(j) - C);
                    H = std::min(C, alpha(i) + alpha(j));
                }
                if (L >= H) { continue; }

                double eta = 2.0 * getK(i, j) - getK(i, i) - getK(j, j);
                if (eta >= 0) { continue; }

                // Update alpha_j
                alpha(j) -= y_bin(j) * (E_i - E_j) / eta;
                alpha(j) = std::max(L, std::min(H, alpha(j)));

                if (std::abs(alpha(j) - alpha_j_old) < 1e-5) { continue; }

                // Update alpha_i
                alpha(i) += y_bin(i) * y_bin(j) * (alpha_j_old - alpha(j));

                // Update bias
                double b1 = b - E_i
                    - y_bin(i) * (alpha(i) - alpha_i_old) * getK(i, i)
                    - y_bin(j) * (alpha(j) - alpha_j_old) * getK(i, j);
                double b2 = b - E_j
                    - y_bin(i) * (alpha(i) - alpha_i_old) * getK(i, j)
                    - y_bin(j) * (alpha(j) - alpha_j_old) * getK(j, j);

                if (alpha(i) > 0 && alpha(i) < C) {
                    b = b1;
                } else if (alpha(j) > 0 && alpha(j) < C) {
                    b = b2;
                } else {
                    b = (b1 + b2) / 2.0;
                }

                ++num_changed;
            }
        }

        if (num_changed == 0) {
            break;  // converged
        }
    }

    // Extract support vectors (alpha > threshold)
    BinarySVM model;
    model.b = b;
    model.class_pos = pos_class;
    model.class_neg = neg_class;

    std::vector<int> sv_indices;
    for (int i = 0; i < n; ++i) {
        if (alpha(i) > 1e-7) {
            sv_indices.push_back(i);
        }
    }

    int n_sv = (int)sv_indices.size();
    model.support_X.resize(n_sv, n_features);
    model.support_y.resize(n_sv);
    model.support_alpha.resize(n_sv);
    for (int i = 0; i < n_sv; ++i) {
        model.support_X.row(i) = X.row(sv_indices[i]);
        model.support_y(i) = y_bin(sv_indices[i]);
        model.support_alpha(i) = alpha(sv_indices[i]);
    }

    return model;
}

double QoreSVM::predictBinary(const BinarySVM& model,
        const RowVectorXd& point) const {
    double decision = model.b;
    for (int i = 0; i < model.support_X.rows(); ++i) {
        decision += model.support_alpha(i) * model.support_y(i)
            * kernelFunc(model.support_X.row(i), point);
    }
    return decision;
}

void QoreSVM::fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names, const std::string* target) {
    MLStateLock lk(mtx);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-SVM-ERROR", "cannot fit on empty data");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-SVM-ERROR",
            "X has " QLLD " rows but y has " QLLD " elements",
            (int64)((int64_t)X.rows()), (int64)((int64_t)y.size()));
        return;
    }
    // class labels are predicted as integers
    for (Eigen::Index i = 0; i < y.size(); ++i) {
        if (std::isnan(y(i))) {
            xsink->raiseException("ML-SVM-ERROR", "the class label of row " QLLD " is not a number", (int64)i);
            return;
        }
        if (!(y(i) >= -9.0e18 && y(i) <= 9.0e18)) {
            xsink->raiseException("ML-SVM-ERROR",
                "the class label %g of row " QLLD " is outside the integer range", y(i), (int64)i);
            return;
        }
    }

    // the new state is built aside and replaces the current one only when the fit succeeds; training reads the
    // feature count, gamma and the random generator of the model, which are restored when the fit fails
    struct FitGuard {
        QoreSVM* svm;
        int n_features;
        double gamma;
        std::mt19937 rng;
        bool committed = false;

        ~FitGuard() {
            if (!committed) {
                svm->n_features = n_features;
                svm->gamma = gamma;
                svm->rng = rng;
            }
        }
    } guard{this, n_features, gamma, rng};

    n_features = (int)X.cols();

    // Auto-compute gamma if 0
    if (gamma <= 0) {
        gamma = 1.0 / n_features;
    }

    // Determine unique classes
    std::set<double> unique_classes;
    for (int64_t i = 0; i < y.size(); ++i) {
        unique_classes.insert(y(i));
    }
    std::vector<double> new_classes(unique_classes.begin(), unique_classes.end());
    int new_n_classes = (int)new_classes.size();

    std::vector<BinarySVM> new_models;

    if (new_n_classes == 2) {
        // Binary: single model
        new_models.push_back(trainBinary(X, y, new_classes[1], new_classes[0], 0, xsink));
        if (*xsink) { return; }
    } else {
        // Multiclass: one-vs-one; each sample can be a support vector of the models of all pairs of its class
        size_t held = 0;
        for (int i = 0; i < new_n_classes; ++i) {
            for (int j = i + 1; j < new_n_classes; ++j) {
                if (qore_check_cancel(xsink, "training SVM multiclass")) {
                    return;
                }
                // Extract samples for these two classes
                std::vector<int> indices;
                for (int64_t k = 0; k < y.size(); ++k) {
                    if (y(k) == new_classes[i] || y(k) == new_classes[j]) {
                        indices.push_back(k);
                    }
                }
                // the bytes of the models so far, and of the samples of this one and the model made of them
                size_t next = mlAddBytes(mlMatrixBytes(indices.size(), n_features + 2, 2), sizeof(BinarySVM));
                if (mlCheckMemory(mlAddBytes(held, next), "SVM fit", xsink)) {
                    return;
                }
                MatrixXd X_sub(indices.size(), n_features);
                VectorXd y_sub(indices.size());
                for (size_t k = 0; k < indices.size(); ++k) {
                    X_sub.row(k) = X.row(indices[k]);
                    y_sub(k) = y(indices[k]);
                }
                new_models.push_back(trainBinary(X_sub, y_sub, new_classes[j], new_classes[i], mlAddBytes(held, next),
                    xsink));
                if (*xsink) { return; }
                held = mlAddBytes(held, mlAddBytes(mlMatrixBytes(new_models.back().support_X.rows(), n_features + 2),
                    sizeof(BinarySVM)));
            }
        }
    }

    std::vector<std::string> new_names;
    std::string new_target;
    if (names) {
        new_names = *names;
    }
    if (target) {
        new_target = *target;
    }

    classes = std::move(new_classes);
    n_classes = new_n_classes;
    models = std::move(new_models);
    if (names) {
        field_names.swap(new_names);
    }
    if (target) {
        target_field.swap(new_target);
    }
    fitted = true;
    guard.committed = true;
}

QoreHashNode* QoreSVM::predictInternal(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    if (n_classes == 2) {
        double decision = predictBinary(models[0], point);
        int64_t predicted = (decision >= 0)
            ? (int64_t)models[0].class_pos : (int64_t)models[0].class_neg;
        double confidence = 1.0 / (1.0 + std::exp(-std::abs(decision)));

        ReferenceHolder<QoreHashNode> rv(
            new QoreHashNode(hashdeclSVMResult, xsink), xsink);
        rv->setKeyValue("predicted_class", (int64_t)predicted, xsink);
        rv->setKeyValue("decision_value", decision, xsink);
        rv->setKeyValue("confidence", confidence, xsink);
        return rv.release();
    }

    // Multiclass: one-vs-one voting
    std::vector<int> votes(n_classes, 0);
    int model_idx = 0;
    for (int i = 0; i < n_classes; ++i) {
        for (int j = i + 1; j < n_classes; ++j) {
            double decision = predictBinary(models[model_idx], point);
            if (decision >= 0) {
                votes[j]++;
            } else {
                votes[i]++;
            }
            ++model_idx;
        }
    }

    int best = 0;
    for (int i = 1; i < n_classes; ++i) {
        if (votes[i] > votes[best]) { best = i; }
    }

    ReferenceHolder<QoreHashNode> rv(
        new QoreHashNode(hashdeclSVMResult, xsink), xsink);
    rv->setKeyValue("predicted_class", (int64_t)classes[best], xsink);
    rv->setKeyValue("decision_value", 0.0, xsink);
    rv->setKeyValue("confidence", (double)votes[best] / ((double)n_classes * (n_classes - 1) / 2.0),
        xsink);
    return rv.release();
}

QoreHashNode* QoreSVM::predict(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictLocked(lk, point, xsink);
}

QoreHashNode* QoreSVM::predictLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-SVM-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-SVM-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreSVM::predictMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-SVM-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-SVM-ERROR",
            "input has " QLLD " features, expected %d", (int64)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclSVMResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with SVM")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreSVM::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeScalar(buf, C);
    MLSerialization::writeString(buf, kernel);
    MLSerialization::writeScalar(buf, gamma);
    MLSerialization::writeInt32(buf, degree);
    MLSerialization::writeScalar(buf, tol);
    MLSerialization::writeInt32(buf, max_iter);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, n_classes);
    MLSerialization::writeInt32(buf, (int32_t)classes.size());
    for (double c : classes) {
        MLSerialization::writeScalar(buf, c);
    }
    MLSerialization::writeStringVector(buf, field_names);
    MLSerialization::writeString(buf, target_field);
    MLSerialization::writeInt32(buf, (int32_t)models.size());
    for (const auto& m : models) {
        MLSerialization::writeScalar(buf, m.b);
        MLSerialization::writeScalar(buf, m.class_pos);
        MLSerialization::writeScalar(buf, m.class_neg);
        MLSerialization::writeMatrix(buf, m.support_X);
        MLSerialization::writeVector(buf, m.support_y);
        MLSerialization::writeVector(buf, m.support_alpha);
    }
    return buf;
}

QoreSVM* QoreSVM::deserializeState(const uint8_t* data, size_t len,
        ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    double C = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string kernel = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double gamma = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int degree = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double tol = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int max_iter = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_classes = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int ncl = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    // each class takes a double
    if (MLSerialization::checkRange(ncl, 0, remaining / sizeof(double), "SVM", "the number of classes", xsink)) {
        return nullptr;
    }
    std::vector<double> classes(ncl);
    for (int i = 0; i < ncl; ++i) {
        classes[i] = MLSerialization::readScalar(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
    }
    auto fnames = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string tf = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int nm = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    // each binary model takes at least 3 doubles, the dimensions of a matrix and the sizes of 2 vectors
    if (MLSerialization::checkRange(nm, 0, remaining / (3 * sizeof(double) + 4 * sizeof(int32_t)), "SVM",
            "the number of binary models", xsink)) {
        return nullptr;
    }
    std::vector<BinarySVM> models(nm);
    for (int i = 0; i < nm; ++i) {
        models[i].b = MLSerialization::readScalar(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        models[i].class_pos = MLSerialization::readScalar(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        models[i].class_neg = MLSerialization::readScalar(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        models[i].support_X = MLSerialization::readMatrix(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        models[i].support_y = MLSerialization::readVector(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        models[i].support_alpha = MLSerialization::readVector(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
    }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "SVM", xsink)
        || checkOneOf(kernel, {"linear", "rbf"}, "SVM", "kernel", xsink)
        || (C <= 0.0 && stateError(xsink, "SVM", "C must be > 0"))
        // fit() replaces a gamma <= 0 with 1 / the number of features
        || (gamma <= 0.0 && stateError(xsink, "SVM", "gamma must be > 0"))
        || checkRange(n_features, 1, INT32_MAX, "SVM", "the number of features", xsink)
        || checkRange(n_classes, 1, INT32_MAX, "SVM", "n_classes", xsink)
        || checkSize(ncl, n_classes, "SVM", "the number of classes", xsink)
        // one binary model per pair of classes
        || checkSize(nm, (int64_t)n_classes * (n_classes - 1) / 2, "SVM", "the number of binary models", xsink)) {
        return nullptr;
    }
    for (int i = 0; i < ncl; ++i) {
        // class labels are converted to integers
        if (checkValueRange(classes[i], -9.0e18, 9.0e18, "SVM", "a class label", xsink)) {
            return nullptr;
        }
        // the classes are the distinct labels in ascending order
        if (i && !(classes[i - 1] < classes[i])) {
            stateError(xsink, "SVM", "the classes must be distinct and in ascending order");
            return nullptr;
        }
    }
    int model_idx = 0;
    for (int i = 0; i < n_classes; ++i) {
        for (int j = i + 1; j < n_classes; ++j) {
            const BinarySVM& m = models[model_idx++];
            Eigen::Index n_sv = m.support_X.rows();
            // the binary model of classes i < j separates class j (positive) from class i (negative)
            if (m.class_pos != classes[j] || m.class_neg != classes[i]) {
                stateError(xsink, "SVM", "the classes of binary model %d must be those of its class pair",
                    model_idx - 1);
                return nullptr;
            }
            if (checkSize(m.support_X.cols(), n_features, "SVM", "the number of support vector columns", xsink)
                || checkSize(m.support_y.size(), n_sv, "SVM", "the number of support vector labels", xsink)
                || checkSize(m.support_alpha.size(), n_sv, "SVM", "the number of support vector weights",
                    xsink)) {
                return nullptr;
            }
        }
    }

    auto* svm = new QoreSVM(C, kernel, gamma, degree, tol, max_iter, 42);
    svm->n_features = n_features;
    svm->n_classes = n_classes;
    svm->classes = std::move(classes);
    svm->field_names = std::move(fnames);
    svm->target_field = std::move(tf);
    svm->models = std::move(models);
    svm->fitted = true;
    return svm;
}
