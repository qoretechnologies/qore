/*
    QoreDotEvalOperatorNode.cpp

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
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreClassIntern.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/CallReferenceNode.h"
#include "qore/intern/CallReferenceCallNode.h"
#include "qore/intern/ObjectMethodReferenceNode.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/typed_hash_decl_private.h"

bool qore_object_call_variant_may_change(const QoreValue& expr, const QoreMethod* method, bool pseudo) {
    if (expr.hasNode() || !method || pseudo) {
        return qore_call_variant_may_change(expr);
    }
    return !qore_method_private::get(*method)->getFunction()->hasSingleCallVariant();
}

void QoreHashCallRefHelper::findDesignated(const AbstractQoreNode* op, const char* name) {
    QoreWeakReadGuard guard(qore_hash_private::get(*reinterpret_cast<const QoreHashNode*>(op))->weak_holders);
    ref = check_call_ref(op, name);
    if (ref && guard.isLocked()) {
        owned = const_cast<AbstractQoreNode*>(ref);
        owned->ref();
    }
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreDotEvalOperatorNode_name_storage("dot eval expression");
QoreString& QoreDotEvalOperatorNode::name = QoreDotEvalOperatorNode_name_storage.value;

template <bool Lexical>
QoreValue QoreDotEvalOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder op(left, xsink);
    if (*xsink) {
        return QoreValue();
    }
    // a receiver read from a variable or a container is borrowed; the arguments are evaluated after it, and an
    // argument can assign the variable or the container another value (o.m(o = new T())), which releases the only
    // reference to the receiver before the call runs, so the call holds its own reference to a borrowed receiver
    // while its arguments need evaluation: the call runs on the receiver it was given, as with a receiver of any
    // other kind and in every other execution mode
    ValueHolder borrowed_receiver(xsink);
    if (!op.isTemp() && op->hasNode()) {
        const QoreListNode* args = m->getArgs();
        if (args && args->needs_eval()) {
            borrowed_receiver = op->refSelf();
        }
    }
    // a temporary receiver lives until the end of the statement, so the rest of the chain - and a closure or call
    // reference that the method returns - can use it
    QoreStatementTempScope::holdReceiver(left, op, xsink);

    return evalWithBaseCommon<Lexical>(*op, xsink);
}

//! calls the method of the object of a weak reference
/** Out of line: GCC inlined MethodCallNode::exec() here depending on the size of the rest of the single compilation
    unit, which took another callee-saved register and more frame in evalWithBaseCommon(), paid by every call of a
    method of an object (issue #6381).  The measured case is evalWithBaseCommon<false>(); the helper is out of line
    for <true> as well, which is harmless, as a call through a weak reference is rare
*/
template <bool Lexical>
static QORE_INTERN_NOINLINE QoreValue qore_dot_eval_weakref_call(const MethodCallNode* m,
        LexicalSemanticPolicy policy, QoreValue base, ExceptionSink* xsink) {
    return m->execWithPolicy<Lexical>(policy, base.get<WeakReferenceNode>()->get(), xsink);
}

template <bool Lexical>
QoreValue QoreDotEvalOperatorNode::evalWithBaseCommon(QoreValue base, ExceptionSink* xsink) const {
    LexicalSemanticPolicy policy;
    if constexpr (Lexical) policy = getSemanticPolicy();
    // the type is read once (see the pseudo-method below)
    qore_type_t bt = base.getType();
    switch (bt) {
        case NT_WEAKREF: {
            // FIXME: inefficient
            return qore_dot_eval_weakref_call<Lexical>(m, policy, base, xsink);
        }

        case NT_WEAKREF_HASH: {
            // Built-in hash pseudo-methods take precedence over code stored under their name (qore#9710)
            if (!(m->isPseudo() && m->pseudoAcceptsType(NT_HASH)) && !pseudo_classes_hash_has_method(m->getName())) {
                // the hash is held with a reference of its own while its member is called (qore#7198)
                ReferenceHolder<QoreHashNode> h(base.get<WeakHashReferenceNode>()->lock(), xsink);
                QoreHashCallRefHelper member(*h, m->getName(), xsink);
                const AbstractQoreNode* ref = *member;
                if (ref) {
                    if constexpr (Lexical) {
                        return qore_resolved_call_reference_node_ops(
                            reinterpret_cast<const ResolvedCallReferenceNode*>(ref)).invokeLexical(m->getArgs(),
                                xsink, policy);
                    } else {
                        return reinterpret_cast<const ResolvedCallReferenceNode*>(ref)->invoke(m->getArgs(), xsink);
                    }
                }
            }
            // the type is known on this path, so it is not kept across the call above
            bt = NT_WEAKREF_HASH;
            break;
        }

        case NT_OBJECT: {
            QoreObject* o = const_cast<QoreObject*>(reinterpret_cast<const QoreObject*>(base.getInternalNode()));
            // FIXME: inefficient
            return m->execWithPolicy<Lexical>(policy, o, xsink);
        }

        case NT_HASH: {
            // a call that is not bound to a method of hashes finds what it calls by name
            if (!(m->isPseudo() && m->pseudoAcceptsType(NT_HASH))) {
                return evalHashByName<Lexical>(policy, base, xsink);
            }
            break;
        }

        default:
            break;
    }

    return evalPseudoWithBase<Lexical>(policy, base, bt, xsink);
}

template <bool Lexical>
QoreValue QoreDotEvalOperatorNode::evalHashByName(LexicalSemanticPolicy policy, QoreValue base,
        ExceptionSink* xsink) const {
    const char* mname = m->getName();
    // a built-in method takes precedence over code that the hash holds under its name, which is then not looked up
    // (qore#9710)
    if (const QoreMethod* pm = pseudo_classes_find_hash_method(mname)) {
        // a named call resolved at run time has a receiver of a class type
        assert(!m->getRuntimeArgNames());
        if constexpr (Lexical) {
            return pseudo_hash_method_eval(policy, *pm, base, m->getArgs(), xsink);
        } else {
            return pseudo_hash_method_eval(*pm, base, m->getArgs(), xsink);
        }
    }
    QoreHashCallRefHelper member(base.getInternalNode(), mname, xsink);
    if (const AbstractQoreNode* ref = *member) {
        if constexpr (Lexical) {
            return qore_resolved_call_reference_node_ops(
                reinterpret_cast<const ResolvedCallReferenceNode*>(ref)).invokeLexical(m->getArgs(), xsink, policy);
        } else {
            return reinterpret_cast<const ResolvedCallReferenceNode*>(ref)->invoke(m->getArgs(), xsink);
        }
    }
    return evalPseudoWithBase<Lexical>(policy, base, NT_HASH, xsink);
}

