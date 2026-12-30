/*
    QoreSquareBracketsOperatorNode.cpp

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
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/qore_string_private.h"
#include "qore/intern/QorePluginRegistry.h"
#include "qore/intern/QoreTypeSpec.h"
#include "qore/intern/QoreSquareBracketsRangeOperatorNode.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/LocalVar.h"

#include <optional>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreSquareBracketsOperatorNode_op_str_storage("[] operator expression");
QoreString& QoreSquareBracketsOperatorNode::op_str = QoreSquareBracketsOperatorNode_op_str_storage.value;

QoreOperatorNode* QoreSquareBracketsOperatorNode::copyBackground(ExceptionSink* xsink) const {
    QoreSquareBracketsOperatorNode* rv = copyBackgroundExplicit<QoreSquareBracketsOperatorNode>(xsink);
    if (rv) {
        rv->typeInfo = typeInfo;
        rv->rhs_list_range = rhs_list_range;
        rv->right_needs_eval = right_needs_eval;
        rv->string_index_char = string_index_char;
        rv->negative_offsets = negative_offsets;
    }
    return rv;
}

bool QoreSquareBracketsOperatorNode::normalizeIndex(int64& offset, int64 size, bool negative_offsets) {
    if (negative_offsets && offset < 0) {
        offset += size;
    }
    return offset >= 0 && offset < size;
}

static bool qore_get_effective_selector_range(const QoreValue& seq, const QoreValue& range_value,
        bool negative_offsets, bool broken_list_range, int64& start, int64& stop, bool& empty, ExceptionSink* xsink) {
    empty = false;

    if (!negative_offsets || range_value.getType() != NT_LIST) {
        return false;
    }

    const QoreListNode* range_list = range_value.get<const QoreListNode>();
    size_t range_size = range_list->size();
    if (!range_size) {
        empty = true;
        return true;
    }

    const QoreValue start_index = range_list->retrieveEntry(0);
    const QoreValue stop_index = range_list->retrieveEntry(range_size - 1);
    if (start_index.getAsBigInt() >= 0 && stop_index.getAsBigInt() >= 0) {
        return false;
    }

    int64 seq_size;
    empty = !QoreSquareBracketsRangeOperatorNode::getEffectiveRange(seq, start, stop, seq_size, start_index,
        stop_index, broken_list_range, negative_offsets, xsink);
    return true;
}

int QoreSquareBracketsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!typeInfo);
    string_index_char = !parse_check_parse_option(QoreParseOptions::NO_STRING_INDEX_CHAR);
    negative_offsets = parse_check_parse_option(PO_NEGATIVE_OFFSETS);

    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* lti = parse_context.typeInfo;
    {
        QoreParseContextFlagHelper fh0(parse_context);
        fh0.unsetFlags(PF_FOR_ASSIGNMENT);

        parse_context.typeInfo = nullptr;
        QoreParseContextAnalysisHelper ah(parse_context);
        // the key or index is read also when the lvalue operand of the reference, delete or remove operator is not
        // (qore#5937)
        QoreParseContextFlagScope key_read(parse_context, PF_LVALUE_NOT_READ, QoreParseContextFlagScope::Clear());
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* rti = parse_context.typeInfo;
    right_needs_eval = right.needsEval();

    if (!(parse_context.pflag & PF_FOR_ASSIGNMENT)) {
        QorePluginResolvedOperationInfo plugin_op;
        ExceptionSink* parse_xsink = parse_context.pgm ? qore_program_ops(parse_context.pgm).getParseExceptionSink() : nullptr;
        int plugin_rc = qore_plugin_resolve_program_operation_info(parse_context.pgm, lti, rti, "subscript",
            QorePluginHelperAbi::SubscriptValue, plugin_op, parse_xsink);
        if (plugin_rc < 0 && !err) {
            err = -1;
        } else if (!plugin_rc) {
            typeInfo = plugin_op.signature.return_type;
            parse_context.typeInfo = typeInfo;
            parse_context.analysis.clear();
            if (parse_context.typeInfo) {
                parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
                parse_context.analysis.known_type = parse_context.typeInfo;
                if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
                    parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
                }
            }
            if (left_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
                && right_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
                parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
            }
            return err;
        }
    }

    bool rti_is_list = QoreTypeInfo::isType(rti, NT_LIST);
    slice = rti_is_list;
    bool rti_can_be_list = rti_is_list ? true : QoreTypeInfo::parseReturns(rti, NT_LIST);

    if (QoreTypeInfo::hasType(lti)) {
        // if we are trying to convert to a list
        if (parse_context.pflag & PF_FOR_ASSIGNMENT) {
            // only throw a parse exception if parse exceptions are enabled
            bool accepts_list = QoreTypeInfo::parseAcceptsReturns(lti, NT_LIST);
            bool accepts_buffer = QoreTypeInfo::parseAcceptsReturns(lti, NT_BUFFER);
            if (!accepts_list && !accepts_buffer) {
                if (qore_program_ops(getProgram()).getParseExceptionSink()) {
                    QoreStringNode* edesc = new QoreStringNode("cannot convert lvalue defined as ");
                    QoreTypeInfo::getThisType(lti, *edesc);
                    edesc->sprintf(" to a list or buffer using the '[]' operator in an assignment expression");
                    qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", edesc);
                }
                if (!err) {
                    err = -1;
                }
            } else if (accepts_buffer && !rti_can_be_list) {
                const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexBufferOrNothing(lti);
                if (ti) {
                    typeInfo = QoreTypeInfo::getComplexBufferValueType(ti);
                } else if (!accepts_list) {
                    typeInfo = autoTypeInfo;
                }
            }
        } else {
            if (QoreTypeInfo::isType(lti, NT_STRING)) {
                typeInfo = rti_is_list ? stringTypeInfo
                    : (string_index_char ? charOrNothingTypeInfo : stringOrNothingTypeInfo);
            } else if (QoreTypeInfo::isType(lti, NT_BINARY)) {
                if (rti_is_list) {
                    typeInfo = binaryTypeInfo;
                } else if (!rti_can_be_list) {
                    typeInfo = bigIntOrNothingTypeInfo;
                }
                // if the rhs may or may not be a list, then we can't determine the return type;
                // it could be int, binary, or NOTHING
            } else if (!QoreTypeInfo::parseAccepts(listTypeInfo, lti)
                     && !QoreTypeInfo::parseAccepts(stringTypeInfo, lti)
                     && !QoreTypeInfo::parseAccepts(binaryTypeInfo, lti)
                     && !QoreTypeInfo::parseAccepts(bufferTypeInfo, lti)) {
                QoreStringNode* edesc = new QoreStringNode("left-hand side of the expression with the '[]' " \
                    "operator is ");
                QoreTypeInfo::getThisType(lti, *edesc);
                edesc->concat(" and so this expression will always return NOTHING; the '[]' operator only returns " \
                    "a value within the legal bounds of lists, strings, binary objects, and buffers");
                qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION,
                    "INVALID-OPERATION", edesc);
                typeInfo = nothingTypeInfo;
            }
        }
        if (!typeInfo && QoreTypeInfo::parseAccepts(listTypeInfo, lti)) {
            // issue #5765 use getReturnComplexListOrNothing to handle or-nothing types (e.g., *list<int>)
            // so that nested element access like l[0][1] preserves type information for parse-time checking
            const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexListOrNothing(lti);
            if (rti_can_be_list) {
                if (rti_is_list) {
                    if (ti) {
                        // with a slice, the return type is list<*type>
                        typeInfo = qore_get_complex_list_type(get_or_nothing_type_check(ti));
                    } else {
                        // otherwise we always get a list when making a slice of a list, but the element type is
                        // unknown
                        // if the lhs is not a list, then we get NOTHING
                        typeInfo = QoreTypeInfo::isType(lti, NT_LIST) ? listTypeInfo : listOrNothingTypeInfo;
                    }
                }
                // if we can be a list but also can be something else (ex NOTHING),
                // then we cannot predict the return type at parse time
            } else {
                if (ti) {
                    // issue #2115 when dereferencing a list, we could get also NOTHING when the requested element is
                    // not present
                    typeInfo = get_or_nothing_type_check(ti);
                }
            }
        }
        if (!typeInfo && !rti_can_be_list && QoreTypeInfo::parseAccepts(bufferTypeInfo, lti)) {
            const QoreTypeInfo* ti = QoreTypeInfo::getReturnComplexBufferOrNothing(lti);
            if (ti) {
                typeInfo = get_or_nothing_type_check(QoreTypeInfo::getComplexBufferValueType(ti));
            }
        }
    }

    // if the rhs cannot be a list, see if the rhs is a type that can be converted to an integer, if not raise an
    // invalid operation warning
    if (!rti_can_be_list) {
        if (!QoreTypeInfo::canConvertToScalar(rti)) {
            QoreStringNode* edesc = new QoreStringNode("the offset operand expression with the '[]' operator is ");
            QoreTypeInfo::getThisType(rti, *edesc);
            edesc->concat(" and so will always evaluate to zero");
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                edesc);
        } else if (right.isConstant() && right.getType() != NT_INT) {
            QoreStringNode* edesc = new QoreStringNode("the offset operand expression with the '[]' operator is a "
                "constant of ");
            QoreTypeInfo::getThisType(rti, *edesc);
            edesc->sprintf(" and will be automatically converted to an integer when evaluated; use a constant "
                "integer operand instead");
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                edesc);
        }
    }

    if (rti_is_list) {
        if (parse_context.pflag & PF_FOR_ASSIGNMENT) {
            parse_error(*loc, "a slice cannot be used on the left-hand side of an assignment expression");
            if (!err) {
                err = -1;
            }
        }

        // check element types in list
        switch (right.getType()) {
            case NT_PARSE_LIST:
                if (parseCheckValueTypes(right.get<const QoreParseListNode>()) && !err) {
                    err = -1;
                }
                break;
            case NT_LIST:
                if (parseCheckValueTypes(right.get<const QoreListNode>()) && !err) {
                    err = -1;
                }
                break;
            default:
                break;
                // no action
        }
    }

    // see if both arguments are constants, and the right side cannot be a list, then eval immediately and substitute
    // this node with the result
    // if the right side can be a list then we need to leave it unevaluated so we can support lazy evaluation with
    // functional operators
    if (!rti_can_be_list && right.isValue() && left.isValue()) {
        ParseNodeReplaceHolder del(this, val);
        ParseExceptionSink xsink;
        ValueEvalOptimizedRefHolder rv(this, *xsink);
        QoreValue result = rv.takeReferencedValue();
        // only use parse-time folding if we got a valid result
        // (constants may not be fully resolved at parse time, resulting in NOTHING)
        if (!result.isNothing() || **xsink) {
            val = result;
            parse_context.typeInfo = typeInfo = val.getFullTypeInfo();
            parse_context.analysis.clear();
            parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
            parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
            if (!val.isNothing()) {
                parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
            }
            parse_context.analysis.known_type = parse_context.typeInfo;
            return **xsink ? -1 : 0;
        }
        // constants not resolved - skip parse-time folding, let runtime handle it
        del.release();
    }

    parse_context.typeInfo = typeInfo;
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (left_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && right_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}

void QoreSquareBracketsOperatorNode::setCompiledCodeOptions() {
    string_index_char = true;
    negative_offsets = true;
    // an offset list with a range is evaluated as a list of ranges (see parseCheckValueTypes()); the value types of a
    // list read from compiled code are not set, so its values are checked
    if (right.getType() == NT_PARSE_LIST) {
        for (const QoreValue& v : right.get<const QoreParseListNode>()->getValues()) {
            if (v.getType() == NT_OPERATOR && dynamic_cast<const QoreRangeOperatorNode*>(v.getInternalNode())) {
                rhs_list_range = true;
                break;
            }
        }
    }
}

int QoreSquareBracketsOperatorNode::parseCheckValueTypes(const QoreParseListNode* pln) {
    const type_vec_t& vtypes = pln->getValueTypes();
    const QoreParseListNode::nvec_t& vl = pln->getValues();
    int err = 0;
    for (unsigned i = 0; i < vtypes.size(); ++i) {
        if (QoreTypeInfo::canConvertToScalar(vtypes[i])) {
            continue;
        }
        // see if the value is a range
        if (vl[i].getType() == NT_OPERATOR && dynamic_cast<const QoreRangeOperatorNode*>(vl[i].getInternalNode())) {
            if (!rhs_list_range) {
                rhs_list_range = true;
            }
            continue;
        }
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot make a slice with offset %d/%d of type '%s'; need a type " \
            "convertible to an integer or a range", i, (int)vtypes.size(), QoreTypeInfo::getName(vtypes[i]));
        if (!err) {
            err = -1;
        }
    }
    return err;
}

int QoreSquareBracketsOperatorNode::parseCheckValueTypes(const QoreListNode* ln) {
    ConstListIterator i(ln);
    int err = 0;
    while (i.next()) {
        QoreValue v = i.getValue();
        const QoreTypeInfo* vti = v.getTypeInfo();
        if (QoreTypeInfo::canConvertToScalar(vti)) {
            // check if we have a cosntant value that's not an int
            if (v.isConstant() && v.getType() != NT_INT) {
                QoreStringNode* edesc = new QoreStringNodeMaker("the offset operand expression with the '[]' "
                    "operator in list element " QLLD " (starting with 1) is a constant of ", (int64)(i.index() + 1));
                QoreTypeInfo::getThisType(vti, *edesc);
                edesc->sprintf(" and will be automatically converted to an integer when evaluated; use a constant "
                    "integer operand instead");
                qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                    edesc);
            }
            continue;
        }
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot make a slice with offset %lu/%lu of type '%s'; need a " \
            "type convertible to an integer or a range", i.index(), i.max(), QoreTypeInfo::getName(vti));
        if (!err) {
            err = -1;
        }
    }
    return err;
}

//! the value of the operator for its evaluated operands; see QoreSquareBracketsOperatorNode::evalOnValues()
static QORE_INTERN_ALWAYS_INLINE QoreValue qore_square_brackets_values(QoreProgram* pgm, const QoreValue l,
        const QoreValue r, bool string_index_char, bool negative_offsets, ExceptionSink* xsink) {
    if (qore_plugin_value_may_have_operation(l)) {
        bool plugin_matched = false;
        QoreValue plugin_result = qore_plugin_try_dispatch_binary(pgm, "subscript",
            QorePluginHelperAbi::SubscriptValue, l, r, plugin_matched, xsink);
        if (*xsink || plugin_matched) {
            return plugin_result;
        }
    }

    return QoreSquareBracketsOperatorNode::doSquareBrackets(l, r, true, string_index_char, negative_offsets, xsink);
}

QoreValue QoreSquareBracketsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder lh(left, xsink);
    if (*xsink)
        return QoreValue();
    // a container read from a variable is borrowed; the index expression is evaluated after it and can assign the
    // variable another value (l[(l = x).size() - 1]), which releases the only reference to the container before it
    // is read, so the operator holds its own reference to a borrowed container while the index needs evaluation: the
    // element is read from the container that the left-hand side gave, as in every other execution mode
    ValueHolder borrowed_left(xsink);
    if (!lh.isTemp() && lh->hasNode() && right.needsEval()) {
        borrowed_left = lh->refSelf();
    }
    // a temporary read from lives until the end of the statement, so the rest of the chain can use it
    QoreStatementTempScope::holdReceiver(left, lh, xsink);

    // do not evalute RHS if it's a list with ranges
    if (rhs_list_range)
        return doSquareBracketsListRange(*lh, right.get<const QoreParseListNode>(), string_index_char,
            negative_offsets, semantic_policy.brokenListRange(), xsink);

    // the index is a temporary of the statement, which lives until the statement ends (qore#5712)
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink)
        return QoreValue();

    return qore_square_brackets_values(getProgram(), *lh, *rh, string_index_char, negative_offsets, xsink);
}

QoreValue QoreSquareBracketsOperatorNode::evalOnValues(QoreProgram* pgm, const QoreValue l, const QoreValue r,
        bool string_index_char, bool negative_offsets, ExceptionSink* xsink) {
    return qore_square_brackets_values(pgm, l, r, string_index_char, negative_offsets, xsink);
}

//! Returns the element \a r of the value that the reference \a l names (qore#6662)
static QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreValue qore_square_brackets_through_reference(const QoreValue l,
        const QoreValue r, bool list_ok, bool string_index_char, bool negative_offsets, ExceptionSink* xsink) {
    ValueHolder value(qore_read_access_base(l, xsink), xsink);
    if (*xsink || value->getType() == NT_REFERENCE) {
        return QoreValue();
    }
    return QoreSquareBracketsOperatorNode::doSquareBrackets(*value, r, list_ok, string_index_char, negative_offsets,
        xsink);
}

//! Returns the elements in \a pln of the value that the reference \a l names (qore#6662)
static QORE_INTERN_NOINLINE QORE_INTERN_COLD QoreValue qore_square_brackets_list_range_through_reference(
        const QoreValue l, const QoreParseListNode* pln, bool string_index_char, bool negative_offsets,
        bool broken_list_range, ExceptionSink* xsink) {
    ValueHolder value(qore_read_access_base(l, xsink), xsink);
    if (*xsink || value->getType() == NT_REFERENCE) {
        return QoreValue();
    }
    return QoreSquareBracketsOperatorNode::doSquareBracketsListRange(*value, pln, string_index_char, negative_offsets,
        broken_list_range, xsink);
}

QoreValue QoreSquareBracketsOperatorNode::doSquareBracketsListRange(const QoreValue l, const QoreParseListNode* pln,
        bool string_index_char, bool negative_offsets, bool broken_list_range, ExceptionSink* xsink) {
    switch (l.getType()) {
        case NT_LIST: {
            // calculate the runtime element type if possible
            const QoreTypeInfo* vtype = nullptr;
            // try to find a common value type, if any
            bool vcommon = false;
            bool have_value = false;
            ReferenceHolder<QoreListNode> ret(new QoreListNode(autoTypeInfo), xsink);
            const QoreParseListNode::nvec_t& vl = pln->getValues();
            for (unsigned i = 0; i < vl.size(); ++i) {
                ValueEvalOptimizedRefHolder rh(vl[i], xsink);
                if (*xsink)
                    return QoreValue();
                bool is_range = (vl[i].getType() == NT_OPERATOR
                    && dynamic_cast<const QoreRangeOperatorNode*>(vl[i].getInternalNode()));
                // a range is read at one time: another thread can change the list through a weak reference between the
                // reads of its size and of its elements (qore#9670)
                QoreWeakReadSnapshot<QoreListNode, qore_list_private> snapshot(is_range ? l.get<const QoreListNode>()
                    : nullptr, xsink);
                const QoreValue seq = is_range ? QoreValue(const_cast<QoreListNode*>(*snapshot)) : l;

                int64 start;
                int64 stop;
                bool empty;
                if (is_range && qore_get_effective_selector_range(seq, *rh, negative_offsets, broken_list_range, start,
                        stop, empty, xsink)) {
                    if (*xsink) {
                        return QoreValue();
                    }
                    if (empty) {
                        continue;
                    }

                    int step = start <= stop ? 1 : -1;
                    unsigned cancel_check = 0;
                    for (int64 j = start;; j += step) {
                        if (++cancel_check % 100 == 0 && qore_check_cancel(xsink, "negative offset range selector")) {
                            return QoreValue();
                        }

                        QoreValue index_value(j);
                        ValueHolder entry(doSquareBrackets(seq, index_value, false, string_index_char,
                            negative_offsets, xsink), xsink);
                        if (*xsink) {
                            return QoreValue();
                        }

                        if (!have_value) {
                            vtype = entry->getTypeInfo();
                            vcommon = true;
                            have_value = true;
                        } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, entry->getTypeInfo())) {
                            vcommon = false;
                        }

                        ret->push(entry.release(), xsink);
                        if (j == stop) {
                            break;
                        }
                    }
                    continue;
                }

                ValueHolder entry(doSquareBrackets(seq, *rh, is_range, string_index_char, negative_offsets, xsink),
                    xsink);
                if (*xsink)
                    return QoreValue();
                if (is_range) {
                    // concatenate each element of the range to the list and manage the common element type
                    assert(entry->getType() == NT_LIST);
                    ConstListIterator li(entry->get<const QoreListNode>());
                    while (li.next()) {
                        QoreValue n = li.getValue();
                        if (!have_value) {
                            vtype = n.getTypeInfo();
                            vcommon = true;
                            have_value = true;
                        } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, n.getTypeInfo()))
                            vcommon = false;

                        ret->push(n.refSelf(), xsink);
                    }
                } else {
                    if (!have_value) {
                        vtype = entry->getTypeInfo();
                        vcommon = true;
                        have_value = true;
                    } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, entry->getTypeInfo()))
                        vcommon = false;
                    ret->push(entry.release(), xsink);
                }
            }

            // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
            if (vtype && vtype != anyTypeInfo) {
                qore_list_private::get(**ret)->complexTypeInfo = qore_get_complex_list_type(vtype);
            }

            return ret.release();
        }
        case NT_STRING: {
            SimpleRefHolder<QoreStringNode> ret(new QoreStringNode);
            // a short string can be held in the value itself, without a node
            const size_t string_size = QoreStringDataHelper(l).size();
            for (auto& i : pln->getValues()) {
                ValueEvalOptimizedRefHolder rh(i, xsink);
                if (*xsink)
                    return QoreValue();
                bool is_range = (i.getType() == NT_OPERATOR
                    && dynamic_cast<const QoreRangeOperatorNode*>(i.getInternalNode()));
                int64 start;
                int64 stop;
                bool empty;
                if (is_range && qore_get_effective_selector_range(l, *rh, negative_offsets, broken_list_range, start, stop, empty,
                        xsink)) {
                    if (*xsink) {
                        return QoreValue();
                    }
                    if (empty) {
                        continue;
                    }

                    int step = start <= stop ? 1 : -1;
                    unsigned cancel_check = 0;
                    for (int64 j = start;; j += step) {
                        if (++cancel_check % 100 == 0 && qore_check_cancel(xsink, "negative offset range selector")) {
                            return QoreValue();
                        }

                        QoreValue index_value(j);
                        if (checkStringIndexLimits(j, cancel_check, string_size, xsink)
                            || doString(ret, l, index_value, false, string_index_char, negative_offsets, xsink)) {
                            return QoreValue();
                        }
                        if (j == stop) {
                            break;
                        }
                    }
                    continue;
                }
                if (doString(ret, l, *rh, is_range, string_index_char, negative_offsets, xsink))
                    return QoreValue();
            }
            return ret.release();
        }
        case NT_BINARY: {
            SimpleRefHolder<BinaryNode> bin(new BinaryNode);
            for (auto& i : pln->getValues()) {
                ValueEvalOptimizedRefHolder rh(i, xsink);
                if (*xsink)
                    return QoreValue();
                bool is_range = (i.getType() == NT_OPERATOR
                    && dynamic_cast<const QoreRangeOperatorNode*>(i.getInternalNode()));
                int64 start;
                int64 stop;
                bool empty;
                if (is_range && qore_get_effective_selector_range(l, *rh, negative_offsets, broken_list_range, start, stop, empty,
                        xsink)) {
                    if (*xsink) {
                        return QoreValue();
                    }
                    if (empty) {
                        continue;
                    }

                    int step = start <= stop ? 1 : -1;
                    unsigned cancel_check = 0;
                    for (int64 j = start;; j += step) {
                        if (++cancel_check % 100 == 0 && qore_check_cancel(xsink, "negative offset range selector")) {
                            return QoreValue();
                        }

                        QoreValue index_value(j);
                        if (doBinary(bin, l, index_value, false, negative_offsets, xsink)) {
                            return QoreValue();
                        }
                        if (j == stop) {
                            break;
                        }
                    }
                    continue;
                }
                if (doBinary(bin, l, *rh, is_range, negative_offsets, xsink))
                    return QoreValue();
            }
            return bin.release();
        }
        // elements of a reference element are elements of the referenced value (qore#6662)
        case NT_REFERENCE:
            return qore_square_brackets_list_range_through_reference(l, pln, string_index_char, negative_offsets,
                broken_list_range, xsink);
        default:
            break;
    }
    return QoreValue();
}

bool QoreSquareBracketsOperatorNode::checkStringIndexLimitsIntern(int64 offset, size_t size,
        ExceptionSink* xsink) {
    // the characters walked over since the last check: no more than there are, and 100 of them take as long as a container
    return qore_check_walk_limits(xsink, "list of string indexes",
        1 + (offset < 0 ? size : std::min<size_t>(static_cast<size_t>(offset), size)) / 100);
}

int QoreSquareBracketsOperatorNode::doString(SimpleRefHolder<QoreStringNode>& ret, const QoreValue l,
        const QoreValue r, bool list_ok, bool string_index_char, bool negative_offsets, ExceptionSink* xsink) {
    ValueHolder entry(doSquareBrackets(l, r, list_ok, string_index_char, negative_offsets, xsink), xsink);
    if (*xsink)
        return -1;
    if (!entry->isNothing()) {
        QoreStringValueHelper str(*entry);
        qore_string_private::get(*ret)->concat(*str);
    }
    return 0;
}

int QoreSquareBracketsOperatorNode::doBinary(SimpleRefHolder<BinaryNode>& bin, const QoreValue l, const QoreValue r,
        bool list_ok, bool negative_offsets, ExceptionSink* xsink) {
    ValueHolder entry(doSquareBrackets(l, r, list_ok, true, negative_offsets, xsink), xsink);
    if (*xsink)
        return -1;
    switch (entry->getType()) {
        case NT_INT: {
            unsigned char c = (unsigned char)entry->getAsBigInt();
            bin->append(&c, 1);
            break;
        }
        case NT_BINARY: {
            bin->append(entry->get<BinaryNode>());
            break;
        }
        default:
            assert(entry->getType() == NT_NOTHING);
            break;
    }
    return 0;
}

QoreValue QoreSquareBracketsOperatorNode::doSquareBrackets(const QoreValue l, const QoreValue r, bool list_ok,
        bool string_index_char, bool negative_offsets, ExceptionSink* xsink) {
    qore_type_t left_type = l.getType();
    qore_type_t right_type = r.getType();

    if (right_type == NT_LIST && list_ok) {
        QoreWeakReadSnapshot<QoreListNode, qore_list_private> offsets(r.get<const QoreListNode>(), xsink);
        ConstListIterator it(*offsets);
        switch (left_type) {
            case NT_LIST: {
                // calculate the runtime element type if possible
                const QoreTypeInfo* vtype = nullptr;
                // try to find a common value type, if any
                bool vcommon = false;
                ReferenceHolder<QoreListNode> ret(new QoreListNode(autoTypeInfo), xsink);
                // the elements are read at one time (qore#9670): no Qore code runs in the loop
                std::optional<QoreWeakReadGuard> guard(std::in_place,
                    qore_list_private::get(*l.get<const QoreListNode>())->weak_holders);
                while (it.next()) {
                    ValueHolder entry(doSquareBrackets(l, it.getValue(), false, string_index_char, negative_offsets,
                        xsink), xsink);
                    if (*xsink)
                        return QoreValue();

                    // the entry is an element of the list, which can be a list itself: ll[0..1, 2] with
                    // ll = ((1, 2), (3, 4), (5, 6)) selects lists

                    if (!it.index()) {
                        vtype = entry->getTypeInfo();
                        vcommon = true;
                    } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, entry->getTypeInfo()))
                        vcommon = false;

                    ret->push(entry.release(), xsink);

                    printd(5, "QoreSquareBracketsOperatorNode::doSquareBrackets() i: %d: vc: %d vtype: '%s' " \
                        "et: '%s'\n", (int)(it.index()), (int)vcommon, QoreTypeInfo::getName(vtype),
                        QoreTypeInfo::getName(entry->getTypeInfo()));
                }

                guard.reset();
                ValueHolder rv(ret.release(), xsink);

                // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
                if (!vtype || vtype == anyTypeInfo) {
                    vtype = autoTypeInfo;
                }

                const QoreTypeInfo* ti = qore_get_complex_list_type(vtype);
                qore_list_private::get(*rv->get<QoreListNode>())->complexTypeInfo = ti;
                if (QoreTypeInfo::hasType(vtype)) {
                    QoreTypeInfo::acceptAssignment(ti, "<type folding>", *rv, xsink);
                }

                //printd(5, "QoreSquareBracketsOperatorNode::doSquareBrackets() vc: %d vtype: '%s' ti: '%s'\n",
                //  (int)vcommon, QoreTypeInfo::getName(vtype), QoreTypeInfo::getName(ti));

                return rv.release();
            }
            case NT_STRING: {
                SimpleRefHolder<QoreStringNode> ret(new QoreStringNode);
                // a short string can be held in the value itself, without a node
                const size_t string_size = QoreStringDataHelper(l).size();
                while (it.next()) {
                    if (checkStringIndexLimits(it.getValue().getAsBigInt(), it.index(), string_size, xsink)
                        || doString(ret, l, it.getValue(), false, string_index_char, negative_offsets, xsink)) {
                        return QoreValue();
                    }
                }
                return ret.release();
            }
            case NT_BINARY: {
                SimpleRefHolder<BinaryNode> bin(new BinaryNode);
                while (it.next()) {
                    if (doBinary(bin, l, it.getValue(), false, negative_offsets, xsink))
                        return QoreValue();
                }
                return bin.release();
            }
            // an element of a reference element is an element of the referenced value (qore#6662)
            case NT_REFERENCE:
                return qore_square_brackets_through_reference(l, r, list_ok, string_index_char, negative_offsets,
                    xsink);
            default:
                return QoreValue();
        }
    }

    // rhs not a list, handled as an integer offset
    int64 offset = r.getAsBigInt();
    switch (left_type) {
        case NT_LIST: {
            const QoreListNode* list = l.get<const QoreListNode>();
            int64 size;
            QoreValue rv;
            qore_list_private::get(*list)->getReferencedEntryAt(offset, negative_offsets, size, rv);
            return rv;
        }

        case NT_STRING: {
            QoreStringNodeValueHelper str(l);
            if (string_index_char) {
                return QoreValue::makeCharFromStringAt(**str, offset, xsink);
            }
            return str->substr(offset, 1, xsink);
        }

        case NT_BINARY: {
            const BinaryNode* b = l.get<const BinaryNode>();
            if (!normalizeIndex(offset, static_cast<int64>(b->size()), negative_offsets)) {
                return QoreValue();
            }
            return (int64)(((unsigned char*)b->getPtr())[offset]);
        }

        case NT_BUFFER: {
            const QoreBufferNode* b = l.get<const QoreBufferNode>();
            if (!normalizeIndex(offset, static_cast<int64>(b->size()), negative_offsets)) {
                return QoreValue();
            }
            return b->getReferencedEntry(static_cast<size_t>(offset), xsink);
        }

        // an element of a reference element is an element of the referenced value (qore#6662)
        case NT_REFERENCE:
            return qore_square_brackets_through_reference(l, r, list_ok, string_index_char, negative_offsets, xsink);
    }

    return QoreValue();
}

FunctionalOperatorInterface* QoreSquareBracketsOperatorNode::getFunctionalIteratorImpl(
        FunctionalValueType& value_type, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder lhs(left, xsink);
    if (*xsink)
        return nullptr;
    // a container read from a variable is borrowed; the index or the range bounds are evaluated after it and can
    // assign the variable another value (l[(l = x) ? 0 : 0]), which releases the only reference to the container
    // before it is read, so the operator holds a reference of its own to a borrowed container while the index needs
    // evaluation, as evalImpl() does (qore#6204); the iterator takes it over
    if (!lhs.isTemp() && right_needs_eval && lhs->needsRef()) {
        lhs.ensureReferencedValue();
    }
    // the container and the index are temporaries of the statement, which live until the statement ends, as in
    // evalImpl() and in the other execution modes (qore#5712); an iterator takes references of its own
    QoreStatementTempScope::holdReceiver(left, lhs, xsink);
    // the destructor of a value that the scope released for the same expression can raise an exception
    if (*xsink)
        return nullptr;

    // do not evaluate the RHS if the RHS is a list with ranges
    if (rhs_list_range) {
        qore_weak_loop_sequence(lhs);
        if (lhs->getType() == NT_LIST) {
            value_type = list;
            return new QoreFunctionalSquareBracketsComplexOperator(lhs, right.get<const QoreParseListNode>(),
                string_index_char, negative_offsets, semantic_policy.brokenListRange(), xsink);
        }
        // the elements of a reference element are elements of the referenced value, read once and iterated as the
        // list is (qore#6662)
        if (lhs->getType() == NT_REFERENCE) {
            ValueHolder value(qore_read_access_base(*lhs, xsink), xsink);
            if (*xsink) {
                return nullptr;
            }
            // a reference that the referenced lvalue holds is not read through again: no element is selected
            if (value->getType() == NT_REFERENCE) {
                value = QoreValue();
            }
            lhs.setValue(value.release(), true);
            qore_weak_loop_sequence(lhs);
            if (lhs->getType() == NT_LIST) {
                value_type = list;
                return new QoreFunctionalSquareBracketsComplexOperator(lhs, right.get<const QoreParseListNode>(),
                    string_index_char, negative_offsets, semantic_policy.brokenListRange(), xsink);
            }
        }
    } else {
        QoreOperandEvalHolder rhs(right, xsink);
        if (*xsink)
            return nullptr;
        return getIndexesIterator(lhs, rhs, string_index_char, negative_offsets, value_type, xsink);
    }

    ValueHolder res(doSquareBracketsListRange(*lhs, right.get<const QoreParseListNode>(), string_index_char,
        negative_offsets, semantic_policy.brokenListRange(), xsink), xsink);
    if (*xsink)
        return nullptr;
    return getResultIterator(res, value_type, xsink);
}

FunctionalOperatorInterface* QoreSquareBracketsOperatorNode::getIndexesIterator(ValueEvalRefHolder& lhs,
        ValueEvalRefHolder& rhs, bool string_index_char, bool negative_offsets, FunctionalValueType& value_type,
        ExceptionSink* xsink) {
    // we only support functional iteration when the lhd is a list and the rhs is a list; the rhs is evaluated
    // once (qore#5684)
    if (lhs->getType() == NT_LIST && rhs->getType() == NT_LIST) {
        qore_weak_loop_sequence(lhs);
        qore_weak_loop_sequence(rhs);
        value_type = list;
        return new QoreFunctionalSquareBracketsOperator(lhs, rhs, string_index_char, negative_offsets, xsink);
    }

    ValueHolder res(doSquareBrackets(*lhs, *rhs, true, string_index_char, negative_offsets, xsink), xsink);
    if (*xsink)
        return nullptr;
    return getResultIterator(res, value_type, xsink);
}

FunctionalOperatorInterface* QoreSquareBracketsOperatorNode::getResultIterator(ValueHolder& res,
        FunctionalValueType& value_type, ExceptionSink* xsink) {
    if (res->isNothing()) {
        value_type = nothing;
        return nullptr;
    } else if (res->getType() == NT_LIST) {
        value_type = list;
        return new QoreFunctionalListOperator(true, res.releaseAs<QoreListNode>(), xsink);
    } else if (res->getType() == NT_OBJECT) {
        // an element that is an iterator is iterated, as an iterator from any other source (qore#9904)
        return FunctionalOperatorInterface::getFunctionalIteratorForValue(value_type, *res, true, "[] operator", xsink);
    }
    value_type = single;
    return new QoreFunctionalSingleValueOperator(res.release(), xsink);
}

bool QoreFunctionalSquareBracketsOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if ((size_t)++offset == rightList->size())  // do a step in the top-level list
        return true;

    val.setValue(QoreSquareBracketsOperatorNode::doSquareBrackets(*leftValue, rightList->retrieveEntry(offset), false,
        string_index_char, negative_offsets, xsink), true);

    return false;
}

const QoreTypeInfo* QoreFunctionalSquareBracketsOperator::getValueTypeImpl() const {
    switch (leftValue->getType()) {
        // an index outside the list gives NOTHING, as in the list that the selectors give as a value (qore#5688)
        case NT_LIST: return get_or_nothing_type_check(leftValue->get<const QoreListNode>()->getValueTypeInfo());
        case NT_STRING: return string_index_char ? charTypeInfo : stringTypeInfo;
        case NT_BINARY: return binaryTypeInfo;
        case NT_BUFFER: return leftValue->get<const QoreBufferNode>()->getElementTypeInfo();
    }
    return nothingTypeInfo;
}

int QoreFunctionalSquareBracketsComplexOperator::startRange(const QoreRangeOperatorNode* range,
        ExceptionSink* xsink) {
    // the bounds are evaluated as the range operator evaluates them for doSquareBracketsListRange(): a bound that is
    // NOTHING raises RANGE-ERROR, the start before the end is evaluated
    ValueEvalOptimizedRefHolder lh(range->getLeft(), xsink);
    if (*xsink) {
        return -1;
    }
    if (lh->isNothing()) {
        xsink->raiseException("RANGE-ERROR", "the start expression of the range operator (..) evaluated to NOTHING");
        return -1;
    }
    int64 start = lh->getAsBigInt();
    ValueEvalOptimizedRefHolder rh(range->getRight(), xsink);
    if (*xsink) {
        return -1;
    }
    if (rh->isNothing()) {
        xsink->raiseException("RANGE-ERROR", "the end expression of the range operator (..) evaluated to NOTHING");
        return -1;
    }
    int64 stop = rh->getAsBigInt();
    // with negative offsets, a range with a negative bound selects the elements of its effective range in the
    // sequence, as when the list of selectors is evaluated as a value (qore#5688); otherwise each index of the range,
    // which includes both bounds, selects an element.  The indices are computed as they are used, without a list.
    rangeCheckCancel = false;
    if (negative_offsets && (start < 0 || stop < 0)) {
        int64 effective_start;
        int64 effective_stop;
        int64 seq_size;
        bool has_range = QoreSquareBracketsRangeOperatorNode::getEffectiveRange(*leftValue, effective_start,
            effective_stop, seq_size, QoreValue(start), QoreValue(stop),
            broken_list_range, negative_offsets, xsink);
        if (*xsink) {
            return -1;
        }
        if (!has_range) {
            return 0;
        }
        start = effective_start;
        stop = effective_stop;
        rangeCheckCancel = true;
        cancelCheck = 0;
    }
    inRange = true;
    rangeIndex = start;
    rangeStop = stop;
    rangeStep = start <= stop ? 1 : -1;
    return 0;
}

bool QoreFunctionalSquareBracketsComplexOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
        if (inRange) {
            if (rangeCheckCancel && ++cancelCheck % 100 == 0
                    && qore_check_cancel(xsink, "negative offset range selector")) {
                inRange = false;
                return false;
            }
            QoreValue index(rangeIndex);
            if (rangeIndex == rangeStop) {
                inRange = false;
            } else {
                rangeIndex += rangeStep;
            }
            val.setValue(QoreSquareBracketsOperatorNode::doSquareBrackets(*leftValue, index, false,
                string_index_char, negative_offsets, xsink), true);
            return false;
        }

        // do a step in the top-level list
        if ((size_t)++offset == rightParseList->size()) {
            return true;
        }

        // a range is evaluated when its position is reached, and its indices are given one at a time
        QoreValue n = rightParseList->get(offset);
        if (n.getType() == NT_OPERATOR) {
            if (auto* range = dynamic_cast<const QoreRangeOperatorNode*>(n.getInternalNode())) {
                if (startRange(range, xsink)) {
                    return false;
                }
                continue;
            }
        }

        ValueEvalOptimizedRefHolder rh(n, xsink);
        if (*xsink) {
            return false;
        }

        // set the value using the top-level index
        val.setValue(QoreSquareBracketsOperatorNode::doSquareBrackets(*leftValue, *rh, false, string_index_char,
            negative_offsets, xsink), true);
        return false;
    }
}

const QoreTypeInfo* QoreFunctionalSquareBracketsComplexOperator::getValueTypeImpl() const {
    switch (leftValue->getType()) {
        // an index outside the list gives NOTHING, as in the list that the selectors give as a value (qore#5688)
        case NT_LIST: return get_or_nothing_type_check(leftValue->get<const QoreListNode>()->getValueTypeInfo());
        case NT_STRING: return string_index_char ? charTypeInfo : stringTypeInfo;
        case NT_BINARY: return binaryTypeInfo;
        case NT_BUFFER: return leftValue->get<const QoreBufferNode>()->getElementTypeInfo();
    }
    return nothingTypeInfo;
}
