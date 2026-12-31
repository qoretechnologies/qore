/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    OnnxModel.cpp

    Qore ml module - OnnxModel implementation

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

#ifdef HAVE_ONNXRUNTIME

#include "QC_OnnxModel.h"

#include "qore/intern/QC_FutureImpl.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include <qore/qore_thread.h>

#include <onnxruntime_session_options_config_keys.h>

#include <qore/QoreSandboxManager.h>

#ifdef HAVE_CUDART
#include <cuda_runtime_api.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <numeric>
#include <cstring>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_set>

// Hashdecl extern declarations

namespace {

QoreNeverDestroyed<std::mutex> auto_provider_mutex_storage;
std::mutex& auto_provider_mutex = auto_provider_mutex_storage.value;
//! A failure of an automatically selected provider that trusted code recorded (qore#7672, qore#7688)
struct AutoProviderFailure {
    //! the number of consecutive failures
    unsigned failures = 0;
    //! the provider is not selected automatically before this time
    std::chrono::steady_clock::time_point retry_at;
};
//! the recorded failures by provider name; a provider that works again is removed
QoreNeverDestroyed<std::unordered_map<std::string, AutoProviderFailure>> unusable_auto_providers_storage;
std::unordered_map<std::string, AutoProviderFailure>& unusable_auto_providers =
    unusable_auto_providers_storage.value;
//! the fork handler of auto_provider_mutex, a leaf lock (see QoreForkHandler.h)
QoreForkHandlerRegistration* auto_provider_fork_reg = nullptr;

//! the ONNX Runtime environment of all models, which is never deleted; see getOnnxEnv()
Ort::Env* onnx_env = nullptr;
//! creates onnx_env once
std::once_flag onnx_env_once;

//! Returns the ONNX Runtime environment shared by all models
/** ONNX Runtime has one environment per process.  Recent versions delete a released environment after
    unpublishing it, outside of their lock, so creating an environment in one thread while another releases the
    last one fails with "Only one instance of LoggingManager created"; the environment is therefore created once.

    It is never deleted, as ONNX Runtime does with its environment at shutdown: releasing it locks a static mutex
    of ONNX Runtime, which can already be destroyed when the static objects of the process are destroyed (libc++
    then terminates the process with "mutex lock failed").  The log severity of a model is set in its session
    options.

    @throw Ort::Exception the environment could not be created; it is created again by the next call
*/
Ort::Env& getOnnxEnv() {
    std::call_once(onnx_env_once, []() {
        onnx_env = new Ort::Env(ORT_LOGGING_LEVEL_WARNING, "qore-ml");
    });
    return *onnx_env;
}
using SteadyClock = std::chrono::steady_clock;

//! Returns the time until a provider whose failure was recorded is selected automatically again, or 0
std::chrono::milliseconds autoProviderRetryDelay(const std::string& provider) {
    std::lock_guard<std::mutex> lock(auto_provider_mutex);
    auto i = unusable_auto_providers.find(provider);
    if (i == unusable_auto_providers.end()) {
        return std::chrono::milliseconds(0);
    }
    auto now = std::chrono::steady_clock::now();
    if (now >= i->second.retry_at) {
        return std::chrono::milliseconds(0);
    }
    // rounded up, so that a delay that has not passed is never reported as 0
    return std::chrono::ceil<std::chrono::milliseconds>(i->second.retry_at - now);
}

bool isAutoProviderDisabled(const std::string& provider) {
    return autoProviderRetryDelay(provider).count() > 0;
}

double elapsedMilliseconds(const SteadyClock::time_point& start) {
    return std::chrono::duration<double, std::milli>(SteadyClock::now() - start).count();
}

std::string makeOutputNamesSignature(const QoreListNode* output_names) {
    if (!output_names) {
        return "all";
    }

    std::string rv = "selected:";
    for (size_t i = 0; i < output_names->size(); ++i) {
        QoreStringValueHelper name(output_names->retrieveEntry(i));
        rv += std::to_string(name->strlen());
        rv += ':';
        rv.append(name->c_str(), name->strlen());
        rv += ';';
    }
    return rv;
}

QoreBufferElementType onnxTypeToBufferElementType(ONNXTensorElementDataType type) {
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return QoreBufferElementType::Float32;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
            return QoreBufferElementType::Float64;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
            return QoreBufferElementType::Int8;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
            return QoreBufferElementType::Int16;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
            return QoreBufferElementType::Int32;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            return QoreBufferElementType::Int64;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL:
            return QoreBufferElementType::Bool;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING:
            return QoreBufferElementType::String;
        default:
            return QoreBufferElementType::Invalid;
    }
}

bool onnxTypeCanWrapExternalOutput(ONNXTensorElementDataType type) {
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            return true;
        default:
            return false;
    }
}

const void* getOnnxTensorDataPointer(const Ort::Value& tensor, ONNXTensorElementDataType type) {
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return tensor.GetTensorData<float>();
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
            return tensor.GetTensorData<double>();
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
            return tensor.GetTensorData<int8_t>();
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
            return tensor.GetTensorData<int16_t>();
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
            return tensor.GetTensorData<int32_t>();
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            return tensor.GetTensorData<int64_t>();
        default:
            return nullptr;
    }
}

// --- device <-> ONNX Runtime memory-info mapping (Phase A4) -----------------
//
// The classic Ort::MemoryInfo(name, allocator_type, device_id, mem_type) ctor and
// the GetDeviceType()/GetDeviceId()/GetAllocatorName() accessors are available in
// every supported ONNX Runtime release (1.20+), so no CreateMemoryInfo_V2 /
// HAVE_ORT_MEMORYINFO_V2 feature guard is needed here.

//! ONNX Runtime allocator/memory-info name for a Qore device kind, or nullptr if
//! ONNX Runtime has no device allocator for that kind.
const char* deviceKindToOrtMemoryName(QoreBufferDeviceKind kind) {
    switch (kind) {
        case QoreBufferDeviceKind::Cuda: return "Cuda";
        case QoreBufferDeviceKind::Rocm: return "Hip";  // ORT ROCm allocator name
        default: return nullptr;
    }
}

//! Maps a device-kind name (e.g. "cuda") to a QoreBufferDeviceKind.
QoreBufferDeviceKind deviceKindFromName(const std::string& name) {
    std::string n = name;
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return qore_tolower(c); });
    if (n == "cuda" || n == "cudaexecutionprovider") return QoreBufferDeviceKind::Cuda;
    if (n == "rocm" || n == "hip" || n == "rocmexecutionprovider") return QoreBufferDeviceKind::Rocm;
    if (n == "opencl") return QoreBufferDeviceKind::OpenCL;
    if (n == "vulkan") return QoreBufferDeviceKind::Vulkan;
    if (n == "oneapi") return QoreBufferDeviceKind::OneAPI;
    if (n == "metal") return QoreBufferDeviceKind::Metal;
    if (n == "java") return QoreBufferDeviceKind::Java;
    return QoreBufferDeviceKind::Unknown;
}

//! Returns the name that ONNX Runtime's generic call to append a provider takes for a canonical provider name
/** Before version 1.22, the call knows only these short names and refuses the canonical names, which
    GetAvailableProviders() gives, with "Unknown provider name"; later versions take both.
*/
const char* genericProviderName(const std::string& canonical) {
    static constexpr std::pair<const char*, const char*> names[] = {
        {"AzureExecutionProvider", "AZURE"},
        {"CoreMLExecutionProvider", "CoreML"},
        {"DmlExecutionProvider", "DML"},
        {"JsExecutionProvider", "JS"},
        {"OpenVINOExecutionProvider", "OpenVINO"},
        {"QNNExecutionProvider", "QNN"},
        {"SNPEExecutionProvider", "SNPE"},
        {"VitisAIExecutionProvider", "VitisAI"},
        {"WebGpuExecutionProvider", "WebGPU"},
        {"WebNNExecutionProvider", "WEBNN"},
        {"XnnpackExecutionProvider", "XNNPACK"},
    };
    for (const auto& name : names) {
        if (canonical == name.first) {
            return name.second;
        }
    }
    return canonical.c_str();
}

//! Returns true if the named ONNX Runtime provider exposes raw device memory
//! that ORT can bind outputs to (CUDA, TensorRT, ROCm).  Returns false for
//! CPU and EP-acceleration providers whose memory is opaque to user code
//! (CoreML, OpenVINO, DirectML, WebGPU).  EP-acceleration providers still
//! accelerate inference; their outputs simply come back to host memory.
bool providerHasRawDeviceMemory(const std::string& name) {
    return name == "CUDAExecutionProvider"
        || name == "TensorrtExecutionProvider"
        || name == "ROCMExecutionProvider";
}

//! Maps an ONNX Runtime memory-info device type back to a Qore device kind.
QoreBufferDeviceKind ortDeviceTypeToKind(OrtMemoryInfoDeviceType dt, const std::string& alloc_name) {
    if (dt == OrtMemoryInfoDeviceType_GPU) {
        std::string n = alloc_name;
        std::transform(n.begin(), n.end(), n.begin(),
            [](unsigned char c) { return qore_tolower(c); });
        if (n.find("hip") != std::string::npos || n.find("rocm") != std::string::npos) {
            return QoreBufferDeviceKind::Rocm;
        }
        return QoreBufferDeviceKind::Cuda;  // default GPU allocator -> CUDA
    }
    return QoreBufferDeviceKind::Unknown;
}

//! Builds an Ort::MemoryInfo for a device descriptor.  Returns CPU memory info
//! when dev is null, describes host/unknown storage, or is on an Apple Silicon
//! Metal/UMA device (UMA: the GPU and CPU see the same physical bytes, so ORT
//! can bind to them through CPU memory info -- this is the truthful zero-copy
//! path on Apple).  Raises ML-ONNX-DEVICE-MISMATCH for a device kind ONNX
//! Runtime cannot address.
Ort::MemoryInfo makeOrtMemoryInfo(const QoreBufferDeviceInfo* dev, ExceptionSink* xsink) {
    if (!dev || dev->kind == QoreBufferDeviceKind::Unknown
            || dev->kind == QoreBufferDeviceKind::Metal) {
        return Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    }
    const char* name = deviceKindToOrtMemoryName(dev->kind);
    if (!name) {
        xsink->raiseException("ML-ONNX-DEVICE-MISMATCH",
            "device buffer is on a '%s' device, which ONNX Runtime cannot bind directly",
            qore_buffer_device_kind_name(dev->kind));
        return Ort::MemoryInfo(nullptr);
    }
    // ONNX Runtime takes a device id as an int; a negative id is the default device 0
    if (dev->device_id > INT32_MAX) {
        xsink->raiseException("ML-ONNX-DEVICE-MISMATCH",
            "device buffer is on '%s' device " QLLD ", which is outside the device ids 0 to 2147483647 of ONNX "
            "Runtime", qore_buffer_device_kind_name(dev->kind), (int64)dev->device_id);
        return Ort::MemoryInfo(nullptr);
    }
    int id = dev->device_id >= 0 ? static_cast<int>(dev->device_id) : 0;
    return Ort::MemoryInfo(name, OrtArenaAllocator, id, OrtMemTypeDefault);
}

//! The number of bytes of an element of a fixed-width ONNX tensor, or 0 for any other type
size_t onnxElementByteSize(ONNXTensorElementDataType type) {
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
            return 1;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16:
            return 2;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return 4;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64:
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
            return 8;
        default:
            return 0;
    }
}

//! The addresses of the data of a tensor
struct OnnxMemoryRange {
    uintptr_t begin = 0;
    uintptr_t end = 0;

    //! Reads the range of \a value; it stays empty for a value without elements, and for a string tensor, whose
    //! memory always belongs to the value
    explicit OnnxMemoryRange(const Ort::Value& value) {
        if (!value || !value.IsTensor()) {
            return;
        }
        auto info = value.GetTensorTypeAndShapeInfo();
        size_t element_size = onnxElementByteSize(info.GetElementType());
        size_t count = info.GetElementCount();
        if (element_size && count) {
            begin = reinterpret_cast<uintptr_t>(value.GetTensorRawData());
            // a range that cannot be represented ends with the address space
            end = count > (UINTPTR_MAX - begin) / element_size ? UINTPTR_MAX : begin + count * element_size;
        }
    }

    bool overlaps(const OnnxMemoryRange& other) const {
        return begin < other.end && other.begin < end;
    }

    bool overlapsAny(const std::vector<OnnxMemoryRange>& others) const {
        for (const OnnxMemoryRange& other : others) {
            if (overlaps(other)) {
                return true;
            }
        }
        return false;
    }
};

//! Creates an ONNX tensor over an external device pointer (no host copy) for the
//! directly-wrappable fixed-width numeric types.  Returns a null value for types
//! that cannot be wrapped zero-copy (caller must check onnxTypeCanWrapExternalOutput).
Ort::Value createDeviceInputTensor(ONNXTensorElementDataType type, const Ort::MemoryInfo& mem,
        const void* device_ptr, size_t count, const std::vector<int64_t>& shape) {
    void* p = const_cast<void*>(device_ptr);
    const int64_t* s = shape.data();
    size_t sn = shape.size();
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            return Ort::Value::CreateTensor<float>(mem, static_cast<float*>(p), count, s, sn);
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
            return Ort::Value::CreateTensor<double>(mem, static_cast<double*>(p), count, s, sn);
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
            return Ort::Value::CreateTensor<int8_t>(mem, static_cast<int8_t*>(p), count, s, sn);
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
            return Ort::Value::CreateTensor<int16_t>(mem, static_cast<int16_t*>(p), count, s, sn);
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
            return Ort::Value::CreateTensor<int32_t>(mem, static_cast<int32_t*>(p), count, s, sn);
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            return Ort::Value::CreateTensor<int64_t>(mem, static_cast<int64_t*>(p), count, s, sn);
        default:
            return Ort::Value(nullptr);
    }
}

//! Inspects an ONNX output tensor's memory info; on non-CPU memory fills out and
//! returns true, otherwise returns false (host/CPU memory).
bool ortValueToDeviceInfo(const Ort::Value& value, QoreBufferDeviceInfo& out) {
    Ort::ConstMemoryInfo mi = value.GetTensorMemoryInfo();
    if (mi.GetDeviceType() == OrtMemoryInfoDeviceType_CPU) {
        return false;
    }
    out.name = mi.GetAllocatorName();
    out.kind = ortDeviceTypeToKind(mi.GetDeviceType(), out.name);
    out.device_id = mi.GetDeviceId();
    return true;
}

const char* onnxElementTypeName(ONNXTensorElementDataType type);  // defined below

//! Owner that keeps an ONNX Runtime device-output allocation alive for the
//! lifetime of the wrapping QoreBufferNode, and records the element byte size so
//! the copy-to-host callback can size the device->host transfer.
struct OnnxDeviceOutputOwner {
    Ort::Value value;
    size_t element_size = 0;
};

#ifdef HAVE_CUDART
//! Copy-to-host callback for CUDA device outputs: cudaMemcpy device->host.
int onnxCudaCopyToHost(void* host_data, uint8_t* /*host_validity*/, size_t length,
        const void* device_data, const uint8_t* /*device_validity*/,
        const QoreBufferDeviceInfo& info, const void* owner, ExceptionSink* xsink) {
    const OnnxDeviceOutputOwner* o = static_cast<const OnnxDeviceOutputOwner*>(owner);
    size_t bytes = length * (o ? o->element_size : 0);
    if (!bytes) {
        return 0;
    }
    cudaError_t err = cudaMemcpy(host_data, device_data, bytes, cudaMemcpyDeviceToHost);
    if (err != cudaSuccess) {
        xsink->raiseException("ML-ONNX-DEVICE-MATERIALIZATION-ERROR",
            "failed to copy %zu bytes from %s device %lld to host: %s", bytes,
            qore_buffer_device_kind_name(info.kind), (long long)info.device_id,
            cudaGetErrorString(err));
        return -1;
    }
    return 0;
}
#endif

//! Wraps an ONNX device-output tensor as a device-backed QoreBufferNode with a
//! copy-to-host callback, keeping the Ort::Value owner alive.  Raises if the
//! element type cannot be wrapped or no device->host copy path is available.
QoreBufferNode* wrapOnnxDeviceOutput(Ort::Value&& tensor, ONNXTensorElementDataType type,
        QoreBufferElementType buffer_type, size_t total_elements,
        const QoreBufferDeviceInfo& dev_info, ExceptionSink* xsink) {
    if (!onnxTypeCanWrapExternalOutput(type)) {
        xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
            "ONNX output type '%s' cannot be returned as a device-backed buffer; "
            "use a CPU output binding or materialize_outputs", onnxElementTypeName(type));
        return nullptr;
    }
#ifdef HAVE_CUDART
    if (dev_info.kind != QoreBufferDeviceKind::Cuda) {
        xsink->raiseException("ML-ONNX-DEVICE-MATERIALIZATION-ERROR",
            "no host-copy path is available for ONNX outputs on a '%s' device",
            qore_buffer_device_kind_name(dev_info.kind));
        return nullptr;
    }
    auto owner = std::make_shared<OnnxDeviceOutputOwner>();
    owner->element_size = qore_buffer_element_storage_size(buffer_type);
    owner->value = std::move(tensor);
    const void* device_data = total_elements ? getOnnxTensorDataPointer(owner->value, type) : nullptr;
    return QoreBufferNode::wrapExternalDeviceStorage(buffer_type, false, total_elements,
        device_data, nullptr, std::static_pointer_cast<const void>(owner), 0, dev_info,
        onnxCudaCopyToHost, xsink);
#else
    (void)buffer_type;
    (void)total_elements;
    xsink->raiseException("ML-ONNX-DEVICE-MATERIALIZATION-ERROR",
        "this ml build has no CUDA runtime support, so ONNX %s device outputs cannot be "
        "returned; rebuild with CUDA or use a CPU output binding",
        qore_buffer_device_kind_name(dev_info.kind));
    return nullptr;
#endif
}

const char* onnxElementTypeName(ONNXTensorElementDataType type) {
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: return "float";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: return "uint8";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: return "int8";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: return "uint16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: return "int16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: return "int32";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: return "int64";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING: return "string";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: return "bool";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: return "float16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: return "double";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: return "uint32";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: return "uint64";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: return "bfloat16";
        default: return "unknown";
    }
}

int64_t tensorShapeElementCount(const std::vector<int64_t>& shape, ExceptionSink* xsink) {
    int64_t total = 1;
    for (int64_t dim : shape) {
        if (dim < 0) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "cannot use unresolved dynamic tensor shape dimension " QLLD " for inference", (int64)dim);
            return -1;
        }
        if (dim && total > std::numeric_limits<int64_t>::max() / dim) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "the number of elements of tensor shape dimension " QLLD " overflows int64", (int64)dim);
            return -1;
        }
        total *= dim;
    }
    return total;
}

bool isTensorObject(QoreValue value) {
    return value.getType() == NT_OBJECT && value.get<const QoreObject>()->getClass()->getID() == CID_TENSOR;
}

int inferValueShapeRec(QoreValue value, std::vector<int64_t>& shape, ExceptionSink* xsink) {
    shape.clear();
    if (value.getType() != NT_LIST) {
        return 0;
    }
    // each nesting level of the data is a call
    if (q_check_stack(xsink)) {
        return -1;
    }

    const QoreListNode* list = value.get<const QoreListNode>();
    shape.push_back(static_cast<int64_t>(list->size()));
    if (list->empty()) {
        return 0;
    }

    std::vector<int64_t> first_shape;
    if (inferValueShapeRec(list->retrieveEntry(0), first_shape, xsink)) {
        return -1;
    }
    for (size_t i = 1; i < list->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "inferring ONNX tensor input shape")) {
            return -1;
        }
        std::vector<int64_t> current_shape;
        if (inferValueShapeRec(list->retrieveEntry(i), current_shape, xsink)) {
            return -1;
        }
        if (current_shape != first_shape) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "cannot infer ONNX tensor shape from a ragged nested list; element %zu has a different shape", i);
            return -1;
        }
    }
    shape.insert(shape.end(), first_shape.begin(), first_shape.end());
    return 0;
}

QoreValue uint64ToQore(uint64_t value) {
    if (value <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
        return static_cast<int64_t>(value);
    }
    return new QoreNumberNode(std::to_string(value).c_str());
}

int qoreValueToUInt64(QoreValue value, uint64_t max_value, const char* type_name,
        uint64_t& out, ExceptionSink* xsink) {
    if (value.getType() == NT_STRING) {
        QoreStringValueHelper str(value);
        const char* s = str->c_str();
        if (!str->size()) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "%s tensor value is empty; expected an unsigned integer in the range 0..%llu",
                type_name, static_cast<unsigned long long>(max_value));
            return -1;
        }
        // every byte must be a digit; a NUL character would otherwise end the number early
        for (const char* p = s, * e = s + str->size(); p < e; ++p) {
            if (*p < '0' || *p > '9') {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "%s tensor value '%s' is not an unsigned decimal integer in the range 0..%llu",
                    type_name, s, static_cast<unsigned long long>(max_value));
                return -1;
            }
        }
        char* end = nullptr;
        errno = 0;
        unsigned long long parsed = std::strtoull(s, &end, 10);
        if (errno || !end || *end || parsed > max_value) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "%s tensor value '%s' is outside the supported range 0..%llu",
                type_name, s, static_cast<unsigned long long>(max_value));
            return -1;
        }
        out = static_cast<uint64_t>(parsed);
        return 0;
    }

    int64_t v = value.getAsBigInt();
    if (v < 0 || static_cast<uint64_t>(v) > max_value) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "%s tensor value " QLLD " is outside the supported range 0..%llu",
            type_name, (int64)v, static_cast<unsigned long long>(max_value));
        return -1;
    }
    out = static_cast<uint64_t>(v);
    return 0;
}

int bufferToFloat16Vector(const QoreBufferNode& buffer, std::vector<Ort::Float16_t>& out,
        ExceptionSink* xsink) {
    out.reserve(buffer.size());
    for (size_t i = 0; i < buffer.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "converting tensor buffer to ONNX float16 input")) {
            return -1;
        }
        ValueHolder value(buffer.getReferencedEntry(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        out.push_back(Ort::Float16_t(static_cast<float>(value->getAsFloat())));
    }
    return 0;
}

int bufferToBFloat16Vector(const QoreBufferNode& buffer, std::vector<Ort::BFloat16_t>& out,
        ExceptionSink* xsink) {
    out.reserve(buffer.size());
    for (size_t i = 0; i < buffer.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "converting tensor buffer to ONNX bfloat16 input")) {
            return -1;
        }
        ValueHolder value(buffer.getReferencedEntry(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        out.push_back(Ort::BFloat16_t(static_cast<float>(value->getAsFloat())));
    }
    return 0;
}

template <typename T>
int bufferToUnsignedVector(const QoreBufferNode& buffer, std::vector<T>& out,
        uint64_t max_value, const char* type_name, ExceptionSink* xsink) {
    out.reserve(buffer.size());
    for (size_t i = 0; i < buffer.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "converting tensor buffer to unsigned ONNX input")) {
            return -1;
        }
        ValueHolder value(buffer.getReferencedEntry(i, xsink), xsink);
        if (*xsink) {
            return -1;
        }
        uint64_t parsed;
        if (qoreValueToUInt64(*value, max_value, type_name, parsed, xsink)) {
            return -1;
        }
        out.push_back(static_cast<T>(parsed));
    }
    return 0;
}

//! Builds the nested lists of an output tensor from its flat data, from dimension @p depth of its shape
/** A shape without dimensions from @p depth, or with only a last dimension of 1, gives the element itself.  Each
    nesting level is a call, so the stack is checked once per level.

    @param leaf_type the element type of the innermost lists
    @param make returns the element at an offset of the flat data
*/
template <typename F>
QoreValue reshapeOutputLevel(const std::vector<int64_t>& shape, size_t depth, size_t& offset,
        const QoreTypeInfo* leaf_type, const F& make, const char* cancel_msg, ExceptionSink* xsink) {
    size_t rest = shape.size() - depth;
    if (!rest || (rest == 1 && shape[depth] == 1)) {
        return make(offset++);
    }
    if (q_check_stack(xsink)) {
        return QoreValue();
    }
    int64_t dim = shape[depth];
    ReferenceHolder<QoreListNode> list(new QoreListNode(rest == 1 ? leaf_type : autoTypeInfo), xsink);
    for (int64_t i = 0; i < dim; ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, cancel_msg)) {
            return QoreValue();
        }
        QoreValue value = rest == 1
            ? make(offset++)
            : reshapeOutputLevel(shape, depth + 1, offset, leaf_type, make, cancel_msg, xsink);
        if (*xsink) {
            return QoreValue();
        }
        list->push(value, xsink);
    }
    return list.release();
}

std::vector<std::string> getAvailableOnnxProviders() {
    std::vector<std::string> providers = Ort::GetAvailableProviders();
    if (std::find(providers.begin(), providers.end(), "CPUExecutionProvider") == providers.end()) {
        providers.push_back("CPUExecutionProvider");
    }
    return providers;
}

QoreListNode* stringVectorToList(const std::vector<std::string>& values, ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& value : values) {
        rv->push(new QoreStringNode(value), xsink);
    }
    return rv.release();
}

QoreListNode* providerAliases(const std::vector<std::string>& aliases, ExceptionSink* xsink) {
    return stringVectorToList(aliases, xsink);
}

void setStringOption(QoreHashNode* h, const char* key, const char* value, ExceptionSink* xsink) {
    h->setKeyValue(key, new QoreStringNode(value), xsink);
}

QoreHashNode* makeProviderOptionInfo(const char* canonical, const std::vector<std::string>& aliases,
        const std::vector<std::pair<const char*, const char*>>& options,
        const std::vector<std::string>& available, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    setStringOption(*rv, "name", canonical, xsink);
    rv->setKeyValue("available",
        std::find(available.begin(), available.end(), canonical) != available.end(), xsink);
    rv->setKeyValue("aliases", providerAliases(aliases, xsink), xsink);

    ReferenceHolder<QoreHashNode> opts(new QoreHashNode(autoTypeInfo), xsink);
    for (const auto& opt : options) {
        setStringOption(*opts, opt.first, opt.second, xsink);
    }
    rv->setKeyValue("known_options", opts.release(), xsink);
    return rv.release();
}

QoreHashNode* getOnnxProviderOptionsMetadata(ExceptionSink* xsink) {
    std::vector<std::string> available = getAvailableOnnxProviders();
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);

    rv->setKeyValue("CPUExecutionProvider", makeProviderOptionInfo("CPUExecutionProvider",
        {"CPU", "CPUExecutionProvider"}, {}, available, xsink), xsink);
    rv->setKeyValue("CUDAExecutionProvider", makeProviderOptionInfo("CUDAExecutionProvider",
        {"CUDA", "CUDAExecutionProvider"}, {
            {"device_id", "CUDA device ordinal to use"},
            {"gpu_mem_limit", "maximum GPU memory in bytes"},
            {"arena_extend_strategy", "CUDA arena extension strategy"},
            {"cudnn_conv_algo_search", "cuDNN convolution algorithm search mode"},
            {"do_copy_in_default_stream", "whether copies run on the default stream"},
            {"enable_cuda_graph", "enable CUDA graph capture when supported"},
        }, available, xsink), xsink);
    rv->setKeyValue("TensorrtExecutionProvider", makeProviderOptionInfo("TensorrtExecutionProvider",
        {"TensorRT", "TensorRTExecutionProvider", "TensorrtExecutionProvider"}, {
            {"device_id", "CUDA device ordinal to use"},
            {"trt_max_workspace_size", "TensorRT workspace size in bytes"},
            {"trt_fp16_enable", "enable FP16 TensorRT kernels"},
            {"trt_int8_enable", "enable INT8 TensorRT kernels"},
            {"trt_engine_cache_enable", "enable TensorRT engine cache"},
            {"trt_engine_cache_path", "TensorRT engine cache directory"},
        }, available, xsink), xsink);
    rv->setKeyValue("CoreMLExecutionProvider", makeProviderOptionInfo("CoreMLExecutionProvider",
        {"CoreML", "CoreMLExecutionProvider"}, {}, available, xsink), xsink);
    rv->setKeyValue("OpenVINOExecutionProvider", makeProviderOptionInfo("OpenVINOExecutionProvider",
        {"OpenVINO", "OpenVINOExecutionProvider"}, {
            {"device_type", "OpenVINO target device such as CPU, GPU, or AUTO"},
            {"precision", "OpenVINO precision policy"},
        }, available, xsink), xsink);
    rv->setKeyValue("DmlExecutionProvider", makeProviderOptionInfo("DmlExecutionProvider",
        {"DML", "DirectML", "DmlExecutionProvider"}, {
            {"device_id", "DirectML device ordinal to use"},
        }, available, xsink), xsink);
    rv->setKeyValue("ROCMExecutionProvider", makeProviderOptionInfo("ROCMExecutionProvider",
        {"ROCM", "ROCm", "ROCMExecutionProvider"}, {
            {"device_id", "ROCm device ordinal to use"},
            {"gpu_mem_limit", "maximum GPU memory in bytes"},
        }, available, xsink), xsink);
    rv->setKeyValue("DnnlExecutionProvider", makeProviderOptionInfo("DnnlExecutionProvider",
        {"DNNL", "DnnlExecutionProvider"}, {
            {"use_arena", "whether to use the CPU memory arena (1 or 0)"},
        }, available, xsink), xsink);
    rv->setKeyValue("WebGpuExecutionProvider", makeProviderOptionInfo("WebGpuExecutionProvider",
        {"WebGPU", "WebGpuExecutionProvider"}, {}, available, xsink), xsink);

    return rv.release();
}

}

struct HeldQoreValue {
    DLLLOCAL explicit HeldQoreValue(QoreValue value) : value(value.refSelf()) {
    }

    DLLLOCAL ~HeldQoreValue() {
        ExceptionSink xsink;
        value.discard(&xsink);
    }

    QoreValue value;
};

//! Holds references to Tensors whose memory is in use
class HeldTensors {
public:
    DLLLOCAL HeldTensors() = default;
    HeldTensors(const HeldTensors&) = delete;
    HeldTensors& operator=(const HeldTensors&) = delete;

