/*
    QoreDivideEqualsOperatorNode.cpp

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
#include "qore/intern/QoreStatementTemps.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreDivideEqualsOperatorNode_op_str_storage("/= operator expression");
QoreString& QoreDivideEqualsOperatorNode::op_str = QoreDivideEqualsOperatorNode_op_str_storage.value;

int QoreDivideEqualsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    return parseInitIntern("/=", parse_context);
}

QoreValue QoreDivideEqualsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    // the operand is a statement of its own where the other execution modes evaluate it so
    QoreMutationOperandHolder res(left, right, false, xsink);
    if (*xsink)
        return QoreValue();
    // a borrowed value can be freed while resolving lvalue path keys or mutating the lvalue (qore#8997)
    res.pinBorrowed();

    // get ptr to current value (lvalue is locked for the scope of the LValueHelper object)
    LValueHelper v(left, xsink);
    if (!v)
        return QoreValue();

    // the result is the value the lvalue holds afterwards, as for an assignment (x /= y gives what x = x / y gives):
    // the lvalue's type can convert the value computed (a softint lvalue stores 2.8 as 2)
    // is either side a number?
    if (res->getType() == NT_NUMBER || v.getType() == NT_NUMBER) {
        // check for divide by zero
        if (qore_number_divisor_is_zero(*res)) {
            xsink->raiseException("DIVISION-BY-ZERO", "division by zero in arbitrary-precision numeric expression");
            return QoreValue();
        }
        v.divideEqualsNumber(*res, "</= operator>");
    }
    // is either side a float?
    else if (res->getType() == NT_FLOAT || v.getType() == NT_FLOAT) {
        double val = res->getAsFloat();
        if (val == 0.0) {
            xsink->raiseException("DIVISION-BY-ZERO", "division by zero in floating-point expression");
            return QoreValue();
        }
        v.divideEqualsFloat(val, "</= operator>");
    } else { // do integer divide equals
        int64 val = res->getAsBigInt();
        if (!val) {
            xsink->raiseException("DIVISION-BY-ZERO", "division by zero in integer expression");
            return QoreValue();
        }
        v.divideEqualsBigInt(val, "</= operator>");
    }

    return ref_rv && !*xsink ? v.getReferencedValue() : QoreValue();
}