template <bool Lexical>
QoreValue QoreDotEvalOperatorNode::evalPseudoWithBase(LexicalSemanticPolicy policy, QoreValue base, qore_type_t bt,
        ExceptionSink* xsink) const {
    // FIXME: inefficient
    // the pseudo-method that the parse-time resolution bound is called only on a value of its class: a value of
    // another type (the value of a builtin whose declared type is wrong) finds the method by name in the pseudo-class
    // of its type below, as a value with no declared type does (qore#6813)
    if (m->isPseudo() && (bt == NT_NOTHING || m->pseudoAcceptsType(bt))) {
        return m->execPseudoWithPolicy<Lexical>(policy, base, bt, xsink);
    }

    // a named call of a method of an object resolved at run time by parameter name whose receiver is not an object
    if (m->getRuntimeArgNames()) {
        return m->execPseudoNamed(policy, base, xsink);
    }

    if constexpr (Lexical) return pseudo_classes_eval(policy, base, m->getName(), m->getArgs(), xsink);
    else return pseudo_classes_eval(base, m->getName(), m->getArgs(), xsink);
}
QoreValue QoreDotEvalOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

QoreValue QoreDotEvalOperatorNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<true>(needs_deref, xsink);
}

QoreValue QoreDotEvalOperatorNode::evalWithBase(QoreValue base, ExceptionSink* xsink) const {
    return evalWithBaseCommon<false>(base, xsink);
}

//! the check of a call reference or closure in a hash member called as a method of the hash: as
//! ResolvedCallReferenceNode::invoke(), which raises the error of a method call reference whose object has been
//! deleted before it evaluates the arguments (issue #6225), and that of the lookup of the method of a reference to a
//! method of an object by name, which the call makes before the arguments as well (qore#8371): that of a call with
//! positional arguments, as the parser accepts no named arguments for a call of a hash member; a closure is always
//! callable
static int qore_check_hash_call_ref(const AbstractQoreNode* ref, ExceptionSink* xsink) {
    return ref->getType() == NT_FUNCREF
        ? qore_call_reference_check_target(static_cast<const ResolvedCallReferenceNode*>(ref), xsink, true)
        : 0;
}

//! the lookup by name of the method of a call on @a obj, whose class is neither the call's parse-time class nor that
//! of its method, before the arguments are evaluated, as AbstractMethodCallNode::exec() looks it up: it can find a
//! private method or no method (issue #5824)
/** @tparam SelfCall true for an unqualified call through self (@a self_call), which looks the method up from its class
    context as it is (qore#8359), false for a call on another object, which looks it up from the current class context
    if it has private access to the object's class, else from none

    The cache is keyed by the current class context in both cases, as the tests of the cache before this check (the IR
    interpreter, JIT and AOT code, qore_call_target_cache_hit()) read it; the class context that a self call looks the
    method up from is its own, which is the same for every run of the call, or the current one, so the key gives the
    lookup of a call site.
*/
template <bool SelfCall>
static QORE_INTERN_ALWAYS_INLINE int qore_check_method_lookup_by_name(QoreObject* obj, const QoreClass* obj_class,
        const char* name, const QoreCallTargetCheckCache* cache, const SelfFunctionCallNode* self_call,
        ExceptionSink* xsink) {
    const qore_class_private* obj_class_priv = qore_class_private::get(*obj_class);
    const qore_class_private* runtime_class = runtime_get_class();
    // a lookup that found a method for the object's class from the same class context finds it again, also in another
    // Program while it is alive (qore#8451)
    const bool stable = cache && obj_class_priv->runtimeMethodLookupIsStable();
    const bool cacheable = cache && (stable || obj_class_priv->runtimeMethodCheckCacheableSlow());
    if (cacheable && cache->hit(obj_class, runtime_class)) {
        return 0;
    }
    const qore_class_private* class_ctx;
    if constexpr (SelfCall) {
        // as SelfFunctionCallNode::evalImpl(): from the call's class context, read only here, or the current one, as
        // it is: self is an object of that class or of a subclass, also one that inherits it through a
        // private:internal parent class, to which the class context has no private access (qore#8359)
        assert(self_call);
        class_ctx = self_call->getClassContext();
        if (!class_ctx) {
            class_ctx = runtime_class;
        }
    } else {
        // as MethodCallNode::exec()
        assert(!self_call);
        class_ctx = runtime_class;
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*obj_class, class_ctx)) {
            class_ctx = nullptr;
        }
    }
    // read before the lookup: a change of the method tables during the lookup makes the entry stale
    const uint64_t epoch = cacheable ? qore_get_method_dispatch_epoch() : 0;
    bool found_method = false;
    int rc = obj_class_priv->checkMethodForEval(obj, name, class_ctx, xsink, &found_method);
    if (!rc && found_method && cacheable) {
        cache->set(obj_class, runtime_class, epoch, !stable);
    }
    return rc;
}

int qore_check_object_method_call(QoreObject* obj, const char* name, const QoreClass* qc, const QoreMethod* method,
        const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink, const QoreCallTargetCheckCache* cache) {
    // as AbstractMethodCallNode::exec(), up to the evaluation of the arguments
    if (!obj->isValid()) {
        qore_raise_deleted_method_call(xsink, obj, name, qc, method, variant);
        return -1;
    }
    // the method resolved at parse time is called on an object of the parse-time class or of the method's class
    const QoreClass* obj_class = obj->getClass();
    if (qc && method && (obj_class == qc || obj_class == method->getClass())) {
        return 0;
    }
    return qore_check_method_lookup_by_name<false>(obj, obj_class, name, cache, nullptr, xsink);
}

