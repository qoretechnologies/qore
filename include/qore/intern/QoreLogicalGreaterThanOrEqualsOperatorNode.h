/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreLogicalGreaterThanOrEqualsOperatorNode.h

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

#ifndef _QORE_QORELOGICALGREATERTHANOREQUALSOPERATORNODE_H

#define _QORE_QORELOGICALGREATERTHANOREQUALSOPERATORNODE_H

class QoreLogicalGreaterThanOrEqualsOperatorNode : public QoreBoolBinaryOperatorNode {
OP_COMMON
public:
    DLLLOCAL QoreLogicalGreaterThanOrEqualsOperatorNode(const QoreProgramLocation* loc, QoreValue left,
            QoreValue right) : QoreBoolBinaryOperatorNode(loc, left, right) {
    }

    DLLLOCAL virtual QoreOperatorNode* copyBackground(ExceptionSink *xsink) const override {
        return copyBackgroundExplicit<QoreLogicalGreaterThanOrEqualsOperatorNode>(xsink);
    }

    DLLLOCAL static bool doGreaterThanOrEquals(const QoreValue& l, const QoreValue& r,
            ExceptionSink* xsink);

    //! compares the values of the operands as the operator does, with the specialization for their types that parse
    //! initialization selected; used by a switch case with the operator, whose value is the switch value (qore#6252)
    DLLLOCAL QoreValue evalValues(const QoreValue& l, const QoreValue& r, ExceptionSink* xsink) const;

    //! returns true if parse initialization selected a specialization of the comparison for the types of the operands
    DLLLOCAL bool hasSpecialization() const {
        return pfunc != nullptr;
    }

    //! returns NT_INT or NT_FLOAT if parse initialization specialized the comparison to int or float, NT_NOTHING otherwise
    DLLLOCAL qore_type_t getNumericSpecialization() const {
        if (pfunc == &QoreLogicalGreaterThanOrEqualsOperatorNode::bigIntGreaterThanOrEquals) {
            return NT_INT;
        }
        if (pfunc == &QoreLogicalGreaterThanOrEqualsOperatorNode::floatGreaterThanOrEquals) {
            return NT_FLOAT;
        }
        return NT_NOTHING;
    }

    DLLLOCAL virtual const QoreTypeInfo* getTypeInfo() const override {
        return typeInfo;
    }

protected:
    // type of pointer to optimized versions depending on arguments found at parse-time
    typedef bool(QoreLogicalGreaterThanOrEqualsOperatorNode::*eval_t)(ExceptionSink *xsink) const;
    // pointer to optimized versions depending on arguments found at parse-time
    eval_t pfunc = nullptr;
    const QoreTypeInfo* typeInfo = boolTypeInfo;

    DLLLOCAL virtual QoreValue evalImpl(bool& needs_deref, ExceptionSink *xsink) const override;

    DLLLOCAL virtual int parseInitImpl(QoreValue& val, QoreParseContext& parse_context) override {
        return parseInitIntern(op_str.c_str(), val, parse_context);
    }

    DLLLOCAL int parseInitIntern(const char* name, QoreValue& val, QoreParseContext& parse_context);

    DLLLOCAL bool floatGreaterThanOrEquals(ExceptionSink *xsink) const;
    DLLLOCAL bool bigIntGreaterThanOrEquals(ExceptionSink *xsink) const;
};

#endif
