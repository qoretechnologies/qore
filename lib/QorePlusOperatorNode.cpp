/*
    QorePlusOperatorNode.cpp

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
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QorePlusOperatorNode_plus_str_storage("+ operator expression");
QoreString& QorePlusOperatorNode::plus_str = QorePlusOperatorNode_plus_str_storage.value;

static void set_binary_analysis_plus(QoreParseContext& parse_context,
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

static bool qore_plus_parse_fold_exception_is_deferred(ParseExceptionSink& xsink) {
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

static bool qore_plus_parse_type_is_unknown(const QoreTypeInfo* ti) {
    return !QoreTypeInfo::hasType(ti) || ti == autoTypeInfo || ti == autoNoNarrowTypeInfo || ti == anyTypeInfo;
}

//! returns true if the element type of a list type gives a plain list (no element type) at runtime
static bool qore_plus_list_element_is_plain(const QoreTypeInfo* element_ti) {
    return !element_ti || element_ti == anyTypeInfo;
}

//! the parse type of the list that the operator gives at runtime for a list with elements of type \a element_ti to
//! which a value of type \a new_ti is added (qore_list_private::setListTypeFromNewElementType()): the list of their
//! common type (a list, not a soft list type of an operand, ex: softlist<int>, which the compiled modes would use as a
//! container element type, as the AST interpreter does not), or list<auto>; nullptr (the type of the result depends
//! on the values) if \a from_values is set
static const QoreTypeInfo* qore_plus_list_add_type(const QoreTypeInfo* element_ti, const QoreTypeInfo* new_ti,
        bool& from_values) {
    // an element type of auto gives the type of the values added to an empty list
    if (element_ti == autoTypeInfo || element_ti == autoNoNarrowTypeInfo) {
        from_values = true;
        return nullptr;
    }
    if (qore_plus_list_element_is_plain(element_ti)) {
        return autoListTypeInfo;
    }
    // the common type that the runtime finds for the runtime type of the new value depends on the element type of the
    // list: for a scalar element type, it is the element type for a value of that type, and auto for a value of
    // another type, such as an enum value, which has no common type with its base type (qore#6274); for an element
    // type of an enum or an or-nothing type, it depends on the values; bool and binary values are never enums
    bool exact_element = false;
    for (const QoreTypeInfo* exact : {bigIntTypeInfo, floatTypeInfo, numberTypeInfo, stringTypeInfo, boolTypeInfo,
            binaryTypeInfo, boolOrNothingTypeInfo, binaryOrNothingTypeInfo}) {
        if (element_ti == exact) {
            exact_element = true;
            break;
        }
    }
    if (!exact_element) {
        from_values = true;
        return nullptr;
    }
    const QoreTypeInfo* ctype = element_ti;
    if (QoreTypeInfo::matchCommonType(ctype, new_ti)) {
        return qore_get_complex_list_type(ctype);
    }
    return autoListTypeInfo;
}

//! returns the type of the values of an operand that the operator adds to a list as one element, if every value that
//! the operand type allows has that type at runtime (QoreValue::getTypeInfo()), as the runtime takes the type of the
//! value: a scalar base type (not a class or object type, whose values can be of a subclass, a hash type, whose values
//! can be typed hashes, timeout, whose values are ints, a date, whose values have a subtype, a soft type, a type that
//! can be NOTHING or a type of more than one value type), else nullptr
static const QoreTypeInfo* qore_plus_element_value_type(const QoreTypeInfo* ti) {
    for (const QoreTypeInfo* exact : {bigIntTypeInfo, floatTypeInfo, numberTypeInfo, stringTypeInfo, boolTypeInfo,
            binaryTypeInfo}) {
        if (ti == exact) {
            return ti;
        }
    }
    return nullptr;
}

//! the type of the container that the operator gives for operand values of the given value types and member types,
//! if it is known more precisely than the base type of the container; see qore_arith_container_rule_t
static const QoreTypeInfo* qore_plus_container_type(qore_type_t lt, const QoreTypeInfo* lti, qore_type_t rt,
        const QoreTypeInfo* rti) {
    if (lt == NT_LIST || rt == NT_LIST) {
        // a list and a value added to it as one element; the type of a list made of two lists depends on the values
        if (lt == rt) {
            return nullptr;
        }
        const QoreTypeInfo* list_ti = lt == NT_LIST ? lti : rti;
        const QoreTypeInfo* value_ti = qore_plus_element_value_type(lt == NT_LIST ? rti : lti);
        if (!list_ti || !value_ti) {
            return nullptr;
        }
        bool from_values = false;
        const QoreTypeInfo* rv = qore_plus_list_add_type(QoreTypeInfo::getElementType(list_ti), value_ti, from_values);
        return from_values ? nullptr : rv;
    }
    // a hash or an object plus NOTHING is the hash or the object, on either side
    if (lt == NT_NOTHING && (rt == NT_HASH || rt == NT_OBJECT)) {
        return rti;
    }
    if (rt == NT_NOTHING && (lt == NT_HASH || lt == NT_OBJECT)) {
        return lti;
    }
    // two hashes of the same type give a hash of that type, as the rule for operands of one type each gives it
    if (lt == NT_HASH && rt == NT_HASH && lti && rti && QoreTypeInfo::isOutputIdentical(lti, rti)) {
        return lti;
    }
    return nullptr;
}

QoreValue QorePlusOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink)
        return QoreValue();
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink)
        return QoreValue();

    qore_type_t lt = lh->getType();
    qore_type_t rt = rh->getType();

    if (lt == NT_BUFFER || rt == NT_BUFFER) {
        return qore_buffer_binary_op(*lh, *rh, QoreBufferBinaryOperation::Add, xsink);
    }

    if (lt == NT_LIST) {
        const QoreListNode* l = lh->get<const QoreListNode>();
        // issue #2791: perform type folding at the source
        if (rt == NT_LIST) {
            return qore_list_private::get(*l)->concatenate(rh->get<const QoreListNode>(), xsink);
        } else {
            return qore_list_private::get(*l)->concatenateElement(rh.takeReferencedValue(), xsink);
        }
    }

    if (rt == NT_LIST) {
        // issue #2791: perform type folding at the source
        return qore_list_private::get(*rh->get<const QoreListNode>())->prependElement(lh.takeReferencedValue(), xsink);
    }

    // a char is added as a one-character string: the operator concatenates it with the other operand converted to a
    // string, as for a string; a char added to a string takes the encoding of the string, and a char added to any
    // other value gives a UTF-8 string
    if (lt == NT_STRING || (lt == NT_CHAR && rt != NT_STRING)) {
        QoreStringNodeValueHelper lstr(*lh);
        // a char gives a new string of its own, which is taken; a string is copied
        QoreStringNodeHolder str(lt == NT_CHAR ? lstr.getReferencedValue() : new QoreStringNode(**lstr));
        assert(str->is_unique());

        if (rt == NT_STRING) {
            QoreStringNodeValueHelper rstr(*rh);
            str->concat(*rstr, xsink);
        } else {
            QoreStringValueHelper r(*rh, qore_string_private::get(**str)->getEffectiveEncoding(), xsink);
            if (*xsink)
                return QoreValue();
            str->concat(*r, xsink);
        }
        if (*xsink)
            return QoreValue();
        return str.release();
    }

    if (rt == NT_STRING || rt == NT_CHAR) {
        QoreStringNodeValueHelper r(*rh);
        QoreStringNodeValueHelper strval(*lh, r->getEncoding(), xsink);
        if (*xsink)
            return QoreValue();
        SimpleRefHolder<QoreStringNode> str(strval->is_unique() && strval.is_temp() ? strval.getReferencedValue() : new QoreStringNode(**strval));
        assert(str->reference_count() == 1);

        QoreStringNode* rv = const_cast<QoreStringNode*>(*str);

        rv->concat(*r, xsink);
        if (*xsink)
            return QoreValue();
        return str.release();
    }

    // issue #3157: try to handle timeout + date specially
    if (check_timeout_date_variant && lt == NT_INT && rt == NT_DATE) {
        int64 secs = lh->getAsBigInt() / 1000;
        int64 ms = lh->getAsBigInt() - (secs * 1000);
        DateTime l;
        // the leftover is in milliseconds; setRelativeDateSeconds() takes microseconds
        if (l.setRelativeDateSeconds(secs, static_cast<int>(ms * 1000), xsink)) {
            return QoreValue();
        }
        return rh->get<DateTimeNode>()->add(l, xsink);
    }

    if (check_date_timeout_variant && lt == NT_DATE && rt == NT_INT) {
        int64 secs = rh->getAsBigInt() / 1000;
        int64 ms = rh->getAsBigInt() - (secs * 1000);
        DateTime r;
        // the leftover is in milliseconds; setRelativeDateSeconds() takes microseconds
        if (r.setRelativeDateSeconds(secs, static_cast<int>(ms * 1000), xsink)) {
            return QoreValue();
        }
        return lh->get<DateTimeNode>()->add(r, xsink);
    }

    if (lt == NT_DATE || rt == NT_DATE) {
        // a result out of range raises INVALID-DATE, as does an operand converted to a date out of range (qore#6103)
        if (lt == NT_DATE) {
            if (rt == NT_DATE) {
                return lh->get<const DateTimeNode>()->add(*rh->get<const DateTimeNode>(), xsink);
            }
            DateTimeValueHelper r(*rh, xsink);
            if (*xsink) {
                return QoreValue();
            }
            return lh->get<const DateTimeNode>()->add(**r, xsink);
        }
        if (lt != NT_INT && lt != NT_FLOAT) {
            // other types are converted as before (ex: a hash gives the zero date in the local time zone)
            DateTimeNodeValueHelper l(*lh);
            return l->add(*rh->get<const DateTimeNode>(), xsink);
        }
        // a number of seconds
        DateTimeValueHelper l(*lh, xsink);
        if (*xsink) {
            return QoreValue();
        }
        SimpleRefHolder<DateTimeNode> ln(new DateTimeNode(**l));
        return ln->add(*rh->get<const DateTimeNode>(), xsink);
    }

    if (lt == NT_NUMBER || rt == NT_NUMBER) {
        QoreNumberNodeHelper l(*lh);
        QoreNumberNodeHelper r(*rh);
        return l->doPlus(**r);
    }

    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        return lh->getAsFloat() + rh->getAsFloat();
    }

    if (lt == NT_INT || rt == NT_INT) {
        return qore_int_add(lh->getAsBigInt(), rh->getAsBigInt());
    }

    if (lt == NT_HASH) {
        const QoreHashNode* l = lh->get<const QoreHashNode>();
        if (rt == NT_HASH) {
            return qore_hash_private::get(*l)->plusEquals(rh->get<const QoreHashNode>(), xsink);
        }
        if (rt == NT_OBJECT) {
            QoreObject* r = rh->get<QoreObject>();
            // a new value, which can be changed also when the hash was freed (qore#7199)
            ReferenceHolder<QoreHashNode> rv(qore_hash_private::get(*l)->copyValue(true), xsink);
            SafeDerefHelper sdh(xsink);
            qore_object_private::get(*r)->mergeDataToHash(*rv, sdh, xsink);
            if (*xsink)
                return QoreValue();

            return rv.release();
        }
        return l->refSelf();
    }

    if (lt == NT_OBJECT) {
        QoreObject* l = lh->get<QoreObject>();
        if (rt != NT_HASH)
            return l->refSelf();
        const QoreHashNode* r = rh->get<const QoreHashNode>();

        ReferenceHolder<QoreHashNode> h(qore_object_private::get(*l)->getRuntimeMemberHash(xsink), xsink);
        if (*xsink || !h)
            return QoreValue();

        h->merge(r, xsink);
        if (*xsink)
            return QoreValue();

        return h.release();
    }

    if (rt == NT_HASH || rt == NT_OBJECT) {
        return rh.takeReferencedValue();
    }

    if (lt == NT_BINARY) {
        if (rt != NT_BINARY)
            return lh.takeReferencedValue();

        SimpleRefHolder<BinaryNode> rv(lh->get<const BinaryNode>()->copy());
        rv->append(rh->get<const BinaryNode>());
        return rv.release();
    }

    if (rt == NT_BINARY) {
        return rh.takeReferencedValue();
    }

    return QoreValue();
}

int QorePlusOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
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
    if (!err && left.isValue() && right.isValue()) {
        ParseNodeReplaceHolder del(this, val);
        ParseExceptionSink xsink;
        ValueEvalOptimizedRefHolder rv(this, *xsink);
        QoreValue result = rv.takeReferencedValue();
        if (**xsink && qore_plus_parse_fold_exception_is_deferred(xsink)) {
            result.discard(nullptr);
            (*xsink)->clear();
        } else if (!result.isNothing() || **xsink) {
            // Only use parse-time folding if we got a valid result. Some
            // constants are not fully resolved at parse time and evaluate to
            // NOTHING; those must remain runtime expressions.
            val = result;
            parse_context.typeInfo = val.getFullTypeInfo();
            set_binary_analysis_plus(parse_context, left_analysis, right_analysis);
            return **xsink ? -1 : 0;
        }
        // constants not resolved - skip parse-time folding, let runtime handle it
        del.release();
    }

    printd(5, "QorePlusOperatorNode::parseInitImpl() this: %p l: '%s' r: '%s'\n", this,
        QoreTypeInfo::getName(leftTypeInfo), QoreTypeInfo::getName(rightTypeInfo));

    const QoreTypeInfo* bufferResultTypeInfo = qore_buffer_binary_op_type(leftTypeInfo, rightTypeInfo,
        QoreBufferBinaryOperation::Add);
    bool is_list_left = QoreTypeInfo::isType(leftTypeInfo, NT_LIST);
    bool is_list_right = QoreTypeInfo::isType(rightTypeInfo, NT_LIST);
    // set when the type of a list result depends on the values of the operands (it then has no parse type)
    bool list_type_from_values = false;
    // issue #3157: try to handle timeout + date specially; an operand of a type that is not known at parse time (the
    // argument of a map expression, for example) can be a date, so the flag does not depend on the other operand's
    // type being known, as it does not for the subtraction operator (qore#5735)
    // (a *timeout is a timeout too: its value in milliseconds, or NOTHING, which is no int to add as milliseconds)
    if ((QoreTypeInfo::equal(leftTypeInfo, timeoutTypeInfo) || QoreTypeInfo::equal(leftTypeInfo, timeoutOrNothingTypeInfo))
        && QoreTypeInfo::parseReturns(rightTypeInfo, NT_DATE)) {
        check_timeout_date_variant = true;
    } else if ((QoreTypeInfo::equal(rightTypeInfo, timeoutTypeInfo)
            || QoreTypeInfo::equal(rightTypeInfo, timeoutOrNothingTypeInfo))
        && QoreTypeInfo::parseReturns(leftTypeInfo, NT_DATE)) {
        check_date_timeout_variant = true;
    }
    if (bufferResultTypeInfo) {
        returnTypeInfo = bufferResultTypeInfo;
    }
    // if either side is a list, then the return type is list (highest priority)
    else if (is_list_left || is_list_right) {
        // the type of the list that the runtime gives (qore_list_private::concatenate(), concatenateElement() and
        // prependElement()), which depends on the element types of the values
        if (is_list_left && is_list_right) {
            // the element types of the values of two lists (an operand of a list type can also be NOTHING when a
            // typed variable has not been assigned)
            list_type_from_values = true;
        } else if (is_list_left) {
            const QoreTypeInfo* value_ti = qore_plus_element_value_type(rightTypeInfo);
            if (value_ti) {
                returnTypeInfo = qore_plus_list_add_type(QoreTypeInfo::getElementType(leftTypeInfo), value_ti,
                    list_type_from_values);
            } else {
                list_type_from_values = true;
            }
        } else {
            // prependElement() gives the type that concatenateElement() gives (qore#5936)
            const QoreTypeInfo* value_ti = qore_plus_element_value_type(leftTypeInfo);
            if (value_ti) {
                returnTypeInfo = qore_plus_list_add_type(QoreTypeInfo::getElementType(rightTypeInfo), value_ti,
                    list_type_from_values);
            } else {
                list_type_from_values = true;
            }
        }
    }
    // otherwise only set return type if return types on both sides are known at parse time and neither can be a list
    else if (QoreTypeInfo::hasType(leftTypeInfo) && QoreTypeInfo::hasType(rightTypeInfo)
        && !QoreTypeInfo::parseReturns(leftTypeInfo, NT_LIST)
        && !QoreTypeInfo::parseReturns(rightTypeInfo, NT_LIST)) {
        // a char is added as a one-character string; NOTHING converts to "" on either side
        if (QoreTypeInfo::isType(leftTypeInfo, NT_STRING) || QoreTypeInfo::isType(rightTypeInfo, NT_STRING)
            || QoreTypeInfo::isType(leftTypeInfo, NT_CHAR) || QoreTypeInfo::isType(rightTypeInfo, NT_CHAR)) {
            if ((!QoreTypeInfo::canConvertToScalar(leftTypeInfo) && !QoreTypeInfo::isType(leftTypeInfo, NT_NOTHING))
                || (!QoreTypeInfo::canConvertToScalar(rightTypeInfo)
                    && !QoreTypeInfo::isType(rightTypeInfo, NT_NOTHING))) {
                QoreStringMaker desc("cannot mix %s and %s types with the + operator",
                    QoreTypeInfo::getName(leftTypeInfo), QoreTypeInfo::getName(rightTypeInfo));
                qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION,
                    "INVALID-OPERATION", desc.c_str());
            }
            returnTypeInfo = stringTypeInfo;
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_DATE) || QoreTypeInfo::isType(rightTypeInfo, NT_DATE)) {
            returnTypeInfo = dateTypeInfo;
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_NUMBER) || QoreTypeInfo::isType(rightTypeInfo, NT_NUMBER)) {
            returnTypeInfo = numberTypeInfo;
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_FLOAT) || QoreTypeInfo::isType(rightTypeInfo, NT_FLOAT)) {
            returnTypeInfo = floatTypeInfo;
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_INT) || QoreTypeInfo::isType(rightTypeInfo, NT_INT)) {
            returnTypeInfo = bigIntTypeInfo;
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_HASH)) {
            if (QoreTypeInfo::isType(rightTypeInfo, NT_HASH)
                && QoreTypeInfo::isOutputIdentical(leftTypeInfo, rightTypeInfo)) {
                returnTypeInfo = leftTypeInfo;
            } else {
                returnTypeInfo = autoHashTypeInfo;
            }
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_OBJECT)) {
            returnTypeInfo = autoHashTypeInfo;
        } else if (QoreTypeInfo::isType(rightTypeInfo, NT_OBJECT)) {
            returnTypeInfo = objectTypeInfo;
        } else if (QoreTypeInfo::isType(leftTypeInfo, NT_BINARY) || QoreTypeInfo::isType(rightTypeInfo, NT_BINARY)) {
            returnTypeInfo = binaryTypeInfo;
        } else if (!qore_plus_parse_type_is_unknown(leftTypeInfo)
                && !qore_plus_parse_type_is_unknown(rightTypeInfo)
                && QoreTypeInfo::returnsSingle(leftTypeInfo) && QoreTypeInfo::returnsSingle(rightTypeInfo)) {
            // only return type nothing if both types are available and return a single type
            returnTypeInfo = nothingTypeInfo;
        }
    }

    // the result type of every combination of the values that the operand types allow, as the operator gives it at
    // runtime (qore#5663): the rules above take the type of one operand when it has one value type, whatever values
    // the other operand can have
    {
        const QoreTypeInfo* arith_ti;
        bool single;
        switch (qore_arith_parse_result_type(QoreArithParseOp::Plus, leftTypeInfo, rightTypeInfo, arith_ti, single,
                qore_plus_container_type)) {
            case QoreArithParseResult::Scalar:
                returnTypeInfo = arith_ti;
                break;
            case QoreArithParseResult::Container:
                // with one value type on each side, the rules above give a container type more precisely (ex: its
                // element type), if they give the container that the operator returns; a list whose type depends on
                // the values of the operands has no parse type
                if (list_type_from_values && QoreTypeInfo::isType(arith_ti, NT_LIST)) {
                    returnTypeInfo = nullptr;
                } else if (!single || !qore_arith_container_rule_matches(returnTypeInfo, arith_ti)) {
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
    set_binary_analysis_plus(parse_context, left_analysis, right_analysis);
    return err;
}
