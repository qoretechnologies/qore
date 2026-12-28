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

//! returns true if a value of another type is converted to the type, or refused, wherever a value of the type is used
static bool is_converted_scalar_type(const QoreTypeInfo* ti) {
    return ti == bigIntTypeInfo || ti == floatTypeInfo || ti == boolTypeInfo;
}

//! returns true if no value of the type is a list, a buffer or an object, which can be an iterator
/** These are the values that FunctionalOperatorInterface::getFunctionalIterator() iterates
*/
static bool is_single_value_type(const QoreTypeInfo* ti) {
    if (!QoreTypeInfo::hasType(ti)) {
        return false;
    }
    for (const QoreReturnSpec& i : ti->return_vec) {
        // a type parameter can be any type
        if (i.spec.getTypeSpec() == QTS_TYPEPARAM || i.spec.getTypeSpec() == QTS_WILDCARD
                || i.spec.getTypeSpec() == QTS_INITIALIZER_FILTER) {
            return false;
        }
    }
    return !QoreTypeInfo::isReference(ti)
        && QoreTypeInfo::parseReturns(ti, NT_LIST) == QTI_NOT_EQUAL
        && QoreTypeInfo::parseReturns(ti, NT_BUFFER) == QTI_NOT_EQUAL
        && QoreTypeInfo::parseReturns(ti, NT_OBJECT) == QTI_NOT_EQUAL;
}

//! the types that a value in arithmetic, in a join or in a merge of hashes can have, as a set
/** FST_UNKNOWN if it can have another type
*/
enum FoldScalarTypes : unsigned {
    FST_UNKNOWN = 0, FST_NOTHING = 1, FST_BOOL = 2, FST_INT = 4, FST_FLOAT = 8, FST_STRING = 16, FST_HASH = 32,
    //! the types that only + takes, and only with the same type
    FST_JOINED = FST_STRING | FST_HASH
};

static unsigned get_fold_scalar_types(const QoreTypeInfo* ti) {
    return ti == bigIntTypeInfo ? FST_INT : ti == floatTypeInfo ? FST_FLOAT : ti == boolTypeInfo ? FST_BOOL
        : ti == bigIntOrNothingTypeInfo ? FST_INT | FST_NOTHING : ti == floatOrNothingTypeInfo ? FST_FLOAT | FST_NOTHING
        : ti == boolOrNothingTypeInfo ? FST_BOOL | FST_NOTHING : ti == stringTypeInfo ? FST_STRING
        : ti == autoHashTypeInfo ? FST_HASH : FST_UNKNOWN;
}

//! returns the declared type of an expression after it is parsed, or nullptr if it is not known
static const QoreTypeInfo* get_parsed_expression_type(const QoreValue& exp) {
    const ParseNode* node = exp.hasNode() ? dynamic_cast<const ParseNode*>(exp.getInternalNode()) : nullptr;
    if (!node) {
        return nullptr;
    }
    if (auto* call = dynamic_cast<const CallReferenceCallNode*>(node)) {
        // the call of a closure or call reference with a declared signature
        const QoreComplexCodeTypeInfo* code
            = QoreTypeInfo::getComplexCodeType(get_parsed_expression_type(call->getExp()));
        return code ? code->getReturnType() : nullptr;
    }
    const QoreTypeInfo* ti = node->getParseTypeInfo();
    // a nested fold has its type only in the analysis; that of a variable without a declared type can be the type of
    // its value at this place
    if (!ti && !dynamic_cast<const VarRefNode*>(node)
            && node->getParseAnalysis().hasFlag(QoreParseAnalysis::KnownTypeInfo)) {
        ti = node->getParseAnalysis().known_type;
    }
    // reading a reference gives the value of its target
    const QoreTypeInfo* target = ti ? QoreTypeInfo::getReferenceTarget(ti) : nullptr;
    return target ? target : ti;
}

