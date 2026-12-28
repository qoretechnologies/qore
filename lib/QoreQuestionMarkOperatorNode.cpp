/*
    QoreQuestionMarkOperatorNode.cpp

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
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/StatementBlock.h"

namespace {
class StrictBooleanQuestionMarkOperatorNode : public QoreQuestionMarkOperatorNode {
public:
    using QoreQuestionMarkOperatorNode::QoreQuestionMarkOperatorNode;

    bool strictBoolean() const override {
        return true;
    }

private:
    QoreValue evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(rc, needs_deref, xsink);
    }
};
}

QoreQuestionMarkOperatorNode* QoreQuestionMarkOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue e0, QoreValue e1, QoreValue e2) {
    QoreQuestionMarkOperatorNode* rv = policy.strictBoolean() ? new StrictBooleanQuestionMarkOperatorNode(loc, e0, e1, e2)
        : new QoreQuestionMarkOperatorNode(loc, e0, e1, e2);
    ParseNode::bindSemanticPolicy(QoreValue(rv), policy);
    return rv;
}

QoreValue QoreQuestionMarkOperatorNode::evalImpl(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(rc, needs_deref, xsink);
}


// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreQuestionMarkOperatorNode_question_mark_str_storage(
    "question mark (?:) operator expression");
QoreString& QoreQuestionMarkOperatorNode::question_mark_str
    = QoreQuestionMarkOperatorNode_question_mark_str_storage.value;

static void set_ternary_analysis(QoreParseContext& parse_context,
        const QoreParseAnalysis& left,
        const QoreParseAnalysis& right) {
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (left.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
            && right.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
}

int QoreQuestionMarkOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    QoreParseAnalysis cond_analysis;
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        // the value of the condition is used, whether or not the value of the operator expression is (qore#6143)
        QoreParseContextFlagHelper fh(parse_context);
        fh.unsetFlags(PF_RETURN_VALUE_IGNORED | PF_BACKGROUND);
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(e[0], parse_context);
        cond_analysis = parse_context.analysis;
    }
    if (!err) {
        qore_warn_hash_member_truth_test(parse_context.pgm, e[0]);
    }

    if (!QoreTypeInfo::canConvertToScalar(parse_context.typeInfo)
        && parse_check_parse_option(PO_STRICT_BOOLEAN_EVAL)) {
        parse_context.typeInfo->doNonBooleanWarning(loc, "the initial expression with the '?:' operator is ");
    }

    // Track narrowed types across the two branches.  The condition
    // may narrow auto-typed locals (e.g. `x.foo` narrowing `x` to
    // hash via QoreHashObjectDereferenceOperatorNode); that
    // narrowing is legitimate in the true branch but must NOT leak
    // into the false branch, where the condition was falsy and the
    // narrowing predicate did not hold.  Mirrors
    // IfStatement::parseInitImpl's use of NarrowedTypeHelper.
    NarrowedTypeHelper nth;
    AssignedStateHelper ash;
    nth.saveState();
    ash.saveState();

    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(e[1], parse_context) && !err) {
            err = -1;
        }
        left_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* leftTypeInfo = parse_context.typeInfo;
    // Snapshot true-branch facts and reset for the false branch
    nth.recordBranchAndRestore();
    ash.recordBranchAndRestore();

    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(e[2], parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* rightTypeInfo = parse_context.typeInfo;
    // Snapshot false-branch facts and merge with the true branch
    nth.recordBranchAndRestore();
    ash.recordBranchAndRestore();
    nth.mergeAndApply();
    ash.mergeAndApply();

    // see if all arguments are constant values, then eval immediately and substitute this node with the result
    if (!err && e[0].isValue() && e[1].isValue() && e[2].isValue()) {
        SimpleRefHolder<QoreQuestionMarkOperatorNode> del(this);
        ParseExceptionSink xsink;
        ValueEvalOptimizedRefHolder v(this, *xsink);
        assert(!**xsink);
        QoreValue result = v.takeReferencedValue();
        // only use parse-time folding if we got a valid result
        // (constants may not be fully resolved at parse time, resulting in NOTHING)
        if (!result.isNothing()) {
            val = result;
            typeInfo = val.getTypeInfo();
            parse_context.typeInfo = typeInfo;
            set_ternary_analysis(parse_context, left_analysis, right_analysis);
            return 0;
        }
        // constants not resolved - skip parse-time folding, let runtime handle it
        del.release();
    }

    // FIXME: find common type if l != r type
    // two different types are compared as the types of their run-time values: date<absolute> and date<relative>
    // return the same values as date, so a date of either subtype is a date (issue #5722)
    const QoreTypeInfo* common_left = leftTypeInfo;
    const QoreTypeInfo* common_right = rightTypeInfo;
    if (common_left != common_right) {
        common_left = QoreTypeInfo::getRuntimeValueType(common_left);
        common_right = QoreTypeInfo::getRuntimeValueType(common_right);
    }
    may_give_nothing = qore_operator_may_give_nothing(e[1]) || qore_operator_may_give_nothing(e[2]);
    parse_context.typeInfo = QoreTypeInfo::isOutputIdentical(common_left, common_right) ? common_left : nullptr;
    set_ternary_analysis(parse_context, left_analysis, right_analysis);
    return err;
}

QoreValue QoreQuestionMarkOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    return evalImpl(rc, needs_deref, xsink);
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreQuestionMarkOperatorNode::evalCommon(RuntimeConfig& rc, bool& needs_deref, ExceptionSink* xsink) const {
    ValueEvalRefHolder b(rc, e[0], xsink);
    if (*xsink)
        return QoreValue();
    // a temporary condition lives until the end of the statement, as in the other execution modes (qore#5712)
    if (b.isTemp() && b->needsRef()) {
        QoreStatementTempScope::holdReceiver(e[0], b, xsink);
    }

    QoreValue exp = LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*b) ? e[1] : e[2];

    ValueEvalRefHolder rv(rc, exp, xsink);
    if (*xsink)
        return QoreValue();

    return rv.takeValue(needs_deref);
}
