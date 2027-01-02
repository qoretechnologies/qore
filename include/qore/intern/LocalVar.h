/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    LocalVar.h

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

#ifndef _QORE_LOCALVAR_H

#define _QORE_LOCALVAR_H

#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreLValue.h"
#include "qore/intern/RSection.h"
#include "qore/intern/RSet.h"
#include "qore/ReferenceNode.h"
#include "qore/intern/WeakReferenceNode.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/qore_debug_narrowing.h"

#include <atomic>
#include <memory>
#include <new>
#include <string>
#include <vector>

// defined inline in "qore/intern/QoreTypeInfo.h"
DLLLOCAL QORE_INTERN_ALWAYS_INLINE void q_apply_no_narrow_container_type(const QoreTypeInfo* ti, QoreValue& val,
        ExceptionSink* xsink);

template <class T>
class LocalRefHelper : public RuntimeReferenceHelper {
public:
    //! the helper is valid unless the reference cannot be resolved (see RuntimeReferenceHelperBase), which raises an
    //! exception
    DLLLOCAL LocalRefHelper(const T* val, ReferenceNode& ref, ExceptionSink* xsink)
        : RuntimeReferenceHelper(ref, xsink) {
    }
};

//! Reads the value of the lvalue that a reference held by a variable refers to, as a read of the variable gives it
/** The lvalue expression of the reference is evaluated, which reads a missing hash key or list element as no value
    without creating it; ReferenceNode::eval() resolves the reference as an lvalue instead, as for an assignment, and
    so creates it.  A variable whose storage is not a LocalVarValue (the slot of an IR-only local in the IR
    interpreter, the cache of a local in native code) holding a reference reads it with this function.

    An object that the referenced variable gives through a weak reference (borrowed, the weak-borrow mark) is held by
    the statement with a weak reference of its own (QoreStatementTempScope::holdWeakRead()), after the reference has
    been resolved: other code can assign the referenced variable during the statement (qore#8997).

    @param ref the reference held by the variable
    @param needs_deref set to false if the value returned is borrowed, as for LocalVarValue::eval()
    @param xsink for exceptions

    @return the value of the referenced lvalue
*/
DLLLOCAL QoreValue qore_local_reference_eval(const ReferenceNode& ref, bool& needs_deref, ExceptionSink* xsink);

//! Returns the value of the lvalue that a reference element names, for a member or element access through it
/** A container element or member that holds an lvalue reference is read as the reference itself; an access to a
    member or an element of it reads the referenced value (qore#6662).  The value given is borrowed: it can be an
    element of a container that reading the lvalue releases, so the reference is held while it is read.

    @param ref a value that is a reference (NT_REFERENCE)
    @param xsink for exceptions

    @return the value of the referenced lvalue, with a reference for the caller
*/
DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreValue qore_read_access_base(const QoreValue& ref,
        ExceptionSink* xsink);

template <class T>
class LValueRefHelper : public LocalRefHelper<T> {
protected:
    LValueHelper* valp;

public:
    DLLLOCAL LValueRefHelper(T* val, ExceptionSink* xsink) : LocalRefHelper<T>(val, xsink),
            valp(this->valid ? new LValueHelper(*((ReferenceNode*)val->v.n), xsink) : nullptr) {
    }

    DLLLOCAL ~LValueRefHelper() {
        delete valp;
    }

    DLLLOCAL operator bool() const {
        return valp;
    }

    DLLLOCAL LValueHelper* operator->() {
        return valp;
    }
};

//! Adds the declared type of a variable to its hash from get_local_vars(), for debuggers
/** sets \c "declaredType" to the name of the type if the variable has one, and \c "unassigned" to @ref True if the
    variable has no value but its type requires one, as for a variable that was declared but not assigned
*/
DLLLOCAL void qore_set_local_var_debug_type(QoreHashNode& v, const QoreTypeInfo* typeInfo, ExceptionSink* xsink);

class VarValueBase {
protected:
    DLLLOCAL int checkFinalized(ExceptionSink* xsink) const {
        if (finalized) {
            xsink->raiseException("DESTRUCTOR-ERROR", "illegal variable assignment after second phase of variable "
                "destruction");
            return -1;
        }
        return 0;
    }

public:
    QoreLValueGeneric val;
    const char* id;
    const void* local_var;
    // declaration order for proper cleanup ordering (issue #5168)
    uint64_t decl_order = 0;
    int frame_marker_id = -1;  // frame count value at time of pushFrameBoundary(), -1 if not a marker
    bool finalized : 1;
    bool frame_boundary : 1;
    bool block_cleared : 1;  // set by del() when block-scoped var is cleared at block exit
    //! an internal temporary of the runtime, such as the variable of a ReferenceArgumentHelper, which is not a
    //! variable of the code whose frame it is in, so frames of local variables do not list it
    bool hidden : 1;

    DLLLOCAL VarValueBase(const char* n_id, valtype_t t = QV_Node) : val(t), id(n_id), local_var(nullptr), finalized(false), frame_boundary(false), block_cleared(false), hidden(false) {
    }

    DLLLOCAL VarValueBase(const char* n_id, const QoreTypeInfo* varTypeInfo) : val(varTypeInfo), id(n_id), local_var(nullptr), finalized(false), frame_boundary(false), block_cleared(false), hidden(false) {
    }

    DLLLOCAL VarValueBase() : val(QV_Bool), id(nullptr), local_var(nullptr), finalized(false), frame_boundary(false), block_cleared(false), hidden(false) {
    }

    DLLLOCAL void setDeclOrder(uint64_t order) {
        decl_order = order;
    }

    DLLLOCAL uint64_t getDeclOrder() const {
        return decl_order;
    }

    DLLLOCAL void setFrameBoundary() {
        assert(!frame_boundary);
        frame_boundary = true;
    }

    DLLLOCAL void del(ExceptionSink* xsink) {
        // Discarding the value can re-enter deref() and delete this CVV for
        // self-capturing closures, so do not touch members after discard().
        block_cleared = true;
        if (val.static_assignment) {
            // static_assignment variables (e.g. "self") have borrowed references
            // that must not be decremented; use unassignIgnore() to clear safely
            val.unassignIgnore();
        } else {
            val.removeValue(true).discard(xsink);
        }
    }

    DLLLOCAL bool isRef() const {
        return val.getType() == NT_REFERENCE;
    }

    //! Returns true if the variable holds a weak reference to an object
    DLLLOCAL bool isWeakObjectRef() const {
        return val.getType() == NT_WEAKREF;
    }

    DLLLOCAL QoreValue finalize() {
        if (finalized)
            return QoreValue();

        finalized = true;

        // a borrowed value (the self of a method frame, see instantiateSelf()) is released as uninstantiateSelf()
        // releases it, without a dereference: a frame is finalized without being unwound when its thread does not
        // exist any more, as a thread of the parent in a child process created with fork() (issue #6443)
        if (val.static_assignment) {
            val.unassignIgnore();
            return QoreValue();
        }
        return val.removeValue(true);
    }
};

class LocalVarValue : public VarValueBase {
private:
    struct TypeSubstitutionCache {
        const QoreTypeInfo* inputTypeInfo = nullptr;
        const QoreTypeInfo* inputRefTypeInfo = nullptr;
        const QoreTypeInfo* receiverTypeInfo = nullptr;
        const UserSignature* typeParamOwner = nullptr;
        type_vec_t typeParamArgs;
        const QoreTypeInfo* resolvedTypeInfo = nullptr;
        const QoreTypeInfo* resolvedRefTypeInfo = nullptr;

        DLLLOCAL bool matches(const QoreTypeInfo* typeInfo, const QoreTypeInfo* refTypeInfo,
                const QoreTypeInfo* receiverTypeInfo, const QoreTypeParamInstantiation* typeParamInst) const;
        DLLLOCAL void set(const QoreTypeInfo* typeInfo, const QoreTypeInfo* refTypeInfo,
                const QoreTypeInfo* receiverTypeInfo, const QoreTypeParamInstantiation* typeParamInst,
                const QoreTypeInfo* resolvedTypeInfo, const QoreTypeInfo* resolvedRefTypeInfo);
    };

    mutable std::unique_ptr<TypeSubstitutionCache> type_substitution_cache;

public:
    DLLLOCAL void set(const char* n_id, const void* n_local_var, const QoreTypeInfo* varTypeInfo, QoreValue nval, bool assign,
            bool static_assignment) {
        setInline(n_id, n_local_var, varTypeInfo, nval, assign, static_assignment);
    }

