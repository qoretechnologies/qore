/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_OnnxModel.h

    Qore ml module - OnnxModel class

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

#ifndef _QORE_MODULE_ML_QC_ONNXMODEL_H
#define _QORE_MODULE_ML_QC_ONNXMODEL_H

#include <qore/Qore.h>
#include <qore/QoreFuture.h>
#include <qore/QoreSandboxManager.h>
#include "qore/intern/QoreNeverDestroyed.h"

#include "QC_Tensor.h"
#include "OnnxContentIdentity.h"
#include "ml_common.h"

#include <limits>
#include <vector>
#include <string>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <chrono>
#include <deque>
#include <atomic>

#ifdef HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#include <unordered_map>
#endif

DLLEXPORT extern qore_classid_t CID_ONNXMODEL;
DLLEXPORT extern qore_classid_t CID_ONNXRUNOPTIONS;
DLLEXPORT extern qore_classid_t CID_ONNXIOBINDING;
DLLEXPORT extern qore_classid_t CID_ONNXSESSIONPOOL;
DLLEXPORT extern qore_classid_t CID_ONNXSESSIONLEASE;
DLLLOCAL extern QoreClass* QC_ONNXMODEL;
DLLLOCAL extern QoreClass* QC_ONNXRUNOPTIONS;
DLLLOCAL extern QoreClass* QC_ONNXIOBINDING;
DLLLOCAL extern QoreClass* QC_ONNXSESSIONPOOL;
DLLLOCAL extern QoreClass* QC_ONNXSESSIONLEASE;

// ONNX hashdecls (defined by the qpp-generated registration code in ql_ml.cpp)
extern const TypedHashDecl* hashdeclOnnxTensorInfo;
extern const TypedHashDecl* hashdeclOnnxModelInfo;
extern const TypedHashDecl* hashdeclOnnxProviderConfig;
extern const TypedHashDecl* hashdeclOnnxDeviceBindingConfig;
extern const TypedHashDecl* hashdeclOnnxSessionConfig;
extern const TypedHashDecl* hashdeclOnnxProviderDiagnostic;

DLLLOCAL void preinitOnnxModelClass();
DLLLOCAL void preinitOnnxRunOptionsClass();
DLLLOCAL void preinitOnnxIoBindingClass();
DLLLOCAL void preinitOnnxSessionPoolClass();
DLLLOCAL void preinitOnnxSessionLeaseClass();
DLLLOCAL QoreClass* initOnnxModelClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initOnnxRunOptionsClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initOnnxIoBindingClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initOnnxSessionPoolClass(QoreNamespace& ns);
DLLLOCAL QoreClass* initOnnxSessionLeaseClass(QoreNamespace& ns);

#ifdef HAVE_ONNXRUNTIME

//! Returns available ONNX Runtime providers as a Qore list
DLLLOCAL QoreListNode* qore_ml_get_onnx_providers(ExceptionSink* xsink);

//! Returns known ONNX Runtime provider option metadata
DLLLOCAL QoreHashNode* qore_ml_get_onnx_provider_options(ExceptionSink* xsink);

//! Saves an optimized ONNX or ORT artifact by loading the input model with ONNX Runtime
DLLLOCAL QoreHashNode* qore_ml_onnx_optimize_model(const char* input_path, const char* output_path,
    const QoreHashNode* config, bool ort_format, ExceptionSink* xsink);

//! Input/output tensor metadata
struct TensorMeta {
    std::string name;
    ONNXTensorElementDataType element_type;
    std::vector<int64_t> shape;
    std::vector<std::string> symbolic_shape;
};

//! Execution provider diagnostic information
struct OnnxProviderDiagnostic {
    std::string name;
    std::unordered_map<std::string, std::string> options;
    std::string error;
    bool requested = false;
    bool required = false;
    bool available = false;
    bool appended = false;
    bool auto_selected = false;
    bool active = false;
    bool cpu_fallback = false;
};

//! Output device placement for provider-managed device binding
enum class OnnxOutputDevice {
    Cpu,        //!< force CPU output memory
    Provider,   //!< use the active non-CPU provider's device memory
    Explicit,   //!< a named provider/device (see device_name/device_id)
};

//! Parsed OnnxSessionConfig.device_binding policy
struct OnnxDeviceBindingPolicy {
    bool enabled = false;
    OnnxOutputDevice default_output_device = OnnxOutputDevice::Provider;
    std::string device_name;        //!< normalized provider name when default_output_device == Explicit
    int64_t device_id = -1;         //!< explicit device id, or -1 for provider default
    bool allow_host_fallback = false;
    bool materialize_outputs = false;
    bool require_zero_copy_inputs = false;
    bool require_zero_copy_outputs = false;
};

//! Describes the source an ONNX Runtime session is created from
/** When content identity capture is enabled, \a data points at the captured model bytes even for
    models given by path, so the session loads exactly the bytes bound by the identity; \a
    description always describes the caller's original source for diagnostics.
*/
struct OnnxSessionSource {
    //! model path; used only when \a data is nullptr
    const char* path = nullptr;
    //! model bytes; when set, the session is created from memory
    const void* data = nullptr;
    //! length of \a data in bytes
    size_t len = 0;
    //! source description used in error messages
    std::string description;
};

struct OnnxBoundOrtValue;
struct OnnxBoundOutput;
struct OnnxOutputTarget;
class QoreOnnxIoBinding;
class QoreOnnxRunOptions;

//! ONNX Model wrapper class
class QoreOnnxModel : public AbstractPrivateData {
public:
    //! Constructor — loads the ONNX model from the given file path
    DLLLOCAL QoreOnnxModel(const char* model_path, ExceptionSink* xsink);

    //! Constructor — loads the ONNX model with session configuration
    DLLLOCAL QoreOnnxModel(const char* model_path, const QoreHashNode* config, ExceptionSink* xsink);

