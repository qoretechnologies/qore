/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreDotEvalOperatorNode.h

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

#ifndef _QORE_QOREDOTEVALOPERATORNODE_H

#define _QORE_QOREDOTEVALOPERATORNODE_H

#include "qore/intern/qore_string_private.h"
#include "qore/intern/QoreCallTargetCheckCache.h"

class SelfFunctionCallNode;

//! Check if a hash member is a call reference or closure
static inline const AbstractQoreNode* check_call_ref(const AbstractQoreNode* op, const char* name) {
    const QoreHashNode* h = reinterpret_cast<const QoreHashNode*>(op);
    const QoreValue ref = h->getKeyValue(name);
    return (ref.getType() == NT_FUNCREF || ref.getType() == NT_RUNTIME_CLOSURE) ? ref.getInternalNode() : nullptr;
}

//! Finds the member of a hash that is a call reference or closure, for a call of the member with the name of a method
/** Used by both AST (evalWithBase) and JIT (qore_rt_dot_eval_method_direct) to dispatch hash-member call references.

    The member belongs to the hash, which the caller holds. If weak references designate the hash, code (also the code
    that is called) can remove the member from it in place, so it is found with the lock of these changes held and has
    a reference of its own while this object exists (qore#9670).
*/
class QoreHashCallRefHelper {
public:
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreHashCallRefHelper(const AbstractQoreNode* op, const char* name,
            ExceptionSink* xsink) : xsink(xsink) {
        if (qore_weak_ever_pinned.load(std::memory_order_seq_cst)) [[unlikely]] {
            findDesignated(op, name);
        } else {
            ref = check_call_ref(op, name);
        }
    }

    DLLLOCAL QORE_INTERN_ALWAYS_INLINE ~QoreHashCallRefHelper() {
        if (owned) [[unlikely]] {
            owned->deref(xsink);
        }
    }

    QoreHashCallRefHelper(const QoreHashCallRefHelper&) = delete;
    QoreHashCallRefHelper& operator=(const QoreHashCallRefHelper&) = delete;

    //! returns the member, or nullptr if the hash has no such member or it is not code
    DLLLOCAL const AbstractQoreNode* operator*() const {
        return ref;
    }

private:
    const AbstractQoreNode* ref = nullptr;
    //! \a ref if this object holds a reference to it
    /** A pointer of its own, not a flag, so that the compiler sees that what is released is not a null pointer
    */
    AbstractQoreNode* owned = nullptr;
    ExceptionSink* xsink;

    //! finds the member while weak references designate containers, which can include this hash
    DLLLOCAL QORE_INTERN_NOINLINE __attribute__((cold)) void findDesignated(const AbstractQoreNode* op,
            const char* name);
};

//! Raises the error of a method call on an object before the arguments are evaluated, as the AST interpreter does
/** The object has been deleted, or the method is looked up by name (the object's class is neither the parse-time
    class @a qc nor the class of @a method) and is private or missing (issues #5784, #5824).

    The method is looked up from the current class context if it has private access to the object's class, else from
    none, as MethodCallNode::exec() looks it up for a call on another object; an unqualified call through self is
    checked by qore_check_self_method_call().

    @param cache the cache of the call site, if any: a lookup by name that found a method for the object's class from
    the current class context is not made again

    @return -1 if the error was raised, 0 if the call can be made
*/
DLLLOCAL int qore_check_object_method_call(QoreObject* obj, const char* name, const QoreClass* qc,
        const QoreMethod* method, const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink,
        const QoreCallTargetCheckCache* cache = nullptr);

//! Raises the error of an unqualified call through self (an unqualified or abstract self call) on @a obj before the
//! arguments are evaluated, as qore_check_object_method_call() does for a call on another object
/** The method is looked up from the call's class context as it is (or the current one if the call has none), as
    SelfFunctionCallNode::evalImpl() looks it up: self is an object of that class or of a subclass, also of one that
    inherits it through a private:internal parent class, to which the class context has no private access (qore#8359).
    The parse-time class, method and variant, the name and the cache are those of @a self_call.  The check of a call
    on an object that has been deleted (which raises its error) or that the parse-time class decides does not call
    runtime_get_class(); a lookup by name calls it once, for the current class context that keys the cache, and reads
    the call's class context (a field of @a self_call, which costs next to nothing) only when the cache does not
    answer it.

    @return -1 if the error was raised, 0 if the call can be made
*/
DLLLOCAL int qore_check_self_method_call(QoreObject* obj, const SelfFunctionCallNode* self_call,
        ExceptionSink* xsink);