    //! set(), inlined explicitly: for the locals that the AST interpreter instantiates on each entry of a block
    //! (LocalVar::instantiateBlockLocal()), on a hot path that GCC stops inlining set() into when the unit has less
    //! inline room (tools/hot-inlining.txt, qore#6494, qore#8470)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void setInline(const char* n_id, const void* n_local_var,
            const QoreTypeInfo* varTypeInfo, QoreValue nval, bool assign, bool static_assignment) {
        //printd(5, "LocalVarValue::set() this: %p id: '%s' type: '%s' code: %d static_assignment: %d\n", this, n_id,
        //    QoreTypeInfo::getName(typeInfo), nval.getType(), static_assignment);
        assert(!finalized);

        // If this LocalVarValue is being reused (same memory location for a different variable),
        // we need to clear the old state first. The ThreadLocalVariableData stack reuses memory
        // locations when variables go out of scope, but the LocalVarValue object retains the
        // old variable's state. We reset the val member to a clean state before reusing it.
        // This happens due to the stack-based allocation strategy in ThreadLocalVariableData,
        // where instantiate() returns &curr->var[curr->pos++] and variables are recycled
        // when uninstantiate() decrements pos.
        if (id) {
            // Clean up stale state from slot reuse.
            // Handle static_assignment (e.g. from instantiateSelf) by using
            // reset_to_empty() which avoids the removeValue() assertion.
            if (val.assigned) {
                if (val.static_assignment) {
                    val.reset_to_empty();
                } else {
                    QoreValue old_val = val.removeValue(true);
                    old_val.discard(nullptr);
                    val.reset_to_empty();
                }
            } else {
                val.reset_to_empty();
            }
        }

        id = n_id;
        local_var = n_local_var;
        type_substitution_cache.reset();
        block_cleared = false;
        hidden = false;

        // try to set an optimized value type for the value holder if possible
        val.set(varTypeInfo);

        // no exception is possible here as there was no previous value
        // also since only basic value types could be returned, no exceptions can occur with the value passed either
        if (assign) {
            discard(val.assignAssumeInitial(nval, static_assignment), nullptr);
        } else {
            assert(!val.assigned);
            assert(!nval);
        }
    }

    DLLLOCAL void uninstantiate(ExceptionSink* xsink) {
        del(xsink);
    }

    DLLLOCAL void uninstantiateSelf() {
        val.unassignIgnore();
    }

    //! removes the value and returns it for the caller to release, as del() releases it
    /** @return the value; no value if there is none or if it is borrowed (a static assignment)
    */
    DLLLOCAL QoreValue removeForUninstantiate() {
        if (val.static_assignment) {
            val.unassignIgnore();
            return QoreValue();
        }
        return val.removeValue(true);
    }

    //! takes the variable of another entry of the stack, with its value as it is (see QoreLValue::moveValueTo())
    /** For an entry that is removed below the top of the stack (ThreadLocalVariableData::uninstantiateBelowTop()):
        this entry has no value before, and \a other has none afterwards
    */
    DLLLOCAL void takeEntry(LocalVarValue& other) {
        assert(!val.assigned);
        assert(!frame_boundary && !other.frame_boundary);
        other.val.moveValueTo(val);
        other.val.reset_to_empty();
        id = other.id;
        local_var = other.local_var;
        decl_order = other.decl_order;
        frame_marker_id = other.frame_marker_id;
        finalized = other.finalized;
        block_cleared = other.block_cleared;
        hidden = other.hidden;
        type_substitution_cache = std::move(other.type_substitution_cache);
    }

    DLLLOCAL int getLValue(LValueHelper& lvh, bool for_remove, const QoreTypeInfo* typeInfo,
            const QoreTypeInfo* refTypeInfo) const;
    DLLLOCAL void resolveLValueTypeInfo(const QoreTypeInfo*& typeInfo, const QoreTypeInfo*& refTypeInfo,
            bool typeInfoNeedsSubstitution, bool refTypeInfoNeedsSubstitution) const;
    DLLLOCAL void remove(LValueRemoveHelper& lvrh, const QoreTypeInfo* typeInfo);

    DLLLOCAL void syncValue(QoreValue nval, ExceptionSink* xsink) {
        if (checkFinalized(xsink)) {
            nval.discard(xsink);
            return;
        }
        discard(val.assign(nval), xsink);
        block_cleared = false;
    }

    DLLLOCAL QoreValue eval(bool& needs_deref, ExceptionSink* xsink) const {
        //printd(5, "LocalVarValue::eval() this: %p '%s' type: %d '%s'\n", this, id, val.getType(),
        //    val.getTypeName());
        if (val.getType() == NT_REFERENCE) {
            return qore_local_reference_eval(*val.get<ReferenceNode>(), needs_deref, xsink);
        }

        if (val.getType() == NT_WEAKREF) {
            needs_deref = false;
            QoreObject* obj = val.get<WeakReferenceNode>()->get();
            qore_mark_weak_object_borrow(obj);
            return obj;
        }

        if (val.getType() == NT_WEAKREF_HASH) {
            // a new reference, or a new empty hash if the hash was freed (qore#7198)
            needs_deref = true;
            return val.get<WeakHashReferenceNode>()->lock();
        }

        if (val.getType() == NT_WEAKREF_LIST) {
            // a new reference, or a new empty list if the list was freed (qore#7198)
            needs_deref = true;
            return val.get<WeakListReferenceNode>()->lock();
        }

        return val.getReferencedValue(needs_deref);
    }

    DLLLOCAL QoreValue eval(ExceptionSink* xsink) const {
        if (val.getType() == NT_REFERENCE) {
            ReferenceNode* ref = const_cast<ReferenceNode*>(val.get<ReferenceNode>());
            LocalRefHelper<LocalVarValue> helper(this, *ref, xsink);
            if (!helper)
                return QoreValue();

            ValueEvalOptimizedRefHolder erh(lvalue_ref::get(ref)->vexp, xsink);
            if (*xsink) {
                return QoreValue();
            }
            ValueHolder rv(erh.takeReferencedValue(), xsink);
            return rv && rv->needsEval() ? rv->eval(xsink) : rv.release();
        }

        if (val.getType() == NT_WEAKREF) {
            return val.get<WeakReferenceNode>()->get()->refSelf();
        }

        if (val.getType() == NT_WEAKREF_HASH) {
            return val.get<WeakHashReferenceNode>()->lock();
        }

        if (val.getType() == NT_WEAKREF_LIST) {
            return val.get<WeakListReferenceNode>()->lock();
        }

        return val.getReferencedValue();
    }
};

struct ClosureVarValue : public VarValueBase, public RObject {
    //! A closure-bound variable is never part of a closed region: its frame can write it without a scan
    DLLLOCAL virtual bool canBeInRegion() const override {
        return false;
    }

public:
    // the type restriction for the lvalue and its reference target; a closure outlives its frame and can outlive
    // its Program, so they hold references to mortal derived types, which can be substituted at run time (issue
    // #6419)
    QoreTypeRefSlot typeInfo; // type restriction for lvalue
    QoreTypeRefSlot refTypeInfo;
    // reference count; access serialized with rlck from RObject
    mutable std::atomic_int references;
    //! set while the frame that created the variable holds its reference; see frameExclusive()
    std::atomic_bool frame_owned{false};
    bool read_only = false;
    //! set once a closure that holds the variable was registered process-wide (qore#7937); never cleared
    /** A write to the variable by code of the thread that holds its write lock is then checked by the registered-object
        rule (see ClosureVarValue::getLValue()), as the write of a member of a registered object is (qore#7882): a
        closure that a registration keeps shares its captured variables with the code that created it and with the
        closures that code kept, and that code could otherwise store a new value, such as a callback, that the
        registered closure then runs with.  The flag is set before the variable's value is read by the walk of the
        registration, and a writer reads it again with the lock held, so a write that the walk did not see is checked.
    */
    std::atomic_bool registered{false};
#ifdef DEBUG
    //! the variable's own copy of its name, for the debug hooks that select a variable by name; see getName()
    std::string dbg_name;
#endif

    DLLLOCAL ClosureVarValue(const char* n_id, const QoreTypeInfo* varTypeInfo, QoreValue& nval, bool assign,
            bool n_read_only = false) : ClosureVarValue(n_id, varTypeInfo,
                QoreTypeInfo::getReferenceTarget(varTypeInfo), nval, assign, n_read_only) {
    }

    //! The LocalVar already records the reference target; do not look it up again for every invocation.
    DLLLOCAL ClosureVarValue(const char* n_id, const QoreTypeInfo* varTypeInfo, const QoreTypeInfo* refTypeInfo,
            QoreValue& nval, bool assign, bool n_read_only) : VarValueBase(n_id, varTypeInfo), RObject(references),
            typeInfo(varTypeInfo), refTypeInfo(refTypeInfo), references(1), read_only(n_read_only)
#ifdef DEBUG
            // copied before the value is taken: if the copy fails, the value stays the caller's
            , dbg_name(n_id ? n_id : "")
#endif
            {
        //printd(5, "ClosureVarValue::ClosureVarValue() this: %p refs: 0 -> 1 val: %s\n", this, val.getTypeName());
        val.setClosure();

        // try to set an optimized value type for the value holder if possible
        val.set(varTypeInfo);

        //printd(5, "ClosureVarValue::ClosureVarValue() this: %p pgm: %p val: %s\n", this, getProgram(), nval.getTypeName());
        // also since only basic value types could be returned, no exceptions can occur with the value passed either
        if (assign)
            discard(val.assignAssumeInitial(nval), nullptr);
#ifdef DEBUG
        else
            assert(!val.assigned);
#endif
    }

    DLLLOCAL virtual ~ClosureVarValue() {
        //printd(5, "ClosureVarValue::~ClosureVarValue() this: %p\n", this);
    }

    DLLLOCAL void ref() const;

    //! Releases a reference to the variable
    /** @param xsink for Qore-language exceptions
        @param real true if the reference released is the real reference that the frame that created the variable
        holds; see ThreadClosureVariableStack::instantiate() and design/closure-bound-locals.md

        The dereference that releases the frame's real reference makes the recursive-reference scan deferred while
        the frame held the variable, if other references remain.

        Kept noinline so LocalVar::uninstantiate() tail-calls it on the closure_use branch without spilling
        callee-saved registers on the hot non-closure path; its slow path is split out of line into derefSlow()
        (qore#9629).
    */
    DLLLOCAL QORE_INTERN_NOINLINE void deref(ExceptionSink* xsink, bool real = false);

    //! Slow path of deref() once tryFastDeref() declines (qore#9629); split out of line so the lock-free fast path
    //! has no stack frame, canary, callee-saved spills, or retry-list guard overhead
    DLLLOCAL QORE_INTERN_NOINLINE void derefSlow(ExceptionSink* xsink, bool real, int fast);

    //! Deletes a variable in a valid recursive set and rechecks the set's other members; see deref() and RSetOrphans
    /** A function of its own, so that the deletion of a variable outside a valid set runs the instructions that it
        ran before (qore#9077).
    */
    DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD void deleteInValidSet(ExceptionSink* xsink, int ref_copy,
            RSetDerefHelper& cycle_cleanup);

    //! Returns true if only the frame that created the variable can use it
    /** Code other than that frame reaches a closure-bound variable only through something that holds a reference
        to it: a reference to the variable (\c "\\var"), a closure that captured it, or the closure-variable stack of
        a thread that runs such a closure.  The frame that created the variable holds a reference too, until the
        variable goes out of scope.  So while that frame holds the only reference, no other thread can reach the
        variable and nothing on the heap refers to it: its value is read and written like that of a plain local
        variable, without the lock, and a change to its value cannot close a cycle through it, so no
        recursive-reference scan is needed either.

        The count is read first, with acquire ordering: references are released with release ordering, so when the
        count reads one, everything the holders of the released references did with the variable happened before
        this, including the frame clearing \c frame_owned before it releases its own reference.  A variable in a
        recursive set is excluded: the collector can take a temporary reference to a member of a set that it finds
        through the set rather than through a reference, and scan it.

        A deferred scan does not exclude the variable.  The frame's reference is a real reference (rrefs is one
        while \c frame_owned is set), and a scan deferred while a real reference is held is handed only to the
        dereference that releases the last real one (RObject::deref()); no other dereference reads the value for
        it.  The scan is made when the frame releases the variable, if anything else holds it by then.

        See design/closure-bound-locals.md.
    */
    DLLLOCAL bool frameExclusive() const {
        return references.load(std::memory_order_acquire) == 1
            && frame_owned.load(std::memory_order_relaxed)
            && !rset.load(std::memory_order_acquire)
            && !registered.load(std::memory_order_relaxed);
    }

    //! Returns true if a closure that holds the variable was registered process-wide (qore#7937)
    DLLLOCAL bool isRegistered() const {
        return registered.load(std::memory_order_acquire);
    }

    //! The variable whose write the current thread is walking the new value of, with its lock held (qore#7937)
    /** The walk of the new value of a write by code that no sandbox governs reads the variables that the closures in
        it captured; the value of this one is the new value that the walk reads, so it is not read again (a closure
        in the new value that captured the variable is no obstacle)
    */
    DLLLOCAL static const ClosureVarValue*& writeWalkCell() {
        static thread_local const ClosureVarValue* cell = nullptr;
        return cell;
    }

    //! Marks the variable as held by a registered closure; takes no lock (qore#7937)
    /** Called by the walks of a registration before they read the variable's value; see \c registered
    */
    DLLLOCAL void setRegistered() const {
        const_cast<ClosureVarValue*>(this)->registered.store(true, std::memory_order_release);
    }

