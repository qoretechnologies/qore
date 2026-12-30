/*
    QoreSpliceOperatorNode.cpp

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
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreStatementTemps.h"

#include <optional>

namespace {
class LexicalSpliceOperatorNode : public QoreSpliceOperatorNode {
public:
    using QoreSpliceOperatorNode::QoreSpliceOperatorNode;
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreSpliceOperatorNode* QoreSpliceOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue lvalue, QoreValue offset, QoreValue length, QoreValue replacement) {
    auto* node = policy.needsFilter()
        ? static_cast<QoreSpliceOperatorNode*>(new LexicalSpliceOperatorNode(loc, lvalue, offset, length, replacement))
        : new QoreSpliceOperatorNode(loc, lvalue, offset, length, replacement);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreSpliceOperatorNode_splice_str_storage("splice operator expression");
QoreString& QoreSpliceOperatorNode::splice_str = QoreSpliceOperatorNode_splice_str_storage.value;

// if del is true, then the returned QoreString * should be spliced, if false, then it must not be
QoreString *QoreSpliceOperatorNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
   del = false;
   return &splice_str;
}

int QoreSpliceOperatorNode::getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
   qore_string_private::get(str)->concatAsciiName(splice_str);
   return 0;
}

int QoreSpliceOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(!parse_context.typeInfo);
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    int err;
    QoreParseAnalysis lvalue_analysis;
    bool all_definitely_assigned = true;
    {
        // check lvalue expression
        QoreParseContextFlagHelper fh0(parse_context);
        fh0.setFlags(PF_FOR_ASSIGNMENT);
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(lvalue_exp, parse_context);
        lvalue_analysis = parse_context.analysis;
    }
    if (!lvalue_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        all_definitely_assigned = false;
    }
    const QoreTypeInfo* expTypeInfo = parse_context.typeInfo;

    if (!err) {
        if (checkLValue(lvalue_exp, parse_context.pflag)) {
            err = -1;
        } else {
            if (QoreTypeInfo::hasType(expTypeInfo)) {
                if (!QoreTypeInfo::parseAcceptsReturns(expTypeInfo, NT_LIST)
                    && !QoreTypeInfo::parseAcceptsReturns(expTypeInfo, NT_BINARY)
                    && !QoreTypeInfo::parseAcceptsReturns(expTypeInfo, NT_STRING)) {
                    QoreStringNode *desc = new QoreStringNode("the lvalue expression (1st position) with the " \
                        "'splice' operator is ");
                    QoreTypeInfo::getThisType(expTypeInfo, *desc);
                    desc->sprintf(", therefore this operation is invalid and would throw an exception at run-time; " \
                        "the 'splice' operator only operates on lists, strings, and binary objects");
                    qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
                } else {
                    returnTypeInfo = expTypeInfo;
                }
            }
        }
    }

    // check offset expression
    parse_context.typeInfo = nullptr;
    QoreParseAnalysis offset_analysis;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(offset_exp, parse_context) && !err) {
            err = -1;
        }
        offset_analysis = parse_context.analysis;
    }
    if (!offset_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        all_definitely_assigned = false;
    }
    if (!QoreTypeInfo::canConvertToScalar(parse_context.typeInfo)) {
        parse_context.typeInfo->doNonNumericWarning(loc, "the offset expression (2nd position) with the 'splice' " \
            "operator is ");
    }

    // check length expression, if any
    if (length_exp) {
        parse_context.typeInfo = nullptr;
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(length_exp, parse_context) && !err) {
            err = -1;
        }
        // No analysis capture needed for length; just restoring via helper.
        if (!QoreTypeInfo::canConvertToScalar(parse_context.typeInfo)) {
            expTypeInfo->doNonNumericWarning(loc, "the length expression (3nd position) with the 'splice' operator " \
                "is ");
        }
    }

    // check new value expression, if any
    if (new_exp) {
        parse_context.typeInfo = nullptr;
        QoreParseAnalysis new_value_analysis;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(new_exp, parse_context) && !err) {
                err = -1;
            }
            new_value_analysis = parse_context.analysis;
        }
        if (!new_value_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
            all_definitely_assigned = false;
        }
    }

    parse_context.typeInfo = returnTypeInfo;
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (all_definitely_assigned) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}

QoreValue QoreSpliceOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int QoreSpliceOperatorNode::spliceOn(LValueHelper& val, QoreValue converted,
        ValueEvalOptimizedRefHolder& eoffset, ValueEvalOptimizedRefHolder& elength, ValueEvalOptimizedRefHolder& exp,
        ReferenceHolder<QoreListNode>& holder, QoreValue& rv, ExceptionSink* xsink) const {
    if (!converted.isNothing()) [[unlikely]] {
        // the operand with the values that the last round converted (qore#9672)
        val.saveTemp(exp.takeReferencedValue());
        exp.setValue(converted, true);
    }

    // if value is not a list or string, throw exception
    qore_type_t vt = val.getType();

    if (vt == NT_NOTHING) {
        // see if the lvalue has a default type
        const QoreTypeInfo *typeInfo = val.getTypeInfo();
        if (typeInfo == softListTypeInfo || typeInfo == listTypeInfo || typeInfo == stringTypeInfo
            || typeInfo == softStringTypeInfo) {
            if (val.assign(QoreTypeInfo::getDefaultQoreValue(typeInfo)))
                return -1;
            vt = val.getType();
        }
    }

    if (vt != NT_LIST && vt != NT_WEAKREF_LIST && vt != NT_STRING && vt != NT_BINARY) {
        xsink->raiseException(*loc, "EXTRACT-ERROR", QoreValue(), "first (lvalue) argument to the extract "
            "operator is not a list, string, or binary object");
        return -1;
    }

    // the list changed: the lvalue's own list, or that of its weak reference, which the lvalue keeps (qore#7297)
    QoreListNode* vl = nullptr;
    if (vt == NT_LIST || vt == NT_WEAKREF_LIST) {
        // a weak reference to a list: the helper designates its list, which the probe of qore#7391 looks at
        // (qore#7297)
        if (vt == NT_WEAKREF_LIST && val.viewWeakContainer()) {
            return -1;
        }
        vl = val.getListForChange();
        if (!vl) {
            return -1;
        }
        // through a weak reference: a value removed or inserted that needs a scan starts the scan of the lvalue's
        // object (see LValueHelper::changedScannedValue())
        val.changedScannedValue(QoreValue(vl));
        if (new_exp) {
            val.changedScannedValue(*exp);
        }
        vt = NT_LIST;
    } else if (val.ensureUnique("<splice operator>")) {
        // a string enum lvalue refuses the plain string that the operation leaves (qore#6195)
        return -1;
    }

    // a list freed under a weak reference cannot be changed, as by the other changes (qore#7199)
    if (vt == NT_LIST && qore_list_private::get(*val.getValue().get<QoreListNode>())->checkValid(xsink)) {
        return -1;
    }

    size_t offset = (size_t)eoffset->getAsBigInt();

#ifdef DEBUG
    if (vt == NT_LIST) {
        printd(5, "op_splice() val: %p (size: " QLLD ") offset: " QLLD "\n", vl, (int64)(vl->size()),
            (int64)offset);
    }
    else if (vt == NT_STRING) {
        QoreStringNode *vs = val.getValue().get<QoreStringNode>();
        printd(5, "op_splice() val: %p (strlen: " QLLD ") offset: " QLLD "\n", vs, (int64)(vs->strlen()),
            (int64)offset);
    }
    else if (vt == NT_STRING) {
        QoreStringNode *vs = val.getValue().get<QoreStringNode>();
        printd(5, "op_splice() val: %p (strlen: " QLLD ") offset: " QLLD "\n", vs, (int64)(vs->strlen()),
            (int64)offset);
    }
#endif

    if (vt == NT_LIST) {
        if (!length_exp && !new_exp) {
            holder = vl->splice(offset);
        } else {
            size_t length = (size_t)elength->getAsBigInt();
            if (!new_exp) {
                holder = vl->splice(offset, length);
            } else {
                // the values inserted into a registered graph hold no container that a weak reference designates
                // (qore#8936); the copy is released by the helper after the locks
                QoreValue ins = *exp;
                if (val.needsRegisteredDetach()) [[unlikely]] {
                    QoreValue detached = ins.refSelf();
                    if (val.detachRegisteredStore(detached)) {
                        val.saveTemp(detached);
                        return -1;
                    }
                    val.saveTemp(detached);
                    ins = detached;
                }
                val.readInsertedList(ins);
                // an element type that can bind a reference: the values are checked with a probe before the list
                // is changed (qore#7391)
                std::optional<QoreReferenceBindProbe> probe;
                if (qore_list_private::get(*vl)->elementStoreNeedsProbe(ins, true)
                        || val.operandMayRunCode()) [[unlikely]] {
                    LexicalSemanticPolicy policy;
                    if constexpr (Lexical) {
                        policy = getSemanticPolicy();
                    }
                    val.enableBindRetry();
                    if (qore_container_store_probe(val, ins, true, Lexical ? &policy : nullptr, probe)) {
                        return -1;
                    }
                    // the values converted with no lock held can hold an object that the values given do not
                    val.changedScannedValue(ins);
                }
                if constexpr (Lexical) {
                    holder = qore_list_private::replace(*vl, offset, length, ins, false,
                        xsink, getSemanticPolicy());
                } else {
                    holder = qore_list_private::replace(*vl, offset, length, ins, false, xsink);
                }
                if (probe) [[unlikely]] {
                    probe.reset();
                }
            }
        }
        // the elements taken out of a list reached through a weak reference (qore#7373)
        if (holder) {
            val.removedValueThroughWeak(QoreValue(*holder));
        }
    } else if (vt == NT_STRING) {
        // note: safe; val.ensureUnique() above materializes any inline short string
        QoreStringNode *vs = val.getValue().get<QoreStringNode>();
        if (!length_exp && !new_exp)
            vs->splice(offset, xsink);
        else {
            size_t length = (size_t)elength->getAsBigInt();
            if (!new_exp)
                vs->splice(offset, length, xsink);
            else
                vs->splice(offset, length, *exp, xsink);
        }
    } else { // must be a binary
        BinaryNode* b = val.getValue().get<BinaryNode>();
        if (!length_exp && !new_exp)
            b->splice(offset, b->size());
        else {
            size_t length = (size_t)elength->getAsBigInt();
            if (!new_exp)
                b->splice(offset, length);
            else {
                qore_type_t t = exp->getType();
                if (t == NT_BINARY) {
                    const BinaryNode* b1 = exp->get<const BinaryNode>();
                    b->splice(offset, length, b1->getPtr(), b1->size());
                } else {
                    QoreStringNodeValueHelper sv(*exp);
                    if (!sv->strlen())
                        b->splice(offset, length);
                    else
                        b->splice(offset, length, sv->getBuffer(), sv->size());
                }
            }
        }
    }

    if (*xsink)
        return -1;

    // reference for return value
    if (ref_rv)
        rv = val.getReferencedValue();
    return 0;
}

template <bool Lexical>
QoreValue QoreSpliceOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    printd(5, "QoreSpliceOperatorNode::splice() lvalue_exp: %s, offset_exp: %s, length_exp: %s, new_exp: %s, " \
        "isEvent: %d\n", lvalue_exp.getTypeName(), offset_exp.getTypeName(), length_exp.getTypeName(),
        new_exp.getTypeName(), xsink->isEvent());

    // evaluate arguments
    // an operand read from a variable is borrowed, and the operands evaluated after it, and the access path of the
    // lvalue, can assign the variable (qore#8997)
    bool path_evaluated = lvalue_exp.getType() != NT_VARREF;
    ValueEvalOptimizedRefHolder eoffset(offset_exp, xsink);
    if (*xsink)
        return QoreValue();
    QoreBorrowedValuePin offset_pin(eoffset, path_evaluated || length_exp.needsEval() || new_exp.needsEval());

    ValueEvalOptimizedRefHolder elength(length_exp, xsink);
    if (*xsink)
        return QoreValue();
    QoreBorrowedValuePin length_pin(elength, path_evaluated || new_exp.needsEval());

    ValueEvalOptimizedRefHolder exp(new_exp, xsink);
    if (*xsink)
        return QoreValue();
    QoreBorrowedValuePin exp_pin(exp, path_evaluated);

    // ensure that any list elements removed are removed outside the LValueHelper lock
    ReferenceHolder<QoreListNode> holder(xsink);

    QoreValue rv;
    // the operation on the lvalue that the helper holds, inline on the normal path (spliceOn()); made again in a retry
    // of the store, with the operands evaluated once: a probe that records references makes the store again before
    // the list is changed (qore#7391)
    struct Op {
        const QoreSpliceOperatorNode* node;
        ValueEvalOptimizedRefHolder& eoffset;
        ValueEvalOptimizedRefHolder& elength;
        ValueEvalOptimizedRefHolder& exp;
        ReferenceHolder<QoreListNode>& holder;
        QoreValue& rv;
        ExceptionSink* xsink;
        QORE_INTERN_ALWAYS_INLINE int operator()(LValueHelper& h, QoreValue converted) {
            return node->spliceOn<Lexical>(h, converted, eoffset, elength, exp, holder, rv, xsink);
        }
    } op{this, eoffset, elength, exp, holder, rv, xsink};

    // the first run of the operation and an lvalue path whose keys are evaluated first are handled out of line
    // (qore#7391)
    if (store_mode.get() != QoreStorePathMode::Known) [[unlikely]] {
        qore_ast_store_slow(store_mode, lvalue_exp, xsink, false, op);
    } else {
        qore_ast_store<false>(lvalue_exp, xsink, false, nullptr, op);
    }
    return rv;
}
