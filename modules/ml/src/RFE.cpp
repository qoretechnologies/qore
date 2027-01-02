/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    RFE.cpp

    RecursiveFeatureElimination implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_RFE.h"
#include "ml_serialization.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <numeric>
#include <set>

QoreRFE::QoreRFE(int n_features_to_select, int step)
    : n_features_to_select(n_features_to_select), step(step) {
}

int QoreRFE::computeFit(const MatrixXd& X, const VectorXd& y, FitState& st, ExceptionSink* xsink) const {
    try {
        return computeFitIntern(X, y, st, xsink);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-RFE-ERROR", "not enough memory to fit " QLLD " rows of " QLLD " features",
            (int64)X.rows(), (int64)X.cols());
        return -1;
    }
}

int QoreRFE::computeFitIntern(const MatrixXd& X, const VectorXd& y, FitState& st, ExceptionSink* xsink) const {
    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-RFE-ERROR", "cannot fit on empty data");
        return -1;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-RFE-ERROR",
            "X has %d rows but y has %d elements", (int)X.rows(), (int)y.size());
        return -1;
    }

    // the new state is built aside and kept only when the fit completes
    int nf = (int)X.cols();
    int target_k = std::min(n_features_to_select, nf);
    if (target_k < 1) {
        target_k = 1;
    }

    // Initialize: all features active
    std::vector<bool> active(nf, true);
    std::vector<int> new_ranking(nf, 1);  // All start at rank 1
    int n_active = nf;
    int round = 0;

    // Determine task type from target values
    std::string task = "classification";
    bool all_integer = true;
    for (int64_t i = 0; i < y.size(); ++i) {
        if (y(i) != std::floor(y(i))) {
            all_integer = false;
            break;
        }
    }
    if (!all_integer) {
        task = "regression";
    }

    // the trees are fit on the index of each class label in the sorted distinct labels, which keeps the partition
    // and the order of the classes for labels of any magnitude
    VectorXd y_fit;
    std::vector<double> class_labels;
    if (task == "classification") {
        std::set<double> unique_classes(y.data(), y.data() + y.size());
        class_labels.assign(unique_classes.begin(), unique_classes.end());
        y_fit.resize(y.size());
        for (int64_t i = 0; i < y.size(); ++i) {
            y_fit(i) = (double)(std::lower_bound(class_labels.begin(), class_labels.end(), y(i))
                - class_labels.begin());
        }
    }
    const VectorXd& y_tree = task == "classification" ? y_fit : y;

    // Iteratively eliminate features
    while (n_active > target_k) {
        // Build reduced matrix with only active features
        std::vector<int> active_indices;
        active_indices.reserve(n_active);
        for (int f = 0; f < nf; ++f) {
            if (active[f]) {
                active_indices.push_back(f);
            }
        }

        MatrixXd X_reduced(X.rows(), n_active);
        for (int c = 0; c < n_active; ++c) {
            X_reduced.col(c) = X.col(active_indices[c]);
        }

        // Train a decision tree on the reduced features, of at most five levels
        if (mlCheckMemory(FlatTree::getFitBytes(X.rows(), 5, class_labels.size()), "RFE fit", xsink)) {
            return -1;
        }
        FlatTree tree;
        tree.n_features = n_active;

        // Detect classes for classification
        if (task == "classification") {
            tree.n_classes = (int)class_labels.size();
            tree.classes.resize(class_labels.size());
            std::iota(tree.classes.begin(), tree.classes.end(), 0.0);
        } else {
            tree.n_classes = 0;
        }

        // Create sample indices (all samples)
        std::vector<int> sample_indices(X.rows());
        std::iota(sample_indices.begin(), sample_indices.end(), 0);

        // Fit with moderate depth to get meaningful importances
        std::mt19937 rng(42 + round);
        tree.fit(X_reduced, y_tree, 5, 2, 1,
            task == "classification" ? "gini" : "mse",
            task, rng, nullptr, &sample_indices);

        // Get feature importances
        VectorXd importances = tree.featureImportances();

        // Determine how many to remove this round
        int n_to_remove = std::min(step, n_active - target_k);

        // Find the n_to_remove features with lowest importance; an importance that is not a number is ordered
        // first
        std::vector<int> sorted_by_importance(n_active);
        std::iota(sorted_by_importance.begin(), sorted_by_importance.end(), 0);
        std::sort(sorted_by_importance.begin(), sorted_by_importance.end(),
            [&importances](int a, int b) {
                return std::isnan(importances(a)) ? !std::isnan(importances(b))
                    : (!std::isnan(importances(b)) && importances(a) < importances(b));
            });

        ++round;
        for (int r = 0; r < n_to_remove; ++r) {
            int reduced_idx = sorted_by_importance[r];
            int original_idx = active_indices[reduced_idx];
            active[original_idx] = false;
            new_ranking[original_idx] = round + 1;  // Higher rank = eliminated earlier
        }
        n_active -= n_to_remove;
    }

    // Surviving features get rank 1
    std::vector<bool> new_support(nf, false);
    int new_selected = 0;
    for (int f = 0; f < nf; ++f) {
        if (active[f]) {
            new_support[f] = true;
            new_ranking[f] = 1;
            ++new_selected;
        }
    }

    st.n_features = nf;
    st.ranking = std::move(new_ranking);
    st.support = std::move(new_support);
    st.n_selected = new_selected;
    return 0;
}

