/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    GMM.cpp

    Qore ml module - Gaussian Mixture Model implementation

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

#include "QC_GMM.h"
#include "ml_serialization.h"

#include <algorithm>
#include <numeric>
#include <cmath>
#include <new>
#include <limits>
#include <cassert>

// Extern declaration for hashdecl (defined in ml-module.cpp)
extern const TypedHashDecl* hashdeclGMMResult;

static constexpr double LOG_2PI = 1.8378770664093454836;
//! Regularization added to every covariance diagonal
static constexpr double COVARIANCE_REG = 1e-6;
//! Responsibility mass below which a component is treated as having no data
static constexpr double MIN_RESPONSIBILITY = 1e-12;
//! Maximum number of Lloyd's iterations used to refine the k-means++ initialization
static constexpr int KMEANS_INIT_MAX_ITERATIONS = 100;

QoreGMM::QoreGMM(int n_components, int max_iterations, double tolerance,
    int64_t seed, const std::string& covariance_type)
    : n_components(n_components), max_iterations(max_iterations),
      tolerance(tolerance), covariance_type(covariance_type) {
    if (seed == 0) {
        std::random_device rd;
        rng.seed(rd());
    } else {
        rng.seed(static_cast<unsigned>(seed));
    }
}

void QoreGMM::initializeKMeansPP(const MatrixXd& data) {
    int n = static_cast<int>(data.rows());

    // Choose first center randomly
    std::uniform_int_distribution<int> dist(0, n - 1);
    means.resize(n_components);
    means[0] = data.row(dist(rng)).transpose();

    // k-means++ initialization for remaining centers
    VectorXd min_distances(n);
    for (int c = 1; c < n_components; ++c) {
        for (int i = 0; i < n; ++i) {
            double min_d = std::numeric_limits<double>::max();
            for (int j = 0; j < c; ++j) {
                double d_val = (data.row(i).transpose() - means[j]).squaredNorm();
                if (d_val < min_d) {
                    min_d = d_val;
                }
            }
            min_distances(i) = min_d;
        }

        double total = min_distances.sum();
        // all distances are zero, or they have no finite sum (values that are not numbers or too large): choose
        // uniformly
        if (!(total > 0.0) || !std::isfinite(total)) {
            means[c] = data.row(dist(rng)).transpose();
            continue;
        }

        std::uniform_real_distribution<double> uni(0.0, total);
        double target = uni(rng);
        double cumsum = 0.0;
        int chosen = -1;
        int last_positive = -1;
        for (int i = 0; i < n; ++i) {
            // a point that is already a center has no weight and must never be chosen again, even when
            // the random target is exactly 0
            if (min_distances(i) <= 0.0) {
                continue;
            }
            last_positive = i;
            cumsum += min_distances(i);
            if (cumsum >= target) {
                chosen = i;
                break;
            }
        }
        if (chosen < 0) {
            // rounding left the cumulative sum just below the target
            chosen = last_positive;
        }
        assert(chosen >= 0);
        means[c] = data.row(chosen).transpose();
    }

    // Covariances start as the overall per-feature variance, so the initial components match the scale of
    // the data; a component that the k-means refinement leaves empty keeps this covariance
    VectorXd overall_mean = data.colwise().mean().transpose();
    VectorXd overall_var = (data.rowwise() - overall_mean.transpose()).array().square().colwise().sum().transpose()
        / static_cast<double>(n);
    overall_var.array() += COVARIANCE_REG;
    covariances.resize(n_components);
    for (int c = 0; c < n_components; ++c) {
        covariances[c] = overall_var.asDiagonal();
    }

    // Initialize equal weights
    weights = VectorXd::Constant(n_components, 1.0 / n_components);
}

