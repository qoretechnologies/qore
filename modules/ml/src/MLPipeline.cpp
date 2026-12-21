/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    MLPipeline.cpp

    Qore ml module - MLPipeline implementation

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

#include "QC_MLPipeline.h"
#include "ml_serialization.h"

#include <algorithm>
#include <cassert>
#include <functional>
#include <optional>

namespace {

//! Algorithm tag corresponding to each PipelineStepType.
const char* algorithmForType(PipelineStepType t) {
    switch (t) {
        case PipelineStepType::STANDARD_SCALER:     return "StandardScaler";
        case PipelineStepType::MINMAX_SCALER:       return "MinMaxScaler";
        case PipelineStepType::IMPUTER:             return "Imputer";
        case PipelineStepType::PCA:                 return "PCA";
        case PipelineStepType::LINEAR_REGRESSION:   return "LinearRegression";
        case PipelineStepType::KMEANS:              return "KMeans";
        case PipelineStepType::ISOLATION_FOREST:    return "IsolationForest";
        case PipelineStepType::LOF:                 return "LOF";
        case PipelineStepType::GMM:                 return "GMM";
        case PipelineStepType::LOGISTIC_REGRESSION: return "LogisticRegression";
        case PipelineStepType::KNN_CLASSIFICATION:  return "KNN";
    }
    return "";
}

//! Maps the on-the-wire algorithm tag back to its PipelineStepType and the QoreClass +
//! classid needed to construct the wrapper QoreObject. Returns false if the algorithm
//! is not a valid pipeline step type.
bool resolvePipelineStep(const std::string& algorithm, PipelineStepType& type_out,
        QoreClass*& cls_out, qore_classid_t& cid_out) {
    struct Entry {
        const char* name;
        PipelineStepType type;
        QoreClass** cls;
        qore_classid_t* cid;
    };
    static const Entry table[] = {
        {"StandardScaler",     PipelineStepType::STANDARD_SCALER,     &QC_STANDARDSCALER,     &CID_STANDARDSCALER},
        {"MinMaxScaler",       PipelineStepType::MINMAX_SCALER,       &QC_MINMAXSCALER,       &CID_MINMAXSCALER},
        {"Imputer",            PipelineStepType::IMPUTER,             &QC_IMPUTER,            &CID_IMPUTER},
        {"PCA",                PipelineStepType::PCA,                 &QC_PCA,                &CID_PCA},
        {"LinearRegression",   PipelineStepType::LINEAR_REGRESSION,   &QC_LINEARREGRESSION,   &CID_LINEARREGRESSION},
        {"KMeans",             PipelineStepType::KMEANS,              &QC_KMEANS,             &CID_KMEANS},
        {"IsolationForest",    PipelineStepType::ISOLATION_FOREST,    &QC_ISOLATIONFOREST,    &CID_ISOLATIONFOREST},
        {"LOF",                PipelineStepType::LOF,                 &QC_LOF,                &CID_LOF},
        {"GMM",                PipelineStepType::GMM,                 &QC_GMM,                &CID_GMM},
        {"LogisticRegression", PipelineStepType::LOGISTIC_REGRESSION, &QC_LOGISTICREGRESSION, &CID_LOGISTICREGRESSION},
        {"KNN",                PipelineStepType::KNN_CLASSIFICATION,  &QC_KNN,                &CID_KNN},
    };
    for (const Entry& e : table) {
        if (algorithm == e.name) {
            type_out = e.type;
            cls_out = *e.cls;
            cid_out = *e.cid;
            return true;
        }
    }
    return false;
}

} // namespace

