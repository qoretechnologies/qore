/*
    AbstractQoreNode.cpp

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
#include "qore/intern/QoreAllocFailure.h"
#include "qore/intern/QoreSharedCopies.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/QoreSandboxProvenance.h"
#include "qore/intern/QoreParseHashNode.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/AbstractStatement.h"
#include "qore/intern/QoreDeferredRelease.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/BackgroundLValueRootNode.h"
#include "qore/intern/QoreSquareBracketsOperatorNode.h"
#include "qore/intern/QoreSquareBracketsRangeOperatorNode.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/QoreCastOperatorNode.h"
#include "qore/intern/SelfVarrefNode.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreWeakContainer.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <set>
#include <type_traits>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <mutex>

#define TRACK_REFS 0

#if TRACK_REFS
#define REF_LVL (type!=NT_HASH)
#endif

static thread_local BackgroundClosureCaptureHelper* background_closure_capture_helper = nullptr;

BackgroundClosureCaptureHelper::BackgroundClosureCaptureHelper(ExceptionSink* n_xsink)
        : xsink(n_xsink), prev(background_closure_capture_helper) {
    background_closure_capture_helper = this;
}

BackgroundClosureCaptureHelper::~BackgroundClosureCaptureHelper() {
    assert(background_closure_capture_helper == this);
    background_closure_capture_helper = prev;

    if (release) {
        return;
    }

    for (QoreObject* obj : objects) {
        obj->realDeref(xsink);
    }
}

class BackgroundClosureRefHolder {
private:
    QoreObject* obj;
    ExceptionSink* xsink;

public:
    DLLLOCAL BackgroundClosureRefHolder(QoreObject* obj, ExceptionSink* xsink) : obj(obj), xsink(xsink) {
    }

    DLLLOCAL ~BackgroundClosureRefHolder() {
        if (obj) {
            obj->realDeref(xsink);
        }
    }

    DLLLOCAL void release() {
        obj = nullptr;
    }
};

static QoreValue check_background_closure_capture(QoreValue v, ExceptionSink* xsink) {
    if (!background_closure_capture_helper || v.getType() != NT_RUNTIME_CLOSURE) {
        return v;
    }

    QoreObject* obj = v.get<const QoreClosureBase>()->refSelfForBackground(xsink);
    if (*xsink) {
        v.discard(xsink);
        return QoreValue();
    }

    if (obj) {
        BackgroundClosureRefHolder holder(obj, xsink);
        // the value, which the caller gave, is released as well if the object cannot be recorded (std::bad_alloc)
        // (qore#8324)
        ValueHolder value(v, xsink);
        background_closure_capture_helper->add(obj);
        holder.release();
        return value.release();
    }

    return v;
}

QoreValue background_check_value_capture(QoreValue v, ExceptionSink* xsink) {
    assert(background_closure_capture_helper);
    return check_background_closure_capture(v, xsink);
}

AbstractQoreNode::AbstractQoreNode(qore_type_t t, bool n_value, bool n_needs_eval, bool n_there_can_be_only_one,
        bool n_custom_reference_handlers) : type(t), value(n_value), needs_eval_flag(n_needs_eval),
        there_can_be_only_one(n_there_can_be_only_one), custom_reference_handlers(n_custom_reference_handlers),
        eval_checks_stack(false) {
#if TRACK_REFS
   printd(REF_LVL, "AbstractQoreNode::ref() %p type: %d (0->1)\n", this, type);
#endif
}

AbstractQoreNode::AbstractQoreNode(const AbstractQoreNode& v) : type(v.type), value(v.value),
        needs_eval_flag(v.needs_eval_flag), there_can_be_only_one(v.there_can_be_only_one),
        custom_reference_handlers(v.custom_reference_handlers), eval_checks_stack(false) {
#if TRACK_REFS
   printd(REF_LVL, "AbstractQoreNode::ref() %p type: %d (0->1)\n", this, type);
#endif
}

AbstractQoreNode::~AbstractQoreNode() {
#if 0
   printd(5, "AbstractQoreNode::~AbstractQoreNode() type: %d (%s)\n", type, getTypeName());
#endif
}

/*
bool test(const AbstractQoreNode* n) {
   return n->getType() == NT_RTCONSTREF;
}
static void break_ref() {}
static void break_deref() {}
*/

void AbstractQoreNode::ref() const {
#ifdef DEBUG
/*
    if (test(this)) {
        printd(0, "AbstractQoreNode::ref() %p type: %d %s (%d->%d)\n", this, type, getTypeName(), reference_count(), reference_count() + 1);
        break_ref();
    }
*/
#if TRACK_REFS
    if (type == NT_OBJECT) {
        const QoreObject *o = reinterpret_cast<const QoreObject*>(this);
        printd(REF_LVL, "AbstractQoreNode::ref() %p type: %d object (%d->%d) object: %p, class: %s\n", this, type, references.load(), references.load() + 1, o, o->getClass()->getName());
    } else
        printd(REF_LVL, "AbstractQoreNode::ref() %p type: %d %s (%d->%d)\n", this, type, getTypeName(), references.load(), references.load() + 1);
#endif
#endif
    if (!there_can_be_only_one) {
        if (custom_reference_handlers)
            customRef();
        else
            ROreference();
    }
}

AbstractQoreNode* AbstractQoreNode::refSelf() const {
    ref();
    return const_cast<AbstractQoreNode*>(this);
}

bool AbstractQoreNode::derefImpl(ExceptionSink* xsink) {
    return true;
}

void AbstractQoreNode::customRef() const {
    assert(false);
}

void AbstractQoreNode::customDeref(ExceptionSink* xsink) {
    assert(false);
}

void AbstractQoreNode::deref(ExceptionSink* xsink) {
    //QORE_TRACE("AbstractQoreNode::deref()");
#ifdef DEBUG
/*
    if (test(this)) {
        printd(0, "AbstractQoreNode::deref() %p type: %d %s (%d->%d)\n", this, type, getTypeName(), reference_count(), reference_count() - 1);
        break_deref();
    }
*/
#if TRACK_REFS
    if (type == NT_OBJECT) {
        printd(REF_LVL, "QoreObject::deref() %p class: %s (%d->%d) %d\n", this, ((QoreObject*)this)->getClassName(),
            references.load(), references.load() - 1, custom_reference_handlers);
    } else {
        printd(REF_LVL, "AbstractQoreNode::deref() %p type: %d %s (%d->%d)\n", this, type, getTypeName(),
            references.load(), references.load() - 1);
    }
#endif
    if (references.load() > 10000000 || references.load() <= 0){
        if (type == NT_STRING) {
            printd(0, "AbstractQoreNode::deref() WARNING, node %p references: %d (type: %s) (val=\"%s\")\n",
                    // note: safe; this is the string node itself, not a value
                    this, references.load(), getTypeName(), ((QoreStringNode*)this)->getBuffer());
        } else {
            printd(0, "AbstractQoreNode::deref() WARNING, node %p references: %d (type: %s)\n", this,
                references.load(), getTypeName());
        }
        assert(false);
    }
#endif
    assert(references.load() > 0);

    if (there_can_be_only_one) {
        assert(is_unique());
        return;
    }

    if (custom_reference_handlers) {
        customDeref(xsink);
        return;
    }

    // the type is read before the reference is released, after which another thread can free the node
    qore_type_t t = type;
    if (ROdereference()) {
        // code nests with the source and can be released without bound (see qore_release_node()); a runtime value is
        // released as it always was, so that the objects it holds are destroyed in the same order
        if (qore_is_code_node_type(t)) {
            qore_release_node(this, xsink);
        } else if (t < NUM_SIMPLE_TYPES || derefImpl(xsink)) {
            delete this;
        }
    } else if (qore_dgc_node_watch_count.load(std::memory_order_relaxed) && qore_dgc_watchable_type(t)) {
        // releasing a reference to a node of a recursive set can make the set collectable
        qore_dgc_node_dereferenced(this, xsink);
    }
}

// Returns -1 if the node checks the stack and the stack limit of the thread has been reached (exception raised)
/** Evaluating an expression recurses with the nesting of the expression; statements and calls check the stack, but a
    single expression can nest up to the parser's limit, which is more than a thread with a small stack can evaluate,
    so parse initialization flags the nodes at every QORE_EVAL_STACK_CHECK_INTERVAL'th level of nesting to check the
    stack (see parse_init_value())
*/
static inline int eval_check_stack(const AbstractQoreNode& node, ExceptionSink* xsink) {
#ifdef QORE_MANAGE_STACK
    return node.evalChecksStack() && xsink && check_stack(xsink);
#else
    return 0;
#endif
}

// Returns the value that a weak reference returned by an expression refers to
/** Outlined from AbstractQoreNode::eval(): the frame of the evaluation of an expression is on the stack at every level
    of a recursion through it (e.g. a method call evaluated from the IR interpreter), and this rarely taken path would
    otherwise make it larger (issue #5852)
*/
// \a needs_deref tells whether \a rv is owned, and then whether the object returned is; the list or hash of a weak
// reference is always returned owned, which the caller records before the call (see weak_eval_needs_deref())
static QORE_INTERN_NOINLINE QoreValue eval_resolve_weakref(QoreValue rv, bool needs_deref, ExceptionSink* xsink) {
    switch (rv.getType()) {
        case NT_WEAKREF: {
            QoreObject* o = rv.get<WeakReferenceNode>()->get();
            if (needs_deref) {
                o->ref();
                rv.discard(xsink);
            } else {
                qore_mark_weak_object_borrow(o);
            }
            return o;
        }

        // a list or hash is read with a new reference, or as a new empty one if it was freed (qore#7198)
        case NT_WEAKREF_HASH: {
            QoreHashNode* h = rv.get<WeakHashReferenceNode>()->lock();
            if (needs_deref) {
                rv.discard(xsink);
            }
            return h;
        }

        case NT_WEAKREF_LIST: {
            QoreListNode* l = rv.get<WeakListReferenceNode>()->lock();
            if (needs_deref) {
                rv.discard(xsink);
            }
            return l;
        }
    }
    assert(false);
    return rv;
}

// Returns whether the value that eval_resolve_weakref() returns for \a rv of type \a t is owned: the list or hash of a
// weak reference always is (qore#7198); set by the caller before the call, which stays a tail call
static inline bool weak_eval_needs_deref(qore_type_t t, bool needs_deref) {
    return needs_deref || t != NT_WEAKREF;
}

QoreValue AbstractQoreNode::eval(ExceptionSink* xsink) const {
    if (!needs_eval_flag) {
        return refSelf();
    }

    if (eval_check_stack(*this, xsink)) {
        return QoreValue();
    }

    bool needs_deref = true;
    QoreValue rv = evalImpl(needs_deref, xsink);
    return !needs_deref ? rv.refSelf() : rv;
}

// documented in QoreLibIntern.h
int qore_eval_check_stack(const AbstractQoreNode& node, ExceptionSink* xsink) {
    return eval_check_stack(node, xsink);
}

// documented in QoreLibIntern.h
QoreValue qore_eval_resolve_weakref(QoreValue rv, bool needs_deref, ExceptionSink* xsink) {
    qore_type_t t = rv.getType();
    if (t == NT_WEAKREF || t == NT_WEAKREF_HASH || t == NT_WEAKREF_LIST) {
        return eval_resolve_weakref(rv, needs_deref, xsink);
    }
    return rv;
}

// documented in QoreLibIntern.h
QoreValue qore_eval_call_arg(QoreValue val, ExceptionSink* xsink) {
    qore_type_t t = val.getType();
    if (t == NT_WEAKREF || t == NT_WEAKREF_HASH || t == NT_WEAKREF_LIST) {
        return eval_resolve_weakref(val.refSelf(), true, xsink);
    }
    return val.eval(xsink);
}

// documented in QoreLibIntern.h
QoreValue qore_eval_bound_arg(QoreValue val, ExceptionSink* xsink) {
    try {
        return qore_eval_call_arg(val, xsink);
    } catch (const std::bad_alloc&) {
        if (!xsink) {
            throw;
        }
        qore_raise_allocation_failure(xsink, "the binding of a parameter");
        return QoreValue();
    }
}

QoreValue AbstractQoreNode::eval(bool& needs_deref, ExceptionSink* xsink) const {
    if (!needs_eval_flag) {
        needs_deref = false;
        return this;
    }

    if (eval_check_stack(*this, xsink)) {
        needs_deref = false;
        return QoreValue();
    }

    needs_deref = true;
    QoreValue rv = evalImpl(needs_deref, xsink);

    qore_type_t t = rv.getType();
    if (t == NT_WEAKREF || t == NT_WEAKREF_HASH || t == NT_WEAKREF_LIST) {
        bool rv_owned = needs_deref;
        needs_deref = weak_eval_needs_deref(t, rv_owned);
        return eval_resolve_weakref(rv, rv_owned, xsink);
    }
    return rv;
}

QoreValue qore_abstract_node_ops::evalImpl(AbstractQoreNode* b, RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) {
    if (!b->needs_eval_flag) {
        needs_deref = false;
        return b;
    }

    if (eval_check_stack(*b, xsink)) {
        needs_deref = false;
        return QoreValue();
    }

    needs_deref = true;
    QoreValue rv = b->evalImpl(rc, needs_deref, xsink);

    qore_type_t t = rv.getType();
    if (t == NT_WEAKREF || t == NT_WEAKREF_HASH || t == NT_WEAKREF_LIST) {
        bool rv_owned = needs_deref;
        needs_deref = weak_eval_needs_deref(t, rv_owned);
        return eval_resolve_weakref(rv, rv_owned, xsink);
    }
    return rv;
}

// documented in QoreMiscMembersOps.h
QoreValue qore_abstract_node_ops::resolveEvalResult(QoreValue rv, bool& needs_deref, ExceptionSink* xsink) {
    qore_type_t t = rv.getType();
    if (t == NT_WEAKREF || t == NT_WEAKREF_HASH || t == NT_WEAKREF_LIST) {
        bool rv_owned = needs_deref;
        needs_deref = weak_eval_needs_deref(t, rv_owned);
        return eval_resolve_weakref(rv, rv_owned, xsink);
    }
    return rv;
}

bool AbstractQoreNode::getAsBool() const {
    return getAsBoolImpl();
}

int AbstractQoreNode::getAsInt() const {
    return getAsIntImpl();
}

int64 AbstractQoreNode::getAsBigInt() const {
    return getAsBigIntImpl();
}

double AbstractQoreNode::getAsFloat() const {
    return getAsFloatImpl();
}

// get the value of the type in a string context, empty string for complex types (default implementation)
QoreString* AbstractQoreNode::getStringRepresentation(bool& del) const {
    del = false;
    return NullString;
}

// empty default implementation
void AbstractQoreNode::getStringRepresentation(QoreString& str) const {
}

// if del is true, then the returned DateTime * should be deleted, if false, then it should not
DateTime *AbstractQoreNode::getDateTimeRepresentation(bool& del) const {
    del = false;
    return ZeroDate;
}

// assign date representation to a DateTime (no action for complex types = default implementation)
void AbstractQoreNode::getDateTimeRepresentation(DateTime& dt) const {
   dt.setDate(0LL);
}

int AbstractQoreNode::parseInit(QoreValue& val, QoreParseContext& parse_context) {
    // no action taken by default
    return 0;
}

// for getting relative time values or integer values
int getSecZeroInt(QoreValue a) {
    if (a.isNullOrNothing())
        return 0;

    if (a.getType() == NT_DATE)
        return (int)(a.get<const DateTimeNode>()->getRelativeSeconds());

    return (int)a.getAsBigInt();
}

int64 getSecZeroBigInt(QoreValue a) {
    if (a.isNullOrNothing())
        return 0;

    if (a.getType() == NT_DATE)
        return a.get<const DateTimeNode>()->getRelativeSeconds();

    return a.getAsBigInt();
}