int qore_check_self_method_call(QoreObject* obj, const SelfFunctionCallNode* self_call, ExceptionSink* xsink) {
    // as AbstractMethodCallNode::exec(), which SelfFunctionCallNode::evalImpl() calls, up to the evaluation of the
    // arguments
    if (!obj->isValid()) {
        qore_raise_deleted_method_call(xsink, obj, self_call->getMethodName(), self_call->getClass(),
            self_call->getMethod(), self_call->getVariant());
        return -1;
    }
    // the method resolved at parse time is called on an object of the parse-time class or of the method's class
    const QoreClass* obj_class = obj->getClass();
    const QoreClass* qc = self_call->getClass();
    const QoreMethod* method = self_call->getMethod();
    if (qc && method && (obj_class == qc || obj_class == method->getClass())) {
        return 0;
    }
    return qore_check_method_lookup_by_name<true>(obj, obj_class, self_call->getMethodName(), &self_call->check_cache,
        self_call, xsink);
}

int qore_check_method_call_receiver(QoreValue base, const char* name, const QoreClass* qc,
        const QoreMethod* method, const AbstractQoreFunctionVariant* variant, bool pseudo, ExceptionSink* xsink,
        const QoreCallTargetCheckCache* cache) {
    // the dispatch of QoreDotEvalOperatorNode::evalWithBase(), up to the evaluation of the arguments
    QoreObject* obj = nullptr;
    switch (base.getType()) {
        case NT_WEAKREF:
            obj = base.get<WeakReferenceNode>()->get();
            break;

        case NT_WEAKREF_HASH: {
            // Built-in hash pseudo-methods take precedence over code stored under their name (qore#9710)
            if (!(pseudo && qore_pseudo_class_accepts_type(qc, NT_HASH)) && !pseudo_classes_hash_has_method(name)) {
                // a check that keeps nothing: the hash is held while its member is checked (qore#7198)
                ReferenceHolder<QoreHashNode> h(base.get<WeakHashReferenceNode>()->lock(), xsink);
                QoreHashCallRefHelper member(*h, name, xsink);
                if (const AbstractQoreNode* ref = *member) {
                    return qore_check_hash_call_ref(ref, xsink);
                }
            }
            break;
        }

        case NT_OBJECT:
            obj = const_cast<QoreObject*>(base.get<const QoreObject>());
            break;

        case NT_HASH: {
            // Built-in hash pseudo-methods take precedence over code stored under their name (qore#9710)
            if (!(pseudo && qore_pseudo_class_accepts_type(qc, NT_HASH)) && !pseudo_classes_hash_has_method(name)) {
                QoreHashCallRefHelper member(base.getInternalNode(), name, xsink);
                if (const AbstractQoreNode* ref = *member) {
                    return qore_check_hash_call_ref(ref, xsink);
                }
            }
            break;
        }

        default:
            break;
    }

    if (obj) {
        return qore_check_object_method_call(obj, name, qc, method, variant, xsink, cache);
    }

    if (pseudo) {
        // as MethodCallNode::execPseudo(): no value is dispatched to the methods of the "<nothing>" class by name; the
        // method resolved at parse time is called otherwise
        qore_type_t t = base.getType();
        if (t == NT_NOTHING) {
            if (qc != QC_PSEUDONOTHING) {
                return qore_class_private::get(*QC_PSEUDONOTHING)->runtimeFindPseudoMethod(base,
                    method ? method->getName() : name, xsink) ? 0 : -1;
            }
            return 0;
        }
        // the call takes the method that it resolved only for a value of its class, and finds it by name otherwise
        // (see qore_pseudo_class_accepts_type()), so the value is checked as the call will make it (qore#6813)
        if (!qore_pseudo_class_accepts_type(qc, t)) {
            return pseudo_classes_check_method(base, name, xsink);
        }
        return 0;
    }

    return pseudo_classes_check_method(base, name, xsink);
}

int QoreDotEvalOperatorNode::checkReceiver(QoreValue base, ExceptionSink* xsink) const {
    return qore_check_method_call_receiver(base, m->getName(), m->getClass(), m->getMethod(), m->getVariant(),
        m->isPseudo(), xsink, &m->check_cache);
}

QoreValue QoreDotEvalOperatorNode::evalRuntimeNamedWithArgs(QoreListNode* args, ExceptionSink* xsink) const {
    assert(m->getRuntimeArgNames());
    ReferenceHolder<QoreListNode> args_holder(args, xsink);
    ValueHolder base(args ? args->shift() : QoreValue(), xsink);
    // a copy of the call with the arguments, which keeps the names of the arguments; compiled code (the only caller)
    // has the default semantic policy
    ReferenceHolder<MethodCallNode> call(new MethodCallNode(*m, args_holder.release()), xsink);
    switch (base->getType()) {
        case NT_WEAKREF:
            return call->exec(base->get<WeakReferenceNode>()->get(), xsink);

        case NT_OBJECT:
            return call->exec(const_cast<QoreObject*>(base->get<const QoreObject>()), xsink);

        default:
            break;
    }
    return call->execPseudoNamed({}, *base, xsink);
}

// A hash calls a code member when the method name is not a built-in hash pseudo-method (qore#9710).
static bool hashMayCallMember(const QoreTypeInfo* receiver) {
    if (!QoreTypeInfo::parseAcceptsReturns(receiver, NT_HASH)) {
        return false;
    }
    // A hashdecl can have a subtype that adds a callable member of this name.
    const QoreTypeInfo* member_type = QoreTypeInfo::getComplexHashValueType(receiver);
    return !QoreTypeInfo::hasType(member_type) || QoreTypeInfo::parseAccepts(member_type, codeTypeInfo);
}

int QoreDotEvalOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    int err = parseInitIntern(val, parse_context);
    // a pure builtin call on values is folded to its value only in the initializer of a redeclaration of another
    // module's constant while it is compared with that constant: the redeclaration is dropped after the comparison,
    // so no parse tree that is compiled or stored is changed (qore#9159)
    if (!err && (parse_context.pflag & PF_CONST_EXPRESSION) && qore_parse_redeclaration_fold_active()
        && val.getInternalNode() == this) {
        parseFoldPureCall(val, parse_context);
    }
    return err;
}

//! Returns true if a value that a pure call returned can replace the call in a constant initializer
/** A scalar value, or a list or hash of such values: not an object (ex: the iterator that pairIterator() returns),
    whose state the readers of the constant would share, nor any other node
*/
static bool q_is_plain_folded_value(const QoreValue& v) {
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
        case NT_INT:
        case NT_FLOAT:
        case NT_NUMBER:
        case NT_BOOLEAN:
        case NT_STRING:
        case NT_BINARY:
        case NT_DATE:
            return true;
        case NT_LIST: {
            ConstListIterator i(v.get<const QoreListNode>());
            while (i.next()) {
                if (!q_is_plain_folded_value(i.getValue())) {
                    return false;
                }
            }
            return true;
        }
        case NT_HASH: {
            ConstHashIterator i(v.get<const QoreHashNode>());
            while (i.next()) {
                if (!q_is_plain_folded_value(i.get())) {
                    return false;
                }
            }
            return true;
        }
        default:
            return false;
    }
}