//! Raises the exception that a method call raises for its receiver @a base before it evaluates its arguments, if any
/** As QoreDotEvalOperatorNode::evalWithBase() dispatches the call: an object that has been deleted (also through a
    weak reference), or a value whose pseudo-class has no method @a name; for a hash whose member @a name is a method
    call reference, the error of the reference (an object that has been deleted, issue #6225, or the lookup of its
    method, qore#8371).  The call is given by its method name and by what parse initialization resolved (@a qc,
    @a method, @a variant, @a pseudo), so that the AOT runtime can make the check from the call's target as well
    (issue #5784).

    @param cache the cache of the call site, if any (see qore_check_object_method_call())

    @return -1 if an exception was raised, 0 if not
*/
DLLLOCAL int qore_check_method_call_receiver(QoreValue base, const char* name, const QoreClass* qc,
        const QoreMethod* method, const AbstractQoreFunctionVariant* variant, bool pseudo, ExceptionSink* xsink,
        const QoreCallTargetCheckCache* cache = nullptr);

class QoreDotEvalOperatorNode : public QoreOperatorNode {
protected:
    static QoreString& name;

    QoreValue left{};
    MethodCallNode *m;

    const QoreTypeInfo *returnTypeInfo;

    //! the call is written as x{"name"}(...) with the name of a built-in hash method (qore#9710); see
    //! parseInitBraceCall()
    bool brace_call = false;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;
    DLLLOCAL QoreValue evalLexical(bool& needs_deref, ExceptionSink* xsink) const;
    template <bool Lexical>
    DLLLOCAL QoreValue evalCommon(bool& needs_deref, ExceptionSink* xsink) const;
    template <bool Lexical>
    DLLLOCAL QoreValue evalWithBaseCommon(QoreValue base, ExceptionSink* xsink) const;
    //! the part of evalWithBaseCommon() for a receiver that is not an object (a pseudo-method, or a method found by
    //! name in the pseudo-class of the value's type \a bt); out of line, so that the call of a method of an object in
    //! evalWithBaseCommon() stays inlined there
    template <bool Lexical>
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalPseudoWithBase(LexicalSemanticPolicy policy, QoreValue base,
            qore_type_t bt, ExceptionSink* xsink) const;
    //! the part of evalWithBaseCommon() for a hash when the call is not bound to a pseudo-method of hashes: calls the
    //! built-in method of the name, or, if there is none, the code that the hash holds under the name (qore#9710)
    template <bool Lexical>
    DLLLOCAL QORE_INTERN_NOINLINE QoreValue evalHashByName(LexicalSemanticPolicy policy, QoreValue base,
            ExceptionSink* xsink) const;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context);

    //! initializes the call; see parseInitImpl(), which folds a pure call in the initializer of a constant
    DLLLOCAL int parseInitIntern(QoreValue& val, QoreParseContext& parse_context);

    //! replaces a call x{"name"}(...) of a receiver that can be a hash, where \a name is a built-in hash method
    /** A hash calls the code that it holds under the name, not the method (qore#9710); any other value is called as
        with x.name(...).  The node is replaced with a call of a call reference: of the element of the hash, if the
        receiver has a declared hash type, otherwise of what qore_make_brace_call_target() gives for the value

        @param val the value of the node, which is replaced
        @param receiver_type the type of the receiver, which is initialized already
        @param err the result of the initialization of the receiver
    */
    DLLLOCAL int parseInitBraceCall(QoreValue& val, QoreParseContext& parse_context,
            const QoreTypeInfo* receiver_type, int err);

    //! Folds the call to its value in the initializer of a redeclaration of another module's constant
    /** Only while the redeclaration is initialized for its comparison (qore_parse_redeclaration_fold_active()), whose
        parse tree is dropped afterwards.  The receiver and the arguments must be values, and the variant that the call
        is resolved to a builtin variant flagged as having no side effects and raising no exception (QCF_CONSTANT, or
        QCF_RET_VALUE_ONLY with QCF_NO_DOMAIN_THROW), as the operators fold their operands that are values: the value
        of the redeclaration is then known when it is parsed, and can be compared (qore#9159)

        @param val the value of the node, replaced with the value of the call if it is folded
        @param parse_context the parse context, whose type is set to the type of the value if it is folded
    */
    DLLLOCAL void parseFoldPureCall(QoreValue& val, QoreParseContext& parse_context);

    //! the sandbox private-access check of the method \a meth that the call binds on an object of the class
    //! \a receiver (qore#6843)
    /** The one check of every path that binds a call through an object, also once the abstract methods are resolved
        (qore#7644): the code's own class context is checked, also when it cannot use the private declarations of
        \a receiver, and the method that the call calls

        @return -1 if the call was refused (a parse exception was raised), 0 otherwise
    */
    DLLLOCAL int parseCheckBindMethodAccess(const QoreMethod* meth, const QoreClass& receiver) const;

    //! binds the call to the method \a meth of the class \a qc; \a call_args are the arguments of a call whose
    //! arguments were initialized before (a call bound once the abstract methods are resolved), or nullptr
    DLLLOCAL int parseBindMethod(QoreParseContext& parse_context, const QoreClass* qc, const QoreMethod* meth,
            bool readonly_receiver, QoreParseCallArgs* call_args, int err);

    //! Checks a call whose lexical method belongs to a subclass of the declared receiver.
    //! The actual object selects the method and binds any named arguments.
    DLLLOCAL int parseReceiverDispatch(QoreParseContext& parse_context, const QoreClass& receiver,
            const QoreMethod& lexical, const QoreTypeInfo* receiver_type, bool readonly_receiver, int err);

    //! binds a named call of the method \a meth of the class \a nqc through a receiver that can have no value (*X);
    //! \a call_args as for parseBindMethod()
    DLLLOCAL int parseBindOrNothingNamedCall(QoreParseContext& parse_context, const QoreClass* nqc,
            const QoreMethod* meth, bool readonly_receiver, QoreParseCallArgs* call_args, int err);

    //! returns the method that a call deferred by parseInitImpl() calls once the abstract methods of \a qc are
    //! resolved: the method of the name that the class has then, or \a meth, found when the call was parsed
    //! (qore#7411)
    DLLLOCAL const QoreMethod* parseFindPendingBindMethod(const QoreClass& qc, const QoreMethod* meth) const;

    //! binds the method of a call deferred by parseInitImpl() once the abstract methods are resolved (qore#7411)
    DLLLOCAL int parseDeferredMethodBind(QoreParseContext& parse_context, const QoreClass* qc,
            const QoreMethod* meth, bool readonly_receiver, QoreParseCallArgs& call_args);

    DLLLOCAL virtual const QoreTypeInfo *getTypeInfo() const {
        return returnTypeInfo;
    }

    //! The method that is called, and so its return type, depends on the receiver
    DLLLOCAL virtual bool parseTypeDependsOnOperands(const QoreTypeInfo* ti) const {
        return (valueHasNarrowedType(left) && !parseReceiverGivesDeclaredResult(ti))
            || !m->parseTypeIsDeclaredReturnType(ti);
    }

    //! Returns true if the call of a receiver whose type is narrowed gives a value of type \a ti for any receiver
    /** This is the case for a builtin method of \<list\> or \<hash\> that returns an int or a bool, called on a local
        variable declared as a list or a hash: whatever is assigned to it, such a variable has a list or a hash (or a
        weak reference to one), for which the same method is called, or no value, for which a method of that name
        returns the same type, if there is one (otherwise the call raises an exception).  Only the receiver's type is
        then not known: the elements can have any type.

        @param ti the type that parse initialization gave the call
    */
    DLLLOCAL bool parseReceiverGivesDeclaredResult(const QoreTypeInfo* ti) const;

