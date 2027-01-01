/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    IsolationForest.cpp

    Qore ml module - IsolationForest implementation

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

#include "QC_IsolationForest.h"
#include "ml_serialization.h"

#include <limits>
#include <new>
#include <numeric>
#include <stdexcept>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclIsolationForestResult;

// Euler-Mascheroni constant
static constexpr double EULER_MASCHERONI = 0.5772156649015329;

QoreIsolationForest::QoreIsolationForest(int n_trees, int sample_size, int max_depth,
    double threshold, int64_t seed)
    : n_trees(n_trees), sample_size(sample_size), max_depth(max_depth), threshold(threshold) {
    if (seed == 0) {
        std::random_device rd;
        rng.seed(rd());
    } else {
        rng.seed(static_cast<unsigned>(seed));
    }
}

double QoreIsolationForest::averagePathLength(int n) {
    if (n <= 1) {
        return 0.0;
    }
    if (n == 2) {
        return 1.0;
    }
    // c(n) = 2 * H(n-1) - 2*(n-1)/n
    // H(n) ~ ln(n) + Euler-Mascheroni constant
    double hn = std::log(static_cast<double>(n - 1)) + EULER_MASCHERONI;
    return 2.0 * hn - 2.0 * (static_cast<double>(n - 1)) / static_cast<double>(n);
}

void QoreIsolationForest::fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    StateLock lk(*this);
    fitLocked(lk, data, xsink, names);
}

void QoreIsolationForest::fitLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    assert(&lk.model == this);
    if (data.rows() == 0 || data.cols() == 0) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR",
            "cannot fit on empty data: provide at least one sample with one feature");
        return;
    }

    // the trees index the rows and columns with int (qore#7852)
    if (data.rows() > std::numeric_limits<int>::max() || data.cols() > std::numeric_limits<int>::max()) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR", "the training data has " QLLD " rows and " QLLD
            " columns; at most %d of each are supported", (int64)data.rows(), (int64)data.cols(),
            std::numeric_limits<int>::max());
        return;
    }

    // the fit builds its state in the members (buildTree() and buildNode() use them); the previous state is moved
    // aside and moved back when the fit fails or is cancelled, so that the model is then as it was
    struct {
        int n_features;
        int actual_sample_size;
        std::vector<IsolationTree> trees;
    } saved = {n_features, actual_sample_size, std::move(trees)};
    trees.clear();
    auto restoreModel = [this, &saved]() {
        n_features = saved.n_features;
        actual_sample_size = saved.actual_sample_size;
        trees = std::move(saved.trees);
    };

    std::vector<std::string> new_names;
    try {
        // the field names are copied first: a failure leaves the model as it was
        if (names) {
            new_names = *names;
        }
        n_features = static_cast<int>(data.cols());
        actual_sample_size = std::min(sample_size, static_cast<int>(data.rows()));

        // Compute max depth if not specified
        int max_d = max_depth;
        if (max_d <= 0) {
            max_d = static_cast<int>(std::ceil(std::log2(static_cast<double>(actual_sample_size))));
            if (max_d < 1) {
                max_d = 1;
            }
        }

        // the trees are added as they are built, so that the memory follows the work done
        trees.clear();
        trees.reserve(std::min(n_trees, 1024));

        // Create index vector for sampling
        std::vector<int> all_indices(data.rows());
        std::iota(all_indices.begin(), all_indices.end(), 0);

        // each tree is built in memory for twice the number of its samples, which it keeps
        const size_t tree_bytes = mlBytes(2 * static_cast<size_t>(actual_sample_size), sizeof(ITreeNode));

        for (int t = 0; t < n_trees; ++t) {
            if (qore_check_cancel(xsink, "IsolationForest fit")
                || mlCheckMemory(mlBytes(static_cast<size_t>(t) + 1, tree_bytes), "IsolationForest fit", xsink)) {
                restoreModel();
                return;
            }

            // Random subsample without replacement
            std::vector<int> sample_indices(all_indices);
            for (int i = static_cast<int>(sample_indices.size()) - 1; i > 0; --i) {
                std::uniform_int_distribution<int> dist(0, i);
                int j = dist(rng);
                std::swap(sample_indices[i], sample_indices[j]);
            }
            sample_indices.resize(actual_sample_size);

            trees.push_back(buildTree(data, sample_indices));
        }
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR", "not enough memory to fit the isolation forest");
        restoreModel();
        return;
    } catch (const std::length_error&) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR", "not enough memory to fit the isolation forest");
        restoreModel();
        return;
    }

    if (names) {
        field_names.swap(new_names);
    }
    fitted = true;
}

