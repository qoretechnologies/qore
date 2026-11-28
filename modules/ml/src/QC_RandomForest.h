/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_RandomForest.h

    RandomForest class declaration

    Copyright (C) 2026 Qore Technologies, s.r.o.
    MIT License
*/

#ifndef _QORE_MODULE_ML_QC_RANDOMFOREST_H
#define _QORE_MODULE_ML_QC_RANDOMFOREST_H

#include "FlatTree.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLClassifier.h"

#include <mutex>
#include <random>

// Forward declarations for QPP binding
DLLEXPORT extern qore_classid_t CID_RANDOMFOREST;
DLLLOCAL extern QoreClass* QC_RANDOMFOREST;

DLLLOCAL void preinitRandomForestClass();
DLLLOCAL QoreClass* initRandomForestClass(QoreNamespace& ns);

//! Random Forest ensemble of CART decision trees
class QoreRandomForest : public QoreMLModel {
public:
    DLLLOCAL QoreRandomForest(int n_trees, int max_depth, int min_samples_split,
        int min_samples_leaf, const std::string& max_features,
        bool bootstrap, const std::string& criterion,
        const std::string& task, int64_t seed);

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

    DLLLOCAL QoreHashNode* getFeatureImportances(ExceptionSink* xsink) const;

    DLLLOCAL std::string getAlgorithmName() const override { return "RandomForest"; }

    //! Get all tree data for ONNX export
    DLLLOCAL QoreListNode* getTreesData(ExceptionSink* xsink) const;

    //! Get number of trees
    DLLLOCAL int getNumTrees() const { return n_trees; }

    //! Get number of features
    DLLLOCAL int getNumFeatures() const {
        MLStateLock lk(mtx);
        return n_features;
    }

    //! Get number of classes (0 for regression)
    DLLLOCAL int getNumClasses() const {
        MLStateLock lk(mtx);
        return n_classes;
    }

    //! Get class labels
    DLLLOCAL QoreListNode* getClasses(ExceptionSink* xsink) const;

    DLLLOCAL static QoreRandomForest* deserializeState(const uint8_t* data,
        size_t len, ExceptionSink* xsink);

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
    int n_trees;
    int max_depth;
    int min_samples_split;
    int min_samples_leaf;
    std::string max_features;  // "sqrt", "log2", or integer string
    bool bootstrap;
    std::string criterion;
    std::string task;
    std::mt19937 rng;

    std::vector<FlatTree> trees;
    bool fitted = false;
    int n_features = 0;
    int n_classes = 0;
    std::vector<double> classes;
    std::vector<std::string> field_names;
    std::string target_field;

    DLLLOCAL int computeMaxFeatures() const;
    DLLLOCAL QoreHashNode* predictInternal(const RowVectorXd& point,
        ExceptionSink* xsink) const;
};

#endif // _QORE_MODULE_ML_QC_RANDOMFOREST_H
