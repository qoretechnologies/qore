/* -*- indent-tabs-mode: nil -*- */
/*
    QoreParseHashNode.cpp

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
#include "qore/intern/QoreParseHashNode.h"
#include "qore/intern/QoreTypeDeclPin.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/QoreHashObjectDereferenceOperatorNode.h"
#include "qore/intern/SelfVarrefNode.h"
#include "qore/intern/StaticClassVarRefNode.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreAmbientDateLiteral.h"
#include "qore/intern/typed_hash_decl_private.h"

//! Returns false if the type of a value surely names no user declaration
/** the type of an enum value names its declaration, while the type code is that of its base type
*/
static inline bool qore_value_type_may_name_decl(const QoreValue& v) {
    if (v.isEnum()) {
        return true;
    }
    switch (v.getType()) {
        case NT_NOTHING:
        case NT_NULL:
        case NT_INT:
        case NT_FLOAT:
        case NT_BOOLEAN:
        case NT_STRING:
        case NT_NUMBER:
        case NT_DATE:
        case NT_BINARY:
            return false;
        default:
            break;
    }
    return true;
}

namespace {
class LexicalParseHashNode : public QoreParseHashNode {
public:
    using QoreParseHashNode::QoreParseHashNode;
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreParseHashNode* QoreParseHashNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        bool curly) {
    auto* node = policy.needsFilter() ? static_cast<QoreParseHashNode*>(new LexicalParseHashNode(loc, curly))
        : new QoreParseHashNode(loc, curly);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

QoreParseHashNode* QoreParseHashNode::bindSource(QoreParseHashNode* node, LexicalSemanticPolicy policy) {
    assert(!node->parse_init && !node->semantic_policy_bound);
    if (policy.needsFilter()) {
        auto* replacement = create(policy, node->loc, node->curly);
        replacement->keys.swap(node->keys);
        replacement->values.swap(node->values);
        replacement->lvec.swap(node->lvec);
        replacement->kmap.swap(node->kmap);
        replacement->parse_error = node->parse_error;
        node->deref(nullptr);
        return replacement;
    }
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

QoreParseHashNode* QoreParseHashNode::copyBackground(const QoreParseHashNode& old, ExceptionSink* xsink) {
    auto* node = old.generic ? old.copyGenericBackground(xsink) : old.getSemanticPolicy().needsFilter()
        ? static_cast<QoreParseHashNode*>(new LexicalParseHashNode(old, xsink)) : new QoreParseHashNode(old, xsink);
    node->copySemanticPolicy(old);
    return node;
}

static bool qore_parse_hash_literal_value_may_be_nothing(const QoreValue& v) {
    if (v.getType() == NT_VARREF) {
        const VarRefNode* vr = v.get<const VarRefNode>();
        qore_var_t vt = vr->getType();
        if ((vt == VT_LOCAL || vt == VT_CLOSURE || vt == VT_LOCAL_TS) && vr->ref.id) {
            return true;
        }
        if ((vt == VT_GLOBAL || vt == VT_THREAD_LOCAL) && vr->ref.var) {
            return true;
        }
    }

    if (v.hasNode()) {
        const AbstractQoreNode* node = v.getInternalNode();
        if (dynamic_cast<const QoreHashObjectDereferenceOperatorNode*>(node)) {
            // Hash and hashdecl member lookup can return NOTHING even when the
            // declared member type is non-optional, because hashdecl slots are not
            // implicitly materialized.
            return true;
        }

        if (dynamic_cast<const SelfVarrefNode*>(node) || dynamic_cast<const StaticClassVarRefNode*>(node)) {
            // Class members and static class vars can also be unassigned at
            // runtime despite a non-optional declared type.
            return true;
        }
    }

    return false;
}

//! returns true if a foldl or foldr operator can give no value although the type found by the parser shows one
/** foldl or foldr over an empty list has no value.  Only the parse initialization of the operator finds out if this can
    be, so this must not be called before it
*/
static bool qore_parse_hash_literal_fold_may_give_nothing(const QoreValue& v) {
    const auto* fold = v.hasNode() ? dynamic_cast<const QoreFoldlOperatorNode*>(v.getInternalNode()) : nullptr;
    return fold && fold->mayGiveNothing();
}

void QoreParseHashNode::finalizeBlock(int sline, int eline) {
    QoreProgramLocation tl(sline, eline);
    if (tl.getFile() == loc->getFile()
        && tl.getSource() == loc->getSource()
        && (sline != loc->start_line || eline != loc->end_line)) {
        loc = qore_program_private::get(*getProgram())->getLocation(*loc, sline, eline);
    }
}

int QoreParseHashNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    assert(keys.size() == values.size());
    bool needs_eval = false;
    // the date literals without a zone met before the keys and values: qcc keeps them for the zone of the process that
    // runs the code (QoreAmbientDateLiteral)
    unsigned ambient_dates = qore_parse_ambient_date_literals;

    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);

    // initialize value type vector
    vtypes.resize(keys.size());

    // try to find a common value type, if any
    bool vcommon = false;

    const QoreTypeInfo* expected_hash_type = parse_context.expected_type_info;
    // the value type of the hash that this literal is stored in, if it is the value stored (issue #5782)
    const QoreTypeInfo* target_value_type = nullptr;
    if (parse_context.target_value == this) {
        target_value_type = QoreTypeInfo::getUniqueReturnComplexHash(parse_context.target_type);
        if (!target_value_type) {
            target_value_type = QoreTypeInfo::getReturnComplexHashOrNothing(parse_context.target_type);
        }
    }
    const QoreTypeInfo* expected_hash_value_type = expected_hash_type
        ? QoreTypeInfo::getUniqueReturnComplexHash(expected_hash_type)
        : nullptr;
    if (!expected_hash_value_type && expected_hash_type) {
        expected_hash_value_type = QoreTypeInfo::getReturnComplexHashOrNothing(expected_hash_type);
    }
    const TypedHashDecl* expected_hash_decl = expected_hash_type
        ? QoreTypeInfo::getTypedHash(expected_hash_type)
        : nullptr;

    int err = 0;

    for (size_t i = 0; i < keys.size(); ++i) {
        QoreValue p = keys[i];
        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = nullptr;
        if (parse_init_value(keys[i], parse_context) && !err) {
            err = -1;
        }
        const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;

        // a constant key with a NUL character cannot be a hash key, which is an error when the code is compiled
        if (keys[i].isValue()) {
            if (QoreStringNode* desc = QoreHashKeyHelper::getConstKeyNulError(keys[i])) {
                parseException(*lvec[i], "HASH-KEY-ERROR", desc);
                if (!err) {
                    err = -1;
                }
            }
        }

        if (!p.isEqualValue(keys[i]) && (!keys[i] || keys[i].isValue())) {
            // a key that cannot be converted to the default encoding raises an error when the hash is evaluated
            std::string key;
            if (!QoreHashKeyHelper::getConstKey(keys[i], key)) {
                checkDup(lvec[i], key.c_str());
            }
        } else if (!needs_eval && keys[i] && keys[i].needsEval()) {
            needs_eval = true;
        }

        if (!QoreTypeInfo::canConvertToScalar(argTypeInfo)) {
            QoreStringMaker str("key number %ld (starting from 0) in the hash is ", i);
            argTypeInfo->doNonStringWarning(lvec[i], str.c_str());
        }

        const QoreTypeInfo* expected_value_type = expected_hash_value_type;
        std::string const_key;
        if (expected_hash_decl && keys[i].getType() == NT_STRING
                && !QoreHashKeyHelper::getConstKey(keys[i], const_key)) {
            const HashDeclMemberInfo* m = typed_hash_decl_private::get(*expected_hash_decl)->findMember(
                const_key.c_str());
            if (m) {
                expected_value_type = m->getTypeInfo();
            }
        }

        bool typed_varref_may_be_nothing = false;
        typed_varref_may_be_nothing = qore_parse_hash_literal_value_may_be_nothing(values[i]);

        parse_context.typeInfo = nullptr;
        parse_context.expected_type_info = expected_value_type;
        {
            // the value is the value stored in the hash that this literal is stored in, if any (issue #5782)
            QoreParseTargetHelper target(parse_context, values[i], target_value_type);
            if (parse_init_value(values[i], parse_context) && !err) {
                err = -1;
            }
        }
        vtypes[i] = parse_context.typeInfo;
        typed_varref_may_be_nothing = typed_varref_may_be_nothing
            || qore_parse_hash_literal_value_may_be_nothing(values[i]);
        // a fold that may give no value has the type of a call that returns the value or nothing: the type found by the
        // parser stays the type of the value, whatever type the value has when the code runs
        if (vtypes[i] && !typed_varref_may_be_nothing && qore_parse_hash_literal_fold_may_give_nothing(values[i])) {
            vtypes[i] = get_or_nothing_type_check(vtypes[i]);
        }

        // a date of the other subtype than the value type of the hash that the literal is stored in is a parse
        // error, as for an assignment (issue #5782)
        if (QoreTypeInfo::isDateSubtypeMismatch(target_value_type, vtypes[i])) {
            QoreStringNode* desc = new QoreStringNode("the value of ");
            std::string key;
            if (keys[i].isValue() && !QoreHashKeyHelper::getConstKey(keys[i], key)) {
                desc->sprintf("key '%s'", key.c_str());
            } else {
                desc->sprintf("key number %zu (starting from 0)", i);
            }
            desc->sprintf(" in the hash is type '%s', but the hash expects '%s'", QoreTypeInfo::getName(vtypes[i]),
                QoreTypeInfo::getName(target_value_type));
            parseException(*lvec[i], "PARSE-TYPE-ERROR", desc);
            if (!err) {
                err = -1;
            }
        }

        // For lvalue-like refs, clear type info to prevent baking declared or
        // narrowed types into the hash literal; the actual runtime value may
        // be NOTHING, so the type must be determined at runtime.
        if (vtypes[i] && typed_varref_may_be_nothing) {
            vtypes[i] = nullptr;
        }
        if (vtypes[i] && expected_value_type
                && QoreTypeInfo::parseAcceptsReturns(expected_value_type, NT_NOTHING)
                && values[i].needsEval()) {
            vtypes[i] = nullptr;
        }

        //printd(5, "QoreParseHashNode::parseInitImpl() this: %p i: %d key type '%s': value type '%s'\n",
        //    this, i, keys[i].getFullTypeName(), values[i].getFullTypeName());

        // the value type of the container is that of the run-time values: a date has no subtype then, while the
        // type of each value keeps it (call arguments are checked with it) (issue #5722)
        if (!i) {
            if (vtypes[0] && vtypes[0] != anyTypeInfo) {
                vtype = QoreTypeInfo::getRuntimeValueType(vtypes[0]);
                vcommon = true;
            }
        } else if (vcommon) {
            const QoreTypeInfo* vt = QoreTypeInfo::getRuntimeValueType(vtypes[i]);
            // the common type of a type parameter and another type is not known before the type parameter is
            // substituted (QoreTypeInfo::matchCommonType() would treat the type parameter as NOTHING and give the
            // or-nothing type of the other type): the container's value type is then auto (qore#6000)
            if (vt != vtype && (qore_type_contains_type_parameter(vtype) || qore_type_contains_type_parameter(vt))) {
                vtype = nullptr;
                vcommon = false;
            } else if (!QoreTypeInfo::matchCommonType(vtype, vt)) {
                vcommon = false;
            }
        }

        if (!needs_eval && values[i].needsEval()) {
            needs_eval = true;
        }
    }

    // a hash with such a literal is made when the code runs, not folded here: a folded hash would be a value, and an
    // operator with it would be folded with the zone of the compiler (qore#8045)
    if (qore_parse_ambient_date_literals != ambient_dates) {
        needs_eval = true;
    }

    kmap.clear();
    parse_context.expected_type_info = expected_hash_type;

    // issue #2791: when performing type folding, do not set to type "any" but rather use "auto"
    if (vtype && vtype != anyTypeInfo) {
        typeInfo = parse_context.typeInfo = qore_get_complex_hash_type(vtype);
    } else if (expected_hash_value_type) {
        // Inference would otherwise lock to autoHashTypeInfo; use the
        // lvalue's expected hash value-type as the narrowing target
        // when the caller supplied a hint.  Runtime coercion (softint,
        // softstring, per-value acceptInputKey softening) happens
        // during the hash store path, so adopting the expected type
        // is safe: if values don't fit at runtime, the existing accept
        // logic raises.  Keep the full hash value type, including
        // or-nothing element types such as `hash<string, *hash<auto>>`;
        // otherwise valid optional hash slots reject NOTHING.
        // See design/parser-lvalue-type-propagation.md.
        vtype = expected_hash_value_type;
        typeInfo = parse_context.typeInfo = qore_get_complex_hash_type(expected_hash_value_type);
    } else {
        typeInfo = autoHashTypeInfo;
        // issue #3740: must set to auto type info to avoid type stripping
        vtype = autoTypeInfo;
        // issue #2647: allow an empty hash to be assigned to any complex hash (but not hashdecls)
        // it will get folded at runtime into the desired type in any case
        parse_context.typeInfo = vtypes.empty() ? emptyHashTypeInfo : autoHashTypeInfo;
    }

    printd(5, "QoreParseHashNode::parseInitImpl() this: %p type: %s (%s)\n", this,
        QoreTypeInfo::getName(parse_context.typeInfo), QoreTypeInfo::getName(typeInfo));

    // the analysis left by the last key or value initialized above describes that value, not the hash
    qore_set_result_parse_analysis(parse_context, parse_context.typeInfo);

    if (err) {
        parse_error = true;
        return err;
    }

    if (qore_type_contains_type_parameter(vtype)) {
        // the hash that a literal in a generic callable creates has the type argument of the call in place of the
        // type parameter, so it cannot be created here; other literals keep their code path (issue #5872)
        ReferenceHolder<> holder(this, nullptr);
        QoreParseHashNode* generic_hash = getSemanticPolicy().needsFilter()
            ? static_cast<QoreParseHashNode*>(new QoreGenericParseHashNode<true>(*this))
            : new QoreGenericParseHashNode<false>(*this);
        generic_hash->setParseAnalysis(parse_context.analysis);
        val = generic_hash;
        return 0;
    }

    if (needs_eval) {
        return 0;
    }

    // evaluate immediately
    SimpleRefHolder<QoreParseHashNode> holder(this);
    ExceptionSink xsink;
    ValueEvalOptimizedRefHolder rv(this, &xsink);
    if (xsink) {
        // an exception raised while folding a literal is a parse error at the literal; it must be reported with
        // the parse diagnostics, never printed as an unhandled exception when the local sink goes out of scope
        qore_program_private::addParseException(getProgram(), xsink, loc);
        parse_error = true;
        holder.release();
        return -1;
    }
    QoreValue result = rv.takeReferencedValue();
    // only use parse-time folding if we got a valid result
    // (constants may not be fully resolved at parse time, resulting in NOTHING)
    if (!result.isNothing()) {
        val = result;
        parse_context.typeInfo = val.getFullTypeInfo();
        qore_set_result_parse_analysis(parse_context, parse_context.typeInfo);
        return 0;
    }
    // constants not resolved - skip parse-time folding, let runtime handle it
    holder.release();
    return 0;
}

QoreValue QoreParseHashNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

template <bool Lexical, bool Generic>
QoreValue QoreParseHashNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    assert(keys.size() == values.size());

