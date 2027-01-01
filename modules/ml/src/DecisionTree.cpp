/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    DecisionTree.cpp

    DecisionTree implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_DecisionTree.h"
#include "ml_serialization.h"

#include <limits>
#include <new>
#include <set>
#include <stdexcept>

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

extern const TypedHashDecl* hashdeclDecisionTreeClassificationResult;
extern const TypedHashDecl* hashdeclDecisionTreeRegressionResult;
extern const TypedHashDecl* hashdeclFeatureImportanceInfo;

QoreDecisionTree::QoreDecisionTree(int max_depth, int min_samples_split,
        int min_samples_leaf, const std::string& criterion,
        const std::string& task, int64_t seed)
    : max_depth(max_depth), min_samples_split(min_samples_split),
      min_samples_leaf(min_samples_leaf), criterion(criterion),
      task(task), rng(seed == 0 ? std::random_device{}() : (unsigned)seed) {
}

void QoreDecisionTree::fit(const MatrixXd& X, const VectorXd& y,
        ExceptionSink* xsink, const std::vector<std::string>* names, const std::string* target) {
    MLStateLock lk(mtx);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "cannot fit on empty data");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "X has " QLLD " rows but y has " QLLD " elements",
            (int64)((int64_t)X.rows()), (int64)((int64_t)y.size()));
        return;
    }

    if (checkDataSize(X, "ML-DECISION-TREE-ERROR", xsink)
        || (task == "classification" && checkClassLabels(y, "ML-DECISION-TREE-ERROR", xsink))) {
        return;
    }

    // the tree is fitted aside and replaces the model's tree only when it is complete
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
        // each leaf has a probability for each class
        size_t n_new_classes = 0;
        if (task == "classification") {
            n_new_classes = std::set<double>(y.data(), y.data() + y.size()).size();
        }
        if (mlCheckMemory(FlatTree::getFitBytes(X.rows(), max_depth, n_new_classes), "DecisionTree fit", xsink)) {
            return;
        }
        FlatTree new_tree;
        new_tree.fit(X, y, max_depth, min_samples_split, min_samples_leaf,
            criterion, task, rng);
        tree = std::move(new_tree);
        n_features = (int)X.cols();
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-DECISION-TREE-ERROR", "not enough memory to fit the decision tree");
        return;
    } catch (const std::length_error&) {
        xsink->raiseException("ML-DECISION-TREE-ERROR", "not enough memory to fit the decision tree");
        return;
    }
    if (names) {
        field_names.swap(new_names);
    }
    if (target) {
        target_field.swap(new_target);
    }
    fitted = true;
}

QoreHashNode* QoreDecisionTree::predictInternal(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    if (task == "classification") {
        auto probs = tree.predictProba(point);
        double predicted_class = tree.predict(point);
        double max_prob = 0;
        for (double p : probs) {
            if (p > max_prob) {
                max_prob = p;
            }
        }

        ReferenceHolder<QoreHashNode> rv(
            new QoreHashNode(hashdeclDecisionTreeClassificationResult, xsink), xsink);
        rv->setKeyValue("predicted_class", (int64_t)predicted_class, xsink);
        rv->setKeyValue("max_probability", max_prob, xsink);

        ReferenceHolder<QoreListNode> prob_list(new QoreListNode(autoTypeInfo), xsink);
        for (double p : probs) {
            prob_list->push(p, xsink);
        }
        rv->setKeyValue("probabilities", prob_list.release(), xsink);

        ReferenceHolder<QoreListNode> cls_list(new QoreListNode(autoTypeInfo), xsink);
        for (double c : tree.classes) {
            cls_list->push(c, xsink);
        }
        rv->setKeyValue("classes", cls_list.release(), xsink);

        return rv.release();
    }

    // Regression
    double prediction = tree.predict(point);
    ReferenceHolder<QoreHashNode> rv(
        new QoreHashNode(hashdeclDecisionTreeRegressionResult, xsink), xsink);
    rv->setKeyValue("prediction", prediction, xsink);
    return rv.release();
}

QoreHashNode* QoreDecisionTree::predictClassification(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictClassificationLocked(lk, point, xsink);
}

