/*
    QoreSelectOperatorNode.cpp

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
#include "qore/intern/QoreSquareBracketsRangeOperatorNode.h"

#include <memory>

namespace {
class StrictBooleanSelectOperatorNode : public QoreSelectOperatorNode {
public:
    using QoreSelectOperatorNode::QoreSelectOperatorNode;
    QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        StrictBooleanSelectOperatorNode* rv = copyBackgroundIterating<StrictBooleanSelectOperatorNode>(xsink, false);
        if (rv) {
            rv->iterator_func = dynamic_cast<FunctionalOperator*>(rv->left.getInternalNode());
        }
        return rv;
    }
    FunctionalOperatorInterface* getFunctionalIteratorImpl(FunctionalValueType& value_type,
            ExceptionSink* xsink) const override {
        return getFunctionalIteratorCommon<true>(value_type, xsink);
    }
};
}

QoreSelectOperatorNode* QoreSelectOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue left, QoreValue right) {
    QoreSelectOperatorNode* rv = policy.strictBoolean() ? new StrictBooleanSelectOperatorNode(loc, left, right) : new QoreSelectOperatorNode(loc, left, right);
    ParseNode::bindSemanticPolicy(QoreValue(rv), policy);
    return rv;
}

FunctionalOperatorInterface* QoreSelectOperatorNode::getFunctionalIteratorImpl(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    return getFunctionalIteratorCommon<false>(value_type, xsink);
}


// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreSelectOperatorNode_select_str_storage("select operator expression");
QoreString& QoreSelectOperatorNode::select_str = QoreSelectOperatorNode_select_str_storage.value;

// if del is true, then the returned QoreString * should be selectd, if false, then it must not be
QoreString* QoreSelectOperatorNode::getAsString(bool& del, int foff, ExceptionSink *xsink) const {
    del = false;
    return &select_str;
}

int QoreSelectOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    qore_string_private::get(str)->concatAsciiName(select_str);
    return 0;
}

int QoreSelectOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    assert(!parse_context.typeInfo);
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    // check iterator expression
    QoreParseAnalysis iterator_analysis;
    QoreParseAnalysis select_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        iterator_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* iteratorTypeInfo = parse_context.typeInfo;

    // get element type for the iterator (works for both list<T> and iterator classes)
    const QoreTypeInfo* elementTypeInfo =
        QoreTypeInfo::getImplicitArgTypeForIterator(left, iteratorTypeInfo);

    parse_context.typeInfo = nullptr;
    {
        // set implicit argv arg type
        ParseImplicitArgTypeHelper pia(elementTypeInfo);
        // the code runs for each element with the element's index as $# (qore#5690)
        QoreParseContextFlagHelper element_flag(parse_context);
        element_flag.setFlags(PF_IMPLICIT_ELEMENT);
        // a $# in the code reads the index of this operator, not that of the code around it (qore#7270)
        QoreParseImplicitElementScope element_scope(parse_context);

        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        // qore#6288: see elementScope()
        qore_parse_decide_element_scopes(this, decideElementScopes);
        select_analysis = parse_context.analysis;
    }

    // use lazy evaluation if the iterator expression supports it
    iterator_func = dynamic_cast<FunctionalOperator*>(left.getInternalNode());

    const QoreTypeInfo* listType = elementTypeInfo ? qore_get_complex_list_type(elementTypeInfo) : autoListTypeInfo;

    // if iterator is a list or an iterator, then the return type is a list, otherwise it's the return type of the
    // iterated expression
    if (QoreTypeInfo::hasType(iteratorTypeInfo)) {
        if (QoreTypeInfo::isType(iteratorTypeInfo, NT_NOTHING)) {
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                "the iterator expression with the select operator (the first expression) has no value (NOTHING) " \
                "and therefore this expression will also return no value; update the expression to return a value " \
                "or use '%%disable-warning invalid-operation' in your code to avoid seeing this warning in the " \
                "future");
            parse_context.typeInfo = nothingTypeInfo;
        } else if (QoreTypeInfo::isType(iteratorTypeInfo, NT_LIST)) {
            parse_context.typeInfo = listType;
        } else {
            const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(iteratorTypeInfo);
            if (qc && qore_class_private::parseCheckCompatibleClass(qc, QC_ABSTRACTITERATOR)) {
                parse_context.typeInfo = listType;
            } else if (!QoreTypeInfo::returnsOnlySingleValues(iteratorTypeInfo)
                || QoreSquareBracketsRangeOperatorNode::isBufferSlice(left, iteratorTypeInfo)) {
                // an object can be an iterator, whose result is a list; the elements of a slice of a buffer are
                // iterated, so the result can be a list, while the slice itself is a buffer: no declared type
                parse_context.typeInfo = nullptr;
            } else {
                // a single value is the result, or there is none if the select expression does not accept it
                parse_context.typeInfo = get_or_nothing_type_check(iteratorTypeInfo);
            }
        }
    } else {
        parse_context.typeInfo = nullptr;
    }

    // If we have element type info, create a properly typed list
    if (parse_context.typeInfo == listTypeInfo && elementTypeInfo) {
        parse_context.typeInfo = qore_get_complex_list_type(elementTypeInfo);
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
        && select_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }

    return err;
}

QoreValue QoreSelectOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    FunctionalValueType value_type;
    std::unique_ptr<FunctionalOperatorInterface> f(getFunctionalIterator(value_type, xsink));
    if (*xsink || value_type == nothing)
        return QoreValue();

    ReferenceHolder<QoreListNode> rv(ref_rv && (value_type != single) ? new QoreListNode(f->getValueType()) : nullptr,
        xsink);
    if (*rv && qore_check_new_container_type(rv->getValueTypeInfo(), "list", xsink)) {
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

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE FunctionalOperatorInterface* QoreSelectOperatorNode::getFunctionalIteratorCommon(FunctionalValueType& value_type,
        ExceptionSink* xsink) const {
    if (iterator_func) {
        std::unique_ptr<FunctionalOperatorInterface> f(iterator_func->getFunctionalIterator(value_type, xsink));
        if (*xsink || value_type == nothing)
            return 0;
        return new QoreFunctionalSelectOperator<StrictBoolean>(this, f.release());
    }

    ValueEvalOptimizedRefHolder marg(left, xsink);
    if (*xsink)
        return 0;

    qore_type_t t = marg->getType();
    if (t != NT_LIST) {
        if (t == NT_OBJECT) {
            AbstractIteratorHelper h(xsink, "select operator",
                const_cast<QoreObject*>(marg->get<const QoreObject>()));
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
                return new QoreFunctionalSelectIteratorOperator<StrictBoolean>(this, temp, h, xsink);
            }
        }
        if (t == NT_NOTHING) {
            value_type = nothing;
            return 0;
        }

        value_type = single;
        return new QoreFunctionalSelectSingleValueOperator<StrictBoolean>(this, marg.getReferencedValue(), xsink);
    }

    value_type = list;
    return new QoreFunctionalSelectListOperator<StrictBoolean>(this, marg.takeReferencedNode<QoreListNode>(), xsink);
}

template <bool StrictBoolean>
bool QoreFunctionalSelectListOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
        if (cancel.check(xsink, QORE_SELECT_CANCEL_OP)) {
            return false;
        }
        if (!next())
            return true;

        // set offset in thread-local data for "$#"
        ImplicitElementHelper eh(index());
        SingleArgvContextHelper argv_helper(getReferencedValue(), xsink);

        // check if value can be selected
        // the temporaries of an element's condition are released at its end (qore#6288)
        QoreScopedEvalHolder result(select->right, select->elementScope(1), xsink);
        if (*xsink)
            return false;
        if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
            continue;

        val.setValue(getReferencedValue(), true);
        break;
    }
    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalSelectSingleValueOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    if (done)
        return true;

    done = true;

    // setup the implicit argument
    // a single value is the operator's only element: $# is 0, as for a list of one element (qore#5690)
    ImplicitElementHelper eh(0);
    SingleArgvContextHelper argv_helper(v.refSelf(), xsink);

    // check if value can be selected
    // the temporaries of an element's condition are released at its end (qore#6288)
        QoreScopedEvalHolder result(select->right, select->elementScope(1), xsink);
    if (*xsink)
        return false;
    if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
        return true;

    val.setValue(v, true);
    v.clear();
    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalSelectIteratorOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
        if (cancel.check(xsink, QORE_SELECT_CANCEL_OP)) {
            return false;
        }
        bool b = h.next(xsink);
        if (!b)
            return true;
        if (*xsink)
            return false;

        // set offset in thread-local data for "$#"
        ImplicitElementHelper eh(index++);

        // get the current value
        ValueHolder iv(h.getValue(xsink), xsink);
        if (*xsink)
            return false;
        // setup the implicit argument
        SingleArgvContextHelper argv_helper(iv->refSelf(), xsink);
        // check if value can be selected
        // the temporaries of an element's condition are released at its end (qore#6288)
        QoreScopedEvalHolder result(select->right, select->elementScope(1), xsink);
        if (*xsink)
            return false;
        if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
            continue;

        val.setValue(iv.release(), true);
        break;
    }
    return false;
}

template <bool StrictBoolean>
bool QoreFunctionalSelectOperator<StrictBoolean>::getNextImpl(ValueOptionalRefHolder& val, ExceptionSink* xsink) {
    while (true) {
        if (counts && cancel.check(xsink, QORE_SELECT_CANCEL_OP)) {
            return false;
        }
        ValueOptionalRefHolder iv(xsink);
        if (f->getNext(iv, xsink))
            return true;
        if (*xsink)
            return false;

        // set offset in thread-local data for "$#"
        ImplicitElementHelper eh(index++);

        // setup the implicit argument
        SingleArgvContextHelper argv_helper(iv->refSelf(), xsink);
        // check if value can be selected
        // the temporaries of an element's condition are released at its end (qore#6288)
        QoreScopedEvalHolder result(select->right, select->elementScope(1), xsink);
        if (*xsink)
            return false;
        if (!LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(*result))
            continue;

        iv.ensureReferencedValue();
        val.takeValueFrom(iv);
        break;
    }
    return false;
}

void QoreSelectOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreSelectOperatorNode* self = static_cast<QoreSelectOperatorNode*>(op);
    uint8_t v = 0;
    if (qore_expr_may_create_observable_temp(self->right)) {
        v |= 1u << 1;
    }
    self->element_scopes.set(v);
}
