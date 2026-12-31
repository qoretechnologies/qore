/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_MLPipeline.h

    Qore ml module - MLPipeline class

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

#ifndef _QORE_MODULE_ML_QC_MLPIPELINE_H
#define _QORE_MODULE_ML_QC_MLPIPELINE_H

#include "ml_common.h"
#include "QoreMLModel.h"
#include "QC_AbstractMLModel.h"
#include "QC_StandardScaler.h"
#include "QC_MinMaxScaler.h"
#include "QC_Imputer.h"
#include "QC_LinearRegression.h"
#include "QC_KMeans.h"
#include "QC_PCA.h"
#include "QC_IsolationForest.h"
#include "QC_LOF.h"
#include "QC_GMM.h"
#include "QC_LogisticRegression.h"
#include "QC_KNN.h"

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <variant>

DLLEXPORT extern qore_classid_t CID_MLPIPELINE;
DLLLOCAL extern QoreClass* QC_MLPIPELINE;

DLLLOCAL void preinitMLPipelineClass();
DLLLOCAL QoreClass* initMLPipelineClass(QoreNamespace& ns);

//! Pipeline step type
enum class PipelineStepType {
    STANDARD_SCALER,
    MINMAX_SCALER,
    IMPUTER,
    PCA,
    // Estimators (must be last step)
    LINEAR_REGRESSION,
    KMEANS,
    ISOLATION_FOREST,
    LOF,
    GMM,
    LOGISTIC_REGRESSION,
    KNN_CLASSIFICATION
};

//! A single pipeline step
struct PipelineStep {
    std::string name;
    PipelineStepType type;
    //! the step object; see QoreMLPipeline for which reference keeps it
    QoreObject* obj;
};

//! The models of a pipeline's steps, referenced and locked for a whole pipeline call (qore#7896)
/** The locks are taken in the order of the models' addresses, each model once (a step object can be in a pipeline
    more than once), and with the pipeline's own lock held; a step's lock is never held while a pipeline's lock is
    taken, so pipelines that share step objects in any order cannot wait for each other's locks.
*/
class MLPipelineStepLocks {
public:
    //! References and locks the models of the first \a count steps (all of them by default); raises an exception if
    //! a step object has been deleted
    DLLLOCAL MLPipelineStepLocks(const std::vector<PipelineStep>& steps, ExceptionSink* xsink,
        size_t count = static_cast<size_t>(-1));

    //! Releases the locks, then the references
    DLLLOCAL ~MLPipelineStepLocks();

    MLPipelineStepLocks(const MLPipelineStepLocks&) = delete;
    MLPipelineStepLocks& operator=(const MLPipelineStepLocks&) = delete;

    //! Returns the model of the step at the index
    template <typename T>
    DLLLOCAL T* model(size_t i) const {
        assert(i < n_models);
        return static_cast<T*>(models[i]);
    }

    //! Returns the held lock of the model of the step at the index
    DLLLOCAL const QoreMLModel::StateLock& lock(size_t i) const;

    //! Returns the number of steps whose models are referenced: all of them unless the constructor raised an
    //! exception, in which case the step at this index is the one whose object has been deleted
    DLLLOCAL size_t size() const {
        return n_models;
    }

private:
    //! the number of steps whose storage is in the object
    static constexpr size_t InlineSteps = 8;

    ExceptionSink* xsink;
    //! the number of referenced models, one per step
    size_t n_models = 0;
    //! the number of locks, one per model
    size_t n_locks = 0;
    //! the storage of the models, the order and the locks of up to InlineSteps steps
    QoreMLModel* inline_models[InlineSteps];
    QoreMLModel* inline_order[InlineSteps];
    std::optional<QoreMLModel::StateLock> inline_locks[InlineSteps];
    //! the storage for more steps
    std::unique_ptr<QoreMLModel*[]> heap_models;
    std::unique_ptr<QoreMLModel*[]> heap_order;
    std::unique_ptr<std::optional<QoreMLModel::StateLock>[]> heap_locks;
    //! the referenced model of each step
    QoreMLModel** models = inline_models;
    //! the models in the order of their locks, each once
    QoreMLModel** order = inline_order;
    //! the locks, in the order of \c order
    std::optional<QoreMLModel::StateLock>* locks = inline_locks;
};

