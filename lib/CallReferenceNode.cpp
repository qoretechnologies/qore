/* -*- indent-tabs-mode: nil -*- */
/*
    CallReferenceNode.cpp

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

#include "qore/Qore.h"
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreListNodeEvalOptionalRefHolder.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreNamespaceIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/qore_aot_deps.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QorePseudoMethods.h"
#include "qore/intern/QoreDotEvalOperatorNode.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreChainOrigin.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QC_ThreadCapabilityScope.h"

#include <type_traits>
#include <typeinfo>
#include <cstring>
#include <set>
#include <shared_mutex>
#include <vector>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace {
struct CallReferenceProvenanceRegistry {
    std::shared_mutex mutex;
    std::unordered_map<const ResolvedCallReferenceNode*, QoreSandboxContext*> contexts;
    //! the call references created in a detached call that left out the trusting sandboxes of their creator, and so
    //! record no provenance (qore#7882; see qore_call_reference_created_detached())
    std::unordered_set<const ResolvedCallReferenceNode*> detached;
};

// Process lifetime: call references can be released by other static destructors. Entries own only contexts,
// never call references, and are removed when their call reference loses its last strong reference.
CallReferenceProvenanceRegistry& call_reference_provenance_registry() {
    static auto* registry = new CallReferenceProvenanceRegistry;
    return *registry;
}

// a child process created with fork() can take the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkSharedMutex> call_reference_provenance_fork_handler(
    call_reference_provenance_registry().mutex, QFLR_CALL_REFERENCE_PROVENANCE, "call_reference_provenance");

//! the number of entries in the registry, and QORE_CRP_ATTEST_BIT once a host attestation exists (qore#8257)
/** One load tells a call that nothing is recorded for any reference: the bit makes the lookup also test the reference's
    own flag of an unclean origin (see qore_call_reference_attest_unclean_origin())
*/
std::atomic<size_t> call_reference_provenance_count{0};
//! the size of CallReferenceProvenanceRegistry::detached, so that no lookup locks the registry while it is empty
std::atomic<size_t> call_reference_detached_count{0};

//! the bit of call_reference_provenance_count that is set once a host attestation exists (qore#8257)
constexpr size_t QORE_CRP_ATTEST_BIT = static_cast<size_t>(1) << (sizeof(size_t) * 8 - 1);

//! returns true if the registry has entries
QORE_INTERN_ALWAYS_INLINE bool call_reference_provenance_entries(size_t count) {
    return count & ~QORE_CRP_ATTEST_BIT;
}

//! creates the context that a reference or closure flagged with an unclean origin gets from the lookup (qore#8257)
/** A context that carries nothing but the host attestation's tag: it restricts nothing and is governed by no manager.
    Shared by every flagged reference and never destroyed (one reference is never released); created by the first
    host attestation (qore_call_reference_provenance_note_attestation()), before the lookup can return it

    @throw std::bad_alloc only before it was created once
*/
QoreSandboxContext* attest_unclean_origin_context() {
    static QoreSandboxContext* context = [] () {
        std::unique_ptr<QoreSandboxContext> c(new QoreSandboxContext(false, false,
            QoreSandboxContext::ModuleCleanupFlagsOnly::Flags));
        c->reference = true;
        c->attest_untrusted.store(true, std::memory_order_relaxed);
        return c.release();
    }();
    return context;
}
}

//! returns true if the reference or closure was created on a thread whose chain origin was not clean (qore#8257)
/** See qore_capture_call_reference_origin(); a closure by its type code (only QoreClosureBase's constructor gives
    NT_RUNTIME_CLOSURE), a reference of an internal class as qore_get_resolved_call_reference_intern() finds it; a
    binding (SandboxManager::bindCall(), a capability) has the flag of the callback that it binds, so that binding a
    flagged callback needs no registry entry while no attestation exists, and a capability registered again is
    returned as it is; any other has no flag

    Every call through a reference makes this test once an attestation exists (qore_get_call_reference_provenance()),
    so the final classes of the references that the library creates are tested first, by their type_info object
    (qore_get_listed_call_reference_intern()), with no virtual call; the binding (a virtual call) and the
    dynamic_cast are left to the other classes: the classes of modules and the base classes of the parse tree
*/
static bool qore_call_reference_attest_unclean_origin(const ResolvedCallReferenceNode* ref) {
    if (ref->getType() == NT_RUNTIME_CLOSURE) {
        return static_cast<const QoreClosureBase*>(ref)->attestUncleanOrigin();
    }
    if (const ResolvedCallReferenceNodeIntern* intern = qore_get_listed_call_reference_intern(ref)) {
        return intern->attestUncleanOrigin();
    }
    // a binding is never bound again (qore_bind_sandbox_call() unwraps it), so this recurses at most once
    if (const ResolvedCallReferenceNode* bound = qore_get_sandbox_bound_callback(ref)) {
        return qore_call_reference_attest_unclean_origin(bound);
    }
    // no listed class, and no binding (no internal class overrides getSandboxBoundCallback())
    const ResolvedCallReferenceNodeIntern* intern = dynamic_cast<const ResolvedCallReferenceNodeIntern*>(ref);
    return intern && intern->attestUncleanOrigin();
}

int qore_call_reference_provenance_note_attestation() {
    if (call_reference_provenance_count.load(std::memory_order_relaxed) & QORE_CRP_ATTEST_BIT) {
        return 0;
    }
    try {
        attest_unclean_origin_context();
    } catch (std::bad_alloc&) {
        return -1;
    }
    call_reference_provenance_count.fetch_or(QORE_CRP_ATTEST_BIT, std::memory_order_release);
    return 0;
}

void qore_capture_call_reference_provenance(const ResolvedCallReferenceNode* ref) {
    // in a detached call, the context that the creation would have recorded without it (qore#7882)
    QoreSandboxContext* undetached = nullptr;
    std::unique_ptr<QoreSandboxContext> context(qore_capture_sandbox_provenance(nullptr, false, nullptr,
        &undetached));
    if (undetached) {
        undetached->deref();
        // a reference created in a detached call records no provenance: it is marked as such, so that a walk of the
        // host does not take the object that it is bound to as the host's own (qore#7882)
        if (!context) {
            auto& registry = call_reference_provenance_registry();
            std::unique_lock<std::shared_mutex> lock(registry.mutex);
            if (registry.detached.insert(ref).second) {
                call_reference_detached_count.fetch_add(1, std::memory_order_relaxed);
            }
            return;
        }
    }
    if (!context) {
        return;
    }
    context->reference = true;
    auto& registry = call_reference_provenance_registry();
    std::unique_lock<std::shared_mutex> lock(registry.mutex);
    registry.contexts.emplace(ref, context.get());
    context.release();
    call_reference_provenance_count.fetch_add(1, std::memory_order_relaxed);
}

static void qore_capture_call_reference_origin_intern(const ResolvedCallReferenceNode* ref,
        const QoreProgram* code_pgm);

//! tags a call reference or closure for the host attestation's walk (qore#8257); see
//! QoreSandboxContext::attest_untrusted
/** @param ref the reference
    @param creator_id 0: untrusted code created it (or code on a thread that is not clean); else the ID of the Program
    whose code created it (see QoreSandboxContext::attest_creator_id)
*/
[[gnu::noinline, gnu::cold]] static void qore_tag_call_reference_attest_untrusted(const ResolvedCallReferenceNode* ref,
        qore_program_id_t creator_id = 0, uint64_t origin_mask = ~static_cast<uint64_t>(0)) {
    auto& registry = call_reference_provenance_registry();
    // the context that the reference's construction recorded, if any: only the constructing thread adds or changes it
    if (call_reference_provenance_entries(call_reference_provenance_count.load(std::memory_order_relaxed))) {
        std::unique_lock<std::shared_mutex> lock(registry.mutex);
        auto i = registry.contexts.find(ref);
        if (i != registry.contexts.end()) {
            if (creator_id || ~origin_mask) {
                if (creator_id) {
                    i->second->attest_creator_id = creator_id;
                }
                i->second->attest_origin_mask &= origin_mask;
            } else {
                i->second->attest_untrusted.store(true, std::memory_order_relaxed);
            }
            return;
        }
    }
    // a context that carries nothing but the tag: it restricts nothing and is governed by no manager
    std::unique_ptr<QoreSandboxContext> context(new QoreSandboxContext(false, false,
        QoreSandboxContext::ModuleCleanupFlagsOnly::Flags));
    context->reference = true;
    if (creator_id || ~origin_mask) {
        context->attest_creator_id = creator_id;
        context->attest_origin_mask = origin_mask;
    } else {
        context->attest_untrusted.store(true, std::memory_order_relaxed);
    }
    std::unique_lock<std::shared_mutex> lock(registry.mutex);
    registry.contexts.emplace(ref, context.get());
    context.release();
    call_reference_provenance_count.fetch_add(1, std::memory_order_relaxed);
}

bool qore_capture_call_reference_origin(const ResolvedCallReferenceNode* ref, const QoreProgram* code_pgm) {
#ifdef DEBUG
    qore_dbg_closure_creation_fail_point();
#endif
    qore_capture_call_reference_origin_intern(ref, code_pgm);
    // the host attestation (qore#8257) for a reference or closure to code of a Program that is not a module's
    if (!code_pgm || qore_program_is_module_inline(code_pgm)) {
        return false;
    }
    // created by untrusted code: the code that calls it later is not attested (a reference to code that is untrusted
    // itself is not tagged, as its frame shows when it runs); only once restricted or sandboxed code ever existed in
    // the process, which no untrusted creator can precede
    if ((qore_program_restrictions_seen.load(std::memory_order_relaxed)
                || qore_sandboxed_code_present.load(std::memory_order_relaxed))
            && !qore_program_code_is_untrusted(code_pgm) && qore_calling_code_is_untrusted_besides(code_pgm)) {
        qore_tag_call_reference_attest_untrusted(ref);
        return false;
    }
    // created on a thread whose chain origin is not clean (a thread or work that untrusted code may have started):
    // the reference's flag, which the lookup turns into the tag once a host attestation exists, so that the creation
    // records nothing, takes no lock and allocates nothing, and a call of the reference pays nothing for it until then
    // (qore_get_call_reference_provenance()); whether or not restricted code or an attestation exists yet
    const QoreChainOrigin origin = qore_thread_chain_origin();
    if (!origin.isClean()) {
        return true;
    }
    // and a reference that the code of another Program that is not a module's creates to it records that Program, if
    // it is not in every allowed set that the code's Program is in (identity: an unrestricted Program outside the
    // allowed set of an attestation); the masks are 0 until an attestation exists, which is tested first
    // (and a reference or closure created on a thread whose origin is clean, but not for every attestation of the
    // code: a thread that such a Program started records that origin)
    if (!qore_host_attestation_used.load(std::memory_order_acquire)) {
        return false;
    }
    const uint64_t code_mask = qore_program_private::get(*const_cast<QoreProgram*>(code_pgm))
        ->attestation_mask.load(std::memory_order_acquire);
    if (!code_mask) {
        return false;
    }
    // both are recorded when both lack bits: the walk ANDs them
    qore_program_id_t creator_id = 0;
    const QoreProgram* creator = getProgram();
    if (creator && creator != code_pgm && !qore_program_is_module_inline(creator)
            && (qore_program_private::get(*const_cast<QoreProgram*>(creator))
                ->attestation_mask.load(std::memory_order_acquire) & code_mask) != code_mask) {
        creator_id = creator->getProgramId();
    }
    const uint64_t origin_mask = (origin.mask & code_mask) != code_mask ? origin.mask : ~static_cast<uint64_t>(0);
    if (creator_id || ~origin_mask) {
        qore_tag_call_reference_attest_untrusted(ref, creator_id, origin_mask);
    }
    return false;
}

static void qore_capture_call_reference_origin_intern(const ResolvedCallReferenceNode* ref,
        const QoreProgram* code_pgm) {
    // only a reference whose code runs where the creating code is not on the stack records anything, and then only
    // for restricted creating code
    QoreParseOptions origin = qore_creation_origin_for(code_pgm);
    // or code without restrictions of its own on a thread that carries restrictions for the creation of Programs, which
    // count for the Programs that that code creates, and so for those that the reference's calls create (qore#8023):
    // for a reference whose origin is looked up (to builtin code or to module code)
    // (the process flag first: nothing more is looked up while no Program ever had a restriction)
    if (!origin && !(qore_program_restrictions_seen.load(std::memory_order_relaxed)
            && (!code_pgm || qore_program_is_module_inline(code_pgm)) && qore_thread_carries_program_creation_seen())) {
        return;
    }
    // and the restrictions that a Program that the creating code would create takes, which the creation of a Program
    // and the parsing of code in the reference's calls count instead while the record holds: code that may lift the
    // restrictions of its children keeps that in the call references that it creates (qore#7039); a reference to
    // module code is module code for the record (see qore_resolve_program_creation_record()); resolved before the
    // registry is locked, as it walks the thread's stack; not resolved: the origin restrictions count (fails closed)
    QoreProgramCreationRecord creation;
    qore_resolve_program_creation_record(creation, code_pgm != nullptr);
    // the own code of a library module creates the reference for its caller: the origin restrictions are the caller's,
    // which do not count for the code of a Program that is not a module's that a call of the reference enters, as they
    // do not when library code calls that code directly (qore#9229); code compiled in another Program that runs in the
    // module's Program is not the module's own code (runtime_runs_library_own_code())
    const QoreProgram* creator_pgm = getProgram();
    const bool library_origin = origin && qore_program_is_library_module(creator_pgm)
        && runtime_runs_library_own_code(creator_pgm);
    auto& registry = call_reference_provenance_registry();
    // the context that the reference's construction captured, if any (under a sandbox, the sandbox provenance, see
    // qore_capture_call_reference_provenance()); only the thread that constructs the reference adds or changes its
    // entry, so it is still there, unchanged, when the registry is locked again below
    QoreSandboxContext* existing = nullptr;
    if (call_reference_provenance_entries(call_reference_provenance_count.load(std::memory_order_relaxed))) {
        std::shared_lock<std::shared_mutex> lock(registry.mutex);
        auto i = registry.contexts.find(ref);
        if (i != registry.contexts.end()) {
            existing = i->second;
        }
    }
    if (existing) {
        // the restrictions for the creation of Programs that it counts, with those of the creating code: if they
        // could not be resolved, the origin restrictions that it adds count (fails closed); as merged for a copy of
        // an object (see qore_object_private::setCopyProvenance()); merged before the registry is locked, as it can
        // allocate (the context is not yet applied by any call)
        // (if the lists of exemptions cannot be merged, no record is kept: all of the origin restrictions count, with
        // no exemption, and all that both records found, which the origin restrictions need not include; fails
        // closed; qore#8023)
        QoreProgramCreationRecord merged = QoreProgramCreationRecord::mergeOrNone(existing->program_creation,
            existing->origin_restrictions, creation, origin);
        std::unique_lock<std::shared_mutex> lock(registry.mutex);
        existing->program_creation = std::move(merged);
        // only if all of its origin restrictions are those that the library code records here: the others count for
        // all code (fails closed)
        existing->library_origin = library_origin && !existing->origin_restrictions;
        existing->origin_restrictions |= origin;
        return;
    }
    std::unique_ptr<QoreSandboxContext> context(new QoreSandboxContext(false));
    context->origin_restrictions = origin;
    context->library_origin = library_origin;
    context->program_creation = std::move(creation);
    context->reference = true;
    std::unique_lock<std::shared_mutex> lock(registry.mutex);
    registry.contexts.emplace(ref, context.get());
    context.release();
    call_reference_provenance_count.fetch_add(1, std::memory_order_relaxed);
}

void qore_release_call_reference_provenance(const ResolvedCallReferenceNode* ref) {
    if (call_reference_detached_count.load(std::memory_order_relaxed)) {
        auto& registry = call_reference_provenance_registry();
        std::unique_lock<std::shared_mutex> lock(registry.mutex);
        if (registry.detached.erase(ref)) {
            call_reference_detached_count.fetch_sub(1, std::memory_order_relaxed);
        }
    }
    if (!call_reference_provenance_entries(call_reference_provenance_count.load(std::memory_order_relaxed))) {
        return;
    }
    QoreSandboxContext* context = nullptr;
    auto& registry = call_reference_provenance_registry();
    {
        std::unique_lock<std::shared_mutex> lock(registry.mutex);
        auto i = registry.contexts.find(ref);
        if (i != registry.contexts.end()) {
            context = i->second;
            registry.contexts.erase(i);
            call_reference_provenance_count.fetch_sub(1, std::memory_order_relaxed);
        }
    }
    if (context) {
        context->deref();
    }
}

//! returns the restricting options of a Program that is not a module's, or none for a module's Program or nullptr
/** The code of a Program that is not a module's runs with that Program on the stack, which decides for it and records
    nothing; the Program that creates a value runs the creating code
*/
static QoreParseOptions qore_non_module_program_restrictions(const QoreProgram* pgm) {
    return pgm && !qore_program_is_module_inline(pgm) ? qore_program_private::getParseOptions(*pgm)
        : QoreParseOptions();
}

static const QoreMethod* qore_call_reference_code_method(const ResolvedCallReferenceNode* rcr);

// returns the restrictions of a callable or object: with \a recorded_origin, also those that module or builtin code
// recorded when it created the value for the code that called it (qore_callable_origin_restrictions_po()), otherwise
// only those of the code that authored it (qore_callable_authored_restrictions_po(), qore#7056)
static QoreParseOptions qore_callable_restrictions_po(const QoreValue v, bool recorded_origin) {
    // only the restricting options are domains: not the positive options (PO_ALLOW_*) or PO_IN_MODULE
    static_assert(std::is_trivially_destructible_v<QoreParseOptions>,
        "code run at exit can use the object: it must have no destructor (qore#8448)");
    const QoreParseOptions restricting = QoreParseOptions(QDOM_ALL) & ~QoreParseOptions::POSITIVE_OPTIONS
        & ~QoreParseOptions(PO_IN_MODULE);
    QoreParseOptions rv;
    switch (v.getType()) {
        case NT_FUNCREF:
        case NT_RUNTIME_CLOSURE: {
            const ResolvedCallReferenceNode* rcr = v.get<const ResolvedCallReferenceNode>();
            // the restrictions recorded when it was created, for module or builtin code
            // (qore_capture_call_reference_origin())
            if (recorded_origin) {
                QoreSandboxContext* context = qore_get_call_reference_provenance(rcr);
                if (context) {
                    rv = context->origin_restrictions;
                    context->deref();
                }
            }
            // the Program whose code it runs, and the Program that created it, which the reference keeps alive: the
            // code of a restricted Program, or a reference that it created to the code of another Program (a method of
            // an object of a class that the host imported into it, for example)
            // the Program whose code it runs: for a method, the source Program of its class, referenced, as it can be
            // deleted while the reference exists; otherwise a Program that the reference keeps alive
            const QoreMethod* m = qore_call_reference_code_method(rcr);
            if (m) {
                const QoreClass* cls = m->getClass();
                QoreProgram* code_pgm = qore_class_private::get(*cls)->getReferencedSourceProgram();
                if (code_pgm) {
                    rv |= qore_non_module_program_restrictions(code_pgm);
                    code_pgm->deref();
                } else {
                    rv |= qore_non_module_program_restrictions(cls->getProgram());
                }
            } else {
                rv |= qore_non_module_program_restrictions(qore_call_reference_code_program(rcr));
            }
            // the Program of the reference is not its author: for a method reference it is the Program of the object,
            // for a closure the Program that was current when it was created (that of a restricted subclass for code of
            // a module that runs a method of its object); the author is the code that the reference runs (above: the
            // method that a call dispatches to on the object's class, the Program that defines a closure or a
            // function) and the code that created it (below) (qore#7056, qore#7087)
            if (recorded_origin) {
                rv |= qore_non_module_program_restrictions(rcr->getProgram());
            }
            // the code that created a run-time reference, if it is the code of a Program that is not a module's: a
            // reference that restricted code created to a method of an object of another Program (one lent to it)
            const ResolvedCallReferenceNodeIntern* intern = dynamic_cast<const ResolvedCallReferenceNodeIntern*>(rcr);
            const QoreParseOptions* creator_po = intern ? intern->getNonModuleCreatorParseOptions() : nullptr;
            if (creator_po) {
                rv |= *creator_po;
            }
            break;
        }
        case NT_OBJECT: {
            const QoreObject* obj = v.get<const QoreObject>();
            const qore_object_private* priv = qore_object_private::get(*obj);
            // set when the object is constructed and not changed after
            if (recorded_origin && priv->sandbox_provenance) {
                rv = priv->sandbox_provenance->origin_restrictions;
            }
            // and those recorded for the calls of the builtin methods that its class inherits (qore#7039)
            if (recorded_origin && priv->builtin_origin) {
                rv |= priv->builtin_origin->origin_restrictions;
            }
            // the Program that created it, which the object keeps alive: also for an object of a class that the host
            // imported into it, which records nothing (an object of a builtin class records the restrictions of the
            // code that created it, qore#7039); an object is authored by the code of its
            // class, whichever code creates it: the Program that is current when it is created can be that of a
            // restricted caller for which module code creates it (in a method of an object of a restricted subclass,
            // for example), and an object of a module or builtin class runs only that code (qore#7056)
            if (recorded_origin) {
                rv |= qore_non_module_program_restrictions(obj->getProgram());
            }
            // the source Program of its class, referenced, as it can be deleted while the object exists
            const qore_class_private* qc = qore_class_private::get(*obj->getClass());
            QoreProgram* code_pgm = qc->getReferencedSourceProgram();
            if (code_pgm) {
                rv |= qore_non_module_program_restrictions(code_pgm);
                code_pgm->deref();
            }
            break;
        }
        default:
            return QoreParseOptions();
    }
    return rv & restricting;
}

//! returns true if the code that \a rcr runs is compiled in a sandboxed Program
static bool qore_callable_code_is_sandboxed(const ResolvedCallReferenceNode* rcr) {
    // the Program whose code it runs, as in qore_callable_restrictions_po()
    const QoreMethod* m = qore_call_reference_code_method(rcr);
    if (!m) {
        return qore_program_is_sandboxed(qore_call_reference_code_program(rcr));
    }
    const QoreClass* cls = m->getClass();
    if (QoreProgram* code_pgm = qore_class_private::get(*cls)->getReferencedSourceProgram()) {
        const bool rv = qore_program_is_sandboxed(code_pgm);
        code_pgm->deref();
        return rv;
    }
    return qore_program_is_sandboxed(cls->getProgram());
}

bool qore_callable_is_sandboxed(const QoreValue v) {
    qore_type_t t = v.getType();
    if (t != NT_FUNCREF && t != NT_RUNTIME_CLOSURE) {
        return false;
    }
    const ResolvedCallReferenceNode* rcr = v.get<const ResolvedCallReferenceNode>();
    // the code that made it, which chose the call; the code of a module makes its own calls, also when it runs for
    // sandboxed code.  The Program of the reference is that of its creator, but for a reference to a method, which
    // keeps the creator's Program apart (captureCreatorView()).  A closure is not a ResolvedCallReferenceNodeIntern:
    // it counts only by the Program of its code, below
    if (const ResolvedCallReferenceNodeIntern* intern = dynamic_cast<const ResolvedCallReferenceNodeIntern*>(rcr)) {
        if (intern->getNonModuleCreatorParseOptions()) {
            const QoreProgram* creator = intern->getCreatorParseOptions()->creator_pgm;
            if (qore_program_is_sandboxed(creator ? creator : rcr->getProgram())) {
                return true;
            }
        }
    }
    // the call of a call reference enters the Program that created it when that Program is sandboxed
    // (QoreCallReferenceCreatorEntry): in addition to the test above, the creator's Program counts for a call
    // reference to a function or a method, also a builtin one, but not for a closure; a bound callback also counts
    // by the code that it holds
    const ResolvedCallReferenceNode* held = rcr;
    while (const ResolvedCallReferenceNode* h = qore_get_call_reference_held_callback(held)) {
        held = h;
    }
    if (held->getType() != NT_RUNTIME_CLOSURE) {
        const QoreProgram* creator = qore_call_reference_creator_program(held);
        if (creator && qore_program_is_sandboxed(creator)) {
            return true;
        }
    }
    if (held != rcr && qore_callable_code_is_sandboxed(held)) {
        return true;
    }
    return qore_callable_code_is_sandboxed(rcr);
}

QoreParseOptions qore_callable_origin_restrictions_po(const QoreValue v) {
    return qore_callable_restrictions_po(v, true);
}

QoreParseOptions qore_callable_authored_restrictions_po(const QoreValue v) {
    return qore_callable_restrictions_po(v, false);
}

int64 qore_callable_origin_restrictions(const QoreValue v) {
    return qore_callable_origin_restrictions_po(v).getLo();
}

bool qore_call_reference_created_detached(const ResolvedCallReferenceNode* ref) {
    if (!call_reference_detached_count.load(std::memory_order_relaxed)) {
        return false;
    }
    auto& registry = call_reference_provenance_registry();
    std::shared_lock<std::shared_mutex> lock(registry.mutex);
    return registry.detached.count(ref) != 0;
}

bool qore_call_reference_has_provenance(const ResolvedCallReferenceNode* ref) {
    const size_t count = call_reference_provenance_count.load(std::memory_order_relaxed);
    if (!count) {
        return false;
    }
    if (call_reference_provenance_entries(count)) {
        auto& registry = call_reference_provenance_registry();
        std::shared_lock<std::shared_mutex> lock(registry.mutex);
        if (registry.contexts.find(ref) != registry.contexts.end()) {
            return true;
        }
    }
    return (count & QORE_CRP_ATTEST_BIT) && qore_call_reference_attest_unclean_origin(ref);
}

#ifdef DEBUG
bool qore_call_reference_has_recorded_provenance(const ResolvedCallReferenceNode* ref) {
    if (!call_reference_provenance_entries(call_reference_provenance_count.load(std::memory_order_relaxed))) {
        return false;
    }
    auto& registry = call_reference_provenance_registry();
    std::shared_lock<std::shared_mutex> lock(registry.mutex);
    return registry.contexts.find(ref) != registry.contexts.end();
}
#endif

namespace {
//! the lookup of qore_get_call_reference_provenance(), with the test of the reference's flag of an unclean origin
//! given by the caller (qore#8257)
/** @param attest_unclean_origin returns the reference's flag; called only once an attestation exists
*/
template <typename AttestUncleanOrigin>
QORE_INTERN_ALWAYS_INLINE QoreSandboxContext* qore_get_call_reference_provenance_intern(
        const ResolvedCallReferenceNode* ref, AttestUncleanOrigin attest_unclean_origin) {
    const size_t count = call_reference_provenance_count.load(std::memory_order_acquire);
    if (!count) {
        return nullptr;
    }
    // once a host attestation exists, a reference or closure created on a thread whose chain origin was not clean
    // carries the attestation's tag (qore#8257, see qore_capture_call_reference_origin())
    const bool attest = count & QORE_CRP_ATTEST_BIT;
    if (call_reference_provenance_entries(count)) {
        auto& registry = call_reference_provenance_registry();
        std::shared_lock<std::shared_mutex> lock(registry.mutex);
        auto i = registry.contexts.find(ref);
        if (i != registry.contexts.end()) {
            // the context recorded for it gets the tag (monotonic, so concurrent lookups agree); the context can also
            // be the provenance of an object (qore_sandbox_owned_creation_context() returns the owner's), which then
            // carries the tag as well, which fails closed: it only makes an attestation refuse more.  A reference
            // with the unclean-origin flag gets an entry only where a sandbox manager governed its creation, whose
            // context the attestation refuses in any case (qore_sandbox_context_is_untrusted()); the tag keeps the
            // context's attestation state the reference's, should a context without a manager ever get here
            if (attest && !i->second->attest_untrusted.load(std::memory_order_relaxed) && attest_unclean_origin()) {
                i->second->attest_untrusted.store(true, std::memory_order_relaxed);
            }
            i->second->ref();
            return i->second;
        }
    }
    if (attest && attest_unclean_origin()) {
        QoreSandboxContext* context = attest_unclean_origin_context();
        context->ref();
        return context;
    }
    return nullptr;
}
}

QoreSandboxContext* qore_get_call_reference_provenance(const ResolvedCallReferenceNode* ref) {
    return qore_get_call_reference_provenance_intern(ref,
        [ref] () { return qore_call_reference_attest_unclean_origin(ref); });
}

#include <cstdlib>
#include <cstring>

OptionalCallReferenceAccessHelper::OptionalCallReferenceAccessHelper(ExceptionSink* xsink,
        ResolvedCallReferenceNode* ref) : xsink(xsink), ref(ref) {
    if (!ref->optRef()) {
        xsink->raiseException("CALL-REFERENCE-ERROR", "Cannot access a call reference that has already been deleted");
        this->ref = nullptr;
    }
}

CallReferenceCallNode::CallReferenceCallNode(const QoreProgramLocation* loc, QoreValue n_exp,
        QoreParseListNode* n_args) : ParseNode(loc, NT_FUNCREFCALL), exp(n_exp), parse_args(n_args) {
}

CallReferenceCallNode::CallReferenceCallNode(const QoreProgramLocation* loc, QoreValue n_exp, QoreListNode* n_args)
        : ParseNode(loc, NT_FUNCREFCALL), exp(n_exp), args(n_args) {
}

CallReferenceCallNode::~CallReferenceCallNode() {
    //printd(5, "CallReferenceCallNode::~CallReferenceCallNode() this: %p exp: %p '%s' type: %d refs: %d\n", this,
    //  exp, get_type_name(exp), get_node_type(exp), exp->reference_count());
    // only a node deleted without being released holds values here; see derefImpl()
    exp.discard(nullptr);
    if (parse_args) {
        parse_args->deref(nullptr);
    }
    if (args) {
        args->deref(nullptr);
    }
}

bool CallReferenceCallNode::derefImpl(ExceptionSink* xsink) {
    // a background thread releases the copy of its call when the call returns: the last reference to an object that
    // the closure captured or that an argument holds runs the object's destructor here, and an exception that it
    // raises is the thread's; with no sink it aborted a debug build
    exp.discard(xsink);
    exp = QoreValue();
    if (parse_args) {
        parse_args->deref(xsink);
        parse_args = nullptr;
    }
    if (args) {
        args->deref(xsink);
        args = nullptr;
    }
    return true;
}

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
// returns -1 for exception raised, 0 = OK
int CallReferenceCallNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("call reference call (%p)", this);
    return 0;
}

// if del is true, then the returned QoreString*  should be deleted, if false, then it must not be
QoreString* CallReferenceCallNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

// returns the type name as a c string
const char* CallReferenceCallNode::getTypeName() const {
    return "call reference call";
}

void CallReferenceCallNode::resolveParseArgs() {
    if (!parse_args || args) {
        return;
    }
    bool has_eval_entries = false;
    for (size_t i = 0; i < parse_args->size(); ++i) {
        if (parse_args->get(i).needsEval()) {
            has_eval_entries = true;
            break;
        }
    }
    args = has_eval_entries
        ? qore_list_private::newList(true)
        : new QoreListNode(autoTypeInfo);
    for (size_t i = 0; i < parse_args->size(); ++i) {
        QoreValue v = parse_args->get(i);
        v.refSelf();
        args->push(v, nullptr);
    }
}

// evalImpl(): return value requires a deref(xsink) if not 0
//! Returns true if the call reference or closure \a r runs user code only: a closure, or a reference to a function or
//! method that has no builtin variant (qore#8002)
static bool qore_call_ref_targets_user_code(const ResolvedCallReferenceNode* r, qore_type_t type) {
    if (type == NT_RUNTIME_CLOSURE) {
        return true;
    }
    const QoreFunction* f = r->getFunction();
    return f && f->hasUser() && !f->hasBuiltin();
}

