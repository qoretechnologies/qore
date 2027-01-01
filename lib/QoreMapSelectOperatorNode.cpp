/*
    QoreMapSelectOperatorNode.cpp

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
#include "qore/intern/qore_list_private.h"

#include <memory>

namespace {
class StrictBooleanMapSelectOperatorNode : public QoreMapSelectOperatorNode {
public:
    using QoreMapSelectOperatorNode::QoreMapSelectOperatorNode;
    FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override {
        return getFunctionalIteratorCommon<true>(value_type, xsink);
    }
};
}

QoreMapSelectOperatorNode* QoreMapSelectOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue e0, QoreValue e1, QoreValue e2) {
    QoreMapSelectOperatorNode* rv = policy.strictBoolean() ? new StrictBooleanMapSelectOperatorNode(loc, e0, e1, e2) : new QoreMapSelectOperatorNode(loc, e0, e1, e2);
    ParseNode::bindSemanticPolicy(QoreValue(rv), policy);
    return rv;
}

FunctionalOperatorInterface* QoreMapSelectOperatorNode::getFunctionalIteratorImpl(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    return getFunctionalIteratorCommon<false>(value_type, xsink);
}


// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreMapSelectOperatorNode_map_str_storage("map select operator expression");
QoreString& QoreMapSelectOperatorNode::map_str = QoreMapSelectOperatorNode_map_str_storage.value;

// if del is true, then the returned QoreString * should be mapd, if false, then it must not be
QoreString *QoreMapSelectOperatorNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
    del = false;
    return &map_str;
}

int QoreMapSelectOperatorNode::getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
    qore_string_private::get(str)->concatAsciiName(map_str);
    return 0;
}

int QoreMapSelectOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    assert(!parse_context.typeInfo);

    // Preserve parse-analysis knowledge that this map-select's result is discarded.
    if (parse_context.pflag & PF_RETURN_VALUE_IGNORED) {
        ignoreReturnValue();
    }

    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    // check iterator expression
    QoreParseAnalysis iterator_analysis;
    QoreParseAnalysis exp_analysis;
    QoreParseAnalysis select_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(e[1], parse_context);
        iterator_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* iteratorTypeInfo = parse_context.typeInfo;

    {
        // set implicit argument type
        const QoreTypeInfo* implicitArgType =
            QoreTypeInfo::getImplicitArgTypeForIterator(e[1], iteratorTypeInfo);

        ParseImplicitArgTypeHelper pia(implicitArgType);
        // the code runs for each element with the element's index as $# (qore#5690)
        QoreParseContextFlagHelper element_flag(parse_context);
        element_flag.setFlags(PF_IMPLICIT_ELEMENT);
        // a $# in the code reads the index of this operator, not that of the code around it (qore#7270)
        QoreParseImplicitElementScope element_scope(parse_context);
        // check iterated expression
        parse_context.typeInfo = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(e[0], parse_context) && !err) {
                err = -1;
            }
            exp_analysis = parse_context.analysis;
        }
        // the values in the result are those of run-time values: a date has no subtype then (issue #5722)
        expTypeInfo = QoreTypeInfo::getRuntimeValueType(parse_context.typeInfo);

        // check select expression
        parse_context.typeInfo = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            parse_init_value(e[2], parse_context);
            // qore#6288: see elementScope()
            qore_parse_decide_element_scopes(this, decideElementScopes);
            select_analysis = parse_context.analysis;
        }
    }

    if (!QoreTypeInfo::hasType(expTypeInfo)) {
        expTypeInfo = autoTypeInfo;
    }

    // use lazy evaluation if the iterator expression supports it
    iterator_func = dynamic_cast<FunctionalOperator*>(e[1].getInternalNode());

    // if iterator is a list or an iterator, then the return type is a list, otherwise it's the return type of the
    // iterated expression
    if (QoreTypeInfo::hasType(iteratorTypeInfo)) {
        if (QoreTypeInfo::isType(iteratorTypeInfo, NT_NOTHING)) {
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                "the iterator expression with the map operator (the second expression) has no value (NOTHING) and " \
                "therefore this expression will also return no value; update the expression to return a value or " \
                "use '%%disable-warning invalid-operation' in your code to avoid seeing this warning in the future");
            parse_context.typeInfo = nothingTypeInfo;
        } else if (QoreTypeInfo::isType(iteratorTypeInfo, NT_LIST)) {
            parse_context.typeInfo = QoreMapOperatorNode::setReturnTypeInfo(returnTypeInfo, expTypeInfo,
                iteratorTypeInfo);
        } else {
            const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(iteratorTypeInfo);
            if (qc && qore_class_private::parseCheckCompatibleClass(qc, QC_ABSTRACTITERATOR)) {
                parse_context.typeInfo = QoreMapOperatorNode::setReturnTypeInfo(returnTypeInfo, expTypeInfo,
                    iteratorTypeInfo);
            } else {
                // the result of a map over a single value has no declared type (see QoreMapOperatorNode::parseInitImpl())
                parse_context.typeInfo = nullptr;
            }
        }
    } else {
        parse_context.typeInfo = nullptr;
    }

    parse_context.analysis.clear();
    if (parse_context.typeInfo) {
        parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
        parse_context.analysis.known_type = parse_context.typeInfo;
        if (QoreTypeInfo::parseReturns(parse_context.typeInfo, NT_NOTHING) == QTI_NOT_EQUAL) {
            parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
        }
    }
    if (iterator_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && exp_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && select_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }

    //printd(5, "QoreMapSelectOperatorNode::parseInitImpl() r: '%s' e: '%s' i: '%s' arg: '%s' t: '%s'\n",
    //  QoreTypeInfo::getName(returnTypeInfo), QoreTypeInfo::getName(expTypeInfo),
    //  QoreTypeInfo::getName(iteratorTypeInfo),
    //  QoreTypeInfo::getName(QoreTypeInfo::getUniqueReturnComplexList(iteratorTypeInfo)),
    //  QoreTypeInfo::getName(typeInfo));
    // an inferred type (ParseNode::hasInferredType()) is no fact about the values: they are stored as they are and
    // decide the type of the result, as for an expression without a declared type
    if (valueHasInferredType(e[0])) {
        expTypeInfo = autoTypeInfo;
    }
    if (qore_type_contains_type_parameter(expTypeInfo)) {
        // the result of a map in a generic callable has the type argument of the call in place of the type
        // parameter; other maps keep their code path (issue #5988)
        ParseNodeReplaceHolder holder(this, val);
        QoreMapSelectOperatorNode* generic_map = getSemanticPolicy().strictBoolean()
            ? static_cast<QoreMapSelectOperatorNode*>(new QoreGenericMapSelectOperatorNode<true>(*this))
            : new QoreGenericMapSelectOperatorNode<false>(*this);
        generic_map->setParseAnalysis(parse_context.analysis);
        // the node that runs is decided again when the parse ends, as this one would have been (qore#6288)
        qore_parse_decide_element_scopes(generic_map, decideElementScopes);
        val = generic_map;
    }
    return err;
}

QoreValue QoreMapSelectOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalIntern<false>(needs_deref, xsink);
}

template <bool generic>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreMapSelectOperatorNode::evalIntern(bool& needs_deref, ExceptionSink* xsink)
        const {
    FunctionalValueType value_type;
    std::unique_ptr<FunctionalOperatorInterface> f(getFunctionalIterator(value_type, xsink));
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

template <bool StrictBoolean, bool Generic>
QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* QoreMapSelectOperatorNode::getFunctionalIteratorCommon(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    if (iterator_func) {
        std::unique_ptr<FunctionalOperatorInterface> f(iterator_func->getFunctionalIterator(value_type, xsink));
        if (*xsink || value_type == nothing)
            return 0;
        return new QoreFunctionalOperatorFor<Generic, QoreFunctionalMapSelectOperator<StrictBoolean>>(
            this, f.release());
    }

    ValueEvalOptimizedRefHolder marg(e[1], xsink);
    if (*xsink)
        return 0;

    qore_type_t t = marg->getType();
    if (t != NT_LIST) {
        if (t == NT_OBJECT) {
            AbstractIteratorHelper h(xsink, "map operator", const_cast<QoreObject*>(marg->get<const QoreObject>()));
            if (*xsink)
                return 0;
            if (h) {
                bool temp = marg.isTemp();
                if (temp) {
                    marg.clearTemp();
                } else {
                    const_cast<QoreObject*>(marg->get<const QoreObject>())->ref();
                    temp = true;
                }
                value_type = list;
                return new QoreFunctionalOperatorFor<Generic, QoreFunctionalMapSelectIteratorOperator<StrictBoolean>>(
                    this, temp, h, xsink);
            }
        }
        if (t == NT_NOTHING) {
            value_type = nothing;
            return 0;
        }

        value_type = single;
        return new QoreFunctionalOperatorFor<Generic, QoreFunctionalMapSelectSingleValueOperator<StrictBoolean>>(
            this, marg.getReferencedValue(), xsink);
    }

    value_type = list;
    return new QoreFunctionalOperatorFor<Generic, QoreFunctionalMapSelectListOperator<StrictBoolean>>(
        this, marg.takeReferencedNode<QoreListNode>(), xsink);
}

template <bool StrictBoolean>
bool QoreFunctionalMapSelectListOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
        if (cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
            return false;
        }
        if (!next())
            return true;

        // set offset in thread-local data for "$#"
        ImplicitElementHelper eh(index());
        SingleArgvContextHelper argv_helper(getReferencedValue(), xsink);

        // check if value can be mapped
        // the temporaries of an element's predicate are released at its end (qore#6288)
        QoreScopedEvalHolder result(map->e[2], map->elementScope(2), xsink);
        if (*xsink)
            return false;
        if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
            continue;

        // when the value of the map is not used, each element is a statement of its own, as in the other
        // execution modes
        QoreScopedEvalHolder tval(map->e[0], map->elementScope(0), xsink);
        if (!*xsink && map->ref_rv) {
            tval.ensureReferencedValue();
            val.takeValueFrom(tval);
        }
        break;
    }
    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalMapSelectSingleValueOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (done)
        return true;

    done = true;

    // a single value is the operator's only element: $# is 0, as for a list of one element (qore#5690)
    ImplicitElementHelper eh(0);
    SingleArgvContextHelper argv_helper(v, xsink);
    v.clear();

    // check if value can be mapped
    // the temporaries of an element's predicate are released at its end (qore#6288)
        QoreScopedEvalHolder result(map->e[2], map->elementScope(2), xsink);
    if (*xsink)
        return false;
    if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
        return true;

    // when the value of the map is not used, each element is a statement of its own, as in the other
        // execution modes
        QoreScopedEvalHolder tval(map->e[0], map->elementScope(0), xsink);
    if (!*xsink && map->ref_rv) {
        tval.ensureReferencedValue();
        val.takeValueFrom(tval);
    }
    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalMapSelectIteratorOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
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

        // get current value
        ValueHolder iv(h.getValue(xsink), xsink);
        if (*xsink)
            return false;
        SingleArgvContextHelper argv_helper(iv.release(), xsink);

        // check if value can be mapped
        // the temporaries of an element's predicate are released at its end (qore#6288)
        QoreScopedEvalHolder result(map->e[2], map->elementScope(2), xsink);
        if (*xsink)
            return false;
        if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
            continue;

        // when the value of the map is not used, each element is a statement of its own, as in the other
        // execution modes
        QoreScopedEvalHolder tval(map->e[0], map->elementScope(0), xsink);
        if (!*xsink && map->ref_rv) {
            tval.ensureReferencedValue();
            val.takeValueFrom(tval);
        }
        break;
    }

    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalMapSelectOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
        if (counts && cancel.check(xsink, QORE_MAP_CANCEL_OP)) {
            return false;
        }
        // get current value
        ValueOptionalRefHolder iv(xsink);
        if (f->getNext(iv, xsink))
            return true;
        if (*xsink)
            return false;

        ImplicitElementHelper eh(index++);
        SingleArgvContextHelper argv_helper(iv.takeReferencedValue(), xsink);

        // check if value can be mapped
        // the temporaries of an element's predicate are released at its end (qore#6288)
        QoreScopedEvalHolder result(map->e[2], map->elementScope(2), xsink);
        if (*xsink)
            return false;
        if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
            continue;

        // when the value of the map is not used, each element is a statement of its own, as in the other
        // execution modes
        QoreScopedEvalHolder tval(map->e[0], map->elementScope(0), xsink);
        if (!*xsink && map->ref_rv) {
            tval.ensureReferencedValue();
            val.takeValueFrom(tval);
        }
        break;
    }
    return false;
}

template <bool StrictBoolean>
QoreGenericMapSelectOperatorNode<StrictBoolean>::QoreGenericMapSelectOperatorNode(QoreMapSelectOperatorNode& old)
        : QoreMapSelectOperatorNode(old) {
    // the operands belong to this operator now
    old.e[0] = QoreValue();
    old.e[1] = QoreValue();
    old.e[2] = QoreValue();
    old.iterator_func = nullptr;
}

template <bool StrictBoolean>
QoreGenericMapSelectOperatorNode<StrictBoolean>::QoreGenericMapSelectOperatorNode(const QoreProgramLocation* loc,
        QoreValue e0, QoreValue e1, QoreValue e2) : QoreMapSelectOperatorNode(loc, e0, e1, e2) {
}

template <bool StrictBoolean>
QoreValue QoreGenericMapSelectOperatorNode<StrictBoolean>::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalIntern<true>(needs_deref, xsink);
}

template <bool StrictBoolean>
FunctionalOperatorInterface* QoreGenericMapSelectOperatorNode<StrictBoolean>::getFunctionalIteratorImpl(
        FunctionalValueType& value_type, ExceptionSink* xsink) const {
    return getFunctionalIteratorCommon<StrictBoolean, true>(value_type, xsink);
}

template <bool StrictBoolean>
QoreMapSelectOperatorNode* QoreGenericMapSelectOperatorNode<StrictBoolean>::createBackgroundCopy(QoreValue e0,
        QoreValue e1, QoreValue e2) const {
    // a background expression keeps the class of the operator, generic and lexical
    QoreGenericMapSelectOperatorNode* rv = new QoreGenericMapSelectOperatorNode(loc, e0, e1, e2);
    ParseNode::bindSemanticPolicy(QoreValue(rv), getSemanticPolicy());
    return rv;
}

template class QoreGenericMapSelectOperatorNode<false>;
template class QoreGenericMapSelectOperatorNode<true>;

void QoreMapSelectOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreMapSelectOperatorNode* self = static_cast<QoreMapSelectOperatorNode*>(op);
    uint8_t v = self->needsReturnValue() ? QoreElementScopeFlags::ValueUsed : 0;
    if (!self->needsReturnValue() || qore_expr_may_create_observable_temp(self->e[0])) {
        v |= 1u << 0;
    }
    if (qore_expr_may_create_observable_temp(self->e[2])) {
        v |= 1u << 2;
    }
    self->element_scopes.set(v);
}