void QoreDotEvalOperatorNode::parseFoldPureCall(QoreValue& val, QoreParseContext& parse_context) {
    if (!left.isValue() || !m->isPseudo()) {
        return;
    }
    const AbstractQoreFunctionVariant* variant = m->getVariant();
    if (!variant || variant->getCallType() != CT_BUILTIN) {
        return;
    }
    int64 flags = variant->getFlags();
    if ((flags & QCF_CONSTANT) != QCF_CONSTANT
        && !((flags & QCF_RET_VALUE_ONLY) && (flags & QCF_NO_DOMAIN_THROW))) {
        return;
    }
    if (const QoreListNode* args = m->getArgs()) {
        for (size_t i = 0, e = args->size(); i < e; ++i) {
            if (!args->retrieveEntry(i).isValue()) {
                return;
            }
        }
    }
    ExceptionSink xsink;
    {
        ValueEvalOptimizedRefHolder v(this, &xsink);
        // only a plain value replaces the call; otherwise (an exception, which the call raises when the constant is
        // initialized at run time, or an object) the call is kept, and the value released here
        if (!xsink && q_is_plain_folded_value(*v)) {
            // the node is released when it is replaced with the value
            ParseNodeReplaceHolder del(this, val);
            val = v.takeReferencedValue();
            parse_context.typeInfo = val.getTypeInfo();
            return;
        }
    }
    // an exception of the call, or of the release of a value that is not folded
    xsink.clear();
}

bool QoreDotEvalOperatorNode::parseReceiverGivesDeclaredResult(const QoreTypeInfo* ti) const {
    if ((ti != bigIntTypeInfo && ti != boolTypeInfo) || left.getType() != NT_VARREF || !m->isPseudo()) {
        return false;
    }
    const VarRefNode* var = left.get<const VarRefNode>();
    const qore_var_t var_type = var->getType();
    if ((var_type != VT_LOCAL && var_type != VT_CLOSURE && var_type != VT_LOCAL_TS) || !var->ref.id) {
        return false;
    }
    // the declared type, not the narrowed one; a type that also takes no value is not that of a list or a hash only,
    // and a reference is read as the value that it names, which can have any type
    const QoreTypeInfo* declared = var->ref.id->getTypeInfo();
    if (QoreTypeInfo::isReference(declared)) {
        return false;
    }
    const char* class_name = QoreTypeInfo::isType(declared, NT_LIST) ? "<list>"
        : (QoreTypeInfo::isType(declared, NT_HASH) ? "<hash>" : nullptr);
    const QoreMethod* method = m->getMethod();
    const AbstractQoreFunctionVariant* variant = m->getVariant();
    return class_name && method && variant && !variant->isUser() && !strcmp(method->getClass()->getName(), class_name);
}

//! returns true if every value of the type is a hash
bool qore_type_is_hash(const QoreTypeInfo* type_info) {
    if (!QoreTypeInfo::hasType(type_info)) {
        return false;
    }
    for (const QoreReturnSpec& spec : type_info->return_vec) {
        if (spec.spec.getType() != NT_HASH) {
            return false;
        }
    }
    return true;
}

int QoreDotEvalOperatorNode::parseInitBraceCall(QoreValue& val, QoreParseContext& parse_context,
        const QoreTypeInfo* receiver_type, int err) {
    assert(val.getInternalNode() == this);
    ParseNodeReplaceHolder del(this, val);
    const QoreProgramLocation* call_loc = loc;
    QoreValue receiver = left;
    left = QoreValue();
    QoreValue target;
    // a hash type gives the call the return type of the code of the element.  A variable of a declared hash type that
    // holds no value has no code to call, as a hash without the key: a built-in method called instead could return a
    // value of another type than the code's
    if (qore_type_is_hash(receiver_type)) {
        target = new QoreHashObjectDereferenceOperatorNode(call_loc, receiver, new QoreStringNode(m->getName()),
            nullptr, true);
    } else {
        // what is called depends on the value: see qore_make_brace_call_target()
        ParseObjectMethodReferenceNode* ref = new ParseObjectMethodReferenceNode(call_loc, receiver,
            strdup(m->getName()));
        ref->setBraceCall();
        target = ref;
    }
    CallReferenceCallNode* call = qore_make_reference_call(getSemanticPolicy(), call_loc, target, m->takeParseArgs());
    val = call;
    parse_context.typeInfo = nullptr;
    // the receiver, which is initialized already, is not initialized again
    if (parse_init_same_level(call, val, parse_context) && !err) {
        err = -1;
    }
    return err;
}