QoreValue CallReferenceCallNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

template <bool LexicalInvocation>
QORE_INTERN_ALWAYS_INLINE QoreValue CallReferenceCallNode::evalImplInternal(RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink) const {
    assert(needs_deref);
    assert(!parse_args || args
        || !"CallReferenceCallNode::evalImpl(): parse_args set but args is null; "
           "call resolveParseArgs() after AOT deserialization");
    ValueEvalRefHolder lv(rc, exp, xsink);
    if (*xsink) {
        return QoreValue();
    }
    // a call reference or closure read from a variable is borrowed; the arguments are evaluated after it, and an
    // argument can assign the variable another value (c(c = NOTHING), c(c = other)), which releases the only reference
    // to the closure before it runs, so the call holds its own reference to a borrowed callable while its arguments
    // need evaluation: the call runs the closure that the expression gave, as in every other execution mode
    ValueHolder borrowed_callable(xsink);
    if (!lv.isTemp() && lv->hasNode() && args && args->needs_eval()) {
        borrowed_callable = lv->refSelf();
    }
    // a temporary call reference or closure that is called lives until the end of the statement, as a temporary
    // receiver does
    QoreStatementTempScope::holdReceiver(exp, lv, xsink);

    qore_type_t type = lv->getType();
    if (type != NT_FUNCREF && type != NT_RUNTIME_CLOSURE) {
        qore_raise_not_call_reference(xsink, loc, *lv);
        return QoreValue();
    }
    // An evaluated call reference is resolved, as in qore_check_call_target(); parse nodes are never values.
    assert(dynamic_cast<ResolvedCallReferenceNode*>(lv->getInternalNode()));
    auto* r = static_cast<ResolvedCallReferenceNode*>(lv->getInternalNode());
    // only a call while sandbox provenance is recorded for some call reference, and whose arguments need evaluation,
    // takes the cold path, which evaluates the arguments of a call of user code with provenance first (qore#8002)
    if (call_reference_provenance_count.load(std::memory_order_relaxed) && args && args->needs_eval()) [[unlikely]] {
        return invokeWithProvenance<LexicalInvocation>(rc, r, type, xsink);
    }
    return invokeResolved<LexicalInvocation>(rc, r, args, xsink);
}

template <bool LexicalInvocation>
QORE_INTERN_ALWAYS_INLINE QoreValue CallReferenceCallNode::invokeResolved(RuntimeConfig& rc,
        const ResolvedCallReferenceNode* r, QoreListNode* call_args, ExceptionSink* xsink) const {
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    if (runtime_arg_names) {
        LexicalSemanticPolicy policy;
        if constexpr (LexicalInvocation) {
            policy = getSemanticPolicy();
        }
        return qore_call_ref_invoke_named(r, call_args, *runtime_arg_names, policy, xsink);
    }
    if constexpr (LexicalInvocation) {
        return qore_resolved_call_reference_node_ops(r).invokeLexical(call_args, xsink, getSemanticPolicy());
    } else {
        return r->invoke(call_args, xsink);
    }
}

// the arguments of a call of user code (a closure, or a reference to a function or method that has user variants
// only) with sandbox provenance are evaluated here, by the calling code, before the call records the provenance
// (QoreSandboxProvenanceHelper): a builtin in an argument expression is then the calling code's own call for
// qore_get_builtin_call_site_program(), as when compiled code evaluates the arguments before the call, in every
// execution mode (qore#8002); default arguments are still evaluated by the called code.  Not for a builtin target,
// which resolves its variant from the arguments that the call evaluates itself
template <bool LexicalInvocation>
QORE_INTERN_NOINLINE QoreValue CallReferenceCallNode::invokeWithProvenance(RuntimeConfig& rc,
        const ResolvedCallReferenceNode* r, qore_type_t type, ExceptionSink* xsink) const {
    if (!qore_call_ref_targets_user_code(r, type) || !qore_call_reference_has_provenance(r)) {
        return invokeResolved<LexicalInvocation>(rc, r, args, xsink);
    }
    QoreListNodeEvalOptionalRefHolder pre_args(args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    // the call takes the values over, as a call that evaluates the arguments itself does (qore#9709)
    QoreCallArgsOffer offer(pre_args);
    return invokeResolved<LexicalInvocation>(rc, r, *pre_args, xsink);
}

QoreValue CallReferenceCallNode::evalRuntimeNamedWithArgs(QoreListNode* args, ExceptionSink* xsink) const {
    assert(runtime_arg_names);
    ReferenceHolder<QoreListNode> args_holder(args, xsink);
    ValueHolder callee(args ? args->shift() : QoreValue(), xsink);
    qore_type_t type = callee->getType();
    if (type != NT_FUNCREF && type != NT_RUNTIME_CLOSURE) {
        qore_raise_not_call_reference(xsink, loc, *callee);
        return QoreValue();
    }
    // An evaluated call reference is resolved, as in qore_check_call_target(); parse nodes are never values.
    assert(dynamic_cast<const ResolvedCallReferenceNode*>(callee->getInternalNode()));
    auto* r = static_cast<const ResolvedCallReferenceNode*>(callee->getInternalNode());
    RuntimeConfig& rc = rc_get_current_ref();
    // the location of this call is the location of the call stack frame of the called code
    QoreRcCallSiteHelper call_site(rc, loc);
    // the call takes the values over, as the AST interpreter's call does with the arguments that it evaluates itself
    QoreCallArgsOffer offer(*args_holder);
    return qore_call_ref_invoke_named(r, *args_holder, *runtime_arg_names, {}, xsink);
}

QoreValue CallReferenceCallNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<false>(rc, needs_deref, xsink);
}

QoreValue CallReferenceCallNode::evalLexical(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(rc, needs_deref, xsink);
}

QoreValue CallReferenceCallNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(rc_get_current_ref(), needs_deref, xsink);
}

int CallReferenceCallNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    parse_context.typeInfo = nullptr;
    parse_context.analysis.clear();
    QoreParseAnalysis arg_analysis;
    int err = parse_init_value(exp, parse_context);
    // a call of a code value (a closure or a call reference) in an expression that may not use user code is recorded
    // (qore#9207), unless the expression that gives the code has recorded a use already (ex: a closure)
    parse_context.recordUserCode("calls a code value");
    const QoreTypeInfo* expTypeInfo = parse_context.typeInfo;
    parse_context.analysis.clear();

    if (!err && expTypeInfo && codeTypeInfo && QoreTypeInfo::hasType(expTypeInfo)
        && !QoreTypeInfo::parseAccepts(codeTypeInfo, expTypeInfo)) {
        // raise parse exception
        QoreStringNode* desc = new QoreStringNode("invalid call; expression gives ");
        QoreTypeInfo::getThisType(expTypeInfo, *desc);
        desc->concat(", but a call reference or closure is required to make a call");
        qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
        err = -1;
    }

    if (parse_args) {
        // a named call binds its arguments by parameter name when it is made: the code that the expression gives is
        // only known then (M4 phase 3)
        if (parse_args->hasNamedArgs()) {
            const QoreParseListNode::arg_name_vec_t& names = parse_args->getArgNamesVector();
            runtime_arg_names = qore_intern_call_arg_names(name_vec_t(names.begin(), names.end()));
        }
        type_vec_t argTypeInfo;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_args->initArgs(parse_context, argTypeInfo, args) && !err) {
                err = -1;
            }
            arg_analysis = parse_context.analysis;
        }
        parse_args = nullptr;
    }

    // For typed code references (code<RetType(ArgTypes...)>), extract and
    // propagate the return type. This enables map/select and other functional
    // operators to preserve element type information through closure calls.
    {
        const QoreComplexCodeTypeInfo* cct = QoreTypeInfo::getComplexCodeType(expTypeInfo);
        parse_context.typeInfo = cct ? cct->getReturnType() : nullptr;
        // the return type of a typed code reference is no fact about the value that the call returns: such a variable
        // takes code that declares no return type, and a reference to a function with several variants if one of them
        // is compatible, while the call runs the variant that its arguments select
        if (parse_context.typeInfo && parse_context.typeInfo != autoTypeInfo) {
            ParseNarrowedTypeScope::note();
        }
    }
    parse_context.analysis.clear();
    if (arg_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}

// refuses a call of a reference that code that may not control threads created, to code that does not check it when
// it is entered (the code of another Program, builtin code), if the expression of the background operator makes it
// itself (qore#7087)
static int check_background_creator(const ResolvedCallReferenceNodeIntern* r, ExceptionSink* xsink) {
    const QoreParseOptions* po = r->getNonModuleCreatorParseOptions();
    return po && (*po & QoreParseOptions(QDOM_THREAD_CONTROL)) ? qore_check_background_direct_call(xsink) : 0;
}

//! returns the context that a reference created now by the code of \a pgm, the thread's current Program, records as
//! its creator's (see ResolvedCallReferenceNodeIntern::captureCreatorParseOptions())
/** One decision on the code creating the reference (runtime_caller_code_program()), which the creator keeps
    (QoreCallRefCreatorOptions::code): a call of a builtin call reference that runs in \a pgm is relieved with the
    domains that it read (qore_get_variant_denied_domains_intern(), qore#8553, qore#9013), and the creator's options
    are relieved with them for module code that runs with its module's override.  A reference that module code creates
    while it runs with the restrictions of a sandboxed caller runs with the permissions of that code, which uses the
    domains that its module declares; a reference that the caller's code creates to the module's code is not relieved
    (see qore_relieve_running_module_code_declared_domains()); the Program running the code is tested, not the Program
    of the reference, which is the object's for a method reference.  The options before the relief are kept for the
    restriction classes of uncontrolled APIs, which a class that the module declares does not lift (qore#7832)
*/
static QoreCallRefCreatorOptions qore_current_creator(ThreadData* td, const QoreProgram* pgm) {
    QoreCallRefCreatorOptions rv;
    rv.class_po = runtime_get_effective_parse_options_for(td, pgm);
    rv.code = runtime_caller_code_program(td, pgm);
    rv.po = pgm && runtime_get_module_call_program(td) == pgm
        ? qore_relieve_module_declared_domains(rv.class_po, &rv.code)
        : rv.class_po;
    return rv;
}

//! returns the effective parse options that a reference created now by the code of \a pgm, the thread's current
//! Program, records as its creator's (QoreCallRefCreatorOptions::po and class_po, as qore_current_creator() gives
//! them), without the decision on the code (QoreCallRefCreatorOptions::code is not set)
/** For the fast-path predicate (ResolvedCallReferenceNodeIntern::creatorContextIsCurrent()), which compares the options
    with QoreCallRefCreatorOptions::operator==() and the decision on the code itself, only when the creator's decision
    read domains; the code is decided here only if it can relieve the options
    (qore_relieve_running_module_code_declared_domains())
*/
static QoreCallRefCreatorOptions qore_current_creator_parse_options(ThreadData* td, const QoreProgram* pgm) {
    QoreCallRefCreatorOptions rv;
    rv.class_po = runtime_get_effective_parse_options_for(td, pgm);
    rv.po = qore_relieve_running_module_code_declared_domains(rv.class_po, td, pgm);
    return rv;
}

//! Returns true if calling a reference created by \a cpgm must enter \a cpgm first (qore#9709)
/** Only if \a cpgm is not the Program that the thread has entered, and has thread entry handlers (or had them when it
    was deleted) or is sandboxed: a call within a Program makes one comparison
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_creator_pgm_needs_entry(const ThreadData* td, const QoreProgram* cpgm) {
    if (!cpgm || qore_thread_entered_program(td, cpgm)) [[likely]] {
        return false;
    }
    return qore_program_private::hasOrHadThreadEntryHandlers(*cpgm) || qore_program_is_sandboxed(cpgm);
}

//! Calls the target of a call reference with the part that the reference's creating Program takes in it (qore#9709)
/** A function of its own, so that the data of the entry is on the stack only for such a call: code can call references
    through references to any depth.  See qore_call_for_creator()
*/
template <typename Args, typename Call>
static QORE_INTERN_NOINLINE QoreValue qore_call_in_creator_entry(QoreProgram* cpgm, Args args, ExceptionSink* xsink,
        const Call& call) {
    QoreCallReferenceCreatorEntry entry;
    if (entry.enter(qore_get_thread_data(), cpgm, xsink)) {
        return QoreValue();
    }
    return call(args);
}

//! Evaluates the arguments of a call of a reference that another Program created, in the caller's Program (qore#9709)
/** Before it is decided if the call needs the creating Program: an argument can give this Program its sandbox or its
    thread entry handlers, or take them away.  The call takes the evaluated arguments over as if it had evaluated them
    itself; the creating Program's part ends before those that it leaves, which are the caller's, are released
*/
template <typename Call>
static QORE_INTERN_NOINLINE QoreValue qore_call_for_creator_eval(QoreProgram* cpgm, const QoreListNode* args,
        ExceptionSink* xsink, const Call& call) {
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    eval_args.assignEval(args);
    if (*xsink) {
        return QoreValue();
    }
    args = *eval_args;
    QoreCallArgsOffer offer(eval_args);
    return qore_creator_pgm_needs_entry(qore_get_thread_data(), cpgm)
        ? qore_call_in_creator_entry(cpgm, args, xsink, call)
        : call(args);
}

//! Calls the target of a call reference; its creating Program is entered before if the call needs it (qore#9709)
/** @param ref the call reference
    @param args the arguments for the call; if they are not evaluated yet, they are evaluated here only if the thread
    has not entered the creating Program, before it is decided if the call needs it
    @param xsink receives any exceptions
    @param call makes the call with the arguments that it gets; it captures by value whatever it can, so that a call
    without an entry has nothing more in memory.  The entry handler of the creating Program and the evaluation of the
    arguments can run any code: the call itself refuses an object that they deleted, or whose class's Program they
    deleted
*/
template <typename Args, typename Call>
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_call_for_creator(const ResolvedCallReferenceNodeIntern* ref,
        Args args, ExceptionSink* xsink, const Call& call) {
    QoreProgram* cpgm = ref->getCreatorProgram();
    if (cpgm && !qore_thread_entered_program(qore_get_thread_data(), cpgm)) [[unlikely]] {
        // a list of temporary arguments is evaluated already
        if constexpr (std::is_same_v<Args, const QoreListNode*>) {
            if (args && args->needs_eval()) {
                return qore_call_for_creator_eval(cpgm, args, xsink, call);
            }
        }
        if (qore_creator_pgm_needs_entry(qore_get_thread_data(), cpgm)) {
            return qore_call_in_creator_entry(cpgm, args, xsink, call);
        }
    }
    return call(args);
}

ResolvedCallReferenceNodeIntern::~ResolvedCallReferenceNodeIntern() {
    if (owns_creator_pgm_depref && creator_pgm) {
        creator_pgm->depDeref();
    }
}

void ResolvedCallReferenceNodeIntern::captureCreatorParseOptions(bool caller_holds_creator_pgm) {
    ThreadData* td = qore_get_thread_data();
    QoreProgram* pgm = runtime_get_program(td);
    creator = qore_current_creator(td, pgm);
    // what a Program creates in a detached call that leaves its own sandbox out does not bind to the Program: a
    // reference to host code stays registrable, whatever the Program gets later (qore#9709)
    if (pgm && !qore_thread_detach_omits_program(td, pgm)) {
        creator_pgm = pgm;
        if (!caller_holds_creator_pgm) {
            pgm->depRef();
            owns_creator_pgm_depref = true;
        }
    }
    has_creator_po = true;
    creator_non_module = pgm && !qore_program_is_module_inline(pgm);
    creator_library = qore_creating_code_is_library_code(td, pgm);
    // only the code of a module's Program has the relief
    assert(!creator_non_module || creator.po == creator.class_po);
    // a carried record is checked first (creatorContextIsCurrentCarried())
    if (context_check != CCC_CARRIED) {
        context_check = creator_non_module ? CCC_NON_MODULE_CREATOR : CCC_MODULE_CREATOR;
    }
    // the run-time call reference classes call this from their constructors, when the reference is complete: a
    // reference to library module code records the restrictions of the code that creates it (qore#6520), and the
    // host attestation's flag (qore#8257)
    attest_unclean_origin = qore_capture_call_reference_origin(this, getOriginCodeProgram());
}

void ResolvedCallReferenceNodeIntern::captureCreatorView(QoreProgram* pgm, QoreObject* self,
        const QoreObject* bound) {
    assert(has_creator_po && !creator.creator_pgm && !creator.creator_self);
    if (!pgm) {
        return;
    }
    creator.creator_pgm = pgm;
    if (pgm != qore_object_private::get(*bound)->pgm) {
        pgm->depRef();
    }
    if (self) {
        creator.creator_self = self;
        if (self != bound) {
            self->tRef();
        }
    }
}

void ResolvedCallReferenceNodeIntern::releaseCreatorView(const QoreObject* bound) {
    if (creator.creator_self && creator.creator_self != bound) {
        creator.creator_self->tDeref();
    }
    if (creator.creator_pgm && creator.creator_pgm != qore_object_private::get(*bound)->pgm) {
        creator.creator_pgm->depDeref();
    }
    creator.creator_self = nullptr;
    creator.creator_pgm = nullptr;
}

// the predicate of the call paths that apply nothing of the reference's creator (qore#5578): a rule that makes the
// generic call path apply more of the creator's context, or of the calling code's, to the callee (such as the fixes of
// qore#7678, functions reached through a lent Program, and qore#7302, the immediate calling code) must be added here
// too, or the fast call through the reference would skip it
bool ResolvedCallReferenceNodeIntern::creatorContextIsCurrent(const QoreProgram* pgm) const {
    return creatorContextIsCurrent(qore_get_thread_data(), pgm);
}

// the part of the predicate after the kind of the creator's Program matched that of \a pgm: not library code that calls
// a reference that other code created, whose call marks its frame (QoreCallReferenceCallHelper, qore#9172), and the
// same options
QORE_INTERN_ALWAYS_INLINE bool ResolvedCallReferenceNodeIntern::creatorOptionsAreCurrent(ThreadData* td,
        const QoreProgram* pgm) const {
    if ((!creator_library && !creator_non_module && qore_program_is_library_module(pgm))
        || !(creator == qore_current_creator_parse_options(td, pgm))) {
        return false;
    }
    // the decision on the creating code is part of the creator context only if it read domains: the call of a
    // builtin call reference that runs in the Program of the creating code is relieved with them
    // (qore_get_variant_denied_domains_intern(), qore#9013), and they are only read with a Program.  A decision
    // without domains (nearly all references) relieves nothing, so the generic path relieves a call only as the
    // decision on its calling code does, as the fast path does; otherwise the decision on the code running now must
    // be the creator's: the same code, which read the same domains
    if (!creator.code.dom) [[likely]] {
        return true;
    }
    const QoreCallerCode code = runtime_caller_code_program(td, pgm);
    return creator.code.pgm == code.pgm && creator.code.dom == code.dom;
}

// the predicate after the provenance check: the common reference tests one byte, \c context_check, which also tells
// a reference that carries the record of a lent Program call, checked out of line (qore#8690)
template <bool carried_applied>
QORE_INTERN_ALWAYS_INLINE bool ResolvedCallReferenceNodeIntern::creatorContextIsCurrentIntern(ThreadData* td,
        const QoreProgram* pgm) const {
    // a gated cross-Program call must enter creator_pgm via the generic dispatch path (qore#9709)
    if (qore_creator_pgm_needs_entry(td, creator_pgm)) [[unlikely]] {
        return false;
    }
    unsigned char check = context_check;
    // a reference that its own code calls in place applies no creator context
    if (check == CCC_NONE) {
        return true;
    }
    // the kind of the creator's Program is the value of the byte; a carried record never matches it
    if (check == static_cast<unsigned char>(pgm && !qore_program_is_module_inline(pgm))) {
        return creatorOptionsAreCurrent(td, pgm);
    }
    return check == CCC_CARRIED && creatorContextIsCurrentCarried(td, pgm, carried_applied);
}

bool ResolvedCallReferenceNodeIntern::creatorContextIsCurrent(ThreadData* td, const QoreProgram* pgm) const {
    assert(td == qore_get_thread_data() && pgm == runtime_get_program(td));
    // the sandbox provenance and the origin restrictions recorded for the reference, which a call applies
    // (QoreSandboxProvenanceHelper); a reference has a recorded context from its construction on, or never, and a
    // reference flagged with an unclean origin gets the host attestation's tag once the first attestation exists
    // (qore#8257); tested first, so that a call path that relies on this predicate to skip QoreSandboxProvenanceHelper
    // (the call-reference entries of AOT code) never skips recorded provenance or the tag, also of a reference that
    // records no creator context
    // the reference reads its own flag: no test of its class (qore_call_reference_attest_unclean_origin())
    if (QoreSandboxContext* context = qore_get_call_reference_provenance_intern(this,
            [this] () { return attestUncleanOrigin(); })) {
        context->deref();
        return false;
    }
    return creatorContextIsCurrentIntern<false>(td, pgm);
}

bool ResolvedCallReferenceNodeIntern::creatorContextIsCurrentCarriedApplied(ThreadData* td,
        const QoreProgram* pgm) const {
    assert(td == qore_get_thread_data() && pgm == runtime_get_program(td));
    // see creatorContextIsCurrent(); the reference reads its own flag, as there
    if (QoreSandboxContext* context = qore_get_call_reference_provenance_intern(this,
            [this] () { return attestUncleanOrigin(); })) {
        context->deref();
        return false;
    }
    return creatorContextIsCurrentIntern<true>(td, pgm);
}

// the record of a lent Program call that the reference carries, which its dispatch pushes for each call (qore#8690):
// only a call path that applies it itself may skip the dispatch (the runtime's fast call through a reference that it
// holds the Program of, qore_rt_try_call_function_reference_held(), and the admission of the fast call that the
// record was applied for, qore_carried_lent_call_applied())
QORE_INTERN_NOINLINE bool ResolvedCallReferenceNodeIntern::creatorContextIsCurrentCarried(ThreadData* td,
        const QoreProgram* pgm, bool applied) const {
    if (!applied && !qore_carried_lent_call_applied(td, this)) {
        return false;
    }
    if (!has_creator_po) {
        return true;
    }
    // the same kind of Program, then the rest of the creator context (creatorOptionsAreCurrent())
    return creator_non_module == (pgm && !qore_program_is_module_inline(pgm)) && creatorOptionsAreCurrent(td, pgm);
}

int ResolvedCallReferenceNodeIntern::checkBackgroundCreator(ExceptionSink* xsink) const {
    return check_background_creator(this, xsink);
}

//! returns the Program whose code a user function runs, or nullptr for a builtin function
static const QoreProgram* qore_function_code_program(const QoreFunction* f) {
    const AbstractQoreFunctionVariant* v = f ? f->first() : nullptr;
    const UserVariantBase* uvb = v ? v->getUserVariantBase() : nullptr;
    return uvb ? uvb->pgm : nullptr;
}

//! returns the Program whose code a method runs: the Program that defines its class, nullptr for a builtin class
static const QoreProgram* qore_method_code_program(const QoreMethod* m) {
    const QoreClass* cls = m ? m->getClass() : nullptr;
    if (!cls) {
        return nullptr;
    }
    const QoreProgram* pgm = cls->getSourceProgram();
    return pgm ? pgm : cls->getProgram();
}

const QoreProgram* ResolvedCallReferenceNodeIntern::getOriginCodeProgram() const {
    return qore_call_reference_code_program(this);
}

const QoreProgram* LocalStaticMethodCallReferenceNode::getOriginCodeProgram() const {
    return qore_method_code_program(method);
}

const QoreProgram* LocalFunctionCallReferenceNode::getOriginCodeProgram() const {
    return qore_function_code_program(uf);
}

const QoreProgram* RunTimeResolvedMethodReferenceNode::getOriginCodeProgram() const {
    // the method that a call dispatches to on the object's class (see qore_call_reference_code_program())
    return qore_call_reference_code_program(this);
}

bool qore_closure_note_execution_program(const ResolvedCallReferenceNode* closure, const QoreProgram* exec_pgm) {
    const QoreFunction* f = closure->getFunction();
    const AbstractQoreFunctionVariant* v = f ? f->first() : nullptr;
    const UserVariantBase* uvb = v ? v->getUserVariantBase() : nullptr;
    if (!uvb || !uvb->pgm || !exec_pgm || exec_pgm == uvb->pgm) {
        return false;
    }
    // (the flag is set before the closure can be called: it is published with the closure)
    if (!(uvb->fast_call_blocks.load(std::memory_order_relaxed) & UserVariantBase::FAST_CALL_BLOCK_RUNS_FOREIGN)) {
        uvb->fast_call_blocks.fetch_or(UserVariantBase::FAST_CALL_BLOCK_RUNS_FOREIGN, std::memory_order_release);
    }
    return true;
}

const QoreProgram* qore_closure_code_program(const ResolvedCallReferenceNode* closure) {
    // a closure's code is that of the Program that defines it (see qore_call_reference_code_program())
    const QoreProgram* pgm = qore_function_code_program(closure->getFunction());
    return pgm ? pgm : closure->getProgram();
}

AbstractCallReferenceNode::AbstractCallReferenceNode(bool n_needs_eval,
        qore_type_t n_type) : AbstractQoreNode(n_type, false, n_needs_eval) {
}

AbstractCallReferenceNode::AbstractCallReferenceNode(bool n_needs_eval, bool n_there_can_be_only_one,
        qore_type_t n_type) : AbstractQoreNode(n_type, false, n_needs_eval, n_there_can_be_only_one) {
}

AbstractCallReferenceNode::~AbstractCallReferenceNode() {
}

const ResolvedCallReferenceNode* AbstractCallReferenceNode::getSandboxBoundCallback() const {
    return nullptr;
}

// parse types should never be copied
AbstractQoreNode* AbstractCallReferenceNode::realCopy() const {
    assert(false);
    return nullptr;
}

bool AbstractCallReferenceNode::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    return is_equal_hard(v, xsink);
}

bool AbstractCallReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    assert(false);
    return false;
}

// get string representation (for %n and %N), foff is for multi-line formatting offset, -1 = no line breaks
// the ExceptionSink is only needed for QoreObject where a method may be executed
// use the QoreNodeAsStringHelper class (defined in QoreStringNode.h) instead of using these functions directly
// returns -1 for exception raised, 0 = OK
int AbstractCallReferenceNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.sprintf("function reference (%p)", this);
    return 0;
}

// if del is true, then the returned QoreString*  should be deleted, if false, then it must not be
QoreString* AbstractCallReferenceNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    QoreString* rv = new QoreString;
    getAsString(*rv, foff, xsink);
    return rv;
}

QoreValue AbstractCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue AbstractCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    assert(false);
    return QoreValue();
}

// returns the type name as a c string
const char* AbstractCallReferenceNode::getTypeName() const {
    return getStaticTypeName();
}

bool AbstractCallReferenceNode::getAsBoolImpl() const {
    // check if we should do perl-style boolean evaluation
    if (qore_get_native_semantic_policy().strictBoolean())
        return false;
    return true;
}

bool ResolvedCallReferenceNode::derefImpl(ExceptionSink* xsink) {
    qore_release_call_reference_provenance(this);
    weakDeref();
    return false;
}

ParseObjectMethodReferenceNode::ParseObjectMethodReferenceNode(const QoreProgramLocation* loc, QoreValue n_exp,
        char* n_method) : AbstractParseObjectMethodReferenceNode(loc), exp(n_exp), method(n_method), qc(0), m(0) {
    free(n_method);
}

ParseObjectMethodReferenceNode::~ParseObjectMethodReferenceNode() {
    exp.discard(nullptr);
}

// returns a RunTimeObjectMethodReference or NULL if there's an exception
QoreValue ParseObjectMethodReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue ParseObjectMethodReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    // evaluate lvalue expression
    ValueEvalRefHolder lv(rc, exp, xsink);
    if (*xsink) {
        return QoreValue();
    }
    // the reference holds its object weakly; a temporary object lives until the end of the statement, so the
    // statement can call the reference
    QoreStatementTempScope::holdReceiver(exp, lv, xsink);

    return makeReference(*lv, xsink);
}

QoreValue ParseObjectMethodReferenceNode::makeReference(QoreValue val, ExceptionSink* xsink) const {
    if (brace_call) {
        return qore_make_brace_call_target(loc, val, method.c_str(), xsink);
    }
    if (brace_ref && qore_brace_reference_is_to_hash_code(val, brace_ref_hash)) {
        return qore_make_hash_code_reference(val, method.c_str(), xsink);
    }

    QoreObject* o = val.getType() == NT_OBJECT ? val.get<QoreObject>() : nullptr;
    if (!o) {
        // issue #995: a reference to a pseudo-method of the value, as a call of the method is a call of it
        return qore_make_pseudo_method_reference(loc, val, method.c_str(), xsink);
    }

    const QoreClass* oc = o->getClass();

    // the method of the declared class, resolved when parsing, for an object of that class, as for a call of the method
    // (AbstractMethodCallNode::exec()), also when it is inherited past a method of the name that is not accessible
    // here (qore#6680); a static method of it is bound to that class, as a call through the object is (qore#5990).
    // The class of the object can be another QoreClass of the declared class, with the same class ID: the copy of a
    // module's class imported into a Program, to which a compiled image resolves the declared class, while the object
    // has the module's own class; native code calls the method resolved for the class in this case as well
    // (qore_rt_same_class())
    if (m && (oc == qc || oc == m->getClass() || m->isStatic() || oc->getID() == qc->getID())) {
        return new RunTimeResolvedMethodReferenceNode(loc, o, m);
    }

    // otherwise the method is resolved for the class of each object, also an object of a subclass of the declared
    // class, which can override the method with one that is not accessible here (qore#6062)
    uint64_t class_id = qore_class_private::getAllocationId(*oc);
    if (rt_class_id.load(std::memory_order_acquire) == class_id) {
        if (rt_resolved) {
            return new RunTimeResolvedMethodReferenceNode(loc, o, rt_m);
        }
        return new RunTimeObjectMethodReferenceNode(loc, o, method.c_str());
    }

    return makeReferenceForClass(o, oc, class_id, xsink);
}

