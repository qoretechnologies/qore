/*
    QorePreIncrementOperatorNode.cpp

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

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QorePreIncrementOperatorNode_op_str_storage(
    "++ (pre-increment) operator expression");
QoreString& QorePreIncrementOperatorNode::op_str = QorePreIncrementOperatorNode_op_str_storage.value;

int QorePreIncrementOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    int err = parseInitIntern("++ (pre-increment)", parse_context);

    // version for an int lvalue; an inferred type (ParseNode::hasInferredType()) is no fact about the lvalue's value,
    // which decides at runtime
    if ((parse_context.typeInfo == bigIntTypeInfo || parse_context.typeInfo == softBigIntTypeInfo)
            && !valueHasInferredType(exp)) {
        val = makeSpecialization<QoreIntPreIncrementOperatorNode>();
        if (val.hasNode()) {
            auto* parse_node = dynamic_cast<ParseNode*>(val.getInternalNode());
            if (parse_node) {
                parse_node->setParseAnalysis(parse_context.analysis);
            }
        }
    }
    return err;
}

QoreValue QorePreIncrementOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    // get ptr to current value (lvalue is locked for the scope of the LValueHelper object)
    LValueHelper n(exp, xsink);
    if (!n) {
        return QoreValue();
    }

    if (n.getType() == NT_NUMBER) {
        n.preIncrementNumber("<++ (pre) operator>");
        // the lvalue's type can refuse the result (ex: a float or number enum, qore#6197)
        if (*xsink) {
            return QoreValue();
        }
        return !ref_rv ? QoreValue() : n.getReferencedValue();
    }

    if (n.getType() == NT_FLOAT) {
        double f = n.preIncrementFloat("<++ (pre) operator>");
        // the lvalue's type can refuse the result (ex: a float or number enum, qore#6197)
        if (*xsink) {
            return QoreValue();
        }
        return f;
    }

    return n.preIncrementBigInt("<++ (pre) operator>");
}