    //! Evaluates the variable, returning the target of a weak reference to an object without a reference of its own
    /** @param weak set to true if the variable holds a weak reference to an object, in which case the value returned
        is the object, borrowed from the variable; otherwise the value returned is referenced for the caller, also the
        list or hash of a weak reference, which is never read without a reference of its own (qore#7198)
        @param pin if true, an object borrowed from a weak reference is returned with a weak reference of its own
        (QoreObject::tRef()), taken under the lock, so that another thread that assigns the variable cannot free it
        before the caller pins it; the caller releases it with QoreObject::tDeref() (qore#9249)

        The type of the value is read under the lock, since other threads can change the variable.
    */
    DLLLOCAL QoreValue evalWeakBorrowed(bool& weak, ExceptionSink* xsink, bool pin = false) const {
        {
            QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
            switch (val.getType()) {
                case NT_WEAKREF: {
                    weak = true;
                    QoreObject* obj = val.get<WeakReferenceNode>()->get();
                    if (pin && obj) {
                        obj->tRef();
                    }
                    return obj;
                }
                default:
                    break;
            }
        }
        weak = false;
        return eval(xsink);
    }

    //! Returns a new reference to the reference that the variable holds, or nullptr if it holds none
    DLLLOCAL ReferenceNode* getHeldReference() const {
        QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
        if (val.getType() != NT_REFERENCE) {
            return nullptr;
        }
        return val.get<ReferenceNode>()->refRefSelf();
    }

    //! Reads the variable's value if it is an int, under the variable's lock, as its read at run time takes it
    /** For the call-reference entries of closures, which read the captured values of a closure when it is called
        (qore#5578; see qore_rt_call_ref_closure_t() in JITRuntime.cpp); no reference is evaluated and no user code
        runs

        @param result set to the value only if the variable holds an int
        @return false if the variable holds no value, a reference or a value of another type
    */
    DLLLOCAL bool tryReadNativeInt(int64_t& result) const {
        QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
        if (!val.assigned || val.getType() != NT_INT) {
            return false;
        }
        result = val.getAsBigInt();
        return true;
    }

    //! Reads the variable's value if it is a float; see tryReadNativeInt()
    DLLLOCAL bool tryReadNativeFloat(double& result) const {
        QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
        if (!val.assigned || val.getType() != NT_FLOAT) {
            return false;
        }
        result = val.getAsFloat();
        return true;
    }

    //! Reads the variable's value if it is a bool; see tryReadNativeInt()
    DLLLOCAL bool tryReadNativeBool(bool& result) const {
        QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
        if (!val.assigned || val.getType() != NT_BOOLEAN) {
            return false;
        }
        result = val.getAsBool();
        return true;
    }

    DLLLOCAL const void* getLValueId() const;

    // returns true if the value could contain an object or a closure
    DLLLOCAL virtual bool needsScan(bool scan_now) override {
        return QoreTypeInfo::needsScan(typeInfo);
    }

    DLLLOCAL virtual bool scanMembers(RSetHelper& rsh) override;

    DLLLOCAL int getLValue(LValueHelper& lvh, bool for_remove, bool initial_assignment = false) const;
    DLLLOCAL void remove(LValueRemoveHelper& lvrh);

    DLLLOCAL bool isReadOnly() const {
        return read_only;
    }

    DLLLOCAL ClosureVarValue* refSelf() const {
        ref();
        return const_cast<ClosureVarValue*>(this);
    }

    // sets the current variable to finalized, sets the value to 0, and returns the value held (for dereferencing outside the lock)
    DLLLOCAL QoreValue finalize() {
        QoreSafeVarRWWriteLocker sl(rml);
        return VarValueBase::finalize();
    }

    //! Lends a real reference from the creating frame to the object the variable holds; see ThreadClosureVariableStack
    /** Called before any other code can see the variable.
    */
    DLLLOCAL void lendFrameReference() {
        val.lendRealReference();
    }

    //! Ends lendFrameReference() when the creating frame releases the variable
    /** The real reference on the object held is removed after the variable's lock is released; see
        QoreLValue::revokeRealReference().  A scan the object deferred is made by its next dereference, or by the scan
        made from the variable when the frame releases its real reference to it.
    */
    DLLLOCAL void revokeFrameReference(ExceptionSink* xsink);

    //! Clears the variable's value under the write lock
    /** Unlike finalize(), this does not set the finalized flag — it just clears the value.
        Used at block scope exit to trigger timely destruction without popping the cvstack.
        The value is removed under the write lock but discarded OUTSIDE the lock to prevent
        self-deadlock when a closure's cvec references this same CVV (the deref path tries
        to acquire a read lock for DGC scanning).
    */
    DLLLOCAL void clearValue(ExceptionSink* xsink) {
        QoreValue v;
        {
            QoreSafeVarRWWriteLocker sl(rml, !frameExclusive());
            v = val.removeValue(true);
        }
        v.discard(xsink);
    }

    DLLLOCAL QoreValue eval(bool& needs_deref, ExceptionSink* xsink) const {
        QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
        if (val.getType() == NT_REFERENCE) {
            ReferenceHolder<ReferenceNode> ref(val.get<ReferenceNode>()->refRefSelf(), xsink);
            sl.release();
            LocalRefHelper<ClosureVarValue> helper(this, **ref, xsink);
            if (!helper) {
                return QoreValue();
            }
            ValueEvalOptimizedRefHolder erh(lvalue_ref::get(*ref)->vexp, xsink);
            if (*xsink) {
                return QoreValue();
            }
            QoreValue rv = erh.takeValue(needs_deref);
            if (rv.needsEval()) {
                bool ref_needs_deref = needs_deref;
                bool eval_needs_deref = true;
                QoreValue resolved = rv.eval(eval_needs_deref, xsink);
                if (ref_needs_deref) {
                    rv.discard(xsink);
                }
                needs_deref = eval_needs_deref;
                return *xsink ? QoreValue() : resolved;
            }
            return rv;
        }

        if (val.getType() == NT_WEAKREF) {
            needs_deref = false;
            QoreObject* obj = val.get<WeakReferenceNode>()->get();
            qore_mark_weak_object_borrow(obj);
            return obj;
        }

        if (val.getType() == NT_WEAKREF_HASH) {
            // a new reference, or a new empty hash if the hash was freed (qore#7198)
            needs_deref = true;
            return val.get<WeakHashReferenceNode>()->lock();
        }

        if (val.getType() == NT_WEAKREF_LIST) {
            // a new reference, or a new empty list if the list was freed (qore#7198)
            needs_deref = true;
            return val.get<WeakListReferenceNode>()->lock();
        }

        return val.getReferencedValue();
    }

    DLLLOCAL QoreValue eval(ExceptionSink* xsink) const {
        QoreSafeVarRWReadLocker sl(rml, !frameExclusive());
        if (val.getType() == NT_REFERENCE) {
            ReferenceHolder<ReferenceNode> ref(val.get<ReferenceNode>()->refRefSelf(), xsink);
            sl.release();
            LocalRefHelper<ClosureVarValue> helper(this, **ref, xsink);
            if (!helper) {
                return QoreValue();
            }
            ValueEvalOptimizedRefHolder erh(lvalue_ref::get(*ref)->vexp, xsink);
            if (*xsink) {
                return QoreValue();
            }
            ValueHolder rv(erh.takeReferencedValue(), xsink);
            return rv && rv->needsEval() ? rv->eval(xsink) : rv.release();
        }

        if (val.getType() == NT_WEAKREF) {
            return val.get<WeakReferenceNode>()->get()->refSelf();
        }

        if (val.getType() == NT_WEAKREF_HASH) {
            return val.get<WeakHashReferenceNode>()->lock();
        }

        if (val.getType() == NT_WEAKREF_LIST) {
            return val.get<WeakListReferenceNode>()->lock();
        }

        return val.getReferencedValue();
    }

    DLLLOCAL AbstractQoreNode* getReference(const QoreProgramLocation* loc, const char* name, const void*& lvalue_id);

    // deletes the object itself
    DLLLOCAL virtual void deleteObject() override {
        delete this;
    }

#ifdef DEBUG
    //! debug-only hook run by deref() after a rescan and before the scan releases the references it held
    /** Tests use it to release a reference that another thread would release at that moment; see
        ut_closure_var_deref_rescan_reentry() in lib/ql_debug.cpp.
    */
    typedef void (*dbg_after_rescan_t)(ClosureVarValue* cvv, ExceptionSink* xsink);
    DLLLOCAL static std::atomic<dbg_after_rescan_t> dbg_after_rescan;
#endif

    //! the value of a variable collected with its recursive set, taken when the collection was checked; see
    //! takeCollectedValue()
    QoreValue collected_value;
    //! true once takeCollectedValue() has taken the value, until a deletion has taken it from collected_value
    std::atomic<bool> value_collected{false};

    DLLLOCAL virtual void releaseCycleReference(ExceptionSink* xsink) override {
        deref(xsink);
    }

    //! Releases the value of a variable whose last reference has been released; see RObject::deleteOrDefer()
    /** Releases the weak reference that keeps the variable allocated until its deletion is made.
    */
    DLLLOCAL virtual void deleteNow(ExceptionSink* xsink) override {
        // releasing the value can re-enter deref() for this variable (a closure that captured it), which the weak
        // reference keeps allocated
        if (value_collected.load(std::memory_order_relaxed)
                && value_collected.exchange(false, std::memory_order_acq_rel)) {
            // the value of a variable collected with its recursive set was taken when the collection was checked
            // (takeCollectedValue()); the exchange gives it to one deletion only: the collection's, and the one that
            // the variable's last reference makes, can run at the same time.  The other runs del(), as does the one
            // that the last reference makes later, which releases a value that a closure has assigned to the
            // variable since (through a reference to the closure taken after the decision, #7556): the variable has
            // no reference then, so nothing else uses its value
            QoreValue v = collected_value;
            collected_value = QoreValue();
            v.discard(xsink);
        } else {
            del(xsink);
        }
        tDeref();
    }

    //! takes the value of a variable whose collection with its recursive set has been checked, under its lock
    /** In the same critical section as the check (ClosureVarValue::deref(), qore#7546), so that a thread that still
        reaches the variable (a closure that captured it, called through a weak reference) and reads or writes it under
        its lock finds either the value, with a reference to the variable that made the check abandon the collection,
        or no value; the value is released when the deletion is made (deleteNow()).
    */
    DLLLOCAL void takeCollectedValue() {
        block_cleared = true;
        if (val.static_assignment) {
            // static_assignment variables (e.g. "self") have borrowed references that must not be decremented
            val.unassignIgnore();
        } else {
            collected_value = val.removeValue(true);
        }
        // published after the value, for the deletion that takes it (deleteNow())
        value_collected.store(true, std::memory_order_release);
    }

    //! returns the one name under which the collector reports all closure-bound variables
    /** The collector does not keep the names of variables.  The text has no space, as the columns of the scan
        statistics file are separated by spaces, and cannot be the name of a class.
    */
    DLLLOCAL virtual const char* getName() const override {
        return "<closure-variable>";
    }

#ifdef DEBUG
    //! returns the variable's own copy of its name; see RObject::dbgHookName()
    DLLLOCAL virtual const char* dbgHookName() const override {
        return dbg_name.c_str();
    }
#endif
};

//! The outcome of looking up a local variable's value on the current thread; see LocalVar::tryGetLValue()
enum class LocalVarLValueLookup {
    //! the variable's value was found and bound to the LValueHelper
    Found,
    //! the variable has no value on the current thread: it is not instantiated on the thread's local variable stack
    //! (or, for a closure-bound variable, no container is reachable); no exception is raised
    NotInstantiated,
    //! the lookup failed and an exception was raised
    Error,
};

