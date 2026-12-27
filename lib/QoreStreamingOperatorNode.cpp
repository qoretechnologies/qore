/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreStreamingOperatorNode.cpp

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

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

#include "qore/intern/StatementBlock.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreIterateOperatorNode.h"
#include "qore/intern/qore_list_private.h"

namespace {
class StrictBooleanStreamingOperatorNode : public QoreStreamingOperatorNode {
public:
    using QoreStreamingOperatorNode::QoreStreamingOperatorNode;
    FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override {
        return getFunctionalIteratorCommon<true>(value_type, xsink);
    }
private:
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreStreamingOperatorNode* QoreStreamingOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc, Kind kind,
        QoreValue predicate, QoreValue source) {
    QoreStreamingOperatorNode* rv = policy.strictBoolean() ? new StrictBooleanStreamingOperatorNode(loc, kind, predicate, source)
        : new QoreStreamingOperatorNode(loc, kind, predicate, source);
    ParseNode::bindSemanticPolicy(QoreValue(rv), policy);
    return rv;
}

QoreValue QoreStreamingOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

FunctionalOperatorInterface* QoreStreamingOperatorNode::getFunctionalIteratorImpl(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    return getFunctionalIteratorCommon<false>(value_type, xsink);
}


const char* QoreStreamingOperatorNode::getOperatorName() const {
    switch (kind) {
        case First:
            return "first operator expression";
        case Any:
            return "any operator expression";
        case All:
            return "all operator expression";
        case Count:
            return "count operator expression";
        case Take:
            return "take operator expression";
        case Drop:
            return "drop operator expression";
        case TakeWhile:
            return "takewhile operator expression";
        case TakeUntil:
            return "takeuntil operator expression";
    }
    return "streaming operator expression";
}

bool QoreStreamingOperatorNode::isTerminal() const {
    return kind == First || kind == Any || kind == All || kind == Count;
}

bool QoreStreamingOperatorNode::isPredicateOperator() const {
    return kind == First || kind == Any || kind == All || kind == Count || kind == TakeWhile || kind == TakeUntil;
}

QoreString* QoreStreamingOperatorNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = true;
    return new QoreString(getOperatorName());
}

int QoreStreamingOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    str.concat(getOperatorName());
    return 0;
}

int QoreStreamingOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    assert(!parse_context.typeInfo);

    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    QoreParseAnalysis source_analysis;
    QoreParseAnalysis predicate_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(right, parse_context);
        source_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* sourceTypeInfo = parse_context.typeInfo;
    elementTypeInfo = QoreIterateOperatorNode::getElementTypeInfo(right, sourceTypeInfo);

    if (left && isPredicateOperator()) {
        ParseImplicitArgTypeHelper pia(elementTypeInfo);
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
            predicate_analysis = parse_context.analysis;
        }
    } else if (left) {
        parse_context.typeInfo = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(left, parse_context) && !err) {
                err = -1;
            }
            predicate_analysis = parse_context.analysis;
        }
    }

    // qore#6288: see elementScope()
    qore_parse_decide_element_scopes(this, decideElementScopes);

    iterator_func = dynamic_cast<FunctionalOperator*>(right.getInternalNode());

    switch (kind) {
        case First:
            returnTypeInfo = elementTypeInfo ? qore_get_or_nothing_type(elementTypeInfo) : autoTypeInfo;
            break;
        case Any:
        case All:
            returnTypeInfo = boolTypeInfo;
            break;
        case Count:
            returnTypeInfo = bigIntTypeInfo;
            break;
        case Take:
        case Drop:
        case TakeWhile:
        case TakeUntil:
            returnTypeInfo = elementTypeInfo ? qore_get_complex_list_type(elementTypeInfo) : autoTypeInfo;
            break;
    }

    parse_context.typeInfo = returnTypeInfo;
    parse_context.analysis.clear();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.known_type = returnTypeInfo;
    if (kind == Any || kind == All || kind == Count) {
        parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    }
    if (source_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
        && (!left || predicate_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned))) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}

FunctionalOperatorInterface* QoreStreamingOperatorNode::getSourceElements(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    if (!iterator_func) {
        return QoreIterateOperatorNode::getFunctionalIterator(value_type, right, elementTypeInfo, getOperatorName(),
            xsink);
    }
    std::unique_ptr<FunctionalOperatorInterface> f(iterator_func->getFunctionalIterator(value_type, xsink));
    if (*xsink) {
        return nullptr;
    }
    if (value_type != single || !iterator_func->singleIsResult()) {
        return f.release();
    }
    return getResultElements(std::move(f), value_type, elementTypeInfo, getOperatorName(), xsink);
}