    DLLLOCAL ~HeldTensors() {
        ExceptionSink xsink;
        for (QoreTensor* t : tensors) {
            t->deref(&xsink);
        }
    }

    DLLLOCAL void hold(QoreTensor* tensor) {
        tensors.push_back(tensor);
        tensor->ref();
    }

private:
    std::vector<QoreTensor*> tensors;
};

//! Owner of the memory of a host output that is returned without a copy
/** ONNX Runtime owns the memory of an output that it allocated through the value.  The memory of an output that was
    bound with OnnxIoBinding::bindOutputTensor() belongs to that Tensor, which is held here for as long as a buffer
    uses the memory.
*/
struct OnnxHostOutputOwner {
    DLLLOCAL OnnxHostOutputOwner(Ort::Value&& n_value, QoreTensor* tensor) : value(std::move(n_value)) {
        if (tensor) {
            held_tensor.hold(tensor);
        }
    }

    // declared before the value, which is destroyed first
    HeldTensors held_tensor;
    Ort::Value value;
};

//! An output of a binding that was run
struct OnnxBoundOutput {
    std::string name;
    Ort::Value value{nullptr};
    //! The Tensor that the memory of the output belongs to if it was bound by the caller
    QoreTensor* bound_tensor = nullptr;
    //! True if a Tensor made for the output must not use the memory of the output, which belongs to an input or to a
    //! Tensor that code restricted from shared objects bound
    bool copy_memory = false;
};

//! Holds the in-place write pins of the output buffers of one run and releases them in every exit path (qore#9576)
class StorageWritePins {
public:
    DLLLOCAL StorageWritePins() = default;
    StorageWritePins(const StorageWritePins&) = delete;
    StorageWritePins& operator=(const StorageWritePins&) = delete;

    DLLLOCAL ~StorageWritePins() {
        for (const QoreBufferNode* b : pinned) {
            b->endStorageWrite();
        }
    }

    //! Pins the storage of \a b; returns -1 if another object holds it
    DLLLOCAL int pin(const QoreBufferNode* b) {
        pinned.reserve(pinned.size() + 1);
        if (b->beginStorageWrite()) {
            return -1;
        }
        pinned.push_back(b);
        return 0;
    }

private:
    std::vector<const QoreBufferNode*> pinned;
};

struct OnnxBoundOrtValue {
    DLLLOCAL OnnxBoundOrtValue() : value(nullptr) {
    }

    DLLLOCAL ~OnnxBoundOrtValue() {
        if (tensor_ref) {
            ExceptionSink xsink;
            tensor_ref->deref(&xsink);
        }
    }

    DLLLOCAL void holdValue(QoreValue value) {
        value_refs.push_back(std::make_unique<HeldQoreValue>(value));
    }

    DLLLOCAL void holdTensor(QoreTensor* tensor) {
        tensor_ref = tensor;
    }

    Ort::Value value;
    std::vector<int64_t> shape;
    std::vector<std::unique_ptr<HeldQoreValue>> value_refs;
    QoreTensor* tensor_ref = nullptr;
    //! True when this output tensor was bound by a restricted caller (must be re-checked at run() time; qore#9576)
    bool bound_by_restricted = false;

    std::unique_ptr<std::vector<float>> floats;
    std::unique_ptr<std::vector<double>> doubles;
    std::unique_ptr<std::vector<Ort::Float16_t>> float16s;
    std::unique_ptr<std::vector<Ort::BFloat16_t>> bfloat16s;
    std::unique_ptr<std::vector<int8_t>> int8s;
    std::unique_ptr<std::vector<int16_t>> int16s;
    std::unique_ptr<std::vector<int32_t>> int32s;
    std::unique_ptr<std::vector<int64_t>> int64s;
    std::unique_ptr<std::vector<uint8_t>> uint8s;
    std::unique_ptr<std::vector<uint16_t>> uint16s;
    std::unique_ptr<std::vector<uint32_t>> uint32s;
    std::unique_ptr<std::vector<uint64_t>> uint64s;
    std::unique_ptr<std::vector<uint8_t>> bool_bytes;
    std::unique_ptr<std::vector<std::string>> strings;
};

//! What an output of a binding is bound to: a Tensor of the caller, or memory that ONNX Runtime allocates for each run
struct OnnxOutputTarget {
    DLLLOCAL OnnxOutputTarget(const char* name, Ort::MemoryInfo&& mem_info)
            : name(name), mem_info(std::move(mem_info)) {
    }

    DLLLOCAL OnnxOutputTarget(const char* name, std::unique_ptr<OnnxBoundOrtValue>&& tensor)
            : name(name), tensor(std::move(tensor)) {
    }

    //! Binds the output; ONNX Runtime releases its reference to the value of an earlier run
    DLLLOCAL void bind(Ort::IoBinding& binding) const {
        if (tensor) {
            binding.BindOutput(name.c_str(), tensor->value);
        } else {
            binding.BindOutput(name.c_str(), mem_info);
        }
    }

    std::string name;
    //! The memory in which ONNX Runtime allocates the output if no Tensor is bound
    Ort::MemoryInfo mem_info{nullptr};
    //! The Tensor that the caller bound, if any
    std::unique_ptr<OnnxBoundOrtValue> tensor;
};

QoreListNode* qore_ml_get_onnx_providers(ExceptionSink* xsink) {
    return stringVectorToList(getAvailableOnnxProviders(), xsink);
}

QoreHashNode* qore_ml_get_onnx_provider_options(ExceptionSink* xsink) {
    return getOnnxProviderOptionsMetadata(xsink);
}

QoreObject* qore_ml_onnx_run_options_to_object(QoreOnnxRunOptions* options,
        QoreProgram* pgm, ExceptionSink* xsink) {
    ReferenceHolder<QoreOnnxRunOptions> holder(options, xsink);
    if (!options) {
        return nullptr;
    }
    QoreObject* obj = new QoreObject(QC_ONNXRUNOPTIONS, pgm);
    obj->setPrivate(CID_ONNXRUNOPTIONS, holder.release());
    return obj;
}

QoreObject* qore_ml_onnx_io_binding_to_object(QoreOnnxIoBinding* binding,
        QoreProgram* pgm, ExceptionSink* xsink) {
    ReferenceHolder<QoreOnnxIoBinding> holder(binding, xsink);
    if (!binding) {
        return nullptr;
    }
    QoreObject* obj = new QoreObject(QC_ONNXIOBINDING, pgm);
    obj->setPrivate(CID_ONNXIOBINDING, holder.release());
    return obj;
}

QoreObject* makeOnnxFutureObject(QorePromise* promise, const QoreTypeInfo* future_type,
        QoreProgram* pgm, ExceptionSink* xsink) {
    ReferenceHolder<QoreFuture> future_holder(promise->getFuture(xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    type_vec_t type_args;
    type_args.push_back(future_type ? future_type : autoTypeInfo);
    QoreObject* rv = new QoreObject(QC_FUTUREIMPL, pgm, future_holder.release());
    rv->setInstantiatedTypeInfo(QC_FUTUREIMPL->getTypeInfo(type_args));
    return rv;
}

static std::unordered_map<std::string, std::string> hashToStringMap(const QoreHashNode* hash,
        const char* context, ExceptionSink* xsink) {
    std::unordered_map<std::string, std::string> rv;
    if (!hash) {
        return rv;
    }
    ConstHashIterator hi(hash);
    size_t count = 0;
    while (hi.next()) {
        if (count && !(count % 100) && qore_check_cancel(xsink, "processing ONNX run config entries")) {
            return {};
        }
        ++count;
        QoreValue value = hi.get();
        if (value.isNullOrNothing()) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
                "%s config entry '%s' is NOTHING; expected a string-compatible value",
                context, hi.getKey());
            return {};
        }
        QoreStringValueHelper str(value);
        // the value is passed to ONNX Runtime as a NUL-terminated string
        if (q_check_no_nul(str->c_str(), str->size(),
                (std::string(context) + " config entry '" + hi.getKey() + "' value").c_str(),
                "ONNX Runtime config values", "ML-ONNX-RUN-OPTIONS-ERROR", xsink)) {
            return {};
        }
        rv[hi.getKey()] = str->c_str();
    }
    return rv;
}

//! Checks that the sandbox of the calling program allows ONNX Runtime to access a path on its behalf
/** @return true if the access is allowed or no sandbox is active, false if an exception was raised
*/
static bool onnxCheckSandboxPath(const char* path, int mode, ExceptionSink* xsink) {
    // a policy check honors an active policy barrier
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    return !smh || smh->checkFilesystemAccess(path, mode, xsink);
}

//! Returns true if the calling program has a filesystem sandbox policy
static bool onnxSandboxActive() {
    QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::Policy);
    return static_cast<bool>(smh);
}

//! The ONNX Runtime session config entries a sandboxed program may set: none of them names a file or produces output
/** These are the keys of \c onnxruntime_session_options_config_keys.h that only tune the session; the keys that
    name files are in onnx_sandbox_session_config_paths or onnx_sandbox_session_config_flags, or are refused.
*/
static const QoreNeverDestroyed<std::unordered_set<std::string>> onnx_sandbox_session_config_allowed_storage(
    std::initializer_list<std::string>{
    "session.disable_prepacking",
    "session.use_env_allocators",
    "session.load_model_format",
    "session.save_model_format",
    "session.set_denormal_as_zero",
    "session.disable_quant_qdq",
    "session.disable_double_qdq_remover",
    "session.enable_quant_qdq_cleanup",
    "optimization.enable_gelu_approximation",
    "optimization.enable_cast_chain_elimination",
    "session.disable_aot_function_inlining",
    "optimization.enable_memory_probe_recompute_config",
    "optimization.disable_specified_optimizers",
    "session.graph_optimizations_loop_level",
    "session.use_device_allocator_for_initializers",
    "session.inter_op.allow_spinning",
    "session.intra_op.allow_spinning",
    "session.use_ort_model_bytes_directly",
    "session.use_ort_model_bytes_for_initializers",
    "session.qdqisint8allowed",
    "session.x64quantprecision",
    "optimization.minimal_build_optimizations",
    "ep.nnapi.partitioning_stop_ops",
    "session.dynamic_block_base",
    "session.force_spinning_stop",
    "session.strict_shape_type_inference",
    "session.allow_released_opsets_only",
    "session.intra_op_thread_affinities",
    "session.disable_cpu_ep_fallback",
    "session.optimized_model_external_initializers_min_size_in_bytes",
    "ep.context_embed_mode",
    "ep.context_node_name_prefix",
    "ep.share_ep_contexts",
    "ep.stop_share_ep_contexts",
    "mlas.enable_gemm_fastmath_arm64_bfloat16",
    "session.qdq_matmulnbits_accuracy_level",
    "ep.dynamic.workload_type",
    "session.disable_model_compile",
    "session.fail_on_suboptimal_compiled_model",
    "ep.dynamic.qnn_htp_performance_mode",
});
static const std::unordered_set<std::string>& onnx_sandbox_session_config_allowed =
    onnx_sandbox_session_config_allowed_storage.value;

//! The ONNX Runtime session config entries that name a file, with the access ONNX Runtime needs to it
static const QoreNeverDestroyed<std::unordered_map<std::string, int>> onnx_sandbox_session_config_paths_storage(
    std::initializer_list<std::pair<const std::string, int>>{
    {"ep.context_file_path", QSEC_WRITE | QSEC_CREATE},
    {"session.collect_node_memory_stats_to_file", QSEC_WRITE | QSEC_CREATE},
    {"session.node_partition_config_file", QSEC_READ},
    {"optimization.memory_optimizer_config", QSEC_READ},
    // file names in the directory of the optimized model and of the EP context model
    {"session.optimized_model_external_initializers_file_name", QSEC_WRITE | QSEC_CREATE},
    {"ep.context_model_external_initializers_file_name", QSEC_WRITE | QSEC_CREATE},
});
static const std::unordered_map<std::string, int>& onnx_sandbox_session_config_paths =
    onnx_sandbox_session_config_paths_storage.value;

//! ONNX Runtime session config flags that write a file when they are set, with the entry that must name the file
/** A flag without such an entry writes a file that the sandbox cannot check, so it may only be off. */
static const QoreNeverDestroyed<std::unordered_map<std::string, const char*>> onnx_sandbox_session_config_flags_storage(
    std::initializer_list<std::pair<const std::string, const char*>>{
    // writes <model>_ctx.onnx next to the model when no file is named
    {"ep.context_enable", "ep.context_file_path"},
    // dumps models to post_layout_transform_step_<n>.onnx in the current directory
    {"session.debug_layout_transformation", nullptr},
    // writes the pre-packed initializers to an external data file
    {"session.save_external_prepacked_constant_initializers", nullptr},
});
static const std::unordered_map<std::string, const char*>& onnx_sandbox_session_config_flags =
    onnx_sandbox_session_config_flags_storage.value;

//! The ONNX Runtime run config entries a sandboxed program may set: none of them names a file
static const QoreNeverDestroyed<std::unordered_set<std::string>> onnx_sandbox_run_config_allowed_storage(
    std::initializer_list<std::string>{
    "memory.enable_memory_arena_shrinkage",
    "disable_synchronize_execution_providers",
    "qnn.htp_perf_mode",
    "qnn.htp_perf_mode_post_run",
    "qnn.rpc_control_latency",
    "gpu_graph_id",
});
static const std::unordered_set<std::string>& onnx_sandbox_run_config_allowed =
    onnx_sandbox_run_config_allowed_storage.value;

//! The execution provider options a sandboxed program may set, by canonical provider name
/** These are the options documented by ML::ml_get_onnx_provider_options(); the TensorRT engine cache directory is
    checked, and the engine cache may only be enabled when it names the directory.
*/
static const QoreNeverDestroyed<std::unordered_map<std::string, std::unordered_set<std::string>>>
    onnx_sandbox_provider_options_storage(
        std::initializer_list<std::pair<const std::string, std::unordered_set<std::string>>>{
    {"CUDAExecutionProvider", {"device_id", "gpu_mem_limit", "arena_extend_strategy", "cudnn_conv_algo_search",
        "do_copy_in_default_stream", "enable_cuda_graph"}},
    {"TensorrtExecutionProvider", {"device_id", "trt_max_workspace_size", "trt_fp16_enable", "trt_int8_enable",
        "trt_engine_cache_enable", "trt_engine_cache_path"}},
    {"OpenVINOExecutionProvider", {"device_type", "precision"}},
    {"DmlExecutionProvider", {"device_id"}},
    {"ROCMExecutionProvider", {"device_id", "gpu_mem_limit"}},
    {"DnnlExecutionProvider", {"use_arena"}},
});
static const std::unordered_map<std::string, std::unordered_set<std::string>>& onnx_sandbox_provider_options =
    onnx_sandbox_provider_options_storage.value;

//! Returns true if an ONNX Runtime flag value turns the flag off
static bool onnxFlagIsOff(const std::string& value) {
    std::string v = value;
    std::transform(v.begin(), v.end(), v.begin(), [](unsigned char c) { return qore_tolower(c); });
    return v == "0" || v == "false";
}

//! Returns the directory of a file path, or "." for a file name without a directory
static std::string onnxDirOf(const std::string& path) {
    size_t slash = path.rfind('/');
    if (slash == std::string::npos) {
        return ".";
    }
    return slash ? path.substr(0, slash) : std::string("/");
}

//! Checks the ONNX Runtime session config entries of a sandboxed program
/** @param entries the session config entries
    @param optimized_path the optimized model path, or an empty string if there is none

    @return true if the entries may be set, false if an exception was raised
*/
static bool onnxCheckSandboxSessionConfig(const std::unordered_map<std::string, std::string>& entries,
        const std::string& optimized_path, ExceptionSink* xsink) {
    size_t count = 0;
    for (const auto& entry : entries) {
        if (count && !(count % 100) && qore_check_cancel(xsink, "checking ONNX session config entries")) {
            return false;
        }
        ++count;
        const std::string& key = entry.first;
        if (onnx_sandbox_session_config_allowed.find(key) != onnx_sandbox_session_config_allowed.end()) {
            continue;
        }
        auto pi = onnx_sandbox_session_config_paths.find(key);
        if (pi != onnx_sandbox_session_config_paths.end()) {
            std::string path = entry.second;
            // the external initializer file names are relative to the directory of the model that is written
            // (ONNX Runtime refuses an absolute name, which is checked as it is given)
            if (!path.empty() && path[0] != '/') {
                if (key == "session.optimized_model_external_initializers_file_name") {
                    path = onnxDirOf(optimized_path) + "/" + path;
                } else if (key == "ep.context_model_external_initializers_file_name") {
                    auto ci = entries.find("ep.context_file_path");
                    path = onnxDirOf(ci == entries.end() ? std::string() : ci->second) + "/" + path;
                }
            }
            if (!onnxCheckSandboxPath(path.c_str(), pi->second, xsink)) {
                return false;
            }
            continue;
        }
        auto fi = onnx_sandbox_session_config_flags.find(key);
        if (fi != onnx_sandbox_session_config_flags.end()) {
            if (onnxFlagIsOff(entry.second) || (fi->second && entries.find(fi->second) != entries.end())) {
                continue;
            }
            xsink->raiseException("ML-ONNX-ERROR", "ONNX session config entry '%s' cannot be enabled by a "
                "sandboxed program%s%s%s: it makes ONNX Runtime write a file that the sandbox cannot check",
                key.c_str(), fi->second ? " unless '" : "", fi->second ? fi->second : "",
                fi->second ? "' names the file" : "");
            return false;
        }
        xsink->raiseException("ML-ONNX-ERROR", "ONNX session config entry '%s' cannot be set by a sandboxed program: "
            "only the ONNX Runtime options that do not name files, or whose files are checked, may be set",
            key.c_str());
        return false;
    }
    return true;
}

//! Checks the ONNX Runtime run config entries of a sandboxed program
/** @return true if the entries may be set, false if an exception was raised
*/
static bool onnxCheckSandboxRunConfig(const std::unordered_map<std::string, std::string>& entries,
        ExceptionSink* xsink) {
    size_t count = 0;
    for (const auto& entry : entries) {
        if (count && !(count % 100) && qore_check_cancel(xsink, "checking ONNX run config entries")) {
            return false;
        }
        ++count;
        if (onnx_sandbox_run_config_allowed.find(entry.first) == onnx_sandbox_run_config_allowed.end()) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR", "ONNX run config entry '%s' cannot be set by a "
                "sandboxed program: only the ONNX Runtime run options that do not name files may be set",
                entry.first.c_str());
            return false;
        }
    }
    return true;
}

//! Checks the execution provider options of a sandboxed program
/** @return true if the options may be set, false if an exception was raised
*/
static bool onnxCheckSandboxProviderOptions(const std::string& provider,
        const std::unordered_map<std::string, std::string>& options, ExceptionSink* xsink) {
    auto pi = onnx_sandbox_provider_options.find(provider);
    size_t count = 0;
    for (const auto& opt : options) {
        if (count && !(count % 100) && qore_check_cancel(xsink, "checking ONNX execution provider options")) {
            return false;
        }
        ++count;
        if (pi == onnx_sandbox_provider_options.end() || pi->second.find(opt.first) == pi->second.end()) {
            xsink->raiseException("ML-ONNX-PROVIDER-ERROR", "execution provider option '%s' of provider '%s' cannot "
                "be set by a sandboxed program: only the options listed by ML::ml_get_onnx_provider_options() may be "
                "set", opt.first.c_str(), provider.c_str());
            return false;
        }
        if (opt.first == "trt_engine_cache_path") {
            if (!onnxCheckSandboxPath(opt.second.c_str(), QSEC_READ | QSEC_WRITE | QSEC_CREATE, xsink)) {
                return false;
            }
        } else if (opt.first == "trt_engine_cache_enable" && !onnxFlagIsOff(opt.second)
                && options.find("trt_engine_cache_path") == options.end()) {
            xsink->raiseException("ML-ONNX-PROVIDER-ERROR", "execution provider option 'trt_engine_cache_enable' "
                "cannot be enabled by a sandboxed program unless 'trt_engine_cache_path' names the cache directory");
            return false;
        }
    }
    return true;
}

//! Makes content identity capture required when the calling program has a filesystem sandbox policy
/** Content identity capture reads the model and its external data through the sandbox check and gives ONNX Runtime
    the bytes it read; required capture refuses a model whose data ONNX Runtime would read by itself, so with a
    sandbox, ONNX Runtime never reads a file that the sandbox did not allow.
*/
static void onnxSandboxIdentityMode(OnnxContentIdentityMode& mode) {
    if (onnxSandboxActive()) {
        mode = OnnxContentIdentityMode::Required;
    }
}

static bool hasOrtSuffix(const char* path) {
    if (!path) {
        return false;
    }
    std::string p(path);
    return p.size() >= 4 && p.compare(p.size() - 4, 4, ".ort") == 0;
}

static std::string getConfigStringValue(const QoreHashNode* config, const char* key) {
    if (!config) {
        return {};
    }
    QoreValue val = config->getKeyValue(key);
    if (val.isNullOrNothing()) {
        return {};
    }
    QoreStringValueHelper str(val);
    return mlStdString(**str);
}

static bool configValueIsOrt(const QoreHashNode* config, const char* key) {
    std::string value = getConfigStringValue(config, key);
    return value == "ORT" || value == "ort";
}

static void addSessionConfigEntry(Ort::SessionOptions& opts, const char* key,
        const std::string& value, ExceptionSink* xsink) {
    try {
        opts.AddConfigEntry(key, value.c_str());
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-ERROR",
            "failed to set ONNX Runtime session config entry '%s': %s", key, e.what());
    }
}

static QoreHashNode* buildOptimizationConfig(const QoreHashNode* config, const char* output_path,
        bool ort_format, const char* source_load_model_format, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(config ? config->copy() : new QoreHashNode(hashdeclOnnxSessionConfig, xsink),
        xsink);
    rv->setKeyValue("optimized_model_filepath", new QoreStringNode(output_path), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (ort_format || hasOrtSuffix(output_path)) {
        rv->setKeyValue("save_model_format", new QoreStringNode("ORT"), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    if (source_load_model_format && *source_load_model_format
            && rv->getKeyValue("load_model_format").isNullOrNothing()) {
        rv->setKeyValue("load_model_format", new QoreStringNode(source_load_model_format), xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    return rv.release();
}

static QoreHashNode* makeOptimizationInfo(const char* input_path, const char* output_path,
        bool ort_format, const QoreOnnxModel& optimizer, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("input_path", input_path && *input_path
        ? QoreValue(new QoreStringNode(input_path)) : QoreValue(), xsink);
    rv->setKeyValue("output_path", new QoreStringNode(output_path), xsink);
    rv->setKeyValue("output_format", new QoreStringNode(ort_format ? "ORT" : "ONNX"), xsink);
    rv->setKeyValue("provider_report", optimizer.getEffectiveProviderReport(xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

QoreOnnxRunOptions::QoreOnnxRunOptions(const QoreHashNode* opts, ExceptionSink* xsink) {
    if (!opts) {
        return;
    }

    QoreValue tag_val = opts->getKeyValue("run_tag");
    if (!tag_val.isNullOrNothing()) {
        QoreStringValueHelper tag(tag_val);
        // the run tag is passed to ONNX Runtime as a NUL-terminated string
        if (q_check_no_nul(tag->c_str(), tag->size(), "run_tag", "ONNX Runtime run tags",
                "ML-ONNX-RUN-OPTIONS-ERROR", xsink)) {
            return;
        }
        run_tag = tag->c_str();
        try {
            options.SetRunTag(run_tag.c_str());
        } catch (const Ort::Exception& e) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
                "failed to set ONNX Runtime run tag: %s", e.what());
            return;
        }
    }

    QoreValue severity_val = opts->getKeyValue("log_severity_level");
    if (!severity_val.isNullOrNothing()) {
        int64_t severity = severity_val.getAsBigInt();
        if (severity < INT32_MIN || severity > INT32_MAX) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR", "invalid log_severity_level " QLLD
                "; must be in the range -2147483648 to 2147483647", (int64)severity);
            return;
        }
        log_severity_level = static_cast<int>(severity);
        try {
            options.SetRunLogSeverityLevel(log_severity_level);
        } catch (const Ort::Exception& e) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
                "failed to set ONNX Runtime run log severity level: %s", e.what());
            return;
        }
    }

    QoreValue verbosity_val = opts->getKeyValue("log_verbosity_level");
    if (!verbosity_val.isNullOrNothing()) {
        int64_t verbosity = verbosity_val.getAsBigInt();
        if (verbosity < INT32_MIN || verbosity > INT32_MAX) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR", "invalid log_verbosity_level " QLLD
                "; must be in the range -2147483648 to 2147483647", (int64)verbosity);
            return;
        }
        log_verbosity_level = static_cast<int>(verbosity);
        try {
            options.SetRunLogVerbosityLevel(log_verbosity_level);
        } catch (const Ort::Exception& e) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
                "failed to set ONNX Runtime run log verbosity level: %s", e.what());
            return;
        }
    }

    QoreValue config_val = opts->getKeyValue("config");
    if (!config_val.isNullOrNothing()) {
        if (config_val.getType() != NT_HASH) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
                "run options config must be a hash of string-compatible values");
            return;
        }
        config_entries = hashToStringMap(config_val.get<const QoreHashNode>(), "run options", xsink);
        if (*xsink) {
            return;
        }
        if (onnxSandboxActive() && !onnxCheckSandboxRunConfig(config_entries, xsink)) {
            return;
        }
        try {
            size_t count = 0;
            for (const auto& kv : config_entries) {
                if (count && !(count % 100) && qore_check_cancel(xsink, "adding ONNX run config entries")) {
                    return;
                }
                ++count;
                options.AddConfigEntry(kv.first.c_str(), kv.second.c_str());
            }
        } catch (const Ort::Exception& e) {
            xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
                "failed to add ONNX Runtime run config entry: %s", e.what());
            return;
        }
    }

    QoreValue terminate_val = opts->getKeyValue("terminate");
    if (!terminate_val.isNullOrNothing() && terminate_val.getAsBool()) {
        setTerminate(xsink);
    }
}

void QoreOnnxRunOptions::setTerminate(ExceptionSink* xsink) {
    try {
        options.SetTerminate();
        terminated = true;
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
            "failed to terminate ONNX Runtime run options: %s", e.what());
    }
}

void QoreOnnxRunOptions::unsetTerminate(ExceptionSink* xsink) {
    try {
        options.UnsetTerminate();
        terminated = false;
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-RUN-OPTIONS-ERROR",
            "failed to clear ONNX Runtime run termination flag: %s", e.what());
    }
}

QoreHashNode* QoreOnnxRunOptions::getInfo(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("run_tag", run_tag.empty() ? QoreValue() : QoreValue(new QoreStringNode(run_tag)), xsink);
    rv->setKeyValue("log_severity_level", log_severity_level, xsink);
    rv->setKeyValue("log_verbosity_level", log_verbosity_level, xsink);
    rv->setKeyValue("terminated", terminated, xsink);

    ReferenceHolder<QoreHashNode> config(new QoreHashNode(autoTypeInfo), xsink);
    size_t count = 0;
    for (const auto& kv : config_entries) {
        if (count && !(count % 100) && qore_check_cancel(xsink, "building ONNX run options info")) {
            return nullptr;
        }
        ++count;
        config->setKeyValue(kv.first.c_str(), new QoreStringNode(kv.second), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    rv->setKeyValue("config", config.release(), xsink);
    return rv.release();
}

QoreOnnxModel::QoreOnnxModel(const char* model_path, ExceptionSink* xsink)
    : active_provider("CPUExecutionProvider") {
    source_model_path = model_path;
    // the model is read on behalf of the calling program, so its sandbox must allow it
    if (!onnxCheckSandboxPath(model_path, QSEC_READ, xsink)) {
        return;
    }
    onnxSandboxIdentityMode(content_identity_mode);
    try {
        available_providers = getAvailableOnnxProviders();
        env = &getOnnxEnv();
        Ort::SessionOptions session_options;
        session_options.SetIntraOpNumThreads(1);
        autoDetectProvider(session_options);
        if (!captureContentIdentity(model_path, nullptr, 0, xsink)) {
            return;
        }
        applyCapturedExternalInitializers(session_options);
        createSession(makeSessionSource(model_path, nullptr, 0), session_options, nullptr, xsink);
        if (*xsink) {
            return;
        }
        loadMetadata(xsink);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-ERROR", "failed to load ONNX model '%s': %s",
            model_path, e.what());
    }
}

QoreOnnxModel::QoreOnnxModel(const char* model_path, const QoreHashNode* config,
    ExceptionSink* xsink) : active_provider("CPUExecutionProvider") {
    source_model_path = model_path;
    // the model is read on behalf of the calling program, so its sandbox must allow it
    if (!onnxCheckSandboxPath(model_path, QSEC_READ, xsink)) {
        return;
    }
    source_load_model_format = getConfigStringValue(config, "load_model_format");
    if (!parseOnnxContentIdentityMode(config, content_identity_mode, xsink)) {
        return;
    }
    onnxSandboxIdentityMode(content_identity_mode);
    try {
        available_providers = getAvailableOnnxProviders();
        Ort::SessionOptions session_options;
        if (!initEnvAndOptions(session_options, config, xsink)) {
            return;
        }
        if (!captureContentIdentity(model_path, nullptr, 0, xsink)) {
            return;
        }
        applyCapturedExternalInitializers(session_options);
        createSession(makeSessionSource(model_path, nullptr, 0), session_options, config, xsink);
        if (*xsink) {
            return;
        }
        loadMetadata(xsink);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-ERROR", "failed to load ONNX model '%s': %s",
            model_path, e.what());
    }
}

