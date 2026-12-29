/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreRegexSubstOperatorNode.h

    Qore Programming Language

    Copyright (C) 2003 - 2024 Qore Technologies, s.r.o.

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

#ifndef _QORE_QOREREGEXSUBSTOPERATORNODE_H

#define _QORE_QOREREGEXSUBSTOPERATORNODE_H

class QoreRegexSubstOperatorNode : public QoreSingleExpressionOperatorNode<LValueOperatorNode> {
OP_COMMON
protected:
    const QoreTypeInfo* typeInfo;
    SimpleRefHolder<QoreRegexSubst> regex;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

public:
    DLLLOCAL QoreRegexSubstOperatorNode(const QoreProgramLocation* loc, QoreValue exp, QoreRegexSubst* r)
            : QoreSingleExpressionOperatorNode<LValueOperatorNode>(loc, exp), typeInfo(nullptr), regex(r) {
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

    DLLLOCAL virtual bool hasEffect() const override {
        return true;
    }

    //! Returns the regex substitution object (for AOT serialization)
    DLLLOCAL QoreRegexSubst* getRegexSubst() const {
        return const_cast<QoreRegexSubst*>(*regex);
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        // the operand is an lvalue, whose access path is kept (issue #5723)
        ValueHolder n_exp(copy_lvalue_and_resolve_lvar_refs(exp, xsink), xsink);
        if (*xsink)
            return nullptr;
        return new QoreRegexSubstOperatorNode(loc, n_exp.release(), regex->refSelf());
    }
};

#endif