FunctionalOperatorInterface* QoreStreamingOperatorNode::getResultElements(
        std::unique_ptr<FunctionalOperatorInterface> f, FunctionalValueType& value_type,
        const QoreTypeInfo* element_type, const char* who, ExceptionSink* xsink) {
    // the iterator of a single value gives the value once
    ValueOptionalRefHolder result(xsink);
    bool no_value = f->getNext(result, xsink);
    if (*xsink) {
        return nullptr;
    }
    if (no_value) {
        value_type = nothing;
        return nullptr;
    }
    return QoreIterateOperatorNode::getFunctionalIterator(value_type, *result, element_type, who, xsink);
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreStreamingOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    if (!isTerminal()) {
        FunctionalOperator::FunctionalValueType value_type;
        int64 limit = 0;
        FunctionalOperatorInterface* source = getStreamingSource(value_type, limit, xsink);
        if (!source) {
            return QoreValue();
        }

        // Materialization consumes the iterator here, so it can own the source on the stack.
        QoreFunctionalStreamingOperator<StrictBoolean> f(this, source, limit);
        const QoreTypeInfo* element_type = f.getValueType();
        ReferenceHolder<QoreListNode> rv(new QoreListNode(element_type), xsink);
        if (qore_check_new_container_type(rv->getValueTypeInfo(), "list", xsink)) {
            return QoreValue();
        }
        qore_list_private* result = qore_list_private::get(**rv);
        const QoreTypeInfo* common = nullptr;
        size_t index = 0;
        while (true) {
            if (index && !(index % 100) && qore_check_cancel(xsink, getOperatorName())) {
                return QoreValue();
            }

            ValueOptionalRefHolder iv(xsink);
            if (f.getNext(iv, xsink)) {
                break;
            }
            if (*xsink) {
                return QoreValue();
            }

            // Only auto sources need inference (qore#10135). Keep the list auto while filling
            // it so a later element is never converted to an earlier element's type.
            if (element_type == autoTypeInfo) {
                ValueHolder value(iv.takeReferencedValue(), xsink);
                if (!index) {
                    common = value->getFullTypeInfo();
                } else if (common) {
                    const QoreTypeInfo* type = value->getFullTypeInfo();
                    if (type != common && !QoreTypeInfo::matchCommonType(common, type)) {
                        common = nullptr;
                    }
                }
                // A new list<auto> accepts every value without conversion.
                result->pushHeld(value, nullptr);
            } else {
                qore_list_private::pushCanonical(**rv, iv.takeReferencedValue(), xsink);
            }
            if (*xsink) {
                return QoreValue();
            }
            ++index;
        }

        if (QoreTypeInfo::hasType(common)) {
            result->complexTypeInfo = qore_get_complex_list_type(common);
        }
        return rv.release();
    }

    FunctionalOperator::FunctionalValueType value_type;
    std::unique_ptr<FunctionalOperatorInterface> f(getSourceElements(value_type, xsink));
    if (*xsink) {
        return QoreValue();
    }

    if (value_type == FunctionalOperator::nothing) {
        switch (kind) {
            case First:
                return QoreValue();
            case Any:
                return false;
            case All:
                return true;
            case Count:
                return (int64)0;
            case Take:
            case Drop:
            case TakeWhile:
            case TakeUntil:
                // a non-terminal operator returned its list above
                assert(false);
                return QoreValue();
        }
    }

    size_t index = 0;
    int64 count = 0;
    while (true) {
        if (index && !(index % 100) && qore_check_cancel(xsink, getOperatorName())) {
            return QoreValue();
        }

        ValueOptionalRefHolder iv(xsink);
        if (f->getNext(iv, xsink)) {
            break;
        }
        if (*xsink) {
            return QoreValue();
        }

        bool matches = true;
        if (left) {
            ImplicitElementHelper eh(index);
            SingleArgvContextHelper argv_helper(iv->refSelf(), xsink);
            // the temporaries of an element are released when its value has been computed (qore#6288)
            QoreScopedEvalHolder predicate(left, elementScope(0), xsink);
            if (*xsink) {
                return QoreValue();
            }
            matches = LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*predicate);
        }

        switch (kind) {
            case First:
                if (matches) {
                    return iv.takeReferencedValue();
                }
                break;
            case Any:
                if (!left || matches) {
                    return true;
                }
                break;
            case All:
                if (!matches) {
                    return false;
                }
                break;
            case Count:
                if (!left || matches) {
                    ++count;
                }
                break;
            case Take:
            case Drop:
            case TakeWhile:
            case TakeUntil:
                // a non-terminal operator returned its list above
                assert(false);
                return QoreValue();
        }
        ++index;
    }

    switch (kind) {
        case First:
            return QoreValue();
        case Any:
            return false;
        case All:
            return true;
        case Count:
            return count;
        case Take:
        case Drop:
        case TakeWhile:
        case TakeUntil:
            // a non-terminal operator returned its list above
            assert(false);
            break;
    }
    return QoreValue();
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* QoreStreamingOperatorNode::getFunctionalIteratorCommon(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    if (isTerminal()) {
        // the operator gives one value, which is the source of the operator or statement around it (qore#9914)
        bool needs_deref = true;
        ValueHolder result(evalCommon<StrictBoolean>(needs_deref, xsink), xsink);
        if (*xsink) {
            return nullptr;
        }
        return FunctionalOperatorInterface::getFunctionalIteratorForValue(value_type, *result, true,
            getOperatorName(), xsink);
    }

    int64 limit = 0;
    std::unique_ptr<FunctionalOperatorInterface> f(getStreamingSource(value_type, limit, xsink));
    if (!f) {
        return nullptr;
    }
    // the operator gives a list of elements, also if its source is a single value
    value_type = list;
    return new QoreFunctionalStreamingOperator<StrictBoolean>(this, f.release(), limit);
}

