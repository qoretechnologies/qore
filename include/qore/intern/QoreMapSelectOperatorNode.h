/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMapSelectOperatorNode.h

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

#ifndef _QORE_QOREMAPSELECTOPERATORNODE_H

#define _QORE_QOREMAPSELECTOPERATORNODE_H

#include "qore/intern/AbstractIteratorHelper.h"
#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"

class QoreMapSelectOperatorNode : public QoreNOperatorNodeBase<3>, public FunctionalOperator {
public:
    //! true if the operand of the given index is evaluated for each element as a statement of its own: it can create
    //! a temporary besides its value whose release can be observed (qore#6288, qore_expr_may_create_observable_temp())
    DLLLOCAL bool elementScope(unsigned i) const {
        return element_scopes.get() & (1u << i);
    }

    //! returns the element scope flags: a bit for each operand, by index (see elementScope()), and
    //! QoreElementScopeFlags::ValueUsed if the value of the operator is used
    DLLLOCAL uint8_t elementScopes() const {
        return element_scopes.get();
    }

private:
    //! a bit for each operand, by index (see elementScope())
    QoreElementScopeFlags element_scopes;

    //! decides the element scope flags of the operator given (q_element_scope_decider_t)
    DLLLOCAL static void decideElementScopes(AbstractQoreNode* op);

    //! an expression whose value is not used is a statement of its own for each element
    DLLLOCAL virtual void ignoreReturnValueImpl() override {
        element_scopes.set((element_scopes.get() | 1) & ~QoreElementScopeFlags::ValueUsed);
    }

    template <bool> friend class QoreFunctionalMapSelectListOperator;
    template <bool> friend class QoreFunctionalMapSelectSingleValueOperator;
    template <bool> friend class QoreFunctionalMapSelectIteratorOperator;
    template <bool> friend class QoreFunctionalMapSelectOperator;
    template <bool> friend class QoreGenericMapSelectOperatorNode;

public:
    DLLLOCAL static QoreMapSelectOperatorNode* create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
            QoreValue e0, QoreValue e1, QoreValue e2);
    DLLLOCAL QoreMapSelectOperatorNode(const QoreProgramLocation* loc, QoreValue e0, QoreValue e1, QoreValue e2)
            : QoreNOperatorNodeBase<3>(loc, e0, e1, e2),
            returnTypeInfo(nullptr), iterator_func(dynamic_cast<FunctionalOperator*>(e1.getInternalNode())) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const override {
        return map_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        // the map and select expressions are evaluated for each element with the operator's implicit arguments
        ValueHolder n_e0(copy_value_and_resolve_lvar_refs_bound_implicit(e[0], xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_e1(copy_value_and_resolve_lvar_refs(e[1], xsink), xsink);
        if (*xsink)
            return nullptr;
        ValueHolder n_e2(copy_value_and_resolve_lvar_refs_bound_implicit(e[2], xsink), xsink);
        if (*xsink)
            return nullptr;
        QoreMapSelectOperatorNode* rv = createBackgroundCopy(n_e0.release(), n_e1.release(), n_e2.release());
        rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->e[1].getInternalNode());
        return rv;
    }

    DLLLOCAL virtual bool hasEffectAsRoot() const override {
        return true;
    }

    // Public accessor for IR lowering to get the return type
    DLLLOCAL const QoreTypeInfo* getMapReturnType() const {
        return returnTypeInfo;
    }

    //! Returns the type that the result list is created with
    /** It is the type that the parser gave the map expression, or auto if that type is inferred (see
        hasInferredType()).  It is no fact about the values of the expression if it depends on a narrowed type (see
        hasNarrowedType())
    */
    DLLLOCAL const QoreTypeInfo* parseGetMapExpType() const {
        return expTypeInfo;
    }

    //! Returns the iterator expression (e[1]) for nested map chain detection
    DLLLOCAL const QoreValue& getIteratorExpr() const {
        return e[1];
    }

    //! Returns the map expression for IR lowering.
    DLLLOCAL const QoreValue& getMapExpression() const {
        return e[0];
    }

    //! Returns the select expression for IR lowering.
    DLLLOCAL const QoreValue& getSelectExpression() const {
        return e[2];
    }

    //! The iterator counts the elements or leaves it to its source; see FunctionalOperator::countsElements()
    DLLLOCAL virtual bool countsElements() const override {
        return true;
    }

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override;

protected:
    //! Returns the functional iterator; that of an operator whose element type has a type parameter (\a Generic)
    //! substitutes its value type (issue #5988)
    template <bool StrictBoolean, bool Generic = false>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* getFunctionalIteratorCommon(
        FunctionalValueType& value_type, ExceptionSink* xsink) const;

    const QoreTypeInfo* returnTypeInfo;
    const QoreTypeInfo* expTypeInfo = nullptr;
    FunctionalOperator* iterator_func;

    DLLLOCAL static QoreString& map_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    //! Evaluates the operator; the element type of a list result has its type parameters substituted if generic
    template <bool generic>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue evalIntern(bool& needs_deref, ExceptionSink* xsink) const;

    //! Returns a new operator of the class of this operator with the given operands for a background expression
    DLLLOCAL virtual QoreMapSelectOperatorNode* createBackgroundCopy(QoreValue e0, QoreValue e1, QoreValue e2) const {
        return create(getSemanticPolicy(), loc, e0, e1, e2);
    }

    DLLLOCAL virtual ~QoreMapSelectOperatorNode() {
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return returnTypeInfo;
    }

    DLLLOCAL QoreValue mapSelectIterator(AbstractIteratorHelper& h, ExceptionSink* xsink) const;
};