MatrixXd QoreRFE::selectColumns(const MatrixXd& X, const std::vector<bool>& support, int n_selected) {
    MatrixXd result(X.rows(), n_selected);
    int col = 0;
    for (size_t f = 0; f < support.size(); ++f) {
        if (support[f]) {
            result.col(col) = X.col(f);
            ++col;
        }
    }
    return result;
}

void QoreRFE::commit(FitState& st) {
    n_features = st.n_features;
    ranking = std::move(st.ranking);
    support = std::move(st.support);
    n_selected = st.n_selected;
    fitted = true;
}

void QoreRFE::fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink) {
    MLStateLock lk(mtx);

    // the new state is computed aside and kept only when the fit succeeds
    FitState st;
    if (computeFit(X, y, st, xsink)) {
        return;
    }
    commit(st);
}

MatrixXd QoreRFE::transform(const MatrixXd& X, ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-RFE-ERROR", "selector has not been fitted");
        return MatrixXd();
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-RFE-ERROR",
            "input has " QLLD " features, expected %d", (int64)X.cols(), n_features);
        return MatrixXd();
    }

    try {
        return selectColumns(X, support, n_selected);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-RFE-ERROR", "not enough memory to transform " QLLD " rows", (int64)X.rows());
        return MatrixXd();
    }
}

MatrixXd QoreRFE::fitTransform(const MatrixXd& X, const VectorXd& y,
    ExceptionSink* xsink) {
    MLStateLock lk(mtx);

    // the fit and the transform are made under one lock, and the new state is kept only when both succeed
    FitState st;
    if (computeFit(X, y, st, xsink)) {
        return MatrixXd();
    }
    MatrixXd result;
    try {
        result = selectColumns(X, st.support, st.n_selected);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-RFE-ERROR", "not enough memory to transform " QLLD " rows", (int64)X.rows());
        return MatrixXd();
    }
    commit(st);
    return result;
}

QoreListNode* QoreRFE::getSupport(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-RFE-ERROR", "not fitted");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> result(new QoreListNode(autoTypeInfo), xsink);
    for (int f = 0; f < n_features; ++f) {
        result->push((bool)support[f], xsink);
    }
    return result.release();
}

QoreListNode* QoreRFE::getRanking(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-RFE-ERROR", "not fitted");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> result(new QoreListNode(bigIntTypeInfo), xsink);
    for (int f = 0; f < n_features; ++f) {
        result->push((int64_t)ranking[f], xsink);
    }
    return result.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreRFE::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeInt32(buf, n_features_to_select);
    MLSerialization::writeInt32(buf, step);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, n_selected);
    MLSerialization::writeInt32(buf, (int32_t)support.size());
    for (bool s : support) {
        MLSerialization::writeInt32(buf, s ? 1 : 0);
    }
    MLSerialization::writeInt32(buf, (int32_t)ranking.size());
    for (int r : ranking) {
        MLSerialization::writeInt32(buf, r);
    }
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreRFE* QoreRFE::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int nfts = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int st = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int nf = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int ns = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    // the support mask and the ranking are each written as a 32-bit count and one 32-bit value per feature
    std::vector<int> sup_flags = MLSerialization::readIntVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<int> rnk = MLSerialization::readIntVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    auto fnames = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "RFE", xsink)
        || checkRange(nfts, 1, INT32_MAX, "RFE", "n_features_to_select", xsink)
        || checkRange(st, 1, INT32_MAX, "RFE", "step", xsink)
        || checkRange(nf, 1, INT32_MAX, "RFE", "the number of features", xsink)
        || checkSize(sup_flags.size(), nf, "RFE", "the size of the support mask", xsink)
        || checkSize(rnk.size(), nf, "RFE", "the size of the ranking", xsink)) {
        return nullptr;
    }
    std::vector<bool> sup(nf);
    int n_supported = 0;
    for (int i = 0; i < nf; ++i) {
        if (checkRange(sup_flags[i], 0, 1, "RFE", "a support flag", xsink)
            // a selected feature has rank 1, a feature eliminated in elimination round r has rank r + 1
            || (sup_flags[i] ? checkSize(rnk[i], 1, "RFE", "the rank of a selected feature", xsink)
                : checkRange(rnk[i], 2, nf, "RFE", "the rank of an eliminated feature", xsink))) {
            return nullptr;
        }
        sup[i] = sup_flags[i] != 0;
        n_supported += sup_flags[i];
    }
    // fit() eliminates features until n_features_to_select remain, or keeps all features if there are fewer
    if (checkSize(n_supported, std::min(nfts, nf), "RFE", "the number of supported features", xsink)
        || checkSize(ns, n_supported, "RFE", "the number of selected features", xsink)) {
        return nullptr;
    }

    auto* rfe = new QoreRFE(nfts, st);
    rfe->n_features = nf;
    rfe->n_selected = ns;
    rfe->support = std::move(sup);
    rfe->ranking = std::move(rnk);
    rfe->field_names = std::move(fnames);
    rfe->fitted = true;
    return rfe;
}
