/*
    QoreMapOperatorNode.cpp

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
#include "qore/intern/FunctionalOperator.h"
#include "qore/intern/FunctionalOperatorInterface.h"
#include "qore/intern/qore_list_private.h"

#include <memory>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreMapOperatorNode_map_str_storage("map operator expression");
QoreString& QoreMapOperatorNode::map_str = QoreMapOperatorNode_map_str_storage.value;

static void set_analysis_map(QoreParseContext& parse_context,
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

// if del is true, then the returned QoreString * should be mapd, if false, then it must not be
QoreString* QoreMapOperatorNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
    del = false;
    return &map_str;
}

int QoreMapOperatorNode::getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
    qore_string_private::get(str)->concatAsciiName(map_str);
    return 0;
}

const QoreTypeInfo* QoreMapOperatorNode::setReturnTypeInfo(const QoreTypeInfo*& returnTypeInfo,
        const QoreTypeInfo* expTypeInfo, const QoreTypeInfo* iteratorTypeInfo) {
    const QoreTypeInfo* typeInfo;

    // this operator returns no value if the iterator expression has no value
    // when iteratorTypeInfo is null (unknown type), we cannot know if it can return NOTHING,
    // so we default to false; only set true when we KNOW the type can be NOTHING
    bool or_nothing = iteratorTypeInfo && QoreTypeInfo::hasType(iteratorTypeInfo)
        ? (QoreTypeInfo::parseReturns(iteratorTypeInfo, NT_NOTHING) != QTI_NOT_EQUAL)
        : false;
    if (QoreTypeInfo::hasType(expTypeInfo)) {
        returnTypeInfo = qore_get_complex_list_type(expTypeInfo);

        if (or_nothing) {
            typeInfo = qore_get_complex_list_or_nothing_type(expTypeInfo);
        } else {
            typeInfo = returnTypeInfo;
        }
    } else {
        returnTypeInfo = autoListTypeInfo;
        // this operator returns no value if the iterator expression has no value
        typeInfo = or_nothing ? autoListOrNothingTypeInfo : autoListTypeInfo;
    }

    //printd(5, "e: '%s' t: '%s' r: '%s'\n", QoreTypeInfo::getName(expTypeInfo), QoreTypeInfo::getName(typeInfo),
    //  QoreTypeInfo::getName(returnTypeInfo));

    return typeInfo;
}

int QoreMapOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    assert(!parse_context.typeInfo);

    // Preserve parse-analysis knowledge that this map's result is discarded.
    if (parse_context.pflag & PF_RETURN_VALUE_IGNORED) {
        ignoreReturnValue();
    }

    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    // check iterator expression
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(right, parse_context);
        right_analysis = parse_context.analysis;
    }
    iteratorTypeInfo = parse_context.typeInfo;

    // check iterated expression
    {
        // set implicit argument type
        const QoreTypeInfo* implicitArgType =
            QoreTypeInfo::getImplicitArgTypeForIterator(right, iteratorTypeInfo);

        ParseImplicitArgTypeHelper pia(implicitArgType);
        // the code runs for each element with the element's index as $# (qore#5690)
        QoreParseContextFlagHelper element_flag(parse_context);
        element_flag.setFlags(PF_IMPLICIT_ELEMENT);
        // a $# in the code reads the index of this operator, not that of the code around it (qore#7270)
        QoreParseImplicitElementScope element_scope(parse_context);
        parse_context.typeInfo = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(left, parse_context) && !err) {
                err = -1;
            }
            left_analysis = parse_context.analysis;
        }
        // qore#6288: see elementScope()
        qore_parse_decide_element_scopes(this, decideElementScopes);
        // the values in the result are those of run-time values: a date has no subtype then (issue #5722)
        expTypeInfo = QoreTypeInfo::getRuntimeValueType(parse_context.typeInfo);
    }

    // issue #4318: make sure complex types are not stripped from the iterand
    // If type was not set during parsing, try to get it from the expression itself
    // This handles cases where parse_init_value doesn't set typeInfo (e.g., literal values)
    if (!QoreTypeInfo::hasType(expTypeInfo)) {
        // Try to get type info from the expression value or node
        const QoreTypeInfo* valueTypeInfo = left.getFullTypeInfo();
        if (QoreTypeInfo::hasType(valueTypeInfo)) {
            expTypeInfo = valueTypeInfo;
        } else {
            expTypeInfo = autoTypeInfo;
        }
    }

    // use lazy evaluation if the iterator expression supports it
    iterator_func = dynamic_cast<FunctionalOperator*>(right.getInternalNode());

    // if iterator is a list or an iterator, then the return type is a list, otherwise it's the return type of the
    // iterated expression
    if (QoreTypeInfo::hasType(iteratorTypeInfo)) {
        if (QoreTypeInfo::isType(iteratorTypeInfo, NT_NOTHING)) {
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                "the iterator expression with the map operator (the second expression) has no value (NOTHING) and " \
                "therefore this expression will also return no value; update the expression to return a value or " \
                "use '%%disable-warning invalid-operation' in your code to avoid seeing this warning in the future");
            parse_context.typeInfo = nothingTypeInfo;
        } else if (QoreTypeInfo::isType(iteratorTypeInfo, NT_LIST)
                || QoreTypeInfo::getReturnComplexListOrNothing(iteratorTypeInfo)) {
            parse_context.typeInfo = QoreMapOperatorNode::setReturnTypeInfo(returnTypeInfo, expTypeInfo,
                iteratorTypeInfo);
        } else {
            const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(iteratorTypeInfo);
            if (qc && qore_class_private::parseCheckCompatibleClass(qc, QC_ABSTRACTITERATOR)) {
                parse_context.typeInfo = QoreMapOperatorNode::setReturnTypeInfo(returnTypeInfo, expTypeInfo,
                    iteratorTypeInfo);
            } else {
                // the result of a map over a single value has no declared type: it is that of the mapped expression,
                // no value if the source has none, or a list if the source is an iterator
                parse_context.typeInfo = nullptr;
            }
        }
    } else {
        parse_context.typeInfo = nullptr;
    }

    set_analysis_map(parse_context, left_analysis, right_analysis);
    // an inferred type (ParseNode::hasInferredType()) is no fact about the values: they are stored as they are and
    // decide the type of the result, as for an expression without a declared type
    if (valueHasInferredType(left)) {
        expTypeInfo = autoTypeInfo;
    }
    if (qore_type_contains_type_parameter(expTypeInfo)) {
        // the result of a map in a generic callable has the type argument of the call in place of the type
        // parameter; other maps keep their code path (issue #5988)
        ParseNodeReplaceHolder holder(this, val);
        QoreGenericMapOperatorNode* generic_map = new QoreGenericMapOperatorNode(*this);
        generic_map->setParseAnalysis(parse_context.analysis);
        // the node that runs is decided again when the parse ends, as this one would have been (qore#6288)
        qore_parse_decide_element_scopes(generic_map, decideElementScopes);
        val = generic_map;
    }
    return err;
}

QoreGenericMapOperatorNode::QoreGenericMapOperatorNode(QoreMapOperatorNode& old) : QoreMapOperatorNode(old) {
    // the operands belong to this operator now
    old.left = QoreValue();
    old.right = QoreValue();
    old.iterator_func = nullptr;
}

template <bool generic>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreMapOperatorNode::evalIntern(bool& needs_deref, ExceptionSink* xsink) const {
    FunctionalValueType value_type;
    // an operator evaluated here without generic is of this class (QoreGenericMapOperatorNode has an evalImpl() of its
    // own), so it calls its functional iterator directly
    std::unique_ptr<FunctionalOperatorInterface> f(generic ? getFunctionalIterator(value_type, xsink)
        : QoreMapOperatorNode::getFunctionalIteratorImpl(value_type, xsink));
    if (*xsink || value_type == nothing) {
        return QoreValue();
    }

    ReferenceHolder<QoreListNode> rv(ref_rv && (value_type != single)
        ? new QoreListNode(generic ? qore_substitute_type_params_if_needed(expTypeInfo) : expTypeInfo) : nullptr,
        xsink);
    if (generic && *rv && qore_check_new_container_type(rv->getValueTypeInfo(), "list", xsink)) {
        return QoreValue();
    }

    // calculate the runtime element type if possible
    const QoreTypeInfo* vtype = nullptr;
    bool vcommon = false;

    while (true) {
        ValueOptionalRefHolder iv(xsink);
        if (f->getNext(iv, xsink)) {
            break;
        }

        if (*xsink) {
            return QoreValue();
        }

        if (value_type == single) {
            return ref_rv ? iv.takeReferencedValue() : QoreValue();
        }

        if (ref_rv) {
            // the type is taken from the element stored: storing the value can convert it
            if (!qore_list_private::pushCanonical(**rv, iv.takeReferencedValue(), xsink)) {
                const QoreTypeInfo* stype = rv->retrieveEntry(rv->size() - 1).getTypeInfo();
                if (rv->size() == 1) {
                    vtype = stype;
                    vcommon = true;
                } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, stype)) {
                    vcommon = false;
                }
            }
        }
    }

    if (rv && vcommon && QoreTypeInfo::hasType(vtype)) {
        qore_list_private::get(**rv)->complexTypeInfo = qore_get_complex_list_type(vtype);
    }

    return rv.release();
}

QoreValue QoreGenericMapOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalIntern<true>(needs_deref, xsink);
}

QoreValue QoreMapOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalIntern<false>(needs_deref, xsink);
}

template <bool generic>
QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* QoreMapOperatorNode::getFunctionalIteratorIntern(
        FunctionalValueType& value_type, ExceptionSink* xsink) const {
    if (iterator_func) {
        std::unique_ptr<FunctionalOperatorInterface> f(iterator_func->getFunctionalIterator(value_type, xsink));
        if (*xsink || value_type == nothing)
            return nullptr;
        return new QoreFunctionalOperatorFor<generic, QoreFunctionalMapOperator>(this, f.release());
    }

    ValueEvalOptimizedRefHolder marg(right, xsink);
    if (*xsink)
        return nullptr;

    //printd(5, "QoreMapOperatorNode::getFunctionalIteratorImpl() this: %p marg: '%s'\n", this,
    //  marg->getFullTypeName());

    qore_type_t t = marg->getType();
    if (t != NT_LIST) {
        if (t == NT_OBJECT) {
            AbstractIteratorHelper h(xsink, "map operator", const_cast<QoreObject*>(marg->get<const QoreObject>()));
            if (*xsink)
                return nullptr;
            if (h) {
                bool temp = marg.isTemp();
                if (temp) {
                    marg.clearTemp();
                } else {
                    const_cast<QoreObject*>(marg->get<const QoreObject>())->ref();
                    temp = true;
                }
                value_type = list;
                return new QoreFunctionalOperatorFor<generic, QoreFunctionalMapIteratorOperator>(this, temp, h, xsink);
            }
        }
        if (t == NT_NOTHING) {
            value_type = nothing;
            return nullptr;
        }

        value_type = single;
        return new QoreFunctionalOperatorFor<generic, QoreFunctionalMapSingleValueOperator>(
            this, marg.getReferencedValue(), xsink);
    }

    value_type = list;
    return new QoreFunctionalOperatorFor<generic, QoreFunctionalMapListOperator>(
        this, marg.takeReferencedNode<QoreListNode>(), xsink);
}

FunctionalOperatorInterface* QoreMapOperatorNode::getFunctionalIteratorImpl(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    return getFunctionalIteratorIntern<false>(value_type, xsink);
}

FunctionalOperatorInterface* QoreGenericMapOperatorNode::getFunctionalIteratorImpl(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    return getFunctionalIteratorIntern<true>(value_type, xsink);
}

bool QoreFunctionalMapListOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
        return false;
    }
    if (!next())
        return true;

    // set offset in thread-local data for "$#"
    ImplicitElementHelper eh(index());
    SingleArgvContextHelper argv_helper(getReferencedValue(), xsink);
    // when the value of the map is not used, each element is a statement of its own, as in the other
    // execution modes
    uint8_t flags = map->elementScopes();
    QoreScopedEvalHolder tval(map->left, flags & 1, xsink);
    if (!*xsink && (flags & QoreElementScopeFlags::ValueUsed)) {
        tval.ensureReferencedValue();
        val.takeValueFrom(tval);
    }
    return false;
}

bool QoreFunctionalMapSingleValueOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (done)
        return true;

    done = true;

    // a single value is the operator's only element: $# is 0, as for a list of one element (qore#5690)
    ImplicitElementHelper eh(0);
    SingleArgvContextHelper argv_helper(v, xsink);
    v.clear();
    // when the value of the map is not used, each element is a statement of its own, as in the other
    // execution modes
    uint8_t flags = map->elementScopes();
    QoreScopedEvalHolder tval(map->left, flags & 1, xsink);
    if (!*xsink && (flags & QoreElementScopeFlags::ValueUsed)) {
        tval.ensureReferencedValue();
        val.takeValueFrom(tval);
    }
    return false;
}

bool QoreFunctionalMapIteratorOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
        return false;
    }
    bool b = h.next(xsink);
    if (!b)
        return true;
    if (*xsink)
        return false;

    // set offset in thread-local data for "$#"
    ImplicitElementHelper eh(index++);

    // check if value can be mapped
    ValueHolder iv(h.getValue(xsink), xsink);
    if (*xsink)
        return false;
    SingleArgvContextHelper argv_helper(iv.release(), xsink);
    // when the value of the map is not used, each element is a statement of its own, as in the other
    // execution modes
    uint8_t flags = map->elementScopes();
    QoreScopedEvalHolder tval(map->left, flags & 1, xsink);
    if (!*xsink && (flags & QoreElementScopeFlags::ValueUsed)) {
        tval.ensureReferencedValue();
        val.takeValueFrom(tval);
    }
    return false;
}

bool QoreFunctionalMapOperator::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (counts && cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
        return false;
    }
    ValueOptionalRefHolder iv(xsink);
    if (f->getNext(iv, xsink))
        return true;
    if (*xsink)
        return false;

    ImplicitElementHelper eh(index++);
    SingleArgvContextHelper argv_helper(iv.takeReferencedValue(), xsink);
    // when the value of the map is not used, each element is a statement of its own, as in the other
    // execution modes
    uint8_t flags = map->elementScopes();
    QoreScopedEvalHolder tval(map->left, flags & 1, xsink);
    if (!*xsink && (flags & QoreElementScopeFlags::ValueUsed)) {
        tval.ensureReferencedValue();
        val.takeValueFrom(tval);
    }
    return false;
}

void QoreMapOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreMapOperatorNode* self = static_cast<QoreMapOperatorNode*>(op);
    uint8_t v = self->needsReturnValue() ? QoreElementScopeFlags::ValueUsed : 0;
    if (!self->needsReturnValue() || qore_expr_may_create_observable_temp(self->left)) {
        v |= 1u << 0;
    }
    self->element_scopes.set(v);
}
