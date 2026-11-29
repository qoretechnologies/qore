/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_LogisticRegression.h

    Qore ml module - LogisticRegression class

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

#ifndef _QORE_MODULE_ML_QC_LOGISTICREGRESSION_H
#define _QORE_MODULE_ML_QC_LOGISTICREGRESSION_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLClassifier.h"
#include "ml_sparse.h"

#include <mutex>

DLLEXPORT extern qore_classid_t CID_LOGISTICREGRESSION;
DLLLOCAL extern QoreClass* QC_LOGISTICREGRESSION;

DLLLOCAL void preinitLogisticRegressionClass();
DLLLOCAL QoreClass* initLogisticRegressionClass(QoreNamespace& ns);

//! Logistic regression using L-BFGS optimizer (batch) and gradient descent (online)
class QoreLogisticRegression : public QoreMLModel {
public:
    //! Constructor with hyperparameters
    DLLLOCAL QoreLogisticRegression(double learning_rate, int max_iterations, double tolerance,
        double regularization, const std::string& penalty, bool fit_intercept);

    //! Fit on feature matrix X and target vector y (thread-safe)
    /** sets the field names and target field if given; a failed fit leaves the model as it was
        (qore#7854)
    */
    DLLLOCAL void fit(const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr, const std::string* target = nullptr);

    //! fit() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL void fitLocked(const StateLock& lk, const MatrixXd& X, const VectorXd& y, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr, const std::string* target = nullptr);

    //! Fit on sparse feature matrix (thread-safe)
    DLLLOCAL void fitSparse(const SparseMatrixXd& X, const VectorXd& y, ExceptionSink* xsink);

    //! SGD update with new data (thread-safe)
    DLLLOCAL void update(const MatrixXd& X, const VectorXd& y, double learning_rate, ExceptionSink* xsink);

    //! update() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL void updateLocked(const StateLock& lk,
        const MatrixXd& X, const VectorXd& y, double learning_rate, ExceptionSink* xsink);

    //! Predict for a single row vector
    DLLLOCAL QoreHashNode* predict(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! predict() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreHashNode* predictLocked(const StateLock& lk, const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Predict for multiple rows
    DLLLOCAL QoreListNode* predictMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! predictMatrix() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreListNode* predictMatrixLocked(const StateLock& lk, const MatrixXd& X, ExceptionSink* xsink) const;

    DLLLOCAL std::string getAlgorithmName() const override { return "LogisticRegression"; }

    //! Get the weight matrix as a Qore list of lists
    DLLLOCAL QoreListNode* getWeights(ExceptionSink* xsink) const;

    //! Get the intercept values as a Qore list
    DLLLOCAL QoreListNode* getIntercepts(ExceptionSink* xsink) const;

    //! Get the class labels as a Qore list
    DLLLOCAL QoreListNode* getClasses(ExceptionSink* xsink) const;

    //! Whether the model is binary classification
    DLLLOCAL bool isBinaryClassification() const {
        MLStateLock lk(mtx);
        return is_binary;
    }

    //! Deserialize model state from binary
    DLLLOCAL static QoreLogisticRegression* deserializeState(const uint8_t* data, size_t len,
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
    //! Hyperparameters
    double learning_rate;
    int max_iterations;
    double tolerance;
    double regularization;
    std::string penalty;    // "l2" or "none"
    bool fit_intercept;

    //! Model state
    MatrixXd weights;               // n_classes x n_features (or 1 x n_features for binary)
    VectorXd intercepts;            // n_classes (or 1 for binary)
    std::vector<double> classes;    // unique class labels, sorted
    bool is_binary = false;
    int n_features = 0;
    bool fitted = false;

    //! Field names for hash-based API
    std::vector<std::string> field_names;
    std::string target_field;

    //! Predict for a single point (must be called with mtx held)
    DLLLOCAL QoreHashNode* predictInternal(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! Sigmoid activation function with clamping
    DLLLOCAL double sigmoid(double z) const;

    //! Softmax activation for multiclass
    DLLLOCAL VectorXd softmax(const VectorXd& z) const;
};

#endif // _QORE_MODULE_ML_QC_LOGISTICREGRESSION_H
