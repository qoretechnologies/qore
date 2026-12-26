/*
    QoreClosureNode.cpp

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
#include "qore/intern/LexicalSemanticPolicy.h"
#include "qore/intern/QoreTypeInfo.h"
#include "qore/intern/LocalVar.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/qore_var_rwlock_priv.h"
#include "qore/intern/QoreAllocFailure.h"

static thread_local const QoreObject* closure_self_context = nullptr;

QoreClosureSelfContextHelper::QoreClosureSelfContextHelper(const QoreObject* obj)
        : prev(closure_self_context) {
    closure_self_context = obj;
}

QoreClosureSelfContextHelper::~QoreClosureSelfContextHelper() {
    closure_self_context = prev;
}

bool qore_closure_self_context(const QoreObject* obj) {
    return closure_self_context == obj;
}

void QoreClosureBase::abortConstruction() {
    // the caller keeps the captured variables
    cvec = nullptr;
    // the environment's own references; each variable is normally still held by the frame that it belongs to, and
    // an exception that the release of one raises is handled here
    ExceptionSink xsink;
    closure_env.del(&xsink);
}

void QoreClosureBase::captureTypeContext() {
    assert(!type_context);
    const QoreTypeParamInstantiation* inst = runtime_get_type_param_instantiation();
    if (inst && inst->empty()) {
        inst = nullptr;
    }
    // the receiver type binds the type parameters of the class (also of a generic base class of a class that is not
    // generic itself); this is only called for a closure in generic code (see QoreClosureParseNode::needsTypeContext())
    const QoreTypeInfo* receiver = runtime_get_receiver_type_info();
    if (!inst && !receiver) {
        return;
    }
#ifdef DEBUG
    qore_dbg_closure_creation_fail_point();
#endif
    std::unique_ptr<QoreClosureTypeContext> ctx(new QoreClosureTypeContext);
    if (inst) {
        ctx->inst = *inst;
        ctx->decls.add(ctx->inst.type_args);
    }
    ctx->receiver_type_info = receiver;
    ctx->decls.add(receiver);
    type_context = ctx.release();
}

void QoreClosureBase::captureObjectReceiver(const QoreObject* obj) {
    // the receiver type is the object's instantiated type (or its class's type), which binds the type parameters of
    // its class and of its base classes, as for a call of the method that creates the closure; the run-time receiver
    // type that is current is not used, as it can be that of other code (it is not reset by a call of a function or
    // by code that binds the type parameters statically)
    const QoreTypeInfo* receiver = obj ? qore_get_object_receiver_type_info(obj) : nullptr;
    if (!receiver) {
        return;
    }
#ifdef DEBUG
    qore_dbg_closure_creation_fail_point();
#endif
    std::unique_ptr<QoreClosureTypeContext> ctx;
    if (!type_context) {
        ctx.reset(new QoreClosureTypeContext);
    }
    QoreClosureTypeContext& tc = type_context ? *type_context : *ctx;
    tc.decls.add(receiver);
    tc.receiver_type_info = receiver;
    if (ctx) {
        type_context = ctx.release();
    }
}

void QoreClosureTypeContextHelper::set() {
    type_unsafe_frame = !ctx->inst.empty() || QoreParameterizedClassTypeInfo::isUnsafeReceiver(ctx->receiver_type_info);
    if (type_unsafe_frame) {
        qore_type_unsafe_frame_add(1);
    }
    if (!ctx->inst.empty()) {
        old_inst = runtime_set_type_param_instantiation(&ctx->inst);
    } else {
        old_inst = runtime_get_type_param_instantiation();
    }
    if (ctx->receiver_type_info) {
        old_receiver_type_info = runtime_set_receiver_type_info(ctx->receiver_type_info);
    } else {
        old_receiver_type_info = runtime_get_receiver_type_info();
    }
}

void QoreClosureTypeContextHelper::restore() {
    runtime_set_type_param_instantiation(old_inst);
    runtime_set_receiver_type_info(old_receiver_type_info);
    if (type_unsafe_frame) {
        qore_type_unsafe_frame_add(-1);
    }
}

const QoreTypeInfo* QoreClosureBase::getCallTypeInfo() const {
    UserClosureFunction* f = closure->getFunction();
    if (f) {
        AbstractFunctionSignature* sig = f->getUniqueSignature();
        if (sig) {
            // The signature cache is shared by every instantiation. Resolve it for this closure, even when
            // inspected outside the call that made it (qore#10190).
            const QoreTypeInfo* ti = sig->getRuntimeCodeTypeInfo();
            return type_context ? qore_substitute_type_params_if_needed(ti, type_context->receiver_type_info,
                &type_context->inst) : ti;
        }
    }
    return nullptr;
}

ThreadSafeLocalVarRuntimeEnvironmentHelper::ThreadSafeLocalVarRuntimeEnvironmentHelper(
        const QoreClosureBase* current
    ) : prev(thread_set_runtime_closure_env(current)) {
    //printd(5, "ThreadSafeLocalVarRuntimeEnvironmentHelper::ThreadSafeLocalVarRuntimeEnvironmentHelper() prev: %p "
    //    "current: %p\n", prev, current);
}

ThreadSafeLocalVarRuntimeEnvironmentHelper::~ThreadSafeLocalVarRuntimeEnvironmentHelper() {
    //printd(5, "ThreadSafeLocalVarRuntimeEnvironmentHelper::~ThreadSafeLocalVarRuntimeEnvironmentHelper() "
    //    "prev: %p\n", prev);
    thread_set_runtime_closure_env(prev);
}

ThreadSafeLocalVarRuntimeEnvironment::ThreadSafeLocalVarRuntimeEnvironment(const lvar_set_t* vlist) {
    //printd(5, "ThreadSafeLocalVarRuntimeEnvironment::ThreadSafeLocalVarRuntimeEnvironment() this: %p vlist: %p "
    //    "size: %d\n", this, vlist, vlist->size());
    try {
        for (lvar_set_t::const_iterator i = vlist->begin(), e = vlist->end(); i != e; ++i) {
            LocalVar* lv = *i;
            ClosureVarValue* frame_cvv = thread_try_find_closure_var_in_current_frame(lv->getName());
            ClosureVarValue* env_cvv = thread_try_get_runtime_closure_var(lv);
            ClosureVarValue* cvar = frame_cvv ? frame_cvv : env_cvv;
            if (!cvar) {
                cvar = thread_try_find_closure_var(lv->getName());
            }
            assert(cvar);
            if (!cvar) {
                continue;
            }
            // each entry of the map holds a reference, which del() releases
            cmap[*i] = cvar;
            cvar->ref();
            cvvset.insert(cvar);
#ifdef DEBUG
            qore_dbg_closure_creation_fail_point();
#endif
        }
    } catch (...) {
        // a constructor that throws runs no destructor: the references taken are released here (qore#8942); each
        // variable is normally still held by the frame that it belongs to, and an exception that the release of one
        // raises is handled here
        ExceptionSink xsink;
        del(&xsink);
        throw;
    }
}

ThreadSafeLocalVarRuntimeEnvironment::~ThreadSafeLocalVarRuntimeEnvironment() {
    //printd(5, "ThreadSafeLocalVarRuntimeEnvironment::~ThreadSafeLocalVarRuntimeEnvironment() this: %p\n", this);
    assert(cmap.empty());
    assert(cvvset.empty());
}

ClosureVarValue* ThreadSafeLocalVarRuntimeEnvironment::find(const LocalVar* id) const {
    //printd(5, "ThreadSafeLocalVarRuntimeEnvironment::find(%p '%s') this: %p\n", id, id->getName(), this);
    cvar_map_t::const_iterator i = cmap.find(id);
    // Return nullptr if not found — the caller (LocalVar::eval(), isRef(), getLValue(), remove())
    // falls back to thread_find_closure_var(name) which searches the cvstack by name.
    // This happens when a function with closure_use locals is called from within a
    // different closure's execution context (closure_rt_env points to the calling closure).
    return i != cmap.end() ? i->second : nullptr;
}

bool ThreadSafeLocalVarRuntimeEnvironment::hasVar(ClosureVarValue* cvv) const {
    return cvvset.find(cvv) != cvvset.end();
}

void ThreadSafeLocalVarRuntimeEnvironment::del(ExceptionSink* xsink) {
    //printd(5, "ThreadSafeLocalVarRuntimeEnvironment::del() this: %p\n", this);
    for (cvar_map_t::iterator i = cmap.begin(), e = cmap.end(); i != e; ++i)
        i->second->deref(xsink);

#ifdef DEBUG
    cmap.clear();
    cvvset.clear();
#endif
}

bool QoreClosureNode::derefImpl(ExceptionSink* xsink) {
    QoreSandboxProvenanceHelper provenance(this);
    del(xsink);
    pgm->depDeref();
    return ResolvedCallReferenceNode::derefImpl(xsink);
}

QoreValue QoreClosureNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    // Closures can be invoked on threads with no program context (e.g., AsyncIoController's
    // ioThread, ThreadPool workers). Ensure a tlpd exists before dispatch; capture CVVs are
    // pushed after CodeEvaluationHelper selects the closure program's tlpd in
    // UserClosureFunction::evalClosure().
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->exec(*this, pgm, args, 0, class_ctx, xsink);
}

QoreValue QoreClosureNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->exec(*this, pgm, args, 0, class_ctx, xsink, true);
}

QoreValue QoreClosureNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    // see dispatchValue()
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->execNamed(*this, pgm, args, arg_names, 0, class_ctx, xsink);
}

QoreValue QoreClosureNode::dispatchStep(const QoreListNode* args, const name_vec_t* arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    // see dispatchValue()
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->execStep(*this, pgm, args, arg_names, nullptr, class_ctx, policy, xsink);
}

bool QoreClosureNode::getAsBoolImpl() const {
    // check if we should do perl-style boolean evaluation
    if (qore_get_native_semantic_policy().strictBoolean())
        return false;
    return true;
}

bool QoreObjectClosureNode::derefImpl(ExceptionSink* xsink) {
    QoreSandboxProvenanceHelper provenance(this);
    del(xsink);
    obj->tDeref();
#ifdef DEBUG
    obj = nullptr;
#endif
    return ResolvedCallReferenceNode::derefImpl(xsink);
}

QoreValue QoreObjectClosureNode::dispatchValue(const QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    QoreClosureSelfContextHelper csch(obj);
    // See QoreClosureNode::execValue above — capture CVVs are pushed after program-context
    // selection in UserClosureFunction::evalClosure().
    QoreProgram* pgm = obj->getProgram();
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->exec(*this, pgm, args, obj, class_ctx, xsink);
}

QoreValue QoreObjectClosureNode::execValueTmpArgs(QoreListNode* args, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    QoreClosureSelfContextHelper csch(obj);
    QoreProgram* pgm = obj->getProgram();
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->exec(*this, pgm, args, obj, class_ctx, xsink, true);
}

QoreValue QoreObjectClosureNode::dispatchNamed(const QoreListNode* args, const name_vec_t& arg_names,
        ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    // see dispatchValue()
    QoreClosureSelfContextHelper csch(obj);
    QoreProgram* pgm = obj->getProgram();
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->execNamed(*this, pgm, args, arg_names, obj, class_ctx, xsink);
}

QoreValue QoreObjectClosureNode::dispatchStep(const QoreListNode* args, const name_vec_t* arg_names,
        LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    QoreSandboxProvenanceHelper provenance(this);
    // see dispatchValue()
    QoreClosureSelfContextHelper csch(obj);
    QoreProgram* pgm = obj->getProgram();
    ClosureTlpdEnsureHelper tlpd_helper(xsink, pgm);
    return closure->execStep(*this, pgm, args, arg_names, obj, class_ctx, policy, xsink);
}

QoreObject* QoreObjectClosureNode::refSelfForBackground(ExceptionSink* xsink) const {
    if (qore_object_private::get(*obj)->refClosureSelfForBackground(xsink)) {
        return nullptr;
    }

    return obj;
}

//! Gives the value of a captured variable referenced in \a rv for the value-aware registration checks (qore#7745)
/** The target of a weak reference to an object is given; a weak reference to a list or a hash is given as it is,
    whose target the walks judge (qore#6948).

    @return 0 for OK, -1 if the value cannot be read safely now (the current thread holds the variable's write lock)
    or the variable holds a reference, whose target is not resolved here (fails closed), unless \a refs is
    QoreCapturedReferenceMode::Skip (no value is given for it then) or QoreCapturedReferenceMode::Give (the reference
    itself is given, which the caller follows, qore#9043), -2 if another thread holds its lock and \a try_lock is true
*/
static int closure_var_value_for_check(const ClosureVarValue* cvv, QoreValue& rv, QoreCapturedReferenceMode refs,
        bool try_lock) {
    // the variable that the thread writes: its value is the new value that the walk reads (qore#7937)
    if (cvv == ClosureVarValue::writeWalkCell()) {
        return 0;
    }
    bool lock = !cvv->frameExclusive();
    if (lock && cvv->rml.hasWriteLock()) {
        return -1;
    }
    QoreVarRWLock& l = const_cast<QoreVarRWLock&>(static_cast<const QoreVarRWLock&>(cvv->rml));
    // a walk whose thread holds the lock of an object takes no lock that another thread holds (qore#7882)
    if (lock && try_lock) {
        if (qore_var_rwlock_ops(&l).tryrdlock()) {
            return -2;
        }
    } else if (lock) {
        qore_var_rwlock_ops(&l).rdlock();
    }
    struct Unlocker {
        QoreVarRWLock* l;
        ~Unlocker() {
            if (l) {
                l->unlock();
            }
        }
    } unlocker{lock ? &l : nullptr};
    switch (cvv->val.getType()) {
        case NT_REFERENCE:
            switch (refs) {
                case QoreCapturedReferenceMode::Skip:
                    return 0;
                case QoreCapturedReferenceMode::Give:
                    rv = cvv->val.getReferencedValue();
                    return 0;
                default:
                    return -1;
            }
        case NT_WEAKREF: {
            QoreObject* obj = cvv->val.get<WeakReferenceNode>()->get();
            if (obj) {
                rv = obj->refSelf();
            }
            return 0;
        }
        // a weak reference to a list or a hash is given as it is, as one that a list, a hash or an object holds is:
        // the walks decide whether the list or hash that it designates is part of the graph (qore#6948)
        default:
            rv = cvv->val.getReferencedValue();
            return 0;
    }
}