QoreHashNode* QoreDecisionTree::predictClassificationLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "classification") {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model was configured for '%s', not classification", task.c_str());
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreHashNode* QoreDecisionTree::predictRegression(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictRegressionLocked(lk, point, xsink);
}

QoreHashNode* QoreDecisionTree::predictRegressionLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "regression") {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model was configured for '%s', not regression", task.c_str());
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreDecisionTree::predictClassificationMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "classification") {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model was configured for '%s', not classification", task.c_str());
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclDecisionTreeClassificationResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with decision tree")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

QoreListNode* QoreDecisionTree::predictRegressionMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "regression") {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model was configured for '%s', not regression", task.c_str());
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclDecisionTreeRegressionResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with decision tree")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

QoreHashNode* QoreDecisionTree::getFeatureImportances(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model has not been fitted");
        return nullptr;
    }

    VectorXd imp = tree.featureImportances();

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

QoreListNode* QoreDecisionTree::getTreeData(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (const auto& node : tree.nodes) {
        ReferenceHolder<QoreHashNode> nh(new QoreHashNode(autoTypeInfo), xsink);
        nh->setKeyValue("feature_index", static_cast<int64>(node.feature_index), xsink);
        nh->setKeyValue("threshold", node.threshold, xsink);
        nh->setKeyValue("value", node.value, xsink);
        nh->setKeyValue("n_samples", static_cast<int64>(node.n_samples), xsink);
        nh->setKeyValue("left", static_cast<int64>(node.left), xsink);
        nh->setKeyValue("right", static_cast<int64>(node.right), xsink);
        // Add class_probs for classification trees
        if (!node.class_probs.empty()) {
            ReferenceHolder<QoreListNode> probs(new QoreListNode(autoTypeInfo), xsink);
            for (double p : node.class_probs) {
                probs->push(p, xsink);
            }
            nh->setKeyValue("class_probs", probs.release(), xsink);
        }
        if (*xsink || rv->push(nh.release(), xsink)) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreListNode* QoreDecisionTree::getClasses(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-DECISION-TREE-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (double c : tree.classes) {
        rv->push(c, xsink);
    }
    return rv.release();
}

// --- Serialization ---

std::vector<uint8_t> QoreDecisionTree::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeInt32(buf, max_depth);
    MLSerialization::writeInt32(buf, min_samples_split);
    MLSerialization::writeInt32(buf, min_samples_leaf);
    MLSerialization::writeString(buf, criterion);
    MLSerialization::writeString(buf, task);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeStringVector(buf, field_names);
    MLSerialization::writeString(buf, target_field);
    tree.serialize(buf);
    return buf;
}

QoreDecisionTree* QoreDecisionTree::deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int max_depth = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int min_samples_split = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int min_samples_leaf = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string criterion = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string task = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(
        ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string target_field = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    FlatTree tree = FlatTree::deserialize(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "DecisionTree", xsink)
        || checkOneOf(task, {"classification", "regression"}, "DecisionTree", "task", xsink)
        || (task == "classification"
            ? checkOneOf(criterion, {"gini", "entropy"}, "DecisionTree", "criterion", xsink)
            : checkOneOf(criterion, {"mse"}, "DecisionTree", "criterion", xsink))
        || checkRange(min_samples_split, 2, INT32_MAX, "DecisionTree", "min_samples_split", xsink)
        || checkRange(min_samples_leaf, 1, INT32_MAX, "DecisionTree", "min_samples_leaf", xsink)
        || checkRange(n_features, 1, INT32_MAX, "DecisionTree", "the number of features", xsink)
        || checkSize(tree.n_features, n_features, "DecisionTree", "the number of features of the tree", xsink)
        || (task == "classification"
            ? checkRange(tree.n_classes, 1, INT32_MAX, "DecisionTree", "the number of classes", xsink)
            : checkSize(tree.n_classes, 0, "DecisionTree", "the number of classes of a regression tree", xsink))) {
        return nullptr;
    }

    auto* dt = new QoreDecisionTree(max_depth, min_samples_split, min_samples_leaf,
        criterion, task, 42);
    dt->n_features = n_features;
    dt->field_names = std::move(field_names);
    dt->target_field = std::move(target_field);
    dt->tree = std::move(tree);
    dt->fitted = true;
    return dt;
}