//! Returns the number of parse scopes on the current thread whose code can run more than once or later than the code
//! after it: loop bodies, the iterated expressions of map, select and fold operators, and on_exit blocks
/** A read of a local variable declared outside such a scope cannot be proven to precede every assignment of the
    variable: the code that assigns it can run before the read, in an earlier iteration or before the block exits,
    although it is parsed after the read (qore#5937).
*/
DLLLOCAL int parse_get_deferred_depth();

//! Returns the next number of the sequence of changes of the assignment state of local variables on the current
//! thread at parse time; see AssignedStateHelper::applyChangesSinceSave()
DLLLOCAL uint64_t parse_next_assignment_seq();

//! Returns the last number of the sequence of changes of the assignment state of local variables on the current
//! thread at parse time
DLLLOCAL uint64_t parse_get_assignment_seq();

//! Returns true if the code being parsed is directly in a deferred scope (see parse_get_deferred_depth()), not in a
//! statement block in it
/** A local variable declared there (in the expression of a map operator, or in the initialization of a for statement,
    for example) is not created anew when the code of the scope runs again: it keeps its value, as one declared before
    the scope does, unlike one declared in a statement block in the scope, which the block instantiates each time.
*/
DLLLOCAL bool parse_in_deferred_expression();

//! Returns the deferred depth of a local variable declared in the code being parsed; see LocalVar::getDeclDeferredDepth()
DLLLOCAL int parse_get_decl_deferred_depth();

//! Returns the catch-block nesting depth of the code being parsed (qore#10455)
DLLLOCAL int parse_get_catch_depth();

//! Enters a catch block scope that counts in parse_get_catch_depth() while it is in scope (qore#10455)
class ParseCatchScopeHelper {
public:
    DLLLOCAL ParseCatchScopeHelper();
    DLLLOCAL ~ParseCatchScopeHelper();

    ParseCatchScopeHelper(const ParseCatchScopeHelper&) = delete;
    ParseCatchScopeHelper& operator=(const ParseCatchScopeHelper&) = delete;
};

class ParseContinueStateHelper;

//! Enters a parse scope that counts in parse_get_deferred_depth() while it is in scope
/** The continue statements parsed in the scope belong to no do statement around it; see ParseContinueStateHelper
*/
class ParseDeferredScopeHelper {
public:
    DLLLOCAL ParseDeferredScopeHelper();
    DLLLOCAL ~ParseDeferredScopeHelper();

    ParseDeferredScopeHelper(const ParseDeferredScopeHelper&) = delete;
    ParseDeferredScopeHelper& operator=(const ParseDeferredScopeHelper&) = delete;

private:
    bool old_in_expression;
    //! the do statement whose body is parsed around the scope
    ParseContinueStateHelper* old_continue_state;
};

//! Parses a statement block: the local variables declared in it are created anew each time it runs, and the effects of
//! its on_exit, on_success and on_error blocks are applied to the assignment state when its parse ends (qore#5937)
/** The helpers of the blocks being parsed on a thread form a stack through their own members, which the thread refers
    to with a pointer: the thread has no object with a destructor for them, as code can parse while the static objects
    of the process are destroyed after the thread-local objects of the thread that calls exit() (qore#8424)
*/
class ParseStatementBlockScopeHelper {
public:
    DLLLOCAL ParseStatementBlockScopeHelper();
    DLLLOCAL ~ParseStatementBlockScopeHelper();

    ParseStatementBlockScopeHelper(const ParseStatementBlockScopeHelper&) = delete;
    ParseStatementBlockScopeHelper& operator=(const ParseStatementBlockScopeHelper&) = delete;

    //! records the effect of an on_exit, on_success or on_error block of the block on a local variable
    DLLLOCAL void addExitEffect(LocalVar* lvar, bool assigned, bool cleared) {
        exit_effects.push_back({lvar, assigned, cleared});
    }

private:
    //! the effect of an on_exit, on_success or on_error block on a local variable
    struct exit_effect_t {
        LocalVar* lvar;
        bool assigned;
        bool cleared;
    };
    //! the effects of the on_exit, on_success and on_error blocks of the block
    std::vector<exit_effect_t> exit_effects;
    //! the helper of the enclosing block being parsed on the thread, if any
    ParseStatementBlockScopeHelper* prev;
    bool old_in_expression;
};

//! Records the effect of an on_exit, on_success or on_error block on a local variable, which applies when the block
//! that contains the statement exits; see ParseStatementBlockScopeHelper
/** @param lvar the variable
    @param assigned true if the block may assign the variable
    @param cleared true if the block may clear the variable with \c delete or \c remove
*/
DLLLOCAL void parse_add_block_exit_effect(LocalVar* lvar, bool assigned, bool cleared);

// now shared between parent and child Program objects for top-level local variables with global scope
class LocalVar {
public:
    DLLLOCAL LocalVar(const char* n_name, const QoreTypeInfo* ti) : name(n_name), decl_seq(getNextDeclarationSeq()),
            decl_deferred_depth(parse_get_decl_deferred_depth()), decl_catch_depth(parse_get_catch_depth()) {
        const QoreTypeInfo* base_ti;
        no_narrowing = isNoNarrowMarkerType(ti, base_ti);
        is_auto_type = isAutoTypeInfo(base_ti);
        typeInfo = base_ti;
        refTypeInfo = QoreTypeInfo::getReferenceTarget(base_ti);
        updateTypeSubstitutionFlags();
    }

    DLLLOCAL LocalVar(const LocalVar& old) : name(old.name), decl_seq(old.decl_seq),
            decl_deferred_depth(old.decl_deferred_depth), decl_catch_depth(old.decl_catch_depth),
            parse_assign_seq(old.parse_assign_seq),
            parse_clear_seq(old.parse_clear_seq), closure_use(old.closure_use),
            parse_assigned(old.parse_assigned), parse_may_be_assigned(old.parse_may_be_assigned), is_self(old.is_self), is_top_level(old.is_top_level),
            top_level_committed(old.top_level_committed),
            is_auto_type(old.is_auto_type), no_narrowing(old.no_narrowing),
            narrowed_lvalue_dropped(old.narrowed_lvalue_dropped), read_only(old.read_only),
            weak_assigned(old.weak_assigned), ever_deleted(old.ever_deleted), initial_value(old.initial_value),
            typeInfo(old.typeInfo), refTypeInfo(old.refTypeInfo),
            narrowedTypeInfo((old.is_top_level || old.closure_use) ? nullptr : old.narrowedTypeInfo), type_info_needs_substitution(old.type_info_needs_substitution),
            ref_type_info_needs_substitution(old.ref_type_info_needs_substitution),
            aot_native_storage(old.aot_native_storage.load(std::memory_order_relaxed)) {
    }

    DLLLOCAL ~LocalVar() {
    }

    //! LocalVar::getAOTNativeStorage() flag: the AOT-compiled function that declares the variable keeps it in native
    //! storage and does not read it again from the stack of local variables, so a value set there is not seen
    static constexpr uint8_t AOT_NATIVE_STORAGE = 1;
    //! LocalVar::getAOTNativeStorage() flag: that function also assigns the variable in native storage only, so the
    //! value on the stack of local variables is not the value of the variable
    static constexpr uint8_t AOT_NATIVE_WRITES = 2;

    //! LocalVar::setStoresChecked(): no function that uses the variable has been classified
    static constexpr uint8_t STORES_UNKNOWN = 0;
    //! LocalVar::setStoresChecked(): every store checks the value
    static constexpr uint8_t STORES_CHECKED = 1;
    //! LocalVar::setStoresChecked(): at least one store does not check the value, or is not known to
    static constexpr uint8_t STORES_UNCHECKED = 2;

    //! Records if every store to the variable in a compiled function checks the value against the declared type
    /** Set by qore_ir_classify_local_stores() for each function lowered that uses the variable, before any code is
        generated for it.  A store that does not check the value in one function counts for all.
    */
    DLLLOCAL void setStoresChecked(bool checked) {
        if (!checked) {
            stores_checked.store(STORES_UNCHECKED, std::memory_order_relaxed);
            return;
        }
        uint8_t expected = STORES_UNKNOWN;
        stores_checked.compare_exchange_strong(expected, STORES_CHECKED, std::memory_order_relaxed);
    }

    //! Returns true if every store to the variable checks the value; false if that is not known
    DLLLOCAL bool storesChecked() const {
        return stores_checked.load(std::memory_order_relaxed) == STORES_CHECKED;
    }

    //! Returns true if the value of the variable is known to have the type that the compiler gives a read of it
    /** Every store checks the value against the declared type.  The type of a read of a variable declared \c auto,
        \c hash<auto> or \c list<auto> (also with \c *) is narrowed to that of the value assigned last, which a store
        does not check and an operation such as push does not keep, so it is not known for such a variable.
    */
    DLLLOCAL bool hasKnownValueType() const {
        return storesChecked() && !isAutoType();
    }

    //! Records how the AOT-compiled function that declares the variable keeps it in native storage (issue #5890)
    /** Set when the AOT context of the function is built, from the flags of its local slot record, before the
        function runs; read by get_local_vars() and set_local_var_value() only (see
        ThreadLocalVariableData::getLocalVars()), so that a call costs nothing for it

        @param flags a combination of AOT_NATIVE_STORAGE and AOT_NATIVE_WRITES
    */
    DLLLOCAL void setAOTNativeStorage(uint8_t flags) {
        aot_native_storage.fetch_or(flags, std::memory_order_relaxed);
    }

    //! Returns how the AOT-compiled function that declares the variable keeps it in native storage; see
    //! setAOTNativeStorage()
    DLLLOCAL uint8_t getAOTNativeStorage() const {
        return aot_native_storage.load(std::memory_order_relaxed);
    }

    DLLLOCAL void parseAssigned() {
        if (!parse_assigned) {
            parse_assigned = true;
        }
        parseMayBeAssigned();
    }

    //! Records that the variable may have a value from here on: it is the root of an lvalue that code changes, or
    //! the state of a branch in which it may have been assigned is merged
    DLLLOCAL void parseMayBeAssigned() {
        if (!parse_may_be_assigned) {
            parse_may_be_assigned = true;
        }
        parse_assign_seq = parse_next_assignment_seq();
    }

    //! Records that the variable has no value on any path from here on: it is the operand of \c delete or
    //! \c remove
    DLLLOCAL void parseCleared() {
        parseUnassigned();
        if (parse_may_be_assigned) {
            parse_may_be_assigned = false;
        }
        parse_clear_seq = parse_next_assignment_seq();
    }

    //! Returns true if the variable may have been assigned after the given point of the sequence of changes of the
    //! assignment state; see parse_get_assignment_seq()
    DLLLOCAL bool parseAssignedSince(uint64_t seq) const {
        return parse_assign_seq > seq;
    }

    //! Returns true if the variable was the operand of \c delete or \c remove after the given point of the sequence
    //! of changes of the assignment state; see parse_get_assignment_seq()
    DLLLOCAL bool parseClearedSince(uint64_t seq) const {
        return parse_clear_seq > seq;
    }

