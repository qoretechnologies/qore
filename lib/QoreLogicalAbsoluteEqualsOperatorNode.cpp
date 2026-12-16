/*
    QoreLogicalAbsoluteEqualsOperatorNode.cpp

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
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"

// never destroyed: code run at exit can use them (qore#8458)
static QoreNeverDestroyed<QoreString> QoreLogicalAbsoluteEqualsOperatorNode_logical_absolute_equals_str_storage(
    "logical absolute equals (===) operator expression");
QoreString& QoreLogicalAbsoluteEqualsOperatorNode::logical_absolute_equals_str
    = QoreLogicalAbsoluteEqualsOperatorNode_logical_absolute_equals_str_storage.value;
static QoreNeverDestroyed<QoreString> QoreLogicalAbsoluteNotEqualsOperatorNode_logical_absolute_not_equals_str_storage(
    "logical absolute not equals (!==) operator expression");
QoreString& QoreLogicalAbsoluteNotEqualsOperatorNode::logical_absolute_not_equals_str
    = QoreLogicalAbsoluteNotEqualsOperatorNode_logical_absolute_not_equals_str_storage.value;

static void set_binary_analysis_abs_eq(QoreParseContext& parse_context,
        const QoreParseAnalysis& left,
        const QoreParseAnalysis& right) {
    parse_context.analysis.clear();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    parse_context.analysis.known_type = parse_context.typeInfo;
    if (left.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
            && right.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
}

static void warn_absolute_null_nothing_comparison(const QoreProgramLocation* loc, QoreProgram* pgm,
        const QoreValue& left, const QoreValue& right, const char* operation) {
    bool left_null = left.getType() == NT_NULL;
    bool right_null = right.getType() == NT_NULL;
    if (!((left_null && right.isNothing()) || (right_null && left.isNothing()))) {
        return;
    }

    QoreDiagnosticMetadata metadata("NULL-NOTHING-COMPARISON",
        "NULL is a present SQL null value while NOTHING is the absence of a value; they are always distinct");
    metadata.addFact("leftValue", left_null ? "NULL" : "NOTHING");
    metadata.addFact("rightValue", right_null ? "NULL" : "NOTHING");
    metadata.addFact("operation", operation);
    metadata.addSuggestion("test for NULL and NOTHING separately according to the data contract");
    QoreStringNode* desc = new QoreStringNodeMaker("comparison '%s' mixes NULL with NOTHING; NULL is a present "
        "SQL null value and NOTHING is the absence of a value, so they are always distinct", operation);
    qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP", desc, metadata);
}

QoreValue QoreLogicalAbsoluteEqualsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    QoreLeftOperandEvalHolder l(left, xsink, this->snapshotLeft());
    if (*xsink)
        return QoreValue();

    QoreOperandEvalHolder r(right, xsink);
    if (*xsink)
        return QoreValue();

    return hardEqual(*l, *r, xsink);
}

int QoreLogicalAbsoluteEqualsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    parse_context.typeInfo = nullptr;
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }
    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }

    if (!err) {
        warn_absolute_null_nothing_comparison(loc, parse_context.pgm, left, right,
            invertResult() ? "!==" : "===");
    }

    // FIXME: check type compatibility and issue a warning if the types can never be or are always equal

    parse_context.typeInfo = boolTypeInfo;

    // see if both arguments are constants, then eval immediately and substitute this node with the result
    if (!err && left.isValue() && right.isValue()) {
        SimpleRefHolder<QoreLogicalAbsoluteEqualsOperatorNode> del(this);
        val = hardEqual(left, right, nullptr);
        set_binary_analysis_abs_eq(parse_context, left_analysis, right_analysis);
        return 0;
    }

    set_binary_analysis_abs_eq(parse_context, left_analysis, right_analysis);
    return err;
}

bool QoreLogicalAbsoluteEqualsOperatorNode::hardEqual(const QoreValue& left, const QoreValue& right,
        ExceptionSink *xsink) {
    qore_type_t lt = left.getType();
    qore_type_t rt = right.getType();

    if (lt != rt) {
        return false;
    }

    // constant folding at parse time has no sink: an exception there means that the values are not equal
    return xsink ? left.isEqualHard(right, xsink) : left.isEqualHard(right);
}