QoreValue ParseObjectMethodReferenceNode::makeReferenceForClass(QoreObject* o, const QoreClass* oc,
        uint64_t class_id, ExceptionSink* xsink) const {
    ClassAccess access = Public;
    const QoreMethod* om = oc->findMethod(method.c_str(), access);
    if (!om) {
        om = oc->findStaticMethod(method.c_str(), access);
        if (!om) {
            // issue #995: a pseudo-method of objects, such as className(), or a member with code: the call looks the
            // method up by name as a direct call does (a code member, then a pseudo-method)
            if (qore_object_has_pseudo_or_member_method(qore_class_private::get(*oc), method.c_str(),
                    runtime_get_class())) {
                return new RunTimeObjectMethodReferenceNode(loc, o, method.c_str(), true);
            }
            // the static methods of a class whose Program has been deleted are not found (qore#8592): the reference
            // looks the method up by name when it is called, and the call is refused as a direct call through the
            // object is
            if (qore_class_private::get(*oc)->ownerDeleted()) {
                return new RunTimeObjectMethodReferenceNode(loc, o, method.c_str());
            }
            xsink->raiseException(*loc, "OBJECT-METHOD-REFERENCE-ERROR", QoreValue(),
                "cannot resolve reference to %s::%s(): unknown method", o->getClassName(), method.c_str());
            return QoreValue();
        }
    }
    // the constructor, destructor and copy method of the object's class or of a base class (qore#6783)
    if (qore_class_private::checkReferenceable(*om, xsink)) {
        return QoreValue();
    }

    if (access > Public) {
        // the access check depends on the class context of the caller, so the result is not cached
        if (!qore_class_private::runtimeCheckPrivateClassAccess(*oc)) {
            // the method that a call of the method makes from here, also when the method found first is not
            // accessible here (qore#6704); not cached, as it depends on the class context of the caller
            if (const QoreMethod* pm = qore_class_private::get(*oc)->runtimeFindPublicCommittedMethod(
                    method.c_str())) {
                return new RunTimeResolvedMethodReferenceNode(loc, o, pm);
            }
            if (om->isPrivate()) {
                xsink->raiseException(*loc, "ILLEGAL-CALL-REFERENCE", QoreValue(),
                    "cannot create a call reference to %s %s::%s() from outside the class",
                    privpub(access), qore_class_private::get(*o->getClass())->memberDiagnosticName(),
                    method.c_str());
            } else {
                xsink->raiseException(*loc, "ILLEGAL-CALL-REFERENCE", QoreValue(),
                    "cannot create a call reference to %s::%s() because the parent class that implements the method "
                    "(%s::%s()) is privately inherited", qore_class_private::get(*o->getClass())->memberDiagnosticName(),
                    method.c_str(), qore_class_private::get(*om->getClass())->memberDiagnosticName(), method.c_str());
            }
            return QoreValue();
        }
    }

    bool resolved = oc == om->getClass();
    if (access == Public && !rt_class_id.load(std::memory_order_acquire)) {
        std::lock_guard<QoreForkSafeMutex> al(lck);
        if (!rt_class_id.load(std::memory_order_relaxed)) {
            rt_m = om;
            rt_resolved = resolved;
            rt_class_id.store(class_id, std::memory_order_release);
        }
    }

    if (resolved) {
        return new RunTimeResolvedMethodReferenceNode(loc, o, om);
    }
    return new RunTimeObjectMethodReferenceNode(loc, o, method.c_str());
}

//! checks the functional domains of a method that a call reference is taken to against the parsing Program
/** as for a call, the domains of all variants are checked if every variant has them; otherwise the variant that a
    call through the reference resolves is checked when it is called, against the context that created the reference
*/
static int check_call_reference_domain(const QoreProgramLocation* loc, QoreParseContext& parse_context,
        const QoreMethod* m) {
    const QoreFunction* f = qore_method_private::get(*m)->getFunction();
    int64 dom = f->parseGetUniqueFunctionality();
    if (!dom) {
        return 0;
    }
    QoreParseOptions denied = qore_program_private::parseDeniedDomains(parse_context.pgm, dom,
        f->parseGetUniqueDeclaredDomain(), f->parseGetUniqueImpliedDomain());
    if (!denied) {
        return 0;
    }
    parse_error(*loc, "parse options do not allow a call reference to method '%s::%s()'; functional domain: %s%s",
        m->getClass()->getName(), m->getName(), qore_describe_source_domains(denied.getLo()).c_str(),
        qore_uncontrolled_api_denial_note(denied.getLo() & ~dom).c_str());
    return -1;
}

int ParseObjectMethodReferenceNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    if (brace_call) {
        // part of a call, which records the use of code; what is called is known when the value is known
        parse_context.typeInfo = nullptr;
        int err = parse_init_value(exp, parse_context);
        parse_context.typeInfo = nullptr;
        return err;
    }
    // a call reference in an expression that may not use user code is recorded (qore#9207)
    parse_context.recordUserCode("creates a call reference");
    parse_context.typeInfo = nullptr;
    int err = parse_init_value(exp, parse_context);
    const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;

    if (QoreTypeInfo::hasType(argTypeInfo)) {
        // \x{"name"}() is \x.name() for a value that is not a hash (qore#9710)
        if (brace_ref && !QoreTypeInfo::parseAccepts(hashTypeInfo, argTypeInfo)) {
            brace_ref = false;
        }
        // as in QoreDotEvalOperatorNode::parseInitBraceCall()
        if (brace_ref) {
            const QoreTypeInfo* src = QoreTypeInfo::getTypeParameterSourceType(argTypeInfo);
            brace_ref_hash = qore_type_is_hash(src ? src : argTypeInfo);
        }
        if (objectTypeInfo && argTypeInfo && !QoreTypeInfo::parseAccepts(objectTypeInfo, argTypeInfo)) {
            // issue #995: a value that is not an object gives a reference to a pseudo-method of its type, as a call
            // of the method calls it; the type must have the pseudo-method, as for a call
            QoreClass* pqc;
            bool possible_match = false;
            // a hash can hold code with the name, which a direct call calls, as at parse time for a direct call
            if (!pseudo_classes_find_method(argTypeInfo, method.c_str(), pqc, possible_match) && !possible_match
                    && !QoreTypeInfo::parseAccepts(hashTypeInfo, argTypeInfo) && !err) {
                QoreStringNode* desc = new QoreStringNode("cannot take a call reference to pseudo-method '");
                desc->concat(method);
                desc->concat("()'; the expression gives ");
                QoreTypeInfo::getThisType(argTypeInfo, *desc);
                desc->concat(", which has no such method");
                qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
                err = -1;
            }
        } else {
            const QoreClass* n_qc = QoreTypeInfo::getUniqueReturnClass(argTypeInfo);
            if (n_qc) {
                qore_class_private* class_ctx = parse_context.oflag
                    ? qore_class_private::get(*const_cast<QoreClass*>(
                        QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
                    )
                    : parse_get_class_priv();
                if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*n_qc, class_ctx))
                    class_ctx = nullptr;

                // class access is checked internally
                m = qore_class_private::get(*const_cast<QoreClass*>(n_qc))->parseFindAnyMethod(method.c_str(),
                    class_ctx);
                // as for a call of the method (qore#6843)
                if (m && qore_class_private::parseCheckSandboxMethodAccess(loc, m, class_ctx, false,
                        qore_class_private::get(*n_qc)) && !err) {
                    err = -1;
                }
                if (m) {
                    if (!m->isStatic() && !strcmp(m->getName(), "copy")) {
                        parseException(*loc, "PARSE-ERROR", "cannot take a call reference to copy method %s::%s()",
                            n_qc->getName(), method.c_str());
                        if (!err) {
                            err = -1;
                        }
                    }
                    // check the functional domains of the method: a reference allows the call that naming the
                    // method would
                    if (check_call_reference_domain(loc, parse_context, m) && !err) {
                        err = -1;
                    }
                    // a method with abstract variants that its class does not implement is resolved for the class of
                    // the object when the reference is made, as a call of it is (QoreDotEvalOperatorNode): another
                    // parent class of the object's class implements them, and the abstract methods of the classes
                    // are resolved after this code is parsed, so that the method found here may not be the one that
                    // is called (qore#7206)
                    if (qore_class_private::parseNeedsReceiverDispatch(*n_qc, m)
                            || (!m->isStatic() && (qore_method_private::get(*m)->isAbstract()
                            || qore_class_private::get(*m->getClass())->hasUnimplementedAbstractVariants(
                                method.c_str())))) {
                        m = nullptr;
                    } else {
                        qc = n_qc;
                        // a normal method of a parent class found for a class whose abstract methods, once resolved,
                        // can give it a method of the name: the reference is bound once they are resolved, so that
                        // it calls the method that it calls at run time (qore#7411)
                        if (!m->isStatic()
                                && !qore_class_private::get(*m->getClass())->sameClass(
                                    *qore_class_private::get(*n_qc))
                                && !qore_class_private::parseCalledAsOwnMethod(*m, class_ctx)
                                && qore_class_private::get(*n_qc)->parseAbstractMethodPending(method.c_str())) {
                            QoreDeferredMethodBindContext ctx(parse_context);
                            qore_root_ns_private::get(*getRootNS())->parseDeferMethodBind(this,
                                [this, ctx]() -> int {
                                    QoreDeferredMethodBindScope scope(ctx);
                                    return parseDeferredMethodBind(scope.parse_context);
                                });
                        }
                    }
                } else {
                    // issue #995: a pseudo-method of objects, such as className(), or a member, which a direct call
                    // calls if it holds code; the reference is made for the object's class when the expression is
                    // evaluated
                    QoreClass* pqc;
                    const qore_class_private* mqc = nullptr;
                    ClassAccess maccess;
                    if (!pseudo_classes_find_method(NT_OBJECT, method.c_str(), pqc)
                            && !qore_class_private::get(*const_cast<QoreClass*>(n_qc))->parseFindMember(
                                method.c_str(), mqc, maccess)) {
                        parseException(*loc, "PARSE-ERROR", "no method %s::%s() is accessible in this context",
                            n_qc->getName(), method.c_str());
                        if (!err) {
                            err = -1;
                        }
                    }
                }
            }
        }
    }

    parse_context.typeInfo = getTypeInfo();
    return err;
}

int ParseObjectMethodReferenceNode::parseDeferredMethodBind(QoreParseContext& parse_context) {
    assert(qc && m);
    // the method that the reference calls now that the abstract methods are resolved, found as when it was parsed
    qore_class_private* class_ctx = parse_context.oflag
        ? qore_class_private::get(*const_cast<QoreClass*>(
            QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
        )
        : parse_get_class_priv();
    if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx)) {
        class_ctx = nullptr;
    }
    const QoreMethod* nm = qore_class_private::get(*const_cast<QoreClass*>(qc))->parseFindAnyMethod(method.c_str(),
        class_ctx);
    // the reference keeps the method found when it was parsed if the lookup finds no other normal method
    if (!nm || nm->isStatic() || nm == m) {
        return 0;
    }
    m = nm;
    int err = check_call_reference_domain(loc, parse_context, m);
    // as when the reference is parsed (qore#7206)
    if (qore_method_private::get(*m)->isAbstract()
            || qore_class_private::get(*m->getClass())->hasUnimplementedAbstractVariants(method.c_str())) {
        m = nullptr;
        qc = nullptr;
    }
    return err;
}

// returns a RunTimeObjectMethodReferenceNode or NULL if there's an exception
QoreValue ParseSelfMethodReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue ParseSelfMethodReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    QoreObject* o = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
    if (!o) {
        xsink->raiseException("OBJECT-ERROR", "cannot evaluate method reference '\\%s()' when not in an object "
            "context; if using 'background', evaluate the method reference before the 'background' statement",
            meth->getName());
        return QoreValue();
    }

    // meth may be null when this node is deserialized in an AOT binary (parse context not available);
    // in that case fall back to runtime method lookup by name
    if (!meth) {
        // a method that the class does not have is a pseudo-method or a member (issue #995)
        return new RunTimeObjectMethodReferenceNode(loc, o, method.c_str(),
            !o->getClass()->findMethod(method.c_str()));
    }

    // return class with method already found at parse time if known
    if (o->getClass() == meth->getClass()) {
        return new RunTimeResolvedMethodReferenceNode(loc, o, meth,
            rc.getClass() ? rc.getClass() : runtime_get_class());
    }

    // a method that the class does not have is a pseudo-method (issue #995)
    return new RunTimeObjectMethodReferenceNode(loc, o, meth->getName(), !o->getClass()->findMethod(meth->getName()));
}

int ParseSelfMethodReferenceNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // a call reference in an expression that may not use user code is recorded (qore#9207)
    parse_context.recordUserCode("creates a call reference");
    parse_context.typeInfo = callReferenceTypeInfo;
    if (!parse_context.oflag) {
        parse_error(*loc, "reference to object member '%s' when not in an object context", method.c_str());
        return -1;
    }
    if (qore_parse_check_self_method_use(loc, parse_context, "take a reference to", method.c_str())) {
        return -1;
    }
    // a reference to a method of the object needs an object (qore#8987)
    QoreParseObjectUseRecorder::parseUse();

    assert(!method.empty());
    qore_class_private* class_ctx = qore_class_private::get(
        *const_cast<QoreClass*>(QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
    );
    meth = class_ctx->parseResolveSelfMethod(loc, method.c_str(), class_ctx);
    if (!meth) {
        return -1;
    }
    // as for a call of the method (qore#6843)
    if (qore_class_private::parseCheckSandboxMethodAccess(loc, meth, class_ctx, false)) {
        return -1;
    }
    return check_call_reference_domain(loc, parse_context, meth);
}

ParseScopedSelfMethodReferenceNode::ParseScopedSelfMethodReferenceNode(const QoreProgramLocation* loc,
        NamedScope* n_nscope) : AbstractParseObjectMethodReferenceNode(loc), nscope(n_nscope), method(0) {
}

ParseScopedSelfMethodReferenceNode::~ParseScopedSelfMethodReferenceNode() {
    delete nscope;
}

//! returns the current object for a reference to its method \a m, or nullptr if an exception was raised
/** The object must be of the class of the method: the reference calls the method without looking it up in the class of
    the object
*/
static QoreObject* get_method_reference_object(const QoreMethod& m, RuntimeConfig& rc, ExceptionSink* xsink) {
    QoreObject* o = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
    if (!o) {
        xsink->raiseException("OBJECT-ERROR", "cannot evaluate method reference '\\%s::%s()' when not in an object "
            "context; if using 'background', evaluate the method reference before the 'background' statement",
            m.getClassName(), m.getName());
        return nullptr;
    }
    if (!qore_class_private::runtimeCheckSelfClassMembership(*m.getClass(),
            qore_class_private::get(*o->getClass()))) {
        xsink->raiseException("OBJECT-ERROR", "cannot evaluate method reference '\\%s::%s()' with an object of class "
            "'%s', which is not derived from '%s'", m.getClassName(), m.getName(), o->getClassName(),
            m.getClassName());
        return nullptr;
    }
    return o;
}

// returns a RunTimeObjectMethodReference or nullptr if there's an exception
QoreValue ParseScopedSelfMethodReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue ParseScopedSelfMethodReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    QoreObject* o = get_method_reference_object(*method, rc, xsink);
    if (!o) {
        return QoreValue();
    }
    return new RunTimeResolvedMethodReferenceNode(loc, o, method,
        rc.getClass() ? rc.getClass() : runtime_get_class());
}

int ParseScopedSelfMethodReferenceNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // a call reference in an expression that may not use user code is recorded (qore#9207)
    parse_context.recordUserCode("creates a call reference");
    parse_context.typeInfo = callReferenceTypeInfo;
    if (!parse_context.oflag) {
        parse_error(*loc, "reference to object member '%s' when not in an object context", nscope->getIdentifier());
        return -1;
    }
    if (qore_parse_check_self_method_use(loc, parse_context, "take a reference to", nscope->getIdentifier())) {
        return -1;
    }

    qore_class_private* class_ctx = qore_class_private::get(
        *const_cast<QoreClass*>(QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
    );
    method = class_ctx->parseResolveSelfMethod(loc, nscope);
    delete nscope;
    nscope = nullptr;
    if (!method) {
        return -1;
    }
    // as for a call of the method (qore#6843)
    if (qore_class_private::parseCheckSandboxMethodAccess(loc, method, class_ctx, false)) {
        return -1;
    }
    return check_call_reference_domain(loc, parse_context, method);
}

