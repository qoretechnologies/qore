/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_Tensor.h

    Qore ml module - Tensor class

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

#ifndef _QORE_MODULE_ML_QC_TENSOR_H
#define _QORE_MODULE_ML_QC_TENSOR_H

#include <qore/Qore.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

DLLEXPORT extern qore_classid_t CID_TENSOR;
DLLLOCAL extern QoreClass* QC_TENSOR;

DLLLOCAL void preinitTensorClass();
DLLLOCAL QoreClass* initTensorClass(QoreNamespace& ns);

//! Dense tensor metadata and storage wrapper for model inference.
class QoreTensor : public AbstractPrivateData {
public:
    //! Creates a tensor by taking ownership of one reference to @a n_buffer.
    DLLLOCAL QoreTensor(QoreBufferNode* n_buffer, std::vector<int64_t> n_shape);

    DLLLOCAL virtual ~QoreTensor();

    //! Creates a zero-copy Tensor view sharing @a src's backing buffer and propagating shared-backing status
    //! structurally from (@a src, @a src_obj) (qore#9139)
    DLLLOCAL static QoreTensor* createSharedView(const QoreTensor* src, const QoreObject* src_obj,
            std::vector<int64_t> n_shape) {
        QoreTensor* view = new QoreTensor(src->getBuffer(), std::move(n_shape));
        view->propagateSharedBackingFrom(src, src_obj);
        return view;
    }

    //! Creates a tensor from a Qore value and optional shape and dtype metadata.
    DLLLOCAL static QoreTensor* fromValue(QoreValue data, const QoreListNode* shape,
        const QoreStringNode* dtype, bool zero_copy, ExceptionSink* xsink);

    //! Creates a row-major 2D tensor from dense equal-length column buffers.
    DLLLOCAL static QoreTensor* fromColumns(const QoreListNode* columns, const QoreStringNode* dtype,
        ExceptionSink* xsink);

    //! Creates a non-nullable buffer of @a count elements of @a type for a tensor
    /** The size of the buffer can be given by a shape whose dimensions are not bounded by any data (a shape with a
        zero dimension holds no elements), so a buffer whose size in bytes cannot be represented or allocated is
        refused with an \c ML-TENSOR-SHAPE-ERROR exception.

        @param what the operation, for the exception message
        @return the new buffer, or nullptr if an exception was raised
    */
    DLLLOCAL static QoreBufferNode* newBuffer(QoreBufferElementType type, uint64_t count, const char* what,
        ExceptionSink* xsink);

    //! The most nested lists or buffers that a conversion of a tensor without elements creates
    /** A shape with a zero dimension holds no elements, so its other dimensions are not bounded by any data; the
        lists or buffers of its conversion to Qore values (one for each position before the zero dimension) are
        limited to this number.
    */
    static constexpr uint64_t MaxEmptyOutputNodes = 1048576;

    //! Checks the lists that the conversion of a tensor with the given shape to nested lists creates
    /** A tensor with elements gives at most one list per element and dimension; a tensor without elements gives
        one list for each position of its shape before its first zero dimension, which must not exceed
        @ref MaxEmptyOutputNodes.

        @param err the exception code
        @param what the conversion, for the exception message
        @return 0 if OK, -1 if an exception was raised
    */
    DLLLOCAL static int checkEmptyOutput(const std::vector<int64_t>& shape, uint64_t elements, const char* err,
        const char* what, ExceptionSink* xsink);

    //! Concatenates row-major tensors along their first dimension.
    DLLLOCAL static QoreTensor* concatRows(const QoreListNode* tensors, ExceptionSink* xsink);

    //! Creates a zero-copy tensor with a different shape, propagating shared backing from (@c this, @a self).
    DLLLOCAL QoreTensor* reshape(const QoreListNode* shape, const QoreObject* self, ExceptionSink* xsink) const;

    //! Creates a tensor containing a contiguous range of first-dimension rows, propagating shared backing when
    //! @a zero_copy is true.
    DLLLOCAL QoreTensor* sliceRows(int64_t offset, int64_t count, bool zero_copy, const QoreObject* self,
        ExceptionSink* xsink) const;

    //! Returns the underlying buffer with a new reference.
    DLLLOCAL QoreBufferNode* refBuffer() const;

    //! Returns the shape as a new Qore list.
    DLLLOCAL QoreListNode* getShapeList(ExceptionSink* xsink) const;

    //! Returns nested Qore list data according to this tensor's shape.
    DLLLOCAL QoreValue toList(ExceptionSink* xsink) const;

    DLLLOCAL const std::vector<int64_t>& getShape() const {
        return shape;
    }

