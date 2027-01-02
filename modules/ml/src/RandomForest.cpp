/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    RandomForest.cpp

    RandomForest implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_RandomForest.h"
#include "ml_serialization.h"

#include <limits>
#include <new>
#include <stdexcept>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

// the class labels of a classification fit are converted to integers: each must be a number in the int range
// (qore#7852); returns -1 after raising an exception for the first label that is not, else 0
static int checkClassLabels(const VectorXd& y, const char* err, ExceptionSink* xsink) {
    for (Eigen::Index i = 0; i < y.size(); ++i) {
        double v = y(i);
        if (!(v >= (double)std::numeric_limits<int>::min() && v <= (double)std::numeric_limits<int>::max())) {
            xsink->raiseException(err, "class label %g in row " QLLD " is not a number in the range of a 32-bit "
                "integer", v, (int64)i);
            return -1;
        }
    }
    return 0;
}

// the training data must have at most INT_MAX rows and columns, which the trees index with int (qore#7852)
static int checkDataSize(const MatrixXd& X, const char* err, ExceptionSink* xsink) {
    if (X.rows() > std::numeric_limits<int>::max() || X.cols() > std::numeric_limits<int>::max()) {
        xsink->raiseException(err, "the training data has " QLLD " rows and " QLLD " columns; at most %d of each are "
            "supported", (int64)X.rows(), (int64)X.cols(), std::numeric_limits<int>::max());
        return -1;
    }
    return 0;
}

extern const TypedHashDecl* hashdeclRandomForestClassificationResult;
extern const TypedHashDecl* hashdeclRandomForestRegressionResult;
extern const TypedHashDecl* hashdeclFeatureImportanceInfo;

QoreRandomForest::QoreRandomForest(int n_trees, int max_depth,
        int min_samples_split, int min_samples_leaf,
        const std::string& max_features, bool bootstrap,
        const std::string& criterion, const std::string& task, int64_t seed)
    : n_trees(n_trees), max_depth(max_depth),
      min_samples_split(min_samples_split), min_samples_leaf(min_samples_leaf),
      max_features(max_features), bootstrap(bootstrap),
      criterion(criterion), task(task),
      rng(seed == 0 ? std::random_device{}() : (unsigned)seed) {
}

int QoreRandomForest::computeMaxFeatures() const {
    if (max_features == "sqrt") {
        return std::max(1, (int)std::sqrt(n_features));
    }
    if (max_features == "log2") {
        return std::max(1, (int)(std::log2(n_features)));
    }
    // Try to parse as integer: a value less than 1 is taken as 1 and one greater than the number of features as the
    // number of features, also beyond the range of an integer (qore#7853)
    try {
        long long val = std::stoll(max_features);
        return (int)std::max(1LL, std::min(val, (long long)n_features));
    } catch (const std::out_of_range&) {
        size_t i = max_features.find_first_not_of(" \t\n\v\f\r");
        return (i != std::string::npos && max_features[i] == '-') ? 1 : n_features;
    } catch (...) {
        return n_features;  // default: all features
    }
}

