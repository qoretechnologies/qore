/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePostIncrementEqualsOperatorNode.h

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

#ifndef _QORE_QOREPOSTINCREMENTOPERATORNODE_H
#define _QORE_QOREPOSTINCREMENTOPERATORNODE_H

#include "qore/intern/QoreParseAnalysis.h"

class QorePostIncrementOperatorNode : public QoreSingleExpressionOperatorNode<LValueOperatorNode> {
OP_COMMON
protected:
    const QoreTypeInfo* ti = nullptr;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override;

    DLLLOCAL int parseInitIntern(const char* name, QoreParseContext& parse_context) {
        // turn off "reference ok" and "return value ignored" flags
        QoreParseContextFlagHelper fh(parse_context);
        fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

        assert(!parse_context.typeInfo);
        QoreParseAnalysis operand_analysis;
        int err = 0;
        {
            QoreParseContextFlagHelper fh0(parse_context);
            fh0.setFlags(PF_FOR_ASSIGNMENT);
            QoreParseContextAnalysisHelper ah(parse_context);
            err = parse_init_value(exp, parse_context);
            operand_analysis = parse_context.analysis;
        }
        ti = parse_context.typeInfo;

        if (!err && checkLValue(exp, parse_context.pflag)) {
            err = -1;
        }

        // make sure left side can take an integer or floating-point value
        if (check_lvalue_int_float_number(loc, ti, name) && !err) {
            err = -1;
        }

        // returns the left side
        parse_context.typeInfo = ti;
        parse_context.analysis.clear();
        if (ti) {
            parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
            parse_context.analysis.known_type = ti;
            if (QoreTypeInfo::parseReturns(ti, NT_NOTHING) == QTI_NOT_EQUAL) {
                parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
            }
        }
        if (operand_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
            parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
        }
        return err;
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return ti;
    }

public:
    DLLLOCAL QorePostIncrementOperatorNode(const QoreProgramLocation* loc, QoreValue exp)
            : QoreSingleExpressionOperatorNode<LValueOperatorNode>(loc, exp), ti(0) {
    }

    DLLLOCAL virtual bool hasEffect() const override {
        return true;
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<QorePostIncrementOperatorNode>(xsink);
    }

public:
    //! takes a value out of the lvalue or counts: see LValueOperatorNode::storesValue()
    DLLLOCAL virtual bool storesValue() const override {
        return false;
    }
};

#endif