void QoreGMM::refineInitialization(const MatrixXd& data) {
    int n = static_cast<int>(data.rows());

    // Lloyd's k-means iterations starting from the k-means++ centers; k-means++ only picks seed points, and
    // two seeds in the same well-separated group leave EM in a local optimum that splits that group and
    // merges the others; Lloyd's iterations move such a seed to the group that has no center
    std::vector<int> labels(n, -1);
    for (int iter = 0; iter < KMEANS_INIT_MAX_ITERATIONS; ++iter) {
        bool changed = false;
        for (int i = 0; i < n; ++i) {
            int best = 0;
            double best_d = std::numeric_limits<double>::max();
            for (int c = 0; c < n_components; ++c) {
                double d_val = (data.row(i).transpose() - means[c]).squaredNorm();
                if (d_val < best_d) {
                    best_d = d_val;
                    best = c;
                }
            }
            if (labels[i] != best) {
                labels[i] = best;
                changed = true;
            }
        }
        if (!changed) {
            break;
        }
        std::vector<int> counts(n_components, 0);
        std::vector<VectorXd> sums(n_components, VectorXd::Zero(n_features));
        for (int i = 0; i < n; ++i) {
            sums[labels[i]] += data.row(i).transpose();
            ++counts[labels[i]];
        }
        for (int c = 0; c < n_components; ++c) {
            // an empty cluster keeps its previous center
            if (counts[c]) {
                means[c] = sums[c] / static_cast<double>(counts[c]);
            }
        }
    }

    // Initial weights, means and covariances come from the hard k-means assignment
    MatrixXd responsibilities = MatrixXd::Zero(n, n_components);
    for (int i = 0; i < n; ++i) {
        assert(labels[i] >= 0 && labels[i] < n_components);
        responsibilities(i, labels[i]) = 1.0;
    }
    mStep(data, responsibilities);
}

double QoreGMM::logProbDensity(const RowVectorXd& point, int comp) const {
    int d = n_features;
    VectorXd diff = point.transpose() - means[comp];

    if (covariance_type == "diagonal") {
        // For diagonal covariances, compute efficiently
        VectorXd diag = covariances[comp].diagonal();
        double log_det = diag.array().log().sum();
        double mahal = (diff.array().square() / diag.array()).sum();
        return -0.5 * (d * LOG_2PI + log_det + mahal);
    } else {
        // Full covariance - use LLT decomposition for stability
        Eigen::LLT<MatrixXd> llt(covariances[comp]);
        if (llt.info() != Eigen::Success) {
            // Fallback: add more regularization
            MatrixXd reg_cov = covariances[comp] + MatrixXd::Identity(d, d) * 1e-4;
            Eigen::LLT<MatrixXd> llt2(reg_cov);
            if (llt2.info() != Eigen::Success) {
                return -std::numeric_limits<double>::max();
            }
            VectorXd solved = llt2.solve(diff);
            double mahal = diff.dot(solved);
            double log_det = 2.0 * llt2.matrixL().toDenseMatrix().diagonal().array().log().sum();
            return -0.5 * (d * LOG_2PI + log_det + mahal);
        }
        VectorXd solved = llt.solve(diff);
        double mahal = diff.dot(solved);
        double log_det = 2.0 * llt.matrixL().toDenseMatrix().diagonal().array().log().sum();
        return -0.5 * (d * LOG_2PI + log_det + mahal);
    }
}

MatrixXd QoreGMM::eStep(const MatrixXd& data) const {
    int n = static_cast<int>(data.rows());
    MatrixXd responsibilities(n, n_components);

    for (int i = 0; i < n; ++i) {
        // Compute log probabilities for each component
        VectorXd log_probs(n_components);
        double max_log_prob = -std::numeric_limits<double>::max();

        for (int c = 0; c < n_components; ++c) {
            log_probs(c) = std::log(weights(c)) + logProbDensity(data.row(i), c);
            if (log_probs(c) > max_log_prob) {
                max_log_prob = log_probs(c);
            }
        }

        // Log-sum-exp trick for numerical stability
        double sum_exp = 0.0;
        for (int c = 0; c < n_components; ++c) {
            sum_exp += std::exp(log_probs(c) - max_log_prob);
        }
        double log_sum = max_log_prob + std::log(sum_exp);

        for (int c = 0; c < n_components; ++c) {
            responsibilities(i, c) = std::exp(log_probs(c) - log_sum);
        }
    }

    return responsibilities;
}

