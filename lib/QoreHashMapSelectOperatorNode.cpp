/*
    QoreHashMapSelectOperatorNode.cpp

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
#include "qore/intern/StatementBlock.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/qore_string_private.h"

#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreHashKeyHelper.h"

namespace {
class LexicalHashMapSelectOperatorNode : public QoreHashMapSelectOperatorNode {
public:
    using QoreHashMapSelectOperatorNode::QoreHashMapSelectOperatorNode;
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreHashMapSelectOperatorNode* QoreHashMapSelectOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue p0, QoreValue p1, QoreValue p2, QoreValue p3) {
    auto* node = policy.needsFilter()
        ? static_cast<QoreHashMapSelectOperatorNode*>(new LexicalHashMapSelectOperatorNode(loc, p0, p1, p2, p3))
        : new QoreHashMapSelectOperatorNode(loc, p0, p1, p2, p3);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreHashMapSelectOperatorNode_map_str_storage("map operator expression");
QoreString& QoreHashMapSelectOperatorNode::map_str = QoreHashMapSelectOperatorNode_map_str_storage.value;

// if del is true, then the returned QoreString * should be mapd, if false, then it must not be
QoreString *QoreHashMapSelectOperatorNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = false;
    return &map_str;
}

int QoreHashMapSelectOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    qore_string_private::get(str)->concatAsciiName(map_str);
    return 0;
}

int QoreHashMapSelectOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    // check iterator expression
    QoreParseAnalysis iterator_analysis;
    QoreParseAnalysis key_analysis;
    QoreParseAnalysis value_analysis;
    QoreParseAnalysis select_analysis;
    int err = 0;
    // Preserve the assignment/lvalue hint for final return-type narrowing only.
    // The hint is a full hash type and must not leak into the key, value, or
    // select subexpressions; otherwise nested hashes in the mapped value can be
    // parsed as if their members had the outer hash's value type.
    const QoreTypeInfo* expected_hint = parse_context.expected_type_info;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        parse_context.expected_type_info = nullptr;
        err = parse_init_value(e[2], parse_context);
        iterator_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* iteratorTypeInfo = parse_context.typeInfo;

    const QoreTypeInfo* expTypeInfo2;
    {
        // set implicit argv arg type
        const QoreTypeInfo* implicitArgType =
            QoreTypeInfo::getImplicitArgTypeForIterator(e[2], iteratorTypeInfo);

        ParseImplicitArgTypeHelper pia(implicitArgType);
        // the code runs for each element with the element's index as $# (qore#5690)
        QoreParseContextFlagHelper element_flag(parse_context);
        element_flag.setFlags(PF_IMPLICIT_ELEMENT);
        // a $# in the code reads the index of this operator, not that of the code around it (qore#7270)
        QoreParseImplicitElementScope element_scope(parse_context);

        // check key expression
        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(e[0], parse_context) && !err) {
                err = -1;
            }
            key_analysis = parse_context.analysis;
        }
        // check value expression2
        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(e[1], parse_context) && !err) {
                err = -1;
            }
            value_analysis = parse_context.analysis;
        }
        // the values in the result are those of run-time values: a date has no subtype then (issue #5722)
        expTypeInfo2 = QoreTypeInfo::getRuntimeValueType(parse_context.typeInfo);
        // check select expression
        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(e[3], parse_context) && !err) {
                err = -1;
            }
            // qore#6288: see elementScope()
            qore_parse_decide_element_scopes(this, decideElementScopes);
            select_analysis = parse_context.analysis;
        }
    }

    // a list or an iterator gives a hash also if no element is selected; a single value that is not gives no value
    bool can_drop = !QoreTypeInfo::isType(iteratorTypeInfo, NT_LIST);
    if (can_drop) {
        const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(iteratorTypeInfo);
        can_drop = !qc || !qore_class_private::parseCheckCompatibleClass(qc, QC_ABSTRACTITERATOR);
    }
    parse_context.typeInfo = QoreHashMapOperatorNode::setReturnTypeInfo(returnTypeInfo, expTypeInfo2,
        iteratorTypeInfo, expected_hint, can_drop);
    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (iterator_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && key_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && value_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && select_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    // an inferred type (ParseNode::hasInferredType()) is no fact about the values: they are stored as they are and
    // decide the type of the result, as for an expression without a declared type
    if (valueHasInferredType(e[1])) {
        QoreHashMapOperatorNode::setReturnTypeInfo(returnTypeInfo, nullptr, iteratorTypeInfo, expected_hint, can_drop);
    }
    if (qore_type_contains_type_parameter(returnTypeInfo)) {
        // the result of a hash map in a generic callable has the type argument of the call in place of the type
        // parameter; other hash maps keep their code path (issue #5988)
        ParseNodeReplaceHolder holder(this, val);
        QoreHashMapSelectOperatorNode* generic_map = getSemanticPolicy().needsFilter()
            ? static_cast<QoreHashMapSelectOperatorNode*>(new QoreGenericHashMapSelectOperatorNode<true>(*this))
            : new QoreGenericHashMapSelectOperatorNode<false>(*this);
        generic_map->setParseAnalysis(parse_context.analysis);
        // the node that runs is decided again when the parse ends, as this one would have been (qore#6288)
        qore_parse_decide_element_scopes(generic_map, decideElementScopes);
        val = generic_map;
    }
    return err;
}

QoreHashNode* QoreHashMapSelectOperatorNode::getNewHash() const {
    const QoreTypeInfo* typeInfo = QoreTypeInfo::getUniqueReturnComplexHash(returnTypeInfo);
    return new QoreHashNode(typeInfo ? typeInfo : autoTypeInfo);
}

QoreHashNode* QoreHashMapSelectOperatorNode::getNewGenericHash() const {
    const QoreTypeInfo* typeInfo = QoreTypeInfo::getUniqueReturnComplexHash(
        qore_substitute_type_params_if_needed(returnTypeInfo));
    return new QoreHashNode(typeInfo ? typeInfo : autoTypeInfo);
}

QoreValue QoreHashMapSelectOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

template <bool Lexical, bool Generic>
QoreValue QoreHashMapSelectOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    ValueEvalOptimizedRefHolder arg_lst(e[2], xsink);
    if (*xsink || arg_lst->isNothing())
        return QoreValue();
    // a list or an iterator object read from a variable is borrowed, and the code of an element can assign the
    // variable, which would free the list or the iterator being iterated: it gets a reference of its own, as the map
    // operator takes one; a single value is taken with a reference anyway (qore#8997)
    arg_lst.ensureReferencedValue();

    // try to find a common value type, if any
    bool vcommon = false;
    const QoreTypeInfo* valueType = nullptr;
    // the result hash keeps the declarations that the value type names: with the value that the type was read from
    // until a later one replaces it (issue #6419)

    qore_type_t arglst_type = arg_lst->getType();
    assert(arglst_type != NT_NOTHING);
    ReferenceHolder<QoreHashNode> ret_val(ref_rv ? (Generic ? getNewGenericHash() : getNewHash()) : nullptr, xsink);
    if (Generic && *ret_val && qore_check_new_container_type(ret_val->getValueTypeInfo(), "hash", xsink)) {
        return QoreValue();
    }
    if (NT_LIST != arglst_type) { // Single value
        // check if it's an AbstractIterator object
        if (NT_OBJECT == arglst_type) {
            AbstractIteratorHelper h(xsink, "hmap operator select",
                                    const_cast<QoreObject*>(arg_lst->get<const QoreObject>()));
            if (*xsink)
                return QoreValue();

            if (h)
                return mapIterator<Lexical, Generic>(h, xsink); // TODO!!
            // passed iterator
        }

        // check if value can be mapped
        // a single value is the operator's only element: $# is 0, as for a list of one element (qore#5690)
        ImplicitElementHelper eh(0);
        SingleArgvContextHelper argv_helper(arg_lst.takeReferencedValue(), xsink);
        QoreScopedEvalHolder result(e[3], elementScope(3), xsink);
        if (*xsink || !(Lexical ? semantic_policy.getAsBool(*result) : LexicalSemanticPolicy::getAsBoolDefault(*result)))
            return QoreValue();

        // the temporaries of an element are released when its value has been computed (qore#6288)
        QoreScopedEvalHolder arg_key(e[0], elementScope(0), xsink);
        if (*xsink)
            return QoreValue();
        // a key read from a variable is borrowed, and the value can assign the variable (qore#8997)
        QoreBorrowedValuePin key_pin(arg_key, e[1].needsEval());

        QoreScopedEvalHolder arg_val(e[1], elementScope(1), xsink);
        if (*xsink)
            return QoreValue();

        // we have to convert to a string in the default encoding to use a hash key
        QoreHashKeyHelper str_util(*arg_key, xsink);
        if (*xsink)
            return QoreValue();

        if (ref_rv) {
            // the type is that of the value stored: storing the value can convert it
            QoreValue stored;
            if (qore_hash_private::setMappedKeyValue<Lexical>(**ret_val, str_util.c_str(),
                    arg_val.takeReferencedValue(), vcommon ? valueType : nullptr, stored, xsink,
                    getSemanticPolicy()) || *xsink) {
                return QoreValue();
            }
            const QoreTypeInfo* vtype = stored.getTypeInfo();
            printd(5, "QoreHashMapSelectOperatorNode::evalImpl() (v) vcommon: %d vtype: %p '%s' valueType: %p '%s'\n",
                vcommon, vtype, QoreTypeInfo::getName(vtype), valueType, QoreTypeInfo::getName(valueType));

            if (vtype && vtype != anyTypeInfo) {
                valueType = vtype;
                qore_hash_private::get(**ret_val)->startCommonType(stored, valueType);
                vcommon = true;
            }
        }
    } else { // List of values
        QoreWeakReadSnapshot<QoreListNode, qore_list_private> snapshot(arg_lst->get<const QoreListNode>(), xsink);
        ConstListIterator li(*snapshot);
        QoreElementCancelCheck cancel;
        while (true) {
            if (cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
                return QoreValue();
            }
            if (!li.next()) {
                break;
            }
            // set offset in thread-local data for "$#"
            ImplicitElementHelper eh(li.index());
            SingleArgvContextHelper argv_helper(li.getReferencedValue(), xsink);

            QoreScopedEvalHolder result(e[3], elementScope(3), xsink);
            if (*xsink)
                return QoreValue();

            if (!(Lexical ? semantic_policy.getAsBool(*result) : LexicalSemanticPolicy::getAsBoolDefault(*result)))
                continue;

            {
                // the temporaries of an element's key, value and predicate are released when each is evaluated (qore#6288)
                QoreScopedEvalHolder ekey(e[0], elementScope(0), xsink);
                if (*xsink)
                    return QoreValue();
                // a key read from a variable is borrowed, and the value can assign the variable (qore#8997)
                QoreBorrowedValuePin key_pin(ekey, e[1].needsEval());

                // we have to convert to a string in the default encoding to use a hash key
                QoreHashKeyHelper key(*ekey, xsink);
                if (*xsink)
                    return QoreValue();

                QoreScopedEvalHolder val(e[1], elementScope(1), xsink);
                if (*xsink)
                    return QoreValue();

                if (ref_rv) {
                    // the type is that of the value stored: storing the value can convert it
                    QoreValue stored;
                    if (qore_hash_private::setMappedKeyValue<Lexical>(**ret_val, key.c_str(),
                            val.takeReferencedValue(), vcommon ? valueType : nullptr, stored, xsink,
                            getSemanticPolicy()) || *xsink) {
                        return QoreValue();
                    }
                    const QoreTypeInfo* vtype = stored.getTypeInfo();
                    printd(5, "QoreHashMapSelectOperatorNode::evalImpl() i: %d vcommon: %d vtype: %p '%s' " \
                        "valueType: %p '%s'\n", (int)(li.index()), vcommon, vtype, QoreTypeInfo::getName(vtype), valueType,
                        QoreTypeInfo::getName(valueType));
                    if (!li.index()) {
                        if (vtype && vtype != anyTypeInfo) {
                            valueType = vtype;
                            qore_hash_private::get(**ret_val)->startCommonType(stored, valueType);
                            vcommon = true;
                        }
                    } else if (vcommon) {
                        vcommon = qore_hash_private::get(**ret_val)->matchCommonType(valueType, vtype);
                    }
                }
            }
            // if there is an exception dereferencing one of the evaluted nodes above, then exit the loop
            if (*xsink)
                return QoreValue();
        }
    }
    if (*xsink || !ref_rv)
        return QoreValue();

    //printd(5, "QoreHashMapSelectOperatorNode::mapIterator() vcommon: %d valueType: %p '%s'\n", vcommon, valueType,
    //  QoreTypeInfo::getName(valueType));
    if (ref_rv && vcommon) {
        qore_hash_private::get(**ret_val)->complexTypeInfo = qore_get_complex_hash_type(valueType);
        qore_hash_private::get(**ret_val)->unpinCommonType();
    }

    return ret_val.release();
}

template <bool Lexical, bool Generic>
QoreValue QoreHashMapSelectOperatorNode::mapIterator(AbstractIteratorHelper& h, ExceptionSink* xsink) const {
    ReferenceHolder<QoreHashNode> rv(ref_rv ? (Generic ? getNewGenericHash() : getNewHash()) : nullptr, xsink);
    if (Generic && *rv && qore_check_new_container_type(rv->getValueTypeInfo(), "hash", xsink)) {
        return QoreValue();
    }

    // try to find a common value type, if any
    bool vcommon = false;
    const QoreTypeInfo* valueType = nullptr;
    // the result hash keeps the declarations that the value type names: with the value that the type was read from
    // until a later one replaces it (issue #6419)

    size_t i = 0;
    QoreElementCancelCheck cancel;
    // set offset in thread-local data for "$#"
    while (true) {
        if (cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
            return QoreValue();
        }
        bool has_next = h.next(xsink);
        if (*xsink)
            return QoreValue();
        if (!has_next)
            break;

        ImplicitElementHelper eh(i++);

        ValueHolder iv(h.getValue(xsink), xsink);
        if (*xsink)
            return QoreValue();

        // check if value can be mapped
        SingleArgvContextHelper argv_helper(iv.release(), xsink);

        QoreScopedEvalHolder result(e[3], elementScope(3), xsink);
        if (*xsink)
            return QoreValue();

        if (!(Lexical ? semantic_policy.getAsBool(*result) : LexicalSemanticPolicy::getAsBoolDefault(*result)))
            continue;

        {
            // the temporaries of an element's key, value and predicate are released when each is evaluated (qore#6288)
            QoreScopedEvalHolder ekey(e[0], elementScope(0), xsink);
            if (*xsink)
                return QoreValue();

            // a key borrowed from a variable is pinned while the value is evaluated, which can assign the variable
            QoreBorrowedValuePin key_pin(ekey, e[1].needsEval());

            // we have to convert to a string in the default encoding to use a hash key
            QoreHashKeyHelper key(*ekey, xsink);
            if (*xsink)
                return QoreValue();

            QoreScopedEvalHolder val(e[1], elementScope(1), xsink);
            if (*xsink)
                return QoreValue();

            if (ref_rv) {
                // the type is that of the value stored: storing the value can convert it
                QoreValue stored;
                if (qore_hash_private::setMappedKeyValue<Lexical>(**rv, key.c_str(),
                        val.takeReferencedValue(), vcommon ? valueType : nullptr, stored, xsink,
                        getSemanticPolicy()) || *xsink) {
                    return QoreValue();
                }
                const QoreTypeInfo* vtype = stored.getTypeInfo();
                printd(5, "QoreHashMapSelectOperatorNode::mapIterator() i: %d vcommon: %d vtype: %p '%s' " \
                    "valueType: %p '%s'\n", (int)i, vcommon, vtype, QoreTypeInfo::getName(vtype), valueType,
                    QoreTypeInfo::getName(valueType));
                if (i == 1) {
                    if (vtype && vtype != anyTypeInfo) {
                        valueType = vtype;
                        qore_hash_private::get(**rv)->startCommonType(stored, valueType);
                        vcommon = true;
                    }
                } else if (vcommon) {
                    vcommon = qore_hash_private::get(**rv)->matchCommonType(valueType, vtype);
                }
            }
        }
        // if there is an exception dereferencing one of the evaluted nodes above, then exit the loop
        if (*xsink)
            return QoreValue();
    }

    //printd(5, "QoreHashMapSelectOperatorNode::mapIterator() vcommon: %d valueType: %p '%s'\n", vcommon, valueType,
    //  QoreTypeInfo::getName(valueType));
    if (ref_rv && vcommon) {
        qore_hash_private::get(**rv)->complexTypeInfo = qore_get_complex_hash_type(valueType);
        qore_hash_private::get(**rv)->unpinCommonType();
    }

    return rv.release();
}

template <bool Lexical>
QoreGenericHashMapSelectOperatorNode<Lexical>::QoreGenericHashMapSelectOperatorNode(QoreHashMapSelectOperatorNode& old)
        : QoreHashMapSelectOperatorNode(old) {
    // the operands belong to this operator now
    old.e[0] = QoreValue();
    old.e[1] = QoreValue();
    old.e[2] = QoreValue();
    old.e[3] = QoreValue();
}

template <bool Lexical>
QoreGenericHashMapSelectOperatorNode<Lexical>::QoreGenericHashMapSelectOperatorNode(const QoreProgramLocation* loc,
        QoreValue p0, QoreValue p1, QoreValue p2, QoreValue p3)
        : QoreHashMapSelectOperatorNode(loc, p0, p1, p2, p3) {
}

template <bool Lexical>
QoreValue QoreGenericHashMapSelectOperatorNode<Lexical>::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<Lexical, true>(needs_deref, xsink);
}

template <bool Lexical>
QoreHashMapSelectOperatorNode* QoreGenericHashMapSelectOperatorNode<Lexical>::createBackgroundCopy(QoreValue p0,
        QoreValue p1, QoreValue p2, QoreValue p3) const {
    // a background expression keeps the class of the operator, generic and lexical
    QoreGenericHashMapSelectOperatorNode* node = new QoreGenericHashMapSelectOperatorNode(loc, p0, p1, p2, p3);
    ParseNode::bindSemanticPolicy(QoreValue(node), getSemanticPolicy());
    return node;
}

template class QoreGenericHashMapSelectOperatorNode<false>;
template class QoreGenericHashMapSelectOperatorNode<true>;

void QoreHashMapSelectOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreHashMapSelectOperatorNode* self = static_cast<QoreHashMapSelectOperatorNode*>(op);
    uint8_t v = 0;
    if (qore_expr_may_create_observable_temp(self->e[0])) {
        v |= 1u << 0;
    }
    if (qore_expr_may_create_observable_temp(self->e[1])) {
        v |= 1u << 1;
    }
    if (qore_expr_may_create_observable_temp(self->e[3])) {
        v |= 1u << 3;
    }
    self->element_scopes.set(v);
}