//! returns the class context that a call through a method call reference made by the code of class \a qc runs its
//! checks in, if it must be set: the code of a class whose source Program restricted a lent domain (qore#8007)
/** The call of a non-public method that the reference selects with the class context of its creator is the creator's
    call: it is checked against the owner rule of objects with lent state in that class context, not in the one of
    the code that calls the reference (code without a class context, or trusted code that it is given to as a
    callback)
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD const qore_class_private* qore_call_ref_lent_ctx(
        const qore_class_private* qc) {
    return qc && qc != qore_no_class_ctx() && qore_class_lent_gated(*qc) && qc != runtime_get_class() ? qc : nullptr;
}

//! makes the call of a method call reference with \a f, in the class context of its creator \a qc if it must be set
//! (qore_call_ref_lent_ctx(), qore#8007); a load and a branch while no class whose source Program restricted a lent
//! domain exists (qore_owner_rules_present)
template <typename F>
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_call_ref_eval_as_creator(const qore_class_private* qc, F f) {
    if (__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)) {
        if (const qore_class_private* ctx = qore_call_ref_lent_ctx(qc)) {
            ClassOnlySubstitutionHelper csh(ctx);
            return f();
        }
    }
    return f();
}

// the Program of a method call reference is a tagged pointer, whose low bit is a flag
static_assert(alignof(QoreProgram) > 2, "a QoreProgram pointer must have its two low bits free");

RunTimeResolvedMethodReferenceNode::RunTimeResolvedMethodReferenceNode(const QoreProgramLocation* loc,
        QoreObject* n_obj, const QoreMethod* n_method)
        : ResolvedCallReferenceNodeIntern(loc), obj(n_obj), method(n_method) {
    QoreProgram* creator;
    // the Program and the class context of the creating code with one thread-local lookup
    runtime_get_program_and_class(creator, qc);
    init(creator, runtime_get_stack_object());
}

RunTimeResolvedMethodReferenceNode::RunTimeResolvedMethodReferenceNode(const QoreProgramLocation* loc,
        QoreObject* n_obj, const QoreMethod* n_method, const qore_class_private* ctx)
        : ResolvedCallReferenceNodeIntern(loc), obj(n_obj), method(n_method), qc(ctx) {
    init(::getProgram(), runtime_get_stack_object());
}

RunTimeResolvedMethodReferenceNode::RunTimeResolvedMethodReferenceNode(const QoreProgramLocation* loc,
        QoreObject* n_obj, const QoreMethod* n_method, const qore_class_private* ctx, QoreObject* creator_self)
        : ResolvedCallReferenceNodeIntern(loc), obj(n_obj), method(n_method), qc(ctx) {
    init(::getProgram(), creator_self);
}

void RunTimeResolvedMethodReferenceNode::init(QoreProgram* creator, QoreObject* creator_self) {
    QoreProgram* opgm = qore_object_private::get(*obj)->pgm;
    // reuse obj->tRef() when creator == opgm, or our own creator->depRef() below when !isUniquelyUser() (qore#9709)
    const bool already_held = creator && (creator == opgm || !qore_method_private::get(*method)->isUniquelyUser());
    // the restrictions that a call of the reference is checked against: those of the creating context (#5803)
    captureCreatorParseOptions(already_held);
    printd(5, "RunTimeResolvedMethodReferenceNode::RunTimeResolvedMethodReferenceNode() this: %p obj: %p\n", this, obj);
    // the class context of the creator selects the variants of a call wherever it is made: with none, only the
    // public variants, not those that the class context of the caller could select.  The class is referenced, as it
    // can belong to another Program than the object, which releases it when it is deleted, while the reference can
    // be called afterwards; as for a static method call reference (qore#6622), the class only, not its Program
    if (qc) {
        qc->ref();
    } else {
        qc = qore_no_class_ctx();
    }
    obj->tRef();
    // the code that a builtin method called through the reference creates objects for (qore#9565)
    captureCreatorView(creator, creator_self, obj);
    // created in the object's own Program, the usual case, or a user method: the reference runs there, as before,
    // and needs no reference of its own to the Program (the object holds one)
    // the class context of a creator whose source Program can restrict a lent domain (qore#8007): see PGM_LENT_CTX
    const uintptr_t lent_ctx = qc != qore_no_class_ctx() && qc->lent_gate ? PGM_LENT_CTX : 0;
    if (creator == opgm || qore_method_private::get(*method)->isUniquelyUser()) {
        pgm_ref = reinterpret_cast<uintptr_t>(opgm) | lent_ctx;
        return;
    }
    // a builtin method of a reference created with no Program runs with none
    if (!creator) {
        pgm_ref = lent_ctx;
        return;
    }
    // a builtin method runs in the Program of the code that creates the reference, not in the object's: a builtin
    // object belongs to the Program it was created for, which need not be the Program of the code that uses it (a
    // reflection handle belongs to the Program it describes), and a call of the reference must not run in that
    // Program with its parse options and so as code of that Program; a weak reference, as a strong one could cause
    // a recursive reference
    creator->depRef();
    pgm_ref = reinterpret_cast<uintptr_t>(creator) | PGM_CREATOR | lent_ctx;
}

template <typename F>
QORE_INTERN_NOINLINE QoreValue RunTimeResolvedMethodReferenceNode::evalFlagged(RuntimeConfig& rc, F f) const {
    QoreProgram* pgm_ctx = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_FLAGS);
    if ((pgm_ref & PGM_CREATOR) && pgm_ctx == rc_get_current_program(rc)) {
        pgm_ctx = nullptr;
    }
    // the call is the creator's (qore#8007) once a class whose source Program restricted a lent domain exists
    if ((pgm_ref & PGM_LENT_CTX) && __builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)) {
        return qore_call_ref_eval_as_creator(qc, [&] () {
            return f(pgm_ctx);
        });
    }
    return f(pgm_ctx);
}

RunTimeResolvedMethodReferenceNode::~RunTimeResolvedMethodReferenceNode() {
    printd(5, "RunTimeResolvedMethodReferenceNode::~RunTimeResolvedMethodReferenceNode() this: %p obj: %p\n", this, obj);
    // released here and not in derefImpl(), which keeps the dereference of the usual reference, which holds no
    // Program, free of an extra call; the weak reference only keeps the Program's memory
    if (pgm_ref & PGM_CREATOR) {
        reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_FLAGS)->depDeref();
    }
    if (qc != qore_no_class_ctx()) {
        const_cast<qore_class_private*>(qc)->deref(false, false, false);
    }
    releaseCreatorView(obj);
    obj->tDeref();
}

// inline in the calls of the reference (defined before them); the exceptions are raised out of line
QORE_INTERN_ALWAYS_INLINE int RunTimeResolvedMethodReferenceNode::checkObject(ExceptionSink* xsink) const {
    if (!obj) {
        return 0;
    }
    const qore_object_private* opriv = qore_object_private::get(*obj);
    // the status is read inline, without the exported call of QoreObject::isValid() (#5692)
    if (opriv->status == OS_DELETED) {
        // the method of the reference, as the call names it (qore_object_private::startCall())
        opriv->raiseDeletedCall(qore_class_private::get(*method->getClass()), method->getName(), xsink);
        return -1;
    }
    // the call is decided as a direct call through the object, which looks the method up in the object's class
    // (qore_class_private::getMethodForEval()): refused once the Program that owns that class has been deleted
    // (qore#8098)
    const qore_class_private* cls = qore_class_private::get(*opriv->theclass);
    return cls->runtimeObjectCallOwnerLive() ? 0 : cls->runtimeCheckObjectCallOwner(*method, xsink);
}

QoreValue RunTimeResolvedMethodReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // a user method runs in the Program that defines its class, also when that Program has released the class: the
        // call raises PROGRAM-ERROR once that Program has been deleted.  A builtin method runs as a direct call in the
        // Program that created the reference: called there, it is not given a Program, so it runs as a direct call
        // there does, with the runtime parse options in effect; called from another Program, it runs in the creating
        // Program with its parse options, as a static method call reference does (StaticMethodCallReferenceNode)
        // the flags are tested in the value loaded for the Program, which is masked in place: a reference without them
        // pays nothing more
        uintptr_t pgm_val = pgm_ref;
        if (pgm_val & PGM_FLAGS) [[unlikely]] {
            pgm_val &= ~PGM_LENT_CTX;
            // a reference to a builtin method of an object of another Program, and the reference of the code of a class
            // whose source Program restricted a lent domain (PGM_LENT_CTX: \a qc has a gate; qore#8007), are called out
            // of line
            if ((pgm_val & PGM_CREATOR)
                    || (__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)
                        && qc->lent_gate->load(std::memory_order_relaxed))) {
                return evalFlagged(rc, [this, xsink, &rc, args] (QoreProgram* pc) {
                    return qore_method_private::eval(*method, xsink, rc, obj, args, qc, pc);
                });
            }
        }
        return qore_method_private::eval(*method, xsink, rc, obj, args, qc, reinterpret_cast<QoreProgram*>(pgm_val));
    });
}

QoreValue RunTimeResolvedMethodReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink] (QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // as dispatchValue(): the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // the flags are tested in the value loaded for the Program, which is masked in place: a reference without them
        // pays nothing more
        uintptr_t pgm_val = pgm_ref;
        if (pgm_val & PGM_FLAGS) [[unlikely]] {
            pgm_val &= ~PGM_LENT_CTX;
            // a reference to a builtin method of an object of another Program, and the reference of the code of a class
            // whose source Program restricted a lent domain (PGM_LENT_CTX: \a qc has a gate; qore#8007), are called out
            // of line
            if ((pgm_val & PGM_CREATOR)
                    || (__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)
                        && qc->lent_gate->load(std::memory_order_relaxed))) {
                return evalFlagged(rc, [this, xsink, &rc, args] (QoreProgram* pc) {
                    return qore_method_private::evalGivenArgs(*method, xsink, rc, obj, args, qc, pc);
                });
            }
        }
        return qore_method_private::evalGivenArgs(*method, xsink, rc, obj, args, qc,
            reinterpret_cast<QoreProgram*>(pgm_val));
    });
}

QoreValue RunTimeResolvedMethodReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &arg_names, policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // the Program of the call as for a call with positional arguments (see dispatchValue())
        // the flags are tested in the value loaded for the Program, which is masked in place: a reference without them
        // pays nothing more
        uintptr_t pgm_val = pgm_ref;
        if (pgm_val & PGM_FLAGS) [[unlikely]] {
            pgm_val &= ~PGM_LENT_CTX;
            // a reference to a builtin method of an object of another Program, and the reference of the code of a class
            // whose source Program restricted a lent domain (PGM_LENT_CTX: \a qc has a gate; qore#8007), are called out
            // of line
            if ((pgm_val & PGM_CREATOR)
                    || (__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)
                        && qc->lent_gate->load(std::memory_order_relaxed))) {
                return evalFlagged(rc, [this, xsink, &rc, args, policy, &arg_names] (QoreProgram* pc) {
                    return qore_method_private::evalNamed(*method, xsink, rc, obj, args, false, qc, nullptr, nullptr,
                        arg_names, policy, pc);
                });
            }
        }
        return qore_method_private::evalNamed(*method, xsink, rc, obj, args, false, qc, nullptr, nullptr, arg_names,
            policy, reinterpret_cast<QoreProgram*>(pgm_val));
    });
}

QoreValue RunTimeResolvedMethodReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink, &policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // Compatibility semantics do not change the permissions of the reference's creator.
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // a user method runs in the Program that defines its class, also when that Program has released the class: the
        // call raises PROGRAM-ERROR once that Program has been deleted.  A builtin method runs as a direct call in the
        // Program that created the reference: called there, it is not given a Program, so it runs as a direct call
        // there does, with the runtime parse options in effect; called from another Program, it runs in the creating
        // Program with its parse options, as a static method call reference does (StaticMethodCallReferenceNode)
        // the flags are tested in the value loaded for the Program, which is masked in place: a reference without them
        // pays nothing more
        uintptr_t pgm_val = pgm_ref;
        if (pgm_val & PGM_FLAGS) [[unlikely]] {
            pgm_val &= ~PGM_LENT_CTX;
            // a reference to a builtin method of an object of another Program, and the reference of the code of a class
            // whose source Program restricted a lent domain (PGM_LENT_CTX: \a qc has a gate; qore#8007), are called out
            // of line
            if ((pgm_val & PGM_CREATOR)
                    || (__builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)
                        && qc->lent_gate->load(std::memory_order_relaxed))) {
                return evalFlagged(rc, [this, xsink, &rc, args, policy] (QoreProgram* pc) {
                    return qore_method_private::eval(policy, *method, xsink, rc, obj, args, qc, pc);
                });
            }
        }
        return qore_method_private::eval(policy, *method, xsink, rc, obj, args, qc,
            reinterpret_cast<QoreProgram*>(pgm_val));
    });
}

QoreProgram* RunTimeResolvedMethodReferenceNode::getProgram() const {
    return obj->getProgram();
}

bool RunTimeResolvedMethodReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const RunTimeResolvedMethodReferenceNode* vc = qore_exact_node_cast<RunTimeResolvedMethodReferenceNode>(v);
    return vc && vc->obj == obj && vc->method == method;
}

QoreFunction* RunTimeResolvedMethodReferenceNode::getFunction() const {
    return method ? qore_method_private::get(*method)->getFunction() : 0;
}

const QoreTypeInfo* RunTimeResolvedMethodReferenceNode::getCallReceiverTypeInfo() const {
    return qore_get_object_receiver_type_info(obj);
}

bool qore_object_has_pseudo_or_member_method(const qore_class_private* cls, const char* method,
        const qore_class_private* class_ctx) {
    QoreClass* pqc;
    return pseudo_classes_find_method(NT_OBJECT, method, pqc) || cls->runtimeGetCallableMemberInfo(method, class_ctx);
}

// out of line: needs_scan() calls it only for call references, and inlined there it makes needs_scan() too large to be
// inlined in needs_scan(const QoreValue&), which the storing of every value calls (issue #995)
__attribute__((noinline)) const AbstractQoreNode* qore_get_call_reference_scan_node(const AbstractQoreNode* n) {
    if (const ResolvedCallReferenceNode* callback = qore_get_sandbox_bound_callback(n)) {
        return callback;
    }
    // the class is final: tested by its exact type, without the string comparisons of a dynamic_cast
    if (const RunTimePseudoMethodReferenceNode* pr = qore_exact_node_cast<RunTimePseudoMethodReferenceNode>(n)) {
        const QoreValue& v = pr->getValue();
        return v.isOpaque() ? nullptr : v.getInternalNode();
    }
    return nullptr;
}

QoreValue qore_make_pseudo_method_reference(const QoreProgramLocation* loc, QoreValue val, const char* method,
        ExceptionSink* xsink) {
    assert(val.getType() != NT_OBJECT);
    // the exception of a call of a pseudo-method that the value's type does not have is raised when the reference is
    // made, as for a method that an object's class does not have; a hash can hold code with the name, which a direct
    // call calls
    bool hash_member = false;
    if (!pseudo_classes_hash_has_method(method)) {
        if (val.getType() == NT_HASH) {
            hash_member = *QoreHashCallRefHelper(val.getInternalNode(), method, xsink) != nullptr;
        } else if (val.getType() == NT_WEAKREF_HASH) {
            ReferenceHolder<QoreHashNode> h(val.get<WeakHashReferenceNode>()->lock(), xsink);
            hash_member = *QoreHashCallRefHelper(*h, method, xsink) != nullptr;
        }
    }
    if (!hash_member && pseudo_classes_check_method(val, method, xsink)) {
        return QoreValue();
    }
    return new RunTimePseudoMethodReferenceNode(loc, val, method);
}

//! returns the value under the key in a hash or weakly referenced hash, with a reference for the caller
static QoreValue get_hash_element(QoreValue val, const char* key, ExceptionSink* xsink) {
    if (val.getType() == NT_HASH) {
        return qore_hash_private::get(*val.get<const QoreHashNode>())->getReferencedKeyValueIntern(key);
    }
    assert(val.getType() == NT_WEAKREF_HASH);
    ReferenceHolder<QoreHashNode> h(val.get<WeakHashReferenceNode>()->lock(), xsink);
    return qore_hash_private::get(**h)->getReferencedKeyValueIntern(key);
}

QoreValue qore_make_hash_code_reference(QoreValue val, const char* method, ExceptionSink* xsink) {
    assert(pseudo_classes_hash_has_method(method));
    ValueHolder code(val.isNothing() ? QoreValue() : get_hash_element(val, method, xsink), xsink);
    if (code->getType() != NT_RUNTIME_CLOSURE && code->getType() != NT_FUNCREF) {
        qore_raise_not_call_reference(xsink, nullptr, *code);
        return QoreValue();
    }
    return code.release();
}

QoreValue qore_make_brace_call_target(const QoreProgramLocation* loc, QoreValue val, const char* method,
        ExceptionSink* xsink) {
    assert(pseudo_classes_hash_has_method(method));
    QoreObject* o;
    switch (val.getType()) {
        case NT_HASH:
        case NT_WEAKREF_HASH:
            return get_hash_element(val, method, xsink);

        case NT_OBJECT:
            o = val.get<QoreObject>();
            break;

        case NT_WEAKREF:
            o = val.get<WeakReferenceNode>()->get();
            break;

        default:
            return qore_make_pseudo_method_reference(loc, val, method, xsink);
    }
    // the call looks the method up by name as a direct call does, also a private method, a member with code, a
    // pseudo-method and methodGate(), and raises the exceptions of a direct call
    const QoreClass* oc = o->getClass();
    ClassAccess access = Public;
    bool missing = !oc->findMethod(method, access) && !oc->findStaticMethod(method, access);
    return new RunTimeObjectMethodReferenceNode(loc, o, method, missing);
}

RunTimePseudoMethodReferenceNode::RunTimePseudoMethodReferenceNode(const QoreProgramLocation* loc, QoreValue n_val,
        const char* n_method) : ResolvedCallReferenceNodeIntern(loc), val(n_val), method(n_method) {
    assert(val.getType() != NT_OBJECT);
    // the restrictions that a call of the reference is checked against: those of the creating context
    captureCreatorParseOptions();
    // referenced after everything that can throw, as a constructor that throws runs no destructor (qore#8942)
    val.ref();
}

RunTimePseudoMethodReferenceNode::~RunTimePseudoMethodReferenceNode() {
    // released in derefImpl()
    assert(val.isNothing());
}

bool RunTimePseudoMethodReferenceNode::derefImpl(ExceptionSink* xsink) {
    qore_container_free_helper cfh(this, xsink);
    if (cfh.freeEntries()) {
        val.discard(xsink);
        val.clear();
        finishFree(*this, xsink);
    }
    return false;
}

bool RunTimePseudoMethodReferenceNode::isInstance(const AbstractQoreNode* n) {
    return n->getType() == NT_FUNCREF && typeid(*n) == typeid(RunTimePseudoMethodReferenceNode);
}

bool RunTimePseudoMethodReferenceNode::freeValue(RunTimePseudoMethodReferenceNode& r, size_t& freed,
        ExceptionSink* xsink) {
    if (freed) {
        return false;
    }
    freed = 1;
    qore_container_free_helper::freeEntry(r.val, xsink);
    r.val.clear();
    return true;
}

void RunTimePseudoMethodReferenceNode::finishFree(RunTimePseudoMethodReferenceNode& r, ExceptionSink* xsink) {
    assert(r.val.isNothing());
    // releases the reference's own weak reference; the node is deleted with the last one
    [[maybe_unused]] bool del = r.ResolvedCallReferenceNodeIntern::derefImpl(xsink);
    assert(!del);
}

const ResolvedCallReferenceNode* RunTimePseudoMethodReferenceNode::getHashMember(
        ReferenceHolder<QoreHashNode>& hash_holder, std::optional<QoreHashCallRefHelper>& member,
        ExceptionSink* xsink) const {
    if (pseudo_classes_hash_has_method(method.c_str())) {
        return nullptr;
    }
    if (val.getType() == NT_HASH) {
        member.emplace(val.getInternalNode(), method.c_str(), xsink);
    } else if (val.getType() == NT_WEAKREF_HASH) {
        hash_holder = val.get<WeakHashReferenceNode>()->lock();
        member.emplace(*hash_holder, method.c_str(), xsink);
    }
    return member ? reinterpret_cast<const ResolvedCallReferenceNode*>(**member) : nullptr;
}

QoreValue RunTimePseudoMethodReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // a code member of a hash with the name of the method, as a direct call calls (QoreDotEvalOperatorNode)
        ReferenceHolder<QoreHashNode> member_hash(xsink);
        std::optional<QoreHashCallRefHelper> member_code;
        if (const ResolvedCallReferenceNode* ref = getHashMember(member_hash, member_code, xsink)) {
            // not execValue(): a reference that a module implements runs in the scope of a native callback, which hides
            // the location of this call
            return ref->invoke(args, xsink);
        }
        return pseudo_classes_eval(val, method.c_str(), args, xsink);
    });
}

QoreValue RunTimePseudoMethodReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // as dispatchValue(): the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        ReferenceHolder<QoreHashNode> member_hash(xsink);
        std::optional<QoreHashCallRefHelper> member_code;
        if (const ResolvedCallReferenceNode* ref = getHashMember(member_hash, member_code, xsink)) {
            // the parameters of the code member take the values over, as in a direct call of it
            return qore_invoke_call_ref_given_args(ref, args, xsink);
        }
        // a pseudo-method is builtin code, which takes nothing over
        return pseudo_classes_eval(val, method.c_str(), args, xsink);
    });
}

QoreValue RunTimePseudoMethodReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink, &policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        ReferenceHolder<QoreHashNode> member_hash(xsink);
        std::optional<QoreHashCallRefHelper> member_code;
        if (const ResolvedCallReferenceNode* ref = getHashMember(member_hash, member_code, xsink)) {
            // the code member runs with its own declaration policy; the steps of a call of a sandbox capability are the
            // member's too (qore#9731)
            if (policy.hasCallStep()) {
                return qore_resolved_call_reference_node_ops(ref).invokeLexical(args, xsink, policy);
            }
            return ref->invoke(args, xsink);
        }
        return pseudo_classes_eval(policy, val, method.c_str(), args, xsink);
    });
}

QoreValue RunTimePseudoMethodReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &arg_names, policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        ReferenceHolder<QoreHashNode> member_hash(xsink);
        std::optional<QoreHashCallRefHelper> member_code;
        if (const ResolvedCallReferenceNode* ref = getHashMember(member_hash, member_code, xsink)) {
            // the code member binds the names as a named call through it does, also a closure, which is not an internal
            // call reference (qore#7748)
            return qore_call_ref_invoke_named(ref, args, arg_names, policy, xsink);
        }
        // the pseudo-method with its variants bound to the arguments by name, as a direct named call does
        // (MethodCallNode::execPseudoNamed())
        // with no class context: a pseudo-method has no private variants, and the reference keeps no class, which could
        // belong to a Program that is deleted before the reference is called
        return pseudo_classes_eval_named(val, method.c_str(), args, false, qore_no_class_ctx(), arg_names, policy, rc,
            xsink);
    });
}

bool RunTimePseudoMethodReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const RunTimePseudoMethodReferenceNode* vc = qore_exact_node_cast<RunTimePseudoMethodReferenceNode>(v);
    return vc && vc->method == method && vc->val.isEqualHard(val, xsink);
}

QoreFunction* RunTimePseudoMethodReferenceNode::getFunction() const {
    QoreClass* qc;
    const QoreMethod* m = pseudo_classes_find_method(val.getType(), method.c_str(), qc);
    return m ? qore_method_private::get(*m)->getFunction() : nullptr;
}

//! returns true if the object has a member of the name, accessible in the class context, that holds code, which a call
//! of the name calls when the class has no method of the name (see qore_class_private::checkMethodForEval())
static bool qore_object_member_holds_code(const qore_class_private* cls, QoreObject* obj, const char* name,
        const qore_class_private* class_ctx) {
    const QoreMemberInfo* mi = cls->runtimeGetCallableMemberInfo(name, class_ctx);
    if (!mi) {
        return false;
    }
    const qore_class_private* member_class_ctx = mi->getClassContext(class_ctx);
    qore_object_private* obj_priv = qore_object_private::get(*obj);
    QoreAutoVarRWReadLocker al(obj_priv->rml);
    if (obj_priv->status == OS_DELETED) {
        return false;
    }
    const QoreHashNode* odata = member_class_ctx ? obj_priv->getInternalData(member_class_ctx) : obj_priv->data;
    if (!odata) {
        return false;
    }
    bool exists = false;
    QoreValue mv = qore_hash_private::get(*odata)->getKeyValueExistenceIntern(name, exists);
    return exists && (mv.getType() == NT_FUNCREF || mv.getType() == NT_RUNTIME_CLOSURE);
}

template <typename F>
QoreValue RunTimeObjectMethodReferenceNode::evalInContext(F f) const {
    // a direct call of a pseudo-method runs in the class context of its code: a call through the reference runs in
    // that of the code that made the reference, which can differ from the context it is called in; so does a method
    // looked up without a class context, whose variants are selected in the class context of the code, as for a
    // direct call (qore#7220)
    // so does the call of the code of a class whose source Program restricted a lent domain, which is checked as the
    // creator's call (qore#8007)
    if (ctx_check && (missing || !qc || lookup_without_ctx
            || (lent_ctx && __builtin_expect(qore_owner_rules_present.load(std::memory_order_relaxed), 0)
                && qc->lent_gate->load(std::memory_order_relaxed)))
            && qc != runtime_get_class()) {
        ClassOnlySubstitutionHelper csh(qc);
        return f();
    }
    return f();
}

RunTimeObjectMethodReferenceNode::RunTimeObjectMethodReferenceNode(const QoreProgramLocation* loc, QoreObject* n_obj,
        const char* n_method, bool n_missing) : ResolvedCallReferenceNodeIntern(loc), obj(n_obj), method(n_method),
        missing(n_missing) {
    QoreProgram* creator;
    runtime_get_program_and_class(creator, qc);
    // a method call in the code that creates the reference looks the method up without a class context if the
    // context has no private access to the object's class (MethodCallNode::execImpl()), such as the code of a class
    // that the object's class reaches only through the private:internal inheritance of one of its parent classes,
    // whose calls are made as from outside the class hierarchy (qore#7220); a pseudo-method or a member with code
    // (n_missing) is looked up as before
    lookup_without_ctx = qc && !n_missing
        && !qore_class_private::runtimeCheckPrivateClassAccess(*n_obj->getClass(), qc);
    // the class context of a creator whose source Program can restrict a lent domain (qore#8007)
    lent_ctx = qc && qc->lent_gate;
    ctx_check = missing || !qc || lookup_without_ctx || lent_ctx;
    // the restrictions that a call of the reference is checked against: those of the creating context (#5803)
    // creator is kept alive by obj->tRef() (when creator == opgm) or creator->depRef() below (qore#9709)
    captureCreatorParseOptions(creator != nullptr);
    printd(5, "RunTimeObjectMethodReferenceNode::RunTimeObjectMethodReferenceNode() this: %p obj: %p (method: %s " \
        "qc: %p)\n", this, obj, n_method, qc);
    // the class context can belong to another Program than the object, which releases it when it is deleted; as for a
    // static method call reference (qore#6622), the class is referenced, not its Program
    if (qc) {
        qc->ref();
    }
    // the method is called as a direct call in the Program that creates the reference would be; the object holds a
    // weak reference to its own Program, which is where a reference is usually created; any other Program is held
    // with a weak reference of the reference's own, as a strong one could cause a recursive reference
    pgm_ref = reinterpret_cast<uintptr_t>(creator);
    if (creator != qore_object_private::get(*n_obj)->pgm && creator) {
        creator->depRef();
        pgm_ref |= PGM_WEAK_REF;
    }
    obj->tRef();
    // the code that a builtin method called through the reference creates objects for (qore#9565)
    captureCreatorView(creator, runtime_get_stack_object(), obj);
}

RunTimeObjectMethodReferenceNode::~RunTimeObjectMethodReferenceNode() {
    printd(5, "RunTimeObjectMethodReferenceNode::~RunTimeObjectMethodReferenceNode() this: %p obj: %p (method: %s " \
        "qc: %p)\n", this, obj, method.c_str(), qc);
    // released here and not in derefImpl(), which keeps the dereference of the usual reference, which holds no
    // Program, free of an extra call; the weak reference only keeps the Program's memory
    if (pgm_ref & PGM_WEAK_REF) {
        reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF)->depDeref();
    }
    if (qc) {
        const_cast<qore_class_private*>(qc)->deref(false, false, false);
    }
    releaseCreatorView(obj);
    obj->tDeref();
}

QoreValue RunTimeObjectMethodReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // issue #2145: set class context after evaluating arguments
        // the method runs as a direct call in the Program that created the reference does: called there, it is not
        // given a Program; called from another Program, it runs in the creating Program with its parse options, as a
        // reference to a builtin method of the object's own class does (RunTimeResolvedMethodReferenceNode), and not
        // with the privileges or restrictions of the Program that calls it.  A user method runs in the Program that
        // defines its class in any case; rc_get_current_ref() has set the current Program
        // (a reference created with no Program has none to run in: nullptr differs from the current Program)
        QoreProgram* pgm = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF);
        QoreProgram* pgm_ctx = pgm != rc_get_current_program(rc) ? pgm : nullptr;
        return evalInContext([&] () {
            return qore_class_private::get(*qore_object_private::get(*obj)->theclass)->evalMethodFallback(obj,
                method.c_str(), args, getLookupContext(), rc, xsink, pgm_ctx, qc);
        });
    });
}

QoreValue RunTimeObjectMethodReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink] (QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // as dispatchValue(): the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        QoreProgram* pgm = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF);
        QoreProgram* pgm_ctx = pgm != rc_get_current_program(rc) ? pgm : nullptr;
        return evalInContext([&] () {
            return qore_class_private::get(*qore_object_private::get(*obj)->theclass)->evalMethodGivenArgs(obj,
                method.c_str(), args, getLookupContext(), rc, xsink, pgm_ctx, qc);
        });
    });
}

QoreValue RunTimeObjectMethodReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &arg_names, policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // the Program of the call as for a call with positional arguments (see dispatchValue())
        QoreProgram* pgm = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF);
        QoreProgram* pgm_ctx = pgm != rc_get_current_program(rc) ? pgm : nullptr;
        // the method of the class of the object (which inherits or overrides the method that the reference was created
        // with), whose variants the names are bound to; a methodGate() method takes its arguments by position
        QoreMethodDispatchEntry dispatch_entry(xsink);
        const QoreMethod* pseudo;
        const QoreMethod* m = lookupNamed(&dispatch_entry, pgm_ctx, pseudo, xsink);
        if (*xsink) {
            return QoreValue();
        }
        if (!m) {
            assert(pseudo);
            return evalInContext([&] () {
                return NMETHF(qore_method_private::get(*pseudo)->func)->evalPseudoMethodNamed(xsink, rc, QoreValue(obj),
                    args, false, qc, arg_names, policy);
            });
        }
        // with no class context, only the public variants of the method, as for a call with positional arguments
        // the call is the creator's (qore#8007)
        if (lent_ctx) {
            return qore_call_ref_eval_as_creator(qc, [&] () {
                return qore_method_private::evalNamed(*m, xsink, rc, obj, args, false, qc ? qc : qore_no_class_ctx(),
                    nullptr, nullptr, arg_names, policy, pgm_ctx);
            });
        }
        return qore_method_private::evalNamed(*m, xsink, rc, obj, args, false, qc ? qc : qore_no_class_ctx(), nullptr,
            nullptr, arg_names, policy, pgm_ctx);
    });
}

QoreValue RunTimeObjectMethodReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink, &policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // Compatibility semantics do not change the permissions of the reference's creator.
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        // issue #2145: set class context after evaluating arguments
        // the method runs as a direct call in the Program that created the reference does: called there, it is not
        // given a Program; called from another Program, it runs in the creating Program with its parse options, as a
        // reference to a builtin method of the object's own class does (RunTimeResolvedMethodReferenceNode), and not
        // with the privileges or restrictions of the Program that calls it.  A user method runs in the Program that
        // defines its class in any case; rc_get_current_ref() has set the current Program
        // (a reference created with no Program has none to run in: nullptr differs from the current Program)
        QoreProgram* pgm = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF);
        QoreProgram* pgm_ctx = pgm != rc_get_current_program(rc) ? pgm : nullptr;
        return evalInContext([&] () {
            return qore_class_private::get(*qore_object_private::get(*obj)->theclass)->evalMethodFallback(policy, obj,
                method.c_str(), args, getLookupContext(), rc, xsink, pgm_ctx, qc);
        });
    });
}

template <typename F>
QoreValue RunTimeObjectMethodReferenceNode::callAsPinned(const QoreListNode* args, ExceptionSink* xsink, F f) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    // arguments that the calling code evaluated can have deleted the object since the member was pinned.  It is not
    // checked again after qore_call_for_creator(), which evaluates arguments and runs a thread entry handler only if
    // the thread has not entered the creating Program: a member is pinned only for a call made in that Program
    // (pinMember()), and the target, which the pinned reference holds, can be called in any case
    if (checkObject(xsink)) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink, &f] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return evalInContext([&] () { return f(args); });
    });
}

QoreValue qore_pin_call_target(const QoreValue& callee, ExceptionSink* xsink) {
    if (callee.hasNode()) {
        if (const RunTimeObjectMethodReferenceNode* ref
                = dynamic_cast<const RunTimeObjectMethodReferenceNode*>(callee.getInternalNode())) {
            QoreValue pinned = ref->pinMember(xsink);
            if (*xsink) {
                return QoreValue();
            }
            if (!pinned.isNothing()) {
                return pinned;
            }
        }
    }
    return callee.refSelf();
}

QoreValue qore_pin_member_call_target(const QoreValue& receiver, const QoreValue& name, ExceptionSink* xsink) {
    // the name can be an inline short string, which has no QoreStringNode (qore#7038)
    QoreStringDataHelper str(name);
    if (!str) {
        return QoreValue();
    }
    return qore_pin_member_call_target(receiver, str.c_str(), str.size(), xsink);
}

QoreValue qore_pin_member_call_target(const QoreValue& receiver, const char* nme, ExceptionSink* xsink) {
    return qore_pin_member_call_target(receiver, nme, strlen(nme), xsink);
}

QoreValue qore_pin_member_call_target(const QoreValue& receiver, const char* nme, size_t len, ExceptionSink* xsink) {
    if (receiver.getType() != NT_OBJECT) {
        return QoreValue();
    }
    return qore_pin_object_member_call_target(const_cast<QoreObject*>(receiver.get<const QoreObject>()), nme, len,
        xsink);
}

QoreValue qore_pin_object_member_call_target(QoreObject* o, const char* nme, size_t len, ExceptionSink* xsink) {
    const qore_class_private* cls = qore_class_private::get(*o->getClass());
    // the class context of the call, as the call makes it (MethodCallNode::exec())
    const qore_class_private* class_ctx = runtime_get_class();
    // the usual call, of a method, has no member of the name that the code that runs it could read: it is looked up
    // in the member maps that the lookup below reads (the class's, and the context's for its internal members) before
    // anything else is done, as no member is read from an object that has none (qore#8536)
    if (!cls->members.find(nme, len) && !(class_ctx && class_ctx != cls && class_ctx->members.find(nme, len))) {
        return QoreValue();
    }
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*o->getClass(), class_ctx)) {
        class_ctx = nullptr;
    }
    // the name is a member of the class or of the class context: the code that it holds now is the one that the call
    // runs, whatever the arguments do to the member (qore#8409, qore#8419)
    QoreValue mv = cls->getMemberCode(o, nme, class_ctx, xsink);
    if (*xsink) {
        return QoreValue();
    }
    if (mv.isNothing()) {
        return QoreValue();
    }
    {
        // a method of the name is called, not a member; an error of the lookup is the call's own
        ExceptionSink lookup_xsink;
        const QoreMethod* m = cls->getMethodForEval(nme, o->getProgram(), class_ctx, &lookup_xsink);
        if (m || lookup_xsink) {
            lookup_xsink.clear();
            mv.discard(xsink);
            return QoreValue();
        }
    }
    // getMemberCode() gives only a value that is a call reference
    ResolvedCallReferenceNode* target = static_cast<ResolvedCallReferenceNode*>(mv.getInternalNode());
    return new QorePinnedDirectMemberNode(get_runtime_location(), o, nme, target);
}

QorePinnedDirectMemberNode::QorePinnedDirectMemberNode(const QoreProgramLocation* loc, QoreObject* n_obj,
        const char* n_name, ResolvedCallReferenceNode* n_target)
        : ResolvedCallReferenceNodeIntern(loc), obj(n_obj), name(n_name), target(n_target) {
    obj->ref();
}

bool QorePinnedDirectMemberNode::derefImpl(ExceptionSink* xsink) {
    if (target) {
        target->deref(xsink);
        target = nullptr;
    }
    if (obj) {
        obj->deref(xsink);
        obj = nullptr;
    }
    return ResolvedCallReferenceNodeIntern::derefImpl(xsink);
}

template <typename F>
QoreValue QorePinnedDirectMemberNode::callPinned(const QoreListNode* args, ExceptionSink* xsink, F f) const {
    // the receiver is checked again after the arguments, which can delete it: the call by name raises the error
    if (qore_object_private::get(*obj)->status == OS_DELETED) {
        return qore_class_private::get(*obj->getClass())->evalMethod(obj, name.c_str(), args, nullptr,
            rc_get_current_ref(), xsink, nullptr);
    }
    return f();
}

QoreValue QorePinnedDirectMemberNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    // the context recorded when the call pinned the member, as every call reference applies its own
    QoreSandboxProvenanceHelper provenance(this);
    return callPinned(args, xsink, [&] () {
        return target->invoke(args, xsink);
    });
}

QoreValue QorePinnedDirectMemberNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    // the context recorded when the call pinned the member, as every call reference applies its own
    QoreSandboxProvenanceHelper provenance(this);
    return callPinned(args, xsink, [&] () {
        return qore_resolved_call_reference_node_ops(target).invokeLexical(args, xsink, policy);
    });
}

QoreValue QorePinnedDirectMemberNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    // the context recorded when the call pinned the member, as every call reference applies its own
    QoreSandboxProvenanceHelper provenance(this);
    return callPinned(args, xsink, [&] () {
        return qore_invoke_call_ref_given_args(target, args, xsink);
    });
}

QoreValue QorePinnedDirectMemberNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // the context recorded when the call pinned the member, as every call reference applies its own
    QoreSandboxProvenanceHelper provenance(this);
    return static_cast<ResolvedCallReferenceNodeIntern*>(target)->dispatchNamed(args, arg_names, policy, xsink);
}

const QorePinnedDirectMemberNode* qore_get_pinned_direct_member(const QoreValue& value) {
    if (value.getType() != NT_FUNCREF) {
        return nullptr;
    }
    const AbstractQoreNode* n = value.getInternalNode();
    return n && typeid(*n) == typeid(QorePinnedDirectMemberNode)
        ? static_cast<const QorePinnedDirectMemberNode*>(n) : nullptr;
}

QoreValue RunTimeObjectMethodReferenceNode::pinMember(ExceptionSink* xsink) const {
    // only a call of a member holding code is pinned: the class has no method of the name (issue #995)
    if (!missing) {
        return QoreValue();
    }
    // a call in another Program than the reference's enters that Program first, and evalMethodGivenArgs() calls the
    // member there: it is not pinned
    RuntimeConfig& rc = rc_get_current_ref();
    QoreProgram* pgm = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF);
    if (pgm != rc_get_current_program(rc)) {
        return QoreValue();
    }
    // a deleted object raises its error when the call is made
    if (qore_object_private::get(*obj)->status == OS_DELETED) {
        return QoreValue();
    }
    QoreValue mv = evalInContext([&] () {
        return qore_class_private::get(*qore_object_private::get(*obj)->theclass)->getMemberCode(obj,
            method.c_str(), getLookupContext(), xsink);
    });
    if (*xsink || mv.isNothing()) {
        return QoreValue();
    }
    // getMemberCode() gives only a value that is a call reference
    ResolvedCallReferenceNode* target = static_cast<ResolvedCallReferenceNode*>(mv.getInternalNode());
    return new RunTimePinnedMemberReferenceNode(loc, this, target);
}

RunTimePinnedMemberReferenceNode::RunTimePinnedMemberReferenceNode(const QoreProgramLocation* loc,
        const RunTimeObjectMethodReferenceNode* n_orig, ResolvedCallReferenceNode* n_target)
        : ResolvedCallReferenceNodeIntern(loc), orig(n_orig), target(n_target) {
    const_cast<RunTimeObjectMethodReferenceNode*>(orig)->ref();
}

bool RunTimePinnedMemberReferenceNode::derefImpl(ExceptionSink* xsink) {
    if (target) {
        target->deref(xsink);
        target = nullptr;
    }
    if (orig) {
        const_cast<RunTimeObjectMethodReferenceNode*>(orig)->deref(xsink);
        orig = nullptr;
    }
    return ResolvedCallReferenceNodeIntern::derefImpl(xsink);
}

QoreValue RunTimePinnedMemberReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    // the context recorded when the call pinned the member; the original reference applies its own, inside it
    QoreSandboxProvenanceHelper provenance(this);
    return orig->callAsPinned(args, xsink, [&] (const QoreListNode* eval_args) {
        return target->invoke(eval_args, xsink);
    });
}

QoreValue RunTimePinnedMemberReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    // the context recorded when the call pinned the member; the original reference applies its own, inside it
    QoreSandboxProvenanceHelper provenance(this);
    return orig->callAsPinned(args, xsink, [&] (const QoreListNode* eval_args) {
        return qore_resolved_call_reference_node_ops(target).invokeLexical(eval_args, xsink, policy);
    });
}

QoreValue RunTimePinnedMemberReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    // the context recorded when the call pinned the member; the original reference applies its own, inside it
    QoreSandboxProvenanceHelper provenance(this);
    return orig->callAsPinned(args, xsink, [&] (const QoreListNode*) {
        return qore_invoke_call_ref_given_args(target, args, xsink);
    });
}

QoreValue RunTimePinnedMemberReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // the context recorded when the call pinned the member; the original reference applies its own, inside it
    QoreSandboxProvenanceHelper provenance(this);
    // the reference binds the names, or refuses them for a member holding code, when it is called
    return orig->dispatchNamed(args, arg_names, policy, xsink);
}

QoreProgram* RunTimeObjectMethodReferenceNode::getProgram() const {
    return obj->getProgram();
}

const QoreMethod* RunTimeObjectMethodReferenceNode::findMethod() const {
    if (!obj) {
        return nullptr;
    }
    const qore_class_private* cls = qore_class_private::get(*obj->getClass());
    ClassAccess access = Public;
    const QoreMethod* m = cls->runtimeFindCommittedMethod(method.c_str(), access, getLookupContext());
    if (!m) {
        m = cls->findHiddenPublicMethod(method.c_str(), qc, access);
    }
    return m;
}

QoreFunction* RunTimeObjectMethodReferenceNode::getFunction() const {
    if (missing) {
        return nullptr;
    }
    const QoreMethod* m = findMethod();
    return m ? qore_method_private::get(*m)->getFunction() : nullptr;
}

const QoreTypeInfo* RunTimeObjectMethodReferenceNode::getCallReceiverTypeInfo() const {
    return qore_get_object_receiver_type_info(obj);
}

const qore_class_private* RunTimeObjectMethodReferenceNode::getCallClassContext() const {
    return qc ? qc : qore_no_class_ctx();
}

// the checks of a fast call are those of any call of the reference (checkObject(), inline above; qore#5725)
int RunTimeResolvedMethodReferenceNode::checkObjectForFastCall(ExceptionSink* xsink) const {
    return checkObject(xsink);
}

int RunTimeObjectMethodReferenceNode::checkObject(ExceptionSink* xsink) const {
    // the status is read inline, without the exported call of QoreObject::isValid() (#5692)
    if (obj && qore_object_private::get(*obj)->status == OS_DELETED) {
        // the method that the call finds by name, as the call names it (qore_object_private::startCall()): looked up
        // in the class context that the call looks it up in (evalMethod() with getLookupContext()), not in that of the
        // caller, also for a reference to a method that the object's class does not have, which is looked up in the
        // class context of the code that made it (qore#8371); the object's class if there is none
        ExceptionSink lookup_xsink;
        const QoreMethod* m = qore_class_private::get(*obj->getClass())->getMethodForEval(method.c_str(),
            obj->getProgram(), getLookupContext(), &lookup_xsink, nullptr, nullptr, qc);
        // an error of the lookup is the call's own, which is not made
        lookup_xsink.clear();
        qore_object_private::get(*obj)->raiseDeletedCall(m ? qore_class_private::get(*m->getClass()) : nullptr,
            method.c_str(), xsink);
        return -1;
    }
    return 0;
}

void qore_raise_not_call_reference(ExceptionSink* xsink, const QoreProgramLocation* loc, const QoreValue& v) {
    if (loc) {
        xsink->raiseException(*loc, "REFERENCE-CALL-ERROR", QoreValue(), "expression does not evaluate to a call "
            "reference (evaluated to type '%s')", v.getTypeName());
    } else {
        xsink->raiseException("REFERENCE-CALL-ERROR", "expression does not evaluate to a call reference (evaluated "
            "to type '%s')", v.getTypeName());
    }
}

// documented in CallReferenceNode.h
int RunTimeObjectMethodReferenceNode::checkCallBeforeArgs(ExceptionSink* xsink, bool named,
        const QoreCallRefLookupCache* call_cache) const {
    if (checkObject(xsink)) {
        return -1;
    }
    if (!obj) {
        return 0;
    }
    // the object, its class and the class context of the lookup are those of the reference: a lookup that found a
    // method finds it again in the same method dispatch epoch while the lookup is stable; the epoch is read before
    // any lookup that follows, so that a change of the method tables during it makes an entry stale
    const uint64_t epoch = qore_get_method_dispatch_epoch();
    const bool stable = qore_class_private::get(*obj->getClass())->runtimeMethodLookupIsStable();
    if (stable && lookup_found_epoch.load(std::memory_order_relaxed) == epoch + 1) {
        return 0;
    }
    return checkCallLookup(xsink, named, call_cache, stable, epoch);
}

// documented in CallReferenceNode.h
int RunTimeObjectMethodReferenceNode::checkCallLookup(ExceptionSink* xsink, bool named,
        const QoreCallRefLookupCache* call_cache, bool cacheable, uint64_t epoch) const {
    const QoreClass* cls = obj->getClass();
    const qore_class_private* cls_priv = qore_class_private::get(*cls);
    const qore_class_private* lookup_ctx = getLookupContext();
    // the call site found the method of the same name for an object of the class from the same creator context: a
    // reference made for each call, whose own entry is empty; keyed by qc (the creator class, which also governs
    // the hidden-base fallback on a miss, #9773), and the name is compared as a call site can receive references to
    // methods of different names
    if (cacheable && call_cache) {
        const QoreMethod* m = call_cache->get(cls, qc);
        if (m && !strcmp(m->getName(), method.c_str())) {
            lookup_found_epoch.store(epoch + 1, std::memory_order_relaxed);
            return 0;
        }
    }
    const QoreMethod* m;
    if (named) {
        // the lookup of dispatchNamed(), which raises its error before the named arguments are evaluated
        const QoreMethod* pseudo = nullptr;
        m = lookupNamed(nullptr, getCallProgramContext(), pseudo, xsink);
        if (*xsink) {
            return -1;
        }
    } else {
        // the lookup of evalMethod() in dispatchValue(), which raises its error before the arguments are evaluated:
        // that of checkMethodForEval(), whose method lookup is made here so that the method found is known
        if (!strcmp(method.c_str(), "copy")) {
            return 0;
        }
        m = cls_priv->getMethodForEval(method.c_str(), obj->getProgram(), lookup_ctx, xsink, nullptr, nullptr, qc);
        if (*xsink) {
            return -1;
        }
        if (!m) {
            // a member holding code, a pseudo-method, methodGate() or the error of a missing method, without the
            // lookup again
            return cls_priv->checkMissingMethodForEval(obj, method.c_str(), lookup_ctx, xsink);
        }
    }
    if (m && cacheable) {
        lookup_found_epoch.store(epoch + 1, std::memory_order_relaxed);
        if (call_cache) {
            call_cache->set(cls, qc, m, epoch);
        }
    }
    return 0;
}

// documented in CallReferenceNode.h
const QoreMethod* QoreCallRefLookupCache::get(const QoreClass* c, const qore_class_private* x) const {
    uint32_t s = seq.load(std::memory_order_acquire);
    if (s & 1) {
        return nullptr;
    }
    const QoreMethod* m = cls.load(std::memory_order_relaxed) == c && ctx.load(std::memory_order_relaxed) == x
        && epoch.load(std::memory_order_relaxed) == qore_get_method_dispatch_epoch()
        ? method.load(std::memory_order_relaxed) : nullptr;
    std::atomic_thread_fence(std::memory_order_acquire);
    return seq.load(std::memory_order_relaxed) == s ? m : nullptr;
}

// documented in CallReferenceNode.h
void QoreCallRefLookupCache::set(const QoreClass* c, const qore_class_private* x, const QoreMethod* m,
        uint64_t e) const {
    uint32_t s = seq.load(std::memory_order_relaxed);
    if ((s & 1) || !seq.compare_exchange_strong(s, s + 1, std::memory_order_relaxed)) {
        return;
    }
    std::atomic_thread_fence(std::memory_order_release);
    cls.store(c, std::memory_order_relaxed);
    ctx.store(x, std::memory_order_relaxed);
    epoch.store(e, std::memory_order_relaxed);
    method.store(m, std::memory_order_relaxed);
    seq.store(s + 2, std::memory_order_release);
}

// documented in CallReferenceNode.h
const QoreMethod* RunTimeObjectMethodReferenceNode::lookupNamed(QoreMethodDispatchEntry* dispatch_entry,
        QoreProgram* pgm_ctx, const QoreMethod*& pseudo, ExceptionSink* xsink) const {
    pseudo = nullptr;
    const qore_class_private* cls = qore_class_private::get(*qore_object_private::get(*obj)->theclass);
    const QoreMethod* m = cls->getMethodForEval(method.c_str(), obj->getProgram(), getLookupContext(), xsink,
        dispatch_entry, pgm_ctx, qc);
    if (*xsink || m) {
        return m;
    }
    // a member of the name holding code is called before a pseudo-method by a positional call
    // (qore_eval_missing_method()); a named call of it is refused, as a direct named call of a member declared
    // with a code type is (a direct named call of an auto member binds the names to the pseudo-method and calls
    // the code by position: qore#6361); a member holding no code leaves the call to the pseudo-method (issue
    // #995)
    if (qore_object_member_holds_code(cls, obj, method.c_str(), qc)) {
        xsink->raiseException("NAMED-CALL-NOT-SUPPORTED", "cannot call %s::%s() with named arguments: it is a "
            "member of the class, whose code takes the arguments of the call by position", obj->getClassName(),
            method.c_str());
        return nullptr;
    }
    // a pseudo-method of objects with its variants bound to the arguments by name, as a direct named call binds
    // them (issue #995)
    QoreClass* pqc;
    if ((pseudo = pseudo_classes_find_method(NT_OBJECT, method.c_str(), pqc))) {
        return nullptr;
    }
    // as for a named call of the method (AbstractMethodCallNode::execNamed()): a method of the name is handled by
    // the class's methodGate() method, which takes its arguments by position, so a named call of it is refused,
    // as at parse time for a direct call
    if (cls->methodGate) {
        xsink->raiseException("NAMED-CALL-NOT-SUPPORTED", "cannot call %s::%s() with named arguments: the class "
            "has no method of the name, and its methodGate() method takes the arguments of the call by position",
            obj->getClassName(), method.c_str());
        return nullptr;
    }
    xsink->raiseException("METHOD-DOES-NOT-EXIST", "no method %s::%s() has been defined", obj->getClassName(),
        method.c_str());
    return nullptr;
}

// documented in CallReferenceNode.h
QoreProgram* RunTimeObjectMethodReferenceNode::getCallProgramContext() const {
    // the Program of the call as for a call with positional arguments (see dispatchValue())
    QoreProgram* pgm = reinterpret_cast<QoreProgram*>(pgm_ref & ~PGM_WEAK_REF);
    return pgm != rc_get_current_program(rc_get_current_ref()) ? pgm : nullptr;
}

int qore_call_reference_check_target(const ResolvedCallReferenceNode* rcr, ExceptionSink* xsink, bool lookup,
        bool named, const QoreCallRefLookupCache* call_cache) {
    // made for every call through a call reference: the classes are final, so they are tested by their exact type,
    // without the string comparisons of a dynamic_cast
    if (const RunTimeResolvedMethodReferenceNode* r = qore_exact_node_cast<RunTimeResolvedMethodReferenceNode>(rcr)) {
        return r->checkObject(xsink);
    }
    if (const RunTimeObjectMethodReferenceNode* r = qore_exact_node_cast<RunTimeObjectMethodReferenceNode>(rcr)) {
        return lookup ? r->checkCallBeforeArgs(xsink, named, call_cache) : r->checkObject(xsink);
    }
    return 0;
}

//! returns the method whose code a call of a method or static method reference runs, or nullptr for another reference
/** For a method of an object, the method that the call is dispatched to on the object's class
*/
static const QoreMethod* qore_call_reference_code_method(const ResolvedCallReferenceNode* rcr) {
    const QoreMethod* m = nullptr;
    // the object a method is called on, if any: the call is dispatched on its class
    const QoreObject* obj = nullptr;
    if (const RunTimeResolvedMethodReferenceNode* r = qore_exact_node_cast<RunTimeResolvedMethodReferenceNode>(rcr)) {
        m = r->getMethod();
        obj = r->getObject();
    } else if (const RunTimeObjectMethodReferenceNode* r
            = qore_exact_node_cast<RunTimeObjectMethodReferenceNode>(rcr)) {
        m = r->findMethod();
    } else if (const MethodCallReferenceNode* r = qore_exact_node_cast<MethodCallReferenceNode>(rcr)) {
        m = r->getMethod();
        obj = r->getObject();
    } else if (const LocalStaticMethodCallReferenceNode* r
            = dynamic_cast<const LocalStaticMethodCallReferenceNode*>(rcr)) {
        m = r->getMethod();
    }
    if (m && obj && !m->isStatic()) {
        // the method that the call is dispatched to on the object's class
        const QoreMethod* dm = obj->getClass()->findMethod(m->getName());
        if (dm) {
            m = dm;
        }
    }
    return m;
}

