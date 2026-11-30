/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_KMeans.h

    Qore ml module - KMeans class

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

#ifndef _QORE_MODULE_ML_QC_KMEANS_H
#define _QORE_MODULE_ML_QC_KMEANS_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLClusterer.h"

#include <mutex>

DLLEXPORT extern qore_classid_t CID_KMEANS;
DLLLOCAL extern QoreClass* QC_KMEANS;

DLLLOCAL void preinitKMeansClass();
DLLLOCAL QoreClass* initKMeansClass(QoreNamespace& ns);

//! K-Means clustering implementation class
class QoreKMeans : public QoreMLModel {
public:
    DLLLOCAL QoreKMeans(int k, int max_iterations, double tolerance, int64_t seed,
        const std::string& init_method)
        : k(k), max_iterations(max_iterations), tolerance(tolerance),
          init_method(init_method) {
        if (seed == 0) {
            std::random_device rd;
            rng.seed(rd());
        } else {
            rng.seed(static_cast<unsigned>(seed));
        }
    }

    DLLLOCAL int getK() const { return k; }

    DLLLOCAL std::string getAlgorithmName() const override { return "KMeans"; }

    //! Full batch fit
    /** The new state replaces the model's only when the fit succeeds, together with the field names if given; a
        failed or cancelled fit leaves the model as it was (qore#7854).
    */
    DLLLOCAL void fit(const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names = nullptr);

    //! fit() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL void fitLocked(const StateLock& lk,
        const MatrixXd& data, ExceptionSink* xsink, const std::vector<std::string>* names = nullptr);

    //! Mini-batch online update
    DLLLOCAL void update(const MatrixXd& data, ExceptionSink* xsink);

    //! Predict cluster for a single point
    DLLLOCAL QoreHashNode* predict(const RowVectorXd& point, ExceptionSink* xsink);

    //! predict() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreHashNode* predictLocked(const StateLock& lk, const RowVectorXd& point, ExceptionSink* xsink);

    //! Predict clusters for multiple points
    DLLLOCAL QoreListNode* predictMatrix(const MatrixXd& data, ExceptionSink* xsink);

    //! predictMatrix() with the model's lock held, for a call that does more under the same lock
    DLLLOCAL QoreListNode* predictMatrixLocked(const StateLock& lk, const MatrixXd& data, ExceptionSink* xsink);

    //! Predict clusters for multiple points as dense column buffers
    DLLLOCAL QoreHashNode* predictMatrixColumns(const MatrixXd& data, bool include_centroid_distances,
        ExceptionSink* xsink);

    //! Get centroids as a Qore list
    DLLLOCAL QoreListNode* getCentroids(ExceptionSink* xsink);

    //! Get inertia (sum of squared distances)
    DLLLOCAL double getInertia(const StateLock& lk) const {
        assert(&lk.model == this);
        return inertia;
    }

    //! Deserialize model state from binary
    DLLLOCAL static QoreKMeans* deserializeState(const uint8_t* data, size_t len,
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
    int k;
    int max_iterations;
    double tolerance;
    std::string init_method;
    std::mt19937 rng;

    // Model state
    MatrixXd centroids;     // k x n_features
    std::vector<int> centroid_counts;
    int n_features = 0;
    double inertia = 0.0;
    bool fitted = false;
    std::vector<std::string> field_names;

    //! Initialize centroids using k-means++
    DLLLOCAL void initKMeansPP(const MatrixXd& data);

    //! Initialize centroids randomly
    DLLLOCAL void initRandom(const MatrixXd& data);

    //! Assign each point to nearest centroid; returns assignment vector
    DLLLOCAL std::vector<int> assignClusters(const MatrixXd& data) const;

    //! Update centroids from assignments
    DLLLOCAL void updateCentroids(const MatrixXd& data, const std::vector<int>& assignments);

    //! Predict for a single point (no lock, no fitted check)
    DLLLOCAL QoreHashNode* predictInternal(const RowVectorXd& point, ExceptionSink* xsink) const;
};

#endif // _QORE_MODULE_ML_QC_KMEANS_H
