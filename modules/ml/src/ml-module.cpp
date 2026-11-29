/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ml-module.cpp

    Qore ml module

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

#include "qore/Qore.h"
#include "qore/intern/qore_keyed_hash.h"

#include "ml_serialization.h"
#include "QC_AbstractMLModel.h"
#include "QC_AbstractMLEstimator.h"
#include "QC_AbstractMLRegressor.h"
#include "QC_AbstractMLClassifier.h"
#include "QC_AbstractMLClusterer.h"
#include "QC_AbstractMLAnomalyDetector.h"
#include "QC_AbstractMLTransformer.h"
#include "QC_AbstractMLTimeSeries.h"
#include "QC_IsolationForest.h"
#include "QC_DBSCAN.h"
#include "QC_KMeans.h"
#include "QC_HoltWinters.h"
#include "QC_PCA.h"
#include "QC_SeasonalDecomposition.h"
#include "QC_LinearRegression.h"
#include "QC_Ridge.h"
#include "QC_Lasso.h"
#include "QC_ElasticNet.h"
#include "QC_LogisticRegression.h"
#include "QC_LOF.h"
#include "QC_KNN.h"
#include "QC_GMM.h"
#include "QC_Tensor.h"
#include "QC_OnnxModel.h"
#include "QC_StandardScaler.h"
#include "QC_MinMaxScaler.h"
#include "QC_Imputer.h"
#include "QC_MLPipeline.h"
#include "QC_CrossValidator.h"
#include "QC_DecisionTree.h"
#include "QC_RandomForest.h"
#include "QC_GradientBoostedTrees.h"
#include "QC_SVM.h"
#include "QC_NaiveBayes.h"
#include "QC_OneHotEncoder.h"
#include "QC_LabelEncoder.h"
#include "QC_VarianceThreshold.h"
#include "QC_PolynomialFeatures.h"
#include "QC_SelectKBest.h"
#include "QC_RFE.h"
#include "QC_ADWIN.h"
#include "QC_PageHinkley.h"
#include "QC_DDM.h"
#include "QC_DateTimeFeatures.h"
#include "QC_TextFeatures.h"
#include "QC_SparseMatrix.h"

static void ml_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink);
static void ml_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink);
static void ml_module_delete();

extern QoreNamespace MLNS;

extern "C" DLLEXPORT void ml_qore_module_desc(QoreModuleInfo& mod_info) {
    mod_info.name = "ml";
    mod_info.version = PACKAGE_VERSION;
    mod_info.desc = "Machine learning module providing thread-safe ML algorithms "
                    "and model inference for Qore";
    mod_info.author = "Qore Technologies, s.r.o.";
    mod_info.url = "https://qore.org";
    mod_info.api_major = QORE_MODULE_API_MAJOR;
    mod_info.api_minor = QORE_MODULE_API_MINOR;
    mod_info.init = ml_module_init;
    mod_info.ns_init = ml_module_ns_init;
    mod_info.del = ml_module_delete;
    // the namespace is purged when the module is deleted, before the types are freed (see QoreModuleInfo::ns)
    mod_info.ns = &MLNS;
    mod_info.license = QL_MIT;
    mod_info.license_str = "MIT";
}

QoreNamespace MLNS("Qore::ML");

