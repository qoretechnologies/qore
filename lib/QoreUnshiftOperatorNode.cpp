/*
    QoreUnshiftOperatorNode.cpp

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
#include "qore/intern/QoreProgramObjectLockOps.h"

#include <optional>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreUnshiftOperatorNode_unshift_str_storage("unshift operator expression");
QoreString& QoreUnshiftOperatorNode::unshift_str = QoreUnshiftOperatorNode_unshift_str_storage.value;

int QoreUnshiftOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    int err;
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    {
        QoreParseContextFlagHelper fh(parse_context);
        fh.setFlags(PF_FOR_ASSIGNMENT);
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

    if (left) {
        if (!err && checkLValue(left, parse_context.pflag)) {
            err = -1;
        }

        if (!QoreTypeInfo::parseAcceptsReturns(leftTypeInfo, NT_LIST)) {
            // only raise a parse exception if parse exceptions are enabled
            if (qore_program_ops(getProgram()).getParseExceptionSink()) {
                QoreStringNode* edesc = new QoreStringNode("the lvalue expression with the ");
                edesc->sprintf("'%s' operator is ", getTypeName());
                QoreTypeInfo::getThisType(leftTypeInfo, *edesc);
                edesc->sprintf(" therefore this operation is invalid and would throw an exception at run-time; the " \
                    "'%s' operator can only operate on lists", getTypeName());
                qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", edesc);
            }
            if (!err) {
                err = -1;
            }
        } else {
            returnTypeInfo = autoListTypeInfo;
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
    if (left_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && right_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    if (!err && getSemanticPolicy().needsFilter()) {
        const QoreTypeInfo* result_type = returnTypeInfo;
        QoreUnshiftOperatorNode* replacement;
        if (dynamic_cast<QorePushOperatorNode*>(this)) {
            replacement = static_cast<QoreUnshiftOperatorNode*>(makeSpecialization<LexicalQorePushOperatorNode>());
        } else {
            replacement = static_cast<QoreUnshiftOperatorNode*>(makeSpecialization<LexicalQoreUnshiftOperatorNode>());
        }
        replacement->returnTypeInfo = result_type;
        replacement->setParseAnalysis(parse_context.analysis);
        val = replacement;
    }
    return err;
}

QoreValue QoreUnshiftOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<false>(needs_deref, xsink);
}

QoreValue QoreUnshiftOperatorNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int QoreUnshiftOperatorNode::unshiftOn(LValueHelper& val, QoreValue converted,
        QoreMutationOperandHolder& res, QoreValue& rv, ExceptionSink* xsink) const {
    if (!converted.isNothing()) [[unlikely]] {
        // the operand with the values that the last round converted (qore#9672)
        val.saveTemp(res.takeReferencedValue());
        res.setValue(converted, true);
    }

    // an element type that can bind a reference: the value is checked with a probe before anything is changed,
    // also before an lvalue with no value is assigned the list that the operation makes for it; the store is
    // made again if the probe records references (qore#7391)
    // a weak reference to a list: the helper designates its list before the probe of qore#7391 looks at it
    // (qore#7297)
    if (val.getType() == NT_WEAKREF_LIST && val.viewWeakContainer()) {
        return -1;
    }
    std::optional<QoreReferenceBindProbe> probe;
    // the value, or the one that it was converted to with no lock held (qore#9670)
    QoreValue operand = *res;
    {
        qore_type_t vt = val.getType();
        if ((vt == NT_LIST && qore_list_private::get(*val.getValue().get<const QoreListNode>())
                    ->elementStoreNeedsProbe(*res, false))
                || (vt == NT_NOTHING && qore_list_push_nothing_needs_probe(val, *res))
                || val.operandMayRunCode()) [[unlikely]] {
            LexicalSemanticPolicy policy;
            if constexpr (Lexical) {
                policy = getSemanticPolicy();
            }
            val.enableBindRetry();
            if (qore_container_store_probe(val, operand, false, Lexical ? &policy : nullptr, probe)) {
                return -1;
            }
        }
    }

    // assign to a blank list if the lvalue has no value yet but is typed as a list or a softlist
    if (val.getType() == NT_NOTHING) {
        const QoreTypeInfo* vti = val.getTypeInfo();
        if (QoreTypeInfo::parseAcceptsReturns(vti, NT_LIST)) {
            // issue #3317: if the lvar can be a list, assign the current runtime type based on the declared
            // complex list type
            const QoreTypeInfo* lti = vti == autoTypeInfo
                ? autoTypeInfo
                : QoreTypeInfo::getReturnComplexListOrNothing(vti);
            if (val.assign(new QoreListNode(lti))) {
                assert(*xsink);
                return -1;
            }
        } else if (QoreTypeInfo::isRefused(vti)) {
            return qore_raise_type_limit_error(xsink, "use an lvalue as a", "list", vti);
        }
    }

    // value is not a list, so throw exception
    if (!val.holdsList()) {
        // no need to check for PO_STRICT_ARGS; this exception was always thrown
        xsink->raiseException(*loc, "UNSHIFT-ERROR", QoreValue(), "the lvalue argument to unshift is type "
            "\"%s\"; expecting \"list\"", val.getTypeName());
        return -1;
    }

    // a weak reference to a list: its list is changed, and the lvalue keeps the weak reference (qore#7297)
    QoreListNode* l = val.getListForChange();
    if (!l) {
        return -1;
    }
    val.changedScannedValue(operand);

    // a value added to a registered graph holds no container that a weak reference designates (qore#8936)
    QoreValue added = operand.rawBits() == res->rawBits() ? res.takeReferencedValue() : operand.refSelf();
    if (val.needsRegisteredDetach() && val.detachRegisteredStore(added)) [[unlikely]] {
        // released after the locks: it can be the last reference of a container that holds an object
        val.saveTemp(added);
        return -1;
    }
    // the value is taken by the operation, also when it refuses it
    if constexpr (Lexical) {
        qore_list_private::insert(*l, added, xsink, getSemanticPolicy());
    } else {
        qore_list_private::insertCanonical(*l, added, xsink);
    }
    if (probe) [[unlikely]] {
        probe.reset();
    }

    // reference for return value
    if (ref_rv) {
        rv = l->refSelf();
    }
    return 0;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreUnshiftOperatorNode::evalImplInternal(bool& needs_deref, ExceptionSink* xsink) const {
    // the operand is a statement of its own where the other execution modes evaluate it so
    QoreMutationOperandHolder res(left, right, false, xsink);
    if (*xsink)
        return QoreValue();
    // the operand is referenced before the lvalue is taken: if it is the lvalue's own value, the lvalue's list is then
    // copied before it is changed, so the value added is the one that the operand had, not the changed list
    // (qore#7622)
    res.ensureReferencedValue();

    // the operand is referenced before the lvalue is taken: if it is the lvalue's own value, the lvalue's list is then
    // copied before it is changed, so the value added is the one that the operand had, not the changed list
    res.ensureReferencedValue();

    QoreValue rv;
    // the operation on the lvalue that the helper holds, inline on the normal path (unshiftOn()); made again in a
    // retry of the store, which takes the operand again: a probe that records references makes the store again before
    // the operation takes it (qore#7391)
    struct Op {
        const QoreUnshiftOperatorNode* node;
        QoreMutationOperandHolder& res;
        QoreValue& rv;
        ExceptionSink* xsink;
        QORE_INTERN_ALWAYS_INLINE int operator()(LValueHelper& h, QoreValue converted) {
            return node->unshiftOn<Lexical>(h, converted, res, rv, xsink);
        }
    } op{this, res, rv, xsink};

    // the first run of the operation and an lvalue path whose keys are evaluated first are handled out of line
    // (qore#7391)
    if (store_mode.get() != QoreStorePathMode::Known) [[unlikely]] {
        qore_ast_store_slow(store_mode, left, xsink, false, op);
    } else {
        qore_ast_store<false>(left, xsink, false, nullptr, op);
    }
    return rv;
}