QoreOnnxModel::QoreOnnxModel(const void* model_data, size_t model_data_len,
    ExceptionSink* xsink) : active_provider("CPUExecutionProvider") {
    const char* data = static_cast<const char*>(model_data);
    source_model_data.assign(data, data + model_data_len);
    onnxSandboxIdentityMode(content_identity_mode);
    try {
        available_providers = getAvailableOnnxProviders();
        env = &getOnnxEnv();
        Ort::SessionOptions session_options;
        session_options.SetIntraOpNumThreads(1);
        autoDetectProvider(session_options);
        if (!captureContentIdentity(nullptr, model_data, model_data_len, xsink)) {
            return;
        }
        applyCapturedExternalInitializers(session_options);
        // Ort::Session copies the buffer, so the caller's memory lifetime doesn't matter
        createSession(makeSessionSource(nullptr, model_data, model_data_len), session_options,
            nullptr, xsink);
        if (*xsink) {
            return;
        }
        loadMetadata(xsink);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-ERROR",
            "failed to load ONNX model from memory (%zu bytes): %s", model_data_len, e.what());
    }
}

QoreOnnxModel::QoreOnnxModel(const void* model_data, size_t model_data_len,
    const QoreHashNode* config, ExceptionSink* xsink)
    : active_provider("CPUExecutionProvider") {
    const char* data = static_cast<const char*>(model_data);
    source_model_data.assign(data, data + model_data_len);
    source_load_model_format = getConfigStringValue(config, "load_model_format");
    if (!parseOnnxContentIdentityMode(config, content_identity_mode, xsink)) {
        return;
    }
    onnxSandboxIdentityMode(content_identity_mode);
    try {
        available_providers = getAvailableOnnxProviders();
        Ort::SessionOptions session_options;
        if (!initEnvAndOptions(session_options, config, xsink)) {
            return;
        }
        if (!captureContentIdentity(nullptr, model_data, model_data_len, xsink)) {
            return;
        }
        applyCapturedExternalInitializers(session_options);
        createSession(makeSessionSource(nullptr, model_data, model_data_len), session_options,
            config, xsink);
        if (*xsink) {
            return;
        }
        loadMetadata(xsink);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-ERROR",
            "failed to load ONNX model from memory (%zu bytes): %s", model_data_len, e.what());
    }
}

bool QoreOnnxModel::initEnvAndOptions(Ort::SessionOptions& session_options,
    const QoreHashNode* config, ExceptionSink* xsink) {
    // Read log severity from config (default: WARNING = 2)
    OrtLoggingLevel log_level = ORT_LOGGING_LEVEL_WARNING;
    QoreValue log_sev_val = config->getKeyValue("log_severity");
    if (!log_sev_val.isNullOrNothing()) {
        int64_t log_sev = log_sev_val.getAsBigInt();
        if (log_sev < 0 || log_sev > 4) {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid log_severity %lld; must be 0-4 (0=verbose, 1=info, 2=warning, "
                "3=error, 4=fatal)", (long long)log_sev);
            return false;
        }
        log_level = static_cast<OrtLoggingLevel>(log_sev);
    }

    // the environment is shared by all models, so the log severity of the model is the severity of its session
    env = &getOnnxEnv();
    session_options.SetLogSeverityLevel(static_cast<int>(log_level));

    configureProviderPolicy(config, xsink);
    if (*xsink) {
        return false;
    }

    configureSession(session_options, config, xsink);
    if (*xsink) {
        return false;
    }
    return true;
}

void QoreOnnxModel::configureBaseSessionOptions(Ort::SessionOptions& opts,
    const QoreHashNode* config, ExceptionSink* xsink) {
    if (!config) {
        opts.SetIntraOpNumThreads(1);
        return;
    }

    // intra_op_threads (default: 1)
    QoreValue intra_val = config->getKeyValue("intra_op_threads");
    if (!intra_val.isNullOrNothing()) {
        int64_t intra = intra_val.getAsBigInt();
        if (intra < 1 || intra > INT32_MAX) {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid intra_op_threads %lld; must be in the range 1 to 2147483647", (long long)intra);
            return;
        }
        opts.SetIntraOpNumThreads((int)intra);
    } else {
        opts.SetIntraOpNumThreads(1);
    }

    // inter_op_threads (default: 0 = auto)
    QoreValue inter_val = config->getKeyValue("inter_op_threads");
    if (!inter_val.isNullOrNothing()) {
        int64_t inter = inter_val.getAsBigInt();
        if (inter < 0 || inter > INT32_MAX) {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid inter_op_threads %lld; must be in the range 0 to 2147483647", (long long)inter);
            return;
        }
        opts.SetInterOpNumThreads((int)inter);
    }

    // graph_optimization_level (default: 99 = all)
    QoreValue opt_val = config->getKeyValue("graph_optimization_level");
    if (!opt_val.isNullOrNothing()) {
        int64_t opt_level = opt_val.getAsBigInt();
        GraphOptimizationLevel ort_level;
        switch (opt_level) {
            case 0:
                ort_level = ORT_DISABLE_ALL;
                break;
            case 1:
                ort_level = ORT_ENABLE_BASIC;
                break;
            case 2:
                ort_level = ORT_ENABLE_EXTENDED;
                break;
            case 99:
                ort_level = ORT_ENABLE_ALL;
                break;
            default:
                xsink->raiseException("ML-ONNX-ERROR",
                    "invalid graph_optimization_level %lld; must be 0 (disabled), 1 (basic), "
                    "2 (extended), or 99 (all)", (long long)opt_level);
                return;
        }
        opts.SetGraphOptimizationLevel(ort_level);
    } else {
        opts.SetGraphOptimizationLevel(ORT_ENABLE_ALL);
    }

    // log_severity on session options
    QoreValue log_sev_val = config->getKeyValue("log_severity");
    if (!log_sev_val.isNullOrNothing()) {
        int64_t log_sev = log_sev_val.getAsBigInt();
        if (log_sev < 0 || log_sev > 4) {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid log_severity %lld; must be 0-4 (0=verbose, 1=info, 2=warning, "
                "3=error, 4=fatal)", (long long)log_sev);
            return;
        }
        opts.SetLogSeverityLevel(static_cast<int>(log_sev));
    }

    QoreValue profile_prefix_val = config->getKeyValue("profile_file_prefix");
    QoreValue enable_profile_val = config->getKeyValue("enable_profiling");
    bool enable_profile = (!enable_profile_val.isNullOrNothing() && enable_profile_val.getAsBool())
        || !profile_prefix_val.isNullOrNothing();
    if (enable_profile) {
        std::string prefix = "qore-onnx-profile";
        if (!profile_prefix_val.isNullOrNothing()) {
            QoreStringValueHelper profile_prefix(profile_prefix_val);
            if (!profile_prefix->strlen()) {
                xsink->raiseException("ML-ONNX-ERROR",
                    "invalid profile_file_prefix; expected a non-empty path prefix");
                return;
            }
            // the prefix of the profile file path is passed to ONNX Runtime as a NUL-terminated string
            if (q_check_path(**profile_prefix, "ML-ONNX-ERROR", xsink)) {
                return;
            }
            prefix = profile_prefix->c_str();
        }
        // ONNX Runtime writes the profile to a file named by the prefix and a time stamp
        if (!onnxCheckSandboxPath(prefix.c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
            return;
        }
        try {
            opts.EnableProfiling(prefix.c_str());
            {
                std::lock_guard<std::mutex> lock(stats_mutex);
                profiling_enabled = true;
                profiling_file_prefix = prefix;
                last_profile_file.clear();
            }
        } catch (const Ort::Exception& e) {
            xsink->raiseException("ML-ONNX-ERROR",
                "failed to enable ONNX Runtime profiling: %s", e.what());
            return;
        }
    }

    std::string optimized_path_str;
    QoreValue optimized_path_val = config->getKeyValue("optimized_model_filepath");
    if (!optimized_path_val.isNullOrNothing()) {
        QoreStringValueHelper optimized_path(optimized_path_val);
        if (!optimized_path->strlen()) {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid optimized_model_filepath; expected a non-empty output path");
            return;
        }
        // the path is passed to ONNX Runtime as a NUL-terminated string
        if (q_check_path(**optimized_path, "ML-ONNX-ERROR", xsink)) {
            return;
        }
        // ONNX Runtime writes the optimized model on behalf of the calling program
        if (!onnxCheckSandboxPath(optimized_path->c_str(), QSEC_WRITE | QSEC_CREATE, xsink)) {
            return;
        }
        opts.SetOptimizedModelFilePath(optimized_path->c_str());
        optimized_path_str = optimized_path->c_str();
    }

    std::unordered_map<std::string, std::string> session_config_entries;
    QoreValue session_config_val = config->getKeyValue("config");
    if (!session_config_val.isNullOrNothing()) {
        if (session_config_val.getType() != NT_HASH) {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid ONNX session config value; expected a hash of string-compatible values");
            return;
        }
        session_config_entries = hashToStringMap(session_config_val.get<const QoreHashNode>(),
            "ONNX session options", xsink);
        if (*xsink) {
            return;
        }
    }

    QoreValue load_format_val = config->getKeyValue("load_model_format");
    if (!load_format_val.isNullOrNothing()) {
        QoreStringValueHelper load_format_str(load_format_val);
        const std::string load_format = mlStdString(**load_format_str);
        // the format is compared whole, but the error message names it as a C string, which would hide the NUL
        if (q_check_no_nul(load_format.data(), load_format.size(), "load_model_format", "ONNX model formats",
                "ML-ONNX-ERROR", xsink)) {
            return;
        }
        if (load_format == "ORT" || load_format == "ort") {
            session_config_entries[kOrtSessionOptionsConfigLoadModelFormat] = "ORT";
        } else if (load_format != "ONNX" && load_format != "onnx") {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid load_model_format '%s'; expected 'ONNX' or 'ORT'", load_format.c_str());
            return;
        }
    }

    QoreValue save_format_val = config->getKeyValue("save_model_format");
    if (!save_format_val.isNullOrNothing()) {
        QoreStringValueHelper save_format_str(save_format_val);
        const std::string save_format = mlStdString(**save_format_str);
        // the format is compared whole, but the error message names it as a C string, which would hide the NUL
        if (q_check_no_nul(save_format.data(), save_format.size(), "save_model_format", "ONNX model formats",
                "ML-ONNX-ERROR", xsink)) {
            return;
        }
        if (save_format == "ORT" || save_format == "ort") {
            session_config_entries[kOrtSessionOptionsConfigSaveModelFormat] = "ORT";
        } else if (save_format != "ONNX" && save_format != "onnx") {
            xsink->raiseException("ML-ONNX-ERROR",
                "invalid save_model_format '%s'; expected 'ONNX' or 'ORT'", save_format.c_str());
            return;
        }
    }

    // ONNX Runtime accesses the files that session config entries name on behalf of the calling program
    if (onnxSandboxActive() && !onnxCheckSandboxSessionConfig(session_config_entries, optimized_path_str, xsink)) {
        return;
    }

    size_t count = 0;
    for (const auto& entry : session_config_entries) {
        if (count && !(count % 100) && qore_check_cancel(xsink, "adding ONNX session config entries")) {
            return;
        }
        ++count;
        addSessionConfigEntry(opts, entry.first.c_str(), entry.second, xsink);
        if (*xsink) {
            return;
        }
    }
}

std::string QoreOnnxModel::normalizeProviderName(const std::string& name) {
    // match aliases case-insensitively; users may write e.g. "cuda", "CUDA", or
    // the canonical "CUDAExecutionProvider"
    std::string lname = name;
    std::transform(lname.begin(), lname.end(), lname.begin(),
        [](unsigned char c) { return qore_tolower(c); });

    if (lname == "cpu" || lname == "cpuexecutionprovider") {
        return "CPUExecutionProvider";
    }
    if (lname == "cuda" || lname == "cudaexecutionprovider") {
        return "CUDAExecutionProvider";
    }
    if (lname == "tensorrt" || lname == "tensorrtexecutionprovider") {
        return "TensorrtExecutionProvider";
    }
    if (lname == "coreml" || lname == "coremlexecutionprovider") {
        return "CoreMLExecutionProvider";
    }
    if (lname == "openvino" || lname == "openvinoexecutionprovider") {
        return "OpenVINOExecutionProvider";
    }
    if (lname == "dml" || lname == "directml" || lname == "dmlexecutionprovider") {
        return "DmlExecutionProvider";
    }
    if (lname == "rocm" || lname == "rocmexecutionprovider") {
        return "ROCMExecutionProvider";
    }
    if (lname == "webgpu" || lname == "webgpuexecutionprovider") {
        return "WebGpuExecutionProvider";
    }
    if (lname == "dnnl" || lname == "dnnlexecutionprovider") {
        return "DnnlExecutionProvider";
    }
    // any other provider of the runtime, such as "XNNPACK" for "XnnpackExecutionProvider"
    for (const auto& provider : getAvailableOnnxProviders()) {
        std::string lprovider = provider;
        std::transform(lprovider.begin(), lprovider.end(), lprovider.begin(),
            [](unsigned char c) { return qore_tolower(c); });
        if (lname == lprovider || lname + "executionprovider" == lprovider) {
            return provider;
        }
    }
    return name;
}

bool QoreOnnxModel::isProviderAvailable(const std::string& name) const {
    std::string normalized = normalizeProviderName(name);
    return normalized == "CPUExecutionProvider"
        || std::find(available_providers.begin(), available_providers.end(), normalized)
            != available_providers.end();
}

std::string QoreOnnxModel::availableProvidersString() const {
    std::string rv;
    for (size_t i = 0; i < available_providers.size(); ++i) {
        if (i) {
            rv += ", ";
        }
        rv += available_providers[i];
    }
    return rv;
}

OnnxProviderDiagnostic& QoreOnnxModel::providerDiagnostic(const std::string& name) {
    std::string normalized = normalizeProviderName(name);
    for (auto& diag : provider_diagnostics) {
        if (diag.name == normalized) {
            return diag;
        }
    }
    provider_diagnostics.push_back(OnnxProviderDiagnostic());
    OnnxProviderDiagnostic& diag = provider_diagnostics.back();
    diag.name = normalized;
    diag.available = isProviderAvailable(normalized);
    return diag;
}

void QoreOnnxModel::markProviderAppended(const std::string& name, bool auto_selected) {
    std::string normalized = normalizeProviderName(name);
    OnnxProviderDiagnostic& diag = providerDiagnostic(normalized);
    diag.appended = true;
    diag.auto_selected = auto_selected;
    diag.error.clear();
    for (auto& d : provider_diagnostics) {
        d.active = d.name == active_provider;
    }
}

void QoreOnnxModel::markProviderError(const std::string& name, const std::string& error) {
    OnnxProviderDiagnostic& diag = providerDiagnostic(name);
    diag.error = error;
}

void QoreOnnxModel::configureProviderPolicy(const QoreHashNode* config, ExceptionSink* xsink) {
    allow_cpu_fallback = true;
    fail_on_provider_fallback = false;
    required_providers.clear();

    if (!config) {
        return;
    }

    QoreValue allow_fallback_val = config->getKeyValue("allow_cpu_fallback");
    if (!allow_fallback_val.isNullOrNothing()) {
        allow_cpu_fallback = allow_fallback_val.getAsBool();
    }

    QoreValue fail_fallback_val = config->getKeyValue("fail_on_provider_fallback");
    if (!fail_fallback_val.isNullOrNothing()) {
        fail_on_provider_fallback = fail_fallback_val.getAsBool();
    }

    QoreValue required_val = config->getKeyValue("required_providers");
    if (!required_val.isNullOrNothing()) {
        if (required_val.getType() != NT_LIST) {
            xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                "invalid required_providers value; expected a list of provider names");
            return;
        }

        const QoreListNode* required = required_val.get<const QoreListNode>();
        for (size_t i = 0; i < required->size(); ++i) {
            QoreStringValueHelper name(required->retrieveEntry(i));
            // a provider is registered with ONNX Runtime by its NUL-terminated name
            if (q_check_no_nul(name->c_str(), name->size(), "execution provider name", "execution provider names",
                    "ML-ONNX-PROVIDER-ERROR", xsink)) {
                return;
            }
            std::string normalized = normalizeProviderName(name->c_str());
            required_providers.push_back(normalized);
            OnnxProviderDiagnostic& diag = providerDiagnostic(normalized);
            diag.required = true;
            if (!diag.available) {
                xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                    "required ONNX Runtime execution provider '%s' is not available; "
                    "available providers: %s", normalized.c_str(), availableProvidersString().c_str());
                return;
            }
        }
    }

    configureDeviceBinding(config, xsink);
}

void QoreOnnxModel::configureDeviceBinding(const QoreHashNode* config, ExceptionSink* xsink) {
    // reset to defaults; an absent device_binding leaves device binding disabled
    device_binding = OnnxDeviceBindingPolicy();

    if (!config) {
        return;
    }

    QoreValue db_val = config->getKeyValue("device_binding");
    if (db_val.isNullOrNothing()) {
        return;
    }
    if (db_val.getType() != NT_HASH) {
        xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
            "invalid device_binding value; expected a hash<OnnxDeviceBindingConfig>");
        return;
    }
    const QoreHashNode* db = db_val.get<const QoreHashNode>();

    QoreValue enabled_val = db->getKeyValue("enabled");
    if (!enabled_val.isNullOrNothing()) {
        device_binding.enabled = enabled_val.getAsBool();
    }

    QoreValue host_fallback_val = db->getKeyValue("allow_host_fallback");
    if (!host_fallback_val.isNullOrNothing()) {
        device_binding.allow_host_fallback = host_fallback_val.getAsBool();
    }

    QoreValue materialize_val = db->getKeyValue("materialize_outputs");
    if (!materialize_val.isNullOrNothing()) {
        device_binding.materialize_outputs = materialize_val.getAsBool();
    }

    QoreValue zc_in_val = db->getKeyValue("require_zero_copy_inputs");
    if (!zc_in_val.isNullOrNothing()) {
        device_binding.require_zero_copy_inputs = zc_in_val.getAsBool();
    }

    QoreValue zc_out_val = db->getKeyValue("require_zero_copy_outputs");
    if (!zc_out_val.isNullOrNothing()) {
        device_binding.require_zero_copy_outputs = zc_out_val.getAsBool();
    }

    QoreValue out_dev_val = db->getKeyValue("default_output_device");
    if (!out_dev_val.isNullOrNothing()) {
        QoreStringValueHelper out_dev(out_dev_val);
        // the device names a provider, which is registered with ONNX Runtime by its NUL-terminated name
        if (q_check_no_nul(out_dev->c_str(), out_dev->size(), "output device", "output devices",
                "ML-ONNX-DEVICE-BINDING-ERROR", xsink)) {
            return;
        }
        std::string spec = out_dev->c_str();
        // optional ":<device_id>" suffix on an explicit provider/device name
        std::string name = spec;
        std::string id_part;
        size_t colon = spec.find(':');
        if (colon != std::string::npos) {
            name = spec.substr(0, colon);
            id_part = spec.substr(colon + 1);
        }

        std::string lname = name;
        std::transform(lname.begin(), lname.end(), lname.begin(),
            [](unsigned char c) { return qore_tolower(c); });

        if (lname == "cpu") {
            device_binding.default_output_device = OnnxOutputDevice::Cpu;
        } else if (lname == "provider") {
            device_binding.default_output_device = OnnxOutputDevice::Provider;
        } else {
            device_binding.default_output_device = OnnxOutputDevice::Explicit;
            device_binding.device_name = normalizeProviderName(name);
        }

        if (!id_part.empty()) {
            try {
                device_binding.device_id = std::stoll(id_part);
            } catch (const std::exception&) {
                xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                    "invalid device_binding.default_output_device '%s'; the ':<device_id>' "
                    "suffix must be an integer", spec.c_str());
                return;
            }
            if (device_binding.device_id < 0 || device_binding.device_id > INT32_MAX) {
                xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                    "invalid device_binding.default_output_device '%s'; device id must be in the range 0 to "
                    "2147483647", spec.c_str());
                return;
            }
        }
    }

    // a require_zero_copy_* or materialize policy is meaningless without enabling binding
    if (!device_binding.enabled
        && (device_binding.require_zero_copy_inputs || device_binding.require_zero_copy_outputs
            || device_binding.materialize_outputs)) {
        xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
            "device_binding.require_zero_copy_inputs/require_zero_copy_outputs/materialize_outputs "
            "require device_binding.enabled = True");
        return;
    }
}

bool QoreOnnxModel::inputDeviceMatchesProvider(const QoreBufferDeviceInfo& dinfo) const {
    if (dinfo.kind == QoreBufferDeviceKind::Cuda) {
        return active_provider == "CUDAExecutionProvider"
            || active_provider == "TensorrtExecutionProvider";
    }
    if (dinfo.kind == QoreBufferDeviceKind::Rocm) {
        return active_provider == "ROCMExecutionProvider";
    }
    if (dinfo.kind == QoreBufferDeviceKind::Metal) {
        // Apple Silicon UMA: Metal-tagged buffers are CPU-addressable at the same
        // physical address as the GPU sees, so any active provider (CPU, CoreML,
        // WebGPU) can bind them through CPU memory info with zero copies.  The
        // counter contract is enforced in callers: no host->device transfer is
        // performed and none is bumped for Metal-kind buffers.
        return true;
    }
    return false;
}

bool QoreOnnxModel::resolveOutputDeviceInfo(const QoreHashNode* device,
        QoreBufferDeviceInfo& out, bool& provider_host, ExceptionSink* xsink) const {
    provider_host = false;
    // explicit {kind, device_id} hash overrides policy
    if (device) {
        QoreValue kind_val = device->getKeyValue("kind");
        if (kind_val.isNullOrNothing()) {
            xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                "device hash requires a 'kind' key (e.g. \"cuda\")");
            return false;
        }
        QoreStringValueHelper kind(kind_val);
        // the device kind names an ONNX Runtime memory device by its NUL-terminated name
        if (q_check_no_nul(kind->c_str(), kind->size(), "device kind", "device kinds", "ML-ONNX-DEVICE-BINDING-ERROR",
                xsink)) {
            return false;
        }
        out.kind = deviceKindFromName(kind->c_str());
        if (out.kind == QoreBufferDeviceKind::Unknown) {
            xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                "unknown device kind '%s'", kind->c_str());
            return false;
        }
        QoreValue id_val = device->getKeyValue("device_id");
        out.device_id = id_val.isNullOrNothing() ? 0 : id_val.getAsBigInt();
        // ONNX Runtime takes a device id as an int; a negative id is the default device 0
        if (out.device_id > INT32_MAX) {
            xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                "invalid device_id " QLLD "; must be at most 2147483647", (int64)out.device_id);
            return false;
        }
        out.name = kind->c_str();
        return true;
    }

    // policy-driven resolution
    if (device_binding.default_output_device == OnnxOutputDevice::Cpu) {
        return false;
    }
    int64_t policy_id = device_binding.device_id >= 0 ? device_binding.device_id : 0;
    if (device_binding.default_output_device == OnnxOutputDevice::Explicit) {
        out.kind = deviceKindFromName(device_binding.device_name);
        out.device_id = policy_id;
        out.name = device_binding.device_name;
        if (out.kind == QoreBufferDeviceKind::Unknown) {
            xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                "device_binding.default_output_device '%s' is not a known device",
                device_binding.device_name.c_str());
            return false;
        }
        return true;
    }

    // "provider": follow the active execution provider
    QoreBufferDeviceKind active_kind = QoreBufferDeviceKind::Unknown;
    if (active_provider == "CUDAExecutionProvider" || active_provider == "TensorrtExecutionProvider") {
        active_kind = QoreBufferDeviceKind::Cuda;
    } else if (active_provider == "ROCMExecutionProvider") {
        active_kind = QoreBufferDeviceKind::Rocm;
    }
    if (active_kind != QoreBufferDeviceKind::Unknown) {
        out.kind = active_kind;
        out.device_id = policy_id;
        out.name = active_provider;
        return true;
    }

    // EP-acceleration providers (CoreML on macOS, OpenVINO, DirectML, WebGPU)
    // accelerate inference but manage their own opaque memory; outputs come back
    // to host transparently.  Satisfy the device_binding intent by resolving to
    // host with a truthful counter (bumped by the caller for each output that it
    // binds), no fabricated transfer, no error -- this matches the design's
    // "truthful zero-copy" principle for EP-acceleration providers that do not
    // expose raw device pointers.
    if (!active_provider.empty() && active_provider != "CPUExecutionProvider"
            && !providerHasRawDeviceMemory(active_provider)) {
        provider_host = true;
        return false;
    }

    // active provider is CPU-only
    if (device_binding.allow_host_fallback) {
        return false;
    }
    xsink->raiseException("ML-ONNX-DEVICE-UNAVAILABLE",
        "a device output was requested but the active provider is '%s', which has no device "
        "memory; use a non-CPU provider or set device_binding.allow_host_fallback = True",
        active_provider.empty() ? "CPUExecutionProvider" : active_provider.c_str());
    return false;
}

void QoreOnnxModel::validateRequiredProviders(ExceptionSink* xsink) const {
    std::string requested;
    for (size_t i = 0; i < requested_providers.size(); ++i) {
        if (i) {
            requested += ", ";
        }
        requested += requested_providers[i];
    }
    if (requested.empty()) {
        requested = "<none>";
    }

    for (const auto& required : required_providers) {
        bool appended = false;
        for (const auto& diag : provider_diagnostics) {
            if (diag.name == required && diag.appended) {
                appended = true;
                break;
            }
        }
        if (!appended) {
            xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                "required ONNX Runtime execution provider '%s' was available but was not "
                "configured for this session; requested providers: %s; available providers: %s",
                required.c_str(), requested.c_str(), availableProvidersString().c_str());
            return;
        }
    }
}

void QoreOnnxModel::makeSession(const OnnxSessionSource& src, Ort::SessionOptions& opts) {
    if (src.data) {
        session = std::make_unique<Ort::Session>(*env, src.data, src.len, opts);
    } else {
        session = std::make_unique<Ort::Session>(*env, src.path, opts);
    }
}

void QoreOnnxModel::createSession(const OnnxSessionSource& src, Ort::SessionOptions& opts,
    const QoreHashNode* config, ExceptionSink* xsink) {
    bool created = false;
    try {
        makeSession(src, opts);
        created = true;
    } catch (const Ort::Exception& e) {
        if (explicit_provider_config && active_provider != "CPUExecutionProvider") {
            markProviderError(active_provider, e.what());
            xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                "failed to load ONNX model %s with requested execution provider '%s': %s; "
                "available providers reported by ONNX Runtime: %s. Use providers: () for "
                "explicit CPU-only execution, or set a provider that is fully installed on "
                "this host.", src.description.c_str(), active_provider.c_str(), e.what(),
                availableProvidersString().c_str());
            return;
        }
        if (!auto_provider_selected || active_provider == "CPUExecutionProvider") {
            throw;
        }

        std::string provider = active_provider;
        qore_ml_onnx_record_auto_provider_failure(provider);
        markProviderError(provider, e.what());
        if (!allow_cpu_fallback || fail_on_provider_fallback) {
            xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                "failed to load ONNX model %s with auto-selected provider '%s': %s; "
                "CPU fallback is disabled by session configuration", src.description.c_str(),
                provider.c_str(), e.what());
            return;
        }
        Ort::SessionOptions cpu_opts;
        configureBaseSessionOptions(cpu_opts, config, xsink);
        if (*xsink) {
            return;
        }
        // the CPU fallback session must consume the same captured content as the original attempt
        applyCapturedExternalInitializers(cpu_opts);
        active_provider = "CPUExecutionProvider";
        auto_provider_selected = false;
        cpu_fallback_used = true;
        markProviderAppended("CPUExecutionProvider", false);
        OnnxProviderDiagnostic& cpu_diag = providerDiagnostic("CPUExecutionProvider");
        cpu_diag.cpu_fallback = true;

        try {
            makeSession(src, cpu_opts);
        } catch (const Ort::Exception& cpu_e) {
            xsink->raiseException("ML-ONNX-ERROR",
                "failed to load ONNX model %s with auto-selected provider '%s': %s; "
                "CPU fallback also failed: %s", src.description.c_str(), provider.c_str(),
                e.what(), cpu_e.what());
        }
    }
    // a provider that works again is selected automatically as if it never failed (qore#7688); the CPU fallback
    // session clears auto_provider_selected
    if (created && auto_provider_selected && active_provider != "CPUExecutionProvider") {
        qore_ml_onnx_record_auto_provider_success(active_provider);
    }
}

bool QoreOnnxModel::captureContentIdentity(const char* model_path, const void* model_data,
    size_t model_data_len, ExceptionSink* xsink) {
    if (content_identity_mode == OnnxContentIdentityMode::Disabled) {
        return true;
    }
    if (model_path) {
        return captureOnnxContentIdentityFromPath(model_path, content_identity_mode,
            content_identity, xsink);
    }
    return captureOnnxContentIdentityFromMemory(model_data, model_data_len, content_identity_mode,
        content_identity, xsink);
}

OnnxSessionSource QoreOnnxModel::makeSessionSource(const char* model_path, const void* model_data,
    size_t model_data_len) const {
    OnnxSessionSource src;
    if (model_path) {
        src.path = model_path;
        src.description = "'" + std::string(model_path) + "'";
    } else {
        src.data = model_data;
        src.len = model_data_len;
        char buf[64];
        snprintf(buf, sizeof(buf), "from memory (%zu bytes)", model_data_len);
        src.description = buf;
    }
    // when content identity was captured, the session is created from the captured bytes so that
    // the loaded graph is exactly the graph the identity describes; the source description still
    // names the caller's original source
    if (content_identity.hasModelBytes()) {
        src.path = nullptr;
        src.data = content_identity.getModelBytes().data();
        src.len = content_identity.getModelBytes().size();
    }
    return src;
}

void QoreOnnxModel::applyCapturedExternalInitializers(Ort::SessionOptions& opts) {
    // the session reads the captured bytes in the format in which the capture read them; without an explicit format,
    // ONNX Runtime would decide the format from the bytes, and an explicit format given by the caller could differ
    if (content_identity.hasModelBytes()) {
        const char* format = content_identity.isOrtFormat() ? "ORT" : "ONNX";
        // ONNX Runtime logs a warning when an entry is replaced
        if (opts.GetConfigEntryOrDefault(kOrtSessionOptionsConfigLoadModelFormat, "") != format) {
            opts.AddConfigEntry(kOrtSessionOptionsConfigLoadModelFormat, format);
        }
    }
    if (content_identity.files.empty()) {
        return;
    }
    std::vector<std::basic_string<ORTCHAR_T>> names;
    std::vector<char*> buffers;
    std::vector<size_t> lengths;
    names.reserve(content_identity.files.size());
    buffers.reserve(content_identity.files.size());
    lengths.reserve(content_identity.files.size());
    for (OnnxExternalFileCapture& file : content_identity.files) {
        names.push_back(file.location);
        buffers.push_back(file.data.data());
        lengths.push_back(file.data.size());
    }
    opts.AddExternalInitializersFromFilesInMemory(names, buffers, lengths);
}