    DLLLOCAL QoreBufferElementType getElementType() const {
        return buffer->getElementType();
    }

    DLLLOCAL const QoreBufferNode* getBuffer() const {
        return buffer;
    }

    DLLLOCAL QoreBufferNode* getMutableBuffer() const {
        return buffer;
    }

    DLLLOCAL size_t getElementCount() const {
        return buffer->size();
    }

    DLLLOCAL int64_t getRank() const {
        return static_cast<int64_t>(shape.size());
    }

    //! Returns true if this tensor's live backing group is shared (qore#9139)
    DLLLOCAL bool hasSharedBacking() const {
        return isSharedOrBackedByShared(nullptr);
    }

    //! Associates this QoreTensor with its owning QoreObject so the live backing group can query
    //! qore_object_is_shared() across all zero-copy views in any order (qore#9139, qore#9574)
    DLLLOCAL void attachObject(const QoreObject* obj) const {
        if (!obj) {
            return;
        }
        std::shared_ptr<BackingGroup> grp;
        const QoreObject* prev_obj = nullptr;
        {
            std::lock_guard<std::mutex> lg(backing_group_mtx);
            if (owner_obj != obj) {
                prev_obj = owner_obj;
                obj->tRef();
                owner_obj = obj;
            }
            grp = backing_group;
        }
        if (prev_obj) {
            const_cast<QoreObject*>(prev_obj)->tDeref();
        }
        if (grp) {
            addMemberToGroup(grp, obj);
        }
    }

    //! Joins a newly constructed zero-copy view to (@a src, @a src_obj)'s live shared-backing group so that sharing
    //! either the source or any view before or after view creation is immediately visible to every view (qore#9139)
    DLLLOCAL void propagateSharedBackingFrom(const QoreTensor* src, const QoreObject* src_obj) {
        if (!src) {
            return;
        }
        std::shared_ptr<BackingGroup> grp = src->getOrCreateBackingGroup(src_obj);
        const QoreObject* my_obj = nullptr;
        {
            std::lock_guard<std::mutex> lg(backing_group_mtx);
            backing_group = grp;
            my_obj = owner_obj;
            if (my_obj) {
                my_obj->tRef();
            }
        }
        if (my_obj) {
            WeakObjGuard guard{my_obj};
            addMemberToGroup(grp, my_obj);
        }
    }

    //! Returns true if \a self is shared or any live or previously-shared Tensor in this backing group is shared
    //! (qore#9139)
    DLLLOCAL bool isSharedOrBackedByShared(const QoreObject* self) const {
        std::shared_ptr<BackingGroup> grp;
        {
            std::lock_guard<std::mutex> lg(backing_group_mtx);
            grp = backing_group;
        }
        if (self && qore_object_is_shared(self)) {
            if (grp) {
                grp->shared.store(true, std::memory_order_release);
            }
            return true;
        }
        if (!grp) {
            return false;
        }
        if (grp->shared.load(std::memory_order_acquire)) {
            return true;
        }
        std::lock_guard<std::mutex> lg(grp->mtx);
        if (grp->shared.load(std::memory_order_relaxed)) {
            return true;
        }
        for (const QoreObject* member : grp->members) {
            if (qore_object_is_shared(member)) {
                grp->shared.store(true, std::memory_order_release);
                return true;
            }
        }
        return false;
    }

private:
    //! RAII guard for a weak (tRef) QoreObject reference (qore#9574)
    struct WeakObjGuard {
        const QoreObject* obj;
        ~WeakObjGuard() {
            if (obj) {
                const_cast<QoreObject*>(obj)->tDeref();
            }
        }
    };

    //! Live shared-backing group shared by a Tensor and all of its zero-copy views (qore#9139, qore#9574).
    //! Members are weak (tRef/tDeref) QoreObject references so the QoreObject and its qore_object_private remain
    //! valid to query via qore_object_is_shared() even when a QoreTensor outlives its QoreObject (e.g. held by
    //! OnnxBoundOrtValue), without creating strong reference cycles; unregistered in ~QoreTensor() and released in
    //! ~BackingGroup().  Once any member is observed shared (monotone), \c shared is latched so the state persists
    //! even if that member is later destroyed.
    struct BackingGroup {
        std::mutex mtx;
        std::atomic<bool> shared{false};
        std::vector<const QoreObject*> members;

        ~BackingGroup() {
            for (const QoreObject* m : members) {
                const_cast<QoreObject*>(m)->tDeref();
            }
        }
    };