int QoreDotEvalOperatorNode::parseInitIntern(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    int err = parse_init_value(left, parse_context);
    const QoreTypeInfo* typeInfo = parse_context.typeInfo;
    // a receiver of a type parameter's type has its bound (the methods of a class bound), or any type if it has none,
    // whose method is then dispatched at run time (qore#5774)
    if (const QoreTypeInfo* src = QoreTypeInfo::getTypeParameterSourceType(typeInfo)) {
        typeInfo = src;
    }
    // x{"name"}(...) with the name of a built-in hash method: a receiver that can be a hash is not called as x.name()
    if (brace_call && (!QoreTypeInfo::hasType(typeInfo) || QoreTypeInfo::parseAccepts(hashTypeInfo, typeInfo))) {
        return parseInitBraceCall(val, parse_context, typeInfo, err);
    }
    bool readonly_receiver = parse_is_readonly_receiver_expression(left, parse_context.pflag);

    // Store the source type for iterator element type inference in map operators
    m->setSourceType(typeInfo);

    QoreClass* qc = const_cast<QoreClass*>(QoreTypeInfo::getUniqueReturnClass(typeInfo));

    const QoreMethod* meth = nullptr;

    const char* mname = m->getName();

    // a method call in an expression that may not use user code is recorded (qore#9207): one of a user class, of a
    // value whose class is not known when it is parsed, which can be an object of a user class, and one that a hash
    // can take for the code that it holds under the name; a call of a method of a builtin class or of a pseudo-method
    // of a value that cannot be an object or a hash that holds code calls builtin code
    if (parse_context.user_code && parse_context.user_code->empty()) {
        const QoreClass* uqc = qc ? qc : QoreTypeInfo::getUniqueReturnClassOrNothing(typeInfo);
        if (uqc) {
            if (!uqc->isSystem()) {
                std::string mpath = uqc->getName();
                mpath += "::";
                mpath += mname;
                parse_context.recordUserCode("calls user method", mpath.c_str(), "()");
            } else {
                // the arguments can be converted to a hashdecl that the type arguments of the class name
                typed_hash_decl_private::parseRecordReceiverUserCode(typeInfo, parse_context);
            }
        } else if (!QoreTypeInfo::hasType(typeInfo) || QoreTypeInfo::parseAccepts(objectTypeInfo, typeInfo)) {
            parse_context.recordUserCode("calls method", mname, "()");
            parse_context.user_code->append(" of a value whose class is not known when it is parsed");
        } else if (hashMayCallMember(typeInfo) && !pseudo_classes_hash_has_method(mname)) {
            parse_context.recordUserCode("calls method", mname, "()");
            parse_context.user_code->append(" of a hash, which can call the code that the hash holds under the name");
        }
    }

    //printd(5, "QoreDotEvalOperatorNode::parseInitImpl() this: %p %s::%s() (ti: %s)\n", this,
    //    qc ? qc->getName() : "n/a", mname, QoreTypeInfo::getName(typeInfo));

    if (!qc) {
        // a call with named arguments through a receiver that is an object of a single class or no value (*X): bind
        // the arguments by name with the signature of the class's method; the method is not saved for the call, so
        // it is still dispatched at runtime, and a receiver with no value is handled as before
        // a static method called through such a receiver is bound to its declared class, as Class::method() is, with
        // positional arguments too (qore#5990)
        const QoreParseListNode* parse_args = m->getParseArgs();
        bool named_args = parse_args && parse_args->hasNamedArgs();
        const QoreClass* nqc = QoreTypeInfo::getUniqueReturnClassOrNothing(typeInfo);
        if (nqc) {
            qore_class_private::parseInitPartial(*const_cast<QoreClass*>(nqc));
            qore_class_private* class_ctx = parse_get_class_priv();
            if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*nqc, class_ctx)) {
                class_ctx = nullptr;
            }
            meth = qore_class_private::get(*const_cast<QoreClass*>(nqc))->parseFindAnyMethod(mname, class_ctx);
            // a normal method of a parent class found for a class whose abstract methods, once resolved, can give it
            // a method of the name: the call calls that method (qore#7411)
            bool bind_pending = meth && strcmp(mname, "copy") && !meth->isStatic()
                && !qore_class_private::get(*meth->getClass())->sameClass(*qore_class_private::get(*nqc))
                && !qore_class_private::parseCalledAsOwnMethod(*meth, class_ctx)
                && qore_class_private::get(*nqc)->parseAbstractMethodPending(mname);
            // a class that sandboxed code declared cannot call the private methods of a class that trusted code
            // declared (qore#6843): the method that the call calls is checked, as for a call through an object of the
            // class, so once the abstract methods are resolved if they can give the class a method of the name
            // (qore#7644); a named call checks it when it is bound below
            if (meth && strcmp(mname, "copy")) {
                if (!bind_pending) {
                    if (parseCheckBindMethodAccess(meth, *nqc)) {
                        return -1;
                    }
                } else if (!named_args) {
                    QoreDeferredMethodBindContext ctx(parse_context);
                    qore_root_ns_private::get(*getRootNS())->parseDeferMethodBind(this,
                        [this, ctx, nqc, meth]() mutable -> int {
                            QoreDeferredMethodBindScope scope(ctx);
                            return parseCheckBindMethodAccess(parseFindPendingBindMethod(*nqc, meth), *nqc);
                        });
                }
            }
            if (qore_class_private::parseNeedsReceiverDispatch(*nqc, meth)) {
                return parseReceiverDispatch(parse_context, *nqc, *meth, typeInfo, readonly_receiver, err);
            }
            if (meth && strcmp(mname, "copy") && meth->isStatic()) {
                m->parseSetClassAndMethod(nqc, meth);
                parse_context.typeInfo = nullptr;
                m->setAllowRuntimeArgNames();
                if (m->parseArgs(parse_context, qore_method_private::get(*meth)->getFunction(), nullptr) && !err) {
                    err = -1;
                }
                // the result type is not known: a receiver with no value is dispatched to a pseudo-method of the
                // value (such as typeCode()), not to the method
                parse_context.typeInfo = returnTypeInfo = nullptr;
                return err;
            }
            if (meth && strcmp(mname, "copy") && named_args) {
                parse_context.typeInfo = nullptr;
                // a normal method of a parent class found for a class whose abstract methods, once resolved, can give
                // it a method of the name: the names are bound once they are resolved (qore#7411)
                if (bind_pending) {
                    QoreParseCallArgs call_args;
                    if (m->parseInitCallArgs(parse_context, call_args) && !err) {
                        err = -1;
                    }
                    parse_context.typeInfo = returnTypeInfo = nullptr;
                    QoreDeferredMethodBindContext ctx(parse_context);
                    qore_root_ns_private::get(*getRootNS())->parseDeferMethodBind(this,
                        [this, ctx, call_args = std::move(call_args), nqc, meth, readonly_receiver]() mutable -> int {
                            QoreDeferredMethodBindScope scope(ctx);
                            // the method that the call calls now that the abstract methods are resolved
                            const QoreMethod* bm = parseFindPendingBindMethod(*nqc, meth);
                            // the method that the call calls is checked, as by parseBindMethod() (qore#7644)
                            if (parseCheckBindMethodAccess(bm, *nqc)) {
                                return -1;
                            }
                            return parseBindOrNothingNamedCall(scope.parse_context, nqc, bm, readonly_receiver,
                                &call_args, 0);
                        });
                    return err;
                }
                return parseBindOrNothingNamedCall(parse_context, nqc, meth, readonly_receiver, nullptr, err);
            }
            meth = nullptr;
        }

        // if the left side has a type and it's not an object, then we try to match pseudo-methods
        if (QoreTypeInfo::hasType(typeInfo)
            && !QoreTypeInfo::parseAccepts(objectTypeInfo, typeInfo)) {
            // check for pseudo-methods
            bool possible_match;
            meth = pseudo_classes_find_method(typeInfo, mname, qc, possible_match);

            if (meth) {
                m->setPseudo(typeInfo);
                // save method for optimizing calls later
                m->parseSetClassAndMethod(qc, meth);

                // check parameters, if any
                parse_context.typeInfo = nullptr;
                QoreFunction* func = qore_method_private::get(*meth)->getFunction();
                if (m->parseArgs(parse_context, func, nullptr) && !err) {
                    err = -1;
                }
                if (readonly_receiver
                    && check_readonly_receiver_method_call(loc, mname,
                        static_cast<const MethodVariantBase*>(m->getParseCheckVariant()), func)
                    && !err) {
                    err = -1;
                }
                returnTypeInfo = parse_context.typeInfo;
                return err;
            } else if (!possible_match && !QoreTypeInfo::parseAccepts(hashTypeInfo, typeInfo)) {
                // issue an error if there was no match and it's not a hash
                QoreStringNode* edesc = new QoreStringNode;
                edesc->sprintf("no pseudo-method <%s>.%s() can be found", QoreTypeInfo::getName(typeInfo), mname);
                qore_program_private::makeParseException(parse_context.pgm, *loc, "PARSE-TYPE-ERROR", edesc);
                if (!err) {
                    err = -1;
                }
            }
        }

        QoreValue tmp = m;
        if (parse_init_same_level(m, tmp, parse_context) && !err) {
            err = -1;
        }
        assert(tmp.getInternalNode() == m);
        return err;
    }

    // make sure method arguments and return types are resolved
    qore_class_private::parseInitPartial(*qc);

    assert(m);

    qore_class_private* class_ctx = parse_get_class_priv();
    if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(*qc, class_ctx)) {
        class_ctx = nullptr;
    }
    // method access is already checked here
    meth = qore_class_private::get(*qc)->parseFindAnyMethod(mname, class_ctx);

    /*
    printd(5, "QoreDotEvalOperatorNode::parseInitImpl() %s::%s() method: %p (%s) (abstract: %s) class_ctx: %p (%s)\n",
        qc->getName(), mname, meth, meth ? meth->getClassName() : "n/a",
        meth && qore_method_private::get(*meth)->isAbstract() ? "true": "false",
        class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a");
    */

    const QoreListNode* args = m->getArgs();
    if (!strcmp(mname, "copy")) {
        if (readonly_receiver) {
            parseException(*loc, "READONLY-RECEIVER-ERROR",
                "cannot call non-const copy() on read-only receiver");
            if (!err) {
                err = -1;
            }
        }
        if (args && args->size()) {
            parse_error(*loc, "no arguments may be passed to copy methods (%lu argument%s given in call to " \
                "%s::copy())", args->size(), args->size() == 1 ? "" : "s", qc->getName());
            if (!err) {
                err = -1;
            }
        }

        // do not save method pointer for copy methods
        QoreValue tmp = m;
        parse_context.typeInfo = nullptr;
        if (parse_init_same_level(m, tmp, parse_context) && !err) {
            err = -1;
        }
        assert(tmp.getInternalNode() == m);
        parse_context.typeInfo = returnTypeInfo = qc->getTypeInfo();
        return err;
    }

    if (qore_class_private::parseNeedsReceiverDispatch(*qc, meth)) {
        if (parseCheckBindMethodAccess(meth, *qc)) {
            return -1;
        }
        return parseReceiverDispatch(parse_context, *qc, *meth, typeInfo, readonly_receiver, err);
    }

    if (!meth) {
        // if there is no method, then check for a methodGate() method or a pseudo-method
        if (!qore_class_private::get(*qc)->parseHasMethodGate()) {
            bool member_callable = false;
            const qore_class_private* member_class_ctx = nullptr;
            ClassAccess member_access = Public;
            const QoreMemberInfo* mi = qore_class_private::get(*qc)->parseFindMember(mname, member_class_ctx,
                member_access);
            // a member of the name that can hold code: at run time, the call calls the code that the member holds
            // (qore_class_private::evalMethod()), so it is not bound to the signature of the pseudo-method of the
            // name, and a named call binds its names at run time to the parameters of that code (qore#6361); a
            // private member called from outside its class is called the same way at run time
            if (mi) {
                const QoreTypeInfo* member_type_info = mi->parseGetTypeInfo();
                if (!QoreTypeInfo::hasType(member_type_info)
                    || QoreTypeInfo::parseAccepts(member_type_info, codeTypeInfo)) {
                    member_callable = true;
                    m->setRuntimeNamedMemberCall();
                }
            }

            // check if it could be a pseudo-method call
            if (!member_callable) {
                meth = pseudo_classes_find_method(NT_OBJECT, mname, qc);
            }
            if (meth) {
                m->setPseudo(qc->getTypeInfo());
            } else if (!member_callable) {
                raise_nonexistent_method_call_warning(loc, qc, mname);
            }
        }

        // allow the method to be resolved at runtime
        if (!meth) {
            if (readonly_receiver) {
                const QoreMethod* gate = qore_class_private::get(*qc)->parseGetMethodGate();
                if (gate) {
                    QoreFunction* gate_func = qore_method_private::get(*gate)->getFunction();
                    gate_func->resolvePendingSignatures();
                    QoreFunctionIterator vi(*gate_func);
                    while (vi.next()) {
                        if (check_readonly_receiver_method_call(loc, "methodGate",
                                static_cast<const MethodVariantBase*>(vi.getVariant()), gate_func) && !err) {
                            err = -1;
                        }
                    }
                }

                if (!gate) {
                    parseException(*loc, "READONLY-RECEIVER-ERROR",
                        "cannot resolve const method or const methodGate() for readonly receiver method call '%s()'",
                        mname);
                    if (!err) {
                        err = -1;
                    }
                }
            }
            QoreValue tmp = m;
            if (parse_init_same_level(m, tmp, parse_context) && !err) {
                err = -1;
            }
            assert(tmp.getInternalNode() == m);
            return err;
        }
    }
    assert(meth);

    // a normal method of a parent class found for a class whose abstract methods, once resolved, can give it a method
    // of the name: the call is bound once they are resolved, so that it calls the method that it calls at run time
    // (qore#7411); its type is not known before
    if (!meth->isStatic() && !m->isPseudo()
            && !qore_class_private::get(*meth->getClass())->sameClass(*qore_class_private::get(*qc))
            && !qore_class_private::parseCalledAsOwnMethod(*meth, class_ctx)
            && qore_class_private::get(*qc)->parseAbstractMethodPending(mname)) {
        QoreParseCallArgs call_args;
        if (m->parseInitCallArgs(parse_context, call_args) && !err) {
            err = -1;
        }
        // the type of the call until it is bound: that of the variants that its arguments can select, if they have one
        parse_context.typeInfo = returnTypeInfo = call_args.named_args ? nullptr
            : qore_class_private::get(*qc)->parseAbstractMethodPendingReturnType(mname, call_args.arg_type_info,
                class_ctx);
        QoreDeferredMethodBindContext ctx(parse_context);
        qore_root_ns_private::get(*getRootNS())->parseDeferMethodBind(this,
            [this, ctx, call_args = std::move(call_args), qc, meth, readonly_receiver]() mutable -> int {
                QoreDeferredMethodBindScope scope(ctx);
                return parseDeferredMethodBind(scope.parse_context, qc, meth, readonly_receiver, call_args);
            });
        return err;
    }
    err = parseBindMethod(parse_context, qc, meth, readonly_receiver, nullptr, err);
    // A subclass may implement the name of an inherited pseudo-method with an unrelated return type (qore#7362); a
    // pseudo-method call is always bound here, never deferred (qore#7411), so the receiver's type is known
    if (m->isPseudo() && !QoreTypeInfo::getUniqueReturnClass(typeInfo)->isFinal()) {
        parse_context.analysis.clear();
        parse_context.typeInfo = returnTypeInfo = nullptr;
    }
    return err;
}

