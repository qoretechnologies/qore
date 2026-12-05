/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreChainOrigin.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QORECHAINORIGIN_H
#define _QORE_INTERN_QORECHAINORIGIN_H

#include <atomic>
#include <cstdint>

#include "qore/common.h"
#include "qore/QoreSandboxManager.h"

class ThreadData;

//! The states of the origin of a call chain (qore#8257); see QoreChainOrigin
/** The zero value is QCO_UNKNOWN, so that a capture that is not made, or made before the first host attestation
    existed, fails closed
*/
enum QoreChainOriginState : uint8_t {
    //! not known: fails closed (the default of every capture and of every thread root but the main thread's)
    QCO_UNKNOWN = 0,
    //! known to contain untrusted (restricted or sandboxed) code: fails closed
    QCO_UNTRUSTED = 1,
    //! known, and free of untrusted code; the mask tells for which host attestations it is clean
    QCO_CLEAN = 2,
    //! the root of a core worker thread whose loop runs no Qore code below its work items: inside an applied capture
    //! the capture's origin alone decides; outside one it counts as QCO_UNKNOWN (only a thread root has this state)
    QCO_WORKER = 3,
};

//! The origin of a call chain: who supplied the code that the chain runs (qore#8257)
/** Captured with work that runs later or on another thread (a thread start, a ThreadPool task, an asynchronous I/O
    operation or timer, a host attestation snapshot) and applied where the work runs.  Bit \c k of \a mask is set if
    the chain is clean for the allowed set of the host attestation with the index \c k; the mask is meaningful only in
    the state QCO_CLEAN.  Only a walk of the call chain (qore_capture_chain_origin()), the main thread's root, and an
    explicit act of the broker or of the embedding application write QCO_CLEAN.
*/
struct QoreChainOrigin {
    //! bit k: the chain is clean for the allowed set of host attestation k
    uint64_t mask = 0;
    //! the state
    QoreChainOriginState state = QCO_UNKNOWN;

    //! returns true if the chain is known and free of untrusted code
    DLLLOCAL bool isClean() const {
        return state == QCO_CLEAN;
    }

    //! returns the clean origin of a root with nothing below it (the main thread, a thread marked clean)
    DLLLOCAL static QoreChainOrigin cleanRoot() {
        QoreChainOrigin rv;
        rv.mask = ~static_cast<uint64_t>(0);
        rv.state = QCO_CLEAN;
        return rv;
    }

    //! returns the root origin of a core worker thread
    DLLLOCAL static QoreChainOrigin workerRoot() {
        QoreChainOrigin rv;
        rv.state = QCO_WORKER;
        return rv;
    }

    //! returns the least trusted combination of two origins (the bitwise AND of their masks)
    /** QCO_WORKER is the identity: a worker root with nothing below it takes the other origin
    */
    DLLLOCAL static QoreChainOrigin narrow(const QoreChainOrigin& a, const QoreChainOrigin& b) {
        if (a.state == QCO_WORKER) {
            return b.state == QCO_WORKER ? QoreChainOrigin() : b;
        }
        if (b.state == QCO_WORKER) {
            return a;
        }
        QoreChainOrigin rv;
        if (a.state == QCO_CLEAN && b.state == QCO_CLEAN) {
            rv.state = QCO_CLEAN;
            rv.mask = a.mask & b.mask;
        } else if (a.state == QCO_UNTRUSTED || b.state == QCO_UNTRUSTED) {
            rv.state = QCO_UNTRUSTED;
        }
        return rv;
    }
};

//! true once a host attestation was created in the process: captures compute the origin of the chain only then
/** Before, every capture records QCO_UNKNOWN (its zero value), which is safe: work captured before the first
    attestation existed is never attested (qore#8257)
*/
DLLLOCAL extern std::atomic<bool> qore_host_attestation_used;