std::vector<uint8_t> QoreMLPipeline::serializeStateLocked(ExceptionSink* xsink) const {
    // the states of all steps are taken with all of their locks held, so that they are of one fit of the pipeline
    // (qore#7896)
    std::vector<uint8_t> buf;
    {
        ExceptionSink xs;
        MLPipelineStepLocks sl(steps, &xs);
        // the steps member references the step objects; only a step object that was deleted explicitly has no
        // private data: the first step that has none is the one at the number of models referenced (qore#7898)
        if (xs) {
            xs.clear();
            assert(sl.size() < steps.size());
            xsink->raiseException("ML-PIPELINE-ERROR",
                "cannot serialize the pipeline: the object of step '%s' has been deleted",
                steps[sl.size()].name.c_str());
            return std::vector<uint8_t>();
        }
        MLSerialization::writeBool(buf, fitted);
        MLSerialization::writeUint32(buf, static_cast<uint32_t>(steps.size()));
        for (size_t i = 0; i < steps.size(); ++i) {
            const PipelineStep& step = steps[i];
            MLSerialization::writeString(buf, step.name);
            const char* algo = algorithmForType(step.type);
            MLSerialization::writeString(buf, std::string(algo));

            std::vector<uint8_t> state = sl.model<QoreMLModel>(i)->serializeState(sl.lock(i), xsink);
            if (*xsink) {
                return std::vector<uint8_t>();
            }

            MLSerialization::writeUint32(buf, static_cast<uint32_t>(state.size()));
            buf.insert(buf.end(), state.begin(), state.end());
            ML_DBG_HOLD_POINT("pipeline-step");
        }
    }
    return buf;
}