void QoreRandomForest::fit(const MatrixXd& X, const VectorXd& y,
        ExceptionSink* xsink, const std::vector<std::string>* names, const std::string* target) {
    MLStateLock lk(mtx);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "cannot fit on empty data");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "X has " QLLD " rows but y has " QLLD " elements",
            (int64)((int64_t)X.rows()), (int64)((int64_t)y.size()));
        return;
    }

    if (checkDataSize(X, "ML-RANDOM-FOREST-ERROR", xsink)
        || (task == "classification" && checkClassLabels(y, "ML-RANDOM-FOREST-ERROR", xsink))) {
        return;
    }

    // the trees are fitted aside and replace the model's trees only when all of them are complete
    std::vector<std::string> new_names;
    std::string new_target;
    try {
        // the field names are copied first: a failure leaves the model as it was
        if (names) {
            new_names = *names;
        }
        if (target) {
            new_target = *target;
        }
        int new_n_features = (int)X.cols();
        int n_samples = (int)X.rows();
        int max_feat;
        {
            int old_n_features = n_features;
            n_features = new_n_features;
            max_feat = computeMaxFeatures();
            n_features = old_n_features;
        }

        // Determine classes for classification
        std::vector<double> new_classes;
        if (task == "classification") {
            std::set<double> unique_classes;
            for (int64_t i = 0; i < y.size(); ++i) {
                unique_classes.insert(y(i));
            }
            new_classes.assign(unique_classes.begin(), unique_classes.end());
        }

        // the trees are added as they are fitted, so that the memory follows the work done
        std::vector<FlatTree> new_trees;
        int x_has_nan = X.hasNaN() ? 1 : 0;
        // the bytes of the trees fitted so far, and what the next one can need
        size_t held = 0;
        const size_t next = FlatTree::getFitBytes(n_samples, max_depth, new_classes.size());

        for (int t = 0; t < n_trees; ++t) {
            if ((t % 10) == 0 && t > 0) {
                if (qore_check_cancel(xsink, "training random forest")) {
                    // the trees fitted so far are discarded; the model is as it was
                    return;
                }
            }

            if (mlCheckMemory(mlAddBytes(held, next), "RandomForest fit", xsink)) {
                // the model is as it was
                return;
            }

            // Bootstrap sample
            std::vector<int> sample_indices;
            if (bootstrap) {
                sample_indices.resize(n_samples);
                std::uniform_int_distribution<int> dist(0, n_samples - 1);
                for (int i = 0; i < n_samples; ++i) {
                    sample_indices[i] = dist(rng);
                }
            }

            // Random feature subset
            std::vector<int> all_features(new_n_features);
            std::iota(all_features.begin(), all_features.end(), 0);
            std::shuffle(all_features.begin(), all_features.end(), rng);
            std::vector<int> feature_subset(all_features.begin(),
                all_features.begin() + max_feat);

            // Fit tree
            new_trees.emplace_back();
            new_trees.back().fit(X, y, max_depth, min_samples_split, min_samples_leaf,
                criterion, task, rng,
                &feature_subset,
                bootstrap ? &sample_indices : nullptr, x_has_nan);
            held = mlAddBytes(held, new_trees.back().getBytes());
        }

        n_features = new_n_features;
        if (task == "classification") {
            n_classes = (int)new_classes.size();
            classes = std::move(new_classes);
        }
        trees = std::move(new_trees);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR", "not enough memory to fit the random forest");
        return;
    } catch (const std::length_error&) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR", "not enough memory to fit the random forest");
        return;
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

QoreHashNode* QoreRandomForest::predictInternal(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    if (task == "classification") {
        // Aggregate votes: the class label that each tree predicts
        std::vector<int> votes;
        votes.reserve(trees.size());
        std::vector<double> prob_accum(n_classes, 0.0);

        for (const auto& tree : trees) {
            auto probs = tree.predictProba(point);
            for (int c = 0; c < n_classes && c < (int)probs.size(); ++c) {
                prob_accum[c] += probs[c];
            }
            votes.push_back((int)tree.predict(point));
        }

        // Find majority class: the longest run of the sorted votes; the first of the longest runs wins, so a tie
        // goes to the smallest class label, whatever the order of the trees
        std::sort(votes.begin(), votes.end());
        int best_class = 0;
        size_t best_votes = 0;
        for (size_t i = 0; i < votes.size();) {
            size_t j = i + 1;
            while (j < votes.size() && votes[j] == votes[i]) {
                ++j;
            }
            if (j - i > best_votes) {
                best_votes = j - i;
                best_class = votes[i];
            }
            i = j;
        }

        // Normalize probabilities
        double max_prob = 0;
        for (int c = 0; c < n_classes; ++c) {
            prob_accum[c] /= n_trees;
            if (prob_accum[c] > max_prob) {
                max_prob = prob_accum[c];
            }
        }

        ReferenceHolder<QoreHashNode> rv(
            new QoreHashNode(hashdeclRandomForestClassificationResult, xsink), xsink);
        rv->setKeyValue("predicted_class", (int64_t)best_class, xsink);
        rv->setKeyValue("max_probability", max_prob, xsink);

        ReferenceHolder<QoreListNode> prob_list(new QoreListNode(autoTypeInfo), xsink);
        for (double p : prob_accum) {
            prob_list->push(p, xsink);
        }
        rv->setKeyValue("probabilities", prob_list.release(), xsink);

        ReferenceHolder<QoreListNode> cls_list(new QoreListNode(autoTypeInfo), xsink);
        for (double c : classes) {
            cls_list->push(c, xsink);
        }
        rv->setKeyValue("classes", cls_list.release(), xsink);

        return rv.release();
    }

    // Regression: average predictions
    double sum = 0;
    for (const auto& tree : trees) {
        sum += tree.predict(point);
    }
    double prediction = sum / n_trees;

    ReferenceHolder<QoreHashNode> rv(
        new QoreHashNode(hashdeclRandomForestRegressionResult, xsink), xsink);
    rv->setKeyValue("prediction", prediction, xsink);
    return rv.release();
}