const QoreProgram* qore_call_reference_code_program(const ResolvedCallReferenceNode* rcr) {
    assert(rcr);
    const QoreMethod* m = qore_call_reference_code_method(rcr);
    if (!m) {
        // a closure's code is that of the Program that defines it, which is not necessarily the Program it runs
        // in: a closure that module code creates while running a method for an object of a class of its caller
        // runs in the caller's Program, but its code is the module's
        if (rcr->getType() == NT_RUNTIME_CLOSURE) {
            const QoreFunction* f = rcr->getFunction();
            const AbstractQoreFunctionVariant* v = f ? f->first() : nullptr;
            const UserVariantBase* uvb = v ? v->getUserVariantBase() : nullptr;
            if (uvb && uvb->pgm) {
                return uvb->pgm;
            }
        }
        return rcr->getProgram();
    }
    // the code of a method runs in the Program that defines its class; a builtin class has none
    const QoreClass* cls = m->getClass();
    const QoreProgram* pgm = cls->getSourceProgram();
    return pgm ? pgm : cls->getProgram();
}

bool qore_call_reference_code_owner_deleted(const ResolvedCallReferenceNode* rcr) {
    assert(rcr);
    const QoreMethod* m = qore_call_reference_code_method(rcr);
    if (!m) {
        return false;
    }
    const qore_class_private* c = qore_class_private::get(*m->getClass());
    return c && c->ownerDeleted();
}

//! returns the user variant of a call reference to a user function (not a closure or a method), or nullptr
static const UserVariantBase* qore_call_reference_function_variant(const ResolvedCallReferenceNode* rcr) {
    if (rcr->getType() == NT_RUNTIME_CLOSURE) {
        return nullptr;
    }
    const QoreFunction* f = rcr->getFunction();
    if (!f || f->getClass() || !f->hasUser()) {
        return nullptr;
    }
    QoreFunctionIterator i(*f);
    while (i.next()) {
        if (const UserVariantBase* uvb = i.getVariant()->getUserVariantBase()) {
            return uvb;
        }
    }
    return nullptr;
}

int qore_call_reference_code_parse_options(const ResolvedCallReferenceNode* rcr, QoreParseOptions& po,
        ExceptionSink* xsink, bool* restricted, bool* library_module) {
    if (restricted) {
        // a call enters the Program that created the reference if this is sandboxed (qore#9709)
        *restricted = qore_program_is_restricted(qore_call_reference_creator_program(rcr));
    }
    if (library_module) {
        *library_module = false;
    }
    // the code of a user function runs in the Program that defines it (see qore_get_function_pgm_context()), which
    // can have been deleted: it is taken with a reference while its options are read
    if (const UserVariantBase* uvb = qore_call_reference_function_variant(rcr)) {
        QoreSourceProgramHolder holder(xsink);
        holder.setVariant(uvb);
        if (QoreProgram* pgm = holder.get()) {
            // a Program that another thread has deleted, or is deleting, stays registered while any thread holds a
            // reference to it (such as the thread that runs a call of the function scheduled earlier, while the call
            // leaves the Program), but its code cannot run anymore: it is deleted whatever other threads hold
            if (qore_program_private::get(*pgm)->deletedByOtherThread()) {
                return -1;
            }
            po = pgm->getParseOptions();
            if (restricted && !*restricted) {
                *restricted = qore_program_is_restricted(pgm);
            }
            if (library_module) {
                *library_module = qore_program_is_library_module(pgm);
            }
            return 1;
        }
        if (holder.sourceDeleted()) {
            return -1;
        }
    }
    const QoreProgram* pgm = qore_call_reference_code_program(rcr);
    if (!pgm) {
        return 0;
    }
    po = pgm->getParseOptions();
    if (restricted && !*restricted) {
        *restricted = qore_program_is_restricted(pgm);
    }
    if (library_module) {
        *library_module = qore_program_is_library_module(pgm);
    }
    return 1;
}

//! returns the object of a reference to a method of an object, or nullptr for another reference
static const QoreObject* qore_call_reference_object(const ResolvedCallReferenceNode* rcr) {
    if (const RunTimeResolvedMethodReferenceNode* r = qore_exact_node_cast<RunTimeResolvedMethodReferenceNode>(rcr)) {
        return r->getObject();
    }
    if (const RunTimeObjectMethodReferenceNode* r = qore_exact_node_cast<RunTimeObjectMethodReferenceNode>(rcr)) {
        return r->getObject();
    }
    if (const MethodCallReferenceNode* r = qore_exact_node_cast<MethodCallReferenceNode>(rcr)) {
        return r->getObject();
    }
    // a closure bound to an object: its code can call the methods of the object's class (qore#9492)
    if (rcr->getType() == NT_RUNTIME_CLOSURE) {
        if (const QoreClosureBase* c = dynamic_cast<const QoreClosureBase*>(rcr)) {
            return c->getObject();
        }
    }
    return nullptr;
}

//! returns the callback that a system thread capability starts, or nullptr for another reference
static const ResolvedCallReferenceNode* qore_system_thread_call_callback(const ResolvedCallReferenceNode* rcr);

//! returns true if the reference is a closure whose defining Program has been deleted, or is being deleted by another
//! thread; false for another reference
/** \a holder takes the closure's Program with a reference, which the caller keeps while it reads the Program's options
*/
static bool qore_call_reference_closure_program_deleted(const ResolvedCallReferenceNode* rcr,
        QoreSourceProgramHolder& holder) {
    if (rcr->getType() != NT_RUNTIME_CLOSURE) {
        return false;
    }
    const QoreFunction* f = rcr->getFunction();
    const AbstractQoreFunctionVariant* v = f ? f->first() : nullptr;
    const UserVariantBase* uvb = v ? v->getUserVariantBase() : nullptr;
    if (!uvb || !uvb->pgm) {
        return false;
    }
    holder.setVariant(uvb);
    if (holder.sourceDeleted()) {
        return true;
    }
    QoreProgram* pgm = holder.get();
    return pgm && qore_program_private::get(*pgm)->deletedByOtherThread();
}

//! returns true if a call of the reference runs builtin code, which has no Program
static bool qore_call_reference_is_builtin_code(const ResolvedCallReferenceNode* rcr) {
    if (const QoreMethod* m = qore_call_reference_code_method(rcr)) {
        return m->getClass()->isSystem();
    }
    if (rcr->getType() == NT_RUNTIME_CLOSURE) {
        return false;
    }
    const QoreFunction* f = rcr->getFunction();
    return f && !f->getClass() && !f->hasUser();
}

//! adds the parse options of the Program of a class, whose methods run in it, to \a po (qore#9492)
/** @return -1 if its restrictions are unknown or a sandbox restricts it: its Program has been deleted or released it
    (the Program of its namespace may not be read then, see qore_class_private::released_spgm_id), or it is restricted
    (see qore_program_is_restricted()); 0 otherwise (a builtin class adds no options, nor does a library module's)
*/
static int qore_class_code_parse_options(const QoreClass* cls, QoreParseOptions& po) {
    if (cls->isSystem()) {
        return 0;
    }
    const qore_class_private* qc = qore_class_private::get(*cls);
    if (qc->ownerDeleted()) {
        return -1;
    }
    // released with the holder's deref()
    SimpleRefHolder<QoreProgram> cls_pgm(qc->getReferencedSourceProgram());
    if (*cls_pgm) {
        if (qore_program_is_restricted(*cls_pgm)) {
            return -1;
        }
        if (!qore_program_is_library_module(*cls_pgm)) {
            po |= cls_pgm->getParseOptions();
        }
        return 0;
    }
    if (qc->released_spgm_id.load() || qc->spgm.load()) {
        // released, or its Program is being deleted
        return -1;
    }
    // a class that never had a source Program
    if (const QoreProgram* pgm = cls->getProgram()) {
        if (qore_program_is_restricted(pgm)) {
            return -1;
        }
        if (!qore_program_is_library_module(pgm)) {
            po |= pgm->getParseOptions();
        }
    }
    return 0;
}

static int qore_call_reference_run_code_parse_options_intern(const ResolvedCallReferenceNode* rcr,
        QoreParseOptions& po, ExceptionSink* xsink, bool (*sandbox_restricted)(const ResolvedCallReferenceNode*),
        unsigned depth) {
    // a chain of wrappers that is too deep has unknown restrictions
    if (depth > 32) {
        return -1;
    }
    // code that a reference wraps or calls is checked as the outer reference is: also for a sandbox that governs it
    // or the code that created it
    if (depth && sandbox_restricted(rcr)) {
        return -1;
    }
    // the callback that a sandbox-bound reference wraps, or that a system thread capability starts
    if (const ResolvedCallReferenceNode* inner = qore_get_sandbox_bound_callback(rcr)) {
        return qore_call_reference_run_code_parse_options_intern(inner, po, xsink, sandbox_restricted, depth + 1);
    }
    if (const ResolvedCallReferenceNode* inner = qore_system_thread_call_callback(rcr)) {
        return qore_call_reference_run_code_parse_options_intern(inner, po, xsink, sandbox_restricted, depth + 1);
    }
    const QoreMethod* m = qore_call_reference_code_method(rcr);
    // a reference to a builtin function runs builtin code, whichever Program created it
    if (!m && rcr->getType() != NT_RUNTIME_CLOSURE) {
        const QoreFunction* f = rcr->getFunction();
        if (f && !f->getClass() && !f->hasUser()) {
            return 0;
        }
    }
    // a pseudo-method reference calls the code member of a hash with the method's name, else builtin code
    if (const RunTimePseudoMethodReferenceNode* r = qore_exact_node_cast<RunTimePseudoMethodReferenceNode>(rcr)) {
        // defensive: a reference to a weak hash would call a member that its owner can change before the call; no
        // script makes one, as reading an lvalue resolves a weak reference to the hash (eval_resolve_weakref())
        if (r->getValue().getType() == NT_WEAKREF_HASH) {
            return -1;
        }
        ReferenceHolder<QoreHashNode> member_hash(xsink);
        std::optional<QoreHashCallRefHelper> member_code;
        const ResolvedCallReferenceNode* member = r->getHashMember(member_hash, member_code, xsink);
        if (*xsink) {
            return -1;
        }
        return member
            ? qore_call_reference_run_code_parse_options_intern(member, po, xsink, sandbox_restricted, depth + 1)
            : 0;
    }
    // a member holding code of an object, which its object's code can replace before the call, and a member pinned
    // for a call have unknown restrictions
    if (const RunTimeObjectMethodReferenceNode* r = qore_exact_node_cast<RunTimeObjectMethodReferenceNode>(rcr)) {
        if (!r->findMethod()) {
            return -1;
        }
    }
    if (qore_exact_node_cast<RunTimePinnedMemberReferenceNode>(rcr)
            || qore_exact_node_cast<QorePinnedDirectMemberNode>(rcr)) {
        return -1;
    }
    if (m) {
        // a method runs in the Program of its class
        if (qore_class_code_parse_options(m->getClass(), po)) {
            return -1;
        }
    } else {
        // the Program that defines a closure can have been deleted: its code cannot run anymore, and its restrictions
        // are not known (fails closed), as for a function reference (qore_call_reference_code_parse_options()); the
        // reference to it is held while its options are read
        QoreSourceProgramHolder closure_holder(xsink);
        if (qore_call_reference_closure_program_deleted(rcr, closure_holder)) {
            return -1;
        }
        QoreParseOptions code_po;
        bool restricted = false;
        bool library_module = false;
        int rc = qore_call_reference_code_parse_options(rcr, code_po, xsink, &restricted, &library_module);
        if (*xsink || rc < 0) {
            return -1;
        }
        if (rc > 0) {
            if (restricted) {
                return -1;
            }
            if (!library_module) {
                po |= code_po;
            }
        } else if (!qore_call_reference_is_builtin_code(rcr)) {
            // a reference without a Program that is not one to builtin code
            return -1;
        }
    }
    // a method of an object, or a closure bound to one, can call the methods of the object's own class, which can
    // override those of the class that declares the method (an inherited method of a class of the host on an object
    // of a restricted subclass)
    if (const QoreObject* obj = qore_call_reference_object(rcr)) {
        // every class of the object's hierarchy: a class between the object's class and that of the method can be
        // a restricted Program's class that a class of another Program inherits
        QoreClassHierarchyIterator hi(*obj->getClass());
        while (hi.next()) {
            if (qore_class_code_parse_options(&hi.get(), po)) {
                return -1;
            }
        }
    }
    return 0;
}

int qore_call_reference_run_code_parse_options(const ResolvedCallReferenceNode* rcr, QoreParseOptions& po,
        ExceptionSink* xsink, bool (*sandbox_restricted)(const ResolvedCallReferenceNode*)) {
    assert(rcr);
    assert(sandbox_restricted);
    return qore_call_reference_run_code_parse_options_intern(rcr, po, xsink, sandbox_restricted, 0);
}

bool RunTimeObjectMethodReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const RunTimeObjectMethodReferenceNode* vc = qore_exact_node_cast<RunTimeObjectMethodReferenceNode>(v);
    return vc && obj == vc->obj && method == vc->method;
}

int qore_resolve_call_reference_type_args(std::vector<QoreParseTypeInfo*>& parse_type_args,
        const QoreProgramLocation* loc, std::vector<const QoreTypeInfo*>& type_args) {
    int err = 0;
    type_args.clear();
    type_args.reserve(parse_type_args.size());
    for (QoreParseTypeInfo* pti : parse_type_args) {
        type_args.push_back(QoreParseTypeInfo::resolveAny(pti, loc, err));
        delete pti;
    }
    parse_type_args.clear();
    return err ? -1 : 0;
}

UnresolvedProgramCallReferenceNode::UnresolvedProgramCallReferenceNode(const QoreProgramLocation* loc, char* n_str)
        : AbstractUnresolvedCallReferenceNode(loc, false), str(n_str) {
}

UnresolvedProgramCallReferenceNode::~UnresolvedProgramCallReferenceNode() {
    free(str);
    for (QoreParseTypeInfo* pti : explicit_parse_type_args) {
        delete pti;
    }
}

int UnresolvedProgramCallReferenceNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    // a call reference in an expression that may not use user code is recorded (qore#9207)
    parse_context.recordUserCode("creates a call reference");
    parse_context.typeInfo = callReferenceTypeInfo;
    // the following function returns the argument if there's an error
    val = qore_root_ns_private::parseResolveCallReference(this);
    return val.getInternalNode() == this ? -1 : 0;
}

int qore_parse_check_self_method_use(const QoreProgramLocation* loc, const QoreParseContext& parse_context,
        const char* what, const char* name) {
    if (!(parse_context.pflag & PF_CONST_EXPRESSION)) {
        return 0;
    }
    parse_error(*loc, "cannot %s non-static method '%s' in an expression that is evaluated without an object, such as "
        "the value of a switch case", what, name);
    return -1;
}

int UnresolvedCallReferenceNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    // a call reference in an expression that may not use user code is recorded (qore#9207)
    parse_context.recordUserCode("creates a call reference");
    parse_context.typeInfo = callReferenceTypeInfo;

    // try to resolve a method call if bare references are allowed
    // and we are parsing in an object context
    if (parse_check_parse_option(PO_ALLOW_BARE_REFS) && parse_context.oflag) {
        // resolve the unqualified self-method reference against the ambient lexical class rather than
        // parse_context.class_ctx: they are not always the same object, and class_ctx is not guaranteed to be
        // set whenever oflag is (e.g. in a base-constructor argument list oflag is set but class_ctx is null,
        // while the lexical class is the derived class being constructed). Using parse_get_class() keeps
        // self-method reference resolution consistent with bare self-member resolution (see
        // parseResolveBarewordIntern()) and avoids dereferencing a null class context
        if (QoreClass* qc = parse_get_class()) {
            const QoreMethod* m = qore_class_private::parseFindSelfMethod(qc, str);
            // as for a call of the method (qore#6843)
            if (m && qore_class_private::parseCheckSandboxMethodAccess(loc, m, qore_class_private::get(*qc), false)) {
                return -1;
            }
            if (m && qore_parse_check_self_method_use(loc, parse_context, "take a reference to", str)) {
                return -1;
            }
            if (m) {
                if (!explicit_parse_type_args.empty()) {
                    parse_error(*loc, "explicit type arguments are not supported in the call reference '\\%s()' to a "
                        "method; call the method, or reference a function", str);
                    return -1;
                }
                // a reference allows the call that naming the method would
                int err = check_call_reference_domain(loc, parse_context, m);
                // a reference to a method of the object needs an object (qore#8987)
                QoreParseObjectUseRecorder::parseUse();
                val = new ParseSelfMethodReferenceNode(loc, m);
                delete this;
                return err;
            }
        }
    } else if (parse_context.class_ctx) {
        qore_class_private* priv = qore_class_private::get(*const_cast<QoreClass*>(parse_context.class_ctx));
        const QoreMethod* m = priv->parseFindStaticMethod(str, priv);
        if (m) {
            assert(m->isStatic());
            if (!explicit_parse_type_args.empty()) {
                parse_error(*loc, "explicit type arguments are not supported in the call reference '\\%s()' to a "
                    "method; call the method, or reference a function", str);
                return -1;
            }
            // resolve to the same node as the qualified form (\Class::method()) so that both spellings
            // evaluate and lower identically
            // a reference allows the call that naming the method would
            int err = check_call_reference_domain(loc, parse_context, m);
            val = new LocalStaticMethodCallReferenceNode(loc, m);
            delete this;
            return err;
        }
    }

    // the following function returns the argument if there's an error
    val = qore_root_ns_private::parseResolveCallReference(this);
    return val.getInternalNode() == this ? -1 : 0;
}

LocalStaticMethodCallReferenceNode::LocalStaticMethodCallReferenceNode(const QoreProgramLocation* loc,
        const QoreMethod* n_method, const QoreClass* n_scope_cls) : ResolvedCallReferenceNodeIntern(loc, true),
        method(n_method),
        scope_cls(n_scope_cls && n_method && n_scope_cls != n_method->getClass() ? n_scope_cls : nullptr) {
    if (scope_cls) {
        receiver_type_info = qore_class_private::get(*scope_cls)->getStaticCallReceiverTypeInfo(*method);
    }
}

ResolvedCallReferenceNode* LocalStaticMethodCallReferenceNode::newReference(const QoreProgramLocation* loc,
        const QoreMethod& m, QoreProgram* pgm, const qore_class_private* class_ctx,
        const QoreTypeInfo* receiver_type_info, ExceptionSink* xsink) {
    if (qore_check_reference_type(receiver_type_info, m.getName(), xsink)) {
        return nullptr;
    }
    return new StaticMethodCallReferenceNode(loc, &m, pgm, class_ctx, receiver_type_info);
}

const QoreTypeInfo* LocalStaticMethodCallReferenceNode::getRuntimeReceiverTypeInfo(const QoreMethod& m,
        const QoreClass* scope_cls, const qore_class_private* code_class) {
    const QoreClass* mcls = m.getClass();
    if (!mcls) {
        return nullptr;
    }
    // the method of a class without type parameters that has variants of a generic class binds the type parameters
    // of the generic class wherever it is called from (qore#6448)
    if (!mcls->hasTypeParameters()) {
        return qore_class_private::getInheritedStaticCallReceiverTypeInfo(m);
    }
    if (scope_cls) {
        if (const QoreTypeInfo* rv = qore_class_private::get(*scope_cls)->getStaticCallReceiverTypeInfo(m)) {
            return rv;
        }
    }
    // in the code of a class that is or inherits the method's class, the receiver of the running instantiation of
    // the code: the specialization of the method's class that it is or inherits (as a call in the class's code is
    // bound at parse time; see qore_class_private::parseGetStaticCallReceiverTypeInfo())
    ClassAccess access;
    if (!code_class || !code_class->getClass(*qore_class_private::get(*mcls), access)) {
        return nullptr;
    }
    // the code of a class without type parameters binds them to the specialization that it inherits, also when it
    // declares a method of the same name, which the reference does not name then
    if (!code_class->hasTypeParams()) {
        return code_class->getStaticCallReceiverTypeInfo(m);
    }
    const QoreTypeInfo* current = runtime_get_receiver_type_info();
    if (!current) {
        return nullptr;
    }
    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(current)) {
        return qore_class_private::get(*pti->getBaseClass())->getParameterizedBaseTypeInfo(pti, mcls);
    }
    const QoreClass* current_cls = QoreTypeInfo::getUniqueReturnClass(current);
    return current_cls ? qore_class_private::get(*current_cls)->getStaticCallReceiverTypeInfo(m) : nullptr;
}

const QoreTypeInfo* LocalStaticMethodCallReferenceNode::getCallReceiverTypeInfo(const QoreMethod& m,
        const QoreTypeInfo* receiver_type_info, const QoreListNode* args, ExceptionSink* xsink) {
    if (receiver_type_info) {
        return receiver_type_info;
    }
    const QoreClass* mcls = m.getClass();
    if (!mcls) {
        return nullptr;
    }
    if (!mcls->hasTypeParameters()) {
        return qore_class_private::getInheritedStaticCallReceiverTypeInfo(m);
    }
    return qore_method_private::get(m)->getFunction()->runtimeInferClassReceiverTypeInfo(args, xsink);
}

const QoreTypeInfo* LocalStaticMethodCallReferenceNode::getCallReceiverTypeInfo(const QoreMethod& m,
        const QoreTypeInfo* receiver_type_info, const QoreListNode*& args,
        QoreListNodeEvalOptionalRefHolder& eval_args, ExceptionSink* xsink) {
    if (receiver_type_info) {
        return receiver_type_info;
    }
    const QoreClass* mcls = m.getClass();
    if (!mcls) {
        return nullptr;
    }
    if (!mcls->hasTypeParameters()) {
        return qore_class_private::getInheritedStaticCallReceiverTypeInfo(m);
    }
    // the type arguments are inferred from the values of the arguments
    if (args && args->needs_eval()) {
        eval_args.assignEval(args);
        if (*xsink) {
            return nullptr;
        }
        args = *eval_args;
    }
    return qore_method_private::get(m)->getFunction()->runtimeInferClassReceiverTypeInfo(args, xsink);
}

// evalImpl(): return value requires a deref(xsink) if not 0
QoreValue LocalStaticMethodCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue LocalStaticMethodCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    QoreProgram* call_pgm = rc.getProgram() ? rc.getProgram() : ::getProgram();
    const qore_class_private* cls = rc.getClass() ? rc.getClass() : runtime_get_class();
    return newReference(loc, *method, call_pgm, cls,
        receiver_type_info ? receiver_type_info : getRuntimeReceiverTypeInfo(*method, nullptr, cls), xsink);
}

QoreValue LocalStaticMethodCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, eval_args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_method_private::eval(*method, xsink, rc, nullptr, args, nullptr, nullptr, rti);
}

QoreValue LocalStaticMethodCallReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // as dispatchValue(): the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_method_private::evalStaticGivenArgs(*method, xsink, rc, args, nullptr, nullptr, rti);
}

QoreValue LocalStaticMethodCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, eval_args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_method_private::evalNamed(*method, xsink, rc, nullptr, args, false, nullptr, rti, nullptr,
        arg_names, policy);
}

QoreValue LocalStaticMethodCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // Compatibility semantics do not change the permissions of the reference's creator.
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, eval_args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_method_private::eval(policy, *method, xsink, rc, nullptr, args, nullptr, nullptr, rti);
}

bool LocalStaticMethodCallReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const LocalStaticMethodCallReferenceNode* vc = dynamic_cast<const LocalStaticMethodCallReferenceNode*>(v);
    //printd(5, "LocalStaticMethodCallReferenceNode::is_equal_hard() %p == %p (%p %s)\n", uf, vc ? vc->uf : 0, v,
    //  v ? v->getTypeName() : "n/a");
    return vc && method == vc->method && receiver_type_info == vc->receiver_type_info;
}

QoreFunction* LocalStaticMethodCallReferenceNode::getFunction() const {
    return method ? qore_method_private::get(*method)->getFunction() : nullptr;
}

// evalImpl(): return value requires a deref(xsink) if not 0
QoreValue LocalMethodCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue LocalMethodCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    QoreObject* o = get_method_reference_object(*method, rc, xsink);
    if (!o) {
        return QoreValue();
    }
    return new RunTimeResolvedMethodReferenceNode(loc, o, method,
        rc.getClass() ? rc.getClass() : runtime_get_class());
}

QoreValue LocalMethodCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return qore_method_private::eval(*method, xsink, rc, runtime_get_stack_object(), args, nullptr);
}

QoreValue LocalMethodCallReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // as dispatchValue(): the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return qore_method_private::evalGivenArgs(*method, xsink, rc, runtime_get_stack_object(), args);
}

QoreValue LocalMethodCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return qore_method_private::evalNamed(*method, xsink, rc, runtime_get_stack_object(), args, false, nullptr,
        nullptr, nullptr, arg_names, policy);
}

QoreValue LocalMethodCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // Compatibility semantics do not change the permissions of the reference's creator.
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return qore_method_private::eval(policy, *method, xsink, rc, runtime_get_stack_object(), args, nullptr);
}

bool LocalMethodCallReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const LocalMethodCallReferenceNode* vc = dynamic_cast<const LocalMethodCallReferenceNode*>(v);
    //printd(5, "LocalMethodCallReferenceNode::is_equal_hard() %p == %p (%p %s)\n", uf, vc ? vc->uf : 0, v,
    //  v ? v->getTypeName() : "n/a");
    return vc && method == vc->method;
}