void QoreGMM::mStep(const MatrixXd& data, const MatrixXd& responsibilities) {
    int n = static_cast<int>(data.rows());
    int d = n_features;
    double reg = COVARIANCE_REG;

    for (int c = 0; c < n_components; ++c) {
        double resp_sum = responsibilities.col(c).sum();

        // Update weight
        weights(c) = resp_sum / n;
        if (weights(c) < 1e-10) {
            weights(c) = 1e-10;
        }

        // A component with no responsibility mass keeps its mean and covariance; dividing by the mass
        // would make them NaN
        if (resp_sum < MIN_RESPONSIBILITY) {
            continue;
        }

        // Update mean
        VectorXd new_mean = VectorXd::Zero(d);
        for (int i = 0; i < n; ++i) {
            new_mean += responsibilities(i, c) * data.row(i).transpose();
        }
        means[c] = new_mean / resp_sum;

        // Update covariance
        if (covariance_type == "diagonal") {
            VectorXd diag = VectorXd::Zero(d);
            for (int i = 0; i < n; ++i) {
                VectorXd diff = data.row(i).transpose() - means[c];
                diag += responsibilities(i, c) * diff.array().square().matrix();
            }
            diag /= resp_sum;
            // Regularize diagonal
            diag.array() += reg;
            covariances[c] = diag.asDiagonal();
        } else {
            MatrixXd cov = MatrixXd::Zero(d, d);
            for (int i = 0; i < n; ++i) {
                VectorXd diff = data.row(i).transpose() - means[c];
                cov += responsibilities(i, c) * (diff * diff.transpose());
            }
            cov /= resp_sum;
            // Regularize
            cov += MatrixXd::Identity(d, d) * reg;
            covariances[c] = cov;
        }
    }

    // Normalize weights
    double weight_sum = weights.sum();
    weights /= weight_sum;
}

double QoreGMM::computeLogLikelihood(const MatrixXd& data) const {
    int n = static_cast<int>(data.rows());
    double total_ll = 0.0;

    for (int i = 0; i < n; ++i) {
        VectorXd log_probs(n_components);
        double max_log_prob = -std::numeric_limits<double>::max();

        for (int c = 0; c < n_components; ++c) {
            log_probs(c) = std::log(weights(c)) + logProbDensity(data.row(i), c);
            if (log_probs(c) > max_log_prob) {
                max_log_prob = log_probs(c);
            }
        }

        double sum_exp = 0.0;
        for (int c = 0; c < n_components; ++c) {
            sum_exp += std::exp(log_probs(c) - max_log_prob);
        }
        total_ll += max_log_prob + std::log(sum_exp);
    }

    return total_ll;
}

void QoreGMM::fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    StateLock lk(*this);
    fitLocked(lk, data, xsink, names);
}

void QoreGMM::fitLocked(const StateLock& lk,
    const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names) {
    assert(&lk.model == this);
    try {
        if (data.rows() == 0 || data.cols() == 0) {
            xsink->raiseException("ML-GMM-ERROR",
                "cannot fit on empty data: provide at least one sample with one feature");
            return;
        }

        if (data.rows() > INT32_MAX || data.cols() > INT32_MAX) {
            xsink->raiseException("ML-GMM-ERROR", "the number of rows and columns must each be at most %d", INT32_MAX);
            return;
        }
        int n = static_cast<int>(data.rows());
        if (n < n_components) {
            xsink->raiseException("ML-GMM-ERROR",
                "n_components (%d) is larger than the number of samples (%d)",
                n_components, n);
            return;
        }

        // the field names change with the model
        std::vector<std::string> new_names;
        if (names) {
            new_names = *names;
        }

        // a fit that fails or is cancelled leaves the model as it was before the fit: its state is moved aside here
        // and moved back unless the fit succeeds
        struct PreviousState {
            QoreGMM& m;
            std::vector<VectorXd> means;
            std::vector<MatrixXd> covariances;
            VectorXd weights;
            std::mt19937 rng;
            double log_likelihood;
            int n_features;
            int batch_count;
            bool fitted;
            bool keep = false;

            PreviousState(QoreGMM& m) : m(m), means(std::move(m.means)), covariances(std::move(m.covariances)),
                    weights(std::move(m.weights)), rng(m.rng), log_likelihood(m.log_likelihood),
                    n_features(m.n_features), batch_count(m.batch_count), fitted(m.fitted) {
            }

            ~PreviousState() {
                if (!keep) {
                    m.means = std::move(means);
                    m.covariances = std::move(covariances);
                    m.weights = std::move(weights);
                    m.rng = rng;
                    m.log_likelihood = log_likelihood;
                    m.n_features = n_features;
                    m.batch_count = batch_count;
                    m.fitted = fitted;
                }
            }
        } previous(*this);

        n_features = static_cast<int>(data.cols());

        // the covariance matrices and three more for a calculation, and the shares of each sample in the components
        if (mlCheckMemory(mlAddBytes(mlMatrixBytes(n_features, n_features, static_cast<size_t>(n_components) + 3),
                mlMatrixBytes(data.rows(), n_components)), "GaussianMixture fit", xsink)) {
            return;
        }

        // Initialize parameters using k-means++ seeding refined by Lloyd's k-means iterations
        initializeKMeansPP(data);
        refineInitialization(data);

        // EM iterations
        double prev_ll = -std::numeric_limits<double>::max();
        for (int iter = 0; iter < max_iterations; ++iter) {
            if (qore_check_cancel(xsink, "GMM fit")) {
                return;
            }

            // E-step
            MatrixXd responsibilities = eStep(data);

            // M-step
            mStep(data, responsibilities);

            // Check convergence
            double ll = computeLogLikelihood(data);
            if (std::abs(ll - prev_ll) < tolerance) {
                log_likelihood = ll;
                break;
            }
            prev_ll = ll;
            log_likelihood = ll;
        }

        fitted = true;
        batch_count = 1;
        if (names) {
            field_names.swap(new_names);
        }
        previous.keep = true;
    } catch (const std::bad_alloc&) {
        // the model keeps its previous state
        xsink->raiseException("ML-GMM-ERROR", "the parameters of %d components of " QLLD " features do not fit in "
            "the available memory", n_components, (int64)data.cols());
    }
}