//! walks the current thread's call chain and returns its origin (qore#8257); allocation-free
DLLLOCAL QoreChainOrigin qore_capture_chain_origin_intern();

//! returns the origin of the current thread's call chain for a capture, or QCO_UNKNOWN before the first host
//! attestation exists (qore#8257)
DLLLOCAL inline QoreChainOrigin qore_capture_chain_origin() {
    if (!qore_host_attestation_used.load(std::memory_order_relaxed)) {
        return QoreChainOrigin();
    }
    return qore_capture_chain_origin_intern();
}

//! Applies a captured chain origin while the object exists (qore#8257)
/** On a thread whose root is a core worker (QCO_WORKER) with no applied capture, the captured origin alone decides;
    otherwise the thread's current origin is narrowed with it.  The previous origin is restored when the object is
    destroyed, so that a reused worker carries nothing from one work item to the next
*/
class QoreChainOriginScope {
public:
    DLLLOCAL QoreChainOriginScope(const QoreChainOrigin& captured);
    DLLLOCAL ~QoreChainOriginScope();

    DLLLOCAL QoreChainOriginScope(const QoreChainOriginScope&) = delete;
    DLLLOCAL QoreChainOriginScope& operator=(const QoreChainOriginScope&) = delete;

private:
    ThreadData* td;
    QoreChainOrigin saved;
};

//! marks the current thread as the root of a core worker thread whose loop runs no Qore code below its work items
//! (qore#8257)
DLLLOCAL void qore_set_thread_worker_root();

//! returns true if the current thread's root or applied capture is not known to be clean (qore#8257)
/** Used to tag the call references and closures that host code creates on such a thread
*/
DLLLOCAL bool qore_thread_chain_origin_not_clean();

//! returns the current thread's root origin, narrowed by the captures applied (qore#8257)
DLLLOCAL QoreChainOrigin qore_thread_chain_origin();

//! counts a stack location of an external module on the current thread's stack (qore#8257)
/** @return the thread data that counted it (to give to qore_thread_external_frame_leave()), or nullptr
*/
DLLLOCAL ThreadData* qore_thread_external_frame_enter();
//! uncounts a stack location of an external module that qore_thread_external_frame_enter() counted (qore#8257)
/** Called on the thread that counted it (asserted); on another thread it does nothing (the count stays: fails closed)
*/
DLLLOCAL void qore_thread_external_frame_leave(ThreadData* td);

//! returns 0 if the code that calls it is the code of the Program with the ID \a owner_id and the chain is clean
//! for the attestation with the mask bit \a bit, -1 if not (qore#8257)
DLLLOCAL int qore_attestation_check_intern(uint64_t bit, qore_program_id_t owner_id, QoreAttestationReason* reason);

//! returns the origin of the chain for a snapshot of an attestation: QCO_UNKNOWN unless the code that calls it is
//! attested (qore#8257)
DLLLOCAL QoreChainOrigin qore_attestation_snapshot_intern(uint64_t bit, qore_program_id_t owner_id);

//! returns true if the code that calls it may create a host attestation: the code of a Program that is not a
//! module's, neither sandboxed nor restricted, on a chain that is known and free of untrusted code (qore#8257)
/** @param owner set to the Program of the calling code
    @param reason set to the reason if not
*/
DLLLOCAL bool qore_attestation_caller_may_create(QoreProgram*& owner, QoreAttestationReason& reason);

class ResolvedCallReferenceNode;

//! returns a new call reference that calls \a callback and carries the host attestation's tag: the code that it
//! runs is never attested (HostAttestation::untrusted(), qore#8257)
DLLLOCAL ResolvedCallReferenceNode* qore_make_attest_untrusted_call(const ResolvedCallReferenceNode* callback,
    ExceptionSink* xsink);

//! returns true if a call reference or closure carries the host attestation's tag (qore#8257)
DLLLOCAL bool qore_call_reference_is_attest_untrusted(const ResolvedCallReferenceNode* ref);

#endif