    //! Sets the flow-sensitive assignment state; used to restore and merge the state of branches
    DLLLOCAL void parseSetAssignedState(bool assigned, bool may_be_assigned) {
        if (parse_assigned != assigned) {
            parse_assigned = assigned;
        }
        if (parse_may_be_assigned != may_be_assigned) {
            parse_may_be_assigned = may_be_assigned;
        }
    }

    //! Returns true if an assignment of the variable can have run on some path to the code being parsed
    /** Unlike isAssigned(), which is true when the variable is assigned on every path, this is false only when no
        path assigns it: from its declaration, or from a \c delete or \c remove of the variable that every path
        passes.
    */
    DLLLOCAL bool mayBeAssigned() const {
        return parse_may_be_assigned;
    }

    //! Returns the value of parse_get_deferred_depth() when the variable was declared
    DLLLOCAL int getDeclDeferredDepth() const {
        return decl_deferred_depth;
    }

    //! Returns the value of parse_get_catch_depth() when the variable was declared (qore#10455)
    DLLLOCAL int getDeclCatchDepth() const {
        return decl_catch_depth;
    }

    DLLLOCAL void parseUnassigned() {
        if (parse_assigned) {
            parse_assigned = false;
        }
    }

    DLLLOCAL bool isAssigned() const {
        return parse_assigned;
    }

    //! Records that the variable itself is the operand of \c delete or \c remove, which leaves it without a value
    /** Unlike the flow-sensitive \c parse_assigned, this is never reset: the parse is a single forward pass, so a
        \c delete or \c remove later in a loop body leaves the variable without a value at a read earlier in the
        body, in the next iteration, while the read is parsed as definitely assigned (qore#5665)
    */
    DLLLOCAL void parseDeleted() {
        ever_deleted = true;
    }

    //! Returns true if the variable itself is the operand of a \c delete or \c remove anywhere in its scope
    DLLLOCAL bool everDeleted() const {
        return ever_deleted;
    }

    //! Records that the variable is a parameter, or that the statement that declares it assigns it a value with =
    /** Unlike the state of parseAssigned(), which operators that change a variable set as well although they can leave
        it without a value (trim, pop, ...), this tells that the variable has a value from its declaration on, if its
        type takes no absent value and it is never deleted (qore#9903)
    */
    DLLLOCAL void parseInitialValue() {
        initial_value = true;
    }

    //! Returns true if the variable is a parameter or is declared with an initial value; see parseInitialValue()
    DLLLOCAL bool hasInitialValue() const {
        return initial_value;
    }

    //! Records that the variable is assigned with the weak (:=) or the opaque (@=) assignment operator
    /** Such a variable can hold a weak or an opaque reference, which a read gives as its target, but which an operator
        that changes the variable (+=, ++, ...) sees as it is held, as the AST interpreter's lvalue does.  (The storage
        of the variable, QoreLValue, holds the target of an opaque reference as an ordinary value.)  IR lowering
        therefore changes such a variable through its lvalue; the parse of an assignment anywhere in the code records
        it, so lowering knows it before it lowers the code that changes the variable.
    */
    DLLLOCAL void parseWeakAssigned() {
        weak_assigned = true;
    }

    //! Returns whether the variable is assigned with the weak or the opaque assignment operator; see
    //! parseWeakAssigned()
    DLLLOCAL bool isWeakAssigned() const {
        return weak_assigned;
    }

    //! Records that a weak assignment takes a weak reference to the variable's container (\c w := variable)
    /** An operator that changes such a variable must change the container the variable holds, as the AST interpreter
        does (+= appends to the list in place), not give it a new one: the weak reference designates the container the
        variable held, so a new one leaves it with a container that nothing owns (it reads as empty).  IR lowering
        therefore changes such a variable through its lvalue, as for a variable assigned with := or @= (see
        parseWeakAssigned()); the parse of the assignment anywhere in the code records it, so lowering knows it before
        it lowers the code that changes the variable (qore#5846).
    */
    DLLLOCAL void parseWeakSource() {
        weak_source = true;
    }

    //! Returns whether a weak assignment takes a weak reference to the variable's container; see parseWeakSource()
    DLLLOCAL bool isWeakSource() const {
        return weak_source;
    }

    //! Preserves the definite-assignment state the variable had when it left the parse stack.
    /** Signature parameters are popped with the flag reset, because the same LocalVar is re-pushed
        for the next parse of the same signature and must not inherit this one's state.  IR lowering
        runs after that reset and asks whether an argument can be NOTHING at run time, so without
        this the answer for every parameter is "yes" - not because the parameter can be NOTHING, but
        because the fact was discarded.

        The recorded state is still the flow-sensitive one: a parameter cleared by \c delete or
        \c remove during the body is recorded as unassigned, exactly as a body local would be.
    */
    DLLLOCAL void parseFinalizeAssigned() {
        parse_assigned_final = parse_assigned;
    }

    //! Returns whether the variable was definitely assigned at the end of the parse of its scope.
    /** Body locals keep \c parse_assigned when they leave the stack, so it answers for them
        directly; parameters have it reset, so the value recorded by parseFinalizeAssigned() answers
        for those.
    */
    DLLLOCAL bool isAssignedAtParseEnd() const {
        return parse_assigned || parse_assigned_final;
    }

    DLLLOCAL void instantiate(const QoreParseOptions& parse_options) {
        //printd(5, "LocalVar::instantiate() this: %p '%s' typeInfo: %s NO ASSIGNMENT\n", this, name.c_str(),
        //    QoreTypeInfo::getName(typeInfo));
        instantiateIntern(QoreValue(), false);
    }

    DLLLOCAL void instantiate(QoreValue nval) {
        instantiateIntern(nval, true);
    }

    //! instantiate(const QoreParseOptions&) for the locals of a block that the AST interpreter instantiates on each
    //! entry of the block (LVListInstantiator), with LocalVarValue::set() inlined (tools/hot-inlining.txt, qore#8470)
    /** @throw std::bad_alloc if the variable cannot be instantiated: it is not on the stack then
    */
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void instantiateBlockLocal() {
        QoreValue nval;
        if (!closure_use) {
            LocalVarValue* val = thread_instantiate_lvar(nval, this);
            val->setInline(name.c_str(), this, typeInfo, nval, false, false);
        } else {
            thread_instantiate_closure_var(this, nullptr, nval, false);
        }
    }

    DLLLOCAL void instantiate(QoreValue nval, const QoreTypeInfo* runtimeTypeInfo) {
        instantiateIntern(nval, true, runtimeTypeInfo);
    }

    //! instantiates an internal temporary of the runtime, which frames of local variables do not list
    /** For a variable that the runtime creates on the stack of the code that runs on the thread, such as the
        variable of a ReferenceArgumentHelper that a callback from C++ code passes by reference
    */
    DLLLOCAL void instantiateHidden(QoreValue nval) {
        assert(!closure_use);
        LocalVarValue* val = thread_instantiate_lvar(nval, this);
        val->set(name.c_str(), this, typeInfo, nval, true, false);
        val->hidden = true;
    }

    //! instantiates the variable with \a nval, which it takes
    /** @throw std::bad_alloc if the variable cannot be instantiated; it has taken \a nval then as well, which is
        released (thread_discard_unbound_value()): the caller never releases a value that it gave to the variable
        (qore#8324)
    */
    DLLLOCAL void instantiateIntern(QoreValue nval, bool assign, const QoreTypeInfo* runtimeTypeInfo = nullptr) {
        // a weakly designated container is bound as a copy of its own (qore#7342); a variable instantiated without a
        // value has none to test
        if (assign && qore_weak_shared(nval)) [[unlikely]] {
            // takes the value, also when the copy fails
            nval = qore_weak_share_copy(nval, nullptr);
        }
        if (!closure_use) {
            const QoreTypeInfo* ti = runtimeTypeInfo ? runtimeTypeInfo : typeInfo;
            LocalVarValue* val = thread_instantiate_lvar(nval, this);
            val->set(name.c_str(), this, ti, nval, assign, false);
        } else {
            // Closure/thread-safe storage must retain the lvalue-only auto! marker. Without it,
            // merely creating a reference to a hash<auto!>/list<auto!> local changes the storage
            // path and lets its initializer keep a narrowed runtime container type.
            thread_instantiate_closure_var(this, runtimeTypeInfo, nval, assign);
        }
    }

    //! Creates storage whose constraint belongs to this invocation, before publishing it on the thread stack.
    /** @throw std::bad_alloc if the storage cannot be created; \a nval is then unchanged, and the caller releases it
        (thread_instantiate_closure_var())
    */
    DLLLOCAL ClosureVarValue* createClosureValue(const QoreTypeInfo* runtimeTypeInfo, QoreValue& nval,
            bool assign) const {
        const QoreTypeInfo* ti = runtimeTypeInfo ? runtimeTypeInfo : getTypeInfoForLValue();
        if (type_info_needs_substitution) {
            return createGenericClosureValue(ti, nval, assign);
        }
        return new ClosureVarValue(name.c_str(), ti,
            runtimeTypeInfo ? QoreTypeInfo::getReferenceTarget(ti) : refTypeInfo, nval, assign, read_only);
    }

    //! instantiateSelf() for a closure-bound self variable, out of line (thread.cpp, qore#8470)
    DLLLOCAL QORE_INTERN_NOINLINE int instantiateClosureSelf(QoreObject* value, ExceptionSink* xsink) const;

    //! instantiates the variable with \a value, the object of the call, as the first variable of a call
    /** @return 0, or -1 if the variable cannot be instantiated, with MEMORY-ALLOCATION-ERROR raised in \a xsink: it is
        not instantiated then, and the caller does not run the call (qore#8470)
    */
    DLLLOCAL int instantiateSelf(QoreObject* value, ExceptionSink* xsink) const {
        printd(5, "LocalVar::instantiateSelf(%p) this: %p '%s'\n", value, this, name.c_str());
        if (!closure_use) {
            LocalVarValue* val = thread_try_instantiate_lvar(this);
            if (__builtin_expect(!val, 0)) {
                return thread_fail_self_instantiation(xsink);
            }
            val->set(name.c_str(), this, typeInfo, value, true, true);
            return 0;
        }
        return instantiateClosureSelf(value, xsink);
    }

    DLLLOCAL void uninstantiate(ExceptionSink* xsink) const  {
        if (!closure_use) {
            thread_uninstantiate_lvar(xsink);
        } else {
            thread_uninstantiate_closure_var(xsink);
        }
    }

    //! uninstantiates the variable of the frame that runs, also if it is not the top one of its stack (qore#9916)
    /** @return true if other entries of the stack of local variables were moved; see
        ThreadLocalVariableData::uninstantiate(const LocalVar*, ExceptionSink*)
    */
    DLLLOCAL bool uninstantiateOwn(ExceptionSink* xsink) const {
        if (!closure_use) {
            return thread_uninstantiate_lvar(this, xsink);
        }
        thread_uninstantiate_closure_var(name.c_str(), xsink);
        return false;
    }

    DLLLOCAL void uninstantiateSelf() const  {
        if (!closure_use) {
            thread_uninstantiate_self();
        } else { // cannot go out of scope here, so no destructor can be run, so we pass a nullptr ExceptionSink ptr
            thread_uninstantiate_closure_var(nullptr);
        }
    }