    // the value type in a generic callable has the type argument of the call in place of the type parameter
    // (issue #5872); the code of the other literals uses the node's value type as before
    const QoreTypeInfo* generic_vtype = nullptr;
    if (Generic) {
        generic_vtype = qore_substitute_type_params_if_needed(this->vtype);
        if (qore_check_new_container_type(generic_vtype, "hash", xsink)) {
            needs_deref = false;
            return QoreValue();
        }
    }

    // Use the parse-time narrowed value type when available so
    // setKeyValue triggers per-value softening (softint, softstring,
    // ...) on insert — matches what the IR lowering path already
    // does via `createMakeHashConstKeys(..., parse_ti)` at
    // lib/QoreIRLowering.cpp:7869.  Without this, AST-mode execution
    // would build a hash<auto> at runtime even when the parser
    // narrowed the node's typeInfo via the lvalue-hint channel — see
    // design/parser-lvalue-type-propagation.md.  Falls back to
    // autoTypeInfo when the parser left vtype as auto/null/any, and
    // the tail block below derives complexTypeInfo from runtime-
    // inferred values as before (issue #2106).
    const bool parse_time_narrowed = Generic
        ? (generic_vtype && generic_vtype != autoTypeInfo && generic_vtype != anyTypeInfo)
        : (this->vtype
            && this->vtype != autoTypeInfo
            && this->vtype != anyTypeInfo);