void QoreOnnxModel::configureSession(Ort::SessionOptions& opts, const QoreHashNode* config,
    ExceptionSink* xsink) {
    configureBaseSessionOptions(opts, config, xsink);
    if (*xsink) {
        return;
    }

    // providers (list of OnnxProviderConfig)
    QoreValue providers_val = config->getKeyValue("providers");
    if (!providers_val.isNullOrNothing() && providers_val.getType() != NT_LIST) {
        xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
            "invalid providers value; expected a list of OnnxProviderConfig hashes");
        return;
    }

    if (!providers_val.isNullOrNothing()) {
        explicit_provider_config = true;
        const QoreListNode* providers = providers_val.get<const QoreListNode>();
        if (!providers->size()) {
            markProviderAppended("CPUExecutionProvider", false);
            validateRequiredProviders(xsink);
            return;
        }

        for (size_t i = 0; i < providers->size(); ++i) {
            QoreValue pval = providers->retrieveEntry(i);
            if (pval.getType() != NT_HASH) {
                xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                    "invalid providers entry at index %zu; expected an OnnxProviderConfig hash", i);
                return;
            }
            const QoreHashNode* pconfig = pval.get<const QoreHashNode>();
            QoreValue name_val = pconfig->getKeyValue("name");
            if (name_val.isNullOrNothing()) {
                xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                    "invalid providers entry at index %zu; missing provider name", i);
                return;
            }
            QoreStringValueHelper name_str(name_val);
            // a provider is registered with ONNX Runtime by its NUL-terminated name
            if (q_check_no_nul(name_str->c_str(), name_str->size(), "execution provider name",
                    "execution provider names", "ML-ONNX-PROVIDER-ERROR", xsink)) {
                return;
            }
            std::string provider_name = normalizeProviderName(name_str->c_str());
            requested_providers.push_back(provider_name);
            OnnxProviderDiagnostic& diag = providerDiagnostic(provider_name);
            diag.requested = true;

            // Parse options hash
            std::unordered_map<std::string, std::string> provider_opts;
            QoreValue opts_val = pconfig->getKeyValue("options");
            if (!opts_val.isNullOrNothing() && opts_val.getType() == NT_HASH) {
                const QoreHashNode* opts_hash = opts_val.get<const QoreHashNode>();
                ConstHashIterator hi(opts_hash);
                while (hi.next()) {
                    QoreStringValueHelper key_str(hi.get());
                    // the option value is passed to ONNX Runtime as a NUL-terminated string
                    if (q_check_no_nul(key_str->c_str(), key_str->size(),
                            (std::string("execution provider option '") + hi.getKey() + "' value").c_str(),
                            "execution provider option values", "ML-ONNX-PROVIDER-ERROR", xsink)) {
                        return;
                    }
                    provider_opts[hi.getKey()] = key_str->c_str();
                }
            }
            diag.options = provider_opts;
            if (onnxSandboxActive() && !onnxCheckSandboxProviderOptions(provider_name, provider_opts, xsink)) {
                return;
            }

            if (!isProviderAvailable(provider_name)) {
                xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                    "requested ONNX Runtime execution provider '%s' is not available; "
                    "available providers: %s; call ML::ml_get_onnx_providers() to inspect "
                    "this runtime, or use providers: () for explicit CPU-only execution",
                    provider_name.c_str(), availableProvidersString().c_str());
                return;
            }

            appendProvider(opts, provider_name, provider_opts, xsink);
            if (*xsink) {
                if (diag.error.empty()) {
                    diag.error = "provider append failed";
                }
                return;
            }
            markProviderAppended(provider_name, false);
        }
        validateRequiredProviders(xsink);
    } else {
        // No explicit providers configured — auto-detect best available GPU provider
        autoDetectProvider(opts);
        validateRequiredProviders(xsink);
    }
}

void QoreOnnxModel::autoDetectProvider(Ort::SessionOptions& opts) {
    auto_provider_selected = false;
    if (available_providers.empty()) {
        available_providers = getAvailableOnnxProviders();
    }

    // Priority order: CUDA (Linux), CoreML (macOS), then CPU fallback
    static const QoreNeverDestroyedLocal<std::vector<std::string>> preferred_storage(std::initializer_list<std::string>{
        "CUDAExecutionProvider",
        "CoreMLExecutionProvider",
    });
    const auto& preferred = preferred_storage.get();

    for (const auto& pref : preferred) {
        OnnxProviderDiagnostic& diag = providerDiagnostic(pref);
        if (std::find(available_providers.begin(), available_providers.end(), pref) != available_providers.end()) {
            std::chrono::milliseconds retry_delay = autoProviderRetryDelay(pref);
            if (retry_delay.count() > 0) {
                diag.error = "provider is not selected automatically after a recent failure of trusted code; it is "
                    "tried again in " + std::to_string(retry_delay.count()) + " ms";
                continue;
            }

            try {
                std::unordered_map<std::string, std::string> empty_opts;
                ExceptionSink xsink;
                appendProvider(opts, pref, empty_opts, &xsink);
                if (!xsink) {
                    auto_provider_selected = active_provider != "CPUExecutionProvider";
                    markProviderAppended(pref, auto_provider_selected);
                    return;
                }
                // Provider failed to initialize — try the next one
                diag.error = "provider append failed";
                xsink.clear();
                qore_ml_onnx_record_auto_provider_failure(pref);
                active_provider = "CPUExecutionProvider";
                auto_provider_selected = false;
            } catch (...) {
                diag.error = "provider append raised an unknown C++ exception";
                qore_ml_onnx_record_auto_provider_failure(pref);
                active_provider = "CPUExecutionProvider";
                auto_provider_selected = false;
            }
        }
    }
    // Fall through to CPU (always available, no action needed)
    markProviderAppended("CPUExecutionProvider", false);
}

void QoreOnnxModel::appendProvider(Ort::SessionOptions& opts, const std::string& name,
    const std::unordered_map<std::string, std::string>& provider_opts,
    ExceptionSink* xsink) {
    std::string normalized = normalizeProviderName(name);

    // CPU is always a fallback; no action needed
    if (normalized == "CPUExecutionProvider") {
        if (active_provider.empty()) {
            active_provider = "CPUExecutionProvider";
        }
        return;
    }

    try {
        if (normalized == "CUDA" || normalized == "CUDAExecutionProvider") {
            // Use V2 API for CUDA
            OrtCUDAProviderOptionsV2* cuda_opts = nullptr;
            Ort::ThrowOnError(Ort::GetApi().CreateCUDAProviderOptions(&cuda_opts));
            // RAII guard for cleanup
            auto cuda_deleter = [](OrtCUDAProviderOptionsV2* p) {
                Ort::GetApi().ReleaseCUDAProviderOptions(p);
            };
            std::unique_ptr<OrtCUDAProviderOptionsV2, decltype(cuda_deleter)>
                cuda_guard(cuda_opts, cuda_deleter);

            if (!provider_opts.empty()) {
                std::vector<const char*> keys;
                std::vector<const char*> values;
                for (const auto& kv : provider_opts) {
                    keys.push_back(kv.first.c_str());
                    values.push_back(kv.second.c_str());
                }
                OrtStatus* status = Ort::GetApi().UpdateCUDAProviderOptions(
                    cuda_opts, keys.data(), values.data(), keys.size());
                if (status) {
                    std::string msg = Ort::GetApi().GetErrorMessage(status);
                    Ort::GetApi().ReleaseStatus(status);
                    markProviderError(normalized, msg);
                    xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                        "failed to configure CUDA provider: %s", msg.c_str());
                    return;
                }
            }

            OrtStatus* status = Ort::GetApi().SessionOptionsAppendExecutionProvider_CUDA_V2(
                opts, cuda_opts);
            if (status) {
                std::string msg = Ort::GetApi().GetErrorMessage(status);
                Ort::GetApi().ReleaseStatus(status);
                markProviderError(normalized, msg);
                xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                    "failed to append CUDA provider: %s", msg.c_str());
                return;
            }
            if (active_provider.empty() || active_provider == "CPUExecutionProvider") {
                active_provider = "CUDAExecutionProvider";
            }
        } else if (normalized == "TensorRT" || normalized == "TensorrtExecutionProvider"
                || normalized == "TensorRTExecutionProvider") {
            // Use V2 API for TensorRT
            OrtTensorRTProviderOptionsV2* trt_opts = nullptr;
            Ort::ThrowOnError(Ort::GetApi().CreateTensorRTProviderOptions(&trt_opts));
            auto trt_deleter = [](OrtTensorRTProviderOptionsV2* p) {
                Ort::GetApi().ReleaseTensorRTProviderOptions(p);
            };
            std::unique_ptr<OrtTensorRTProviderOptionsV2, decltype(trt_deleter)>
                trt_guard(trt_opts, trt_deleter);

            if (!provider_opts.empty()) {
                std::vector<const char*> keys;
                std::vector<const char*> values;
                for (const auto& kv : provider_opts) {
                    keys.push_back(kv.first.c_str());
                    values.push_back(kv.second.c_str());
                }
                OrtStatus* status = Ort::GetApi().UpdateTensorRTProviderOptions(
                    trt_opts, keys.data(), values.data(), keys.size());
                if (status) {
                    std::string msg = Ort::GetApi().GetErrorMessage(status);
                    Ort::GetApi().ReleaseStatus(status);
                    markProviderError(normalized, msg);
                    xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                        "failed to configure TensorRT provider: %s", msg.c_str());
                    return;
                }
            }

            OrtStatus* status = Ort::GetApi().SessionOptionsAppendExecutionProvider_TensorRT_V2(
                opts, trt_opts);
            if (status) {
                std::string msg = Ort::GetApi().GetErrorMessage(status);
                Ort::GetApi().ReleaseStatus(status);
                markProviderError(normalized, msg);
                xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
                    "failed to append TensorRT provider: %s", msg.c_str());
                return;
            }
            if (active_provider.empty() || active_provider == "CPUExecutionProvider") {
                active_provider = "TensorrtExecutionProvider";
            }
        } else if (normalized == "DnnlExecutionProvider") {
            // the generic call does not know oneDNN, which has a call of its own
            const OrtApi& api = Ort::GetApi();
            OrtDnnlProviderOptions* dnnl_opts = nullptr;
            Ort::ThrowOnError(api.CreateDnnlProviderOptions(&dnnl_opts));
            std::unique_ptr<OrtDnnlProviderOptions, decltype(api.ReleaseDnnlProviderOptions)>
                dnnl_guard(dnnl_opts, api.ReleaseDnnlProviderOptions);

            if (!provider_opts.empty()) {
                std::vector<const char*> keys;
                std::vector<const char*> values;
                for (const auto& kv : provider_opts) {
                    keys.push_back(kv.first.c_str());
                    values.push_back(kv.second.c_str());
                }
                Ort::ThrowOnError(api.UpdateDnnlProviderOptions(dnnl_opts, keys.data(), values.data(), keys.size()));
            }
            Ort::ThrowOnError(api.SessionOptionsAppendExecutionProvider_Dnnl(opts, dnnl_opts));
            if (active_provider.empty() || active_provider == "CPUExecutionProvider") {
                active_provider = normalized;
            }
        } else {
            // Generic API for all other providers
            opts.AppendExecutionProvider(genericProviderName(normalized), provider_opts);
            if (active_provider.empty() || active_provider == "CPUExecutionProvider") {
                active_provider = normalized;
            }
        }
    } catch (const Ort::Exception& e) {
        markProviderError(normalized, e.what());
        xsink->raiseException("ML-ONNX-PROVIDER-ERROR",
            "failed to append execution provider '%s': %s", name.c_str(), e.what());
    }
}

void QoreOnnxModel::loadMetadata(ExceptionSink* xsink) {
    // Load input metadata
    size_t num_inputs = session->GetInputCount();
    input_meta.resize(num_inputs);
    for (size_t i = 0; i < num_inputs; ++i) {
        Ort::AllocatedStringPtr name_ptr = session->GetInputNameAllocated(i, allocator);
        input_meta[i].name = name_ptr.get();

        Ort::TypeInfo type_info = session->GetInputTypeInfo(i);
        auto tensor_info = type_info.GetTensorTypeAndShapeInfo();
        input_meta[i].element_type = tensor_info.GetElementType();
        input_meta[i].shape = tensor_info.GetShape();
        input_meta[i].symbolic_shape.clear();
        // ONNX Runtime's C++ API has no zero-arg vector-returning overload for
        // symbolic dimensions (unlike GetShape()); the symbolic dim count matches
        // the tensor rank, so size the out-param array to the shape's length.
        std::vector<const char*> symbolic_dims(input_meta[i].shape.size(), nullptr);
        if (!symbolic_dims.empty()) {
            tensor_info.GetSymbolicDimensions(symbolic_dims.data(), symbolic_dims.size());
        }
        input_meta[i].symbolic_shape.reserve(symbolic_dims.size());
        for (const char* dim : symbolic_dims) {
            input_meta[i].symbolic_shape.push_back(dim ? dim : "");
        }
    }

    // Load output metadata
    size_t num_outputs = session->GetOutputCount();
    output_meta.resize(num_outputs);
    for (size_t i = 0; i < num_outputs; ++i) {
        Ort::AllocatedStringPtr name_ptr = session->GetOutputNameAllocated(i, allocator);
        output_meta[i].name = name_ptr.get();

        Ort::TypeInfo type_info = session->GetOutputTypeInfo(i);
        auto tensor_info = type_info.GetTensorTypeAndShapeInfo();
        output_meta[i].element_type = tensor_info.GetElementType();
        output_meta[i].shape = tensor_info.GetShape();
        output_meta[i].symbolic_shape.clear();
        // ONNX Runtime's C++ API has no zero-arg vector-returning overload for
        // symbolic dimensions (unlike GetShape()); the symbolic dim count matches
        // the tensor rank, so size the out-param array to the shape's length.
        std::vector<const char*> symbolic_dims(output_meta[i].shape.size(), nullptr);
        if (!symbolic_dims.empty()) {
            tensor_info.GetSymbolicDimensions(symbolic_dims.data(), symbolic_dims.size());
        }
        output_meta[i].symbolic_shape.reserve(symbolic_dims.size());
        for (const char* dim : symbolic_dims) {
            output_meta[i].symbolic_shape.push_back(dim ? dim : "");
        }
    }
}

const char* QoreOnnxModel::elementTypeToString(ONNXTensorElementDataType type) {
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: return "float";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: return "double";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: return "int8";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: return "int16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: return "int32";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: return "int64";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: return "uint8";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: return "uint16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: return "uint32";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: return "uint64";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: return "bool";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING: return "string";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: return "float16";
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: return "bfloat16";
        default: return "unknown";
    }
}

QoreHashNode* QoreOnnxModel::tensorMetaToHash(const TensorMeta& meta,
        ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclOnnxTensorInfo, xsink), xsink);
    rv->setKeyValue("name", new QoreStringNode(meta.name), xsink);
    rv->setKeyValue("type", new QoreStringNode(elementTypeToString(meta.element_type)), xsink);

    ReferenceHolder<QoreListNode> shape_list(new QoreListNode(bigIntTypeInfo), xsink);
    for (int64_t dim : meta.shape) {
        shape_list->push(dim, xsink);
    }
    rv->setKeyValue("shape", shape_list.release(), xsink);

    ReferenceHolder<QoreListNode> symbolic_shape(new QoreListNode(stringTypeInfo), xsink);
    for (const auto& dim : meta.symbolic_shape) {
        symbolic_shape->push(new QoreStringNode(dim), xsink);
    }
    rv->setKeyValue("symbolic_shape", symbolic_shape.release(), xsink);
    return rv.release();
}

QoreListNode* QoreOnnxModel::getInputInfo(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclOnnxTensorInfo->getTypeInfo()),
        xsink);
    for (const auto& meta : input_meta) {
        rv->push(tensorMetaToHash(meta, xsink), xsink);
    }
    return rv.release();
}

QoreListNode* QoreOnnxModel::getOutputInfo(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclOnnxTensorInfo->getTypeInfo()),
        xsink);
    for (const auto& meta : output_meta) {
        rv->push(tensorMetaToHash(meta, xsink), xsink);
    }
    return rv.release();
}

QoreListNode* QoreOnnxModel::getProviders(ExceptionSink* xsink) const {
    return stringVectorToList(available_providers, xsink);
}

QoreHashNode* QoreOnnxModel::getProviderOptions(ExceptionSink* xsink) const {
    return getOnnxProviderOptionsMetadata(xsink);
}

QoreListNode* QoreOnnxModel::getRequestedProviders(ExceptionSink* xsink) const {
    return stringVectorToList(requested_providers, xsink);
}

static QoreHashNode* providerDiagnosticToHash(const OnnxProviderDiagnostic& diag, ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclOnnxProviderDiagnostic, xsink), xsink);
    rv->setKeyValue("name", new QoreStringNode(diag.name), xsink);
    rv->setKeyValue("requested", diag.requested, xsink);
    rv->setKeyValue("required", diag.required, xsink);
    rv->setKeyValue("available", diag.available, xsink);
    rv->setKeyValue("appended", diag.appended, xsink);
    rv->setKeyValue("auto_selected", diag.auto_selected, xsink);
    rv->setKeyValue("active", diag.active, xsink);
    rv->setKeyValue("cpu_fallback", diag.cpu_fallback, xsink);

    if (!diag.error.empty()) {
        rv->setKeyValue("error", new QoreStringNode(diag.error), xsink);
    }

    if (!diag.options.empty()) {
        ReferenceHolder<QoreHashNode> options(new QoreHashNode(stringTypeInfo), xsink);
        for (const auto& opt : diag.options) {
            options->setKeyValue(opt.first.c_str(), new QoreStringNode(opt.second), xsink);
        }
        rv->setKeyValue("options", options.release(), xsink);
    }

    return rv.release();
}

QoreListNode* QoreOnnxModel::getProviderDiagnostics(ExceptionSink* xsink) const {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(hashdeclOnnxProviderDiagnostic->getTypeInfo()),
        xsink);
    for (const auto& diag : provider_diagnostics) {
        rv->push(providerDiagnosticToHash(diag, xsink), xsink);
    }
    return rv.release();
}

QoreHashNode* QoreOnnxModel::getEffectiveProviderReport(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("active_provider", new QoreStringNode(active_provider), xsink);
    rv->setKeyValue("available_providers", getProviders(xsink), xsink);
    rv->setKeyValue("requested_providers", getRequestedProviders(xsink), xsink);
    rv->setKeyValue("provider_diagnostics", getProviderDiagnostics(xsink), xsink);
    rv->setKeyValue("explicit_provider_config", explicit_provider_config, xsink);
    rv->setKeyValue("allow_cpu_fallback", allow_cpu_fallback, xsink);
    rv->setKeyValue("fail_on_provider_fallback", fail_on_provider_fallback, xsink);
    rv->setKeyValue("cpu_fallback_used", cpu_fallback_used, xsink);
    rv->setKeyValue("auto_provider_selected", auto_provider_selected, xsink);

    ReferenceHolder<QoreHashNode> db(new QoreHashNode(autoTypeInfo), xsink);
    db->setKeyValue("enabled", device_binding.enabled, xsink);
    const char* out_dev = "provider";
    switch (device_binding.default_output_device) {
        case OnnxOutputDevice::Cpu: out_dev = "cpu"; break;
        case OnnxOutputDevice::Provider: out_dev = "provider"; break;
        case OnnxOutputDevice::Explicit: out_dev = "explicit"; break;
    }
    db->setKeyValue("default_output_device", new QoreStringNode(out_dev), xsink);
    if (!device_binding.device_name.empty()) {
        db->setKeyValue("device_name", new QoreStringNode(device_binding.device_name), xsink);
    }
    db->setKeyValue("device_id", device_binding.device_id, xsink);
    db->setKeyValue("allow_host_fallback", device_binding.allow_host_fallback, xsink);
    db->setKeyValue("materialize_outputs", device_binding.materialize_outputs, xsink);
    db->setKeyValue("require_zero_copy_inputs", device_binding.require_zero_copy_inputs, xsink);
    db->setKeyValue("require_zero_copy_outputs", device_binding.require_zero_copy_outputs, xsink);
    rv->setKeyValue("device_binding", db.release(), xsink);

    return rv.release();
}

QoreHashNode* QoreOnnxModel::getModelInfo(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(hashdeclOnnxModelInfo, xsink), xsink);

    Ort::ModelMetadata metadata = session->GetModelMetadata();

    Ort::AllocatedStringPtr producer = metadata.GetProducerNameAllocated(allocator);
    rv->setKeyValue("producer_name", new QoreStringNode(producer.get()), xsink);

    Ort::AllocatedStringPtr desc = metadata.GetDescriptionAllocated(allocator);
    const char* desc_str = desc.get();
    if (desc_str && desc_str[0]) {
        rv->setKeyValue("description", new QoreStringNode(desc_str), xsink);
    }

    rv->setKeyValue("version", (int64_t)metadata.GetVersion(), xsink);

    // Input info
    rv->setKeyValue("inputs", getInputInfo(xsink), xsink);
    // Output info
    rv->setKeyValue("outputs", getOutputInfo(xsink), xsink);

    // Active execution provider
    if (!active_provider.empty()) {
        rv->setKeyValue("active_provider", new QoreStringNode(active_provider), xsink);
    }
    rv->setKeyValue("available_providers", getProviders(xsink), xsink);
    rv->setKeyValue("requested_providers", getRequestedProviders(xsink), xsink);
    rv->setKeyValue("provider_diagnostics", getProviderDiagnostics(xsink), xsink);
    rv->setKeyValue("cpu_fallback_used", cpu_fallback_used, xsink);

    return rv.release();
}

QoreHashNode* QoreOnnxModel::getContentIdentity(ExceptionSink* xsink) const {
    if (!content_identity.wasAttempted()) {
        return makeUnknownOnnxContentIdentity(source_model_path.empty() ? "memory" : "file",
            "content identity capture was not enabled for this session; set "
            "OnnxSessionConfig::content_identity to \"best_effort\" or \"required\" when the "
            "model is loaded", xsink);
    }
    return content_identity.toHash(xsink);
}

void QoreOnnxModel::flattenToFloats(const QoreValue& val, std::vector<float>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            flattenToFloats(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        out.push_back((float)val.getAsFloat());
    }
}

void QoreOnnxModel::flattenToDoubles(const QoreValue& val, std::vector<double>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            flattenToDoubles(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        out.push_back(val.getAsFloat());
    }
}

void QoreOnnxModel::flattenToFloat16(const QoreValue& val, std::vector<Ort::Float16_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX float16 tensor input")) {
                return;
            }
            flattenToFloat16(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        out.push_back(Ort::Float16_t(static_cast<float>(val.getAsFloat())));
    }
}

void QoreOnnxModel::flattenToBFloat16(const QoreValue& val, std::vector<Ort::BFloat16_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX bfloat16 tensor input")) {
                return;
            }
            flattenToBFloat16(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        out.push_back(Ort::BFloat16_t(static_cast<float>(val.getAsFloat())));
    }
}

void QoreOnnxModel::flattenToInt32(const QoreValue& val, std::vector<int32_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            flattenToInt32(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        int64_t v = val.getAsBigInt();
        if (v < std::numeric_limits<int32_t>::min() || v > std::numeric_limits<int32_t>::max()) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "int32 tensor value " QLLD " is outside the supported range", (int64)v);
            return;
        }
        out.push_back((int32_t)v);
    }
}

void QoreOnnxModel::flattenToInt16(const QoreValue& val, std::vector<int16_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX int16 tensor input")) {
                return;
            }
            flattenToInt16(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        int64_t v = val.getAsBigInt();
        if (v < std::numeric_limits<int16_t>::min() || v > std::numeric_limits<int16_t>::max()) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "int16 tensor value " QLLD " is outside the supported range", (int64)v);
            return;
        }
        out.push_back((int16_t)v);
    }
}

void QoreOnnxModel::flattenToInt8(const QoreValue& val, std::vector<int8_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX int8 tensor input")) {
                return;
            }
            flattenToInt8(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        int64_t v = val.getAsBigInt();
        if (v < std::numeric_limits<int8_t>::min() || v > std::numeric_limits<int8_t>::max()) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "int8 tensor value " QLLD " is outside the supported range", (int64)v);
            return;
        }
        out.push_back((int8_t)v);
    }
}

void QoreOnnxModel::flattenToUInt32(const QoreValue& val, std::vector<uint32_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX uint32 tensor input")) {
                return;
            }
            flattenToUInt32(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        uint64_t v;
        if (qoreValueToUInt64(val, std::numeric_limits<uint32_t>::max(), "uint32", v, xsink)) {
            return;
        }
        out.push_back(static_cast<uint32_t>(v));
    }
}

void QoreOnnxModel::flattenToUInt16(const QoreValue& val, std::vector<uint16_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX uint16 tensor input")) {
                return;
            }
            flattenToUInt16(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        uint64_t v;
        if (qoreValueToUInt64(val, std::numeric_limits<uint16_t>::max(), "uint16", v, xsink)) {
            return;
        }
        out.push_back(static_cast<uint16_t>(v));
    }
}

void QoreOnnxModel::flattenToUInt8(const QoreValue& val, std::vector<uint8_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX uint8 tensor input")) {
                return;
            }
            flattenToUInt8(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        uint64_t v;
        if (qoreValueToUInt64(val, std::numeric_limits<uint8_t>::max(), "uint8", v, xsink)) {
            return;
        }
        out.push_back(static_cast<uint8_t>(v));
    }
}

void QoreOnnxModel::flattenToInt64(const QoreValue& val, std::vector<int64_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            flattenToInt64(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        out.push_back(val.getAsBigInt());
    }
}

void QoreOnnxModel::flattenToUInt64(const QoreValue& val, std::vector<uint64_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX uint64 tensor input")) {
                return;
            }
            flattenToUInt64(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        uint64_t v;
        if (qoreValueToUInt64(val, std::numeric_limits<uint64_t>::max(), "uint64", v, xsink)) {
            return;
        }
        out.push_back(v);
    }
}

void QoreOnnxModel::flattenToBools(const QoreValue& val, std::vector<uint8_t>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX bool tensor input")) {
                return;
            }
            flattenToBools(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else {
        out.push_back(val.getAsBool() ? 1 : 0);
    }
}

//! Creates a string tensor with the given elements, which may contain NUL characters
/** Ort::Value::FillStringTensor() takes NUL-terminated strings and would cut each element at its first NUL
    character, so each element is sized to its string and its bytes are copied.

    @return 0 for OK, -1 if an exception was raised
*/
static int makeOrtStringTensor(OrtAllocator* allocator, const std::vector<int64_t>& shape,
        const std::vector<std::string>& strings, const std::string& tensor_name, Ort::Value& value,
        ExceptionSink* xsink) {
    try {
        value = Ort::Value::CreateTensor(allocator, shape.data(), shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING);
        for (size_t i = 0; i < strings.size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "filling string tensor input")) {
                return -1;
            }
            const std::string& str = strings[i];
            char* buf = value.GetResizedStringTensorElementBuffer(i, str.size());
            if (!str.empty()) {
                memcpy(buf, str.data(), str.size());
            }
        }
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR", "input tensor '%s': cannot create the string tensor: %s",
            tensor_name.c_str(), e.what());
        return -1;
    }
    return 0;
}

void QoreOnnxModel::flattenToStrings(const QoreValue& val, std::vector<std::string>& out,
        ExceptionSink* xsink) {
    if (val.getType() == NT_LIST) {
        // each nesting level of the data is a call
        if (q_check_stack(xsink)) {
            return;
        }
        const QoreListNode* list = val.get<const QoreListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "flattening ONNX string tensor input")) {
                return;
            }
            flattenToStrings(list->retrieveEntry(i), out, xsink);
            if (*xsink) {
                return;
            }
        }
    } else if (val.getType() == NT_STRING) {
        QoreStringValueHelper str(val);
        out.push_back(mlStdString(**str));
    } else {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "string tensor value has type '%s'; expected string", val.getFullTypeName());
    }
}

std::vector<int64_t> QoreOnnxModel::inferShape(const QoreValue& val, const TensorMeta& meta,
        ExceptionSink* xsink) {
    std::vector<int64_t> shape = meta.shape;
    std::vector<int64_t> supplied_shape;
    if (inferValueShapeRec(val, supplied_shape, xsink)) {
        return {};
    }

    if (shape.empty()) {
        return supplied_shape;
    }

    if (supplied_shape.empty()) {
        bool scalar_ok = true;
        for (int64_t& dim : shape) {
            if (dim == -1) {
                dim = 1;
            } else if (dim != 1) {
                scalar_ok = false;
            }
        }
        if (scalar_ok) {
            return shape;
        }
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "input tensor '%s': model expects rank %zu with shape metadata, but call supplies a scalar",
            meta.name.c_str(), shape.size());
        return {};
    }

    if (shape.size() != supplied_shape.size()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "input tensor '%s': model expects rank %zu, but call supplies rank %zu",
            meta.name.c_str(), shape.size(), supplied_shape.size());
        return {};
    }

    for (size_t i = 0; i < shape.size(); ++i) {
        if (shape[i] == -1) {
            shape[i] = supplied_shape[i];
        } else if (shape[i] > 0 && shape[i] != supplied_shape[i]) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "input tensor '%s': model expects dimension %zu to be " QLLD ", but call supplies " QLLD,
                meta.name.c_str(), i, (int64)(shape[i]), (int64)(supplied_shape[i]));
            return {};
        } else if (shape[i] < -1) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "input tensor '%s': unsupported negative dimension " QLLD " at index %zu",
                meta.name.c_str(), (int64)(shape[i]), i);
            return {};
        }
    }

    return shape;
}