//! A map select operator whose element type has a type parameter
/** Its result has the type argument of the call in place of the type parameter, and so has the value type of its
    functional iterator; an operator is replaced by this class when it is parsed, so the other operators keep their
    code path (issue #5988).  \a StrictBoolean is the lexical semantic policy of the operator, as for the other
    operators.
*/
template <bool StrictBoolean>
class QoreGenericMapSelectOperatorNode : public QoreMapSelectOperatorNode {
public:
    //! Takes over the operands and the parse state of the given operator
    DLLLOCAL QoreGenericMapSelectOperatorNode(QoreMapSelectOperatorNode& old);

    //! Creates an operator for a background expression
    DLLLOCAL QoreGenericMapSelectOperatorNode(const QoreProgramLocation* loc, QoreValue e0, QoreValue e1,
            QoreValue e2);

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const;

protected:
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual QoreMapSelectOperatorNode* createBackgroundCopy(QoreValue e0, QoreValue e1, QoreValue e2) const;
};

template <bool StrictBoolean>
class QoreFunctionalMapSelectListOperator : public FunctionalOperatorInterface, public ConstListIterator {
protected:
    const QoreMapSelectOperatorNode* map;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalMapSelectListOperator(const QoreMapSelectOperatorNode* m, QoreListNode* l,
            ExceptionSink* xs) : ConstListIterator(qore_weak_loop_list(l, xs)), map(m), xsink(xs) {
    }

    DLLLOCAL virtual ~QoreFunctionalMapSelectListOperator() {
        const_cast<QoreListNode*>(getList())->deref(xsink);
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueType() const {
        return map->expTypeInfo;
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }
    QoreElementCancelCheck cancel;
};

template <bool StrictBoolean>
class QoreFunctionalMapSelectSingleValueOperator : public FunctionalOperatorInterface {
protected:
    const QoreMapSelectOperatorNode* map;
    QoreValue v{};
    bool done;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalMapSelectSingleValueOperator(const QoreMapSelectOperatorNode* m, QoreValue n, ExceptionSink* xs) : map(m), v(n), done(false), xsink(xs) {
    }

    DLLLOCAL virtual ~QoreFunctionalMapSelectSingleValueOperator() {
        v.discard(xsink);
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }
};

template <bool StrictBoolean>
class QoreFunctionalMapSelectIteratorOperator : public FunctionalOperatorInterface {
protected:
    const QoreMapSelectOperatorNode* map;
    bool temp;
    AbstractIteratorHelper h;
    size_t index = 0;
    ExceptionSink* xsink;

public:
    DLLLOCAL QoreFunctionalMapSelectIteratorOperator(const QoreMapSelectOperatorNode* m, bool t, AbstractIteratorHelper n_h, ExceptionSink* xs) : map(m), temp(t), h(n_h), xsink(xs) {
    }

    DLLLOCAL ~QoreFunctionalMapSelectIteratorOperator() {
        if (temp)
            h.obj->deref(xsink);
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }
    QoreElementCancelCheck cancel;
};

template <bool StrictBoolean>
class QoreFunctionalMapSelectOperator : public FunctionalOperatorInterface {
protected:
    const QoreMapSelectOperatorNode* map;
    FunctionalOperatorInterface* f;
    size_t index;

public:
    DLLLOCAL QoreFunctionalMapSelectOperator(const QoreMapSelectOperatorNode* m, FunctionalOperatorInterface* n_f)
            : map(m), f(n_f), index(0), counts(FunctionalOperator::mustCount(m->iterator_func)) {
    }

    DLLLOCAL ~QoreFunctionalMapSelectOperator() {
        delete f;
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }

private:
    //! counts the elements if the source does not
    QoreElementCancelCheck cancel;
    const bool counts;
};

#endif