public:
    DLLLOCAL QoreDotEvalOperatorNode(const QoreProgramLocation* loc, QoreValue n_left, MethodCallNode* n_m)
            : QoreOperatorNode(loc), left(n_left), m(n_m), returnTypeInfo(nullptr) {
        //printd(5, "QoreDotEvalOperatorNode::QoreDotEvalOperatorNode() this: %p left: %p m: %p\n", this, &left, m);
        setDotEvalOperator();
    }

    DLLLOCAL ~QoreDotEvalOperatorNode() {
        // only a node deleted without being released holds values here; see derefImpl()
        left.discard(nullptr);
        if (m) {
            m->deref(nullptr);
        }
    }

    //! Releases the expression and the method call with the caller's exception sink
    /** See QoreSingleExpressionOperatorNode::derefImpl().
    */
    DLLLOCAL virtual bool derefImpl(ExceptionSink* xsink) {
        left.discard(xsink);
        left = QoreValue();
        if (m) {
            m->deref(xsink);
            m = nullptr;
        }
        return QoreOperatorNode::derefImpl(xsink);
    }

    DLLLOCAL QoreValue getExpression() const {
        return left;
    }

    //! marks the call as written as x{"name"}(...) with the name of a built-in hash method (qore#9710)
    DLLLOCAL void setBraceCall() {
        brace_call = true;
    }

    //! Returns the method call node
    DLLLOCAL MethodCallNode* getMethodCall() const {
        return m;
    }

    //! evaluates the call of a method of an object resolved at run time by parameter name with evaluated values
    /** used by compiled code (IR, JIT, AOT), which evaluates the receiver and the arguments itself

        @param args the receiver followed by the arguments of the call in source order; the list is taken over
    */
    DLLLOCAL QoreValue evalRuntimeNamedWithArgs(QoreListNode* args, ExceptionSink* xsink) const;

    DLLLOCAL void replaceExpression(QoreValue n_left) {
        left.discard(nullptr);
        left = n_left;
    }

    DLLLOCAL AbstractQoreNode* makeCallReference();

    // if del is true, then the returned QoreString * should be removed, if false, then it must not be
    DLLLOCAL virtual QoreString *getAsString(bool &del, int foff, ExceptionSink *xsink) const {
        del = false;
        return &name;
    }

    DLLLOCAL virtual int getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
        qore_string_private::get(str)->concatAsciiName(name);
        return 0;
    }

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return name.getBuffer();
    }

    DLLLOCAL virtual bool hasEffect() const {
        return true;
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const {
        return true;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const;

    //! Evaluate the method call dispatch on a pre-evaluated base value.
    /** Used by JIT/IR to avoid double-evaluating the base expression.
        The caller is responsible for managing the lifetime of @a base.
    */
    DLLLOCAL QoreValue evalWithBase(QoreValue base, ExceptionSink* xsink) const;

    //! Raises the exception that evalWithBase() raises for @a base before it evaluates the arguments, if any
    /** The compiled execution modes evaluate the arguments of a call before they dispatch it; they check the
        receiver first when the arguments can have side effects, so that a call on an object that has been deleted
        or on a value without the method evaluates no argument, as in the AST interpreter (issue #5784).

        @return -1 if an exception was raised, 0 if not
    */
    DLLLOCAL int checkReceiver(QoreValue base, ExceptionSink* xsink) const;
};

//! Parse-time choice of invocation entry; ordinary dot calls keep their existing virtual dispatch.
class LexicalDotEvalOperatorNode : public QoreDotEvalOperatorNode {
public:
    using QoreDotEvalOperatorNode::QoreDotEvalOperatorNode;
protected:
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalLexical(needs_deref, xsink);
    }
};

