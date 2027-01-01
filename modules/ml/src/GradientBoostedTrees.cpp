/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    GradientBoostedTrees.cpp

    GradientBoostedTrees implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_GradientBoostedTrees.h"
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

extern const TypedHashDecl* hashdeclGBTClassificationResult;
extern const TypedHashDecl* hashdeclGBTRegressionResult;
extern const TypedHashDecl* hashdeclFeatureImportanceInfo;

QoreGradientBoostedTrees::QoreGradientBoostedTrees(int n_estimators,
        double learning_rate, int max_depth, int min_samples_split,
        int min_samples_leaf, double subsample, const std::string& task,
        double validation_fraction, int n_iter_no_change, int64_t seed)
    : n_estimators(n_estimators), learning_rate(learning_rate),
      max_depth(max_depth), min_samples_split(min_samples_split),
      min_samples_leaf(min_samples_leaf), subsample(subsample),
      task(task), validation_fraction(validation_fraction),
      n_iter_no_change(n_iter_no_change),
      rng(seed == 0 ? std::random_device{}() : (unsigned)seed) {
}

void QoreGradientBoostedTrees::fit(const MatrixXd& X, const VectorXd& y,
        ExceptionSink* xsink, const std::vector<std::string>* names, const std::string* target) {
    MLStateLock lk(mtx);

    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-GBT-ERROR", "cannot fit on empty data");
        return;
    }
    if (X.rows() != y.size()) {
        xsink->raiseException("ML-GBT-ERROR",
            "X has " QLLD " rows but y has " QLLD " elements",
            (int64)((int64_t)X.rows()), (int64)((int64_t)y.size()));
        return;
    }

    if (checkDataSize(X, "ML-GBT-ERROR", xsink)
        || (task == "classification" && checkClassLabels(y, "ML-GBT-ERROR", xsink))) {
        return;
    }

    // the fit builds its state in the members; the previous state is moved aside and moved back when the fit fails
    // or is cancelled, so that the model is then as it was
    struct {
        int n_features;
        int n_classes;
        int actual_n_estimators;
        double initial_prediction;
        std::vector<double> initial_predictions;
        std::vector<double> classes;
        std::vector<FlatTree> trees;
    } saved = {n_features, n_classes, actual_n_estimators, initial_prediction, std::move(initial_predictions),
        std::move(classes), std::move(trees)};
    initial_predictions.clear();
    classes.clear();
    trees.clear();
    auto restoreModel = [this, &saved]() {
        n_features = saved.n_features;
        n_classes = saved.n_classes;
        actual_n_estimators = saved.actual_n_estimators;
        initial_prediction = saved.initial_prediction;
        initial_predictions = std::move(saved.initial_predictions);
        classes = std::move(saved.classes);
        trees = std::move(saved.trees);
    };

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
        // the trees are fitted on the same data: it is checked for values that are not numbers once
        int x_has_nan = X.hasNaN() ? 1 : 0;
        n_features = (int)X.cols();
        int n_samples = (int)X.rows();
        trees.clear();
        actual_n_estimators = 0;
        // the bytes of the trees fitted so far, and what the next one can need
        size_t held = 0;
        const size_t next = FlatTree::getFitBytes(n_samples, max_depth, 0);

        // Split train/validation if early stopping enabled
        int n_train = n_samples;
        int n_val = 0;
        std::vector<int> train_idx, val_idx;
        if (validation_fraction > 0 && validation_fraction < 1.0) {
            n_val = (int)(n_samples * validation_fraction);
            n_train = n_samples - n_val;
            std::vector<int> all_idx(n_samples);
            std::iota(all_idx.begin(), all_idx.end(), 0);
            std::shuffle(all_idx.begin(), all_idx.end(), rng);
            train_idx.assign(all_idx.begin(), all_idx.begin() + n_train);
            val_idx.assign(all_idx.begin() + n_train, all_idx.end());
        } else {
            train_idx.resize(n_train);
            std::iota(train_idx.begin(), train_idx.end(), 0);
        }

        if (task == "classification") {
            // Determine classes
            std::set<double> unique_classes;
            for (int i : train_idx) {
                unique_classes.insert(y(i));
            }
            classes.assign(unique_classes.begin(), unique_classes.end());
            n_classes = (int)classes.size();

            if (n_classes == 2) {
                // Binary classification: log-loss with sigmoid
                // F_0 = log(p / (1-p)) where p = mean(y == class_1)
                int pos_count = 0;
                for (int i : train_idx) {
                    if (y(i) == classes[1]) {
                        ++pos_count;
                    }
                }
                double p = (double)pos_count / n_train;
                p = std::max(1e-7, std::min(1.0 - 1e-7, p));
                initial_prediction = std::log(p / (1.0 - p));

                // Initialize F(x) for all training samples
                VectorXd F = VectorXd::Constant(n_samples, initial_prediction);

                double best_val_loss = std::numeric_limits<double>::max();
                int no_improve_count = 0;

                for (int m = 0; m < n_estimators; ++m) {
                    if ((m % 10) == 0 && m > 0) {
                        if (qore_check_cancel(xsink, "training gradient boosted trees")) {
                            restoreModel();
                            return;
                        }
                    }

                    // Compute residuals: y_binary - sigmoid(F)
                    VectorXd residuals(n_samples);
                    for (int i : train_idx) {
                        double y_bin = (y(i) == classes[1]) ? 1.0 : 0.0;
                        residuals(i) = y_bin - sigmoid(F(i));
                    }

                    // Subsample
                    std::vector<int> sample_idx;
                    if (subsample < 1.0) {
                        int n_sub = std::max(1, (int)(n_train * subsample));
                        sample_idx.resize(n_sub);
                        std::uniform_int_distribution<int> dist(0, n_train - 1);
                        for (int i = 0; i < n_sub; ++i) {
                            sample_idx[i] = train_idx[dist(rng)];
                        }
                    } else {
                        sample_idx = train_idx;
                    }

                    // Fit tree to residuals
                    if (mlCheckMemory(mlAddBytes(held, next), "GradientBoostedTrees fit", xsink)) {
                        restoreModel();
                        return;
                    }
                    FlatTree tree;
                    tree.fit(X, residuals, max_depth, min_samples_split,
                        min_samples_leaf, "mse", "regression", rng,
                        nullptr, &sample_idx, x_has_nan);
                    trees.push_back(std::move(tree));
                    held = mlAddBytes(held, trees.back().getBytes());
                    ++actual_n_estimators;

                    // Update F
                    for (int i = 0; i < n_samples; ++i) {
                        F(i) += learning_rate * trees.back().predict(X.row(i));
                    }

                    // Early stopping
                    if (n_val > 0) {
                        double val_loss = 0;
                        for (int i : val_idx) {
                            double y_bin = (y(i) == classes[1]) ? 1.0 : 0.0;
                            double p_val = sigmoid(F(i));
                            p_val = std::max(1e-7, std::min(1.0 - 1e-7, p_val));
                            val_loss -= y_bin * std::log(p_val)
                                + (1.0 - y_bin) * std::log(1.0 - p_val);
                        }
                        val_loss /= n_val;
                        if (val_loss < best_val_loss - 1e-7) {
                            best_val_loss = val_loss;
                            no_improve_count = 0;
                        } else {
                            ++no_improve_count;
                            if (no_improve_count >= n_iter_no_change) {
                                break;
                            }
                        }
                    }
                }
            } else {
                // Multiclass: one-vs-rest with softmax (K trees per round)
                // F_k(x) = log(prior_k) for each class k
                initial_predictions.resize(n_classes);
                for (int k = 0; k < n_classes; ++k) {
                    int count = 0;
                    for (int i : train_idx) {
                        if (y(i) == classes[k]) {
                            ++count;
                        }
                    }
                    double p = std::max(1e-7, (double)count / n_train);
                    initial_predictions[k] = std::log(p);
                }

                // the scores and the probabilities of each sample for each class
                if (mlCheckMemory(mlMatrixBytes(n_samples, n_classes, 2), "GradientBoostedTrees fit", xsink)) {
                    restoreModel();
                    return;
                }

                held = mlMatrixBytes(n_samples, n_classes, 2);

                // F[i][k] = raw score for sample i, class k
                MatrixXd F(n_samples, n_classes);
                for (int i = 0; i < n_samples; ++i) {
                    for (int k = 0; k < n_classes; ++k) {
                        F(i, k) = initial_predictions[k];
                    }
                }

                double best_val_loss = std::numeric_limits<double>::max();
                int no_improve_count = 0;

                for (int m = 0; m < n_estimators; ++m) {
                    if ((m % 10) == 0 && m > 0) {
                        if (qore_check_cancel(xsink, "training gradient boosted trees")) {
                            restoreModel();
                            return;
                        }
                    }

                    // Compute softmax probabilities for training samples
                    MatrixXd probs(n_samples, n_classes);
                    for (int i : train_idx) {
                        double max_f = F.row(i).maxCoeff();
                        double sum_exp = 0;
                        for (int k = 0; k < n_classes; ++k) {
                            probs(i, k) = std::exp(F(i, k) - max_f);
                            sum_exp += probs(i, k);
                        }
                        for (int k = 0; k < n_classes; ++k) {
                            probs(i, k) /= sum_exp;
                        }
                    }

                    // Subsample (shared across all K trees in this round)
                    std::vector<int> sample_idx;
                    if (subsample < 1.0) {
                        int n_sub = std::max(1, (int)(n_train * subsample));
                        sample_idx.resize(n_sub);
                        std::uniform_int_distribution<int> dist(0, n_train - 1);
                        for (int i = 0; i < n_sub; ++i) {
                            sample_idx[i] = train_idx[dist(rng)];
                        }
                    } else {
                        sample_idx = train_idx;
                    }

                    // Fit one tree per class: residual_k = y_one_hot_k - prob_k
                    for (int k = 0; k < n_classes; ++k) {
                        VectorXd residuals(n_samples);
                        for (int i : train_idx) {
                            double y_k = (y(i) == classes[k]) ? 1.0 : 0.0;
                            residuals(i) = y_k - probs(i, k);
                        }

                        if (mlCheckMemory(mlAddBytes(held, next), "GradientBoostedTrees fit", xsink)) {
                            restoreModel();
                            return;
                        }
                        FlatTree tree;
                        tree.fit(X, residuals, max_depth, min_samples_split,
                            min_samples_leaf, "mse", "regression", rng,
                            nullptr, &sample_idx, x_has_nan);
                        trees.push_back(std::move(tree));
                        held = mlAddBytes(held, trees.back().getBytes());
                    }
                    ++actual_n_estimators;

                    // Update F for all samples
                    int tree_base = (int)trees.size() - n_classes;
                    for (int i = 0; i < n_samples; ++i) {
                        for (int k = 0; k < n_classes; ++k) {
                            F(i, k) += learning_rate * trees[tree_base + k].predict(X.row(i));
                        }
                    }

                    // Early stopping on validation set
                    if (n_val > 0) {
                        double val_loss = 0;
                        for (int i : val_idx) {
                            // Compute softmax for validation sample
                            double max_f = F.row(i).maxCoeff();
                            double sum_exp = 0;
                            for (int k = 0; k < n_classes; ++k) {
                                sum_exp += std::exp(F(i, k) - max_f);
                            }
                            // Cross-entropy loss
                            for (int k = 0; k < n_classes; ++k) {
                                if (y(i) == classes[k]) {
                                    double p = std::exp(F(i, k) - max_f) / sum_exp;
                                    p = std::max(1e-7, p);
                                    val_loss -= std::log(p);
                                    break;
                                }
                            }
                        }
                        val_loss /= n_val;
                        if (val_loss < best_val_loss - 1e-7) {
                            best_val_loss = val_loss;
                            no_improve_count = 0;
                        } else {
                            ++no_improve_count;
                            if (no_improve_count >= n_iter_no_change) {
                                break;
                            }
                        }
                    }
                }
            }
        } else {
            // Regression: MSE loss
            // F_0 = mean(y)
            double sum = 0;
            for (int i : train_idx) {
                sum += y(i);
            }
            initial_prediction = sum / n_train;

            VectorXd F = VectorXd::Constant(n_samples, initial_prediction);

            double best_val_loss = std::numeric_limits<double>::max();
            int no_improve_count = 0;

            for (int m = 0; m < n_estimators; ++m) {
                if ((m % 10) == 0 && m > 0) {
                    if (qore_check_cancel(xsink, "training gradient boosted trees")) {
                        restoreModel();
                        return;
                    }
                }

                // Residuals = y - F
                VectorXd residuals = y - F;

                // Subsample
                std::vector<int> sample_idx;
                if (subsample < 1.0) {
                    int n_sub = std::max(1, (int)(n_train * subsample));
                    sample_idx.resize(n_sub);
                    std::uniform_int_distribution<int> dist(0, n_train - 1);
                    for (int i = 0; i < n_sub; ++i) {
                        sample_idx[i] = train_idx[dist(rng)];
                    }
                } else {
                    sample_idx = train_idx;
                }

                if (mlCheckMemory(mlAddBytes(held, next), "GradientBoostedTrees fit", xsink)) {
                    restoreModel();
                    return;
                }
                FlatTree tree;
                tree.fit(X, residuals, max_depth, min_samples_split,
                    min_samples_leaf, "mse", "regression", rng,
                    nullptr, &sample_idx, x_has_nan);
                trees.push_back(std::move(tree));
                held = mlAddBytes(held, trees.back().getBytes());
                ++actual_n_estimators;

                // Update F
                for (int i = 0; i < n_samples; ++i) {
                    F(i) += learning_rate * trees.back().predict(X.row(i));
                }

                // Early stopping
                if (n_val > 0) {
                    double val_loss = 0;
                    for (int i : val_idx) {
                        double diff = y(i) - F(i);
                        val_loss += diff * diff;
                    }
                    val_loss /= n_val;
                    if (val_loss < best_val_loss - 1e-7) {
                        best_val_loss = val_loss;
                        no_improve_count = 0;
                    } else {
                        ++no_improve_count;
                        if (no_improve_count >= n_iter_no_change) {
                            break;
                        }
                    }
                }
            }
        }
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-GBT-ERROR", "not enough memory to fit the gradient boosted trees");
        restoreModel();
        return;
    } catch (const std::length_error&) {
        xsink->raiseException("ML-GBT-ERROR", "not enough memory to fit the gradient boosted trees");
        restoreModel();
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

double QoreGradientBoostedTrees::predictRaw(const RowVectorXd& point) const {
    double F = initial_prediction;
    for (const auto& tree : trees) {
        F += learning_rate * tree.predict(point);
    }
    return F;
}

QoreHashNode* QoreGradientBoostedTrees::predictInternal(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    if (task == "classification" && n_classes == 2) {
        double raw = predictRaw(point);
        double prob_1 = sigmoid(raw);
        double prob_0 = 1.0 - prob_1;
        int predicted = (prob_1 >= 0.5) ? (int)classes[1] : (int)classes[0];
        double max_prob = std::max(prob_0, prob_1);

        ReferenceHolder<QoreHashNode> rv(
            new QoreHashNode(hashdeclGBTClassificationResult, xsink), xsink);
        rv->setKeyValue("predicted_class", (int64_t)predicted, xsink);
        rv->setKeyValue("max_probability", max_prob, xsink);

        ReferenceHolder<QoreListNode> prob_list(new QoreListNode(autoTypeInfo), xsink);
        prob_list->push(prob_0, xsink);
        prob_list->push(prob_1, xsink);
        rv->setKeyValue("probabilities", prob_list.release(), xsink);

        ReferenceHolder<QoreListNode> cls_list(new QoreListNode(autoTypeInfo), xsink);
        for (double c : classes) {
            cls_list->push(c, xsink);
        }
        rv->setKeyValue("classes", cls_list.release(), xsink);
        return rv.release();
    }

    if (task == "classification") {
        // Multiclass: softmax over K raw scores
        std::vector<double> raw_scores(n_classes);
        for (int k = 0; k < n_classes; ++k) {
            raw_scores[k] = initial_predictions[k];
        }
        // Each round has n_classes trees
        for (int m = 0; m < actual_n_estimators; ++m) {
            for (int k = 0; k < n_classes; ++k) {
                raw_scores[k] += learning_rate * trees[m * n_classes + k].predict(point);
            }
        }

        // Apply softmax
        double max_score = *std::max_element(raw_scores.begin(), raw_scores.end());
        std::vector<double> probs(n_classes);
        double sum_exp = 0;
        for (int k = 0; k < n_classes; ++k) {
            probs[k] = std::exp(raw_scores[k] - max_score);
            sum_exp += probs[k];
        }
        int best_class_idx = 0;
        double max_prob = 0;
        for (int k = 0; k < n_classes; ++k) {
            probs[k] /= sum_exp;
            if (probs[k] > max_prob) {
                max_prob = probs[k];
                best_class_idx = k;
            }
        }

        ReferenceHolder<QoreHashNode> rv(
            new QoreHashNode(hashdeclGBTClassificationResult, xsink), xsink);
        rv->setKeyValue("predicted_class", (int64_t)(int)classes[best_class_idx], xsink);
        rv->setKeyValue("max_probability", max_prob, xsink);
        ReferenceHolder<QoreListNode> prob_list(new QoreListNode(autoTypeInfo), xsink);
        for (int k = 0; k < n_classes; ++k) {
            prob_list->push(probs[k], xsink);
        }
        rv->setKeyValue("probabilities", prob_list.release(), xsink);
        ReferenceHolder<QoreListNode> cls_list(new QoreListNode(autoTypeInfo), xsink);
        for (double c : classes) {
            cls_list->push(c, xsink);
        }
        rv->setKeyValue("classes", cls_list.release(), xsink);
        return rv.release();
    }

    // Regression
    double prediction = predictRaw(point);
    ReferenceHolder<QoreHashNode> rv(
        new QoreHashNode(hashdeclGBTRegressionResult, xsink), xsink);
    rv->setKeyValue("prediction", prediction, xsink);
    return rv.release();
}

QoreHashNode* QoreGradientBoostedTrees::predictClassification(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictClassificationLocked(lk, point, xsink);
}

QoreHashNode* QoreGradientBoostedTrees::predictClassificationLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "classification") {
        xsink->raiseException("ML-GBT-ERROR",
            "model was configured for '%s', not classification", task.c_str());
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-GBT-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreHashNode* QoreGradientBoostedTrees::predictRegression(const RowVectorXd& point,
        ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictRegressionLocked(lk, point, xsink);
}

QoreHashNode* QoreGradientBoostedTrees::predictRegressionLocked(const StateLock& lk, const RowVectorXd& point,
        ExceptionSink* xsink) const {
    assert(&lk.model == this);

    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "regression") {
        xsink->raiseException("ML-GBT-ERROR",
            "model was configured for '%s', not regression", task.c_str());
        return nullptr;
    }
    if (point.size() != n_features) {
        xsink->raiseException("ML-GBT-ERROR",
            "input has %d features, expected %d", (int)point.size(), n_features);
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreGradientBoostedTrees::predictClassificationMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "classification") {
        xsink->raiseException("ML-GBT-ERROR",
            "model was configured for '%s', not classification", task.c_str());
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-GBT-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclGBTClassificationResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with GBT")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

QoreListNode* QoreGradientBoostedTrees::predictRegressionMatrix(const MatrixXd& X,
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR", "model has not been fitted");
        return nullptr;
    }
    if (task != "regression") {
        xsink->raiseException("ML-GBT-ERROR",
            "model was configured for '%s', not regression", task.c_str());
        return nullptr;
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-GBT-ERROR",
            "input has %d features, expected %d", (int)X.cols(), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> results(
        new QoreListNode(hashdeclGBTRegressionResult->getTypeInfo()), xsink);
    for (int64_t i = 0; i < X.rows(); ++i) {
        if ((i % 100) == 0 && i > 0) {
            if (qore_check_cancel(xsink, "predicting with GBT")) {
                return nullptr;
            }
        }
        QoreHashNode* result = predictInternal(X.row(i), xsink);
        if (*xsink) { return nullptr; }
        results->push(result, xsink);
    }
    return results.release();
}

QoreHashNode* QoreGradientBoostedTrees::getFeatureImportances(
        ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR", "model has not been fitted");
        return nullptr;
    }

    VectorXd imp = VectorXd::Zero(n_features);
    for (const auto& tree : trees) {
        imp += tree.featureImportances();
    }
    if (trees.size() > 0) {
        imp /= trees.size();
    }
    double total = imp.sum();
    if (total > 0) { imp /= total; }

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

QoreListNode* QoreGradientBoostedTrees::getTreesData(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR",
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

QoreListNode* QoreGradientBoostedTrees::getInitialPredictions(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (double p : initial_predictions) {
        rv->push(p, xsink);
    }
    return rv.release();
}

QoreListNode* QoreGradientBoostedTrees::getClasses(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-GBT-ERROR",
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

std::vector<uint8_t> QoreGradientBoostedTrees::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeInt32(buf, n_estimators);
    MLSerialization::writeScalar(buf, learning_rate);
    MLSerialization::writeInt32(buf, max_depth);
    MLSerialization::writeInt32(buf, min_samples_split);
    MLSerialization::writeInt32(buf, min_samples_leaf);
    MLSerialization::writeScalar(buf, subsample);
    MLSerialization::writeString(buf, task);
    MLSerialization::writeScalar(buf, validation_fraction);
    MLSerialization::writeInt32(buf, n_iter_no_change);
    MLSerialization::writeScalar(buf, initial_prediction);
    MLSerialization::writeInt32(buf, (int32_t)initial_predictions.size());
    for (double ip : initial_predictions) {
        MLSerialization::writeScalar(buf, ip);
    }
    MLSerialization::writeInt32(buf, actual_n_estimators);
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

QoreGradientBoostedTrees* QoreGradientBoostedTrees::deserializeState(
        const uint8_t* data, size_t len, ExceptionSink* xsink) {
    using namespace MLSerialization;
    const uint8_t* ptr = data;
    size_t remaining = len;

    int n_est = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double lr = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int md = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int mss = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int msl = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double ss = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string task = readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double vf = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int ninc = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double init_pred = readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> init_preds = readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int actual = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int nf = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int nc = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<double> cls = readDoubleVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    auto fnames = readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string tf = readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int nt = readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    static const char* model = "GradientBoostedTrees";
    bool classification = task == "classification";
    if (checkOneOf(task, {"classification", "regression"}, model, "task", xsink)
        || checkRange(n_est, 1, INT32_MAX, model, "n_estimators", xsink)
        || checkRange(actual, 1, n_est, model, "the number of boosting rounds", xsink)
        || checkRange(nf, 1, INT32_MAX, model, "the number of features", xsink)
        || checkSize(nc, (int64_t)cls.size(), model, "the number of classes", xsink)
        || (classification
            ? checkRange(nc, 1, INT32_MAX, model, "the number of classes", xsink)
            : checkSize(nc, 0, model, "the number of classes of a regression model", xsink))) {
        return nullptr;
    }
    // the same comparisons as the constructor
    if (lr <= 0) {
        stateError(xsink, model, "learning_rate is %g but must be greater than 0", lr);
        return nullptr;
    }
    if (ss <= 0 || ss > 1.0) {
        stateError(xsink, model, "subsample is %g but must be in (0, 1.0]", ss);
        return nullptr;
    }
    // the number of trees: one per round, or one per class and round for more or fewer than 2 classes
    int64_t expected_trees = actual;
    if (classification) {
        // the class labels are sorted and unique and are converted to integers
        for (size_t i = 0; i < cls.size(); ++i) {
            if (checkValueRange(cls[i], INT32_MIN, INT32_MAX, model, "a class label", xsink)) {
                return nullptr;
            }
            if (i && !(cls[i - 1] < cls[i])) {
                stateError(xsink, model, "the class labels must be sorted in ascending order without duplicates");
                return nullptr;
            }
        }
        if (checkFinite(init_pred, model, "the initial prediction", xsink)
            || checkFinite(init_preds, model, "the initial predictions", xsink)) {
            return nullptr;
        }
        if (nc != 2) {
            if (checkSize(init_preds.size(), nc, model, "the number of initial predictions", xsink)) {
                return nullptr;
            }
            expected_trees *= nc;
        }
    } else if (checkSize(init_preds.size(), 0, model, "the number of initial predictions of a regression model",
            xsink)) {
        return nullptr;
    }
    if (checkSize(nt, expected_trees, model, "the number of trees", xsink)
        // each tree is written in more than 5 32-bit integers
        || checkRange(nt, 0, (int64_t)(remaining / (5 * sizeof(int32_t))), model, "the number of trees", xsink)) {
        return nullptr;
    }

    std::vector<FlatTree> trees;
    trees.reserve(nt);
    for (int i = 0; i < nt; ++i) {
        FlatTree tree = FlatTree::deserialize(ptr, remaining, xsink);
        if (*xsink) { return nullptr; }
        // each tree is a regression tree fitted on all features
        if (checkSize(tree.n_features, nf, model, "the number of features of a tree", xsink)
            || checkSize(tree.n_classes, 0, model, "the number of classes of a tree", xsink)) {
            return nullptr;
        }
        trees.push_back(std::move(tree));
    }
    if (checkEnd(remaining, model, xsink)) {
        return nullptr;
    }

    auto* gbt = new QoreGradientBoostedTrees(n_est, lr, md, mss, msl, ss, task, vf, ninc, 42);
    gbt->initial_prediction = init_pred;
    gbt->initial_predictions = std::move(init_preds);
    gbt->actual_n_estimators = actual;
    gbt->n_features = nf;
    gbt->n_classes = nc;
    gbt->classes = std::move(cls);
    gbt->field_names = std::move(fnames);
    gbt->target_field = std::move(tf);
    gbt->trees = std::move(trees);
    gbt->fitted = true;
    return gbt;
}