// for getting relative time values or integer values
int getSecMinusOneInt(QoreValue a) {
    if (a.isNullOrNothing())
        return -1;

    if (a.getType() == NT_DATE)
        return (int)(a.get<const DateTimeNode>()->getRelativeSeconds());

    return (int)a.getAsBigInt();
}

int64 getSecMinusOneBigInt(QoreValue a) {
    if (a.isNullOrNothing())
        return -1;

    if (a.getType() == NT_DATE)
        return a.get<const DateTimeNode>()->getRelativeSeconds();

    return a.getAsBigInt();
}

int getMsZeroInt(QoreValue a) {
    if (a.isNullOrNothing())
        return 0;

    if (a.getType() == NT_DATE)
        return (int)(a.get<const DateTimeNode>()->getRelativeMilliseconds());

    return (int)a.getAsBigInt();
}

int64 getMsZeroBigInt(QoreValue a) {
    if (a.isNullOrNothing())
        return 0;

    if (a.getType() == NT_DATE)
        return a.get<const DateTimeNode>()->getRelativeMilliseconds();

    return a.getAsBigInt();
}

// for getting relative time values or integer values
int getMsMinusOneInt(QoreValue a) {
    if (a.isNullOrNothing())
        return -1;

    if (a.getType() == NT_DATE)
        return (int)(a.get<const DateTimeNode>()->getRelativeMilliseconds());

    return (int)a.getAsBigInt();
}

int64 getMsMinusOneBigInt(QoreValue a) {
    if (a.isNullOrNothing())
        return -1;

    if (a.getType() == NT_DATE)
        return a.get<const DateTimeNode>()->getRelativeMilliseconds();

    return a.getAsBigInt();
}

int getMicroSecZeroInt(QoreValue a) {
    if (a.isNullOrNothing())
        return 0;

    if (a.getType() == NT_DATE)
        return (int)(a.get<const DateTimeNode>()->getRelativeMicroseconds());

    return (int)a.getAsBigInt();
}

int64 getMicroSecZeroInt64(QoreValue a) {
    if (a.isNullOrNothing())
        return 0;

    if (a.getType() == NT_DATE)
        return (a.get<const DateTimeNode>()->getRelativeMicroseconds());

    return a.getAsBigInt();
}

//! Set while copy_background_with_params() copies an expression in this thread
static thread_local constinit const background_start_value_param_t* background_start_value_param = nullptr;

//! The number of operands being copied for it that an operator evaluates with its own implicit argument and element
static thread_local constinit unsigned background_param_bound_implicit = 0;