    ReferenceHolder<QoreHashNode> h(
        new QoreHashNode(parse_time_narrowed ? (Generic ? generic_vtype : this->vtype) : autoTypeInfo),
        xsink);

    // issue #2106 we must calculate the runtime type again because lvalues can return NOTHING despite their declared
    // type
    const QoreTypeInfo* vtype = nullptr;
    // try to find a common value type, if any
    bool vcommon = false;

    for (size_t i = 0; i < keys.size(); ++i) {
        ValueEvalOptimizedRefHolder k(keys[i], xsink);
        if (xsink && *xsink) {
            needs_deref = false;
            return QoreValue();
        }
        // a key borrowed from a variable is pinned while the value is evaluated, which can reassign the variable and
        // free the key before it is used (qore#8997)
        QoreBorrowedValuePin key_pin(k, keys[i].needsEval() && values[i].needsEval());

        ValueEvalOptimizedRefHolder v(values[i], xsink);
        if (xsink && *xsink) {
            needs_deref = false;
            return QoreValue();
        }

        const QoreTypeInfo* vt = v->getFullTypeInfo();
        const QoreTypeInfo* old_vtype = vtype;

        if (!i) {
            vtype = vt;
            vcommon = true;
        } else if (vcommon && !QoreTypeInfo::matchCommonType(vtype, vt)) {
            vcommon = false;
        }
        // the hash keeps the declarations that the type names until the type is used the last time: the value can be
        // replaced by the value of an equal key, or be stored without its type (issue #6419)
        if (vtype != old_vtype && qore_value_type_may_name_decl(*v)) {
            qore_hash_private::get(**h)->pinCommonType(vtype);
        }

        // hash keys are stored in the default encoding; a key in another encoding is converted
        QoreHashKeyHelper key(*k, xsink);
        if (*xsink) {
            needs_deref = false;
            return QoreValue();
        }

        // issue #2791: ensure that type folding is performed at the source if necessary
        QoreValue val = v.takeReferencedValue();
        //printd(5, "QoreParseHashNode::evalImpl() '%s' this->vtype: '%s' (c: %d) vt: '%s' (c: %d)\n",
        //  key.c_str(), QoreTypeInfo::getName(this->vtype), QoreTypeInfo::hasComplexType(this->vtype),
        //  QoreTypeInfo::getName(vt), QoreTypeInfo::hasComplexType(vt));
        // a literal in a generic callable stores its values as they are, as the IR interpreter does: this keeps the
        // type folding call out of its code
        if (!Generic && this->vtype && this->vtype != vt && !QoreTypeInfo::hasComplexType(this->vtype)
                && QoreTypeInfo::hasComplexType(vt)) {
            // this can never throw an exception; it's only used for type folding/stripping
            QoreTypeInfo::acceptInputKey(this->vtype, key.c_str(), val, xsink);
        }

        if constexpr (Lexical) {
            qore_hash_private::setKeyValueLexical(**h, key.c_str(), val, xsink, getSemanticPolicy());
        } else {
            qore_hash_private::setKeyValueCanonical(**h, key.c_str(), val, xsink);
        }
        if (xsink && *xsink) {
            needs_deref = false;
            return QoreValue();
        }
    }

    ValueHolder rv(h.release(), xsink);

    // When the parser narrowed the value type, the hash was
    // constructed with the narrowed `complexTypeInfo` and
    // setKeyValue already softened values on insert — preserving it
    // here keeps AST-mode behaviour aligned with IR/AOT.  Otherwise
    // fall back to deriving from the runtime-inferred vtype (issue
    // #2791: use "auto" rather than "any").
    if (!parse_time_narrowed) {
        if (!vtype || vtype == anyTypeInfo) {
            vtype = autoTypeInfo;
        }
        const QoreTypeInfo* ti = qore_get_complex_hash_type(vtype);
        qore_hash_private::get(*rv->get<QoreHashNode>())->complexTypeInfo = ti;
    }
    qore_hash_private::get(*rv->get<QoreHashNode>())->unpinCommonType();

    return rv.release();
}

// the evaluation of the literals whose value type has a type parameter (QoreGenericParseHashNode, issue #5872)
template QoreValue QoreParseHashNode::evalCommon<false, true>(bool& needs_deref, ExceptionSink* xsink) const;
template QoreValue QoreParseHashNode::evalCommon<true, true>(bool& needs_deref, ExceptionSink* xsink) const;
