/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    PolynomialFeatures.cpp

    PolynomialFeatures implementation

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#include "QC_PolynomialFeatures.h"
#include "ml_serialization.h"

#include <memory>
#include <new>

QorePolynomialFeatures::QorePolynomialFeatures(int degree, bool include_bias,
    bool interaction_only)
    : degree(degree), include_bias(include_bias), interaction_only(interaction_only) {
}

//! the largest number of terms of a model
static constexpr uint64_t POLY_MAX_TERMS = 1ull << 24;
//! the largest number of feature indices in all terms of a model
static constexpr uint64_t POLY_MAX_TERM_INDICES = 1ull << 26;

//! sets @p n_terms to the number of terms that generateTerms() makes; returns false if they exceed the limits
/** per degree k, the terms are the combinations of k features with repetition, C(nf + k - 1, k), or without it,
    C(nf, k); each count follows from the one of the degree before
*/
static bool polyCountTerms(int64_t degree, bool include_bias, bool interaction_only, int64_t nf,
        uint64_t& n_terms) {
    n_terms = include_bias ? 1 : 0;
    uint64_t n_indices = 0;
    uint64_t count = 1;
    for (int64_t k = 1; k <= degree; ++k) {
        if (interaction_only) {
            count = count * (uint64_t)(nf - k + 1) / (uint64_t)k;
        } else {
            count = count * (uint64_t)(nf + k - 1) / (uint64_t)k;
        }
        if (!count) {
            break;
        }
        n_terms += count;
        n_indices += count * (uint64_t)k;
        if (n_terms > POLY_MAX_TERMS || n_indices > POLY_MAX_TERM_INDICES) {
            return false;
        }
        // without repetition there are no terms of more features than there are
        if (interaction_only && k >= nf) {
            break;
        }
    }
    return true;
}

int QorePolynomialFeatures::checkTerms(uint64_t n_terms, int64_t features, ExceptionSink* xsink) const {
    // each term is a list of up to degree feature indices, which are all different for interaction terms
    size_t indices = interaction_only ? std::min(static_cast<int64_t>(degree), features) : degree;
    return mlCheckMemory(mlBytes(n_terms, sizeof(Term) + mlBytes(indices, sizeof(int))), "PolynomialFeatures terms",
        xsink);
}

void QorePolynomialFeatures::generateTerms() {
    terms.clear();

    // Bias term (degree 0): constant 1
    if (include_bias) {
        terms.push_back(Term{{}});
    }

    // Degree 1: individual features
    for (int f = 0; f < n_features; ++f) {
        terms.push_back(Term{{f}});
    }

    // Degrees 2..degree: combinations with repetition (or without for interaction_only)
    for (int d = 2; d <= degree; ++d) {
        // interaction terms of more features than there are have none
        if (interaction_only && d > n_features) {
            break;
        }
        // Generate all sorted combinations of d features from [0, n_features)
        // For interaction_only: all features in the combination must be distinct
        // For full polynomial: features can repeat (e.g., x0*x0 = x0^2)
        std::vector<int> combo(d, 0);
        while (true) {
            // Check if this combination is valid
            bool valid = true;
            if (interaction_only) {
                // All indices must be strictly increasing (no repeated features)
                for (int i = 1; i < d; ++i) {
                    if (combo[i] <= combo[i - 1]) {
                        valid = false;
                        break;
                    }
                }
            }
            if (valid) {
                terms.push_back(Term{combo});
            }

            // Advance to next combination (non-decreasing sequence)
            int pos = d - 1;
            while (pos >= 0) {
                ++combo[pos];
                if (combo[pos] < n_features) {
                    // Fill subsequent positions
                    int start_val = interaction_only ? combo[pos] + 1 : combo[pos];
                    bool overflow = false;
                    for (int j = pos + 1; j < d; ++j) {
                        combo[j] = start_val;
                        if (interaction_only) {
                            ++start_val;
                        }
                        if (combo[j] >= n_features) {
                            overflow = true;
                            break;
                        }
                    }
                    if (!overflow) {
                        break;
                    }
                }
                --pos;
            }
            if (pos < 0) {
                break;
            }
        }
    }

    n_output_cols = (int)terms.size();
}