QoreMLPipeline* QoreMLPipeline::deserializeState(const uint8_t* data, size_t len,
        ExceptionSink* xsink) {
    const uint8_t* ptr = data;
    size_t remaining = len;

    bool fitted_ = MLSerialization::readBool(ptr, remaining, xsink);
    if (*xsink) {
        return nullptr;
    }
    uint32_t nsteps = MLSerialization::readUint32(ptr, remaining, xsink);
    if (*xsink) {
        return nullptr;
    }

    // the state must satisfy the invariants that fitMatrix() establishes (qore#7844): only a fitted pipeline is
    // serialized, and fitMatrix() fits only a pipeline with steps; each step is written as its name, its algorithm
    // and the length of its state, each with a 32-bit length, followed by its state
    using namespace MLSerialization;
    if (!fitted_) {
        stateError(xsink, "MLPipeline", "the pipeline must be fitted");
        return nullptr;
    }
    if (checkRange(nsteps, 1, remaining / (3 * sizeof(uint32_t)), "MLPipeline", "the number of steps", xsink)) {
        return nullptr;
    }

    // a refused step releases the pipeline with the steps restored before it
    ReferenceHolder<QoreMLPipeline> p(new QoreMLPipeline, xsink);
    QoreProgram* pgm = getProgram();
    for (uint32_t i = 0; i < nsteps; ++i) {
        std::string step_name = MLSerialization::readString(ptr, remaining, xsink);
        if (*xsink) {
            return nullptr;
        }
        std::string algorithm = MLSerialization::readString(ptr, remaining, xsink);
        if (*xsink) {
            return nullptr;
        }
        uint32_t state_len = MLSerialization::readUint32(ptr, remaining, xsink);
        if (*xsink) {
            return nullptr;
        }
        if (remaining < state_len) {
            xsink->raiseException("ML-DESERIALIZE-ERROR",
                "MLPipeline step '%s': declared state length %u exceeds %zu remaining bytes",
                step_name.c_str(), state_len, remaining);
            return nullptr;
        }

        PipelineStepType step_type;
        QoreClass* step_cls;
        qore_classid_t step_cid;
        if (!resolvePipelineStep(algorithm, step_type, step_cls, step_cid)) {
            xsink->raiseException("ML-DESERIALIZE-ERROR",
                "MLPipeline step '%s' has algorithm '%s' which is not a supported pipeline step type",
                step_name.c_str(), algorithm.c_str());
            return nullptr;
        }

        auto deserializer = MLSerialization::getDeserializer(algorithm);
        if (!deserializer) {
            xsink->raiseException("ML-DESERIALIZE-ERROR",
                "MLPipeline step '%s': no registered deserializer for algorithm '%s'",
                step_name.c_str(), algorithm.c_str());
            return nullptr;
        }
        AbstractPrivateData* priv = deserializer(ptr, state_len, xsink);
        if (*xsink || !priv) {
            if (priv) {
                priv->deref(xsink);
            }
            if (!*xsink) {
                stateError(xsink, "MLPipeline", "the state of step '%s' was not restored", step_name.c_str());
            }
            return nullptr;
        }
        ptr += state_len;
        remaining -= state_len;

        QoreObject* step_obj = new QoreObject(step_cls, pgm);
        step_obj->setPrivate(step_cid, priv);

        // the private data is not attached to an object yet, so addStep() references the step object itself; the
        // reference made here is released after
        p->addStep(step_name, step_type, step_obj, nullptr, xsink);
        step_obj->deref(xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    if (checkEnd(remaining, "MLPipeline", xsink)) {
        return nullptr;
    }
    p->fitted = fitted_;
    return p.release();
}

int QoreMLPipeline::addStep(const std::string& name, PipelineStepType type, QoreObject* obj, QoreObject* self,
        ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!self) {
        assert(owns_steps);
        obj->ref();
        steps.push_back({name, type, obj});
        return 0;
    }
    assert(!owns_steps);
    // the reference to the step object is held by the steps internal member set below
    steps.push_back({name, type, obj});
    if (setStepsMember(self, xsink)) {
        steps.pop_back();
        return -1;
    }
    return 0;
}

int QoreMLPipeline::setStepsMember(QoreObject* self, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> l(new QoreListNode(QC_ABSTRACTMLMODEL->getTypeInfo()), xsink);
    for (const PipelineStep& step : steps) {
        if (l->push(step.obj->refSelf(), xsink)) {
            // the list could not be made (ex: no memory): the member is not written, and the caller keeps the steps
            // as they were (qore#7950)
            return -1;
        }
    }
    return self->setMemberValue("steps", QC_MLPIPELINE, l.release(), xsink);
}

int QoreMLPipeline::attach(QoreObject* self, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    assert(owns_steps);
    if (setStepsMember(self, xsink)) {
        return -1;
    }
    // the steps member now references the step objects, so the references held here are released; this releases no
    // step object
    for (const PipelineStep& step : steps) {
        step.obj->deref(xsink);
    }
    owns_steps = false;
    return 0;
}

void QoreMLPipeline::destructor(ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (!owns_steps) {
        for (const PipelineStep& step : steps) {
            step.obj->ref();
        }
        owns_steps = true;
    }
}

bool QoreMLPipeline::isTransformer(PipelineStepType type) {
    switch (type) {
        case PipelineStepType::STANDARD_SCALER:
        case PipelineStepType::MINMAX_SCALER:
        case PipelineStepType::IMPUTER:
        case PipelineStepType::PCA:
            return true;
        default:
            return false;
    }
}

MLPipelineStepLocks::MLPipelineStepLocks(const std::vector<PipelineStep>& steps, ExceptionSink* xsink,
        size_t count) : xsink(xsink) {
    if (count > steps.size()) {
        count = steps.size();
    }
    // a pipeline's steps usually fit in the arrays of the object, so that a call allocates nothing for its locks
    if (count > InlineSteps) {
        heap_models.reset(new QoreMLModel*[count]);
        heap_order.reset(new QoreMLModel*[count]);
        heap_locks.reset(new std::optional<QoreMLModel::StateLock>[count]);
        models = heap_models.get();
        order = heap_order.get();
        locks = heap_locks.get();
    }
    for (size_t i = 0; i < count; ++i) {
        const PipelineStep& step = steps[i];
        // vparent guarantees that each step's class derives from AbstractMLModel
        QoreMLModel* m = static_cast<QoreMLModel*>(step.obj->getReferencedPrivateData(CID_ABSTRACTMLMODEL, xsink));
        if (*xsink) {
            return;
        }
        assert(m);
        models[n_models++] = m;
    }
    // the locks are taken in the order of the models' addresses, each model once, so that pipelines that share
    // step objects in any order cannot wait for each other's locks
    std::copy(models, models + n_models, order);
    std::sort(order, order + n_models, std::less<QoreMLModel*>());
    n_locks = std::unique(order, order + n_models) - order;
    for (size_t i = 0; i < n_locks; ++i) {
        locks[i].emplace(*order[i]);
        if (!i) {
            ML_DBG_HOLD_POINT("pipeline-first-step-lock");
        }
    }
}

MLPipelineStepLocks::~MLPipelineStepLocks() {
    // the locks are released before the references
    for (size_t i = 0; i < n_locks; ++i) {
        locks[i].reset();
    }
    for (size_t i = 0; i < n_models; ++i) {
        models[i]->deref(xsink);
    }
}

const QoreMLModel::StateLock& MLPipelineStepLocks::lock(size_t i) const {
    assert(i < n_models);
    QoreMLModel* const* it = std::lower_bound(order, order + n_locks, models[i], std::less<QoreMLModel*>());
    assert(it != order + n_locks && *it == models[i]);
    return *locks[it - order];
}

namespace {
//! Returns the components of PCA results as a matrix
MatrixXd pcaResultsToMatrix(QoreListNode* list_result, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> holder(list_result, xsink);
    if (!list_result || !list_result->size()) {
        return MatrixXd();
    }
    // Each element is a PCAResult hash — extract "components" field
    int n = static_cast<int>(list_result->size());
    // Get n_components from first result
    QoreHashNode* first = list_result->retrieveEntry(0).get<QoreHashNode>();
    QoreListNode* comps = first->getKeyValue("components").get<QoreListNode>();
    int nc = static_cast<int>(comps->size());

    MatrixXd result(n, nc);
    for (int i = 0; i < n; ++i) {
        QoreHashNode* h = list_result->retrieveEntry(i).get<QoreHashNode>();
        QoreListNode* c = h->getKeyValue("components").get<QoreListNode>();
        for (int j = 0; j < nc; ++j) {
            result(i, j) = c->retrieveEntry(j).getAsFloat();
        }
    }
    return result;
}
}

MatrixXd QoreMLPipeline::fitTransformer(const MLPipelineStepLocks& sl, size_t i, const MatrixXd& data,
        ExceptionSink* xsink) {
    const PipelineStep& step = steps[i];
    const QoreMLModel::StateLock& lk = sl.lock(i);
    switch (step.type) {
        case PipelineStepType::STANDARD_SCALER:
            return sl.model<QoreStandardScaler>(i)->fitTransformLocked(lk, data, xsink);
        case PipelineStepType::MINMAX_SCALER:
            return sl.model<QoreMinMaxScaler>(i)->fitTransformLocked(lk, data, xsink);
        case PipelineStepType::IMPUTER:
            return sl.model<QoreImputer>(i)->fitTransformLocked(lk, data, xsink);
        case PipelineStepType::PCA: {
            QoreListNode* list_result = sl.model<QorePCA>(i)->fitTransformInternalLocked(lk, data, xsink);
            if (*xsink) {
                return MatrixXd();
            }
            return pcaResultsToMatrix(list_result, xsink);
        }
        default:
            xsink->raiseException("ML-PIPELINE-ERROR",
                "step '%s' is not a transformer", step.name.c_str());
            return MatrixXd();
    }
}

MatrixXd QoreMLPipeline::applyTransformer(const MLPipelineStepLocks& sl, size_t i, const MatrixXd& data,
        ExceptionSink* xsink) const {
    const PipelineStep& step = steps[i];
    const QoreMLModel::StateLock& lk = sl.lock(i);
    switch (step.type) {
        case PipelineStepType::STANDARD_SCALER:
            return sl.model<QoreStandardScaler>(i)->transformLocked(lk, data, xsink);
        case PipelineStepType::MINMAX_SCALER:
            return sl.model<QoreMinMaxScaler>(i)->transformLocked(lk, data, xsink);
        case PipelineStepType::IMPUTER:
            return sl.model<QoreImputer>(i)->transformLocked(lk, data, xsink);
        case PipelineStepType::PCA: {
            QoreListNode* list_result = sl.model<QorePCA>(i)->transformMatrixLocked(lk, data, xsink);
            if (*xsink) {
                return MatrixXd();
            }
            return pcaResultsToMatrix(list_result, xsink);
        }
        default:
            xsink->raiseException("ML-PIPELINE-ERROR",
                "step '%s' is not a transformer", step.name.c_str());
            return MatrixXd();
    }
}

void QoreMLPipeline::fitMatrix(const MatrixXd& X, const VectorXd* y, ExceptionSink* xsink) {
    MLStateLock lk(mtx);
    if (steps.empty()) {
        xsink->raiseException("ML-PIPELINE-ERROR", "pipeline has no steps");
        return;
    }
    // Check shared-object permissions on every step object before fitting any step, so that a
    // non-shared pipeline cannot be used by restricted code to mutate a shared step model (qore#9139)
    for (const auto& step : steps) {
        if (qore_check_shared_object_change(step.obj, "fit a step of MLPipeline", xsink)) {
            return;
        }
    }
    // the target is checked before any step is fit, so that a refused fit leaves the steps as they are
    if (y && y->size() != X.rows()) {
        xsink->raiseException("ML-PIPELINE-ERROR", "the target has " QLLD " values but the data has " QLLD
            " rows; they must match", (int64)y->size(), (int64)X.rows());
        return;
    }

    // the order of the steps and the target are checked before any step is fit, so that a refused fit leaves the
    // pipeline as it was
    for (size_t i = 0; i < steps.size() - 1; ++i) {
        if (!isTransformer(steps[i].type)) {
            xsink->raiseException("ML-PIPELINE-ERROR",
                "step '%s' at position %d is an estimator but is not the last step; "
                "only the last step may be an estimator",
                steps[i].name.c_str(), static_cast<int>(i));
            return;
        }
    }
    if (!y) {
        const char* supervised = nullptr;
        switch (steps.back().type) {
            case PipelineStepType::LINEAR_REGRESSION: supervised = "LinearRegression"; break;
            case PipelineStepType::LOGISTIC_REGRESSION: supervised = "LogisticRegression"; break;
            case PipelineStepType::KNN_CLASSIFICATION: supervised = "KNN"; break;
            default: break;
        }
        if (supervised) {
            xsink->raiseException("ML-PIPELINE-ERROR", "%s estimator requires target vector y; use fitMatrix(X, y)",
                supervised);
            return;
        }
    }

    // the steps are fit with all of their locks held, so that the pipeline's steps are fit together, each on the
    // output of the fit of the steps before it in this call (qore#7896)
    MLPipelineStepLocks sl(steps, xsink);
    if (*xsink) {
        return;
    }

    // the steps are fit one after the other, each on the output of the steps before it, so once a step is fit, the
    // pipeline is fitted only when all of its steps are: a failure of a later step leaves the pipeline unfitted
    fitted = false;

    MatrixXd current = X;

    // Process all steps except the last
    for (size_t i = 0; i < steps.size() - 1; ++i) {
        current = fitTransformer(sl, i, current, xsink);
        if (*xsink) {
            return;
        }
        ML_DBG_HOLD_POINT("pipeline-step");
    }

    // Last step: can be transformer or estimator
    size_t li = steps.size() - 1;
    const PipelineStep& last = steps.back();
    const QoreMLModel::StateLock& llk = sl.lock(li);
    if (isTransformer(last.type)) {
        fitTransformer(sl, li, current, xsink);
    } else {
        // Fit the estimator
        switch (last.type) {
            case PipelineStepType::LINEAR_REGRESSION:
                assert(y);
                sl.model<QoreLinearRegression>(li)->fitLocked(llk, current, *y, xsink);
                break;
            case PipelineStepType::KMEANS:
                sl.model<QoreKMeans>(li)->fitLocked(llk, current, xsink);
                break;
            case PipelineStepType::ISOLATION_FOREST:
                sl.model<QoreIsolationForest>(li)->fitLocked(llk, current, xsink);
                break;
            case PipelineStepType::LOF:
                sl.model<QoreLOF>(li)->fitLocked(llk, current, xsink);
                break;
            case PipelineStepType::GMM:
                sl.model<QoreGMM>(li)->fitLocked(llk, current, xsink);
                break;
            case PipelineStepType::LOGISTIC_REGRESSION:
                assert(y);
                sl.model<QoreLogisticRegression>(li)->fitLocked(llk, current, *y, xsink);
                break;
            case PipelineStepType::KNN_CLASSIFICATION:
                assert(y);
                sl.model<QoreKNN>(li)->fitLocked(llk, current, *y, xsink);
                break;
            default:
                xsink->raiseException("ML-PIPELINE-ERROR",
                    "unknown estimator type for step '%s'", last.name.c_str());
                return;
        }
    }

    if (*xsink) {
        return;
    }
    fitted = true;
}

MatrixXd QoreMLPipeline::transformMatrix(const MatrixXd& X, ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-PIPELINE-ERROR",
            "pipeline has not been fitted: call fitMatrix() first");
        return MatrixXd();
    }

    // Apply all transformer steps (skip the estimator if last step is one)
    size_t n = steps.size();
    if (!isTransformer(steps.back().type)) {
        --n;  // skip last estimator
    }

    // one fitted state of each step that is applied for the whole call (qore#7896); the estimator is not used, so its
    // object is not needed (qore#7898)
    MLPipelineStepLocks sl(steps, xsink, n);
    if (*xsink) {
        return MatrixXd();
    }

    MatrixXd current = X;

    for (size_t i = 0; i < n; ++i) {
        current = applyTransformer(sl, i, current, xsink);
        if (*xsink) {
            return MatrixXd();
        }
        ML_DBG_HOLD_POINT("pipeline-step");
    }

    return current;
}

