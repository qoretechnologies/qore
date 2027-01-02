/*
    QoreHashMapOperatorNode.cpp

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
class LexicalHashMapOperatorNode : public QoreHashMapOperatorNode {
public:
    using QoreHashMapOperatorNode::QoreHashMapOperatorNode;
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreHashMapOperatorNode* QoreHashMapOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue p0, QoreValue p1, QoreValue p2) {
    auto* node = policy.needsFilter()
        ? static_cast<QoreHashMapOperatorNode*>(new LexicalHashMapOperatorNode(loc, p0, p1, p2))
        : new QoreHashMapOperatorNode(loc, p0, p1, p2);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreHashMapOperatorNode_map_str_storage("map operator expression");
QoreString& QoreHashMapOperatorNode::map_str = QoreHashMapOperatorNode_map_str_storage.value;

// if del is true, then the returned QoreString * should be mapd, if false, then it must not be
QoreString* QoreHashMapOperatorNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = false;
    return &map_str;
}

int QoreHashMapOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    qore_string_private::get(str)->concatAsciiName(map_str);
    return 0;
}

const QoreTypeInfo* QoreHashMapOperatorNode::setReturnTypeInfo(const QoreTypeInfo*& returnTypeInfo,
        const QoreTypeInfo* expTypeInfo2, const QoreTypeInfo* iteratorTypeInfo,
        const QoreTypeInfo* expectedTypeInfo, bool can_drop) {
    const QoreTypeInfo* typeInfo;

    // this operator returns no value if the iterator expression has no value
    bool or_nothing = can_drop || QoreTypeInfo::parseReturns(iteratorTypeInfo, NT_NOTHING) != QTI_NOT_EQUAL;
    if (QoreTypeInfo::hasType(expTypeInfo2)) {
        returnTypeInfo = qore_get_complex_hash_type(expTypeInfo2);

        if (or_nothing) {
            typeInfo = qore_get_complex_hash_or_nothing_type(expTypeInfo2);
        } else
            typeInfo = returnTypeInfo;
    } else if (expectedTypeInfo
            && QoreTypeInfo::getComplexHashValueType(expectedTypeInfo)) {
        // The body value expression's own inference landed on auto
        // (common when the iterator's getValue returns auto — e.g.
        // AbstractIterator-typed sources).  When the caller supplied
        // an lvalue hint like `hash<string, softint>` or its
        // `*hash<...>` or-nothing form, use its value type to narrow
        // the map's return type.  `getComplexHashValueType` peels
        // the or-nothing wrapper; `getUniqueReturnComplexHash`
        // wouldn't (it requires `return_vec.size() == 1`).  Runtime
        // softening (acceptInputKey on store) handles per-value
        // coercion.  See design/parser-lvalue-type-propagation.md.
        const QoreTypeInfo* hv = QoreTypeInfo::getComplexHashValueType(expectedTypeInfo);
        returnTypeInfo = qore_get_complex_hash_type(hv);
        typeInfo = or_nothing ? qore_get_complex_hash_or_nothing_type(hv) : returnTypeInfo;
    } else {
        returnTypeInfo = hashTypeInfo;
        // this operator returns no value if the iterator expression has no value
        typeInfo = or_nothing ? hashOrNothingTypeInfo : hashTypeInfo;
    }

    //printd(5, "QoreHashMapOperatorNode::setReturnTypeInfoe: '%s' t: '%s' r: '%s'\n",
    //  QoreTypeInfo::getName(expTypeInfo2), QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(returnTypeInfo));

    return typeInfo;
}

int QoreHashMapOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    // Snapshot the lvalue hint (if any) so we can pass it to
    // setReturnTypeInfo below.  The hint is cleared before each
    // sub-expression parse (typeInfo/expected_type_info are both
    // per-parse_init_value outputs/inputs) so we save it first.
    const QoreTypeInfo* expected_hint = parse_context.expected_type_info;

    // check iterator expression — no hint: the iterator's type is
    // whatever the source produces, independent of the lvalue.
    parse_context.expected_type_info = nullptr;
    int err = parse_init_value(e[2], parse_context);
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

        // check key expression — no hint propagation; keys are almost
        // always strings and the hash-literal's own key coercion
        // handles runtime softening.
        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = nullptr;
        if (parse_init_value(e[0], parse_context) && !err) {
            err = -1;
        }
        // check value expression — no downward propagation of the
        // full hash hint into the body (the body's type needs to be
        // its own inference).  The hint instead kicks in at
        // setReturnTypeInfo to narrow when the body landed on auto.
        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = nullptr;
        if (parse_init_value(e[1], parse_context) && !err) {
            err = -1;
        }
        // qore#6288: see elementScope()
        qore_parse_decide_element_scopes(this, decideElementScopes);
        // the values in the result are those of run-time values: a date has no subtype then (issue #5722)
        expTypeInfo2 = QoreTypeInfo::getRuntimeValueType(parse_context.typeInfo);
    }

    parse_context.typeInfo = setReturnTypeInfo(returnTypeInfo, expTypeInfo2,
        iteratorTypeInfo, expected_hint);
    // the analysis left by the value expression describes the values, not the hash
    qore_set_result_parse_analysis(parse_context, parse_context.typeInfo);
    // an inferred type (ParseNode::hasInferredType()) is no fact about the values: they are stored as they are and
    // decide the type of the result, as for an expression without a declared type
    if (valueHasInferredType(e[1])) {
        setReturnTypeInfo(returnTypeInfo, nullptr, iteratorTypeInfo, expected_hint);
    }
    if (qore_type_contains_type_parameter(returnTypeInfo)) {
        // the result of a hash map in a generic callable has the type argument of the call in place of the type
        // parameter; other hash maps keep their code path (issue #5988)
        ParseNodeReplaceHolder holder(this, val);
        QoreHashMapOperatorNode* generic_map = getSemanticPolicy().needsFilter()
            ? static_cast<QoreHashMapOperatorNode*>(new QoreGenericHashMapOperatorNode<true>(*this))
            : new QoreGenericHashMapOperatorNode<false>(*this);
        generic_map->setParseAnalysis(parse_context.analysis);
        // the node that runs is decided again when the parse ends, as this one would have been (qore#6288)
        qore_parse_decide_element_scopes(generic_map, decideElementScopes);
        val = generic_map;
    }
    return err;
}

QoreHashNode* QoreHashMapOperatorNode::getNewHash() const {
    const QoreTypeInfo* typeInfo = QoreTypeInfo::getUniqueReturnComplexHash(returnTypeInfo);
    return new QoreHashNode(typeInfo ? typeInfo : autoTypeInfo);
}

QoreHashNode* QoreHashMapOperatorNode::getNewGenericHash() const {
    const QoreTypeInfo* typeInfo = QoreTypeInfo::getUniqueReturnComplexHash(
        qore_substitute_type_params_if_needed(returnTypeInfo));
    return new QoreHashNode(typeInfo ? typeInfo : autoTypeInfo);
}

QoreValue QoreHashMapOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

template <bool Lexical, bool Generic>
QoreValue QoreHashMapOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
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
            //printd(5, "QoreHashMapOperatorNode::evalImpl() i: %d vcommon: %d vtype: %p '%s' valueType: %p '%s'\n",
            //  li.index(), vcommon, vtype, QoreTypeInfo::getName(vtype), valueType,
            //  QoreTypeInfo::getName(valueType));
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
                    printd(5, "QoreHashMapOperatorNode::evalImpl() i: %d vcommon: %d vtype: %p '%s' valueType: %p '%s'\n",
                        (int)(li.index()), vcommon, vtype, QoreTypeInfo::getName(vtype), valueType,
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


    //printd(5, "QoreHashMapOperatorNode::mapIterator() vcommon: %d valueType: %p '%s'\n", vcommon, valueType,
    //  QoreTypeInfo::getName(valueType));
    if (ref_rv && vcommon) {
        qore_hash_private::get(**ret_val)->complexTypeInfo = qore_get_complex_hash_type(valueType);
        qore_hash_private::get(**ret_val)->unpinCommonType();
    }

    return ret_val.release();
}

template <bool Lexical, bool Generic>
QoreValue QoreHashMapOperatorNode::mapIterator(AbstractIteratorHelper& h, ExceptionSink* xsink) const {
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
                printd(5, "QoreHashMapOperatorNode::mapIterator() i: %d vcommon: %d vtype: %p '%s' valueType: %p " \
                    "'%s'\n", (int)i, vcommon, vtype, QoreTypeInfo::getName(vtype), valueType,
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

    //printd(5, "QoreHashMapOperatorNode::mapIterator() vcommon: %d valueType: %p '%s'\n", vcommon, valueType,
    //  QoreTypeInfo::getName(valueType));
    if (ref_rv && vcommon) {
        qore_hash_private::get(**rv)->complexTypeInfo = qore_get_complex_hash_type(valueType);
        qore_hash_private::get(**rv)->unpinCommonType();
    }

    return rv.release();
}

template <bool Lexical>
QoreGenericHashMapOperatorNode<Lexical>::QoreGenericHashMapOperatorNode(QoreHashMapOperatorNode& old)
        : QoreHashMapOperatorNode(old) {
    // the operands belong to this operator now
    old.e[0] = QoreValue();
    old.e[1] = QoreValue();
    old.e[2] = QoreValue();
}

template <bool Lexical>
QoreGenericHashMapOperatorNode<Lexical>::QoreGenericHashMapOperatorNode(const QoreProgramLocation* loc, QoreValue p0,
        QoreValue p1, QoreValue p2)
        : QoreHashMapOperatorNode(loc, p0, p1, p2) {
}

template <bool Lexical>
QoreValue QoreGenericHashMapOperatorNode<Lexical>::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<Lexical, true>(needs_deref, xsink);
}

template <bool Lexical>
QoreHashMapOperatorNode* QoreGenericHashMapOperatorNode<Lexical>::createBackgroundCopy(QoreValue p0, QoreValue p1,
        QoreValue p2) const {
    // a background expression keeps the class of the operator, generic and lexical
    QoreGenericHashMapOperatorNode* node = new QoreGenericHashMapOperatorNode(loc, p0, p1, p2);
    ParseNode::bindSemanticPolicy(QoreValue(node), getSemanticPolicy());
    return node;
}

template class QoreGenericHashMapOperatorNode<false>;
template class QoreGenericHashMapOperatorNode<true>;

void QoreHashMapOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreHashMapOperatorNode* self = static_cast<QoreHashMapOperatorNode*>(op);
    uint8_t v = 0;
    if (qore_expr_may_create_observable_temp(self->e[0])) {
        v |= 1u << 0;
    }
    if (qore_expr_may_create_observable_temp(self->e[1])) {
        v |= 1u << 1;
    }
    self->element_scopes.set(v);
}