StaticMethodCallReferenceNode::StaticMethodCallReferenceNode(const QoreProgramLocation* loc,
        const QoreMethod* n_method, QoreProgram* n_pgm, const qore_class_private* n_class_ctx,
        const QoreTypeInfo* n_receiver_type_info)
        : LocalStaticMethodCallReferenceNode(loc, n_method, false), pgm(n_pgm), class_ctx(n_class_ctx) {
    receiver_type_info = n_receiver_type_info;
    // reuse pgm->depRef() below when pgm is the creating Program (qore#9709)
    captureCreatorParseOptions(pgm && pgm == ::getProgram());
    assert(pgm);
    //printd(5, "StaticMethodCallReferenceNode::StaticMethodCallReferenceNode() this: %p %s::%s()\n", this,
    //  n_method->getClass()->getName(), n_method->getName());
    //printd(5, "StaticMethodCallReferenceNode::StaticMethodCallReferenceNode() this: %p calling
    //  QoreProgram::depRef() pgm: %p\n", this, pgm);
    // the type arguments of a generic receiver can be types of another Program; their declarations are referenced
    // first, as this can fail
    const QoreParameterizedClassTypeInfo* pti = receiver_type_info
        ? QoreTypeInfo::getParameterizedClassType(receiver_type_info) : nullptr;
    if (pti) {
        receiver_type_decls.add(receiver_type_info);
    }
    // make a weak reference to the Program - a strong reference (QoreProgram::ref()) could cause a recursive
    // reference
    pgm->depRef();
    // the classes are referenced, as the Program's copies of the classes that it imported are released with it
    // (qore#6622); a class can refer to the reference (from a static variable or a constant), but the deletion of
    // the Program releases those values with their own reference counts, so this does not make a recursive reference
    const qore_class_private* receiver_cls = nullptr;
    if (receiver_type_info) {
        if (pti) {
            receiver_cls = qore_class_private::get(*pti->getBaseClass());
        } else if (const QoreClass* rcls = QoreTypeInfo::getUniqueReturnClass(receiver_type_info)) {
            receiver_cls = qore_class_private::get(*rcls);
        }
    }
    const qore_class_private* classes[3] = {
        method->getClass() ? qore_class_private::get(*method->getClass()) : nullptr,
        class_ctx,
        receiver_cls,
    };
    for (unsigned i = 0; i < 3; ++i) {
        if (classes[i]) {
            classes[i]->ref();
            held_classes[i] = classes[i];
        }
    }
    // a reference created with no class context is called with none, so that a call selects only the public variants
    // of the method, not those that the class context of the code calling it could select
    if (!class_ctx) {
        class_ctx = qore_no_class_ctx();
    }
}

bool StaticMethodCallReferenceNode::derefImpl(ExceptionSink* xsink) {
    //printd(5, "StaticMethodCallReferenceNode::deref() this: %p pgm: %p refs: %d -> %d\n", this, pgm,
    //  reference_count(), reference_count() - 1);
    for (const qore_class_private* cls : held_classes) {
        if (cls) {
            const_cast<qore_class_private*>(cls)->deref(false, false, false);
        }
    }
    pgm->depDeref();
#ifdef DEBUG
    pgm = nullptr;
#endif
    carried_lent.clear();
    return ResolvedCallReferenceNode::derefImpl(xsink);
}

QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodCallReferenceNode::dispatchValueImpl(const QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    // issue #4964: do not set object or class context until arguments are evaluated
    // do not set pgm context here before evaluating args
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, eval_args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink, [this, xsink, rti] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::eval(*method, xsink, rc, nullptr, args, class_ctx, pgm, rti);
    });
}

QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodCallReferenceNode::execValueTmpArgsImpl(QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // as dispatchValue(): the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, xsink);
        if (*xsink) {
            return QoreValue();
        }
        return qore_method_private::evalStaticGivenArgs(*method, xsink, rc, args, class_ctx, pgm, rti);
    });
}

QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodCallReferenceNode::dispatchNamedImpl(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, eval_args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &arg_names, policy, rti] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::evalNamed(*method, xsink, rc, nullptr, args, false, class_ctx, rti, nullptr,
            arg_names, policy, pgm);
    });
}

QORE_INTERN_ALWAYS_INLINE QoreValue StaticMethodCallReferenceNode::dispatchLexicalValueImpl(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    // issue #4964: do not set object or class context until arguments are evaluated
    // do not set pgm context here before evaluating args
    QoreListNodeEvalOptionalRefHolder eval_args(xsink);
    const QoreTypeInfo* rti = getCallReceiverTypeInfo(*method, receiver_type_info, args, eval_args, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &policy, rti] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // Compatibility semantics do not change the permissions of the reference's creator.
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::eval(policy, *method, xsink, rc, nullptr, args, class_ctx, pgm, rti);
    });
}

DeferredStaticMethodCallReferenceNode::DeferredStaticMethodCallReferenceNode(const QoreProgramLocation* loc,
        const char* n_class_path, const char* n_method_name)
        : ResolvedCallReferenceNodeIntern(loc, true), class_path(n_class_path ? n_class_path : ""),
        method_name(n_method_name ? n_method_name : "") {
}

bool DeferredStaticMethodCallReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const DeferredStaticMethodCallReferenceNode* d = qore_exact_node_cast<DeferredStaticMethodCallReferenceNode>(v);
    return d && class_path == d->class_path && method_name == d->method_name;
}

ResolvedCallReferenceNode* DeferredStaticMethodCallReferenceNode::resolve(RuntimeConfig& rc,
        ExceptionSink* xsink) const {
    if (class_path.empty() || method_name.empty()) {
        xsink->raiseException("CALL-REFERENCE-ERROR", "cannot resolve method call reference '%s::%s()'",
            class_path.c_str(), method_name.c_str());
        return nullptr;
    }

    QoreProgram* pgm = rc.getProgram() ? rc.getProgram() : getProgram();
    if (!pgm) {
        xsink->raiseException("CALL-REFERENCE-ERROR",
            "cannot resolve method call reference '%s::%s()': no program context",
            class_path.c_str(), method_name.c_str());
        return nullptr;
    }

    const QoreClass* qc = qore_aot_resolve_class_ref(pgm, class_path.c_str(), false);
    if (!qc) {
        xsink->raiseException("CALL-REFERENCE-ERROR",
            "cannot resolve class '%s' for method call reference '%s()'",
            class_path.c_str(), method_name.c_str());
        return nullptr;
    }

    ClassAccess access = Public;
    const QoreMethod* method = qc->findStaticMethod(method_name.c_str(), access);
    if (!method) {
        method = qc->findMethod(method_name.c_str(), access);
    }
    if (!method) {
        xsink->raiseException("CALL-REFERENCE-ERROR",
            "cannot resolve method call reference '%s::%s()'",
            class_path.c_str(), method_name.c_str());
        return nullptr;
    }
    if (access > Public && !qore_class_private::runtimeCheckPrivateClassAccess(*qc)) {
        xsink->raiseException("ILLEGAL-CALL-REFERENCE",
            "cannot create a call reference to %s %s::%s() from outside the class",
            privpub(access), class_path.c_str(), method_name.c_str());
        return nullptr;
    }

    QoreProgram* call_pgm = rc.getProgram() ? rc.getProgram() : pgm;
    const qore_class_private* cls = rc.getClass() ? rc.getClass() : runtime_get_class();
    if (method->isStatic()) {
        return LocalStaticMethodCallReferenceNode::newReference(loc, *method, call_pgm, cls,
            LocalStaticMethodCallReferenceNode::getRuntimeReceiverTypeInfo(*method, qc, cls), xsink);
    }

    QoreObject* obj = rc.getObject() ? rc.getObject() : runtime_get_stack_object();
    if (!obj) {
        xsink->raiseException("CALL-REFERENCE-ERROR",
            "cannot create instance method call reference '%s::%s()': no current object",
            class_path.c_str(), method_name.c_str());
        return nullptr;
    }
    if (!cls || !qore_class_private::runtimeCheckSelfClassAccess(*qc, cls)) {
        const char* caller_name = cls ? cls->name.c_str() : "<none>";
        xsink->raiseException("ILLEGAL-CALL-REFERENCE",
            "cannot take a reference to non-static method '%s::%s()' from class '%s': '%s' is not a base class of '%s'",
            qc->getName(), method_name.c_str(), caller_name, qc->getName(), caller_name);
        return nullptr;
    }
    if (!qore_class_private::runtimeCheckSelfClassMembership(*qc, qore_class_private::get(*obj->getClass()))) {
        const char* obj_cls_name = obj->getClassName();
        xsink->raiseException("ILLEGAL-CALL-REFERENCE",
            "cannot take a reference to non-static method '%s::%s()' on object of class '%s': '%s' is not a base class of '%s'",
            qc->getName(), method_name.c_str(), obj_cls_name, qc->getName(), obj_cls_name);
        return nullptr;
    }
    return new RunTimeResolvedMethodReferenceNode(loc, obj, method, cls);
}

QoreValue DeferredStaticMethodCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue DeferredStaticMethodCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink) const {
    assert(needs_deref);
    return resolve(rc, xsink);
}

QoreValue DeferredStaticMethodCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    ResolvedCallReferenceNode* ref = resolve(rc, xsink);
    if (!ref) {
        return QoreValue();
    }
    QoreValue rv = ref->invoke(args, xsink);
    ref->deref(xsink);
    return rv;
}

QoreValue DeferredStaticMethodCallReferenceNode::dispatchNamed(const QoreListNode* args,
        const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    ResolvedCallReferenceNode* ref = resolve(rc, xsink);
    if (!ref) {
        return QoreValue();
    }
    QoreValue rv = qore_call_ref_invoke_named(ref, args, arg_names, policy, xsink);
    ref->deref(xsink);
    return rv;
}

QoreValue DeferredStaticMethodCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // Compatibility semantics do not change the permissions of the reference's creator.
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    ResolvedCallReferenceNode* ref = resolve(rc, xsink);
    if (!ref) {
        return QoreValue();
    }
    QoreValue rv = qore_resolved_call_reference_node_ops(ref).invokeLexical(args, xsink, policy);
    ref->deref(xsink);
    return rv;
}

MethodCallReferenceNode::MethodCallReferenceNode(const QoreProgramLocation* loc, const QoreMethod* n_method,
        QoreProgram* n_pgm) : LocalMethodCallReferenceNode(loc, n_method, false), obj(runtime_get_stack_object()) {
    captureCreatorParseOptions();
    assert(obj);
    //printd(5, "MethodCallReferenceNode::MethodCallReferenceNode() this: %p %s::%s()\n", this,
    //  n_method->getClass()->getName(), n_method->getName());
    //printd(5, "MethodCallReferenceNode::MethodCallReferenceNode() this: %p calling QoreProgram::depRef() pgm: %p\n",
    //  this, pgm);
    // make a weak reference to the object
    obj->tRef();
}

bool MethodCallReferenceNode::derefImpl(ExceptionSink* xsink) {
    //printd(5, "MethodCallReferenceNode::deref() this: %p pgm: %p refs: %d -> %d\n", this, pgm, reference_count(),
    //  reference_count() - 1);
    obj->tDeref();
    return ResolvedCallReferenceNode::derefImpl(xsink);
}

QoreValue MethodCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::eval(*method, xsink, rc, obj, args);
    });
}

QoreValue MethodCallReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // as dispatchValue(): the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::evalGivenArgs(*method, xsink, rc, obj, args);
    });
}

QoreValue MethodCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &arg_names, policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::evalNamed(*method, xsink, rc, obj, args, false, nullptr, nullptr, nullptr,
            arg_names, policy);
    });
}

QoreValue MethodCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink, &policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // Compatibility semantics do not change the permissions of the reference's creator.
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
        return qore_method_private::eval(policy, *method, xsink, rc, obj, args);
    });
}

UnresolvedStaticMethodCallReferenceNode::UnresolvedStaticMethodCallReferenceNode(const QoreProgramLocation* loc,
        NamedScope* n_scope) : AbstractUnresolvedCallReferenceNode(loc, false), scope(n_scope) {
    //printd(5, "UnresolvedStaticMethodCallReferenceNode::UnresolvedStaticMethodCallReferenceNode(%s) this: %p\n",
    //  n_scope->ostr, this);
}

UnresolvedStaticMethodCallReferenceNode::~UnresolvedStaticMethodCallReferenceNode() {
    //printd(5, "UnresolvedStaticMethodCallReferenceNode::~UnresolvedStaticMethodCallReferenceNode() this: %p\n",
    //  this);
    delete scope;
    for (QoreParseTypeInfo* pti : explicit_parse_type_args) {
        delete pti;
    }
}

int UnresolvedStaticMethodCallReferenceNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    // a call reference in an expression that may not use user code is recorded (qore#9207)
    parse_context.recordUserCode("creates a call reference");
    parse_context.typeInfo = callReferenceTypeInfo;

    std::string source_receiver_path;
    if (scope->size() >= 2) {
        for (unsigned i = 0; i < (scope->size() - 1); ++i) {
            if (i) {
                source_receiver_path += "::";
            }
            source_receiver_path += (*scope)[i];
        }
    }
    std::string deferred_source_receiver_path;
    if (!source_receiver_path.empty()) {
        deferred_source_receiver_path = qore_aot_get_deferred_source_symbol_path(loc, source_receiver_path.c_str(),
            QoreAOTSourceSymbolKind::Class);
    }
    const bool defer_source_static_receiver = !deferred_source_receiver_path.empty();
    bool defer_source_function = false;
    std::string deferred_source_function_path;
    if (scope->size() >= 2) {
        deferred_source_function_path = qore_aot_get_deferred_source_symbol_path(loc, scope->ostr,
            QoreAOTSourceSymbolKind::Function);
        defer_source_function = !deferred_source_function_path.empty();
        if (!defer_source_function && !defer_source_static_receiver) {
            deferred_source_function_path = qore_aot_get_deferred_source_symbol_path(loc, scope->getIdentifier(),
                QoreAOTSourceSymbolKind::Function);
            defer_source_function = !deferred_source_function_path.empty();
        }
    }
    if (defer_source_static_receiver && !defer_source_function) {
        // as for a class that is not deferred below
        if (!explicit_parse_type_args.empty()) {
            parse_error(*loc, "explicit type arguments are not supported in the call reference '\\%s()' to a "
                "method; call the method, or reference a function", scope->ostr);
            return -1;
        }
        qore_class_private* class_ctx = parse_context.oflag
            ? qore_class_private::get(*const_cast<QoreClass*>(
                QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo())))
            : parse_get_class_priv();
        QoreClass* import_qc = qore_root_ns_private::parseFindScopedClassWithMethod(
            loc, *scope, false);
        if (import_qc && class_ctx
                && !qore_class_private::parseCheckPrivateClassAccess(*import_qc, class_ctx)) {
            class_ctx = nullptr;
        }
        const QoreMethod* import_method = nullptr;
        if (import_qc) {
            qore_class_private* import_priv = qore_class_private::get(*import_qc);
            import_method = parse_context.oflag && parse_check_parse_option(PO_ALLOW_BARE_REFS)
                    && class_ctx && qore_class_private::parseCheckSelfClassAccess(*import_qc, class_ctx)
                ? import_priv->parseFindAnyMethodStaticFirst(scope->getIdentifier(), class_ctx)
                : import_priv->parseFindStaticMethod(scope->getIdentifier(), class_ctx);
        }
        // a reference to a normal method of a class of the object that is declared in another source is bound to
        // the object as when the class is not deferred; a method that is not found yet counts as one (qore#8987)
        if (parse_context.oflag && (!import_method || !import_method->isStatic())) {
            QoreParseObjectUseRecorder::parseUse();
            if (import_method && qore_parse_check_self_method_use(loc, parse_context, "take a reference to",
                    scope->getIdentifier())) {
                return -1;
            }
        }
        std::string method_path = deferred_source_receiver_path;
        method_path += "::";
        method_path += scope->getIdentifier();
        if (QoreProgram* pgm = parse_context.pgm ? parse_context.pgm : getProgram()) {
            qore_aot_record_source_parse_call_import(pgm, loc, method_path.c_str(),
                true, import_method);
        }
        val = new DeferredStaticMethodCallReferenceNode(loc, deferred_source_receiver_path.c_str(),
            scope->getIdentifier());
        deref();
        return 0;
    }

    QoreClass* qc = qore_root_ns_private::parseFindScopedClassWithMethod(loc, *scope, false);
    if (qc && !explicit_parse_type_args.empty()) {
        // a call reference to a method does not take explicit type arguments (they would be ignored silently)
        parse_error(*loc, "explicit type arguments are not supported in the call reference '\\%s()' to a method; "
            "call the method, or reference a function", scope->ostr);
        return -1;
    }
    // a call reference that names a deprecated class (qore#95)
    if (qc && scope->size() > 1) {
        qore_class_private::get(*qc)->parseCheckDeprecated(loc);
    }
    // a reference to a function defined in a namespace
    auto make_function_ref = [&](const FunctionEntry* fe) -> int {
        LocalFunctionCallReferenceNode* fr = new LocalFunctionCallReferenceNode(loc, fe->getFunction());
        fr->setFunctionEntry(fe);
        // the explicit type arguments of \NS::f<T>() instantiate the function when the reference is called
        if (!explicit_parse_type_args.empty()) {
            std::vector<const QoreTypeInfo*> type_args;
            if (qore_resolve_call_reference_type_args(explicit_parse_type_args, loc, type_args)) {
                fr->deref(nullptr);
                return -1;
            }
            fr->setExplicitTypeArgs(std::move(type_args));
        }
        deref();
        val = fr;
        return parse_init_same_level(fr, val, parse_context);
    };

    if (!qc) {
        // see if this is a function call to a function defined in a namespace
        const FunctionEntry* fe = qore_root_ns_private::parseResolveFunctionEntry(*scope);
        if (fe) {
            return make_function_ref(fe);
        }
        if (qore_aot_source_parse_active() && scope->size() >= 2) {
            // the reference is resolved by name when the program runs, as a function or as a static method, without
            // the explicit type arguments, as a deferred call is; a method reference never takes them (qore#10164)
            if (!explicit_parse_type_args.empty()) {
                parse_error(*loc, "cannot defer unresolved %scall reference '\\%s()' with explicit type arguments; "
                    "load the module that declares it when the source is compiled, or reference it without type "
                    "arguments", defer_source_function ? "function " : "", scope->ostr);
                return -1;
            }
            if (QoreProgram* pgm = parse_context.pgm ? parse_context.pgm : getProgram()) {
                if (defer_source_function) {
                    qore_aot_record_source_parse_call_import(pgm, loc,
                        deferred_source_function_path.c_str(), false);
                } else {
                    if (defer_source_static_receiver) {
                        std::string method_path = deferred_source_receiver_path;
                        method_path += "::";
                        method_path += scope->getIdentifier();
                        qore_aot_record_source_parse_call_import(pgm, loc,
                            method_path.c_str(), true);
                    } else {
                        qore_aot_record_source_parse_call_import(pgm, loc, scope->ostr, true);
                    }
                }
            }
            if (defer_source_function) {
                val = new DeferredFunctionCallReferenceNode(loc, qore_aot_get_deferred_source_function_name(
                    scope->ostr, deferred_source_function_path).c_str());
                deref();
                return 0;
            }
            val = new DeferredStaticMethodCallReferenceNode(loc,
                defer_source_static_receiver ? deferred_source_receiver_path.c_str() : source_receiver_path.c_str(),
                scope->getIdentifier());
            deref();
            return 0;
        }
        parse_error(*loc, "reference to undefined class '%s' in '%s()'", scope->get(scope->size() - 2), scope->ostr);
        return -1;
    }

    qore_class_private* class_ctx = parse_context.oflag
        ? qore_class_private::get(*const_cast<QoreClass*>(
            QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
        )
        : parse_get_class_priv();
    if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx)) {
        class_ctx = nullptr;
    }

    const QoreMethod* qm = nullptr;
    // try to find a pointer to a non-static method only if parsing in the class's context,
    // bare references are enabled, and self is an instance of qc (qore#9344)
    bool bare_method = parse_context.oflag && parse_check_parse_option(PO_ALLOW_BARE_REFS);
    bool self_is_qc = bare_method && class_ctx && qore_class_private::parseCheckSelfClassAccess(*qc, class_ctx);
    if (self_is_qc) {
        qm = qore_class_private::get(*qc)->parseFindAnyMethodStaticFirst(scope->getIdentifier(), class_ctx);
        //assert(!qm || !qm->isStatic());

        if (qm && !qm->isStatic() && !strcmp(qm->getName(), "copy")) {
            parseException(*loc, "INVALID-METHOD", "cannot take a reference to base class copy method %s::%s()",
                qc->getName(), scope->getIdentifier());
            return -1;
        }
    } else {
        qm = qore_class_private::get(*qc)->parseFindStaticMethod(scope->getIdentifier(), class_ctx);
    }

    if (!qm && scope->size() == 2) {
        // the first class with the name has no such method: as for calls, a function of a namespace with the name,
        // a method of the class being parsed or of a parent class with the name (with bare references), and a static
        // method of another class with the name (issue #1527)
        qore_class_private* ref_class_ctx = parse_context.oflag
            ? qore_class_private::get(*const_cast<QoreClass*>(
                QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo())))
            : parse_get_class_priv();
        if (const FunctionEntry* fe = qore_root_ns_private::parseResolveFunctionEntry(*scope)) {
            return make_function_ref(fe);
        }
        // a call with the name would call a closure or call reference in a constant or static variable of a class
        // with the name: the reference keeps the error rather than reach another target than the call
        const QoreTypeInfo* const_type = nullptr;
        bool const_found = false;
        ValueHolder const_val(defer_source_function ? QoreValue()
            : qore_root_ns_private::parseFindReferencedConstantValue(loc, *scope, const_type, const_found, false),
            nullptr);
        const QoreMethod* other_method = nullptr;
        QoreClass* other_qc = nullptr;
        // a function of another source of an AOT group is resolved at link time
        if (!defer_source_function && !const_found) {
            if (bare_method) {
                other_qc = qore_root_ns_private::parseFindParentClassWithMethod(scope->get(0), scope->getIdentifier(),
                    ref_class_ctx, other_method);
            }
            if (!other_qc) {
                other_qc = qore_root_ns_private::parseFindClassWithStaticMethod(scope->get(0),
                    scope->getIdentifier(), ref_class_ctx, &other_method);
            }
        }
        if (other_qc && other_method) {
            qc = other_qc;
            qm = other_method;
            class_ctx = ref_class_ctx && qore_class_private::parseCheckPrivateClassAccess(*qc, ref_class_ctx)
                ? ref_class_ctx : nullptr;
        }
    }

    if (!qm) {
        if (self_is_qc) {
            parseException(*loc, "INVALID-METHOD", "class '%s' has no accessible method '%s'", qc->getName(),
                scope->getIdentifier());
        } else if (bare_method) {
            const QoreClass* caller_cls = QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo());
            const QoreMethod* nonstatic = (!caller_cls || !qore_class_private::get(*caller_cls)->parseHasUnresolvedBase())
                ? qore_class_private::get(*qc)->parseFindAnyMethodStaticFirst(scope->getIdentifier(), class_ctx)
                : nullptr;
            if (nonstatic && !nonstatic->isStatic()) {
                const char* caller_name = caller_cls ? caller_cls->getName() : "<unknown>";
                parseException(*loc, "INVALID-METHOD", "cannot take a reference to non-static method '%s::%s()' "
                    "from class '%s': '%s' is not a base class of '%s'", qc->getName(), scope->getIdentifier(),
                    caller_name, qc->getName(), caller_name);
            } else {
                parseException(*loc, "INVALID-METHOD", "class '%s' has no accessible static method '%s'", qc->getName(),
                    scope->getIdentifier());
            }
        } else {
            parseException(*loc, "INVALID-METHOD", "class '%s' has no accessible static method '%s'", qc->getName(),
                scope->getIdentifier());
        }
        return -1;
    }

    // check class capabilities against parse options; the error names the domains that the parse options deny, and
    // the options that deny them (qore#152), with the restriction classes of an uncontrolled API whose runtime does
    // not enforce them (qore#7832)
    if (QoreParseOptions denied = qore_program_private::parseAddDomain(parse_context.pgm, qc->getDomain(),
            qore_class_private::get(*qc)->getUncontrolledApiImpliedDomain())) {
        parse_error(*loc, "class '%s' implements capabilities that are not allowed by current parse options; "
            "functional domain: %s%s", qc->getName(), qore_describe_source_domains(denied.getLo()).c_str(),
            qore_uncontrolled_api_denial_note(denied.getLo() & ~qc->getDomain()).c_str());
        return -1;
    }

    // as for a call of the method (qore#6843); a reference is not a call of the version of a base class by its
    // override: the method is called when the reference is called, which may be anywhere
    if (qore_class_private::parseCheckSandboxMethodAccess(loc, qm, parse_context.oflag
            ? qore_class_private::get(*QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
            : parse_get_class_priv(), false)) {
        return -1;
    }

    // check the functional domains of the method: a reference allows the call that naming the method would
    if (int err = check_call_reference_domain(loc, parse_context, qm)) {
        return err;
    }

    //printd(5, "UnresolvedStaticMethodCallReferenceNode::parseInit() got %s::%s() static: %d\n",
    //  qm->getClass()->getName(), qm->getName(), qm->isStatic());
    if (qm->isStatic()) {
        // a reference to a static method of a generic class through a class that inherits a specialization of it
        // calls it with the type arguments of the specialization, also through the generic class in the code of a
        // class that inherits it, whose class the reference then names (qore#6285)
        // (only if the name resolves to the same method in it, as the class is all that compiled code records of
        // the reference)
        const qore_class_private* code_class = parse_get_class_priv();
        bool current_receiver;
        const QoreClass* ref_cls = qc;
        // (only in the code of a class, and for a method of a generic class: a method of a class that is not generic
        // has a receiver for the variants that it adds to a generic base class's method also in top-level code)
        if (code_class && qm->getClass()->hasTypeParameters()
                && qore_class_private::parseGetStaticCallReceiverTypeInfo(*qm, qc, code_class, current_receiver)
                && qore_class_private::get(*qc)->hasTypeParams()
                && const_cast<qore_class_private*>(code_class)->parseFindStaticMethod(scope->getIdentifier(),
                    code_class) == qm) {
            ref_cls = code_class->cls;
        }
        val = new LocalStaticMethodCallReferenceNode(loc, qm, ref_cls);
    } else {
        if (qore_parse_check_self_method_use(loc, parse_context, "take a reference to", scope->getIdentifier())) {
            return -1;
        }
        // a reference to a normal method is bound to the object (qore#8987)
        QoreParseObjectUseRecorder::parseUse();
        LocalMethodCallReferenceNode* mref = new LocalMethodCallReferenceNode(loc, qm);
        val = mref;
        // a normal method of a parent class found for a class whose abstract methods, once resolved, can give it a
        // method of the name: the reference is bound once they are resolved, so that it calls the method that it
        // calls at run time (qore#7411)
        const qore_class_private* qcp = qore_class_private::get(*qc);
        if (!qore_class_private::get(*qm->getClass())->sameClass(*qcp)
                && !qore_class_private::parseCalledAsOwnMethod(*qm, class_ctx)
                && qcp->parseAbstractMethodPending(scope->getIdentifier())) {
            QoreDeferredMethodBindContext ctx(parse_context);
            std::string mname = scope->getIdentifier();
            const QoreClass* ref_qc = qc;
            qore_root_ns_private::get(*getRootNS())->parseDeferMethodBind(mref,
                [mref, ctx, mname = std::move(mname), ref_qc]() -> int {
                    QoreDeferredMethodBindScope bind_scope(ctx);
                    return mref->parseDeferredMethodBind(bind_scope.parse_context, ref_qc, mname.c_str());
                });
        }
    }
    deref();
    return 0;
}

int LocalMethodCallReferenceNode::parseDeferredMethodBind(QoreParseContext& parse_context, const QoreClass* qc,
        const char* mname) {
    // the method that the reference calls now that the abstract methods are resolved, found as when it was parsed
    qore_class_private* class_ctx = parse_context.oflag
        ? qore_class_private::get(*const_cast<QoreClass*>(
            QoreTypeInfo::getUniqueReturnClass(parse_context.oflag->getTypeInfo()))
        )
        : parse_get_class_priv();
    if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx)) {
        class_ctx = nullptr;
    }
    const QoreMethod* nm = qore_class_private::get(*const_cast<QoreClass*>(qc))->parseFindAnyMethodStaticFirst(
        mname, class_ctx);
    // the reference keeps the method found when it was parsed if the lookup finds no other normal method
    if (!nm || nm->isStatic() || nm == method) {
        return 0;
    }
    method = nm;
    return check_call_reference_domain(loc, parse_context, method);
}

LocalFunctionCallReferenceNode::LocalFunctionCallReferenceNode(const QoreProgramLocation* loc,
        const QoreFunction* n_uf, bool n_needs_eval) : ResolvedCallReferenceNodeIntern(loc, n_needs_eval), uf(n_uf) {
}

LocalFunctionCallReferenceNode::LocalFunctionCallReferenceNode(const QoreProgramLocation* loc,
        const QoreFunction* n_uf) : ResolvedCallReferenceNodeIntern(loc, true), uf(n_uf) {
}

void LocalFunctionCallReferenceNode::setExplicitTypeArgs(std::vector<const QoreTypeInfo*>&& type_args) {
    if (type_args.empty()) {
        explicit_inst.reset();
        return;
    }
    explicit_inst = std::make_shared<QoreTypeParamInstantiation>();
    explicit_inst->type_args = std::move(type_args);
}

//! returns 0 if a new reference can have the type arguments, or -1 with an exception raised if one is refused
static int qore_check_call_reference_type_args(const QoreTypeParamInstantiation& inst, const char* name,
        ExceptionSink* xsink) {
    for (const QoreTypeInfo* arg : inst.type_args) {
        if (qore_check_reference_type(arg, name, xsink)) {
            return -1;
        }
    }
    return 0;
}

QoreValue LocalFunctionCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue LocalFunctionCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    assert(needs_deref);
    QoreProgram* call_pgm = rc.getProgram() ? rc.getProgram() : ::getProgram();
    FunctionCallReferenceNode* rv = new FunctionCallReferenceNode(loc, uf, call_pgm);
    // a reference without explicit type arguments (the common case) pays nothing for them
    if (explicit_inst) {
        rv->explicit_inst = explicit_inst;
        // an explicit type argument can be a type parameter of the generic code that creates the reference (\mk0<U>()
        // in a generic function or a method of a generic class): it is bound here, to the instantiation that is
        // running, as the reference can outlive that code and be called when no such instantiation exists (the same
        // as bindExplicitTypeArgs(), written out: a call of it here measured +44 instructions)
        QoreTypeParamInstantiation resolved;
        if (qore_resolve_explicit_type_param_instantiation(*explicit_inst, resolved)) {
            if (qore_check_call_reference_type_args(resolved, uf->getName(), xsink)) {
                rv->deref(xsink);
                return QoreValue();
            }
            rv->explicit_inst = std::make_shared<QoreTypeParamInstantiation>(std::move(resolved));
        }
        // the reference can outlive the Program of a type argument (issue #6489)
        rv->holdExplicitTypeArgDecls();
    }
    return rv;
}

