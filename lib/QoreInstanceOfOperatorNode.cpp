/*
    QoreInstanceOfOperatorNode.cpp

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
#include "qore/intern/qore_string_private.h"
#include "qore/intern/qore_number_private.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/QoreStatementTemps.h"

namespace {
class LexicalInstanceOfOperatorNode : public QoreInstanceOfOperatorNode {
public:
    using QoreInstanceOfOperatorNode::QoreInstanceOfOperatorNode;
    QoreValue evalImpl(bool& needs_deref, ExceptionSink* xsink) const override {
        return evalCommon<true>(needs_deref, xsink);
    }
};
}

QoreInstanceOfOperatorNode* QoreInstanceOfOperatorNode::create(LexicalSemanticPolicy policy,
        const QoreProgramLocation* loc, QoreValue exp, QoreParseTypeInfo* type) {
    auto* node = policy.brokenSoftTypes()
        ? static_cast<QoreInstanceOfOperatorNode*>(new LexicalInstanceOfOperatorNode(loc, exp, type))
        : new QoreInstanceOfOperatorNode(loc, exp, type);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

QoreInstanceOfOperatorNode* QoreInstanceOfOperatorNode::create(LexicalSemanticPolicy policy,
        const QoreProgramLocation* loc, QoreValue exp, const QoreTypeInfo* type) {
    auto* node = policy.brokenSoftTypes()
        ? static_cast<QoreInstanceOfOperatorNode*>(new LexicalInstanceOfOperatorNode(loc, exp, type))
        : new QoreInstanceOfOperatorNode(loc, exp, type);
    ParseNode::bindSemanticPolicy(QoreValue(node), policy);
    return node;
}

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<QoreString> QoreInstanceOfOperatorNode_InstanceOf_str_storage(
    "instanceof operator expression");
QoreString& QoreInstanceOfOperatorNode::InstanceOf_str = QoreInstanceOfOperatorNode_InstanceOf_str_storage.value;

// if del is true, then the returned QoreString * should be deleted, if false, then it must not be
QoreString *QoreInstanceOfOperatorNode::getAsString(bool& del, int foff, ExceptionSink* xsink) const {
    del = false;
    return &InstanceOf_str;
}

int QoreInstanceOfOperatorNode::getAsString(QoreString& str, int foff, ExceptionSink* xsink) const {
    qore_string_private::get(str)->concatAsciiName(InstanceOf_str);
    return 0;
}

QoreValue QoreInstanceOfOperatorNode::evalImpl(bool& needs_deref, ExceptionSink* xsink) const {
    return evalCommon<false>(needs_deref, xsink);
}

//! Returns the type that an instanceof expression checks at run time: its type parameters substituted with the type
//! arguments of the code that runs, as for a variable declared with them (qore#6016)
/** Raises an exception if the type could not be made: that no value has it is not known then
*/
static const QoreTypeInfo* instanceof_runtime_type(const QoreTypeInfo* ti, ExceptionSink* xsink) {
    if (!QoreInstanceOfOperatorNode::needsRuntimeType(ti)) {
        return ti;
    }
    const QoreTypeInfo* rv = qore_substitute_type_params(ti, qore_get_current_receiver_type_info(),
        runtime_get_type_param_instantiation());
    if (QoreTypeInfo::isRefused(rv)) [[unlikely]] {
        qore_raise_type_limit_error(xsink, "use", "instanceof", rv);
    }
    return rv;
}

//! Returns true if \a ti accepts \a val as instanceof checks it: a weak reference is checked as its target
template <typename Accepts>
static bool instanceof_accepts(QoreValue val, Accepts accepts) {
    switch (val.getType()) {
        case NT_WEAKREF:
            return accepts(**val.get<const WeakReferenceNode>());
        // the target is checked with a reference of its own, or as a new empty one if it was freed (qore#7198)
        case NT_WEAKREF_HASH: {
            // a destructor run by the release of the last reference raises its exceptions here
            ExceptionSink xsink;
            ReferenceHolder<QoreHashNode> target(val.get<const WeakHashReferenceNode>()->lock(), &xsink);
            return accepts(QoreValue(*target));
        }
        case NT_WEAKREF_LIST: {
            // a destructor run by the release of the last reference raises its exceptions here
            ExceptionSink xsink;
            ReferenceHolder<QoreListNode> target(val.get<const WeakListReferenceNode>()->lock(), &xsink);
            return accepts(QoreValue(*target));
        }
    }
    return accepts(val);
}