int QoreDotEvalOperatorNode::parseBindOrNothingNamedCall(QoreParseContext& parse_context, const QoreClass* nqc,
        const QoreMethod* meth, bool readonly_receiver, QoreParseCallArgs* call_args, int err) {
    const char* mname = m->getName();
    QoreFunction* func = qore_method_private::get(*meth)->getFunction();
    // the arguments are bound by name at run time when the variants that could be selected name their
    // parameters differently (see AbstractMethodCallNode::execNamed())
    m->setAllowRuntimeArgNames();
    // a named call of a normal method is resolved at run time on the class of the object, as a positional
    // call; a static method called through an object is bound to the receiver's declared class (qore#5990)
    if (!meth->isStatic()) {
        m->setVirtualNamedDispatch();
    }
    if ((call_args ? m->parseArgsFindVariant(parse_context, func, nullptr, *call_args)
            : m->parseArgs(parse_context, func, nullptr)) && !err) {
        err = -1;
    }
    if (!err && nqc && nqc->isSystem() && !strcmp(nqc->getName(), "ThreadPool") && !strcmp(mname, "submit")) {
        if (const QoreParseListNode* submit_pargs = m->getParseArgs(); submit_pargs && submit_pargs->size() >= 1) {
            qore_program_private::recordCallableThreadStart(parse_context.pgm, submit_pargs->get(0),
                0, loc, "ThreadPool::submit");
        } else if (const QoreListNode* submit_args = m->getArgs(); submit_args && submit_args->size() >= 1) {
            qore_program_private::recordCallableThreadStart(parse_context.pgm, submit_args->retrieveEntry(0),
                0, loc, "ThreadPool::submit");
        }
    }
    // a call resolved at run time by parameter name keeps the method of the receiver's static type, which
    // it is resolved on when the object is of that class (otherwise on the method of the class of the
    // object; see AbstractMethodCallNode::execNamed())
    if (m->getRuntimeArgNames() && !m->getMethod()) {
        m->parseSetClassAndMethod(nqc, meth);
    }
    if (readonly_receiver
        && check_readonly_receiver_method_call(loc, mname,
            static_cast<const MethodVariantBase*>(m->getParseCheckVariant()), func)
        && !err) {
        err = -1;
    }
    // the return type is not known, because a receiver with no value is not dispatched to the method
    parse_context.typeInfo = returnTypeInfo = nullptr;
    return err;
}