//! Wraps a freshly-deserialized priv pointer in a QoreObject of the right qclass.
/** The algorithm tag is the same string written by ml_serialize() (i.e. the value
    returned by QoreMLModel::getAlgorithmName()). On unknown algorithm the priv is
    deref'd and an ML-DESERIALIZE-ERROR is raised.

    @param algorithm  algorithm tag from the serialization header
    @param priv       freshly-allocated priv pointer (factory takes ownership on success)
    @param pgm        the calling Qore program (the QoreObject is bound to this program)
    @param xsink      exception sink for the unknown-algorithm error path
    @return new QoreObject on success, nullptr on failure (priv is consumed in both cases)
*/
QoreObject* makeMLModelObject(const std::string& algorithm, AbstractPrivateData* priv,
        QoreProgram* pgm, ExceptionSink* xsink) {
    struct Entry {
        const char* name;
        QoreClass** cls;
        qore_classid_t* cid;
    };
    static const Entry table[] = {
        {"KMeans",               &QC_KMEANS,               &CID_KMEANS},
        {"LinearRegression",     &QC_LINEARREGRESSION,     &CID_LINEARREGRESSION},
        {"Ridge",                &QC_RIDGE,                &CID_RIDGE},
        {"Lasso",                &QC_LASSO,                &CID_LASSO},
        {"ElasticNet",           &QC_ELASTICNET,           &CID_ELASTICNET},
        {"LogisticRegression",   &QC_LOGISTICREGRESSION,   &CID_LOGISTICREGRESSION},
        {"PCA",                  &QC_PCA,                  &CID_PCA},
        {"IsolationForest",      &QC_ISOLATIONFOREST,      &CID_ISOLATIONFOREST},
        {"LOF",                  &QC_LOF,                  &CID_LOF},
        {"GMM",                  &QC_GMM,                  &CID_GMM},
        {"HoltWinters",          &QC_HOLTWINTERS,          &CID_HOLTWINTERS},
        {"KNN",                  &QC_KNN,                  &CID_KNN},
        {"StandardScaler",       &QC_STANDARDSCALER,       &CID_STANDARDSCALER},
        {"MinMaxScaler",         &QC_MINMAXSCALER,         &CID_MINMAXSCALER},
        {"Imputer",              &QC_IMPUTER,              &CID_IMPUTER},
        {"DecisionTree",         &QC_DECISIONTREE,         &CID_DECISIONTREE},
        {"RandomForest",         &QC_RANDOMFOREST,         &CID_RANDOMFOREST},
        {"GradientBoostedTrees", &QC_GRADIENTBOOSTEDTREES, &CID_GRADIENTBOOSTEDTREES},
        {"SVM",                  &QC_SVM,                  &CID_SVM},
        {"NaiveBayes",           &QC_NAIVEBAYES,           &CID_NAIVEBAYES},
        {"OneHotEncoder",        &QC_ONEHOTENCODER,        &CID_ONEHOTENCODER},
        {"LabelEncoder",         &QC_LABELENCODER,         &CID_LABELENCODER},
        {"VarianceThreshold",    &QC_VARIANCETHRESHOLD,    &CID_VARIANCETHRESHOLD},
        {"PolynomialFeatures",   &QC_POLYNOMIALFEATURES,   &CID_POLYNOMIALFEATURES},
        {"SelectKBest",          &QC_SELECTKBEST,          &CID_SELECTKBEST},
        {"RFE",                  &QC_RFE,                  &CID_RFE},
        {"DateTimeFeatures",     &QC_DATETIMEFEATURES,     &CID_DATETIMEFEATURES},
        {"TextFeatures",         &QC_TEXTFEATURES,         &CID_TEXTFEATURES},
        {"SparseMatrix",         &QC_SPARSEMATRIX,         &CID_SPARSEMATRIX},
        {"MLPipeline",           &QC_MLPIPELINE,           &CID_MLPIPELINE},
    };
    for (const Entry& e : table) {
        if (algorithm == e.name) {
            if (*e.cid == CID_MLPIPELINE) {
                // the object's steps internal member takes over the references to the restored step objects
                ReferenceHolder<QoreMLPipeline> pipeline(static_cast<QoreMLPipeline*>(priv), xsink);
                ReferenceHolder<QoreObject> obj(new QoreObject(*e.cls, pgm), xsink);
                if (pipeline->attach(*obj, xsink)) {
                    return nullptr;
                }
                obj->setPrivate(*e.cid, pipeline.release());
                return obj.release();
            }
            QoreObject* obj = new QoreObject(*e.cls, pgm);
            obj->setPrivate(*e.cid, priv);
            return obj;
        }
    }
    priv->deref(xsink);
    xsink->raiseException("ML-DESERIALIZE-ERROR",
        "unknown algorithm '%s'", algorithm.c_str());
    return nullptr;
}