IsolationTree QoreIsolationForest::buildTree(const MatrixXd& data,
    const std::vector<int>& indices) {
    IsolationTree tree;
    tree.nodes.reserve(2 * static_cast<size_t>(actual_sample_size));  // rough upper bound

    int max_d = max_depth;
    if (max_d <= 0) {
        max_d = static_cast<int>(std::ceil(std::log2(static_cast<double>(actual_sample_size))));
        if (max_d < 1) {
            max_d = 1;
        }
    }

    buildNodes(tree, data, indices, max_d);
    return tree;
}

void QoreIsolationForest::buildNodes(IsolationTree& tree, const MatrixXd& data,
    const std::vector<int>& sample_indices, int max_d) {
    //! a node that is not made yet
    struct PendingNode {
        std::vector<int> indices;   //!< its samples
        int depth;
        int parent;                 //!< the node that it is a child of; -1 for the root
        bool left;                  //!< which child it is
    };
    // a list and no recursion: a tree can have as many levels as samples.  The lists of the pending nodes have no
    // sample in common, so that together they are never longer than the list of all samples
    std::vector<PendingNode> pending;
    pending.push_back({sample_indices, 0, -1, false});

    while (!pending.empty()) {
        PendingNode work = std::move(pending.back());
        pending.pop_back();
        const std::vector<int>& indices = work.indices;

        int node_idx = static_cast<int>(tree.nodes.size());
        tree.nodes.emplace_back();
        if (work.parent >= 0) {
            (work.left ? tree.nodes[work.parent].left : tree.nodes[work.parent].right) = node_idx;
        }
        ITreeNode& node = tree.nodes[node_idx];
        // an external node (leaf), unless a split is found
        node.feature = -1;
        node.size = static_cast<int>(indices.size());
        if (work.depth >= max_d || indices.size() <= 1) {
            continue;
        }

        // Choose a random feature
        std::uniform_int_distribution<int> feat_dist(0, n_features - 1);
        int feat = feat_dist(rng);

        // Find min and max for this feature among the subsampled indices; a value that is not a number is not part of
        // the range (it goes to the right of the split)
        double min_val = std::numeric_limits<double>::infinity();
        double max_val = -std::numeric_limits<double>::infinity();
        for (int idx : indices) {
            double v = data(idx, feat);
            if (v < min_val) {
                min_val = v;
            }
            if (v > max_val) {
                max_val = v;
            }
        }

        // If all values are the same (or not numbers), the node is an external node
        if (!(min_val < max_val)) {
            continue;
        }

        // Choose a random split point between min and max
        double split;
        if (std::isfinite(max_val - min_val)) {
            std::uniform_real_distribution<double> split_dist(min_val, max_val);
            split = split_dist(rng);
        } else {
            // the range is not finite: draw from the finite part of the range, with halved bounds so that the width of
            // the range is finite
            double lo = std::isfinite(min_val) ? min_val : -std::numeric_limits<double>::max();
            double hi = std::isfinite(max_val) ? max_val : std::numeric_limits<double>::max();
            std::uniform_real_distribution<double> unit_dist(0.0, 1.0);
            double u = unit_dist(rng);
            split = (lo / 2.0 + u * (hi / 2.0 - lo / 2.0)) * 2.0;
            split = std::min(std::max(split, lo), hi);
            // the split must leave a value on each side: min_val < split <= max_val
            if (!(min_val < split && split <= max_val)) {
                continue;
            }
        }

        // Partition indices
        size_t n_left = 0;
        for (int idx : indices) {
            if (data(idx, feat) < split) {
                ++n_left;
            }
        }
        std::vector<int> left_indices, right_indices;
        left_indices.reserve(n_left);
        right_indices.reserve(indices.size() - n_left);
        for (int idx : indices) {
            if (data(idx, feat) < split) {
                left_indices.push_back(idx);
            } else {
                right_indices.push_back(idx);
            }
        }

        // an internal node
        node.feature = feat;
        node.split_value = split;
        node.size = 0;
        // the left child is made next, with all nodes below it, and then the right one
        pending.push_back({std::move(right_indices), work.depth + 1, node_idx, false});
        pending.push_back({std::move(left_indices), work.depth + 1, node_idx, true});
    }
}