int QoreDotEvalOperatorNode::parseDeferredMethodBind(QoreParseContext& parse_context, const QoreClass* qc,
        const QoreMethod* meth, bool readonly_receiver, QoreParseCallArgs& call_args) {
    return parseBindMethod(parse_context, qc, parseFindPendingBindMethod(*qc, meth), readonly_receiver, &call_args,
        0);
}

const QoreMethod* QoreDotEvalOperatorNode::parseFindPendingBindMethod(const QoreClass& qc, const QoreMethod* meth)
        const {
    // found as when the call was parsed
    qore_class_private* class_ctx = parse_get_class_priv();
    if (class_ctx && !qore_class_private::parseCheckPrivateClassAccess(qc, class_ctx)) {
        class_ctx = nullptr;
    }
    const QoreMethod* nm = qore_class_private::get(const_cast<QoreClass&>(qc))->parseFindAnyMethod(m->getName(),
        class_ctx);
    // the call keeps the method found when it was parsed if the lookup finds no other normal method
    return nm && !nm->isStatic() ? nm : meth;
}

int QoreDotEvalOperatorNode::parseReceiverDispatch(QoreParseContext& parse_context, const QoreClass& receiver,
        const QoreMethod& lexical, const QoreTypeInfo* receiver_type, bool readonly_receiver, int err) {
    QoreParseCallArgs args;
    if (m->parseInitCallArgs(parse_context, args)) {
        return -1;
    }
    const QoreMethod* declared = qore_class_private::get(const_cast<QoreClass&>(receiver))->parseFindAnyMethod(
        m->getName(), qore_class_private::get(receiver));
    QoreFunction* func = qore_method_private::get(lexical)->getFunction();
    func->resolvePendingSignatures();
    if (readonly_receiver) {
        for (const QoreMethod* candidate : {&lexical, declared}) {
            if (candidate && check_readonly_receiver_method_call(loc, m->getName(), nullptr,
                    qore_method_private::get(*candidate)->getFunction())) {
                return -1;
            }
        }
    }
    // Preserve the lexical signature's normal parse checks. A parent method can accept
    // arguments the lexical method does not, in which case validate against the parent.
    if (declared && declared->getAccess() != Internal) {
        bool matches = false;
        if (args.named_args) {
            func->parseRuntimeNamedReturnType(args.arg_type_info, args.arg_names, parse_get_class_priv(),
                parse_get_parse_options(), &matches);
        } else {
            bool runtime_possible = false;
            matches = func->parseFindVariantNoDiagnostics(args.arg_type_info, parse_get_class_priv(),
                receiver_type, nullptr, nullptr, &runtime_possible) || runtime_possible;
        }
        if (!matches) {
            func = qore_method_private::get(*declared)->getFunction();
        }
    }
    m->setAllowRuntimeArgNames();
    m->setVirtualNamedDispatch();
    int rc = m->parseFindCallVariant(loc, parse_context, func, nullptr, args, false, nullptr, true);
    returnTypeInfo = parse_context.typeInfo;
    return err ? err : rc;
}