FunctionalOperatorInterface* QoreStreamingOperatorNode::getStreamingSource(FunctionalValueType& value_type,
        int64& limit, ExceptionSink* xsink) const {
    std::unique_ptr<FunctionalOperatorInterface> f(getSourceElements(value_type, xsink));
    if (*xsink || value_type == nothing) {
        return nullptr;
    }

    if (kind == Take || kind == Drop) {
        ValueEvalOptimizedRefHolder limit_holder(left, xsink);
        if (*xsink) {
            return nullptr;
        }
        limit = limit_holder->getAsBigInt();
        if (limit < 0) {
            xsink->raiseException("STREAMING-OPERATOR-ERROR", "%s requires a non-negative count, got " QLLD,
                getOperatorName(), limit);
            return nullptr;
        }
    }

    return f.release();
}

template <bool StrictBoolean>
bool QoreFunctionalStreamingOperator<StrictBoolean>::skipDropPrefix(ExceptionSink* xsink) {
    if (initialized) {
        return false;
    }
    initialized = true;

    while (skipped < limit) {
        if (skipped && !(skipped % 100) && qore_check_cancel(xsink, op->getOperatorName())) {
            return true;
        }

        ValueOptionalRefHolder iv(xsink);
        if (f->getNext(iv, xsink)) {
            done = true;
            return true;
        }
        if (*xsink) {
            return true;
        }
        ++skipped;
        ++index;
    }
    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalStreamingOperator<StrictBoolean>::predicateMatches(ValueOptionalRefHolder& iv, ExceptionSink* xsink) {
    ImplicitElementHelper eh(index);
    SingleArgvContextHelper argv_helper(iv->refSelf(), xsink);
    // the temporaries of an element are released when its value has been computed (qore#6288)
    QoreScopedEvalHolder result(op->left, op->elementScope(0), xsink);
    if (*xsink) {
        return false;
    }
    return LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result);
}

template <bool StrictBoolean>
bool QoreFunctionalStreamingOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (done) {
        return true;
    }

    if (op->kind == QoreStreamingOperatorNode::Drop && skipDropPrefix(xsink)) {
        return *xsink ? false : true;
    }

    if (op->kind == QoreStreamingOperatorNode::Take && emitted >= limit) {
        done = true;
        return true;
    }

    // the elements of a source that is an operator itself are counted there
    if (!op->iterator_func && cancel.check(xsink, op->getOperatorName())) {
        return false;
    }

    ValueOptionalRefHolder iv(xsink);
    if (f->getNext(iv, xsink)) {
        done = true;
        return true;
    }
    if (*xsink) {
        return false;
    }

    bool include = true;
    if (op->kind == QoreStreamingOperatorNode::TakeWhile || op->kind == QoreStreamingOperatorNode::TakeUntil) {
        include = predicateMatches(iv, xsink);
        if (*xsink) {
            return false;
        }
        if ((op->kind == QoreStreamingOperatorNode::TakeWhile && !include)
            || (op->kind == QoreStreamingOperatorNode::TakeUntil && include)) {
            done = true;
            return true;
        }
    }

    ++index;
    ++emitted;
    iv.ensureReferencedValue();
    val.takeValueFrom(iv);
    return false;
}

void QoreStreamingOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreStreamingOperatorNode* self = static_cast<QoreStreamingOperatorNode*>(op);
    uint8_t v = 0;
    if (qore_expr_may_create_observable_temp(self->left)) {
        v |= 1u << 0;
    }
    self->element_scopes.set(v);
}