double QoreIsolationForest::pathLength(const IsolationTree& tree, const RowVectorXd& point) const {
    int node_idx = 0;
    int depth = 0;

    while (true) {
        const ITreeNode& node = tree.nodes[node_idx];
        // External node
        if (node.feature == -1) {
            return static_cast<double>(depth) + averagePathLength(node.size);
        }

        if (point(node.feature) < node.split_value) {
            node_idx = node.left;
        } else {
            node_idx = node.right;
        }
        ++depth;
    }
}

QoreHashNode* QoreIsolationForest::scoreInternal(const RowVectorXd& point, ExceptionSink* xsink) const {
    if (point.size() != n_features) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    // Compute average path length across all trees
    double total_path = 0.0;
    for (const auto& tree : trees) {
        total_path += pathLength(tree, point);
    }
    double avg_path = total_path / static_cast<double>(n_trees);

    // Expected path length for the training sample size
    double expected = averagePathLength(actual_sample_size);

    // Anomaly score: s(x, n) = 2^(-E(h(x)) / c(n))
    double anomaly_score;
    if (expected <= 0.0) {
        anomaly_score = 0.5;  // degenerate case
    } else {
        anomaly_score = std::pow(2.0, -(avg_path / expected));
    }

    bool is_anomaly = anomaly_score >= threshold;

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclIsolationForestResult, xsink), xsink);
    rv->setKeyValue("anomaly_score", anomaly_score, xsink);
    rv->setKeyValue("is_anomaly", is_anomaly, xsink);
    rv->setKeyValue("average_path_length", avg_path, xsink);
    rv->setKeyValue("expected_path_length", expected, xsink);

    return rv.release();
}

QoreHashNode* QoreIsolationForest::score(const RowVectorXd& point, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return scoreLocked(lk, point, xsink);
}

QoreHashNode* QoreIsolationForest::scoreLocked(const StateLock& lk,
    const RowVectorXd& point, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before scoring");
        return nullptr;
    }
    return scoreInternal(point, xsink);
}

QoreListNode* QoreIsolationForest::scoreMatrix(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return scoreMatrixLocked(lk, data, xsink);
}

QoreListNode* QoreIsolationForest::scoreMatrixLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before scoring");
        return nullptr;
    }

    if (data.cols() != n_features) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(data.cols()), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclIsolationForestResult->getTypeInfo()), xsink);
    for (Eigen::Index i = 0; i < data.rows(); ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "IsolationForest scoreMatrix")) {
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

QoreListNode* QoreIsolationForest::getTrees(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-ISOLATION-FOREST-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (const auto& tree : trees) {
        ReferenceHolder<QoreListNode> node_list(new QoreListNode(autoTypeInfo), xsink);
        for (const auto& node : tree.nodes) {
            ReferenceHolder<QoreHashNode> nh(new QoreHashNode(autoTypeInfo), xsink);
            nh->setKeyValue("feature", static_cast<int64>(node.feature), xsink);
            nh->setKeyValue("split_value", node.split_value, xsink);
            nh->setKeyValue("left", static_cast<int64>(node.left), xsink);
            nh->setKeyValue("right", static_cast<int64>(node.right), xsink);
            nh->setKeyValue("size", static_cast<int64>(node.size), xsink);
            if (*xsink || node_list->push(nh.release(), xsink)) {
                return nullptr;
            }
        }
        rv->push(node_list.release(), xsink);
    }
    return rv.release();
}

std::vector<uint8_t> QoreIsolationForest::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeInt32(buf, n_trees);
    MLSerialization::writeInt32(buf, sample_size);
    MLSerialization::writeInt32(buf, max_depth);
    MLSerialization::writeScalar(buf, threshold);
    // Model state
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, actual_sample_size);
    // Trees: count + per-tree flat nodes
    MLSerialization::writeInt32(buf, static_cast<int32_t>(trees.size()));
    for (const auto& tree : trees) {
        MLSerialization::writeInt32(buf, static_cast<int32_t>(tree.nodes.size()));
        for (const auto& node : tree.nodes) {
            MLSerialization::writeInt32(buf, node.feature);
            MLSerialization::writeScalar(buf, node.split_value);
            MLSerialization::writeInt32(buf, node.left);
            MLSerialization::writeInt32(buf, node.right);
            MLSerialization::writeInt32(buf, node.size);
        }
    }
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