int QoreDotEvalOperatorNode::parseCheckBindMethodAccess(const QoreMethod* meth, const QoreClass& receiver) const {
    if (!meth || m->isPseudo()) {
        return 0;
    }
    return qore_class_private::parseCheckSandboxMethodAccess(loc, meth, parse_get_class_priv(), false,
        qore_class_private::get(receiver));
}

int QoreDotEvalOperatorNode::parseBindMethod(QoreParseContext& parse_context, const QoreClass* qc,
        const QoreMethod* meth, bool readonly_receiver, QoreParseCallArgs* call_args, int err) {
    assert(meth);
    const char* mname = m->getName();
    // a class that sandboxed code declared cannot call the private methods of a class that trusted code declared, on
    // any object (qore#6843)
    if (parseCheckBindMethodAccess(meth, *qc)) {
        return -1;
    }

    // a method that has concrete variants beside abstract variants that the class of the method does not implement
    // (issue #6161)
    bool mixed_abstract = !qore_method_private::get(*meth)->isAbstract()
        && qore_class_private::get(*meth->getClass())->hasUnimplementedAbstractVariants(mname);
    if (!qore_method_private::get(*meth)->isAbstract()) {
        // save method for optimizing calls later
        m->parseSetClassAndMethod(qc, meth);
    }

    // check parameters, if any
    QoreFunction* func = qore_method_private::get(*meth)->getFunction();
    // the arguments of a call of a method of the object are bound by name at run time when the variants that could be
    // selected name their parameters differently (see AbstractMethodCallNode::execNamed())
    if (!m->isPseudo()) {
        m->setAllowRuntimeArgNames();
        // a named call of a normal method is resolved at run time on the class of the object, as a positional call;
        // a static method called through an object is bound to the receiver's declared class, as Class::method() is
        // (qore#5990)
        if (!meth->isStatic()) {
            m->setVirtualNamedDispatch();
        }
    }
    if ((call_args ? m->parseArgsFindVariant(parse_context, func, nullptr, *call_args)
            : m->parseArgs(parse_context, func, nullptr)) && !err) {
        err = -1;
    }
    if (!err && qc && qc->isSystem() && !strcmp(qc->getName(), "ThreadPool") && !strcmp(mname, "submit")) {
        if (const QoreParseListNode* submit_pargs = m->getParseArgs(); submit_pargs && submit_pargs->size() >= 1) {
            qore_program_private::recordCallableThreadStart(parse_context.pgm, submit_pargs->get(0),
                0, loc, "ThreadPool::submit");
        } else if (const QoreListNode* submit_args = m->getArgs(); submit_args && submit_args->size() >= 1) {
            qore_program_private::recordCallableThreadStart(parse_context.pgm, submit_args->retrieveEntry(0),
                0, loc, "ThreadPool::submit");
        }
    }
    // a call of a method with abstract variants that the class of the method does not implement is resolved at run
    // time by name on the class of the object, as a call of an abstract method, unless it was resolved to a concrete
    // variant at parse time: another parent class of the class of the object can implement the abstract variants
    // (issue #6161)
    if (mixed_abstract && !m->getVariant() && m->getMethod() == meth) {
        m->parseClearClassAndMethod();
    }
    // a call resolved at run time by parameter name keeps the method of the receiver's static type, also of an
    // abstract method, which it is resolved on when the object is of that class (otherwise on the method of the
    // class of the object; see AbstractMethodCallNode::execNamed())
    if (m->getRuntimeArgNames() && !m->getMethod() && !mixed_abstract) {
        m->parseSetClassAndMethod(qc, meth);
    }
    if (readonly_receiver
        && check_readonly_receiver_method_call(loc, mname, static_cast<const MethodVariantBase*>(m->getParseCheckVariant()),
            func)
        && !err) {
        err = -1;
    }
    returnTypeInfo = parse_context.typeInfo;

    printd(5, "QoreDotEvalOperatorNode::parseBindMethod() %s::%s() method=%p (%s::%s()) (private=%s, static=%s) " \
        "rv=%s\n", qc->getName(), mname, meth, meth ? meth->getClassName() : "n/a", mname,
        meth && (qore_method_private::getAccess(*meth) > Public) ? "true" : "false",
        meth->isStatic() ? "true" : "false", QoreTypeInfo::getName(returnTypeInfo));
    return err;
}

AbstractQoreNode* QoreDotEvalOperatorNode::makeCallReference() {
    if (m->getArgs()) {
        parse_error(*loc, "argument given to call reference");
        return this;
    }

    if (!strcmp(m->getName(), "copy")) {
        parse_error(*loc, "cannot make a call reference to a copy() method");
        return this;
    }

    assert(is_unique());

    // rewrite as a call reference
    QoreValue exp = left;
    left.clear();
    char *meth = m->takeName();
    const QoreProgramLocation* nloc = loc;
    const bool brace_ref = brace_call;
    this->deref();

    //printd(5, "made parse object method reference: exp=%p meth=%s\n", exp, meth);

    ParseObjectMethodReferenceNode* rv = new ParseObjectMethodReferenceNode(nloc, exp, meth);
    if (brace_ref) {
        rv->setBraceReference();
    }
    return rv;
}

QoreOperatorNode* QoreDotEvalOperatorNode::copyBackground(ExceptionSink* xsink) const {
    QoreValue mv = m;
    ValueHolder holder(copy_value_and_resolve_lvar_refs(mv, xsink), xsink);
    if (*xsink) {
        return nullptr;
    }

    return qore_make_dot_call(getSemanticPolicy(), loc, copy_value_and_resolve_lvar_refs(left, xsink),
        holder.release().get<MethodCallNode>());
}