// Forward declarations for hashdecl init functions (generated from ql_ml.qpp)
DLLLOCAL TypedHashDecl* init_hashdecl_IsolationForestResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_DBSCANResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_KMeansResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_HoltWintersResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_PCAResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_SeasonalDecompositionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_LinearRegressionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_LinearRegressionModelInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_RidgeResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_RidgeModelInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_LassoResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_LassoModelInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ElasticNetResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ElasticNetModelInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_LogisticRegressionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_LOFResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_GMMResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_KNNClassificationResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_KNNRegressionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxTensorInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxProviderConfig(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxDeviceBindingConfig(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxProviderDiagnostic(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxSessionConfig(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxModelInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxContentDependency(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_OnnxContentIdentity(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_StandardScalerInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_MinMaxScalerInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ImputerInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ConfusionMatrixResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ClassMetrics(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_ClassificationReport(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_CrossValidationFold(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_DecisionTreeClassificationResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_DecisionTreeRegressionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_FeatureImportanceInfo(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_RandomForestClassificationResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_RandomForestRegressionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_GBTClassificationResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_GBTRegressionResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_SVMResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_NaiveBayesResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_HypothesisTestResult(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_MLCapabilities(QoreNamespace& ns);

// Global hashdecl pointers (referenced by generated QPP code)
const TypedHashDecl* hashdeclIsolationForestResult;
const TypedHashDecl* hashdeclDBSCANResult;
const TypedHashDecl* hashdeclKMeansResult;
const TypedHashDecl* hashdeclHoltWintersResult;
const TypedHashDecl* hashdeclPCAResult;
const TypedHashDecl* hashdeclSeasonalDecompositionResult;
const TypedHashDecl* hashdeclLinearRegressionResult;
const TypedHashDecl* hashdeclLinearRegressionModelInfo;
const TypedHashDecl* hashdeclRidgeResult;
const TypedHashDecl* hashdeclRidgeModelInfo;
const TypedHashDecl* hashdeclLassoResult;
const TypedHashDecl* hashdeclLassoModelInfo;
const TypedHashDecl* hashdeclElasticNetResult;
const TypedHashDecl* hashdeclElasticNetModelInfo;
const TypedHashDecl* hashdeclLogisticRegressionResult;
const TypedHashDecl* hashdeclLOFResult;
const TypedHashDecl* hashdeclGMMResult;
const TypedHashDecl* hashdeclKNNClassificationResult;
const TypedHashDecl* hashdeclKNNRegressionResult;
const TypedHashDecl* hashdeclOnnxTensorInfo;
const TypedHashDecl* hashdeclOnnxProviderConfig;
const TypedHashDecl* hashdeclOnnxDeviceBindingConfig;
const TypedHashDecl* hashdeclOnnxProviderDiagnostic;
const TypedHashDecl* hashdeclOnnxSessionConfig;
const TypedHashDecl* hashdeclOnnxModelInfo;
const TypedHashDecl* hashdeclOnnxContentDependency;
const TypedHashDecl* hashdeclOnnxContentIdentity;
const TypedHashDecl* hashdeclStandardScalerInfo;
const TypedHashDecl* hashdeclMinMaxScalerInfo;
const TypedHashDecl* hashdeclImputerInfo;
const TypedHashDecl* hashdeclConfusionMatrixResult;
const TypedHashDecl* hashdeclClassMetrics;
const TypedHashDecl* hashdeclClassificationReport;
const TypedHashDecl* hashdeclCrossValidationFold;
const TypedHashDecl* hashdeclDecisionTreeClassificationResult;
const TypedHashDecl* hashdeclDecisionTreeRegressionResult;
const TypedHashDecl* hashdeclFeatureImportanceInfo;
const TypedHashDecl* hashdeclRandomForestClassificationResult;
const TypedHashDecl* hashdeclRandomForestRegressionResult;
const TypedHashDecl* hashdeclGBTClassificationResult;
const TypedHashDecl* hashdeclGBTRegressionResult;
const TypedHashDecl* hashdeclSVMResult;
const TypedHashDecl* hashdeclNaiveBayesResult;
const TypedHashDecl* hashdeclHypothesisTestResult;
const TypedHashDecl* hashdeclMLCapabilities;

// Forward declarations for function init (generated from ql_ml.qpp)
DLLLOCAL void init_ml_functions(QoreNamespace& ns);

#if defined(DEBUG) && defined(HAVE_ONNXRUNTIME)
// debug builds: records a failure of an automatically selected provider as a model's failure records it
static QoreValue f_ml_dbg_onnx_record_auto_provider_failure(const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreStringValueHelper provider(args->retrieveEntry(0));
    return qore_ml_onnx_record_auto_provider_failure(provider->c_str());
}

// debug builds: returns true if a failure of the provider is recorded for all models
static QoreValue f_ml_dbg_onnx_auto_provider_disabled(const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreStringValueHelper provider(args->retrieveEntry(0));
    return qore_ml_onnx_auto_provider_disabled(provider->c_str());
}

// debug builds: forgets the recorded failures
static QoreValue f_ml_dbg_onnx_clear_auto_provider_failures(const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    qore_ml_onnx_clear_auto_provider_failures();
    return QoreValue();
}

// debug builds: records a session that the provider created, as a model's success records it
static QoreValue f_ml_dbg_onnx_record_auto_provider_success(const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreStringValueHelper provider(args->retrieveEntry(0));
    return qore_ml_onnx_record_auto_provider_success(provider->c_str());
}

// debug builds: makes the delays of the recorded failures pass at once
static QoreValue f_ml_dbg_onnx_expire_auto_provider_failures(const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    qore_ml_onnx_expire_auto_provider_failures();
    return QoreValue();
}

// debug builds: returns the record of a provider
static QoreValue f_ml_dbg_onnx_auto_provider_failure_info(const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    QoreStringValueHelper provider(args->retrieveEntry(0));
    return qore_ml_onnx_auto_provider_failure_info(provider->c_str(), xsink);
}
#endif

#ifdef DEBUG
// debug builds: arms a hold point of the tests of the state locks (qore#7893)
static QoreValue f_ml_dbg_state_hold_arm(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreStringValueHelper point(args->retrieveEntry(0));
    mlDbgHoldArm(std::string(point->c_str(), point->size()));
    return QoreValue();
}

// debug builds: waits until a thread is held at the armed point; false if the hold was released first
static QoreValue f_ml_dbg_state_hold_wait(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return mlDbgHoldWait();
}

// debug builds: releases the held thread and returns whether a thread was held and a reader waited for a lock
static QoreValue f_ml_dbg_state_hold_release(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return mlDbgHoldRelease();
}
#endif

static void ml_module_init(QoreModuleInitContext& ctx, ExceptionSink& xsink) {
    // the hash tables of the module that are keyed by data use the keyed hash of the process; its key is created
    // here, where a failure is reported, so that constructing such a table later cannot fail (qore#7750)
    if (qore_intern_hash_process_key_check(&xsink)) {
        return;
    }
    if (qore_ml_onnx_register_fork_handlers(&xsink)) {
        return;
    }
    // Pre-initialize all classes first (creates class objects without methods)
    preinitAbstractMLModelClass();
    preinitAbstractMLEstimatorClass();
    preinitAbstractMLRegressorClass();
    preinitAbstractMLClassifierClass();
    preinitAbstractMLClustererClass();
    preinitAbstractMLAnomalyDetectorClass();
    preinitAbstractMLTransformerClass();
    preinitAbstractMLTimeSeriesClass();
    preinitIsolationForestClass();
    preinitDBSCANClass();
    preinitKMeansClass();
    preinitHoltWintersClass();
    preinitPCAClass();
    preinitSeasonalDecompositionClass();
    preinitLinearRegressionClass();
    preinitRidgeClass();
    preinitLassoClass();
    preinitElasticNetClass();
    preinitLogisticRegressionClass();
    preinitLOFClass();
    preinitKNNClass();
    preinitGMMClass();
    preinitTensorClass();
    preinitOnnxRunOptionsClass();
    preinitOnnxIoBindingClass();
    preinitOnnxModelClass();
    preinitOnnxSessionLeaseClass();
    preinitOnnxSessionPoolClass();
    preinitStandardScalerClass();
    preinitMinMaxScalerClass();
    preinitImputerClass();
    preinitMLPipelineClass();
    preinitCrossValidatorClass();
    preinitDecisionTreeClass();
    preinitRandomForestClass();
    preinitGradientBoostedTreesClass();
    preinitSVMClass();
    preinitNaiveBayesClass();
    preinitOneHotEncoderClass();
    preinitLabelEncoderClass();
    preinitVarianceThresholdClass();
    preinitPolynomialFeaturesClass();
    preinitSelectKBestClass();
    preinitRFEClass();
    preinitADWINClass();
    preinitPageHinkleyClass();
    preinitDDMClass();
    preinitDateTimeFeaturesClass();
    preinitTextFeaturesClass();
    preinitSparseMatrixClass();

    // Initialize hashdecls (store in globals for generated QPP code)
    hashdeclIsolationForestResult = init_hashdecl_IsolationForestResult(MLNS);
    hashdeclDBSCANResult = init_hashdecl_DBSCANResult(MLNS);
    hashdeclKMeansResult = init_hashdecl_KMeansResult(MLNS);
    hashdeclHoltWintersResult = init_hashdecl_HoltWintersResult(MLNS);
    hashdeclPCAResult = init_hashdecl_PCAResult(MLNS);
    hashdeclSeasonalDecompositionResult = init_hashdecl_SeasonalDecompositionResult(MLNS);
    hashdeclLinearRegressionResult = init_hashdecl_LinearRegressionResult(MLNS);
    hashdeclLinearRegressionModelInfo = init_hashdecl_LinearRegressionModelInfo(MLNS);
    hashdeclRidgeResult = init_hashdecl_RidgeResult(MLNS);
    hashdeclRidgeModelInfo = init_hashdecl_RidgeModelInfo(MLNS);
    hashdeclLassoResult = init_hashdecl_LassoResult(MLNS);
    hashdeclLassoModelInfo = init_hashdecl_LassoModelInfo(MLNS);
    hashdeclElasticNetResult = init_hashdecl_ElasticNetResult(MLNS);
    hashdeclElasticNetModelInfo = init_hashdecl_ElasticNetModelInfo(MLNS);
    hashdeclLogisticRegressionResult = init_hashdecl_LogisticRegressionResult(MLNS);
    hashdeclLOFResult = init_hashdecl_LOFResult(MLNS);
    hashdeclGMMResult = init_hashdecl_GMMResult(MLNS);
    hashdeclKNNClassificationResult = init_hashdecl_KNNClassificationResult(MLNS);
    hashdeclKNNRegressionResult = init_hashdecl_KNNRegressionResult(MLNS);
    hashdeclOnnxTensorInfo = init_hashdecl_OnnxTensorInfo(MLNS);
    hashdeclOnnxProviderConfig = init_hashdecl_OnnxProviderConfig(MLNS);
    hashdeclOnnxDeviceBindingConfig = init_hashdecl_OnnxDeviceBindingConfig(MLNS);
    hashdeclOnnxProviderDiagnostic = init_hashdecl_OnnxProviderDiagnostic(MLNS);
    // OnnxSessionConfig references OnnxDeviceBindingConfig; init it after the above
    hashdeclOnnxSessionConfig = init_hashdecl_OnnxSessionConfig(MLNS);
    hashdeclOnnxModelInfo = init_hashdecl_OnnxModelInfo(MLNS);
    hashdeclOnnxContentDependency = init_hashdecl_OnnxContentDependency(MLNS);
    // OnnxContentIdentity references OnnxContentDependency; init it after the above
    hashdeclOnnxContentIdentity = init_hashdecl_OnnxContentIdentity(MLNS);
    hashdeclStandardScalerInfo = init_hashdecl_StandardScalerInfo(MLNS);
    hashdeclMinMaxScalerInfo = init_hashdecl_MinMaxScalerInfo(MLNS);
    hashdeclImputerInfo = init_hashdecl_ImputerInfo(MLNS);
    hashdeclConfusionMatrixResult = init_hashdecl_ConfusionMatrixResult(MLNS);
    hashdeclClassMetrics = init_hashdecl_ClassMetrics(MLNS);
    hashdeclClassificationReport = init_hashdecl_ClassificationReport(MLNS);
    hashdeclCrossValidationFold = init_hashdecl_CrossValidationFold(MLNS);
    hashdeclDecisionTreeClassificationResult = init_hashdecl_DecisionTreeClassificationResult(MLNS);
    hashdeclDecisionTreeRegressionResult = init_hashdecl_DecisionTreeRegressionResult(MLNS);
    hashdeclFeatureImportanceInfo = init_hashdecl_FeatureImportanceInfo(MLNS);
    hashdeclRandomForestClassificationResult = init_hashdecl_RandomForestClassificationResult(MLNS);
    hashdeclRandomForestRegressionResult = init_hashdecl_RandomForestRegressionResult(MLNS);
    hashdeclGBTClassificationResult = init_hashdecl_GBTClassificationResult(MLNS);
    hashdeclGBTRegressionResult = init_hashdecl_GBTRegressionResult(MLNS);
    hashdeclSVMResult = init_hashdecl_SVMResult(MLNS);
    hashdeclNaiveBayesResult = init_hashdecl_NaiveBayesResult(MLNS);
    hashdeclHypothesisTestResult = init_hashdecl_HypothesisTestResult(MLNS);
    hashdeclMLCapabilities = init_hashdecl_MLCapabilities(MLNS);

    // Add classes to namespace (adds methods that may reference other classes).
    // Abstract base classes must be registered before any concrete subclass that
    // uses vparent= references them.
    MLNS.addSystemClass(initAbstractMLModelClass(MLNS));
    MLNS.addSystemClass(initAbstractMLEstimatorClass(MLNS));
    MLNS.addSystemClass(initAbstractMLRegressorClass(MLNS));
    MLNS.addSystemClass(initAbstractMLClassifierClass(MLNS));
    MLNS.addSystemClass(initAbstractMLClustererClass(MLNS));
    MLNS.addSystemClass(initAbstractMLAnomalyDetectorClass(MLNS));
    MLNS.addSystemClass(initAbstractMLTransformerClass(MLNS));
    MLNS.addSystemClass(initAbstractMLTimeSeriesClass(MLNS));
    MLNS.addSystemClass(initIsolationForestClass(MLNS));
    MLNS.addSystemClass(initDBSCANClass(MLNS));
    MLNS.addSystemClass(initKMeansClass(MLNS));
    MLNS.addSystemClass(initHoltWintersClass(MLNS));
    MLNS.addSystemClass(initPCAClass(MLNS));
    MLNS.addSystemClass(initSeasonalDecompositionClass(MLNS));
    MLNS.addSystemClass(initLinearRegressionClass(MLNS));
    MLNS.addSystemClass(initRidgeClass(MLNS));
    MLNS.addSystemClass(initLassoClass(MLNS));
    MLNS.addSystemClass(initElasticNetClass(MLNS));
    MLNS.addSystemClass(initLogisticRegressionClass(MLNS));
    MLNS.addSystemClass(initLOFClass(MLNS));
    MLNS.addSystemClass(initKNNClass(MLNS));
    MLNS.addSystemClass(initGMMClass(MLNS));
    MLNS.addSystemClass(initTensorClass(MLNS));
    MLNS.addSystemClass(initOnnxRunOptionsClass(MLNS));
    MLNS.addSystemClass(initOnnxIoBindingClass(MLNS));
    MLNS.addSystemClass(initOnnxModelClass(MLNS));
    MLNS.addSystemClass(initOnnxSessionLeaseClass(MLNS));
    MLNS.addSystemClass(initOnnxSessionPoolClass(MLNS));
    MLNS.addSystemClass(initStandardScalerClass(MLNS));
    MLNS.addSystemClass(initMinMaxScalerClass(MLNS));
    MLNS.addSystemClass(initImputerClass(MLNS));
    MLNS.addSystemClass(initMLPipelineClass(MLNS));
    MLNS.addSystemClass(initCrossValidatorClass(MLNS));
    MLNS.addSystemClass(initDecisionTreeClass(MLNS));
    MLNS.addSystemClass(initRandomForestClass(MLNS));
    MLNS.addSystemClass(initGradientBoostedTreesClass(MLNS));
    MLNS.addSystemClass(initSVMClass(MLNS));
    MLNS.addSystemClass(initNaiveBayesClass(MLNS));
    MLNS.addSystemClass(initOneHotEncoderClass(MLNS));
    MLNS.addSystemClass(initLabelEncoderClass(MLNS));
    MLNS.addSystemClass(initVarianceThresholdClass(MLNS));
    MLNS.addSystemClass(initPolynomialFeaturesClass(MLNS));
    MLNS.addSystemClass(initSelectKBestClass(MLNS));
    MLNS.addSystemClass(initRFEClass(MLNS));
    MLNS.addSystemClass(initADWINClass(MLNS));
    MLNS.addSystemClass(initPageHinkleyClass(MLNS));
    MLNS.addSystemClass(initDDMClass(MLNS));
    MLNS.addSystemClass(initDateTimeFeaturesClass(MLNS));
    MLNS.addSystemClass(initTextFeaturesClass(MLNS));
    MLNS.addSystemClass(initSparseMatrixClass(MLNS));

    // Add namespace-level functions
    init_ml_functions(MLNS);
#ifdef DEBUG
    // debug builds: the hold points of the tests of the state locks of the models and validators (qore#7893)
    MLNS.addBuiltinVariant("ml_dbg_state_hold_arm", f_ml_dbg_state_hold_arm, QCF_NO_FLAGS, QDOM_PROCESS,
        nothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "point");
    MLNS.addBuiltinVariant("ml_dbg_state_hold_wait", f_ml_dbg_state_hold_wait, QCF_NO_FLAGS, QDOM_PROCESS,
        boolTypeInfo);
    MLNS.addBuiltinVariant("ml_dbg_state_hold_release", f_ml_dbg_state_hold_release, QCF_NO_FLAGS, QDOM_PROCESS,
        hashTypeInfo);
#endif
#if defined(DEBUG) && defined(HAVE_ONNXRUNTIME)
    // debug builds: the record of the failed automatic ONNX Runtime providers, for tests (qore#7672)
    MLNS.addBuiltinVariant("ml_dbg_onnx_record_auto_provider_failure", f_ml_dbg_onnx_record_auto_provider_failure,
        QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "provider");
    MLNS.addBuiltinVariant("ml_dbg_onnx_auto_provider_disabled", f_ml_dbg_onnx_auto_provider_disabled,
        QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "provider");
    MLNS.addBuiltinVariant("ml_dbg_onnx_clear_auto_provider_failures", f_ml_dbg_onnx_clear_auto_provider_failures,
        QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo);
    MLNS.addBuiltinVariant("ml_dbg_onnx_record_auto_provider_success", f_ml_dbg_onnx_record_auto_provider_success,
        QCF_NO_FLAGS, QDOM_DEFAULT, boolTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "provider");
    MLNS.addBuiltinVariant("ml_dbg_onnx_expire_auto_provider_failures", f_ml_dbg_onnx_expire_auto_provider_failures,
        QCF_NO_FLAGS, QDOM_PROCESS, nothingTypeInfo);
    MLNS.addBuiltinVariant("ml_dbg_onnx_auto_provider_failure_info", f_ml_dbg_onnx_auto_provider_failure_info,
        QCF_NO_FLAGS, QDOM_DEFAULT, autoHashOrNothingTypeInfo, 1, stringTypeInfo, QORE_PARAM_NO_ARG, "provider");
#endif

    // Register algorithm deserializers for model persistence
    MLSerialization::registerAlgorithm("KMeans", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreKMeans::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("LinearRegression", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreLinearRegression::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("Ridge", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreRidge::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("Lasso", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreLasso::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("ElasticNet", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreElasticNet::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("LogisticRegression", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreLogisticRegression::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("PCA", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QorePCA::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("IsolationForest", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreIsolationForest::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("LOF", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreLOF::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("GMM", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreGMM::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("HoltWinters", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreHoltWinters::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("KNN", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreKNN::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("StandardScaler", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreStandardScaler::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("MinMaxScaler", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreMinMaxScaler::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("Imputer", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreImputer::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("DecisionTree", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreDecisionTree::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("RandomForest", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreRandomForest::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("GradientBoostedTrees", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreGradientBoostedTrees::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("SVM", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreSVM::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("NaiveBayes", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreNaiveBayes::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("OneHotEncoder", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreOneHotEncoder::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("LabelEncoder", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreLabelEncoder::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("VarianceThreshold", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreVarianceThreshold::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("PolynomialFeatures", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QorePolynomialFeatures::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("SelectKBest", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreSelectKBest::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("RFE", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreRFE::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("SparseMatrix", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreSparseMatrix::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("DateTimeFeatures", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreDateTimeFeatures::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("TextFeatures", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreTextFeatures::deserializeState(data, len, xsink);
    });
    MLSerialization::registerAlgorithm("MLPipeline", [](const uint8_t* data, size_t len,
        ExceptionSink* xsink) -> AbstractPrivateData* {
        return QoreMLPipeline::deserializeState(data, len, xsink);
    });
}

static void ml_module_ns_init(QoreNamespace* rns, QoreNamespace* qns, ExceptionSink& xsink) {
    qns->addNamespace(MLNS.copy());
}

static void ml_module_delete() {
    qore_ml_onnx_unregister_fork_handlers();
    // MLNS is purged by the module manager after this function returns (see QoreModuleInfo::ns)
}