QoreHashNode* QoreMLPipeline::predict(const RowVectorXd& point, ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-PIPELINE-ERROR",
            "pipeline has not been fitted: call fitMatrix() first");
        return nullptr;
    }
    if (isTransformer(steps.back().type)) {
        xsink->raiseException("ML-PIPELINE-ERROR",
            "last step is a transformer, not an estimator; use transformMatrix() instead");
        return nullptr;
    }

    // one fitted state of each step for the whole call (qore#7896)
    MLPipelineStepLocks sl(steps, xsink);
    if (*xsink) {
        return nullptr;
    }

    // Transform through all transformer steps
    MatrixXd current(1, point.size());
    current.row(0) = point;
    for (size_t i = 0; i < steps.size() - 1; ++i) {
        current = applyTransformer(sl, i, current, xsink);
        if (*xsink) {
            return nullptr;
        }
        ML_DBG_HOLD_POINT("pipeline-step");
    }

    RowVectorXd transformed = current.row(0);

    // Predict with the estimator
    size_t li = steps.size() - 1;
    const PipelineStep& last = steps.back();
    const QoreMLModel::StateLock& llk = sl.lock(li);
    switch (last.type) {
        case PipelineStepType::LINEAR_REGRESSION:
            return sl.model<QoreLinearRegression>(li)->predictLocked(llk, transformed, xsink);
        case PipelineStepType::KMEANS:
            return sl.model<QoreKMeans>(li)->predictLocked(llk, transformed, xsink);
        case PipelineStepType::ISOLATION_FOREST:
            return sl.model<QoreIsolationForest>(li)->scoreLocked(llk, transformed, xsink);
        case PipelineStepType::LOF:
            return sl.model<QoreLOF>(li)->scoreLocked(llk, transformed, xsink);
        case PipelineStepType::GMM:
            return sl.model<QoreGMM>(li)->predictLocked(llk, transformed, xsink);
        case PipelineStepType::LOGISTIC_REGRESSION:
            return sl.model<QoreLogisticRegression>(li)->predictLocked(llk, transformed, xsink);
        case PipelineStepType::KNN_CLASSIFICATION: {
            QoreKNN* knn = sl.model<QoreKNN>(li);
            return (knn->getTask() == "regression")
                ? knn->predictRegressionLocked(llk, transformed, xsink)
                : knn->predictClassificationLocked(llk, transformed, xsink);
        }
        default:
            xsink->raiseException("ML-PIPELINE-ERROR",
                "unknown estimator type for step '%s'", last.name.c_str());
            return nullptr;
    }
}