#ifdef DEBUG
//! the count of the reads of the thread of variables that references designate, with try_lock, until the one whose
//! lock is taken as held by another thread, or 0 (tests, qore#9043)
static thread_local int qore_dbg_reference_target_busy = 0;

void qore_dbg_set_reference_target_busy(int n) {
    qore_dbg_reference_target_busy = n > 0 ? n : 0;
}
#endif

int qore_closure_var_value_for_mark(const ClosureVarValue* cvv, QoreValue& rv, bool try_lock) {
#ifdef DEBUG
    // a test takes the lock of the variable as held by another thread
    if (try_lock && qore_dbg_reference_target_busy > 0 && !--qore_dbg_reference_target_busy) {
        return -2;
    }
#endif
    return closure_var_value_for_check(cvv, rv, QoreCapturedReferenceMode::Give, try_lock);
}

#ifdef DEBUG
//! the index of the captured variable whose lock the next walk of the thread that runs with a lock held takes as held
//! by another thread, -2 for the last one, or -1 (tests, qore#7882)
static thread_local int qore_dbg_closure_capture_busy_index = -1;
//! the code run when the captured variable is taken as busy, before the walk stops (tests, qore#7882)
static thread_local ResolvedCallReferenceNode* qore_dbg_closure_capture_busy_code = nullptr;

