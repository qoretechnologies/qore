/* -*- indent-tabs-mode: nil -*- */
/*
    Function.cpp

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
#include "qore/intern/QoreTypeDeclPin.h"
#include "qore/intern/QoreStatementTemps.h"
#include "qore/intern/QoreRuntimeDiagnostic.h"
#include "qore/intern/QoreClassIntern.h"
// for the QCF_NO_DOMAIN_THROW violation reporting mode, checked in ~CodeEvaluationHelper()
#include "qore/intern/ql_debug.h"
#include "qore/intern/qore_program_private.h"
#include "qore/intern/qore_thread_intern.h"
#include "qore/intern/qore_list_private.h"
#include "qore/intern/QoreParseListNode.h"
#include "qore/intern/StatementBlock.h"
#include "qore/intern/QoreListNodeEvalOptionalRefHolder.h"
#include "qore/intern/RuntimeConfig.h"
#include "qore/intern/QoreIR.h"
#include "qore/intern/QoreIRBuilder.h"
#include <qore/intern/VarRefNode.h>
#include "qore/intern/QoreIRLowering.h"
#include "qore/intern/QoreIRInterpreter.h"
#include "qore/intern/QoreIRVerifier.h"
#include "qore/intern/QoreIRAnalysis.h"
#include "qore/intern/QoreJIT.h"
#include "qore/intern/QoreJITException.h"
#include "qore/intern/IfStatement.h"
#include "qore/intern/ForStatement.h"
#include "qore/intern/ForEachStatement.h"
#include "qore/intern/WhileStatement.h"
#include "qore/intern/TryStatement.h"
#include "qore/intern/SwitchStatement.h"
#include "qore/intern/DebugStatement.h"
#include "qore/intern/OnBlockExitStatement.h"
#include "qore/intern/QoreAOT.h"
#include "qore/intern/QoreAOTBinary.h"
#include "qore/intern/FunctionCallNode.h"
#include "qore/intern/QoreClosureNode.h"
#include "qore/intern/typed_hash_decl_private.h"
#include "qore/intern/ConstantList.h"
#include "qore/intern/QoreForkHandlers.h"
#include "qore/intern/QoreAmbientDateLiteral.h"

#include <algorithm>
#include <iterator>
#include <atomic>
#include <bit>
#include <cassert>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "qore/intern/FastRouteGuard.h"
#include "qore/intern/QoreValueExceptionOps.h"
#include "qore/intern/QoreProgramObjectLockOps.h"
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QorePendingClassIntern.h"
#include "qore/intern/QoreDiagnosticOutput.h"

static bool qore_is_non_optional_soft_type(const QoreTypeInfo* ti) {
    return ti == softBigIntTypeInfo
        || ti == softFloatTypeInfo
        || ti == softNumberTypeInfo
        || ti == softBoolTypeInfo
        || ti == softStringTypeInfo
        || ti == softDateTypeInfo
        || ti == softBinaryTypeInfo
        || ti == softListTypeInfo
        || ti == softAutoListTypeInfo
        || QoreTypeInfo::getUniqueReturnComplexSoftList(ti);
}

// quality: set to the match quality that ranks variants with equal scores (see
// QoreTypeInfo::runtimeAcceptsCallArg()); content_dependent: set to true if the result depends on the elements of
// the argument
template <typename MatchPolicy>
static QORE_INTERN_ALWAYS_INLINE qore_type_result_e qore_runtime_accepts_call_arg(const QoreTypeInfo* ti,
        QoreValue arg, int& quality, bool& content_dependent, MatchPolicy policy, unsigned index) {
    if (ti && QoreTypeInfo::hasType(ti) && arg.getType() == NT_RTCONSTREF) {
        ConstantEntry* ce = arg.get<const RuntimeConstantRefNode>()->getConstantEntry();
        if (ce && QoreTypeInfo::hasType(ce->typeInfo)) {
            qore_type_result_e rc = QoreTypeInfo::parseAccepts(ti, ce->typeInfo);
            if (rc != QTI_NOT_EQUAL) {
                quality = rc;
                return rc;
            }
        }
    }
    return policy.match(ti, arg, quality, content_dependent, index);
}

static bool qore_is_defaulted_null_soft_arg(const QoreTypeInfo* ti, const QoreValue& arg, bool has_default) {
    return has_default && arg.isNull() && qore_is_non_optional_soft_type(ti);
}

static thread_local const UserSignature* parse_signature_type_param_context = nullptr;
static thread_local const UserSignature* parse_declaration_signature = nullptr;
static thread_local const QoreTypeParamInstantiation* runtime_type_param_instantiation = nullptr;

UserSignatureTypeParamContextHelper::UserSignatureTypeParamContextHelper(const UserSignature* sig)
        : old_sig(parse_signature_type_param_context), old_declaration_sig(parse_declaration_signature) {
    parse_declaration_signature = sig;
    if (sig && sig->hasTypeParameters()) {
        parse_signature_type_param_context = sig;
    } else if (!sig || !sig->closure) {
        // a closure, which has no type parameters of its own, names those of the code that it is in, which is
        // parsed around it (qore#5733); the type parameters of any other code are not visible in a function
        parse_signature_type_param_context = nullptr;
    }
}

UserSignatureTypeParamContextHelper::~UserSignatureTypeParamContextHelper() {
    parse_signature_type_param_context = old_sig;
    parse_declaration_signature = old_declaration_sig;
}

const UserSignature* parse_get_declaration_signature() {
    return parse_declaration_signature;
}

const UserSignature* parse_get_signature_type_param_context() {
    return parse_signature_type_param_context;
}

const QoreTypeParamInstantiation* runtime_get_type_param_instantiation() {
    return runtime_type_param_instantiation;
}

const QoreTypeParamInstantiation* runtime_set_type_param_instantiation(const QoreTypeParamInstantiation* inst) {
    const QoreTypeParamInstantiation* old = runtime_type_param_instantiation;
    runtime_type_param_instantiation = inst && !inst->empty() ? inst : nullptr;
    return old;
}

bool AbstractFunctionSignature::computeTypeParameterSubstitution() const {
    bool rv = qore_type_contains_type_parameter(returnTypeInfo);
    if (!rv) {
        for (const QoreTypeInfo* ti : typeList) {
            if (qore_type_contains_type_parameter(ti)) {
                rv = true;
                break;
            }
        }
    }

    type_param_substitution_cache.store(rv ? 1 : 0, std::memory_order_relaxed);
    return rv;
}

static void duplicateSignatureException(const char* cname, const char* name, const UserSignature* sig) {
    parseException(*sig->getParseLocation(), "DUPLICATE-SIGNATURE", "%s%s%s(%s) has already been declared",
        cname ? cname : "", cname ? "::" : "", name, sig->getSignatureText());
}

static void ambiguousDuplicateSignatureException(const char* cname, const char* name,
        const AbstractFunctionSignature* sig1, const UserSignature* sig2) {
    parseException(*sig2->getParseLocation(), "DUPLICATE-SIGNATURE", "%s%s%s(%s) matches already declared variant " \
        "%s(%s)", cname ? cname : "", cname ? "::" : "", name, sig2->getSignatureText(), name,
        sig1->getSignatureText());
}

static void genericDuplicateSignatureException(const char* cname, const char* name,
        const AbstractFunctionSignature* sig1, const UserSignature* sig2) {
    parseException(*sig2->getParseLocation(), "DUPLICATE-SIGNATURE", "%s%s%s(%s) collides with already declared " \
        "variant %s(%s) under a generic type-parameter instantiation", cname ? cname : "", cname ? "::" : "",
        name, sig2->getSignatureText(), name, sig1->getSignatureText());
}

struct GenericTypeParamKey {
    const void* owner = nullptr;
    unsigned owner_kind = 0;
    size_t index = 0;

    DLLLOCAL GenericTypeParamKey() = default;

    DLLLOCAL GenericTypeParamKey(const QoreTypeParameterTypeInfo* tpi)
            : index(tpi->getIndex()) {
        if (tpi->getOwnerClass()) {
            owner = tpi->getOwnerClass();
            owner_kind = 0;
        } else if (tpi->getOwnerHashDecl()) {
            owner = tpi->getOwnerHashDecl();
            owner_kind = 1;
        } else {
            owner = tpi->getOwnerSignature();
            owner_kind = 2;
        }
    }

    DLLLOCAL bool operator<(const GenericTypeParamKey& other) const {
        if (owner_kind != other.owner_kind) {
            return owner_kind < other.owner_kind;
        }
        if (owner != other.owner) {
            return owner < other.owner;
        }
        return index < other.index;
    }
};
typedef std::map<GenericTypeParamKey, const QoreTypeInfo*> GenericTypeParamBindings;

static bool qore_type_contains_type_param(const QoreTypeInfo* ti);
static bool qore_type_contains_type_param_key(const QoreTypeInfo* ti, const GenericTypeParamKey& key);
static bool qore_generic_types_unify(const QoreTypeInfo* a, const QoreTypeInfo* b,
        GenericTypeParamBindings& bindings, bool& saw_type_param);

static bool qore_type_contains_type_param_vec(const type_vec_t& types) {
    for (const QoreTypeInfo* ti : types) {
        if (qore_type_contains_type_param(ti)) {
            return true;
        }
    }
    return false;
}

static bool qore_type_contains_type_param(const QoreTypeInfo* ti) {
    if (!ti) {
        return false;
    }
    if (qore_get_type_parameter_type_info(ti)) {
        return true;
    }
    if (!QoreTypeInfo::hasType(ti)) {
        return false;
    }
    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(ti)) {
        return qore_type_contains_type_param_vec(pti->getTypeArgs());
    }
    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
        return qore_type_contains_type_param(cti->getReturnType())
            || qore_type_contains_type_param_vec(cti->getParamTypes());
    }
    const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexHashOrNothing(ti);
    if (qore_type_contains_type_param(subtype)) {
        return true;
    }
    subtype = QoreTypeInfo::getReturnComplexListOrNothing(ti);
    if (qore_type_contains_type_param(subtype)) {
        return true;
    }
    subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(ti);
    return qore_type_contains_type_param(subtype);
}

static bool qore_type_is_type_param_key(const QoreTypeInfo* ti, const GenericTypeParamKey& key) {
    const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti);
    return tpi && GenericTypeParamKey(tpi).owner == key.owner
        && GenericTypeParamKey(tpi).owner_kind == key.owner_kind
        && tpi->getIndex() == key.index;
}

static bool qore_type_vec_contains_type_param_key(const type_vec_t& types, const GenericTypeParamKey& key) {
    for (const QoreTypeInfo* ti : types) {
        if (qore_type_contains_type_param_key(ti, key)) {
            return true;
        }
    }
    return false;
}

static bool qore_type_contains_type_param_key(const QoreTypeInfo* ti, const GenericTypeParamKey& key) {
    if (!ti) {
        return false;
    }
    if (qore_type_is_type_param_key(ti, key)) {
        return true;
    }
    if (!QoreTypeInfo::hasType(ti)) {
        return false;
    }
    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(ti)) {
        return qore_type_vec_contains_type_param_key(pti->getTypeArgs(), key);
    }
    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
        return qore_type_contains_type_param_key(cti->getReturnType(), key)
            || qore_type_vec_contains_type_param_key(cti->getParamTypes(), key);
    }
    const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexHashOrNothing(ti);
    if (qore_type_contains_type_param_key(subtype, key)) {
        return true;
    }
    subtype = QoreTypeInfo::getReturnComplexListOrNothing(ti);
    if (qore_type_contains_type_param_key(subtype, key)) {
        return true;
    }
    subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(ti);
    return qore_type_contains_type_param_key(subtype, key);
}

static bool qore_bind_generic_type_param(const QoreTypeParameterTypeInfo* tpi, const QoreTypeInfo* other,
        GenericTypeParamBindings& bindings, bool& saw_type_param) {
    saw_type_param = true;

    if (tpi->isOrNothing() && other && !qore_get_type_parameter_type_info(other)
            && !QoreTypeInfo::parseAcceptsReturns(other, NT_NOTHING)) {
        return false;
    }

    GenericTypeParamKey key(tpi);
    if (!qore_type_is_type_param_key(other, key) && qore_type_contains_type_param_key(other, key)) {
        return false;
    }

    GenericTypeParamBindings::const_iterator i = bindings.find(key);
    if (i != bindings.end()) {
        return qore_generic_types_unify(i->second, other, bindings, saw_type_param);
    }

    bindings.insert(GenericTypeParamBindings::value_type(key, other));
    return true;
}

static bool qore_generic_type_vecs_unify(const type_vec_t& a, const type_vec_t& b,
        GenericTypeParamBindings& bindings, bool& saw_type_param) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0, e = a.size(); i < e; ++i) {
        if (!qore_generic_types_unify(a[i], b[i], bindings, saw_type_param)) {
            return false;
        }
    }
    return true;
}

static bool qore_generic_types_unify(const QoreTypeInfo* a, const QoreTypeInfo* b,
        GenericTypeParamBindings& bindings, bool& saw_type_param) {
    if (QoreTypeInfo::isInputIdentical(a, b)) {
        return true;
    }

    const QoreTypeParameterTypeInfo* tpi_a = qore_get_type_parameter_type_info(a);
    const QoreTypeParameterTypeInfo* tpi_b = qore_get_type_parameter_type_info(b);
    if (tpi_a) {
        return qore_bind_generic_type_param(tpi_a, b, bindings, saw_type_param);
    }
    if (tpi_b) {
        return qore_bind_generic_type_param(tpi_b, a, bindings, saw_type_param);
    }

    if (!a || !b || !QoreTypeInfo::hasType(a) || !QoreTypeInfo::hasType(b)) {
        if (qore_type_contains_type_param(a) || qore_type_contains_type_param(b)) {
            saw_type_param = true;
            return true;
        }
        return false;
    }

    const QoreParameterizedClassTypeInfo* pc_a = QoreTypeInfo::getParameterizedClassType(a);
    const QoreParameterizedClassTypeInfo* pc_b = QoreTypeInfo::getParameterizedClassType(b);
    if (pc_a || pc_b) {
        return pc_a && pc_b && pc_a->getBaseClass() == pc_b->getBaseClass()
            && pc_a->isOrNothing() == pc_b->isOrNothing()
            && qore_generic_type_vecs_unify(pc_a->getTypeArgs(), pc_b->getTypeArgs(), bindings, saw_type_param);
    }

    const QoreComplexCodeTypeInfo* code_a = QoreTypeInfo::getComplexCodeType(a);
    const QoreComplexCodeTypeInfo* code_b = QoreTypeInfo::getComplexCodeType(b);
    if (code_a || code_b) {
        return code_a && code_b && code_a->hasVarArgs() == code_b->hasVarArgs()
            && code_a->isOrNothing() == code_b->isOrNothing()
            && qore_generic_types_unify(code_a->getReturnType(), code_b->getReturnType(), bindings, saw_type_param)
            && qore_generic_type_vecs_unify(code_a->getParamTypes(), code_b->getParamTypes(), bindings,
                saw_type_param);
    }

    // containers, also or-nothing ones (qore#5849): both or neither accept NOTHING, as for code types above
    bool nothing_a = QoreTypeInfo::parseAcceptsReturns(a, NT_NOTHING);
    bool nothing_b = QoreTypeInfo::parseAcceptsReturns(b, NT_NOTHING);
    const QoreTypeInfo* hash_a = QoreTypeInfo::getReturnComplexHashOrNothing(a);
    const QoreTypeInfo* hash_b = QoreTypeInfo::getReturnComplexHashOrNothing(b);
    if (hash_a || hash_b) {
        return hash_a && hash_b && nothing_a == nothing_b
            && qore_generic_types_unify(hash_a, hash_b, bindings, saw_type_param);
    }

    const QoreTypeInfo* list_a = QoreTypeInfo::getReturnComplexListOrNothing(a);
    const QoreTypeInfo* list_b = QoreTypeInfo::getReturnComplexListOrNothing(b);
    if (list_a || list_b) {
        return list_a && list_b && nothing_a == nothing_b
            && qore_generic_types_unify(list_a, list_b, bindings, saw_type_param);
    }

    const QoreTypeInfo* ref_a = QoreTypeInfo::getReturnComplexReferenceOrNothing(a);
    const QoreTypeInfo* ref_b = QoreTypeInfo::getReturnComplexReferenceOrNothing(b);
    if (ref_a || ref_b) {
        return ref_a && ref_b && nothing_a == nothing_b
            && qore_generic_types_unify(ref_a, ref_b, bindings, saw_type_param);
    }

    return false;
}

static bool qore_generic_signatures_collide(const AbstractFunctionSignature* existing,
        const AbstractFunctionSignature* candidate) {
    GenericTypeParamBindings bindings;
    bool saw_type_param = false;

    unsigned existing_np = existing->numParams();
    unsigned candidate_np = candidate->numParams();
    unsigned max = QORE_MAX(existing_np, candidate_np);
    for (unsigned pi = 0; pi < max; ++pi) {
        if (pi >= existing_np) {
            if (!candidate->hasDefaultArg(pi)) {
                return false;
            }
            continue;
        }
        if (pi >= candidate_np) {
            if (!existing->hasDefaultArg(pi)) {
                return false;
            }
            continue;
        }

        if (!qore_generic_types_unify(existing->getParamTypeInfo(pi), candidate->getParamTypeInfo(pi), bindings,
                saw_type_param)) {
            return false;
        }
    }

    return saw_type_param;
}

static bool qore_signature_contains_type_param(const AbstractFunctionSignature* sig) {
    for (unsigned i = 0, e = sig->numParams(); i < e; ++i) {
        if (qore_type_contains_type_param(sig->getParamTypeInfo(i))) {
            return true;
        }
    }
    return false;
}

static const AbstractFunctionSignature* qore_find_generic_colliding_signature(
        const VList& vlist, const AbstractFunctionSignature* sig) {
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        const AbstractFunctionSignature* vs = (*i)->getSignature();
        if (vs == sig) {
            continue;
        }
        if ((qore_signature_contains_type_param(vs) || qore_signature_contains_type_param(sig))
                && qore_generic_signatures_collide(vs, sig)) {
            return vs;
        }
    }
    return nullptr;
}

static const UserSignature* qore_get_variant_user_signature(const AbstractQoreFunctionVariant* variant) {
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    return uvb ? uvb->getUserSignature() : nullptr;
}

static const UserSignature* qore_find_signature_type_param_owner_in_type(const QoreTypeInfo* ti);

static const UserSignature* qore_find_signature_type_param_owner_in_vec(const type_vec_t& types) {
    for (const QoreTypeInfo* ti : types) {
        if (const UserSignature* sig = qore_find_signature_type_param_owner_in_type(ti)) {
            return sig;
        }
    }
    return nullptr;
}

static const UserSignature* qore_find_signature_type_param_owner_in_type(const QoreTypeInfo* ti) {
    if (!ti) {
        return nullptr;
    }
    if (const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti)) {
        return tpi->getOwnerSignature();
    }
    if (!QoreTypeInfo::hasType(ti)) {
        return nullptr;
    }
    if (const QoreParameterizedClassTypeInfo* pti = QoreTypeInfo::getParameterizedClassType(ti)) {
        return qore_find_signature_type_param_owner_in_vec(pti->getTypeArgs());
    }
    if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
        if (const UserSignature* sig = qore_find_signature_type_param_owner_in_type(cti->getReturnType())) {
            return sig;
        }
        return qore_find_signature_type_param_owner_in_vec(cti->getParamTypes());
    }
    if (const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexHashOrNothing(ti)) {
        if (const UserSignature* sig = qore_find_signature_type_param_owner_in_type(subtype)) {
            return sig;
        }
    }
    if (const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexListOrNothing(ti)) {
        if (const UserSignature* sig = qore_find_signature_type_param_owner_in_type(subtype)) {
            return sig;
        }
    }
    if (const QoreTypeInfo* subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(ti)) {
        return qore_find_signature_type_param_owner_in_type(subtype);
    }
    return nullptr;
}

static const UserSignature* qore_find_signature_type_param_owner(const AbstractFunctionSignature* sig) {
    if (!sig) {
        return nullptr;
    }
    for (unsigned i = 0, e = sig->numParams(); i < e; ++i) {
        if (const UserSignature* owner = qore_find_signature_type_param_owner_in_type(sig->getParamTypeInfo(i))) {
            return owner;
        }
    }
    return qore_find_signature_type_param_owner_in_type(sig->getReturnTypeInfo());
}

const UserSignature* AbstractQoreFunctionVariant::getGenericSignature() const {
    const UserSignature* unknown = genericSignatureCacheUnknown();
    const UserSignature* cached = generic_signature_cache.load(std::memory_order_acquire);
    if (cached != unknown) {
        return cached;
    }

    const UserSignature* sig = qore_find_signature_type_param_owner(getSignature());
    if (!sig || !sig->hasTypeParameters()) {
        sig = qore_get_variant_user_signature(this);
        if (sig && !sig->hasTypeParameters()) {
            sig = nullptr;
        }
    }

    generic_signature_cache.store(sig, std::memory_order_release);
    return sig;
}

static const UserSignature* qore_get_variant_generic_signature(const AbstractQoreFunctionVariant* variant) {
    return variant ? variant->getGenericSignature() : nullptr;
}

static bool qore_method_type_args_compatible(const QoreTypeInfo* existing, const QoreTypeInfo* candidate) {
    if (QoreTypeInfo::isInputIdentical(existing, candidate)) {
        return true;
    }

    bool may_not_match = false;
    bool may_need_filter = false;
    qore_type_result_e max_result = QTI_NOT_EQUAL;
    qore_type_result_e rc = QoreTypeInfo::parseAccepts(existing, candidate, may_not_match, may_need_filter,
        max_result, true);
    if (rc != QTI_NOT_EQUAL && !may_not_match) {
        return true;
    }

    may_not_match = false;
    may_need_filter = false;
    max_result = QTI_NOT_EQUAL;
    rc = QoreTypeInfo::parseAccepts(candidate, existing, may_not_match, may_need_filter, max_result, true);
    return rc != QTI_NOT_EQUAL && !may_not_match;
}

static bool qore_bind_signature_type_param(const UserSignature* sig, const QoreTypeParameterTypeInfo* tpi,
        const QoreTypeInfo* actual, type_vec_t& bindings) {
    if (tpi->getOwnerSignature() != sig) {
        return true;
    }
    if (!actual || !QoreTypeInfo::hasType(actual) || actual == nothingTypeInfo) {
        return true;
    }

    size_t index = tpi->getIndex();
    if (index >= bindings.size()) {
        return false;
    }

    const QoreTypeInfo* bind_actual = actual;
    if (bindings[index]) {
        return qore_method_type_args_compatible(bindings[index], bind_actual);
    }

    bindings[index] = bind_actual;
    return true;
}

static bool qore_infer_signature_type_args_from_type(const UserSignature* sig, const QoreTypeInfo* formal,
        const QoreTypeInfo* actual, type_vec_t& bindings);

static bool qore_infer_signature_type_args_from_vec(const UserSignature* sig, const type_vec_t& formal,
        const type_vec_t& actual, type_vec_t& bindings) {
    if (formal.size() != actual.size()) {
        return false;
    }
    for (size_t i = 0, e = formal.size(); i < e; ++i) {
        if (!qore_infer_signature_type_args_from_type(sig, formal[i], actual[i], bindings)) {
            return false;
        }
    }
    return true;
}

static bool qore_infer_signature_type_args_from_type(const UserSignature* sig, const QoreTypeInfo* formal,
        const QoreTypeInfo* actual, type_vec_t& bindings) {
    if (!formal || !actual) {
        return true;
    }

    if (const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(formal)) {
        return qore_bind_signature_type_param(sig, tpi, actual, bindings);
    }

    if (!QoreTypeInfo::hasType(formal) || !QoreTypeInfo::hasType(actual)) {
        return true;
    }

    const QoreParameterizedClassTypeInfo* formal_pc = QoreTypeInfo::getParameterizedClassType(formal);
    if (formal_pc) {
        const QoreParameterizedClassTypeInfo* actual_pc = QoreTypeInfo::getParameterizedClassType(actual);
        if (!actual_pc || formal_pc->getBaseClass() != actual_pc->getBaseClass()
                || formal_pc->isOrNothing() != actual_pc->isOrNothing()) {
            return true;
        }
        return qore_infer_signature_type_args_from_vec(sig, formal_pc->getTypeArgs(), actual_pc->getTypeArgs(),
            bindings);
    }

    const TypedHashDecl* formal_hd = QoreTypeInfo::getTypedHash(formal);
    if (formal_hd) {
        const TypedHashDecl* actual_hd = QoreTypeInfo::getTypedHash(actual);
        if (!actual_hd) {
            return true;
        }
        const typed_hash_decl_private* formal_hp = typed_hash_decl_private::get(*formal_hd);
        const typed_hash_decl_private* actual_hp = typed_hash_decl_private::get(*actual_hd);
        if (!formal_hp->isParameterizedHashDecl() || !actual_hp->isParameterizedHashDecl()) {
            return true;
        }
        const TypedHashDecl* formal_base = formal_hp->getParameterizedBase();
        const TypedHashDecl* actual_base = actual_hp->getParameterizedBase();
        if (!formal_base || !actual_base || !formal_base->equal(actual_base)) {
            return true;
        }
        return qore_infer_signature_type_args_from_vec(sig, formal_hp->getTypeArgs(), actual_hp->getTypeArgs(),
            bindings);
    }

    const QoreComplexCodeTypeInfo* formal_code = QoreTypeInfo::getComplexCodeType(formal);
    if (formal_code) {
        const QoreComplexCodeTypeInfo* actual_code = QoreTypeInfo::getComplexCodeType(actual);
        if (!actual_code || formal_code->hasVarArgs() != actual_code->hasVarArgs()
                || formal_code->isOrNothing() != actual_code->isOrNothing()) {
            return true;
        }
        return qore_infer_signature_type_args_from_type(sig, formal_code->getReturnType(),
                actual_code->getReturnType(), bindings)
            && qore_infer_signature_type_args_from_vec(sig, formal_code->getParamTypes(),
                actual_code->getParamTypes(), bindings);
    }

    const QoreTypeInfo* formal_subtype = QoreTypeInfo::getReturnComplexHashOrNothing(formal);
    const QoreTypeInfo* actual_subtype = QoreTypeInfo::getReturnComplexHashOrNothing(actual);
    if (formal_subtype) {
        return actual_subtype
            ? qore_infer_signature_type_args_from_type(sig, formal_subtype, actual_subtype, bindings)
            : true;
    }

    formal_subtype = QoreTypeInfo::getReturnComplexListOrNothing(formal);
    actual_subtype = QoreTypeInfo::getReturnComplexListOrNothing(actual);
    if (formal_subtype) {
        return actual_subtype
            ? qore_infer_signature_type_args_from_type(sig, formal_subtype, actual_subtype, bindings)
            : true;
    }

    formal_subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(formal);
    actual_subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(actual);
    if (formal_subtype) {
        return actual_subtype
            ? qore_infer_signature_type_args_from_type(sig, formal_subtype, actual_subtype, bindings)
            : true;
    }

    return true;
}

static bool qore_signature_type_arg_satisfies_bound(const QoreTypeInfo* bound, const QoreTypeInfo* arg) {
    if (!bound || !arg || arg == autoTypeInfo) {
        return true;
    }
    bool may_not_match = false;
    bool may_need_filter = false;
    qore_type_result_e max_result = QTI_NOT_EQUAL;
    qore_type_result_e rc = QoreTypeInfo::parseAccepts(bound, arg, may_not_match, may_need_filter, max_result, true);
    return rc != QTI_NOT_EQUAL && !may_not_match;
}

//! At parse time, where to report a bound that nothing binds at parse time (see QoreParseBoundDeferredHelper)
static thread_local bool* qore_parse_bound_deferred = nullptr;

//! Marks the inference of the type arguments of a parse-time variant search (issue #6155)
/** A bound that names a type parameter that nothing binds at parse time (m<X: T>() called in the code of its class
    Box<T>) does not reject the variant then: \a bound_deferred is set, and the caller resolves the variant at run time,
    where the bound is checked.  Only qore_finalize_dependent_signature_type_args() reads it, so the run-time inference
    of a call takes no extra work.
*/
class QoreParseBoundDeferredHelper {
public:
    DLLLOCAL QoreParseBoundDeferredHelper(bool& bound_deferred) : old(qore_parse_bound_deferred) {
        qore_parse_bound_deferred = &bound_deferred;
    }

    DLLLOCAL ~QoreParseBoundDeferredHelper() {
        qore_parse_bound_deferred = old;
    }

private:
    bool* old;
};

//! Resolves the signature of a generic variant before QoreParseBoundDeferredHelper is set
/** Resolving a signature can run code (the default values of its parameters), which must not see the parse-time
    deferral of the bounds

    @return false if the signature cannot be resolved
*/
static bool qore_parse_resolve_generic_signature(const AbstractQoreFunctionVariant* variant) {
    const UserSignature* sig = qore_get_variant_generic_signature(variant);
    return !sig || !const_cast<UserSignature*>(sig)->resolve();
}

//! Substitutes the type parameters of the receiver's class in the bound or default type of a type parameter of a
//! signature (issue #6155: m<X: T>() in a class Box<T>)
/** With the receiver's type arguments if it is given, or else at run time (\a bound_deferred is nullptr) with the
    instantiation that is running (a static method called from a method of the class); the type returned still names
    a type parameter if nothing binds it here: in generic code at parse time, which binds it when it runs, or a
    receiver that names a type parameter of the calling code (B<U>::sm() in a class G<U>), whose binding is not the
    running instantiation of the callee: the bound is then not satisfied
*/
static QORE_INTERN_NOINLINE const QoreTypeInfo* qore_signature_type_param_type(const QoreTypeInfo* ti,
        const QoreTypeInfo* receiver_type_info, const bool* bound_deferred) {
    if (receiver_type_info) {
        ti = qore_substitute_type_params_if_needed(ti, receiver_type_info);
    } else if (!bound_deferred && qore_type_contains_type_parameter(ti)) {
        ti = qore_substitute_type_params_if_needed(ti);
    }
    return ti;
}

//! Finalizes the type arguments of a signature with a bound or default type that names a type parameter (issue #6155)
/** See qore_finalize_signature_type_args(); the bound and the default type of each type parameter are substituted with
    qore_signature_type_param_type(); at parse time (QoreParseBoundDeferredHelper), a bound that still names a type
    parameter is not checked
*/
static QORE_INTERN_NOINLINE bool qore_finalize_dependent_signature_type_args(const UserSignature* sig,
        type_vec_t& bindings, const QoreTypeInfo* receiver_type_info) {
    bool* bound_deferred = qore_parse_bound_deferred;
    for (size_t i = 0, e = sig->getTypeParameterCount(); i < e; ++i) {
        const QoreTypeInfo* bound = sig->getTypeParameterBoundTypeInfo(i);
        if (bound && qore_type_contains_type_parameter(bound)) {
            bound = qore_signature_type_param_type(bound, receiver_type_info, bound_deferred);
        }
        if (!bindings[i]) {
            const QoreTypeInfo* def = sig->getTypeParameterDefaultTypeInfo(i);
            bindings[i] = def && qore_type_contains_type_parameter(def)
                ? qore_signature_type_param_type(def, receiver_type_info, bound_deferred)
                : def;
        }
        if (!bindings[i]) {
            bindings[i] = bound ? bound : autoTypeInfo;
        }
        if (bound_deferred && bound && qore_type_contains_type_parameter(bound)) {
            *bound_deferred = true;
            continue;
        }
        if (!qore_signature_type_arg_satisfies_bound(bound, bindings[i])) {
            return false;
        }
    }
    return true;
}

//! Finalizes the type arguments of a signature: binds each type parameter that is not bound yet to its default type,
//! or else to its bound or auto, and checks each type argument against its bound
/** A bound or default type that names a type parameter is left to qore_finalize_dependent_signature_type_args()
*/
static bool qore_finalize_signature_type_args(const UserSignature* sig, type_vec_t& bindings,
        const QoreTypeInfo* receiver_type_info) {
    bindings.resize(sig->getTypeParameterCount(), nullptr);
    for (size_t i = 0, e = sig->getTypeParameterCount(); i < e; ++i) {
        const QoreTypeInfo* bound = sig->getTypeParameterBoundTypeInfo(i);
        if (bound && qore_type_contains_type_parameter(bound)) {
            return qore_finalize_dependent_signature_type_args(sig, bindings, receiver_type_info);
        }
        if (!bindings[i]) {
            const QoreTypeInfo* def = sig->getTypeParameterDefaultTypeInfo(i);
            if (def && qore_type_contains_type_parameter(def)) {
                return qore_finalize_dependent_signature_type_args(sig, bindings, receiver_type_info);
            }
            bindings[i] = def;
        }
        if (!bindings[i]) {
            bindings[i] = bound ? bound : autoTypeInfo;
        }
        if (!qore_signature_type_arg_satisfies_bound(bound, bindings[i])) {
            return false;
        }
    }
    return true;
}

//! Infers the type arguments of a generic variant from the argument types and the explicit type arguments
template <typename ArgumentType>
static bool qore_infer_signature_type_args_impl(const UserSignature* sig, size_t nargs, ArgumentType argument_type,
        const std::vector<bool>* supplied, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const type_vec_t* explicit_type_args = nullptr,
        const QoreTypeParamInstantiation* explicit_inst = nullptr) {
    if (type_param_inst) {
        type_param_inst->clear();
    }

    if (!sig) {
        return !explicit_type_args || explicit_type_args->empty();
    }
    if (const_cast<UserSignature*>(sig)->resolve()) {
        return false;
    }

    type_vec_t bindings(sig->getTypeParameterCount(), nullptr);
    if (!explicit_type_args && explicit_inst && !explicit_inst->type_args.empty()
            && (!explicit_inst->owner || explicit_inst->owner == sig
                || explicit_inst->type_args.size() <= sig->getTypeParameterCount())) {
        explicit_type_args = &explicit_inst->type_args;
    }
    if (explicit_type_args && !explicit_type_args->empty()) {
        if (explicit_type_args->size() > sig->getTypeParameterCount()) {
            return false;
        }
        for (size_t i = 0, e = explicit_type_args->size(); i < e; ++i) {
            const QoreTypeInfo* explicit_type = (*explicit_type_args)[i];
            if (!explicit_type || !QoreTypeInfo::hasType(explicit_type)) {
                return false;
            }
            // an explicit type argument can be a type parameter of the generic code that makes the call
            // (inner<T>() in a generic function): the callee is bound to the type of the instantiation that is
            // running
            bindings[i] = qore_substitute_type_params_if_needed(explicit_type);
        }
    }
    for (unsigned pi = 0, e = sig->numParams(); pi < e; ++pi) {
        if (supplied && (pi >= supplied->size() || !(*supplied)[pi])) {
            continue;
        }
        if (pi >= nargs) {
            continue;
        }
        const QoreTypeInfo* actual = argument_type(pi);
        if (!actual || !QoreTypeInfo::hasType(actual)) {
            continue;
        }
        const QoreTypeInfo* formal = qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi),
            receiver_type_info);
        if (!qore_infer_signature_type_args_from_type(sig, formal, actual, bindings)) {
            return false;
        }
    }

    if (!qore_finalize_signature_type_args(sig, bindings, receiver_type_info)) {
        return false;
    }

    if (type_param_inst) {
        type_param_inst->owner = sig;
        type_param_inst->type_args = std::move(bindings);
    }
    return true;
}

static bool qore_infer_signature_type_args(const AbstractQoreFunctionVariant* variant, const type_vec_t& arg_types,
        const std::vector<bool>* supplied, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const type_vec_t* explicit_type_args = nullptr,
        const QoreTypeParamInstantiation* explicit_inst = nullptr) {
    return qore_infer_signature_type_args_impl(qore_get_variant_generic_signature(variant), arg_types.size(),
        [&](size_t i) { return arg_types[i]; }, supplied, receiver_type_info, type_param_inst, explicit_type_args,
        explicit_inst);
}

static const QoreTypeInfo* qore_get_runtime_value_type_info(const QoreValue& v) {
    if (v.getType() == NT_OBJECT) {
        const QoreObject* obj = v.get<const QoreObject>();
        if (obj) {
            const QoreTypeInfo* ti = obj->getInstantiatedTypeInfo();
            return ti ? ti : obj->getClass()->getTypeInfo();
        }
    }
    return v.getFullTypeInfo();
}

//! Infers the type arguments of a candidate variant of a call at parse time, keeping the candidates that the run-time
//! search keeps (issue #6152)
/** The run-time search (match_call_arguments(), QoreFunction::runtimeFindVariant()) takes the explicit type arguments
    of a call only for a generic variant: a variant without type parameters is a candidate of the call as well, and is
    selected when it matches the arguments better, as m(auto x) for m<Obj>(o) beside m<X>(X x) when o is a deleted
    object.  So it is a candidate at parse time too when \a keep_plain is set: when a generic variant takes the explicit
    type arguments (QoreFunction::parseHasExplicitTypeArgsVariant()); otherwise the explicit type arguments match no
    variant, as before.
*/
static inline bool qore_parse_infer_candidate_type_args(const AbstractQoreFunctionVariant* variant,
        const type_vec_t& arg_types, const std::vector<bool>* supplied, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const type_vec_t* explicit_type_args, bool keep_plain,
        bool& bound_deferred) {
    if (keep_plain && !qore_get_variant_generic_signature(variant)) {
        if (type_param_inst) {
            type_param_inst->clear();
        }
        return true;
    }
    if (!qore_parse_resolve_generic_signature(variant)) {
        return false;
    }
    QoreParseBoundDeferredHelper bound_deferred_helper(bound_deferred);
    return qore_infer_signature_type_args(variant, arg_types, supplied, receiver_type_info, type_param_inst,
        explicit_type_args);
}

//! Returns true if a variant none of whose parameters has a type cannot be selected at run time instead of the
//! variant chosen so far, which matches as many arguments with a higher score
/** An untyped parameter (auto) matches every value with QTI_WILDCARD at run time, while a typed parameter that the
    type of its argument is accepted by matches the value with QTI_AMBIGUOUS or more (QTI_IGNORE for an omitted
    argument with a default, as for the untyped parameter); so the chosen variant, which has a typed parameter with a
    higher parse score, has the higher score at run time for every value of the arguments' types: it is committed at
    parse time instead of resolving the call at run time.  An argument without a value is handled by
    QoreFunction::parseOtherVariantMayMatch().

    That holds only if the chosen variant can take the call at run time at all: with more arguments than it has
    parameters, and no use of extra arguments, a call in a Program with strict arguments is an error for it (see
    QoreFunction::runtimeFindVariant()), so the call selects a variant that takes extra arguments instead, such as the
    variant of a Java method that takes its variable arguments as separate arguments (module jni), whose parameters
    have no types.  The Program of the call is not known at parse time: such a call is resolved at run time.
*/
bool qore_partial_call_args(const AbstractFunctionSignature* sig, size_t nargs) {
    // a call without arguments gives no parameter, and one that gives every parameter is complete
    if (!nargs) {
        return false;
    }
    const unsigned num_params = sig->numParams();
    for (unsigned pi = nargs; pi < num_params; ++pi) {
        if (!sig->hasDefaultArg(pi)) {
            return true;
        }
    }
    return false;
}

bool qore_partial_named_call_args(const AbstractFunctionSignature* sig, const std::vector<bool>& supplied) {
    const unsigned num_params = sig->numParams();
    bool given = false;
    bool missing = false;
    for (unsigned pi = 0; pi < num_params; ++pi) {
        if (pi < supplied.size() && supplied[pi]) {
            given = true;
        } else if (!sig->hasDefaultArg(pi)) {
            missing = true;
        }
    }
    return given && missing;
}

int qore_check_chosen_variant_args(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        const char* class_name, const char* name, ExceptionSink* xsink) {
    if (!variant || !(variant->getFlags() & QCF_NO_PARTIAL_ARGS)) {
        return 0;
    }
    const AbstractFunctionSignature* sig = variant->getSignature();
    size_t nargs = args ? args->size() : 0;
    if (!qore_partial_call_args(sig, nargs)) {
        return 0;
    }
    xsink->raiseException("RUNTIME-OVERLOAD-ERROR", "%s%s%s(%s) takes all its parameters without a default value or "
        "none, but the call gives %zu argument(s)", class_name ? class_name : "", class_name ? "::" : "",
        name ? name : "", sig->getSignatureText(), nargs);
    return -1;
}

bool qore_variant_takes_call_arity(unsigned num_args, unsigned nparams, bool uses_extra_args) {
    return num_args <= nparams || uses_extra_args;
}

static bool qore_untyped_variant_cannot_win(const AbstractQoreFunctionVariant* chosen, bool variant_untyped,
        int variant_pmatch, int pmatch, int max_pscore, int score, unsigned num_args) {
    if (!chosen || !variant_untyped || variant_pmatch != pmatch || max_pscore >= score) {
        return false;
    }
    return qore_variant_takes_call_arity(num_args, chosen->getSignature()->numParams(),
        chosen->getFlags() & QCF_USES_EXTRA_ARGS);
}

static bool qore_infer_signature_type_args_runtime(const AbstractQoreFunctionVariant* variant,
        const QoreListNode* args, const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
        const QoreTypeParamInstantiation* explicit_inst = nullptr) {
    const UserSignature* sig = qore_get_variant_generic_signature(variant);
    if (!sig) {
        if (type_param_inst) {
            type_param_inst->clear();
        }
        return true;
    }

    const size_t nargs = args ? args->size() : 0;
    auto argument_type = [args](size_t i) { return qore_get_runtime_value_type_info(args->retrieveEntry(i)); };
    if (sig->positional_type_params && sig->resolved && type_param_inst && nargs == sig->numParams()
            && (!explicit_inst || explicit_inst->type_args.size() <= nargs)) {
        // The signature already proves the mapping. An exact explicit argument agrees with inference; a
        // different one needs the usual substitution and compatibility check. NOTHING may need a default.
        type_param_inst->type_args.clear();
        type_param_inst->type_args.reserve(nargs);
        for (size_t i = 0; i < nargs; ++i) {
            const QoreTypeInfo* actual = argument_type(i);
            if (!QoreTypeInfo::hasType(actual) || actual == nothingTypeInfo) {
                break;
            }
            if (explicit_inst && i < explicit_inst->type_args.size()
                    && (explicit_inst->type_args[i] != actual || qore_type_contains_type_parameter(actual))) {
                break;
            }
            type_param_inst->type_args.push_back(actual);
        }
        if (type_param_inst->type_args.size() == nargs) {
            type_param_inst->owner = sig;
            return true;
        }
    }

    return qore_infer_signature_type_args_impl(sig, nargs, argument_type, nullptr, receiver_type_info, type_param_inst,
        nullptr, explicit_inst);
}

static bool qore_named_position_filled(const std::vector<size_t>& source_to_param, size_t pi);

namespace {
struct DefaultCallMatchPolicy {
    qore_type_result_e match(const QoreTypeInfo* ti, QoreValue arg, int& quality, bool& elements,
            unsigned index) const {
        return QoreTypeInfo::runtimeAcceptsCallArg(ti, arg, quality, elements);
    }
};

struct LexicalUserCallMatchPolicy {
    const UserSignature* signature;
    qore_type_result_e match(const QoreTypeInfo* ti, QoreValue arg, int& quality, bool& elements,
            unsigned index) const {
        return QoreTypeInfo::runtimeAcceptsCallArg(ti, arg, quality, elements,
            signature->getParameterPolicy(index));
    }
};

struct LexicalNativeCallMatchPolicy {
    LexicalSemanticPolicy policy;
    qore_type_result_e match(const QoreTypeInfo* ti, QoreValue arg, int& quality, bool& elements,
            unsigned index) const {
        return QoreTypeInfo::runtimeAcceptsCallArg(ti, arg, quality, elements, policy);
    }
};

// A match at run time ranks the variants by the sum of the scores of their parameters, then by the number of their
// parameters matched exactly (QTI_IDENT), then by the quality, as parseFindVariant() ranks them (qore#8993): the number
// of exact matches is counted in the quality above its 16 bits, so that runtimeFindVariantImpl() compares the score,
// then the quality
static constexpr int qore_call_exact_match_bonus = 1 << 16;

template <typename MatchPolicy>
QORE_INTERN_ALWAYS_INLINE QoreCallMatch match_call_arguments(const AbstractQoreFunctionVariant* variant,
        const AbstractFunctionSignature* sig, const QoreCallMatchInput& input, MatchPolicy policy) {
    const bool substitute = sig->needsTypeParameterSubstitution();
    // A fresh candidate has no instantiation to clear. Ordinary signatures need neither inference nor a
    // generic-owner lookup; generic declarations with no parameter in their signature still need defaults.
    if ((substitute || sig->declaresTypeParameters())
            && !qore_infer_signature_type_args_runtime(variant, input.args, input.receiver_type_info,
                &input.candidate_inst, input.explicit_inst)) {
        return {};
    }
    const unsigned num_params = sig->numParams();
    if (!input.nargs && !num_params) {
        return {0, 0, 0, true};
    }
    // a variant that cannot score as high as the best match so far is not a candidate: a parameter with a type
    // matches with QTI_IDENT at most, and one without (auto, or untyped) with QTI_WILDCARD, which counts as well
    // (qore#8433: a variant with more parameters without a type was discarded below its score)
    const unsigned num_param_types = sig->getParamTypes();
    assert(num_param_types <= num_params);
    if (static_cast<int>(num_param_types * QTI_IDENT + (num_params - num_param_types) * QTI_WILDCARD)
            < input.best_score) {
        return {};
    }
    QoreCallMatch match{0, 0, num_params, false};
    for (unsigned pi = 0; pi < num_params; ++pi) {
        const QoreTypeInfo* t = substitute
            ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), input.receiver_type_info,
                &input.candidate_inst)
            : sig->getParamTypeInfo(pi);
        QoreValue n = input.args ? input.args->retrieveEntry(pi) : QoreValue();
        int rc;
        int quality = 0;
        if ((n.isNothing() || qore_is_defaulted_null_soft_arg(t, n, sig->hasDefaultArg(pi)))
                && sig->hasDefaultArg(pi)) {
            rc = QTI_IGNORE;
        } else {
            rc = qore_runtime_accepts_call_arg(t, n, quality, input.elements_checked, policy, pi);
            if (rc == QTI_NOT_EQUAL) {
                qore_note_refused_type(t);
                return {};
            }
            if (pi >= input.nargs
                    || (input.named_positions && !qore_named_position_filled(*input.named_positions, pi))) {
                rc = QTI_IGNORE;
            }
        }
        // the bound above takes a parameter without a type to match with QTI_WILDCARD at most
        assert(rc <= QTI_WILDCARD || QoreTypeInfo::hasType(sig->getParamTypeInfo(pi)));
        if (t && rc != QTI_IGNORE) {
            assert(rc > QTI_NOT_EQUAL && rc <= QTI_IDENT);
            match.score += rc;
            match.quality += quality + (rc == QTI_IDENT ? qore_call_exact_match_bonus : 0);
        }
    }
    return match;
}
}

QoreCallMatch qore_match_default_call(const AbstractQoreFunctionVariant* variant,
        const AbstractFunctionSignature* sig, const QoreCallMatchInput& input) {
    return match_call_arguments(variant, sig, input, DefaultCallMatchPolicy{});
}

QoreCallMatch qore_match_lexical_user_call(const AbstractQoreFunctionVariant* variant,
        const UserSignature* sig, const QoreCallMatchInput& input) {
    return match_call_arguments(variant, sig, input, LexicalUserCallMatchPolicy{sig});
}

QoreCallMatch AbstractQoreFunctionVariant::matchLexicalInvocationArguments(const QoreCallMatchInput& input,
        LexicalSemanticPolicy policy) const {
    if (isUser()) {
        return matchCallArguments(input);
    }
    return match_call_arguments(this, getSignature(), input, LexicalNativeCallMatchPolicy{policy});
}

static const QoreTypeInfo* getParamLocalTypeInfo(const QoreTypeInfo* ti) {
    // Keep AOT-deserialized signatures aligned with parseInitPushLocalVars():
    // omitted *reference arguments start as unrestricted local cells.
    return ti == referenceOrNothingTypeInfo ? anyTypeInfo : ti;
}

size_t InternalOwnerIndex::get(const qore_class_private* qc) {
    std::pair<std::unordered_map<qore_classid_t, size_t>::iterator, bool> i
        = ids.insert(std::make_pair(qc->classID, classes.size()));
    if (i.second) {
        classes.push_back(qc);
        if (qc->injectedClass && qc->injectedClass != qc) {
            injected.push_back(i.first->second);
        }
    }
    return i.first->second;
}

bool InternalOwnerSet::contains(const qore_class_private& qc) const {
    // the same class or a copy of it, which has its ID
    std::unordered_map<qore_classid_t, size_t>::const_iterator i = index->ids.find(qc.classID);
    if (i != index->ids.end() && test(i->second)) {
        return true;
    }
    // a class injected in place of a class of the set, or the class context's injected class: as sameClass()
    for (size_t j : index->injected) {
        if (test(j) && index->classes[j]->sameClass(qc)) {
            return true;
        }
    }
    if (qc.injectedClass && qc.injectedClass != &qc) {
        for (size_t j = 0, e = index->classes.size(); j < e; ++j) {
            if (test(j) && index->classes[j]->sameClass(qc)) {
                return true;
            }
        }
    }
    return false;
}

void MethodFunctionBase::resolveOwnerCopies() {
    // an index and a set shared by several entries are copied once; a class's copy keeps its ID
    std::unordered_map<const InternalOwnerIndex*, std::shared_ptr<InternalOwnerIndex>> indexes;
    std::unordered_map<const InternalOwnerSet*, owner_set_t> copies;
    // the sets copied are kept until the end, so that their addresses, the keys of the copies, are not reused
    std::vector<owner_set_t> copied;
    for (INode& n : ilist) {
        if (!n.owners()) {
            continue;
        }
        owner_set_t& c = copies[n.owners()];
        if (!c) {
            copied.push_back(owner_set_t(n.owners()));
            std::shared_ptr<InternalOwnerIndex>& ci = indexes[n.owners()->index.get()];
            if (!ci) {
                ci = std::make_shared<InternalOwnerIndex>();
                for (const qore_class_private* qc : n.owners()->index->classes) {
                    ci->get(qore_class_private_get_new_copy(qc));
                }
            }
            c = make_owner_set(ci);
            c->bits = n.owners()->bits;
        }
        n.setOwners(c);
    }
}

QoreFunction* IList::getFunctionAt(const qore_class_private* class_ctx, const qore_class_private*& last_class,
        const_iterator aqfi, bool& internal_access) const {
    QoreFunction* rv = (*aqfi).func;
    const QoreClass* fc = rv->getClass();
    if (fc) {
        // get the function's class
        last_class = qore_class_private::get(*fc);
        if (last_class && class_ctx) {
            // set the internal access flag
            // by identity, never by name and signature (qore#7036)
            internal_access = last_class->sameClass(*class_ctx);
        }
    }
    return rv;
}

QoreFunction* IList::getNextFunction(const qore_class_private* class_ctx, const qore_class_private*& last_class,
        const_iterator& aqfi, const_iterator aqfe, bool& internal_access) const {
    // an ancestor that the context cannot access is skipped: the search continues with the ancestors after it, as a
    // path that it cannot access does not hide another path from it; the ancestors on the inaccessible path have its
    // access or a more restrictive one, unless another path reaches them (qore#7381)
    for (; aqfi != aqfe; ++aqfi) {
        const INode& n = *aqfi;
        // a private:internal ancestor is accessible only to the code of the classes whose private:internal
        // inheritance reaches it, by identity (qore#7036), not to the code of the other classes of the hierarchy
        // (qore#7410)
        if (last_class && n.access() != Public && !(class_ctx && (n.access() == Private
                || (n.access() == Internal && n.owners()->contains(*class_ctx))))) {
            continue;
        }
        return getFunctionAt(class_ctx, last_class, aqfi, internal_access);
    }
    return nullptr;
}

// inline (as before qore#7381): the run-time variant search calls it for every call whose variant was not resolved
// at parse time; an entry that the context can access without the search (the function itself, a public ancestor,
// a private one from a class context) is taken here without a call, and only the search past an inaccessible
// ancestor is one
inline QoreFunction* IList::getFunction(const qore_class_private* class_ctx, const qore_class_private*& last_class,
        const_iterator& aqfi, const_iterator aqfe, bool& internal_access) const {
    assert(aqfi != aqfe);
    if (!last_class || (*aqfi).access() == Public || (class_ctx && (*aqfi).access() == Private)) {
        return getFunctionAt(class_ctx, last_class, aqfi, internal_access);
    }
    return getNextFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
}

bool AbstractFunctionSignature::compare(const AbstractFunctionSignature& sig, bool relaxed_match,
        const QoreTypeInfo* receiver, bool implements_abstract) const {
    if (num_param_types != sig.num_param_types) {
        return false;
    }
    if (implements_abstract) {
        // Every call admitted by the declaration must still be valid, including a named call omitting a
        // particular parameter. The implementation may accept extra arguments or provide extra defaults.
        if (sig.varargs && !varargs) {
            return false;
        }
        for (unsigned i = 0; i < sig.numParams(); ++i) {
            if (sig.hasDefaultArg(i) && !hasDefaultArg(i)) {
                return false;
            }
        }
    } else if (varargs != sig.varargs || min_param_types != sig.min_param_types) {
        return false;
    }

    // the type parameters of generic methods belong to each signature: they correspond by position, so the type
    // parameters of both signatures are given those of this signature, which normalizes both alike (qore#6018)
    const UserSignature* ua = declaresTypeParameters() ? dynamic_cast<const UserSignature*>(this) : nullptr;
    const UserSignature* ub = sig.declaresTypeParameters() ? dynamic_cast<const UserSignature*>(&sig) : nullptr;
    QoreTypeParamInstantiation a_inst, b_inst;
    if (ua || ub) {
        if (!ua || !ub || ua->getTypeParameterCount() != ub->getTypeParameterCount()) {
            return false;
        }
        a_inst.owner = ua;
        b_inst.owner = ub;
        for (size_t i = 0, e = ua->getTypeParameterCount(); i < e; ++i) {
            a_inst.type_args.push_back(ua->getTypeParameterType(i));
        }
        b_inst.type_args = a_inst.type_args;
        // the type parameters accept the same types: the same bounds
        for (size_t i = 0, e = ua->getTypeParameterCount(); i < e; ++i) {
            if (!QoreTypeInfo::equal(
                    qore_substitute_type_params_if_needed(ua->getTypeParameterBoundTypeInfo(i), receiver, &a_inst),
                    qore_substitute_type_params_if_needed(ub->getTypeParameterBoundTypeInfo(i), receiver, &b_inst))) {
                return false;
            }
        }
    }

    // the types of a generic class's abstract method are those of the specialization that the class inherits
    auto sig_type = [receiver, ub, &b_inst] (const QoreTypeInfo* ti) {
        return (receiver || ub) ? qore_substitute_type_params_if_needed(ti, receiver, ub ? &b_inst : nullptr) : ti;
    };
    auto this_type = [ua, &a_inst] (const QoreTypeInfo* ti) {
        return ua ? qore_substitute_type_params_if_needed(ti, nullptr, &a_inst) : ti;
    };
    // a type parameter of each method itself at the same position: the same type, with or without "*"
    auto same_method_type_param = [ua, ub] (const QoreTypeInfo* ati, const QoreTypeInfo* bti, bool& same) -> bool {
        if (!ua) {
            return false;
        }
        const QoreTypeParameterTypeInfo* atp = qore_get_type_parameter_type_info(ati);
        const QoreTypeParameterTypeInfo* btp = qore_get_type_parameter_type_info(bti);
        if (!atp || !btp || atp->getOwnerSignature() != ua || btp->getOwnerSignature() != ub) {
            return false;
        }
        same = atp->getIndex() == btp->getIndex() && atp->isOrNothing() == btp->isOrNothing();
        return true;
    };
    const QoreTypeInfo* sig_return_type = sig_type(sig.returnTypeInfo);

    // return types for abstract methods must be compatible if present
    // a type parameter of each method at the same position: this signature may return it without "*" for "*" (a
    // narrower type), as for any other return type
    const QoreTypeParameterTypeInfo* rtp_this = ua ? qore_get_type_parameter_type_info(returnTypeInfo) : nullptr;
    const QoreTypeParameterTypeInfo* rtp_sig = ua ? qore_get_type_parameter_type_info(sig.returnTypeInfo) : nullptr;
    if (rtp_this && rtp_sig && rtp_this->getOwnerSignature() == ua && rtp_sig->getOwnerSignature() == ub) {
        if (rtp_this->getIndex() != rtp_sig->getIndex() || (rtp_this->isOrNothing() && !rtp_sig->isOrNothing())) {
            return false;
        }
    } else if (sig_return_type != nothingTypeInfo) {
        bool may_not_match = false;
        qore_type_result_e res = QoreTypeInfo::parseAccepts(sig_return_type, this_type(returnTypeInfo),
            may_not_match);
        // a type parameter of a class (not of a method, whose owner is its signature)
        const QoreTypeParameterTypeInfo* rtpi = qore_get_type_parameter_type_info(sig_return_type);
        bool raw_generic_type_param = rtpi && rtpi->getOwnerClass()
            && qore_class_private::get(*rtpi->getOwnerClass())->rawConstructionDefaultsToAuto();
        if (!res || (may_not_match && !relaxed_match
                // auto/any return types always accept any concrete return type
                && sig_return_type != autoTypeInfo
                && sig_return_type != anyTypeInfo
                && !raw_generic_type_param)) {
            //printd(5, "AbstractFunctionSignature::compare() rt: %s is not compatible with %s (%p %p)\n",
            //    QoreTypeInfo::getName(returnTypeInfo), QoreTypeInfo::getName(sig.returnTypeInfo), returnTypeInfo,
            //    sig.returnTypeInfo);
            return false;
        }
    }

    for (unsigned i = 0; i < typeList.size(); ++i) {
        bool same_param = false;
        if (i < sig.typeList.size() && same_method_type_param(typeList[i], sig.typeList[i], same_param)) {
            if (!same_param) {
                return false;
            }
            continue;
        }
        const QoreTypeInfo* ti = sig.typeList.size() <= i
            ? nullptr
            : sig_type(sig.typeList[i]);
        const QoreTypeInfo* this_ti = this_type(typeList[i]);
        bool match;
        if (relaxed_match) {
            //printd(5, "AbstractFunctionSignature::compare() param %d (%s =~ %s) %d\n", i,
            //    QoreTypeInfo::getName(typeList[i]), QoreTypeInfo::getName(ti),
            //    QoreTypeInfo::parseAccepts(typeList[i], ti));
            match = QoreTypeInfo::parseAccepts(this_ti, ti) >= QTI_WILDCARD;
        } else {
            //printd(5, "AbstractFunctionSignature::compare() param %d (%s =~ %s) %d\n", i,
            //    QoreTypeInfo::getName(typeList[i]), QoreTypeInfo::getName(ti),
            //    QoreTypeInfo::runtimeTypeMatch(typeList[i], ti));
            match = QoreTypeInfo::runtimeTypeMatch(this_ti, ti) >= QTI_NEAR;
        }

        if (!match) {
            //printd(5, "AbstractFunctionSignature::compare() param %d %s != %s\n", i,
            //    QoreTypeInfo::getName(typeList[i]), QoreTypeInfo::getName(ti));
            return false;
        }
    }

    //printd(5, "AbstractFunctionSignature::compare() rv: '%s' '%s' == rv: '%s' '%s' TRUE\n",
    //    QoreTypeInfo::getName(returnTypeInfo), str.c_str(), QoreTypeInfo::getName(sig.returnTypeInfo),
    //    sig.str.c_str());
    return true;
}

QoreParseOptions AbstractQoreFunctionVariant::getParseOptions(const QoreParseOptions& po) const {
    return is_user ? getUserVariantBase()->getParseOptions(po) : po;
}

void AbstractQoreFunctionVariant::parseResolveUserSignature() {
    UserVariantBase* uvb = getUserVariantBase();
    if (uvb)
        uvb->getUserSignature()->resolve();
}

bool AbstractQoreFunctionVariant::hasBody() const {
    return is_user ? getUserVariantBase()->hasBody() : true;
}

LocalVar* AbstractQoreFunctionVariant::getSelfId() const {
    const UserVariantBase* uvb = getUserVariantBase();
    if (!uvb) {
        return nullptr;
    }
    return uvb->getUserSignature()->getSelfId();
}

static void append_explicit_type_args(QoreString& desc, const type_vec_t* explicit_type_args) {
    if (!explicit_type_args || explicit_type_args->empty()) {
        return;
    }
    desc.concat('<');
    for (size_t i = 0, e = explicit_type_args->size(); i < e; ++i) {
        desc.concat(QoreTypeInfo::getPath((*explicit_type_args)[i]));
        if (i + 1 < e) {
            desc.concat(", ");
        }
    }
    desc.concat('>');
}

static void do_call_name(QoreString &desc, const QoreFunction* func, const type_vec_t* explicit_type_args = nullptr) {
    const char* class_name = func->className();
    if (class_name)
        desc.sprintf("%s::", class_name);
    desc.concat(func->getName());
    append_explicit_type_args(desc, explicit_type_args);
    desc.concat('(');
}

static void add_args(QoreString &desc, const QoreListNode* args) {
    if (!args || !args->size())
        return;

    for (unsigned i = 0; i < args->size(); ++i) {
        const QoreValue n = args->retrieveEntry(i);
        QoreString scratch;
        const char* tname = n.getFullTypeName(true, scratch);
        desc.concat(tname);
        if (i != (args->size() - 1))
            desc.concat(", ");
    }
}

//! Returns true if evaluating AST call arguments \a args cannot run user code, acquire Program locks, or
//! trigger side effects (only literals/constants and thread-private non-closure, non-reference VT_LOCAL reads;
//! qore#8207).
static bool qore_args_are_side_effect_free(const QoreListNode* args) {
    if (!args || !args->needs_eval()) {
        return true;
    }
    for (size_t i = 0, e = args->size(); i < e; ++i) {
        QoreValue v = args->retrieveEntry(i);
        if (!v.needsEval()) {
            continue;
        }
        if (v.getType() == NT_VARREF) {
            const VarRefNode* vr = v.get<const VarRefNode>();
            if (vr->getType() == VT_LOCAL && !vr->isGlobalDecl() && !vr->has_effect()
                    && vr->ref.id && !vr->ref.id->closureUse() && !vr->isRef()) {
                continue;
            }
        }
        return false;
    }
    return true;
}

template <typename ListPtr>
static QORE_INTERN_ALWAYS_INLINE void qore_eval_call_args(QoreListNodeEvalOptionalRefHolder& tmp, ListPtr args) {
    if (args && args->needs_eval() && qore_has_pending_program_entry() && !qore_args_are_side_effect_free(args)) {
        // Release any pending lookup Program entry before evaluating side-effecting AST argument expressions so
        // the caller never holds target Program thread_count while arbitrary user code runs (matching the
        // compiled modes' CheckCallTarget behaviour and preventing deadlocks / deferred-delete re-entry; qore#8207).
        qore_release_pending_program_entry();
    }
    tmp.assignEval(args);
}

// SCU callers can build the call state directly: an out-of-line constructor needs all of its arguments
// staged on the caller's stack. Keep the much larger init() out of line, with its shorter argument list.
// In separate-compilation builds the constructor body is not visible to QoreClass.cpp and must be emitted.
#if QORE_LIB_SINGLE_COMPILATION_UNIT
#define QORE_CEH_CONSTRUCTOR_INLINE QORE_INTERN_ALWAYS_INLINE
#else
#define QORE_CEH_CONSTRUCTOR_INLINE
#endif
QORE_CEH_CONSTRUCTOR_INLINE CodeEvaluationHelper::CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, qore_call_t n_ct, bool is_copy, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        ThreadData* n_td)
    : ct(n_ct), call_flags(n_call_flags), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        // the thread's data is looked up here if the caller does not have it, and kept in n_td for init()
        loc(take_runtime_call_location(n_td ? n_td : (n_td = qore_get_thread_data()), call_flags)),
        tmp(n_xsink), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation) {
    // Qore code must never be started on an async I/O thread answering a fast route
    QORE_ASSERT_NOT_IN_FAST_ROUTE();
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }

    setCallName(func);
    // taken before the arguments are evaluated, so that a call in an argument expression does not take it
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    init(func, variant, is_copy, cctx, self, pgm_ctx, n_td);
}

QORE_CEH_CONSTRUCTOR_INLINE CodeEvaluationHelper::CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, qore_call_t n_ct, bool is_copy, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        const QoreClosureBase* n_closure)
    : ct(n_ct), call_flags(n_call_flags), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        loc(take_runtime_call_location(qore_get_thread_data(), call_flags)),
        tmp(n_xsink), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation), closure(n_closure) {
    // Qore code must never be started on an async I/O thread answering a fast route
    QORE_ASSERT_NOT_IN_FAST_ROUTE();
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }

    setCallName(func);
    // taken before the arguments are evaluated, so that a call in an argument expression does not take it
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    init(func, variant, is_copy, cctx, self, pgm_ctx);
}

QORE_CEH_CONSTRUCTOR_INLINE CodeEvaluationHelper::CodeEvaluationHelper(LexicalSemanticPolicy invocation_policy, ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, qore_call_t n_ct, bool is_copy, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        const QoreClosureBase* n_closure)
    : ct(n_ct), call_flags(n_call_flags), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        loc(take_runtime_call_location(qore_get_thread_data(), call_flags)),
        tmp(n_xsink), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation), closure(n_closure) {
    // Qore code must never be started on an async I/O thread answering a fast route
    QORE_ASSERT_NOT_IN_FAST_ROUTE();
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }

    setCallName(func);
    // Consume the reference marker before evaluating arguments, as in the canonical entry.
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    initImpl<true>(func, variant, is_copy, cctx, self, pgm_ctx, invocation_policy);
}

QORE_CEH_CONSTRUCTOR_INLINE CodeEvaluationHelper::CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, qore_call_t n_ct, bool is_copy, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        bool n_hide_call_site, const QoreClosureBase* n_closure, ThreadData* n_td)
    : ct(n_ct), call_flags(n_call_flags), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        // the thread's data is looked up here if the caller does not have it, and kept in n_td for init()
        loc(n_hide_call_site
            ? hide_runtime_call_site(n_td ? n_td : (n_td = qore_get_thread_data()), hidden_call_site_slot,
                hidden_call_site)
            : take_runtime_call_location(n_td ? n_td : (n_td = qore_get_thread_data()), call_flags)),
        tmp(n_xsink), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation), closure(n_closure) {
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }

    setCallName(func);
    // taken before the arguments are evaluated, so that a call in an argument expression does not take it
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    init(func, variant, is_copy, cctx, self, pgm_ctx, n_td);
}

CodeEvaluationHelper::CodeEvaluationHelper(DeletedByArgs, ExceptionSink* n_xsink, RuntimeConfig& n_rc,
        const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, const char* n_name,
        QoreListNode* args, QoreObject* self, const qore_class_private* n_qc, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeParamInstantiation* n_explicit_type_param_instantiation,
        const name_vec_t* n_arg_names)
    : ct(CT_UNUSED), call_flags(0), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        loc(take_runtime_call_location(qore_get_thread_data(), call_flags)), arg_names(n_arg_names),
        tmp(n_xsink), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(nullptr),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation) {
    // as the constructor with pre-evaluated arguments that the call uses, without the test of the object, which its
    // arguments deleted: the error of the method's code is raised by the caller once the variant is known
    assert(self && !self->isValid());
    setCallName(func);
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    if (n_arg_names) {
        // the arguments are bound by name, as the constructor of a named call binds them
        assert(!variant);
        initImpl<false, true>(func, variant, false, cctx, self, pgm_ctx, {});
        return;
    }
    init(func, variant, false, cctx, self, pgm_ctx);
}

CodeEvaluationHelper::CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, const QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, const qore_class_private* cctx, QoreProgram* pgm_ctx,
        const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        const name_vec_t& n_arg_names, LexicalSemanticPolicy invocation_policy, const QoreClosureBase* n_closure)
    : ct(CT_UNUSED), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        loc(take_runtime_call_location(qore_get_thread_data(), call_flags)), arg_names(&n_arg_names),
        tmp(n_xsink), call_flags(n_call_flags), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation), closure(n_closure) {
    // Qore code must never be started on an async I/O thread answering a fast route
    QORE_ASSERT_NOT_IN_FAST_ROUTE();
    assert(!variant);
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }
    setCallName(func);
    // taken before the arguments are evaluated, so that a call in an argument expression does not take it
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    // a legacy AST call resolves and calls the variant with its own semantic policy
    if (invocation_policy.isDefault()) {
        initImpl<false, true>(func, variant, false, cctx, self, pgm_ctx, {});
    } else {
        initImpl<true, true>(func, variant, false, cctx, self, pgm_ctx, invocation_policy);
    }
}

CodeEvaluationHelper::CodeEvaluationHelper(ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, const qore_class_private* cctx, QoreProgram* pgm_ctx,
        const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        const name_vec_t& n_arg_names, LexicalSemanticPolicy invocation_policy)
    : ct(CT_UNUSED), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        loc(take_runtime_call_location(qore_get_thread_data(), call_flags)), arg_names(&n_arg_names),
        tmp(n_xsink), call_flags(n_call_flags), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation) {
    assert(!variant);
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }
    setCallName(func);
    // taken before the arguments are evaluated, so that a call in an argument expression does not take it
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    // a legacy AST call resolves and calls the variant with its own semantic policy
    if (invocation_policy.isDefault()) {
        initImpl<false, true>(func, variant, false, cctx, self, pgm_ctx, {});
    } else {
        initImpl<true, true>(func, variant, false, cctx, self, pgm_ctx, invocation_policy);
    }
}

QORE_CEH_CONSTRUCTOR_INLINE CodeEvaluationHelper::CodeEvaluationHelper(LexicalSemanticPolicy invocation_policy, ExceptionSink* n_xsink, RuntimeConfig& n_rc, const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const char* n_name, QoreListNode* args, QoreObject* self,
        const qore_class_private* n_qc, qore_call_t n_ct, bool is_copy, const qore_class_private* cctx,
        QoreProgram* pgm_ctx, const QoreTypeInfo* n_explicit_receiver_type_info,
        const QoreTypeParamInstantiation* n_explicit_type_param_instantiation, unsigned n_call_flags,
        bool n_hide_call_site)
    : ct(n_ct), call_flags(n_call_flags), name(n_name), xsink(n_xsink), rc(n_rc), qc(n_qc),
        loc(n_hide_call_site ? hide_runtime_call_site(hidden_call_site_slot, hidden_call_site)
            : take_runtime_call_location(qore_get_thread_data(), call_flags)),
        tmp(n_xsink), returnTypeInfo((const QoreTypeInfo*)-1),
        receiver_type_info(n_explicit_receiver_type_info),
        explicit_type_param_instantiation(n_explicit_type_param_instantiation) {
    if (self && !self->isValid()) {
        assert(n_qc);
        qore_raise_deleted_object_for(xsink, self, "cannot call %s::%s() on an object that has already been " \
            "deleted", qc->name.c_str(), func->getName());
        return;
    }

    setCallName(func);
    // Consume the reference marker before evaluating arguments, as in the canonical entry.
    call_ref_po = rc_take_call_reference_call(n_rc, args, &call_ref_foreign, &call_flags);
    qore_eval_call_args(tmp, args);
    if (*xsink) {
        return;
    }

    initImpl<true>(func, variant, is_copy, cctx, self, pgm_ctx, invocation_policy);
}

#undef QORE_CEH_CONSTRUCTOR_INLINE

#ifdef DEBUG
// how a QCF_NO_DOMAIN_THROW violation is reported; see qore_set_flag_violation_mode()
static std::atomic<int> qore_flag_violation_mode{QORE_FLAG_VIOLATION_ABORT};

// number of violations seen since process start
static std::atomic<int64_t> qore_flag_violation_count{0};

void qore_set_flag_violation_mode(int mode) {
    qore_flag_violation_mode.store(mode, std::memory_order_relaxed);
}

int64 qore_get_flag_violations() {
    return qore_flag_violation_count.load(std::memory_order_relaxed);
}

//! true for exceptions that QCF_NO_DOMAIN_THROW deliberately does not cover
/** These are resource-exhaustion and thread-lifecycle conditions that can be injected into any
    frame regardless of what the called code does, which is exactly why the flag is defined as
    "cannot raise a *domain* exception" rather than as a blanket nothrow guarantee.

    Out-of-memory conditions surface on the ExceptionSink as MEMORY-ALLOCATION-ERROR (when a
    C++ std::bad_alloc is caught at a builtin boundary, qore#7466) or OUT-OF-MEMORY (when a
    builtin checks an allocation failure directly).
 */
static bool qore_exception_is_exempt_from_flags(ExceptionSink* xsink) {
    const QoreValue err = xsink->getExceptionErr();
    if (err.getType() != NT_STRING) {
        return false;
    }
    // note: the error code can be held in inline short string storage, which has no QoreStringNode
    QoreStringDataHelper e(err);
    return e == "STACK-LIMIT-EXCEEDED" || e == "THREAD-CANCELLED"
        || e == "MEMORY-ALLOCATION-ERROR" || e == "OUT-OF-MEMORY";
}

//! reports a variant that raised an exception after declaring QCF_NO_DOMAIN_THROW
/** Called from ~CodeEvaluationHelper() and ~QoreBuiltinCallFrame() while an exception is propagating, so nothing
    here may throw: getExceptionErr() only reads the head exception, and printd()/assert() do not allocate through
    the Qore allocator.
 */
void qore_report_flag_violation(const AbstractQoreFunctionVariant* variant, ExceptionSink* xsink,
        const char* name) {
    if (qore_exception_is_exempt_from_flags(xsink)) {
        return;
    }
    qore_flag_violation_count.fetch_add(1, std::memory_order_relaxed);
    if (qore_flag_violation_mode.load(std::memory_order_relaxed) == QORE_FLAG_VIOLATION_RECORD) {
        return;
    }
    // note: the error code can be held in inline short string storage, which has no QoreStringNode
    QoreStringDataHelper err(xsink->getExceptionErr());
    printd(0, "QCF_NO_DOMAIN_THROW violated by '%s()': raised '%s'\n", name ? name : "<unknown>",
        err ? err.c_str() : "<non-string>");
    assert(false);
}
#endif

CodeEvaluationHelper::~CodeEvaluationHelper() {
#ifdef DEBUG
    // Verify a QCF_NO_DOMAIN_THROW claim: dbg_variant is only set once init() committed to running
    // the call, so an exception present now appeared during the call itself and escaped a frame
    // that declared it could not raise one.  This covers function, method, and pseudo-method calls
    // alike, because every one of them constructs a CodeEvaluationHelper.
    if (dbg_variant && dbg_no_exception_on_entry && xsink && *xsink
            && (dbg_variant->getFlags() & QCF_NO_DOMAIN_THROW)) {
        qore_report_flag_violation(dbg_variant, xsink, name);
    }
#endif
    if (call_ref_foreign && restore_stack) [[unlikely]] {
        qore_leave_foreign_call_reference_frame(old_foreign_call_ref_frame);
    }
    // the thread's data, looked up once for the restores that need it (qore#5725)
    ThreadData* td = nullptr;
    auto get_td = [&td]() -> ThreadData* {
        return td ? td : (td = qore_get_thread_data());
    };
    if (restore_stack) {
        if (ct == CT_BUILTIN) {
            update_runtime_stack_location(get_td(), stack_loc, old_runtime_loc);
        } else {
            update_runtime_stack_location(get_td(), stack_loc);
        }
    }
    if (restore_runtime_ctx) {
        rc.setParseOptions(old_rc_po);
        update_runtime_statement_location(get_td(), old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
    }
    // after the runtime parse options of the caller have been restored, which were computed with the replacement
    if (resume_module_own_access) {
        runtime_resume_module_own_access_override();
    }
    if (restore_rtflags) {
        QoreRuntimeFlags::set(rc, old_rtflags);
    }
    if (restore_call_program_context) {
        set_program_call_context(get_td(), old_call_program_context);
    }
    if (restore_receiver_type_info) {
        runtime_set_receiver_type_info(get_td(), old_receiver_type_info);
    }
    // one test for the calls that are not generic
    if (generic_frame) {
        if (generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION) {
            runtime_set_type_param_instantiation(old_type_param_instantiation);
        }
        if (generic_frame & GF_TYPE_UNSAFE) {
            qore_type_unsafe_frame_add(-1);
        }
    }
    if (returnTypeInfo != (const QoreTypeInfo*)-1) {
        saveReturnTypeInfo(get_td(), returnTypeInfo);
    }
    // the call site that was pending when the code started, hidden while it ran
    if (hidden_call_site) {
        *hidden_call_site_slot = hidden_call_site;
    }
}

//! the name of a frame of a call that did not start (see CodeEvaluationHelper::setCallName())
/** Never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424); not a
    function-local static, see "One-time initialization" in design/fork-handlers.md
*/
static const QoreNeverDestroyed<std::string> no_call_name_storage;
static const std::string& no_call_name = no_call_name_storage.value;

const std::string& CodeEvaluationCallName::build(const qore_class_private* qc, const QoreFunction* func) const {
    if (!func) {
        return no_call_name;
    }
    std::unique_ptr<std::string> n(new std::string);
    if (qc) {
        *n = qc->name.c_str();
        *n += "::";
    }
    *n += func->getName();
    std::string* expected = nullptr;
    if (name.compare_exchange_strong(expected, n.get(), std::memory_order_acq_rel, std::memory_order_acquire)) {
        return *n.release();
    }
    // another thread installed the same name first
    return *expected;
}

namespace {
//! Keeps the original values of the arguments converted for a variant (see CodeEvaluationHelper::prepareDefaultArgsImpl())
class CodeEvaluationArgRestoreHelper {
public:
    //! the original values of the converted arguments; created with the first one (see prepareDefaultArgsImpl())
    std::unique_ptr<CodeEvaluationHelper::arg_restore_vec_t> args;

    CodeEvaluationArgRestoreHelper(ExceptionSink* xsink) : xsink(xsink) {
    }

    ~CodeEvaluationArgRestoreHelper() {
        if (args) {
            for (auto& i : *args) {
                i.second.discard(xsink);
            }
        }
    }

    //! Puts the original values back into the argument list, which then holds them
    void restore(QoreListNodeEvalOptionalRefHolder& tmp) {
        if (!args) {
            return;
        }
        for (auto i = args->rbegin(), e = args->rend(); i != e; ++i) {
            auto edit = tmp.editEntry(i->first);
            QoreValue& p = edit.get();
            p.discard(xsink);
            p = i->second;
        }
        args->clear();
    }

private:
    ExceptionSink* xsink;
};
}

//! Returns true if the variant is one of the uncontrolled APIs that are judged by the Program that calls them
/** SandboxManager::isGoverned(), SandboxManager::getGoverningPolicies() and SandboxManager::callWithSystemPolicy()
    exist for trusted infrastructure acting for sandboxed code: they report the sandbox of the code that called the
    infrastructure, or lift its policy for the infrastructure's own I/O.  A call of one of them is therefore refused
    only if the Program of the code that makes it (the Program running when the call is made: for a call reference or
    a closure, the Program that created it) is sandboxed (qore_program_is_sandboxed(): it has a sandbox, or sandboxed
    code created it or loaded it by a path that it chose), and then by every sandbox that governs the calling code
    as its own: a Program's own manager that governs alone (also a trusted one) ends the lookup, so the restricted
    callers of the code of a Program whose own sandbox allows uncontrolled APIs do not count here, as they do for
    every other API of the domain (qore#8947; qore_calling_code_sandbox_allows_uncontrolled_apis()); sandboxed code
    cannot establish a barrier of its own, nor can a Program that it creates.  Code of a Program that
    is not sandboxed may call them for a sandboxed caller further down the call stack, for the provenance of the
    object or callback that it runs, and in a thread that sandboxed code started.

    Only reached when a governing sandbox refuses the call, so the comparisons do not cost the calls that are
    allowed.
*/
static bool is_caller_judged_uncontrolled_api(const QoreFunction* func, const AbstractQoreFunctionVariant* variant) {
    const QoreClass* cls = variant->getClass();
    if (!cls || cls->getID() != CID_SANDBOXMANAGER) {
        return false;
    }
    const char* name = func->getName();
    return !strcmp(name, "isGoverned") || !strcmp(name, "getGoverningPolicies")
        || !strcmp(name, "callWithSystemPolicy");
}

//! Refuses a call of an uncontrolled API to code that a sandbox governs, unless the sandbox allows them (qore#5741)
/** Uncontrolled APIs (QDOM_UNCONTROLLED_API: the Java classes of the jni module, the Python objects of the python
    module, ...) do I/O and run code that the sandbox does not see.  The sandbox is resolved as for a filesystem or
    network policy check: the Programs on the call stack, the provenance of the object or callback being run, and a
    sandbox inherited by the thread; a system-policy capability of trusted code is not governed.  Called once the
    variant of the call is fixed and before any default argument is evaluated, so that a variant found when the call
    was parsed is checked as well and a refused call runs no code; the variants of other functional domains do not
    resolve the sandbox.

    Only builtin variants are checked: the functionality of a user variant includes the domain of its class, so a
    user class that inherits a builtin class of the domain (a Qore class that extends a Java class, for example) has
    the domain on each of its methods, but its user code runs in %Qore, which the sandbox controls; the builtin
    methods that the user code calls are checked when they are called.  The destructor of a builtin class is not
    checked either: it releases what the object holds, and the object is destroyed whatever the sandbox decides.

    The sandbox introspection and barrier APIs (SandboxManager::isGoverned(), SandboxManager::getGoverningPolicies()
    and SandboxManager::callWithSystemPolicy(); see is_caller_judged_uncontrolled_api()) are judged by the Program of
    the code that makes the call only: trusted code calls them for the sandboxed code that calls it.

    @return 0 if the call may proceed, -1 if it is refused (INVALID-FUNCTION-ACCESS raised)
*/
// returns the domain bits of \a dom that the parse options \a po do not allow (QDOM_DEFAULT if all are allowed)
static int64 qore_denied_domains(int64 dom, const QoreParseOptions& po);

static QORE_INTERN_NOINLINE int64 qore_get_runtime_variant_denied_domains(const AbstractQoreFunctionVariant* variant,
        int64 vflags, const QoreParseOptions& ppo, const QoreParseOptions* user_dom_po,
        const QoreCallRefCreatorOptions* call_ref_creator, const QoreCallerCode* user_dom_code,
        const QoreCallerCode* caller_code, const QoreProgram* pgm);

static void raise_invalid_function_access(ExceptionSink* xsink, const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, int64 denied);

// the domains that the check of the calling code's restrictions of a call whose builtin variant was fixed when the
// code was parsed covers: those that check_sandbox_uncontrolled_api() takes out of line already, so that the calls of
// the variants of the other domains pay nothing for it
static_assert(!(QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS & ~QORE_CALL_DECIDED_DOMAINS),
    "the domains checked for fixed builtin variants must be taken out of line by check_sandbox_uncontrolled_api()");

int64 qore_relieve_lent_caller_domains(int64 denied) {
    // a host grant (SandboxManager::callWithSystemPolicy(), a capability of SandboxManager::createSystemPolicyCall())
    // lends the external-information restriction of the calling code to the trusted code that it runs: the code that
    // a grant does not cover (a callback or an object of the restricted code, code that a sandbox governs) still has
    // it in the restrictions of the calling code
    if ((denied & QDOM_EXTERNAL_INFO) && !qore_caller_restricts_domain(QDOM_EXTERNAL_INFO)) {
        denied &= ~QDOM_EXTERNAL_INFO;
    }
    return denied;
}

//! returns the decision on the code whose module's declared functional domains relieve a call of a builtin variant
//! that runs in \a run_pgm, or nullptr if none relieves it
/** The calling code if it is in \a run_pgm (qore#8523), else, for a call through a call reference, the code that
    created the reference if the decision taken when it was created found it to be the own code of \a run_pgm
    (QoreCallRefCreatorOptions::code, qore#8553, qore#9013).  A call with no calling code, or whose calling code has no
    Program (code that runs in the Program of a library module but is not the module's own, qore#8634), is relieved by
    neither (fails closed)
*/
static QORE_INTERN_ALWAYS_INLINE const QoreCallerCode* qore_builtin_relief_code(const QoreCallerCode* caller_code,
        const QoreCallRefCreatorOptions* call_ref_creator, const QoreProgram* run_pgm) {
    if (!run_pgm || !caller_code || !caller_code->pgm) {
        return nullptr;
    }
    if (caller_code->pgm == run_pgm) {
        return caller_code;
    }
    return call_ref_creator && call_ref_creator->code.pgm == run_pgm ? &call_ref_creator->code : nullptr;
}

//! returns QDOM_EXTERNAL_INFO if \a vflags has it and the code running in \a pgm, a module's, runs for an object or a
//! call reference of code restricted from it, unless the module declares the domain for the code that \a get_code
//! decides (see qore_get_provenance_denied_domains()); \a get_code is called only for such code
template <typename GetReliefCode>
static QORE_INTERN_ALWAYS_INLINE int64 qore_provenance_denied_domains(int64 vflags, const QoreProgram* pgm,
        GetReliefCode get_code) {
    // the code of a module that runs the closure or the method of an object created for restricted code, on a thread
    // that the restricted code did not start (a worker thread of the module, a task of an I/O controller), does not
    // have the caller's restrictions in its runtime parse options: the provenance of the closure or object has them
    if (!(vflags & QDOM_EXTERNAL_INFO) || !pgm || !qore_program_is_module_inline(pgm)
            || !qore_provenance_restricts_external_info()) {
        return QDOM_DEFAULT;
    }
    // a library module that declares the domain uses it for its own code, also where no call into the module set its
    // override: only the domains that the decision on the code read, and only if it found the code to be the own
    // code of pgm (qore#9013); code of another Program that runs in pgm is not relieved
    const QoreCallerCode* code = get_code();
    assert(!code || !code->pgm || code->pgm == pgm);
    return code && code->pgm == pgm
            && !(qore_relieve_module_declared_domains(QoreParseOptions(PO_NO_EXTERNAL_INFO), code)
                & PO_NO_EXTERNAL_INFO)
        ? QDOM_DEFAULT
        : QDOM_EXTERNAL_INFO;
}

bool qore_runtime_withholds_external_info() {
    // as for a call of a builtin function of the domain, which runs in the Program of the code that makes it, in the
    // code of a host Program that runs for a borrower restricted from external information (qore#7678)
    if (qore_lent_program_refuses_external_info_builtin()) {
        return true;
    }
    // the runtime parse options of the running code, with the caller's restrictions for module code that runs for a
    // sandboxed caller, without the domains that a library module declares for its own code (as for its calls of
    // builtin code and its reads of the constants of a domain: ConstantEntry::checkRuntimeDomain())
    ThreadData* td = qore_get_thread_data();
    if (!td) {
        return false;
    }
    const QoreProgram* pgm = runtime_get_program(td);
    QoreParseOptions po = qore_relieve_running_module_code_declared_domains(runtime_get_parse_options(), td, pgm);
    if (!(po & PO_NO_EXTERNAL_INFO)) {
        // the code reading is the code running in pgm, decided now, as for the relief of module code above
        QoreCallerCode code;
        return qore_provenance_denied_domains(QDOM_EXTERNAL_INFO, pgm, [&] () -> const QoreCallerCode* {
            code = runtime_caller_code_program(td, pgm);
            return &code;
        });
    }
    return qore_relieve_lent_caller_domains(QDOM_EXTERNAL_INFO);
}

int64 qore_get_provenance_denied_domains(int64 vflags, const QoreProgram* pgm, const QoreCallerCode* caller_code,
        const QoreCallRefCreatorOptions* call_ref_creator) {
    return qore_provenance_denied_domains(vflags, pgm, [=] () {
        return qore_builtin_relief_code(caller_code, call_ref_creator, pgm);
    });
}

namespace {
//! the code that makes a call whose builtin variant was fixed when the code was parsed, as a run-time variant search
//! for the call takes it (see QoreFunction::runtimeFindVariantImpl())
struct QoreFixedCallCaller {
    //! the options of the caller, which the domains are also checked against for a call that is not made through a
    //! call reference
    const QoreParseOptions* user_dom_po;
    //! the options of the context that created the call reference that the call is made through, else nullptr; they
    //! replace the caller's, as in a run-time variant search (qore_get_runtime_variant_denied_domains())
    const QoreCallRefCreatorOptions* call_ref_creator;
    //! the code whose module's declared domains are relieved in the check against the caller's options
    const QoreCallerCode* user_dom_code;
    //! the code making the call
    const QoreCallerCode* caller_code;

    //! the options that the domains are also checked against: the creator's for a call through a call reference, else
    //! the caller's
    const QoreParseOptions* userDomPo() const {
        return call_ref_creator ? &call_ref_creator->po : user_dom_po;
    }
};
}

//! returns the domains of \a vflags, which QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS has, that the restrictions of the
//! code making a call of the builtin variant \a variant, fixed when the code was parsed, do not allow
/** The variant was checked against the options of the Program of the code when it was parsed; the code can run with
    other restrictions: module code that a sandboxed caller calls runs with the caller's restrictions too
    (qore_set_module_call_runtime_po_override()).  It is decided as a run-time variant search decides it
    (qore_get_runtime_variant_denied_domains(), with the relief of the domains that a library module declares for its
    own code), and with the restrictions that a host grant lends (qore_relieve_lent_caller_domains()), as for a variant
    found at run time
*/
static QORE_INTERN_NOINLINE int64 qore_get_fixed_builtin_caller_denied_domains(
        const AbstractQoreFunctionVariant* variant, int64 vflags, const QoreFixedCallCaller& caller) {
    assert(vflags);
    assert(!(vflags & ~(QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS | QDOM_UNCONTROLLED_API)));
    QoreParseOptions ppo = runtime_get_parse_options();
    // the common case: neither the options of the running code nor the caller's restrict the domains; module code
    // that runs for a closure or an object of restricted code can have the restriction in its provenance only
    if (!qore_denied_domains(vflags, ppo)
        && !(caller.userDomPo() && qore_denied_domains(vflags, *caller.userDomPo()))) {
        return qore_get_provenance_denied_domains(vflags, getProgram(), caller.caller_code, caller.call_ref_creator);
    }
    // a call from a foreign thread with no current Program is not checked, as in a run-time variant search
    const QoreProgram* pgm = getProgram();
    if (!pgm) {
        return QDOM_DEFAULT;
    }
    int64 denied = qore_get_runtime_variant_denied_domains(variant, vflags, ppo, caller.user_dom_po,
        caller.call_ref_creator, caller.user_dom_code, caller.caller_code, pgm);
    return denied ? qore_relieve_lent_caller_domains(denied) : QDOM_DEFAULT;
}

//! the part of check_sandbox_uncontrolled_api() for a builtin variant of the uncontrolled-API, external-information or
//! debugger domain: out of line, so that the frame of the per-call code that calls it does not grow (qore#7678)
/** @param fixed the code making the call if its variant was fixed when the code was parsed, whose restrictions are
    checked then (qore_get_fixed_builtin_caller_denied_domains()); nullptr for a variant found at run time, which the
    variant search checked
*/
static QORE_INTERN_NOINLINE int check_sandbox_restricted_builtin(const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, int64 functionality, const QoreFixedCallCaller* fixed,
        ExceptionSink* xsink) {
    // a variant fixed when the code was parsed is checked against the restrictions of the code making the call as one
    // found at run time is; not the destructor of a builtin class (see below), which is tested only for a call that is
    // refused, as the test costs more than the decision of the common case
    // a variant of the uncontrolled-API domain too while a system-policy capability runs, as one found at run time is,
    // so that a fixed call and a call resolved at run time are decided alike there (qore#8495)
    int64 fixed_checked = functionality & QORE_FIXED_VARIANT_CALLER_CHECKED_DOMAINS;
    if (fixed && (functionality & QDOM_UNCONTROLLED_API) && qore_capability_active()) {
        fixed_checked |= QDOM_UNCONTROLLED_API;
    }
    if (fixed && fixed_checked) {
        if (int64 denied = qore_get_fixed_builtin_caller_denied_domains(variant, fixed_checked, *fixed)) {
            if (!dynamic_cast<const DestructorMethodFunction*>(func)) {
                raise_invalid_function_access(xsink, func, variant, denied);
                return -1;
            }
        }
    }
    // a function of the external-information domain called by the code of a host Program that runs for a borrower
    // restricted from external information is refused as it is for the borrower, also when the call was resolved
    // when the code was parsed (qore#7678); not the destructor of a builtin class (see below)
    if ((functionality & QDOM_EXTERNAL_INFO) && qore_lent_program_refuses_external_info_builtin()
            && !dynamic_cast<const DestructorMethodFunction*>(func)) {
        std::string class_path = func->classPath();
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "the code of a Program called for code restricted from "
            "external information cannot access builtin %s '%s%s%s(%s)'; functional domain: EXTERNAL_INFO",
            !class_path.empty() ? "method" : "function", !class_path.empty() ? class_path.c_str() : "",
            !class_path.empty() ? "::" : "", func->getName(), variant->getSignature()->getSignatureText());
        return -1;
    }
    // a function of the DEBUGGER domain called by the code of a host Program in a lent call is decided for the
    // borrower, which could otherwise get the control of any Program through the host's debugger (qore#8782); not the
    // destructor of a builtin class (see below)
    if ((functionality & QDOM_DEBUGGER) && qore_lent_program_refuses_debugger_builtin()
            && !dynamic_cast<const DestructorMethodFunction*>(func)) {
        std::string class_path = func->classPath();
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "the code of a Program called for code that does not allow "
            "the debugger (see Program::callFunction()) cannot access builtin %s '%s%s%s(%s)'; "
            "functional domain: DEBUGGER (requires PO_ALLOW_DEBUGGER)",
            !class_path.empty() ? "method" : "function", !class_path.empty() ? class_path.c_str() : "",
            !class_path.empty() ? "::" : "", func->getName(), variant->getSignature()->getSignatureText());
        return -1;
    }
    if (!(functionality & QDOM_UNCONTROLLED_API)) {
        return 0;
    }
    // the restriction classes that a sandbox that allows uncontrolled APIs restricts, and that the runtime of the API
    // does not enforce (qore#7832)
    // (one walk of the governing managers: -1 if they refuse uncontrolled APIs, otherwise the classes they restrict)
    int64 sandbox_denied = 0;
    const int64 sandbox_state = qore_sandbox_uncontrolled_api_state(QoreSandboxManagerHelper::Policy);
    if (sandbox_state >= 0) {
        if (!sandbox_state || !(sandbox_denied = qore_variant_uncontrolled_api_implied_domain(variant)
                & sandbox_state)) {
            return 0;
        }
    }
    // the destructor of a builtin class is not refused: it only releases what the object holds, and the object is
    // destroyed in any case (when its last reference is released, also at the end of a scope); refusing it would only
    // leave its resources unreleased
    if (dynamic_cast<const DestructorMethodFunction*>(func)) {
        return 0;
    }
    // the sandbox introspection and barrier APIs: trusted code calls them for its sandboxed callers
    // (code compiled in another Program than the one it runs in is that Program's code, qore#7202): the code of a
    // Program that is not sandboxed, and the code of a Program whose own sandbox allows uncontrolled APIs (a trusted
    // manager), also while it runs for restricted code, which is refused every other API of the domain (qore#8947)
    if (is_caller_judged_uncontrolled_api(func, variant)
            && (!qore_calling_code_is_sandboxed() || qore_calling_code_sandbox_allows_uncontrolled_apis())) {
        return 0;
    }
    std::string class_path = func->classPath();
    if (sandbox_denied) {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "the sandbox that governs the calling code restricts %s, "
            "which uncontrolled API %s '%s%s%s(%s)' does not enforce (qore#7832)",
            qore_uncontrolled_api_class_desc(sandbox_denied).c_str(), !class_path.empty() ? "method" : "function",
            !class_path.empty() ? class_path.c_str() : "", !class_path.empty() ? "::" : "", func->getName(),
            variant->getSignature()->getSignatureText());
        return -1;
    }
    xsink->raiseException("INVALID-FUNCTION-ACCESS", "the sandbox that governs the calling code does not allow access "
        "to uncontrolled API %s '%s%s%s(%s)' (see SandboxManager::setUncontrolledApiPolicy())",
        !class_path.empty() ? "method" : "function", !class_path.empty() ? class_path.c_str() : "",
        !class_path.empty() ? "::" : "", func->getName(), variant->getSignature()->getSignatureText());
    return -1;
}

/** @param fixed returns the code making the call if its variant was fixed when the code was parsed (see
    check_sandbox_restricted_builtin()), called only for a builtin variant of the domains checked out of line, so that
    the calls of the other variants do not build it; nullptr for a variant found at run time
*/
template <typename F>
static QORE_INTERN_ALWAYS_INLINE int check_sandbox_uncontrolled_api(const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, F fixed, ExceptionSink* xsink) {
    assert(variant);
    if (variant->isUser()) {
        return 0;
    }
    int64 functionality = variant->getFunctionality();
    if (!(functionality & QORE_CALL_DECIDED_DOMAINS)) {
        return 0;
    }
    if constexpr (std::is_same_v<F, std::nullptr_t>) {
        return check_sandbox_restricted_builtin(func, variant, functionality, nullptr, xsink);
    } else {
        const QoreFixedCallCaller caller = fixed();
        return check_sandbox_restricted_builtin(func, variant, functionality, &caller, xsink);
    }
}

//! checks the functional domains of a variant found when the call is made
/** @return 0 for OK, -1 if the call is refused; an exception is raised unless the filter QRFV_ONLY_USER is given
*/
static QORE_INTERN_ALWAYS_INLINE int qore_check_found_variant_domains(const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, unsigned variant_filter, const QoreParseOptions& ppo,
        const QoreParseOptions* user_dom_po, const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code,
        const QoreCallRefCreatorOptions* call_ref_creator, QoreProgram* pgm, ExceptionSink* xsink) {
    // the domains of a builtin method variant of a call that entered another Program or that is made through a call
    // reference are also checked against the restrictions of the caller (qore#7543)
    if (int64 vflags = variant->getFunctionality()) {
        // the external-information restriction that a host grant lends is not checked (see
        // qore_relieve_lent_caller_domains()), and module code that runs for a closure or an object of
        // restricted code has the restriction of its provenance, as for a variant fixed when the code was
        // parsed
        int64 denied = qore_relieve_lent_caller_domains(qore_get_runtime_variant_denied_domains(variant,
            vflags, ppo, user_dom_po, call_ref_creator, user_dom_code, caller_code, pgm));
        if (!denied && !variant->isUser()) {
            denied = qore_get_provenance_denied_domains(vflags, pgm, caller_code, call_ref_creator);
        }
        if (denied) {
            if (!(variant_filter & QRFV_ONLY_USER)) {
                raise_invalid_function_access(xsink, func, variant, denied);
            }
            return -1;
        }
    }
    return 0;
}

//! returns the restriction classes that refuse the builtin member code of the uncontrolled-API domain of \a cls to
//! code with the options \a po, as for a builtin method of the class (qore#7832)
/** The classes that the runtime of the class does not enforce, as for PO_NO_UNCONTROLLED_APIS, without those that the
    library relief of \a code_pgm covers (see qore_uncontrolled_api_implied_denied())
*/
static int64 qore_builtin_member_uncontrolled_api_denied(int64 domain, const QoreClass& cls,
        const QoreParseOptions& po, const QoreProgram* code_pgm) {
    if (!(domain & QDOM_UNCONTROLLED_API) || !(po.getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)) {
        return 0;
    }
    int64 denied = po.getLo() & qore_class_private::get(cls)->getUncontrolledApiImpliedDomain();
    if (denied) {
        denied &= ~qore_uncontrolled_api_library_relief(code_pgm);
    }
    return denied;
}

int qore_check_builtin_member_code_domain(int64 domain, const QoreClass& cls, const char* member,
        ExceptionSink* xsink) {
    assert(domain);
    assert(xsink);
    // decided as for a builtin method of the class whose variant is found when the call is made: the call enters the
    // Program of the class (qore_get_method_pgm_context()), whose parse options it takes for the functional-domain
    // check of the variant (CodeEvaluationHelper::initImpl(), QoreFunction::runtimeFindVariantImpl()), and a call
    // that entered it from another Program is also checked against the restrictions of the caller, except for the
    // uncontrolled API domain of a class that the entered Program owns, whose objects that the caller holds are
    // capabilities of that Program (qore_get_entered_builtin_method_denied_domains(), qore#7543); a call that enters
    // no Program is checked against the runtime parse options of the caller.  A sandbox that governs the code refuses
    // uncontrolled APIs in any case (below)
    QoreCallerCode code;
    QoreParseOptions caller_po = runtime_get_call_caller_parse_options(code);
    QoreSourceProgramHolder holder(xsink);
    QoreProgram* owner = qore_get_method_pgm_context(cls, holder);
    if (*xsink) {
        return -1;
    }
    int64 denied;
    // the Program that the decision is made in: the Program entered, or the current one
    const QoreProgram* pgm;
    if (owner) {
        if (qore_program_is_module_inline(owner)) {
            // the override of a call of module code from another Program, which the options of the entered Program
            // take (CodeEvaluationHelper::initImpl()): for a sandboxed caller, its restrictions are the module code's
            // too
            RuntimeParseOptionsOverrideHelper module_po_override;
            QoreProgram* call_pgm = qore_get_call_program_context();
            QoreProgram* caller_pgm = (call_pgm && call_pgm != owner) ? call_pgm : getProgram();
            if (caller_pgm && caller_pgm != owner) {
                module_po_override.set(qore_get_module_call_runtime_po_override(owner, caller_po, caller_pgm));
            }
            const QoreParseOptions owner_po = runtime_get_effective_parse_options_for(owner);
            // no library relief: the owner's options are those of its own code, which the access enters, as a
            // method call enters it (the relief is for the library's own code only)
            denied = qore_denied_domains(domain, owner_po)
                | qore_builtin_member_uncontrolled_api_denied(domain, cls, owner_po, nullptr);
        } else {
            // a Program that is not a module's keeps its own restrictions of the options that module code takes from
            // its own Program, as when a method call of the class enters it from module code
            // (CodeEvaluationHelper::initImpl(), qore#8053); suspended whatever the caller is, as module code can also
            // make the access while the owner is the current Program or the Program context of the call (when C++ code
            // that module code calls enters the owner with QoreExternalProgramContextHelper, as the reflection module
            // does for a Class object that names it), and the replacement only ever lifts restrictions of the owner
            RuntimeModuleOwnAccessSuspendHelper own_access;
            const QoreParseOptions owner_po = runtime_get_effective_parse_options_for(owner);
            // no library relief: the owner's options are those of its own code, which the access enters, as a
            // method call enters it (the relief is for the library's own code only)
            denied = qore_denied_domains(domain, owner_po)
                | qore_builtin_member_uncontrolled_api_denied(domain, cls, owner_po, nullptr);
        }
        pgm = owner;
    } else {
        pgm = getProgram();
        // code of a module that declares a domain may use the builtin code of the domain that serves a member access
        // in its own Program, also for a sandboxed caller, whose restrictions the module code runs with, as it may
        // call a builtin method of the class (qore_get_variant_denied_domains_intern(), qore#8523); the uncontrolled
        // APIs of the class are refused for the restriction classes that their runtime does not enforce (qore#7832)
        // the restriction classes are checked with the options before that relief: a class that the module declares
        // does not lift the class that its caller imposes from the uncontrolled APIs that it calls (qore#7832)
        const QoreParseOptions class_po = runtime_get_parse_options();
        const QoreParseOptions po = (code.pgm && code.pgm == pgm)
            ? qore_relieve_module_declared_domains(class_po, &code)
            : class_po;
        // the library relief is for the Program of the code as decided only: code that the decision found not to
        // be a module's own has no Program and no relief (fail closed)
        denied = qore_denied_domains(domain, po)
            | qore_builtin_member_uncontrolled_api_denied(domain, cls, class_po, code.pgm);
    }
    // a call that entered another Program is also checked against the restrictions of the caller
    // (qore_get_runtime_variant_denied_domains())
    if (pgm && code.pgm != pgm) {
        int64 caller_domain = domain;
        if ((caller_domain & QDOM_UNCONTROLLED_API) && qore_class_private::get(cls)->ownedByProgramForCall(pgm)) {
            caller_domain &= ~QDOM_UNCONTROLLED_API;
        }
        if (caller_domain) {
            const QoreParseOptions po = code.pgm ? qore_relieve_module_declared_domains(caller_po, &code)
                : caller_po;
            // the restriction classes with the options before the relief, as above (qore#7832)
            denied |= qore_denied_domains(caller_domain, po)
                | qore_builtin_member_uncontrolled_api_denied(caller_domain, cls, caller_po, code.pgm);
        }
    }
    if (denied) {
        std::string class_path = cls.getNamespacePath(true);
        // the restriction classes of an uncontrolled API whose runtime does not enforce them (qore#7832)
        const std::string note = qore_uncontrolled_api_denial_note(denied & ~domain);
        if (member) {
            xsink->raiseException("INVALID-FUNCTION-ACCESS", "parse options do not allow access to builtin member "
                "'%s::%s'; functional domain: %s%s", class_path.c_str(), member,
                qore_describe_source_domains(denied).c_str(), note.c_str());
        } else {
            xsink->raiseException("INVALID-FUNCTION-ACCESS", "parse options do not allow access to a builtin static "
                "variable of class '%s'; functional domain: %s%s", class_path.c_str(),
                qore_describe_source_domains(denied).c_str(), note.c_str());
        }
        return -1;
    }
    // as check_sandbox_restricted_builtin() for a builtin method of the class
    if ((domain & QDOM_EXTERNAL_INFO) && qore_lent_program_refuses_external_info_builtin()) {
        std::string class_path = cls.getNamespacePath(true);
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "the code of a Program called for code restricted from "
            "external information cannot access %s%s%s of builtin class '%s'; functional domain: EXTERNAL_INFO",
            member ? "member '" : "a static variable", member ? member : "", member ? "'" : "", class_path.c_str());
        return -1;
    }
    if ((domain & QDOM_DEBUGGER) && qore_lent_program_refuses_debugger_builtin()) {
        std::string class_path = cls.getNamespacePath(true);
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "the code of a Program called for code that does not allow "
            "the debugger (see Program::callFunction()) cannot access %s%s%s of builtin class '%s'; "
            "functional domain: DEBUGGER (requires PO_ALLOW_DEBUGGER)", member ? "member '"
            : "a static variable", member ? member : "", member ? "'" : "", class_path.c_str());
        return -1;
    }
    if (domain & QDOM_UNCONTROLLED_API) {
        // one walk of the governing managers: -1 if they refuse uncontrolled APIs, otherwise the classes they
        // restrict, which refuse the member code of a class whose runtime does not enforce them (qore#7832)
        const int64 sandbox_state = qore_sandbox_uncontrolled_api_state(QoreSandboxManagerHelper::Policy);
        if (sandbox_state < 0) {
            std::string class_path = cls.getNamespacePath(true);
            xsink->raiseException("INVALID-FUNCTION-ACCESS", "the sandbox that governs the calling code does not "
                "allow access to %s%s%s of uncontrolled API class '%s' (see "
                "SandboxManager::setUncontrolledApiPolicy())", member ? "member '" : "a static variable",
                member ? member : "", member ? "'" : "", class_path.c_str());
            return -1;
        }
        if (const int64 sandbox_denied = sandbox_state
                ? (sandbox_state & qore_class_private::get(cls)->getUncontrolledApiImpliedDomain()) : 0) {
            std::string class_path = cls.getNamespacePath(true);
            xsink->raiseException("INVALID-FUNCTION-ACCESS", "the sandbox that governs the calling code restricts "
                "%s, which %s%s%s of uncontrolled API class '%s' does not enforce (qore#7832)",
                qore_uncontrolled_api_class_desc(sandbox_denied).c_str(), member ? "member '" : "a static variable",
                member ? member : "", member ? "'" : "", class_path.c_str());
            return -1;
        }
    }
    return 0;
}

#ifdef DEBUG
thread_local constinit bool qore_dbg_runtime_chosen_variant = false;
#endif

//! Returns the receiver whose unbound type parameters take the type arguments inferred from a call's arguments
/** The type arguments that \a receiver binds are kept: only an argument that is a type parameter left unbound takes
    the inferred one (G2<X, int> with A inferred as float is G2<float, int>); nullptr if there is no inference or an
    unbound argument is not a bare type parameter (G<list<X>>), whose inference from the method's class is not the
    type parameter's
*/
static const QoreTypeInfo* qore_merge_inferred_class_receiver(const QoreTypeInfo* receiver,
        const QoreTypeInfo* inferred) {
    const QoreParameterizedClassTypeInfo* rpti = QoreTypeInfo::getParameterizedClassType(receiver);
    const QoreParameterizedClassTypeInfo* ipti = QoreTypeInfo::getParameterizedClassType(inferred);
    if (!rpti || !ipti || !qore_class_private::sameDeclaration(rpti->getBaseClass(), ipti->getBaseClass())
            || rpti->getArgCount() != ipti->getArgCount()) {
        return nullptr;
    }
    type_vec_t args;
    args.reserve(rpti->getArgCount());
    for (size_t i = 0, e = rpti->getArgCount(); i < e; ++i) {
        const QoreTypeInfo* arg = rpti->getTypeArgs()[i];
        if (qore_type_contains_type_parameter(arg)) {
            if (!qore_get_type_parameter_type_info(arg)) {
                return nullptr;
            }
            arg = ipti->getTypeArgs()[i];
        }
        args.push_back(arg);
    }
    return qore_get_parameterized_class_type(rpti->getBaseClass(), args, rpti->isOrNothing());
}

void CodeEvaluationHelper::markTypeUnsafe() {
    if (!(generic_frame & GF_TYPE_UNSAFE)) {
        generic_frame |= GF_TYPE_UNSAFE;
        qore_type_unsafe_frame_add(1);
    }
}

QORE_INTERN_ALWAYS_INLINE void CodeEvaluationHelper::setObjectReceiverTypeInfo(const QoreObject* self) {
    // as qore_get_object_receiver_type_info()
    if (const QoreTypeInfo* ti = self->getInstantiatedTypeInfo()) {
        receiver_type_info = ti;
        // a parameterized receiver (Box<Foo>): the call substitutes its type arguments, which it reads through the
        // derived type (issue #6419)
        if (QoreParameterizedClassTypeInfo::isUnsafeReceiver(ti)) {
            markTypeUnsafe();
        }
    } else {
        receiver_type_info = self->getClass()->getTypeInfo();
    }
}

int CodeEvaluationHelper::substituteCallerReceiverTypeParams(const QoreFunction* func) {
    assert(receiver_type_info);
    // the type's cached flags decide it after its first test, in one test: a receiver that can contain a type
    // parameter, or a parameterized receiver whose type arguments name user declarations; a plain class receiver,
    // the type of the object's class, which the object keeps, is neither (issue #6419)
    signed char flags = receiver_type_info->getContainsTypeParameterCache();
    if (flags) {
        // the call substitutes the type arguments of a parameterized receiver (Box<Foo>), which it reads through the
        // derived type (issue #6419); a value not known yet is tested here too
        if (QoreParameterizedClassTypeInfo::isUnsafeReceiver(receiver_type_info)) {
            markTypeUnsafe();
        }
        if (!(flags & QoreTypeInfo::QTI_CTP_UNSAFE_RECEIVER && !(flags & 1))
                && qore_type_contains_type_parameter(receiver_type_info)) {
            receiver_type_info = qore_substitute_type_params_if_needed(receiver_type_info);
            // code that runs without an instantiation of its type parameters (a static method of G<T> called as
            // G::m(), whose code calls id(v)) binds those of the method's class to the types of the arguments, as
            // G::id(v) made there does (qore#6186)
            if (qore_type_contains_type_parameter(receiver_type_info)) {
                if (const QoreTypeInfo* inferred = qore_merge_inferred_class_receiver(receiver_type_info,
                        func->runtimeInferClassReceiverTypeInfo(getArgs(), xsink, receiver_type_info))) {
                    receiver_type_info = inferred;
                } else if (*xsink) {
                    return -1;
                }
            }
            // the substituted receiver (Box<T> with T as Foo)
            if (QoreParameterizedClassTypeInfo::isUnsafeReceiver(receiver_type_info)) {
                markTypeUnsafe();
            }
        }
    }
    return 0;
}

QORE_INTERN_ALWAYS_INLINE const QoreCallerCode* CodeEvaluationHelper::getCallerCode() {
    if (call_flags & QCEF_WRITTEN_CALL) {
        caller_code.setWritten();
    }
    return &caller_code;
}

template <bool LexicalInvocation, bool NAMED>
QORE_INTERN_ALWAYS_INLINE void CodeEvaluationHelper::initImplTd(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, bool is_copy, const qore_class_private* cctx,
        QoreObject* self, QoreProgram* pgm_ctx, LexicalSemanticPolicy invocation_policy, ThreadData* td) {
    // Invocation changes the thread's execution state. Detached RuntimeConfig snapshots are for inspection;
    // every internal call entry must use the thread config so native APIs and the call observe the same state.
    assert(&rc == &rc_get_tls_ref());
    // the thread's data, for the thread-local state that the call reads and writes: one lookup at most (qore#5725);
    // only the thread's data is kept, which is the same for the whole call, never the Program, which set() changes
    if (!td) {
        td = qore_get_thread_data();
    }
    assert(td == qore_get_thread_data());
#ifdef DEBUG
    dbg_runtime_chosen_variant = qore_dbg_runtime_chosen_variant;
    qore_dbg_runtime_chosen_variant = false;
#endif
    QoreSandboxProvenanceHelper::set(self);
    // only for a receiver with provenance, which the call applied as a frame: no other work on the common path
    if (getContext()) [[unlikely]] {
        // the receiver's provenance does not count for a builtin method that serializes it (qore#7146)
        qore_mark_serializing_receiver_call(static_cast<const QoreSandboxProvenanceHelper&>(*this), func);
        // the receiver frame of a builtin method's call: a method of a builtin class (qore#7039)
        const QoreClass* method_class = func ? func->getClass() : nullptr;
        if (method_class && method_class->isSystem()) {
            qore_mark_builtin_receiver_frame(static_cast<const QoreSandboxProvenanceHelper&>(*this),
                static_cast<const QoreStackLocation*>(this));
        }
        // the receiver's code is of another tenant than the trusted build that a tenant called (qore#6536)
        if (qore_sandbox_check_isolation(xsink, "calling a method")) {
            return;
        }
    }
    // the restrictions that an object of a class that inherits a builtin class records for the builtin methods that it
    // inherits (qore#7039)
    if (self && qore_object_private::get(*self)->builtin_origin) [[unlikely]] {
        const QoreClass* method_class = func ? func->getClass() : nullptr;
        if (method_class && method_class->isSystem()
                && builtin_origin_frame.push(self, static_cast<const QoreStackLocation*>(this), xsink)) {
            return;
        }
    }
    //printd(5, "CodeEvaluationHelper::init() this: %p '%s()' file: %s line: %d variant: %p cctx: %p (%s)\n", this,
    //    func->getName(), loc->getFile(), loc->start_line, variant, cctx, cctx ? cctx->name.c_str() : "n/a");

    // the callee's receiver is made current after the variant search below (qore#5892)
    if (receiver_type_info) {
        // out of line, so that the calls without a receiver keep their code (qore#6308)
        if (substituteCallerReceiverTypeParams(func)) {
            return;
        }
    } else if (self) {
        setObjectReceiverTypeInfo(self);
    }

#ifdef QORE_MANAGE_STACK
    if (!(call_flags & QCEF_BUILTIN_DESTRUCTOR) && check_stack(td, xsink)) {
        return;
    }
#endif

    // the code making the call runs in the current Program, which the call has not changed yet
    caller_runtime_po = runtime_take_call_caller_parse_options(td, caller_code);

    // set the program context if necessary
    QoreProgram* old_pgm = pgm_ctx ? qore_get_call_program_context(td) : nullptr;
    if (pgm_ctx) {
        if (old_pgm) {
            old_call_program_context = get_set_program_call_context(td, old_pgm);
            restore_call_program_context = true;
        }
        // code entered in a module's Program from another Program (a function or a method of the module, a call
        // reference to a method of an object that module code created, or a closure created in module code) runs in
        // the module's Program, and so resolves names in it; its runtime parse options are set at this boundary
        // (qore_get_module_call_runtime_po_override()), once for the crossing (see hasModuleCallOverride()): its
        // own, and for a sandboxed caller the caller's restrictions as well, which both the functional-domain check
        // of the call and its body see.  The caller is the call's Program context, unless that names the module's
        // Program already, otherwise the Program running on the thread
        QoreProgram* caller_pgm = (old_pgm && old_pgm != pgm_ctx) ? old_pgm : runtime_get_program(td);
        if (caller_pgm && caller_pgm != pgm_ctx) {
            if (qore_program_is_module_inline(pgm_ctx)) {
                module_po_override.set(qore_get_module_call_runtime_po_override(pgm_ctx, caller_runtime_po,
                    caller_pgm));
            } else {
                // a Program that is not a module's keeps its own restrictions of the options that module code takes
                // from its own Program when module code calls into it: a method of a class that it owns, called
                // directly or through a call reference, is decided against its options as for any other caller
                // (qore#8053)
                resume_module_own_access = runtime_suspend_module_own_access_override();
            }
        }
        set(xsink, pgm_ctx, true, self);
        if (*xsink) {
            return;
        }
        exec_pgm = pgm_ctx;
        // Unless this is a deliberate cross-Program QoreProgram::callFunction() (call_flags),
        // switch the runtime parse options to the called Program's now -- before the functional-domain
        // check below -- so that method calls, call references, and closures evaluate the dom=... check
        // against the Program where they run (their target/creation context).  For a cross-Program
        // callFunction() the switch is deferred (see below) so the dom check is evaluated against the
        // CALLER's options (the cross-Program privilege model).
        if (!(call_flags & QCEF_DEFER_DOMAIN_PO)) {
            QoreParseOptions pgm_po = qore_program_private::getParseOptions(*pgm_ctx);
            if (pgm_ctx != old_pgm || runtime_get_parse_options(td) != pgm_po) {
                old_rc_po = rc.getParseOptions();
                rc.setParseOptions(pgm_po);
                // only the parse options change: the thread's current statement and location are kept; the
                // RuntimeConfig has them only for the AST interpreter, which keeps both current, while the IR
                // interpreter and native code update only the thread's
                // (the stack was checked above)
                swap_runtime_parse_options(td, pgm_po, old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
                restore_runtime_ctx = true;
            }
        }
    }
    // Release any pending lookup Program entry that this call did not adopt (for example, if
    // qore_get_method_pgm_context() returned nullptr or a different Program than lookup entered, or if set()
    // skipped thread-count entry) so called code never runs while holding a stale pending entry or thread count
    // on the target Program (qore#8207).
    if (qore_has_pending_program_entry()) [[unlikely]] {
        qore_release_pending_program_entry();
    }
    if (*xsink) {
        return;
    }

    // the variant is searched for in the caller's context: an explicit type argument of the call can be a type
    // parameter of the caller's class (u.m<T>() in a method of a generic class C<T>), which is resolved with the
    // receiver that is current; the parameter types of the candidates are substituted with the callee's receiver,
    // which the search takes as an argument (qore#5892)
    bool runtime_resolved = !variant;
    if constexpr (LexicalInvocation) {
        // the variant was selected when the arguments were converted; converted values can match another variant
        // better (qore#9731)
        if (invocation_policy.callsConverted()) [[unlikely]] {
            if (takeConvertedArguments(func, variant, self, runtime_resolved)) {
                return;
            }
            assert(variant);
        }
    }
    if (runtime_resolved && (!LexicalInvocation || !invocation_policy.callsConverted())
            && findVariantImpl<LexicalInvocation, NAMED>(func, variant, cctx, invocation_policy, self)) {
        return;
    }
    if (receiver_type_info) {
        if (QoreTypeInfo::isBeyondLimit(receiver_type_info)) [[unlikely]] {
            qore_raise_type_limit_error(xsink, "call", getCallName().c_str(), receiver_type_info);
            return;
        }
        old_receiver_type_info = runtime_set_receiver_type_info(td, receiver_type_info);
        restore_receiver_type_info = true;
    }
    PreparedCall prepared;
    if constexpr (LexicalInvocation) {
        prepared = variant->prepareLexicalInvocationArguments(*this, func, variant, is_copy, cctx, self,
            runtime_resolved, invocation_policy);
    } else {
        prepared = variant->prepareCallArguments(*this, func, variant, is_copy, cctx, self, runtime_resolved);
    }
    if (!prepared.ok) {
        return;
    }

    // For a deliberate cross-Program callFunction() (call_flags), the parse-options switch was
    // deferred to here (default values, which are code of the callee, were evaluated with the called
    // Program's options: see prepareDefaultArgsImpl()): call arguments were evaluated (in the
    // constructor, in the CALLING context) and the variant + functional-domain (dom=...) check were
    // resolved against the CALLING Program's parse options.  Now switch to the called Program's options
    // for body execution.  This implements the cross-Program privilege model: a trusted caller (e.g. a
    // host API method with privileged options) can invoke a privileged builtin (e.g.
    // set_save_object_callback(), dom=PROCESS) on a sandboxed target Program, while the body itself still
    // runs under the called Program's options (so e.g. load_module() registers into the target with the
    // target's options).
    if (pgm_ctx && (call_flags & QCEF_DEFER_DOMAIN_PO)) {
        QoreParseOptions pgm_po = qore_program_private::getParseOptions(*pgm_ctx);
        if (pgm_ctx != old_pgm || runtime_get_parse_options(td) != pgm_po) {
            old_rc_po = rc.getParseOptions();
            rc.setParseOptions(pgm_po);
            // only the parse options change: the thread's current statement and location are kept (see above)
            swap_runtime_parse_options(td, pgm_po, old_runtime_stmt, old_runtime_ctx_loc, old_runtime_po);
            restore_runtime_ctx = true;
        }
    }

#ifdef DEBUG
    // reaching this point means init() has committed to running the call: argument processing, the
    // functional-domain check, the stack check, and variant resolution have all succeeded.  Record
    // what was resolved so the destructor can verify a QCF_NO_DOMAIN_THROW claim against what the
    // call actually did.
    dbg_variant = variant;
    dbg_no_exception_on_entry = !*xsink;
#endif

    setCallType(variant->getCallType());
    setReturnTypeInfo(td, variant_needs_type_param_substitution
        ? qore_substitute_type_params_if_needed(prepared.return_type, receiver_type_info, &type_param_instantiation)
        : prepared.return_type);
    old_rtflags = QoreRuntimeFlags::get(rc);
    if constexpr (LexicalInvocation) {
        QoreRuntimeFlags::set(rc, static_cast<q_rt_flags_t>(variant->getFlags())
            | (variant->isUser() ? 0 : invocation_policy.nativeFlags()));
    } else {
        QoreRuntimeFlags::set(rc, static_cast<q_rt_flags_t>(variant->getFlags()));
    }
    restore_rtflags = true;

    // Cross-program calls execute with the target/source Program's TLPD, but caller-sensitive APIs walk stack
    // frame Programs, so the frame shows the caller's Program.  It is recorded as the location is pushed, not
    // assigned afterwards: other threads can read the location from then on.
    QoreProgram* frame_pgm = pgm_ctx ? old_pgm : nullptr;

    // add call to call stack; push builtin location on the stack if executing builtin c++ code
    if (ct == CT_BUILTIN) {
        // a builtin variant that a method of a user class inherits, for a receiver with provenance (qore#9565)
        if (getContext()) [[unlikely]] {
            qore_mark_builtin_variant_receiver_frame(static_cast<const QoreSandboxProvenanceHelper&>(*this),
                static_cast<const QoreStackLocation*>(this));
        }
        // the creator of the call reference that the call is made through (qore#9565): call_ref_po is read before its
        // storage is taken for the frame of a foreign call reference call below, and the names of the arguments, whose
        // storage the creator takes, are not read any more
        if (call_ref_po && call_ref_po->creator_pgm) [[unlikely]] {
            assert(!(call_flags & QCEF_REFERENCE_CREATOR));
            reference_creator = call_ref_po;
            call_flags |= QCEF_REFERENCE_CREATOR;
        }
        stack_loc = update_get_runtime_stack_builtin_location(td, this, stmt, pgm, old_runtime_loc, frame_pgm);
    } else {
        stack_loc = update_get_runtime_stack_location(td, this, stmt, pgm, frame_pgm);
    }
    restore_stack = true;
    // the frame of a call that library code made for a call reference that other code created (qore#9172), of Qore
    // code or of a builtin function or method: the frame of a builtin that the reference names (a reference to
    // Datasource::exec()) records the Program of the library code that runs the reference, which did not make the
    // call (qore#9135); the destructor restores the previous frame when call_ref_foreign and restore_stack are set.
    // call_ref_po, which shares its storage, is read only by the variant search and for the reference's creator above,
    // both done by now
    if (call_ref_foreign) [[unlikely]] {
        old_foreign_call_ref_frame = qore_enter_foreign_call_reference_frame(this);
    }
}

// the thread's data is looked up in initImplTd(): see the declaration
template <bool LexicalInvocation, bool NAMED>
QORE_INTERN_ALWAYS_INLINE void CodeEvaluationHelper::initImpl(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, bool is_copy, const qore_class_private* cctx,
        QoreObject* self, QoreProgram* pgm_ctx, LexicalSemanticPolicy invocation_policy) {
    initImplTd<LexicalInvocation, NAMED>(func, variant, is_copy, cctx, self, pgm_ctx, invocation_policy, nullptr);
}

void CodeEvaluationHelper::init(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant, bool is_copy,
        const qore_class_private* cctx, QoreObject* self, QoreProgram* pgm_ctx, ThreadData* td) {
    initImplTd<false>(func, variant, is_copy, cctx, self, pgm_ctx, {}, td);
}

namespace {
struct DefaultArgumentFilter {
    void input(const QoreTypeInfo* ti, unsigned index, const char* name, QoreValue& value,
            ExceptionSink* xsink) const {
        QoreTypeInfo::acceptInputParam(ti, index, name, value, xsink);
    }
};

struct LexicalNativeArgumentFilter {
    LexicalSemanticPolicy policy;

    void input(const QoreTypeInfo* ti, unsigned index, const char* name, QoreValue& value,
            ExceptionSink* xsink) const {
        QoreTypeInfo::acceptInputParam(ti, index, name, value, xsink, policy);
    }
};

struct LexicalUserArgumentFilter {
    const UserSignature* signature;

    void input(const QoreTypeInfo* ti, unsigned index, const char* name, QoreValue& value,
            ExceptionSink* xsink) const {
        QoreTypeInfo::acceptInputParam(ti, index, name, value, xsink, signature->getParameterPolicy(index));
    }
};
}

namespace {
//! makes the caller's receiver current for its scope and restores the callee's on every exit, also when an exception
//! (std::bad_alloc) leaves it
/** an explicit type argument of a call can be a type parameter of the CALLER's class (g.m<A>() in a method of a generic
    class H<A>), which is resolved with the receiver that is current when it is substituted, but init() has made the
    receiver of the callee current already (qore#5892)
*/
struct CallerReceiverScope {
    const QoreTypeInfo* callee_receiver_type_info = nullptr;
    bool active = false;

    CallerReceiverScope(bool n_active, const QoreTypeInfo* caller_receiver_type_info) : active(n_active) {
        if (active) {
            callee_receiver_type_info = runtime_set_receiver_type_info(caller_receiver_type_info);
        }
    }

    ~CallerReceiverScope() {
        if (active) {
            runtime_set_receiver_type_info(callee_receiver_type_info);
        }
    }
};
}

// a call whose variant committed at parse time rejected its arguments searches for another one after init() has made
// the callee's receiver current: explicit type arguments, which can name type parameters of the caller's class, are
// resolved with the caller's receiver, as in the search that init() makes before (qore#5892)
template <bool LexicalInvocation>
__attribute__((noinline, cold)) int CodeEvaluationHelper::findVariantRetry(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const qore_class_private* cctx,
        LexicalSemanticPolicy invocation_policy, bool explicit_type_args, const QoreObject* self) {
    CallerReceiverScope caller_receiver(explicit_type_args && restore_receiver_type_info, old_receiver_type_info);
    return findVariantImpl<LexicalInvocation>(func, variant, cctx, invocation_policy, self);
}

CodeEvaluationHelper::PreparedCall CodeEvaluationHelper::prepareCallArguments(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, AbstractFunctionSignature* sig, bool is_copy,
        const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) {
    return prepareCallArgumentsImpl(func, variant, sig, is_copy, cctx, self, runtime_resolved,
        DefaultArgumentFilter{});
}

CodeEvaluationHelper::PreparedCall CodeEvaluationHelper::prepareLexicalCallArguments(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, UserSignature* sig, bool is_copy,
        const qore_class_private* cctx, QoreObject* self, bool runtime_resolved) {
    return prepareCallArgumentsImpl(func, variant, sig, is_copy, cctx, self, runtime_resolved,
        LexicalUserArgumentFilter{sig});
}

CodeEvaluationHelper::PreparedCall AbstractQoreFunctionVariant::prepareLexicalInvocationArguments(
        CodeEvaluationHelper& ceh, const QoreFunction* func, const AbstractQoreFunctionVariant*& variant,
        bool is_copy, const qore_class_private* cctx, QoreObject* self, bool runtime_resolved,
        LexicalSemanticPolicy invocation_policy) const {
    AbstractFunctionSignature* sig = getSignature();
    if (isUser()) {
        return ceh.prepareCallArgumentsImpl<true>(func, variant, sig, is_copy, cctx, self, runtime_resolved,
            LexicalUserArgumentFilter{static_cast<UserSignature*>(sig)}, invocation_policy);
    }
    return ceh.prepareCallArgumentsImpl<true>(func, variant, sig, is_copy, cctx, self, runtime_resolved,
        LexicalNativeArgumentFilter{invocation_policy.withCallStep(LexicalSemanticPolicy::CS_NONE)},
        invocation_policy);
}

QORE_INTERN_ALWAYS_INLINE void CodeEvaluationHelper::setBuiltinNoArgs(const AbstractFunctionSignature* sig) {
    if (sig->needsBuiltinArgList() && !tmp) {
        tmp.assign(false, emptyList);
    }
}

template <bool LexicalInvocation, typename FilterPolicy>
CodeEvaluationHelper::PreparedCall CodeEvaluationHelper::prepareCallArgumentsImpl(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, AbstractFunctionSignature* sig, bool is_copy,
        const qore_class_private* cctx, QoreObject* self, bool runtime_resolved, FilterPolicy policy,
        LexicalSemanticPolicy invocation_policy) {
    if constexpr (LexicalInvocation) {
        if (invocation_policy.callsConverted()) [[unlikely]] {
            return prepareConvertedCall(func, variant, sig, is_copy, self, runtime_resolved, policy);
        }
    }
    variant_needs_type_param_substitution = sig && sig->needsTypeParameterSubstitution();
    if ((variant_needs_type_param_substitution || sig->declaresTypeParameters() || explicit_type_param_instantiation)
            && setTypeParamInstantiation(variant, sig)) {
        return {};
    }

    if (!runtime_resolved) {
        const AbstractQoreFunctionVariant* v = variant;
        ExceptionSink xsink2;
        CodeEvaluationArgRestoreHelper saved(xsink);
        // A parse-time commitment may fail because a value is NOTHING, or is no value for a type (a deleted object,
        // or a list or hash freed under a weak reference: qore#7760, qore#7779).
        // Retry with the caller's original arguments; the newly selected variant supplies its own argument-binding
        // entry.
        if (prepareDefaultArgsImpl<ARG_OTHER>(&xsink2, sig, variant, is_copy, self, &saved.args, policy)) {
            saved.restore(tmp);
            // A closure keeps the generic bindings of the code that created it when an argument is rejected.
            bool closure_type_args = variant_needs_type_param_substitution && variant->isUser()
                && variant->getUserVariantBase()->getUserSignature()->closure;
            const QoreTypeParamInstantiation* old_explicit_inst = explicit_type_param_instantiation;
            if (closure_type_args) {
                explicit_type_param_instantiation = runtime_get_type_param_instantiation();
            }
            int find_rc = findVariantRetry<LexicalInvocation>(func, variant, cctx, invocation_policy,
                old_explicit_inst, self);
            if (closure_type_args) {
                explicit_type_param_instantiation = old_explicit_inst;
            }
            if (find_rc) {
                xsink2.clear();
                return {};
            }
            if (v == variant) {
                xsink->assimilate(xsink2);
                return {};
            }
            xsink2.clear();
            // A rejected generic variant may have installed its own instantiation. Restore the caller
            // before the replacement entry, which can be nongeneric and need no instantiation at all.
            if (generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION) {
                runtime_set_type_param_instantiation(old_type_param_instantiation);
                generic_frame &= ~GF_RESTORE_TYPE_PARAM_INSTANTIATION;
                old_type_param_instantiation = nullptr;
            }
#ifdef DEBUG
            // the invariant of the parse-time variant commitment (see QoreFunction::parseFindVariant())
            {
                // a type that depends on a narrowed type is no fact about the argument either
                bool runtime_state = dbg_runtime_chosen_variant || func->dbg_variant_may_change;
                for (size_t i = 0, e = tmp.size(); i < e && !runtime_state; ++i) {
                    QoreValue a = tmp->retrieveEntry(i);
                    // a deleted object, or a list or hash freed under a weak reference, is no value for a type
                    // (qore#7760)
                    runtime_state = a.isNothing()
                        || (QoreTypeInfo::mayBeDeadType(a.getType()) && QoreTypeInfo::isDeadValue(a));
                }
                if (!runtime_state) {
                    printd(0, "CodeEvaluationHelper::init() %s(): the variant committed at parse time %s(%s) does "
                        "not accept arguments whose types it was committed for; another variant %s(%s) was "
                        "resolved\n", func->getName(), func->getName(), v->getSignature()->getSignatureText(),
                        func->getName(), variant->getSignature()->getSignatureText());
                    assert(false);
                }
            }
#endif
            // the variant resolved again is checked by the call for it below, as one resolved at run time
            if constexpr (LexicalInvocation) {
                return variant->prepareLexicalInvocationArguments(*this, func, variant, is_copy, cctx, self, true,
                    invocation_policy);
            } else {
                return variant->prepareCallArguments(*this, func, variant, is_copy, cctx, self, true);
            }
        }
        if constexpr (LexicalInvocation) {
            if (invocation_policy.convertsArgsOnly()) [[unlikely]] {
                recordConvertedArguments(func, variant, self, false);
                return {};
            }
        }
        // the variant is fixed: a sandbox that governs the call refuses an uncontrolled API before any default
        // argument is evaluated (qore#5741), and the restrictions of the code making the call are checked as for a
        // variant found at run time
        auto fixed = [this] () -> QoreFixedCallCaller {
            return {&caller_runtime_po, call_ref_po, getCallerCode(), getCallerCode()};
        };
        if (check_sandbox_uncontrolled_api(func, variant, fixed, xsink)) {
            return {};
        }
        if (prepareDefaultArgsImpl<ARG_DEF>(xsink, sig, variant, is_copy, self, nullptr, policy)) {
            return {};
        }
        if (processDefaultArgs(xsink, func, variant, sig, is_copy, self)) {
            return {};
        }
        setBuiltinNoArgs(sig);
        return {sig->getReturnTypeInfo(), true};
    }
    if constexpr (LexicalInvocation) {
        // the domains of the variant and the default values belong to the call that runs it (qore#9731)
        if (invocation_policy.convertsArgsOnly()) [[unlikely]] {
            if (!prepareDefaultArgsImpl<ARG_OTHER>(xsink, sig, variant, is_copy, self, nullptr, policy)) {
                recordConvertedArguments(func, variant, self, true);
            }
            return {};
        }
    }
    // the variant was found at run time, which checked its domains: a sandbox that governs the call refuses an
    // uncontrolled API before any default argument is evaluated (qore#5741)
    if (check_sandbox_uncontrolled_api(func, variant, nullptr, xsink)) {
        return {};
    }
    if (prepareDefaultArgsImpl<ARG_DEF | ARG_OTHER>(xsink, sig, variant, is_copy, self, nullptr, policy)) {
        return {};
    }
    if (processDefaultArgs(xsink, func, variant, sig, is_copy, self)) {
        return {};
    }
    setBuiltinNoArgs(sig);
    // Reuse this signature instead of a second virtual getSignature() dispatch at the end of init().
    return {sig->getReturnTypeInfo(), true};
}

//! the innermost record of a sandbox capability called on this thread (qore#9731)
static thread_local constinit QoreCallArgumentRecord* qore_pending_argument_record = nullptr;

QoreCallArgumentRecord::QoreCallArgumentRecord(ExceptionSink* xsink)
        : xsink(xsink), previous(qore_pending_argument_record) {
    qore_pending_argument_record = this;
}

QoreCallArgumentRecord::~QoreCallArgumentRecord() {
    assert(qore_pending_argument_record == this);
    // no longer pending while the values are released, which can run destructors
    qore_pending_argument_record = previous;
    clear();
}

void QoreCallArgumentRecord::clear() {
    if (args) {
        QoreListNode* l = args;
        args = nullptr;
        l->deref(xsink);
    }
    if (variant) {
        const_cast<AbstractQoreFunctionVariant*>(variant)->deref();
        variant = nullptr;
    }
}

int QoreCallArgumentRecord::getCallPolicy(LexicalSemanticPolicy& policy, ExceptionSink* xsink) const {
    assert(!*xsink);
    // code that takes its arguments as they are is called with the step too: if another thread has put code with typed
    // parameters in its place, that code finds no arguments here (see takeConvertedArguments())
    if (state == State::Converted || state == State::Untyped) {
        policy = policy.withCallStep(LexicalSemanticPolicy::CS_CALL_CONVERTED);
        return 0;
    }
    // every kind of call reference converts its arguments or says that it takes them as they are; the code is not
    // called otherwise (an object that another thread deletes meanwhile can end the call without an exception), as its
    // arguments would be converted with the elevated policy
    xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the arguments of the capability could not be converted");
    return -1;
}

void QoreCallArgumentRecord::noteUntyped() {
    QoreCallArgumentRecord* record = qore_pending_argument_record;
    assert(record && record->state == State::Empty);
    if (record && record->state == State::Empty) {
        record->state = State::Untyped;
    }
}

bool QoreCallArgumentRecord::needed(const QoreListNode* args) {
    if (!args) {
        return false;
    }
    ConstListIterator i(args);
    while (i.next()) {
        QoreValue v = i.getValue();
        if (v.isEnum()) {
            return true;
        }
        // only types are listed here for which no conversion of QoreTypeSpec::acceptInputImpl() runs Qore code or reads
        // another value through the value:
        // - of the cases of the type specs, only the plain types, the soft lists and the types of no value accept such
        //   a value; the cases of classes, hashdecls, typed hashes, lists, buffers, references and enums refuse it
        //   (that of a list reads an object only)
        // - the conversion functions of the plain types (the "map" of a QoreAcceptSpec, QoreTypeInfo.h) make a value of
        //   one of these types or a character from it: the conversions between numbers, strings and dates, the decoding
        //   of a binary value from a string, and the check of a date for being absolute or relative
        // - a soft list makes a list of the value, converted to the element type by the same rules, or an empty list of
        //   no value (qore_list_private::newComplexListFromValue())
        // a new type of value, or one that gets such a conversion, therefore takes the conversion step
        switch (v.getType()) {
            case NT_NOTHING:
            case NT_BOOLEAN:
            case NT_INT:
            case NT_FLOAT:
            case NT_NUMBER:
            case NT_STRING:
            case NT_DATE:
            case NT_BINARY:
                break;
            default:
                return true;
        }
    }
    return false;
}

__attribute__((noinline, cold)) void CodeEvaluationHelper::recordConvertedArguments(const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, const QoreObject* self, bool runtime_resolved) {
    assert(!*xsink);
    // a capability that the conversion called has removed its own record
    QoreCallArgumentRecord* record = qore_pending_argument_record;
    if (!record || record->state != QoreCallArgumentRecord::State::Empty) {
        assert(false);
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the converted arguments of the capability could not be "
            "recorded");
        return;
    }
    // what can fail (std::bad_alloc) comes first: the record holds nothing then
    if (!type_param_instantiation.type_args.empty()) {
        record->type_args = type_param_instantiation;
        record->type_arg_decls.add(type_param_instantiation.type_args);
    }
    record->type_args_current = generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION;
    record->runtime_resolved = runtime_resolved;
    record->func = func;
    record->self = self;
    record->closure = closure;
    const_cast<AbstractQoreFunctionVariant*>(variant)->ref();
    record->variant = variant;
    record->args = tmp.getReferencedValue();
    record->state = QoreCallArgumentRecord::State::Converted;
}

__attribute__((noinline, cold)) int CodeEvaluationHelper::takeConvertedArguments(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const QoreObject* self, bool& runtime_resolved) {
    QoreCallArgumentRecord* record = qore_pending_argument_record;
    // the code that is called can depend on the object or hash of the call reference, which another thread can change
    // between the two calls
    if (!record || record->state != QoreCallArgumentRecord::State::Converted || record->func != func
            || record->self != self || record->closure != closure) {
        xsink->raiseException("SANDBOX-CAPABILITY-ERROR", "the code of the capability was replaced while the "
            "arguments of the call were converted");
        return -1;
    }
    record->state = QoreCallArgumentRecord::State::Taken;
    // the record keeps the variant for the whole call
    variant = record->variant;
    runtime_resolved = record->runtime_resolved;
    // the call has the record's reference from here on; the list is still shared with the caller, whose list it is, if
    // no argument had to be converted: the call then copies the list to edit it, and references its values instead of
    // taking them (QoreListNodeEvalOptionalRefHolder::canEdit(), qore#10376)
    tmp.assign(true, record->args);
    record->args = nullptr;

    type_param_instantiation = record->type_args;
    if (record->type_args_current) {
        // as setTypeParamInstantiation() makes the inferred type arguments current
        for (const QoreTypeInfo* arg : type_param_instantiation.type_args) {
            if (qore_type_needs_decl_pin(arg)) {
                markTypeUnsafe();
                break;
            }
        }
        assert(!(generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION));
        old_type_param_instantiation = runtime_set_type_param_instantiation(&type_param_instantiation);
        generic_frame |= GF_RESTORE_TYPE_PARAM_INSTANTIATION;
    }

    // the functional domains of a variant found when the call is made are checked as the search checks them, with the
    // policy that the code runs with
    QoreProgram* current_pgm = ::getProgram();
    if (runtime_resolved && current_pgm && qore_check_found_variant_domains(func, variant, 0,
            runtime_get_parse_options(), &caller_runtime_po, getCallerCode(), getCallerCode(), call_ref_po,
            current_pgm, xsink)) {
        assert(*xsink);
        return -1;
    }
    return 0;
}

template <typename FilterPolicy>
__attribute__((noinline, cold)) CodeEvaluationHelper::PreparedCall CodeEvaluationHelper::prepareConvertedCall(
        const QoreFunction* func, const AbstractQoreFunctionVariant* variant, AbstractFunctionSignature* sig,
        bool is_copy, QoreObject* self, bool runtime_resolved, FilterPolicy policy) {
    variant_needs_type_param_substitution = sig && sig->needsTypeParameterSubstitution();
    // the checks of prepareCallArgumentsImpl() for the variant
    if (runtime_resolved) {
        if (check_sandbox_uncontrolled_api(func, variant, nullptr, xsink)) {
            return {};
        }
    } else {
        auto fixed = [this] () -> QoreFixedCallCaller {
            return {&caller_runtime_po, call_ref_po, getCallerCode(), getCallerCode()};
        };
        if (check_sandbox_uncontrolled_api(func, variant, fixed, xsink)) {
            return {};
        }
    }
    // the default values are evaluated here; the values supplied are converted already
    if (prepareDefaultArgsImpl<ARG_DEF | ARG_OTHER | ARG_CONVERTED>(xsink, sig, variant, is_copy, self, nullptr,
            policy)) {
        return {};
    }
    if (processDefaultArgs(xsink, func, variant, sig, is_copy, self)) {
        return {};
    }
    setBuiltinNoArgs(sig);
    return {sig->getReturnTypeInfo(), true};
}

//! the class context that a call selects the variants of a method of \a qc with, or nullptr for none
/** @param qc the class of the method, or nullptr for a function
    @param cctx the class context given for the call: qore_no_class_ctx() for none (a call reference created with no
    class context), or nullptr for the class context of the code that makes the call
*/
static QORE_INTERN_ALWAYS_INLINE const qore_class_private* qore_call_variant_class_ctx(const qore_class_private* qc,
        const qore_class_private* cctx) {
    const qore_class_private* class_ctx = qc ? (cctx ? qore_given_class_ctx(cctx) : runtime_get_class()) : nullptr;
    if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*qc->cls, class_ctx)) {
        class_ctx = nullptr;
    }
    return class_ctx;
}

// a named call resolved by parameter name: the call is made with the arguments bound to the parameters of the
// selected variant; outside of findVariantImpl(), whose calls with positional arguments are hot
__attribute__((noinline, cold)) int CodeEvaluationHelper::findVariantNamed(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const qore_class_private* class_ctx,
        LexicalSemanticPolicy invocation_policy, const QoreObject* self) {
    QoreListNode* bound_args = nullptr;
    // the variant filter and the domain check as for a call with positional arguments (see findVariantImpl())
    variant = func->runtimeFindVariantNamed(xsink, getArgs(), call_flags & QRFV_MASK, class_ctx,
        receiver_type_info, &type_param_instantiation, explicit_type_param_instantiation,
        &variant_content_dependent, invocation_policy, &caller_runtime_po, getCallerCode(), getCallerCode(),
        *arg_names, &bound_args, call_ref_po, self);
    if (!variant) {
        assert(*xsink);
        assert(!bound_args);
        return -1;
    }
    assert(bound_args);
    // the temporary argument list of the call, whose values compiled code evaluated, gives its references to the
    // list of the bound arguments, whose values the parameters then take over, as they take over the arguments of a
    // call with positional arguments: a temporary argument is released when the callee writes its parameter
    // (issues #5958, #6486)
    tmp.releaseTmpSourceValues(bound_args);
    tmp.assign(true, bound_args);
    return 0;
}

template <bool LexicalInvocation, bool NAMED>
QORE_INTERN_ALWAYS_INLINE int CodeEvaluationHelper::findVariantImpl(const QoreFunction* func,
        const AbstractQoreFunctionVariant*& variant, const qore_class_private* cctx,
        LexicalSemanticPolicy invocation_policy, const QoreObject* self) {
    // the class context given for the call, which is none for qore_no_class_ctx() (a call reference created with no
    // class context), otherwise the class context of the code that makes the call
    const qore_class_private* class_ctx = qore_call_variant_class_ctx(qc, cctx);

    if constexpr (NAMED) {
        // a named call resolved by parameter name; out of line, as it is not on a call's common path
        if (findVariantNamed(func, variant, class_ctx, invocation_policy, self)) {
            return -1;
        }
    } else if constexpr (LexicalInvocation) {
        variant = func->runtimeFindVariant(xsink, getArgs(), call_flags & QRFV_MASK, class_ctx, receiver_type_info,
            &type_param_instantiation, explicit_type_param_instantiation, &variant_content_dependent,
            invocation_policy, &caller_runtime_po, getCallerCode(), getCallerCode(), call_ref_po, self);
    } else {
        // Keep the ordinary unfiltered search separate from the cold filtered search; the search without named
        // arguments is called directly so that the compiler can specialize it for this hot call
        variant = (call_flags & QRFV_MASK)
            ? findFilteredVariant(func, class_ctx, self)
            : func->runtimeFindVariantImpl<false, false>(xsink, getArgs(), 0, class_ctx, receiver_type_info,
                &type_param_instantiation, explicit_type_param_instantiation, &variant_content_dependent, {},
                &caller_runtime_po, getCallerCode(), getCallerCode(), nullptr, nullptr, call_ref_po, self);
    }
    if (!variant) {
        assert(*xsink);
        return -1;
    }

    // check for accessible variants: only of a method; a closure created in a class has the class (qc), but its
    // variant is not a method variant
    if (qc && func->getClass()) {
        const MethodVariant* mv = reinterpret_cast<const MethodVariant*>(variant);
        ClassAccess va = mv->getAccess();
        // the access that a variant of a parent class has in a method whose abstract variant it implements is checked
        // when the variant is selected (skip_method_variant()): the variant object is also in the parent class's
        // method, from which the selection may have taken it (qore#7277); a private variant of a class that trusted
        // code declared is private:internal for the code of a class that sandboxed code declared (qore#6843)
        if ((va > Public && !class_ctx) || (va == Internal
            && !qore_class_private::get(*mv->getClass())->sameClass(*qc))
            || (va == Private && qore_class_private::sandboxDeniesPrivateAccess(
                qore_class_private::get(*mv->getClass()), class_ctx)
                && !qore_class_private::runtimeTakeSandboxSuperCall(variant, self))) {
            xsink->raiseException("METHOD-IS-PRIVATE", "%s::%s(%s) is not accessible in this context",
                qore_class_private::get(*mv->getClass())->memberDiagnosticName(), func->getName(),
                mv->getSignature()->getSignatureText());
            return -1;
        }
    }
    return 0;
}

const AbstractQoreFunctionVariant* CodeEvaluationHelper::findFilteredVariant(const QoreFunction* func,
        const qore_class_private* class_ctx, const QoreObject* self) {
    return func->runtimeFindVariant(xsink, getArgs(), call_flags & QRFV_MASK, class_ctx, receiver_type_info,
        &type_param_instantiation, explicit_type_param_instantiation, &variant_content_dependent,
        &caller_runtime_po, getCallerCode(), getCallerCode(), nullptr, nullptr, call_ref_po, self);
}

int CodeEvaluationHelper::findVariant(const QoreFunction* func, const AbstractQoreFunctionVariant*& variant,
        const qore_class_private* cctx) {
    return findVariantImpl<false>(func, variant, cctx, {}, nullptr);
}

int CodeEvaluationHelper::setTypeParamInstantiation(const AbstractQoreFunctionVariant* variant,
        const AbstractFunctionSignature* sig) {
    variant_needs_type_param_substitution = sig && sig->needsTypeParameterSubstitution();
    if (!variant_needs_type_param_substitution && !variant->isUser()) {
        type_param_instantiation.clear();
        if (generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION) {
            runtime_set_type_param_instantiation(old_type_param_instantiation);
            generic_frame &= ~GF_RESTORE_TYPE_PARAM_INSTANTIATION;
            old_type_param_instantiation = nullptr;
        }
        return 0;
    }

    const UserSignature* generic_sig = qore_get_variant_generic_signature(variant);
    if (!generic_sig) {
        type_param_instantiation.clear();
        if (generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION) {
            runtime_set_type_param_instantiation(old_type_param_instantiation);
            generic_frame &= ~GF_RESTORE_TYPE_PARAM_INSTANTIATION;
            old_type_param_instantiation = nullptr;
        }
        return 0;
    }

    // a closure has no type parameters of its own; the type parameters that its signature names (its generic
    // signature is the code that created it) are bound by the type arguments of that code, which are current (see
    // QoreClosureTypeContextHelper; qore#5733), so the call leaves them as they are instead of inferring them from the
    // closure's arguments; only a closure whose signature names type parameters gets here
    // (sig is the variant's own signature: only a variant whose generic signature is another one can be a closure)
    if (static_cast<const AbstractFunctionSignature*>(generic_sig) != sig) {
        const UserVariantBase* uvb = variant->getUserVariantBase();
        if (uvb && uvb->getUserSignature()->closure) {
            // the parameter and return types of the closure are substituted with them
            const QoreTypeParamInstantiation* current = variant_needs_type_param_substitution
                ? runtime_get_type_param_instantiation() : nullptr;
            if (current) {
                type_param_instantiation = *current;
            } else {
                type_param_instantiation.clear();
            }
            return 0;
        }
    }

    // an explicit type argument can be a type parameter of the CALLER's class (g.m<A>() in a method of a generic class
    // H<A>), which is resolved with the receiver that is current when the arguments are inferred: init() has made the
    // receiver of the callee current already, so the caller's receiver is made current again for the inference.  Only
    // a call of a generic variant with explicit type arguments and a receiver gets here, so no other call is touched
    bool inferred;
    {
        CallerReceiverScope caller_receiver(explicit_type_param_instantiation && restore_receiver_type_info,
            old_receiver_type_info);
        inferred = qore_infer_signature_type_args_runtime(variant, getArgs(), receiver_type_info,
            &type_param_instantiation, explicit_type_param_instantiation);
    }
    if (!inferred) {
        xsink->raiseException("RUNTIME-TYPE-ERROR", "cannot infer type arguments for generic call '%s(%s)'",
            getCallName().c_str(), sig ? sig->getSignatureText() : "");
        return -1;
    }
    for (const QoreTypeInfo* arg : type_param_instantiation.type_args) {
        if (QoreTypeInfo::isBeyondLimit(arg)) [[unlikely]] {
            qore_raise_type_limit_error(xsink, "call", getCallName().c_str(), arg);
            type_param_instantiation.clear();
            return -1;
        }
    }
    // the inferred type arguments can be read through the arguments' derived types: a frame whose type arguments
    // name user declarations holds them (issue #6419)
    if (!(generic_frame & GF_TYPE_UNSAFE)) {
        for (const QoreTypeInfo* arg : type_param_instantiation.type_args) {
            if (qore_type_needs_decl_pin(arg)) {
                markTypeUnsafe();
                break;
            }
        }
    }

    if (!(generic_frame & GF_RESTORE_TYPE_PARAM_INSTANTIATION)) {
        old_type_param_instantiation = runtime_set_type_param_instantiation(&type_param_instantiation);
        generic_frame |= GF_RESTORE_TYPE_PARAM_INSTANTIATION;
    } else {
        runtime_set_type_param_instantiation(&type_param_instantiation);
    }
    return 0;
}

//! Binds the self variable of a closure for the evaluation of its default values (qore#6417, qore#5949)
/** The default values of a closure created in a method are parsed with the closure's own self variable, as its code
    is, and the closure binds it to its object when its code runs (LocalVar::instantiateSelf()), after its default
    values have been evaluated.  A read of self falls back to the current object (LocalVar::tryEval()), but an
    assignment through self and a reference to self or to a member through it need the variable, so it is bound here
    as the closure's code binds it: to a value of its own that holds the object, so that a write to self itself
    through a reference leaves the closure's object unchanged, as in the closure's code.
*/
class ClosureSelfDefaultHelper {
public:
    //! Binds the variable
    /** A valid object is referenced while the variable is bound, as the closure's code references it (its
        CodeContextHelper): the closure only holds it weakly.  A self that is a closure variable holds a reference of
        its own, which is released without an exception sink when it is unbound and so must not be the last one; a
        self that is a plain local variable holds no reference.
    */
    DLLLOCAL ClosureSelfDefaultHelper(const LocalVar* selfid, QoreObject* obj, ExceptionSink* xsink)
            : selfid(selfid), obj(obj->isValid() ? obj : nullptr), xsink(xsink) {
        // bound first, so that the reference is not taken if binding fails; MEMORY-ALLOCATION-ERROR is raised in
        // xsink then, and nothing is held (qore#8470)
        if (selfid->instantiateSelf(obj, xsink)) {
            this->selfid = nullptr;
            this->obj = nullptr;
            return;
        }
        if (this->obj) {
            this->obj->ref();
        }
    }

    //! Returns true if the variable is bound
    /** false if binding it failed: MEMORY-ALLOCATION-ERROR is in the sink then (qore#8470) */
    DLLLOCAL explicit operator bool() const {
        return selfid != nullptr;
    }

    DLLLOCAL ~ClosureSelfDefaultHelper() {
        if (selfid) {
            selfid->uninstantiateSelf();
        }
        if (obj) {
            obj->deref(xsink);
        }
    }

    //! Returns the self variable of the closure's default values, if any
    DLLLOCAL static const LocalVar* getSelfId(const QoreClosureBase& closure) {
        const QoreClosureParseNode* pn = closure.getClosureParseNode();
        if (!pn) {
            return nullptr;
        }
        const UserClosureFunction* uf = pn->getFunction();
        if (!uf || !uf->numVariants()) {
            return nullptr;
        }
        return uf->first()->getSelfId();
    }

private:
    const LocalVar* selfid;
    QoreObject* obj;
    ExceptionSink* xsink;
};

//! Evaluates a default value of a closure's parameter with the variables that the closure captured
/** In the closure's context (see qore_eval_default_arg()); the variables can be gone from the stack of the code that
    created the closure when it is called (issue #5923); the call's Program is the closure's here, whose closure
    variables they are
*/
static __attribute__((noinline)) QoreValue qore_eval_closure_default_arg(const QoreClosureBase& closure,
        QoreObject* obj, const QoreValue& exp, ExceptionSink* xsink) {
    CVecInstantiator closure_vars(closure.getCvec(), xsink);
    ThreadSafeLocalVarRuntimeEnvironmentHelper closure_env(&closure);
    // the closure's frame, as for its code: a captured variable is found in the closure's environment, not in the
    // frame of the code that calls the closure, which can hold a variable of the same name (qore#6050)
    ThreadFrameBoundaryHelper closure_frame(true);
    ClosureDefaultFrameMark closure_frame_mark;
    // the self variable of the closure, which its default values use as its code does: an assignment through it
    // (qore#5949) and a reference to it or to a member through it (qore#6417) need the variable itself, which the
    // closure's code binds only when it runs, after its default values
    std::optional<ClosureSelfDefaultHelper> closure_self_var;
    if (obj) {
        if (const LocalVar* selfid = ClosureSelfDefaultHelper::getSelfId(closure)) {
            closure_self_var.emplace(selfid, obj, xsink);
            // MEMORY-ALLOCATION-ERROR if self could not be instantiated (qore#8470)
            if (!*closure_self_var) {
                return QoreValue();
            }
        }
    }
    ++q_user_code_runs;
    QoreScopedEvalHolder dv(exp, true, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return dv.takeReferencedValue();
}

//! Evaluates a default value of a parameter in the context of the code that declared it, when the thread does not
//! have that context or the value is a closure's that needs its captured variables (qore#7066)
/** See CodeEvaluationHelper::prepareDefaultArgsImpl(), which evaluates a value inline when the thread has the
    context already

    @param td the thread's data if the context must be switched, otherwise nullptr
    @param obj the object of the context
    @param cls the class of the context
    @param closure the closure if the value is evaluated with its captured variables, otherwise nullptr
*/
static __attribute__((noinline)) QoreValue qore_eval_default_arg(void* td, QoreObject* obj,
        const qore_class_private* cls, const QoreClosureBase* closure, const QoreValue& exp, const QoreParseOptions* po,
        ExceptionSink* xsink) {
    DefaultExpressionOptions options(po);
    std::optional<CalleeContextHelper> callee_ctx;
    if (td) {
        callee_ctx.emplace(td, obj, cls);
    }
    if (closure) {
        return qore_eval_closure_default_arg(*closure, obj, exp, xsink);
    }
    ++q_user_code_runs;
    QoreScopedEvalHolder dv(exp, true, xsink);
    if (*xsink) {
        return QoreValue();
    }
    return dv.takeReferencedValue();
}

namespace {
//! makes the parse options of the called Program current for a default value of a call that defers its switch to them
/** See QCEF_DEFER_DOMAIN_PO: the options in effect while the arguments are prepared are the caller's in such a call,
    but a default value is code of the callee, and runs with the options that the callee's body starts with; the
    caller's options are restored on every exit, also when an exception leaves the scope
*/
class CalledProgramOptionsScope {
public:
    CalledProgramOptionsScope(RuntimeConfig& rc, const QoreProgram& pgm) : rc(rc), old_rc_po(rc.getParseOptions()) {
        const QoreParseOptions pgm_po = qore_program_private::getParseOptions(pgm);
        rc.setParseOptions(pgm_po);
        // applies the override in effect, as the switch for the body does
        swap_runtime_parse_options(pgm_po, old_stmt, old_loc, old_po);
    }

    ~CalledProgramOptionsScope() {
        rc.setParseOptions(old_rc_po);
        update_runtime_statement_location(old_stmt, old_loc, old_po);
    }

    CalledProgramOptionsScope(const CalledProgramOptionsScope&) = delete;
    CalledProgramOptionsScope& operator=(const CalledProgramOptionsScope&) = delete;

private:
    RuntimeConfig& rc;
    const QoreParseOptions old_rc_po;
    const AbstractStatement* old_stmt;
    const QoreProgramLocation* old_loc;
    QoreParseOptions old_po;
};
}

//! qore_eval_default_arg() with the parse options of the called Program (see CalledProgramOptionsScope)
static __attribute__((noinline)) QoreValue qore_eval_called_program_default_arg(RuntimeConfig& rc,
        const QoreProgram& pgm, void* td, QoreObject* obj, const qore_class_private* cls,
        const QoreClosureBase* closure, const QoreValue& exp, const QoreParseOptions* po, ExceptionSink* xsink) {
    CalledProgramOptionsScope options(rc, pgm);
    return qore_eval_default_arg(td, obj, cls, closure, exp, po, xsink);
}

template <int ArgType, typename FilterPolicy>
int CodeEvaluationHelper::prepareDefaultArgsImpl(ExceptionSink* xsink, AbstractFunctionSignature* sig,
        const AbstractQoreFunctionVariant* variant, bool is_copy, QoreObject* self,
        std::unique_ptr<arg_restore_vec_t>* saved, FilterPolicy policy) {
    assert(!restore_rtflags); // the closure/old_rtflags storage is still in its argument-preparation phase
    const arg_vec_t& defaultArgList = sig->getDefaultArgList();
    const type_vec_t& typeList = sig->getTypeList();

    unsigned max = QORE_MAX(defaultArgList.size(), typeList.size());
    if (!max) {
        return 0;
    }
    for (unsigned i = 0; i < max; ++i) {
        const QoreTypeInfo* paramTypeInfo = nullptr;
        auto get_param_type_info = [&]() -> const QoreTypeInfo* {
            if (!paramTypeInfo && i < typeList.size()) {
                paramTypeInfo = variant_needs_type_param_substitution
                ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(i), receiver_type_info,
                    &type_param_instantiation)
                : sig->getParamTypeInfo(i);
            }
            return paramTypeInfo;
        };

        bool use_default_arg = false;
        if (i < defaultArgList.size() && defaultArgList[i]) {
            if (!tmp) {
                use_default_arg = true;
            } else {
                QoreValue arg = tmp->retrieveEntry(i);
                use_default_arg = arg.isNothing()
                    || (arg.isNull() && qore_is_defaulted_null_soft_arg(get_param_type_info(), arg, true));
            }
        }
        if (use_default_arg) {
            if constexpr (ArgType & ARG_DEF) {
                auto edit = tmp.editEntry(i);
                if (*xsink) {
                    // the release of a shared list raised an exception (QoreListNodeEvalOptionalRefHolder::edit())
                    return -1;
                }
                QoreValue& p = edit.get();

                const QoreValue& exp = defaultArgList[i];
                // a default value that is an expression is code of the callee, and is evaluated in the context of the
                // code that declared it, never in the caller's (qore#7066):
                // - a method's: its class (the class that declared the variant, which an inherited method shares with
                //   its child classes, as for the method's code: UserMethodVariant::evalMethod()), with the object of
                //   the call as self for a normal method (issue #3240) and with no object for a static method;
                // - a function's: no class context and no object;
                // - a closure's: the class context and the object that the closure captured, if any, and the
                //   variables that it captured (issues #5923, #5931), as for the closure's code
                // The call's Program and its sandbox are already the callee's here (see init()), and so are its runtime
                // parse options, except in a call with QCEF_DEFER_DOMAIN_PO, which keeps the caller's until its
                // arguments are prepared: the callee's are set for the evaluation there.  The context is set only for
                // the evaluation: "self" is the object for the call but not necessarily the current "self" when the
                // value is checked below in QoreTypeInfo::acceptInputParam(), which handles references related to the
                // current object.  A constant needs no context.
                bool evaluated = false;
                if (qore_value_ops(exp).needsEval()) {
                    QoreObject* obj;
                    const qore_class_private* cls;
                    const QoreClosureBase* closure_vars = nullptr;
                    if (closure) {
                        obj = closure->getObject();
                        cls = closure->getClassCtx();
                        if ((closure->getCvec() && !closure->getCvec()->empty())
                                || closure->getClosureParseNode()->defaultsNeedObject()) [[unlikely]] {
                            closure_vars = closure;
                        }
                    } else {
                        const MethodVariantBase* mvb = variant->getMethodVariantBase();
                        // the defaults of a static method have no object
                        obj = (mvb && !mvb->method()->isStatic()) ? self : nullptr;
                        cls = mvb ? mvb->getClassPriv() : nullptr;
                    }
                    // the thread's context, which the access checks read, is compared: a value is evaluated inline
                    // when the thread has the context already, such as for a function called from code with no class
                    // context or a method called on its own object
                    void* td = runtime_thread_data_if_not_in_context(obj, cls);
                    const UserVariantBase* uvb = variant->getUserVariantBase();
                    const QoreParseOptions* po = uvb ? uvb->getUserSignature()->getDefaultExpressionOptions() : nullptr;
                    if ((call_flags & QCEF_DEFER_DOMAIN_PO) && exec_pgm) [[unlikely]] {
                        p = qore_eval_called_program_default_arg(rc, *exec_pgm, td, obj, cls, closure_vars, exp, po,
                            xsink);
                        if (*xsink) {
                            return -1;
                        }
                        evaluated = true;
                    } else if (td || closure_vars || DefaultExpressionOptions::differs(po)) {
                        p = qore_eval_default_arg(td, obj, cls, closure_vars, exp, po, xsink);
                        if (*xsink) {
                            return -1;
                        }
                        evaluated = true;
                    }
                }
                if (!evaluated) {
                    // the value is the callee's, as a statement of its own: a value that it reads or creates is not a
                    // temporary of the caller's statement (see design/temporary-lifetime.md)
                    ++q_user_code_runs;
                    QoreScopedEvalHolder dv(exp, true, xsink);
                    if (*xsink) {
                        return -1;
                    }
                    p = dv.takeReferencedValue();
                }

                // process default argument with accepting type's filter; a typed param is always checked, since a
                // default value may need its elements converted or may not match the type at all
                const QoreTypeInfo* pti = get_param_type_info();
                if (QoreTypeInfo::hasType(pti) || QoreTypeInfo::mayRequireFilter(pti, p)) {
                    policy.input(pti, i, sig->getName(i), p, xsink);
                    if (*xsink) {
                        return -1;
                    }
                }
            }
        } else if (i < typeList.size()) {
            if constexpr (ArgType & ARG_OTHER) {
                bool arg_exists = false;
                QoreValue n{};  // value-initialized to NOTHING (bits=0)
                if (tmp) {
                    arg_exists = i < tmp.size();
                    n = tmp->retrieveEntry(i);
                }

                if (is_copy && !i && n.isNothing()) {
                    continue;
                }

                const QoreTypeInfo* pti = get_param_type_info();
                if (!pti) {
                    continue;
                }
                // issue #3184: do not create a NOTHING argument if none is needed
                if (!QoreTypeInfo::hasType(pti)
                    || (tmp.size() < i && QoreTypeInfo::parseAcceptsReturns(pti, NT_NOTHING))) {
                    continue;
                }
                if (arg_exists && pti->acceptsRuntimeValueWithoutFilter(n)) {
                    continue;
                }
                if constexpr (ArgType & ARG_CONVERTED) {
                    // a reference was bound when the arguments were converted: binding it again would convert a value
                    // that another thread has assigned to its target since (qore#9731)
                    if (QoreTypeInfo::mayBindReference(pti) && !QoreTypeInfo::isDeadValue(n)) {
                        continue;
                    }
                }
                // test for change or incompatibility
                auto edit = tmp.editEntry(i);
                if (*xsink) {
                    return -1;
                }
                QoreValue& p = edit.get();
                if (saved) {
                    if (!*saved) {
                        saved->reset(new arg_restore_vec_t);
                    }
                    (*saved)->emplace_back(i, p.refSelf());
                }
#ifdef DEBUG
                // the ordinary conversion leaves a converted value as it is
                std::string converted_type;
                if constexpr (ArgType & ARG_CONVERTED) {
                    if (arg_exists && !n.isNothing()) {
                        converted_type = p.getFullTypeName();
                    }
                }
#endif
                policy.input(pti, i, sig->getName(i), p, xsink);
                if (*xsink) {
                    return -1;
                }
#ifdef DEBUG
                if constexpr (ArgType & ARG_CONVERTED) {
                    // an object that was deleted since is no value
                    assert(converted_type.empty() || p.isNothing() || converted_type == p.getFullTypeName());
                }
#endif
            }
        }
    }
    return 0;
}

int CodeEvaluationHelper::processDefaultArgs(ExceptionSink* xsink, const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, AbstractFunctionSignature* sig, bool is_copy,
        QoreObject* self) {
    // check for excess args exception
    unsigned nargs = tmp.size();
    if (!nargs)
        return 0;
    unsigned nparams = sig->numParams();

    //printd(5, "processDefaultArgs() %s nargs: %d nparams: %d flags: %lld po: %d\n", func->getName(), nargs, nparams,
    //  variant->getFlags(), (bool)(getProgram()->getParseOptions() & (PO_REQUIRE_TYPES | PO_STRICT_ARGS)));
    //if (nargs > nparams && (getProgram()->getParseOptions() & (PO_REQUIRE_TYPES | PO_STRICT_ARGS))) {
    if (nargs > nparams) {
        // use the target program (if different than the current pgm) to check for argument errors
        const UserVariantBase* uvb = variant->getUserVariantBase();
        QoreParseOptions po;
        if (uvb) {
            QoreProgram* exec_pgm = getExecutionProgram();
            po = uvb->getParseOptions(qore_program_private::getParseOptions(*(exec_pgm ? exec_pgm : uvb->pgm)));
        } else {
            po = runtime_get_parse_options();
        }

        if (po & (PO_REQUIRE_TYPES | PO_STRICT_ARGS)) {
            int64 flags = variant->getFlags();

            if (!(flags & QCF_USES_EXTRA_ARGS)) {
                for (unsigned i = nparams; i < nargs; ++i) {
                    //printd(5, "processDefaultArgs() %s arg %d nothing: %d\n", func->getName(), i,
                    //  tmp->retrieveEntry(i).isNothing());
                    if (!tmp->retrieveEntry(i).isNothing()) {
                        QoreStringNode* desc = new QoreStringNode("call to ");
                        do_call_name(*desc, func);
                        if (nparams)
                            desc->concat(sig->getSignatureText());
                        desc->concat(") made as ");
                        do_call_name(*desc, func);
                        add_args(*desc, *tmp);
                        unsigned diff = nargs - nparams;
                        desc->sprintf(") with %d excess argument%s, which is an error when PO_REQUIRE_TYPES or " \
                            "PO_STRICT_ARGS is set", diff, diff == 1 ? "" : "s");
                        xsink->raiseException("CALL-WITH-TYPE-ERRORS", desc);
                        return -1;
                    }
                }
            }
        }
    }

    return 0;
}

bool AbstractFunctionSignature::isZonelessDateDefault(QoreValue arg) {
    const DateTimeNode* date = arg.get<const DateTimeNode>();
    return dynamic_cast<const QoreAmbientDateLiteral*>(date) || dynamic_cast<const QoreResolvedAmbientDate*>(date);
}

void AbstractFunctionSignature::addDefaultArgument(std::string& str, QoreValue arg) {
    addDefaultArgument(str, arg, false);
}

void AbstractFunctionSignature::addDefaultArgument(std::string& str, QoreValue arg, bool aot_key) {
    assert(arg);
    str.append(" = ");
    qore_type_t t = arg.getType();
    if (t == NT_BAREWORD) {
        str.append(arg.get<const BarewordNode>()->str);
        return;
    }
    if (t == NT_CONSTANT) {
        str.append(arg.get<const ScopedRefNode>()->scoped_ref->getIdentifier());
        return;
    }
    if (t == NT_OBJECT) {
        str.append("<");
        str.append(get_full_type_name(arg.getInternalNode(), true));
        str.append(" object>");
        return;
    }
    if (t == NT_BINARY) {
        // Signatures also identify AOT call variants across processes.  The
        // ordinary binary description includes its allocation address.
        QoreString literal;
        literal.concatHex(arg.get<const BinaryNode>());
        str.append("<");
        str.append(literal.c_str());
        str.append(">");
        return;
    }
    if (aot_key && t == NT_DATE && isZonelessDateDefault(arg)) {
        // a date or time literal without a zone is resolved in the zone of each process (or kept unresolved by qcc):
        // an AOT reference gives its civil fields as spelled, so that the text is the same in each process and zone,
        // also where the zone normalizes the time (a DST gap), and whether the provider is compiled or parsed from
        // source; the signature text of diagnostics keeps the zone (qore#9119)
        const DateTimeNode* date = arg.get<const DateTimeNode>();
        const QoreAmbientDateLiteral* literal = dynamic_cast<const QoreAmbientDateLiteral*>(date);
        char buf[64];
        if (literal) {
            snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%06d", literal->year, literal->month,
                literal->day, literal->hour, literal->minute, literal->second, literal->us);
        } else {
            const QoreResolvedAmbientDate* resolved = static_cast<const QoreResolvedAmbientDate*>(date);
            snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d.%06d", resolved->year, resolved->month,
                resolved->day, resolved->hour, resolved->minute, resolved->second, resolved->us);
        }
        str.append(buf);
        return;
    }
    if (!arg.needsEval()) {
        QoreNodeAsStringHelper sh(arg, FMT_NONE, 0);
        str.append(sh->c_str());
        return;
    }
    str.append("<exp>");
}

bool UserSignature::needsLexicalFilters(QoreValue params) {
    if (params.getType() == NT_PARSE_LIST) {
        const QoreParseListNode* list = params.get<const QoreParseListNode>();
        for (size_t i = 0; i < list->size(); ++i) {
            if (needsLexicalFilters(list->get(i))) {
                return true;
            }
        }
        return false;
    }
    if (params.getType() == NT_OPERATOR) {
        if (const auto* assignment = dynamic_cast<const QoreAssignmentOperatorNode*>(params.getInternalNode())) {
            params = assignment->getLeft();
        }
    }
    const auto* node = dynamic_cast<const ParseNode*>(params.getInternalNode());
    return node && node->getSemanticPolicy().needsFilter();
}

UserSignature::UserSignature(int first_line, int last_line, QoreValue params, RetTypeInfo* retTypeInfo, const QoreParseOptions& po) :
        AbstractFunctionSignature(retTypeInfo ? retTypeInfo->getTypeInfo() : nullptr),
        parseReturnTypeInfo(retTypeInfo ? retTypeInfo->takeParseTypeInfo() : nullptr),
        loc(qore_program_private::get(*getProgram())->getLocation(first_line, last_line)),
        lv(0), argvid(0), selfid(0), resolved(false) {
    bool needs_types = (bool)(po & (PO_REQUIRE_TYPES | PO_REQUIRE_PROTOTYPES));
    bool bare_refs = (bool)(po & PO_ALLOW_BARE_REFS);

    // assign no return type if return type declaration is missing and PO_REQUIRE_TYPES or PO_REQUIRE_PROTOTYPES is set
    if (!retTypeInfo && needs_types) {
        returnTypeInfo = nothingTypeInfo;
        implied_return_type = true;
    }
    delete retTypeInfo;

    if (!params) {
        return;
    }

    ValueHolder param_holder(params, nullptr);

    if (params.getType() == NT_VARREF) {
        err = pushParam(params.get<VarRefNode>(), QoreValue(), needs_types);
        return;
    }

    if (params.getType() == NT_BAREWORD) {
        err = pushParam(params.get<BarewordNode>(), needs_types, bare_refs);
        return;
    }

    if (params.getType() == NT_OPERATOR) {
        err = pushParam(params.get<QoreOperatorNode>(), needs_types);
        return;
    }

    if (params.getType() == NT_ELLIPSES) {
        assert(!varargs);
        varargs = true;
        return;
    }

    if (params.getType() != NT_PARSE_LIST) {
        param_error();
        err = -1;
        return;
    }

    QoreParseListNode* l = params.get<QoreParseListNode>();

    // first check for ellipses
    if (l->size() && l->get(l->size() - 1).getType() == NT_ELLIPSES) {
        assert(!varargs);
        varargs = true;

        l->pop().discard(nullptr);
        if (l->empty()) {
            return;
        }
    }

    parseTypeList.reserve(l->size());
    typeList.reserve(l->size());
    defaultArgList.reserve(l->size());

    for (unsigned i = 0; i < l->size(); ++i) {
        QoreValue n = l->get(i);
        qore_type_t t = n.getType();
        if (t == NT_OPERATOR) {
            if (pushParam(n.get<QoreOperatorNode>(), needs_types) && !err) {
                err = -1;
            }
        } else if (t == NT_BAREWORD) {
            if (pushParam(n.get<BarewordNode>(), needs_types, bare_refs) && !err) {
                err = -1;
            }
        } else if (t == NT_VARREF) {
            if (pushParam(n.get<VarRefNode>(), QoreValue(), needs_types) && !err) {
                err = -1;
            }
        } else {
            if (!n.isNothing()) {
                param_error();
                if (!err) {
                    err = -1;
                }
            }
            break;
        }

        // add a comma to the signature string if it's not the last parameter
        if (i != (l->size() - 1)) {
            str.append(", ");
        }
    }
}

int UserSignature::pushParam(QoreOperatorNode* t, bool needs_types) {
    QoreAssignmentOperatorNode* op = dynamic_cast<QoreAssignmentOperatorNode*>(t);
    if (!op) {
        parse_error(*loc, "invalid expression with the '%s' operator in parameter list; only simple assignments to " \
            "default values are allowed", t->getTypeName());
        return -1;
    }

    QoreValue l = op->getLeft();
    if (l.getType() != NT_VARREF) {
        param_error();
        return -1;
    }
    VarRefNode* v = l.get<VarRefNode>();
    QoreValue defArg = op->swapRight(0);
    pushParam(v, defArg, needs_types);
    return 0;
}

int UserSignature::pushParam(BarewordNode* b, bool needs_types, bool bare_refs) {
    names.push_back(b->str);
    parameter_policies.push_back(b->getSemanticPolicy());
    parseTypeList.push_back(0);
    typeList.push_back(0);
    paramReadOnlyList.push_back(false);
    str.append(NO_TYPE_INFO);
    str.append(" ");
    str.append(b->str);
    defaultArgList.push_back(QoreValue());

    int err = 0;
    if (needs_types) {
        parse_error(*loc, "parameter '%s' declared without type information, but parse options require all " \
            "declarations to have type information", b->str);
        if (!err) {
            err = -1;
        }
    }

    if (!bare_refs) {
        parse_error(*loc, "parameter '%s' declared without '$' prefix, but parse option 'allow-bare-defs' is not " \
            "set", b->str);
        if (!err) {
            err = -1;
        }
    }
    return err;
}

int UserSignature::pushParam(VarRefNode* v, QoreValue defArg, bool needs_types) {
    int err = 0;
    // check for duplicate name
    for (name_vec_t::iterator i = names.begin(), e = names.end(); i != e; ++i) {
        if (*i == v->getName()) {
            parse_error(*loc, "duplicate variable '%s' declared in parameter list", (*i).c_str());
            if (!err) {
                err = -1;
            }
        }
    }

    names.push_back(v->getName());
    parameter_policies.push_back(v->getSemanticPolicy());
    paramReadOnlyList.push_back(v->isReadOnlyDecl());

    bool is_decl = v->isDecl();
    if (needs_types && !is_decl) {
        parse_error(*loc, "parameter '%s' declared without type information, but parse options require all " \
            "declarations to have type information", v->getName());
        if (!err) {
            err = -1;
        }
    }

    // see if this is a new object call
    if (v->has_effect()) {
        // here we make 4 virtual function calls when 2 would be enough, but no need to optimize for speed for an exception
        parse_error(*loc, "parameter '%s' may not be declared with implicit constructor syntax; instead use: " \
            "'%s %s = new %s()'", v->getName(), v->parseGetTypeName(), v->getName(), v->parseGetTypeName());
        if (!err) {
            err = -1;
        }
    }

    if (is_decl) {
        VarRefDeclNode* vd = reinterpret_cast<VarRefDeclNode*>(v);
        QoreParseTypeInfo* pti = vd->takeParseTypeInfo();
        parseTypeList.push_back(pti);
        const QoreTypeInfo* ti = vd->getTypeInfo();
        typeList.push_back(ti);

        assert(!(pti && ti));

        if (pti || QoreTypeInfo::hasType(ti)) {
            ++num_param_types;
            // only increment min_param_types if there is no default argument
            if (!defArg)
                ++min_param_types;
        }

        // add type name to signature
        if (pti) {
            QoreParseTypeInfo::concatName(pti, str);
        } else {
            str.append(QoreTypeInfo::getPath(ti));
        }
    } else {
        parseTypeList.push_back(nullptr);
        typeList.push_back(nullptr);
        str.append(NO_TYPE_INFO);
    }

    str.append(" ");
    str.append(v->getName());

    defaultArgList.push_back(defArg);
    if (defArg) {
        addDefaultArgument(str, defArg);
        if (!default_value_pwo) {
            default_value_pwo.reset(new ParseWarnOptions(qore_program_private::getParseWarnOptions(getProgram())));
        }
    }

    if (v->explicitScope()) {
        if (v->getType() == VT_LOCAL) {
            parse_error(*loc, "invalid local variable declaration in argument list; by default all variables " \
                "declared in argument lists are local");
            if (!err) {
                err = -1;
            }
        } else if (v->getType() == VT_GLOBAL) {
            parse_error(*loc, "invalid global variable declaration in argument list; by default all variables " \
                "declared in argument lists are local");
            if (!err) {
                err = -1;
            }
        }
    }

    //printd(5, "UserSignature::UserSignature() %p '%s'\n", this, str.c_str());
    return err;
}

void UserSignature::setupFromAOTMetadata(
        QoreProgram* pgm,
        const QoreTypeInfo* retType,
        std::vector<std::string>&& paramNames,
        std::vector<const QoreTypeInfo*>&& paramTypes,
        std::vector<QoreValue>&& defaults,
        bool hasVarargs,
        const QoreClass* classTypeInfo,
        const char* parseLocFile,
        int parseLocFirstLine,
        int parseLocLastLine,
        std::vector<uint8_t>&& paramFlags,
        QoreProgram* localOwnerPgm) {
    returnTypeInfo = retType;
    clearTypeParameterSubstitutionCache();

    const size_t nparams = paramTypes.size();

    qore_program_private* pp = qore_program_private::get(*pgm);
    qore_program_private* local_pp = localOwnerPgm
        ? qore_program_private::get(*localOwnerPgm) : pp;
    // Override the default `loc = getLocation(0, 0)` (line 0, with the file of the thread's parse, if any)
    // with a program-interned `(file, first_line, last_line)` location when
    // the caller knows the declaring source path.  The parser sets this to
    // the function's real file+line via getLocation(first_line, last_line);
    // AOT plumbs the file and per-variant lines from writeVariantSignature
    // (see QORE_AOT_FEAT_SIG_LINES) so `xsink->overrideLocation()` reports
    // `<file>:<line> (Qore)` instead of `:0 (Qore)` with no filename.
    if (parseLocFile && *parseLocFile) {
        // Intern the file string in the program's runtime pool — `parseLocFile`
        // typically points into the AOT binary reader's decompressed body,
        // which is freed when the deserializer returns.  QoreProgramLocation
        // stores a raw `const char*`, so without interning the location's
        // `file` dangles.  The runtime pool is never rolled back with a failed
        // parse, which did not add the location (issue #6354).
        QoreProgramLocation tmp(parseLocFile, parseLocFirstLine, parseLocLastLine);
        loc = pp->getRuntimeLocation(tmp, parseLocFirstLine, parseLocLastLine);
    } else {
        // the default location of the constructor (lines 0, with the file of the thread's parse) is in the pool of
        // parsed code, which a failed parse can roll back: the code deserialized from AOT data takes the same location
        // from the runtime pool, without reading the old one (issue #6354)
        loc = pp->getRuntimeLocation(0, 0);
    }
    paramReadOnlyList.assign(nparams, false);
    for (size_t i = 0, e = std::min(nparams, paramFlags.size()); i < e; ++i) {
        paramReadOnlyList[i] = (paramFlags[i] & 0x01) != 0;
    }

    lv.resize(nparams);
    // the types are found before the locks are taken
    std::vector<const QoreTypeInfo*> local_types(nparams);
    for (size_t i = 0; i < nparams; ++i) {
        local_types[i] = getParamLocalTypeInfo(paramTypes[i]);
    }
    const QoreTypeInfo* self_type = classTypeInfo ? classTypeInfo->getTypeInfo() : nullptr;

    {
        // the local variables of the signature are created in one hold of the locks of the Program's metadata: the
        // lock of its stripe is held only while the records are changed, and nothing here takes another lock (see
        // qore_program_private_base::recordLock())
        std::lock_guard<std::recursive_mutex> lock(local_pp->runtime_metadata_lock);
        std::lock_guard<std::mutex> rl(local_pp->threadContainerLock());
        for (size_t i = 0; i < nparams; ++i) {
            const char* pname = i < paramNames.size() ? paramNames[i].c_str() : "";
            lv[i] = local_pp->createLocalVarLocked(pname, local_types[i]);
            if (paramReadOnlyList[i]) {
                lv[i]->setReadOnly();
            }
        }

        // selfid per class — interned across every method variant of a class
        // using the program-scoped cache.  Same safety argument as the argv
        // intern above (LocalVar* is the identity, thread-local stack holds
        // the per-call value).  Keep the normal `self` marker: AOT slot metadata
        // and LLVM lowering rely on it for the static borrowed-reference semantics
        // of constructor/method self.
        if (classTypeInfo) {
            auto ci = local_pp->shared_aot_self.find(classTypeInfo);
            LocalVar* cached;
            if (ci == local_pp->shared_aot_self.end()) {
                cached = local_pp->createLocalVarLocked("self", self_type);
                cached->setSelf();
                local_pp->shared_aot_self.insert(std::make_pair(classTypeInfo, cached));
            } else {
                cached = ci->second;
                if (!cached->isSelf()) {
                    cached->setSelf();
                }
            }
            selfid = cached;
        }

        // argv local var — interned across every AOT-deserialized variant.
        // Runtime identifies locals by (LocalVar*, stack frame), so sharing
        // one pointer is safe even under concurrent invocation: each call
        // instantiates its own frame-local slot via the thread-local stack.
        // Removes ~N (one-per-variant) deque emplaces on the hot path (qwf:
        // 656 k variants).
        if (!local_pp->shared_aot_argv) {
            local_pp->shared_aot_argv = local_pp->createLocalVarLocked("argv", autoListOrNothingTypeInfo);
        }
        argvid = local_pp->shared_aot_argv;
    }

    typeList = std::move(paramTypes);
    names = std::move(paramNames);
    // the variant can outlive its Program (issue #6419)
    refSignatureTypes();

    // Take ownership of default-arg references (caller's vector is moved-from,
    // so no refSelf/discard round-trip is needed).
    defaultArgList = std::move(defaults);
    defaultArgList.resize(nparams);

    // Set flags
    varargs = hasVarargs;
    // NOTE: Don't set resolved = true here: the loader resolves the signature once the declarations that it can name
    // are committed (QoreFunction::resolveLoadedSignatures() for a plain function, resolvePendingSignatures() for a
    // method), and parseCheckDuplicateSignature() expects all pending variants to be unresolved when they are added.

    // Count param types — must match the same logic used by BuiltinSignature
    // (BuiltinFunction.h:49) and the source parser (Function.cpp:709):
    // only count params where QoreTypeInfo::hasType() returns true.
    // auto/any types (NT_ALL) are NOT counted as "having type".
    num_param_types = 0;
    min_param_types = 0;
    for (size_t i = 0; i < typeList.size(); ++i) {
        if (QoreTypeInfo::hasType(typeList[i])) {
            ++num_param_types;
            if (i >= defaultArgList.size() || !defaultArgList[i]) {
                ++min_param_types;
            }
        }
    }

    // the text of the signature is made by resolve(), which the loader of the AOT binary calls for the signatures of
    // its functions and methods; the reader of a closure makes it when it reads the closure
    assert(str.empty());
}

void UserSignature::parseInitPushLocalVars(const QoreTypeInfo* classTypeInfo) {
    lv.reserve(parseTypeList.size());

    int err = 0;
    if (selfid) {
        push_local_var(selfid, loc);
    } else if (classTypeInfo) {
        selfid = push_local_var("self", loc, classTypeInfo, err, true, 1);
        selfid->setSelf();
    }

    // push argv var on stack and save id
    argvid = push_local_var("argv", loc, autoListOrNothingTypeInfo, err, true, 1);
    printd(5, "UserSignature::parseInitPushLocalVars() this: %p (%s) argvid: %p selfid: %p\n", this,
        getSignatureText(), argvid, selfid);

    resolve();

    // init param ids and push local parameter vars on stack
    for (unsigned i = 0; i < typeList.size(); ++i) {
        // check for dups but do not check if the variables are referenced in the block
        // push args declared as type "*reference" as "any"; if no value passed, then they have no type restrictions
        // NOTE that when complex types are supported, the type restriction should be that of the reference's subtype
        LocalVar* param_lvar = push_local_var(names[i].c_str(), loc, getParamLocalTypeInfo(typeList[i]), err, true, 1);
        if (isParamReadOnly(i)) {
            param_lvar->setReadOnly();
        }
        lv.push_back(param_lvar);
        printd(5, "UserSignature::parseInitPushLocalVars() registered local var %s (id: %p)\n", names[i].c_str(),
            lv[i]);
    }

    assert(!err);
}

void UserSignature::parseInitPopLocalVars() {
    // remove local variables from stack and unset the parse_assigned flag
    for (unsigned i = 0; i < typeList.size(); ++i) {
        pop_local_var(true);
    }

    // pop argv param off stack
    pop_local_var();

    // pop $self off stack if present
    if (selfid) {
        pop_local_var();
    }
}

// documented in Function.h
int UserSignature::resolveTypes() {
    if (types_resolved) {
        return types_err;
    }
#ifdef DEBUG
    // the loader of an AOT binary resolves its signatures, which the importers of the module share
    assert(!aot_load_resolve || QoreAOTLoadSignatureResolveHelper::active());
#endif
    types_resolved = true;
    // a closure names the type parameters of the code that it is in (qore#5733)
    if (closure && type_params.empty() && !enclosing_signature) {
        enclosing_signature = parse_get_signature_type_param_context();
    }
    UserSignatureTypeParamContextHelper type_param_context(this);

    int err = 0;

    if (!type_params.empty()) {
        // a method signature loaded from an AOT binary is resolved by the loader, outside of the parse context of
        // its class: the type parameters of the class are made visible to the defaults and bounds of the
        // signature's type parameters (m<X: T>() in a class Box<T>, issue #6155)
        std::unique_ptr<QoreParseClassHelper> class_helper;
        if (selfid && !parse_get_class_priv()) {
            const QoreClass* self_class = QoreTypeInfo::getUniqueReturnClass(selfid->getTypeInfo());
            if (self_class && self_class->hasTypeParameters()) {
                class_helper.reset(new QoreParseClassHelper(const_cast<QoreClass*>(self_class)));
            }
        }
        type_param_default_types.assign(type_params.size(), nullptr);
        type_param_bound_types.assign(type_params.size(), nullptr);
        for (size_t i = 0, e = type_params.size(); i < e; ++i) {
            if (type_params[i].hasDefault()) {
                std::unique_ptr<QoreParseTypeInfo> pti(qore_parse_type_string_to_pti(type_params[i].getDefaultType()));
                if (!pti) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "cannot parse default type '%s' for type parameter "
                        "'%s'", type_params[i].getDefaultType(), type_params[i].name.c_str());
                    err = -1;
                } else {
                    type_param_default_types[i] = QoreParseTypeInfo::resolveAny(pti.get(), loc, err);
                }
            }
            if (type_params[i].hasBound()) {
                std::unique_ptr<QoreParseTypeInfo> pti(qore_parse_type_string_to_pti(type_params[i].getBoundType()));
                if (!pti) {
                    parseException(*loc, "PARSE-TYPE-ERROR", "cannot parse bound type '%s' for type parameter '%s'",
                        type_params[i].getBoundType(), type_params[i].name.c_str());
                    err = -1;
                } else {
                    type_param_bound_types[i] = QoreParseTypeInfo::resolveAny(pti.get(), loc, err);
                }
            }
        }
    }

    if (!returnTypeInfo) {
        returnTypeInfo = QoreParseTypeInfo::resolveAndDelete(parseReturnTypeInfo, loc, err);
        parseReturnTypeInfo = nullptr;
    }
#ifdef DEBUG
    else assert(!parseReturnTypeInfo);
#endif

    // issue #3644: to fix recursive errors in signature resolution, first resolve types, then args
    for (unsigned i = 0; i < parseTypeList.size(); ++i) {
        if (parseTypeList[i]) {
            assert(!typeList[i]);
            typeList[i] = QoreParseTypeInfo::resolveAndDelete(parseTypeList[i], loc, err);
            parseTypeList[i] = nullptr;
        }
    }

    if (!err && !type_params.empty() && type_params.size() == typeList.size()) {
        positional_type_params = true;
        for (size_t i = 0; i < typeList.size(); ++i) {
            const auto* param = qore_get_type_parameter_type_info(typeList[i]);
            if (type_params[i].hasBound() || !param || param->getOwnerSignature() != this || param->getIndex() != i) {
                positional_type_params = false;
                break;
            }
        }
    }
    // the variant can outlive its Program: the types read through the signature then are kept (issue #6419)
    refSignatureTypes();
    type_refs.add(type_param_default_types);
    type_refs.add(type_param_bound_types);
    checkMortalDecls(type_param_default_types);
    checkMortalDecls(type_param_bound_types);
    types_err = err;
    return err;
}

UserSignature::~UserSignature() {
    // type-parameter types are cached by signature address, which the next signature allocated can reuse
    qore_purge_derived_types(this, nullptr, nullptr);
    for (ptype_vec_t::iterator i = parseTypeList.begin(), e = parseTypeList.end(); i != e; ++i) {
        delete* i;
    }
    delete parseReturnTypeInfo;
}

const QoreTypeInfo* UserSignature::parseGetReturnTypeInfo(int& err) const {
    if (const_cast<UserSignature*>(this)->resolve() && !err) {
        err = -1;
    }
    return returnTypeInfo;
}

int UserSignature::resolve() {
    if (resolved) {
        return 0;
    }
#ifdef DEBUG
    // the loader of an AOT binary resolves its signatures, which the importers of the module share
    assert(!aot_load_resolve || QoreAOTLoadSignatureResolveHelper::active());
#endif

    resolved = true;
    int err = resolveTypes();
    UserSignatureTypeParamContextHelper type_param_context(this);

    // the default values of a function or method run with its call, not with the code that makes it parse them on
    // demand, such as a member initialization expression, whose use of an object they are not; those of a closure are
    // parsed with its code (qore#8987)
    std::optional<QoreParseObjectUseRecorderHide> object_use_hide;
    if (!closure) {
        object_use_hide.emplace();
    }

    // now resolve default args
    for (unsigned i = 0; i < parseTypeList.size(); ++i) {
        // initialize default arguments
        if (defaultArgList[i]) {
            QoreParseContext parse_context(selfid);
            if (default_value_pflag) {
                parse_context.setFlags(default_value_pflag);
            }
            // the default value is initialized with the parse options and warnings of its declaration, as the
            // initializer of a member is (qore#6292): the signature can be resolved when they are no longer in effect
            // (a file with %push-parse-options) (qore#10053)
            std::optional<ParseWarnHelper> pwh;
            if (default_value_pwo) {
                pwh.emplace(*default_value_pwo);
            }
            if (parse_init_value(defaultArgList[i], parse_context) && !err) {
                err = -1;
            }
            const QoreTypeInfo* argTypeInfo = parse_context.typeInfo;
            if (parse_context.lvids) {
                parse_error(*loc, "illegal local variable declaration in default value expression in parameter " \
                    "'%s'", names[i].c_str());
                while (parse_context.lvids--) {
                    pop_local_var();
                }
            }
            // check type compatibility
            if (!QoreTypeInfo::parseAccepts(typeList[i], argTypeInfo)) {
                QoreStringNode* desc = new QoreStringNode;
                desc->sprintf("parameter '%s' expects ", names[i].c_str());
                QoreTypeInfo::describeTypeComparison(*desc, typeList[i], ", but the default value is ", argTypeInfo);
                desc->concat(" instead");
                qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
                if (!err) {
                    err = -1;
                }
            }
        }
    }
    parseTypeList.clear();

    // redo signature
    str.clear();
    AbstractFunctionSignature::addAbstractParameterSignature(str);
    clearTypeParameterSubstitutionCache();
    return err;
}

bool QoreFunction::existsVariant(const type_vec_t& paramTypeInfo) const {
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        AbstractFunctionSignature* sig = (*i)->getSignature();
        assert(sig);
        unsigned np = sig->numParams();
        if (np != paramTypeInfo.size())
            continue;
        if (!np)
            return true;
        bool ok = true;
        for (unsigned pi = 0; pi < np; ++pi) {
            if (!QoreTypeInfo::isInputIdentical(paramTypeInfo[pi], sig->getParamTypeInfo(pi))) {
                ok = false;
                break;
            }
        }
        if (ok)
            return true;
    }
    return false;
}

static QoreStringNode* getNoopError(const QoreFunction* func, const QoreFunction* aqf,
        const AbstractQoreFunctionVariant* variant) {
    QoreStringNode* desc = new QoreStringNode;
    do_call_name(*desc, aqf);
    desc->sprintf("%s) is a variant that returns a constant value when incorrect data types are passed to the " \
        "function", variant->getSignature()->getSignatureText());
    const QoreTypeInfo* rti = variant->getReturnTypeInfo();
    if (QoreTypeInfo::hasType(rti) && !variant->numParams()) {
        desc->concat(" and always returns ");
        if (QoreTypeInfo::getUniqueReturnClass(rti) || func->className()) {
            QoreTypeInfo::getThisType(rti, *desc);
        } else {
            // get actual value and include in warning
            ExceptionSink xsink;
            RuntimeConfig& rc = rc_get_current_ref();
            CodeEvaluationHelper ceh(&xsink, rc, func, variant, "noop-dummy");
            // builtin code takes a valid exception sink: a RUNTIME_NOOP variant raises nothing, but the runtime
            // checks the sink when the builtin returns (see qore_eval_builtin_call())
            ValueHolder v(variant->evalFunction(&xsink, ceh), &xsink);
            assert(!xsink);
            if (v->isNothing()) {
                desc->concat("NOTHING");
            } else {
                QoreNodeAsStringHelper vs(*v, FMT_NONE, 0);
                desc->sprintf("the following value: %s (", vs->c_str());
                QoreTypeInfo::getThisType(rti, *desc);
                desc->concat(')');
            }
        }
    }
    return desc;
}

//! \a f is the method whose variant list has \a v
static bool skip_method_variant(const QoreFunction* f, const AbstractQoreFunctionVariant* v,
        const qore_class_private* class_ctx, bool internal_access) {
    assert(dynamic_cast<const MethodVariantBase*>(v));
    assert(dynamic_cast<const MethodFunctionBase*>(f));
    const MethodVariantBase* mvb = reinterpret_cast<const MethodVariantBase*>(v);
    ClassAccess va = mvb->getAccess();
    // a private:internal variant can be called only by the code of its own class, whichever method has it: the
    // method that a class creates to implement an abstract variant has the variants of its parent classes, whose
    // class is not the method's (qore#7410)
    if (va == Internal) {
        return !class_ctx || !qore_class_private::get(*mvb->getClass())->sameClass(*class_ctx);
    }
    // a variant of a parent class that implements a more restrictive abstract variant of the method (qore#7277)
    const MethodFunctionBase* mf = static_cast<const MethodFunctionBase*>(f);
    if (mf->hasImplementedVariantAccess()) {
        va = mf->getVariantAccess(v, va);
    }
    // skip if the variant is not accessible; a private variant of a class that trusted code declared is
    // private:internal for the code of a class that sandboxed code declared (qore#6843)
    // (except in the call of a base class's version of a method by its override, see QoreSandboxSuperCallHelper)
    return ((!class_ctx && va > Public) || (va == Internal && !internal_access)
        || (va == Private && class_ctx
            && qore_class_private::sandboxDeniesPrivateAccess(mvb->getClassPriv(), class_ctx)
            && !qore_class_private::isSandboxSuperCallVariant(v)));
}

namespace {
//! the functions whose variants a call resolved at run time can select, the nearest class first
/** Used by the search of a call (QoreFunction::runtimeFindVariantImpl()) and by the check of a call reference against
    a typed callable type (QoreFunction::callAcceptsCodeType()), so that a reference is accepted for the variants that
    a call of it can select, and for no others (qore#10210)
*/
class QoreCallCandidates {
public:
    QORE_INTERN_ALWAYS_INLINE QoreCallCandidates(const IList& ilist, const qore_class_private* class_ctx)
            : ilist(ilist), class_ctx(class_ctx), i(ilist.begin()), e(ilist.end()) {
    }

    //! returns the next function that the class context can access and that is not abstract, or nullptr if none is left
    QORE_INTERN_ALWAYS_INLINE const QoreFunction* next() {
        for (; i != e; ++i) {
            const QoreFunction* f = ilist.getFunction(class_ctx, last_class, i, e, internal_access);
            if (!f) {
                break;
            }
            // issue #3070: skip abstract methods
            if (last_class && static_cast<const MethodFunctionBase*>(f)->isAbstract()) {
                continue;
            }
            ++i;
            return f;
        }
        return nullptr;
    }

    //! returns true if the variant \a v of \a f, the function returned last, is accessible and not abstract
    QORE_INTERN_ALWAYS_INLINE bool canSelect(const QoreFunction* f, const AbstractQoreFunctionVariant* v)
            const {
        return !last_class || (!skip_method_variant(f, v, class_ctx, internal_access)
            && !static_cast<const MethodVariantBase*>(v)->isAbstract());
    }

private:
    const IList& ilist;
    const qore_class_private* class_ctx;
    ilist_t::const_iterator i;
    const ilist_t::const_iterator e;
    //! the class of the function returned last
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
};
}

static const QoreParameterizedClassTypeInfo* get_receiver_owner_type_info(const QoreTypeInfo* receiver_type_info,
        const QoreClass* owner_class) {
    const QoreParameterizedClassTypeInfo* receiver_pti = QoreTypeInfo::getParameterizedClassType(receiver_type_info);
    if (!receiver_pti || !owner_class) {
        return receiver_pti;
    }

    const QoreTypeInfo* owner_type = qore_class_private::get(*receiver_pti->getBaseClass())
        ->getParameterizedBaseTypeInfo(receiver_pti, owner_class);
    const QoreParameterizedClassTypeInfo* owner_pti = QoreTypeInfo::getParameterizedClassType(owner_type);
    return owner_pti ? owner_pti : receiver_pti;
}

static void add_parameterized_class_name(std::string& str, const QoreParameterizedClassTypeInfo* pti,
        bool use_path) {
    if (pti->isOrNothing()) {
        str.append("*");
    }
    str.append(use_path ? pti->getBaseClass()->getPath() : pti->getBaseClass()->getName());
    str.append("<");
    const std::vector<const QoreTypeInfo*>& args = pti->getTypeArgs();
    for (size_t i = 0, e = args.size(); i < e; ++i) {
        if (i) {
            str.append(", ");
        }
        str.append(QoreTypeInfo::getPath(args[i]));
    }
    str.append(">");
}

static void add_call_target_name(std::string& str, const AbstractQoreFunctionVariant* variant,
        const char* fallback_class_name, const QoreTypeInfo* receiver_type_info, const char* name, bool use_path) {
    const QoreParameterizedClassTypeInfo* receiver_pti = get_receiver_owner_type_info(receiver_type_info,
        variant ? variant->getClass() : nullptr);
    if (receiver_pti) {
        add_parameterized_class_name(str, receiver_pti, use_path);
        str.append("::");
    } else if (variant && use_path) {
        std::string class_path = variant->classPath();
        if (!class_path.empty()) {
            str.append(class_path);
            str.append("::");
        }
    } else if (fallback_class_name) {
        str.append(fallback_class_name);
        str.append("::");
    }
    str.append(name);
}

static void add_function_target_name(std::string& str, const QoreFunction* func,
        const QoreTypeInfo* receiver_type_info, bool use_path) {
    const QoreParameterizedClassTypeInfo* receiver_pti = get_receiver_owner_type_info(receiver_type_info,
        func->getClass());
    if (receiver_pti) {
        add_parameterized_class_name(str, receiver_pti, use_path);
        str.append("::");
    } else if (use_path) {
        std::string class_path = func->classPath();
        if (!class_path.empty()) {
            str.append(class_path);
            str.append("::");
        }
    } else if (func->className()) {
        str.append(func->className());
        str.append("::");
    }
    str.append(func->getName());
}

static void add_substituted_parameter_signature(std::string& str, const AbstractFunctionSignature* sig,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst) {
    for (unsigned i = 0, e = sig->numParams(); i < e; ++i) {
        const QoreTypeInfo* type_info = qore_substitute_type_params(sig->getParamTypeInfo(i), receiver_type_info,
            type_param_inst);
        str.append(QoreTypeInfo::getPath(type_info));
        const char* vname = sig->getName(i);
        if (vname) {
            str.append(" ");
            str.append(vname);
        }
        if (sig->hasDefaultArg(i)) {
            AbstractFunctionSignature::addDefaultArgument(str, sig->getDefaultArgList()[i]);
        }
        if (i != e - 1) {
            str.append(", ");
        }
    }
    if (sig->hasVarargs()) {
        if (sig->numParams()) {
            str.append(", ");
        }
        str.append("...");
    }
}

static void add_variant_call_signature(std::string& str, const AbstractQoreFunctionVariant* variant,
        const char* fallback_class_name, const char* name, const AbstractFunctionSignature* sig,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst, bool use_path) {
    add_call_target_name(str, variant, fallback_class_name, receiver_type_info, name, use_path);
    str.append("(");
    add_substituted_parameter_signature(str, sig, receiver_type_info, type_param_inst);
    str.append(")");
}

static void add_variant_call_signature(QoreString& desc, const AbstractQoreFunctionVariant* variant,
        const char* fallback_class_name, const char* name, const AbstractFunctionSignature* sig,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst, bool use_path) {
    std::string signature;
    add_variant_call_signature(signature, variant, fallback_class_name, name, sig, receiver_type_info, type_param_inst,
        use_path);
    desc.concat(signature.c_str());
}

//! Returns true if \a v is an object, or a list with an object element
static bool qore_arg_has_object(const QoreValue& v) {
    qore_type_t t = v.getType();
    if (t == NT_OBJECT || t == NT_WEAKREF) {
        return true;
    }
    if (t == NT_LIST) {
        const QoreListNode* l = v.get<const QoreListNode>();
        // another thread can change the list through a weak reference (qore#9670)
        QoreWeakReadGuard guard(qore_list_private::get(*l)->weak_holders);
        ConstListIterator i(l);
        while (i.next()) {
            qore_type_t et = i.getValue().getType();
            if (et == NT_OBJECT || et == NT_WEAKREF) {
                return true;
            }
        }
    }
    return false;
}

//! Returns the path of the class of an unbound pending class that the type of a parameter of \a variant names whose
//! argument in \a args is an object (or a list with one), or nullptr (qore#7703; see QorePendingClass.h)
/** For the description of a RUNTIME-OVERLOAD-ERROR: no object of such a class can exist yet
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD const char* qore_variant_unbound_pending_class_path(
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args) {
    if (!args) {
        return nullptr;
    }
    const AbstractFunctionSignature* sig = variant->getSignature();
    for (unsigned i = 0, e = std::min<size_t>(args->size(), sig->numParams()); i < e; ++i) {
        if (qore_arg_has_object(args->retrieveEntry(i))) {
            if (const char* path = qore_type_unbound_pending_class_path(sig->getParamTypeInfo(i))) {
                return path;
            }
        }
    }
    return nullptr;
}

static bool make_explicit_signature_type_args_inst(const AbstractQoreFunctionVariant* variant,
        const type_vec_t* explicit_type_args, QoreTypeParamInstantiation& type_param_inst) {
    type_param_inst.clear();
    if (!explicit_type_args || explicit_type_args->empty()) {
        return false;
    }

    const UserSignature* sig = qore_get_variant_generic_signature(variant);
    if (!sig) {
        return false;
    }
    if (const_cast<UserSignature*>(sig)->resolve()) {
        return false;
    }
    if (explicit_type_args->size() > sig->getTypeParameterCount()) {
        return false;
    }

    type_vec_t bindings(sig->getTypeParameterCount(), nullptr);
    for (size_t i = 0, e = explicit_type_args->size(); i < e; ++i) {
        const QoreTypeInfo* explicit_type = (*explicit_type_args)[i];
        if (!explicit_type || !QoreTypeInfo::hasType(explicit_type)) {
            return false;
        }
        bindings[i] = explicit_type;
    }
    // parse time: a bound that names a type parameter is not checked here
    bool bound_deferred = false;
    QoreParseBoundDeferredHelper bound_deferred_helper(bound_deferred);
    if (!qore_finalize_signature_type_args(sig, bindings, nullptr)) {
        return false;
    }

    type_param_inst.owner = sig;
    type_param_inst.type_args = std::move(bindings);
    return true;
}

static const QoreTypeParamInstantiation* get_parse_display_type_param_inst(
        const AbstractQoreFunctionVariant* variant, const type_vec_t& arg_types, const std::vector<bool>* supplied,
        const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation& type_param_inst,
        const type_vec_t* explicit_type_args) {
    if (!qore_parse_resolve_generic_signature(variant)) {
        return nullptr;
    }
    // parse time: a bound that names a type parameter is not checked here
    bool bound_deferred = false;
    QoreParseBoundDeferredHelper bound_deferred_helper(bound_deferred);
    if (qore_infer_signature_type_args(variant, arg_types, supplied, receiver_type_info, &type_param_inst,
            explicit_type_args)) {
        return &type_param_inst;
    }
    if (make_explicit_signature_type_args_inst(variant, explicit_type_args, type_param_inst)) {
        return &type_param_inst;
    }
    return nullptr;
}

static const QoreTypeParamInstantiation* get_runtime_display_type_param_inst(
        const AbstractQoreFunctionVariant* variant, const QoreListNode* args, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation& type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst) {
    if (qore_infer_signature_type_args_runtime(variant, args, receiver_type_info, &type_param_inst,
            explicit_type_param_inst)) {
        return &type_param_inst;
    }
    return explicit_type_param_inst && !explicit_type_param_inst->type_args.empty() ? explicit_type_param_inst : nullptr;
}

static const QoreTypeParamInstantiation* get_runtime_display_type_param_inst(
        const AbstractQoreFunctionVariant* variant, const type_vec_t& args, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation& type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst) {
    if (qore_infer_signature_type_args(variant, args, nullptr, receiver_type_info, &type_param_inst, nullptr,
            explicit_type_param_inst)) {
        return &type_param_inst;
    }
    return explicit_type_param_inst && !explicit_type_param_inst->type_args.empty() ? explicit_type_param_inst : nullptr;
}

static AbstractQoreFunctionVariant* doSingleVariantTypeException(const QoreProgramLocation* loc, int pi,
        const AbstractQoreFunctionVariant* variant, const char* class_name, const char* name,
        const AbstractFunctionSignature* sig, const QoreTypeInfo* proto, const QoreTypeInfo* arg,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst) {
    QoreStringNode* desc = new QoreStringNode("argument ");
    const name_vec_t& nv = sig->getParamNames();
    if (nv.size() > pi) {
        desc->sprintf("'%s' to '", nv[pi].c_str());
    } else {
        desc->sprintf("%d to '", pi + 1);
    }
    std::string target;
    add_variant_call_signature(target, variant, class_name, name, sig, receiver_type_info, type_param_inst, false);
    desc->sprintf("%s' expects %s, but call supplies %s", target.c_str(), QoreTypeInfo::getPath(proto),
        QoreTypeInfo::getPath(arg));
    qore_program_private::makeParseException(getProgram(), *loc, "PARSE-TYPE-ERROR", desc);
    return nullptr;
}

//! Raises a parse error for an argument that is a date of the other subtype than its parameter's (issue #5722)
/** The variant is chosen with such an argument matched as a date (see qore_variant_match_arg_type()); the variant
    chosen at parse time checks it then, as its parameter checks the value at run time.

    @param args the types of the arguments, in the order of the parameters

    @return -1 if a parse error was raised, 0 if not
*/
static int qore_check_date_subtype_args(const QoreProgramLocation* loc, const AbstractQoreFunctionVariant* variant,
        const char* class_name, const char* name, const type_vec_t& args, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_inst) {
    const AbstractFunctionSignature* sig = variant->getSignature();
    size_t num_params = sig->numParams();
    for (size_t pi = 0; pi < args.size() && pi < num_params; ++pi) {
        const QoreTypeInfo* param = sig->getParamTypeInfo(pi);
        if (QoreTypeInfo::isDateSubtypeMismatch(param, args[pi])) {
            doSingleVariantTypeException(loc, static_cast<int>(pi), variant, class_name, name, sig, param, args[pi],
                receiver_type_info, type_param_inst);
            return -1;
        }
    }
    return 0;
}

static void do_call_str(QoreString &desc, const QoreFunction* func, const type_vec_t& argTypeInfo,
        const type_vec_t* explicit_type_args = nullptr, const QoreTypeInfo* receiver_type_info = nullptr,
        bool use_path = false) {
    unsigned num_args = argTypeInfo.size();
    if (receiver_type_info) {
        std::string target;
        add_function_target_name(target, func, receiver_type_info, use_path);
        desc.concat(target.c_str());
        append_explicit_type_args(desc, explicit_type_args);
        desc.concat('(');
    } else {
        do_call_name(desc, func, explicit_type_args);
    }
    if (num_args) {
        for (unsigned i = 0; i < num_args; ++i) {
            desc.concat(QoreTypeInfo::getPath(argTypeInfo[i]));
            if (i != (num_args - 1))
                desc.concat(", ");
        }
    }
    desc.concat(')');
}

static void do_call_str(QoreString &desc, const QoreFunction* func, const QoreListNode* args,
        const QoreTypeInfo* receiver_type_info = nullptr, bool use_path = false) {
    if (receiver_type_info) {
        std::string target;
        add_function_target_name(target, func, receiver_type_info, use_path);
        desc.concat(target.c_str());
        desc.concat('(');
    } else {
        do_call_name(desc, func);
    }
    add_args(desc, args);
    desc.concat(')');
}

// the call with the names of its arguments and the types of their values
static void do_named_runtime_call_str(QoreString& desc, const QoreFunction* func, const QoreListNode* args,
        const name_vec_t& names, const QoreTypeInfo* receiver_type_info = nullptr, bool use_path = false) {
    if (receiver_type_info) {
        std::string target;
        add_function_target_name(target, func, receiver_type_info, use_path);
        desc.concat(target.c_str());
        desc.concat('(');
    } else {
        do_call_name(desc, func);
    }
    size_t nargs = args ? args->size() : 0;
    for (size_t i = 0; i < nargs; ++i) {
        if (i < names.size() && !names[i].empty()) {
            desc.sprintf("%s: ", names[i].c_str());
        }
        QoreString scratch;
        desc.concat(args->retrieveEntry(i).getFullTypeName(true, scratch));
        if (i != (nargs - 1)) {
            desc.concat(", ");
        }
    }
    desc.concat(')');
}

static void do_named_call_str(QoreString &desc, const QoreFunction* func, const type_vec_t& argTypeInfo,
        const name_vec_t& argNames, const type_vec_t* explicit_type_args = nullptr,
        const QoreTypeInfo* receiver_type_info = nullptr, bool use_path = false) {
    unsigned num_args = argTypeInfo.size();
    if (receiver_type_info) {
        std::string target;
        add_function_target_name(target, func, receiver_type_info, use_path);
        desc.concat(target.c_str());
        append_explicit_type_args(desc, explicit_type_args);
        desc.concat('(');
    } else {
        do_call_name(desc, func, explicit_type_args);
    }
    if (num_args) {
        for (unsigned i = 0; i < num_args; ++i) {
            if (i < argNames.size() && !argNames[i].empty()) {
                desc.sprintf("%s: ", argNames[i].c_str());
            }
            desc.concat(QoreTypeInfo::getPath(argTypeInfo[i]));
            if (i != (num_args - 1)) {
                desc.concat(", ");
            }
        }
    }
    desc.concat(')');
}

static void add_unknown_named_args(QoreStringNode* desc, const name_vec_t& argNames,
        const name_vec_t& accessibleParamNames) {
    name_vec_t unknownNames;
    for (const auto& argName : argNames) {
        if (argName.empty()) {
            continue;
        }
        if (std::find(accessibleParamNames.begin(), accessibleParamNames.end(), argName)
                != accessibleParamNames.end()) {
            continue;
        }
        if (std::find(unknownNames.begin(), unknownNames.end(), argName) == unknownNames.end()) {
            unknownNames.push_back(argName);
        }
    }
    if (unknownNames.empty()) {
        return;
    }

    desc->concat(unknownNames.size() == 1 ? "named argument " : "named arguments ");
    for (size_t i = 0; i < unknownNames.size(); ++i) {
        desc->sprintf("'%s'", unknownNames[i].c_str());
        if (i + 2 < unknownNames.size()) {
            desc->concat(", ");
        } else if (i + 1 < unknownNames.size()) {
            desc->concat(" and ");
        }
    }
    desc->concat(unknownNames.size() == 1
        ? " does not match any accessible parameter; "
        : " do not match any accessible parameter; ");

    if (!accessibleParamNames.empty()) {
        desc->concat("accessible named parameters are ");
        for (size_t i = 0; i < accessibleParamNames.size(); ++i) {
            desc->sprintf("'%s'", accessibleParamNames[i].c_str());
            if (i + 2 < accessibleParamNames.size()) {
                desc->concat(", ");
            } else if (i + 1 < accessibleParamNames.size()) {
                desc->concat(" and ");
            }
        }
        desc->concat("; ");
    }
}

static int warn_excess_args(const QoreProgramLocation* loc, const QoreFunction* func, const type_vec_t& argTypeInfo,
        const AbstractQoreFunctionVariant* variant, AbstractFunctionSignature* sig,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst) {
    unsigned nargs = argTypeInfo.size();
    unsigned nparams = sig->numParams();

    QoreStringNode* desc = new QoreStringNode("call to ");
    desc->concat(func->className() ? "method " : "function ");
    add_variant_call_signature(*desc, variant, func->className(), func->getName(), sig, receiver_type_info,
        type_param_inst, false);
    desc->concat(" made as ");
    do_call_str(*desc, func, argTypeInfo, nullptr, receiver_type_info);
    unsigned diff = nargs - nparams;
    desc->sprintf(" (with %d excess argument%s)", diff, diff == 1 ? "" : "s");
    // raise warning if require-types is not set
    //if (getProgram()->getParseOptions() & (PO_REQUIRE_TYPES | PO_STRICT_ARGS)) {
    if (parse_get_parse_options() & (PO_REQUIRE_TYPES | PO_STRICT_ARGS)) {
        desc->concat("; this is an error when PO_REQUIRE_TYPES or PO_STRICT_ARGS is set");
        qore_program_private::makeParseException(getProgram(), *loc, "CALL-WITH-TYPE-ERRORS", desc);
        return -1;
    }

    // raise warning
    desc->concat("; excess arguments will be ignored; to disable this warning, use " \
        "'%%disable-warning excess-args' in your code");
    qore_program_private::makeParseWarning(getProgram(), *loc, QP_WARN_EXCESS_ARGS, "EXCESS-ARGS", desc);
    return 0;
}

static int check_extra_args(AbstractFunctionSignature* sig, const type_vec_t& argTypeInfo) {
    // either extra arguments are ignored (strict_args is false) or preclude the match
    // see if any of the extra arguments have a type
    for (unsigned pi = sig->numParams(); pi < argTypeInfo.size(); ++pi) {
        const QoreTypeInfo* a = argTypeInfo[pi];
        if (!QoreTypeInfo::parseAcceptsReturns(a, NT_NOTHING))
            return -1;
    }
    return 0;
}

struct NamedArgCandidateBinding {
    type_vec_t arg_types;
    std::vector<bool> supplied;
    std::vector<size_t> source_to_param;
    size_t result_size = 0;
    int omitted_defaultable = 0;
};

enum class NamedArgBindFailureReason {
    None,
    PositionalAfterNamed,
    UnknownName,
    OverwritesPositional,
    Duplicate,
};

struct NamedArgBindFailure {
    NamedArgBindFailureReason reason = NamedArgBindFailureReason::None;
    std::string name;
};

static int find_named_param(const AbstractFunctionSignature* sig, const std::string& name) {
    for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
        const char* pname = sig->getName(pi);
        if (pname && name == pname) {
            return pi;
        }
    }
    return -1;
}

static bool param_is_defaultable_or_optional(const AbstractFunctionSignature* sig, unsigned pi) {
    if (sig->hasDefaultArg(pi)) {
        return true;
    }
    return QoreTypeInfo::parseAcceptsReturns(sig->getParamTypeInfo(pi), NT_NOTHING) != QTI_NOT_EQUAL;
}

static bool bind_named_call_args(const AbstractFunctionSignature* sig, const type_vec_t& source_types,
        const name_vec_t& names, NamedArgCandidateBinding& binding, NamedArgBindFailure& failure) {
    assert(source_types.size() == names.size());
    binding.arg_types.clear();
    binding.supplied.assign(sig->numParams(), false);
    binding.source_to_param.assign(source_types.size(), 0);
    binding.result_size = 0;
    binding.omitted_defaultable = 0;
    failure = NamedArgBindFailure();

    bool seen_named = false;
    size_t positional = 0;
    for (size_t i = 0; i < source_types.size(); ++i) {
        size_t target;
        if (names[i].empty()) {
            if (seen_named) {
                failure.reason = NamedArgBindFailureReason::PositionalAfterNamed;
                return false;
            }
            target = positional++;
        } else {
            seen_named = true;
            int pi = find_named_param(sig, names[i]);
            if (pi < 0) {
                failure.reason = NamedArgBindFailureReason::UnknownName;
                failure.name = names[i];
                return false;
            }
            target = static_cast<size_t>(pi);
            if (target < positional) {
                failure.reason = NamedArgBindFailureReason::OverwritesPositional;
                failure.name = names[i];
                return false;
            }
            if (binding.supplied[target]) {
                failure.reason = NamedArgBindFailureReason::Duplicate;
                failure.name = names[i];
                return false;
            }
        }

        if (binding.arg_types.size() <= target) {
            binding.arg_types.resize(target + 1, nullptr);
        }
        binding.arg_types[target] = source_types[i];
        binding.source_to_param[i] = target;
        binding.result_size = std::max(binding.result_size, target + 1);
        if (target < binding.supplied.size()) {
            binding.supplied[target] = true;
        }
    }

    for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
        if (!binding.supplied[pi] && param_is_defaultable_or_optional(sig, pi)) {
            ++binding.omitted_defaultable;
        }
    }
    return true;
}

// the parameter positions of the arguments of a call with positional arguments: none are recorded, as each argument
// is at its own position
struct qore_no_named_positions {
    DLLLOCAL bool operator!=(const qore_no_named_positions&) const {
        return false;
    }
};

// true if an argument of a named call is bound to the parameter position
static bool qore_named_position_filled(const std::vector<size_t>& source_to_param, size_t pi) {
    for (size_t p : source_to_param) {
        if (p == pi) {
            return true;
        }
    }
    return false;
}

// true if the signature has a parameter for each of the arguments and each of them only accepts no value
static bool qore_signature_takes_only_nothing(const AbstractFunctionSignature* sig, size_t nargs) {
    if (!nargs || sig->numParams() < nargs) {
        return false;
    }
    for (size_t p = 0; p < nargs; ++p) {
        if (sig->getParamTypeInfo(p) != nothingTypeInfo) {
            return false;
        }
    }
    return true;
}

// binds the arguments of a named call, given in source order with their names ("" for a positional argument), to the
// parameters of the signature by name; returns 0 and the arguments at the positions of the parameters that they are
// bound to (a position without an argument has no value), or -1 if the names cannot be bound to the signature
static int qore_bind_runtime_named_args(const AbstractFunctionSignature* sig, const name_vec_t& names,
        const QoreListNode* args, ReferenceHolder<QoreListNode>& bound_args, std::vector<size_t>& source_to_param) {
    size_t nargs = args ? args->size() : 0;
    // the call has one name for each argument, also when an argument is NOTHING; a call read from an AOT binary is
    // not trusted
    if (nargs != names.size()) {
        return -1;
    }
    // the rules of bind_named_call_args(): positional arguments first, each named argument to the parameter with
    // its name after them, at most once
    size_t num_params = sig->numParams();
    std::vector<bool> supplied(std::max(num_params, nargs), false);
    // the list is held by the caller's holder, which releases it also when the names cannot be bound
    bound_args = new QoreListNode(autoTypeInfo);
    qore_list_private* bound = qore_list_private::get(**bound_args);
    // each argument is bound to a parameter or to a position before the end of the arguments: the storage is
    // allocated once, before any reference is taken
    if (!supplied.empty()) {
        bound->reserve(supplied.size());
    }
    source_to_param.resize(nargs);
    size_t positional = 0;
    bool seen_named = false;
    for (size_t i = 0; i < nargs; ++i) {
        size_t target;
        if (names[i].empty()) {
            if (seen_named) {
                return -1;
            }
            target = positional++;
        } else {
            seen_named = true;
            int pi = find_named_param(sig, names[i]);
            if (pi < 0 || static_cast<size_t>(pi) < positional) {
                return -1;
            }
            target = static_cast<size_t>(pi);
        }
        if (target >= supplied.size()) {
            supplied.resize(target + 1, false);
        }
        if (supplied[target]) {
            return -1;
        }
        supplied[target] = true;
        source_to_param[i] = target;
        // the slot is made before the reference of the argument is taken: a growth of the list that failed with
        // std::bad_alloc after the reference was taken lost it (qore#7466, qore#8009)
        bound->getEntryReference(target);
        bound->initEntry(target, args->retrieveEntry(i).refSelf());
    }
    return 0;
}

static bool qore_bind_class_type_param(const QoreClass* cls, const QoreTypeParameterTypeInfo* tpi,
        const QoreTypeInfo* actual, type_vec_t& bindings) {
    if (!qore_class_private::sameDeclaration(tpi->getOwnerClass(), cls)) {
        return true;
    }
    if (!actual || !QoreTypeInfo::hasType(actual) || actual == nothingTypeInfo) {
        return true;
    }

    size_t index = tpi->getIndex();
    if (index >= bindings.size()) {
        return false;
    }

    if (tpi->isOrNothing() && !qore_get_type_parameter_type_info(actual)
            && !QoreTypeInfo::parseAcceptsReturns(actual, NT_NOTHING)) {
        return false;
    }

    if (bindings[index]) {
        return qore_method_type_args_compatible(bindings[index], actual);
    }

    bindings[index] = actual;
    return true;
}

static bool qore_infer_class_type_args_from_type(const QoreClass* cls, const QoreTypeInfo* formal,
        const QoreTypeInfo* actual, type_vec_t& bindings);

static bool qore_infer_class_type_args_from_vec(const QoreClass* cls, const type_vec_t& formal,
        const type_vec_t& actual, type_vec_t& bindings) {
    if (formal.size() != actual.size()) {
        return false;
    }
    for (size_t i = 0, e = formal.size(); i < e; ++i) {
        if (!qore_infer_class_type_args_from_type(cls, formal[i], actual[i], bindings)) {
            return false;
        }
    }
    return true;
}

static bool qore_infer_class_type_args_from_type(const QoreClass* cls, const QoreTypeInfo* formal,
        const QoreTypeInfo* actual, type_vec_t& bindings) {
    if (!formal || !actual) {
        return true;
    }

    if (const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(formal)) {
        return qore_bind_class_type_param(cls, tpi, actual, bindings);
    }

    if (!QoreTypeInfo::hasType(formal) || !QoreTypeInfo::hasType(actual)) {
        return true;
    }

    const QoreParameterizedClassTypeInfo* formal_pc = QoreTypeInfo::getParameterizedClassType(formal);
    if (formal_pc) {
        const QoreParameterizedClassTypeInfo* actual_pc = QoreTypeInfo::getParameterizedClassType(actual);
        if (!actual_pc || formal_pc->getBaseClass() != actual_pc->getBaseClass()
                || formal_pc->isOrNothing() != actual_pc->isOrNothing()) {
            return true;
        }
        return qore_infer_class_type_args_from_vec(cls, formal_pc->getTypeArgs(), actual_pc->getTypeArgs(),
            bindings);
    }

    const TypedHashDecl* formal_hd = QoreTypeInfo::getTypedHash(formal);
    if (formal_hd) {
        const TypedHashDecl* actual_hd = QoreTypeInfo::getTypedHash(actual);
        if (!actual_hd) {
            return true;
        }
        const typed_hash_decl_private* formal_hp = typed_hash_decl_private::get(*formal_hd);
        const typed_hash_decl_private* actual_hp = typed_hash_decl_private::get(*actual_hd);
        if (!formal_hp->isParameterizedHashDecl() || !actual_hp->isParameterizedHashDecl()) {
            return true;
        }
        const TypedHashDecl* formal_base = formal_hp->getParameterizedBase();
        const TypedHashDecl* actual_base = actual_hp->getParameterizedBase();
        if (!formal_base || !actual_base || !formal_base->equal(actual_base)) {
            return true;
        }
        return qore_infer_class_type_args_from_vec(cls, formal_hp->getTypeArgs(), actual_hp->getTypeArgs(),
            bindings);
    }

    const QoreComplexCodeTypeInfo* formal_code = QoreTypeInfo::getComplexCodeType(formal);
    if (formal_code) {
        const QoreComplexCodeTypeInfo* actual_code = QoreTypeInfo::getComplexCodeType(actual);
        if (!actual_code || formal_code->hasVarArgs() != actual_code->hasVarArgs()
                || formal_code->isOrNothing() != actual_code->isOrNothing()) {
            return true;
        }
        return qore_infer_class_type_args_from_type(cls, formal_code->getReturnType(),
                actual_code->getReturnType(), bindings)
            && qore_infer_class_type_args_from_vec(cls, formal_code->getParamTypes(),
                actual_code->getParamTypes(), bindings);
    }

    const QoreTypeInfo* formal_subtype = QoreTypeInfo::getReturnComplexHashOrNothing(formal);
    const QoreTypeInfo* actual_subtype = QoreTypeInfo::getReturnComplexHashOrNothing(actual);
    if (formal_subtype) {
        return actual_subtype
            ? qore_infer_class_type_args_from_type(cls, formal_subtype, actual_subtype, bindings)
            : true;
    }

    formal_subtype = QoreTypeInfo::getReturnComplexListOrNothing(formal);
    actual_subtype = QoreTypeInfo::getReturnComplexListOrNothing(actual);
    if (formal_subtype) {
        return actual_subtype
            ? qore_infer_class_type_args_from_type(cls, formal_subtype, actual_subtype, bindings)
            : true;
    }

    formal_subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(formal);
    actual_subtype = QoreTypeInfo::getReturnComplexReferenceOrNothing(actual);
    if (formal_subtype) {
        return actual_subtype
            ? qore_infer_class_type_args_from_type(cls, formal_subtype, actual_subtype, bindings)
            : true;
    }

    return true;
}

static const QoreTypeInfo* qore_resolve_class_type_param_type(const QoreProgramLocation* loc, const QoreClass* cls,
        size_t index, const char* type_str, const char* kind, int& err) {
    if (!type_str || !*type_str) {
        return nullptr;
    }
    std::unique_ptr<QoreParseTypeInfo> pti(qore_parse_type_string_to_pti(type_str));
    if (!pti) {
        parseException(*loc, "PARSE-TYPE-ERROR", "cannot parse %s type '%s' for generic class '%s' type "
            "parameter '%s'", kind, type_str, cls->getName(), cls->getTypeParameterName(index));
        err = -1;
        return nullptr;
    }
    return QoreParseTypeInfo::resolveAny(pti.get(), loc, err);
}

static bool qore_class_type_arg_satisfies_bound(const QoreTypeInfo* bound, const QoreTypeInfo* arg) {
    if (!bound || !arg || arg == autoTypeInfo) {
        return true;
    }
    bool may_not_match = false;
    bool may_need_filter = false;
    qore_type_result_e max_result = QTI_NOT_EQUAL;
    qore_type_result_e rc = QoreTypeInfo::parseAccepts(bound, arg, may_not_match, may_need_filter, max_result, true);
    return rc != QTI_NOT_EQUAL && !may_not_match;
}

static bool qore_finalize_class_type_args(const QoreProgramLocation* loc, const QoreClass* cls, type_vec_t& bindings,
        int& err, bool emit_errors, const char* call_desc) {
    bindings.resize(cls->getTypeParameterCount(), nullptr);
    for (size_t i = 0, e = cls->getTypeParameterCount(); i < e; ++i) {
        if (!bindings[i]) {
            // the default resolved where the class is declared, once it is initialized (qore#6285)
            bindings[i] = qore_class_private::get(*cls)->getTypeParamDefaultTypeInfo(i);
        }
        if (!bindings[i]) {
            const char* default_type = cls->getTypeParameterDefaultType(i);
            if (default_type) {
                bindings[i] = qore_resolve_class_type_param_type(loc, cls, i, default_type, "default", err);
                if (err) {
                    return false;
                }
            }
        }
        if (!bindings[i]) {
            if (emit_errors) {
                parseException(*loc, "PARSE-TYPE-ERROR", "cannot infer type argument '%s' for generic class '%s' in "
                    "%s; use '%s<...>' with explicit type arguments", cls->getTypeParameterName(i), cls->getName(),
                    call_desc ? call_desc : "generic class call", cls->getName());
                err = -1;
            }
            return false;
        }

        const char* bound_type = cls->getTypeParameterBoundType(i);
        if (!bound_type) {
            continue;
        }
        const QoreTypeInfo* bound = qore_resolve_class_type_param_type(loc, cls, i, bound_type, "bound", err);
        if (err) {
            return false;
        }
        if (!qore_class_type_arg_satisfies_bound(bound, bindings[i])) {
            if (emit_errors) {
                parseException(*loc, "PARSE-TYPE-ERROR", "type argument '%s' inferred for generic class '%s' type "
                    "parameter '%s' in %s does not satisfy bound '%s'", QoreTypeInfo::getName(bindings[i]),
                    cls->getName(), cls->getTypeParameterName(i), call_desc ? call_desc : "generic class call",
                    QoreTypeInfo::getName(bound));
                err = -1;
            }
            return false;
        }
    }
    return true;
}

static const QoreTypeInfo* qore_get_class_receiver_from_expected(const QoreClass* cls,
        const QoreTypeInfo* expected_type_info) {
    const QoreParameterizedClassTypeInfo* expected = QoreTypeInfo::getParameterizedClassType(expected_type_info);
    if (!expected || expected->getBaseClass() != cls || qore_type_contains_wildcard(expected)) {
        return nullptr;
    }
    return cls->getTypeInfo(expected->getTypeArgs());
}

struct ClassReceiverInferenceResult {
    const QoreTypeInfo* type_info = nullptr;
    int score = -1;
    int max_score = -1;
    int nperfect = -1;
    int quality = -1;
    int score_len = -1;
    bool ambiguous = false;
};

//! Returns the argument type with which a variant is chosen at parse time (issue #5722)
/** A date of the other subtype than the parameter's (date<absolute> or date<relative>) is matched as a date: the
    variant is chosen as at run time, where a date of either subtype matches a parameter of either subtype and the
    parameter then checks the value; the variant chosen checks the subtype (see qore_check_date_subtype_args()).
*/
static const QoreTypeInfo* qore_variant_match_arg_type(const QoreTypeInfo* param, const QoreTypeInfo* arg) {
    return QoreTypeInfo::isDateSubtypeMismatch(param, arg) ? QoreTypeInfo::getRuntimeValueType(arg) : arg;
}

//! Returns true if \a ti can directly hold an auto-hash (hash<auto>, *hash<auto>, hash<auto!>, *hash<auto!>, or a
//! union containing one) that can hold a typed hash (hashdecl) value at run time (qore#10455)
static bool qore_is_auto_hash_type(const QoreTypeInfo* ti) {
    if (!ti) {
        return false;
    }
    if (ti == autoHashTypeInfo || ti == autoHashOrNothingTypeInfo
            || ti == autoNoNarrowHashTypeInfo || ti == autoNoNarrowHashOrNothingTypeInfo) {
        return true;
    }
    if (const QoreUnionTypeInfo* u = QoreTypeInfo::getUnionType(ti)) {
        for (const QoreTypeInfo* m : u->getMemberTypes()) {
            if (qore_is_auto_hash_type(m)) {
                return true;
            }
        }
    }
    return false;
}

//! Returns true if \a ti is or contains an auto-hash type directly, in a union, or inside a complex list/hash
//! (qore#10455)
static bool qore_type_contains_auto_hash(const QoreTypeInfo* ti) {
    if (!ti) {
        return false;
    }
    if (qore_is_auto_hash_type(ti)) {
        return true;
    }
    if (const QoreUnionTypeInfo* u = QoreTypeInfo::getUnionType(ti)) {
        for (const QoreTypeInfo* m : u->getMemberTypes()) {
            if (qore_type_contains_auto_hash(m)) {
                return true;
            }
        }
        return false;
    }
    const QoreTypeInfo* elem = QoreTypeInfo::getReturnComplexListOrNothing(ti);
    if (!elem) {
        elem = QoreTypeInfo::getReturnComplexSoftListOrNothing(ti);
    }
    if (!elem) {
        elem = QoreTypeInfo::getReturnComplexHashOrNothing(ti);
    }
    return elem && elem != autoTypeInfo && qore_type_contains_auto_hash(elem);
}

//! Returns true if \a ti is a hashdecl type (hash<HD>, *hash<HD>), a softlist of one, which takes a single value as a
//! list with one element, or a union containing one of these (qore#10455)
static bool qore_param_has_hashdecl(const QoreTypeInfo* ti) {
    if (!ti) {
        return false;
    }
    if (QoreTypeInfo::getTypedHash(ti)) {
        return true;
    }
    if (const QoreUnionTypeInfo* u = QoreTypeInfo::getUnionType(ti)) {
        for (const QoreTypeInfo* m : u->getMemberTypes()) {
            if (qore_param_has_hashdecl(m)) {
                return true;
            }
        }
    }
    if (const QoreTypeInfo* elem = QoreTypeInfo::getReturnComplexSoftListOrNothing(ti)) {
        return qore_param_has_hashdecl(elem);
    }
    return false;
}

//! Returns true if a runtime value of \a arg can match \a param because an auto-hash (directly, in a union, or inside
//! matching list/hash containers) holds a hashdecl at run time (qore#10455)
static bool qore_auto_hash_may_match_hashdecl(const QoreTypeInfo* param, const QoreTypeInfo* arg) {
    if (!param || !arg) {
        return false;
    }
    if (qore_is_auto_hash_type(arg) && qore_param_has_hashdecl(param)) {
        return true;
    }
    if (const QoreUnionTypeInfo* pu = QoreTypeInfo::getUnionType(param)) {
        for (const QoreTypeInfo* pm : pu->getMemberTypes()) {
            if (qore_auto_hash_may_match_hashdecl(pm, arg)) {
                return true;
            }
        }
        return false;
    }
    if (const QoreUnionTypeInfo* au = QoreTypeInfo::getUnionType(arg)) {
        for (const QoreTypeInfo* am : au->getMemberTypes()) {
            if (qore_auto_hash_may_match_hashdecl(param, am)) {
                return true;
            }
        }
        return false;
    }
    const QoreTypeInfo* pe = QoreTypeInfo::getReturnComplexListOrNothing(param);
    if (!pe) {
        pe = QoreTypeInfo::getReturnComplexSoftListOrNothing(param);
    }
    const QoreTypeInfo* ae = QoreTypeInfo::getReturnComplexListOrNothing(arg);
    if (!ae) {
        ae = QoreTypeInfo::getReturnComplexSoftListOrNothing(arg);
    }
    if (pe && ae && pe != autoTypeInfo && ae != autoTypeInfo) {
        return qore_auto_hash_may_match_hashdecl(pe, ae);
    }
    pe = QoreTypeInfo::getReturnComplexHashOrNothing(param);
    ae = QoreTypeInfo::getReturnComplexHashOrNothing(arg);
    if (pe && ae && pe != autoTypeInfo && ae != autoTypeInfo) {
        return qore_auto_hash_may_match_hashdecl(pe, ae);
    }
    return false;
}

//! Returns the argument type used to test whether a variant parameter \a param can match a runtime value of \a arg
//! (qore#10455): a hash<auto> / *hash<auto> / union<hash<auto>, ...> argument (or a container of one) can hold a
//! hashdecl at run time, even when parseAccepts(param, arg) is QTI_NOT_EQUAL.
static const QoreTypeInfo* qore_runtime_possible_arg_type(const QoreTypeInfo* param, const QoreTypeInfo* arg) {
    arg = qore_variant_match_arg_type(param, arg);
    if (!arg || !qore_auto_hash_may_match_hashdecl(param, arg)) {
        return arg;
    }
    if (QoreTypeInfo::parseAccepts(param, arg) != QTI_NOT_EQUAL) {
        return arg;
    }
    bool or_nothing = QoreTypeInfo::parseReturns(arg, NT_NOTHING) != QTI_NOT_EQUAL;
    if (qore_is_auto_hash_type(arg) && qore_param_has_hashdecl(param)) {
        return or_nothing ? hashOrNothingTypeInfo : hashTypeInfo;
    }
    if (QoreTypeInfo::parseReturns(arg, NT_LIST) != QTI_NOT_EQUAL
            && QoreTypeInfo::parseAcceptsReturns(param, NT_LIST)) {
        return or_nothing ? listOrNothingTypeInfo : listTypeInfo;
    }
    if (QoreTypeInfo::parseReturns(arg, NT_HASH) != QTI_NOT_EQUAL
            && QoreTypeInfo::parseAcceptsReturns(param, NT_HASH)) {
        return or_nothing ? hashOrNothingTypeInfo : hashTypeInfo;
    }
    return arg;
}

static bool qore_score_class_receiver_inference_candidate(const AbstractQoreFunctionVariant* variant,
        const type_vec_t& arg_types, const std::vector<bool>* supplied, const QoreTypeInfo* receiver_type_info,
        const type_vec_t* explicit_type_args, bool keep_plain, int& score, int& max_score, int& nperfect,
        int& quality, int& score_len) {
    QoreTypeParamInstantiation method_inst;
    // a bound that is checked when the call runs keeps the variant here (issue #6155)
    bool bound_deferred = false;
    if (!qore_parse_infer_candidate_type_args(variant, arg_types, supplied, receiver_type_info, &method_inst,
            explicit_type_args, keep_plain, bound_deferred)) {
        return false;
    }

    AbstractFunctionSignature* sig = variant->getSignature();
    score = 0;
    max_score = 0;
    nperfect = 0;
    quality = 0;
    score_len = sig->numParams();
    bool needs_type_param_substitution = sig->needsTypeParameterSubstitution();

    for (unsigned pi = 0, e = sig->numParams(); pi < e; ++pi) {
        bool pos_supplied = supplied ? (pi < supplied->size() && (*supplied)[pi]) : (pi < arg_types.size());
        const QoreTypeInfo* actual = pos_supplied && pi < arg_types.size() ? arg_types[pi] : nullptr;
        bool pos_has_arg = pos_supplied && QoreTypeInfo::hasType(actual);
        const QoreTypeInfo* formal = needs_type_param_substitution
            ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver_type_info, &method_inst)
            : sig->getParamTypeInfo(pi);

        qore_type_result_e rc = QTI_UNASSIGNED;
        qore_type_result_e max_rc = QTI_UNASSIGNED;
        int param_quality = 0;
        bool param_container_rank = false;
        // an omitted parameter takes its default or NOTHING whatever its declared type, including auto and
        // untyped parameters
        if (!pos_supplied) {
            if (sig->hasDefaultArg(pi)) {
                rc = max_rc = QTI_IGNORE;
            } else {
                actual = nothingTypeInfo;
            }
        } else if (QoreTypeInfo::hasType(formal)) {
            if (sig->hasDefaultArg(pi)
                    && (QoreTypeInfo::isType(actual, NT_NOTHING)
                        || (QoreTypeInfo::isType(actual, NT_NULL)
                            && qore_is_non_optional_soft_type(formal)))) {
                rc = max_rc = QTI_IDENT;
                param_quality = QTI_IDENT;
            } else if (!pos_has_arg) {
                return false;
            }
        }

        if (rc == QTI_UNASSIGNED) {
            bool may_not_match = false;
            bool may_need_filter = false;
            rc = QoreTypeInfo::parseAcceptsCallArg(formal, qore_variant_match_arg_type(formal, actual),
                may_not_match, may_need_filter, max_rc, param_quality, param_container_rank, true);
            if (may_not_match) {
                return false;
            }
            if (rc == QTI_IDENT || max_rc == QTI_IDENT) {
                ++nperfect;
            }
        }

        if (rc == QTI_NOT_EQUAL) {
            qore_note_refused_type(formal);
            return false;
        }
        if (rc != QTI_IGNORE && pos_has_arg) {
            score += rc;
            quality += param_quality;
            // parseAcceptsCallArg() returns a max_rc that is at least rc, so it only has to be set when unassigned
            assert(max_rc == QTI_UNASSIGNED || max_rc >= rc);
            if (max_rc == QTI_UNASSIGNED) {
                max_rc = rc;
            }
            max_score += max_rc;
        }
    }
    return true;
}

const QoreTypeInfo* QoreFunction::parseInferClassReceiverTypeInfo(const QoreProgramLocation* loc,
        const type_vec_t& argTypeInfo, const name_vec_t* argNames, const qore_class_private* class_ctx,
        int& err, const QoreTypeInfo* expected_type_info, bool infer_from_args,
        const type_vec_t* explicit_type_args, const char* call_desc) const {
    const QoreClass* cls = getClass();
    if (!cls || !cls->hasTypeParameters()) {
        return nullptr;
    }

    if (infer_from_args && qore_class_private::get(*cls)->rawConstructionDefaultsToAuto()) {
        type_vec_t args(cls->getTypeParameterCount(), autoTypeInfo);
        return cls->getTypeInfo(args);
    }

    if (const QoreTypeInfo* expected_receiver = qore_get_class_receiver_from_expected(cls, expected_type_info)) {
        return expected_receiver;
    }

    if (!infer_from_args) {
        return nullptr;
    }

    // as in parseFindVariant(): variants without type parameters are candidates of a call with explicit type arguments
    // that a generic variant takes (issue #6152); the receiver type is what is inferred here, so a bound that names
    // the class's type parameters is checked when the call runs (issue #6155)
    const bool keep_plain = explicit_type_args && !explicit_type_args->empty()
        && parseHasExplicitTypeArgsVariant(class_ctx, explicit_type_args, nullptr);
    const unsigned refusals = qore_get_type_refusals();
    ClassReceiverInferenceResult best;
    bool saw_failed_bindings = false;
    type_vec_t failed_bindings;
    QoreFunction* aqf = nullptr;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    QoreParseOptions po = parse_get_parse_options();

    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }

        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                continue;
            }

            AbstractFunctionSignature* sig = (*i)->getSignature();
            int64 vflags = (*i)->getFlags();
            bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }

            bool uses_extra_args = (*i)->hasVarargs();
            if ((sig->numParams() < argTypeInfo.size()) && !uses_extra_args && strict_args
                    && check_extra_args(sig, argTypeInfo)) {
                continue;
            }

            NamedArgCandidateBinding named_binding;
            const type_vec_t* candidate_arg_types = &argTypeInfo;
            const std::vector<bool>* supplied = nullptr;
            if (argNames) {
                NamedArgBindFailure bind_failure;
                if (!bind_named_call_args(sig, argTypeInfo, *argNames, named_binding, bind_failure)) {
                    continue;
                }
                candidate_arg_types = &named_binding.arg_types;
                supplied = &named_binding.supplied;
            }

            type_vec_t bindings(cls->getTypeParameterCount(), nullptr);
            for (unsigned pi = 0, pe = sig->numParams(); pi < pe; ++pi) {
                bool pos_supplied = supplied ? (pi < supplied->size() && (*supplied)[pi])
                    : (pi < candidate_arg_types->size());
                if (!pos_supplied || pi >= candidate_arg_types->size()) {
                    continue;
                }
                const QoreTypeInfo* actual = (*candidate_arg_types)[pi];
                if (!actual || !QoreTypeInfo::hasType(actual)) {
                    continue;
                }
                if (!qore_infer_class_type_args_from_type(cls, sig->getParamTypeInfo(pi), actual, bindings)) {
                    bindings.clear();
                    break;
                }
            }
            if (bindings.empty()) {
                continue;
            }
            bool has_inferred_binding = false;
            for (const QoreTypeInfo* binding : bindings) {
                if (binding) {
                    has_inferred_binding = true;
                    break;
                }
            }
            if (!qore_finalize_class_type_args(loc, cls, bindings, err, false, call_desc)) {
                if (err) {
                    return nullptr;
                }
                if (has_inferred_binding) {
                    saw_failed_bindings = true;
                    failed_bindings = bindings;
                }
                continue;
            }

            const QoreTypeInfo* receiver_type_info = cls->getTypeInfo(bindings);
            int candidate_score;
            int candidate_max_score;
            int candidate_nperfect;
            int candidate_quality;
            int candidate_score_len;
            if (!qore_score_class_receiver_inference_candidate(*i, *candidate_arg_types, supplied,
                    receiver_type_info, explicit_type_args, keep_plain, candidate_score, candidate_max_score,
                    candidate_nperfect, candidate_quality, candidate_score_len)) {
                continue;
            }

            bool better = candidate_max_score > best.max_score
                || (candidate_max_score == best.max_score
                    && (candidate_nperfect > best.nperfect
                        || (candidate_nperfect == best.nperfect
                            && (candidate_quality > best.quality
                                || (candidate_quality == best.quality
                                    && (best.score_len == -1 || candidate_score_len < best.score_len))))));
            bool tied = candidate_max_score == best.max_score && candidate_nperfect == best.nperfect
                && candidate_quality == best.quality && candidate_score_len == best.score_len;
            if (better) {
                best.type_info = receiver_type_info;
                best.score = candidate_score;
                best.max_score = candidate_max_score;
                best.nperfect = candidate_nperfect;
                best.quality = candidate_quality;
                best.score_len = candidate_score_len;
                best.ambiguous = false;
            } else if (tied && best.type_info && !QoreTypeInfo::equal(best.type_info, receiver_type_info)) {
                best.ambiguous = true;
            }
        }

        if (best.type_info) {
            break;
        }
    }

    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        parseException(*loc, "PARSE-TYPE-ERROR", "the type arguments of %s for generic class '%s' cannot be inferred, "
            "as one of its types could not be made; use '%s<...>' with explicit type arguments",
            call_desc ? call_desc : "generic class call", cls->getName(), cls->getName());
        err = -1;
        return nullptr;
    }

    if (best.ambiguous) {
        parseException(*loc, "PARSE-TYPE-ERROR", "%s for generic class '%s' has ambiguous inferred type arguments; "
            "use '%s<...>' with explicit type arguments", call_desc ? call_desc : "generic class call",
            cls->getName(), cls->getName());
        err = -1;
        return nullptr;
    }

    if (!best.type_info && saw_failed_bindings) {
        qore_finalize_class_type_args(loc, cls, failed_bindings, err, true, call_desc);
        return nullptr;
    }

    return best.type_info;
}

//! raises the exception for a run-time choice between the variants of a function that met a type that was refused
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void qore_raise_variant_type_refusal(ExceptionSink* xsink,
        const QoreFunction* func) {
    std::string name;
    if (const char* cls = func->className()) {
        name = std::string(cls) + "::";
    }
    name += func->getName();
    qore_raise_type_refusal_error(xsink, "choose a variant of", name.c_str());
}

const QoreTypeInfo* QoreFunction::runtimeInferClassReceiverTypeInfo(const QoreListNode* args,
        ExceptionSink* xsink, const QoreTypeInfo* bound) const {
    const QoreClass* cls = getClass();
    if (!cls || !cls->hasTypeParameters()) {
        return nullptr;
    }
    const qore_class_private* cp = qore_class_private::get(*cls);
    size_t count = cls->getTypeParameterCount();
    if (cp->rawConstructionDefaultsToAuto()) {
        type_vec_t raw_args(count, autoTypeInfo);
        return cls->getTypeInfo(raw_args);
    }

    const unsigned refusals = qore_get_type_refusals();
    size_t nargs = args ? args->size() : 0;
    type_vec_t arg_types;
    arg_types.reserve(nargs);
    for (size_t i = 0; i < nargs; ++i) {
        arg_types.push_back(args->retrieveEntry(i).getFullTypeInfo());
    }
    const QoreTypeInfo* rv = nullptr;

    // the first variant whose parameters bind the type parameters to the types of the arguments and then accept the
    // arguments; the variant search of the call selects the variant
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        AbstractFunctionSignature* sig = (*i)->getSignature();
        if (nargs > sig->numParams() && !(*i)->hasVarargs()) {
            continue;
        }
        type_vec_t bindings(count, nullptr);
        // the type arguments that the receiver binds
        if (const QoreParameterizedClassTypeInfo* bpti = QoreTypeInfo::getParameterizedClassType(bound)) {
            if (qore_class_private::sameDeclaration(bpti->getBaseClass(), cls) && bpti->getArgCount() == count) {
                for (size_t ti = 0; ti < count; ++ti) {
                    if (!qore_type_contains_type_parameter(bpti->getTypeArgs()[ti])) {
                        bindings[ti] = bpti->getTypeArgs()[ti];
                    }
                }
            }
        }
        bool ok = true;
        for (unsigned pi = 0, pe = sig->numParams(); pi < pe && pi < nargs; ++pi) {
            const QoreTypeInfo* actual = arg_types[pi];
            if (!actual || !QoreTypeInfo::hasType(actual)) {
                continue;
            }
            if (!qore_infer_class_type_args_from_type(cls, sig->getParamTypeInfo(pi), actual, bindings)) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            continue;
        }
        for (size_t ti = 0; ti < count; ++ti) {
            if (!bindings[ti]) {
                // the default resolved in the class's own Program when the class was initialized
                bindings[ti] = cp->getTypeParamDefaultTypeInfo(ti);
                if (!bindings[ti]) {
                    bindings[ti] = cp->runtimeResolveTypeParamDefault(ti);
                }
                if (!bindings[ti]) {
                    ok = false;
                    break;
                }
            }
            if (!qore_class_type_arg_satisfies_bound(cp->getTypeParamBoundTypeInfo(ti), bindings[ti])) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            continue;
        }
        const QoreTypeInfo* receiver = cls->getTypeInfo(bindings);
        for (unsigned pi = 0, pe = sig->numParams(); pi < pe && pi < nargs; ++pi) {
            const QoreTypeInfo* param = qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver,
                nullptr);
            // a parameter with a type parameter of the method is checked by the call
            if (!qore_type_contains_type_parameter(param)
                    && QoreTypeInfo::runtimeAcceptsValue(param, args->retrieveEntry(pi)) == QTI_NOT_EQUAL) {
                qore_note_refused_type(param);
                ok = false;
                break;
            }
        }
        if (ok) {
            rv = receiver;
            break;
        }
    }
    // the call would run with other type arguments, or without, otherwise
    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        qore_raise_variant_type_refusal(xsink, this);
        return nullptr;
    }
    return rv;
}

//! Returns true if a noop variant is skipped at run time for a caller with the given parse options
/** With strict arguments (PO_REQUIRE_TYPES or PO_STRICT_ARGS, both in PO_MODERN), the noop variants (QCF_NOOP,
    QCF_RUNTIME_NOOP), which return a constant value for arguments that the other variants do not accept (ex:
    sort(auto), length(auto)), are not candidates at run time, as at parse time: the call raises the error of the
    arguments that no variant accepts, not a silent result (issue #5686)
*/
static inline bool qore_runtime_skip_noop_variant(QoreParseOptions po, int64 vflags) {
    return (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP)) && (po & (PO_REQUIRE_TYPES | PO_STRICT_ARGS));
}

QoreListNode* QoreFunction::runtimeGetCallVariants() const {
   ReferenceHolder<QoreListNode> rv(new QoreListNode(autoHashTypeInfo), nullptr);

    const char* class_name = className();
    QoreParseOptions ppo = runtime_get_parse_options();
    const QoreProgram* run_pgm = ::getProgram();
    // the domains that the module of the Program declares are allowed only to the module's own code (qore#8634)
    const QoreCallerCode code = runtime_caller_code_program(run_pgm);

    printd(5, "QoreFunction::runtimeGetCallVariants() this: %p, class_name: %s\n", this, class_name);
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        // get code flags for the variant
        int64 vflags = (*i)->getFlags();

        // get parse options
        QoreParseOptions po = (*i)->getParseOptions(ppo);

        // ignore "runtime noop" variants if necessary
        if (qore_runtime_skip_noop_variant(po, vflags)) {
            printd(5, "QoreFunction::runtimeGetCallVariants() this: %p, skip runtime noop, vflags: 0x%llx\n", this,
                (unsigned long long)vflags);
            continue;
        }

        // check functionality flags to see if the variant is accessible
        if ([[maybe_unused]] int64 denied = qore_get_variant_denied_domains(*i, ppo, nullptr, &code, run_pgm)) {
            printd(5, "QoreFunction::runtimeGetCallVariants() this: %p, skip functionality, denied: 0x%llx\n",
                this, (unsigned long long)denied);
            continue;
        }

        ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode);

        AbstractFunctionSignature* sig = (*i)->getSignature();
        assert(sig);

        // add "desc" key
        QoreStringNodeMaker* sm = new QoreStringNodeMaker("%s%s%s(%s)",
                class_name ? class_name : "", class_name ? "::" : "", getName(),
                sig->getSignatureText());
        printd(5, "QoreFunction::runtimeGetCallVariants() this: %p, desc: %s, numparams: %d\n", this, sm->c_str(), sig->numParams());
        h->setKeyValue("desc", sm, nullptr);

        // add "params" key
        ReferenceHolder<QoreListNode> params(new QoreListNode(autoTypeInfo), nullptr);
        for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
            QoreStringNode* s = new QoreStringNode(QoreTypeInfo::getPath(sig->getParamTypeInfo(pi)));
            printd(5, "QoreFunction::runtimeGetCallVariants() this: %p, param %d: %s\n", this, pi, s->c_str());
            params->push(s, nullptr);
        }
        h->setKeyValue("params", params.release(), nullptr);

        rv->push(h.release(), nullptr);
    }

    return rv->empty() ? nullptr : rv.release();
}

// holds the arguments bound to the parameters of a variant for a named call resolved by parameter name; empty for a
// call with positional arguments
template <bool NAMED>
struct qore_named_bound_args_holder {
    DLLLOCAL qore_named_bound_args_holder(ExceptionSink*) {
    }
};

template <>
struct qore_named_bound_args_holder<true> : public ReferenceHolder<QoreListNode> {
    DLLLOCAL qore_named_bound_args_holder(ExceptionSink* xsink) : ReferenceHolder<QoreListNode>(xsink) {
    }

    DLLLOCAL void operator=(QoreListNode* nv) {
        ReferenceHolder<QoreListNode>::operator=(nv);
    }
};

// finds a variant at runtime
// returns the domain bits of \a dom that the parse options \a po do not allow (QDOM_DEFAULT if all are allowed)
static int64 qore_denied_domains(int64 dom, const QoreParseOptions& po) {
    int64 opts = po.getLo();
    // restrictive (PO_NO_*) domains are denied when the option is set; permissive (PO_ALLOW_*) when it is not
    int64 neg = dom & ~PO_POSITIVE_OPTIONS;
    int64 pos = dom & PO_POSITIVE_OPTIONS;
    return (neg & opts) | (pos & ~opts);
}

// returns true if \a variant, a user variant, is a variant of a static method
static bool is_user_static_method_variant(const AbstractQoreFunctionVariant* variant) {
    assert(variant->isUser());
    const MethodVariantBase* mvb = variant->getMethodVariantBase();
    return mvb && mvb->method()->isStatic();
}

//! returns \a po, the runtime parse options of a call of a builtin variant found at run time, without the restrictions
//! that module code has only from its caller, if the call is written in the module's own code
/** Which variant a call uses is fixed when the code is parsed if the types of the receiver and of the arguments are
    known, and found when the call is made otherwise.  A fixed variant is checked against the options of the module's
    own Program when the module is parsed, and against the restrictions of the caller only for the domains of
    QORE_CALL_DECIDED_DOMAINS (the other domains are enforced where their use is: by the sandbox that governs the code
    or by a check of the caller in the builtin code).  The same call in the same code must not be refused because a
    declared type is missing, so a variant found at run time is checked in the same way.

    Only for:
    - a builtin variant: the domains declared on Qore code are checked against the caller
    - module code that runs in its own Program (\a caller_code, as decided before the call changed the thread's state)
    - a call that this code writes (QoreCallerCode::setWritten()): the name of a function or method that is given as a
      value can be the caller's choice, and keeps the caller's restrictions, as does a call through a call reference
      (rc_take_call_reference_call()), as the reference can be the caller's
*/
static QoreParseOptions qore_relieve_written_call(const QoreParseOptions& po, const QoreCallerCode* caller_code,
        const QoreProgram* run_pgm) {
    if (!caller_code || !caller_code->pgm || caller_code->pgm != run_pgm || !caller_code->isWritten()) {
        return po;
    }
    // the options without the restrictions of the caller, if this is module code with such restrictions
    return runtime_get_own_program_state_parse_options(po)
        | (po & QoreParseOptions(QORE_CALL_DECIDED_DOMAINS & ~PO_POSITIVE_OPTIONS));
}

int64 qore_get_variant_denied_domains_intern(const AbstractQoreFunctionVariant* variant, int64 vflags,
        const QoreParseOptions& ppo, const QoreParseOptions* user_dom_po, const QoreCallerCode* user_dom_code,
        const QoreCallerCode* caller_code, const QoreProgram* run_pgm,
        const QoreCallRefCreatorOptions* call_ref_creator) {
    assert(vflags);
    // a call through a call reference is checked against the creator's options and has no code for them
    assert(!call_ref_creator || (user_dom_po == &call_ref_creator->po && !user_dom_code));
    int64 rv = QDOM_DEFAULT;
    // the domains declared on a user variant in Qore source are checked against the restrictions of the caller (or,
    // for a call through a call reference, of the context that created the reference), not against the options of
    // the Program that defines the variant
    if (variant->isUser()) {
        int64 declared = variant->getUserVariantBase()->getDeclaredDomain();
        // a static method of a Qore class that inherits functional domains from a builtin class: the class domain is
        // checked against the restrictions of the caller as well, as the parse-time check of a call of the method
        // checks it against the options of the calling code; a static method has no object, which, when the caller
        // holds one, is a capability given to the caller (the constructor checks the class domain against the
        // restrictions of the creator).  Its own options are those of the module that defines the class, which allow
        // the domain (qore#9125)
        if ((vflags & ~declared) && is_user_static_method_variant(variant)) {
            declared = vflags;
        }
        if (declared) {
            const QoreParseOptions& dom_po = user_dom_po ? *user_dom_po : ppo;
            // code of a module that declares a domain may use it, also in a call resolved at run time
            rv = user_dom_code
                ? qore_denied_domains(declared, qore_relieve_module_declared_domains(dom_po, user_dom_code))
                : qore_denied_domains(declared, dom_po);
            vflags &= ~declared;
            if (!vflags) {
                return rv;
            }
        }
    }
    // get runtime parse options; a variant that changes only the state of the Program running it is checked without
    // the restrictions that module code inherits from its caller
    QoreParseOptions po = variant->getParseOptions((variant->getFlags() & QCF_CALLER_RESTRICTION_RELIEF)
        ? runtime_get_own_program_state_parse_options(ppo) : ppo);
    // code of a module that declares a domain may use the builtin functionality of the domain, also in a call resolved
    // at run time, through a call reference, and for a sandboxed caller, whose restrictions the module code runs with
    // (qore#8523, qore#8553); only for a call that runs in the Program of that code (run_pgm), with the domains that
    // the decision on that code read (qore#8778):
    // - when the calling code is in run_pgm (caller_code->pgm == run_pgm, qore#8523), or
    // - when Qore code calls a builtin call reference that the own code of run_pgm created (qore#8553): the decision
    //   on the code that created it, taken when it was created (call_ref_creator->code, qore#9013), so that a
    //   reference that code of another Program running in run_pgm created is not relieved, nor by domains applied
    //   to run_pgm after it was created; only a call through a call reference passes its creator, and a check that
    //   passes none gets no relief for one (fails closed); requiring a Program for caller_code ensures this matches
    //   only a call-reference call made by Qore code and not a direct call with no calling Program (e.g. a foreign
    //   thread or QoreProgram::callFunction() from C++).
    // A caller-created reference to a builtin method (including a static or instance method inherited by a
    // Qore class of a module) runs in the caller's Program, so run_pgm is the caller's Program and this relief
    // does not apply to it; qore_get_entered_builtin_method_denied_domains() provides defence in depth against
    // *user_dom_po for entered builtin methods.
    // the restriction classes are checked with the options before the relief: a class that the module declares does
    // not lift the class that its caller imposes from the uncontrolled APIs that it calls (qore#7832)
    const QoreParseOptions class_po = po;
    if (const QoreCallerCode* code = qore_builtin_relief_code(caller_code,
            variant->isUser() ? nullptr : call_ref_creator, run_pgm)) {
        po = qore_relieve_module_declared_domains(po, code);
    }
    int64 denied = qore_denied_domains(vflags, po);
    // only for a call that would be refused: a call that is allowed is not delayed by the decision
    if (denied && !variant->isUser()) {
        denied = qore_denied_domains(vflags, qore_relieve_written_call(po, caller_code, run_pgm));
    }
    rv |= denied;
    // an uncontrolled API is refused for the restriction classes that its runtime does not enforce, as for
    // PO_NO_UNCONTROLLED_APIS; the code of a library module trusted with uncontrolled APIs is trusted with what they
    // reach (qore#7832): the Program of the code as decided (user_dom_code, or for a call through a call reference,
    // which has none, the calling code), never the current Program; code that the decision found not to be a
    // module's own has no Program and no relief (fail closed)
    if ((vflags & QDOM_UNCONTROLLED_API) && (class_po.getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)) {
        rv |= qore_uncontrolled_api_implied_denied(variant, class_po,
            qore_caller_code_pgm(user_dom_code ? user_dom_code : caller_code));
    }
    return rv;
}

int64 qore_variant_uncontrolled_api_implied_domain(const AbstractQoreFunctionVariant* variant) {
    if (variant->isUser() || !(variant->getFunctionality() & QDOM_UNCONTROLLED_API)) {
        return 0;
    }
    int64 enforced = variant->getUncontrolledApiEnforcedDomains();
    // a method that another module than the class's added: its own stamp, at most what the class enforces
    if (enforced >= 0) {
        if (const QoreClass* cls = variant->getClass()) {
            enforced &= qore_class_private::get(*cls)->enforced_dom;
        }
    }
    if (enforced < 0) {
        // a method of the class's own module: the class decides
        const QoreClass* cls = variant->getClass();
        assert(cls);
        return cls ? qore_class_private::get(*cls)->getUncontrolledApiMethodImpliedDomain()
            : QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
    }
    return QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS & ~enforced;
}

int64 qore_uncontrolled_api_implied_denied(const AbstractQoreFunctionVariant* variant, const QoreParseOptions& po,
        const QoreProgram* code_pgm) {
    int64 denied = po.getLo() & qore_variant_uncontrolled_api_implied_domain(variant);
    // the code of a library module that its header trusts with uncontrolled APIs is trusted with the classes that its
    // own Program has (inherited from the code that loaded the module first), as the trust removed the restriction of
    // uncontrolled APIs from that Program, as at parse time; the classes that the restrictions of its caller impose on
    // it still refuse them (see qore_uncontrolled_api_library_relief())
    if (denied) {
        denied &= ~qore_uncontrolled_api_library_relief(code_pgm);
    }
    return denied;
}

//! returns the functional domain bits of a builtin method variant that the restrictions of the caller do not allow
/** qore#7543: a method call that entered another Program (a method of a class of another Program, such as a class of
    a module) is searched for with the options of that Program, as is a call through a call reference to a method of
    a class of the Program that calls it.  A Qore class can hold a builtin variant as a method of its own: the builtin
    implementation, inherited from a builtin class, of an abstract method that it inherits from another parent class
    (see AbstractMethodMap::parseInit()), or the inherited builtin overload of a method that it declares itself.  That
    variant is builtin code that the caller calls, as on an object of the builtin class itself, where its domains are
    checked against the caller's restrictions, which the options of the Program entered must not lift: they are also
    checked against the restrictions of the caller (of the creator for a call through a call reference, which has no
    \a user_dom_code), as the domains declared on a user variant are.

    Called only for a call that entered another Program (the Program of \a user_dom_code is not \a pgm) or
    that is made through a call reference, and for a variant with functional domains (\a vflags).  A builtin function
    is checked here only when it is called through a call reference (qore#9212), and a variant that module code may
    call without the restrictions it inherits from its caller (QCF_CALLER_RESTRICTION_RELIEF, which only static
    builtin methods have) is checked as before.

    The uncontrolled API domain of a builtin method of a class that is owned by the Program the call runs in (\a pgm;
    see qore_class_private::ownedByProgramForCall()) is not checked against the caller: such a class was created for
    that Program at run time (QoreBuiltinClass(QoreProgram*, ...), or a builtin class added to a namespace of the
    Program, as the classes of the Python objects and Java classes of a language bridge module are), so its methods
    run that Program's foreign code, and its objects that the caller holds are
    capabilities of that Program, as the objects of the Qore classes of that Program are (qore#5521); the domain is
    checked against the options of that Program, as before qore#7543.  A sandbox that governs the caller still refuses
    uncontrolled APIs to it (check_sandbox_uncontrolled_api()), and the other domains of such a method are checked
    against the caller.  The builtin classes that no Program owns (the classes of the library and of binary modules,
    which the Qore classes of qore#7543 inherit) are checked against the caller.

    The restriction classes of an uncontrolled API are checked against \a user_dom_class_po if given: the options of
    the creator of a call reference before the relief of the domains that its module declares, which
    \a user_dom_po has (see QoreCallRefCreatorOptions, qore#7832); otherwise against \a user_dom_po, which is
    relieved here.
*/
static QORE_INTERN_NOINLINE int64 qore_get_entered_builtin_method_denied_domains(
        const AbstractQoreFunctionVariant* variant, int64 vflags, const QoreParseOptions& user_dom_po,
        const QoreParseOptions* user_dom_class_po, const QoreCallerCode* user_dom_code, const QoreProgram* pgm) {
    assert(vflags);
    if (variant->isUser() || (variant->getFlags() & QCF_CALLER_RESTRICTION_RELIEF)) {
        return QDOM_DEFAULT;
    }
    const QoreClass* cls = variant->getClass();
    // a builtin function has no class: it is checked here only when it is called through a call reference, whose
    // creator's restrictions (user_dom_class_po is given only then) apply to it as they do to a builtin method, so
    // that a reference that code created for a restricted caller is refused when other code calls it (qore#9212);
    // any other call of a builtin function is checked as before
    if (!cls && !user_dom_class_po) {
        return QDOM_DEFAULT;
    }
    if (cls && (vflags & QDOM_UNCONTROLLED_API) && qore_class_private::get(*cls)->ownedByProgramForCall(pgm)) {
        vflags &= ~QDOM_UNCONTROLLED_API;
        if (!vflags) {
            return QDOM_DEFAULT;
        }
    }
    const QoreParseOptions po = user_dom_code
        ? qore_relieve_module_declared_domains(user_dom_po, user_dom_code) : user_dom_po;
    int64 denied = qore_denied_domains(vflags, po);
    // the restriction classes that the method's runtime does not enforce, as for PO_NO_UNCONTROLLED_APIS, with the
    // options before the relief: a class that the module declares does not lift the class that its caller imposes
    // (qore#7832), also not through a call reference that the module's code created
    const QoreParseOptions& class_po = user_dom_class_po ? *user_dom_class_po : user_dom_po;
    if ((vflags & QDOM_UNCONTROLLED_API) && (class_po.getLo() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS)) {
        denied |= qore_uncontrolled_api_implied_denied(variant, class_po, qore_caller_code_pgm(user_dom_code));
    }
    return denied;
}

//! returns the functional domain bits of \a variant, which has the functional domains \a vflags, that a call resolved
//! at run time in the Program \a pgm may not use; see qore_get_variant_denied_domains()
/** Out of line, so that the run-time variant search of the calls of variants without functional domains keeps its code
*/
static QORE_INTERN_NOINLINE int64 qore_get_runtime_variant_denied_domains(const AbstractQoreFunctionVariant* variant,
        int64 vflags, const QoreParseOptions& ppo, const QoreParseOptions* user_dom_po,
        const QoreCallRefCreatorOptions* call_ref_creator, const QoreCallerCode* user_dom_code,
        const QoreCallerCode* caller_code, const QoreProgram* pgm) {
    assert(pgm);
    // a call through a call reference is checked against the options of the context that created the reference,
    // which have no code Program of their own, and its restriction classes against those options before the relief
    // of the domains that the creator's module declares (QoreCallRefCreatorOptions, qore#7832); the search passes
    // the caller's options as for any other call, so that only this check chooses between them
    const QoreParseOptions* user_dom_class_po = nullptr;
    if (call_ref_creator) {
        user_dom_po = &call_ref_creator->po;
        user_dom_class_po = &call_ref_creator->class_po;
        user_dom_code = nullptr;
    }
    int64 denied = qore_get_variant_denied_domains_intern(variant, vflags, ppo, user_dom_po, user_dom_code,
        caller_code, pgm, call_ref_creator);
    // a call that did not enter another Program has the Program of the code that makes it (pgm is not nullptr, so a
    // call through a call reference, which has no user_dom_code, is included; qore#7543)
    if (qore_caller_code_pgm(user_dom_code) != pgm && user_dom_po) {
        denied |= qore_get_entered_builtin_method_denied_domains(variant, vflags, *user_dom_po, user_dom_class_po,
            user_dom_code, pgm);
    }
    return denied;
}

//! raises INVALID-FUNCTION-ACCESS for a variant whose functional domains are not allowed
static void raise_invalid_function_access(ExceptionSink* xsink, const QoreFunction* func,
        const AbstractQoreFunctionVariant* variant, int64 denied) {
    std::string class_path = func->classPath();
    // the restriction classes of an uncontrolled API whose runtime does not enforce them (qore#7832)
    int64 implied = denied & ~variant->getFunctionality() & QORE_UNCONTROLLED_API_RESTRICTION_DOMAINS;
    xsink->raiseException("INVALID-FUNCTION-ACCESS", "parse options do not allow access to %s%s '%s%s%s(%s)'; "
        "functional domain: %s%s", variant->isUser() ? "" : "builtin ", !class_path.empty() ? "method" : "function",
        !class_path.empty() ? class_path.c_str() : "", !class_path.empty() ? "::" : "", func->getName(),
        variant->getSignature()->getSignatureText(), qore_describe_source_domains(denied).c_str(),
        qore_uncontrolled_api_denial_note(implied).c_str());
}

int qore_check_fixed_call_variant_domains(const QoreFunction* func, const AbstractQoreFunctionVariant* variant,
        const QoreParseOptions& ppo, const QoreParseOptions& caller_po, const QoreProgram* caller_pgm,
        const QoreProgram* pgm, ExceptionSink* xsink) {
    int64 vflags = variant->getFunctionality();
    if (!vflags) {
        return 0;
    }
    // as in a run-time variant search (see qore_get_runtime_variant_denied_domains()), whose call has a Program; the
    // domains that the module of caller_pgm declares are allowed only to the module's own code (qore#8634)
    const QoreCallerCode code = runtime_caller_code_program(caller_pgm);
    int64 denied = qore_get_variant_denied_domains_intern(variant, vflags, ppo, &caller_po, &code, &code, pgm,
        nullptr);
    if (pgm && caller_pgm != pgm) {
        denied |= qore_get_entered_builtin_method_denied_domains(variant, vflags, caller_po, nullptr, &code, pgm);
    }
    if (denied) {
        raise_invalid_function_access(xsink, func, variant, denied);
        return -1;
    }
    return 0;
}

const AbstractQoreFunctionVariant* QoreFunction::runtimeFindVariantNamed(ExceptionSink* xsink,
        const QoreListNode* args, unsigned variant_filter, const qore_class_private* class_ctx,
        const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
        const QoreTypeParamInstantiation* explicit_type_param_inst, bool* content_dependent,
        LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
        const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code, const name_vec_t& arg_names,
        QoreListNode** named_bound_args, const QoreCallRefCreatorOptions* call_ref_creator,
        const QoreObject* self) const {
    assert(named_bound_args);
    // a legacy AST call resolves the variant with its own semantic policy, as a call with positional arguments
    if (invocation_policy.isDefault()) {
        return runtimeFindVariantImpl<false, true>(xsink, args, variant_filter, class_ctx, receiver_type_info,
            type_param_inst, explicit_type_param_inst, content_dependent, {}, user_dom_po, user_dom_code,
            caller_code, &arg_names, named_bound_args, call_ref_creator, self);
    }
    return runtimeFindVariantImpl<true, true>(xsink, args, variant_filter, class_ctx, receiver_type_info,
        type_param_inst, explicit_type_param_inst, content_dependent, invocation_policy, user_dom_po,
        user_dom_code, caller_code, &arg_names, named_bound_args, call_ref_creator, self);
}

bool QoreFunction::hasConditionalAccessVariant() const {
    for (const INode& n : ilist) {
        for (const AbstractQoreFunctionVariant* v : n.func->vlist) {
            if (v->getFlags() & QCF_CONDITIONAL_ACCESS) {
                return true;
            }
        }
    }
    return false;
}

template <bool LexicalInvocation, bool NAMED>
const AbstractQoreFunctionVariant* QoreFunction::runtimeFindInaccessibleVariant(ExceptionSink* xsink,
        const QoreListNode* args, unsigned variant_filter, const qore_class_private* class_ctx,
        const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
        const QoreTypeParamInstantiation* explicit_type_param_inst, bool* content_dependent,
        LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
        const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code, const name_vec_t* arg_names,
        QoreListNode** named_bound_args, const QoreCallRefCreatorOptions* call_ref_creator,
        const QoreObject* self) const {
    return runtimeFindVariantImpl<LexicalInvocation, NAMED, true>(xsink, args, variant_filter, class_ctx,
        receiver_type_info, type_param_inst, explicit_type_param_inst, content_dependent, invocation_policy,
        user_dom_po, user_dom_code, caller_code, arg_names, named_bound_args, call_ref_creator, self);
}

template <bool LexicalInvocation, bool AnyAccess>
const AbstractQoreFunctionVariant* QoreFunction::runtimeFindDropVariant(ExceptionSink* xsink,
        const QoreListNode* args, unsigned variant_filter, const qore_class_private* class_ctx,
        const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
        const QoreTypeParamInstantiation* explicit_type_param_inst, bool* content_dependent,
        LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
        const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code,
        const QoreCallRefCreatorOptions* call_ref_creator,
        const QoreObject* self) const {
    return runtimeFindVariantImpl<LexicalInvocation, false, AnyAccess, true>(xsink, args, variant_filter, class_ctx,
        receiver_type_info, type_param_inst, explicit_type_param_inst, content_dependent, invocation_policy,
        user_dom_po, user_dom_code, caller_code, nullptr, nullptr, call_ref_creator, self);
}

// returns true if a variant with the given parameters leaves an argument of the call with a value unused: a variant
// without variable arguments takes no argument after its parameters (qore#8433)
static QORE_INTERN_ALWAYS_INLINE bool qore_runtime_drops_arg_value(const AbstractFunctionSignature* sig,
        const QoreListNode* args, unsigned nargs) {
    for (unsigned pi = sig->numParams(); pi < nargs; ++pi) {
        if (!args->retrieveEntry(pi).isNothing()) {
            return true;
        }
    }
    return false;
}

// returns true if a call of the function can resolve to more than one variant, also one of a parent class; a variant
// that would leave an argument with a value unused is ranked below the others only then (qore#8433)
static bool qore_function_has_other_variant(const QoreFunction* func) {
    return func->numVariants() > 1 || func->hasInheritedVariants();
}

template <bool LexicalInvocation, bool NAMED, bool AnyAccess, bool DropPass>
QORE_INTERN_ALWAYS_INLINE const AbstractQoreFunctionVariant* QoreFunction::runtimeFindVariantImpl(
        ExceptionSink* xsink, const QoreListNode* args, unsigned variant_filter, const qore_class_private* class_ctx,
        const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
        const QoreTypeParamInstantiation* explicit_type_param_inst, bool* content_dependent,
        LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
        const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code, const name_vec_t* arg_names,
        QoreListNode** named_bound_args, const QoreCallRefCreatorOptions* call_ref_creator,
        const QoreObject* self) const {
    assert(NAMED == static_cast<bool>(arg_names));
    // call_ref_creator, user_dom_po and user_dom_code are only passed on: the out-of-line domain check of the
    // selected variant (qore_get_runtime_variant_denied_domains()) chooses between them
    if (type_param_inst) {
        type_param_inst->clear();
    }
    if (content_dependent) {
        *content_dependent = false;
    }
    // for a named call resolved by parameter name: the arguments bound to the parameters of the selected variant
    qore_named_bound_args_holder<NAMED> best_bound_args(xsink);
    // for a named call resolved by parameter name: a variant that matches as well as the selected one and binds the
    // arguments to other positions
    const AbstractQoreFunctionVariant* tie_variant = nullptr;
    // for a named call: the parameter positions of the arguments for the candidate and for the selected variant
    std::conditional_t<NAMED, std::vector<size_t>, qore_no_named_positions> positions, best_positions;
    // every argument counts toward the number of arguments, also one with no value (issue #1897: an omitted
    // argument does not count, but an explicit NOTHING does, whether a literal or a variable); the parse-time
    // resolution counts the same arguments, except a lone literal NOTHING, which the parser drops (see make_args())
    unsigned nargs = args ? args->size() : 0;
    QoreParseOptions ppo = runtime_get_parse_options();
    const unsigned refusals = qore_get_type_refusals();

    // the highest score wins; for equal scores, the highest match quality (which differs from the score only for
    // containers: an untyped container whose elements were checked against a typed container parameter, or a typed
    // container whose element type is not the parameter's element type), then the lowest score length
    int score_len = -1;
    int score = -1;
    int score_quality = -1;
    // set if any match depended on the elements of an argument, so another call with arguments of the same types
    // could select another variant
    bool elements_checked = false;
    // set if a variant was not a candidate because it would leave an argument with a value unused (qore#8433)
    bool skipped_drop = false;
    const AbstractQoreFunctionVariant* variant = nullptr;
    //const AbstractQoreFunctionVariant* saved_variant = nullptr;

#ifdef DEBUG
    if (className() && !strcmp(getName(), "constructor") && nargs == 0) {
        printd(5, "runtimeFindVariant() %s::constructor() nargs=0 vlist=%d ilist=%d\n",
            className(), (int)vlist.size(), (int)ilist.size());
    }
#endif

    const QoreFunction* aqf = nullptr;

    int cnt = 0;

    // iterate through the functions that the call can select a variant of
    QoreCallCandidates candidates(ilist, class_ctx);
    while ((aqf = candidates.next())) {
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            // skip a variant that the filter excludes (a builtin one when only user variants are wanted)
            if (variant_filter && skipFilteredVariant(variant_filter, *i)) {
                continue;
            }

            // skip if the variant is not accessible or abstract
            if (!candidates.canSelect(aqf, *i)) {
                continue;
            }

            // get runtime parse options
            QoreParseOptions po = (*i)->getParseOptions(ppo);
            // if we should ignore "noop" variants
            bool strict_args = static_cast<bool>(po & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));

            int64 vflags = (*i)->getFlags();

            // the flags that few variants have are tested together, so the other variants pay one test for them
            if (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP | QCF_NO_PARTIAL_ARGS | QCF_CONDITIONAL_ACCESS)) {
                // ignore "runtime noop" variants if necessary
                if (qore_runtime_skip_noop_variant(po, vflags)) {
                    continue;
                }
                // a variant that takes all its parameters or none is not a candidate for a positional call that gives
                // some of them (qore#7990); a named call is checked once its arguments are bound below
                if constexpr (!NAMED) {
                    if ((vflags & QCF_NO_PARTIAL_ARGS) && qore_partial_call_args((*i)->getSignature(), nargs)) {
                        ++cnt;
                        continue;
                    }
                }
                // a variant whose module tells when it is called whether it can be called is not a candidate while it
                // cannot be (qore#8285): the next-best variant is selected; the selection then depends on more than
                // the types of the arguments, so it is reported as content-dependent, which keeps call sites from
                // caching it (it is made again for each call)
                if (vflags & QCF_CONDITIONAL_ACCESS) {
                    elements_checked = true;
                    if constexpr (!AnyAccess) {
                        if (!(*i)->isCallableNow(self)) {
                            ++cnt;
                            continue;
                        }
                    }
                }
            }

            // does the variant accept extra arguments?
            bool uses_extra_args = vflags & QCF_USES_EXTRA_ARGS;

            ++cnt;

            // a variant that would leave an argument with a value unused ranks below every variant that takes all
            // the arguments, also one of a parent class (qore#8433): it is a candidate only in the search made again
            // when no other variant matches (DropPass), as the best of those variants.  With strict arguments, such a
            // variant is not a candidate at all (see below).  A named call has no argument after the parameters of a
            // variant that its names can be bound to
            if constexpr (!NAMED) {
                if (!uses_extra_args && !strict_args && (*i)->getSignature()->numParams() < nargs
                        && qore_runtime_drops_arg_value((*i)->getSignature(), args, nargs)) {
                    // the only variant of a function is not ranked: it is a candidate in the first search
                    if constexpr (!DropPass) {
                        if (qore_function_has_other_variant(this)) {
                            skipped_drop = true;
                            continue;
                        }
                    }
                } else if constexpr (DropPass) {
                    // it did not match in the first search either
                    continue;
                }
            }

            // the arguments of the variant: for a named call resolved by parameter name, the arguments bound to the
            // variant's parameters by name; a variant to whose parameters they cannot be bound is not a candidate
            const QoreListNode* vargs = args;
            unsigned vnargs = nargs;
            qore_named_bound_args_holder<NAMED> bound_args(xsink);
            if constexpr (NAMED) {
                // only a variant that accepts named arguments is a candidate (see QCF_NAMED_ARGS)
                if (!(*i)->isNamedCallable()) {
                    continue;
                }
                const AbstractFunctionSignature* sig = (*i)->getSignature();
                assert(sig);
                if (!qore_bind_runtime_named_args(sig, *arg_names, args, bound_args, positions)) {
                    vargs = *bound_args;
                    vnargs = vargs->size();
                } else if (qore_signature_takes_only_nothing(sig, nargs)) {
                    // a variant whose parameters at the positions of the arguments only accept no value (type
                    // nothing) is given no value however they are named, as at parse time (see
                    // parseNamedBindingConflict()): it takes the arguments as they are (ex: length(nothing str) for
                    // length(bin: b) with a *binary b that has no value)
                    bound_args = args ? args->listRefSelf() : new QoreListNode(autoTypeInfo);
                    positions.resize(nargs);
                    for (size_t p = 0; p < nargs; ++p) {
                        positions[p] = p;
                    }
                } else {
                    continue;
                }
            }

            // a variant that takes all its parameters or none is not a candidate for a named call that gives some of
            // them (qore#7990; a positional call is checked above)
            if constexpr (NAMED) {
                if (vflags & QCF_NO_PARTIAL_ARGS) {
                    const AbstractFunctionSignature* sig = (*i)->getSignature();
                    std::vector<bool> supplied(sig->numParams(), false);
                    for (size_t p : positions) {
                        if (p < supplied.size()) {
                            supplied[p] = true;
                        }
                    }
                    if (qore_partial_named_call_args(sig, supplied)) {
                        continue;
                    }
                }
            }

            QoreTypeParamInstantiation candidate_inst;
            QoreCallMatchInput input{vargs, vnargs, score, receiver_type_info, explicit_type_param_inst,
                candidate_inst, elements_checked};
            if constexpr (NAMED) {
                // a parameter that no named argument is bound to is given no value: its match is not counted, as for
                // a parameter after the arguments of a positional call
                input.named_positions = &positions;
            }
            QoreCallMatch match;
            if constexpr (LexicalInvocation) {
                match = (*i)->matchLexicalInvocationArguments(input, invocation_policy);
            } else {
                match = (*i)->matchCallArguments(input);
            }
            if (match.perfect) {
                variant = *i;
                if (type_param_inst) {
                    *type_param_inst = std::move(candidate_inst);
                }
                if constexpr (NAMED) {
                    best_bound_args = bound_args.release();
                }
                break;
            }
            if (match.score < 0) {
                continue;
            }
            const unsigned num_params = match.num_params;
            const int pscore = match.score;
            const int pquality = match.quality;

            // check for extra args
            if ((num_params < vnargs) && strict_args && !uses_extra_args) {
                bool has_arg = false;
                for (unsigned pi = num_params; pi < vnargs; ++pi) {
                    if (!vargs->retrieveEntry(pi).isNothing()) {
                        has_arg = true;
                        break;
                    }
                }
                if (has_arg) {
                    continue;
                }
            }

            //printd(5, "QoreFunction::runtimeFindVariant() pscore: %d score: %d score_len: %d np: %d v: %p\n", pscore,
            //    score, score_len, num_params, variant);

            if (pscore > score
                    || (pscore == score
                        && (pquality > score_quality
                            || (pquality == score_quality
                                && (score_len == -1 || num_params < static_cast<unsigned>(score_len)))))) {
                score = pscore;
                score_quality = pquality;
                variant = *i;
                if (type_param_inst) {
                    *type_param_inst = std::move(candidate_inst);
                }
                if constexpr (NAMED) {
                    best_bound_args = bound_args.release();
                    best_positions.swap(positions);
                    tie_variant = nullptr;
                }

                score_len = num_params;
            } else if (NAMED && pscore == score && pquality == score_quality
                    && num_params == static_cast<unsigned>(score_len) && positions != best_positions) {
                // a variant that takes the arguments at the same positions as the selected one is passed the same
                // arguments: the first one is selected, as for a call with positional arguments
                tie_variant = *i;
            }
        }
        // issue 1229: stop searching the class hierarchy if a match found
        if (variant) {
            break;
        }
    }
    // a parameter with a type that could not be made takes no value: which variant the call means is not known
    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        qore_raise_variant_type_refusal(xsink, this);
        return nullptr;
    }
    /*
    if (saved_variant) {
        assert(!variant);
        variant = saved_variant;
    }
    */

    if (content_dependent) {
        *content_dependent = elements_checked;
    }

    // a named call that two variants with other parameter names match equally well is ambiguous: the arguments are
    // bound by name, and the declaration order of the variants does not decide which one is called
    if (NAMED && variant && tie_variant) {
        if (!(variant_filter & QRFV_ONLY_USER)) {
            QoreStringNode* desc = new QoreStringNode("named call '");
            do_named_runtime_call_str(*desc, this, args, *arg_names, receiver_type_info, true);
            desc->sprintf("' is ambiguous: %s(%s) and %s(%s) match its arguments bound by name equally well; give "
                "the arguments types that only one of the variants accepts, or use positional arguments", getName(),
                variant->getSignature()->getSignatureText(), getName(),
                tie_variant->getSignature()->getSignatureText());
            xsink->raiseException("RUNTIME-OVERLOAD-ERROR", desc);
        }
        return nullptr;
    }

    // no variant takes all the arguments: the best of the variants that would leave an argument with a value unused is
    // selected, as before qore#8433 when no other variant matched; the search is made again with only them as
    // candidates, which also makes the searches and raises the error below if none of them matches either.  The
    // selection then also depends on what kept the variants of the first search from matching
    if constexpr (!DropPass && !NAMED) {
        if (!variant && skipped_drop) {
            const AbstractQoreFunctionVariant* rv = runtimeFindDropVariant<LexicalInvocation, AnyAccess>(xsink, args,
                variant_filter, class_ctx, receiver_type_info, type_param_inst, explicit_type_param_inst,
                content_dependent, invocation_policy, user_dom_po, user_dom_code, caller_code,
                call_ref_creator, self);
            if (content_dependent && elements_checked) {
                *content_dependent = true;
            }
            return rv;
        }
    }

    // no variant matched, maybe because variants that cannot be called now were skipped: the best of them is called,
    // so that its module raises its own error, which tells why it cannot be called (qore#8285); the search is made
    // again with them as candidates, which raises the error below if none of them matches either.  Whether there is
    // such a variant is looked up only here, on the path of a call that no variant matched, so that the search of
    // every other call keeps no state for it; the search made again with the same filters returns no variant when
    // none was skipped, so it is made whenever a variant has the flag
    if constexpr (!AnyAccess) {
        if (!variant && hasConditionalAccessVariant()) {
            return runtimeFindInaccessibleVariant<LexicalInvocation, NAMED>(xsink, args, variant_filter, class_ctx,
                receiver_type_info, type_param_inst, explicit_type_param_inst, content_dependent, invocation_policy,
                user_dom_po, user_dom_code, caller_code, arg_names, named_bound_args, call_ref_creator, self);
        }
    }

    if (!variant && !(variant_filter & QRFV_ONLY_USER)) {
        QoreStringNode* desc = new QoreStringNode("no variant matching '");
        const char* pending_path = nullptr;
        if (arg_names) {
            do_named_runtime_call_str(*desc, this, args, *arg_names, receiver_type_info, true);
        } else {
            do_call_str(*desc, this, args, receiver_type_info, true);
        }
        desc->concat("' can be found; ");

        if (!cnt) {
            desc->concat("no variants were accessible in this execution context");
        } else {
            desc->concat("the following variants were tested:");

            // add variants tested
            QoreCallCandidates tested(ilist, class_ctx);
            while ((aqf = tested.next())) {
                for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
                    // skip if the variant is not accessible or abstract
                    if (!tested.canSelect(aqf, *i)) {
                        continue;
                    }
                    // a variant that the filter excludes was not tested, and is not shown to the caller
                    if (variant_filter && skipFilteredVariant(variant_filter, *i)) {
                        continue;
                    }
                    // a noop variant that is not a candidate for the caller was not tested
                    if (qore_runtime_skip_noop_variant((*i)->getParseOptions(ppo), (*i)->getFlags())) {
                        continue;
                    }
                    desc->concat("\n   ");
                    QoreTypeParamInstantiation candidate_inst;
                    const QoreTypeParamInstantiation* display_inst =
                        get_runtime_display_type_param_inst(*i, args, receiver_type_info, candidate_inst,
                            explicit_type_param_inst);
                    add_variant_call_signature(*desc, *i, aqf->className(), getName(), (*i)->getSignature(),
                        receiver_type_info, display_inst, true);
                    if (!NAMED && !pending_path) {
                        pending_path = qore_variant_unbound_pending_class_path(*i, args);
                    }
                }
            }
        }
        // an object refused by the type of an unbound pending class (qore#7703)
        if (pending_path) {
            desc->sprintf("; class '%s' is not available yet", pending_path);
        }
        xsink->raiseException("RUNTIME-OVERLOAD-ERROR", desc);
    } else if (variant) {
        QoreProgram* pgm = getProgram();

        // pgm could be zero if called from a foreign thread with no current Program
        if (pgm) {
            // a call that only converts its arguments runs nothing of the variant: the call that runs it checks the
            // domains, with the policy that the code runs with (qore#9731)
            if ((!LexicalInvocation || !invocation_policy.convertsArgsOnly())
                    && qore_check_found_variant_domains(this, variant, variant_filter, ppo, user_dom_po,
                        user_dom_code, caller_code, call_ref_creator, pgm, xsink)) {
                return 0;
            }

            assert(!(variant->getParseOptions(ppo) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS))
                || !(variant->getFlags() & QCF_RUNTIME_NOOP));
        }
    }

    // the arguments bound to the parameters of the selected variant are returned only with the variant
    if constexpr (NAMED) {
        if (variant) {
            assert(*best_bound_args);
            *named_bound_args = best_bound_args.release();
        }
    }

    //printd(5, "QoreFunction::runtimeFindVariant() this: %p %s() returning %p %s(%s) class: %s\n", this, getName(), variant, getName(), variant ? variant->getSignature()->getSignatureText() : "n/a", variant && aqf && aqf->className() ? aqf->className() : "n/a");

    return variant;
}

const AbstractQoreFunctionVariant* QoreFunction::runtimeFindVariant(ExceptionSink* xsink, const QoreListNode* args,
        unsigned variant_filter, const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
        bool* content_dependent, const QoreParseOptions* user_dom_po, const QoreCallerCode* user_dom_code,
        const QoreCallerCode* caller_code, const name_vec_t* arg_names, QoreListNode** named_bound_args,
        const QoreCallRefCreatorOptions* call_ref_creator,
        const QoreObject* self) const {
    assert(!arg_names == !named_bound_args);
    // a call with positional arguments has a copy of the resolution without the binding of named arguments
    if (arg_names) {
        return runtimeFindVariantNamed(xsink, args, variant_filter, class_ctx, receiver_type_info, type_param_inst,
            explicit_type_param_inst, content_dependent, {}, user_dom_po, user_dom_code, caller_code,
            *arg_names, named_bound_args, call_ref_creator, self);
    }
    return runtimeFindVariantImpl<false, false>(xsink, args, variant_filter, class_ctx, receiver_type_info,
        type_param_inst, explicit_type_param_inst, content_dependent, {}, user_dom_po, user_dom_code,
        caller_code, nullptr, nullptr, call_ref_creator, self);
}

const AbstractQoreFunctionVariant* QoreFunction::runtimeFindVariant(ExceptionSink* xsink, const QoreListNode* args,
        unsigned variant_filter, const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
        bool* content_dependent, LexicalSemanticPolicy invocation_policy, const QoreParseOptions* user_dom_po,
        const QoreCallerCode* user_dom_code, const QoreCallerCode* caller_code,
        const QoreCallRefCreatorOptions* call_ref_creator,
        const QoreObject* self) const {
    return runtimeFindVariantImpl<true, false>(xsink, args, variant_filter, class_ctx, receiver_type_info,
        type_param_inst, explicit_type_param_inst, content_dependent, invocation_policy, user_dom_po, user_dom_code,
        caller_code, nullptr, nullptr, call_ref_creator, self);
}

bool QoreFunction::hasInheritedVariants() const {
    // the first entry of the inheritance list is this function itself
    for (size_t i = 1, e = ilist.size(); i < e; ++i) {
        const QoreFunction* f = ilist[i].func;
        // abstract variants are never selected at runtime (see runtimeFindVariant())
        if (f->vlist.empty() || static_cast<const MethodFunctionBase*>(f)->isAbstract()) {
            continue;
        }
        return true;
    }
    return false;
}

const AbstractQoreFunctionVariant* QoreFunction::findVariantWithoutParams(bool use_abstract) const {
    //! the variants of a method that a call without arguments can select
    struct Candidates {
        const MethodVariantBase* without_params = nullptr;
        //! another variant can be the one of the call
        bool unknown = false;
    };
    auto find = [this](const INode& node, bool abstract) {
        Candidates rv;
        const QoreFunction* f = node.func;
        const MethodFunctionBase* mf = static_cast<const MethodFunctionBase*>(f);
        for (const AbstractQoreFunctionVariant* v : f->vlist) {
            const MethodVariantBase* mv = static_cast<const MethodVariantBase*>(v);
            ClassAccess access = mv->getAccess();
            if (mf->hasImplementedVariantAccess()) {
                access = mf->getVariantAccess(v, access);
            }
            if (mv->isAbstract() != abstract) {
                continue;
            }
            // only code of the class can call a variant that is not public or that is inherited privately
            bool is_public = access == Public && (f == this || node.access() == Public);
            const AbstractFunctionSignature* sig = v->getSignature();
            if (!sig->numParams()) {
                if (is_public) {
                    rv.without_params = mv;
                } else {
                    rv.unknown = true;
                }
                continue;
            }
            // the first argument can be missing if it has a default value or if its type takes no value
            const QoreTypeInfo* t = sig->getParamTypeInfo(0);
            if (!sig->getMinParamTypes() || !QoreTypeInfo::hasType(t)
                    || QoreTypeInfo::parseAcceptsReturns(t, NT_NOTHING) != QTI_NOT_EQUAL) {
                rv.unknown = true;
            }
        }
        return rv;
    };

    Candidates found;
    for (const INode& node : ilist) {
        found = find(node, false);
        if (found.unknown) {
            return nullptr;
        }
        if (found.without_params) {
            break;
        }
    }
    if (!use_abstract) {
        return found.without_params;
    }
    for (const INode& node : ilist) {
        Candidates c = find(node, true);
        if (!c.without_params && !c.unknown) {
            continue;
        }
        // an abstract variant of another class does not hide the variant that a call selects
        if (found.without_params && !node.func->getClass()->getClass(found.without_params->getClass()->getID())) {
            continue;
        }
        return c.unknown ? nullptr : c.without_params;
    }
    return found.without_params;
}

//! returns true if \a variant matches every call with arguments of the parameter types of \a target
/** Decided as the parse-time search decides it for the types of the arguments of a call.  Which of two such variants a
    call selects depends on the values: an enum value given for an integer, or an integer given for a float, can match
    another variant better than a value of the declared type.
*/
static bool qore_variant_takes_code_type_calls(const AbstractQoreFunctionVariant* variant,
        const QoreComplexCodeTypeInfo* target, const QoreTypeInfo* receiver, const type_vec_t* explicit_type_args) {
    // whether such a variant can be called is known only when the call is made (qore#8285), or depends on the parse
    // options of the caller (qore_runtime_skip_noop_variant())
    if (variant->getFlags() & (QCF_CONDITIONAL_ACCESS | QCF_NOOP | QCF_RUNTIME_NOOP)) {
        return false;
    }
    // each call infers the type arguments that are not given explicitly from its values, which can contradict each
    // other, or not meet a bound, where the declared types do not: m<U>(U a, U b) called with objects of two child
    // classes
    const UserSignature* gsig = qore_get_variant_generic_signature(variant);
    if (gsig && gsig->declaresTypeParameters()
            && (!explicit_type_args || explicit_type_args->size() < gsig->getTypeParameterCount())) {
        return false;
    }
    const type_vec_t& arg_types = target->getParamTypes();
    const AbstractFunctionSignature* sig = variant->getSignature();
    if (!variant->hasVarargs() && (target->hasVarArgs() || sig->numParams() < arg_types.size())) {
        return false;
    }
    // the calls of a type with variable arguments can have arguments of any type after the declared ones
    if (target->hasVarArgs()) {
        for (unsigned pi = arg_types.size(), pe = sig->numParams(); pi < pe; ++pi) {
            if (QoreTypeInfo::hasType(sig->getParamTypeInfo(pi))) {
                return false;
            }
        }
    }
    int score;
    int max_score;
    int nperfect;
    int quality;
    int num_params;
    return qore_score_class_receiver_inference_candidate(variant, arg_types, nullptr, receiver, explicit_type_args,
        true, score, max_score, nperfect, quality, num_params);
}

//! marks the type parameters of \a sig that the type \a type contains
/** The types searched are those in which qore_substitute_type_params() substitutes type parameters

    @param sig the signature
    @param type the type of a parameter, or the return type
    @param found the type parameters found are marked here
    @param class_args_only true to mark only those in the type arguments of a class or hashdecl
*/
static void qore_find_signature_type_params(const UserSignature* sig, const QoreTypeInfo* type,
        std::vector<bool>& found, bool class_args_only = false) {
    // each type with whether it is in the type arguments of a class or hashdecl
    std::vector<std::pair<const QoreTypeInfo*, bool>> pending(1, {type, false});
    while (!pending.empty()) {
        const auto [ti, in_class_args] = pending.back();
        pending.pop_back();
        if (!ti) {
            continue;
        }
        if (const QoreTypeParameterTypeInfo* tpi = qore_get_type_parameter_type_info(ti)) {
            if (tpi->getOwnerSignature() == sig && tpi->getIndex() < found.size()
                    && (in_class_args || !class_args_only)) {
                found[tpi->getIndex()] = true;
            }
            continue;
        }
        if (!qore_type_contains_type_parameter(ti)) {
            continue;
        }
        if (const QoreUnionTypeInfo* uti = QoreTypeInfo::getUnionType(ti)) {
            for (const QoreTypeInfo* member : uti->getMemberTypes()) {
                pending.emplace_back(member, in_class_args);
            }
        } else if (const QoreWildcardTypeInfo* wildcard = QoreTypeInfo::getWildcardType(ti)) {
            pending.emplace_back(wildcard->getBound(), in_class_args);
        } else if (const QoreParameterizedClassTypeInfo* pc = QoreTypeInfo::getParameterizedClassType(ti)) {
            for (const QoreTypeInfo* arg : pc->getTypeArgs()) {
                pending.emplace_back(arg, true);
            }
        } else if (const TypedHashDecl* hd = QoreTypeInfo::getTypedHash(ti)) {
            const typed_hash_decl_private* hp = typed_hash_decl_private::get(*hd);
            if (hp->isParameterizedHashDecl()) {
                for (const QoreTypeInfo* arg : hp->getTypeArgs()) {
                    pending.emplace_back(arg, true);
                }
            }
        } else if (const QoreComplexCodeTypeInfo* cti = QoreTypeInfo::getComplexCodeType(ti)) {
            pending.emplace_back(cti->getReturnType(), in_class_args);
            for (const QoreTypeInfo* param : cti->getParamTypes()) {
                pending.emplace_back(param, in_class_args);
            }
        } else {
            pending.emplace_back(QoreTypeInfo::getReturnComplexHashOrNothing(ti), in_class_args);
            pending.emplace_back(QoreTypeInfo::getReturnComplexListOrNothing(ti), in_class_args);
            pending.emplace_back(QoreTypeInfo::getReturnComplexReferenceOrNothing(ti), in_class_args);
        }
    }
}

//! leaves the type parameters open that the calls through \a target bind to types that are not known here
/** A call binds a type parameter to the type of the value that it gives.  The type that the inference found is that
    type only if it is an explicit type argument, or if no parameter of the signature contains the type parameter (its
    default type, its bound or auto), unless that names a type parameter of a class whose type arguments are not known.

    Otherwise a default type or a bound says nothing about the call, and a declared type accepts values of other types:
    an object of the class Child given as a Parent, an integer given as a float, or an enum value given as an integer.
    That is enough to compare a return type U or list<U>, but not a type argument of a class or hashdecl, which must be
    the same type: Box<Child> is no Box<Parent>.  A type parameter that is left open is bound to itself, as without an
    inference.

    @param sig the signature of the variant
    @param target the typed callable type
    @param receiver the type of the object, or of the class of a static method, or nullptr
    @param num_explicit the number of explicit type arguments
    @param from_target true if the parameter types of \a target were used for the inference
    @param inst the type arguments of the inference
*/
static void qore_open_call_type_args(const UserSignature* sig, const QoreComplexCodeTypeInfo* target,
        const QoreTypeInfo* receiver, size_t num_explicit, bool from_target, QoreTypeParamInstantiation& inst) {
    const type_vec_t& arg_types = target->getParamTypes();
    const size_t count = inst.type_args.size();
    std::vector<bool> in_params(count, false);
    std::vector<bool> in_class_args(count, false);
    type_vec_t declared(count, nullptr);
    for (size_t i = 0, e = sig->numParams(); i < e; ++i) {
        qore_find_signature_type_params(sig, sig->getParamTypeInfo(i), in_params);
        if (from_target && i < arg_types.size()) {
            qore_infer_signature_type_args_from_type(sig,
                qore_substitute_type_params_if_needed(sig->getParamTypeInfo(i), receiver), arg_types[i], declared);
        }
    }
    qore_find_signature_type_params(sig, sig->getReturnTypeInfo(), in_class_args, true);
    for (size_t i = num_explicit; i < count; ++i) {
        // without a receiver, nothing says which type a type parameter of the class in the default type or bound is
        const bool unknown_class_arg = !receiver
            && (qore_type_contains_type_parameter(sig->getTypeParameterDefaultTypeInfo(i))
                || qore_type_contains_type_parameter(sig->getTypeParameterBoundTypeInfo(i)));
        if (unknown_class_arg || (in_params[i] && (!declared[i] || in_class_args[i]))) {
            inst.type_args[i] = sig->getTypeParameterType(i);
        }
    }
}

//! keeps the Program of a variant from releasing the declarations that the variant's signature names
/** The holder only reads types and takes references: it runs no Qore code, initializes no class and releases no
    declaration while the hold is taken
*/
class QoreSignatureProgramHold {
public:
    DLLLOCAL explicit QoreSignatureProgramHold(qore_program_private* pgm) : pgm(pgm) {
#ifdef DEBUG
        // the hold takes the Program's lock, and its teardown waits for the hold
        assert(!qore_dbg_program_plock_held());
#endif
        hold = pgm->tryHoldForSignature();
    }

    DLLLOCAL ~QoreSignatureProgramHold() {
        if (hold == QoreProgramCreationHold::Held) {
            pgm->releaseCompileHold();
        }
    }

    DLLLOCAL QoreSignatureProgramHold(const QoreSignatureProgramHold&) = delete;
    DLLLOCAL QoreSignatureProgramHold& operator=(const QoreSignatureProgramHold&) = delete;

    //! returns false if the Program was deleted
    DLLLOCAL explicit operator bool() const {
        return hold != QoreProgramCreationHold::Deleted;
    }

    //! returns true if a hold was taken: the deletion of the Program's data has not started and waits for the hold
    DLLLOCAL bool isHeld() const {
        return hold == QoreProgramCreationHold::Held;
    }

private:
    qore_program_private* pgm;
    QoreProgramCreationHold hold;
};

void QoreSignatureTypeAccess::initProgram(const AbstractQoreFunctionVariant& v) {
    const UserVariantBase* uvb = v.getUserVariantBase();
    if (uvb && uvb->pgm) {
        pgm = qore_program_private::get(*uvb->pgm);
    }
}

void QoreSignatureTypeAccess::releaseRefs() noexcept {
    {
        // the Program itself keeps the declarations until its data are deleted: with the hold, the release only
        // decrements the counts
        QoreSignatureProgramHold hold(pgm);
        if (hold.isHeld()) {
            refs.clear();
            return;
        }
    }
    // the release can free the declarations with their code, and the caller of the type check can hold locks
    refs.defer();
}

const QoreTypeInfo* QoreSignatureTypeAccess::getCodeTypeSlow() const {
    if (!pgm) {
        return sig->getRuntimeCodeTypeInfo();
    }
    QoreSignatureProgramHold hold(pgm);
    return hold ? sig->getRuntimeCodeTypeInfo() : codeTypeInfo;
}

bool QoreSignatureTypeAccess::refTypesSlow() {
    // one hold covers collecting the types of the signature, taking the type lock, and referencing their declarations
    QoreSignatureProgramHold hold(pgm);
    if (!hold) {
        return false;
    }
    // a variant with a Program has a user signature; the type of a type parameter does not lead to its default type
    // and its bound
    const UserSignature* usig = static_cast<const UserSignature*>(sig);
    const unsigned nparams = sig->numParams();
    const size_t ntypeparams = usig->getTypeParameterCount();
    const size_t max_types = 1 + static_cast<size_t>(nparams) + 2 * ntypeparams;
    const QoreTypeInfo* stack_types[16];
    type_vec_t heap_types;
    const QoreTypeInfo** types = stack_types;
    if (max_types > sizeof(stack_types) / sizeof(stack_types[0])) {
        heap_types.resize(max_types);
        types = heap_types.data();
    }
    size_t count = 0;
    auto push = [&](const QoreTypeInfo* ti) {
        if (ti) {
            types[count++] = ti;
        }
    };
    push(sig->getReturnTypeInfo());
    for (unsigned i = 0; i < nparams; ++i) {
        push(sig->getParamTypeInfo(i));
    }
    for (size_t i = 0; i < ntypeparams; ++i) {
        push(usig->getTypeParameterDefaultTypeInfo(i));
        push(usig->getTypeParameterBoundTypeInfo(i));
    }
    if (count) {
        refs.addMortalParts(types, count);
    }
    referenced = true;
    return true;
}

//! returns true if \a target accepts the signature of \a variant with the type arguments of a call made through it
static bool qore_code_type_accepts_variant(const QoreComplexCodeTypeInfo* target,
        const AbstractQoreFunctionVariant* variant, QoreSignatureTypeAccess& access, const QoreTypeInfo* receiver,
        const type_vec_t* explicit_type_args) {
    const AbstractFunctionSignature* sig = variant->getSignature();
    const QoreTypeInfo* ti = access.getCodeType();
    // the common case: the callable has this type
    if (ti == target) {
        return true;
    }
    const QoreComplexCodeTypeInfo* bound = nullptr;
    const bool generic = qore_type_contains_type_parameter(ti);
    if (access.isGuarded()) {
        // the typed callable type has the types of the signature; the types of the signature itself are read only for
        // an inference, or if there is no typed callable type
        bound = QoreTypeInfo::getComplexCodeType(ti);
        if ((generic || !bound) && !access.refTypes()) {
            return false;
        }
    }
    if (generic) {
        // the type arguments of the object, and those of a generic method, which a call infers from its arguments: here
        // from the types that the calls through the target type give, as far as these say which type it is; the other
        // type parameters of the method stay as they are, and the call decides
        QoreTypeParamInstantiation inst;
        bool inferred = sig->declaresTypeParameters()
            && qore_infer_signature_type_args(variant, target->getParamTypes(), nullptr, receiver, &inst,
                explicit_type_args);
        const bool from_target = inferred;
        // explicit type arguments that the types of those calls contradict are the type arguments nevertheless
        if (!inferred && explicit_type_args && sig->declaresTypeParameters()) {
            inferred = qore_infer_signature_type_args(variant, type_vec_t(), nullptr, receiver, &inst,
                explicit_type_args);
        }
        if (inferred) {
            qore_open_call_type_args(qore_get_variant_generic_signature(variant), target, receiver,
                explicit_type_args ? explicit_type_args->size() : 0, from_target, inst);
        }
        bound = QoreTypeInfo::getComplexCodeType(qore_substitute_type_params_if_needed(ti, receiver,
            inferred ? &inst : nullptr));
        if (bound == target) {
            return true;
        }
    }
    return target->isSignatureCompatible(sig, bound, variant->hasVarargs());
}

bool QoreFunction::callAcceptsCodeType(const QoreComplexCodeTypeInfo* target, const qore_class_private* cctx,
        const QoreTypeInfo* receiver, const QoreTypeParamInstantiation* explicit_inst) const {
    const QoreClass* cls = getClass();
    const type_vec_t* explicit_type_args = explicit_inst ? &explicit_inst->type_args : nullptr;
    const bool single = hasSingleCallVariant();
    // whether a variant matches every call only says if the classes after its own are searched: not asked for a function
    // or a method without other classes to search
    const bool more_classes = ilist.size() > 1;
    // without a class context in the reference, the code that makes the call decides which variants it can select;
    // asked lazily for this function only when the shadowing check needs it (-1 = unknown, 0 = false, 1 = true)
    int8_t same_variants = (!cls || cctx) ? 1 : -1;
    // parse options serve only the noop-variant test below; read lazily only if a candidate carries a noop flag
    bool have_ppo = false;
    QoreParseOptions ppo;
    bool has_candidate = false;
    QoreCallCandidates candidates(ilist, qore_call_variant_class_ctx(cls ? qore_class_private::get(*cls) : nullptr,
        cctx));
    while (const QoreFunction* f = candidates.next()) {
        // true if a variant of the class matches every call through the target type
        bool every_call = false;
        for (const AbstractQoreFunctionVariant* v : f->vlist) {
            if (!candidates.canSelect(f, v)) {
                continue;
            }
            // also for a noop variant: code with other parse options, which selects it, can call the reference
            has_candidate = true;
            const int64 vflags = v->getFlags();
            if (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP)) {
                if (!have_ppo) {
                    ppo = runtime_get_parse_options();
                    have_ppo = true;
                }
                if (qore_runtime_skip_noop_variant(v->getParseOptions(ppo), vflags)) {
                    continue;
                }
            }
            if ((vflags & QCF_NO_PARTIAL_ARGS) && !target->hasVarArgs()
                    && qore_partial_call_args(v->getSignature(), target->getParamTypes().size())) {
                continue;
            }
            QoreSignatureTypeAccess access(*f, *v);
            if (qore_code_type_accepts_variant(target, v, access, receiver, explicit_type_args)) {
                return true;
            }
            // the only variant that a call can select
            if (single) {
                return false;
            }
            if (!every_call && more_classes) {
                if (same_variants < 0) {
                    same_variants = !hasNonPublicMethodVariants() ? 1 : 0;
                }
                if (same_variants && access.refTypes()
                        && qore_variant_takes_code_type_calls(v, target, receiver, explicit_type_args)) {
                    every_call = true;
                }
            }
        }
        // the search of a call ends with the first class that has a variant that matches: a call through the target
        // type cannot select a variant of a class after this one
        if (every_call) {
            return false;
        }
    }
    // without a variant that a call can select, the call raises the exception that says why
    return !has_candidate;
}

bool QoreFunction::hasNonPublicMethodVariants() const {
    if (!getClass()) {
        return false;
    }
    for (const auto& entry : ilist) {
        if (entry.access() != Public) {
            return true;
        }
        for (const AbstractQoreFunctionVariant* v : entry.func->vlist) {
            if (skip_method_variant(entry.func, v, nullptr, false)) {
                return true;
            }
        }
    }
    return false;
}

const AbstractQoreFunctionVariant* QoreFunction::getSinglePositionalMethodVariant(unsigned nargs) const {
    if (numVariants() != 1) {
        return nullptr;
    }
    const AbstractQoreFunctionVariant* own = first();
    if (!hasInheritedVariants()) {
        return own;
    }

    const MethodVariantBase* method = own->getMethodVariantBase();
    const UserVariantBase* user = own->getUserVariantBase();
    if (!user || !method || method->getAccess() != Public || method->isAbstract()
            || (own->getFlags() & QCF_RUNTIME_NOOP) || hasGenericClassAncestor()) {
        return nullptr;
    }
    const UserSignature* sig = user->getUserSignature();
    if (sig->numParams() != nargs || sig->declaresTypeParameters() || sig->needsTypeParameterSubstitution()) {
        return nullptr;
    }
    // runtimeFindVariant() stops at the first class with a match. A zero-parameter method always matches a
    // zero-argument call. For typed calls, an ancestor with the same positional acceptance cannot win instead.
    if (!nargs) {
        return own;
    }
    for (size_t i = 1; i < ilist.size(); ++i) {
        const QoreFunction* parent = ilist[i].func;
        if (static_cast<const MethodFunctionBase*>(parent)->isAbstract()) {
            continue;
        }
        for (const auto* variant : parent->vlist) {
            if (variant->getMethodVariantBase()->isAbstract()) {
                continue;
            }
            const UserVariantBase* inherited = variant->getUserVariantBase();
            const UserSignature* other = inherited ? inherited->getUserSignature() : nullptr;
            if (!other || other->numParams() != nargs || other->declaresTypeParameters()
                    || other->needsTypeParameterSubstitution()) {
                return nullptr;
            }
            for (unsigned n = 0; n < nargs; ++n) {
                if (other->getParamTypeInfo(n) != sig->getParamTypeInfo(n) || other->hasDefaultArg(n)
                        || other->getParameterPolicy(n).needsFilter() || sig->getParameterPolicy(n).needsFilter()) {
                    return nullptr;
                }
            }
        }
    }
    return own;
}

QORE_INTERN_NOINLINE void QoreFunction::noteAncestor(const QoreFunction& ancestor) {
    const QoreClass* qc = ancestor.getClass();
    if (qc && qc->hasTypeParameters()) {
        has_generic_class_ancestor = true;
    }
}

// finds a variant at runtime
const AbstractQoreFunctionVariant* QoreFunction::runtimeFindVariant(ExceptionSink* xsink, const type_vec_t& args,
        const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const QoreTypeParamInstantiation* explicit_type_param_inst,
        unsigned variant_filter) const {
    if (type_param_inst) {
        type_param_inst->clear();
    }
    int match = -1;

    const AbstractQoreFunctionVariant* variant = nullptr;

    //printd(5, "QoreFunction::runtimeFindVariant() this: %p %s%s%s() vlist: %d ilist: %d args: %p (%d)\n", this,
    //    className() ? className() : "", className() ? "::" : "", getName(), vlist.size(), ilist.size(),
    //    args.size());

    const QoreFunction* aqf = nullptr;
    AbstractFunctionSignature* sig = nullptr;

    // parent class while iterating
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;

    QoreParseOptions ppo = runtime_get_parse_options();
    const unsigned refusals = qore_get_type_refusals();

    // iterate through inheritance list
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        // issue #3070: skip abstract methods
        if (last_class && static_cast<const MethodFunctionBase*>(aqf)->isAbstract()) {
            continue;
        }

        //printd(5, "QoreFunction::runtimeFindVariant() this: %p %s%s%s(...) size: %d last_class: %p ctx: %p: %s\n", this, aqf->className() ? aqf->className() : "", className() ? "::" : "", getName(), ilist.size(), last_class, class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a");

        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            // skip if the variant is not accessible or abstract
            if (last_class
                && (skip_method_variant(aqf, *i, class_ctx, internal_access)
                    || static_cast<const MethodVariantBase*>(*i)->isAbstract())) {
                    continue;
            }
            if (variant_filter && skipFilteredVariant(variant_filter, *i)) {
                continue;
            }

            // get runtime parse options
            QoreParseOptions po = (*i)->getParseOptions(ppo);

            int64 vflags = (*i)->getFlags();

            // ignore "runtime noop" variants if necessary
            if (qore_runtime_skip_noop_variant(po, vflags))
                continue;

            sig = (*i)->getSignature();
            assert(sig);

            QoreTypeParamInstantiation candidate_inst;
            if (!qore_infer_signature_type_args(*i, args, nullptr, receiver_type_info, &candidate_inst, nullptr,
                    explicit_type_param_inst)) {
                continue;
            }

            //printd(5, "QoreFunction::runtimeFindVariant() this: %p %s(%s) args: %d class: %s class_ctx: %p '%s' nparams: %d\n", this, getName(), sig->getSignatureText(), args.size(), aqf->className() ? aqf->className() : "n/a", class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a", sig->numParams());

            // issue 1507: ensure that calls with no arguments and no params are considered a perfect match
            if (args.empty() && !sig->numParams()) {
                variant = *i;
                if (type_param_inst) {
                    *type_param_inst = std::move(candidate_inst);
                }
                break;
            }

            // skip variants with signatures a different number of arguments than provided
            if (sig->numParams() != args.size()) {
                continue;
            }

            int count = 0;
            bool ok = true;
            bool needs_type_param_substitution = sig->needsTypeParameterSubstitution();
            for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                const QoreTypeInfo* t = needs_type_param_substitution
                    ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver_type_info,
                        &candidate_inst)
                    : sig->getParamTypeInfo(pi);
                const QoreTypeInfo* a = args[pi];

                int rc = QoreTypeInfo::runtimeTypeMatch(t, a);
                //printd(5, "QoreFunction::runtimeFindVariant() '%s' %d ('%s' <=> %s'): rc: %d\n", sig->getSignatureText(), pi, QoreTypeInfo::getName(t), QoreTypeInfo::getName(a), rc);
                if (rc < QTI_WILDCARD) {
                    qore_note_refused_type(t);
                    ok = false;
                    break;
                }
                count += rc;
            }
            if (!ok) {
                continue;
            }

            //printd(5, "QoreFunction::runtimeFindVariant() variant: %p count: %d match: %d (%s)\n", variant, count, match, sig->getSignatureText());
            if (count > match) {
                variant = *i;
                if (type_param_inst) {
                    *type_param_inst = std::move(candidate_inst);
                }
                match = count;
            }
        }
        // issue 1229: stop searching the class hierarchy if a match found
        if (variant)
            break;
    }
    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        qore_raise_variant_type_refusal(xsink, this);
        return nullptr;
    }
    return checkVariant(xsink, args, class_ctx, aqf, last_class, internal_access, ppo, variant, receiver_type_info,
        explicit_type_param_inst, variant_filter);
}

DLLLOCAL const AbstractQoreFunctionVariant* QoreFunction::checkVariantDomain(ExceptionSink* xsink,
        const QoreParseOptions& ppo, const AbstractQoreFunctionVariant* variant) const {
    // check the functional domains of the variant; a type-based lookup is made by the code running, so the domains that
    // its module declares are allowed if it is the module's own code (see qore_relieve_module_declared_domains(),
    // qore#8634)
    // the decision is only taken for a variant with domains, as most have none
    if (int64 vflags = variant->getFunctionality()) {
        QoreProgram* pgm = ::getProgram();
        const QoreCallerCode code = runtime_caller_code_program(pgm);
        if (int64 denied = qore_get_variant_denied_domains_intern(variant, vflags, ppo, nullptr, &code, &code, pgm,
                nullptr)) {
            raise_invalid_function_access(xsink, this, variant, denied);
            return nullptr;
        }
    }

    assert(!(variant->getParseOptions(ppo) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS))
        || !(variant->getFlags() & QCF_RUNTIME_NOOP));
    return variant;
}

const AbstractQoreFunctionVariant* QoreFunction::checkVariant(ExceptionSink* xsink, const type_vec_t& args,
        const qore_class_private* class_ctx, const QoreFunction* aqf, const qore_class_private* last_class,
        bool internal_access, const QoreParseOptions& ppo, const AbstractQoreFunctionVariant* variant,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* explicit_type_param_inst,
        unsigned variant_filter) const {
    if (!variant) {
        QoreStringNode* desc = new QoreStringNode("no variant matching '");
        do_call_str(*desc, this, args, nullptr, receiver_type_info, true);
        desc->concat("' can be found; ");
        desc->concat("the following variants are defined:");

        last_class = nullptr;
        internal_access = false;

        // add variants tested
        // iterate through inheritance list
        for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
            aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
            if (!aqf)
                break;

            for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
                // skip if the variant is not accessible or abstract
                if (last_class
                    && (skip_method_variant(aqf, *i, class_ctx, internal_access)
                        || static_cast<const MethodVariantBase*>(*i)->isAbstract())) {
                        continue;
                }
                // a variant that the filter excludes is not shown to the caller
                if (variant_filter && skipFilteredVariant(variant_filter, *i)) {
                    continue;
                }
                desc->concat("\n   ");
                QoreTypeParamInstantiation candidate_inst;
                const QoreTypeParamInstantiation* display_inst =
                    get_runtime_display_type_param_inst(*i, args, receiver_type_info, candidate_inst,
                        explicit_type_param_inst);
                add_variant_call_signature(*desc, *i, aqf->className(), getName(), (*i)->getSignature(),
                    receiver_type_info, display_inst, true);
            }
        }
        xsink->raiseException("VARIANT-MATCH-ERROR", desc);
    } else {
        variant = checkVariantDomain(xsink, ppo, variant);
    }

    //printd(5, "QoreFunction::checkVariant() this: %p %s() returning %p %s(%s) class: %s\n", this, getName(),
    //    variant, getName(), variant ? variant->getSignature()->getSignatureText() : "n/a",
    //    variant && aqf && aqf->className() ? aqf->className() : "n/a");

    return variant;
}

// finds a variant at runtime
const AbstractQoreFunctionVariant* QoreFunction::runtimeFindExactVariant(ExceptionSink* xsink, const type_vec_t& args,
        const qore_class_private* class_ctx) const {
    const AbstractQoreFunctionVariant* variant = nullptr;

    //printd(5, "QoreFunction::runtimeFindExactVariant() this: %p %s%s%s() vlist: %d ilist: %d args: %p (%d)\n", this,
    //    className() ? className() : "", className() ? "::" : "", getName(), vlist.size(), ilist.size(), args.size());

    const QoreFunction* aqf = nullptr;
    AbstractFunctionSignature* sig = nullptr;

    // parent class while iterating
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;

    QoreParseOptions ppo = runtime_get_parse_options();

    // iterate through inheritance list
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        // issue #3070: skip abstract methods
        if (last_class && static_cast<const MethodFunctionBase*>(aqf)->isAbstract()) {
            continue;
        }

        //printd(5, "QoreFunction::runtimeFindExactVariant() this: %p %s%s%s(...) size: %d last_class: %p ctx: %p: "
        //    "%s\n", this, aqf->className() ? aqf->className() : "", className() ? "::" : "", getName(),
        //    ilist.size(), last_class, class_ctx, class_ctx ? class_ctx->name.c_str() : "n/a");

        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            // skip if the variant is not accessible or abstract
            if (last_class
                && (skip_method_variant(aqf, *i, class_ctx, internal_access)
                    || static_cast<const MethodVariantBase*>(*i)->isAbstract())) {
                    continue;
            }

            // get runtime parse options
            QoreParseOptions po = (*i)->getParseOptions(ppo);

            int64 vflags = (*i)->getFlags();

            // ignore "runtime noop" variants if necessary
            if (qore_runtime_skip_noop_variant(po, vflags))
                continue;

            sig = (*i)->getSignature();
            assert(sig);

            //printd(5, "QoreFunction::runtimeFindExactVariant() this: %p %s(%s) args: %d class: %s class_ctx: "
            //    "%p '%s' nparams: %d\n", this, getName(), sig->getSignatureText(), args.size(),
            //    aqf->className() ? aqf->className() : "n/a", class_ctx,
            //    class_ctx ? class_ctx->name.c_str() : "n/a", sig->numParams());

            // issue 1507: ensure that calls with no arguments and no params are considered a perfect match
            if (args.empty() && !sig->numParams()) {
                variant = *i;
                break;
            }

            // skip variants with signatures a different number of arguments than provided
            if (sig->numParams() != args.size())
                continue;

            bool ok = true;
            for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
                const QoreTypeInfo* a = args[pi];
                if (t == a || (!t && a == anyTypeInfo))
                    continue;
                ok = false;
                break;
            }
            if (!ok)
                continue;

            variant = *i;
        }
        // issue 1229: stop searching the class hierarchy if a match found
        if (variant)
            break;
    }
    return checkVariant(xsink, args, class_ctx, aqf, last_class, internal_access, ppo, variant);
}

//! Returns the return type of the chosen variant of a call that is resolved at run time, for the union of the return
//! types of the variants that it can be resolved to (QoreFunction::parseOtherVariantMayMatch())
/** The type parameters of a generic variant are substituted with the instantiation of the call and its receiver,
    which the deferred call does not keep; a return type with a type parameter that cannot be substituted gives no type
*/
static const QoreTypeInfo* qore_deferred_chosen_return_type(const AbstractQoreFunctionVariant* chosen,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_inst) {
    const QoreTypeInfo* rt = chosen->parseGetReturnTypeInfo();
    if (!qore_type_contains_type_parameter(rt)) {
        return rt;
    }
    rt = qore_substitute_type_params_if_needed(rt, receiver_type_info, type_param_inst);
    return qore_type_contains_type_parameter(rt) ? nullptr : rt;
}

const AbstractQoreFunctionVariant* QoreFunction::parseFindVariantNamed(const QoreProgramLocation* loc,
        const type_vec_t& argTypeInfo, const name_vec_t& argNames, const qore_class_private* class_ctx,
        int& err, QoreNamedArgBinding& binding, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const type_vec_t* explicit_type_args,
        const arg_value_vec_t* args_with_value,
        const QoreTypeInfo** deferred_rt, bool allow_runtime_names,
        const type_vec_t* declared_arg_types) const {
    if (type_param_inst) {
        type_param_inst->clear();
    }
    // the first variant that the arguments could be bound to, for a call resolved at run time
    const AbstractQoreFunctionVariant* first_bound = nullptr;
    NamedArgCandidateBinding first_binding;
    int score_len = -1;
    int score = -1;
    int max_score = -1;
    int pmatch = -1;
    int nperfect = -1;
    int score_quality = -1;
    bool best_all_container_exact = false;
    int max_boost_score = -1;
    int max_nonexact_boost_score = -1;
    int omitted_defaultable = -1;
    unsigned npv = 0;

    const AbstractQoreFunctionVariant* variant = nullptr;
    const AbstractQoreFunctionVariant* pvariant = nullptr;
    NamedArgCandidateBinding best_binding;
    QoreTypeParamInstantiation best_type_param_inst;
    // variants without type parameters are candidates of a call with explicit type arguments that a generic variant
    // takes, as at run time (issue #6152)
    const bool keep_plain = explicit_type_args && !explicit_type_args->empty()
        && parseHasExplicitTypeArgsVariant(class_ctx, explicit_type_args, receiver_type_info);

    QoreFunction* aqf = nullptr;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    QoreParseOptions po = parse_get_parse_options();
    bool runtime_match = false;
    bool has_possible_match = false;
    QoreProgram* pgm = getProgram();
    int accessible_cnt = 0;
    int named_callable_cnt = 0;
    int unsupported_cnt = 0;
    int varargs_only_cnt = 0;
    // set if no variant is selected because another one matches the arguments exactly as well (a tie); otherwise a
    // variant that matches worse leaves the selection to the resolution at run time, as for positional arguments
    bool tie = false;
    NamedArgBindFailure best_failure;
    const unsigned refusals = qore_get_type_refusals();

    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        assert(!aqf->vlist.empty());

        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                continue;
            }

            AbstractFunctionSignature* sig = (*i)->getSignature();
            int64 vflags = (*i)->getFlags();
            bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }

            ++accessible_cnt;
            if (!(*i)->isNamedCallable()) {
                ++unsupported_cnt;
                continue;
            }

            bool uses_extra_args = (*i)->hasVarargs();
            if (uses_extra_args && !sig->numParams()) {
                ++varargs_only_cnt;
                continue;
            }

            ++named_callable_cnt;

            NamedArgCandidateBinding cb;
            NamedArgBindFailure bind_failure;
            if (!bind_named_call_args(sig, argTypeInfo, argNames, cb, bind_failure)) {
                if (best_failure.reason == NamedArgBindFailureReason::None
                        || bind_failure.reason == NamedArgBindFailureReason::OverwritesPositional) {
                    best_failure = std::move(bind_failure);
                }
                continue;
            }

            QoreTypeParamInstantiation candidate_inst;
            // a bound that nothing binds at parse time is checked when the call runs, which selects the variant
            // then (issue #6155)
            bool bound_deferred = false;
            if (!qore_parse_infer_candidate_type_args(*i, cb.arg_types, &cb.supplied, receiver_type_info,
                    &candidate_inst, explicit_type_args, keep_plain, bound_deferred)) {
                continue;
            }
            // a variant that takes all its parameters or none does not match a call that gives some of them
            // (qore#7990); it is skipped before the first binding is recorded, which a call resolved at run time keeps
            if (((*i)->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_named_call_args(sig, cb.supplied)) {
                continue;
            }
            if (!first_bound) {
                first_bound = *i;
                first_binding = cb;
            }

            if ((int)(sig->numParams() * QTI_IDENT) < score) {
                continue;
            }

            int variant_pmatch = 0;
            int pscore = 0;
            int max_pscore = 0;
            int variant_nperfect = 0;
            int pquality = 0;
            bool variant_all_container_exact = true;
            bool variant_runtime_match = bound_deferred;
            bool variant_soft_match = false;
            bool ok = true;
            bool needs_type_param_substitution = sig->needsTypeParameterSubstitution();
            // with only one variant, binding by name cannot depend on the argument types: an argument whose type
            // is only known at runtime is bound by name here and type-checked at runtime like a positional
            // argument, so only multi-variant targets need a runtime-resolved variant
            bool single_variant = ilist.size() == 1 && aqf->vlist.singular();
            // true if no parameter of the variant has a type (see qore_untyped_variant_cannot_win())
            bool variant_untyped = true;

            for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                const QoreTypeInfo* t = needs_type_param_substitution
                    ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver_type_info,
                        &candidate_inst)
                    : sig->getParamTypeInfo(pi);
                if (QoreTypeInfo::hasType(t)) {
                    variant_untyped = false;
                }
                bool pos_supplied = pi < cb.supplied.size() && cb.supplied[pi];
                const QoreTypeInfo* a = pos_supplied && pi < cb.arg_types.size() ? cb.arg_types[pi] : nullptr;
                bool pos_has_arg = pos_supplied && QoreTypeInfo::hasType(a);

                qore_type_result_e rc = QTI_UNASSIGNED;
                qore_type_result_e max_rc = QTI_UNASSIGNED;
                int param_quality = 0;
                bool param_container_rank = false;
                // a parameter skipped by the call takes its default or NOTHING whatever its declared type,
                // including auto and untyped parameters
                if (!pos_supplied) {
                    if (sig->hasDefaultArg(pi)) {
                        rc = max_rc = QTI_IGNORE;
                    } else {
                        a = nothingTypeInfo;
                    }
                } else if (QoreTypeInfo::hasType(t)) {
                    if (sig->hasDefaultArg(pi)
                            && (QoreTypeInfo::isType(a, NT_NOTHING)
                                || (QoreTypeInfo::isType(a, NT_NULL)
                                    && qore_is_non_optional_soft_type(t)))) {
                        rc = max_rc = QTI_IDENT;
                        param_quality = QTI_IDENT;
                    } else if (!pos_has_arg) {
                        variant_runtime_match = true;
                        if (!single_variant) {
                            break;
                        }
                        // the argument is type-checked at runtime
                        rc = max_rc = QTI_AMBIGUOUS;
                        param_quality = QTI_AMBIGUOUS;
                    }
                }

                if (rc == QTI_UNASSIGNED) {
                    bool may_not_match = false;
                    bool may_need_filter = false;
                    rc = QoreTypeInfo::parseAcceptsCallArg(t, qore_variant_match_arg_type(t, a), may_not_match,
                        may_need_filter, max_rc, param_quality, param_container_rank, true);
                    if (may_not_match) {
                        variant_soft_match = true;
                        variant_runtime_match = true;
                        if (rc == QTI_IDENT) {
                            ++variant_nperfect;
                        }
                    } else if (rc == QTI_IDENT) {
                        ++variant_nperfect;
                    }
                }

                if (rc == QTI_NOT_EQUAL) {
                    qore_note_refused_type(t);
                    ok = false;
                    if (ilist.size() == 1 && aqf->vlist.singular() && qore_program_ops(pgm).getParseExceptionSink()) {
                        return doSingleVariantTypeException(loc, pi, *i, aqf->className(), getName(), sig, t, a,
                            receiver_type_info, &candidate_inst);
                    }
                    break;
                }

                ++variant_pmatch;
                if (rc != QTI_IGNORE && pos_has_arg) {
                    pscore += rc;
                    pquality += param_quality;
                    if (rc != QTI_IDENT && !param_container_rank) {
                        variant_all_container_exact = false;
                    }
                    // parseAcceptsCallArg() returns a max_rc that is at least rc, so it only has to be set when unassigned
                    assert(max_rc == QTI_UNASSIGNED || max_rc >= rc);
                    if (max_rc == QTI_UNASSIGNED) {
                        max_rc = rc;
                    }
                    max_pscore += max_rc;
                }
            }

            if (variant_runtime_match && !single_variant) {
                runtime_match = true;
                variant = nullptr;
                break;
            }

            if (!ok) {
                continue;
            }

            if ((sig->numParams() < cb.arg_types.size()) && !uses_extra_args && strict_args
                    && check_extra_args(sig, cb.arg_types)) {
                continue;
            }


            if (!npv) {
                pvariant = variant;
            } else {
                pvariant = nullptr;
            }
            ++npv;

            const bool use_container_quality = best_all_container_exact && variant_all_container_exact;
            bool better = false;
            if (pscore > score && max_pscore >= max_score) {
                better = true;
            } else if (pscore == score) {
                if (variant_nperfect > nperfect) {
                    better = true;
                } else if (variant_nperfect == nperfect) {
                    if (use_container_quality && pquality > score_quality) {
                        better = true;
                    } else if (!use_container_quality || pquality == score_quality) {
                        if (omitted_defaultable == -1 || cb.omitted_defaultable < omitted_defaultable) {
                            better = true;
                        } else if (cb.omitted_defaultable == omitted_defaultable
                                && (score_len == -1 || sig->numParams() < static_cast<unsigned>(score_len))) {
                            better = true;
                        }
                    }
                }
            }

            if (better) {
                if (variant_pmatch < pmatch
                        || (pscore > score && max_boost_score >= pscore)
                        || (pscore == score && max_boost_score > max_pscore)
                        || (pscore == score && !use_container_quality && max_boost_score > pscore)
                        || (pscore == score && variant_nperfect == nperfect && !use_container_quality
                            && pquality < score_quality)
                        || max_nonexact_boost_score >= max_pscore) {
                    variant = nullptr;
                    runtime_match = true;
                    break;
                }
                pmatch = variant_pmatch;
                score = pscore;
                max_score = max_pscore;
                nperfect = variant_nperfect;
                score_quality = pquality;
                best_all_container_exact = variant_all_container_exact;
                score_len = sig->numParams();
                omitted_defaultable = cb.omitted_defaultable;
                variant = *i;
                tie = false;
                best_type_param_inst = candidate_inst;
                best_binding = std::move(cb);
            } else if (variant_pmatch && (variant_pmatch >= pmatch || max_pscore >= max_score)
                    && !qore_untyped_variant_cannot_win(variant, variant_untyped, variant_pmatch, pmatch, max_pscore,
                        score, 0)
                    && !(variant && !variant_soft_match && use_container_quality && pscore == score
                        && variant_nperfect == nperfect && pquality < score_quality && max_pscore <= max_score)) {
                if (variant_soft_match && variant) {
                    has_possible_match = true;
                } else {
                    if (pscore == score && max_pscore == max_score && variant_nperfect == nperfect
                            && pquality == score_quality) {
                        tie = true;
                    }
                    variant = nullptr;
                    pmatch = variant_pmatch;
                    // the match is ambiguous and is resolved at runtime: score_len keeps the length of the best
                    // match, so that a later variant matching no better than the variants seen so far is not
                    // selected at parse time when the runtime match would select another one
                }
            }
            if (max_pscore > pscore && max_pscore > max_boost_score) {
                max_boost_score = max_pscore;
            }
            if (!variant_all_container_exact && max_pscore > pscore && max_pscore > max_nonexact_boost_score) {
                max_nonexact_boost_score = max_pscore;
            }
        }

        // Finish the class first: a later variant can break a tie. If several candidates remain
        // and no winner is known, a better score in a parent must not decide the call (qore#9774).
        if (!variant && npv > 1 && std::next(aqfi) != aqfe) {
            runtime_match = true;
            if (type_param_inst) {
                type_param_inst->clear();
            }
        }
        if (variant || runtime_match) {
            break;
        }
    }

    assert(!(runtime_match && variant));

    // a parameter with a type that could not be made takes no value: the variant is chosen when the call runs
    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        variant = pvariant = nullptr;
        runtime_match = true;
    }
    if (!variant && has_possible_match && !runtime_match) {
        runtime_match = true;
    }

    if (!variant && pvariant) {
        variant = pvariant;
    } else if (!variant && !runtime_match && pmatch == -1 && qore_program_ops(pgm).getParseExceptionSink()) {
        name_vec_t accessibleParamNames;
        if (named_callable_cnt) {
            last_class = 0;
            internal_access = false;
            for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
                aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
                if (!aqf) {
                    break;
                }

                for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
                    if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                        continue;
                    }
                    bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
                    if (strict_args && ((*i)->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                        continue;
                    }
                    if (!(*i)->isNamedCallable()) {
                        continue;
                    }
                    AbstractFunctionSignature* sig = (*i)->getSignature();
                    if ((*i)->hasVarargs() && !sig->numParams()) {
                        continue;
                    }

                    const name_vec_t& names = sig->getParamNames();
                    for (const auto& name : names) {
                        if (!name.empty() && std::find(accessibleParamNames.begin(), accessibleParamNames.end(), name)
                                == accessibleParamNames.end()) {
                            accessibleParamNames.push_back(name);
                        }
                    }
                }
            }
        }

        QoreStringNode* desc = new QoreStringNode("no variant matching named call '");
        do_named_call_str(*desc, this, argTypeInfo, argNames, explicit_type_args, receiver_type_info);
        desc->concat("' can be found; ");
        const char* errcode = "PARSE-TYPE-ERROR";
        if (!accessible_cnt) {
            desc->concat("no variants were accessible in this context");
        } else if (!named_callable_cnt) {
            errcode = "NAMED-CALL-NOT-SUPPORTED";
            if (unsupported_cnt) {
                desc->concat("accessible builtin variants have not opted in to named arguments with QCF_NAMED_ARGS");
                if (varargs_only_cnt) {
                    desc->concat("; varargs-only variants cannot accept named arguments");
                }
            } else if (varargs_only_cnt) {
                desc->concat("varargs-only variants cannot accept named arguments because there are no fixed "
                    "parameters to bind");
            } else {
                desc->concat("the target does not accept named-argument calls");
            }
            desc->concat("; use positional arguments instead. The following variants were considered:");
        } else {
            if (best_failure.reason == NamedArgBindFailureReason::None && explicit_type_args
                    && !explicit_type_args->empty() && !keep_plain) {
                desc->concat("the explicit type arguments did not match any named-callable variant; ");
            }
            if (best_failure.reason == NamedArgBindFailureReason::UnknownName) {
                errcode = "NAMED-ARG-UNKNOWN";
                add_unknown_named_args(desc, argNames, accessibleParamNames);
            } else if (best_failure.reason == NamedArgBindFailureReason::OverwritesPositional) {
                errcode = "NAMED-ARG-OVERWRITES-POSITIONAL";
                desc->sprintf("named argument '%s' would overwrite a positional argument already bound to the same "
                    "parameter; ", best_failure.name.c_str());
            } else if (best_failure.reason == NamedArgBindFailureReason::PositionalAfterNamed) {
                errcode = "NAMED-ARG-POSITIONAL-AFTER-NAMED";
                desc->concat("positional argument cannot follow a named argument; ");
            } else if (best_failure.reason == NamedArgBindFailureReason::Duplicate) {
                errcode = "NAMED-ARG-DUPLICATE";
                desc->sprintf("named argument '%s' is supplied more than once; ", best_failure.name.c_str());
            }
            desc->concat("the following named-callable variants were tested:");
        }

        if (accessible_cnt) {
            last_class = 0;
            internal_access = false;
            for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
                aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
                if (!aqf) {
                    break;
                }

                for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
                    if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                        continue;
                    }
                    bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
                    if (strict_args && ((*i)->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                        continue;
                    }
                    if (named_callable_cnt && !(*i)->isNamedCallable()) {
                        continue;
                    }
                    AbstractFunctionSignature* sig = (*i)->getSignature();
                    if (named_callable_cnt && (*i)->hasVarargs() && !sig->numParams()) {
                        continue;
                    }

                    desc->concat("\n   ");
                    NamedArgCandidateBinding cb;
                    NamedArgBindFailure bind_failure;
                    QoreTypeParamInstantiation candidate_inst;
                    const QoreTypeParamInstantiation* display_inst = nullptr;
                    if (bind_named_call_args(sig, argTypeInfo, argNames, cb, bind_failure)) {
                        display_inst = get_parse_display_type_param_inst(*i, cb.arg_types, &cb.supplied,
                            receiver_type_info, candidate_inst, explicit_type_args);
                    } else if (make_explicit_signature_type_args_inst(*i, explicit_type_args, candidate_inst)) {
                        display_inst = &candidate_inst;
                    }
                    add_variant_call_signature(*desc, *i, aqf->className(), getName(), sig, receiver_type_info,
                        display_inst, false);
                }
            }
        }
        qore_program_private::makeParseException(pgm, *loc, errcode, desc);
        if (!err) {
            err = -1;
        }
    } else if (variant) {
        int64 flags = variant->getFlags();
        if (flags & (QCF_NOOP | QCF_RUNTIME_NOOP)) {
            QoreStringNode* desc = getNoopError(this, aqf, variant);
            desc->concat("; to disable this warning, use '%disable-warning call-with-type-errors' in your code");
            qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_CALL_WITH_TYPE_ERRORS,
                "CALL-WITH-TYPE-ERRORS", desc);
        }

        if (qore_program_ops(pgm).getParseExceptionSink() && qore_check_date_subtype_args(loc, variant, aqf->className(), getName(),
                best_binding.arg_types, receiver_type_info, &best_type_param_inst) && !err) {
            err = -1;
        }

        AbstractFunctionSignature* sig = variant->getSignature();
        if (!variant->hasVarargs() && best_binding.arg_types.size() > sig->numParams()) {
            if (warn_excess_args(loc, this, best_binding.arg_types, variant, sig, receiver_type_info,
                    &best_type_param_inst) && !err) {
                err = -1;
            }
        }

        binding.source_to_param = std::move(best_binding.source_to_param);
        binding.result_size = best_binding.result_size;
        if (type_param_inst) {
            *type_param_inst = std::move(best_type_param_inst);
        }
    }

    // the arguments are passed at the positions of the binding at run time, where the variant is resolved by
    // position: each variant that the run-time resolution can select must have the binding's parameter names there
    // (parseNamedBindingConflict()); a call whose variant is resolved at run time keeps the binding of the first
    // variant that its arguments bind to
    auto param_with_value = [args_with_value] (size_t num_params, const std::vector<size_t>& source_to_param) {
        arg_value_vec_t rv(num_params, false);
        for (size_t src = 0, e = source_to_param.size(); src < e; ++src) {
            size_t p = source_to_param[src];
            if (p < num_params && args_with_value && src < args_with_value->size()) {
                rv[p] = (*args_with_value)[src];
            }
        }
        return rv;
    };
    // a call that can bind its arguments at run time is resolved by binding them by name to each candidate variant
    // (QoreFunction::runtimeFindVariant()) when the variants that could be selected name their parameters
    // differently
    const type_vec_t& runtime_arg_types = declared_arg_types ? *declared_arg_types : argTypeInfo;
    auto bind_at_runtime = [&] () {
        binding.runtime_names = true;
        binding.variant = nullptr;
        binding.source_to_param.clear();
        binding.result_size = 0;
        if (type_param_inst) {
            type_param_inst->clear();
        }
        if (deferred_rt) {
            *deferred_rt = parseRuntimeNamedReturnType(runtime_arg_types, argNames, class_ctx, po);
        }
    };
    auto conflict_error = [&] (const AbstractQoreFunctionVariant* bind_variant,
            const AbstractQoreFunctionVariant* conflict) {
        if (!qore_program_ops(pgm).getParseExceptionSink()) {
            return;
        }
        QoreStringNode* desc = new QoreStringNode("named call '");
        do_named_call_str(*desc, this, runtime_arg_types, argNames, explicit_type_args, receiver_type_info);
        desc->sprintf("' binds its arguments to the parameters of %s(%s), but %s(%s), which has other parameter "
            "names at their positions, can be selected when the variant is resolved at run time, which passes the "
            "arguments by position; use positional arguments, or arguments that always have a value of a type that "
            "only one of the variants accepts; for a variable declared with a type such as hash<auto>, declare its "
            "exact type", getName(), bind_variant->getSignature()->getSignatureText(),
            getName(), conflict->getSignature()->getSignatureText());
        qore_program_private::makeParseException(pgm, *loc, "NAMED-CALL-NOT-SUPPORTED", desc);
        if (!err) {
            err = -1;
        }
    };
    if (variant) {
        type_vec_t check_param_types = best_binding.arg_types;
        if (declared_arg_types) {
            for (size_t src = 0, e = binding.source_to_param.size(); src < e; ++src) {
                size_t p = binding.source_to_param[src];
                if (p < check_param_types.size() && src < declared_arg_types->size()) {
                    check_param_types[p] = (*declared_arg_types)[src];
                }
            }
        }
        arg_value_vec_t pwv = param_with_value(best_binding.supplied.size(), binding.source_to_param);
        const AbstractQoreFunctionVariant* conflict = parseNamedBindingConflict(variant, check_param_types,
            best_binding.supplied, pwv, !declared_arg_types, class_ctx, po);
        if (conflict) {
            if (allow_runtime_names) {
                bind_at_runtime();
            } else {
                conflict_error(variant, conflict);
            }
            return nullptr;
        }
        binding.variant = variant;
        // a call is not committed to a variant whose module tells when it is called whether it can be called: the
        // run-time search resolves the call (qore#8285; see parseFindVariant()), and can select any other variant
        // that the arguments match
        if (variant->getFlags() & QCF_CONDITIONAL_ACCESS) {
            if (allow_runtime_names) {
                // resolved at run time by binding the arguments by name to each candidate variant
                bind_at_runtime();
                return nullptr;
            }
            // the arguments are passed at the positions of the binding: each variant that the run-time search can
            // select by position must have the binding's parameter names there
            conflict = parseNamedBindingConflict(variant, check_param_types, best_binding.supplied, pwv, false,
                class_ctx, po);
            if (conflict) {
                binding.variant = nullptr;
                conflict_error(variant, conflict);
                return nullptr;
            }
            if (type_param_inst) {
                type_param_inst->clear();
            }
            return nullptr;
        }
        // a variant is committed only when no other variant with the same parameter names could be resolved at run
        // time (see parseFindVariant())
        const QoreTypeInfo* union_rt = deferred_rt
            ? qore_deferred_chosen_return_type(variant, receiver_type_info, type_param_inst) : nullptr;
        bool other = parseOtherVariantMayMatch(variant, receiver_type_info,
            type_param_inst ? type_param_inst : &best_type_param_inst, check_param_types, class_ctx, po,
            &pwv, &best_binding.supplied, deferred_rt ? &union_rt : nullptr);
        // nor if another variant has a type that could not be made
        if (refusals != qore_get_type_refusals()) [[unlikely]] {
            other = true;
            union_rt = autoTypeInfo;
        }
        if (other) {
            printd(5, "QoreFunction::parseFindVariantNamed() %s(): another variant could match at run time\n",
                getName());
            if (allow_runtime_names) {
                // resolved at run time by binding the arguments by name to each candidate variant
                bind_at_runtime();
                return nullptr;
            }
            if (deferred_rt) {
                *deferred_rt = union_rt;
            }
            variant = nullptr;
            if (type_param_inst) {
                type_param_inst->clear();
            }
        }
    } else if (runtime_match && first_bound && allow_runtime_names) {
        // resolved at run time by binding the arguments by name to each candidate variant: a binding chosen here
        // could leave a parameter without an argument that another variant takes by name
        bind_at_runtime();
    } else if (!variant && !binding.variant && !err && allow_runtime_names) {
        // the arguments match several variants equally well: with arguments that always have a value of a known
        // type, the variants match them equally well at run time too, and the call stays ambiguous (the caller
        // raises NAMED-CALL-NOT-SUPPORTED); otherwise their values decide at run time
        bool all_known = true;
        for (size_t i = 0, e = argTypeInfo.size(); all_known && i < e; ++i) {
            const QoreTypeInfo* t = argTypeInfo[i];
            all_known = QoreTypeInfo::hasType(t) && QoreTypeInfo::parseReturns(t, NT_NOTHING) == QTI_NOT_EQUAL
                && args_with_value && i < args_with_value->size() && (*args_with_value)[i];
        }
        // qore#5990: arguments that match one variant better than the others (as an int matches an int parameter
        // better than a float parameter) select it at run time, as positional arguments do
        if (!all_known || !tie) {
            bind_at_runtime();
        }
    } else if (runtime_match && first_bound) {
        type_vec_t check_param_types = first_binding.arg_types;
        if (declared_arg_types) {
            for (size_t src = 0, e = first_binding.source_to_param.size(); src < e; ++src) {
                size_t p = first_binding.source_to_param[src];
                if (p < check_param_types.size() && src < declared_arg_types->size()) {
                    check_param_types[p] = (*declared_arg_types)[src];
                }
            }
        }
        arg_value_vec_t pwv = param_with_value(first_binding.supplied.size(), first_binding.source_to_param);
        const AbstractQoreFunctionVariant* conflict = parseNamedBindingConflict(first_bound, check_param_types,
            first_binding.supplied, pwv, false, class_ctx, po);
        if (conflict) {
            if (allow_runtime_names) {
                bind_at_runtime();
            } else {
                conflict_error(first_bound, conflict);
            }
            return nullptr;
        }
        binding.source_to_param = std::move(first_binding.source_to_param);
        binding.result_size = first_binding.result_size;
        binding.variant = first_bound;
    }

    return variant;
}

bool QoreFunction::parseHasNamedVariantMatch(const type_vec_t& argTypeInfo, const name_vec_t& argNames,
        const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
        const type_vec_t* explicit_type_args) const {
    const bool keep_plain = explicit_type_args && !explicit_type_args->empty()
        && parseHasExplicitTypeArgsVariant(class_ctx, explicit_type_args, receiver_type_info);
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    QoreParseOptions po = parse_get_parse_options();
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                continue;
            }
            AbstractFunctionSignature* sig = (*i)->getSignature();
            int64 vflags = (*i)->getFlags();
            bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            if (!(*i)->isNamedCallable() || ((*i)->hasVarargs() && !sig->numParams())) {
                continue;
            }
            NamedArgCandidateBinding cb;
            NamedArgBindFailure bind_failure;
            if (!bind_named_call_args(sig, argTypeInfo, argNames, cb, bind_failure)) {
                continue;
            }
            QoreTypeParamInstantiation candidate_inst;
            bool bound_deferred = false;
            if (!qore_parse_infer_candidate_type_args(*i, cb.arg_types, &cb.supplied, receiver_type_info,
                    &candidate_inst, explicit_type_args, keep_plain, bound_deferred)) {
                continue;
            }
            if ((vflags & QCF_NO_PARTIAL_ARGS) && qore_partial_named_call_args(sig, cb.supplied)) {
                continue;
            }
            if (cb.arg_types.size() > sig->numParams() && !(*i)->hasVarargs() && strict_args
                    && check_extra_args(sig, cb.arg_types)) {
                continue;
            }
            bool ok = true;
            bool needs_sub = sig->needsTypeParameterSubstitution();
            for (unsigned pi = 0; pi < sig->numParams() && ok; ++pi) {
                const QoreTypeInfo* t = needs_sub
                    ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver_type_info,
                        &candidate_inst)
                    : sig->getParamTypeInfo(pi);
                if (!QoreTypeInfo::hasType(t)) {
                    continue;
                }
                const QoreTypeInfo* a = (pi < cb.supplied.size() && cb.supplied[pi] && pi < cb.arg_types.size())
                    ? cb.arg_types[pi] : nullptr;
                if (sig->hasDefaultArg(pi)
                        && (QoreTypeInfo::isType(a, NT_NOTHING)
                            || (QoreTypeInfo::isType(a, NT_NULL) && qore_is_non_optional_soft_type(t)))) {
                    continue;
                }
                if (!QoreTypeInfo::hasType(a)) {
                    if (pi < cb.supplied.size() && cb.supplied[pi]) {
                        continue;
                    }
                    if (sig->hasDefaultArg(pi)) {
                        continue;
                    }
                    a = nothingTypeInfo;
                }
                bool mnm = false, mnf = false, cr = false;
                qore_type_result_e mr = QTI_UNASSIGNED;
                int q = 0;
                if (QoreTypeInfo::parseAcceptsCallArg(t, qore_variant_match_arg_type(t, a), mnm, mnf, mr, q, cr,
                        true) == QTI_NOT_EQUAL) {
                    ok = false;
                }
            }
            if (ok) {
                return true;
            }
        }
    }
    return false;
}

static bool parseArgHasValue(const type_vec_t& argTypeInfo, const arg_value_vec_t* args_with_value, unsigned pi);

void QoreFunction::parseCollectMatchingMethodVariants(const type_vec_t& argTypeInfo,
        const name_vec_t* argNames, const arg_value_vec_t* args_with_value,
        const qore_class_private* class_ctx, QoreParseOptions po,
        std::vector<const MethodVariantBase*>& out) const {
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    unsigned num_args = argTypeInfo.size();
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if (last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) {
                continue;
            }
            const MethodVariantBase* mv = dynamic_cast<const MethodVariantBase*>(v);
            if (!mv) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            AbstractFunctionSignature* sig = v->getSignature();
            if (sig) {
                if (argNames) {
                    if (!v->isNamedCallable() || (v->hasVarargs() && !sig->numParams())) {
                        continue;
                    }
                    NamedArgCandidateBinding cb;
                    NamedArgBindFailure bind_failure;
                    if (!bind_named_call_args(sig, argTypeInfo, *argNames, cb, bind_failure)) {
                        continue;
                    }
                    if ((v->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_named_call_args(sig, cb.supplied)) {
                        continue;
                    }
                    arg_value_vec_t param_has_value(cb.arg_types.size(), false);
                    for (size_t src = 0, se = cb.source_to_param.size(); src < se; ++src) {
                        size_t p = cb.source_to_param[src];
                        if (p < param_has_value.size()) {
                            param_has_value[p] = parseArgHasValue(argTypeInfo, args_with_value, src);
                        }
                    }
                    if (cb.arg_types.size() > sig->numParams() && !v->hasVarargs() && strict_args) {
                        bool extra_has_value = false;
                        for (unsigned pi = sig->numParams(); pi < cb.arg_types.size(); ++pi) {
                            const QoreTypeInfo* a = cb.arg_types[pi];
                            if (pi < param_has_value.size() && param_has_value[pi]
                                    && QoreTypeInfo::parseReturns(a, NT_OBJECT) == QTI_NOT_EQUAL) {
                                extra_has_value = true;
                                break;
                            }
                        }
                        if (extra_has_value) {
                            continue;
                        }
                    }
                    if (!sig->needsTypeParameterSubstitution()) {
                        bool ok = true;
                        for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                            const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
                            if (!QoreTypeInfo::hasType(t)) {
                                continue;
                            }
                            bool param_accepts_nothing = sig->hasDefaultArg(pi)
                                || QoreTypeInfo::parseAcceptsReturns(t, NT_NOTHING);
                            bool supplied = pi < cb.supplied.size() && cb.supplied[pi];
                            if (!supplied) {
                                if (param_accepts_nothing) {
                                    continue;
                                }
                                ok = false;
                                break;
                            }
                            const QoreTypeInfo* a = pi < cb.arg_types.size() ? cb.arg_types[pi] : nullptr;
                            if (!QoreTypeInfo::hasType(a)) {
                                continue;
                            }
                            // An argument that may have no value at run time (unassigned local, member, *T, etc.)
                            // or may be a deleted object (qore#7760) can select a variant whose parameter accepts
                            // NOTHING
                            if (param_accepts_nothing
                                    && (!(pi < param_has_value.size() && param_has_value[pi])
                                        || QoreTypeInfo::parseReturns(a, NT_OBJECT) != QTI_NOT_EQUAL)) {
                                continue;
                            }
                            if (QoreTypeInfo::parseAccepts(t, qore_runtime_possible_arg_type(t, a)) == QTI_NOT_EQUAL) {
                                ok = false;
                                break;
                            }
                        }
                        if (!ok) {
                            continue;
                        }
                    }
                } else {
                    if (sig->numParams() < num_args && !v->hasVarargs() && strict_args) {
                        bool extra_has_value = false;
                        for (unsigned pi = sig->numParams(); pi < num_args; ++pi) {
                            const QoreTypeInfo* a = argTypeInfo[pi];
                            if (parseArgHasValue(argTypeInfo, args_with_value, pi)
                                    && QoreTypeInfo::parseReturns(a, NT_OBJECT) == QTI_NOT_EQUAL) {
                                extra_has_value = true;
                                break;
                            }
                        }
                        if (extra_has_value) {
                            continue;
                        }
                    }
                    if ((v->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_call_args(sig, num_args)) {
                        continue;
                    }
                    if (!sig->needsTypeParameterSubstitution()) {
                        bool ok = true;
                        for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                            const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
                            if (!QoreTypeInfo::hasType(t)) {
                                continue;
                            }
                            bool param_accepts_nothing = sig->hasDefaultArg(pi)
                                || QoreTypeInfo::parseAcceptsReturns(t, NT_NOTHING);
                            if (pi >= num_args) {
                                if (param_accepts_nothing) {
                                    continue;
                                }
                                ok = false;
                                break;
                            }
                            const QoreTypeInfo* a = argTypeInfo[pi];
                            if (!QoreTypeInfo::hasType(a)) {
                                continue;
                            }
                            if (param_accepts_nothing
                                    && (!parseArgHasValue(argTypeInfo, args_with_value, pi)
                                        || QoreTypeInfo::parseReturns(a, NT_OBJECT) != QTI_NOT_EQUAL)) {
                                continue;
                            }
                            if (QoreTypeInfo::parseAccepts(t, qore_runtime_possible_arg_type(t, a)) == QTI_NOT_EQUAL) {
                                ok = false;
                                break;
                            }
                        }
                        if (!ok) {
                            continue;
                        }
                    }
                }
            }
            if (last_class && sig) {
                bool overridden = false;
                for (const MethodVariantBase* prev : out) {
                    if (prev->getSignature() && prev->getSignature()->compare(*sig, false, nullptr, false)) {
                        overridden = true;
                        break;
                    }
                }
                if (overridden) {
                    continue;
                }
            }
            out.push_back(mv);
        }
    }
}

const MethodVariantBase* QoreFunction::parseFindMutableRetryVariant(const MethodVariantBase* chosen,
        const type_vec_t& argTypeInfo, const name_vec_t* argNames, const arg_value_vec_t* args_with_value,
        const qore_class_private* class_ctx, QoreParseOptions po) const {
    const AbstractFunctionSignature* sig = chosen->getSignature();
    NamedArgCandidateBinding binding;
    if (argNames) {
        NamedArgBindFailure failure;
        if (!bind_named_call_args(sig, argTypeInfo, *argNames, binding, failure)) {
            return nullptr;
        }
    }
    std::vector<const MethodVariantBase*> possible;
    for (size_t i = 0, e = argTypeInfo.size(); i < e; ++i) {
        const size_t pi = argNames ? binding.source_to_param[i] : i;
        if (pi >= sig->numParams()) {
            continue;
        }
        const QoreTypeInfo* a = argTypeInfo[i];
        if (parseArgHasValue(argTypeInfo, args_with_value, i)
                && QoreTypeInfo::parseReturns(a, NT_OBJECT) == QTI_NOT_EQUAL) {
            continue;
        }
        // a type parameter can stand for a type that accepts no value or for one that does not
        const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
        if (!QoreTypeInfo::hasType(t) || sig->hasDefaultArg(pi)
                || (!qore_type_contains_type_parameter(t)
                    && QoreTypeInfo::parseAccepts(t, nothingTypeInfo) != QTI_NOT_EQUAL)) {
            continue;
        }
        // the chosen variant does not accept this argument without a value: the variants for such a call
        type_vec_t types = argTypeInfo;
        types[i] = nothingTypeInfo;
        possible.clear();
        parseCollectMatchingMethodVariants(types, argNames, args_with_value, class_ctx, po, possible);
        for (const MethodVariantBase* mv : possible) {
            // a variant that does nothing cannot change the receiver
            if (!mv->isConstMethod() && !(mv->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                return mv;
            }
        }
    }
    return nullptr;
}

// how a variant takes the arguments of a call after its parameters at parse time (qore#8433); a variant with variable
// arguments takes them, and one with strict arguments does not accept one with a value (check_extra_args())
enum class qore_parse_extra_args_e : unsigned char {
    // the variant leaves no argument with a value unused
    TAKES_ALL,
    // an argument after its parameters can have a value at run time: the variant then ranks below every variant that
    // takes all the arguments, so the call is resolved at run time if it is selected and the function has another
    // variant
    MAY_DROP,
    // an argument after its parameters always has a value: the variant ranks below every variant that takes all the
    // arguments (see parseFindVariant())
    DROPS,
};

static qore_parse_extra_args_e qore_parse_extra_args(const AbstractQoreFunctionVariant* variant,
        const AbstractFunctionSignature* sig, bool strict_args, const type_vec_t& argTypeInfo,
        const arg_value_vec_t* args_with_value) {
    unsigned num_args = argTypeInfo.size();
    if (sig->numParams() >= num_args || strict_args || variant->hasVarargs()) {
        return qore_parse_extra_args_e::TAKES_ALL;
    }
    qore_parse_extra_args_e rv = qore_parse_extra_args_e::TAKES_ALL;
    for (unsigned pi = sig->numParams(); pi < num_args; ++pi) {
        if (parseArgHasValue(argTypeInfo, args_with_value, pi)) {
            return qore_parse_extra_args_e::DROPS;
        }
        // an argument of type nothing never has a value; one with no type information can have one
        if (!QoreTypeInfo::isType(argTypeInfo[pi], NT_NOTHING)) {
            rv = qore_parse_extra_args_e::MAY_DROP;
        }
    }
    return rv;
}

const AbstractQoreFunctionVariant* QoreFunction::parseFindVariantNoDiagnostics(const type_vec_t& argTypeInfo,
        const qore_class_private* class_ctx, const QoreTypeInfo* receiver_type_info,
        QoreTypeParamInstantiation* type_param_inst, const type_vec_t* explicit_type_args,
        bool* runtime_possible) const {
    if (type_param_inst) {
        type_param_inst->clear();
    }
    if (runtime_possible) {
        *runtime_possible = false;
    }

    int score_len = -1;
    int score = -1;
    int max_score = -1;
    int pmatch = -1;
    int nperfect = -1;
    int score_quality = -1;
    bool best_all_container_exact = false;
    int max_boost_score = -1;
    int max_nonexact_boost_score = -1;
    unsigned npv = 0;

    const AbstractQoreFunctionVariant* variant = nullptr;
    const AbstractQoreFunctionVariant* pvariant = nullptr;
    QoreTypeParamInstantiation best_type_param_inst;
    // variants without type parameters are candidates of a call with explicit type arguments that a generic variant
    // takes, as at run time (issue #6152)
    const bool keep_plain = explicit_type_args && !explicit_type_args->empty()
        && parseHasExplicitTypeArgsVariant(class_ctx, explicit_type_args, receiver_type_info);
    unsigned num_args = argTypeInfo.size();

    QoreFunction* aqf = nullptr;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    QoreParseOptions po = parse_get_parse_options();
    bool runtime_match = false;
    bool has_possible_match = false;
    const unsigned refusals = qore_get_type_refusals();

    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }

        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                continue;
            }

            AbstractFunctionSignature* sig = (*i)->getSignature();
            int64 vflags = (*i)->getFlags();
            bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }

            bool uses_extra_args = (*i)->hasVarargs();

            QoreTypeParamInstantiation candidate_inst;
            // a bound that nothing binds at parse time is checked when the call runs, which selects the variant
            // then (issue #6155)
            bool bound_deferred = false;
            if (!qore_parse_infer_candidate_type_args(*i, argTypeInfo, nullptr, receiver_type_info, &candidate_inst,
                    explicit_type_args, keep_plain, bound_deferred)) {
                continue;
            }

            if (!num_args && !sig->numParams()) {
                variant = *i;
                // the instantiation of the variant found is returned at the end of the search
                best_type_param_inst = std::move(candidate_inst);
                break;
            }

            if ((int)(sig->numParams() * QTI_IDENT) >= score) {
                int variant_pmatch = 0;
                int pscore = 0;
                int max_pscore = 0;
                int variant_nperfect = 0;
                int pquality = 0;
                bool variant_all_container_exact = true;
                bool variant_runtime_match = bound_deferred;
                bool variant_soft_match = false;
                bool ok = true;
                bool needs_type_param_substitution = sig->needsTypeParameterSubstitution();
                // true if no parameter of the variant has a type (see qore_untyped_variant_cannot_win())
                bool variant_untyped = true;

                for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                    const QoreTypeInfo* t = needs_type_param_substitution
                        ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver_type_info,
                            &candidate_inst)
                        : sig->getParamTypeInfo(pi);
                    if (QoreTypeInfo::hasType(t)) {
                        variant_untyped = false;
                    }
                    bool pos_has_arg = num_args && num_args > pi;
                    const QoreTypeInfo* a = pos_has_arg ? argTypeInfo[pi] : nullptr;
                    if (pos_has_arg) {
                        pos_has_arg = QoreTypeInfo::hasType(a);
                    }

                    qore_type_result_e rc = QTI_UNASSIGNED;
                    qore_type_result_e max_rc = QTI_UNASSIGNED;
                    int param_quality = 0;
                    bool param_container_rank = false;
                    if (QoreTypeInfo::hasType(t)) {
                        if (sig->hasDefaultArg(pi)
                                && (QoreTypeInfo::isType(a, NT_NOTHING)
                                    || (QoreTypeInfo::isType(a, NT_NULL)
                                        && qore_is_non_optional_soft_type(t)))) {
                            rc = max_rc = QTI_IDENT;
                            param_quality = QTI_IDENT;
                        } else if (!QoreTypeInfo::hasType(a)) {
                            if (pi < num_args) {
                                variant_runtime_match = true;
                                break;
                            } else if (sig->hasDefaultArg(pi)) {
                                rc = max_rc = QTI_IGNORE;
                            } else {
                                a = nothingTypeInfo;
                            }
                        }
                    }

                    if (rc == QTI_UNASSIGNED) {
                        bool may_not_match = false;
                        bool may_need_filter = false;
                        rc = QoreTypeInfo::parseAcceptsCallArg(t, qore_variant_match_arg_type(t, a), may_not_match,
                            may_need_filter, max_rc, param_quality, param_container_rank, true);
                        if (may_not_match) {
                            variant_soft_match = true;
                            variant_runtime_match = true;
                            if (rc == QTI_IDENT) {
                                ++variant_nperfect;
                            }
                        } else if (rc == QTI_IDENT) {
                            ++variant_nperfect;
                        }
                    }

                    if (rc == QTI_NOT_EQUAL) {
                        qore_note_refused_type(t);
                        ok = false;
                        break;
                    }
                    ++variant_pmatch;
                    if (rc != QTI_IGNORE && pos_has_arg) {
                        pscore += rc;
                        pquality += param_quality;
                        if (rc != QTI_IDENT && !param_container_rank) {
                            variant_all_container_exact = false;
                        }
                        // parseAcceptsCallArg() returns a max_rc that is at least rc, so it only has to be set when unassigned
                        assert(max_rc == QTI_UNASSIGNED || max_rc >= rc);
                        if (max_rc == QTI_UNASSIGNED) {
                            max_rc = rc;
                        }
                        max_pscore += max_rc;
                    }
                }

                if (variant_runtime_match) {
                    runtime_match = true;
                    if (variant) {
                        variant = nullptr;
                    }
                    break;
                }

                if (!ok) {
                    continue;
                }

                if ((sig->numParams() < num_args) && !uses_extra_args && strict_args
                        && check_extra_args(sig, argTypeInfo)) {
                    continue;
                }

                // a variant that takes all its parameters or none does not match a call that gives some of them
                // (qore#7990)
                if (((*i)->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_call_args(sig, num_args)) {
                    continue;
                }

                if (!npv) {
                    pvariant = variant;
                } else {
                    pvariant = nullptr;
                }

                ++npv;

                const bool use_container_quality = best_all_container_exact && variant_all_container_exact;
                if ((pscore > score && max_pscore >= max_score)
                    || (pscore == score
                        && (variant_nperfect > nperfect
                            || (variant_nperfect == nperfect
                                && ((use_container_quality && pquality > score_quality)
                                    || ((!use_container_quality || pquality == score_quality)
                                        && (score_len == -1
                                            || sig->numParams() < static_cast<unsigned>(score_len)))))))) {
                    if (variant_pmatch < pmatch
                            || (pscore > score && max_boost_score >= pscore)
                            || (pscore == score && max_boost_score > max_pscore)
                            || (pscore == score && !use_container_quality && max_boost_score > pscore)
                            || (pscore == score && variant_nperfect == nperfect && !use_container_quality
                                && pquality < score_quality)
                            || max_nonexact_boost_score >= max_pscore) {
                        variant = nullptr;
                        runtime_match = true;
                        break;
                    } else {
                        pmatch = variant_pmatch;
                        score = pscore;
                        max_score = max_pscore;
                        nperfect = variant_nperfect;
                        score_quality = pquality;
                        best_all_container_exact = variant_all_container_exact;
                        score_len = sig->numParams();
                        variant = *i;
                        best_type_param_inst = candidate_inst;
                        if (type_param_inst) {
                            *type_param_inst = candidate_inst;
                        }
                    }
                } else if (variant_pmatch && (variant_pmatch >= pmatch || max_pscore >= max_score)
                        && !qore_untyped_variant_cannot_win(variant, variant_untyped, variant_pmatch, pmatch,
                            max_pscore, score, num_args)
                        && !(variant && !variant_soft_match && use_container_quality && pscore == score
                            && variant_nperfect == nperfect && pquality < score_quality
                            && max_pscore <= max_score)) {
                    if (variant_soft_match && variant) {
                        has_possible_match = true;
                    } else {
                        variant = nullptr;
                        pmatch = variant_pmatch;
                        // the match is ambiguous and is resolved at runtime: score_len keeps the length of the best
                        // match, so that a later variant matching no better than the variants seen so far is not
                        // selected at parse time when the runtime match would select another one
                    }
                }
                if (max_pscore > pscore && max_pscore > max_boost_score) {
                    max_boost_score = max_pscore;
                }
                if (!variant_all_container_exact && max_pscore > pscore && max_pscore > max_nonexact_boost_score) {
                    max_nonexact_boost_score = max_pscore;
                }
            }
        }

        // Finish the class first: a later variant can break a tie. If several candidates remain
        // and no winner is known, a better score in a parent must not decide the call (qore#9774).
        if (!variant && npv > 1 && std::next(aqfi) != aqfe) {
            runtime_match = true;
            if (type_param_inst) {
                type_param_inst->clear();
            }
        }
        if (variant || runtime_match) {
            break;
        }
    }

    assert(!(runtime_match && variant));

    // a parameter with a type that could not be made takes no value: the variant is chosen when the call runs
    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        variant = pvariant = nullptr;
        runtime_match = true;
    }
    if (!variant && has_possible_match && !runtime_match) {
        runtime_match = true;
    }

    if (!variant && pvariant) {
        variant = pvariant;
    }
    // a variant is committed only when no other variant could be resolved at run time (see parseFindVariant())
    bool other_variant_may_match = false;
    if (variant && parseOtherVariantMayMatch(variant, receiver_type_info, &best_type_param_inst, argTypeInfo,
            class_ctx, parse_get_parse_options())) {
        variant = nullptr;
        other_variant_may_match = true;
    }
    // nor to a variant that may leave an argument with a value unused, which ranks below every variant that takes all
    // the arguments when it does: the argument types tell here only whether an argument can have a value, so another
    // variant can be resolved at run time (qore#8433; see parseFindVariant())
    if (variant && !(po & (PO_REQUIRE_TYPES|PO_STRICT_ARGS))
            && qore_parse_extra_args(variant, variant->getSignature(),
                static_cast<bool>(variant->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS)), argTypeInfo,
                nullptr) != qore_parse_extra_args_e::TAKES_ALL
            && parseTakesAllVariantMayMatch(variant, argTypeInfo, class_ctx, po, nullptr)) {
        variant = nullptr;
        other_variant_may_match = true;
    }
    // nor to a variant whose module tells when it is called whether it can be called: the run-time search resolves
    // the call (qore#8285; see parseFindVariant()); nor if another variant has a type that could not be made
    if (variant && ((variant->getFlags() & QCF_CONDITIONAL_ACCESS) || refusals != qore_get_type_refusals())) {
        variant = nullptr;
        other_variant_may_match = true;
    }

    if (variant && type_param_inst) {
        *type_param_inst = best_type_param_inst;
    }

    if (runtime_possible && !variant) {
        *runtime_possible = runtime_match || other_variant_may_match;
    }

    return variant;
}

// finds a variant at parse time
bool parse_arg_always_has_value(QoreValue arg) {
    if (!arg.hasNode()) {
        return !arg.isNothing();
    }
    const AbstractQoreNode* n = arg.getInternalNode();
    switch (n->getType()) {
        case NT_LIST:
        case NT_HASH:
        case NT_PARSE_LIST:
        case NT_PARSE_HASH:
        case NT_CONSTANT:
        case NT_RTCONSTREF:
        case NT_FUNCTION_CALL:
        case NT_PROGRAM_FUNC_CALL:
        case NT_METHOD_CALL:
        case NT_STATIC_METHOD_CALL:
        case NT_SELF_CALL:
        case NT_NEW_OBJECT:
        case NT_SCOPE_REF:
        case NT_NEW_HASHDECL:
        case NT_PARSE_NEW_COMPLEX_TYPE:
        case NT_CLOSURE:
        case NT_RUNTIME_CLOSURE:
        case NT_FUNCREF:
        case NT_OBJMETHREF:
        case NT_REFERENCE:
        case NT_PARSEREFERENCE:
            return true;
        case NT_VARREF:
            return static_cast<const VarRefNode*>(n)->parseIsDefinitelyAssignedLocal();
        default:
            break;
    }
    if (auto* qm = dynamic_cast<const QoreQuestionMarkOperatorNode*>(n)) {
        return parse_arg_always_has_value(qm->getExpression(1)) && parse_arg_always_has_value(qm->getExpression(2));
    }
    // a method call (obj.method()) and an assignment, whose value is checked against the type of its target
    if (dynamic_cast<const QoreDotEvalOperatorNode*>(n) || dynamic_cast<const QoreAssignmentOperatorNode*>(n)) {
        return true;
    }
    // any other value node (a string, a date, ...) is a value
    return !n->needs_eval();
}

//! Returns true if the argument always has a value at run time: its expression always has a value of its type, and
//! its type does not accept no value
static bool parseArgHasValue(const type_vec_t& argTypeInfo, const arg_value_vec_t* args_with_value, unsigned pi) {
    if (!args_with_value || pi >= args_with_value->size() || !(*args_with_value)[pi] || pi >= argTypeInfo.size()) {
        return false;
    }
    const QoreTypeInfo* t = argTypeInfo[pi];
    return QoreTypeInfo::hasType(t) && QoreTypeInfo::parseReturns(t, NT_NOTHING) == QTI_NOT_EQUAL;
}

//! Returns true if the signature \a b has the parameter names of \a a at the given positions
/** A position after the parameters of a signature \a b with variable arguments does not match: the argument would be
    passed to its variable arguments, not by its name.  A position after the parameters of one without variable
    arguments is not compared: a variant with strict arguments does not accept the extra argument, and one without
    ignores it, as it ignores any extra argument (see the callers)
*/
static bool qore_param_names_match_at(const AbstractFunctionSignature* a, const AbstractFunctionSignature* b,
        const std::vector<bool>& positions) {
    const name_vec_t& an = a->getParamNames();
    const name_vec_t& bn = b->getParamNames();
    for (size_t p = 0, e = positions.size(); p < e; ++p) {
        if (!positions[p]) {
            continue;
        }
        if (p >= b->numParams()) {
            if (b->hasVarargs()) {
                return false;
            }
            continue;
        }
        if (p >= an.size() || p >= bn.size() || an[p] != bn[p]) {
            return false;
        }
    }
    return true;
}

//! Returns the type that covers a value of either type for the cases below, or nullptr for any other combination
/** The types are the return types of the variants that a call can be resolved to at run time: equal types, or one
    type and no value (\c nothing or the or-nothing type of the other: a variant for no value), give a type; any other
    combination gives none
*/
static const QoreTypeInfo* qore_union_return_type(const QoreTypeInfo* a, const QoreTypeInfo* b) {
    if (!QoreTypeInfo::hasType(a) || !QoreTypeInfo::hasType(b)) {
        return nullptr;
    }
    if (QoreTypeInfo::equal(a, b)) {
        return a;
    }
    if (b == nothingTypeInfo) {
        return get_or_nothing_type_check(a);
    }
    if (a == nothingTypeInfo) {
        return get_or_nothing_type_check(b);
    }
    if (QoreTypeInfo::equal(get_or_nothing_type_check(a), b)) {
        return b;
    }
    if (QoreTypeInfo::equal(get_or_nothing_type_check(b), a)) {
        return a;
    }
    return nullptr;
}

bool QoreFunction::parseHasExplicitTypeArgsVariant(const qore_class_private* class_ctx,
        const type_vec_t* explicit_type_args, const QoreTypeInfo* receiver_type_info) const {
    QoreParseOptions po = parse_get_parse_options();
    const type_vec_t no_args;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if ((last_class && skip_method_variant(aqf, v, class_ctx, internal_access))
                    || !qore_get_variant_generic_signature(v)) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            // the explicit type arguments only: their number, types and bounds
            // a bound that nothing binds at parse time is checked when the call runs (issue #6155)
            if (!qore_parse_resolve_generic_signature(v)) {
                continue;
            }
            bool bound_deferred = false;
            QoreParseBoundDeferredHelper bound_deferred_helper(bound_deferred);
            if (qore_infer_signature_type_args(v, no_args, nullptr, receiver_type_info, nullptr,
                    explicit_type_args)) {
                return true;
            }
        }
    }
    return false;
}

int64 QoreFunction::getUniqueFlags(QoreParseOptions po, unsigned variant_filter,
        const qore_class_private* class_ctx, bool include_inherited) const {
    assert(!ilist.empty() && ilist.front().func == this);
    bool first = true;
    int64 rv = QCF_NO_FLAGS;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    ilist_t::const_iterator aqfe = include_inherited ? ilist.end() : ilist.begin() + 1;

    for (ilist_t::const_iterator aqfi = ilist.begin(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = include_inherited
            ? ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access)
            : const_cast<QoreFunction*>(this);
        if (!aqf) {
            break;
        }
        for (const AbstractQoreFunctionVariant* v : aqf->vlist) {
            if (variant_filter && skipFilteredVariant(variant_filter, v)) {
                continue;
            }
            if (last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) {
                continue;
            }
            int64 vf = v->getFlags();
            if ((vf & QCF_RUNTIME_NOOP) && (v->getParseOptions(po) & (PO_REQUIRE_TYPES | PO_STRICT_ARGS))) {
                continue;
            }
            rv = first ? vf : (rv & vf);
            first = false;
            if (!rv) {
                return QCF_NO_FLAGS;
            }
        }
    }
    return rv;
}

//! Returns the type of a parameter of a variant chosen at parse time, with its type parameters substituted with the
//! receiver type and the variant's type arguments (issue #6152)
/** Parse-time only: out of line, so that the inlining of the run-time code of this unit does not change. */
static __attribute__((noinline, cold)) const QoreTypeInfo* qore_parse_substitute_chosen_param_type(
        const AbstractFunctionSignature* sig, unsigned pi, const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_inst) {
    const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
    return sig->needsTypeParameterSubstitution()
        ? qore_substitute_type_params_if_needed(t, receiver_type_info, type_param_inst)
        : t;
}

bool QoreFunction::parseOtherVariantMayMatch(const AbstractQoreFunctionVariant* chosen,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* chosen_type_param_inst,
        const type_vec_t& argTypeInfo, const qore_class_private* class_ctx, QoreParseOptions po,
        const arg_value_vec_t* args_with_value, const std::vector<bool>* named_positions,
        const QoreTypeInfo** union_rt) const {
    // *union_rt starts as the return type of the chosen variant (qore_deferred_chosen_return_type())
    bool found = false;
    unsigned num_args = argTypeInfo.size();
    AbstractFunctionSignature* chosen_sig = chosen->getSignature();
    // true if the chosen variant accepts no value for the given parameter; the parameter of a type parameter takes
    // the type of its type argument, as the value of the argument is checked against it at run time (issue #6152)
    auto chosen_sig_accepts_nothing = [chosen_sig, receiver_type_info, chosen_type_param_inst] (unsigned pi) -> bool {
        if (pi >= chosen_sig->numParams()) {
            return true;
        }
        const QoreTypeInfo* t = qore_parse_substitute_chosen_param_type(chosen_sig, pi, receiver_type_info,
            chosen_type_param_inst);
        return !QoreTypeInfo::hasType(t) || chosen_sig->hasDefaultArg(pi)
            || QoreTypeInfo::parseAccepts(t, nothingTypeInfo) != QTI_NOT_EQUAL;
    };
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    bool seen_chosen = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if (v == chosen) {
                seen_chosen = true;
                continue;
            }
            if (last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            AbstractFunctionSignature* sig = v->getSignature();
            // for a named call, only a variant with the parameter names of the chosen one at the positions of the
            // arguments takes the same arguments; any other is checked by parseNamedBindingConflict()
            if (named_positions && !qore_param_names_match_at(chosen_sig, sig, *named_positions)) {
                continue;
            }
            // a variant with type parameters is taken as a possible match, with any return type
            if (sig->needsTypeParameterSubstitution()) {
                if (union_rt) {
                    *union_rt = nullptr;
                }
                return true;
            }
            if (sig->numParams() < num_args && !v->hasVarargs() && strict_args
                    && check_extra_args(sig, argTypeInfo)) {
                continue;
            }
            // nor can a variant that takes all its parameters or none for a call that gives some of them (qore#7990)
            if ((v->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_call_args(sig, num_args)) {
                continue;
            }
            // the variant is resolved instead of the chosen one at run time only for an argument without a value
            // that it accepts and the chosen variant does not; for arguments with values of their types, the
            // parse-time match already prefers the chosen one
            bool may_match = true;
            bool takes_nothing_instead = false;
            bool takes_hashdecl_instead = false;
            for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                auto nothing_score = [] (const QoreTypeInfo* ti) -> qore_type_result_e {
                    bool mnm = false, mnf = false, cr = false;
                    qore_type_result_e mr = QTI_UNASSIGNED;
                    int q = 0;
                    return QoreTypeInfo::parseAcceptsCallArg(ti, nothingTypeInfo, mnm, mnf, mr, q, cr, true);
                };
                const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
                // A hash<auto> / *hash<auto> / union<hash<auto>, ...> (or container of one) argument can hold a
                // hashdecl (or a plain hash when chosen expects a hashdecl) at run time, so another variant whose
                // parameter at pi accepts that value can be selected instead of chosen (qore#10455)
                if (pi < num_args && qore_type_contains_auto_hash(argTypeInfo[pi])) {
                    const QoreTypeInfo* chosen_t = pi < chosen_sig->numParams()
                        ? qore_parse_substitute_chosen_param_type(chosen_sig, pi, receiver_type_info,
                            chosen_type_param_inst)
                        : nullptr;
                    if (qore_auto_hash_may_match_hashdecl(t, argTypeInfo[pi])) {
                        if (!chosen_t || !QoreTypeInfo::equal(t, chosen_t)) {
                            takes_hashdecl_instead = true;
                        }
                    } else if (chosen_t && qore_auto_hash_may_match_hashdecl(chosen_t, argTypeInfo[pi])
                            && (!QoreTypeInfo::hasType(t)
                                || QoreTypeInfo::parseAccepts(t,
                                    qore_runtime_possible_arg_type(t, argTypeInfo[pi])) != QTI_NOT_EQUAL)) {
                        takes_hashdecl_instead = true;
                    }
                }
                qore_type_result_e v_nothing_rc = nothing_score(t);
                bool accepts_nothing = !QoreTypeInfo::hasType(t) || sig->hasDefaultArg(pi)
                    || v_nothing_rc != QTI_NOT_EQUAL;
                if (accepts_nothing) {
                    if (pi < num_args && !takes_nothing_instead
                            && !parseArgHasValue(argTypeInfo, args_with_value, pi)) {
                        const QoreTypeInfo* chosen_t = pi < chosen_sig->numParams()
                            ? qore_parse_substitute_chosen_param_type(chosen_sig, pi, receiver_type_info,
                                chosen_type_param_inst)
                            : nullptr;
                        qore_type_result_e c_nothing_rc = pi < chosen_sig->numParams()
                            ? nothing_score(chosen_t)
                            : QTI_NOT_EQUAL;
                        if (!chosen_sig_accepts_nothing(pi) || !seen_chosen
                                || sig->numParams() < chosen_sig->numParams()
                                || (pi < chosen_sig->numParams() && chosen_sig->hasDefaultArg(pi)
                                    && !sig->hasDefaultArg(pi))
                                || v_nothing_rc > c_nothing_rc) {
                            takes_nothing_instead = true;
                        } else if (num_args > 1 && pi < chosen_sig->numParams()
                                && !QoreTypeInfo::equal(t, chosen_t)) {
                            // If chosen had higher score/quality on this uninitialized parameter (which drops to
                            // NOTHING at runtime), another parameter where v beats chosen can overturn chosen.
                            for (unsigned pj = 0; pj < num_args; ++pj) {
                                if (pj == pi || pj >= sig->numParams() || pj >= chosen_sig->numParams()) {
                                    continue;
                                }
                                const QoreTypeInfo* vt = sig->getParamTypeInfo(pj);
                                const QoreTypeInfo* ct = qore_parse_substitute_chosen_param_type(chosen_sig, pj,
                                    receiver_type_info, chosen_type_param_inst);
                                if (QoreTypeInfo::equal(vt, ct)) {
                                    continue;
                                }
                                const QoreTypeInfo* aj = argTypeInfo[pj];
                                if (!QoreTypeInfo::hasType(aj)) {
                                    takes_nothing_instead = true;
                                    break;
                                }
                                bool v_mnm = false, v_mnf = false, v_cr = false;
                                bool c_mnm = false, c_mnf = false, c_cr = false;
                                qore_type_result_e v_max = QTI_UNASSIGNED, c_max = QTI_UNASSIGNED;
                                int v_q = 0, c_q = 0;
                                qore_type_result_e v_rc = QoreTypeInfo::parseAcceptsCallArg(vt,
                                    qore_variant_match_arg_type(vt, aj), v_mnm, v_mnf, v_max, v_q, v_cr, true);
                                qore_type_result_e c_rc = QoreTypeInfo::parseAcceptsCallArg(ct,
                                    qore_variant_match_arg_type(ct, aj), c_mnm, c_mnf, c_max, c_q, c_cr, true);
                                if (v_max == QTI_UNASSIGNED || v_max < v_rc) {
                                    v_max = v_rc;
                                }
                                if (c_max == QTI_UNASSIGNED || c_max < c_rc) {
                                    c_max = c_rc;
                                }
                                if (v_max > c_rc || (v_max == c_rc && v_q > c_q)) {
                                    takes_nothing_instead = true;
                                    break;
                                }
                            }
                        }
                    }
                    continue;
                }
                const QoreTypeInfo* a = pi < num_args ? argTypeInfo[pi] : nothingTypeInfo;
                if (!QoreTypeInfo::hasType(a)
                        || QoreTypeInfo::parseAccepts(t, qore_runtime_possible_arg_type(t, a)) != QTI_NOT_EQUAL) {
                    continue;
                }
                qore_note_refused_type(t);
                may_match = false;
                break;
            }
            if (may_match && (takes_nothing_instead || takes_hashdecl_instead)) {
                if (!union_rt) {
                    return true;
                }
                found = true;
                *union_rt = qore_union_return_type(*union_rt, v->parseGetReturnTypeInfo());
                if (!*union_rt) {
                    return true;
                }
            }
        }
    }
    return found;
}

bool QoreFunction::parseTakesAllVariantMayMatch(const AbstractQoreFunctionVariant* chosen,
        const type_vec_t& argTypeInfo, const qore_class_private* class_ctx, QoreParseOptions po,
        const QoreTypeInfo** union_rt) const {
    // *union_rt starts as the return type of the chosen variant (qore_deferred_chosen_return_type())
    bool found = false;
    unsigned num_args = argTypeInfo.size();
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if (v == chosen) {
                continue;
            }
            if (last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            AbstractFunctionSignature* sig = v->getSignature();
            // only a variant that takes all the arguments ranks above the chosen one
            if (sig->numParams() < num_args && !v->hasVarargs()) {
                continue;
            }
            // nor can a variant that takes all its parameters or none for a call that gives some of them (qore#7990)
            if ((v->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_call_args(sig, num_args)) {
                continue;
            }
            // a variant with type parameters is taken as a possible match, with any return type
            if (sig->needsTypeParameterSubstitution()) {
                if (union_rt) {
                    *union_rt = nullptr;
                }
                return true;
            }
            // the variant may match if each argument may have a type that its parameter accepts, and a parameter
            // without an argument takes no value
            bool may_match = true;
            for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
                if (!QoreTypeInfo::hasType(t) || sig->hasDefaultArg(pi)
                        || QoreTypeInfo::parseAcceptsReturns(t, NT_NOTHING)) {
                    continue;
                }
                const QoreTypeInfo* a = pi < num_args ? argTypeInfo[pi] : nothingTypeInfo;
                if (!QoreTypeInfo::hasType(a)
                        || QoreTypeInfo::parseAccepts(t, qore_variant_match_arg_type(t, a)) != QTI_NOT_EQUAL) {
                    continue;
                }
                qore_note_refused_type(t);
                may_match = false;
                break;
            }
            if (!may_match) {
                continue;
            }
            if (!union_rt) {
                return true;
            }
            found = true;
            *union_rt = qore_union_return_type(*union_rt, v->parseGetReturnTypeInfo());
            if (!*union_rt) {
                return true;
            }
        }
    }
    return found;
}

const QoreTypeInfo* QoreFunction::parseRuntimeNamedReturnType(const type_vec_t& argTypeInfo,
        const name_vec_t& argNames, const qore_class_private* class_ctx, QoreParseOptions po, bool* matched) const {
    if (matched) {
        *matched = false;
    }
    const QoreTypeInfo* rv = nullptr;
    bool found = false;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if ((last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) || !v->isNamedCallable()) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            AbstractFunctionSignature* sig = v->getSignature();
            NamedArgCandidateBinding cb;
            NamedArgBindFailure failure;
            if (!bind_named_call_args(sig, argTypeInfo, argNames, cb, failure)
                    && !qore_signature_takes_only_nothing(sig, argTypeInfo.size())) {
                continue;
            }
            if (matched) {
                *matched = true;
            }
            // the return type of a generic variant depends on its type arguments, which are not known here
            const UserVariantBase* uvb = v->getUserVariantBase();
            if (sig->needsTypeParameterSubstitution()
                    || (uvb && uvb->getUserSignature() && uvb->getUserSignature()->getTypeParameterCount())) {
                return nullptr;
            }
            const QoreTypeInfo* vrt = v->parseGetReturnTypeInfo();
            rv = found ? qore_union_return_type(rv, vrt) : vrt;
            found = true;
            // a variant without a return type, or return types that have no union: the type is not known
            if (!rv) {
                return nullptr;
            }
        }
    }
    return rv;
}

//! Returns true if the type accepts only values of the types that it returns, as they are
/** No accepted value is converted (a type that converts, such as softint or float, which takes an int, gives other
    values than the ones it accepts), and no accepted value is a container whose elements can be converted.

    Only basic types qualify: a class or a hashdecl also accepts a value of a child class or hashdecl, which a type
    argument inferred at run time is, and which has members that the parent lacks; with the parent's type, access to
    them would be a parse error
*/
static bool qore_type_accepts_values_as_returned(const QoreTypeInfo* ti) {
    if (!QoreTypeInfo::hasType(ti)) {
        return false;
    }
    for (const QoreAcceptSpec& as : ti->getAcceptSpecs()) {
        if (as.map || as.lexical_map || as.spec.getTypeSpec() != QTS_TYPE) {
            return false;
        }
    }
    return true;
}

//! Gives the type arguments that a call resolved at run time is known to bind the type parameters of a generic
//! variant to: the explicit type arguments of the call, and for each other type parameter its bound if the bound
//! is a basic type that accepts only values of the types that it returns, or else auto
/** @return false if the explicit type arguments cannot instantiate the variant, so that the call cannot resolve to it

    A type argument inferred from the arguments at run time can be another type than one inferred from the types that
    the arguments have at parse time; it is accepted by the bound of its type parameter, and is one of the types that
    the bound returns only if the bound converts no value (a value of type string is accepted by "X: softint", which
    returns int)
*/
static bool qore_runtime_call_type_args(const AbstractQoreFunctionVariant* variant,
        const type_vec_t* explicit_type_args, QoreTypeParamInstantiation& type_param_inst, bool keep_plain,
        const QoreTypeInfo* receiver_type_info) {
    type_param_inst.clear();
    const UserSignature* sig = qore_get_variant_generic_signature(variant);
    if (!sig) {
        // a variant without type parameters is a candidate of a call with explicit type arguments that a generic
        // variant takes, as at run time (issue #6152; see qore_parse_infer_candidate_type_args())
        return keep_plain || !explicit_type_args || explicit_type_args->empty();
    }
    if (const_cast<UserSignature*>(sig)->resolve()) {
        return false;
    }
    size_t count = sig->getTypeParameterCount();
    if (explicit_type_args && explicit_type_args->size() > count) {
        return false;
    }
    type_param_inst.owner = sig;
    type_param_inst.type_args.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        // a bound that nothing binds at parse time is checked when the call runs (issue #6155)
        bool bound_deferred = false;
        const QoreTypeInfo* bound = sig->getTypeParameterBoundTypeInfo(i);
        if (bound && qore_type_contains_type_parameter(bound)) {
            bound = qore_signature_type_param_type(bound, receiver_type_info, &bound_deferred);
        }
        if (explicit_type_args && i < explicit_type_args->size()) {
            const QoreTypeInfo* explicit_type = (*explicit_type_args)[i];
            if (!explicit_type || !QoreTypeInfo::hasType(explicit_type)) {
                return false;
            }
            // an explicit type argument that names a type parameter of the code that makes the call is bound at run
            // time, when it may satisfy the bound: the variant is kept
            if (!qore_type_contains_type_parameter(explicit_type)
                    && !qore_type_contains_type_parameter(bound)
                    && !qore_signature_type_arg_satisfies_bound(bound, explicit_type)) {
                return false;
            }
            type_param_inst.type_args.push_back(explicit_type);
        } else {
            type_param_inst.type_args.push_back(qore_type_accepts_values_as_returned(bound) ? bound : autoTypeInfo);
        }
    }
    return true;
}

bool QoreFunction::parseInheritedVariantOverridden(size_t idx, const AbstractQoreFunctionVariant* v) const {
    assert(idx > 0 && idx < ilist.size());
    for (size_t i = 0; i < idx; ++i) {
        const AbstractFunctionSignature* vs = nullptr;
        if (parseCompareResolvedSignature(ilist[i].func->vlist, v->getSignature(), vs) == QTI_IDENT) {
            return true;
        }
    }
    return false;
}

bool QoreFunction::parseHasDifferentInheritedReturnType(const QoreTypeInfo* rt) {
    // the first entry of the inheritance list is this function itself
    for (size_t i = 1, e = ilist.size(); i < e; ++i) {
        QoreFunction* f = ilist[i].func;
        if (f->vlist.empty() || static_cast<MethodFunctionBase*>(f)->isAbstract()) {
            continue;
        }
        const QoreParseOptions po = parse_get_parse_options();
        for (const AbstractQoreFunctionVariant* v : f->vlist) {
            if (v->getMethodVariantBase()->isAbstract()) {
                continue;
            }
            // the same variants that parseRuntimeCallReturnType() skips: a no-op variant is skipped only with
            // strict arguments
            if ((v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))
                    && static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS))) {
                continue;
            }
            // the cheap test first
            if (QoreTypeInfo::isOutputIdentical(v->parseGetReturnTypeInfo(), rt)) {
                continue;
            }
            if (!parseInheritedVariantOverridden(i, v)) {
                return true;
            }
        }
    }
    return false;
}

const QoreTypeInfo* QoreFunction::parseRuntimeCallReturnType(const qore_class_private* class_ctx,
        const QoreTypeInfo* receiver_type_info, const type_vec_t* explicit_type_args, bool all_variants) {
    const QoreTypeInfo* rt = parseGetUniqueReturnTypeInfo();
    // the variants of the ancestor classes that a descendant's do not override can be selected at run time as well
    // (qore#8489)
    if (!qore_type_contains_type_parameter(rt)
            && !(rt && ilist.size() > 1 && parseHasDifferentInheritedReturnType(rt))) {
        return rt;
    }
    QoreParseOptions po = parse_get_parse_options();
    // variants without type parameters can be selected by a call with explicit type arguments that a generic variant
    // takes (issue #6152)
    const bool keep_plain = explicit_type_args && !explicit_type_args->empty()
        && parseHasExplicitTypeArgsVariant(class_ctx, explicit_type_args, receiver_type_info);
    const QoreTypeInfo* rv = nullptr;
    bool found = false;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = all_variants
            ? (*aqfi).func
            : ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        const size_t aqf_idx = static_cast<size_t>(aqfi - ilist.begin());
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if (!all_variants && last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) {
                continue;
            }
            // a variant of an ancestor that a descendant's variant overrides, or an abstract one, is never selected
            if (aqf_idx && (v->getMethodVariantBase()->isAbstract() || parseInheritedVariantOverridden(aqf_idx, v))) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            QoreTypeParamInstantiation inst;
            if (!qore_runtime_call_type_args(v, explicit_type_args, inst, keep_plain, receiver_type_info)) {
                continue;
            }
            const QoreTypeInfo* vrt = qore_substitute_type_params_if_needed(v->parseGetReturnTypeInfo(),
                receiver_type_info, inst.empty() ? nullptr : &inst);
            rv = found ? qore_union_return_type(rv, vrt) : vrt;
            found = true;
            // a variant without a return type, or return types that have no union: the type is not known
            if (!rv) {
                return nullptr;
            }
        }
    }
    return rv;
}

const AbstractQoreFunctionVariant* QoreFunction::parseNamedBindingConflict(
        const AbstractQoreFunctionVariant* bind_variant, const type_vec_t& param_types,
        const std::vector<bool>& supplied, const arg_value_vec_t& param_with_value, bool committed,
        const qore_class_private* class_ctx, QoreParseOptions po) const {
    // true if the argument at the parameter position can have no value at run time
    auto may_have_no_value = [&] (size_t p) -> bool {
        if (p >= supplied.size() || !supplied[p]) {
            // a position without an argument is passed no value
            return true;
        }
        const QoreTypeInfo* a = p < param_types.size() ? param_types[p] : nullptr;
        return !(p < param_with_value.size() && param_with_value[p]) || !QoreTypeInfo::hasType(a)
            || QoreTypeInfo::parseReturns(a, NT_NOTHING) != QTI_NOT_EQUAL;
    };
    AbstractFunctionSignature* bind_sig = bind_variant->getSignature();
    // true if the signature's parameter accepts no value
    auto param_accepts_nothing = [] (const AbstractFunctionSignature* sig, size_t p) -> bool {
        if (p >= sig->numParams()) {
            return false;
        }
        const QoreTypeInfo* t = sig->getParamTypeInfo(p);
        return !QoreTypeInfo::hasType(t) || sig->hasDefaultArg(p) || QoreTypeInfo::parseAcceptsReturns(t, NT_NOTHING);
    };
    // for a committed variant, the positions where an argument can make it resolved again: an argument without a
    // value that it does not accept; another variant is selected then only if it accepts that argument there.  An
    // object for a typed parameter is counted as well: a deleted object is no value for the selection of a variant
    // (qore#7760)
    std::vector<bool> nothing_trigger(supplied.size(), false), object_trigger(supplied.size(), false),
        auto_hash_trigger(supplied.size(), false);
    if (committed) {
        bool may_reresolve = false;
        for (size_t p = 0, e = supplied.size(); p < e; ++p) {
            if (!supplied[p]) {
                continue;
            }
            const QoreTypeInfo* a = p < param_types.size() ? param_types[p] : nullptr;
            nothing_trigger[p] = may_have_no_value(p) && !param_accepts_nothing(bind_sig, p);
            object_trigger[p] = (!QoreTypeInfo::hasType(a) || QoreTypeInfo::parseReturns(a, NT_OBJECT) != QTI_NOT_EQUAL)
                && p < bind_sig->numParams() && QoreTypeInfo::hasType(bind_sig->getParamTypeInfo(p));
            auto_hash_trigger[p] = qore_type_contains_auto_hash(a);
            may_reresolve = may_reresolve || nothing_trigger[p] || object_trigger[p] || auto_hash_trigger[p];
        }
        if (!may_reresolve) {
            return nullptr;
        }
    }
    size_t num_args = supplied.size();
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            const AbstractQoreFunctionVariant* v = *i;
            if (v == bind_variant || (last_class && skip_method_variant(aqf, v, class_ctx, internal_access))) {
                continue;
            }
            bool strict_args = static_cast<bool>(v->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));
            if (strict_args && (v->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }
            AbstractFunctionSignature* sig = v->getSignature();
            if (qore_param_names_match_at(bind_sig, sig, supplied)) {
                continue;
            }
            // nor for a variant that takes all its parameters or none, which the positional resolution of the call never
            // reaches when its arguments, padded up to the last one given, give some of its parameters (qore#7990)
            if (v->getFlags() & QCF_NO_PARTIAL_ARGS) {
                size_t padded = supplied.size();
                while (padded && !supplied[padded - 1]) {
                    --padded;
                }
                if (qore_partial_call_args(sig, padded)) {
                    continue;
                }
            }
            // a variant whose parameters at the positions of the arguments only accept no value (type nothing) is
            // given no value by the call however they are named, so passing the arguments by position gives it the
            // same arguments as binding them by name (ex: length(nothing str) for length(bin: b) with a *binary b)
            bool nothing_only = true;
            for (size_t p = 0, e = supplied.size(); nothing_only && p < e; ++p) {
                if (supplied[p]) {
                    nothing_only = p < sig->numParams() && sig->getParamTypeInfo(p) == nothingTypeInfo;
                }
            }
            if (nothing_only) {
                continue;
            }
            // run-time resolution passes the arguments by position: can the variant accept them?
            if (sig->numParams() < num_args && !v->hasVarargs() && strict_args) {
                bool extra = false;
                for (size_t p = sig->numParams(); p < num_args && !extra; ++p) {
                    extra = supplied[p];
                }
                if (extra) {
                    continue;
                }
            }
            bool may_match = true;
            // a parameter after the arguments is passed no value
            for (size_t pi = num_args; pi < sig->numParams() && may_match; ++pi) {
                may_match = param_accepts_nothing(sig, pi);
            }
            // a committed variant is resolved again for the argument at a trigger position, which the variant must
            // accept
            if (may_match && committed) {
                bool takes_trigger = false;
                for (size_t p = 0; p < num_args && !takes_trigger; ++p) {
                    takes_trigger = (nothing_trigger[p] && param_accepts_nothing(sig, p))
                        || (object_trigger[p] && (p >= sig->numParams()
                            || !QoreTypeInfo::hasType(sig->getParamTypeInfo(p))))
                        || (auto_hash_trigger[p] && p < sig->numParams() && p < param_types.size()
                            && qore_auto_hash_may_match_hashdecl(sig->getParamTypeInfo(p), param_types[p]));
                }
                may_match = takes_trigger;
            }
            if (may_match && !sig->needsTypeParameterSubstitution()) {
                for (unsigned pi = 0; pi < sig->numParams() && pi < num_args; ++pi) {
                    const QoreTypeInfo* t = sig->getParamTypeInfo(pi);
                    if (!QoreTypeInfo::hasType(t)) {
                        continue;
                    }
                    bool accepts_nothing = sig->hasDefaultArg(pi) || QoreTypeInfo::parseAcceptsReturns(t, NT_NOTHING);
                    if (accepts_nothing && may_have_no_value(pi)) {
                        continue;
                    }
                    const QoreTypeInfo* a = supplied[pi] && pi < param_types.size() ? param_types[pi]
                        : nothingTypeInfo;
                    if (!QoreTypeInfo::hasType(a)
                            || QoreTypeInfo::parseAccepts(t, qore_runtime_possible_arg_type(t, a)) != QTI_NOT_EQUAL) {
                        continue;
                    }
                    qore_note_refused_type(t);
                    may_match = false;
                    break;
                }
            }
            if (may_match) {
                return v;
            }
        }
    }
    return nullptr;
}

// The variant of a call is committed at parse time only when the match is guaranteed at run time: every possible
// run-time value of each argument type matches the variant, and no other variant could be preferred.  A match that is
// only possible (an argument type that may not match, as a reference returned from a call to a parameter of the
// referenced type, see QoreTypeSpec::tryMatchReferenceType()) leaves the variant unassigned, and the call is resolved
// at run time with the evaluated arguments.  A variant is not committed either when another variant accepts no value
// for an argument that can have no value at run time and the committed one does not (parseOtherVariantMayMatch());
// args_with_value tells which arguments always have a value (parse_arg_always_has_value()), so that a literal, a
// call or a definitely assigned local variable does not keep the call from being committed.  The arguments can then
// not match the committed variant only because of the state of a value (no value in an unassigned member or
// variable), which CodeEvaluationHelper::init() handles by resolving the variant again (issue #5686), as for a deleted
// object, or a list or hash freed under a weak reference, which are no value for a type (qore#7760).
const AbstractQoreFunctionVariant* QoreFunction::parseFindVariant(const QoreProgramLocation* loc,
        const type_vec_t& argTypeInfo, const qore_class_private* class_ctx, int& err,
        const QoreTypeInfo* receiver_type_info, QoreTypeParamInstantiation* type_param_inst,
        const type_vec_t* explicit_type_args, const arg_value_vec_t* args_with_value,
        const QoreTypeInfo** deferred_rt, bool drop_pass,
        const AbstractQoreFunctionVariant** deferred_candidate) const {
    if (deferred_candidate) {
        *deferred_candidate = nullptr;
    }
    if (type_param_inst) {
        type_param_inst->clear();
    }
    const unsigned refusals = qore_get_type_refusals();
    // set if a variant was not a candidate because it leaves an argument that always has a value unused (qore#8433)
    bool skipped_drop = false;
    // the lowest match length with the highest score wins
    int score_len = -1;
    // the score for the match of the variant
    int score = -1;
    // the maximum score for the match of the variant
    int max_score = -1;
    // the number of possible matches at runtime (due to missing types at parse time); number of parameters
    int pmatch = -1;
    // the number of arguments matched perfectly in case of a tie score
    int nperfect = -1;
    // the tie-break quality for container matches of equal score and nperfect (qore#8993)
    int score_quality = -1;
    bool best_all_container_exact = false;
    int best_max_score = -1;
    int max_boost_score = -1;
    int max_nonexact_boost_score = -1;
    // number of possible variants
    unsigned npv = 0;

    // pointer to the variant matched
    const AbstractQoreFunctionVariant* variant = nullptr;
    // pointer to the last possible variant matched
    const AbstractQoreFunctionVariant* pvariant = nullptr;
    QoreTypeParamInstantiation best_type_param_inst;
    // variants without type parameters are candidates of a call with explicit type arguments that a generic variant
    // takes, as at run time (issue #6152)
    const bool keep_plain = explicit_type_args && !explicit_type_args->empty()
        && parseHasExplicitTypeArgsVariant(class_ctx, explicit_type_args, receiver_type_info);
    // every argument counts, also one whose type is nothing, as at run time (issue #1897; see runtimeFindVariant())
    unsigned num_args = argTypeInfo.size();

    printd(5, "QoreFunction::parseFindVariant() this: %p %s() vlist: %d ilist: %d num_args: %d\n", this, getName(),
        (int)(vlist.size()), (int)(ilist.size()), num_args);

    QoreFunction* aqf = nullptr;

    // parent class while iterating
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;

    QoreParseOptions po = parse_get_parse_options();

    int cnt = 0;

    // do we need to match at runtime
    bool runtime_match = false;
    bool has_possible_match = false;

    QoreProgram* pgm = getProgram();

    // iterate through inheritance list
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        printd(5, "QoreFunction::parseFindVariant() %p %s testing function %p\n", this, getName(), aqf);
        assert(!aqf->vlist.empty());

        // check committed list
        for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
            // skip if the variant is not accessible
            if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                continue;
            }
            AbstractFunctionSignature* sig = (*i)->getSignature();

            // get variant parse flags
            int64 vflags = (*i)->getFlags();

            // if we should ignore "noop" variants
            bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));

            // ignore "noop" variants if necessary
            if (strict_args && (vflags & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                continue;
            }

            // does the variant accept extra arguments?
            bool uses_extra_args = (*i)->hasVarargs();

            ++cnt;

            // a variant that leaves an argument that always has a value unused ranks below every variant that takes
            // all the arguments, also one of a parent class (qore#8433): it is a candidate only in the search made
            // again when no other variant matches (drop_pass), as the best of those variants; one that may leave an
            // argument with a value unused is a candidate here, and the call is resolved at run time if it is selected
            // (see below)
            if ((qore_parse_extra_args(*i, sig, strict_args, argTypeInfo, args_with_value)
                    == qore_parse_extra_args_e::DROPS) != drop_pass) {
                if (!drop_pass) {
                    skipped_drop = true;
                }
                // in the search made again, any other variant did not match in the first search either
                continue;
            }

            QoreTypeParamInstantiation candidate_inst;
            // a bound that nothing binds at parse time is checked when the call runs, which selects the variant
            // then (issue #6155)
            bool bound_deferred = false;
            if (!qore_parse_infer_candidate_type_args(*i, argTypeInfo, nullptr, receiver_type_info, &candidate_inst,
                    explicit_type_args, keep_plain, bound_deferred)) {
                continue;
            }

            printd(5, "QoreFunction::parseFindVariant() this: %p checking committed %s(%s) variant: %p sig->pt: %d " \
                "sig->mpt: %d score: %d, args: %d\n", this, getName(), sig->getSignatureText(), variant,
                sig->getParamTypes(), sig->getMinParamTypes(), score, num_args);

            // issue 1507: ensure that calls with no arguments and no params are considered a perfect match
            if (!num_args && !sig->numParams()) {
                variant = *i;
                if (type_param_inst) {
                    *type_param_inst = std::move(candidate_inst);
                }
                break;
            }

            // skip variants with signatures with fewer possible elements than the best match already
            if ((int)(sig->numParams() * QTI_IDENT) >= score) {
                int variant_pmatch = 0;
                int pscore = 0;
                int max_pscore = 0;
                int variant_nperfect = 0;
                int pquality = 0;
                bool variant_all_container_exact = true;
                bool variant_runtime_match = bound_deferred;
                bool variant_soft_match = false;  // true if union type partial match (may do runtime dispatch)
                bool ok = true;
                bool needs_type_param_substitution = sig->needsTypeParameterSubstitution();
                // true if no parameter of the variant has a type (see qore_untyped_variant_cannot_win())
                bool variant_untyped = true;

                for (unsigned pi = 0; pi < sig->numParams(); ++pi) {
                    const QoreTypeInfo* t = needs_type_param_substitution
                        ? qore_substitute_type_params_if_needed(sig->getParamTypeInfo(pi), receiver_type_info,
                            &candidate_inst)
                        : sig->getParamTypeInfo(pi);
                    if (QoreTypeInfo::hasType(t)) {
                        variant_untyped = false;
                    }
                    bool pos_has_arg = num_args && num_args > pi;
                    const QoreTypeInfo* a = pos_has_arg ? argTypeInfo[pi] : nullptr;
                    if (pos_has_arg) {
                        pos_has_arg = QoreTypeInfo::hasType(a);
                    }

                    //printd(5, "QoreFunction::parseFindVariant() %s(%s) committed pi: %d num_args: %d t: %s "
                    //    "(has type: %d) a: %s (%p) t->parseAccepts(a): %d\n", getName(), sig->getSignatureText(), pi,
                    //    num_args, QoreTypeInfo::getName(t), QoreTypeInfo::hasType(t), QoreTypeInfo::getName(a), a,
                    //    QoreTypeInfo::parseAccepts(t, a));

                    qore_type_result_e rc = QTI_UNASSIGNED;
                    qore_type_result_e max_rc = QTI_UNASSIGNED;
                    int param_quality = 0;
                    bool param_container_rank = false;
                    if (QoreTypeInfo::hasType(t)) {
                        if (sig->hasDefaultArg(pi)
                                && (QoreTypeInfo::isType(a, NT_NOTHING)
                                    || (QoreTypeInfo::isType(a, NT_NULL)
                                        && qore_is_non_optional_soft_type(t)))) {
                            rc = max_rc = QTI_IDENT;
                            param_quality = QTI_IDENT;
                        } else if (!QoreTypeInfo::hasType(a)) {
                            if (pi < num_args) {
                                // we are missing parse-time type information, we need to match at runtime (HARD)
                                variant_runtime_match = true;
                                break;
                            } else if (sig->hasDefaultArg(pi)) {
                                rc = max_rc = QTI_IGNORE;
                            } else {
                                a = nothingTypeInfo;
                            }
                        }
                    }

                    if (rc == QTI_UNASSIGNED) {
                        bool may_not_match = false;
                        bool may_need_filter = false;
                        rc = QoreTypeInfo::parseAcceptsCallArg(t, qore_variant_match_arg_type(t, a), may_not_match,
                            may_need_filter, max_rc, param_quality, param_container_rank, true);
                        //printd(5, "QoreFunction::parseFindVariant() %s(%s) pi: %d (%s <= %s) rc: %d max_rc: %d "
                        //    "may_not_match: %d\n", getName(), sig->getSignatureText(), pi, QoreTypeInfo::getName(t),
                        //    QoreTypeInfo::getName(a), rc, max_rc, may_not_match);
                        // if we might not match, we have a soft match (union type partial match)
                        if (may_not_match) {
                            variant_soft_match = true;
                            variant_runtime_match = true;  // soft match also requires runtime dispatch flag
                            // For soft matches, treat as a match but mark that runtime dispatch may be needed
                            // Continue to next parameter instead of trying other accept specs
                            if (rc == QTI_IDENT) {
                                ++variant_nperfect;
                            }
                            // Note: has_possible_match will be set after score comparison if this variant is selected
                            // Don't break or return - continue to next parameter
                        } else {
                            if (rc == QTI_IDENT) {
                                ++variant_nperfect;
                            }
                        }
                    }

                    if (rc == QTI_NOT_EQUAL) {
                        qore_note_refused_type(t);
                        ok = false;
                        // raise a detailed parse exception immediately if there is only one variant
                        if (ilist.size() == 1 && aqf->vlist.singular() && qore_program_ops(pgm).getParseExceptionSink()) {
                            return doSingleVariantTypeException(loc, pi, *i, aqf->className(), getName(), sig, t, a,
                                receiver_type_info, &candidate_inst);
                        }
                        break;
                    }
                    ++variant_pmatch;
                    if (rc != QTI_IGNORE && pos_has_arg) {
                        pscore += rc;
                        pquality += param_quality;
                        if (rc != QTI_IDENT && !param_container_rank) {
                            variant_all_container_exact = false;
                        }
                        // parseAcceptsCallArg() returns a max_rc that is at least rc, so it only has to be set when unassigned
                        assert(max_rc == QTI_UNASSIGNED || max_rc >= rc);
                        if (max_rc == QTI_UNASSIGNED) {
                            max_rc = rc;
                        }
                        max_pscore += max_rc;
                    }
                }

                // Handle runtime matching based on type of mismatch
                if (variant_runtime_match) {
                    runtime_match = true;
                    if (variant) {
                        variant = nullptr;
                    }
                    break;
                }

                //printd(5, "QoreFunction::parseFindVariant() this: %p tested %s(%s) ok: %d pscore: %d max_pscore: %d "
                //    "score: %d max_score: %d variant_pmatch: %d variant_nperfect: %d nperfect: %d "
                //    "variant_runtime_match: %d\n", this, getName(), sig->getSignatureText(), ok, pscore, max_pscore,
                //    score, max_score, variant_pmatch, variant_nperfect, nperfect, variant_runtime_match);
                if (!ok) {
                    printd(5, "QoreFunction::parseFindVariant() %s(%s) variant not ok, skipping\n", getName(), sig->getSignatureText());
                    continue;
                }

                // now check if additional args are present
                if ((sig->numParams() < num_args) && !uses_extra_args && strict_args &&
                    check_extra_args(sig, argTypeInfo)) {
                    continue;
                }

                // a variant that takes all its parameters or none does not match a call that gives some of them
                // (qore#7990)
                if (((*i)->getFlags() & QCF_NO_PARTIAL_ARGS) && qore_partial_call_args(sig, num_args)) {
                    continue;
                }

                if (!npv) {
                    pvariant = variant;
                } else {
                    pvariant = nullptr;
                }

                ++npv;

                const bool use_container_quality = best_all_container_exact && variant_all_container_exact;
                if ((pscore > score && max_pscore >= max_score)
                    || (pscore == score
                        && (variant_nperfect > nperfect
                            || (variant_nperfect == nperfect
                                && ((use_container_quality && pquality > score_quality)
                                    || ((!use_container_quality || pquality == score_quality)
                                        && (score_len == -1
                                            || sig->numParams() < static_cast<unsigned>(score_len)))))))) {
                    // if we could possibly match less than another variant
                    // then we have to match at runtime
                    printd(5, "QoreFunction::parseFindVariant() %s(%s) score better: pscore=%d score=%d max_pscore=%d "
                        "max_score=%d nperfect=%d variant_nperfect=%d variant_runtime_match=%d\n", getName(),
                        sig->getSignatureText(), pscore, score, max_pscore, max_score, nperfect, variant_nperfect,
                        variant_runtime_match);
                    if (variant_pmatch < pmatch
                            || (pscore > score && max_boost_score >= pscore)
                            || (pscore == score && max_boost_score > max_pscore)
                            || (pscore == score && !use_container_quality && max_boost_score > pscore)
                            || (pscore == score && variant_nperfect == nperfect && !use_container_quality
                                && pquality < score_quality)
                            || max_nonexact_boost_score >= max_pscore) {
                        printd(5, "QoreFunction::parseFindVariant() %s(%s) variant_pmatch < pmatch, setting runtime\n",
                            getName(), sig->getSignatureText());
                        variant = nullptr;
                        runtime_match = true;
                        break;
                    } else {
                        // only set variant if it's the longest absolute match and the
                        // longest potential match
                        pmatch = variant_pmatch;
                        score = pscore;
                        nperfect = variant_nperfect;
                        score_quality = pquality;
                        best_all_container_exact = variant_all_container_exact;
                        best_max_score = max_pscore;
                        score_len = sig->numParams();
                        printd(5, "QoreFunction::parseFindVariant() assigning variant %p %s(%s)\n", *i, getName(),
                            sig->getSignatureText());
                        variant = *i;
                        best_type_param_inst = candidate_inst;
                        if (type_param_inst) {
                            *type_param_inst = candidate_inst;
                        }
                    }
                } else if (variant_pmatch && (variant_pmatch >= pmatch || max_pscore >= max_score)
                        && !qore_untyped_variant_cannot_win(variant, variant_untyped, variant_pmatch, pmatch,
                            max_pscore, score, num_args)
                        && !(variant && !variant_soft_match && use_container_quality && pscore == score
                            && variant_nperfect == nperfect && pquality < score_quality
                            && max_pscore <= best_max_score)) {
                    if (variant_soft_match && variant) {
                        // soft-match variant (union type partial match) cannot override a
                        // definitively-selected variant — the definitive variant handles ALL
                        // union components safely, while the soft-match one handles only SOME
                        // mark as possible to allow post-loop fallback if no definitive match found
                        has_possible_match = true;
                    } else {
                        // if we could possibly match less than another variant
                        // then we have to match at runtime
                        variant = nullptr;
                        pmatch = variant_pmatch;
                        // the match is ambiguous and is resolved at runtime: score_len keeps the length of the best
                        // match, so that a later variant matching no better than the variants seen so far is not
                        // selected at parse time when the runtime match would select another one
                    }
                }
                if (max_pscore > pscore && max_pscore > max_boost_score) {
                    max_boost_score = max_pscore;
                }
                if (!variant_all_container_exact && max_pscore > pscore && max_pscore > max_nonexact_boost_score) {
                    max_nonexact_boost_score = max_pscore;
                }
            }
        }

        // Finish the class first: a later variant can break a tie. If several candidates remain
        // and no winner is known, a better score in a parent must not decide the call (qore#9774).
        if (!variant && npv > 1 && std::next(aqfi) != aqfe) {
            runtime_match = true;
            if (type_param_inst) {
                type_param_inst->clear();
            }
        }
        if (variant || runtime_match) {
            break;
        }
    }

    assert(!(runtime_match && variant));

    // a parameter with a type that could not be made takes no value: the variant is chosen when the call runs
    if (refusals != qore_get_type_refusals()) [[unlikely]] {
        variant = pvariant = nullptr;
        runtime_match = true;
        if (deferred_rt) {
            *deferred_rt = autoTypeInfo;
        }
    }
    // if no definitive match was found but there are possible (soft-match)
    // variants that could match at runtime, use runtime dispatch
    if (!variant && has_possible_match && !runtime_match) {
        runtime_match = true;
    }

    // no variant can take all the arguments: the search is made again with the variants that leave an argument that
    // always has a value unused as the only candidates, which selects the best of them, as before qore#8433 when no
    // other variant matched, and raises the errors below if none of them matches either
    if (!drop_pass && skipped_drop && !variant && !npv && !runtime_match && !has_possible_match) {
        return parseFindVariant(loc, argTypeInfo, class_ctx, err, receiver_type_info, type_param_inst,
            explicit_type_args, args_with_value, deferred_rt, true);
    }

    // if we only have one possible variant, then assign it, even it it's not a guaranteed match
    if (!variant && pvariant) {
        variant = pvariant;
    }
    // nor is a variant that may leave an argument with a value unused committed when another variant could take all
    // the arguments: it ranks below every such variant when the argument has a value at run time (qore#8433); the
    // variants of the search made again all leave one unused.  With strict arguments in the calling code, the
    // variant is committed, and the excess argument is an error below
    if (variant && !drop_pass && !(parse_get_parse_options() & (PO_REQUIRE_TYPES|PO_STRICT_ARGS))
            && qore_parse_extra_args(variant, variant->getSignature(),
                static_cast<bool>(variant->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS)), argTypeInfo,
                args_with_value) == qore_parse_extra_args_e::MAY_DROP) {
        const QoreTypeInfo* drop_union_rt = deferred_rt
            ? qore_deferred_chosen_return_type(variant, receiver_type_info, type_param_inst) : nullptr;
        if (parseTakesAllVariantMayMatch(variant, argTypeInfo, class_ctx, po,
                deferred_rt ? &drop_union_rt : nullptr)) {
            printd(5, "QoreFunction::parseFindVariant() %s(): the variant may leave an argument unused\n",
                getName());
            // the call has the type of a value of any of the variants that could be resolved, or no type if they
            // have none in common (the type of a call resolved at run time is otherwise that of the function's own
            // variants, and a variant of a parent class can be resolved)
            if (deferred_rt) {
                *deferred_rt = drop_union_rt ? drop_union_rt : autoTypeInfo;
            }
            variant = nullptr;
            runtime_match = true;
            if (type_param_inst) {
                type_param_inst->clear();
            }
        }
    }
    // a variant is committed only when no other variant could be resolved at run time; an argument can have no
    // value then whatever its type (issue #5686)
    const QoreTypeInfo* union_rt = deferred_rt && variant
        ? qore_deferred_chosen_return_type(variant, receiver_type_info, type_param_inst) : nullptr;
    if (variant && npv + cnt > 1 && parseOtherVariantMayMatch(variant, receiver_type_info, &best_type_param_inst,
            argTypeInfo, class_ctx, po, args_with_value, nullptr, deferred_rt ? &union_rt : nullptr)) {
        printd(5, "QoreFunction::parseFindVariant() %s(): another variant could match at run time\n", getName());
        // the call has the type of a value of any of the variants that could be resolved (issue #5686)
        if (deferred_rt) {
            *deferred_rt = union_rt;
        }
        if (deferred_candidate && !drop_pass) {
            *deferred_candidate = variant;
        }
        variant = nullptr;
        runtime_match = true;
        if (type_param_inst) {
            type_param_inst->clear();
        }
    }
    if (!variant && !runtime_match && pmatch == -1 && qore_program_ops(pgm).getParseExceptionSink()) {
        QoreStringNode* desc = new QoreStringNode("no variant matching '");
        do_call_str(*desc, this, argTypeInfo, explicit_type_args, receiver_type_info);
        desc->concat("' can be found; ");
        if (!cnt) {
            desc->concat("no variants were accessible in this context");
        } else {
            if (explicit_type_args && !explicit_type_args->empty() && !keep_plain) {
                desc->concat("the explicit type arguments did not match any accessible variant; ");
            }
            desc->concat("the following variants were tested:");

            last_class = 0;
            internal_access = false;

            // add variants tested
            // iterate through inheritance list
            for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
                aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
                if (!aqf) {
                    break;
                }

                for (vlist_t::const_iterator i = aqf->vlist.begin(), e = aqf->vlist.end(); i != e; ++i) {
                    // skip if the variant is not accessible
                    if (last_class && skip_method_variant(aqf, *i, class_ctx, internal_access)) {
                        continue;
                    }

                    // if we should ignore "noop" variants
                    bool strict_args = static_cast<bool>((*i)->getParseOptions(po) & (PO_REQUIRE_TYPES|PO_STRICT_ARGS));

                    // ignore "noop" variants if necessary
                    if (strict_args && ((*i)->getFlags() & (QCF_NOOP | QCF_RUNTIME_NOOP))) {
                        continue;
                    }

                    desc->concat("\n   ");
                    QoreTypeParamInstantiation candidate_inst;
                    const QoreTypeParamInstantiation* display_inst =
                        get_parse_display_type_param_inst(*i, argTypeInfo, nullptr, receiver_type_info,
                            candidate_inst, explicit_type_args);
                    add_variant_call_signature(*desc, *i, aqf->className(), getName(), (*i)->getSignature(),
                        receiver_type_info, display_inst, false);
                }
            }
        }
        qore_program_private::makeParseException(pgm, *loc, "PARSE-TYPE-ERROR", desc);
        if (!err) {
            err = -1;
        }
    } else if (variant) {
        int64 flags = variant->getFlags();
        if (flags & (QCF_NOOP | QCF_RUNTIME_NOOP)) {
            QoreStringNode* desc = getNoopError(this, aqf, variant);
            desc->concat("; to disable this warning, use '%disable-warning call-with-type-errors' in your code");
            qore_program_private::makeParseWarning(pgm, *loc, QP_WARN_CALL_WITH_TYPE_ERRORS,
                "CALL-WITH-TYPE-ERRORS", desc);
        }

        if (qore_program_ops(pgm).getParseExceptionSink() && qore_check_date_subtype_args(loc, variant, aqf->className(), getName(),
                argTypeInfo, receiver_type_info, &best_type_param_inst) && !err) {
            err = -1;
        }

        AbstractFunctionSignature* sig = variant->getSignature();
        if (!variant->hasVarargs() && num_args > sig->numParams()) {
            if (warn_excess_args(loc, this, argTypeInfo, variant, sig, receiver_type_info, &best_type_param_inst)
                    && !err) {
                err = -1;
            }
        }

        // a call is not committed to a variant whose module tells when it is called whether it can be called: the
        // run-time search, which checks it for each call, resolves the call (qore#8285); the checks of the variant
        // above are made, as it is the variant called while it can be, and the call has the type of a call resolved
        // at run time, as the run-time search can select another variant that matches the call
        if (variant->getFlags() & QCF_CONDITIONAL_ACCESS) {
            variant = nullptr;
            if (type_param_inst) {
                type_param_inst->clear();
            }
        } else if (refusals != qore_get_type_refusals()) [[unlikely]] {
            // nor if another variant has a type that could not be made
            variant = nullptr;
            if (type_param_inst) {
                type_param_inst->clear();
            }
            if (deferred_rt) {
                *deferred_rt = autoTypeInfo;
            }
        }
    }

    /*
    {
        QoreString desc("(");
        for (int i = 0; i < argTypeInfo.size(); ++i)
            desc.sprintf("%s, ", QoreTypeInfo::getName(argTypeInfo[i]));
        if (desc.size() > 1)
            desc.terminate(desc.size() - 2);
        desc.concat(")");
        printd(0, "QoreFunction::parseFindVariant() this: %p %s%s%s() pmatch: %d call args: '%s' returning %p "
            "(class %s) %s(%s) flags: %lld runtime_match: %d\n", this, className() ? className() : "",
            className() ? "::" : "", getName(), pmatch, desc.c_str(), variant,
            variant && className() ? reinterpret_cast<const MethodVariant*>(variant)->getClass()->getName() : "n/a",
            getName(), variant ? variant->getSignature()->getSignatureText() : "n/a",
            variant ? variant->getFlags() : 0ll, runtime_match);
    }
    */

    /*
    printd(5, "QoreFunction::parseFindVariant() this: %p %s%s%s() returning %p %s(%s) flags: %lld (varargs: %s) "
        "num_args: %d (line: %d)\n",
        this, className() ? className() : "", className() ? "::" : "", getName(), variant, getName(),
        variant ? variant->getSignature()->getSignatureText() : "n/a", variant ? variant->getFlags() : 0ll,
        (variant ? variant->getFlags() : 0ll) & QCF_USES_EXTRA_ARGS ? "true" : "false",
        num_args, loc ? loc->start_line : -1);
    */

    return variant;
}

//! enters the explicit Program of a call of a user function that the Program does not define
/** A call made in another Program (QoreProgram::callFunction()) of a function defined elsewhere (an imported
    function, a module function) runs in the Program that defined the function, and is made from the call's Program:
    that Program is entered first, so that it is the caller of the function, with its restrictions and its sandbox,
    as for a call that its own code makes.  Nothing is done if the call's Program is the current one or the function's

    The arguments of the call are the caller's: arguments that need evaluation (an AST call through a call reference,
    whose Program is the one that created the reference, gives its argument expressions) are evaluated in the
    caller's context before the call's Program is entered, as the locals they read exist only there; see getArgs()
*/
class QoreCallProgramEntryHelper {
public:
    //! @param td the current thread's data (qore_get_thread_data(); qore#5725)
    DLLLOCAL QoreCallProgramEntryHelper(ExceptionSink* xsink, RuntimeConfig& rc, ThreadData* td, QoreProgram* call_pgm,
            QoreProgram* exec_pgm, const QoreListNode* args = nullptr) : eval_args(xsink) {
        if (call_pgm && exec_pgm && call_pgm != exec_pgm && call_pgm != runtime_get_program(td)) {
            if (args && args->needs_eval()) {
                // calls made while the arguments are evaluated are not the call of a call reference that makes
                // this call; the call is then made with the evaluated arguments
                QoreCallReferenceArgEvalHelper ref_arg_eval(rc, args);
                eval_args.assignEval(args);
                if (*xsink) {
                    return;
                }
                evaluated = true;
                ref_arg_eval.evaluated(*eval_args);
            }
            ptcch.emplace(xsink, call_pgm, true);
        }
    }

    //! returns the arguments to give the call: those evaluated before the call's Program was entered, if any, else
    //! \a args
    DLLLOCAL const QoreListNode* getArgs(const QoreListNode* args) const {
        return evaluated ? *eval_args : args;
    }

    QoreCallProgramEntryHelper(const QoreCallProgramEntryHelper&) = delete;
    QoreCallProgramEntryHelper& operator=(const QoreCallProgramEntryHelper&) = delete;

private:
    //! the arguments evaluated in the caller's context; declared before the entry, so that they are released after
    //! the thread has left the call's Program, in the caller's context
    QoreListNodeEvalOptionalRefHolder eval_args;
    std::optional<ProgramThreadCountContextHelper> ptcch;
    bool evaluated = false;
};

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL, then it is
// identified at run time
template <bool LexicalInvocation, bool NAMED>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreFunction::evalFunctionImpl(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
        LexicalSemanticPolicy invocation_policy, const name_vec_t* arg_names) const {
    assert(NAMED == static_cast<bool>(arg_names));
    const char* fname = getName();

    // issue #3027: catch recursive references during parse initialization
    if (!parse_init_done) {
        SimpleRefHolder<QoreStringNode> desc(new QoreStringNode("recursive reference to "));
        const char* class_name = className();
        if (class_name) {
            desc->sprintf("method %s::", class_name);
        } else {
            desc->concat("function ");
        }
        desc->sprintf("%s(", fname);
        if (variant) {
            desc->concat(variant->getSignature()->getSignatureText());
        }
        desc->concat(") during parse initialization");
        xsink->raiseException("PARSE-EXCEPTION", desc.release());
        return QoreValue();
    }

    // a user function runs in the Program that defined it, as a method runs in its class's (see
    // qore_get_function_pgm_context()); the holder keeps that Program until the call has left it
    QoreSourceProgramHolder exec_pgm_holder(xsink);
    QoreProgram* exec_pgm = qore_get_function_pgm_context(this, variant, exec_pgm_holder, pgm);
    if (*xsink) {
        return QoreValue();
    }
    // the thread's data, looked up once for the helpers of the call (qore#5725); never the Program, which they change
    ThreadData* td = qore_get_thread_data();
    // a call made in another Program (QoreProgram::callFunction()) of a function that it does not define is made
    // from that Program: it is entered first, so its restrictions and its sandbox apply as for a call of its own code
    QoreCallProgramEntryHelper call_pgm_entry(xsink, rc, td, pgm, exec_pgm, args);
    if (*xsink) {
        return QoreValue();
    }
    // issue #3024: make the caller's call context available
    ProgramCallContextHelper pcch(td, pgm);
    if constexpr (NAMED) {
        // the call's semantic policy (a legacy AST call) is applied by the helper (see initImpl())
        CodeEvaluationHelper ceh(xsink, rc, this, variant, fname, call_pgm_entry.getArgs(args), nullptr, nullptr,
            nullptr, exec_pgm, nullptr, explicit_type_param_instantiation, call_flags, *arg_names, invocation_policy);
        // a call that only converts its arguments ends here, also in the calls below (qore#9731)
        if (*xsink || invocation_policy.convertsArgsOnly()) {
            return QoreValue();
        }
        return invocation_policy.isDefault() ? variant->evalFunction(xsink, ceh)
            : variant->evalLexicalFunction(xsink, ceh);
    } else if constexpr (LexicalInvocation) {
        CodeEvaluationHelper ceh(invocation_policy, xsink, rc, this, variant, fname, call_pgm_entry.getArgs(args), nullptr, nullptr,
            CT_UNUSED, false, nullptr, exec_pgm, nullptr, explicit_type_param_instantiation, call_flags);
        if (*xsink || invocation_policy.convertsArgsOnly()) {
            return QoreValue();
        }
        return variant->evalLexicalFunction(xsink, ceh);
    } else {
        CodeEvaluationHelper ceh(xsink, rc, this, variant, fname, call_pgm_entry.getArgs(args), nullptr, nullptr,
            CT_UNUSED, false, nullptr, exec_pgm, nullptr, explicit_type_param_instantiation, call_flags, td);
        if (*xsink) {
            return QoreValue();
        }
        return variant->evalFunction(xsink, ceh);
    }
}

QoreValue QoreFunction::evalFunction(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags) const {
    return evalFunctionImpl<false>(variant, args, pgm, rc, xsink, explicit_type_param_instantiation, call_flags, {});
}

QoreValue QoreFunction::evalFunction(const AbstractQoreFunctionVariant* variant, const QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
        LexicalSemanticPolicy invocation_policy) const {
    return evalFunctionImpl<true>(variant, args, pgm, rc, xsink, explicit_type_param_instantiation, call_flags, invocation_policy);
}

QoreValue QoreFunction::evalFunctionNamed(const QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        unsigned call_flags, const name_vec_t& arg_names, LexicalSemanticPolicy invocation_policy) const {
    return evalFunctionImpl<false, true>(nullptr, args, pgm, rc, xsink, explicit_type_param_instantiation,
        call_flags, invocation_policy, &arg_names);
}

// if the variant was identified at parse time, then variant will not be NULL, otherwise if NULL, then it is
// identified at run time
template <bool LexicalInvocation, bool NAMED>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreFunction::evalFunctionTmpArgsImpl(const AbstractQoreFunctionVariant* variant, QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
        LexicalSemanticPolicy invocation_policy, const name_vec_t* arg_names) const {
    assert(NAMED == static_cast<bool>(arg_names));
    const char* fname = getName();
    // a user function runs in the Program that defined it, as a method runs in its class's (see
    // qore_get_function_pgm_context()); the holder keeps that Program until the call has left it
    QoreSourceProgramHolder exec_pgm_holder(xsink);
    QoreProgram* exec_pgm = qore_get_function_pgm_context(this, variant, exec_pgm_holder, pgm);
    if (*xsink) {
        return QoreValue();
    }
    // a call made in another Program (QoreProgram::callFunction()) of a function that it does not define is made
    // from that Program: it is entered first, so its restrictions and its sandbox apply as for a call of its own code
    // the thread's data, looked up once for the helpers of the call (qore#5725); never the Program, which they change
    ThreadData* td = qore_get_thread_data();
    QoreCallProgramEntryHelper call_pgm_entry(xsink, rc, td, pgm, exec_pgm);
    if (*xsink) {
        return QoreValue();
    }
    // issue #3024: make the caller's call context available
    ProgramCallContextHelper pcch(td, pgm);
    if constexpr (NAMED) {
        // the call's semantic policy (a legacy AST call) is applied by the helper (see initImpl())
        CodeEvaluationHelper ceh(xsink, rc, this, variant, fname, args, nullptr, nullptr, nullptr, exec_pgm, nullptr,
            explicit_type_param_instantiation, call_flags, *arg_names, invocation_policy);
        if (*xsink || invocation_policy.convertsArgsOnly()) {
            return QoreValue();
        }
        return invocation_policy.isDefault() ? variant->evalFunction(xsink, ceh)
            : variant->evalLexicalFunction(xsink, ceh);
    } else if constexpr (LexicalInvocation) {
        CodeEvaluationHelper ceh(invocation_policy, xsink, rc, this, variant, fname, args, nullptr, nullptr, CT_UNUSED, false, nullptr,
            exec_pgm, nullptr, explicit_type_param_instantiation, call_flags);
        if (*xsink || invocation_policy.convertsArgsOnly()) {
            return QoreValue();
        }
        return variant->evalLexicalFunction(xsink, ceh);
    } else {
        CodeEvaluationHelper ceh(xsink, rc, this, variant, fname, args, nullptr, nullptr, CT_UNUSED, false, nullptr,
            exec_pgm, nullptr, explicit_type_param_instantiation, call_flags, false, nullptr, td);
        if (*xsink) {
            return QoreValue();
        }
        return variant->evalFunction(xsink, ceh);
    }
}

QoreValue QoreFunction::evalFunctionTmpArgs(const AbstractQoreFunctionVariant* variant, QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags) const {
    return evalFunctionTmpArgsImpl<false>(variant, args, pgm, rc, xsink, explicit_type_param_instantiation, call_flags, {});
}

QoreValue QoreFunction::evalFunctionTmpArgs(const AbstractQoreFunctionVariant* variant, QoreListNode* args,
        QoreProgram *pgm, RuntimeConfig& rc, ExceptionSink* xsink,
        const QoreTypeParamInstantiation* explicit_type_param_instantiation, unsigned call_flags,
        LexicalSemanticPolicy invocation_policy) const {
    return evalFunctionTmpArgsImpl<true>(variant, args, pgm, rc, xsink, explicit_type_param_instantiation, call_flags, invocation_policy);
}

QoreValue QoreFunction::evalFunctionTmpArgsNamed(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        unsigned call_flags, const name_vec_t& arg_names, LexicalSemanticPolicy invocation_policy) const {
    return evalFunctionTmpArgsImpl<false, true>(nullptr, args, pgm, rc, xsink, explicit_type_param_instantiation,
        call_flags, invocation_policy, &arg_names);
}

// finds a variant and checks variant capabilities against current
// program parse options
template <bool LexicalInvocation>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreFunction::evalDynamicImpl(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink,
        LexicalSemanticPolicy invocation_policy) const {
    const char* fname = getName();
    const AbstractQoreFunctionVariant* variant = nullptr;
    // see evalFunction(); a builtin function runs in the current Program, as before
    QoreSourceProgramHolder exec_pgm_holder(xsink);
    QoreProgram* exec_pgm = qore_get_function_pgm_context(this, variant, exec_pgm_holder, nullptr);
    if (*xsink) {
        return QoreValue();
    }
    if constexpr (LexicalInvocation) {
        CodeEvaluationHelper ceh(invocation_policy, xsink, rc, this, variant, fname, args, nullptr, nullptr, CT_UNUSED, false, nullptr,
            exec_pgm);
        if (*xsink) {
            return QoreValue();
        }
        return variant->evalLexicalFunction(xsink, ceh);
    } else {
        CodeEvaluationHelper ceh(xsink, rc, this, variant, fname, args, nullptr, nullptr, CT_UNUSED, false, nullptr,
            exec_pgm);
        if (*xsink) {
            return QoreValue();
        }
        return variant->evalFunction(xsink, ceh);
    }
}

QoreValue QoreFunction::evalDynamic(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink) const {
    return evalDynamicImpl<false>(args, rc, xsink, {});
}

QoreValue QoreFunction::evalDynamic(const QoreListNode* args, RuntimeConfig& rc, ExceptionSink* xsink,
        LexicalSemanticPolicy invocation_policy) const {
    return evalDynamicImpl<true>(args, rc, xsink, invocation_policy);
}

template <bool LexicalInvocation>
QORE_INTERN_ALWAYS_INLINE QoreValue QoreFunction::evalDynamicTmpArgsImpl(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        LexicalSemanticPolicy invocation_policy) const {
    const char* fname = getName();
    const AbstractQoreFunctionVariant* variant = nullptr;
    // see evalFunction()
    QoreSourceProgramHolder exec_pgm_holder(xsink);
    QoreProgram* exec_pgm = qore_get_function_pgm_context(this, variant, exec_pgm_holder, pgm);
    if (*xsink) {
        return QoreValue();
    }
    // a call made in another Program (QoreProgram::callFunction()) of a function that it does not define is made
    // from that Program: it is entered first, so its restrictions and its sandbox apply as for a call of its own code
    // the thread's data, looked up once for the helpers of the call (qore#5725)
    ThreadData* td = qore_get_thread_data();
    QoreCallProgramEntryHelper call_pgm_entry(xsink, rc, td, pgm, exec_pgm);
    if (*xsink) {
        return QoreValue();
    }
    ProgramCallContextHelper pcch(td, pgm);
    // the explicit type arguments of the call select the variant, as for a parsed call (see evalFunction())
    if constexpr (LexicalInvocation) {
        CodeEvaluationHelper ceh(invocation_policy, xsink, rc, this, variant, fname, args, nullptr, nullptr, CT_UNUSED, false, nullptr,
            exec_pgm, nullptr, explicit_type_param_instantiation);
        if (*xsink) {
            return QoreValue();
        }
        return variant->evalLexicalFunction(xsink, ceh);
    } else {
        CodeEvaluationHelper ceh(xsink, rc, this, variant, fname, args, nullptr, nullptr, CT_UNUSED, false, nullptr,
            exec_pgm, nullptr, explicit_type_param_instantiation, 0, false, nullptr, td);
        if (*xsink) {
            return QoreValue();
        }
        return variant->evalFunction(xsink, ceh);
    }
}

QoreValue QoreFunction::evalDynamicTmpArgs(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation) const {
    return evalDynamicTmpArgsImpl<false>(args, pgm, rc, xsink, explicit_type_param_instantiation, {});
}

QoreValue QoreFunction::evalDynamicTmpArgs(QoreListNode* args, QoreProgram* pgm, RuntimeConfig& rc,
        ExceptionSink* xsink, const QoreTypeParamInstantiation* explicit_type_param_instantiation,
        LexicalSemanticPolicy invocation_policy) const {
    return evalDynamicTmpArgsImpl<true>(args, pgm, rc, xsink, explicit_type_param_instantiation, invocation_policy);
}

void QoreFunction::refImportedDecls() {
    std::shared_ptr<QoreTypeDeclRefs> refs;
    for (const AbstractQoreFunctionVariant* v : vlist) {
        const UserVariantBase* uvb = v->getUserVariantBase();
        if (!uvb) {
            continue;
        }
        if (!refs) {
            refs = std::make_shared<QoreTypeDeclRefs>();
        }
        const UserSignature* sig = uvb->getUserSignature();
        refs->addMortalParts(sig->getReturnTypeInfo());
        for (unsigned i = 0, e = sig->numParams(); i < e; ++i) {
            refs->addMortalParts(sig->getParamTypeInfo(i));
        }
        // the type of a type parameter does not lead to its default type and its bound
        for (size_t i = 0, e = sig->getTypeParameterCount(); i < e; ++i) {
            refs->addMortalParts(sig->getTypeParameterDefaultTypeInfo(i));
            refs->addMortalParts(sig->getTypeParameterBoundTypeInfo(i));
        }
    }
    if (refs && refs->empty()) {
        refs.reset();
    }
    imported_decl_refs = std::move(refs);
}

void QoreFunction::addBuiltinVariant(AbstractQoreFunctionVariant* variant) {
    assert(variant->getCallType() == CT_BUILTIN);
    // Check for duplicate parameter signatures — can happen when a binary module's init()
    // re-initializes a class that was already initialized by a dependency module
    // (e.g., grpc init calls initProtobufSchemaClass which protobuf already added).
    {
        AbstractFunctionSignature* sig = variant->getSignature();
        for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
            AbstractFunctionSignature* vs = (*i)->getSignature();
            unsigned tp = vs->numParams();
            if (tp != sig->numParams()) {
                continue;
            }
            bool different = false;
            for (unsigned pi = 0; pi < tp; ++pi) {
                if (vs->getParamTypeInfo(pi) != sig->getParamTypeInfo(pi)) {
                    different = true;
                    break;
                }
            }
            if (!different) {
                // Duplicate — skip it
                printd(1, "QoreFunction::addBuiltinVariant() this: %p %s(%s) duplicate skipped\n",
                    this, getName(), sig->getSignatureText());
                variant->deref();
                return;
            }
        }
    }
    if (!has_builtin) {
        has_builtin = true;
    }
    if (all_priv) {
        all_priv = false;
    }
    if (!has_pub) {
        has_pub = true;
    }
    addVariant(variant);
}

UserVariantExecHelper::~UserVariantExecHelper() {
    if (!uvb) {
        return;
    }
    UserSignature* sig = uvb->getUserSignature();
    // uninstantiate local vars from param list
    for (unsigned i = 0; i < sig->numParams(); ++i) {
        //printd(5, "UserVariantExecHelper::~UserVariantExecHelper() this: %p %s %d/%d %p lv: %s (%s)\n", this,
        //    sig->getSignatureText(), i, sig->numParams(), sig->lv[i], sig->lv[i]->getName(),
        //    sig->lv[i]->getValueTypeName());
        sig->lv[i]->uninstantiate(xsink);
    }
    // the hold of the Program that compiled code that runs in another Program (see holdForeignCodeProgram()) is
    // released by the base context after the parameters, which can refer to the types of that Program
}

QoreProgram* UserVariantExecHelper::getExecutionProgram(const UserVariantBase* uvb, CodeEvaluationHelper* ceh) {
    QoreProgram* pgm = ceh ? ceh->getExecutionProgram() : nullptr;
    return pgm ? pgm : uvb->pgm;
}

QoreParseOptions get_user_variant_runtime_po_override_mask() {
    return QoreParseOptions(PO_LOCKDOWN | PO_NO_EMBEDDED_LOGIC | PO_NO_LOCALE_CONTROL | PO_NO_DEBUGGING
        | PO_ALLOW_INJECTION | PO_ALLOW_DEBUGGER);
}

QoreParseOptions qore_compose_module_call_parse_options(const QoreParseOptions& own_po,
        const QoreParseOptions& caller_po) {
    // the explicitly-allowed options are granted only if both have them; every other option restricts
    const QoreParseOptions positive(PO_ALLOW_INJECTION | PO_ALLOW_DEBUGGER);
    return ((own_po | caller_po) & ~positive) | ((own_po & caller_po) & positive);
}

QoreParseOptions get_module_own_access_parse_options() {
    return QoreParseOptions(QORE_MODULE_OWN_ACCESS_OPTIONS);
}

//! returns \a po with the options of get_module_own_access_parse_options() taken from the module's Program
static QoreParseOptions keep_module_own_access_parse_options(const QoreParseOptions& po,
        const QoreProgram* module_pgm) {
    const QoreParseOptions own_access = get_module_own_access_parse_options();
    return (po & ~own_access) | (qore_program_private::getParseOptions(*module_pgm) & own_access);
}

QoreParseOptions qore_relieve_module_declared_domains(const QoreParseOptions& po, const QoreCallerCode* code) {
    // the domains are read only with a Program: the capture sets both, and code without one has none
    if (!code || !code->pgm) {
        return po;
    }
    // the uncontrolled-API domain that a capability declared for its own Program's code while it runs in the
    // capability (qore#8624); the restriction classes it declared are applied by qore_uncontrolled_api_library_relief(),
    // and no capability grants a real domain
    const int64 dom = code->getDomains() | (qore_capability_relief(code->pgm) & QDOM_UNCONTROLLED_API);
    return dom ? po & ~QoreParseOptions(dom) : po;
}

QoreParseOptions qore_relieve_running_module_code_declared_domains(const QoreParseOptions& po,
        const ThreadData* td, const QoreProgram* pgm) {
    if (!pgm || runtime_get_module_call_program(td) != pgm) {
        return po;
    }
    // the code running is decided now, and the relief lifts only the domains that the decision read (qore#9013)
    const QoreCallerCode code = runtime_caller_code_program(td, pgm);
    return qore_relieve_module_declared_domains(po, &code);
}

bool qore_program_is_module(const QoreProgram* pgm) {
    return qore_program_is_module_inline(pgm);
}

void qore_program_get_creators(const QoreProgram* pgm, std::vector<qore_program_id_t>& ids) noexcept {
    try {
        ids = qore_program_private::getCreatorIds(*pgm);
    } catch (std::bad_alloc&) {
        // without its creators, the export boundary of the module applies to them as well
        ids.clear();
    }
}

//! sets \a o, which the caller creates without an override, to the override of a call of module code; see
//! qore_get_module_call_runtime_po_override()
static void qore_set_module_call_runtime_po_override(QoreCallParseOptionsOverride& o, const QoreProgram* module_pgm,
        const QoreParseOptions* caller_po, const QoreProgram* caller_pgm, ThreadData* td);

QoreCallParseOptionsOverride qore_get_module_call_runtime_po_override(const QoreProgram* module_pgm,
        const QoreParseOptions& caller_po, const QoreProgram* caller_pgm) {
    return qore_get_module_call_runtime_po_override(module_pgm, &caller_po, caller_pgm, qore_get_thread_data());
}

QoreCallParseOptionsOverride qore_get_module_call_runtime_po_override(const QoreProgram* module_pgm,
        const QoreParseOptions* caller_po, const QoreProgram* caller_pgm, ThreadData* td) {
    QoreCallParseOptionsOverride o;
    qore_set_module_call_runtime_po_override(o, module_pgm, caller_po, caller_pgm, td);
    return o;
}

static void qore_set_module_call_runtime_po_override(QoreCallParseOptionsOverride& o, const QoreProgram* module_pgm,
        const QoreParseOptions* caller_po, const QoreProgram* caller_pgm, ThreadData* td) {
    assert(qore_program_is_module(module_pgm));
    o.td = td;
    // module code that code compiled in another Program than the one it runs in calls runs for that code: the
    // restrictions that it was compiled with stay the calling code's (qore#7202)
    o.code_pgm = runtime_get_foreign_code_program(td);
    o.mask = get_user_variant_runtime_po_override_mask();
    const QoreParseOptions& own_po = qore_program_private::getParseOptions(*module_pgm);
    o.replace = get_module_own_access_parse_options();
    o.override_pgm = module_pgm;
    // this is the boundary of every call into module code from another Program, for functions and methods alike, and
    // of every call of module code by module code that does not keep the override in effect (see
    // runtime_module_call_override_in_effect()).  A module is a capability: once it is loaded, any caller can use
    // it, and its code runs with its own options; only the sandbox governs it at run time
    if (!runtime_module_call_inherits_caller_restrictions(td, caller_pgm)) {
        o.value = own_po;
        return;
    }
    // for a sandboxed caller, the caller's restrictions are part of its sandbox: the module code also runs with them
    // (the restricting options of both and only the explicitly-allowed options that both have), and passes them on to
    // the module code it calls, also when the module's own options have them already.  Only then are the caller's
    // restrictions composed and recorded in the override (caller_restrictions); no record of a caller's restrictions
    // is made here for any other caller
    o.sandboxed = true;
    // the application that the module code runs for: the caller's, or for module code that calls module code, the
    // one that the calling module code runs for (qore#7010); recorded also when the caller has no restrictions that the
    // module does not have, which leaves module_pgm unset (see runtime_get_sandboxed_module_call_app_id())
    o.app_pgm_id = runtime_get_sandboxed_call_app_id(td, caller_pgm);
    QoreParseOptions composed = keep_module_own_access_parse_options(
        qore_compose_module_call_parse_options(own_po,
            caller_po ? *caller_po : runtime_get_effective_parse_options_for(td, caller_pgm)), module_pgm);
    if ((composed & o.mask) == (own_po & o.mask)) {
        o.value = own_po;
        return;
    }
    o.value = composed;
    // the restricting options that the module has only because its caller has them
    o.caller_restrictions = o.value & o.mask & ~own_po & ~QoreParseOptions::POSITIVE_OPTIONS;
    if (o.caller_restrictions) {
        // the application was recorded above: also for module code that calls module code, the application of the
        // sandboxed caller, not the Program of the calling module (qore#7010)
        o.module_pgm = module_pgm;
    }
}

void qore_set_user_call_runtime_po_override_slow(RuntimeParseOptionsOverrideHelper& helper,
        const QoreProgram* exec_pgm, const UserVariantBase* uvb, const QoreParseOptions* caller_po,
        const QoreProgram* caller_pgm) {
    bool module_code = qore_program_is_module_inline(uvb->pgm);
    QoreCallParseOptionsOverride o;
    if (exec_pgm && exec_pgm != uvb->pgm) {
        // the code runs in another Program than the one that compiled it, whose state it would change, so its caller
        // restrictions all apply
        o.mask = get_user_variant_runtime_po_override_mask();
        if (module_code) {
            o.value = keep_module_own_access_parse_options(
                qore_compose_module_call_parse_options(qore_program_private::getParseOptions(*exec_pgm),
                    caller_po ? *caller_po : runtime_get_effective_parse_options_for(caller_pgm)), uvb->pgm);
            o.replace = get_module_own_access_parse_options();
        } else {
            // code compiled in another Program is never the code of the Program that it runs in (qore#7202): it runs
            // with the restricting options of both and only the explicitly-allowed options that both have, and the
            // checks of the calling code count the Program that compiled it (QoreRuntimePoState::code_pgm).  The
            // call holds that Program (UserVariantExecHelper), and its options only gain restrictions
            o.value = qore_compose_module_call_parse_options(qore_program_private::getParseOptions(*exec_pgm),
                qore_program_private::getParseOptions(*uvb->pgm));
            o.code_pgm = uvb->pgm;
        }
        helper.set(o);
        return;
    }
    assert(module_code);
    ThreadData* td = qore_get_thread_data();
    // module code called by code of its own module in the module's Program: the override that the call would set is
    // the one in effect, which was set where the thread entered the module's code (see
    // runtime_module_call_override_in_effect())
    if (caller_pgm == uvb->pgm && runtime_module_call_override_in_effect(td, uvb->pgm)) {
        return;
    }
    qore_set_module_call_runtime_po_override(o, uvb->pgm, caller_po, caller_pgm, td);
    helper.set(td, o);
}

// Thread-local stack-top pointer for the "current builtin source location"
// pushed by QoreBuiltinSrcLocHelper.  qpp emits one helper instance per
// builtin-variant registration call (addBuiltinVariant / addMethod /
// addConstructor / ...); the variant's base-class ctor reads this and
// stashes it on the variant so reflection can report the real .qpp file
// and line instead of the generic loc_builtin sentinel.
static thread_local const QoreProgramLocation* t_builtin_src_loc = nullptr;

const QoreProgramLocation* get_current_builtin_src_loc() {
    return t_builtin_src_loc;
}

// Intern pool for QoreBuiltinSrcLocHelper source locations.  The helper
// is stack-allocated (RAII scope), but the QoreProgramLocation pointer
// it pushes is stashed on a variant that outlives the helper.  The pool
// therefore owns each location until static destruction.
namespace {
struct BuiltinLocKey {
    std::string file;
    int line;
    bool operator==(const BuiltinLocKey& o) const {
        return line == o.line && file == o.file;
    }
};
struct BuiltinLocKeyHash {
    size_t operator()(const BuiltinLocKey& k) const noexcept {
        return std::hash<std::string>{}(k.file)
            ^ (static_cast<size_t>(k.line) * 0x9E3779B97F4A7C15ULL);
    }
};
} // anonymous namespace

static QoreNeverDestroyed<std::mutex> g_builtin_loc_mutex_storage;
static std::mutex& g_builtin_loc_mutex = g_builtin_loc_mutex_storage.value;
static QoreNeverDestroyed<std::unordered_map<BuiltinLocKey, std::unique_ptr<QoreProgramLocation>, BuiltinLocKeyHash>>
    g_builtin_loc_pool_storage;
static std::unordered_map<BuiltinLocKey, std::unique_ptr<QoreProgramLocation>, BuiltinLocKeyHash>& g_builtin_loc_pool
    = g_builtin_loc_pool_storage.value;
// the location pool can be used in a child process created with fork() (see QoreForkHandlers.h)
static QoreNeverDestroyed<QoreForkStdMutex> builtin_loc_fork_handler(g_builtin_loc_mutex, QFLR_LEAF,
    "builtin_locations");

// the calls that wait for another thread's lowering use one lock and condition: a child of fork() gets them free, with
// no waiting threads (see QoreRetryableOnce)
static QoreNeverDestroyed<QoreForkStdMutex> retryable_once_fork_handler(QoreRetryableOnceSync::get().m, QFLR_LEAF,
    "retryable_once", QFLM_ACQUIRE,
    std::initializer_list<std::condition_variable*>{&QoreRetryableOnceSync::get().cond});

static const QoreProgramLocation* intern_builtin_src_loc(const char* file, int line) {
    if (!file) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lk(g_builtin_loc_mutex);
    auto [it, inserted] = g_builtin_loc_pool.try_emplace(BuiltinLocKey{file, line}, nullptr);
    if (inserted) {
        it->second.reset(new QoreProgramLocation(it->first.file.c_str(), line, line));
    }
    return it->second.get();
}

QoreBuiltinSrcLocHelper::QoreBuiltinSrcLocHelper(const char* file, int line)
        : saved(t_builtin_src_loc) {
    t_builtin_src_loc = intern_builtin_src_loc(file, line);
}

QoreBuiltinSrcLocHelper::~QoreBuiltinSrcLocHelper() {
    t_builtin_src_loc = static_cast<const QoreProgramLocation*>(saved);
}

uint64_t UserVariantBase::getNextSerial() {
    // a 64-bit counter is never exhausted, so a serial is never reused; nothing is ordered by it, so relaxed order
    static std::atomic<uint64_t> next_serial{1};
    return next_serial.fetch_add(1, std::memory_order_relaxed);
}

UserVariantBase::UserVariantBase(StatementBlock *b, int n_sig_first_line, int n_sig_last_line, QoreValue params,
        RetTypeInfo* rv, bool synced)
        : signature(n_sig_first_line, n_sig_last_line, params, rv,
            b ? b->pwo.parse_options : parse_get_parse_options()), statements(b),
        gate(synced ? new VRMutex : nullptr), pgm(getProgram()), pgm_id(pgm ? pgm->getProgramId() : 0),
        serial(getNextSerial()),
        fast_call_blocks(synced ? FAST_CALL_BLOCK_SYNCHRONIZED : 0),
        recheck(false), init(false) {
    //printd(5, "UserVariantBase::UserVariantBase() this: %p params: %p rv: %p b: %p synced: %d\n", params, rv, b,
    //    synced);
    // the variant is in its Program's list of variants and keeps the Program allocated while it lives (see
    // setProgram())
    if (pgm) {
        qore_program_private::get(*pgm)->registerUserVariant(this);
        pgm->depRef();
    }
}

void UserVariantBase::setProgram(QoreProgram* p) {
    // the AOT runtime sets the Program that the variant was created in again
    if (p == pgm) {
        return;
    }
    // the variant leaves the old Program's registry first, so that it is never in two at once, where the deletion of
    // the old Program could mark it; neither step can fail (the registry is an intrusive list)
    if (pgm) {
        qore_program_private::get(*pgm)->unregisterUserVariant(this);
    }
    if (p) {
        // sets FAST_CALL_BLOCK_PGM_DELETED if the deletion of the Program has started
        qore_program_private::get(*p)->registerUserVariant(this);
        p->depRef();
    } else {
        fast_call_blocks.fetch_and(static_cast<uint8_t>(~FAST_CALL_BLOCK_PGM_DELETED), std::memory_order_relaxed);
    }
    if (pgm) {
        // can delete the Program, whose memory the variant kept: no lock is held here
        pgm->depDeref();
    }
    pgm = p;
    pgm_id = p ? p->getProgramId() : 0;
    pgm_module_lifetime.store(false, std::memory_order_relaxed);
}

void qore_program_private::registerUserVariant(const UserVariantBase* v) {
    std::lock_guard<std::mutex> lock(user_variant_lock);
    // the list is changed at run time as well (AOT closures deserialized lazily): fork() waits for the change (see
    // recordLock())
    std::lock_guard<std::mutex> rl(threadContainerLock());
    assert(!v->uv_prev && !v->uv_next && user_variants != v);
    v->uv_next = user_variants;
    if (user_variants) {
        user_variants->uv_prev = v;
    }
    user_variants = v;
    // a variant registered while the Program is being deleted (an AOT closure deserialized lazily, for example) is
    // marked as those that existed when the deletion started
    if (user_variants_deleted) {
        v->fast_call_blocks.fetch_or(UserVariantBase::FAST_CALL_BLOCK_PGM_DELETED, std::memory_order_release);
    } else {
        v->fast_call_blocks.fetch_and(static_cast<uint8_t>(~UserVariantBase::FAST_CALL_BLOCK_PGM_DELETED),
            std::memory_order_release);
    }
}

void qore_program_private::unregisterUserVariant(const UserVariantBase* v) {
    std::lock_guard<std::mutex> lock(user_variant_lock);
    std::lock_guard<std::mutex> rl(threadContainerLock());
    // a variant that is not in the list leaves it unchanged
    if (!v->uv_prev && user_variants != v) {
        assert(false);
        return;
    }
    if (v->uv_prev) {
        v->uv_prev->uv_next = v->uv_next;
    } else {
        user_variants = v->uv_next;
    }
    if (v->uv_next) {
        v->uv_next->uv_prev = v->uv_prev;
    }
    v->uv_prev = v->uv_next = nullptr;
}

void qore_program_private::markUserVariantsDeleted() {
    std::lock_guard<std::mutex> lock(user_variant_lock);
    user_variants_deleted = true;
    for (const UserVariantBase* v = user_variants; v; v = v->uv_next) {
        v->fast_call_blocks.fetch_or(UserVariantBase::FAST_CALL_BLOCK_PGM_DELETED, std::memory_order_release);
    }
}

//! Calls \a mark for the helpers of the background expressions in \a func, and in its helpers and handlers
/** @param visited_handlers the handler functions already walked (they can be shared, #6087)
*/
template <typename F>
static void qore_mark_background_helpers(const QoreIRFunction& func, const F& mark,
        std::unordered_set<const QoreIRFunction*>& visited_handlers) {
    for (const auto& block : func.blocks) {
        for (const auto& inst : block->instructions) {
            if (inst->opcode == QoreIROpcode::BackgroundInt) {
                // a background call of a function, of a closure or of a resolved self or static method is an
                // expression instruction with the same opcode (see QoreIRLowering::lowerExprOpOrInvoke())
                const auto* bi = qore_ir_inst_cast<const QoreIRBackgroundInstruction*>(inst.get());
                if (bi && bi->helper_ir) {
                    mark(*bi->helper_ir);
                    qore_mark_background_helpers(*bi->helper_ir, mark, visited_handlers);
                }
            } else if (inst->opcode == QoreIROpcode::OnBlockExit) {
                const auto* obei = static_cast<const QoreIROnBlockExitInstruction*>(inst.get());
                if (obei->handler_ir && visited_handlers.insert(obei->handler_ir.get()).second) {
                    qore_mark_background_helpers(*obei->handler_ir, mark, visited_handlers);
                }
            }
        }
    }
}

void qore_ir_set_helper_variant(const QoreIRFunction& func, const AbstractQoreFunctionVariant* variant) {
    std::unordered_set<const QoreIRFunction*> visited_handlers;
    qore_mark_background_helpers(func, [variant](QoreIRFunction& helper) {
        helper.helper_variant = variant;
        helper.helper_variant_set = true;
    }, visited_handlers);
    // the separate body for native code, which an image can have
    if (func.native_throw_body) {
        qore_ir_set_helper_variant(*func.native_throw_body, variant);
    }
}

QoreBackgroundCodeRef::QoreBackgroundCodeRef(const QoreBackgroundHelperCode& code)
        : specialization(qore_ref_helper_specialization(code.ir)) {
    // a helper compiled ahead of time has no IR; its context has the variant
    assert(code.ir ? code.ir->helper_variant_set : (!code.aot_ctx || code.aot_ctx->owner_set));
    const AbstractQoreFunctionVariant* v = code.ir ? code.ir->helper_variant
        : (code.aot_ctx ? code.aot_ctx->owner_variant : nullptr);
    if (v) {
        variant = const_cast<AbstractQoreFunctionVariant*>(v)->ref();
    }
    if (code.aot_ctx) {
        code.aot_ctx->ref();
        aot_ctx = code.aot_ctx;
    }
}

void QoreBackgroundCodeRef::reset() {
    // the IR of the specialization and the context refer to the nodes of the variant
    specialization.reset();
    if (QoreAOTContext* ctx = aot_ctx) {
        aot_ctx = nullptr;
        QoreAOTContext::release(ctx);
    }
    if (AbstractQoreFunctionVariant* v = variant) {
        variant = nullptr;
        v->deref();
    }
}

QoreSpecializedIRRef qore_ref_helper_specialization(const QoreIRFunction* helper_ir) {
    QoreSpecializedIR* s = helper_ir ? helper_ir->specialization_owner : nullptr;
    if (s) {
        s->refs.fetch_add(1, std::memory_order_relaxed);
    }
    return QoreSpecializedIRRef(s);
}

void qore_free_specialized_ir(QoreSpecializedIR* s) {
    qore_live_generic_specializations.fetch_sub(1, std::memory_order_relaxed);
    // no call runs the specialization any more: its native code is removed before the IR that the code refers to is
    // deleted (qore#5772)
    QoreJIT::instance().releaseCodeOwner(s);
    delete s->ir;
    delete s;
}

UserVariantBase::~UserVariantBase() {
    // issue #5765: no eviction may call the specialization cache once its destruction has started
    if (specialized_ir_registration) {
        qore_generic_cache_unregister(specialized_ir_registration.get());
    }
    QoreAOTContext::release(cached_aot_ctx.load(std::memory_order_relaxed));
    // the JIT call-reference entries published, the last first (qore#5725)
    for (const QoreJITCallRefEntry* e = jit_callref_entry.load(std::memory_order_relaxed); e;) {
        const QoreJITCallRefEntry* prev = e->prev;
        delete e;
        e = prev;
    }
    delete cached_ir.load(std::memory_order_relaxed);
    delete gate;
    delete aot_entry_statement;
    delete statements;
    if (pgm) {
        qore_program_private::get(*pgm)->unregisterUserVariant(this);
        // the last reference deletes the Program, whose memory the variant kept after its deletion: that happens in
        // the thread that releases the last variant of a deleted Program (its last call reference, closure or
        // imported function, or a background compile's reference), with no lock of the Program held
        pgm->depDeref();
    }
}

void UserVariantBase::publishJITCallRefEntry(std::unique_ptr<QoreJITCallRefEntry> entry) const {
    assert(entry && entry->fn && entry->cref_fn && entry->nparams <= QORE_JIT_CALLREF_MAX_PARAMS);
    // the entry replaced is kept (prev), as a thread may be reading it; the release publishes the entry's fields
    const QoreJITCallRefEntry* prev = jit_callref_entry.load(std::memory_order_acquire);
    do {
        if (prev && prev->fn == entry->fn) {
            return;
        }
        entry->prev = prev;
    } while (!jit_callref_entry.compare_exchange_weak(prev, entry.get(), std::memory_order_acq_rel,
        std::memory_order_acquire));
    entry.release();
}

void UserVariantBase::setAOTEntryStatementBlock(StatementBlock* b) {
    assert(!statements);
    delete aot_entry_statement;
    aot_entry_statement = b;
}

StatementBlock* UserVariantBase::getAOTClosureDebugBlock() const {
    if (!pgm || !qore_program_private::get(*pgm)->hasDebuggerAttached()) {
        return nullptr;
    }
    // the location of the closure's block, which the AOT image records apart from the location of its signature
    // (qore#7787)
    const QoreProgramLocation* loc = is_closure
        ? static_cast<const UserClosureVariant*>(this)->getAOTBlockLocation() : nullptr;
    return qore_program_private::get(*pgm)->getAOTClosureDebugBlock(loc ? loc : signature.getParseLocation());
}

QORE_INTERN_ALWAYS_INLINE QoreParseOptions UserVariantBase::inlineParseOptions(const QoreParseOptions& po) const {
    if (statements) {
        return statements->pwo.parse_options;
    }
    if (aot_entry_statement) {
        return aot_entry_statement->pwo.parse_options;
    }
    return is_closure ? getAOTClosureParseOptions(po) : po;
}

QoreParseOptions UserVariantBase::getParseOptions(const QoreParseOptions& po) const {
    return inlineParseOptions(po);
}

const QoreParseOptions& UserVariantBase::getAOTClosureParseOptions(const QoreParseOptions& po) const {
    assert(is_closure);
    const QoreParseOptions* closure_po = static_cast<const UserClosureVariant*>(this)->getAOTParseOptions();
    return closure_po ? *closure_po : po;
}

const QoreParseOptions* UserVariantBase::getUniformParseOptions() const {
    const StatementBlock* block = statements ? statements : aot_entry_statement;
    if (!block && is_closure) {
        const auto* closure = static_cast<const UserClosureVariant*>(this);
        return closure->aotParseOptionsVary() ? nullptr : closure->getAOTParseOptions();
    }
    return block && !block->parse_options_vary ? &block->pwo.parse_options : nullptr;
}

void UserClosureVariant::setAOTParseOptions(const QoreParseOptions& po, bool vary) {
    assert(!statements && !aot_entry_statement && pgm);
    aot_parse_options = po | qore_program_private::getAOTInheritedParseOptions(*pgm);
    aot_parse_options_set = true;
    aot_parse_options_vary = vary;
}

void UserVariantBase::registerPrecompiledAOTFunction(
        AotFunctionPtr fn, QoreAOTContext* ctx, const QoreProgramLocation* body_loc) {
    aot_body_entry = qore_aot_bind_body(fn, ctx);
    if (ctx) {
        ctx->setOwner(getAbstractFunctionVariant());
    }
    QoreAOTContext* old_ctx = cached_aot_ctx.exchange(ctx, std::memory_order_acq_rel);
    if (old_ctx != ctx) {
        QoreAOTContext::release(old_ctx);
    }
    cached_aot_fn = fn;
    aot_body_loc = body_loc;
    {
        std::lock_guard<QoreForkSafeMutex> lock(aot_lazy_function_ir_mutex);
        aot_lazy_function_ir.reset();
        aot_lazy_function_ir_index = 0;
        has_aot_lazy_function_ir.store(false, std::memory_order_release);
    }
    if (ctx) {
        if (QORE_ENV_IS_SET("QORE_DISABLE_IR_CONTEXT_ELISION")) {
            uses_argv.store(signature.argvid != nullptr, std::memory_order_release);
            uses_self.store(signature.selfid != nullptr, std::memory_order_release);
        } else {
            uses_argv.store(ctx->uses_argv, std::memory_order_release);
            uses_self.store(ctx->uses_self, std::memory_order_release);
        }
    }
    jit_compile_state.store(2, std::memory_order_relaxed);
    current_tier.store(TIER_JIT, std::memory_order_release);
}

void UserVariantBase::registerLazyPrecompiledAOTFunction(AotFunctionPtr fn, const QoreProgramLocation* body_loc,
        std::shared_ptr<const QoreAOTLazyFunctionIR> lazy_ir,
        uint32_t entry_index, bool context_uses_argv, bool context_uses_self) {
    QoreAOTContext* old_ctx = cached_aot_ctx.exchange(nullptr, std::memory_order_acq_rel);
    QoreAOTContext::release(old_ctx);
    cached_aot_fn = fn;
    aot_body_loc = body_loc;
    {
        std::lock_guard<QoreForkSafeMutex> lock(aot_lazy_function_ir_mutex);
        aot_lazy_function_ir = std::move(lazy_ir);
        aot_lazy_function_ir_index = entry_index;
        has_aot_lazy_function_ir.store(true, std::memory_order_release);
    }
    if (QORE_ENV_IS_SET("QORE_DISABLE_IR_CONTEXT_ELISION")) {
        uses_argv.store(signature.argvid != nullptr, std::memory_order_release);
        uses_self.store(signature.selfid != nullptr, std::memory_order_release);
    } else {
        uses_argv.store(context_uses_argv, std::memory_order_release);
        uses_self.store(context_uses_self, std::memory_order_release);
    }
    jit_compile_state.store(2, std::memory_order_relaxed);
    current_tier.store(TIER_JIT, std::memory_order_release);
}

const QoreAOTCallRefEntry* UserVariantBase::lookupAOTCallRefEntry() const {
    // read only after hasCachedFunction() (the acquire load of the tier, which the registration of the function
    // published it with)
    AotFunctionPtr fn = cached_aot_fn;
    if (!fn) {
        return nullptr;
    }
    // a lookup that found nothing is made again only once more entries have been registered
    if (aot_callref_miss_generation.load(std::memory_order_acquire) == qore_aot_callref_registration_generation()) {
        return nullptr;
    }
    uint32_t generation = 0;
    const QoreAOTCallRefEntry* entry = qore_aot_find_callref_entry(fn, generation);
    // an entry whose number of parameters is not the variant's is not taken (it cannot be the function's)
    if (entry && entry->nparams != signature.numParams()) {
        entry = nullptr;
    }
    if (!entry) {
        aot_callref_miss_generation.store(generation, std::memory_order_release);
        return nullptr;
    }
    // published once: a thread that lost the race returns the entry that the winner published, which is the same
    const QoreAOTCallRefEntry* published = nullptr;
    if (!aot_callref_entry.compare_exchange_strong(published, entry, std::memory_order_acq_rel,
            std::memory_order_acquire)) {
        return published;
    }
    return entry;
}

QoreAOTContext* UserVariantBase::materializeAOTContextForCall(ExceptionSink* xsink) const {
    return materializeAOTContext(nullptr, xsink) ? cached_aot_ctx.load(std::memory_order_acquire) : nullptr;
}

bool UserVariantBase::materializeAOTContext(const char* name, ExceptionSink* xsink) const {
    std::lock_guard<QoreForkSafeMutex> lock(aot_lazy_function_ir_mutex);
    if (cached_aot_ctx.load(std::memory_order_relaxed)) {
        return true;
    }
    if (!cached_aot_fn || !aot_lazy_function_ir) {
        if (xsink) {
            xsink->raiseException("AOT-CONTEXT-ERROR",
                "native AOT function '%s' has no context metadata",
                name ? name : "<function>");
        }
        return false;
    }

    ExceptionSink local_xsink;
    ExceptionSink* build_xsink = xsink ? xsink : &local_xsink;
    std::string error;
    QoreAOTContext* ctx = qore_aot_materialize_lazy_function_context(
        *aot_lazy_function_ir, aot_lazy_function_ir_index,
        const_cast<UserVariantBase*>(this), build_xsink, error);
    if (!ctx) {
        if (!*build_xsink) {
            build_xsink->raiseException("AOT-CONTEXT-ERROR",
                "could not materialize native AOT context for '%s': %s",
                name ? name : "<function>", error.empty() ? "unknown error" : error.c_str());
        }
        if (!xsink) {
            local_xsink.clear();
        }
        return false;
    }

    aot_body_entry = qore_aot_bind_body(cached_aot_fn, ctx);
    ctx->setOwner(getAbstractFunctionVariant());
    cached_aot_ctx.store(ctx, std::memory_order_release);
    aot_lazy_function_ir.reset();
    aot_lazy_function_ir_index = 0;
    has_aot_lazy_function_ir.store(false, std::memory_order_release);
    return true;
}

const std::vector<LocalVar*>& UserVariantBase::getBodyLocals() const {
    if (QoreAOTContext* ctx = cached_aot_ctx.load(std::memory_order_acquire)) {
        return ctx->runtime_body_locals;
    }
    const QoreIRFunction* ir = getCachedIR();
    assert(ir);
    return ir->all_body_locals;
}

bool UserVariantBase::areAllBodyLocalsIROnly() const {
    if (QoreAOTContext* ctx = cached_aot_ctx.load(std::memory_order_acquire)) {
        return ctx->all_body_locals_ir_only;
    }
    return all_body_locals_ir_only.load(std::memory_order_acquire);
}

UserVariantBase::IRContextFlags UserVariantBase::getIRContextFlags(const QoreIRFunction* ir) const {
    assert(ir);
    IRContextFlags flags;
    flags.all_body_locals_ir_only = ir->areAllBodyLocalsIROnly();
    // the frame of a call that needs one has argv and self, as in the AST interpreter, also when the code does not
    // use them
    if (ir->needs_call_frame || QORE_ENV_IS_SET("QORE_DISABLE_IR_CONTEXT_ELISION")) {
        flags.uses_argv = signature.argvid != nullptr;
        flags.uses_self = signature.selfid != nullptr;
    } else {
        QoreIRFunction::ContextUsage usage = ir->getContextUsage(signature.argvid, signature.selfid);
        flags.uses_argv = usage.argv;
        flags.uses_self = usage.self;
    }
    return flags;
}

void UserVariantBase::publishIRContextFlags(const IRContextFlags& flags) const {
    all_body_locals_ir_only.store(flags.all_body_locals_ir_only, std::memory_order_release);
    uses_argv.store(flags.uses_argv, std::memory_order_release);
    uses_self.store(flags.uses_self, std::memory_order_release);
}

void UserVariantBase::completeIRPublication(const QoreIRFunction* ir, bool promote_to_ir) const {
    if (!qore_fork_get_generation()) {
        return;
    }
    publishIRContextFlags(getIRContextFlags(ir));
    if (promote_to_ir) {
        // a variant that is on the JIT tier already stays there
        ExecutionTier expected = TIER_AST;
        current_tier.compare_exchange_strong(expected, TIER_IR, std::memory_order_release, std::memory_order_relaxed);
    }
}

void UserVariantBase::setCachedIR(QoreIRFunction* ir, bool promote_to_ir) const {
    // Own the body for the whole preparation phase: nothing below may leak it if an
    // allocation throws, and the claim-then-publish CAS at the end may reject it.
    std::unique_ptr<QoreIRFunction> ir_holder(ir);
    // Derived variant metadata is applied only after this body wins publication, so a
    // losing writer cannot clobber the fields describing the generation that did win.
    IRContextFlags derived_flags;
    if (ir) {
        // Deserialized debug IR has no source-variant pointer. Restore its owner before classifying constructor
        // argument locals, just as source lowering does (#6086).
        ir->source_variant = getAbstractFunctionVariant();
        // as source lowering does (lowerIRFunction())
        qore_ir_set_helper_variant(*ir, ir->source_variant);
        ir->computeIROnlyLocals();

        if (pgm && (pgm->getParseOptions() & PO_ALLOW_DEBUGGER)) {
            ir->needs_call_frame = true;
            ir->reflective_frame = true;
            if (!ir->ir_only_locals.empty() || !ir->reference_slot_locals.empty()
                    || !ir->real_reference_locals.empty() || !ir->remove_slot_locals.empty()) {
                ir->ir_only_locals.clear();
                ir->reference_slot_locals.clear();
                ir->real_reference_locals.clear();
                ir->real_reference_ir_only_locals.clear();
                ir->remove_slot_locals.clear();
                ir->ast_visible_body_locals = ir->all_body_locals;
            }
        }
        derived_flags = getIRContextFlags(ir);

        // Keep deserialized cached IR aligned with source-lowered IR metadata:
        // IR-only and closure-use body locals are owned by the LLVM/IR frame,
        // not pre-instantiated by evalTiered() or execJITWithDeopt(). In particular,
        // an entry load of a captured local can lazily push it before its lexical
        // scope and break the cvstack's declaration/pop order during recursion.
        for (LocalVar* lv : ir->all_body_locals) {
            const void* key = reinterpret_cast<const void*>(lv);
            if (lv->closureUse() || ir->ir_only_locals.count(key)) {
                ir->pre_instantiated_locals.erase(key);
                ir->pre_instantiated_cache.erase(lv);
            } else {
                ir->pre_instantiated_locals.insert(key);
                ir->pre_instantiated_cache.insert(lv);
            }
        }

        // the set replaces the previous one (setCachedPreInstantiated())
        auto* cached_pre_inst = new std::unordered_set<const LocalVar*>();
        for (unsigned i = 0; i < signature.numParams(); ++i) {
            if (signature.lv[i]) {
                cached_pre_inst->insert(signature.lv[i]);
                ir->pre_instantiated_locals.insert(reinterpret_cast<const void*>(signature.lv[i]));
                ir->pre_instantiated_cache.insert(signature.lv[i]);
            }
        }
        if (signature.argvid) {
            cached_pre_inst->insert(signature.argvid);
            ir->pre_instantiated_locals.insert(reinterpret_cast<const void*>(signature.argvid));
            ir->pre_instantiated_cache.insert(signature.argvid);
        }
        if (signature.selfid) {
            cached_pre_inst->insert(signature.selfid);
            ir->pre_instantiated_locals.insert(reinterpret_cast<const void*>(signature.selfid));
            ir->pre_instantiated_cache.insert(signature.selfid);
        }
        for (LocalVar* lv : ir->ast_visible_body_locals) {
            if (!lv->closureUse()) {
                cached_pre_inst->insert(lv);
            }
        }
        ir->setCachedPreInstantiated(cached_pre_inst);

        // the calls of the variant read the answer, not the body (see qore_ir_fast_entry_refuses_given_args())
        ir->take_over_params_state.store(qore_ir_collect_take_over_params(*ir, nullptr) ? 2 : 1,
            std::memory_order_release);
    }
    // Publish only fully initialized IR, and publish it exactly once.  The release
    // store in the CAS is what orders every mutation above against the acquire load in
    // getCachedIR().  Claim-then-publish rather than overwrite: a published generation
    // is kept alive by jit_owned_ir because JIT code embeds raw pointers into it, so
    // replacing the pointer would strand readers on a body nothing owns.  A racing
    // attemptIRLowering() or AOT materialization therefore keeps the winner's body and
    // discards its own, which is safe precisely because the loser's body was never
    // published and so has no other reference.
    if (ir_holder) {
        QoreIRFunction* expected = nullptr;
        if (cached_ir.compare_exchange_strong(expected, ir_holder.get(),
                std::memory_order_release, std::memory_order_acquire)) {
            ir_holder.release();
#ifdef DEBUG
            qore_dbg_prepare_point("ir_published");
#endif
            publishIRContextFlags(derived_flags);
        } else {
            // another thread published first; ir_holder deletes our unpublished body
            completeIRPublication(expected, promote_to_ir);
        }
    }
    // the lowering is final: the variant has its IR
    ir_lower_once.call([]() { return true; });
    if (promote_to_ir) {
        current_tier.store(TIER_IR, std::memory_order_release);
    }
}

bool UserVariantBase::materializeAOTDebugIR(const char* name, ExceptionSink* xsink) const {
    if (cached_aot_fn && !ensureAOTContext(name, xsink)) {
        return false;
    }
    std::lock_guard<QoreForkSafeMutex> lock(aot_debug_ir_mutex);
    if (const QoreIRFunction* published = getCachedIR()) {
        completeIRPublication(published, false);
        return true;
    }
    QoreAOTContext* ctx = cached_aot_ctx.load(std::memory_order_acquire);
    if (!ctx || !ctx->hasLazyDebugIR()) {
        return false;
    }

    std::string error;
    // the types of the IR can name the type parameters of the function (qore#5885)
    QoreAOTTypeParamOwnerHelper type_param_owner_helper(getUserSignature()
        ? getUserSignature()->getTypeParamOwner() : nullptr);
    std::unique_ptr<QoreIRFunction> ir = ctx->materializeDebugIR(name, error);
    if (!ir) {
        xsink->raiseException("AOT-DEBUG-IR-ERROR",
            "could not materialize source-stripped AOT debug IR for '%s': %s",
            name ? name : "<fn>", error.empty() ? "unknown error" : error.c_str());
        return false;
    }

    setCachedIR(ir.release(), false);
    return true;
}

bool UserVariantBase::materializeLazyAOTClosureIR(const char* name, ExceptionSink* xsink) const {
    std::lock_guard<QoreForkSafeMutex> lock(aot_lazy_closure_ir_mutex);
    const QoreIRFunction* published = getCachedIR();
    if (published || hasCachedAOT()) {
        if (published) {
            completeIRPublication(published, true);
        }
        aot_lazy_closure_ir.reset();
        has_aot_lazy_closure_ir.store(false, std::memory_order_release);
        return true;
    }
    if (!aot_lazy_closure_ir) {
        return statements != nullptr;
    }

    std::string error;
    std::unique_ptr<QoreIRFunction> ir = qore_aot_materialize_lazy_closure_ir(
        *aot_lazy_closure_ir, const_cast<UserVariantBase*>(this), xsink, error);
    if (!ir) {
        if (!*xsink) {
            xsink->raiseException("AOT-CLOSURE-IR-ERROR",
                "could not materialize source-stripped closure IR for '%s': %s",
                name ? name : "<closure>", error.empty() ? "unknown error" : error.c_str());
        }
        return false;
    }

    setCachedIR(ir.release());
    aot_lazy_closure_ir.reset();
    has_aot_lazy_closure_ir.store(false, std::memory_order_release);
    return true;
}

bool UserVariantBase::materializeAOTClosureDebugIR(const char* name, ExceptionSink* xsink) const {
    std::lock_guard<QoreForkSafeMutex> lock(aot_lazy_closure_ir_mutex);
    if (const QoreIRFunction* published = getCachedIR()) {
        completeIRPublication(published, false);
        return true;
    }
    if (!aot_closure_debug_ir) {
        return false;
    }
    std::string error;
    std::unique_ptr<QoreIRFunction> ir = qore_aot_materialize_lazy_closure_ir(
        *aot_closure_debug_ir, const_cast<UserVariantBase*>(this), xsink, error);
    if (!ir) {
        if (!*xsink) {
            xsink->raiseException("AOT-CLOSURE-IR-ERROR",
                "could not materialize the debug IR of closure '%s': %s",
                name ? name : "<closure>", error.empty() ? "unknown error" : error.c_str());
        }
        return false;
    }
    // the native body keeps running without a debugger: the IR is not promoted to the IR tier
    setCachedIR(ir.release(), false);
    aot_closure_debug_ir.reset();
    return true;
}

bool UserVariantBase::materializeLazyAOTFunctionIR(const char* name, ExceptionSink* xsink) const {
    if (cached_aot_fn) {
        return ensureAOTContext(name, xsink);
    }
    std::lock_guard<QoreForkSafeMutex> lock(aot_lazy_function_ir_mutex);
    const QoreIRFunction* published = getCachedIR();
    if (published || hasCachedAOT()) {
        if (published) {
            completeIRPublication(published, true);
        }
        aot_lazy_function_ir.reset();
        aot_lazy_function_ir_index = 0;
        has_aot_lazy_function_ir.store(false, std::memory_order_release);
        return true;
    }
    if (!aot_lazy_function_ir) {
        return statements != nullptr;
    }

    std::string error;
    QoreAOTContext* context = nullptr;
    std::unique_ptr<QoreIRFunction> ir = qore_aot_materialize_lazy_function_ir(
        *aot_lazy_function_ir, aot_lazy_function_ir_index,
        const_cast<UserVariantBase*>(this), xsink, context, error);
    if (!ir) {
        if (!*xsink) {
            xsink->raiseException("AOT-SOURCE-IR-ERROR",
                "could not materialize source-stripped function IR for '%s': %s",
                name ? name : "<function>", error.empty() ? "unknown error" : error.c_str());
        }
        return false;
    }

    context->setOwner(getAbstractFunctionVariant());
    cached_aot_ctx.store(context, std::memory_order_release);
    setCachedIR(ir.release());
    aot_lazy_function_ir.reset();
    aot_lazy_function_ir_index = 0;
    has_aot_lazy_function_ir.store(false, std::memory_order_release);
    return true;
}

void UserVariantBase::parseInitPushLocalVars(const QoreTypeInfo* classTypeInfo) {
    signature.parseInitPushLocalVars(classTypeInfo);
}

void UserVariantBase::parseInitPopLocalVars() {
    signature.parseInitPopLocalVars();
}

void qore_fast_call_param_mismatch(const QoreFunction* func, const QoreTypeInfo* receiver_type_info,
        const QoreListNode* args, ExceptionSink* xsink) {
    assert(*xsink);
    if (!func) {
        return;
    }
    // the class context of a method call, as CodeEvaluationHelper::findVariant() takes it
    const qore_class_private* class_ctx = nullptr;
    // the object of a call of a normal method, which a variant callable check that takes the object of the call gets,
    // so that the variant found is the one that the call selected (qore#8566)
    const QoreObject* call_self = nullptr;
    if (const auto* mfb = dynamic_cast<const MethodFunctionBase*>(func)) {
        const QoreClass* qc = mfb->getClass();
        class_ctx = qc ? runtime_get_class() : nullptr;
        if (class_ctx && !qore_class_private::runtimeCheckPrivateClassAccess(*qc, class_ctx)) {
            class_ctx = nullptr;
        }
        // the receiver of a call of a normal method, as CodeEvaluationHelper::init() takes it: the object whose method
        // runs, which is the object of the thread here (a fast path that has it gives the receiver type)
        if (qc && !mfb->isStatic()) {
            QoreObject* self = runtime_get_stack_object();
            if (self && self->getClass()->getClass(qc->getID())) {
                call_self = self;
                if (!receiver_type_info) {
                    receiver_type_info = qore_get_object_receiver_type_info(self);
                }
            }
        }
    }
    ExceptionSink match_xsink;
    const AbstractQoreFunctionVariant* variant = func->runtimeFindVariant(&match_xsink, args, false, class_ctx,
        receiver_type_info, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
        call_self);
    if (!variant && match_xsink) {
        // no variant matches the arguments: the error of the AST interpreter
        xsink->clear();
        xsink->assimilate(match_xsink);
    }
    // otherwise the variant matches the arguments, and their conversion failed: the parameter type error stands
}

//! Uninstantiates the first \a count parameters of a call, last first, after an error of the binding
/** @return -1
*/
static QORE_INTERN_NOINLINE QORE_INTERN_COLD int qore_release_call_params(const UserSignature& signature,
        unsigned count, ExceptionSink* xsink) {
    assert(*xsink);
    for (unsigned i = count; i; --i) {
        signature.lv[i - 1]->uninstantiate(xsink);
    }
    return -1;
}

//! Uninstantiates the first \a count parameters of a call, last first, after MEMORY-ALLOCATION-ERROR for the parameter
//! that could not be instantiated (qore#8470)
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void qore_unwind_call_params(const UserSignature& signature,
        unsigned count, ExceptionSink* xsink) {
    qore_raise_allocation_failure(xsink, "the binding of a parameter");
    qore_release_call_params(signature, count, xsink);
}

//! Instantiates parameter \a i of a call with \a val, which it takes, all or none with the parameters before it
/** If the parameter cannot be instantiated (std::bad_alloc), it has released the value and is not on the stack
    (LocalVar::instantiate()): the parameters before it are uninstantiated, last first, and MEMORY-ALLOCATION-ERROR is
    raised, as for another error of the binding (qore#8470)

    @return 0 if the parameter was instantiated, -1 if not
*/
static QORE_INTERN_ALWAYS_INLINE int qore_instantiate_call_param(const UserSignature& signature, unsigned i,
        QoreValue val, const QoreTypeInfo* type_info, ExceptionSink* xsink) {
    try {
        signature.lv[i]->instantiate(val, type_info);
    } catch (const std::bad_alloc&) {
        qore_unwind_call_params(signature, i, xsink);
        return -1;
    }
    return 0;
}

// instantiates arguments and sets up the argv variable; all or none: after an error, no parameter is on the stack
int UserVariantBase::setupCall(CodeEvaluationHelper *ceh, ReferenceHolder<QoreListNode>& argv, ExceptionSink* xsink)
        const {
    QoreListNodeEvalOptionalRefHolder* args = ceh ? &ceh->getArgHolder() : nullptr;

    unsigned num_args = args ? args->size() : 0;
    // instantiate local vars from param list
    unsigned num_params = signature.numParams();
    bool needs_type_param_substitution = signature.needsTypeParameterSubstitution();
    // asked once: the values are taken from a list that only this call holds, and referenced otherwise
    const bool take_args = args && args->canEdit();

    for (unsigned i = 0; i < num_params; ++i) {
        QoreValue val;
        if (args && *args) {
            if (take_args) {
                assert(**args);
                val = qore_list_private::get(***args)->takeExists(i);
            } else {
                val = (*args)->retrieveEntry(i).refSelf();
            }

            const QoreTypeInfo* paramTypeInfo
                = needs_type_param_substitution
                    ? qore_substitute_type_params_if_needed_inline(signature.getParamTypeInfo(i))
                    : signature.getParamTypeInfo(i);
            // the value's type is read once for the checks below (QoreValue::getType() is not inlined)
            qore_type_t val_type = val.getType();
            // strip the complex type of a list or hash passed to an untyped parameter (`any`), as the IR engines do
            // (instantiateFastCallParams()); a typed parameter was filtered with the arguments
            // (CodeEvaluationHelper::prepareDefaultArgsImpl(), qore#6032), and is accepted once per call (qore#7850)
            if (paramTypeInfo && (val_type == NT_HASH || val_type == NT_LIST) && !QoreTypeInfo::hasType(paramTypeInfo)
                    && QoreTypeInfo::mayRequireFilter(paramTypeInfo, val)) {
                // memory that the copy of a container without its complex types cannot allocate raises
                // MEMORY-ALLOCATION-ERROR as any other error of the binding: the conversion leaves the value with its
                // reference, which is released here (qore#8015)
                try {
                    QoreTypeInfo::acceptInputParam(paramTypeInfo, i, signature.getName(i), val, xsink);
                } catch (const std::bad_alloc&) {
                    qore_raise_allocation_failure(xsink, "the binding of a parameter");
                }
                if (*xsink) {
                    val.discard(xsink);
                    return qore_release_call_params(signature, i, xsink);
                }
                // the filter can convert the value (ex: a hash for a softlist parameter)
                val_type = val.getType();
            }
            // hash<auto!>/list<auto!> (no-narrow) parameters: strip a narrowed
            // complex type or top-level hashdecl from the incoming container
            // (copy-if-shared) so heterogeneous key/element stores inside the
            // function work as the declared type promises.  This matches
            // LValueHelper::assign()'s coercion for direct assignments; every
            // engine (AST/IR/JIT/AOT) binds parameters here, so the value a
            // function observes in an auto! parameter is engine-independent
            // (previously the AST engine raised RUNTIME-TYPE-ERROR on stores
            // into narrowed containers that the IR pipeline accepted).
            if (val_type == NT_HASH || val_type == NT_LIST) {
                // memory that the copy cannot allocate: as above, the value is left with its reference
                try {
                    QoreTypeInfo::applyNoNarrowCoercion(paramTypeInfo, val, xsink);
                } catch (const std::bad_alloc&) {
                    qore_raise_allocation_failure(xsink, "the binding of a parameter");
                }
                if (*xsink) {
                    val.discard(xsink);
                    return qore_release_call_params(signature, i, xsink);
                }
            }

            if (qore_instantiate_call_param(signature, i, val, paramTypeInfo, xsink)) {
                return -1;
            }
            continue;
        }

        //printd(5, "UserVariantBase::setupCall() eval %d: instantiating param lvar %p ('%s') (exp nt: %d '%s')\n",
        //    i, signature.lv[i], signature.lv[i]->getName(), np.getType(), np.getTypeName());

        const QoreTypeInfo* paramTypeInfo = needs_type_param_substitution
            ? qore_substitute_type_params_if_needed_inline(signature.getParamTypeInfo(i))
            : signature.getParamTypeInfo(i);
        if (qore_instantiate_call_param(signature, i, QoreValue(), paramTypeInfo, xsink)) {
            return -1;
        }
    }

    // if there are more arguments than parameters
    printd(5, "UserVariantBase::setupCall() params: %d args: %d\n", num_params, num_args);

    if (num_params < num_args) {
        // the storage is allocated first, and the parameters are released if it, or the copy of a container for the
        // list, cannot be allocated
        try {
            argv = new QoreListNode(autoTypeInfo);
            qore_list_private::get(**argv)->reserve(num_args - num_params);

            for (unsigned i = 0; i < (num_args - num_params); i++) {
                // here we try to take the reference from args if possible
                if (take_args) {
                    argv->push(qore_list_private::get(***args)->takeExists(i + num_params), nullptr);
                } else {
                    argv->push((*args)->retrieveEntry(i + num_params).refSelf(), nullptr);
                }
            }
        } catch (const std::bad_alloc&) {
            qore_unwind_call_params(signature, num_params, xsink);
            return -1;
        }
    }

    return 0;
}

// helper: collect LVList locals into a vector
static void collectBlockLocals(const LVList* lvars, std::vector<LocalVar*>& locals) {
    if (lvars) {
        for (unsigned i = 0; i < lvars->size(); ++i) {
            locals.push_back(lvars->lv[i]);
        }
    }
}

// forward declaration — non-static for non-SCU visibility
void collectAllStatementLocals(const StatementBlock* block, std::vector<LocalVar*>& locals);

void removeSignatureLocalsFromBodyLocals(std::vector<LocalVar*>& locals, const UserSignature* sig) {
    if (!sig || locals.empty()) {
        return;
    }

    std::unordered_set<LocalVar*> signature_locals;
    for (unsigned i = 0; i < sig->numParams(); ++i) {
        signature_locals.insert(sig->lv[i]);
    }
    if (sig->argvid) {
        signature_locals.insert(sig->argvid);
    }
    if (sig->selfid) {
        signature_locals.insert(sig->selfid);
    }

    locals.erase(std::remove_if(locals.begin(), locals.end(),
        [&signature_locals](LocalVar* lv) {
            return signature_locals.count(lv) > 0;
        }), locals.end());
}

namespace {
//! an item of the walk of collectAllStatementLocals(): a block, a statement, or a local variable to add
struct CollectLocalsItem {
    const StatementBlock* block = nullptr;
    const AbstractStatement* stmt = nullptr;
    LocalVar* local = nullptr;
};
}

// helper: collect the locals of a single statement, and add the blocks nested in it to the walk in their order.
// Walks into statement types that are fully lowered to IR (if/for/while/try/switch/block/on_block_exit).
// With Phase 1 inline handler lowering, on_block_exit handler code is lowered directly into the
// parent IR context, so handler-internal locals must be collected.
// Statements delegated to AST via special IR opcodes (context, summarize, assert)
// are skipped because the AST's LVListInstantiator handles their locals.
// The nested items are given in their order in \a nested; the caller walks them before the statement's next sibling
static void collectStatementLocals(const AbstractStatement* stmt, std::vector<LocalVar*>& locals,
        std::vector<CollectLocalsItem>& nested) {
    if (!stmt) {
        return;
    }
    if (auto* block = dynamic_cast<const StatementBlock*>(stmt)) {
        nested.push_back({block});
    } else if (auto* if_stmt = dynamic_cast<const IfStatement*>(stmt)) {
        // the branch that a boolean constant condition does not take is not lowered, and its locals are not the
        // function's (qore#8129)
        const StatementBlock* taken;
        if (if_stmt->getConstantBranch(taken)) {
            collectAllStatementLocals(taken, locals);
            return;
        }
        collectBlockLocals(if_stmt->getLVList(), locals);
        nested.push_back({if_stmt->getIfCode()});
        nested.push_back({if_stmt->getElseCode()});
    } else if (auto* for_stmt = dynamic_cast<const ForStatement*>(stmt)) {
        collectBlockLocals(for_stmt->getLVList(), locals);
        nested.push_back({for_stmt->getCode()});
    } else if (auto* while_stmt = dynamic_cast<const WhileStatement*>(stmt)) {
        // Also covers DoWhileStatement (inherits from WhileStatement)
        collectBlockLocals(while_stmt->getLVList(), locals);
        nested.push_back({while_stmt->getCode()});
    } else if (auto* try_stmt = dynamic_cast<const TryStatement*>(stmt)) {
        nested.push_back({try_stmt->getTryBlock()});
        // Collect the catch variable (it's a separate LocalVar, not part of catch_block's LVList), after the locals
        // of the try block
        if (LocalVar* catch_var = try_stmt->getCatchVar()) {
            nested.push_back({nullptr, nullptr, catch_var});
        }
        nested.push_back({try_stmt->getCatchBlock()});
    } else if (auto* sw_stmt = dynamic_cast<const SwitchStatement*>(stmt)) {
        collectBlockLocals(sw_stmt->lvars, locals);
        const CaseNode* cn = sw_stmt->getCases();
        while (cn) {
            nested.push_back({cn->code});
            cn = cn->next;
        }
    } else if (auto* foreach_stmt = dynamic_cast<const ForEachStatement*>(stmt)) {
        // Collect foreach locals for both reference and non-reference iteration.
        // Both are now fully lowered to IR.
        collectBlockLocals(foreach_stmt->getLVList(), locals);
        nested.push_back({foreach_stmt->getCode()});
    } else if (auto* debug_stmt = dynamic_cast<const DebugStatement*>(stmt)) {
        // Debug is now fully lowered to IR: expression form has no locals,
        // block form walks into the statement block.
        if (StatementBlock* block = debug_stmt->getBlock()) {
            nested.push_back({block});
        }
    } else if (auto* obe_stmt = dynamic_cast<const OnBlockExitStatement*>(stmt)) {
        // Phase 1 inline lowering: on_exit handler code is directly lowered into the
        // parent IR context at normal exit points (fall-through, break, continue, return).
        // Handler-internal locals must be collected into pre_instantiated_locals so that
        // evalTiered() pre-instantiates them on the TLS stack before IR execution.
        // Without this, the IR interpreter cannot find handler locals (ThreadLocalVariableData::find asserts).
        nested.push_back({obe_stmt->getCode()});
    } else if (auto* ctx_stmt = dynamic_cast<const ContextStatement*>(stmt)) {
        // Native IR lowering (D2): the body block is inlined into the parent
        // IR function, so its locals (and any lvars declared by the context's
        // own exp / where / sort expressions) must be pre-instantiated.
        // Without this, body-scope StoreLocal hits
        // ThreadLocalVariableData::find's assertion when writing a local.
        collectBlockLocals(ctx_stmt->lvars, locals);
        nested.push_back({ctx_stmt->code});
    }
    // SummarizeStatement, AssertStatement: these still generate special
    // IR opcodes that call into the AST, which handles their locals via
    // LVListInstantiator.  Skip them.
}

// Collect all local variables from a StatementBlock and all nested blocks
// that are fully lowered to IR.  This collects the block's own LVList plus all nested
// block locals from if/for/while/try/switch statements, in the order of a depth-first walk of the code.
// The walk is a loop with a stack of its own, not a recursion: code nested as deeply as the parser accepts would
// otherwise need more stack than a thread with a small stack has above its IR lowering stack reserve, which IR
// lowering checks only after this walk (qore#8033)
// Note: this function is non-static because it's also used by StatementBlock.cpp for
// top-level code IR lowering.
void collectAllStatementLocals(const StatementBlock* block, std::vector<LocalVar*>& locals) {
    if (!block) {
        return;
    }
    // the items still to walk, the next one last
    std::vector<CollectLocalsItem> pending;
    std::vector<CollectLocalsItem> nested;
    pending.push_back({block});
    while (!pending.empty()) {
        CollectLocalsItem item = pending.back();
        pending.pop_back();
        if (item.local) {
            locals.push_back(item.local);
            continue;
        }
        if (item.stmt) {
            nested.clear();
            collectStatementLocals(item.stmt, locals, nested);
            pending.insert(pending.end(), nested.rbegin(), nested.rend());
            continue;
        }
        if (!item.block) {
            continue;
        }
        // Collect this block's own locals
        collectBlockLocals(item.block->getLVList(), locals);
        // then those of its statements, in their order
        nested.clear();
        for (auto it = item.block->getStatements().begin(); it != item.block->getStatements().end(); ++it) {
            nested.push_back({nullptr, *it});
        }
        pending.insert(pending.end(), nested.rbegin(), nested.rend());
    }
}

void removeBlockLocalsFromBodyLocals(const StatementBlock* block, std::vector<LocalVar*>& locals) {
    if (!block || locals.empty()) {
        return;
    }
    const LVList* lvars = block->getLVList();
    if (!lvars || !lvars->size()) {
        return;
    }

    std::unordered_set<LocalVar*> block_locals;
    for (unsigned i = 0; i < lvars->size(); ++i) {
        block_locals.insert(lvars->lv[i]);
    }
    locals.erase(std::remove_if(locals.begin(), locals.end(),
        [&block_locals](LocalVar* lv) {
            return block_locals.count(lv) > 0;
        }), locals.end());
}

// helper: check if an IR basic block has a terminator instruction
static bool irBlockHasTerminatorFunc(const QoreIRBasicBlock* block) {
    if (!block || block->instructions.empty()) {
        return false;
    }
    return isTerminator(block->instructions.back()->opcode);
}

std::mutex& UserVariantBase::specializedIRMutex() const {
    return qore_cache_stripe_lock(this);
}

//! serializes the building of the call names of user variants; a leaf lock that a child of fork() gets free (qore#7554)
static QoreNeverDestroyed<std::mutex> user_variant_call_name_lock_storage;
static std::mutex& user_variant_call_name_lock = user_variant_call_name_lock_storage.value;
static QoreNeverDestroyed<QoreForkStdMutex> user_variant_call_name_fork_handler(user_variant_call_name_lock,
    QFLR_LEAF, "function_call_names");

void UserVariantBase::buildCallName() const {
    std::lock_guard<std::mutex> lock(user_variant_call_name_lock);
    if (call_name_ready.load(std::memory_order_relaxed)) {
        return;
    }
    const AbstractQoreFunctionVariant* variant = getAbstractFunctionVariant();
    if (const char* class_name = variant ? variant->className() : nullptr) {
        call_name = class_name;
        call_name += "::";
    }
    if (source_qf) {
        call_name += source_qf->getName();
    }
    call_name_ready.store(true, std::memory_order_release);
}

bool UserVariantBase::irLoweringStopped(unsigned found_count, bool raise_on_failure, bool* stopped) const {
    // a lowering that a request stopped is not a gap of the lowering: the request is raised as the parse's exception
    // (as by an interrupted constant initializer) if it is still pending, or by the next cancellation point of the
    // code that runs; the lowering is not deferred, so that a parse stays bounded by the limits of its sandbox
    ExceptionSink xsink;
    if (!qore_cancel_stopped(found_count, raise_on_failure ? &xsink : nullptr, "IR lowering")) {
        return false;
    }
    printd(2, "UserVariantBase::lowerIRFunction() lowering stopped by a request pending for the thread\n");
    if (xsink) {
        qore_program_private::addParseException(getProgram(), xsink, signature.getParseLocation());
    }
    if (stopped) {
        *stopped = true;
    }
    ir_lower_stopped.store(true, std::memory_order_relaxed);
    return true;
}

bool UserVariantBase::irLoweringDeferred() const {
    return ir_lower_stopped.load(std::memory_order_relaxed) && qore_check_cancel(nullptr, "IR lowering");
}

// The wrapper binds the published IR's runtime locals. Without the dismissal edge, a native graph
// can need a stack slot for a local the interpreter keeps in IR storage (e.g. a catch variable used
// in a throw, #9402). Have each independently lowered graph bind those locals at entry and pop them
// on every native exit. Captured locals still belong to their lexical scopes.
static void qore_jit_bind_native_locals(QoreIRFunction& native, const QoreIRFunction& published) {
    for (LocalVar* lv : native.ast_visible_body_locals) {
        if (!lv->closureUse() && !published.cached_pre_instantiated->count(lv)) {
            native.jit_entry_runtime_locals.push_back(lv);
        }
    }
}

QoreIRFunction* UserVariantBase::lowerIRFunction(const char* name, const std::string& unique_name,
        const QoreTypeInfo* specialization_receiver_type_info,
        const QoreTypeParamInstantiation* specialization_type_param_instantiation,
        bool mark_failure, bool raise_on_failure, bool native_throw_terminates, bool enable_licm, bool* stack_limited,
        bool* stopped) const {
    assert(pgm);
    assert(statements);
    // a failure after one of the lowering's cancellation checks found a request is not a failure of the lowering
    // (qore#8321)
    const unsigned found_count = qore_get_cancel_found_count();
    // the lowering and the passes of a small function run to their end, so that the function has its IR (qore#9787)
    QorePendingRequestHold hold(true);

    // the display name is the name of the call stack frames of the code, as an AST call names them
    // (CodeEvaluationHelper::setCallName()): a method is qualified with its class
    const AbstractQoreFunctionVariant* variant = getAbstractFunctionVariant();
    const char* class_name = variant ? variant->className() : nullptr;
    QoreIRFunction* func = new QoreIRFunction(unique_name.c_str(),
        class_name ? std::string(class_name) + "::" + name : std::string());
    func->native_throw_terminates = native_throw_terminates;
    func->setSource(source_qf, variant);
    // the parse-time type checks of the lowering and of the analysis of its IR are made in the class context of the
    // code, not in that of the code being parsed in this thread, if any (qore#5750)
    QoreIRClassContextHelper class_ctx(*func);
    // Owning program for the per-Program background-compile drain (set unconditionally).
    func->pgm = pgm;
    func->pgm_id = pgm->getProgramId();
    qore_ir_set_static_call_context(*func, variant);
    // Debug-step hook context (issue #5352): record the top-level StatementBlock and
    // the owning program's attached-debugger pointer slot so the JIT lowering can bake
    // the per-statement dbgStep hook (blockStatement context + cheap inline attach gate).
    // Skip entirely when the program forbids debugging (PO_NO_DEBUGGING): such a program
    // can never attach a debugger, so the hook would be pure dead weight — leaving these
    // null makes emitDebugStepHook() emit nothing (zero per-statement overhead).
    if (qore_program_private::get(*pgm)->checkAllowDebugging(nullptr)) {
        func->source_statement_block = statements;
        func->source_dpgm_addr = const_cast<void*>(static_cast<const void*>(
                qore_program_private::get(*pgm)->getAttachedDebugProgramAddr()));
    }
    // Store the return type info for type coercion in Return opcode lowering; the declared return type of this
    // variant, not the thread's (::getReturnTypeInfo() gives the return type of the code running when the function
    // is lowered, which lowering at its first call makes the caller's)
    func->return_type_info = qore_substitute_type_params_if_needed(signature.getReturnTypeInfo(),
        specialization_receiver_type_info, specialization_type_param_instantiation);
    func->specialization_receiver_type_info = specialization_receiver_type_info;
    if (specialization_type_param_instantiation && !specialization_type_param_instantiation->empty()) {
        func->specialization_type_param_instantiation = *specialization_type_param_instantiation;
    }
    // Record which locals are pre-instantiated by the calling convention so the JIT
    // skips instantiation/uninstantiation for them.
    for (unsigned i = 0; i < signature.numParams(); ++i) {
        LocalVar* lv = signature.lv[i];
        func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(lv));
        func->pre_instantiated_cache.insert(lv);
    }
    if (signature.argvid) {
        func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(signature.argvid));
        func->pre_instantiated_cache.insert(signature.argvid);
    }
    if (signature.selfid) {
        func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(signature.selfid));
        func->pre_instantiated_cache.insert(signature.selfid);
    }
    // Collect ALL body locals from the statement tree (top-level + nested blocks from
    // fully-lowered statements).  These are instantiated by evalTiered() before IR/JIT
    // execution so AST Invoke callbacks can find them on the thread-local stack.
    collectAllStatementLocals(statements, func->all_body_locals);
    removeSignatureLocalsFromBodyLocals(func->all_body_locals, &signature);
    for (LocalVar* lv : func->all_body_locals) {
        func->pre_instantiated_locals.insert(reinterpret_cast<const void*>(lv));
        func->pre_instantiated_cache.insert(lv);
    }
    // Reserve stable slot-cache entries before lowering.  Nested on_exit handler
    // compilation can compute parent slots while this function is still being
    // lowered, so signature/body locals must not be assigned later from slot 0.
    for (unsigned i = 0; i < signature.numParams(); ++i) {
        func->reserveLocalSlot(signature.lv[i]);
    }
    func->reserveLocalSlot(signature.argvid);
    func->reserveLocalSlot(signature.selfid);
    for (LocalVar* lv : func->all_body_locals) {
        func->reserveLocalSlot(lv);
    }
    QoreIRBuilder builder(func);
    auto* entry = func->createBlock("entry");
    builder.setBlock(entry);

    struct IRTypeSpecializationGuard {
        const QoreTypeInfo* old_receiver = nullptr;
        const QoreTypeParamInstantiation* old_type_inst = nullptr;
        bool restore_receiver = false;
        bool restore_type_inst = false;

        IRTypeSpecializationGuard(const QoreTypeInfo* receiver_type_info,
                const QoreTypeParamInstantiation* type_param_instantiation) {
            if (receiver_type_info) {
                old_receiver = runtime_set_receiver_type_info(receiver_type_info);
                restore_receiver = true;
            }
            if (type_param_instantiation && !type_param_instantiation->empty()) {
                old_type_inst = runtime_set_type_param_instantiation(type_param_instantiation);
                restore_type_inst = true;
            }
        }

        ~IRTypeSpecializationGuard() {
            if (restore_type_inst) {
                runtime_set_type_param_instantiation(old_type_inst);
            }
            if (restore_receiver) {
                runtime_set_receiver_type_info(old_receiver);
            }
        }
    } specialization_guard(specialization_receiver_type_info, specialization_type_param_instantiation);

    QoreParseContext parse_context(pgm);
    QoreIRLowering lowering(builder, &parse_context);
    // the object of the calls through self (issue #5823)
    lowering.setSelfLocal(signature.selfid);
    // the stack that the lowering of the function's statements uses, reported after a successful lowering
    // (qore#8621)
    const bool stack_stats = QORE_ENV_IS_SET("QORE_IR_LOWERING_STACK_STATS");
    if (stack_stats) {
        lowering.startStackStats();
    }
    std::string error;
    const bool lowered = lowering.lowerStatementBlock(statements, error);
    if (lowered) {
        qore_ir_classify_local_stores(*func);
    } else {
        delete func;
        // a request pending for the thread that stopped the lowering makes no failure (qore#8321)
        if (irLoweringStopped(found_count, raise_on_failure, stopped)) {
            return nullptr;
        }
        // a stack too small for the nesting of the code is not a gap in IR lowering: the function runs on the AST
        // tier, which checks the stack as it executes, and a later call with more stack lowers it (qore#8033)
        const bool stack_stop = lowering.stackLimitReached();
        if (stack_stop) {
            if (stack_limited) {
                *stack_limited = true;
            }
        } else if (mark_failure) {
            ir_lower_failed = true;
        }
        printd(2, "UserVariantBase::attemptIRLowering() '%s' failed: %s\n", name, error.c_str());
        if (pgm) {
            pgm->recordIRFallback((std::string("lowering: ") + error).c_str());
        }
        if (raise_on_failure && !stack_stop) {
            parseException(*signature.getParseLocation(), "IR-COMPILATION-ERROR",
                "IR lowering of '%s' failed: %s (silent AST fallback disabled)",
                name ? name : "<fn>", error.c_str());
        }
        return nullptr;
    }
    if (stack_stats) {
        qore_stderr_printf("IR-LOWERING-STACK: %s: %zu\n", name ? name : "<fn>", lowering.getStackStatsUse());
    }
    if (!irBlockHasTerminatorFunc(builder.getBlock())) {
        builder.createReturnNothing();
    }
    if (!QoreIRVerifier::verify(*func, error)) {
        delete func;
        if (irLoweringStopped(found_count, raise_on_failure, stopped)) {
            return nullptr;
        }
        if (mark_failure) {
            ir_lower_failed = true;
        }
        printd(2, "UserVariantBase::attemptIRLowering() '%s' verification failed: %s\n", name, error.c_str());
        if (pgm) {
            pgm->recordIRFallback((std::string("verification: ") + error).c_str());
        }
        if (raise_on_failure) {
            parseException(*signature.getParseLocation(), "IR-COMPILATION-ERROR",
                "IR verification of '%s' failed: %s (silent AST fallback disabled)",
                name ? name : "<fn>", error.c_str());
        }
        return nullptr;
    }

    // Keep signature-owned slots reserved after lowering and expose parameter
    // assignment/type metadata before IR optimization. Slot IDs are populated
    // later and remain independent of this map.
    for (unsigned i = 0; i < signature.numParams(); ++i) {
        func->reserveLocalSlot(signature.lv[i]);
        func->param_local_vars[static_cast<int>(i)] = signature.lv[i];
    }
    func->reserveLocalSlot(signature.argvid);
    func->reserveLocalSlot(signature.selfid);

    // Compute slot IDs, max_value_id, and embed pre-computed fields in instructions
    // This must happen BEFORE compileAllHandlerIRs() to ensure parent slots are populated; qore_ir_optimize() below
    // prunes the release checks (qore#6072)
    func->defer_release_check_prune = true;
    func->computeSlotIdsAndEmbed();

    // Phase A4: Compile all handler bodies to separate IR functions and attach to OnBlockExit instructions
    // This must happen AFTER computeSlotIdsAndEmbed() so handlers can be compiled with correct parent context.
    // A handler lowering failure now fails the whole function (no AST
    // fallback mid-IR — see executeHandlerBody assert).
    std::string handler_compile_error;
    int handlers_compiled = lowering.compileAllHandlerIRs(handler_compile_error);
    if (handlers_compiled < 0) {
        delete func;
        // a request pending for the thread that stopped the lowering makes no failure (qore#8321)
        if (irLoweringStopped(found_count, raise_on_failure, stopped)) {
            return nullptr;
        }
        // a handler whose lowering stopped for lack of stack is not a gap in IR lowering either
        const bool stack_stop = lowering.stackLimitReached();
        if (stack_stop) {
            if (stack_limited) {
                *stack_limited = true;
            }
        } else if (mark_failure) {
            ir_lower_failed = true;
        }
        printd(2, "UserVariantBase::attemptIRLowering() '%s' handler compilation failed: %s\n",
            name, handler_compile_error.c_str());
        if (pgm) {
            pgm->recordIRFallback((std::string("handler lowering: ") + handler_compile_error).c_str());
        }
        if (raise_on_failure && !stack_stop) {
            parseException(*signature.getParseLocation(), "IR-COMPILATION-ERROR",
                "IR handler lowering for '%s' failed: %s (silent AST fallback disabled)",
                name ? name : "<fn>", handler_compile_error.c_str());
        }
        return nullptr;
    }

    hold.startPasses(qore_ir_get_pass_work(*func, QorePendingRequestHold::MaxWork));
    // Classify locals as IR-only vs AST-visible for optimization; the variant's flags describing the body are set
    // only if and when it is published (see publishIRContextFlags())
    func->computeIROnlyLocals();
    // a read of a plain local that the statement writes later is released after its last use (qore#5712)
    func->releasePlainLocalReadsBeforeWrites();

    // When debugger is enabled, all locals must be on the TLS stack so
    // get_local_vars() and set_local_var_value() can access them
    if (pgm && (pgm->getParseOptions() & PO_ALLOW_DEBUGGER)) {
        func->needs_call_frame = true;
        func->reflective_frame = true;
        if (!func->ir_only_locals.empty() || !func->reference_slot_locals.empty()
                || !func->real_reference_locals.empty() || !func->remove_slot_locals.empty()) {
            func->ir_only_locals.clear();
            func->reference_slot_locals.clear();
            func->real_reference_locals.clear();
            func->real_reference_ir_only_locals.clear();
            func->remove_slot_locals.clear();
            func->ast_visible_body_locals = func->all_body_locals;
        }
    }

    // Keep the compile-time pre-instantiated set aligned with evalTiered().
    // IR-only body locals are not pushed on the TLS local stack, and captured
    // body locals are instantiated at their lexical scope. Neither may receive
    // qore_rt_load_local() entry loads: a captured local's lazy entry load can
    // create its CVV below a later outer-scope local and make inner cleanup pop
    // the wrong variable. Signature locals remain pre-instantiated by the caller.
    for (LocalVar* lv : func->all_body_locals) {
        const void* key = reinterpret_cast<const void*>(lv);
        if (lv->closureUse() || func->ir_only_locals.count(key)) {
            func->pre_instantiated_locals.erase(key);
            func->pre_instantiated_cache.erase(lv);
        }
    }

    // Third pass: set ir_only flags on fused instructions using computed ir_only_locals
    if (!func->ir_only_locals.empty()) {
        for (const auto& block : func->blocks) {
            for (const auto& inst : block->instructions) {
                if (inst->opcode == QoreIROpcode::AddAssignLocalInt) {
                    auto* fused = static_cast<QoreIRAddAssignLocalIntInstruction*>(inst.get());
                    fused->target_ir_only = fused->target
                        && func->ir_only_locals.count(reinterpret_cast<const void*>(fused->target));
                } else if (inst->opcode == QoreIROpcode::IncrementLocalInt) {
                    auto* fused = static_cast<QoreIRIncrementLocalIntInstruction*>(inst.get());
                    fused->ir_only = fused->local
                        && func->ir_only_locals.count(reinterpret_cast<const void*>(fused->local));
                }
            }
        }
    }

    QoreIROptimizationStats optimization_stats;
    // this IR is executed by the interpreter and the JIT in this process only; it is never written
    // to an AOT image, so folding on QCF_PURE alone is sound here
    QoreIRFoldContext fold_context;
    fold_context.target = QoreIRFoldTarget::Runtime;
    fold_context.pgm = func->pgm;
    qore_ir_optimize(*func, &optimization_stats, enable_licm, fold_context);
    if (!QoreIRVerifier::verify(*func, error)) {
        delete func;
        if (irLoweringStopped(found_count, raise_on_failure, stopped)) {
            return nullptr;
        }
        if (mark_failure) {
            ir_lower_failed = true;
        }
        printd(2, "UserVariantBase::attemptIRLowering() '%s' post-optimization verification failed: %s\n",
            name, error.c_str());
        if (pgm) {
            pgm->recordIRFallback((std::string("optimization verification: ") + error).c_str());
        }
        if (raise_on_failure) {
            parseException(*signature.getParseLocation(), "IR-COMPILATION-ERROR",
                "optimized IR verification of '%s' failed: %s (silent AST fallback disabled)",
                name ? name : "<fn>", error.c_str());
        }
        return nullptr;
    }
    // the final IR: a statement whose first instruction is a fused local int operation makes its step event in the
    // operation, which saves an instruction for the interpreter and in the size of the function
    // (QoreJIT::getMaxJITIRInstructions()): `i += 1;` is one instruction
    qore_ir_fold_debug_statements(*func);
    // the interpreter makes the check of a call's target in the load of the target (issue #5784)
    qore_ir_fuse_call_target_checks(*func);
    qore_ir_compact_source_statement_ends(*func);
    if (QORE_ENV_IS_SET("QORE_IR_OPT_STATS")) {
        qore_stderr_printf("IR-OPT: %s: loops=%zu hoisted=%zu scalar-loads=%zu local-value-facts=%zu dense-list-facts=%zu dense-joins=%zu native-local-loads=%zu native-local-stores=%zu scalar-cse=%zu scalar-lists=%zu scalar-hashes=%zu literal-list-queries=%zu typed-foreach=%zu branches=%zu unreachable=%zu borrowed-list=%zu bounded-list=%zu boxed-direct=%zu inplace-push=%zu inplace-string=%zu pure-calls=%zu pure-cse=%zu phi-elided=%zu return-checks-elided=%zu constant-loads=%zu\n",
            name,
            optimization_stats.loops_analyzed, optimization_stats.instructions_hoisted,
            optimization_stats.scalar_loads_forwarded,
            optimization_stats.local_value_facts_refined,
            optimization_stats.dense_list_facts_refined,
            optimization_stats.dense_identity_map_joins_elided,
            optimization_stats.native_local_loads_promoted,
            optimization_stats.native_local_stores_eliminated,
            optimization_stats.scalar_expressions_eliminated,
            optimization_stats.fixed_lists_scalarized,
            optimization_stats.fixed_hashes_scalarized,
            optimization_stats.scalar_list_queries_folded,
            optimization_stats.typed_foreach_loops,
            optimization_stats.constant_branches_folded,
            optimization_stats.unreachable_blocks_pruned,
            optimization_stats.borrowed_list_reads,
            optimization_stats.bounded_typed_list_reads,
            optimization_stats.bounded_boxed_direct_reads,
            optimization_stats.in_place_list_pushes,
            optimization_stats.in_place_string_appends,
            optimization_stats.pure_calls_folded,
            optimization_stats.pure_calls_commoned,
            optimization_stats.redundant_phis_eliminated,
            optimization_stats.return_checks_elided,
            optimization_stats.constant_containers_loaded);
    }

    if (QORE_ENV_IS_SET("QORE_IR_CONTEXT_STATS")) {
        IRContextFlags flags = getIRContextFlags(func);
        qore_stderr_printf("IR-CONTEXT: %s: argv=%d self=%d\n",
            name ? name : "<fn>", flags.uses_argv, flags.uses_self);
    }
    // Initialize type profiling for guards
    func->initGuardProfiles();

    // Build cached pre-instantiated set to avoid per-call allocation in evalTiered()
    // This includes: parameters + argvid + selfid + ast_visible_body_locals
    // (NOT all_body_locals - only the AST-visible subset)
    auto* cached_pre_inst = new std::unordered_set<const LocalVar*>();
    // Add parameter locals
    for (unsigned i = 0; i < signature.numParams(); ++i) {
        cached_pre_inst->insert(signature.lv[i]);
    }
    // Add argv
    if (signature.argvid) {
        cached_pre_inst->insert(signature.argvid);
    }
    // Add selfid (if it exists - will be conditional at runtime)
    if (signature.selfid) {
        cached_pre_inst->insert(signature.selfid);
    }
    // Add ast_visible_body_locals (the filtered subset, not all_body_locals)
    // Skip closure-use vars: they must NOT be pre-instantiated because the cvstack
    // is a LIFO stack and block-scope cleanup pops from the top.  Pre-instantiating
    // all closure-use vars at once creates wrong stack ordering, causing
    // UninstantiateLocal to pop a different variable than intended.
    // The IR interpreter handles them on-demand via ensureLocalInstantiated().
    for (LocalVar* lv : func->ast_visible_body_locals) {
        if (!lv->closureUse()) {
            cached_pre_inst->insert(lv);
        }
    }
    func->setCachedPreInstantiated(cached_pre_inst);

    // Build param_slot_ids: maps param index → slot_id for direct param passing.
    // Also build param_local_vars for type information access during direct param processing.
    // This allows IR-to-IR calls to bypass TLS entirely by pre-populating
    // the slot cache from caller-provided values.
    bool all_params_ir_only = true;
    bool all_params_have_slots = true;
    bool all_params_direct_safe = true;
    for (unsigned i = 0; i < signature.numParams(); ++i) {
        auto it = func->local_var_slots.find(signature.lv[i]);
        if (it != func->local_var_slots.end()) {
            func->param_slot_ids[static_cast<int>(i)] = it->second;
        } else {
            // Param only used in fused instructions — no slot_id, can't pre-populate cache
            all_params_have_slots = false;
        }
        const void* key = reinterpret_cast<const void*>(signature.lv[i]);
        if (!func->ir_only_locals.count(key)) {
            all_params_ir_only = false;
        }
        if (signature.lv[i]->closureUse()
                || QoreTypeInfo::isReference(signature.lv[i]->getTypeInfo())
                // no-narrow container params must bind through the TLS paths so
                // setupCall() gives them assignment semantics;
                // direct params would pass the caller's tagged container through
                || signature.lv[i]->isNoNarrowContainer()
                // an `any` or a plain `auto!` param strips the complex type of a list or hash argument
                // (setupCall()), which the direct binding does not do: the variable of an `auto!` param has the
                // type `auto` (qore#6059)
                || q_type_strips_complex_type(signature.lv[i]->getTypeInfoForLValue())) {
            all_params_direct_safe = false;
        }
    }
    // A function that uses argv (its argv variable, the implicit arguments, a closure that captures them, or a frame
    // that a debugger can inspect: see getIRContextFlags()) binds its parameters on the runtime stack, where the call
    // also binds argv from the excess arguments.  Every user function has an argv variable (see
    // UserSignature::parseInitPushLocalVars()), so the variable's existence is not the test: it made the direct
    // parameters of no parsed function eligible (qore#8300).
    // Direct params eligible: all params ir_only, all have slot IDs, none need TLS lvalue semantics, and argv not
    // used
    func->direct_params_eligible = all_params_ir_only && all_params_have_slots
        && all_params_direct_safe && !getIRContextFlags(func).uses_argv;
    qore_ir_compute_param_take_over(*func, signature.lv.data(), signature.numParams());

    // a thread that runs the helper of a background expression in the function holds the variant
    qore_ir_set_helper_variant(*func, getAbstractFunctionVariant());

    if (func->has_throw_dismissal) {
        func->native_throw_body.reset(lowerIRFunction(name, unique_name, specialization_receiver_type_info,
            specialization_type_param_instantiation, mark_failure, raise_on_failure, true, enable_licm,
            // the copy's lowering stops for lack of stack as the function's does (qore#8033)
            stack_limited, stopped));
        if (!func->native_throw_body) {
            delete func;
            return nullptr;
        }
        qore_jit_bind_native_locals(*func->native_throw_body, *func);
    }
    // a pass that was not made to its end (the optimizer's passes end early as the lowering does, see
    // irLoweringStopped()) leaves valid IR that is not the function's final IR: it is not published, and a later call
    // lowers the function again (qore#9787).  The lowering itself was made to its end, so nothing is raised here, also
    // with raise_on_failure: the code is accepted, as in the AST mode
    if (qore_get_cancel_found_count() != found_count) {
        // held while the result is recorded, which can allocate
        std::unique_ptr<QoreIRFunction> holder(func);
        irLoweringStopped(found_count, false, stopped);
        return nullptr;
    }
    printd(3, "UserVariantBase::lowerIRFunction() '%s' lowered to IR (%d guards)\n", name, func->num_guards);
    return func;
}

bool UserVariantBase::irLoweringStackStop(const char* name, size_t budget, bool at_start) const {
    // a lowering that stopped at its start is recorded as a stopped lowering is (see lowerIRFunction())
    if (at_start && pgm) {
        pgm->recordIRFallback((std::string("lowering: ") + QORE_IR_LOWERING_STACK_ERROR).c_str());
    }
    // a later call with at least the stack that the retry needs lowers the variant again (see lowerIR())
    size_t retry_budget = qore_ir_lowering_retry_budget(budget);
    ir_lower_retry_budget.store(retry_budget, std::memory_order_relaxed);
    printd(2, "UserVariantBase::irLoweringStackStop() '%s' stopped for lack of stack with %zu bytes; lowered again "
        "with %zu\n", name, budget, retry_budget);
    return false;
}

bool UserVariantBase::irLoweringStackBlocked(size_t retry_budget) const {
    return q_thread_ir_lowering_stack_budget() < retry_budget;
}

bool UserVariantBase::attemptIRLowering(const char* name, bool raise_on_failure,
        bool promote_to_ir) const {
    // A mixed body is AST-only even when its first statement and its Program's final options are modern.
    // This is a cold compilation decision; ordinary call dispatch and promotion keep their existing checks.
    if (statements && statements->native_parse_info.legacy_location) {
        ir_lower_failed = true;
        const QoreNativeParseInfo& info = statements->native_parse_info;
        std::string reason = info.describe();
        if (pgm) {
            pgm->recordIRFallback(reason.c_str());
        }
        // Separately parsed wholly legacy callees remain callable from modern code on the AST tier.
        if (raise_on_failure && info.has_modern && pgm && pgm->getExecMode() != QEM_TIERED) {
            parseException(*info.legacy_location, "IR-COMPILATION-ERROR", "%s: %s", name, reason.c_str());
        }
        return true;
    }
    // Only %modern functions may be IR-lowered.  The eager-compile path
    // (eagerlyCompileAllFunctions()) and threshold-promotion path both gate on
    // the *program's* parse options, but a %modern program can legitimately
    // contain deprecated-format (non-%modern) functions parsed with PO_MODERN
    // disabled — e.g. old-style ($-prefixed) workflow/step code loaded via
    // a loader with disableParseOptions(PO_MODERN).  The IR
    // interpreter implements only %modern semantics; in particular it does not
    // support legacy pass-by-reference into an untyped parameter (e.g.
    // `sub f($d) { $d = ...; }` called as `f(\h.k)`), so IR-executing such a
    // function silently drops the reference write-back.  This only surfaces when
    // the function is reached from a %modern (IR) caller, since the per-variant
    // dispatch guard in evalIntern() otherwise keeps non-%modern variants on the
    // AST tier.  Keep them off the IR tier here too — the AST interpreter fully
    // supports legacy semantics.  Mirrors the runtime guard in evalIntern().
    if (pgm
        && !qore_parse_options_support_ir(getParseOptions(pgm->getParseOptions()))) {
        ir_lower_failed = true;
        pgm->recordIRFallback("lowering: non-%modern function requires the AST tier");
        return true;
    }

    // the stack that this lowering can use, recorded if it stops for lack of stack; a lowering that would stop at its
    // first check stops here, before it allocates anything
    const size_t budget = q_thread_ir_lowering_stack_budget();
    if (!budget) {
        return irLoweringStackStop(name, budget, true);
    }

    // Make the IR function name unique per variant to avoid name collisions in the
    // JIT's compiled_functions map.  Multiple closures (or overloaded functions) can
    // share the same display name (e.g. "<anonymous closure>"), but each variant has
    // its own LocalVar pointers baked into IR/JIT code, so they must compile to
    // distinct JIT entries.  A monotonic counter is needed in addition to the address
    // because when a variant is destroyed and a new one allocated at the same address,
    // the old JIT cache entry would be returned with stale LocalVar pointers.
    static std::atomic<uint64_t> variant_counter{0};
    std::string unique_name = std::string(name) + "@" + std::to_string(reinterpret_cast<uintptr_t>(this))
        + "_" + std::to_string(variant_counter.fetch_add(1));
    bool stack_limited = false;
    bool stopped = false;
    std::unique_ptr<QoreIRFunction> func(
        lowerIRFunction(name, unique_name, nullptr, nullptr, true, raise_on_failure, false, true, &stack_limited,
            &stopped));
    if (!func) {
        if (stopped) {
            // a lowering stopped by a request pending for the thread is tried again by a later call (qore#8321)
            return false;
        }
        if (!stack_limited) {
            return true;
        }
        return irLoweringStackStop(name, budget, false);
    }
    // Claim-then-publish; see setCachedIR() for why the winner's body is never replaced.
    // The once flag of the lowering (ir_lower_once) serialises lowerings against each other but gives no edge to
    // setCachedIR(), which publishes without holding it, so the CAS is what makes this safe.
    [[maybe_unused]] const int num_guards = func->num_guards;
    const IRContextFlags flags = getIRContextFlags(func.get());
    QoreIRFunction* expected = nullptr;
    if (cached_ir.compare_exchange_strong(expected, func.get(),
            std::memory_order_release, std::memory_order_acquire)) {
        func.release();
#ifdef DEBUG
        qore_dbg_prepare_point("ir_published");
#endif
        publishIRContextFlags(flags);
    } else {
        completeIRPublication(expected, promote_to_ir);
    }
    if (promote_to_ir) {
        current_tier.store(TIER_IR, std::memory_order_release);
    }
    printd(3, "UserVariantBase::attemptIRLowering() '%s' cached IR%s (%d guards)\n",
        name, promote_to_ir ? " and promoted to IR tier" : "", num_guards);
    return true;
}

// Check if a callee is eligible for Approach B (direct LLVM arg passing).
// Requirements: all params and body locals are IR-only, no varargs,
// no reference-type params, no closure-captured params, same QoreProgram.
/** @param ref_fast_entry if not null, set to true when the callee is not eligible only because parameters of a
    reference type are not private to its body: it can then have a reference parameter fast entry, whose callers bind
    those parameters on the runtime stack (BatchCalleeInfo::ref_fast_entry, issue #7271)
*/
static bool isApproachBEligible(const UserVariantBase* uvb, const QoreIRFunction* callee_ir,
        QoreProgram* caller_pgm, bool* ref_fast_entry = nullptr) {
    // not "debug", which would hide the debugging level that printd() compares with
    bool batch_debug = QORE_ENV_IS_SET("QORE_BATCH_DEBUG");

    // Must be same program as the caller (no ProgramThreadCountContextHelper needed; qore#8246)
    if (!caller_pgm || uvb->pgm != caller_pgm) {
        if (batch_debug) {
            printd(5, "  APPROACH_B: '%s' ineligible: different program\n",
                callee_ir->name.c_str());
        }
        return false;
    }

    // a call through the fast entry pushes no frame on the stack of local variables
    if (callee_ir->needs_call_frame) {
        if (batch_debug) {
            printd(5, "  APPROACH_B: '%s' ineligible: its calls need frames (PO_ALLOW_DEBUGGER)\n",
                callee_ir->name.c_str());
        }
        return false;
    }

    // All body locals must be IR-only (or no body locals at all).
    // areAllBodyLocalsIROnly() returns false when all_body_locals is empty,
    // but for Approach B, no body locals is trivially fine.
    if (!callee_ir->all_body_locals.empty() && !callee_ir->areAllBodyLocalsIROnly()) {
        if (batch_debug) {
            printd(5, "  APPROACH_B: '%s' ineligible: body locals not all IR-only"
                " (body_locals=%d, ir_only=%d)\n",
                callee_ir->name.c_str(), (int)callee_ir->all_body_locals.size(),
                (int)callee_ir->ir_only_locals.size());
        }
        return false;
    }

    const UserSignature* sig = uvb->getUserSignature();

    // If the callee uses argvid in its IR (it's in ir_only_locals), it would get
    // NOTHING in the fast entry which is wrong.  Check that argvid is not referenced.
    if (sig->argvid) {
        const void* argv_key = reinterpret_cast<const void*>(sig->argvid);
        if (callee_ir->ir_only_locals.count(argv_key)) {
            if (batch_debug) {
                printd(5, "  APPROACH_B: '%s' ineligible: argvid referenced in IR\n",
                    callee_ir->name.c_str());
            }
            return false;
        }
    }

    // Check all params
    unsigned num_params = sig->numParams();
    bool runtime_reference_params = false;
    for (unsigned i = 0; i < num_params; ++i) {
        if (i && !(i % 100)
                && qore_check_cancel(nullptr,
                    "JIT Approach B parameter eligibility")) {
            return false;
        }
        const LocalVar* lv = sig->lv[i];

        // Referenced parameters must be IR-only; unused parameters do not
        // require a runtime-stack local and can still use the direct ABI.
        if (!qore_ir_fast_entry_param_is_private(*callee_ir, lv)) {
            // a parameter of a reference type is bound on the runtime stack by the callers of a reference parameter
            // fast entry
            if (ref_fast_entry && qore_ir_fast_entry_param_is_runtime_reference(lv)) {
                runtime_reference_params = true;
                continue;
            }
            if (batch_debug) {
                printd(5, "  APPROACH_B: '%s' ineligible: param '%s' not private\n",
                    callee_ir->name.c_str(), lv->getName());
            }
            return false;
        }

    }

    if (runtime_reference_params) {
        // the reference parameters of a generic function are bound with its type arguments, which the callers do not
        // give the binding
        *ref_fast_entry = !sig->hasTypeParameters();
        if (batch_debug) {
            printd(5, "  APPROACH_B: '%s' ineligible: reference parameters; reference parameter fast entry: %s\n",
                callee_ir->name.c_str(), *ref_fast_entry ? "yes" : "no");
        }
        return false;
    }

    if (batch_debug) {
        printd(5, "  APPROACH_B: '%s' eligible (%d params)\n",
            callee_ir->name.c_str(), num_params);
    }
    return true;
}

#ifdef DEBUG
//! test hooks that hold a batch collection after it has taken the hold of another Program (qore#5874)
static QoreNeverDestroyed<std::mutex> qore_dbg_collect_mutex_storage;
static std::mutex& qore_dbg_collect_mutex = qore_dbg_collect_mutex_storage.value;
static QoreNeverDestroyed<std::condition_variable> qore_dbg_collect_cv_storage;
static std::condition_variable& qore_dbg_collect_cv = qore_dbg_collect_cv_storage.value;
//! the name of the root function whose collection is held next; empty if none
static QoreNeverDestroyed<std::string> qore_dbg_collect_func_storage;
static std::string& qore_dbg_collect_func = qore_dbg_collect_func_storage.value;
static bool qore_dbg_collect_held = false;
static bool qore_dbg_collect_release = false;
static int64 qore_dbg_teardown_compile_hold_waits = 0;
//! the holds refused to the collections of the armed root function (see qore_dbg_hold_batch_collection())
static QoreNeverDestroyed<std::string> qore_dbg_refused_func_storage;
static std::string& qore_dbg_refused_func = qore_dbg_refused_func_storage.value;
static int64 qore_dbg_refused_count = 0;

void qore_program_dbg_teardown_waits_for_compile_hold() {
    std::lock_guard<std::mutex> lock(qore_dbg_collect_mutex);
    ++qore_dbg_teardown_compile_hold_waits;
    qore_dbg_collect_cv.notify_all();
}

void qore_dbg_count_batch_collection_refusals(const char* func) {
    std::lock_guard<std::mutex> lock(qore_dbg_collect_mutex);
    qore_dbg_refused_func = func;
    qore_dbg_refused_count = 0;
}

int64 qore_dbg_get_batch_collection_refusals() {
    std::lock_guard<std::mutex> lock(qore_dbg_collect_mutex);
    // disarms the counting
    qore_dbg_refused_func.clear();
    return qore_dbg_refused_count;
}

void qore_dbg_batch_collection_refused(const std::string& root) {
    std::lock_guard<std::mutex> lock(qore_dbg_collect_mutex);
    if (!qore_dbg_refused_func.empty() && !root.compare(0, root.find('@'), qore_dbg_refused_func)) {
        ++qore_dbg_refused_count;
    }
}

void qore_dbg_hold_batch_collection(const char* func) {
    std::lock_guard<std::mutex> lock(qore_dbg_collect_mutex);
    qore_dbg_collect_func = func;
    qore_dbg_collect_held = false;
    qore_dbg_collect_release = false;
    qore_dbg_teardown_compile_hold_waits = 0;
}

bool qore_dbg_wait_batch_collection_held(int64 timeout_ms) {
    std::unique_lock<std::mutex> lock(qore_dbg_collect_mutex);
    return qore_dbg_collect_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
        [] { return qore_dbg_collect_held; });
}

bool qore_dbg_wait_teardown_compile_hold(int64 timeout_ms) {
    std::unique_lock<std::mutex> lock(qore_dbg_collect_mutex);
    return qore_dbg_collect_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
        [] { return qore_dbg_teardown_compile_hold_waits > 0; });
}

bool qore_dbg_continue_batch_collection(int64 timeout_ms) {
    std::unique_lock<std::mutex> lock(qore_dbg_collect_mutex);
    qore_dbg_collect_release = true;
    qore_dbg_collect_cv.notify_all();
    return qore_dbg_collect_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
        [] { return !qore_dbg_collect_held; });
}

//! holds the collection for \a root (a function name, without its unique suffix) if a test armed it
static void qore_dbg_batch_collection_hold_point(const std::string& root) {
    std::unique_lock<std::mutex> lock(qore_dbg_collect_mutex);
    if (qore_dbg_collect_func.empty() || root.compare(0, root.find('@'), qore_dbg_collect_func)) {
        return;
    }
    qore_dbg_collect_func.clear();
    qore_dbg_collect_held = true;
    qore_dbg_collect_cv.notify_all();
    qore_dbg_collect_cv.wait(lock, [] { return qore_dbg_collect_release; });
    qore_dbg_collect_held = false;
    qore_dbg_collect_cv.notify_all();
}
#endif

QoreProgramCodeHolds::~QoreProgramCodeHolds() {
    release();
}

void QoreProgramCodeHolds::release() noexcept {
    for (QoreProgram* p : held) {
        qore_program_private::get(*p)->releaseCompileHold();
    }
    held.clear();
}

bool QoreProgramCodeHolds::holdIntern(QoreProgram* p, bool hook) {
    if (!p || std::find(held.begin(), held.end(), p) != held.end()) {
        return true;
    }
    qore_program_private* priv = qore_program_private::get(*p);
    if (!priv->tryHoldForCompile()) {
#ifdef DEBUG
        if (hook_name) {
            qore_dbg_batch_collection_refused(*hook_name);
        }
#endif
        return false;
    }
    try {
        held.push_back(p);
    } catch (...) {
        priv->releaseCompileHold();
        throw;
    }
#ifdef DEBUG
    if (hook && hook_name) {
        qore_dbg_batch_collection_hold_point(*hook_name);
    }
#endif
    return true;
}

bool QoreProgramCodeHolds::holdVariant(const AbstractQoreFunctionVariant* variant) {
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    if (!uvb) {
        return true;
    }
    if (uvb->pgmDeleted()) {
#ifdef DEBUG
        if (hook_name) {
            qore_dbg_batch_collection_refused(*hook_name);
        }
#endif
        return false;
    }
    // the variant keeps its Program allocated (UserVariantBase::setProgram())
    return hold(uvb->pgm);
}

//! Returns true if a static method can run through a fast entry of the Program (qore#5697)
/** The class must be one of the Program (a class that a module defines runs in the Program of the module).  A call
    takes the fast entry only if the body has the parse options of the calling code, as for a function
    (qore_ir_call_keeps_parse_options())
*/
static bool isStaticMethodFastEntryBodyEligible(const UserVariantBase* uvb, QoreProgram* root_pgm) {
    return dynamic_cast<const MethodVariantBase*>(uvb) && uvb->pgm && uvb->pgm == root_pgm;
}

//! Returns true if the body of an instance method can run through a JIT fast entry that does not instantiate its self
//! local (qore#8154)
/** The fast entry runs the body in the object context that the call installed (QoreNativeMethodContext): a member
    access, an implicit-self call or an access of the object's class reads that context, but the local `self` has no
    value in it.  A body that reads `self` as a local (return self, a self argument), or whose locals the AST
    interpreter can see (a closure, an eval), keeps the normal method frame, as for the AOT fast entry of an instance
    method (isAOTImplicitSelfFastEntryEligible()).
*/
static bool isInstanceMethodFastEntryIrEligible(const UserVariantBase* uvb, const QoreIRFunction* ir_func) {
    if (ir_func->has_opaque_ast_local_access || ir_func->has_explicit_self_local_access) {
        return false;
    }
    const UserSignature* sig = uvb->getUserSignature();
    if (!sig || !sig->selfid) {
        return true;
    }
    const void* self_key = reinterpret_cast<const void*>(sig->selfid);
    return !ir_func->ir_only_locals.count(self_key) && !ir_func->isAstVisibleLocal(self_key);
}

// Collect direct and transitive callees from an IR function's direct calls and
// eligible nonmethod closure definitions.
// Returns a vector of BatchCallee entries for callees that have cached IR.
//! Returns true if the function \a ir is split into bounded functions for its native compilation (qore#6379, qore#10101)
/** By default the functions that the budgets keep on the IR tier: those of at least
    QoreJIT::getSplitMinIRInstructions() IR instructions, those over QoreJIT::getMaxJITHandlerCost(), and those of at
    least QoreJIT::getSplitTargetIRInstructions() IR instructions whose LLVM size estimated before the lowering exceeds
    QoreJIT::getMaxJITLLVMInstructions(); none over QoreJIT::getMaxSplitIRInstructions().  The same predicate keeps
    such a function out of the batches of its callers (collectBatchCallees())
*/
static bool jit_split_candidate(const QoreIRFunction& ir, bool* over_llvm_budget_est = nullptr) {
    const size_t split_min = static_cast<size_t>(QoreJIT::getSplitMinIRInstructions());
    if (!split_min) {
        return false;
    }
    const size_t count = ir.getInstructionCount();
    const size_t split_max = static_cast<size_t>(QoreJIT::getMaxSplitIRInstructions());
    if (split_max && count > split_max) {
        return false;
    }
    if (count >= split_min) {
        return true;
    }
    const size_t handler_budget = static_cast<size_t>(QoreJIT::getMaxJITHandlerCost());
    if (handler_budget && ir.getHandlerCostEstimate() > handler_budget) {
        return true;
    }
    const size_t split_target = static_cast<size_t>(QoreJIT::getSplitTargetIRInstructions());
    if (count >= split_target) {
        const uint64_t llvm_budget = QoreJIT::getMaxJITLLVMInstructions(QoreJIT::getEffectiveJITOptLevel(ir.pgm));
        if (llvm_budget && qore_jit_estimate_llvm_size(ir) > llvm_budget) {
            if (over_llvm_budget_est) {
                *over_llvm_budget_est = true;
            }
            return true;
        }
    }
    return false;
}

//! Returns true if the code of the Program can be compiled to native code: it runs in JIT or tiered mode (qore#8273)
/** Code that has no Program (\a pgm is nullptr) is not restricted.
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_program_compiles_native_code(const QoreProgram* pgm) {
    // one comparison on the call path of every fast call (recordFastCallExecution()): JIT and tiered mode are the
    // modes from QEM_JIT on
    static_assert(QEM_AST < QEM_JIT && QEM_IR < QEM_JIT && QEM_TIERED > QEM_JIT, "JIT and tiered mode are the last");
    return !pgm || pgm->getExecMode() >= QEM_JIT;
}

static std::vector<QoreJIT::BatchCallee> collectBatchCallees(const QoreIRFunction& func,
        QoreProgram* root_pgm, QoreProgramCodeHolds& callee_pgms) {
    constexpr size_t MAX_TRANSITIVE_BATCH_CALLEES = 64;
    std::vector<QoreJIT::BatchCallee> callees;
    // Maps variant -> index in callees (or SIZE_MAX if rejected) so a callee first seen from a cross-Program caller
    // can still be upgraded to Approach B when later reached from a same-Program caller in the same batch (qore#8246).
    std::unordered_map<const AbstractQoreFunctionVariant*, size_t> seen_idx;
    struct WorkItem {
        const QoreIRFunction* ir;
        QoreProgram* pgm;
    };
    std::vector<WorkItem> worklist{{&func, root_pgm}};
    bool collect_transitive = !QORE_ENV_IS_SET("QORE_DISABLE_JIT_TRANSITIVE_BATCH");
    // the targets of references are collected for their call-reference adapters (qore#5725)
    static constinit QoreEnvFlag callref_entries_disabled("QORE_DISABLE_JIT_CALLREF_ENTRIES");
    const bool collect_call_ref_targets = !callref_entries_disabled.get();
    size_t check_count = 0;

    // the root's code is read as well; the compile can be started on a call path that has not entered its Program
    // (qore_rt_call_fast()), so it is held too; a root whose teardown has marked its Program gets no callees
    if (!callee_pgms.holdRoot(root_pgm)) {
        return callees;
    }

    for (size_t work_i = 0; work_i < worklist.size(); ++work_i) {
        const QoreIRFunction* current = worklist[work_i].ir;
        QoreProgram* caller_pgm = worklist[work_i].pgm;
        for (const auto& block : current->blocks) {
            for (const auto& inst : block->instructions) {
                if (++check_count % 100 == 0
                        && qore_check_cancel(nullptr, "JIT transitive batch-callee collection")) {
                    return callees;
                }
                const AbstractQoreFunctionVariant* variant = nullptr;
                const char* callee_name = nullptr;
                bool batch_only = false;
                // the callee is a static method: a batch callee only if it has a fast entry (qore#5697)
                bool static_method = false;
                // the callee is an instance method called on a receiver of its class (qore#8154)
                bool instance_method = false;
                // the callee is the target of a reference that the function makes: a batch callee only if it has a
                // fast entry, whose call-reference adapter the calls through the reference take (qore#5725)
                bool call_ref_target = false;
                const LVarSet* closure_captures = nullptr;

                if (inst->opcode == QoreIROpcode::CallDirect) {
                    const auto* direct = static_cast<const QoreIRCallDirectInstruction*>(inst.get());
                    variant = direct->variant;
                    if (!callee_pgms.holdVariant(variant)) {
                        continue;
                    }
                    if (direct->func) {
                        callee_name = direct->func->getName();
                    }
                } else if (inst->opcode == QoreIROpcode::CallStaticDirect) {
                    // a static method of the Program (qore#5697)
                    const auto* sdirect = static_cast<const QoreIRCallStaticDirectInstruction*>(inst.get());
                    const StaticMethodCallNode* snode = qore_get_static_method_call_node(
                            sdirect->expr.getInternalNode());
                    const QoreTypeInfo* receiver_ti = sdirect->receiver_type_info
                        ? sdirect->receiver_type_info : (snode ? snode->getReceiverTypeInfo() : nullptr);
                    const QoreTypeParamInstantiation* explicit_inst = sdirect->explicit_type_param_inst
                        ? sdirect->explicit_type_param_inst
                        : (snode ? snode->getExplicitTypeParamInstantiation() : nullptr);
                    if (sdirect->method && sdirect->method->isStatic() && sdirect->variant && !receiver_ti
                            && !explicit_inst) {
                        if (!callee_pgms.holdVariant(sdirect->variant)) {
                            continue;
                        }
                        variant = sdirect->variant;
                        callee_name = sdirect->method->getName();
                        static_method = true;
                    }
                } else if (inst->opcode == QoreIROpcode::DotEvalMethodDirect) {
                    // a method of an object, called through its fast entry on a receiver of the class of the call
                    // (qore#8154)
                    const auto* dot = static_cast<const QoreIRDotEvalMethodDirectInstruction*>(inst.get());
                    // a call whose variant is not resolved when it is parsed calls the single variant of the method,
                    // if it has one, through its fast entry when its arguments fit (qore#8255)
                    const QoreMethod* dot_method = dot->method ? dot->method : dot->parse_method;
                    const QoreClass* dot_qc = dot->method ? dot->qc : dot->parse_qc;
                    const AbstractQoreFunctionVariant* dot_variant = dot->variant ? dot->variant
                        : (dot_method ? qore_method_single_call_variant(*dot_method) : nullptr);
                    if (!dot->pseudo && dot_method && dot_qc && dot_variant && !dot_method->isStatic()
                            && dot_method->getClass() == dot_qc && !dot->explicit_type_param_inst
                            && dot_method->getNameStr() != "copy") {
                        if (!callee_pgms.holdVariant(dot_variant)) {
                            continue;
                        }
                        variant = dot_variant;
                        callee_name = dot_method->getName();
                        static_method = true;
                        instance_method = true;
                    }
                } else if (inst->opcode == QoreIROpcode::CallMethodDirect
                        || inst->opcode == QoreIROpcode::InvokeMethodDirect) {
                    // a method of the current object whose target cannot be overridden (qore#8168)
                    const QoreMethod* self_method = nullptr;
                    const QoreClass* self_qc = nullptr;
                    const AbstractQoreFunctionVariant* self_variant = nullptr;
                    if (inst->opcode == QoreIROpcode::CallMethodDirect) {
                        const auto* call = static_cast<const QoreIRCallMethodDirectInstruction*>(inst.get());
                        self_method = call->method;
                        self_qc = call->qc;
                        self_variant = call->variant;
                    } else {
                        const auto* call = static_cast<const QoreIRInvokeMethodDirectInstruction*>(inst.get());
                        self_method = call->method;
                        self_qc = call->qc;
                        self_variant = call->variant;
                    }
                    // the method can be one of a base class of the class of the call
                    if (self_method && self_qc && self_variant && !self_method->isStatic()
                            && self_method->getNameStr() != "copy") {
                        if (!callee_pgms.holdVariant(self_variant)) {
                            continue;
                        }
                        variant = self_variant;
                        callee_name = self_method->getName();
                        static_method = true;
                        instance_method = true;
                    }
                } else if (inst->opcode == QoreIROpcode::InvokeDotEvalMethodDirect) {
                    // the form of the call inside a try block (qore#8154)
                    const auto* dot = static_cast<const QoreIRInvokeDotEvalMethodDirectInstruction*>(inst.get());
                    // as for a DotEvalMethodDirect (qore#8255)
                    const QoreMethod* dot_method = dot->method ? dot->method : dot->parse_method;
                    const QoreClass* dot_qc = dot->method ? dot->qc : dot->parse_qc;
                    const AbstractQoreFunctionVariant* dot_variant = dot->variant ? dot->variant
                        : (dot_method ? qore_method_single_call_variant(*dot_method) : nullptr);
                    if (!dot->pseudo && dot_method && dot_qc && dot_variant && !dot_method->isStatic()
                            && dot_method->getClass() == dot_qc && !dot->explicit_type_param_inst
                            && dot_method->getNameStr() != "copy") {
                        if (!callee_pgms.holdVariant(dot_variant)) {
                            continue;
                        }
                        variant = dot_variant;
                        callee_name = dot_method->getName();
                        static_method = true;
                        instance_method = true;
                    }
                } else if (inst->opcode == QoreIROpcode::Invoke) {
                    const auto* inv = static_cast<const QoreIRInvokeInstruction*>(inst.get());
                    if (inv->invoke_opcode == QoreIROpcode::CallStaticDirect) {
                        const StaticMethodCallNode* snode = qore_get_static_method_call_node(
                                inv->expr.getInternalNode());
                        if (snode && snode->getMethod() && snode->getMethod()->isStatic() && snode->getVariant()
                                && !snode->getReceiverTypeInfo() && !snode->getExplicitTypeParamInstantiation()) {
                            if (!callee_pgms.holdVariant(snode->getVariant())) {
                                continue;
                            }
                            variant = snode->getVariant();
                            callee_name = snode->getMethod()->getName();
                            static_method = true;
                        }
                    } else if (inv->invoke_opcode == QoreIROpcode::CallDirect) {
                        const auto* call = qore_get_function_call_node(
                                inv->expr.getInternalNode());
                        if (call) {
                            variant = call->getVariant();
                            if (!callee_pgms.holdVariant(variant)) {
                                continue;
                            }
                            if (call->getFunction()) {
                                callee_name = call->getFunction()->getName();
                            }
                        }
                    }
                } else if ((inst->opcode == QoreIROpcode::CreateCallRef
                            || (inst->opcode == QoreIROpcode::Invoke
                                && static_cast<const QoreIRInvokeInstruction*>(inst.get())->invoke_opcode
                                    == QoreIROpcode::CreateCallRef))
                        && collect_call_ref_targets) {
                    const QoreValue& expr = inst->opcode == QoreIROpcode::CreateCallRef
                        ? static_cast<const QoreIRCreateCallRefInstruction*>(inst.get())->expr
                        : static_cast<const QoreIRInvokeInstruction*>(inst.get())->expr;
                    const AbstractQoreNode* ref_node = expr.hasNode() ? expr.getInternalNode() : nullptr;
                    const AbstractQoreFunctionVariant* target = nullptr;
                    if (const auto* fref = dynamic_cast<const LocalFunctionCallReferenceNode*>(ref_node)) {
                        const QoreFunction* f = fref->getFunction();
                        if (f && f->hasSingleCallVariant()) {
                            target = f->first();
                            callee_name = f->getName();
                        }
                    } else if (const auto* sref = dynamic_cast<const LocalStaticMethodCallReferenceNode*>(ref_node)) {
                        // also a reference to a normal method (LocalMethodCallReferenceNode), which is not taken
                        const QoreMethod* m = sref->getMethod();
                        const QoreFunction* f = m && m->isStatic() ? qore_method_private::get(*m)->getFunction()
                            : nullptr;
                        if (f && f->hasSingleCallVariant()) {
                            target = f->first();
                            callee_name = m->getName();
                            static_method = true;
                        }
                    }
                    // a variant of the Program only: the adapter is called only by a call that enters no Program
                    const UserVariantBase* target_uvb = target ? target->getUserVariantBase() : nullptr;
                    // and made by the code of the root's Program, not by a member of another Program (qore#8246)
                    if (target_uvb && target_uvb->pgm == root_pgm && caller_pgm == root_pgm) {
                        if (!callee_pgms.holdVariant(target)) {
                            continue;
                        }
                        variant = target;
                        call_ref_target = true;
                    } else {
                        callee_name = nullptr;
                        static_method = false;
                    }
                } else if (inst->opcode == QoreIROpcode::CreateClosure
                        && !QORE_ENV_IS_SET("QORE_DISABLE_JIT_NATIVE_CLOSURES")) {
                    const auto* create =
                        static_cast<const QoreIRCreateClosureInstruction*>(inst.get());
                    const QoreClosureParseNode* closure = create->closure_node;
                    if (!closure) {
                        closure = dynamic_cast<const QoreClosureParseNode*>(
                            create->expr.getInternalNode());
                    }
                    const LVarSet* captures = closure ? closure->getVList() : nullptr;
                    const UserClosureFunction* ucf = closure ? closure->getFunction() : nullptr;
                    if (closure && !closure->isInMethod() && ucf) {
                        variant = ucf->first();
                        callee_name = ucf->getName();
                        batch_only = true;
                        closure_captures = captures;
                    }
                }

                if (!variant) {
                    continue;
                }
                auto seen_it = seen_idx.find(variant);
                if (seen_it != seen_idx.end()) {
                    // If this callee was previously collected only from a cross-Program caller, upgrade its
                    // Approach B eligibility now that we see a same-Program caller in this batch (qore#8246).
                    if (seen_it->second < callees.size()) {
                        QoreJIT::BatchCallee& existing = callees[seen_it->second];
                        if (!existing.approach_b_eligible && !existing.ref_fast_entry
                                && caller_pgm && existing.pgm == caller_pgm) {
                            const UserVariantBase* uvb = variant->getUserVariantBase();
                            bool ref_fast_entry = false;
                            bool approach_b = isApproachBEligible(uvb, existing.ir_func, caller_pgm,
                                existing.capture_locals.empty() ? &ref_fast_entry : nullptr);
                            existing.approach_b_eligible = approach_b;
                            existing.ref_fast_entry = ref_fast_entry;
                        }
                    }
                    continue;
                }
                seen_idx[variant] = SIZE_MAX;
                // the target of a reference that is not collected can still be collected as a direct callee, whose
                // rules differ (a reference parameter fast entry)
                struct SeenUndo {
                    std::unordered_map<const AbstractQoreFunctionVariant*, size_t>& seen_idx;
                    const AbstractQoreFunctionVariant* variant;
                    bool undo;
                    ~SeenUndo() {
                        if (undo) {
                            seen_idx.erase(variant);
                        }
                    }
                } seen_undo{seen_idx, variant, call_ref_target};
                if (work_i && callees.size() >= MAX_TRANSITIVE_BATCH_CALLEES) {
                    continue;
                }

                // Check if the variant is a user function eligible for fast calls
                const UserVariantBase* uvb = variant->getUserVariantBase();
                if (!uvb || !uvb->isStaticallyFastCallEligible()) {
                    continue;
                }
                // the code of a Program in AST or IR mode (a function or method of a parent Program that a child in
                // JIT or tiered mode imported) is never compiled to native code, also not in the batch of a caller
                // (qore#8273); the caller calls it through the runtime
                if (!qore_program_compiles_native_code(uvb->pgm)) {
                    continue;
                }

                // If the callee doesn't have cached IR yet, attempt IR lowering now.
                // This enables batch compilation even when the callee hasn't been called yet
                // (common in --exec-mode=jit where the caller is compiled on first call).
                const QoreIRFunction* callee_ir = uvb->getCachedIR();
                if (!callee_ir && callee_name) {
                    // AOT-loaded callees from source-stripped qmods have no
                    // statements (no AST), so attemptIRLowering would assert.
                    // They will already have a cached AOT function if available
                    // or otherwise need to be invoked through the AST/JIT
                    // dispatch path; either way batch compilation can't fold
                    // them in here. Skip silently — the parent function will
                    // call them via the regular call helper.
                    if (!uvb->getStatementBlock()) {
                        continue;
                    }
                    // Force IR lowering for the callee — must go through forceIRLowering
                    // which handles the once flag properly
                    uvb->forceIRLowering(callee_name, false, !batch_only);
                    callee_ir = uvb->getCachedIR();
                    if (!callee_ir) {
                        continue;
                    }
                }
                if (!callee_ir) {
                    continue;
                }

                callee_ir = &callee_ir->nativeBody();
                std::vector<const LocalVar*> capture_locals;
                // the native closure call gives the closure the values of its captured variables, which the caller
                // reads when it makes the call: only for a body that runs no other code, which could write one of them
                // (qore#9688)
                if (batch_only && closure_captures && !closure_captures->empty()
                        && (!qore_ir_get_readonly_scalar_closure_captures(
                                *callee_ir, closure_captures, capture_locals)
                            || !qore_ir_closure_body_takes_captures_by_value(variant, *callee_ir, capture_locals))) {
                    continue;
                }

                // Skip self-recursion (the root function is already being compiled)
                if (callee_ir->name == func.name) {
                    continue;
                }

                // a function that is split is compiled alone (qore#6379): folded into a batch, it would be compiled
                // whole
                if (jit_split_candidate(*callee_ir) || uvb->isJITSplitNext()) {
                    continue;
                }

                // Include callees even if already JIT-compiled — the batch module
                // can emit direct LLVM calls to the callee's in-module function,
                // bypassing the qore_rt_call_fast() runtime dispatch overhead.

                // Check Approach B eligibility (direct LLVM arg passing) against the caller's Program (qore#8246)
                bool ref_fast_entry = false;
                // a closure with captures given to its fast entry has no reference parameter fast entry
                bool approach_b = isApproachBEligible(uvb, callee_ir, caller_pgm,
                    capture_locals.empty() && !static_method && !call_ref_target ? &ref_fast_entry : nullptr);
                // a static method is collected only for its fast entry, which a call takes when its arguments need no
                // binding; its body must also run in its class's context (qore#5697).
                // approach_b implies the callee's Program is the caller's (qore#8246), and a static method is taken
                // only in the root's Program, so its fast entry is never called across Programs
                if (static_method && !(approach_b && isStaticMethodFastEntryBodyEligible(uvb, root_pgm)
                        && (!instance_method || isInstanceMethodFastEntryIrEligible(uvb, callee_ir)))) {
                    continue;
                }
                // the target of a reference only for its fast entry too (qore#5725)
                if (call_ref_target && !approach_b) {
                    continue;
                }
                unsigned num_params = uvb->getUserSignature()->numParams();

                seen_idx[variant] = callees.size();
                callees.push_back(QoreJIT::BatchCallee{
                    callee_ir,
                    uvb->getDeoptCounterPtr(),
                    variant,
                    uvb->pgm,
                    approach_b,
                    num_params,
                    batch_only,
                    std::move(capture_locals),
                    ref_fast_entry
                });
                seen_undo.undo = false;
                if (collect_transitive && worklist.size() <= MAX_TRANSITIVE_BATCH_CALLEES) {
                    worklist.push_back({callee_ir, uvb->pgm});
                }
            }
        }
    }

    return callees;
}

// documented in Function.h
bool UserVariantBase::retryJITCompilationSplit(size_t instructions) const {
    // released for a split once at most: the compile of a variant released for a split is the split's, which does not
    // report the LLVM budget (only the compile of a whole function does), or the variant fails before its compile
    // (attemptJITCompilation()), so a variant marked so never comes back here
    assert(!jit_split_next.load(std::memory_order_acquire));
    if (!statements || jit_split_next.load(std::memory_order_acquire) || !QoreJIT::getSplitMinIRInstructions()) {
        return false;
    }
    const size_t split_max = static_cast<size_t>(QoreJIT::getMaxSplitIRInstructions());
    if (split_max && instructions > split_max) {
        return false;
    }
    // the flag before the release of the claim: the thread whose compare-exchange takes the claim next sees it.  The
    // claim is released only if this compile still holds it: a function that the batch of another function promoted
    // meanwhile (state 2, registerPrecompiledFunction()) is not released, and its flag is taken back
    jit_split_next.store(true, std::memory_order_release);
    int expected = 1;
    if (!jit_compile_state.compare_exchange_strong(expected, 0, std::memory_order_acq_rel)) {
        jit_split_next.store(false, std::memory_order_release);
        return false;
    }
    return true;
}

void UserVariantBase::releaseJITClaim() const {
    // only if this thread still holds the claim: another function's batch can have promoted this one meanwhile (state
    // 2, registerPrecompiledFunction()), which must stay so (as in retryJITCompilationSplit())
    int expected = 1;
    jit_compile_state.compare_exchange_strong(expected, 0, std::memory_order_acq_rel);
}

void UserVariantBase::attemptJITCompilation() const {
    // One acquire load for the whole function: the published body never changes.
    QoreIRFunction* published = cached_ir.load(std::memory_order_acquire);
    assert(published);
    QoreIRFunction* ir = published;
    if (ir->native_throw_body) {
        ir = ir->native_throw_body.get();
    }

    // only the code of a Program that runs in JIT or tiered mode is compiled to native code: --exec-mode=ir executes
    // code with the IR interpreter only, whatever its execution count or the hot loops the interpreter detects, and
    // the code of a Program in AST mode runs as IR only when the IR interpreter of another Program runs it inline (a
    // method of a class imported by a child Program in IR mode, qore#8273), which does not make it native code
    // either.  Every native promotion of a function goes through this function, except the batch compilation of a
    // caller's callees, which collectBatchCallees() checks the same way.
    if (!qore_program_compiles_native_code(pgm)) {
        return;
    }

    // the copies that the split and the batch lower are not lowered again by each promotion while a lowering
    // of the variant is deferred in the thread (see irLoweringDeferred(), qore#9787)
    if (irLoweringDeferred()) {
        return;
    }

    // Atomically claim JIT compilation (CAS 0→1).
    // This is the single point of guard — callers should NOT do their own CAS.
    int expected = 0;
    if (!jit_compile_state.compare_exchange_strong(expected, 1)) {
        return;  // Already enqueued or completed
    }

    // a split whose lowering stopped for lack of stack is lowered again only by a call with enough more stack (see
    // below, qore#8033); a call with less releases the claim at once.  Checked with the claim held, so that the
    // budget read is the one that the last stopped lowering stored before it released the claim
    if (size_t split_retry = jit_split_retry_budget.load(std::memory_order_relaxed);
            split_retry && irLoweringStackBlocked(split_retry)) {
        releaseJITClaim();
        return;
    }

    // Keep an oversized function on the fully functional IR tier rather than enqueueing native
    // compilation work that costs far more than it returns; see QoreJIT::getMaxJITIRInstructions().
    const size_t jit_ir_budget = static_cast<size_t>(QoreJIT::getMaxJITIRInstructions());
    const size_t instruction_count = ir->getInstructionCount();

    // a large function is compiled alone, split into bounded functions (qore#6379): its private copy of the IR, which
    // the split transforms, is lowered here, as the private IR of a batch is; the budgets apply to the functions of
    // the split when it is compiled (QoreJIT::compileFunctionInternal()).  By default the functions that the budgets
    // below keep on the IR tier are split: those over the IR budget, and those over the handler budget (qore#6104)
    std::shared_ptr<QoreIRFunction> split_ir;
    // true if a request pending for the thread stopped the lowering of the split's copy (qore#8321)
    bool split_stopped = false;
    // released for a split by a compile over QORE_JIT_MAX_LLVM_INSTRUCTIONS (retryJITCompilationSplit(), qore#7994): the
    // flag was set before the claim was released, so the compare-exchange above sees it
    const bool split_next = jit_split_next.load(std::memory_order_acquire);
    bool split_over_llvm_est = false;
    if (statements && (split_next || jit_split_candidate(*ir, &split_over_llvm_est))) {
        // without loop-invariant code motion, which hoists values that a region cannot take in, as for the
        // candidates of the outlining of qcc; lowered as the body that native code is compiled from (ir is the
        // native body of a function with a throw-dismissal fallthrough), so that the copy has no native body of its
        // own, which QoreJIT::compileFunctionInternal() would compile instead of the split copy
        const size_t split_budget = q_thread_ir_lowering_stack_budget();
        bool split_stack_limited = false;
        split_ir.reset(lowerIRFunction(ir->getDisplayName().c_str(), ir->name, nullptr, nullptr, false, false,
            /*native_throw_terminates=*/ir->native_throw_terminates, /*enable_licm=*/false, &split_stack_limited,
            &split_stopped));
        assert(!split_ir || !split_ir->native_throw_body);
        if (!split_ir && split_stack_limited) {
            // the lowering of the split stopped for lack of stack (qore#8033): this is not a failure of the function,
            // whose split is lowered again by a later call with enough more stack (as its IR lowering is, see
            // lowerIR()); the claim is released with jit_split_next unchanged, so that call splits it
            jit_split_retry_budget.store(qore_ir_lowering_retry_budget(split_budget), std::memory_order_relaxed);
            releaseJITClaim();
            return;
        }
        if (split_ir) {
            // the split was lowered: a compile of it that is cancelled later is not blocked by an earlier stop
            jit_split_retry_budget.store(0, std::memory_order_relaxed);
        }
        if (split_ir) {
            // the body locals that the wrapper of the native code instantiates: those of the published IR's list,
            // whose body is the one that the calls of the native code read (see evalTiered()), not the native body's
            // (qore#7994)
            split_ir->jit_wrapper_body_locals = published->ast_visible_body_locals;
            // A copy with no outlineable region is compiled whole.
            qore_jit_bind_native_locals(*split_ir, *published);
        }
    }
    if (split_stopped) {
        // a request pending for the thread stopped the lowering of the copy: the claim is released, and a later
        // promotion tries again (qore#8321)
        releaseJITClaim();
        return;
    }
    if (split_next && !split_ir) {
        // the function was released for a split, which cannot be lowered: it is not compiled whole again
        jit_compile_failed.store(true, std::memory_order_release);
        jit_compile_state.store(2, std::memory_order_release);
        return;
    }
    if (split_ir) {
        const AbstractQoreFunctionVariant* split_variant = dynamic_cast<const AbstractQoreFunctionVariant*>(this);
        if (!split_variant) {
            jit_compile_state.store(2, std::memory_order_release);
            jit_compile_failed.store(true, std::memory_order_release);
            return;
        }
        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[BG-JIT] splitting '%s' (%zu IR instructions%s)\n", ir->name.c_str(), instruction_count,
                split_next ? "; over the LLVM budget whole"
                    : (split_over_llvm_est ? "; estimated over the LLVM budget" : ""));
        }
        QoreJIT::instance().enqueueBgCompile(split_variant, ir, getDeoptCounterPtr(), nullptr, std::move(split_ir),
            std::function<void()>(), true);
        return;
    }

    if (jit_ir_budget && instruction_count > jit_ir_budget) {
        // Mark the decision complete so OSR and invocation thresholds cannot repeatedly resubmit
        // the same oversized function.
        jit_compile_failed.store(true, std::memory_order_release);
        jit_compile_state.store(2, std::memory_order_release);
        if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
            qore_stderr_printf("[BG-JIT] skipped native promotion of '%s' (compilation budget exceeded; "
                "%zu IR instructions; limit %zu)\n", ir->name.c_str(), instruction_count,
                jit_ir_budget);
        }
        return;
    }

    // the same for a function whose handlers and locals make its native code expensive to compile (qore#6104)
    const size_t jit_handler_budget = static_cast<size_t>(QoreJIT::getMaxJITHandlerCost());
    if (jit_handler_budget) {
        const size_t handler_cost = ir->getHandlerCostEstimate();
        if (handler_cost > jit_handler_budget) {
            jit_compile_failed.store(true, std::memory_order_release);
            jit_compile_state.store(2, std::memory_order_release);
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] skipped native promotion of '%s' (handler budget exceeded; about %zu "
                    "instructions; limit %zu)\n", ir->name.c_str(), handler_cost, jit_handler_budget);
            }
            return;
        }
    }

    // Enqueue for background JIT compilation instead of compiling synchronously.
    // This allows I/O threads and other critical threads to continue executing IR code
    // while the background thread performs expensive LLVM compilation.
    //
    // The function stays at IR tier until background compilation finishes and promotes it.
    // To avoid deadlocks when JIT is triggered from synchronized functions, we use
    // background compilation which doesn't hold any Qore mutexes during the lengthy
    // LLVM phases.

    const AbstractQoreFunctionVariant* self_variant = dynamic_cast<const AbstractQoreFunctionVariant*>(this);
    if (!self_variant) {
        jit_compile_state.store(2, std::memory_order_release);
        jit_compile_failed.store(true, std::memory_order_release);
        return;
    }

    void* deopt_ptr = getDeoptCounterPtr();

    // Collect direct callees that have cached IR for batch compilation; their Programs are held until the batch is
    // queued (see QoreProgramCodeHolds)
    QoreProgramCodeHolds callee_pgms(&ir->name);
    const unsigned found_count = qore_get_cancel_found_count();
    auto callees = collectBatchCallees(*ir, pgm, callee_pgms);
    if (qore_get_cancel_found_count() != found_count) {
        // not all of the callees were found: native code made without them would be final, so nothing is queued, the
        // claim is released, and a later promotion tries again (see irLoweringDeferred(), qore#9787)
        ir_lower_stopped.store(true, std::memory_order_relaxed);
        releaseJITClaim();
        return;
    }
    std::function<void()> callees_queued = [&callee_pgms]() { callee_pgms.release(); };

    // A small root can still produce an oversized LLVM module when many direct callees are folded
    // into its batch.  In that case compile only the root, leaving its callees behind the normal
    // runtime-call boundary; the root still reaches the JIT tier.
    if (jit_ir_budget && !callees.empty()) {
        size_t batch_instruction_count = instruction_count;
        for (const auto& callee : callees) {
            batch_instruction_count += callee.ir_func->getInstructionCount();
        }
        if (batch_instruction_count > jit_ir_budget) {
            if (QORE_ENV_IS_SET("QORE_JIT_TIMING")) {
                qore_stderr_printf("[BG-JIT] disabled oversized batch for '%s' (compilation budget exceeded; "
                    "%zu IR instructions; limit %zu)\n", ir->name.c_str(), batch_instruction_count,
                    jit_ir_budget);
            }
            callees.clear();
        }
    }

    if (!callees.empty()) {
        std::shared_ptr<QoreIRFunction> compile_ir;
        if (statements && !QORE_ENV_IS_SET("QORE_DISABLE_JIT_INTERPROCEDURAL_REWRITES")) {
            bool compile_stopped = false;
            compile_ir.reset(lowerIRFunction(
                ir->getDisplayName().c_str(), ir->name,
                nullptr, nullptr, false, false, true, true, &compile_stopped, &compile_stopped));
            if (compile_ir) {
                qore_jit_bind_native_locals(*compile_ir, *published);
            }
            if (compile_stopped) {
                // the body that the batch is compiled from was not lowered to its end, or one of its passes did not run
                // to its end: nothing is queued, the claim is released, and a later promotion tries again (qore#8321,
                // qore#9787)
                releaseJITClaim();
                return;
            }
        }
        if (QORE_ENV_IS_SET("QORE_BATCH_DEBUG")) {
            printd(5, "BATCH: '%s' enqueued with %d callees:",
                ir->name.c_str(), (int)callees.size());
            for ([[maybe_unused]] const auto& c : callees) {
                printd(5, " %s%s", c.ir_func->name.c_str(),
                    c.approach_b_eligible ? "(B)" : "");
            }
            printd(5, "\n");
        }
        printd(3, "UserVariantBase::attemptJITCompilation() '%s' batch enqueued with %d callees\n",
            ir->name.c_str(), (int)callees.size());
        QoreJIT::instance().enqueueBgCompile(self_variant, ir,
            deopt_ptr, &callees, std::move(compile_ir), callees_queued);
    } else {
        // No eligible callees: single-function background compilation
        // the root's own Program was held for its callees, which are not compiled with it
        callee_pgms.release();
        QoreJIT::instance().enqueueBgCompile(self_variant, ir, deopt_ptr);
    }

    printd(3, "UserVariantBase::attemptJITCompilation() '%s' enqueued for background compilation\n",
        ir->name.c_str());
}

void UserVariantBase::eagerlyCompileForExecMode(const char* name, qore_exec_mode_t exec_mode) const {
    // Eagerly compile to IR when --exec-mode=ir, --exec-mode=jit, or --exec-mode=tiered
    // This respects the user's explicit request to execute in a specific mode
    // rather than using the threshold-based promotion mechanism

    if (exec_mode != QEM_IR && exec_mode != QEM_JIT && exec_mode != QEM_TIERED) {
        return;
    }

    // Attempt IR lowering (bypasses threshold check via ir_lower_once).
    // raise_on_failure=true: the user explicitly requested IR/JIT/tiered
    // execution, so any IR lowering gap must surface as a parse error
    // rather than silently falling back to AST.
    lowerIR(name, /*raise_on_failure=*/true);

    // For JIT mode, set IR tier so function executes immediately, then enqueue
    // for background JIT compilation. This avoids blocking startup while LLVM
    // compiles each function synchronously (~23ms each).
    // Start every eagerly-lowered function at the IR tier so it runs as IR (not
    // AST) from the first call.  IR lowering above is cheap (no LLVM); the
    // expensive LLVM/native compilation is NOT done here.  Instead, JIT/tiered
    // functions are promoted to native ON DEMAND — when first called (jit) or
    // once hot (tiered) — via the execution-count threshold (recordFastCallExecution
    // / evalTiered).  Eagerly compiling every function to native at parse-commit
    // floods the background compile queue and stalls program teardown (which
    // drains that queue), so it is intentionally avoided.
    if ((exec_mode == QEM_JIT || exec_mode == QEM_TIERED || exec_mode == QEM_IR) && getCachedIR()) {
        current_tier.store(TIER_IR, std::memory_order_release);
        printd(3, "UserVariantBase::eagerlyCompileForExecMode() '%s' eager IR lowering complete "
            "(native compilation deferred to on-demand promotion)\n", name);
    }
}

void UserVariantBase::attemptJITRecompilation() const {
    // One acquire load for the whole function: the published body never changes.
    QoreIRFunction* ir = cached_ir.load(std::memory_order_acquire);
    assert(ir);

    // Try to acquire the compile lock non-blocking
    if (!QoreJIT::instance().tryAcquireCompileLock()) {
        // Reset state to allow retry later
        jit_recompile_state.store(0, std::memory_order_release);
        return;
    }
    // released on every path, also when the compile throws (qore#5772: the lock holder is marked while it holds it);
    // a compile that throws is recorded as failed, as one that returns an error is
    struct CompileLockRelease {
        std::atomic<int>& state;
        bool held = true;
        void release() {
            if (held) {
                held = false;
                QoreJIT::instance().releaseCompileLock();
            }
        }
        ~CompileLockRelease() {
            if (held) {
                release();
                state.store(2, std::memory_order_release);
            }
        }
    } compile_lock_release{jit_recompile_state};

    // Demote to IR tier while recompiling
    cached_jit_fn.store(nullptr, std::memory_order_release);
    current_tier.store(TIER_IR, std::memory_order_release);

    // Reset deopt counter before recompilation
    deopt_count.store(0, std::memory_order_relaxed);

    // Compile under a versioned symbol so LLVM ORC creates a new symbol (the old one stays in memory).  The name is
    // given to the compiler rather than set in the IR function, which is published and read by other threads
    // without a lock, for example when they collect batch callees (collectBatchCallees()).
    const std::string orig_name = ir->name;
    const std::string lookup_name = orig_name + "_reopt";

    // Recompile with the accumulated type profiles and deopt tracking
    std::string error;
    if (!QoreJIT::instance().compileFunctionLocked(*ir, error,
            const_cast<void*>(static_cast<const void*>(&deopt_count)), &lookup_name)) {
        compile_lock_release.release();
        jit_recompile_state.store(2, std::memory_order_release);
        printd(2, "UserVariantBase::attemptJITRecompilation() '%s' failed: %s\n",
            orig_name.c_str(), error.c_str());
        return;
    }
    JitFunctionPtr fn = QoreJIT::instance().lookupFunction(lookup_name);
    compile_lock_release.release();
    if (!fn) {
        jit_recompile_state.store(2, std::memory_order_release);
        printd(2, "UserVariantBase::attemptJITRecompilation() '%s' lookup failed\n",
            orig_name.c_str());
        return;
    }
    cached_jit_fn.store(fn, std::memory_order_release);
    jit_recompile_state.store(2, std::memory_order_relaxed);
    current_tier.store(TIER_JIT, std::memory_order_release);
    printd(2, "UserVariantBase::attemptJITRecompilation() '%s' recompiled with profiled guards\n",
        orig_name.c_str());
}

//! Returns true if the receiver type is an instantiation of a generic hashdecl (hash<HD<string>> of HD<X>)
static QORE_INTERN_NOINLINE bool qore_is_generic_hashdecl_receiver(const QoreTypeInfo* receiver_type_info) {
    const TypedHashDecl* hd = QoreTypeInfo::getUniqueReturnHashDecl(receiver_type_info);
    return hd && typed_hash_decl_private::get(*hd)->getParameterizedBase();
}

// Keep this predicate inline across evaluator specializations.
/** @param generic_hashdecl_code true for a closure parsed in a member default of a generic hashdecl, which runs with
    an instantiation of the hashdecl as the receiver (qore#6240, qore#6269); its types are substituted with the
    receiver's type arguments as for a method of a generic class.  Other code is not specialized for such a receiver:
    it is current also while a function that the closure or the member default calls runs
*/
static QORE_INTERN_ALWAYS_INLINE bool qore_has_generic_specialization_context(const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_instantiation, bool generic_hashdecl_code) {
    return (receiver_type_info && QoreTypeInfo::getParameterizedClassType(receiver_type_info))
        || (type_param_instantiation && !type_param_instantiation->empty())
        || (generic_hashdecl_code && receiver_type_info && qore_is_generic_hashdecl_receiver(receiver_type_info));
}

QoreGenericSpecializationKey::QoreGenericSpecializationKey(const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_instantiation)
        : receiver(receiver_type_info), receiver_serial(qore_get_type_identity_serial(receiver_type_info)) {
    if (type_param_instantiation && !type_param_instantiation->empty()) {
        owner = type_param_instantiation->owner;
        type_args.reserve(type_param_instantiation->type_args.size());
        for (const QoreTypeInfo* ti : type_param_instantiation->type_args) {
            type_args.emplace_back(ti, qore_get_type_identity_serial(ti));
        }
    }
}

std::string qore_make_generic_specialization_dispatch_key(
        const QoreTypeInfo* receiver_type_info,
        const QoreTypeParamInstantiation* type_param_instantiation) {
    std::string key;
    if (receiver_type_info) {
        key += "R:";
        key += QoreTypeInfo::getPath(receiver_type_info);
    }
    if (type_param_instantiation && !type_param_instantiation->empty()) {
        key += "|M:<";
        for (size_t i = 0, e = type_param_instantiation->type_args.size(); i < e; ++i) {
            if (i && !(i % 100)
                    && qore_check_cancel(nullptr,
                        "generic specialization dispatch-key construction")) {
                return std::string();
            }
            if (i) {
                key += ",";
            }
            key += QoreTypeInfo::getPath(type_param_instantiation->type_args[i]);
        }
        key += ">";
    }
    return key;
}

QoreSpecializedIRRef UserVariantBase::getOrCreateSpecializedIR(const char* name,
        const QoreTypeInfo* receiver_type_info, const QoreTypeParamInstantiation* type_param_instantiation,
        bool raise_on_failure, bool* stopped) const {
    if (!statements || !qore_has_generic_specialization_context(receiver_type_info, type_param_instantiation,
            generic_hashdecl_code)) {
        return QoreSpecializedIRRef();
    }

    // the call's types are live; the cache is searched with them as they are, without making a key
    const QoreGenericSpecializationView view(receiver_type_info, type_param_instantiation);
    {
        std::lock_guard<std::mutex> lock(specializedIRMutex());
        auto it = specialized_ir_cache.find(view);
        if (it != specialized_ir_cache.end()) {
            return it->second;
        }
    }
    // a specialization is not lowered by each call while a lowering of the variant is deferred in the thread (see
    // irLoweringDeferred(), qore#9787)
    if (irLoweringDeferred()) {
        if (stopped) {
            *stopped = true;
        }
        return QoreSpecializedIRRef();
    }

    static std::atomic<uint64_t> specialization_counter{0};
    std::string unique_name = std::string(name ? name : "<fn>") + "@spec"
        + std::to_string(reinterpret_cast<uintptr_t>(this))
        + "_" + std::to_string(specialization_counter.fetch_add(1));
    const unsigned refusals = qore_get_type_refusals();
    // a lowering that was not made to its end, also for lack of stack, is no fallback of the call (qore#9787)
    std::unique_ptr<QoreIRFunction> ir(lowerIRFunction(name, unique_name, receiver_type_info,
        type_param_instantiation, false, raise_on_failure, false, true, stopped, stopped));
    // the call runs in the AST interpreter, which raises the exception where the code uses a type that was refused
    if (!ir || refusals != qore_get_type_refusals()) {
        return QoreSpecializedIRRef();
    }
    QoreGenericSpecializationKey key(receiver_type_info, type_param_instantiation);
    std::vector<const QoreTypeInfo*> key_types;
    key_types.reserve(key.type_args.size() + 1);
    key_types.push_back(key.receiver);
    for (const auto& i : key.type_args) {
        key_types.push_back(i.first);
    }
    // counted while it lives, for the debug checks of the cache eviction (issue #5765)
    qore_live_generic_specializations.fetch_add(1, std::memory_order_relaxed);
    QoreSpecializedIR* entry = new QoreSpecializedIR(ir.get());
    // the native code compiled from the specialization is its own, and is removed when it is freed (qore#5772)
    ir->jit_owner = entry;
    if (ir->native_throw_body) {
        ir->native_throw_body->jit_owner = entry;
    }
    ir.release();
    QoreSpecializedIRRef rv(entry);
    // a thread that runs a background helper of the specialization takes a reference to it
    {
        std::unordered_set<const QoreIRFunction*> visited_handlers;
        auto mark = [entry](QoreIRFunction& helper) {
            helper.specialization_owner = entry;
        };
        qore_mark_background_helpers(*rv.get(), mark, visited_handlers);
        if (rv.get()->native_throw_body) {
            qore_mark_background_helpers(*rv.get()->native_throw_body, mark, visited_handlers);
        }
    }
    SpecializedIRCache* registration;
    {
        std::lock_guard<std::mutex> lock(specializedIRMutex());
        if (!specialized_ir_registration) {
            specialized_ir_registration.reset(new SpecializedIRCache(*this));
        }
        registration = specialized_ir_registration.get();
    }
    // if another thread published the specialization first, its IR is kept and this one is freed after the locks are
    // released
    QoreSpecializedIRRef loser;
    // issue #5765: the entry is added with the registry locked, so it is removed when one of its types is destroyed
    qore_generic_cache_insert(registration, key_types, [&] () {
        std::lock_guard<std::mutex> lock(specializedIRMutex());
        auto it = specialized_ir_cache.emplace(std::move(key), rv).first;
        if (it->second.get() != rv.get()) {
            loser = std::move(rv);
            rv = QoreSpecializedIRRef(it->second);
        }
    });
    return rv;
}

bool UserVariantBase::SpecializedIRCache::evictDeadTypes(const std::set<const QoreTypeInfo*>& dead,
        qore_generic_cache_release_list_t& release) {
    bool complete = true;
    std::lock_guard<std::mutex> lock(v.specializedIRMutex());
    for (auto i = v.specialized_ir_cache.begin(), e = v.specialized_ir_cache.end(); i != e;) {
        bool is_dead = dead.count(i->first.receiver);
        for (auto ti = i->first.type_args.begin(), te = i->first.type_args.end(); !is_dead && ti != te; ++ti) {
            is_dead = dead.count(ti->first);
        }
        if (is_dead) {
            // a running call holds its own reference; the IR is freed when the last one is released
            if (!release.add(i->second.getEntry(), [] (void* p) {
                    qore_release_specialized_ir(static_cast<QoreSpecializedIR*>(p));
                })) {
                complete = false;
                ++i;
                continue;
            }
            i->second.release();
            i = v.specialized_ir_cache.erase(i);
        } else {
            ++i;
        }
    }
    return complete;
}

QORE_INTERN_ALWAYS_INLINE void QoreConstructorCompletion::capture(ExceptionSink* xsink) const {
    const qore_es_private* es = qore_es_private::get(*xsink);
    completed = !es->isPending();
}

//! returns the declared return type of a tiered call's body, or nullptr if it has no type to check
static const QoreTypeInfo* qore_tiered_return_type(const UserSignature& signature) {
    const QoreTypeInfo* rt = signature.needsTypeParameterSubstitution()
        ? qore_substitute_type_params_if_needed(signature.getReturnTypeInfo())
        : signature.getReturnTypeInfo();
    return rt && QoreTypeInfo::hasType(rt) ? rt : nullptr;
}

//! checks the value that the body of a tiered call (native or in the IR interpreter) returned against its declared
//! return type, as ReturnStatement::execImpl() checks it, unless an exception is pending or the body returned no value
/** Called with the function's runtime location, before the caller's is restored and before the body's locals are
    released, as the AST interpreter checks the value in the return statement: the exception has the location of the
    return in the function (qore#7762).  A body that returned no value is checked by
    qore_check_tiered_missing_return() once its locals have been released, as the AST interpreter checks it
*/
static void qore_check_tiered_return_value(const UserSignature& signature, QoreValue& val, ExceptionSink* xsink) {
    if (*xsink || val.isNothing()) {
        return;
    }
    if (const QoreTypeInfo* rt = qore_tiered_return_type(signature)) {
        QoreTypeInfo::acceptAssignment(rt, "<return statement>", val, xsink);
    }
}

//! checks a body of a tiered call that returned no value against its declared return type (a missing return
//! statement), as the AST interpreter checks it after the body has ended and its locals have been released, unless an
//! exception is pending; the exception has the location of the function's declaration
static void qore_check_tiered_missing_return(const UserSignature& signature, QoreValue& val, ExceptionSink* xsink) {
    if (*xsink || !val.isNothing()) {
        return;
    }
    if (const QoreTypeInfo* rt = qore_tiered_return_type(signature)) {
        QoreTypeInfo::acceptAssignment(rt, "<block return>", val, xsink, nullptr);
        if (*xsink) {
            qore_exception_sink_ops(xsink).overrideLocation(*signature.getParseLocation());
            xsink->appendLastDescription(": block missing return statement");
        }
    }
}

//! Exits the gate of a synchronized variant that a call entered (qore#8470)
/** The call exits the gate with exit() where it ends its body; when the call leaves the scope with an exception
    before that, the destructor exits it, so that the gate is never left held by the thread
*/
class QoreSynchronizedGateExitHelper {
public:
    //! \a gate: the gate that the call entered, or nullptr if the variant is not synchronized
    DLLLOCAL explicit QoreSynchronizedGateExitHelper(VRMutex* gate) : gate(gate) {
    }

    DLLLOCAL ~QoreSynchronizedGateExitHelper() {
        if (gate) {
            gate->exit();
        }
    }

    //! exits the gate, if the call entered it
    DLLLOCAL void exit() {
        if (gate) {
            gate->exit();
            gate = nullptr;
        }
    }

    QoreSynchronizedGateExitHelper(const QoreSynchronizedGateExitHelper&) = delete;
    QoreSynchronizedGateExitHelper& operator=(const QoreSynchronizedGateExitHelper&) = delete;

private:
    VRMutex* gate;
};

//! Raises MEMORY-ALLOCATION-ERROR for the argv variable of a call that cannot be instantiated and uninstantiates the
//! call's self if \a selfid is not null (qore#8470)
static QORE_INTERN_NOINLINE QORE_INTERN_COLD void qore_unwind_call_argv(const LocalVar* selfid, ExceptionSink* xsink) {
    qore_raise_allocation_failure(xsink, "the instantiation of $argv");
    if (selfid) {
        selfid->uninstantiateSelf();
    }
}

//! Instantiates the argv variable of a call, after the call's self if \a selfid is not null, all or none
/** If argv cannot be instantiated (std::bad_alloc), it has released the list and is not on the stack
    (LocalVar::instantiate()): self is uninstantiated and MEMORY-ALLOCATION-ERROR is raised in the call's frame, so
    that the call returns as when its parameters cannot be bound, and the exception does not leave through the C++
    frames of its callers (qore#8470)

    @return 0 if argv was instantiated, -1 if not
*/
static QORE_INTERN_ALWAYS_INLINE int qore_instantiate_call_argv(LocalVar* argvid, QoreListNode* argv,
        const LocalVar* selfid, ExceptionSink* xsink) {
    try {
        argvid->instantiate(argv);
    } catch (const std::bad_alloc&) {
        qore_unwind_call_argv(selfid, xsink);
        return -1;
    }
    return 0;
}

template <typename Completion>
QORE_INTERN_NOINLINE QoreValue UserVariantBase::evalSpecializedIR(const char* name, const QoreIRFunction* ir,
        ReferenceHolder<QoreListNode>& argv, QoreObject* self, ExceptionSink* xsink,
        bool caller_has_frame_boundary, Completion completion) const {
    if constexpr (Completion::constructor) {
        // Constructor wrappers already instantiated self for base-argument evaluation. The body must neither
        // instantiate it again nor carry a dynamic receiver through its ordinary-call cleanup paths.
        assert(!self);
        self = nullptr;
    }

    ThreadFrameBoundaryHelper tfbh(!caller_has_frame_boundary);

    const LocalVar* instantiated_selfid = nullptr;
    if (self && signature.selfid) {
        // MEMORY-ALLOCATION-ERROR if it cannot be instantiated; the call does not run (qore#8470)
        if (signature.selfid->instantiateSelf(self, xsink)) {
            return QoreValue();
        }
        instantiated_selfid = signature.selfid;
    }

    assert(signature.argvid);
    if (qore_instantiate_call_argv(signature.argvid, argv ? argv->listRefSelf() : nullptr, instantiated_selfid,
            xsink)) {
        return QoreValue();
    }

    QoreValue val{};
    {
        ArgvContextHelper argv_helper(argv.release(), xsink);

        if (!gate || (gate->enter(xsink) >= 0)) {
            QoreSynchronizedGateExitHelper gate_exit(gate);
            // the options of the call, for its runtime options and location
            QoreParseOptions call_po = getParseOptions(qore_program_private::getParseOptions(*pgm));
            // all or none: if one cannot be instantiated, the body does not run (qore#8470)
            if (qore_instantiate_local_list<QoreLocalListSkip::ClosureUse>(ir->ast_visible_body_locals, xsink)) {
                const AbstractStatement* old_stmt;
                const QoreProgramLocation* old_loc;
                QoreParseOptions old_po;
                enter_compiled_body_options(xsink, call_po, old_stmt, old_loc, old_po);

                QoreValue ir_return_value;
                bool ok = false;
                qore_exec_mode_t exec_mode = pgm->getExecMode();
                // in tiered mode, the specialization is promoted to the JIT tier when it is hot, as evalTiered()
                // promotes the variant: on reaching the JIT threshold or when the IR interpreter detects a hot loop
                // (OSR)
                bool use_jit = exec_mode == QEM_JIT;
                if (exec_mode == QEM_TIERED) {
                    uint64_t count = ir->specialization_exec_count.fetch_add(1, std::memory_order_relaxed) + 1;
                    use_jit = count >= QoreJIT::getJITThreshold()
                        || ir->osr_jit_requested.exchange(false, std::memory_order_relaxed);
                }
                if (use_jit) {
                    std::string error;
                    ok = QoreJIT::instance().executeWithFallback(*ir, ir_return_value, xsink, error, pgm,
                        ir->cached_pre_instantiated);
                    // the check is also taken while a debugger has native frames to report, whose returns make their
                    // exit events here (issue #6602)
                    if (!*xsink && qore_jit_deopt_requested()) {
                        bool deopt = qore_jit_take_guard_deopt();
                        if (deopt) {
                            ok = QoreIRInterpreter::execute(*ir, ir_return_value, xsink, nullptr, nullptr, nullptr,
                                ir->cached_pre_instantiated, (!self && signature.selfid) ? signature.selfid : nullptr,
                                statements, pgm);
                        }
                        qore_jit_debug_frame_return(this, ir_return_value, deopt, xsink);
                    }
                } else {
                    ok = QoreIRInterpreter::execute(*ir, ir_return_value, xsink, nullptr, nullptr, nullptr,
                        ir->cached_pre_instantiated, (!self && signature.selfid) ? signature.selfid : nullptr,
                        statements, pgm);
                }

                if (ok && !*xsink) {
                    val = ir_return_value;
                } else if (*xsink) {
                    // a return that an exception raised after it (by the destructor of a local) leaves the value it
                    // returns to the caller, which releases it after the locals (#6029) and after the extra arguments
                    // ($argv, released below), as the AST interpreter and native code release it (qore#6052)
                    val = ir_return_value;
                } else {
                    if (QORE_ENV_IS_SET("QORE_IR_TRACE_SILENT_FAIL")) {
                        QoreIRInterpreter::dumpLastSilentFail(name ? name : "<fn>");
                    }
                    if (pgm) {
                        pgm->recordIRFallback("specialized execution: runtime failure");
                    }
                    xsink->raiseException("IR-EXECUTION-ERROR",
                        "specialized IR execution of '%s' failed without raising an exception; "
                        "this is a bug in the IR interpreter (silent AST fallback disabled)",
                        name ? name : "<fn>");
                }

                // the value is checked against the declared return type with the function's runtime location, before
                // it is restored: the exception has the location of the return in the function, as in the AST
                // interpreter (qore#7762)
                qore_check_tiered_return_value(signature, val, xsink);

                swap_runtime_statement_location(xsink, old_stmt, old_loc, old_po, old_stmt, old_loc, old_po);

                for (int i = static_cast<int>(ir->ast_visible_body_locals.size()) - 1; i >= 0; --i) {
                    if (!ir->ast_visible_body_locals[i]->closureUse()) {
                        ir->ast_visible_body_locals[i]->uninstantiate(xsink);
                    }
                }
            }

            gate_exit.exit();
            completion.capture(xsink);
        }
    }

    signature.argvid->uninstantiate(xsink);
    if (self && signature.selfid) {
        signature.selfid->uninstantiateSelf();
    }

    qore_check_tiered_missing_return(signature, val, xsink);
    return val;
}

int UserVariantBase::dbgGateCount() const {
    return gate ? gate->get_count() : -1;
}

void UserVariantBase::recordFastCallExecution() const {
    // The fast-call runtime path (qore_rt_call_fast) is used by IR-interpreted
    // and JIT-native callers and does NOT go through evalTiered(), so a function
    // reached only as a callee never accrues exec_count there and would never be
    // promoted by the threshold mechanism.  Mirror evalTiered()'s IR-tier
    // promotion tail here so hot tiered-mode functions still reach the JIT tier.
    // the code of a Program in IR or AST mode is never compiled to native code (see attemptJITCompilation()), so its
    // calls, which include every call that the IR interpreter runs inline, are not counted
    if (!qore_program_compiles_native_code(pgm)) {
        return;
    }
    QoreIRFunction* ir = cached_ir.load(std::memory_order_acquire);
    if (jit_compile_failed.load(std::memory_order_acquire) || !ir) {
        return;
    }
    // Already native — nothing to promote.
    if (current_tier.load(std::memory_order_acquire) == TIER_JIT
            && (cached_jit_fn.load(std::memory_order_acquire) || cached_aot_fn)) {
        return;
    }
    uint64_t count = exec_count.fetch_add(1, std::memory_order_relaxed) + 1;
    // On-demand promotion: explicit --exec-mode=jit promotes on the first call
    // (threshold 1); tiered mode promotes once the function is hot.
    uint64_t threshold = (pgm && pgm->getExecMode() == QEM_JIT) ? 1 : QoreJIT::getJITThreshold();
    // claimed by one thread only: exchange() reports the request to just the thread that clears it
    if (ir->osr_jit_requested.exchange(false, std::memory_order_relaxed)) {
        attemptJITCompilation();
    } else if (count >= threshold) {
        attemptJITCompilation();
    }
}

bool UserVariantBase::fastCallPromotesBeforeRun() const {
    // the conditions of recordFastCallExecution(), without counting the call, and of attemptJITCompilation()'s claim
    // of the compilation: a compilation that was claimed already (queued, running, refused or done) is not started by
    // the call.  A compilation that the call starts is taken as made before the body runs, as with
    // QORE_JIT_SYNC_COMPILE, which makes it so; a background compilation may also finish first
    if (pgm && pgm->getExecMode() == QEM_IR) {
        return false;
    }
    QoreIRFunction* ir = cached_ir.load(std::memory_order_acquire);
    if (jit_compile_failed.load(std::memory_order_acquire) || !ir
            || jit_compile_state.load(std::memory_order_acquire) != 0) {
        return false;
    }
    if (current_tier.load(std::memory_order_acquire) == TIER_JIT
            && (cached_jit_fn.load(std::memory_order_acquire) || cached_aot_fn)) {
        return false;
    }
    if (ir->osr_jit_requested.load(std::memory_order_relaxed)) {
        return true;
    }
    uint64_t threshold = (pgm && pgm->getExecMode() == QEM_JIT) ? 1 : QoreJIT::getJITThreshold();
    return exec_count.load(std::memory_order_relaxed) + 1 >= threshold;
}

//! Reports a call that tiered execution runs on the AST tier, if QORE_IR_TRACE_AST_TIER is set
/** So that a test that must run code on the IR tier can prove it did (see ExecModeHarness::run_ir_tier() in the
    tests); every path of a user function call that runs its AST body in tiered mode calls this
*/
static void qore_trace_ast_tier(const char* name) {
    static constinit QoreEnvFlag trace_ast_tier("QORE_IR_TRACE_AST_TIER");
    if (trace_ast_tier.get()) {
        qore_stderr_printf("[ir-ast-tier] %s\n", name ? name : "<unknown>");
    }
}

//! Returns true if QORE_IR_TEST_PROMOTE_IN_CALL is set: see the AST tier of UserVariantBase::evalTiered()
static bool qore_ir_test_promote_in_call() {
    static constinit QoreEnvFlag promote_in_call("QORE_IR_TEST_PROMOTE_IN_CALL");
    return promote_in_call.get();
}

//! The test hook of the first-call lowering of module code (qore#5719): QORE_IR_TEST_LAZY_LOWER_PAIR=<name>
/** The lowering of the module variant named <name> on its first call waits until two calls of it have entered the
    lowering, so that a test can make two threads' first calls of a function lower it at the same time
    deterministically: the second call then waits for the first one's lowering (ir_lower_once) and runs the IR that
    it published.  The wait has a bound of 60 seconds, which only a broken test reaches (it reports it on stderr).
*/
// not in an anonymous namespace: the lambda of promoteToIRTier(), a member of a class with external linkage, captures a
// pointer to it (-Wsubobject-linkage)
class QoreIRLazyLowerPairHook {
public:
    //! returns the hook if it is set for the given name
    static QoreIRLazyLowerPairHook* get(const char* name) {
        // never destroyed: code run by static destructors and atexit handlers can still use it (qore#8424): the first
        // call of module code can be made by such code
        static QoreIRLazyLowerPairHook& hook = *new QoreIRLazyLowerPairHook;
        return (!hook.name.empty() && name && hook.name == name) ? &hook : nullptr;
    }

    //! records that a call entered the lowering
    void enter() {
        std::lock_guard<std::mutex> lck(m);
        ++entered;
        cond.notify_all();
    }

    //! waits until two calls have entered the lowering
    void waitForPair() {
        std::unique_lock<std::mutex> lck(m);
        if (!cond.wait_for(lck, std::chrono::seconds(60), [this]() { return entered >= 2; })) {
            qore_stderr_printf("[ir-lazy-lower-pair] %s: timed out waiting for the second call\n", name.c_str());
        }
    }

private:
    std::string name;
    std::mutex m;
    std::condition_variable cond;
    int entered = 0;

    QoreIRLazyLowerPairHook() {
        QoreEnvironmentValue env_holder("QORE_IR_TEST_LAZY_LOWER_PAIR");
        if (const char* env = env_holder.c_str()) {
            name = env;
        }
    }
};

//! Reports a first-call lowering of module code if QORE_IR_TRACE_LAZY_LOWERING is set (qore#5719)
/** @param lowered true if the code was lowered
    @param done false if its lowering was stopped by a request pending for the thread, and is made again by a later
    call (qore#8321)
*/
static void qore_trace_lazy_lowering(const char* name, bool lowered, bool done) {
    static constinit QoreEnvFlag trace_lazy_lowering("QORE_IR_TRACE_LAZY_LOWERING");
    if (trace_lazy_lowering.get()) {
        qore_stderr_printf("[ir-lazy-lower] %s %s\n", name ? name : "<unknown>",
            lowered ? "lowered" : (done ? "failed" : "stopped"));
    }
}

// documented in Function.h
QORE_INTERN_NOINLINE void UserVariantBase::promoteToIRTier(const char* name, bool first_call_ir) const {
    // Re-read rather than reuse the entry-time value: another thread may have
    // published a body since this call started, and that body must promote the tier.
    if (getCachedIR()) {
        // Batch compilation can lower an internal closure without publishing
        // its IR tier.  Publish that already-cached body once the closure is
        // promoted to IR (on its first call, or at the IR threshold under qcc).
        current_tier.store(TIER_IR, std::memory_order_release);
    } else {
        if (!first_call_ir) {
            lowerIR(name);
            return;
        }
        // as lowerIR(), with the test hook and the trace of a first-call lowering of module code or a closure inside
        // the once flag: one call lowers the variant; the calls made at the same time wait in ir_lower_once until it
        // has published the IR (or failed), and then run on the tier that it left; a lowering that stopped for lack of
        // stack is made again by a later call with more stack (qore#8033), and one that a request pending for its
        // thread stopped by a later call (qore#8321)
        QoreIRLazyLowerPairHook* pair_hook = QoreIRLazyLowerPairHook::get(name);
        if (pair_hook) {
            pair_hook->enter();
        }
        if (ir_lower_once.isDone()) {
            return;
        }
        size_t retry_budget = ir_lower_retry_budget.load(std::memory_order_relaxed);
        if ((retry_budget && irLoweringStackBlocked(retry_budget)) || irLoweringDeferred()) {
            return;
        }
        ir_lower_once.call([this, name, pair_hook]() -> bool {
            if (pair_hook) {
                pair_hook->waitForPair();
            }
            // another thread's lowering can have stopped for lack of stack while this thread waited for it
            size_t budget = ir_lower_retry_budget.load(std::memory_order_relaxed);
            if ((budget && irLoweringStackBlocked(budget)) || irLoweringDeferred()) {
                return false;
            }
            bool final = attemptIRLowering(name);
            qore_trace_lazy_lowering(name, getCachedIR() != nullptr, final);
            return final;
        });
    }
}

#ifdef DEBUG
// defined in JITRuntime.cpp: makes the return of a native body a guard failure once (dbg_jit_force_guard_deopt())
DLLLOCAL void qore_dbg_jit_take_forced_guard_deopt(uint64_t& result_bits, ExceptionSink* xsink);
#endif

void qore_raise_aot_no_deopt_body(const char* name, ExceptionSink* xsink) {
    xsink->raiseException("AOT-BODY-ERROR", "%s(): the native code of this AOT-compiled code cannot continue, and it has "
        "no parsed statements to run in its place, so it cannot run", name ? name : "<unknown>");
}

void qore_raise_aot_unbound_body(const char* name, ExceptionSink* xsink) {
    xsink->raiseException("AOT-BODY-ERROR", "%s(): the native body of this AOT-compiled code was not bound to it "
        "when its program was loaded, so it cannot run", name ? name : "<unknown>");
}

template <typename Completion>
QoreValue UserVariantBase::evalTiered(const char* name, ReferenceHolder<QoreListNode>& argv, QoreObject* self,
        ExceptionSink* xsink, bool caller_has_frame_boundary, Completion completion) const {
    if constexpr (Completion::constructor) {
        // Constructor wrappers already instantiated self for base-argument evaluation. The body must neither
        // instantiate it again nor carry a dynamic receiver through its ordinary-call cleanup paths.
        assert(!self);
        self = nullptr;
    }

    assert(pgm);
#ifdef QORE_MANAGE_STACK
    if (check_stack(xsink)) {
        return QoreValue();
    }
#endif
    // Note: statements can be null for AOT-only functions (deserialized from binary metadata)
    // assert(statements);
    QoreParseOptions po = inlineParseOptions(qore_program_private::getParseOptions(*pgm));

    // the tier that this call found: a call that found the function on the AST tier promotes it (see below)
    const ExecutionTier entry_tier = current_tier.load(std::memory_order_acquire);
    ExecutionTier tier = entry_tier;

    // A call that starts while a debugger is attached runs on the AST interpreter, or, for code compiled ahead of time,
    // runs its debug IR in the IR interpreter: they take the debugger's return, break and continue requests at every
    // step event.  The IR and the native code lowered from the parse tree have the step events and breakpoints but no
    // paths for the requests (QoreIRFunction::hasDebugFlowPaths()), and only run under a debugger in frames that were
    // already running when it attached (see design/debug-flow-edges.md, #6201).  Without a debugger, the call keeps
    // its tier.
    if (tier != TIER_AST && qore_program_private::get(*pgm)->hasDebuggerAttached()) {
        if (statements) {
            tier = TIER_AST;
        } else {
            if (materializeAOTDebugIR(name, xsink)) {
                tier = TIER_IR;
            } else if (*xsink) {
                return QoreValue();
            } else if (materializeAOTClosureDebugIR(name, xsink)) {
                // a closure created by native code runs its debug IR too (qore#7752)
                tier = TIER_IR;
            } else if (*xsink) {
                return QoreValue();
            }
        }
    }

    if (tier != TIER_AST && statements && !cached_aot_fn) {
        const QoreTypeInfo* specialization_receiver_type_info = qore_get_current_receiver_type_info();
        const QoreTypeParamInstantiation* specialization_type_param_instantiation =
            runtime_get_type_param_instantiation();
        if (qore_has_generic_specialization_context(specialization_receiver_type_info,
                specialization_type_param_instantiation, generic_hashdecl_code)) {
            // the call holds the specialization while it runs (issue #5765)
            // a specialization whose lowering a request pending for the thread stopped is no IR fallback: it is not
            // cached, and a later call lowers it again (qore#8321)
            bool specialization_stopped = false;
            QoreSpecializedIRRef specialized_ir = getOrCreateSpecializedIR(name, specialization_receiver_type_info,
                specialization_type_param_instantiation, false, &specialization_stopped);
            if (specialized_ir) {
                return evalSpecializedIR(name, specialized_ir.get(), argv, self, xsink, caller_has_frame_boundary, completion);
            }
            if (pgm && !specialization_stopped) {
                pgm->recordIRFallback("generic specialization unavailable");
            }
            tier = TIER_AST;
        }
    }

    // JIT/AOT tier: execute native function
    // Load cached_jit_fn atomically; if it was invalidated by recompilation, fall through to IR tier
    JitFunctionPtr jit_fn = cached_jit_fn.load(std::memory_order_acquire);
    // Load the published IR body once for the rest of the call.  It cannot change under
    // us (publication is single-shot), and the IR tier below dereferences it on every
    // instantiated local, so repeating the acquire load per use would be pure overhead.
    // This must come after materializeAOTDebugIR() above, which can publish the body.
    QoreIRFunction* ir = cached_ir.load(std::memory_order_acquire);
    if (tier == TIER_JIT && (jit_fn || cached_aot_fn)) {
        if (cached_aot_fn && !ensureAOTContext(name, xsink)) {
            return QoreValue();
        }
        QoreAOTContext* aot_ctx = cached_aot_ctx.load(std::memory_order_acquire);
        // read once for the call, so that argv and self are uninstantiated exactly when they were instantiated
        const bool call_uses_argv = uses_argv.load(std::memory_order_acquire);
        const bool call_uses_self = uses_self.load(std::memory_order_acquire);
        printd(3, "evalTiered JIT/AOT '%s' exec_count=%llu aot_ctx=%p\n",
            name, (unsigned long long)exec_count.load(), static_cast<void*>(aot_ctx));

        // self might be 0 if instantiated by a constructor call
        // Only instantiate if actually used in the function body
        const LocalVar* instantiated_selfid = nullptr;
        if (call_uses_self && self && signature.selfid) {
            // MEMORY-ALLOCATION-ERROR if it cannot be instantiated; the call does not run (qore#8470)
            if (signature.selfid->instantiateSelf(self, xsink)) {
                return QoreValue();
            }
            instantiated_selfid = signature.selfid;
        }

        // Only instantiate argv if actually used in the function body
        if (call_uses_argv) {
            assert(signature.argvid);
            if (qore_instantiate_call_argv(signature.argvid, argv ? argv->listRefSelf() : nullptr,
                    instantiated_selfid, xsink)) {
                return QoreValue();
            }
        }

        QoreValue val{};
        {
            // Only create ArgvContextHelper if argv is used
            std::optional<ArgvContextHelper> argv_helper;
            if (call_uses_argv) {
                argv_helper.emplace(argv.release(), xsink);
            } else if constexpr (!Completion::constructor) {
                // Ordinary calls retain their existing unused-argv release point. A constructor must finish its
                // body before releasing arguments, and capture that completion before their destructors run.
                if (argv) {
                    argv.release()->deref(xsink);
                }
            }

            if (!gate || (gate->enter(xsink) >= 0)) {
                QoreSynchronizedGateExitHelper gate_exit(gate);
                // Instantiate the locals that the compiled body accesses through the runtime stack.
                const std::vector<LocalVar*>& body_locals = aot_ctx
                    ? aot_ctx->runtime_body_locals
                    : ir->ast_visible_body_locals;

                // Instantiate AST-visible body locals so that AST Invoke callbacks
                // can find them on the thread-local stack.  Closure-use vars must
                // not be pre-instantiated here: doing so creates empty CVVs in the
                // current frame and shadows captured closure variables.  All or none: if one cannot be instantiated,
                // the body does not run (qore#8470)
                if (body_locals.empty()
                        || qore_instantiate_local_list<QoreLocalListSkip::ClosureUse>(body_locals, xsink)) {
                    // The body runs with the callee's options. Its entry location is the caller's statement.
                    const AbstractStatement* old_stmt;
                    const QoreProgramLocation* old_loc;
                    QoreParseOptions old_po;
                    enter_compiled_body_options(xsink, po, old_stmt, old_loc, old_po);

                    // Note: We used to isolate from outer AST stack location chain by nulling it,
                    // but this caused crashes when exceptions are thrown from builtins called during
                    // JIT execution. The exception constructor tries to walk the stack while it's being
                    // thrown, and a nullptr location breaks the walk. Instead, we rely on the fact that
                    // the stack locations are properly set up by CodeEvaluationHelper when builtins
                    // are called, so dangling pointers should not occur.

                    uint64_t result_bits;
                    // C++ EH prototype: AOT code body may throw QoreJITException
                    // via invoke/landingpad EH. Catch at the AOT↔C++ boundary
                    // (this is UserVariantBase::evalTiered — the entry point from
                    // both AST and fast-call paths). xsink is already populated
                    // at the original raise site, so return 0 bits and fall
                    // through to the normal xsink-set path below.
                    try {
                        if (aot_ctx && cached_aot_fn) {
                            result_bits = aot_body_entry(aot_ctx, xsink);
                        } else {
                            assert(jit_fn);
                            result_bits = jit_fn(xsink);
                        }
                    } catch (const QoreJITException&) {
                        result_bits = 0;
                    } catch (const std::bad_alloc&) {
                        // native frames were left without their cleanup: the process ends (qore#7466)
                        qore_native_allocation_failure();
                    }
#ifdef DEBUG
                    // a guard failure, forced by a test (qore#9381)
                    qore_dbg_jit_take_forced_guard_deopt(result_bits, xsink);
#endif

                    // Check for JIT guard failure requesting deopt to AST.
                    // In the IR interpreter, guard failure returns false (no exception)
                    // and evalTiered falls through to AST.  In JIT, the guard sets a
                    // thread-local flag and returns NOTHING via error_return_block.
                    // Body locals are still instantiated, so AST can re-execute.
                    // the check is also taken while a debugger has native frames to report, whose returns make their
                    // exit events here (issue #6602)
                    if (!*xsink && qore_jit_deopt_requested()) {
                        bool deopt = qore_jit_take_guard_deopt();
                        if (deopt) {
                            printd(2, "evalTiered JIT-DEOPT: '%s' — falling back to AST\n", name);
                            static constinit QoreLazyValue<bool> debug_deopt_setting([]() -> bool {
                                QoreEnvironmentValue debug_env_holder("QORE_IR_DEBUG");
                                const char* debug_env = debug_env_holder.c_str();
                                return debug_env && strstr(debug_env, "deopt");
                            });
                            const bool debug_deopt = debug_deopt_setting.get();
                            if (debug_deopt) {
                                qore_stderr_printf("[DEOPT-JIT->AST] Function '%s' deopting from JIT to AST\n",
                                        name ? name : "<unknown>");
                            }
                            if (pgm) {
                                pgm->recordIRFallback("JIT guard failure");
                            }
                            if (statements) {
                                val = qore_exec_call_body(statements, xsink);
                            } else {
                                // a variant loaded from an AOT image has no statements to run again in the AST
                                // interpreter: returning nothing in their place would return as if the code had run
                                // (qore#9381)
                                qore_raise_aot_no_deopt_body(name, xsink);
                            }
                        } else {
                            // a bit cast, not memcpy(), which a fortified C library checks (see QoreJITIncludes.h)
                            val = std::bit_cast<QoreValue>(result_bits);
                        }
                        qore_jit_debug_frame_return(this, val, deopt, xsink);
                    } else {
                        // a bit cast, not memcpy(), which a fortified C library checks (see QoreJITIncludes.h)
                        val = std::bit_cast<QoreValue>(result_bits);
                    }

                    // the value is checked against the declared return type with the function's runtime location,
                    // before it is restored: the exception has the location of the return in the function, as in the
                    // AST interpreter (qore#7762)
                    qore_check_tiered_return_value(signature, val, xsink);

                    // Restore thread-local parse options
                    swap_runtime_statement_location(xsink, old_stmt, old_loc, old_po, old_stmt, old_loc, old_po);

                    // Uninstantiate in reverse order (LIFO).  Closure-use vars were
                    // not pre-instantiated above; IR/JIT block-scope code manages them.
                    if (!body_locals.empty()) {
                        for (int i = (int)body_locals.size() - 1; i >= 0; --i) {
                            if (body_locals[i]->closureUse()) {
                                continue;
                            }
                            body_locals[i]->uninstantiate(xsink);
                        }
                    }
                }

                gate_exit.exit();
                completion.capture(xsink);
            }
        }

        if constexpr (Completion::constructor) {
            if (!call_uses_argv) {
                argv = nullptr;
            }
        }

        // Only uninstantiate if we instantiated them
        if (call_uses_argv) {
            signature.argvid->uninstantiate(xsink);
        }
        if (call_uses_self && self && signature.selfid) {
            signature.selfid->uninstantiateSelf();
        }

        // Check if profiled guards triggered deopts; if so, attempt recompilation
        // with updated type profiles (one-time, non-blocking)
        uint32_t deopts = deopt_count.load(std::memory_order_relaxed);
        if (deopts >= 10 && ir) {
            int expected = 0;
            if (jit_recompile_state.compare_exchange_strong(expected, 1)) {
                attemptJITRecompilation();
            }
        }

        qore_check_tiered_missing_return(signature, val, xsink);
        return val;
    }

    // IR tier: execute via IR interpreter
    // Also handles JIT→IR fallback when cached_jit_fn was invalidated by recompilation
    if ((tier == TIER_IR || (tier == TIER_JIT && !jit_fn && !cached_aot_fn)) && ir) {
        // Push frame boundary for debugger introspection (get_local_vars, etc.)
        // Only when the caller hasn't already pushed one (eval() does via
        // UserVariantExecHelper; callTieredPublic() does not).
        ThreadFrameBoundaryHelper tfbh(!caller_has_frame_boundary);

        const LocalVar* instantiated_selfid = nullptr;
        if (self && signature.selfid) {
            // MEMORY-ALLOCATION-ERROR if it cannot be instantiated; the call does not run (qore#8470)
            if (signature.selfid->instantiateSelf(self, xsink)) {
                return QoreValue();
            }
            instantiated_selfid = signature.selfid;
        }

        assert(signature.argvid);
        if (qore_instantiate_call_argv(signature.argvid, argv ? argv->listRefSelf() : nullptr, instantiated_selfid,
                xsink)) {
            return QoreValue();
        }

        QoreValue val{};
        {
            ArgvContextHelper argv_helper(argv.release(), xsink);

            if (!gate || (gate->enter(xsink) >= 0)) {
                QoreSynchronizedGateExitHelper gate_exit(gate);
                // Instantiate AST-visible body locals (excludes IR-only locals that
                // are never accessed by AST callbacks) so that AST Invoke callbacks
                // can find them on the thread-local variable stack.
                // Skip closure-use vars: the cvstack is LIFO and pre-instantiating
                // all closure-use vars at once breaks block-scope cleanup ordering.
                // The IR interpreter handles them on-demand via ensureLocalInstantiated().
                // All or none: if one cannot be instantiated, the body does not run (qore#8470)
                if (qore_instantiate_local_list<QoreLocalListSkip::ClosureUse>(ir->ast_visible_body_locals, xsink)) {
                    // The body runs with the callee's options. Its entry location is the caller's statement.
                    const AbstractStatement* old_stmt;
                    const QoreProgramLocation* old_loc;
                    QoreParseOptions old_po;
                    enter_compiled_body_options(xsink, po, old_stmt, old_loc, old_po);

                    // Note: We do NOT isolate from outer stack location chain here.
                    // CodeEvaluationHelper RAII properly manages the stack location chain
                    // for all function calls during IR execution, so dangling pointers
                    // should not occur.  Clearing would break exception call stacks.

                    // Use the cached set of pre-instantiated locals built during IR lowering.
                    // Pass pointer directly to avoid per-call allocation (critical for recursive calls).
                    // If self is null and signature.selfid is present, pass it as excluded_selfid
                    // so the IR interpreter skips it even though it's in the cached set.
                    const LocalVar* excluded_selfid = (!self && signature.selfid) ? signature.selfid : nullptr;

                    QoreValue ir_return_value;
                    bool fell_back_to_ast = false;
                    StatementBlock* debug_statements = getDebugEntryStatementBlock();
                    bool ok = QoreIRInterpreter::execute(*ir, ir_return_value, xsink, nullptr,
                        nullptr, nullptr, ir->cached_pre_instantiated, excluded_selfid, debug_statements, pgm);

                    if (ok && !*xsink) {
                        val = ir_return_value;
                    } else if (*xsink) {
                        // exception raised: propagate; a return that an exception raised after it (by the destructor of
                        // a local) leaves the value it returns to the caller, which releases it after the locals
                        // (#6029) and after the extra arguments ($argv, released below), as the AST interpreter and
                        // native code release it (qore#6052)
                        val = ir_return_value;
                    } else {
                        // IR execution failed without raising an exception.  Under %modern
                        // (which is guaranteed on this path — ensureIrExecMode downgrades
                        // non-%modern programs to QEM_AST so evalTiered is never reached),
                        // this is a bug in the IR interpreter, not a recoverable condition.
                        // Silent fallback to AST is disabled so the bug surfaces immediately.
                        for (int i = (int)ir->ast_visible_body_locals.size() - 1; i >= 0; --i) {
                            if (!ir->ast_visible_body_locals[i]->closureUse()) {
                                ir->ast_visible_body_locals[i]->uninstantiate(xsink);
                            }
                        }
                        fell_back_to_ast = true;
                        if (QORE_ENV_IS_SET("QORE_IR_TRACE_SILENT_FAIL")) {
                            QoreIRInterpreter::dumpLastSilentFail(name ? name : "<fn>");
                        }
                        if (pgm) {
                            pgm->recordIRFallback("execution: runtime failure");
                        }
                        xsink->raiseException("IR-EXECUTION-ERROR",
                            "IR interpreter execution of '%s' failed without raising an exception; "
                            "this is a bug in the IR interpreter (silent AST fallback disabled)",
                            name ? name : "<fn>");
                        val = QoreValue();
                    }

                    // the value is checked against the declared return type with the function's runtime location,
                    // before it is restored: the exception has the location of the return in the function, as in the
                    // AST interpreter (qore#7762)
                    qore_check_tiered_return_value(signature, val, xsink);

                    // Restore thread-local parse options
                    swap_runtime_statement_location(xsink, old_stmt, old_loc, old_po, old_stmt, old_loc, old_po);

                    // Only uninstantiate pre-instantiated AST-visible locals if we didn't already
                    // do it before the AST fallback
                    if (!fell_back_to_ast) {
                        for (int i = (int)ir->ast_visible_body_locals.size() - 1; i >= 0; --i) {
                            if (!ir->ast_visible_body_locals[i]->closureUse()) {
                                ir->ast_visible_body_locals[i]->uninstantiate(xsink);
                            }
                        }
                    }
                }

                gate_exit.exit();
                completion.capture(xsink);
            }
        }

        signature.argvid->uninstantiate(xsink);
        if (self && signature.selfid) {
            signature.selfid->uninstantiateSelf();
        }

        // Check for JIT promotion while on IR tier
        uint64_t count = exec_count.fetch_add(1, std::memory_order_relaxed) + 1;
        printd(3, "evalTiered IR '%s' exec_count=%llu jit_threshold=%lu is_closure=%d jit_failed=%d\n",
            name, (unsigned long long)count, (unsigned long)QoreJIT::getJITThreshold(), (int)is_closure,
            (int)jit_compile_failed.load(std::memory_order_acquire));
        // OSR: hot loop detected by IR interpreter — trigger JIT compilation early
        // On-demand promotion: explicit --exec-mode=jit promotes on the first call
        // (threshold 1); tiered mode promotes once the function is hot.
        uint64_t jit_promote_threshold = (pgm && pgm->getExecMode() == QEM_JIT)
            ? 1 : QoreJIT::getJITThreshold();
        // claimed by one thread only: exchange() reports the request to just the thread that clears it
        if (!jit_compile_failed.load(std::memory_order_acquire)
                && ir->osr_jit_requested.exchange(false, std::memory_order_relaxed)) {
            printd(2, "evalTiered OSR: promoting '%s' to JIT tier (hot loop detected)\n",
                ir->name.c_str());
            attemptJITCompilation();
        } else if (count >= jit_promote_threshold && !jit_compile_failed.load(std::memory_order_acquire)) {
            attemptJITCompilation();
        }

        qore_check_tiered_missing_return(signature, val, xsink);
        return val;
    }

    // AST tier: check thresholds and possibly promote
    uint64_t count = exec_count.fetch_add(1, std::memory_order_relaxed) + 1;

    // Check for JIT promotion (IR already cached from a previous call)
    if (count >= QoreJIT::getJITThreshold() && getCachedIR()
            && !jit_compile_failed.load(std::memory_order_acquire)) {
        attemptJITCompilation();
        // If promotion succeeded, dispatch to JIT on next call; for now, continue with IR or AST
    }

    // The code of a user module (functions and methods) and closures (in scripts or modules) are not lowered when
    // their Program is committed, so they are lowered on their first call in the modes that lower a script's code when
    // its Program is committed (the modes of this path): code that never runs costs nothing, and code that does runs
    // on the IR tier from its first call (qore#5719, qore#10292).  A failure to lower leaves it on the AST tier,
    // reported only as an IR fallback, and is not tried again (ir_lower_once, ir_lower_failed).
    // The compiler (qcc) keeps the threshold: module code and closures that run while it compiles (an initializer)
    // must not get runtime IR that changes the code it generates.
    const bool first_call_ir = (is_closure || qore_program_is_module_inline(pgm)) && !qore_aot_is_compiler_process();

    // promotes the function to the IR tier (out of line: promoteToIRTier())
    auto promote_to_ir = [this, name, first_call_ir]() {
        promoteToIRTier(name, first_call_ir);
    };

    // test hook: promote the function to the IR tier here, whatever the IR threshold, after this call found it on the
    // AST tier and before it decides whether it is promotable, as another thread running a call of the function at
    // the same time can, so that a test can run that interleaving deterministically in one thread
    if (entry_tier == TIER_AST && !ir_lower_failed && qore_ir_test_promote_in_call()) {
        promote_to_ir();
    }

    // Check for IR promotion
    // A call that found the function on the AST tier on entry promotes it and then runs on the IR tier itself, as the
    // following calls do: a function that is not lowered when its Program is committed (ex: a closure or module code)
    // would otherwise run its first call on the AST tier; the call is counted once.  Whether the call is promotable is
    // the tier that it found on entry, not a new load: another thread can promote the function between the entry load
    // and here (ex: the first calls of a closure run concurrently in several threads), and the call must then still
    // run on the tier that the function has now.  A call that found the function above the AST tier and runs here for
    // another reason (an attached debugger, a generic specialization that is not available) is not promotable and
    // stays here
    const bool promotable = entry_tier == TIER_AST;
    // first-call IR variants (module code and closures) are promoted only by a call that found them on the AST tier
    // (their first call): a call that runs here for another reason (an attached debugger, a generic specialization
    // that is not available) must not move code that is on the JIT tier (native or AOT code) to the IR tier
    if ((first_call_ir ? promotable : count >= QoreJIT::getIRThreshold()) && !ir_lower_failed) {
        promote_to_ir();
    }
    // the tier never returns to the AST tier, and the function can be on the JIT tier already when another thread
    // promoted it further in the meantime: the call then runs on the tier that the function has
    if (promotable && current_tier.load(std::memory_order_acquire) != TIER_AST) {
        exec_count.fetch_sub(1, std::memory_order_relaxed);
        // module code or a closure lowered by its first call in --exec-mode=jit is queued for native compilation
        // before the call runs, as a script's function is on its first call through the fast-call path
        // (recordFastCallExecution()), which an unlowered variant does not take: with synchronous compilation
        // (QORE_JIT_SYNC_COMPILE) the call runs the native code, otherwise the IR until the code is ready (qore#5719,
        // qore#10292)
        if (first_call_ir && pgm->getExecMode() == QEM_JIT && getCachedIR()
                && !jit_compile_failed.load(std::memory_order_acquire)) {
            attemptJITCompilation();
        }
        return evalTiered(name, argv, self, xsink, caller_has_frame_boundary, completion);
    }

    // Fall through to AST execution (bypass the tiered check)
    qore_trace_ast_tier(name);
    // the call is a cancellation point for the limits and the interrupt of the sandbox: the IR interpreter and native
    // code check at their entry, the AST interpreter is checked here
    if (check_user_call(xsink)) {
        return QoreValue();
    }
    QoreValue val{};
    const LocalVar* instantiated_selfid = nullptr;
    if (self && signature.selfid) {
        // MEMORY-ALLOCATION-ERROR if it cannot be instantiated; the call does not run (qore#8470)
        if (signature.selfid->instantiateSelf(self, xsink)) {
            return QoreValue();
        }
        instantiated_selfid = signature.selfid;
    }

    assert(signature.argvid);
    if (qore_instantiate_call_argv(signature.argvid, argv ? argv->listRefSelf() : nullptr, instantiated_selfid,
            xsink)) {
        return QoreValue();
    }

    {
        ArgvContextHelper argv_helper(argv.release(), xsink);

        if (!gate || (gate->enter(xsink) >= 0)) {
            QoreSynchronizedGateExitHelper gate_exit(gate);
            // Note: We do NOT isolate from outer stack location chain here.
            // CodeEvaluationHelper RAII properly manages the stack location chain
            // for all function calls during AST execution, so dangling pointers
            // should not occur.  Clearing would break exception call stacks.
            val = qore_exec_call_body(statements, xsink);

            gate_exit.exit();
            completion.capture(xsink);
        }
    }

    signature.argvid->uninstantiate(xsink);
    if (self && signature.selfid) {
        signature.selfid->uninstantiateSelf();
    }

    if (!*xsink && val.isNothing()) {
        const QoreTypeInfo* rt = signature.needsTypeParameterSubstitution()
            ? qore_substitute_type_params_if_needed(signature.getReturnTypeInfo())
            : signature.getReturnTypeInfo();
        QoreTypeInfo::acceptAssignment(rt, "<block return>", val, xsink, nullptr);
        if (*xsink) {
            qore_exception_sink_ops(xsink).overrideLocation(*signature.getParseLocation());
            xsink->appendLastDescription(": block missing return statement");
        }
    }
    return val;
}

int UserVariantBase::checkCallerDomain(const char* name, ExceptionSink* xsink) const {
    int64 denied = qore_caller_denied_user_domains(declared_domain);
    if (!denied) {
        return 0;
    }
    if (source_qf) {
        raise_invalid_function_access(xsink, source_qf, getAbstractFunctionVariant(), denied);
    } else {
        xsink->raiseException("INVALID-FUNCTION-ACCESS", "parse options do not allow access to '%s(%s)'; functional "
            "domain: %s", name, signature.getSignatureText(), qore_describe_source_domains(denied).c_str());
    }
    return -1;
}

template <typename Completion>
QoreValue UserVariantBase::evalIntern(const char* name, ReferenceHolder<QoreListNode>& argv, QoreObject* self,
        ExceptionSink* xsink, Completion completion) const {
    if constexpr (Completion::constructor) {
        // Constructor wrappers already instantiated self for base-argument evaluation. The body must neither
        // instantiate it again nor carry a dynamic receiver through its ordinary-call cleanup paths.
        assert(!self);
        self = nullptr;
    }

    ++q_user_code_runs;
    //QORE_TRACE("UserVariantBase::evalIntern()");
#ifdef DEBUG
    // no Qore code runs with the lock of the changes through weak references held: the code can wait for a thread that
    // waits for it (see LValueHelper::lockWeakWrite(), qore#9641)
    assert(!qore_thread_holds_weak_write());
#endif
    // a module's variant that declares a functional domain is refused to restricted code also when other code of the
    // module calls it for that code (qore#6337); the fast-call paths that do not come here do not take such variants
    // (isStaticallyFastCallEligible())
    if (declared_domain && qore_program_is_module_inline(pgm) && checkCallerDomain(name, xsink)) {
        return QoreValue();
    }
    if (!statements && hasLazyAOTFunctionIR()
            && !materializeLazyAOTFunctionIR(name, xsink)) {
        return QoreValue();
    }
    // Tiered compilation dispatch
    // Also dispatch to evalTiered for AOT-only functions (no AST body) that are already at TIER_JIT
    if (pgm) {
        bool has_aot = current_tier.load(std::memory_order_acquire) == TIER_JIT && cached_aot_fn;
        const QoreIRFunction* ir = getCachedIR();
        if (statements || has_aot || ir) {
            qore_exec_mode_t mode = pgm->getExecMode();
            printd(3, "evalIntern '%s': mode=%d pgm=%p statements=%p has_aot=%d cached_ir=%p\n",
                name, (int)mode, (void*)pgm, (void*)statements, (int)has_aot, (const void*)ir);
            // AOT dispatch: always use evalTiered when a cached AOT function is
            // available (tier==TIER_JIT && cached_aot_fn). This covers both
            // strip-source (no AST body) and normal AOT with AST body.
            // evalTiered() materializes any deferred AOT context before binding
            // arguments or executing the native function.
            if (has_aot) {
                return evalTiered(name, argv, self, xsink, true, completion);
            }
            // IR-only dispatch: closure variants reconstructed from AOT binary
            // with cached IR but no AST body and no native AOT function
            if (!statements && ir) {
                return evalTiered(name, argv, self, xsink, true, completion);
            }
            // Tiered promotion for JIT/IR/tiered modes with %modern code.
            // Skip if function already has an AOT fn registered — the AOT path
            // in evalTiered would dispatch to the AOT-compiled code, which may
            // have stale expression slots when called outside tiered mode.
            if (statements && !has_aot
                    && (mode == QEM_TIERED || mode == QEM_JIT || mode == QEM_IR)) {
                // the body is here, so these are the options that getParseOptions() gives; its other cases would
                // enlarge the frame of this function, which is on the per-call path (tools/stack-usage-budgets*.txt)
                if (qore_parse_options_support_ir(statements->pwo.parse_options)) {
                    return evalTiered(name, argv, self, xsink, true, completion);
                }
            }
        }
        // a function that tiered execution cannot run on the IR tier (ex: one that is not %modern) runs its AST body
        if (statements && pgm->getExecMode() == QEM_TIERED) {
            qore_trace_ast_tier(name);
        }
    }

    QoreValue val{};  // value-initialized to NOTHING (bits=0)
    // Strategic stack-guard check at the user-code call chokepoint.  The
    // per-statement check in AbstractStatement::exec() can be too coarse for
    // recursion through deeply-layered call machinery (e.g. cross-Program or
    // sandboxed execution): a single Qore-level call can expand into many
    // native C++ frames between two statement-level checks, and that one
    // inter-check stretch can overrun the QORE_STACK_GUARD margin and fault
    // before the next statement check fires.  Checking here on every user
    // function/method/closure body entry bounds the inter-check native stack
    // growth to a single call's setup, so deep recursion raises a catchable
    // STACK-LIMIT-EXCEEDED instead of crashing the process — without enlarging
    // the stack guard.
    // the call is a cancellation point for the limits and the interrupt of the sandbox as well
    if (check_user_call(xsink)) {
        return val;
    }
    if (statements) {
        // RAII so uninstantiateSelf() runs even on C++ exception unwind through
        // statements->exec() (e.g., a JNI bridge re-throw); without this, the
        // orphaned self lvalue stays in the per-thread lvstack with
        // static_assignment=true and trips the assert in QoreLValue::removeValue
        // (or in release, races a worker dereffing the same QoreObject).
        // self may be nullptr when called from a constructor — the helper no-ops in that case.
        SelfInstantiationHelper self_helper(signature.selfid, self, xsink);
        // MEMORY-ALLOCATION-ERROR if self cannot be instantiated; the call does not run (qore#8470)
        if (!self_helper) {
            return val;
        }

        // instantiate argv and push id on stack; self is released by its helper if it cannot be instantiated
        assert(signature.argvid);
        if (qore_instantiate_call_argv(signature.argvid, argv ? argv->listRefSelf() : nullptr, nullptr, xsink)) {
            return val;
        }

        {
            ArgvContextHelper argv_helper(argv.release(), xsink);

            // enter gate if necessary
            if (!gate || (gate->enter(xsink) >= 0)) {
                // the gate is exited also if the call leaves with an exception (qore#8470)
                QoreSynchronizedGateExitHelper gate_exit(gate);
                // execute function
                val = qore_exec_call_body(statements, xsink);

                // exit gate if necessary
                gate_exit.exit();
                completion.capture(xsink);
            }
        }

        // uninstantiate argv
        signature.argvid->uninstantiate(xsink);

        // self uninstantiation now handled by SelfInstantiationHelper RAII above
    } else {
        // a parsed body always has statements (also an empty one), so this variant was loaded from an AOT image whose
        // native body was not bound to it: running nothing in its place would return as if the code had run, such
        // as an object that a constructor never initialized (qore#9307)
        qore_raise_aot_unbound_body(name, xsink);
        completion.capture(xsink);
        argv = nullptr; // dereference argv now
    }

    // if return value is NOTHING; make sure it's valid; maybe there wasn't a return statement
    // only check if there isn't an active exception
    if (!*xsink && val.isNothing()) {
        const QoreTypeInfo* rt = signature.needsTypeParameterSubstitution()
            ? qore_substitute_type_params_if_needed(signature.getReturnTypeInfo())
            : signature.getReturnTypeInfo();

        // check return type
        QoreTypeInfo::acceptAssignment(rt, "<block return>", val, xsink, nullptr);
        // issue #3255: make sure any exception reflects the signature location
        if (*xsink) {
            qore_exception_sink_ops(xsink).overrideLocation(*signature.getParseLocation());
            xsink->appendLastDescription(": block missing return statement");
        }
    }

    return val;
}

// These entries have callers outside Function.cpp in non-SCU builds. Keep their out-of-line template bodies
// available independently of whether this translation unit's ordinary calls were inlined.
template QoreValue UserVariantBase::evalIntern<QoreCallCompletion>(const char*,
    ReferenceHolder<QoreListNode>&, QoreObject*, ExceptionSink*, QoreCallCompletion) const;
template QoreValue UserVariantBase::evalTiered<QoreCallCompletion>(const char*,
    ReferenceHolder<QoreListNode>&, QoreObject*, ExceptionSink*, bool, QoreCallCompletion) const;
template QoreValue UserVariantBase::evalIntern<QoreConstructorCompletion>(const char*,
    ReferenceHolder<QoreListNode>&, QoreObject*, ExceptionSink*, QoreConstructorCompletion) const;

// primary function for executing user code
QoreValue UserVariantBase::eval(const char* name, CodeEvaluationHelper* ceh, QoreObject* self, ExceptionSink* xsink,
        const qore_class_private* qc, bool ref_obj) const {
    QORE_TRACE("UserVariantBase::eval()");

    if (!ceh) {
        return evalWithoutHelper(name, self, xsink, qc, ref_obj);
    }
    assert(!self || ceh->getClass());

    // the effective options of the caller, before the call switched to the Program the variant runs in
    const QoreParseOptions& caller_po = ceh->getCallerRuntimeParseOptions();
    // the Program making the call, before the call switches to the Program the variant runs in
    const QoreProgram* caller_pgm = getProgram();
    QoreValue rv;
    {
        UserVariantExecHelper uveh(this, ceh, xsink);
        if (!uveh) {
            return QoreValue();
        }
        // a call that entered a module's Program from another Program has the override of the crossing already;
        // otherwise the override of the variant's code is set in the call's helper, and restored when this returns
        CodeEvaluationPoOverrideBorrow po_override(*ceh);
        if (po_override.get()) {
            qore_set_user_call_runtime_po_override(*po_override.get(), uveh.getProgram(), this, &caller_po, caller_pgm);
        }

        // This is a normal function/method call, not a closure invocation.  If the
        // caller is a closure body, do not let its captured LocalVar* map shadow this
        // callee's own closure-use locals when evalIntern() dispatches to AOT/JIT code.
        ThreadSafeLocalVarRuntimeEnvironmentHelper closure_env_clear(nullptr);

        CodeContextHelper cch(xsink, CT_USER, name, self, qc ? qc : ceh->getClass(), ref_obj);
        rv = qore_release_value_with_exception(evalIntern(name, uveh.getArgv(), self, xsink), xsink);
    }
    // the helper's release of the parameters can raise an exception after the call gave its value, which is released
    // here then, after the parameters, as the AST interpreter releases it: a caller takes no value with an exception
    // (#6051)
    return qore_release_value_with_exception(rv, xsink);
}

QoreValue UserVariantBase::evalWithoutHelper(const char* name, QoreObject* self, ExceptionSink* xsink,
        const qore_class_private* qc, bool ref_obj) const {
    assert(!self || qc);

    // the effective options of the caller, before the call switched to the Program the variant runs in
    QoreParseOptions caller_po = runtime_get_effective_program_parse_options();
    // the Program making the call, before the call switches to the Program the variant runs in
    const QoreProgram* caller_pgm = getProgram();
    QoreValue rv;
    {
        UserVariantExecHelper uveh(this, nullptr, xsink);
        if (!uveh) {
            return QoreValue();
        }
        RuntimeParseOptionsOverrideHelper po_override;
        qore_set_user_call_runtime_po_override(po_override, uveh.getProgram(), this, &caller_po, caller_pgm);

        // see eval()
        ThreadSafeLocalVarRuntimeEnvironmentHelper closure_env_clear(nullptr);

        CodeContextHelper cch(xsink, CT_USER, name, self, qc, ref_obj);
        rv = qore_release_value_with_exception(evalIntern(name, uveh.getArgv(), self, xsink), xsink);
    }
    // the helper's release of the parameters can raise an exception after the call gave its value, which is released
    // here then, after the parameters, as the AST interpreter releases it: a caller takes no value with an exception
    // (#6051)
    return qore_release_value_with_exception(rv, xsink);
}

#ifdef DEBUG
std::atomic<qore_dbg_closure_call_hook_t> qore_dbg_closure_call_hook{nullptr};
#endif

QoreValue UserClosureVariant::evalClosure(CodeEvaluationHelper& ceh, const QoreClosureBase& closure_base,
        QoreObject* self, ExceptionSink* xsink, bool ref_obj) const {
    QORE_TRACE("UserClosureVariant::evalClosure()");

    assert(!self || ceh.getClass());

    if (hasLazyAOTClosureIR()
            && !materializeLazyAOTClosureIR("<anonymous closure>", xsink)) {
        return QoreValue();
    }

    const QoreParseOptions& caller_po = ceh.getCallerRuntimeParseOptions();
    // the Program making the call, before the call switches to the Program the variant runs in
    const QoreProgram* caller_pgm = getProgram();
    QoreValue rv;
    {
        UserVariantExecHelper uveh(this, &ceh, xsink);
        if (!uveh) {
            return QoreValue();
        }
        // a call that entered a module's Program from another Program has the override of the crossing already;
        // otherwise the override of the closure's code is set in the call's helper (see UserVariantBase::eval())
        CodeEvaluationPoOverrideBorrow po_override(ceh);
        if (po_override.get()) {
            qore_set_user_call_runtime_po_override(*po_override.get(), uveh.getProgram(), this, &caller_po, caller_pgm);
        }

#ifdef DEBUG
        // the call is about to take a reference to the closure's object; tests hold it here, so that another thread
        // deletes the object meanwhile (qore#7555)
        if (self) {
            if (qore_dbg_closure_call_hook_t hook = qore_dbg_closure_call_hook.load()) {
                hook(self->getClassName());
            }
        }
#endif
        // the closure's object is held for the call; released after the frame's helper is destroyed, as the helper
        // releases its reference
        QoreClosureObjectRefHelper closure_obj_ref(ref_obj ? self : nullptr, xsink);
        CodeContextHelper cch(xsink, CT_USER, "<anonymous closure>", self, ceh.getClass(), false);

        // UserVariantExecHelper above selects the final program/TLPD used by evalIntern().
        // Captured CVVs must be installed after that point so VT_LOCAL_TS reference/lvalue
        // lookups search the same cvstack that the closure body uses.
        CVecInstantiator cvi(closure_base.getCvec(), xsink);
        ThreadSafeLocalVarRuntimeEnvironmentHelper ch(&closure_base);

        rv = qore_release_value_with_exception(evalIntern("<anonymous closure>", uveh.getArgv(), self, xsink), xsink);
    }
    // the helper's release of the parameters can raise an exception after the call gave its value, which is released
    // here then, after the parameters, as the AST interpreter releases it: a caller takes no value with an exception
    // (#6051)
    return qore_release_value_with_exception(rv, xsink);
}

void UserVariantBase::parseCommit() {
    if (statements) {
        statements->parseCommit(getProgram());
    }
}

int QoreFunction::parseCheckDuplicateSignatureCommitted(UserSignature* sig) {
    const AbstractFunctionSignature* vs = 0;
    vs = qore_find_generic_colliding_signature(vlist, sig);
    if (vs) {
        genericDuplicateSignatureException(className(), getName(), vs, sig);
        return -1;
    }

    int rc = parseCompareResolvedSignature(vlist, sig, vs);
    if (rc == QTI_NOT_EQUAL) {
        return 0;
    }

    if (rc == QTI_AMBIGUOUS || rc == QTI_WILDCARD) {
        ambiguousDuplicateSignatureException(className(), getName(), vs, sig);
    } else {
        duplicateSignatureException(className(), getName(), sig);
    }
    return -1;
}

// returns 0 for OK, -1 for error
// this is called after types have been resolved and the types must be rechecked
int QoreFunction::parseCompareResolvedSignature(const VList& vlist, const AbstractFunctionSignature* sig, const AbstractFunctionSignature*& vs) {
    unsigned vp = sig->getParamTypes();
    unsigned sig_np = sig->numParams();

    // now check already-committed variants
    for (vlist_t::const_iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        vs = (*i)->getSignature();
        if (vs == sig) {
            continue;
        }
        if (qore_signature_contains_type_param(vs) || qore_signature_contains_type_param(sig)) {
            if (qore_generic_signatures_collide(vs, sig)) {
                return QTI_IDENT;
            }
            continue;
        }

        // get the minimum number of parameters with type information that need to match
        unsigned mp = vs->getMinParamTypes();
        // get number of parameters with type information
        unsigned tp = vs->getParamTypes();

        // shortcut: if the two variants have different numbers of parameters with type information, then they do not match
        if (vp < mp || vp > tp)
            continue;

        bool dup = true;
        bool ambiguous = false;
        // Must iterate over the full parameter count, not just typed params:
        // an `auto`-typed trailing parameter counts as 0 toward getParamTypes()
        // but IS a distinct parameter — ctor(string, string) vs
        // ctor(string, string, auto) would otherwise only compare positions
        // 0 and 1, falsely flagging the pair as duplicates.
        unsigned vs_np = vs->numParams();
        unsigned max = QORE_MAX(vs_np, sig_np);
        for (unsigned pi = 0; pi < max; ++pi) {
            // Extra-param positions beyond one signature's declared list
            // (see parseCheckDuplicateSignature for the full rationale):
            // only treat as duplicate-compatible when the extra param has
            // a default argument.
            if (pi >= sig_np) {
                if (!sig->hasDefaultArg(pi)) {
                    dup = false;
                    break;
                }
                ambiguous = true;
                continue;
            }
            if (pi >= vs_np) {
                if (!vs->hasDefaultArg(pi)) {
                    dup = false;
                    break;
                }
                ambiguous = true;
                continue;
            }

            const QoreTypeInfo* variantTypeInfo = vs->getParamTypeInfo(pi);
            bool variantHasDefaultArg = vs->hasDefaultArg(pi);

            const QoreTypeInfo* typeInfo = sig->getParamTypeInfo(pi);
            assert(!sig->getParseParamTypeInfo(pi));
            bool thisHasDefaultArg = sig->hasDefaultArg(pi);

            // check for ambiguous matches
            if (typeInfo) {
                //printd(5, "QoreFunction::parseCompareResolvedSignature() this: sig: '%s' vti: %s ti: %s ident: %d\n", vs->getSignatureText(), QoreTypeInfo::getName(variantTypeInfo), QoreTypeInfo::getName(typeInfo), QoreTypeInfo::isInputIdentical(typeInfo, variantTypeInfo));

                if (!QoreTypeInfo::hasType(variantTypeInfo) && thisHasDefaultArg)
                    ambiguous = true;
                else if (!QoreTypeInfo::isInputIdentical(typeInfo, variantTypeInfo)) {
                    dup = false;
                    break;
                }
            } else {
                if (QoreTypeInfo::hasType(variantTypeInfo) && variantHasDefaultArg)
                    ambiguous = true;
                else if (!QoreTypeInfo::isInputIdentical(typeInfo, variantTypeInfo)) {
                    dup = false;
                    break;
                }
            }
        }
        if (dup)
            return ambiguous ? QTI_AMBIGUOUS : QTI_IDENT;
    }
    return QTI_NOT_EQUAL;
}

// Dispatch matrix relocated to QoreParseTypeInfo::paramTypesIdentical()
// See include/qore/intern/QoreParseTypeInfo.h for documentation
static bool paramTypesIdentical(
    const QoreTypeInfo* ti_a, const QoreParseTypeInfo* pti_a,
    const QoreTypeInfo* ti_b, const QoreParseTypeInfo* pti_b,
    bool& recheck) {
    return QoreParseTypeInfo::paramTypesIdentical(ti_a, pti_a, ti_b, pti_b, recheck);
}

// Stage 1 (parse-time) duplicate-signature checking with conservative type matching.
// At this stage, unresolved types are string-based (QoreParseTypeInfo), and we use
// paramTypesIdentical() to implement a 2x2 dispatch matrix over resolved/unresolved pairs.
// When ambiguous matches are detected (e.g. issue #3861 namespace-scoped names),
// setRecheck() is called to flag the variant for stage-2 rechecking.
// See UserFunctionVariant::parseInit() -> parseCheckDuplicateSignatureCommitted()
// for the stage-2 recheck logic after type resolution.
int QoreFunction::parseCheckDuplicateSignature(AbstractQoreFunctionVariant* variant) {
    UserSignature* sig = reinterpret_cast<UserSignature*>(variant->getSignature());

    // check for duplicate parameter signatures
    unsigned vnp = sig->numParams();
    unsigned vtp = sig->getParamTypes();
    unsigned vmp = sig->getMinParamTypes();

    // check all variants
    for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        UserSignature* vs = reinterpret_cast<UserSignature*>((*i)->getSignature());
        assert(!vs->resolved);
        // get the minimum number of parameters with type information that need to match
        unsigned mp = vs->getMinParamTypes();
        // get number of parameters with type information
        unsigned tp = vs->getParamTypes();

        //printd(5, "QoreFunction::parseCheckDuplicateSignature() adding %s(%s) checking %s(%s) vmp: %d vtp: %d mp: %d tp: %d\n", getName(), sig->getSignatureText(), getName(), vs->getSignatureText(), vmp, vtp, mp, tp);

        // shortcut: if the two variants have different numbers of parameters with type information, then they do not match
        if (vmp > tp || vtp < mp)
            continue;

        // the 2 signatures have the same number of parameters with type information
        if (!tp) {
            duplicateSignatureException(className(), getName(), vs);
            return -1;
        }

        unsigned np = vs->numParams();

        bool dup = true;
        bool ambiguous = false;
        bool recheck = false;
        unsigned max = QORE_MAX(np, vnp);
        for (unsigned pi = 0; pi < max; ++pi) {
            // Detect extra-param positions: pi is beyond one signature's
            // declared parameter list.  `getParamTypeInfo(out_of_range)`
            // returns nullptr (same as the sentinel for `auto`), so a
            // naive `paramTypesIdentical(nullptr, …, nullptr, …)` on an
            // out-of-range pi against an `auto` param in the other
            // signature would report them "identical" — falsely
            // flagging e.g. `ctor(string, string)` + `ctor(string,
            // string, auto)` as duplicates.  Only treat as duplicate
            // here if the extra param has a default argument (call-
            // compatible with the shorter signature), otherwise they
            // are distinct overloads.
            if (pi >= np) {
                if (!sig->hasDefaultArg(pi)) {
                    dup = false;
                    break;
                }
                ambiguous = true;
                continue;
            }
            if (pi >= vnp) {
                if (!vs->hasDefaultArg(pi)) {
                    dup = false;
                    break;
                }
                ambiguous = true;
                continue;
            }

            const QoreTypeInfo* variantTypeInfo = vs->getParamTypeInfo(pi);
            const QoreParseTypeInfo* variantParseTypeInfo = variantTypeInfo ? nullptr : vs->getParseParamTypeInfo(pi);
            bool variantHasDefaultArg = vs->hasDefaultArg(pi);

            const QoreTypeInfo* typeInfo = sig->getParamTypeInfo(pi);
            const QoreParseTypeInfo* parseTypeInfo = typeInfo ? nullptr : sig->getParseParamTypeInfo(pi);
            bool thisHasDefaultArg = sig->hasDefaultArg(pi);

            //printd(5, "QoreFunction::parseCheckDuplicateSignature() ti: '%s' pti: '%s' vti: '%s' vpti: '%s' ident: %d\n", QoreTypeInfo::getName(typeInfo), QoreParseTypeInfo::getName(parseTypeInfo), QoreTypeInfo::getName(variantTypeInfo), QoreParseTypeInfo::getName(variantParseTypeInfo), QoreTypeInfo::isInputIdentical(typeInfo, variantTypeInfo));

            // Check if types match using consolidated comparison logic
            if (!paramTypesIdentical(typeInfo, parseTypeInfo, variantTypeInfo, variantParseTypeInfo, recheck)) {
                dup = false;
                break;
            }

            // Detect ambiguous matches: one has type, other doesn't, but has default arg
            if ((typeInfo || parseTypeInfo) && !QoreTypeInfo::hasType(variantTypeInfo) && !variantParseTypeInfo && thisHasDefaultArg) {
                ambiguous = true;
            } else if (!(typeInfo || parseTypeInfo) && (QoreTypeInfo::hasType(variantTypeInfo) || variantParseTypeInfo) && variantHasDefaultArg) {
                ambiguous = true;
            }
            //printd(5, "QoreFunction::parseCheckDuplicateSignature() %s(%s) == %s(%s) i: %d: %s <=> %s dup: %d\n", getName(), sig->getSignatureText(), getName(), vs->getSignatureText(), pi, QoreTypeInfo::getName(typeInfo), QoreTypeInfo::getName(variantTypeInfo), dup);
        }
        if (dup) {
            if (ambiguous)
                ambiguousDuplicateSignatureException(className(), getName(), vs, sig);
            else
                duplicateSignatureException(className(), getName(), sig);
            return -1;
        }
        if (recheck)
            variant->setRecheck();
    }

    return 0;
}

namespace {
//! sets the parse context of a plain function while its signature or body is parse-initialized
/** No class context, the function's namespace context, and a new local variable frame, so that the code of the
    function (its default argument values and its body) sees neither the class nor the local variables of the code
    that references it first (issue #5749)
*/
class QorePlainFunctionParseContextHelper {
public:
    explicit QorePlainFunctionParseContextHelper(qore_ns_private* ns) {
        thread_set_class_and_ns(nullptr, ns ? ns : parse_get_ns(), old_cls, old_ns);
    }

    ~QorePlainFunctionParseContextHelper() {
        thread_set_class_and_ns(old_cls, old_ns);
    }

private:
    const qore_class_private* old_cls;
    qore_ns_private* old_ns;
    //! hides the local variables of the code that references the function (restored after)
    LVarStackBreakHelper lsbh;
    //! the local variable frame of the function's code, from which only the Program's top-level variables, which
    //! have global scope, are visible, as for the function's body
    VariableBlockHelper vbh;
};
}

#ifdef DEBUG
//! the number of QoreAOTLoadSignatureResolveHelper objects of the thread
static thread_local unsigned qore_aot_load_signature_resolve_count = 0;

QoreAOTLoadSignatureResolveHelper::QoreAOTLoadSignatureResolveHelper() {
    ++qore_aot_load_signature_resolve_count;
}

QoreAOTLoadSignatureResolveHelper::~QoreAOTLoadSignatureResolveHelper() {
    assert(qore_aot_load_signature_resolve_count);
    --qore_aot_load_signature_resolve_count;
}

bool QoreAOTLoadSignatureResolveHelper::active() {
    return qore_aot_load_signature_resolve_count;
}
#endif

int QoreFunction::resolveLoadedTypes(qore_ns_private* ns) {
    assert(!getClass());
    QorePlainFunctionParseContextHelper pch(ns);
    int err = 0;
    for (auto* v : vlist) {
        UserVariantBase* uvb = v->getUserVariantBase();
        if (uvb && uvb->getUserSignature()->resolveTypes()) {
            err = -1;
        }
    }
    return err;
}

int QoreFunction::resolveLoadedSignatures(qore_ns_private* ns) {
    assert(!getClass());
    QorePlainFunctionParseContextHelper pch(ns);
    int err = 0;
    for (auto* v : vlist) {
        UserVariantBase* uvb = v->getUserVariantBase();
        // the result of the types is kept: it is that of an earlier resolution too
        if (uvb && (uvb->getUserSignature()->resolve() || uvb->getUserSignature()->resolveTypes())) {
            err = -1;
        }
    }
    return err;
}

void QoreFunction::resolvePendingSignatures(qore_ns_private* ns) {
    if (!check_parse) {
        return;
    }
    if (!getClass()) {
        // issue #5749: a plain function's default argument values are resolved in its own context, not in that of
        // the code that references it first (ex: a call in a method's body)
        QorePlainFunctionParseContextHelper pch(ns);
        resolvePendingSignaturesIntern();
        return;
    }
    resolvePendingSignaturesIntern();
}

void QoreFunction::resolvePendingSignaturesIntern() {
    const QoreTypeInfo* ti = nullptr;

    for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        UserVariantBase* uvb = (*i)->getUserVariantBase();
        if (!uvb) {
            continue;
        }

        UserSignature* sig = uvb->getUserSignature();
        sig->resolve();

        if (same_return_type) {
            const QoreTypeInfo* st = sig->getReturnTypeInfo();
            if (i != vlist.begin() && !QoreTypeInfo::isInputIdentical(st, ti))
                same_return_type = false;
            ti = st;
        }
    }
}

const QoreStringNode* QoreFunction::parseGetUniqueDeprecationMessage(const qore_class_private* class_ctx) const {
    // the candidate variants whose flags parseGetUniqueCallFlags() combines (see getUniqueFlags(), qore#8201)
    QoreParseOptions po = parse_get_parse_options();
    const QoreStringNode* rv = nullptr;
    const qore_class_private* last_class = nullptr;
    bool internal_access = false;
    for (ilist_t::const_iterator aqfi = ilist.begin(), aqfe = ilist.end(); aqfi != aqfe; ++aqfi) {
        QoreFunction* aqf = ilist.getFunction(class_ctx, last_class, aqfi, aqfe, internal_access);
        if (!aqf) {
            break;
        }
        for (const AbstractQoreFunctionVariant* v : aqf->vlist) {
            if (last_class && skip_method_variant(aqf, v, class_ctx, internal_access)) {
                continue;
            }
            if ((v->getFlags() & QCF_RUNTIME_NOOP) && (v->getParseOptions(po) & (PO_REQUIRE_TYPES | PO_STRICT_ARGS))) {
                continue;
            }
            const UserVariantBase* uvb = v->getUserVariantBase();
            const QoreStringNode* msg = uvb ? uvb->getDeprecationMessage() : nullptr;
            if (!msg || (rv && !rv->equal(*msg))) {
                return nullptr;
            }
            rv = msg;
        }
    }
    return rv;
}

int QoreFunction::addPendingVariant(AbstractQoreFunctionVariant* variant) {
    if (!vlist.empty() && parse_init_done) {
        UserSignature* sig = reinterpret_cast<UserSignature*>(variant->getSignature());
        const char* cname = className();
        const char* name = getName();
        parse_error(*sig->getParseLocation(), "variant %s%s%s(%s) cannot be added to an existing function", cname ? cname : "", cname ? "::" : ""
, name, sig->getSignatureText());
        variant->deref();
        return -1;
    }

    parse_rt_done = false;
    parse_init_done = false;
    if (!check_parse) {
        check_parse = true;
    }

    // check for duplicate signature with existing variants
    if (parseCheckDuplicateSignature(variant)) {
        variant->deref();
        return -1;
    }

    // a variant's parse initialization records the function owning it, which AOT-deserialized variants skip
    if (UserVariantBase* uvb = variant->getUserVariantBase()) {
        uvb->setSourceFunction(this);
    }
    vlist.push_back(variant);

    return 0;
}

void QoreFunction::parseCommit() {
    if (!check_parse) {
        return;
    }
    check_parse = false;

    parseCheckReturnType();

    for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        if ((*i)->isUser()) {
            if ((*i)->isModulePublic()) {
                has_pub = true;
                has_user_pub = true;
                if (all_priv) {
                    all_priv = false;
                }
            }
            if (!has_user)
                has_user = true;
        }
        else if (!has_builtin) {
            has_builtin = true;
            if (all_priv) {
                all_priv = false;
            }
        }

        (*i)->parseCommit();
    }

    parse_rt_done = true;
    parse_init_done = true;
}

void QoreFunction::parseCommitLoaded() {
    // parseCommit() resolves no signature (parseCheckReturnType())
    parse_rt_done = true;
    for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
        if (i != vlist.begin()
            && !QoreTypeInfo::isOutputIdentical((*i)->getReturnTypeInfo(), first()->getReturnTypeInfo())) {
            same_return_type = false;
            break;
        }
    }
    parseCommit();
}

void QoreFunction::parseRollback() {
    // noop: object will be destroyed
}

int QoreFunction::parseInit(qore_ns_private* ns) {
    if (parse_init_done || parse_init_in_progress) {
        return 0;
    }
    if (getClass()) {
        // a method: the caller has set the class context
        return parseInitIntern(ns);
    }
    // issue #5749: a plain function's body is parse-initialized without the class context of the code that
    // references it first (ex: a call in a method's body), or it would get the class's access to private members
    QorePlainFunctionParseContextHelper pch(ns);
    return parseInitIntern(ns);
}

int QoreFunction::parseInitIntern(qore_ns_private* ns) {
    if (parse_init_done || parse_init_in_progress) {
        return 0;
    }
    parse_init_in_progress = true;

    int err = 0;
    if (check_parse) {
        OptionalNamespaceParseContextHelper pch(ns);

        for (vlist_t::iterator i = vlist.begin(), e = vlist.end(); i != e; ++i) {
            if ((*i)->parseInit(this) && !err) {
                err = -1;
            }
        }
    }
    parse_init_done = true;
    return err;
}

//! selects the Program that compiled a closure's code to run the closure in (qore#7202)
/** A closure runs in the Program that compiled its code, as a method does, wherever it is called from.  A closure whose
    own Program is another one (the Program of its object, for a closure created in a method of a class that the
    object's Program imported from another Program) is called with the Program that compiled it, which the call enters
    (CodeEvaluationHelper), so that the names that its code looks up at run time resolve there; that Program is held
    first, before anything of the variant (its parameter types) is read, as the code refers to what is deleted with it.

    @param hold holds the Program that compiled the closure's code if it is not \a exec_pgm
    @param variant the closure's variant
    @param exec_pgm the closure's own Program; set to the Program that compiled its code if that is another one
    @param xsink for PROGRAM-ERROR if the Program that compiled the code cannot be held

    @return true if the Program that compiled the code cannot be held (PROGRAM-ERROR is raised)
*/
static bool enterForeignClosureProgram(QoreForeignCodeProgramHold& hold, const AbstractQoreFunctionVariant* variant,
        QoreProgram*& exec_pgm, ExceptionSink* xsink) {
    const UserVariantBase* uvb = variant ? variant->getUserVariantBase() : nullptr;
    if (!uvb || !uvb->pgm || !exec_pgm || exec_pgm == uvb->pgm) {
        return false;
    }
    // the call enters the Program right after the hold: its Program context records the code on the thread's stack
    if (hold.hold(uvb->pgm, xsink, false)) {
        return true;
    }
    exec_pgm = uvb->pgm;
    return false;
}

QoreValue UserClosureFunction::evalClosure(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, QoreObject *self, const qore_class_private* class_ctx, ExceptionSink* xsink,
        bool tmp_args) const {
    if (closure_base.runsForeign()) {
        return evalForeignClosure(closure_base, pgm, args, self, class_ctx, xsink, tmp_args);
    }
    return evalClosureBody(closure_base, pgm, args, self, class_ctx, xsink, tmp_args);
}

QoreValue UserClosureFunction::evalForeignClosure(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, QoreObject *self, const qore_class_private* class_ctx, ExceptionSink* xsink,
        bool tmp_args) const {
    // the closure runs in the Program that compiled its code, which is held before anything of the variant (its
    // parameter types) is read: the code refers to what is deleted with it (qore#7202)
    QoreForeignCodeProgramHold foreign_hold;
    if (enterForeignClosureProgram(foreign_hold, first(), pgm, xsink)) {
        return QoreValue();
    }
    return evalClosureBody(closure_base, pgm, args, self, class_ctx, xsink, tmp_args);
}

QoreValue UserClosureFunction::evalClosureBody(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, QoreObject *self, const qore_class_private* class_ctx, ExceptionSink* xsink,
        bool tmp_args) const {
    RuntimeConfig& rc = rc_get_current_ref();
    // closures cannot be overloaded
    assert(vlist.singular());
    const AbstractQoreFunctionVariant* variant = first();

    // setup call, save runtime position
    // issue #1303: do not check for object validity here in the call, we already have a weak reference to the object,
    // so it will stay valid, if the closure code itself refers to the object, it will fail then if the object is invalid
    // the closure's code, including its parameter types, runs with the type arguments of the code that created it
    // (qore#5733)
    QoreClosureTypeContextHelper type_context(&closure_base);
    // the receiver type of a generic class that created the closure binds the type parameters of the class in the
    // closure's parameter and return types (qore#5733)
    const QoreClosureTypeContext* closure_type_context = closure_base.getTypeContext();
    const QoreTypeInfo* receiver_type_info = closure_type_context ? closure_type_context->receiver_type_info : nullptr;
    if (tmp_args) {
        // the parameters take the values of the temporary argument list over
        CodeEvaluationHelper ceh(xsink, rc, this, variant, "<anonymous closure>", const_cast<QoreListNode*>(args),
            nullptr, class_ctx, CT_USER, false, nullptr, pgm, receiver_type_info, nullptr, 0, false, &closure_base);
        if (*xsink) {
            return QoreValue();
        }
        return UCLOV_const(variant)->evalClosure(ceh, closure_base, self, xsink, true);
    }
    // Pass pgm to set up program context - this ensures tlpd is set up for thread pool threads
    CodeEvaluationHelper ceh(xsink, rc, this, variant, "<anonymous closure>", args, nullptr, class_ctx, CT_USER,
        false, nullptr, pgm, receiver_type_info, nullptr, 0, &closure_base);
    if (*xsink) {
        return QoreValue();
    }

    //printd(5, "UserClosureFunction::evalClosure() this: %p (%s) variant: %p args: %p self: %p\n", this, getName(), variant, args, self);
    return UCLOV_const(variant)->evalClosure(ceh, closure_base, self, xsink, true);
}

__attribute__((noinline, cold)) QoreValue UserClosureFunction::evalClosureStep(const QoreClosureBase& closure_base,
        QoreProgram* pgm, const QoreListNode* args, const name_vec_t* arg_names, QoreObject* self,
        const qore_class_private* class_ctx, LexicalSemanticPolicy policy, ExceptionSink* xsink) const {
    assert(policy.hasCallStep());
    RuntimeConfig& rc = rc_get_current_ref();
    // closures cannot be overloaded
    assert(vlist.singular());
    // as in evalClosureNamed(), the names are bound by the variant search of the call
    const AbstractQoreFunctionVariant* variant = arg_names ? nullptr : first();
    QoreForeignCodeProgramHold foreign_hold;
    if (closure_base.runsForeign() && enterForeignClosureProgram(foreign_hold, first(), pgm, xsink)) {
        return QoreValue();
    }
    QoreClosureTypeContextHelper type_context(&closure_base);
    const QoreClosureTypeContext* closure_type_context = closure_base.getTypeContext();
    const QoreTypeInfo* receiver_type_info = closure_type_context ? closure_type_context->receiver_type_info : nullptr;
    auto run = [&] (CodeEvaluationHelper& ceh) -> QoreValue {
        // a call that only converts its arguments ends here (qore#9731)
        if (*xsink || policy.convertsArgsOnly()) {
            return QoreValue();
        }
        assert(variant);
        return UCLOV_const(variant)->evalClosure(ceh, closure_base, self, xsink, true);
    };
    if (arg_names) {
        CodeEvaluationHelper ceh(xsink, rc, this, variant, "<anonymous closure>", args, nullptr, class_ctx, nullptr,
            pgm, receiver_type_info, nullptr, 0, *arg_names, policy, &closure_base);
        return run(ceh);
    }
    CodeEvaluationHelper ceh(policy, xsink, rc, this, variant, "<anonymous closure>", args, nullptr, class_ctx,
        CT_USER, false, nullptr, pgm, receiver_type_info, nullptr, 0, &closure_base);
    return run(ceh);
}

QoreValue UserClosureFunction::evalClosureNamed(const QoreClosureBase& closure_base, QoreProgram* pgm,
        const QoreListNode* args, const name_vec_t& arg_names, QoreObject* self, const qore_class_private* class_ctx,
        ExceptionSink* xsink) const {
    RuntimeConfig& rc = rc_get_current_ref();
    // closures cannot be overloaded
    assert(vlist.singular());
    // the arguments are bound to the parameters of the closure's single variant by name by the helper, as for a named
    // call of a function whose variant is resolved at run time: after the closure's Program has been entered (a
    // Program that is being deleted is refused before the signature is read) and with the type arguments of the code
    // that created the closure, as for a call with positional arguments (see evalClosure())
    const AbstractQoreFunctionVariant* variant = nullptr;
    // a closure that runs in another Program than the one that compiled it runs in that Program, which it holds
    // first (see evalForeignClosure())
    QoreForeignCodeProgramHold foreign_hold;
    if (closure_base.runsForeign() && enterForeignClosureProgram(foreign_hold, first(), pgm, xsink)) {
        return QoreValue();
    }
    QoreClosureTypeContextHelper type_context(&closure_base);
    const QoreClosureTypeContext* closure_type_context = closure_base.getTypeContext();
    CodeEvaluationHelper ceh(xsink, rc, this, variant, "<anonymous closure>", args, nullptr, class_ctx, nullptr, pgm,
        closure_type_context ? closure_type_context->receiver_type_info : nullptr, nullptr, 0, arg_names, {},
        &closure_base);
    if (*xsink) {
        return QoreValue();
    }
    assert(variant);
    return UCLOV_const(variant)->evalClosure(ceh, closure_base, self, xsink, true);
}

int UserFunctionVariant::parseInit(QoreFunction* f) {
    source_qf = f;
    signature.resolve();

    // set the varargs flag on the variant if the signature has ellipses at the end
    if (!(flags & QCF_USES_EXTRA_ARGS) && signature.hasVarargs()) {
        flags ^= QCF_USES_EXTRA_ARGS;
    }

    // resolve and push current return type on stack
    ParseCodeInfoHelper rtih(f->getName(), signature.getReturnTypeInfo());

    // set implicit argv arg type as unknown; a read of the implicit arguments outside any operator that sets them is
    // noted (qore#5805)
    ParseFunctionBodyImplicitArgHelper pia(reads_implicit_args);

    // Track reads of unshared top-level local variables inside user function bodies for direct thread starts (qore#10491)
    qore_program_private::ActiveTopLevelReadTrackerScope ttl_tracker(getProgram(),
        f->getClass() ? nullptr : this, parse_get_deferred_depth());

    // For AOT-compiled functions, statements is null (pre-compiled code)
    int err = statements ? statements->parseInit(this) : 0;

    // recheck types against committed types if necessary
    if (recheck && f->parseCheckDuplicateSignatureCommitted(&signature) && !err) {
        err = -1;
    }
    return err;
}

int UserClosureVariant::parseInit(QoreFunction* f) {
    source_qf = f;
    UserClosureFunction* cf = static_cast<UserClosureFunction*>(f);

    int err;
    {
        // the default values of the closure's parameters are evaluated when the closure is called, possibly after the
        // code that created it has returned: the variables of that code that they use are captured by the closure,
        // as those that its code uses are (issue #5923)
        ClosureParseEnvironment cenv(cf->getVList(), cf);
        // self in a default value is the closure's own, as in its code, and not the captured self of the method that
        // created the closure, which would keep the object alive; the default values are parsed in the closure's
        // object context, as its code is, and one that is evaluated (and so can use the object, through self, a
        // member or a method, or create a closure, which takes the current object) is evaluated with the closure's
        // object (issue #5931)
        const QoreTypeInfo* class_type = cf->getClassType();
        if (class_type) {
            if (signature.selfid) {
                push_local_var(signature.selfid, signature.getParseLocation());
            } else {
                int self_err = 0;
                signature.selfid = push_local_var("self", signature.getParseLocation(), class_type, self_err, true,
                    1);
                signature.selfid->setSelf();
            }
            // the default values of a closure in a const method cannot change the object, as its code cannot
            if (cf->isConstMethodContext()) {
                signature.default_value_pflag = PF_CONST_METHOD;
            }
        }
        err = signature.resolve();
        if (class_type) {
            pop_local_var();
            for (const QoreValue& v : signature.getDefaultArgList()) {
                if (v.needsEval()) {
                    cf->setDefaultsNeedObject();
                    break;
                }
            }
        }
    }

    // resolve and push current return type on stack
    ParseCodeInfoHelper rtih(f->getName(), signature.getReturnTypeInfo());

    // the implicit arguments of the body are those of the call of the closure (qore#5805)
    ParseFunctionBodyImplicitArgHelper pia(reads_implicit_args);

    // For AOT-compiled closures, statements is null (pre-compiled code)
    if (statements) {
        // Closures capture and share top-level locals across threads; suspend any enclosing function's tracker (qore#10491)
        qore_program_private::ActiveTopLevelReadTrackerScope suspend_ttl(getProgram(), nullptr, 0);

        if (statements->parseInitClosure(this, cf) && !err) {
            err = -1;
        }
    }

    // only one variant is possible, no need to recheck types
    return err;
}