void QoreGMM::update(const MatrixXd& data, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    try {
        if (!fitted) {
            xsink->raiseException("ML-GMM-ERROR",
                "model has not been fitted: call fit() or fitMatrix() before update()");
            return;
        }
        if (data.cols() != n_features) {
            xsink->raiseException("ML-GMM-ERROR",
                "input has %d features but model was trained with %d features",
                static_cast<int>(data.cols()), n_features);
            return;
        }
        if (data.rows() == 0) {
            xsink->raiseException("ML-GMM-ERROR",
                "cannot update on empty data");
            return;
        }
        if (data.rows() > INT32_MAX) {
            xsink->raiseException("ML-GMM-ERROR", "the number of rows must be at most %d", INT32_MAX);
            return;
        }

        if (qore_check_cancel(xsink, "GMM update")) {
            return;
        }

        // the covariance matrices are there once more until the update is complete, and three for a calculation
        if (mlCheckMemory(mlAddBytes(mlMatrixBytes(n_features, n_features, static_cast<size_t>(n_components) + 3),
                mlMatrixBytes(data.rows(), n_components)), "GaussianMixture update", xsink)) {
            return;
        }

        // the new parameters are built aside and replace the model's parameters only when the update succeeds
        // the batch count saturates at its maximum, where the learning rate no longer changes
        int next_batch_count = batch_count < INT32_MAX - 1 ? batch_count + 1 : batch_count;
        double eta = 1.0 / (next_batch_count + 1.0);

        // E-step: compute responsibilities on new data using current parameters
        MatrixXd responsibilities = eStep(data);

        // Compute new parameters from the new batch only
        int n = static_cast<int>(data.rows());
        int d = n_features;
        double reg = COVARIANCE_REG;

        std::vector<VectorXd> new_means(n_components);
        std::vector<MatrixXd> new_covariances(n_components);
        VectorXd new_weights(n_components);

        for (int c = 0; c < n_components; ++c) {
            double resp_sum = responsibilities.col(c).sum();

            // New weight from this batch
            new_weights(c) = resp_sum / n;
            if (new_weights(c) < 1e-10) {
                new_weights(c) = 1e-10;
            }

            // A component that this batch gives no responsibility mass keeps its mean and covariance
            if (resp_sum < MIN_RESPONSIBILITY) {
                new_means[c] = means[c];
                new_covariances[c] = covariances[c];
                continue;
            }

            // New mean from this batch
            VectorXd nm = VectorXd::Zero(d);
            for (int i = 0; i < n; ++i) {
                nm += responsibilities(i, c) * data.row(i).transpose();
            }
            new_means[c] = nm / resp_sum;

            // New covariance from this batch
            if (covariance_type == "diagonal") {
                VectorXd diag = VectorXd::Zero(d);
                for (int i = 0; i < n; ++i) {
                    VectorXd diff = data.row(i).transpose() - new_means[c];
                    diag += responsibilities(i, c) * diff.array().square().matrix();
                }
                diag /= resp_sum;
                diag.array() += reg;
                new_covariances[c] = diag.asDiagonal();
            } else {
                MatrixXd cov = MatrixXd::Zero(d, d);
                for (int i = 0; i < n; ++i) {
                    VectorXd diff = data.row(i).transpose() - new_means[c];
                    cov += responsibilities(i, c) * (diff * diff.transpose());
                }
                cov /= resp_sum;
                cov += MatrixXd::Identity(d, d) * reg;
                new_covariances[c] = cov;
            }
        }

        // Blend old and new parameters
        for (int c = 0; c < n_components; ++c) {
            new_means[c] = (1.0 - eta) * means[c] + eta * new_means[c];
            new_covariances[c] = (1.0 - eta) * covariances[c] + eta * new_covariances[c];
            new_weights(c) = (1.0 - eta) * weights(c) + eta * new_weights(c);
        }

        // Normalize weights to sum to 1
        double weight_sum = new_weights.sum();
        new_weights /= weight_sum;

        // Recompute log-likelihood on this batch with the new parameters, which are swapped back when it fails
        means.swap(new_means);
        covariances.swap(new_covariances);
        weights.swap(new_weights);
        try {
            log_likelihood = computeLogLikelihood(data);
        } catch (const std::bad_alloc&) {
            means.swap(new_means);
            covariances.swap(new_covariances);
            weights.swap(new_weights);
            throw;
        }
        batch_count = next_batch_count;
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-GMM-ERROR", "the update of " QLLD " rows does not fit in the available memory",
            (int64)data.rows());
    }
}