template <typename... Args>
QoreDotEvalOperatorNode* qore_make_dot_call(LexicalSemanticPolicy policy, Args&&... args) {
    QoreDotEvalOperatorNode* node = policy.isDefault() ? new QoreDotEvalOperatorNode(std::forward<Args>(args)...)
        : new LexicalDotEvalOperatorNode(std::forward<Args>(args)...);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

//! Returns the node as a QoreDotEvalOperatorNode if it is one, otherwise nullptr
/** The same result as dynamic_cast<const QoreDotEvalOperatorNode*>(), from a flag that the QoreDotEvalOperatorNode
    constructor sets, so that it covers its subclass LexicalDotEvalOperatorNode: a dynamic_cast searches the class
    hierarchy with string comparisons of the type names, which is too slow for the per-call paths of compiled code.
    Every node with NT_OPERATOR is a QoreOperatorNode.
*/
DLLLOCAL inline const QoreDotEvalOperatorNode* qore_get_dot_eval_operator_node(const AbstractQoreNode* n) {
    const QoreDotEvalOperatorNode* rv = (n && n->getType() == NT_OPERATOR
            && static_cast<const QoreOperatorNode*>(n)->isDotEvalOperator())
        ? static_cast<const QoreDotEvalOperatorNode*>(n)
        : nullptr;
    assert(rv == dynamic_cast<const QoreDotEvalOperatorNode*>(n));
    return rv;
}

//! Returns true if the expression is a method call whose receiver has a type that depends on a narrowed type
/** The parser found the method by that type (see ParseNode::hasNarrowedType()), but the receiver can be a value of
    another type or an object of another class when the call is made, for which another method is called: neither the
    type arguments that the receiver's type gives nor the return type of the method are facts about the call
*/
static inline bool qore_call_receiver_has_narrowed_type(const QoreValue& expr) {
    const auto* dot = expr.hasNode() ? dynamic_cast<const QoreDotEvalOperatorNode*>(expr.getInternalNode()) : nullptr;
    return dot && ParseNode::valueHasNarrowedType(dot->getExpression());
}

//! Returns true if the expression is a call that can run another variant than the parser found
/** see FunctionCallBase::variantMayChange()
*/
static inline bool qore_call_variant_may_change(const QoreValue& expr) {
    const AbstractQoreNode* node = expr.hasNode() ? expr.getInternalNode() : nullptr;
    if (const auto* dot = dynamic_cast<const QoreDotEvalOperatorNode*>(node)) {
        node = dot->getMethodCall();
    }
    const auto* call = dynamic_cast<const FunctionCallBase*>(node);
    return call && call->variantMayChange();
}

//! Returns true if a call of a method of an object can run another variant than the one that its instruction holds
/** The instruction in a compiled program has no expression, and so nothing that says what the types of the arguments
    were found by: such a call can run another variant if the method has one, own or inherited.

    @param expr the expression of the call; empty in a compiled program
    @param method the method of the instruction, if it has one
    @param pseudo true if the method is a pseudo-method, whose variant is taken as it is
*/
DLLLOCAL bool qore_object_call_variant_may_change(const QoreValue& expr, const QoreMethod* method, bool pseudo);

#endif