//! How often this thread got a refused type before an instanceof check; see qore_get_type_refusals()
struct InstanceOfRefusals {
    const unsigned all = qore_get_type_refusals();
    const unsigned stack = qore_get_type_stack_refusals();
};

//! Returns the result of an instanceof expression
/** Raises an exception if the type does not accept the value and a type of the value was refused meanwhile, as it is
    beyond a limit or for lack of stack: whether the value is an instance is not known then

    @param rti the type checked, as made for the code that runs
    @param before the refusals before the check
*/
static bool instanceof_result(const QoreTypeInfo* rti, bool accepted, const InstanceOfRefusals& before,
        ExceptionSink* xsink) {
    if (!accepted && before.all != qore_get_type_refusals()) [[unlikely]] {
        // a type beyond a limit is not equal to a type argument that is not: only a wildcard with a bound could take it;
        // no exception is raised by the caller that gives no xsink, for a type for which canRaise() is false
        if (xsink && !*xsink && (before.stack != qore_get_type_stack_refusals()
                || QoreInstanceOfOperatorNode::canRaise(rti))) {
            qore_raise_type_refusal_error(xsink, "use", "instanceof");
        }
    }
    return accepted;
}

bool QoreInstanceOfOperatorNode::runtimeInstanceOf(const QoreTypeInfo* ti, QoreValue val, ExceptionSink* xsink) {
    const QoreTypeInfo* rti = instanceof_runtime_type(ti, xsink);
    const InstanceOfRefusals refusals;
    return instanceof_result(rti, instanceof_accepts(val, [rti](QoreValue v) {
        return QoreTypeInfo::runtimeAcceptsValue(rti, v) != QTI_NOT_EQUAL;
    }), refusals, xsink);
}

template <bool Lexical>
QoreValue QoreInstanceOfOperatorNode::evalCommon(bool& needs_deref, ExceptionSink* xsink) const {
    assert(ti);

    QoreOperandEvalHolder v(exp, xsink);
    if (*xsink) {
        return QoreValue();
    }

    // the type parameters of the type are those of the code that runs (qore#6016)
    const QoreTypeInfo* rti = instanceof_runtime_type(ti, xsink);
    if (*xsink) {
        return QoreValue();
    }
    auto accepts = [&](QoreValue value) {
        if constexpr (Lexical) {
            return QoreTypeInfo::runtimeAcceptsValue(rti, value, getSemanticPolicy()) != QTI_NOT_EQUAL;
        } else {
            return QoreTypeInfo::runtimeAcceptsValue(rti, value) != QTI_NOT_EQUAL;
        }
    };

    // treat a weak reference as the target object
    const InstanceOfRefusals refusals;
    return instanceof_result(rti, instanceof_accepts(*v, accepts), refusals, xsink);
}

// returns true if "super" unconditionally accepts every runtime value of "sub" (i.e. without may_not_match - the
// match is definite, not an ambiguous one requiring a runtime check). This is stricter than parseAccepts() alone,
// which also reports ambiguous assignment compatibility - ex: Qore allows assigning one hashdecl to an unrelated
// hashdecl-typed lvalue subject to a runtime structural check, but such types are never the same "instanceof" type.
// If allow_conversion is false, type conversions (may_need_filter) are also excluded, restricting the result to
// genuine subtyping (where every "sub" value already *is* a "super" value, with no conversion)
static bool instanceof_definitely_accepts(const QoreTypeInfo* super, const QoreTypeInfo* sub, bool allow_conversion) {
    bool may_not_match = false;
    bool may_need_filter = false;
    qore_type_result_e max_result = QTI_NOT_EQUAL;
    qore_type_result_e res = QoreTypeInfo::parseAccepts(super, sub, may_not_match, may_need_filter, max_result);
    return res != QTI_NOT_EQUAL && !may_not_match && (allow_conversion || !may_need_filter);
}