QoreHashNode* QoreGMM::predictInternal(const RowVectorXd& point, ExceptionSink* xsink) const {
    if (point.size() != n_features) {
        xsink->raiseException("ML-GMM-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(point.size()), n_features);
        return nullptr;
    }

    // Compute responsibilities for this point
    VectorXd log_probs(n_components);
    double max_log_prob = -std::numeric_limits<double>::max();

    for (int c = 0; c < n_components; ++c) {
        log_probs(c) = std::log(weights(c)) + logProbDensity(point, c);
        if (log_probs(c) > max_log_prob) {
            max_log_prob = log_probs(c);
        }
    }

    // Log-sum-exp
    double sum_exp = 0.0;
    for (int c = 0; c < n_components; ++c) {
        sum_exp += std::exp(log_probs(c) - max_log_prob);
    }
    double log_sum = max_log_prob + std::log(sum_exp);

    // Compute probabilities and find best cluster
    ReferenceHolder<QoreListNode> probs_list(new QoreListNode(autoTypeInfo), xsink);
    double max_prob = -1.0;
    int best_cluster = 0;

    for (int c = 0; c < n_components; ++c) {
        double prob = std::exp(log_probs(c) - log_sum);
        probs_list->push(prob, xsink);
        if (prob > max_prob) {
            max_prob = prob;
            best_cluster = c;
        }
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclGMMResult, xsink), xsink);
    rv->setKeyValue("cluster", static_cast<int64>(best_cluster), xsink);
    rv->setKeyValue("max_probability", max_prob, xsink);
    rv->setKeyValue("probabilities", probs_list.release(), xsink);
    rv->setKeyValue("log_likelihood", log_sum, xsink);

    return rv.release();
}

QoreHashNode* QoreGMM::predict(const RowVectorXd& point, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictLocked(lk, point, xsink);
}

QoreHashNode* QoreGMM::predictLocked(const StateLock& lk, const RowVectorXd& point, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-GMM-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predict()");
        return nullptr;
    }
    return predictInternal(point, xsink);
}

QoreListNode* QoreGMM::predictMatrix(const MatrixXd& data, ExceptionSink* xsink) const {
    StateLock lk(*this);
    return predictMatrixLocked(lk, data, xsink);
}

