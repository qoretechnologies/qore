/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFoldlOperatorNode.h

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

#ifndef _QORE_QOREFOLDLOPERATORNODE_H

#define _QORE_QOREFOLDLOPERATORNODE_H

#include "qore/intern/AbstractIteratorHelper.h"
#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"

class QoreFoldlOperatorNode : public QoreBinaryOperatorNode<> {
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

protected:
    const QoreTypeInfo* returnTypeInfo;
    FunctionalOperator* iterator_func;
    bool string_join = false;
    //! true if the type of the iterator expression shows a single value, not a list or an iterator
    bool single_source = false;

    DLLLOCAL static QoreString& foldl_str;

    DLLLOCAL QoreValue doFold(bool fwd, bool& needs_deref, ExceptionSink* xsink) const;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual ~QoreFoldlOperatorNode() {
    }

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return returnTypeInfo;
    }

    DLLLOCAL QoreValue foldIterator(AbstractIteratorHelper& h, ExceptionSink* xsink) const;

    DLLLOCAL FunctionalOperatorInterface* getFunctionalIterator(FunctionalOperator::FunctionalValueType& value_type, bool fwd, ExceptionSink* xsink) const;

public:
    DLLLOCAL QoreFoldlOperatorNode(const QoreProgramLocation* loc, QoreValue l, QoreValue r) : QoreBinaryOperatorNode<>(loc, l, r), returnTypeInfo(nullptr),
            iterator_func(dynamic_cast<FunctionalOperator*>(r.getInternalNode())) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const override;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const override;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const override {
        return foldl_str.getBuffer();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const override {
        // the fold expression is evaluated for each element with the operator's implicit arguments
        QoreFoldlOperatorNode* rv = copyBackgroundIterating<QoreFoldlOperatorNode>(xsink, true);
        if (!rv) {
            return nullptr;
        }
        // use lazy evaluation if the iterator expression supports it
        rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->right.getInternalNode());
        rv->string_join = string_join;
        rv->single_source = single_source;
        return rv;
    }

    //! Returns the fold expression for IR lowering.
    DLLLOCAL const QoreValue& getFoldExpression() const {
        return left;
    }

    //! Returns true if the operator can give no value although the type found by the parser does not accept NOTHING
    /** That type is the type of the fold expression.  A list or an iterator can be empty, and the operator then has no
        value; a single value is given back
    */
    DLLLOCAL virtual bool mayGiveNothing() const override {
        return !single_source;
    }

    //! Returns the iterator expression for IR lowering.
    DLLLOCAL const QoreValue& getIteratorExpr() const {
        return right;
    }
};

class QoreFoldrOperatorNode : public QoreFoldlOperatorNode {
protected:
    DLLLOCAL static QoreString& foldr_str;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const;

public:
    DLLLOCAL QoreFoldrOperatorNode(const QoreProgramLocation* loc, QoreValue l, QoreValue r) : QoreFoldlOperatorNode(loc, l, r) {
    }

    DLLLOCAL virtual QoreString* getAsString(bool& del, int foff, ExceptionSink* xsink) const;
    DLLLOCAL virtual int getAsString(QoreString& str, int foff, ExceptionSink* xsink) const;

    // returns the type name as a c string
    DLLLOCAL virtual const char* getTypeName() const {
        return foldr_str.c_str();
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const {
        // the fold expression is evaluated for each element with the operator's implicit arguments
        QoreFoldrOperatorNode* rv = copyBackgroundIterating<QoreFoldrOperatorNode>(xsink, true);
        if (!rv) {
            return nullptr;
        }
        // use lazy evaluation if the iterator expression supports it
        rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->right.getInternalNode());
        rv->string_join = string_join;
        rv->single_source = single_source;
        return rv;
    }
};

#endif
