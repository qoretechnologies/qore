/*
    QoreFoldlOperatorNode.cpp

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

#include <memory>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreFoldlOperatorNode_foldl_str_storage("foldl operator expression");
QoreString& QoreFoldlOperatorNode::foldl_str = QoreFoldlOperatorNode_foldl_str_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreFoldrOperatorNode_foldr_str_storage("foldr operator expression");
QoreString& QoreFoldrOperatorNode::foldr_str = QoreFoldrOperatorNode_foldr_str_storage.value;

static void set_analysis_foldl(QoreParseContext& parse_context,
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

static const QoreStringNode* get_string_join_separator(const QoreValue& fold_expr) {
    const auto* outer = dynamic_cast<const QorePlusOperatorNode*>(fold_expr.getInternalNode());
    if (!outer) {
        return nullptr;
    }
    const auto* arg2 = dynamic_cast<const QoreImplicitArgumentNode*>(outer->getRight().getInternalNode());
    const auto* inner = dynamic_cast<const QorePlusOperatorNode*>(outer->getLeft().getInternalNode());
    if (!arg2 || arg2->getOffset() != 1 || !inner) {
        return nullptr;
    }
    const auto* arg1 = dynamic_cast<const QoreImplicitArgumentNode*>(inner->getLeft().getInternalNode());
    // note: safe; a separator that is not a string node, also an inline short string, gives nullptr: the fold is not
    // made a join, and runs as written
    const auto* separator = dynamic_cast<const QoreStringNode*>(inner->getRight().getInternalNode());
    return arg1 && arg1->getOffset() == 0 ? separator : nullptr;
}

// if del is true, then the returned QoreString * should be foldld, if false, then it must not be
QoreString *QoreFoldlOperatorNode::getAsString(bool &del, int foff, ExceptionSink *xsink) const {
    del = false;
    return &foldl_str;
}

int QoreFoldlOperatorNode::getAsString(QoreString &str, int foff, ExceptionSink *xsink) const {
    qore_string_private::get(str)->concatAsciiName(foldl_str);
    return 0;
}

int QoreFoldlOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // code of the loop can run more than once, so a read in it can follow an assignment parsed after it (qore#5937)
    ParseDeferredScopeHelper deferred_scope;
    // the code may run for no element, and leave before its end; see ParseLoopAssignedStateHelper
    ParseLoopAssignedStateHelper loop_assigned_state;
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(right, parse_context);
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* iteratorTypeInfo = parse_context.typeInfo;

    // check iterated expression
    const QoreTypeInfo* expTypeInfo;
    {
        // set implicit argv arg type
        // FIXME: only works if the result of the fold operation results in the exact same type as the argument type
        const QoreTypeInfo* implicitArgType =
            QoreTypeInfo::getImplicitArgTypeForIterator(right, iteratorTypeInfo);

        // $2 is the next element (see evalImpl())
        ParseImplicitArgTypeHelper pia(implicitArgType, implicitArgType);
        // a fold does not set $#, so a $# in its expression is a parse error, also in the per-element code of an
        // enclosing operator or foreach statement (qore#5690, qore#803)
        QoreParseContextFlagHelper element_flag(parse_context);
        element_flag.unsetFlags(PF_IMPLICIT_ELEMENT);

        parse_context.typeInfo = nullptr;
        {
            QoreParseContextAnalysisHelper ah(parse_context);
            if (parse_init_value(left, parse_context) && !err) {
                err = -1;
            }
            // qore#6288: see elementScope()
            qore_parse_decide_element_scopes(this, decideElementScopes);
            left_analysis = parse_context.analysis;
        }
        expTypeInfo = parse_context.typeInfo;
    }

    // use lazy evaluation if the iterator expression supports it
    iterator_func = dynamic_cast<FunctionalOperator*>(right.getInternalNode());
    const QoreTypeInfo* element_type = QoreTypeInfo::getReturnComplexListOrNothing(iteratorTypeInfo);
    string_join = !q_env_is_set("QORE_DISABLE_AST_STRING_FOLD_JOIN")
        && element_type
        && QoreTypeInfo::parseReturns(element_type, NT_STRING) == QTI_IDENT
        && get_string_join_separator(left);

    // if "right" (iterator exp) is a list or an iterator, then the return type is expTypeInfo, otherwise it's the
    // return type of the iterated expression
    if (QoreTypeInfo::hasType(iteratorTypeInfo)) {
        if (QoreTypeInfo::isType(iteratorTypeInfo, NT_NOTHING)) {
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
                "the iterator expression with the foldl/r operator (the second expression) has no value (NOTHING) " \
                "and therefore this expression will also return no value; update the expression to return a value " \
                "or use '%%disable-warning invalid-operation' in your code to avoid seeing this warning in the " \
                "future");
            parse_context.typeInfo = nothingTypeInfo;
        } else if (QoreTypeInfo::isType(iteratorTypeInfo, NT_LIST)) {
            parse_context.typeInfo = expTypeInfo;
        } else {
            const QoreClass* qc = QoreTypeInfo::getUniqueReturnClass(iteratorTypeInfo);
            if (qc && qore_class_private::parseCheckCompatibleClass(qc, QC_ABSTRACTITERATOR)) {
                parse_context.typeInfo = expTypeInfo;
            } else if ((QoreTypeInfo::parseReturns(iteratorTypeInfo, NT_LIST) == QTI_NOT_EQUAL)
                && (QoreTypeInfo::parseReturns(iteratorTypeInfo, QC_ABSTRACTITERATOR) == QTI_NOT_EQUAL)) {
                parse_context.typeInfo = iteratorTypeInfo;
            }
        }
    }

    set_analysis_foldl(parse_context, left_analysis, right_analysis);
    return err;
}

QoreValue QoreFoldlOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
   return doFold(true, needs_deref, xsink);
}

QoreValue QoreFoldlOperatorNode::doFold(bool fwd, bool& needs_deref, ExceptionSink* xsink) const {
    FunctionalOperator::FunctionalValueType value_type;
    std::unique_ptr<FunctionalOperatorInterface> f(getFunctionalIterator(value_type, fwd, xsink));
    if (*xsink || value_type == FunctionalOperator::nothing)
        return QoreValue();

    // get first value
    ValueOptionalRefHolder iv(xsink);
    if (f->getNext(iv, xsink))
        return QoreValue();
    if (*xsink)
        return QoreValue();

    ValueHolder result(iv.takeReferencedValue(), xsink);

    if (string_join) {
        if (f->getNext(iv, xsink)) {
            return result.release();
        }
        if (*xsink) {
            return QoreValue();
        }

        const QoreStringNode* separator = get_string_join_separator(left);
        assert(separator);
        const QoreEncoding* encoding = separator->getEncoding();
        // note: the value can be held in inline short string storage, which has no QoreStringNode
        if (result->getType() == NT_STRING) {
            encoding = QoreStringDataHelper(*result).getEncoding();
        }
        QoreStringNodeHolder joined(new QoreStringNode(encoding));
        qore_string_private* joined_priv = qore_string_private::get(*joined);
        auto append_value = [&](const QoreValue& value) -> bool {
            if (value.getType() != NT_STRING) {
                return true;
            }
            // note: values can be held in inline short string storage, which has no
            // QoreStringNode; without materializing them the join would silently drop them
            QoreStringNodeValueHelper value_str(value);
            joined_priv->concat(*value_str, xsink);
            return !*xsink;
        };
        if (!append_value(*result)
                || joined_priv->concat(separator, xsink)
                || !append_value(*iv)) {
            return QoreValue();
        }

        size_t count = 2;
        while (true) {
            if (!(count % 100) && qore_check_cancel(xsink, "string fold join")) {
                return QoreValue();
            }
            if (f->getNext(iv, xsink)) {
                break;
            }
            if (*xsink || joined_priv->concat(separator, xsink) || !append_value(*iv)) {
                return QoreValue();
            }
            ++count;
        }
        return QoreValue(joined.release());
    }

    while (true) {
        // get next argument value
        if (f->getNext(iv, xsink))
            break;
        if (*xsink)
            return QoreValue();

        // create argument list for fold expression
        ReferenceHolder<QoreListNode> args(new QoreListNode(autoTypeInfo), xsink);
        args->push(result.release(), xsink);
        args->push(iv.takeReferencedValue(), xsink);
        ArgvContextHelper argv_helper(args.release(), xsink);
        if (elementScope(0)) {
            // the temporaries of an element are released at its end, before the next element (qore#6288)
            QoreStatementTempScope element_temps(xsink);
            result = left.eval(xsink);
        } else {
            result = left.eval(xsink);
        }
        if (*xsink) {
            return QoreValue();
        }
    }

    return result.release();
}

FunctionalOperatorInterface* QoreFoldlOperatorNode::getFunctionalIterator(
        FunctionalOperator::FunctionalValueType& value_type, bool fwd, ExceptionSink* xsink) const {
    // we can only use the iterator_func with foldl
    if (iterator_func && fwd)
        return iterator_func->getFunctionalIterator(value_type, xsink);

    return FunctionalOperatorInterface::getFunctionalIterator(value_type, right, fwd,
        fwd ? "foldl operator" : "foldr operator", xsink);
}

// if del is true, then the returned QoreString * should be derefed, if false, then it must not be
QoreString* QoreFoldrOperatorNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = false;
    return &foldr_str;
}

int QoreFoldrOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    qore_string_private::get(str)->concatAsciiName(foldr_str);
    return 0;
}

QoreValue QoreFoldrOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return doFold(false, needs_deref, xsink);
}

void QoreFoldlOperatorNode::decideElementScopes(AbstractQoreNode* op) {
    QoreFoldlOperatorNode* self = static_cast<QoreFoldlOperatorNode*>(op);
    uint8_t v = 0;
    if (qore_expr_may_create_observable_temp(self->left)) {
        v |= 1u << 0;
    }
    self->element_scopes.set(v);
}
