/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreMapOperatorNode.h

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

#ifndef _QORE_QOREMAPOPERATORNODE_H

#define _QORE_QOREMAPOPERATORNODE_H

#include "qore/intern/AbstractIteratorHelper.h"
#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"

class QoreMapOperatorNode : public QoreBinaryOperatorNode<>, public FunctionalOperator {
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

    friend class QoreGenericMapOperatorNode;
    friend class QoreFunctionalMapListOperator;
    friend class QoreFunctionalMapSingleValueOperator;
    friend class QoreFunctionalMapIteratorOperator;
    friend class QoreFunctionalMapOperator;

public:
    DLLLOCAL QoreMapOperatorNode(const QoreProgramLocation* loc, QoreValue l, QoreValue r)
            : QoreBinaryOperatorNode<>(loc, l, r), returnTypeInfo(nullptr),
              iterator_func(dynamic_cast<FunctionalOperator*>(r.getInternalNode())) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const override {
        return map_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const override {
        // the expression is evaluated for each element with the operator's implicit arguments
        QoreMapOperatorNode* rv = copyBackgroundIterating<QoreMapOperatorNode>(xsink, true);
        if (!rv) {
            return nullptr;
        }
        rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->right.getInternalNode());
        return rv;
    }

    DLLLOCAL static const QoreTypeInfo* setReturnTypeInfo(const QoreTypeInfo*& returnTypeInfo,
            const QoreTypeInfo* expTypeInfo, const QoreTypeInfo* iteratorTypeInfo);

    DLLLOCAL virtual bool hasEffectAsRoot() const override {
        return true;
    }

    // Public accessor for IR lowering to get the result list type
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

    //! Returns the statically inferred iterator type for parse diagnostics.
    DLLLOCAL const QoreTypeInfo* getIteratorTypeInfo() const {
        return iteratorTypeInfo;
    }

    //! Returns the map expression for IR lowering.
    DLLLOCAL const QoreValue& getMapExpression() const {
        return left;
    }

    //! Returns the iterator expression for IR lowering.
    DLLLOCAL const QoreValue& getIteratorExpr() const {
        return right;
    }

protected:
    const QoreTypeInfo* returnTypeInfo;
    const QoreTypeInfo* expTypeInfo = nullptr;
    const QoreTypeInfo* iteratorTypeInfo = nullptr;
    FunctionalOperator* iterator_func;

    DLLLOCAL static QoreString& map_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    //! Evaluates the operator; the element type of a list result has its type parameters substituted if generic
    template <bool generic>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue evalIntern(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL QoreValue evalFunc(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual ~QoreMapOperatorNode() {
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return returnTypeInfo;
    }

    DLLLOCAL QoreValue mapIterator(AbstractIteratorHelper& h, ExceptionSink* xsink) const;

    //! The iterator counts the elements or leaves it to its source; see FunctionalOperator::countsElements()
    DLLLOCAL virtual bool countsElements() const override {
        return true;
    }

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override;

    //! Returns the functional iterator of the operator; that of a generic operator substitutes its value type
    template <bool generic>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* getFunctionalIteratorIntern(
            FunctionalValueType& value_type, ExceptionSink* xsink) const;
};

//! A map operator whose element type has a type parameter, which is substituted with the type argument of the call when
//! the result is created (issue #5988)
/** A QoreGenericMapOperatorNode is created in place of a QoreMapOperatorNode when it is parsed, so that the other
    operators keep their code path
*/
class QoreGenericMapOperatorNode : public QoreMapOperatorNode {
public:
    //! Takes the operands and the parse state of the parsed operator
    DLLLOCAL QoreGenericMapOperatorNode(QoreMapOperatorNode& old);

    //! Creates an operator for a background expression
    DLLLOCAL QoreGenericMapOperatorNode(const QoreProgramLocation* loc, QoreValue l, QoreValue r)
            : QoreMapOperatorNode(loc, l, r) {
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const {
        // a background expression keeps the class of the operator
        QoreGenericMapOperatorNode* rv = copyBackgroundIterating<QoreGenericMapOperatorNode>(xsink, true);
        if (!rv) {
            return nullptr;
        }
        rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->right.getInternalNode());
        return rv;
    }

protected:
    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const;
};

class QoreFunctionalMapListOperator : public FunctionalOperatorInterface, public ConstListIterator {
public:
    DLLLOCAL QoreFunctionalMapListOperator(const QoreMapOperatorNode* m, QoreListNode* l, ExceptionSink* xs)
            : ConstListIterator(qore_weak_loop_list(l, xs)), map(m), xsink(xs) {
    }

    DLLLOCAL virtual ~QoreFunctionalMapListOperator() {
        const_cast<QoreListNode*>(getList())->deref(xsink);
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        // issue #2651: return the iterator expression type as the functional value type
        return map->expTypeInfo;
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

protected:
    const QoreMapOperatorNode* map;
    ExceptionSink* xsink;
    QoreElementCancelCheck cancel;
};

class QoreFunctionalMapSingleValueOperator : public FunctionalOperatorInterface {
public:
    DLLLOCAL QoreFunctionalMapSingleValueOperator(const QoreMapOperatorNode* m, QoreValue n, ExceptionSink* xs)
            : map(m), v(n), xsink(xs) {
    }

    DLLLOCAL virtual ~QoreFunctionalMapSingleValueOperator() {
        v.discard(xsink);
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }

protected:
    const QoreMapOperatorNode* map;
    QoreValue v{};
    bool done = false;
    ExceptionSink* xsink;
};

class QoreFunctionalMapIteratorOperator : public FunctionalOperatorInterface {
public:
    DLLLOCAL QoreFunctionalMapIteratorOperator(const QoreMapOperatorNode* m, bool t, AbstractIteratorHelper n_h,
            ExceptionSink* xs) : map(m), temp(t), h(n_h), xsink(xs) {
    }

    DLLLOCAL ~QoreFunctionalMapIteratorOperator() {
        if (temp)
            h.obj->deref(xsink);
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }

protected:
    const QoreMapOperatorNode* map;
    bool temp;
    AbstractIteratorHelper h;
    size_t index = 0;
    ExceptionSink* xsink;
    QoreElementCancelCheck cancel;
};

class QoreFunctionalMapOperator : public FunctionalOperatorInterface {
public:
    DLLLOCAL QoreFunctionalMapOperator(const QoreMapOperatorNode* m, FunctionalOperatorInterface* n_f) : map(m), f(n_f),
            counts(FunctionalOperator::mustCount(m->iterator_func)) {
    }

    DLLLOCAL ~QoreFunctionalMapOperator() {
        delete f;
    }

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return map->expTypeInfo;
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

protected:
    const QoreMapOperatorNode* map;
    FunctionalOperatorInterface* f;
    size_t index = 0;
    //! counts the elements if the source does not
    QoreElementCancelCheck cancel;
    const bool counts;
};

#endif