    //! Constructor — loads the ONNX model from an in-memory byte buffer
    /** @param model_data pointer to the raw ONNX model bytes
        @param model_data_len length of the buffer in bytes
        @param xsink exception sink

        The buffer is copied into ONNX Runtime, so the caller may free it
        immediately after construction.
    */
    DLLLOCAL QoreOnnxModel(const void* model_data, size_t model_data_len, ExceptionSink* xsink);

    //! Constructor — loads the ONNX model from memory with session configuration
    DLLLOCAL QoreOnnxModel(const void* model_data, size_t model_data_len,
        const QoreHashNode* config, ExceptionSink* xsink);

    //! Returns the active execution provider name
    DLLLOCAL const std::string& getActiveProvider() const { return active_provider; }

    //! Returns the providers available in the linked ONNX Runtime build
    DLLLOCAL QoreListNode* getProviders(ExceptionSink* xsink) const;

    //! Returns known execution-provider option metadata
    DLLLOCAL QoreHashNode* getProviderOptions(ExceptionSink* xsink) const;

    //! Returns explicitly requested providers in normalized form
    DLLLOCAL QoreListNode* getRequestedProviders(ExceptionSink* xsink) const;

    //! Returns structured provider diagnostics
    DLLLOCAL QoreListNode* getProviderDiagnostics(ExceptionSink* xsink) const;

    //! Returns the effective provider report for this session
    DLLLOCAL QoreHashNode* getEffectiveProviderReport(ExceptionSink* xsink) const;

    //! Run inference with named input tensors
    /** @param inputs hash where keys are tensor names, values are data (scalars, lists, or nested lists)
        @param xsink exception sink
        @return hash of output tensors (keys = output names, values = data)
    */
    DLLLOCAL QoreHashNode* run(const QoreHashNode* inputs, ExceptionSink* xsink);

    //! Run inference with named input tensors and selected outputs
    DLLLOCAL QoreHashNode* run(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink);

    //! Run inference and return outputs as ML::Tensor objects
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode* inputs, ExceptionSink* xsink);

    //! Run inference and return selected outputs as ML::Tensor objects
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink);

    //! Creates a reusable ONNX Runtime I/O binding for this model
    DLLLOCAL QoreObject* createBinding(QoreProgram* pgm, ExceptionSink* xsink);

    //! Runs a reusable ONNX Runtime I/O binding
    DLLLOCAL QoreHashNode* runBound(const QoreObject* binding_obj, const QoreObject* options_obj,
        bool return_tensors, ExceptionSink* xsink);

    //! Ends ONNX Runtime profiling and returns the generated profile path
    DLLLOCAL QoreStringNode* endProfiling(ExceptionSink* xsink);

    //! Aggregate device-binding transfer counters (for pool-level reporting)
    struct DeviceBindingCounters {
        uint64_t zero_copy_inputs = 0;
        uint64_t host_fallback_inputs = 0;
        uint64_t device_outputs = 0;
        uint64_t host_outputs = 0;
        uint64_t output_materializations = 0;
        uint64_t host_to_device_transfers = 0;
        uint64_t device_to_host_transfers = 0;
        uint64_t provider_host_resolutions = 0;
    };

    //! Adds this session's device-binding transfer counters into an accumulator
    DLLLOCAL void accumulateDeviceBindingCounters(DeviceBindingCounters& acc) const;

    //! Returns Qore-side inference counters and latency stats
    DLLLOCAL QoreHashNode* getInferenceStats(ExceptionSink* xsink) const;

    //! Resets Qore-side inference counters and latency stats
    DLLLOCAL void resetInferenceStats();

    //! Saves an optimized ONNX or ORT artifact from the original model source
    DLLLOCAL QoreHashNode* saveOptimized(const char* output_path, const QoreHashNode* config,
        bool ort_format, ExceptionSink* xsink) const;

    //! Run batch inference
    /** @param batch list of input hashes
        @param xsink exception sink
        @return list of output hashes
    */
    DLLLOCAL QoreListNode* runBatch(const QoreListNode* batch, ExceptionSink* xsink);

    //! Run batch inference with selected outputs
    DLLLOCAL QoreListNode* runBatch(const QoreListNode* batch, const QoreListNode* output_names,
        ExceptionSink* xsink);

    //! Get model info
    DLLLOCAL QoreHashNode* getModelInfo(ExceptionSink* xsink) const;

    //! Returns the content identity captured when this session was created
    /** The identity is never recomputed from the model source after construction, so it always
        describes the content loaded into this session.
    */
    DLLLOCAL QoreHashNode* getContentIdentity(ExceptionSink* xsink) const;

    //! Returns the manifest digest of a complete content identity, or an empty string
    DLLLOCAL const std::string& getContentIdentityDigest() const {
        return content_identity.getDigest();
    }

    //! Returns the content identity capture mode requested for this session
    DLLLOCAL OnnxContentIdentityMode getContentIdentityMode() const {
        return content_identity_mode;
    }

    //! Get input tensor info
    DLLLOCAL QoreListNode* getInputInfo(ExceptionSink* xsink) const;

    //! Get output tensor info
    DLLLOCAL QoreListNode* getOutputInfo(ExceptionSink* xsink) const;

    //! Whether the model is loaded
    DLLLOCAL bool isLoaded() const { return session != nullptr; }