    //! Returns the variable's value on the current thread; raises an exception if it has none
    /** A variable that is not instantiated on the current thread has no value to read: that is an error here, and
        \c LVALUE-ERROR is raised.  Code that keeps the value elsewhere (an IR or native slot) and only consults
        the thread's variable when one exists must use tryEval() instead.
    */
    DLLLOCAL QoreValue eval(bool& needs_deref, ExceptionSink* xsink) const {
        return evalInline(needs_deref, xsink);
    }

    //! eval(), inlined explicitly into the AST interpreter's read of a local variable (VarRefNode::evalRaw()), on the
    //! hot path of every expression that reads one: GCC's decision to inline eval() and tryEval() there depended on
    //! the size of the libqore unit (qore#8024; tools/hot-inlining.txt); not used by the other callers, so that their
    //! code does not grow
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue evalInline(bool& needs_deref, ExceptionSink* xsink) const {
        bool found;
        QoreValue rv = tryEvalInline(needs_deref, xsink, found);
        if (!found && !*xsink) {
            assert(!needs_deref);
            raiseNotInstantiated(xsink);
        }
        return rv;
    }

    //! Returns the current thread's plain scalar slot for one native store (qore#10440)
    /** A fixed slot holds the scalar itself. No reference, node ownership, conversion or lock can be involved.
        Resolve it anew on each access so that calls, debugging and unwinding observe every completed store.
    */
    DLLLOCAL QoreLValueGeneric* tryScalarSlot(const QoreValue& store) const {
        if ((typeInfo != bigIntTypeInfo && typeInfo != floatTypeInfo && typeInfo != boolTypeInfo)
                || closure_use || read_only || is_self || name == "self" || refTypeInfo) {
            return nullptr;
        }
        LocalVarValue* slot = get_var();
        if (!slot || slot->finalized || slot->block_cleared || slot->frame_boundary || slot->hidden) {
            return nullptr;
        }
        QoreLValueGeneric& v = slot->val;
        if (!v.fixed_type || !v.assigned || v.static_assignment || v.is_closure) {
            return nullptr;
        }
        if (typeInfo == bigIntTypeInfo) {
            return v.type == QV_Int && QoreValue::fitsInline(v.v.i) && store.isInt() ? &v : nullptr;
        }
        if (typeInfo == floatTypeInfo) {
            return v.type == QV_Float && store.isFloat() ? &v : nullptr;
        }
        return v.type == QV_Bool && store.isBool() ? &v : nullptr;
    }

    //! Returns the variable's value on the current thread if it has one
    /** @param needs_deref set to true if the caller must dereference the value returned
        @param xsink for exceptions
        @param found set to false (with no value returned and no exception raised) if the variable has no value on
        the current thread, otherwise true
    */
    DLLLOCAL QoreValue tryEval(bool& needs_deref, ExceptionSink* xsink, bool& found) const {
        return tryEvalInline(needs_deref, xsink, found);
    }

    //! tryEval(), inlined explicitly into eval() and evalInline(); a closure-bound variable is read out of line
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue tryEvalInline(bool& needs_deref, ExceptionSink* xsink, bool& found)
            const {
        found = true;
        if (is_self || (name == "self")) {
            if (QoreObject* obj = runtime_get_stack_object()) {
                needs_deref = true;
                return QoreValue(obj->refSelf());
            }
        }

        if (!closure_use) {
            LocalVarValue* val = get_var();
            if (!val) {
                // not on the current thread's lvstack (e.g. an IR-managed context)
                needs_deref = false;
                found = false;
                return QoreValue();
            }
            return val->eval(needs_deref, xsink);
        }
        return tryEvalClosure(needs_deref, xsink, found);
    }

    //! tryEval() of a closure-bound variable
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue tryEvalClosure(bool& needs_deref, ExceptionSink* xsink, bool& found)
            const {
        ClosureVarValue* val = findClosureVarValue();
        if (!val && !thread_has_runtime_closure_env()) {
            // Lazily instantiate when NOT inside a closure body (AOT mode skips closure-use var
            // pre-instantiation in evalTiered, relying on LLVM codegen for lazy instantiation).  In a closure
            // body on a worker thread, the variable must be found via the runtime closure environment —
            // instantiating a new CVV on the worker thread would create a separate copy invisible to the
            // declaring function's thread.
            // only in the current Program's own thread-local data (qore#6185)
            if (checkThreadLocalDataOwner(xsink)) {
                needs_deref = false;
                return QoreValue();
            }
            const_cast<LocalVar*>(this)->instantiate(QoreParseOptions());
            val = thread_try_find_closure_var(name.c_str());
        }
        if (!val) {
            needs_deref = false;
            found = false;
            return QoreValue();
        }
        return val->eval(needs_deref, xsink);
    }

    // returns true if the value could contain an object or a closure
    DLLLOCAL bool needsScan() const {
        return QoreTypeInfo::needsScan(typeInfo);
    }

    DLLLOCAL const char* getName() const {
        return name.c_str();
    }

    DLLLOCAL const std::string& getNameStr() const {
        return name;
    }

    //! Marks the variable as closure-bound
    /** The parser marks every variable that needs it before the code runs, but an AOT-compiled reference to a local
        variable repeats the call each time it is made (qore_rt_create_local_ref_aot()), while other threads running
        the same code read the flag; so it is only written when it changes, which is never at run time.
    */
    DLLLOCAL void setClosureUse() {
        if (!closure_use) {
            closure_use = true;
            if (narrowedTypeInfo || narrowedLoc) {
                parseResetNarrowedType();
            }
        }
    }

    DLLLOCAL bool closureUse() const {
        return closure_use;
    }

    DLLLOCAL bool isRef() const {
        if (!closure_use) {
            LocalVarValue* val = get_var();
            if (!val) {
                return false;
            }
            return val->isRef();
        }
        ClosureVarValue* val = findClosureVarValue();
        return val ? val->isRef() : false;
    }

    //! Returns true if the variable holds a weak reference to an object on the current thread
    DLLLOCAL bool isWeakObjectRef() const {
        if (!closure_use) {
            LocalVarValue* val = get_var();
            return val && val->isWeakObjectRef();
        }
        ClosureVarValue* val = findClosureVarValue();
        return val && val->isWeakObjectRef();
    }

    //! Binds the variable's value on the current thread to @a lvh; raises an exception if it has none
    /** A variable that is not instantiated on the current thread has no value to bind: that is an error here, and
        \c LVALUE-ERROR is raised.  Code that writes a value it also keeps elsewhere (an IR or native slot) and
        only needs to mirror it to the thread's variable when one exists must use tryGetLValue() instead.

        @return 0 for success, -1 if an exception was raised or, with @a for_remove, if the variable holds a
        reference whose target does not exist (nothing to remove; no exception is raised)
    */
    DLLLOCAL int getLValue(LValueHelper& lvh, bool for_remove, bool initial_assignment) const {
        return getLValueInline(lvh, for_remove, initial_assignment);
    }

