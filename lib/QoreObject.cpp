/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    Object.cpp

    thread-safe object definition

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

#include <qore/Qore.h>
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreSandboxMemory.h"
#include "qore/intern/QoreNeverDestroyed.h"

#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreLibIntern.h"
#include "qore/QoreTypeSafeReferenceHelper.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/QoreSandboxManager.h"
#include "qore/intern/QoreFormatBounds.h"
#include "qore/intern/QoreFormatPublicMembers.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreSharedCopies.h"
#include "qore/intern/QoreAllocFailure.h"
#ifdef QORE_HAVE_ALLOC_TRACKING
#include "qore/intern/AllocTracking.h"
#endif
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreQueueIntern.h"
#include "qore/intern/QC_TreeMap.h"
#include "qore/intern/QC_Socket.h"
#include "qore/QoreHttpClientObject.h"
#include "qore/intern/QC_HTTPClient.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QC_SocketPollOperationBase.h"
#include "qore/intern/QC_Http2ClientPollOperationBase.h"
#include "qore/intern/QC_DelegatingPollOperation.h"
#include "qore/intern/qore_type_safe_ref_helper_priv.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/ql_debug.h"
#include "qore/intern/QoreHashKeyHelper.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreSerializable.h"
#include "qore/intern/QoreTextWork.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Monotonic counter for globally unique object hashes.  Pointer addresses
// alone are not unique because malloc reuses freed addresses; the counter
// ensures every object gets a distinct hash even when allocated at a
// previously-used address.
static std::atomic<uint64_t> object_id_seq{0};

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<std::string> qore_trace_object_refs_filter_storage([] {
    QoreEnvironmentValue env_holder("QORE_TRACE_OBJECT_REFS");
    const char* env = env_holder.c_str();
    return env ? std::string(env) : std::string();
}());
static const std::string& qore_trace_object_refs_filter = qore_trace_object_refs_filter_storage.value;

static const bool qore_trace_object_refs_enabled = !qore_trace_object_refs_filter.empty();

static bool qore_trace_object_refs_for_class(const char* cls) {
    if (!qore_trace_object_refs_enabled || !cls) {
        return false;
    }
    const char* filter = qore_trace_object_refs_filter.c_str();
    if (!strcmp(filter, "*")) {
        return true;
    }

    const size_t cls_len = strlen(cls);
    const char* pos = filter;
    while (*pos) {
        while (*pos == ',' || *pos == ' ' || *pos == '\t') {
            ++pos;
        }
        const char* end = pos;
        while (*end && *end != ',') {
            ++end;
        }
        const char* token_end = end;
        while (token_end > pos && (token_end[-1] == ' ' || token_end[-1] == '\t')) {
            --token_end;
        }
        if (static_cast<size_t>(token_end - pos) == cls_len && !strncmp(pos, cls, cls_len)) {
            return true;
        }
        pos = end;
    }
    return false;
}

static bool qore_trace_object_ref_should_backtrace(int before, int after) {
    static constinit QoreEnvFlag always_backtrace_env("QORE_TRACE_OBJECT_REF_BACKTRACE");
    const bool always_backtrace = always_backtrace_env.get();
    if (always_backtrace) {
        return true;
    }

    static constinit QoreLazyValue<int> threshold_setting([]() -> int {
        QoreEnvironmentValue low_refs_holder("QORE_TRACE_OBJECT_REF_BACKTRACE_LOW_REFS");
        const char* low_refs = low_refs_holder.c_str();
        if (!low_refs || !*low_refs) {
            return 0;
        }
        return atoi(low_refs);
    });
    const int threshold = threshold_setting.get();
    if (threshold <= 0) {
        return false;
    }
    return before <= threshold || after <= threshold;
}

static void qore_trace_object_ref(const char* op, const qore_object_private* priv, const QoreObject* obj,
        const char* cls, int before, int after, bool real) {
    if (!qore_trace_object_refs_for_class(cls)) {
        return;
    }
    const QoreProgramLocation* loc = get_runtime_location();
    if (loc) {
        fprintf(stderr, "[QORE-OBJ-REF] tid=%d op=%s obj=%p priv=%p class=%s refs=%d->%d rrefs=%d real=%d "
            "loc=%s:%d\n", q_gettid(), op, obj, priv, cls, before, after, priv->rrefs.load(), real ? 1 : 0,
            loc->getFileValue(), loc->start_line);
    } else {
        fprintf(stderr, "[QORE-OBJ-REF] tid=%d op=%s obj=%p priv=%p class=%s refs=%d->%d rrefs=%d real=%d\n",
            q_gettid(), op, obj, priv, cls, before, after, priv->rrefs.load(), real ? 1 : 0);
    }
    if (qore_trace_object_ref_should_backtrace(before, after)) {
        qore_machine_backtrace();
    }
}

//! Returns the Program whose code the class of an object has, or nullptr for a builtin class: the class's source
//! Program, read inline (the namespace's Program only for a class without one)
static inline QoreProgram* qore_object_get_code_program(const qore_class_private& qc) {
    QoreProgram* code_pgm = qc.spgm.load(std::memory_order_acquire);
    return code_pgm ? code_pgm : qc.cls->getProgram();
}

qore_object_private::qore_object_private(QoreObject* n_obj, const QoreClass* oc, QoreProgram* p,
        QoreHashNode* n_data, const QoreTypeInfo* n_instantiated_type) :
        RObject(n_obj->references, true),
        theclass(oc), instantiated_type(n_instantiated_type), data(n_data), pgm(p), system_object(!p),
        in_destructor(false),
        recursive_ref_found(false),
        obj(n_obj) {
    // an object whose code runs where the code that creates it is not on the stack records the restrictions of that
    // code (qore#6520, qore#6844): the class's Program, and whether a base class has the code of another Program
    const qore_class_private* qc = qore_class_private::get(*oc);
    QoreProgram* code_pgm = qore_object_get_code_program(*qc);
    // an object of a builtin class records the restrictions of the code that created it, as its methods run where that
    // code is not on the stack (qore#7039); looked up only once a Program ever had a restriction
    bool restrictions_seen = qore_program_restrictions_seen.load(std::memory_order_relaxed);
    if (restrictions_seen) {
        creator_pgm_id = qore_current_frame_domain_restricted_pgm_id();
    }
    // an object of a class of a Program that is not a module's (whose own code records nothing) that inherits a builtin
    // class records them for the calls of the builtin methods that it inherits only (qore#7039); made before the
    // provenance is captured, so that nothing that can throw is between the capture and the hand-over of the context of
    // a detached call below (qore#7745)
    std::unique_ptr<QoreSandboxContext> builtin_origin_ctx;
    if (restrictions_seen && code_pgm && !qc->sys && !qc->spansPrograms() && !qore_program_is_module_inline(code_pgm)
            && qc->isOrHasBuiltinAncestor()) {
        QoreParseOptions origin = qore_creation_origin_restrictions();
        // also for code without restrictions of its own on a thread that carries restrictions for the creation of
        // Programs, which count for the Programs that that code creates (qore#8023)
        if (origin || qore_thread_carries_program_creation()) {
            builtin_origin_ctx.reset(new QoreSandboxContext(false));
            builtin_origin_ctx->origin_restrictions = origin;
            builtin_origin_ctx->builtin_origin = true;
            // the restrictions for the Programs that the builtin methods create, as for the creating code (qore#7039)
            qore_record_program_creation_restrictions(*builtin_origin_ctx);
        }
    }
    // in a detached call, the context that the creation would have recorded without it, for the owner (qore#7745)
    QoreSandboxContext* undetached = nullptr;
    std::unique_ptr<QoreSandboxContext> provenance(qore_capture_sandbox_provenance(code_pgm,
        code_pgm && qc->spansPrograms(), &capability_origin, &undetached, restrictions_seen && !code_pgm && qc->sys,
        &lent_state, &created_unmanaged_sandboxed));
    //printd(5, "qore_object_private::qore_object_private() this: %p obj: %p '%s'\n", this, obj, oc->getName());
#ifdef QORE_DEBUG_OBJ_REFS
    printd(QORE_DEBUG_OBJ_REFS, "qore_object_private::qore_object_private() this: %p obj: %p pgm: %p class: %s "
        "references 0->1\n", this, obj, p, oc->getName());
#endif
    qore_trace_object_ref("new", this, obj, oc->getName(), 0, 1, false);
    /* instead of referencing the class, we reference the program, because the
        program contains the namespace that contains the class, and the class's
        methods may call functions in the program as well that could otherwise
        disappear when the program is deleted
    */
    if (p) {
        printd(5, "qore_object_private::qore_object_private() obj: %p (%s) calling QoreProgram::ref() (%p)\n", obj,
            theclass->getName(), p);
        // make a weak reference to the Program - a strong reference (QoreProgram::ref()) could cause a recursive
        // reference
        p->depRef();
    }
#ifdef DEBUG
    if (n_data) {
        n_data->priv->is_obj = true;
    }
#endif

    // reference the class pointer (handle) and not just the class's private data; "theclass" may be a
    // wrapper for a class imported into a child Program, and such wrappers are reclaimed as soon as the last
    // pointer reference is released.  A private-data-only reference would keep the class definition alive but
    // allow the wrapper to be deleted, leaving "theclass" dangling for objects that outlive the Program that
    // created them (ex: system objects, which hold no weak Program reference)
    qore_class_private::refClass(*const_cast<QoreClass*>(oc));
    sandbox_provenance = provenance.release();
    builtin_origin = builtin_origin_ctx.release();
    // a creation that a detached call left without the provenance that it would have recorded (qore#7882)
    created_detached = undetached != nullptr;
    // the sandboxes of the detached call's caller, kept for the selection of a governed publication whether or not
    // they own the object (qore#8574)
    if (undetached) {
        undetached->ref();
        detached_creator = undetached;
    }
    // a sandbox owns the object if sandboxed code executes the expression that creates it (qore#6842)
    if ((sandbox_provenance || undetached) && qore_sandbox_owner_rules_active()) {
        setCreatorOwnership(undetached);
    } else if (undetached) {
        undetached->deref();
    }
}

void qore_object_private::setCreatorOwnership(QoreSandboxContext* undetached) {
    // released unless it becomes the owner
    struct ContextHolder {
        QoreSandboxContext* ctx;
        ~ContextHolder() {
            if (ctx) {
                ctx->deref();
            }
        }
    } detached_owner{undetached};
    // a builtin method that creates the object for its caller, while the frames of its receiver cannot be told from
    // the others (a record of an elided frame is missing): the provenance names every sandbox of the thread, also that
    // of the receiver's creator, so it cannot be the owner; or the method is called through a call reference of
    // sandboxed code whose Program was deleted, so that the owner is not known (qore#9565); the object is given the
    // owner that matches no sandboxed caller (fails closed, qore#7921, qore#9040), and every sandbox of the thread
    // still governs it
    if (qore_creation_receiver_lost()) {
        QoreSandboxContext* unrecorded = qore_sandbox_unrecorded_owner();
        unrecorded->ref();
        sandbox_owner.store(unrecorded, std::memory_order_relaxed);
        return;
    }
    const QoreSandboxContext* owner_provenance = nullptr;
    if (!qore_creator_is_sandbox_owner(owner_provenance)) {
        return;
    }
    // the sandboxes that governed the creation: in a detached call (qore#7745), those that the creation would have
    // recorded without it, which name the trusting managers of the creating code, so that the call does not change
    // who owns the object
    QoreSandboxContext* creation = undetached ? undetached : sandbox_provenance;
    assert(creation);
    // an object that trusted class code creates in a method of an object that a sandbox owns is owned as that object
    // is: it takes that object's owner, not the one of the code on the call stack, and stays governed by the sandboxes
    // of the creating code (qore#6842)
    if (owner_provenance && owner_provenance != creation) {
        QoreSandboxContext* ctx = qore_sandbox_owned_creation_context(owner_provenance, creation);
        if (!ctx) {
            // the provenance cannot be set: the object, which a sandbox owns, is given the owner that matches no
            // sandboxed caller (fails closed: an object owned by no sandbox would be read as a whole by trusted code
            // for any caller, qore#7921); it keeps the provenance of the creating code, which governs it
            QoreSandboxContext* unrecorded = qore_sandbox_unrecorded_owner();
            unrecorded->ref();
            sandbox_owner.store(unrecorded, std::memory_order_relaxed);
            return;
        }
        if (ctx == qore_sandbox_unrecorded_owner()) {
            // the object whose method creates this one has that owner: so has this object, with its own provenance
            sandbox_owner.store(ctx, std::memory_order_relaxed);
            return;
        }
        if (undetached) {
            // in a detached call only the owner takes the owning object's context, which names the trusting managers:
            // the provenance stays without them (qore#7745); a context of its own, which the destructor releases
            assert(ctx != sandbox_provenance);
            sandbox_owner.store(ctx, std::memory_order_relaxed);
            return;
        }
        sandbox_provenance->deref();
        sandbox_provenance = ctx;
    } else if (undetached) {
        // the context that the creation would have recorded is the owner, the provenance stays without the trusting
        // managers (qore#7745); a context of its own, which the destructor releases
        assert(undetached != sandbox_provenance);
        sandbox_owner.store(undetached, std::memory_order_relaxed);
        detached_owner.ctx = nullptr;
        return;
    }
    sandbox_owner.store(sandbox_provenance, std::memory_order_relaxed);
}

// returns -1 and raises an exception if the current code is sandboxed code that cannot delete the object: its sandbox
// does not own it (qore#6842); \a builtin_caller: called by builtin code (a function or method that deletes the object
// or takes it over), whose class context is the builtin's own, so the class context of the code that called it counts
// as well
static QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_check_sandboxed_delete(const QoreObject& obj, const char* action,
        ExceptionSink* xsink, bool builtin_caller) {
    // the code that runs the delete operator or the function that deletes the object: trusted code, also library code
    // that serves sandboxed code, deletes objects through its own logic
    const QoreProgram* pgm = getProgram();
    const qore_class_private* class_ctx = runtime_get_class();
    if (!(pgm && qore_program_is_sandboxed(pgm)) && !(class_ctx && class_ctx->isSandboxedCode())) {
        const qore_class_private* caller_ctx = builtin_caller ? runtime_get_caller_class() : nullptr;
        if (!(caller_ctx && caller_ctx->isSandboxedCode())) {
            return 0;
        }
    }
    const QoreSandboxContext* owner = qore_object_private::get(obj)->getSandboxOwner();
    if (qore_sandbox_current_code_created(owner, owner)) {
        return 0;
    }
    xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "sandboxed code cannot %s an object of class '%s' that its "
        "sandbox did not create", action, obj.getClassName());
    return -1;
}

// returns -1 and raises an exception if the current code is restricted from a functional domain that deleting an
// object of the class needs (the qpp class property delete_dom, qore#9125); the class has such domains
static QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_check_delete_domain(const QoreObject& obj, int64 dom,
        const char* action, ExceptionSink* xsink) {
    // the restrictions that were added to the Program after the running code was parsed count, as for the language's
    // own object access checks (qore#9366)
    int64 denied = qore_parse_options_denied_domains(runtime_get_parse_options_current(::getProgram()), dom);
    if (!denied) {
        return 0;
    }
    xsink->raiseException("INVALID-FUNCTION-ACCESS", "parse options do not allow code to %s an object of class '%s'; "
        "functional domain: %s", action, obj.getClassName(), qore_describe_source_domains(denied).c_str());
    return -1;
}

int qore_check_object_delete(const QoreObject& obj, const char* action, ExceptionSink* xsink) {
    // a system constant object is never deleted, as with the delete operator
    if (qore_object_private::get(obj)->system_object) {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot %s a system constant object (class '%s')", action,
            obj.getClassName());
        return -1;
    }
    // the order of the checks of a deletion (see qore_check_object_delete()): the shared-object rule (qore#6843) first,
    // as the more specific refusal, then the owner rule (qore#6842)
    if (qore_object_private::get(obj)->checkSharedChange(nullptr, xsink, true)) {
        return -1;
    }
    if (qore_sandbox_owner_rules_active() && qore_check_sandboxed_delete(obj, action, xsink, true)) {
        return -1;
    }
    // the functional domains that deleting the object needs (qore#9125)
    int64 dom = qore_class_private::get(*obj.getClass())->delete_domain;
    return dom ? qore_check_delete_domain(obj, dom, action, xsink) : 0;
}

int qore_check_object_delete_domain(const QoreObject& obj, const char* action, ExceptionSink* xsink) {
    int64 dom = qore_class_private::get(*obj.getClass())->delete_domain;
    return dom ? qore_check_delete_domain(obj, dom, action, xsink) : 0;
}

void qore_operator_delete_object(QoreObject* o, ExceptionSink* xsink) {
    // the same order as qore_check_object_delete(): the shared-object rule, then the owner rule
    if (qore_object_private::get(*o)->checkSharedChange(nullptr, xsink, true)) {
        return;
    }
    if (qore_sandbox_owner_rules_active() && qore_check_sandboxed_delete(*o, "delete", xsink, false)) {
        return;
    }
    // the functional domains that deleting the object needs (qore#9125)
    if (int64 dom = qore_class_private::get(*o->getClass())->delete_domain) {
        if (qore_check_delete_domain(*o, dom, "delete", xsink)) {
            return;
        }
    }
    o->doDelete(xsink);
}

// returns true if the code that creates an object now makes the object owned by a sandbox (qore#6842): sandboxed code
// (the code of a sandboxed Program), or trusted class code executing directly in a non-static method of an object that
// a sandbox owns, if the code on the call stack is that sandbox's (it owns the object), whose ownership and provenance
// the new object takes (returned in \a owner_provenance); not a static method or a function, which has no object of
// its own, nor a method of another object, whose own object decides, nor a method of an object that the sandbox that
// the code serves does not own; or the host code of a SandboxManager::callGoverned() call, outside a method of an object
// that a sandbox owns (qore_governed_call_owns_creation(), qore#8054)
bool qore_creator_is_sandbox_owner(const QoreSandboxContext*& owner_provenance) {
    const QoreProgram* pgm = getProgram();
    const QoreObject* self = runtime_get_stack_object();
    // reflection construction (Class::newObject(), ConstructorMethod::call()) attributes ownership to the caller
    // of the reflection method, matching a direct `new` expression (qore#8630)
    qore_resolve_reflection_creator(pgm, self);
    // a builtin method that creates an object for its caller (QoreReceiverCallerCreationScope): the object of the
    // calling code decides, not the receiver, whose owner is not the creator of the new object; the calling code is
    // compared without the frames that the call applied for the receiver (qore#9040); if a method of the receiver
    // called the builtin method, the receiver is the object of the calling code (qore#9565)
    const QoreObject* creation_receiver = qore_creation_receiver();
    if (creation_receiver && self == creation_receiver) {
        self = runtime_get_caller_object();
    }
    // through a call reference, the object is created for the code that created the reference: its Program is current,
    // and its object is the one that it had then, not the one whose method makes the call (qore#9565)
    if (const QoreCreationReference* reference = creation_receiver ? qore_creation_reference() : nullptr) {
        // that Program was deleted: the caller, whose Program is current instead, does not own the object
        if (reference->lost) {
            return false;
        }
        self = reference->self;
    }
    if (pgm && qore_program_is_sandboxed(pgm)) {
        return true;
    }
    const QoreSandboxContext* self_owner = self ? qore_object_private::get(*self)->getSandboxOwner() : nullptr;
    if (!self_owner) {
        // the host code of a SandboxManager::callGoverned() call creates its objects for the governed Program's
        // sandbox, which governs their creation: that sandbox owns them, as it owns those of its own code (qore#8054)
        return qore_governed_call_owns_creation();
    }
    // an object whose owner could not be recorded (qore_sandbox_unrecorded_owner()) matches no caller: what trusted
    // class code creates in its methods while sandboxed code exists takes that owner too (fails closed, qore#7921)
    if (self_owner != qore_sandbox_unrecorded_owner() && !(creation_receiver
            ? qore_creation_caller_created(self_owner)
            : qore_sandbox_current_code_created(self_owner, true))) {
        return false;
    }
    owner_provenance = self_owner;
    return true;
}

QoreStringNode* QoreObject::getUniqueHash() const {
    // Lazy init: compute the hash on first call. Multiple threads may race
    // here; losers deref their extra string and use the winner's value.
    QoreStringNode* h = priv->unique_hash.load(std::memory_order_acquire);
    if (!h) {
        // held while it is built, so that it is freed when memory for its value cannot be allocated (qore#8772)
        SimpleRefHolder<QoreStringNode> fresh(new QoreStringNode);
        qore_get_object_hash(**fresh, this,
            object_id_seq.fetch_add(1, std::memory_order_relaxed));
        if (priv->unique_hash.compare_exchange_strong(h, *fresh,
                std::memory_order_acq_rel, std::memory_order_acquire)) {
            h = fresh.release();
        }
    }
    h->ref();
    return h;
}

std::atomic<uint64_t> qore_publication_generation{1};
std::atomic<uint64_t> qore_publication_open_gen{0};

void qore_publication_note_weak_holder() {
    // the weak holder count of the container was raised before: a check that raises qore_publication_open_gen after
    // the read below sees it after its own fence, and marks nothing (the container can be changed in place later);
    // the marks of a check that started before could be made stale by the container's change in place, so the
    // generation is raised (qore#8992)
    std::atomic_thread_fence(std::memory_order_seq_cst);
    qore_publication_note_change();
}

namespace {
//! The classes that trusted code vouched for the members of, by object (qore#8992); see WG_VOUCHED
/** Only an object that trusted code shared with a vouch enters it, so that no other object pays for it; an entry is
    removed when its object is destroyed.  Allocated once and never destroyed, as objects can still be destroyed while
    the static objects of the library are destroyed at exit.
*/
struct QoreVouchedObjectTable {
    std::mutex m;
    //! a child process created with fork() can take the lock (see QoreForkHandlers.h)
    QoreForkStdMutex fork_handler{m, QFLR_SIDE_TABLES, "vouched_objects"};
    std::unordered_map<const qore_object_private*, qore_vouched_class_ids_t> map;
};

QoreNeverDestroyed<QoreVouchedObjectTable> vouched_objects_storage;

QoreVouchedObjectTable& qore_vouched_objects() {
    return vouched_objects_storage.value;
}
}

void qore_object_private::setVouchedBy(qore_classid_t cid) {
    assert(cid);
    QoreVouchedObjectTable& t = qore_vouched_objects();
    {
        std::lock_guard<std::mutex> l(t.m);
        auto i = t.map.end();
        try {
            i = t.map.try_emplace(this).first;
            if (std::find(i->second.begin(), i->second.end(), cid) == i->second.end()) {
                i->second.push_back(cid);
            }
        } catch (const std::bad_alloc&) {
            // not recorded: the object is not vouched for by this class, and a check reads the members of the class
            // (fails closed); an entry left empty is removed, as the destructor removes only the entry of an object
            // whose bit is set
            if (i != t.map.end() && i->second.empty()) {
                t.map.erase(i);
            }
            return;
        }
    }
    // after the entry: a check that sees the bit finds the entry
    write_gate.fetch_or(WG_VOUCHED, std::memory_order_release);
}

bool qore_object_private::getVouchedClassIdsIntern(qore_vouched_class_ids_t& cids) const {
    QoreVouchedObjectTable& t = qore_vouched_objects();
    std::lock_guard<std::mutex> l(t.m);
    auto i = t.map.find(this);
    if (i == t.map.end() || i->second.empty()) {
        return false;
    }
    // a copy, as another thread can add a class meanwhile (throws std::bad_alloc, which the check reports)
    cids = i->second;
    return true;
}

void qore_object_private::noteSharedChangeIntern(const qore_class_private* writer_ctx, uint8_t g, const char* mem) {
    // a member that a vouching class declares, written by code of another class, is no longer vouched for by it: what
    // the code of another class stores is checked (qore#8992); a write whose member is not known (a merge, a deletion
    // of several members) drops the vouch of every class but the writer's
    if (g & WG_VOUCHED) {
        dropVouchesForWrite(writer_ctx, mem);
    }
    // a check that runs now may have read the object before the change, and a check that the object passed did:
    // either makes every mark of its generation invalid, so that the next check walks the object again; decided with
    // the object's write lock held, after the change was accepted, so that a check that reads the object after the
    // lock is released sees the change, and one that read it before has a lower generation than the one that its
    // marks need (qore#8992)
    qore_publication_note_change();
}

void qore_object_private::dropVouchesForWrite(const qore_class_private* writer_ctx, const char* mem) {
    QoreVouchedObjectTable& t = qore_vouched_objects();
    std::lock_guard<std::mutex> l(t.m);
    auto i = t.map.find(this);
    if (i == t.map.end()) {
        return;
    }
    qore_vouched_class_ids_t& cids = i->second;
    for (auto ci = cids.begin(); ci != cids.end();) {
        qore_classid_t cid = *ci;
        bool drop;
        if (writer_ctx && writer_ctx->classID == cid) {
            // the vouching class's own code
            drop = false;
        } else if (!mem) {
            drop = true;
        } else {
            // only a member that the vouching class declares (normal or private:internal); the class's member map
            // gives the declaring class of each member that it holds
            const QoreClass* vc = theclass->getClass(cid);
            const QoreMemberInfo* mi = vc ? qore_class_private::get(*vc)->members.find(mem) : nullptr;
            drop = !vc || (mi && mi->getClass() && mi->getClass()->classID == cid);
        }
        if (drop) {
            ci = cids.erase(ci);
        } else {
            ++ci;
        }
    }
    // the bit stays; an object that no class vouches for any longer is read in full (getVouchedClassIdsIntern())
}

//! removes the description of the change that marked an object when it is destroyed (qore#9569)
static void qore_object_forget_governed_attach(const QoreObject* obj) noexcept;

qore_object_private::~qore_object_private() {
    if (write_gate.load(std::memory_order_acquire) & WG_VOUCHED) {
        QoreVouchedObjectTable& t = qore_vouched_objects();
        std::lock_guard<std::mutex> l(t.m);
        t.map.erase(this);
    }
    {
        // the context of a sandbox that the object was transferred to is referenced on its own
        QoreSandboxContext* owner = sandbox_owner.load(std::memory_order_relaxed);
        if (owner && owner != sandbox_provenance) {
            owner->deref();
        }
    }
    if (sandbox_provenance) {
        sandbox_provenance->deref();
    }
    if (hasGovernedAttach()) [[unlikely]] {
        qore_object_forget_governed_attach(obj);
    }
    if (builtin_origin) {
        builtin_origin->deref();
    }
    if (detached_creator) {
        detached_creator->deref();
    }
    //printd(5, "qore_object_private::~qore_object_private() this: %p obj: %p '%s' pgm: %p\n", this, obj, theclass ? theclass->getName() : "<n/a>", pgm);
    assert(!internal_data);
    assert(!data);
    assert(!privateData);
    assert(!rset.load(std::memory_order_relaxed));
    delete private_data_scans;
    if (QoreStringNode* h = unique_hash.load(std::memory_order_relaxed)) {
        h->deref();
    }
    // release the class pointer (handle) reference acquired in the constructor
    qore_class_private::derefClass(*const_cast<QoreClass*>(theclass), false, false, false);
    // release weak reference
    if (pgm) {
        pgm->depDeref();
    }
}

void qore_object_private::obliterateMembers(ExceptionSink* xsink) {
    QoreSafeVarRWWriteLocker sl(rml);
    if (in_destructor || status != OS_OK) {
        return;
    }

    // The caller retains ownership while recursive member references are released.
    invalidateIntern(sl, xsink);
}

void qore_object_private::invalidateIntern(QoreSafeVarRWWriteLocker& sl, ExceptionSink* xsink) {
    status = OS_DELETED;
    // detached with the lock held, as in doDeleteIntern()
    KeyList* pd = privateData;
    privateData = nullptr;
    QoreInternalDataSet* tid = internal_data;
    internal_data = nullptr;
    QoreHashNode* td = data;
    data = nullptr;
    if (!removeInvalidateRSetInternIfNotValid()) {
        // hand the held rsection over to cleanupInValidSet() (see its definition); nothing between here and its
        // rml.unlock() may throw or return (qore#9077, qore#9506)
        sl.stay_locked();
        cleanupInValidSet(xsink, pd, td, tid);
        return;
    }
    sl.unlock();

    cleanup(xsink, pd, td, tid);
}

void qore_object_private::cleanupInValidSet(ExceptionSink* xsink, KeyList* pd, QoreHashNode* td,
        QoreInternalDataSet* tid) {
    // called with the object's rsection held exclusively, handed over by the caller (stay_locked()): this function
    // owns the kept members and releases the rsection itself, so the caller never passes its locker to this
    // out-of-line function (which would put a stack-protector check and a larger frame on the hot deletion) and
    // never puts the kept members (an array) on its own frame either; the rsection is held continuously from the
    // caller through the set's invalidation and released here afterwards, so there is no release/retake window
    // (qore#9077, qore#9506)
    assert(rml.checkRSectionExclusive());
    RSetOrphans orphans;
    // the set is invalidated with the rsection still held, keeping its other members to recheck
    removeInvalidateRSetIntern(orphans);
    // release the rsection the caller handed over, before the members are released and the rest is rechecked
    rml.unlock();

    cleanup(xsink, pd, td, tid);
    // releasing the members need not dereference another member of the set that the deletion invalidated: one held
    // through a list or hash that a remaining member holds as well is not, and a cycle left with only references from
    // its own members would never be rechecked (see RSetOrphans)
    orphans.recheck(xsink);
}

#ifdef DEBUG
std::atomic<qore_object_private::dbg_cleanup_t> qore_object_private::dbg_cleanup_hook{nullptr};
std::atomic<qore_object_private::dbg_cleanup_t> qore_object_private::dbg_set_private_hook{nullptr};
std::atomic<qore_object_private::dbg_cleanup_t> qore_object_private::dbg_private_set_hook{nullptr};
#endif

void QoreInternalDataSet::releaseIntern(ExceptionSink* xsink) {
    forEach([xsink] (qore_classid_t, QoreHashNode* h) -> bool {
        qore_hash_private::clear(*h, xsink, true);
        h->deref(xsink);
        return false;
    });
    first = nullptr;
    delete more;
    more = nullptr;
}

QoreHashNode* QoreInternalDataSet::find(qore_classid_t id) const {
    if (!first) {
        return nullptr;
    }
    if (first_id == id) {
        return first;
    }
    if (more) {
        cdmap_t::const_iterator i = more->find(id);
        if (i != more->end()) {
            return i->second;
        }
    }
    return nullptr;
}

void QoreInternalDataSet::copyFrom(const QoreInternalDataSet& old) {
    assert(empty());
    old.forEach([this] (qore_classid_t id, QoreHashNode* h) -> bool {
        // a copy that cannot be added (an allocation failure) is released, and the exception goes on
        ExceptionSink xsink;
        ReferenceHolder<QoreHashNode> copy(h->copy(), &xsink);
#ifdef DEBUG
        // the copy holds the members of an object, as the original does
        qore_hash_private::get(**copy)->is_obj = true;
#endif
        insert(id, *copy);
        copy.release();
        return false;
    });
}

//! Does what the destructor does with one entry of the private data of an object whose destructor was not run
/** The work can take locks of sockets, controllers and the scan for recursive references, wake threads and release
    values: it is done with no lock held, and before the reference of the entry is released.  It has a sink of its own,
    as a destructor has: the exception that ended the constructor is pending in the caller's
*/
template <typename Release>
static void release_without_destructor(ExceptionSink* xsink, Release release) {
    ExceptionSink own;
    // a cancellation and a program interrupt are held back, as in the destructor of a builtin class
    QoreDestructorCancelHelper dch(false);
    try {
        release(&own);
    } catch (const std::bad_alloc&) {
        // the rest of the object is released all the same
        qore_raise_allocation_failure(&own, "the release of an object whose destructor was not run");
    }
    if (xsink) {
        xsink->assimilate(own);
    }
}

void KeyList::releaseWithoutDestructor(QoreObject* obj, ExceptionSink* xsink, const qore_classid_t* only) const {
    // the C++ poll operation that a controller continues for the object, if any: controllers take it from this entry
    // (see AsyncIoControllerPriv::submit()), which aliases the entry of the class that made it.  The pointer is only
    // compared here: an operation is used through the entry that owns it, as an alias can be left of one that another
    // class has given up.  It finds the operation of a module too, whose type the cast below may not recognize on a
    // platform that compares type information by its address
    keymap_t::const_iterator op_entry = keymap.find(CID_SOCKETPOLLOPERATIONBASE);
    const AbstractPrivateData* op_data = op_entry == keymap.end() ? nullptr : op_entry->second.first;
    for (const auto& i : keymap) {
        AbstractPrivateData* pd = i.second.first;
        if (i.second.second || !pd || (only && i.first != *only)) {
            continue;
        }
        // an object can have operations of more than one base class
        SocketPollOperationBase* op = pd == op_data
            ? static_cast<SocketPollOperationBase*>(pd)
            : dynamic_cast<SocketPollOperationBase*>(pd);
        if (op) {
            release_without_destructor(xsink, [obj, op] (ExceptionSink* own) {
                // in the order of the destructors; a second call for the same operation finds the work done
                qore_poll_op_release_members(obj, op, own);
                qore_socket_poll_op_object_deleted(op);
            });
        } else if (i.first == CID_ABSTRACTPOLLOPERATION) {
            // an operation implemented in Qore, which a controller has registered by its object; the object is still
            // referenced then, as the registration ends before the controller releases its reference, and nothing is
            // done for one that has ended or that is already marked (see qoreOpObjectDeleted())
            release_without_destructor(xsink, [obj] (ExceptionSink*) {
                qore_poll_op_qore_object_deleted(obj);
            });
        } else if (i.first == CID_SOCKET) {
            // threads that use the socket get their exception, and the connection is closed
            release_without_destructor(xsink, [obj, pd] (ExceptionSink* own) {
                qore_socket_object_ended(obj, static_cast<QoreSocketObject*>(pd), own);
            });
        } else if (i.first == CID_HTTPCLIENT) {
            release_without_destructor(xsink, [pd] (ExceptionSink* own) {
                qore_http_client_object_ops(static_cast<QoreHttpClientObject*>(pd)).cleanup(own);
            });
        }
        if (AbstractDestructorPrivateData* d = dynamic_cast<AbstractDestructorPrivateData*>(pd)) {
            release_without_destructor(xsink, [d] (ExceptionSink* own) {
                d->objectReleased(own);
            });
        }
    }
}

void qore_object_private::cleanup(ExceptionSink* xsink, KeyList* pd, QoreHashNode* td, QoreInternalDataSet* tid) {
    // the private data was detached from the object with its lock held, when the object was marked deleted: a thread
    // that takes the lock later finds none, also while it is freed here; what a constructor or a copy method gives the
    // object from now on is released with its last reference (see setPrivate())
    if (pd) {
        printd(5, "qore_object_private::cleanup() this: %p privateData: %p\n", this, pd);
        pd->derefAll(obj, xsink);
        delete pd;
#ifdef DEBUG
        if (dbg_cleanup_t hook = dbg_cleanup_hook.load(std::memory_order_acquire)) {
            hook(*obj);
        }
#endif
    }

    if (td) {
        qore_hash_private::clear(*td, xsink, true);
        td->deref(xsink);
    }

    if (tid) {
        tid->release(xsink);
        delete tid;
    }
}

void qore_object_private::incScanPrivateData() {
    AutoLocker lck(rlck);
    // a plain load and store, as rlck excludes other writers
    int n = scan_private_data.load(std::memory_order_relaxed) + 1;
    scan_private_data.store(n, std::memory_order_relaxed);
    if (n && !deferred_scan) {
        deferred_scan = true;
    }
}

void qore_object_private::decScanPrivateData() {
    AutoLocker lck(rlck);
    // a plain load and store, as rlck excludes other writers
    int n = scan_private_data.load(std::memory_order_relaxed);
    assert(n > 0);
    scan_private_data.store(n - 1, std::memory_order_relaxed);
}

void qore_object_private::addPrivateDataScan(qore_classid_t key) {
    AutoLocker lck(rlck);
    // the counts are changed last, so an allocation failure leaves them as they were
    if (!private_data_scans) {
        private_data_scans = new private_data_scan_list_t;
    }
    private_data_scan_list_t::iterator i = std::find_if(private_data_scans->begin(), private_data_scans->end(),
        [key](const std::pair<qore_classid_t, int>& e) { return e.first == key; });
    if (i == private_data_scans->end()) {
        private_data_scans->emplace_back(key, 1);
    } else {
        ++i->second;
    }
    // a plain load and store, as rlck excludes other writers; see incScanPrivateData()
    int n = scan_private_data.load(std::memory_order_relaxed) + 1;
    scan_private_data.store(n, std::memory_order_relaxed);
    if (!deferred_scan) {
        deferred_scan = true;
    }
}

void qore_object_private::removePrivateDataScan(qore_classid_t key) {
    AutoLocker lck(rlck);
    assert(private_data_scans);
    private_data_scan_list_t::iterator i = std::find_if(private_data_scans->begin(), private_data_scans->end(),
        [key](const std::pair<qore_classid_t, int>& e) { return e.first == key; });
    assert(i != private_data_scans->end());
    assert(i->second > 0);
    if (!--i->second) {
        private_data_scans->erase(i);
    }
    int n = scan_private_data.load(std::memory_order_relaxed);
    assert(n > 0);
    scan_private_data.store(n - 1, std::memory_order_relaxed);
}

int qore_object_private::copyData(ExceptionSink* xsink, const qore_object_private& old) {
    // copy public data from source object
    assert(!data);
    instantiated_type = old.instantiated_type;
    // a copy holds the state of the original: lent state stays lent state, whoever makes the copy (qore#7983)
    if (old.lent_state) {
        lent_state = true;
    }
    {
        // the public and the private:internal members are copied in the same lock of the source object, which another
        // thread can delete: its deletion takes the private:internal members in that lock (qore#6929)
        QoreSafeVarRWReadLocker sl(old.rml);
        if (old.status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, old.obj, old.theclass->getName());
            return -1;
        }
        data = old.data->copy();
#ifdef DEBUG
        data->priv->is_obj = true;
#endif
        // issue #3901: perform a shallow copy of internal members when executing a copy method
        if (old.internal_data) {
            std::unique_ptr<QoreInternalDataSet> id(new QoreInternalDataSet);
            id->copyFrom(*old.internal_data);
            internal_data = id.release();
        }
    }
    // copy obj_count from old object
    obj_count = old.obj_count;
    return 0;
}

typedef vector_map_t<const qore_class_private*, QoreListNode*> slicekeymap_t;

QoreHashNode* qore_object_private::getSlice(const QoreListNode* l, ExceptionSink* xsink) const {
    // local class only used in this function
    class SliceKeyMap : public slicekeymap_t {
    public:
        ~SliceKeyMap() {
            for (auto& i : *this) {
                i.second->deref(nullptr);
            }
        }
    };

    assert(xsink);
    // get the current class context; the public members only if the sandboxed read rule refuses the code the
    // non-public members of the object (qore#7033)
    const qore_class_private* class_ctx = getWholeObjectReadContext(runtime_get_class());
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx))
        class_ctx = nullptr;
    bool has_public_members = theclass->hasPublicMembersInHierarchy();

    // the keys can be converted; a copy is released after the object's lock (qore#9670)
    QoreWeakReadSnapshot<QoreListNode, qore_list_private> key_list(l, xsink);
    l = *key_list;

    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        return nullptr;
    }

    ReferenceHolder<QoreListNode> nl(new QoreListNode(autoTypeInfo), xsink);
    SliceKeyMap int_km;
    ReferenceHolder<QoreListNode> mgl(theclass->hasMemberGate() ? new QoreListNode(autoTypeInfo) : nullptr, xsink);
    // declared members held in external storage, which are read with their getters once the lock is released
    const qore_class_private* cls = qore_class_private::get(*theclass);
    ReferenceHolder<QoreListNode> acl(xsink);

    ConstListIterator li(l);
    while (li.next()) {
        QoreStringValueHelper key(li.getValue(), QCS_DEFAULT, xsink);
        if (*xsink)
            return nullptr;
        // a member name with a NUL character cannot be a key
        if (QoreHashNode::checkKey(key->c_str(), key->size(), xsink)) {
            return nullptr;
        }

        const qore_class_private* member_class_ctx = nullptr;
        int rc = checkMemberAccessIntern(key->c_str(), has_public_members, class_ctx, member_class_ctx);
        if (!rc && cls->findAccessorMember(key->c_str())) {
            if (!acl) {
                acl = new QoreListNode(autoTypeInfo);
            }
            acl->push(new QoreStringNode(*key), nullptr);
        } else if (!rc) {
            if (member_class_ctx) {
                const QoreHashNode* odata = getInternalData(member_class_ctx);
                bool exists = false;
                if (odata)
                    odata->getKeyValueExistence(key->c_str(), exists);
                if (exists) {
                    SliceKeyMap::iterator i = int_km.find(member_class_ctx);
                    if (i == int_km.end()) {
                        i = int_km.insert(SliceKeyMap::value_type(member_class_ctx,
                            new QoreListNode(autoTypeInfo))).first;
                    }
                    i->second->push(new QoreStringNode(*key), nullptr);
                } else if (mgl) {
                    mgl->push(new QoreStringNode(*key), nullptr);
                }
            } else {
                bool exists = false;
                data->getKeyValueExistence(key->c_str(), exists, xsink);
                if (*xsink)
                    return nullptr;
                if (exists)
                    nl->push(new QoreStringNode(*key), nullptr);
                else if (mgl)
                    mgl->push(new QoreStringNode(*key), nullptr);
            }
        } else {
            if (mgl) {
                mgl->push(new QoreStringNode(*key), nullptr);
            } else if (rc == QOA_PUB_ERROR) {
                doPublicException(key->c_str(), xsink);
                return nullptr;
            } else {
                doPrivateException(key->c_str(), xsink);
                return nullptr;
            }
        }
    }

    ReferenceHolder<QoreHashNode> rv(qore_hash_private::get(data)->getSlice(*nl, xsink), xsink);
    if (*xsink)
        return nullptr;
    // get internal members for each internal class
    for (auto& i : int_km) {
        const QoreHashNode* odata = getInternalData(i.first);
        if (!odata) {
            continue;
        }

        ConstListIterator li(i.second);
        while (li.next()) {
            QoreStringValueHelper key(li.getValue());
            const char* k = key->c_str();
            bool exists;
            QoreValue v = odata->getKeyValueExistence(k, exists);
            if (!exists) {
                continue;
            }
            rv->setKeyValue(k, v.refSelf(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    if ((mgl && !mgl->empty()) || acl) {
        // unlock the lock before running the getters of members held in external storage and the memberGate()
        // method for each member in the member gate list (mgl)
        sl.unlock();
    }

    if (acl) {
        ConstListIterator acli(*acl);
        while (acli.next()) {
            QoreStringValueHelper k(acli.getValue());
            const QoreMemberInfo* ami = cls->findAccessorMember(k->c_str());
            assert(ami);
            ValueHolder n(cls->evalMemberAccessorGet(obj, k->c_str(), *ami, xsink), xsink);
            if (*xsink) {
                return nullptr;
            }
            rv->setKeyValue(k->c_str(), n.release(), xsink);
            if (*xsink) {
                return nullptr;
            }
        }
    }

    if (mgl && !mgl->empty()) {
        ConstListIterator mgli(*mgl);
        while (mgli.next()) {
            QoreStringValueHelper k(mgli.getValue());
            ValueHolder n(qore_class_private::get(*theclass)->evalMemberGate(obj, k->c_str(), xsink), xsink);
            if (*xsink) {
                return nullptr;
            }
            rv->setKeyValue(k->c_str(), n.release(), xsink);
        }
    }
    return rv.release();
}

// must be called in the object write lock
QoreHashNode* qore_object_private::getCreateInternalData(const qore_class_private* class_ctx) {
    if (internal_data) {
        if (QoreHashNode* id = internal_data->find(class_ctx->classID)) {
            return id;
        }
    }

    // the first class context needs no map (qore#6929); a hash that cannot be added is released
    ReferenceHolder<QoreHashNode> id(new QoreHashNode(autoTypeInfo), nullptr);
#ifdef DEBUG
    qore_hash_private::get(**id)->is_obj = true;
#endif
    if (!internal_data) {
        // the set is created with its first hash, so that the object never holds an empty set
        std::unique_ptr<QoreInternalDataSet> set(new QoreInternalDataSet);
        set->insert(class_ctx->classID, *id);
        internal_data = set.release();
    } else {
        internal_data->insert(class_ctx->classID, *id);
    }
    return id.release();
}

// inline in its callers, all in this file, which are the paths of a member access (issue #6760)
QORE_INTERN_ALWAYS_INLINE int qore_object_private::checkMemberAccess(const char* mem,
        const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx) const {
    return checkMemberAccess(mem, strlen(mem), class_ctx, member_class_ctx);
}

QORE_INTERN_ALWAYS_INLINE int qore_object_private::checkMemberAccess(const char* mem, size_t len,
        const qore_class_private* class_ctx, const qore_class_private*& member_class_ctx) const {
    assert(!member_class_ctx);

    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    const QoreMemberInfo* info = theclass_priv->runtimeGetMemberInfo(mem, len, class_ctx);
    if (!info) {
        return theclass->hasPublicMembersInHierarchy() ? QOA_PUB_ERROR : QOA_OK;
    }
    member_class_ctx = info->getClassContext(class_ctx);
    // the member's access in the class context, also through a class inherited with private:internal (issue #6640)
    return theclass_priv->runtimeCheckMemberAccess(info, class_ctx) ? QOA_OK : QOA_PRIV_ERROR;
}

// returns true if a lock error has occurred and the transaction should be aborted or restarted; the rsection lock is
// held when this function is called
bool qore_object_private::scanMembersIntern(RSetHelper& rsh, QoreHashNode* odata) {
    // a scan that changes nothing holds the rsection in shared mode; either mode keeps the members stable
    assert(rml.checkRSectionHeld());

    // A scan initiated elsewhere must follow this object's edges even if it has real references.
    // Otherwise a shared container can hide its live owner from the cycle. The r-section protects the
    // traversal and the owner's external references prevent collection of the completed recursive set.

    HashIterator hi(odata);
    while (hi.next()) {
        QoreValue v = hi.get();
#ifdef DEBUG
        if (v.hasNode() && needs_scan(v.getInternalNode())) {
            printd(QRO_LVL, "qore_object_private::scanMembersIntern() search %p '%s' key '%s' %p (%s)\n", this,
                theclass->getName(), hi.getKey(), v.getInternalNode(), v.getTypeName());
        }
#endif
        // an opaque reference ('@=') is not an edge the collector may follow
        if (v.hasNode() && !v.isOpaque() && scanCheck(rsh, v.getInternalNode())) {
            return true;
        }
    }

    return false;
}

// returns true if a lock error has occurred and the transaction should be aborted or restarted; the rsection lock is
// held when this function is called
bool qore_object_private::scanMembers(RSetHelper& rsh) {
    if (getScanCount()) {
        if (scanMembersIntern(rsh, data)) {
            return true;
        }
        // scan internal members
        if (internal_data && internal_data->forEach([this, &rsh] (qore_classid_t, QoreHashNode* h) -> bool {
                return scanMembersIntern(rsh, h);
            })) {
            return true;
        }
    }

    if (scan_private_data.load(std::memory_order_relaxed)) {
        // Each probe below looks for private data that most scanned objects do not have, so the lookups must
        // not raise exceptions: see getScanPrivateData().  The sink only receives private data dereferences, and
        // is cleared on every exit, as before, so the scan never reports them.
        ExceptionSink xsink;
        ON_BLOCK_EXIT_OBJ(xsink, &ExceptionSink::clear);
        // the containers of private data can change after their locks are released, so the scan keeps their values
        RSetHeldEdgeHelper held(rsh);
        // the containers' locks are only tried: one found held makes a scan due at this object again
        // (RSetHelper::containerContended()), and a dereference made meanwhile finds the try counted; see
        // RObject::private_scan_tries
        PrivateScanTryHelper try_helper(*this);
        printd(5, "qore_object_private::checkIntern() scanning internals of object of class '%s'\n",
            theclass->getName());
        {
            // issue #3101: check Queue entries for cycles
            ReferenceHolder<Queue> q(reinterpret_cast<Queue*>(getScanPrivateData(CID_QUEUE)), &xsink);
            if (*q && qore_queue_private::get(**q)->scanMembers(*this, rsh)) {
                return true;
            }
        }
        {
            // issue #5028: check TreeMap entries for cycles
            ReferenceHolder<TreeMapData> tm(static_cast<TreeMapData*>(getScanPrivateData(CID_TREEMAP)), &xsink);
            if (*tm && tm->scanMembers(*this, rsh)) {
                return true;
            }
        }
        {
            // HTTP/2 client poll op — scan stream_queues and
            // pending_stream_registrations for ref'd queue_obj / notifier_obj
            // QoreObject pointers that live in C++ containers invisible to
            // the normal data/cdmap walk.  See design/dgc.md Pattern B.
            // the reference can be the last one if the object is deleted meanwhile: its release, which runs the
            // operation's cleanup, is not made in the scan
            QorePollOpOffThreadRef<Http2ClientPollOperationPriv> h2pop(
                reinterpret_cast<Http2ClientPollOperationPriv*>(
                    getScanPrivateData(CID_HTTP2CLIENTPOLLOPERATIONBASE)));
            if (*h2pop && (*h2pop)->scanMembers(*this, rsh)) {
                return true;
            }
        }
        // DelegatingPollOperation — scan inner_obj, counter_obj,
        // on_complete_code held as raw C++ pointers in the priv.
        // See design/dgc.md Pattern B.
        if (qore_delegating_poll_op_scan_members(getScanPrivateData(CID_DELEGATINGPOLLOPERATION), *this, rsh,
                &xsink)) {
            return true;
        }
        // qore#6839: a SocketPollOperation keeps a strong reference to its socket with the operation, where a member
        // held it before
        if (qore_socket_poll_op_scan_members(getScanPrivateData(CID_SOCKETPOLLOPERATION), *this, rsh)) {
            return true;
        }
        {
            // issue #5590: a Program's thread initialization code and thread entry and exit handlers
            ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(getScanPrivateData(CID_PROGRAM)), &xsink);
            if (*pgm && qore_program_private::get(**pgm)->scanMembers(*this, rsh)) {
                return true;
            }
        }
        // the private data registered with QoreObject::addPrivateDataScan(); see AbstractScannablePrivateData
        if (scanRegisteredPrivateData(rsh, xsink)) {
            return true;
        }
    }

    return false;
}

bool qore_object_private::scanRegisteredPrivateData(RSetHelper& rsh, ExceptionSink& xsink) {
    // The class IDs are copied, as rlck is not held while the private data is scanned: the scan of a value can
    // need it.  A registration made after the copy has marked the edges it added (see
    // QoreObject::privateDataValueStored()), so the scan can miss it, but each private data is reported once.
    std::vector<qore_classid_t> keys;
    {
        AutoLocker lck(rlck);
        if (!private_data_scans) {
            return false;
        }
        keys.reserve(private_data_scans->size());
        for (const std::pair<qore_classid_t, int>& i : *private_data_scans) {
            keys.push_back(i.first);
        }
    }

    for (qore_classid_t key : keys) {
        // the registered class ID is one whose private data derives from AbstractScannablePrivateData
        ReferenceHolder<AbstractScannablePrivateData> pd(
            static_cast<AbstractScannablePrivateData*>(getScanPrivateData(key)), &xsink);
        if (!*pd) {
            continue;
        }
        QorePrivateDataScanner scanner(*this, rsh);
        if (pd->scanValues(scanner)) {
            return true;
        }
    }

    return false;
}

int qore_object_private::getMemberValuesForCheck(std::vector<QoreValue>& values,
        std::vector<std::pair<qore_classid_t, AbstractPrivateData*>>* private_data, bool try_lock,
        std::vector<std::string>* names, const qore_vouched_class_ids_t* skip_cids, bool* shared_at_read) const {
    // the members cannot be read consistently while the current thread changes them or holds the object's recursive
    // section (and the read lock would wait for the thread itself): fails closed
    int tid = q_gettid();
    if (rml.hasWriteLock(tid) || rml.hasRSectionLock(tid)) {
        return QRMV_SELF_LOCKED;
    }
    // a walk made while the thread holds the lock of another object takes no lock that it would wait for (qore#7882)
    QoreVarRWLock& lock = const_cast<RSectionLock&>(rml);
    struct TryReadLock {
        QoreVarRWLock* l = nullptr;
        ~TryReadLock() {
            if (l) {
                l->unlock();
            }
        }
    } try_held;
    if (try_lock) {
        if (qore_var_rwlock_ops(&lock).tryrdlock()) {
            return QRMV_BUSY;
        }
        try_held.l = &lock;
    }
    QoreSafeVarRWReadLocker sl(lock, !try_lock);
    // read with the lock held: a change made after the lock is released is a change of a shared object, which raises
    // the publication generation (noteSharedChange(), qore#8992)
    if (shared_at_read) {
        *shared_at_read = write_gate.load(std::memory_order_seq_cst) & WG_SHARED;
    }
    if (status == OS_DELETED) {
        return 0;
    }
    try {
        // each value is referenced once it is in the vector, so that the caller releases every value given
        auto add = [&values, names](const QoreHashNode* h) {
            ConstHashIterator hi(h);
            while (hi.next()) {
                // the name first, so that a failed allocation leaves no value unnamed
                if (names) {
                    names->push_back(hi.getKey());
                }
                values.push_back(hi.get());
                values.back().ref();
            }
        };
        if (data) {
            if (!skip_cids) {
                add(data);
            } else {
                // the members that the vouching class declares are not given (qore#8992); a member that no class
                // declares, or that another class declares, is; the member map is searched for each member, which costs
                // only for vouched objects, and only in the checks of published values
                const qore_class_private* cls = qore_class_private::get(*theclass);
                ConstHashIterator hi(data);
                while (hi.next()) {
                    const QoreMemberInfo* mi = cls->members.find(hi.getKey());
                    if (mi && mi->getClass() && std::find(skip_cids->begin(), skip_cids->end(),
                            mi->getClass()->classID) != skip_cids->end()) {
                        continue;
                    }
                    if (names) {
                        names->push_back(hi.getKey());
                    }
                    values.push_back(hi.get());
                    values.back().ref();
                }
            }
        }
        // the private:internal members of each class, in the set's first context and its map (qore#6929); those that a
        // vouching class declares are not given (qore#8992): the storage of a class also holds the members of the base
        // classes that it inherits with private:internal access (qore#6402), so each member is decided by the class
        // that declares it, which its entry in the member map of the storage's class gives
        if (internal_data) {
            internal_data->forEach([&add, &values, names, skip_cids, this](qore_classid_t cid, const QoreHashNode* h)
                    -> bool {
                const QoreClass* sc = skip_cids ? theclass->getClass(cid) : nullptr;
                if (!sc) {
                    add(h);
                    return false;
                }
                const qore_class_private* scp = qore_class_private::get(*sc);
                ConstHashIterator hi(h);
                while (hi.next()) {
                    const QoreMemberInfo* mi = scp->members.find(hi.getKey());
                    if (mi && mi->getClass() && std::find(skip_cids->begin(), skip_cids->end(),
                            mi->getClass()->classID) != skip_cids->end()) {
                        continue;
                    }
                    if (names) {
                        names->push_back(hi.getKey());
                    }
                    values.push_back(hi.get());
                    values.back().ref();
                }
                return false;
            });
        }
        if (private_data && privateData) {
            privateData->getReferencedEntries(*private_data);
        }
    } catch (std::bad_alloc&) {
        return QRMV_NO_MEMORY;
    }
    return 0;
}

QoreHashNode* qore_object_private::copyData(ExceptionSink* xsink, bool throw_exception) const {
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        if (throw_exception) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        }
        return nullptr;
    }

    return data->copy();
}

static bool qore_object_runtime_member_visible(const qore_class_private* theclass_priv,
        const qore_class_private* class_ctx, const char* key);

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void qore_object_private::mergeImpl(qore_object_private& o, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy, uint8_t checked_state, bool walk) {
    // a constant of the whole process gets no member from any code (qore#6749)
    if (checkProcessConstantWrite(nullptr, xsink)) {
        return;
    }
    // saves source data to merge
    ReferenceHolder<QoreHashNode> new_data(xsink);

    // get the current class context for possible internal data
    const qore_class_private* reader_ctx = runtime_get_class();
    const qore_class_private* class_ctx = reader_ctx;
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        class_ctx = nullptr;
    }

    // the members of the source object that the calling code may read, as by the other reads of a whole object
    // (qore#7657): every member for the code of the source object's class, those that it can use for a class context
    // with private access to the source object's class, the public members otherwise; the public members only also if
    // the sandboxed read rule refuses the code the non-public members of the source object (qore#7033), which is
    // decided before the source object's lock is taken
    const qore_class_private* src_ctx = reader_ctx;
    if (src_ctx && (!qore_class_private::runtimeCheckPrivateClassAccess(*o.theclass, src_ctx)
            || o.sandboxedReaderDenied(src_ctx))) {
        src_ctx = nullptr;
    }

    // saves internal source data to merge
    ReferenceHolder<QoreHashNode> new_internal_data(xsink);

    {
        QoreSafeVarRWReadLocker sl(o.rml);

        // the source object's status: a deleted object has no member hash (qore#7055)
        if (o.status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, o.obj, o.theclass->getName());
            return;
        }

        if (!o.data->empty()) {
            const qore_class_private* src_priv = qore_class_private::get(*o.theclass);
            // every member for the source object's class, unless sandboxed code declared it with a parent class that
            // trusted code declared, whose private members it cannot use (qore#6843)
            if (src_ctx == src_priv && !src_priv->sandbox_private_members) {
                new_data = o.data->copy();
            } else {
                new_data = new QoreHashNode(autoTypeInfo);
                ConstHashIterator hi(o.data);
                while (hi.next()) {
                    if (src_ctx ? qore_object_runtime_member_visible(src_priv, src_ctx, hi.getKey())
                            : !o.theclass->isPrivateMember(hi.getKey())) {
                        // not possible for an exception to happen here
                        qore_hash_private::get(**new_data)->setKeyValueIntern(hi.getKey(), hi.getReferenced());
                    }
                }
            }
        }

        if (class_ctx && src_ctx) {
            if (QoreHashNode* id = o.internal_data ? o.internal_data->find(class_ctx->classID) : nullptr) {
                // see if the current object supports this class's data: the class itself, by identity (qore#7036)
                ClassAccess access;
                if (theclass->priv->getAccessClass(*class_ctx, access)) {
                    new_internal_data = id->copy();
                }
            }
        }
    }

    bool check_recursive = false;

    // sandboxed code gives no undeclared member to a foreign builtin object (qore#6749)
    if (new_data && checkForeignBuiltinMemberWrite(nullptr, *new_data, class_ctx, xsink)) {
        return;
    }

    // the values for members held in external storage are written with their setters, without the object lock
    ReferenceHolder<QoreHashNode> ext(xsink);
    if (new_data) {
        takeAccessorMembersForMerge(*new_data, ext);
    }

    // an iterator that the type of its member makes a list of is read before the object's lock is taken (qore#9672)
    if (new_data && !vl && !QoreTypeInfo::storeValuesArePlain(**new_data)) {
        const QoreHashNode* h = *new_data;
        ReferenceHolder<QoreHashNode> converted(xsink);
        if (mergeConvertIterators<Lexical>(h, converted, class_ctx, xsink, policy)) {
            return;
        }
        if (converted) {
            new_data = converted.release();
        }
    }

    // the reference elements of the values are bound before the object's lock is taken (qore#7391)
    QoreReferenceBindPairList bound;
    if (new_data && !new_data->empty() && mergeBindReferences<Lexical>(*new_data, class_ctx, vl, bound, xsink,
            policy)) {
        bound.release(xsink);
        return;
    }

    if ((new_data && !new_data->empty()) || new_internal_data) {
        // the sandboxed write rule looks up the sandboxes of the thread: decided before the lock is taken (qore#6842)
        SandboxWrite sandbox_write = sandboxedWriterDenied(class_ctx) ? SW_DENIED : SW_ALLOWED;

        // host code merging into a registered object: the whole graph of what it merges is marked before the
        // object's lock is taken (qore#7882); a merge into an object that a registration accepted since the test before
        // the lock is walked once the lock is released again, and the merge then decided again
        for (;;) {
            if (walk) [[unlikely]] {
                // a deleted object is refused before anything is marked
                if (status.load(std::memory_order_acquire) == OS_DELETED) {
                    bound.release(xsink);
                    qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
                    return;
                }
                // never with a lock of the lvalue held (see the merge of a hash)
                if (qore_auto_vlock_ops(&vl).getRWL()) {
                    bound.release(xsink);
                    QoreRegisteredMarkFailure fail;
                    fail.reason = QRMR_LVALUE_LOCKED;
                    qore_registered_raise_mark_error(fail, "merge members into", theclass->getName(), xsink);
                    return;
                }
                // the values are walked as they are stored, not the originals, which the object does not hold
                // (qore#9599)
                for (ReferenceHolder<QoreHashNode>* rh : {&new_data, &new_internal_data}) {
                    const QoreHashNode* nh = **rh;
                    if (!nh) {
                        continue;
                    }
                    if (prepareMergeOperand(nh, sdh, xsink)) {
                        bound.release(xsink);
                        return;
                    }
                    if (nh != **rh) {
                        *rh = nh->hashRefSelf();
                    }
                }
                QoreValue vals[2] = {QoreValue(*new_data), QoreValue(*new_internal_data)};
                if (qore_registered_mark_before_store(vals, 2, false, "merge members into", theclass->getName(),
                        xsink, QoreRegisteredStoreTarget(this))) {
                    bound.release(xsink);
                    return;
                }
                checked_state = getShareBits();
                // code that the walk ran can have compared the watches of a watched member before the merge
                noteWatchedWriteAfterWalk();
            }
#ifdef DEBUG
            // a test runs code here, after the merge decided whether the object is shared or registered, and before it
            // takes the object's lock (qore#7882)
            bool hook_ran = qore_dbg_run_registration_mark_hook(xsink);
            if (*xsink) {
                bound.release(xsink);
                return;
            }
            // the hook's code can have compared the watches of a watched member before the merge; only when it ran,
            // so that a debug build notes no write that a release build does not
            if (hook_ran) {
                noteWatchedWriteAfterWalk();
            }
#endif
            QoreAutoVarRWWriteLocker al(rml);

            if (status == OS_DELETED) {
                qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
                return;
            }
            // shared or registered since the check before the lock (qore#7882): also an object that was shared then
            // and is registered now
            if (getShareBits() & ~checked_state) [[unlikely]] {
                int rc = checkSharedSinceUnlocked("merge members into", xsink);
                if (rc < 0) {
                    return;
                }
                if (rc > 0 && !walk) {
                    // walked with the lock released
                    walk = true;
                    continue;
                }
            }

            mergeInternImpl<Lexical>(xsink, *new_data, check_recursive, class_ctx, sdh, *new_internal_data, policy,
                sandbox_write, &bound);
            // with the lock held, also after a merge that stopped partway (qore#8992)
            noteSharedChange(nullptr, [class_ctx]() { return class_ctx; });
            break;
        }
    } else if (raiseIfDeleted(vl, xsink)) {
        // a merge into a deleted object raises also when there is nothing to merge (qore#7055)
        return;
    }

    if (check_recursive) {
        // see RObject::edgesAdded()
        edgesAdded();
        RSetHelper orsh(*this, xsink);
    }

    if (ext && !*xsink) {
        mergeAccessorMembersImpl<Lexical>(*ext, class_ctx, vl, xsink, policy);
    }
}

int qore_object_private::checkObjectMergeChange(AutoVLock* vl, ExceptionSink* xsink) const {
    // the members of the other object are not compared with those of a lent object: code that does not own it merges
    // their values with a hash (qore#9701)
    if (lentRuleApplies(nullptr)) {
        raiseLentChangeError("merge the members of an object into", nullptr, xsink);
        return -1;
    }
    // the members of a shared object cannot be changed by sandboxed code (qore#6843); the merge into a watched object
    // is noted with the lock of the lvalue (qore#5565)
    if (checkSharedChange(nullptr, xsink, false, vl)) {
        return -1;
    }
    // host code: what it merges into a registered object is marked (qore#7882); not in an update scope, as for the
    // other changes made there
    if (isRegistered() && !registeredCallerDecision()) {
        return 1;
    }
    return 0;
}

void qore_object_private::merge(qore_object_private& o, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink) {
    uint8_t gate = write_gate.load(std::memory_order_acquire);
    uint8_t checked_state = gate & WG_SHARE_BITS;
    if (gate & WG_MEMBER_WRITE) [[unlikely]] {
        int rc = checkObjectMergeChange(&vl, xsink);
        if (rc < 0) {
            return;
        }
        // host code merging into a registered object: what it merges is marked before it is stored (qore#7882)
        mergeImpl<false>(o, vl, sdh, xsink, {}, checked_state, rc > 0);
        return;
    }
    mergeImpl<false>(o, vl, sdh, xsink, {}, checked_state);
}

void qore_object_private::merge(qore_object_private& o, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    uint8_t gate = write_gate.load(std::memory_order_acquire);
    uint8_t checked_state = gate & WG_SHARE_BITS;
    if (gate & WG_MEMBER_WRITE) [[unlikely]] {
        int rc = checkObjectMergeChange(&vl, xsink);
        if (rc < 0) {
            return;
        }
        // host code merging into a registered object: what it merges is marked before it is stored (qore#7882)
        mergeImpl<true>(o, vl, sdh, xsink, policy, checked_state, rc > 0);
        return;
    }
    mergeImpl<true>(o, vl, sdh, xsink, policy, checked_state);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void qore_object_private::mergeImpl(const QoreHashNode* h, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy, uint8_t checked_state, bool walk, uint8_t prepared_state) {
    // the members are read more than once; the copy is released after the locks (qore#9670)
    if (QoreHashNode* copy = qore_hash_private::get(*h)->copyIfDesignated()) [[unlikely]] {
        ReferenceHolder<QoreHashNode> holder(copy, xsink);
        // std::bad_alloc
        sdh.add(copy);
        h = holder.release();
    }
    // a constant of the whole process gets no member from any code (qore#6749)
    if (!h->empty() && checkMemberWrite(nullptr, h, runtime_get_class(), xsink)) {
        return;
    }
    bool check_recursive = false;

    // the values for members held in external storage are written with their setters, without the object lock
    ReferenceHolder<QoreHashNode> rest(xsink);
    ReferenceHolder<QoreHashNode> ext(xsink);
    if (qore_class_private::get(*theclass)->mayHaveMemberAccessors() && !h->empty()) {
        rest = h->copy();
        takeAccessorMembersForMerge(*rest, ext);
        h = *rest;
    }

    // the values with the iterators converted, or none
    ReferenceHolder<QoreHashNode> converted(xsink);
    // the reference elements of the values, bound before the object's lock is taken (qore#7391)
    QoreReferenceBindPairList bound;
    if (!h->empty()) {
        // get the current class context for possible internal data
        const qore_class_private* class_ctx = runtime_get_class();
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
            class_ctx = nullptr;
        }
        // the sandboxed write rule looks up the sandboxes of the thread: decided before the lock is taken (qore#6842)
        SandboxWrite sandbox_write = sandboxedWriterDenied(class_ctx) ? SW_DENIED : SW_ALLOWED;

        // an iterator that the type of its member makes a list of is read before the object's lock is taken (qore#9672)
        if (!vl && !QoreTypeInfo::storeValuesArePlain(*h)
                && mergeConvertIterators<Lexical>(h, converted, class_ctx, xsink, policy)) {
            return;
        }
        // the lists made of the iterators are prepared as the other values were: what is checked is what is stored
        // (qore#9701)
        if (*converted && prepared_state && prepareMergeOperand(h, sdh, xsink)) [[unlikely]] {
            return;
        }

        if (mergeBindReferences<Lexical>(h, class_ctx, vl, bound, xsink, policy)) {
            bound.release(xsink);
            return;
        }

        // trusted (governed) code merging into a registered object: the values are checked against the members that
        // they replace once, with the write lock under which the merge is made, so that no member changes in between
        // (qore#7882)
        bool governed_check = !walk && (checked_state & WG_REGISTERED) && registeredCallerDecision() == 1;
        // code that does not own a lent object: its public members are checked in the same way (qore#9701)
        bool lent_check = (checked_state & WG_MORE_RULES) && lentRuleApplies(nullptr);

        // host code merging into a registered object: the whole graph of what it merges is marked before the
        // object's lock is taken (qore#7882); the values for members held in external storage are marked by their
        // setters; a merge into an object that a registration accepted since the test before the lock is walked once
        // the lock is released again, and the merge then decided again
        for (;;) {
            if (walk) [[unlikely]] {
                // a deleted object is refused before anything is marked
                if (status.load(std::memory_order_acquire) == OS_DELETED) {
                    bound.release(xsink);
                    qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
                    return;
                }
                // the walk keeps and releases the values that it reads, and a release can run a destructor: it never
                // runs with a lock of the lvalue held.  The lvalue paths release their locks before they merge into a
                // registered object (see plusEqualsWeakObject() and doPlusEqualsOnLValueImpl()), so this is reached
                // only by an object that a registration accepted after that test and before the merge's own:
                // refused, and the merge can be made again (fails closed; not an assertion, as a registration in
                // another thread reaches it)
                if (qore_auto_vlock_ops(&vl).getRWL()) {
                    bound.release(xsink);
                    QoreRegisteredMarkFailure fail;
                    fail.reason = QRMR_LVALUE_LOCKED;
                    qore_registered_raise_mark_error(fail, "merge members into", theclass->getName(), xsink);
                    return;
                }
                // the values are walked as they are stored (qore#9599); merge() prepared them already, if the object
                // was registered then
                if (prepareMergeOperand(h, sdh, xsink)) {
                    bound.release(xsink);
                    return;
                }
                QoreValue v(const_cast<QoreHashNode*>(h));
                if (qore_registered_mark_before_store(&v, 1, false, "merge members into", theclass->getName(), xsink,
                        QoreRegisteredStoreTarget(this))) {
                    bound.release(xsink);
                    return;
                }
                checked_state = getShareBits();
                // code that the walk ran can have compared the watches of a watched member before the merge
                noteWatchedWriteAfterWalk();
            }
#ifdef DEBUG
            // a test runs code here, after the merge decided whether the object is shared or registered, and before it
            // takes the object's lock (qore#7882)
            bool hook_ran = qore_dbg_run_registration_mark_hook(xsink);
            if (*xsink) {
                bound.release(xsink);
                return;
            }
            // the hook's code can have compared the watches of a watched member before the merge; only when it ran,
            // so that a debug build notes no write that a release build does not
            if (hook_ran) {
                noteWatchedWriteAfterWalk();
            }
#endif
            QoreAutoVarRWWriteLocker al(rml);

            if (status == OS_DELETED) {
                qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
                return;
            }
            // shared or registered since the check before the lock (qore#7882): also an object that was shared then
            // and is registered now
            if (getShareBits() & ~checked_state) [[unlikely]] {
                int rc = checkSharedSinceUnlocked("merge members into", xsink);
                if (rc < 0) {
                    return;
                }
                if (rc > 0 && !walk) {
                    // walked with the lock released
                    walk = true;
                    continue;
                }
            }
            if (governed_check) [[unlikely]] {
                std::string desc;
                int rc = registeredMergeValuesCheck(h, desc, xsink, class_ctx, sandbox_write);
                if (rc) {
                    // -2: a limit of the caller's sandbox or a cancellation stopped the check (raised)
                    if (rc == -1) {
                        raiseRegisteredChangeError("merge members into", desc.c_str(), xsink);
                    }
                    return;
                }
            }
            if (lent_check) [[unlikely]] {
                std::string desc;
                int rc = registeredMergeValuesCheck(h, desc, xsink, class_ctx, sandbox_write, &sdh);
                if (rc) {
                    // -2: a limit of the caller's sandbox or a cancellation stopped the check (raised)
                    if (rc == -1) {
                        raiseLentChangeError("merge members into", desc.c_str(), xsink);
                    }
                    return;
                }
            }

            mergeInternImpl<Lexical>(xsink, h, check_recursive, class_ctx, sdh, nullptr, policy, sandbox_write,
                &bound, prepared_state);
            // with the lock held, also after a merge that stopped partway (qore#8992)
            noteSharedChange(nullptr, [class_ctx]() { return class_ctx; });
            break;
        }
    } else if (raiseIfDeleted(vl, xsink)) {
        // a merge into a deleted object raises also when there is nothing to merge (qore#7055)
        return;
    }

    if (check_recursive) {
        // see RObject::edgesAdded()
        edgesAdded();
        RSetHelper orsh(*this, xsink);
    }

    if (ext && !*xsink) {
        // get the current class context for the access check of the members held in external storage
        const qore_class_private* class_ctx = runtime_get_class();
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
            class_ctx = nullptr;
        }
        mergeAccessorMembersImpl<Lexical>(*ext, class_ctx, vl, xsink, policy);
    }
}

int qore_object_private::checkSharedMergeChange(const QoreHashNode* h, ExceptionSink* xsink) const {
    // a member of a lent object held in external storage or by a member write gate: as below for a registered object
    if (lentRuleApplies(nullptr)) {
        if (const char* mem = findExternalMergeMember(h)) {
            std::string what = "merge member '";
            what += mem;
            what += "' held in external storage into";
            raiseLentChangeError(what.c_str(), nullptr, xsink);
            return -1;
        }
    }
    int decision;
    if (!isRegistered()) {
        if (isShared() && checkSharedRuleIntern(nullptr, xsink, false)) {
            return -1;
        }
        return 0;
    } else {
        // the values merged into an object that a process-wide registration accepted are checked as the values of
        // member writes (qore#7882)
        decision = registeredCallerDecision();
        if (decision == 2) {
            return 0;
        }
        if (decision < 0) {
            raiseRegisteredChangeError("merge members into", nullptr, xsink);
            return -1;
        }
        if (!decision) {
            // the objects that host code merges are marked by the merge before it stores them
            return 1;
        }
        // trusted (governed) code: an object whose contents are still to be read is not read for the merge; the
        // values that it merges and the members that they replace are checked with its lock held (qore#8153)
    }
    // a member held in external storage or by a member write gate: the value that the merge replaces is the
    // setter's, which is not known here; fails closed (qore#7882)
    if (const char* mem = findExternalMergeMember(h)) {
        std::string what = "merge member '";
        what += mem;
        what += "' held in external storage into";
        raiseRegisteredChangeError(what.c_str(), nullptr, xsink);
        return -1;
    }
    // trusted (governed) code: each value replaces the current value of its member, which it must not detach an
    // object or code from: checked once, with the object's write lock held, under which the merge is made (see
    // mergeImpl()), as another thread can change a member before then
    return 0;
}

//! marks the pinned lists and hashes of \a v, which governed code or a merge stores in a registered object (in a
//! member or in its private data), as part of its graph: a write through a weak reference to one applies the rule of
//! its owner (qore#8936); reads no object; returns -1 with the exception raised if they cannot be marked, before
//! anything is stored
static int qore_registered_mark_stored_pinned(const QoreValue& v, ExceptionSink* xsink) {
    try {
        qore_weak_target_mark_pinned_graph(v);
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the check of a value for a registered object");
        return -1;
    }
    return 0;
}

const char* qore_object_private::findExternalMergeMember(const QoreHashNode* h) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (cls->mayHaveMemberAccessors() || cls->member_write_gate) {
        ConstHashIterator hi(h);
        while (hi.next()) {
            if (cls->findAccessorMember(hi.getKey())
                    || (cls->member_write_gate && !cls->members.find(hi.getKey()))) {
                return hi.getKey();
            }
        }
    }
    return nullptr;
}

int qore_object_private::registeredMergeValuesCheck(const QoreHashNode* h, std::string& desc,
        ExceptionSink* xsink, const qore_class_private* class_ctx, SandboxWrite sandbox_write,
        SafeDerefHelper* lent_sdh) const {
    // the members are checked together: the new values in one check that visits each list and hash once, and each
    // member's old value against its own new value (see qore_registered_changes_check()); the limits of the caller
    // stop it
    try {
        return registeredMergeValuesCheckIntern(h, desc, xsink, class_ctx, sandbox_write, lent_sdh);
    } catch (const std::bad_alloc&) {
        // fails closed
        qore_raise_allocation_failure(xsink, "the check of a merge into an object");
        return -2;
    }
}

//! gives the values that a walk read through weak references to \a sdh, which releases them after the locks
static void moveToSafeDeref(QoreWeakTargetHolder& held, SafeDerefHelper& sdh) {
    while (!held.values.empty()) {
        sdh.deref(held.values.back());
        held.values.pop_back();
    }
}

int qore_object_private::registeredMergeValuesCheckIntern(const QoreHashNode* h, std::string& desc,
        ExceptionSink* xsink, const qore_class_private* class_ctx, SandboxWrite sandbox_write,
        SafeDerefHelper* lent_sdh) const {
    std::vector<QoreValue> old_values;
    std::vector<QoreValue> new_values;
    old_values.reserve(h->size());
    new_values.reserve(h->size());
    ConstHashIterator hi(h);
    while (hi.next()) {
        // the storage that the merge writes the member to, as mergeInternImpl() decides it: the internal data of the
        // class whose private:internal member it is, or the object's members (qore#7882)
        const qore_class_private* member_class_ctx = nullptr;
        const QoreTypeInfo* ti = nullptr;
        ExceptionSink access_xsink;
        if (checkMemberAccessGetTypeInfo(&access_xsink, hi.getKey(), class_ctx, member_class_ctx, ti,
                sandbox_write)) {
            // the merge stops at this member, before it writes it: no later member is written either
            access_xsink.clear();
            break;
        }
        // the rule of lent objects is one of the public members (qore#9701)
        if (lent_sdh && !isMemberPublicFor(hi.getKey(), class_ctx)) {
            continue;
        }
        QoreValue old_value;
        if (member_class_ctx) {
            const QoreHashNode* id = getInternalData(member_class_ctx);
            if (id) {
                old_value = id->getKeyValue(hi.getKey());
            }
        } else if (data) {
            old_value = data->getKeyValue(hi.getKey());
        }
        old_values.push_back(old_value);
        new_values.push_back(hi.get());
    }
    if (lent_sdh) {
        QoreWeakTargetHolder held(xsink);
        int rc;
        try {
            rc = qore_lent_changes_check(old_values.data(), new_values.data(), old_values.size(), held, &desc, xsink);
        } catch (std::bad_alloc&) {
            // the object's lock is held: what was held is released after it here too
            moveToSafeDeref(held, *lent_sdh);
            throw;
        }
        moveToSafeDeref(held, *lent_sdh);
        return rc;
    }
    return qore_registered_changes_check(old_values.data(), new_values.data(), old_values.size(), &desc, xsink);
}

//! prepares a value that a merge stores in a registered or lent object (qore#8936, qore#9701); what it read through
//! weak references is released by \a sdh, after the locks
static int prepareStoredValue(QoreValue& v, bool lent, SafeDerefHelper& sdh, ExceptionSink* xsink) {
    QoreWeakTargetHolder held(xsink);
    int rc = lent ? qore_lent_value_prepare(v, held, xsink) : qore_weak_target_detach(v, held, xsink);
    moveToSafeDeref(held, sdh);
    return rc;
}

//! the members of a merged hash whose values are replaced before the merge, with a reference to each value
struct MergeChanges {
    ExceptionSink* xsink;
    std::vector<std::pair<const char*, QoreValue>> list;

    DLLLOCAL explicit MergeChanges(ExceptionSink* xsink) : xsink(xsink) {
    }

    MergeChanges(const MergeChanges&) = delete;
    MergeChanges& operator=(const MergeChanges&) = delete;

    //! releases what a failed allocation left
    DLLLOCAL ~MergeChanges() {
        for (auto& i : list) {
            i.second.discard(xsink);
        }
    }
};

int qore_object_private::prepareMergeOperand(const QoreHashNode*& h, SafeDerefHelper& sdh, ExceptionSink* xsink)
        const {
    const bool lent = hasLentMembers();
    const bool reg = isRegistered();
    // no weak reference designates a list or a hash in the process: nothing to do
    if ((!lent && !reg) || !qore_weak_container_holders.load(std::memory_order_relaxed)) [[likely]] {
        return 0;
    }
    // the class context as the merge takes it
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        class_ctx = nullptr;
    }
    // what is given up is released by sdh, as a lock of the lvalue can be held here
    ReferenceHolder<QoreHashNode> copy(xsink);
    try {
        if (qore_weak_designated_container(h)) {
            QoreValue v = qore_weak_designated_snapshot(h, false, xsink);
            if (*xsink) {
                assert(!v.hasNode());
                return -1;
            }
            copy = v.get<QoreHashNode>();
            h = *copy;
        }
        int rc = 0;
        size_t count = 0;
        // the members are not changed while they are read: the values to replace are collected first
        MergeChanges changes(xsink);
        changes.list.reserve(h->size());
        ConstHashIterator hi(h);
        while (!rc && hi.next()) {
            if (!(++count % 100) && qore_check_cancel(xsink, "object merge")) {
                rc = -1;
                break;
            }
            const QoreValue ov = hi.get();
            if (!ov.hasNode()) {
                continue;
            }
            const bool lent_member = lent && isMemberPublicFor(hi.getKey(), class_ctx);
            if (!lent_member && !reg) {
                continue;
            }
            // there is room for each entry: a failed allocation of a later step leaves the value to the list
            changes.list.emplace_back(hi.getKey(), ov.refSelf());
            QoreValue& v = changes.list.back().second;
            rc = prepareStoredValue(v, lent_member, sdh, xsink);
            if (rc || v.getInternalNode() == ov.getInternalNode()) {
                sdh.deref(v);
                changes.list.pop_back();
            }
        }
        if (!rc && !changes.list.empty() && !copy) {
            // the keys are those of h, which the caller holds
            copy = h->copy();
            h = *copy;
        }
        if (!rc) {
            // the list takes the replaced values
            for (auto& i : changes.list) {
                i.second = qore_hash_private::get(**copy)->swapKeyValue(i.first, i.second, nullptr);
            }
        }
        while (!changes.list.empty()) {
            sdh.deref(changes.list.back().second);
            changes.list.pop_back();
        }
        if (copy) {
            sdh.add(QoreValue(*copy));
            copy.release();
        }
        return rc;
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the copy of a value for a merge");
        return -1;
    }
}

void qore_object_private::merge(const QoreHashNode* h, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink) {
    // the members of a shared object cannot be changed by sandboxed code (qore#6843)
    uint8_t gate = write_gate.load(std::memory_order_acquire);
    if (!(gate & WG_MEMBER_WRITE)) [[likely]] {
        return mergeImpl<false>(h, vl, sdh, xsink, {}, 0);
    }
    // the merge into a watched object is noted with the lock of the lvalue, also if it is refused (qore#5565)
    if (gate & WG_WATCHED) {
        noteWatchedWrite(&vl, nullptr);
    }
    uint8_t checked_state = gate & (WG_SHARE_BITS | WG_MORE_RULES);
    if (!checked_state) {
        return mergeImpl<false>(h, vl, sdh, xsink, {}, 0);
    }
    // what is checked below is what is stored: nothing else can change it from here on (qore#9701)
    if (prepareMergeOperand(h, sdh, xsink)) {
        return;
    }
    int rc = checkSharedMergeChange(h, xsink);
    if (rc < 0) {
        return;
    }
    // host code merging into a registered object: what it merges is marked before it is stored (qore#7882)
    mergeImpl<false>(h, vl, sdh, xsink, {}, checked_state, rc > 0, checked_state);
}

void qore_object_private::merge(const QoreHashNode* h, AutoVLock& vl, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    uint8_t gate = write_gate.load(std::memory_order_acquire);
    if (!(gate & WG_MEMBER_WRITE)) [[likely]] {
        return mergeImpl<true>(h, vl, sdh, xsink, policy, 0);
    }
    // the merge into a watched object is noted with the lock of the lvalue, also if it is refused (qore#5565)
    if (gate & WG_WATCHED) {
        noteWatchedWrite(&vl, nullptr);
    }
    uint8_t checked_state = gate & (WG_SHARE_BITS | WG_MORE_RULES);
    if (!checked_state) {
        return mergeImpl<true>(h, vl, sdh, xsink, policy, 0);
    }
    // what is checked below is what is stored: nothing else can change it from here on (qore#9701)
    if (prepareMergeOperand(h, sdh, xsink)) {
        return;
    }
    int rc = checkSharedMergeChange(h, xsink);
    if (rc < 0) {
        return;
    }
    // host code merging into a registered object: what it merges is marked before it is stored (qore#7882)
    mergeImpl<true>(h, vl, sdh, xsink, policy, checked_state, rc > 0, checked_state);
}

namespace {
//! An update scope of a shared object: the object, the Program whose code changes it, and the point of the thread's
//! Program context stack where the scope was opened
struct SharedUpdateScope {
    const qore_object_private* obj;
    const QoreProgram* pgm;
    QoreThreadProgramMarker marker;
};

//! The update scopes of the thread, innermost last (see SandboxManager::updateSharedObject())
/** A thread that a scope starts begins with none: scopes are never inherited
*/
thread_local std::vector<SharedUpdateScope> qore_shared_update_scopes;

//! Ends an update scope on every path out of it
class SharedUpdateScopeHelper {
public:
    SharedUpdateScopeHelper(const qore_object_private* obj, const QoreProgram* pgm,
            const QoreThreadProgramMarker& marker) {
        qore_shared_update_scopes.push_back({obj, pgm, marker});
        // once the scope is in place: the class frames entered in it are recorded until it ends (qore#7795)
        qore_thread_shared_update_scope_begin();
    }

    ~SharedUpdateScopeHelper() {
        qore_thread_shared_update_scope_end(qore_shared_update_scopes.back().marker);
        qore_shared_update_scopes.pop_back();
    }

    SharedUpdateScopeHelper(const SharedUpdateScopeHelper&) = delete;
    SharedUpdateScopeHelper& operator=(const SharedUpdateScopeHelper&) = delete;
};

//! true if QORE_SHARED_OBJECT_TRACE is set: each refused change of a shared object is also reported on stderr
bool qore_shared_object_trace() {
    static const bool trace = getenv("QORE_SHARED_OBJECT_TRACE");
    return trace;
}
}

bool qore_object_private::runsInheritedClassCode(const QoreProgram* run_pgm) const {
    if (!run_pgm || qore_program_is_restricted(run_pgm)) {
        return false;
    }
    // the code that calls, if the innermost frame is that of a builtin
    bool builtin = qore_innermost_frame_is_builtin();
    const QoreObject* self = builtin ? runtime_get_caller_object() : runtime_get_stack_object();
    if (self != obj) {
        return false;
    }
    const qore_class_private* cls = builtin ? runtime_get_caller_class() : runtime_get_class();
    if (!cls || cls->sys || cls->spgm.load() != run_pgm || cls->sandbox_ctx || cls->isRestrictedCode()) {
        return false;
    }
    ClassAccess access;
    return qore_class_private::get(*theclass)->getAccessClass(*cls, access);
}

bool qore_object_private::inOwnUpdateScope(bool governed) const {
    if (qore_shared_update_scopes.empty()) {
        return false;
    }
    const QoreProgram* pgm = getProgram();
    const QoreEnteredCode code = governed ? QoreEnteredCode::GOVERNED : QoreEnteredCode::SHARED_OBJECTS;
    // decided once, only for a scope of the object that another Program's code opened: -1: not decided
    int inherited = -1;
    for (const SharedUpdateScope& scope : qore_shared_update_scopes) {
        if (scope.obj != this || qore_thread_sandboxed_entered_since(scope.marker, code)) {
            continue;
        }
        if (scope.pgm == pgm) {
            return true;
        }
        // the code of a class that the object inherits from another Program, such as a module's (qore#9880)
        if (inherited < 0) {
            inherited = runsInheritedClassCode(pgm);
        }
        if (inherited) {
            return true;
        }
    }
    return false;
}

bool qore_object_private::inProgramUpdateScope() const {
    if (qore_shared_update_scopes.empty()) {
        return false;
    }
    // the innermost scope only: its code is the code that runs; an outer scope's code called it.
    // Both the running code (::getProgram()) and this object (this->pgm) must belong to the scope's Program so an
    // update scope of one trusted Program cannot submit to a shared pool owned by another trusted Program (qore#8245)
    const SharedUpdateScope& scope = qore_shared_update_scopes.back();
    const QoreProgram* cur_pgm = ::getProgram();
    return cur_pgm && pgm == cur_pgm && scope.pgm == cur_pgm
        && !qore_thread_sandboxed_entered_since(scope.marker)
        && !qore_thread_restricted_entered_since(scope.marker);
}

int qore_object_private::registeredCallerDecision(bool submit) const {
    // a change in an update scope for the object, by the code of the Program that opened it, as for a shared object:
    // the object's own class code, in a Program that no restricting sandbox governs, decides what it stores there;
    // not if any code that a sandbox governs (also trusted, governed, code) was entered since the scope opened: the
    // code of the scope then acts for it
    if (inOwnUpdateScope(true)) {
        return 2;
    }
    // a submission of work in an update scope of the object's own Program that no code that a sandbox governs or
    // restricted code was entered in (qore#8245): only the Program's own code runs, as in its own update scope above;
    // its task runs under the sandbox that it captures.  Without this, the checks of the values of the submission
    // (qore_registered_object_store_args(), qore#6948) refused the task of the Program's own code there
    if (submit && inProgramUpdateScope()) {
        return 2;
    }
    // the shared-object rule (qore#6843) refuses restricted code any change of a shared object; fails closed.
    // Left with qore_caller_is_restricted() (not functional-domain-only callers, qore#9015): an unsandboxed
    // functional-domain-restricted caller trying to mutate a host shared object still hits checkSharedRuleIntern()
    // right after and gets SHARED-OBJECT-ERROR with accurate wording instead of SANDBOX-REGISTRATION-ERROR, while
    // its own objects (creator_pgm_id matching the writing Program's ID) stay changeable by it even after a library
    // shares them.
    if (isShared()) {
        bool restricted;
        try {
            restricted = qore_caller_is_restricted();
        } catch (...) {
            restricted = true;
        }
        // (a submission of work in an update scope of the object's own Program was allowed above, as by the
        // shared-object rule: checkSharedSubmitChange(), qore#8245)
        if (restricted) {
            return -1;
        }
    }
    return qore_registered_caller_decision();
}

int qore_object_private::completePendingForGoverned(const QoreObject* o, const qore_object_private* parent,
        const char* what, ExceptionSink* xsink) const {
    if (!isRegisteredContentsPending()) [[likely]] {
        return 0;
    }
    // a walk of the object, which reads it again and marks what it holds; with the limits of the governed caller.  A
    // walk of another thread that marks the object again right after (pending until it ends) is waited for once by
    // another walk; if it is still running then, the change is refused with that reason
    QoreValue v(const_cast<QoreObject*>(o));
    QoreRegisteredMarkFailure fail;
    // the walk's own exceptions, apart from any that the caller's sink holds already
    ExceptionSink walk_xsink;
    for (int i = 0; i < 2; ++i) {
        // checked: the walk marks nothing that a governed registration would refuse, so that the read of governed
        // code never registers an object or code that governed code created (qore#7882)
        if (qore_sandbox_mark_registered_values(&v, 1, true, fail, &walk_xsink, false, true)) {
            break;
        }
        if (!isRegisteredContentsPending()) {
            // an exception that the walk raised when it released what it kept (a destructor) refuses the change
            if (walk_xsink) {
                xsink->assimilate(walk_xsink);
                return -1;
            }
            return 0;
        }
        fail.reason = QRMR_CONCURRENT;
    }
    xsink->assimilate(walk_xsink);
    // the refusal is raised also if the walk raised an exception when it released what it kept (a cancellation is a
    // reason of the walk, QRMR_CANCELLED, and raises nothing)
    try {
        std::string reason = "an object of class '";
        reason += theclass->getName();
        if (qore_registered_mark_failure_is_bound(fail.reason)) {
            // a bound of the walk, which the error names (qore#6947)
            reason += "' that is registered, and what it holds was refused as ";
        } else {
            reason += "' that is registered, but whose contents could not all be read to be marked as registered: ";
        }
        reason += qore_registered_mark_failure_desc(fail);
        parent->raiseRegisteredChangeError(what, reason.c_str(), xsink);
    } catch (const std::bad_alloc&) {
        xsink->outOfMemory();
    }
    return -1;
}

void qore_object_private::raiseRegisteredChangeError(const char* what, const char* reason,
        ExceptionSink* xsink) const {
    if (qore_shared_object_trace()) {
        fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: %s registered object of class '%s'%s%s\n", what,
            theclass->getName(), reason && *reason ? ": " : "", reason ? reason : "");
    }
    // restricted code is refused a change of a shared object by the shared-object rule (qore#6843), whatever it
    // changes: the error of that rule, which applies first
    if (!reason) {
        bool restricted;
        try {
            restricted = isShared() && qore_caller_is_restricted();
        } catch (...) {
            restricted = false;
        }
        if (restricted) {
            xsink->raiseException("SHARED-OBJECT-ERROR", "code that is sandboxed or acts for sandboxed code cannot %s "
                "an object of class '%s': the object is shared by every Program of the process", what,
                theclass->getName());
            return;
        }
    }
    if (reason && *reason) {
        // an object whose contents are still to be read is not read for a change of governed code (qore#8153): what
        // it holds that is not marked yet is neither stored elsewhere in it nor dropped by such a change
        // the note names the object changed, as the reason can be about a value of the change
        bool pending = isRegisteredContentsPending();
        xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot %s an object of class "
            "'%s' with %s: a process-wide registration accepted the object, which is shared by the code of every "
            "Program in the process; register a new value instead%s%s%s", what, theclass->getName(), reason,
            pending ? " (the object of class '" : "", pending ? theclass->getName() : "",
            pending ? "' that is changed is itself registered with contents that are not all marked as registered "
            "yet, and that a store of host code that reaches it marks)" : "");
    } else {
        // the decision of the calling code: under an isolation domain (or restricted), no change at all; trusted
        // (governed) code: no removal or drop of what the object holds, and no change whose values cannot be checked
        // (qore#7882)
        int decision;
        try {
            decision = registeredCallerDecision();
        } catch (...) {
            decision = -1;
        }
        if (decision == 1) {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox governs cannot %s an object of "
                "class '%s', because code that a sandbox governs cannot remove or drop an object or code that a "
                "registered object holds, or make a change of it whose values cannot be checked: a process-wide "
                "registration accepted the object, which is shared by the code of every Program in the process", what,
                theclass->getName());
        } else {
            xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "code that a sandbox with an isolation domain governs "
                "cannot %s an object of class '%s', and other code that a sandbox governs cannot remove or replace "
                "what it uses: a process-wide registration accepted the object, which is shared by the code of every "
                "Program in the process", what, theclass->getName());
        }
    }
}

int qore_object_private::checkRegisteredChange(int kind, const QoreValue* values, size_t count, const char* what,
        ExceptionSink* xsink, bool submit) const {
    assert(isRegistered());
    assert(values || !count);
    int decision = registeredCallerDecision(submit);
    if (decision == 2) {
        return 0;
    }
    if (!decision) {
        // code that no sandbox governs: unchanged; what it attaches is marked by the member write that stores it, once
        // the change has succeeded (the data of a builtin object, such as a queue's contents, is not marked)
        return 0;
    }
    if (decision < 0) {
        raiseRegisteredChangeError(what, nullptr, xsink);
        return -1;
    }
    // trusted (governed) code: the change is judged by the rules of a registered object only.  An object whose
    // contents are still to be read (left by a walk that failed, or that is still running) is not read for it
    // (qore#8153); the values of the change that are such objects are read now, with the limits of the governed
    // caller, and the change is refused if that walk cannot finish (qore#7882).  Called by the builtin methods first,
    // with no lock held
    // (an attach with no value is refused whatever the object's state)
    if (kind == QRCK_ATTACH && !count) {
        raiseRegisteredChangeError(what, nullptr, xsink);
        return -1;
    }
    for (size_t i = 0; i < count; ++i) {
        if (values[i].getType() == NT_OBJECT) {
            const QoreObject* vo = values[i].get<const QoreObject>();
            if (qore_object_private::get(*vo)->completePendingForGoverned(vo, this, what, xsink)) {
                return -1;
            }
        }
    }
    // one check for all the values (QRCK_DATA and QRCK_MEMBER_DATA alike), which visits each list and hash once and
    // which the limits of the caller stop
    try {
        std::string desc;
        int rc = qore_registered_values_check(values, count, kind == QRCK_ATTACH, &desc, xsink);
        if (rc) {
            if (rc == -1) {
                raiseRegisteredChangeError(what, desc.c_str(), xsink);
            }
            return -1;
        }
    } catch (const std::bad_alloc&) {
        // fails closed
        xsink->outOfMemory();
        return -1;
    }
    return 0;
}

int qore_object_private::checkSharedSinceUnlocked(const char* what, ExceptionSink* xsink) const {
    if (isRegistered()) {
        int decision = registeredCallerDecision();
        // code that no sandbox governs: what it merges is marked (qore#7882)
        if (!decision) {
            return 1;
        }
        if (decision == 2) {
            return 0;
        }
        raiseRegisteredChangeError(what, nullptr, xsink);
        return -1;
    }
    return checkSharedRuleIntern(nullptr, xsink, false);
}

bool qore_object_private::isMemberPublicFor(const char* mem, const qore_class_private* class_ctx) const {
    const QoreMemberInfo* info = qore_class_private::get(*theclass)->runtimeGetMemberInfo(mem, class_ctx);
    // a member that no class declares is one that any code can write
    return !info || info->access <= Public;
}

bool qore_object_private::isLentMember(const char* mem) const {
    // the class context as the write takes it: only its own code knows the private:internal member of a base class
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        class_ctx = qore_class_private::runtimeGetMemberStorageContext(*theclass, mem, class_ctx);
    }
    return isMemberPublicFor(mem, class_ctx);
}

bool qore_object_private::lentRuleApplies(const char* mem) const {
    if (!hasLentMembers()) {
        return false;
    }
    if (mem && !isLentMember(mem)) {
        return false;
    }
    return isLentCaller();
}

bool qore_object_private::isLentCaller() const {
    try {
        return !qore_caller_owns_object(*obj);
    } catch (...) {
        // fails closed
        return true;
    }
}

void qore_object_private::raiseLentChangeError(const char* what, const char* reason, ExceptionSink* xsink) const {
    if (reason && *reason) {
        xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "code that is sandboxed or acts for sandboxed code cannot "
            "%s an object of class '%s' that its sandbox did not create with %s: other code uses the object too, and "
            "would call the code or the object that the change stores; the change was not made; data can be stored",
            what, theclass->getName(), reason);
    } else {
        xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "code that is sandboxed or acts for sandboxed code cannot "
            "%s an object of class '%s' that its sandbox did not create: the values of the change cannot be checked; "
            "the change was not made", what, theclass->getName());
    }
}

int qore_object_private::activateMemberRulesIntern(ExceptionSink* xsink) {
    // in force first: a store that another thread makes from here on is prepared by the store
    write_gate.fetch_or(WG_MORE_RULES, std::memory_order_release);
    if (!hasLentMembers() || !qore_weak_container_holders.load(std::memory_order_seq_cst)) {
        return 0;
    }
    // what the constructor stored: the values are prepared as a later store prepares them; the values replaced and the
    // lists and hashes read through weak references are released after the lock
    QoreWeakTargetHolder released(xsink);
    QoreSafeVarRWWriteLocker sl(rml);
    if (status == OS_DELETED || !data) {
        return 0;
    }
    try {
        size_t count = 0;
        // the keys do not change: a value is replaced in its place
        for (HashMember* m : qore_hash_private::get(*data)->member_list) {
            if (!(++count % 100) && qore_check_cancel(xsink, "member rule activation")) {
                return -1;
            }
            const qore_type_t t = m->val.getType();
            if (t != NT_LIST && t != NT_HASH && t != NT_WEAKREF_LIST && t != NT_WEAKREF_HASH) {
                continue;
            }
            // the rule is for the public members; the internal ones are not in this hash
            if (!isMemberPublicFor(m->key.c_str(), nullptr)) {
                continue;
            }
            // room first, so that a failed allocation leaves the member as it is
            released.values.push_back(QoreValue());
            const size_t slot = released.values.size() - 1;
            QoreValue nv = m->val.refSelf();
            if (qore_lent_member_prepare(nv, released, xsink)) {
                released.values[slot] = nv;
                return -1;
            }
            if (nv.getInternalNode() == m->val.getInternalNode()) {
                released.values[slot] = nv;
                continue;
            }
            released.values[slot] = data->priv->swapKeyValue(m->key.c_str(), nv, this);
        }
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the check of the members of a lent object");
        return -1;
    }
    return 0;
}

int qore_object_private::finishMemberRulesIntern(ExceptionSink* xsink) {
    // in force first, which needs no memory: the exception sink below does
    write_gate.fetch_or(WG_MORE_RULES, std::memory_order_release);
    // a sink of its own: the preparation tests the sink for its own exceptions and ends at the first
    ExceptionSink own;
    const int rc = activateMemberRulesIntern(&own);
    if (own) {
        xsink->assimilate(own);
    }
    if (rc) {
        deleteNotPrepared(xsink);
    }
    return rc;
}

void qore_object_private::finishMemberRulesAfterFailureIntern(ExceptionSink* xsink) noexcept {
    // in force first, which needs no memory
    write_gate.fetch_or(WG_MORE_RULES, std::memory_order_release);
    bool prepared = false;
    try {
        ExceptionSink own;
        try {
            prepared = !activateMemberRulesIntern(&own);
        } catch (...) {
        }
        // the failure that goes on is the one that the caller reports
        if (own) {
            try {
                own.clear();
            } catch (...) {
                // no memory to delete the exceptions: the caller's sink takes them, which needs none
                if (own) {
                    xsink->assimilate(own);
                }
            }
        }
    } catch (...) {
        // no memory for the exception sink
    }
    if (!prepared) {
        deleteNotPrepared(xsink);
    }
}

void qore_object_private::deleteNotPrepared(ExceptionSink* xsink) noexcept {
    {
        QoreAutoVarRWWriteLocker al(rml);
        // deleted already, or another deletion of it runs, which ends with the members detached
        if (in_destructor || status != OS_OK) {
            return;
        }
        status = getDestroyingStatus();
    }
    // the deletion's reference is taken here, so that it is known to be held if the destructor cannot be called
    {
        AutoLocker slr(rlck);
        assert(obj->references > 0);
        ++obj->references;
    }
    try {
        doDeleteIntern(xsink, true);
        return;
    } catch (...) {
    }
    // no memory to call the destructor: the members are detached without it, as those of a failed construction, as no
    // other code may reach them
    QoreSafeVarRWWriteLocker sl(rml);
    if (status == OS_DELETED) {
        return;
    }
    try {
        invalidateIntern(sl, xsink);
        obj->deref(xsink);
    } catch (...) {
    }
}

int qore_object_private::checkSharedLValueChangeIntern(const char* mem, LValueHelper& lvh,
        ExceptionSink* xsink, bool for_remove) const {
    // the write of a member of a watched object is noted first, also if it is refused (qore#5565); the record for the
    // other Programs is made when the lvalue's lock is released
    if (write_gate.load(std::memory_order_relaxed) & WG_WATCHED) {
        noteWatchedWrite(&lvh.vl, nullptr);
    }
    // the member is looked up once for both rules of a lent object (qore#9701)
    const bool lent_member = hasLentMembers() && (!mem || isLentMember(mem));
    // code that does not own a lent object: the new value of a public member is checked when the lvalue ends; a removal
    // stores nothing (qore#9701)
    const bool lent = lent_member && !for_remove && isLentCaller();
    // whoever writes: what the member holds is not reachable for a write through a weak reference; also for a path that
    // is resolved without creating anything, as that of the source of a weak assignment is, which marks what the weak
    // reference designates (LValueHelper::pinWeakTarget()) (qore#9701)
    lvh.setLentPath(lent_member);
    if (!isRegistered()) {
        if (isShared() && checkSharedRuleIntern(mem, xsink, false)) {
            return -1;
        }
        if (lent) {
            lvh.setRegisteredWrite(const_cast<qore_object_private*>(this), mem, true, false, true);
        }
        return 0;
    }
    // a path of the registered graph, whatever the rule of the caller: the pinned containers that the write leaves and
    // the container that the source of a weak assignment designates are marked as part of the graph (qore#8936)
    lvh.noteRegisteredPath();
    int decision = registeredCallerDecision();
    if (decision == 2 || (!decision && for_remove)) {
        if (lent) {
            lvh.setRegisteredWrite(const_cast<qore_object_private*>(this), mem, true, false, true);
        }
        return 0;
    }
    // code under an isolation domain changes no registered object; a removal of trusted (governed) code is a
    // registered write like a change: the commit refuses it if it drops an object or code that the member held, and
    // allows the removal of plain data (qore#7882)
    if (decision < 0) {
        std::string what = "change member '";
        what += mem ? mem : "";
        what += "' of";
        raiseRegisteredChangeError(what.c_str(), nullptr, xsink);
        return -1;
    }
    // the new value is known when the lvalue ends: it is checked (trusted, governed, code) or its objects are marked
    // (code that no sandbox governs) then
    // (a registered object whose contents are still to be read is not read for the change of governed code, which the
    // rules of a registered object judge, with the object's lock held; qore#8153)
    // (a write that the rule of lent objects decides too stores no object that the member did not hold, so that nothing
    // is left to mark: it is checked, also if the registration does not govern the calling code; qore#9701)
    lvh.setRegisteredWrite(const_cast<qore_object_private*>(this), mem, decision == 1 || lent, decision == 1, lent);
    return 0;
}

void qore_object_private::bindMemberLValue(QoreValue& slot, const QoreTypeInfo* mti, LValueHelper& lvh) {
    if (lvh.hasRegisteredWrite() && lvh.registered_write->obj == this && !lvh.registered_write->slot) {
        lvh.bindRegisteredWrite(slot, mti);
        return;
    }
    lvh.setValue(slot, mti);
}

void qore_object_private::lockRegisteredMemberChange(LValueHelper& lvh) const {
    // a registered write changes a copy of the member, which is committed with the lock
    if (isRegistered() && !(lvh.hasRegisteredWrite() && lvh.registered_write->obj == this)) {
        lvh.lockMemberChange();
    }
}

int qore_object_private::checkSharedMemberRemovalIntern(const char* mem, ExceptionSink* xsink, AutoVLock* vl,
        DataWatchPendingNote* pending) const {
    // the removal of a member of a watched object is noted first, also if it is refused (qore#5565)
    if (write_gate.load(std::memory_order_relaxed) & WG_WATCHED) {
        noteWatchedWrite(vl, pending);
    }
    if (isRegistered() && registeredCallerDecision() == 1) {
        return 1;
    }
    return checkSharedRuleIntern(mem, xsink, false);
}

int qore_object_private::checkRegisteredMemberRemoval(const char* key, const QoreValue ov, ExceptionSink* xsink)
        const {
    std::string desc;
    QoreValue nv;
    int rc;
    try {
        rc = qore_registered_changes_check(&ov, &nv, 1, &desc, xsink);
        if (rc == -1) {
            std::string what = "remove member '";
            what += key;
            what += "' of";
            raiseRegisteredChangeError(what.c_str(), desc.c_str(), xsink);
        }
    } catch (const std::bad_alloc&) {
        // fails closed
        xsink->outOfMemory();
        return -1;
    }
    return rc ? -1 : 0;
}

int qore_object_private::checkRegisteredMembersRemoval(const QoreListNode* l, const qore_class_private* class_ctx,
        SandboxWrite sandbox_write, ExceptionSink* xsink) {
    std::vector<QoreValue> old_values;
    try {
        ConstListIterator li(l);
        while (li.next()) {
            QoreStringValueHelper mem(li.getValue(), QCS_DEFAULT, xsink);
            if (*xsink) {
                return -1;
            }
            const QoreTypeInfo* mti = nullptr;
            const qore_class_private* member_class_ctx = nullptr;
            bool declared;
            if (checkMemberAccessGetTypeInfo(xsink, mem->c_str(), class_ctx, member_class_ctx, mti, sandbox_write,
                    &declared)) {
                return -1;
            }
            const QoreHashNode* odata = member_class_ctx ? getInternalData(member_class_ctx) : data;
            if (odata) {
                old_values.push_back(odata->getKeyValue(mem->c_str()));
            }
        }
        // nothing is removed: every value is compared with NOTHING
        std::vector<QoreValue> new_values(old_values.size());
        std::string desc;
        int rc = qore_registered_changes_check(old_values.data(), new_values.data(), old_values.size(), &desc,
            xsink);
        if (rc == -1) {
            raiseRegisteredChangeError("remove members of", desc.c_str(), xsink);
        }
        return rc ? -1 : 0;
    } catch (const std::bad_alloc&) {
        // fails closed
        xsink->outOfMemory();
        return -1;
    }
}

void qore_object_private::noteWatchedWrite(AutoVLock* vl, DataWatchPendingNote* pending) const {
    // a member of an object that a data breakpoint watches (qore#5565): the writing thread compares the watches of
    // the object at its next debugger event, which comes after the store, also when the release of the replaced
    // value runs code with events; the record for the other Programs is made after the value is stored, when the
    // lvalue's lock is released or by the caller, so that a comparison that it starts finds the new value; a write
    // that the rules refuse is noted too, which can only cause a comparison that finds no change
    DataWatchPendingNote note = qore_data_watch_note_object_write_pre(obj);
    if (note.obj) {
        if (vl) {
            qore_auto_vlock_ops(vl).addDataWatchNote(note);
        } else if (pending) {
            *pending = note;
        } else {
            qore_data_watch_publish_object_write(note);
        }
    }
}

int qore_object_private::checkSharedChangeIntern(const char* mem, ExceptionSink* xsink, bool del, AutoVLock* vl,
        DataWatchPendingNote* pending) const {
    // the note comes first: it records a write that the rules refuse too
    if (write_gate.load(std::memory_order_relaxed) & WG_WATCHED) {
        noteWatchedWrite(vl, pending);
    }
    return checkSharedRuleIntern(mem, xsink, del);
}

static const char* qore_shared_object_caller_desc() {
    // Sandboxed callers keep the exact existing message (pinned by SharedObjectCppApi.expected);
    // unsandboxed functional-domain-restricted callers get an accurate description (qore#9015)
    return (!qore_thread_sandbox_allows_uncontrolled_apis(false) || qore_caller_is_restricted())
        ? "code that is sandboxed or acts for sandboxed code"
        : "code that is restricted in a functional domain";
}

int qore_object_private::checkSharedRuleIntern(const char* mem, ExceptionSink* xsink, bool del) const {
    // an object that a process-wide registration accepted: a removal or deletion, or a change whose new value is not
    // known here, is refused to all code that a sandbox governs, also trusted (governed) code (qore#7882)
    if (isRegistered()) {
        int decision = registeredCallerDecision();
        if (decision == 0 || decision == 2) {
            return 0;
        }
        std::string what;
        if (del) {
            what = "delete";
        } else if (mem) {
            what = "remove or change member '";
            what += mem;
            what += "' of";
        } else {
            what = "remove or change the members of";
        }
        raiseRegisteredChangeError(what.c_str(), nullptr, xsink);
        return -1;
    }
    if (!isShared()) {
        return 0;
    }
    // restricted or functional-domain-restricted code (qore#7737, qore#9015): code that a trusted (governed) sandbox
    // governs without functional-domain restrictions creates shared objects and changes them as trusted code (see
    // qore_caller_creates_shared_objects()); fails closed: true if the governing sandbox cannot be resolved; false
    // under a module initialization barrier for the code that loads library code
    if (!isCallerRestrictedForShared()) {
        return 0;
    }
    // a change in an update scope for the object, by the code of the Program that opened it: not by code that the
    // scope's code calls in another Program, such as a callback of the caller, nor by code of the scope's Program
    // that sandboxed code called in the scope (a callback or a destructor of sandboxed code that calls a method of
    // the object's class)
    if (inOwnUpdateScope(false)) {
        return 0;
    }
    if (qore_shared_object_trace()) {
        fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: %s of class '%s'%s%s\n", del ? "delete" : "change",
            theclass->getName(), mem ? " member " : "", mem ? mem : "");
    }
    const char* who = qore_shared_object_caller_desc();
    if (del) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot "
            "delete an object of class '%s': the object is shared by every Program of the process",
            who, theclass->getName());
    } else if (mem) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot "
            "change member '%s' of an object of class '%s': the object is shared by every Program of the process",
            who, mem, theclass->getName());
    } else {
        xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot "
            "change the members of an object of class '%s': the object is shared by every Program of the process",
            who, theclass->getName());
    }
    return -1;
}

int qore_object_private::checkOpenSharedUpdateScope(const QoreProgram* scope_pgm, bool native,
        ExceptionSink* xsink) const {
    // only a shared object: not one that a process-wide registration accepted but that is not shared, whose class code
    // decides nothing for restricted callers (no rule of a class tests the registered mark), so that governed code
    // changes it only with the value checks of the registered-object rule (qore#8934); fails closed
    if (!isShared()) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "an object of class '%s' is not shared; an update scope is only "
            "for a shared object", theclass->getName());
        return -1;
    }
    // the code that changes the object in the scope: the code of a Program that is not restricted or restricted in a
    // functional domain (qore#7737, qore#9015); an unsandboxed module Program (qore_program_is_module_inline()) stays
    // allowed even if it inherited a functional-domain PO when loaded first by a restricted script, matching the
    // direct-write rule; for an update closure also not the code of a class that restricted code declared, as the
    // calling code is the scope's code (a C++ update is the module's own code, whose scope is that of the object's
    // Program: its caller may be restricted, see qore_update_shared_object())
    if (qore_program_is_restricted_for_shared_scope(scope_pgm) || (!native && qore_calling_class_is_restricted())) {
        if (!native) {
            const char* who = (!scope_pgm || qore_program_is_restricted(scope_pgm)
                || qore_calling_class_is_restricted())
                ? "code that is sandboxed"
                : "code that is restricted in a functional domain";
            xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot open an update scope for an "
                "object of class '%s'", who, theclass->getName());
        } else if (pgm) {
            xsink->raiseException("SHARED-OBJECT-ERROR", "an update scope cannot be opened for an object of class "
                "'%s' whose Program is restricted", theclass->getName());
        } else if (isShared() && qore_caller_may_share_objects() && !getProgram()) {
            xsink->raiseException("SHARED-OBJECT-ERROR", "an update scope for an object of class '%s' that has no "
                "Program cannot be opened by code that runs in no Program", theclass->getName());
        } else {
            xsink->raiseException("SHARED-OBJECT-ERROR", "an update scope for an object of class '%s' that has no "
                "Program can only be opened by code that may share objects", theclass->getName());
        }
        return -1;
    }
    // a scope is not opened in code that restricted code called in an open scope: such code acts for restricted code
    // (qore_thread_sandboxed_entered_since() counts restricted Programs only, qore#7737)
    if (!qore_shared_update_scopes.empty()
        && qore_thread_sandboxed_entered_since(qore_shared_update_scopes.back().marker)) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "code that sandboxed code called cannot open an update scope "
            "for an object of class '%s'", theclass->getName());
        return -1;
    }
    return 0;
}

QoreValue qore_object_private::runSharedUpdate(const ResolvedCallReferenceNode* update, ExceptionSink* xsink) {
    // the code that calls: the code of a Program that is not restricted (qore#7737)
    const QoreProgram* call_pgm = getProgram();
    if (checkOpenSharedUpdateScope(call_pgm, false, xsink)) {
        return QoreValue();
    }
    // the update: a closure that a method of a class of the object created, in the code of the same Program, which
    // no sandbox governs; not one that other code created and passed on (qore#6843)
    const QoreClosureBase* closure = update->getType() == NT_RUNTIME_CLOSURE
        ? static_cast<const QoreClosureBase*>(update) : nullptr;
    const qore_class_private* closure_class = closure ? closure->getClassContext() : nullptr;
    ClassAccess access;
    // sandbox_ctx is set for a class of restricted code (qore#7635); the closure's code is that of pgm, which no
    // restricting sandbox governs (checked above)
    if (!closure_class || closure_class->sandbox_ctx
        || !qore_class_private::get(*theclass)->getAccessClass(*closure_class, access)
        || qore_closure_code_program(closure) != call_pgm) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "the update of an object of class '%s' must be a closure that a "
            "method of a class of the object creates in the code that opens the update scope", theclass->getName());
        return QoreValue();
    }
    // the closure runs in the Program that compiled it when its own Program (the Program that was current when it was
    // created) is another one (qore#7202, UserClosureFunction::evalForeignClosure()), else in its own Program; that is
    // the Program of the code that changes the object in it.  Neither Program may be sandboxed (qore#7737), and the
    // Program in which the closure runs may not be functional-domain-restricted unless it is an unsandboxed module
    // Program (qore#9015)
    const QoreProgram* own_pgm = closure->getProgram();
    const QoreProgram* run_pgm = closure->runsForeign() ? qore_closure_code_program(closure) : own_pgm;
    if (!own_pgm || !run_pgm || qore_program_is_restricted(own_pgm)
            || qore_program_is_restricted_for_shared_scope(run_pgm)) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "the update of an object of class '%s' must be a closure that a "
            "method of a class of the object creates in the code that opens the update scope", theclass->getName());
        return QoreValue();
    }
    // a closure runs in an update scope once only: code that obtains it cannot run the update again
    if (!closure->takeSharedUpdate()) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "the update closure of an object of class '%s' has already been "
            "run; an update closure runs once only", theclass->getName());
        return QoreValue();
    }
    SharedUpdateScopeHelper scope(this, run_pgm, qore_thread_program_marker());
    return update->execValue(nullptr, xsink);
}

QoreValue qore_object_private::runSharedUpdateNative(q_shared_object_update_t update, void* arg,
        ExceptionSink* xsink) {
    // the code that changes the object in the scope: the code of the object's Program; for an object that no Program
    // owns (an object of a builtin class that C++ code created), the code that calls, if it may share objects
    // (fails closed)
    // isShared() here is defence in depth: checkOpenSharedUpdateScope() opens no scope for an object that is not
    // shared (qore#8934)
    const QoreProgram* scope_pgm = pgm;
    if (!scope_pgm && isShared() && qore_caller_may_share_objects()) {
        scope_pgm = getProgram();
    }
    if (checkOpenSharedUpdateScope(scope_pgm, true, xsink)) {
        return QoreValue();
    }
    // the scope is taken where the code that calls runs; the update then runs as the code of the scope's Program, as a
    // closure of a class of the object runs in its own Program, so that code that the calling code supplied and that
    // the update calls is code that the scope's code called (see qore_thread_sandboxed_entered_since())
    SharedUpdateScopeHelper scope(this, scope_pgm, qore_thread_program_marker());
    ProgramThreadCountContextHelper pch(xsink, const_cast<QoreProgram*>(scope_pgm), true);
    if (pch.enterFailed()) {
        return QoreValue();
    }
    return update(obj, arg, xsink);
}

int qore_object_private::checkSharedCallback(const ResolvedCallReferenceNode* callback, const char* what,
        ExceptionSink* xsink) const {
    // fails closed, as checkSharedChangeIntern()
    if (!isShared() || !isCallerRestrictedForShared()) {
        return 0;
    }
    // a closure that the code of a trusted library class created; not code of the caller or of another restricted
    // Program
    // no callback is not a closure of a trusted class (C++ API, qore_check_shared_object_callback())
    const QoreClosureBase* closure = callback && callback->getType() == NT_RUNTIME_CLOSURE
        ? static_cast<const QoreClosureBase*>(callback) : nullptr;
    const qore_class_private* closure_class = closure ? closure->getClassContext() : nullptr;
    const QoreProgram* code_pgm = closure ? qore_closure_code_program(closure) : nullptr;
    // sandbox_ctx is set for a class of restricted code (qore#7635); qore_program_is_restricted_for_shared_scope()
    // refuses the closures of any restricted or functional-domain-restricted non-module Program (qore#7737, qore#9015)
    if (closure_class && !closure_class->sandbox_ctx && code_pgm
            && !qore_program_is_restricted_for_shared_scope(code_pgm)) {
        return 0;
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot %s of an "
        "object of class '%s' with code that is not a closure of a trusted class: the object is shared by every "
        "Program of the process", qore_shared_object_caller_desc(), what, theclass->getName());
    return -1;
}

bool qore_caller_may_share_objects() {
    // as qore_caller_creates_shared_objects(), but fails closed in the other direction and applies to
    // functional-domain-restricted frames as well (qore#7737, qore#9015): a library module's own frame is not
    // restricted by qore_caller_is_restricted_for_shared_objects(), while direct shareObject() calls from a
    // domain-restricted Program are refused
    if (!qore_caller_is_restricted_for_shared_objects()) {
        return true;
    }
    // in an update scope of a shared object only, as the class code of a shared object decides there what it shares
    // (qore#8934); fails closed.  The isShared() test is defence in depth, as checkOpenSharedUpdateScope() opens no
    // scope for an object that is not shared
    return !qore_shared_update_scopes.empty()
        && qore_shared_update_scopes.back().obj->isShared()
        && !qore_thread_sandboxed_entered_since(qore_shared_update_scopes.back().marker);
}

int qore_object_private::shareChecked(ExceptionSink* xsink, bool checked, const qore_class_private* vouching_cls) {
    if (!qore_caller_may_share_objects()) {
        if (qore_shared_object_trace()) {
            fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: share an object of class '%s'\n",
                theclass->getName());
        }
        xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot mark "
            "an object of class '%s' as shared by every Program of the process",
            qore_shared_object_caller_desc(), theclass->getName());
        return -1;
    }
    setShared();
    // only trusted code shares an object (qore_caller_may_share_objects()): unless it shares it only so that a check
    // that follows walks it, it vouches for what it knows of it: the members that its own class declares, if that
    // class is a class of the object, which a later publication check of code that no sandbox governs then does not
    // read below the value's root; it does not vouch for a member that a subclass declares, nor for one that a base
    // class declares, which it may have set from a value that its caller gave; code that runs in no class of the
    // object vouches for nothing; a check of code that a sandbox governs walks every member, as only the governed
    // mark makes an object a leaf there; code that a sandbox governs (a tenant, also one with no restrictions) and
    // restricted code that may share an object in an update scope (qore_caller_may_share_objects()) vouch for
    // nothing: a vouch makes the check of code that no sandbox governs skip the members (qore#8992)
    if (checked && vouching_cls && !qore_caller_is_restricted_for_shared_objects() && !qore_caller_is_sandboxed()) {
        const QoreClass* own = theclass->getClass(vouching_cls->classID);
        if (own) {
            setVouchedBy(vouching_cls->classID);
        }
    }
    return 0;
}

int qore_object_private::checkSharedMethodChange(const char* what, ExceptionSink* xsink) const {
    // fails closed, as checkSharedChangeIntern()
    if (!isShared() || !isCallerRestrictedForShared()) {
        return 0;
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot %s of an "
        "object of class '%s': the object is shared by every Program of the process",
        qore_shared_object_caller_desc(), what, theclass->getName());
    return -1;
}

int qore_object_private::checkSharedUpdateChange(const char* what, ExceptionSink* xsink) const {
    // fails closed, as checkSharedChangeIntern(); the update-scope exemption of a member write (qore#8245)
    if (!isShared() || !isCallerRestrictedForShared() || inOwnUpdateScope(false)) {
        return 0;
    }
    if (qore_shared_object_trace()) {
        fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: %s object of class '%s'\n", what, theclass->getName());
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot %s an "
        "object of class '%s': the object is shared by every Program of the process",
        qore_shared_object_caller_desc(), what, theclass->getName());
    return -1;
}

int qore_object_private::checkSharedSubmitChange(const char* what, ExceptionSink* xsink) const {
    // fails closed, as checkSharedChangeIntern(); the exemption of work that the code of an update scope of the
    // object's own Program hands to it (qore#8245)
    if (!isShared() || !isCallerRestrictedForShared() || inProgramUpdateScope()) {
        return 0;
    }
    if (qore_shared_object_trace()) {
        fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: %s object of class '%s'\n", what, theclass->getName());
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot %s an "
        "object of class '%s': the object is shared by every Program of the process",
        qore_shared_object_caller_desc(), what, theclass->getName());
    return -1;
}

int qore_object_private::checkSharedOwnerChange(const char* what, ExceptionSink* xsink) const {
    // decides as checkSharedMethodChange(); only the phrasing of \a what differs ("change the logger of")
    if (!isShared() || !isCallerRestrictedForShared()) {
        return 0;
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot %s an "
        "object of class '%s': the object is shared by every Program of the process",
        qore_shared_object_caller_desc(), what, theclass->getName());
    return -1;
}

int qore_object_private::checkSharedCopy(const qore_class_private& copy_cls, ExceptionSink* xsink) const {
    assert(isShared());
    // fails closed, as checkSharedChangeIntern(); no update-scope exemption, as checkSharedMethodChange()
    if (!isCallerRestrictedForShared()) {
        return 0;
    }
    // the copy methods of the object's own class must run: a copy with the copy method of a base class (with
    // Reflection) would skip the copy() methods of the subclasses, which reset what they guard
    bool own_class = &copy_cls == qore_class_private::get(*theclass);
    if (own_class && copy_cls.hasUserCopyMethod()) {
        return 0;
    }
    if (qore_shared_object_trace()) {
        fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: copy of class '%s'\n", theclass->getName());
    }
    const char* who = qore_shared_object_caller_desc();
    if (!own_class) {
        xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot copy "
            "an object of class '%s' with the copy method of class '%s': the object is shared by every Program of "
            "the process", who, theclass->getName(), copy_cls.name.c_str());
    } else {
        xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot copy "
            "an object of class '%s', as no class of the copy declares a copy() method in Qore code: the object is "
            "shared by every Program of the process", who, copy_cls.name.c_str());
    }
    return -1;
}

int qore_object_private::checkSharedSerialize(ExceptionSink* xsink, bool chain_sandboxed) const {
    assert(isShared());
    // fails closed, as checkSharedChangeIntern(); no update-scope exemption, as checkSharedMethodChange(); the
    // provenance of the receiver of a builtin method that serializes it does not count, as decided once for the
    // serialization (QoreSerializationCaller::chainSandboxed(), qore#7146)
    if (!chain_sandboxed) {
        return 0;
    }
    if (qore_shared_object_trace()) {
        fprintf(stderr, "QORE-SHARED-OBJECT-TRACE: refused: serialize an object of class '%s'\n",
            theclass->getName());
    }
    xsink->raiseException("SHARED-OBJECT-ERROR", "%s cannot "
        "serialize an object of class '%s': the object is shared by every Program of the process",
        qore_shared_object_caller_desc(), theclass->getName());
    return -1;
}

namespace {
//! raises an exception for a C++ exception caught at the boundary of the shared object C++ API (qore#7669); no C++
//! exception leaves it
void qore_shared_object_api_raise(ExceptionSink* xsink, const char* err, const char* desc) noexcept {
    if (!xsink) {
        return;
    }
    try {
        xsink->raiseException(err, "%s", desc);
    } catch (...) {
        // without memory for the exception, nothing more can be reported
    }
}
}

int qore_check_shared_object_submit(const QoreObject* obj, const char* what, ExceptionSink* xsink) {
    assert(xsink);
    if (!obj) {
        return 0;
    }
    try {
        return qore_object_private::get(*obj)->checkSharedSubmitChange(what, xsink);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a change of a shared "
            "object");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "the change of a shared object could not be "
            "checked");
    }
    // fails closed
    return -1;
}

int qore_check_registered_object_submit(const QoreObject* obj, const char* what, ExceptionSink* xsink) {
    assert(xsink);
    assert(what);
    if (!obj) {
        return 0;
    }
    const qore_object_private* priv = qore_object_private::get(*obj);
    if (!priv->isRegistered()) [[likely]] {
        return 0;
    }
    try {
        return priv->checkRegisteredChange(QRCK_DATA, nullptr, 0, what, xsink, true);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a change of a registered "
            "object");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SANDBOX-REGISTRATION-ERROR", "the change of a registered object could "
            "not be checked");
    }
    // fails closed
    return -1;
}

bool qore_caller_creates_shared_objects() {
    // only restricted code creates objects that are not shared (qore#7737): the code of a trusted (governed) sandbox
    // creates shared objects as other trusted code does; fails closed: an object of a caller whose sandbox cannot be
    // resolved is treated as shared
    try {
        return qore_caller_restricted_state() != 1;
    } catch (...) {
        return true;
    }
}

bool qore_caller_can_share_objects() {
    try {
        return qore_caller_may_share_objects();
    } catch (...) {
        // fails closed
        return false;
    }
}

int qore_share_object(QoreObject* obj, ExceptionSink* xsink) {
    return qore_share_object(obj, true, xsink);
}

int qore_share_object(QoreObject* obj, bool checked, ExceptionSink* xsink) {
    assert(xsink);
    if (!obj) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "no object was given to mark as shared");
        return -1;
    }
    try {
        // the C++ code vouches for the members that the builtin class whose method calls it declares, if that class is
        // a class of the object; not for those of the object's class, which can be a subclass that Qore code declares,
        // nor for any when the code runs in no builtin method (qore#8992)
        qore_object_private* priv = qore_object_private::get(*obj);
        const qore_class_private* vouching_cls = qore_innermost_frame_is_builtin() ? runtime_get_class_if_any()
            : nullptr;
        return priv->shareChecked(xsink, checked, vouching_cls);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while marking an object as shared");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "an object could not be marked as shared");
    }
    return -1;
}

bool qore_object_is_shared(const QoreObject* obj) {
    return obj && qore_object_private::get(*obj)->isShared();
}

void qore_mark_process_constant_object(QoreObject* obj) {
    if (obj) {
        qore_object_mark_process_constant(QoreValue(obj));
    }
}

bool qore_object_is_registered(const QoreObject* obj) {
    return obj && qore_object_private::get(*obj)->isRegistered();
}

int qore_check_registered_object_change(const QoreObject* obj, QoreRegisteredChangeKind kind,
        const QoreValue* values, size_t count, const char* what, ExceptionSink* xsink) {
    assert(xsink);
    if (!obj) {
        return 0;
    }
    const qore_object_private* priv = qore_object_private::get(*obj);
    if (!priv->isRegistered()) [[likely]] {
        return 0;
    }
    try {
        return priv->checkRegisteredChange(kind, values, count, what ? what : "change", xsink);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a change of a registered "
            "object");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SANDBOX-REGISTRATION-ERROR", "the change of a registered object could "
            "not be checked");
    }
    // fails closed
    return -1;
}

bool qore_object_private::markRegisteredIfNothingToRead(bool (*reads)(qore_classid_t)) {
    int tid = q_gettid();
    if (rml.hasWriteLock(tid) || rml.hasRSectionLock(tid)) {
        return false;
    }
    QoreVarRWLock& lock = rml;
    if (qore_var_rwlock_ops(&lock).tryrdlock()) {
        return false;
    }
    ON_BLOCK_EXIT_OBJ(lock, &QoreVarRWLock::unlock);
    if (status == OS_DELETED || (data && !data->empty())) {
        return false;
    }
    if (internal_data && internal_data->forEach([](qore_classid_t, const QoreHashNode* h) { return !h->empty(); })) {
        return false;
    }
    if (privateData && privateData->anyEntry(reads)) {
        return false;
    }
    setRegistered();
    clearRegisteredContentsPending();
    return true;
}

bool qore_private_data_is_sandboxed_program(qore_classid_t cid, const AbstractPrivateData* pd) {
    return cid == CID_PROGRAM && pd && qore_program_is_sandboxed(static_cast<const QoreProgram*>(pd));
}

int qore_object_private::isSandboxedProgramHandle(bool wait, std::string* store_desc) {
    // only an object of a class that inherits Program can be one; its class does not change, so this needs no lock, and
    // the lock of another object that a thread holds does not make the walk busy (qore#6948)
    if (!theclass->getClass(CID_PROGRAM)) {
        return 0;
    }
    int tid = q_gettid();
    if (rml.hasWriteLock(tid) || rml.hasRSectionLock(tid)) {
        return -2;
    }
    QoreVarRWLock& lock = rml;
    if (wait) {
        // the walk holds no lock: it waits for the lock of another thread, as for any lock that it reads; a
        // registration of a Program that is busy for a while is not refused for it (qore#6948)
        qore_var_rwlock_ops(&lock).rdlock();
    } else if (qore_var_rwlock_ops(&lock).tryrdlock()) {
        return -1;
    }
    ON_BLOCK_EXIT_OBJ(lock, &QoreVarRWLock::unlock);
    if (status == OS_DELETED || !privateData || (data && !data->empty())) {
        return 0;
    }
    if (internal_data && internal_data->forEach([](qore_classid_t, const QoreHashNode* h) { return !h->empty(); })) {
        return 0;
    }
    AbstractPrivateData* pd = privateData->peekPrivateData(CID_PROGRAM);
    if (!qore_private_data_is_sandboxed_program(CID_PROGRAM, pd)) {
        return 0;
    }
    // the object is not deleted while its lock is held, so the Program is held too
    return qore_program_private::get(*static_cast<QoreProgram*>(pd))->acceptAsHandle(true, store_desc) ? 1 : 2;
}

bool qore_object_private::registeredSlotHolds(const char* key, const QoreValue* slot, const QoreValue& value) const {
    // the member is looked up again: while the lock was released, it can have been removed, and its storage freed
    auto holds = [key, slot, &value](const QoreHashNode* h) -> int {
        if (!h) {
            return 0;
        }
        const HashMember* m = qore_hash_private::get(*h)->findMember(key);
        if (!m || &m->val != slot) {
            return 0;
        }
        return m->val.rawBits() == value.rawBits() ? 1 : -1;
    };
    int rc = holds(data);
    if (!rc && internal_data) {
        internal_data->forEach([&rc, &holds](qore_classid_t, const QoreHashNode* h) { return (rc = holds(h)) != 0; });
    }
    return rc > 0;
}

const QoreHashNode* qore_object_private::registeredSlotHash(const char* key, const QoreValue* slot) const {
    auto holds = [key, slot](const QoreHashNode* h) {
        if (!h) {
            return false;
        }
        const HashMember* m = qore_hash_private::get(*h)->findMember(key);
        return m && &m->val == slot;
    };
    if (holds(data)) {
        return data;
    }
    const QoreHashNode* rv = nullptr;
    if (internal_data) {
        internal_data->forEach([&rv, &holds](qore_classid_t, const QoreHashNode* h) {
            if (holds(h)) {
                rv = h;
                return true;
            }
            return false;
        });
    }
    return rv;
}

QoreValue* qore_object_private::registeredSlotRebind(const char* key, const QoreHashNode* h, bool& no_memory) {
    no_memory = false;
    if (!h) {
        return nullptr;
    }
    QoreHashNode* mh = nullptr;
    if (h == data) {
        mh = data;
    } else if (internal_data) {
        internal_data->forEach([&mh, h](qore_classid_t, QoreHashNode* ih) {
            if (ih == h) {
                mh = ih;
                return true;
            }
            return false;
        });
    }
    if (!mh) {
        return nullptr;
    }
    try {
        HashMember* m = qore_hash_private::get(*mh)->findCreateMember(key);
        if (!m) {
            no_memory = true;
            return nullptr;
        }
        return &m->val;
    } catch (std::bad_alloc&) {
        no_memory = true;
        return nullptr;
    }
}

// \a submit: a submission of work, which the exemption of an update scope of the object's own Program applies to
// (see qore_object_private::registeredCallerDecision())
static int registered_object_mark_store(const QoreObject* parent, const QoreValue value, ExceptionSink* xsink,
        bool submit) {
    assert(xsink);
    if (!parent || !qore_object_private::get(*parent)->isRegistered()) [[likely]] {
        return 0;
    }
    const qore_object_private* ppriv = qore_object_private::get(*parent);
    int decision = ppriv->registeredCallerDecision(submit);
    if (!decision || decision == 2) {
        // code that no sandbox governs, or the object's own class code in an update scope for it: the whole graph of
        // the value is marked before the caller stores it, each object before what it holds is read (qore#7882)
        return qore_registered_mark_before_store(&value, 1, false, "store a value in", parent->getClassName(), xsink,
            {}, false, submit && decision == 2);
    }
    if (decision < 0) {
        ppriv->raiseRegisteredChangeError("store a value in", nullptr, xsink);
        return -1;
    }
    // trusted (governed) code: the value is checked with the rule for the data of a registered object, not marked.
    // The caller checked it before (with qore_check_registered_object_change(), or the core before it called a gate)
    // while the object was not registered, if it was registered meanwhile (see the contract in QoreSharedObject.h):
    // a value marked then would be registered with no check, while the second walk of a governed registration is
    // final only because every governed change of the objects that it marked is checked (qore#7882).  An object value
    // whose contents are still to be read is read first, with the limits of the governed caller; the parent is not
    // read (qore#8153)
    if (value.getType() == NT_OBJECT) {
        const QoreObject* vo = value.get<const QoreObject>();
        if (qore_object_private::get(*vo)->completePendingForGoverned(vo, ppriv, "store a value in", xsink)) {
            return -1;
        }
    }
    try {
        std::string desc;
        int rc = qore_registered_values_check(&value, 1, false, &desc, xsink);
        if (rc) {
            if (rc == -1) {
                ppriv->raiseRegisteredChangeError("store a value in", desc.c_str(), xsink);
            }
            return -1;
        }
    } catch (const std::bad_alloc&) {
        xsink->outOfMemory();
        return -1;
    }
    // the value passed the check: its pinned lists and hashes become part of the graph, so that a write through a
    // weak reference that the caller kept to one applies the rule (qore#8936)
    return qore_registered_mark_stored_pinned(value, xsink);
}

int qore_registered_object_mark_store(const QoreObject* parent, const QoreValue value, ExceptionSink* xsink) {
    return registered_object_mark_store(parent, value, xsink, false);
}

int qore_registered_object_store(const QoreObject* self, QoreRegisteredChangeKind kind, const QoreValue* values,
        size_t count, const char* what, ExceptionSink* xsink, bool submit) {
    assert(xsink);
    if (!self || !qore_object_private::get(*self)->isRegistered()) [[likely]] {
        return 0;
    }
    if (submit) {
        // a submission of work: the exemption of the shared-object rule for an update scope of the object's own
        // Program applies, as in qore_check_registered_object_submit() (qore#8245)
        int rc;
        try {
            rc = qore_object_private::get(*self)->checkRegisteredChange(kind, values, count, what, xsink, true);
        } catch (const std::bad_alloc&) {
            qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a change of a "
                "registered object");
            rc = -1;
        } catch (...) {
            qore_shared_object_api_raise(xsink, "SANDBOX-REGISTRATION-ERROR", "the change of a registered object "
                "could not be checked");
            rc = -1;
        }
        if (rc) {
            return -1;
        }
    } else if (qore_check_registered_object_change(self, kind, values, count, what, xsink)) {
        return -1;
    }
    for (size_t i = 0; i < count; ++i) {
        if (values[i].hasNode() && registered_object_mark_store(self, values[i], xsink, submit)) {
            return -1;
        }
    }
    return 0;
}

int qore_registered_object_store_args(const QoreObject* self, const QoreListNode* args, const char* what,
        ExceptionSink* xsink, bool submit) {
    assert(xsink);
    if (!self || !qore_object_private::get(*self)->isRegistered()) [[likely]] {
        return 0;
    }
    if (!args || args->empty()) {
        return qore_registered_object_store(self, QRCK_ATTACH, nullptr, 0, what, xsink, submit);
    }
    std::vector<QoreValue> attach, data;
    ConstListIterator i(args);
    while (i.next()) {
        const QoreValue v = i.getValue();
        if (!v.hasNode()) {
            continue;
        }
        switch (v.getType()) {
            case NT_OBJECT:
            case NT_FUNCREF:
            case NT_RUNTIME_CLOSURE:
                attach.push_back(v);
                break;
            default:
                data.push_back(v);
                break;
        }
    }
    // a call with no value removes what the object uses (ex: an event queue): a removal
    if (attach.empty() && data.empty()) {
        return qore_registered_object_store(self, QRCK_ATTACH, nullptr, 0, what, xsink, submit);
    }
    if (!attach.empty()
            && qore_registered_object_store(self, QRCK_ATTACH, attach.data(), attach.size(), what, xsink, submit)) {
        return -1;
    }
    if (!data.empty() && qore_registered_object_store(self, QRCK_DATA, data.data(), data.size(), what, xsink, submit)) {
        return -1;
    }
    return 0;
}

static bool qore_governed_attach_by_name(const char* what) noexcept;

//! An entry of the table of the objects that builtin methods pin while they store values that they did not check
//! (qore#6948; see QoreRegisteredStore): the stores of the objects whose address selects the entry, in a list
struct QoreRegisteredStorePinStripe {
    std::mutex m;
    QoreRegisteredStore* head = nullptr;

    void link(QoreRegisteredStore* rs) {
        rs->pin_next = head;
        if (head) {
            head->pin_prev = rs;
        }
        head = rs;
    }

    void unlink(QoreRegisteredStore* rs) {
        if (rs->pin_prev) {
            rs->pin_prev->pin_next = rs->pin_next;
        } else {
            head = rs->pin_next;
        }
        if (rs->pin_next) {
            rs->pin_next->pin_prev = rs->pin_prev;
        }
        rs->pin_prev = rs->pin_next = nullptr;
    }

    //! drops the pins of all threads but \a tid, in a child of fork(), where the other threads do not exist
    /** The pins are on the stacks of their threads, which new threads of the child can get.  A change that code that a
        sandbox governs was making is recorded in the object, as when it ends: it can have been made in part.  Allocates
        no memory, so the change has no description
    */
    void keepThread(int tid) noexcept {
        QoreRegisteredStore* rs = head;
        head = nullptr;
        while (rs) {
            QoreRegisteredStore* next = rs->pin_next;
            if (rs->pin_tid == tid) {
                rs->pin_prev = rs->pin_next = nullptr;
                link(rs);
            } else if (rs->governed_attach) {
                const_cast<qore_object_private*>(qore_object_private::get(*rs->self))->setGovernedAttach(
                    qore_governed_attach_by_name(rs->attach_what));
            }
            rs = next;
        }
    }

#ifdef DEBUG
    //! returns the number of pins of \a obj; the lock must be held
    int dbgCount(const QoreObject* obj) const {
        int rv = 0;
        for (const QoreRegisteredStore* rs = head; rs; rs = rs->pin_next) {
            if (rs->self == obj) {
                ++rv;
            }
        }
        return rv;
    }
#endif
};

namespace {
constexpr unsigned QoreRegisteredStorePinStripes = 16;

//! the index of the entry of the pin table of \a obj
unsigned qore_registered_store_pin_stripe_index(const QoreObject* obj) {
    uintptr_t h = reinterpret_cast<uintptr_t>(obj);
    h ^= h >> 7;
    h ^= h >> 13;
    return (h >> 4) % QoreRegisteredStorePinStripes;
}

//! the pin table
QoreRegisteredStorePinStripe* qore_registered_store_pin_stripes() {
    // never destroyed: a thread can store while the process exits
    static QoreRegisteredStorePinStripe* stripes = new QoreRegisteredStorePinStripe[QoreRegisteredStorePinStripes];
    return stripes;
}

QoreRegisteredStorePinStripe& qore_registered_store_pin_stripe(const QoreObject* obj) {
    return qore_registered_store_pin_stripes()[qore_registered_store_pin_stripe_index(obj)];
}

//! the fork handler of the locks of the entries of the pin table, which are never held together (see
//! QoreForkHandlers.h)
/** A child created with fork() while another thread held one of them would wait for it forever at the first store of a
    builtin method in an object that uses the entry.  The child keeps only the pins of the thread that called fork()
*/
class QoreRegisteredStorePinsForkHandler : public QoreForkHandler {
public:
    QoreRegisteredStorePinsForkHandler() : QoreForkHandler(QFLR_REGISTERED_STORE_PINS, "registered_store_pins"),
            stripes(qore_registered_store_pin_stripes()) {
    }

    void prepare() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (unsigned i = 0; i < QoreRegisteredStorePinStripes; ++i) {
                stripes[i].m.lock();
            }
        }
    }

    void parent() noexcept override {
        if (QFLM_STRIPED == QFLM_ACQUIRE) {
            for (unsigned i = QoreRegisteredStorePinStripes; i; --i) {
                stripes[i - 1].m.unlock();
            }
        }
    }

    void child() noexcept override {
        int tid = qore_fork_get_tid();
        for (unsigned i = QoreRegisteredStorePinStripes; i; --i) {
            QoreRegisteredStorePinStripe& st = stripes[i - 1];
            st.keepThread(tid);
            if (QFLM_STRIPED == QFLM_ACQUIRE) {
                // acquired by this thread in prepare()
                st.m.unlock();
            } else {
                new (&st.m) std::mutex();
            }
        }
    }

private:
    QoreRegisteredStorePinStripe* const stripes;
};

// never destroyed, like the locks that it handles (qore#8458)
QoreNeverDestroyed<QoreRegisteredStorePinsForkHandler> registered_store_pins_fork_handler;
}

QoreRegisteredStore::QoreRegisteredStore(const QoreObject* self) : self(self) {
    if (self) {
        pin();
    }
}

QoreRegisteredStore::QoreRegisteredStore(const QoreObject* self, AttachTag, const char* what) : self(self),
        attach(true), attach_what(what ? what : "change") {
    if (!self) {
        return;
    }
    // the decision of the calling code, as for a change of a registered object, made before the pin, as it can take
    // locks and raise exceptions: code that no sandbox governs, or the code of an update scope of the object, makes a
    // change that a walk need not refuse; fails closed
    int decision;
    try {
        decision = qore_object_private::get(*self)->registeredCallerDecision();
    } catch (...) {
        decision = -1;
    }
    governed_attach = decision && decision != 2;
    if (governed_attach) {
        const QoreProgram* pgm = getProgram();
        if (pgm) {
            attach_has_pgm = true;
            attach_pgm_id = pgm->getProgramId();
        }
    }
    pin();
}

void QoreRegisteredStore::pin() {
    QoreRegisteredStorePinStripe& st = qore_registered_store_pin_stripe(self);
    std::lock_guard<std::mutex> lk(st.m);
    // tested under the lock of the entry, under which every walk marks the object (qore_registered_store_mark()): the
    // store of a registered object checks its values (it is not pinned), and a walk that marks the object while it is
    // pinned sees the pin
    const qore_object_private* opriv = qore_object_private::get(*self);
    was_registered = opriv->isRegistered();
    // under the same lock: a registration that accepts the object as a handle after this sees the pin (qore#9790)
    was_handle = opriv->isRegisteredHandle();
    if (!was_registered) {
        pin_tid = q_gettid();
        st.link(this);
        pinned = true;
    }
}

bool QoreRegisteredStore::record(const QoreListNode* args, const QoreValue* values, size_t count) {
    if (!pinned) {
        return false;
    }
    assert(!rec_args && !rec_values);
    QoreRegisteredStorePinStripe& st = qore_registered_store_pin_stripe(self);
    std::lock_guard<std::mutex> lk(st.m);
    // a walk marked the object since the pin, and did not see the values (they were not recorded): the caller checks
    // them as for a registered object (qore#9569); also a change that attaches code by name, which a governed
    // registration can have marked pending meanwhile (it records nothing)
    if (qore_object_private::get(*self)->isRegistered()) {
        return true;
    }
    if (attach) {
        return false;
    }
    // every walk that marks the object from now on reads them (qore_registered_store_mark())
    rec_args = args;
    rec_values = values;
    rec_count = count;
    return false;
}

void QoreRegisteredStore::unpin(const char* governed_attach) {
    assert(pinned);
    assert(pin_tid == q_gettid());
    QoreRegisteredStorePinStripe& st = qore_registered_store_pin_stripe(self);
    std::lock_guard<std::mutex> lk(st.m);
    if (governed_attach) {
        // under the lock of the entry, before the pin is released: a walk that marks the object after this sees the
        // mark (qore#9569)
        qore_object_mark_governed_attach(self, governed_attach);
    }
    st.unlink(this);
    pinned = false;
    // the values recorded are the caller's: a walk that read them took references
    rec_args = nullptr;
    rec_values = nullptr;
    rec_count = 0;
}

int qore_registered_store_mark(const QoreObject* obj, bool refuse_governed_attach,
        void (*mark)(qore_object_private* opriv, void* arg), void* arg, std::vector<QoreValue>* recorded,
        std::string* attach_desc) {
    assert(obj);
    qore_object_private* opriv = const_cast<qore_object_private*>(qore_object_private::get(*obj));
    QoreRegisteredStorePinStripe& st = qore_registered_store_pin_stripe(obj);
    size_t start = recorded ? recorded->size() : 0;
    // the change of governed code that a pin makes, if any: its description is made with no lock held
    const char* what = nullptr;
    bool has_pgm = false;
    qore_program_id_t pgm_id = 0;
    int rc = 0;
    {
        std::lock_guard<std::mutex> lk(st.m);
        int tid = q_gettid();
        try {
            for (const QoreRegisteredStore* rs = st.head; rs; rs = rs->pin_next) {
                if (rs->self != obj) {
                    continue;
                }
                // code that the store runs: the walk cannot read what the store has not recorded yet, and the store
                // could store after the walk read the object (fails closed)
                if (rs->pin_tid == tid) {
                    rc = -1;
                    break;
                }
                // a change that governed code is attaching by name: no registration accepts the object, as once the
                // change has ended (endAttach()), but for a removal, which fails closed here (qore#9569)
                if (rs->governed_attach) {
                    if (refuse_governed_attach) {
                        what = rs->attach_what;
                        has_pgm = rs->attach_has_pgm;
                        pgm_id = rs->attach_pgm_id;
                        rc = -4;
                        break;
                    }
                    continue;
                }
                // the values that a store recorded: they are in the object once the store has ended, and the walk
                // reads them as its contents now (a store that has not recorded its values sees the mark)
                if (recorded) {
                    if (rs->rec_args) {
                        recorded->push_back(QoreValue(rs->rec_args->refSelf()));
                    }
                    for (size_t i = 0; i < rs->rec_count; ++i) {
                        recorded->push_back(rs->rec_values[i].refSelf());
                    }
                }
            }
        } catch (...) {
            // the references taken are not the last ones (the stores hold theirs), so no destructor runs under the
            // lock
            if (recorded) {
                ExceptionSink lxs;
                for (size_t i = start, e = recorded->size(); i < e; ++i) {
                    (*recorded)[i].discard(&lxs);
                }
                recorded->resize(start);
                lxs.clear();
            }
            return -5;
        }
        // the mark of a change that ended is set before its pin was released, under this lock
        if (!rc && refuse_governed_attach && opriv->hasGovernedAttach()) [[unlikely]] {
            rc = -4;
        }
        if (!rc) {
            // marked with the lock of the entry held: a store that records its values after this sees the mark, and
            // the values of every store that recorded them are in \a recorded
            mark(opriv, arg);
            return 0;
        }
    }
    // not marked: the references taken are released with no lock held
    if (recorded) {
        ExceptionSink xs;
        for (size_t i = start, e = recorded->size(); i < e; ++i) {
            (*recorded)[i].discard(&xs);
        }
        recorded->resize(start);
        xs.clear();
    }
    if (attach_desc && what) {
        try {
            *attach_desc = "code that a sandbox governs is making the change \"";
            *attach_desc += what;
            *attach_desc += "\"";
            if (has_pgm) {
                *attach_desc += " (the code of Program ";
                *attach_desc += std::to_string(pgm_id);
                *attach_desc += ")";
            }
        } catch (...) {
        }
    }
    return rc;
}

//! the description of the change \a what that code that a sandbox governs made, the code of the Program \a pgm_id if
//! \a has_pgm; may throw std::bad_alloc
static std::string qore_governed_change_desc(const char* what, bool has_pgm, qore_program_id_t pgm_id) {
    std::string desc = "code that a sandbox governs made the change \"";
    desc += what;
    desc += "\"";
    if (has_pgm) {
        desc += " (the code of Program ";
        desc += std::to_string(pgm_id);
        desc += ")";
    }
    return desc;
}

//! true if the governed change \a what attaches code by name (an import or a module load), which makes no Program a
//! sandboxed one; a parse or a commit makes it one (see AG_GOVERNED_ATTACH_BY_NAME); the texts are those of the
//! QoreRegisteredAttach objects of the parse and commit methods of Program
static bool qore_governed_attach_by_name(const char* what) noexcept {
    return !what || (strcmp(what, "parse code into") && strcmp(what, "commit code into"));
}

int QoreRegisteredStore::checkHandle(const char* what, ExceptionSink* xsink) const {
    if (!was_handle || !governed_attach) [[likely]] {
        return 0;
    }
    // the Program's own code can parse into it (with PO_ALLOW_REPARSE), and so can host code that acts for code that a
    // sandbox governs, as an application compiles the code of its tenants (see qore_program_check_governed_text())
    if (!qore_governed_attach_by_name(what)) {
        if (qore_unrestricted_code_makes_call()) {
            return 0;
        }
        // with a reference: another thread can delete the object now, which holds no Program then
        ReferenceHolder<QoreProgram> pgm(static_cast<QoreProgram*>(
            qore_object_private::get(*self)->getScanPrivateData(CID_PROGRAM)), xsink);
        if (pgm && qore_program_own_or_host_call(*pgm)) {
            return 0;
        }
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s an object of class '%s' that a process-wide "
        "registration accepted as the handle of a sandboxed Program: the calling code is governed by a sandbox, and "
        "what it attaches would run for whoever reaches the Program through the registry; let code that no sandbox "
        "governs make the change", what ? what : "change", self->getClassName());
    return -1;
}

bool qore_program_private_base::acceptAsHandle(bool mark, std::string* desc) {
    const char* what;
    qore_program_id_t pgm_id;
    bool has_pgm;
    {
        std::lock_guard<std::mutex> lk(handle_lock);
        if (!governed_store_what) {
            if (mark) {
                // fork() waits for the change (see recordLock())
                std::lock_guard<std::mutex> rl(threadContainerLock());
                registered_handle = true;
            }
            return true;
        }
        what = governed_store_what;
        pgm_id = governed_store_pgm_id;
        has_pgm = governed_store_has_pgm;
    }
    if (desc) {
        try {
            *desc = qore_governed_change_desc(what, has_pgm, pgm_id);
        } catch (const std::bad_alloc&) {
            // refused without the cause
            desc->clear();
        }
    }
    return false;
}

bool qore_program_private_base::noteGovernedStore(const char* what, const QoreProgram* caller) {
    std::lock_guard<std::mutex> lk(handle_lock);
    if (registered_handle) {
        return false;
    }
    // the first store is kept: it is the cause
    if (!governed_store_what) {
        // fork() waits for the change (see recordLock())
        std::lock_guard<std::mutex> rl(threadContainerLock());
        governed_store_what = what;
        governed_store_has_pgm = caller != nullptr;
        governed_store_pgm_id = caller ? caller->getProgramId() : 0;
    }
    return true;
}

//! true while no code of the process can be governed: no sandbox was ever created and no Program ever restricted
/** Both flags are needed: code that may not read external information counts as governed also without a sandbox (see
    qore_registered_caller_decision()).  Both are set before what they tell of can be seen, and are never cleared
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_no_governed_code_seen() {
    if (qore_sandbox_seen() || qore_program_restrictions_seen.load(std::memory_order_relaxed)) {
        return false;
    }
#ifdef DEBUG
    return qore_dbg_sandbox_fast_path_allowed();
#else
    return true;
#endif
}

//! true if no argument can hold code or an object: such a store passes whoever makes it, so the caller is not judged
static bool qore_scalar_args(const QoreListNode* args) {
    ConstListIterator i(args);
    while (i.next()) {
        switch (i.getValue().getType()) {
            case NT_NOTHING:
            case NT_NULL:
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_STRING:
            case NT_DATE:
            case NT_BINARY:
                break;
            default:
                return false;
        }
    }
    return true;
}

bool qore_program_change_allowed(const QoreObject* self, const QoreProgram* p) {
    // a process without a sandbox or a restriction: the answer that the decision below gives (qore#7374)
    if (qore_no_governed_code_seen()) {
        return true;
    }
    // the decision of the calling code, as for an attach by name (see QoreRegisteredStore); fails closed
    int decision;
    try {
        decision = self ? qore_object_private::get(*self)->registeredCallerDecision()
            : qore_registered_caller_decision();
    } catch (...) {
        decision = -1;
    }
    // a call that runs in the Program is governed if the Program is sandboxed, whoever made it
    return !decision || decision == 2 || qore_program_own_or_host_call(p);
}

//! the check of a store that code of \a caller makes, which may not change \a p freely
static int check_governed_store_intern(const QoreObject* self, QoreProgram* p, const QoreListNode* args,
        const char* what, const QoreProgram* caller, ExceptionSink* xsink) {
    std::string desc;
    try {
        int rc = qore_plain_args_check(args, &desc, xsink);
        if (rc != -1) {
            return rc ? -1 : 0;
        }
    } catch (const std::bad_alloc&) {
        // fails closed
        xsink->outOfMemory();
        return -1;
    }
    if (qore_program_private::get(*p)->noteGovernedStore(what, caller)) {
        return 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s an object of class '%s' with %s: a process-wide "
        "registration accepted the object as the handle of a sandboxed Program, the calling code is governed by a "
        "sandbox, and code or an object that it stores there would be used by whoever reaches the Program through "
        "the registry; store plain data, or let code that no sandbox governs make the change", what,
        self ? self->getClassName() : "Program", desc.c_str());
    return -1;
}

int qore_program_check_governed_store(const QoreObject* self, QoreProgram* p, const QoreListNode* args,
        const char* what, ExceptionSink* xsink) {
    // the test of the process first: it costs less than a look at the values
    if (!args || qore_no_governed_code_seen() || qore_scalar_args(args)
            || qore_program_change_allowed(self, p)) [[likely]] {
        return 0;
    }
    return check_governed_store_intern(self, p, args, what, qore_program_change_caller(p), xsink);
}

int qore_program_check_governed_store_value(QoreProgram* p, const QoreProgram* writer, const QoreValue& val,
        const char* what, ExceptionSink* xsink) {
    if (!val.hasNode()) {
        return 0;
    }
    // a writer other than the Program is judged itself: the builtin has entered the Program already, whose sandbox
    // would then govern the store of any code, also that of the host
    const bool own = !writer || writer == p;
    if (own ? qore_program_change_allowed(nullptr, p) : !qore_program_is_sandboxed(writer)) {
        return 0;
    }
    ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
    args->push(val.refSelf(), xsink);
    return *xsink ? -1
        : check_governed_store_intern(nullptr, p, *args, what, own ? qore_program_change_caller(p) : writer, xsink);
}

int qore_program_check_governed_text(QoreProgram* p, const char* what, ExceptionSink* xsink) {
    if (qore_program_change_allowed(nullptr, p) || qore_unrestricted_code_makes_call()
            || qore_program_private::get(*p)->noteGovernedStore(what, qore_program_change_caller(p))) {
        return 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s a Program that a process-wide registration accepted "
        "as the handle of a sandboxed Program: the calling code is governed by a sandbox, and the closure would run as "
        "the Program's own code, or the reference or the assignment would change the Program's data, for whoever "
        "reaches the Program through the registry; let code that no sandbox governs make the change", what);
    return -1;
}

int qore_program_check_governed_change(QoreProgram* p, const char* what, ExceptionSink* xsink) {
    if (qore_program_change_allowed(nullptr, p)
            || qore_program_private::get(*p)->noteGovernedStore(what, qore_program_change_caller(p))) {
        return 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s a Program that a process-wide registration accepted "
        "as the handle of a sandboxed Program: the calling code is governed by a sandbox, and the change would affect "
        "whoever reaches the Program through the registry; let code that no sandbox governs make the change", what);
    return -1;
}

int qore_program_check_governed_parse(QoreProgram* p, ExceptionSink* xsink) {
    if (qore_program_change_allowed(nullptr, p) || qore_unrestricted_code_makes_call()
            || !qore_program_private::get(*p)->isRegisteredHandle()) {
        return 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot parse code into a Program that a process-wide "
        "registration accepted as the handle of a sandboxed Program: the calling code is governed by a sandbox, and "
        "the code would run as the Program's own for whoever reaches the Program through the registry; let code that "
        "no sandbox governs make the change");
    return -1;
}

int qore_program_check_governed_debug(QoreProgram* p, const char* what, ExceptionSink* xsink) {
    if (qore_program_change_allowed(nullptr, p)
            || qore_program_private::get(*p)->noteGovernedStore(what, qore_program_change_caller(p))) {
        return 0;
    }
    xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "cannot %s a Program through the debugging API: a "
        "process-wide registration accepted it as the handle of a sandboxed Program, the calling code is governed by a "
        "sandbox, and the change would affect whoever reaches the Program through the registry; let code that no "
        "sandbox governs make the change", what);
    return -1;
}

bool qore_registered_store_governed_attach(const QoreObject* obj, std::string* attach_desc,
        QoreGovernedAttachTest test) {
    assert(obj);
    QoreRegisteredStorePinStripe& st = qore_registered_store_pin_stripe(obj);
    const char* what = nullptr;
    bool has_pgm = false;
    qore_program_id_t pgm_id = 0;
    {
        std::lock_guard<std::mutex> lk(st.m);
        for (const QoreRegisteredStore* rs = st.head; rs; rs = rs->pin_next) {
            // a governed parse or commit that runs now is tested as one that has ended: it makes the Program a
            // sandboxed one, which is accepted as a handle (as the mark that its end sets is not by name); it counts
            // for an object that is no handle
            if (rs->self == obj && rs->governed_attach
                    && (test == QGAT_ANY || qore_governed_attach_by_name(rs->attach_what))) {
                what = rs->attach_what;
                has_pgm = rs->attach_has_pgm;
                pgm_id = rs->attach_pgm_id;
                break;
            }
        }
        // the mark of a change that ended is set before its pin is released, under this lock
        if (!what) {
            const qore_object_private* opriv = qore_object_private::get(*obj);
            if (test == QGAT_ANY ? opriv->hasGovernedAttach() : opriv->hasGovernedAttachByName()) {
                return true;
            }
            if (test == QGAT_MARK_HANDLE) {
                const_cast<qore_object_private*>(opriv)->setRegisteredHandle();
            }
            return false;
        }
    }
    if (attach_desc) {
        try {
            *attach_desc = "code that a sandbox governs is making the change \"";
            *attach_desc += what;
            *attach_desc += "\"";
            if (has_pgm) {
                *attach_desc += " (the code of Program ";
                *attach_desc += std::to_string(pgm_id);
                *attach_desc += ")";
            }
        } catch (...) {
        }
    }
    return true;
}

#ifdef DEBUG
int qore_dbg_registered_store_stripe(const QoreObject* obj) {
    return (int)qore_registered_store_pin_stripe_index(obj);
}

int qore_dbg_registered_store_pins(const QoreObject* obj) {
    QoreRegisteredStorePinStripe& st = qore_registered_store_pin_stripe(obj);
    std::lock_guard<std::mutex> lk(st.m);
    return st.dbgCount(obj);
}
#endif

#ifdef DEBUG
namespace {
//! the code that the next store of a builtin method of the thread runs once after its check (tests, qore#6948)
constinit thread_local ResolvedCallReferenceNode* qore_dbg_registered_store_hook = nullptr;
//! true if the hook runs before the store records its values on its pin (QoreRegisteredStore::record(); qore#9569)
constinit thread_local bool qore_dbg_registered_store_hook_before_record = false;

//! releases a hook that the thread set and no store used when the thread ends
void qore_dbg_release_registered_store_hook(void*) {
    qore_dbg_set_registered_store_hook(nullptr);
}
}

void qore_dbg_set_registered_store_hook(ResolvedCallReferenceNode* hook, bool before_record) {
    static std::once_flag cleanup_once;
    if (hook) {
        std::call_once(cleanup_once, [] () {
            tclist.push(qore_dbg_release_registered_store_hook, nullptr);
        });
    }
    if (qore_dbg_registered_store_hook) {
        ExceptionSink xsink;
        qore_dbg_registered_store_hook->deref(&xsink);
        xsink.clear();
    }
    qore_dbg_registered_store_hook = hook;
    qore_dbg_registered_store_hook_before_record = before_record;
}

int qore_dbg_run_registered_store_hook(ExceptionSink* xsink, bool before_record) {
    if (!qore_dbg_registered_store_hook || before_record != qore_dbg_registered_store_hook_before_record) [[likely]] {
        return 0;
    }
    ReferenceHolder<ResolvedCallReferenceNode> hook(qore_dbg_registered_store_hook, xsink);
    qore_dbg_registered_store_hook = nullptr;
    hook->execValue(nullptr, xsink).discard(xsink);
    return *xsink ? -1 : 0;
}
#endif

void QoreRegisteredStore::endAttach(const char* what, bool attaches) {
    // a walk does not read code attached by name (a function, a global, a class, a module, parsed code), so the object
    // records a change of governed code instead, before the pin is released: every registration that reads the object
    // after it fails, as one that found the pin did (qore#9569).  The change is not refused: it was made to an object
    // that was not registered when it started, as a change made before any registration is, and refusing it after it
    // was made would leave it in the object while its caller is told that it was refused (qore#6948)
    assert(attach);
    if (!pinned) {
        return;
    }
    // a removal attaches nothing that a registry could get; code that no sandbox governs, or the code of an update
    // scope of the object, records nothing (the decision made when the pin was made); also a change that raised an
    // exception is recorded: it can have been made in part (fails closed)
    unpin((attaches && governed_attach) ? (what ? what : "change") : nullptr);
}

namespace {
//! the description of the change that marked an object (qore#9569; see qore_object_mark_governed_attach())
struct QoreGovernedAttachRecord {
    //! the description of the change (a string literal of the builtin method, ex: "import a function into")
    const char* what;
    //! the ID of the Program of the governed code that made the change
    qore_program_id_t pgm_id;
    //! true if the Program of the code is known
    bool has_pgm;
    //! true if the change was not a parse or a commit (see AG_GOVERNED_ATTACH_BY_NAME)
    bool by_name = false;
};

//! the descriptions of the changes that marked the objects that exist (qore#9569); an entry is removed by the
//! destructor of its object, so that an object created later at the same address does not get it
// never destroyed: code run at exit can use it (qore#8450)
QoreNeverDestroyed<std::mutex> qore_governed_attach_lock_storage;
std::mutex& qore_governed_attach_lock = qore_governed_attach_lock_storage.value;
std::unordered_map<const QoreObject*, QoreGovernedAttachRecord>* qore_governed_attach_records = nullptr;
// the destructor of every object that is destroyed takes the lock (see QoreForkHandlers.h)
QoreNeverDestroyed<QoreForkStdMutex> governed_attach_records_fork_handler(qore_governed_attach_lock,
    QFLR_GOVERNED_ATTACH_RECORDS, "governed_attach_records");
}

void qore_object_mark_governed_attach(const QoreObject* obj, const char* what) noexcept {
    assert(obj);
    // a parse or a commit also makes the Program a sandboxed one (see qore_governed_attach_by_name())
    bool by_name = qore_governed_attach_by_name(what);
    // the mark first: it is what every walk tests, and it is set even if the description cannot be kept
    const_cast<qore_object_private*>(qore_object_private::get(*obj))->setGovernedAttach(by_name);
    try {
        const QoreProgram* pgm = getProgram();
        std::lock_guard<std::mutex> lk(qore_governed_attach_lock);
        if (!qore_governed_attach_records) {
            qore_governed_attach_records = new std::unordered_map<const QoreObject*, QoreGovernedAttachRecord>;
        }
        // the first change is kept: it is the cause; but for a parse or a commit, which a change by name replaces, as
        // that change is the cause that a Program that the parse made sandboxed is refused for
        QoreGovernedAttachRecord r{what, pgm ? pgm->getProgramId() : 0, pgm != nullptr, by_name};
        auto i = qore_governed_attach_records->emplace(obj, r);
        if (!i.second && by_name && !i.first->second.by_name) {
            i.first->second = r;
        }
    } catch (...) {
    }
}

std::string qore_object_governed_attach_desc(const QoreObject* obj) {
    QoreGovernedAttachRecord r;
    {
        std::lock_guard<std::mutex> lk(qore_governed_attach_lock);
        if (!qore_governed_attach_records) {
            return std::string();
        }
        auto i = qore_governed_attach_records->find(obj);
        if (i == qore_governed_attach_records->end()) {
            return std::string();
        }
        r = i->second;
    }
    return qore_governed_change_desc(r.what, r.has_pgm, r.pgm_id);
}

bool qore_object_has_governed_attach(const QoreObject* obj) {
    return obj && qore_object_private::get(*obj)->hasGovernedAttach();
}

//! removes the description of the change that marked \a obj when it is destroyed (qore#9569)
static void qore_object_forget_governed_attach(const QoreObject* obj) noexcept {
    std::lock_guard<std::mutex> lk(qore_governed_attach_lock);
    if (qore_governed_attach_records) {
        qore_governed_attach_records->erase(obj);
    }
}

int qore_registered_object_hand_out(const QoreObject* parent, const QoreValue child, ExceptionSink* xsink) {
    assert(xsink);
    if (!parent || !qore_object_private::get(*parent)->isRegistered()) [[likely]] {
        return 0;
    }
    // each object is marked as it is found, before what it holds is read; fails closed: an exception is raised if the
    // graph cannot be marked in full; for code that a sandbox governs, the walk stops at the limits of its sandbox
    // (qore#7882)
    int decision = qore_object_private::get(*parent)->registeredCallerDecision();
    const bool governed = decision != 0 && decision != 2;
    QoreRegisteredMarkFailure fail;
    // a value that a store of code that no sandbox governs in the object would refuse is not handed out, whatever code
    // asks first: the object keeps the value and hands it out to other code later (qore#9346)
    if (qore_sandbox_mark_registered_values(&child, 1, governed, fail, xsink, false, false, nullptr, nullptr, nullptr,
            true)) {
        try {
            std::string desc = qore_registered_mark_failure_desc(fail);
            if (qore_registered_mark_failure_is_bound(fail.reason)) {
                // a bound of the walk, which the error names (qore#6947)
                xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "an object of class '%s' that a process-wide "
                    "registration accepted cannot hand out %s", parent->getClassName(), desc.c_str());
            } else {
                xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "an object of class '%s' that a process-wide "
                    "registration accepted cannot hand out a value whose objects cannot all be marked as registered: "
                    "%s", parent->getClassName(), desc.c_str());
            }
        } catch (...) {
            xsink->outOfMemory();
        }
        return -1;
    }
    return 0;
}

int qore_check_shared_object_change(const QoreObject* obj, const char* what, ExceptionSink* xsink) {
    assert(xsink);
    if (!obj) {
        return 0;
    }
    try {
        return qore_object_private::get(*obj)->checkSharedMethodChange(what ? what : "change the object", xsink);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a change of a shared "
            "object");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "the change of a shared object could not be "
            "checked");
    }
    // fails closed
    return -1;
}

int qore_check_shared_object_update(const QoreObject* obj, const char* what, ExceptionSink* xsink) {
    assert(xsink);
    if (!obj) {
        return 0;
    }
    try {
        return qore_object_private::get(*obj)->checkSharedUpdateChange(what ? what : "change", xsink);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a change of a shared "
            "object");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "the change of a shared object could not be "
            "checked");
    }
    // fails closed
    return -1;
}

int qore_check_shared_object_callback(const QoreObject* obj, const ResolvedCallReferenceNode* callback,
        const char* what, ExceptionSink* xsink) {
    assert(xsink);
    if (!obj) {
        return 0;
    }
    try {
        return qore_object_private::get(*obj)->checkSharedCallback(callback, what ? what : "run code", xsink);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory while checking a callback of a shared "
            "object");
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "the callback of a shared object could not be "
            "checked");
    }
    // fails closed
    return -1;
}

QoreValue qore_update_shared_object(QoreObject* obj, q_shared_object_update_t update, void* arg,
        ExceptionSink* xsink) {
    assert(xsink);
    if (!obj || !update) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", obj
            ? "no update was given for the update scope of a shared object"
            : "no object was given for an update scope");
        return QoreValue();
    }
    // the scope ends on every path out of runSharedUpdateNative(), also when the update throws a C++ exception
    try {
        return qore_object_private::get(*obj)->runSharedUpdateNative(update, arg, xsink);
    } catch (const std::bad_alloc&) {
        qore_shared_object_api_raise(xsink, "OUT-OF-MEMORY", "out of memory in the update scope of a shared object");
    } catch (const std::exception& e) {
        try {
            xsink->raiseException("SHARED-OBJECT-ERROR", "the C++ update of a shared object of class '%s' threw a "
                "C++ exception: %s", obj->getClassName(), e.what());
        } catch (...) {
            // without memory for the exception, nothing more can be reported
        }
    } catch (...) {
        qore_shared_object_api_raise(xsink, "SHARED-OBJECT-ERROR", "the C++ update of a shared object threw a C++ "
            "exception");
    }
    return QoreValue();
}

void qore_object_private::takeAccessorMembersForMerge(QoreHashNode* h, ReferenceHolder<QoreHashNode>& ext) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (!cls->mayHaveMemberAccessors()) {
        return;
    }
    // collect the keys first, as the hash is modified
    std::vector<std::string> keys;
    {
        ConstHashIterator hi(h);
        while (hi.next()) {
            if (cls->findAccessorMember(hi.getKey())) {
                keys.push_back(hi.getKey());
            }
        }
    }
    if (keys.empty()) {
        return;
    }
    ext = new QoreHashNode(autoTypeInfo);
    for (const std::string& key : keys) {
        // moving the value between the hashes cannot raise an exception
        qore_hash_private::get(**ext)->setKeyValueIntern(key.c_str(), h->takeKeyValue(key.c_str()));
    }
}

qore_object_lock_handoff_helper::qore_object_lock_handoff_helper(qore_object_private* n_pobj, LValueHelper& lvh)
        : pobj(n_pobj), vl(lvh.vl) {
    if (pobj->obj == qore_auto_vlock_ops(vl).getObject()) {
        assert(qore_auto_vlock_ops(vl).getRWL() == &pobj->rml);
        qore_auto_vlock_ops(vl).clear();
        return;
    }

    // reference current object
    pobj->obj->tRef();

    // the lock of the changes through weak references first: the object lock is never taken with it held
    lvh.releaseWeakWrite();

    // unlock previous lock and release from AutoVLock structure
    vl.del();

    // lock current object
    qore_var_rwlock_ops(pobj->rml).wrlock();
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int qore_object_private::mergeAccessorMembersImpl(const QoreHashNode* ext, const qore_class_private* class_ctx,
        AutoVLock& vl, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    // keep the object while no lvalue lock holds it
    ReferenceHolder<QoreObject> holder(static_cast<QoreObject*>(obj->refSelf()), xsink);
    vl.del();
    const qore_class_private* cls = qore_class_private::get(*theclass);
    size_t count = 0;
    ConstHashIterator hi(ext);
    while (hi.next()) {
        if constexpr (Lexical) {
            if (++count % 100 == 0 && qore_check_cancel(xsink, "object merge")) {
                return -1;
            }
        }
        const char* key = hi.getKey();
        const QoreTypeInfo* mti = nullptr;
        const qore_class_private* member_class_ctx = nullptr;
        if (checkMemberAccessGetTypeInfo(xsink, key, class_ctx, member_class_ctx, mti)) {
            return -1;
        }
        const QoreMemberInfo* ami = cls->findAccessorMember(key);
        assert(ami);
        ValueHolder v(hi.getReferenced(), xsink);
        // the declared type is checked as for an assignment
        if constexpr (Lexical) {
            QoreTypeInfo::acceptInputMember(mti, key, *v, xsink, policy);
        } else {
            QoreTypeInfo::acceptInputMember(mti, key, *v, xsink);
        }
        if (*xsink || cls->evalMemberAccessorSet(obj, key, *ami, *v, xsink)) {
            return -1;
        }
    }
    return 0;
}

int qore_object_private::mergeAccessorMembers(const QoreHashNode* ext, const qore_class_private* class_ctx,
        AutoVLock& vl, ExceptionSink* xsink) {
    return mergeAccessorMembersImpl<false>(ext, class_ctx, vl, xsink, {});
}

int qore_object_private::mergeAccessorMembers(const QoreHashNode* ext, const qore_class_private* class_ctx,
        AutoVLock& vl, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) {
    return mergeAccessorMembersImpl<true>(ext, class_ctx, vl, xsink, policy);
}

//! checks the value of a member merged into an object whose type can bind a reference, with the object's lock held
/** The value is checked with a probe: a reference element that is not in \a bound, the references bound before the
    lock was taken (qore_object_private::mergeBindReferences()), raises REFERENCE-BIND-ERROR, as binding it under the
    object's lock can deadlock (qore#7391)

    @return -1 if the merge must stop (an exception was raised), 0 if not
*/
template <bool Lexical>
static QORE_INTERN_NOINLINE QORE_INTERN_COLD int mergeCheckBoundMember(const QoreTypeInfo* ti, const char* key,
        ValueHolder& qv, ExceptionSink* xsink, LexicalSemanticPolicy policy, const QoreReferenceBindPairList* bound) {
    // the object's lock is held
    QoreReferenceBindProbe probe(nullptr, bound, true);
    if constexpr (Lexical) {
        QoreTypeInfo::acceptInputMember(ti, key, *qv, xsink, policy);
    } else {
        QoreTypeInfo::acceptInputMember(ti, key, *qv, xsink);
    }
    probe.uninstall();
    if (probe.recorded()) {
        // the references are also held by the value, so their release here frees nothing
        probe.pairs.release(xsink);
        if (!*xsink) {
            xsink->raiseException("REFERENCE-BIND-ERROR", "internal error: a reference element of the value of member "
                "'%s' of type '%s' merged into an object was not bound before the object was locked", key,
                QoreTypeInfo::getName(ti));
        }
        return -1;
    }
    return *xsink ? -1 : 0;
}

template <bool Lexical>
int qore_object_private::mergeConvertIterators(const QoreHashNode*& h, ReferenceHolder<QoreHashNode>& converted,
        const qore_class_private* class_ctx, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    // returns the type of the member if its value can hold an iterator that the type reads, otherwise nullptr; the
    // errors of the access are raised by the merge itself
    auto get_type = [&](const char* key, const QoreValue& value) -> const QoreTypeInfo* {
        // the value is looked at first, as finding the type of the member costs more
        const qore_type_t t = value.getType();
        if (t == NT_OBJECT) {
            bool priv;
            if (!value.get<const QoreObject>()->getClass()->getClass(*QC_ABSTRACTITERATOR, priv)) {
                return nullptr;
            }
        } else if ((t != NT_LIST && t != NT_HASH && t != NT_WEAKREF_LIST && t != NT_WEAKREF_HASH)
            || QoreTypeInfo::storeValueIsPlain(value)) {
            return nullptr;
        }
        ExceptionSink check_xsink;
        const QoreTypeInfo* ti = nullptr;
        const qore_class_private* member_class_ctx = nullptr;
        if (checkMemberAccessGetTypeInfo(&check_xsink, key, class_ctx, member_class_ctx, ti)) {
            check_xsink.clear();
            return nullptr;
        }
        // no iterator is read for this type; "auto", for example, keeps the value as it is, and other types read only a
        // value that is an iterator itself
        const signed char check = QoreTypeInfo::getStoreCheck(ti);
        if (check == QoreTypeInfo::StoreCheckPlain || (check == QoreTypeInfo::StoreCheckIterator && t != NT_OBJECT)) {
            return nullptr;
        }
        return t == NT_OBJECT || QoreTypeInfo::storeMayReadIterator(ti, value) ? ti : nullptr;
    };
    const qhlist_t& members = qore_hash_private::get(*h)->member_list;
    {
        // the types first: no access is checked while the changes through weak references are kept out
        std::vector<std::pair<const QoreTypeInfo*, const HashMember*>> todo;
        for (const HashMember* m : members) {
            if (const QoreTypeInfo* ti = get_type(m->key.c_str(), m->val)) {
                todo.emplace_back(ti, m);
            }
        }
        // for all members together, as this ends at the first one that has to be converted; forgotten before any
        // conversion runs code
        QoreStoreContainers found;
        if (std::none_of(todo.begin(), todo.end(), [&found](const auto& i) {
                return QoreTypeInfo::storeReadsIterator(i.first, i.second->val, found);
            })) {
            return 0;
        }
    }
    // without a type: the values converted are not of the type that the members of the operand have
    ReferenceHolder<QoreHashNode> rv(new QoreHashNode(autoTypeInfo), xsink);
    ConstHashIterator hi(h);
    while (hi.next()) {
        ValueHolder qv(hi.getReferenced(), xsink);
        // each member that holds an iterator is converted, also if it is the value of another one
        const qore_type_t t = qv->getType();
        if ((t == NT_LIST || t == NT_HASH) && qore_check_walk_limits(xsink, "type conversion", 1)) {
            return -1;
        }
        const QoreTypeInfo* ti = get_type(hi.getKey(), *qv);
        if (ti && QoreTypeInfo::storeReadsIterator(ti, *qv)) {
            // a sink of its own tells the errors of the conversion from an exception that the caller's sink holds
            ExceptionSink convert_xsink;
            if constexpr (Lexical) {
                QoreTypeInfo::acceptInputMember(ti, hi.getKey(), *qv, &convert_xsink, policy);
            } else {
                QoreTypeInfo::acceptInputMember(ti, hi.getKey(), *qv, &convert_xsink);
            }
            if (convert_xsink) {
                xsink->assimilate(convert_xsink);
                return -1;
            }
        }
        // a new hash replaces no value
        qore_hash_private::get(**rv)->setKeyValueIntern(hi.getKey(), qv.release());
    }
    converted = rv.release();
    h = *converted;
    return 0;
}

template <bool Lexical>
QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_object_private::mergeBindReferences(const QoreHashNode* h,
        const qore_class_private* class_ctx, const AutoVLock& vl, QoreReferenceBindPairList& bound,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    // the references are recorded by one probe, which records each one once; the object's lock is not held yet,
    // but the lvalue that holds the object can be locked
    QoreReferenceBindProbe probe(nullptr, &bound, static_cast<bool>(vl));
    {
        // the errors of the access and of the type checks are raised by the merge itself
        ExceptionSink check_xsink;
        ConstHashIterator hi(h);
        while (hi.next()) {
            const QoreTypeInfo* ti = nullptr;
            const qore_class_private* member_class_ctx = nullptr;
            if (checkMemberAccessGetTypeInfo(&check_xsink, hi.getKey(), class_ctx, member_class_ctx, ti)) {
                check_xsink.clear();
                continue;
            }
            if (!QoreTypeInfo::mayBindReference(ti)) {
                continue;
            }
            // the value is checked as the merge checks it, on a reference of its own
            ValueHolder qv(hi.getReferenced(), xsink);
            if constexpr (Lexical) {
                QoreTypeInfo::acceptInputMember(ti, hi.getKey(), *qv, &check_xsink, policy);
            } else {
                QoreTypeInfo::acceptInputMember(ti, hi.getKey(), *qv, &check_xsink);
            }
            check_xsink.clear();
        }
    }
    probe.uninstall();
    if (!probe.recorded()) {
        return 0;
    }
    if (vl) {
        // binding a reference with the lvalue lock held can deadlock
        probe.pairs.release(xsink);
        xsink->raiseException("REFERENCE-BIND-ERROR", "internal error: a reference element of a value merged into an "
            "object of class '%s' cannot be bound while the lvalue that holds the object is locked",
            theclass->getName());
        return -1;
    }
    // the references are bound with no lock held, in the order in which the check found them; a sink of their own
    // tells their errors from an exception that the caller's sink holds already
    {
        QoreReferenceBindProbeSuspend suspend;
        ExceptionSink bind_xsink;
        for (size_t i = 0, e = probe.pairs.size(); i < e; ++i) {
            qore_reference_bind_pair(probe.pairs[i], &bind_xsink);
            if (bind_xsink) {
                probe.pairs.release(xsink);
                xsink->assimilate(bind_xsink);
                return -1;
            }
        }
    }
    probe.pairs.moveTo(bound);
    return 0;
}

bool qore_object_private::mergeMayBindReference(const QoreValue& src) const {
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        class_ctx = nullptr;
    }
    ExceptionSink check_xsink;
    auto may_bind = [&](const QoreHashNode* h) -> bool {
        ConstHashIterator hi(h);
        while (hi.next()) {
            const QoreTypeInfo* ti = nullptr;
            const qore_class_private* member_class_ctx = nullptr;
            if (checkMemberAccessGetTypeInfo(&check_xsink, hi.getKey(), class_ctx, member_class_ctx, ti)) {
                // the merge raises the error
                check_xsink.clear();
                continue;
            }
            if (QoreTypeInfo::mayBindReference(ti)) {
                return true;
            }
        }
        return false;
    };
    switch (src.getType()) {
        case NT_HASH:
            return may_bind(src.get<const QoreHashNode>());
        case NT_OBJECT: {
            const qore_object_private& o = *qore_object_private::get(*src.get<const QoreObject>());
            QoreSafeVarRWReadLocker sl(o.rml);
            return o.status != OS_DELETED && may_bind(o.data);
        }
        default:
            return false;
    }
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void qore_object_private::mergeInternImpl(ExceptionSink* xsink, const QoreHashNode* h, bool& check_recursive,
        const qore_class_private* class_ctx, SafeDerefHelper& sdh, const QoreHashNode* new_internal_data,
        LexicalSemanticPolicy policy, SandboxWrite sandbox_write, const QoreReferenceBindPairList* bound,
        uint8_t prepared_state) {
    //printd(5, "qore_object_private::merge() obj: %p\n", obj);

    QoreHashNode* id = nullptr;
    const qore_class_private* old_member_class_ctx = nullptr;
    // read once, with the object's lock held (a registration takes it); a lent object holds no container that a weak
    // reference of its borrower designates either (qore#9701)
    const uint8_t gate = write_gate.load(std::memory_order_acquire);
    const bool reg = gate & WG_REGISTERED;
    const bool lent = (gate & WG_MORE_RULES) && hasLentMembers();
    // an object that got one of its rules since the values were prepared prepares them here
    const bool prepared = !(gate & (WG_REGISTERED | WG_MORE_RULES) & ~prepared_state);

    if (h) {
        size_t count = 0;
        ConstHashIterator hi(h);
        while (hi.next()) {
            if constexpr (Lexical) {
                if (++count % 100 == 0 && qore_check_cancel(xsink, "object merge")) {
                    return;
                }
            }
            const QoreTypeInfo* ti = nullptr;

            // check member status
            const qore_class_private* member_class_ctx = nullptr;
            if (checkMemberAccessGetTypeInfo(xsink, hi.getKey(), class_ctx, member_class_ctx, ti, sandbox_write)) {
                return;
            }

            // check type compatibility and perform type translations, if any; the outcome must reflect only this
            // type check (see ScopedTypeCheckSink), otherwise a caller with a long-lived sink has the merge
            // silently abandoned partway through
            ValueHolder qv(hi.getReferenced(), xsink);
            ScopedTypeCheckSink ts(xsink);
            if (QoreTypeInfo::mayBindReference(ti)) [[unlikely]] {
                // a reference element is not bound under the object's lock: it was bound before (qore#7391)
                if (mergeCheckBoundMember<Lexical>(ti, hi.getKey(), qv, *ts, policy, bound)) {
                    return;
                }
            } else if constexpr (Lexical) {
                QoreTypeInfo::acceptInputMember(ti, hi.getKey(), *qv, *ts, policy);
            } else {
                QoreTypeInfo::acceptInputMember(ti, hi.getKey(), *qv, *ts);
            }
            if (ts.raised()) {
                return;
            }

            // issue #2970: the internal data class can be the current class context or a member-dependent class context
            QoreHashNode* odata;
            if (member_class_ctx) {
                if (old_member_class_ctx != member_class_ctx) {
                    id = getCreateInternalData(member_class_ctx);
                    old_member_class_ctx = member_class_ctx;
                }
                odata = id;
            } else {
                odata = data;
            }

            const bool lent_member = lent && isMemberPublicFor(hi.getKey(), member_class_ctx);
            if ((lent_member || reg) && ((!prepared && prepareStoredValue(*qv, lent_member, sdh, xsink))
                    || (reg && qore_registered_mark_stored_pinned(*qv, xsink)))) [[unlikely]] {
                return;
            }

            QoreValue nv = qv.release();
            QoreValue n = odata->priv->swapKeyValue(hi.getKey(), nv, this);
            if (!check_recursive && (needs_scan(n) || needs_scan(nv))) {
                check_recursive = true;
            }

            //printd(5, "QoreObject::merge() n: %p (rc: %d, type: %s)\n", n, n ? n->isReferenceCounted() : 0, get_type_name(n));
            sdh.deref(n);
        }
    }

    // merge internal data if relevant & possible
    if (new_internal_data) {
        assert(class_ctx);
        assert(!new_internal_data->empty());

        if (!id) {
            id = getCreateInternalData(class_ctx);
        }

        size_t count = 0;
        ConstHashIterator hi(new_internal_data);
        while (hi.next()) {
            if constexpr (Lexical) {
                if (++count % 100 == 0 && qore_check_cancel(xsink, "object merge")) {
                    return;
                }
            }
            ValueHolder nvh(hi.getReferenced(), xsink);
            // the class's internal members are not subject to the rule of lent objects
            if (reg && (prepareStoredValue(*nvh, false, sdh, xsink)
                    || qore_registered_mark_stored_pinned(*nvh, xsink))) [[unlikely]] {
                return;
            }
            QoreValue nv = nvh.release();
            QoreValue n = id->priv->swapKeyValue(hi.getKey(), nv, this);
            if (!check_recursive && (needs_scan(n) || needs_scan(nv))) {
                check_recursive = true;
            }

            //printd(5, "QoreObject::merge() n: %p (rc: %d, type: %s)\n", n, n ? n->isReferenceCounted() : 0, get_type_name(n));
            sdh.deref(n);
        }
    }
}

void qore_object_private::mergeIntern(ExceptionSink* xsink, const QoreHashNode* h, bool& check_recursive,
        const qore_class_private* class_ctx, SafeDerefHelper& sdh, const QoreHashNode* new_internal_data) {
    return mergeInternImpl<false>(xsink, h, check_recursive, class_ctx, sdh, new_internal_data, {},
        sandboxedWriterDenied(class_ctx) ? SW_DENIED : SW_ALLOWED);
}

void qore_object_private::mergeIntern(ExceptionSink* xsink, const QoreHashNode* h, bool& check_recursive,
        const qore_class_private* class_ctx, SafeDerefHelper& sdh, const QoreHashNode* new_internal_data,
        LexicalSemanticPolicy policy) {
    return mergeInternImpl<true>(xsink, h, check_recursive, class_ctx, sdh, new_internal_data, policy,
        sandboxedWriterDenied(class_ctx) ? SW_DENIED : SW_ALLOWED);
}

//! returns the class context of the calling code if it can see the non-public members of objects of the class, as
//! getRuntimeMemberHash() determines it, or nullptr: also if the sandboxed read rule refuses the code the non-public
//! members of the object (qore#7033); called without the object's lock
static const qore_class_private* qore_object_runtime_member_class_context(const qore_object_private& obj,
        const qore_class_private** storage_ctx = nullptr) {
    const qore_class_private* class_ctx = obj.getWholeObjectReadContext(runtime_get_class());
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*obj.theclass, class_ctx)) {
        // a class context with no private access to the object's class still has the storage of some members
        // (qore#7180)
        if (storage_ctx) {
            *storage_ctx = class_ctx;
        }
        class_ctx = nullptr;
    }
    return class_ctx;
}

//! returns true if the member is visible to the class context in getRuntimeMemberHash(): every member for the object's
//! class, unless sandboxed code declared it with a parent class that trusted code declared, whose private members it
//! cannot use (qore#6843); otherwise those that the class context can use on the object
static bool qore_object_runtime_member_visible(const qore_class_private* theclass_priv,
        const qore_class_private* class_ctx, const char* key) {
    if (class_ctx == theclass_priv && !theclass_priv->sandbox_private_members) {
        return true;
    }
    const QoreMemberInfo* info = theclass_priv->runtimeGetMemberInfo(key, class_ctx);
    return !info || theclass_priv->runtimeCheckMemberAccess(info, class_ctx);
}

QoreListNode* qore_object_private::getRuntimeMemberList(ExceptionSink* xsink) const {
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    // any code sees all members of a class without non-public ones, so the caller's context is not needed, unless the
    // object holds internal data: a child class's method can store its private:internal members on a parent's object
    if (theclass_priv->runtimeAllMembersPublic()) {
        QoreSafeVarRWReadLocker sl(rml);
        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
            return nullptr;
        }
        if (!internal_data) {
            return data->getKeys();
        }
    }
    return getRuntimeMemberListSlow(xsink);
}

// out of line, with the lock of its own: the common path above keeps the lock's code inline
QoreListNode* qore_object_private::getRuntimeMemberListSlow(ExceptionSink* xsink) const {
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    const qore_class_private* storage_ctx = nullptr;
    const qore_class_private* class_ctx = qore_object_runtime_member_class_context(*this, &storage_ctx);

    QoreSafeVarRWReadLocker sl(rml);
    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        return nullptr;
    }

    if (!class_ctx) {
        // code outside the class's hierarchy sees the public members only
        ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), xsink);
        ConstHashIterator hi(data);
        while (hi.next()) {
            if (!theclass->isPrivateMember(hi.getKey())) {
                l->push(new QoreStringNode(hi.getKey()), xsink);
            }
        }
        // and the members that its class has a storage of (qore#7180): a member of the same name that is public
        // is listed already, with the value of the storage
        if (storage_ctx && internal_data) {
            std::vector<ContextStorageMember> sm;
            getContextStorageMembers(storage_ctx, sm);
            for (const auto& m : sm) {
                if (!data->existsKey(m.key) || theclass->isPrivateMember(m.key)) {
                    l->push(new QoreStringNode(m.key), xsink);
                }
            }
        }
        return l.release();
    }

    // the keys of getRuntimeMemberHash(), in its order, without copying the values: the visible members, then the
    // class context's internal data, whose keys replace visible members of the same name in place
    const QoreHashNode* odata = getInternalData(class_ctx);
    if (class_ctx == theclass_priv && !theclass_priv->sandbox_private_members && (!odata || odata->empty())) {
        return data->getKeys();
    }
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), xsink);
    ConstHashIterator hi(data);
    while (hi.next()) {
        if (qore_object_runtime_member_visible(theclass_priv, class_ctx, hi.getKey())) {
            l->push(new QoreStringNode(hi.getKey()), xsink);
        }
    }
    if (odata) {
        ConstHashIterator ohi(odata);
        while (ohi.next()) {
            const char* key = ohi.getKey();
            if (!data->existsKey(key) || !qore_object_runtime_member_visible(theclass_priv, class_ctx, key)) {
                l->push(new QoreStringNode(key), xsink);
            }
        }
    }
    return l.release();
}

int64 qore_object_private::getRuntimeMemberCount() const {
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    // see getRuntimeMemberList()
    if (theclass_priv->runtimeAllMembersPublic()) {
        QoreSafeVarRWReadLocker sl(rml);
        if (status == OS_DELETED) {
            return 0;
        }
        if (!internal_data) {
            return data->size();
        }
    }
    return getRuntimeMemberCountSlow();
}

// out of line, with the lock of its own: the common path above keeps the lock's code inline
int64 qore_object_private::getRuntimeMemberCountSlow() const {
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    const qore_class_private* storage_ctx = nullptr;
    const qore_class_private* class_ctx = qore_object_runtime_member_class_context(*this, &storage_ctx);

    QoreSafeVarRWReadLocker sl(rml);
    if (status == OS_DELETED) {
        return 0;
    }

    if (!class_ctx) {
        // code outside the class's hierarchy sees the public members only
        int64 rc = 0;
        ConstHashIterator hi(data);
        while (hi.next()) {
            if (!theclass->isPrivateMember(hi.getKey())) {
                ++rc;
            }
        }
        // and the members that its class has a storage of (qore#7180), see getRuntimeMemberListSlow()
        if (storage_ctx && internal_data) {
            std::vector<ContextStorageMember> sm;
            getContextStorageMembers(storage_ctx, sm);
            for (const auto& m : sm) {
                if (!data->existsKey(m.key) || theclass->isPrivateMember(m.key)) {
                    ++rc;
                }
            }
        }
        return rc;
    }

    // the size of getRuntimeMemberHash() without copying the values
    const QoreHashNode* odata = getInternalData(class_ctx);
    if (class_ctx == theclass_priv && !theclass_priv->sandbox_private_members && (!odata || odata->empty())) {
        return data->size();
    }
    int64 rc = 0;
    ConstHashIterator hi(data);
    while (hi.next()) {
        if (qore_object_runtime_member_visible(theclass_priv, class_ctx, hi.getKey())) {
            ++rc;
        }
    }
    if (odata) {
        ConstHashIterator ohi(odata);
        while (ohi.next()) {
            const char* key = ohi.getKey();
            if (!data->existsKey(key) || !qore_object_runtime_member_visible(theclass_priv, class_ctx, key)) {
                ++rc;
            }
        }
    }
    return rc;
}

// the first name of getRuntimeMemberList(), in its order: the visible members, then the class context's internal data
const char* qore_object_private::getFirstRuntimeMemberKeyIntern(const qore_class_private* class_ctx) const {
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    ConstHashIterator hi(data);
    if (!class_ctx) {
        while (hi.next()) {
            if (!theclass->isPrivateMember(hi.getKey())) {
                return hi.getKey();
            }
        }
        return nullptr;
    }
    while (hi.next()) {
        if (qore_object_runtime_member_visible(theclass_priv, class_ctx, hi.getKey())) {
            return hi.getKey();
        }
    }
    // no visible member: every name of the internal data is listed
    const QoreHashNode* odata = getInternalData(class_ctx);
    return odata ? odata->getFirstKey() : nullptr;
}

bool qore_object_private::hasRuntimeMembers() const {
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    // see getRuntimeMemberList()
    if (theclass_priv->runtimeAllMembersPublic()) {
        QoreSafeVarRWReadLocker sl(rml);
        if (status == OS_DELETED) {
            return false;
        }
        if (!internal_data) {
            return !data->empty();
        }
    }
    const qore_class_private* storage_ctx = nullptr;
    const qore_class_private* class_ctx = qore_object_runtime_member_class_context(*this, &storage_ctx);
    QoreSafeVarRWReadLocker sl(rml);
    if (status == OS_DELETED) {
        return false;
    }
    if (getFirstRuntimeMemberKeyIntern(class_ctx)) {
        return true;
    }
    // the members that a class context with no private access has a storage of (qore#7180)
    if (!class_ctx && storage_ctx && internal_data) {
        std::vector<ContextStorageMember> sm;
        getContextStorageMembers(storage_ctx, sm);
        return !sm.empty();
    }
    return false;
}

void qore_object_private::getContextStorageMembers(const qore_class_private* storage_ctx,
        std::vector<ContextStorageMember>& out) const {
    assert(storage_ctx);
    // the storage that a class context has for a member is in the object's internal data: an object with no internal
    // data has no member of that kind
    if (!internal_data) {
        return;
    }
    const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
    // a class context outside the object's hierarchy has no storage in it; the lists are kept for the classes of the
    // hierarchy only, which live as long as the object's class
    // (findInHierarchy() only reads the hierarchy, but is not declared const)
    if (!const_cast<qore_class_private*>(theclass_priv)->findInHierarchy(*storage_ctx)) {
        return;
    }

    // the members in the order of their declaration, resolved once for the class context; here only whether the object
    // holds a value of each
    qore_class_private::context_storage_list_t tmp;
    const qore_class_private::context_storage_list_t& list = theclass_priv->runtimeGetContextStorageMembers(
        storage_ctx, tmp);
    const qore_class_private* last_ctx = nullptr;
    const QoreHashNode* last_store = nullptr;
    for (const auto& e : list) {
        if (e.storage != last_ctx) {
            last_ctx = e.storage;
            last_store = getInternalData(e.storage);
        }
        if (last_store && last_store->existsKey(e.key)) {
            out.push_back({e.key, last_store});
        }
    }
}

QoreHashNode* qore_object_private::getRuntimeMemberHash(ExceptionSink* xsink, const qore_class_private* class_ctx) const {
    // the public members only if the sandboxed read rule refuses the code the non-public members of the object
    // (qore#7033)
    class_ctx = getWholeObjectReadContext(class_ctx);
    // a class context with no private access to the object's class still has the storage of some members (issue #7180)
    const qore_class_private* storage_ctx = nullptr;
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        storage_ctx = class_ctx;
        class_ctx = nullptr;
    }

    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        if (xsink) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        }
        return nullptr;
    }

    // return all member data if called inside the class
    if (class_ctx) {
        const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
        // held until it is returned: memory that cannot be allocated for a member (std::bad_alloc) frees it
        // (qore#8772)
        ReferenceHolder<QoreHashNode> h(xsink);
        // a class context other than the object's class sees only the members that it can use: not the private members
        // of another class that it does not inherit (issue #6760), nor those that the object's class inherits through a
        // class inherited with private:internal outside its line (issue #6640)
        // all the members only in the object's class, unless sandboxed code declared it and it inherits private
        // members of a class that trusted code declared, which it cannot use (qore#6843)
        if (class_ctx == theclass_priv && !theclass_priv->sandbox_private_members) {
            h = data->copy();
        } else {
            // the members that the class context can use on the object: not those that the object's class inherits
            // through a class inherited with private:internal outside its line (issue #6640)
            h = new QoreHashNode(autoTypeInfo);
            ConstHashIterator hi(data);
            while (hi.next()) {
                const QoreMemberInfo* info = theclass_priv->runtimeGetMemberInfo(hi.getKey(), class_ctx);
                if (info && !theclass_priv->runtimeCheckMemberAccess(info, class_ctx)) {
                    continue;
                }
                // only memory that cannot be allocated for the member (std::bad_alloc) can fail here
                qore_hash_private::get(**h)->setKeyValueIntern(hi.getKey(), hi.getReferenced());
            }
        }
        const QoreHashNode* odata = getInternalData(class_ctx);
        if (odata)
            h->merge(odata, xsink);
        return h.release();
    }

    // issue #2791: make sure the return hash has type hash<auto> so that types can be stripped if necessary
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);

    ConstHashIterator hi(data);
    while (hi.next()) {
        if (theclass->isPrivateMember(hi.getKey()))
            continue;

        // only memory that cannot be allocated for the member (std::bad_alloc) can fail here
        qore_hash_private::get(**h)->setKeyValueIntern(hi.getKey(), hi.getReferenced());
    }

    // code with no private access to the object's class also gets the declared members that its class has a storage
    // of, with the values that a direct access finds there: they replace a public member of the same name that a
    // subclass declares (issue #7180)
    if (storage_ctx && internal_data) {
        std::vector<ContextStorageMember> sm;
        getContextStorageMembers(storage_ctx, sm);
        for (auto& m : sm) {
            // only memory that cannot be allocated for the member (std::bad_alloc) can fail here
            qore_hash_private::get(**h)->setKeyValueIntern(m.key, m.store->getKeyValue(m.key).refSelf());
        }
    }

    return h.release();
}

#ifdef DEBUG
std::atomic<qore_dbg_removed_object_scan_hook_t> qore_dbg_removed_object_scan_hook{nullptr};
#endif

bool qore_removed_object_needs_scan(RObject* o, RObject* root) {
    RSet* rs = o->rset.load(std::memory_order_acquire);
    if (!rs || o->refs() <= 1) {
        return false;
    }
    if (!root || rs != root->rset.load(std::memory_order_acquire)) {
        return true;
    }
#ifdef DEBUG
    // a test holds the thread here, after it compared the sets and before it reads the set (#6792)
    if (qore_dbg_removed_object_scan_hook_t hook = qore_dbg_removed_object_scan_hook.load()) {
        hook();
    }
#endif
    return !root->hasInValidSet(*o);
}

//! scans the objects in a recursive set that a removed value holds, directly or in its lists and hashes (#6335)
void qore_scan_removed_value_objects(QoreValue v, RObject* root, ExceptionSink* xsink) {
    if (!needs_scan(v)) {
        return;
    }
    // an object removed or replaced directly, the common case, needs no walk and allocates nothing
    if (v.getType() == NT_OBJECT) {
        qore_object_private* o = const_cast<qore_object_private*>(qore_object_private::get(*v.get<const QoreObject>()));
        if (qore_removed_object_needs_scan(o, root)) {
            RSetHelper rsh(*o, xsink);
        }
        return;
    }
    // copies of the lists and hashes that weak references designate, which other threads can change meanwhile: they
    // hold the values visited until the scans are made (qore#9670)
    QoreWeakTargetHolder copies(xsink);
    std::vector<const AbstractQoreNode*> todo;
    std::unordered_set<const AbstractQoreNode*> visited;
    auto add = [&todo, &visited] (QoreValue val) {
        if (!needs_scan(val)) {
            return;
        }
        const AbstractQoreNode* n = val.getInternalNode();
        if (n && visited.insert(n).second) {
            todo.push_back(n);
        }
    };
    add(v);
    while (!todo.empty()) {
        const AbstractQoreNode* n = todo.back();
        todo.pop_back();
        switch (n->getType()) {
            case NT_OBJECT: {
                qore_object_private* o = const_cast<qore_object_private*>(
                    qore_object_private::get(*static_cast<const QoreObject*>(n)));
                if (qore_removed_object_needs_scan(o, root)) {
                    RSetHelper rsh(*o, xsink);
                }
                break;
            }
            case NT_LIST: {
                ConstListIterator li(static_cast<const QoreListNode*>(copies.readable(n)));
                while (li.next()) {
                    add(li.getValue());
                }
                break;
            }
            case NT_HASH: {
                ConstHashIterator hi(static_cast<const QoreHashNode*>(copies.readable(n)));
                while (hi.next()) {
                    add(hi.get());
                }
                break;
            }
            default:
                break;
        }
    }
}

QoreValue qore_object_private::takeMemberValue(QoreHashNode* odata, const char* key, bool declared, bool& exists) {
    return declared
        ? odata->priv->swapKeyValueIfExists(key, QoreValue(), this, exists)
        : odata->priv->takeKeyValueIfExists(key, this, exists);
}

QORE_INTERN_ALWAYS_INLINE QoreValue qore_object_private::takeMemberImpl(ExceptionSink* xsink, const char* key,
        bool check_access, bool for_delete, bool* exists, bool keep_system_object, AutoVLock* dw_vl) {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (cls->member_write_gate && !cls->members.find(key)) {
        // a member of a shared object held in external storage cannot be removed by sandboxed code (qore#6843)
        if (checkSharedChange(key, xsink, false, dw_vl)) {
            return QoreValue();
        }
        QoreValue value = cls->evalMemberWriteGate(obj, key, QoreValue(),
            for_delete ? QoreMemberWriteOp::Delete : QoreMemberWriteOp::Remove, xsink);
        if (exists) {
            *exists = !value.isNothing();
        }
        return value;
    }
    const QoreTypeInfo* mti = nullptr;

    // get the current class context for possible internal data
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        // a class on the private:internal path to the member uses it (issue #6800)
        class_ctx = qore_class_private::runtimeGetMemberStorageContext(*theclass, key, class_ctx);
    }
    const qore_class_private* member_class_ctx = nullptr;
    // check_access is false for a member of self (see checkMemberAccessGetTypeInfo())
    bool declared;
    if (checkMemberAccessGetTypeInfo(xsink, key, class_ctx, member_class_ctx, mti,
            check_access ? SW_CHECK : SW_SELF, &declared)) {
        return QoreValue();
    }
    // one test for all bits, as in checkSharedChange(): the removal of a member of an object that is neither shared,
    // watched nor registered runs the instructions that it ran before (qore#5565, qore#7882)
    if (!(write_gate.load(std::memory_order_relaxed) & WG_MEMBER_WRITE)) [[likely]] {
        return takeMemberStoreIntern(xsink, key, keep_system_object, for_delete, exists, cls, member_class_ctx,
            declared, 0);
    }
    // the removal for an lvalue that released the object's lock: its AutoVLock makes the record, after the operation,
    // once for all the members removed (qore#5565)
    if (dw_vl) {
        // a member of a shared object cannot be removed by sandboxed code (qore#6843); trusted (governed) code removes
        // a member of a registered object only if its value is plain data (qore#7882)
        int removal = checkSharedMemberRemovalIntern(key, xsink, dw_vl, nullptr);
        if (removal < 0) {
            return QoreValue();
        }
        return takeMemberStoreIntern(xsink, key, keep_system_object, for_delete, exists, cls, member_class_ctx,
            declared, removal);
    }
    // the record of the removal of a member of an object that a data breakpoint watches for the other Programs is
    // made when this function returns, after the member is removed and the object's lock is released (qore#5565); a
    // member held in external storage, whose accessors run code before then, cannot be watched
    struct DataWatchPublishAfter {
        DataWatchPendingNote note;
        ~DataWatchPublishAfter() {
            if (note.obj) {
                qore_data_watch_publish_object_write(note);
            }
        }
    } dw_publish_after;
    // a member of a shared object cannot be removed by sandboxed code (qore#6843); trusted (governed) code removes a
    // member of a registered object only if its value is plain data (qore#7882)
    int removal = checkSharedMemberRemovalIntern(key, xsink, nullptr, &dw_publish_after.note);
    if (removal < 0) {
        return QoreValue();
    }
    return takeMemberStoreIntern(xsink, key, keep_system_object, for_delete, exists, cls, member_class_ctx, declared,
        removal);
}

QoreValue qore_object_private::takeMember(ExceptionSink* xsink, const char* key, bool check_access,
        bool for_delete, bool* exists, bool keep_system_object) {
    return takeMemberImpl(xsink, key, check_access, for_delete, exists, keep_system_object, nullptr);
}

QoreValue qore_object_private::takeMemberForLValue(ExceptionSink* xsink, const char* key, bool for_delete,
        bool* exists, AutoVLock& vl) {
    return takeMemberImpl(xsink, key, true, for_delete, exists, false, &vl);
}

QORE_INTERN_ALWAYS_INLINE QoreValue qore_object_private::takeMemberStoreIntern(ExceptionSink* xsink, const char* key,
        bool keep_system_object, bool for_delete, bool* exists, const qore_class_private* cls,
        const qore_class_private* member_class_ctx, bool declared, int removal) {
    // a declared member held in external storage is read and cleared with its accessors, without the object lock
    if (cls->findAccessorMember(key)) {
        // its value cannot be checked before the accessors remove it: refused to trusted (governed) code
        if (removal > 0) {
            checkSharedRuleIntern(key, xsink, false);
            return QoreValue();
        }
        QoreValue value = cls->evalExternalMemberWrite(obj, key, QoreValue(),
            for_delete ? QoreMemberWriteOp::Delete : QoreMemberWriteOp::Remove, xsink);
        if (exists) {
            *exists = !*xsink;
        }
        return value;
    }

    QoreValue rv;
    // the removed edge can be counted in a recursive set only if this object is in one (#6335)
    bool in_set;
    {
        QoreAutoVarRWWriteLocker al(rml);

        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, key, theclass->getName());
            return QoreValue();
        }

        QoreHashNode* odata = member_class_ctx ? getCreateInternalData(member_class_ctx) : data;

        // a system constant object is never deleted: the member is left as it is (qore#6842)
        if (keep_system_object) {
            const QoreValue cv = odata->getKeyValue(key);
            if (cv.getType() == NT_OBJECT && qore_object_private::get(*cv.get<const QoreObject>())->system_object) {
                xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot delete a system constant object (class '%s')",
                    cv.get<const QoreObject>()->getClassName());
                return QoreValue();
            }
        }

        // trusted (governed) code removes plain data only from a registered object (qore#7882)
        if (removal > 0 && checkRegisteredMemberRemoval(key, odata->getKeyValue(key), xsink)) {
            return QoreValue();
        }

        // a missing member is not created: an empty key would let a later write skip the checks of a new member
        // (qore#6749), and it would show in the keys of the object; the key of a member that is not declared is
        // removed (qore#7179)
        bool found;
        rv = takeMemberValue(odata, key, declared, exists ? *exists : found);
        if (!needs_scan(rv)) {
            return rv;
        }
        // the removal can take a reference out of this object's recursive set
        clearRSetClosed();
        in_set = rset.load(std::memory_order_acquire) != nullptr;
    }
    // The recursive sets are repaired now, as LValueHelper does after a write, and before the caller releases the
    // removed value: the set still counts the removed edge until a scan has followed this object's edges again, and a
    // release of the removed value before that compares what is left of the references with the stale counts, finds
    // them equal, and collects objects that are still referenced (#6329: a removal of a member of self, with the
    // "remove" operator in a method, broke a cycle whose other object was then collected while referenced)
    {
        RSetHelper rsh(*this, xsink);
    }
    // the objects that the removed value holds and that are in a recursive set are scanned too: the scan of this
    // object does not reach them when the removed edge was its only path to them, and their sets would keep counting
    // the removed edge, so that a cycle that they are part of is never collected (#6335)
    if (in_set) {
        qore_scan_removed_value_objects(rv, this, xsink);
    }
    return rv;
}

QoreValue qore_object_private::takeMember(LValueHelper& lvh, const char* key, bool for_delete, bool* exists) {
    // the lock of the object is taken below: not with the lock of the weak container that holds it held (qore#9641)
    lvh.releaseWeakWriteForObject(obj);
    lvh.disableMemberWriteBack();
    // the lvalue holds the lock of the object whose member it is, or of a variable that threads share: that of this
    // object is not taken with it held, as two threads could then wait for each other's locks (qore#9672), and it can
    // be this object's own (`t.o = t; remove t.o.a`, qore#7107): the member is taken after the lvalue has released
    // it, as from an object in a local variable, with the object's own lock and scan
    if (qore_auto_vlock_ops(&lvh.vl).getRWL()) {
        ReferenceHolder<QoreObject> holder(static_cast<QoreObject*>(obj->refSelf()), lvh.vl.xsink);
        // the holder still holds this object, so its recursive sets need no scan; the removal scans this object
        lvh.objectRemoved(*this, false);
        lvh.finishForCallback();
        if (*lvh.vl.xsink) {
            return QoreValue();
        }
        // the lvalue's AutoVLock, which finishForCallback() kept, makes the record of the removal of a member of a
        // watched object after the operation, as it does for the write of the member that holds the object (qore#5565)
        return takeMemberForLValue(lvh.vl.xsink, key, for_delete, exists, lvh.vl);
    }
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (cls->member_write_gate && !cls->members.find(key)) {
        // a member of a shared object held in external storage cannot be removed by sandboxed code (qore#6843)
        if (checkSharedChange(key, lvh.vl.xsink)) {
            return QoreValue();
        }
        ReferenceHolder<QoreObject> holder(static_cast<QoreObject*>(obj->refSelf()), lvh.vl.xsink);
        lvh.finishForCallback();
        if (*lvh.vl.xsink) {
            return QoreValue();
        }
        QoreValue value = cls->evalMemberWriteGate(obj, key, QoreValue(),
            for_delete ? QoreMemberWriteOp::Delete : QoreMemberWriteOp::Remove, lvh.vl.xsink);
        if (exists) {
            // External gates use NOTHING for a missing member.
            *exists = !value.isNothing();
        }
        return value;
    }
    // get the current class context for possible internal data
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        // a class on the private:internal path to the member uses it (issue #6800)
        class_ctx = qore_class_private::runtimeGetMemberStorageContext(*theclass, key, class_ctx);
    }
    const QoreTypeInfo* mti = nullptr;

    const qore_class_private* member_class_ctx = nullptr;
    bool declared;
    if (checkMemberAccessGetTypeInfo(lvh.vl.xsink, key, class_ctx, member_class_ctx, mti, &declared)) {
        return QoreValue();
    }
    // a member of a shared object cannot be removed by sandboxed code (qore#6843); trusted (governed) code removes a
    // member of a registered object only if its value is plain data (qore#7882); the removal of a member of a watched
    // object is noted with the lock of the lvalue (qore#5565)
    int removal = checkSharedMemberRemoval(key, lvh.vl.xsink, &lvh.vl);
    if (removal < 0) {
        return QoreValue();
    }

    // a declared member held in external storage is read and cleared with its accessors, which can run any code, so
    // the lvalue's locks are released first
    if (cls->findAccessorMember(key)) {
        // its value cannot be checked before the accessors remove it: refused to trusted (governed) code
        if (removal > 0) {
            checkSharedRuleIntern(key, lvh.vl.xsink, false);
            return QoreValue();
        }
        ReferenceHolder<QoreObject> holder(static_cast<QoreObject*>(obj->refSelf()), lvh.vl.xsink);
        lvh.finishForCallback();
        if (*lvh.vl.xsink) {
            return QoreValue();
        }
        QoreValue value = cls->evalExternalMemberWrite(obj, key, QoreValue(),
            for_delete ? QoreMemberWriteOp::Delete : QoreMemberWriteOp::Remove, lvh.vl.xsink);
        if (exists) {
            // a declared member always exists
            *exists = !*lvh.vl.xsink;
        }
        return value;
    }

    QoreAutoVarRWWriteLocker al(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(lvh.vl.xsink, obj, key, theclass->getName());
        return QoreValue();
    }

    QoreHashNode* odata = member_class_ctx ? getCreateInternalData(member_class_ctx) : data;

    // trusted (governed) code removes plain data only from a registered object (qore#7882)
    if (removal > 0 && checkRegisteredMemberRemoval(key, odata->getKeyValue(key), lvh.vl.xsink)) {
        return QoreValue();
    }

    // a missing member is not created: an empty key would let a later write skip the checks of a new member
    // (qore#6749), and it would show in the keys of the object; the key of a member that is not declared is removed
    // (qore#7179)
    bool found;
    QoreValue rv = takeMemberValue(odata, key, declared, exists ? *exists : found);

    bool scan_value_removed = needs_scan(rv);
    // the container or object holding this object counts it whatever its members hold (needs_scan() is true for an
    // object), so its count does not change (qore#7348)
    if (scan_value_removed) {
        // the removal can take a reference out of this object's recursive set
        clearRSetClosed();
    }
    lvh.objectRemoved(*this, scan_value_removed);

    return rv;
}

void qore_object_private::takeExternalMembers(QoreLValueGeneric& rv, LValueHelper& lvh,
        const QoreListNode* l, bool for_delete) {
    ReferenceHolder<QoreObject> holder(static_cast<QoreObject*>(obj->refSelf()), lvh.vl.xsink);
    lvh.finishForCallback();
    if (*lvh.vl.xsink) {
        return;
    }
    ReferenceHolder<QoreHashNode> result(new QoreHashNode(autoTypeInfo), lvh.vl.xsink);
    // Mixed slices can remove ordinary members too. Scan the pinned target, never the former parent path.
    LValueHelper object_scan(*obj, lvh.vl.xsink, LValueHelper::ObjectScan{});
    ConstListIterator li(l);
    size_t count = 0;
    while (li.next()) {
        if (++count % 10 == 0 && qore_check_cancel(lvh.vl.xsink, "external member removal")) {
            return;
        }
        QoreHashKeyHelper key(li.getValue(), lvh.vl.xsink);
        if (*lvh.vl.xsink) {
            return;
        }
        // a member that is named again has been removed already: its value stays in the result, as with a hash
        if (result->existsKey(key.c_str())) {
            continue;
        }
        bool exists = false;
        // the record of the removal for the other Programs is made by the lvalue's AutoVLock, which
        // finishForCallback() kept and which holds that of takeMembers(), once after all members are removed
        // (qore#5565)
        ValueHolder value(takeMemberForLValue(lvh.vl.xsink, key.c_str(), for_delete, &exists, lvh.vl), lvh.vl.xsink);
        object_scan.objectRemoved(*this, needs_scan(*value));
        // keep the value until the target scan has finished, also if it is not returned
        object_scan.saveTemp(value->refSelf());
        if (*lvh.vl.xsink) {
            return;
        }
        if (!exists) {
            continue;
        }
        result->setKeyValue(key.c_str(), value.release(), lvh.vl.xsink);
        if (*lvh.vl.xsink) {
            return;
        }
    }
    rv.assignInitial(result.release());
    return;
}

void qore_object_private::takeMembers(QoreLValueGeneric& rv, LValueHelper& lvh, const QoreListNode* l,
        bool for_delete) {
    lvh.releaseWeakWriteForObject(obj);
    lvh.disableMemberWriteBack();
    // the members of a shared object cannot be removed by sandboxed code (qore#6843); trusted (governed) code removes
    // members of a registered object only if their values are plain data (qore#7882); the removal from a watched
    // object is noted with the lock of the lvalue (qore#5565)
    int removal = checkSharedMemberRemoval(nullptr, lvh.vl.xsink, &lvh.vl);
    if (removal < 0) {
        return;
    }
    // members held in external storage are taken one at a time, as their accessors and gates run without locks
    if (theclass->hasMemberWriteGate() || qore_class_private::get(*theclass)->mayHaveMemberAccessors()) {
        // each member is checked as it is taken (takeMember())
        takeExternalMembers(rv, lvh, l, for_delete);
        return;
    }
    // the lock of this object is not taken while the lvalue holds that of the object or the variable that it is held
    // in, which can be this object itself (qore#7107), as two threads could then wait for each other's locks
    // (qore#9672): the lvalue is finished first, and the members are taken together, as from an object in a local
    // variable, with the scan of this object
    if (qore_auto_vlock_ops(&lvh.vl).getRWL()) {
        ReferenceHolder<QoreObject> holder(static_cast<QoreObject*>(obj->refSelf()), lvh.vl.xsink);
        // the holder still holds this object, so its recursive sets need no scan; the removal scans this object
        lvh.objectRemoved(*this, false);
        lvh.finishForCallback();
        if (*lvh.vl.xsink) {
            return;
        }
        LValueHelper object_scan(*obj, lvh.vl.xsink, LValueHelper::ObjectScan{});
        takeMembersIntern(rv, object_scan, l, removal);
        // the objects removed are scanned with this object where it is in a recursive set (#6335)
        object_scan.removedValue(rv);
        if (object_scan.objectRemovalNeedsNoScan()) {
            object_scan.suppressObjectScan();
        }
        return;
    }
    takeMembersIntern(rv, lvh, l, removal);
}

void qore_object_private::takeMembersIntern(QoreLValueGeneric& rv, LValueHelper& lvh, const QoreListNode* l,
        int removal) {
    assert(!qore_auto_vlock_ops(&lvh.vl).getRWL());
    // get the current class context for possible internal data
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx))
        class_ctx = nullptr;

    // the sandboxed write rule looks up the sandboxes of the thread: decided before the lock is taken (qore#6842)
    SandboxWrite sandbox_write = sandboxedWriterDenied(class_ctx) ? SW_DENIED : SW_ALLOWED;

    // issue #2791: make sure the return hash has type hash<auto> so that types can be stripped if necessary
    QoreHashNode* rvh = new QoreHashNode(autoTypeInfo);
    // in case the lvalue cannot hold a hash, then dereference after the lock is released
    ReferenceHolder<> holder(rv.assignInitial(rvh), lvh.vl.xsink);

    QoreAutoVarRWWriteLocker al(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(lvh.vl.xsink, obj, theclass->getName());
        return;
    }

    // trusted (governed) code: every value removed is checked first, with the lock held, so that a refused removal
    // removes nothing (qore#7882)
    if (removal > 0 && checkRegisteredMembersRemoval(l, class_ctx, sandbox_write, lvh.vl.xsink)) {
        return;
    }

    bool scan_value_removed = false;

    QoreHashNode* id = nullptr;
    const qore_class_private* old_member_class_ctx = nullptr;

    ConstListIterator li(l);
    while (li.next()) {
        QoreStringValueHelper mem(li.getValue(), QCS_DEFAULT, lvh.vl.xsink);
        if (*lvh.vl.xsink)
            return;
        const char* key = mem->c_str();

        const QoreTypeInfo* mti = nullptr;
        const qore_class_private* member_class_ctx = nullptr;
        bool declared;
        if (checkMemberAccessGetTypeInfo(lvh.vl.xsink, key, class_ctx, member_class_ctx, mti, sandbox_write,
                &declared)) {
            return;
        }

        // issue #2970: the internal data class can be the current class context or a member-dependent class context
        QoreHashNode* odata;
        if (member_class_ctx) {
            if (old_member_class_ctx != member_class_ctx) {
                id = getCreateInternalData(member_class_ctx);
                old_member_class_ctx = member_class_ctx;
            }
            odata = id;
        } else {
            odata = data;
        }

        // a member that is named again has been removed already: its value stays in the result, as with a hash, and is
        // not released with the lock held
        if (rvh->existsKey(key)) {
            continue;
        }

        // the member of the result is created before the value leaves the object: memory that cannot be allocated
        // for it leaves the value in the object (qore#7763)
        hash_assignment_priv ha(*rvh, key);

        // issue #4122: do not return values that are not set in the object; the key of a member that is not declared
        // is removed (qore#7179)
        bool exists;
        QoreValue n = takeMemberValue(odata, key, declared, exists);

        if (!exists) {
            ha.removeMemberCreatedForAssignment();
            continue;
        }
        if (!scan_value_removed && needs_scan(n)) {
            scan_value_removed = true;
        }

        // note that no exception can occur here
        ha.assignNative(n, lvh.vl.xsink);
        assert(!*lvh.vl.xsink);
    }

    // the container or object holding this object counts it whatever its members hold (qore#7348)
    if (scan_value_removed) {
        // the removal can take a reference out of this object's recursive set
        clearRSetClosed();
    }
    lvh.objectRemoved(*this, scan_value_removed);
}

template <bool Lexical, bool Lock>
QORE_INTERN_ALWAYS_INLINE void qore_object_private::mergeDataToHashImpl(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) const {
    // get the current class context for possible internal data; the public members only if the sandboxed read rule
    // refuses the code the non-public members of the object (qore#7033): decided before the lock is taken, or, if this
    // thread holds the lock already, failing closed (see getWholeObjectReadContextHeld())
    const qore_class_private* class_ctx;
    if constexpr (Lock) {
        class_ctx = getWholeObjectReadContext(runtime_get_class());
    } else {
        class_ctx = getWholeObjectReadContextHeld(runtime_get_class());
    }
    const qore_class_private* storage_ctx = nullptr;
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        // the class context has no private access to the object's class: it still has the storage of some members
        // (issue #7180)
        storage_ctx = class_ctx;
        class_ctx = nullptr;
    }

    if constexpr (Lock) {
        QoreSafeVarRWReadLocker sl(rml);
        mergeDataToHashIntern<Lexical>(hash, sdh, xsink, policy, class_ctx, storage_ctx);
    } else {
        // this thread holds the object's lock for writing (qore#7107)
        mergeDataToHashIntern<Lexical>(hash, sdh, xsink, policy, class_ctx, storage_ctx);
    }
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE void qore_object_private::mergeDataToHashIntern(QoreHashNode* hash, SafeDerefHelper& sdh,
        ExceptionSink* xsink, LexicalSemanticPolicy policy, const qore_class_private* class_ctx,
        const qore_class_private* storage_ctx) const {
    // a hash freed under a weak reference cannot be changed, as by the other changes (qore#7199)
    if (qore_hash_private::get(*hash)->checkValid(xsink)) {
        return;
    }
    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        return;
    }

    qore_hash_private* hp = qore_hash_private::get(*hash);
    // one for all members: they can share their values
    QoreSharedCopies shared;
    auto merge_member = [&] (const char* key, const QoreValue& val) -> int {
        if constexpr (Lexical) {
            return hp->mergeMember(key, val, shared, sdh, xsink, policy);
        } else {
            return hp->mergeMember(key, val, shared, sdh, xsink);
        }
    };
    if (class_ctx) {
        // all the members only in the object's class: another class context gets the members that it can use (issue
        // #6760); not if sandboxed code declared the class and it inherits private members of a class that trusted
        // code declared, which it cannot use (qore#6843)
        if (class_ctx == qore_class_private::get(*theclass) && !class_ctx->sandbox_private_members) {
            if constexpr (Lexical) {
                hp->merge(*qore_hash_private::get(*data), sdh, xsink, policy);
            } else {
                hp->merge(*qore_hash_private::get(*data), sdh, xsink);
            }
        } else {
            const qore_class_private* theclass_priv = qore_class_private::get(*theclass);
            ConstHashIterator hi(data);
            while (hi.next()) {
                if (!theclass_priv->runtimeCanUseMember(hi.getKey(), class_ctx)) {
                    continue;
                }
                if (merge_member(hi.getKey(), hi.get())) {
                    return;
                }
            }
        }
        const QoreHashNode* odata = getInternalData(class_ctx);
        if (odata) {
            if constexpr (Lexical) {
                hp->merge(*qore_hash_private::get(*odata), sdh, xsink, policy);
            } else {
                hp->merge(*qore_hash_private::get(*odata), sdh, xsink);
            }
        }
        return;
    }

    size_t count = 0;
    ConstHashIterator hi(data);
    while (hi.next()) {
        if constexpr (Lexical) {
            if (++count % 100 == 0 && qore_check_cancel(xsink, "object merge")) {
                return;
            }
        }
        if (theclass->isPrivateMember(hi.getKey())) {
            continue;
        }

        if (merge_member(hi.getKey(), hi.get())) {
            return;
        }
    }

    // code with no private access to the object's class also gets the declared members that its class has a storage
    // of (issue #7180)
    if (storage_ctx && internal_data) {
        std::vector<ContextStorageMember> sm;
        getContextStorageMembers(storage_ctx, sm);
        for (auto& m : sm) {
            // the value that a direct access finds replaces a public member of the same name that a subclass declares
            if (merge_member(m.key, m.store->getKeyValue(m.key))) {
                return;
            }
        }
    }
}

// each variant is a function of its own: the common one with the object's read lock is the code of before qore#7107
void qore_object_private::mergeDataToHash(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink) const {
    mergeDataToHashImpl<false, true>(hash, sdh, xsink, {});
}

void qore_object_private::mergeDataToHash(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) const {
    mergeDataToHashImpl<true, true>(hash, sdh, xsink, policy);
}

void qore_object_private::mergeDataToHashHeld(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink) const {
    mergeDataToHashImpl<false, false>(hash, sdh, xsink, {});
}

void qore_object_private::mergeDataToHashHeld(QoreHashNode* hash, SafeDerefHelper& sdh, ExceptionSink* xsink,
        LexicalSemanticPolicy policy) const {
    mergeDataToHashImpl<true, false>(hash, sdh, xsink, policy);
}

QoreValue& qore_object_private::getMemberValueRefForInitialization(const char* member, const qore_class_private* class_ctx) {
    QoreHashNode* odata = class_ctx ? getCreateInternalData(class_ctx) : data;
    //printd(5, "qore_object_private::getMemberValueRefForInitialization() this: %p mem: '%s' class_ctx: %p %s odata: %p\n", this, member, class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a", odata);
    return qore_hash_private::get(*odata)->getValueRef(member);
}

int qore_object_private::raiseProcessConstantWrite(const char* mem, ExceptionSink* xsink) const {
    if (mem) {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot add member \"%s\" to a constant object of class "
            "'%s': the object is shared by the whole process, so no code can add members to it", mem,
            theclass->getName());
    } else {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "cannot merge members into a constant object of class '%s': "
            "the object is shared by the whole process, so no code can add members to it", theclass->getName());
    }
    return -1;
}

int qore_object_private::checkForeignBuiltinMemberWrite(const char* mem, const QoreHashNode* h,
        const qore_class_private* class_ctx, ExceptionSink* xsink) const {
    // only an object of a builtin class without a public member list, whose class refuses no undeclared member
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (!cls->sys || theclass->hasPublicMembersInHierarchy()) [[likely]] {
        return 0;
    }
    // only restricted code (qore#7737)
    QoreProgram* cpgm = getProgram();
    if (pgm == cpgm || !cpgm || !qore_program_is_restricted(cpgm)) {
        return 0;
    }
    // only a member that the class does not declare: the C++ code of the class writes its declared members
    if (mem) {
        if (cls->runtimeGetMemberInfo(mem, class_ctx)) {
            return 0;
        }
    } else {
        bool undeclared = false;
        if (h) {
            ConstHashIterator i(h);
            while (i.next()) {
                if (!cls->runtimeGetMemberInfo(i.getKey(), class_ctx)) {
                    undeclared = true;
                    break;
                }
            }
        }
        if (!undeclared) {
            return 0;
        }
    }
    if (mem) {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "sandboxed code cannot give member \"%s\" to an object of "
            "builtin class '%s' that it did not create: the object can be shared with other code, which would read "
            "the member", mem, theclass->getName());
    } else {
        xsink->raiseException("SYSTEM-OBJECT-ERROR", "sandboxed code cannot merge members into an object of builtin "
            "class '%s' that it did not create: the object can be shared with other code, which would read the "
            "members", theclass->getName());
    }
    return -1;
}

void qore_object_mark_process_constant(QoreValue v) {
    switch (v.getType()) {
        case NT_OBJECT: {
            // only a system object, which no Program owns: an object that a Program owns, such as one that a
            // language bridge (the python and jni modules) imports as a constant of a Program, stays that Program's
            qore_object_private* priv = qore_object_private::get(*v.get<QoreObject>());
            if (!priv->pgm) {
                priv->process_constant = true;
                // the bit that the member writes test (see write_gate)
                priv->write_gate.fetch_or(qore_object_private::WG_PROCESS_CONSTANT, std::memory_order_relaxed);
            }
            break;
        }
        case NT_LIST: {
            ConstListIterator i(v.get<const QoreListNode>());
            while (i.next()) {
                qore_object_mark_process_constant(i.getValue());
            }
            break;
        }
        case NT_HASH: {
            ConstHashIterator i(v.get<const QoreHashNode>());
            while (i.next()) {
                qore_object_mark_process_constant(i.get());
            }
            break;
        }
        default:
            break;
    }
}

template <bool SelfWrite>
QORE_INTERN_ALWAYS_INLINE int qore_object_private::getLValueImpl(const char* key, LValueHelper& lvh,
        const qore_class_private* class_ctx, bool for_remove, ExceptionSink* xsink) {
    lvh.disableMemberWriteBack();
    // the length of the key, for the lookups below (qore#7194)
    const size_t len = strlen(key);
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (cls->member_write_gate && !cls->members.find(key, len)) {
        // a member of a shared object held in external storage is written as any other (qore#6843)
        if (!lvh.isReadValueOnly() && checkSharedLValueChange(key, lvh, xsink, for_remove)) {
            return -1;
        }
        return lvh.setMemberWriteGateLValue(obj, key);
    }
    const QoreTypeInfo* mti = nullptr;
    const qore_class_private* member_class_ctx = nullptr;
    if (checkMemberAccessGetTypeInfoT<SelfWrite ? SW_SELF : SW_CHECK>(xsink, key, len, class_ctx, member_class_ctx,
            mti, nullptr)) {
        return -1;
    }
    // a declared member held in external storage is bound to a temporary that is written with its setter
    if (const QoreMemberInfo* ami = cls->findAccessorMember(key, len)) {
        // a member of a shared object is resolved to be written, unless the value of a reference is only read
        // (qore#6843)
        if (!lvh.isReadValueOnly() && checkSharedLValueChange(key, lvh, xsink, for_remove)) {
            return -1;
        }
        return lvh.setMemberWriteGateLValue(obj, key, ami);
    }

    // do lock handoff
    qore_object_lock_handoff_helper qolhh(const_cast<qore_object_private*>(this), lvh);

    if (status == OS_DELETED) {
        qore_raise_deleted_object_for(xsink, obj, "write attempted to member \"%s\" in an already-deleted object", key);
        return -1;
    }

    qolhh.stayLocked();

    // a member of a shared object is resolved to be written, unless the value of a reference is only read (qore#6843);
    // decided with the object's lock held, which a registration's second walk takes too, so that an object that is
    // registered meanwhile is checked (qore#7882); one test of the byte, the rest out of line
    if (!lvh.isReadValueOnly() && hasMemberWriteGate()) [[unlikely]] {
        SharedMemberLValueArgs args{key, len, 0, class_ctx, member_class_ctx, mti, for_remove, xsink};
        return getSharedMemberLValue(args, lvh);
    }
    return bindMemberLValueImpl<false>(key, len, lvh, class_ctx, member_class_ctx, mti, for_remove, xsink);
}

template <bool Shared>
QORE_INTERN_ALWAYS_INLINE int qore_object_private::bindMemberLValueImpl(const char* key, size_t len,
        LValueHelper& lvh, const qore_class_private* class_ctx, const qore_class_private* member_class_ctx,
        const QoreTypeInfo* mti, bool for_remove, ExceptionSink* xsink) {
    QoreHashNode* odata = member_class_ctx ? getCreateInternalData(member_class_ctx) : data;

    // the name is hashed once, for the search and for a new member (qore#7265)
    qore_hash_lookup_key lookup_key(key, len);
    HashMember* m = odata->priv->findMember(lookup_key);
    if (!m) {
        if (for_remove) {
            return -1;
        }
        // a member that the object does not have yet: a constant of the whole process gets none from any code, and
        // sandboxed code gives none that the class does not declare to a builtin object of other code (qore#6749)
        if (checkMemberWrite(key, nullptr, class_ctx, xsink)) {
            return -1;
        }
        m = odata->priv->createMemberKnownAbsent(lookup_key);
    }

    // the binding of a shared or registered object is out of line, so that the normal path is inlined as before
    if (Shared) {
        bindMemberLValue(m->val, mti, lvh);
    } else {
        lvh.setValue(m->val, mti);
    }
    lvh.setObjectContext(this);

    return 0;
}

int qore_object_private::getSharedMemberLValue(const SharedMemberLValueArgs& a, LValueHelper& lvh) {
    if (checkSharedLValueChangeIntern(a.key, lvh, a.xsink, a.for_remove)) {
        return -1;
    }
    if (bindMemberLValueImpl<true>(a.key, a.len, lvh, a.class_ctx, a.member_class_ctx, a.mti, a.for_remove,
            a.xsink)) {
        return -1;
    }
    // the lock is held until the lvalue helper commits the change (qore#8992)
    noteSharedChange(a.key, [&a]() { return a.class_ctx; });
    lockRegisteredMemberChange(lvh);
    return 0;
}

int qore_object_private::getLValue(const char* key, LValueHelper& lvh, const qore_class_private* class_ctx,
        bool for_remove, ExceptionSink* xsink) {
    return getLValueImpl<false>(key, lvh, class_ctx, for_remove, xsink);
}

int qore_object_private::getSelfLValue(const char* key, LValueHelper& lvh, const qore_class_private* class_ctx,
        bool for_remove, ExceptionSink* xsink) {
    return getLValueImpl<true>(key, lvh, class_ctx, for_remove, xsink);
}

int qore_object_private::checkSandboxedMemberWrite(const char* mem, const qore_class_private* class_ctx,
        ExceptionSink* xsink) const {
    assert(class_ctx);
    if (!sandboxedWriterDeniedIntern(*class_ctx)) {
        return 0;
    }
    // a shared object: the shared-object rule (qore#6843) answers first, as for a deletion, then the owner rule
    // (qore#6842); the write is refused either way.  The paths that decide the owner rule before they take the
    // object's lock (SW_DENIED: merges and the removal of a slice) check the shared-object rule before it.  Only the
    // rule is checked: the write is not noted for the data breakpoints of the debugger (qore#5565), as the write paths
    // note it themselves, and their records for the other Programs are made after the values are stored; a record made
    // here would come before the stores of a merge that this member's refusal ends part-way, or of a merge whose check
    // of the members that can bind references (mergeBindReferences(), mergeMayBindReference()) runs this before it.
    // The same holds for a registered object (qore#7882): checkSharedRuleIntern() applies its rule, then the
    // shared-object rule, and returns 0 for an object that is neither
    if (checkSharedRuleIntern(mem, xsink, false)) {
        return -1;
    }
    raiseSandboxedMemberWriteError(mem, class_ctx, xsink);
    return -1;
}

//! returns true if the code of the class was declared by code restricted from a domain that a host grant lends
//! (qore#8007): the parse options of its source Program restrict it; a builtin class is trusted; once the source
//! Program has released the class, the state that it had then is used (as for isSandboxedCode())
static bool qore_class_code_restricts_lent_domain(const qore_class_private& cls) {
    if (cls.sys) {
        return false;
    }
    QoreProgram* p = cls.spgm.load(std::memory_order_acquire);
    // the current Program cannot be deleted while the thread runs in it
    if (p && p == getProgram()) {
        return qore_program_restricts_lent_domain(p);
    }
    // spgm is cleared under the lock before the Program can be freed (see
    // qore_class_private::getReferencedSourceProgram()); the options are read with an atomic load
    std::lock_guard<std::mutex> al(cls.dataLock());
    p = cls.spgm.load(std::memory_order_acquire);
    return p ? qore_program_restricts_lent_domain(p) : cls.released_lent_restricted.load();
}

bool qore_object_private::lentStateDeniedIntern(const qore_class_private& class_ctx) const {
    assert(lent_state);
    // no code can be restricted in a process where no Program ever restricted a domain
    if (!qore_program_restrictions_seen.load(std::memory_order_relaxed)) {
        return false;
    }
    // an object of the code's class or of a subclass of it: the restricted code's own object, as for
    // sandboxedWriterDeniedIntern() (by the class ID, which only the copies of the class have)
    ClassAccess access = Public;
    if (qore_class_private::get(*theclass)->getClassIntern(class_ctx.classID, access, true)) {
        return false;
    }
    return qore_class_code_restricts_lent_domain(class_ctx);
}

bool qore_object_private::sandboxedWriterDeniedIntern(const qore_class_private& class_ctx) const {
    // no code in the process was ever sandboxed, so no class is sandboxed code (a class is only if its Program was
    // sandboxed, which sets the flag first): only the rule of objects with lent state can apply (qore#8007)
    if (!qore_sandbox_owner_rules_active()) {
        return lent_state && lentStateDeniedIntern(class_ctx);
    }
    // the code of a class that trusted code declared: for an object with lent state, unless code restricted from a
    // domain that the object is lent for declared it (qore#8007)
    if (!class_ctx.isSandboxedCode()) {
        return lent_state && lentStateDeniedIntern(class_ctx);
    }
    // an object of the writing code's class or of a subclass of it: that code is part of the object's class already.
    // The class is found by its ID, not by qore_class_private::equal(), which also matches a class of another Program
    // with the same name and signature, such as one that sandboxed code declares to look like a trusted class.  A class
    // ID is given to a class when it is declared and kept only by the copies of that class (in the Programs that
    // inherit or import it), which have the source Program of the class: a class with the ID of the writing code's
    // class is that class, declared by the same sandboxed code (a copy of a trusted class is not sandboxed code, and
    // its writes returned above)
    ClassAccess access = Public;
    if (qore_class_private::get(*theclass)->getClassIntern(class_ctx.classID, access, true)) {
        return false;
    }
    const QoreSandboxContext* owner = getSandboxOwner();
    return !qore_sandbox_current_code_created(owner, owner);
}

bool qore_object_private::heldReaderDeniedIntern(const qore_class_private& class_ctx) const {
    // as for sandboxedWriterDeniedIntern()
    if (!qore_sandbox_owner_rules_active()) {
        return lent_state && lentStateDeniedIntern(class_ctx);
    }
    // the code of a class that trusted code declared: for an object with lent state, as for
    // sandboxedWriterDeniedIntern(), which needs no sandbox of the thread for it (qore#8007)
    if (!class_ctx.isSandboxedCode()) {
        return lent_state && lentStateDeniedIntern(class_ctx);
    }
    // an object of the reading code's class or of a subclass of it, as for sandboxedWriterDeniedIntern()
    ClassAccess access = Public;
    if (qore_class_private::get(*theclass)->getClassIntern(class_ctx.classID, access, true)) {
        return false;
    }
    // the owner is not decided with the object's lock held: fails closed
    return true;
}

int qore_object_private::checkSandboxedMemberReadIntern(const char* mem, const qore_class_private* lookup_ctx,
        const qore_class_private& reader_ctx, ExceptionSink* xsink) const {
    // no code in the process was ever sandboxed: only an object with lent state can be refused (qore#8007; see
    // sandboxedWriterDeniedIntern())
    if (!lent_state && !qore_sandbox_owner_rules_active()) {
        return 0;
    }
    const QoreMemberInfo* mi = qore_class_private::get(*theclass)->runtimeGetMemberInfo(mem, lookup_ctx);
    // an undeclared or public member
    if (!mi || mi->access <= Public) {
        return 0;
    }
    if (!sandboxedWriterDeniedIntern(reader_ctx)) {
        return 0;
    }
    if (!reader_ctx.isSandboxedCode()) {
        xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "the code of class '%s', which code restricted from a "
            "functional domain that the object is lent for declared, cannot read non-public member '%s' of an object "
            "of class '%s' that trusted code lent", reader_ctx.name.c_str(), mem, theclass->getName());
        return -1;
    }
    xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "the code of class '%s', which sandboxed code declared, "
        "cannot read non-public member '%s' of an object of class '%s' that its sandbox did not create",
        reader_ctx.name.c_str(), mem, theclass->getName());
    return -1;
}

bool qore_object_private::isCreatorRefusedByHostPublication(const QoreClass& cls) {
    const qore_class_private* qc = qore_class_private::get(cls);
    const QoreProgram* code_pgm = qore_object_get_code_program(*qc);
    // as the constructor captures it (see there)
    QoreSandboxContext* undetached = nullptr;
    QoreSandboxContext* ctx = qore_capture_sandbox_provenance(code_pgm, code_pgm && qc->spansPrograms(), nullptr,
        &undetached, !code_pgm && qc->sys && qore_program_restrictions_seen.load(std::memory_order_relaxed));
    const bool rv = ctx && qore_provenance_refuses_host_publication(*ctx);
    if (ctx) {
        ctx->deref();
    }
    if (undetached) {
        undetached->deref();
    }
    return rv;
}

void qore_object_private::setCopyProvenance(const qore_object_private& source,
        const QoreSandboxProvenanceHelper* source_frame) {
    // the source's provenance replaces the copier's own below, so whether a publication of host code refuses the
    // copier is decided here, by the rule for an object that the copier creates (qore#9647); a sandbox that governs
    // code gets no isolation domain later.  A source with a provenance governs the creation of the copy as well, so the
    // copy's own record is that of the copier and the source's creator: if it is not refused, neither of them is; if it
    // is, a refused source refuses the copy through its provenance, which the copy gets, and only for another source
    // is the copier judged alone, without the source's frame; an object created without that frame (one that shares the
    // state of the source, qore#9565) has the record of its creator alone already
    bool copier_refused = sandbox_provenance && qore_provenance_refuses_host_publication(*sandbox_provenance);
    if (copier_refused && source.sandbox_provenance) {
        copier_refused = !qore_provenance_refuses_host_publication(*source.sandbox_provenance)
            && (!source_frame || qore_creator_refused_without_frame(*source_frame, *theclass));
    }
    // a copy of an object created in a detached call is not the host's own either, nor is a copy that code that a
    // sandbox governs makes: its own creation recorded the provenance or the owner of that code (or was detached),
    // which the source's replace below; it is marked as an object created in a detached call (qore#7882); a copy whose
    // creation recorded only restrictions (those of the source's creator, or of a copier that no sandbox governs) is
    // not one that a sandbox governs (qore#8245, qore#6948)
    if (source.created_detached || copier_refused
            || (sandbox_provenance && qore_provenance_is_sandbox_made(*sandbox_provenance)) || getSandboxOwner()) {
        created_detached = true;
        // a copy of a refused copy is refused too, whoever makes it (qore#9647)
        copied_by_tenant = source.copied_by_tenant || copier_refused;
        // the sandboxes that created the copy detached, for the selection of a governed publication (qore#8574): a
        // copy that a detached call created keeps its own; else those of the copying code, if a sandbox governs it,
        // before the source's provenance replaces its own below; else the source's (none: no governed publication
        // freezes the copy)
        if (!detached_creator) {
            // (a record of restrictions alone names no sandbox: qore#6948)
            QoreSandboxContext* creator = sandbox_provenance && qore_provenance_is_sandbox_made(*sandbox_provenance)
                ? sandbox_provenance : getSandboxOwner();
            if (!creator) {
                creator = source.detached_creator;
            }
            if (creator) {
                creator->ref();
                detached_creator = creator;
            }
        }
    }
    // a copy of an object that the code of a sandboxed Program that no manager governed created is not the host's own
    // either: it has the source's provenance, which records nothing then (qore#9328)
    if (source.created_unmanaged_sandboxed) {
        created_unmanaged_sandboxed = true;
    }
    QoreSandboxContext* src = source.sandbox_provenance;
    QoreSandboxContext* src_owner = source.getSandboxOwner();
    // the restrictions of the code that copies an object of a builtin class, recorded when the copy was created (see
    // qore_capture_sandbox_provenance()), are kept with those of the source's creator: the copy's builtin methods run
    // where the copying code is not on the stack, as the source's do (qore#7039); its sandbox stays the source's
    // (and its restrictions for the Programs that the copy's builtin methods create, with the source's: a copier whose
    // origin the source's covers can still have stricter ones)
    // (the records of the restrictions for the creation of Programs are merged as they are, so that the merged record
    // holds only while both do, see QoreProgramCreationRecord)
    QoreParseOptions copier_origin;
    bool copier_creation = false;
    const QoreProgramCreationRecord no_record;
    const QoreProgramCreationRecord& src_creation = src ? src->program_creation : no_record;
    const QoreParseOptions src_origin = src ? src->origin_restrictions : QoreParseOptions();
    if (sandbox_provenance && theclass->isSystem()) {
        copier_origin = sandbox_provenance->origin_restrictions & ~src_origin;
        copier_creation = sandbox_provenance->program_creation != src_creation;
    }
    // the same for the builtin origin of an object of a class that inherits a builtin class: the copier's (set when the
    // copy was created) with the source's; allocated before anything is changed
    std::unique_ptr<QoreSandboxContext> new_builtin_origin;
    QoreSandboxContext* src_bo = source.builtin_origin;
    if (src_bo && builtin_origin && ((builtin_origin->origin_restrictions & ~src_bo->origin_restrictions)
            || builtin_origin->program_creation != src_bo->program_creation)) {
        new_builtin_origin.reset(new QoreSandboxContext(false));
        new_builtin_origin->origin_restrictions = src_bo->origin_restrictions | builtin_origin->origin_restrictions;
        new_builtin_origin->builtin_origin = true;
        // (if the records cannot be merged, no record is kept: all of the origin restrictions count; fails closed)
        new_builtin_origin->program_creation = QoreProgramCreationRecord::mergeOrNone(src_bo->program_creation,
            src_bo->origin_restrictions, builtin_origin->program_creation, builtin_origin->origin_restrictions);
    }
    QoreSandboxContext* prov;
    if (copier_origin || copier_creation) {
        // the restrictions of the source's creator and the copier for the creation of Programs (qore#7039); made and
        // allocated before anything is changed: std::bad_alloc from the allocation leaves the copy as it was; if the
        // records cannot be merged, no record is kept: all of the origin restrictions count (fails closed)
        QoreProgramCreationRecord creation = QoreProgramCreationRecord::mergeOrNone(src_creation, src_origin,
            sandbox_provenance->program_creation, sandbox_provenance->origin_restrictions);
        prov = new QoreSandboxContext(src, QoreSandboxContext::CopyGoverning::Copy);
        prov->origin_restrictions |= copier_origin;
        prov->program_creation = std::move(creation);
    } else {
        prov = src;
        if (prov) {
            prov->ref();
        }
    }
    // the context of a sandbox that the source was transferred to is referenced on its own
    if (src_owner && src_owner != prov) {
        src_owner->ref();
    }
    QoreSandboxContext* old_owner = sandbox_owner.exchange(src_owner, std::memory_order_acq_rel);
    if (old_owner && old_owner != sandbox_provenance) {
        old_owner->deref();
    }
    if (sandbox_provenance) {
        sandbox_provenance->deref();
    }
    sandbox_provenance = prov;
    if (new_builtin_origin) {
        builtin_origin->deref();
        builtin_origin = new_builtin_origin.release();
    } else if (src_bo) {
        // the copier recorded nothing more than the source
        src_bo->ref();
        if (builtin_origin) {
            builtin_origin->deref();
        }
        builtin_origin = src_bo;
    }
}

void qore_object_private::setSharedStateProvenance(const qore_object_private& source) {
    assert(this != &source);
    // true if code that a sandbox governs created the object, or a sandbox owns it; the restrictions of its creator
    // alone do not count (qore#6948)
    auto sandboxed = [] (const qore_object_private& o) {
        return o.created_detached || o.created_unmanaged_sandboxed || o.getSandboxOwner()
            || (o.sandbox_provenance && qore_provenance_is_sandbox_made(*o.sandbox_provenance));
    };
    if (sandboxed(source) || ((source.sandbox_provenance || source.builtin_origin) && !sandboxed(*this))) {
        setCopyProvenance(source, nullptr);
    }
}

int qore_object_private::checkSandboxedMethodCallIntern(const QoreObject& obj, const char* mname,
        ExceptionSink* xsink) {
    const qore_object_private* priv = obj.priv;
    // no code in the process was ever sandboxed: only an object with lent state can be refused (qore#8007; see
    // sandboxedWriterDeniedIntern())
    if (!priv->lent_state && !qore_sandbox_owner_rules_active()) {
        return 0;
    }
    const qore_class_private* class_ctx = runtime_get_class();
    // no class context (no access to non-public methods besides a call of self)
    if (!class_ctx) {
        return 0;
    }
    // a call of self by the code of the object's class or of a parent class of it; the class context alone is the
    // creator's for a call through a method call reference that the code of a lent-gated class created
    // (qore_call_ref_lent_ctx(), qore#8007), whose stack object is the one of the code that calls the reference
    if (&obj == runtime_get_stack_object()) {
        ClassAccess access = Public;
        if (qore_class_private::get(*priv->theclass)->getClassIntern(class_ctx->classID, access, true)) {
            return 0;
        }
    }
    // the call can have entered the Program of the method already (CodeEvaluationHelper); the code that makes it is
    // the code of class_ctx, whose sandboxes are decided in the Program of that class
    bool denied;
    if (class_ctx->spgm.load(std::memory_order_acquire) == getProgram()) {
        denied = priv->sandboxedWriterDeniedIntern(*class_ctx);
    } else {
        // a reference to the Program of the calling class, which this cold path takes as the other readers do
        struct ProgramRefHolder {
            ~ProgramRefHolder() {
                if (p) {
                    p->deref();
                }
            }
            QoreProgram* p;
        } cpgm{class_ctx->getReferencedSourceProgram()};
        if (!cpgm.p) {
            // the Program has released the class: the call is refused if its code was sandboxed (fails closed), and
            // for an object with lent state if its code was restricted from a lent domain (qore#8007)
            denied = class_ctx->isSandboxedCode() || priv->lentStateDenied(*class_ctx);
        } else {
            try {
                QoreProgramContextHelper pch(cpgm.p);
                denied = priv->sandboxedWriterDeniedIntern(*class_ctx);
            } catch (std::bad_alloc&) {
                // the sandboxes cannot be resolved: fails closed
                denied = true;
            }
        }
    }
    if (!denied) {
        return 0;
    }
    if (!class_ctx->isSandboxedCode()) {
        xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "the code of class '%s', which code restricted from a "
            "functional domain that the object is lent for declared, cannot call non-public method '%s()' of an "
            "object of class '%s' that trusted code lent", class_ctx->name.c_str(), mname,
            priv->theclass->getName());
        return -1;
    }
    xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "the code of class '%s', which sandboxed code declared, "
        "cannot call non-public method '%s()' of an object of class '%s' that its sandbox did not create",
        class_ctx->name.c_str(), mname, priv->theclass->getName());
    return -1;
}

bool qore_object_private::callerReadsNonPublicMembersIntern() const {
    // the code of a class that trusted code declared, or of a trusted Program that is not a library module's (such as
    // the host's), reads the objects of trusted code as it did before the rule, also for a sandboxed caller; an object
    // that a sandbox owns only for that sandbox, so that trusted code cannot show a sandboxed caller the state of
    // another sandbox's objects.  The owner decides, not the creation provenance: an object that trusted code created
    // while it served sandboxed code is governed by that code's sandbox but owned by no sandbox, so it is an object of
    // trusted code, which its own class reads as a whole (qore#7921).  A builtin class (such as Serializable) and
    // library code read for their caller, which decides
    if (!getSandboxOwner()) {
        const qore_class_private* class_ctx = runtime_get_class();
        if (class_ctx && !class_ctx->sys) {
            if (!class_ctx->isSandboxedCode()) {
                return true;
            }
        } else {
            // the Program of the calling code (the global ::getProgram()), never the object's: tenant code without a
            // class context is refused by it; qualified so that a member function of the same name cannot shadow it
            const QoreProgram* pgm = ::getProgram();
            if (pgm && !qore_program_is_sandboxed(pgm) && !qore_program_is_library_module(pgm)) {
                return true;
            }
        }
    }
    return qore_caller_created_object(*obj);
}

QoreHashNode* qore_object_private::copyDataForCaller(ExceptionSink* xsink, bool throw_exception) const {
    if (!QoreFormatPublicMembersHelper::active() && callerReadsNonPublicMembers()) {
        return copyData(xsink, throw_exception);
    }
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        if (throw_exception) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        }
        return nullptr;
    }

    // the public members, as code outside the class sees them
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), xsink);
    ConstHashIterator hi(data);
    while (hi.next()) {
        if (theclass->isPrivateMember(hi.getKey())) {
            continue;
        }
        // only memory that cannot be allocated for the member (std::bad_alloc) can fail here
        qore_hash_private::get(**h)->setKeyValueIntern(hi.getKey(), hi.getReferenced());
    }
    return h.release();
}

void qore_object_private::raiseSandboxedMemberWriteError(const char* mem, const qore_class_private* class_ctx,
        ExceptionSink* xsink) const {
    assert(class_ctx);
    if (!class_ctx->isSandboxedCode()) {
        xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "the code of class '%s', which code restricted from a "
            "functional domain that the object is lent for declared, cannot change non-public member '%s' of an "
            "object of class '%s' that trusted code lent", class_ctx->name.c_str(), mem, theclass->getName());
        return;
    }
    xsink->raiseException("SANDBOX-OBJECT-ACCESS-ERROR", "the code of class '%s', which sandboxed code declared, "
        "cannot change non-public member '%s' of an object of class '%s' that its sandbox did not create",
        class_ctx->name.c_str(), mem, theclass->getName());
}

int qore_object_private::getLValueResolved(const char* key,
        const QoreMemberInfo& info, const qore_class_private* class_ctx,
        LValueHelper& lvh, bool for_remove, ExceptionSink* xsink) {
    return getLValueResolvedPrehashed(key, 0, info, class_ctx, lvh,
        for_remove, xsink);
}

int qore_object_private::getLValueResolvedPrehashed(const char* key,
        size_t hash, const QoreMemberInfo& info,
        const qore_class_private* class_ctx, LValueHelper& lvh,
        bool for_remove, ExceptionSink* xsink) {
    // a declared member held in external storage is bound to a temporary that is written with its setter
    if (info.getAccessors()) {
        // a member of a shared object is resolved to be written, unless the value of a reference is only read
        // (qore#6843)
        if (!lvh.isReadValueOnly() && checkSharedLValueChange(key, lvh, xsink, for_remove)) {
            return -1;
        }
        lvh.disableMemberWriteBack();
        return lvh.setMemberWriteGateLValue(obj, key, &info);
    }
    const qore_class_private* member_class_ctx =
        info.getClassContext(class_ctx);
    // the type of the declaration whose storage the access uses (issue #6670)
    const QoreTypeInfo* mti = qore_substitute_type_params_if_needed(
        info.getStorageTypeInfo(key, member_class_ctx),
        instantiated_type ? instantiated_type.get() : theclass->getTypeInfo());

    qore_object_lock_handoff_helper qolhh(this, lvh);
    if (status == OS_DELETED) {
        qore_raise_deleted_object_for(xsink, obj,
            "write attempted to member \"%s\" in an already-deleted object",
            key);
        return -1;
    }
    qolhh.stayLocked();
    // a member of a shared object is resolved to be written, unless the value of a reference is only read (qore#6843);
    // decided with the object's lock held (qore#7882); one test of the byte, the rest out of line
    if (!lvh.isReadValueOnly() && hasMemberWriteGate()) [[unlikely]] {
        SharedMemberLValueArgs args{key, 0, hash, nullptr, member_class_ctx, mti, for_remove, xsink};
        return getSharedMemberLValuePrehashed(args, lvh);
    }
    return bindMemberLValuePrehashedImpl<false>(key, hash, lvh, member_class_ctx, mti, for_remove);
}

template <bool Shared>
QORE_INTERN_ALWAYS_INLINE int qore_object_private::bindMemberLValuePrehashedImpl(const char* key, size_t hash,
        LValueHelper& lvh, const qore_class_private* member_class_ctx, const QoreTypeInfo* mti, bool for_remove) {
    QoreHashNode* odata = member_class_ctx
        ? getCreateInternalData(member_class_ctx) : data;
    HashMember* member;
    if (hash) {
        member = for_remove
            ? odata->priv->findMemberPrehashed(key, hash)
            : odata->priv->findCreateMemberPrehashed(key, hash);
    } else {
        member = for_remove
            ? odata->priv->findMember(key)
            : odata->priv->findCreateMember(key);
    }
    if (!member) {
        return -1;
    }
    if (Shared) {
        bindMemberLValue(member->val, mti, lvh);
    } else {
        lvh.setValue(member->val, mti);
    }
    lvh.setObjectContext(this);
    return 0;
}

int qore_object_private::getSharedMemberLValuePrehashed(const SharedMemberLValueArgs& a, LValueHelper& lvh) {
    if (checkSharedLValueChangeIntern(a.key, lvh, a.xsink, a.for_remove)) {
        return -1;
    }
    if (bindMemberLValuePrehashedImpl<true>(a.key, a.hash, lvh, a.member_class_ctx, a.mti, a.for_remove)) {
        return -1;
    }
    // the lock is held until the lvalue helper commits the change (qore#8992)
    noteSharedChange(a.key, []() { return runtime_get_class(); });
    lockRegisteredMemberChange(lvh);
    return 0;
}

int qore_object_private::tryAssignScalarMemberResolvedPrehashed(
        const char* key, size_t hash, const QoreMemberInfo& info,
        const qore_class_private* member_class_ctx, QoreValue value,
        qore_type_t expected_type, ExceptionSink* xsink) {
    // a member held in external storage has no value in the object to assign; the caller uses the lvalue path, as
    // for a shared object, whose change the lvalue path checks (qore#6843), and for an object that a data breakpoint
    // watches, whose write the lvalue path notes (qore#5565)
    if (value.getType() != expected_type || info.getAccessors()) {
        return 0;
    }
    const QoreTypeInfo* member_type = qore_substitute_type_params_if_needed(
        info.getStorageTypeInfo(key, member_class_ctx),
        instantiated_type ? instantiated_type.get() : theclass->getTypeInfo());
    if (QoreTypeInfo::parseReturns(member_type, expected_type) != QTI_IDENT) {
        return 0;
    }

    QoreSafeVarRWWriteLocker sl(rml);
    if (status == OS_DELETED) {
        qore_raise_deleted_object_for(xsink, obj,
            "write attempted to member \"%s\" in an already-deleted object",
            key);
        return -1;
    }
    // shared, watched or registered: the lvalue path checks the change and notes the write; tested with the lock
    // held, which a registration's second walk takes too (qore#5565, qore#6843, qore#7882)
    if (hasMemberWriteGate()) [[unlikely]] {
        return 0;
    }

    QoreHashNode* odata = member_class_ctx
        ? getCreateInternalData(member_class_ctx) : data;
    HashMember* member = hash
        ? odata->priv->findCreateMemberPrehashed(key, hash)
        : odata->priv->findCreateMember(key);
    if (!member->val.isNothing()
            && member->val.getType() != expected_type) {
        return 0;
    }
    AbstractQoreNode* old = member->val.assign(value);
    assert(!old);
    (void)old;
    return 1;
}

QoreValue qore_object_private::getReferencedMemberForSelf(const char* mem, ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (cls->memberGate && (cls->member_write_gate || cls->memberGate->isBuiltin()) && !cls->members.find(mem)) {
        return cls->evalMemberGate(obj, mem, xsink);
    }
    // a member of self: the sandboxed read rule allows it (qore#7033)
    return getReferencedMemberNoMethodIntern<false>(mem, xsink);
}

QoreValue qore_object_private::getReferencedMemberNoMethod(const char* mem, ExceptionSink* xsink) const {
    return getReferencedMemberNoMethodIntern<true>(mem, xsink);
}

template <bool CheckRead>
QoreValue qore_object_private::getReferencedMemberNoMethodIntern(const char* mem, ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    const qore_class_private* class_ctx = runtime_get_class();
    // the sandboxed read rule (qore#7033), also for a member held in external storage
    if constexpr (CheckRead) {
        if (checkSandboxedMemberRead(mem, class_ctx, class_ctx, xsink)) {
            return QoreValue();
        }
    }
    if (const QoreMemberInfo* ami = cls->findAccessorMember(mem)) {
        return cls->evalMemberAccessorGet(obj, mem, *ami, xsink);
    }
    const qore_class_private* member_class_ctx = cls->runtimeGetMemberContext(mem, class_ctx);

    // the accessor members were checked above (#6272)
    return getReferencedMemberNoMethodResolvedNoAccessor(mem, member_class_ctx, xsink);
}

QoreValue qore_object_private::getReferencedMemberNoMethodResolved(
        const char* mem, const qore_class_private* member_class_ctx,
        ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (const QoreMemberInfo* ami = cls->findAccessorMember(mem)) {
        return cls->evalMemberAccessorGet(obj, mem, *ami, xsink);
    }
    return getReferencedMemberNoMethodResolvedNoAccessor(mem, member_class_ctx, xsink);
}

QoreValue qore_object_private::getReferencedMemberNoMethodResolvedNoAccessor(
        const char* mem, const qore_class_private* member_class_ctx,
        ExceptionSink* xsink) const {
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, mem, theclass->getName());
        return QoreValue();
    }

    const QoreHashNode* odata = member_class_ctx ? getInternalData(member_class_ctx) : data;

    QoreValue rv{};
    if (odata) {
        rv = qore_hash_private::get(*odata)->getReferencedKeyValueIntern(mem);
    }
    return rv;
}

QoreValue qore_object_private::getReferencedMemberNoMethodResolvedPrehashed(
        const char* mem, size_t hash,
        const qore_class_private* member_class_ctx,
        ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (const QoreMemberInfo* ami = cls->findAccessorMember(mem)) {
        return cls->evalMemberAccessorGet(obj, mem, *ami, xsink);
    }
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, mem, theclass->getName());
        return QoreValue();
    }

    const QoreHashNode* odata =
        member_class_ctx ? getInternalData(member_class_ctx) : data;
    return odata
        ? qore_hash_private::get(*odata)
            ->getReferencedKeyValuePrehashedIntern(mem, hash)
        : QoreValue();
}

int qore_object_private::compareMemberBitsResolvedPrehashed(const char* mem, size_t hash,
        const qore_class_private* member_class_ctx, uint64_t bits, QoreValue& value,
        ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (const QoreMemberInfo* ami = cls->findAccessorMember(mem)) {
        value = cls->evalMemberAccessorGet(obj, mem, *ami, xsink);
        return *xsink ? -1 : 0;
    }
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, mem, theclass->getName());
        return -1;
    }

    const QoreHashNode* odata = member_class_ctx ? getInternalData(member_class_ctx) : data;
    const HashMember* m = odata ? qore_hash_private::get(*odata)->findMemberPrehashed(mem, hash) : nullptr;
    QoreValue v = m ? m->val : QoreValue();
    uint64_t vbits;
    static_assert(sizeof(vbits) == sizeof(v), "a value is 64 bits");
    memcpy(&vbits, &v, sizeof(vbits));
    // the value cannot be released while the read lock is held; an identical value is equal to the other one with
    // isEqualHard(), as the native code of a hard comparison decides for the same bits
    if (vbits == bits && !v.isFloat() && (!v.isPointer() || !v.getPtr() || !v.getPtr()->needs_eval())) {
        return 1;
    }
    value = v.refSelf();
    return 0;
}

int qore_object_private::compareMemberObject(const char* mem, const QoreClass* cls, const QoreObject* o,
        QoreValue& value, ExceptionSink* xsink) const {
    const qore_class_private* obj_cls = qore_class_private::get(*theclass);
    assert(!obj_cls->findAccessorMember(mem));
    const qore_class_private* member_class_ctx = obj_cls->runtimeGetMemberContext(mem, qore_class_private::get(*cls));

    // the same object is stored again if the write checks or marks it (see the declaration).  Decided before the lock
    // is taken, while the member write decides with the lock held (getLValueImpl()): if this object is registered in
    // between, the registration finds "o" in the member and marks it itself, and a store left out changes nothing
    bool store = isShared();
    if (!store && isRegistered()) {
        const qore_object_private* opriv = o ? qore_object_private::get(*o) : nullptr;
        store = registeredCallerDecision()
            || (opriv && !opriv->process_constant
                && (!opriv->isRegistered() || opriv->isRegisteredContentsPending()));
    }

    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, obj, mem, theclass->getName());
        return -1;
    }

    const QoreHashNode* odata = member_class_ctx ? getInternalData(member_class_ctx) : data;
    QoreValue v = odata ? qore_hash_private::get(*odata)->getKeyValueIntern(mem) : QoreValue();
    const QoreObject* held = nullptr;
    if (v.isOpaqueObject()) {
        held = v.getOpaqueObject();
    } else if (v.getType() == NT_OBJECT) {
        held = v.get<const QoreObject>();
    }
    // the object cannot be released while the read lock is held
    if (!store && (o ? held == o : v.isNothing())) {
        return 1;
    }
    value = v.refSelf();
    return 0;
}

void qore_object_private::setValue(const char* key, QoreValue val, ExceptionSink* xsink) {
    // get the current class context
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && (!qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)
        || !class_ctx->runtimeIsMemberInternal(key))) {
        class_ctx = nullptr;
    }

    setValueIntern(class_ctx, key, val, xsink);
}

// here if class_ctx is set it means that the member is an internal member and also that class_ctx is the current
// runtime class context
QORE_INTERN_ALWAYS_INLINE void qore_object_private::setValueStoreIntern(const qore_class_private* class_ctx,
        const char* key, QoreValue val, int registered, bool lent, ExceptionSink* xsink) {
    // the lists and hashes that the value of a lent object holds weakly, released after the object's lock (qore#9701)
    QoreWeakTargetHolder weak_targets(xsink);
    // a declared member held in external storage is written with its setter; the value is consumed in any case
    {
        const qore_class_private* cls = qore_class_private::get(*theclass);
        if (const QoreMemberInfo* ami = cls->findAccessorMember(key)) {
            ValueHolder holder(val, xsink);
            if (registered == 1) {
                // the value before the write is the setter's: fails closed for governed code
                std::string what = "change member '";
                what += key;
                what += "' held in external storage of";
                raiseRegisteredChangeError(what.c_str(), nullptr, xsink);
                return;
            }
            // the value that is checked is the one that the setter gets: another thread cannot change it in between
            // (qore#9701)
            if (holder->hasNode() && isMarkedLent() && qore_lent_value_prepare(*holder, weak_targets, xsink)) {
                return;
            }
            // a lent object: compared with no value, as the value before the write is the setter's (qore#9701)
            if (lent) {
                std::string desc;
                QoreValue ov;
                int rc = qore_lent_changes_check(&ov, &*holder, 1, weak_targets, &desc, xsink);
                if (rc) {
                    if (rc == -1) {
                        std::string what = "change member '";
                        what += key;
                        what += "' held in external storage of";
                        raiseLentChangeError(what.c_str(), desc.c_str(), xsink);
                    }
                    return;
                }
            }
            // code that no sandbox governs: the setter marks what it stores in the object before it stores it
            // (qore_registered_object_mark_store()); a value that it rejects is not marked
            cls->evalMemberAccessorSet(obj, key, *ami, *holder, xsink);
            return;
        }
    }
    // what a registered object holds is a container that no weak reference designates: the value is copied if it holds
    // one (qore#8936); decided here for every rule of the write, as the later marks of the graph assume it
    // the same for a lent object, whoever writes (qore#9701)
    if (qore_weak_container_holders.load(std::memory_order_relaxed)
            && (write_gate.load(std::memory_order_acquire) & (WG_REGISTERED | WG_MORE_RULES))) [[unlikely]] {
        if (hasLentMembers() && isMemberPublicFor(key, class_ctx) ? qore_lent_value_prepare(val, weak_targets, xsink)
                : isRegistered() && qore_weak_target_detach(val, weak_targets, xsink)) {
            val.discard(xsink);
            return;
        }
    }
    QoreValue old_value{};

    // initial count (true = possible recursive cycle, false = no cycle possible)
    bool before;
    bool after = needs_scan(val);

    // the value is consumed also if the object was deleted; it is released after the lock (qore#6839)
    ValueHolder unused_val(xsink);
    // true once the graph of the value is marked (code that no sandbox governs, for a registered object)
    bool walked = false;
    // true if a registration accepted the object after the test above: the value is copied before it is walked
    bool registered_late = false;
    for (;;) {
        // what host code stores in a registered object: the whole graph of the value is marked before the object's lock
        // is taken, with no lock of an object held, waiting for the locks of the objects that it reads; the change is
        // made only if it can be marked in full (qore#7882).  Everything that can refuse the change is decided before
        // (the rules above, the setter of a member held in external storage); an exception between the walk and the
        // store, or the deletion of the object meanwhile, leaves the graph marked (over-marking)
        if (registered == 0 && !walked) [[unlikely]] {
            // a deleted object is refused before anything is marked
            if (status.load(std::memory_order_acquire) == OS_DELETED) {
                qore_make_access_deleted_object_exception(xsink, obj, key, theclass->getName());
                val.discard(xsink);
                return;
            }
            if (registered_late && qore_weak_container_holders.load(std::memory_order_relaxed)) {
                if (qore_weak_target_detach(val, weak_targets, xsink)) {
                    val.discard(xsink);
                    return;
                }
                after = needs_scan(val);
            }
            std::string what = "change member '";
            what += key;
            what += "' of";
            if (qore_registered_mark_before_store(&val, 1, false, what.c_str(), theclass->getName(), xsink,
                    QoreRegisteredStoreTarget(this, key))) {
                val.discard(xsink);
                return;
            }
            walked = true;
            // code that the walk ran can have compared the watches of a watched member before the store
            noteWatchedWriteAfterWalk();
#ifdef DEBUG
            // a test fails the store here, as an allocation failure between the walk and the store would
            if (qore_dbg_registered_store_fails_once()) {
                val.discard(xsink);
                xsink->raiseException("DBG-STORE-FAILURE", "the store of member '%s' failed after its value was "
                    "marked (a test)", key);
                return;
            }
#endif
        }
        QoreSafeVarRWWriteLocker sl(rml);

        if (status == OS_DELETED) {
            qore_make_access_deleted_object_exception(xsink, obj, key, theclass->getName());
            unused_val = val;
            return;
        }

        QoreHashNode* odata = class_ctx ? getCreateInternalData(class_ctx) : data;

        // registered since the decision before the lock (qore#7882), or written in an update scope, whose decision is
        // made here, with the lock held (qore#8936)
        if (registered < 0 && isRegistered()) [[unlikely]] {
            registered = registeredCallerDecision();
            if (registered == 2) {
                // an update scope stores the value without the rules; the pinned containers it holds are marked as
                // the member write of Qore code marks them, so that their weak aliases keep the rule of the graph
                // (this reads no object and takes no lock)
                if (qore_registered_mark_stored_pinned(val, xsink)) {
                    unused_val = val;
                    return;
                }
                registered = -1;
            } else if (registered < 0) {
                unused_val = val;
                std::string what = "change member '";
                what += key;
                what += "' of";
                raiseRegisteredChangeError(what.c_str(), nullptr, xsink);
                return;
            } else if (!registered) {
                // marked with the lock released, and decided again
                registered_late = true;
                continue;
            }
        }
        // the change of a registered object by governed code, decided with the lock held (qore#7882): it may replace
        // the member's value with plain data or registered objects only, and drops no object or code that it held
        if (registered == 1) [[unlikely]] {
            std::string desc;
            QoreValue ov = odata->getKeyValue(key);
            int rc;
            try {
                rc = qore_registered_changes_check(&ov, &val, 1, &desc, xsink);
            } catch (const std::bad_alloc&) {
                // fails closed; the value is released after the lock
                qore_raise_allocation_failure(xsink, "the check of a change of a registered object");
                rc = -2;
            }
            if (rc) {
                unused_val = val;
                if (rc == -1) {
                    std::string what = "change member '";
                    what += key;
                    what += "' of";
                    raiseRegisteredChangeError(what.c_str(), desc.c_str(), xsink);
                }
                return;
            }
            // the value passed the check: its pinned lists and hashes become part of the graph, so that a write
            // through a weak reference that the caller kept to one applies the rule (qore#8936)
            if (qore_registered_mark_stored_pinned(val, xsink)) {
                unused_val = val;
                return;
            }
        }
        // the change of a public member of a lent object by code that does not own it, decided with the lock held
        // (qore#9701)
        if (lent) [[unlikely]] {
            std::string desc;
            QoreValue ov = odata->getKeyValue(key);
            int rc;
            try {
                rc = qore_lent_changes_check(&ov, &val, 1, weak_targets, &desc, xsink);
                if (rc == -1) {
                    std::string what = "change member '";
                    what += key;
                    what += "' of";
                    raiseLentChangeError(what.c_str(), desc.c_str(), xsink);
                }
            } catch (const std::bad_alloc&) {
                // fails closed; the value is released after the lock
                qore_raise_allocation_failure(xsink, "the check of a change of a lent object");
                rc = -2;
            }
            if (rc) {
                unused_val = val;
                return;
            }
        }

        //printd(0, "qore_object_private::setValueIntern() obj: %p '%s' class_ctx: %p '%s' odata: %p v: %s\n", obj,
        //    key, class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a", odata, val.getFullTypeName());

        old_value = qore_hash_private::get(*odata)->takeKeyValueIntern(key, this);

        before = needs_scan(old_value);

        // takeKeyValueIntern() and setKeyValue() keep the scan count of this object
        qore_hash_private::get(*odata)->setKeyValue(key, val, this, xsink);
        // with the lock held (qore#8992)
        noteSharedChange(key, [class_ctx]() { return class_ctx ? class_ctx : runtime_get_class(); });

        // only set before if there was an object requiring a scan and the current object might have had a recursive reference
        if (before && !mightHaveRecursiveReferences())
            before = false;
        break;
    }

    // scan object if necessary
    if (before || after) {
        // the set does not count an edge added here until the scan has followed the object's edges; see
        // RObject::edgesAdded()
        edgesAdded();
        RSetHelper rsh(*this, xsink);
    }

    // released after the scan has repaired the sets that counted the edge to it; see ~LValueHelper
    old_value.discard(xsink);
}

void qore_object_private::setValueIntern(const qore_class_private* class_ctx, const char* key, QoreValue val,
        ExceptionSink* xsink) {
    // one test for a constant of the whole process (qore#6749), an object that a data breakpoint watches (qore#5565),
    // a shared object (qore#6843) and an object that a process-wide registration accepted (qore#7882): the write of
    // another object runs the instructions that it ran before
    uint8_t gate = write_gate.load(std::memory_order_relaxed);
    if (gate & (WG_PROCESS_CONSTANT | WG_MEMBER_WRITE)) [[unlikely]] {
        // a constant of the whole process gets no member from any code; the value is consumed in any case
        if (process_constant) {
            val.discard(xsink);
            raiseProcessConstantWrite(key, xsink);
            return;
        }
        // the C++ API writes the member: the write is noted for the writing thread before the rules and the store,
        // whose release of the replaced value can run code with events, and recorded for the other Programs after it,
        // also if the write is refused
        struct DataWatchPublishAfter {
            DataWatchPendingNote note;
            ~DataWatchPublishAfter() {
                if (note.obj) {
                    qore_data_watch_publish_object_write(note);
                }
            }
        } dw_publish_after;
        if (gate & WG_WATCHED) {
            dw_publish_after.note = qore_data_watch_note_object_write_pre(obj);
        }
        // the C++ member-write API applies the rules of a shared object (qore#6843) and of an object that a
        // process-wide registration accepted (qore#7882) as a member write of Qore code does; the value is consumed in
        // any case.  For a registered object: 1 = value-checked (trusted, governed, code), with the object's lock
        // held, where the member's value before the write is known; 0 = the whole graph of the value is marked before
        // the object's lock is taken (code that no sandbox governs)
        int registered = -1;
        if (isRegistered()) {
            registered = registeredCallerDecision();
            if (registered == 2) {
                // an update scope stores the value without the rules; the pinned containers it holds are marked with
                // the object's lock held, by the decision that setValueStoreIntern() makes again then (qore#8936)
                registered = -1;
            } else if (registered < 0) {
                val.discard(xsink);
                std::string what = "change member '";
                what += key;
                what += "' of";
                raiseRegisteredChangeError(what.c_str(), nullptr, xsink);
                return;
            }
            // (an object whose contents are still to be read is not read for the change of governed code, which the
            // rules of a registered object judge with its lock held; qore#8153)
        } else if (isShared() && checkSharedRuleIntern(key, xsink, false)) {
            val.discard(xsink);
            return;
        }
        setValueStoreIntern(class_ctx, key, val, registered, !class_ctx && lentRuleApplies(key), xsink);
        return;
    }
    setValueStoreIntern(class_ctx, key, val, -1, false, xsink);
}

QoreValue qore_object_private::getMemberValueForDataWatch(const char* member, bool& deleted) const {
    QoreSafeVarRWReadLocker sl(rml);
    if (status == OS_DELETED) {
        deleted = true;
        return QoreValue();
    }
    deleted = false;
    return data->getKeyValue(member).refSelf();
}

int qore_object_private::checkMemberForDataWatch(const char* member, ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    // a member held in external storage has no value in the object: reading it would run code
    if ((cls->member_write_gate && !cls->members.find(member)) || cls->findAccessorMember(member)) {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "member '%s' of class '%s' is held in external storage "
            "(a member gate or accessors), so it cannot be watched", member, theclass->getName());
        return -1;
    }
    // the watch reads the member as the debugger's reads through reflection do (NormalMember::getValue()), with the
    // privileges of the calling code: the object's Program must be readable for it, its sandboxing restrictions and
    // those of the object's Program must allow the class, and a member that is not public must be one that the
    // language lets it use (for code to which the language's member access applies), of an object that it owns
    // (qore#7033)
    {
        QoreReflectionCaller caller;
        const QoreProgram* opgm = obj->getProgram();
        if (caller.checkProgramAccess(opgm, "watch the members of objects of", QoreReflectionCaller::Access::Value,
                xsink)) {
            return -1;
        }
        bool caller_refused = false;
        int64 dom = theclass->getDomain();
        if (!caller.allowsDomain(dom, opgm, &caller_refused)) {
            // the error names the domains of the class that are refused, and the options that refuse them (qore#152)
            int64 denied = qore_reflection_denied_domains(caller, dom, opgm);
            xsink->raiseException("REFLECTION-ACCESS-ERROR", "%s sandboxing restrictions do not allow access to the "
                "members of the '%s' class; functional domain: %s", caller_refused ? "current Program"
                : "the class's Program's", theclass->getName(),
                qore_describe_source_domains(denied ? denied : dom).c_str());
            return -1;
        }
        const QoreMemberInfo* info = cls->members.find(member);
        if (info && info->access > Public) {
            const qore_class_private* decl = info->getClass();
            const QoreClass* dcls = decl ? decl->cls : theclass;
            if (!caller.canUseObjectElementClass(*obj, *dcls)) {
                xsink->raiseException("REFLECTION-ACCESS-ERROR", "member '%s' of class '%s' is reached through a "
                    "class inherited with private:internal, which the calling code may not use", member,
                    theclass->getName());
                return -1;
            }
            if (caller.checkClassElementAccess(dcls, info->access, "member", member, xsink)) {
                return -1;
            }
            if (qore_check_caller_owns_object(*obj, "watch a non-public member of", xsink)) {
                return -1;
            }
        }
    }
    QoreSafeVarRWReadLocker sl(rml);
    if (status == OS_DELETED) {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "the object of class '%s' has been deleted",
            theclass->getName());
        return -1;
    }
    // a private:internal member is held in the data of its class, which the write of the member with another class
    // context does not reach
    if (!data->existsKey(member) && cls->runtimeIsMemberInternal(member)) {
        xsink->raiseException("DATA-BREAKPOINT-ERROR", "member '%s' of class '%s' is a private:internal member, "
            "which data breakpoints do not support", member, theclass->getName());
        return -1;
    }
    return 0;
}

QoreValue qore_object_private::evalBuiltinMethodWithPrivateData(const QoreMethod& method,
        const BuiltinNormalMethodVariantBase* meth, const QoreListNode* args, RuntimeConfig& rc,
        ExceptionSink* xsink) {
    // get referenced object
    ReferenceHolder<AbstractPrivateData> pd(getReferencedPrivateData(
        qore_class_private::get(*meth->getClass())->methodID, xsink
    ), xsink);

    //printd(5, "qore_object_private::evalBuiltingMethodWithPrivateData() this: %p obj: %p (%s) pd: %p, call: "
    //       "%s::%s() class ID: %d method class ID: %d\n", this, obj, theclass->getName(), *pd,
    //       method.getClass()->getName(), method.getName(), method.getClass()->getID(),
    //       qore_class_private::get(*method->getClass())->methodID);

    if (*xsink) {
        assert(!pd);
        return QoreValue();
    }
    assert(pd);
    return meth->evalImpl(obj, *pd, args, rc, xsink);
}

#ifdef DEBUG
std::atomic<uint64_t> qore_raised_private_data_lookup_count{0};
#endif

AbstractPrivateData* qore_object_private::getReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const {
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
#ifdef DEBUG
        qore_raised_private_data_lookup_count.fetch_add(1, std::memory_order_relaxed);
#endif
        qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        return nullptr;
    }

    AbstractPrivateData* d = privateData ? privateData->getReferencedPrivateData(key) : nullptr;
    if (!d) {
#ifdef DEBUG
        qore_raised_private_data_lookup_count.fetch_add(1, std::memory_order_relaxed);
#endif
        // an object whose destructor is running has given up the private data of its builtin base classes (each
        // builtin base class frees its own as its destructor runs, before the destructors of the classes inherited
        // before it): the object is being deleted, which is not a class mismatch (qore#8035)
        if (status != OS_OK) {
            qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        } else {
            makeObjectIncompatibleException(xsink, theclass->getName());
        }
    }

    return d;
}

AbstractPrivateData* qore_object_private::tryGetReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const {
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED) {
#ifdef DEBUG
        qore_raised_private_data_lookup_count.fetch_add(1, std::memory_order_relaxed);
#endif
        qore_make_access_deleted_object_exception(xsink, obj, theclass->getName());
        return 0;
    }

    if (!privateData)
        return 0;

    return privateData->getReferencedPrivateData(key);
}

AbstractPrivateData* qore_object_private::getScanPrivateData(qore_classid_t key) const {
    QoreSafeVarRWReadLocker sl(rml);

    if (status == OS_DELETED || !privateData) {
        return nullptr;
    }

    return privateData->getReferencedPrivateData(key);
}

void qore_object_private::activateReleaseBudget(QoreObjectReleaseBudgetGuard& guard) const {
    if (sandbox_provenance && (sandbox_provenance->manager || sandbox_provenance->provenance_manager)) {
        guard.activate(sandbox_provenance->manager, sandbox_provenance->provenance_manager);
    }
}

void qore_object_private::doDeleteIntern(ExceptionSink* xsink, bool ref_taken) {
    printd(5, "qore_object_private::doDeleteIntern() execing destructor() obj: %p\n", obj);

    // the destructor can run while a value is converted
    QoreUncheckedConversionHelper checked(false);

    // destructors run by releasing a governed object and its members share a per-owner budget (qore#9788);
    // host objects start no scope so their destructors and calls into sandboxes remain independent, and a 1-pointer
    // guard keeps the non-governed fast path to a single null check with no vector construction or out-of-line call
    QoreObjectReleaseBudgetGuard release_budget;
    if (sandbox_provenance) {
        if (sandbox_provenance->manager || sandbox_provenance->provenance_manager) {
            release_budget.activate(sandbox_provenance->manager, sandbox_provenance->provenance_manager);
        }
    }

    // increment reference count temporarily for destructor, unless the dereference that decided to delete the object
    // has taken it while marking the object (takeLastDeleteReference(), takeCollectDeleteReference()); an explicit
    // deletion's caller holds a reference, so the count is not zero here: an increment from zero would take no weak
    // reference for the release that takes the count to zero again (see takeCollectDeleteReference())
    if (!ref_taken) {
        AutoLocker slr(rlck);
        assert(obj->references > 0);
        ++obj->references;
    }

    if (!construction_failed.load(std::memory_order_acquire)) {
        RuntimeConfig& rc = rc_get_current_ref();
        // counts the destructor for the slice of the stack that it can get at the stack limit (qore#6861)
        DestructorRunHelper drh;
        qore_class_private::get(*theclass)->execDestructor(obj, rc, xsink);
    }

    KeyList* pd;
    QoreInternalDataSet* tid;
    QoreHashNode* td;
    {
        QoreSafeVarRWWriteLocker al(rml);
        assert(status != OS_DELETED);
        // every object whose construction completed has its member hash until it is deleted; only a failed construction
        // can be deleted without one: a copy whose members could not be copied (the source was deleted, or memory
        // could not be allocated for them) can have none; execCopy() releases it with obliterate(), so that its
        // destructor did not run above, and cleanup() accepts a null member hash (qore#8772)
        assert(data || construction_failed.load(std::memory_order_acquire));
        status = OS_DELETED;

        // the private data is detached with the lock held: a thread that takes the lock once the object is marked
        // deleted finds none, so it cannot use it while it is freed outside the lock
        pd = privateData;
        privateData = nullptr;

        tid = internal_data;
        internal_data = nullptr;

        td = data;
        data = nullptr;

        if (!removeInvalidateRSetInternIfNotValid()) [[unlikely]] {
            // hand the held rsection over to cleanupInValidSet() (see its definition); nothing between here and its
            // rml.unlock() may throw or return (qore#9077, qore#9506)
            al.stay_locked();
            cleanupInValidSet(xsink, pd, td, tid);
            obj->deref(xsink);
            return;
        }
    }

    cleanup(xsink, pd, td, tid);

    obj->deref(xsink);
}

void qore_object_private::tellLatePrivateData(qore_classid_t key) {
    ExceptionSink xsink;
    privateData->releaseWithoutDestructor(obj, &xsink, &key);
}

// add virtual IDs for private data to class list
void qore_object_private::addVirtualPrivateData(qore_classid_t key, AbstractPrivateData* apd) {
    // first get parent class corresponding to "key"
    const QoreClass* qc = theclass->getClass(key);

    printd(5, "qore_object_private::addVirtualPrivateData() this: %p theclass: %p '%s' (id: %d) privateData: %p key: %d apd: %p qc: %p\n",
        this, theclass, theclass ? theclass->getName() : "n/a", theclass ? theclass->getID() : -1, privateData, key, apd, qc);
    if (!qc) {
        printd(0, "qore_object_private::addVirtualPrivateData() ERROR: getClass(%d) returned null for theclass '%s' (id: %d)\n",
            key, theclass->getName(), theclass->getID());
        // dump class hierarchy
        if (theclass->getClass(theclass->getID())) {
            printd(0, " + theclass itself found by its own ID %d\n", theclass->getID());
        }
        assert(false);
        return;
    }
    assert(qc);
    BCSMList* sml = qore_class_private::get(*qc)->getBCSMList();
    //printd(5, "qore_object_private::addVirtualPrivateData() this: %p qc: %p '%s' sml: %p\n", this, qc,
    //  qc->getName(), sml);
    if (!sml)
        return;

    BCSMList::View v = sml->view();
    for (BCSMList::const_iterator i = v.begin(), e = v.end(); i != e; ++i) {
        //printd(5, "qore_object_private::addVirtualPrivateData() this: %p i: %p '%s' key: %d virt: %s\n", this,
        //  i->first, i->first->getName(), i->first->getID(), i->second ? "true" : "false");
        if (i->second)
            privateData->insertVirtual(i->first->getID(), apd);
    }
}

// An object stored in a local variable is marked with a real reference while it is there; every method call does
// this for "self", so these run twice per call on the object being called, from every calling thread at once.
void qore_object_private::setRealReference() {
    printd(QORE_DEBUG_OBJ_REFS, "qore_object_private::setRealReference() this: %p '%s': references %d rrefs %d->%d\n",
        this, status == OS_OK ? getClassName() : "<deleted>", references.load(), rrefs.load(), rrefs.load() + 1);
    // no lock, as for realRef(): only the last real reference going away has to be ordered against rlck
    rrefs.fetch_add(1, std::memory_order_relaxed);
}

void qore_object_private::unsetRealReference() {
    printd(QORE_DEBUG_OBJ_REFS, "qore_object_private::unsetRealReference() this: %p '%s': references %d rrefs " \
        "%d->%d\n", this, status == OS_OK ? getClassName() : "<deleted>", references.load(), rrefs.load(), rrefs.load() - 1);
    // While other real references remain the count cannot reach zero, so it is decremented with no lock; the last
    // one goes through rlck, where derefRealIntern() waits for rset invalidations in progress (as in
    // RObject::tryFastDeref())
    int r = rrefs.load(std::memory_order_relaxed);
    while (r > 1) {
        if (rrefs.compare_exchange_weak(r, r - 1, std::memory_order_acq_rel, std::memory_order_relaxed)) {
            return;
        }
    }
    AutoLocker al(rlck);
    derefRealIntern();
}

#ifdef DEBUG
std::atomic<qore_dbg_deref_decide_hook_t> qore_dbg_deref_decide_hook{nullptr};
std::atomic<qore_dbg_deref_rsection_hook_t> qore_dbg_deref_rsection_hook{nullptr};
std::atomic<qore_dbg_deref_marked_hook_t> qore_dbg_deref_marked_hook{nullptr};
std::atomic<qore_dbg_deref_delete_hook_t> qore_dbg_deref_delete_hook{nullptr};
std::atomic<qore_dbg_deref_last_hook_t> qore_dbg_deref_last_hook{nullptr};
std::atomic<qore_dbg_deref_collect_hook_t> qore_dbg_deref_collect_hook{nullptr};
#endif

void qore_object_private::customDeref(ExceptionSink* xsink, bool real) {
    assert(qore_var_rwlock_priv::get(rml)->write_tid >= -1);

    printd(QORE_DEBUG_OBJ_REFS, "qore_object_private::customDeref() this: %p '%s': references %d->%d "
        "rrefs %d->%d\n", this, status == OS_OK ? getClassName() : "<deleted>", references.load(),
        references.load() - 1, rrefs.load(), rrefs.load() - (real ? 1 : 0));
    if (__builtin_expect(qore_trace_object_refs_enabled, 0)) {
        qore_trace_object_ref("deref", this, obj, status == OS_OK ? getClassName() : "<deleted>",
            references.load(), references.load() - 1, real);
    }

    // Fast path: a dereference with nothing to decide releases the reference with one atomic operation and no lock,
    // and does not touch the object again; see RObject::tryFastDeref().  This is the reference that every method
    // call on the object releases when its frame is torn down.
    int fast = tryFastDeref(real);
    if (__builtin_expect(fast > 0, 1)) {
        return;
    }

    customDerefSlow(xsink, real, fast);
}

//! Releases the private data that an object got after it was deleted (see qore_object_private::setPrivate())
struct LatePrivateData {
    ExceptionSink* xsink;
    KeyList* list = nullptr;

    DLLLOCAL ~LatePrivateData() {
        if (list) [[unlikely]] {
            // it was told when it was set that the object is deleted
            list->derefTold(xsink);
            delete list;
        }
    }
};

void qore_object_private::customDerefSlow(ExceptionSink* xsink, bool real, int fast) {
    if (qore_weak_lock_depth && qore_weak_defer_release(this, false, real, fast)) [[unlikely]] {
        return;
    }
    // Keep this object ALLOCATED for the duration of the call, and if an earlier dereference queued objects on the
    // DGC OOM retry list, drain it once this dereference finishes releasing all locks, helpers, and its weak
    // reference (qore#9057, qore#9629).
    //
    // A scan started here holds references on the graph it walks and releases them when it ends
    // (RSetHelper::releaseHeld(), called from ~RSetHelper inside this frame).  Releasing them runs
    // destructors, and that can cascade back into dereferencing this very object: its last
    // reference goes away, it is deleted, its last weak reference goes away, and its memory is
    // freed -- while this frame is still using its lock.  Without this guard that is a use-after-
    // free on rml; the wait in RObject::derefDone() used to hide it by deadlocking instead.
    //
    // A weak reference does not keep the object alive, only allocated (see design/dgc.md), so this
    // does not change when the object is deleted or when its destructor runs -- only that the
    // storage this frame is still touching cannot be handed back underneath it.
    RObjectDerefGuard deref_guard(this, xsink);

    // releases its list when this dereference has ended, while the object is still allocated and no lock is held
    LatePrivateData late_private{xsink};

    RSetDerefHelper cycle_cleanup(xsink);

    {
        // if the fast path released the last reference, the helper only registers this dereference in progress
        robject_dereference_helper qodh(this, real, !fast);
        int ref_copy = qodh.getRefs();

        // in case this is the last reference (even in recursive cases), ref_copy will remain equal to references throughout this code
        // in other cases, the references value could change in another thread

        bool rrf = false;
        // the count with which a collection was decided, and the releases of the locking path read with it
        // (RSet::canDelete(), takeCollectDeleteReference())
        int decided_refs = 0;
        unsigned decided_releases = 0;
        // set once this dereference has rescanned; see RSet::keepNeedsRescan()
        bool rescanned = false;
        if (ref_copy) {
            // Fast path: a dereference of an object that is in no recursive set has nothing to decide, and
            // deciding that takes no lock at all.
            //
            // The locking path below reaches its "nothing to do" return through rset == nullptr, rcount !=
            // ref_copy and no deferred scan.  rcount is zero whenever rset is null (see RObject::rset) and
            // ref_copy is non-zero here, so rcount != ref_copy holds by construction: the whole decision is
            // the null set plus the deferred-scan flag, which this dereference already captured under rlck in
            // RObject::deref().  Neither needs the rsection.
            //
            // That matters because the rsection is EXCLUSIVE: taking it to reach a return that does nothing
            // serialized every thread that called any method on a shared object, whatever the object holds
            // and whatever the method does, since the reference the call frame holds is released here.  See
            // design/dgc.md, "A dereference that has nothing to decide takes no lock".
            //
            // A release made here while another dereference scans the object decides nothing, as one made in
            // tryFastDeref() does: that dereference has taken the scan due, so this one finds no set and no scan
            // due.  The rsection does not order the two, and the release supersedes the count of the dereference
            // making the scan; RSet::canDelete() therefore decides with the count as it is after the scan when
            // releases have superseded a dereference's count, so the collection is not lost.  The reverse error
            // cannot happen -- a stale non-null read only costs one unnecessary upgrade, and the state is read
            // again under the rsection there.
            if (!rset.load(std::memory_order_acquire) && !qodh.hasDeferredScan()) {
                printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' no rset, no deferred scan; "
                    "nothing to do\n", this, status == OS_OK ? getClassName() : "<deleted>");
                return;
            }
#ifdef DEBUG
            // this dereference has a decision to make; tests note it here, before the rsection can block it
            if (dbg_deref_decides_t hook = dbg_deref_decides.load(std::memory_order_acquire)) {
                hook(this);
            }
#endif

#ifdef DEBUG
            // this dereference has taken its count and has a decision to make; tests hold it here, so that a release
            // made by another thread supersedes its count and that thread decides first
            if (qore_dbg_deref_decide_hook_t hook = qore_dbg_deref_decide_hook.load()) {
                hook(status == OS_OK ? getClassName() : "<deleted>");
            }
#endif

            // a dereference that abandons a collection because another value of the set has been referenced since
            // the decision decides again: see below (qore#7556)
        decide_again:
            while (true) {
                bool recalc = false;
                {
                    QoreSafeRSectionReadLocker sl(rml);

                    if (in_destructor || status != OS_OK || recursive_ref_found) {
                        return;
                    }

                    // rset can be changed unless the rsection is acquired; one held by a thread that does not exist in
                    // this child of fork() is never released, and the object's graph is not collectable in this
                    // process: nothing is decided (qore#8345)
                    if (!sl.acquireRSection()) {
                        printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' rsection held by a thread "
                            "that does not exist in this process; nothing decided\n", this, getClassName());
                        return;
                    }
#ifdef DEBUG
                    q_inc_deref_rsection_count();
                    // tests hold the dereference here, with the rsection held, so that a child process created with
                    // fork() meanwhile has an object whose rsection a thread that does not exist in it holds
                    if (qore_dbg_deref_rsection_hook_t hook = qore_dbg_deref_rsection_hook.load()) {
                        hook(getClassName());
                    }
#endif

                    int rc;
                    RSet* rs = rset.load(std::memory_order_relaxed);

                    printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' rset: %p (valid: %d) "
                        "rcount: %d refs: %d/%d rrefs: %d (deferred: %d do_scan: %d)\n", this, getClassName(), rs,
                        RSet::isValid(rs), rcount, ref_copy, references.load(), rrefs.load(), deferred_scan.load(),
                        qodh.doScan());

                    if (rs && rs->isStale() && qodh.deferredScan()) {
                        // this dereference released the last real reference of an object whose scan was deferred,
                        // and no scan has confirmed or replaced its set since (RSet::markStale()): the deferred
                        // scan is made before collection is decided.  A set that a scan started elsewhere has
                        // recorded since the deferral describes the graph after the change, and is used as is.
                        printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' deferred scan with a set; "
                            "rescanning\n", this, getClassName());
                        rc = -1;
                    } else if (!rs) {
                        // an object in no recursive set has no recursive references either; the fast path
                        // above relies on this to skip the comparison without reading rcount
                        assert(!rcount);
                        if (rcount == ref_copy) {
                            // this must be true if we really are dealing with an object with no more valid
                            // (non-recursive) references
                            assert(references.load() == ref_copy);
                            rc = 1;
                        } else {
                            if (qodh.deferredScan()) {
                                printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' deferred scan set; "
                                    "rescanning\n", this, getClassName());
                                rc = -1;
                            } else {
                                printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' no deferred scan\n",
                                    this, getClassName());
                                return;
                            }
                        }
                    } else {
                        rc = rs->canDelete(ref_copy, rcount, rescanned, *this, cycle_cleanup, &decided_refs,
                            &decided_releases);
                    }

                    if (!rc) {
                        return;
                    }

                    if (rc == -1) {
                        printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' invalid rset, "
                            "recalculating\n", this, getClassName());
                        recalc = true;
                    } else {
                        // the collection is decided while the object is in a committed set: its releases are made
                        // in the locking path from now on, until it is marked or the deletion is abandoned, so that
                        // a reference taken since the decision can be told from one released since (qore#7509)
                        AutoLocker al(rlck);
                        collect_pending.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                if (recalc) {
                    if (qodh.doScan()) {
#ifdef DEBUG
                        // this dereference has taken its count and is about to scan; tests release another
                        // reference here, as another thread can while the scan runs
                        if (dbg_before_deref_scan_t hook = dbg_before_deref_scan.load(std::memory_order_acquire)) {
                            hook(this);
                        }
#endif
                        // recalculate rset immediately
                        {
                            RSetHelper rsh(*this, xsink);
                            // a scan that collided with a lock held by a thread that does not exist in this child of
                            // fork() committed nothing, and the graph is not collectable in this process: deciding
                            // again would scan again (qore#8345)
                            if (rsh.failed()) {
                                return;
                            }
                            // the scan was deferred: the object has a real reference again, taken since this
                            // dereference took its count (a thread that got the object from a Queue into a local
                            // variable, for example).  The release of the last real reference makes the deferred scan
                            // and decides then; deciding again here would find the set as invalid as before and defer
                            // the scan again, for as long as the real reference is held
                            if (rsh.deferred()) {
                                return;
                            }
                            // a scan another thread made instead can predate an edge the set is marked for
                            if (!rsh.skipped()) {
                                rescanned = true;
                            }
                        }
                        continue;
                    } else {
                        return;
                    }
                }

                printd(QRO_LVL, "qore_object_private::customDeref() this: %p rcount/refs: %d/%d collecting object "
                    "(%s) with only recursive references\n", this, rcount, ref_copy, getClassName());

                qodh.willDelete();
                rrf = true;
                break;
            }
        }

#ifdef DEBUG
        // a dereference that decided to collect the object takes its lock only now, so another thread can start
        // deleting the object in between; tests hold this thread here to make that deterministic
        if (rrf) {
            if (qore_dbg_deref_collect_hook_t hook = qore_dbg_deref_collect_hook.load()) {
                hook(getClassName());
            }
        } else if (!qodh.getRefs()) {
            // a dereference that released the last reference takes the lock only now as well, so another one can
            // mark the object as being destroyed in between
            if (qore_dbg_deref_last_hook_t hook = qore_dbg_deref_last_hook.load()) {
                hook(getClassName());
            }
        }
#endif

        QoreSafeVarRWWriteLocker sl(rml);

        // restored if the deletion is abandoned
        bool prev_recursive_ref_found = recursive_ref_found;
        if (rrf)
            recursive_ref_found = true;

        // if the destructor has already been run, then just run tDeref() which should delete the QoreObject
        if (in_destructor || status != OS_OK) {
            if (rrf) {
                AutoLocker al(rlck);
                collect_pending.fetch_sub(1, std::memory_order_relaxed);
            }
            // the private data that the object got after it was deleted (see setPrivate()); a dereference that decided
            // a collection (rrf) can find the object deleted while references remain: the last of them releases it
            if (!ref_copy && status == OS_DELETED && privateData) [[unlikely]] {
                late_private.list = privateData;
                privateData = nullptr;
            }
            sl.unlock();
            //printd(5, "qore_object_private::customDeref() this: %p obj: %p %s deleting\n", this, obj,
            //    getClassName());
            qodh.finalDeref(this);
            return;
        }

        // the deletion's reference is taken in the critical section that marks the object, under its lock, so that no
        // other dereference finds it being destroyed before: references that remained when this dereference decided
        // to collect the object can be released from now on; a reference that another thread has taken since the
        // decision (through a weak reference: a call, or a value read from one) keeps the object: the deletion is
        // abandoned, and that thread's last release decides again, so that a call that holds a reference never runs
        // while the object is destroyed (qore#7509)
        // So does a reference taken since the decision to another object or closure-bound variable of the set, or to
        // a list, hash, closure or reference of it (read through a weak reference), which the counts recorded at the
        // decision show (RSetDerefHelper::referencedSinceDecision(), qore#7556); this dereference then decides again.
        // Lock order: the object's rml, then the rlck of each member in turn, then the object's rlck
        //
        // The object is marked before the reference is taken, and the marking is undone if the deletion is abandoned:
        // the compare-and-swap that takes the reference releases the marking, and the increment of a thread that takes
        // a reference after it acquires it (customRefIntern()), so that thread sees the object being destroyed when it
        // reads the status, and a method call that it makes is refused (startCall(), checkFastCallEntry(), qore#7509);
        // with the marking after the reference, it could read the status in between and enter the object while it is
        // destroyed.  The marking is made and undone with the object's lock held exclusively, so the code that reads
        // the status with the lock (or the rsection) held never sees one undone.  Code that reads it without the lock
        // and acts on a marking reads it again with the lock (startCallSlow(), refClosureSelfForBackground(),
        // QoreObject::isCurrent()); the collection's checks of the other objects of a set read it without, which
        // defers their decision, as an object being destroyed does, and the reference that made this deletion abandon
        // decides again when it is released
        bool others_referenced = rrf && cycle_cleanup.referencedSinceDecision();
        in_destructor = true;
        // mark status as in destructor
        status = getDestroyingStatus();
        bool abandoned = rrf ? !takeCollectDeleteReference(decided_refs, decided_releases, others_referenced)
            : !takeLastDeleteReference();
        if (abandoned) [[unlikely]] {
            status = OS_OK;
            in_destructor = false;
            recursive_ref_found = prev_recursive_ref_found;
            sl.unlock();
            qodh.abandonDelete();
            if (rrf) {
                // the record's weak references are released with no lock held
                cycle_cleanup.releaseDecision();
                if (others_referenced) {
                    printd(QRO_LVL, "qore_object_private::customDeref() this: %p '%s' another value of the set "
                        "referenced since the collection was decided; deciding again\n", this, getClassName());
                    // this dereference decides again with the counts as they are now, so that the decision does not
                    // depend on what the release of the reference taken since decided (a release of a member made
                    // since finds its set invalidated and rescans; a node's release decides nothing unless the node
                    // is watched).  A reference still held makes the decision fail.  When the set has nodes, the
                    // other members are still retained by this dereference (cycle_cleanup), so the decision fails
                    // at them; their releases at the end of this dereference (~RSetDerefHelper()) decide then, and
                    // the one that finds a node held from outside the set watches it (RSet::canDelete()), so that the
                    // node's release decides once it is released

                    rrf = false;
                    goto decide_again;
                }
            }
            if (!qodh.getRefs()) {
                // the thread that took the count from zero took the weak reference that the dereference to zero that
                // deletes the object releases (customRefIntern()); this dereference to zero does not delete it
#ifdef DEBUG
                dbgReleaseZeroCountWeakRef();
#endif
                tDeref();
            }
            return;
        }

        // released here and not at the end of the block, so that the hook below runs between the marking and the
        // end of this dereference (RObject::derefDone() in the helper's destructor)
        sl.unlock();
        //printd(5, "Object lock %p unlocked (safe)\n", &rml);
#ifdef DEBUG
        // this dereference has marked the object as being destroyed and completes before deleting it; tests hold it
        // here, so that another dereference finds the object being destroyed while this one is still in progress
        if (qore_dbg_deref_marked_hook_t hook = qore_dbg_deref_marked_hook.load()) {
            hook(getClassName());
        }
#endif
    }

#ifdef DEBUG
    // this dereference has completed and the deletion has not started; tests hold it here, so that another thread
    // releases a reference to the object meanwhile
    if (qore_dbg_deref_delete_hook_t hook = qore_dbg_deref_delete_hook.load()) {
        hook(getClassName());
    }
#endif

    deleteOrDefer(xsink, cycle_cleanup);
}

//! the last object for which the thread raised an error because it was destroyed after its last reference was
//! released; compared only, see qore_object_ops::execMemberNotificationImpl()
static thread_local constinit const QoreObject* released_object_refused = nullptr;

void qore_note_deleted_object_error(const QoreObject* obj) {
    // an explicit deletion does not set in_destructor
    if (qore_object_private::get(*obj)->in_destructor.load(std::memory_order_relaxed)) {
        released_object_refused = obj;
    }
}

void qore_object_private::raiseDeletedCall(const qore_class_private* cls, const char* mname, ExceptionSink* xsink)
        const {
    // code that is not a method entered with the object (a background expression or a closure created in a method)
    // raises the error that it raised before issue #5824, which names no class
    if (mname && (!strcmp(mname, "background operator") || !strcmp(mname, "<anonymous closure>"))) {
        qore_raise_deleted_object_for(xsink, obj,
            "cannot call method '%s()' on an object that has already been deleted", mname);
        return;
    }
    // the class of the method, as the error of CodeEvaluationHelper names it, so that every execution mode raises the
    // same error for a method call whose arguments deleted the object (issue #5824)
    qore_raise_deleted_object_for(xsink, obj, "cannot call %s::%s() on an object that has already been deleted",
        cls ? cls->name.c_str() : theclass->getName(), mname);
}

bool qore_object_private::tryStartCall(ExceptionSink* xsink) {
    if (status == OS_DELETED) {
        return false;
    }
    customRefIntern(true);
    // an explicit deletion that has completed since the test sets the status under the object's lock; the reference
    // taken before then keeps the object allocated, and the call runs without it, as for an object deleted before
    if (status.load(std::memory_order_acquire) == OS_DELETED) [[unlikely]] {
        customDeref(xsink, true);
        return false;
    }
    return true;
}

int qore_object_private::startCall(const qore_class_private* cls, const char* mname, ExceptionSink* xsink) {
    // no lock: every method call on the object comes through here, and taking a reference needs none (see
    // customRefIntern()).  The reference is taken before the status is read: a thread that decides to delete the
    // object marks it before it takes the deletion's reference, and abandons the deletion if a reference was taken
    // before that (customDeref()); otherwise the increment, which acquires, reads the count that the deciding thread
    // wrote after its marking, so the status read here is the marking or a later one (qore#7509).  One status read,
    // as before, for an object that is not being destroyed
    customRefIntern(true);
    int st = status.load(std::memory_order_relaxed);
    if (st != OS_OK) [[unlikely]] {
        return startCallSlow(st, cls, mname, xsink);
    }
    return 0;
}

int qore_object_private::startCallSlow(int st, const qore_class_private* cls, const char* mname,
        ExceptionSink* xsink) {
    if (st != OS_DELETED) {
        // the destructor's own calls on the object are made
        if (st == getDestroyingStatus()) {
            return 0;
        }
        // code that is not a method entered with the object (a background expression or a closure created in a
        // method) checks the object where it uses it, as before (qore#7546)
        if (mname && (!strcmp(mname, "background operator") || !strcmp(mname, "<anonymous closure>"))) {
            return 0;
        }
        if (!refusesCallLocked()) {
            return 0;
        }
    }
    // the object has been deleted, or another thread destroys it after its last reference was released
    customDeref(xsink, true);
    raiseDeletedCall(cls, mname, xsink);
    return -1;
}

bool qore_object_private::refusesCallLocked() const {
    // read again with the object's lock held: a deletion that marks the object and abandons, because of a reference
    // taken before its compare-and-swap (this call's, for one), undoes its marking with the lock held exclusively
    // (customDeref()), so a marking read here is that of a deletion that goes on.  Not taken if this thread holds it
    // for writing
    QoreSafeVarRWReadLocker sl(rml, qore_var_rwlock_priv::get(rml)->write_tid != q_gettid());
    int st = status.load(std::memory_order_relaxed);
    if (st == OS_OK) {
        return false;
    }
    // an explicit deletion (QoreObject::doDelete(), externalDelete()) marks the object with the deleting thread's
    // status but does not set in_destructor: no last reference was released, and every holder of a strong reference
    // can still call the object while its destructor runs, as before
    return st == OS_DELETED || (in_destructor.load(std::memory_order_relaxed) && st != getDestroyingStatus());
}

bool qore_object_refuses_call(const QoreObject& obj) {
    return qore_object_private::get(const_cast<QoreObject&>(obj))->refusesCall();
}

int qore_object_private::checkFastCallEntrySlow(int st) {
    if (st == OS_DELETED) {
        return -1;
    }
    // the calls of the thread that destroys the object are made on the fast paths, other threads' take the path of
    // startCall(), which refuses them while the destructor runs after the last reference was released (qore#7509)
    return st == getDestroyingStatus() ? 0 : 1;
}

int qore_object_private::checkClosureSelfValid(ExceptionSink* xsink) {
    AutoLocker al(rlck);
    if (status == OS_DELETED) {
        qore_raise_deleted_object_for(xsink, obj, "closure invocation failed because captured 'self' "
            "(class '%s') has already been destroyed", getClassName());
        return -1;
    }

    return 0;
}

int qore_object_private::refClosureSelfForBackground(ExceptionSink* xsink) {
    // the object's lock is taken first (as a deletion takes it before rlck): a deletion that marks the object and
    // abandons undoes its marking with it held exclusively (customDeref(), qore#7509), so a marking read here is that
    // of a deletion that goes on
    QoreSafeVarRWReadLocker sl(rml, qore_var_rwlock_priv::get(rml)->write_tid != q_gettid());
    AutoLocker al(rlck);
    if (status != OS_OK || in_destructor) {
        xsink->raiseException("BACKGROUND-CLOSURE-INVALID-CAPTURE", "background closure captured 'self' "
            "of class '%s' which has already been destroyed or is being destroyed", getClassName());
        return -1;
    }

    customRefIntern(true);
    return 0;
}

void qore_object_private::endCall(ExceptionSink* xsink) {
    //printd(5, "qore_object_private::endCall() this: %p obj: %p '%s' calling customDeref()\n", this, obj,
    //    theclass->getName());
    customDeref(xsink, true);
}

void QoreObject::externalDelete(qore_classid_t key, ExceptionSink* xsink) {
    {
        QoreAutoVarRWWriteLocker al(priv->rml);

        // a deleted object's private data can be being released now, outside the lock: it is left alone
        if (priv->status == OS_DELETED || !priv->privateData) {
            return;
        }

        // remove the private data that the caller has already deleted, also when a deletion of the object is
        // running, which must not release it again (qore#7071)
        AbstractPrivateData* pd = priv->privateData->getAndClearPtr(key);

        // an object whose deletion has started (in its destructor after its last dereference, or with the deleting
        // thread's TID while an explicit deletion runs its destructor and releases its data) is left to that
        // deletion, which must not run twice (qore#7071)
        if (priv->in_destructor || priv->status != OS_OK) {
            return;
        }
        assert(pd);
        (void)pd;

        // mark status as in destructor
        priv->status = qore_object_private::getDestroyingStatus();
    }

    // run the destructor
    priv->doDeleteIntern(xsink);
}

// issue #2791: make sure that the internal data hash has type hash<auto> so that types can be stripped if necessary
QoreObject::QoreObject(const QoreClass* oc, QoreProgram* p) : AbstractQoreNode(NT_OBJECT, false, false, false, true),
        priv(new qore_object_private(this, oc, p, new QoreHashNode(autoTypeInfo))) {
#ifdef QORE_HAVE_ALLOC_TRACKING
    if (qore_alloc_tracking_active()) {
        qore_alloc_tracking_object_created(oc->getName());
    }
#endif
}

// issue #2791: make sure that the internal data hash has type hash<auto> so that types can be stripped if necessary
QoreObject::QoreObject(const QoreClass* oc, QoreProgram* p, AbstractPrivateData* data)
        : AbstractQoreNode(NT_OBJECT, false, false, false, true),
        priv(new qore_object_private(this, oc, p, new QoreHashNode(autoTypeInfo))) {
    assert(data);
    // no other code has the object yet
    priv->setPrivateUnlocked(oc->getID(), data);
#ifdef QORE_HAVE_ALLOC_TRACKING
    if (qore_alloc_tracking_active()) {
        qore_alloc_tracking_object_created(oc->getName());
    }
#endif
}

QoreObject::QoreObject(const QoreClass* oc, QoreProgram* p, QoreHashNode* h)
        : AbstractQoreNode(NT_OBJECT, false, false, false, true), priv(new qore_object_private(this, oc, p, h)) {
#ifdef QORE_HAVE_ALLOC_TRACKING
    if (qore_alloc_tracking_active()) {
        qore_alloc_tracking_object_created(oc->getName());
    }
#endif
}

QoreObject::~QoreObject() {
    //QORE_TRACE("QoreObject::~QoreObject()");
    //printd(5, "QoreObject::~QoreObject() this: %p, pgm: %p, class: %s\n", this, priv->pgm, priv->theclass->getName());
#ifdef QORE_HAVE_ALLOC_TRACKING
    if (qore_alloc_tracking_active()) {
        qore_alloc_tracking_object_destroyed(priv->theclass->getName());
    }
#endif
#ifdef DEBUG
    qore_debug_check_freed_node_not_opaque_target(this);
#endif
    delete priv;
}

const QoreClass* QoreObject::getClass() const {
    return priv->theclass;
}

const QoreTypeInfo* QoreObject::getInstantiatedTypeInfo() const {
    return priv->instantiated_type;
}

void QoreObject::setInstantiatedTypeInfo(const QoreTypeInfo* typeInfo) {
    priv->instantiated_type = typeInfo;
}

const char *QoreObject::getClassName() const {
    return priv->theclass->getName();
}

const QoreClass* QoreObject::getSurfaceClass() const {
    const qore_class_private* cls = qore_class_private::get(*priv->theclass);
    return cls->injectedClass ? cls->injectedClass->cls : cls->cls;
}

const char *QoreObject::getSurfaceClassName() const {
    return getSurfaceClass()->getName();
}

int qore_object_ops::getStatusImpl(QoreObject* b) {
    return b->priv->status;
}

bool QoreObject::isValid() const {
    return priv->status != OS_DELETED;
}

bool QoreObject::isCurrent() const {
    int st = priv->status.load(std::memory_order_acquire);
    if (st == OS_OK || st == OS_DELETED) {
        return st == OS_OK;
    }
    // a deletion that marks the object and abandons undoes its marking with the object's lock held exclusively
    // (qore_object_private::customDeref(), qore#7509): the status is read again with the lock, unless this thread holds
    // it for writing.
    // Lock order: AsyncIoControllerPriv::registerQoreOp() calls this with its stripe's lock held, so that lock comes
    // before the object's lock (rml): code that holds rml must never take a stripe's lock of the async I/O
    // controller (registerQoreOp()/unregisterQoreOp()), or the two can deadlock
    QoreSafeVarRWReadLocker sl(priv->rml, qore_var_rwlock_priv::get(priv->rml)->write_tid != q_gettid());
    return priv->status.load(std::memory_order_relaxed) == OS_OK;
}

QoreProgram* QoreObject::getProgram() const {
    return priv->pgm;
}

bool QoreObject::isSystemObject() const {
    return priv->system_object;
}

void QoreObject::tRef() const {
    priv->tRef();
}

void QoreObject::tDeref() {
    priv->tDeref();
}

QoreValue qore_object_ops::evalBuiltinMethodWithPrivateDataImpl(QoreObject* b, const QoreMethod& method, const BuiltinNormalMethodVariantBase* meth, const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) {
    return b->priv->evalBuiltinMethodWithPrivateData(method, meth, args, rc, xsink);
}

void qore_object_ops::evalCopyMethodWithPrivateDataImpl(QoreObject* b, const QoreClass &thisclass, const BuiltinCopyVariantBase* meth, QoreObject* self, RuntimeConfig& rc, ExceptionSink* xsink) {
    // get referenced object
    AbstractPrivateData* pd = b->getReferencedPrivateData(thisclass.getID(), xsink);

    if (pd) {
        meth->evalImpl(thisclass, self, b, pd, rc, xsink);
        pd->deref(xsink);
        return;
    }
    assert(*xsink);
}

bool QoreObject::validInstanceOf(qore_classid_t cid) const {
    if (priv->status == OS_DELETED) {
        return false;
    }

    return priv->theclass->getClass(cid);
}

bool QoreObject::validInstanceOf(const QoreClass& qc) const {
    if (priv->status == OS_DELETED) {
        return false;
    }

    bool p = false;
    return priv->theclass->getClass(qc, p);
}

bool QoreObject::validInstanceOfStrict(const QoreClass& qc) const {
    if (priv->status == OS_DELETED) {
        return false;
    }

    ClassAccess access;
    return priv->theclass->inHierarchyStrict(qc, access);
}

QoreValue QoreObject::evalMethod(const QoreString* name, const QoreListNode* args, ExceptionSink* xsink) {
    TempEncodingHelper tmp(name, QCS_DEFAULT, xsink);
    if (!tmp) {
        return QoreValue();
    }

    return evalMethod(tmp->c_str(), args, xsink);
}

QoreValue QoreObject::evalMethod(const char* name, const QoreListNode* args, ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_class_private::get(*priv->theclass)->evalMethod(this, name, args, runtime_get_class(), rc, xsink);
}

QoreValue QoreObject::evalMethod(const char* name, const QoreClass* class_ctx, const QoreListNode* args,
        ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_class_private::get(*priv->theclass)->evalMethod(this, name, args, qore_class_private::get(*class_ctx),
        rc, xsink);
}

QoreValue QoreObject::evalMethod(const QoreMethod& method, const QoreListNode* args, ExceptionSink* xsink) {
    // a method of a class whose owning Program has been deleted is refused, as a direct call is (qore#8086)
    if (qore_check_method_deleted_owner(method, xsink)
            || qore_class_private::checkExplicitMethodCall(method, nullptr, xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::eval(method, xsink, rc, this, args);
}

QoreValue QoreObject::evalMethod(const QoreMethod& method, const QoreClass* class_ctx, const QoreListNode* args,
        ExceptionSink* xsink) {
    // a method of a class whose owning Program has been deleted is refused, as a direct call is (qore#8086)
    if (qore_check_method_deleted_owner(method, xsink)
            || qore_class_private::checkExplicitMethodCall(method, nullptr, xsink)) {
        return QoreValue();
    }
    ObjectSubstitutionHelper osh(nullptr, qore_class_private::get(*class_ctx));
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::eval(method, xsink, rc, this, args);
}

//! checks a method call with a variant given by the caller before it is made
/** A variant fixed by the caller is decided as one selected for the arguments (qore#8086); without one (nullptr), the
    call selects the variant for the arguments, which checks the variant that it selects, and only the class of a
    deleted owner Program is checked here, as for a call without a variant (qore#8227)
*/
static int qore_check_caller_method_variant(const QoreMethod& method, const QoreExternalMethodVariant* variant,
        ExceptionSink* xsink) {
    if (qore_class_private::checkExplicitMethodCall(method, variant, xsink)) {
        return -1;
    }
    if (!variant) {
        return qore_check_method_deleted_owner(method, xsink);
    }
    return qore_check_external_fixed_method_variant(reinterpret_cast<const QoreFunction*>(method.getFunction()),
        *method.getClass(), reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), xsink);
}

QoreValue QoreObject::evalMethodVariant(const QoreMethod& method, const QoreExternalMethodVariant* variant,
        const QoreListNode* args, ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    if (qore_check_caller_method_variant(method, variant, xsink)) {
        return QoreValue();
    }
    // a variant chosen by the caller is not called with some of its parameters if it takes all or none (qore#7990)
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            method.getClassName(), method.getName(), xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::evalNormalVariant(method, xsink, rc, this, variant, args);
}

QoreValue QoreObject::evalMethodVariant(const QoreMethod& method, const QoreClass* class_ctx,
        const QoreExternalMethodVariant* variant, const QoreListNode* args, ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    if (qore_check_caller_method_variant(method, variant, xsink)) {
        return QoreValue();
    }
    ObjectSubstitutionHelper osh(nullptr, qore_class_private::get(*class_ctx));
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            method.getClassName(), method.getName(), xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::evalNormalVariant(method, xsink, rc, this, variant, args);
}

QoreValue QoreObject::evalStaticMethod(const QoreMethod& method, const QoreListNode* args, ExceptionSink* xsink) {
    // a method of a class whose owning Program has been deleted is refused, as a direct call is (qore#8086)
    if (qore_check_method_deleted_owner(method, xsink)
            || qore_class_private::checkExplicitMethodCall(method, nullptr, xsink)) {
        return QoreValue();
    }
    if (method.getMethodType() != MT_Static) {
        xsink->raiseException("METHOD-ERROR", "method '%s::%s()' is not a static method",
            method.getClassName(), method.getName());
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::eval(method, xsink, rc, nullptr, args);
}

QoreValue QoreObject::evalStaticMethod(const QoreMethod& method, const QoreClass* class_ctx, const QoreListNode* args,
        ExceptionSink* xsink) {
    // a method of a class whose owning Program has been deleted is refused, as a direct call is (qore#8086)
    if (qore_check_method_deleted_owner(method, xsink)
            || qore_class_private::checkExplicitMethodCall(method, nullptr, xsink)) {
        return QoreValue();
    }
    if (method.getMethodType() != MT_Static) {
        xsink->raiseException("METHOD-ERROR", "method '%s::%s()' is not a static method",
            method.getClassName(), method.getName());
        return QoreValue();
    }
    ObjectSubstitutionHelper osh(nullptr, qore_class_private::get(*class_ctx));
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::eval(method, xsink, rc, nullptr, args);
}

QoreValue QoreObject::evalStaticMethodVariant(const QoreMethod& method, const QoreExternalMethodVariant* variant,
        const QoreListNode* args, ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    if (qore_check_caller_method_variant(method, variant, xsink)) {
        return QoreValue();
    }
    if (method.getMethodType() != MT_Static) {
        xsink->raiseException("METHOD-ERROR", "method '%s::%s()' is not a static method",
            method.getClassName(), method.getName());
        return QoreValue();
    }
    // a variant chosen by the caller is not called with some of its parameters if it takes all or none (qore#7990)
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            method.getClassName(), method.getName(), xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::evalNormalVariant(method, xsink, rc, nullptr, variant, args);
}

QoreValue QoreObject::evalStaticMethodVariant(const QoreMethod& method, const QoreClass* class_ctx,
        const QoreExternalMethodVariant* variant, const QoreListNode* args, ExceptionSink* xsink) {
    QORE_DBG_RUNTIME_CHOSEN_VARIANT();
    if (qore_check_caller_method_variant(method, variant, xsink)) {
        return QoreValue();
    }
    if (method.getMethodType() != MT_Static) {
        xsink->raiseException("METHOD-ERROR", "method '%s::%s()' is not a static method",
            method.getClassName(), method.getName());
        return QoreValue();
    }
    ObjectSubstitutionHelper osh(nullptr, qore_class_private::get(*class_ctx));
    if (qore_check_chosen_variant_args(reinterpret_cast<const AbstractQoreFunctionVariant*>(variant), args,
            method.getClassName(), method.getName(), xsink)) {
        return QoreValue();
    }
    RuntimeConfig& rc = rc_get_current_ref();
    return qore_method_private::evalNormalVariant(method, xsink, rc, nullptr, variant, args);
}

const QoreClass* QoreObject::getClass(qore_classid_t cid) const {
   if (cid == priv->theclass->getID())
      return priv->theclass;
   return priv->theclass->getClass(cid);
}

const QoreClass* QoreObject::getClass(qore_classid_t cid, bool& cpriv) const {
   return priv->theclass->getClass(cid, cpriv);
}

ClassAccess QoreObject::getClassAccess(const QoreClass& cls) const {
    ClassAccess rv;
    if (priv->theclass->inHierarchy(cls, rv)) {
        return rv;
    }
    return ClassAccess::Inaccessible;
}

QoreValue QoreObject::evalMember(const QoreString* member, ExceptionSink* xsink) {
    // make sure to convert string encoding if necessary to default character set
    QoreHashKeyHelper tstr(*member, xsink);
    if (!tstr)
        return QoreValue();

    return priv->evalMember(tstr.c_str(), tstr.size(), xsink);
}

QoreValue QoreObject::evalMember(const char* mem, ExceptionSink* xsink) {
    return priv->evalMember(mem, strlen(mem), xsink);
}

QoreValue qore_object_private::evalMember(QoreObject* obj, const std::string& mem, ExceptionSink* xsink) {
    return obj->priv->evalMember(mem.c_str(), mem.size(), xsink);
}

bool qore_object_private::memberReadRunsNoCode(const char* mem) const {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    size_t len = strlen(mem);
    if (cls->findAccessorMember(mem, len)) {
        return false;
    }
    if (!cls->memberGate) {
        return true;
    }
    // the class context and the access check of evalMember()
    const qore_class_private* class_ctx = runtime_get_class();
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        class_ctx = qore_class_private::runtimeGetMemberStorageContext(*theclass, mem, class_ctx);
    }
    const qore_class_private* member_class_ctx = nullptr;
    if (checkMemberAccess(mem, len, class_ctx, member_class_ctx)) {
        return false;
    }
    // memberGate() is run for a member that the object does not hold
    QoreAutoVarRWReadLocker al(rml);
    if (status == OS_DELETED) {
        return true;
    }
    const QoreHashNode* odata = member_class_ctx ? getInternalData(member_class_ctx) : data;
    return odata && qore_hash_private::get(*odata)->existsKey(mem);
}

bool qore_object_private::tryReadUniqueWeakMember(const std::string& name, QoreValue& result) {
    const qore_class_private* cls = qore_class_private::get(*theclass);
    // A gate, accessor or notification can run user code as part of ordinary lvalue navigation.  The atomic flag of
    // the accessors is loaded first, while the arguments are still in the registers that the checks do not need
    // (qore#7701: loaded third, it cost each call 13 instructions of register moves and spills more)
    if (cls->mayHaveMemberAccessors() || cls->member_write_gate || cls->memberGate || cls->memberNotification) {
        return false;
    }
    const qore_class_private* reader_ctx = runtime_get_class();
    const qore_class_private* ctx = reader_ctx;
    if (ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, ctx)) {
        ctx = qore_class_private::runtimeGetMemberStorageContext(*theclass, name.c_str(), ctx);
    }
    const qore_class_private* storage_ctx = nullptr;
    if (checkMemberAccess(name.c_str(), ctx, storage_ctx)) {
        return false;
    }
    // the sandboxed read rule (qore#7033): a reader that it refuses takes the ordinary path, which applies it
    if (sandboxedReaderDenied(reader_ctx)) {
        return false;
    }
    // Checking the reference count and taking the result reference must be exclusive: two readers could both
    // see a single owner before either takes its reference. Let normal lvalue navigation wait and recheck on contention.
    QoreOptionalVarRWWriteLocker al(rml);
    if (!al || status != OS_OK) {
        return false;
    }
    const QoreHashNode* storage = storage_ctx ? getInternalData(storage_ctx) : data;
    return storage && qore_try_ref_unique_container(storage->getKeyValue(name.c_str()), result);
}

QoreValue qore_object_private::evalMember(const char* mem, size_t len, ExceptionSink* xsink) {
    assert(strlen(mem) == len);
    // a member of a deleted object: a read through self in a method of the deleted object (the object of the running
    // code) raises OBJECT-ALREADY-DELETED, as a read of the member by its name does
    // (getReferencedMemberNoMethodResolvedNoAccessor()); any other read gives no value, as a deleted object is no
    // value, also in a closure of the deleted object, where self is no value (qore#5931); no member gate or accessor
    // of the deleted object runs (qore#1223)
    if (status.load(std::memory_order_acquire) == OS_DELETED) [[unlikely]] {
        if (runtime_get_stack_object() == obj && !qore_closure_self_context(obj)) {
            qore_make_access_deleted_object_exception(xsink, obj, mem, theclass->getName());
        }
        return QoreValue();
    }
    // get the current class context
    const qore_class_private* reader_ctx = runtime_get_class();
    const qore_class_private* class_ctx = reader_ctx;
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*theclass, class_ctx)) {
        // a class on the private:internal path to the member uses it (issue #6800)
        class_ctx = qore_class_private::runtimeGetMemberStorageContext(*theclass, mem, class_ctx);
    }
    const qore_class_private* member_class_ctx = nullptr;
    int rc = checkMemberAccess(mem, len, class_ctx, member_class_ctx);
    const qore_class_private* cls = qore_class_private::get(*theclass);
    if (rc) {
        // run memberGate if it exists
        if (cls->memberGate) {
            return cls->evalMemberGate(obj, mem, xsink);
        }

        if (rc == QOA_PRIV_ERROR) {
            doPrivateException(mem, xsink);
        } else {
            doPublicException(mem, xsink);
        }
        return QoreValue();
    }
    // the sandboxed read rule (qore#7033)
    if (checkSandboxedMemberRead(mem, class_ctx, reader_ctx, xsink)) {
        return QoreValue();
    }

    // a declared member held in external storage is read with its getter
    if (const QoreMemberInfo* ami = cls->findAccessorMember(mem, len)) {
        return cls->evalMemberAccessorGet(obj, mem, *ami, xsink);
    }

    QoreValue rv{};
    bool exists;
    {
        QoreAutoVarRWReadLocker al(rml);

        if (status == OS_DELETED) {
            return QoreValue();
        }

        const QoreHashNode* odata = member_class_ctx ? getInternalData(member_class_ctx) : data;
        if (!odata) {
            exists = false;
        } else {
            rv = qore_hash_private::get(*odata)->getReferencedKeyValueIntern(mem, len, exists);
        }
    }

    // execute memberGate method for objects where no member exists
    if (!exists && cls->memberGate) {
        assert(rv.isNothing());
        return cls->evalMemberGate(obj, mem, xsink);
    }

    return rv;
}

// 0 = equal, 1 = not equal
bool QoreObject::compareSoft(const QoreObject* obj, ExceptionSink* xsink) const {
    // currently objects are only equal if they are the same object
    return !(this == obj);
}

// 0 = equal, 1 = not equal
bool QoreObject::compareHard(const QoreObject* obj, ExceptionSink* xsink) const {
    // currently objects are only equal if they are the same object
    return !(this == obj);
}

void QoreObject::doDelete(ExceptionSink* xsink) {
    {
        QoreAutoVarRWWriteLocker al(priv->rml);

        if (priv->status == OS_DELETED)
            return;

        if (priv->in_destructor || priv->status != OS_OK) {
            xsink->raiseException("DOUBLE-DELETE-EXCEPTION", "destructor called from within destructor for class %s",
                getClassName());
            return;
        }

        // mark status as in destructor
        priv->status = qore_object_private::getDestroyingStatus();
    }
    priv->doDeleteIntern(xsink);
}

void qore_object_private::customRefIntern(bool real) {
    printd(QORE_DEBUG_OBJ_REFS, "qore_object_private::customRefIntern() this: %p obj: %p '%s' references %d->%d " \
        "rrefs: %d->%d\n", this, obj, getClassName(), references.load(), references.load() + 1, rrefs.load(),
        rrefs.load() + (real ? 1 : 0));
    if (qore_trace_object_refs_enabled) {
        qore_trace_object_ref("ref", this, obj, getClassName(), references.load(), references.load() + 1, real);
    }
    // No lock: the count is atomic, and a reference taken when there were none (a destructor making its object
    // reachable again, or a thread reading a weak reference to it while the thread that released the last reference
    // decides to delete it, qore#7509) takes the weak reference that the dereference to zero that deletes the object
    // releases; a dereference that abandons the deletion because of this reference can release it first
    // (takeLastDeleteReference(), takeCollectDeleteReference()), which is safe, as the weak reference through which
    // this thread reached the object keeps it allocated.  The increment acquires (an atomic increment of the same
    // cost as a relaxed one on the platforms supported): a thread that decides to delete the object marks it before it
    // takes the deletion's reference with a releasing compare-and-swap (customDeref()), so a reference taken after
    // that, through a weak reference, sees the marking, and a method call made with it is refused instead of entering
    // an object whose destructor runs (startCall(), checkFastCallEntry(), qore#7509)
    if (!references.fetch_add(1, std::memory_order_acquire)) {
        tRef();
#ifdef DEBUG
        ++dbg_zero_count_weak_refs;
#endif
    }
    if (real) {
        rrefs.fetch_add(1, std::memory_order_relaxed);
    }
}

void QoreObject::customRef() const {
   priv->customRefIntern(false);
}

bool QoreObject::derefImpl(ExceptionSink* xsink) {
    // should never be called
    assert(false);
    return false;
}

void QoreObject::realRef() {
    priv->customRefIntern(true);
}

void QoreObject::realDeref(ExceptionSink* xsink) {
    priv->customDeref(xsink, true);
}

// manages the custom dereference and executes the destructor if necessary
void QoreObject::customDeref(ExceptionSink* xsink) {
    priv->customDeref(xsink, false);
}

// this method is called when there is an exception in a constructor and the object should be deleted
void qore_object_ops::obliterateImpl(QoreObject* b, ExceptionSink* xsink) {
    b->priv->obliterate(xsink);
}

// unlocking the lock is managed with the AutoVLock object
QoreValue QoreObject::getMemberValueNoMethod(const QoreString* key, AutoVLock *vl, ExceptionSink* xsink) const {
    QoreHashKeyHelper enc(*key, xsink);
    if (!enc) {
        return QoreValue();
    }

    return getMemberValueNoMethod(enc.c_str(), vl, xsink);
}

// unlocking the lock is managed with the AutoVLock object
QoreValue QoreObject::getMemberValueNoMethod(const char* key, AutoVLock *vl, ExceptionSink* xsink) const {
    // the sandboxed read rule for the code of the current class context (qore#7033)
    const qore_class_private* reader_ctx = runtime_get_class();
    if (priv->checkSandboxedMemberRead(key, reader_ctx, reader_ctx, xsink)) {
        return QoreValue();
    }

    // do lock handoff
    qore_object_lock_handoff_helper qolhm(const_cast<qore_object_private*>(priv), *vl);

    if (priv->status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, this, key, priv->theclass->getName());
        return QoreValue();
    }

    QoreValue rv = priv->data->getKeyValue(key);
    if (rv && rv.isReferenceCounted()) {
        qolhm.stayLocked();
    }
    return rv;
}

// unlocking the lock is managed with the AutoVLock object
QoreValue QoreObject::getMemberValueNoMethod(const char* key, const QoreClass* cls, AutoVLock *vl,
        ExceptionSink* xsink) const {
    // get the current class context
    const qore_class_private* class_ctx;
    const qore_class_private* member_class_ctx = nullptr;
    if (cls) {
        class_ctx = qore_class_private::get(*cls);
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*priv->theclass, class_ctx)) {
            // a class on the private:internal path to the member uses it (issue #6800)
            class_ctx = qore_class_private::runtimeGetMemberStorageContext(*priv->theclass, key, class_ctx);
        }

        member_class_ctx = nullptr;
        // check for illegal access
        if (priv->checkMemberAccess(key, class_ctx, member_class_ctx, xsink)) {
            return false;
        }
        // the sandboxed read rule (qore#7033)
        if (priv->checkSandboxedMemberRead(key, class_ctx, qore_class_private::get(*cls), xsink)) {
            return QoreValue();
        }
    } else {
        class_ctx = qore_class_private::get(*priv->theclass);
    }

    // do lock handoff
    qore_object_lock_handoff_helper qolhm(const_cast<qore_object_private*>(priv), *vl);

    if (priv->status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, this, key, priv->theclass->getName());
        return QoreValue();
    }

    QoreHashNode* odata = member_class_ctx ? priv->getInternalData(member_class_ctx) : priv->data;
    QoreValue rv = odata ? odata->getKeyValue(key) : QoreValue();

    if (rv && rv.isReferenceCounted()) {
        qolhm.stayLocked();
    }
    return rv;
}

QoreValue QoreObject::getReferencedMemberNoMethod(const char* key, const QoreClass* cls, ExceptionSink* xsink) const {
    ObjectSubstitutionHelper osh(const_cast<QoreObject*>(this), qore_class_private::get(*(cls ? cls : priv->theclass)));
    return priv->getReferencedMemberNoMethod(key, xsink);
}

ReferenceNode* QoreObject::getReferenceToMember(const char* mem, ExceptionSink* xsink) {
    return new ReferenceNode(new SelfVarrefNode(get_runtime_location(), strdup(mem)), referenceTypeInfo, this, this,
        qore_class_private::get(*priv->theclass));
}

int QoreObject::setMemberValue(const char* key, const QoreClass* cls, QoreValue val, ExceptionSink* xsink) {
    if (!cls) {
        setValue(key, val, xsink);
        return *xsink ? -1 : 0;
    }
    // consuming semantics: caller transfers the reference in val; a store whose check records reference elements is
    // made again after they have been bound with no lvalue lock held (qore#7391)
    const qore_class_private* class_ctx = qore_class_private::get(*cls);
    qore_store_with_bind_retry(xsink, true, val,
        [this, key, class_ctx, xsink](LValueHelper& lvh) -> int {
            return priv->getLValue(key, lvh, class_ctx, false, xsink);
        },
        [](LValueHelper& lvh, QoreValue v) -> int {
            return lvh.assignNative(v, "<set normal class member value>");
        });
    return *xsink ? -1 : 0;
}

QoreValue QoreObject::getReferencedInternalMemberValue(const char* key, const QoreClass* cls,
        ExceptionSink* xsink) const {
    assert(cls);
    const qore_class_private* class_ctx = qore_class_private::get(*cls);
    // the class declares the member with private:internal access, so its storage is the class's own (qore#6839)
    assert(class_ctx->runtimeIsMemberInternal(key));
    return priv->getReferencedMemberNoMethodResolvedNoAccessor(key, class_ctx, xsink);
}

int QoreObject::setInternalMemberValue(const char* key, const QoreClass* cls, QoreValue val, ExceptionSink* xsink) {
    assert(cls);
    const qore_class_private* class_ctx = qore_class_private::get(*cls);
    // the class declares the member with private:internal access, so its storage is the class's own (qore#6839)
    assert(class_ctx->runtimeIsMemberInternal(key));
    priv->setValueIntern(class_ctx, key, val, xsink);
    return *xsink ? -1 : 0;
}

void QoreObject::deleteMemberValue(const QoreString* key, ExceptionSink* xsink) {
    QoreHashKeyHelper enc(*key, xsink);
    if (!enc)
        return;

    deleteMemberValue(enc.c_str(), xsink);
}

void QoreObject::deleteMemberValue(const char* key, ExceptionSink* xsink) {
    // the member is removed as by the delete operator, with its access checks (also the sandboxed write rule,
    // qore#6842), member gate and accessors, the object's scan count and recursive set: an undeclared member's key is
    // removed, a declared member keeps its slot with no value, and a member that is not set is not created (qore#7179,
    // qore#7208); a member that holds a system constant object is left as it is (qore#6842)
    ValueHolder v(priv->takeMember(xsink, key, true, true, nullptr, true), xsink);
    if (*xsink) {
        return;
    }
    // an object is deleted only if the current code may delete it, otherwise it is released (qore#6842)
    if (v->getType() == NT_OBJECT) {
        QoreObject* o = v->get<QoreObject>();
        if (!qore_check_object_delete(*o, "delete", xsink)) {
            o->doDelete(xsink);
        }
    }
}

QoreValue QoreObject::takeMember(const QoreString* key, ExceptionSink* xsink) {
    QoreHashKeyHelper enc(*key, xsink);
    if (!enc)
        return QoreValue();

    return priv->takeMember(xsink, enc.c_str());
}

QoreValue QoreObject::takeMember(const char* key, ExceptionSink* xsink) {
    return priv->takeMember(xsink, key);
}

void QoreObject::removeMember(const QoreString* key, ExceptionSink* xsink) {
    QoreHashKeyHelper enc(*key, xsink);
    if (!enc)
        return;

    removeMember(enc.c_str(), xsink);
}

void QoreObject::removeMember(const char* key, ExceptionSink* xsink) {
    priv->takeMember(xsink, key).discard(xsink);
}

QoreListNode* QoreObject::getMemberList(ExceptionSink* xsink) const {
    // the names of the public members only for code that may not read the non-public members (qore#7033)
    bool non_public = priv->callerReadsNonPublicMembers();
    QoreSafeVarRWReadLocker sl(priv->rml);

    if (priv->status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, this, priv->theclass->getName());
        return nullptr;
    }

    if (non_public) {
        return priv->data->getKeys();
    }
    ReferenceHolder<QoreListNode> l(new QoreListNode(stringTypeInfo), nullptr);
    ConstHashIterator hi(priv->data);
    while (hi.next()) {
        if (!priv->theclass->isPrivateMember(hi.getKey())) {
            l->push(new QoreStringNode(hi.getKey()), nullptr);
        }
    }
    return l.release();
}

QoreHashNode* qore_object_ops::getSliceImpl(QoreObject* b, const QoreListNode* value_list, ExceptionSink* xsink) {
    return b->priv->getSlice(value_list, xsink);
}

#ifdef DEBUG
//! returns true if an access without a class would miss a private:internal member of a system class (qore#6839)
/** the access goes to the object's main data; a member of the name that is there (written from outside the class,
    as a class without a member list allows) is what the access means
*/
static bool qore_object_misses_internal_member(const qore_object_private* priv, const char* key) {
    if (!qore_class_private::get(*priv->theclass)->runtimeMissesInternalOnlyMember(key, runtime_get_class())) {
        return false;
    }
    QoreSafeVarRWReadLocker sl(priv->rml);
    return priv->status != OS_DELETED && !priv->data->existsKey(key);
}
#endif

void QoreObject::setValue(const char* key, QoreValue val, ExceptionSink* xsink) {
    // a write without a class must not miss a private:internal member of a system class that the class context cannot
    // reach and that is not also in the main data: it would go to the object's main data, where nothing reads it
    // (qore#6839)
#ifdef DEBUG
    assert(!qore_object_misses_internal_member(priv, key));
#endif
    priv->setValue(key, val, xsink);
}

int QoreObject::size(ExceptionSink* xsink) const {
    // the number of the public members only for code that may not read the non-public members (qore#7033)
    bool non_public = priv->callerReadsNonPublicMembers();
    QoreSafeVarRWReadLocker sl(priv->rml);

    if (priv->status == OS_DELETED)
        return 0;

    if (non_public) {
        return priv->data->size();
    }
    int rc = 0;
    ConstHashIterator hi(priv->data);
    while (hi.next()) {
        if (!priv->theclass->isPrivateMember(hi.getKey())) {
            ++rc;
        }
    }
    return rc;
}

int64 QoreObject::getMemberAsBigInt(const char* mem, bool& found, ExceptionSink* xsink) const {
    const qore_class_private* cls = qore_class_private::get(*priv->theclass);
    if (const QoreMemberInfo* ami = cls->findAccessorMember(mem)) {
        ValueHolder v(cls->evalMemberAccessorGet(const_cast<QoreObject*>(this), mem, *ami, xsink), xsink);
        found = !*xsink;
        return *xsink ? 0 : v->getAsBigInt();
    }
    QoreSafeVarRWReadLocker sl(priv->rml);

    if (priv->status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, this, mem, priv->theclass->getName());
        return 0;
    }

    return priv->data->getKeyValueExistence(mem, found, xsink).getAsBigInt();
}

QoreValue QoreObject::getReferencedMemberNoMethod(const char* mem, ExceptionSink* xsink) const {
    // a read without a class must not miss a private:internal member of a system class that the class context cannot
    // reach and that is not also in the main data: it would read the object's main data and give no value (qore#6839)
#ifdef DEBUG
    assert(!qore_object_misses_internal_member(priv, mem));
#endif
    return priv->getReferencedMemberNoMethod(mem, xsink);
}

QoreHashNode* QoreObject::copyData(ExceptionSink* xsink) const {
    return priv->copyData(xsink);
}

bool QoreObject::hasMember(const char* mem, ExceptionSink* xsink) const {
    AutoVLock vl(xsink);

    // get the current class context; the public members only if the sandboxed read rule refuses the code the
    // non-public members of the object (qore#7033)
    const qore_class_private* class_ctx = priv->getWholeObjectReadContext(runtime_get_class());
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*priv->theclass, class_ctx)) {
        // a class on the private:internal path to the member uses it (issue #6800)
        class_ctx = qore_class_private::runtimeGetMemberStorageContext(*priv->theclass, mem, class_ctx);
    }

    const qore_class_private* member_class_ctx = nullptr;
    // check for illegal access
    if (priv->checkMemberAccess(mem, class_ctx, member_class_ctx, xsink)) {
        return false;
    }

    // do lock handoff
    qore_object_lock_handoff_helper qolhm(const_cast<qore_object_private*>(priv), vl);

    if (priv->status == OS_DELETED) {
        qore_make_access_deleted_object_exception(xsink, this, mem, priv->theclass->getName());
        return false;
    }

    // a declared member held in external storage is always present in a valid object
    if (qore_class_private::get(*priv->theclass)->findAccessorMember(mem)) {
        return true;
    }

    const QoreHashNode* odata = member_class_ctx ? priv->getInternalData(member_class_ctx) : priv->data;
    if (!odata) {
        return false;
    }

    bool exists;
    odata->getKeyValueExistence(mem, exists);
    return exists;
}

AbstractPrivateData* QoreObject::getReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const {
    return priv->getReferencedPrivateData(key, xsink);
}

AbstractPrivateData* QoreObject::tryGetReferencedPrivateData(qore_classid_t key, ExceptionSink* xsink) const {
    return priv->tryGetReferencedPrivateData(key, xsink);
}

AbstractPrivateData* QoreObject::getReferencedPrivateDataIfExists(qore_classid_t key) const {
    // getScanPrivateData() returns nullptr for a deleted object, an object with no private data, and one that no
    // longer holds private data for this class ID, in every case without raising an exception
    return priv->getScanPrivateData(key);
}

void QoreObject::addPrivateDataScan(qore_classid_t key) {
    priv->addPrivateDataScan(key);
}

void QoreObject::removePrivateDataScan(qore_classid_t key) {
    priv->removePrivateDataScan(key);
}

void QoreObject::privateDataValueStored(const QoreValue& value) {
    qore_dgc_value_stored(*priv, value);
}

void QoreObject::privateDataValuesRemoved() {
    priv->edgesRemoved();
}

bool QorePrivateDataScanner::scan(const QoreValue& value) {
    // an opaque reference ('@=') is not an edge the collector may follow, as for an object member
    if (!value.hasNode() || value.isOpaque()) {
        return false;
    }
    // a copy of the value without a reference, as for the members (scanMembersIntern()): the scan only takes its
    // own reference to the node
    QoreValue v(value);
    return obj.scanCheck(rsh, v.getInternalNode());
}

void QorePrivateDataScanner::contended() {
    rsh.containerContended(obj);
}

AbstractDestructorPrivateData::~AbstractDestructorPrivateData() {
}

bool AbstractScannablePrivateData::needsScan(const QoreValue& value) {
    return needs_scan(value);
}

AbstractPrivateData* QoreObject::getAndClearPrivateData(qore_classid_t key, ExceptionSink* xsink) {
    QoreSafeVarRWWriteLocker sl(priv->rml);

    //printd(5, "QoreObject::getAndClearPrivateData this: %p, privateData: %p, key: %d, getkey: %p\n", this, priv->privateData, key, priv->privateData ? priv->privateData->getAndClearPtr(key): nullptr);
    // a deleted object has no private data to give, also while it is freed (the caller raises OBJECT-ALREADY-DELETED)
    if (priv->status != OS_DELETED && priv->privateData) {
        return priv->privateData->getAndClearPtr(key);
    }

    return nullptr;
}

int QoreObject::execBaseClassConstructors(const QoreClass* base, const QoreListNode* args, ExceptionSink* xsink) {
    return QoreBaseClassConstructionFrame::exec(this, base, args, xsink);
}

// called only during constructor execution, therefore no need for locking
void QoreObject::setPrivate(qore_classid_t key, AbstractPrivateData* pd) {
    priv->setPrivate(key, pd);
}

void qore_object_ops::addPrivateDataToStringImpl(QoreObject* b, QoreString* str, ExceptionSink* xsink) {
    str->concat('(');
    QoreSafeVarRWReadLocker sl(b->priv->rml);

    if (b->priv->status == OS_OK && b->priv->privateData) {
        b->priv->privateData->addToString(str);
        str->terminate(str->strlen() - 2);
    }
    else
        str->concat("<NO PRIVATE DATA>");

    str->concat(')');
}

void qore_object_ops::defaultSystemDestructorImpl(QoreObject* b, qore_classid_t classID, ExceptionSink* xsink) {
    AbstractPrivateData* pd = b->getAndClearPrivateData(classID, xsink);
    printd(5, "QoreObject::defaultSystemDestructor() this: %p class: %s private_data: %p\n", b, b->priv->theclass->getName(), pd);
    if (pd)
        pd->deref(xsink);
}

QoreString* QoreObject::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = false;

    TempString rv(new QoreString());
    if (getAsString(*(*rv), foff, xsink))
        return nullptr;

    del = true;
    return rv.release();
}

int QoreObject::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    // formatting recurses with the nesting of the value, which is unbounded
    if (xsink && q_check_stack(xsink)) {
        return -1;
    }

    // applies any format bounds active in this thread; when bounds are active, a recursive reference is rendered
    // as an alias to the anchor rendered with the object, so this check is made before the recursion check
    QoreString elision;
    elision.sprintf("{<%s object>...}", getClassName());
    QoreFormatBoundsHelper fbh(str, this, elision.c_str());
    if (fbh.elided()) {
        return 0;
    }
    // the bytes that the elements add to the text
    QoreTextWork work(str);

    QoreContainerHelper cch(this);
    if (!cch) {
        str.sprintf("{ERROR: recursive reference to object %p (class %s)}", this, getClassName());
        return 0;
    }

    if (priv->status == OS_DELETED) {
        return Nothing.getAsString(str, foff, xsink);
    }
    if (fbh.renderSharedObject(str, *this, foff)) {
        return 0;
    }

    // the members that the calling code may read as a whole (qore#7033)
    QoreHashNodeHolder h(priv->copyDataForCaller(xsink, false), xsink);
    if (*xsink) {
        return -1;
    }
    if (!h) {
        // object has been deleted
        return Nothing.getAsString(str, foff, xsink);
    }
    // the calling code is shown the members that serialization would give it: not the non-public members that a class
    // declared by trusted code declares, unless the code is that of a class with private access to the declaring class
    // or no sandboxed code is in the chain of its callers (qore#7146), and, for an object that trusted code lent, the
    // calling code is not restricted from a domain that the object is lent for (qore#7983)
    {
        const qore_class_private* cls = qore_class_private::get(*priv->theclass);
        if (cls->hasSandboxSerialState() && h->size()) {
            QoreSerializationCaller caller;
            std::vector<std::string> hidden;
            ConstHashIterator hi(*h);
            while (hi.next()) {
                bool internal = false;
                const qore_class_private* decl = cls->sandboxSerialProtectedDecl(hi.getKey(), internal);
                if (decl && caller.restricts(*decl, internal, this)) {
                    hidden.push_back(hi.getKey());
                }
            }
            for (const std::string& key : hidden) {
                h->removeKey(key.c_str(), xsink);
            }
        }
    }

    if (foff == FMT_YAML_SHORT) {
        // the object is rendered as a single-key mapping from the class to the member mapping, so that the
        // output can be parsed as YAML
        str.sprintf("{<%s object>: {", getClassName());
        ConstHashIterator hi(*h);

        size_t count = 0;
        while (hi.next()) {
            if (work.check(xsink)) {
                return -1;
            }
            if (fbh.elideElements(str, count, h->size()) || fbh.elideKey(str, hi.getKey(), true)) {
                break;
            }
            q_concat_yaml_key(str, hi.getKey());
            str.concat(": ");
            if (hi.get().getAsString(str, foff, xsink))
                return -1;
            if (!hi.last())
                str.concat(", ");
            ++count;
        }
        str.concat("}}");
        return 0;
    }

    if (foff <= FMT_YAML_LONG) {
        // Multi-line YAML format; indent encoded as FMT_YAML_LONG - foff
        int indent = FMT_YAML_LONG - foff;
        if (indent > 0) {
            str.addch(' ', indent);
        }
        // the object is rendered as a block mapping from the class to the block mapping of its members
        str.sprintf("<%s object>:", getClassName());
        if (!h->size()) {
            // Empty member mapping: inline in YAML long format
            str.concat(" {}");
            return 0;
        }

        ConstHashIterator hi(*h);
        size_t count = 0;
        while (hi.next()) {
            if (work.check(xsink)) {
                return -1;
            }
            if (fbh.elideElements(str, count, h->size()) || fbh.elideKey(str, hi.getKey(), true)) {
                break;
            }
            ++count;
            // members are indented one level further than the class key
            str.concat('\n');
            str.addch(' ', indent + 2);
            q_concat_yaml_key(str, hi.getKey());
            str.concat(':');
            // members are one level deeper than the object's own key line, so nested blocks are indented twice
            if (q_yaml_block_entry_value(str, hi.get(), foff - 4, xsink)) {
                return -1;
            }
        }
        return 0;
    }

    str.sprintf("class %s: ", priv->theclass->getName());

    if (foff != FMT_NONE) {
        qore_object_ops(this).addPrivateDataToString(&str, xsink);
        if (*xsink)
            return -1;

        str.concat(' ');
    }
    if (!h->size())
        str.concat("<NO MEMBERS>");
    else {
        str.concat('(');
        if (foff != FMT_NONE)
            str.sprintf("%lu member%s)\n", h->size(), h->size() == 1 ? "" : "s");

        // FIXME: encapsulation error; private members are included in the string returned
        /*
        const qore_class_private* class_ctx = runtime_get_class();
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*priv->theclass, class_ctx))
            class_ctx = 0;
        */

        ConstHashIterator hi(*h);
        size_t count = 0;
        while (hi.next()) {
            // skip private members when accessed outside the class
            //if (!class_ctx && priv->checkMemberAccessIntern(hi.getKey(), false, false) == QOA_PRIV_ERROR)
            //   continue;

            if (work.check(xsink)) {
                return -1;
            }
            if (fbh.elideElements(str, count, h->size()) || fbh.elideKey(str, hi.getKey(), false)) {
                break;
            }
            ++count;

            if (foff != FMT_NONE) {
                if (xsink && qore_sb_check_indent(foff, xsink)) {
                    return -1;
                }
                str.addch(' ', foff + 2);
            }

            str.sprintf("%s : ", hi.getKey());

            if (hi.get().getAsString(str, foff != FMT_NONE ? foff + 2 : foff, xsink)) {
                return -1;
            }

            if (!hi.last()) {
                if (foff != FMT_NONE)
                    str.concat('\n');
                else
                    str.concat(", ");
            }
        }
        if (foff == FMT_NONE)
            str.concat(')');
    }

    return 0;
}

AbstractQoreNode* QoreObject::realCopy() const {
    return refSelf();
}

// performs a lexical compare, return -1, 0, or 1 if the "this" value is less than, equal, or greater than the argument
bool QoreObject::is_equal_soft(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const QoreObject* o = get_node_type(v) == NT_OBJECT ? reinterpret_cast<const QoreObject*>(v) : nullptr;
    if (!o) {
        return false;
    }
    return !compareSoft(o, xsink);
}

bool QoreObject::is_equal_hard(const AbstractQoreNode* v, ExceptionSink* xsink) const {
    const QoreObject* o = get_node_type(v) == NT_OBJECT ? reinterpret_cast<const QoreObject*>(v) : nullptr;
    if (!o) {
        return false;
    }
    return !compareHard(o, xsink);
}

// returns the type name as a c string
const char* QoreObject::getTypeName() const {
    return getStaticTypeName();
}

QoreValue QoreObject::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    assert(false);
    return QoreValue();
}

bool qore_object_ops::hasMemberNotificationImpl(QoreObject* b) {
    return b->priv->theclass->hasMemberNotification();
}

void qore_object_ops::execMemberNotificationImpl(QoreObject* b, const char* member, ExceptionSink* xsink) {
    // destroyed after its last reference was released (in_destructor; an explicit deletion does not set it)
    if (b->priv->status.load(std::memory_order_acquire) == OS_DELETED
            && b->priv->in_destructor.load(std::memory_order_relaxed)) [[unlikely]] {
        return;
    }
    // with an exception raised before, by another notification, nothing can be taken back
    bool clean = !*xsink;
    released_object_refused = nullptr;
    qore_class_private::get(*b->priv->theclass)->execMemberNotification(b, member, xsink);
    // the call was refused, as another thread released the last reference meanwhile: while the method runs, it holds a
    // reference to the object, so that nothing that it does itself is refused for this reason
    if (released_object_refused == b && clean) [[unlikely]] {
        xsink->clear();
    }
}

bool QoreObject::getAsBoolImpl() const {
    // check if we should do perl-style boolean evaluation
    if (qore_get_native_semantic_policy().strictBoolean())
        return false;

    return qore_object_ops(this).getAsBoolDefault();
}

bool qore_object_ops::getAsBoolDefaultImpl(QoreObject* b) {
    QoreSafeVarRWReadLocker sl(b->priv->rml);
    return b->priv->status != OS_DELETED;
}

int qore_object_ops::parseInitImpl(QoreObject* b, QoreValue& val, QoreParseContext& parse_context) {
    parse_context.typeInfo = b->priv->theclass->getTypeInfo();
    return 0;
}

#ifdef DEBUG
void qore_dbg_object_with_write_lock(QoreObject* obj, const ResolvedCallReferenceNode* code, ExceptionSink* xsink) {
    assert(obj);
    assert(code);
    qore_object_private* priv = qore_object_private::get(*obj);
    // the lock that a write of one member holds, held while the code runs, so that a test orders a publication walk
    // against a member write of another thread without waiting for a time (qore#6947)
    if (priv->rml.hasWriteLock(q_gettid()) || priv->rml.hasRSectionLock(q_gettid())) {
        xsink->raiseException("DEBUG-ERROR", "the calling thread already holds the lock of the object");
        return;
    }
    QoreVarRWLock& lock = priv->rml;
    qore_var_rwlock_ops(lock).wrlock();
    // released on every exit: an exception or a cancellation in the code is raised in xsink and returns here
    struct WriteLockHolder {
        QoreVarRWLock& l;
        ~WriteLockHolder() {
            l.unlock();
        }
    } holder{lock};
    code->execValue(nullptr, xsink).discard(xsink);
}
#endif