//! returns the types that a fold expression of arithmetic operators, joined strings, literals, $1 and $2 can give
/** Called with the types that $1 and $2 can have.

    @param parsed false before the expression is parsed: any other expression gives FST_UNKNOWN; true after that: a
    variable, a constant, a call and any other expression gives its declared type if this is int, float or bool
*/
static unsigned get_fold_expression_types(const QoreValue& exp, unsigned arg1, unsigned arg2, bool parsed) {
    if (exp.getType() == NT_STRING) {
        return FST_STRING;
    }
    if (!exp.hasNode()) {
        qore_type_t t = exp.getType();
        return t == NT_INT ? FST_INT : t == NT_FLOAT ? FST_FLOAT : t == NT_BOOLEAN ? FST_BOOL : FST_UNKNOWN;
    }
    const AbstractQoreNode* node = exp.getInternalNode();
    if (auto* arg = dynamic_cast<const QoreImplicitArgumentNode*>(node)) {
        return !arg->getOffset() ? arg1 : arg->getOffset() == 1 ? arg2 : FST_UNKNOWN;
    }
    if (dynamic_cast<const QoreLogicalAndOperatorNode*>(node)
            || dynamic_cast<const QoreLogicalNotOperatorNode*>(node)) {
        // this includes ||
        return FST_BOOL;
    }
    if (auto* minus = dynamic_cast<const QoreUnaryMinusOperatorNode*>(node)) {
        unsigned t = get_fold_expression_types(minus->getExp(), arg1, arg2, parsed);
        return !t || t & FST_JOINED ? FST_UNKNOWN : (t & FST_FLOAT) | (t & ~FST_FLOAT ? FST_INT : 0);
    }
    if (auto* choice = dynamic_cast<const QoreQuestionMarkOperatorNode*>(node)) {
        unsigned a = get_fold_expression_types(choice->get(1), arg1, arg2, parsed);
        unsigned b = get_fold_expression_types(choice->get(2), arg1, arg2, parsed);
        return a && b ? a | b : FST_UNKNOWN;
    }
    if (auto* bit_not = dynamic_cast<const QoreBinaryNotOperatorNode*>(node)) {
        unsigned t = get_fold_expression_types(bit_not->getExp(), arg1, arg2, parsed);
        return !t || t & FST_JOINED ? FST_UNKNOWN : FST_INT;
    }
    bool int_operator = dynamic_cast<const QoreModuloOperatorNode*>(node)
        || dynamic_cast<const QoreBinaryAndOperatorNode*>(node) || dynamic_cast<const QoreBinaryOrOperatorNode*>(node)
        || dynamic_cast<const QoreBinaryXorOperatorNode*>(node)
        || dynamic_cast<const QoreShiftLeftOperatorNode*>(node)
        || dynamic_cast<const QoreShiftRightOperatorNode*>(node);
    bool division = dynamic_cast<const QoreDivisionOperatorNode*>(node);
    bool plus = dynamic_cast<const QorePlusOperatorNode*>(node);
    if (!int_operator && !division && !plus && !dynamic_cast<const QoreMinusOperatorNode*>(node)
            && !dynamic_cast<const QoreMultiplicationOperatorNode*>(node)) {
        // any other operator, a call, a variable, ...
        const QoreTypeInfo* ti = parsed ? get_parsed_expression_type(exp) : nullptr;
        return ti == softBigIntTypeInfo ? FST_INT : ti == softFloatTypeInfo ? FST_FLOAT
            : ti == softBoolTypeInfo ? FST_BOOL : get_fold_scalar_types(ti);
    }
    auto* op = static_cast<const QoreBinaryOperatorNode<>*>(node);
    unsigned l = get_fold_expression_types(op->getLeft(), arg1, arg2, parsed);
    unsigned r = get_fold_expression_types(op->getRight(), arg1, arg2, parsed);
    if (!l || !r) {
        return FST_UNKNOWN;
    }
    if ((l | r) & FST_JOINED) {
        return plus && ((l | r) == FST_STRING || (l | r) == FST_HASH) ? l : FST_UNKNOWN;
    }
    if (int_operator) {
        return FST_INT;
    }
    unsigned rv = 0;
    for (unsigned a = FST_NOTHING; a <= FST_FLOAT; a <<= 1) {
        for (unsigned b = FST_NOTHING; b <= FST_FLOAT; b <<= 1) {
            if (!(l & a) || !(r & b)) {
                continue;
            }
            if ((a | b) & FST_FLOAT || (division && (a | b) != FST_INT)) {
                rv |= FST_FLOAT;
            } else if ((a | b) & FST_INT) {
                rv |= FST_INT;
            } else if ((a | b) == FST_NOTHING) {
                rv |= FST_NOTHING;
            } else {
                // a bool with a bool or with no value
                return FST_UNKNOWN;
            }
        }
    }
    return rv;
}

