/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_KNN.h

    Qore ml module - K-Nearest Neighbors class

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

#ifndef _QORE_MODULE_ML_QC_KNN_H
#define _QORE_MODULE_ML_QC_KNN_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLClassifier.h"

#include <mutex>
#include <vector>

DLLEXPORT extern qore_classid_t CID_KNN;
DLLLOCAL extern QoreClass* QC_KNN;

DLLLOCAL void preinitKNNClass();
DLLLOCAL QoreClass* initKNNClass(QoreNamespace& ns);

//! K-Nearest Neighbors implementation class
class QoreKNN : public QoreMLModel {
public:
    //! Constructor with options
    DLLLOCAL QoreKNN(int k, const std::string& metric, const std::string& task,
        const std::string& weight_func);

    //! Fit on feature matrix X and label vector y (thread-safe)
    /** The new state replaces the model's only when the fit succeeds, together with the field names and the target
        field if given; a refused fit leaves the model as it was (qore#7854).
    */
    DLLLOCAL void fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr, const std::string* target = nullptr);

    //! fit() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL void fitLocked(const StateLock& lk, const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr, const std::string* target = nullptr);

    //! Classify a single row (task must be "classification")
    DLLLOCAL QoreHashNode* predictClassification(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! predictClassification() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreHashNode* predictClassificationLocked(const StateLock& lk,
        const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Predict regression for a single row (task must be "regression")
    DLLLOCAL QoreHashNode* predictRegression(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! predictRegression() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreHashNode* predictRegressionLocked(const StateLock& lk,
        const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Classify multiple rows
    DLLLOCAL QoreListNode* predictClassificationMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! predictClassificationMatrix() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreListNode* predictClassificationMatrixLocked(const StateLock& lk,
        const MatrixXd& X, ExceptionSink* xsink) const;

    //! Predict regression for multiple rows
    DLLLOCAL QoreListNode* predictRegressionMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! predictRegressionMatrix() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreListNode* predictRegressionMatrixLocked(const StateLock& lk,
        const MatrixXd& X, ExceptionSink* xsink) const;

    //! Get the task type
    DLLLOCAL const std::string& getTask() const { return task; }

    DLLLOCAL std::string getAlgorithmName() const override { return "KNN"; }

    //! Get k parameter
    DLLLOCAL int getK() const { return k; }

    //! Deserialize model state from binary
    DLLLOCAL static QoreKNN* deserializeState(const uint8_t* data, size_t len,
        ExceptionSink* xsink);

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
    int k;
    std::string metric;       // "euclidean", "manhattan", "cosine"
    std::string task;          // "classification", "regression"
    std::string weight_func;   // "uniform", "distance"

    MatrixXd ref_data;         // stored training data
    VectorXd ref_labels;       // stored training labels
    int n_features = 0;
    bool fitted = false;
    std::vector<std::string> field_names;
    std::string target_field;

    //! Predict for a single point (must be called with mtx held)
    DLLLOCAL QoreHashNode* predictInternal(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Compute distance between two row vectors using the configured metric
    DLLLOCAL double computeDistance(const RowVectorXd& a, const RowVectorXd& b) const;
};

#endif // _QORE_MODULE_ML_QC_KNN_H
