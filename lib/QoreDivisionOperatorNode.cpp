/*
    QoreDivisionOperatorNode.cpp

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
#include "qore/intern/QoreArithmeticParseType.h"
#include "qore/intern/QoreStatementTemps.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreDivisionOperatorNode_op_str_storage("/ operator expression");
QoreString& QoreDivisionOperatorNode::op_str = QoreDivisionOperatorNode_op_str_storage.value;

static void set_binary_analysis_div(QoreParseContext& parse_context,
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

QoreValue QoreDivisionOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
   if (pfunc)
      return (this->*pfunc)(xsink);

   QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
   if (*xsink)
      return QoreValue();
   QoreOperandEvalHolder rh(right, xsink);
   if (*xsink)
      return QoreValue();

   return doDivision(*lh, *rh, xsink);
}

int QoreDivisionOperatorNode::parseInitIntern(const char* name, QoreValue& val, QoreParseContext& parse_context) {
    // turn off "reference ok" and "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);

    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* lti = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* rti = parse_context.typeInfo;

    // see if both arguments are constants, then eval immediately and substitute this node with the result
    if (!err && right.isValue()) {
        if (left.isValue()) {
            ParseNodeReplaceHolder del(this, val);
            ParseExceptionSink xsink;
            val = doDivision(left, right, *xsink);
            if (!**xsink) {
                parse_context.typeInfo = val.getFullTypeInfo();
                set_binary_analysis_div(parse_context, left_analysis, right_analysis);
            }
            return **xsink ? -1 : 0;
        }
        // check for division by zero here
        if (qore_constant_divisor_is_zero(right)) {
            parse_error(*loc, "division by zero found in parse expression");
            return -1;
        }
    }

    const QoreTypeInfo* bufferResultTypeInfo = qore_buffer_binary_op_type(lti, rti,
        QoreBufferBinaryOperation::Divide);
    if (bufferResultTypeInfo) {
        typeInfo = bufferResultTypeInfo;
        parse_context.typeInfo = typeInfo;
        set_binary_analysis_div(parse_context, left_analysis, right_analysis);
        return err;
    }

    // check for optimizations based on type; but only if types are known on both sides, although the highest
    // priority (number) can be assigned if either side is known to have it can be assigned if either side is a float
    //
    // NOTE: the result type must be determined in a local variable and assigned unconditionally below; the parse
    // context's type is still set to the right-hand side's type here, so any path that does not assign it would
    // report the divisor's type as the type of the division expression (issue #5462)
    // the result type is that of every combination of the values that the operand types allow, as doDivision() gives
    // it (qore#5663): a float or a number on one side gave a float or a number whatever values the other side could
    // have (ex: float for *int / int, which is an int); the float and int shortcuts are taken only when every
    // combination gives that type, when they compute what doDivision() computes
    // an inferred type (ParseNode::hasInferredType()) is no fact about the values: the values decide
    const QoreTypeInfo* returnTypeInfo = nullptr;
    {
        const QoreTypeInfo* arith_ti;
        bool single;
        if (qore_arith_parse_result_type(QoreArithParseOp::Divide, lti, rti, arith_ti, single)
                == QoreArithParseResult::Scalar) {
            returnTypeInfo = arith_ti;
            if (valueHasInferredType(left) || valueHasInferredType(right)) {
                // no shortcut
            } else if (arith_ti == floatTypeInfo) {
                pfunc = &QoreDivisionOperatorNode::floatDivision;
            } else if (arith_ti == bigIntTypeInfo) {
                pfunc = &QoreDivisionOperatorNode::bigIntDivision;
            }
        }
    }
    // if the type could not be determined above, then the result type is unknown; it depends on the runtime types
    // of the operands
    typeInfo = returnTypeInfo;
    parse_context.typeInfo = typeInfo;

    set_binary_analysis_div(parse_context, left_analysis, right_analysis);
    return err;
}

QoreValue QoreDivisionOperatorNode::floatDivision(ExceptionSink* xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return QoreValue();
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return QoreValue();

    double r = rh->getAsFloat();

    if (!r) {
        xsink->raiseException("DIVISION-BY-ZERO", "division by zero found in floating-point expression");
        return QoreValue();
    }

    return lh->getAsFloat() / r;
}

QoreValue QoreDivisionOperatorNode::bigIntDivision(ExceptionSink* xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return QoreValue();
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return QoreValue();

    int64 r = rh->getAsBigInt();

    if (!r) {
        xsink->raiseException("DIVISION-BY-ZERO", "division by zero found in integer expression");
        return QoreValue();
    }

    return qore_int_div(lh->getAsBigInt(), r);
}

QoreValue QoreDivisionOperatorNode::doDivision(QoreValue lh, QoreValue rh, ExceptionSink* xsink) {
    qore_type_t lt = lh.getType();
    qore_type_t rt = rh.getType();

    if (lt == NT_BUFFER || rt == NT_BUFFER) {
        return qore_buffer_binary_op(lh, rh, QoreBufferBinaryOperation::Divide, xsink);
    }

    if (lt == NT_NUMBER) {
        switch (rt) {
            case NT_NUMBER:
                return lh.get<const QoreNumberNode>()->doDivideBy(*rh.get<const QoreNumberNode>(), xsink);
            case NT_FLOAT:
                return lh.get<const QoreNumberNode>()->doDivideBy(rh.getAsFloat(), xsink);
            case NT_INT:
                return lh.get<const QoreNumberNode>()->doDivideBy(rh.getAsBigInt(), xsink);
            default: {
                SimpleRefHolder<QoreNumberNode> rn(new QoreNumberNode(rh));
                return lh.get<const QoreNumberNode>()->doDivideBy(**rn, xsink);
            }
        }
    }

    if (rt == NT_NUMBER) {
        assert(lt != NT_NUMBER);
        SimpleRefHolder<QoreNumberNode> ln(new QoreNumberNode(lh));
        return ln->doDivideBy(*rh.get<const QoreNumberNode>(), xsink);
    }

    if ((lt == NT_INT || lt == NT_CHAR) && (rt == NT_INT || rt == NT_CHAR)) {
        int64 r = rh.getAsBigInt();
        if (!r) {
            xsink->raiseException("DIVISION-BY-ZERO", "division by zero found in integer expression");
            return QoreValue();
        }
        return qore_int_div(lh.getAsBigInt(), r);
    }

    double r = rh.getAsFloat();
    if (!r) {
        xsink->raiseException("DIVISION-BY-ZERO", "division by zero found in floating-point expression");
        return QoreValue();
    }
    return lh.getAsFloat() / r;
}
