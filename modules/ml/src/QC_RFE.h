/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_RFE.h

    RecursiveFeatureElimination class declaration

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_MODULE_ML_QC_RFE_H
#define _QORE_MODULE_ML_QC_RFE_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLTransformer.h"
#include "FlatTree.h"

#include <mutex>
#include <vector>
#include <string>

DLLEXPORT extern qore_classid_t CID_RFE;
DLLLOCAL extern QoreClass* QC_RFE;

DLLLOCAL void preinitRFEClass();
DLLLOCAL QoreClass* initRFEClass(QoreNamespace& ns);

class QoreRFE : public QoreMLModel {
public:
    DLLLOCAL QoreRFE(int n_features_to_select, int step);

    //! Fit: iteratively eliminate features using DecisionTree importances
    DLLLOCAL void fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink);

    //! Select surviving features
    DLLLOCAL MatrixXd transform(const MatrixXd& X, ExceptionSink* xsink) const;

    //! Fit and transform in one step
    DLLLOCAL MatrixXd fitTransform(const MatrixXd& X, const VectorXd& y,
        ExceptionSink* xsink);

    DLLLOCAL bool isFitted() const override { return fitted; }

    DLLLOCAL std::string getAlgorithmName() const override { return "RFE"; }

    DLLLOCAL void setFieldNames(const std::vector<std::string>& names) {
        field_names = names;
    }
    DLLLOCAL std::vector<std::string> getFieldNames() const override {
        return field_names;
    }

    //! Get boolean support mask (True = feature selected)
    DLLLOCAL QoreListNode* getSupport(ExceptionSink* xsink) const;

    //! Get feature ranking (1 = selected, 2+ = elimination round)
    DLLLOCAL QoreListNode* getRanking(ExceptionSink* xsink) const;

    DLLLOCAL std::vector<uint8_t> serializeState() const override;
    DLLLOCAL static QoreRFE* deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink);

private:
    //! The state that a fit computes
    struct FitState {
        int n_features = 0;
        int n_selected = 0;
        std::vector<bool> support;
        std::vector<int> ranking;
    };

    //! Computes the state of a fit aside; must be called with the lock held
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int computeFit(const MatrixXd& X, const VectorXd& y, FitState& st, ExceptionSink* xsink) const;
    DLLLOCAL int computeFitIntern(const MatrixXd& X, const VectorXd& y, FitState& st, ExceptionSink* xsink) const;

    //! Returns the selected columns of X for the given support mask
    DLLLOCAL static MatrixXd selectColumns(const MatrixXd& X, const std::vector<bool>& support, int n_selected);

    //! Makes a computed state the state of the selector; must be called with the lock held
    DLLLOCAL void commit(FitState& st);

    int n_features_to_select;
    int step;
    bool fitted = false;
    int n_features = 0;
    int n_selected = 0;
    std::vector<bool> support;
    std::vector<int> ranking;  // 1 = selected, 2+ = elimination round
    std::vector<std::string> field_names;
    mutable std::mutex mtx;
};

#endif