    //! getLValue(), always inlined: for the JIT runtime's assignments to local variables, which inlined getLValue()
    //! until the size of their unity chunk changed the compiler's choice; getLValue() itself is left to the compiler,
    //! which calls it from the IR interpreter's large function (issue #6419)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE int getLValueInline(LValueHelper& lvh, bool for_remove,
            bool initial_assignment) const {
        LocalVarLValueLookup rc = tryGetLValue(lvh, for_remove, initial_assignment);
        if (rc == LocalVarLValueLookup::Found) {
            return 0;
        }
        if (rc == LocalVarLValueLookup::NotInstantiated) {
            raiseNotInstantiated(lvh.vl.xsink);
        }
        // a removal through a reference to a missing hash key or object member finds nothing to remove; that
        // returns -1 without an exception, and callers treat it as an empty removal
        assert(*lvh.vl.xsink || for_remove);
        return -1;
    }

    //! Binds the variable's value on the current thread to @a lvh if it has one
    /** @return LocalVarLValueLookup::Found if the value was bound, LocalVarLValueLookup::NotInstantiated (with no
        exception raised) if the variable has no value on the current thread, LocalVarLValueLookup::Error if an
        exception was raised or, with @a for_remove, if the variable holds a reference whose target does not exist
        (nothing to remove; no exception is raised)
    */
    //! Binds a value of the variable on a thread's local variable stack, as of a frame that a debugger selects, to
    //! @a lvh, with the type and the read-only state of the variable, as an assignment in the code
    /** @return 0 if the value is bound, -1 if an exception was raised, as for a read-only variable
    */
    DLLLOCAL int getLValueForValue(const LocalVarValue& val, LValueHelper& lvh) const {
        if (read_only) {
            lvh.vl.xsink->raiseException("RUNTIME-READONLY-VIOLATION",
                "cannot modify read-only local variable '%s'", name.c_str());
            return -1;
        }
        // Use getTypeInfoForLValue() to include NoNarrow marker for hash<auto!>/list<auto!> variables
        const QoreTypeInfo* ti = getTypeInfoForLValue();
        const QoreTypeInfo* rti = refTypeInfo;
        if (type_info_needs_substitution || ref_type_info_needs_substitution) {
            val.resolveLValueTypeInfo(ti, rti, type_info_needs_substitution, ref_type_info_needs_substitution);
        }
        return val.getLValue(lvh, false, ti, rti);
    }

    // always inlined, as the compiler did at both call sites (getLValue() and the IR interpreter's lvalue lookup)
    // until the size of the unity chunks that compile them changed its choice: the assignments to local variables of
    // the AST interpreter then took about 20 more instructions (issue #6419)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE LocalVarLValueLookup tryGetLValue(LValueHelper& lvh, bool for_remove,
            bool initial_assignment) const {
        //printd(5, "LocalVar::tryGetLValue() this: %p '%s' for_remove: %d closure_use: %d ti: '%s' rti: '%s'\n", this,
        //  getName(), for_remove, closure_use, QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(refTypeInfo));
        if (read_only && !initial_assignment) {
            lvh.vl.xsink->raiseException("RUNTIME-READONLY-VIOLATION",
                "cannot modify read-only local variable '%s'", name.c_str());
            return LocalVarLValueLookup::Error;
        }
        if (!closure_use) {
            LocalVarValue* val = get_var();
            if (!val) {
                // not on the current thread's lvstack (e.g. an IR-managed context)
                return LocalVarLValueLookup::NotInstantiated;
            }
            // Use getTypeInfoForLValue() to include NoNarrow marker for hash<auto!>/list<auto!> variables
            const QoreTypeInfo* ti = getTypeInfoForLValue();
            const QoreTypeInfo* rti = refTypeInfo;
            if (type_info_needs_substitution || ref_type_info_needs_substitution) {
                val->resolveLValueTypeInfo(ti, rti, type_info_needs_substitution,
                    ref_type_info_needs_substitution);
            }
            return val->getLValue(lvh, for_remove, ti, rti) ? LocalVarLValueLookup::Error
                : LocalVarLValueLookup::Found;
        }

        ClosureVarValue* val = findClosureVarValue();
        if (!val && !thread_has_runtime_closure_env()) {
            // Only lazily instantiate when NOT inside a closure body (see eval() comment), and only in the current
            // Program's own thread-local data (qore#6185)
            if (checkThreadLocalDataOwner(lvh.vl.xsink)) {
                return LocalVarLValueLookup::Error;
            }
            const_cast<LocalVar*>(this)->instantiate(QoreParseOptions());
            val = thread_try_find_closure_var(name.c_str());
        }
        if (!val) {
            return LocalVarLValueLookup::NotInstantiated;
        }
        return val->getLValue(lvh, for_remove, initial_assignment) ? LocalVarLValueLookup::Error
            : LocalVarLValueLookup::Found;
    }

    DLLLOCAL void remove(LValueRemoveHelper& lvrh) {
        if (read_only) {
            lvrh.getExceptionSink()->raiseException("RUNTIME-READONLY-VIOLATION",
                "cannot remove read-only local variable '%s'", name.c_str());
            return;
        }
        if (!closure_use) {
            LocalVarValue* val = get_var();
            if (!val) {
                raiseNotInstantiated(lvrh.getExceptionSink());
                return;
            }
            return val->remove(lvrh, typeInfo);
        }

        ClosureVarValue* val = findClosureVarValue();
        if (!val) {
            raiseNotInstantiated(lvrh.getExceptionSink());
            return;
        }
        return val->remove(lvrh);
    }

    DLLLOCAL const QoreTypeInfo* getTypeInfo() const {
        return typeInfo;
    }

    DLLLOCAL void setTypeInfo(const QoreTypeInfo* ti) {
        const QoreTypeInfo* base_ti;
        no_narrowing = isNoNarrowMarkerType(ti, base_ti);
        is_auto_type = isAutoTypeInfo(base_ti);
        typeInfo = base_ti;
        refTypeInfo = QoreTypeInfo::getReferenceTarget(base_ti);
        narrowedTypeInfo = nullptr;
        narrowed_lvalue_dropped = false;
        updateTypeSubstitutionFlags();
    }

    //! Returns the effective narrowed type for a non-or-nothing auto-container local, or nullptr (qore#10455)
    /** Returns nullptr for top-level, closure/reference-bound, %broken-narrowed-types, or or-nothing auto locals
        (plain auto, *hash<auto>, *list<auto>).  Used by the read compatibility rule and straight-line lvalue checks.
    */
    DLLLOCAL const QoreTypeInfo* parseGetEffectiveNarrowedType() const {
        if (is_auto_type && narrowedTypeInfo && !is_top_level && !closure_use) {
            QoreProgram* pgm = getProgram();
            if (!pgm || !(pgm->getParseOptions() & PO_BROKEN_NARROWED_TYPES)) {
                if (QoreTypeInfo::parseReturns(typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
                    return narrowedTypeInfo;
                }
            }
        }
        return nullptr;
    }

    //! Returns the type info for reading this variable at parse time (qore#10455)
    /** Always returns the declared type (or the target type of a bound reference).  Reads of hash<auto>/list<auto>
        locals expose their declared type rather than their narrowed type so downstream expressions do not specialize
        on a container element type that code running later can change; compatibility with stricter targets is checked
        at the consumer via parseGetEffectiveNarrowedType().
    */
    DLLLOCAL const QoreTypeInfo* parseGetTypeInfo() const {
        if (refTypeInfo && parse_assigned) {
            QORE_DEBUG_NARROW_GET_TYPE(name.c_str(), refTypeInfo, "reference type");
            return refTypeInfo;
        }
        QORE_DEBUG_NARROW_GET_TYPE(name.c_str(), typeInfo, "declared type");
        return typeInfo;
    }

    //! Returns the type info for this variable as the root of an lvalue at parse time (qore#10455)
    /** Keeps the narrowed type in straight-line code for non-or-nothing auto-container locals, and drops it to the
        declared type inside delayed/repeated constructs (loops, exit hooks, map/select/fold/streaming, context,
        summarize), inside catch blocks for outer locals, and after constructs that may have assigned or changed the
        variable (narrowed_lvalue_dropped).
    */
    DLLLOCAL const QoreTypeInfo* parseGetLValueTypeInfo() const {
        if (refTypeInfo && parse_assigned) {
            QORE_DEBUG_NARROW_GET_TYPE(name.c_str(), refTypeInfo, "reference type");
            return refTypeInfo;
        }
        if (const QoreTypeInfo* nt = parseGetEffectiveNarrowedType()) {
            if (!narrowed_lvalue_dropped
                    && parse_get_deferred_depth() <= decl_deferred_depth
                    && parse_get_catch_depth() <= decl_catch_depth) {
                QORE_DEBUG_NARROW_GET_TYPE(name.c_str(), nt, "narrowed auto lvalue");
                return nt;
            }
        }
        QORE_DEBUG_NARROW_GET_TYPE(name.c_str(), typeInfo, "declared type");
        return typeInfo;
    }

    DLLLOCAL const QoreTypeInfo* parseGetTypeInfoForInitialAssignment() const {
        return typeInfo;
    }

    DLLLOCAL qore_type_t getValueType() const {
        if (!closure_use) {
            LocalVarValue* val = get_var();
            return val ? val->val.getType() : NT_NOTHING;
        }
        ClosureVarValue* val = thread_try_find_closure_var(name.c_str());
        return val ? val->val.getType() : NT_NOTHING;
    }

    DLLLOCAL const char* getValueTypeName() const {
        if (!closure_use) {
            LocalVarValue* val = get_var();
            return val ? val->val.getTypeName() : "nothing";
        }
        ClosureVarValue* cvv = thread_try_find_closure_var(name.c_str());
        return cvv ? cvv->val.getTypeName() : "nothing";
    }

    DLLLOCAL bool isSelf() const {
        return is_self;
    }

    DLLLOCAL void setSelf() {
        assert(!is_self);
        assert(name == "self");
        is_self = true;
    }

    DLLLOCAL void setTopLevel() {
        is_top_level = true;
        if (narrowedTypeInfo || narrowedLoc) {
            parseResetNarrowedType();
        }
    }

    //! marks a top-level local variable of a parse that is being committed (issue #6462)
    DLLLOCAL void setTopLevelCommitted() {
        top_level_committed = true;
    }

    //! returns true if the variable is a top-level local variable of a committed parse, whose storage cannot change
    DLLLOCAL bool isTopLevelCommitted() const {
        return top_level_committed;
    }

    DLLLOCAL bool isTopLevel() const {
        return is_top_level;
    }

    //! Returns true if the variable has an auto type that can be narrowed
    DLLLOCAL bool isAutoType() const {
        return is_auto_type;
    }

    //! Returns true if type narrowing is disabled for this variable (declared with auto!)
    DLLLOCAL bool isNoNarrowing() const {
        return no_narrowing;
    }

    DLLLOCAL void setReadOnly() {
        read_only = true;
    }

    DLLLOCAL bool isReadOnly() const {
        return read_only;
    }

    //! Sets the no_narrowing flag (called when variable is declared with auto!)
    DLLLOCAL void setNoNarrowing() {
        no_narrowing = true;
    }

    //! Returns the typeInfo for use in LValueHelper, with NoNarrow marker if applicable
    /** When no_narrowing is true, returns the NoNarrow version of the type so that
        LValueHelper::assign() can properly strip the type at runtime.
    */
    DLLLOCAL const QoreTypeInfo* getTypeInfoForLValue() const;

    //! Returns true if this variable's lvalue type is a no-narrow container type (hash<auto!>/list<auto!>)
    DLLLOCAL bool isNoNarrowContainer() const {
        const QoreTypeInfo* ti = getTypeInfoForLValue();
        return ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo
            || ti == autoNoNarrowListTypeInfo || ti == autoNoNarrowListOrNothingTypeInfo;
    }

    //! Normalizes a value being bound to a no-narrow container variable
    /** Applies the same strip as LValueHelper::assign(): hash<auto!>/list<auto!>
        variables must hold plain auto containers so heterogeneous writes work in
        place and the value's own hashdecl/complex type stops being enforced.
        Param binding must call this so params match assignment semantics.
    */
    // inlined explicitly: on a hot path whose inlining depended on the size of the libqore unit (qore#6494; tools/hot-inlining.txt)
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE void applyNoNarrowContainerType(QoreValue& val, ExceptionSink* xsink) const {
        if (isNoNarrowContainer()) {
            try {
                q_apply_no_narrow_container_type(getTypeInfoForLValue(), val, xsink);
            } catch (const std::bad_alloc&) {
                if (!xsink) {
                    throw;
                }
                qore_raise_allocation_failure(xsink, "the binding of a parameter");
            }
        }
    }

    //! Sets the narrowed type for the variable (called during assignment parsing)
    /** Only sets if this is an auto-typed variable and the new type is more specific
        @param ti the type from the right-hand side of the assignment
        @param loc the location where narrowing occurred (optional)
    */
    DLLLOCAL void parseSetNarrowedType(const QoreTypeInfo* ti, const QoreProgramLocation* loc = nullptr);

    //! Merges the given type with the current narrowed type (for branch handling)
    /** Uses matchCommonType to find the union type between the current narrowed type
        and the new type
        @param ti the type to merge with the current narrowed type
    */
    DLLLOCAL void parseMergeNarrowedType(const QoreTypeInfo* ti);

    //! Returns the narrowed type if set, otherwise nullptr
    DLLLOCAL const QoreTypeInfo* parseGetNarrowedType() const {
        return (is_top_level || closure_use) ? nullptr : narrowedTypeInfo;
    }

    //! Returns the location where narrowing occurred, or nullptr if not set
    DLLLOCAL const QoreProgramLocation* parseGetNarrowedLoc() const {
        return narrowedLoc;
    }

    //! Resets the narrowed type (e.g., when entering a new scope)
    DLLLOCAL void parseResetNarrowedType() {
        narrowedTypeInfo = nullptr;
        narrowedLoc = nullptr;
        narrowed_lvalue_dropped = false;
    }

    //! Returns true if left-side narrowing has been dropped for this local until the next plain assignment (qore#10455)
    DLLLOCAL bool isNarrowedLValueDropped() const {
        return narrowed_lvalue_dropped;
    }

    //! Drops left-side narrowing for this local without clearing narrowedTypeInfo used by read compatibility (qore#10455)
    DLLLOCAL void parseDropNarrowedLValue() {
        narrowed_lvalue_dropped = true;
    }

    //! Sets or clears the left-side narrowing dropped flag (for NarrowedTypeHelper restore/merge, qore#10455)
    DLLLOCAL void parseSetNarrowedLValueDropped(bool dropped) {
        narrowed_lvalue_dropped = dropped;
    }

    //! Returns the next declaration sequence number
    DLLLOCAL static uint64_t getNextDeclarationSeq();

    //! Returns the sequence number of the variable's declaration; see LocalVarDeclarationOrder
    /** A copy has the sequence number of the variable it was copied from
    */
    DLLLOCAL uint64_t getDeclarationSeq() const {
        return decl_seq;
    }

    //! Sets the private data of the Program that created the variable; see setParseScopePrev()
    DLLLOCAL void setOwner(const void* o) {
        owner = o;
    }

    //! Returns the private data of the Program that created the variable, if any
    DLLLOCAL const void* getOwner() const {
        return owner;
    }

    //! Records the variable that was below this one in its frame when it was first pushed on the parse stack
    /** The variables of a Program form chains of the variables of the frame of each point of its code, which
        statements keep for debuggers (see AbstractStatement::getScopeLocalVars()); the chain of a function ends with
        its first variable, as the top-level variables of the program, which have global scope, are visible to all of
        its code.  A variable of another Program, or of none, is not linked, so that a chain stays in one Program,
        which owns all of its variables.  A variable that is pushed again, as a parameter for each parse of its
        function, keeps its first link, which is the same each time
    */
    DLLLOCAL void setParseScopePrev(const LocalVar* prev) {
        if (!parse_scope_set) {
            parse_scope_set = true;
            parse_scope_prev = (prev && owner && prev->owner == owner) ? prev : nullptr;
        }
    }

    //! Returns the variable that was visible below this one at parse time; see setParseScopePrev()
    DLLLOCAL const LocalVar* getParseScopePrev() const {
        return parse_scope_prev;
    }

    //! Checks that the thread has local data, and that it is that of the current Program
    /** If not, raises \c PROGRAM-THREAD-LOCAL-ERROR (qore#6185).  It is only called where the variable is not found,
        so that a variable access costs nothing more.

        @return 0 if the data is that of the current Program, -1 if an exception was raised
    */
    DLLLOCAL QORE_INTERN_NOINLINE int checkThreadLocalDataOwner(ExceptionSink* xsink) const;

private:
    std::string name;
    //! the private data of the Program that created the variable; see setParseScopePrev()
    const void* owner = nullptr;
    //! the variable that was visible below this one at parse time; see setParseScopePrev()
    const LocalVar* parse_scope_prev = nullptr;
    //! true when parse_scope_prev has been set
    bool parse_scope_set = false;
    //! the order of the variable's creation at parse time
    uint64_t decl_seq;
    //! the value of parse_get_deferred_depth() when the variable was declared; see getDeclDeferredDepth()
    int decl_deferred_depth;
    //! the value of parse_get_catch_depth() when the variable was declared; see getDeclCatchDepth()
    int decl_catch_depth;
    //! the number of the last change of the assignment state that may have assigned the variable; see
    //! parseAssignedSince()
    uint64_t parse_assign_seq = 0;
    //! the number of the last change of the assignment state that cleared the variable; see parseClearedSince()
    uint64_t parse_clear_seq = 0;
    bool closure_use = false,
        parse_assigned = false,
        //! true if some path to the code being parsed may have assigned the variable; see mayBeAssigned()
        parse_may_be_assigned = false,
        //! \c parse_assigned as it stood when the variable left the parse stack; see
        //! parseFinalizeAssigned()
        parse_assigned_final = false,
        is_self = false,
        is_top_level = false,
        //! a top-level local variable of a parse that has been committed: threads may have instantiated it, so its
        //! storage (closure_use) cannot change any more (issue #6462)
        top_level_committed = false,
        is_auto_type = false,       // true if declared type is an auto type (hash<auto>, list<auto>, etc.)
        no_narrowing = false,       // true if declared with auto! to disable type narrowing
        narrowed_lvalue_dropped = false, // true if left-side narrowing was dropped until next plain assignment (qore#10455)
        read_only = false,
        //! assigned with := or @=; see parseWeakAssigned()
        weak_assigned = false,
        //! the source of a weak assignment (w := variable); see parseWeakSource()
        weak_source = false,
        //! the operand of delete or remove; see parseDeleted()
        ever_deleted = false,
        //! a parameter, or declared with an initial value; see parseInitialValue()
        initial_value = false;
    const QoreTypeInfo* typeInfo = nullptr;
    const QoreTypeInfo* refTypeInfo = nullptr;
    const QoreTypeInfo* narrowedTypeInfo = nullptr;  // narrowed type from assignment (parse-time only)
    const QoreProgramLocation* narrowedLoc = nullptr;  // location where narrowing occurred (parse-time only)
    bool type_info_needs_substitution = false;
    bool ref_type_info_needs_substitution = false;
    //! Binds generic storage and retains any declarations named by the resulting constraint.
    DLLLOCAL QORE_INTERN_NOINLINE ClosureVarValue* createGenericClosureValue(const QoreTypeInfo* ti,
        QoreValue& nval, bool assign) const;
    //! how the AOT-compiled function that declares the variable keeps it in native storage; see setAOTNativeStorage()
    std::atomic<uint8_t> aot_native_storage{0};
    //! what the compiler knows of the stores to the variable; see setStoresChecked()
    std::atomic<uint8_t> stores_checked{STORES_UNKNOWN};

    DLLLOCAL LocalVarValue* get_var() const {
        return thread_try_find_lvar(this);
    }

    //! Raises the exception for an access to the variable where it is not instantiated on the current thread
    DLLLOCAL void raiseNotInstantiated(ExceptionSink* xsink) const {
        xsink->raiseException("LVALUE-ERROR", "local variable '%s' is not instantiated in the current context",
            name.c_str());
    }

    //! Returns the current value container of this closure-bound variable, or nullptr if none is instantiated
    /** Every access to a closure-bound variable (read, lvalue, removal, reference check) resolves it here, so
        they all reach the same container.  Three cases must be handled:
        -# a closure body (possibly on a worker thread): the CVV captured in the closure's runtime environment;
           the worker thread's cvstack only has what CVecInstantiator pushed
        -# a function body with no closure environment: the topmost CVV with the variable's name on the cvstack
        -# a function called from a closure body without clearing the closure environment (a compiled direct
           call to a function's fast entry): a CVV the function pushed itself in the current frame takes
           precedence over the closure's captured one, and a variable that is neither pushed in the current frame
           nor captured by the calling closure (for example a top-level local that the function uses) is found
           by name on the cvstack, as in case 2

        The by-name fallback of the last case must apply to every kind of access: when it applied to reads only,
        an update of such a variable found no container and was silently discarded.
    */
    DLLLOCAL ClosureVarValue* findClosureVarValue() const {
        assert(closure_use);
        if (thread_has_runtime_closure_env()) {
            return thread_resolve_runtime_closure_var(this);
        }
        return thread_try_find_closure_var(name.c_str());
    }

    DLLLOCAL void updateTypeSubstitutionFlags() {
        type_info_needs_substitution = qore_type_contains_type_parameter(typeInfo);
        ref_type_info_needs_substitution = qore_type_contains_type_parameter(refTypeInfo);
    }

    //! Helper to detect if a type is an auto type that can be narrowed
    DLLLOCAL static bool isAutoTypeInfo(const QoreTypeInfo* ti);

    //! Helper to check if a type is a no-narrow marker type and get the base type
    //! Returns true if the type should have no_narrowing set, and sets base_ti to the actual type to use
    DLLLOCAL static bool isNoNarrowMarkerType(const QoreTypeInfo* ti, const QoreTypeInfo*& base_ti);
};