const LocalFunctionCallReferenceNode::FastCallInfo* LocalFunctionCallReferenceNode::takeFastCallInfo() const {
    uint8_t state = FCS_UNKNOWN;
    // one thread takes the facts; the acquire of a failed exchange pairs with the release store of the facts
    if (!fast_call_state.compare_exchange_strong(state, FCS_TAKING, std::memory_order_acquire,
            std::memory_order_acquire)) {
        return state == FCS_ELIGIBLE ? &fast_call_info : nullptr;
    }
    bool eligible = false;
    // a reference with explicit type arguments instantiates the function when it is called; a function with more
    // than one variant resolves its variant with the arguments, also later, when a parse commit added a variant
    if (!explicit_inst && uf->hasSingleCallVariant()) {
        const AbstractQoreFunctionVariant* variant = uf->first();
        const UserVariantBase* uvb = variant->getUserVariantBase();
        // the variant's code is entered without the generic call path only if it needs nothing of it: see
        // UserVariantBase::isStaticallyFastCallEligible() (also a variant that declares a functional domain, whose
        // check against the caller's restrictions the generic call path makes, is excluded, qore#6337)
        if (uvb && uvb->isStaticallyFastCallEligible() && uvb->getUserSignature()) {
            fast_call_info.variant = variant;
            fast_call_info.uvb = uvb;
            fast_call_info.num_params = uvb->getUserSignature()->numParams();
            eligible = true;
        }
    }
    fast_call_state.store(eligible ? FCS_ELIGIBLE : FCS_NOT_ELIGIBLE, std::memory_order_release);
    return eligible ? &fast_call_info : nullptr;
}

int LocalFunctionCallReferenceNode::bindExplicitTypeArgs(ExceptionSink* xsink) {
    if (explicit_inst) {
        QoreTypeParamInstantiation resolved;
        if (qore_resolve_explicit_type_param_instantiation(*explicit_inst, resolved)) {
            if (qore_check_call_reference_type_args(resolved, uf->getName(), xsink)) {
                return -1;
            }
            explicit_inst = std::make_shared<QoreTypeParamInstantiation>(std::move(resolved));
        } else if (qore_check_call_reference_type_args(*explicit_inst, uf->getName(), xsink)) {
            // compiled code has read the types for the running instantiation, and one of them can have been refused
            return -1;
        }
    }
    return 0;
}

QoreValue LocalFunctionCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return uf->evalFunction(0, args, nullptr, rc, xsink, explicit_inst.get());
}

QoreValue LocalFunctionCallReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // as dispatchValue(): the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return uf->evalFunctionTmpArgs(nullptr, args, nullptr, rc, xsink, explicit_inst.get());
}

QoreValue LocalFunctionCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return uf->evalFunctionNamed(args, nullptr, rc, xsink, explicit_inst.get(), 0, arg_names, policy);
}

QoreValue LocalFunctionCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // Compatibility semantics do not change the permissions of the reference's creator.
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    return uf->evalFunction(0, args, nullptr, rc, xsink, explicit_inst.get(), false, policy);
}

bool LocalFunctionCallReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const LocalFunctionCallReferenceNode* vc = dynamic_cast<const LocalFunctionCallReferenceNode*>(v);
    //printd(5, "LocalFunctionCallReferenceNode::is_equal_hard() %p == %p (%p %s)\n", uf, vc ? vc->uf : 0, v,
    //  v ? v->getTypeName() : "n/a");
    return vc && uf == vc->uf;
}

bool FunctionCallReferenceNode::derefImpl(ExceptionSink* xsink) {
    //printd(5, "FunctionCallReferenceNode::deref() this: %p pgm: %p refs: %d -> %d\n", this, pgm, reference_count(),
    //  reference_count() - 1);
    // the function can outlive the Program that defined it (see the constructor)
    const_cast<QoreFunction*>(uf)->deref();
    pgm->depDeref();
    carried_lent.clear();
    return ResolvedCallReferenceNode::derefImpl(xsink);
}

QORE_INTERN_ALWAYS_INLINE QoreValue FunctionCallReferenceNode::dispatchValueImpl(const QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode(), pgm);
        return uf->evalFunction(0, args, pgm, rc, xsink, explicit_inst.get());
    });
}

QORE_INTERN_ALWAYS_INLINE QoreValue FunctionCallReferenceNode::execValueTmpArgsImpl(QoreListNode* args, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink] (QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // as dispatchValue(): the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode(), pgm);
        return uf->evalFunctionTmpArgs(nullptr, args, pgm, rc, xsink, explicit_inst.get());
    });
}

QORE_INTERN_ALWAYS_INLINE QoreValue FunctionCallReferenceNode::dispatchNamedImpl(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink,
            [this, xsink, &arg_names, policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // the call runs with the permissions of the context that created the reference
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode(), pgm);
        return uf->evalFunctionNamed(args, pgm, rc, xsink, explicit_inst.get(), 0, arg_names, policy);
    });
}

QORE_INTERN_ALWAYS_INLINE QoreValue FunctionCallReferenceNode::dispatchLexicalValueImpl(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    if (check_background_creator(this, xsink)) {
        return QoreValue();
    }
    QoreSandboxProvenanceHelper provenance(this);
    return qore_call_for_creator(this, args, xsink, [this, xsink, &policy] (const QoreListNode* args) -> QoreValue {
        RuntimeConfig& rc = rc_get_current_ref();
        // Compatibility semantics do not change the permissions of the reference's creator.
        QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode(), pgm);
        return uf->evalFunction(0, args, pgm, rc, xsink, explicit_inst.get(), false, policy);
    });
}

DeferredFunctionCallReferenceNode::DeferredFunctionCallReferenceNode(const QoreProgramLocation* loc,
        const char* n_function_name)
        : ResolvedCallReferenceNodeIntern(loc, true), function_name(n_function_name ? n_function_name : "") {
}

bool DeferredFunctionCallReferenceNode::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const DeferredFunctionCallReferenceNode* d = qore_exact_node_cast<DeferredFunctionCallReferenceNode>(v);
    return d && function_name == d->function_name;
}

FunctionCallReferenceNode* DeferredFunctionCallReferenceNode::resolve(RuntimeConfig& rc, ExceptionSink* xsink) const {
    if (function_name.empty()) {
        xsink->raiseException("CALL-REFERENCE-ERROR", "cannot resolve function call reference '%s()'",
            function_name.c_str());
        return nullptr;
    }

    QoreProgram* pgm = rc.getProgram() ? rc.getProgram() : getProgram();
    if (!pgm) {
        xsink->raiseException("CALL-REFERENCE-ERROR",
            "cannot resolve function call reference '%s()': no program context", function_name.c_str());
        return nullptr;
    }

    qore_program_private* pp = qore_program_private::get(*pgm);
    const FunctionEntry* fe = qore_root_ns_private::runtimeFindFunctionEntry(*pp->RootNS, function_name.c_str());
    QoreFunction* func = fe ? fe->getFunction(true) : nullptr;
    if (!func) {
        xsink->raiseException("CALL-REFERENCE-ERROR", "cannot resolve function call reference '%s()'",
            function_name.c_str());
        return nullptr;
    }

    QoreProgram* call_pgm = rc.getProgram() ? rc.getProgram() : pgm;
    return new FunctionCallReferenceNode(loc, func, call_pgm);
}

QoreValue DeferredFunctionCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue DeferredFunctionCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref,
        ExceptionSink* xsink) const {
    assert(needs_deref);
    return resolve(rc, xsink);
}

QoreValue DeferredFunctionCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    FunctionCallReferenceNode* ref = resolve(rc, xsink);
    if (!ref) {
        return QoreValue();
    }
    QoreValue rv = ref->invoke(args, xsink);
    ref->deref(xsink);
    return rv;
}

QoreValue DeferredFunctionCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // the call runs with the permissions of the context that created the reference
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    FunctionCallReferenceNode* ref = resolve(rc, xsink);
    if (!ref) {
        return QoreValue();
    }
    QoreValue rv = ref->dispatchNamed(args, arg_names, policy, xsink);
    ref->deref(xsink);
    return rv;
}

QoreValue DeferredFunctionCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    QoreSandboxProvenanceHelper provenance(this);
    RuntimeConfig& rc = rc_get_current_ref();
    // Compatibility semantics do not change the permissions of the reference's creator.
    QoreCallReferenceCallHelper call_ref_call(rc, args, getCreatorParseOptions(), creatorIsLibraryCode());
    FunctionCallReferenceNode* ref = resolve(rc, xsink);
    if (!ref) {
        return QoreValue();
    }
    QoreValue rv = qore_resolved_call_reference_node_ops(ref).invokeLexical(args, xsink, policy);
    ref->deref(xsink);
    return rv;
}

ResolvedCallReferenceNode::ResolvedCallReferenceNode() : AbstractCallReferenceNode(false, NT_FUNCREF) {
    qore_capture_call_reference_provenance(this);
}

ResolvedCallReferenceNode::ResolvedCallReferenceNode(bool n_needs_eval, qore_type_t n_type)
        : AbstractCallReferenceNode(n_needs_eval, n_type) {
    if (!n_needs_eval) {
        qore_capture_call_reference_provenance(this);
    }
}

ResolvedCallReferenceNode::~ResolvedCallReferenceNode() {
    qore_release_call_reference_provenance(this);
}

QoreValue ResolvedCallReferenceNode::invoke(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    return dispatchValue(args, xsink);
}

QoreValue qore_resolved_call_reference_node_ops::invokeLexicalImpl(ResolvedCallReferenceNode* b, const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy) {
    QoreSandboxProvenanceHelper provenance(b);
    return b->dispatchLexicalValue(args, xsink, policy);
}

namespace {
//! Only external/native callbacks use this scope; Qore entries clear policy in their existing CEH flags store.
/** It also hides the location of the call expression that calls the callback: a callback implemented by a module
    creates no frame of a Qore call that takes it, so the first call of the native code, such as the construction of an
    object, would take it and count as a call that the code calling the callback wrote (see
    QoreCallerCode::setWritten()).
*/
class NativeCallbackPolicyScope {
public:
    explicit NativeCallbackPolicyScope(LexicalSemanticPolicy policy)
            : hide_call_site(true), rc(rc_get_tls_ref()), saved(QoreRuntimeFlags::get(rc)) {
        QoreRuntimeFlags::set(rc, (saved & ~LexicalSemanticPolicy::NativeMask) | policy.nativeFlags());
    }

    ~NativeCallbackPolicyScope() {
        QoreRuntimeFlags::set(rc, saved);
    }

private:
    QoreHideCallSiteHelper hide_call_site;
    RuntimeConfig& rc;
    q_rt_flags_t saved;
};
}

QoreValue ResolvedCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    // native code can read its arguments after it gave them to a call
    QoreCallArgsOffer::withdraw(args);
    NativeCallbackPolicyScope policy({});
    return execValue(args, xsink);
}

QoreValue ResolvedCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
        const LexicalSemanticPolicy& policy) const {
    // native code takes its arguments as they are: the conversion step of a call of a sandbox capability has nothing
    // to convert (qore#9731)
    if (policy.convertsArgsOnly()) {
        qore_note_untyped_call_arguments();
        return QoreValue();
    }
    // native code can read its arguments after it gave them to a call
    QoreCallArgsOffer::withdraw(args);
    NativeCallbackPolicyScope invocation(policy);
    return execValue(args, xsink);
}

void qore_note_untyped_call_arguments() {
    QoreCallArgumentRecord::noteUntyped();
}

QoreValue ResolvedCallReferenceNodeIntern::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    xsink->raiseException("NAMED-CALL-NOT-SUPPORTED", "a call through a %s cannot take named arguments; use "
        "positional arguments", getTypeName());
    return QoreValue();
}

//! calls a call reference or closure with positional arguments, also for a step of a capability's call (qore#9731)
static QoreValue qore_invoke_call_step(const ResolvedCallReferenceNode* call, const QoreListNode* args,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) {
    if (policy.hasCallStep()) {
        return qore_resolved_call_reference_node_ops(call).invokeLexical(args, xsink, policy);
    }
    return call->invoke(args, xsink);
}

//! returns true if a call that enters the Program can run its thread initialization code (qore#9731)
static bool qore_call_needs_thread_init(QoreProgram* pgm) {
    return pgm && pgm != getProgram() && qore_program_private::get(*pgm)->hasThreadInit();
}

namespace {
//! The Programs that a call of a call reference or closure enters (qore#9731)
/** Thread initialization code runs once in each thread, when the thread first enters the Program.  For a call of a
    sandbox capability it runs with the elevation; the arguments are converted before, without it, so the Programs are
    entered with the elevation first if they have such code.
*/
class CallProgramsThreadInit {
public:
    //! finds the Programs; check the exception sink afterwards
    CallProgramsThreadInit(const ResolvedCallReferenceNode* call, ExceptionSink* xsink)
            : xsink(xsink), holder(xsink), pgm(call->getProgram()) {
        // user code runs in the Program that defines it, which can be another one
        if (const QoreFunction* func = call->getFunction()) {
            if (const QoreClass* cls = func->getClass()) {
                holder.set(qore_class_private::get(*cls));
                code_pgm = holder.get();
            } else {
                code_pgm = qore_get_function_pgm_context(func, nullptr, holder, nullptr);
            }
        }
        // the Program that created the reference, if it takes part in the call (qore#9709)
        QoreProgram* cpgm = qore_call_reference_creator_program(call);
        if (cpgm != pgm && qore_creator_pgm_needs_entry(qore_get_thread_data(), cpgm)) {
            creator_pgm = cpgm;
        }
    }

    bool needed() const {
        return qore_call_needs_thread_init(pgm) || qore_call_needs_thread_init(code_pgm)
            || qore_call_needs_thread_init(creator_pgm);
    }

    //! enters and leaves the Programs; an exception is left in the sink
    void run() const {
        ProgramThreadCountContextHelper creator_context(xsink, creator_pgm, true);
        if (*xsink) {
            return;
        }
        ProgramThreadCountContextHelper call_context(xsink, pgm, true);
        if (*xsink) {
            return;
        }
        ProgramThreadCountContextHelper code_context(xsink, code_pgm, true);
    }

private:
    ExceptionSink* xsink;
    // declared before the Programs: keeps the one that defines the code
    QoreSourceProgramHolder holder;
    QoreProgram* pgm;
    QoreProgram* code_pgm = nullptr;
    QoreProgram* creator_pgm = nullptr;
};
}

QoreValue qore_call_with_system_policy(const ResolvedCallReferenceNode* call, const QoreListNode* args,
        ExceptionSink* xsink) {
    auto elevate = [xsink] (auto f) -> QoreValue {
        QoreSandboxPolicyBarrierHelper barrier;
        if (!barrier) {
            xsink->raiseException("SANDBOX-BARRIER-ERROR",
                "cannot establish a sandbox policy barrier: no thread data");
            return QoreValue();
        }
        return f();
    };
    if (!QoreCallArgumentRecord::needed(args)) {
        return elevate([&] () {
            return call->invoke(args, xsink);
        });
    }
    // thread initialization code of the code's Program runs with the policies masked, as without arguments to convert
    {
        CallProgramsThreadInit programs(call, xsink);
        if (!*xsink && programs.needed()) {
            elevate([&] () {
                programs.run();
                return QoreValue();
            });
        }
        if (*xsink) {
            return QoreValue();
        }
    }
    // the arguments are converted before the policies are masked: see QoreCallArgumentRecord; both steps read them, so
    // the first one must not take them over (see QoreCallArgsOffer)
    assert(!args || !qore_list_private::get(*args)->args_offered);
    LexicalSemanticPolicy policy;
    QoreCallArgumentRecord record(xsink);
    {
        ValueHolder rv(qore_invoke_call_step(call, args, policy.withCallStep(LexicalSemanticPolicy::CS_CONVERT_ARGS),
            xsink), xsink);
        assert(rv->isNothing());
    }
    if (*xsink || record.getCallPolicy(policy, xsink)) {
        return QoreValue();
    }
    return elevate([&] () {
        return qore_invoke_call_step(call, args, policy, xsink);
    });
}

namespace {
//! A fixed callback, bound at registration time; native subclasses still implement execValue().

class SandboxBoundCallReference final : public ResolvedCallReferenceNode {
public:
    //! calls the callback with named arguments as dispatchValue() calls it with positional arguments
    QoreValue dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names, LexicalSemanticPolicy policy,
            ExceptionSink* xsink) const {
        QoreSandboxProvenanceHelper provenance(this);
        if (check_stack(xsink)) {
            return QoreValue();
        }
        auto invoke = [this, &arg_names, xsink] (const QoreListNode* call_args, LexicalSemanticPolicy call_policy) {
            return qore_call_ref_invoke_named(callback, call_args, arg_names, call_policy, xsink);
        };
        return trusted ? callTrusted(args, policy, xsink, invoke) : invoke(args, policy);
    }

    QoreValue execValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        return dispatchValue(args, xsink);
    }

    //! a binding: \a trusted for a capability (SandboxManager::createSystemPolicyCall()), \a build for a trusted
    //! build capability as well (SandboxManager::createTrustedBuildCall())
    /** a trusted build with \a caller_policy keeps the file-system and network policy of its caller, and the policy that
        the call in which it is created keeps (qore#9806)
    */
    SandboxBoundCallReference(const ResolvedCallReferenceNode* callback, bool trusted, bool build = false,
            int64 relief_classes = 0, bool caller_policy = false)
            : callback(const_cast<ResolvedCallReferenceNode*>(callback)), trusted(trusted), build(build),
                caller_policy(caller_policy), relief_classes(relief_classes),
                trusted_program(trusted ? ::getProgram() : nullptr),
                kept_policy(caller_policy ? qore_get_kept_build_policy_ref() : nullptr) {
        assert(!build || trusted);
        assert(!relief_classes || (trusted && !build));
        assert(!caller_policy || build);
        callback->ref();
        if (trusted_program) {
            trusted_program->depRef();
        }
    }

    QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        QoreSandboxProvenanceHelper provenance(this);
        if (check_stack(xsink)) {
            return QoreValue();
        }
        if (trusted) {
            return callTrusted(args, {}, xsink, [this, xsink] (const QoreListNode* call_args,
                    LexicalSemanticPolicy call_policy) {
                return qore_invoke_call_step(callback, call_args, call_policy, xsink);
            });
        }
        return callback->invoke(args, xsink);
    }

    QoreValue dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink,
            const LexicalSemanticPolicy& policy) const override {
        QoreSandboxProvenanceHelper provenance(this);
        if (check_stack(xsink)) {
            return QoreValue();
        }
        auto invoke = [this, xsink] (const QoreListNode* call_args, LexicalSemanticPolicy call_policy) {
            return qore_resolved_call_reference_node_ops(callback).invokeLexical(call_args, xsink, call_policy);
        };
        return trusted ? callTrusted(args, policy, xsink, invoke) : invoke(args, policy);
    }

    QoreFunction* getFunction() const override { return callback->getFunction(); }
    QoreProgram* getProgram() const override { return callback->getProgram(); }
    const ResolvedCallReferenceNode* getCallback() const { return callback; }
    const QoreProgram* getEnteredProgram() const { return trusted_program; }
    const ResolvedCallReferenceNode* getSandboxBoundCallback() const override { return callback; }
    bool isTrusted() const { return trusted; }
    bool isBuild() const { return build; }
    int64 getReliefClasses() const { return relief_classes; }

    //! true unless \a v is plain data: a value of a type that cannot run code (nothing, null, a boolean, integer,
    //! float, number, string, date or binary), or a list or hash that holds only such values; every other type (a call
    //! reference, a closure, an object, a reference, and any type that this function does not know) is code to the
    //! declared relief and is refused (fail closed, also past a bounded depth)
    static bool reliefHoldsCode(const QoreValue& v, unsigned depth = 0) {
        if (depth > 32) {
            return true;
        }
        switch (v.getType()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_STRING:
            case NT_DATE:
            case NT_BINARY:
                return false;
            case NT_LIST: {
                ConstListIterator li(v.get<const QoreListNode>());
                while (li.next()) {
                    if (reliefHoldsCode(li.getValue(), depth + 1)) {
                        return true;
                    }
                }
                return false;
            }
            case NT_HASH: {
                ConstHashIterator hi(v.get<const QoreHashNode>());
                while (hi.next()) {
                    if (reliefHoldsCode(hi.get(), depth + 1)) {
                        return true;
                    }
                }
                return false;
            }
            default:
                return true;
        }
    }

    //! raises an exception and returns true if the arguments of a call of a capability with a declared relief hold
    //! code (qore#8624): the relief covers the capability's own code, and code that the caller passes in, even one that
    //! the capability's Program made, would run with it
    bool refuseReliefCode(const QoreListNode* args, ExceptionSink* xsink) const {
        if (!relief_classes || !args) {
            return false;
        }
        ConstListIterator li(args);
        while (li.next()) {
            if (reliefHoldsCode(li.getValue())) {
                xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system-policy capability with a declared relief "
                    "takes plain data arguments only (no callable, object or reference)");
                return true;
            }
        }
        return false;
    }

protected:
    bool derefImpl(ExceptionSink* xsink) override {
        QoreSandboxProvenanceHelper provenance(this);
        callback->deref(xsink);
        if (trusted_program) {
            trusted_program->depDeref();
        }
        if (kept_policy) {
            kept_policy->deref(nullptr);
        }
        return ResolvedCallReferenceNode::derefImpl(xsink);
    }

private:
    ResolvedCallReferenceNode* const callback;
    const bool trusted;
    //! a trusted build: the callback runs under a construction barrier (see SandboxManager::createTrustedBuildCall())
    const bool build;
    //! a trusted build under which the file-system and network policy of the caller still applies (qore#9806)
    const bool caller_policy;
    //! the restriction classes that the capability relieves its own Program's code of (qore#8624)
    const int64 relief_classes;
    QoreProgram* const trusted_program;
    //! the policy that applies in the build besides the one of its caller, referenced, or nullptr
    QoreSandboxManager* const kept_policy;

    //! calls the callback of a capability
    /** The arguments are expressions of the caller: they are evaluated in the caller's context, before the Program
        that registered the capability is entered, as the arguments of any call into another Program are; evaluated
        there, the caller's local variables are not found.  Their conversion to the types of the parameters, which can
        run code, is the caller's too (qore#9731): it is made in a call of its own, before the elevation (see
        QoreCallArgumentRecord).

        @param policy the semantic policy of the call; with a call step if a capability or a call with a policy barrier
        calls this one, which then belongs to that call: it has the record
        @param invoke calls the callback with the arguments and the semantic policy given
    */
    template <typename F>
    QoreValue callTrusted(const QoreListNode* args, LexicalSemanticPolicy policy, ExceptionSink* xsink,
            F invoke) const {
        QoreListNodeEvalOptionalRefHolder arg_values(args, xsink);
        if (*xsink) {
            return QoreValue();
        }
        // the callback of a declared relief gets the values that are checked here: no other thread can change them
        // through a weak reference after the check (qore#9670)
        QoreBuiltinArgs checked_args(relief_classes ? *arg_values : nullptr, xsink);
        if (*xsink) {
            return QoreValue();
        }
        const QoreListNode* evaluated = relief_classes ? *checked_args : *arg_values;
        if (refuseReliefCode(evaluated, xsink)) {
            return QoreValue();
        }
        if (policy.convertsArgsOnly()) {
            convertArguments(evaluated, policy, xsink, invoke);
            return QoreValue();
        }
        if (policy.hasCallStep() || !QoreCallArgumentRecord::needed(evaluated)) {
            return callElevated(xsink, [&] () {
                return invoke(evaluated, policy);
            });
        }
        // outside of the elevation, so that what is left of the arguments is released in the caller's context
        QoreCallArgumentRecord record(xsink);
        convertArguments(evaluated, policy.withCallStep(LexicalSemanticPolicy::CS_CONVERT_ARGS), xsink, invoke);
        if (*xsink || record.getCallPolicy(policy, xsink)) {
            return QoreValue();
        }
        return callElevated(xsink, [&] () {
            return invoke(evaluated, policy);
        });
    }

    //! makes the call that converts the arguments, with no elevation
    /** The Program that created the capability is entered as for the call that runs the callback, so that the variant
        is selected as for that call.  Its thread initialization code, which runs once in each thread, and that of the
        callback's Program run with the elevation, as they do without arguments to convert
    */
    template <typename F>
    void convertArguments(const QoreListNode* args, LexicalSemanticPolicy policy, ExceptionSink* xsink,
            F& invoke) const {
        assert(policy.convertsArgsOnly());
        {
            CallProgramsThreadInit programs(callback, xsink);
            if (!*xsink && (qore_call_needs_thread_init(trusted_program) || programs.needed())) {
                callElevated(xsink, [&programs] () {
                    programs.run();
                    return QoreValue();
                });
            }
            if (*xsink) {
                return;
            }
        }
        // the caller's policy applies during the conversion of the arguments, which can run code: the conversion is
        // the caller's (qore#9731), and a build that keeps the caller's policy finds that policy here where it would
        // otherwise find none (qore#9806); no barrier and no charge, as the conversion is not elevated
        std::optional<QoreBuildPolicyHelper> build_policy;
        if (caller_policy) {
            build_policy.emplace(kept_policy);
            if (build_policy->establish()) {
                xsink->outOfMemory();
                return;
            }
        }
        ProgramThreadCountContextHelper registration_context(xsink, trusted_program, true);
        if (*xsink) {
            return;
        }
        ValueHolder rv(invoke(args, policy), xsink);
        assert(rv->isNothing());
    }

    //! calls \a f in the Program that created the capability with the elevation of the capability
    template <typename F>
    QoreValue callElevated(ExceptionSink* xsink, F f) const {
        // a trusted build's barrier hides the caller; it never hides the current Program, which is the Program
        // that created the capability once it has been entered, so that Program's sandbox governs the build
        std::optional<QoreModuleInitSandboxBarrierHelper> build_barrier;
        std::optional<QoreTrustedBuildChargeHelper> build_charge;
        std::optional<QoreBuildPolicyHelper> build_policy;
        if (enterBuild(build_barrier, build_charge, build_policy, xsink)) {
            return QoreValue();
        }
        ProgramThreadCountContextHelper registration_context(xsink, trusted_program, true);
        if (*xsink) {
            return QoreValue();
        }
        // a trusted build runs for trusted_program under its construction barrier, not under an outer caller's
        // module override or application; caller code called back by the build restores its own restrictions on entry
        std::optional<QoreTrustedBuildParseOptionsHelper> build_po;
        if (build && trusted_program) {
            build_po.emplace(*trusted_program);
        }
        // the restriction classes that the capability declared for its own Program's code (qore#8624): recorded
        // after that Program is entered, so only code that runs directly in it is relieved
        QoreCapabilityReliefHelper relief_frame(trusted_program, relief_classes, xsink);
        if (*xsink) {
            return QoreValue();
        }
        // the caller's policy is masked for a system-policy callback; a trusted build's barrier hides it already
        std::optional<QoreSandboxTrustedPolicyHelper> privilege;
        if (!build) {
            privilege.emplace();
        }
        return f();
    }

    //! Establishes the construction barrier of a trusted build, if this is one
    /** Under it nothing of the caller below it is seen: what the callback creates or commits keeps no sandbox of the
        caller (see qore_program_private::creator_sandbox_manager), and the threads that it starts inherit none; the
        provenance of the objects and callbacks of the caller that it uses still applies to them

        @return 0 for OK, -1 if the barrier could not be recorded (an out-of-memory exception is raised)
    */
    int enterBuild(std::optional<QoreModuleInitSandboxBarrierHelper>& barrier,
            std::optional<QoreTrustedBuildChargeHelper>& charge, std::optional<QoreBuildPolicyHelper>& policy,
            ExceptionSink* xsink) const {
        if (!build) {
            return 0;
        }
        // the policy that the caller's own checks use here, resolved before the barrier hides the caller: none in a
        // system-policy call, which masks it (qore#9806)
        if (caller_policy) {
            policy.emplace(kept_policy);
        }
        // the sandboxes that govern the caller, resolved before the barrier hides them: the code that they govern is
        // the caller's code in the build (QoreSandboxBudgetStack::suspendCharge())
        QoreSandboxManager* callers = qore_find_thread_sandbox_manager_ref();
        barrier.emplace(QoreTrustedBuildTag{trusted_program});
        if (!barrier->recorded()) {
            if (callers) {
                callers->deref(nullptr);
            }
            xsink->outOfMemory();
            return -1;
        }
        // the memory that the build's own code allocates is shared state, charged to no caller but to the sandbox of
        // the Program that created the capability, if it has a memory limit; the caller's code that it calls stays
        // charged to the caller (QoreSandboxBudgetStack::suspendCharge()); the floor is set before the creator is
        // entered, so that the creator's budgets are above it
        charge.emplace(trusted_program, callers);
        if (!charge->established() || (policy && policy->establish())) {
            xsink->outOfMemory();
            return -1;
        }
        return 0;
    }
};
}

const ResolvedCallReferenceNode* qore_get_sandbox_bound_callback(const AbstractQoreNode* callback) {
    if (!callback || callback->getType() != NT_FUNCREF) {
        return nullptr;
    }
    return static_cast<const AbstractCallReferenceNode*>(callback)->getSandboxBoundCallback();
}

const ResolvedCallReferenceNode* qore_get_unprivileged_bound_callback(const AbstractQoreNode* callback) {
    if (!callback || callback->getType() != NT_FUNCREF) {
        return nullptr;
    }
    const SandboxBoundCallReference* bound = dynamic_cast<const SandboxBoundCallReference*>(callback);
    // a binding of a capability (SandboxManager::createSystemPolicyCall(), a trusted build) runs its callback with the
    // privilege of the Program that registered it: it is not the callback
    if (!bound || bound->isTrusted()) {
        return nullptr;
    }
    return bound->getCallback();
}

//! returns true if the call reference carries the host attestation's tag (qore#8257)
/** Also a reference or closure flagged with an unclean origin before a host attestation exists: a binding of it, which
    has no flag of its own, keeps the tag
*/
static bool qore_call_reference_attest_tagged(const ResolvedCallReferenceNode* ref) {
    if (qore_call_reference_attest_unclean_origin(ref)) {
        return true;
    }
    QoreSandboxContext* context = qore_get_call_reference_provenance(ref);
    if (!context) {
        return false;
    }
    const bool rv = context->attest_untrusted.load(std::memory_order_relaxed);
    context->deref();
    return rv;
}

static ResolvedCallReferenceNode* qore_bind_sandbox_call_intern(const ResolvedCallReferenceNode* callback,
        bool trusted, ExceptionSink* xsink, bool& attest, int64 relief_classes);
//! Returns true if the call reference is a capability of SandboxManager::createExceptionOriginCall()
static bool qore_is_exception_origin_call(const ResolvedCallReferenceNode* callback);

ResolvedCallReferenceNode* qore_bind_sandbox_call(const ResolvedCallReferenceNode* callback, bool trusted,
        ExceptionSink* xsink, int64 relief_classes) {
    // the host attestation's tag of the callback or of a binding that is unwrapped stays with the result
    // (qore#8257): a binding never launders a callback that untrusted code supplied or that the host marked
    bool attest = false;
    ReferenceHolder<ResolvedCallReferenceNode> rv(qore_bind_sandbox_call_intern(callback, trusted, xsink, attest, relief_classes),
        xsink);
    if (!rv || !attest || qore_call_reference_attest_tagged(*rv)) {
        return rv.release();
    }
    try {
        // a binding that already existed (a capability registered again) is not changed: it is wrapped
        if (!rv->is_unique()) {
            rv = new SandboxBoundCallReference(*rv, false);
        }
        qore_tag_call_reference_attest_untrusted(*rv);
    } catch (std::bad_alloc&) {
        // no binding without the tag (fails closed)
        xsink->outOfMemory();
        return nullptr;
    }
    return rv.release();
}

ResolvedCallReferenceNode* qore_make_attest_untrusted_call(const ResolvedCallReferenceNode* callback,
        ExceptionSink* xsink) {
    try {
        ReferenceHolder<ResolvedCallReferenceNode> rv(new SandboxBoundCallReference(callback, false), xsink);
        qore_tag_call_reference_attest_untrusted(*rv);
        return rv.release();
    } catch (std::bad_alloc&) {
        // no call reference without the tag (fails closed)
        xsink->outOfMemory();
        return nullptr;
    }
}