static bool instanceof_softlist_accepts_hash_spec(const QoreTypeInfo* elem_ti, const QoreTypeSpec& rspec) {
    if (!QoreTypeInfo::hasType(elem_ti)) {
        return false;
    }
    for (const auto& ispec : elem_ti->getAcceptSpecs()) {
        q_typespec_t its = ispec.spec.getTypeSpec();
        if (its == QTS_COMPLEXSOFTLIST) {
            if (instanceof_softlist_accepts_hash_spec(ispec.spec.getComplexList(), rspec)) {
                return true;
            }
        } else if (its == QTS_COMPLEXHASH) {
            if (rspec.getTypeSpec() == QTS_TYPE && rspec.getType() == NT_HASH) {
                // An empty untyped hash {} is accepted by softlist<hash<string, T>> at runtime (#2647)
                return true;
            }
            if (rspec.getTypeSpec() == QTS_COMPLEXHASH && ispec.spec.match(rspec) != QTI_NOT_EQUAL) {
                return true;
            }
        }
    }
    return false;
}

static bool instanceof_softlist_runtime_dependent(const QoreTypeInfo* ti, const QoreTypeInfo* lti,
        LexicalSemanticPolicy policy) {
    if (!QoreTypeInfo::hasType(ti) || !QoreTypeInfo::hasType(lti)) {
        return false;
    }
    for (const auto& at : ti->getAcceptSpecs()) {
        if (at.spec.getTypeSpec() != QTS_COMPLEXSOFTLIST) {
            continue;
        }
        const QoreTypeInfo* elem_ti = at.spec.getComplexList();
        for (const auto& rt : lti->return_vec) {
            q_typespec_t rts = rt.spec.getTypeSpec();
            if (rts == QTS_TYPE && rt.spec.getType() == NT_LIST) {
                return true;
            }
            if (rts == QTS_COMPLEXLIST || rts == QTS_COMPLEXSOFTLIST) {
                if (at.spec.match(rt.spec) != QTI_NOT_EQUAL) {
                    return true;
                }
                const QoreTypeInfo* src_elem = rt.spec.getComplexList();
                if (policy.brokenSoftTypes()
                        && (src_elem == nullTypeInfo || src_elem == nullOrNothingTypeInfo)
                        && QoreTypeInfo::runtimeAcceptsValue(elem_ti, QoreValue(&Null), policy, false)
                            != QTI_NOT_EQUAL) {
                    return true;
                }
            } else if ((rts == QTS_COMPLEXHASH || (rts == QTS_TYPE && rt.spec.getType() == NT_HASH))
                    && instanceof_softlist_accepts_hash_spec(elem_ti, rt.spec)) {
                return true;
            }
        }
    }
    return false;
}

