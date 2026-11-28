/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_MinMaxScaler.h

    Qore ml module - MinMaxScaler class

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

#ifndef _QORE_MODULE_ML_QC_MINMAXSCALER_H
#define _QORE_MODULE_ML_QC_MINMAXSCALER_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLTransformer.h"

#include <mutex>

DLLEXPORT extern qore_classid_t CID_MINMAXSCALER;
DLLLOCAL extern QoreClass* QC_MINMAXSCALER;

DLLLOCAL void preinitMinMaxScalerClass();
DLLLOCAL QoreClass* initMinMaxScalerClass(QoreNamespace& ns);

//! MinMaxScaler — scales features to a configurable range [feature_min, feature_max]
class QoreMinMaxScaler : public QoreMLModel {
public:
    DLLLOCAL QoreMinMaxScaler(double feature_min, double feature_max)
        : feature_min(feature_min), feature_max(feature_max) {
    }

    //! Compute per-feature min/max from training data
    /** a successful fit also sets the field names to @p names when it is not null; a failed fit leaves the
        previous fit
    */
    DLLLOCAL void fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names = nullptr);

    //! Scale data to [feature_min, feature_max]
    DLLLOCAL MatrixXd transform(const MatrixXd& data, ExceptionSink* xsink) const;

    //! transform() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL MatrixXd transformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) const;

    //! Reverse the scaling
    DLLLOCAL MatrixXd inverseTransform(const MatrixXd& data, ExceptionSink* xsink) const;

    //! inverseTransform() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL MatrixXd inverseTransformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink) const;

    //! Fit and transform in one step
    /** a successful call also sets the field names to @p names when it is not null; a failed call leaves the
        previous fit
    */
    DLLLOCAL MatrixXd fitTransform(const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr);

    //! fitTransform() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL MatrixXd fitTransformLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink,
        const std::vector<std::string>* names = nullptr);

    DLLLOCAL std::string getAlgorithmName() const override { return "MinMaxScaler"; }

    //! Get scaler info
    DLLLOCAL QoreHashNode* getInfo(ExceptionSink* xsink) const;

    //! Transform a single row (no lock, no fitted check)
    DLLLOCAL RowVectorXd transformRow(const RowVectorXd& row, ExceptionSink* xsink) const;

    //! Inverse-transform a single row (no lock, no fitted check)
    DLLLOCAL RowVectorXd inverseTransformRow(const RowVectorXd& row, ExceptionSink* xsink) const;

    //! Getters
    DLLLOCAL int getNumFeatures() const {
        MLStateLock lk(mtx);
        return n_features;
    }
    DLLLOCAL double getFeatureMin() const { return feature_min; }
    DLLLOCAL double getFeatureMax() const { return feature_max; }

    //! Get per-feature data minimum values as a Qore list
    DLLLOCAL QoreListNode* getDataMinList(ExceptionSink* xsink) const;

    //! Get per-feature data maximum values as a Qore list
    DLLLOCAL QoreListNode* getDataMaxList(ExceptionSink* xsink) const;

    //! Deserialize model state from binary
    DLLLOCAL static QoreMinMaxScaler* deserializeState(const uint8_t* data, size_t len,
        ExceptionSink* xsink);

protected:
    DLLLOCAL bool isFittedLocked() const override {
        return fitted;
    }

    DLLLOCAL std::vector<uint8_t> serializeStateLocked(ExceptionSink* xsink) const override;

    DLLLOCAL std::vector<std::string> getFieldNamesLocked() const override {
        return field_names;
    }

private:
    double feature_min;
    double feature_max;
    bool fitted = false;
    int n_features = 0;

    VectorXd data_min;
    VectorXd data_max;
    VectorXd scale;     // (feature_max - feature_min) / (data_max - data_min)
    VectorXd min_adj;   // feature_min - data_min * scale

    std::vector<std::string> field_names;

    //! Compute scale and min_adj from data_min/data_max
    DLLLOCAL void computeScaleFactors();
};

#endif // _QORE_MODULE_ML_QC_MINMAXSCALER_H