void qore_dbg_set_closure_capture_busy(int index, ResolvedCallReferenceNode* code) {
    qore_dbg_closure_capture_busy_index = index;
    if (qore_dbg_closure_capture_busy_code) {
        ExceptionSink xs;
        qore_dbg_closure_capture_busy_code->deref(&xs);
        xs.clear();
    }
    qore_dbg_closure_capture_busy_code = code;
}
#endif

int QoreClosureBase::getCapturedValuesForCheck(std::vector<QoreValue>& values, QoreCapturedReferenceMode refs,
        const ClosureVarValue** busy, bool with_bound_object) const {
    if (!cvec) {
        return 0;
    }
    try {
        for (const ClosureVarValue* cvv : *cvec) {
            // referenced: given to the caller, which releases it
            values.push_back(QoreValue());
            int rc;
#ifdef DEBUG
            if (busy && (qore_dbg_closure_capture_busy_index == static_cast<int>(values.size()) - 1
                    || (qore_dbg_closure_capture_busy_index == -2 && values.size() == cvec->size()))) {
                qore_dbg_closure_capture_busy_index = -1;
                // a test changes the captured variables read before here, as another thread could do meanwhile
                if (qore_dbg_closure_capture_busy_code) {
                    ExceptionSink xs;
                    ReferenceHolder<ResolvedCallReferenceNode> code(qore_dbg_closure_capture_busy_code, &xs);
                    qore_dbg_closure_capture_busy_code = nullptr;
                    code->execValue(nullptr, &xs).discard(&xs);
                    xs.clear();
                }
                rc = -2;
            } else
#endif
            rc = closure_var_value_for_check(cvv, values.back(), refs, busy != nullptr);
            if (rc == -2) {
                *busy = cvv;
                return -2;
            }
            if (rc) {
                return -1;
            }
        }
    } catch (std::bad_alloc&) {
        return -1;
    }
    return 0;
}

int QoreObjectClosureNode::getCapturedValuesForCheck(std::vector<QoreValue>& values,
        QoreCapturedReferenceMode refs, const ClosureVarValue** busy, bool with_bound_object) const {
    if (int rc = QoreClosureBase::getCapturedValuesForCheck(values, refs, busy)) {
        return rc;
    }
    if (obj && with_bound_object) {
        try {
            values.push_back(QoreValue());
        } catch (std::bad_alloc&) {
            return -1;
        }
        values.back() = obj->refSelf();
    }
    return 0;
}