QoreHashNode* QoreRandomForest::predictClassification(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictClassificationLocked(lk, point, xsink);
}

QoreHashNode* QoreRandomForest::predictClassificationLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "classification") {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model was configured for '%s', not classification", task.c_str());
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreHashNode* QoreRandomForest::predictRegression(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictRegressionLocked(lk, point, xsink);
}

QoreHashNode* QoreRandomForest::predictRegressionLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "regression") {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model was configured for '%s', not regression", task.c_str());
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreRandomForest::predictClassificationMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "classification") {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model was configured for '%s', not classification", task.c_str());
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclRandomForestClassificationResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with random forest")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

QoreListNode* QoreRandomForest::predictRegressionMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "regression") {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model was configured for '%s', not regression", task.c_str());
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclRandomForestRegressionResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with random forest")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

QoreHashNode* QoreRandomForest::getFeatureImportances(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model has not been fitted");
        return nullptr;
    }

    // Average importances across all trees
    VectorXd imp = VectorXd::Zero(n_features);
    for (const auto& tree : trees) {
        imp += tree.featureImportances();
    }
    imp /= n_trees;

    // Renormalize
    double total = imp.sum();
    if (total > 0) {
        imp /= total;
    }

    ReferenceHolder<QoreHashNode> rv(
        new QoreHashNode(hashdeclFeatureImportanceInfo, xsink), xsink);
    ReferenceHolder<QoreListNode> names(new QoreListNode(stringTypeInfo), xsink);
    ReferenceHolder<QoreListNode> values(new QoreListNode(autoTypeInfo), xsink);
    for (int i = 0; i < n_features; ++i) {
        if (i < (int)field_names.size()) {
            names->push(new QoreStringNode(field_names[i]), xsink);
        } else {
            names->push(new QoreStringNode("feature_" + std::to_string(i)), xsink);
        }
        values->push(imp(i), xsink);
    }
    rv->setKeyValue("feature_names", names.release(), xsink);
    rv->setKeyValue("importances", values.release(), xsink);
    return rv.release();
}

QoreListNode* QoreRandomForest::getTreesData(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (const auto& ft : trees) {
        ReferenceHolder<QoreListNode> node_list(new QoreListNode(autoTypeInfo), xsink);
        for (const auto& node : ft.nodes) {
            ReferenceHolder<QoreHashNode> nh(new QoreHashNode(autoTypeInfo), xsink);
            nh->setKeyValue("feature_index", static_cast<int64>(node.feature_index), xsink);
            nh->setKeyValue("threshold", node.threshold, xsink);
            nh->setKeyValue("value", node.value, xsink);
            nh->setKeyValue("n_samples", static_cast<int64>(node.n_samples), xsink);
            nh->setKeyValue("left", static_cast<int64>(node.left), xsink);
            nh->setKeyValue("right", static_cast<int64>(node.right), xsink);
            if (!node.class_probs.empty()) {
                ReferenceHolder<QoreListNode> probs(new QoreListNode(autoTypeInfo), xsink);
                for (double p : node.class_probs) {
                    probs->push(p, xsink);
                }
                nh->setKeyValue("class_probs", probs.release(), xsink);
            }
            if (*xsink || node_list->push(nh.release(), xsink)) {
                return nullptr;
            }
        }
        rv->push(node_list.release(), xsink);
    }
    return rv.release();
}

QoreListNode* QoreRandomForest::getClasses(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-RANDOM-FOREST-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (double c : classes) {
        rv->push(c, xsink);
    }
    return rv.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreRandomForest::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeInt32(buf, n_trees);
    MLSerialization::writeInt32(buf, max_depth);
    MLSerialization::writeInt32(buf, min_samples_split);
    MLSerialization::writeInt32(buf, min_samples_leaf);
    MLSerialization::writeString(buf, max_features);
    MLSerialization::writeInt32(buf, bootstrap ? 1 : 0);
    MLSerialization::writeString(buf, criterion);
    MLSerialization::writeString(buf, task);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, n_classes);
    MLSerialization::writeInt32(buf, (int32_t)classes.size());
    for (double c : classes) {
        MLSerialization::writeScalar(buf, c);
    }
    MLSerialization::writeStringVector(buf, field_names);
    MLSerialization::writeString(buf, target_field);
    MLSerialization::writeInt32(buf, (int32_t)trees.size());
    for (const auto& tree : trees) {
        tree.serialize(buf);
    }
    return buf;
}

