/*
    QoreMinusOperatorNode.cpp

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

#include "qore/Qore.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreArithmeticParseType.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreHashNodeIntern.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreMinusOperatorNode_minus_str_storage("- operator expression");
QoreString& QoreMinusOperatorNode::minus_str = QoreMinusOperatorNode_minus_str_storage.value;

static void set_binary_analysis_minus(QoreParseContext& parse_context,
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

static bool qore_minus_parse_fold_exception_is_deferred(ParseExceptionSink& xsink) {
    ExceptionSink* es = *xsink;
    if (!es->isException()) {
        return false;
    }

    QoreValue ex_err = es->getExceptionErr();
    if (ex_err.getType() != NT_STRING) {
        return false;
    }

    // note: the data helper reads an inline short string without allocating
    QoreStringDataHelper ex_err_str(ex_err);
    return ex_err_str == "EXTERNAL-STUB-CONSTANT"
        || ex_err_str == "AOT-PENDING-CONSTANT"
        || ex_err_str == "AOT-PENDING-FUNCTION";
}

static bool qore_minus_parse_type_is_unknown(const QoreTypeInfo* ti) {
    return !QoreTypeInfo::hasType(ti) || ti == autoTypeInfo || ti == autoNoNarrowTypeInfo || ti == anyTypeInfo;
}

QoreValue QoreMinusOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) {
        return QoreValue();
    }
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) {
        return QoreValue();
    }

    qore_type_t lt = lh->getType();
    qore_type_t rt = rh->getType();

    if (lt == NT_BUFFER || rt == NT_BUFFER) {
        return qore_buffer_binary_op(*lh, *rh, QoreBufferBinaryOperation::Subtract, xsink);
    }

    if (rt == NT_NOTHING) {
        return lh.takeReferencedValue();
    }

    // issue #3157: try to handle timeout - date and vice-versa specially
    if (check_timeout_date_variant && lt == NT_INT && rt == NT_DATE) {
        int64 secs = lh->getAsBigInt() / 1000;
        int64 ms = lh->getAsBigInt() - (secs * 1000);
        // the leftover is in milliseconds; makeRelativeFromSeconds() takes microseconds
        SimpleRefHolder<DateTimeNode> l(DateTimeNode::makeRelativeFromSeconds(secs, static_cast<int>(ms * 1000),
            xsink));
        if (!l) {
            return QoreValue();
        }
        return l->subtractBy(*rh->get<DateTimeNode>(), xsink);
    }

    if (check_date_timeout_variant && lt == NT_DATE && rt == NT_INT) {
        int64 secs = rh->getAsBigInt() / 1000;
        int64 ms = rh->getAsBigInt() - (secs * 1000);
        DateTime r;
        // the leftover is in milliseconds; setRelativeDateSeconds() takes microseconds
        if (r.setRelativeDateSeconds(secs, static_cast<int>(ms * 1000), xsink)) {
            return QoreValue();
        }
        return lh->get<DateTimeNode>()->subtractBy(r, xsink);
    }

    if (lt == NT_DATE || rt == NT_DATE) {
        // a result out of range raises INVALID-DATE, as does an operand converted to a date out of range (qore#6103)
        if (lt == NT_DATE) {
            if (rt == NT_DATE) {
                return lh->get<const DateTimeNode>()->subtractBy(*rh->get<const DateTimeNode>(), xsink);
            }
            DateTimeValueHelper r(*rh, xsink);
            if (*xsink) {
                return QoreValue();
            }
            return lh->get<const DateTimeNode>()->subtractBy(**r, xsink);
        }
        if (lt != NT_INT && lt != NT_FLOAT) {
            // other types are converted as before (ex: a hash gives the zero date in the local time zone)
            DateTimeNodeValueHelper l(*lh);
            return l->subtractBy(*rh->get<const DateTimeNode>(), xsink);
        }
        // a number of seconds
        DateTimeValueHelper l(*lh, xsink);
        if (*xsink) {
            return QoreValue();
        }
        SimpleRefHolder<DateTimeNode> ln(new DateTimeNode(**l));
        return ln->subtractBy(*rh->get<const DateTimeNode>(), xsink);
    }

    if (lt == NT_NUMBER || rt == NT_NUMBER) {
        QoreNumberNodeHelper l(*lh);
        QoreNumberNodeHelper r(*rh);
        return l->doMinus(**r);
    }

    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        return lh->getAsFloat() - rh->getAsFloat();
    }

    if (lt == NT_INT || rt == NT_INT || lt == NT_CHAR || rt == NT_CHAR) {
        return qore_int_sub(lh->getAsBigInt(), rh->getAsBigInt());
    }

    if (lt == NT_HASH) {
        if (rt == NT_LIST) {
            // a new value, which can be changed also when the hash was freed (qore#7199)
            ReferenceHolder<QoreHashNode> nh(qore_hash_private::get(*lh->get<const QoreHashNode>())->copyValue(),
                xsink);
            QoreWeakReadSnapshot<QoreListNode, qore_list_private> keys(rh->get<const QoreListNode>(), xsink);
            ConstListIterator li(*keys);
            while (li.next()) {
                QoreStringValueHelper val(li.getValue());

                nh->removeKey(*val, xsink);
                if (*xsink)
                    return 0;
            }
            return nh.release();
        }
        if (rt == NT_STRING) {
            // a new value, which can be changed also when the hash was freed (qore#7199)
            ReferenceHolder<QoreHashNode> nh(qore_hash_private::get(*lh->get<const QoreHashNode>())->copyValue(),
                xsink);
            QoreStringValueHelper key(*rh);
            nh->removeKey(*key, xsink);
            if (*xsink)
                return QoreValue();
            return nh.release();
        }
    }

    return QoreValue();
}

//! the type of the container that the operator gives for operand values of the given value types and member types,
//! if it is known more precisely than the base type of the container; see qore_arith_container_rule_t
static const QoreTypeInfo* qore_minus_container_type(qore_type_t lt, const QoreTypeInfo* lti, qore_type_t rt,
        const QoreTypeInfo* /* rti */) {
    // a value minus NOTHING is the value itself, and a hash minus a key or a list of keys is the hash without them, of
    // the type of the hash (ex: hash<X>)
    if (rt == NT_NOTHING || (lt == NT_HASH && (rt == NT_LIST || rt == NT_STRING))) {
        return lti;
    }
    return nullptr;
}

int QoreMinusOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);

    parse_context.typeInfo = nullptr;
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* leftTypeInfo = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* rightTypeInfo = parse_context.typeInfo;

    // see if both arguments are constants, then eval immediately and substitute this node with the result
    if (!err && right.isValue() && left.isValue()) {
        ParseNodeReplaceHolder del(this, val);
        ParseExceptionSink xsink;
        ValueEvalOptimizedRefHolder rv(this, *xsink);
        QoreValue result = rv.takeReferencedValue();
        if (**xsink && qore_minus_parse_fold_exception_is_deferred(xsink)) {
            result.discard(nullptr);
            (*xsink)->clear();
        } else if (!result.isNothing() || **xsink) {
            // Only use parse-time folding if we got a valid result. Some
            // constants are not fully resolved at parse time and evaluate to
            // NOTHING; those must remain runtime expressions.
            val = result;
            parse_context.typeInfo = val.getFullTypeInfo();
            set_binary_analysis_minus(parse_context, left_analysis, right_analysis);
            return **xsink ? -1 : 0;
        }
        // constants not resolved - skip parse-time folding, let runtime handle it
        del.release();
    }

    const QoreTypeInfo* bufferResultTypeInfo = qore_buffer_binary_op_type(leftTypeInfo, rightTypeInfo,
        QoreBufferBinaryOperation::Subtract);
    if (bufferResultTypeInfo) {
        returnTypeInfo = bufferResultTypeInfo;
    // issue #4834: if the rhs is NOTHING, then return the type of the lhs and raise a warning
    } else if (QoreTypeInfo::isType(rightTypeInfo, NT_NOTHING)) {
        returnTypeInfo = leftTypeInfo;
        QoreStringNode* edesc = new QoreStringNode("subtracting NOTHING from ");
        QoreTypeInfo::getThisType(leftTypeInfo, *edesc);
        edesc->concat(" is a noop; the result of the operation is always the same value on the left-hand side of "
            "the subtraction operator (-)");
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
            edesc);
    } else {
        // issue #3157: try to handle timeout + date specially
        // (a *timeout is a timeout too: its value in milliseconds, or NOTHING, which is no int to subtract as
        // milliseconds)
        if ((QoreTypeInfo::equal(leftTypeInfo, timeoutTypeInfo)
                || QoreTypeInfo::equal(leftTypeInfo, timeoutOrNothingTypeInfo))
            && QoreTypeInfo::parseReturns(rightTypeInfo, NT_DATE)) {
            check_timeout_date_variant = true;
        } else if ((QoreTypeInfo::equal(rightTypeInfo, timeoutTypeInfo)
                || QoreTypeInfo::equal(rightTypeInfo, timeoutOrNothingTypeInfo))
            && QoreTypeInfo::parseReturns(leftTypeInfo, NT_DATE)) {
            check_date_timeout_variant = true;
        }

        // if either side is a date, then the return type is date (highest priority)
        if (QoreTypeInfo::isType(leftTypeInfo, NT_DATE)
            || QoreTypeInfo::isType(rightTypeInfo, NT_DATE)) {
            returnTypeInfo = dateTypeInfo;
        // otherwise we have to make sure types are known on both sides of the expression
        } else if (QoreTypeInfo::hasType(leftTypeInfo) && QoreTypeInfo::hasType(rightTypeInfo)) {
            if (QoreTypeInfo::isType(leftTypeInfo, NT_NUMBER)
                    || QoreTypeInfo::isType(rightTypeInfo, NT_NUMBER)) {
                returnTypeInfo = numberTypeInfo;
            } else if (QoreTypeInfo::isType(leftTypeInfo, NT_FLOAT)
                    || QoreTypeInfo::isType(rightTypeInfo, NT_FLOAT)) {
                returnTypeInfo = floatTypeInfo;
            } else if (QoreTypeInfo::isType(leftTypeInfo, NT_INT) || QoreTypeInfo::isType(leftTypeInfo, NT_CHAR)
                    || QoreTypeInfo::isType(rightTypeInfo, NT_INT)
                    || QoreTypeInfo::isType(rightTypeInfo, NT_CHAR)) {
                returnTypeInfo = bigIntTypeInfo;
            } else if (QoreTypeInfo::isType(leftTypeInfo, NT_HASH)
                && (QoreTypeInfo::isType(rightTypeInfo, NT_STRING)
                    || QoreTypeInfo::isType(rightTypeInfo, NT_LIST))) {
                returnTypeInfo = leftTypeInfo;
            } else if (QoreTypeInfo::isType(leftTypeInfo, NT_OBJECT)
                    && (QoreTypeInfo::isType(rightTypeInfo, NT_STRING)
                    || QoreTypeInfo::isType(rightTypeInfo, NT_LIST))) {
                returnTypeInfo = autoHashTypeInfo;
            } else if (!qore_minus_parse_type_is_unknown(leftTypeInfo)
                    && !qore_minus_parse_type_is_unknown(rightTypeInfo)
                    && QoreTypeInfo::returnsSingle(leftTypeInfo) && QoreTypeInfo::returnsSingle(rightTypeInfo)) {
                QoreStringNode* edesc = new QoreStringNode("subtracting ");
                QoreTypeInfo::describeTypeComparison(*edesc, rightTypeInfo, " from ", leftTypeInfo);
                edesc->concat(" is an invalid operation and always returns NOTHING");
                qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION,
                    "INVALID-OPERATION", edesc);
                // only return type nothing if both types are available and return a single type
                returnTypeInfo = nothingTypeInfo;
            }
        }
    }

    // the result type of every combination of the values that the operand types allow, as the operator gives it at
    // runtime (qore#5663): the rules above take the type of one operand when it has one value type, whatever values
    // the other operand can have
    {
        const QoreTypeInfo* arith_ti;
        bool single;
        switch (qore_arith_parse_result_type(QoreArithParseOp::Minus, leftTypeInfo, rightTypeInfo, arith_ti, single,
                qore_minus_container_type)) {
            case QoreArithParseResult::Scalar:
                returnTypeInfo = arith_ti;
                break;
            case QoreArithParseResult::Container:
                // with one value type on each side, the rules above give a container type more precisely (ex: its
                // element type), if they give the container that the operator returns
                if (!single || !qore_arith_container_rule_matches(returnTypeInfo, arith_ti)) {
                    returnTypeInfo = arith_ti;
                }
                break;
            case QoreArithParseResult::Untyped:
                if (!bufferResultTypeInfo) {
                    returnTypeInfo = nullptr;
                }
                break;
        }
    }

    may_give_nothing = qore_arith_may_give_nothing(left, leftTypeInfo, right, rightTypeInfo);
    parse_context.typeInfo = returnTypeInfo;
    set_binary_analysis_minus(parse_context, left_analysis, right_analysis);
    return err;
}