    DLLLOCAL static void addMemberToGroup(const std::shared_ptr<BackingGroup>& grp, const QoreObject* obj) {
        if (!grp || !obj) {
            return;
        }
        std::lock_guard<std::mutex> lg(grp->mtx);
        if (qore_object_is_shared(obj)) {
            grp->shared.store(true, std::memory_order_release);
        }
        if (std::find(grp->members.begin(), grp->members.end(), obj) == grp->members.end()) {
            grp->members.push_back(obj);
            obj->tRef();
        }
    }

    DLLLOCAL std::shared_ptr<BackingGroup> getOrCreateBackingGroup(const QoreObject* self_obj) const {
        std::shared_ptr<BackingGroup> grp;
        const QoreObject* reg_obj = nullptr;
        {
            std::lock_guard<std::mutex> lg(backing_group_mtx);
            if (!owner_obj && self_obj) {
                self_obj->tRef();
                owner_obj = self_obj;
            }
            if (!backing_group) {
                backing_group = std::make_shared<BackingGroup>();
            }
            grp = backing_group;
            reg_obj = owner_obj ? owner_obj : self_obj;
            if (reg_obj) {
                reg_obj->tRef();
            }
        }
        if (reg_obj) {
            WeakObjGuard guard{reg_obj};
            addMemberToGroup(grp, reg_obj);
        }
        return grp;
    }

    //! Private zero-copy constructor over an existing buffer: callers outside QoreTensor must use createSharedView()
    //! so shared-backing status is propagated structurally (qore#9139)
    DLLLOCAL QoreTensor(const QoreBufferNode* n_buffer, std::vector<int64_t> n_shape);

    QoreBufferNode* buffer = nullptr;
    std::vector<int64_t> shape;
    mutable std::mutex backing_group_mtx;
    mutable std::shared_ptr<BackingGroup> backing_group;
    mutable const QoreObject* owner_obj = nullptr;

    DLLLOCAL static int parseShape(const QoreListNode* shape, std::vector<int64_t>& out,
        ExceptionSink* xsink);
    DLLLOCAL static int64_t shapeElementCount(const std::vector<int64_t>& shape, ExceptionSink* xsink);
    DLLLOCAL static int inferListShape(QoreValue value, std::vector<int64_t>& shape, ExceptionSink* xsink);
    DLLLOCAL static int flattenToList(QoreValue value, QoreListNode& out, ExceptionSink* xsink);
    DLLLOCAL static QoreBufferElementType inferElementType(QoreValue value, ExceptionSink* xsink);
    DLLLOCAL QoreValue toListImpl(size_t depth, size_t& offset, ExceptionSink* xsink) const;
};

DLLLOCAL QoreObject* qore_ml_tensor_to_object(QoreTensor* tensor, QoreProgram* pgm,
    ExceptionSink* xsink);

//! Testing/diagnostic helper: returns a copy of host tagged as residing on the
//! named device, with a host-copy-back callback (no real accelerator required).
DLLLOCAL QoreTensor* qore_ml_make_mock_device_tensor(const QoreTensor* host,
    const std::string& device_kind, int64_t device_id, ExceptionSink* xsink);

//! Uploads a host tensor's data to accelerator device memory (CUDA in v1) and returns
//! a device-backed tensor with a real device->host copy-back callback.  Raises
//! ML-TENSOR-DEVICE-ERROR when the device kind is unsupported, the build has no device
//! runtime, or a device allocation/copy fails.
DLLLOCAL QoreTensor* qore_ml_make_device_tensor(const QoreTensor* host,
    const std::string& device_kind, int64_t device_id, ExceptionSink* xsink);

//! Returns a copy of host backed by page-locked (pinned) host memory for faster
//! host<->device DMA; raises ML-TENSOR-DEVICE-ERROR when the build has no device runtime
//! or the buffer is a bit-packed bool buffer.
DLLLOCAL QoreTensor* qore_ml_make_pinned_tensor(const QoreTensor* host, const QoreObject* host_obj,
    ExceptionSink* xsink);

#ifdef HAVE_METAL
//! Uploads a host tensor's data to a Metal MTLBuffer with MTLStorageModeShared
//! (UMA: CPU and GPU share one physical memory pool).  Returns a Metal-kind
//! device-backed tensor whose copy-to-host callback is a memcpy from the same
//! physical bytes -- truthful: no host<->device DMA hop occurs.  Raises
//! ML-TENSOR-DEVICE-ERROR when the buffer is a bit-packed bool buffer or
//! Metal allocation fails.  Implemented in Tensor_Metal.mm (Objective-C++).
DLLLOCAL QoreTensor* qore_ml_make_metal_uma_tensor(const QoreTensor* host,
    int64_t device_id, ExceptionSink* xsink);
#endif

#endif // _QORE_MODULE_ML_QC_TENSOR_H
