/* -*- mode: c++; indent-tabs-mode: nil -*- */
/* Copyright (C) 2026 Qore Technologies, s.r.o.; see COPYING.MIT for license terms. */

#ifndef _QORE_SANDBOX_PROVENANCE_H
#define _QORE_SANDBOX_PROVENANCE_H

#include <qore/QoreSandboxManager.h>
#include <qore/QoreParseOptions.h>
#include <vector>

class AbstractQoreNode;
class ResolvedCallReferenceNode;
class QoreSandboxContext;

//! Immutable intersections; the constituent managers remain live, referenced policies.
class QoreSandboxComposition {
public:
    //! Returns a referenced intersection, flattening and deduplicating its borrowed arguments.
    DLLLOCAL static QoreSandboxManager* combine(const std::vector<QoreSandboxManager*>& managers);
    DLLLOCAL static bool same(const QoreSandboxManager* a, const QoreSandboxManager* b);
    DLLLOCAL static const std::vector<QoreSandboxManager*>* members(const QoreSandboxManager* manager);

    //! Gives a new manager the isolation domain of the sandbox that governs the code that creates it, if any
    //! (qore#6536)
    DLLLOCAL static void inheritIsolationDomain(QoreSandboxManager* sm);
};

class QoreProgram;

//! Captures provenance, returning nullptr when no sandbox governs execution and no origin is recorded.
/** @param code_pgm the Program whose code an object created now runs (its class's), or nullptr: if it is a library
    module's, the functional-domain restrictions of the creating code are recorded too (qore#6520)
*/
DLLLOCAL QoreSandboxContext* qore_capture_sandbox_provenance(const QoreProgram* code_pgm = nullptr);
//! Records the functional-domain restrictions of the code that creates a call reference to library module code
/** Called by the constructor of each run-time call reference class once the reference is complete (qore#6520); does
    nothing if \a code_pgm, the Program whose code the reference runs, is not a library module's (or is nullptr) or
    if the creating code has no restrictions
*/
DLLLOCAL void qore_capture_call_reference_origin(const ResolvedCallReferenceNode* ref, const QoreProgram* code_pgm);
//! Returns the Program whose code a closure runs: the Program that defines it (qore#6520)
DLLLOCAL const QoreProgram* qore_closure_code_program(const ResolvedCallReferenceNode* closure);
//! Returns the functional-domain restrictions of the code that creates an object or call reference now (qore#6520)
DLLLOCAL QoreParseOptions qore_creation_origin_restrictions();
//! Captures a runtime call reference without changing the public subclass layout.
DLLLOCAL void qore_capture_call_reference_provenance(const ResolvedCallReferenceNode* ref);
DLLLOCAL void qore_release_call_reference_provenance(const ResolvedCallReferenceNode* ref);
//! Returns a referenced context, or nullptr.
DLLLOCAL QoreSandboxContext* qore_get_call_reference_provenance(const ResolvedCallReferenceNode* ref);
//! Returns the tenant of a sandbox: \c "d:<domain>" for a sandbox with an isolation domain, \c "s:<serials>" for one
//! without (a tenant of its own, identified by the serial numbers of its managers), or an empty string for none
/** The runtime APIs that report on or act on process-wide state (the operations of the async I/O controller, threads)
    give sandboxed code only the state of its own tenant (qore#6750)
*/
/** @param build_domain the domain of the tenant that entered the trusted build that the code runs in, if any: it
    counts when the sandbox has no domain of its own (qore#6536)
*/
DLLLOCAL std::string qore_sandbox_tenant_id(const QoreSandboxManager* sm, const std::string* build_domain = nullptr);

//! Returns the tenant (qore_sandbox_tenant_id()) of the sandbox that governs the calling code, or an empty string
DLLLOCAL std::string qore_caller_tenant_id();

DLLLOCAL ResolvedCallReferenceNode* qore_bind_sandbox_call(const ResolvedCallReferenceNode* callback, bool trusted,
    ExceptionSink* xsink);
//! Creates a capability that runs a fixed callback as a trusted build (see SandboxManager::createTrustedBuildCall())
/** Raises SANDBOX-CAPABILITY-ERROR and returns nullptr if the creation is refused
*/
DLLLOCAL ResolvedCallReferenceNode* qore_create_trusted_build_call(const ResolvedCallReferenceNode* callback,
    ExceptionSink* xsink);
//! Creates a capability that starts a fixed callback in a new thread that no sandbox governs
/** See SandboxManager::createSystemThreadCall(); raises SANDBOX-CAPABILITY-ERROR and returns nullptr if the creation is
    refused
*/
DLLLOCAL ResolvedCallReferenceNode* qore_create_system_thread_call(const ResolvedCallReferenceNode* callback,
    ExceptionSink* xsink);
//! The immutable strong callback edge of a bound call reference, or nullptr for other call references.
DLLLOCAL const ResolvedCallReferenceNode* qore_get_sandbox_bound_callback(const AbstractQoreNode* callback);

//! A capability established outside sandbox execution may mask only pre-existing policy provenance.
class QoreSandboxTrustedPolicyHelper {
public:
    DLLLOCAL QoreSandboxTrustedPolicyHelper();
    DLLLOCAL ~QoreSandboxTrustedPolicyHelper();
    QoreSandboxTrustedPolicyHelper(const QoreSandboxTrustedPolicyHelper&) = delete;
    QoreSandboxTrustedPolicyHelper& operator=(const QoreSandboxTrustedPolicyHelper&) = delete;
private:
    const QoreSandboxProvenanceHelper* old_boundary;
    unsigned old_depth;
    QoreSandboxPolicyBarrierHelper barrier;
};

#endif
