/*
    QoreLogicalGreaterThanOrEqualsOperatorNode.cpp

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
#include <qore/intern/QorePluginRegistry.h>
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreLogicalGreaterThanOrEqualsOperatorNode_op_str_storage(
    ">= operator expression");
QoreString& QoreLogicalGreaterThanOrEqualsOperatorNode::op_str
    = QoreLogicalGreaterThanOrEqualsOperatorNode_op_str_storage.value;

static void set_binary_analysis_ge(QoreParseContext& parse_context,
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

static int try_plugin_binary_parse_ge(QoreParseContext& parse_context, const QoreTypeInfo* lti,
        const QoreTypeInfo* rti, const QoreParseAnalysis& left_analysis,
        const QoreParseAnalysis& right_analysis, const QoreTypeInfo*& typeInfo) {
    QorePluginResolvedOperationInfo plugin_op;
    ExceptionSink* parse_xsink = parse_context.pgm ? qore_program_ops(parse_context.pgm).getParseExceptionSink() : nullptr;
    int plugin_rc = qore_plugin_resolve_program_operation_info(parse_context.pgm, lti, rti, "ge",
        QorePluginHelperAbi::BinaryValue, plugin_op, parse_xsink);
    if (plugin_rc) {
        return plugin_rc;
    }

    typeInfo = plugin_op.signature.return_type;
    parse_context.typeInfo = typeInfo;
    set_binary_analysis_ge(parse_context, left_analysis, right_analysis);
    return 0;
}

//! compares the values of the operands as the operator does when it has no specialization for their types: a buffer
//! elementwise, then with a plugin operation, then as scalars
static QORE_INTERN_ALWAYS_INLINE QoreValue ge_eval_values(const QoreValue& lh, const QoreValue& rh,
        ExceptionSink* xsink) {
    if (qore_buffer_binary_op_applies(lh, rh)) {
        return qore_buffer_binary_op(lh, rh, QoreBufferBinaryOperation::GreaterThanOrEqual, xsink);
    }

    if (qore_plugin_value_may_have_operation(lh) || qore_plugin_value_may_have_operation(rh)) {
        bool plugin_matched = false;
        QoreValue plugin_result = qore_plugin_try_dispatch_binary(getProgram(), "ge",
            QorePluginHelperAbi::BinaryValue, lh, rh, plugin_matched, xsink);
        if (*xsink || plugin_matched) {
            return plugin_result;
        }
    }

    return QoreLogicalGreaterThanOrEqualsOperatorNode::doGreaterThanOrEquals(lh, rh, xsink);
}

QoreValue QoreLogicalGreaterThanOrEqualsOperatorNode::evalValues(const QoreValue& lh, const QoreValue& rh,
        ExceptionSink* xsink) const {
    // the specializations of parse initialization for the types of the operands (evalImpl())
    if (pfunc == &QoreLogicalGreaterThanOrEqualsOperatorNode::floatGreaterThanOrEquals) {
        return lh.getAsFloat() >= rh.getAsFloat();
    }
    if (pfunc == &QoreLogicalGreaterThanOrEqualsOperatorNode::bigIntGreaterThanOrEquals) {
        return lh.getAsBigInt() >= rh.getAsBigInt();
    }
    assert(!pfunc);
    // a buffer and a plugin value are nodes: two inline values are compared as scalars
    if (!lh.isPointer() && !rh.isPointer()) {
        return doGreaterThanOrEquals(lh, rh, xsink);
    }
    return ge_eval_values(lh, rh, xsink);
}

QoreValue QoreLogicalGreaterThanOrEqualsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink *xsink) const {
   if (pfunc)
      return (this->*pfunc)(xsink);

   QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
   if (*xsink)
      return QoreValue();
   QoreOperandEvalHolder rh(right, xsink);
   if (*xsink)
      return QoreValue();
   return ge_eval_values(*lh, *rh, xsink);
}

int QoreLogicalGreaterThanOrEqualsOperatorNode::parseInitIntern(const char* name, QoreValue& val,
        QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    parse_context.typeInfo = nullptr;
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

    parse_context.typeInfo = boolTypeInfo;
    typeInfo = boolTypeInfo;

    const QoreTypeInfo* bufferResultTypeInfo = qore_buffer_binary_op_type(lti, rti,
        QoreBufferBinaryOperation::GreaterThanOrEqual);
    if (bufferResultTypeInfo) {
        parse_context.typeInfo = bufferResultTypeInfo;
        typeInfo = bufferResultTypeInfo;
        set_binary_analysis_ge(parse_context, left_analysis, right_analysis);
        return err;
    }

    int plugin_rc = try_plugin_binary_parse_ge(parse_context, lti, rti, left_analysis, right_analysis, typeInfo);
    if (plugin_rc < 0 && !err) {
        err = -1;
    } else if (!plugin_rc) {
        return err;
    }

    // a plugin operation that applies to some values of the operands (an or-nothing or a union type with the
    // plugin's type) is dispatched at runtime, so the operator is not specialized for the other types, and its
    // result can be the plugin's (qore#5911)
    if (qore_plugin_binary_operation_may_apply(parse_context.pgm, lti, rti, "ge")) {
        typeInfo = autoTypeInfo;
        parse_context.typeInfo = autoTypeInfo;
        set_binary_analysis_ge(parse_context, left_analysis, right_analysis);
        return err;
    }

    // see if both arguments are constants, then eval immediately and substitute this node with the result
    if (!err && left.isValue() && right.isValue()) {
        ParseNodeReplaceHolder del(this, val);
        ParseExceptionSink xsink;
        val = doGreaterThanOrEquals(left, right, *xsink);
        set_binary_analysis_ge(parse_context, left_analysis, right_analysis);
        return **xsink ? -1 : 0;
    }

    // check for optimizations based on type; but only if types are known on both sides, although the highest priority
    // (float) can be assigned if either side is a float
    // a float is not compared as a float with an operand that can be a number (ex: *number, union<int, number>), which
    // is compared as a number (qore#5875)
    // an inferred type (ParseNode::hasInferredType()) is no fact about the value, so the values decide
    if (!valueHasInferredType(left) && !valueHasInferredType(right)
            && !QoreTypeInfo::parseReturns(lti, NT_BUFFER) && !QoreTypeInfo::parseReturns(rti, NT_BUFFER)
            && !QoreTypeInfo::parseReturns(lti, NT_NUMBER) && !QoreTypeInfo::parseReturns(rti, NT_NUMBER)) {
        if (QoreTypeInfo::isType(lti, NT_FLOAT) || QoreTypeInfo::isType(rti, NT_FLOAT))
            pfunc = &QoreLogicalGreaterThanOrEqualsOperatorNode::floatGreaterThanOrEquals;
        else if (QoreTypeInfo::hasType(lti) && QoreTypeInfo::hasType(rti)) {
            if (QoreTypeInfo::isType(lti, NT_INT)) {
                if (QoreTypeInfo::isType(rti, NT_INT))
                    pfunc = &QoreLogicalGreaterThanOrEqualsOperatorNode::bigIntGreaterThanOrEquals;
            }
            // FIXME: check for invalid operation here
        }
    }

    set_binary_analysis_ge(parse_context, left_analysis, right_analysis);
    return err;
}

bool QoreLogicalGreaterThanOrEqualsOperatorNode::floatGreaterThanOrEquals(ExceptionSink *xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return false;
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return false;

    return lh->getAsFloat() >= rh->getAsFloat();
}

bool QoreLogicalGreaterThanOrEqualsOperatorNode::bigIntGreaterThanOrEquals(ExceptionSink *xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return false;
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return false;

    return lh->getAsBigInt() >= rh->getAsBigInt();
}

bool QoreLogicalGreaterThanOrEqualsOperatorNode::doGreaterThanOrEquals(const QoreValue& lh,
        const QoreValue& rh, ExceptionSink* xsink) {
    // Unwrap TAG_ENUM to base values for soft comparison
    QoreValue l = lh.isEnum() ? lh.getEnumMember()->getValue() : lh;
    QoreValue r = rh.isEnum() ? rh.getEnumMember()->getValue() : rh;

    qore_type_t lt = l.getType();
    qore_type_t rt = r.getType();

    if (lt == NT_NUMBER) {
        switch (rt) {
            case NT_NUMBER:
                return l.get<const QoreNumberNode>()->greaterThanOrEqual(*r.get<const QoreNumberNode>());
            case NT_FLOAT:
                return l.get<const QoreNumberNode>()->greaterThanOrEqual(r.getAsFloat());
            case NT_BOOLEAN:
            case NT_CHAR:
            case NT_INT:
                return l.get<const QoreNumberNode>()->greaterThanOrEqual(r.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> rn(new QoreNumberNode(r), xsink);
                return l.get<const QoreNumberNode>()->greaterThanOrEqual(**rn);
            }
        }
    }

    if (rt == NT_NUMBER) {
        assert(lt != NT_NUMBER);
        switch (lt) {
            case NT_FLOAT:
                return r.get<const QoreNumberNode>()->lessThanOrEqual(l.getAsFloat());
            case NT_BOOLEAN:
            case NT_CHAR:
            case NT_INT:
                return r.get<const QoreNumberNode>()->lessThanOrEqual(l.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> ln(new QoreNumberNode(l), xsink);
                return r.get<const QoreNumberNode>()->lessThanOrEqual(**ln);
            }
        }
    }

    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        return l.getAsFloat() >= r.getAsFloat();
    }

    if (lt == NT_INT || rt == NT_INT) {
        return l.getAsBigInt() >= r.getAsBigInt();
    }

    if (lt == NT_STRING || rt == NT_STRING) {
        QoreStringValueHelper ls(l);
        QoreStringValueHelper rs(r, ls->getEncoding(), xsink);
        if (*xsink) {
            return false;
        }
        return ls->compare(*rs) >= 0;
    }

    // a char is compared with any other value but a string as its code point, as an int is, and as the == and <=>
    // operators compare it (a char with a string is compared as a one-character string, above)
    if (lt == NT_CHAR || rt == NT_CHAR) {
        return l.getAsBigInt() >= r.getAsBigInt();
    }

    if (lt == NT_DATE || rt == NT_DATE) {
        // a number converted to a relative date out of range raises INVALID-DATE (qore#6103)
        DateTimeValueHelper ld(l, xsink);
        DateTimeValueHelper rd(r, xsink);
        return DateTime::compareDates(*ld, *rd) >= 0;
    }

    return l.getAsFloat() >= r.getAsFloat();
}