//! returns true if values of other types are converted to the type
static bool is_soft_type(const QoreTypeInfo* ti) {
    for (const QoreTypeInfo* soft_type : {softBigIntTypeInfo, softFloatTypeInfo, softNumberTypeInfo, softBoolTypeInfo,
            softStringTypeInfo, softCharTypeInfo, softBinaryTypeInfo, softDateTypeInfo, softListTypeInfo,
            softAutoListTypeInfo, softBigIntOrNothingTypeInfo, softFloatOrNothingTypeInfo, softNumberOrNothingTypeInfo,
            softBoolOrNothingTypeInfo, softStringOrNothingTypeInfo, softCharOrNothingTypeInfo,
            softBinaryOrNothingTypeInfo, softDateOrNothingTypeInfo, softListOrNothingTypeInfo,
            softAutoListOrNothingTypeInfo}) {
        if (ti == soft_type) {
            return true;
        }
    }
    return QoreTypeInfo::isSoftListType(ti);
}

//! returns true if a fold expression always gives $1 or $2 as it is, as in $1.size() > $2.size() ? $1 : $2
static bool fold_selects_element(const QoreValue& exp) {
    if (!exp.hasNode()) {
        return false;
    }
    if (auto* arg = dynamic_cast<const QoreImplicitArgumentNode*>(exp.getInternalNode())) {
        return !arg->getOffset() || arg->getOffset() == 1;
    }
    auto* choice = dynamic_cast<const QoreQuestionMarkOperatorNode*>(exp.getInternalNode());
    return choice && fold_selects_element(choice->get(1)) && fold_selects_element(choice->get(2));
}

