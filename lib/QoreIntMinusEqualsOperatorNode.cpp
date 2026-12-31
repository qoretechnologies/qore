/*
    QoreIntMinusEqualsOperatorNode.cpp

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
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreIRInterpreter.h"

// documented in QoreIRInterpreter.h
QoreValue qore_int_minus_equals_lvalue(LValueHelper& v, const QoreValue& right, ExceptionSink* xsink) {
    // issue #3157: if the lvalue is a timeout, then convert any date/time value as if it were a timeout too
    // Note: timeout type stores its value as an int (milliseconds), so this specialized int -= is used
    if (right.getType() == NT_DATE && QoreTypeInfo::equal(v.getTypeInfo(), timeoutTypeInfo)) {
        int64 ms = right.get<const DateTimeNode>()->getRelativeMilliseconds();
        // do minus-equals with milliseconds
        return v.minusEqualsBigInt(ms, "<-= operator>");
    }

    // any other lvalue is assigned the result of the binary operator, as x = x - d assigns it, so that the result
    // does not depend on whether the operator is specialized; see qore_int_lvalue_minus_date()
    if (right.getType() == NT_DATE) {
        return qore_int_lvalue_minus_date(v, right, xsink);
    }

    return v.minusEqualsBigInt(right.getAsBigInt(), "<-= operator>");
}

QoreValue QoreIntMinusEqualsOperatorNode::evalImpl(bool &needs_deref, ExceptionSink *xsink) const {
    // the operand is a statement of its own where the other execution modes evaluate it so
    // a borrowed operand is pinned while the path of the lvalue is evaluated (qore#8997)
    QoreMutationOperandHolder rh(left, right, false, xsink, true);
    if (*xsink)
        return QoreValue();

    LValueHelper v(left, xsink);
    if (*xsink)
        return QoreValue();

    return qore_int_minus_equals_lvalue(v, *rh, xsink);
}
