/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QC_HostAttestation.h

    Qore Programming Language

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

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/


#ifndef _QORE_CLASS_HOSTATTESTATION_H
#define _QORE_CLASS_HOSTATTESTATION_H

#include "qore/intern/QoreChainOrigin.h"

#include <cassert>
#include <vector>

DLLLOCAL extern qore_classid_t CID_HOSTATTESTATION;
DLLLOCAL extern QoreClass* QC_HOSTATTESTATION;
DLLLOCAL QoreClass* initHostAttestationClass(QoreNamespace& ns);

DLLLOCAL extern qore_classid_t CID_HOSTATTESTATIONSNAPSHOT;
DLLLOCAL extern QoreClass* QC_HOSTATTESTATIONSNAPSHOT;
DLLLOCAL QoreClass* initHostAttestationSnapshotClass(QoreNamespace& ns);

//! The maximum number of host attestations that a process can create in its lifetime (qore#8257)
/** The index of an attestation is its bit in the captured chain origins (QoreChainOrigin::mask) and in the masks of
    the allowed Programs; indices are never reused, so that a capture made for one attestation never matches another
*/
static constexpr unsigned QORE_MAX_HOST_ATTESTATIONS = 64;

//! The private data of a HostAttestation object (qore#8257)
/** Immutable once created: the owner Program and the allowed set are given by ID, which is never reused
*/
class DLLLOCAL QoreHostAttestation : public AbstractPrivateData {
public:
    //! creates the attestation with the given index; the IDs of the owner and of the allowed Programs
    DLLLOCAL QoreHostAttestation(unsigned index, qore_program_id_t owner_id, std::vector<qore_program_id_t>&& allowed)
            : index(index), owner_id(owner_id), allowed(std::move(allowed)) {
        assert(index < QORE_MAX_HOST_ATTESTATIONS);
    }

    //! returns the attestation's bit in the chain origin masks
    DLLLOCAL uint64_t bit() const {
        return static_cast<uint64_t>(1) << index;
    }

    //! returns the ID of the owner Program
    DLLLOCAL qore_program_id_t getOwnerId() const {
        return owner_id;
    }

    //! returns the IDs of the allowed Programs (the owner first)
    DLLLOCAL const std::vector<qore_program_id_t>& getAllowed() const {
        return allowed;
    }

    //! returns 0 if the code that calls it is attested, -1 if not
    DLLLOCAL int check(QoreAttestationReason* reason = nullptr) const {
        return qore_attestation_check_intern(bit(), owner_id, reason);
    }

private:
    const unsigned index;
    const qore_program_id_t owner_id;
    const std::vector<qore_program_id_t> allowed;
};

//! The private data of a HostAttestationSnapshot object: the origin captured, bound to its attestation (qore#8257)
class DLLLOCAL QoreHostAttestationSnapshot : public AbstractPrivateData {
public:
    //! takes a new reference to \a att
    DLLLOCAL QoreHostAttestationSnapshot(QoreHostAttestation* att, const QoreChainOrigin& origin)
            : att(att), origin(origin) {
        att->ref();
    }

    DLLLOCAL const QoreHostAttestation* getAttestation() const {
        return att;
    }

    DLLLOCAL const QoreChainOrigin& getOrigin() const {
        return origin;
    }

protected:
    DLLLOCAL virtual ~QoreHostAttestationSnapshot() {
        att->deref();
    }

private:
    QoreHostAttestation* att;
    const QoreChainOrigin origin;
};

//! returns the name of a reason code (qore#8257)
DLLLOCAL const char* qore_attestation_reason_name(QoreAttestationReason reason);

#ifdef DEBUG
//! The stages of the creation of a host attestation at which a debug hook can run code (qore#8257)
enum QoreAttestationCreationStage : int {
    //! the index is reserved; the lookup of references and closures does not count their flag yet
    QACS_INDEX_RESERVED = 0,
    //! the lookup counts the flag; no Program has the attestation's bit yet
    QACS_LOOKUP_NOTED = 1,
    //! the allowed Programs have the bit; captures do not compute origins yet (qore_host_attestation_used)
    QACS_MASKS_SET = 2,
    //! the owner of the index is published and captures compute origins; the attestation is not allocated yet
    QACS_USED_SET = 3,
};

//! Makes the next creation of a host attestation call \a call at \a stage on the creating thread (debug builds, for
//! tests of captures that interleave with the creation; qore#8257)
/** @param stage a QoreAttestationCreationStage value, or -1 with \a call nullptr to remove the hook
    @param call the code to call, referenced here; nullptr to remove the hook
*/
DLLLOCAL void qore_dbg_attest_set_creation_hook(int stage, const ResolvedCallReferenceNode* call,
    ExceptionSink* xsink);
#endif

//! creates a host attestation for the calling code's Program (qore#8257); see SandboxManager::createHostAttestation()
DLLLOCAL QoreObject* qore_create_host_attestation_object(const QoreListNode* also_trusted, ExceptionSink* xsink);

#endif
