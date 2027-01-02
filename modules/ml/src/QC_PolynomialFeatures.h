/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_PolynomialFeatures.h

    PolynomialFeatures class declaration

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_MODULE_ML_QC_POLYNOMIALFEATURES_H
#define _QORE_MODULE_ML_QC_POLYNOMIALFEATURES_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLTransformer.h"

#include <mutex>
#include <vector>
#include <string>

DLLEXPORT extern qore_classid_t CID_POLYNOMIALFEATURES;
DLLLOCAL extern QoreClass* QC_POLYNOMIALFEATURES;

DLLLOCAL void preinitPolynomialFeaturesClass();
DLLLOCAL QoreClass* initPolynomialFeaturesClass(QoreNamespace& ns);

class QorePolynomialFeatures : public QoreMLModel {
public:
    DLLLOCAL QorePolynomialFeatures(int degree, bool include_bias, bool interaction_only);

    DLLLOCAL void fit(const MatrixXd& X, ExceptionSink* xsink);
    DLLLOCAL MatrixXd transform(const MatrixXd& X, ExceptionSink* xsink) const;
    DLLLOCAL MatrixXd fitTransform(const MatrixXd& X, ExceptionSink* xsink);

    DLLLOCAL std::string getAlgorithmName() const override { return "PolynomialFeatures"; }

    DLLLOCAL QoreListNode* getOutputFeatureNames(ExceptionSink* xsink) const;
    DLLLOCAL int getNumOutputFeatures() const;

    DLLLOCAL static QorePolynomialFeatures* deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink);

protected:
    DLLLOCAL bool isFittedLocked() const override {
        return fitted;
    }

    DLLLOCAL std::vector<uint8_t> serializeStateLocked(ExceptionSink* xsink) const override;

    DLLLOCAL std::vector<std::string> getFieldNamesLocked() const override {
        return field_names;
    }

private:
    //! Generate the list of (feature_index, ...) tuples for all polynomial terms
    struct Term {
        std::vector<int> indices;  // sorted feature indices (with repetition for powers)
    };

    DLLLOCAL void generateTerms();

    //! Checks the memory for the terms against the limit of the sandbox
    DLLLOCAL int checkTerms(uint64_t n_terms, int64_t features, ExceptionSink* xsink) const;
    DLLLOCAL double evaluateTerm(const MatrixXd& X, int64_t row, const Term& term) const;

    //! fits with the lock held; the previous terms are moved to @p prev_terms; on failure the previous fit is kept
    DLLLOCAL int fitLocked(const MatrixXd& X, std::vector<Term>& prev_terms, ExceptionSink* xsink);
    //! restores a previous fit with the lock held
    DLLLOCAL void restoreLocked(std::vector<Term>& prev_terms, int prev_features, int prev_output_cols,
        bool prev_fitted);
    //! transforms with the lock held
    DLLLOCAL MatrixXd transformLocked(const MatrixXd& X, ExceptionSink* xsink) const;
    DLLLOCAL std::string termName(const Term& term) const;

    int degree;
    bool include_bias;
    bool interaction_only;
    bool fitted = false;
    int n_features = 0;
    int n_output_cols = 0;
    std::vector<Term> terms;
    std::vector<std::string> field_names;
};

#endif