QoreRandomForest* QoreRandomForest::deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink) {
    using namespace MLSerialization;
    const uint8_t* ptr = data;
    size_t remaining = len;

    int n_trees = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int max_depth = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int min_samples_split = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int min_samples_leaf = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string max_features = readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t bootstrap_val = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string criterion = readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string task = readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_features = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_classes = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> classes = readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string target_field = readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int actual_n_trees = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    bool classification = task == "classification";
    if (checkOneOf(task, {"classification", "regression"}, "RandomForest", "task", xsink)
        || checkRange(n_trees, 1, INT32_MAX, "RandomForest", "n_trees", xsink)
        || checkRange(min_samples_split, 2, INT32_MAX, "RandomForest", "min_samples_split", xsink)
        || checkRange(min_samples_leaf, 1, INT32_MAX, "RandomForest", "min_samples_leaf", xsink)
        || checkRange(bootstrap_val, 0, 1, "RandomForest", "bootstrap", xsink)
        || checkRange(n_features, 1, INT32_MAX, "RandomForest", "the number of features", xsink)
        || checkSize(n_classes, (int64_t)classes.size(), "RandomForest", "the number of classes", xsink)
        || (classification
            ? checkRange(n_classes, 1, INT32_MAX, "RandomForest", "the number of classes", xsink)
            : checkSize(n_classes, 0, "RandomForest", "the number of classes of a regression forest", xsink))
        || checkSize(actual_n_trees, n_trees, "RandomForest", "the number of trees", xsink)
        // each tree is written in more than 5 32-bit integers
        || checkRange(actual_n_trees, 0, (int64_t)(remaining / (5 * sizeof(int32_t))), "RandomForest",
            "the number of trees", xsink)) {
        return nullptr;
    }
    // the class labels are sorted and unique
    for (size_t i = 1; i < classes.size(); ++i) {
        if (!(classes[i - 1] < classes[i])) {
            stateError(xsink, "RandomForest", "the class labels must be sorted in ascending order without duplicates");
            return nullptr;
        }
    }
    bool bootstrap = bootstrap_val != 0;

    std::vector<FlatTree> trees;
    trees.reserve(actual_n_trees);
    for (int i = 0; i < actual_n_trees; ++i) {
        FlatTree tree = FlatTree::deserialize(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        if (checkSize(tree.n_features, n_features, "RandomForest", "the number of features of a tree", xsink)) {
            return nullptr;
        }
        if (classification) {
            // a tree has the classes of the rows it was fitted on: all classes of the forest, or with bootstrap
            // samples, some of them
            if ((bootstrap
                    ? checkRange(tree.n_classes, 1, n_classes, "RandomForest", "the number of classes of a tree", xsink)
                    : checkSize(tree.n_classes, n_classes, "RandomForest", "the number of classes of a tree", xsink))) {
                return nullptr;
            }
            if (!std::includes(classes.begin(), classes.end(), tree.classes.begin(), tree.classes.end())) {
                stateError(xsink, "RandomForest", "the class labels of a tree must be class labels of the forest");
                return nullptr;
            }
        } else if (checkSize(tree.n_classes, 0, "RandomForest", "the number of classes of a regression tree",
                xsink)) {
            return nullptr;
        }
        trees.push_back(std::move(tree));
    }
    if (checkEnd(remaining, "RandomForest", xsink)) {
        return nullptr;
    }

    auto* rf = new QoreRandomForest(n_trees, max_depth, min_samples_split,
        min_samples_leaf, max_features, bootstrap, criterion, task, 42);
    rf->n_features = n_features;
    rf->n_classes = n_classes;
    rf->classes = std::move(classes);
    rf->field_names = std::move(field_names);
    rf->target_field = std::move(target_field);
    rf->trees = std::move(trees);
    rf->fitted = true;
    return rf;
}