//! returns the types that a fold expression can give in any step
/** @param element_types the types of the elements
    @param arg_types returns the types that $1 can have in any step if the return value is not FST_UNKNOWN
    @param parsed see get_fold_expression_types()
*/
static unsigned get_fold_step_types(const QoreValue& exp, unsigned element_types, unsigned& arg_types, bool parsed) {
    arg_types = element_types;
    while (arg_types) {
        unsigned rv = get_fold_expression_types(exp, arg_types, element_types, parsed);
        if (!rv || (arg_types | rv) == arg_types) {
            return rv;
        }
        arg_types |= rv;
    }
    return FST_UNKNOWN;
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
    // the type of the elements
    const QoreTypeInfo* implicitArgType = QoreTypeInfo::getImplicitArgTypeForIterator(right, iteratorTypeInfo);
    // $1 is the first element only at first, and then the result so far: the types that it can have in any step
    const unsigned element_types = get_fold_scalar_types(implicitArgType);
    unsigned arg_types;
    const unsigned result_types = get_fold_step_types(left, element_types, arg_types, false);
    // every result is an element of the list if the expression only selects one, whatever the type of the elements is
    const bool selects_element = QoreTypeInfo::getReturnComplexListOrNothing(iteratorTypeInfo)
        && !is_soft_type(implicitArgType) && fold_selects_element(left);
    // elements that can be no value: with $1 of their type, the type that the expression is parsed with decides below,
    // so that no value is refused in a hash or list literal only if the expression has a declared type
    unsigned fold_types = result_types;
    if (element_types & FST_NOTHING && arg_types == element_types) {
        fold_types = FST_UNKNOWN;
    }
    {
        // set implicit argv arg type
        // $2 is the next element (see evalImpl()); $1 has the type of the elements only if every result has it, and is
        // auto otherwise, as for an untyped list
        ParseImplicitArgTypeHelper pia(!implicitArgType || selects_element
            || (result_types && arg_types == element_types) ? implicitArgType : autoTypeInfo, implicitArgType);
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
        if (!result_types && !err) {
            // the types of the result with the declared types of variables, constants and calls in the parsed
            // expression; these never decide the type of $1, as a declared int, float or bool can have a value that is
            // converted only at its use.  In this block, in case that a node asks $1 or $2 for the type: these ask the
            // parse context
            unsigned step_types;
            fold_types = get_fold_step_types(left, element_types, step_types, true);
        }
    }

    // use lazy evaluation if the iterator expression supports it
    iterator_func = dynamic_cast<FunctionalOperator*>(right.getInternalNode());
    const QoreTypeInfo* element_type = QoreTypeInfo::getReturnComplexListOrNothing(iteratorTypeInfo);
    string_join = !q_env_is_set("QORE_DISABLE_AST_STRING_FOLD_JOIN")
        && element_type
        && QoreTypeInfo::parseReturns(element_type, NT_STRING) == QTI_IDENT
        && get_string_join_separator(left);

    // the fold of one element is the element as it is, and that of no element is no value: the type of the fold
    // expression is the type of the result only if the elements have it as well
    if (QoreTypeInfo::hasType(iteratorTypeInfo) && QoreTypeInfo::isType(iteratorTypeInfo, NT_NOTHING)) {
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
            "the iterator expression with the foldl/r operator (the second expression) has no value (NOTHING) " \
            "and therefore this expression will also return no value; update the expression to return a value " \
            "or use '%%disable-warning invalid-operation' in your code to avoid seeing this warning in the " \
            "future");
        parse_context.typeInfo = nothingTypeInfo;
    } else if (is_single_value_type(iteratorTypeInfo)) {
        // the fold of a value that is no list and no iterator is the value
        parse_context.typeInfo = iteratorTypeInfo;
        single_source = QoreTypeInfo::parseReturns(iteratorTypeInfo, NT_NOTHING) == QTI_NOT_EQUAL;
    } else if (QoreTypeInfo::hasType(iteratorTypeInfo)
            && QoreTypeInfo::parseReturns(iteratorTypeInfo, NT_LIST) == QTI_NOT_EQUAL
            && QoreTypeInfo::parseReturns(iteratorTypeInfo, QC_ABSTRACTITERATOR) == QTI_NOT_EQUAL) {
        // an object of a class that is no iterator, but a subclass can be one: the object or the fold of its elements
        parse_context.typeInfo = nullptr;
    } else if (is_soft_type(expTypeInfo)) {
        // a value of a soft type is a converted one, but a single element is returned as it is; compiled code reads a
        // value by the declared type without a conversion in some places, such as an element of a list literal that
        // select iterates
        parse_context.typeInfo = nullptr;
    } else if (fold_types == FST_INT || fold_types == FST_FLOAT || fold_types == FST_BOOL) {
        // every step gives this type; a single element of another type is converted or refused where it is used
        parse_context.typeInfo = fold_types == FST_INT ? bigIntTypeInfo
            : fold_types == FST_FLOAT ? floatTypeInfo : boolTypeInfo;
    } else if (is_converted_scalar_type(expTypeInfo)) {
        // the operators around the fold compute with this type: ((foldl float($1) + float($2), l) / 2) with l = (7,)
        // is 3.5
        parse_context.typeInfo = expTypeInfo;
    } else if (QoreTypeInfo::hasType(expTypeInfo) && QoreTypeInfo::hasType(implicitArgType)
            && (QoreTypeInfo::equal(expTypeInfo, implicitArgType)
                || (!is_soft_type(implicitArgType)
                    && QoreTypeInfo::equal(expTypeInfo, get_or_nothing_type_check(implicitArgType))))) {
        parse_context.typeInfo = get_or_nothing_type_check(expTypeInfo);
    } else {
        parse_context.typeInfo = nullptr;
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

    // the elements of a source that counts them itself are counted there; the first one has been taken
    const bool counts = !fwd || FunctionalOperator::mustCount(iterator_func);
    QoreElementCancelCheck cancel(1);
    while (true) {
        if (counts && cancel.check(xsink, QORE_FOLD_CANCEL_OP)) {
            return QoreValue();
        }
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