const TensorMeta* QoreOnnxModel::findInputMeta(const char* name) const {
    for (const auto& meta : input_meta) {
        if (meta.name == name) {
            return &meta;
        }
    }
    return nullptr;
}

const TensorMeta* QoreOnnxModel::findOutputMeta(const char* name) const {
    for (const auto& meta : output_meta) {
        if (meta.name == name) {
            return &meta;
        }
    }
    return nullptr;
}

std::vector<const TensorMeta*> QoreOnnxModel::selectOutputMeta(const QoreListNode* output_names,
        ExceptionSink* xsink) const {
    std::vector<const TensorMeta*> selected;
    if (!output_names) {
        selected.reserve(output_meta.size());
        for (const auto& meta : output_meta) {
            selected.push_back(&meta);
        }
        return selected;
    }

    if (!output_names->size()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "output_names must contain at least one ONNX output name; omit output_names to request all outputs");
        return {};
    }

    std::unordered_set<std::string> seen;
    selected.reserve(output_names->size());
    for (size_t i = 0; i < output_names->size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "checking ONNX output names")) {
            return {};
        }
        QoreStringValueHelper name(output_names->retrieveEntry(i));
        // ONNX Runtime names an output by a NUL-terminated string
        if (q_check_no_nul(name->c_str(), name->size(), "ONNX output name", "ONNX tensor names",
                "ML-ONNX-INFERENCE-ERROR", xsink)) {
            return {};
        }
        const TensorMeta* meta = findOutputMeta(name->c_str());
        if (!meta) {
            std::string available;
            for (size_t j = 0; j < output_meta.size(); ++j) {
                if (j) {
                    available += ", ";
                }
                available += output_meta[j].name;
            }
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "unknown ONNX output name '%s' at output_names[%zu]; available outputs: %s",
                name->c_str(), i, available.c_str());
            return {};
        }
        if (!seen.insert(meta->name).second) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "duplicate ONNX output name '%s' at output_names[%zu]; output names must be unique because "
                "results are returned in a hash keyed by output name",
                meta->name.c_str(), i);
            return {};
        }
        selected.push_back(meta);
    }
    return selected;
}

static int resolveFlatBufferShape(const TensorMeta& meta, size_t element_count,
        std::vector<int64_t>& shape, ExceptionSink* xsink) {
    shape = meta.shape;
    if (shape.empty()) {
        if (element_count != 1) {
            shape.push_back(static_cast<int64_t>(element_count));
        }
        return 0;
    }

    int dynamic_idx = -1;
    int64_t known = 1;
    for (size_t i = 0; i < shape.size(); ++i) {
        if (shape[i] == -1) {
            if (dynamic_idx >= 0) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': cannot infer multiple dynamic dimensions from a flat buffer; "
                    "wrap the buffer in ML::Tensor with an explicit shape",
                    meta.name.c_str());
                return -1;
            }
            dynamic_idx = static_cast<int>(i);
        } else if (shape[i] < -1) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "input tensor '%s': unsupported negative dimension " QLLD,
                meta.name.c_str(), (int64)(shape[i]));
            return -1;
        } else if (shape[i] && known > std::numeric_limits<int64_t>::max() / shape[i]) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "input tensor '%s': shape product overflows int64", meta.name.c_str());
            return -1;
        } else {
            known *= shape[i];
        }
    }

    if (dynamic_idx >= 0) {
        if (!known || element_count % known) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "input tensor '%s': cannot infer dynamic dimension from %zu buffer elements and known "
                "shape product " QLLD,
                meta.name.c_str(), element_count, (int64)known);
            return -1;
        }
        shape[dynamic_idx] = static_cast<int64_t>(element_count / known);
    }
    return 0;
}

static int validateDirectTensorShape(const TensorMeta& meta, const std::vector<int64_t>& shape,
        const char* source, ExceptionSink* xsink) {
    if (meta.shape.size() != shape.size()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "input tensor '%s': model expects rank %zu, %s has rank %zu",
            meta.name.c_str(), meta.shape.size(), source, shape.size());
        return -1;
    }
    for (size_t i = 0; i < meta.shape.size(); ++i) {
        if (meta.shape[i] > 0 && meta.shape[i] != shape[i]) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "input tensor '%s': model expects dimension %zu to be " QLLD ", %s has " QLLD,
                meta.name.c_str(), i, (int64)(meta.shape[i]), source, (int64)(shape[i]));
            return -1;
        }
    }
    return 0;
}

static int validateDirectBuffer(const TensorMeta& meta, const QoreBufferNode* buffer,
        const std::vector<int64_t>& shape, ExceptionSink* xsink, bool require_host_storage = true) {
    if (buffer->hasNullableElements()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "input tensor '%s': nullable buffer elements cannot be passed to ONNX Runtime; impute or filter "
            "missing values first",
            meta.name.c_str());
        return -1;
    }
    QoreBufferElementType expected = onnxTypeToBufferElementType(meta.element_type);
    if (expected == QoreBufferElementType::Invalid) {
        switch (meta.element_type) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64:
                break;
            default:
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': model expects unsupported ONNX type '%s'",
                    meta.name.c_str(), onnxElementTypeName(meta.element_type));
                return -1;
        }
    } else if (buffer->getElementType() != expected) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "input tensor '%s': model expects ONNX type '%s', but input buffer has type '%s'",
            meta.name.c_str(), onnxElementTypeName(meta.element_type),
            qore_buffer_element_type_name(buffer->getElementType()));
        return -1;
    }
    // Materialize device storage to host for the host binding path; the zero-copy
    // device path passes require_host_storage=false to avoid the host copy.
    if (require_host_storage && buffer->ensureHostStorage(xsink)) {
        return -1;
    }

    int64_t total_elements = tensorShapeElementCount(shape, xsink);
    if (*xsink) {
        return -1;
    }
    if (total_elements != static_cast<int64_t>(buffer->size())) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "input tensor '%s': shape expects " QLLD " elements, got %zu",
            meta.name.c_str(), (int64)total_elements, buffer->size());
        return -1;
    }
    return 0;
}