QoreListNode* QoreMLPipeline::predictMatrix(const MatrixXd& X, ExceptionSink* xsink) const {
    MLStateLock lk(mtx);

    if (!fitted) {
        xsink->raiseException("ML-PIPELINE-ERROR",
            "pipeline has not been fitted: call fitMatrix() first");
        return nullptr;
    }
    if (isTransformer(steps.back().type)) {
        xsink->raiseException("ML-PIPELINE-ERROR",
            "last step is a transformer, not an estimator; use transformMatrix() instead");
        return nullptr;
    }

    // one fitted state of each step for the whole call (qore#7896)
    MLPipelineStepLocks sl(steps, xsink);
    if (*xsink) {
        return nullptr;
    }

    // Transform through all transformer steps
    MatrixXd current = X;
    for (size_t i = 0; i < steps.size() - 1; ++i) {
        current = applyTransformer(sl, i, current, xsink);
        if (*xsink) {
            return nullptr;
        }
        ML_DBG_HOLD_POINT("pipeline-step");
    }

    // Predict with the estimator
    size_t li = steps.size() - 1;
    const PipelineStep& last = steps.back();
    const QoreMLModel::StateLock& llk = sl.lock(li);
    switch (last.type) {
        case PipelineStepType::LINEAR_REGRESSION:
            return sl.model<QoreLinearRegression>(li)->predictMatrixLocked(llk, current, xsink);
        case PipelineStepType::KMEANS:
            return sl.model<QoreKMeans>(li)->predictMatrixLocked(llk, current, xsink);
        case PipelineStepType::ISOLATION_FOREST:
            return sl.model<QoreIsolationForest>(li)->scoreMatrixLocked(llk, current, xsink);
        case PipelineStepType::LOF:
            return sl.model<QoreLOF>(li)->scoreMatrixLocked(llk, current, xsink);
        case PipelineStepType::GMM:
            return sl.model<QoreGMM>(li)->predictMatrixLocked(llk, current, xsink);
        case PipelineStepType::LOGISTIC_REGRESSION:
            return sl.model<QoreLogisticRegression>(li)->predictMatrixLocked(llk, current, xsink);
        case PipelineStepType::KNN_CLASSIFICATION: {
            QoreKNN* knn = sl.model<QoreKNN>(li);
            return (knn->getTask() == "regression")
                ? knn->predictRegressionMatrixLocked(llk, current, xsink)
                : knn->predictClassificationMatrixLocked(llk, current, xsink);
        }
        default:
            xsink->raiseException("ML-PIPELINE-ERROR",
                "unknown estimator type for step '%s'", last.name.c_str());
            return nullptr;
    }
}

QoreListNode* QoreMLPipeline::getStepNames(ExceptionSink* xsink) const {
    MLStateLock lk(mtx);
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& step : steps) {
        rv->push(new QoreStringNode(step.name), xsink);
    }
    return rv.release();
}