bool qore_call_reference_is_attest_untrusted(const ResolvedCallReferenceNode* ref) {
    return qore_call_reference_attest_tagged(ref);
}

static ResolvedCallReferenceNode* qore_bind_sandbox_call_intern(const ResolvedCallReferenceNode* callback,
        bool trusted, ExceptionSink* xsink, bool& attest, int64 relief_classes) {
    attest = qore_call_reference_attest_tagged(callback);
    if (relief_classes) {
        assert(trusted);
        // the declared relief applies to the code of the Program that creates the capability, running directly in it:
        // the callback must be a plain callback of that Program (not a bound callback, a capability, or the code of
        // another Program), and the Program itself must be allowed every class that it declares (qore#8624)
        QoreProgram* pgm = ::getProgram();
        if (!pgm || callback->getProgram() != pgm || qore_get_sandbox_bound_callback(callback)) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system-policy callback with a declared relief must be "
                "a plain callback of the code that creates the capability, not a bound callback, a capability or the "
                "code of another Program");
            return nullptr;
        }
        if (qore_program_private::getParseOptions(*pgm).getLo() & relief_classes) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the Program that creates the capability is itself "
                "restricted from a domain that the capability declares");
            return nullptr;
        }
    }
    if (trusted) {
        // a capability is registered by trusted code only: restricted code, whatever policy barrier is active, fails
        // closed; code that a trusted (governed) sandbox governs is trusted (qore#7737)
        if (qore_caller_is_restricted()) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system-policy callback must be registered "
                "outside restricted sandbox execution and must not have restricted sandbox provenance");
            return nullptr;
        }
        // Do not accumulate forwarding chains when an already bound callback is registered again.
        // Every binding's provenance must be checked before unwrapping it.
        while (true) {
            auto* creation = qore_get_call_reference_provenance(callback);
            if (creation) {
                const bool restricted = qore_sandbox_context_is_restricted(creation);
                creation->deref();
                if (restricted) {
                    xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system-policy callback must not have "
                        "restricted sandbox provenance");
                    return nullptr;
                }
            }
            const auto* bound = dynamic_cast<const SandboxBoundCallReference*>(callback);
            if (!bound) {
                break;
            }
            attest = attest || qore_call_reference_attest_tagged(bound->getCallback());
            if (bound->isBuild()) {
                xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a trusted build capability cannot be registered as "
                    "a system-policy callback");
                return nullptr;
            }
            if (bound->isTrusted()) {
                return bound->refRefSelf();
            }
            callback = bound->getCallback();
        }
        if (qore_is_exception_origin_call(callback)) {
            // it answers only to the code that handles the exception, which a capability would call it for
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "an exception origin capability cannot be registered as "
                "a system-policy callback");
            return nullptr;
        }
    } else if (const auto* bound = dynamic_cast<const SandboxBoundCallReference*>(callback)) {
        if (!bound->isTrusted()) {
            // Bind repeatedly without building a recursive forwarding chain; retain all prior provenance.
            QoreSandboxProvenanceHelper previous(callback);
            return new SandboxBoundCallReference(bound->getCallback(), false);
        }
    }
    return new SandboxBoundCallReference(callback, trusted, false, relief_classes);
}

namespace {
//! A capability that starts a fixed callback in a new thread that no sandbox governs
/** See SandboxManager::createSystemThreadCall(); the callback and its Program are fixed when the capability is
    created, and a call of the capability takes no arguments
*/
class SystemThreadCallReference final : public ResolvedCallReferenceNode {
public:
    QoreValue execValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        return dispatchValue(args, xsink);
    }

    SystemThreadCallReference(const ResolvedCallReferenceNode* callback, QoreProgram* pgm)
            : callback(callback->refRefSelf()), pgm(pgm) {
        pgm->depRef();
    }

    QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        // the capability starts only the fixed callback: nothing of the caller reaches the thread
        if (args && !args->empty()) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system thread capability takes no arguments");
            return QoreValue();
        }
        int tid = qore_start_system_thread(callback, pgm, xsink);
        return tid < 0 ? QoreValue() : QoreValue(static_cast<int64>(tid));
    }

    QoreFunction* getFunction() const override { return callback->getFunction(); }
    QoreProgram* getProgram() const override { return callback->getProgram(); }
    //! the callback that the capability starts (qore#9492), also for the registration walks
    //! (qore_get_call_reference_held_callback(), qore#8245)
    const ResolvedCallReferenceNode* getCallback() const {
        return callback;
    }
    const QoreProgram* getEnteredProgram() const { return pgm; }

protected:
    bool derefImpl(ExceptionSink* xsink) override {
        callback->deref(xsink);
        pgm->depDeref();
        return ResolvedCallReferenceNode::derefImpl(xsink);
    }

private:
    ResolvedCallReferenceNode* const callback;
    //! the Program that created the capability, in which the thread runs; with a dependency reference
    QoreProgram* const pgm;
};
}

static const ResolvedCallReferenceNode* qore_system_thread_call_callback(const ResolvedCallReferenceNode* rcr) {
    const SystemThreadCallReference* r = dynamic_cast<const SystemThreadCallReference*>(rcr);
    return r ? r->getCallback() : nullptr;
}

namespace {
//! A capability that calls a fixed callback with the exception being handled and its places in trusted code
/** See SandboxManager::createExceptionOriginCall(); the callback and the Program whose code can call the capability are
    fixed when it is created
*/
class ExceptionOriginCallReference final : public ResolvedCallReferenceNode {
public:
    ExceptionOriginCallReference(const ResolvedCallReferenceNode* callback, QoreProgram* pgm)
            : callback(callback->refRefSelf()), pgm(pgm) {
        pgm->depRef();
    }

    QoreValue execValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        return dispatchValue(args, xsink);
    }

    QoreValue dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const override {
        if (args && !args->empty()) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "an exception origin capability takes no arguments");
            return QoreValue();
        }
        // only code of the Program that created the capability, whoever else holds it: not restricted code, not a
        // callback or a module that runs for it, and not a call by name or by reflection that it makes
        if (::getProgram() != pgm || qore_calling_code_is_restricted()) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "an exception origin capability can only be called by "
                "the code of the Program that created it");
            return QoreValue();
        }
        ExceptionSink* owner;
        const QoreException* ex = catch_get_current_exception(owner);
        if (!ex) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "an exception origin capability was called with no "
                "exception being handled on the current thread");
            return QoreValue();
        }
        if (ex->handler_pgm != pgm) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "an exception origin capability was called for an "
                "exception that the code of another Program handles");
            return QoreValue();
        }
        // released after the arguments, when the callback has returned
        QoreOriginHeldValues held;
        ReferenceHolder<QoreListNode> call_args(xsink);
        try {
            call_args = new QoreListNode(autoTypeInfo);
            call_args->push(ex->makeExceptionObjectForOrigin(held), xsink);
        } catch (std::bad_alloc&) {
            xsink->outOfMemory();
            return QoreValue();
        }
        return *xsink ? QoreValue() : callback->execValue(*call_args, xsink);
    }

    QoreFunction* getFunction() const override { return callback->getFunction(); }
    QoreProgram* getProgram() const override { return callback->getProgram(); }
    //! the fixed callback, for the registration walks (qore_get_call_reference_held_callback(), qore#8245)
    const ResolvedCallReferenceNode* getCallback() const {
        return callback;
    }

protected:
    bool derefImpl(ExceptionSink* xsink) override {
        callback->deref(xsink);
        pgm->depDeref();
        return ResolvedCallReferenceNode::derefImpl(xsink);
    }

private:
    ResolvedCallReferenceNode* const callback;
    //! the Program that created the capability, whose code can call it; with a dependency reference
    QoreProgram* const pgm;
};
}

static bool qore_is_exception_origin_call(const ResolvedCallReferenceNode* callback) {
    return dynamic_cast<const ExceptionOriginCallReference*>(callback);
}

//! Checks the creation of a capability that restricted code must not make, and its callback
/** @param callback the callback
    @param what the kind of capability, with its article, for the messages
    @param xsink the reason of a refusal is raised here

    @return 0 for OK, -1 if an exception was raised
*/
static int qore_check_capability_creation(const ResolvedCallReferenceNode* callback, const char* what,
        ExceptionSink* xsink) {
    // restricted code, whatever policy barrier is active, and sandboxed code that no manager governs (a Program
    // sandboxed by its flag); code that a trusted (governed) sandbox governs is trusted (qore#7737)
    if (qore_caller_is_restricted()) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "%s capability cannot be created by code that a "
            "restricting sandbox governs or that is restricted", what);
        return -1;
    }
    if (QoreSandboxContext* creation = qore_get_call_reference_provenance(callback)) {
        const bool restricted = qore_sandbox_context_is_restricted(creation);
        creation->deref();
        if (restricted) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the callback of %s capability must not have "
                "restricted sandbox provenance", what);
            return -1;
        }
    }
    if (qore_get_sandbox_bound_callback(callback) || dynamic_cast<const SystemThreadCallReference*>(callback)
            || qore_is_exception_origin_call(callback)) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the callback of %s capability must be a plain "
            "callback, not a bound callback or a capability", what);
        return -1;
    }
    // the code of the callback must not be restricted code either (a function of a Program that restricted code
    // created, imported into a trusted Program)
    QoreParseOptions code_po;
    bool code_restricted;
    int rc = qore_call_reference_code_parse_options(callback, code_po, xsink, &code_restricted);
    if (*xsink) {
        return -1;
    }
    if (rc < 0) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the Program of the callback of %s capability has "
            "been deleted", what);
        return -1;
    }
    // also builtin code: a call of it enters the Program that created the reference if this is sandboxed (qore#9709)
    if (code_restricted) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the callback of %s capability belongs to a "
            "restricted Program", what);
        return -1;
    }
    return 0;
}

ResolvedCallReferenceNode* qore_create_exception_origin_call(const ResolvedCallReferenceNode* callback,
        ExceptionSink* xsink) {
    if (qore_check_capability_creation(callback, "an exception origin", xsink)) {
        return nullptr;
    }
    QoreProgram* pgm = ::getProgram();
    assert(pgm);
    return new ExceptionOriginCallReference(callback, pgm);
}

ResolvedCallReferenceNode* qore_create_trusted_build_call(const ResolvedCallReferenceNode* callback,
        ExceptionSink* xsink, bool caller_policy) {
    // the capability removes the caller's sandbox from what its callback builds; the sandbox of code that a trusted
    // (governed) sandbox governs still governs the build as that of the Program that created the capability (qore#7737)
    if (qore_check_capability_creation(callback, "a trusted build", xsink)) {
        return nullptr;
    }
    return new SandboxBoundCallReference(callback, true, true, 0, caller_policy);
}

ResolvedCallReferenceNode* qore_create_system_thread_call(const ResolvedCallReferenceNode* callback,
        ExceptionSink* xsink) {
    // restricted code, whatever policy barrier is active: the capability escapes every sandbox, which trusted code
    // that a trusted (governed) sandbox governs may do, as it may use uncontrolled APIs (qore#7737)
    if (qore_caller_is_restricted()) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system thread capability cannot be created by code "
            "that a restricting sandbox governs");
        return nullptr;
    }
    if (QoreSandboxContext* creation = qore_get_call_reference_provenance(callback)) {
        const bool restricted = qore_sandbox_context_is_restricted(creation);
        creation->deref();
        if (restricted) {
            xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the callback of a system thread capability must not "
                "have restricted sandbox provenance");
            return nullptr;
        }
    }
    if (qore_get_sandbox_bound_callback(callback) || dynamic_cast<const SystemThreadCallReference*>(callback)
            || qore_is_exception_origin_call(callback)) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the callback of a system thread capability must be a plain "
            "callback, not a bound callback or a capability");
        return nullptr;
    }
    if (qore_exit_hooks_started()) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system thread capability cannot be created after the exit "
            "hooks of the process have started");
        return nullptr;
    }
    // trusted initialization: the module's init, before any code it serves runs
    if (!get_module_context_path()) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "a system thread capability can only be created while a "
            "module is being loaded");
        return nullptr;
    }
    QoreProgram* pgm = ::getProgram();
    assert(pgm);
    return new SystemThreadCallReference(callback, pgm);
}

// The classification of the call reference classes for the check of a registration of code that a sandbox governs
// (qore#8245): every class that derives from AbstractCallReferenceNode in the library and in the modules of this
// repository is either in the table of qore_call_reference_registration_kind() or in one of the lines below, which
// examples/test/runner/test_call_reference_kinds.py checks.  A class that is in neither is refused by the check
// (QCRK_UNKNOWN), as is every class of a module of another repository; the lines below record why a class is left out.
// call-reference-kind refused: ModuleCleanupWorkReferenceNode - code of the module cleanup's work, run once
// call-reference-kind refused: QoreDbgUnclassifiedCallReference - a test kind of a debug build, which is refused
// call-reference-kind refused: UtCallbackAppProbe - a test kind of the C++ unit tests of a debug build
// call-reference-kind not-a-value: AbstractCallReferenceNode - the abstract base of every call reference
// call-reference-kind not-a-value: ResolvedCallReferenceNode - the abstract base of the call reference values
// call-reference-kind not-a-value: AbstractCallReferenceNodeIntern - an abstract base of the parse tree's references
// call-reference-kind not-a-value: ResolvedCallReferenceNodeIntern - the abstract base of the library's values
// call-reference-kind not-a-value: QoreClosureBase - the abstract base of the closures, which are classified
// call-reference-kind not-a-value: AbstractUnresolvedCallReferenceNode - a parse tree node, resolved before it runs
// call-reference-kind not-a-value: UnresolvedProgramCallReferenceNode - a parse tree node, resolved before it runs
// call-reference-kind not-a-value: UnresolvedCallReferenceNode - a parse tree node, resolved before it runs
// call-reference-kind not-a-value: UnresolvedStaticMethodCallReferenceNode - a parse tree node, resolved before it runs
qore_call_ref_reg_kind_e qore_call_reference_registration_kind(const ResolvedCallReferenceNode* ref) {
    assert(ref);
    // the exact classes, compared by the address of their type_info object, as qore_exact_node_cast() does: a
    // subclass of a class of the table is not in it.  A Local* reference is the parse tree's form of a reference,
    // which evaluates to a run-time one, but compiled code can hold one as a value
    struct kind_entry {
        const std::type_info* type;
        qore_call_ref_reg_kind_e kind;
    };
    static_assert(std::is_trivially_destructible_v<kind_entry>, "no destructor runs at exit");
    static const kind_entry kinds[] = {
        // bound to no object
        {&typeid(FunctionCallReferenceNode), QCRK_UNBOUND},
        {&typeid(LocalFunctionCallReferenceNode), QCRK_UNBOUND},
        {&typeid(DeferredFunctionCallReferenceNode), QCRK_UNBOUND},
        {&typeid(StaticMethodCallReferenceNode), QCRK_UNBOUND},
        {&typeid(LocalStaticMethodCallReferenceNode), QCRK_UNBOUND},
        {&typeid(DeferredStaticMethodCallReferenceNode), QCRK_UNBOUND},
        // closures
        {&typeid(QoreClosureNode), QCRK_CLOSURE},
        {&typeid(QoreObjectClosureNode), QCRK_CLOSURE},
        // the value of a pseudo-method reference
        {&typeid(RunTimePseudoMethodReferenceNode), QCRK_PSEUDO_METHOD},
        // the callback of a bound callback or capability
        {&typeid(SandboxBoundCallReference), QCRK_HOLDER},
        {&typeid(SystemThreadCallReference), QCRK_HOLDER},
        {&typeid(ExceptionOriginCallReference), QCRK_HOLDER},
        {&typeid(ThreadCapabilityGuardReferenceNode), QCRK_HOLDER},
        // bound to an object, or called on the current object
        {&typeid(RunTimeObjectMethodReferenceNode), QCRK_BOUND_METHOD},
        {&typeid(RunTimeResolvedMethodReferenceNode), QCRK_BOUND_METHOD},
        {&typeid(MethodCallReferenceNode), QCRK_BOUND_METHOD},
        {&typeid(LocalMethodCallReferenceNode), QCRK_BOUND_METHOD},
        {&typeid(RunTimePinnedMemberReferenceNode), QCRK_BOUND_METHOD},
        {&typeid(QorePinnedDirectMemberNode), QCRK_BOUND_METHOD},
    };
    const std::type_info* t = &typeid(*ref);
    for (const kind_entry& i : kinds) {
        if (i.type == t) {
            return i.kind;
        }
    }
    return QCRK_UNKNOWN;
}

const QoreProgram* qore_call_reference_entered_program(const ResolvedCallReferenceNode* ref) {
    if (const auto* cap = qore_exact_node_cast<SandboxBoundCallReference>(ref)) {
        return cap->getEnteredProgram();
    }
    if (const auto* cap = qore_exact_node_cast<SystemThreadCallReference>(ref)) {
        return cap->getEnteredProgram();
    }
    // A thread capability guard invokes its held code in the current context.
    return nullptr;
}

const ResolvedCallReferenceNode* qore_get_call_reference_held_callback(const ResolvedCallReferenceNode* ref) {
    if (const ResolvedCallReferenceNode* bound = qore_get_sandbox_bound_callback(ref)) {
        return bound;
    }
    if (const SystemThreadCallReference* cap = qore_exact_node_cast<SystemThreadCallReference>(ref)) {
        return cap->getCallback();
    }
    if (const ExceptionOriginCallReference* cap = qore_exact_node_cast<ExceptionOriginCallReference>(ref)) {
        return cap->getCallback();
    }
    if (const ThreadCapabilityGuardReferenceNode* guard
            = qore_exact_node_cast<ThreadCapabilityGuardReferenceNode>(ref)) {
        return guard->getCode();
    }
    return nullptr;
}

QoreProgram* qore_call_reference_creator_program(const ResolvedCallReferenceNode* ref) {
    if (!ref) {
        return nullptr;
    }
    // Unwrap bound callbacks and capabilities to the underlying reference that was created by Qore code
    while (const ResolvedCallReferenceNode* held = qore_get_call_reference_held_callback(ref)) {
        ref = held;
    }
    if (ref->getType() == NT_RUNTIME_CLOSURE) {
        return ref->getProgram();
    }
    if (const ResolvedCallReferenceNodeIntern* intern = qore_get_listed_call_reference_intern(ref)) {
        return intern->getCreatorProgram();
    }
    if (const ResolvedCallReferenceNodeIntern* intern = dynamic_cast<const ResolvedCallReferenceNodeIntern*>(ref)) {
        return intern->getCreatorProgram();
    }
    return ref->getProgram();
}

bool qore_call_reference_runs_sandboxed_code(const ResolvedCallReferenceNode* ref) {
    const QoreProgram* code_pgm = qore_call_reference_code_program(ref);
    if (code_pgm && qore_program_is_sandboxed(code_pgm)) {
        return true;
    }
    const QoreProgram* creator_pgm = qore_call_reference_creator_program(ref);
    return creator_pgm && qore_program_is_sandboxed(creator_pgm);
}

QoreProgram* ResolvedCallReferenceNode::getProgram() const {
    return nullptr;
}

int ResolvedCallReferenceNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    return 0;
}

bool ResolvedCallReferenceNode::is_equal_hard(const AbstractQoreNode *v, ExceptionSink *xsink) const {
    return this == v;
}

bool ResolvedCallReferenceNode::is_equal_soft(const AbstractQoreNode *v, ExceptionSink *xsink) const {
    return this == v;
}

QoreValue ResolvedCallReferenceNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

QoreValue ResolvedCallReferenceNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    needs_deref = false;
    return this;
}

AbstractQoreNode* ResolvedCallReferenceNode::realCopy() const {
    return refRefSelf();
}

QoreValue qore_call_ref_invoke_named(const ResolvedCallReferenceNode* r, const QoreListNode* args,
        const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink) {
    // the classes are tested without the string comparisons of a dynamic_cast: only QoreClosureBase's constructor
    // gives NT_RUNTIME_CLOSURE, and SandboxBoundCallReference is final
    if (r->getType() == NT_RUNTIME_CLOSURE) {
        assert(dynamic_cast<const QoreClosureBase*>(r));
        if (policy.hasCallStep()) {
            return static_cast<const QoreClosureBase*>(r)->dispatchStep(args, &arg_names, policy, xsink);
        }
        return static_cast<const QoreClosureBase*>(r)->dispatchNamed(args, arg_names, xsink);
    }
    // an internal reference first: its test excludes a sandbox-bound reference without a dynamic_cast
    if (const ResolvedCallReferenceNodeIntern* ri = qore_get_resolved_call_reference_intern(r)) {
        return ri->dispatchNamed(args, arg_names, policy, xsink);
    }
    if (const SandboxBoundCallReference* sb = qore_exact_node_cast<SandboxBoundCallReference>(r)) {
        return sb->dispatchNamed(args, arg_names, policy, xsink);
    }
    // a call reference implemented outside of the library takes its arguments by position
    xsink->raiseException("NAMED-CALL-NOT-SUPPORTED", "a call through a %s cannot take named arguments; use "
        "positional arguments", r->getTypeName());
    return QoreValue();
}

QoreParseOptions qore_program_authored_restrictions_po(const QoreProgram* pgm) {
    return qore_non_module_program_restrictions(pgm) & qore_restricting_domain_options();
}

//! returns true if every class of the hierarchy of \a cls is a user class whose code is that of the borrower of the
//! lent Program call of \a rec (the Program that defined it), false if not, or if the borrower is not known or the
//! record could not be made (qore#8690)
static bool qore_lent_call_borrower_code_class(const QoreClass& cls, const QoreCarriedLentCall& rec) {
    const QoreProgram* borrower = rec.getBorrower();
    if (!borrower || !rec.getTarget()) {
        return false;
    }
    std::vector<const QoreClass*> todo = {&cls};
    std::set<const QoreClass*> seen;
    while (!todo.empty()) {
        const QoreClass* c = todo.back();
        todo.pop_back();
        if (!seen.insert(c).second) {
            continue;
        }
        if (c->isSystem()) {
            return false;
        }
        const QoreProgram* pgm = c->getSourceProgram();
        if ((pgm ? pgm : c->getProgram()) != borrower) {
            return false;
        }
        QoreParentClassIterator i(*c);
        while (i.next()) {
            todo.push_back(&i.getParentClass());
        }
    }
    return true;
}

int qore_call_reference_carry_lent_call(QoreValue v, const QoreCarriedLentCall& rec, ExceptionSink* xsink) {
    assert(rec);
    if (v.getType() != NT_FUNCREF) {
        return 0;
    }
    AbstractQoreNode* n = v.getInternalNode();
    if (typeid(*n) == typeid(FunctionCallReferenceNode)) {
        static_cast<FunctionCallReferenceNode*>(n)->carryLentCall(rec);
        return 0;
    }
    if (typeid(*n) == typeid(StaticMethodCallReferenceNode)) {
        static_cast<StaticMethodCallReferenceNode*>(n)->carryLentCall(rec);
        return 0;
    }
    // a debugger-only record (qore#8782) changes nothing that the call answers, and a reference to a method of an
    // object is made without it, as before: the methods of the object run as its class's code, as they do when the
    // borrower calls them on the object itself, which no record follows either
    if (rec.isDebuggerOnly()) {
        return 0;
    }
    // a reference to a user method of the borrower's own code, on an object whose class hierarchy has no class of a
    // Program that answers for the host in the call, needs no record: a call of it runs (in the Program of its class)
    // as the borrower's code.  Every class of the method's class hierarchy must be a user class whose code is the
    // borrower's (the Program that defined it, also for a class that the borrower inherited or imported, see
    // qore_method_code_program()): a variant that the method inherits from a builtin parent class runs in the Program
    // of the object, and one of another Program's class as that Program's code.  A builtin method runs in the Program
    // that made the reference (the host's), and a method of a module's class can call code of the host: they are
    // refused, as the methods of the host's classes, also a static method that the name resolves to through an
    // object of another class (fails closed)
    if (typeid(*n) == typeid(RunTimeResolvedMethodReferenceNode)) {
        const RunTimeResolvedMethodReferenceNode* r = static_cast<RunTimeResolvedMethodReferenceNode*>(n);
        const QoreObject* obj = r->getObject();
        const QoreMethod* m = r->getMethod();
        if (obj && m && m->isUser() && qore_lent_call_borrower_code_class(*m->getClass(), rec)
                && !qore_lent_call_host_class(*obj->getClass(), rec)) {
            return 0;
        }
    }
    // any other reference to a method of an object cannot carry the record (fails closed)
    xsink->raiseException("CALL-REFERENCE-ERROR", "a call reference to a method of an object cannot be made by name "
        "in a call of a Program for code restricted from external information (see Program::callFunction())");
    return -1;
}

void qore_call_reference_set_lent_program(QoreValue v) {
    if (v.getType() != NT_FUNCREF) {
        return;
    }
    AbstractQoreNode* n = v.getInternalNode();
    if (FunctionCallReferenceNode* f = dynamic_cast<FunctionCallReferenceNode*>(n)) {
        f->setLentProgram();
    } else if (StaticMethodCallReferenceNode* m = dynamic_cast<StaticMethodCallReferenceNode*>(n)) {
        m->setLentProgram();
    }
}

// the dispatch of a call through a reference whose dispatch records a lent Program call (\c lent_dispatch): a
// reference that a Program object gave (qore#7678) or one that carries the record of a lent Program call (qore#8690),
// which is rare and pushes the record out of line (qore_call_reference_carried_lent_dispatch()), so that the other
// references run the code that they ran before; \a f, the dispatch itself, captures its arguments by value (but for
// the references that the dispatch was given), and the out-of-line call takes it by value, so that the common path
// does not keep the arguments in memory for it
template <typename F>
static QORE_INTERN_NOINLINE QoreValue qore_call_reference_carried_lent_dispatch(const QoreCarriedLentCall& carried_lent,
        QoreProgram* lent_pgm, ExceptionSink* xsink, F f) {
    QoreCarriedLentCallHelper carried(carried_lent);
    QoreLentProgramInfoHelper lent_info(lent_pgm, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return f();
}

template <typename F>
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_call_reference_lent_dispatch(const QoreCarriedLentCall& carried_lent,
        bool lent_program, QoreProgram* pgm, ExceptionSink* xsink, F&& f) {
    if (__builtin_expect(static_cast<bool>(carried_lent), 0)) {
        return qore_call_reference_carried_lent_dispatch(carried_lent, lent_program ? pgm : nullptr, xsink, f);
    }
    // without a carried record, the reference's dispatch records a lent Program call because a Program object gave it
    assert(lent_program);
    QoreLentProgramInfoHelper lent_info(pgm, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return f();
}

QoreValue FunctionCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return dispatchValueLent(args, xsink);
    }
    return dispatchValueImpl(args, xsink);
}

QORE_INTERN_NOINLINE QoreValue FunctionCallReferenceNode::dispatchValueLent(const QoreListNode* args, ExceptionSink* xsink) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    // a builtin function that the reference names runs in the Program whoever calls it: the caller is recorded for those
    // that change the Program (qore#9790)
    QoreProgramEntryRecordHelper entry(lent_program && !uf->parseHasUserVariant() ? pgm : nullptr);
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink, [this, args, xsink]() {
        return dispatchValueImpl(args, xsink);
    });
}

QoreValue FunctionCallReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return execValueTmpArgsLent(args, xsink);
    }
    return execValueTmpArgsImpl(args, xsink);
}

QORE_INTERN_NOINLINE QoreValue FunctionCallReferenceNode::execValueTmpArgsLent(QoreListNode* args, ExceptionSink* xsink) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    // a builtin function that the reference names runs in the Program whoever calls it: the caller is recorded for those
    // that change the Program (qore#9790)
    QoreProgramEntryRecordHelper entry(lent_program && !uf->parseHasUserVariant() ? pgm : nullptr);
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink, [this, args, xsink]() {
        return execValueTmpArgsImpl(args, xsink);
    });
}

QoreValue FunctionCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return dispatchNamedLent(args, arg_names, policy, xsink);
    }
    return dispatchNamedImpl(args, arg_names, policy, xsink);
}

QORE_INTERN_NOINLINE QoreValue FunctionCallReferenceNode::dispatchNamedLent(const QoreListNode* args, const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    // a builtin function that the reference names runs in the Program whoever calls it: the caller is recorded for those
    // that change the Program (qore#9790)
    QoreProgramEntryRecordHelper entry(lent_program && !uf->parseHasUserVariant() ? pgm : nullptr);
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink,
            [this, args, &arg_names, &policy, xsink]() {
        return dispatchNamedImpl(args, arg_names, policy, xsink);
    });
}

QoreValue FunctionCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return dispatchLexicalValueLent(args, xsink, policy);
    }
    return dispatchLexicalValueImpl(args, xsink, policy);
}

QORE_INTERN_NOINLINE QoreValue FunctionCallReferenceNode::dispatchLexicalValueLent(const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    // a builtin function that the reference names runs in the Program whoever calls it: the caller is recorded for those
    // that change the Program (qore#9790)
    QoreProgramEntryRecordHelper entry(lent_program && !uf->parseHasUserVariant() ? pgm : nullptr);
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink, [this, args, xsink, &policy]() {
        return dispatchLexicalValueImpl(args, xsink, policy);
    });
}

QoreValue StaticMethodCallReferenceNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return dispatchValueLent(args, xsink);
    }
    return dispatchValueImpl(args, xsink);
}

QORE_INTERN_NOINLINE QoreValue StaticMethodCallReferenceNode::dispatchValueLent(const QoreListNode* args, ExceptionSink* xsink) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink, [this, args, xsink]() {
        return dispatchValueImpl(args, xsink);
    });
}

QoreValue StaticMethodCallReferenceNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return execValueTmpArgsLent(args, xsink);
    }
    return execValueTmpArgsImpl(args, xsink);
}

QORE_INTERN_NOINLINE QoreValue StaticMethodCallReferenceNode::execValueTmpArgsLent(QoreListNode* args, ExceptionSink* xsink) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink, [this, args, xsink]() {
        return execValueTmpArgsImpl(args, xsink);
    });
}

QoreValue StaticMethodCallReferenceNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return dispatchNamedLent(args, arg_names, policy, xsink);
    }
    return dispatchNamedImpl(args, arg_names, policy, xsink);
}

QORE_INTERN_NOINLINE QoreValue StaticMethodCallReferenceNode::dispatchNamedLent(const QoreListNode* args, const name_vec_t& arg_names, LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink,
            [this, args, &arg_names, &policy, xsink]() {
        return dispatchNamedImpl(args, arg_names, policy, xsink);
    });
}

QoreValue StaticMethodCallReferenceNode::dispatchLexicalValue(const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy) const {
    // a reference that a Program object gave records the call as the object's methods do (qore#7678), and one that
    // carries the record of a lent Program call pushes it (qore#8690); out of line, so that the other references pay
    // one test
    if (__builtin_expect(lent_dispatch, 0)) {
        return dispatchLexicalValueLent(args, xsink, policy);
    }
    return dispatchLexicalValueImpl(args, xsink, policy);
}

QORE_INTERN_NOINLINE QoreValue StaticMethodCallReferenceNode::dispatchLexicalValueLent(const QoreListNode* args, ExceptionSink* xsink, const LexicalSemanticPolicy& policy) const {
    // the record that a reference that a Program object gave makes for the call, decided by the calling code
    // (qore#7678), and the record of the lent Program call that the reference carries (qore#8690)
    return qore_call_reference_lent_dispatch(carried_lent, lent_program, pgm, xsink, [this, args, xsink, &policy]() {
        return dispatchLexicalValueImpl(args, xsink, policy);
    });
}