// the smallest number of bytes that serializeState() writes for a node
static constexpr size_t ITREE_NODE_MIN_SIZE = 4 * sizeof(int32_t) + sizeof(double);

QoreIsolationForest* QoreIsolationForest::deserializeState(const uint8_t* data, size_t len,
    ExceptionSink* xsink) {
    using namespace MLSerialization;
    static const char* model = "IsolationForest";
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t n_trees = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t sample_size = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t max_depth = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double threshold = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t actual_sample_size = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    int32_t tree_count = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    if (checkRange(n_trees, 1, INT32_MAX, model, "n_trees", xsink)
        || checkRange(sample_size, 2, INT32_MAX, model, "sample_size", xsink)
        || checkRange(n_features, 1, INT32_MAX, model, "the number of features", xsink)
        || checkRange(actual_sample_size, 1, sample_size, model, "the number of samples of a tree", xsink)
        || checkSize(tree_count, n_trees, model, "the number of trees", xsink)
        // each tree is written in a 32-bit node count and its nodes
        || checkRange(tree_count, 0, (int64_t)(remaining / sizeof(int32_t)), model, "the number of trees", xsink)) {
        return nullptr;
    }

    // the same comparison as the constructor
    if (threshold < 0.0 || threshold > 1.0) {
        stateError(xsink, model, "threshold is %g but must be between 0.0 and 1.0", threshold);
        return nullptr;
    }

    std::vector<IsolationTree> trees;
    trees.reserve(tree_count);
    for (int32_t t = 0; t < tree_count; ++t) {
        int32_t node_count = readInt32(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        if (checkRange(node_count, 1, (int64_t)std::min(remaining / ITREE_NODE_MIN_SIZE, (size_t)INT32_MAX), model,
                "the number of nodes of a tree", xsink)) {
            return nullptr;
        }
        IsolationTree tree;
        tree.nodes.resize(node_count);
        for (int32_t n = 0; n < node_count; ++n) {
            ITreeNode& node = tree.nodes[n];
            node.feature = readInt32(ptr, remaining, xsink);
            if (*xsink) { return nullptr; }
            node.split_value = readScalar(ptr, remaining, xsink);
            if (*xsink) { return nullptr; }
            node.left = readInt32(ptr, remaining, xsink);
            if (*xsink) { return nullptr; }
            node.right = readInt32(ptr, remaining, xsink);
            if (*xsink) { return nullptr; }
            node.size = readInt32(ptr, remaining, xsink);
            if (*xsink) { return nullptr; }

            if (checkRange(node.size, 0, actual_sample_size, model, "the number of samples of a node", xsink)) {
                return nullptr;
            }
            if (node.feature == -1) {
                // an external node has no children
                if (node.left != -1 || node.right != -1) {
                    stateError(xsink, model, "external node %d must have no children", (int)n);
                    return nullptr;
                }
            } else if (checkRange(node.feature, 0, n_features - 1, model, "the feature index of a node", xsink)
                // the children of an internal node follow it in the node array
                || checkRange(node.left, n + 1, node_count - 1, model, "the left child index of a node", xsink)
                || checkRange(node.right, n + 1, node_count - 1, model, "the right child index of a node", xsink)) {
                return nullptr;
            } else if (node.left == node.right) {
                stateError(xsink, model, "internal node %d must have two different children", (int)n);
                return nullptr;
            }
        }
        trees.push_back(std::move(tree));
    }

    std::vector<std::string> field_names = readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    if (checkEnd(remaining, model, xsink)) {
        return nullptr;
    }

    std::unique_ptr<QoreIsolationForest> obj(new QoreIsolationForest(
        n_trees, sample_size, max_depth, threshold, 1));
    obj->n_features = n_features;
    obj->actual_sample_size = actual_sample_size;
    obj->trees = std::move(trees);
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
