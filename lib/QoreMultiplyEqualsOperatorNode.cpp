/*
    QoreMultiplyEqualsOperatorNode.cpp

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Techologies, s.r.o.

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
#include "qore/intern/qore_date_private.h"

int qore_date_multiply_equals(LValueHelper& v, const QoreValue& rhs, ExceptionSink* xsink) {
    ValueHolder product(qore_date_private::multiply(v.getValue(), rhs, xsink), xsink);
    if (*xsink) {
        return -1;
    }
    // assigned as for x = x * y: the lvalue's type accepts, converts or refuses the date
    return v.assign(product.release(), "<*= operator>");
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreMultiplyEqualsOperatorNode_op_str_storage("*= operator expression");
QoreString& QoreMultiplyEqualsOperatorNode::op_str = QoreMultiplyEqualsOperatorNode_op_str_storage.value;

int QoreMultiplyEqualsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
   return parseInitIntern("*=", parse_context);
}

QoreValue QoreMultiplyEqualsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink *xsink) const {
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

    // the result is the value the lvalue holds afterwards, as for an assignment (x *= y gives what x = x * y gives):
    // the lvalue's type can convert the value computed (a softint lvalue stores 17.5 as 17)
    // is either side a date? the product is a relative date, as with the * operator (qore#6109)
    if (v.getType() == NT_DATE || res->getType() == NT_DATE) {
        if (qore_date_multiply_equals(v, *res, xsink)) {
            return QoreValue();
        }
    } else if (v.getType() == NT_NUMBER || res->getType() == NT_NUMBER) {
        // is either side a number?
        v.multiplyEqualsNumber(*res, "<*= operator>");
    } else if (v.getType() == NT_FLOAT || res->getType() == NT_FLOAT) {
        // is either side a float?
        v.multiplyEqualsFloat(res->getAsFloat(), "<*= operator>");
    } else {
        // get operand
        int64 y = res->getAsBigInt();

        // do integer multiply equals
        if (!v.getAsBigInt() || !y) {
            // no need to multiply something by zero
            v.assign(0ll);
        } else {
            v.multiplyEqualsBigInt(y, "<*= operator>");
        }
    }

    return ref_rv && !*xsink ? v.getReferencedValue() : QoreValue();
}
