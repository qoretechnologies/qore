/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreStreamingOperatorNode.h

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_QORESTREAMINGOPERATORNODE_H
#define _QORE_QORESTREAMINGOPERATORNODE_H

#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"

template <bool StrictBoolean>
class QoreFunctionalStreamingOperator;

class QoreStreamingOperatorNode : public QoreBinaryOperatorNode<>, public FunctionalOperator {
public:
    //! true if the operand of the given index is evaluated for each element as a statement of its own: it can create
    //! a temporary besides its value whose release can be observed (qore#6288, qore_expr_may_create_observable_temp())
    DLLLOCAL bool elementScope(unsigned i) const {
        return element_scopes.get() & (1u << i);
    }

    //! returns the element scope flags: a bit for each operand, by index (see elementScope())
    DLLLOCAL uint8_t elementScopes() const {
        return element_scopes.get();
    }

private:
    //! a bit for each operand, by index (see elementScope())
    QoreElementScopeFlags element_scopes;

    //! decides the element scope flags of the operator given (q_element_scope_decider_t)
    DLLLOCAL static void decideElementScopes(AbstractQoreNode* op);

    template <bool> friend class QoreFunctionalStreamingOperator;

public:
    enum Kind {
        First,
        Any,
        All,
        Count,
        Take,
        Drop,
        TakeWhile,
        TakeUntil,
    };

    DLLLOCAL static QoreStreamingOperatorNode* create(LexicalSemanticPolicy policy,
        const QoreProgramLocation* loc, Kind kind, QoreValue predicate, QoreValue source);

    DLLLOCAL QoreStreamingOperatorNode(const QoreProgramLocation* loc, Kind kind, QoreValue predicate,
            QoreValue source) : QoreBinaryOperatorNode<>(loc, predicate, source), kind(kind),
            iterator_func(dynamic_cast<FunctionalOperator*>(source.getInternalNode())) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override;

    DLLLOCAL virtual const char* getTypeName() const override {
        return getOperatorName();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        // the predicate is evaluated for each element with the operator's implicit arguments
        ValueHolder n_left(copy_value_and_resolve_lvar_refs_bound_implicit(left, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        ValueHolder n_right(copy_value_and_resolve_lvar_refs(right, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        QoreStreamingOperatorNode* rv = create(getSemanticPolicy(), loc, kind, n_left.release(), n_right.release());
        rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->right.getInternalNode());
        return rv;
    }

    DLLLOCAL Kind getKind() const {
        return kind;
    }

    DLLLOCAL const QoreValue& getPredicate() const {
        return left;
    }

    DLLLOCAL const QoreValue& getSource() const {
        return right;
    }

    DLLLOCAL bool hasPredicate() const {
        return static_cast<bool>(left);
    }

    //! A lazy operator counts; the elements of the result of a terminal one are counted by the operator that takes them
    DLLLOCAL virtual bool countsElements() const override {
        return !isTerminal();
    }

    DLLLOCAL virtual FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override;

    //! The value of first, any, all or count is the result of the operator; see FunctionalOperator::singleIsResult()
    DLLLOCAL virtual bool singleIsResult() const override {
        return isTerminal();
    }

protected:
    template <bool StrictBoolean>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE QoreValue evalCommon(bool& needs_deref, ExceptionSink* xsink) const;
    template <bool StrictBoolean>
    DLLLOCAL QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* getFunctionalIteratorCommon(
        FunctionalValueType& value_type, ExceptionSink* xsink) const;

    Kind kind;
    const QoreTypeInfo* elementTypeInfo = nullptr;
    const QoreTypeInfo* returnTypeInfo = nullptr;
    FunctionalOperator* iterator_func = nullptr;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;
    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return returnTypeInfo;
    }

public:
    //! Returns the iterator of the elements of the single value that \a f gives, or nullptr if there is none
    /** @param f the iterator of the value, which is deleted
        @param value_type set to the type of the result
        @param element_type the declared type of the elements or nullptr
        @param who the name of the operator for exceptions
        @param xsink for exceptions
    */
    DLLLOCAL static FunctionalOperatorInterface* getResultElements(std::unique_ptr<FunctionalOperatorInterface> f,
            FunctionalValueType& value_type, const QoreTypeInfo* element_type, const char* who, ExceptionSink* xsink);

protected:
    //! Returns the iterator of the elements of the source, or nullptr for NOTHING or an exception
    DLLLOCAL FunctionalOperatorInterface* getSourceElements(FunctionalValueType& value_type,
            ExceptionSink* xsink) const;

    //! Evaluate the source and count in order for a non-terminal operator
    DLLLOCAL FunctionalOperatorInterface* getStreamingSource(FunctionalValueType& value_type, int64& limit,
            ExceptionSink* xsink) const;

    DLLLOCAL const char* getOperatorName() const;
    DLLLOCAL bool isTerminal() const;
    DLLLOCAL bool isPredicateOperator() const;
};

template <bool StrictBoolean>
class QoreFunctionalStreamingOperator : public FunctionalOperatorInterface {
public:
    DLLLOCAL QoreFunctionalStreamingOperator(const QoreStreamingOperatorNode* n_op, FunctionalOperatorInterface* n_f,
            int64 n_limit = 0) : op(n_op), f(n_f), limit(n_limit),
            counts(FunctionalOperator::mustCount(n_op->iterator_func)) {
    }

    DLLLOCAL ~QoreFunctionalStreamingOperator() {
        delete f;
    }

    DLLLOCAL virtual bool getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink);

    DLLLOCAL virtual const QoreTypeInfo* getValueTypeImpl() const {
        return f->getValueType();
    }

private:
    const QoreStreamingOperatorNode* op;
    FunctionalOperatorInterface* f;
    int64 limit = 0;
    int64 emitted = 0;
    int64 skipped = 0;
    size_t index = 0;
    bool initialized = false;
    bool done = false;
    //! counts the elements if the source does not, after the prefix that a drop operator skips
    QoreElementCancelCheck cancel;
    const bool counts;

    DLLLOCAL bool skipDropPrefix(ExceptionSink* xsink);
    DLLLOCAL bool predicateMatches(ValueOptionalRefHolder& iv, ExceptionSink* xsink);
};

#endif
