/*
    QoreLogicalEqualsOperatorNode.cpp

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
#include <qore/intern/QorePluginRegistry.h>
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/WeakListReferenceNode.h"
#include "qore/intern/WeakHashReferenceNode.h"
#include "qore/intern/QoreProgramObjectLockOps.h"

namespace {
class StrictBooleanLogicalEqualsOperatorNode : public QoreLogicalEqualsOperatorNode {
public:
    using QoreLogicalEqualsOperatorNode::QoreLogicalEqualsOperatorNode;
    QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<StrictBooleanLogicalEqualsOperatorNode>(xsink);
    }
private:
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreLogicalEqualsOperatorNode* QoreLogicalEqualsOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue left, QoreValue right) {
    QoreLogicalEqualsOperatorNode* rv = policy.strictBoolean() ? new StrictBooleanLogicalEqualsOperatorNode(loc, left, right)
        : new QoreLogicalEqualsOperatorNode(loc, left, right);
    ParseNode::bindSemanticPolicy(QoreValue(rv), policy);
    return rv;
}

QoreValue QoreLogicalEqualsOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

namespace {
class StrictBooleanLogicalNotEqualsOperatorNode : public QoreLogicalNotEqualsOperatorNode {
public:
    using QoreLogicalNotEqualsOperatorNode::QoreLogicalNotEqualsOperatorNode;
    QoreOperatorNode* copyBackground(ExceptionSink* xsink) const override {
        return copyBackgroundExplicit<StrictBooleanLogicalNotEqualsOperatorNode>(xsink);
    }
private:
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreLogicalNotEqualsOperatorNode* QoreLogicalNotEqualsOperatorNode::create(LexicalSemanticPolicy policy, const QoreProgramLocation* loc,
        QoreValue left, QoreValue right) {
    QoreLogicalNotEqualsOperatorNode* rv = policy.strictBoolean() ? new StrictBooleanLogicalNotEqualsOperatorNode(loc, left, right)
        : new QoreLogicalNotEqualsOperatorNode(loc, left, right);
    ParseNode::bindSemanticPolicy(QoreValue(rv), policy);
    return rv;
}


// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreLogicalEqualsOperatorNode_logical_equals_str_storage(
    "logical equals operator expression");
QoreString& QoreLogicalEqualsOperatorNode::logical_equals_str
    = QoreLogicalEqualsOperatorNode_logical_equals_str_storage.value;
// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreLogicalNotEqualsOperatorNode_logical_not_equals_str_storage(
    "logical not equals operator expression");
QoreString& QoreLogicalNotEqualsOperatorNode::logical_not_equals_str
    = QoreLogicalNotEqualsOperatorNode_logical_not_equals_str_storage.value;

static void set_binary_analysis_eq(QoreParseContext& parse_context,
        const QoreParseAnalysis& left,
        const QoreParseAnalysis& right) {
    parse_context.analysis.clear();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    parse_context.analysis.known_type = parse_context.typeInfo;
    if (left.hasFlag(QoreParseAnalysis::DefinitelyAssigned)
            && right.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
}

static void warn_null_nothing_comparison(const QoreProgramLocation* loc, QoreProgram* pgm,
        const QoreValue& left, const QoreValue& right, const char* operation) {
    bool left_null = left.getType() == NT_NULL;
    bool right_null = right.getType() == NT_NULL;
    if (!((left_null && right.isNothing()) || (right_null && left.isNothing()))) {
        return;
    }

    QoreDiagnosticMetadata metadata("NULL-NOTHING-COMPARISON",
        "NULL is a present SQL null value while NOTHING is the absence of a value; they are always distinct");
    metadata.addFact("leftValue", left_null ? "NULL" : "NOTHING");
    metadata.addFact("rightValue", right_null ? "NULL" : "NOTHING");
    metadata.addFact("operation", operation);
    metadata.addSuggestion("test for NULL and NOTHING separately according to the data contract");
    QoreStringNode* desc = new QoreStringNodeMaker("comparison '%s' mixes NULL with NOTHING; NULL is a present "
        "SQL null value and NOTHING is the absence of a value, so they are always distinct", operation);
    qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_LANGUAGE_TRAPS, "LANGUAGE-TRAP", desc, metadata);
}

static int try_plugin_binary_parse_eq(QoreParseContext& parse_context, const QoreTypeInfo* lti,
        const QoreTypeInfo* rti, const char* operation_name, const QoreParseAnalysis& left_analysis,
        const QoreParseAnalysis& right_analysis, const QoreTypeInfo*& typeInfo) {
    QorePluginResolvedOperationInfo plugin_op;
    ExceptionSink* parse_xsink = parse_context.pgm ? qore_program_ops(parse_context.pgm).getParseExceptionSink() : nullptr;
    int plugin_rc = qore_plugin_resolve_program_operation_info(parse_context.pgm, lti, rti, operation_name,
        QorePluginHelperAbi::BinaryValue, plugin_op, parse_xsink);
    if (plugin_rc) {
        return plugin_rc;
    }

    typeInfo = plugin_op.signature.return_type;
    parse_context.typeInfo = typeInfo;
    set_binary_analysis_eq(parse_context, left_analysis, right_analysis);
    return 0;
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreLogicalEqualsOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    QoreLeftOperandEvalHolder l(left, xsink, this->snapshotLeft());
    if (*xsink)
        return QoreValue();

    QoreOperandEvalHolder r(right, xsink);
    if (*xsink)
        return QoreValue();

    return evalValuesCommon<StrictBoolean>(*l, *r, xsink);
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreLogicalEqualsOperatorNode::evalValuesCommon(const QoreValue& l,
        const QoreValue& r, ExceptionSink* xsink) const {
    if (qore_buffer_binary_op_applies(l, r)) {
        return qore_buffer_binary_op(l, r,
            invertFallbackResult() ? QoreBufferBinaryOperation::NotEqual : QoreBufferBinaryOperation::Equal, xsink);
    }

    if (qore_plugin_value_may_have_operation(l) || qore_plugin_value_may_have_operation(r)) {
        bool plugin_matched = false;
        QoreValue plugin_result = qore_plugin_try_dispatch_binary(getProgram(), getPluginOperationName(),
            QorePluginHelperAbi::BinaryValue, l, r, plugin_matched, xsink);
        if (*xsink || plugin_matched) {
            return plugin_result;
        }
    }

    return evalScalarsCommon<StrictBoolean>(l, r, xsink);
}

template <bool StrictBoolean>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreLogicalEqualsOperatorNode::evalScalarsCommon(const QoreValue& l,
        const QoreValue& r, ExceptionSink* xsink) const {
    bool result;
    if (pfunc == &QoreLogicalEqualsOperatorNode::floatSoftEqual) {
        result = l.getAsFloat() == r.getAsFloat();
    } else if (pfunc == &QoreLogicalEqualsOperatorNode::bigIntSoftEqual) {
        result = l.getAsBigInt() == r.getAsBigInt();
    } else if (pfunc == &QoreLogicalEqualsOperatorNode::boolSoftEqual) {
        result = LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(l)
            == LexicalSemanticPolicy::getAsBoolFor<StrictBoolean>(r);
    } else {
        if constexpr (StrictBoolean) {
            result = softEqualLexical(l, r, xsink, getSemanticPolicy());
        } else {
            result = softEqual(l, r, xsink);
        }
    }
    return invertFallbackResult() ? !result : result;
}

QoreValue QoreLogicalEqualsOperatorNode::evalValues(const QoreValue& l, const QoreValue& r, bool strict_boolean,
        ExceptionSink* xsink) const {
    // a buffer and a plugin value are nodes: two inline values are compared as scalars
    if (!l.isPointer() && !r.isPointer()) {
        return strict_boolean ? evalScalarsCommon<true>(l, r, xsink) : evalScalarsCommon<false>(l, r, xsink);
    }
    return strict_boolean ? evalValuesCommon<true>(l, r, xsink) : evalValuesCommon<false>(l, r, xsink);
}

int QoreLogicalEqualsOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    parse_context.typeInfo = nullptr;
    QoreParseAnalysis left_analysis;
    QoreParseAnalysis right_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(left, parse_context);
        left_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* lti = parse_context.typeInfo;
    parse_context.typeInfo = nullptr;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        if (parse_init_value(right, parse_context) && !err) {
            err = -1;
        }
        right_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* rti = parse_context.typeInfo;

    if (!err) {
        warn_null_nothing_comparison(loc, parse_context.pgm, left, right,
            invertFallbackResult() ? "!=" : "==");
    }

    // FIXME issue warnings or errors at parse time based on operand types

    parse_context.typeInfo = boolTypeInfo;
    typeInfo = boolTypeInfo;

    const QoreTypeInfo* bufferResultTypeInfo = qore_buffer_binary_op_type(lti, rti,
        invertFallbackResult() ? QoreBufferBinaryOperation::NotEqual : QoreBufferBinaryOperation::Equal);
    if (bufferResultTypeInfo) {
        parse_context.typeInfo = bufferResultTypeInfo;
        typeInfo = bufferResultTypeInfo;
        set_binary_analysis_eq(parse_context, left_analysis, right_analysis);
        return err;
    }

    int plugin_rc = try_plugin_binary_parse_eq(parse_context, lti, rti, getPluginOperationName(),
        left_analysis, right_analysis, typeInfo);
    if (plugin_rc < 0 && !err) {
        err = -1;
    } else if (!plugin_rc) {
        return err;
    }

    // a plugin operation that applies to some values of the operands is dispatched at runtime, and its result can be
    // the plugin's (qore#5911)
    if (qore_plugin_binary_operation_may_apply(parse_context.pgm, lti, rti, getPluginOperationName())) {
        typeInfo = autoTypeInfo;
        parse_context.typeInfo = autoTypeInfo;
        set_binary_analysis_eq(parse_context, left_analysis, right_analysis);
        return err;
    }

    // see if both arguments are constants, then eval immediately and substitute this node with the result
    if (!err && left.isValue() && right.isValue()) {
        ParseNodeReplaceHolder del(this, val);
        ParseExceptionSink xsink;
        bool result = softEqualLexical(left, right, *xsink, getSemanticPolicy());
        val = invertFallbackResult() ? !result : result;
        set_binary_analysis_eq(parse_context, left_analysis, right_analysis);
        return **xsink ? -1 : 0;
    }

    // check for optimizations based on type, but only assign if neither side is a string or number (highest priority)
    // and types are known for both operands (if not, QoreTypeInfo::parseReturns(type, NT_STRING) will return a
    // non-zero value); a lower-priority comparison is not chosen when an operand can be a value of a higher-priority
    // type (float, then int or char), which the generic comparison compares as that type: ex: int == union<int, float>
    // and int == *float compare floats (an or-nothing or union type is not of a value type for QoreTypeInfo::isType();
    // qore#5875), and char == bool compares the char's code point as an int (qore#6048)
    // an inferred type (ParseNode::hasInferredType()) is no fact about the value, so the values decide
    if (!valueHasInferredType(left) && !valueHasInferredType(right)
        && !QoreTypeInfo::parseReturns(lti, NT_STRING) && !QoreTypeInfo::parseReturns(rti, NT_STRING)
        && !QoreTypeInfo::parseReturns(lti, NT_NUMBER) && !QoreTypeInfo::parseReturns(rti, NT_NUMBER)) {
        bool can_be_float = QoreTypeInfo::parseReturns(lti, NT_FLOAT) || QoreTypeInfo::parseReturns(rti, NT_FLOAT);
        bool can_be_int = QoreTypeInfo::parseReturns(lti, NT_INT) || QoreTypeInfo::parseReturns(rti, NT_INT);
        // a char is compared as an int (its code point) before bools, as the generic comparison does (qore#6048)
        bool can_be_char = QoreTypeInfo::parseReturns(lti, NT_CHAR) || QoreTypeInfo::parseReturns(rti, NT_CHAR);
        if (QoreTypeInfo::isType(lti, NT_FLOAT) || QoreTypeInfo::isType(rti, NT_FLOAT)) {
            pfunc = &QoreLogicalEqualsOperatorNode::floatSoftEqual;
        } else if (QoreTypeInfo::isType(lti, NT_INT) || QoreTypeInfo::isType(rti, NT_INT)) {
            if (!can_be_float) {
                pfunc = &QoreLogicalEqualsOperatorNode::bigIntSoftEqual;
            }
        } else if (QoreTypeInfo::isType(lti, NT_BOOLEAN) || QoreTypeInfo::isType(rti, NT_BOOLEAN)) {
            if (!can_be_float && !can_be_int && !can_be_char) {
                pfunc = &QoreLogicalEqualsOperatorNode::boolSoftEqual;
            }
        }
    }

    set_binary_analysis_eq(parse_context, left_analysis, right_analysis);
    return err;
}

bool QoreLogicalEqualsOperatorNode::softEqual(const QoreValue& left, const QoreValue& right,
        ExceptionSink* xsink) {
    return softEqualImpl<false>(left, right, xsink, {});
}

bool QoreLogicalEqualsOperatorNode::softEqualLexical(const QoreValue& left, const QoreValue& right,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    return softEqualImpl<true>(left, right, xsink, policy);
}

bool QoreLogicalEqualsOperatorNode::softEqualNative(const QoreValue& left, const QoreValue& right,
        ExceptionSink* xsink) {
    return softEqualImpl<true, true>(left, right, xsink, {});
}

bool QoreLogicalEqualsOperatorNode::softEqualStringsSlow(const QoreString& ls, const QoreString& rs,
        ExceptionSink* xsink) {
    const qore_string_private* lp = qore_string_private::get(ls);
    const qore_string_private* rp = qore_string_private::get(rs);
    const QoreEncoding* lenc = lp->getEncoding();
    const QoreEncoding* renc = rp->getEncoding();
    const QoreEncoding* common = (lenc == QCS_USASCII) ? renc : lenc;
    TempEncodingHelper rhs(rs, common, xsink);
    if (*xsink) {
        return false;
    }
    if (lenc == QCS_UTF8 && common == QCS_UTF8) {
        const qore_string_private* rhp = qore_string_private::get(**rhs);
        return lp->len == rhp->len && (!lp->len || !memcmp(lp->effective_buf(), rhp->effective_buf(), lp->len));
    }
    return ls.equalSoft(**rhs, xsink);
}

template <bool Lexical, bool Native>
QORE_INTERN_ALWAYS_INLINE bool QoreLogicalEqualsOperatorNode::softEqualLists(const QoreListNode* ll,
        const QoreListNode* rl, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    if (ll->size() != rl->size() || (xsink && q_check_stack(xsink))) return false;
    // an exception raised before makes the first element unequal, also when the inline comparison compares it
    if (xsink && ll->size() && *xsink) return false;
    for (size_t i = 0; i < ll->size(); ++i) {
        // Keep the public list comparison's operand order.
        const QoreValue lv = rl->retrieveEntry(i);
        const QoreValue rv = ll->retrieveEntry(i);
        bool rc;
        if (qore_equal_same_scalar(lv, rv, rc)) {
            if (!rc) {
                return false;
            }
            continue;
        }
        if (!softEqualImpl<Lexical, Native>(lv, rv, xsink, policy) || (xsink && *xsink)) return false;
    }
    return true;
}

template <bool Lexical, bool Native>
QORE_INTERN_ALWAYS_INLINE bool QoreLogicalEqualsOperatorNode::softEqualHashes(const QoreHashNode* lh,
        const QoreHashNode* rh, ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    if (lh->size() != rh->size() || (xsink && q_check_stack(xsink))) return false;
    // an exception raised before makes the first member unequal, also when the inline comparison compares it
    const qore_hash_private* left_hash = qore_hash_private::get(*lh);
    if (xsink && !left_hash->empty() && *xsink) return false;
    // the members are compared in the order of the left hash, as a lookup of each of its keys in the right hash
    // does (qore#7266)
    return left_hash->membersEqual(*qore_hash_private::get(*rh),
        [xsink, &policy](const QoreValue& lv, const QoreValue& rv) -> bool {
            bool rc;
            if (qore_equal_same_scalar(lv, rv, rc)) {
                return rc;
            }
            return softEqualImpl<Lexical, Native>(lv, rv, xsink, policy) && !(xsink && *xsink);
        });
}

template <bool Lexical, bool Native>
bool QoreLogicalEqualsOperatorNode::softEqualWeakLists(const QoreListNode* ll, const QoreListNode* rl,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    // the elements can run code when they are compared, so the lists must not change meanwhile (qore#9670)
    QoreWeakReadSnapshot<QoreListNode, qore_list_private> left(ll, xsink);
    QoreWeakReadSnapshot<QoreListNode, qore_list_private> right(rl, xsink);
    return softEqualLists<Lexical, Native>(*left, *right, xsink, policy);
}

template <bool Lexical, bool Native>
bool QoreLogicalEqualsOperatorNode::softEqualWeakHashes(const QoreHashNode* lh, const QoreHashNode* rh,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    // as for lists
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> left(lh, xsink);
    QoreWeakReadSnapshot<QoreHashNode, qore_hash_private> right(rh, xsink);
    return softEqualHashes<Lexical, Native>(*left, *right, xsink, policy);
}

template <bool Lexical, bool Native>
bool QoreLogicalEqualsOperatorNode::softEqualImpl(const QoreValue& left, const QoreValue& right,
        ExceptionSink* xsink, LexicalSemanticPolicy policy) {
    // Unwrap TAG_ENUM to base values for soft comparison
    QoreValue l = left.isEnum() ? left.getEnumMember()->getValue() : left;
    QoreValue r = right.isEnum() ? right.getEnumMember()->getValue() : right;

    qore_type_t lt = l.getType();
    qore_type_t rt = r.getType();

    //printf("QoreLogicalEqualsOperatorNode::softEqual() lt: %d rt: %d (%d %s)\n", lt, rt, right.type,
    //  right.getTypeName());

    if (lt == NT_STRING || rt == NT_STRING) {
        QoreStringValueHelper ls(l);
        // Picking the LHS's encoding unconditionally throws ENCODING-CONVERSION-ERROR
        // for cases like (us-ascii) == (utf-8-with-non-ascii), where the RHS bytes
        // cannot survive a lossless transcode into US-ASCII.  Pick the more capable
        // encoding (avoiding US-ASCII when the other side is something else) so the
        // conversion direction matches QoreString::equalSoft's own internal logic.
        const QoreEncoding* common = ls->getEncoding();
        if (common == QCS_USASCII && rt == NT_STRING) {
            // note: the value can be held in inline short string storage, which has no
            // QoreStringNode, so the data helper must be used to read the encoding
            const QoreEncoding* renc = QoreStringDataHelper(r).getEncoding();
            if (renc) {
                common = renc;
            }
        }
        QoreStringValueHelper rs(r, common, xsink);
        if (*xsink) {
            return false;
        }
        // ls may now be in a different encoding than common; rs is already common.
        // equalSoft handles cross-encoding length+memcmp + further USASCII coercion
        // safely, so just delegate.
        return ls->equalSoft(*rs, xsink);
    }

    if (lt == NT_CHAR && rt == NT_CHAR) {
        return l.getChar() == r.getChar();
    }

    if (lt == NT_NUMBER) {
        switch (rt) {
            case NT_NUMBER:
                return l.get<const QoreNumberNode>()->equals(*r.get<const QoreNumberNode>());
            case NT_FLOAT:
                return l.get<const QoreNumberNode>()->equals(r.getAsFloat());
            case NT_INT:
            case NT_BOOLEAN:
            case NT_CHAR:
                return l.get<const QoreNumberNode>()->equals(r.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> rn(new QoreNumberNode(r), xsink);
                return l.get<const QoreNumberNode>()->equals(**rn);
            }
        }
    }

    if (rt == NT_NUMBER) {
        assert(lt != NT_NUMBER);
        switch (lt) {
            case NT_FLOAT:
                return r.get<const QoreNumberNode>()->equals(l.getAsFloat());
            case NT_INT:
            case NT_BOOLEAN:
            case NT_CHAR:
                return r.get<const QoreNumberNode>()->equals(l.getAsBigInt());
            default: {
                ReferenceHolder<QoreNumberNode> ln(new QoreNumberNode(l), xsink);
                return r.get<const QoreNumberNode>()->equals(**ln);
            }
        }
    }

    if (lt == NT_FLOAT || rt == NT_FLOAT) {
        return l.getAsFloat() == r.getAsFloat();
    }

    if (lt == NT_INT || rt == NT_INT || lt == NT_CHAR || rt == NT_CHAR) {
        return l.getAsBigInt() == r.getAsBigInt();
    }

    if (lt == NT_BOOLEAN || rt == NT_BOOLEAN) {
        if constexpr (Native) {
            // Public conversions read the bridge only for policy-sensitive node types; bool/null/nothing
            // comparisons retain their scalar fast paths without a TLS lookup.
            return l.getAsBool() == r.getAsBool();
        } else if constexpr (Lexical) {
            return policy.getAsBool(l) == policy.getAsBool(r);
        } else {
            return LexicalSemanticPolicy::getAsBoolDefault(l) == LexicalSemanticPolicy::getAsBoolDefault(r);
        }
    }

    if (lt == NT_DATE || rt == NT_DATE) {
        // a number converted to a relative date out of range raises INVALID-DATE (qore#6103)
        DateTimeValueHelper ld(l, xsink);
        DateTimeValueHelper rd(r, xsink);
        return ld->isEqual(*rd);
    }

    if (lt == NT_NULL || rt == NT_NULL) {
        return lt == NT_NULL && rt == NT_NULL;
    }

    if (lt == NT_NOTHING || rt == NT_NOTHING) {
        return lt == NT_NOTHING && rt == NT_NOTHING;
    }

    // The policy belongs to the comparison, including each nested element; container values carry no policy.
    if (lt == NT_LIST) {
        if (rt != NT_LIST) return false;
        const QoreListNode* ll = l.get<const QoreListNode>();
        const QoreListNode* rl = r.get<const QoreListNode>();
        if (qore_weak_ever_pinned.load(std::memory_order_seq_cst)) [[unlikely]] {
            if (!(xsink && *xsink)) {
                int rc = qore_weak_compare_lists(ll, rl);
                if (rc >= 0) {
                    return rc;
                }
            }
            if (qore_list_private::get(*ll)->isDesignated() || qore_list_private::get(*rl)->isDesignated()) {
                return softEqualWeakLists<Lexical, Native>(ll, rl, xsink, policy);
            }
        }
        return softEqualLists<Lexical, Native>(ll, rl, xsink, policy);
    }
    if (lt == NT_HASH) {
        if (rt != NT_HASH) return false;
        const QoreHashNode* lh = l.get<const QoreHashNode>();
        const QoreHashNode* rh = r.get<const QoreHashNode>();
        if (qore_weak_ever_pinned.load(std::memory_order_seq_cst)) [[unlikely]] {
            if (!(xsink && *xsink)) {
                int rc = qore_weak_compare_hashes(lh, rh);
                if (rc >= 0) {
                    return rc;
                }
            }
            if (qore_hash_private::get(*lh)->isDesignated() || qore_hash_private::get(*rh)->isDesignated()) {
                return softEqualWeakHashes<Lexical, Native>(lh, rh, xsink, policy);
            }
        }
        return softEqualHashes<Lexical, Native>(lh, rh, xsink, policy);
    }

    const AbstractQoreNode* ln = l.getInternalNode();
    if (!ln) {
        ln = &Nothing;
    }
    const AbstractQoreNode* rn = r.getInternalNode();
    if (!rn) {
        rn = &Nothing;
    }

    // Preserve the existing LHS-only reference delegation. In particular a regular container compared to a
    // weak RHS container remains unequal, while a weak LHS delegates to its target's container comparison.
    // the target is compared with a reference of its own, or as a new empty one if it was freed (qore#7198)
    if (lt == NT_WEAKREF_LIST) {
        if (rt != NT_LIST) {
            return false;
        }
        ReferenceHolder<QoreListNode> target(l.get<const WeakListReferenceNode>()->lock(), xsink);
        return softEqualImpl<Lexical, Native>(QoreValue(*target), r, xsink, policy);
    }
    if (lt == NT_WEAKREF_HASH) {
        if (rt != NT_HASH) {
            return false;
        }
        ReferenceHolder<QoreHashNode> target(l.get<const WeakHashReferenceNode>()->lock(), xsink);
        return softEqualImpl<Lexical, Native>(QoreValue(*target), r, xsink, policy);
    }
    if (lt == NT_REFERENCE) {
        ValueHolder value(ln->eval(xsink), xsink);
        if (*xsink) return false;
        if (!value) return is_nothing(rn);
        return softEqualImpl<Lexical, Native>(*value, QoreValue(rn), xsink, policy);
    }
    return ln->is_equal_soft(rn, xsink);
}

bool QoreLogicalEqualsOperatorNode::floatSoftEqual(ExceptionSink *xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return false;
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return false;

    return lh->getAsFloat() == rh->getAsFloat();
}

bool QoreLogicalEqualsOperatorNode::bigIntSoftEqual(ExceptionSink *xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return false;
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return false;

    return lh->getAsBigInt() == rh->getAsBigInt();
}

bool QoreLogicalEqualsOperatorNode::boolSoftEqual(ExceptionSink *xsink) const {
    QoreLeftOperandEvalHolder lh(left, xsink, this->snapshotLeft());
    if (*xsink) return false;
    QoreOperandEvalHolder rh(right, xsink);
    if (*xsink) return false;

    return getSemanticPolicy().getAsBool(*lh) == getSemanticPolicy().getAsBool(*rh);
}