typedef LocalVar* lvar_ptr_t;

//! The locals of a list that qore_instantiate_local_list() leaves out (qore#8470)
enum class QoreLocalListSkip : unsigned char {
    //! none: every local of the list is instantiated
    None,
    //! closure-bound locals, which the code instantiates itself when its block declares them
    ClosureUse,
    //! null entries and closure-bound locals: the body locals of the module init and del closures of AOT code
    NullOrClosureUse,
};

//! Uninstantiates the first \a count locals of \a locals that \a skip does not leave out, last first, and raises
//! MEMORY-ALLOCATION-ERROR in \a xsink: the unwinding of an instantiation of the list that failed (qore#8470)
/** Called while the std::bad_alloc of the instantiation that failed is handled; with no \a xsink, the exception is
    rethrown once the locals are uninstantiated
*/
DLLLOCAL QORE_INTERN_NOINLINE QORE_INTERN_COLD void qore_unwind_local_list_instantiation(
        const std::vector<LocalVar*>& locals, size_t count, QoreLocalListSkip skip, ExceptionSink* xsink);

//! Instantiates the locals of a list with no value, all or none (qore#8470)
/** For the body locals that a call instantiates on the runtime stack for a compiled body.  When a local cannot be
    instantiated (std::bad_alloc, for a new block of the thread's local or closure variable stack), it is not on the
    stack (LocalVar::instantiate()), and the locals instantiated before it are uninstantiated, last first, before
    MEMORY-ALLOCATION-ERROR is raised: the caller releases what it holds as on any exception of the call.

    The unwinding is out of line and cold; the loop has an exception handler, which costs nothing while no exception
    is raised.

    @return true if all locals were instantiated, false with MEMORY-ALLOCATION-ERROR raised in \a xsink if one could
    not be instantiated (with no \a xsink, the std::bad_alloc is rethrown once the locals are uninstantiated)
*/
template <QoreLocalListSkip SKIP>
DLLLOCAL QORE_INTERN_ALWAYS_INLINE bool qore_instantiate_local_list(const std::vector<LocalVar*>& locals,
        ExceptionSink* xsink) {
    size_t i = 0;
    try {
        for (size_t e = locals.size(); i < e; ++i) {
            LocalVar* lv = locals[i];
            if constexpr (SKIP == QoreLocalListSkip::ClosureUse) {
                if (lv->closureUse()) {
                    continue;
                }
            } else if constexpr (SKIP == QoreLocalListSkip::NullOrClosureUse) {
                if (!lv || lv->closureUse()) {
                    continue;
                }
            }
            lv->instantiateIntern(QoreValue(), false);
        }
    } catch (const std::bad_alloc&) {
        qore_unwind_local_list_instantiation(locals, i, SKIP, xsink);
        return false;
    }
    return true;
}

//! RAII helper that pairs LocalVar::instantiateSelf() with uninstantiateSelf()
/** Without this helper, a C++ exception unwinding through the function/method
    body (e.g., a JNI bridge re-throw, std::bad_alloc) skips the manual
    uninstantiateSelf() call at the bottom of the eval routine — leaving the
    self lvalue assigned in the per-thread lvstack with \c static_assignment=true.
    The next program-teardown that walks the per-thread var table then trips
    the \c assert(!static_assignment) in QoreLValue::removeValue() (debug
    build) or, in release, derefs the orphaned spop_obj pointer concurrently
    with a worker that holds the only strong reference, producing the
    QoreCallDispatcher::workerLoop+0x3c6 SIGSEGV signature.
*/
class SelfInstantiationHelper {
public:
    //! instantiates self; if it cannot be instantiated, MEMORY-ALLOCATION-ERROR is raised in \a xsink, and the helper
    //! is false (qore#8470)
    DLLLOCAL SelfInstantiationHelper(const LocalVar* selfid, QoreObject* self, ExceptionSink* xsink)
            : selfid(self ? selfid : nullptr) {
        if (this->selfid && this->selfid->instantiateSelf(self, xsink)) {
            this->selfid = nullptr;
            failed = true;
        }
    }

    //! returns false if self could not be instantiated
    DLLLOCAL explicit operator bool() const {
        return !failed;
    }
    DLLLOCAL ~SelfInstantiationHelper() {
        if (selfid) {
            selfid->uninstantiateSelf();
        }
    }
    SelfInstantiationHelper(const SelfInstantiationHelper&) = delete;
    SelfInstantiationHelper& operator=(const SelfInstantiationHelper&) = delete;

private:
    const LocalVar* selfid;
    bool failed = false;
};

#endif
