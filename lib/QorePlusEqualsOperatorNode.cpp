/*
    QorePlusEqualsOperatorNode.cpp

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
#include "qore/intern/QoreObjectIntern.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/ParseNode.h"
#include "qore/intern/QoreIRInterpreter.h"

#include <optional>

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QorePlusEqualsOperatorNode_op_str_storage("+= operator expression");
QoreString& QorePlusEqualsOperatorNode::op_str = QorePlusEqualsOperatorNode_op_str_storage.value;

namespace {
// how the += operator treats an lvalue type that does not hold a list at parse time
enum class plus_equals_lvalue_e {
    // the lvalue keeps its type
    KEEP,
    // the lvalue is assigned an integer value, which its type must accept
    INT,
    // the lvalue holds a char, which is added to as a one-character string: the lvalue is assigned a string value,
    // which its type must accept
    STRING,
    // the type is not known well enough; the operation is decided at runtime
    GENERIC,
};

// returns how the += operator treats the given lvalue type; for a reference the type that it refers to, as the
// operation is made on the referenced lvalue
plus_equals_lvalue_e get_plus_equals_lvalue_kind(const QoreTypeInfo* ti) {
    // a value of a type parameter has its bound, or a type known only at run time (qore#5774)
    if (const QoreTypeInfo* src = QoreTypeInfo::getTypeParameterSourceType(ti)) {
        ti = src;
    }
    if (QoreTypeInfo::isType(ti, NT_LIST)
        || QoreTypeInfo::isType(ti, NT_HASH)
        || QoreTypeInfo::isType(ti, NT_OBJECT)
        || QoreTypeInfo::isType(ti, NT_STRING)
        || QoreTypeInfo::isType(ti, NT_FLOAT)
        || QoreTypeInfo::isType(ti, NT_NUMBER)
        || QoreTypeInfo::isType(ti, NT_DATE)
        || QoreTypeInfo::isType(ti, NT_BINARY)) {
        return plus_equals_lvalue_e::KEEP;
    }
    if (QoreTypeInfo::isType(ti, NT_CHAR)) {
        return plus_equals_lvalue_e::STRING;
    }
    // if the lhs type is not one of the above types, there are 2 possibilities: the lvalue has no value, in which
    // case it takes the value of the right side, or if it's anything else it's converted to an integer, so we just
    // check if it can be assigned an integer value
    if (QoreTypeInfo::returnsSingle(ti) && !QoreTypeInfo::equal(ti, timeoutTypeInfo)) {
        return plus_equals_lvalue_e::INT;
    }
    return plus_equals_lvalue_e::GENERIC;
}
}

int QorePlusEqualsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    int err = 0;
    {
        QoreParseContextFlagHelper fh0(parse_context);
        fh0.setFlags(PF_FOR_ASSIGNMENT);
        parse_context.typeInfo = nullptr;
        err = parse_init_value(left, parse_context);
        ti = parse_context.typeInfo;
        fh0.preserveFlags(PF_NARROWED_TYPE);
    }
    if (!err) {
        err = checkLValue(left, parse_context.pflag);
    }

    // Track whether the RHS assigns, clears, or takes a reference to the root auto-container local of an element
    // lvalue (qore#10455)
    LocalVar* lhs_narrowed_lvar = qore_get_narrowed_lvalue_root_local(left);
    const uint64_t rhs_start_seq = lhs_narrowed_lvar ? parse_get_assignment_seq() : 0;
    const bool rhs_start_closure_use = lhs_narrowed_lvar ? lhs_narrowed_lvar->closureUse() : false;

    parse_context.typeInfo = nullptr;
    if (parse_init_value(right, parse_context) && !err) {
        err = -1;
    }
    const QoreTypeInfo* rightTypeInfo = parse_context.typeInfo;

    if (lhs_narrowed_lvar
            && (lhs_narrowed_lvar->parseAssignedSince(rhs_start_seq)
                || lhs_narrowed_lvar->parseClearedSince(rhs_start_seq)
                || (!rhs_start_closure_use && lhs_narrowed_lvar->closureUse()))) {
        ti = nullptr;
        lhs_narrowed_lvar->parseDropNarrowedLValue();
        ParseNarrowedTypeScope::note();
    }

    // Dereference reference types before type checking so that
    // reference<list<string>> is recognized as a list type
    const QoreTypeInfo* check_ti = ti;
    if (QoreTypeInfo::isReference(ti)) {
        const QoreTypeInfo* deref_ti = QoreTypeInfo::getReferenceTarget(ti);
        if (deref_ti) {
            check_ti = deref_ti;
        }
    }

    // A timeout is stored as an integer. Keep its unit for a date lvalue, as the binary operator does (#9473).
    timeout_rhs = (QoreTypeInfo::equal(rightTypeInfo, timeoutTypeInfo)
        || QoreTypeInfo::equal(rightTypeInfo, timeoutOrNothingTypeInfo))
        && QoreTypeInfo::parseReturns(check_ti, NT_DATE);

    // issue #5765 use getReturnComplexListOrNothing to handle or-nothing types (e.g., *list<int>)
    // so that list append operations on nested structures preserve type checking
    // Check if lvalue type returns a list (including *list types)
    const QoreTypeInfo* eti = QoreTypeInfo::getReturnComplexListOrNothing(check_ti);
    if (eti) {
        if (!QoreTypeInfo::parseReturns(rightTypeInfo, NT_LIST)) {
            bool elem_ok = (bool)QoreTypeInfo::parseAccepts(eti, rightTypeInfo);
            if (!elem_ok) {
                // Read compatibility rule (qore#10455)
                if (const QoreTypeInfo* inferred_ti = qore_get_read_inferred_type(right)) {
                    if (QoreTypeInfo::parseAccepts(eti, inferred_ti)) {
                        elem_ok = true;
                        ParseNarrowedTypeScope::note();
                    }
                }
            }
            if (!elem_ok) {
                QoreStringNode* edesc = new QoreStringNodeMaker(
                    "cannot append a value with type '%s' to a list with element type '%s'",
                    QoreTypeInfo::getName(rightTypeInfo), QoreTypeInfo::getName(eti));
                // Inspect the target itself; the right-hand expression can independently contain
                // a narrowed variable and set PF_NARROWED_TYPE.
                bool narrowed = qore_is_narrowed_lvalue(left);
                if (narrowed) {
                    edesc->concat("; the list's element type was inferred from an earlier assignment; "
                        "to use mixed types, include values of all needed types in that assignment, "
                        "or use list<auto!> to disable type narrowing for the variable; "
                        "note: %broken-narrowed-types will suppress this error but move it to runtime");
                }
                QoreDiagnosticMetadata metadata = qore_make_lvalue_type_diagnostic(left, eti, rightTypeInfo,
                    narrowed, "INCOMPATIBLE-LIST-ELEMENT-TYPE", "+=");
                qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", edesc,
                    metadata);
                if (!err) {
                    err = -1;
                }
            }
        }
    } else {
        // the parse-time checks are made on the plain type T of an or-nothing lvalue (*T): an operation that T
        // refuses can never succeed on *T; the error names the declared type, and the result type and the runtime
        // operation follow the declared type
        const QoreTypeInfo* plain_check_ti = get_or_nothing_base_type(check_ti);
        plus_equals_lvalue_e kind = get_plus_equals_lvalue_kind(check_ti);
        plus_equals_lvalue_e check_kind = plain_check_ti == check_ti
            ? kind
            : get_plus_equals_lvalue_kind(plain_check_ti);

        if (check_kind == plus_equals_lvalue_e::INT && check_lvalue_int(loc, ti, "+=") && !err) {
            err = -1;
        }
        if (check_kind == plus_equals_lvalue_e::STRING && check_lvalue_string(loc, ti, "+=") && !err) {
            err = -1;
        }
        // the warning is only given for the plain type: on an or-nothing lvalue, an operand such as NOTHING is
        // valid and expected
        if (kind == plus_equals_lvalue_e::KEEP && QoreTypeInfo::isType(ti, NT_STRING)
            && !QoreTypeInfo::canConvertToScalar(rightTypeInfo)) {
            QoreStringMaker desc("cannot mix string and %s types with the += operator",
                QoreTypeInfo::getName(rightTypeInfo));
            qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION,
                "INVALID-OPERATION", desc.c_str());
        }

        // an lvalue that converts the integer (ex: softbool) is assigned the converted sum and gives the value it
        // holds afterwards: the generic operator, with the lvalue's type as the result type (qore#6304)
        if (kind == plus_equals_lvalue_e::INT && qore_lvalue_converts_result(check_ti, NT_INT)) {
            kind = plus_equals_lvalue_e::KEEP;
        }
        // an inferred type (ParseNode::hasInferredType()) is no fact about the lvalue's value, which decides at runtime
        if (kind == plus_equals_lvalue_e::INT && valueHasInferredType(left)) {
            kind = plus_equals_lvalue_e::GENERIC;
        }
        if (kind == plus_equals_lvalue_e::INT) {
            parse_context.typeInfo = ti = bigIntTypeInfo;
            // the analysis left by the right operand describes that operand, not the result
            qore_set_result_parse_analysis(parse_context, ti);
            val = makeSpecialization<QoreIntPlusEqualsOperatorNode>();
            if (val.hasNode()) {
                auto* parse_node = dynamic_cast<ParseNode*>(val.getInternalNode());
                if (parse_node) {
                    parse_node->setParseAnalysis(parse_context.analysis);
                }
            }
            return err;
        }
        if (kind == plus_equals_lvalue_e::GENERIC) {
            ti = nullptr;
        }
    }
    parse_context.typeInfo = ti;
    // the analysis left by the right operand describes that operand, not the result
    qore_set_result_parse_analysis(parse_context, ti);
    if (getSemanticPolicy().needsFilter()) {
        const QoreTypeInfo* result_type = ti;
        const bool timeout = timeout_rhs;
        auto* replacement = static_cast<LexicalQorePlusEqualsOperatorNode*>(
            makeSpecialization<LexicalQorePlusEqualsOperatorNode>());
        replacement->ti = result_type;
        replacement->timeout_rhs = timeout;
        replacement->setParseAnalysis(parse_context.analysis);
        val = replacement;
    }
    return err;
}

QoreValue QorePlusEqualsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<false>(needs_deref, xsink);
}

QoreValue QorePlusEqualsOperatorNode::evalLexical(bool& needs_deref, ExceptionSink* xsink) const {
    return evalImplInternal<true>(needs_deref, xsink);
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE int QorePlusEqualsOperatorNode::plusEqualsOn(LValueHelper& v, QoreValue converted,
        ValueHolder& right_holder, QoreValue& result, ExceptionSink* xsink) const {
    if (!converted.isNothing()) [[unlikely]] {
        // a retry adds the value that an assignment of the first round took
        v.saveTemp(right_holder.release());
        right_holder = converted;
    } else if (v.hasOperandCopy()) [[unlikely]] {
        qore_plus_equals_take_operand_copy(v, right_holder);
    }

    // a container whose element or member types can bind a reference, or that the operation makes for an lvalue
    // with no value: the values added are checked with a probe before it is changed, and the store is made again
    // if the probe, or the assignment of the operation to an lvalue with no value, records references (qore#7391)
    std::optional<QoreReferenceBindProbe> probe;
    bool may_bind = false;
    qore_type_t vt = v.getType();
    if ((vt == NT_WEAKREF_HASH || vt == NT_WEAKREF_LIST) && !right_holder->isNothing()) [[unlikely]] {
        // the types of the container that the weak reference designates are the ones checked (qore#9641)
        if (v.viewWeakContainer()) {
            return -1;
        }
        vt = v.getType();
    }
    if ((((vt == NT_LIST || vt == NT_HASH) && qore_container_store_needs_probe(v.getValue(), *right_holder))
            || ((vt == NT_NOTHING || vt == NT_NULL) && (v.selectsUnionContainer()
                || QoreTypeInfo::storeNeedsProbe(v.getTypeInfo(), get_or_nothing_base_type(v.getTypeInfo()),
                    *right_holder, true, true)))
            || v.operandMayRunCode())
            && !right_holder->isNothing()) [[unlikely]] {
        LexicalSemanticPolicy policy;
        if constexpr (Lexical) {
            policy = getSemanticPolicy();
        }
        v.enableBindRetry();
        may_bind = true;
        QoreValue operand = *right_holder;
        if (qore_container_store_probe(v, operand, true, Lexical ? &policy : nullptr, probe)) {
            return -1;
        }
        // the values converted with no lock held take the place of the operand (qore#9670)
        if (operand.rawBits() != right_holder->rawBits()) {
            v.saveTemp(right_holder.release());
            right_holder = operand.refSelf();
        }
    } else if (right_holder->getType() == NT_OBJECT) [[unlikely]] {
        // the members of an object can have to be copied before they are added (qore#9641)
        v.enableBindRetry();
        may_bind = true;
    }

    // the implementation is shared with the other execution modes
    ValueHolder rv(xsink);
    if constexpr (Lexical) {
        rv = doPlusEqualsOnLValue(v, right_holder, xsink, getSemanticPolicy(), timeout_rhs);
    } else {
        rv = doPlusEqualsOnLValue(v, right_holder, xsink, timeout_rhs);
    }
    if (may_bind) [[unlikely]] {
        probe.reset();
        // an assignment of the operation (to an lvalue with no value) can leave the store to be made again, and so can
        // an object whose members are copied first
        if (v.isBindPending()) {
            return -1;
        }
    }
    if (*xsink) {
        return -1;
    }
    if (ref_rv) {
        result = rv.release();
    }
    return 0;
}

template <bool Lexical>
QORE_INTERN_ALWAYS_INLINE QoreValue QorePlusEqualsOperatorNode::evalImplInternal(bool& needs_deref,
        ExceptionSink* xsink) const {
    // the operand is a statement of its own where the other execution modes evaluate it so
    QoreMutationOperandHolder new_right(left, right, false, xsink);
    if (*xsink) {
        return QoreValue();
    }

    // we have to ensure that the value is referenced before the assignment in case the lvalue
    // is the same value, so it can be copied in the LValueHelper constructor
    new_right.ensureReferencedValue();
    // the reference is handed over to the lvalue when += stores the value; the holder is declared before the
    // LValueHelper so that a reference that it does not take is released after the lvalue's locks
    ValueHolder right_holder(new_right.takeReferencedValue(), xsink);

    QoreValue result;
    // the operation on the lvalue that the helper holds, inline on the normal path (plusEqualsOn()); made again in
    // a retry of the store (qore#7391)
    struct Op {
        const QorePlusEqualsOperatorNode* node;
        ValueHolder& right_holder;
        QoreValue& result;
        ExceptionSink* xsink;
        QORE_INTERN_ALWAYS_INLINE int operator()(LValueHelper& h, QoreValue converted) {
            return node->plusEqualsOn<Lexical>(h, converted, right_holder, result, xsink);
        }
    } op{this, right_holder, result, xsink};

    // the first run of the operation and an lvalue path whose keys are evaluated first are handled out of line
    // (qore#7391)
    if (store_mode.get() != QoreStorePathMode::Known) [[unlikely]] {
        qore_ast_store_slow(store_mode, left, xsink, false, op);
    } else {
        qore_ast_store<false>(left, xsink, false, nullptr, op);
    }
    return result;
}