double QorePolynomialFeatures::evaluateTerm(const MatrixXd& X, int64_t row,
    const Term& term) const {
    double val = 1.0;
    for (int idx : term.indices) {
        val *= X(row, idx);
    }
    return val;
}

std::string QorePolynomialFeatures::termName(const Term& term) const {
    if (term.indices.empty()) {
        return "1";
    }
    if (term.indices.size() == 1) {
        int f = term.indices[0];
        return (f < (int)field_names.size()) ? field_names[f]
            : ("x" + std::to_string(f));
    }

    // Count feature occurrences for power notation
    std::string name;
    int i = 0;
    while (i < (int)term.indices.size()) {
        int f = term.indices[i];
        int count = 1;
        while (i + count < (int)term.indices.size() && term.indices[i + count] == f) {
            ++count;
        }
        if (!name.empty()) {
            name += " ";
        }
        std::string fname = (f < (int)field_names.size()) ? field_names[f]
            : ("x" + std::to_string(f));
        name += fname;
        if (count > 1) {
            name += "^" + std::to_string(count);
        }
        i += count;
    }
    return name;
}

void QorePolynomialFeatures::fit(const MatrixXd& X, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    std::vector<Term> prev_terms;
    fitLocked(X, prev_terms, xsink);
}

int QorePolynomialFeatures::fitLocked(const MatrixXd& X, std::vector<Term>& prev_terms, ExceptionSink* xsink) {
    if (X.rows() == 0 || X.cols() == 0) {
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR",
            "cannot fit on empty data");
        return -1;
    }

    // the terms must be within the limits of the model
    uint64_t n_terms;
    if (X.cols() > INT32_MAX
        || !polyCountTerms(degree, include_bias, interaction_only, X.cols(), n_terms)) {
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR",
            "the terms of degree %d over " QLLD " features exceed the limit of %d terms with %d feature indices",
            degree, (int64)X.cols(), (int)POLY_MAX_TERMS, (int)POLY_MAX_TERM_INDICES);
        return -1;
    }

    if (checkTerms(n_terms, X.cols(), xsink)) {
        return -1;
    }

    // the new terms replace the previous ones, which are kept in prev_terms to be restored if the fit fails
    prev_terms.clear();
    prev_terms.swap(terms);
    int prev_features = n_features;
    int prev_output_cols = n_output_cols;
    n_features = (int)X.cols();
    try {
        generateTerms();
    } catch (const std::bad_alloc&) {
        restoreLocked(prev_terms, prev_features, prev_output_cols, fitted);
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR", "not enough memory for the terms of degree %d over "
            QLLD " features", degree, (int64)X.cols());
        return -1;
    }
    fitted = true;
    return 0;
}

void QorePolynomialFeatures::restoreLocked(std::vector<Term>& prev_terms, int prev_features, int prev_output_cols,
        bool prev_fitted) {
    terms.swap(prev_terms);
    n_features = prev_features;
    n_output_cols = prev_output_cols;
    fitted = prev_fitted;
}

MatrixXd QorePolynomialFeatures::transform(const MatrixXd& X,
    ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    return transformLocked(X, xsink);
}

MatrixXd QorePolynomialFeatures::transformLocked(const MatrixXd& X, ExceptionSink* xsink) const {
    if (!fitted) {
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR",
            "transformer has not been fitted");
        return MatrixXd();
    }
    if (X.cols() != n_features) {
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR",
            "input has " QLLD " features, expected %d", (int64)X.cols(), n_features);
        return MatrixXd();
    }

    MatrixXd result;
    if (mlCheckMemory(mlMatrixBytes(X.rows(), n_output_cols), "PolynomialFeatures output", xsink)) {
        return result;
    }
    try {
        result.resize(X.rows(), n_output_cols);
    } catch (const std::bad_alloc&) {
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR", "not enough memory for an output of " QLLD
            " rows of %d columns", (int64)X.rows(), n_output_cols);
        return MatrixXd();
    }
    for (int64_t i = 0; i < X.rows(); ++i) {
        for (int t = 0; t < n_output_cols; ++t) {
            result(i, t) = evaluateTerm(X, i, terms[t]);
        }
    }
    return result;
}