private:
    friend class QoreOnnxIoBinding;

    //! the ONNX Runtime environment shared by all models, which is never deleted
    Ort::Env* env = nullptr;
    std::unique_ptr<Ort::Session> session;
    Ort::AllocatorWithDefaultOptions allocator;

    std::vector<TensorMeta> input_meta;
    std::vector<TensorMeta> output_meta;

    std::vector<std::string> available_providers;
    std::vector<std::string> requested_providers;
    std::vector<std::string> required_providers;
    std::vector<OnnxProviderDiagnostic> provider_diagnostics;

    std::string source_model_path;
    std::vector<char> source_model_data;
    std::string source_load_model_format;

    //! content identity capture mode requested by the session configuration
    OnnxContentIdentityMode content_identity_mode = OnnxContentIdentityMode::Disabled;
    //! content identity captured while this session was created
    /** Written only during construction and immutable afterwards, so concurrent readers need no
        locking and the reported identity can never drift from what the session loaded.

        When content identity capture is enabled, the captured external tensor data is handed to
        ONNX Runtime and must outlive \a session.
    */
    OnnxContentIdentity content_identity;

    std::string active_provider;
    bool auto_provider_selected = false;
    bool explicit_provider_config = false;
    bool allow_cpu_fallback = true;
    bool fail_on_provider_fallback = false;
    bool cpu_fallback_used = false;
    OnnxDeviceBindingPolicy device_binding;
    bool profiling_enabled = false;
    std::string profiling_file_prefix;
    std::string last_profile_file;

    mutable std::mutex stats_mutex;
    uint64_t inference_run_count = 0;
    uint64_t inference_batch_items = 0;
    double total_inference_ms = 0.0;
    double last_inference_ms = 0.0;
    double max_inference_ms = 0.0;

    //! Device-binding transfer counters (atomic; updated during input/output binding)
    /** These make host/device placement and materialization observable so mixed
        CPU/GPU pipelines can report truthful transfer diagnostics.
    */
    std::atomic<uint64_t> db_zero_copy_inputs{0};          //!< device inputs bound directly (no copy)
    std::atomic<uint64_t> db_host_fallback_inputs{0};      //!< device inputs materialized to host before binding
    std::atomic<uint64_t> db_device_outputs{0};            //!< provider outputs returned device-backed
    std::atomic<uint64_t> db_host_outputs{0};              //!< tensor outputs returned as host memory
    std::atomic<uint64_t> db_output_materializations{0};   //!< device outputs forced to host (materialize_outputs)
    std::atomic<uint64_t> db_host_to_device_transfers{0};  //!< host->device copies performed
    std::atomic<uint64_t> db_device_to_host_transfers{0};  //!< device->host copies performed
    std::atomic<uint64_t> db_provider_host_resolutions{0}; //!< EP-acceleration providers (CoreML/OpenVINO/DML/WebGPU)
                                                           //!< whose outputs returned to host truthfully (no
                                                           //!< raw device memory, no fabricated transfer)

    //! Initialize the Ort::Env and populate session options from the config hash
    /** Shared between the path-based and memory-based configured constructors.
        @return true if env and options were populated; false if an exception was raised
    */
    DLLLOCAL bool initEnvAndOptions(Ort::SessionOptions& session_options,
        const QoreHashNode* config, ExceptionSink* xsink);

    //! Configure session options from a config hash
    DLLLOCAL void configureSession(Ort::SessionOptions& opts, const QoreHashNode* config,
        ExceptionSink* xsink);

    //! Configure non-provider session options from a config hash
    DLLLOCAL void configureBaseSessionOptions(Ort::SessionOptions& opts,
        const QoreHashNode* config, ExceptionSink* xsink);

    //! Configure provider behavior from a config hash
    DLLLOCAL void configureProviderPolicy(const QoreHashNode* config, ExceptionSink* xsink);

    //! Parse and validate the device_binding policy from a config hash
    DLLLOCAL void configureDeviceBinding(const QoreHashNode* config, ExceptionSink* xsink);

    //! Resolves the target device for a provider-managed output binding.
    /** @param device optional explicit {kind, device_id} hash; NOTHING uses the
            device_binding policy / active provider
        @param out filled with the resolved device when the result is true
        @param provider_host set to true when the result is false because the active provider is an
            EP-acceleration provider that manages its own memory (the output resolves to host), else false
        @return true if outputs should be bound to device memory (see \a out);
            false for CPU memory (either policy-selected or host fallback)

        @note no counter is changed here: the resolution is also made to check a device before any output is
            bound, so the caller counts the provider host resolutions of the outputs that it leaves bound
    */
    DLLLOCAL bool resolveOutputDeviceInfo(const QoreHashNode* device,
        QoreBufferDeviceInfo& out, bool& provider_host, ExceptionSink* xsink) const;

    //! Returns true if a device-resident input buffer can be bound directly to
    //! the active execution provider (matching device family).
    DLLLOCAL bool inputDeviceMatchesProvider(const QoreBufferDeviceInfo& dinfo) const;

    //! Creates the session, falling back to CPU if an auto-selected provider fails
    DLLLOCAL void createSession(const OnnxSessionSource& src, Ort::SessionOptions& opts,
        const QoreHashNode* config, ExceptionSink* xsink);

    //! Creates the ONNX Runtime session from the given source
    DLLLOCAL void makeSession(const OnnxSessionSource& src, Ort::SessionOptions& opts);

    //! Captures the content identity of the model when capture is enabled
    /** @param model_path the model path, or nullptr for in-memory models
        @param model_data the model bytes for in-memory models
        @param model_data_len the length of \a model_data
        @param xsink exception sink

        @return false if an exception was raised
    */
    DLLLOCAL bool captureContentIdentity(const char* model_path, const void* model_data,
        size_t model_data_len, ExceptionSink* xsink);

    //! Builds the session source, preferring authoritative captured model bytes
    DLLLOCAL OnnxSessionSource makeSessionSource(const char* model_path, const void* model_data,
        size_t model_data_len) const;

    //! Supplies captured external tensor data to ONNX Runtime as in-memory initializer files
    /** The supplied buffers take precedence over the declared external data files, so the loaded
        session consumes exactly the bytes bound by the content identity.
    */
    DLLLOCAL void applyCapturedExternalInitializers(Ort::SessionOptions& opts);

    //! Auto-detect and append the best available GPU execution provider
    DLLLOCAL void autoDetectProvider(Ort::SessionOptions& opts);

    //! Returns true if a provider is in the ONNX Runtime available provider list
    DLLLOCAL bool isProviderAvailable(const std::string& name) const;

    //! Normalize a user provider alias to an ONNX Runtime provider name
    DLLLOCAL static std::string normalizeProviderName(const std::string& name);

    //! Returns a readable provider list for diagnostics
    DLLLOCAL std::string availableProvidersString() const;

    //! Records or updates provider diagnostics
    DLLLOCAL OnnxProviderDiagnostic& providerDiagnostic(const std::string& name);

    //! Marks the provider as appended and active
    DLLLOCAL void markProviderAppended(const std::string& name, bool auto_selected);

    //! Records a provider error
    DLLLOCAL void markProviderError(const std::string& name, const std::string& error);

    //! Validates required provider policy after provider configuration
    DLLLOCAL void validateRequiredProviders(ExceptionSink* xsink) const;

    //! Append an execution provider to session options
    DLLLOCAL void appendProvider(Ort::SessionOptions& opts, const std::string& name,
        const std::unordered_map<std::string, std::string>& provider_opts,
        ExceptionSink* xsink);

    //! Load model metadata (input/output names, types, shapes)
    DLLLOCAL void loadMetadata(ExceptionSink* xsink);

    //! Convert ONNX element type to string
    DLLLOCAL static const char* elementTypeToString(ONNXTensorElementDataType type);

    //! Convert an Ort::Value output tensor to Qore data
    DLLLOCAL QoreValue convertOutputTensor(Ort::Value& tensor, ExceptionSink* xsink);

    //! Convert an Ort::Value output tensor to an ML::Tensor object
    /** @param name the name of the output
        @param tensor the output
        @param copy_memory true if the result must not use the memory of the output, which belongs to an input or to
        a Tensor that restricted code bound: a host output is copied, a device output, which is an input, is refused
        @param bound_tensor the Tensor that the memory of the output belongs to if it was bound by the caller; the
        result holds a reference to it; otherwise nullptr
        @param xsink exception sink
    */
    DLLLOCAL QoreValue convertOutputTensorToTensor(const char* name, Ort::Value&& tensor, bool copy_memory,
        QoreTensor* bound_tensor, ExceptionSink* xsink);

    //! Shared inference implementation
    DLLLOCAL QoreHashNode* runImpl(const QoreHashNode* inputs, bool return_tensors,
        const QoreListNode* output_names, ExceptionSink* xsink);

    //! Resolves output metadata requested by the caller
    DLLLOCAL std::vector<const TensorMeta*> selectOutputMeta(const QoreListNode* output_names,
        ExceptionSink* xsink) const;

    //! Finds an input tensor by name
    DLLLOCAL const TensorMeta* findInputMeta(const char* name) const;

    //! Finds an output tensor by name
    DLLLOCAL const TensorMeta* findOutputMeta(const char* name) const;

    //! Creates an Ort::Value and backing lifetime holders for an input value
    DLLLOCAL std::unique_ptr<OnnxBoundOrtValue> prepareInputValue(const TensorMeta& meta,
        QoreValue value, ExceptionSink* xsink);

    //! Creates an Ort::Value and backing lifetime holders for a preallocated output tensor
    DLLLOCAL std::unique_ptr<OnnxBoundOrtValue> prepareOutputTensorValue(const TensorMeta& meta,
        const QoreObject* tensor_obj, ExceptionSink* xsink);

    //! Gets the outputs of a binding after a run
    /** @param binding the binding that was run
        @param inputs the values bound as inputs
        @param targets what the outputs are bound to
        @param result the outputs of the run
        @param xsink exception sink

        ONNX Runtime does not write an output that is an input of the model into the Tensor bound to it: the values
        are copied to that Tensor here.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int getBoundOutputs(Ort::IoBinding& binding,
        const std::vector<std::unique_ptr<OnnxBoundOrtValue>>& inputs,
        const std::vector<std::unique_ptr<OnnxOutputTarget>>& targets, std::vector<OnnxBoundOutput>& result,
        ExceptionSink* xsink);

    //! Checks the shape of an output with a bound Tensor, and copies its values there if they are not there yet
    /** ONNX Runtime leaves the values of an output that is an input of the model in the memory of the input.  The value
        of \a output is one over the memory of the bound Tensor after the call.

        @return 0 for OK, -1 if an exception was raised
    */
    DLLLOCAL int fillBoundTensor(OnnxBoundOutput& output, OnnxBoundOrtValue& tensor,
        ExceptionSink* xsink);

    //! Converts bound outputs to a Qore hash
    DLLLOCAL QoreHashNode* convertBoundOutputs(std::vector<OnnxBoundOutput>& outputs, bool return_tensors,
        ExceptionSink* xsink);
    DLLLOCAL void recordInference(double elapsed_ms, uint64_t batch_items);

    //! Build a QoreHashNode with OnnxTensorInfo from a TensorMeta
    DLLLOCAL QoreHashNode* tensorMetaToHash(const TensorMeta& meta, ExceptionSink* xsink) const;

    //! Flatten a nested Qore list into a flat vector of floats
    DLLLOCAL void flattenToFloats(const QoreValue& val, std::vector<float>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of doubles
    DLLLOCAL void flattenToDoubles(const QoreValue& val, std::vector<double>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of float16 values
    DLLLOCAL void flattenToFloat16(const QoreValue& val, std::vector<Ort::Float16_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of bfloat16 values
    DLLLOCAL void flattenToBFloat16(const QoreValue& val, std::vector<Ort::BFloat16_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of int32_t
    DLLLOCAL void flattenToInt32(const QoreValue& val, std::vector<int32_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of int16_t
    DLLLOCAL void flattenToInt16(const QoreValue& val, std::vector<int16_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of int8_t
    DLLLOCAL void flattenToInt8(const QoreValue& val, std::vector<int8_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of uint32_t
    DLLLOCAL void flattenToUInt32(const QoreValue& val, std::vector<uint32_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of uint16_t
    DLLLOCAL void flattenToUInt16(const QoreValue& val, std::vector<uint16_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of uint8_t
    DLLLOCAL void flattenToUInt8(const QoreValue& val, std::vector<uint8_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of int64_t
    DLLLOCAL void flattenToInt64(const QoreValue& val, std::vector<int64_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of uint64_t
    DLLLOCAL void flattenToUInt64(const QoreValue& val, std::vector<uint64_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of bool bytes
    DLLLOCAL void flattenToBools(const QoreValue& val, std::vector<uint8_t>& out,
        ExceptionSink* xsink);

    //! Flatten a nested Qore list into a flat vector of strings
    DLLLOCAL void flattenToStrings(const QoreValue& val, std::vector<std::string>& out,
        ExceptionSink* xsink);

    //! Infer shape from Qore data (for dynamic shapes)
    DLLLOCAL std::vector<int64_t> inferShape(const QoreValue& val, const TensorMeta& meta,
        ExceptionSink* xsink);
};

//! ONNX Runtime per-run options wrapper
class QoreOnnxRunOptions : public AbstractPrivateData {
public:
    DLLLOCAL QoreOnnxRunOptions(const QoreHashNode* options, ExceptionSink* xsink);

    DLLLOCAL void setTerminate(ExceptionSink* xsink);
    DLLLOCAL void unsetTerminate(ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getInfo(ExceptionSink* xsink) const;

private:
    friend class QoreOnnxModel;
    friend class QoreOnnxIoBinding;

    Ort::RunOptions options;
    std::string run_tag;
    int log_severity_level = -1;
    int log_verbosity_level = -1;
    bool terminated = false;
    std::unordered_map<std::string, std::string> config_entries;
};

//! ONNX Runtime reusable I/O binding wrapper
class QoreOnnxIoBinding : public AbstractPrivateData {
public:
    DLLLOCAL QoreOnnxIoBinding(QoreOnnxModel* model, ExceptionSink* xsink);
    DLLLOCAL virtual ~QoreOnnxIoBinding();

    DLLLOCAL void bindInput(const char* name, QoreValue value, ExceptionSink* xsink);
    DLLLOCAL void bindInputs(const QoreHashNode* inputs, ExceptionSink* xsink);
    DLLLOCAL void bindOutput(const char* name, ExceptionSink* xsink);
    DLLLOCAL void bindOutputs(ExceptionSink* xsink);
    DLLLOCAL void bindOutputDevice(const char* name, const QoreHashNode* device, ExceptionSink* xsink);
    DLLLOCAL void bindOutputsDevice(const QoreHashNode* device, ExceptionSink* xsink);
    DLLLOCAL void bindOutputTensor(const char* name, const QoreObject* tensor_obj,
        ExceptionSink* xsink);
    DLLLOCAL void clearInputs();
    DLLLOCAL void clearOutputs();
    DLLLOCAL QoreHashNode* run(const QoreObject* options_obj, bool return_tensors,
        ExceptionSink* xsink);
    DLLLOCAL QoreListNode* getBoundInputNames(ExceptionSink* xsink) const;
    DLLLOCAL QoreListNode* getBoundOutputNames(ExceptionSink* xsink) const;

private:
    mutable std::mutex mutex;
    QoreOnnxModel* model = nullptr;
    std::unique_ptr<Ort::IoBinding> binding;
    std::vector<std::unique_ptr<OnnxBoundOrtValue>> bound_inputs;
    std::vector<std::string> bound_input_names;
    //! What each output is bound to, in the order in which the outputs were bound first
    std::vector<std::unique_ptr<OnnxOutputTarget>> output_targets;

    DLLLOCAL void bindInputUnlocked(const char* name, QoreValue value, ExceptionSink* xsink);
    DLLLOCAL void bindOutputUnlocked(const char* name, ExceptionSink* xsink);
    //! Binds an output to \a target, which replaces an earlier target of the output
    /** @param target the new target of the output
        @param dev the device for the text of an exception, or nullptr
        @param xsink exception sink

        @return 0 for OK, -1 if an exception was raised; then the earlier target is kept
    */
    DLLLOCAL int bindTarget(std::unique_ptr<OnnxOutputTarget> target, const QoreBufferDeviceInfo* dev,
        ExceptionSink* xsink);
    //! Binds one output to the device that the policy or \a device selects; counts nothing
    /** @return true if the output was bound to host because the active provider is an EP-acceleration provider
            (a provider host resolution for the caller to count once the output stays bound), else false
    */
    DLLLOCAL bool bindOutputDeviceUnlocked(const char* name, const QoreHashNode* device,
        ExceptionSink* xsink);
    DLLLOCAL void bindOutputTensorUnlocked(const char* name, const QoreObject* tensor_obj,
        ExceptionSink* xsink);
    DLLLOCAL void clearInputsUnlocked();
    DLLLOCAL void clearOutputsUnlocked();
    DLLLOCAL QoreOnnxRunOptions* getRunOptions(const QoreObject* options_obj,
        ExceptionSink* xsink) const;
};

class QoreOnnxSessionLease;

//! Bounded pool of immutable ONNX Runtime sessions
class QoreOnnxSessionPool : public AbstractPrivateData {
    friend class QoreOnnxSessionLease;

public:
    DLLLOCAL QoreOnnxSessionPool(const char* model_path, const QoreHashNode* session_config,
        const QoreHashNode* pool_options, ExceptionSink* xsink);
    DLLLOCAL QoreOnnxSessionPool(const void* model_data, size_t model_data_len,
        const QoreHashNode* session_config, const QoreHashNode* pool_options,
        ExceptionSink* xsink);
    DLLLOCAL virtual ~QoreOnnxSessionPool();

    DLLLOCAL QoreHashNode* run(const QoreHashNode* inputs, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* run(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode* inputs, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink);
    DLLLOCAL QoreListNode* runBatch(const QoreListNode* batch, ExceptionSink* xsink);
    DLLLOCAL QoreListNode* runBatch(const QoreListNode* batch, const QoreListNode* output_names,
        ExceptionSink* xsink);
    DLLLOCAL QoreObject* runAsync(const QoreHashNode* inputs, QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreObject* runAsync(const QoreHashNode* inputs, const QoreListNode* output_names,
        QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreObject* runTensorsAsync(const QoreHashNode* inputs, QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreObject* runTensorsAsync(const QoreHashNode* inputs, const QoreListNode* output_names,
        QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreObject* runBatchAsync(const QoreListNode* batch, QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreObject* runBatchAsync(const QoreListNode* batch, const QoreListNode* output_names,
        QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreHashNode* getPoolStats(ExceptionSink* xsink) const;
    DLLLOCAL void resetPoolStats();
    DLLLOCAL QoreHashNode* getModelInfo(ExceptionSink* xsink);
    DLLLOCAL QoreListNode* getInputInfo(ExceptionSink* xsink);
    DLLLOCAL QoreListNode* getOutputInfo(ExceptionSink* xsink);

    //! Acquires a session under the rules of run() and returns an OnnxSessionLease object holding it
    /** @return the OnnxSessionLease object, or nullptr if an exception was raised (backpressure, timeout,
        cancellation, or a pool without sessions)
    */
    DLLLOCAL QoreObject* acquireSession(QoreProgram* pgm, ExceptionSink* xsink);

    //! Returns the content identity shared by every session in the pool
    /** Each pooled session loads the model independently, so the pool can only report an identity
        when all of its sessions loaded identical content.
    */
    DLLLOCAL QoreHashNode* getContentIdentity(ExceptionSink* xsink) const;

private:
    //! Verifies that every pooled session loaded identical content
    /** @return false if an exception was raised
    */
    DLLLOCAL bool validateContentIdentity(ExceptionSink* xsink);

    //! set when pooled sessions did not all load identical content
    bool content_identity_divergent = false;

    struct Lease {
        DLLLOCAL Lease(QoreOnnxSessionPool& pool, size_t index) : pool(pool), index(index) {}
        DLLLOCAL ~Lease();

        QoreOnnxSessionPool& pool;
        size_t index;
    };

    std::vector<std::unique_ptr<QoreOnnxModel>> sessions;
    std::vector<bool> in_use;

    mutable std::mutex mutex;
    std::condition_variable cv;

    int64_t max_sessions = 1;
    int64_t max_concurrent_runs = 1;
    int64_t queue_depth = 64;
    int64_t timeout_ms = 0;
    int64_t dynamic_batch_size = 0;
    int64_t dynamic_batch_wait_ms = 0;

    uint64_t total_runs = 0;
    uint64_t total_batches = 0;
    uint64_t total_batch_items = 0;
    uint64_t total_waits = 0;
    uint64_t total_timeouts = 0;
    uint64_t total_rejections = 0;
    uint64_t active_runs = 0;
    uint64_t max_active_runs_observed = 0;
    uint64_t waiting_callers = 0;
    uint64_t max_waiting_callers_observed = 0;

    enum class AsyncOp {
        Run,
        RunTensors,
        RunBatch,
    };

    struct AsyncRequest {
        DLLLOCAL AsyncRequest(const QoreHashNode* inputs, const QoreListNode* output_names,
            QorePromise* promise);
        DLLLOCAL ~AsyncRequest();

        QoreValue payload;
        QoreValue output_names;
        std::string output_signature;
        QorePromise* promise;
        //! the sandbox of the submitting code, which governs the batch that runs the request
        /** the leader thread runs the requests of every submitter, so it does not inherit a sandbox itself; requests
            are only batched with requests captured under the same sandbox
        */
        QoreSandboxCapture sandbox;
    };

    struct SingleAsyncParams {
        DLLLOCAL SingleAsyncParams(QoreOnnxSessionPool* pool, QoreValue payload,
            QoreValue output_names, QorePromise* promise, AsyncOp op);
        DLLLOCAL ~SingleAsyncParams();

        QoreOnnxSessionPool* pool;
        QoreValue payload;
        QoreValue output_names;
        QorePromise* promise;
        AsyncOp op;
    };

    mutable std::mutex async_mutex;
    std::condition_variable async_cv;
    std::deque<std::unique_ptr<AsyncRequest>> async_requests;

    std::atomic<uint64_t> async_submitted{0};
    //! the TID of the leader thread batching dynamic async requests, or 0 if none is running
    /** Set when a leader is started and cleared when it exits, both with async_mutex held; read without it
    */
    std::atomic<int> async_leader_tid{0};
    std::atomic<uint64_t> async_completed{0};
    std::atomic<uint64_t> async_errors{0};
    std::atomic<uint64_t> async_batches{0};
    std::atomic<uint64_t> async_batch_items{0};

    DLLLOCAL void parsePoolOptions(const QoreHashNode* pool_options, ExceptionSink* xsink);
    DLLLOCAL std::unique_ptr<Lease> acquire(ExceptionSink* xsink);
    DLLLOCAL void release(size_t index);
    //! the most milliseconds of a wait option
    /** A wait is a deadline of the steady clock, an int64 count of nanoseconds: a quarter of the milliseconds that the
        count holds leaves room for the time of the clock and for the conversions of a timed wait (about 73 years).
    */
    static constexpr int64_t MaxPoolWaitMs = std::numeric_limits<int64_t>::max() / 1000000 / 4;

    DLLLOCAL int64_t getPositiveOption(const QoreHashNode* options, const char* name,
        int64_t current, bool allow_zero, ExceptionSink* xsink,
        int64_t max_value = std::numeric_limits<int64_t>::max());
    DLLLOCAL void validateReady(ExceptionSink* xsink) const;
    DLLLOCAL size_t findAvailableUnlocked() const;
    DLLLOCAL void recordRun(size_t batch_items);
    DLLLOCAL QoreObject* submitSingleAsync(QoreValue payload, QoreValue output_names, AsyncOp op,
        const QoreTypeInfo* future_type, QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL QoreObject* submitDynamicRunAsync(const QoreHashNode* inputs,
        const QoreListNode* output_names, QoreProgram* pgm, ExceptionSink* xsink);
    DLLLOCAL void processDynamicRunQueue(ExceptionSink* xsink);
    //! Returns true if the exception reports that the leader thread was cancelled
    DLLLOCAL static bool isThreadCancel(ExceptionSink& err);
    //! Returns true if the exception reports an interrupt of the sandbox that the current batch runs under
    DLLLOCAL static bool isInterruptOnly(ExceptionSink& err);
    //! Clears async_leader_tid if it is the TID of the calling leader thread; must be called with async_mutex held
    DLLLOCAL void clearAsyncLeaderUnlocked();
    DLLLOCAL void resolveAsyncRequest(QorePromise* promise, QoreValue value);
    DLLLOCAL void rejectAsyncBatch(std::vector<std::unique_ptr<AsyncRequest>>& batch, ExceptionSink& err);
    //! Moves the requests still queued for dynamic batching to the end of the given list
    /** Called by a leader thread that exits early (when it is cancelled): no leader runs the requests left in the
        queue, and a new leader is only started for a request submitted to an empty queue, so they are rejected with
        the leader's batch; otherwise their Futures would never be settled and their inputs would stay referenced
        until the pool is destroyed.  Also clears async_leader_tid for the calling leader.
    */
    DLLLOCAL void takeQueuedAsyncRequests(std::vector<std::unique_ptr<AsyncRequest>>& requests);

    DLLLOCAL static void singleAsyncThread(ExceptionSink* xsink, void* arg);
    DLLLOCAL static void dynamicRunAsyncThread(ExceptionSink* xsink, void* arg);
};

//! A session of an OnnxSessionPool held by the caller until it is released
/** The session counts against the pool's capacity while it is held.  The lease references the pool, so the pool
    remains valid while the lease exists.  release() can be called from any thread and any number of times; only
    the first call returns the session to the pool, and the final dereference releases it if it is still held.
*/
class QoreOnnxSessionLease : public AbstractPrivateData {
public:
    //! Takes over a session acquired from the pool and references the pool
    DLLLOCAL QoreOnnxSessionLease(QoreOnnxSessionPool* pool, std::unique_ptr<QoreOnnxSessionPool::Lease> lease)
            : pool(pool), lease(std::move(lease)) {
        pool->ref();
    }

    //! Returns the session to the pool if it is still held
    DLLLOCAL void release() {
        std::unique_ptr<QoreOnnxSessionPool::Lease> held;
        {
            std::lock_guard<std::mutex> lock(mutex);
            held = std::move(lease);
        }
        // the session is returned to the pool outside the lock, when the lease is destroyed here
    }

    //! Returns true if the session is still held
    DLLLOCAL bool isHeld() const {
        std::lock_guard<std::mutex> lock(mutex);
        return static_cast<bool>(lease);
    }

    DLLLOCAL virtual void deref(ExceptionSink* xsink) override {
        if (ROdereference()) {
            release();
            pool->deref(xsink);
            delete this;
        }
    }

    DLLLOCAL virtual void deref() override {
        if (ROdereference()) {
            release();
            pool->deref();
            delete this;
        }
    }

private:
    //! the pool, referenced by the lease
    QoreOnnxSessionPool* pool;
    //! the held session; empty once released
    std::unique_ptr<QoreOnnxSessionPool::Lease> lease;
    //! serializes release() and isHeld()
    mutable std::mutex mutex;
};

#else // !HAVE_ONNXRUNTIME

//! Stub class — always defined so the OnnxModel Qore class compiles without ONNX Runtime.
//! Constructors throw MISSING-FEATURE-ERROR at the Qore level; these methods are never called.
class QoreOnnxModel : public AbstractPrivateData {
public:
    DLLLOCAL QoreHashNode* run(const QoreHashNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* run(const QoreHashNode*, const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode*, const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreObject* createBinding(QoreProgram*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* runBound(const QoreObject*, const QoreObject*, bool, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreStringNode* endProfiling(ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* getInferenceStats(ExceptionSink*) const { return nullptr; }
    DLLLOCAL void resetInferenceStats() {}
    DLLLOCAL QoreHashNode* saveOptimized(const char*, const QoreHashNode*, bool, ExceptionSink*) const {
        return nullptr;
    }
    DLLLOCAL QoreListNode* runBatch(const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreListNode* runBatch(const QoreListNode*, const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* getModelInfo(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreHashNode* getContentIdentity(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreListNode* getInputInfo(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreListNode* getOutputInfo(ExceptionSink*) const { return nullptr; }
    DLLLOCAL bool isLoaded() const { return false; }
    DLLLOCAL const std::string& getActiveProvider() const {
        static const QoreNeverDestroyedLocal<std::string> empty;
        return empty.get();
    }
    DLLLOCAL QoreListNode* getProviders(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreHashNode* getProviderOptions(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreListNode* getRequestedProviders(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreListNode* getProviderDiagnostics(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreHashNode* getEffectiveProviderReport(ExceptionSink*) const { return nullptr; }
};

class QoreOnnxRunOptions : public AbstractPrivateData {
public:
    DLLLOCAL QoreOnnxRunOptions(const QoreHashNode*, ExceptionSink*) {}
    DLLLOCAL void setTerminate(ExceptionSink*) {}
    DLLLOCAL void unsetTerminate(ExceptionSink*) {}
    DLLLOCAL QoreHashNode* getInfo(ExceptionSink*) const { return nullptr; }
};

class QoreOnnxIoBinding : public AbstractPrivateData {
public:
    DLLLOCAL void bindInput(const char*, QoreValue, ExceptionSink*) {}
    DLLLOCAL void bindInputs(const QoreHashNode*, ExceptionSink*) {}
    DLLLOCAL void bindOutput(const char*, ExceptionSink*) {}
    DLLLOCAL void bindOutputs(ExceptionSink*) {}
    DLLLOCAL void bindOutputDevice(const char*, const QoreHashNode*, ExceptionSink*) {}
    DLLLOCAL void bindOutputsDevice(const QoreHashNode*, ExceptionSink*) {}
    DLLLOCAL void bindOutputTensor(const char*, const QoreObject*, ExceptionSink*) {}
    DLLLOCAL void clearInputs() {}
    DLLLOCAL void clearOutputs() {}
    DLLLOCAL QoreHashNode* run(const QoreObject*, bool, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreListNode* getBoundInputNames(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreListNode* getBoundOutputNames(ExceptionSink*) const { return nullptr; }
};

class QoreOnnxSessionPool : public AbstractPrivateData {
public:
    DLLLOCAL QoreHashNode* run(const QoreHashNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* run(const QoreHashNode*, const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* runTensors(const QoreHashNode*, const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreListNode* runBatch(const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreListNode* runBatch(const QoreListNode*, const QoreListNode*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreObject* runAsync(const QoreHashNode*, QoreProgram*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreObject* runAsync(const QoreHashNode*, const QoreListNode*, QoreProgram*, ExceptionSink*) {
        return nullptr;
    }
    DLLLOCAL QoreObject* runTensorsAsync(const QoreHashNode*, QoreProgram*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreObject* runTensorsAsync(const QoreHashNode*, const QoreListNode*, QoreProgram*, ExceptionSink*) {
        return nullptr;
    }
    DLLLOCAL QoreObject* runBatchAsync(const QoreListNode*, QoreProgram*, ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreObject* runBatchAsync(const QoreListNode*, const QoreListNode*, QoreProgram*, ExceptionSink*) {
        return nullptr;
    }
    DLLLOCAL QoreHashNode* getPoolStats(ExceptionSink*) const { return nullptr; }
    DLLLOCAL void resetPoolStats() {}
    DLLLOCAL QoreHashNode* getModelInfo(ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreHashNode* getContentIdentity(ExceptionSink*) const { return nullptr; }
    DLLLOCAL QoreListNode* getInputInfo(ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreListNode* getOutputInfo(ExceptionSink*) { return nullptr; }
    DLLLOCAL QoreObject* acquireSession(QoreProgram*, ExceptionSink*) { return nullptr; }
};

class QoreOnnxSessionLease : public AbstractPrivateData {
public:
    DLLLOCAL void release() {}
    DLLLOCAL bool isHeld() const { return false; }
};

#endif // HAVE_ONNXRUNTIME

#ifdef HAVE_ONNXRUNTIME
//! registers the fork handlers of the ONNX support's process-wide locks; returns -1 if an exception was raised
DLLLOCAL int qore_ml_onnx_register_fork_handlers(ExceptionSink* xsink);

//! removes the fork handlers of the ONNX support's process-wide locks
DLLLOCAL void qore_ml_onnx_unregister_fork_handlers();

//! Records that an automatically selected execution provider failed, so that later models do not select it
/** The record is process-wide: no later model of any code selects the provider automatically.  Only trusted code
    makes it: a model of code that a sandbox governs (also trusted code in a capability that a sandboxed caller
    called, see QoreSandboxManagerHelper::All) that fails on a provider, or whose provider cannot be appended, falls
    back to CPU itself, but does not change the provider choice of the models of other code (qore#7672).

    @param provider the name of the execution provider

    @return true if the failure was recorded, false if the calling code is sandboxed
*/
DLLLOCAL bool qore_ml_onnx_record_auto_provider_failure(const std::string& provider);

//! Returns true if a failure of the given automatically selected provider that trusted code recorded is recent
/** A recorded failure keeps the provider from being selected automatically for a delay that doubles with each
    failed retry, from qore_ml_onnx_auto_provider_retry_min to qore_ml_onnx_auto_provider_retry_max; then it is
    tried again, so a temporary failure does not disable it for the life of the process (qore#7688)
*/
DLLLOCAL bool qore_ml_onnx_auto_provider_disabled(const std::string& provider);

//! Records that an automatically selected provider created a session: its recorded failures are forgotten
/** Only trusted code writes the record, as for qore_ml_onnx_record_auto_provider_failure()

    @return true if a recorded failure was removed
*/
DLLLOCAL bool qore_ml_onnx_record_auto_provider_success(const std::string& provider);

//! The delay after the first recorded failure of an automatically selected provider
constexpr std::chrono::milliseconds qore_ml_onnx_auto_provider_retry_min{60 * 1000};
//! The longest delay after consecutive recorded failures of an automatically selected provider
constexpr std::chrono::milliseconds qore_ml_onnx_auto_provider_retry_max{60 * 60 * 1000};

//! Returns the delay after the given number of consecutive failures (each one a failure of a retry after the delay)
DLLLOCAL std::chrono::milliseconds qore_ml_onnx_auto_provider_failure_delay(unsigned failures);

#ifdef DEBUG
//! Debug builds: forgets the recorded provider failures (for tests)
DLLLOCAL void qore_ml_onnx_clear_auto_provider_failures();

//! Debug builds: makes the delays of the recorded failures pass at once (for tests)
DLLLOCAL void qore_ml_onnx_expire_auto_provider_failures();

//! Debug builds: returns the record of a provider (\c failures, \c delay_ms, \c retry_in_ms), or nullptr
DLLLOCAL QoreHashNode* qore_ml_onnx_auto_provider_failure_info(const std::string& provider, ExceptionSink* xsink);
#endif
#else
//! without ONNX Runtime support, there are no process-wide locks
static inline int qore_ml_onnx_register_fork_handlers(ExceptionSink*) {
    return 0;
}

static inline void qore_ml_onnx_unregister_fork_handlers() {
}
#endif

DLLLOCAL QoreObject* qore_ml_onnx_run_options_to_object(QoreOnnxRunOptions* options,
    QoreProgram* pgm, ExceptionSink* xsink);
DLLLOCAL QoreObject* qore_ml_onnx_io_binding_to_object(QoreOnnxIoBinding* binding,
    QoreProgram* pgm, ExceptionSink* xsink);

#endif // _QORE_MODULE_ML_QC_ONNXMODEL_H
