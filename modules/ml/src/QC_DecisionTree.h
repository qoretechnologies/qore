/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_DecisionTree.h

    DecisionTree class declaration

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_MODULE_ML_QC_DECISIONTREE_H
#define _QORE_MODULE_ML_QC_DECISIONTREE_H

#include "FlatTree.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLClassifier.h"

#include <mutex>
#include <random>

// Forward declarations for QPP binding
DLLEXPORT extern qore_classid_t CID_DECISIONTREE;
DLLLOCAL extern QoreClass* QC_DECISIONTREE;

DLLLOCAL void preinitDecisionTreeClass();
DLLLOCAL QoreClass* initDecisionTreeClass(QoreNamespace& ns);

//! CART Decision Tree for classification and regression
class QoreDecisionTree : public QoreMLModel {
public:
    //! Constructor with hyperparameters
    DLLLOCAL QoreDecisionTree(int max_depth, int min_samples_split,
        int min_samples_leaf, const std::string& criterion,
        const std::string& task, int64_t seed);

    //! Fit on feature matrix X and target vector y
    //! fits the model; the field names and the target field, if given, replace the model's only when the fit
    //! succeeds: a fit that fails leaves the model as it was
    DLLLOCAL void fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr, const std::string* target = nullptr);

    //! Classify a single row (task must be "classification")
    DLLLOCAL QoreHashNode* predictClassification(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! predictClassification() with the model's lock held, for a call that maps a record under the same lock
    DLLLOCAL QoreHashNode* predictClassificationLocked(const StateLock& lk,
        const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Predict regression for a single row (task must be "regression")
    DLLLOCAL QoreHashNode* predictRegression(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! predictRegression() with the model's lock held, for a call that maps a record under the same lock
    DLLLOCAL QoreHashNode* predictRegressionLocked(const StateLock& lk,
        const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Classify multiple rows
    DLLLOCAL QoreListNode* predictClassificationMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! Predict regression for multiple rows
    DLLLOCAL QoreListNode* predictRegressionMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! Get the task type
    DLLLOCAL const std::string& getTask() const { return task; }

    //! Get feature importances
    DLLLOCAL QoreHashNode* getFeatureImportances(ExceptionSink* xsink) const;

    DLLLOCAL std::string getAlgorithmName() const override { return "DecisionTree"; }

    DLLLOCAL static QoreDecisionTree* deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink);

    //! Get tree node data for ONNX export
    DLLLOCAL QoreListNode* getTreeData(ExceptionSink* xsink) const;

    //! Get number of features
    DLLLOCAL int getNumFeatures() const {
        MLStateLock lk(mtx);
        return n_features;
    }

    //! Get number of classes (0 for regression)
    DLLLOCAL int getNumClasses() const {
        MLStateLock lk(mtx);
        return tree.n_classes;
    }

    //! Get class labels
    DLLLOCAL QoreListNode* getClasses(ExceptionSink* xsink) const;

protected:
    DLLLOCAL bool isFittedLocked() const override {
        return fitted;
    }

    DLLLOCAL std::vector<uint8_t> serializeStateLocked(ExceptionSink* xsink) const override;

    DLLLOCAL std::vector<std::string> getFieldNamesLocked() const override {
        return field_names;
    }

    DLLLOCAL std::string getTargetFieldLocked() const override {
        return target_field;
    }

private:
    int max_depth;
    int min_samples_split;
    int min_samples_leaf;
    std::string criterion;
    std::string task;
    std::mt19937 rng;

    FlatTree tree;
    bool fitted = false;
    int n_features = 0;
    std::vector<std::string> field_names;
    std::string target_field;

    //! Internal predict (caller must hold lock)
    DLLLOCAL QoreHashNode* predictInternal(const RowVectorXd& point,
        ExceptionSink* xsink) const;
};

#endif // _QORE_MODULE_ML_QC_DECISIONTREE_H