MatrixXd QorePolynomialFeatures::fitTransform(const MatrixXd& X,
    ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    // the fit and the transform succeed together, or the previous fit is kept
    bool prev_fitted = fitted;
    int prev_features = n_features;
    int prev_output_cols = n_output_cols;
    std::vector<Term> prev_terms;
    if (fitLocked(X, prev_terms, xsink)) {
        return MatrixXd();
    }
    MatrixXd result = transformLocked(X, xsink);
    if (*xsink) {
        restoreLocked(prev_terms, prev_features, prev_output_cols, prev_fitted);
        return MatrixXd();
    }
    return result;
}

QoreListNode* QorePolynomialFeatures::getOutputFeatureNames(
    ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-POLYNOMIAL-FEATURES-ERROR",
            "transformer has not been fitted");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> names(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& term : terms) {
        if (names->push(new QoreStringNode(termName(term)), xsink)) {
            return nullptr;
        }
    }
    return names.release();
}

int QorePolynomialFeatures::getNumOutputFeatures() const {
    MLStateLock lk(mtx);
    return n_output_cols;
}

// --- Serialization ---

std::vector<uint8_t> QorePolynomialFeatures::serializeStateLocked(ExceptionSink* xsink) const {
    std::vector<uint8_t> buf;
    MLSerialization::writeInt32(buf, degree);
    MLSerialization::writeBool(buf, include_bias);
    MLSerialization::writeBool(buf, interaction_only);
    MLSerialization::writeInt32(buf, n_features);
    MLSerialization::writeInt32(buf, n_output_cols);
    MLSerialization::writeStringVector(buf, field_names);
    return buf;
}

QorePolynomialFeatures* QorePolynomialFeatures::deserializeState(
    const uint8_t* data, size_t len, ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    int32_t d = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool ib = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    bool io = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t nf = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    int32_t noc = MLSerialization::readInt32(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }
    auto fnames = MLSerialization::readStringVector(ptr, remaining, xsink);
    if (*xsink) { return nullptr; }

    // the state must satisfy the invariants that the constructor and fit() establish (qore#7844)
    using namespace MLSerialization;
    if (checkEnd(remaining, "PolynomialFeatures", xsink)
        || checkRange(d, 1, INT32_MAX, "PolynomialFeatures", "degree", xsink)
        || checkRange(nf, 1, INT32_MAX, "PolynomialFeatures", "the number of features", xsink)) {
        return nullptr;
    }
    // the terms must be within the limits that fit() applies
    uint64_t n_terms;
    if (!polyCountTerms(d, ib, io, nf, n_terms)) {
        stateError(xsink, "PolynomialFeatures", "the terms of degree %d over %d features exceed %d terms "
            "with %d feature indices", (int)d, (int)nf, (int)POLY_MAX_TERMS, (int)POLY_MAX_TERM_INDICES);
        return nullptr;
    }
    if (checkSize(noc, (int64_t)n_terms, "PolynomialFeatures", "the number of output columns", xsink)) {
        return nullptr;
    }

    std::unique_ptr<QorePolynomialFeatures> pf(new QorePolynomialFeatures(d, ib, io));
    pf->n_features = nf;
    pf->field_names = std::move(fnames);
    if (pf->checkTerms(n_terms, nf, xsink)) {
        return nullptr;
    }
    try {
        pf->generateTerms();
    } catch (const std::bad_alloc&) {
        stateError(xsink, "PolynomialFeatures", "not enough memory for the terms of degree %d over %d features",
            (int)d, (int)nf);
        return nullptr;
    }
    // n_output_cols is set by generateTerms(), verify consistency
    if (pf->n_output_cols != noc) {
        stateError(xsink, "PolynomialFeatures", "expected %d output columns, got %d", (int)noc,
            pf->n_output_cols);
        return nullptr;
    }
    pf->fitted = true;
    return pf.release();
}