//! MLPipeline — chains preprocessors and an estimator into a single fit/predict unit
/** While the MLPipeline object exists, the references to the step objects are held by its \c steps internal member,
    where the deterministic garbage collector can follow them (see design/dgc.md, Pattern A), so that a cycle through a
    step that refers to its pipeline is collected; the steps vector only points to them.  Before the private data is
    attached to an object (when it is restored from serialized data) and after the object is destroyed (while a method
    still references the private data), the private data holds the references itself.
*/
class QoreMLPipeline : public QoreMLModel, public AbstractDestructorPrivateData {
public:
    DLLLOCAL QoreMLPipeline() {}

    //! releases the references to the step objects if they are held here
    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            if (owns_steps) {
                for (auto& step : steps) {
                    if (step.obj) {
                        step.obj->deref(xsink);
                        step.obj = nullptr;
                    }
                }
            }
            delete this;
        }
    }

    //! Attaches the private data to its MLPipeline object, whose steps internal member takes over the references
    /** @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int attach(QoreObject* self, ExceptionSink* xsink);

    //! Called when the MLPipeline object is destroyed; takes over the references to the step objects
    /** The steps internal member that references the step objects is released with the object, but the private data
        can be referenced longer by a method still running
    */
    DLLLOCAL void destructor(ExceptionSink* xsink);

    //! Does the same for an object that is deleted without its destructor (its constructor failed, for example)
    DLLLOCAL virtual void objectReleased(ExceptionSink* xsink) override {
        destructor(xsink);
    }

    //! Add a step to the pipeline
    /** @param self the MLPipeline object, whose steps internal member references the step object, or nullptr if the
        private data is not yet attached to an object, in which case it references the step object itself

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int addStep(const std::string& name, PipelineStepType type, QoreObject* obj, QoreObject* self,
        ExceptionSink* xsink);

    //! Fit all steps: transformers are fit+transform sequentially, estimator is fit last
    DLLLOCAL void fitMatrix(const MatrixXd& X, const VectorXd* y, ExceptionSink* xsink);

    //! Transform through all transformer steps (no estimator)
    DLLLOCAL MatrixXd transformMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! Predict: transform through all transformers, then call estimator.predict
    DLLLOCAL QoreHashNode* predict(const RowVectorXd& point, ExceptionSink* xsink) const;

    //! PredictMatrix: transform + estimator.predictMatrix
    DLLLOCAL QoreListNode* predictMatrix(const MatrixXd& X, ExceptionSink* xsink) const;

    //! Algorithm tag used by the serialization framework
    DLLLOCAL std::string getAlgorithmName() const override { return "MLPipeline"; }

    //! Get the number of steps
    DLLLOCAL int getNumSteps() const {
        MLStateLock lk(mtx);
        return static_cast<int>(steps.size());
    }

    //! Get step names
    DLLLOCAL QoreListNode* getStepNames(ExceptionSink* xsink) const;

    //! Deserialize a pipeline blob; constructs child QoreObjects via getProgram()
    DLLLOCAL static QoreMLPipeline* deserializeState(const uint8_t* data, size_t len,
        ExceptionSink* xsink);

protected:
    DLLLOCAL bool isFittedLocked() const override {
        return fitted;
    }

    DLLLOCAL std::vector<uint8_t> serializeStateLocked(ExceptionSink* xsink) const override;

private:
    std::vector<PipelineStep> steps;
    bool fitted = false;
    //! true if the references to the step objects are held here instead of by the object's steps member
    bool owns_steps = true;

    //! Sets the steps internal member of the MLPipeline object to the step objects; must be called with the lock held
    DLLLOCAL int setStepsMember(QoreObject* self, ExceptionSink* xsink);

    //! Check if a step type is a transformer (not an estimator)
    DLLLOCAL static bool isTransformer(PipelineStepType type);

    //! Apply the transformer step at the index to data, with the steps' locks held
    DLLLOCAL MatrixXd applyTransformer(const MLPipelineStepLocks& sl, size_t i, const MatrixXd& data,
        ExceptionSink* xsink) const;

    //! Fit the transformer step at the index and return transformed data, with the steps' locks held
    DLLLOCAL MatrixXd fitTransformer(const MLPipelineStepLocks& sl, size_t i, const MatrixXd& data,
        ExceptionSink* xsink);
};

#endif // _QORE_MODULE_ML_QC_MLPIPELINE_H