QoreListNode* QoreGMM::predictMatrixLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) const {
    assert(&lk.model == this);
    if (!fitted) {
        xsink->raiseException("ML-GMM-ERROR",
            "model has not been fitted: call fit() or fitMatrix() before predictMatrix()");
        return nullptr;
    }

    if (data.cols() != n_features) {
        xsink->raiseException("ML-GMM-ERROR",
            "input has %d features but model was trained with %d features",
            static_cast<int>(data.cols()), n_features);
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclGMMResult->getTypeInfo()), xsink);
    for (Eigen::Index i = 0; i < data.rows(); ++i) {
        if (i % 100 == 0 && qore_check_cancel(xsink, "GMM predictMatrix")) {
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

QoreListNode* QoreGMM::getMeans(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-GMM-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (int c = 0; c < n_components; ++c) {
        ReferenceHolder<QoreListNode> mean_list(new QoreListNode(autoTypeInfo), xsink);
        for (int j = 0; j < n_features; ++j) {
            mean_list->push(means[c](j), xsink);
        }
        rv->push(mean_list.release(), xsink);
    }
    return rv.release();
}

double QoreGMM::getLogLikelihood(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    if (!fitted) {
        xsink->raiseException("ML-GMM-ERROR",
            "model has not been fitted: call fit() or fitMatrix() first");
        return 0.0;
    }
    return log_likelihood;
}

std::vector<uint8_t> QoreGMM::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    // Hyperparameters
    MLSerialization::writeInt32(buf, n_components);
    MLSerialization::writeInt32(buf, max_iterations);
    MLSerialization::writeScalar(buf, tolerance);
    MLSerialization::writeString(buf, covariance_type);
    // Model state
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, batch_count);
    MLSerialization::writeScalar(buf, log_likelihood);
    // Means: n_components vectors
    MLSerialization::writeInt32(buf, static_cast<int32_t>(means.size()));
    for (const auto& m : means) {
        MLSerialization::writeVector(buf, m);
    }
    // Covariances: n_components matrices
    MLSerialization::writeInt32(buf, static_cast<int32_t>(covariances.size()));
    for (const auto& cov : covariances) {
        MLSerialization::writeMatrix(buf, cov);
    }
    // Weights
    MLSerialization::writeVector(buf, weights);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QoreGMM* QoreGMM::deserializeState(const uint8_t* data, size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t n_components = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t max_iterations = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double tolerance = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::string covariance_type = MLSerialization::readString(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t n_features = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t batch_count = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    double log_likelihood = MLSerialization::readScalar(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844); the counts are
    // checked before they size anything: each mean vector takes at least 4 bytes and each covariance matrix 8
    using namespace MLSerialization;
    if (checkRange(n_components, 1, INT32_MAX, "GMM", "n_components", xsink)) {
        return nullptr;
    }
    int32_t means_count = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    if (checkSize(means_count, n_components, "GMM", "the number of means", xsink)
        || checkRange(means_count, 1, remaining / 4, "GMM", "the number of means", xsink)) {
        return nullptr;
    }
    std::vector<VectorXd> means;
    means.reserve(means_count);
    for (int32_t i = 0; i < means_count; ++i) {
        means.push_back(MLSerialization::readVector(ptr, remaining, xsink));
        if (*xsink) { return nullptr; }
    }

    int32_t cov_count = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    if (checkSize(cov_count, n_components, "GMM", "the number of covariance matrices", xsink)
        || checkRange(cov_count, 1, remaining / 8, "GMM", "the number of covariance matrices", xsink)) {
        return nullptr;
    }
    std::vector<MatrixXd> covariances;
    covariances.reserve(cov_count);
    for (int32_t i = 0; i < cov_count; ++i) {
        covariances.push_back(MLSerialization::readMatrix(ptr, remaining, xsink));
        if (*xsink) { return nullptr; }
    }

    VectorXd weights = MLSerialization::readVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    std::vector<std::string> field_names = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    if (checkEnd(remaining, "GMM", xsink)
        || checkOneOf(covariance_type, {"full", "diagonal"}, "GMM", "covariance_type", xsink)
        || checkRange(max_iterations, 1, INT32_MAX, "GMM", "max_iterations", xsink)
        || checkRange(n_features, 1, INT32_MAX, "GMM", "the number of features", xsink)
        || checkRange(batch_count, 1, INT32_MAX - 1, "GMM", "the batch count", xsink)
        || checkSize(weights.size(), n_components, "GMM", "the number of weights", xsink)) {
        return nullptr;
    }
    for (int32_t c = 0; c < n_components; ++c) {
        if (checkSize(means[c].size(), n_features, "GMM", "the size of a mean vector", xsink)
            || checkSize(covariances[c].rows(), n_features, "GMM", "the number of rows of a covariance matrix",
                xsink)
            || checkSize(covariances[c].cols(), n_features, "GMM",
                "the number of columns of a covariance matrix", xsink)) {
            return nullptr;
        }
    }

    std::unique_ptr<QoreGMM> obj(new QoreGMM(n_components, max_iterations, tolerance,
        1, covariance_type));
    obj->n_features = n_features;
    obj->batch_count = batch_count;
    obj->log_likelihood = log_likelihood;
    obj->means = std::move(means);
    obj->covariances = std::move(covariances);
    obj->weights = std::move(weights);
    obj->field_names = std::move(field_names);
    obj->fitted = true;
    return obj.release();
}