std::unique_ptr<OnnxBoundOrtValue> QoreOnnxModel::prepareInputValue(const TensorMeta& meta,
        QoreValue val, ExceptionSink* xsink) {
    auto bound = std::make_unique<OnnxBoundOrtValue>();
    const QoreBufferNode* direct_buffer = nullptr;
    std::vector<int64_t> direct_shape;

    if (isTensorObject(val)) {
        QoreObject* obj = val.get<QoreObject>();
        QoreTensor* tensor = static_cast<QoreTensor*>(obj->getReferencedPrivateData(CID_TENSOR, xsink));
        if (*xsink) {
            return nullptr;
        }
        bound->holdTensor(tensor);
        direct_buffer = tensor->getBuffer();
        direct_shape = tensor->getShape();
        if (validateDirectTensorShape(meta, direct_shape, "ML::Tensor", xsink)) {
            return nullptr;
        }
    } else if (val.getType() == NT_BUFFER) {
        direct_buffer = val.get<const QoreBufferNode>();
        bound->holdValue(val);
        if (resolveFlatBufferShape(meta, direct_buffer->size(), direct_shape, xsink)) {
            return nullptr;
        }
    }

    // Device-resident input: bind the ONNX tensor directly over the provider
    // device pointer (no host copy) when the device matches the active provider
    // and the dtype is directly wrappable; otherwise fall back to materializing
    // the buffer to host (unless require_zero_copy_inputs forbids it).
    if (direct_buffer && direct_buffer->hasExternalDeviceStorage()) {
        const QoreBufferDeviceInfo* dinfo = direct_buffer->getDeviceInfo();
        bool can_zero_copy = dinfo && inputDeviceMatchesProvider(*dinfo)
            && onnxTypeCanWrapExternalOutput(meta.element_type);
        if (can_zero_copy) {
            if (validateDirectBuffer(meta, direct_buffer, direct_shape, xsink, false)) {
                return nullptr;
            }
            bound->shape = direct_shape;
            Ort::MemoryInfo dev_mem = makeOrtMemoryInfo(dinfo, xsink);
            if (*xsink) {
                return nullptr;
            }
            bound->value = createDeviceInputTensor(meta.element_type, dev_mem,
                direct_buffer->getDeviceData(), direct_buffer->size(), bound->shape);
            db_zero_copy_inputs.fetch_add(1, std::memory_order_relaxed);
            return bound;
        }
        if (device_binding.require_zero_copy_inputs) {
            xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                "input tensor '%s' on a '%s' device cannot be bound zero-copy to the active "
                "provider '%s' (dtype or device mismatch); require_zero_copy_inputs is set",
                meta.name.c_str(), dinfo ? qore_buffer_device_kind_name(dinfo->kind) : "unknown",
                active_provider.empty() ? "CPUExecutionProvider" : active_provider.c_str());
            return nullptr;
        }
        // host fallback: the host path below materializes the device buffer to host
        // so the existing CPU binding path can be used.  For a real device->host
        // hop (CUDA/ROCm) bump the transfer counter; for Apple Silicon Metal/UMA
        // there is no DMA hop -- the bytes are already host-visible -- so the
        // truthful zero-transfer accounting requires skipping the bump.
        db_host_fallback_inputs.fetch_add(1, std::memory_order_relaxed);
        if (!dinfo || dinfo->kind != QoreBufferDeviceKind::Metal) {
            db_device_to_host_transfers.fetch_add(1, std::memory_order_relaxed);
        }
    }

    Ort::MemoryInfo mem_info = makeOrtMemoryInfo(nullptr, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (direct_buffer) {
        if (validateDirectBuffer(meta, direct_buffer, direct_shape, xsink)) {
            return nullptr;
        }
        bound->shape = direct_shape;

        switch (meta.element_type) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
                bound->float16s = std::make_unique<std::vector<Ort::Float16_t>>();
                if (bufferToFloat16Vector(*direct_buffer, *bound->float16s, xsink)) {
                    return nullptr;
                }
                bound->value = Ort::Value::CreateTensor<Ort::Float16_t>(mem_info,
                    bound->float16s->data(), bound->float16s->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16:
                bound->bfloat16s = std::make_unique<std::vector<Ort::BFloat16_t>>();
                if (bufferToBFloat16Vector(*direct_buffer, *bound->bfloat16s, xsink)) {
                    return nullptr;
                }
                bound->value = Ort::Value::CreateTensor<Ort::BFloat16_t>(mem_info,
                    bound->bfloat16s->data(), bound->bfloat16s->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
                bound->value = Ort::Value::CreateTensor<float>(mem_info,
                    const_cast<float*>(static_cast<const float*>(direct_buffer->getRawData())),
                    direct_buffer->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
                bound->value = Ort::Value::CreateTensor<double>(mem_info,
                    const_cast<double*>(static_cast<const double*>(direct_buffer->getRawData())),
                    direct_buffer->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
                bound->value = Ort::Value::CreateTensor<int8_t>(mem_info,
                    const_cast<int8_t*>(static_cast<const int8_t*>(direct_buffer->getRawData())),
                    direct_buffer->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
                bound->value = Ort::Value::CreateTensor<int16_t>(mem_info,
                    const_cast<int16_t*>(static_cast<const int16_t*>(direct_buffer->getRawData())),
                    direct_buffer->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
                bound->value = Ort::Value::CreateTensor<int32_t>(mem_info,
                    const_cast<int32_t*>(static_cast<const int32_t*>(direct_buffer->getRawData())),
                    direct_buffer->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
                bound->value = Ort::Value::CreateTensor<int64_t>(mem_info,
                    const_cast<int64_t*>(static_cast<const int64_t*>(direct_buffer->getRawData())),
                    direct_buffer->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
                bound->uint8s = std::make_unique<std::vector<uint8_t>>();
                if (bufferToUnsignedVector(*direct_buffer, *bound->uint8s, std::numeric_limits<uint8_t>::max(),
                        "uint8", xsink)) {
                    return nullptr;
                }
                bound->value = Ort::Value::CreateTensor<uint8_t>(mem_info,
                    bound->uint8s->data(), bound->uint8s->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16:
                bound->uint16s = std::make_unique<std::vector<uint16_t>>();
                if (bufferToUnsignedVector(*direct_buffer, *bound->uint16s, std::numeric_limits<uint16_t>::max(),
                        "uint16", xsink)) {
                    return nullptr;
                }
                bound->value = Ort::Value::CreateTensor<uint16_t>(mem_info,
                    bound->uint16s->data(), bound->uint16s->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32:
                bound->uint32s = std::make_unique<std::vector<uint32_t>>();
                if (bufferToUnsignedVector(*direct_buffer, *bound->uint32s, std::numeric_limits<uint32_t>::max(),
                        "uint32", xsink)) {
                    return nullptr;
                }
                bound->value = Ort::Value::CreateTensor<uint32_t>(mem_info,
                    bound->uint32s->data(), bound->uint32s->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64:
                bound->uint64s = std::make_unique<std::vector<uint64_t>>();
                if (bufferToUnsignedVector(*direct_buffer, *bound->uint64s, std::numeric_limits<uint64_t>::max(),
                        "uint64", xsink)) {
                    return nullptr;
                }
                bound->value = Ort::Value::CreateTensor<uint64_t>(mem_info,
                    bound->uint64s->data(), bound->uint64s->size(), bound->shape.data(), bound->shape.size());
                return bound;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
                bound->bool_bytes = std::make_unique<std::vector<uint8_t>>();
                bound->bool_bytes->reserve(direct_buffer->size());
                for (size_t i = 0; i < direct_buffer->size(); ++i) {
                    if (i && !(i % 100) && qore_check_cancel(xsink, "converting bool tensor input")) {
                        return nullptr;
                    }
                    bound->bool_bytes->push_back(direct_buffer->getReferencedEntry(i, xsink).getAsBool() ? 1 : 0);
                    if (*xsink) {
                        return nullptr;
                    }
                }
                bound->value = Ort::Value::CreateTensor<bool>(mem_info,
                    reinterpret_cast<bool*>(bound->bool_bytes->data()), bound->bool_bytes->size(),
                    bound->shape.data(), bound->shape.size());
                return bound;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING: {
                bound->strings = std::make_unique<std::vector<std::string>>();
                bound->strings->reserve(direct_buffer->size());
                for (size_t i = 0; i < direct_buffer->size(); ++i) {
                    if (i && !(i % 100) && qore_check_cancel(xsink, "converting string tensor input")) {
                        return nullptr;
                    }
                    ValueHolder entry(direct_buffer->getReferencedEntry(i, xsink), xsink);
                    if (*xsink) {
                        return nullptr;
                    }
                    if (entry->getType() != NT_STRING) {
                        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                            "input tensor '%s': string buffer element %zu has type '%s'; expected string",
                            meta.name.c_str(), i, entry->getFullTypeName());
                        return nullptr;
                    }
                    QoreStringValueHelper str(*entry);
                    bound->strings->push_back(mlStdString(**str));
                }
                if (makeOrtStringTensor(allocator, bound->shape, *bound->strings, meta.name, bound->value, xsink)) {
                    return nullptr;
                }
                return bound;
            }
            default:
                assert(false);
        }
    }

    bound->shape = inferShape(val, meta, xsink);
    if (*xsink) {
        return nullptr;
    }
    int64_t total_elements = tensorShapeElementCount(bound->shape, xsink);
    if (*xsink) {
        return nullptr;
    }

    switch (meta.element_type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
            bound->floats = std::make_unique<std::vector<float>>();
            flattenToFloats(val, *bound->floats, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->floats->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->floats->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<float>(mem_info, bound->floats->data(), bound->floats->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
            bound->doubles = std::make_unique<std::vector<double>>();
            flattenToDoubles(val, *bound->doubles, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->doubles->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->doubles->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<double>(mem_info, bound->doubles->data(), bound->doubles->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
            bound->float16s = std::make_unique<std::vector<Ort::Float16_t>>();
            flattenToFloat16(val, *bound->float16s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->float16s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->float16s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<Ort::Float16_t>(mem_info, bound->float16s->data(),
                bound->float16s->size(), bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16:
            bound->bfloat16s = std::make_unique<std::vector<Ort::BFloat16_t>>();
            flattenToBFloat16(val, *bound->bfloat16s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->bfloat16s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->bfloat16s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<Ort::BFloat16_t>(mem_info, bound->bfloat16s->data(),
                bound->bfloat16s->size(), bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
            bound->int8s = std::make_unique<std::vector<int8_t>>();
            flattenToInt8(val, *bound->int8s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->int8s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->int8s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<int8_t>(mem_info, bound->int8s->data(), bound->int8s->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
            bound->uint8s = std::make_unique<std::vector<uint8_t>>();
            flattenToUInt8(val, *bound->uint8s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->uint8s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->uint8s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<uint8_t>(mem_info, bound->uint8s->data(), bound->uint8s->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
            bound->int16s = std::make_unique<std::vector<int16_t>>();
            flattenToInt16(val, *bound->int16s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->int16s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->int16s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<int16_t>(mem_info, bound->int16s->data(), bound->int16s->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16:
            bound->uint16s = std::make_unique<std::vector<uint16_t>>();
            flattenToUInt16(val, *bound->uint16s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->uint16s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->uint16s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<uint16_t>(mem_info, bound->uint16s->data(),
                bound->uint16s->size(), bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
            bound->int32s = std::make_unique<std::vector<int32_t>>();
            flattenToInt32(val, *bound->int32s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->int32s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->int32s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<int32_t>(mem_info, bound->int32s->data(), bound->int32s->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32:
            bound->uint32s = std::make_unique<std::vector<uint32_t>>();
            flattenToUInt32(val, *bound->uint32s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->uint32s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->uint32s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<uint32_t>(mem_info, bound->uint32s->data(),
                bound->uint32s->size(), bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
            bound->int64s = std::make_unique<std::vector<int64_t>>();
            flattenToInt64(val, *bound->int64s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->int64s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->int64s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<int64_t>(mem_info, bound->int64s->data(), bound->int64s->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64:
            bound->uint64s = std::make_unique<std::vector<uint64_t>>();
            flattenToUInt64(val, *bound->uint64s, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->uint64s->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->uint64s->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<uint64_t>(mem_info, bound->uint64s->data(),
                bound->uint64s->size(), bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL:
            bound->bool_bytes = std::make_unique<std::vector<uint8_t>>();
            flattenToBools(val, *bound->bool_bytes, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->bool_bytes->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->bool_bytes->size());
                return nullptr;
            }
            bound->value = Ort::Value::CreateTensor<bool>(mem_info,
                reinterpret_cast<bool*>(bound->bool_bytes->data()), bound->bool_bytes->size(),
                bound->shape.data(), bound->shape.size());
            return bound;
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING:
            bound->strings = std::make_unique<std::vector<std::string>>();
            flattenToStrings(val, *bound->strings, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (static_cast<int64_t>(bound->strings->size()) != total_elements) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': expected " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, bound->strings->size());
                return nullptr;
            }
            if (makeOrtStringTensor(allocator, bound->shape, *bound->strings, meta.name, bound->value, xsink)) {
                return nullptr;
            }
            return bound;
        default:
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "unsupported input tensor type '%s' for tensor '%s'",
                elementTypeToString(meta.element_type), meta.name.c_str());
            return nullptr;
    }
}

std::unique_ptr<OnnxBoundOrtValue> QoreOnnxModel::prepareOutputTensorValue(const TensorMeta& meta,
        const QoreObject* tensor_obj, ExceptionSink* xsink) {
    QoreTensor* tensor = static_cast<QoreTensor*>(
        tensor_obj->getReferencedPrivateData(CID_TENSOR, xsink));
    if (*xsink) {
        return nullptr;
    }

    auto bound = std::make_unique<OnnxBoundOrtValue>();
    bound->holdTensor(tensor);
    QoreBufferNode* buffer = tensor->getMutableBuffer();
    std::vector<int64_t> shape = tensor->getShape();

    if (meta.shape.size() != shape.size()) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': model expects rank %zu, preallocated Tensor has rank %zu",
            meta.name.c_str(), meta.shape.size(), shape.size());
        return nullptr;
    }
    for (size_t i = 0; i < meta.shape.size(); ++i) {
        if (meta.shape[i] > 0 && meta.shape[i] != shape[i]) {
            xsink->raiseException("ML-ONNX-BINDING-ERROR",
                "output tensor '%s': model expects dimension %zu to be " QLLD ", preallocated Tensor has " QLLD,
                meta.name.c_str(), i, (int64)(meta.shape[i]), (int64)(shape[i]));
            return nullptr;
        }
    }
    QoreBufferElementType expected = onnxTypeToBufferElementType(meta.element_type);
    if (expected == QoreBufferElementType::Invalid || buffer->getElementType() != expected) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': model output type is '%s', but preallocated Tensor buffer type is '%s'",
            meta.name.c_str(), elementTypeToString(meta.element_type),
            qore_buffer_element_type_name(buffer->getElementType()));
        return nullptr;
    }
    if (buffer->hasNullableElements()) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': preallocated Tensor buffer must not be nullable",
            meta.name.c_str());
        return nullptr;
    }
    if (meta.element_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL
            || meta.element_type == ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': preallocated output binding does not support %s tensors; use bindOutput()",
            meta.name.c_str(), elementTypeToString(meta.element_type));
        return nullptr;
    }

    if (buffer->hasExternalStorage() || buffer->hasExternalDeviceStorage()) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': preallocated output binding requires a mutable Qore-owned Tensor buffer; "
            "the supplied Tensor buffer wraps immutable external storage",
            meta.name.c_str());
        return nullptr;
    }
    if (buffer->ensureHostStorage(xsink)) {
        return nullptr;
    }
    int64_t total_elements = tensorShapeElementCount(shape, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (total_elements != static_cast<int64_t>(buffer->size())) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': shape expects " QLLD " elements, got %zu",
            meta.name.c_str(), (int64)total_elements, buffer->size());
        return nullptr;
    }

    bound->shape = std::move(shape);
    Ort::MemoryInfo mem_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
    size_t bytes = qore_buffer_element_storage_size(buffer->getElementType()) * buffer->size();
    try {
        bound->value = Ort::Value::CreateTensor(mem_info, buffer->getRawData(), bytes,
            bound->shape.data(), bound->shape.size(), meta.element_type);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s': cannot use the preallocated Tensor: %s", meta.name.c_str(), e.what());
        return nullptr;
    }
    return bound;
}

QoreValue QoreOnnxModel::convertOutputTensor(Ort::Value& tensor, ExceptionSink* xsink) {
    if (!tensor.IsTensor()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR", "output is not a tensor");
        return QoreValue();
    }

    auto tensor_info = tensor.GetTensorTypeAndShapeInfo();
    ONNXTensorElementDataType type = tensor_info.GetElementType();
    std::vector<int64_t> shape = tensor_info.GetShape();

    // an output without elements has no data that bounds the lists that its shape describes
    if (QoreTensor::checkEmptyOutput(shape, tensor_info.GetElementCount(), "ML-ONNX-INFERENCE-ERROR",
            "the ONNX tensor output", xsink)) {
        return QoreValue();
    }

    size_t offset = 0;
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
            const float* data = tensor.GetTensorData<float>();
            return reshapeOutputLevel(shape, 0, offset, floatTypeInfo,
                [data](size_t i) -> QoreValue { return static_cast<double>(data[i]); },
                "reshaping ONNX float tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: {
            const double* data = tensor.GetTensorData<double>();
            return reshapeOutputLevel(shape, 0, offset, floatTypeInfo,
                [data](size_t i) -> QoreValue { return data[i]; },
                "reshaping ONNX double tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            const Ort::Float16_t* data = tensor.GetTensorData<Ort::Float16_t>();
            return reshapeOutputLevel(shape, 0, offset, floatTypeInfo,
                [data](size_t i) -> QoreValue { return static_cast<double>(data[i].ToFloat()); },
                "reshaping ONNX float16 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: {
            const Ort::BFloat16_t* data = tensor.GetTensorData<Ort::BFloat16_t>();
            return reshapeOutputLevel(shape, 0, offset, floatTypeInfo,
                [data](size_t i) -> QoreValue { return static_cast<double>(data[i].ToFloat()); },
                "reshaping ONNX bfloat16 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
            const int64_t* data = tensor.GetTensorData<int64_t>();
            return reshapeOutputLevel(shape, 0, offset, bigIntTypeInfo,
                [data](size_t i) -> QoreValue { return data[i]; },
                "reshaping ONNX int64 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: {
            const uint64_t* data = tensor.GetTensorData<uint64_t>();
            return reshapeOutputLevel(shape, 0, offset, autoTypeInfo,
                [data](size_t i) -> QoreValue { return uint64ToQore(data[i]); },
                "reshaping ONNX uint64 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
            const int32_t* data = tensor.GetTensorData<int32_t>();
            return reshapeOutputLevel(shape, 0, offset, bigIntTypeInfo,
                [data](size_t i) -> QoreValue { return static_cast<int64_t>(data[i]); },
                "reshaping ONNX int32 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: {
            const uint32_t* data = tensor.GetTensorData<uint32_t>();
            return reshapeOutputLevel(shape, 0, offset, autoTypeInfo,
                [data](size_t i) -> QoreValue { return uint64ToQore(static_cast<uint64_t>(data[i])); },
                "reshaping ONNX uint32 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: {
            const int16_t* data = tensor.GetTensorData<int16_t>();
            return reshapeOutputLevel(shape, 0, offset, bigIntTypeInfo,
                [data](size_t i) -> QoreValue { return static_cast<int64_t>(data[i]); },
                "reshaping ONNX int16 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: {
            const uint16_t* data = tensor.GetTensorData<uint16_t>();
            return reshapeOutputLevel(shape, 0, offset, autoTypeInfo,
                [data](size_t i) -> QoreValue { return uint64ToQore(static_cast<uint64_t>(data[i])); },
                "reshaping ONNX uint16 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: {
            const int8_t* data = tensor.GetTensorData<int8_t>();
            return reshapeOutputLevel(shape, 0, offset, bigIntTypeInfo,
                [data](size_t i) -> QoreValue { return static_cast<int64_t>(data[i]); },
                "reshaping ONNX int8 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: {
            const uint8_t* data = tensor.GetTensorData<uint8_t>();
            return reshapeOutputLevel(shape, 0, offset, autoTypeInfo,
                [data](size_t i) -> QoreValue { return uint64ToQore(static_cast<uint64_t>(data[i])); },
                "reshaping ONNX uint8 tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
            const bool* data = tensor.GetTensorData<bool>();
            return reshapeOutputLevel(shape, 0, offset, boolTypeInfo,
                [data](size_t i) -> QoreValue { return data[i]; },
                "reshaping ONNX bool tensor output", xsink);
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING:
            return reshapeOutputLevel(shape, 0, offset, stringTypeInfo,
                [&tensor](size_t i) -> QoreValue { return new QoreStringNode(tensor.GetStringTensorElement(i)); },
                "reshaping ONNX string tensor output", xsink);
        default:
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "unsupported output tensor type '%s'", elementTypeToString(type));
            return QoreValue();
    }
}

QoreValue QoreOnnxModel::convertOutputTensorToTensor(const char* name, Ort::Value&& tensor, bool copy_memory,
        QoreTensor* bound_tensor, ExceptionSink* xsink) {
    if (!tensor.IsTensor()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR", "output is not a tensor");
        return QoreValue();
    }

    auto tensor_info = tensor.GetTensorTypeAndShapeInfo();
    ONNXTensorElementDataType type = tensor_info.GetElementType();
    std::vector<int64_t> shape = tensor_info.GetShape();
    QoreBufferElementType buffer_type = onnxTypeToBufferElementType(type);
    if (buffer_type == QoreBufferElementType::Invalid) {
        switch (type) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16:
                buffer_type = QoreBufferElementType::Float32;
                break;
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32:
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64:
                buffer_type = QoreBufferElementType::Int64;
                break;
            default:
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "unsupported output tensor type '%s'", elementTypeToString(type));
                return QoreValue();
        }
    }

    int64_t total_elements = tensorShapeElementCount(shape, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (static_cast<uint64_t>(total_elements) > std::numeric_limits<size_t>::max()) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "output tensor element count " QLLD " exceeds this platform's addressable buffer size",
            (int64)total_elements);
        return QoreValue();
    }

    // Provider-managed device output: wrap the device allocation as a device-backed
    // buffer rather than copying through host memory (Phase C).
    QoreBufferDeviceInfo dev_info;
    if (ortValueToDeviceInfo(tensor, dev_info)) {
        if (copy_memory) {
            xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
                "output '%s' is one of the model's inputs, and its memory on the '%s' device belongs to that input; "
                "bind the output to host memory", name, qore_buffer_device_kind_name(dev_info.kind));
            return QoreValue();
        }
        ReferenceHolder<QoreBufferNode> buffer(
            wrapOnnxDeviceOutput(std::move(tensor), type, buffer_type,
                static_cast<size_t>(total_elements), dev_info, xsink), xsink);
        // wrapOnnxDeviceOutput() raises an exception whenever it returns no buffer; without CUDA it always does
        if (!buffer || *xsink) {
            assert(*xsink);
            return QoreValue();
        }
        db_device_outputs.fetch_add(1, std::memory_order_relaxed);
        if (device_binding.materialize_outputs) {
            if (buffer->ensureHostStorage(xsink)) {
                return QoreValue();
            }
            db_output_materializations.fetch_add(1, std::memory_order_relaxed);
            db_device_to_host_transfers.fetch_add(1, std::memory_order_relaxed);
        }
        ReferenceHolder<QoreTensor> qore_tensor(new QoreTensor(buffer.release(), std::move(shape)), xsink);
        return qore_ml_tensor_to_object(qore_tensor.release(), getProgram(), xsink);
    }

    // any tensor output that is not provider device memory is returned as host memory
    db_host_outputs.fetch_add(1, std::memory_order_relaxed);

    // an output whose memory the result must not use is copied below
    if (onnxTypeCanWrapExternalOutput(type) && !copy_memory) {
        std::shared_ptr<OnnxHostOutputOwner> owner = std::make_shared<OnnxHostOutputOwner>(std::move(tensor),
            bound_tensor);
        const void* data = total_elements ? getOnnxTensorDataPointer(owner->value, type) : nullptr;
        ReferenceHolder<QoreBufferNode> buffer(
            QoreBufferNode::wrapExternalStorage(buffer_type, false, static_cast<size_t>(total_elements),
                data, nullptr, owner, 0, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        ReferenceHolder<QoreTensor> qore_tensor(new QoreTensor(buffer.release(), std::move(shape)), xsink);
        return qore_ml_tensor_to_object(qore_tensor.release(), getProgram(), xsink);
    }

    if (type == ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING) {
        ReferenceHolder<QoreListNode> flat(new QoreListNode(stringTypeInfo), xsink);
        for (int64_t i = 0; i < total_elements; ++i) {
            if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX string tensor output")) {
                return QoreValue();
            }
            flat->push(new QoreStringNode(tensor.GetStringTensorElement(static_cast<size_t>(i))), xsink);
        }
        ReferenceHolder<QoreBufferNode> string_buffer(
            new QoreBufferNode(QoreBufferElementType::String, false, *flat, xsink), xsink);
        if (*xsink) {
            return QoreValue();
        }
        ReferenceHolder<QoreTensor> qore_tensor(
            new QoreTensor(string_buffer.release(), std::move(shape)), xsink);
        return qore_ml_tensor_to_object(qore_tensor.release(), getProgram(), xsink);
    }

    ReferenceHolder<QoreBufferNode> buffer(QoreTensor::newBuffer(buffer_type, static_cast<uint64_t>(total_elements),
        "ONNX tensor output", xsink), xsink);
    if (!buffer) {
        return QoreValue();
    }
    switch (type) {
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
            const float* data = tensor.GetTensorData<float>();
            std::memcpy((*buffer)->getRawData(), data, sizeof(float) * static_cast<size_t>(total_elements));
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: {
            const double* data = tensor.GetTensorData<double>();
            std::memcpy((*buffer)->getRawData(), data, sizeof(double) * static_cast<size_t>(total_elements));
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
            const Ort::Float16_t* data = tensor.GetTensorData<Ort::Float16_t>();
            float* dst = static_cast<float*>((*buffer)->getRawData());
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX float16 tensor output")) {
                    return QoreValue();
                }
                dst[i] = data[i].ToFloat();
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: {
            const Ort::BFloat16_t* data = tensor.GetTensorData<Ort::BFloat16_t>();
            float* dst = static_cast<float*>((*buffer)->getRawData());
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX bfloat16 tensor output")) {
                    return QoreValue();
                }
                dst[i] = data[i].ToFloat();
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
            const int32_t* data = tensor.GetTensorData<int32_t>();
            std::memcpy((*buffer)->getRawData(), data, sizeof(int32_t) * static_cast<size_t>(total_elements));
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: {
            const uint32_t* data = tensor.GetTensorData<uint32_t>();
            int64_t* dst = static_cast<int64_t*>((*buffer)->getRawData());
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX uint32 tensor output")) {
                    return QoreValue();
                }
                dst[i] = static_cast<int64_t>(data[i]);
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: {
            const int16_t* data = tensor.GetTensorData<int16_t>();
            std::memcpy((*buffer)->getRawData(), data, sizeof(int16_t) * static_cast<size_t>(total_elements));
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: {
            const uint16_t* data = tensor.GetTensorData<uint16_t>();
            int64_t* dst = static_cast<int64_t*>((*buffer)->getRawData());
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX uint16 tensor output")) {
                    return QoreValue();
                }
                dst[i] = static_cast<int64_t>(data[i]);
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: {
            const int8_t* data = tensor.GetTensorData<int8_t>();
            std::memcpy((*buffer)->getRawData(), data, sizeof(int8_t) * static_cast<size_t>(total_elements));
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: {
            const uint8_t* data = tensor.GetTensorData<uint8_t>();
            int64_t* dst = static_cast<int64_t*>((*buffer)->getRawData());
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX uint8 tensor output")) {
                    return QoreValue();
                }
                dst[i] = static_cast<int64_t>(data[i]);
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
            const int64_t* data = tensor.GetTensorData<int64_t>();
            std::memcpy((*buffer)->getRawData(), data, sizeof(int64_t) * static_cast<size_t>(total_elements));
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: {
            const uint64_t* data = tensor.GetTensorData<uint64_t>();
            int64_t* dst = static_cast<int64_t*>((*buffer)->getRawData());
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX uint64 tensor output")) {
                    return QoreValue();
                }
                if (data[i] > static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "uint64 output tensor value %llu exceeds Qore ML::Tensor int64 range",
                        static_cast<unsigned long long>(data[i]));
                    return QoreValue();
                }
                dst[i] = static_cast<int64_t>(data[i]);
            }
            break;
        }
        case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
            const bool* data = tensor.GetTensorData<bool>();
            for (int64_t i = 0; i < total_elements; ++i) {
                if (i && !(i % 100) && qore_check_cancel(xsink, "converting ONNX bool tensor output")) {
                    return QoreValue();
                }
                (*buffer)->setEntry(static_cast<size_t>(i), data[i], xsink);
                if (*xsink) {
                    return QoreValue();
                }
            }
            break;
        }
        default:
            assert(false);
    }

    ReferenceHolder<QoreTensor> qore_tensor(
        new QoreTensor(buffer.release(), std::move(shape)), xsink);
    return qore_ml_tensor_to_object(qore_tensor.release(), getProgram(), xsink);
}

QoreHashNode* QoreOnnxModel::run(const QoreHashNode* inputs, ExceptionSink* xsink) {
    return run(inputs, nullptr, xsink);
}

QoreHashNode* QoreOnnxModel::run(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink) {
    return runImpl(inputs, false, output_names, xsink);
}

QoreHashNode* QoreOnnxModel::runTensors(const QoreHashNode* inputs, ExceptionSink* xsink) {
    return runTensors(inputs, nullptr, xsink);
}

QoreHashNode* QoreOnnxModel::runTensors(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink) {
    return runImpl(inputs, true, output_names, xsink);
}

QoreObject* QoreOnnxModel::createBinding(QoreProgram* pgm, ExceptionSink* xsink) {
    if (!session) {
        xsink->raiseException("ML-ONNX-ERROR", "model is not loaded");
        return nullptr;
    }
    ref();
    ReferenceHolder<QoreOnnxIoBinding> holder(new QoreOnnxIoBinding(this, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }
    return qore_ml_onnx_io_binding_to_object(holder.release(), pgm, xsink);
}

QoreHashNode* QoreOnnxModel::runBound(const QoreObject* binding_obj, const QoreObject* options_obj,
        bool return_tensors, ExceptionSink* xsink) {
    if (!session) {
        xsink->raiseException("ML-ONNX-ERROR", "model is not loaded");
        return nullptr;
    }
    QoreOnnxIoBinding* binding = static_cast<QoreOnnxIoBinding*>(
        binding_obj->getReferencedPrivateData(CID_ONNXIOBINDING, xsink));
    if (*xsink) {
        return nullptr;
    }
    ReferenceHolder<QoreOnnxIoBinding> binding_holder(binding, xsink);
    return binding->run(options_obj, return_tensors, xsink);
}

QoreStringNode* QoreOnnxModel::endProfiling(ExceptionSink* xsink) {
    if (!session) {
        xsink->raiseException("ML-ONNX-ERROR", "model is not loaded");
        return nullptr;
    }
    try {
        Ort::AllocatedStringPtr profile_file = session->EndProfilingAllocated(allocator);
        if (!profile_file || !profile_file.get() || !*profile_file.get()) {
            std::lock_guard<std::mutex> lock(stats_mutex);
            profiling_enabled = false;
            return nullptr;
        }
        std::string profile_path = profile_file.get();
        {
            std::lock_guard<std::mutex> lock(stats_mutex);
            last_profile_file = profile_path;
            profiling_enabled = false;
        }
        return new QoreStringNode(profile_path);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-PROFILING-ERROR",
            "failed to end ONNX Runtime profiling: %s", e.what());
        return nullptr;
    }
}

void QoreOnnxModel::recordInference(double elapsed_ms, uint64_t batch_items) {
    std::lock_guard<std::mutex> lock(stats_mutex);
    ++inference_run_count;
    inference_batch_items += batch_items;
    total_inference_ms += elapsed_ms;
    last_inference_ms = elapsed_ms;
    if (elapsed_ms > max_inference_ms) {
        max_inference_ms = elapsed_ms;
    }
}

QoreHashNode* QoreOnnxModel::getInferenceStats(ExceptionSink* xsink) const {
    uint64_t run_count;
    uint64_t batch_items;
    double total_ms;
    double last_ms;
    double max_ms;
    bool profiling_active;
    std::string profile_prefix;
    std::string profile_file;
    {
        std::lock_guard<std::mutex> lock(stats_mutex);
        run_count = inference_run_count;
        batch_items = inference_batch_items;
        total_ms = total_inference_ms;
        last_ms = last_inference_ms;
        max_ms = max_inference_ms;
        profiling_active = profiling_enabled;
        profile_prefix = profiling_file_prefix;
        profile_file = last_profile_file;
    }

    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("run_count", static_cast<int64_t>(run_count), xsink);
    rv->setKeyValue("batch_items", static_cast<int64_t>(batch_items), xsink);
    rv->setKeyValue("total_ms", total_ms, xsink);
    rv->setKeyValue("last_ms", last_ms, xsink);
    rv->setKeyValue("max_ms", max_ms, xsink);
    rv->setKeyValue("avg_ms", run_count ? total_ms / run_count : 0.0, xsink);
    rv->setKeyValue("profiling_enabled", profiling_active, xsink);
    rv->setKeyValue("profile_file_prefix", profile_prefix.empty()
        ? QoreValue() : QoreValue(new QoreStringNode(profile_prefix)), xsink);
    rv->setKeyValue("last_profile_file", profile_file.empty()
        ? QoreValue() : QoreValue(new QoreStringNode(profile_file)), xsink);

    // device-binding transfer counters: make host/device placement and materialization observable
    ReferenceHolder<QoreHashNode> db(new QoreHashNode(autoTypeInfo), xsink);
    db->setKeyValue("zero_copy_inputs",
        static_cast<int64_t>(db_zero_copy_inputs.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("host_fallback_inputs",
        static_cast<int64_t>(db_host_fallback_inputs.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("device_outputs",
        static_cast<int64_t>(db_device_outputs.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("host_outputs",
        static_cast<int64_t>(db_host_outputs.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("output_materializations",
        static_cast<int64_t>(db_output_materializations.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("host_to_device_transfers",
        static_cast<int64_t>(db_host_to_device_transfers.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("device_to_host_transfers",
        static_cast<int64_t>(db_device_to_host_transfers.load(std::memory_order_relaxed)), xsink);
    db->setKeyValue("provider_host_resolutions",
        static_cast<int64_t>(db_provider_host_resolutions.load(std::memory_order_relaxed)), xsink);
    rv->setKeyValue("device_binding", db.release(), xsink);

    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

void QoreOnnxModel::accumulateDeviceBindingCounters(DeviceBindingCounters& acc) const {
    acc.zero_copy_inputs += db_zero_copy_inputs.load(std::memory_order_relaxed);
    acc.host_fallback_inputs += db_host_fallback_inputs.load(std::memory_order_relaxed);
    acc.device_outputs += db_device_outputs.load(std::memory_order_relaxed);
    acc.host_outputs += db_host_outputs.load(std::memory_order_relaxed);
    acc.output_materializations += db_output_materializations.load(std::memory_order_relaxed);
    acc.host_to_device_transfers += db_host_to_device_transfers.load(std::memory_order_relaxed);
    acc.device_to_host_transfers += db_device_to_host_transfers.load(std::memory_order_relaxed);
    acc.provider_host_resolutions += db_provider_host_resolutions.load(std::memory_order_relaxed);
}

void QoreOnnxModel::resetInferenceStats() {
    std::lock_guard<std::mutex> lock(stats_mutex);
    inference_run_count = 0;
    inference_batch_items = 0;
    total_inference_ms = 0.0;
    last_inference_ms = 0.0;
    max_inference_ms = 0.0;
    db_zero_copy_inputs.store(0, std::memory_order_relaxed);
    db_host_fallback_inputs.store(0, std::memory_order_relaxed);
    db_device_outputs.store(0, std::memory_order_relaxed);
    db_host_outputs.store(0, std::memory_order_relaxed);
    db_output_materializations.store(0, std::memory_order_relaxed);
    db_host_to_device_transfers.store(0, std::memory_order_relaxed);
    db_device_to_host_transfers.store(0, std::memory_order_relaxed);
    db_provider_host_resolutions.store(0, std::memory_order_relaxed);
}

QoreHashNode* QoreOnnxModel::saveOptimized(const char* output_path, const QoreHashNode* config,
        bool ort_format, ExceptionSink* xsink) const {
    if (!output_path || !*output_path) {
        xsink->raiseException("ML-ONNX-ERROR",
            "optimized model output path must be a non-empty string");
        return nullptr;
    }

    bool effective_ort_format = ort_format || hasOrtSuffix(output_path)
        || configValueIsOrt(config, "save_model_format");
    ReferenceHolder<QoreHashNode> opt_config(buildOptimizationConfig(config, output_path,
        effective_ort_format, source_load_model_format.c_str(), xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    if (!source_model_path.empty()) {
        QoreOnnxModel optimizer(source_model_path.c_str(), *opt_config, xsink);
        if (*xsink) {
            return nullptr;
        }
        return makeOptimizationInfo(source_model_path.c_str(), output_path, effective_ort_format,
            optimizer, xsink);
    }

    if (!source_model_data.empty()) {
        QoreOnnxModel optimizer(source_model_data.data(), source_model_data.size(), *opt_config, xsink);
        if (*xsink) {
            return nullptr;
        }
        return makeOptimizationInfo(nullptr, output_path, effective_ort_format, optimizer, xsink);
    }

    xsink->raiseException("ML-ONNX-ERROR",
        "cannot save an optimized ONNX model because the original model source is not available");
    return nullptr;
}

QoreHashNode* qore_ml_onnx_optimize_model(const char* input_path, const char* output_path,
        const QoreHashNode* config, bool ort_format, ExceptionSink* xsink) {
    if (!input_path || !*input_path) {
        xsink->raiseException("ML-ONNX-ERROR",
            "input model path must be a non-empty string");
        return nullptr;
    }
    if (!output_path || !*output_path) {
        xsink->raiseException("ML-ONNX-ERROR",
            "optimized model output path must be a non-empty string");
        return nullptr;
    }

    bool effective_ort_format = ort_format || hasOrtSuffix(output_path)
        || configValueIsOrt(config, "save_model_format");
    ReferenceHolder<QoreHashNode> opt_config(buildOptimizationConfig(config, output_path,
        effective_ort_format, nullptr, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreOnnxModel optimizer(input_path, *opt_config, xsink);
    if (*xsink) {
        return nullptr;
    }

    return makeOptimizationInfo(input_path, output_path, effective_ort_format, optimizer, xsink);
}

int QoreOnnxModel::getBoundOutputs(Ort::IoBinding& binding,
        const std::vector<std::unique_ptr<OnnxBoundOrtValue>>& inputs,
        const std::vector<std::unique_ptr<OnnxOutputTarget>>& targets, std::vector<OnnxBoundOutput>& result,
        ExceptionSink* xsink) {
    try {
        std::vector<std::string> names = binding.GetOutputNames(allocator);
        std::vector<Ort::Value> values = binding.GetOutputValues(allocator);
        if (names.size() != values.size()) {
            xsink->raiseException("ML-ONNX-BINDING-ERROR",
                "ONNX Runtime returned %zu bound output names but %zu values",
                names.size(), values.size());
            return -1;
        }

        // the memory that belongs to inputs and to the Tensors that the caller bound
        std::vector<OnnxMemoryRange> caller_ranges;
        caller_ranges.reserve(inputs.size() + targets.size());
        for (const auto& in : inputs) {
            caller_ranges.emplace_back(in->value);
        }
        for (const auto& target : targets) {
            if (target->tensor) {
                caller_ranges.emplace_back(target->tensor->value);
            }
        }

        result.resize(values.size());
        for (size_t i = 0; i < values.size(); ++i) {
            OnnxBoundOutput& output = result[i];
            output.name = std::move(names[i]);
            output.value = std::move(values[i]);
            OnnxBoundOrtValue* tensor = nullptr;
            for (const auto& target : targets) {
                if (target->name == output.name) {
                    tensor = target->tensor.get();
                    break;
                }
            }
            OnnxMemoryRange range(output.value);
            if (!tensor) {
                output.copy_memory = range.overlapsAny(caller_ranges);
                continue;
            }
            // from here on the memory of the output is that of the bound Tensor
            if (fillBoundTensor(output, *tensor, xsink)) {
                return -1;
            }
            if (tensor->bound_by_restricted) {
                output.copy_memory = true;
            } else {
                output.bound_tensor = tensor->tensor_ref;
            }
        }
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "failed to collect bound ONNX outputs: %s", e.what());
        return -1;
    }
    return 0;
}

int QoreOnnxModel::fillBoundTensor(OnnxBoundOutput& output, OnnxBoundOrtValue& tensor,
        ExceptionSink* xsink) {
    auto info = output.value.GetTensorTypeAndShapeInfo();
    // both have the element type of the output of the model
    if (info.GetShape() != tensor.shape) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "output tensor '%s' has another shape than the Tensor bound to it", output.name.c_str());
        return -1;
    }
    // nothing to copy if the values are in the memory of the bound Tensor already: ONNX Runtime wrote them there, or
    // the Tensor has the memory of the input
    OnnxMemoryRange range(output.value);
    OnnxMemoryRange tensor_range(tensor.value);
    if (range.begin == tensor_range.begin && range.end == tensor_range.end) {
        return 0;
    }
    QoreBufferDeviceInfo dev;
    if (ortValueToDeviceInfo(output.value, dev)) {
        xsink->raiseException("ML-ONNX-DEVICE-BINDING-ERROR",
            "output '%s' is one of the model's inputs in the memory of a '%s' device, which cannot be copied to the "
            "Tensor bound to it", output.name.c_str(), qore_buffer_device_kind_name(dev.kind));
        return -1;
    }
    // the bound Tensor and the input can be views of the same memory that overlap: after the copy, the values are those
    // of the bound Tensor only
    ONNXTensorElementDataType type = info.GetElementType();
    size_t size = onnxElementByteSize(type) * info.GetElementCount();
    void* data = tensor.value.GetTensorMutableRawData();
    std::memmove(data, output.value.GetTensorRawData(), size);
    output.value = Ort::Value::CreateTensor(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault), data,
        size, tensor.shape.data(), tensor.shape.size(), type);
    return 0;
}

QoreHashNode* QoreOnnxModel::convertBoundOutputs(std::vector<OnnxBoundOutput>& outputs, bool return_tensors,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < outputs.size(); ++i) {
        if (i && !(i % 100) && qore_check_cancel(xsink, "converting bound ONNX outputs")) {
            return nullptr;
        }
        OnnxBoundOutput& output = outputs[i];
        QoreValue out_val;
        if (return_tensors) {
            out_val = convertOutputTensorToTensor(output.name.c_str(), std::move(output.value), output.copy_memory,
                output.bound_tensor, xsink);
        } else {
            out_val = convertOutputTensor(output.value, xsink);
        }
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue(output.name.c_str(), out_val, xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return rv.release();
}

QoreOnnxIoBinding::QoreOnnxIoBinding(QoreOnnxModel* n_model, ExceptionSink* xsink)
        : model(n_model) {
    try {
        binding = std::make_unique<Ort::IoBinding>(*model->session);
    } catch (const Ort::Exception& e) {
        model->deref(xsink);
        model = nullptr;
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "failed to create ONNX Runtime I/O binding: %s", e.what());
    }
}

QoreOnnxIoBinding::~QoreOnnxIoBinding() {
    if (model) {
        ExceptionSink xsink;
        model->deref(&xsink);
    }
}

QoreOnnxRunOptions* QoreOnnxIoBinding::getRunOptions(const QoreObject* options_obj,
        ExceptionSink* xsink) const {
    if (!options_obj) {
        return nullptr;
    }
    return static_cast<QoreOnnxRunOptions*>(
        options_obj->getReferencedPrivateData(CID_ONNXRUNOPTIONS, xsink));
}

void QoreOnnxIoBinding::bindInput(const char* name, QoreValue value, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    bindInputUnlocked(name, value, xsink);
}

void QoreOnnxIoBinding::bindInputUnlocked(const char* name, QoreValue value, ExceptionSink* xsink) {
    const TensorMeta* meta = model->findInputMeta(name);
    if (!meta) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "unknown ONNX input tensor '%s'", name);
        return;
    }

    std::unique_ptr<OnnxBoundOrtValue> bound = model->prepareInputValue(*meta, value, xsink);
    if (*xsink) {
        return;
    }
    // the memory of a bound value must be held here: no allocation can fail after the value is bound
    std::string bound_name(name);
    bound_input_names.reserve(bound_input_names.size() + 1);
    bound_inputs.reserve(bound_inputs.size() + 1);
    try {
        binding->BindInput(name, bound->value);
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "failed to bind ONNX input tensor '%s': %s", name, e.what());
        return;
    }

    bound_input_names.push_back(std::move(bound_name));
    bound_inputs.push_back(std::move(bound));
}

void QoreOnnxIoBinding::bindInputs(const QoreHashNode* inputs, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    // the new inputs replace the bound inputs only when each of them can be bound: they are prepared first, and the
    // bound inputs are kept when an input is refused
    std::vector<std::unique_ptr<OnnxBoundOrtValue>> n_inputs;
    std::vector<std::string> n_names;
    n_inputs.reserve(model->input_meta.size());
    n_names.reserve(model->input_meta.size());
    for (const auto& meta : model->input_meta) {
        QoreValue val = inputs->getKeyValue(meta.name.c_str());
        if (val.isNullOrNothing()) {
            xsink->raiseException("ML-ONNX-BINDING-ERROR",
                "missing required input tensor '%s'", meta.name.c_str());
            return;
        }
        std::unique_ptr<OnnxBoundOrtValue> bound = model->prepareInputValue(meta, val, xsink);
        if (*xsink) {
            return;
        }
        n_inputs.push_back(std::move(bound));
        n_names.push_back(meta.name);
    }

    // on any failure, the bound inputs are bound again, in the order in which they were bound, before the new values
    // are released; if that fails too, no input is left bound
    auto restore = [this]() {
        try {
            binding->ClearBoundInputs();
            for (size_t j = 0; j < bound_inputs.size(); ++j) {
                binding->BindInput(bound_input_names[j].c_str(), bound_inputs[j]->value);
            }
        } catch (...) {
            clearInputsUnlocked();
        }
    };
    size_t i = 0;
    try {
        binding->ClearBoundInputs();
        for (; i < n_inputs.size(); ++i) {
            binding->BindInput(n_names[i].c_str(), n_inputs[i]->value);
        }
    } catch (const Ort::Exception& e) {
        restore();
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "failed to bind ONNX input tensor '%s': %s", i < n_names.size() ? n_names[i].c_str() : "",
            e.what());
        return;
    } catch (...) {
        restore();
        throw;
    }
    // moving the vectors cannot fail
    bound_inputs = std::move(n_inputs);
    bound_input_names = std::move(n_names);
}

void QoreOnnxIoBinding::bindOutput(const char* name, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    bindOutputUnlocked(name, xsink);
}

void QoreOnnxIoBinding::bindOutputUnlocked(const char* name, ExceptionSink* xsink) {
    const TensorMeta* meta = model->findOutputMeta(name);
    if (!meta) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "unknown ONNX output tensor '%s'", name);
        return;
    }
    bindTarget(std::make_unique<OnnxOutputTarget>(name,
        Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault)), nullptr, xsink);
}

int QoreOnnxIoBinding::bindTarget(std::unique_ptr<OnnxOutputTarget> target, const QoreBufferDeviceInfo* dev,
        ExceptionSink* xsink) {
    // the target must be held here: no allocation can fail after it is bound
    output_targets.reserve(output_targets.size() + 1);
    try {
        target->bind(*binding);
    } catch (const Ort::Exception& e) {
        if (dev) {
            xsink->raiseException("ML-ONNX-BINDING-ERROR",
                "failed to bind ONNX output tensor '%s' to %s device %lld: %s", target->name.c_str(),
                qore_buffer_device_kind_name(dev->kind), (long long)dev->device_id, e.what());
        } else {
            xsink->raiseException("ML-ONNX-BINDING-ERROR",
                "failed to bind ONNX output tensor '%s': %s", target->name.c_str(), e.what());
        }
        return -1;
    }
    // an output is bound to its last target only
    for (auto& t : output_targets) {
        if (t->name == target->name) {
            t = std::move(target);
            return 0;
        }
    }
    output_targets.push_back(std::move(target));
    return 0;
}

void QoreOnnxIoBinding::bindOutputs(ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    clearOutputsUnlocked();
    for (const auto& meta : model->output_meta) {
        bindOutputUnlocked(meta.name.c_str(), xsink);
        if (*xsink) {
            // no output is left bound: a binding never runs with part of a set of outputs
            clearOutputsUnlocked();
            return;
        }
    }
}

void QoreOnnxIoBinding::bindOutputDevice(const char* name, const QoreHashNode* device,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    if (bindOutputDeviceUnlocked(name, device, xsink) && !*xsink) {
        // the output is bound to host in place of the provider's opaque memory
        model->db_provider_host_resolutions.fetch_add(1, std::memory_order_relaxed);
    }
}

bool QoreOnnxIoBinding::bindOutputDeviceUnlocked(const char* name, const QoreHashNode* device,
        ExceptionSink* xsink) {
    const TensorMeta* meta = model->findOutputMeta(name);
    if (!meta) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "unknown ONNX output tensor '%s'", name);
        return false;
    }

    QoreBufferDeviceInfo dev;
    bool provider_host;
    bool use_device = model->resolveOutputDeviceInfo(device, dev, provider_host, xsink);
    if (*xsink) {
        return false;
    }
    if (!use_device) {
        // policy/host-fallback selected CPU output memory
        bindOutputUnlocked(name, xsink);
        return provider_host && !*xsink;
    }

    Ort::MemoryInfo mem_info = makeOrtMemoryInfo(&dev, xsink);
    if (*xsink) {
        return false;
    }
    bindTarget(std::make_unique<OnnxOutputTarget>(name, std::move(mem_info)), &dev, xsink);
    return false;
}

void QoreOnnxIoBinding::bindOutputsDevice(const QoreHashNode* device, ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    // the device is checked before the bound outputs are replaced, so that a device that is refused leaves them;
    // this check binds no output, so it counts no provider host resolution
    QoreBufferDeviceInfo dev;
    bool provider_host;
    bool use_device = model->resolveOutputDeviceInfo(device, dev, provider_host, xsink);
    if (*xsink) {
        return;
    }
    if (use_device) {
        Ort::MemoryInfo mem_info = makeOrtMemoryInfo(&dev, xsink);
        if (*xsink) {
            return;
        }
    }
    clearOutputsUnlocked();
    uint64_t provider_host_resolutions = 0;
    for (const auto& meta : model->output_meta) {
        if (bindOutputDeviceUnlocked(meta.name.c_str(), device, xsink)) {
            ++provider_host_resolutions;
        }
        if (*xsink) {
            // no output is left bound: a binding never runs with part of a set of outputs, and the outputs
            // unbound again count no provider host resolution
            clearOutputsUnlocked();
            return;
        }
    }
    // one resolution for each output bound to host in place of the provider's opaque memory
    if (provider_host_resolutions) {
        model->db_provider_host_resolutions.fetch_add(provider_host_resolutions, std::memory_order_relaxed);
    }
}

void QoreOnnxIoBinding::bindOutputTensor(const char* name, const QoreObject* tensor_obj,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    bindOutputTensorUnlocked(name, tensor_obj, xsink);
}

void QoreOnnxIoBinding::bindOutputTensorUnlocked(const char* name, const QoreObject* tensor_obj,
        ExceptionSink* xsink) {
    const TensorMeta* meta = model->findOutputMeta(name);
    if (!meta) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "unknown ONNX output tensor '%s'", name);
        return;
    }

    std::unique_ptr<OnnxBoundOrtValue> bound = model->prepareOutputTensorValue(*meta, tensor_obj, xsink);
    if (*xsink) {
        return;
    }
    bound->bound_by_restricted = !qore_caller_creates_shared_objects();
    bindTarget(std::make_unique<OnnxOutputTarget>(name, std::move(bound)), nullptr, xsink);
}

void QoreOnnxIoBinding::clearInputs() {
    std::lock_guard<std::mutex> lock(mutex);
    clearInputsUnlocked();
}

void QoreOnnxIoBinding::clearInputsUnlocked() {
    if (binding) {
        binding->ClearBoundInputs();
    }
    bound_inputs.clear();
    bound_input_names.clear();
}

void QoreOnnxIoBinding::clearOutputs() {
    std::lock_guard<std::mutex> lock(mutex);
    clearOutputsUnlocked();
}

void QoreOnnxIoBinding::clearOutputsUnlocked() {
    if (binding) {
        binding->ClearBoundOutputs();
    }
    output_targets.clear();
}

QoreHashNode* QoreOnnxIoBinding::run(const QoreObject* options_obj, bool return_tensors,
        ExceptionSink* xsink) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!model || !model->session) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "the ONNX model for this binding is not loaded");
        return nullptr;
    }
    if (bound_input_names.empty()) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "cannot run ONNX binding without bound inputs");
        return nullptr;
    }
    if (output_targets.empty()) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "cannot run ONNX binding without bound outputs");
        return nullptr;
    }

    // if an output cannot be bound again, no output is left bound.  Declared before the pins, which use the bound
    // Tensors until they end
    bool clear_outputs = false;
    ON_BLOCK_EXIT([this, &clear_outputs]() {
        if (clear_outputs) {
            clearOutputsUnlocked();
        }
    });

    // Re-check the output tensors that a restricted caller bound, whoever runs the binding (closes bind -> share ->
    // run TOCTOU; qore#9576), and pin their storage for the run: a buffer that another object holds is refused, and no
    // reference to the buffer is handed out until the run ends
    StorageWritePins storage_pins;
    for (const auto& target : output_targets) {
        const OnnxBoundOrtValue* out = target->tensor.get();
        if (out && out->bound_by_restricted && out->tensor_ref) {
            if (out->tensor_ref->isSharedOrBackedByShared(nullptr)) {
                xsink->raiseException("SHARED-OBJECT-ERROR",
                    "cannot write ONNX output into a shared Tensor or a Tensor backed by shared storage");
                return nullptr;
            }
            if (storage_pins.pin(out->tensor_ref->getBuffer())) {
                xsink->raiseException("SHARED-OBJECT-ERROR",
                    "cannot write ONNX output into a Tensor whose buffer another object holds");
                return nullptr;
            }
        }
    }

    ReferenceHolder<QoreOnnxRunOptions> options_holder(xsink);
    QoreOnnxRunOptions* qore_options = getRunOptions(options_obj, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (qore_options) {
        options_holder = qore_options;
    }

    auto start = SteadyClock::now();
    // ONNX Runtime keeps the outputs of a run in the binding and writes the outputs of the next run into them; each
    // output is bound again before the run, so that the run leaves the results of earlier runs alone
    clear_outputs = true;
    try {
        for (const auto& target : output_targets) {
            target->bind(*binding);
        }
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-BINDING-ERROR",
            "failed to bind the ONNX outputs for the run; no output is left bound: %s", e.what());
        return nullptr;
    }
    clear_outputs = false;
    try {
        if (qore_options) {
            model->session->Run(qore_options->options, *binding);
        } else {
            model->session->Run(Ort::RunOptions{nullptr}, *binding);
        }
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
            "bound inference failed: %s", e.what());
        return nullptr;
    }

    std::vector<OnnxBoundOutput> outputs;
    if (model->getBoundOutputs(*binding, bound_inputs, output_targets, outputs, xsink)) {
        return nullptr;
    }
    QoreHashNode* rv = model->convertBoundOutputs(outputs, return_tensors, xsink);
    if (!*xsink) {
        model->recordInference(elapsedMilliseconds(start), 1);
    }
    return rv;
}

QoreListNode* QoreOnnxIoBinding::getBoundInputNames(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lock(mutex);
    return stringVectorToList(bound_input_names, xsink);
}

QoreListNode* QoreOnnxIoBinding::getBoundOutputNames(ExceptionSink* xsink) const {
    std::lock_guard<std::mutex> lock(mutex);
    std::vector<std::string> names;
    names.reserve(output_targets.size());
    for (const auto& target : output_targets) {
        names.push_back(target->name);
    }
    return stringVectorToList(names, xsink);
}

QoreHashNode* QoreOnnxModel::runImpl(const QoreHashNode* inputs, bool return_tensors,
        const QoreListNode* requested_output_names, ExceptionSink* xsink) {
    if (!session) {
        xsink->raiseException("ML-ONNX-ERROR", "model is not loaded");
        return nullptr;
    }
    auto start = SteadyClock::now();

    // Build input tensor names and values
    std::vector<const char*> input_names;
    std::vector<Ort::Value> input_tensors;

    // We need to keep the data buffers alive until after Run() and the conversion of the outputs, which can be inputs
    HeldTensors held_tensors;
    std::vector<std::unique_ptr<std::vector<float>>> float_buffers;
    std::vector<std::unique_ptr<std::vector<double>>> double_buffers;
    std::vector<std::unique_ptr<std::vector<Ort::Float16_t>>> float16_buffers;
    std::vector<std::unique_ptr<std::vector<Ort::BFloat16_t>>> bfloat16_buffers;
    std::vector<std::unique_ptr<std::vector<int8_t>>> int8_buffers;
    std::vector<std::unique_ptr<std::vector<int16_t>>> int16_buffers;
    std::vector<std::unique_ptr<std::vector<int32_t>>> int32_buffers;
    std::vector<std::unique_ptr<std::vector<int64_t>>> int64_buffers;
    std::vector<std::unique_ptr<std::vector<uint8_t>>> uint8_buffers;
    std::vector<std::unique_ptr<std::vector<uint16_t>>> uint16_buffers;
    std::vector<std::unique_ptr<std::vector<uint32_t>>> uint32_buffers;
    std::vector<std::unique_ptr<std::vector<uint64_t>>> uint64_buffers;
    std::vector<std::unique_ptr<std::vector<uint8_t>>> bool_buffers;

    for (const auto& meta : input_meta) {
        input_names.push_back(meta.name.c_str());

        // Find the input value in the hash
        QoreValue val = inputs->getKeyValue(meta.name.c_str());
        if (val.isNullOrNothing()) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "missing required input tensor '%s'", meta.name.c_str());
            return nullptr;
        }

        const QoreBufferNode* direct_buffer = nullptr;
        std::vector<int64_t> direct_shape;
        ReferenceHolder<QoreTensor> tensor_holder(xsink);

        if (isTensorObject(val)) {
            QoreObject* obj = val.get<QoreObject>();
            tensor_holder = static_cast<QoreTensor*>(obj->getReferencedPrivateData(CID_TENSOR, xsink));
            if (*xsink) {
                return nullptr;
            }
            held_tensors.hold(*tensor_holder);
            direct_buffer = (*tensor_holder)->getBuffer();
            direct_shape = (*tensor_holder)->getShape();

            if (meta.shape.size() != direct_shape.size()) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': model expects rank %zu, ML::Tensor has rank %zu",
                    meta.name.c_str(), meta.shape.size(), direct_shape.size());
                return nullptr;
            }
            for (size_t i = 0; i < meta.shape.size(); ++i) {
                if (meta.shape[i] > 0 && meta.shape[i] != direct_shape[i]) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': model expects dimension %zu to be " QLLD ", ML::Tensor has " QLLD,
                        meta.name.c_str(), i, (int64)(meta.shape[i]), (int64)(direct_shape[i]));
                    return nullptr;
                }
            }
        } else if (val.getType() == NT_BUFFER) {
            direct_buffer = val.get<const QoreBufferNode>();
            // the shape of a flat buffer is the model's, with a dynamic dimension given by the number of elements
            if (resolveFlatBufferShape(meta, direct_buffer->size(), direct_shape, xsink)) {
                return nullptr;
            }
        }

        if (direct_buffer) {
            if (direct_buffer->hasNullableElements()) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': nullable buffer elements cannot be passed to ONNX Runtime; impute or filter "
                    "missing values first",
                    meta.name.c_str());
                return nullptr;
            }
            QoreBufferElementType expected = onnxTypeToBufferElementType(meta.element_type);
            if (direct_buffer->ensureHostStorage(xsink)) {
                return nullptr;
            }

            int64_t total_elements = tensorShapeElementCount(direct_shape, xsink);
            if (*xsink) {
                return nullptr;
            }
            if (total_elements != static_cast<int64_t>(direct_buffer->size())) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': shape expects " QLLD " elements, got %zu",
                    meta.name.c_str(), (int64)total_elements, direct_buffer->size());
                return nullptr;
            }

            Ort::MemoryInfo mem_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
            if (expected == QoreBufferElementType::Invalid) {
                switch (meta.element_type) {
                    case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
                        auto buf = std::make_unique<std::vector<Ort::Float16_t>>();
                        if (bufferToFloat16Vector(*direct_buffer, *buf, xsink)) {
                            return nullptr;
                        }
                        input_tensors.push_back(Ort::Value::CreateTensor<Ort::Float16_t>(mem_info,
                            buf->data(), buf->size(), direct_shape.data(), direct_shape.size()));
                        float16_buffers.push_back(std::move(buf));
                        break;
                    }
                    case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: {
                        auto buf = std::make_unique<std::vector<Ort::BFloat16_t>>();
                        if (bufferToBFloat16Vector(*direct_buffer, *buf, xsink)) {
                            return nullptr;
                        }
                        input_tensors.push_back(Ort::Value::CreateTensor<Ort::BFloat16_t>(mem_info,
                            buf->data(), buf->size(), direct_shape.data(), direct_shape.size()));
                        bfloat16_buffers.push_back(std::move(buf));
                        break;
                    }
                    case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: {
                        auto buf = std::make_unique<std::vector<uint8_t>>();
                        if (bufferToUnsignedVector(*direct_buffer, *buf, std::numeric_limits<uint8_t>::max(),
                                "uint8", xsink)) {
                            return nullptr;
                        }
                        input_tensors.push_back(Ort::Value::CreateTensor<uint8_t>(mem_info,
                            buf->data(), buf->size(), direct_shape.data(), direct_shape.size()));
                        uint8_buffers.push_back(std::move(buf));
                        break;
                    }
                    case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: {
                        auto buf = std::make_unique<std::vector<uint16_t>>();
                        if (bufferToUnsignedVector(*direct_buffer, *buf, std::numeric_limits<uint16_t>::max(),
                                "uint16", xsink)) {
                            return nullptr;
                        }
                        input_tensors.push_back(Ort::Value::CreateTensor<uint16_t>(mem_info,
                            buf->data(), buf->size(), direct_shape.data(), direct_shape.size()));
                        uint16_buffers.push_back(std::move(buf));
                        break;
                    }
                    case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: {
                        auto buf = std::make_unique<std::vector<uint32_t>>();
                        if (bufferToUnsignedVector(*direct_buffer, *buf, std::numeric_limits<uint32_t>::max(),
                                "uint32", xsink)) {
                            return nullptr;
                        }
                        input_tensors.push_back(Ort::Value::CreateTensor<uint32_t>(mem_info,
                            buf->data(), buf->size(), direct_shape.data(), direct_shape.size()));
                        uint32_buffers.push_back(std::move(buf));
                        break;
                    }
                    case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: {
                        auto buf = std::make_unique<std::vector<uint64_t>>();
                        if (bufferToUnsignedVector(*direct_buffer, *buf, std::numeric_limits<uint64_t>::max(),
                                "uint64", xsink)) {
                            return nullptr;
                        }
                        input_tensors.push_back(Ort::Value::CreateTensor<uint64_t>(mem_info,
                            buf->data(), buf->size(), direct_shape.data(), direct_shape.size()));
                        uint64_buffers.push_back(std::move(buf));
                        break;
                    }
                    default:
                        xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                            "input tensor '%s': model expects unsupported ONNX type '%s'",
                            meta.name.c_str(), elementTypeToString(meta.element_type));
                        return nullptr;
                }
                continue;
            }
            if (direct_buffer->getElementType() != expected) {
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "input tensor '%s': model expects ONNX type '%s', but input buffer has type '%s'",
                    meta.name.c_str(), elementTypeToString(meta.element_type),
                    qore_buffer_element_type_name(direct_buffer->getElementType()));
                return nullptr;
            }
            switch (meta.element_type) {
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT:
                    input_tensors.push_back(Ort::Value::CreateTensor<float>(mem_info,
                        const_cast<float*>(static_cast<const float*>(direct_buffer->getRawData())),
                        direct_buffer->size(), direct_shape.data(), direct_shape.size()));
                    break;
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE:
                    input_tensors.push_back(Ort::Value::CreateTensor<double>(mem_info,
                        const_cast<double*>(static_cast<const double*>(direct_buffer->getRawData())),
                        direct_buffer->size(), direct_shape.data(), direct_shape.size()));
                    break;
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING: {
                    std::vector<std::string> strings;
                    strings.reserve(direct_buffer->size());
                    for (size_t i = 0; i < direct_buffer->size(); ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "converting string tensor input")) {
                            return nullptr;
                        }
                        ValueHolder entry(direct_buffer->getReferencedEntry(i, xsink), xsink);
                        if (*xsink) {
                            return nullptr;
                        }
                        if (entry->getType() != NT_STRING) {
                            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                                "input tensor '%s': string buffer element %zu has type '%s'; expected string",
                                meta.name.c_str(), i, entry->getFullTypeName());
                            return nullptr;
                        }
                        QoreStringValueHelper str(*entry);
                        strings.push_back(mlStdString(**str));
                    }
                    Ort::Value string_tensor{nullptr};
                    if (makeOrtStringTensor(allocator, direct_shape, strings, meta.name, string_tensor, xsink)) {
                        return nullptr;
                    }
                    input_tensors.push_back(std::move(string_tensor));
                    break;
                }
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8:
                    input_tensors.push_back(Ort::Value::CreateTensor<int8_t>(mem_info,
                        const_cast<int8_t*>(static_cast<const int8_t*>(direct_buffer->getRawData())),
                        direct_buffer->size(), direct_shape.data(), direct_shape.size()));
                    break;
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16:
                    input_tensors.push_back(Ort::Value::CreateTensor<int16_t>(mem_info,
                        const_cast<int16_t*>(static_cast<const int16_t*>(direct_buffer->getRawData())),
                        direct_buffer->size(), direct_shape.data(), direct_shape.size()));
                    break;
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32:
                    input_tensors.push_back(Ort::Value::CreateTensor<int32_t>(mem_info,
                        const_cast<int32_t*>(static_cast<const int32_t*>(direct_buffer->getRawData())),
                        direct_buffer->size(), direct_shape.data(), direct_shape.size()));
                    break;
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64:
                    input_tensors.push_back(Ort::Value::CreateTensor<int64_t>(mem_info,
                        const_cast<int64_t*>(static_cast<const int64_t*>(direct_buffer->getRawData())),
                        direct_buffer->size(), direct_shape.data(), direct_shape.size()));
                    break;
                case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
                    auto buf = std::make_unique<std::vector<uint8_t>>();
                    buf->reserve(direct_buffer->size());
                    for (size_t i = 0; i < direct_buffer->size(); ++i) {
                        if (i && !(i % 100) && qore_check_cancel(xsink, "converting bool tensor input")) {
                            return nullptr;
                        }
                        buf->push_back(direct_buffer->getReferencedEntry(i, xsink).getAsBool() ? 1 : 0);
                        if (*xsink) {
                            return nullptr;
                        }
                    }
                    input_tensors.push_back(Ort::Value::CreateTensor<bool>(mem_info,
                        reinterpret_cast<bool*>(buf->data()), buf->size(), direct_shape.data(), direct_shape.size()));
                    bool_buffers.push_back(std::move(buf));
                    break;
                }
                default:
                    assert(false);
            }
            continue;
        }

        // Infer shape
        std::vector<int64_t> shape = inferShape(val, meta, xsink);
        if (*xsink) {
            return nullptr;
        }

        int64_t total_elements = tensorShapeElementCount(shape, xsink);
        if (*xsink) {
            return nullptr;
        }

        Ort::MemoryInfo mem_info = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator,
            OrtMemTypeDefault);

        switch (meta.element_type) {
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT: {
                auto buf = std::make_unique<std::vector<float>>();
                flattenToFloats(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<float>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                float_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE: {
                auto buf = std::make_unique<std::vector<double>>();
                flattenToDoubles(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<double>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                double_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT16: {
                auto buf = std::make_unique<std::vector<Ort::Float16_t>>();
                flattenToFloat16(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<Ort::Float16_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                float16_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BFLOAT16: {
                auto buf = std::make_unique<std::vector<Ort::BFloat16_t>>();
                flattenToBFloat16(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<Ort::BFloat16_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                bfloat16_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT8: {
                auto buf = std::make_unique<std::vector<int8_t>>();
                flattenToInt8(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<int8_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                int8_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT8: {
                auto buf = std::make_unique<std::vector<uint8_t>>();
                flattenToUInt8(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<uint8_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                uint8_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT16: {
                auto buf = std::make_unique<std::vector<int16_t>>();
                flattenToInt16(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<int16_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                int16_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT16: {
                auto buf = std::make_unique<std::vector<uint16_t>>();
                flattenToUInt16(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<uint16_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                uint16_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT32: {
                auto buf = std::make_unique<std::vector<int32_t>>();
                flattenToInt32(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<int32_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                int32_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT32: {
                auto buf = std::make_unique<std::vector<uint32_t>>();
                flattenToUInt32(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<uint32_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                uint32_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_INT64: {
                auto buf = std::make_unique<std::vector<int64_t>>();
                flattenToInt64(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<int64_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                int64_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_UINT64: {
                auto buf = std::make_unique<std::vector<uint64_t>>();
                flattenToUInt64(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<uint64_t>(mem_info, buf->data(), buf->size(),
                        shape.data(), shape.size()));
                uint64_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_BOOL: {
                auto buf = std::make_unique<std::vector<uint8_t>>();
                flattenToBools(val, *buf, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)buf->size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, buf->size());
                    return nullptr;
                }
                input_tensors.push_back(
                    Ort::Value::CreateTensor<bool>(mem_info, reinterpret_cast<bool*>(buf->data()), buf->size(),
                        shape.data(), shape.size()));
                bool_buffers.push_back(std::move(buf));
                break;
            }
            case ONNX_TENSOR_ELEMENT_DATA_TYPE_STRING: {
                std::vector<std::string> strings;
                flattenToStrings(val, strings, xsink);
                if (*xsink) {
                    return nullptr;
                }
                if ((int64_t)strings.size() != total_elements) {
                    xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                        "input tensor '%s': expected %lld elements, got %zu",
                        meta.name.c_str(), (long long)total_elements, strings.size());
                    return nullptr;
                }
                Ort::Value string_tensor{nullptr};
                if (makeOrtStringTensor(allocator, shape, strings, meta.name, string_tensor, xsink)) {
                    return nullptr;
                }
                input_tensors.push_back(std::move(string_tensor));
                break;
            }
            default:
                xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                    "unsupported input tensor type '%s' for tensor '%s'",
                    elementTypeToString(meta.element_type), meta.name.c_str());
                return nullptr;
        }
    }

    // Build output names
    std::vector<const TensorMeta*> selected_outputs = selectOutputMeta(requested_output_names, xsink);
    if (*xsink) {
        return nullptr;
    }
    std::vector<const char*> output_names;
    output_names.reserve(selected_outputs.size());
    for (const TensorMeta* meta : selected_outputs) {
        output_names.push_back(meta->name.c_str());
    }

    // Run inference
    std::vector<Ort::Value> output_tensors;
    std::vector<bool> input_memory;
    try {
        output_tensors = session->Run(Ort::RunOptions{nullptr},
            input_names.data(), input_tensors.data(), input_names.size(),
            output_names.data(), output_names.size());
        // an output that is an input of the model has the memory of the input
        input_memory.resize(output_tensors.size(), false);
        if (return_tensors) {
            std::vector<OnnxMemoryRange> input_ranges;
            input_ranges.reserve(input_tensors.size());
            for (const auto& in : input_tensors) {
                input_ranges.emplace_back(in);
            }
            for (size_t i = 0; i < output_tensors.size(); ++i) {
                input_memory[i] = OnnxMemoryRange(output_tensors[i]).overlapsAny(input_ranges);
            }
        }
    } catch (const Ort::Exception& e) {
        xsink->raiseException("ML-ONNX-INFERENCE-ERROR", "inference failed: %s", e.what());
        return nullptr;
    }

    // Convert outputs to Qore hash (values can be any type: scalars, lists, etc.)
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < output_tensors.size(); ++i) {
        QoreValue out_val;
        if (return_tensors) {
            out_val = convertOutputTensorToTensor(selected_outputs[i]->name.c_str(), std::move(output_tensors[i]),
                input_memory[i], nullptr, xsink);
        } else {
            out_val = convertOutputTensor(output_tensors[i], xsink);
        }
        if (*xsink) {
            return nullptr;
        }
        rv->setKeyValue(selected_outputs[i]->name.c_str(), out_val, xsink);
        if (*xsink) {
            return nullptr;
        }
    }

    recordInference(elapsedMilliseconds(start), 1);
    return rv.release();
}

QoreListNode* QoreOnnxModel::runBatch(const QoreListNode* batch, ExceptionSink* xsink) {
    return runBatch(batch, nullptr, xsink);
}

QoreListNode* QoreOnnxModel::runBatch(const QoreListNode* batch, const QoreListNode* output_names,
        ExceptionSink* xsink) {
    if (!session) {
        xsink->raiseException("ML-ONNX-ERROR", "model is not loaded");
        return nullptr;
    }

    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    for (size_t i = 0; i < batch->size(); ++i) {
        QoreValue entry = batch->retrieveEntry(i);
        if (entry.getType() != NT_HASH) {
            xsink->raiseException("ML-ONNX-INFERENCE-ERROR",
                "batch element %zu is not a hash", i);
            return nullptr;
        }
        QoreHashNode* result = run(entry.get<const QoreHashNode>(), output_names, xsink);
        if (*xsink) {
            return nullptr;
        }
        rv->push(result, xsink);
    }
    return rv.release();
}

QoreOnnxSessionPool::AsyncRequest::AsyncRequest(const QoreHashNode* inputs,
        const QoreListNode* output_names, QorePromise* promise)
        : payload(inputs->hashRefSelf()),
        output_names(output_names ? QoreValue(output_names->listRefSelf()) : QoreValue()),
        output_signature(makeOutputNamesSignature(output_names)),
        promise(promise) {
    promise->ref();
}

QoreOnnxSessionPool::AsyncRequest::~AsyncRequest() {
    ExceptionSink xsink;
    payload.discard(&xsink);
    output_names.discard(&xsink);
    promise->deref(&xsink);
}

QoreOnnxSessionPool::SingleAsyncParams::SingleAsyncParams(QoreOnnxSessionPool* pool,
        QoreValue payload, QoreValue output_names, QorePromise* promise, AsyncOp op)
        : pool(pool), payload(payload), output_names(output_names), promise(promise), op(op) {
    pool->ref();
    promise->ref();
}

QoreOnnxSessionPool::SingleAsyncParams::~SingleAsyncParams() {
    ExceptionSink xsink;
    payload.discard(&xsink);
    output_names.discard(&xsink);
    promise->deref(&xsink);
    pool->deref(&xsink);
}

QoreOnnxSessionPool::Lease::~Lease() {
    pool.release(index);
}

QoreOnnxSessionPool::~QoreOnnxSessionPool() {
    std::deque<std::unique_ptr<AsyncRequest>> requests;
    {
        std::lock_guard<std::mutex> lock(async_mutex);
        requests.swap(async_requests);
    }

    for (auto& request : requests) {
        ExceptionSink psink;
        request->promise->setError("ML-ONNX-POOL-ERROR",
            "OnnxSessionPool was destroyed before the async request could run", QoreValue(), &psink);
        if (psink) {
            psink.clear();
        }
    }
}

QoreOnnxSessionPool::QoreOnnxSessionPool(const char* model_path,
        const QoreHashNode* session_config, const QoreHashNode* pool_options,
        ExceptionSink* xsink) {
    parsePoolOptions(pool_options, xsink);
    if (*xsink) {
        return;
    }

    size_t session_count = static_cast<size_t>(max_sessions);
    sessions.reserve(session_count);
    in_use.resize(session_count, false);
    for (size_t i = 0; i < session_count; ++i) {
        if (i && (i % 100) == 0 && qore_check_cancel(xsink, "OnnxSessionPool constructor")) {
            return;
        }
        std::unique_ptr<QoreOnnxModel> session(
            session_config
                ? new QoreOnnxModel(model_path, session_config, xsink)
                : new QoreOnnxModel(model_path, xsink));
        if (*xsink) {
            return;
        }
        sessions.push_back(std::move(session));
    }
    validateContentIdentity(xsink);
}

QoreOnnxSessionPool::QoreOnnxSessionPool(const void* model_data, size_t model_data_len,
        const QoreHashNode* session_config, const QoreHashNode* pool_options,
        ExceptionSink* xsink) {
    parsePoolOptions(pool_options, xsink);
    if (*xsink) {
        return;
    }

    size_t session_count = static_cast<size_t>(max_sessions);
    sessions.reserve(session_count);
    in_use.resize(session_count, false);
    for (size_t i = 0; i < session_count; ++i) {
        if (i && (i % 100) == 0 && qore_check_cancel(xsink, "OnnxSessionPool constructor")) {
            return;
        }
        std::unique_ptr<QoreOnnxModel> session(
            session_config
                ? new QoreOnnxModel(model_data, model_data_len, session_config, xsink)
                : new QoreOnnxModel(model_data, model_data_len, xsink));
        if (*xsink) {
            return;
        }
        sessions.push_back(std::move(session));
    }
    validateContentIdentity(xsink);
}

bool QoreOnnxSessionPool::validateContentIdentity(ExceptionSink* xsink) {
    if (sessions.empty()) {
        return true;
    }
    const OnnxContentIdentityMode mode = sessions[0]->getContentIdentityMode();
    if (mode == OnnxContentIdentityMode::Disabled) {
        return true;
    }
    // each pooled session loads the model independently, so content replaced while the pool was
    // being created would leave sessions serving different content under one pool object
    const std::string& first = sessions[0]->getContentIdentityDigest();
    for (size_t i = 1; i < sessions.size(); ++i) {
        if (sessions[i]->getContentIdentityDigest() == first) {
            continue;
        }
        content_identity_divergent = true;
        if (mode == OnnxContentIdentityMode::Required) {
            xsink->raiseException(ML_ONNX_CONTENT_IDENTITY_ERROR,
                "the sessions in this pool did not load identical content; the model content "
                "changed while the pool was being created, so the pool has no single content "
                "identity");
            return false;
        }
        return true;
    }
    return true;
}

QoreHashNode* QoreOnnxSessionPool::getContentIdentity(ExceptionSink* xsink) const {
    if (sessions.empty()) {
        return makeUnknownOnnxContentIdentity("unknown", "the pool holds no sessions", xsink);
    }
    if (content_identity_divergent) {
        return makeUnknownOnnxContentIdentity(
            sessions[0]->getContentIdentityDigest().empty() ? "unknown" : "file",
            "the sessions in this pool did not load identical content; the model content changed "
            "while the pool was being created", xsink);
    }
    return sessions[0]->getContentIdentity(xsink);
}

void QoreOnnxSessionPool::parsePoolOptions(const QoreHashNode* pool_options,
        ExceptionSink* xsink) {
    max_sessions = getPositiveOption(pool_options, "max_sessions", max_sessions, false, xsink);
    if (*xsink) {
        return;
    }
    max_concurrent_runs = getPositiveOption(pool_options, "max_concurrent_runs",
        max_sessions, false, xsink);
    if (*xsink) {
        return;
    }
    queue_depth = getPositiveOption(pool_options, "queue_depth", queue_depth, true, xsink);
    if (*xsink) {
        return;
    }
    // a time in milliseconds is added to a clock in nanoseconds, whose int64 count must hold it
    timeout_ms = getPositiveOption(pool_options, "timeout_ms", timeout_ms, true, xsink, MaxPoolWaitMs);
    if (*xsink) {
        return;
    }
    dynamic_batch_size = getPositiveOption(pool_options, "dynamic_batch_size",
        dynamic_batch_size, true, xsink);
    if (*xsink) {
        return;
    }
    dynamic_batch_wait_ms = getPositiveOption(pool_options, "dynamic_batch_wait_ms",
        dynamic_batch_wait_ms, true, xsink, MaxPoolWaitMs);
    if (*xsink) {
        return;
    }

    if (max_concurrent_runs > max_sessions) {
        max_concurrent_runs = max_sessions;
    }
}

int64_t QoreOnnxSessionPool::getPositiveOption(const QoreHashNode* options,
        const char* name, int64_t current, bool allow_zero, ExceptionSink* xsink, int64_t max_value) {
    if (!options) {
        return current;
    }

    QoreValue value = options->getKeyValue(name);
    if (value.isNullOrNothing()) {
        return current;
    }

    int64_t parsed = value.getAsBigInt();
    if (parsed < 0 || (!allow_zero && parsed == 0)) {
        xsink->raiseException("ML-ONNX-POOL-ERROR",
            "invalid %s value %lld; expected %s integer", name, (long long)parsed,
            allow_zero ? "a non-negative" : "a positive");
        return current;
    }
    if (parsed > max_value) {
        xsink->raiseException("ML-ONNX-POOL-ERROR",
            "invalid %s value %lld; must be at most %lld", name, (long long)parsed, (long long)max_value);
        return current;
    }
    return parsed;
}

void QoreOnnxSessionPool::validateReady(ExceptionSink* xsink) const {
    if (sessions.empty()) {
        xsink->raiseException("ML-ONNX-POOL-ERROR", "OnnxSessionPool has no loaded sessions");
    }
}

size_t QoreOnnxSessionPool::findAvailableUnlocked() const {
    for (size_t i = 0; i < in_use.size(); ++i) {
        if (!in_use[i]) {
            return i;
        }
    }
    return in_use.size();
}

std::unique_ptr<QoreOnnxSessionPool::Lease> QoreOnnxSessionPool::acquire(ExceptionSink* xsink) {
    validateReady(xsink);
    if (*xsink) {
        return nullptr;
    }

    std::unique_lock<std::mutex> lock(mutex);
    size_t index = active_runs < static_cast<uint64_t>(max_concurrent_runs)
        ? findAvailableUnlocked()
        : in_use.size();
    if (index < in_use.size()) {
        in_use[index] = true;
        ++active_runs;
        if (active_runs > max_active_runs_observed) {
            max_active_runs_observed = active_runs;
        }
        return std::make_unique<Lease>(*this, index);
    }

    if (queue_depth == 0 || waiting_callers >= static_cast<uint64_t>(queue_depth)) {
        ++total_rejections;
        xsink->raiseException("ML-ONNX-POOL-BACKPRESSURE",
            "OnnxSessionPool queue is full; active_runs=%llu waiting_callers=%llu queue_depth=%lld",
            (unsigned long long)active_runs, (unsigned long long)waiting_callers,
            (long long)queue_depth);
        return nullptr;
    }

    ++waiting_callers;
    ++total_waits;
    if (waiting_callers > max_waiting_callers_observed) {
        max_waiting_callers_observed = waiting_callers;
    }

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    while (true) {
        if (qore_check_cancel(xsink, "OnnxSessionPool acquire")) {
            --waiting_callers;
            return nullptr;
        }

        if (timeout_ms > 0) {
            auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                --waiting_callers;
                ++total_timeouts;
                xsink->raiseException("ML-ONNX-POOL-TIMEOUT",
                    "timed out after %lld ms waiting for an ONNX session", (long long)timeout_ms);
                return nullptr;
            }
            cv.wait_until(lock, std::min(deadline, now + std::chrono::milliseconds(100)));
        } else {
            cv.wait_for(lock, std::chrono::milliseconds(100));
        }

        index = findAvailableUnlocked();
        if (active_runs < static_cast<uint64_t>(max_concurrent_runs)
                && index < in_use.size()) {
            --waiting_callers;
            in_use[index] = true;
            ++active_runs;
            if (active_runs > max_active_runs_observed) {
                max_active_runs_observed = active_runs;
            }
            return std::make_unique<Lease>(*this, index);
        }
    }
}

void QoreOnnxSessionPool::release(size_t index) {
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (index < in_use.size() && in_use[index]) {
            in_use[index] = false;
        }
        if (active_runs > 0) {
            --active_runs;
        }
    }
    cv.notify_one();
}

QoreObject* QoreOnnxSessionPool::acquireSession(QoreProgram* pgm, ExceptionSink* xsink) {
    std::unique_ptr<Lease> lease = acquire(xsink);
    if (*xsink) {
        return nullptr;
    }
    // the lease object references the pool, and returns the session when it is released or destroyed
    ReferenceHolder<QoreOnnxSessionLease> holder(new QoreOnnxSessionLease(this, std::move(lease)), xsink);
    QoreObject* obj = new QoreObject(QC_ONNXSESSIONLEASE, pgm);
    obj->setPrivate(CID_ONNXSESSIONLEASE, holder.release());
    return obj;
}

void QoreOnnxSessionPool::recordRun(size_t batch_items) {
    std::lock_guard<std::mutex> lock(mutex);
    ++total_runs;
    total_batch_items += batch_items;
}

QoreHashNode* QoreOnnxSessionPool::run(const QoreHashNode* inputs, ExceptionSink* xsink) {
    return run(inputs, nullptr, xsink);
}

QoreHashNode* QoreOnnxSessionPool::run(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink) {
    std::unique_ptr<Lease> lease = acquire(xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* rv = sessions[lease->index]->run(inputs, output_names, xsink);
    if (!*xsink) {
        recordRun(1);
    }
    return rv;
}

QoreHashNode* QoreOnnxSessionPool::runTensors(const QoreHashNode* inputs, ExceptionSink* xsink) {
    return runTensors(inputs, nullptr, xsink);
}

QoreHashNode* QoreOnnxSessionPool::runTensors(const QoreHashNode* inputs, const QoreListNode* output_names,
        ExceptionSink* xsink) {
    std::unique_ptr<Lease> lease = acquire(xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreHashNode* rv = sessions[lease->index]->runTensors(inputs, output_names, xsink);
    if (!*xsink) {
        recordRun(1);
    }
    return rv;
}

QoreListNode* QoreOnnxSessionPool::runBatch(const QoreListNode* batch, ExceptionSink* xsink) {
    return runBatch(batch, nullptr, xsink);
}

QoreListNode* QoreOnnxSessionPool::runBatch(const QoreListNode* batch, const QoreListNode* output_names,
        ExceptionSink* xsink) {
    ReferenceHolder<QoreListNode> rv(new QoreListNode(autoTypeInfo), xsink);
    size_t total = batch->size();
    if (!total) {
        return rv.release();
    }

    size_t chunk_size = dynamic_batch_size > 0
        ? static_cast<size_t>(dynamic_batch_size)
        : total;
    if (!chunk_size || chunk_size > total) {
        chunk_size = total;
    }

    for (size_t start = 0; start < total; start += chunk_size) {
        if (start && (start % 100) == 0 && qore_check_cancel(xsink, "OnnxSessionPool runBatch")) {
            return nullptr;
        }
        size_t end = std::min(start + chunk_size, total);
        ReferenceHolder<QoreListNode> chunk(new QoreListNode(autoTypeInfo), xsink);
        for (size_t i = start; i < end; ++i) {
            if ((i - start) && ((i - start) % 100) == 0
                    && qore_check_cancel(xsink, "OnnxSessionPool runBatch chunk")) {
                return nullptr;
            }
            chunk->push(batch->getReferencedEntry(i), xsink);
            if (*xsink) {
                return nullptr;
            }
        }

        std::unique_ptr<Lease> lease = acquire(xsink);
        if (*xsink) {
            return nullptr;
        }
        ReferenceHolder<QoreListNode> chunk_result(
            sessions[lease->index]->runBatch(*chunk, output_names, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }

        for (size_t i = 0; i < chunk_result->size(); ++i) {
            if (i && (i % 100) == 0 && qore_check_cancel(xsink, "OnnxSessionPool runBatch results")) {
                return nullptr;
            }
            rv->push(chunk_result->getReferencedEntry(i), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        ++total_batches;
    }
    recordRun(total);
    return rv.release();
}

void QoreOnnxSessionPool::resolveAsyncRequest(QorePromise* promise, QoreValue value) {
    ExceptionSink psink;
    {
        // set() wakes Future::get() callers. Keep the statistics lock until the
        // outcome is counted so getPoolStats() and resetPoolStats() cannot race
        // with a completion the caller has already observed. Promise::set()
        // does not invoke continuations; inference results contain only output
        // data and native Tensor objects, including when cancellation discards
        // the result. No user code is called while holding this lock.
        std::lock_guard<std::mutex> lock(mutex);
        promise->set(value, &psink);
        if (psink) {
            ++async_errors;
        } else {
            ++async_completed;
        }
    }
    if (psink) {
        psink.clear();
    }
}

void QoreOnnxSessionPool::takeQueuedAsyncRequests(std::vector<std::unique_ptr<AsyncRequest>>& requests) {
    std::lock_guard<std::mutex> lock(async_mutex);
    requests.reserve(requests.size() + async_requests.size());
    for (auto& request : async_requests) {
        requests.push_back(std::move(request));
    }
    async_requests.clear();
    // the leader exits with these requests; a request submitted from now on starts a new leader
    clearAsyncLeaderUnlocked();
}

void QoreOnnxSessionPool::rejectAsyncBatch(std::vector<std::unique_ptr<AsyncRequest>>& batch,
        ExceptionSink& err) {
    std::string code = "ML-ONNX-ASYNC-ERROR";
    std::string desc = "async ONNX inference failed";
    QoreValue arg;

    QoreHashNode* ex = err.getExceptionInfo();
    if (ex) {
        QoreValue errv = ex->getKeyValue("err");
        if (errv.getType() == NT_STRING) {
            QoreStringValueHelper errstr(errv);
            code = errstr->c_str();
        }
        QoreValue descv = ex->getKeyValue("desc");
        if (descv.getType() == NT_STRING) {
            QoreStringValueHelper descstr(descv);
            desc = descstr->c_str();
        }
        arg = ex->getKeyValue("arg").refSelf();
        ex->deref(nullptr);
    }

    for (auto& request : batch) {
        ExceptionSink psink;
        // Count the failed inference before publishing its exception.
        ++async_errors;
        request->promise->setError(code.c_str(), desc.c_str(), arg.refSelf(), &psink);
        if (psink) {
            psink.clear();
        }
    }

    ExceptionSink xsink;
    arg.discard(&xsink);
    err.clear();
}

void QoreOnnxSessionPool::singleAsyncThread(ExceptionSink* xsink, void* arg) {
    (void)xsink;
    std::unique_ptr<SingleAsyncParams> params(static_cast<SingleAsyncParams*>(arg));

    ExceptionSink run_xsink;
    QoreValue rv;
    const QoreListNode* output_names = params->output_names.get<const QoreListNode>();
    switch (params->op) {
        case AsyncOp::Run:
            rv = params->pool->run(params->payload.get<const QoreHashNode>(), output_names, &run_xsink);
            break;
        case AsyncOp::RunTensors:
            rv = params->pool->runTensors(params->payload.get<const QoreHashNode>(), output_names, &run_xsink);
            break;
        case AsyncOp::RunBatch:
            rv = params->pool->runBatch(params->payload.get<const QoreListNode>(), output_names, &run_xsink);
            break;
    }

    if (run_xsink) {
        params->pool->async_errors++;
        params->promise->setException(run_xsink);
        return;
    }

    params->pool->resolveAsyncRequest(params->promise, rv);
}

void QoreOnnxSessionPool::dynamicRunAsyncThread(ExceptionSink* xsink, void* arg) {
    QoreOnnxSessionPool* pool = static_cast<QoreOnnxSessionPool*>(arg);
    pool->processDynamicRunQueue(xsink);
    {
        // the leader is no longer running, unless a newer leader was started in the meantime
        std::lock_guard<std::mutex> lock(pool->async_mutex);
        pool->clearAsyncLeaderUnlocked();
    }
    pool->deref(xsink);
}

void QoreOnnxSessionPool::clearAsyncLeaderUnlocked() {
    int tid = q_gettid();
    async_leader_tid.compare_exchange_strong(tid, 0);
}

//! Returns true if the exception reports an error code
static bool onnx_async_error_is(ExceptionSink& err, const char* code) {
    // the error code is read in either string representation
    return QoreStringDataHelper(err.getExceptionErr()) == code;
}

bool QoreOnnxSessionPool::isThreadCancel(ExceptionSink& err) {
    return onnx_async_error_is(err, "THREAD-CANCELLED");
}

bool QoreOnnxSessionPool::isInterruptOnly(ExceptionSink& err) {
    // an interrupt of the sandbox that the current batch runs under; it ends that batch only
    return onnx_async_error_is(err, "PROGRAM-INTERRUPTED");
}

void QoreOnnxSessionPool::processDynamicRunQueue(ExceptionSink* xsink) {
    while (true) {
        std::vector<std::unique_ptr<AsyncRequest>> batch;
        {
            std::unique_lock<std::mutex> lock(async_mutex);
            if (async_requests.empty()) {
                // the leader exits; a request submitted from now on starts a new leader
                clearAsyncLeaderUnlocked();
                return;
            }

            size_t target_size = dynamic_batch_size > 0
                ? static_cast<size_t>(dynamic_batch_size)
                : async_requests.size();
            if (target_size < 1) {
                target_size = 1;
            }

            // a batch combines requests with the same outputs that were submitted under the same sandbox as the
            // request at the front of the queue; the batch runs under that sandbox
            // another leader can run at the same time (a request submitted to an empty queue starts one while this
            // leader runs a batch), and it can take and settle the front request while this leader waits below
            // with the lock released, so the front request is looked up again after each wait, never kept
            const AsyncRequest* front = async_requests.front().get();
            std::string output_signature = front->output_signature;
            auto matches = [&](const AsyncRequest& request) {
                return request.output_signature == output_signature && request.sandbox.sameSandbox(front->sandbox);
            };
            // looks the front request up again after a wait; false if the queue is empty
            auto refresh_front = [&]() {
                if (async_requests.empty()) {
                    return false;
                }
                front = async_requests.front().get();
                output_signature = front->output_signature;
                return true;
            };
            auto matching_count = [&]() {
                size_t count = 0;
                for (const auto& request : async_requests) {
                    if (matches(*request)) {
                        ++count;
                    }
                }
                return count;
            };

            if (dynamic_batch_wait_ms > 0 && matching_count() < target_size) {
                auto deadline = std::chrono::steady_clock::now()
                    + std::chrono::milliseconds(dynamic_batch_wait_ms);
                while (true) {
                    bool timed_out = async_cv.wait_until(lock, deadline) == std::cv_status::timeout;
                    if (!refresh_front() || timed_out || matching_count() >= target_size) {
                        break;
                    }
                }
                if (async_requests.empty()) {
                    // another leader took every request while this one waited
                    continue;
                }
            }

            size_t count = std::min(target_size, matching_count());
            batch.reserve(count);
            for (auto i = async_requests.begin(); i != async_requests.end() && batch.size() < count;) {
                if (matches(**i)) {
                    batch.push_back(std::move(*i));
                    i = async_requests.erase(i);
                } else {
                    ++i;
                }
            }
        }

        if (batch.empty()) {
            continue;
        }

        // the batch runs under the sandbox of the code that submitted its requests: an interrupt of that sandbox ends
        // the batch, and the requests of other submitters go on
        QoreSandboxCaptureHelper batch_sandbox(batch.front()->sandbox);

        if (qore_check_cancel(xsink, "OnnxSessionPool dynamic async batching")) {
            ExceptionSink err;
            err.assimilate(*xsink);
            if (isInterruptOnly(err)) {
                rejectAsyncBatch(batch, err);
                continue;
            }
            takeQueuedAsyncRequests(batch);
            rejectAsyncBatch(batch, err);
            return;
        }

        ReferenceHolder<QoreListNode> inputs(new QoreListNode(autoHashTypeInfo), xsink);
        for (size_t i = 0; i < batch.size(); ++i) {
            if (i && (i % 100) == 0
                    && qore_check_cancel(xsink, "OnnxSessionPool dynamic async batch input assembly")) {
                break;
            }
            inputs->push(batch[i]->payload.refSelf(), xsink);
            if (*xsink) {
                break;
            }
        }
        if (*xsink) {
            ExceptionSink err;
            err.assimilate(*xsink);
            if (isThreadCancel(err)) {
                // the leader itself is cancelled: it exits with every request it has taken and every request queued
                takeQueuedAsyncRequests(batch);
                rejectAsyncBatch(batch, err);
                return;
            }
            // only this batch fails; the leader goes on with the requests still queued, as after a failed run
            rejectAsyncBatch(batch, err);
            continue;
        }

        const QoreListNode* output_names = batch.front()->output_names.get<const QoreListNode>();
        ReferenceHolder<QoreListNode> results(runBatch(*inputs, output_names, xsink), xsink);
        if (*xsink) {
            ExceptionSink err;
            err.assimilate(*xsink);
            rejectAsyncBatch(batch, err);
            continue;
        }

        if (results->size() != batch.size()) {
            ExceptionSink err;
            err.raiseException("ML-ONNX-ASYNC-ERROR",
                "dynamic ONNX batch returned %zu results for %zu requests",
                results->size(), batch.size());
            rejectAsyncBatch(batch, err);
            continue;
        }

        ++async_batches;
        async_batch_items += batch.size();

        for (size_t i = 0; i < batch.size(); ++i) {
            if (i && (i % 100) == 0
                    && qore_check_cancel(xsink, "OnnxSessionPool dynamic async batch result delivery")) {
                ExceptionSink err;
                err.assimilate(*xsink);
                std::vector<std::unique_ptr<AsyncRequest>> remaining;
                remaining.reserve(batch.size() - i);
                for (size_t j = i; j < batch.size(); ++j) {
                    remaining.push_back(std::move(batch[j]));
                }
                if (isInterruptOnly(err)) {
                    // the batch's sandbox was interrupted; the requests of other submitters go on
                    rejectAsyncBatch(remaining, err);
                    break;
                }
                takeQueuedAsyncRequests(remaining);
                rejectAsyncBatch(remaining, err);
                return;
            }
            QoreValue value = results->getReferencedEntry(i);
            resolveAsyncRequest(batch[i]->promise, value);
        }
    }
}

QoreObject* QoreOnnxSessionPool::submitSingleAsync(QoreValue payload, QoreValue output_names, AsyncOp op,
        const QoreTypeInfo* future_type, QoreProgram* pgm, ExceptionSink* xsink) {
    ReferenceHolder<QorePromise> promise_holder(new QorePromise(), xsink);
    QorePromise* promise = *promise_holder;
    ReferenceHolder<QoreObject> future_obj(makeOnnxFutureObject(promise, future_type, pgm, xsink),
        xsink);
    if (*xsink) {
        payload.discard(xsink);
        output_names.discard(xsink);
        return nullptr;
    }

    SingleAsyncParams* params = new SingleAsyncParams(this, payload, output_names, promise, op);
    int tid = q_start_thread(xsink, singleAsyncThread, params);
    if (tid == -1) {
        delete params;
        return nullptr;
    }

    ++async_submitted;
    return future_obj.release();
}

QoreObject* QoreOnnxSessionPool::submitDynamicRunAsync(const QoreHashNode* inputs,
        const QoreListNode* output_names, QoreProgram* pgm, ExceptionSink* xsink) {
    ReferenceHolder<QorePromise> promise_holder(new QorePromise(), xsink);
    QorePromise* promise = *promise_holder;
    ReferenceHolder<QoreObject> future_obj(makeOnnxFutureObject(promise, autoHashTypeInfo, pgm, xsink),
        xsink);
    if (*xsink) {
        return nullptr;
    }

    std::unique_ptr<AsyncRequest> request(new AsyncRequest(inputs, output_names, promise));
    bool start_leader = false;
    {
        std::lock_guard<std::mutex> lock(async_mutex);
        start_leader = async_requests.empty();
        if (!start_leader && (queue_depth == 0
                || async_requests.size() >= static_cast<size_t>(queue_depth))) {
            {
                std::lock_guard<std::mutex> stats_lock(mutex);
                ++total_rejections;
            }
            xsink->raiseException("ML-ONNX-POOL-BACKPRESSURE",
                "OnnxSessionPool async queue is full; queued_requests=%zu queue_depth=%lld",
                async_requests.size(), (long long)queue_depth);
            return nullptr;
        }
        async_requests.push_back(std::move(request));
        ++async_submitted;

        if (start_leader) {
            ref();
            // the leader runs the requests of every submitter, each batch under its requests' sandbox, so it does
            // not inherit the sandbox of the submitter that happens to start it
            int tid = q_start_thread(xsink, dynamicRunAsyncThread, this, QTF_NO_SANDBOX_INHERIT);
            if (tid == -1) {
                async_requests.pop_back();
                --async_submitted;
                deref(xsink);
                return nullptr;
            }
            async_leader_tid = tid;
        } else {
            async_cv.notify_one();
        }
    }

    return future_obj.release();
}

QoreObject* QoreOnnxSessionPool::runAsync(const QoreHashNode* inputs, QoreProgram* pgm,
        ExceptionSink* xsink) {
    return runAsync(inputs, nullptr, pgm, xsink);
}

QoreObject* QoreOnnxSessionPool::runAsync(const QoreHashNode* inputs, const QoreListNode* output_names,
        QoreProgram* pgm, ExceptionSink* xsink) {
    if (dynamic_batch_size > 1 && dynamic_batch_wait_ms > 0) {
        return submitDynamicRunAsync(inputs, output_names, pgm, xsink);
    }
    return submitSingleAsync(QoreValue(inputs->hashRefSelf()),
        output_names ? QoreValue(output_names->listRefSelf()) : QoreValue(), AsyncOp::Run,
        autoHashTypeInfo, pgm, xsink);
}

QoreObject* QoreOnnxSessionPool::runTensorsAsync(const QoreHashNode* inputs, QoreProgram* pgm,
        ExceptionSink* xsink) {
    return runTensorsAsync(inputs, nullptr, pgm, xsink);
}

QoreObject* QoreOnnxSessionPool::runTensorsAsync(const QoreHashNode* inputs,
        const QoreListNode* output_names, QoreProgram* pgm, ExceptionSink* xsink) {
    return submitSingleAsync(QoreValue(inputs->hashRefSelf()),
        output_names ? QoreValue(output_names->listRefSelf()) : QoreValue(), AsyncOp::RunTensors,
        autoHashTypeInfo, pgm, xsink);
}

QoreObject* QoreOnnxSessionPool::runBatchAsync(const QoreListNode* batch, QoreProgram* pgm,
        ExceptionSink* xsink) {
    return runBatchAsync(batch, nullptr, pgm, xsink);
}

QoreObject* QoreOnnxSessionPool::runBatchAsync(const QoreListNode* batch,
        const QoreListNode* output_names, QoreProgram* pgm, ExceptionSink* xsink) {
    return submitSingleAsync(QoreValue(batch->listRefSelf()),
        output_names ? QoreValue(output_names->listRefSelf()) : QoreValue(), AsyncOp::RunBatch,
        qore_get_complex_list_type(autoHashTypeInfo), pgm, xsink);
}

QoreHashNode* QoreOnnxSessionPool::getPoolStats(ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    std::lock_guard<std::mutex> lock(mutex);
    rv->setKeyValue("max_sessions", max_sessions, xsink);
    rv->setKeyValue("actual_sessions", static_cast<int64_t>(sessions.size()), xsink);
    rv->setKeyValue("max_concurrent_runs", max_concurrent_runs, xsink);
    rv->setKeyValue("queue_depth", queue_depth, xsink);
    rv->setKeyValue("timeout_ms", timeout_ms, xsink);
    rv->setKeyValue("dynamic_batch_size", dynamic_batch_size, xsink);
    rv->setKeyValue("dynamic_batch_wait_ms", dynamic_batch_wait_ms, xsink);
    rv->setKeyValue("active_runs", static_cast<int64_t>(active_runs), xsink);
    rv->setKeyValue("waiting_callers", static_cast<int64_t>(waiting_callers), xsink);
    rv->setKeyValue("total_runs", static_cast<int64_t>(total_runs), xsink);
    rv->setKeyValue("total_batches", static_cast<int64_t>(total_batches), xsink);
    rv->setKeyValue("total_batch_items", static_cast<int64_t>(total_batch_items), xsink);
    rv->setKeyValue("total_waits", static_cast<int64_t>(total_waits), xsink);
    rv->setKeyValue("total_timeouts", static_cast<int64_t>(total_timeouts), xsink);
    rv->setKeyValue("total_rejections", static_cast<int64_t>(total_rejections), xsink);
    rv->setKeyValue("max_active_runs_observed", static_cast<int64_t>(max_active_runs_observed), xsink);
    rv->setKeyValue("max_waiting_callers_observed", static_cast<int64_t>(max_waiting_callers_observed), xsink);
    rv->setKeyValue("async_submitted", static_cast<int64_t>(async_submitted.load()), xsink);
    rv->setKeyValue("async_leader_tid", static_cast<int64_t>(async_leader_tid.load()), xsink);
    rv->setKeyValue("async_completed", static_cast<int64_t>(async_completed.load()), xsink);
    rv->setKeyValue("async_errors", static_cast<int64_t>(async_errors.load()), xsink);
    rv->setKeyValue("async_batches", static_cast<int64_t>(async_batches.load()), xsink);
    rv->setKeyValue("async_batch_items", static_cast<int64_t>(async_batch_items.load()), xsink);

    // aggregate device-binding transfer counters across all pooled sessions so mixed
    // CPU/GPU serving can report truthful host/device transfer totals
    QoreOnnxModel::DeviceBindingCounters db;
    for (const auto& session : sessions) {
        if (session) {
            session->accumulateDeviceBindingCounters(db);
        }
    }
    ReferenceHolder<QoreHashNode> db_hash(new QoreHashNode(autoTypeInfo), xsink);
    db_hash->setKeyValue("zero_copy_inputs", static_cast<int64_t>(db.zero_copy_inputs), xsink);
    db_hash->setKeyValue("host_fallback_inputs", static_cast<int64_t>(db.host_fallback_inputs), xsink);
    db_hash->setKeyValue("device_outputs", static_cast<int64_t>(db.device_outputs), xsink);
    db_hash->setKeyValue("host_outputs", static_cast<int64_t>(db.host_outputs), xsink);
    db_hash->setKeyValue("output_materializations",
        static_cast<int64_t>(db.output_materializations), xsink);
    db_hash->setKeyValue("host_to_device_transfers",
        static_cast<int64_t>(db.host_to_device_transfers), xsink);
    db_hash->setKeyValue("device_to_host_transfers",
        static_cast<int64_t>(db.device_to_host_transfers), xsink);
    db_hash->setKeyValue("provider_host_resolutions",
        static_cast<int64_t>(db.provider_host_resolutions), xsink);
    rv->setKeyValue("device_binding", db_hash.release(), xsink);

#ifdef HAVE_CUDART
    // current-device GPU memory snapshot so operators can watch for memory pressure from
    // long-lived device buffers; NOTHING when no CUDA device/context is available
    {
        size_t free_bytes = 0;
        size_t total_bytes = 0;
        if (cudaMemGetInfo(&free_bytes, &total_bytes) == cudaSuccess) {
            ReferenceHolder<QoreHashNode> mem(new QoreHashNode(autoTypeInfo), xsink);
            mem->setKeyValue("free_bytes", static_cast<int64_t>(free_bytes), xsink);
            mem->setKeyValue("total_bytes", static_cast<int64_t>(total_bytes), xsink);
            mem->setKeyValue("used_bytes", static_cast<int64_t>(total_bytes - free_bytes), xsink);
            rv->setKeyValue("device_memory", mem.release(), xsink);
        } else {
            // clear the sticky error so it does not leak into later CUDA calls
            cudaGetLastError();
        }
    }
#endif

    if (*xsink) {
        return nullptr;
    }
    return rv.release();
}

void QoreOnnxSessionPool::resetPoolStats() {
    std::lock_guard<std::mutex> lock(mutex);
    total_runs = 0;
    total_batches = 0;
    total_batch_items = 0;
    total_waits = 0;
    total_timeouts = 0;
    total_rejections = 0;
    max_active_runs_observed = active_runs;
    max_waiting_callers_observed = waiting_callers;
    async_submitted = 0;
    async_completed = 0;
    async_errors = 0;
    async_batches = 0;
    async_batch_items = 0;
}

QoreHashNode* QoreOnnxSessionPool::getModelInfo(ExceptionSink* xsink) {
    std::unique_ptr<Lease> lease = acquire(xsink);
    if (*xsink) {
        return nullptr;
    }
    return sessions[lease->index]->getModelInfo(xsink);
}

QoreListNode* QoreOnnxSessionPool::getInputInfo(ExceptionSink* xsink) {
    std::unique_ptr<Lease> lease = acquire(xsink);
    if (*xsink) {
        return nullptr;
    }
    return sessions[lease->index]->getInputInfo(xsink);
}

QoreListNode* QoreOnnxSessionPool::getOutputInfo(ExceptionSink* xsink) {
    std::unique_ptr<Lease> lease = acquire(xsink);
    if (*xsink) {
        return nullptr;
    }
    return sessions[lease->index]->getOutputInfo(xsink);
}

int qore_ml_onnx_register_fork_handlers(ExceptionSink* xsink) {
    assert(!auto_provider_fork_reg);
    // the provider list can be used in a child process created with fork(); its lock's holders only allocate memory
    auto_provider_fork_reg = qore_register_fork_handler(QFR_MODULE_LEAF, "ml_onnx_auto_providers",
        [](void*) {
            auto_provider_mutex.lock();
        },
        [](void*) {
            auto_provider_mutex.unlock();
        },
        [](void*) {
            // held by the forking thread since the prepare handler, which is the thread of the child: released, so
            // that the release is seen (by ThreadSanitizer, which otherwise considers it held for the rest of the
            // child's life; qore#6817)
            auto_provider_mutex.unlock();
        }, nullptr);
    if (!auto_provider_fork_reg) {
        xsink->outOfMemory();
        return -1;
    }
    return 0;
}

void qore_ml_onnx_unregister_fork_handlers() {
    qore_unregister_fork_handler(auto_provider_fork_reg);
    auto_provider_fork_reg = nullptr;
}

bool qore_ml_onnx_record_auto_provider_failure(const std::string& provider) {
    // a model of sandboxed code does not change the provider choice of the models of other code (qore#7672): the
    // question is whether a sandbox governs the thread at all, also in a capability of trusted code that a sandboxed
    // caller called (createSystemPolicyCall()), which suppresses the Policy check of onnxSandboxActive()
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
        if (smh) {
            return false;
        }
    }
    std::lock_guard<std::mutex> lock(auto_provider_mutex);
    AutoProviderFailure& f = unusable_auto_providers[provider];
    auto now = std::chrono::steady_clock::now();
    // the models that selected the provider before its failure was recorded fail at the same time: a failure in the
    // window of a recorded failure is the same failure, and the delay doubles only with each failure of a retry
    // after the delay, up to the maximum (qore#7688)
    if (f.failures && now < f.retry_at) {
        return true;
    }
    if (f.failures < std::numeric_limits<unsigned>::max()) {
        ++f.failures;
    }
    f.retry_at = now + qore_ml_onnx_auto_provider_failure_delay(f.failures);
    return true;
}

std::chrono::milliseconds qore_ml_onnx_auto_provider_failure_delay(unsigned failures) {
    std::chrono::milliseconds delay = qore_ml_onnx_auto_provider_retry_min;
    for (unsigned i = 1; i < failures && delay < qore_ml_onnx_auto_provider_retry_max; ++i) {
        delay *= 2;
    }
    return std::min(delay, qore_ml_onnx_auto_provider_retry_max);
}

bool qore_ml_onnx_record_auto_provider_success(const std::string& provider) {
    // only trusted code writes the record (see qore_ml_onnx_record_auto_provider_failure())
    {
        QoreSandboxManagerHelper smh(QoreSandboxManagerHelper::All);
        if (smh) {
            return false;
        }
    }
    std::lock_guard<std::mutex> lock(auto_provider_mutex);
    return unusable_auto_providers.erase(provider) > 0;
}

bool qore_ml_onnx_auto_provider_disabled(const std::string& provider) {
    return isAutoProviderDisabled(provider);
}

#ifdef DEBUG
void qore_ml_onnx_clear_auto_provider_failures() {
    std::lock_guard<std::mutex> lock(auto_provider_mutex);
    unusable_auto_providers.clear();
}

void qore_ml_onnx_expire_auto_provider_failures() {
    std::lock_guard<std::mutex> lock(auto_provider_mutex);
    auto now = std::chrono::steady_clock::now();
    for (auto& i : unusable_auto_providers) {
        i.second.retry_at = now;
    }
}

QoreHashNode* qore_ml_onnx_auto_provider_failure_info(const std::string& provider, ExceptionSink* xsink) {
    unsigned failures;
    {
        std::lock_guard<std::mutex> lock(auto_provider_mutex);
        auto i = unusable_auto_providers.find(provider);
        if (i == unusable_auto_providers.end()) {
            return nullptr;
        }
        failures = i->second.failures;
    }
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    rv->setKeyValue("failures", static_cast<int64>(failures), xsink);
    rv->setKeyValue("delay_ms", static_cast<int64>(qore_ml_onnx_auto_provider_failure_delay(failures).count()),
        xsink);
    rv->setKeyValue("retry_in_ms", static_cast<int64>(autoProviderRetryDelay(provider).count()), xsink);
    return rv.release();
}
#endif

#endif // HAVE_ONNXRUNTIME