int QoreInstanceOfOperatorNode::parseInitImpl(QoreValue& val, QoreParseContext& parse_context) {
    // turn off "return value ignored" flags
    QoreParseContextFlagHelper fh(parse_context);
    fh.unsetFlags(PF_RETURN_VALUE_IGNORED);

    assert(!parse_context.typeInfo);
    // check iterator expression
    QoreParseAnalysis operand_analysis;
    int err = 0;
    {
        QoreParseContextAnalysisHelper ah(parse_context);
        err = parse_init_value(exp, parse_context);
        operand_analysis = parse_context.analysis;
    }
    const QoreTypeInfo* lti = parse_context.typeInfo;

    if (r) {
        ti = QoreParseTypeInfo::resolveAny(r, loc, err);
        delete r;
        r = nullptr;
    }
#ifdef DEBUG
    else
        assert(ti);
#endif

    //printd(5, "QoreInstanceOfOperatorNode::parseInitImpl() this: %p exp: %p lti: '%s'\n", this, exp,
    //  QoreTypeInfo::getName(lti));
    // "x instanceof T" only always returns False when the operand types are disjoint - i.e. no runtime value of the
    // static type (lti) can ever match the target type (ti). The following relationships keep the result
    // runtime-dependent, so no parse-time "always returns False" warning should be issued:
    // a type parameter of generic code is the type argument of the instantiation that runs, known only at run time
    // (qore#6016)
    bool unresolved = qore_type_contains_type_parameter(ti) || qore_type_info_contains_aot_deferred(ti);
    bool runtime_dependent = unresolved
        // lti has no type constraint (ex: "auto"/"any"), so a runtime value could be anything - including a ti
        || !QoreTypeInfo::hasType(lti)
        // (A) ti definitely accepts every value that lti can produce, so instanceof matches at runtime. Conversions
        // are allowed here because instanceof honors them at runtime via runtimeAcceptsValue() (ex: an int value
        // satisfies "instanceof float", so "int instanceof float" is True - but the reverse "float instanceof int"
        // is not accepted and still warns)
        || instanceof_definitely_accepts(ti, lti, true)
        // (B) ti is a genuine subtype of lti (no conversion), so a runtime lti value could be exactly a ti - this
        // covers ex. "*hash<auto> instanceof hash<SomeHashDecl>". Conversions are excluded here, so disjoint
        // hashdecls/lists (only ambiguously assignment-compatible) and scalars related solely by conversion still
        // warn
        || instanceof_definitely_accepts(lti, ti, false)
        // (C) issue #4112: objects. Because of multiple inheritance even statically-unrelated classes can be related
        // at runtime, so all object-vs-object checks are deferred to runtime
        || (QoreTypeInfo::parseAccepts(ti, objectTypeInfo) && QoreTypeInfo::parseAccepts(lti, objectTypeInfo))
        // (D) qore#9140: a softlist<T> spec accepts untyped lists (list / list<any>), foldable typed lists
        // (ex: list<hash<string, int>> for softlist<hash<Foo>>), and (under %broken-soft-types) list<null> /
        // list<*null> for softlist<softScalar> at runtime when their elements fit T
        || instanceof_softlist_runtime_dependent(ti, lti, getSemanticPolicy());

    if (!runtime_dependent) {
        QoreStringNode* edesc = new QoreStringNodeMaker("'%s instanceof %s' always returns False",
            QoreTypeInfo::getName(lti), QoreTypeInfo::getName(ti));
        qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_INVALID_OPERATION, "INVALID-OPERATION",
            edesc);
    }

    // see the argument is a constant value, then eval immediately and substitute this node with the result; not
    // with a type parameter or AOT import whose actual type is only known at run time
    if (exp.isValue() && !unresolved) {
        SimpleRefHolder<QoreInstanceOfOperatorNode> del(this);
        ParseExceptionSink xsink;
        ValueEvalOptimizedRefHolder v(this, *xsink);
        assert(!**xsink);
        QoreValue result = v.takeReferencedValue();
        // only use parse-time folding if we got a valid result
        // (constants may not be fully resolved at parse time, resulting in NOTHING)
        if (!result.isNothing()) {
            val = result;
            parse_context.typeInfo = val.getFullTypeInfo();
            parse_context.analysis.clear();
            parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
            parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
            if (!val.isNothing()) {
                parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
            }
            parse_context.analysis.known_type = parse_context.typeInfo;
            return err;
        } else {
            // constants not resolved - skip parse-time folding, let runtime handle it
            del.release();
        }
    }

    parse_context.typeInfo = boolTypeInfo;
    parse_context.analysis.clear();
    parse_context.analysis.setFlag(QoreParseAnalysis::KnownTypeInfo);
    parse_context.analysis.setFlag(QoreParseAnalysis::NeverNothing);
    parse_context.analysis.known_type = parse_context.typeInfo;
    if (operand_analysis.hasFlag(QoreParseAnalysis::DefinitelyAssigned)) {
        parse_context.analysis.setFlag(QoreParseAnalysis::DefinitelyAssigned);
    }
    return err;
}