// RuntimeConfig versions - primary implementations
static QoreListNode* crlr_list_copy(RuntimeConfig& rc, const QoreListNode* n, ExceptionSink* xsink) {
    assert(xsink);
    ReferenceHolder<QoreListNode> l(qore_list_private::get(*n)->getEmptyCopy(n->is_value()), xsink);
    for (unsigned i = 0; i < n->size(); i++) {
        l->push(copy_value_and_resolve_lvar_refs(rc, n->retrieveEntry(i), xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    // the arguments of a named call bound at parse time keep their parameter positions
    qore_list_private::get(**l)->copyCallArgEvalMap(*qore_list_private::get(*n));
    return l.release();
}

static QoreParseListNode* crlr_list_copy(RuntimeConfig& rc, const QoreParseListNode* n, ExceptionSink* xsink) {
    assert(xsink);
    ReferenceHolder<QoreParseListNode> l(new QoreParseListNode(*n, xsink), xsink);
    return *xsink ? nullptr : l.release();
}

static AbstractQoreNode* crlr_hash_copy(RuntimeConfig& rc, const QoreHashNode* n, ExceptionSink* xsink) {
    assert(xsink);
    ReferenceHolder<QoreHashNode> h(qore_hash_private::get(*n)->getEmptyCopy(n->is_value()), xsink);
    ConstHashIterator hi(n);
    while (hi.next()) {
        h->setKeyValue(hi.getKey(), copy_value_and_resolve_lvar_refs(rc, hi.get(), xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return h.release();
}

static AbstractQoreNode* crlr_hash_copy(RuntimeConfig& rc, const QoreParseHashNode* n, ExceptionSink* xsink) {
    assert(xsink);
    ReferenceHolder<QoreParseHashNode> h(QoreParseHashNode::copyBackground(*n, xsink), xsink);
    return *xsink ? nullptr : h.release();
}

//! Marks a copied call evaluated more than once, if the copy is in such an operand, and returns it
/** A call copied in an operand that an operator of the background expression evaluates for each element (see
    copy_value_and_resolve_lvar_refs_bound_implicit()) is evaluated once per element, so it must not consume its
    argument list
*/
template <class T>
static T* crlr_call_copy_done(T* call) {
    if (background_closure_capture_helper && background_closure_capture_helper->inBoundImplicit()) {
        call->setReusableTmpArgs();
    }
    return call;
}

static AbstractQoreNode* crlr_selfcall_copy(RuntimeConfig& rc, const SelfFunctionCallNode* n, ExceptionSink* xsink) {
    QoreListNode* na = const_cast<QoreListNode*>(n->getArgs());
    if (na) {
        na = crlr_list_copy(rc, na, xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    // no object is taken for a copy that is compiled: the call is made on the object of the helper's thread
    if (background_start_value_param) {
        return qore_make_function_call<SelfFunctionCallNode>(n->getSemanticPolicy(), *n, na);
    }
    // the copy of a background copy of a self call, made by a background expression nested in another one in the
    // thread of the outer one, keeps the object of the copied call: the thread has no object of its own (qore#5971)
    if (const SetSelfFunctionCallNode* set_self = dynamic_cast<const SetSelfFunctionCallNode*>(n)) {
        return crlr_call_copy_done(qore_make_function_call<SetSelfFunctionCallNode>(n->getSemanticPolicy(), *set_self,
            na));
    }
    return crlr_call_copy_done(qore_make_function_call<SetSelfFunctionCallNode>(n->getSemanticPolicy(), *n, na));
}

static AbstractQoreNode* crlr_fcall_copy(RuntimeConfig& rc, const FunctionCallNode* n, ExceptionSink* xsink) {
    QoreListNode* na = const_cast<QoreListNode*>(n->getArgs());
    if (na) {
        na = crlr_list_copy(rc, na, xsink);
        if (*xsink) {
            return nullptr;
        }
    }
    return crlr_call_copy_done(n->copyWithArgs(na));
}

static AbstractQoreNode* crlr_mcall_copy(RuntimeConfig& rc, const MethodCallNode* m, ExceptionSink* xsink) {
    assert(xsink);
    QoreListNode* args = const_cast<QoreListNode*>(m->getArgs());
    if (args) {
        ReferenceHolder<QoreListNode> args_holder(crlr_list_copy(rc, args, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        args = args_holder.release();
    }
    return crlr_call_copy_done(new MethodCallNode(*m, args));
}

static AbstractQoreNode* crlr_smcall_copy(RuntimeConfig& rc, const StaticMethodCallNode* m, ExceptionSink* xsink) {
    assert(xsink);
    QoreListNode* args = const_cast<QoreListNode*>(m->getArgs());
    if (args) {
        ReferenceHolder<QoreListNode> args_holder(crlr_list_copy(rc, args, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        args = args_holder.release();
    }
    return crlr_call_copy_done(qore_make_function_call<StaticMethodCallNode>(m->getSemanticPolicy(), *m, args));
}

static AbstractQoreNode* call_ref_call_copy(RuntimeConfig& rc, const CallReferenceCallNode* n, ExceptionSink* xsink) {
    assert(xsink);
    ValueHolder exp(copy_value_and_resolve_lvar_refs(rc, n->getExp(), xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    QoreListNode* args = const_cast<QoreListNode*>(n->getArgs());
    if (args) {
        ReferenceHolder<QoreListNode> args_holder(crlr_list_copy(rc, args, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        args = args_holder.release();
    }
    CallReferenceCallNode* call = qore_make_reference_call(n->getSemanticPolicy(), n->loc, exp.release(), args);
    // a named call keeps the names of its arguments
    call->setRuntimeArgNames(n->getRuntimeArgNames());
    return call;
}

//! Copies a parse list of arguments with the values of the local variables of the starting code; nullptr if none
static QoreParseListNode* crlr_parse_args_copy(RuntimeConfig& rc, const QoreParseListNode* args,
        ExceptionSink* xsink) {
    return args ? crlr_list_copy(rc, args, xsink) : nullptr;
}

//! Copies a new expression (a NT_SCOPE_REF node); the new thread constructs the value with the arguments copied
/** The arguments are taken when the thread starts, as those of a call are; a node of a type that takes none is
    returned as it is
*/
static QoreValue crlr_new_copy(RuntimeConfig& rc, const QoreValue& n, ExceptionSink* xsink) {
    const AbstractQoreNode* node = n.getInternalNode();
    if (auto* soc = dynamic_cast<const ScopedObjectCallNode*>(node)) {
        QoreListNode* args = const_cast<QoreListNode*>(soc->getArgs());
        if (args) {
            ReferenceHolder<QoreListNode> args_holder(crlr_list_copy(rc, args, xsink), xsink);
            if (*xsink) {
                return QoreValue();
            }
            args = args_holder.release();
        }
        return qore_make_function_call<ScopedObjectCallNode>(soc->getSemanticPolicy(), *soc, args);
    }
    if (auto* nhd = dynamic_cast<const NewHashDeclNode*>(node)) {
        ReferenceHolder<QoreParseListNode> args(crlr_parse_args_copy(rc, nhd->args, xsink), xsink);
        return *xsink ? QoreValue() : QoreValue(qore_make_new_complex<NewHashDeclNode>(nhd->getSemanticPolicy(), *nhd, args.release()));
    }
    if (auto* nch = dynamic_cast<const NewComplexHashNode*>(node)) {
        ReferenceHolder<QoreParseListNode> args(crlr_parse_args_copy(rc, nch->args, xsink), xsink);
        return *xsink ? QoreValue() : QoreValue(qore_make_new_complex<NewComplexHashNode>(nch->getSemanticPolicy(), *nch, args.release()));
    }
    if (auto* ncl = dynamic_cast<const NewComplexListNode*>(node)) {
        ValueHolder args(copy_value_and_resolve_lvar_refs(rc, ncl->args, xsink), xsink);
        return *xsink ? QoreValue() : QoreValue(qore_make_new_complex<NewComplexListNode>(ncl->getSemanticPolicy(), *ncl, args.release()));
    }
    if (auto* ncb = dynamic_cast<const NewComplexBufferNode*>(node)) {
        ValueHolder args(copy_value_and_resolve_lvar_refs(rc, ncb->args, xsink), xsink);
        return *xsink ? QoreValue() : QoreValue(new NewComplexBufferNode(*ncb, args.release()));
    }
    return n.refSelf();
}

//! Copies a reference to a method of an object given by an expression: the expression is taken when the thread starts
/** A reference to a method of \c self is returned as it is: it is evaluated in the new thread, which has no object
    context, as in every execution mode (OBJECT-ERROR, whose message says to take the reference before the
    background operator)
*/
static QoreValue crlr_objmethref_copy(RuntimeConfig& rc, const QoreValue& n, ExceptionSink* xsink) {
    auto* omr = dynamic_cast<const ParseObjectMethodReferenceNode*>(n.getInternalNode());
    if (!omr) {
        return n.refSelf();
    }
    ValueHolder exp(copy_value_and_resolve_lvar_refs(rc, omr->getExp(), xsink), xsink);
    return *xsink ? QoreValue() : QoreValue(new ParseObjectMethodReferenceNode(*omr, exp.release()));
}

QoreValue copy_value_and_resolve_lvar_refs(const QoreValue& n, ExceptionSink* xsink) {
    RuntimeConfig& rc = rc_get_current_ref();
    return copy_value_and_resolve_lvar_refs(rc, n, xsink);
}

namespace {
//! Sets whether the copy in progress is copying the access path of an lvalue, for as long as it exists
class BackgroundLValuePathHelper {
public:
    BackgroundLValuePathHelper(BackgroundClosureCaptureHelper* copy, bool path) : copy(copy),
            prev(copy ? copy->setLValuePath(path) : false) {
    }

    ~BackgroundLValuePathHelper() {
        if (copy) {
            copy->setLValuePath(prev);
        }
    }

    BackgroundLValuePathHelper(const BackgroundLValuePathHelper&) = delete;
    BackgroundLValuePathHelper& operator=(const BackgroundLValuePathHelper&) = delete;

private:
    BackgroundClosureCaptureHelper* copy;
    bool prev;
};
}

QoreValue copy_lvalue_and_resolve_lvar_refs(const QoreValue& n, ExceptionSink* xsink) {
    BackgroundLValuePathHelper ph(background_closure_capture_helper, true);
    return copy_value_and_resolve_lvar_refs(n, xsink);
}

QoreValue copy_value_and_resolve_lvar_refs_not_lvalue(const QoreValue& n, ExceptionSink* xsink) {
    BackgroundLValuePathHelper ph(background_closure_capture_helper, false);
    return copy_value_and_resolve_lvar_refs(n, xsink);
}

//! Returns true if the node is a step of an lvalue's access path, whose first operand is the next step
static bool qore_background_lvalue_path_step(const AbstractQoreNode* node) {
    return qore_exact_node_cast<QoreSquareBracketsOperatorNode>(node)
        || dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(node)
        || dynamic_cast<const QoreSquareBracketsRangeOperatorNode*>(node)
        || dynamic_cast<const QoreCastOperatorNode*>(node);
}

//! Copies a node of an lvalue's access path (see copy_lvalue_and_resolve_lvar_refs())
/** @return true if the node was copied (or an exception was raised), false if it is copied as any other value
*/
static bool qore_copy_background_lvalue_path(RuntimeConfig& rc, const QoreValue& n, QoreValue& rv,
        ExceptionSink* xsink) {
    const QoreTypeInfo* type_info = nullptr;
    switch (n.getType()) {
        case NT_VARREF: {
            const VarRefNode* var_ref = n.get<const VarRefNode>();
            // a global variable is shared with the thread; it is not taken
            if (var_ref->getType() == VT_GLOBAL) {
                return false;
            }
            type_info = var_ref->getParseTypeInfo();
            break;
        }
        case NT_SELF_VARREF:
            type_info = n.get<const SelfVarrefNode>()->getParseTypeInfo();
            break;
        case NT_PARSE_LIST:
            // the lvalues of a list assignment
            return false;
        case NT_OPERATOR:
            if (qore_background_lvalue_path_step(n.getInternalNode())) {
                return false;
            }
            // fallthrough
        default: {
            // any other expression is a value: its operands are not steps of the path
            BackgroundLValuePathHelper ph(background_closure_capture_helper, false);
            rv = copy_value_and_resolve_lvar_refs(rc, n, xsink);
            return true;
        }
    }
    // the root of the path: the value that the thread takes, as an lvalue of the variable's declared type
    ValueEvalRefHolder vh(rc, n, xsink);
    if (*xsink) {
        return true;
    }
    // the value is released by the check if it raises an exception
    QoreValue v = check_background_closure_capture(vh.takeReferencedValue(), xsink);
    if (*xsink) {
        return true;
    }
    rv = new BackgroundLValueRootNode(n.get<const ParseNode>()->loc, v, type_info);
    return true;
}

namespace {
//! Counts an operator that binds implicit arguments around the operand being copied, for as long as it exists
/** The count is that of the copy in progress (BackgroundClosureCaptureHelper), so a background expression that code
    evaluated by the copy starts is copied with its own.
*/
class BackgroundBoundImplicitHelper {
public:
    BackgroundBoundImplicitHelper(BackgroundClosureCaptureHelper* copy) : copy(copy) {
        if (copy) {
            copy->enterBoundImplicit();
        }
    }

    ~BackgroundBoundImplicitHelper() {
        if (copy) {
            copy->leaveBoundImplicit();
        }
    }

    BackgroundBoundImplicitHelper(const BackgroundBoundImplicitHelper&) = delete;
    BackgroundBoundImplicitHelper& operator=(const BackgroundBoundImplicitHelper&) = delete;

private:
    BackgroundClosureCaptureHelper* copy;
};
}

QoreValue copy_value_and_resolve_lvar_refs_bound_implicit(const QoreValue& n, ExceptionSink* xsink) {
    // a background expression is copied only by the background operator (do_op_background()), or to compile it
    assert(background_closure_capture_helper || background_start_value_param);
    BackgroundBoundImplicitHelper bh(background_closure_capture_helper);
    ++background_param_bound_implicit;
    QoreValue rv = copy_value_and_resolve_lvar_refs(n, xsink);
    --background_param_bound_implicit;
    return rv;
}

static thread_local LexicalParsePolicyHelper* current_lexical_parse_policy = nullptr;

LexicalParsePolicyHelper::LexicalParsePolicyHelper(LexicalSemanticPolicy policy)
        : owned_policy(policy), policy(&owned_policy), pgm(getProgram()), previous(current_lexical_parse_policy) {
    current_lexical_parse_policy = this;
}

LexicalParsePolicyHelper::LexicalParsePolicyHelper(const LexicalSemanticPolicy* policy)
        : policy(policy), pgm(getProgram()), previous(current_lexical_parse_policy) {
    current_lexical_parse_policy = this;
}

LexicalParsePolicyHelper::~LexicalParsePolicyHelper() {
    current_lexical_parse_policy = previous;
}

bool LexicalParsePolicyHelper::capture(LexicalSemanticPolicy& policy) {
    if (!current_lexical_parse_policy || current_lexical_parse_policy->pgm != getProgram()) {
        return false;
    }
    policy = current_lexical_parse_policy->policy ? *current_lexical_parse_policy->policy : LexicalSemanticPolicy();
    return true;
}

void ParseNode::captureSemanticPolicy() {
    if (!semantic_policy_bound) {
        // Parser results are explicitly bound. Synthesized replacements inherit the owning operation;
        // native-created code without a source descriptor keeps the canonical default.
        LexicalParsePolicyHelper::capture(semantic_policy);
        semantic_policy_bound = true;
    }
}

void ParseNode::bindSemanticPolicy(QoreValue value, LexicalSemanticPolicy policy) {
    if (value.hasNode()) {
        auto* node = dynamic_cast<ParseNode*>(value.getInternalNode());
        if (node && !node->semantic_policy_bound) {
            node->semantic_policy = policy;
            node->semantic_policy_bound = true;
        }
    }
}

namespace {
//! Sets the function that gives the variables of a copy that is compiled, for as long as it exists
/** The code can be compiled while the thread copies another background expression to run it, whose state does not
    apply to this copy
*/
class BackgroundStartValueParamHelper {
public:
    BackgroundStartValueParamHelper(const background_start_value_param_t& get_param)
            : prev_param(background_start_value_param), prev_capture(background_closure_capture_helper),
            prev_bound_implicit(background_param_bound_implicit) {
        background_start_value_param = &get_param;
        background_param_bound_implicit = 0;
        background_closure_capture_helper = nullptr;
    }

    ~BackgroundStartValueParamHelper() {
        background_start_value_param = prev_param;
        background_closure_capture_helper = prev_capture;
        background_param_bound_implicit = prev_bound_implicit;
    }

    BackgroundStartValueParamHelper(const BackgroundStartValueParamHelper&) = delete;
    BackgroundStartValueParamHelper& operator=(const BackgroundStartValueParamHelper&) = delete;

private:
    const background_start_value_param_t* prev_param;
    BackgroundClosureCaptureHelper* prev_capture;
    unsigned prev_bound_implicit;
};
}

QoreValue copy_background_with_params(const QoreValue& n, const background_start_value_param_t& get_param,
        ExceptionSink* xsink) {
    BackgroundStartValueParamHelper ph(get_param);
    ValueHolder rv(copy_value_and_resolve_lvar_refs(n, xsink), xsink);
    return *xsink ? QoreValue() : rv.release();
}

//! Copies an expression that is taken when the thread starts, for a copy that is compiled
/** The expressions are given to the function in the order in which the AST interpreter evaluates them

    @return true if \a n is such an expression, false if it is copied as any other one
*/
static bool qore_copy_background_start_value(const QoreValue& n, QoreValue& rv) {
    switch (n.getType()) {
        case NT_VARREF: {
            if (n.get<const VarRefNode>()->getType() == VT_GLOBAL) {
                break;
            }
            rv = (*background_start_value_param)(n);
            return true;
        }
        case NT_IMPLICIT_ARG:
        case NT_IMPLICIT_ELEMENT:
            // those of an operator in the expression that binds its own are evaluated in the new thread
            if (background_param_bound_implicit) {
                break;
            }
            // fall through
        case NT_SELF_VARREF:
        case NT_FIND:
        case NT_PARSEREFERENCE:
        case NT_CLOSURE:
            // the variables that it names are not variables of the copy
            rv = (*background_start_value_param)(n);
            return true;
        case NT_RUNTIME_CLOSURE:
            break;
        default:
            return false;
    }
    rv = n.refSelf();
    return true;
}

static QoreValue copy_value_and_resolve_lvar_refs_impl(RuntimeConfig& rc, const QoreValue& n, ExceptionSink* xsink) {
    if (!n.hasNode()) {
        return n.refSelf();
    }

    if (background_start_value_param) {
        QoreValue rv;
        if (qore_copy_background_start_value(n, rv)) {
            return rv;
        }
    }

    // the access path of the lvalue of an lvalue operator (issue #5723)
    if (background_closure_capture_helper && background_closure_capture_helper->inLValuePath()) {
        QoreValue rv;
        if (qore_copy_background_lvalue_path(rc, n, rv, xsink)) {
            return rv;
        }
    }

    switch (n.getType()) {
        // a list or hash that is a value, such as that of a constant, has nothing to resolve and is passed on as the
        // value of a variable is, without a copy
        case NT_LIST:
            if (n.getInternalNode()->is_value()) {
                break;
            }
            return crlr_list_copy(rc, n.get<const QoreListNode>(), xsink);

        case NT_PARSE_LIST:
            return crlr_list_copy(rc, n.get<const QoreParseListNode>(), xsink);

        case NT_HASH:
            if (n.getInternalNode()->is_value()) {
                break;
            }
            return crlr_hash_copy(rc, n.get<const QoreHashNode>(), xsink);

        case NT_PARSE_HASH:
            return crlr_hash_copy(rc, n.get<const QoreParseHashNode>(), xsink);

        case NT_OPERATOR:
            return n.get<const QoreOperatorNode>()->copyBackground(xsink);

        case NT_SELF_CALL:
            return crlr_selfcall_copy(rc, n.get<const SelfFunctionCallNode>(), xsink);

        case NT_SELF_VARREF:
            {
                ValueEvalRefHolder vh(rc, n, xsink);
                return *xsink ? QoreValue() : check_background_closure_capture(vh.takeReferencedValue(), xsink);
            }

        case NT_FUNCTION_CALL:
        case NT_PROGRAM_FUNC_CALL:
            return crlr_fcall_copy(rc, n.get<const FunctionCallNode>(), xsink);

        case NT_FIND:
            {
                ValueEvalRefHolder vh(rc, n, xsink);
                return *xsink ? QoreValue() : check_background_closure_capture(vh.takeReferencedValue(), xsink);
            }

        case NT_VARREF: {
            const VarRefNode* var_ref = n.get<const VarRefNode>();
            if (var_ref->getType() != VT_GLOBAL) {
                ValueEvalRefHolder vh(rc, n, xsink);
                return *xsink ? QoreValue() : check_background_closure_capture(vh.takeReferencedValue(), xsink);
            }
            break;
        }

        case NT_FUNCREFCALL:
            return call_ref_call_copy(rc, n.get<const CallReferenceCallNode>(), xsink);

        case NT_IMPLICIT_ARG:
        case NT_IMPLICIT_ELEMENT:
            // the implicit arguments and the implicit element ($1, $$, $#) of the code that starts the thread are
            // evaluated here, as its local variables are: the new thread does not have them; those of an operator
            // in the expression that binds its own are kept (copy_value_and_resolve_lvar_refs_bound_implicit())
            if (!background_closure_capture_helper || !background_closure_capture_helper->inBoundImplicit()) {
                ValueEvalRefHolder vh(rc, n, xsink);
                return *xsink ? QoreValue() : check_background_closure_capture(vh.takeReferencedValue(), xsink);
            }
            break;

        case NT_METHOD_CALL:
            return crlr_mcall_copy(rc, n.get<const MethodCallNode>(), xsink);

        case NT_SCOPE_REF:
            return crlr_new_copy(rc, n, xsink);

        case NT_OBJMETHREF:
            return crlr_objmethref_copy(rc, n, xsink);

        case NT_STATIC_METHOD_CALL:
            return crlr_smcall_copy(rc, n.get<const StaticMethodCallNode>(), xsink);

        case NT_PARSEREFERENCE:
            return check_background_closure_capture(n.get<const ParseReferenceNode>()->evalToIntermediate(rc, xsink),
                xsink);

        case NT_CLOSURE:
            return check_background_closure_capture(n.get<const QoreClosureParseNode>()->evalBackground(xsink),
                xsink);

        case NT_RUNTIME_CLOSURE:
            return check_background_closure_capture(n.refSelf(), xsink);
    }

    return n.refSelf();
}

// Preserve lexical policy when executable code is copied for a background thread.
QoreValue copy_value_and_resolve_lvar_refs(RuntimeConfig& rc, const QoreValue& n, ExceptionSink* xsink) {
    QoreValue copy = copy_value_and_resolve_lvar_refs_impl(rc, n, xsink);
    // Background clones bypass parse initialization, including clones made while copying an lvalue path.
    // Only newly created code is written here; shared original nodes remain immutable.
    if (copy.hasNode() && n.hasNode() && copy.getInternalNode() != n.getInternalNode()) {
        if (auto* target = dynamic_cast<ParseNode*>(copy.getInternalNode())) {
            if (const auto* source = dynamic_cast<const ParseNode*>(n.getInternalNode())) {
                target->copySemanticPolicy(*source);
                // a copy that is compiled is lowered with what the parser knows of the original; the expression that
                // stands for a value taken when the thread starts has its analysis from the lowering
                if (background_start_value_param && !target->isParseInitialized()) {
                    target->setParseAnalysis(source->getParseAnalysis());
                }
            }
        }
    }
    return copy;
}

// Default implementation - forwards to non-RuntimeConfig version for backwards compatibility
QoreValue AbstractQoreNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalImpl(needs_deref, xsink);
}

void SimpleQoreNode::deref() {
    if (there_can_be_only_one) {
        assert(is_unique());
        return;
    }

    if (ROdereference()) {
        // a parse node is a simple node that holds nested code (see qore_release_simple_node())
        if (qore_is_code_node_type(type)) {
            qore_release_simple_node(this);
        } else {
            delete this;
        }
    }
}

namespace {
//! A release deferred to the outermost release of the thread; see QORE_RELEASE_RECURSION_DEPTH
struct DeferredRelease {
    enum class Kind : unsigned char {
        //! a node: derefImpl() is called and the node deleted if it returns true
        Node,
        //! a node with no derefImpl() to call: it is deleted
        SimpleNode,
        //! a statement: it is deleted
        Statement,
        //! a subclass's reference to a base class (a QoreClass handle): it is released
        BaseClass,
        //! a hashdecl's reference to its parent hashdecl: it is released
        ParentHashDecl,
    };

    void* ptr;
    Kind kind;
};

//! The nested releases of a thread
/** It has no destructor: a thread's thread-local objects are destroyed before the releases that the end of the
    thread or of the process still makes (at exit(), the destructors of static objects run after those of the main
    thread's thread-local objects, and release the code of the Programs that they hold), which would then use a
    destroyed state.  The list of deferred releases exists only while the outermost release makes them.
*/
struct ReleaseState {
    //! the number of releases in progress on the thread's stack
    unsigned depth;
    //! the releases nested too deeply to make on the stack, made by the outermost release; nullptr when there are none
    std::vector<DeferredRelease>* deferred;
};
static_assert(std::is_trivially_destructible<ReleaseState>::value, "the release state of a thread is used until "
    "the thread's last release, after its thread-local objects have been destroyed");

thread_local ReleaseState t_release = {0, nullptr};
}

//! Makes releases; a friend of AbstractQoreNode, whose destructor is protected
class QoreNodeReleaser {
public:
    //! Makes a release, which can release nested values and statements in turn
    DLLLOCAL static void releaseNow(const DeferredRelease& r, ExceptionSink* xsink) {
        switch (r.kind) {
            case DeferredRelease::Kind::Node: {
                AbstractQoreNode* n = static_cast<AbstractQoreNode*>(r.ptr);
                if (n->derefImpl(xsink)) {
                    delete n;
                }
                break;
            }
            case DeferredRelease::Kind::SimpleNode:
                delete static_cast<AbstractQoreNode*>(r.ptr);
                break;
            case DeferredRelease::Kind::Statement:
                delete static_cast<AbstractStatement*>(r.ptr);
                break;
            case DeferredRelease::Kind::BaseClass:
                qore_class_private::derefClass(*static_cast<QoreClass*>(r.ptr), false, false, false);
                break;
            case DeferredRelease::Kind::ParentHashDecl:
                static_cast<typed_hash_decl_private*>(r.ptr)->deref();
                break;
        }
    }
};

namespace {
//! Counts a release in progress on the thread's stack for as long as it exists
class ReleaseDepthHelper {
public:
    ReleaseDepthHelper(ReleaseState& state) : state(state) {
        ++state.depth;
    }

    ~ReleaseDepthHelper() {
        assert(state.depth);
        --state.depth;
    }

    ReleaseDepthHelper(const ReleaseDepthHelper&) = delete;
    ReleaseDepthHelper& operator=(const ReleaseDepthHelper&) = delete;

private:
    ReleaseState& state;
};

//! Makes a release now, or defers it if the thread's stack already holds too many nested releases
/** The outermost release of the thread makes the deferred releases one at a time, each from a shallow stack, before
    it returns, so everything a release frees is freed when it returns, as without deferral; only the order changes,
    and only for what is nested more than QORE_RELEASE_RECURSION_DEPTH levels deep.
*/
void release(const DeferredRelease& r, ExceptionSink* xsink) {
    ReleaseState& state = t_release;
    if (state.depth >= QORE_RELEASE_RECURSION_DEPTH) {
        if (!state.deferred) {
            state.deferred = new std::vector<DeferredRelease>;
        }
        state.deferred->push_back(r);
        return;
    }
    {
        ReleaseDepthHelper rdh(state);
        QoreNodeReleaser::releaseNow(r, xsink);
    }
    if (state.depth || !state.deferred) {
        return;
    }
    // the outermost release makes the deferred releases; the depth counts one level, so that what each of them
    // releases in turn nests on the stack up to the same bound and defers the rest to this loop
    ReleaseDepthHelper rdh(state);
    // the list is freed when the last deferred release has been made; if one throws, the rest stay for the next
    // outermost release
    struct DeferredListHelper {
        ReleaseState& state;
        ~DeferredListHelper() {
            if (state.deferred->empty()) {
                delete state.deferred;
                state.deferred = nullptr;
            }
        }
    } dlh{state};
    // a deferred release can have been requested with an exception sink by a nested release when the outermost
    // release has none, as a statement's has not: an exception it raises is then handled as an unhandled exception
    ExceptionSink local_xsink;
    ExceptionSink* drain_xsink = xsink ? xsink : &local_xsink;
    while (!state.deferred->empty()) {
        DeferredRelease next = state.deferred->back();
        state.deferred->pop_back();
        QoreNodeReleaser::releaseNow(next, drain_xsink);
    }
}
}

void qore_release_node(AbstractQoreNode* node, ExceptionSink* xsink) {
    release(DeferredRelease{node, DeferredRelease::Kind::Node}, xsink);
}

void qore_release_simple_node(AbstractQoreNode* node) {
    release(DeferredRelease{node, DeferredRelease::Kind::SimpleNode}, nullptr);
}

void qore_delete_statement(AbstractStatement* statement) {
    if (statement) {
        release(DeferredRelease{statement, DeferredRelease::Kind::Statement}, nullptr);
    }
}

void qore_release_base_class(QoreClass* qc) {
    release(DeferredRelease{qc, DeferredRelease::Kind::BaseClass}, nullptr);
}

void qore_release_parent_hashdecl(typed_hash_decl_private* parent) {
    release(DeferredRelease{parent, DeferredRelease::Kind::ParentHashDecl}, nullptr);
}

QoreValue SimpleValueQoreNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
   assert(false);
   return QoreValue();
}

QoreValue SimpleValueQoreNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
   assert(false);
   return QoreValue();
}

AbstractQoreNode* UniqueValueQoreNode::realCopy() const {
   return const_cast<UniqueValueQoreNode*>(this);
}

int64 get_ms_zero(const QoreValue& n) {
    if (n.isNothing())
        return -1;
    if (n.getType() == NT_DATE)
        return n.get<const DateTimeNode>()->getRelativeMilliseconds();
    return n.getAsBigInt();
}

bool needs_scan(const AbstractQoreNode* n) {
    if (!n)
        return false;

    switch (n->getType()) {
        case NT_LIST: return qore_list_private::needsScan(*static_cast<const QoreListNode*>(n));
        case NT_HASH: return qore_hash_private::needsScan(*static_cast<const QoreHashNode*>(n));
        case NT_OBJECT: return true;
        case NT_RUNTIME_CLOSURE: return static_cast<const QoreClosureBase*>(n)->needsScan();
        case NT_FUNCREF: {
            // a sandbox-bound callback, or the value of a reference to a pseudo-method (issue #995)
            const AbstractQoreNode* held = qore_get_call_reference_scan_node(n);
            return held && needs_scan(held);
        }
        case NT_REFERENCE: return lvalue_ref::get(static_cast<const ReferenceNode*>(n))->needsScan();
    }

    return false;
}

std::atomic<bool> qore_weak_ever_pinned{false};
std::atomic<bool> qore_weak_behind_opaque{false};

void qore_weak_set_behind_opaque() noexcept {
    if (!qore_weak_behind_opaque.load(std::memory_order_relaxed)) {
        qore_weak_behind_opaque.store(true, std::memory_order_seq_cst);
    }
}

//! sets qore_weak_ever_pinned: before the container is pinned, so that a thread that sees a pinned container sees the
//! flag, and before a weak assignment reads the reference count of its container, so that a reader that finds the flag
//! not set has a reference that the weak assignment sees (qore#9670); sequentially consistent for that reason, and
//! tested first so that the cache line of a flag that is set already is not written (qore#8936)
static inline void weak_note_ever_pinned() {
    if (!qore_weak_ever_pinned.load(std::memory_order_relaxed)) {
        qore_weak_ever_pinned.store(true, std::memory_order_seq_cst);
    }
}

void qore_weak_target_pin(const QoreValue& v) {
    switch (v.getType()) {
        case NT_LIST:
            weak_note_ever_pinned();
            qore_list_private::pin(*v.get<const QoreListNode>());
            break;
        case NT_HASH:
            weak_note_ever_pinned();
            qore_hash_private::pin(*v.get<const QoreHashNode>());
            break;
        default:
            break;
    }
}

bool qore_weak_shared_container(const AbstractQoreNode* n) {
    return n->getType() == NT_LIST ? qore_list_private::weakShared(*static_cast<const QoreListNode*>(n))
        : qore_hash_private::weakShared(*static_cast<const QoreHashNode*>(n));
}

bool qore_weak_shared_local_container(const AbstractQoreNode* n) {
    // the count of the weak references first, which is zero for nearly every container; a container with no other
    // strong holder is moved into the local variable, not shared: it keeps its identity, and the weak references follow
    // it (David, qore#7342)
    return qore_weak_shared_container(n) && !n->is_unique();
}

bool qore_weak_designated_container(const AbstractQoreNode* n) {
    switch (n->getType()) {
        case NT_LIST:
            return qore_list_private::weakShared(*static_cast<const QoreListNode*>(n));
        case NT_HASH:
            return qore_hash_private::weakShared(*static_cast<const QoreHashNode*>(n));
        default:
            return false;
    }
}

std::atomic<unsigned> qore_weak_container_holders{0};

void qore_weak_holder(const AbstractQoreNode* n, int dt) {
    // the global count is raised before the container's and released after it, so that it is never zero while a
    // container counts a weak reference (see qore_weak_container_holders)
    if (dt > 0) {
        qore_weak_container_holders.fetch_add(1, std::memory_order_relaxed);
    }
    if (n->getType() == NT_LIST) {
        qore_list_private::weakHolder(*static_cast<const QoreListNode*>(n), dt);
    } else {
        assert(n->getType() == NT_HASH);
        qore_hash_private::weakHolder(*static_cast<const QoreHashNode*>(n), dt);
    }
    // a container that a weak reference designates can be changed in place, without a write of the members of the
    // object that holds it: a check of a published value that reads it marks nothing, and the marks of the checks
    // that ran are made invalid (qore#8992)
    if (dt > 0) {
        qore_publication_note_weak_holder();
    }
    if (dt < 0) {
        assert(qore_weak_container_holders.load(std::memory_order_relaxed));
        qore_weak_container_holders.fetch_sub(1, std::memory_order_relaxed);
    }
}

//! returns the weak_holders word of the list or hash \a n (QoreWeakSourceWord)
static std::atomic<unsigned>& weak_source_word(const AbstractQoreNode* n) {
    if (n->getType() == NT_LIST) {
        return qore_list_private::weakHoldersWord(*static_cast<const QoreListNode*>(n));
    }
    assert(n->getType() == NT_HASH);
    return qore_hash_private::weakHoldersWord(*static_cast<const QoreHashNode*>(n));
}

//! returns true if the list or hash \a n is pinned
[[maybe_unused]] static bool weak_source_pinned(const AbstractQoreNode* n) {
    return n->getType() == NT_LIST ? qore_list_private::isPinned(*static_cast<const QoreListNode*>(n))
        : qore_hash_private::isPinned(*static_cast<const QoreHashNode*>(n));
}

#ifdef DEBUG
unsigned qore_dbg_weak_source_word(const AbstractQoreNode* n) {
    return weak_source_word(n).load(std::memory_order_seq_cst);
}
#endif

bool qore_weak_source_hold(const AbstractQoreNode* n) {
    // raised before the container's, as by qore_weak_holder(); sequentially consistent, as the read of the global
    // count by a store without the share test (qore_weak_source_share()) and by the share tests (qore_weak_shared())
    weak_note_ever_pinned();
    qore_weak_container_holders.fetch_add(1, std::memory_order_seq_cst);
    return QoreWeakSourceWord::hold(weak_source_word(n));
}

void qore_weak_source_unhold(const AbstractQoreNode* n) {
    QoreWeakSourceWord::release(weak_source_word(n));
    assert(qore_weak_container_holders.load(std::memory_order_relaxed));
    qore_weak_container_holders.fetch_sub(1, std::memory_order_relaxed);
}

//! returns true if a weak reference that exists designates the list or hash \a n
static bool weak_source_designated(const AbstractQoreNode* n) {
    return n->getType() == NT_LIST ? qore_list_private::weakDesignated(*static_cast<const QoreListNode*>(n))
        : qore_hash_private::weakDesignated(*static_cast<const QoreHashNode*>(n));
}

bool qore_weak_source_hold_counted(const AbstractQoreNode* n) {
    // without a write for a container that no weak reference designates
    if (!weak_source_designated(n)) {
        return false;
    }
    qore_weak_source_hold(n);
    // read again, as the last weak reference can have been released before the count was raised
    if (weak_source_designated(n)) {
        return true;
    }
    qore_weak_source_unhold(n);
    return false;
}

bool qore_weak_source_open(const AbstractQoreNode* n) {
    return QoreWeakSourceWord::open(weak_source_word(n));
}

bool qore_weak_source_close(const AbstractQoreNode* n, bool unique) {
    if (unique) {
#ifdef DEBUG
        // the point between the test that the variable holds it alone and the mark
        qore_dbg_weak_source_designating_point(n);
#endif
        // the mark is only set on a pinned container
        assert(weak_source_pinned(n));
    }
    return QoreWeakSourceWord::close(weak_source_word(n), unique);
}

bool qore_weak_source_designate_copy(const AbstractQoreNode* n) {
#ifdef DEBUG
    // the point between the copy, which the variable holds, and the mark
    qore_dbg_weak_source_designating_point(n);
#endif
    assert(weak_source_pinned(n));
    return QoreWeakSourceWord::designateCopy(weak_source_word(n));
}

void qore_weak_source_share_container(const AbstractQoreNode* n) {
    if (!n) {
        return;
    }
    qore_type_t t = n->getType();
    if (t == NT_LIST || t == NT_HASH) {
        QoreWeakSourceWord::share(weak_source_word(n));
    }
}

QoreValue qore_weak_share_copy(QoreValue v, ExceptionSink* xsink) {
    ExceptionSink local_xsink;
    if (!xsink) {
        xsink = &local_xsink;
    }
    // the original keeps its other holder (the one that the weak reference designates it in), so releasing this
    // reference does not free it
    ValueHolder orig(v, xsink);
    if (v.getType() == NT_LIST) {
        return v.get<const QoreListNode>()->copy();
    }
    assert(v.getType() == NT_HASH);
    return v.get<const QoreHashNode>()->copy();
}

QoreValue qore_weak_source_container(const QoreValue& v, QoreWeakSourceHold& hold) {
    AbstractQoreNode* copy;
    switch (v.getType()) {
        case NT_LIST: {
            const QoreListNode* l = v.get<const QoreListNode>();
            // designated now, not only pinned by an earlier weak reference (qore#9670)
            if (qore_list_private::isPinned(*l) && hold.takeCounted(l)) {
                return v.refSelf();
            }
            copy = l->realCopy();
            break;
        }
        case NT_HASH: {
            const QoreHashNode* h = v.get<const QoreHashNode>();
            if (qore_hash_private::isPinned(*h) && hold.takeCounted(h)) {
                return v.refSelf();
            }
            copy = h->realCopy();
            break;
        }
        default:
            return v.refSelf();
    }
    QoreValue rv(copy);
    qore_weak_target_pin(rv);
    return rv;
}

void qore_weak_target_pin_copy(const AbstractQoreNode* orig, const AbstractQoreNode* copy, bool registered_path) {
    switch (get_node_type(orig)) {
        case NT_LIST:
            if (qore_list_private::isPinned(*static_cast<const QoreListNode*>(orig))
                    && get_node_type(copy) == NT_LIST) {
                qore_list_private::pin(*static_cast<const QoreListNode*>(copy));
                // the copy stays in the registered graph only if the path that made it is one of the graph's
                if (registered_path
                        && qore_list_private::isWeakRegistered(*static_cast<const QoreListNode*>(orig))) [[unlikely]] {
                    qore_list_private::markWeakRegistered(*static_cast<const QoreListNode*>(copy));
                }
                // the copy takes the place of the original in its holder (qore#6948)
                if (qore_list_private::isRegistryReached(*static_cast<const QoreListNode*>(orig))) {
                    qore_list_private::markRegistryReached(*static_cast<const QoreListNode*>(copy));
                }
                // and so it does in a member of a lent object (qore#9701)
                if (qore_list_private::isLentReached(*static_cast<const QoreListNode*>(orig))) {
                    qore_list_private::markLentReached(*static_cast<const QoreListNode*>(copy));
                }
            }
            break;
        case NT_HASH:
            if (qore_hash_private::isPinned(*static_cast<const QoreHashNode*>(orig))
                    && get_node_type(copy) == NT_HASH) {
                qore_hash_private::pin(*static_cast<const QoreHashNode*>(copy));
                // as for a list
                if (registered_path
                        && qore_hash_private::isWeakRegistered(*static_cast<const QoreHashNode*>(orig))) [[unlikely]] {
                    qore_hash_private::markWeakRegistered(*static_cast<const QoreHashNode*>(copy));
                }
                if (qore_hash_private::isRegistryReached(*static_cast<const QoreHashNode*>(orig))) {
                    qore_hash_private::markRegistryReached(*static_cast<const QoreHashNode*>(copy));
                }
                // and so it does in a member of a lent object (qore#9701)
                if (qore_hash_private::isLentReached(*static_cast<const QoreHashNode*>(orig))) {
                    qore_hash_private::markLentReached(*static_cast<const QoreHashNode*>(copy));
                }
            }
            break;
        default:
            break;
    }
}

bool qore_weak_target_is_pinned(const AbstractQoreNode* n) {
    switch (get_node_type(n)) {
        case NT_LIST:
            return qore_list_private::isPinned(*static_cast<const QoreListNode*>(n));
        case NT_HASH:
            return qore_hash_private::isPinned(*static_cast<const QoreHashNode*>(n));
        default:
            return false;
    }
}

namespace {
// Small stack-backed worklist and seen set for container graph walks (qore#8936): avoids heap allocation in the common
// case of shallow or small graphs (flat hashes/lists, small nested containers) while spilling to std::vector and
// std::unordered_set for large graphs or deep DAGs so complexity remains O(N).
template <size_t WorkInline = 32, size_t SeenInline = 16>
struct SmallContainerGraphWalk {
    const AbstractQoreNode* small_work[WorkInline];
    size_t small_work_size = 0;
    std::vector<const AbstractQoreNode*> heap_work;

    const AbstractQoreNode* small_seen[SeenInline];
    size_t small_seen_size = 0;
    std::unique_ptr<std::unordered_set<const AbstractQoreNode*>> heap_seen;

    void push(const AbstractQoreNode* n) {
        if (heap_work.empty() && small_work_size < WorkInline) {
            small_work[small_work_size++] = n;
        } else {
            heap_work.push_back(n);
        }
    }

    const AbstractQoreNode* pop() {
        if (!heap_work.empty()) {
            const AbstractQoreNode* n = heap_work.back();
            heap_work.pop_back();
            return n;
        }
        return small_work[--small_work_size];
    }

    bool empty() const {
        return small_work_size == 0 && heap_work.empty();
    }

    // Returns true if n was not seen before (and records it), false if already seen.
    bool markSeen(const AbstractQoreNode* n) {
        if (!heap_seen) {
            for (size_t i = 0; i < small_seen_size; ++i) {
                if (small_seen[i] == n) {
                    return false;
                }
            }
            if (small_seen_size < SeenInline) {
                small_seen[small_seen_size++] = n;
                return true;
            }
            heap_seen = std::make_unique<std::unordered_set<const AbstractQoreNode*>>(
                small_seen, small_seen + small_seen_size);
        }
        return heap_seen->insert(n).second;
    }

    // Pushes direct list/hash children of container n onto the worklist without allocating an iterator.
    void pushChildren(const AbstractQoreNode* n) {
        if (n->getType() == NT_LIST) {
            const qore_list_private* lp = qore_list_private::get(*static_cast<const QoreListNode*>(n));
            for (size_t i = 0; i < lp->length; ++i) {
                const QoreValue& e = lp->entry[i];
                qore_type_t et = e.getType();
                if (et == NT_LIST || et == NT_HASH) {
                    push(e.getInternalNode());
                }
            }
        } else {
            const qore_hash_private* hp = qore_hash_private::get(*static_cast<const QoreHashNode*>(n));
            for (const HashMember* m : hp->member_list) {
                qore_type_t et = m->val.getType();
                if (et == NT_LIST || et == NT_HASH) {
                    push(m->val.getInternalNode());
                }
            }
        }
    }
};
} // namespace

void qore_weak_target_mark_pinned_graph(const QoreValue& v) {
    qore_type_t t = v.getType();
    // no list or hash was ever pinned in the process: there is nothing to mark, and a store into a registered member
    // or variable does not walk the value that it stores (a pin is permanent, so the flag is exact, qore#8936)
    if ((t != NT_LIST && t != NT_HASH) || !qore_weak_ever_pinned.load(std::memory_order_acquire)) {
        return;
    }
    // the lists and hashes of the value, without its objects (each one has the rule of its own registration) and
    // without the targets of weak references (another graph's); a container held more than once is visited once.
    // Every list and hash is visited: a container's scan count does not cover a pinned container that it holds through
    // an opaque reference, which the collector does not follow; this runs only for values stored in a registered
    // graph, so plain writes do not reach it
    // another thread can change a container of the graph through a weak reference: the walk borrows what the containers
    // hold, runs no code, releases nothing and takes no other lock, so the lock of these changes is held for all of it
    // (qore#9670)
    QoreWeakReadGuard guard(true);
    const AbstractQoreNode* root = v.getInternalNode();
    qore_weak_target_mark_registered_if_pinned(v);
    SmallContainerGraphWalk<> walk;
    walk.pushChildren(root);
    if (walk.empty()) {
        return;
    }
    if (root->reference_count() > 1) {
        walk.markSeen(root);
    }
    while (!walk.empty()) {
        const AbstractQoreNode* n = walk.pop();
        if (n->reference_count() > 1 && !walk.markSeen(n)) {
            continue;
        }
        QoreValue nv(const_cast<AbstractQoreNode*>(n));
        qore_weak_target_mark_registered_if_pinned(nv);
        walk.pushChildren(n);
    }
}

// true if a list or a hash of \a v (without the targets of weak references and the contents of objects) is designated
// by a weak reference
// \a prune: skips the contents of a container that does not need a scan: a designated container needs one, and every
// container on the path to it counts it (qore_weak_target_pin()), so there is none below it.  A container behind an
// opaque reference is not counted: nothing is skipped once one of those was pinned (qore_weak_behind_opaque)
// \a visited: if given, counts the containers of all walks of one operation, and the walk stops with true and an
// exception in \a xsink when the thread is cancelled or a limit has passed: true means that a container was found only
// if \a xsink has no exception, so the caller tests it before it uses the result
// \a max_entries: true is returned also if the containers searched have more entries than this
static bool qore_weak_graph_designated(const QoreValue& v, bool prune = false, ExceptionSink* xsink = nullptr,
        size_t* visited = nullptr, size_t max_entries = std::numeric_limits<size_t>::max()) {
    assert(!visited || xsink);
    // for a value that is only read (\a prune), a container that was ever pinned too, as for every view that must not
    // change (qore_stable_view_needs_copy(), qore#9670)
    auto found = [prune](const AbstractQoreNode* n) {
        return prune ? qore_weak_target_is_pinned(n) || qore_weak_designated_container(n)
            : qore_weak_designated_container(n);
    };
    qore_type_t t = v.getType();
    if (t != NT_LIST && t != NT_HASH) {
        return false;
    }
    const bool skip = prune && qore_weak_prune_by_scan_count();
    const AbstractQoreNode* root = v.getInternalNode();
    if (found(root)) {
        return true;
    }
    if (skip && !needs_scan(root)) {
        return false;
    }
    // returns true if the entries of the container are more than those left
    auto too_many = [&max_entries](const AbstractQoreNode* n) {
        const size_t size = n->getType() == NT_LIST ? static_cast<const QoreListNode*>(n)->size()
            : static_cast<const QoreHashNode*>(n)->size();
        if (size > max_entries) {
            return true;
        }
        max_entries -= size;
        return false;
    };
    if (too_many(root)) {
        return true;
    }
    SmallContainerGraphWalk<> walk;
    walk.pushChildren(root);
    if (walk.empty()) {
        return false;
    }
    if (root->reference_count() > 1) {
        walk.markSeen(root);
    }
    while (!walk.empty()) {
        const AbstractQoreNode* n = walk.pop();
        if (n->reference_count() > 1 && !walk.markSeen(n)) {
            continue;
        }
        // the walk can be made with the lock of the changes through weak references held
        if (visited && !(++*visited % 100) && qore_check_cancel(xsink, "weak reference search")) {
            return true;
        }
        if (found(n)) {
            return true;
        }
        if (skip && !needs_scan(n)) {
            continue;
        }
        if (too_many(n)) {
            return true;
        }
        walk.pushChildren(n);
    }
    return false;
}

void qore_weak_find_behind_opaque(const QoreValue& v, size_t max_entries) noexcept {
    try {
        if (!qore_weak_graph_designated(v, true, nullptr, nullptr, max_entries)) {
            return;
        }
    } catch (const std::bad_alloc&) {
        // not known: the walks then leave nothing out
    }
    qore_weak_set_behind_opaque();
}

//! the state of one qore_weak_detach_value() walk
/** A container that the value holds more than once (a directed acyclic graph of N containers can have 2^N paths to a
    leaf) is detached once: the result for it is kept here and returned, with a reference, for each further path, so
    that the work is linear in the number of distinct containers and the sharing of the value is kept (qore#8936).
    The keys are containers of the value being detached, which the caller holds for the whole walk, with the kind of
    reference that holds it (ordinary or opaque: a result keeps the kind of the reference that it replaces, as the
    other changes of a registered graph do).
*/
struct QoreWeakDetachState {
    ExceptionSink* xsink;
    std::unordered_map<uintptr_t, QoreValue> memo;
    // the containers visited by all walks, for the cancellation check
    size_t visited = 0;
    // what the walk gives up, which the caller releases with no lock held: a list or a hash that a weak reference
    // designates is read with the lock of the changes through weak references, so that the copy can hold the last
    // reference to a value that another thread replaced meanwhile (qore#9701)
    QoreWeakTargetHolder& held;
    // for a value that is stored in a public member of a lent object: no weak reference to a list or a hash is left in
    // the result (each one is replaced with a copy of what it designates) (qore#9701)
    const bool lent;
    //! true for a value that is only read (qore_weak_read_args()): the stack limits its depth, as it does for the code
    //! that reads it, instead of the depth that a registered graph takes
    const bool read;
    // the containers on the path to the current one, by the original (only for a lent object): weak references can
    // form a cycle, which cannot be copied
    std::unordered_set<const AbstractQoreNode*> path;
    // for a value that is only read: the lists and hashes that the value holds and that weak references in it
    // designate: in the result, these weak references designate the copies (retarget())
    std::unordered_set<const AbstractQoreNode*> internal;
    // the copies of the containers in internal, by the original
    std::unordered_map<const AbstractQoreNode*, AbstractQoreNode*> made;
    //! gets the copies of the containers that weak references designate, if set
    std::vector<AbstractQoreNode*>* designated_copies = nullptr;
    // the new weak references in the result, held by held, and the containers in internal that they designate until the
    // walk is done
    std::vector<std::pair<AbstractQoreNode*, const AbstractQoreNode*>> weak_copies;

    //! adds the lists and hashes that weak references in \a v designate and that \a v holds to internal
    /** @return 0 for OK, -1 if an exception was raised: the thread was cancelled or a limit has passed
    */
    DLLLOCAL int findInternalTargets(const QoreValue& v);

    //! lets the new weak references in the result designate the copies of their targets
    /** Called once the result is stored where it stays: a store of a list or a hash that a weak reference designates
        copies it (qore_store_needs_scan())
    */
    DLLLOCAL void retarget();

    DLLLOCAL QoreWeakDetachState(ExceptionSink* xs, QoreWeakTargetHolder& held, bool lent, bool read = false)
            : xsink(xs), held(held), lent(lent), read(read) {
    }

    //! gives up the results of a walk that ended without an exception: its value holds each of them
    DLLLOCAL void done() {
        for (auto& i : memo) {
            i.second.discard(xsink);
        }
        memo.clear();
    }

    //! gives up a value
    DLLLOCAL void release(QoreValue v) {
        if (v.hasNode()) {
            held.keep(v);
        } else {
            v.discard(xsink);
        }
    }

    //! the key of the container \a n held through \a v (nodes are aligned: the low bit is free)
    DLLLOCAL static uintptr_t key(const AbstractQoreNode* n, const QoreValue& v) {
        assert(!(reinterpret_cast<uintptr_t>(n) & 1));
        return reinterpret_cast<uintptr_t>(n) | (v.isOpaque() ? 1 : 0);
    }

    // the results are given up like the other values, whatever the outcome of the walk: the lock of the registered
    // graph can be held here
    DLLLOCAL ~QoreWeakDetachState() {
        for (auto& i : memo) {
            release(i.second);
        }
    }
};

int QoreWeakDetachState::findInternalTargets(const QoreValue& v) {
    std::unordered_set<const AbstractQoreNode*> strong;
    std::unordered_set<const AbstractQoreNode*> targets;
    std::vector<const AbstractQoreNode*> todo;
    auto add = [&](const QoreValue& e) {
        switch (e.getType()) {
            case NT_LIST:
            case NT_HASH:
                if (strong.insert(e.getInternalNode()).second) {
                    todo.push_back(e.getInternalNode());
                }
                break;
            case NT_WEAKREF_LIST:
                targets.insert(e.get<const WeakListReferenceNode>()->borrow());
                break;
            case NT_WEAKREF_HASH:
                targets.insert(e.get<const WeakHashReferenceNode>()->borrow());
                break;
            default:
                break;
        }
    };
    add(v);
    while (!todo.empty()) {
        // the walk is made with the lock of the changes through weak references held
        if (!(++visited % 100) && qore_check_cancel(xsink, "weak reference search")) {
            return -1;
        }
        const AbstractQoreNode* n = todo.back();
        todo.pop_back();
        if (n->getType() == NT_LIST) {
            ConstListIterator i(static_cast<const QoreListNode*>(n));
            while (i.next()) {
                add(i.getValue());
            }
        } else {
            ConstHashIterator i(static_cast<const QoreHashNode*>(n));
            while (i.next()) {
                add(i.get());
            }
        }
    }
    for (const AbstractQoreNode* n : targets) {
        if (strong.count(n)) {
            internal.insert(n);
        }
    }
    return 0;
}

void QoreWeakDetachState::retarget() {
    for (auto& i : weak_copies) {
        auto m = made.find(i.second);
        // the walk visits each container that the value holds
        assert(m != made.end());
        if (m == made.end()) {
            continue;
        }
        if (i.first->getType() == NT_WEAKREF_LIST) {
            static_cast<WeakListReferenceNode*>(i.first)->retarget(static_cast<QoreListNode*>(m->second));
        } else {
            static_cast<WeakHashReferenceNode*>(i.first)->retarget(static_cast<QoreHashNode*>(m->second));
        }
    }
    weak_copies.clear();
}

//! an owned value of a walk that qore_weak_detach_value() makes, given up as the walk gives up values
class QoreWeakDetachHolder {
public:
    DLLLOCAL QoreWeakDetachHolder(QoreWeakDetachState& st, QoreValue v = QoreValue()) : st(st), v(v) {
    }

    DLLLOCAL ~QoreWeakDetachHolder() {
        st.release(v);
    }

    QoreWeakDetachHolder(const QoreWeakDetachHolder&) = delete;
    QoreWeakDetachHolder& operator=(const QoreWeakDetachHolder&) = delete;

    DLLLOCAL void set(QoreValue n) {
        assert(!v.hasNode());
        v = n;
    }

    DLLLOCAL QoreValue release() {
        QoreValue rv = v;
        v = QoreValue();
        return rv;
    }

    DLLLOCAL explicit operator bool() const {
        return v.hasNode();
    }

    DLLLOCAL QoreValue& operator*() {
        return v;
    }

    DLLLOCAL QoreValue* operator->() {
        return &v;
    }

private:
    QoreWeakDetachState& st;
    QoreValue v;
};

//! the container on the path of a walk for a lent object
class QoreWeakDetachPath {
public:
    DLLLOCAL QoreWeakDetachPath(QoreWeakDetachState& st, const AbstractQoreNode* n) : st(st), n(n) {
        if (st.lent) {
            ok = st.path.insert(n).second;
        }
    }

    DLLLOCAL ~QoreWeakDetachPath() {
        if (st.lent && ok) {
            st.path.erase(n);
        }
    }

    QoreWeakDetachPath(const QoreWeakDetachPath&) = delete;
    QoreWeakDetachPath& operator=(const QoreWeakDetachPath&) = delete;

    //! false if the container is on the path already
    bool ok = true;

private:
    QoreWeakDetachState& st;
    const AbstractQoreNode* n;
};

const AbstractQoreNode* QoreWeakTargetHolder::readable(const AbstractQoreNode* n) {
    if (!qore_weak_ever_pinned.load(std::memory_order_seq_cst) || !qore_weak_designated_container(n)) [[likely]] {
        return n;
    }
    // the entry first, so that a failed allocation leaves no reference behind
    QoreValue& entry = add();
    entry = qore_weak_designated_snapshot(n, false, xsink);
    return entry.getInternalNode();
}

QoreValue qore_weak_designated_snapshot(const AbstractQoreNode* n, bool mark, ExceptionSink* xsink) {
    QoreWeakReadGuard guard(true);
    // a change that starts later sees the mark, as it is tested with this lock held
    if (mark) {
        qore_container_mark_lent(n);
    }
    // the copy takes references only: nothing is released with the lock held
    return n->getType() == NT_LIST ? QoreValue(static_cast<const QoreListNode*>(n)->copy())
        : QoreValue(static_cast<const QoreHashNode*>(n)->copy());
}

// returns a value that holds no container that a weak reference designates: such a container is copied, and so is
// each container on the path to it, which another holder may share; the value is returned with a reference of its own,
// and unchanged if nothing is designated below it
static QoreValue qore_weak_detach_value(const QoreValue& v, unsigned depth, QoreWeakDetachState& st) {
    qore_type_t t = v.getType();
    if (st.lent && (t == NT_WEAKREF_LIST || t == NT_WEAKREF_HASH)) {
        QoreWeakDetachHolder target(st, qore_weak_container_target(v));
        if (!target) {
            // freed: as it is read through the weak reference, an empty one
            return t == NT_WEAKREF_LIST ? QoreValue(v.get<const WeakListReferenceNode>()->lock())
                : QoreValue(v.get<const WeakHashReferenceNode>()->lock());
        }
        return qore_weak_detach_value(*target, depth, st);
    }
    if (!st.internal.empty() && (t == NT_WEAKREF_LIST || t == NT_WEAKREF_HASH)) {
        const AbstractQoreNode* target = t == NT_WEAKREF_LIST
            ? static_cast<const AbstractQoreNode*>(v.get<const WeakListReferenceNode>()->borrow())
            : static_cast<const AbstractQoreNode*>(v.get<const WeakHashReferenceNode>()->borrow());
        if (st.internal.count(target)) {
            // the entries first, so that a failed allocation leaves no reference behind; a copy is not the same node,
            // so the container is copied too
            st.weak_copies.emplace_back(nullptr, target);
            QoreValue& entry = st.held.add();
            AbstractQoreNode* copy = v.getInternalNode()->realCopy();
            entry = QoreValue(copy);
            st.weak_copies.back().first = copy;
            return entry.refSelf();
        }
    }
    if (t != NT_LIST && t != NT_HASH) {
        return v.refSelf();
    }
    ExceptionSink* xsink = st.xsink;
    if (st.read) {
        if (q_check_stack(xsink)) {
            return QoreValue();
        }
    } else if (depth > QORE_WEAK_DETACH_MAX_DEPTH) {
        xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "a value nested more than %d levels deep cannot be "
            "stored in %s while a weak reference designates a container that it holds",
            QORE_WEAK_DETACH_MAX_DEPTH, st.lent ? "an object that only its owner can give code or objects to"
            : "a registered graph");
        return QoreValue();
    }
    const AbstractQoreNode* n = v.getInternalNode();
    // see qore_weak_graph_designated()
    if (st.read && st.internal.empty() && qore_weak_prune_by_scan_count() && !needs_scan(n)
            && !qore_weak_designated_container(n)) {
        return v.refSelf();
    }
    // the walk runs with the write lock of the registered graph held: it stops when the thread is cancelled, a
    // sandbox limit passes or the program is interrupted; every container reached counts, the ones already detached too
    if (!(++st.visited % 100) && qore_check_cancel(xsink, "weak reference detach")) {
        return QoreValue();
    }
    QoreWeakDetachPath path(st, n);
    if (!path.ok) {
        xsink->raiseException("SANDBOX-REGISTRATION-ERROR", "a %s that holds a weak reference to itself, also through "
            "other values, cannot be stored in an object that only its owner can give code or objects to: weak "
            "references to lists and hashes are stored as copies there", t == NT_LIST ? "list" : "hash");
        return QoreValue();
    }
    // a container that another holder shares is detached once, whatever the number of paths to it
    const bool shared = n->reference_count() > 1;
    const uintptr_t memo_key = QoreWeakDetachState::key(n, v);
    if (shared) {
        auto i = st.memo.find(memo_key);
        if (i != st.memo.end()) {
            return i->second.refSelf();
        }
    }
    // or pinned, for a value that is only read (see qore_weak_graph_designated())
    bool designated = qore_weak_designated_container(n) || (st.read && qore_weak_target_is_pinned(n));
    // the contents first: the copy is made only if the container itself is designated or something below it changed
    QoreWeakDetachHolder copy(st);
    if (designated) {
        // the copy is made first and its elements are walked: the original can change
        copy.set(qore_weak_designated_snapshot(n, false, xsink));
        if (!copy) {
            return QoreValue();
        }
        if (st.designated_copies && qore_weak_designated_container(n)) {
            st.designated_copies->push_back(copy->getInternalNode());
        }
        if (!st.internal.empty() && st.internal.count(n)) {
            // pinned before it is stored, as the containers that hold it count it
            qore_weak_target_pin(*copy);
            st.made.emplace(n, copy->getInternalNode());
        }
        n = copy->getInternalNode();
    }
    if (t == NT_LIST) {
        const QoreListNode* l = static_cast<const QoreListNode*>(n);
        for (size_t i = 0; i < l->size(); ++i) {
            QoreWeakDetachHolder e(st, qore_weak_detach_value(l->retrieveEntry(i), depth + 1, st));
            if (*xsink) {
                return QoreValue();
            }
            if (e->getInternalNode() == l->retrieveEntry(i).getInternalNode()) {
                continue;
            }
            if (!copy) {
                copy.set(l->copy());
            }
            // the copy has the type of the list, which accepted the value: it is not checked again, as the check of a
            // store refuses a weak reference where it was put by a weak assignment
            const QoreValue orig = l->retrieveEntry(i);
            st.held.keep(orig.refSelf());
            if (st.lent && (orig.getType() == NT_WEAKREF_LIST || orig.getType() == NT_WEAKREF_HASH)) {
                // the copy of a target, whose type can have changed since the weak assignment
                QoreListNode* cl = copy->get<QoreListNode>();
                ValueHolder val(e.release(), xsink);
                if (qore_list_private::get(*cl)->checkVal(val, xsink)) {
                    st.release(val.release());
                    return QoreValue();
                }
                if (cl->setEntry(i, val.release(), xsink)) {
                    return QoreValue();
                }
                continue;
            }
            ValueHolder old(qore_list_private::get(*copy->get<QoreListNode>())->swap(i, e.release()), nullptr);
        }
    } else {
        const QoreHashNode* h = static_cast<const QoreHashNode*>(n);
        const qore_hash_private* hp = qore_hash_private::get(*h);
        for (const HashMember* m : hp->member_list) {
            QoreWeakDetachHolder e(st, qore_weak_detach_value(m->val, depth + 1, st));
            if (*xsink) {
                return QoreValue();
            }
            if (e->getInternalNode() == m->val.getInternalNode()) {
                continue;
            }
            if (!copy) {
                copy.set(h->copy());
            }
            // not checked again: see above
            const QoreValue orig = m->val;
            st.held.keep(orig.refSelf());
            if (st.lent && (orig.getType() == NT_WEAKREF_LIST || orig.getType() == NT_WEAKREF_HASH)) {
                if (copy->get<QoreHashNode>()->setKeyValue(m->key.c_str(), e.release(), xsink)) {
                    return QoreValue();
                }
                continue;
            }
            hash_assignment_priv ha(*qore_hash_private::get(*copy->get<QoreHashNode>()), m->key.c_str(), true);
            assert(ha.exists());
            ValueHolder old(ha.swap(e.release()), nullptr);
        }
    }
    // the copy takes the place of an opaque reference as one
    QoreValue rv;
    if (!copy) {
        rv = v.refSelf();
    } else if (v.isOpaque()) {
        rv = qore_value_with_copy(v, copy->getInternalNode());
        // the opaque reference has taken it over
        copy.release();
    } else {
        rv = copy.release();
    }
    if (shared) {
        try {
            // the entry first, so that a failed allocation leaves no reference behind
            QoreValue& entry = st.memo[memo_key];
            entry = rv.refSelf();
        } catch (...) {
            st.release(rv);
            throw;
        }
    }
    return rv;
}

int qore_weak_target_detach(QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink) {
    // no weak reference designates a container in the process: nothing to detach
    if (!qore_weak_container_holders.load(std::memory_order_relaxed)) [[likely]] {
        return 0;
    }
    qore_type_t t = v.getType();
    if (t != NT_LIST && t != NT_HASH) {
        return 0;
    }
    try {
        // the walks read containers that other threads can change through weak references (qore#9670); the caller
        // releases what the walk gives up after the lock
        QoreWeakReadGuard guard(true);
        if (!qore_weak_graph_designated(v)) {
            return 0;
        }
        QoreWeakDetachState st(xsink, held, false);
        QoreValue nv = qore_weak_detach_value(v, 0, st);
        if (*xsink) {
            st.release(nv);
            return -1;
        }
        st.done();
        st.release(v);
        v = nv;
        return 0;
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the copy of a value for a registered object");
        return -1;
    }
}

AbstractQoreNode* qore_weak_container_target(const QoreValue& v) {
    AbstractQoreNode* n;
    const AbstractQoreNode* target;
    if (v.getType() == NT_WEAKREF_HASH) {
        const WeakHashReferenceNode* w = v.get<const WeakHashReferenceNode>();
        n = w->lock();
        target = w->borrow();
    } else {
        assert(v.getType() == NT_WEAKREF_LIST);
        const WeakListReferenceNode* w = v.get<const WeakListReferenceNode>();
        n = w->lock();
        target = w->borrow();
    }
    if (n != target) {
        ExceptionSink xs;
        n->deref(&xs);
        xs.clear();
        return nullptr;
    }
    return n;
}

//! what a walk of a value for an object with the rule of lent objects found (qore#9701)
struct QoreLentWeakScan {
    //! a weak reference designates a list or a hash of the value
    bool designated = false;
    //! the value holds a weak reference to a list or a hash
    bool holds_weak = false;
};

//! looks for lists and hashes that weak references designate, and for weak references to such, in \a v, without its
//! objects; may throw std::bad_alloc
/** A designated one is not read, as another thread can change it: the walk stops there unless \a held is given, which
    gets a copy of it, and then marks it (qore_container_mark_lent()), as it marks the ones that the weak
    references in the value designate, which it then walks too
*/
static int qore_lent_weak_scan(const QoreValue& v, QoreLentWeakScan& found, QoreWeakTargetHolder* held,
        ExceptionSink* xsink) {
    std::vector<const AbstractQoreNode*> work;
    std::unordered_set<const AbstractQoreNode*> seen;
    size_t count = 0;
    // false if the walk ends
    auto visit = [&](const QoreValue& e) -> bool {
        const AbstractQoreNode* n;
        switch (e.getType()) {
            case NT_LIST:
            case NT_HASH:
                n = e.getInternalNode();
                break;
            case NT_WEAKREF_LIST:
            case NT_WEAKREF_HASH: {
                found.holds_weak = true;
                if (!held) {
                    return false;
                }
                // the entry first, so that a failed allocation leaves no reference behind
                QoreValue& entry = held->add();
                n = qore_weak_container_target(e);
                if (!n) {
                    held->values.pop_back();
                    return true;
                }
                entry = QoreValue(const_cast<AbstractQoreNode*>(n));
                break;
            }
            default:
                return true;
        }
        const bool designated = qore_weak_designated_container(n);
        // one that is held once is reached once, except through weak references
        if ((designated || n->reference_count() > 1) && !seen.insert(n).second) {
            return true;
        }
        if (designated) {
            found.designated = true;
            if (!held) {
                return false;
            }
            QoreValue& entry = held->add();
            entry = qore_weak_designated_snapshot(n, true, xsink);
            if (*xsink) {
                return false;
            }
            n = entry.getInternalNode();
        }
        work.push_back(n);
        return true;
    };
    if (!visit(v)) {
        return *xsink ? -1 : 0;
    }
    while (!work.empty()) {
        const AbstractQoreNode* n = work.back();
        work.pop_back();
        if (n->getType() == NT_LIST) {
            const qore_list_private* lp = qore_list_private::get(*static_cast<const QoreListNode*>(n));
            for (size_t i = 0; i < lp->length; ++i) {
                if (!(++count % 100) && qore_check_cancel(xsink, "weak reference check")) {
                    return -1;
                }
                if (!visit(lp->entry[i])) {
                    return *xsink ? -1 : 0;
                }
            }
        } else {
            const qore_hash_private* hp = qore_hash_private::get(*static_cast<const QoreHashNode*>(n));
            for (const HashMember* m : hp->member_list) {
                if (!(++count % 100) && qore_check_cancel(xsink, "weak reference check")) {
                    return -1;
                }
                if (!visit(m->val)) {
                    return *xsink ? -1 : 0;
                }
            }
        }
    }
    return 0;
}

int qore_lent_value_prepare(QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink) {
    // no weak reference designates a container in the process: nothing to do
    if (!qore_weak_container_holders.load(std::memory_order_relaxed)) [[likely]] {
        return 0;
    }
    try {
        QoreLentWeakScan found;
        if (qore_lent_weak_scan(v, found, nullptr, xsink)) {
            return -1;
        }
        if (!found.designated && !found.holds_weak) {
            return 0;
        }
        QoreWeakDetachState st(xsink, held, true);
        QoreValue nv = qore_weak_detach_value(v, 0, st);
        if (*xsink) {
            st.release(nv);
            return -1;
        }
        st.done();
        st.release(v);
        v = nv;
        return 0;
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the copy of a value for a lent object");
        return -1;
    }
}

int qore_lent_member_prepare(QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink) {
    if (!qore_weak_container_holders.load(std::memory_order_seq_cst)) [[likely]] {
        return 0;
    }
    try {
        // marked in place, so that the weak references of the object's own code to it stay valid
        QoreLentWeakScan found;
        if (qore_lent_weak_scan(v, found, &held, xsink)) {
            return -1;
        }
        // a weak reference inside the value of the member can designate what other code holds and changes, and the
        // walk cannot tell whose it is: the value is stored as a later store stores it; one that is the member's value
        // was assigned as such by the code of the object
        if (found.holds_weak && (v.getType() == NT_LIST || v.getType() == NT_HASH)) {
            return qore_lent_value_prepare(v, held, xsink);
        }
        return 0;
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the check of a member of a lent object");
        return -1;
    }
}

int qore_lent_weak_targets_mark(const QoreValue& v, QoreWeakTargetHolder& held, ExceptionSink* xsink) {
    try {
        QoreLentWeakScan found;
        return qore_lent_weak_scan(v, found, &held, xsink);
    } catch (std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the check of a value for a lent object");
        return -1;
    }
}

void qore_weak_release_copy(AbstractQoreNode* copy, ExceptionSink* xsink) {
    if (xsink) {
        copy->deref(xsink);
        return;
    }
    // reports the exceptions of destructors
    ExceptionSink sink;
    copy->deref(&sink);
}

int qore_weak_compare_lists(const QoreListNode* l, const QoreListNode* r) {
    const qore_list_private* lp = qore_list_private::get(*l);
    const qore_list_private* rp = qore_list_private::get(*r);
    QoreWeakReadGuard guard(lp->weak_holders || rp->weak_holders);
    if (lp->length != rp->length) {
        return 0;
    }
    for (size_t i = 0; i < lp->length; ++i) {
        bool rc;
        if (!qore_equal_same_scalar(lp->entry[i], rp->entry[i], rc)) {
            return -1;
        }
        if (!rc) {
            return 0;
        }
    }
    return 1;
}

int qore_weak_compare_hashes(const QoreHashNode* l, const QoreHashNode* r) {
    const qore_hash_private* lp = qore_hash_private::get(*l);
    const qore_hash_private* rp = qore_hash_private::get(*r);
    QoreWeakReadGuard guard(lp->weak_holders || rp->weak_holders);
    if (lp->size() != rp->size()) {
        return 0;
    }
    bool decided = true;
    bool equal = lp->membersEqual(*rp, [&decided](const QoreValue& lv, const QoreValue& rv) -> bool {
        bool rc;
        if (qore_equal_same_scalar(lv, rv, rc)) {
            return rc;
        }
        decided = false;
        return false;
    });
    return decided ? equal : -1;
}

//! holds the container that a loop or an iterator walks
/** The holder can have the last reference by the time it is released, if the other holders let go of the container
    meanwhile: the values in it are released with \a xsink, or with a sink of their own if there is none
*/
template <typename T>
class QoreWeakLoopSource {
public:
    DLLLOCAL QoreWeakLoopSource(T* node, ExceptionSink* xsink) : node(node), xsink(xsink) {
    }

    QoreWeakLoopSource(const QoreWeakLoopSource&) = delete;
    QoreWeakLoopSource& operator=(const QoreWeakLoopSource&) = delete;

    DLLLOCAL ~QoreWeakLoopSource() {
        if (node) {
            qore_weak_release_copy(node, xsink);
        }
    }

    DLLLOCAL T* operator*() const {
        return node;
    }

    DLLLOCAL T* release() {
        T* rv = node;
        node = nullptr;
        return rv;
    }

private:
    T* node;
    ExceptionSink* xsink;
};

QoreListNode* qore_weak_loop_list_designated(QoreListNode* l, ExceptionSink* xsink) {
    // released also if the copy fails (std::bad_alloc)
    QoreWeakLoopSource<QoreListNode> holder(l, xsink);
    QoreListNode* copy = l ? qore_list_private::get(*l)->copyIfDesignated() : nullptr;
    return copy ? copy : holder.release();
}

void qore_weak_loop_sequence_designated(ValueEvalRefHolder& seq) {
    if (seq->getType() != NT_LIST) {
        return;
    }
    if (QoreListNode* copy = qore_list_private::get(*seq->get<const QoreListNode>())->copyIfDesignated()) {
        seq.setValue(QoreValue(copy), true);
    }
}

QoreHashNode* qore_weak_loop_hash_designated(QoreHashNode* h, ExceptionSink* xsink) {
    // released also if the copy fails (std::bad_alloc)
    QoreWeakLoopSource<QoreHashNode> holder(h, xsink);
    QoreHashNode* copy = h ? qore_hash_private::get(*h)->copyIfDesignated() : nullptr;
    return copy ? copy : holder.release();
}

QoreHashNode* qore_weak_loop_hash_of_lists_designated(QoreHashNode* h) {
    QoreWeakLoopSource<QoreHashNode> source(qore_weak_loop_hash_designated(h, nullptr), nullptr);
    if (!*source) {
        return nullptr;
    }
    // made if a list is replaced: the source can have other holders
    ReferenceHolder<QoreHashNode> rv(nullptr);
    ConstHashIterator hi(*source);
    while (hi.next()) {
        const QoreValue v = hi.get();
        if (v.getType() != NT_LIST || !qore_stable_view_needs_copy(v)) {
            continue;
        }
        if (!rv) {
            rv = (*source)->copy();
        }
        ValueHolder l(qore_weak_designated_snapshot(v.getInternalNode(), false, nullptr), nullptr);
        // a copy of the list has its type; the source still holds the list replaced
        ValueHolder old(qore_hash_private::get(**rv)->swapKeyValue(hi.getKey(), l.release(), nullptr), nullptr);
    }
    return rv ? rv.release() : source.release();
}

int qore_weak_read_value(QoreValue& v, ExceptionSink* xsink, std::vector<AbstractQoreNode*>* designated_copies) {
    assert(!designated_copies || designated_copies->empty());
    if (!qore_weak_ever_pinned.load(std::memory_order_seq_cst)) [[likely]] {
        return 0;
    }
    const qore_type_t t = v.getType();
    if (t != NT_LIST && t != NT_HASH) {
        return 0;
    }
    // released after the lock
    ValueHolder old(xsink);
    QoreWeakTargetHolder held(xsink);
    try {
        // without the lock (see qore_weak_read_args())
        size_t visited = 0;
        if (!qore_weak_graph_designated(v, true, xsink, &visited)) {
            return 0;
        }
        if (*xsink) {
            return -1;
        }
        QoreWeakReadGuard guard(true);
        QoreWeakDetachState st(xsink, held, false, true);
        st.designated_copies = designated_copies;
        if (st.findInternalTargets(v)) {
            return -1;
        }
        ValueHolder nv(qore_weak_detach_value(v, 0, st), xsink);
        if (*xsink) {
            return -1;
        }
        st.retarget();
        old = v;
        v = nv.release();
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "a value to be read");
        return -1;
    }
    return 0;
}

QoreWeakCopyHolders::QoreWeakCopyHolders(const std::vector<AbstractQoreNode*>& copies) : copies(copies) {
    for (const AbstractQoreNode* n : copies) {
        qore_weak_holder(n, 1);
    }
}

QoreWeakCopyHolders::~QoreWeakCopyHolders() {
    for (const AbstractQoreNode* n : copies) {
        qore_weak_holder(n, -1);
    }
}

//! the comparison of a value with the copy that qore_weak_read_value() made of it
/** A list or a hash that a weak reference designates is changed in place, so the value can be the same node with other
    elements (qore#9670).  Each pair of an original and its copy is compared once, whatever the number of paths to it
    (see QoreWeakDetachState), and no level is left out.
*/
class DLLLOCAL QoreWeakCopyContents {
public:
    //! returns true if the value \a v still holds what \a copy was copied from
    /** The caller holds the lock of the changes through weak references.

        @return false also if an exception was raised (the thread was cancelled or a limit has passed)
    */
    DLLLOCAL bool unchanged(QoreValue v, QoreValue copy, ExceptionSink* xsink) {
        if (!compare(v, copy)) {
            return false;
        }
        while (!todo.empty()) {
            const Pair p = todo.back();
            todo.pop_back();
            if (cancelled(xsink) || !compareElements(p.first, p.second, xsink)) {
                return false;
            }
        }
        // the copy has weak references of its own to the lists and hashes that the value holds itself: each one
        // designates the copy of what the original designates.  Any other weak reference is the same node in both
        for (const Pair& p : weak) {
            if (!seen.count(p)) {
                return false;
            }
        }
        return true;
    }

    //! lets \a converted hold the originals in place of their copies
    /** Called after unchanged() returned true, with the lock still held.  \a converted is the result of a conversion of
        the copy, which the caller owns: a container of the copy that the conversion did not change is the same node in
        it, and one that the conversion made has one reference.

        A store that gives the converted value a copy of its own of a list or a hash that a weak reference designates
        made that copy already (see QoreWeakCopyHolders): it is not one of the copies looked for here.

        \a converted is unchanged if an exception is raised

        @param copies the copies of the lists and hashes that weak references designated when the copy was made
    */
    DLLLOCAL void restore(QoreValue& converted, const std::vector<AbstractQoreNode*>& copies, ExceptionSink* xsink) {
        for (const Pair& p : seen) {
            originals.emplace(p.second, p.first);
        }
        for (const Pair& p : weak_nodes) {
            originals.emplace(p.second, p.first);
        }
        if (originals.empty()) {
            return;
        }
        designated.insert(copies.begin(), copies.end());
        if (setOriginal(converted)) {
            // not the last reference: the copy is held by the copied value
            converted.discard(nullptr);
            converted = value;
            value = QoreValue();
            return;
        }
        walk(converted);
        // everything that can fail is done before the first value is exchanged
        for (size_t c = 0; c < made.size(); ++c) {
            AbstractQoreNode* n = made[c];
            if (n->getType() == NT_LIST) {
                QoreListNode* l = static_cast<QoreListNode*>(n);
                for (size_t i = 0, e = l->size(); i < e; ++i) {
                    if (cancelled(xsink)) {
                        return;
                    }
                    add(l, nullptr, i, l->retrieveEntry(i));
                }
                continue;
            }
            for (HashMember* m : qore_hash_private::get(*static_cast<QoreHashNode*>(n))->member_list) {
                if (cancelled(xsink)) {
                    return;
                }
                add(nullptr, m, 0, m->val);
            }
        }
        // the values have the types of their copies and are exchanged directly: a store of a value would check the type
        // again and copy a list or a hash that a weak reference designates.  A copy is not released here, as the
        // copied value holds it
        for (Exchange& x : exchanges) {
            const QoreValue o = x.val;
            if (x.list) {
                x.val = qore_list_private::get(*x.list)->swap(x.index, o);
            } else {
                x.val = x.member->val;
                x.member->val = o;
                // the hash is a new owner, as this store does not test the share (qore#9615)
                qore_weak_source_share(o);
            }
        }
        // an original can need a scan although its copy does not, as a weak reference designates it, and then each
        // container that holds it does: the values of the inner containers are counted first
        for (auto i = made.rbegin(), e = made.rend(); i != e; ++i) {
            if ((*i)->getType() == NT_LIST) {
                qore_list_private::recountScan(*static_cast<const QoreListNode*>(*i));
            } else {
                qore_hash_private::recountScan(*static_cast<const QoreHashNode*>(*i));
            }
        }
    }

    DLLLOCAL QoreWeakCopyContents() = default;

    //! called without the lock: a reference to an original can be the last one if it was not put in place
    DLLLOCAL ~QoreWeakCopyContents() {
        // reports the exceptions of destructors
        ExceptionSink sink;
        value.discard(&sink);
        for (Exchange& x : exchanges) {
            x.val.discard(&sink);
        }
    }

    QoreWeakCopyContents(const QoreWeakCopyContents&) = delete;
    QoreWeakCopyContents& operator=(const QoreWeakCopyContents&) = delete;

private:
    //! an original and its copy; the value and the copy hold the containers
    typedef std::pair<const AbstractQoreNode*, const AbstractQoreNode*> Pair;

    std::set<Pair> seen;
    std::vector<Pair> todo;
    //! the targets of the weak references that differ
    std::vector<Pair> weak;
    //! the weak references that differ
    std::vector<Pair> weak_nodes;

    //! a value of a container that the conversion made, and the value that takes its place
    struct Exchange {
        QoreListNode* list;
        HashMember* member;
        size_t index;
        //! owned; the value replaced after the exchange
        QoreValue val;
    };

    //! the originals by their copies
    std::unordered_map<const AbstractQoreNode*, const AbstractQoreNode*> originals;
    //! the copies whose originals weak references designated when they were copied
    std::unordered_set<const AbstractQoreNode*> designated;
    //! the containers that the conversion made; every container follows the one that holds it
    std::vector<AbstractQoreNode*> made;
    std::vector<Exchange> exchanges;
    //! the value set by setOriginal(); owned
    QoreValue value;
    //! the values visited, for the cancellation check
    size_t visited = 0;

    //! returns true with an exception raised if the thread was cancelled or a limit has passed
    DLLLOCAL bool cancelled(ExceptionSink* xsink) {
        return !(++visited % 1000) && qore_check_cancel(xsink, "conversion of a copied value");
    }

    //! sets value to the original of \a v, or to a copy of its own of it, and returns true if \a v is a copy
    DLLLOCAL bool setOriginal(const QoreValue& v) {
        assert(!value.hasNode());
        if (!v.hasNode()) {
            return false;
        }
        auto i = originals.find(v.getInternalNode());
        if (i == originals.end()) {
            return false;
        }
        AbstractQoreNode* n = const_cast<AbstractQoreNode*>(i->second);
        const qore_type_t t = n->getType();
        if (v.isOpaque()) {
            // takes a reference of its own; an opaque value is stored as it is
            value = t == NT_LIST ? QoreValue::makeOpaqueList(static_cast<QoreListNode*>(n))
                : QoreValue::makeOpaqueHash(static_cast<QoreHashNode*>(n));
            return true;
        }
        value = n->refSelf();
        // code that ran since the copy was made can have taken a weak reference to the original: the conversion could
        // not see it, so the new holder gets a copy of its own here.  If the original was designated before, the
        // conversion has decided (QoreWeakCopyHolders).  What the original holds is shared, as in any copy of it
        if (qore_weak_shared(value) && !designated.count(v.getInternalNode())) [[unlikely]] {
            const QoreValue o = value;
            value = QoreValue();
            value = qore_weak_share_copy(o, nullptr);
        }
        return true;
    }

    //! records the exchange of the value \a v, or the container for the walk if the conversion made it
    DLLLOCAL void add(QoreListNode* list, HashMember* member, size_t index, const QoreValue& v) {
        if (!setOriginal(v)) {
            walk(v);
            return;
        }
        // the entry first, so that a failed allocation leaves the value with its owner
        exchanges.push_back({list, member, index, QoreValue()});
        exchanges.back().val = value;
        value = QoreValue();
    }

    //! adds a container that the conversion made
    DLLLOCAL void walk(const QoreValue& v) {
        const qore_type_t t = v.getType();
        if ((t == NT_LIST || t == NT_HASH) && v.getInternalNode()->is_unique()) {
            made.push_back(const_cast<AbstractQoreNode*>(v.getInternalNode()));
        }
    }

    //! compares two values; the elements of lists and hashes are compared later
    DLLLOCAL bool compare(QoreValue v, QoreValue copy) {
        if (v.rawBits() == copy.rawBits()) {
            return true;
        }
        const qore_type_t t = v.getType();
        if (t != copy.getType() || v.isOpaque() != copy.isOpaque()) {
            return false;
        }
        switch (t) {
            case NT_LIST:
            case NT_HASH: {
                const Pair p(v.getInternalNode(), copy.getInternalNode());
                if (p.first != p.second && seen.insert(p).second) {
                    todo.push_back(p);
                }
                return true;
            }
            case NT_WEAKREF_LIST:
                weak.emplace_back(v.get<const WeakListReferenceNode>()->borrow(),
                    copy.get<const WeakListReferenceNode>()->borrow());
                weak_nodes.emplace_back(v.getInternalNode(), copy.getInternalNode());
                return true;
            case NT_WEAKREF_HASH:
                weak.emplace_back(v.get<const WeakHashReferenceNode>()->borrow(),
                    copy.get<const WeakHashReferenceNode>()->borrow());
                weak_nodes.emplace_back(v.getInternalNode(), copy.getInternalNode());
                return true;
            default:
                return false;
        }
    }

    //! compares the types and the elements of two lists or two hashes
    /** @return false also if an exception was raised
    */
    DLLLOCAL bool compareElements(const AbstractQoreNode* n, const AbstractQoreNode* cn, ExceptionSink* xsink) {
        if (n->getType() == NT_LIST) {
            const QoreListNode* l = static_cast<const QoreListNode*>(n);
            const QoreListNode* cl = static_cast<const QoreListNode*>(cn);
            const size_t size = l->size();
            if (size != cl->size() || l->getTypeInfo() != cl->getTypeInfo()) {
                return false;
            }
            for (size_t i = 0; i < size; ++i) {
                if (cancelled(xsink) || !compare(l->retrieveEntry(i), cl->retrieveEntry(i))) {
                    return false;
                }
            }
            return true;
        }
        const QoreHashNode* h = static_cast<const QoreHashNode*>(n);
        const QoreHashNode* ch = static_cast<const QoreHashNode*>(cn);
        if (h->size() != ch->size() || h->getTypeInfo() != ch->getTypeInfo()) {
            return false;
        }
        ConstHashIterator i(h);
        ConstHashIterator ci(ch);
        while (i.next()) {
            if (cancelled(xsink) || !ci.next() || strcmp(i.getKey(), ci.getKey()) || !compare(i.get(), ci.get())) {
                return false;
            }
        }
        return true;
    }
};

bool qore_weak_read_value_unchanged(QoreValue v, QoreValue copy, ExceptionSink* xsink) {
    try {
        QoreWeakCopyContents contents;
        QoreWeakReadGuard guard(true);
        return contents.unchanged(v, copy, xsink);
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the comparison of a value with its copy");
        return false;
    }
}

int qore_weak_restore_containers(QoreValue& converted, QoreValue v, QoreValue copy,
        const std::vector<AbstractQoreNode*>& designated_copies, ExceptionSink* xsink) {
    try {
        QoreWeakCopyContents contents;
        QoreWeakReadGuard guard(true);
        if (contents.unchanged(v, copy, xsink)) {
            contents.restore(converted, designated_copies, xsink);
        }
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "a converted value");
    }
    return *xsink ? -1 : 0;
}

QoreListNode* qore_weak_read_args(const QoreListNode* args, ExceptionSink* xsink) {
    const size_t size = args->size();
    // released after the lock
    ReferenceHolder<QoreListNode> rv(xsink);
    QoreWeakTargetHolder held(xsink);
    try {
        // The first argument to copy is looked for without the lock, so that a call without one does not wait for other
        // threads.  This is safe, and its result stays right: the walk goes on only to the contents of containers that
        // are not pinned, and stops at the first one that is.  The argument list holds these containers, so that a
        // change of one in any thread copies it first, and a weak assignment finds it, or one on the path to it,
        // shared, and designates another one.
        size_t first = 0;
        size_t visited = 0;
        while (first < size && !qore_weak_graph_designated(args->retrieveEntry(first), true, xsink, &visited)) {
            ++first;
        }
        if (*xsink) {
            return nullptr;
        }
        if (first == size) {
            return nullptr;
        }
        QoreWeakReadGuard guard(true);
        // the state keeps one result for a container that is given more than once
        QoreWeakDetachState st(xsink, held, false, true);
        for (size_t i = first; i < size; ++i) {
            const QoreValue v = args->retrieveEntry(i);
            if (qore_weak_graph_designated(v, true, xsink, &st.visited) && (*xsink || st.findInternalTargets(v))) {
                return nullptr;
            }
        }
        for (size_t i = first; i < size; ++i) {
            QoreValue v = args->retrieveEntry(i);
            if (!qore_weak_graph_designated(v, true, xsink, &st.visited)) {
                continue;
            }
            if (*xsink) {
                return nullptr;
            }
            ValueHolder nv(qore_weak_detach_value(v, 0, st), xsink);
            if (*xsink) {
                return nullptr;
            }
            if (!rv) {
                rv = new QoreListNode(autoTypeInfo);
                qore_list_private* l = qore_list_private::get(**rv);
                l->reserve(size, nullptr);
                for (size_t j = 0; j < size; ++j) {
                    // without the share test: the arguments that are designated are replaced here
                    l->pushInternShared(args->retrieveEntry(j).refSelf());
                }
            }
            // the argument list holds the value replaced: nothing is freed under the lock
            if (rv->setEntry(i, nv.release(), xsink)) {
                return nullptr;
            }
        }
        st.retarget();
    } catch (const std::bad_alloc&) {
        qore_raise_allocation_failure(xsink, "the arguments of builtin code");
        return nullptr;
    }
    return rv.release();
}

void qore_weak_target_mark_registered_if_pinned(const QoreValue& v) {
    switch (v.getType()) {
        case NT_LIST: {
            const QoreListNode* l = v.get<const QoreListNode>();
            if (qore_list_private::isPinned(*l) && !qore_list_private::isWeakRegistered(*l)) [[unlikely]] {
                qore_list_private::markWeakRegistered(*l);
            }
            break;
        }
        case NT_HASH: {
            const QoreHashNode* h = v.get<const QoreHashNode>();
            if (qore_hash_private::isPinned(*h) && !qore_hash_private::isWeakRegistered(*h)) [[unlikely]] {
                qore_hash_private::markWeakRegistered(*h);
            }
            break;
        }
        default:
            break;
    }
}

void qore_weak_target_mark_registered(const QoreValue& v) {
    switch (v.getType()) {
        case NT_LIST:
            qore_list_private::markWeakRegistered(*v.get<const QoreListNode>());
            break;
        case NT_HASH:
            qore_hash_private::markWeakRegistered(*v.get<const QoreHashNode>());
            break;
        default:
            break;
    }
}

void qore_container_mark_registered(const AbstractQoreNode* n) {
    switch (get_node_type(n)) {
        case NT_LIST:
            qore_list_private::markRegistryReached(*static_cast<const QoreListNode*>(n));
            break;
        case NT_HASH:
            qore_hash_private::markRegistryReached(*static_cast<const QoreHashNode*>(n));
            break;
        default:
            break;
    }
}

bool qore_container_is_registered(const AbstractQoreNode* n) {
    switch (get_node_type(n)) {
        case NT_LIST:
            return qore_list_private::isRegistryReached(*static_cast<const QoreListNode*>(n));
        case NT_HASH:
            return qore_hash_private::isRegistryReached(*static_cast<const QoreHashNode*>(n));
        default:
            return false;
    }
}

void qore_container_mark_lent(const AbstractQoreNode* n) {
    switch (get_node_type(n)) {
        case NT_LIST:
            qore_list_private::markLentReached(*static_cast<const QoreListNode*>(n));
            break;
        case NT_HASH:
            qore_hash_private::markLentReached(*static_cast<const QoreHashNode*>(n));
            break;
        default:
            break;
    }
}

bool qore_container_is_lent(const AbstractQoreNode* n) {
    switch (get_node_type(n)) {
        case NT_LIST:
            return qore_list_private::isLentReached(*static_cast<const QoreListNode*>(n));
        case NT_HASH:
            return qore_hash_private::isLentReached(*static_cast<const QoreHashNode*>(n));
        default:
            return false;
    }
}

bool needs_scan(const QoreValue& v) {
    // an opaque reference is a strong reference the collector does not follow; it is transparent
    // to every other consumer, so the tag is the only thing that distinguishes it here
    if (v.isOpaque()) {
        return false;
    }
    return needs_scan(v.getInternalNode());
}

bool qore_return_release_observable(const QoreValue& value) {
    if (value.isOpaque() || needs_scan(value)) {
        return true;
    }
    const AbstractQoreNode* node = value.getInternalNode();
    if (!node || (node->getType() != NT_LIST && node->getType() != NT_HASH)) {
        return false;
    }

    // Opaque references own their targets but do not contribute to a container's GC scan count. Check
    // the stored entries without resolving or following those references. A shared subcontainer is visited once.
    std::vector<const AbstractQoreNode*> pending{node};
    std::unordered_set<const AbstractQoreNode*> seen;
    auto visit = [&](const QoreValue& entry) {
        if (entry.isOpaque() || needs_scan(entry)) {
            return true;
        }
        const AbstractQoreNode* child = entry.getInternalNode();
        if (child && (child->getType() == NT_LIST || child->getType() == NT_HASH)) {
            pending.push_back(child);
        }
        return false;
    };
    while (!pending.empty()) {
        node = pending.back();
        pending.pop_back();
        if (!seen.insert(node).second) {
            continue;
        }
        if (node->getType() == NT_LIST) {
            ConstListIterator it(static_cast<const QoreListNode*>(node));
            while (it.next()) {
                if (visit(it.getValue())) {
                    return true;
                }
            }
        } else {
            ConstHashIterator it(static_cast<const QoreHashNode*>(node));
            while (it.next()) {
                if (visit(it.get())) {
                    return true;
                }
            }
        }
    }
    return false;
}

void inc_container_obj(const AbstractQoreNode* n, int dt) {
    assert(n);
    switch (n->getType()) {
        case NT_LIST: qore_list_private::incScanCount(*static_cast<const QoreListNode*>(n), dt); break;
        case NT_HASH: qore_hash_private::incScanCount(*static_cast<const QoreHashNode*>(n), dt); break;
        case NT_OBJECT: qore_object_private::incScanCount(*static_cast<const QoreObject*>(n), dt); break;
        default: assert(false);
    }
}

bool has_complex_type(const AbstractQoreNode* n) {
    // the private accessors are inline, the public ones are calls into the library (qore#7573)
    switch (get_node_type(n)) {
        case NT_LIST: {
            const QoreTypeInfo* ti = qore_list_private::get(static_cast<const QoreListNode*>(n))->getValueTypeInfo();
            return ti && ti != anyTypeInfo;
        }
        case NT_HASH: {
            const qore_hash_private* h = qore_hash_private::get(static_cast<const QoreHashNode*>(n));
            if (h->getHashDecl()) {
                return true;
            }
            const QoreTypeInfo* ti = h->getValueTypeInfo();
            return ti && ti != anyTypeInfo;
        }
        default:
            break;
    }
    return false;
}

//! the nesting depth from which a copy that strips complex types continues without recursion (qore#6117)
/** The copy of a value nested below this depth uses an explicit work stack instead of the C++ stack, so that a value
    of any depth can be copied; shallower values are copied recursively, which needs no allocation for the work stack.
*/
static constexpr unsigned QORE_COPY_STRIP_RECURSION_LIMIT = 64;

//! returns true if a copy that strips complex types must build a new container for the given value
static bool copy_strip_needs_container(const AbstractQoreNode* n) {
    if (!n || !has_complex_type(n)) {
        return false;
    }
    switch (get_node_type(n)) {
        // issue #2791: do not strip types from a plain list or hash; no complex types can be stored there anyway
        case NT_LIST:
            return static_cast<const QoreListNode*>(n)->getTypeInfo() != listTypeInfo;
        case NT_HASH:
            return static_cast<const QoreHashNode*>(n)->getTypeInfo() != hashTypeInfo;
        default:
            break;
    }
    return false;
}

//! returns the count of the weak references that designate a list or hash
static const std::atomic<unsigned>& copy_strip_weak_holders(const AbstractQoreNode* n) {
    if (get_node_type(n) == NT_LIST) {
        return qore_list_private::get(static_cast<const QoreListNode*>(n))->weak_holders;
    }
    assert(get_node_type(n) == NT_HASH);
    return qore_hash_private::get(static_cast<const QoreHashNode*>(n))->weak_holders;
}

namespace {
//! dereferences a node owned by the work stack of a copy that strips complex types
struct CopyStripNodeDeref {
    void operator()(AbstractQoreNode* n) const {
        n->deref(nullptr);
    }
};

using CopyStripNodeHolder = std::unique_ptr<AbstractQoreNode, CopyStripNodeDeref>;

//! a container that a copy without recursion is copying: its source, its copy and the position in the source
class CopyStripFrame {
public:
    explicit CopyStripFrame(const AbstractQoreNode* src) : guard(copy_strip_weak_holders(src)), src(src) {
        if (get_node_type(src) == NT_LIST) {
            src_list = static_cast<const QoreListNode*>(src);
            dst.reset(new QoreListNode);
        } else {
            assert(get_node_type(src) == NT_HASH);
            hash_iter.reset(new ConstHashIterator(static_cast<const QoreHashNode*>(src)));
            dst.reset(new QoreHashNode);
        }
    }

    //! moves to the next element of the source; returns false if there are no more
    bool next() {
        if (src_list) {
            if (list_pos == src_list->size()) {
                return false;
            }
            ++list_pos;
            return true;
        }
        return hash_iter->next();
    }

    //! returns the current element of the source
    QoreValue current() const {
        return src_list ? src_list->retrieveEntry(list_pos - 1) : hash_iter->get();
    }

    //! adds the copy of the current element of the source to the copy; takes over the reference of the value
    void add(QoreValue v) {
        if (src_list) {
            static_cast<QoreListNode*>(dst.get())->push(v, nullptr);
        } else {
            qore_hash_private::get(*static_cast<QoreHashNode*>(dst.get()))->setKeyValueIntern(hash_iter->getKey(), v);
        }
    }

    //! returns the copy of the container, which the caller then owns
    AbstractQoreNode* release() {
        return dst.release();
    }

    //! returns the container that is copied
    const AbstractQoreNode* source() const {
        return src;
    }

private:
    //! held while the source is read, if weak references designate it (qore#9670)
    QoreWeakReadGuard guard;
    const AbstractQoreNode* src;
    const QoreListNode* src_list = nullptr;
    size_t list_pos = 0;
    std::unique_ptr<ConstHashIterator> hash_iter;
    CopyStripNodeHolder dst;
};
}

//! returns the number of elements of a list or hash
static size_t copy_strip_size(const AbstractQoreNode* n) {
    // another thread can change a container that weak references designate (qore#9670)
    QoreWeakReadGuard guard(copy_strip_weak_holders(n));
    return get_node_type(n) == NT_LIST ? static_cast<const QoreListNode*>(n)->size()
        : static_cast<const QoreHashNode*>(n)->size();
}

//! copies a value that needs a new container, stripping complex types, without recursion (qore#6117)
/** each container is added to the copy of the container it is in only once it is complete, as the container that it
    is added to accounts for what it holds when it is added
*/
// cold and not inlined: it must not change how the recursive copy, which copies the values met in practice, is compiled
__attribute__((cold, noinline)) static AbstractQoreNode* copy_strip_without_recursion(const AbstractQoreNode* n,
        QoreSharedCopies& shared) {
    assert(copy_strip_needs_container(n));
    // a frame cannot be moved, as it can hold a lock
    std::deque<CopyStripFrame> stack;
    stack.emplace_back(n);
    while (true) {
        bool descended = false;
        while (stack.back().next()) {
            QoreValue v = stack.back().current();
            if (v.hasNode() && copy_strip_needs_container(v.getInternalNode())) {
                const AbstractQoreNode* c = v.getInternalNode();
                if (AbstractQoreNode* copy = shared.find(c, copy_strip_size(c))) {
                    stack.back().add(QoreValue(copy));
                    continue;
                }
                stack.emplace_back(v.getInternalNode());
                descended = true;
                break;
            }
            stack.back().add(v.refSelf());
        }
        if (descended) {
            continue;
        }
        const AbstractQoreNode* src = stack.back().source();
        CopyStripNodeHolder done(stack.back().release());
        shared.add(src, done.get());
        stack.pop_back();
        if (stack.empty()) {
            return done.release();
        }
        stack.back().add(QoreValue(done.release()));
    }
}

static AbstractQoreNode* copy_strip_intern(const AbstractQoreNode* n, unsigned depth, QoreSharedCopies& shared);

static QoreValue copy_strip_intern(const QoreValue& n, unsigned depth, QoreSharedCopies& shared) {
    if (!n.hasNode()) {
        return n.refSelf();
    }
    return QoreValue(copy_strip_intern(n.getInternalNode(), depth, shared));
}

static QoreHashNode* do_copy_strip(const QoreHashNode* h, unsigned depth, QoreSharedCopies& shared) {
    // another thread can change a hash that weak references designate: it is read with the lock of these changes
    // (qore#9670)
    QoreWeakReadGuard guard(copy_strip_weak_holders(h));
    // tested again with the lock: such a change can have given the hash another type
    if (!copy_strip_needs_container(h)) {
        return h->hashRefSelf();
    }
    ReferenceHolder<QoreHashNode> nh(new QoreHashNode, nullptr);
    qore_hash_private* nhp = qore_hash_private::get(**nh);
    ConstHashIterator i(h);
    while (i.next()) {
        nhp->setKeyValueIntern(i.getKey(), copy_strip_intern(i.get(), depth + 1, shared));
    }
    return nh.release();
}

static QoreListNode* do_copy_strip(const QoreListNode* l, unsigned depth, QoreSharedCopies& shared) {
    // as for a hash above (qore#9670)
    QoreWeakReadGuard guard(copy_strip_weak_holders(l));
    // tested again with the lock, as for a hash above
    if (!copy_strip_needs_container(l)) {
        return l->listRefSelf();
    }
    ReferenceHolder<QoreListNode> nl(new QoreListNode, nullptr);
    ConstListIterator i(l);
    while (i.next()) {
        nl->push(copy_strip_intern(i.getValue(), depth + 1, shared), nullptr);
    }
    return nl.release();
}

static AbstractQoreNode* copy_strip_intern(const AbstractQoreNode* n, unsigned depth, QoreSharedCopies& shared) {
    if (!n) {
        return nullptr;
    }
    if (!has_complex_type(n)) {
        return n->refSelf();
    }
    switch (get_node_type(n)) {
        case NT_LIST:
        case NT_HASH: {
            if (!copy_strip_needs_container(n)) {
                return n->refSelf();
            }
            if (AbstractQoreNode* copy = shared.find(n, copy_strip_size(n))) {
                return copy;
            }
            // a deeply nested value is copied without recursion, so that it cannot overflow the stack (qore#6117)
            CopyStripNodeHolder copy(depth >= QORE_COPY_STRIP_RECURSION_LIMIT
                ? copy_strip_without_recursion(n, shared)
                : get_node_type(n) == NT_LIST
                    ? static_cast<AbstractQoreNode*>(do_copy_strip(static_cast<const QoreListNode*>(n), depth, shared))
                    : static_cast<AbstractQoreNode*>(do_copy_strip(static_cast<const QoreHashNode*>(n), depth,
                        shared)));
            shared.add(n, copy.get());
            return copy.release();
        }
        default:
            break;
    }
    return n->refSelf();
}

AbstractQoreNode* copy_strip_complex_types(const AbstractQoreNode* n) {
    QoreSharedCopies shared;
    return copy_strip_intern(n, 0, shared);
}

AbstractQoreNode* copy_strip_shared(const AbstractQoreNode* n, QoreSharedCopies& shared) {
    return copy_strip_intern(n, 0, shared);
}

DLLLOCAL QoreValue copy_strip_complex_types(const QoreValue& n) {
    if (n.isNothing()) {
        return QoreValue();
    }
    if (!n.hasNode()) {
        return n.refSelf();
    }
    return QoreValue(copy_strip_complex_types(n.getInternalNode()));
}

__attribute__((noinline, cold)) void strip_untyped_list_element(const QoreTypeInfo* vti, QoreValue& entry,
        ExceptionSink* xsink) {
    assert(entry.isPointer());
    assert(!QoreTypeInfo::hasType(vti));
    const AbstractQoreNode* n = entry.getPtr();
    if (n && vti != autoTypeInfo && has_complex_type(n)) {
        try {
            QoreTypeInfo::acceptAssignment(vti, "<lvalue>", entry, xsink, QLVTS_List);
        } catch (const std::bad_alloc&) {
            if (!xsink) {
                throw;
            }
            qore_raise_allocation_failure(xsink, "the conversion of a value for a list");
        }
    }
}
